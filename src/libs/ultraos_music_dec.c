/*
 * UltraOS 0.5.2 - Decodificador nativo Hi-Fi (FLAC / MP3 / WAV / OGG Vorbis)
 *
 * Encapsula dr_flac, dr_mp3, dr_wav e stb_vorbis (MIT-0 / Public Domain)
 * com API unificada de streaming em 48 kHz estereo s16le para o DAC ES9018K2M.
 */

#include "ultraos_music_dec.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wcast-qual"
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#endif

#define DR_FLAC_IMPLEMENTATION
#include "dr_flac.h"

#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"

#define DR_WAV_IMPLEMENTATION
#include "dr_wav.h"

#define STB_VORBIS_NO_PUSHDATA_API
#include "stb_vorbis.c"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#define DEC_OUT_RATE 48000
#define DEC_CHUNK_FRAMES 1024
#define DEC_MAX_CHANNELS 16

typedef enum {
    DEC_NONE = 0,
    DEC_FLAC,
    DEC_MP3,
    DEC_WAV,
    DEC_OGG
} dec_kind_t;

struct ultraos_music_dec {
    dec_kind_t kind;
    drflac *flac;
    drmp3 mp3;
    drwav wav;
    stb_vorbis *ogg;
    uint64_t total_frames;
    ultraos_music_info_t info;

    /* Buffers e estado de reamostragem linear continua para 48 kHz estereo */
    int16_t *raw_buf;
    int16_t st_buf[DEC_CHUNK_FRAMES * 2];
    size_t st_len;
    double frac_pos;
    int eof_reached;
};

