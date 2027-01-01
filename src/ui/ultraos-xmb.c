/*
 * UltraOS 0.6 - Shell XMB Tactile Anodized Hi-Fi (GKD 350H Ultra / RK3576S)
 *
 * Interface nativa leve (libc + pthread + libm + asound.h via ultraos_audio.c):
 *   - 5 categorias XMB limpas: JOGOS (inclui PICO-8), PORTS, MUSICA, CONQUISTAS, SISTEMA
 *   - Placas anodizadas escovadas 2x supersampled, cantoneiras aparafusadas, icones 3D
 *   - Scraper SteamGridDB API v2 (menu contexto X, lista de resultados, galeria 4x2 e lote)
 *   - Player Hi-Fi nativo (pastas em /music/, FLAC/MP3/WAV/OGG pure-C + fallback helper)
 *   - Tela de login e perfil RetroAchievements (token oficial, zero senha em disco)
 *   - Emulacao jogavel hibrida RO sobre /stock (20 plataformas v1.0, cores 32/64-bit + fallback)
 *   - Shaders LCD3x/fakelottes ativos por padrao (toggle L3+B) + modo manual Abrir RetroArch
 *   - Wi-Fi nativo (bcmdhd RO + wpa_supplicant + iw + udhcpc), Teclado Virtual (OSK) e OTA atomico
 *   - Audio nativo ALSA direto para DAC ESS ES9018K2M com SFX PS5 e headroom -6 dB
 *   - Rolagem 7 em 7 com L2/R2 em todos os menus e listas
 */

#define _DEFAULT_SOURCE
#define ULTRAOS_VER "0.6"

#include "ultraos_audio.h"
#include "ultraos_font.h"
#include "ultraos_img.h"
#include "ultraos_music_dec.h"
#include "ultraos_ui_assets.h"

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
#include <pthread.h>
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

#define RGB(r, g, b) (0xFF000000u | (((uint32_t)(r) & 0xFFu) << 16) | (((uint32_t)(g) & 0xFFu) << 8) | ((uint32_t)(b) & 0xFFu))
#define RGBA(r, g, b, a) ((((uint32_t)(a) & 0xFFu) << 24) | (((uint32_t)(r) & 0xFFu) << 16) | (((uint32_t)(g) & 0xFFu) << 8) | ((uint32_t)(b) & 0xFFu))

#define MAX_FILES 1024
#define MAX_FAVS  256
#define MAX_NAME  96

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
    VIEW_OSK,
    VIEW_MUSIC_PLAYER,
    VIEW_CONTEXT,
    VIEW_SCRAPER,
    VIEW_SCRAPER_PLATS,
    VIEW_SCRAPER_RESULTS,
    VIEW_SCRAPER_IMAGES
};

enum {
    OSK_WIFI_PASS = 0,
    OSK_WIFI_SSID,
    OSK_OTA_TOKEN,
    OSK_RA_USER,
    OSK_RA_PASS,
    OSK_SGDB_KEY,
    OSK_SCRAPER_QUERY
};

enum {
    BG_NONE = 0,
    BG_WIFI_SCAN,
    BG_WIFI_CONN,
    BG_WIFI_TOGGLE,
    BG_OTA_CHECK,
    BG_OTA_INSTALL,
    BG_OTA_LOCAL,
    BG_OTA_ROLLBACK,
    BG_RA_LOGIN,
    BG_RA_PROFILE,
    BG_RA_LOGOUT,
    BG_SCRAPER_SEARCH,
    BG_SCRAPER_IMAGES,
    BG_SCRAPER_THUMBS,
    BG_SCRAPER_APPLY,
    BG_SCRAPER_BATCH
};

#define MAX_SGDB_RESULTS 48
#define MAX_SGDB_IMAGES  48

typedef struct {
    int id;
    int verified;
    char year[8];
    char name[96];
} sgdb_res_t;

typedef struct {
    int id;
    int w;
    int h;
    char style[32];
    char mime[24];
    char thumb_url[256];
    char full_url[256];
} sgdb_img_t;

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
    /* Nintendo (Portateis -> Mesa) */
    { "Game Boy",         "gb",           NULL,         NULL,          "GB",  "60 FPS · 160×144",   "gambatte_libretro.so",         "Gambatte",         "sameboy_libretro.so",       "SameBoy",       RGB(110, 247, 178), 0, 0, 1, 0, 0, "" },
    { "Game Boy Color",   "gbc",          NULL,         NULL,          "GBC", "60 FPS · 160×144",   "gambatte_libretro.so",         "Gambatte",         "sameboy_libretro.so",       "SameBoy",       RGB(163, 230, 53),  0, 0, 1, 0, 0, "" },
    { "Game Boy Advance", "gba",          NULL,         NULL,          "GBA", "60 FPS · 240×160",   "mgba_libretro.so",             "mGBA",             "gpsp_libretro.so",          "gpSP",          RGB(155, 107, 255), 0, 0, 1, 0, 0, "" },
    { "Nintendo DS",      "nds",          NULL,         NULL,          "NDS", "60 FPS · 1600×1440", "melondsds_libretro.so",        "melonDS DS",       "melonds_libretro.so",       "melonDS",       RGB(110, 247, 178), 0, 0, 0, 0, 0, "" },
    { "NES",              "nes",          "fc",         NULL,          "NES", "60 FPS · 256×240",   "fceumm_libretro.so",           "FCEUmm",           "nestopia_libretro.so",      "Nestopia",      RGB(248, 113, 113), 0, 0, 1, 0, 0, "" },
    { "Super Nintendo",   "snes",         "sfc",        NULL,          "SFC", "60 FPS · 256×224",   "snes9x_libretro.so",           "Snes9x",           "bsnes_libretro.so",         "bsnes",         RGB(167, 139, 250), 0, 0, 1, 0, 0, "" },
    { "Nintendo 64",      "n64",          NULL,         NULL,          "N64", "60 FPS · 1600×1440", "mupen64plus_next_libretro.so", "Mupen64Plus-Next", "parallel_n64_libretro.so",  "ParaLLEl N64",  RGB(255, 159, 67),  0, 0, 0, 0, 0, "" },
    /* Sega (Portateis -> Mesa) */
    { "Game Gear",        "gamegear",     "gg",         NULL,          "GG",  "60 FPS · 160×144",   "genesis_plus_gx_libretro.so",  "Genesis Plus GX",  "gearsystem_libretro.so",    "Gearsystem",    RGB(52, 211, 153),  0, 0, 1, 0, 0, "" },
    { "Master System",    "mastersystem", "sms",        NULL,          "SMS", "60 FPS · 256×192",   "genesis_plus_gx_libretro.so",  "Genesis Plus GX",  "smsplus_libretro.so",       "SMS Plus",      RGB(56, 189, 248),  0, 0, 1, 0, 0, "" },
    { "Mega Drive",       "megadrive",    "genesis",    "md",          "MD",  "60 FPS · 320×224",   "genesis_plus_gx_libretro.so",  "Genesis Plus GX",  "picodrive_libretro.so",     "PicoDrive",     RGB(255, 159, 67),  0, 0, 1, 0, 0, "" },
    { "Sega CD",          "segacd",       "megacd",     NULL,          "SCD", "60 FPS · 320×224",   "genesis_plus_gx_libretro.so",  "Genesis Plus GX",  "picodrive_libretro.so",     "PicoDrive",     RGB(74, 222, 222),  0, 1, 1, 0, 0, "" },
    { "Sega 32X",         "sega32x",      "32x",        NULL,          "32X", "60 FPS · 320×224",   "picodrive_libretro.so",        "PicoDrive",        NULL,                        NULL,            RGB(244, 114, 182), 0, 0, 1, 0, 0, "" },
    { "Sega Saturn",      "saturn",       "segasaturn", NULL,          "SAT", "60 FPS · 1600×1440", "yabasanshiro_libretro.so",     "YabaSanshiro",     NULL,                        NULL,            RGB(74, 222, 222),  0, 1, 0, 0, 0, "" },
    { "Dreamcast",        "dreamcast",    "dc",         NULL,          "DC",  "60 FPS · 1600×1440", "flycast_libretro.so",          "Flycast",          "flycast2021_libretro.so",   "Flycast 2021",  RGB(74, 222, 222),  0, 1, 0, 0, 0, "" },
    /* Sony (Portateis -> Mesa) */
    { "PSP",              "psp",          NULL,         NULL,          "PSP", "60 FPS · 1600×1440", "standalone:ppsspp",            "PPSSPP",           NULL,                        NULL,            RGB(74, 222, 222),  0, 1, 0, 0, 0, "" },
    { "PlayStation",      "psx",          "ps1",        "playstation", "PS1", "60 FPS · 1600×1440", "pcsx_rearmed_libretro.so",     "PCSX-ReARMed",     "swanstation_libretro.so",   "SwanStation",   RGB(155, 107, 255), 0, 1, 0, 0, 0, "" },
    /* NEC */
    { "PC Engine",        "pcengine",     "pce",        "tg16",        "PCE", "60 FPS · 256×240",   "beetle_pce_fast_libretro.so",  "Beetle PCE Fast",  "beetle_pce_libretro.so",    "Beetle PCE",    RGB(110, 247, 178), 0, 1, 1, 0, 0, "" },
    /* SNK */
    { "Neo Geo",          "neogeo",       NULL,         NULL,          "NEO", "60 FPS · 320×224",   "fbneo_libretro.so",            "FBNeo",            "geolith_libretro.so",       "Geolith",       RGB(251, 146, 60),  0, 0, 1, 0, 0, "" },
    /* Arcade & Fantasia */
    { "Arcade (FBNeo)",   "fbneo",        "arcade",     "mame",        "ARC", "60 FPS · ARCADE",    "fbneo_libretro.so",            "FBNeo",            "mame2003_plus_libretro.so", "MAME 2003+",    RGB(250, 204, 21),  0, 0, 1, 0, 0, "" },
    { "PICO-8",           "pico8",        "pico-8",     NULL,          "P8",  "60 FPS · 128×128",   "fake08_libretro.so",           "Fake-08",          "native:pico8",              "PICO-8 Nativo", RGB(244, 114, 182), 1, 0, 1, 0, 0, "" },
};
#define PLATFORM_COUNT ((int)(sizeof(g_platforms) / sizeof(g_platforms[0])))

static const char *active_core_spec(const platform_t *p) {
    return (p->active_core && p->core_alt) ? p->core_alt : p->core_primary;
}

static const char *active_core_label(const platform_t *p) {
    return (p->active_core && p->core_alt_label) ? p->core_alt_label : p->core_primary_label;
}

static const char *active_core_runtime(const platform_t *p) {
    const char *spec = active_core_spec(p);
    if (strncmp(spec, "standalone:", 11) == 0) return "STANDALONE";
    if (strncmp(spec, "native:", 7) == 0) return "NATIVO";
    return "RETROARCH";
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
    uint32_t scraper_plat_mask; /* bitmask das 20 plataformas habilitadas no scraper em lote */
    int scraper_overwrite;      /* 0=Somente sem arte, 1=Sobrescrever existentes */
    int scraper_kind;           /* 0=grids, 1=logos, 2=heroes, 3=icons */
} config_t;

typedef struct {
    char name[MAX_NAME];
    char display[MAX_NAME];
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
    double repeat_at[6]; /* 0..3: UP/DN/LT/RT, 4: L2, 5: R2 */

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

    /* Musica Hi-Fi (pastas em /mnt/sd/music/) */
    char music_subpath[256];
    char mp_folder[96];
    char mp_title[MAX_NAME];
    char mp_codec[24];
    int mp_rate;
    int mp_bits;
    int mp_dur_sec;
    int mp_elapsed_sec;
    int mp_playing;
    int mp_paused;
    int mp_track_idx;
    int mp_track_count;
    int mp_btn_sel; /* 0=prev, 1=play/pause, 2=next */
    char mp_err[96];

    /* RetroAchievements */
    int ra_logged;
    char ra_user[64];
    char ra_pending_user[64];
    char ra_pending_pass[128];
    char ra_score[24];
    char ra_soft_score[24];
    char ra_msg[96];

    /* Menu de contexto (botao X em console ou jogo) */
    int ctx_return_view;
    int ctx_is_rom;
    int ctx_plat_idx;
    int ctx_rom_idx;
    int ctx_sel;

    /* Scraper SteamGridDB */
    int scraper_has_key;
    char scraper_key_hint[24];
    char scraper_state[24];
    char scraper_msg[96];
    int scraper_progress;
    int scraper_done;
    int scraper_total;
    int scraper_saved;
    int scraper_sel;
    int scraper_plats_sel;
    int scraper_plats_scroll;

    int sgdb_return_view;
    int sgdb_is_rom;
    int sgdb_plat_idx;
    char sgdb_rom_name[MAX_NAME];
    char sgdb_dest_base[320];
    char sgdb_query[128];
    sgdb_res_t sgdb_res[MAX_SGDB_RESULTS];
    int sgdb_res_count;
    int sgdb_res_sel;
    int sgdb_res_scroll;

    int sgdb_img_game_id;
    char sgdb_img_game_name[96];
    int sgdb_img_kind; /* 0=grids, 1=logos, 2=heroes, 3=icons */
    sgdb_img_t sgdb_imgs[MAX_SGDB_IMAGES];
    int sgdb_img_count;
    int sgdb_img_sel;
    int sgdb_img_row_scroll;
    int sgdb_thumbs_last_page;

    /* Worker assincrono */
    pid_t bg_pid;
    int bg_kind;
} app_t;

static volatile sig_atomic_t g_running = 1;
static uint32_t g_bg[LW * LH];
static uint32_t g_canvas[LW * LH];
static uint32_t g_fb_row32[LW];
static uint16_t g_fb_row16[LW];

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

static void draw_utf8_alpha(uint32_t *dst, const uf_font_t *f, int x, int y, const char *s, uint32_t col, int alpha_mul) {
    if (alpha_mul <= 0) return;
    if (alpha_mul > 255) alpha_mul = 255;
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
                    int a = ((int)srow[rx] * alpha_mul) >> 8;
                    if (a) drow[px] = blend_px(drow[px], cr, cg, cb, a);
                }
            }
        }
        cx += g->xadvance;
    }
}

static void draw_utf8_shadow(uint32_t *dst, const uf_font_t *f, int x, int y, const char *s, uint32_t col, int sh_alpha) {
    draw_utf8_alpha(dst, f, x + 1, y + 2, s, RGB(4, 6, 8), sh_alpha);
    draw_utf8(dst, f, x, y, s, col);
}

static void draw_utf8_glow(uint32_t *dst, const uf_font_t *f, int x, int y, const char *s, uint32_t col, int glow_alpha) {
    if (glow_alpha > 0) {
        int a1 = glow_alpha / 3;
        int a2 = glow_alpha / 5;
        draw_utf8_alpha(dst, f, x - 2, y, s, col, a2);
        draw_utf8_alpha(dst, f, x + 2, y, s, col, a2);
        draw_utf8_alpha(dst, f, x, y - 2, s, col, a2);
        draw_utf8_alpha(dst, f, x, y + 2, s, col, a2);
        draw_utf8_alpha(dst, f, x - 1, y, s, col, a1);
        draw_utf8_alpha(dst, f, x + 1, y, s, col, a1);
        draw_utf8_alpha(dst, f, x, y - 1, s, col, a1);
        draw_utf8_alpha(dst, f, x, y + 1, s, col, a1);
    }
    draw_utf8(dst, f, x, y, s, col);
}

static void draw_utf8_centered_shadow(uint32_t *dst, const uf_font_t *f, int x, int y, int w, int h, const char *s, uint32_t col) {
    int tw = measure_utf8(f, s);
    int ty = y + (h - f->line_height) / 2;
    draw_utf8_shadow(dst, f, x + (w - tw) / 2, ty, s, col, 165);
}

static void draw_utf8_centered_glow(uint32_t *dst, const uf_font_t *f, int x, int y, int w, int h, const char *s, uint32_t col, int glow_alpha) {
    int tw = measure_utf8(f, s);
    int ty = y + (h - f->line_height) / 2;
    draw_utf8_glow(dst, f, x + (w - tw) / 2, ty, s, col, glow_alpha);
}

static void format_ellipsis_buf(const uf_font_t *f, int max_w, const char *s, char *out, size_t out_sz) {
    if (measure_utf8(f, s) <= max_w) {
        copy_str(out, out_sz, s);
        return;
    }
    char tmp[160];
    copy_str(tmp, sizeof(tmp), s);
    size_t len = strlen(tmp);
    while (len > 1) {
        len--;
        while (len > 0 && ((unsigned char)tmp[len] & 0xC0) == 0x80) len--;
        char cand[164];
        memcpy(cand, tmp, len);
        memcpy(cand + len, "...", 4);
        if (measure_utf8(f, cand) <= max_w) {
            copy_str(out, out_sz, cand);
            return;
        }
    }
    copy_str(out, out_sz, "...");
}

static void draw_utf8_ellipsis_shadow(uint32_t *dst, const uf_font_t *f, int x, int y, int max_w, const char *s, uint32_t col) {
    char buf[164];
    format_ellipsis_buf(f, max_w, s, buf, sizeof(buf));
    draw_utf8_shadow(dst, f, x, y, buf, col, 170);
}

