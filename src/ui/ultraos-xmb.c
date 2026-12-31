/*
 * UltraOS 0.4.3 - Shell XMB Tactile Anodized Hi-Fi (GKD 350H Ultra / RK3576S)
 *
 * Interface nativa leve (libc + pthread + libm + asound.h via ultraos_audio.c):
 *   - 5 categorias XMB limpas: JOGOS (inclui PICO-8), PORTS, MUSICA, CONQUISTAS, SISTEMA
 *   - Emulacao jogavel hibrida RO sobre /stock (20 plataformas v1.0, cores 32/64-bit + fallback automatico)
 *   - Wayland sob demanda (seatd + sway transform 270 + MALI_WAYLAND_AFBC=0) com fallback KMS + console oculto + atalhos UDP + shaders LCD3x/CRT
 *   - Wi-Fi nativo (bcmdhd RO + wpa_supplicant + iw + udhcpc), Teclado Virtual (OSK) e OTA atomico
 *   - Fontes anti-aliased PT-BR geradas por tools/build/gen-font-header.py
 *   - 2 ondas assincronas estilo PSP (#4adede + #ff9f43->#9b6bff) em loop row-major otimizado
 *   - Audio nativo ALSA direto para DAC ESS ES9018K2M com SFX estilo PS5
 *   - Deep Sleep real (inclusive em jogo) com restauracao de volume do DAC
 *   - Persistencia atomica em /data/ultraos.cfg e /data/favorites.txt
 *   - Tela integrada de Diagnostico & Controles (evdev + mira TMR)
 */

#define _DEFAULT_SOURCE
#define ULTRAOS_VER "0.4.3"

#include "ultraos_audio.h"
#include "ultraos_font.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <linux/reboot.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define LW 1600
#define LH 1440

#define RGB(r, g, b) (0xFF000000u | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))
#define RGBA(r, g, b, a) (((uint32_t)(a) << 24) | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

#define MAX_FILES 1024
#define MAX_FAVS  256
#define MAX_NAME  96

#define ICON_SZ 116
#define DIAL_SZ 168

#define CAT_COUNT 5
enum {
    CAT_JOGOS = 0,
    CAT_PORTS,
    CAT_MUSICA,
    CAT_CONQUISTAS,
    CAT_SISTEMA
};

static const char *CAT_LABELS[CAT_COUNT] = {
    "JOGOS", "PORTS", "MÚSICA", "CONQUISTAS", "SISTEMA"
};

static const uint32_t CAT_ACCENTS[CAT_COUNT] = {
    RGB(74, 222, 222),  /* JOGOS: ciano */
    RGB(56, 189, 248),  /* PORTS: azul eletrico */
    RGB(255, 159, 67),  /* MUSICA: ambar Hi-Fi */
    RGB(250, 204, 21),  /* CONQUISTAS: ouro */
    RGB(167, 139, 250)  /* SISTEMA: violeta */
};

enum {
    VIEW_XMB = 0,
    VIEW_ROMS,
    VIEW_DIAG,
    VIEW_QUICK,
    VIEW_WIFI,
    VIEW_OTA,
    VIEW_OSK
};

enum {
    OSK_WIFI_PASS = 0,
    OSK_WIFI_SSID,
    OSK_OTA_TOKEN
};

enum {
    BG_NONE = 0,
    BG_WIFI_SCAN,
    BG_WIFI_CONN,
    BG_WIFI_TOGGLE,
    BG_OTA_CHECK,
    BG_OTA_INSTALL,
    BG_OTA_LOCAL,
    BG_OTA_ROLLBACK
};

#define MAX_WIFI_APS 64
typedef struct {
    int bars;
    int dbm;
    int secured;
    char ssid[64];
} wifi_ap_t;

enum {
    B_UP = 0, B_DN, B_LT, B_RT,
    B_A, B_B, B_X, B_Y,
    B_L1, B_L2, B_R1, B_R2,
    B_SEL, B_STA, B_HOME, B_MENU,
    B_VOLP, B_VOLM, B_L3, B_PWR,
    B_COUNT
};

static const char *BTN_LABELS[B_COUNT] = {
    "UP", "DN", "LT", "RT",
    "A", "B", "X", "Y",
    "L1", "L2", "R1", "R2",
    "SEL", "STA", "HOME", "MENU",
    "VOL+", "VOL-", "L3", "PWR"
};

typedef struct {
    const char *name;
    const char *dir;
    const char *dir_alt1;
    const char *dir_alt2;
    const char *badge;
    const char *meta;
    const char *core_primary;
    const char *core_primary_label;
    const char *core_alt;
    const char *core_alt_label;
    uint32_t accent;
    int is_pico8;
    int is_cd;
    int analog_dpad;
    int active_core;
    int count;
    char resolved_dir[48];
} platform_t;

static platform_t g_platforms[] = {
    { "Dreamcast",        "dreamcast",    "dc",         NULL,          "DC",  "60 FPS · 1600×1440", "flycast_libretro.so",         "Flycast",          "flycast2021_libretro.so",  "Flycast 2021",  RGB(74, 222, 222),  0, 1, 0, 0, 0, "" },
    { "Sega Saturn",      "saturn",       "segasaturn", NULL,          "SAT", "60 FPS · 1600×1440", "yabasanshiro_libretro.so",    "YabaSanshiro",     NULL,                       NULL,            RGB(74, 222, 222),  0, 1, 0, 0, 0, "" },
    { "Nintendo 64",      "n64",          NULL,         NULL,          "N64", "60 FPS · 1600×1440", "mupen64plus_next_libretro.so","Mupen64Plus-Next", "parallel_n64_libretro.so", "ParaLLEl N64",  RGB(255, 159, 67),  0, 0, 0, 0, 0, "" },
    { "PlayStation",      "psx",          "ps1",        "playstation", "PS1", "60 FPS · 1600×1440", "pcsx_rearmed_libretro.so",    "PCSX-ReARMed",     "swanstation_libretro.so",  "SwanStation",   RGB(155, 107, 255), 0, 1, 0, 0, 0, "" },
    { "PSP",              "psp",          NULL,         NULL,          "PSP", "60 FPS · 1600×1440", "standalone:ppsspp",           "PPSSPP",           NULL,                       NULL,            RGB(74, 222, 222),  0, 1, 0, 0, 0, "" },
    { "Nintendo DS",      "nds",          NULL,         NULL,          "NDS", "60 FPS · 1600×1440", "melondsds_libretro.so",       "melonDS DS",       "melonds_libretro.so",      "melonDS",       RGB(110, 247, 178), 0, 0, 0, 0, 0, "" },
    { "PICO-8",           "pico8",        "pico-8",     NULL,          "P8",  "60 FPS · 128×128",   "fake08_libretro.so",          "Fake-08",          "native:pico8",             "PICO-8 Nativo", RGB(244, 114, 182), 1, 0, 1, 0, 0, "" },
    { "Game Boy Advance", "gba",          NULL,         NULL,          "GBA", "60 FPS · 240×160",   "mgba_libretro.so",            "mGBA",             "gpsp_libretro.so",         "gpSP",          RGB(155, 107, 255), 0, 0, 1, 0, 0, "" },
    { "SNES",             "snes",         "sfc",        NULL,          "SFC", "60 FPS · 256×224",   "snes9x_libretro.so",          "Snes9x",           "bsnes_libretro.so",        "bsnes",         RGB(167, 139, 250), 0, 0, 1, 0, 0, "" },
    { "Mega Drive",       "megadrive",    "genesis",    "md",          "MD",  "60 FPS · 320×224",   "genesis_plus_gx_libretro.so", "Genesis Plus GX",  "picodrive_libretro.so",    "PicoDrive",     RGB(255, 159, 67),  0, 0, 1, 0, 0, "" },
    { "Sega CD",          "segacd",       "megacd",     NULL,          "SCD", "60 FPS · 320×224",   "genesis_plus_gx_libretro.so", "Genesis Plus GX",  "picodrive_libretro.so",    "PicoDrive",     RGB(74, 222, 222),  0, 1, 1, 0, 0, "" },
    { "Sega 32X",         "sega32x",      "32x",        NULL,          "32X", "60 FPS · 320×224",   "picodrive_libretro.so",       "PicoDrive",        NULL,                       NULL,            RGB(244, 114, 182), 0, 0, 1, 0, 0, "" },
    { "Arcade (FBNeo)",   "fbneo",        "arcade",     "mame",        "ARC", "60 FPS · ARCADE",    "fbneo_libretro.so",           "FBNeo",            "mame2003_plus_libretro.so","MAME 2003+",    RGB(250, 204, 21),  0, 0, 1, 0, 0, "" },
    { "Neo Geo",          "neogeo",       NULL,         NULL,          "NEO", "60 FPS · 320×224",   "fbneo_libretro.so",           "FBNeo",            "geolith_libretro.so",      "Geolith",       RGB(251, 146, 60),  0, 0, 1, 0, 0, "" },
    { "PC Engine",        "pcengine",     "pce",        "tg16",        "PCE", "60 FPS · 256×240",   "beetle_pce_fast_libretro.so", "Beetle PCE Fast",  "beetle_pce_libretro.so",   "Beetle PCE",    RGB(110, 247, 178), 0, 1, 1, 0, 0, "" },
    { "NES",              "nes",          "fc",         NULL,          "NES", "60 FPS · 256×240",   "fceumm_libretro.so",          "FCEUmm",           "nestopia_libretro.so",     "Nestopia",      RGB(248, 113, 113), 0, 0, 1, 0, 0, "" },
    { "Master System",    "mastersystem", "sms",        NULL,          "SMS", "60 FPS · 256×192",   "genesis_plus_gx_libretro.so", "Genesis Plus GX",  "smsplus_libretro.so",      "SMS Plus",      RGB(56, 189, 248),  0, 0, 1, 0, 0, "" },
    { "Game Boy Color",   "gbc",          NULL,         NULL,          "GBC", "60 FPS · 160×144",   "gambatte_libretro.so",        "Gambatte",         "sameboy_libretro.so",      "SameBoy",       RGB(163, 230, 53),  0, 0, 1, 0, 0, "" },
    { "Game Boy",         "gb",           NULL,         NULL,          "GB",  "60 FPS · 160×144",   "gambatte_libretro.so",        "Gambatte",         "sameboy_libretro.so",      "SameBoy",       RGB(110, 247, 178), 0, 0, 1, 0, 0, "" },
    { "Game Gear",        "gamegear",     "gg",         NULL,          "GG",  "60 FPS · 160×144",   "genesis_plus_gx_libretro.so", "Genesis Plus GX",  "gearsystem_libretro.so",   "Gearsystem",    RGB(52, 211, 153),  0, 0, 1, 0, 0, "" },
};
#define PLATFORM_COUNT ((int)(sizeof(g_platforms) / sizeof(g_platforms[0])))

static const char *active_core_spec(const platform_t *p) {
    return (p->active_core && p->core_alt) ? p->core_alt : p->core_primary;
}

static const char *active_core_label(const platform_t *p) {
    return (p->active_core && p->core_alt_label) ? p->core_alt_label : p->core_primary_label;
}

static const char *platform_dir_name(const platform_t *p) {
    return p->resolved_dir[0] ? p->resolved_dir : p->dir;
}

typedef struct {
    int brightness_pct; /* 10..100 */
    int volume_pct;     /* 0..100 */
    int sfx_mode;       /* 0=Mudo, 1=Baixo, 2=Ligado */
    int wave_mode;      /* 0=Desligado, 1=Suave, 2=Medio, 3=Intenso */
    int perf_mode;      /* 0=Equilibrado, 1=Economia, 2=Performance */
    int ra_mode;        /* 0=Softcore, 1=Hardcore */
} config_t;

typedef struct {
    char name[MAX_NAME];
    int is_dir;
    int is_action;
} file_item_t;

typedef struct {
    int buttons[B_COUNT];
    int prev_buttons[B_COUNT];
    int press_count[B_COUNT];
    int stick_x;
    int stick_y;
    int stick_dir_x;
    int stick_dir_y;
    double repeat_at[4]; /* UP, DN, LT, RT */

    int view;
    int prev_view;
    int cat;
    int prev_cat;
    float cat_trans;
    int sel[CAT_COUNT];
    int scroll[CAT_COUNT];
    int rom_sel;
    int rom_scroll;
    char rom_subpath[256];
    int quick_sel;

    config_t cfg;
    int cfg_dirty;
    int offline_mock;

    file_item_t rom_files[MAX_FILES];
    int rom_count;
    file_item_t port_files[MAX_FILES];
    int port_count;
    file_item_t music_files[MAX_FILES];
    int music_count;
    char favs[MAX_FAVS][140];
    int fav_count;

    int pending_launch;
    int launch_plat_idx;
    char launch_rom_path[512];
    char launch_rom_name[MAX_NAME];

    int temp_mc;
    int bat_pct;
    char bat_status[24];
    char emmc_wr[32];
    char stock_status[24];
    char ra_stock_status[24];
    char last_launch[96];
    char data_fs[48];
    char audio_info[96];
    char clock_str[16];
    int max_backlight;
    int cur_backlight;

    double hold_sel_sta;
    double hold_pwr;
    int pwr_down_seen;
    double pwr_press_time;
    double pwr_cooldown_until;

    char toast[96];
    double toast_until;
    float wave_boost;

    /* Wi-Fi */
    char wifi_state[24];
    char wifi_ssid[64];
    char wifi_ip[32];
    char wifi_msg[96];
    int wifi_signal;
    int wifi_bars;
    wifi_ap_t wifi_aps[MAX_WIFI_APS];
    int wifi_ap_count;
    int wifi_sel;
    int wifi_scroll;

    /* OTA */
    char ota_state[24];
    char ota_latest[32];
    char ota_asset[64];
    char ota_msg[96];
    long ota_size;
    int ota_progress;
    int ota_has_backup;
    int ota_has_token;
    int ota_sel;

    /* Teclado Virtual (OSK) */
    int osk_purpose;
    int osk_return_view;
    char osk_title[96];
    char osk_buf[128];
    char osk_pending_ssid[64];
    int osk_row;
    int osk_col;
    int osk_page; /* 0=abc, 1=ABC, 2=!@# */
    int osk_mask;

    /* Worker assincrono */
    pid_t bg_pid;
    int bg_kind;
} app_t;

static volatile sig_atomic_t g_running = 1;
static uint32_t g_bg[LW * LH];
static uint32_t g_canvas[LW * LH];
static uint32_t g_fb_row32[LW];
static uint16_t g_fb_row16[LW];

static uint32_t g_cat_icons[CAT_COUNT][ICON_SZ * ICON_SZ];
static uint32_t g_dial_halo[DIAL_SZ * DIAL_SZ];

static void on_signal(int sig) {
    (void)sig;
    g_running = 0;
}

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void copy_str(char *dst, size_t sz, const char *src) {
    if (sz == 0) return;
    size_t i = 0;
    while (i + 1 < sz && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int read_text_file(const char *path, char *buf, size_t len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, len - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = '\0';
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) {
        buf[--n] = '\0';
    }
    return 0;
}

static int write_text_file(const char *path, const char *text) {
    int fd = open(path, O_WRONLY | O_TRUNC);
    if (fd < 0) return -1;
    size_t len = strlen(text);
    ssize_t w = write(fd, text, len);
    close(fd);
    return (w == (ssize_t)len) ? 0 : -1;
}

static int write_int_file(const char *path, int val) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%d\n", val);
    return write_text_file(path, buf);
}

static void silence_console_tty(int tty_fd) {
    static const char clr_seq[] = "\033[?25l\033[0;30;40m\033[2J\033[3J\033[H";
    (void)write_text_file("/proc/sys/kernel/printk", "0 0 0 0\n");
    if (tty_fd >= 0) {
        ssize_t wr = write(tty_fd, clr_seq, sizeof(clr_seq) - 1);
        (void)wr;
    } else {
        int fd = open("/dev/tty1", O_WRONLY | O_NOCTTY | O_CLOEXEC);
        if (fd >= 0) {
            ssize_t wr = write(fd, clr_seq, sizeof(clr_seq) - 1);
            (void)wr;
            close(fd);
        }
    }
}

static void show_toast(app_t *st, const char *msg, double dur_sec) {
    copy_str(st->toast, sizeof(st->toast), msg);
    st->toast_until = now_sec() + dur_sec;
}

/* ---------------- UTF-8 e Fontes Anti-Aliased ---------------- */

static uint32_t next_utf8(const char **sp) {
    const unsigned char *s = (const unsigned char *)(*sp);
    if (*s == 0) return 0;
    if (*s < 0x80) { (*sp)++; return *s; }
    if ((*s & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(*s & 0x1F) << 6) | (uint32_t)(s[1] & 0x3F);
        (*sp) += 2;
        return cp;
    }
    if ((*s & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(*s & 0x0F) << 12) |
                      ((uint32_t)(s[1] & 0x3F) << 6) |
                      (uint32_t)(s[2] & 0x3F);
        (*sp) += 3;
        return cp;
    }
    if ((*s & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 &&
        (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(*s & 0x07) << 18) |
                      ((uint32_t)(s[1] & 0x3F) << 12) |
                      ((uint32_t)(s[2] & 0x3F) << 6) |
                      (uint32_t)(s[3] & 0x3F);
        (*sp) += 4;
        return cp;
    }
    (*sp)++;
    return '?';
}

static const uf_glyph_t *find_glyph(const uf_font_t *f, uint32_t cp) {
    int lo = 0, hi = f->glyph_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint32_t gcp = f->glyphs[mid].codepoint;
        if (gcp == cp) return &f->glyphs[mid];
        if (gcp < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return (cp != '?') ? find_glyph(f, '?') : &f->glyphs[0];
}

static inline uint32_t blend_px(uint32_t dst, uint8_t r, uint8_t g, uint8_t b, int alpha) {
    if (alpha <= 0) return dst;
    if (alpha >= 255) return RGB(r, g, b);
    uint32_t a = (uint32_t)alpha;
    uint32_t inv = 255u - a;
    uint32_t dr = (dst >> 16) & 0xFFu;
    uint32_t dg = (dst >> 8) & 0xFFu;
    uint32_t db = dst & 0xFFu;
    uint32_t rr = (dr * inv + (uint32_t)r * a + 128u) >> 8;
    uint32_t rg = (dg * inv + (uint32_t)g * a + 128u) >> 8;
    uint32_t rb = (db * inv + (uint32_t)b * a + 128u) >> 8;
    if (rr > 255u) rr = 255u;
    if (rg > 255u) rg = 255u;
    if (rb > 255u) rb = 255u;
    return RGB(rr, rg, rb);
}

static int measure_utf8(const uf_font_t *f, const char *s) {
    int w = 0;
    while (*s) {
        uint32_t cp = next_utf8(&s);
        const uf_glyph_t *g = find_glyph(f, cp);
        if (g) w += g->xadvance;
    }
    return w;
}

static void draw_utf8(uint32_t *dst, const uf_font_t *f, int x, int y, const char *s, uint32_t col) {
    uint8_t cr = (uint8_t)((col >> 16) & 0xFFu);
    uint8_t cg = (uint8_t)((col >> 8) & 0xFFu);
    uint8_t cb = (uint8_t)(col & 0xFFu);
    int cx = x;
    while (*s) {
        uint32_t cp = next_utf8(&s);
        const uf_glyph_t *g = find_glyph(f, cp);
        if (!g) continue;
        if (g->w > 0 && g->h > 0) {
            const uint8_t *src = f->data + g->offset;
            int gx0 = cx + g->xoff;
            int gy0 = y + g->yoff;
            for (int ry = 0; ry < (int)g->h; ry++) {
                int py = gy0 + ry;
                if (py < 0 || py >= LH) continue;
                uint32_t *drow = dst + (size_t)py * LW;
                const uint8_t *srow = src + (size_t)ry * g->w;
                for (int rx = 0; rx < (int)g->w; rx++) {
                    int px = gx0 + rx;
                    if (px < 0 || px >= LW) continue;
                    uint8_t a = srow[rx];
                    if (a) drow[px] = blend_px(drow[px], cr, cg, cb, a);
                }
            }
        }
        cx += g->xadvance;
    }
}

static void draw_utf8_centered(uint32_t *dst, const uf_font_t *f, int x, int y, int w, int h, const char *s, uint32_t col) {
    int tw = measure_utf8(f, s);
    int ty = y + (h - f->line_height) / 2;
    draw_utf8(dst, f, x + (w - tw) / 2, ty, s, col);
}

static void draw_utf8_ellipsis(uint32_t *dst, const uf_font_t *f, int x, int y, int max_w, const char *s, uint32_t col) {
    if (measure_utf8(f, s) <= max_w) {
        draw_utf8(dst, f, x, y, s, col);
        return;
    }
    char tmp[160];
    copy_str(tmp, sizeof(tmp), s);
    size_t len = strlen(tmp);
    while (len > 1) {
        /* Recua ate inicio de codepoint UTF-8 */
        len--;
        while (len > 0 && ((unsigned char)tmp[len] & 0xC0) == 0x80) len--;
        char cand[164];
        memcpy(cand, tmp, len);
        memcpy(cand + len, "...", 4);
        if (measure_utf8(f, cand) <= max_w) {
            draw_utf8(dst, f, x, y, cand, col);
            return;
        }
    }
    draw_utf8(dst, f, x, y, "...", col);
}

/* ---------------- Primitivas Graficas ---------------- */

static void fill_rect(uint32_t *dst, int x, int y, int w, int h, uint32_t col) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LW) w = LW - x;
    if (y + h > LH) h = LH - y;
    if (w <= 0 || h <= 0) return;
    for (int j = y; j < y + h; j++) {
        uint32_t *row = dst + (size_t)j * LW + x;
        for (int i = 0; i < w; i++) row[i] = col;
    }
}

static void fill_rect_alpha(uint32_t *dst, int x, int y, int w, int h, uint32_t col, int alpha) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LW) w = LW - x;
    if (y + h > LH) h = LH - y;
    if (w <= 0 || h <= 0) return;
    uint8_t r = (uint8_t)((col >> 16) & 0xFFu);
    uint8_t g = (uint8_t)((col >> 8) & 0xFFu);
    uint8_t b = (uint8_t)(col & 0xFFu);
    for (int j = y; j < y + h; j++) {
        uint32_t *row = dst + (size_t)j * LW + x;
        for (int i = 0; i < w; i++) row[i] = blend_px(row[i], r, g, b, alpha);
    }
}

static void fill_round_rect_alpha(uint32_t *dst, int x, int y, int w, int h, int rad, uint32_t col, int alpha) {
    if (w <= 0 || h <= 0) return;
    if (rad > w / 2) rad = w / 2;
    if (rad > h / 2) rad = h / 2;
    uint8_t r = (uint8_t)((col >> 16) & 0xFFu);
    uint8_t g = (uint8_t)((col >> 8) & 0xFFu);
    uint8_t b = (uint8_t)(col & 0xFFu);

    for (int j = 0; j < h; j++) {
        int py = y + j;
        if (py < 0 || py >= LH) continue;
        int inset = 0;
        if (j < rad) {
            float dy = (float)(rad - j - 0.5f);
            float dx = sqrtf((float)(rad * rad) - dy * dy);
            inset = rad - (int)floorf(dx + 0.5f);
        } else if (j >= h - rad) {
            float dy = (float)(j - (h - rad) + 0.5f);
            float dx = sqrtf((float)(rad * rad) - dy * dy);
            inset = rad - (int)floorf(dx + 0.5f);
        }
        int x0 = x + inset;
        int x1 = x + w - inset;
        if (x0 < 0) x0 = 0;
        if (x1 > LW) x1 = LW;
        uint32_t *row = dst + (size_t)py * LW;
        for (int px = x0; px < x1; px++) {
            row[px] = blend_px(row[px], r, g, b, alpha);
        }
    }
}

static void draw_round_border(uint32_t *dst, int x, int y, int w, int h, int rad, int t, uint32_t col, int alpha) {
    uint8_t r = (uint8_t)((col >> 16) & 0xFFu);
    uint8_t g = (uint8_t)((col >> 8) & 0xFFu);
    uint8_t b = (uint8_t)(col & 0xFFu);
    float rf = (float)rad;
    for (int j = 0; j < h; j++) {
        int py = y + j;
        if (py < 0 || py >= LH) continue;
        uint32_t *row = dst + (size_t)py * LW;
        int in_band_y = (j < t || j >= h - t);
        for (int i = 0; i < w; i++) {
            int px = x + i;
            if (px < 0 || px >= LW) continue;
            int dx = 0, dy = 0;
            if (i < rad && j < rad) { dx = rad - i; dy = rad - j; }
            else if (i >= w - rad && j < rad) { dx = i - (w - rad - 1); dy = rad - j; }
            else if (i < rad && j >= h - rad) { dx = rad - i; dy = j - (h - rad - 1); }
            else if (i >= w - rad && j >= h - rad) { dx = i - (w - rad - 1); dy = j - (h - rad - 1); }

            if (dx > 0 || dy > 0) {
                float d = sqrtf((float)(dx * dx + dy * dy));
                if (d >= rf - (float)t - 0.5f && d <= rf + 0.5f) {
                    row[px] = blend_px(row[px], r, g, b, alpha);
                }
            } else if (in_band_y || i < t || i >= w - t) {
                row[px] = blend_px(row[px], r, g, b, alpha);
            }
        }
    }
}

static void draw_circle_aa(uint32_t *dst, int cx, int cy, float rad, uint32_t col, int alpha) {
    uint8_t r = (uint8_t)((col >> 16) & 0xFFu);
    uint8_t g = (uint8_t)((col >> 8) & 0xFFu);
    uint8_t b = (uint8_t)(col & 0xFFu);
    int ir = (int)ceilf(rad) + 1;
    for (int dy = -ir; dy <= ir; dy++) {
        int py = cy + dy;
        if (py < 0 || py >= LH) continue;
        for (int dx = -ir; dx <= ir; dx++) {
            int px = cx + dx;
            if (px < 0 || px >= LW) continue;
            float d = sqrtf((float)(dx * dx + dy * dy));
            if (d <= rad - 0.5f) {
                dst[(size_t)py * LW + px] = blend_px(dst[(size_t)py * LW + px], r, g, b, alpha);
            } else if (d < rad + 0.5f) {
                int a = (int)((rad + 0.5f - d) * (float)alpha);
                dst[(size_t)py * LW + px] = blend_px(dst[(size_t)py * LW + px], r, g, b, a);
            }
        }
    }
}

