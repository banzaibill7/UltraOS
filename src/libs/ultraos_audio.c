/*
 * UltraOS 0.5.2 - Audio nativo ALSA direto para ESS ES9018K2M + SFX PS5 + Musica Hi-Fi
 *
 * Zero dependencias externas: usa apenas <sound/asound.h> + pthread + libm.
 *   - Abre /dev/snd/pcmC0D0p sob demanda e fecha apos ~1.5 s ocioso.
 *   - Suspend deterministico aguarda fechamento total do PCM (zero EBUSY em jogos).
 *   - Descobre controle de volume e switches de unmute em /dev/snd/controlC0.
 *   - Curva perceptual suave limitada a -6.0 dB para evitar distorcao em volumes altos.
 *   - Streaming PCM Hi-Fi compartilhado (48 kHz estereo s16le) com osciloscopio e bandas.
 */

#define _DEFAULT_SOURCE

#include "ultraos_audio.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <sound/asound.h>
#include <sound/tlv.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SFX_RATE          48000
#define SFX_QUEUE_CAP     16
#define MAX_SWITCHES      16
#define MAX_VOL_CTLS      4
#define MUSIC_RING_FRAMES 65536u
#define WAVE_POINTS       128

typedef struct {
    int16_t *samples; /* estereo intercalado (L, R) em 48 kHz */
    size_t frames;
} sfx_buf_t;

typedef struct {
    int found;
    unsigned int numid;
    char name[48];
    long min_val;
    long max_val;
    int has_db;
    long min_db; /* centi-dB (0.01 dB) */
    long max_db; /* centi-dB (0.01 dB) */
    unsigned int count;
} mixer_vol_t;

typedef struct {
    unsigned int numid;
    char name[48];
    unsigned int count;
} mixer_sw_t;

static sfx_buf_t g_sfx[SFX_COUNT];
static int g_offline = 1;
static int g_initialized = 0;

static pthread_t g_thread;
static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond;
static int g_cond_ready = 0;

static ultraos_sfx_t g_queue[SFX_QUEUE_CAP];
static int g_q_head = 0;
static int g_q_tail = 0;
static int g_q_count = 0;

/* Ring buffer de musica estereo s16le em 48 kHz */
static int16_t g_music_ring[MUSIC_RING_FRAMES * 2u];
static size_t g_m_head = 0;
static size_t g_m_tail = 0;
static size_t g_m_count = 0;
static int g_music_active = 0;
static int g_music_paused = 0;

/* Telemetria visual ao vivo */
static float g_wave_l[WAVE_POINTS];
static float g_wave_r[WAVE_POINTS];
static float g_bands[8];

static int g_vol_pct = 65;
static int g_sfx_mode = 2; /* 0=Mudo, 1=Baixo, 2=Ligado */
static int g_suspended = 0;
static int g_quit = 0;
static int g_pcm_open = 0;
static float g_peak = 0.0f;

static mixer_vol_t g_vol_ctls[MAX_VOL_CTLS];
static int g_num_vol_ctls = 0;
static mixer_sw_t g_switches[MAX_SWITCHES];
static int g_num_switches = 0;
static char g_audio_info[96] = "OFFLINE / SIMULADO";

static int is_audio_stopping(void) {
    pthread_mutex_lock(&g_mtx);
    int stop = (g_suspended || g_quit);
    pthread_mutex_unlock(&g_mtx);
    return stop;
}

static int str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return 0;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return 1;
    }
    return 0;
}