static void copy_str_local(char *dst, size_t sz, const char *src) {
    if (sz == 0) return;
    size_t i = 0;
    while (i + 1 < sz && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int ext_eq_ci(const char *ext, const char *target) {
    while (*ext && *target) {
        if (tolower((unsigned char)*ext) != tolower((unsigned char)*target)) return 0;
        ext++;
        target++;
    }
    return (*ext == '\0' && *target == '\0');
}

static dec_kind_t hint_from_path(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot || !dot[1]) return DEC_NONE;
    dot++;
    if (ext_eq_ci(dot, "flac") || ext_eq_ci(dot, "fla")) return DEC_FLAC;
    if (ext_eq_ci(dot, "mp3")) return DEC_MP3;
    if (ext_eq_ci(dot, "wav") || ext_eq_ci(dot, "wave")) return DEC_WAV;
    if (ext_eq_ci(dot, "ogg") || ext_eq_ci(dot, "oga")) return DEC_OGG;
    return DEC_NONE;
}

static int try_open_kind(ultraos_music_dec_t *dec, const char *path, dec_kind_t kind) {
    if (kind == DEC_FLAC) {
        drflac *f = drflac_open_file(path, NULL);
        if (!f) return -1;
        if (f->sampleRate == 0 || f->channels == 0 || f->channels > DEC_MAX_CHANNELS) {
            drflac_close(f);
            return -1;
        }
        dec->kind = DEC_FLAC;
        dec->flac = f;
        dec->total_frames = (uint64_t)f->totalPCMFrameCount;
        copy_str_local(dec->info.codec, sizeof(dec->info.codec), "FLAC");
        dec->info.sample_rate = (int)f->sampleRate;
        dec->info.channels = (int)f->channels;
        dec->info.bits = (f->bitsPerSample > 0) ? (int)f->bitsPerSample : 16;
        dec->info.dur_sec = (dec->total_frames > 0)
            ? (int)(dec->total_frames / (uint64_t)f->sampleRate) : 0;
        return 0;
    }

    if (kind == DEC_MP3) {
        if (!drmp3_init_file(&dec->mp3, path, NULL)) return -1;
        if (dec->mp3.sampleRate == 0 || dec->mp3.channels == 0 || dec->mp3.channels > DEC_MAX_CHANNELS) {
            drmp3_uninit(&dec->mp3);
            return -1;
        }
        drmp3_uint64 total = drmp3_get_pcm_frame_count(&dec->mp3);
        (void)drmp3_seek_to_pcm_frame(&dec->mp3, 0);
        dec->kind = DEC_MP3;
        dec->total_frames = (uint64_t)total;
        copy_str_local(dec->info.codec, sizeof(dec->info.codec), "MP3");
        dec->info.sample_rate = (int)dec->mp3.sampleRate;
        dec->info.channels = (int)dec->mp3.channels;
        dec->info.bits = 16;
        dec->info.dur_sec = (dec->total_frames > 0)
            ? (int)(dec->total_frames / (uint64_t)dec->mp3.sampleRate) : 0;
        return 0;
    }

    if (kind == DEC_WAV) {
        if (!drwav_init_file(&dec->wav, path, NULL)) return -1;
        if (dec->wav.sampleRate == 0 || dec->wav.channels == 0 || dec->wav.channels > DEC_MAX_CHANNELS) {
            drwav_uninit(&dec->wav);
            return -1;
        }
        dec->kind = DEC_WAV;
        dec->total_frames = (uint64_t)dec->wav.totalPCMFrameCount;
        copy_str_local(dec->info.codec, sizeof(dec->info.codec), "WAV");
        dec->info.sample_rate = (int)dec->wav.sampleRate;
        dec->info.channels = (int)dec->wav.channels;
        dec->info.bits = (dec->wav.bitsPerSample > 0) ? (int)dec->wav.bitsPerSample : 16;
        dec->info.dur_sec = (dec->total_frames > 0)
            ? (int)(dec->total_frames / (uint64_t)dec->wav.sampleRate) : 0;
        return 0;
    }

    if (kind == DEC_OGG) {
        int err = 0;
        stb_vorbis *v = stb_vorbis_open_filename(path, &err, NULL);
        if (!v) return -1;
        stb_vorbis_info vi = stb_vorbis_get_info(v);
        if (vi.sample_rate == 0 || vi.channels <= 0 || vi.channels > DEC_MAX_CHANNELS) {
            stb_vorbis_close(v);
            return -1;
        }
        unsigned int total = stb_vorbis_stream_length_in_samples(v);
        float len_s = stb_vorbis_stream_length_in_seconds(v);
        dec->kind = DEC_OGG;
        dec->ogg = v;
        dec->total_frames = (uint64_t)total;
        copy_str_local(dec->info.codec, sizeof(dec->info.codec), "OGG");
        dec->info.sample_rate = (int)vi.sample_rate;
        dec->info.channels = (int)vi.channels;
        dec->info.bits = 16;
        dec->info.dur_sec = (len_s > 0.0f) ? (int)len_s :
            ((total > 0) ? (int)(total / vi.sample_rate) : 0);
        return 0;
    }

    return -1;
}

static size_t dec_read_raw_frames(ultraos_music_dec_t *dec, int16_t *dst_interleaved, size_t max_frames) {
    if (max_frames == 0) return 0;
    switch (dec->kind) {
    case DEC_FLAC:
        return (size_t)drflac_read_pcm_frames_s16(dec->flac, (drflac_uint64)max_frames, dst_interleaved);
    case DEC_MP3:
        return (size_t)drmp3_read_pcm_frames_s16(&dec->mp3, (drmp3_uint64)max_frames, dst_interleaved);
    case DEC_WAV:
        return (size_t)drwav_read_pcm_frames_s16(&dec->wav, (drwav_uint64)max_frames, dst_interleaved);
    case DEC_OGG: {
        int ch = dec->info.channels;
        int want_shorts = (int)(max_frames * (size_t)ch);
        int got = stb_vorbis_get_samples_short_interleaved(dec->ogg, ch, dst_interleaved, want_shorts);
        return (got > 0) ? (size_t)got : 0u;
    }
    default:
        return 0u;
    }
}

static size_t dec_read_stereo_frames(ultraos_music_dec_t *dec, int16_t *dst_stereo, size_t max_frames) {
    if (max_frames == 0) return 0;
    int ch = dec->info.channels;
    if (ch == 2) {
        return dec_read_raw_frames(dec, dst_stereo, max_frames);
    }
    if (!dec->raw_buf) return 0;
    size_t chunk = (max_frames > DEC_CHUNK_FRAMES) ? DEC_CHUNK_FRAMES : max_frames;
    size_t got = dec_read_raw_frames(dec, dec->raw_buf, chunk);
    if (got == 0) return 0;
    if (ch == 1) {
        for (size_t i = 0; i < got; i++) {
            int16_t s = dec->raw_buf[i];
            dst_stereo[i * 2u + 0] = s;
            dst_stereo[i * 2u + 1] = s;
        }
    } else {
        size_t stride = (size_t)ch;
        for (size_t i = 0; i < got; i++) {
            dst_stereo[i * 2u + 0] = dec->raw_buf[i * stride + 0];
            dst_stereo[i * 2u + 1] = dec->raw_buf[i * stride + 1];
        }
    }
    return got;
}

static void dec_refill_buf(ultraos_music_dec_t *dec) {
    if (dec->eof_reached) return;
    if (dec->st_len >= DEC_CHUNK_FRAMES) return;
    size_t space = DEC_CHUNK_FRAMES - dec->st_len;
    size_t got = dec_read_stereo_frames(dec, dec->st_buf + dec->st_len * 2u, space);
    if (got == 0) {
        dec->eof_reached = 1;
    } else {
        dec->st_len += got;
    }
}

ultraos_music_dec_t *ultraos_dec_open(const char *path, ultraos_music_info_t *info) {
    if (!path || !path[0]) return NULL;
    ultraos_music_dec_t *dec = (ultraos_music_dec_t *)calloc(1, sizeof(*dec));
    if (!dec) return NULL;

    dec_kind_t order[4];
    dec_kind_t hint = hint_from_path(path);
    int n = 0;
    if (hint != DEC_NONE) order[n++] = hint;
    static const dec_kind_t all[4] = { DEC_FLAC, DEC_MP3, DEC_WAV, DEC_OGG };
    for (int i = 0; i < 4; i++) {
        if (all[i] != hint) order[n++] = all[i];
    }

    int opened = 0;
    for (int i = 0; i < n; i++) {
        if (try_open_kind(dec, path, order[i]) == 0) {
            opened = 1;
            break;
        }
    }
    if (!opened) {
        free(dec);
        return NULL;
    }

    if (dec->info.channels != 2) {
        dec->raw_buf = (int16_t *)malloc(DEC_CHUNK_FRAMES * (size_t)dec->info.channels * sizeof(int16_t));
        if (!dec->raw_buf) {
            ultraos_dec_close(dec);
            return NULL;
        }
    }

    if (info) *info = dec->info;
    return dec;
}

int ultraos_dec_probe(const char *path, ultraos_music_info_t *info) {
    if (!path || !path[0] || !info) return -1;
    ultraos_music_dec_t *dec = ultraos_dec_open(path, info);
    if (!dec) return -1;
    ultraos_dec_close(dec);
    return 0;
}

int ultraos_dec_seek_sec(ultraos_music_dec_t *dec, int sec) {
    if (!dec || dec->info.sample_rate <= 0) return -1;
    if (sec < 0) sec = 0;
    uint64_t target = (uint64_t)sec * (uint64_t)dec->info.sample_rate;
    if (dec->total_frames > 0 && target >= dec->total_frames) {
        target = (dec->total_frames > 1) ? (dec->total_frames - 1) : 0;
    }

    int ok = 0;
    switch (dec->kind) {
    case DEC_FLAC:
        ok = (drflac_seek_to_pcm_frame(dec->flac, (drflac_uint64)target) == DRFLAC_TRUE);
        break;
    case DEC_MP3:
        ok = (drmp3_seek_to_pcm_frame(&dec->mp3, (drmp3_uint64)target) == DRMP3_TRUE);
        break;
    case DEC_WAV:
        ok = (drwav_seek_to_pcm_frame(&dec->wav, (drwav_uint64)target) == DRWAV_TRUE);
        break;
    case DEC_OGG:
        ok = (stb_vorbis_seek_frame(dec->ogg, (unsigned int)target) != 0);
        break;
    default:
        break;
    }

    if (ok) {
        dec->st_len = 0;
        dec->frac_pos = 0.0;
        dec->eof_reached = 0;
        return 0;
    }
    return -1;
}

static int16_t clamp_s16_local(double v) {
    if (v > 32767.0) return 32767;
    if (v < -32768.0) return -32768;
    return (int16_t)v;
}

size_t ultraos_dec_read_48k(ultraos_music_dec_t *dec, int16_t *out_stereo48, size_t max_frames) {
    if (!dec || !out_stereo48 || max_frames == 0) return 0;

    if (dec->info.sample_rate == DEC_OUT_RATE) {
        size_t got = dec_read_stereo_frames(dec, out_stereo48, max_frames);
        if (got == 0) dec->eof_reached = 1;
        return got;
    }

    double step = (double)dec->info.sample_rate / (double)DEC_OUT_RATE;
    size_t produced = 0;

    while (produced < max_frames) {
        /* Descarta frames ja consumidos preservando o ultimo necessario para interpolacao */
        size_t drop = (size_t)dec->frac_pos;
        if (drop > 0 && dec->st_len > 0) {
            if (drop < dec->st_len) {
                size_t keep = dec->st_len - drop;
                memmove(dec->st_buf, dec->st_buf + drop * 2u, keep * 2u * sizeof(int16_t));
                dec->st_len = keep;
                dec->frac_pos -= (double)drop;
            } else {
                dec->frac_pos -= (double)dec->st_len;
                dec->st_len = 0;
            }
        }

        if (!dec->eof_reached && (dec->st_len < 2 || dec->frac_pos + 1.0 >= (double)dec->st_len)) {
            dec_refill_buf(dec);
            if (!dec->eof_reached && dec->st_len < 2) continue;
        }

        if (dec->st_len == 0 || dec->frac_pos >= (double)dec->st_len) {
            break;
        }

        size_t i0 = (size_t)dec->frac_pos;
        size_t i1 = (i0 + 1 < dec->st_len) ? (i0 + 1) : i0;
        double t = dec->frac_pos - (double)i0;
        double l = (1.0 - t) * (double)dec->st_buf[i0 * 2u + 0]
                 + t * (double)dec->st_buf[i1 * 2u + 0];
        double r = (1.0 - t) * (double)dec->st_buf[i0 * 2u + 1]
                 + t * (double)dec->st_buf[i1 * 2u + 1];
        out_stereo48[produced * 2u + 0] = clamp_s16_local(l);
        out_stereo48[produced * 2u + 1] = clamp_s16_local(r);
        produced++;
        dec->frac_pos += step;
    }

    return produced;
}

void ultraos_dec_close(ultraos_music_dec_t *dec) {
    if (!dec) return;
    switch (dec->kind) {
    case DEC_FLAC:
        if (dec->flac) drflac_close(dec->flac);
        break;
    case DEC_MP3:
        drmp3_uninit(&dec->mp3);
        break;
    case DEC_WAV:
        drwav_uninit(&dec->wav);
        break;
    case DEC_OGG:
        if (dec->ogg) stb_vorbis_close(dec->ogg);
        break;
    default:
        break;
    }
    free(dec->raw_buf);
    free(dec);
}