static void blit_rgba_alpha(uint32_t *dst, int dx, int dy, const uint32_t *src, int sw, int sh,
                            int alpha_mul, int tint_strength, uint32_t tint_col) {
    if (alpha_mul <= 0) return;
    if (alpha_mul > 255) alpha_mul = 255;
    if (tint_strength < 0) tint_strength = 0;
    if (tint_strength > 255) tint_strength = 255;

    uint8_t tr = (uint8_t)((tint_col >> 16) & 0xFFu);
    uint8_t tg = (uint8_t)((tint_col >> 8) & 0xFFu);
    uint8_t tb = (uint8_t)(tint_col & 0xFFu);
    for (int sy = 0; sy < sh; sy++) {
        int py = dy + sy;
        if (py < 0 || py >= LH) continue;
        uint32_t *drow = dst + (size_t)py * LW;
        const uint32_t *srow = src + (size_t)sy * sw;
        for (int sx = 0; sx < sw; sx++) {
            int px = dx + sx;
            if (px < 0 || px >= LW) continue;
            uint32_t p = srow[sx];
            int a = (int)((p >> 24) & 0xFFu);
            if (!a) continue;
            a = (a * alpha_mul) / 255;
            if (!a) continue;
            uint8_t r = (uint8_t)((p >> 16) & 0xFFu);
            uint8_t g = (uint8_t)((p >> 8) & 0xFFu);
            uint8_t b = (uint8_t)(p & 0xFFu);
            if (tint_strength > 0) {
                int inv = 255 - tint_strength;
                r = (uint8_t)(((int)r * inv + (int)tr * tint_strength) / 255);
                g = (uint8_t)(((int)g * inv + (int)tg * tint_strength) / 255);
                b = (uint8_t)(((int)b * inv + (int)tb * tint_strength) / 255);
            }
            drow[px] = blend_px(drow[px], r, g, b, a);
        }
    }
}

static void draw_bevel_panel(uint32_t *dst, int x, int y, int w, int h, int rad, uint32_t bg, int bg_alpha) {
    fill_round_rect_alpha(dst, x + 4, y + 6, w, h, rad, RGB(4, 6, 8), 115);
    fill_round_rect_alpha(dst, x, y, w, h, rad, bg, bg_alpha);
    draw_round_border(dst, x, y, w, h, rad, 2, RGB(78, 88, 102), 205);
    draw_round_border(dst, x + 2, y + 2, w - 4, h - 4, (rad > 2 ? rad - 2 : 0), 1, RGB(14, 17, 22), 190);
}

/* ---------------- Assets Procedurais (Chassi, Dial e Icones Metalicos) ---------------- */

static void build_background(void) {
    for (int y = 0; y < LH; y++) {
        double ty = (double)y / (double)(LH - 1);
        /* Grafite anodizado fosco #20242c -> #14171c -> #0d0f13 */
        double base_r = 32.0 - ty * 19.0;
        double base_g = 36.0 - ty * 21.0;
        double base_b = 43.0 - ty * 24.0;
        int grain = ((y * 37) % 5 == 0) ? 2 : (((y * 17) % 7 == 0) ? -2 : (((y * 11) % 3 == 0) ? 1 : 0));
        uint32_t *row = g_bg + (size_t)y * LW;
        for (int x = 0; x < LW; x++) {
            double nx = ((double)x - LW * 0.5) / (LW * 0.5);
            double ny = ((double)y - LH * 0.45) / (LH * 0.65);
            double vig = 1.0 - 0.22 * (nx * nx + ny * ny);
            if (vig < 0.72) vig = 0.72;
            int r = (int)(base_r * vig) + grain;
            int g = (int)(base_g * vig) + grain;
            int b = (int)(base_b * vig) + grain;
            if (r < 8) r = 8;
            if (r > 255) r = 255;
            if (g < 10) g = 10;
            if (g > 255) g = 255;
            if (b < 12) b = 12;
            if (b > 255) b = 255;
            row[x] = RGB(r, g, b);
        }
    }

    /* Deck superior segmentado Hi-Fi (y=0..146) */
    for (int y = 0; y < 146; y++) {
        double t = (double)y / 145.0;
        int r = (int)(36.0 - t * 14.0) + (((y * 13) % 5 == 0) ? 1 : 0);
        int g = (int)(40.0 - t * 15.0) + (((y * 13) % 5 == 0) ? 1 : 0);
        int b = (int)(47.0 - t * 16.0) + (((y * 13) % 5 == 0) ? 1 : 0);
        uint32_t *row = g_bg + (size_t)y * LW;
        uint32_t c = RGB(r, g, b);
        for (int x = 0; x < LW; x++) row[x] = c;
    }
    fill_rect(g_bg, 0, 146, LW, 2, RGB(10, 12, 16));
    fill_rect(g_bg, 0, 148, LW, 2, RGB(60, 68, 80));
    fill_rect(g_bg, 0, 150, LW, 1, RGB(16, 19, 25));

    /* Divisores verticais dos 4 modulos do deck */
    const int divs[3] = {418, 728, 1068};
    for (int i = 0; i < 3; i++) {
        fill_rect(g_bg, divs[i] - 1, 0, 2, 146, RGB(10, 12, 16));
        fill_rect(g_bg, divs[i] + 1, 0, 1, 146, RGB(66, 74, 86));
    }

    /* Modulo 1: Placa metalica escovada ULTRAOS com 4 rebites */
    fill_round_rect_alpha(g_bg, 38, 28, 342, 92, 14, RGB(8, 10, 14), 220);
    for (int y = 0; y < 86; y++) {
        double ty = (double)y / 85.0;
        int v = (int)(134.0 - ty * 36.0) + (((y * 19) % 3 == 0) ? 4 : -2);
        fill_rect(g_bg, 41, 30 + y, 336, 1, RGB(v, v + 6, v + 14));
    }
    draw_round_border(g_bg, 41, 30, 336, 86, 12, 2, RGB(44, 50, 58), 255);
    draw_round_border(g_bg, 43, 32, 332, 82, 10, 1, RGB(192, 200, 212), 140);
    const int rv_x[4] = {58, 360, 58, 360};
    const int rv_y[4] = {47, 47, 99, 99};
    for (int i = 0; i < 4; i++) {
        draw_circle_aa(g_bg, rv_x[i], rv_y[i], 6.0f, RGB(28, 32, 38), 255);
        draw_circle_aa(g_bg, rv_x[i] - 1, rv_y[i] - 1, 3.0f, RGB(96, 104, 116), 210);
    }

    /* Modulo 2: Moldura da barra espectral LED */
    draw_bevel_panel(g_bg, 444, 34, 258, 78, 12, RGB(12, 15, 20), 255);

    /* Modulo 3: Moldura OLED termica */
    draw_bevel_panel(g_bg, 754, 24, 288, 98, 14, RGB(8, 14, 17), 255);
    fill_round_rect_alpha(g_bg, 762, 32, 272, 82, 10, RGB(5, 10, 13), 255);

    /* Modulo 4: Moldura OLED status */
    draw_bevel_panel(g_bg, 1094, 24, 480, 98, 14, RGB(10, 14, 19), 240);
}

static void build_dial_halo(void) {
    int c = DIAL_SZ / 2;
    for (int y = 0; y < DIAL_SZ; y++) {
        for (int x = 0; x < DIAL_SZ; x++) {
            float dx = (float)(x - c);
            float dy = (float)(y - c);
            float d = sqrtf(dx * dx + dy * dy);
            float ang = atan2f(dy, dx);
            /* Degrade ciano (esquerda) -> ambar (direita) */
            float mix = 0.5f + 0.5f * cosf(ang);
            float hr = 74.0f * (1.0f - mix) + 255.0f * mix;
            float hg = 222.0f * (1.0f - mix) + 159.0f * mix;
            float hb = 222.0f * (1.0f - mix) + 67.0f * mix;

            if (d >= 57.0f && d <= 83.0f) {
                float glow = 1.0f - fabsf(d - 63.5f) / 18.0f;
                if (glow < 0.0f) glow = 0.0f;
                glow = powf(glow, 1.8f);
                int a = (int)(glow * 235.0f);
                if (d >= 59.5f && d <= 66.5f) a = 250;
                g_dial_halo[y * DIAL_SZ + x] = RGBA((uint8_t)hr, (uint8_t)hg, (uint8_t)hb, (uint8_t)a);
            } else if (d < 57.0f) {
                /* Disco metalico escovado radialmente */
                float sheen = 0.5f + 0.5f * cosf(ang * 2.0f - 0.8f);
                float rim = (d > 51.0f) ? 0.62f : 1.0f;
                float edge = (d > 54.0f) ? (1.0f - (d - 54.0f) / 3.0f) : 1.0f;
                int base = (int)((64.0f + sheen * 56.0f + (1.0f - d / 57.0f) * 28.0f) * rim);
                int ring = (d > 46.0f && d < 48.0f) ? -14 : (((int)d % 4 == 0) ? 5 : 0);
                int r = base + ring;
                int g = base + ring + 4;
                int b = base + ring + 10;
                if (r < 0) r = 0;
                if (r > 235) r = 235;
                if (g < 0) g = 0;
                if (g > 240) g = 240;
                if (b < 0) b = 0;
                if (b > 248) b = 248;
                g_dial_halo[y * DIAL_SZ + x] = RGBA(r, g, b, (uint8_t)(edge * 245.0f));
            } else {
                g_dial_halo[y * DIAL_SZ + x] = 0;
            }
        }
    }
}

static void icon_px(uint32_t *buf, int x, int y, uint32_t col) {
    if (x < 0 || x >= ICON_SZ || y < 0 || y >= ICON_SZ) return;
    buf[y * ICON_SZ + x] = col;
}

static void icon_rect(uint32_t *buf, int x, int y, int w, int h, uint32_t c_top, uint32_t c_bot) {
    for (int j = 0; j < h; j++) {
        float t = (h > 1) ? (float)j / (float)(h - 1) : 0.0f;
        uint8_t r = (uint8_t)(((c_top >> 16) & 0xFF) * (1.0f - t) + ((c_bot >> 16) & 0xFF) * t);
        uint8_t g = (uint8_t)(((c_top >> 8) & 0xFF) * (1.0f - t) + ((c_bot >> 8) & 0xFF) * t);
        uint8_t b = (uint8_t)((c_top & 0xFF) * (1.0f - t) + (c_bot & 0xFF) * t);
        for (int i = 0; i < w; i++) icon_px(buf, x + i, y + j, RGBA(r, g, b, 255));
    }
}

static void icon_circle(uint32_t *buf, int cx, int cy, float rad, uint32_t col) {
    int ir = (int)ceilf(rad) + 1;
    uint8_t src_a = (uint8_t)((col >> 24) & 0xFFu);
    for (int dy = -ir; dy <= ir; dy++) {
        for (int dx = -ir; dx <= ir; dx++) {
            float d = sqrtf((float)(dx * dx + dy * dy));
            if (d <= rad + 0.5f) {
                if (src_a == 0) {
                    if (d <= rad) icon_px(buf, cx + dx, cy + dy, 0);
                } else {
                    float aa = (d <= rad - 0.5f) ? 1.0f : (rad + 0.5f - d);
                    uint8_t a = (uint8_t)(aa * (float)src_a);
                    if (a > 8) icon_px(buf, cx + dx, cy + dy, (col & 0x00FFFFFFu) | ((uint32_t)a << 24));
                }
            }
        }
    }
}

static void icon_cube(uint32_t *buf, int cx, int cy, int s) {
    /* Cubo isometrico metalico chanfrado */
    for (int y = -s; y <= s; y++) {
        for (int x = -s; x <= s; x++) {
            int ax = abs(x);
            if (y <= 0 && ax <= s && (-y) <= s && (ax + (-y) * 2) <= s * 2) {
                int top_y = cy - s / 2 + y / 2;
                int top_x = cx + x;
                if (y <= 0 && (ax / 2 + abs(y + s / 2)) <= s / 2) {
                    (void)top_y; (void)top_x;
                }
            }
        }
    }
    /* Desenho exato das 3 faces do cubo */
    int hw = s, hh = s / 2, h = s;
    for (int y = -hh; y <= hh; y++) {
        int span = (hw * (hh - abs(y))) / hh;
        for (int x = -span; x <= span; x++) {
            int v = 198 - (y + hh) * 30 / (2 * hh + 1);
            icon_px(buf, cx + x, cy - hh + y, RGBA(v, v + 6, v + 14, 255));
        }
    }
    for (int x = -hw; x <= 0; x++) {
        int y0 = (hw + x) * hh / hw;
        for (int y = 0; y < h; y++) {
            int v = 148 - y * 28 / h;
            icon_px(buf, cx + x, cy - hh + y0 + y, RGBA(v, v + 5, v + 12, 255));
        }
    }
    for (int x = 1; x <= hw; x++) {
        int y0 = (hw - x) * hh / hw;
        for (int y = 0; y < h; y++) {
            int v = 96 - y * 22 / h;
            icon_px(buf, cx + x, cy - hh + y0 + y, RGBA(v, v + 5, v + 12, 255));
        }
    }
}

static void build_cat_icons(void) {
    memset(g_cat_icons, 0, sizeof(g_cat_icons));

    /* 0: JOGOS — Controle/disco metalico minimalista */
    uint32_t *g = g_cat_icons[CAT_JOGOS];
    icon_circle(g, 38, 60, 20.0f, RGBA(180, 188, 200, 255));
    icon_circle(g, 78, 60, 20.0f, RGBA(158, 166, 178, 255));
    icon_rect(g, 38, 40, 40, 32, RGBA(196, 204, 214, 255), RGBA(130, 138, 150, 255));
    icon_rect(g, 34, 51, 16, 6, RGBA(32, 38, 46, 255), RGBA(22, 26, 32, 255));
    icon_rect(g, 39, 46, 6, 16, RGBA(32, 38, 46, 255), RGBA(22, 26, 32, 255));
    icon_circle(g, 76, 51, 4.0f, RGBA(74, 222, 222, 255));
    icon_circle(g, 83, 58, 4.0f, RGBA(255, 159, 67, 255));
    icon_circle(g, 76, 65, 4.0f, RGBA(220, 226, 236, 255));
    icon_circle(g, 69, 58, 4.0f, RGBA(155, 107, 255, 255));

    /* 1: PORTS — 3 cubos isometricos (igual ao mockup!) */
    uint32_t *p = g_cat_icons[CAT_PORTS];
    icon_cube(p, 58, 36, 19);
    icon_cube(p, 38, 68, 19);
    icon_cube(p, 78, 68, 19);

    /* 2: MUSICA — Colcheia dupla metalica */
    uint32_t *m = g_cat_icons[CAT_MUSICA];
    icon_rect(m, 42, 26, 9, 58, RGBA(210, 218, 228, 255), RGBA(126, 136, 150, 255));
    icon_rect(m, 80, 19, 9, 56, RGBA(210, 218, 228, 255), RGBA(126, 136, 150, 255));
    for (int x = 42; x <= 88; x++) {
        int y0 = 26 - (x - 42) * 8 / 46;
        icon_rect(m, x, y0, 1, 12, RGBA(222, 228, 238, 255), RGBA(150, 158, 172, 255));
    }
    icon_circle(m, 37, 83, 12.0f, RGBA(200, 208, 220, 255));
    icon_circle(m, 75, 76, 12.0f, RGBA(184, 194, 206, 255));

    /* 3: CONQUISTAS — Trofeu metalico */
    uint32_t *t = g_cat_icons[CAT_CONQUISTAS];
    for (int y = 26; y <= 62; y++) {
        float ty = (float)(y - 26) / 36.0f;
        int hw = (int)(26.0f * (1.0f - 0.55f * ty * ty));
        int v = (int)(218.0f - ty * 72.0f);
        for (int x = -hw; x <= hw; x++) {
            float sh = 1.0f - 0.25f * fabsf((float)x / (float)(hw + 1));
            icon_px(t, 58 + x, y, RGBA((int)(v * sh), (int)((v + 4) * sh), (int)((v + 12) * sh), 255));
        }
    }
    /* Alcas */
    icon_circle(t, 30, 42, 10.0f, RGBA(168, 176, 190, 255));
    icon_circle(t, 30, 42, 6.0f, RGBA(0, 0, 0, 0));
    icon_circle(t, 86, 42, 10.0f, RGBA(168, 176, 190, 255));
    icon_circle(t, 86, 42, 6.0f, RGBA(0, 0, 0, 0));
    icon_rect(t, 52, 62, 12, 18, RGBA(170, 178, 190, 255), RGBA(116, 124, 138, 255));
    icon_rect(t, 38, 80, 40, 10, RGBA(194, 202, 214, 255), RGBA(112, 120, 134, 255));

    /* 4: SISTEMA — Engrenagem metalica */
    uint32_t *s = g_cat_icons[CAT_SISTEMA];
    for (int y = 0; y < ICON_SZ; y++) {
        for (int x = 0; x < ICON_SZ; x++) {
            float dx = (float)(x - 58);
            float dy = (float)(y - 58);
            float d = sqrtf(dx * dx + dy * dy);
            float ang = atan2f(dy, dx);
            float tooth = cosf(ang * 8.0f);
            float outer = (tooth > 0.25f) ? 40.0f : 31.0f;
            if (d <= outer && d >= 14.0f) {
                float grad = 1.0f - (float)(y - 20) / 80.0f;
                int v = (int)(120.0f + grad * 90.0f);
                if (v < 88) v = 88;
                if (v > 224) v = 224;
                s[y * ICON_SZ + x] = RGBA(v, v + 5, v + 12, 255);
            }
        }
    }
}

/* ---------------- Persistencia (/data/ultraos.cfg & favorites.txt) ---------------- */

static void apply_perf_mode(int mode, int offline) {
    if (offline) return;
    const char *gov = (mode == 1) ? "powersave" : ((mode == 2) ? "performance" : "schedutil");
    write_text_file("/sys/devices/system/cpu/cpufreq/policy0/scaling_governor", gov);
    write_text_file("/sys/devices/system/cpu/cpufreq/policy4/scaling_governor", gov);
}

static void apply_backlight_pct(app_t *st, int pct) {
    if (pct < 10) pct = 10;
    if (pct > 100) pct = 100;
    st->cfg.brightness_pct = pct;
    int maxb = (st->max_backlight > 0) ? st->max_backlight : 255;
    int raw = (pct * maxb + 50) / 100;
    if (raw < 10) raw = 10;
    if (raw > maxb) raw = maxb;
    st->cur_backlight = raw;
    if (!st->offline_mock) {
        write_int_file("/sys/class/backlight/backlight/brightness", raw);
    }
}

static void load_config(app_t *st) {
    st->cfg.brightness_pct = 75;
    st->cfg.volume_pct = 65;
    st->cfg.sfx_mode = 2;
    st->cfg.wave_mode = 2;
    st->cfg.perf_mode = 0;
    st->cfg.ra_mode = 0;
    for (int i = 0; i < PLATFORM_COUNT; i++) g_platforms[i].active_core = 0;

    if (st->offline_mock) return;

    FILE *fp = fopen("/data/ultraos.cfg", "r");
    if (!fp) return;
    char line[128];
    while (fgets(line, sizeof(line), fp)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        int v = atoi(eq + 1);
        if (strcmp(line, "brightness_pct") == 0) st->cfg.brightness_pct = v;
        else if (strcmp(line, "volume_pct") == 0) st->cfg.volume_pct = v;
        else if (strcmp(line, "sfx_mode") == 0) st->cfg.sfx_mode = v;
        else if (strcmp(line, "wave_mode") == 0) st->cfg.wave_mode = v;
        else if (strcmp(line, "perf_mode") == 0) st->cfg.perf_mode = v;
        else if (strcmp(line, "ra_mode") == 0) st->cfg.ra_mode = v;
        else if (strncmp(line, "core_", 5) == 0) {
            const char *sys = line + 5;
            for (int i = 0; i < PLATFORM_COUNT; i++) {
                if (strcmp(sys, g_platforms[i].dir) == 0) {
                    g_platforms[i].active_core = (v && g_platforms[i].core_alt) ? 1 : 0;
                    break;
                }
            }
        }
    }
    fclose(fp);

    if (st->cfg.brightness_pct < 10) st->cfg.brightness_pct = 10;
    if (st->cfg.brightness_pct > 100) st->cfg.brightness_pct = 100;
    if (st->cfg.volume_pct < 0) st->cfg.volume_pct = 0;
    if (st->cfg.volume_pct > 100) st->cfg.volume_pct = 100;
    if (st->cfg.sfx_mode < 0 || st->cfg.sfx_mode > 2) st->cfg.sfx_mode = 2;
    if (st->cfg.wave_mode < 0 || st->cfg.wave_mode > 3) st->cfg.wave_mode = 2;
    if (st->cfg.perf_mode < 0 || st->cfg.perf_mode > 2) st->cfg.perf_mode = 0;
    if (st->cfg.ra_mode < 0 || st->cfg.ra_mode > 1) st->cfg.ra_mode = 0;
}

static void save_config(app_t *st) {
    if (st->offline_mock) { st->cfg_dirty = 0; return; }
    const char *tmp = "/data/ultraos.cfg.tmp";
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    char buf[1024];
    int off = snprintf(buf, sizeof(buf),
                       "brightness_pct=%d\nvolume_pct=%d\nsfx_mode=%d\n"
                       "wave_mode=%d\nperf_mode=%d\nra_mode=%d\n",
                       st->cfg.brightness_pct, st->cfg.volume_pct,
                       st->cfg.sfx_mode, st->cfg.wave_mode,
                       st->cfg.perf_mode, st->cfg.ra_mode);
    if (off < 0) off = 0;
    for (int i = 0; i < PLATFORM_COUNT && (size_t)off + 32 < sizeof(buf); i++) {
        if (g_platforms[i].core_alt) {
            int n = snprintf(buf + off, sizeof(buf) - (size_t)off,
                             "core_%s=%d\n", g_platforms[i].dir, g_platforms[i].active_core ? 1 : 0);
            if (n > 0 && (size_t)(off + n) < sizeof(buf)) off += n;
        }
    }
    if (write(fd, buf, (size_t)off) == off) {
        fsync(fd);
        close(fd);
        rename(tmp, "/data/ultraos.cfg");
    } else {
        close(fd);
    }
    st->cfg_dirty = 0;
}

static void load_favorites(app_t *st) {
    st->fav_count = 0;
    if (st->offline_mock) return;
    FILE *fp = fopen("/data/favorites.txt", "r");
    if (!fp) return;
    char line[140];
    while (fgets(line, sizeof(line), fp) && st->fav_count < MAX_FAVS) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        if (l > 0) copy_str(st->favs[st->fav_count++], sizeof(st->favs[0]), line);
    }
    fclose(fp);
}

static void save_favorites(const app_t *st) {
    if (st->offline_mock) return;
    const char *tmp = "/data/favorites.txt.tmp";
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    for (int i = 0; i < st->fav_count; i++) {
        size_t l = strlen(st->favs[i]);
        if (write(fd, st->favs[i], l) != (ssize_t)l || write(fd, "\n", 1) != 1) break;
    }
    fsync(fd);
    close(fd);
    rename(tmp, "/data/favorites.txt");
}

static int is_favorite(const app_t *st, const char *dir, const char *name) {
    char key[140];
    snprintf(key, sizeof(key), "%s/%s", dir, name);
    for (int i = 0; i < st->fav_count; i++) {
        if (strcmp(st->favs[i], key) == 0) return 1;
    }
    return 0;
}

static int toggle_favorite(app_t *st, const char *dir, const char *name) {
    char key[140];
    snprintf(key, sizeof(key), "%s/%s", dir, name);
    for (int i = 0; i < st->fav_count; i++) {
        if (strcmp(st->favs[i], key) == 0) {
            for (int j = i; j + 1 < st->fav_count; j++) {
                copy_str(st->favs[j], sizeof(st->favs[0]), st->favs[j + 1]);
            }
            st->fav_count--;
            save_favorites(st);
            return 0;
        }
    }
    if (st->fav_count < MAX_FAVS) {
        copy_str(st->favs[st->fav_count++], sizeof(st->favs[0]), key);
        save_favorites(st);
        return 1;
    }
    return 0;
}

/* ---------------- Scanner de Arquivos (/mnt/sd) ---------------- */

static int has_ext_ci(const char *name, const char *ext) {
    size_t nl = strlen(name);
    size_t el = strlen(ext);
    if (nl < el) return 0;
    return strcasecmp(name + nl - el, ext) == 0;
}

static int is_state_file(const char *name) {
    if (has_ext_ci(name, ".state")) return 1;
    const char *dot = strrchr(name, '.');
    if (dot && strncasecmp(dot, ".state", 6) == 0 && dot[6] != '\0') {
        const char *p = dot + 6;
        while (*p && isdigit((unsigned char)*p)) p++;
        if (*p == '\0') return 1;
    }
    return 0;
}

static int cmp_file_item(const void *a, const void *b) {
    const file_item_t *fa = (const file_item_t *)a;
    const file_item_t *fb = (const file_item_t *)b;
    if (fa->is_dir != fb->is_dir) return fb->is_dir - fa->is_dir;
    return strcasecmp(fa->name, fb->name);
}

static int is_ignored_rom_dir(const char *nm) {
    return (nm[0] == '.' ||
            strcasecmp(nm, "images") == 0 ||
            strcasecmp(nm, "manuals") == 0 ||
            strcasecmp(nm, "videos") == 0 ||
            strcasecmp(nm, "media") == 0 ||
            strcasecmp(nm, "bios") == 0);
}