static void draw_utf8_ellipsis_glow(uint32_t *dst, const uf_font_t *f, int x, int y, int max_w, const char *s, uint32_t col, int glow_alpha) {
    char buf[164];
    format_ellipsis_buf(f, max_w, s, buf, sizeof(buf));
    draw_utf8_glow(dst, f, x, y, buf, col, glow_alpha);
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

static void fill_triangle_aa(uint32_t *dst, float x0, float y0, float x1, float y1,
                             float x2, float y2, uint32_t col, int alpha) {
    if (alpha <= 0) return;
    if (alpha > 255) alpha = 255;
    float minxf = x0; if (x1 < minxf) minxf = x1; if (x2 < minxf) minxf = x2;
    float maxxf = x0; if (x1 > maxxf) maxxf = x1; if (x2 > maxxf) maxxf = x2;
    float minyf = y0; if (y1 < minyf) minyf = y1; if (y2 < minyf) minyf = y2;
    float maxyf = y0; if (y1 > maxyf) maxyf = y1; if (y2 > maxyf) maxyf = y2;
    int ix0 = (int)floorf(minxf) - 1; if (ix0 < 0) ix0 = 0;
    int ix1 = (int)ceilf(maxxf) + 1;  if (ix1 >= LW) ix1 = LW - 1;
    int iy0 = (int)floorf(minyf) - 1; if (iy0 < 0) iy0 = 0;
    int iy1 = (int)ceilf(maxyf) + 1;  if (iy1 >= LH) iy1 = LH - 1;
    float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
    if (fabsf(area) < 1e-4f) return;
    float sign = (area > 0.0f) ? 1.0f : -1.0f;
    uint8_t r = (uint8_t)((col >> 16) & 0xFFu);
    uint8_t g = (uint8_t)((col >> 8) & 0xFFu);
    uint8_t b = (uint8_t)(col & 0xFFu);
    for (int py = iy0; py <= iy1; py++) {
        uint32_t *row = dst + (size_t)py * LW;
        for (int px = ix0; px <= ix1; px++) {
            int hits = 0;
            for (int sy = 0; sy < 4; sy++) {
                float fy = (float)py + ((float)sy + 0.5f) * 0.25f;
                for (int sx = 0; sx < 4; sx++) {
                    float fx = (float)px + ((float)sx + 0.5f) * 0.25f;
                    float e0 = ((x1 - x0) * (fy - y0) - (y1 - y0) * (fx - x0)) * sign;
                    float e1 = ((x2 - x1) * (fy - y1) - (y2 - y1) * (fx - x1)) * sign;
                    float e2 = ((x0 - x2) * (fy - y2) - (y0 - y2) * (fx - x2)) * sign;
                    if (e0 >= 0.0f && e1 >= 0.0f && e2 >= 0.0f) hits++;
                }
            }
            if (hits > 0) {
                int a = (alpha * hits) / 16;
                row[px] = blend_px(row[px], r, g, b, a);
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

    int fast_copy = (alpha_mul == 255 && tint_strength == 0);
    uint8_t tr = (uint8_t)((tint_col >> 16) & 0xFFu);
    uint8_t tg = (uint8_t)((tint_col >> 8) & 0xFFu);
    uint8_t tb = (uint8_t)(tint_col & 0xFFu);
    for (int sy = 0; sy < sh; sy++) {
        int py = dy + sy;
        if (py < 0 || py >= LH) continue;
        uint32_t *drow = dst + (size_t)py * LW;
        const uint32_t *srow = src + (size_t)sy * sw;
        if (fast_copy) {
            for (int sx = 0; sx < sw; sx++) {
                int px = dx + sx;
                if (px < 0 || px >= LW) continue;
                uint32_t p = srow[sx];
                uint32_t a = p >> 24;
                if (a == 255u) {
                    drow[px] = p;
                } else if (a > 0u) {
                    drow[px] = blend_px(drow[px], (uint8_t)(p >> 16), (uint8_t)(p >> 8), (uint8_t)p, (int)a);
                }
            }
        } else {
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
}

static void blit_9slice_rgba(uint32_t *dst, int dx, int dy, int dw, int dh,
                             const uint32_t *src, int sw, int sh,
                             int sl, int sr, int st, int sb) {
    if (dw <= 0 || dh <= 0) return;
    int scw = sw - sl - sr;
    int sch = sh - st - sb;
    int dcw = dw - sl - sr;
    int dch = dh - st - sb;
    if (dcw < 0 || dch < 0 || scw <= 0 || sch <= 0) return;

    for (int j = 0; j < dh; j++) {
        int py = dy + j;
        if (py < 0 || py >= LH) continue;
        int sy;
        if (j < st) sy = j;
        else if (j >= st + dch) sy = st + sch + (j - (st + dch));
        else sy = st + ((j - st) * sch) / (dch > 0 ? dch : 1);

        const uint32_t *srow = src + (size_t)sy * sw;
        uint32_t *drow = dst + (size_t)py * LW;

        for (int i = 0; i < dw; i++) {
            int px = dx + i;
            if (px < 0 || px >= LW) continue;
            int sx;
            if (i < sl) sx = i;
            else if (i >= sl + dcw) sx = sl + scw + (i - (sl + dcw));
            else sx = sl + ((i - sl) * scw) / (dcw > 0 ? dcw : 1);

            uint32_t p = srow[sx];
            uint32_t a = p >> 24;
            if (a == 255u) {
                drow[px] = p;
            } else if (a > 0u) {
                drow[px] = blend_px(drow[px], (uint8_t)(p >> 16), (uint8_t)(p >> 8), (uint8_t)p, (int)a);
            }
        }
    }
}

static void blit_indexed_rgba_scaled(uint32_t *dst, int dx, int dy, int dw, int dh,
                                     const uint32_t *pal, const uint8_t *idx, int sw, int sh) {
    for (int j = 0; j < dh; j++) {
        int py = dy + j;
        if (py < 0 || py >= LH) continue;
        int fy = (j * (sh - 1) * 256) / (dh > 1 ? (dh - 1) : 1);
        int sy0 = fy >> 8;
        int sy1 = (sy0 + 1 < sh) ? sy0 + 1 : sy0;
        int wy = fy & 0xFF;
        int iwy = 256 - wy;
        uint32_t *drow = dst + (size_t)py * LW;
        const uint8_t *r0 = idx + (size_t)sy0 * sw;
        const uint8_t *r1 = idx + (size_t)sy1 * sw;

        for (int i = 0; i < dw; i++) {
            int px = dx + i;
            if (px < 0 || px >= LW) continue;
            int fx = (i * (sw - 1) * 256) / (dw > 1 ? (dw - 1) : 1);
            int sx0 = fx >> 8;
            int sx1 = (sx0 + 1 < sw) ? sx0 + 1 : sx0;
            int wx = fx & 0xFF;
            int iwx = 256 - wx;

            uint32_t p00 = pal[r0[sx0]];
            uint32_t p10 = pal[r0[sx1]];
            uint32_t p01 = pal[r1[sx0]];
            uint32_t p11 = pal[r1[sx1]];

            uint32_t a00 = p00 >> 24, a10 = p10 >> 24;
            uint32_t a01 = p01 >> 24, a11 = p11 >> 24;
            if (!(a00 | a10 | a01 | a11)) continue;

            uint32_t w00 = (uint32_t)(iwx * iwy), w10 = (uint32_t)(wx * iwy);
            uint32_t w01 = (uint32_t)(iwx * wy),  w11 = (uint32_t)(wx * wy);
            uint32_t k00 = a00 * w00, k10 = a10 * w10;
            uint32_t k01 = a01 * w01, k11 = a11 * w11;
            uint32_t sum_w = k00 + k10 + k01 + k11;
            if (sum_w == 0u) continue;

            uint32_t a = (sum_w + 32768u) >> 16;
            if (a == 0u) continue;
            if (a > 255u) a = 255u;

            uint64_t half = (uint64_t)(sum_w >> 1);
            uint8_t r = (uint8_t)((((uint64_t)((p00 >> 16) & 0xFFu) * k00 +
                                    (uint64_t)((p10 >> 16) & 0xFFu) * k10 +
                                    (uint64_t)((p01 >> 16) & 0xFFu) * k01 +
                                    (uint64_t)((p11 >> 16) & 0xFFu) * k11 + half) / sum_w) & 0xFFu);
            uint8_t g = (uint8_t)((((uint64_t)((p00 >> 8) & 0xFFu) * k00 +
                                    (uint64_t)((p10 >> 8) & 0xFFu) * k10 +
                                    (uint64_t)((p01 >> 8) & 0xFFu) * k01 +
                                    (uint64_t)((p11 >> 8) & 0xFFu) * k11 + half) / sum_w) & 0xFFu);
            uint8_t b = (uint8_t)((((uint64_t)(p00 & 0xFFu) * k00 +
                                    (uint64_t)(p10 & 0xFFu) * k10 +
                                    (uint64_t)(p01 & 0xFFu) * k01 +
                                    (uint64_t)(p11 & 0xFFu) * k11 + half) / sum_w) & 0xFFu);
            drow[px] = blend_px(drow[px], r, g, b, (int)a);
        }
    }
}

static void draw_plate_panel(uint32_t *dst, int x, int y, int w, int h) {
    if (w >= 48 && h >= 48) {
        blit_9slice_rgba(dst, x - 16, y - 12, w + 32, h + 32,
                         ui_spr_u32(UI_OFF_PLATE_9S), UI_PLATE_9S_W, UI_PLATE_9S_H,
                         UI_PLATE_9S_M, UI_PLATE_9S_M, UI_PLATE_9S_M, UI_PLATE_9S_M);
    } else {
        fill_round_rect_alpha(dst, x, y + 4, w, h, 10, RGB(4, 5, 7), 130);
        fill_round_rect_alpha(dst, x, y, w, h, 10, RGB(44, 48, 54), 245);
        draw_round_border(dst, x, y, w, h, 10, 1, RGB(112, 120, 130), 210);
    }
}

static void draw_recess_panel(uint32_t *dst, int x, int y, int w, int h) {
    if (w >= 36 && h >= 36) {
        blit_9slice_rgba(dst, x - 8, y - 8, w + 16, h + 16,
                         ui_spr_u32(UI_OFF_RECESS_9S), UI_RECESS_9S_W, UI_RECESS_9S_H,
                         UI_RECESS_9S_M, UI_RECESS_9S_M, UI_RECESS_9S_M, UI_RECESS_9S_M);
    } else {
        fill_round_rect_alpha(dst, x, y, w, h, 8, RGB(14, 16, 20), 255);
        draw_round_border(dst, x, y, w, h, 8, 1, RGB(82, 88, 96), 190);
    }
}

static void draw_showcase_frame(uint32_t *dst, int x, int y, int w, int h) {
    if (w >= 88 && h >= 88) {
        blit_9slice_rgba(dst, x - 8, y - 8, w + 16, h + 16,
                         ui_spr_u32(UI_OFF_FRAME_9S), UI_FRAME_9S_W, UI_FRAME_9S_H,
                         UI_FRAME_9S_M, UI_FRAME_9S_M, UI_FRAME_9S_M, UI_FRAME_9S_M);
    } else {
        draw_recess_panel(dst, x, y, w, h);
    }
}

static void draw_bevel_panel(uint32_t *dst, int x, int y, int w, int h, int rad, uint32_t bg, int bg_alpha) {
    fill_round_rect_alpha(dst, x + 2, y + 5, w, h, rad, RGB(4, 5, 7), 145);
    fill_round_rect_alpha(dst, x, y, w, h, rad, bg, bg_alpha);
    draw_round_border(dst, x, y, w, h, rad, 2, RGB(90, 98, 108), 210);
    draw_round_border(dst, x + 2, y + 2, w - 4, h - 4, (rad > 2 ? rad - 2 : 0), 1, RGB(16, 18, 22), 205);
}

/* ---------------- Chassi Anodizado (Pre-renderizado com Assets 2x) ---------------- */

static void build_background(void) {
    /* Grafite neutro anodizado fosco #282a2f -> #16181c -> #0f1114 */
    for (int y = 0; y < LH; y++) {
        double ty = (double)y / (double)(LH - 1);
        double base_r = 39.0 - ty * 20.0;
        double base_g = 41.0 - ty * 21.0;
        double base_b = 45.0 - ty * 22.0;
        int grain = ((y * 37) % 5 == 0) ? 2 : (((y * 17) % 7 == 0) ? -2 : (((y * 11) % 3 == 0) ? 1 : 0));
        uint32_t *row = g_bg + (size_t)y * LW;
        for (int x = 0; x < LW; x++) {
            double nx = ((double)x - LW * 0.5) / (LW * 0.5);
            double ny = ((double)y - LH * 0.34) / (LH * 0.72);
            double vig = 1.0 - 0.28 * (nx * nx + ny * ny);
            if (vig < 0.68) vig = 0.68;
            int r = (int)(base_r * vig) + grain;
            int g = (int)(base_g * vig) + grain;
            int b = (int)(base_b * vig) + grain;
            if (r < 12) r = 12;
            if (r > 255) r = 255;
            if (g < 13) g = 13;
            if (g > 255) g = 255;
            if (b < 15) b = 15;
            if (b > 255) b = 255;
            row[x] = RGB(r, g, b);
        }
    }

    /* Deck superior anodizado segmentado (y=0..158) com 4 modulos */
    for (int y = 0; y < 158; y++) {
        double t = (double)y / 157.0;
        int grain = ((y * 13) % 5 == 0) ? 2 : (((y * 7) % 3 == 0) ? -1 : 0);
        int r = (int)(52.0 - t * 18.0) + grain;
        int g = (int)(55.0 - t * 19.0) + grain;
        int b = (int)(60.0 - t * 20.0) + grain;
        uint32_t *row = g_bg + (size_t)y * LW;
        uint32_t c = RGB(r, g, b);
        for (int x = 0; x < LW; x++) row[x] = c;
    }
    /* Catch-light superior sutil no chassi */
    fill_rect_alpha(g_bg, 0, 0, LW, 2, RGB(120, 128, 138), 115);

    /* Sulco usinado horizontal e sombra projetada suave abaixo do deck */
    fill_rect(g_bg, 0, 158, LW, 2, RGB(10, 12, 15));
    fill_rect(g_bg, 0, 160, LW, 1, RGB(88, 94, 104));
    for (int sy = 0; sy < 18; sy++) {
        int a = 120 - sy * 6;
        if (a > 0) fill_rect_alpha(g_bg, 0, 161 + sy, LW, 1, RGB(4, 5, 7), a);
    }

    /* Divisores verticais usinados dos 4 modulos */
    const int divs[3] = {390, 702, 1086};
    for (int i = 0; i < 3; i++) {
        fill_rect(g_bg, divs[i] - 1, 0, 2, 158, RGB(12, 14, 17));
        fill_rect(g_bg, divs[i] + 1, 0, 1, 158, RGB(84, 90, 100));
    }

    /* Compoe os 4 modulos 2x supersampled no deck superior */
    blit_rgba_alpha(g_bg, 12, 20, ui_spr_u32(UI_OFF_BADGE), UI_BADGE_W, UI_BADGE_H, 255, 0, 0);
    blit_rgba_alpha(g_bg, 403, 27, ui_spr_u32(UI_OFF_DECK_SPEC), UI_DECK_SPEC_W, UI_DECK_SPEC_H, 255, 0, 0);
    blit_rgba_alpha(g_bg, 721, 18, ui_spr_u32(UI_OFF_DECK_THERM), UI_DECK_THERM_W, UI_DECK_THERM_H, 255, 0, 0);
    blit_rgba_alpha(g_bg, 1099, 19, ui_spr_u32(UI_OFF_DECK_STAT), UI_DECK_STAT_W, UI_DECK_STAT_H, 255, 0, 0);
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
    st->cfg.scraper_plat_mask = (1u << PLATFORM_COUNT) - 1u;
    st->cfg.scraper_overwrite = 0;
    st->cfg.scraper_kind = 0;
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
        else if (strcmp(line, "scraper_plat_mask") == 0) {
            st->cfg.scraper_plat_mask = (uint32_t)strtoul(eq + 1, NULL, 0);
        } else if (strcmp(line, "scraper_overwrite") == 0) {
            st->cfg.scraper_overwrite = v ? 1 : 0;
        } else if (strcmp(line, "scraper_kind") == 0) {
            st->cfg.scraper_kind = v;
        } else if (strncmp(line, "core_", 5) == 0) {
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
    st->cfg.scraper_plat_mask &= ((1u << PLATFORM_COUNT) - 1u);
    if (st->cfg.scraper_kind < 0 || st->cfg.scraper_kind > 3) st->cfg.scraper_kind = 0;
}

static void save_config(app_t *st) {
    if (st->offline_mock) { st->cfg_dirty = 0; return; }
    const char *tmp = "/data/ultraos.cfg.tmp";
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    char buf[1280];
    int off = snprintf(buf, sizeof(buf),
                       "brightness_pct=%d\nvolume_pct=%d\nsfx_mode=%d\n"
                       "wave_mode=%d\nperf_mode=%d\nra_mode=%d\n"
                       "scraper_plat_mask=0x%X\nscraper_overwrite=%d\nscraper_kind=%d\n",
                       st->cfg.brightness_pct, st->cfg.volume_pct,
                       st->cfg.sfx_mode, st->cfg.wave_mode,
                       st->cfg.perf_mode, st->cfg.ra_mode,
                       (unsigned int)st->cfg.scraper_plat_mask,
                       st->cfg.scraper_overwrite ? 1 : 0,
                       st->cfg.scraper_kind);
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

static void clean_rom_display_name(const char *raw, int is_dir, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    if (!raw || !*raw) { out[0] = '\0'; return; }
    if (is_dir) { copy_str(out, out_sz, raw); return; }

    char tmp[MAX_NAME];
    copy_str(tmp, sizeof(tmp), raw);
    size_t len = strlen(tmp);

    /* Remove extensao (.p8.png ou .ext alfanumerica de 1..6 caracteres) */
    if (has_ext_ci(tmp, ".p8.png") && len > 7) {
        tmp[len - 7] = '\0';
        len -= 7;
    } else {
        char *dot = strrchr(tmp, '.');
        if (dot && dot > tmp) {
            size_t elen = strlen(dot + 1);
            if (elen >= 1 && elen <= 6) {
                int alnum_ok = 1;
                for (size_t i = 0; i < elen; i++) {
                    if (!isalnum((unsigned char)dot[1 + i])) { alnum_ok = 0; break; }
                }
                if (alnum_ok) { *dot = '\0'; len = (size_t)(dot - tmp); }
            }
        }
    }

    /* Remove tudo entre (...) e [...], colapsa espacos duplos */
    char clean[MAX_NAME];
    size_t j = 0;
    int p_depth = 0, b_depth = 0;
    int prev_space = 1;
    for (size_t i = 0; i < len && j + 1 < sizeof(clean); i++) {
        char c = tmp[i];
        if (c == '(') { p_depth++; continue; }
        if (c == ')') { if (p_depth > 0) p_depth--; continue; }
        if (c == '[') { b_depth++; continue; }
        if (c == ']') { if (b_depth > 0) b_depth--; continue; }
        if (p_depth > 0 || b_depth > 0) continue;
        if (c == ' ' || c == '\t') {
            if (!prev_space) { clean[j++] = ' '; prev_space = 1; }
        } else {
            clean[j++] = c;
            prev_space = 0;
        }
    }
    clean[j] = '\0';

    /* Remove espacos e traco pendente no fim (ex: "Game - (USA)" -> "Game") */
    while (j > 0 && clean[j - 1] == ' ') clean[--j] = '\0';
    if (j >= 2 && clean[j - 2] == ' ' && clean[j - 1] == '-') {
        clean[j - 2] = '\0';
        j -= 2;
        while (j > 0 && clean[j - 1] == ' ') clean[--j] = '\0';
    }

    if (clean[0]) copy_str(out, out_sz, clean);
    else if (tmp[0]) copy_str(out, out_sz, tmp);
    else copy_str(out, out_sz, raw);
}

static int cmp_file_item(const void *a, const void *b) {
    const file_item_t *fa = (const file_item_t *)a;
    const file_item_t *fb = (const file_item_t *)b;
    if (fa->is_dir != fb->is_dir) return fb->is_dir - fa->is_dir;
    const char *da = fa->display[0] ? fa->display : fa->name;
    const char *db = fb->display[0] ? fb->display : fb->name;
    int c = strcasecmp(da, db);
    return (c != 0) ? c : strcasecmp(fa->name, fb->name);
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
        clean_rom_display_name(nm, is_d, out[n].display, sizeof(out[n].display));
        out[n].is_dir = is_d;
        out[n].is_action = 0;
        n++;
    }
    closedir(d);
    if (n > 1) qsort(out, (size_t)n, sizeof(file_item_t), cmp_file_item);
    return n;
}

static int is_audio_file(const char *nm) {
    return has_ext_ci(nm, ".flac") || has_ext_ci(nm, ".wav")  ||
           has_ext_ci(nm, ".mp3")  || has_ext_ci(nm, ".ogg")  ||
           has_ext_ci(nm, ".oga")  || has_ext_ci(nm, ".opus") ||
           has_ext_ci(nm, ".m4a")  || has_ext_ci(nm, ".aac")  ||
           has_ext_ci(nm, ".alac") || has_ext_ci(nm, ".aiff") ||
           has_ext_ci(nm, ".aif")  || has_ext_ci(nm, ".wma")  ||
           has_ext_ci(nm, ".ape")  || has_ext_ci(nm, ".wv")   ||
           has_ext_ci(nm, ".dsf")  || has_ext_ci(nm, ".dff")  ||
           has_ext_ci(nm, ".mp2")  || has_ext_ci(nm, ".mka")  ||
           has_ext_ci(nm, ".webm");
}

static const char *music_base_dir(void) {
    static const char *const cands[] = {
        "/mnt/sd/music",
        "/mnt/sd/Music",
        "/mnt/sd/MUSIC"
    };
    struct stat stbuf;
    for (int i = 0; i < 3; i++) {
        if (stat(cands[i], &stbuf) == 0 && S_ISDIR(stbuf.st_mode)) {
            return cands[i];
        }
    }
    return "/mnt/sd/music";
}

static int scan_folder(const char *path, file_item_t *out, int max_out, int mode) {
    /* mode: 2=ports, 3=music */
    DIR *d = opendir(path);
    if (!d) return 0;
    int n = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && n < max_out) {
        const char *nm = ent->d_name;
        if (nm[0] == '.' || strcasecmp(nm, "System Volume Information") == 0) continue;
        char full[768];
        int written = snprintf(full, sizeof(full), "%s/%s", path, nm);
        if (written < 0 || (size_t)written >= sizeof(full)) continue;
        struct stat stbuf;
        int is_d = (stat(full, &stbuf) == 0 && S_ISDIR(stbuf.st_mode)) ? 1 : 0;
        if (mode == 2) {
            if (!is_d && !has_ext_ci(nm, ".sh")) continue;
        } else if (mode == 3) {
            if (!is_d && !is_audio_file(nm)) continue;
        }
        copy_str(out[n].name, sizeof(out[n].name), nm);
        copy_str(out[n].display, sizeof(out[n].display), nm);
        out[n].is_dir = is_d;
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
        g_platforms[6].count = 42;
        g_platforms[7].count = 65;
        g_platforms[8].count = 88;
        st->port_count = 1;
        copy_str(st->port_files[0].name, MAX_NAME, "PortMaster (fase futura)");
        st->port_files[0].is_action = 1;
        st->music_subpath[0] = '\0';
        st->music_count = 3;
        copy_str(st->music_files[0].name, MAX_NAME, "Bring me the Horizon");
        copy_str(st->music_files[0].display, MAX_NAME, "Bring me the Horizon");
        st->music_files[0].is_dir = 1;
        copy_str(st->music_files[1].name, MAX_NAME, "Synthwave Collective");
        copy_str(st->music_files[1].display, MAX_NAME, "Synthwave Collective");
        st->music_files[1].is_dir = 1;
        copy_str(st->music_files[2].name, MAX_NAME, "01 - Can You Feel My Heart.flac");
        copy_str(st->music_files[2].display, MAX_NAME, "01 - Can You Feel My Heart.flac");
        st->music_files[2].is_dir = 0;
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
    copy_str(st->port_files[0].name, MAX_NAME, "PortMaster (fase futura)");
    st->port_files[0].is_action = 1;
    int pc = scan_folder("/mnt/sd/ports", st->port_files + 1, MAX_FILES - 1, 2);
    st->port_count += pc;

    st->music_subpath[0] = '\0';
    st->music_count = scan_folder(music_base_dir(), st->music_files, MAX_FILES, 3);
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

/* ---------------- Player de Musica Hi-Fi (FLAC/MP3/WAV/OGG nativo + fallback helper) ---------------- */

typedef struct {
    char paths[MAX_FILES][512];
    char names[MAX_FILES][MAX_NAME];
    int count;
    int idx;
    char folder[96];
    char codec[24];
    int rate;
    int bits;
    int dur_sec;
    int elapsed_sec;
    int playing;
    int paused;
    int stop_req;
    int seek_req;
    int seek_target;
    int track_change_req;
    int track_change_idx;
    pid_t dec_pid;
    char err_msg[96];
} music_engine_t;

static pthread_mutex_t g_mp_mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_mp_thread;
static int g_mp_thread_started = 0;
static music_engine_t g_mp;

static void music_ext_upper(const char *name, char *out, size_t sz) {
    const char *dot = strrchr(name, '.');
    if (!dot || !dot[1]) {
        copy_str(out, sz, "AUDIO");
        return;
    }
    dot++;
    size_t i = 0;
    while (i + 1 < sz && dot[i]) {
        out[i] = (char)toupper((unsigned char)dot[i]);
        i++;
    }
    out[i] = '\0';
}

static void music_clean_title(const char *name, char *out, size_t sz) {
    copy_str(out, sz, name);
    char *dot = strrchr(out, '.');
    if (dot && dot != out) *dot = '\0';
}

static int scan_music_dir(app_t *st, int reset_sub) {
    if (st->offline_mock) return st->music_count;
    if (reset_sub) st->music_subpath[0] = '\0';
    const char *base = music_base_dir();
    char path[384];
    if (st->music_subpath[0]) {
        int w = snprintf(path, sizeof(path), "%s/%s", base, st->music_subpath);
        if (w <= 0 || (size_t)w >= sizeof(path)) {
            st->music_count = 0;
            st->sel[CAT_MUSICA] = 0;
            st->scroll[CAT_MUSICA] = 0;
            return 0;
        }
    } else {
        copy_str(path, sizeof(path), base);
    }
    st->music_count = scan_folder(path, st->music_files, MAX_FILES, 3);
    st->sel[CAT_MUSICA] = 0;
    st->scroll[CAT_MUSICA] = 0;
    return st->music_count;
}

static void mp_probe_file(const char *path, char *codec, size_t csz, int *rate, int *bits, int *dur) {
    music_ext_upper(path, codec, csz);
    *rate = 48000;
    *bits = 16;
    *dur = 0;

    ultraos_music_info_t info;
    if (ultraos_dec_probe(path, &info) == 0) {
        copy_str(codec, csz, info.codec);
        if (info.sample_rate > 0) *rate = info.sample_rate;
        if (info.bits > 0) *bits = info.bits;
        if (info.dur_sec >= 0) *dur = info.dur_sec;
        return;
    }

    int pfd[2];
    if (pipe(pfd) != 0) return;
    pid_t pid = fork();
    if (pid == 0) {
        dup2(pfd[1], 1);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) { dup2(dn, 2); if (dn > 2) close(dn); }
        close(pfd[0]);
        close(pfd[1]);
        char *const argv[] = { (char *)"/usr/bin/ultraos-music", (char *)"probe", (char *)path, NULL };
        execv("/usr/bin/ultraos-music", argv);
        _exit(127);
    }
    close(pfd[1]);
    if (pid > 0) {
        char buf[256];
        ssize_t n = read(pfd[0], buf, sizeof(buf) - 1);
        close(pfd[0]);
        waitpid(pid, NULL, 0);
        if (n > 0) {
            buf[n] = '\0';
            char *line = buf;
            while (line && *line) {
                char *nl = strchr(line, '\n');
                if (nl) *nl++ = '\0';
                if (strncmp(line, "CODEC=", 6) == 0 && line[6]) {
                    size_t i = 0;
                    while (i + 1 < csz && line[6 + i]) {
                        codec[i] = (char)toupper((unsigned char)line[6 + i]);
                        i++;
                    }
                    codec[i] = '\0';
                } else if (strncmp(line, "RATE=", 5) == 0) {
                    int v = atoi(line + 5);
                    if (v > 0) *rate = v;
                } else if (strncmp(line, "BITS=", 5) == 0) {
                    int v = atoi(line + 5);
                    if (v > 0) *bits = v;
                } else if (strncmp(line, "DUR=", 4) == 0) {
                    int v = atoi(line + 4);
                    if (v >= 0) *dur = v;
                }
                line = nl;
            }
        }
    } else {
        close(pfd[0]);
    }
}

static void mp_kill_decoder_locked(void) {
    if (g_mp.dec_pid > 0) {
        kill(g_mp.dec_pid, SIGTERM);
        waitpid(g_mp.dec_pid, NULL, 0);
        g_mp.dec_pid = 0;
    }
}

static void mp_ensure_thread_joined(void) {
    if (g_mp_thread_started) {
        pthread_join(g_mp_thread, NULL);
        g_mp_thread_started = 0;
    }
}

static int mp_decode_native(const char *path, int start_sec, int *out_ended) {
    *out_ended = 0;
    ultraos_music_info_t info;
    ultraos_music_dec_t *dec = ultraos_dec_open(path, &info);
    if (!dec) return -1;

    pthread_mutex_lock(&g_mp_mtx);
    copy_str(g_mp.codec, sizeof(g_mp.codec), info.codec);
    if (info.sample_rate > 0) g_mp.rate = info.sample_rate;
    if (info.bits > 0) g_mp.bits = info.bits;
    if (info.dur_sec >= 0) g_mp.dur_sec = info.dur_sec;
    g_mp.err_msg[0] = '\0';
    pthread_mutex_unlock(&g_mp_mtx);

    int base_sec = (start_sec > 0) ? start_sec : 0;
    if (info.dur_sec > 0 && base_sec > info.dur_sec - 1) base_sec = info.dur_sec - 1;
    if (base_sec > 0) {
        (void)ultraos_dec_seek_sec(dec, base_sec);
    }

    int16_t out48[512 * 2];
    uint64_t out_sent = 0;

    for (;;) {
        pthread_mutex_lock(&g_mp_mtx);
        int stop = (g_mp.stop_req || g_mp.track_change_req);
        int seek_req = g_mp.seek_req;
        int seek_tgt = g_mp.seek_target;
        int paused = g_mp.paused;
        if (!seek_req) {
            g_mp.elapsed_sec = base_sec + (int)(out_sent / 48000u);
        } else {
            g_mp.seek_req = 0;
        }
        pthread_mutex_unlock(&g_mp_mtx);

        if (stop) break;
        if (seek_req) {
            if (seek_tgt < 0) seek_tgt = 0;
            if (info.dur_sec > 0 && seek_tgt > info.dur_sec - 1) seek_tgt = info.dur_sec - 1;
            ultraos_audio_music_flush();
            (void)ultraos_dec_seek_sec(dec, seek_tgt);
            base_sec = seek_tgt;
            out_sent = 0;
            pthread_mutex_lock(&g_mp_mtx);
            g_mp.elapsed_sec = base_sec;
            pthread_mutex_unlock(&g_mp_mtx);
            continue;
        }
        if (paused) {
            usleep(25000);
            continue;
        }

        size_t got = ultraos_dec_read_48k(dec, out48, 512);
        if (got == 0) {
            *out_ended = 1;
            break;
        }

        size_t off = 0;
        while (off < got) {
            pthread_mutex_lock(&g_mp_mtx);
            int sreq = (g_mp.stop_req || g_mp.track_change_req || g_mp.seek_req);
            int pr = g_mp.paused;
            pthread_mutex_unlock(&g_mp_mtx);
            if (sreq) break;
            if (pr) {
                usleep(20000);
                continue;
            }
            size_t w = ultraos_audio_music_write(out48 + off * 2u, got - off);
            if (w == 0) {
                usleep(10000);
                continue;
            }
            off += w;
            out_sent += w;
        }
    }

    ultraos_dec_close(dec);
    return 0;
}

static int mp_decode_helper(const char *path, int start_sec, int *out_ended) {
    *out_ended = 0;
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
    char sbuf[16];
    snprintf(sbuf, sizeof(sbuf), "%d", start_sec > 0 ? start_sec : 0);

    pid_t pid = fork();
    if (pid == 0) {
        dup2(pfd[1], 1);
        int dn = open("/dev/null", O_WRONLY);
        if (dn >= 0) { dup2(dn, 2); if (dn > 2) close(dn); }
        close(pfd[0]);
        close(pfd[1]);
        char *const argv[] = {
            (char *)"/usr/bin/ultraos-music", (char *)"decode", (char *)path, sbuf, NULL
        };
        execv("/usr/bin/ultraos-music", argv);
        _exit(127);
    }
    close(pfd[1]);
    if (pid < 0) {
        close(pfd[0]);
        return -1;
    }

    pthread_mutex_lock(&g_mp_mtx);
    g_mp.dec_pid = pid;
    pthread_mutex_unlock(&g_mp_mtx);

    int16_t buf[512 * 2];
    uint64_t out_sent = 0;
    int aborted = 0;
    int eof_seen = 0;
    for (;;) {
        pthread_mutex_lock(&g_mp_mtx);
        int stop = (g_mp.stop_req || g_mp.seek_req || g_mp.track_change_req);
        int paused = g_mp.paused;
        g_mp.elapsed_sec = start_sec + (int)(out_sent / 48000u);
        pthread_mutex_unlock(&g_mp_mtx);
        if (stop) { aborted = 1; break; }
        if (paused) { usleep(25000); continue; }

        ssize_t n = read(pfd[0], buf, sizeof(buf));
        if (n == 0) { eof_seen = 1; break; }
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        size_t frames = (size_t)n / 4u;
        size_t off = 0;
        while (off < frames) {
            pthread_mutex_lock(&g_mp_mtx);
            int sreq = (g_mp.stop_req || g_mp.seek_req || g_mp.track_change_req);
            int pr = g_mp.paused;
            pthread_mutex_unlock(&g_mp_mtx);
            if (sreq) { aborted = 1; break; }
            if (pr) { usleep(20000); continue; }
            size_t w = ultraos_audio_music_write(buf + off * 2u, frames - off);
            if (w == 0) { usleep(10000); continue; }
            off += w;
            out_sent += w;
        }
        if (aborted) break;
    }
    close(pfd[0]);
    int ws = 0;
    int have_ws = 0;
    pthread_mutex_lock(&g_mp_mtx);
    if (aborted) {
        if (g_mp.dec_pid > 0) {
            kill(g_mp.dec_pid, SIGTERM);
            if (waitpid(g_mp.dec_pid, &ws, 0) > 0) have_ws = 1;
            g_mp.dec_pid = 0;
        }
    } else if (g_mp.dec_pid > 0) {
        if (waitpid(g_mp.dec_pid, &ws, 0) > 0) have_ws = 1;
        g_mp.dec_pid = 0;
    }
    pthread_mutex_unlock(&g_mp_mtx);

    if (!aborted && eof_seen && out_sent > 0 && have_ws && WIFEXITED(ws) && WEXITSTATUS(ws) == 0) {
        *out_ended = 1;
    }
    return (aborted || out_sent > 0) ? 0 : -1;
}

static void *music_player_thread_fn(void *arg) {
    (void)arg;
    for (;;) {
        char path[512];
        int start_sec = 0;
        pthread_mutex_lock(&g_mp_mtx);
        if (g_mp.stop_req || g_mp.count <= 0) {
            g_mp.playing = 0;
            g_mp.stop_req = 0;
            pthread_mutex_unlock(&g_mp_mtx);
            ultraos_audio_music_set_active(0);
            break;
        }
        if (g_mp.track_change_req) {
            g_mp.idx = (g_mp.track_change_idx + g_mp.count) % g_mp.count;
            g_mp.track_change_req = 0;
            g_mp.seek_req = 0;
            g_mp.seek_target = 0;
            g_mp.elapsed_sec = 0;
            g_mp.err_msg[0] = '\0';
            ultraos_audio_music_flush();
        }
        if (g_mp.seek_req) {
            start_sec = g_mp.seek_target;
            if (start_sec < 0) start_sec = 0;
            if (g_mp.dur_sec > 0 && start_sec > g_mp.dur_sec - 1) start_sec = g_mp.dur_sec - 1;
            g_mp.seek_req = 0;
            g_mp.elapsed_sec = start_sec;
            ultraos_audio_music_flush();
        } else {
            start_sec = g_mp.elapsed_sec;
        }
        copy_str(path, sizeof(path), g_mp.paths[g_mp.idx]);
        pthread_mutex_unlock(&g_mp_mtx);

        char codec[24];
        int rate = 48000, bits = 16, dur = 0;
        mp_probe_file(path, codec, sizeof(codec), &rate, &bits, &dur);
        pthread_mutex_lock(&g_mp_mtx);
        copy_str(g_mp.codec, sizeof(g_mp.codec), codec);
        g_mp.rate = rate;
        g_mp.bits = bits;
        g_mp.dur_sec = dur;
        g_mp.err_msg[0] = '\0';
        pthread_mutex_unlock(&g_mp_mtx);

        ultraos_audio_music_set_active(1);
        int ended = 0;
        int rc = mp_decode_native(path, start_sec, &ended);
        if (rc != 0) {
            rc = mp_decode_helper(path, start_sec, &ended);
        }

        pthread_mutex_lock(&g_mp_mtx);
        if (g_mp.stop_req) {
            g_mp.playing = 0;
            g_mp.stop_req = 0;
            pthread_mutex_unlock(&g_mp_mtx);
            ultraos_audio_music_set_active(0);
            break;
        }
        if (g_mp.track_change_req || g_mp.seek_req) {
            pthread_mutex_unlock(&g_mp_mtx);
            continue;
        }
        if (ended) {
            g_mp.idx = (g_mp.idx + 1) % g_mp.count;
            g_mp.elapsed_sec = 0;
            pthread_mutex_unlock(&g_mp_mtx);
            continue;
        }
        /* Erro de decodificacao (formato nao suportado ou arquivo invalido): avisa e para */
        g_mp.playing = 0;
        g_mp.paused = 0;
        if (rc != 0) {
            copy_str(g_mp.err_msg, sizeof(g_mp.err_msg), "Formato não suportado");
        } else {
            copy_str(g_mp.err_msg, sizeof(g_mp.err_msg), "Falha na reprodução");
        }
        pthread_mutex_unlock(&g_mp_mtx);
        ultraos_audio_music_set_active(0);
        break;
    }
    return NULL;
}

static void mp_stop(void) {
    if (g_mp_thread_started) {
        pthread_mutex_lock(&g_mp_mtx);
        g_mp.stop_req = 1;
        g_mp.paused = 0;
        mp_kill_decoder_locked();
        pthread_mutex_unlock(&g_mp_mtx);
        ultraos_audio_music_set_paused(0);
        ultraos_audio_music_set_active(0);
        mp_ensure_thread_joined();
    }
    pthread_mutex_lock(&g_mp_mtx);
    g_mp.playing = 0;
    g_mp.paused = 0;
    g_mp.elapsed_sec = 0;
    g_mp.err_msg[0] = '\0';
    pthread_mutex_unlock(&g_mp_mtx);
}

static void mp_launch_thread_at(int idx) {
    mp_ensure_thread_joined();
    pthread_mutex_lock(&g_mp_mtx);
    if (g_mp.count <= 0) {
        pthread_mutex_unlock(&g_mp_mtx);
        return;
    }
    g_mp.idx = (idx + g_mp.count) % g_mp.count;
    g_mp.playing = 1;
    g_mp.paused = 0;
    g_mp.stop_req = 0;
    g_mp.seek_req = 0;
    g_mp.seek_target = 0;
    g_mp.track_change_req = 0;
    g_mp.elapsed_sec = 0;
    g_mp.err_msg[0] = '\0';
    pthread_mutex_unlock(&g_mp_mtx);

    ultraos_audio_music_flush();
    ultraos_audio_music_set_paused(0);
    if (pthread_create(&g_mp_thread, NULL, music_player_thread_fn, NULL) == 0) {
        g_mp_thread_started = 1;
    } else {
        pthread_mutex_lock(&g_mp_mtx);
        g_mp.playing = 0;
        copy_str(g_mp.err_msg, sizeof(g_mp.err_msg), "Erro ao iniciar player");
        pthread_mutex_unlock(&g_mp_mtx);
    }
}

static void mp_start_from_current_list(app_t *st, int clicked_file_idx) {
    if (st->offline_mock) return;
    mp_stop();

    const char *base = music_base_dir();
    char dir_path[384];
    if (st->music_subpath[0]) {
        int dw = snprintf(dir_path, sizeof(dir_path), "%s/%s", base, st->music_subpath);
        if (dw <= 0 || (size_t)dw >= sizeof(dir_path)) return;
    } else {
        copy_str(dir_path, sizeof(dir_path), base);
    }

    pthread_mutex_lock(&g_mp_mtx);
    memset(&g_mp, 0, sizeof(g_mp));
    const char *folder_lbl = st->music_subpath[0] ? strrchr(st->music_subpath, '/') : NULL;
    copy_str(g_mp.folder, sizeof(g_mp.folder),
             st->music_subpath[0] ? (folder_lbl ? folder_lbl + 1 : st->music_subpath) : "music");
    int sel_track = 0;
    for (int i = 0; i < st->music_count && g_mp.count < MAX_FILES; i++) {
        if (st->music_files[i].is_dir) continue;
        if (i == clicked_file_idx) sel_track = g_mp.count;
        int w = snprintf(g_mp.paths[g_mp.count], sizeof(g_mp.paths[0]), "%s/%s",
                         dir_path, st->music_files[i].name);
        if (w <= 0 || (size_t)w >= sizeof(g_mp.paths[0])) continue;
        music_clean_title(st->music_files[i].name, g_mp.names[g_mp.count], sizeof(g_mp.names[0]));
        g_mp.count++;
    }
    if (g_mp.count > 0) {
        g_mp.idx = sel_track;
        copy_str(g_mp.codec, sizeof(g_mp.codec), "AUDIO");
        g_mp.rate = 48000;
        g_mp.bits = 16;
    }
    int count = g_mp.count;
    pthread_mutex_unlock(&g_mp_mtx);

    if (count > 0) {
        mp_launch_thread_at(sel_track);
    }
}

static void mp_sync_to_app(app_t *st) {
    if (st->offline_mock) return;
    pthread_mutex_lock(&g_mp_mtx);
    st->mp_playing = g_mp.playing;
    st->mp_paused = g_mp.paused;
    st->mp_track_idx = g_mp.idx;
    st->mp_track_count = g_mp.count;
    st->mp_rate = g_mp.rate;
    st->mp_bits = g_mp.bits;
    st->mp_dur_sec = g_mp.dur_sec;
    st->mp_elapsed_sec = g_mp.elapsed_sec;
    copy_str(st->mp_folder, sizeof(st->mp_folder), g_mp.folder);
    copy_str(st->mp_codec, sizeof(st->mp_codec), g_mp.codec);
    copy_str(st->mp_err, sizeof(st->mp_err), g_mp.err_msg);
    if (g_mp.count > 0 && g_mp.idx >= 0 && g_mp.idx < g_mp.count) {
        copy_str(st->mp_title, sizeof(st->mp_title), g_mp.names[g_mp.idx]);
    }
    pthread_mutex_unlock(&g_mp_mtx);
}

static void mp_toggle_pause(app_t *st) {
    pthread_mutex_lock(&g_mp_mtx);
    if (g_mp.playing) {
        g_mp.paused ^= 1;
        int p = g_mp.paused;
        pthread_mutex_unlock(&g_mp_mtx);
        ultraos_audio_music_set_paused(p);
        st->mp_paused = p;
        return;
    }
    int count = g_mp.count;
    int idx = g_mp.idx;
    pthread_mutex_unlock(&g_mp_mtx);

    if (count > 0 && !st->offline_mock) {
        mp_launch_thread_at(idx);
    }
}

static void mp_step_track(int delta) {
    pthread_mutex_lock(&g_mp_mtx);
    if (g_mp.playing && g_mp.count > 0) {
        g_mp.track_change_idx = (g_mp.idx + delta + g_mp.count) % g_mp.count;
        g_mp.track_change_req = 1;
        g_mp.paused = 0;
        g_mp.err_msg[0] = '\0';
        mp_kill_decoder_locked();
        pthread_mutex_unlock(&g_mp_mtx);
        ultraos_audio_music_set_paused(0);
        return;
    }
    int count = g_mp.count;
    int next_idx = (count > 0) ? ((g_mp.idx + delta + count) % count) : 0;
    pthread_mutex_unlock(&g_mp_mtx);

    if (count > 0) {
        mp_launch_thread_at(next_idx);
    }
}

static void mp_seek_delta(int delta_sec) {
    pthread_mutex_lock(&g_mp_mtx);
    if (g_mp.playing) {
        int tgt = g_mp.elapsed_sec + delta_sec;
        if (tgt < 0) tgt = 0;
        if (g_mp.dur_sec > 0 && tgt > g_mp.dur_sec - 1) tgt = g_mp.dur_sec - 1;
        g_mp.seek_target = tgt;
        g_mp.seek_req = 1;
        mp_kill_decoder_locked();
    }
    pthread_mutex_unlock(&g_mp_mtx);
}

/* ---------------- Telemetria, Wi-Fi, OTA e RetroAchievements ---------------- */

static void refresh_ra_status(app_t *st) {
    if (st->offline_mock) return;
    FILE *fp = fopen("/data/ultraos-ra.cfg", "r");
    st->ra_logged = 0;
    st->ra_user[0] = '\0';
    copy_str(st->ra_score, sizeof(st->ra_score), "0");
    copy_str(st->ra_soft_score, sizeof(st->ra_soft_score), "0");
    copy_str(st->ra_msg, sizeof(st->ra_msg), "Desconectado");
    if (!fp) return;
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        if (strncmp(line, "RA_LOGGED=", 10) == 0) st->ra_logged = atoi(line + 10) ? 1 : 0;
        else if (strncmp(line, "RA_USER=", 8) == 0) copy_str(st->ra_user, sizeof(st->ra_user), line + 8);
        else if (strncmp(line, "RA_SCORE=", 9) == 0) copy_str(st->ra_score, sizeof(st->ra_score), line + 9);
        else if (strncmp(line, "RA_SOFTCORE_SCORE=", 18) == 0) copy_str(st->ra_soft_score, sizeof(st->ra_soft_score), line + 18);
        else if (strncmp(line, "RA_MSG=", 7) == 0) copy_str(st->ra_msg, sizeof(st->ra_msg), line + 7);
    }
    fclose(fp);
}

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

static const char *scraper_kind_api(int k) {
    switch (k) {
    case 1: return "logos";
    case 2: return "heroes";
    case 3: return "icons";
    default: return "grids";
    }
}

static const char *scraper_kind_label(int k) {
    switch (k) {
    case 1: return "LOGOS";
    case 2: return "HEROES";
    case 3: return "ICONS";
    default: return "GRIDS";
    }
}

static int scraper_selected_plat_count(const app_t *st) {
    int c = 0;
    for (int i = 0; i < PLATFORM_COUNT; i++) {
        if (st->cfg.scraper_plat_mask & (1u << i)) c++;
    }
    return c;
}

static void scraper_build_plats_csv(const app_t *st, char *buf, size_t sz) {
    if (!buf || sz == 0) return;
    buf[0] = '\0';
    size_t off = 0;
    for (int i = 0; i < PLATFORM_COUNT; i++) {
        if (!(st->cfg.scraper_plat_mask & (1u << i))) continue;
        int w = snprintf(buf + off, sz - off, "%s%s", off ? "," : "", g_platforms[i].dir);
        if (w <= 0 || (size_t)w >= sz - off) break;
        off += (size_t)w;
    }
}

static void refresh_scraper_status(app_t *st) {
    if (st->offline_mock) return;
    FILE *fp = fopen("/run/ultraos-scraper.status", "r");
    if (!fp) {
        FILE *cf = fopen("/data/ultraos-scraper.cfg", "r");
        st->scraper_has_key = 0;
        st->scraper_key_hint[0] = '\0';
        if (cf) {
            char line[256];
            while (fgets(line, sizeof(line), cf)) {
                trim_crlf(line);
                if (strncmp(line, "SGDB_API_KEY=", 13) == 0 && line[13]) {
                    size_t kl = strlen(line + 13);
                    st->scraper_has_key = 1;
                    if (kl > 6) snprintf(st->scraper_key_hint, sizeof(st->scraper_key_hint), "****%s", line + 13 + kl - 4);
                    else copy_str(st->scraper_key_hint, sizeof(st->scraper_key_hint), "****");
                }
            }
            fclose(cf);
        }
        copy_str(st->scraper_state, sizeof(st->scraper_state), "IDLE");
        copy_str(st->scraper_msg, sizeof(st->scraper_msg), st->scraper_has_key ? "Pronto" : "Configure a API Key");
        st->scraper_progress = 0;
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        trim_crlf(line);
        if (strncmp(line, "STATE=", 6) == 0) copy_str(st->scraper_state, sizeof(st->scraper_state), line + 6);
        else if (strncmp(line, "HAS_KEY=", 8) == 0) st->scraper_has_key = atoi(line + 8) ? 1 : 0;
        else if (strncmp(line, "KEY_HINT=", 9) == 0) copy_str(st->scraper_key_hint, sizeof(st->scraper_key_hint), line + 9);
        else if (strncmp(line, "PROGRESS=", 9) == 0) st->scraper_progress = atoi(line + 9);
        else if (strncmp(line, "DONE_CNT=", 9) == 0) st->scraper_done = atoi(line + 9);
        else if (strncmp(line, "TOTAL_CNT=", 10) == 0) st->scraper_total = atoi(line + 10);
        else if (strncmp(line, "SAVED_CNT=", 10) == 0) st->scraper_saved = atoi(line + 10);
        else if (strncmp(line, "MSG=", 4) == 0) copy_str(st->scraper_msg, sizeof(st->scraper_msg), line + 4);
    }
    fclose(fp);
}

static void refresh_scraper_results(app_t *st) {
    if (st->offline_mock) return;
    st->sgdb_res_count = 0;
    st->sgdb_res_sel = 0;
    st->sgdb_res_scroll = 0;
    FILE *fp = fopen("/run/ultraos-scraper-results.tsv", "r");
    if (!fp) return;
    char line[256];
    while (fgets(line, sizeof(line), fp) && st->sgdb_res_count < MAX_SGDB_RESULTS) {
        trim_crlf(line);
        char *c1 = strchr(line, '\t');
        if (!c1) continue;
        *c1++ = '\0';
        char *c2 = strchr(c1, '\t');
        if (!c2) continue;
        *c2++ = '\0';
        char *c3 = strchr(c2, '\t');
        if (c3) *c3++ = '\0';
        sgdb_res_t *r = &st->sgdb_res[st->sgdb_res_count++];
        memset(r, 0, sizeof(*r));
        r->id = atoi(line);
        copy_str(r->name, sizeof(r->name), c1);
        copy_str(r->year, sizeof(r->year), c2);
        r->verified = (c3 && atoi(c3)) ? 1 : 0;
    }
    fclose(fp);
}

static void refresh_scraper_images(app_t *st) {
    if (st->offline_mock) return;
    st->sgdb_img_count = 0;
    st->sgdb_img_sel = 0;
    st->sgdb_img_row_scroll = 0;
    st->sgdb_thumbs_last_page = 0;
    FILE *fp = fopen("/run/ultraos-scraper-images.tsv", "r");
    if (!fp) return;
    char line[768];
    while (fgets(line, sizeof(line), fp) && st->sgdb_img_count < MAX_SGDB_IMAGES) {
        trim_crlf(line);
        char *p[7];
        int np = 0;
        char *cur = line;
        p[np++] = cur;
        while (np < 7) {
            char *tab = strchr(cur, '\t');
            if (!tab) break;
            *tab = '\0';
            cur = tab + 1;
            p[np++] = cur;
        }
        if (np < 7) continue;
        sgdb_img_t *im = &st->sgdb_imgs[st->sgdb_img_count++];
        memset(im, 0, sizeof(*im));
        im->id = atoi(p[0]);
        im->w = atoi(p[1]);
        im->h = atoi(p[2]);
        copy_str(im->style, sizeof(im->style), p[3]);
        copy_str(im->mime, sizeof(im->mime), p[4]);
        copy_str(im->thumb_url, sizeof(im->thumb_url), p[5]);
        copy_str(im->full_url, sizeof(im->full_url), p[6]);
    }
    fclose(fp);
}

static int start_bg_task4(app_t *st, int kind, const char *bin, const char *a1, const char *a2, const char *a3, const char *a4) {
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
            (char *)a4,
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

static int start_bg_task(app_t *st, int kind, const char *bin, const char *a1, const char *a2, const char *a3) {
    return start_bg_task4(st, kind, bin, a1, a2, a3, NULL);
}

static void scraper_begin_search(app_t *st, const char *query) {
    if (!query || !query[0]) {
        show_toast(st, "Termo de busca vazio", 1.8);
        return;
    }
    copy_str(st->sgdb_query, sizeof(st->sgdb_query), query);
    st->sgdb_res_count = 0;
    st->sgdb_res_sel = 0;
    st->sgdb_res_scroll = 0;
    st->view = VIEW_SCRAPER_RESULTS;
    copy_str(st->scraper_state, sizeof(st->scraper_state), "SEARCHING");
    copy_str(st->scraper_msg, sizeof(st->scraper_msg), "Buscando no SteamGridDB...");
    start_bg_task(st, BG_SCRAPER_SEARCH, "/usr/bin/ultraos-scraper", "search", st->sgdb_query, NULL);
}

static void scraper_begin_images(app_t *st, int game_id, const char *game_name, int kind) {
    if (game_id <= 0) return;
    st->sgdb_img_game_id = game_id;
    copy_str(st->sgdb_img_game_name, sizeof(st->sgdb_img_game_name), game_name ? game_name : "");
    st->sgdb_img_kind = (kind >= 0 && kind <= 3) ? kind : 0;
    st->sgdb_img_count = 0;
    st->sgdb_img_sel = 0;
    st->sgdb_img_row_scroll = 0;
    st->sgdb_thumbs_last_page = -1;
    st->view = VIEW_SCRAPER_IMAGES;
    char idbuf[24];
    snprintf(idbuf, sizeof(idbuf), "%d", game_id);
    copy_str(st->scraper_state, sizeof(st->scraper_state), "LOADING");
    copy_str(st->scraper_msg, sizeof(st->scraper_msg), "Baixando lista de imagens...");
    start_bg_task(st, BG_SCRAPER_IMAGES, "/usr/bin/ultraos-scraper", "images", idbuf,
                  scraper_kind_api(st->sgdb_img_kind));
}

static void scraper_maybe_fetch_thumbs(app_t *st) {
    if (st->offline_mock || st->bg_pid > 0 || st->sgdb_img_count <= 0) return;
    int page = st->sgdb_img_row_scroll / 2;
    if (page == st->sgdb_thumbs_last_page) return;
    int start = page * 8;
    int missing = 0;
    for (int i = start; i < start + 8 && i < st->sgdb_img_count; i++) {
        char p[96];
        snprintf(p, sizeof(p), "/tmp/ultraos-sgdb-thumbs/%d.img", st->sgdb_imgs[i].id);
        if (access(p, R_OK) != 0) { missing = 1; break; }
    }
    st->sgdb_thumbs_last_page = page;
    if (missing) {
        char sbuf[16];
        snprintf(sbuf, sizeof(sbuf), "%d", start);
        start_bg_task(st, BG_SCRAPER_THUMBS, "/usr/bin/ultraos-scraper", "fetch-thumbs", sbuf, "8");
    }
}

static void open_context_menu(app_t *st, int is_rom, int plat_idx, int rom_idx) {
    st->ctx_return_view = st->view;
    st->ctx_is_rom = is_rom;
    st->ctx_plat_idx = plat_idx;
    st->ctx_rom_idx = rom_idx;
    st->ctx_sel = 0;
    st->view = VIEW_CONTEXT;
    ultraos_audio_play(SFX_PULSE);
}

static void scraper_prepare_target(app_t *st, int is_rom, int plat_idx, int rom_idx, int ret_view) {
    const platform_t *p = &g_platforms[plat_idx];
    st->sgdb_return_view = ret_view;
    st->sgdb_is_rom = is_rom;
    st->sgdb_plat_idx = plat_idx;
    if (is_rom && rom_idx >= 0 && rom_idx < st->rom_count) {
        const file_item_t *it = &st->rom_files[rom_idx];
        copy_str(st->sgdb_rom_name, sizeof(st->sgdb_rom_name), it->name);
        char stem[192];
        ultraos_art_rom_stem(it->name, stem, sizeof(stem));
        snprintf(st->sgdb_dest_base, sizeof(st->sgdb_dest_base),
                 "/mnt/sd/ultraos/media/roms/%s/%s", p->dir, stem);
        copy_str(st->sgdb_query, sizeof(st->sgdb_query), it->display[0] ? it->display : stem);
    } else {
        st->sgdb_rom_name[0] = '\0';
        snprintf(st->sgdb_dest_base, sizeof(st->sgdb_dest_base),
                 "/mnt/sd/ultraos/media/systems/%s", p->dir);
        copy_str(st->sgdb_query, sizeof(st->sgdb_query), p->name);
    }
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
    } else if (kind == BG_RA_LOGIN || kind == BG_RA_PROFILE || kind == BG_RA_LOGOUT) {
        refresh_ra_status(st);
        if (kind == BG_RA_LOGIN) st->ra_pending_pass[0] = '\0';
        ultraos_audio_play(ok ? SFX_CHIME : SFX_BACK);
        show_toast(st, st->ra_msg[0] ? st->ra_msg : (ok ? "RetroAchievements atualizado" : "Falha no login RA"), 2.8);
    } else if (kind == BG_SCRAPER_SEARCH) {
        refresh_scraper_status(st);
        if (ok) {
            refresh_scraper_results(st);
            ultraos_audio_play(SFX_CHIME);
            char msg[64];
            snprintf(msg, sizeof(msg), "%d resultado(s) encontrado(s)", st->sgdb_res_count);
            show_toast(st, msg, 2.0);
        } else {
            ultraos_audio_play(SFX_BACK);
            show_toast(st, st->scraper_msg[0] ? st->scraper_msg : "Erro na busca SteamGridDB", 2.8);
        }
    } else if (kind == BG_SCRAPER_IMAGES) {
        refresh_scraper_status(st);
        if (ok) {
            refresh_scraper_images(st);
            ultraos_audio_play(SFX_CHIME);
            char msg[64];
            snprintf(msg, sizeof(msg), "%d imagem(ns) disponível(is)", st->sgdb_img_count);
            show_toast(st, msg, 2.0);
        } else {
            ultraos_audio_play(SFX_BACK);
            show_toast(st, st->scraper_msg[0] ? st->scraper_msg : "Erro ao carregar imagens", 2.8);
        }
    } else if (kind == BG_SCRAPER_THUMBS) {
        /* Miniaturas carregam silenciosamente pelo cache LRU ao renderizar */
    } else if (kind == BG_SCRAPER_APPLY) {
        refresh_scraper_status(st);
        if (ok) {
            ultraos_img_cache_clear();
            ultraos_audio_play(SFX_CHIME);
            show_toast(st, "Arte aplicada com sucesso!", 2.2);
            st->view = st->sgdb_return_view;
        } else {
            ultraos_audio_play(SFX_BACK);
            show_toast(st, st->scraper_msg[0] ? st->scraper_msg : "Falha ao baixar imagem", 2.6);
        }
    } else if (kind == BG_SCRAPER_BATCH) {
        refresh_scraper_status(st);
        ultraos_img_cache_clear();
        ultraos_audio_play(ok ? SFX_CHIME : SFX_BACK);
        show_toast(st, st->scraper_msg[0] ? st->scraper_msg : (ok ? "Scraping em lote concluído" : "Lote interrompido"), 3.0);
    }
}

static void refresh_telemetry(app_t *st) {
    ultraos_audio_get_info(st->audio_info, sizeof(st->audio_info));
    if (!st->last_launch[0]) {
        copy_str(st->last_launch, sizeof(st->last_launch), "Nenhum jogo aberto");
    }
    refresh_wifi_status(st);
    refresh_ota_status(st);
    refresh_ra_status(st);
    refresh_scraper_status(st);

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
    float intensity = (wave_mode == 1) ? 0.55f : ((wave_mode == 3) ? 1.38f : 1.0f);
    intensity += boost * 0.25f;

    /* Cristas sedosas luminosas + veu translucido amplo estilo PSP / mockup */
    uint8_t lut1[256], lut2[256];
    uint8_t hot1[256], hot2[256];
    for (int i = 0; i < 256; i++) {
        float u = (float)i * (1.0f / 255.0f);
        float crest1 = (u < 0.018f) ? 168.0f : ((u < 0.048f) ? (98.0f - (u - 0.018f) * 1600.0f) : 0.0f);
        float veil1 = (1.0f - fabsf(u - 0.22f) * 1.15f) * 52.0f;
        if (veil1 < 0.0f) veil1 = 0.0f;
        float crest2 = (u < 0.018f) ? 158.0f : ((u < 0.050f) ? (92.0f - (u - 0.018f) * 1500.0f) : 0.0f);
        float veil2 = (1.0f - fabsf(u - 0.19f) * 1.18f) * 48.0f;
        if (veil2 < 0.0f) veil2 = 0.0f;

        int v1 = (int)((crest1 > veil1 ? crest1 : veil1) * intensity);
        int v2 = (int)((crest2 > veil2 ? crest2 : veil2) * intensity);
        lut1[i] = (uint8_t)(v1 < 0 ? 0 : (v1 > 220 ? 220 : v1));
        lut2[i] = (uint8_t)(v2 < 0 ? 0 : (v2 > 220 ? 220 : v2));
        hot1[i] = (u < 0.016f) ? 92 : ((u < 0.030f) ? 40 : 0);
        hot2[i] = (u < 0.016f) ? 82 : ((u < 0.030f) ? 34 : 0);
    }

    static int y1_top[LW], y1_bot[LW], y2_top[LW], y2_bot[LW];
    static float y1_start[LW], y1_scale[LW], y2_start[LW], y2_scale[LW];
    static uint8_t w2r[LW], w2g[LW], w2b[LW];

    int min_y = LH - 8;
    int max_y = 390;
    const float two_pi = 2.0f * (float)M_PI;
    const float tf = (float)t;

    for (int x = 0; x < LW; x++) {
        float nx = (float)x * (1.0f / (float)LW);

        /* Onda 1 (ciano sedoso cruzando o centro-esquerda para direita) */
        float y1c = (float)LH * 0.65f
            + sinf(nx * two_pi * 0.96f + tf * 0.54f + 0.5f) * 138.0f
            + sinf(nx * two_pi * 1.92f - tf * 0.30f + 1.2f) * 34.0f;
        float th1 = 210.0f + sinf(nx * two_pi * 1.18f + tf * 0.38f) * 62.0f;
        float s1 = y1c - th1 * 0.5f;
        int t1 = (int)s1;
        int b1 = (int)(y1c + th1 * 0.5f);
        if (t1 < 390) t1 = 390;
        if (b1 > LH - 8) b1 = LH - 8;
        y1_top[x] = t1;
        y1_bot[x] = b1;
        y1_start[x] = s1;
        y1_scale[x] = 255.0f / th1;
        if (t1 < min_y) min_y = t1;
        if (b1 > max_y) max_y = b1;

        /* Onda 2 (ambar quente -> violeta suave) */
        float y2c = (float)LH * 0.60f
            + sinf(nx * two_pi * 0.84f - tf * 0.44f + 2.55f) * 126.0f
            + sinf(nx * two_pi * 1.68f + tf * 0.62f + 1.7f) * 36.0f;
        float th2 = 186.0f + sinf(nx * two_pi * 1.08f - tf * 0.28f + 0.8f) * 52.0f;
        float s2 = y2c - th2 * 0.5f;
        int t2 = (int)s2;
        int b2 = (int)(y2c + th2 * 0.5f);
        if (t2 < 390) t2 = 390;
        if (b2 > LH - 8) b2 = LH - 8;
        y2_top[x] = t2;
        y2_bot[x] = b2;
        y2_start[x] = s2;
        y2_scale[x] = 255.0f / th2;
        w2r[x] = (uint8_t)(255.0f * (1.0f - nx) + 155.0f * nx);
        w2g[x] = (uint8_t)(164.0f * (1.0f - nx) + 106.0f * nx);
        w2b[x] = (uint8_t)(72.0f * (1.0f - nx) + 255.0f * nx);
        if (t2 < min_y) min_y = t2;
        if (b2 > max_y) max_y = b2;
    }

    for (int y = min_y; y <= max_y; y++) {
        uint32_t *row = dst + (size_t)y * LW;
        float yf = (float)y;
        for (int x = 0; x < LW; x++) {
            uint32_t px = row[x];
            if (y >= y2_top[x] && y <= y2_bot[x]) {
                int idx = (int)((yf - y2_start[x]) * y2_scale[x]);
                if (idx < 0) idx = 0;
                else if (idx > 255) idx = 255;
                uint8_t a = lut2[idx];
                if (a > 0) {
                    int h = hot2[idx];
                    uint8_t r = (uint8_t)(w2r[x] + (((255 - w2r[x]) * h) >> 8));
                    uint8_t g = (uint8_t)(w2g[x] + (((255 - w2g[x]) * h) >> 8));
                    uint8_t b = (uint8_t)(w2b[x] + (((255 - w2b[x]) * h) >> 8));
                    px = blend_px(px, r, g, b, a);
                }
            }
            if (y >= y1_top[x] && y <= y1_bot[x]) {
                int idx = (int)((yf - y1_start[x]) * y1_scale[x]);
                if (idx < 0) idx = 0;
                else if (idx > 255) idx = 255;
                uint8_t a = lut1[idx];
                if (a > 0) {
                    int h = hot1[idx];
                    uint8_t r = (uint8_t)(82 + (((255 - 82) * h) >> 8));
                    uint8_t g = (uint8_t)(234 + (((255 - 234) * h) >> 8));
                    uint8_t b = (uint8_t)(244 + (((255 - 244) * h) >> 8));
                    px = blend_px(px, r, g, b, a);
                }
            }
            row[x] = px;
        }
    }
}

static void draw_header_dynamic(uint32_t *dst, const app_t *st, double t, float peak) {
    /* Modulo 1: placa metalica ULTRAOS ja pre-renderizada em g_bg */

    /* Modulo 2: Barra espectral LED flat brilhante (reativa ao audio quando tocando musica) */
    const uint32_t spec[8] = {
        RGB(164, 243, 255), RGB(78, 204, 210),  RGB(108, 253, 245), RGB(128, 254, 226),
        RGB(253, 252, 144), RGB(255, 181, 138), RGB(246, 158, 252), RGB(152, 146, 244)
    };
    float bands[8] = {0};
    ultraos_audio_get_bands(bands);
    int music_live = (st->mp_playing && !st->mp_paused);
    for (int i = 0; i < 8; i++) {
        int sx = 423 + i * 31;
        float wave = 0.5f + 0.5f * sinf((float)t * 3.8f + (float)i * 0.72f);
        float energy = music_live ? (0.28f + bands[i] * 0.72f) : (0.85f + wave * 0.15f);
        int bright = (int)(175.0f + energy * 80.0f + peak * 18.0f);
        if (bright > 255) bright = 255;
        int glow_a = 30 + (int)(energy * 26.0f + peak * 8.0f);
        if (glow_a > 58) glow_a = 58;
        int bh = music_live ? (int)(26.0f + bands[i] * 38.0f) : 64;
        if (bh < 20) bh = 20;
        if (bh > 64) bh = 64;
        int by = 48 + (64 - bh);
        /* Bloom luminoso suave externo + segmento flat retroiluminado (sem faixa branca de vidro) */
        fill_round_rect_alpha(dst, sx - 4, by - 4, 37, bh + 8, 6, spec[i], glow_a);
        if (i == 0 || i == 7) {
            fill_round_rect_alpha(dst, sx, by, 29, bh, 3, spec[i], bright);
            if (i == 0 && bh >= 48) fill_rect_alpha(dst, sx + 22, by, 7, bh, spec[i], bright);
            else if (i == 7 && bh >= 48) fill_rect_alpha(dst, sx, by, 7, bh, spec[i], bright);
        } else {
            fill_rect_alpha(dst, sx, by, 29, bh, spec[i], bright);
        }
    }

    /* Modulo 3: OLED termico (ou identificador ES9018K2M limpo na tela do Player Hi-Fi) */
    if (st->view == VIEW_MUSIC_PLAYER) {
        draw_recess_panel(dst, 726, 22, 336, 116);
        draw_utf8_centered_glow(dst, &UF_MD, 733, 30, 322, 100, "ES9018K2M", RGB(186, 238, 222), 95);
    } else {
        char num_buf[24];
        snprintf(num_buf, sizeof(num_buf), "%.1f", (double)st->temp_mc / 1000.0);
        const char *unit_s = "°C";
        int w_num = measure_utf8(&UF_OLED, num_buf);
        int w_unit = measure_utf8(&UF_OLED_SM, unit_s);
        int tx = 733 + (322 - (w_num + w_unit + 2)) / 2;
        int ty_num = 34;
        int ty_unit = ty_num + UF_OLED.ascent - UF_OLED_SM.ascent - 2;
        draw_utf8_glow(dst, &UF_OLED, tx, ty_num, num_buf, RGB(186, 238, 222), 95);
        draw_utf8_glow(dst, &UF_OLED_SM, tx + w_num + 2, ty_unit, unit_s, RGB(168, 228, 212), 85);
    }

    /* Modulo 4: Wi-Fi, Icone dinamico de Bateria (sem %) e Relogio */
    int is_conn = (strcmp(st->wifi_state, "CONNECTED") == 0);
    int is_conn_ing = (strcmp(st->wifi_state, "CONNECTING") == 0);
    int pulse_bar = ((int)(t * 4.0)) % 4;
    for (int i = 0; i < 4; i++) {
        int bh = 16 + i * 10;
        uint32_t wcol = RGB(68, 76, 84);
        if (is_conn && i < st->wifi_bars) {
            wcol = RGB(126, 234, 168);
        } else if (is_conn_ing && i <= pulse_bar) {
            wcol = RGB(255, 159, 67);
        }
        fill_round_rect_alpha(dst, 1152 + i * 16, 104 - bh, 10, bh, 2, wcol, 255);
    }

    /* Icone bateria dinamico maior (muda cor e preenchimento conforme percentual/carga) */
    uint32_t bat_col = (strcmp(st->bat_status, "Charging") == 0) ? RGB(255, 184, 92)
                     : (st->bat_pct <= 15 ? RGB(244, 96, 112)
                     : (st->bat_pct <= 35 ? RGB(250, 188, 86)
                                          : RGB(124, 236, 174)));
    int fill_w = (st->bat_pct * 72 + 50) / 100;
    if (fill_w < 0) fill_w = 0;
    if (fill_w < 4 && st->bat_pct > 0) fill_w = 4;
    if (fill_w > 72) fill_w = 72;
    fill_round_rect_alpha(dst, 1265, 55, 92, 50, 8, bat_col, 34);
    draw_round_border(dst, 1268, 58, 86, 44, 6, 2, bat_col, 245);
    fill_round_rect_alpha(dst, 1354, 70, 8, 20, 2, bat_col, 245);
    if (fill_w > 0) {
        fill_round_rect_alpha(dst, 1275, 65, fill_w, 30, 3, bat_col, 240);
    }

    int cw = measure_utf8(&UF_REG, st->clock_str);
    draw_utf8_shadow(dst, &UF_REG, 1538 - cw, 65, st->clock_str, RGB(232, 238, 246), 140);
}

static void draw_xmb_bar(uint32_t *dst, const app_t *st) {
    /* 5 categorias limpas centradas (sem linha separadora abaixo) */
    const int xs[CAT_COUNT] = { 240, 520, 800, 1080, 1360 };
    const int cy = 274;

    /* Fade out rapido do seletor na categoria anterior */
    if (st->cat_trans < 0.35f && st->prev_cat != st->cat &&
        st->prev_cat >= 0 && st->prev_cat < CAT_COUNT) {
        int out_a = (int)((1.0f - st->cat_trans / 0.35f) * 255.0f);
        if (out_a > 0) {
            if (st->prev_cat == CAT_JOGOS) {
                blit_rgba_alpha(dst, xs[st->prev_cat] - UI_DIAL_SZ / 2, cy - UI_DIAL_SZ / 2,
                                ui_spr_u32(UI_OFF_DIAL_ACTIVE), UI_DIAL_SZ, UI_DIAL_SZ, out_a, 0, 0);
            } else {
                blit_rgba_alpha(dst, xs[st->prev_cat] - UI_DIAL_SZ / 2, cy - UI_DIAL_SZ / 2,
                                ui_spr_u32(UI_OFF_DIAL_RING), UI_DIAL_SZ, UI_DIAL_SZ, out_a, 185, CAT_ACCENTS[st->prev_cat]);
            }
        }
    }

    /* Aparecimento rapido com piscada e brilho na cor da nova categoria */
    float u = (st->cat_trans <= 0.18f) ? 0.0f : ((st->cat_trans - 0.18f) / 0.82f);
    if (u > 1.0f) u = 1.0f;
    float in_mul = u * 2.2f;
    if (in_mul > 1.0f) in_mul = 1.0f;
    int in_a = (int)(in_mul * 255.0f);
    float flash = (u > 0.0f && u < 1.0f) ? powf(sinf(u * (float)M_PI), 1.25f) : 0.0f;
    uint32_t active_col = CAT_ACCENTS[st->cat];

    if (flash > 0.02f) {
        draw_circle_aa(dst, xs[st->cat], cy, 98.0f, active_col, (int)(flash * 90.0f));
    }

    if (in_a > 0) {
        if (st->cat == CAT_JOGOS) {
            blit_rgba_alpha(dst, xs[st->cat] - UI_DIAL_SZ / 2, cy - UI_DIAL_SZ / 2,
                            ui_spr_u32(UI_OFF_DIAL_ACTIVE), UI_DIAL_SZ, UI_DIAL_SZ,
                            in_a, (int)(flash * 85.0f), active_col);
        } else {
            blit_rgba_alpha(dst, xs[st->cat] - UI_DIAL_SZ / 2, cy - UI_DIAL_SZ / 2,
                            ui_spr_u32(UI_OFF_DIAL_RING), UI_DIAL_SZ, UI_DIAL_SZ,
                            in_a, 180 + (int)(flash * 55.0f), active_col);
        }
    }

    for (int i = 0; i < CAT_COUNT; i++) {
        int active = (i == st->cat);
        if (!(active && i == CAT_JOGOS)) {
            int icon_tint = active ? (int)(32.0f + flash * 90.0f) : 0;
            blit_rgba_alpha(dst, xs[i] - UI_CAT_ICON_SZ / 2, cy - UI_CAT_ICON_SZ / 2,
                            ui_spr_u32(UI_OFF_CAT_ICON[i]), UI_CAT_ICON_SZ, UI_CAT_ICON_SZ,
                            active ? 255 : 225, icon_tint, active_col);
        }
        uint32_t lcol = active ? RGB(244, 248, 252) : RGB(178, 186, 198);
        draw_utf8_centered_shadow(dst, &UF_REG, xs[i] - 130, 366, 260, 34, CAT_LABELS[i], lcol);
    }
}

static void draw_led_meter(uint32_t *dst, int x, int y, int w, int segs, int filled) {
    /* Canaleta metalica rebaixada 9-slice contendo segmentos LED gloss */
    draw_recess_panel(dst, x, y, w, 46);
    int ix = x + 10;
    int iy = y + 10;
    int iw = w - 20;
    int gap = 4;
    int sw = (iw - gap * (segs - 1)) / segs;
    int total_w = sw * segs + gap * (segs - 1);
    ix = x + (w - total_w) / 2;

    for (int i = 0; i < segs; i++) {
        float t = (segs > 1) ? (float)i / (float)(segs - 1) : 0.0f;
        uint8_t r, g, b;
        if (t < 0.45f) {
            float k = t / 0.45f;
            r = (uint8_t)(82 * (1 - k) + 128 * k);
            g = (uint8_t)(214 * (1 - k) + 228 * k);
            b = (uint8_t)(234 * (1 - k) + 178 * k);
        } else {
            float k = (t - 0.45f) / 0.55f;
            r = (uint8_t)(128 * (1 - k) + 242 * k);
            g = (uint8_t)(228 * (1 - k) + 158 * k);
            b = (uint8_t)(178 * (1 - k) + 92 * k);
        }
        int sx = ix + i * (sw + gap);
        if (i < filled) {
            fill_round_rect_alpha(dst, sx, iy, sw, 26, 2, RGB(r, g, b), 255);
            fill_rect_alpha(dst, sx + 1, iy + 1, sw - 2, 7, RGB(255, 255, 255), 68);
        } else {
            fill_round_rect_alpha(dst, sx, iy, sw, 26, 2, RGB(34, 38, 44), 255);
            fill_rect_alpha(dst, sx + 1, iy + 1, sw - 2, 2, RGB(52, 58, 66), 160);
        }
    }
}

static void draw_oled_spec_pill(uint32_t *dst, int x, int y, int w, int h,
                                const char *left_part, const char *right_part) {
    draw_recess_panel(dst, x, y, w, h);
    char sep[] = " · ";
    if (!right_part || !*right_part) {
        draw_utf8_centered_glow(dst, &UF_MONO, x + 16, y, w - 32, h, left_part, RGB(140, 232, 203), 55);
        return;
    }
    int wl = measure_utf8(&UF_MONO, left_part);
    int ws = measure_utf8(&UF_MONO, sep);
    int wr = measure_utf8(&UF_MONO, right_part);
    int total = wl + ws + wr;
    int tx = x + (w - total) / 2;
    int ty = y + (h - UF_MONO.line_height) / 2;
    if (total > w - 28) {
        char combined[160];
        snprintf(combined, sizeof(combined), "%s%s%s", left_part, sep, right_part);
        draw_utf8_ellipsis_glow(dst, &UF_MONO, x + 18, ty, w - 36, combined, RGB(140, 232, 203), 45);
        return;
    }
    draw_utf8_glow(dst, &UF_MONO, tx, ty, left_part, RGB(140, 232, 203), 55);
    draw_utf8(dst, &UF_MONO, tx + wl, ty, sep, RGB(126, 136, 148));
    draw_utf8_glow(dst, &UF_MONO, tx + wl + ws, ty, right_part, RGB(238, 178, 108), 55);
}

static void draw_list_row(uint32_t *dst, int x, int y, int w, int h,
                          const char *label, const char *badge,
                          int focused, uint32_t accent) {
    if (focused) {
        if (w == 804 && h == 98) {
            blit_rgba_alpha(dst, x - 20, y - 14,
                            ui_spr_u32(UI_OFF_ROW_FOCUS), UI_ROW_FOC_W, UI_ROW_FOC_H,
                            255, 0, 0);
        } else {
            draw_plate_panel(dst, x, y, w, h);
            /* Tampa esquerda mais escura + filete LED ciano->ambar + junta vertical usinada */
            fill_round_rect_alpha(dst, x + 2, y + 2, 22, h - 4, 10, RGB(18, 20, 24), 100);
            for (int j = 0; j < h - 22; j++) {
                float t = (float)j / (float)(h - 23 > 0 ? h - 23 : 1);
                uint8_t r = (uint8_t)(82 * (1 - t) + 255 * t);
                uint8_t g = (uint8_t)(234 * (1 - t) + 162 * t);
                uint8_t b = (uint8_t)(245 * (1 - t) + 68 * t);
                fill_rect(dst, x + 16, y + 11 + j, 5, 1, RGB(r, g, b));
            }
            fill_rect(dst, x + 22, y + 1, 2, h - 2, RGB(10, 12, 16));
            fill_rect_alpha(dst, x + 24, y + 2, 1, h - 4, RGB(134, 142, 154), 170);
        }
        int right_reserve = (badge && *badge) ? 168 : 44;
        draw_utf8_ellipsis_glow(dst, &UF_LG, x + 48, y + (h - UF_LG.line_height) / 2,
                                w - 48 - right_reserve, label, RGB(142, 240, 244), 90);
        if (badge && *badge) {
            draw_recess_panel(dst, x + w - 150, y + (h - 54) / 2, 128, 54);
            draw_utf8_centered_shadow(dst, &UF_SM, x + w - 150, y + (h - 54) / 2, 128, 54, badge, accent);
        }
    } else {
        int max_lw = (badge && *badge) ? (w - 170) : (w - 56);
        draw_utf8_ellipsis_shadow(dst, &UF_LG, x + 46, y + (h - UF_LG.line_height) / 2,
                                  max_lw, label, RGB(228, 233, 239));
        if (badge && *badge) {
            int bw = measure_utf8(&UF_SM, badge);
            int bx = (x + w - 134) + (114 - bw) / 2;
            int by = y + (h - UF_SM.line_height) / 2;
            draw_utf8_alpha(dst, &UF_SM, bx + 1, by + 2, badge, RGB(4, 6, 10), 215);
            draw_utf8_alpha(dst, &UF_SM, bx - 1, by + 1, badge, RGB(4, 6, 10), 140);
            draw_utf8(dst, &UF_SM, bx, by, badge, RGB(190, 198, 210));
        }
    }
}

static void draw_showcase_art(uint32_t *dst, int x, int y, int w, int h,
                              int plat_idx, const char *big_badge, const char *sub_line,
                              uint32_t accent, const ultraos_img_t *art) {
    /* Abertura interna (18px de moldura chanfrada grossa ao redor) */
    int ix = x + 18, iy = y + 18, iw = w - 36, ih = h - 36;
    /* Fundo estudio escuro com holofote radial suave na cor de destaque */
    int scx = ix + iw / 2;
    int scy = iy + ih / 2 - 14;
    uint8_t ar = (uint8_t)((accent >> 16) & 0xFFu);
    uint8_t ag = (uint8_t)((accent >> 8) & 0xFFu);
    uint8_t ab = (uint8_t)(accent & 0xFFu);
    for (int py = iy; py < iy + ih; py++) {
        int dy = py - scy;
        float ty = (float)(py - iy) / (float)(ih > 1 ? ih - 1 : 1);
        int br = 24 - (int)(ty * 10.0f);
        int bg = 28 - (int)(ty * 12.0f);
        int bb = 34 - (int)(ty * 14.0f);
        uint32_t *row = dst + (size_t)py * LW;
        for (int px = ix; px < ix + iw; px++) {
            int dx = px - scx;
            float dist2 = (float)(dx * dx + dy * dy);
            float spot = expf(-dist2 / 46000.0f);
            int r = br + (int)(spot * (float)ar * 0.16f + spot * 14.0f);
            int g = bg + (int)(spot * (float)ag * 0.16f + spot * 15.0f);
            int b = bb + (int)(spot * (float)ab * 0.16f + spot * 18.0f);
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
            row[px] = RGB(r, g, b);
        }
    }

    if (art && art->argb && art->w > 0 && art->h > 0) {
        int ax = ix + (iw - art->w) / 2;
        int ay = iy + (ih - art->h) / 2;
        fill_rect_alpha(dst, ax + 6, ay + 8, art->w, art->h, RGB(0, 0, 0), 145);
        blit_rgba_alpha(dst, ax, ay, art->argb, art->w, art->h, 255, 0, 0);
    } else if (plat_idx >= 0 && plat_idx < 20) {
        int hw = 434;
        int hh = 294;
        if (hw > iw - 40) { hw = iw - 40; hh = (hw * UI_PLAT_HERO_H) / UI_PLAT_HERO_W; }
        if (hh > ih - 92) { hh = ih - 92; hw = (hh * UI_PLAT_HERO_W) / UI_PLAT_HERO_H; }
        blit_indexed_rgba_scaled(dst, ix + (iw - hw) / 2, iy + (ih - hh) / 2 - 22,
                                 hw, hh,
                                 ui_spr_u32(UI_OFF_PLAT_HERO_PAL[plat_idx]),
                                 ui_spr_u8(UI_OFF_PLAT_HERO_IDX[plat_idx]),
                                 UI_PLAT_HERO_W, UI_PLAT_HERO_H);
    } else {
        draw_circle_aa(dst, scx, scy - 8, 92.0f, accent, 38);
        draw_circle_aa(dst, scx, scy - 8, 72.0f, RGB(14, 17, 22), 232);
        draw_round_border(dst, scx - 74, scy - 82, 148, 148, 74, 2, accent, 140);
        draw_utf8_centered_glow(dst, &UF_XL, ix + 36, scy - 44, iw - 72, 72, big_badge, accent, 80);
    }

    if (!(art && art->argb && art->w > 0 && art->h > 0)) {
        /* Legenda limpa na base do estudio */
        fill_rect_alpha(dst, ix + 96, iy + ih - 70, iw - 192, 1, accent, 105);
        draw_utf8_centered_shadow(dst, &UF_SM, ix + 36, iy + ih - 56, iw - 72, 34, sub_line, RGB(196, 206, 218));
    }

    /* Sombra interna profunda projetada pela moldura grossa sobre as 4 bordas da arte */
    for (int k = 0; k < 10; k++) {
        int a = ((10 - k) * (10 - k) * 140) / 100;
        fill_rect_alpha(dst, ix, iy + k, iw, 1, RGB(2, 3, 5), a);
        fill_rect_alpha(dst, ix + k, iy, 1, ih, RGB(2, 3, 5), (a * 3) / 4);
        fill_rect_alpha(dst, ix + iw - 1 - k, iy, 1, ih, RGB(2, 3, 5), a / 2);
        fill_rect_alpha(dst, ix, iy + ih - 1 - k, iw, 1, RGB(2, 3, 5), a / 3);
    }

    /* Moldura anodizada grossa (18px) 9-slice sobrepondo a janela */
    draw_showcase_frame(dst, x, y, w, h);

    /* 4 placas de canto grossas arredondadas e aparafusadas projetando 6px para fora do frame */
    blit_rgba_alpha(dst, x - 6, y - 6, ui_spr_u32(UI_OFF_BOLT[0]), UI_BOLT_SZ, UI_BOLT_SZ, 255, 0, 0);
    blit_rgba_alpha(dst, x + w - UI_BOLT_SZ + 6, y - 6, ui_spr_u32(UI_OFF_BOLT[1]), UI_BOLT_SZ, UI_BOLT_SZ, 255, 0, 0);
    blit_rgba_alpha(dst, x - 6, y + h - UI_BOLT_SZ + 6, ui_spr_u32(UI_OFF_BOLT[2]), UI_BOLT_SZ, UI_BOLT_SZ, 255, 0, 0);
    blit_rgba_alpha(dst, x + w - UI_BOLT_SZ + 6, y + h - UI_BOLT_SZ + 6, ui_spr_u32(UI_OFF_BOLT[3]), UI_BOLT_SZ, UI_BOLT_SZ, 255, 0, 0);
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

#define SYS_COUNT 14
static const char *SYS_LABELS[SYS_COUNT] = {
    "Wi-Fi",
    "Atualização OTA",
    "Scraper (SteamGridDB)",
    "Brilho da Tela",
    "Volume DAC (ES9018K2M)",
    "SFX da Interface (PS5)",
    "Ondas PSP no Fundo",
    "Perfil de Desempenho",
    "Testar Áudio DAC (PS5 SFX)",
    "Abrir RetroArch",
    "Diagnóstico & Controles",
    "Suspender (Deep Sleep)",
    "Reiniciar Sistema",
    "Desligar Aparelho"
};

static void draw_xmb_content(uint32_t *dst, const app_t *st) {
    const int lx = 46, ly = 464, lw = 804, rh = 98, gap = 24;
    const int visible = 7;

    const int rx = 916, ry = 438, rw = 638, rh_panel = 928;
    draw_plate_panel(dst, rx, ry, rw, rh_panel);

    /* Sulco horizontal usinado separando o titulo do card do frame de arte */
    fill_rect(dst, rx + 18, ry + 84, rw - 36, 2, RGB(16, 18, 22));
    fill_rect(dst, rx + 18, ry + 86, rw - 36, 1, RGB(78, 84, 94));

    const int fx = rx + 38, fy = ry + 104, fw = rw - 76, fh = 474;
    const int py_pill = ry + 610;
    const int gy_rule = ry + 716;
    const int ly_cap = ry + 746;
    const int ly_bar = ry + 792;

    if (st->view == VIEW_ROMS) {
        int plat_idx = (st->cat == CAT_JOGOS) ? st->sel[CAT_JOGOS] : 0;
        const platform_t *p = &g_platforms[plat_idx];
        const char *pdir = platform_dir_name(p);
        if (st->rom_count == 0) {
            draw_list_row(dst, lx, ly, lw, rh, "Pasta vazia no microSD", "0", 1, p->accent);
            char hint[384];
            if (st->rom_subpath[0]) snprintf(hint, sizeof(hint), "Pasta: /roms/%s/%s/", pdir, st->rom_subpath);
            else snprintf(hint, sizeof(hint), "Copie arquivos em /roms/%s/", pdir);
            draw_utf8_ellipsis_shadow(dst, &UF_MD, lx + 46, ly + 140, lw - 80, hint, RGB(164, 178, 194));
        } else {
            for (int vi = 0; vi < visible; vi++) {
                int idx = st->rom_scroll + vi;
                if (idx >= st->rom_count) break;
                const file_item_t *it = &st->rom_files[idx];
                int fav = (!it->is_dir) && is_favorite(st, p->dir, it->name);
                const char *badge = it->is_dir ? "DIR" : (fav ? "★ FAV" : "");
                uint32_t bcol = (it->is_dir || fav) ? RGB(250, 204, 21) : p->accent;
                const char *disp = it->display[0] ? it->display : it->name;
                draw_list_row(dst, lx, ly + vi * (rh + gap), lw, rh,
                              disp, badge, (idx == st->rom_sel), bcol);
            }
        }
        const char *card_title = p->name;
        if (st->rom_count > 0 && st->rom_sel < st->rom_count) {
            const file_item_t *sel_it = &st->rom_files[st->rom_sel];
            card_title = sel_it->display[0] ? sel_it->display : sel_it->name;
        }
        draw_utf8_ellipsis_shadow(dst, &UF_LG, rx + 40, ry + 32, rw - 80, card_title, RGB(242, 246, 250));
        char sub[384];
        if (st->rom_subpath[0]) {
            snprintf(sub, sizeof(sub), "%d item(ns) · /roms/%s/%s/", st->rom_count, pdir, st->rom_subpath);
        } else {
            snprintf(sub, sizeof(sub), "%d item(ns) · /roms/%s/", st->rom_count, pdir);
        }
        const ultraos_img_t *rom_art = NULL;
        if (st->rom_count > 0 && st->rom_sel < st->rom_count && !st->rom_files[st->rom_sel].is_dir) {
            char art_path[384];
            if (ultraos_art_find_rom(p->dir, st->rom_files[st->rom_sel].name, art_path, sizeof(art_path)) == 0) {
                rom_art = ultraos_img_cache_get(art_path, fw - 64, fh - 60);
            }
        }
        draw_showcase_art(dst, fx, fy, fw, fh, -1, p->badge, sub, p->accent, rom_art);
        draw_oled_spec_pill(dst, fx, py_pill, fw, 74, active_core_label(p), active_core_runtime(p));
        fill_rect(dst, fx, gy_rule, fw, 2, RGB(16, 18, 22));
        fill_rect(dst, fx, gy_rule + 2, fw, 1, RGB(78, 84, 94));
        draw_utf8_ellipsis_shadow(dst, &UF_REG, fx, ly_cap, fw,
                                  p->core_alt ? "[X] Menu/Scrape · [Y] Core · L3+Start Sair"
                                              : "[X] Menu/Scrape · MENU: Menu · L3+Start Sair",
                                  RGB(190, 198, 208));
        draw_led_meter(dst, fx, ly_bar, fw, 24, st->rom_count > 0 ? 14 : 0);
        return;
    }

    if (st->cat == CAT_JOGOS) {
        int cur_sel = st->sel[CAT_JOGOS];
        int scr = st->scroll[CAT_JOGOS];
        for (int vi = 0; vi < visible; vi++) {
            int idx = scr + vi;
            if (idx >= PLATFORM_COUNT) break;
            draw_list_row(dst, lx, ly + vi * (rh + gap), lw, rh,
                          g_platforms[idx].name, "",
                          (idx == cur_sel), g_platforms[idx].accent);
        }
        const platform_t *p = &g_platforms[cur_sel];
        draw_utf8_ellipsis_shadow(dst, &UF_LG, rx + 40, ry + 32, rw - 80, p->name, RGB(242, 246, 250));
        char sub[128];
        snprintf(sub, sizeof(sub), "%d item(ns) · /roms/%s/", p->count, platform_dir_name(p));
        const ultraos_img_t *sys_art = NULL;
        char sys_art_path[384];
        if (ultraos_art_find_system(p->dir, sys_art_path, sizeof(sys_art_path)) == 0) {
            sys_art = ultraos_img_cache_get(sys_art_path, fw - 64, fh - 60);
        }
        draw_showcase_art(dst, fx, fy, fw, fh, -1, p->badge, sub, p->accent, sys_art);
        draw_oled_spec_pill(dst, fx, py_pill, fw, 74, active_core_label(p), active_core_runtime(p));
        fill_rect(dst, fx, gy_rule, fw, 2, RGB(16, 18, 22));
        fill_rect(dst, fx, gy_rule + 2, fw, 1, RGB(78, 84, 94));
        draw_utf8_ellipsis_shadow(dst, &UF_REG, fx, ly_cap, fw,
                                  p->is_pico8 ? "PICO-8 integrado · [X] Scrape"
                                              : "[A] Abrir · [X] Scrape / Opções",
                                  RGB(190, 198, 208));
        draw_led_meter(dst, fx, ly_bar, fw, 24, p->count > 0 ? 12 : 4);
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
        draw_utf8_shadow(dst, &UF_LG, rx + 40, ry + 32, "Ports & PortMaster", RGB(242, 246, 250), 165);
        draw_showcase_art(dst, fx, fy, fw, fh, -1, "PORTS", "Pasta /ports/ no microSD FAT32", RGB(74, 222, 222), NULL);
        draw_oled_spec_pill(dst, fx, py_pill, fw, 74, "AARCH64 · ARMHF", "EM BREVE");
        fill_rect(dst, fx, gy_rule, fw, 2, RGB(16, 18, 22));
        fill_rect(dst, fx, gy_rule + 2, fw, 1, RGB(78, 84, 94));
        draw_utf8_shadow(dst, &UF_REG, fx, ly_cap, "Itens detectados no cartão:", RGB(190, 198, 208), 150);
        draw_led_meter(dst, fx, ly_bar, fw, 24, (st->port_count > 1) ? 14 : 6);
    } else if (st->cat == CAT_MUSICA) {
        int cur_sel = st->sel[CAT_MUSICA];
        int scr = st->scroll[CAT_MUSICA];
        if (st->music_count == 0) {
            draw_list_row(dst, lx, ly, lw, rh, "Pasta vazia no microSD", "0", 1, RGB(255, 159, 67));
            char hint[320];
            if (st->music_subpath[0]) snprintf(hint, sizeof(hint), "Pasta: /music/%s/", st->music_subpath);
            else copy_str(hint, sizeof(hint), "Copie pastas e álbuns em /music/");
            draw_utf8_ellipsis_shadow(dst, &UF_MD, lx + 46, ly + 140, lw - 80, hint, RGB(164, 178, 194));
        } else {
            for (int vi = 0; vi < visible; vi++) {
                int idx = scr + vi;
                if (idx >= st->music_count) break;
                const file_item_t *it = &st->music_files[idx];
                char badge[16];
                char disp[MAX_NAME];
                if (it->is_dir) {
                    copy_str(badge, sizeof(badge), "DIR");
                    copy_str(disp, sizeof(disp), it->name);
                } else {
                    music_ext_upper(it->name, badge, sizeof(badge));
                    music_clean_title(it->name, disp, sizeof(disp));
                }
                draw_list_row(dst, lx, ly + vi * (rh + gap), lw, rh,
                              disp, badge, (idx == cur_sel),
                              it->is_dir ? RGB(250, 204, 21) : RGB(255, 159, 67));
            }
        }
        const char *hdr = st->music_subpath[0] ? st->music_subpath : "Música — /music/";
        draw_utf8_ellipsis_shadow(dst, &UF_LG, rx + 40, ry + 32, rw - 80, hdr, RGB(242, 246, 250));
        char sub[320];
        if (st->mp_playing && st->mp_title[0]) {
            snprintf(sub, sizeof(sub), "%s · %.40s", st->mp_paused ? "Pausado" : "Tocando", st->mp_title);
        } else if (st->music_subpath[0]) {
            snprintf(sub, sizeof(sub), "%d item(ns) · /music/%s/", st->music_count, st->music_subpath);
        } else {
            snprintf(sub, sizeof(sub), "%d pasta(s)/faixa(s) na raiz", st->music_count);
        }
        draw_showcase_art(dst, fx, fy, fw, fh, -1, "HI-FI", sub, RGB(255, 159, 67), NULL);
        draw_oled_spec_pill(dst, fx, py_pill, fw, 74, "ES9018K2M · ALSA", "48 KHZ");
        fill_rect(dst, fx, gy_rule, fw, 2, RGB(16, 18, 22));
        fill_rect(dst, fx, gy_rule + 2, fw, 1, RGB(78, 84, 94));
        char vline[96];
        if (st->mp_playing) {
            snprintf(vline, sizeof(vline), "[A] Abrir · [X] Player · Vol %d%%", st->cfg.volume_pct);
        } else {
            snprintf(vline, sizeof(vline), "FLAC · WAV · MP3 · OGG · Vol %d%%", st->cfg.volume_pct);
        }
        draw_utf8_ellipsis_shadow(dst, &UF_REG, fx, ly_cap, fw, vline, RGB(190, 198, 208));
        draw_led_meter(dst, fx, ly_bar, fw, 24, (st->cfg.volume_pct * 24 + 50) / 100);
    } else if (st->cat == CAT_CONQUISTAS) {
        int cur_sel = st->sel[CAT_CONQUISTAS];
        if (st->ra_logged) {
            draw_list_row(dst, lx, ly + 0 * (rh + gap), lw, rh,
                          "Modo RetroAchievements",
                          st->cfg.ra_mode ? "HARDCORE" : "SOFTCORE",
                          cur_sel == 0, RGB(250, 204, 21));
            draw_list_row(dst, lx, ly + 1 * (rh + gap), lw, rh,
                          "Atualizar Perfil",
                          (st->bg_kind == BG_RA_PROFILE) ? "..." : "SYNC",
                          cur_sel == 1, RGB(74, 222, 222));
            draw_list_row(dst, lx, ly + 2 * (rh + gap), lw, rh,
                          "Desconectar Conta",
                          "SAIR",
                          cur_sel == 2, RGB(244, 114, 182));

            draw_utf8_ellipsis_shadow(dst, &UF_LG, rx + 40, ry + 32, rw - 80,
                                      st->ra_user[0] ? st->ra_user : "RetroAchievements",
                                      RGB(242, 246, 250));
            char sub[128];
            snprintf(sub, sizeof(sub), "Hardcore: %s pts · Softcore: %s pts",
                     st->ra_score[0] ? st->ra_score : "0",
                     st->ra_soft_score[0] ? st->ra_soft_score : "0");
            draw_showcase_art(dst, fx, fy, fw, fh, -1, "RA", sub, RGB(250, 204, 21), NULL);
            draw_oled_spec_pill(dst, fx, py_pill, fw, 74, "CONECTADO",
                                st->cfg.ra_mode ? "HARDCORE" : "SOFTCORE");
            fill_rect(dst, fx, gy_rule, fw, 2, RGB(16, 18, 22));
            fill_rect(dst, fx, gy_rule + 2, fw, 1, RGB(78, 84, 94));
            draw_utf8_ellipsis_shadow(dst, &UF_REG, fx, ly_cap, fw,
                                      st->ra_msg[0] ? st->ra_msg : "Credenciais ativas no RetroArch",
                                      RGB(190, 198, 208));
            draw_led_meter(dst, fx, ly_bar, fw, 24, st->cfg.ra_mode ? 22 : 14);
        } else {
            char user_val[32];
            char pass_val[24];
            if (st->ra_pending_user[0]) {
                copy_str(user_val, sizeof(user_val), st->ra_pending_user);
            } else {
                copy_str(user_val, sizeof(user_val), "DIGITAR");
            }
            if (st->ra_pending_pass[0]) {
                size_t pl = strlen(st->ra_pending_pass);
                if (pl > 10) pl = 10;
                memset(pass_val, '*', pl);
                pass_val[pl] = '\0';
            } else {
                copy_str(pass_val, sizeof(pass_val), "DIGITAR");
            }
            draw_list_row(dst, lx, ly + 0 * (rh + gap), lw, rh,
                          "Usuário", user_val, cur_sel == 0, RGB(74, 222, 222));
            draw_list_row(dst, lx, ly + 1 * (rh + gap), lw, rh,
                          "Senha", pass_val, cur_sel == 1, RGB(74, 222, 222));
            draw_list_row(dst, lx, ly + 2 * (rh + gap), lw, rh,
                          (st->bg_kind == BG_RA_LOGIN) ? "Conectando..." : "Conectar Conta",
                          (st->bg_kind == BG_RA_LOGIN) ? "..." : "LOGIN",
                          cur_sel == 2, RGB(110, 247, 178));
            draw_list_row(dst, lx, ly + 3 * (rh + gap), lw, rh,
                          "Modo RetroAchievements",
                          st->cfg.ra_mode ? "HARDCORE" : "SOFTCORE",
                          cur_sel == 3, RGB(250, 204, 21));

            draw_utf8_shadow(dst, &UF_LG, rx + 40, ry + 32, "RetroAchievements", RGB(242, 246, 250), 165);
            draw_showcase_art(dst, fx, fy, fw, fh, -1, "RA",
                              st->ra_msg[0] ? st->ra_msg : "Insira usuário e senha para conectar",
                              RGB(250, 204, 21), NULL);
            draw_oled_spec_pill(dst, fx, py_pill, fw, 74,
                                (strcmp(st->wifi_state, "CONNECTED") == 0) ? "WI-FI PRONTO" : "SEM WI-FI",
                                "DESCONECTADO");
            fill_rect(dst, fx, gy_rule, fw, 2, RGB(16, 18, 22));
            fill_rect(dst, fx, gy_rule + 2, fw, 1, RGB(78, 84, 94));
            draw_utf8_ellipsis_shadow(dst, &UF_REG, fx, ly_cap, fw,
                                      "Apenas o token oficial é salvo no SD",
                                      RGB(190, 198, 208));
            draw_led_meter(dst, fx, ly_bar, fw, 24,
                           (st->ra_pending_user[0] ? 8 : 0) + (st->ra_pending_pass[0] ? 8 : 0));
        }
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
            case 2:
                if (st->bg_kind == BG_SCRAPER_BATCH) snprintf(val, sizeof(val), "%d%%", st->scraper_progress);
                else copy_str(val, sizeof(val), st->scraper_has_key ? "SGDB" : "KEY");
                break;
            case 3: snprintf(val, sizeof(val), "%d%%", st->cfg.brightness_pct); break;
            case 4: snprintf(val, sizeof(val), "%d%%", st->cfg.volume_pct); break;
            case 5: copy_str(val, sizeof(val), sfx_mode_label(st->cfg.sfx_mode)); break;
            case 6: copy_str(val, sizeof(val), wave_mode_label(st->cfg.wave_mode)); break;
            case 7: copy_str(val, sizeof(val), perf_mode_label(st->cfg.perf_mode)); break;
            case 8: copy_str(val, sizeof(val), "TOCAR"); break;
            case 9: copy_str(val, sizeof(val), "ABRIR"); break;
            case 10: copy_str(val, sizeof(val), "ABRIR"); break;
            case 11: copy_str(val, sizeof(val), "MEM"); break;
            case 12: copy_str(val, sizeof(val), "REBOOT"); break;
            case 13: copy_str(val, sizeof(val), "OFF"); break;
            default: break;
            }
            uint32_t acc = (idx == 13) ? RGB(244, 114, 182)
                         : ((idx == 12 || idx == 11) ? RGB(255, 159, 67)
                         : ((idx == 1 && strcmp(st->ota_state, "AVAILABLE") == 0) ? RGB(110, 247, 178)
                         : ((idx == 2 && st->scraper_has_key) ? RGB(110, 247, 178)
                         : RGB(74, 222, 222))));
            draw_list_row(dst, lx, ly + vi * (rh + gap), lw, rh,
                          SYS_LABELS[idx], val, (idx == cur_sel), acc);
        }

        const char *big = "SYS";
        char sub[128];
        char oled_l[96];
        char oled_r[48] = "";
        int meter = 12;
        uint32_t acc = RGB(74, 222, 222);

        switch (cur_sel) {
        case 0:
            big = "WIFI";
            if (strcmp(st->wifi_state, "CONNECTED") == 0) {
                snprintf(sub, sizeof(sub), "%.36s · %s", st->wifi_ssid, st->wifi_ip);
                snprintf(oled_l, sizeof(oled_l), "CONECTADO · %d dBm", st->wifi_signal);
                copy_str(oled_r, sizeof(oled_r), "[A] GERENCIAR");
                meter = st->wifi_bars * 6;
            } else {
                copy_str(sub, sizeof(sub), st->wifi_msg[0] ? st->wifi_msg : "bcmdhd RO + wpa_supplicant");
                copy_str(oled_l, sizeof(oled_l), "PRESSIONE [A] P/ CONFIGURAR");
                meter = (strcmp(st->wifi_state, "CONNECTING") == 0) ? 10 : 0;
                acc = RGB(255, 159, 67);
            }
            break;
        case 1:
            big = "OTA";
            copy_str(sub, sizeof(sub), st->ota_msg[0] ? st->ota_msg : "Atualização atômica 100% microSD");
            copy_str(oled_l, sizeof(oled_l), "ATUAL: " ULTRAOS_VER);
            copy_str(oled_r, sizeof(oled_r), st->ota_latest[0] ? st->ota_latest : "VERIFICAR");
            meter = (st->ota_progress * 24 + 50) / 100;
            if (strcmp(st->ota_state, "AVAILABLE") == 0 || strcmp(st->ota_state, "READY_REBOOT") == 0) {
                acc = RGB(110, 247, 178);
            } else {
                acc = RGB(155, 107, 255);
            }
            break;
        case 2:
            big = "SGDB";
            copy_str(sub, sizeof(sub), st->scraper_has_key ? "SteamGridDB API v2 pronto" : "Configure sua API Key");
            snprintf(oled_l, sizeof(oled_l), "PLATAFORMAS: %d / %d", scraper_selected_plat_count(st), PLATFORM_COUNT);
            copy_str(oled_r, sizeof(oled_r), st->scraper_has_key ? "ATIVO" : "SEM KEY");
            meter = (scraper_selected_plat_count(st) * 24) / PLATFORM_COUNT;
            acc = st->scraper_has_key ? RGB(110, 247, 178) : RGB(255, 159, 67);
            break;
        case 3:
            big = "LUZ";
            snprintf(sub, sizeof(sub), "Brilho PWM: %d / %d", st->cur_backlight, st->max_backlight);
            snprintf(oled_l, sizeof(oled_l), "BACKLIGHT · %d%%", st->cfg.brightness_pct);
            copy_str(oled_r, sizeof(oled_r), "←/→ AJUSTA");
            meter = (st->cfg.brightness_pct * 24 + 50) / 100;
            break;
        case 4:
            big = "DAC";
            copy_str(sub, sizeof(sub), st->audio_info);
            copy_str(oled_l, sizeof(oled_l), "ES9018K2M");
            snprintf(oled_r, sizeof(oled_r), "VOL %d%%", st->cfg.volume_pct);
            meter = (st->cfg.volume_pct * 24 + 50) / 100;
            acc = RGB(255, 159, 67);
            break;
        case 5:
            big = "SFX";
            copy_str(sub, sizeof(sub), "Assinatura espacial estilo PS5");
            snprintf(oled_l, sizeof(oled_l), "SFX: %s", sfx_mode_label(st->cfg.sfx_mode));
            copy_str(oled_r, sizeof(oled_r), "←/→ OU [A]");
            meter = st->cfg.sfx_mode * 12;
            acc = RGB(155, 107, 255);
            break;
        case 6:
            big = "PSP";
            copy_str(sub, sizeof(sub), "2 ondas assíncronas em cores");
            snprintf(oled_l, sizeof(oled_l), "ONDAS: %s", wave_mode_label(st->cfg.wave_mode));
            copy_str(oled_r, sizeof(oled_r), "←/→ OU [A]");
            meter = st->cfg.wave_mode * 8;
            break;
        case 7:
            big = "CPU";
            copy_str(sub, sizeof(sub), "policy0 (A53) + policy4 (A72)");
            snprintf(oled_l, sizeof(oled_l), "PERFIL: %s", perf_mode_label(st->cfg.perf_mode));
            meter = (st->cfg.perf_mode == 1) ? 8 : ((st->cfg.perf_mode == 2) ? 24 : 16);
            acc = RGB(255, 159, 67);
            break;
        case 8:
            big = "PS5";
            copy_str(sub, sizeof(sub), "Sequência de 4 SFX no DAC");
            copy_str(oled_l, sizeof(oled_l), "PRESSIONE [A] PARA TESTAR");
            meter = 20;
            acc = RGB(155, 107, 255);
            break;
        case 9:
            big = "RA";
            copy_str(sub, sizeof(sub), "Configurar RetroArch manualmente");
            copy_str(oled_l, sizeof(oled_l), "XMB · SCALE 0.75");
            copy_str(oled_r, sizeof(oled_r), "[A] ABRIR");
            meter = 18;
            acc = RGB(74, 222, 222);
            break;
        case 10:
            big = "DIAG";
            copy_str(sub, sizeof(sub), "eMMC RO · /stock · Botões + TMR");
            snprintf(oled_l, sizeof(oled_l), "EMMC ESCRITAS: %s", st->emmc_wr);
            copy_str(oled_r, sizeof(oled_r), "RO");
            meter = (strcmp(st->emmc_wr, "0") == 0) ? 24 : 12;
            break;
        case 11:
            big = "SLEEP";
            copy_str(sub, sizeof(sub), "Suspensão profunda + restore DAC");
            copy_str(oled_l, sizeof(oled_l), "POWER CURTO OU [A]");
            meter = 14;
            acc = RGB(255, 159, 67);
            break;
        case 12:
            big = "BOOT";
            copy_str(sub, sizeof(sub), "Sync FAT32 + reinício limpo");
            copy_str(oled_l, sizeof(oled_l), "ATALHO: SEL+STA (1S)");
            meter = 16;
            acc = RGB(255, 159, 67);
            break;
        default:
            big = "OFF";
            copy_str(sub, sizeof(sub), "Sync FAT32 + desligamento seguro");
            copy_str(oled_l, sizeof(oled_l), "ATALHO: POWER (2S)");
            meter = 8;
            acc = RGB(244, 114, 182);
            break;
        }
        draw_utf8_ellipsis_shadow(dst, &UF_LG, rx + 40, ry + 32, rw - 80, SYS_LABELS[cur_sel], RGB(242, 246, 250));
        draw_showcase_art(dst, fx, fy, fw, fh, -1, big, sub, acc, NULL);
        draw_oled_spec_pill(dst, fx, py_pill, fw, 74, oled_l, oled_r);
        fill_rect(dst, fx, gy_rule, fw, 2, RGB(16, 18, 22));
        fill_rect(dst, fx, gy_rule + 2, fw, 1, RGB(78, 84, 94));
        char emmc_ln[96];
        snprintf(emmc_ln, sizeof(emmc_ln), "eMMC: %s setores · /stock: %s", st->emmc_wr, st->stock_status);
        draw_utf8_shadow(dst, &UF_REG, fx, ly_cap, emmc_ln, RGB(190, 198, 208), 150);
        draw_led_meter(dst, fx, ly_bar, fw, 24, meter);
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
    draw_recess_panel(dst, x, y, w, 92);
    fill_rect(dst, x + 12, y + 18, 4, 56, RGB(74, 222, 222));
    draw_utf8_shadow(dst, &UF_SM, x + 28, y + 14, k, RGB(154, 166, 180), 140);
    draw_utf8_ellipsis_shadow(dst, &UF_MD, x + 28, y + 46, w - 44, v, vcol);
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
    draw_plate_panel(dst, rx, ry, rw, rh_p);
    uint32_t acc = is_conn ? RGB(110, 247, 178)
                 : ((strcmp(st->wifi_state, "CONNECTING") == 0 || st->bg_kind == BG_WIFI_SCAN)
                    ? RGB(255, 159, 67) : RGB(74, 222, 222));
    const char *big = (st->bg_kind == BG_WIFI_SCAN) ? "SCAN" : (is_conn ? "WIFI" : (is_off ? "OFF" : "WIFI"));
    draw_showcase_art(dst, rx + 36, ry + 36, rw - 72, 390, -1, big,
                      st->wifi_msg[0] ? st->wifi_msg : "bcmdhd RO + wpa_supplicant", acc, NULL);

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
    draw_utf8_shadow(dst, &UF_SM, rx + 40, ry + 812, sig_l, RGB(190, 198, 208), 140);
    draw_led_meter(dst, rx + 36, ry + 850, rw - 72, 24, is_conn ? (st->wifi_bars * 6) : 0);
    draw_utf8_ellipsis_shadow(dst, &UF_SM, rx + 40, ry + 924, rw - 80,
                              "Dica: também aceita /wifi.txt no SD", RGB(156, 168, 182));
}

static void draw_ota_view(uint32_t *dst, const app_t *st) {
    draw_utf8_shadow(dst, &UF_LG, 54, 186, "ATUALIZAÇÃO OTA  //  ULTRAOS " ULTRAOS_VER, RGB(240, 246, 252), 180);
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

    draw_plate_panel(dst, lx, 980, lw, 340);
    draw_utf8_shadow(dst, &UF_MD, lx + 34, 1012, "SEGURANÇA & MODO PRIVADO", RGB(255, 159, 67), 160);
    draw_utf8_ellipsis_shadow(dst, &UF_SM, lx + 34, 1068, lw - 68, "• ZIP local: /ultraos-update.zip na raiz do SD", RGB(214, 224, 236));
    draw_utf8_ellipsis_shadow(dst, &UF_SM, lx + 34, 1110, lw - 68, "• Repo privado: torne público ou use Token OTA", RGB(214, 224, 236));
    draw_utf8_ellipsis_shadow(dst, &UF_SM, lx + 34, 1152, lw - 68, "• Validação SHA-256 + backup + rollback no initrd", RGB(110, 247, 178));
    draw_utf8_ellipsis_shadow(dst, &UF_SM, lx + 34, 1194, lw - 68, "• Log detalhado: /data/ultraos-ota.log", RGB(160, 172, 186));
    draw_utf8_ellipsis_shadow(dst, &UF_SM, lx + 34, 1236, lw - 68, "Zero escritas no eMMC (100% microSD).", RGB(110, 247, 178));

    const int rx = 910, ry = 266, rw = 636, rh_p = 1054;
    draw_plate_panel(dst, rx, ry, rw, rh_p);
    int is_ready = (strcmp(st->ota_state, "READY_REBOOT") == 0);
    int is_avail = (strcmp(st->ota_state, "AVAILABLE") == 0);
    int is_err = (strcmp(st->ota_state, "ERROR") == 0);
    uint32_t acc = is_err ? RGB(244, 114, 182) : ((is_ready || is_avail) ? RGB(110, 247, 178) : RGB(155, 107, 255));
    const char *big = is_ready ? "✓ OK" : (is_avail && st->ota_latest[0] ? st->ota_latest : "OTA");
    draw_showcase_art(dst, rx + 36, ry + 36, rw - 72, 390, -1, big,
                      st->ota_msg[0] ? st->ota_msg : "Pronto para verificar atualizações", acc, NULL);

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
    draw_utf8_ellipsis_shadow(dst, &UF_SM, rx + 40, ry + 812, rw - 80, prog_l, RGB(190, 198, 208));
    draw_led_meter(dst, rx + 36, ry + 850, rw - 72, 24, (st->ota_progress * 24 + 50) / 100);
    draw_utf8_ellipsis_shadow(dst, &UF_SM, rx + 40, ry + 924, rw - 80,
                              "Repo: banzaibill7/UltraOS", RGB(156, 168, 182));
}

static void draw_osk_view(uint32_t *dst, const app_t *st) {
    draw_utf8_ellipsis_shadow(dst, &UF_LG, 80, 182, 1440, st->osk_title, RGB(240, 246, 252));
    fill_rect(dst, 80, 228, 520, 3, RGB(74, 222, 222));
    fill_rect(dst, 600, 228, 460, 3, RGB(255, 159, 67));
    fill_rect(dst, 1060, 228, 460, 3, RGB(155, 107, 255));

    /* Campo de texto OLED */
    draw_recess_panel(dst, 80, 258, 1440, 106);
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
    draw_utf8_ellipsis_glow(dst, &UF_LG, 114, 290, 1260, disp, RGB(110, 247, 178), 70);
    char clen[24];
    snprintf(clen, sizeof(clen), "%d/127", (int)len);
    draw_utf8_shadow(dst, &UF_SM, 1412, 299, clen, RGB(156, 168, 182), 140);

    /* Abas de pagina */
    const char *pnames[3] = { "abc", "ABC", "!@#" };
    for (int p = 0; p < 3; p++) {
        int active = (st->osk_page == p);
        fill_round_rect_alpha(dst, 80 + p * 138, 386, 124, 46, 10,
                              active ? RGB(74, 222, 222) : RGB(24, 27, 32), 255);
        draw_utf8_centered(dst, &UF_SM, 80 + p * 138, 386, 124, 46, pnames[p],
                           active ? RGB(10, 14, 20) : RGB(190, 198, 208));
    }
    draw_utf8_shadow(dst, &UF_SM, 1250, 398,
                     st->osk_mask ? "MODO: OCULTO [SEL]" : "MODO: VISÍVEL [SEL]", RGB(180, 190, 202), 140);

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
                draw_bevel_panel(dst, kx, ky, kw, kh, 12, RGB(26, 29, 34), 245);
            }
            char ch_s[8];
            if (row_s[c] == ' ') copy_str(ch_s, sizeof(ch_s), "SPC");
            else { ch_s[0] = row_s[c]; ch_s[1] = '\0'; }
            draw_utf8_centered(dst, (row_s[c] == ' ') ? &UF_SM : &UF_LG,
                               kx, ky, kw, kh, ch_s,
                               sel ? RGB(10, 14, 20) : RGB(234, 240, 246));
        }
    }

    /* Linha de acoes (row 4, 4 botoes largos) */
    const char *acts[4] = { "ESPAÇO", "APAGAR", "TROCAR PÁGINA", "✓ CONFIRMAR" };
    const int aw = 344, ag = 21, ay = 994, ah = 98;
    for (int c = 0; c < 4; c++) {
        int sel = (st->osk_row == 4 && st->osk_col == c);
        int ax = 80 + c * (aw + ag);
        uint32_t bg = (c == 3) ? RGB(28, 72, 60) : ((c == 1) ? RGB(68, 30, 44) : RGB(28, 31, 37));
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

    draw_utf8_centered_shadow(dst, &UF_SM, 80, 1138, 1440, 38,
                              "Deixe vazio e confirme em Senha Wi-Fi para rede aberta · Em Token OTA para modo público",
                              RGB(156, 168, 182));
}

static void draw_diag_view(uint32_t *dst, const app_t *st) {
    draw_utf8_shadow(dst, &UF_LG, 54, 186, "DIAGNÓSTICO & CONTROLES  //  ULTRAOS " ULTRAOS_VER, RGB(240, 246, 252), 180);
    fill_rect(dst, 54, 232, 560, 3, RGB(74, 222, 222));
    fill_rect(dst, 614, 232, 460, 3, RGB(255, 159, 67));
    fill_rect(dst, 1074, 232, 472, 3, RGB(155, 107, 255));

    draw_plate_panel(dst, 48, 264, 736, 1080);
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
    draw_utf8_ellipsis_shadow(dst, &UF_SM, 84, 1068, 664, ra_ln,
                              (strcmp(st->ra_stock_status, "OK") == 0) ? RGB(110, 247, 178) : RGB(244, 114, 182));
    draw_utf8_ellipsis_shadow(dst, &UF_SM, 84, 1104, 664, wf_ln,
                              (strcmp(st->wifi_state, "CONNECTED") == 0) ? RGB(74, 222, 222) : RGB(255, 159, 67));
    draw_utf8_ellipsis_shadow(dst, &UF_SM, 84, 1140, 664, ll_ln, RGB(224, 232, 242));
    draw_utf8_ellipsis_shadow(dst, &UF_SM, 84, 1182, 664, "Logs: /data/ultraos-launch.log · /data/ultraos-ota.log", RGB(156, 168, 182));
    draw_utf8_shadow(dst, &UF_SM, 84, 1218, "Wi-Fi log: /data/ultraos-wifi.log", RGB(156, 168, 182), 140);
    draw_utf8_shadow(dst, &UF_SM, 84, 1262, "Tire o microSD p/ voltar ao ROCKNIX stock.", RGB(110, 247, 178), 140);

    draw_plate_panel(dst, 816, 264, 736, 1080);
    draw_utf8_shadow(dst, &UF_MD, 850, 294, "TESTADOR EVDEV + ANALÓGICO TMR", RGB(255, 159, 67), 160);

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

    int sx = 860, sy = 964, sw = 248, sh = 248;
    draw_recess_panel(dst, sx, sy, sw, sh);
    fill_rect(dst, sx + sw / 2, sy + 16, 1, sh - 32, RGB(44, 64, 72));
    fill_rect(dst, sx + 16, sy + sh / 2, sw - 32, 1, RGB(44, 64, 72));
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
    draw_utf8_shadow(dst, &UF_MD, 1142, 1014, abuf, RGB(224, 232, 244), 140);
    snprintf(abuf, sizeof(abuf), "ABS_Y: %+4d", st->stick_y);
    draw_utf8_shadow(dst, &UF_MD, 1142, 1062, abuf, RGB(224, 232, 244), 140);
    draw_utf8_shadow(dst, &UF_SM, 1142, 1128, "TMR HALL-EFFECT", RGB(110, 247, 178), 140);
    draw_utf8_shadow(dst, &UF_SM, 1142, 1160, "FAIXA: -900 .. +899", RGB(156, 168, 182), 140);
}

static void draw_quick_menu(uint32_t *dst, const app_t *st) {
    fill_rect_alpha(dst, 0, 160, LW, LH - 160, RGB(4, 6, 10), 182);
    int w = 740, h = 680;
    int x = (LW - w) / 2, y = (LH - h) / 2 + 20;
    draw_plate_panel(dst, x, y, w, h);
    draw_utf8_centered_glow(dst, &UF_LG, x, y + 26, w, 46, "MENU RÁPIDO", RGB(114, 240, 240), 70);
    fill_rect(dst, x + 36, y + 86, w - 72, 2, RGB(16, 18, 22));
    fill_rect(dst, x + 36, y + 88, w - 72, 1, RGB(78, 84, 94));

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

static void fmt_mmss(int sec, char *buf, size_t sz) {
    if (sec < 0) sec = 0;
    int m = sec / 60;
    int s = sec % 60;
    snprintf(buf, sz, "%02d:%02d", m, s);
}

static void draw_thick_line_aa(uint32_t *dst, int x0, int y0, int x1, int y1, uint32_t col, int alpha, int radius) {
    int dx = abs(x1 - x0);
    int dy = abs(y1 - y0);
    int steps = (dx > dy) ? dx : dy;
    if (steps <= 0) steps = 1;
    uint8_t cr = (uint8_t)((col >> 16) & 0xFFu);
    uint8_t cg = (uint8_t)((col >> 8) & 0xFFu);
    uint8_t cb = (uint8_t)(col & 0xFFu);
    for (int i = 0; i <= steps; i++) {
        int px = x0 + ((x1 - x0) * i) / steps;
        int py = y0 + ((y1 - y0) * i) / steps;
        for (int oy = -radius; oy <= radius; oy++) {
            int yy = py + oy;
            if ((unsigned)yy >= LH) continue;
            uint32_t *row = dst + (size_t)yy * LW;
            for (int ox = -radius; ox <= radius; ox++) {
                int xx = px + ox;
                if ((unsigned)xx >= LW) continue;
                int d2 = ox * ox + oy * oy;
                if (d2 > radius * radius + 1) continue;
                int a = alpha;
                if (d2 >= radius * radius) a = alpha / 2;
                row[xx] = blend_px(row[xx], cr, cg, cb, a);
            }
        }
    }
}

static void draw_music_player_view(uint32_t *dst, const app_t *st, double t, float peak) {
    /* 1. Moldura quadrada anodizada 18px com cantoneiras aparafusadas e arte orbital holografica */
    const int ax = 68, ay = 186, asz = 456;
    const int ix = ax + 18, iy = ay + 18, iw = asz - 36, ih = asz - 36;
    const int cx = ix + iw / 2, cy = iy + ih / 2;

    for (int py = iy; py < iy + ih; py++) {
        int dy = py - cy;
        uint32_t *row = dst + (size_t)py * LW;
        for (int px = ix; px < ix + iw; px++) {
            int dx = px - cx;
            float r2 = (float)(dx * dx + dy * dy);
            float spot = expf(-r2 / 36000.0f);
            int r = 18 + (int)(spot * 22.0f);
            int g = 22 + (int)(spot * 30.0f);
            int b = 28 + (int)(spot * 40.0f);
            row[px] = RGB(r, g, b);
        }
    }

    float pulse = (st->mp_playing && !st->mp_paused) ? (1.0f + peak * 0.08f) : 1.0f;
    float rot = (st->mp_playing && !st->mp_paused) ? (float)t * 0.65f : 0.25f;
    const float radii[3] = { 134.0f * pulse, 108.0f * pulse, 78.0f * pulse };
    for (int ring = 0; ring < 3; ring++) {
        float rad = radii[ring];
        int ppx = cx + (int)rad, ppy = cy;
        for (int deg = 2; deg <= 360; deg += 2) {
            float a = ((float)deg * (float)M_PI) / 180.0f;
            float ex = cosf(a) * rad;
            float ey = sinf(a) * rad;
            float k = 0.5f + 0.5f * cosf(a - rot - (float)ring * 1.1f);
            uint32_t col;
            if (k < 0.5f) {
                float u = k * 2.0f;
                col = RGB((int)(74 * (1 - u) + 255 * u),
                          (int)(222 * (1 - u) + 159 * u),
                          (int)(222 * (1 - u) + 67 * u));
            } else {
                float u = (k - 0.5f) * 2.0f;
                col = RGB((int)(255 * (1 - u) + 155 * u),
                          (int)(159 * (1 - u) + 107 * u),
                          (int)(67 * (1 - u) + 255 * u));
            }
            int px = cx + (int)ex;
            int py = cy + (int)ey;
            draw_thick_line_aa(dst, ppx, ppy, px, py, col, (ring == 0) ? 28 : 20, 5);
            draw_thick_line_aa(dst, ppx, ppy, px, py, col, (ring == 0) ? 235 : 195, 1);
            ppx = px;
            ppy = py;
        }
    }
    /* Anel orbital inclinado continuo */
    {
        float lx0 = 172.0f * pulse, ly0 = 0.0f;
        int ppx = cx + (int)(lx0 * cosf(-0.22f) - ly0 * sinf(-0.22f));
        int ppy = cy + (int)(lx0 * sinf(-0.22f) + ly0 * cosf(-0.22f));
        for (int deg = 2; deg <= 360; deg += 2) {
            float a = ((float)deg * (float)M_PI) / 180.0f;
            float lx = cosf(a) * (172.0f * pulse);
            float ly = sinf(a) * (42.0f * pulse);
            float rx = lx * cosf(-0.22f) - ly * sinf(-0.22f);
            float ry = lx * sinf(-0.22f) + ly * cosf(-0.22f);
            float u = 0.5f + 0.5f * sinf(a + rot * 0.5f);
            uint32_t col = RGB((int)(96 * (1 - u) + 255 * u),
                               (int)(230 * (1 - u) + 168 * u),
                               (int)(238 * (1 - u) + 112 * u));
            int px = cx + (int)rx;
            int py = cy + (int)ry;
            draw_thick_line_aa(dst, ppx, ppy, px, py, col, 24, 3);
            draw_thick_line_aa(dst, ppx, ppy, px, py, col, 225, 1);
            ppx = px;
            ppy = py;
        }
    }

    draw_showcase_frame(dst, ax, ay, asz, asz);
    blit_rgba_alpha(dst, ax - 6, ay - 6, ui_spr_u32(UI_OFF_BOLT[0]), UI_BOLT_SZ, UI_BOLT_SZ, 255, 0, 0);
    blit_rgba_alpha(dst, ax + asz - UI_BOLT_SZ + 6, ay - 6, ui_spr_u32(UI_OFF_BOLT[1]), UI_BOLT_SZ, UI_BOLT_SZ, 255, 0, 0);
    blit_rgba_alpha(dst, ax - 6, ay + asz - UI_BOLT_SZ + 6, ui_spr_u32(UI_OFF_BOLT[2]), UI_BOLT_SZ, UI_BOLT_SZ, 255, 0, 0);
    blit_rgba_alpha(dst, ax + asz - UI_BOLT_SZ + 6, ay + asz - UI_BOLT_SZ + 6, ui_spr_u32(UI_OFF_BOLT[3]), UI_BOLT_SZ, UI_BOLT_SZ, 255, 0, 0);

    /* 2. Titulo, pasta, metadados e badges estilo mockup */
    const int tx = 578, tw = 954;
    const char *title = st->mp_title[0] ? st->mp_title : "Sem faixa carregada";
    const char *folder = st->mp_folder[0] ? st->mp_folder : "music";
    draw_utf8_ellipsis_shadow(dst, &UF_XL, tx, 214, tw, title, RGB(244, 248, 252));
    draw_utf8_ellipsis_shadow(dst, &UF_LG, tx, 286, tw, folder, RGB(108, 226, 232));

    char subline[320];
    snprintf(subline, sizeof(subline), "Faixa %02d / %02d · /music/%s/",
             st->mp_track_count > 0 ? (st->mp_track_idx + 1) : 0,
             st->mp_track_count,
             st->music_subpath[0] ? st->music_subpath : "");
    draw_utf8_ellipsis_shadow(dst, &UF_REG, tx, 344, tw, subline, RGB(172, 182, 194));

    char pill1[64];
    int khz = (st->mp_rate > 0) ? (st->mp_rate / 1000) : 48;
    snprintf(pill1, sizeof(pill1), "%s %d-BIT / %d KHZ",
             st->mp_codec[0] ? st->mp_codec : "AUDIO",
             st->mp_bits > 0 ? st->mp_bits : 16, khz);
    int p1w = measure_utf8(&UF_SM, pill1) + 46;
    draw_recess_panel(dst, tx, 412, p1w, 54);
    draw_utf8_centered_glow(dst, &UF_SM, tx, 412, p1w, 54, pill1, RGB(144, 236, 212), 45);

    const char *pill2 = "BIT-PERFECT";
    int p2w = measure_utf8(&UF_SM, pill2) + 46;
    draw_recess_panel(dst, tx, 482, p2w, 54);
    draw_round_border(dst, tx + 2, 484, p2w - 4, 50, 10, 2, RGB(245, 168, 76), 150);
    draw_utf8_centered_glow(dst, &UF_SM, tx, 482, p2w, 54, pill2, RGB(255, 192, 114), 50);

    char pill3[128];
    uint32_t pill3_col = RGB(214, 224, 234);
    if (st->mp_err[0]) {
        snprintf(pill3, sizeof(pill3), "ES9018K2M · %.88s", st->mp_err);
        pill3_col = RGB(255, 168, 132);
    } else {
        snprintf(pill3, sizeof(pill3), "ES9018K2M · %s · VOL %d%%",
                 st->mp_paused ? "PAUSADO" : (st->mp_playing ? "TOCANDO" : "PARADO"),
                 st->cfg.volume_pct);
    }
    int p3w = measure_utf8(&UF_SM, pill3) + 46;
    if (p3w > 780) p3w = 780;
    draw_recess_panel(dst, tx, 552, p3w, 54);
    draw_utf8_centered_shadow(dst, &UF_SM, tx, 552, p3w, 54, pill3, pill3_col);

    /* 3. Osciloscopio amplo rebaixado com grade e duas ondas vivas */
    const int ox = 68, oy = 716, ow = 1464, oh = 296;
    draw_recess_panel(dst, ox, oy, ow, oh);
    const int oix = ox + 12, oiy = oy + 12, oiw = ow - 24, oih = oh - 24;
    const int ocy = oiy + oih / 2;

    for (int gx = oix + 90; gx < oix + oiw; gx += 90) {
        fill_rect_alpha(dst, gx, oiy, 1, oih, RGB(92, 112, 128), 46);
    }
    for (int gy = oiy + 45; gy < oiy + oih; gy += 45) {
        fill_rect_alpha(dst, oix, gy, oiw, 1, RGB(92, 112, 128), 42);
    }
    fill_rect_alpha(dst, oix, ocy, oiw, 1, RGB(148, 178, 196), 88);

    float wl[128], wr[128];
    ultraos_audio_get_waveform(wl, wr, 128);
    float max_w = 0.0f;
    for (int i = 0; i < 128; i++) {
        float a = fabsf(wl[i]); if (a > max_w) max_w = a;
        float b = fabsf(wr[i]); if (b > max_w) max_w = b;
    }
    int synth_demo = (max_w < 0.005f && st->mp_playing && !st->mp_paused);

    int prev_lx = oix, prev_ly = ocy, prev_rx = oix, prev_ry = ocy;
    for (int i = 0; i < 128; i++) {
        float u = (float)i / 127.0f;
        float sl, sr;
        if (synth_demo) {
            sl = 0.56f * sinf(u * 12.6f - (float)t * 3.0f) + 0.14f * sinf(u * 25.0f + (float)t * 1.8f);
            sr = 0.52f * sinf(u * 11.2f - (float)t * 2.4f + 1.4f);
        } else {
            sl = wl[i] * 1.65f;
            sr = wr[i] * 1.65f;
        }
        if (sl > 0.92f) sl = 0.92f;
        if (sl < -0.92f) sl = -0.92f;
        if (sr > 0.92f) sr = 0.92f;
        if (sr < -0.92f) sr = -0.92f;
        int px = oix + (int)(u * (float)(oiw - 1));
        int pyl = ocy - (int)(sl * (float)(oih / 2 - 22));
        int pyr = ocy - (int)(sr * (float)(oih / 2 - 22));
        uint32_t rcol = RGB((int)(255 * (1 - u) + 155 * u),
                            (int)(159 * (1 - u) + 107 * u),
                            (int)(67 * (1 - u) + 255 * u));
        if (i > 0) {
            draw_thick_line_aa(dst, prev_lx, prev_ly, px, pyl, RGB(74, 222, 222), 50, 5);
            draw_thick_line_aa(dst, prev_rx, prev_ry, px, pyr, rcol, 48, 5);
            draw_thick_line_aa(dst, prev_lx, prev_ly, px, pyl, RGB(144, 246, 248), 245, 2);
            draw_thick_line_aa(dst, prev_rx, prev_ry, px, pyr, rcol, 240, 2);
        }
        prev_lx = px; prev_ly = pyl;
        prev_rx = px; prev_ry = pyr;
    }

    /* 4. Barra de progresso LED de 64 segmentos (ciano -> verde -> ambar -> violeta) */
    const int bx = 68, by = 1068, bw = 1464, segs = 64;
    int filled = 0;
    if (st->mp_dur_sec > 0) {
        filled = (st->mp_elapsed_sec * segs) / st->mp_dur_sec;
    } else if (st->mp_playing) {
        filled = ((int)(t * 2.0)) % (segs + 1);
    }
    if (filled < 0) filled = 0;
    if (filled > segs) filled = segs;

    draw_recess_panel(dst, bx, by, bw, 46);
    int gap = 4;
    int sw = (bw - 20 - gap * (segs - 1)) / segs;
    int tot_w = sw * segs + gap * (segs - 1);
    int sx0 = bx + (bw - tot_w) / 2;
    for (int i = 0; i < segs; i++) {
        float u = (float)i / (float)(segs - 1);
        uint32_t col;
        if (u < 0.35f) {
            float k = u / 0.35f;
            col = RGB((int)(74 * (1 - k) + 124 * k), (int)(222 * (1 - k) + 240 * k), (int)(230 * (1 - k) + 178 * k));
        } else if (u < 0.68f) {
            float k = (u - 0.35f) / 0.33f;
            col = RGB((int)(124 * (1 - k) + 255 * k), (int)(240 * (1 - k) + 168 * k), (int)(178 * (1 - k) + 76 * k));
        } else {
            float k = (u - 0.68f) / 0.32f;
            col = RGB((int)(255 * (1 - k) + 168 * k), (int)(168 * (1 - k) + 114 * k), (int)(76 * (1 - k) + 255 * k));
        }
        int sx = sx0 + i * (sw + gap);
        if (i < filled) {
            fill_round_rect_alpha(dst, sx, by + 10, sw, 26, 2, col, 255);
        } else {
            fill_round_rect_alpha(dst, sx, by + 10, sw, 26, 2, RGB(34, 38, 44), 255);
        }
    }

    char t_el[16], t_du[16];
    fmt_mmss(st->mp_elapsed_sec, t_el, sizeof(t_el));
    fmt_mmss(st->mp_dur_sec, t_du, sizeof(t_du));
    draw_utf8_shadow(dst, &UF_MONO, bx + 4, 1126, t_el, RGB(214, 224, 234), 140);
    int dw = measure_utf8(&UF_MONO, t_du);
    draw_utf8_shadow(dst, &UF_MONO, bx + bw - dw - 4, 1126, t_du, RGB(180, 192, 206), 140);

    /* 5. Controles de transporte CNC (|<, Play/Pause com anel ciano->ambar, >|) */
    const int pby = 1266;
    draw_plate_panel(dst, 514, pby - 52, 146, 104);
    fill_round_rect_alpha(dst, 570, pby - 14, 8, 34, 2, RGB(4, 6, 8), 165);
    fill_triangle_aa(dst, 579.0f, (float)pby + 3.0f, 608.0f, (float)pby - 14.0f, 608.0f, (float)pby + 20.0f, RGB(4, 6, 8), 165);
    fill_round_rect_alpha(dst, 568, pby - 17, 8, 34, 2, RGB(232, 240, 248), 248);
    fill_triangle_aa(dst, 577.0f, (float)pby, 606.0f, (float)pby - 17.0f, 606.0f, (float)pby + 17.0f, RGB(232, 240, 248), 248);

    draw_plate_panel(dst, 940, pby - 52, 146, 104);
    fill_triangle_aa(dst, 996.0f, (float)pby - 14.0f, 996.0f, (float)pby + 20.0f, 1025.0f, (float)pby + 3.0f, RGB(4, 6, 8), 165);
    fill_round_rect_alpha(dst, 1026, pby - 14, 8, 34, 2, RGB(4, 6, 8), 165);
    fill_triangle_aa(dst, 994.0f, (float)pby - 17.0f, 994.0f, (float)pby + 17.0f, 1023.0f, (float)pby, RGB(232, 240, 248), 248);
    fill_round_rect_alpha(dst, 1024, pby - 17, 8, 34, 2, RGB(232, 240, 248), 248);

    blit_rgba_alpha(dst, 800 - UI_DIAL_SZ / 2, pby - UI_DIAL_SZ / 2,
                    ui_spr_u32(UI_OFF_DIAL_ACTIVE), UI_DIAL_SZ, UI_DIAL_SZ, 255, 0, 0);
    if (st->mp_paused || !st->mp_playing) {
        /* Triangulo Play geometrico opticamente centralizado no dial CNC */
        fill_triangle_aa(dst, 782.0f, (float)pby - 24.0f, 782.0f, (float)pby + 30.0f, 828.0f, (float)pby + 3.0f, RGB(4, 6, 8), 170);
        fill_triangle_aa(dst, 780.0f, (float)pby - 27.0f, 780.0f, (float)pby + 27.0f, 826.0f, (float)pby, RGB(244, 248, 252), 252);
    } else {
        fill_round_rect_alpha(dst, 800 - 18, pby - 23, 14, 52, 3, RGB(4, 6, 8), 165);
        fill_round_rect_alpha(dst, 800 + 8,  pby - 23, 14, 52, 3, RGB(4, 6, 8), 165);
        fill_round_rect_alpha(dst, 800 - 20, pby - 26, 14, 52, 3, RGB(244, 248, 252), 252);
        fill_round_rect_alpha(dst, 800 + 6,  pby - 26, 14, 52, 3, RGB(244, 248, 252), 252);
    }
}

static void draw_context_menu(uint32_t *dst, const app_t *st) {
    fill_rect_alpha(dst, 0, 160, LW, LH - 160, RGB(4, 6, 10), 186);
    int is_rom = st->ctx_is_rom;
    int count = is_rom ? 5 : 4;
    int w = 780;
    int h = 132 + count * 76;
    int x = (LW - w) / 2;
    int y = (LH - h) / 2 + 24;
    draw_plate_panel(dst, x, y, w, h);

    const char *title = "OPÇÕES";
    if (st->ctx_plat_idx >= 0 && st->ctx_plat_idx < PLATFORM_COUNT) {
        if (is_rom && st->ctx_rom_idx >= 0 && st->ctx_rom_idx < st->rom_count) {
            const file_item_t *it = &st->rom_files[st->ctx_rom_idx];
            title = it->display[0] ? it->display : it->name;
        } else {
            title = g_platforms[st->ctx_plat_idx].name;
        }
    }
    draw_utf8_ellipsis_glow(dst, &UF_LG, x + 44, y + 30, w - 88, title, RGB(114, 240, 240), 70);
    fill_rect(dst, x + 36, y + 88, w - 72, 2, RGB(16, 18, 22));
    fill_rect(dst, x + 36, y + 90, w - 72, 1, RGB(78, 84, 94));

    const platform_t *p = &g_platforms[st->ctx_plat_idx >= 0 && st->ctx_plat_idx < PLATFORM_COUNT ? st->ctx_plat_idx : 0];
    int fav = 0;
    if (is_rom && st->ctx_rom_idx >= 0 && st->ctx_rom_idx < st->rom_count) {
        fav = is_favorite(st, p->dir, st->rom_files[st->ctx_rom_idx].name);
    }

    for (int i = 0; i < count; i++) {
        const char *lbl = "";
        const char *badge = "";
        uint32_t acc = RGB(74, 222, 222);
        if (i == 0) {
            lbl = "Scrape (SteamGridDB)";
            badge = st->scraper_has_key ? "BUSCAR" : "KEY";
            acc = st->scraper_has_key ? RGB(110, 247, 178) : RGB(255, 159, 67);
        } else if (i == 1) {
            lbl = "Buscar com Outro Nome";
            badge = "EDITAR";
            acc = RGB(74, 222, 222);
        } else if (is_rom && i == 2) {
            lbl = fav ? "Remover dos Favoritos" : "Adicionar aos Favoritos";
            badge = fav ? "★" : "FAV";
            acc = RGB(250, 204, 21);
        } else if ((is_rom && i == 3) || (!is_rom && i == 2)) {
            lbl = "Remover Arte Local";
            badge = "DEL";
            acc = RGB(244, 114, 182);
        } else {
            lbl = "Fechar";
            badge = "B";
            acc = RGB(160, 172, 186);
        }
        draw_list_row(dst, x + 36, y + 110 + i * 76, w - 72, 66, lbl, badge, (i == st->ctx_sel), acc);
    }
}

static void draw_scraper_view(uint32_t *dst, const app_t *st) {
    draw_utf8_shadow(dst, &UF_LG, 54, 186, "SCRAPER STEAMGRIDDB  //  ULTRAOS " ULTRAOS_VER, RGB(240, 246, 252), 180);
    fill_rect(dst, 54, 232, 560, 3, RGB(74, 222, 222));
    fill_rect(dst, 614, 232, 460, 3, RGB(255, 159, 67));
    fill_rect(dst, 1074, 232, 472, 3, RGB(155, 107, 255));

    const int lx = 56, ly = 266, lw = 812, rh = 98, gap = 16;
    int pcnt = scraper_selected_plat_count(st);
    const char *labels[6] = {
        "API Key (SteamGridDB)",
        "Plataformas do Lote",
        (st->bg_kind == BG_SCRAPER_BATCH) ? "Scraping em andamento..." : "Iniciar Scraping em Lote",
        "Sobrescrever Existentes",
        "Tipo de Arte (Lote)",
        "Limpar Cache de Miniaturas"
    };
    for (int i = 0; i < 6; i++) {
        char badge[24] = "";
        uint32_t acc = RGB(74, 222, 222);
        switch (i) {
        case 0:
            copy_str(badge, sizeof(badge), st->scraper_has_key ? "ATIVA" : "DEFINIR");
            acc = st->scraper_has_key ? RGB(110, 247, 178) : RGB(255, 159, 67);
            break;
        case 1:
            snprintf(badge, sizeof(badge), "%d/%d", pcnt, PLATFORM_COUNT);
            acc = (pcnt > 0) ? RGB(74, 222, 222) : RGB(244, 114, 182);
            break;
        case 2:
            if (st->bg_kind == BG_SCRAPER_BATCH) {
                snprintf(badge, sizeof(badge), "%d%%", st->scraper_progress);
                acc = RGB(255, 159, 67);
            } else {
                copy_str(badge, sizeof(badge), "INICIAR");
                acc = RGB(110, 247, 178);
            }
            break;
        case 3:
            copy_str(badge, sizeof(badge), st->cfg.scraper_overwrite ? "SIM" : "NÃO");
            acc = st->cfg.scraper_overwrite ? RGB(255, 159, 67) : RGB(155, 107, 255);
            break;
        case 4:
            copy_str(badge, sizeof(badge), scraper_kind_label(st->cfg.scraper_kind));
            acc = RGB(56, 189, 248);
            break;
        default:
            copy_str(badge, sizeof(badge), "LIMPAR");
            acc = RGB(244, 114, 182);
            break;
        }
        draw_list_row(dst, lx, ly + i * (rh + gap), lw, rh, labels[i], badge, (i == st->scraper_sel), acc);
    }

    draw_plate_panel(dst, lx, 980, lw, 340);
    draw_utf8_shadow(dst, &UF_MD, lx + 34, 1012, "COMO USAR O SCRAPER", RGB(255, 159, 67), 160);
    draw_utf8_ellipsis_shadow(dst, &UF_SM, lx + 34, 1068, lw - 68, "• Chave grátis em steamgriddb.com/profile/preferences/api", RGB(214, 224, 236));
    draw_utf8_ellipsis_shadow(dst, &UF_SM, lx + 34, 1110, lw - 68, "• Ou coloque em /steamgriddb-key.txt na raiz do microSD", RGB(214, 224, 236));
    draw_utf8_ellipsis_shadow(dst, &UF_SM, lx + 34, 1152, lw - 68, "• Pressione [X] em um console ou jogo para escolher a capa", RGB(110, 247, 178));
    draw_utf8_ellipsis_shadow(dst, &UF_SM, lx + 34, 1194, lw - 68, "• Artes salvas no SD em /ultraos/media/ (eMMC intacto)", RGB(160, 172, 186));
    draw_utf8_ellipsis_shadow(dst, &UF_SM, lx + 34, 1236, lw - 68, "• Log: /data/ultraos-scraper.log (API Key nunca é logada)", RGB(156, 168, 182));

    const int rx = 910, ry = 266, rw = 636, rh_p = 1054;
    draw_plate_panel(dst, rx, ry, rw, rh_p);
    int is_err = (strcmp(st->scraper_state, "ERROR") == 0);
    int is_run = (st->bg_kind == BG_SCRAPER_BATCH);
    uint32_t acc = is_err ? RGB(244, 114, 182) : (is_run ? RGB(255, 159, 67) : (st->scraper_has_key ? RGB(110, 247, 178) : RGB(74, 222, 222)));
    const char *big = is_run ? "..." : (st->scraper_has_key ? "SGDB" : "KEY");
    draw_showcase_art(dst, rx + 36, ry + 36, rw - 72, 390, -1, big,
                      st->scraper_msg[0] ? st->scraper_msg : "Pronto para buscar artes", acc, NULL);

    char key_val[64];
    if (st->scraper_has_key) {
        snprintf(key_val, sizeof(key_val), "Ativa (%s)", st->scraper_key_hint[0] ? st->scraper_key_hint : "****");
    } else {
        copy_str(key_val, sizeof(key_val), "Não configurada");
    }
    draw_kv_card(dst, rx + 36, ry + 458, rw - 72, "STEAMGRIDDB API KEY", key_val,
                 st->scraper_has_key ? RGB(110, 247, 178) : RGB(255, 159, 67));

    char plat_val[64];
    snprintf(plat_val, sizeof(plat_val), "%d de %d selecionada(s)", pcnt, PLATFORM_COUNT);
    draw_kv_card(dst, rx + 36, ry + 568, rw - 72, "PLATAFORMAS NO LOTE", plat_val, RGB(74, 222, 222));

    char prog_val[64];
    if (st->scraper_total > 0) {
        snprintf(prog_val, sizeof(prog_val), "%d/%d · %d salva(s)", st->scraper_done, st->scraper_total, st->scraper_saved);
    } else {
        snprintf(prog_val, sizeof(prog_val), "Tipo: %s · %s", scraper_kind_label(st->cfg.scraper_kind),
                 st->cfg.scraper_overwrite ? "Sobrescreve" : "Só sem arte");
    }
    draw_kv_card(dst, rx + 36, ry + 678, rw - 72, "PROGRESSO / MODO", prog_val, RGB(236, 244, 252));

    char pline[64];
    snprintf(pline, sizeof(pline), "Progresso: %d%% · Estado: %s", st->scraper_progress,
             st->scraper_state[0] ? st->scraper_state : "IDLE");
    draw_utf8_ellipsis_shadow(dst, &UF_SM, rx + 40, ry + 812, rw - 80, pline, RGB(190, 198, 208));
    draw_led_meter(dst, rx + 36, ry + 850, rw - 72, 24, (st->scraper_progress * 24 + 50) / 100);
    draw_utf8_ellipsis_shadow(dst, &UF_SM, rx + 40, ry + 924, rw - 80,
                              "[A] Selecionar · [B] Voltar", RGB(156, 168, 182));
}

static void draw_scraper_plats_view(uint32_t *dst, const app_t *st) {
    draw_utf8_shadow(dst, &UF_LG, 54, 186, "PLATAFORMAS DO SCRAPER", RGB(240, 246, 252), 180);
    fill_rect(dst, 54, 232, 560, 3, RGB(74, 222, 222));
    fill_rect(dst, 614, 232, 460, 3, RGB(255, 159, 67));
    fill_rect(dst, 1074, 232, 472, 3, RGB(155, 107, 255));

    const int lx = 56, ly = 266, lw = 812, rh = 90, gap = 14, visible = 9;
    for (int vi = 0; vi < visible; vi++) {
        int idx = st->scraper_plats_scroll + vi;
        if (idx >= PLATFORM_COUNT) break;
        int on = (st->cfg.scraper_plat_mask & (1u << idx)) ? 1 : 0;
        draw_list_row(dst, lx, ly + vi * (rh + gap), lw, rh,
                      g_platforms[idx].name, on ? "✓ SIM" : "NÃO",
                      (idx == st->scraper_plats_sel),
                      on ? RGB(110, 247, 178) : RGB(120, 132, 148));
    }

    int sel = st->scraper_plats_sel;
    if (sel < 0 || sel >= PLATFORM_COUNT) sel = 0;
    const platform_t *p = &g_platforms[sel];
    int on = (st->cfg.scraper_plat_mask & (1u << sel)) ? 1 : 0;
    int pcnt = scraper_selected_plat_count(st);

    const int rx = 910, ry = 266, rw = 636, rh_p = 1018;
    draw_plate_panel(dst, rx, ry, rw, rh_p);
    const ultraos_img_t *sys_art = NULL;
    char apath[384];
    if (ultraos_art_find_system(p->dir, apath, sizeof(apath)) == 0) {
        sys_art = ultraos_img_cache_get(apath, rw - 112, 340);
    }
    char sub[128];
    snprintf(sub, sizeof(sub), "%d jogo(s) · /roms/%s/", p->count, platform_dir_name(p));
    draw_showcase_art(dst, rx + 36, ry + 36, rw - 72, 390, -1, p->badge, sub, p->accent, sys_art);

    draw_kv_card(dst, rx + 36, ry + 458, rw - 72, "PLATAFORMA SELECIONADA",
                 on ? "INCLUÍDA NO LOTE" : "IGNORADA NO LOTE",
                 on ? RGB(110, 247, 178) : RGB(160, 172, 186));
    char cnt_buf[64];
    snprintf(cnt_buf, sizeof(cnt_buf), "%d de %d consoles marcados", pcnt, PLATFORM_COUNT);
    draw_kv_card(dst, rx + 36, ry + 568, rw - 72, "TOTAL HABILITADO", cnt_buf, RGB(74, 222, 222));
    draw_kv_card(dst, rx + 36, ry + 678, rw - 72, "CONTROLES", "[A] Alternar · [Y] Todas/Nenhuma", RGB(255, 159, 67));

    draw_utf8_shadow(dst, &UF_SM, rx + 40, ry + 812, "L2 / R2: Pular 7 plataformas", RGB(190, 198, 208), 140);
    draw_led_meter(dst, rx + 36, ry + 850, rw - 72, 24, (pcnt * 24) / PLATFORM_COUNT);
    draw_utf8_ellipsis_shadow(dst, &UF_SM, rx + 40, ry + 924, rw - 80,
                              "[B] Salvar e voltar ao Scraper", RGB(156, 168, 182));
}

static void draw_scraper_results_view(uint32_t *dst, const app_t *st) {
    char hdr[140];
    snprintf(hdr, sizeof(hdr), "BUSCA SGDB: %.48s", st->sgdb_query[0] ? st->sgdb_query : "...");
    draw_utf8_ellipsis_shadow(dst, &UF_LG, 54, 186, 1492, hdr, RGB(240, 246, 252));
    fill_rect(dst, 54, 232, 560, 3, RGB(74, 222, 222));
    fill_rect(dst, 614, 232, 460, 3, RGB(255, 159, 67));
    fill_rect(dst, 1074, 232, 472, 3, RGB(155, 107, 255));

    const int lx = 56, ly = 266, lw = 812, rh = 90, gap = 14, visible = 9;
    if (st->bg_kind == BG_SCRAPER_SEARCH) {
        draw_list_row(dst, lx, ly, lw, rh, "Buscando no SteamGridDB...", "...", 1, RGB(255, 159, 67));
    } else if (st->sgdb_res_count == 0) {
        draw_list_row(dst, lx, ly, lw, rh,
                      st->scraper_msg[0] ? st->scraper_msg : "Nenhum resultado encontrado",
                      "0", 1, RGB(244, 114, 182));
        draw_utf8_ellipsis_shadow(dst, &UF_MD, lx + 30, ly + 132, lw - 60,
                                  "Pressione [Y] para buscar com outro nome", RGB(164, 178, 194));
    } else {
        for (int vi = 0; vi < visible; vi++) {
            int idx = st->sgdb_res_scroll + vi;
            if (idx >= st->sgdb_res_count) break;
            const sgdb_res_t *r = &st->sgdb_res[idx];
            char badge[24];
            if (r->year[0]) copy_str(badge, sizeof(badge), r->year);
            else if (r->verified) copy_str(badge, sizeof(badge), "✓ OK");
            else copy_str(badge, sizeof(badge), "SGDB");
            draw_list_row(dst, lx, ly + vi * (rh + gap), lw, rh,
                          r->name, badge, (idx == st->sgdb_res_sel),
                          r->verified ? RGB(110, 247, 178) : RGB(74, 222, 222));
        }
    }

    const int rx = 910, ry = 266, rw = 636, rh_p = 1018;
    draw_plate_panel(dst, rx, ry, rw, rh_p);
    const char *big = (st->bg_kind == BG_SCRAPER_SEARCH) ? "..." : (st->sgdb_res_count > 0 ? "SGDB" : "—");
    uint32_t acc = (st->bg_kind == BG_SCRAPER_SEARCH) ? RGB(255, 159, 67)
                 : (st->sgdb_res_count > 0 ? RGB(110, 247, 178) : RGB(244, 114, 182));
    draw_showcase_art(dst, rx + 36, ry + 36, rw - 72, 390, -1, big,
                      st->sgdb_is_rom ? "Selecione o jogo correto" : "Selecione a arte do console",
                      acc, NULL);

    char sel_txt[96] = "—";
    char id_txt[48] = "—";
    if (st->sgdb_res_count > 0 && st->sgdb_res_sel >= 0 && st->sgdb_res_sel < st->sgdb_res_count) {
        const sgdb_res_t *sr = &st->sgdb_res[st->sgdb_res_sel];
        copy_str(sel_txt, sizeof(sel_txt), sr->name);
        snprintf(id_txt, sizeof(id_txt), "ID %d%s%s", sr->id,
                 sr->year[0] ? " · " : "", sr->year[0] ? sr->year : "");
    }
    draw_kv_card(dst, rx + 36, ry + 458, rw - 72, "RESULTADO SELECIONADO", sel_txt, RGB(236, 244, 252));
    draw_kv_card(dst, rx + 36, ry + 568, rw - 72, "IDENTIFICADOR SGDB", id_txt, RGB(74, 222, 222));
    char cnt_buf[64];
    snprintf(cnt_buf, sizeof(cnt_buf), "%d resultado(s) · L2/R2 pagina", st->sgdb_res_count);
    draw_kv_card(dst, rx + 36, ry + 678, rw - 72, "ENCONTRADOS", cnt_buf, RGB(255, 159, 67));

    draw_utf8_ellipsis_shadow(dst, &UF_SM, rx + 40, ry + 812, rw - 80,
                              "[A] Ver todas as imagens", RGB(110, 247, 178));
    draw_led_meter(dst, rx + 36, ry + 850, rw - 72, 24,
                   st->sgdb_res_count > 0 ? ((st->sgdb_res_sel + 1) * 24) / st->sgdb_res_count : 0);
    draw_utf8_ellipsis_shadow(dst, &UF_SM, rx + 40, ry + 924, rw - 80,
                              "[Y] Editar busca · [B] Voltar", RGB(156, 168, 182));
}

static void draw_scraper_images_view(uint32_t *dst, const app_t *st) {
    char hdr[140];
    snprintf(hdr, sizeof(hdr), "IMAGENS: %.44s",
             st->sgdb_img_game_name[0] ? st->sgdb_img_game_name : st->sgdb_query);
    draw_utf8_ellipsis_shadow(dst, &UF_LG, 54, 178, 1080, hdr, RGB(240, 246, 252));

    int total = st->sgdb_img_count;
    int pages = (total > 0) ? ((total + 7) / 8) : 1;
    int cur_page = (st->sgdb_img_row_scroll / 2) + 1;
    char pstat[48];
    snprintf(pstat, sizeof(pstat), "%d/%d · Pág %d/%d", total > 0 ? (st->sgdb_img_sel + 1) : 0, total, cur_page, pages);
    int pw = measure_utf8(&UF_SM, pstat);
    draw_utf8_shadow(dst, &UF_SM, 1546 - pw, 188, pstat, RGB(114, 240, 240), 150);

    /* Abas de tipo de arte (L1/R1) */
    const int tab_y = 228, tab_h = 48;
    for (int k = 0; k < 4; k++) {
        int tx = 54 + k * 212;
        int act = (k == st->sgdb_img_kind);
        draw_btn_chip(dst, tx, tab_y, 196, tab_h, scraper_kind_label(k), act);
    }
    draw_utf8_shadow(dst, &UF_SM, 932, tab_y + 13, "L1/R1: Tipo · L2/R2: Página", RGB(164, 178, 194), 140);

    const int gx0 = 48, gy0 = 300, cw = 352, ch = 486, gap_x = 32, gap_y = 26;
    if (st->bg_kind == BG_SCRAPER_IMAGES) {
        draw_plate_panel(dst, 360, 560, 880, 220);
        draw_utf8_centered_glow(dst, &UF_LG, 360, 608, 880, 50, "Carregando imagens...", RGB(255, 159, 67), 70);
        draw_utf8_centered_shadow(dst, &UF_SM, 360, 674, 880, 36,
                                  st->scraper_msg[0] ? st->scraper_msg : "Consultando SteamGridDB API v2",
                                  RGB(190, 198, 208));
        return;
    }
    if (total == 0) {
        draw_plate_panel(dst, 340, 560, 920, 220);
        draw_utf8_centered_glow(dst, &UF_LG, 340, 608, 920, 50, "Nenhuma imagem nesta categoria", RGB(244, 114, 182), 60);
        draw_utf8_centered_shadow(dst, &UF_SM, 340, 674, 920, 36,
                                  "Use L1/R1 para alternar GRIDS / LOGOS / HEROES / ICONS",
                                  RGB(190, 198, 208));
        return;
    }

    int start_idx = st->sgdb_img_row_scroll * 4;
    for (int slot = 0; slot < 8; slot++) {
        int idx = start_idx + slot;
        if (idx >= total) break;
        int col = slot % 4;
        int row = slot / 4;
        int cx = gx0 + col * (cw + gap_x);
        int cy = gy0 + row * (ch + gap_y);
        int sel = (idx == st->sgdb_img_sel);
        const sgdb_img_t *im = &st->sgdb_imgs[idx];

        draw_plate_panel(dst, cx, cy, cw, ch);
        if (sel) {
            draw_round_border(dst, cx - 2, cy - 2, cw + 4, ch + 4, 18, 4, RGB(74, 222, 222), 255);
            draw_round_border(dst, cx + 2, cy + 2, cw - 4, ch - 4, 16, 2, RGB(255, 159, 67), 220);
        }

        const int bx = cx + 14, by = cy + 14, bw = cw - 28, bh = 402;
        draw_recess_panel(dst, bx, by, bw, bh);

        char tpath[96];
        snprintf(tpath, sizeof(tpath), "/tmp/ultraos-sgdb-thumbs/%d.img", im->id);
        const ultraos_img_t *thumb = ultraos_img_cache_get(tpath, bw - 16, bh - 16);
        if (thumb && thumb->argb) {
            int ax = bx + (bw - thumb->w) / 2;
            int ay = by + (bh - thumb->h) / 2;
            blit_rgba_alpha(dst, ax, ay, thumb->argb, thumb->w, thumb->h, 255, 0, 0);
        } else {
            draw_utf8_centered(dst, &UF_SM, bx, by, bw, bh, "Carregando...", RGB(132, 148, 166));
        }

        char meta[64];
        if (im->w > 0 && im->h > 0) {
            snprintf(meta, sizeof(meta), "%dx%d%s%s", im->w, im->h,
                     im->style[0] ? " · " : "", im->style[0] ? im->style : "");
        } else {
            copy_str(meta, sizeof(meta), im->style[0] ? im->style : "Estática");
        }
        draw_utf8_ellipsis_shadow(dst, &UF_SM, cx + 18, cy + 432, cw - 36, meta,
                                  sel ? RGB(142, 240, 244) : RGB(196, 206, 218));
    }

    const char *foot = (st->bg_kind == BG_SCRAPER_APPLY)
        ? "Baixando e aplicando arte em alta resolução..."
        : "[A] Aplicar esta arte · D-Pad: Navegar · L1/R1: Tipo · L2/R2: Página · [B] Voltar";
    draw_utf8_centered_shadow(dst, &UF_SM, 60, 1344, 1480, 36, foot,
                              (st->bg_kind == BG_SCRAPER_APPLY) ? RGB(255, 159, 67) : RGB(172, 186, 200));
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
    } else if (st->view == VIEW_SCRAPER) {
        draw_scraper_view(g_canvas, st);
    } else if (st->view == VIEW_SCRAPER_PLATS) {
        draw_scraper_plats_view(g_canvas, st);
    } else if (st->view == VIEW_SCRAPER_RESULTS) {
        draw_scraper_results_view(g_canvas, st);
    } else if (st->view == VIEW_SCRAPER_IMAGES) {
        draw_scraper_images_view(g_canvas, st);
    } else if (st->view == VIEW_OSK) {
        draw_osk_view(g_canvas, st);
    } else if (st->view == VIEW_MUSIC_PLAYER) {
        draw_music_player_view(g_canvas, st, t, peak);
    } else if (st->view == VIEW_CONTEXT) {
        static app_t g_ctx_bg;
        g_ctx_bg = *st;
        g_ctx_bg.view = st->ctx_return_view;
        draw_xmb_bar(g_canvas, &g_ctx_bg);
        draw_xmb_content(g_canvas, &g_ctx_bg);
        draw_context_menu(g_canvas, st);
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
}

static void draw_toast_overlay(const app_t *st, double now) {
    if (!st->toast[0] || now >= st->toast_until) return;
    int tw = measure_utf8(&UF_MD, st->toast) + 64;
    if (tw < 300) tw = 300;
    if (tw > 1200) tw = 1200;
    int tx = (LW - tw) / 2;
    draw_bevel_panel(g_canvas, tx, 162, tw, 56, 28, RGB(16, 19, 24), 248);
    draw_round_border(g_canvas, tx, 162, tw, 56, 28, 2, RGB(74, 222, 222), 210);
    draw_utf8_centered(g_canvas, &UF_MD, tx, 162, tw, 56, st->toast, RGB(110, 247, 178));
}

static void draw_launching_overlay(const app_t *st, const platform_t *p) {
    fill_rect_alpha(g_canvas, 0, 0, LW, LH, RGB(6, 9, 13), 215);
    int w = 980, h = 380;
    int x = (LW - w) / 2, y = (LH - h) / 2;
    draw_plate_panel(g_canvas, x, y, w, h);
    draw_round_border(g_canvas, x + 2, y + 2, w - 4, h - 4, 22, 2, p->accent, 210);
    draw_utf8_centered_glow(g_canvas, &UF_LG, x, y + 36, w, 50, "INICIANDO JOGO...", p->accent, 75);
    fill_rect(g_canvas, x + 70, y + 102, w - 140, 2, RGB(16, 18, 22));
    fill_rect(g_canvas, x + 70, y + 104, w - 140, 1, RGB(78, 84, 94));
    draw_utf8_ellipsis_shadow(g_canvas, &UF_MD, x + 64, y + 132, w - 128, st->launch_rom_name, RGB(240, 246, 252));
    char meta[160];
    snprintf(meta, sizeof(meta), "%s · %s · ALSA ES9018K2M", p->name, active_core_label(p));
    draw_utf8_ellipsis_shadow(g_canvas, &UF_SM, x + 64, y + 188, w - 128, meta, RGB(110, 247, 178));
    draw_recess_panel(g_canvas, x + 64, y + 252, w - 128, 72);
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

static int page_step_list(int *sel, int *scr, int count, int visible, int pages) {
    if (count <= 1 || pages == 0) return 0;
    const int step = 7;
    int dir = (pages > 0) ? 1 : -1;
    int n = (pages > 0) ? pages : -pages;
    int max_scr = (count > visible) ? (count - visible) : 0;
    for (int k = 0; k < n; k++) {
        if (dir > 0) {
            if (*sel >= count - 1) {
                *sel = 0;
                *scr = 0;
            } else {
                *sel += step;
                if (*sel >= count) *sel = count - 1;
                *scr += step;
                if (*scr > max_scr) *scr = max_scr;
            }
        } else {
            if (*sel <= 0) {
                *sel = count - 1;
                *scr = max_scr;
            } else {
                *sel -= step;
                if (*sel < 0) *sel = 0;
                *scr -= step;
                if (*scr < 0) *scr = 0;
            }
        }
        if (*sel < *scr) *scr = *sel;
        if (*sel >= *scr + visible) *scr = *sel - visible + 1;
        if (*scr < 0) *scr = 0;
    }
    return 1;
}

static int current_list_count(const app_t *st) {
    if (st->cat == CAT_JOGOS) return PLATFORM_COUNT;
    if (st->cat == CAT_PORTS) return st->port_count;
    if (st->cat == CAT_MUSICA) return st->music_count;
    if (st->cat == CAT_CONQUISTAS) return st->ra_logged ? 3 : 4;
    return SYS_COUNT;
}

static void adjust_sys_item(app_t *st, int idx, int dir) {
    if (idx == 3) {
        adjust_bri(st, dir * 10);
    } else if (idx == 4) {
        adjust_vol(st, dir * 5);
    } else if (idx == 5) {
        st->cfg.sfx_mode = (st->cfg.sfx_mode + dir + 3) % 3;
        st->cfg_dirty = 1;
        ultraos_audio_set_sfx_mode(st->cfg.sfx_mode);
        ultraos_audio_play(SFX_ITEM_MOVE);
        char msg[48];
        snprintf(msg, sizeof(msg), "SFX PS5: %s", sfx_mode_label(st->cfg.sfx_mode));
        show_toast(st, msg, 1.4);
    } else if (idx == 6) {
        st->cfg.wave_mode = (st->cfg.wave_mode + dir + 4) % 4;
        st->cfg_dirty = 1;
        ultraos_audio_play(SFX_ITEM_MOVE);
        char msg[48];
        snprintf(msg, sizeof(msg), "Ondas PSP: %s", wave_mode_label(st->cfg.wave_mode));
        show_toast(st, msg, 1.4);
    } else if (idx == 7) {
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
    if (st->cat == CAT_MUSICA && !st->offline_mock && st->music_count == 0) {
        scan_music_dir(st, 0);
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

    /* Rolagem de pagina 7 em 7 (L2 sobe, R2 desce) com cliques rapidos + auto-repeat */
    const int pg_btn[2] = { B_L2, B_R2 };
    int page_steps[2] = {0, 0};
    for (int p = 0; p < 2; p++) {
        int pc = st->press_count[pg_btn[p]];
        int held = st->buttons[pg_btn[p]];
        if (pc > 0) {
            page_steps[p] = pc;
            st->repeat_at[4 + p] = held ? (now + 0.24) : 0.0;
        } else if (held) {
            if (st->repeat_at[4 + p] == 0.0) {
                page_steps[p] = 1;
                st->repeat_at[4 + p] = now + 0.24;
            } else if (now >= st->repeat_at[4 + p]) {
                page_steps[p] = 1;
                st->repeat_at[4 + p] = now + 0.11;
            }
        } else {
            st->repeat_at[4 + p] = 0.0;
        }
    }
    int page_delta = page_steps[1] - page_steps[0];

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
        } else if (page_delta) {
            int qscr = 0;
            if (page_step_list(&st->quick_sel, &qscr, 7, 7, page_delta)) {
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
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
                for (int k = 0; k < steps[2]; k++) adjust_sys_item(st, st->quick_sel + 3, -1);
                for (int k = 0; k < steps[3]; k++) adjust_sys_item(st, st->quick_sel + 3, 1);
            }
        } else if (a_edge) {
            if (st->quick_sel <= 3) adjust_sys_item(st, st->quick_sel + 3, 1);
            else if (st->quick_sel == 4) { st->view = st->prev_view; *do_sleep = 1; }
            else if (st->quick_sel == 5) *do_reboot = 1;
            else if (st->quick_sel == 6) *do_poweroff = 1;
        }
        return;
    }

    if (st->view == VIEW_CONTEXT) {
        int count = st->ctx_is_rom ? 5 : 4;
        if (b_edge || x_edge) {
            st->view = st->ctx_return_view;
            ultraos_audio_play(SFX_BACK);
        } else if (steps[0] || steps[1]) {
            int delta = steps[1] - steps[0];
            if (delta != 0) {
                int ns = (st->ctx_sel + delta) % count;
                if (ns < 0) ns += count;
                st->ctx_sel = ns;
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        } else if (a_edge) {
            int p_idx = st->ctx_plat_idx;
            if (p_idx < 0 || p_idx >= PLATFORM_COUNT) p_idx = 0;
            platform_t *p = &g_platforms[p_idx];
            if (st->ctx_sel == 0) {
                refresh_scraper_status(st);
                if (!st->scraper_has_key && !st->offline_mock) {
                    ultraos_audio_play(SFX_BACK);
                    show_toast(st, "Configure a API Key em Sistema > Scraper", 2.6);
                    st->view = VIEW_SCRAPER;
                } else {
                    ultraos_audio_play(SFX_CONFIRM);
                    scraper_prepare_target(st, st->ctx_is_rom, p_idx, st->ctx_rom_idx, st->ctx_return_view);
                    scraper_begin_search(st, st->sgdb_query);
                }
            } else if (st->ctx_sel == 1) {
                refresh_scraper_status(st);
                if (!st->scraper_has_key && !st->offline_mock) {
                    ultraos_audio_play(SFX_BACK);
                    show_toast(st, "Configure a API Key em Sistema > Scraper", 2.6);
                    st->view = VIEW_SCRAPER;
                } else {
                    ultraos_audio_play(SFX_CONFIRM);
                    scraper_prepare_target(st, st->ctx_is_rom, p_idx, st->ctx_rom_idx, st->ctx_return_view);
                    open_osk(st, OSK_SCRAPER_QUERY, st->ctx_return_view, "Buscar no SteamGridDB", st->sgdb_query, 0);
                }
            } else if (st->ctx_is_rom && st->ctx_sel == 2) {
                if (st->ctx_rom_idx >= 0 && st->ctx_rom_idx < st->rom_count) {
                    int added = toggle_favorite(st, p->dir, st->rom_files[st->ctx_rom_idx].name);
                    ultraos_audio_play(SFX_CHIME);
                    show_toast(st, added ? "★ Adicionado aos favoritos" : "Removido dos favoritos", 1.6);
                }
                st->view = st->ctx_return_view;
            } else if ((st->ctx_is_rom && st->ctx_sel == 3) || (!st->ctx_is_rom && st->ctx_sel == 2)) {
                int rm = 0;
                if (st->ctx_is_rom && st->ctx_rom_idx >= 0 && st->ctx_rom_idx < st->rom_count) {
                    rm = ultraos_art_remove_rom(p->dir, st->rom_files[st->ctx_rom_idx].name);
                } else if (!st->ctx_is_rom) {
                    rm = ultraos_art_remove_system(p->dir);
                }
                ultraos_audio_play(rm > 0 ? SFX_CHIME : SFX_BACK);
                show_toast(st, rm > 0 ? "Arte local removida" : "Nenhuma arte local encontrada", 1.8);
                st->view = st->ctx_return_view;
            } else {
                st->view = st->ctx_return_view;
                ultraos_audio_play(SFX_BACK);
            }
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
            } else if (st->osk_purpose == OSK_RA_USER) {
                copy_str(st->ra_pending_user, sizeof(st->ra_pending_user), st->osk_buf);
                st->view = st->osk_return_view;
            } else if (st->osk_purpose == OSK_RA_PASS) {
                copy_str(st->ra_pending_pass, sizeof(st->ra_pending_pass), st->osk_buf);
                st->view = st->osk_return_view;
            } else if (st->osk_purpose == OSK_SGDB_KEY) {
                if (!st->offline_mock) {
                    pid_t kpid = fork();
                    if (kpid == 0) {
                        int dn = open("/dev/null", O_RDWR);
                        if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); if (dn > 2) close(dn); }
                        char *const argv[] = {
                            (char *)"/usr/bin/ultraos-scraper", (char *)"set-key", st->osk_buf, NULL
                        };
                        execv("/usr/bin/ultraos-scraper", argv);
                        _exit(127);
                    } else if (kpid > 0) {
                        waitpid(kpid, NULL, 0);
                    }
                    refresh_scraper_status(st);
                } else {
                    st->scraper_has_key = st->osk_buf[0] ? 1 : 0;
                    copy_str(st->scraper_key_hint, sizeof(st->scraper_key_hint), "****TEST");
                }
                show_toast(st, st->osk_buf[0] ? "API Key SteamGridDB salva" : "API Key removida", 2.0);
                st->view = st->osk_return_view;
            } else if (st->osk_purpose == OSK_SCRAPER_QUERY) {
                if (st->osk_buf[0]) {
                    scraper_begin_search(st, st->osk_buf);
                } else {
                    show_toast(st, "Termo de busca vazio", 1.8);
                    st->view = st->osk_return_view;
                }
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
        } else if (page_delta) {
            if (page_step_list(&st->wifi_sel, &st->wifi_scroll, total, 9, page_delta)) {
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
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
        } else if (page_delta) {
            int oscr = 0;
            if (page_step_list(&st->ota_sel, &oscr, 6, 6, page_delta)) {
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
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

    if (st->view == VIEW_SCRAPER) {
        if (b_edge) {
            st->view = VIEW_XMB;
            ultraos_audio_play(SFX_BACK);
        } else if (x_edge && st->bg_kind == BG_SCRAPER_BATCH && st->bg_pid > 0) {
            kill(-st->bg_pid, SIGTERM);
            ultraos_audio_play(SFX_BACK);
            show_toast(st, "Cancelando scraping em lote...", 1.8);
        } else if (page_delta) {
            int sscr = 0;
            if (page_step_list(&st->scraper_sel, &sscr, 6, 6, page_delta)) {
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        } else if (steps[0] || steps[1]) {
            int delta = steps[1] - steps[0];
            if (delta != 0) {
                int ns = (st->scraper_sel + delta) % 6;
                if (ns < 0) ns += 6;
                st->scraper_sel = ns;
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        } else if ((steps[2] || steps[3]) && (st->scraper_sel == 3 || st->scraper_sel == 4)) {
            int delta = steps[3] - steps[2];
            if (st->scraper_sel == 3 && (delta & 1)) {
                st->cfg.scraper_overwrite ^= 1;
                st->cfg_dirty = 1;
                ultraos_audio_play(SFX_ITEM_MOVE);
            } else if (st->scraper_sel == 4 && delta != 0) {
                st->cfg.scraper_kind = (st->cfg.scraper_kind + delta + 4) % 4;
                st->cfg_dirty = 1;
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        } else if (a_edge) {
            if (st->scraper_sel == 0) {
                ultraos_audio_play(SFX_CONFIRM);
                open_osk(st, OSK_SGDB_KEY, VIEW_SCRAPER, "API Key — SteamGridDB", "", 1);
            } else if (st->scraper_sel == 1) {
                ultraos_audio_play(SFX_CONFIRM);
                st->view = VIEW_SCRAPER_PLATS;
            } else if (st->scraper_sel == 2) {
                if (st->bg_kind == BG_SCRAPER_BATCH && st->bg_pid > 0) {
                    kill(-st->bg_pid, SIGTERM);
                    ultraos_audio_play(SFX_BACK);
                    show_toast(st, "Cancelando scraping em lote...", 1.8);
                } else if (!st->scraper_has_key && !st->offline_mock) {
                    ultraos_audio_play(SFX_BACK);
                    show_toast(st, "Configure a API Key primeiro", 2.0);
                } else if (scraper_selected_plat_count(st) == 0) {
                    ultraos_audio_play(SFX_BACK);
                    show_toast(st, "Selecione ao menos 1 plataforma", 2.0);
                } else {
                    char csv[256];
                    scraper_build_plats_csv(st, csv, sizeof(csv));
                    ultraos_audio_play(SFX_CONFIRM);
                    show_toast(st, "Iniciando scraping em lote...", 2.2);
                    start_bg_task4(st, BG_SCRAPER_BATCH, "/usr/bin/ultraos-scraper", "batch",
                                   csv, st->cfg.scraper_overwrite ? "1" : "0",
                                   scraper_kind_api(st->cfg.scraper_kind));
                }
            } else if (st->scraper_sel == 3) {
                st->cfg.scraper_overwrite ^= 1;
                st->cfg_dirty = 1;
                ultraos_audio_play(SFX_ITEM_MOVE);
            } else if (st->scraper_sel == 4) {
                st->cfg.scraper_kind = (st->cfg.scraper_kind + 1) % 4;
                st->cfg_dirty = 1;
                ultraos_audio_play(SFX_ITEM_MOVE);
            } else if (st->scraper_sel == 5) {
                ultraos_img_cache_clear();
                if (!st->offline_mock) {
                    pid_t cpid = fork();
                    if (cpid == 0) {
                        int dn = open("/dev/null", O_RDWR);
                        if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); if (dn > 2) close(dn); }
                        char *const argv[] = { (char *)"/usr/bin/ultraos-scraper", (char *)"clear-cache", NULL };
                        execv("/usr/bin/ultraos-scraper", argv);
                        _exit(127);
                    } else if (cpid > 0) {
                        waitpid(cpid, NULL, 0);
                    }
                    refresh_scraper_status(st);
                }
                ultraos_audio_play(SFX_CHIME);
                show_toast(st, "Cache de miniaturas limpo", 1.8);
            }
        }
        return;
    }

    if (st->view == VIEW_SCRAPER_PLATS) {
        if (b_edge) {
            if (st->cfg_dirty) save_config(st);
            st->view = VIEW_SCRAPER;
            ultraos_audio_play(SFX_BACK);
        } else if (page_delta) {
            if (page_step_list(&st->scraper_plats_sel, &st->scraper_plats_scroll, PLATFORM_COUNT, 9, page_delta)) {
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        } else if (steps[0] || steps[1]) {
            int delta = steps[1] - steps[0];
            if (delta != 0) {
                st->scraper_plats_sel += delta;
                clamp_list(&st->scraper_plats_sel, &st->scraper_plats_scroll, PLATFORM_COUNT, 9);
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        } else if (a_edge || steps[2] || steps[3]) {
            if (st->scraper_plats_sel >= 0 && st->scraper_plats_sel < PLATFORM_COUNT) {
                st->cfg.scraper_plat_mask ^= (1u << st->scraper_plats_sel);
                st->cfg_dirty = 1;
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        } else if (y_edge) {
            uint32_t all_mask = (1u << PLATFORM_COUNT) - 1u;
            st->cfg.scraper_plat_mask = (st->cfg.scraper_plat_mask == all_mask) ? 0u : all_mask;
            st->cfg_dirty = 1;
            ultraos_audio_play(SFX_CHIME);
            show_toast(st, st->cfg.scraper_plat_mask ? "Todas as plataformas marcadas" : "Todas desmarcadas", 1.6);
        }
        return;
    }

    if (st->view == VIEW_SCRAPER_RESULTS) {
        if (b_edge) {
            st->view = st->sgdb_return_view;
            ultraos_audio_play(SFX_BACK);
        } else if (y_edge) {
            ultraos_audio_play(SFX_CONFIRM);
            open_osk(st, OSK_SCRAPER_QUERY, VIEW_SCRAPER_RESULTS, "Buscar no SteamGridDB", st->sgdb_query, 0);
        } else if (page_delta && st->sgdb_res_count > 0) {
            if (page_step_list(&st->sgdb_res_sel, &st->sgdb_res_scroll, st->sgdb_res_count, 9, page_delta)) {
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        } else if ((steps[0] || steps[1]) && st->sgdb_res_count > 0) {
            int delta = steps[1] - steps[0];
            if (delta != 0) {
                st->sgdb_res_sel += delta;
                clamp_list(&st->sgdb_res_sel, &st->sgdb_res_scroll, st->sgdb_res_count, 9);
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
        } else if (a_edge && st->sgdb_res_count > 0 && st->bg_kind != BG_SCRAPER_SEARCH) {
            const sgdb_res_t *r = &st->sgdb_res[st->sgdb_res_sel];
            ultraos_audio_play(SFX_CONFIRM);
            scraper_begin_images(st, r->id, r->name, st->cfg.scraper_kind);
        }
        return;
    }

    if (st->view == VIEW_SCRAPER_IMAGES) {
        int total = st->sgdb_img_count;
        if (b_edge) {
            st->view = VIEW_SCRAPER_RESULTS;
            ultraos_audio_play(SFX_BACK);
        } else if (l_edge) {
            if (st->sgdb_img_game_id > 0 && st->bg_kind != BG_SCRAPER_APPLY) {
                ultraos_audio_play(SFX_CAT_MOVE);
                scraper_begin_images(st, st->sgdb_img_game_id, st->sgdb_img_game_name,
                                     (st->sgdb_img_kind + 3) % 4);
            }
        } else if (r_edge) {
            if (st->sgdb_img_game_id > 0 && st->bg_kind != BG_SCRAPER_APPLY) {
                ultraos_audio_play(SFX_CAT_MOVE);
                scraper_begin_images(st, st->sgdb_img_game_id, st->sgdb_img_game_name,
                                     (st->sgdb_img_kind + 1) % 4);
            }
        } else if (total > 0) {
            int moved = 0;
            if (page_delta) {
                int ns = st->sgdb_img_sel + page_delta * 8;
                if (ns < 0) ns = 0;
                if (ns >= total) ns = total - 1;
                if (ns != st->sgdb_img_sel) { st->sgdb_img_sel = ns; moved = 1; }
            } else if (steps[2] || steps[3]) {
                int ns = st->sgdb_img_sel + (steps[3] - steps[2]);
                if (ns < 0) ns = 0;
                if (ns >= total) ns = total - 1;
                if (ns != st->sgdb_img_sel) { st->sgdb_img_sel = ns; moved = 1; }
            } else if (steps[0] || steps[1]) {
                int ns = st->sgdb_img_sel + (steps[1] - steps[0]) * 4;
                if (ns < 0) ns = 0;
                if (ns >= total) ns = total - 1;
                if (ns != st->sgdb_img_sel) { st->sgdb_img_sel = ns; moved = 1; }
            }
            if (moved) {
                int sel_row = st->sgdb_img_sel / 4;
                st->sgdb_img_row_scroll = (sel_row / 2) * 2;
                ultraos_audio_play(SFX_ITEM_MOVE);
                scraper_maybe_fetch_thumbs(st);
            } else if (a_edge && st->bg_kind != BG_SCRAPER_APPLY) {
                const sgdb_img_t *im = &st->sgdb_imgs[st->sgdb_img_sel];
                ultraos_audio_play(SFX_CONFIRM);
                if (st->offline_mock) {
                    show_toast(st, "Arte aplicada com sucesso!", 2.0);
                    st->view = st->sgdb_return_view;
                } else {
                    show_toast(st, "Baixando e aplicando arte...", 2.4);
                    start_bg_task4(st, BG_SCRAPER_APPLY, "/usr/bin/ultraos-scraper", "apply",
                                   im->full_url, st->sgdb_dest_base, im->mime);
                }
            }
        }
        return;
    }

    if (st->view == VIEW_MUSIC_PLAYER) {
        if (b_edge) {
            st->view = VIEW_XMB;
            ultraos_audio_play(SFX_BACK);
        } else if (a_edge) {
            mp_toggle_pause(st);
        } else if (steps[2]) {
            mp_step_track(-1);
        } else if (steps[3]) {
            mp_step_track(+1);
        } else if (l_edge) {
            mp_seek_delta(-10);
        } else if (r_edge) {
            mp_seek_delta(+10);
        } else if (page_steps[0]) {
            mp_seek_delta(-30 * page_steps[0]);
        } else if (page_steps[1]) {
            mp_seek_delta(+30 * page_steps[1]);
        } else if (x_edge) {
            mp_stop();
            st->view = VIEW_XMB;
            ultraos_audio_play(SFX_BACK);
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
        } else if (page_delta && st->rom_count > 0) {
            if (page_step_list(&st->rom_sel, &st->rom_scroll, st->rom_count, 7, page_delta)) {
                ultraos_audio_play(SFX_ITEM_MOVE);
            }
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
            open_context_menu(st, 1, p_idx, st->rom_sel);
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
                    copy_str(st->launch_rom_name, sizeof(st->launch_rom_name),
                             it->display[0] ? it->display : it->name);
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
    if (page_delta) {
        if (page_step_list(&st->sel[st->cat], &st->scroll[st->cat], current_list_count(st), 7, page_delta)) {
            ultraos_audio_play(SFX_ITEM_MOVE);
        }
    } else if (steps[0] || steps[1]) {
        int delta = steps[1] - steps[0];
        if (delta != 0) {
            st->sel[st->cat] += delta;
            clamp_list(&st->sel[st->cat], &st->scroll[st->cat], current_list_count(st), 7);
            ultraos_audio_play(SFX_ITEM_MOVE);
        }
    } else if (steps[2] || steps[3]) {
        int delta = steps[3] - steps[2];
        if (st->cat == CAT_SISTEMA && st->sel[CAT_SISTEMA] >= 3 && st->sel[CAT_SISTEMA] <= 7) {
            for (int k = 0; k < steps[2]; k++) adjust_sys_item(st, st->sel[CAT_SISTEMA], -1);
            for (int k = 0; k < steps[3]; k++) adjust_sys_item(st, st->sel[CAT_SISTEMA], 1);
        } else if (st->cat == CAT_CONQUISTAS &&
                   ((st->ra_logged && st->sel[CAT_CONQUISTAS] == 0) ||
                    (!st->ra_logged && st->sel[CAT_CONQUISTAS] == 3))) {
            if ((steps[2] + steps[3]) & 1) {
                st->cfg.ra_mode ^= 1;
                st->cfg_dirty = 1;
            }
            ultraos_audio_play(SFX_ITEM_MOVE);
        } else if (delta != 0) {
            switch_category(st, delta);
        }
    } else if (b_edge && st->cat == CAT_MUSICA && st->music_subpath[0]) {
        char *sl = strrchr(st->music_subpath, '/');
        if (sl) *sl = '\0';
        else st->music_subpath[0] = '\0';
        scan_music_dir(st, 0);
        ultraos_audio_play(SFX_BACK);
    } else if (x_edge && st->cat == CAT_JOGOS) {
        open_context_menu(st, 0, st->sel[CAT_JOGOS], -1);
    } else if (x_edge && st->cat == CAT_MUSICA && st->mp_playing) {
        st->view = VIEW_MUSIC_PLAYER;
        ultraos_audio_play(SFX_CONFIRM);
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
            show_toast(st, "PortMaster chega em versão futura", 1.8);
        } else if (st->cat == CAT_MUSICA) {
            if (st->music_count == 0) {
                show_toast(st, "Copie pastas de música em /music/", 2.0);
            } else {
                const file_item_t *it = &st->music_files[st->sel[CAT_MUSICA]];
                if (it->is_dir) {
                    if (st->music_subpath[0]) {
                        size_t cl = strlen(st->music_subpath);
                        size_t al = strlen(it->name);
                        if (cl + 1 + al < sizeof(st->music_subpath)) {
                            snprintf(st->music_subpath + cl, sizeof(st->music_subpath) - cl, "/%s", it->name);
                            scan_music_dir(st, 0);
                            ultraos_audio_play(SFX_CONFIRM);
                        }
                    } else {
                        copy_str(st->music_subpath, sizeof(st->music_subpath), it->name);
                        scan_music_dir(st, 0);
                        ultraos_audio_play(SFX_CONFIRM);
                    }
                } else {
                    mp_start_from_current_list(st, st->sel[CAT_MUSICA]);
                    mp_sync_to_app(st);
                    st->view = VIEW_MUSIC_PLAYER;
                    ultraos_audio_play(SFX_CONFIRM);
                }
            }
        } else if (st->cat == CAT_CONQUISTAS) {
            int s = st->sel[CAT_CONQUISTAS];
            if (st->ra_logged) {
                if (s == 0) {
                    st->cfg.ra_mode ^= 1;
                    st->cfg_dirty = 1;
                    ultraos_audio_play(SFX_CONFIRM);
                } else if (s == 1) {
                    ultraos_audio_play(SFX_CONFIRM);
                    show_toast(st, "Sincronizando perfil...", 2.0);
                    start_bg_task(st, BG_RA_PROFILE, "/usr/bin/ultraos-ra", "profile", NULL, NULL);
                } else if (s == 2) {
                    ultraos_audio_play(SFX_BACK);
                    start_bg_task(st, BG_RA_LOGOUT, "/usr/bin/ultraos-ra", "logout", NULL, NULL);
                }
            } else {
                if (s == 0) {
                    ultraos_audio_play(SFX_CONFIRM);
                    open_osk(st, OSK_RA_USER, VIEW_XMB, "Usuário RetroAchievements", st->ra_pending_user, 0);
                } else if (s == 1) {
                    ultraos_audio_play(SFX_CONFIRM);
                    open_osk(st, OSK_RA_PASS, VIEW_XMB, "Senha RetroAchievements", st->ra_pending_pass, 1);
                } else if (s == 2) {
                    if (!st->ra_pending_user[0] || !st->ra_pending_pass[0]) {
                        ultraos_audio_play(SFX_BACK);
                        show_toast(st, "Preencha usuário e senha primeiro", 2.0);
                    } else if (st->bg_pid > 0) {
                        show_toast(st, "Aguarde a tarefa atual...", 1.5);
                    } else {
                        ultraos_audio_play(SFX_CONFIRM);
                        show_toast(st, "Conectando no RetroAchievements...", 2.5);
                        start_bg_task(st, BG_RA_LOGIN, "/usr/bin/ultraos-ra", "login",
                                      st->ra_pending_user, st->ra_pending_pass);
                    }
                } else if (s == 3) {
                    st->cfg.ra_mode ^= 1;
                    st->cfg_dirty = 1;
                    ultraos_audio_play(SFX_CONFIRM);
                }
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
            } else if (s == 2) {
                ultraos_audio_play(SFX_CONFIRM);
                refresh_scraper_status(st);
                st->view = VIEW_SCRAPER;
            } else if (s >= 3 && s <= 7) {
                adjust_sys_item(st, s, 1);
            } else if (s == 8) {
                ultraos_audio_play_demo();
                show_toast(st, "Demo PS5 SFX enviada ao DAC", 2.0);
            } else if (s == 9) {
                copy_str(st->launch_rom_name, sizeof(st->launch_rom_name), "RetroArch (Manual)");
                st->launch_rom_path[0] = '\0';
                st->pending_launch = 2;
            } else if (s == 10) {
                ultraos_audio_play(SFX_CONFIRM);
                st->view = VIEW_DIAG;
            } else if (s == 11) {
                *do_sleep = 1;
            } else if (s == 12) {
                *do_reboot = 1;
            } else if (s == 13) {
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

static int run_game_session(app_t *st, int ra_menu_mode, int *tty_fd, int *fb_fd, uint8_t **fb, size_t *fb_size,
                            struct fb_var_screeninfo *vi, struct fb_fix_screeninfo *fi,
                            int *ev_fds, int *ev_is_joy, int *do_poweroff) {
    const platform_t *p = &g_platforms[st->launch_plat_idx];
    const char *sys_arg = ra_menu_mode ? "retroarch-menu" : p->dir;
    const char *core_spec = ra_menu_mode ? "" : active_core_spec(p);

    /* 1. Overlay visual de carregamento */
    draw_launching_overlay(st, p);
    blit_to_fb(*fb, vi, fi);

    /* 2. Para qualquer musica em reproducao, toca SFX e salva configuracoes */
    mp_stop();
    mp_sync_to_app(st);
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
    int is_ra_core = ra_menu_mode || (strncmp(core_spec, "standalone:", 11) != 0 &&
                                      strncmp(core_spec, "native:", 7) != 0);

    char hc_arg[4];
    char ad_arg[4];
    snprintf(hc_arg, sizeof(hc_arg), "%d", st->cfg.ra_mode ? 1 : 0);
    snprintf(ad_arg, sizeof(ad_arg), "%d", ra_menu_mode ? 0 : (p->analog_dpad ? 1 : 0));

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
            (char *)sys_arg,
            (char *)core_spec,
            ra_menu_mode ? (char *)"" : st->launch_rom_path,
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
        int shader_on = ra_menu_mode ? 0 : 1;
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
    st.sel[CAT_JOGOS] = 0; /* Game Boy (topo da lista ordenada) */
    st.prev_cat = CAT_JOGOS;
    st.cat_trans = 1.0f;

    build_background();

    /* Modos offline de preview visual */
    if (argc >= 3 && (strcmp(argv[1], "--test-render") == 0 ||
                      strcmp(argv[1], "--test-render-sys") == 0 ||
                      strcmp(argv[1], "--test-render-roms") == 0 ||
                      strcmp(argv[1], "--test-render-diag") == 0 ||
                      strcmp(argv[1], "--test-render-wifi") == 0 ||
                      strcmp(argv[1], "--test-render-ota") == 0 ||
                      strcmp(argv[1], "--test-render-osk") == 0 ||
                      strcmp(argv[1], "--test-render-music") == 0 ||
                      strcmp(argv[1], "--test-render-music-paused") == 0 ||
                      strcmp(argv[1], "--test-render-music-list") == 0 ||
                      strcmp(argv[1], "--test-render-ra") == 0 ||
                      strcmp(argv[1], "--test-render-ra-logged") == 0 ||
                      strcmp(argv[1], "--test-render-scraper") == 0 ||
                      strcmp(argv[1], "--test-render-scraper-plats") == 0 ||
                      strcmp(argv[1], "--test-render-context") == 0 ||
                      strcmp(argv[1], "--test-render-scraper-results") == 0 ||
                      strcmp(argv[1], "--test-render-scraper-images") == 0)) {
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
            st.sel[CAT_SISTEMA] = 2; /* Scraper (SteamGridDB) */
            st.scroll[CAT_SISTEMA] = 0;
            st.scraper_has_key = 1;
            copy_str(st.scraper_key_hint, sizeof(st.scraper_key_hint), "****9A4F");
        } else if (strcmp(argv[1], "--test-render-scraper") == 0) {
            st.cat = CAT_SISTEMA;
            st.view = VIEW_SCRAPER;
            st.scraper_has_key = 1;
            copy_str(st.scraper_key_hint, sizeof(st.scraper_key_hint), "****9A4F");
            copy_str(st.scraper_state, sizeof(st.scraper_state), "BATCH");
            copy_str(st.scraper_msg, sizeof(st.scraper_msg), "Chrono Trigger (Super Nintendo)");
            st.scraper_progress = 62;
            st.scraper_done = 31;
            st.scraper_total = 50;
            st.scraper_saved = 29;
            st.cfg.scraper_plat_mask = 0x0017F; /* 8 consoles marcados */
            st.scraper_sel = 2;
        } else if (strcmp(argv[1], "--test-render-scraper-plats") == 0) {
            st.cat = CAT_SISTEMA;
            st.view = VIEW_SCRAPER_PLATS;
            st.cfg.scraper_plat_mask = 0x0037D;
            st.scraper_plats_sel = 5; /* Super Nintendo */
            st.scraper_plats_scroll = 0;
        } else if (strcmp(argv[1], "--test-render-context") == 0) {
            st.cat = CAT_JOGOS;
            int psx_idx = 0;
            for (int i = 0; i < PLATFORM_COUNT; i++) {
                if (strcmp(g_platforms[i].dir, "psx") == 0) { psx_idx = i; break; }
            }
            st.sel[CAT_JOGOS] = psx_idx;
            st.view = VIEW_ROMS;
            st.rom_count = 4;
            copy_str(st.rom_files[0].name, MAX_NAME, "Classicos");
            clean_rom_display_name(st.rom_files[0].name, 1, st.rom_files[0].display, MAX_NAME);
            st.rom_files[0].is_dir = 1;
            copy_str(st.rom_files[1].name, MAX_NAME, "Castlevania - Symphony of the Night (USA) (v1.2).chd");
            clean_rom_display_name(st.rom_files[1].name, 0, st.rom_files[1].display, MAX_NAME);
            copy_str(st.rom_files[2].name, MAX_NAME, "Final Fantasy VII (USA) [Disc 1].m3u");
            clean_rom_display_name(st.rom_files[2].name, 0, st.rom_files[2].display, MAX_NAME);
            copy_str(st.rom_files[3].name, MAX_NAME, "Metal Gear Solid (USA) (Rev 1) [!].zip");
            clean_rom_display_name(st.rom_files[3].name, 0, st.rom_files[3].display, MAX_NAME);
            st.rom_sel = 1;
            st.scraper_has_key = 1;
            st.ctx_return_view = VIEW_ROMS;
            st.ctx_is_rom = 1;
            st.ctx_plat_idx = psx_idx;
            st.ctx_rom_idx = 1;
            st.ctx_sel = 0;
            st.view = VIEW_CONTEXT;
        } else if (strcmp(argv[1], "--test-render-scraper-results") == 0) {
            st.cat = CAT_JOGOS;
            st.view = VIEW_SCRAPER_RESULTS;
            st.sgdb_is_rom = 1;
            copy_str(st.sgdb_query, sizeof(st.sgdb_query), "Castlevania Symphony of the Night");
            st.sgdb_res_count = 4;
            st.sgdb_res[0] = (sgdb_res_t){ 34512, 1, "1997", "Castlevania: Symphony of the Night" };
            st.sgdb_res[1] = (sgdb_res_t){ 52180, 1, "2018", "Castlevania Requiem: Symphony of the Night" };
            st.sgdb_res[2] = (sgdb_res_t){ 48911, 0, "2007", "Castlevania: The Dracula X Chronicles" };
            st.sgdb_res[3] = (sgdb_res_t){ 61204, 0, "1998", "Akumajou Dracula X: Gekka no Yasoukyoku" };
            st.sgdb_res_sel = 0;
        } else if (strcmp(argv[1], "--test-render-scraper-images") == 0) {
            st.cat = CAT_JOGOS;
            st.view = VIEW_SCRAPER_IMAGES;
            st.sgdb_img_game_id = 34512;
            copy_str(st.sgdb_img_game_name, sizeof(st.sgdb_img_game_name), "Castlevania: Symphony of the Night");
            st.sgdb_img_kind = 0;
            st.sgdb_img_count = 10;
            static const char *mock_styles[8] = {
                "alternate", "blurred", "material", "no_logo",
                "alternate", "white_logo", "material", "alternate"
            };
            static const int mock_w[8] = { 600, 600, 600, 600, 920, 600, 600, 600 };
            static const int mock_h[8] = { 900, 900, 900, 900, 430, 900, 900, 900 };
            for (int i = 0; i < 8; i++) {
                st.sgdb_imgs[i].id = 90001 + i;
                st.sgdb_imgs[i].w = mock_w[i];
                st.sgdb_imgs[i].h = mock_h[i];
                copy_str(st.sgdb_imgs[i].style, sizeof(st.sgdb_imgs[i].style), mock_styles[i]);
                copy_str(st.sgdb_imgs[i].mime, sizeof(st.sgdb_imgs[i].mime), "image/png");
            }
            st.sgdb_imgs[8].id = 90009; st.sgdb_imgs[8].w = 600; st.sgdb_imgs[8].h = 900;
            copy_str(st.sgdb_imgs[8].style, sizeof(st.sgdb_imgs[8].style), "alternate");
            st.sgdb_imgs[9].id = 90010; st.sgdb_imgs[9].w = 600; st.sgdb_imgs[9].h = 900;
            copy_str(st.sgdb_imgs[9].style, sizeof(st.sgdb_imgs[9].style), "no_logo");
            st.sgdb_img_sel = 1;
            st.sgdb_img_row_scroll = 0;
        } else if (strcmp(argv[1], "--test-render-music-list") == 0) {
            st.cat = CAT_MUSICA;
            st.view = VIEW_XMB;
            st.sel[CAT_MUSICA] = 0;
        } else if (strcmp(argv[1], "--test-render-music") == 0 ||
                   strcmp(argv[1], "--test-render-music-paused") == 0) {
            st.cat = CAT_MUSICA;
            st.view = VIEW_MUSIC_PLAYER;
            copy_str(st.music_subpath, sizeof(st.music_subpath), "Synthwave");
            copy_str(st.mp_folder, sizeof(st.mp_folder), "Synthwave Collective");
            copy_str(st.mp_title, sizeof(st.mp_title), "Neon Horizon");
            copy_str(st.mp_codec, sizeof(st.mp_codec), "FLAC");
            st.mp_rate = 96000;
            st.mp_bits = 24;
            st.mp_dur_sec = 298;
            st.mp_elapsed_sec = 134;
            st.mp_playing = 1;
            st.mp_paused = (strcmp(argv[1], "--test-render-music-paused") == 0) ? 1 : 0;
            st.mp_track_idx = 1;
            st.mp_track_count = 12;
        } else if (strcmp(argv[1], "--test-render-ra") == 0) {
            st.cat = CAT_CONQUISTAS;
            st.ra_logged = 0;
            copy_str(st.ra_pending_user, sizeof(st.ra_pending_user), "banzaibill7");
            copy_str(st.ra_msg, sizeof(st.ra_msg), "Insira usuário e senha para conectar");
            st.sel[CAT_CONQUISTAS] = 0;
        } else if (strcmp(argv[1], "--test-render-ra-logged") == 0) {
            st.cat = CAT_CONQUISTAS;
            st.ra_logged = 1;
            copy_str(st.ra_user, sizeof(st.ra_user), "banzaibill7");
            copy_str(st.ra_score, sizeof(st.ra_score), "14250");
            copy_str(st.ra_soft_score, sizeof(st.ra_soft_score), "3840");
            copy_str(st.ra_msg, sizeof(st.ra_msg), "Perfil sincronizado");
            st.sel[CAT_CONQUISTAS] = 0;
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
            copy_str(st.ota_latest, sizeof(st.ota_latest), "0.6");
            copy_str(st.ota_asset, sizeof(st.ota_asset), "ultraos-0.6-sd-p1.zip");
            copy_str(st.ota_msg, sizeof(st.ota_msg), "Nova versão disponível: 0.6");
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
            int psx_idx = 0;
            for (int i = 0; i < PLATFORM_COUNT; i++) {
                if (strcmp(g_platforms[i].dir, "psx") == 0) { psx_idx = i; break; }
            }
            st.sel[CAT_JOGOS] = psx_idx; /* PlayStation (com core trocavel) */
            st.view = VIEW_ROMS;
            st.rom_count = 4;
            copy_str(st.rom_files[0].name, MAX_NAME, "Classicos");
            clean_rom_display_name(st.rom_files[0].name, 1, st.rom_files[0].display, MAX_NAME);
            st.rom_files[0].is_dir = 1;
            copy_str(st.rom_files[1].name, MAX_NAME, "Castlevania - Symphony of the Night (USA) (v1.2).chd");
            clean_rom_display_name(st.rom_files[1].name, 0, st.rom_files[1].display, MAX_NAME);
            copy_str(st.rom_files[2].name, MAX_NAME, "Final Fantasy VII (USA) [Disc 1].m3u");
            clean_rom_display_name(st.rom_files[2].name, 0, st.rom_files[2].display, MAX_NAME);
            copy_str(st.rom_files[3].name, MAX_NAME, "Metal Gear Solid (USA) (Rev 1) [!].zip");
            clean_rom_display_name(st.rom_files[3].name, 0, st.rom_files[3].display, MAX_NAME);
            copy_str(st.favs[0], sizeof(st.favs[0]), "psx/Castlevania - Symphony of the Night (USA) (v1.2).chd");
            st.fav_count = 1;
            st.rom_sel = 1;
        } else if (strcmp(argv[1], "--test-render-diag") == 0) {
            st.view = VIEW_DIAG;
            copy_str(st.last_launch, sizeof(st.last_launch), "OK (cod 0) · Sonic Adventure.chd");
        } else {
            st.cat = CAT_JOGOS;
            st.sel[CAT_JOGOS] = 2; /* Game Boy Advance (mostra nova ordem portateis -> mesa) */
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
        } else if (st.bg_kind == BG_SCRAPER_BATCH && cur - last_ota_poll >= 0.4) {
            refresh_scraper_status(&st);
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

        if (do_reboot || do_poweroff) {
            if (ota_busy) {
                do_reboot = 0;
                do_poweroff = 0;
                show_toast(&st, "Aguarde a conclusão da atualização OTA", 2.2);
            } else {
                break;
            }
        }

        if (st.pending_launch) {
            int launch_kind = st.pending_launch;
            st.pending_launch = 0;
            int lrc = run_game_session(&st, launch_kind == 2, &tty_fd, &fb_fd, &fb, &fb_size, &vi, &fi,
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

        mp_sync_to_app(&st);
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

    mp_stop();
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