static void copy_str_b(char *dst, size_t sz, const char *src) {
    if (sz == 0) return;
    size_t i = 0;
    while (i + 1 < sz && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static inline int16_t clamp_s16(double x) {
    if (x > 32767.0) return 32767;
    if (x < -32768.0) return -32768;
    return (int16_t)x;
}

static void alloc_sfx(ultraos_sfx_t id, int ms) {
    size_t frames = ((size_t)SFX_RATE * (size_t)ms) / 1000u;
    g_sfx[id].frames = frames;
    g_sfx[id].samples = (int16_t *)calloc(frames * 2u, sizeof(int16_t));
}

static void normalize_sfx(sfx_buf_t *b, double target_peak) {
    if (!b || !b->samples || b->frames == 0) return;
    size_t total = b->frames * 2u;
    int max_abs = 0;
    for (size_t i = 0; i < total; i++) {
        int v = abs((int)b->samples[i]);
        if (v > max_abs) max_abs = v;
    }
    if (max_abs <= 0) return;
    double scale = target_peak / (double)max_abs;
    double norm_t = tanh(1.05);
    for (size_t i = 0; i < total; i++) {
        double x = (double)b->samples[i] * scale;
        double s = tanh((x / 32767.0) * 1.05) / norm_t;
        b->samples[i] = clamp_s16(s * target_peak);
    }
}

static void synthesize_all_sfx(void) {
    /* 1. SFX_CAT_MOVE: Whoom suave e espacial com presenca media (220 ms) */
    alloc_sfx(SFX_CAT_MOVE, 220);
    if (g_sfx[SFX_CAT_MOVE].samples) {
        size_t n = g_sfx[SFX_CAT_MOVE].frames;
        double ph_sub = 0.0, ph_l = 0.0, ph_r = 0.0, ph_mid = 0.0;
        for (size_t i = 0; i < n; i++) {
            double t = (double)i / (double)n;
            double env = 0.5 * (1.0 - cos(2.0 * M_PI * t));
            env = pow(env, 0.72) * exp(-1.15 * t);
            double fsub = (t < 0.45) ? (95.0 + 60.0 * (t / 0.45)) : (155.0 - 40.0 * ((t - 0.45) / 0.55));
            ph_sub += 2.0 * M_PI * fsub / SFX_RATE;
            ph_mid += 2.0 * M_PI * (420.0 + 180.0 * t) / SFX_RATE;
            ph_l   += 2.0 * M_PI * (320.0 + 55.0 * t) / SFX_RATE;
            ph_r   += 2.0 * M_PI * (324.0 + 52.0 * t) / SFX_RATE;
            double sub = sin(ph_sub) * 0.48 + sin(ph_mid) * 0.24;
            double air_l = sin(ph_l) * 0.22 + sin(ph_l * 1.5) * 0.14;
            double air_r = sin(ph_r) * 0.22 + sin(ph_r * 1.5) * 0.14;
            g_sfx[SFX_CAT_MOVE].samples[i * 2 + 0] = clamp_s16((sub + air_l) * env * 26000.0);
            g_sfx[SFX_CAT_MOVE].samples[i * 2 + 1] = clamp_s16((sub + air_r) * env * 26000.0);
        }
    }

    /* 2. SFX_ITEM_MOVE: Tik-bloom cristalino aveludado (75 ms) */
    alloc_sfx(SFX_ITEM_MOVE, 75);
    if (g_sfx[SFX_ITEM_MOVE].samples) {
        size_t n = g_sfx[SFX_ITEM_MOVE].frames;
        double ph1 = 0.0, ph2 = 0.0;
        for (size_t i = 0; i < n; i++) {
            double sec = (double)i / SFX_RATE;
            double t = (double)i / (double)n;
            double atk = (sec < 0.003) ? (sec / 0.003) : 1.0;
            double env = atk * exp(-4.8 * t) * (1.0 - t * 0.15);
            double f1 = 660.0 - 170.0 * t;
            ph1 += 2.0 * M_PI * f1 / SFX_RATE;
            ph2 += 2.0 * M_PI * 1320.0 / SFX_RATE;
            double s = sin(ph1) * 0.62 + sin(ph2) * 0.22 * exp(-7.0 * t);
            int16_t vl = clamp_s16(s * env * 26000.0);
            int16_t vr = clamp_s16((s * 0.96 + sin(ph2 + 0.35) * 0.10 * exp(-7.0 * t)) * env * 26000.0);
            g_sfx[SFX_ITEM_MOVE].samples[i * 2 + 0] = vl;
            g_sfx[SFX_ITEM_MOVE].samples[i * 2 + 1] = vr;
        }
    }

    /* 3. SFX_CONFIRM: Zhoom harmonico ascendente (260 ms) */
    alloc_sfx(SFX_CONFIRM, 260);
    if (g_sfx[SFX_CONFIRM].samples) {
        size_t n = g_sfx[SFX_CONFIRM].frames;
        const double freqs[4] = {261.63, 392.00, 493.88, 587.33};
        double ph[4] = {0.0, 0.0, 0.0, 0.0};
        for (size_t i = 0; i < n; i++) {
            double sec = (double)i / SFX_RATE;
            double t = (double)i / (double)n;
            double l = 0.0, r = 0.0;
            for (int k = 0; k < 4; k++) {
                double delay = (double)k * 0.018;
                double dt = sec - delay;
                if (dt < 0.0) continue;
                double env = (dt < 0.010 ? dt / 0.010 : 1.0) * exp(-2.9 * (dt / 0.26));
                double glide = 1.0 + 0.04 * (1.0 - exp(-dt * 28.0));
                ph[k] += 2.0 * M_PI * freqs[k] * glide / SFX_RATE;
                double v = sin(ph[k]) * env * (0.28 - k * 0.03);
                double pan = (double)k / 3.0;
                l += v * (1.0 - pan * 0.45);
                r += v * (0.55 + pan * 0.45);
            }
            double tail = 1.0 - pow(t, 6.0);
            g_sfx[SFX_CONFIRM].samples[i * 2 + 0] = clamp_s16(l * tail * 26000.0);
            g_sfx[SFX_CONFIRM].samples[i * 2 + 1] = clamp_s16(r * tail * 26000.0);
        }
    }

    /* 4. SFX_BACK: Woosh descendente suave com harmonico medio (190 ms) */
    alloc_sfx(SFX_BACK, 190);
    if (g_sfx[SFX_BACK].samples) {
        size_t n = g_sfx[SFX_BACK].frames;
        double ph1 = 0.0, ph2 = 0.0, ph3 = 0.0;
        for (size_t i = 0; i < n; i++) {
            double sec = (double)i / SFX_RATE;
            double t = (double)i / (double)n;
            double atk = (sec < 0.008) ? (sec / 0.008) : 1.0;
            double env = atk * exp(-3.0 * t) * (1.0 - pow(t, 4.0));
            double f1 = 440.0 - 240.0 * t;
            double f2 = 220.0 - 110.0 * t;
            double f3 = 820.0 - 380.0 * t;
            ph1 += 2.0 * M_PI * f1 / SFX_RATE;
            ph2 += 2.0 * M_PI * f2 / SFX_RATE;
            ph3 += 2.0 * M_PI * f3 / SFX_RATE;
            double sl = sin(ph1) * 0.40 + sin(ph2) * 0.24 + sin(ph3) * 0.18;
            double sr = sin(ph1 + 0.18) * 0.40 + sin(ph2) * 0.24 + sin(ph3 + 0.12) * 0.18;
            g_sfx[SFX_BACK].samples[i * 2 + 0] = clamp_s16(sl * env * 26000.0);
            g_sfx[SFX_BACK].samples[i * 2 + 1] = clamp_s16(sr * env * 26000.0);
        }
    }

    /* 5. SFX_PULSE: Acorde etereo (240 ms) */
    alloc_sfx(SFX_PULSE, 240);
    if (g_sfx[SFX_PULSE].samples) {
        size_t n = g_sfx[SFX_PULSE].frames;
        double ph1 = 0.0, ph2 = 0.0;
        for (size_t i = 0; i < n; i++) {
            double t = (double)i / (double)n;
            double env = sin(M_PI * t) * exp(-1.6 * t);
            ph1 += 2.0 * M_PI * 523.25 / SFX_RATE;
            ph2 += 2.0 * M_PI * 783.99 / SFX_RATE;
            double sl = (sin(ph1) * 0.44 + sin(ph2) * 0.28) * env;
            double sr = (sin(ph1 + 0.08) * 0.44 + sin(ph2 + 0.25) * 0.28) * env;
            g_sfx[SFX_PULSE].samples[i * 2 + 0] = clamp_s16(sl * 26000.0);
            g_sfx[SFX_PULSE].samples[i * 2 + 1] = clamp_s16(sr * 26000.0);
        }
    }

    /* 6. SFX_CHIME: Arpejo limpo de 3 notas (340 ms) */
    alloc_sfx(SFX_CHIME, 340);
    if (g_sfx[SFX_CHIME].samples) {
        size_t n = g_sfx[SFX_CHIME].frames;
        const double notes[3] = {523.25, 659.25, 1046.50};
        const double starts[3] = {0.0, 0.075, 0.15};
        double ph[3] = {0.0, 0.0, 0.0};
        for (size_t i = 0; i < n; i++) {
            double sec = (double)i / SFX_RATE;
            double l = 0.0, r = 0.0;
            for (int k = 0; k < 3; k++) {
                double dt = sec - starts[k];
                if (dt < 0.0) continue;
                double env = (dt < 0.005 ? dt / 0.005 : 1.0) * exp(-7.5 * dt);
                ph[k] += 2.0 * M_PI * notes[k] / SFX_RATE;
                double s = (sin(ph[k]) + 0.20 * sin(ph[k] * 2.0)) * env * 0.36;
                double pan = (double)k * 0.4;
                l += s * (1.0 - pan * 0.5);
                r += s * (0.6 + pan * 0.4);
            }
            g_sfx[SFX_CHIME].samples[i * 2 + 0] = clamp_s16(l * 26000.0);
            g_sfx[SFX_CHIME].samples[i * 2 + 1] = clamp_s16(r * 26000.0);
        }
    }

    for (int id = 0; id < SFX_COUNT; id++) {
        normalize_sfx(&g_sfx[id], 22000.0);
    }
}

static void log_audio(const char *msg) {
    FILE *fp = fopen("/run/ultraos-audio.log", "a");
    if (!fp) return;
    fprintf(fp, "%s\n", msg);
    fclose(fp);
}

static void query_mixer_tlv(int fd, mixer_vol_t *ctl) {
    unsigned int raw_tlv[2 + 16];
    memset(raw_tlv, 0, sizeof(raw_tlv));
    struct snd_ctl_tlv *tlv = (struct snd_ctl_tlv *)(void *)raw_tlv;
    tlv->numid = ctl->numid;
    tlv->length = 16u * (unsigned int)sizeof(unsigned int);
    if (ioctl(fd, SNDRV_CTL_IOCTL_TLV_READ, tlv) < 0) return;
    if (tlv->length < 16u) return;

    unsigned int ttype = tlv->tlv[0];
    if (ttype == SNDRV_CTL_TLVT_DB_SCALE) {
        long min_db = (long)(int32_t)tlv->tlv[2];
        long step = (long)(tlv->tlv[3] & 0xFFFFu);
        long max_db = min_db + step * (ctl->max_val - ctl->min_val);
        if (max_db > min_db) {
            ctl->has_db = 1;
            ctl->min_db = min_db;
            ctl->max_db = max_db;
        }
    } else if (ttype == SNDRV_CTL_TLVT_DB_MINMAX ||
               ttype == SNDRV_CTL_TLVT_DB_MINMAX_MUTE) {
        long min_db = (long)(int32_t)tlv->tlv[2];
        long max_db = (long)(int32_t)tlv->tlv[3];
        if (max_db > min_db) {
            ctl->has_db = 1;
            ctl->min_db = min_db;
            ctl->max_db = max_db;
        }
    }
}

static double pct_to_offset_db(int pct) {
    /* Curva perceptual equilibrada sobre [-50 dB .. -6 dB] com headroom contra distorcao */
    if (pct <= 0) return -120.0;
    if (pct >= 100) return -6.0;
    double u = (double)pct / 100.0;
    return -6.0 - 44.0 * pow(1.0 - u, 1.35);
}

static long pct_to_mixer_raw(const mixer_vol_t *ctl, int pct) {
    long span = ctl->max_val - ctl->min_val;
    if (span <= 0 || pct <= 0) return ctl->min_val;
    if (pct > 100) pct = 100;
    double offset_db = pct_to_offset_db(pct);
    double frac;
    if (ctl->has_db && ctl->max_db > ctl->min_db) {
        double target_cdb = (double)ctl->max_db + offset_db * 100.0;
        if (target_cdb < (double)ctl->min_db) target_cdb = (double)ctl->min_db;
        frac = (target_cdb - (double)ctl->min_db) / (double)(ctl->max_db - ctl->min_db);
    } else if (span >= 64) {
        /* Fallback ES9018K2M sem TLV: registrador linear em dB (~127.5 dB para 0..255, ~96 dB para 0..100) */
        double assumed_db = (span >= 200) ? 127.5 : 96.0;
        frac = 1.0 + offset_db / assumed_db;
    } else {
        frac = pow((double)pct / 100.0, 0.35);
    }
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    long raw = ctl->min_val + (long)llround(frac * (double)span);
    if (raw < ctl->min_val) raw = ctl->min_val;
    if (raw > ctl->max_val) raw = ctl->max_val;
    return raw;
}

static void discover_mixer(void) {
    memset(g_vol_ctls, 0, sizeof(g_vol_ctls));
    g_num_vol_ctls = 0;
    g_num_switches = 0;

    int fd = open("/dev/snd/controlC0", O_RDWR);
    if (fd < 0) {
        copy_str_b(g_audio_info, sizeof(g_audio_info), "SEM /dev/snd/controlC0");
        log_audio("ctl: falha ao abrir /dev/snd/controlC0");
        return;
    }

    struct snd_ctl_elem_list list;
    memset(&list, 0, sizeof(list));
    if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0 || list.count == 0) {
        close(fd);
        copy_str_b(g_audio_info, sizeof(g_audio_info), "MIXER VAZIO");
        log_audio("ctl: ELEM_LIST falhou ou count=0");
        return;
    }

    struct snd_ctl_elem_id *ids = (struct snd_ctl_elem_id *)calloc(list.count, sizeof(*ids));
    if (!ids) {
        close(fd);
        return;
    }
    list.offset = 0;
    list.space = list.count;
    list.pids = ids;
    if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_LIST, &list) < 0) {
        free(ids);
        close(fd);
        log_audio("ctl: ELEM_LIST segunda chamada falhou");
        return;
    }

    int vol_scores[MAX_VOL_CTLS] = {0};
    char lbuf[160];

    for (unsigned int i = 0; i < list.used; i++) {
        struct snd_ctl_elem_info info;
        memset(&info, 0, sizeof(info));
        info.id = ids[i];
        if (ioctl(fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0) continue;

        const char *name = (const char *)info.id.name;
        snprintf(lbuf, sizeof(lbuf), "ctl[%u]: numid=%u type=%u count=%u name='%s'",
                 i, info.id.numid, (unsigned int)info.type, info.count, name);
        log_audio(lbuf);

        if (str_contains_ci(name, "capture")) continue;

        if (info.type == SNDRV_CTL_ELEM_TYPE_INTEGER &&
            info.value.integer.max > info.value.integer.min) {
            int score = -1;
            if (strcmp(name, "Digital Playback Volume") == 0) score = 110;
            else if (strcmp(name, "Master Playback Volume") == 0) score = 100;
            else if (strcmp(name, "Master") == 0) score = 95;
            else if (str_contains_ci(name, "master") && str_contains_ci(name, "volume")) score = 90;
            else if (str_contains_ci(name, "dac")) score = 85;
            else if (str_contains_ci(name, "playback volume")) score = 75;
            else if (str_contains_ci(name, "volume")) score = 60;
            else if (str_contains_ci(name, "master")) score = 55;

            if (score >= 55) {
                mixer_vol_t cand;
                memset(&cand, 0, sizeof(cand));
                cand.found = 1;
                cand.numid = info.id.numid;
                copy_str_b(cand.name, sizeof(cand.name), name);
                cand.min_val = info.value.integer.min;
                cand.max_val = info.value.integer.max;
                cand.count = (info.count > 0 && info.count <= 16) ? info.count : 1;
                query_mixer_tlv(fd, &cand);

                /* Insercao ordenada por prioridade (maior score primeiro) */
                int pos = g_num_vol_ctls;
                if (pos < MAX_VOL_CTLS) {
                    g_num_vol_ctls++;
                } else if (score <= vol_scores[MAX_VOL_CTLS - 1]) {
                    continue;
                } else {
                    pos = MAX_VOL_CTLS - 1;
                }
                while (pos > 0 && vol_scores[pos - 1] < score) {
                    g_vol_ctls[pos] = g_vol_ctls[pos - 1];
                    vol_scores[pos] = vol_scores[pos - 1];
                    pos--;
                }
                g_vol_ctls[pos] = cand;
                vol_scores[pos] = score;
            }
        } else if (info.type == SNDRV_CTL_ELEM_TYPE_BOOLEAN &&
                   g_num_switches < MAX_SWITCHES) {
            if (str_contains_ci(name, "playback switch") ||
                str_contains_ci(name, "master") ||
                str_contains_ci(name, "speaker") ||
                str_contains_ci(name, "headphone")) {
                g_switches[g_num_switches].numid = info.id.numid;
                copy_str_b(g_switches[g_num_switches].name, sizeof(g_switches[g_num_switches].name), name);
                g_switches[g_num_switches].count = (info.count > 0 && info.count <= 16) ? info.count : 1;
                g_num_switches++;
            }
        }
    }

    free(ids);
    close(fd);

    if (g_num_vol_ctls > 0) {
        snprintf(g_audio_info, sizeof(g_audio_info), "ES9018K2M · %s", g_vol_ctls[0].name);
        for (int k = 0; k < g_num_vol_ctls; k++) {
            if (g_vol_ctls[k].has_db) {
                snprintf(lbuf, sizeof(lbuf), "ctl-selected[%d]: '%s' range=%ld..%ld db=%ld..%ld count=%u score=%d",
                         k, g_vol_ctls[k].name, g_vol_ctls[k].min_val, g_vol_ctls[k].max_val,
                         g_vol_ctls[k].min_db, g_vol_ctls[k].max_db,
                         g_vol_ctls[k].count, vol_scores[k]);
            } else {
                snprintf(lbuf, sizeof(lbuf), "ctl-selected[%d]: '%s' range=%ld..%ld db=none count=%u score=%d",
                         k, g_vol_ctls[k].name, g_vol_ctls[k].min_val, g_vol_ctls[k].max_val,
                         g_vol_ctls[k].count, vol_scores[k]);
            }
            log_audio(lbuf);
        }
    } else {
        copy_str_b(g_audio_info, sizeof(g_audio_info), "ES9018K2M · PCM SW VOL");
        log_audio("ctl-selected: nenhum controle de volume encontrado (usando ganho SW)");
    }
}