static int is_valid_rom(const char *name, int is_pico8, int is_cd, int has_cd_desc) {
    if (name[0] == '.') return 0;
    if (is_pico8) {
        return has_ext_ci(name, ".p8") || has_ext_ci(name, ".p8.png");
    }
    if (strcasecmp(name, "gamelist.xml") == 0) return 0;
    if (has_ext_ci(name, ".xml") || has_ext_ci(name, ".txt") ||
        has_ext_ci(name, ".md")  || has_ext_ci(name, ".png") ||
        has_ext_ci(name, ".jpg") || has_ext_ci(name, ".jpeg") ||
        has_ext_ci(name, ".srm") || has_ext_ci(name, ".sav") ||
        is_state_file(name)      || has_ext_ci(name, ".mp4") ||
        has_ext_ci(name, ".cfg") || has_ext_ci(name, ".ini") ||
        has_ext_ci(name, ".pdf") || has_ext_ci(name, ".nfo") ||
        has_ext_ci(name, ".db")  || has_ext_ci(name, ".lpl") ||
        has_ext_ci(name, ".sbi") || has_ext_ci(name, ".sub") ||
        has_ext_ci(name, ".ccd")) {
        return 0;
    }
    if (is_cd && has_cd_desc &&
        (has_ext_ci(name, ".bin") || has_ext_ci(name, ".img"))) {
        return 0;
    }
    return 1;
}

static int scan_rom_dir(const char *path, int is_pico8, int is_cd, file_item_t *out, int max_out) {
    DIR *d = opendir(path);
    if (!d) return 0;

    int has_cd_desc = 0;
    struct dirent *ent;
    if (is_cd) {
        while ((ent = readdir(d)) != NULL) {
            const char *nm = ent->d_name;
            if (nm[0] == '.') continue;
            if (has_ext_ci(nm, ".cue") || has_ext_ci(nm, ".gdi") ||
                has_ext_ci(nm, ".chd") || has_ext_ci(nm, ".m3u")) {
                has_cd_desc = 1;
                break;
            }
        }
        rewinddir(d);
    }

    int n = 0;
    while ((ent = readdir(d)) != NULL && n < max_out) {
        const char *nm = ent->d_name;
        if (nm[0] == '.') continue;

        char full[768];
        int written = snprintf(full, sizeof(full), "%s/%s", path, nm);
        if (written < 0 || (size_t)written >= sizeof(full)) continue;

        struct stat stbuf;
        int is_d = 0;
        if (stat(full, &stbuf) == 0 && S_ISDIR(stbuf.st_mode)) {
            if (is_ignored_rom_dir(nm)) continue;
            is_d = 1;
        } else {
            if (!is_valid_rom(nm, is_pico8, is_cd, has_cd_desc)) continue;
        }

        copy_str(out[n].name, sizeof(out[n].name), nm);
        out[n].is_dir = is_d;
        out[n].is_action = 0;
        n++;
    }
    closedir(d);
    if (n > 1) qsort(out, (size_t)n, sizeof(file_item_t), cmp_file_item);
    return n;
}

static int scan_folder(const char *path, file_item_t *out, int max_out, int mode) {
    /* mode: 2=ports, 3=music */
    DIR *d = opendir(path);
    if (!d) return 0;
    int n = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && n < max_out) {
        const char *nm = ent->d_name;
        if (nm[0] == '.') continue;
        if (mode == 2) {
            if (!has_ext_ci(nm, ".sh")) {
                char sub[512];
                snprintf(sub, sizeof(sub), "%s/%s", path, nm);
                struct stat stbuf;
                if (stat(sub, &stbuf) != 0 || !S_ISDIR(stbuf.st_mode)) continue;
            }
        } else if (mode == 3) {
            if (!(has_ext_ci(nm, ".flac") || has_ext_ci(nm, ".wav") ||
                  has_ext_ci(nm, ".mp3")  || has_ext_ci(nm, ".ogg") ||
                  has_ext_ci(nm, ".m4a")  || has_ext_ci(nm, ".dsf"))) {
                continue;
            }
        }
        copy_str(out[n].name, sizeof(out[n].name), nm);
        out[n].is_dir = 0;
        out[n].is_action = 0;
        n++;
    }
    closedir(d);
    if (n > 1) qsort(out, (size_t)n, sizeof(file_item_t), cmp_file_item);
    return n;
}

static void scan_all_media(app_t *st) {
    if (st->offline_mock) {
        for (int i = 0; i < PLATFORM_COUNT; i++) {
            g_platforms[i].count = 0;
            copy_str(g_platforms[i].resolved_dir, sizeof(g_platforms[i].resolved_dir), g_platforms[i].dir);
        }
        g_platforms[0].count = 14;
        g_platforms[1].count = 23;
        g_platforms[2].count = 18;
        g_platforms[3].count = 31;
        g_platforms[4].count = 12;
        g_platforms[5].count = 9;
        g_platforms[6].count = 42; /* PICO-8 */
        g_platforms[7].count = 65;
        g_platforms[8].count = 88;
        st->port_count = 1;
        copy_str(st->port_files[0].name, MAX_NAME, "PortMaster (chega na fase 0.5)");
        st->port_files[0].is_action = 1;
        st->music_count = 1;
        copy_str(st->music_files[0].name, MAX_NAME, "Testar DAC ESS ES9018K2M");
        st->music_files[0].is_action = 1;
        return;
    }

    static file_item_t tmp[MAX_FILES];
    char path[256];
    for (int i = 0; i < PLATFORM_COUNT; i++) {
        platform_t *p = &g_platforms[i];
        const char *cands[3] = { p->dir, p->dir_alt1, p->dir_alt2 };
        const char *chosen = p->dir;
        int chosen_cnt = 0;
        int found_dir = 0;
        for (int c = 0; c < 3; c++) {
            if (!cands[c]) continue;
            snprintf(path, sizeof(path), "/mnt/sd/roms/%s", cands[c]);
            struct stat stbuf;
            if (stat(path, &stbuf) != 0 || !S_ISDIR(stbuf.st_mode)) continue;
            int cnt = scan_rom_dir(path, p->is_pico8, p->is_cd, tmp, MAX_FILES);
            if (!found_dir) {
                chosen = cands[c];
                chosen_cnt = cnt;
                found_dir = 1;
            }
            if (cnt > 0) {
                chosen = cands[c];
                chosen_cnt = cnt;
                break;
            }
        }
        copy_str(p->resolved_dir, sizeof(p->resolved_dir), chosen);
        p->count = chosen_cnt;
    }

    st->port_count = 1;
    copy_str(st->port_files[0].name, MAX_NAME, "PortMaster (fase 0.5)");
    st->port_files[0].is_action = 1;
    int pc = scan_folder("/mnt/sd/ports", st->port_files + 1, MAX_FILES - 1, 2);
    st->port_count += pc;

    st->music_count = 1;
    copy_str(st->music_files[0].name, MAX_NAME, "Testar DAC ESS ES9018K2M");
    st->music_files[0].is_action = 1;
    int mc = scan_folder("/mnt/sd/music", st->music_files + 1, MAX_FILES - 1, 3);
    st->music_count += mc;
}

static void open_platform_roms(app_t *st, int p_idx, int reset_sub) {
    if (st->offline_mock) return;
    platform_t *p = &g_platforms[p_idx];
    if (reset_sub) st->rom_subpath[0] = '\0';

    char path[512];
    if (st->rom_subpath[0]) {
        snprintf(path, sizeof(path), "/mnt/sd/roms/%s/%s", platform_dir_name(p), st->rom_subpath);
    } else {
        snprintf(path, sizeof(path), "/mnt/sd/roms/%s", platform_dir_name(p));
    }
    st->rom_count = scan_rom_dir(path, p->is_pico8, p->is_cd, st->rom_files, MAX_FILES);
    if (!st->rom_subpath[0]) {
        p->count = st->rom_count;
    }
    st->rom_sel = 0;
    st->rom_scroll = 0;
    st->view = VIEW_ROMS;
}

/* ---------------- Telemetria, Wi-Fi e OTA ---------------- */

static void trim_crlf(char *s) {
    size_t l = strlen(s);
    while (l > 0 && (s[l - 1] == '\n' || s[l - 1] == '\r' || s[l - 1] == ' ')) {
        s[--l] = '\0';
    }
}

static void refresh_wifi_status(app_t *st) {
    if (st->offline_mock) {
        if (!st->wifi_state[0]) {
            copy_str(st->wifi_state, sizeof(st->wifi_state), "CONNECTED");
            copy_str(st->wifi_ssid, sizeof(st->wifi_ssid), "Casa_5G");
            copy_str(st->wifi_ip, sizeof(st->wifi_ip), "192.168.0.42");
            copy_str(st->wifi_msg, sizeof(st->wifi_msg), "Conectado");
            st->wifi_signal = -52;
            st->wifi_bars = 4;
        }
        return;
    }

    FILE *fp = fopen("/run/ultraos-wifi.status", "r");
    if (!fp) {
        if (!st->wifi_state[0]) {
            copy_str(st->wifi_state, sizeof(st->wifi_state), "DISCONNECTED");
            copy_str(st->wifi_msg, sizeof(st->wifi_msg), "Aguardando driver Wi-Fi...");
        }
        return;
    }
    char line[160];
    while (fgets(line, sizeof(line), fp)) {
        trim_crlf(line);
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *v = eq + 1;
        if (strcmp(line, "STATE") == 0) copy_str(st->wifi_state, sizeof(st->wifi_state), v);
        else if (strcmp(line, "SSID") == 0) copy_str(st->wifi_ssid, sizeof(st->wifi_ssid), v);
        else if (strcmp(line, "IP") == 0) copy_str(st->wifi_ip, sizeof(st->wifi_ip), v);
        else if (strcmp(line, "SIGNAL") == 0) st->wifi_signal = atoi(v);
        else if (strcmp(line, "BARS") == 0) st->wifi_bars = atoi(v);
        else if (strcmp(line, "MSG") == 0) copy_str(st->wifi_msg, sizeof(st->wifi_msg), v);
    }
    fclose(fp);
    if (st->wifi_bars < 0) st->wifi_bars = 0;
    if (st->wifi_bars > 4) st->wifi_bars = 4;
}

static void refresh_wifi_scan(app_t *st) {
    if (st->offline_mock) return;
    FILE *fp = fopen("/run/ultraos-wifi.scan", "r");
    if (!fp) return;
    int n = 0;
    char line[160];
    while (fgets(line, sizeof(line), fp) && n < MAX_WIFI_APS) {
        trim_crlf(line);
        char *p1 = strchr(line, '|');
        if (!p1) continue;
        *p1++ = '\0';
        char *p2 = strchr(p1, '|');
        if (!p2) continue;
        *p2++ = '\0';
        char *p3 = strchr(p2, '|');
        if (!p3) continue;
        *p3++ = '\0';
        if (!*p3) continue;
        st->wifi_aps[n].bars = atoi(line);
        st->wifi_aps[n].dbm = atoi(p1);
        st->wifi_aps[n].secured = (strcmp(p2, "WPA") == 0) ? 1 : 0;
        copy_str(st->wifi_aps[n].ssid, sizeof(st->wifi_aps[n].ssid), p3);
        n++;
    }
    fclose(fp);
    st->wifi_ap_count = n;
}

static void refresh_ota_status(app_t *st) {
    if (st->offline_mock) {
        if (!st->ota_state[0]) {
            copy_str(st->ota_state, sizeof(st->ota_state), "IDLE");
            copy_str(st->ota_msg, sizeof(st->ota_msg), "Pronto para verificar atualizações");
        }
        return;
    }

    FILE *fp = fopen("/run/ultraos-ota.status", "r");
    if (!fp) {
        if (!st->ota_state[0]) {
            copy_str(st->ota_state, sizeof(st->ota_state), "IDLE");
            copy_str(st->ota_msg, sizeof(st->ota_msg), "Pronto para verificar atualizações");
        }
        st->ota_has_backup = (access("/boot/ultraos/backup/rootfs.squashfs.prev", F_OK) == 0 ||
                              access("/boot/ultraos/backup/initrd.uimg", F_OK) == 0) ? 1 : 0;
        struct stat sb;
        st->ota_has_token = (stat("/data/ota-token.txt", &sb) == 0 && sb.st_size > 0) ? 1 : 0;
        return;
    }
    char line[192];
    while (fgets(line, sizeof(line), fp)) {
        trim_crlf(line);
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *v = eq + 1;
        if (strcmp(line, "STATE") == 0) copy_str(st->ota_state, sizeof(st->ota_state), v);
        else if (strcmp(line, "LATEST") == 0) copy_str(st->ota_latest, sizeof(st->ota_latest), v);
        else if (strcmp(line, "ASSET") == 0) copy_str(st->ota_asset, sizeof(st->ota_asset), v);
        else if (strcmp(line, "SIZE") == 0) st->ota_size = atol(v);
        else if (strcmp(line, "PROGRESS") == 0) st->ota_progress = atoi(v);
        else if (strcmp(line, "HAS_BACKUP") == 0) st->ota_has_backup = atoi(v);
        else if (strcmp(line, "HAS_TOKEN") == 0) st->ota_has_token = atoi(v);
        else if (strcmp(line, "MSG") == 0) copy_str(st->ota_msg, sizeof(st->ota_msg), v);
    }
    fclose(fp);
    if (st->ota_progress < 0) st->ota_progress = 0;
    if (st->ota_progress > 100) st->ota_progress = 100;
}

static void save_ota_token(app_t *st, const char *tok) {
    if (st->offline_mock) return;
    if (!tok || !tok[0]) {
        unlink("/data/ota-token.txt");
        sync();
        st->ota_has_token = 0;
        show_toast(st, "Token OTA removido (modo público)", 2.0);
        return;
    }
    const char *tmp = "/data/ota-token.txt.tmp";
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        show_toast(st, "Falha ao salvar token OTA", 2.0);
        return;
    }
    size_t l = strlen(tok);
    if (write(fd, tok, l) == (ssize_t)l && write(fd, "\n", 1) == 1) {
        fsync(fd);
        close(fd);
        rename(tmp, "/data/ota-token.txt");
        sync();
        st->ota_has_token = 1;
        show_toast(st, "Token OTA salvo em /data/ota-token.txt", 2.0);
    } else {
        close(fd);
        unlink(tmp);
        show_toast(st, "Erro de escrita ao salvar token", 2.0);
    }
}

static int start_bg_task(app_t *st, int kind, const char *bin, const char *a1, const char *a2, const char *a3) {
    if (st->offline_mock) return 0;
    if (st->bg_pid > 0) {
        show_toast(st, "Aguarde a tarefa atual terminar...", 1.6);
        return -1;
    }
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, 0);
            dup2(devnull, 1);
            dup2(devnull, 2);
            if (devnull > 2) close(devnull);
        }
        char *const argv[] = {
            (char *)bin,
            (char *)a1,
            (char *)a2,
            (char *)a3,
            NULL
        };
        execv(bin, argv);
        _exit(127);
    }
    if (pid < 0) {
        show_toast(st, "Falha ao iniciar tarefa em background", 2.0);
        return -1;
    }
    setpgid(pid, pid);
    st->bg_pid = pid;
    st->bg_kind = kind;
    return 0;
}

static void poll_bg_task(app_t *st) {
    if (st->bg_pid <= 0) return;
    int ws = 0;
    pid_t w = waitpid(st->bg_pid, &ws, WNOHANG);
    if (w == 0) return;

    int kind = st->bg_kind;
    st->bg_pid = 0;
    st->bg_kind = BG_NONE;
    int ok = (w > 0 && WIFEXITED(ws) && WEXITSTATUS(ws) == 0);

    if (kind == BG_WIFI_SCAN) {
        refresh_wifi_scan(st);
        refresh_wifi_status(st);
        if (ok) {
            ultraos_audio_play(SFX_CHIME);
            char msg[64];
            snprintf(msg, sizeof(msg), "%d rede(s) encontrada(s)", st->wifi_ap_count);
            show_toast(st, msg, 2.0);
        } else {
            ultraos_audio_play(SFX_BACK);
            show_toast(st, st->wifi_msg[0] ? st->wifi_msg : "Falha ao buscar redes Wi-Fi", 2.4);
        }
    } else if (kind == BG_WIFI_CONN) {
        refresh_wifi_status(st);
        if (ok) {
            ultraos_audio_play(SFX_CHIME);
            char msg[96];
            snprintf(msg, sizeof(msg), "Conectado: %.32s (%.24s)", st->wifi_ssid, st->wifi_ip);
            show_toast(st, msg, 2.5);
        } else {
            ultraos_audio_play(SFX_BACK);
            show_toast(st, st->wifi_msg[0] ? st->wifi_msg : "Falha ao conectar Wi-Fi", 2.8);
        }
    } else if (kind == BG_WIFI_TOGGLE) {
        refresh_wifi_status(st);
        ultraos_audio_play(ok ? SFX_ITEM_MOVE : SFX_BACK);
        show_toast(st, st->wifi_msg[0] ? st->wifi_msg : "Wi-Fi atualizado", 1.8);
    } else if (kind == BG_OTA_CHECK || kind == BG_OTA_INSTALL || kind == BG_OTA_LOCAL || kind == BG_OTA_ROLLBACK) {
        refresh_ota_status(st);
        ultraos_audio_play(ok ? SFX_CHIME : SFX_BACK);
        show_toast(st, st->ota_msg[0] ? st->ota_msg : (ok ? "Operação OTA concluída" : "Erro no OTA"), 3.0);
    }
}

static void refresh_telemetry(app_t *st) {
    ultraos_audio_get_info(st->audio_info, sizeof(st->audio_info));
    if (!st->last_launch[0]) {
        copy_str(st->last_launch, sizeof(st->last_launch), "Nenhum jogo aberto");
    }
    refresh_wifi_status(st);
    refresh_ota_status(st);

    if (st->offline_mock) {
        st->temp_mc = 34200;
        st->bat_pct = 88;
        copy_str(st->bat_status, sizeof(st->bat_status), "Discharging");
        copy_str(st->emmc_wr, sizeof(st->emmc_wr), "0");
        copy_str(st->stock_status, sizeof(st->stock_status), "RO MOUNTED");
        copy_str(st->ra_stock_status, sizeof(st->ra_stock_status), "OK");
        copy_str(st->data_fs, sizeof(st->data_fs), "vfat (/boot/ultraos-data)");
        copy_str(st->clock_str, sizeof(st->clock_str), "19:42");
        st->max_backlight = 255;
        st->cur_backlight = 191;
        return;
    }

    char buf[256];
    if (read_text_file("/sys/class/thermal/thermal_zone0/temp", buf, sizeof(buf)) == 0) {
        st->temp_mc = atoi(buf);
    }
    if (read_text_file("/sys/class/power_supply/battery/capacity", buf, sizeof(buf)) == 0) {
        st->bat_pct = atoi(buf);
    }
    if (read_text_file("/sys/class/power_supply/battery/status", buf, sizeof(buf)) == 0) {
        copy_str(st->bat_status, sizeof(st->bat_status), buf);
    }
    if (read_text_file("/sys/block/mmcblk0/stat", buf, sizeof(buf)) == 0) {
        char *p = buf;
        int field = 0;
        char tok[32] = "?";
        while (*p) {
            while (*p == ' ' || *p == '\t') p++;
            if (!*p) break;
            char *s = p;
            while (*p && *p != ' ' && *p != '\t') p++;
            field++;
            if (field == 7) {
                size_t l = (size_t)(p - s);
                if (l >= sizeof(tok)) l = sizeof(tok) - 1;
                memcpy(tok, s, l);
                tok[l] = '\0';
                break;
            }
        }
        copy_str(st->emmc_wr, sizeof(st->emmc_wr), tok);
    }
    copy_str(st->stock_status, sizeof(st->stock_status),
             (access("/stock/etc/os-release", R_OK) == 0) ? "RO MOUNTED" : "ABSENT");
    copy_str(st->ra_stock_status, sizeof(st->ra_stock_status),
             (access("/stock/usr/bin/retroarch", X_OK) == 0) ? "OK" : "AUSENTE");

    if (read_text_file("/sys/class/backlight/backlight/max_brightness", buf, sizeof(buf)) == 0) {
        int m = atoi(buf);
        if (m > 0) st->max_backlight = m;
    }
    if (read_text_file("/sys/class/backlight/backlight/brightness", buf, sizeof(buf)) == 0) {
        st->cur_backlight = atoi(buf);
    }
    if (read_text_file("/run/ultraos-boot.log", buf, sizeof(buf)) == 0) {
        char *line = strstr(buf, "DATA_FS=");
        if (line) {
            line += 8;
            char *nl = strchr(line, '\n');
            if (nl) *nl = '\0';
            copy_str(st->data_fs, sizeof(st->data_fs), line);
        }
    }

    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    snprintf(st->clock_str, sizeof(st->clock_str), "%02d:%02d", tmv.tm_hour, tmv.tm_min);
}

/* ---------------- Renderizacao: Ondas PSP e Componentes ---------------- */

static void draw_psp_waves(uint32_t *dst, double t, int wave_mode, float boost) {
    if (wave_mode <= 0) return;
    float intensity = (wave_mode == 1) ? 0.55f : ((wave_mode == 3) ? 1.40f : 1.0f);
    intensity += boost * 0.25f;

    /* LUTs de alfa (256 niveis) evitando fabs/ramificacoes por pixel */
    uint8_t lut1[256], lut2[256];
    for (int i = 0; i < 256; i++) {
        float u = (float)i * (1.0f / 255.0f);
        float a1 = (u < 0.025f) ? 185.0f : ((u < 0.055f) ? 95.0f : ((1.0f - fabsf(u - 0.16f) * 1.18f) * 54.0f));
        float a2 = (u < 0.026f) ? 180.0f : ((u < 0.056f) ? 92.0f : ((1.0f - fabsf(u - 0.14f) * 1.22f) * 52.0f));
        int v1 = (int)(a1 * intensity);
        int v2 = (int)(a2 * intensity);
        lut1[i] = (uint8_t)(v1 < 0 ? 0 : (v1 > 220 ? 220 : v1));
        lut2[i] = (uint8_t)(v2 < 0 ? 0 : (v2 > 220 ? 220 : v2));
    }

    static int y1_top[LW], y1_bot[LW], y2_top[LW], y2_bot[LW];
    static float y1_start[LW], y1_scale[LW], y2_start[LW], y2_scale[LW];
    static uint8_t w2r[LW], w2g[LW], w2b[LW];

    int min_y = LH - 105;
    int max_y = 360;
    const float two_pi = 2.0f * (float)M_PI;
    const float tf = (float)t;

    for (int x = 0; x < LW; x++) {
        float nx = (float)x * (1.0f / (float)LW);

        float y1c = (float)LH * 0.62f
            + sinf(nx * two_pi * 1.06f + tf * 0.58f + 0.3f) * 116.0f
            + sinf(nx * two_pi * 2.08f - tf * 0.34f + 1.1f) * 32.0f;
        float th1 = 165.0f + sinf(nx * two_pi * 1.32f + tf * 0.41f) * 52.0f;
        float s1 = y1c - th1 * 0.5f;
        int t1 = (int)s1;
        int b1 = (int)(y1c + th1 * 0.5f);
        if (t1 < 360) t1 = 360;
        if (b1 > LH - 105) b1 = LH - 105;
        y1_top[x] = t1;
        y1_bot[x] = b1;
        y1_start[x] = s1;
        y1_scale[x] = 255.0f / th1;
        if (t1 < min_y) min_y = t1;
        if (b1 > max_y) max_y = b1;

        float y2c = (float)LH * 0.67f
            + sinf(nx * two_pi * 0.90f - tf * 0.47f + 2.4f) * 110.0f
            + sinf(nx * two_pi * 1.72f + tf * 0.66f + 1.6f) * 34.0f;
        float th2 = 148.0f + sinf(nx * two_pi * 1.14f - tf * 0.31f + 0.9f) * 44.0f;
        float s2 = y2c - th2 * 0.5f;
        int t2 = (int)s2;
        int b2 = (int)(y2c + th2 * 0.5f);
        if (t2 < 360) t2 = 360;
        if (b2 > LH - 105) b2 = LH - 105;
        y2_top[x] = t2;
        y2_bot[x] = b2;
        y2_start[x] = s2;
        y2_scale[x] = 255.0f / th2;
        w2r[x] = (uint8_t)(255.0f * (1.0f - nx) + 155.0f * nx);
        w2g[x] = (uint8_t)(159.0f * (1.0f - nx) + 107.0f * nx);
        w2b[x] = (uint8_t)(67.0f * (1.0f - nx) + 255.0f * nx);
        if (t2 < min_y) min_y = t2;
        if (b2 > max_y) max_y = b2;
    }

    /* Varredura row-major (sequencial em memoria / cache L1) */
    for (int y = min_y; y <= max_y; y++) {
        uint32_t *row = dst + (size_t)y * LW;
        float yf = (float)y;
        for (int x = 0; x < LW; x++) {
            uint32_t px = row[x];
            if (y >= y1_top[x] && y <= y1_bot[x]) {
                int idx = (int)((yf - y1_start[x]) * y1_scale[x]);
                if (idx < 0) idx = 0;
                else if (idx > 255) idx = 255;
                uint8_t a = lut1[idx];
                if (a > 0) px = blend_px(px, 74, 222, 222, a);
            }
            if (y >= y2_top[x] && y <= y2_bot[x]) {
                int idx = (int)((yf - y2_start[x]) * y2_scale[x]);
                if (idx < 0) idx = 0;
                else if (idx > 255) idx = 255;
                uint8_t a = lut2[idx];
                if (a > 0) px = blend_px(px, w2r[x], w2g[x], w2b[x], a);
            }
            row[x] = px;
        }
    }
}