static void apply_mixer_locked(int pct, int force_bounce) {
    if (g_offline) return;
    int fd = open("/dev/snd/controlC0", O_RDWR);
    if (fd < 0) return;

    for (int s = 0; s < g_num_switches; s++) {
        struct snd_ctl_elem_value val;
        memset(&val, 0, sizeof(val));
        val.id.numid = g_switches[s].numid;
        for (unsigned int c = 0; c < g_switches[s].count; c++) {
            val.value.integer.value[c] = (pct > 0) ? 1 : 0;
        }
        ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &val);
    }

    for (int k = 0; k < g_num_vol_ctls; k++) {
        const mixer_vol_t *ctl = &g_vol_ctls[k];
        long raw = pct_to_mixer_raw(ctl, pct);

        if (force_bounce) {
            /* Forca cache miss no regmap do driver es9018k2m (chip acorda em 0 dB) */
            long near = (raw > ctl->min_val) ? (raw - 1L) : (raw + 1L);
            struct snd_ctl_elem_value bval;
            memset(&bval, 0, sizeof(bval));
            bval.id.numid = ctl->numid;
            for (unsigned int c = 0; c < ctl->count; c++) {
                bval.value.integer.value[c] = near;
            }
            ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &bval);
        }

        struct snd_ctl_elem_value val;
        memset(&val, 0, sizeof(val));
        val.id.numid = ctl->numid;
        for (unsigned int c = 0; c < ctl->count; c++) {
            val.value.integer.value[c] = raw;
        }
        ioctl(fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &val);
    }
    close(fd);
}

static void mask_set_bit(struct snd_mask *m, unsigned int val) {
    memset(m, 0, sizeof(*m));
    m->bits[val / 32u] |= (1u << (val % 32u));
}

static void interval_set_exact(struct snd_interval *iv, unsigned int val) {
    memset(iv, 0, sizeof(*iv));
    iv->min = val;
    iv->max = val;
    iv->integer = 1;
}

static void interval_set_range(struct snd_interval *iv, unsigned int min_v, unsigned int max_v) {
    memset(iv, 0, sizeof(*iv));
    iv->min = min_v;
    iv->max = max_v;
    iv->integer = 1;
}

static int try_hw_params(int fd, int fmt, unsigned int rate, unsigned int period_size, unsigned int periods, unsigned int *out_period, unsigned int *out_buf) {
    struct snd_pcm_hw_params p;
    memset(&p, 0, sizeof(p));

    size_t nmasks = sizeof(p.masks) / sizeof(p.masks[0]);
    for (size_t i = 0; i < nmasks; i++) {
        memset(&p.masks[i], 0xFF, sizeof(p.masks[i]));
    }
    size_t nints = sizeof(p.intervals) / sizeof(p.intervals[0]);
    for (size_t i = 0; i < nints; i++) {
        p.intervals[i].min = 0;
        p.intervals[i].max = UINT_MAX;
    }

    mask_set_bit(&p.masks[SNDRV_PCM_HW_PARAM_ACCESS - SNDRV_PCM_HW_PARAM_FIRST_MASK],
                 SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    mask_set_bit(&p.masks[SNDRV_PCM_HW_PARAM_FORMAT - SNDRV_PCM_HW_PARAM_FIRST_MASK],
                 (unsigned int)fmt);
    mask_set_bit(&p.masks[SNDRV_PCM_HW_PARAM_SUBFORMAT - SNDRV_PCM_HW_PARAM_FIRST_MASK],
                 SNDRV_PCM_SUBFORMAT_STD);

    interval_set_exact(&p.intervals[SNDRV_PCM_HW_PARAM_CHANNELS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], 2);
    interval_set_exact(&p.intervals[SNDRV_PCM_HW_PARAM_RATE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], rate);
    if (period_size > 0) {
        interval_set_exact(&p.intervals[SNDRV_PCM_HW_PARAM_PERIOD_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], period_size);
    } else {
        interval_set_range(&p.intervals[SNDRV_PCM_HW_PARAM_PERIOD_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], 256u, 4096u);
    }
    if (periods > 0) {
        interval_set_exact(&p.intervals[SNDRV_PCM_HW_PARAM_PERIODS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], periods);
    } else {
        interval_set_range(&p.intervals[SNDRV_PCM_HW_PARAM_PERIODS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL], 2u, 8u);
    }
    p.rmask = ~0U;

    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &p) < 0) return -1;

    *out_period = p.intervals[SNDRV_PCM_HW_PARAM_PERIOD_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].min;
    *out_buf = p.intervals[SNDRV_PCM_HW_PARAM_BUFFER_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].min;
    if (*out_period == 0) *out_period = (period_size > 0) ? period_size : 1024u;
    if (*out_buf == 0) *out_buf = (*out_period) * ((periods > 0) ? periods : 4u);
    return 0;
}