static void draw_header_dynamic(uint32_t *dst, const app_t *st, double t, float peak) {
    /* Modulo 1: Texto gravado ULTRAOS + carimbo de versao */
    draw_utf8_centered(dst, &UF_XL, 46, 36, 326, 56, "ULTRAOS", RGB(22, 26, 33));
    draw_utf8_centered(dst, &UF_SM, 46, 86, 326, 26, ULTRAOS_VER " · GKD ULTRA", RGB(42, 48, 56));

    /* Modulo 2: Barra espectral LED de 8 segmentos */
    const uint32_t spec[8] = {
        RGB(126, 249, 255), RGB(56, 189, 248), RGB(52, 211, 153), RGB(163, 230, 53),
        RGB(250, 204, 21),  RGB(251, 146, 60), RGB(244, 114, 182), RGB(167, 139, 250)
    };
    for (int i = 0; i < 8; i++) {
        int sx = 457 + i * 29;
        float wave = 0.5f + 0.5f * sinf((float)t * 3.8f + (float)i * 0.72f);
        int bright = (int)(168.0f + wave * 32.0f + peak * 55.0f);
        if (bright > 255) bright = 255;
        fill_round_rect_alpha(dst, sx, 46, 24, 54, 4, spec[i], bright);
        fill_rect_alpha(dst, sx + 2, 48, 20, 8, RGB(255, 255, 255), 55);
    }

    /* Modulo 3: OLED termico (thermal_zone0) */
    char tbuf[32];
    snprintf(tbuf, sizeof(tbuf), "%.1f°C", (double)st->temp_mc / 1000.0);
    draw_utf8_centered(dst, &UF_XL, 766, 34, 264, 58, tbuf, RGB(110, 247, 178));
    for (int i = 0; i < 9; i++) {
        int h = (i % 3 == 0) ? 14 : 9;
        fill_rect(dst, 782 + i * 9, 108 - h, 4, h, RGB(58, 126, 102));
        fill_rect(dst, 938 + i * 9, 108 - h, 4, h, RGB(58, 126, 102));
    }

    /* Modulo 4: Wi-Fi ao vivo, Bateria, Volume e Relogio */
    int is_conn = (strcmp(st->wifi_state, "CONNECTED") == 0);
    int is_conn_ing = (strcmp(st->wifi_state, "CONNECTING") == 0);
    int pulse_bar = ((int)(t * 4.0)) % 4;
    for (int i = 0; i < 4; i++) {
        int bh = 12 + i * 8;
        uint32_t wcol = RGB(68, 78, 92);
        if (is_conn && i < st->wifi_bars) {
            wcol = RGB(74, 222, 222);
        } else if (is_conn_ing && i <= pulse_bar) {
            wcol = RGB(255, 159, 67);
        }
        fill_rect(dst, 1122 + i * 12, 90 - bh, 7, bh, wcol);
    }
    draw_round_border(dst, 1188, 56, 58, 32, 5, 2, RGB(110, 247, 178), 255);
    fill_rect(dst, 1246, 65, 6, 14, RGB(110, 247, 178));
    int bars = (st->bat_pct + 12) / 25;
    if (bars < 0) bars = 0;
    if (bars > 4) bars = 4;
    for (int i = 0; i < 4; i++) {
        fill_rect(dst, 1194 + i * 12, 62, 9, 20,
                  (i < bars) ? RGB(110, 247, 178) : RGB(32, 46, 42));
    }
    char bbuf[24];
    snprintf(bbuf, sizeof(bbuf), "%d%%", st->bat_pct);
    draw_utf8(dst, &UF_MD, 1268, 58, bbuf, RGB(110, 247, 178));
    if (strcmp(st->bat_status, "Charging") == 0) {
        draw_utf8(dst, &UF_SM, 1268, 86, "CHG", RGB(255, 159, 67));
    }

    char vbuf[24];
    snprintf(vbuf, sizeof(vbuf), "V%d", st->cfg.volume_pct);
    draw_utf8(dst, &UF_SM, 1368, 62, vbuf, (st->cfg.volume_pct > 0) ? RGB(74, 222, 222) : RGB(244, 114, 182));

    draw_utf8(dst, &UF_MD, 1460, 58, st->clock_str, RGB(224, 232, 242));
}

static void draw_xmb_bar(uint32_t *dst, const app_t *st) {
    /* 5 categorias limpas centradas horizontalmente */
    const int xs[CAT_COUNT] = { 280, 540, 800, 1060, 1320 };
    const int cy = 276;

    /* Fade out rapido do seletor na categoria anterior */
    if (st->cat_trans < 0.35f && st->prev_cat != st->cat &&
        st->prev_cat >= 0 && st->prev_cat < CAT_COUNT) {
        int out_a = (int)((1.0f - st->cat_trans / 0.35f) * 255.0f);
        if (out_a > 0) {
            blit_rgba_alpha(dst, xs[st->prev_cat] - DIAL_SZ / 2, cy - DIAL_SZ / 2,
                            g_dial_halo, DIAL_SZ, DIAL_SZ, out_a, 0, 0);
        }
    }

    /* Aparecimento rapido com piscada e leve brilho na cor da nova categoria */
    float u = (st->cat_trans <= 0.18f) ? 0.0f : ((st->cat_trans - 0.18f) / 0.82f);
    if (u > 1.0f) u = 1.0f;
    float in_mul = u * 2.2f;
    if (in_mul > 1.0f) in_mul = 1.0f;
    int in_a = (int)(in_mul * 255.0f);
    float flash = (u > 0.0f && u < 1.0f) ? powf(sinf(u * (float)M_PI), 1.25f) : 0.0f;
    uint32_t active_col = CAT_ACCENTS[st->cat];

    /* Aura e anel de brilho na cor da nova categoria */
    int aura_a = (int)(24.0f + flash * 125.0f);
    draw_circle_aa(dst, xs[st->cat], cy, 88.0f, active_col, aura_a);
    if (flash > 0.02f) {
        draw_circle_aa(dst, xs[st->cat], cy, 66.0f, active_col, (int)(flash * 165.0f));
    }

    if (in_a > 0) {
        blit_rgba_alpha(dst, xs[st->cat] - DIAL_SZ / 2, cy - DIAL_SZ / 2,
                        g_dial_halo, DIAL_SZ, DIAL_SZ, in_a,
                        (int)(flash * 120.0f), active_col);
    }

    for (int i = 0; i < CAT_COUNT; i++) {
        int active = (i == st->cat);
        if (active) {
            int icon_tint = (int)(45.0f + flash * 135.0f);
            blit_rgba_alpha(dst, xs[i] - ICON_SZ / 2, cy - ICON_SZ / 2,
                            g_cat_icons[i], ICON_SZ, ICON_SZ,
                            255, icon_tint, active_col);
        } else {
            blit_rgba_alpha(dst, xs[i] - ICON_SZ / 2, cy - ICON_SZ / 2,
                            g_cat_icons[i], ICON_SZ, ICON_SZ,
                            255, 0, 0);
        }
        uint32_t lcol = active ? RGB(244, 248, 252) : RGB(154, 166, 182);
        draw_utf8_centered(dst, &UF_MD, xs[i] - 120, 368, 240, 34, CAT_LABELS[i], lcol);
    }

    /* Micro linha separadora discreta */
    fill_rect_alpha(dst, 60, 422, LW - 120, 2, RGB(70, 82, 98), 110);
}

static void draw_led_meter(uint32_t *dst, int x, int y, int w, int segs, int filled) {
    int gap = 5;
    int sw = (w - gap * (segs - 1)) / segs;
    for (int i = 0; i < segs; i++) {
        float t = (float)i / (float)(segs - 1);
        uint8_t r, g, b;
        if (t < 0.5f) {
            float k = t * 2.0f;
            r = (uint8_t)(74 * (1 - k) + 110 * k);
            g = (uint8_t)(222 * (1 - k) + 247 * k);
            b = (uint8_t)(222 * (1 - k) + 140 * k);
        } else {
            float k = (t - 0.5f) * 2.0f;
            r = (uint8_t)(110 * (1 - k) + 255 * k);
            g = (uint8_t)(247 * (1 - k) + 159 * k);
            b = (uint8_t)(140 * (1 - k) + 67 * k);
        }
        uint32_t col = (i < filled) ? RGB(r, g, b) : RGB(30, 36, 44);
        fill_round_rect_alpha(dst, x + i * (sw + gap), y, sw, 26, 3, col, 255);
    }
}

static void draw_list_row(uint32_t *dst, int x, int y, int w, int h, const char *label, const char *badge, int focused, uint32_t accent) {
    if (focused) {
        draw_bevel_panel(dst, x, y, w, h, 14, RGB(26, 31, 39), 232);
        /* Filete lateral esquerdo luminoso ciano -> ambar */
        for (int j = 0; j < h - 24; j++) {
            float t = (float)j / (float)(h - 25);
            uint8_t r = (uint8_t)(74 * (1 - t) + 255 * t);
            uint8_t g = (uint8_t)(222 * (1 - t) + 159 * t);
            uint8_t b = (uint8_t)(222 * (1 - t) + 67 * t);
            fill_rect(dst, x + 5, y + 12 + j, 7, 1, RGB(r, g, b));
        }
        int max_lw = badge ? (w - 196) : (w - 64);
        draw_utf8_ellipsis(dst, &UF_LG, x + 34, y + (h - UF_LG.line_height) / 2, max_lw, label, RGB(114, 240, 240));
        if (badge && *badge) {
            draw_bevel_panel(dst, x + w - 146, y + 18, 126, h - 36, 10, RGB(14, 18, 24), 245);
            draw_utf8_centered(dst, &UF_SM, x + w - 146, y + 18, 126, h - 36, badge, accent);
        }
    } else {
        int max_lw = badge ? (w - 180) : (w - 64);
        draw_utf8_ellipsis(dst, &UF_LG, x + 34, y + (h - UF_LG.line_height) / 2, max_lw, label, RGB(224, 232, 242));
        if (badge && *badge) {
            draw_utf8_centered(dst, &UF_SM, x + w - 140, y + 18, 120, h - 36, badge, RGB(150, 162, 178));
        }
    }
}

static void draw_showcase_art(uint32_t *dst, int x, int y, int w, int h, const char *big_badge, const char *sub_line, uint32_t accent) {
    /* Moldura chanfrada com parafusos nos cantos (limpa, sem ondas internas) */
    draw_bevel_panel(dst, x, y, w, h, 14, RGB(12, 16, 22), 255);
    fill_round_rect_alpha(dst, x + 16, y + 16, w - 32, h - 32, 10, RGB(18, 24, 33), 255);

    /* Gradiente sutil vertical */
    for (int py = y + 20; py < y + h - 20; py++) {
        float ty = (float)(py - (y + 20)) / (float)(h - 40);
        int r = (int)(22.0f - ty * 8.0f);
        int g = (int)(30.0f - ty * 12.0f);
        int b = (int)(42.0f - ty * 16.0f);
        fill_rect(dst, x + 20, py, w - 40, 1, RGB(r, g, b));
    }

    /* Parafusos de canto */
    const int cx[4] = { x + 34, x + w - 34, x + 34, x + w - 34 };
    const int cy[4] = { y + 34, y + 34, y + h - 34, y + h - 34 };
    for (int i = 0; i < 4; i++) {
        draw_circle_aa(dst, cx[i], cy[i], 7.0f, RGB(52, 60, 72), 255);
        draw_circle_aa(dst, cx[i] - 1, cy[i] - 1, 3.0f, RGB(120, 132, 148), 190);
    }

    /* Medalhao central limpo */
    draw_circle_aa(dst, x + w / 2, y + h / 2 - 24, 88.0f, accent, 42);
    draw_circle_aa(dst, x + w / 2, y + h / 2 - 24, 70.0f, RGB(14, 18, 26), 228);
    draw_utf8_centered(dst, &UF_XL, x + 40, y + h / 2 - 58, w - 80, 68, big_badge, accent);

    /* Filete sutil de separacao acima da legenda */
    fill_rect_alpha(dst, x + 100, y + h - 106, w - 200, 2, accent, 110);
    draw_utf8_centered(dst, &UF_SM, x + 40, y + h - 88, w - 80, 34, sub_line, RGB(196, 208, 222));
}

static void draw_key_hint(uint32_t *dst, int *px, int y, const char *key, const char *desc) {
    int kw = measure_utf8(&UF_SM, key) + 22;
    draw_bevel_panel(dst, *px, y, kw, 38, 8, RGB(34, 40, 50), 255);
    draw_utf8_centered(dst, &UF_SM, *px, y, kw, 38, key, RGB(238, 244, 250));
    *px += kw + 12;
    draw_utf8(dst, &UF_SM, *px, y + 8, desc, RGB(174, 186, 202));
    *px += measure_utf8(&UF_SM, desc) + 34;
}

static const char *sfx_mode_label(int m) {
    return (m == 0) ? "Mudo" : ((m == 1) ? "Baixo" : "Ligado");
}

static const char *wave_mode_label(int m) {
    if (m == 0) return "Off";
    if (m == 1) return "Suave";
    if (m == 3) return "Intenso";
    return "Médio";
}

static const char *perf_mode_label(int m) {
    if (m == 1) return "Economia";
    if (m == 2) return "Turbo";
    return "Equil.";
}

#define SYS_COUNT 12
static const char *SYS_LABELS[SYS_COUNT] = {
    "Wi-Fi",
    "Atualização OTA",
    "Brilho da Tela",
    "Volume DAC (ES9018K2M)",
    "SFX da Interface (PS5)",
    "Ondas PSP no Fundo",
    "Perfil de Desempenho",
    "Testar Áudio DAC (PS5 SFX)",
    "Diagnóstico & Controles",
    "Suspender (Deep Sleep)",
    "Reiniciar Sistema",
    "Desligar Aparelho"
};

static void draw_xmb_content(uint32_t *dst, const app_t *st) {
    const int lx = 56, ly = 456, lw = 812, rh = 98, gap = 16;
    const int visible = 7;

    const int rx = 910, ry = 456, rw = 636, rh_panel = 814;
    draw_bevel_panel(dst, rx, ry, rw, rh_panel, 20, RGB(18, 22, 28), 234);

    if (st->view == VIEW_ROMS) {
        const platform_t *p = &g_platforms[st->cat == CAT_JOGOS ? st->sel[CAT_JOGOS] : 0];
        const char *pdir = platform_dir_name(p);
        if (st->rom_count == 0) {
            draw_list_row(dst, lx, ly, lw, rh, "Pasta vazia no microSD", "0", 1, p->accent);
            char hint[384];
            if (st->rom_subpath[0]) snprintf(hint, sizeof(hint), "Pasta: /roms/%s/%s/", pdir, st->rom_subpath);
            else snprintf(hint, sizeof(hint), "Copie arquivos em /roms/%s/", pdir);
            draw_utf8_ellipsis(dst, &UF_MD, lx + 34, ly + 140, lw - 68, hint, RGB(164, 178, 194));
        } else {
            for (int vi = 0; vi < visible; vi++) {
                int idx = st->rom_scroll + vi;
                if (idx >= st->rom_count) break;
                const file_item_t *it = &st->rom_files[idx];
                int fav = (!it->is_dir) && is_favorite(st, p->dir, it->name);
                const char *badge = it->is_dir ? "DIR" : (fav ? "★ FAV" : p->badge);
                uint32_t bcol = (it->is_dir || fav) ? RGB(250, 204, 21) : p->accent;
                draw_list_row(dst, lx, ly + vi * (rh + gap), lw, rh,
                              it->name, badge, (idx == st->rom_sel), bcol);
            }
        }
        draw_utf8_ellipsis(dst, &UF_LG, rx + 36, ry + 32, rw - 72, p->name, RGB(240, 246, 252));
        char sub[384];
        if (st->rom_subpath[0]) {
            snprintf(sub, sizeof(sub), "%d item(ns) · /roms/%s/%s/", st->rom_count, pdir, st->rom_subpath);
        } else {
            snprintf(sub, sizeof(sub), "%d item(ns) · /roms/%s/", st->rom_count, pdir);
        }
        draw_showcase_art(dst, rx + 36, ry + 98, rw - 72, 430, p->badge, sub, p->accent);
        draw_bevel_panel(dst, rx + 36, ry + 558, rw - 72, 76, 12, RGB(8, 14, 18), 255);
        char oled[128];
        snprintf(oled, sizeof(oled), "%s · %s", active_core_label(p), p->meta);
        draw_utf8_centered(dst, &UF_SM, rx + 44, ry + 558, rw - 88, 76, oled, RGB(110, 247, 178));
        draw_utf8_ellipsis(dst, &UF_SM, rx + 40, ry + 668, rw - 80,
                           p->core_alt ? "Y: Trocar core · MENU+STA Sair · MENU+X Menu"
                                       : "MENU+STA Sair · MENU+X Menu · MENU+R1/L1 Save",
                           RGB(174, 186, 202));
        draw_led_meter(dst, rx + 36, ry + 706, rw - 72, 24, st->rom_count > 0 ? 14 : 0);
        return;
    }

    if (st->cat == CAT_JOGOS) {
        int cur_sel = st->sel[CAT_JOGOS];
        int scr = st->scroll[CAT_JOGOS];
        for (int vi = 0; vi < visible; vi++) {
            int idx = scr + vi;
            if (idx >= PLATFORM_COUNT) break;
            char bbuf[16];
            if (g_platforms[idx].count > 0) snprintf(bbuf, sizeof(bbuf), "%s · %d", g_platforms[idx].badge, g_platforms[idx].count);
            else snprintf(bbuf, sizeof(bbuf), "%s", g_platforms[idx].badge);
            draw_list_row(dst, lx, ly + vi * (rh + gap), lw, rh,
                          g_platforms[idx].name, bbuf,
                          (idx == cur_sel), g_platforms[idx].accent);
        }
        const platform_t *p = &g_platforms[cur_sel];
        draw_utf8_ellipsis(dst, &UF_LG, rx + 36, ry + 32, rw - 72, p->name, RGB(240, 246, 252));
        char sub[128];
        snprintf(sub, sizeof(sub), "%d item(ns) · /roms/%s/", p->count, platform_dir_name(p));
        draw_showcase_art(dst, rx + 36, ry + 98, rw - 72, 430, p->badge, sub, p->accent);
        draw_bevel_panel(dst, rx + 36, ry + 558, rw - 72, 76, 12, RGB(8, 14, 18), 255);
        char oled[128];
        snprintf(oled, sizeof(oled), "%s · %s", active_core_label(p), p->meta);
        draw_utf8_centered(dst, &UF_SM, rx + 44, ry + 558, rw - 88, 76, oled, RGB(110, 247, 178));
        draw_utf8_ellipsis(dst, &UF_SM, rx + 40, ry + 668, rw - 80,
                           p->is_pico8 ? "PICO-8 integrado em Jogos · .p8 / .p8.png"
                                       : (p->core_alt ? "Core trocável [Y] · RA online em 0.5"
                                                      : "RetroAchievements online em 0.5"),
                           RGB(174, 186, 202));
        draw_led_meter(dst, rx + 36, ry + 706, rw - 72, 24, p->count > 0 ? 12 : 4);
    } else if (st->cat == CAT_PORTS) {
        int cur_sel = st->sel[CAT_PORTS];
        int scr = st->scroll[CAT_PORTS];
        for (int vi = 0; vi < visible; vi++) {
            int idx = scr + vi;
            if (idx >= st->port_count) break;
            draw_list_row(dst, lx, ly + vi * (rh + gap), lw, rh,
                          st->port_files[idx].name, idx == 0 ? "INFO" : "PORT",
                          (idx == cur_sel), RGB(74, 222, 222));
        }
        draw_utf8(dst, &UF_LG, rx + 36, ry + 32, "Ports & PortMaster", RGB(240, 246, 252));
        draw_showcase_art(dst, rx + 36, ry + 98, rw - 72, 430, "PORTS", "Pasta /ports/ no microSD FAT32", RGB(74, 222, 222));
        draw_bevel_panel(dst, rx + 36, ry + 558, rw - 72, 76, 12, RGB(8, 14, 18), 255);
        draw_utf8_centered(dst, &UF_SM, rx + 44, ry + 558, rw - 88, 76, "AARCH64 · ARMHF LIB32 EM 0.5", RGB(110, 247, 178));
        draw_utf8(dst, &UF_SM, rx + 40, ry + 668, "Itens detectados no cartão:", RGB(174, 186, 202));
        draw_led_meter(dst, rx + 36, ry + 706, rw - 72, 24, (st->port_count > 1) ? 14 : 6);
    } else if (st->cat == CAT_MUSICA) {
        int cur_sel = st->sel[CAT_MUSICA];
        int scr = st->scroll[CAT_MUSICA];
        for (int vi = 0; vi < visible; vi++) {
            int idx = scr + vi;
            if (idx >= st->music_count) break;
            draw_list_row(dst, lx, ly + vi * (rh + gap), lw, rh,
                          st->music_files[idx].name, idx == 0 ? "DAC" : "HI-FI",
                          (idx == cur_sel), RGB(255, 159, 67));
        }
        draw_utf8(dst, &UF_LG, rx + 36, ry + 32, "DAC Hi-Fi ESS ES9018K2M", RGB(240, 246, 252));
        draw_showcase_art(dst, rx + 36, ry + 98, rw - 72, 430, "ES9018", st->audio_info, RGB(255, 159, 67));
        draw_bevel_panel(dst, rx + 36, ry + 558, rw - 72, 76, 12, RGB(8, 14, 18), 255);
        draw_utf8_centered(dst, &UF_SM, rx + 44, ry + 558, rw - 88, 76, "ALSA DIRETO · 48 KHZ · BIT-PERFECT", RGB(110, 247, 178));
        char vline[64];
        snprintf(vline, sizeof(vline), "Volume DAC: %d%% · Player FLAC em 0.5", st->cfg.volume_pct);
        draw_utf8(dst, &UF_SM, rx + 40, ry + 668, vline, RGB(174, 186, 202));
        draw_led_meter(dst, rx + 36, ry + 706, rw - 72, 24, (st->cfg.volume_pct * 24 + 50) / 100);
    } else if (st->cat == CAT_CONQUISTAS) {
        int cur_sel = st->sel[CAT_CONQUISTAS];
        draw_list_row(dst, lx, ly, lw, rh,
                      "Modo RetroAchievements",
                      st->cfg.ra_mode ? "Hardcore" : "Softcore",
                      cur_sel == 0, RGB(250, 204, 21));
        draw_list_row(dst, lx, ly + (rh + gap), lw, rh,
                      "Conta & Sincronização",
                      "Em 0.5",
                      cur_sel == 1, RGB(155, 107, 255));
        draw_utf8(dst, &UF_LG, rx + 36, ry + 32, "RetroAchievements", RGB(240, 246, 252));
        draw_showcase_art(dst, rx + 36, ry + 98, rw - 72, 430,
                          st->cfg.ra_mode ? "HARD" : "SOFT",
                          "Login e conquistas online em 0.5",
                          RGB(250, 204, 21));
        draw_bevel_panel(dst, rx + 36, ry + 558, rw - 72, 76, 12, RGB(8, 14, 18), 255);
        draw_utf8_centered(dst, &UF_SM, rx + 44, ry + 558, rw - 88, 76,
                           st->cfg.ra_mode ? "MODO: HARDCORE (SALVO NO SD)" : "MODO: SOFTCORE (SALVO NO SD)",
                           RGB(110, 247, 178));
        draw_utf8(dst, &UF_SM, rx + 40, ry + 668,
                  (strcmp(st->wifi_state, "CONNECTED") == 0) ? "Wi-Fi conectado · sync RA em 0.5"
                                                             : "Conecte o Wi-Fi em Sistema → Wi-Fi",
                  RGB(174, 186, 202));
        draw_led_meter(dst, rx + 36, ry + 706, rw - 72, 24, st->cfg.ra_mode ? 18 : 10);
    } else {
        /* CAT_SISTEMA */
        int cur_sel = st->sel[CAT_SISTEMA];
        int scr = st->scroll[CAT_SISTEMA];
        for (int vi = 0; vi < visible; vi++) {
            int idx = scr + vi;
            if (idx >= SYS_COUNT) break;
            char val[24] = "";
            switch (idx) {
            case 0:
                if (strcmp(st->wifi_state, "CONNECTED") == 0) copy_str(val, sizeof(val), "ON");
                else if (strcmp(st->wifi_state, "CONNECTING") == 0) copy_str(val, sizeof(val), "...");
                else if (strcmp(st->wifi_state, "OFF") == 0) copy_str(val, sizeof(val), "OFF");
                else copy_str(val, sizeof(val), "ABRIR");
                break;
            case 1:
                if (strcmp(st->ota_state, "AVAILABLE") == 0 && st->ota_latest[0]) {
                    copy_str(val, sizeof(val), st->ota_latest);
                } else if (strcmp(st->ota_state, "READY_REBOOT") == 0) {
                    copy_str(val, sizeof(val), "REBOOT");
                } else {
                    copy_str(val, sizeof(val), ULTRAOS_VER);
                }
                break;
            case 2: snprintf(val, sizeof(val), "%d%%", st->cfg.brightness_pct); break;
            case 3: snprintf(val, sizeof(val), "%d%%", st->cfg.volume_pct); break;
            case 4: copy_str(val, sizeof(val), sfx_mode_label(st->cfg.sfx_mode)); break;
            case 5: copy_str(val, sizeof(val), wave_mode_label(st->cfg.wave_mode)); break;
            case 6: copy_str(val, sizeof(val), perf_mode_label(st->cfg.perf_mode)); break;
            case 7: copy_str(val, sizeof(val), "TOCAR"); break;
            case 8: copy_str(val, sizeof(val), "ABRIR"); break;
            case 9: copy_str(val, sizeof(val), "MEM"); break;
            case 10: copy_str(val, sizeof(val), "REBOOT"); break;
            case 11: copy_str(val, sizeof(val), "OFF"); break;
            default: break;
            }
            uint32_t acc = (idx == 11) ? RGB(244, 114, 182)
                         : ((idx == 10 || idx == 9) ? RGB(255, 159, 67)
                         : ((idx == 1 && strcmp(st->ota_state, "AVAILABLE") == 0) ? RGB(110, 247, 178)
                         : RGB(74, 222, 222)));
            draw_list_row(dst, lx, ly + vi * (rh + gap), lw, rh,
                          SYS_LABELS[idx], val, (idx == cur_sel), acc);
        }

        const char *big = "SYS";
        char sub[128];
        char oled[128];
        int meter = 12;
        uint32_t acc = RGB(74, 222, 222);

        switch (cur_sel) {
        case 0:
            big = "WIFI";
            if (strcmp(st->wifi_state, "CONNECTED") == 0) {
                snprintf(sub, sizeof(sub), "%.36s · %s", st->wifi_ssid, st->wifi_ip);
                snprintf(oled, sizeof(oled), "CONECTADO · %d dBm · [A] GERENCIAR", st->wifi_signal);
                meter = st->wifi_bars * 6;
            } else {
                copy_str(sub, sizeof(sub), st->wifi_msg[0] ? st->wifi_msg : "bcmdhd RO + wpa_supplicant");
                copy_str(oled, sizeof(oled), "PRESSIONE [A] PARA CONFIGURAR");
                meter = (strcmp(st->wifi_state, "CONNECTING") == 0) ? 10 : 0;
                acc = RGB(255, 159, 67);
            }
            break;
        case 1:
            big = "OTA";
            copy_str(sub, sizeof(sub), st->ota_msg[0] ? st->ota_msg : "Atualização atômica 100% microSD");
            snprintf(oled, sizeof(oled), "ATUAL: " ULTRAOS_VER " · ALVO: %s", st->ota_latest[0] ? st->ota_latest : "VERIFICAR");
            meter = (st->ota_progress * 24 + 50) / 100;
            if (strcmp(st->ota_state, "AVAILABLE") == 0 || strcmp(st->ota_state, "READY_REBOOT") == 0) {
                acc = RGB(110, 247, 178);
            } else {
                acc = RGB(155, 107, 255);
            }
            break;
        case 2:
            big = "LUZ";
            snprintf(sub, sizeof(sub), "Brilho PWM: %d / %d", st->cur_backlight, st->max_backlight);
            snprintf(oled, sizeof(oled), "BACKLIGHT · %d%% · ←/→ AJUSTA", st->cfg.brightness_pct);
            meter = (st->cfg.brightness_pct * 24 + 50) / 100;
            break;
        case 3:
            big = "DAC";
            copy_str(sub, sizeof(sub), st->audio_info);
            snprintf(oled, sizeof(oled), "ES9018K2M · VOLUME %d%%", st->cfg.volume_pct);
            meter = (st->cfg.volume_pct * 24 + 50) / 100;
            acc = RGB(255, 159, 67);
            break;
        case 4:
            big = "SFX";
            copy_str(sub, sizeof(sub), "Assinatura espacial estilo PS5");
            snprintf(oled, sizeof(oled), "SFX: %s · ←/→ OU [A]", sfx_mode_label(st->cfg.sfx_mode));
            meter = st->cfg.sfx_mode * 12;
            acc = RGB(155, 107, 255);
            break;
        case 5:
            big = "PSP";
            copy_str(sub, sizeof(sub), "2 ondas assíncronas em cores");
            snprintf(oled, sizeof(oled), "ONDAS: %s · ←/→ OU [A]", wave_mode_label(st->cfg.wave_mode));
            meter = st->cfg.wave_mode * 8;
            break;
        case 6:
            big = "CPU";
            copy_str(sub, sizeof(sub), "policy0 (A53) + policy4 (A72)");
            snprintf(oled, sizeof(oled), "PERFIL: %s", perf_mode_label(st->cfg.perf_mode));
            meter = (st->cfg.perf_mode == 1) ? 8 : ((st->cfg.perf_mode == 2) ? 24 : 16);
            acc = RGB(255, 159, 67);
            break;
        case 7:
            big = "PS5";
            copy_str(sub, sizeof(sub), "Sequência de 4 SFX no DAC");
            copy_str(oled, sizeof(oled), "PRESSIONE [A] PARA TESTAR");
            meter = 20;
            acc = RGB(155, 107, 255);
            break;
        case 8:
            big = "DIAG";
            copy_str(sub, sizeof(sub), "eMMC RO · /stock · Botões + TMR");
            snprintf(oled, sizeof(oled), "EMMC ESCRITAS: %s SETORES", st->emmc_wr);
            meter = (strcmp(st->emmc_wr, "0") == 0) ? 24 : 12;
            break;
        case 9:
            big = "SLEEP";
            copy_str(sub, sizeof(sub), "Suspensão profunda + restore DAC");
            copy_str(oled, sizeof(oled), "TOQUE CURTO EM POWER OU [A]");
            meter = 14;
            acc = RGB(255, 159, 67);
            break;
        case 10:
            big = "BOOT";
            copy_str(sub, sizeof(sub), "Sync FAT32 + reinício limpo");
            copy_str(oled, sizeof(oled), "ATALHO: SEGURAR SEL+STA (1S)");
            meter = 16;
            acc = RGB(255, 159, 67);
            break;
        default:
            big = "OFF";
            copy_str(sub, sizeof(sub), "Sync FAT32 + desligamento seguro");
            copy_str(oled, sizeof(oled), "ATALHO: SEGURAR POWER (2S)");
            meter = 8;
            acc = RGB(244, 114, 182);
            break;
        }
        draw_utf8_ellipsis(dst, &UF_LG, rx + 36, ry + 32, rw - 72, SYS_LABELS[cur_sel], RGB(240, 246, 252));
        draw_showcase_art(dst, rx + 36, ry + 98, rw - 72, 430, big, sub, acc);
        draw_bevel_panel(dst, rx + 36, ry + 558, rw - 72, 76, 12, RGB(8, 14, 18), 255);
        draw_utf8_centered(dst, &UF_SM, rx + 44, ry + 558, rw - 88, 76, oled, RGB(110, 247, 178));
        char emmc_ln[96];
        snprintf(emmc_ln, sizeof(emmc_ln), "eMMC: %s setores · /stock: %s", st->emmc_wr, st->stock_status);
        draw_utf8(dst, &UF_SM, rx + 40, ry + 668, emmc_ln, RGB(174, 186, 202));
        draw_led_meter(dst, rx + 36, ry + 706, rw - 72, 24, meter);
    }
}