static int open_pcm(int *out_fmt, unsigned int *out_rate) {
    int fd = open("/dev/snd/pcmC0D0p", O_RDWR);
    if (fd < 0) return -1;

    const int fmts[2] = {SNDRV_PCM_FORMAT_S16_LE, SNDRV_PCM_FORMAT_S32_LE};
    const unsigned int rates[2] = {48000u, 44100u};

    unsigned int period = 1024, buf = 4096;
    for (int fi = 0; fi < 2; fi++) {
        for (int ri = 0; ri < 2; ri++) {
            int ok = (try_hw_params(fd, fmts[fi], rates[ri], 1024, 4, &period, &buf) == 0);
            if (!ok) {
                ok = (try_hw_params(fd, fmts[fi], rates[ri], 0, 0, &period, &buf) == 0);
            }
            if (ok) {
                struct snd_pcm_sw_params sw;
                memset(&sw, 0, sizeof(sw));
                sw.tstamp_mode = SNDRV_PCM_TSTAMP_NONE;
                sw.period_step = 1;
                sw.avail_min = period;
                sw.start_threshold = period;
                sw.stop_threshold = buf;
                sw.xfer_align = (period >= 2) ? (period / 2) : 1;
                sw.silence_threshold = 0;
                sw.silence_size = 0;
                if (ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw) < 0) {
                    close(fd);
                    return -1;
                }
                if (ioctl(fd, SNDRV_PCM_IOCTL_PREPARE) < 0) {
                    close(fd);
                    return -1;
                }
                *out_fmt = fmts[fi];
                *out_rate = rates[ri];
                char lbuf[128];
                snprintf(lbuf, sizeof(lbuf), "pcm-open: fmt=%s rate=%u period=%u buf=%u",
                         (fmts[fi] == SNDRV_PCM_FORMAT_S16_LE) ? "S16_LE" : "S32_LE",
                         rates[ri], period, buf);
                log_audio(lbuf);
                return fd;
            }
        }
    }

    close(fd);
    log_audio("pcm-open: falha ao negociar hw_params");
    return -1;
}

static void write_sfx_pcm(int fd, int fmt, unsigned int rate, const sfx_buf_t *sfx, float gain) {
    if (!sfx->samples || sfx->frames == 0) return;

    size_t out_frames = (rate == SFX_RATE) ? sfx->frames
                      : (size_t)(((double)sfx->frames * (double)rate) / (double)SFX_RATE);
    if (out_frames == 0) return;

    /* Chunk de 512 frames para baixa latencia e zero alocacao dinamica grande */
    int16_t buf16[512 * 2];
    int32_t buf32[512 * 2];

    size_t pos = 0;
    while (pos < out_frames) {
        if (is_audio_stopping()) return;
        size_t chunk = out_frames - pos;
        if (chunk > 512) chunk = 512;

        float peak = 0.0f;
        for (size_t i = 0; i < chunk; i++) {
            size_t oidx = pos + i;
            double fpos = (rate == SFX_RATE) ? (double)oidx
                        : ((double)oidx * (double)SFX_RATE) / (double)rate;
            size_t s0 = (size_t)fpos;
            if (s0 >= sfx->frames) s0 = sfx->frames - 1;
            size_t s1 = (s0 + 1 < sfx->frames) ? (s0 + 1) : s0;
            double frac = fpos - (double)s0;

            double sl = (1.0 - frac) * (double)sfx->samples[s0 * 2 + 0]
                      + frac * (double)sfx->samples[s1 * 2 + 0];
            double sr = (1.0 - frac) * (double)sfx->samples[s0 * 2 + 1]
                      + frac * (double)sfx->samples[s1 * 2 + 1];

            int16_t vl = clamp_s16(sl * (double)gain);
            int16_t vr = clamp_s16(sr * (double)gain);
            float mag = (float)(abs(vl) > abs(vr) ? abs(vl) : abs(vr)) / 32767.0f;
            if (mag > peak) peak = mag;

            if (fmt == SNDRV_PCM_FORMAT_S16_LE) {
                buf16[i * 2 + 0] = vl;
                buf16[i * 2 + 1] = vr;
            } else {
                buf32[i * 2 + 0] = ((int32_t)vl) << 16;
                buf32[i * 2 + 1] = ((int32_t)vr) << 16;
            }
        }

        pthread_mutex_lock(&g_mtx);
        if (peak > g_peak) g_peak = peak;
        pthread_mutex_unlock(&g_mtx);

        size_t off = 0;
        while (off < chunk) {
            if (is_audio_stopping()) return;
            struct snd_xferi x;
            memset(&x, 0, sizeof(x));
            x.buf = (fmt == SNDRV_PCM_FORMAT_S16_LE) ? (void *)(buf16 + off * 2)
                                                     : (void *)(buf32 + off * 2);
            x.frames = (snd_pcm_uframes_t)(chunk - off);
            if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0) {
                if (errno == EPIPE || errno == ESTRPIPE) {
                    ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
                    continue;
                }
                if (errno == EINTR) continue;
                return;
            }
            if (x.result == 0) return;
            off += (size_t)x.result;
        }
        pos += chunk;
    }
}

static void close_pcm_and_notify(int *pcm_fd) {
    if (*pcm_fd >= 0) {
        ioctl(*pcm_fd, SNDRV_PCM_IOCTL_DROP);
        close(*pcm_fd);
        *pcm_fd = -1;
    }
    pthread_mutex_lock(&g_mtx);
    g_pcm_open = 0;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_mtx);
}