static void draw_btn_chip(uint32_t *dst, int x, int y, int w, int h, const char *label, int active) {
    if (active) {
        fill_round_rect_alpha(dst, x, y, w, h, 10, RGB(74, 222, 222), 255);
        draw_round_border(dst, x, y, w, h, 10, 3, RGB(255, 159, 67), 255);
        draw_utf8_centered(dst, &UF_SM, x, y, w, h, label, RGB(12, 16, 22));
    } else {
        draw_bevel_panel(dst, x, y, w, h, 10, RGB(22, 26, 34), 245);
        draw_utf8_centered(dst, &UF_SM, x, y, w, h, label, RGB(206, 216, 228));
    }
}

static void draw_kv_card(uint32_t *dst, int x, int y, int w, const char *k, const char *v, uint32_t vcol) {
    fill_round_rect_alpha(dst, x, y, w, 92, 12, RGB(10, 14, 18), 215);
    fill_rect(dst, x + 6, y + 16, 5, 60, RGB(74, 222, 222));
    draw_utf8(dst, &UF_SM, x + 28, y + 14, k, RGB(148, 162, 180));
    draw_utf8_ellipsis(dst, &UF_MD, x + 28, y + 46, w - 44, v, vcol);
}

static const char *OSK_PAGES[3][4] = {
    {
        "1234567890-=",
        "qwertyuiop[]",
        "asdfghjkl;'\\",
        "zxcvbnm,./_ "
    },
    {
        "!@#$%^&*()_+",
        "QWERTYUIOP{}",
        "ASDFGHJKL:\"|",
        "ZXCVBNM<>?~ "
    },
    {
        "1234567890@#",
        "!$%^&*()-_=+",
        "[]{}|;:'\",.<",
        ">/?`~\\!@#$_ "
    }
};

static void open_osk(app_t *st, int purpose, int ret_view, const char *title, const char *initial, int mask) {
    st->osk_purpose = purpose;
    st->osk_return_view = ret_view;
    copy_str(st->osk_title, sizeof(st->osk_title), title);
    copy_str(st->osk_buf, sizeof(st->osk_buf), initial ? initial : "");
    st->osk_row = 1;
    st->osk_col = 0;
    st->osk_page = 0;
    st->osk_mask = mask ? 1 : 0;
    st->view = VIEW_OSK;
}

static void draw_wifi_view(uint32_t *dst, const app_t *st) {
    draw_utf8(dst, &UF_LG, 54, 186, "WI-FI  //  ULTRAOS " ULTRAOS_VER, RGB(236, 244, 252));
    fill_rect(dst, 54, 232, 560, 3, RGB(74, 222, 222));
    fill_rect(dst, 614, 232, 460, 3, RGB(255, 159, 67));
    fill_rect(dst, 1074, 232, 472, 3, RGB(155, 107, 255));

    const int lx = 56, ly = 266, lw = 812, rh = 90, gap = 14, visible = 9;
    int total = 3 + st->wifi_ap_count;
    int is_off = (strcmp(st->wifi_state, "OFF") == 0);
    int is_conn = (strcmp(st->wifi_state, "CONNECTED") == 0);

    for (int vi = 0; vi < visible; vi++) {
        int idx = st->wifi_scroll + vi;
        if (idx >= total) break;
        char label[96];
        char badge[24];
        uint32_t acc = RGB(74, 222, 222);
        if (idx == 0) {
            copy_str(label, sizeof(label), is_off ? "Ativar Wi-Fi" : "Desativar Wi-Fi");
            copy_str(badge, sizeof(badge), is_off ? "OFF" : "ON");
            acc = is_off ? RGB(244, 114, 182) : RGB(110, 247, 178);
        } else if (idx == 1) {
            copy_str(label, sizeof(label), (st->bg_kind == BG_WIFI_SCAN) ? "Buscando redes..." : "Buscar Redes Próximas");
            copy_str(badge, sizeof(badge), (st->bg_kind == BG_WIFI_SCAN) ? "..." : "SCAN");
            acc = RGB(255, 159, 67);
        } else if (idx == 2) {
            copy_str(label, sizeof(label), "Rede Manual (SSID)");
            copy_str(badge, sizeof(badge), "SSID");
            acc = RGB(155, 107, 255);
        } else {
            const wifi_ap_t *ap = &st->wifi_aps[idx - 3];
            int active_ap = (is_conn && strcmp(st->wifi_ssid, ap->ssid) == 0);
            if (active_ap) snprintf(label, sizeof(label), "✓ %s", ap->ssid);
            else copy_str(label, sizeof(label), ap->ssid);
            snprintf(badge, sizeof(badge), "%s %d/4", ap->secured ? "WPA" : "ABR", ap->bars);
            acc = active_ap ? RGB(110, 247, 178) : (ap->bars >= 3 ? RGB(74, 222, 222) : RGB(255, 159, 67));
        }
        draw_list_row(dst, lx, ly + vi * (rh + gap), lw, rh, label, badge, (idx == st->wifi_sel), acc);
    }

    const int rx = 910, ry = 266, rw = 636, rh_p = 1018;
    draw_bevel_panel(dst, rx, ry, rw, rh_p, 20, RGB(18, 22, 28), 234);
    uint32_t acc = is_conn ? RGB(110, 247, 178)
                 : ((strcmp(st->wifi_state, "CONNECTING") == 0 || st->bg_kind == BG_WIFI_SCAN)
                    ? RGB(255, 159, 67) : RGB(74, 222, 222));
    const char *big = (st->bg_kind == BG_WIFI_SCAN) ? "SCAN" : (is_conn ? "WIFI" : (is_off ? "OFF" : "WIFI"));
    draw_showcase_art(dst, rx + 36, ry + 36, rw - 72, 390, big,
                      st->wifi_msg[0] ? st->wifi_msg : "bcmdhd RO + wpa_supplicant", acc);

    char st_txt[48];
    copy_str(st_txt, sizeof(st_txt),
             is_conn ? "CONECTADO" : (strcmp(st->wifi_state, "CONNECTING") == 0 ? "CONECTANDO..." : (is_off ? "DESATIVADO" : "DESCONECTADO")));
    draw_kv_card(dst, rx + 36, ry + 458, rw - 72, "STATUS DA REDE", st_txt, acc);
    draw_kv_card(dst, rx + 36, ry + 568, rw - 72, "REDE (SSID)",
                 st->wifi_ssid[0] ? st->wifi_ssid : "—", RGB(236, 244, 252));
    draw_kv_card(dst, rx + 36, ry + 678, rw - 72, "ENDEREÇO IP",
                 st->wifi_ip[0] ? st->wifi_ip : "—", RGB(74, 222, 222));

    char sig_l[64];
    if (is_conn && st->wifi_signal != 0) snprintf(sig_l, sizeof(sig_l), "Sinal: %d dBm (%d/4 barras)", st->wifi_signal, st->wifi_bars);
    else copy_str(sig_l, sizeof(sig_l), "Sinal: aguardando conexão");
    draw_utf8(dst, &UF_SM, rx + 40, ry + 808, sig_l, RGB(174, 186, 202));
    draw_led_meter(dst, rx + 36, ry + 846, rw - 72, 24, is_conn ? (st->wifi_bars * 6) : 0);
    draw_utf8_ellipsis(dst, &UF_SM, rx + 40, ry + 914, rw - 80,
                       "Dica: também aceita /wifi.txt no SD", RGB(148, 162, 180));
}

static void draw_ota_view(uint32_t *dst, const app_t *st) {
    draw_utf8(dst, &UF_LG, 54, 186, "ATUALIZAÇÃO OTA  //  ULTRAOS " ULTRAOS_VER, RGB(236, 244, 252));
    fill_rect(dst, 54, 232, 560, 3, RGB(74, 222, 222));
    fill_rect(dst, 614, 232, 460, 3, RGB(255, 159, 67));
    fill_rect(dst, 1074, 232, 472, 3, RGB(155, 107, 255));

    const int lx = 56, ly = 266, lw = 812, rh = 98, gap = 16;
    const char *labels[6] = {
        "Verificar Atualizações",
        "Baixar e Instalar OTA",
        "Instalar ZIP Local (microSD)",
        "Configurar Token GitHub",
        "Restaurar Backup",
        "Reiniciar para Aplicar"
    };
    for (int i = 0; i < 6; i++) {
        char badge[24] = "";
        uint32_t acc = RGB(74, 222, 222);
        switch (i) {
        case 0:
            copy_str(badge, sizeof(badge), (st->bg_kind == BG_OTA_CHECK) ? "..." : "CHECK");
            break;
        case 1:
            if (st->bg_kind == BG_OTA_INSTALL) {
                snprintf(badge, sizeof(badge), "%d%%", st->ota_progress);
                acc = RGB(255, 159, 67);
            } else if (strcmp(st->ota_state, "AVAILABLE") == 0 && st->ota_latest[0]) {
                copy_str(badge, sizeof(badge), st->ota_latest);
                acc = RGB(110, 247, 178);
            } else {
                copy_str(badge, sizeof(badge), "OTA");
            }
            break;
        case 2:
            copy_str(badge, sizeof(badge), (st->bg_kind == BG_OTA_LOCAL) ? "..." : "ZIP");
            acc = RGB(255, 159, 67);
            break;
        case 3:
            copy_str(badge, sizeof(badge), st->ota_has_token ? "ATIVO" : "OPT");
            acc = st->ota_has_token ? RGB(110, 247, 178) : RGB(155, 107, 255);
            break;
        case 4:
            copy_str(badge, sizeof(badge), st->ota_has_backup ? "OK" : "VAZIO");
            acc = st->ota_has_backup ? RGB(255, 159, 67) : RGB(120, 132, 148);
            break;
        default:
            copy_str(badge, sizeof(badge), "BOOT");
            acc = (strcmp(st->ota_state, "READY_REBOOT") == 0) ? RGB(110, 247, 178) : RGB(244, 114, 182);
            break;
        }
        draw_list_row(dst, lx, ly + i * (rh + gap), lw, rh, labels[i], badge, (i == st->ota_sel), acc);
    }

    draw_bevel_panel(dst, lx, 980, lw, 290, 18, RGB(14, 18, 24), 228);
    draw_utf8(dst, &UF_MD, lx + 30, 1008, "SEGURANÇA & MODO PRIVADO", RGB(255, 159, 67));
    draw_utf8_ellipsis(dst, &UF_SM, lx + 30, 1062, lw - 60, "• ZIP local: /ultraos-update.zip na raiz do SD", RGB(214, 224, 236));
    draw_utf8_ellipsis(dst, &UF_SM, lx + 30, 1102, lw - 60, "• Repo privado: torne público ou use Token OTA", RGB(214, 224, 236));
    draw_utf8_ellipsis(dst, &UF_SM, lx + 30, 1142, lw - 60, "• Validação SHA-256 + backup + rollback no initrd", RGB(110, 247, 178));
    draw_utf8_ellipsis(dst, &UF_SM, lx + 30, 1182, lw - 60, "• Log detalhado: /data/ultraos-ota.log", RGB(152, 166, 184));
    draw_utf8_ellipsis(dst, &UF_SM, lx + 30, 1222, lw - 60, "Zero escritas no eMMC (100% microSD).", RGB(110, 247, 178));

    const int rx = 910, ry = 266, rw = 636, rh_p = 1018;
    draw_bevel_panel(dst, rx, ry, rw, rh_p, 20, RGB(18, 22, 28), 234);
    int is_ready = (strcmp(st->ota_state, "READY_REBOOT") == 0);
    int is_avail = (strcmp(st->ota_state, "AVAILABLE") == 0);
    int is_err = (strcmp(st->ota_state, "ERROR") == 0);
    uint32_t acc = is_err ? RGB(244, 114, 182) : ((is_ready || is_avail) ? RGB(110, 247, 178) : RGB(155, 107, 255));
    const char *big = is_ready ? "✓ OK" : (is_avail && st->ota_latest[0] ? st->ota_latest : "OTA");
    draw_showcase_art(dst, rx + 36, ry + 36, rw - 72, 390, big,
                      st->ota_msg[0] ? st->ota_msg : "Pronto para verificar atualizações", acc);

    draw_kv_card(dst, rx + 36, ry + 458, rw - 72, "VERSÃO INSTALADA", "UltraOS " ULTRAOS_VER, RGB(74, 222, 222));
    draw_kv_card(dst, rx + 36, ry + 568, rw - 72, "DISPONÍVEL NO GITHUB",
                 st->ota_latest[0] ? st->ota_latest : "—", acc);
    char tok_sz[96];
    if (st->ota_size > 0) {
        snprintf(tok_sz, sizeof(tok_sz), "%.2f MB · Token: %s",
                 (double)st->ota_size / (1024.0 * 1024.0), st->ota_has_token ? "Ativo" : "Não");
    } else {
        snprintf(tok_sz, sizeof(tok_sz), "Token: %s · Backup: %s",
                 st->ota_has_token ? "Ativo" : "Não", st->ota_has_backup ? "Sim" : "Não");
    }
    draw_kv_card(dst, rx + 36, ry + 678, rw - 72, "PACOTE / AUTENTICAÇÃO", tok_sz, RGB(236, 244, 252));

    char prog_l[64];
    snprintf(prog_l, sizeof(prog_l), "Progresso: %d%% · Estado: %s", st->ota_progress, st->ota_state[0] ? st->ota_state : "IDLE");
    draw_utf8_ellipsis(dst, &UF_SM, rx + 40, ry + 808, rw - 80, prog_l, RGB(174, 186, 202));
    draw_led_meter(dst, rx + 36, ry + 846, rw - 72, 24, (st->ota_progress * 24 + 50) / 100);
    draw_utf8_ellipsis(dst, &UF_SM, rx + 40, ry + 914, rw - 80,
                       "Repo: banzaibill7/UltraOS", RGB(148, 162, 180));
}

static void draw_osk_view(uint32_t *dst, const app_t *st) {
    draw_utf8_ellipsis(dst, &UF_LG, 80, 182, 1440, st->osk_title, RGB(236, 244, 252));
    fill_rect(dst, 80, 228, 520, 3, RGB(74, 222, 222));
    fill_rect(dst, 600, 228, 460, 3, RGB(255, 159, 67));
    fill_rect(dst, 1060, 228, 460, 3, RGB(155, 107, 255));

    /* Campo de texto OLED */
    draw_bevel_panel(dst, 80, 258, 1440, 106, 16, RGB(8, 13, 18), 255);
    char disp[140];
    size_t len = strlen(st->osk_buf);
    if (st->osk_mask && len > 0) {
        size_t show = (len > 48) ? 48 : len;
        for (size_t i = 0; i < show; i++) disp[i] = '*';
        disp[show] = '_';
        disp[show + 1] = '\0';
    } else if (len > 36) {
        snprintf(disp, sizeof(disp), "...%.36s_", st->osk_buf + (len - 36));
    } else {
        snprintf(disp, sizeof(disp), "%.127s_", st->osk_buf);
    }
    draw_utf8_ellipsis(dst, &UF_LG, 114, 290, 1260, disp, RGB(110, 247, 178));
    char clen[24];
    snprintf(clen, sizeof(clen), "%d/127", (int)len);
    draw_utf8(dst, &UF_SM, 1412, 299, clen, RGB(148, 162, 180));

    /* Abas de pagina */
    const char *pnames[3] = { "abc", "ABC", "!@#" };
    for (int p = 0; p < 3; p++) {
        int active = (st->osk_page == p);
        fill_round_rect_alpha(dst, 80 + p * 138, 386, 124, 46, 10,
                              active ? RGB(74, 222, 222) : RGB(22, 28, 36), 255);
        draw_utf8_centered(dst, &UF_SM, 80 + p * 138, 386, 124, 46, pnames[p],
                           active ? RGB(10, 14, 20) : RGB(180, 192, 208));
    }
    draw_utf8(dst, &UF_SM, 1250, 398,
              st->osk_mask ? "MODO: OCULTO [SEL]" : "MODO: VISÍVEL [SEL]", RGB(174, 186, 202));

    /* Grade 4x12 */
    const int x0 = 80, y0 = 456, kw = 110, kh = 116, g = 11, gv = 14;
    for (int r = 0; r < 4; r++) {
        const char *row_s = OSK_PAGES[st->osk_page][r];
        for (int c = 0; c < 12; c++) {
            int sel = (st->osk_row == r && st->osk_col == c);
            int kx = x0 + c * (kw + g);
            int ky = y0 + r * (kh + gv);
            if (sel) {
                fill_round_rect_alpha(dst, kx, ky, kw, kh, 12, RGB(74, 222, 222), 255);
                draw_round_border(dst, kx, ky, kw, kh, 12, 3, RGB(255, 159, 67), 255);
            } else {
                draw_bevel_panel(dst, kx, ky, kw, kh, 12, RGB(22, 27, 35), 245);
            }
            char ch_s[8];
            if (row_s[c] == ' ') copy_str(ch_s, sizeof(ch_s), "SPC");
            else { ch_s[0] = row_s[c]; ch_s[1] = '\0'; }
            draw_utf8_centered(dst, (row_s[c] == ' ') ? &UF_SM : &UF_LG,
                               kx, ky, kw, kh, ch_s,
                               sel ? RGB(10, 14, 20) : RGB(230, 238, 248));
        }
    }

    /* Linha de acoes (row 4, 4 botoes largos) */
    const char *acts[4] = { "ESPAÇO", "APAGAR", "TROCAR PÁGINA", "✓ CONFIRMAR" };
    const int aw = 344, ag = 21, ay = 994, ah = 98;
    for (int c = 0; c < 4; c++) {
        int sel = (st->osk_row == 4 && st->osk_col == c);
        int ax = 80 + c * (aw + ag);
        uint32_t bg = (c == 3) ? RGB(28, 72, 60) : ((c == 1) ? RGB(68, 30, 44) : RGB(26, 32, 42));
        if (sel) {
            fill_round_rect_alpha(dst, ax, ay, aw, ah, 14, (c == 3) ? RGB(110, 247, 178) : RGB(74, 222, 222), 255);
            draw_round_border(dst, ax, ay, aw, ah, 14, 3, RGB(255, 159, 67), 255);
            draw_utf8_centered(dst, &UF_MD, ax, ay, aw, ah, acts[c], RGB(10, 14, 20));
        } else {
            draw_bevel_panel(dst, ax, ay, aw, ah, 14, bg, 250);
            draw_utf8_centered(dst, &UF_MD, ax, ay, aw, ah, acts[c],
                               (c == 3) ? RGB(110, 247, 178) : RGB(224, 232, 242));
        }
    }

    draw_utf8_centered(dst, &UF_SM, 80, 1138, 1440, 38,
                       "Deixe vazio e confirme em Senha Wi-Fi para rede aberta · Em Token OTA para modo público",
                       RGB(152, 166, 184));
}