static void update_visual_telemetry_locked(const int16_t *stereo, size_t frames) {
    if (frames == 0) return;
    /* Downsample frames -> WAVE_POINTS */
    for (int i = 0; i < WAVE_POINTS; i++) {
        size_t idx = ((size_t)i * frames) / (size_t)WAVE_POINTS;
        if (idx >= frames) idx = frames - 1;
        g_wave_l[i] = (float)stereo[idx * 2u + 0] / 32767.0f;
        g_wave_r[i] = (float)stereo[idx * 2u + 1] / 32767.0f;
    }

    /* 8 bandas aproximadas por energia em janelas/derivadas temporais leves */
    float b[8] = {0};
    float lp1 = 0.0f, lp2 = 0.0f, prev = 0.0f, peak = 0.0f;
    for (size_t i = 0; i < frames; i++) {
        float m = 0.5f * ((float)stereo[i * 2u + 0] + (float)stereo[i * 2u + 1]) / 32767.0f;
        float a = fabsf(m);
        if (a > peak) peak = a;
        lp1 += 0.03f * (m - lp1);
        lp2 += 0.14f * (m - lp2);
        float mid1 = lp2 - lp1;
        float hi = m - prev;
        prev = m;
        float bp = m - lp2;
        b[0] += fabsf(lp1);
        b[1] += fabsf(lp1 * 0.65f + mid1 * 0.55f);
        b[2] += fabsf(mid1);
        b[3] += fabsf(mid1 * 0.60f + bp * 0.60f);
        b[4] += fabsf(bp);
        b[5] += fabsf(bp * 0.55f + hi * 0.45f);
        b[6] += fabsf(hi * 0.85f);
        b[7] += fabsf(hi * 1.15f);
    }
    float inv = 1.0f / (float)frames;
    static const float gains[8] = { 3.2f, 3.0f, 3.4f, 3.6f, 3.8f, 4.2f, 4.6f, 5.2f };
    for (int k = 0; k < 8; k++) {
        float v = b[k] * inv * gains[k];
        if (v > 1.0f) v = 1.0f;
        g_bands[k] = (v > g_bands[k]) ? (g_bands[k] * 0.35f + v * 0.65f)
                                      : (g_bands[k] * 0.80f + v * 0.20f);
    }
    if (peak > g_peak) g_peak = peak;
}

static void write_raw_pcm_chunk(int fd, int fmt, unsigned int rate, const int16_t *stereo48, size_t frames) {
    if (frames == 0) return;
    int16_t buf16[512 * 2];
    int32_t buf32[512 * 2];
    size_t out_frames = (rate == SFX_RATE) ? frames : (size_t)(((double)frames * (double)rate) / (double)SFX_RATE);
    if (out_frames == 0) return;

    size_t pos = 0;
    while (pos < out_frames) {
        if (is_audio_stopping()) return;
        size_t chunk = out_frames - pos;
        if (chunk > 512) chunk = 512;

        for (size_t i = 0; i < chunk; i++) {
            size_t sidx = (rate == SFX_RATE) ? (pos + i)
                                             : (size_t)(((double)(pos + i) * (double)SFX_RATE) / (double)rate);
            if (sidx >= frames) sidx = frames - 1;
            int16_t vl = stereo48[sidx * 2u + 0];
            int16_t vr = stereo48[sidx * 2u + 1];
            if (fmt == SNDRV_PCM_FORMAT_S16_LE) {
                buf16[i * 2u + 0] = vl;
                buf16[i * 2u + 1] = vr;
            } else {
                buf32[i * 2u + 0] = ((int32_t)vl) << 16;
                buf32[i * 2u + 1] = ((int32_t)vr) << 16;
            }
        }

        size_t off = 0;
        while (off < chunk) {
            if (is_audio_stopping()) return;
            struct snd_xferi x;
            memset(&x, 0, sizeof(x));
            x.buf = (fmt == SNDRV_PCM_FORMAT_S16_LE) ? (void *)(buf16 + off * 2u)
                                                     : (void *)(buf32 + off * 2u);
            x.frames = (snd_pcm_uframes_t)(chunk - off);
            if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x) < 0) {
                if (errno == EPIPE || errno == ESTRPIPE) {
                    ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
                    continue;
                }
                if (errno == EINTR) continue;
                return;
            }
            if (x.result == 0) return;
            off += (size_t)x.result;
        }
        pos += chunk;
    }
}

static void *audio_thread_fn(void *arg) {
    (void)arg;
    int pcm_fd = -1;
    int pcm_fmt = SNDRV_PCM_FORMAT_S16_LE;
    unsigned int pcm_rate = 48000u;
    int16_t mix_chunk[512 * 2];

    for (;;) {
        ultraos_sfx_t sfx = SFX_ITEM_MOVE;
        int has_sfx = 0;
        size_t music_frames = 0;
        int sfx_mode = 2;
        int vol_pct = 65;

        pthread_mutex_lock(&g_mtx);
        while (g_q_count == 0 && !(g_music_active && !g_music_paused && g_m_count > 0) &&
               !g_quit && !g_suspended) {
            if (pcm_fd < 0) {
                pthread_cond_wait(&g_cond, &g_mtx);
            } else {
                struct timespec ts;
                clock_gettime(CLOCK_MONOTONIC, &ts);
                ts.tv_sec += 1;
                ts.tv_nsec += 500000000L;
                if (ts.tv_nsec >= 1000000000L) {
                    ts.tv_sec += 1;
                    ts.tv_nsec -= 1000000000L;
                }
                int rc = pthread_cond_timedwait(&g_cond, &g_mtx, &ts);
                if (rc == ETIMEDOUT && g_q_count == 0 &&
                    !(g_music_active && !g_music_paused && g_m_count > 0)) {
                    break;
                }
            }
        }

        if (g_quit || g_suspended) {
            g_q_head = 0;
            g_q_tail = 0;
            g_q_count = 0;
            int quit = g_quit;
            pthread_mutex_unlock(&g_mtx);
            close_pcm_and_notify(&pcm_fd);
            if (quit) break;
            pthread_mutex_lock(&g_mtx);
            while (g_suspended && !g_quit) {
                pthread_cond_wait(&g_cond, &g_mtx);
            }
            pthread_mutex_unlock(&g_mtx);
            continue;
        }

        if (g_music_active && !g_music_paused && g_m_count > 0) {
            music_frames = g_m_count;
            if (music_frames > 512u) music_frames = 512u;
            for (size_t i = 0; i < music_frames; i++) {
                mix_chunk[i * 2u + 0] = g_music_ring[g_m_head * 2u + 0];
                mix_chunk[i * 2u + 1] = g_music_ring[g_m_head * 2u + 1];
                g_m_head = (g_m_head + 1u) % MUSIC_RING_FRAMES;
            }
            g_m_count -= music_frames;
            vol_pct = g_vol_pct;
            sfx_mode = g_sfx_mode;
            /* Enquanto toca musica, consome fila de SFX sem bloquear o stream */
            if (g_q_count > 0) {
                g_q_head = (g_q_head + 1) % SFX_QUEUE_CAP;
                g_q_count--;
            }
            update_visual_telemetry_locked(mix_chunk, music_frames);
        } else if (g_q_count > 0) {
            sfx = g_queue[g_q_head];
            g_q_head = (g_q_head + 1) % SFX_QUEUE_CAP;
            g_q_count--;
            has_sfx = 1;
            sfx_mode = g_sfx_mode;
            vol_pct = g_vol_pct;
        }
        pthread_mutex_unlock(&g_mtx);

        if (music_frames == 0 && !has_sfx) {
            /* Auto-release apos 1.5 s ocioso para liberar o DAC */
            close_pcm_and_notify(&pcm_fd);
            continue;
        }

        if (music_frames > 0) {
            if (vol_pct <= 0) {
                usleep((useconds_t)((music_frames * 1000000u) / 48000u));
                continue;
            }
            if (pcm_fd < 0) {
                pthread_mutex_lock(&g_mtx);
                if (g_suspended || g_quit) {
                    pthread_mutex_unlock(&g_mtx);
                    continue;
                }
                g_pcm_open = 1;
                pthread_mutex_unlock(&g_mtx);

                pcm_fd = open_pcm(&pcm_fmt, &pcm_rate);
                if (pcm_fd < 0) {
                    pthread_mutex_lock(&g_mtx);
                    g_pcm_open = 0;
                    pthread_cond_broadcast(&g_cond);
                    pthread_mutex_unlock(&g_mtx);
                    usleep((useconds_t)((music_frames * 1000000u) / 48000u));
                    continue;
                }
            }
            float sw_gain = (g_num_vol_ctls > 0) ? 0.90f
                                                 : (float)(0.90 * pow(10.0, pct_to_offset_db(vol_pct) / 20.0));
            for (size_t i = 0; i < music_frames * 2u; i++) {
                mix_chunk[i] = clamp_s16((double)mix_chunk[i] * (double)sw_gain);
            }
            write_raw_pcm_chunk(pcm_fd, pcm_fmt, pcm_rate, mix_chunk, music_frames);
            continue;
        }

        if (sfx_mode == 0 || vol_pct <= 0) continue;

        if (pcm_fd < 0) {
            pthread_mutex_lock(&g_mtx);
            if (g_suspended || g_quit) {
                pthread_mutex_unlock(&g_mtx);
                continue;
            }
            g_pcm_open = 1;
            pthread_mutex_unlock(&g_mtx);

            pcm_fd = open_pcm(&pcm_fmt, &pcm_rate);
            if (pcm_fd < 0) {
                pthread_mutex_lock(&g_mtx);
                g_pcm_open = 0;
                pthread_cond_broadcast(&g_cond);
                pthread_mutex_unlock(&g_mtx);
                continue;
            }
        }

        float mode_gain = (sfx_mode == 1) ? 0.55f : 1.0f;
        /* Se nao houver mixer hardware, aplica a mesma curva perceptual de volume por software */
        float sw_gain = (g_num_vol_ctls > 0) ? 1.0f : (float)pow(10.0, pct_to_offset_db(vol_pct) / 20.0);
        write_sfx_pcm(pcm_fd, pcm_fmt, pcm_rate, &g_sfx[sfx], mode_gain * sw_gain);
    }

    close_pcm_and_notify(&pcm_fd);
    return NULL;
}

int ultraos_audio_init(int offline) {
    if (g_initialized) return 0;
    g_offline = offline ? 1 : 0;
    synthesize_all_sfx();

    if (g_offline) {
        copy_str_b(g_audio_info, sizeof(g_audio_info), "ES9018K2M · SIMULADO");
        g_initialized = 1;
        return 0;
    }

    FILE *fp = fopen("/run/ultraos-audio.log", "w");
    if (fp) {
        fprintf(fp, "UltraOS 0.5.2 ALSA init\n");
        fclose(fp);
    }

    discover_mixer();
    apply_mixer_locked(g_vol_pct, 1);

    pthread_condattr_t cattr;
    pthread_condattr_init(&cattr);
    pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    pthread_cond_init(&g_cond, &cattr);
    pthread_condattr_destroy(&cattr);
    g_cond_ready = 1;

    g_quit = 0;
    g_suspended = 0;
    g_pcm_open = 0;
    if (pthread_create(&g_thread, NULL, audio_thread_fn, NULL) != 0) {
        log_audio("pthread_create falhou");
        g_offline = 1;
    }
    g_initialized = 1;
    return 0;
}

void ultraos_audio_play(ultraos_sfx_t sfx) {
    if (!g_initialized || sfx < 0 || sfx >= SFX_COUNT) return;
    if (g_sfx_mode == 0) return;

    pthread_mutex_lock(&g_mtx);
    /* Atualiza pico visual mesmo offline */
    if (g_sfx_mode == 1) g_peak = 0.55f;
    else g_peak = 0.92f;

    if (!g_offline && !g_suspended) {
        if (g_q_count < SFX_QUEUE_CAP) {
            g_queue[g_q_tail] = sfx;
            g_q_tail = (g_q_tail + 1) % SFX_QUEUE_CAP;
            g_q_count++;
        } else {
            /* Sobrescreve o mais antigo para manter responsividade */
            g_queue[g_q_head] = sfx;
        }
        pthread_cond_signal(&g_cond);
    }
    pthread_mutex_unlock(&g_mtx);
}

void ultraos_audio_play_demo(void) {
    ultraos_audio_play(SFX_CAT_MOVE);
    ultraos_audio_play(SFX_ITEM_MOVE);
    ultraos_audio_play(SFX_CONFIRM);
    ultraos_audio_play(SFX_CHIME);
}

void ultraos_audio_set_volume(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    pthread_mutex_lock(&g_mtx);
    g_vol_pct = pct;
    pthread_mutex_unlock(&g_mtx);
    if (!g_offline && !g_suspended) {
        apply_mixer_locked(pct, 0);
    }
}

void ultraos_audio_set_volume_hw_only(int pct) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    pthread_mutex_lock(&g_mtx);
    g_vol_pct = pct;
    pthread_mutex_unlock(&g_mtx);
    if (!g_offline) {
        apply_mixer_locked(pct, 0);
    }
}

int ultraos_audio_get_volume(void) {
    pthread_mutex_lock(&g_mtx);
    int v = g_vol_pct;
    pthread_mutex_unlock(&g_mtx);
    return v;
}

void ultraos_audio_set_sfx_mode(int mode) {
    if (mode < 0) mode = 0;
    if (mode > 2) mode = 2;
    pthread_mutex_lock(&g_mtx);
    g_sfx_mode = mode;
    pthread_mutex_unlock(&g_mtx);
}