static void draw_diag_view(uint32_t *dst, const app_t *st) {
    draw_utf8(dst, &UF_LG, 54, 186, "DIAGNÓSTICO & CONTROLES  //  ULTRAOS " ULTRAOS_VER, RGB(236, 244, 252));
    fill_rect(dst, 54, 232, 560, 3, RGB(74, 222, 222));
    fill_rect(dst, 614, 232, 460, 3, RGB(255, 159, 67));
    fill_rect(dst, 1074, 232, 472, 3, RGB(155, 107, 255));

    draw_bevel_panel(dst, 48, 264, 736, 1020, 18, RGB(18, 22, 28), 232);
    char emmc_l[64], bl_l[48];
    snprintf(emmc_l, sizeof(emmc_l), "%s SETORES (p2 desmontada)", st->emmc_wr);
    snprintf(bl_l, sizeof(bl_l), "%d%% (%d / %d)", st->cfg.brightness_pct, st->cur_backlight, st->max_backlight);

    draw_kv_card(dst, 76, 294, 680, "MODO DE BOOT", "100% microSD (eMMC preservado)", RGB(110, 247, 178));
    draw_kv_card(dst, 76, 404, 680, "ESCRITAS NO eMMC (mmcblk0/stat)", emmc_l,
                 (strcmp(st->emmc_wr, "0") == 0) ? RGB(110, 247, 178) : RGB(255, 159, 67));
    draw_kv_card(dst, 76, 514, 680, "SISTEMA STOCK (/stock)", st->stock_status, RGB(74, 222, 222));
    draw_kv_card(dst, 76, 624, 680, "PARTIÇÃO DE DADOS (/data)", st->data_fs, RGB(155, 107, 255));
    draw_kv_card(dst, 76, 734, 680, "ÁUDIO DAC / MIXER ALSA", st->audio_info, RGB(255, 159, 67));
    draw_kv_card(dst, 76, 844, 680, "DISPLAY LÓGICO & BACKLIGHT", bl_l, RGB(236, 244, 252));
    char th_l[64];
    snprintf(th_l, sizeof(th_l), "%.1f°C · 60.01 Hz · 1600×1440 (270°)", (double)st->temp_mc / 1000.0);
    draw_kv_card(dst, 76, 954, 680, "TÉRMICA SOC (thermal_zone0)", th_l, RGB(110, 247, 178));
    char ra_ln[128], ll_ln[128], wf_ln[128];
    snprintf(ra_ln, sizeof(ra_ln), "RETROARCH (/stock): %s", st->ra_stock_status[0] ? st->ra_stock_status : "?");
    if (strcmp(st->wifi_state, "CONNECTED") == 0) {
        snprintf(wf_ln, sizeof(wf_ln), "WI-FI: %.36s · %s (%d dBm)", st->wifi_ssid, st->wifi_ip, st->wifi_signal);
    } else if (st->wifi_msg[0]) {
        snprintf(wf_ln, sizeof(wf_ln), "WI-FI: %s · %.44s", st->wifi_state[0] ? st->wifi_state : "OFF", st->wifi_msg);
    } else {
        snprintf(wf_ln, sizeof(wf_ln), "WI-FI: %s", st->wifi_state[0] ? st->wifi_state : "OFF");
    }
    snprintf(ll_ln, sizeof(ll_ln), "Último jogo: %s", st->last_launch[0] ? st->last_launch : "Nenhum jogo aberto");
    draw_utf8_ellipsis(dst, &UF_SM, 84, 1062, 664, ra_ln,
                       (strcmp(st->ra_stock_status, "OK") == 0) ? RGB(110, 247, 178) : RGB(244, 114, 182));
    draw_utf8_ellipsis(dst, &UF_SM, 84, 1094, 664, wf_ln,
                       (strcmp(st->wifi_state, "CONNECTED") == 0) ? RGB(74, 222, 222) : RGB(255, 159, 67));
    draw_utf8_ellipsis(dst, &UF_SM, 84, 1126, 664, ll_ln, RGB(224, 232, 242));
    draw_utf8_ellipsis(dst, &UF_SM, 84, 1164, 664, "Logs: /data/ultraos-launch.log · /data/ultraos-ota.log", RGB(152, 166, 184));
    draw_utf8(dst, &UF_SM, 84, 1196, "Wi-Fi log: /data/ultraos-wifi.log", RGB(152, 166, 184));
    draw_utf8(dst, &UF_SM, 84, 1232, "Tire o microSD p/ voltar ao ROCKNIX stock.", RGB(110, 247, 178));

    draw_bevel_panel(dst, 816, 264, 736, 1020, 18, RGB(18, 22, 28), 232);
    draw_utf8(dst, &UF_MD, 850, 294, "TESTADOR EVDEV + ANALÓGICO TMR", RGB(255, 159, 67));

    draw_btn_chip(dst, 856, 360, 112, 58, BTN_LABELS[B_L2], st->buttons[B_L2]);
    draw_btn_chip(dst, 984, 360, 112, 58, BTN_LABELS[B_L1], st->buttons[B_L1]);
    draw_btn_chip(dst, 1272, 360, 112, 58, BTN_LABELS[B_R1], st->buttons[B_R1]);
    draw_btn_chip(dst, 1400, 360, 112, 58, BTN_LABELS[B_R2], st->buttons[B_R2]);

    draw_btn_chip(dst, 944, 466, 92, 74, BTN_LABELS[B_UP], st->buttons[B_UP]);
    draw_btn_chip(dst, 848, 548, 92, 74, BTN_LABELS[B_LT], st->buttons[B_LT]);
    draw_btn_chip(dst, 1040, 548, 92, 74, BTN_LABELS[B_RT], st->buttons[B_RT]);
    draw_btn_chip(dst, 944, 630, 92, 74, BTN_LABELS[B_DN], st->buttons[B_DN]);

    draw_btn_chip(dst, 1344, 466, 92, 74, BTN_LABELS[B_X], st->buttons[B_X]);
    draw_btn_chip(dst, 1248, 548, 92, 74, BTN_LABELS[B_Y], st->buttons[B_Y]);
    draw_btn_chip(dst, 1440, 548, 92, 74, BTN_LABELS[B_A], st->buttons[B_A]);
    draw_btn_chip(dst, 1344, 630, 92, 74, BTN_LABELS[B_B], st->buttons[B_B]);

    draw_btn_chip(dst, 856, 754, 140, 62, BTN_LABELS[B_SEL], st->buttons[B_SEL]);
    draw_btn_chip(dst, 1016, 754, 140, 62, BTN_LABELS[B_STA], st->buttons[B_STA]);
    draw_btn_chip(dst, 1212, 754, 140, 62, BTN_LABELS[B_HOME], st->buttons[B_HOME]);
    draw_btn_chip(dst, 1372, 754, 140, 62, BTN_LABELS[B_MENU], st->buttons[B_MENU]);

    draw_btn_chip(dst, 856, 838, 140, 58, BTN_LABELS[B_VOLM], st->buttons[B_VOLM]);
    draw_btn_chip(dst, 1016, 838, 140, 58, BTN_LABELS[B_VOLP], st->buttons[B_VOLP]);
    draw_btn_chip(dst, 1212, 838, 140, 58, BTN_LABELS[B_L3], st->buttons[B_L3]);
    draw_btn_chip(dst, 1372, 838, 140, 58, BTN_LABELS[B_PWR], st->buttons[B_PWR]);

    int sx = 860, sy = 946, sw = 248, sh = 248;
    draw_bevel_panel(dst, sx, sy, sw, sh, 14, RGB(8, 12, 16), 255);
    fill_rect(dst, sx + sw / 2, sy + 14, 1, sh - 28, RGB(44, 64, 72));
    fill_rect(dst, sx + 14, sy + sh / 2, sw - 28, 1, RGB(44, 64, 72));
    int cx_val = st->stick_x;
    int cy_val = st->stick_y;
    if (cx_val < -900) cx_val = -900;
    if (cx_val > 900) cx_val = 900;
    if (cy_val < -900) cy_val = -900;
    if (cy_val > 900) cy_val = 900;
    int px = sx + sw / 2 + (cx_val * (sw / 2 - 24)) / 900;
    int py = sy + sh / 2 + (cy_val * (sh / 2 - 24)) / 900;
    draw_circle_aa(dst, px, py, 16.0f, RGB(255, 159, 67), 255);
    draw_circle_aa(dst, px, py, 8.0f, RGB(74, 222, 222), 255);

    char abuf[48];
    snprintf(abuf, sizeof(abuf), "ABS_X: %+4d", st->stick_x);
    draw_utf8(dst, &UF_MD, 1142, 996, abuf, RGB(224, 232, 244));
    snprintf(abuf, sizeof(abuf), "ABS_Y: %+4d", st->stick_y);
    draw_utf8(dst, &UF_MD, 1142, 1044, abuf, RGB(224, 232, 244));
    draw_utf8(dst, &UF_SM, 1142, 1110, "TMR HALL-EFFECT", RGB(110, 247, 178));
    draw_utf8(dst, &UF_SM, 1142, 1142, "FAIXA: -900 .. +899", RGB(148, 162, 180));
}

static void draw_quick_menu(uint32_t *dst, const app_t *st) {
    fill_rect_alpha(dst, 0, 150, LW, LH - 254, RGB(4, 6, 10), 175);
    int w = 740, h = 680;
    int x = (LW - w) / 2, y = (LH - h) / 2 + 12;
    draw_bevel_panel(dst, x, y, w, h, 22, RGB(20, 25, 32), 252);
    draw_utf8_centered(dst, &UF_LG, x, y + 26, w, 46, "MENU RÁPIDO", RGB(114, 240, 240));
    fill_rect(dst, x + 36, y + 86, w - 72, 2, RGB(58, 68, 82));

    const char *labels[7] = {
        "Brilho da Tela", "Volume DAC", "SFX da Interface", "Ondas PSP",
        "Suspender (Deep Sleep)", "Reiniciar", "Desligar"
    };
    for (int i = 0; i < 7; i++) {
        char v[24] = "";
        if (i == 0) snprintf(v, sizeof(v), "%d%%", st->cfg.brightness_pct);
        else if (i == 1) snprintf(v, sizeof(v), "%d%%", st->cfg.volume_pct);
        else if (i == 2) copy_str(v, sizeof(v), sfx_mode_label(st->cfg.sfx_mode));
        else if (i == 3) copy_str(v, sizeof(v), wave_mode_label(st->cfg.wave_mode));
        else if (i == 4) copy_str(v, sizeof(v), "MEM");
        else if (i == 5) copy_str(v, sizeof(v), "REBOOT");
        else copy_str(v, sizeof(v), "OFF");
        uint32_t acc = (i == 6) ? RGB(244, 114, 182) : ((i >= 4) ? RGB(255, 159, 67) : RGB(74, 222, 222));
        draw_list_row(dst, x + 36, y + 108 + i * 76, w - 72, 66, labels[i], v, (i == st->quick_sel), acc);
    }
}

static void render_frame(const app_t *st, double t, float peak) {
    memcpy(g_canvas, g_bg, sizeof(g_bg));
    draw_psp_waves(g_canvas, t, st->cfg.wave_mode, st->wave_boost);
    draw_header_dynamic(g_canvas, st, t, peak);

    if (st->view == VIEW_DIAG) {
        draw_diag_view(g_canvas, st);
    } else if (st->view == VIEW_WIFI) {
        draw_wifi_view(g_canvas, st);
    } else if (st->view == VIEW_OTA) {
        draw_ota_view(g_canvas, st);
    } else if (st->view == VIEW_OSK) {
        draw_osk_view(g_canvas, st);
    } else {
        draw_xmb_bar(g_canvas, st);
        draw_xmb_content(g_canvas, st);
        if (st->view == VIEW_QUICK) {
            draw_quick_menu(g_canvas, st);
        }
    }

    /* Toast flutuante ou barra de hold (reboot/poweroff) */
    if (st->hold_sel_sta > 0.05) {
        draw_bevel_panel(g_canvas, 460, 166, 680, 52, 14, RGB(18, 22, 28), 250);
        int pw = (int)((st->hold_sel_sta / 1.0) * 660.0);
        if (pw > 660) pw = 660;
        fill_round_rect_alpha(g_canvas, 470, 174, pw, 36, 10, RGB(255, 159, 67), 240);
        draw_utf8_centered(g_canvas, &UF_SM, 460, 166, 680, 52, "SEGURE SEL+STA PARA REINICIAR", RGB(12, 16, 20));
    } else if (st->hold_pwr > 0.25) {
        draw_bevel_panel(g_canvas, 460, 166, 680, 52, 14, RGB(18, 22, 28), 250);
        int pw = (int)((st->hold_pwr / 2.0) * 660.0);
        if (pw > 660) pw = 660;
        fill_round_rect_alpha(g_canvas, 470, 174, pw, 36, 10, RGB(244, 114, 182), 240);
        draw_utf8_centered(g_canvas, &UF_SM, 460, 166, 680, 52, "SEGURE POWER PARA DESLIGAR", RGB(12, 16, 20));
    }

    /* Barra inferior de atalhos */
    fill_rect(g_canvas, 0, LH - 102, LW, 2, RGB(58, 68, 82));
    fill_rect(g_canvas, 0, LH - 100, LW, 100, RGB(18, 22, 28));
    int hx = 60, hy = LH - 69;
    if (st->view == VIEW_DIAG) {
        draw_key_hint(g_canvas, &hx, hy, "B", "VOLTAR À XMB");
        draw_key_hint(g_canvas, &hx, hy, "MENU+VOL", "BRILHO");
        draw_key_hint(g_canvas, &hx, hy, "SEL+STA", "REBOOT");
        draw_key_hint(g_canvas, &hx, hy, "PWR 2S", "DESLIGAR");
    } else if (st->view == VIEW_WIFI) {
        draw_key_hint(g_canvas, &hx, hy, "A", "SELECIONAR");
        draw_key_hint(g_canvas, &hx, hy, "Y", "BUSCAR");
        draw_key_hint(g_canvas, &hx, hy, "X", "ESQUECER");
        draw_key_hint(g_canvas, &hx, hy, "B", "VOLTAR");
    } else if (st->view == VIEW_OTA) {
        draw_key_hint(g_canvas, &hx, hy, "A", "EXECUTAR");
        draw_key_hint(g_canvas, &hx, hy, "B", "VOLTAR");
        draw_key_hint(g_canvas, &hx, hy, "HOME", "MENU");
    } else if (st->view == VIEW_OSK) {
        draw_key_hint(g_canvas, &hx, hy, "A", "TECLA");
        draw_key_hint(g_canvas, &hx, hy, "X", "APAGAR");
        draw_key_hint(g_canvas, &hx, hy, "Y", "PÁGINA");
        draw_key_hint(g_canvas, &hx, hy, "SEL", "OCULTAR");
        draw_key_hint(g_canvas, &hx, hy, "STA", "OK");
        draw_key_hint(g_canvas, &hx, hy, "B", "CANCELAR");
    } else if (st->view == VIEW_QUICK) {
        draw_key_hint(g_canvas, &hx, hy, "A", "APLICAR");
        draw_key_hint(g_canvas, &hx, hy, "←/→", "AJUSTAR");
        draw_key_hint(g_canvas, &hx, hy, "B / HOME", "FECHAR");
    } else if (st->view == VIEW_ROMS) {
        const platform_t *p = &g_platforms[st->cat == CAT_JOGOS ? st->sel[CAT_JOGOS] : 0];
        int is_dir = (st->rom_count > 0 && st->rom_sel < st->rom_count && st->rom_files[st->rom_sel].is_dir);
        draw_key_hint(g_canvas, &hx, hy, "A", is_dir ? "ABRIR" : "JOGAR");
        draw_key_hint(g_canvas, &hx, hy, "B", "VOLTAR");
        draw_key_hint(g_canvas, &hx, hy, "X", "FAVORITO");
        if (p->core_alt) draw_key_hint(g_canvas, &hx, hy, "Y", "CORE");
        else draw_key_hint(g_canvas, &hx, hy, "L/R", "CATEGORIA");
        draw_key_hint(g_canvas, &hx, hy, "HOME", "MENU");
    } else {
        draw_key_hint(g_canvas, &hx, hy, "A", "ABRIR");
        draw_key_hint(g_canvas, &hx, hy, "←/→", (st->cat == CAT_SISTEMA && st->sel[CAT_SISTEMA] >= 2 && st->sel[CAT_SISTEMA] <= 6) ? "AJUSTAR" : "CATEGORIA");
        draw_key_hint(g_canvas, &hx, hy, "L/R", "CATEGORIA");
        draw_key_hint(g_canvas, &hx, hy, "HOME", "MENU RÁPIDO");
    }
}

static void draw_toast_overlay(const app_t *st, double now) {
    if (!st->toast[0] || now >= st->toast_until) return;
    int tw = measure_utf8(&UF_MD, st->toast) + 64;
    if (tw < 300) tw = 300;
    if (tw > 1200) tw = 1200;
    int tx = (LW - tw) / 2;
    draw_bevel_panel(g_canvas, tx, 162, tw, 56, 28, RGB(12, 18, 24), 248);
    draw_round_border(g_canvas, tx, 162, tw, 56, 28, 2, RGB(74, 222, 222), 210);
    draw_utf8_centered(g_canvas, &UF_MD, tx, 162, tw, 56, st->toast, RGB(110, 247, 178));
}

static void draw_launching_overlay(const app_t *st, const platform_t *p) {
    fill_rect_alpha(g_canvas, 0, 0, LW, LH, RGB(6, 9, 13), 215);
    int w = 980, h = 380;
    int x = (LW - w) / 2, y = (LH - h) / 2;
    draw_bevel_panel(g_canvas, x, y, w, h, 24, RGB(18, 23, 30), 252);
    draw_round_border(g_canvas, x, y, w, h, 24, 3, p->accent, 225);
    draw_utf8_centered(g_canvas, &UF_LG, x, y + 36, w, 50, "INICIANDO JOGO...", p->accent);
    fill_rect_alpha(g_canvas, x + 70, y + 102, w - 140, 2, RGB(74, 88, 108), 160);
    draw_utf8_ellipsis(g_canvas, &UF_MD, x + 64, y + 132, w - 128, st->launch_rom_name, RGB(240, 246, 252));
    char meta[160];
    snprintf(meta, sizeof(meta), "%s · %s · ALSA ES9018K2M", p->name, active_core_label(p));
    draw_utf8_ellipsis(g_canvas, &UF_SM, x + 64, y + 188, w - 128, meta, RGB(110, 247, 178));
    draw_bevel_panel(g_canvas, x + 64, y + 252, w - 128, 72, 14, RGB(10, 14, 19), 245);
    draw_utf8_centered(g_canvas, &UF_SM, x + 72, y + 252, w - 144, 72,
                       "MENU: Menu  ·  L3+STA: Sair  ·  L3+R2/L2: Save/Load  ·  L3+B: Shader",
                       RGB(214, 224, 236));
}

/* ---------------- Framebuffer Linear (270 graus) ---------------- */

static inline uint32_t pack_fb_color(uint32_t p, const struct fb_var_screeninfo *vi) {
    uint32_t r = (p >> 16) & 0xFFu;
    uint32_t g = (p >> 8) & 0xFFu;
    uint32_t b = p & 0xFFu;
    uint32_t rc = (vi->red.length < 8) ? (r >> (8 - vi->red.length)) : r;
    uint32_t gc = (vi->green.length < 8) ? (g >> (8 - vi->green.length)) : g;
    uint32_t bc = (vi->blue.length < 8) ? (b >> (8 - vi->blue.length)) : b;
    return (rc << vi->red.offset) | (gc << vi->green.offset) | (bc << vi->blue.offset);
}

static void blit_to_fb(uint8_t *fb, const struct fb_var_screeninfo *vi, const struct fb_fix_screeninfo *fi) {
    int nat_w = (int)vi->xres;
    int nat_h = (int)vi->yres;
    int rotate_270 = (nat_w < nat_h);
    int bpp = (int)(vi->bits_per_pixel / 8);
    uint32_t stride = fi->line_length;
    if (bpp != 4 && bpp != 2) return;

    int max_x = rotate_270 ? nat_h : nat_w;
    int max_y = rotate_270 ? nat_w : nat_h;
    if (max_x > LW) max_x = LW;
    if (max_y > LH) max_y = LH;
    if (max_x <= 0 || max_y <= 0) return;

    int is_xrgb8888 = (bpp == 4 &&
                       vi->red.length == 8 && vi->green.length == 8 && vi->blue.length == 8 &&
                       vi->red.offset == 16 && vi->green.offset == 8 && vi->blue.offset == 0);

    if (!rotate_270) {
        if (is_xrgb8888) {
            size_t row_bytes = (size_t)max_x * 4u;
            for (int ly = 0; ly < max_y; ly++) {
                memcpy(fb + (size_t)ly * stride, g_canvas + (size_t)ly * LW, row_bytes);
            }
            return;
        }
        for (int ly = 0; ly < max_y; ly++) {
            const uint32_t *src_row = g_canvas + (size_t)ly * LW;
            uint8_t *dst_row = fb + (size_t)ly * stride;
            if (bpp == 4) {
                for (int lx = 0; lx < max_x; lx++) g_fb_row32[lx] = pack_fb_color(src_row[lx], vi);
                memcpy(dst_row, g_fb_row32, (size_t)max_x * 4u);
            } else {
                for (int lx = 0; lx < max_x; lx++) g_fb_row16[lx] = (uint16_t)pack_fb_color(src_row[lx], vi);
                memcpy(dst_row, g_fb_row16, (size_t)max_x * 2u);
            }
        }
        return;
    }

    /* Rotacao 270 graus em tiles 32x32 na stack para localidade de cache L1 */
    if (is_xrgb8888) {
        uint32_t tile[32][32];
        for (int ty = 0; ty < max_y; ty += 32) {
            int th = (max_y - ty < 32) ? (max_y - ty) : 32;
            for (int tx = 0; tx < max_x; tx += 32) {
                int tw = (max_x - tx < 32) ? (max_x - tx) : 32;
                for (int r = 0; r < th; r++) {
                    const uint32_t *srow = g_canvas + (size_t)(ty + r) * LW + (size_t)tx;
                    for (int c = 0; c < tw; c++) {
                        tile[tw - 1 - c][r] = srow[c];
                    }
                }
                int base_ny = nat_h - tx - tw;
                size_t cp_bytes = (size_t)th * 4u;
                for (int tr = 0; tr < tw; tr++) {
                    memcpy(fb + (size_t)(base_ny + tr) * stride + (size_t)ty * 4u, tile[tr], cp_bytes);
                }
            }
        }
        return;
    }

    if (bpp == 4) {
        uint32_t tile[32][32];
        for (int ty = 0; ty < max_y; ty += 32) {
            int th = (max_y - ty < 32) ? (max_y - ty) : 32;
            for (int tx = 0; tx < max_x; tx += 32) {
                int tw = (max_x - tx < 32) ? (max_x - tx) : 32;
                for (int r = 0; r < th; r++) {
                    const uint32_t *srow = g_canvas + (size_t)(ty + r) * LW + (size_t)tx;
                    for (int c = 0; c < tw; c++) {
                        tile[tw - 1 - c][r] = pack_fb_color(srow[c], vi);
                    }
                }
                int base_ny = nat_h - tx - tw;
                size_t cp_bytes = (size_t)th * 4u;
                for (int tr = 0; tr < tw; tr++) {
                    memcpy(fb + (size_t)(base_ny + tr) * stride + (size_t)ty * 4u, tile[tr], cp_bytes);
                }
            }
        }
    } else {
        uint16_t tile[32][32];
        for (int ty = 0; ty < max_y; ty += 32) {
            int th = (max_y - ty < 32) ? (max_y - ty) : 32;
            for (int tx = 0; tx < max_x; tx += 32) {
                int tw = (max_x - tx < 32) ? (max_x - tx) : 32;
                for (int r = 0; r < th; r++) {
                    const uint32_t *srow = g_canvas + (size_t)(ty + r) * LW + (size_t)tx;
                    for (int c = 0; c < tw; c++) {
                        tile[tw - 1 - c][r] = (uint16_t)pack_fb_color(srow[c], vi);
                    }
                }
                int base_ny = nat_h - tx - tw;
                size_t cp_bytes = (size_t)th * 2u;
                for (int tr = 0; tr < tw; tr++) {
                    memcpy(fb + (size_t)(base_ny + tr) * stride + (size_t)ty * 2u, tile[tr], cp_bytes);
                }
            }
        }
    }
}

static int save_ppm(const char *path) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return -1;
    fprintf(fp, "P6\n%d %d\n255\n", LW, LH);
    static uint8_t rowbuf[LW * 3];
    for (int y = 0; y < LH; y++) {
        uint32_t *row = g_canvas + (size_t)y * LW;
        for (int x = 0; x < LW; x++) {
            uint32_t p = row[x];
            rowbuf[x * 3 + 0] = (uint8_t)((p >> 16) & 0xFFu);
            rowbuf[x * 3 + 1] = (uint8_t)((p >> 8) & 0xFFu);
            rowbuf[x * 3 + 2] = (uint8_t)(p & 0xFFu);
        }
        if (fwrite(rowbuf, 1, sizeof(rowbuf), fp) != sizeof(rowbuf)) {
            fclose(fp);
            return -1;
        }
    }
    fclose(fp);
    return 0;
}

/* ---------------- Deep Sleep e Acoes do Sistema ---------------- */