int ultraos_audio_get_sfx_mode(void) {
    pthread_mutex_lock(&g_mtx);
    int m = g_sfx_mode;
    pthread_mutex_unlock(&g_mtx);
    return m;
}

float ultraos_audio_get_peak(void) {
    pthread_mutex_lock(&g_mtx);
    float p = g_peak;
    g_peak *= 0.86f;
    if (g_peak < 0.01f) g_peak = 0.0f;
    pthread_mutex_unlock(&g_mtx);
    return p;
}

void ultraos_audio_get_info(char *buf, size_t sz) {
    copy_str_b(buf, sz, g_audio_info);
}

void ultraos_audio_suspend(void) {
    if (!g_initialized || g_offline) return;
    struct timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_nsec += 500000000L;
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec += 1;
        deadline.tv_nsec -= 1000000000L;
    }

    pthread_mutex_lock(&g_mtx);
    g_suspended = 1;
    pthread_cond_broadcast(&g_cond);
    while (g_pcm_open && !g_quit) {
        if (pthread_cond_timedwait(&g_cond, &g_mtx, &deadline) == ETIMEDOUT) {
            break;
        }
    }
    int still_open = g_pcm_open;
    pthread_mutex_unlock(&g_mtx);
    if (still_open) {
        log_audio("aviso: timeout aguardando fechamento de /dev/snd/pcmC0D0p no suspend");
    }
}

void ultraos_audio_wake_restore_hw_only(void) {
    if (!g_initialized || g_offline) return;
    /* Aguarda estabilizacao do barramento I2C pos-wake e faz bounce (near -> raw)
     * mantendo a thread de SFX suspensa (para nao disputar PCM com o emulador). */
    usleep(25000);
    pthread_mutex_lock(&g_mtx);
    int vol = g_vol_pct;
    pthread_mutex_unlock(&g_mtx);
    apply_mixer_locked(vol, 1);
    log_audio("wake hw-only: volume/unmute reaplicado com bounce no DAC ES9018K2M");
}

void ultraos_audio_resume(void) {
    if (!g_initialized || g_offline) return;
    ultraos_audio_wake_restore_hw_only();

    pthread_mutex_lock(&g_mtx);
    g_suspended = 0;
    pthread_cond_broadcast(&g_cond);
    pthread_mutex_unlock(&g_mtx);
}

void ultraos_audio_music_set_active(int active) {
    pthread_mutex_lock(&g_mtx);
    g_music_active = active ? 1 : 0;
    if (!g_music_active) {
        g_m_head = 0;
        g_m_tail = 0;
        g_m_count = 0;
        g_music_paused = 0;
    }
    if (g_cond_ready) pthread_cond_signal(&g_cond);
    pthread_mutex_unlock(&g_mtx);
}

void ultraos_audio_music_set_paused(int paused) {
    pthread_mutex_lock(&g_mtx);
    g_music_paused = paused ? 1 : 0;
    if (g_cond_ready) pthread_cond_signal(&g_cond);
    pthread_mutex_unlock(&g_mtx);
}

void ultraos_audio_music_flush(void) {
    pthread_mutex_lock(&g_mtx);
    g_m_head = 0;
    g_m_tail = 0;
    g_m_count = 0;
    pthread_mutex_unlock(&g_mtx);
}

size_t ultraos_audio_music_free_frames(void) {
    pthread_mutex_lock(&g_mtx);
    size_t f = (g_m_count < MUSIC_RING_FRAMES) ? (MUSIC_RING_FRAMES - g_m_count) : 0u;
    pthread_mutex_unlock(&g_mtx);
    return f;
}

size_t ultraos_audio_music_queued_frames(void) {
    pthread_mutex_lock(&g_mtx);
    size_t q = g_m_count;
    pthread_mutex_unlock(&g_mtx);
    return q;
}

size_t ultraos_audio_music_write(const int16_t *stereo_s16, size_t frames) {
    if (!stereo_s16 || frames == 0) return 0;
    pthread_mutex_lock(&g_mtx);
    if (!g_music_active) {
        pthread_mutex_unlock(&g_mtx);
        return 0;
    }
    size_t avail = (g_m_count < MUSIC_RING_FRAMES) ? (MUSIC_RING_FRAMES - g_m_count) : 0u;
    size_t to_write = (frames < avail) ? frames : avail;
    for (size_t i = 0; i < to_write; i++) {
        g_music_ring[g_m_tail * 2u + 0] = stereo_s16[i * 2u + 0];
        g_music_ring[g_m_tail * 2u + 1] = stereo_s16[i * 2u + 1];
        g_m_tail = (g_m_tail + 1u) % MUSIC_RING_FRAMES;
    }
    g_m_count += to_write;
    if (g_offline && to_write > 0 && !g_music_paused) {
        update_visual_telemetry_locked(stereo_s16, to_write);
    }
    if (to_write > 0 && g_cond_ready && !g_offline && !g_suspended) {
        pthread_cond_signal(&g_cond);
    }
    pthread_mutex_unlock(&g_mtx);
    return to_write;
}

void ultraos_audio_get_waveform(float *out_l, float *out_r, int count) {
    if (!out_l || !out_r || count <= 0) return;
    pthread_mutex_lock(&g_mtx);
    int active = (g_music_active && !g_music_paused);
    for (int i = 0; i < count; i++) {
        int idx = (i * WAVE_POINTS) / count;
        if (idx >= WAVE_POINTS) idx = WAVE_POINTS - 1;
        out_l[i] = active ? g_wave_l[idx] : 0.0f;
        out_r[i] = active ? g_wave_r[idx] : 0.0f;
    }
    pthread_mutex_unlock(&g_mtx);
}

void ultraos_audio_get_bands(float out8[8]) {
    if (!out8) return;
    pthread_mutex_lock(&g_mtx);
    for (int k = 0; k < 8; k++) {
        out8[k] = g_bands[k];
        g_bands[k] *= (g_music_active && !g_music_paused) ? 0.90f : 0.82f;
        if (g_bands[k] < 0.01f) g_bands[k] = 0.0f;
    }
    pthread_mutex_unlock(&g_mtx);
}

void ultraos_audio_shutdown(void) {
    if (!g_initialized) return;
    if (!g_offline) {
        pthread_mutex_lock(&g_mtx);
        g_quit = 1;
        g_suspended = 0;
        pthread_cond_broadcast(&g_cond);
        pthread_mutex_unlock(&g_mtx);
        pthread_join(g_thread, NULL);
        if (g_cond_ready) {
            pthread_cond_destroy(&g_cond);
            g_cond_ready = 0;
        }
    }
    for (int i = 0; i < SFX_COUNT; i++) {
        free(g_sfx[i].samples);
        g_sfx[i].samples = NULL;
        g_sfx[i].frames = 0;
    }
    g_initialized = 0;
}