static void drain_events(int *ev_fds, int n) {
    struct input_event ev;
    for (int i = 0; i < n; i++) {
        if (ev_fds[i] < 0) continue;
        while (read(ev_fds[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {}
    }
}

static void do_deep_sleep(app_t *st, int *ev_fds) {
    if (st->offline_mock) return;
    if (st->cfg_dirty) save_config(st);

    ultraos_audio_suspend();

    sync();
    write_text_file("/sys/power/state", "mem\n");

    /* Wake: kernel DRM/pwm-backlight retoma no brilho atual; so reescreve se divergir */
    char bbuf[32];
    if (read_text_file("/sys/class/backlight/backlight/brightness", bbuf, sizeof(bbuf)) == 0) {
        int cur_hw = atoi(bbuf);
        if (cur_hw != st->cur_backlight) {
            apply_backlight_pct(st, st->cfg.brightness_pct);
        }
    }
    drain_events(ev_fds, 8);
    memset(st->buttons, 0, sizeof(st->buttons));
    memset(st->prev_buttons, 0, sizeof(st->prev_buttons));
    memset(st->press_count, 0, sizeof(st->press_count));
    st->pwr_down_seen = 0;
    st->hold_pwr = 0.0;
    st->pwr_cooldown_until = now_sec() + 1.25;

    ultraos_audio_resume();
    refresh_telemetry(st);
    ultraos_audio_play(SFX_PULSE);
    show_toast(st, "Acordou · Volume DAC restaurado", 1.8);
}

static void handle_ev(app_t *st, const struct input_event *ev, int accept_abs) {
    if (ev->type == EV_KEY) {
        int b = -1;
        switch (ev->code) {
        case BTN_DPAD_UP:         b = B_UP; break;
        case BTN_DPAD_DOWN:       b = B_DN; break;
        case BTN_DPAD_LEFT:       b = B_LT; break;
        case BTN_DPAD_RIGHT:      b = B_RT; break;
        case BTN_EAST:            b = B_A; break;
        case BTN_SOUTH:           b = B_B; break;
        case BTN_NORTH:           b = B_X; break;
        case BTN_WEST:            b = B_Y; break;
        case BTN_TL:              b = B_L1; break;
        case BTN_TL2:             b = B_L2; break;
        case BTN_TR:              b = B_R1; break;
        case BTN_TR2:             b = B_R2; break;
        case BTN_SELECT:          b = B_SEL; break;
        case BTN_START:           b = B_STA; break;
        case BTN_TRIGGER_HAPPY1:  b = B_HOME; break;
        case BTN_MODE:            b = B_MENU; break;
        case BTN_THUMBL:          b = B_L3; break;
        case KEY_POWER:           b = B_PWR; break;
        case KEY_VOLUMEUP:        b = B_VOLP; break;
        case KEY_VOLUMEDOWN:      b = B_VOLM; break;
        default: break;
        }
        if (b >= 0) {
            st->buttons[b] = (ev->value != 0) ? 1 : 0;
            if (ev->value == 1) st->press_count[b]++;
        }
    } else if (ev->type == EV_ABS && accept_abs) {
        if (ev->code == ABS_X) st->stick_x = ev->value;
        else if (ev->code == ABS_Y) st->stick_y = ev->value;
    }
}

static void adjust_vol(app_t *st, int delta) {
    int nv = st->cfg.volume_pct + delta;
    if (nv < 0) nv = 0;
    if (nv > 100) nv = 100;
    if (nv != st->cfg.volume_pct) {
        st->cfg.volume_pct = nv;
        st->cfg_dirty = 1;
        ultraos_audio_set_volume(nv);
        ultraos_audio_play(SFX_ITEM_MOVE);
        char msg[48];
        snprintf(msg, sizeof(msg), "Volume DAC: %d%%", nv);
        show_toast(st, msg, 1.4);
    }
}

static void adjust_bri(app_t *st, int delta) {
    int nb = st->cfg.brightness_pct + delta;
    if (nb < 10) nb = 10;
    if (nb > 100) nb = 100;
    if (nb != st->cfg.brightness_pct) {
        apply_backlight_pct(st, nb);
        st->cfg_dirty = 1;
        char msg[48];
        snprintf(msg, sizeof(msg), "Brilho da Tela: %d%%", nb);
        show_toast(st, msg, 1.4);
    }
}

static void clamp_list(int *sel, int *scr, int count, int visible) {
    if (count <= 0) { *sel = 0; *scr = 0; return; }
    int ns = *sel % count;
    if (ns < 0) ns += count;
    *sel = ns;
    if (*sel < *scr) *scr = *sel;
    if (*sel >= *scr + visible) *scr = *sel - visible + 1;
    if (*scr < 0) *scr = 0;
}

static int current_list_count(const app_t *st) {
    if (st->cat == CAT_JOGOS) return PLATFORM_COUNT;
    if (st->cat == CAT_PORTS) return st->port_count;
    if (st->cat == CAT_MUSICA) return st->music_count;
    if (st->cat == CAT_CONQUISTAS) return 2;
    return SYS_COUNT;
}

static void adjust_sys_item(app_t *st, int idx, int dir) {
    if (idx == 2) {
        adjust_bri(st, dir * 10);
    } else if (idx == 3) {
        adjust_vol(st, dir * 5);
    } else if (idx == 4) {
        st->cfg.sfx_mode = (st->cfg.sfx_mode + dir + 3) % 3;
        st->cfg_dirty = 1;
        ultraos_audio_set_sfx_mode(st->cfg.sfx_mode);
        ultraos_audio_play(SFX_ITEM_MOVE);
        char msg[48];
        snprintf(msg, sizeof(msg), "SFX PS5: %s", sfx_mode_label(st->cfg.sfx_mode));
        show_toast(st, msg, 1.4);
    } else if (idx == 5) {
        st->cfg.wave_mode = (st->cfg.wave_mode + dir + 4) % 4;
        st->cfg_dirty = 1;
        ultraos_audio_play(SFX_ITEM_MOVE);
        char msg[48];
        snprintf(msg, sizeof(msg), "Ondas PSP: %s", wave_mode_label(st->cfg.wave_mode));
        show_toast(st, msg, 1.4);
    } else if (idx == 6) {
        st->cfg.perf_mode = (st->cfg.perf_mode + dir + 3) % 3;
        st->cfg_dirty = 1;
        apply_perf_mode(st->cfg.perf_mode, st->offline_mock);
        ultraos_audio_play(SFX_ITEM_MOVE);
        char msg[48];
        snprintf(msg, sizeof(msg), "Perfil CPU: %s", perf_mode_label(st->cfg.perf_mode));
        show_toast(st, msg, 1.4);
    }
}

static void switch_category(app_t *st, int delta) {
    int next = (st->cat + delta + CAT_COUNT) % CAT_COUNT;
    if (next != st->cat) {
        st->prev_cat = st->cat;
        st->cat = next;
        st->cat_trans = 0.0f;
    }
    st->view = VIEW_XMB;
    st->wave_boost = 1.0f;
    ultraos_audio_play(SFX_CAT_MOVE);
}

static int btn_edge(const app_t *st, int b) {
    return (st->press_count[b] > 0) || (st->buttons[b] && !st->prev_buttons[b]);
}

static void process_actions(app_t *st, double now, int *ev_fds, int *do_reboot, int *do_poweroff, int *do_sleep) {
    /* Botao HOME abre/fecha Menu Rapido (desativado no teclado virtual) */
    if (btn_edge(st, B_HOME) && st->view != VIEW_OSK) {
        if (st->view == VIEW_QUICK) {
            st->view = st->prev_view;
            ultraos_audio_play(SFX_BACK);
        } else {
            st->prev_view = st->view;
            st->view = VIEW_QUICK;
            st->quick_sel = 0;
            ultraos_audio_play(SFX_PULSE);
        }
        return;
    }

    /* Volume e Brilho globais */
    if (btn_edge(st, B_VOLP)) {
        if (st->buttons[B_MENU]) adjust_bri(st, 10);
        else adjust_vol(st, 5);
    }
    if (btn_edge(st, B_VOLM)) {
        if (st->buttons[B_MENU]) adjust_bri(st, -10);
        else adjust_vol(st, -5);
    }

    /* Na tela de Diagnostico, B ou MENU voltam */
    if (st->view == VIEW_DIAG) {
        if (btn_edge(st, B_B) || btn_edge(st, B_MENU)) {
            st->view = VIEW_XMB;
            ultraos_audio_play(SFX_BACK);
        }
        return;
    }

    /* Cliques rapidos 1-para-1 + auto-repeat responsivo (D-Pad + Analogico TMR) */
    const int dir_btn[4] = { B_UP, B_DN, B_LT, B_RT };
    int raw_dir[4] = {
        st->buttons[B_UP] || (st->stick_y < -380),
        st->buttons[B_DN] || (st->stick_y >  380),
        st->buttons[B_LT] || (st->stick_x < -380),
        st->buttons[B_RT] || (st->stick_x >  380),
    };
    int steps[4] = {0, 0, 0, 0};
    for (int d = 0; d < 4; d++) {
        int pc = st->press_count[dir_btn[d]];
        if (pc > 0) {
            steps[d] = pc;
            st->repeat_at[d] = raw_dir[d] ? (now + 0.22) : 0.0;
        } else if (raw_dir[d]) {
            if (st->repeat_at[d] == 0.0) {
                steps[d] = 1;
                st->repeat_at[d] = now + 0.22;
            } else if (now >= st->repeat_at[d]) {
                steps[d] = 1;
                st->repeat_at[d] = now + 0.065;
            }
        } else {
            st->repeat_at[d] = 0.0;
        }
    }

    int a_edge = btn_edge(st, B_A);
    int b_edge = btn_edge(st, B_B);
    int x_edge = btn_edge(st, B_X);
    int y_edge = btn_edge(st, B_Y);
    int l_edge = btn_edge(st, B_L1);
    int r_edge = btn_edge(st, B_R1);
    int sel_edge = btn_edge(st, B_SEL);
    int sta_edge = btn_edge(st, B_STA);

    if (st->view == VIEW_QUICK) {
        if (b_edge) {
            st->view = st->prev_view;
            ultraos_audio_play(SFX_BACK);
        } else if (steps[0] || steps[1]) {
            int delta = steps[1] - steps[0];
            if (delta != 0) {
                int q = (st->quick_sel + delta) % 7;
                if (q < 0) q += 7;
                st->quick_sel = q;
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        } else if (steps[2] || steps[3]) {
            if (st->quick_sel <= 3) {
                for (int k = 0; k < steps[2]; k++) adjust_sys_item(st, st->quick_sel + 2, -1);
                for (int k = 0; k < steps[3]; k++) adjust_sys_item(st, st->quick_sel + 2, 1);
            }
        } else if (a_edge) {
            if (st->quick_sel <= 3) adjust_sys_item(st, st->quick_sel + 2, 1);
            else if (st->quick_sel == 4) { st->view = st->prev_view; *do_sleep = 1; }
            else if (st->quick_sel == 5) *do_reboot = 1;
            else if (st->quick_sel == 6) *do_poweroff = 1;
        }
        return;
    }

    if (st->view == VIEW_OSK) {
        int confirm = 0;
        if (b_edge) {
            st->view = st->osk_return_view;
            ultraos_audio_play(SFX_BACK);
            return;
        }
        int moved = 0;
        for (int k = 0; k < steps[0]; k++) { /* UP */
            if (st->osk_row == 4) {
                st->osk_row = 3;
                st->osk_col = (st->osk_col * 3) + 1;
                if (st->osk_col > 11) st->osk_col = 11;
            } else if (st->osk_row == 0) {
                st->osk_row = 4;
                st->osk_col = st->osk_col / 3;
                if (st->osk_col > 3) st->osk_col = 3;
            } else {
                st->osk_row--;
            }
            moved = 1;
        }
        for (int k = 0; k < steps[1]; k++) { /* DN */
            if (st->osk_row == 3) {
                st->osk_row = 4;
                st->osk_col = st->osk_col / 3;
                if (st->osk_col > 3) st->osk_col = 3;
            } else if (st->osk_row == 4) {
                st->osk_row = 0;
                st->osk_col = (st->osk_col * 3) + 1;
                if (st->osk_col > 11) st->osk_col = 11;
            } else {
                st->osk_row++;
            }
            moved = 1;
        }
        for (int k = 0; k < steps[2]; k++) { /* LT */
            int cols = (st->osk_row == 4) ? 4 : 12;
            st->osk_col = (st->osk_col + cols - 1) % cols;
            moved = 1;
        }
        for (int k = 0; k < steps[3]; k++) { /* RT */
            int cols = (st->osk_row == 4) ? 4 : 12;
            st->osk_col = (st->osk_col + 1) % cols;
            moved = 1;
        }
        if (moved) ultraos_audio_play(SFX_ITEM_MOVE);
        if (y_edge || r_edge) {
            st->osk_page = (st->osk_page + 1) % 3;
            ultraos_audio_play(SFX_ITEM_MOVE);
        } else if (l_edge) {
            st->osk_page = (st->osk_page + 2) % 3;
            ultraos_audio_play(SFX_ITEM_MOVE);
        } else if (sel_edge) {
            st->osk_mask ^= 1;
            ultraos_audio_play(SFX_ITEM_MOVE);
        } else if (x_edge) {
            size_t len = strlen(st->osk_buf);
            if (len > 0) st->osk_buf[len - 1] = '\0';
            ultraos_audio_play(SFX_BACK);
        } else if (sta_edge) {
            confirm = 1;
        } else if (a_edge) {
            if (st->osk_row == 4) {
                if (st->osk_col == 0) {
                    size_t len = strlen(st->osk_buf);
                    if (len < sizeof(st->osk_buf) - 1) {
                        st->osk_buf[len] = ' ';
                        st->osk_buf[len + 1] = '\0';
                    }
                    ultraos_audio_play(SFX_ITEM_MOVE);
                } else if (st->osk_col == 1) {
                    size_t len = strlen(st->osk_buf);
                    if (len > 0) st->osk_buf[len - 1] = '\0';
                    ultraos_audio_play(SFX_BACK);
                } else if (st->osk_col == 2) {
                    st->osk_page = (st->osk_page + 1) % 3;
                    ultraos_audio_play(SFX_ITEM_MOVE);
                } else {
                    confirm = 1;
                }
            } else {
                char ch = OSK_PAGES[st->osk_page][st->osk_row][st->osk_col];
                size_t len = strlen(st->osk_buf);
                if (len < sizeof(st->osk_buf) - 1) {
                    st->osk_buf[len] = ch;
                    st->osk_buf[len + 1] = '\0';
                }
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        }

        if (confirm) {
            ultraos_audio_play(SFX_CONFIRM);
            if (st->osk_purpose == OSK_WIFI_SSID) {
                if (st->osk_buf[0]) {
                    copy_str(st->osk_pending_ssid, sizeof(st->osk_pending_ssid), st->osk_buf);
                    char title[96];
                    snprintf(title, sizeof(title), "Senha Wi-Fi — %.48s", st->osk_pending_ssid);
                    open_osk(st, OSK_WIFI_PASS, st->osk_return_view, title, "", 1);
                } else {
                    show_toast(st, "SSID vazio — conexão cancelada", 1.8);
                    st->view = st->osk_return_view;
                }
            } else if (st->osk_purpose == OSK_WIFI_PASS) {
                char ssid[64], pass[128];
                copy_str(ssid, sizeof(ssid), st->osk_pending_ssid);
                copy_str(pass, sizeof(pass), st->osk_buf);
                st->view = st->osk_return_view;
                if (ssid[0]) {
                    char msg[96];
                    snprintf(msg, sizeof(msg), "Conectando em %.40s...", ssid);
                    show_toast(st, msg, 2.5);
                    start_bg_task(st, BG_WIFI_CONN, "/usr/bin/ultraos-wifi", "connect", ssid, pass);
                }
            } else if (st->osk_purpose == OSK_OTA_TOKEN) {
                save_ota_token(st, st->osk_buf);
                refresh_ota_status(st);
                st->view = st->osk_return_view;
            } else {
                st->view = st->osk_return_view;
            }
        }
        return;
    }

    if (st->view == VIEW_WIFI) {
        int total = 3 + st->wifi_ap_count;
        clamp_list(&st->wifi_sel, &st->wifi_scroll, total, 9);
        if (b_edge) {
            st->view = VIEW_XMB;
            ultraos_audio_play(SFX_BACK);
        } else if (steps[0] || steps[1]) {
            int delta = steps[1] - steps[0];
            if (delta != 0) {
                st->wifi_sel += delta;
                clamp_list(&st->wifi_sel, &st->wifi_scroll, total, 9);
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        } else if (y_edge) {
            ultraos_audio_play(SFX_CONFIRM);
            show_toast(st, "Buscando redes próximas...", 2.0);
            start_bg_task(st, BG_WIFI_SCAN, "/usr/bin/ultraos-wifi", "scan", NULL, NULL);
        } else if (x_edge) {
            ultraos_audio_play(SFX_BACK);
            show_toast(st, "Esquecendo rede salva...", 1.8);
            start_bg_task(st, BG_WIFI_TOGGLE, "/usr/bin/ultraos-wifi", "forget", NULL, NULL);
        } else if (a_edge) {
            ultraos_audio_play(SFX_CONFIRM);
            if (st->wifi_sel == 0) {
                int is_off = (strcmp(st->wifi_state, "OFF") == 0);
                show_toast(st, is_off ? "Ativando Wi-Fi..." : "Desativando Wi-Fi...", 1.8);
                start_bg_task(st, BG_WIFI_TOGGLE, "/usr/bin/ultraos-wifi", is_off ? "on" : "off", NULL, NULL);
            } else if (st->wifi_sel == 1) {
                show_toast(st, "Buscando redes próximas...", 2.0);
                start_bg_task(st, BG_WIFI_SCAN, "/usr/bin/ultraos-wifi", "scan", NULL, NULL);
            } else if (st->wifi_sel == 2) {
                open_osk(st, OSK_WIFI_SSID, VIEW_WIFI, "Nome da Rede Wi-Fi (SSID)", "", 0);
            } else if (st->wifi_sel - 3 < st->wifi_ap_count) {
                const wifi_ap_t *ap = &st->wifi_aps[st->wifi_sel - 3];
                if (ap->secured) {
                    copy_str(st->osk_pending_ssid, sizeof(st->osk_pending_ssid), ap->ssid);
                    char title[96];
                    snprintf(title, sizeof(title), "Senha Wi-Fi — %.48s", ap->ssid);
                    open_osk(st, OSK_WIFI_PASS, VIEW_WIFI, title, "", 1);
                } else {
                    char msg[96];
                    snprintf(msg, sizeof(msg), "Conectando em %.40s...", ap->ssid);
                    show_toast(st, msg, 2.5);
                    start_bg_task(st, BG_WIFI_CONN, "/usr/bin/ultraos-wifi", "connect", ap->ssid, "");
                }
            }
        }
        return;
    }

    if (st->view == VIEW_OTA) {
        if (b_edge) {
            st->view = VIEW_XMB;
            ultraos_audio_play(SFX_BACK);
        } else if (steps[0] || steps[1]) {
            int delta = steps[1] - steps[0];
            if (delta != 0) {
                int ns = (st->ota_sel + delta) % 6;
                if (ns < 0) ns += 6;
                st->ota_sel = ns;
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        } else if (a_edge) {
            ultraos_audio_play(SFX_CONFIRM);
            if (st->ota_sel == 0) {
                show_toast(st, "Verificando releases no GitHub...", 2.0);
                start_bg_task(st, BG_OTA_CHECK, "/usr/bin/ultraos-ota", "check", NULL, NULL);
            } else if (st->ota_sel == 1) {
                show_toast(st, "Iniciando download e validação OTA...", 2.4);
                start_bg_task(st, BG_OTA_INSTALL, "/usr/bin/ultraos-ota", "install", NULL, NULL);
            } else if (st->ota_sel == 2) {
                show_toast(st, "Validando /ultraos-update.zip no SD...", 2.4);
                start_bg_task(st, BG_OTA_LOCAL, "/usr/bin/ultraos-ota", "install-local", NULL, NULL);
            } else if (st->ota_sel == 3) {
                open_osk(st, OSK_OTA_TOKEN, VIEW_OTA, "Token GitHub (OTA privado)", "", 1);
            } else if (st->ota_sel == 4) {
                show_toast(st, "Restaurando backup anterior...", 2.4);
                start_bg_task(st, BG_OTA_ROLLBACK, "/usr/bin/ultraos-ota", "rollback", NULL, NULL);
            } else if (st->ota_sel == 5) {
                *do_reboot = 1;
            }
        }
        return;
    }

    if (l_edge) { switch_category(st, -1); return; }
    if (r_edge) { switch_category(st, +1); return; }

    if (st->view == VIEW_ROMS) {
        int p_idx = (st->cat == CAT_JOGOS) ? st->sel[CAT_JOGOS] : 0;
        platform_t *p = &g_platforms[p_idx];
        if (b_edge) {
            if (st->rom_subpath[0]) {
                char *sl = strrchr(st->rom_subpath, '/');
                if (sl) *sl = '\0';
                else st->rom_subpath[0] = '\0';
                open_platform_roms(st, p_idx, 0);
            } else {
                st->view = VIEW_XMB;
            }
            ultraos_audio_play(SFX_BACK);
        } else if ((steps[0] || steps[1]) && st->rom_count > 0) {
            int delta = steps[1] - steps[0];
            if (delta != 0) {
                st->rom_sel += delta;
                clamp_list(&st->rom_sel, &st->rom_scroll, st->rom_count, 7);
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        } else if (y_edge && p->core_alt) {
            p->active_core ^= 1;
            st->cfg_dirty = 1;
            ultraos_audio_play(SFX_ITEM_MOVE);
            char msg[80];
            snprintf(msg, sizeof(msg), "Core ativo: %s", active_core_label(p));
            show_toast(st, msg, 1.8);
        } else if (x_edge && st->rom_count > 0 && !st->rom_files[st->rom_sel].is_dir) {
            int added = toggle_favorite(st, p->dir, st->rom_files[st->rom_sel].name);
            ultraos_audio_play(SFX_CHIME);
            show_toast(st, added ? "★ Adicionado aos favoritos" : "Removido dos favoritos", 1.5);
        } else if (a_edge && st->rom_count > 0) {
            const file_item_t *it = &st->rom_files[st->rom_sel];
            if (it->is_dir) {
                if (st->rom_subpath[0]) {
                    size_t cur_len = strlen(st->rom_subpath);
                    size_t add_len = strlen(it->name);
                    if (cur_len + 1 + add_len < sizeof(st->rom_subpath)) {
                        snprintf(st->rom_subpath + cur_len, sizeof(st->rom_subpath) - cur_len, "/%s", it->name);
                        open_platform_roms(st, p_idx, 0);
                        ultraos_audio_play(SFX_CONFIRM);
                    }
                } else {
                    copy_str(st->rom_subpath, sizeof(st->rom_subpath), it->name);
                    open_platform_roms(st, p_idx, 0);
                    ultraos_audio_play(SFX_CONFIRM);
                }
            } else {
                const char *pdir = platform_dir_name(p);
                int w;
                if (st->rom_subpath[0]) {
                    w = snprintf(st->launch_rom_path, sizeof(st->launch_rom_path),
                                 "/mnt/sd/roms/%s/%s/%s", pdir, st->rom_subpath, it->name);
                } else {
                    w = snprintf(st->launch_rom_path, sizeof(st->launch_rom_path),
                                 "/mnt/sd/roms/%s/%s", pdir, it->name);
                }
                if (w > 0 && (size_t)w < sizeof(st->launch_rom_path)) {
                    copy_str(st->launch_rom_name, sizeof(st->launch_rom_name), it->name);
                    st->launch_plat_idx = p_idx;
                    st->pending_launch = 1;
                } else {
                    show_toast(st, "Caminho da ROM muito longo", 2.0);
                }
            }
        }
        return;
    }

    /* VIEW_XMB */
    if (steps[0] || steps[1]) {
        int delta = steps[1] - steps[0];
        if (delta != 0) {
            st->sel[st->cat] += delta;
            clamp_list(&st->sel[st->cat], &st->scroll[st->cat], current_list_count(st), 7);
            ultraos_audio_play(SFX_ITEM_MOVE);
        }
    } else if (steps[2] || steps[3]) {
        int delta = steps[3] - steps[2];
        if (st->cat == CAT_SISTEMA && st->sel[CAT_SISTEMA] >= 2 && st->sel[CAT_SISTEMA] <= 6) {
            for (int k = 0; k < steps[2]; k++) adjust_sys_item(st, st->sel[CAT_SISTEMA], -1);
            for (int k = 0; k < steps[3]; k++) adjust_sys_item(st, st->sel[CAT_SISTEMA], 1);
        } else if (st->cat == CAT_CONQUISTAS && st->sel[CAT_CONQUISTAS] == 0) {
            if ((steps[2] + steps[3]) & 1) {
                st->cfg.ra_mode ^= 1;
                st->cfg_dirty = 1;
            }
            ultraos_audio_play(SFX_ITEM_MOVE);
        } else if (delta != 0) {
            switch_category(st, delta);
        }
    } else if (y_edge && st->cat == CAT_JOGOS) {
        platform_t *p = &g_platforms[st->sel[CAT_JOGOS]];
        if (p->core_alt) {
            p->active_core ^= 1;
            st->cfg_dirty = 1;
            ultraos_audio_play(SFX_ITEM_MOVE);
            char msg[80];
            snprintf(msg, sizeof(msg), "Core %s: %s", p->badge, active_core_label(p));
            show_toast(st, msg, 1.8);
        }
    } else if (a_edge) {
        if (st->cat == CAT_JOGOS) {
            ultraos_audio_play(SFX_CONFIRM);
            open_platform_roms(st, st->sel[CAT_JOGOS], 1);
        } else if (st->cat == CAT_PORTS) {
            ultraos_audio_play(SFX_CONFIRM);
            show_toast(st, "PortMaster chega na base 0.5", 1.8);
        } else if (st->cat == CAT_MUSICA) {
            if (st->sel[CAT_MUSICA] == 0) {
                ultraos_audio_play_demo();
                show_toast(st, "Tocando demo PS5 no DAC ES9018K2M", 2.0);
            } else {
                ultraos_audio_play(SFX_CONFIRM);
                show_toast(st, "Player FLAC/DSD bit-perfect na 0.5", 2.0);
            }
        } else if (st->cat == CAT_CONQUISTAS) {
            if (st->sel[CAT_CONQUISTAS] == 0) {
                st->cfg.ra_mode ^= 1;
                st->cfg_dirty = 1;
                ultraos_audio_play(SFX_CONFIRM);
            } else {
                ultraos_audio_play(SFX_ITEM_MOVE);
                show_toast(st, "RetroAchievements online na 0.5", 1.8);
            }
        } else if (st->cat == CAT_SISTEMA) {
            int s = st->sel[CAT_SISTEMA];
            if (s == 0) {
                ultraos_audio_play(SFX_CONFIRM);
                refresh_wifi_status(st);
                refresh_wifi_scan(st);
                st->view = VIEW_WIFI;
            } else if (s == 1) {
                ultraos_audio_play(SFX_CONFIRM);
                refresh_ota_status(st);
                st->view = VIEW_OTA;
            } else if (s >= 2 && s <= 6) {
                adjust_sys_item(st, s, 1);
            } else if (s == 7) {
                ultraos_audio_play_demo();
                show_toast(st, "Demo PS5 SFX enviada ao DAC", 2.0);
            } else if (s == 8) {
                ultraos_audio_play(SFX_CONFIRM);
                st->view = VIEW_DIAG;
            } else if (s == 9) {
                *do_sleep = 1;
            } else if (s == 10) {
                *do_reboot = 1;
            } else if (s == 11) {
                *do_poweroff = 1;
            }
        }
    }
    (void)ev_fds;
}

static void open_input_devices(int *ev_fds, int *ev_is_joy) {
    for (int i = 0; i < 8; i++) {
        ev_fds[i] = -1;
        ev_is_joy[i] = 0;
        char path[32];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        char name[128];
        memset(name, 0, sizeof(name));
        if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0) {
            if (strstr(name, "gsensor") != NULL) { close(fd); continue; }
            if (strstr(name, "joypad") != NULL || strstr(name, "gkd_atom") != NULL) ev_is_joy[i] = 1;
        }
        ev_fds[i] = fd;
    }
}

static void close_input_devices(int *ev_fds) {
    for (int i = 0; i < 8; i++) {
        if (ev_fds[i] >= 0) {
            close(ev_fds[i]);
            ev_fds[i] = -1;
        }
    }
}

static void send_ra_udp_cmd(const char *cmd) {
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(55355);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    (void)sendto(s, cmd, strlen(cmd), MSG_DONTWAIT, (const struct sockaddr *)&addr, sizeof(addr));
    close(s);
}

static void open_game_monitor_fds(int *pwr_fd, int *vol_fd, int *joy_fd) {
    *pwr_fd = -1;
    *vol_fd = -1;
    *joy_fd = -1;
    for (int i = 0; i < 8; i++) {
        char path[32];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        char name[128];
        memset(name, 0, sizeof(name));
        if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0) {
            if (*pwr_fd < 0 && strstr(name, "pwrkey") != NULL && strstr(name, "bt-") == NULL) {
                *pwr_fd = fd;
                continue;
            }
            if (*vol_fd < 0 && strstr(name, "gpio-keys") != NULL) {
                *vol_fd = fd;
                continue;
            }
            if (*joy_fd < 0 && (strstr(name, "joypad") != NULL || strstr(name, "gkd_atom") != NULL)) {
                *joy_fd = fd;
                continue;
            }
        }
        close(fd);
    }
}

static void read_last_launch_error(char *out, size_t sz) {
    copy_str(out, sz, "Verifique /data/ultraos-launch.log");
    FILE *fp = fopen("/data/ultraos-launch.log", "r");
    if (!fp) return;
    char line[256];
    char first_ra_err[128] = "";
    char last_err[128] = "";
    char last_any[128] = "";
    while (fgets(line, sizeof(line), fp)) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r' || line[l - 1] == ' ')) {
            line[--l] = '\0';
        }
        if (l == 0) continue;
        if (strncmp(line, "ERRO:", 5) == 0) {
            copy_str(last_err, sizeof(last_err), line + (line[5] == ' ' ? 6 : 5));
        } else if (!first_ra_err[0]) {
            const char *er = strstr(line, "[ERROR]");
            if (er) {
                er += 7;
                while (*er == ' ' || *er == '\t' || *er == ':') er++;
                if (*er) copy_str(first_ra_err, sizeof(first_ra_err), er);
            }
        }
        if (strncmp(line, "ULTRAOS_EXIT=", 13) != 0) {
            copy_str(last_any, sizeof(last_any), line);
        }
    }
    fclose(fp);
    if (last_err[0]) copy_str(out, sz, last_err);
    else if (first_ra_err[0]) copy_str(out, sz, first_ra_err);
    else if (last_any[0]) copy_str(out, sz, last_any);
}

static int run_game_session(app_t *st, int *tty_fd, int *fb_fd, uint8_t **fb, size_t *fb_size,
                            struct fb_var_screeninfo *vi, struct fb_fix_screeninfo *fi,
                            int *ev_fds, int *ev_is_joy, int *do_poweroff) {
    const platform_t *p = &g_platforms[st->launch_plat_idx];
    const char *core_spec = active_core_spec(p);

    /* 1. Overlay visual de carregamento */
    draw_launching_overlay(st, p);
    blit_to_fb(*fb, vi, fi);

    /* 2. SFX de confirmacao curto e gravacao de configuracoes */
    ultraos_audio_play(SFX_CONFIRM);
    usleep(140000);
    if (st->cfg_dirty) save_config(st);

    /* 3. Suspende thread de SFX e aguarda fechamento deterministico do PCM */
    ultraos_audio_suspend();

    /* 4. Libera framebuffer, TTY e evdev para o emulador */
    if (*fb && *fb != MAP_FAILED) {
        memset(*fb, 0, *fb_size);
        munmap(*fb, *fb_size);
        *fb = NULL;
    }
    if (*fb_fd >= 0) {
        close(*fb_fd);
        *fb_fd = -1;
    }
    if (*tty_fd >= 0) {
        silence_console_tty(*tty_fd);
        ioctl(*tty_fd, KDSETMODE, KD_TEXT);
        silence_console_tty(*tty_fd);
        close(*tty_fd);
        *tty_fd = -1;
    }
    close_input_devices(ev_fds);

    /* 5. Abre teclas fisicas de Power, Volume e joypad (RO) para monitorar durante o jogo */
    int pwr_fd = -1, vol_fd = -1, joy_fd = -1;
    open_game_monitor_fds(&pwr_fd, &vol_fd, &joy_fd);
    int is_ra_core = (strncmp(core_spec, "standalone:", 11) != 0 &&
                      strncmp(core_spec, "native:", 7) != 0);

    char hc_arg[4];
    char ad_arg[4];
    snprintf(hc_arg, sizeof(hc_arg), "%d", st->cfg.ra_mode ? 1 : 0);
    snprintf(ad_arg, sizeof(ad_arg), "%d", p->analog_dpad ? 1 : 0);

    pid_t pid = fork();
    int wstatus = 0;
    int child_reaped = 0;

    if (pid == 0) {
        setpgid(0, 0);
        if (pwr_fd >= 0) close(pwr_fd);
        if (vol_fd >= 0) close(vol_fd);
        if (joy_fd >= 0) close(joy_fd);
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, 0);
            dup2(devnull, 1);
            dup2(devnull, 2);
            if (devnull > 2) close(devnull);
        }
        char *const argv[] = {
            (char *)"/usr/bin/ultraos-launch",
            (char *)p->dir,
            (char *)core_spec,
            st->launch_rom_path,
            hc_arg,
            ad_arg,
            NULL
        };
        execv("/usr/bin/ultraos-launch", argv);
        _exit(127);
    } else if (pid > 0) {
        setpgid(pid, pid);
        int pwr_down = 0;
        double pwr_t0 = 0.0;
        int l3_held = 0;
        int shader_on = 0;
        double quit_fallback_at = 0.0;

        for (;;) {
            pid_t w = waitpid(pid, &wstatus, WNOHANG);
            if (w == pid || w < 0) {
                child_reaped = 1;
                break;
            }

            double cur = now_sec();
            struct input_event ev;

            /* Ponte de atalhos in-game: MENU, L3+B (shader), L3+Start (fallback quit) */
            if (joy_fd >= 0) {
                while (read(joy_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                    if (ev.type != EV_KEY) continue;
                    if (ev.code == BTN_THUMBL) {
                        l3_held = (ev.value != 0) ? 1 : 0;
                    } else if (ev.code == BTN_MODE && ev.value == 1 && !l3_held && is_ra_core) {
                        send_ra_udp_cmd("MENU_TOGGLE\n");
                    } else if (ev.code == BTN_SOUTH && ev.value == 1 && l3_held && is_ra_core) {
                        char shpath[256];
                        if (read_text_file("/run/ultraos/active-shader.path", shpath, sizeof(shpath)) == 0) {
                            trim_crlf(shpath);
                            if (shpath[0]) {
                                shader_on ^= 1;
                                if (shader_on) {
                                    char cmd[300];
                                    snprintf(cmd, sizeof(cmd), "SET_SHADER %s\n", shpath);
                                    send_ra_udp_cmd(cmd);
                                } else {
                                    send_ra_udp_cmd("SET_SHADER \n");
                                }
                            }
                        }
                    } else if (ev.code == BTN_START && ev.value == 1 && l3_held) {
                        int uqfd = open("/run/ultraos/user-quit", O_WRONLY | O_CREAT | O_TRUNC, 0600);
                        if (uqfd >= 0) {
                            ssize_t wr = write(uqfd, "1\n", 2);
                            (void)wr;
                            close(uqfd);
                        }
                        if (!is_ra_core) {
                            kill(-pid, SIGTERM);
                        } else {
                            quit_fallback_at = cur + 0.45;
                        }
                    }
                }
            }
            if (quit_fallback_at > 0.0 && cur >= quit_fallback_at) {
                send_ra_udp_cmd("QUIT\n");
                quit_fallback_at = 0.0;
            }

            /* Volume fisico direto no mixer do DAC ES9018K2M */
            if (vol_fd >= 0) {
                while (read(vol_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                    if (ev.type == EV_KEY && ev.value != 0) {
                        int delta = 0;
                        if (ev.code == KEY_VOLUMEUP) delta = 5;
                        else if (ev.code == KEY_VOLUMEDOWN) delta = -5;
                        if (delta != 0) {
                            int nv = st->cfg.volume_pct + delta;
                            if (nv < 0) nv = 0;
                            if (nv > 100) nv = 100;
                            if (nv != st->cfg.volume_pct) {
                                st->cfg.volume_pct = nv;
                                st->cfg_dirty = 1;
                                ultraos_audio_set_volume_hw_only(nv);
                            }
                        }
                    }
                }
            }

            /* Power: toque curto = Deep Sleep (SIGSTOP/CONT), segurar 2.5s = Desligar */
            if (pwr_fd >= 0) {
                while (read(pwr_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                    if (ev.type == EV_KEY && ev.code == KEY_POWER && cur >= st->pwr_cooldown_until) {
                        if (ev.value == 1 && !pwr_down) {
                            pwr_down = 1;
                            pwr_t0 = cur;
                        } else if (ev.value == 0 && pwr_down) {
                            double held = cur - pwr_t0;
                            pwr_down = 0;
                            if (held > 0.02 && held < 0.9) {
                                kill(-pid, SIGSTOP);
                                usleep(30000);
                                sync();
                                write_text_file("/sys/power/state", "mem\n");
                                ultraos_audio_wake_restore_hw_only();
                                char bbuf[32];
                                if (read_text_file("/sys/class/backlight/backlight/brightness", bbuf, sizeof(bbuf)) == 0) {
                                    if (atoi(bbuf) != st->cur_backlight) {
                                        apply_backlight_pct(st, st->cfg.brightness_pct);
                                    }
                                }
                                int mon[3] = { pwr_fd, vol_fd, joy_fd };
                                drain_events(mon, 3);
                                l3_held = 0;
                                st->pwr_cooldown_until = now_sec() + 1.25;
                                kill(-pid, SIGCONT);
                            }
                        }
                    }
                }
                if (pwr_down && (cur - pwr_t0) >= 2.5) {
                    kill(-pid, SIGTERM);
                    for (int k = 0; k < 40; k++) {
                        if (waitpid(pid, &wstatus, WNOHANG) == pid) {
                            child_reaped = 1;
                            break;
                        }
                        usleep(50000);
                    }
                    if (!child_reaped) {
                        kill(-pid, SIGKILL);
                        waitpid(pid, &wstatus, 0);
                        child_reaped = 1;
                    }
                    *do_poweroff = 1;
                    break;
                }
            }

            if (!g_running) {
                kill(-pid, SIGTERM);
                waitpid(pid, &wstatus, 0);
                child_reaped = 1;
                break;
            }

            struct timespec req = {0, 30000000};
            nanosleep(&req, NULL);
        }
    } else {
        wstatus = -1;
    }

    if (pwr_fd >= 0) close(pwr_fd);
    if (vol_fd >= 0) close(vol_fd);
    if (joy_fd >= 0) close(joy_fd);
    if (st->cfg_dirty) save_config(st);

    if (*do_poweroff) {
        return 0;
    }

    /* 6. Readquire TTY, framebuffer e evdev */
    usleep(40000);
    *tty_fd = open("/dev/tty0", O_RDWR);
    if (*tty_fd >= 0) {
        silence_console_tty(*tty_fd);
        ioctl(*tty_fd, KDSETMODE, KD_GRAPHICS);
    }

    *fb_fd = open("/dev/fb0", O_RDWR);
    if (*fb_fd < 0) return -1;
    if (ioctl(*fb_fd, FBIOGET_VSCREENINFO, vi) != 0 || ioctl(*fb_fd, FBIOGET_FSCREENINFO, fi) != 0) {
        close(*fb_fd);
        *fb_fd = -1;
        return -1;
    }
    ioctl(*fb_fd, FBIOBLANK, FB_BLANK_UNBLANK);
    ioctl(*fb_fd, FBIOPAN_DISPLAY, vi);
    *fb_size = fi->smem_len;
    *fb = (uint8_t *)mmap(NULL, *fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, *fb_fd, 0);
    if (*fb == MAP_FAILED) {
        *fb = NULL;
        close(*fb_fd);
        *fb_fd = -1;
        return -1;
    }
    memset(*fb, 0, *fb_size);

    open_input_devices(ev_fds, ev_is_joy);
    drain_events(ev_fds, 8);
    memset(st->buttons, 0, sizeof(st->buttons));
    memset(st->prev_buttons, 0, sizeof(st->prev_buttons));
    memset(st->press_count, 0, sizeof(st->press_count));
    memset(st->repeat_at, 0, sizeof(st->repeat_at));
    st->pwr_down_seen = 0;
    st->hold_pwr = 0.0;
    st->pwr_cooldown_until = now_sec() + 0.35;

    ultraos_audio_resume();
    refresh_telemetry(st);

    if (pid < 0) {
        copy_str(st->last_launch, sizeof(st->last_launch), "Erro: fork() falhou");
        show_toast(st, "Falha ao iniciar processo do jogo", 3.0);
    } else if (child_reaped && WIFEXITED(wstatus) && WEXITSTATUS(wstatus) == 0) {
        snprintf(st->last_launch, sizeof(st->last_launch), "OK (cod 0) · %.64s", st->launch_rom_name);
        ultraos_audio_play(SFX_BACK);
        show_toast(st, "Voltou ao UltraOS · eMMC intacto", 2.2);
    } else {
        int rc = (child_reaped && WIFEXITED(wstatus)) ? WEXITSTATUS(wstatus)
               : ((child_reaped && WIFSIGNALED(wstatus)) ? (128 + WTERMSIG(wstatus)) : -1);
        char errline[96];
        read_last_launch_error(errline, sizeof(errline));
        snprintf(st->last_launch, sizeof(st->last_launch), "Erro %d: %.72s", rc, errline);
        char msg[96];
        snprintf(msg, sizeof(msg), "Erro (%d): %.72s", rc, errline);
        show_toast(st, msg, 3.2);
    }
    return 0;
}

int main(int argc, char **argv) {
    static app_t st;
    memset(&st, 0, sizeof(st));
    st.max_backlight = 255;
    st.cur_backlight = 191;
    st.cat = CAT_JOGOS;
    st.sel[CAT_JOGOS] = 1; /* Sega Saturn em foco por padrao */
    st.prev_cat = CAT_JOGOS;
    st.cat_trans = 1.0f;

    build_background();
    build_dial_halo();
    build_cat_icons();

    /* Modos offline de preview visual */
    if (argc >= 3 && (strcmp(argv[1], "--test-render") == 0 ||
                      strcmp(argv[1], "--test-render-sys") == 0 ||
                      strcmp(argv[1], "--test-render-roms") == 0 ||
                      strcmp(argv[1], "--test-render-diag") == 0 ||
                      strcmp(argv[1], "--test-render-wifi") == 0 ||
                      strcmp(argv[1], "--test-render-ota") == 0 ||
                      strcmp(argv[1], "--test-render-osk") == 0)) {
        st.offline_mock = 1;
        load_config(&st);
        ultraos_audio_init(1);
        scan_all_media(&st);
        refresh_telemetry(&st);
        /* Estado Wi-Fi simulado coerente para preview */
        copy_str(st.wifi_state, sizeof(st.wifi_state), "CONNECTED");
        copy_str(st.wifi_ssid, sizeof(st.wifi_ssid), "Casa_5G");
        copy_str(st.wifi_ip, sizeof(st.wifi_ip), "192.168.0.42");
        copy_str(st.wifi_msg, sizeof(st.wifi_msg), "Conectado via bcmdhd RO");
        st.wifi_signal = -48;
        st.wifi_bars = 4;

        if (strcmp(argv[1], "--test-render-sys") == 0) {
            st.cat = CAT_SISTEMA;
            st.sel[CAT_SISTEMA] = 0; /* Wi-Fi */
        } else if (strcmp(argv[1], "--test-render-wifi") == 0) {
            st.cat = CAT_SISTEMA;
            st.view = VIEW_WIFI;
            st.wifi_ap_count = 4;
            st.wifi_aps[0] = (wifi_ap_t){ 4, -48, 1, "Casa_5G" };
            st.wifi_aps[1] = (wifi_ap_t){ 3, -62, 1, "Sala_2.4G" };
            st.wifi_aps[2] = (wifi_ap_t){ 2, -74, 0, "Visitantes" };
            st.wifi_aps[3] = (wifi_ap_t){ 1, -83, 1, "Vizinho_Fibra" };
            st.wifi_sel = 3;
        } else if (strcmp(argv[1], "--test-render-ota") == 0) {
            st.cat = CAT_SISTEMA;
            st.view = VIEW_OTA;
            copy_str(st.ota_state, sizeof(st.ota_state), "AVAILABLE");
            copy_str(st.ota_latest, sizeof(st.ota_latest), "0.5");
            copy_str(st.ota_asset, sizeof(st.ota_asset), "ultraos-0.5-sd-p1.zip");
            copy_str(st.ota_msg, sizeof(st.ota_msg), "Nova versão disponível: 0.5");
            st.ota_size = 2245120L;
            st.ota_progress = 64;
            st.ota_has_backup = 1;
            st.ota_has_token = 1;
            st.ota_sel = 1;
        } else if (strcmp(argv[1], "--test-render-osk") == 0) {
            st.cat = CAT_SISTEMA;
            open_osk(&st, OSK_WIFI_PASS, VIEW_WIFI, "Senha Wi-Fi — Casa_5G", "UltraOS_2026!", 0);
            st.osk_row = 4;
            st.osk_col = 3;
        } else if (strcmp(argv[1], "--test-render-roms") == 0) {
            st.cat = CAT_JOGOS;
            st.sel[CAT_JOGOS] = 3; /* PlayStation (com core trocavel) */
            st.view = VIEW_ROMS;
            st.rom_count = 4;
            copy_str(st.rom_files[0].name, MAX_NAME, "Classicos");
            st.rom_files[0].is_dir = 1;
            copy_str(st.rom_files[1].name, MAX_NAME, "Castlevania - Symphony of the Night.chd");
            copy_str(st.rom_files[2].name, MAX_NAME, "Final Fantasy VII.m3u");
            copy_str(st.rom_files[3].name, MAX_NAME, "Metal Gear Solid.chd");
            copy_str(st.favs[0], sizeof(st.favs[0]), "psx/Castlevania - Symphony of the Night.chd");
            st.fav_count = 1;
            st.rom_sel = 1;
        } else if (strcmp(argv[1], "--test-render-diag") == 0) {
            st.view = VIEW_DIAG;
            copy_str(st.last_launch, sizeof(st.last_launch), "OK (cod 0) · Sonic Adventure.chd");
        } else {
            st.cat = CAT_JOGOS;
            st.sel[CAT_JOGOS] = 1; /* Sega Saturn (mostrando PICO-8 na lista!) */
        }
        st.prev_cat = st.cat;
        st.cat_trans = 1.0f;
        render_frame(&st, 1.35, 0.45f);
        int rc = save_ppm(argv[2]);
        ultraos_audio_shutdown();
        if (rc != 0) return 1;
        printf("[OK] preview XMB gerado: %s (%dx%d P6 PPM)\n", argv[2], LW, LH);
        return 0;
    }

    int devnull_main = open("/dev/null", O_WRONLY);
    if (devnull_main >= 0) {
        dup2(devnull_main, 1);
        dup2(devnull_main, 2);
        if (devnull_main > 2) close(devnull_main);
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    load_config(&st);
    load_favorites(&st);
    refresh_telemetry(&st);
    apply_backlight_pct(&st, st.cfg.brightness_pct);
    apply_perf_mode(st.cfg.perf_mode, 0);

    ultraos_audio_init(0);
    ultraos_audio_set_sfx_mode(st.cfg.sfx_mode);
    ultraos_audio_set_volume(st.cfg.volume_pct);
    ultraos_audio_get_info(st.audio_info, sizeof(st.audio_info));
    scan_all_media(&st);

    int tty_fd = open("/dev/tty0", O_RDWR);
    if (tty_fd >= 0) {
        silence_console_tty(tty_fd);
        ioctl(tty_fd, KDSETMODE, KD_GRAPHICS);
    }

    int fb_fd = open("/dev/fb0", O_RDWR);
    if (fb_fd < 0) {
        if (tty_fd >= 0) { ioctl(tty_fd, KDSETMODE, KD_TEXT); close(tty_fd); }
        ultraos_audio_shutdown();
        return 1;
    }

    struct fb_var_screeninfo vi;
    struct fb_fix_screeninfo fi;
    if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &vi) != 0 || ioctl(fb_fd, FBIOGET_FSCREENINFO, &fi) != 0) {
        close(fb_fd);
        if (tty_fd >= 0) { ioctl(tty_fd, KDSETMODE, KD_TEXT); close(tty_fd); }
        ultraos_audio_shutdown();
        return 1;
    }

    size_t fb_size = fi.smem_len;
    uint8_t *fb = (uint8_t *)mmap(NULL, fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
    if (fb == MAP_FAILED) {
        close(fb_fd);
        if (tty_fd >= 0) { ioctl(tty_fd, KDSETMODE, KD_TEXT); close(tty_fd); }
        ultraos_audio_shutdown();
        return 1;
    }

    int ev_fds[8];
    int ev_is_joy[8];
    open_input_devices(ev_fds, ev_is_joy);

    /* Som de boas-vindas sutil */
    ultraos_audio_play(SFX_PULSE);

    double t0 = now_sec();
    double last_t = t0;
    double last_tel = t0;
    double last_ota_poll = t0;
    int do_reboot = 0, do_poweroff = 0;

    while (g_running) {
        double cur = now_sec();
        double dt = cur - last_t;
        if (dt < 0.0 || dt > 0.25) dt = 0.033;
        last_t = cur;

        poll_bg_task(&st);
        if ((st.bg_kind == BG_OTA_INSTALL || st.bg_kind == BG_OTA_LOCAL) && cur - last_ota_poll >= 0.4) {
            refresh_ota_status(&st);
            last_ota_poll = cur;
        }

        memcpy(st.prev_buttons, st.buttons, sizeof(st.buttons));

        for (int i = 0; i < 8; i++) {
            if (ev_fds[i] < 0) continue;
            struct input_event ev;
            while (read(ev_fds[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                handle_ev(&st, &ev, ev_is_joy[i]);
            }
        }

        /* Transicao rapida (fade out -> brilho na nova categoria, ~180 ms) */
        if (st.cat_trans < 1.0f) {
            st.cat_trans += (float)dt / 0.18f;
            if (st.cat_trans > 1.0f) st.cat_trans = 1.0f;
        }
        st.wave_boost *= 0.90f;

        /* Atalhos globais de energia */
        if (st.buttons[B_SEL] && st.buttons[B_STA]) {
            st.hold_sel_sta += dt;
            if (st.hold_sel_sta >= 1.0) { do_reboot = 1; break; }
        } else {
            st.hold_sel_sta = 0.0;
        }

        int do_sleep = 0;
        int ota_busy = (st.bg_kind == BG_OTA_INSTALL || st.bg_kind == BG_OTA_LOCAL);
        if (cur >= st.pwr_cooldown_until) {
            if (st.buttons[B_PWR]) {
                if (!st.pwr_down_seen) {
                    st.pwr_down_seen = 1;
                    st.pwr_press_time = cur;
                }
                st.hold_pwr = cur - st.pwr_press_time;
                if (st.hold_pwr >= 2.0 && !ota_busy) { do_poweroff = 1; break; }
            } else if (st.pwr_down_seen) {
                double held = cur - st.pwr_press_time;
                st.pwr_down_seen = 0;
                st.hold_pwr = 0.0;
                if (held > 0.02 && held < 0.9 && st.view != VIEW_DIAG && !ota_busy) {
                    do_sleep = 1;
                }
            }
        } else {
            st.pwr_down_seen = 0;
            st.hold_pwr = 0.0;
        }

        if (!do_sleep) {
            process_actions(&st, cur, ev_fds, &do_reboot, &do_poweroff, &do_sleep);
        }
        memset(st.press_count, 0, sizeof(st.press_count));

        if (st.pending_launch) {
            st.pending_launch = 0;
            int lrc = run_game_session(&st, &tty_fd, &fb_fd, &fb, &fb_size, &vi, &fi,
                                       ev_fds, ev_is_joy, &do_poweroff);
            if (do_poweroff) break;
            if (lrc < 0) break;
            last_t = now_sec();
            last_tel = last_t;
            continue;
        }

        if (do_sleep) {
            do_deep_sleep(&st, ev_fds);
            last_t = now_sec();
            continue;
        }

        if (st.cfg_dirty && cur - last_tel >= 1.2) {
            save_config(&st);
        }
        if (cur - last_tel >= 1.5) {
            refresh_telemetry(&st);
            last_tel = cur;
        }

        render_frame(&st, cur - t0, ultraos_audio_get_peak());
        draw_toast_overlay(&st, cur);
        blit_to_fb(fb, &vi, &fi);

        /* Dorme ate o proximo frame (~25 ms) ou acorda imediatamente em qualquer entrada */
        double rem = 0.025 - (now_sec() - cur);
        int wait_ms = (rem > 0.001) ? (int)(rem * 1000.0) : 0;
        struct pollfd pfds[8];
        nfds_t nfds = 0;
        for (int i = 0; i < 8; i++) {
            if (ev_fds[i] >= 0) {
                pfds[nfds].fd = ev_fds[i];
                pfds[nfds].events = POLLIN;
                pfds[nfds].revents = 0;
                nfds++;
            }
        }
        if (nfds > 0 && wait_ms > 0) {
            (void)poll(pfds, nfds, wait_ms);
        } else if (wait_ms > 0) {
            struct timespec req = {0, (long)wait_ms * 1000000L};
            nanosleep(&req, NULL);
        }
    }

    if (st.cfg_dirty) save_config(&st);
    if (st.bg_pid > 0) {
        int reaped = 0;
        kill(-st.bg_pid, SIGTERM);
        for (int k = 0; k < 10; k++) {
            pid_t w = waitpid(st.bg_pid, NULL, WNOHANG);
            if (w == st.bg_pid || w < 0) {
                reaped = 1;
                break;
            }
            usleep(50000);
        }
        if (!reaped) {
            kill(-st.bg_pid, SIGKILL);
            waitpid(st.bg_pid, NULL, 0);
        }
        st.bg_pid = 0;
        st.bg_kind = BG_NONE;
    }
    close_input_devices(ev_fds);
    if (fb && fb != MAP_FAILED) {
        if (do_reboot || do_poweroff) {
            memset(fb, 0, fb_size);
        }
        munmap(fb, fb_size);
    }
    if (fb_fd >= 0) close(fb_fd);
    if (tty_fd >= 0) {
        silence_console_tty(tty_fd);
        ioctl(tty_fd, KDSETMODE, KD_TEXT);
        silence_console_tty(tty_fd);
        close(tty_fd);
    }
    ultraos_audio_shutdown();

    if (do_reboot || do_poweroff) {
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        sync();
        if (getppid() == 1) {
            const char *cmd = do_reboot
                ? "/bin/reboot >/dev/null 2>&1"
                : "/bin/poweroff >/dev/null 2>&1";
            if (system(cmd) == 0) {
                sleep(8);
            }
        }
        if (system("/etc/init.d/rcK >/dev/null 2>&1") != 0) {}
        sync();
        reboot(do_reboot ? LINUX_REBOOT_CMD_RESTART : LINUX_REBOOT_CMD_POWER_OFF);
    }
    return 0;
}
