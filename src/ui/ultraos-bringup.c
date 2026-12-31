/*
 * UltraOS a0.1 - Tactile Anodized Hi-Fi Bring-up UI (GKD 350H Ultra / RK3576S)
 *
 * Zero dependencias externas alem de libc + libm.
 *   - Host smoke test: ultraos-bringup --test-render out/bringup-preview.ppm
 *   - No aparelho:     desenha direto em /dev/fb0 (rotacao 270 graus automatica
 *                      quando xres < yres) e le botoes em /dev/input/event0..3.
 *
 * Atalhos reais no aparelho:
 *   - MENU + VOL+ / VOL-   : ajusta brilho (/sys/class/backlight/backlight)
 *   - Segurar SEL+STA (1s) : reinicia limpo (sync + reboot)
 *   - Segurar POWER (2s)   : desliga limpo (sync + power off)
 */

#define _DEFAULT_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <linux/reboot.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <time.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define LW 1600
#define LH 1440

#define RGB(r, g, b) (0xFF000000u | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

/* Fonte bitmap 8x8 ASCII (0x20..0x7E) - compacta e legivel em escala inteira */
static const uint8_t FONT8X8[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* ' ' */
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, /* '!' */
    {0x6C,0x6C,0x24,0x00,0x00,0x00,0x00,0x00}, /* '"' */
    {0x6C,0x6C,0xFE,0x6C,0xFE,0x6C,0x6C,0x00}, /* '#' */
    {0x18,0x3E,0x60,0x3C,0x06,0x7C,0x18,0x00}, /* '$' */
    {0x00,0xC6,0xCC,0x18,0x30,0x66,0xC6,0x00}, /* '%' */
    {0x38,0x6C,0x38,0x76,0xDC,0xCC,0x76,0x00}, /* '&' */
    {0x18,0x18,0x30,0x00,0x00,0x00,0x00,0x00}, /* ''' */
    {0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00}, /* '(' */
    {0x30,0x18,0x0C,0x0C,0x0C,0x18,0x30,0x00}, /* ')' */
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, /* '*' */
    {0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00}, /* '+' */
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30}, /* ',' */
    {0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00}, /* '-' */
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}, /* '.' */
    {0x06,0x0C,0x18,0x30,0x60,0xC0,0x80,0x00}, /* '/' */
    {0x7C,0xCE,0xDE,0xF6,0xE6,0xC6,0x7C,0x00}, /* '0' */
    {0x18,0x38,0x18,0x18,0x18,0x18,0x7E,0x00}, /* '1' */
    {0x3C,0x66,0x06,0x0C,0x18,0x30,0x7E,0x00}, /* '2' */
    {0x3C,0x66,0x06,0x1C,0x06,0x66,0x3C,0x00}, /* '3' */
    {0x0C,0x1C,0x3C,0x6C,0x7E,0x0C,0x0C,0x00}, /* '4' */
    {0x7E,0x60,0x7C,0x06,0x06,0x66,0x3C,0x00}, /* '5' */
    {0x1C,0x30,0x60,0x7C,0x66,0x66,0x3C,0x00}, /* '6' */
    {0x7E,0x06,0x0C,0x18,0x30,0x30,0x30,0x00}, /* '7' */
    {0x3C,0x66,0x66,0x3C,0x66,0x66,0x3C,0x00}, /* '8' */
    {0x3C,0x66,0x66,0x3E,0x06,0x0C,0x38,0x00}, /* '9' */
    {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x00}, /* ':' */
    {0x00,0x18,0x18,0x00,0x00,0x18,0x18,0x30}, /* ';' */
    {0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x00}, /* '<' */
    {0x00,0x00,0x7E,0x00,0x7E,0x00,0x00,0x00}, /* '=' */
    {0x30,0x18,0x0C,0x06,0x0C,0x18,0x30,0x00}, /* '>' */
    {0x3C,0x66,0x06,0x0C,0x18,0x00,0x18,0x00}, /* '?' */
    {0x3C,0x66,0x6E,0x6A,0x6E,0x60,0x3C,0x00}, /* '@' */
    {0x18,0x3C,0x66,0x66,0x7E,0x66,0x66,0x00}, /* 'A' */
    {0x7C,0x66,0x66,0x7C,0x66,0x66,0x7C,0x00}, /* 'B' */
    {0x3C,0x66,0x60,0x60,0x60,0x66,0x3C,0x00}, /* 'C' */
    {0x78,0x6C,0x66,0x66,0x66,0x6C,0x78,0x00}, /* 'D' */
    {0x7E,0x60,0x60,0x7C,0x60,0x60,0x7E,0x00}, /* 'E' */
    {0x7E,0x60,0x60,0x7C,0x60,0x60,0x60,0x00}, /* 'F' */
    {0x3C,0x66,0x60,0x6E,0x66,0x66,0x3E,0x00}, /* 'G' */
    {0x66,0x66,0x66,0x7E,0x66,0x66,0x66,0x00}, /* 'H' */
    {0x3C,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, /* 'I' */
    {0x1E,0x0C,0x0C,0x0C,0x0C,0x6C,0x38,0x00}, /* 'J' */
    {0x66,0x6C,0x78,0x70,0x78,0x6C,0x66,0x00}, /* 'K' */
    {0x60,0x60,0x60,0x60,0x60,0x60,0x7E,0x00}, /* 'L' */
    {0xC6,0xEE,0xFE,0xD6,0xC6,0xC6,0xC6,0x00}, /* 'M' */
    {0x66,0x76,0x7E,0x7E,0x6E,0x66,0x66,0x00}, /* 'N' */
    {0x3C,0x66,0x66,0x66,0x66,0x66,0x3C,0x00}, /* 'O' */
    {0x7C,0x66,0x66,0x7C,0x60,0x60,0x60,0x00}, /* 'P' */
    {0x3C,0x66,0x66,0x66,0x6E,0x3C,0x06,0x00}, /* 'Q' */
    {0x7C,0x66,0x66,0x7C,0x6C,0x66,0x66,0x00}, /* 'R' */
    {0x3C,0x66,0x60,0x3C,0x06,0x66,0x3C,0x00}, /* 'S' */
    {0x7E,0x18,0x18,0x18,0x18,0x18,0x18,0x00}, /* 'T' */
    {0x66,0x66,0x66,0x66,0x66,0x66,0x3C,0x00}, /* 'U' */
    {0x66,0x66,0x66,0x66,0x66,0x3C,0x18,0x00}, /* 'V' */
    {0xC6,0xC6,0xC6,0xD6,0xFE,0xEE,0xC6,0x00}, /* 'W' */
    {0x66,0x66,0x3C,0x18,0x3C,0x66,0x66,0x00}, /* 'X' */
    {0x66,0x66,0x66,0x3C,0x18,0x18,0x18,0x00}, /* 'Y' */
    {0x7E,0x06,0x0C,0x18,0x30,0x60,0x7E,0x00}, /* 'Z' */
    {0x3C,0x30,0x30,0x30,0x30,0x30,0x3C,0x00}, /* '[' */
    {0xC0,0x60,0x30,0x18,0x0C,0x06,0x02,0x00}, /* '\' */
    {0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00}, /* ']' */
    {0x10,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00}, /* '^' */
    {0x00,0x00,0x00,0x00,0x00,0x00,0xFE,0x00}, /* '_' */
    {0x30,0x18,0x0C,0x00,0x00,0x00,0x00,0x00}, /* '`' */
    {0x00,0x00,0x3C,0x06,0x3E,0x66,0x3E,0x00}, /* 'a' */
    {0x60,0x60,0x7C,0x66,0x66,0x66,0x7C,0x00}, /* 'b' */
    {0x00,0x00,0x3C,0x66,0x60,0x66,0x3C,0x00}, /* 'c' */
    {0x06,0x06,0x3E,0x66,0x66,0x66,0x3E,0x00}, /* 'd' */
    {0x00,0x00,0x3C,0x66,0x7E,0x60,0x3C,0x00}, /* 'e' */
    {0x1C,0x30,0x7C,0x30,0x30,0x30,0x30,0x00}, /* 'f' */
    {0x00,0x00,0x3E,0x66,0x66,0x3E,0x06,0x3C}, /* 'g' */
    {0x60,0x60,0x7C,0x66,0x66,0x66,0x66,0x00}, /* 'h' */
    {0x18,0x00,0x38,0x18,0x18,0x18,0x3C,0x00}, /* 'i' */
    {0x0C,0x00,0x1C,0x0C,0x0C,0x6C,0x38,0x00}, /* 'j' */
    {0x60,0x60,0x66,0x6C,0x78,0x6C,0x66,0x00}, /* 'k' */
    {0x38,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, /* 'l' */
    {0x00,0x00,0xEC,0xFE,0xD6,0xD6,0xC6,0x00}, /* 'm' */
    {0x00,0x00,0x7C,0x66,0x66,0x66,0x66,0x00}, /* 'n' */
    {0x00,0x00,0x3C,0x66,0x66,0x66,0x3C,0x00}, /* 'o' */
    {0x00,0x00,0x7C,0x66,0x66,0x7C,0x60,0x60}, /* 'p' */
    {0x00,0x00,0x3E,0x66,0x66,0x3E,0x06,0x06}, /* 'q' */
    {0x00,0x00,0x7C,0x66,0x60,0x60,0x60,0x00}, /* 'r' */
    {0x00,0x00,0x3E,0x60,0x3C,0x06,0x7C,0x00}, /* 's' */
    {0x30,0x30,0x7C,0x30,0x30,0x30,0x1C,0x00}, /* 't' */
    {0x00,0x00,0x66,0x66,0x66,0x66,0x3E,0x00}, /* 'u' */
    {0x00,0x00,0x66,0x66,0x66,0x3C,0x18,0x00}, /* 'v' */
    {0x00,0x00,0xC6,0xD6,0xD6,0xFE,0x6C,0x00}, /* 'w' */
    {0x00,0x00,0x66,0x3C,0x18,0x3C,0x66,0x00}, /* 'x' */
    {0x00,0x00,0x66,0x66,0x66,0x3E,0x06,0x3C}, /* 'y' */
    {0x00,0x00,0x7E,0x0C,0x18,0x30,0x7E,0x00}, /* 'z' */
    {0x0E,0x18,0x18,0x70,0x18,0x18,0x0E,0x00}, /* '{' */
    {0x18,0x18,0x18,0x18,0x18,0x18,0x18,0x00}, /* '|' */
    {0x70,0x18,0x18,0x0E,0x18,0x18,0x70,0x00}, /* '}' */
    {0x76,0xDC,0x00,0x00,0x00,0x00,0x00,0x00}  /* '~' */
};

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
    int buttons[B_COUNT];
    int stick_x; /* -900..899 */
    int stick_y;
    int temp_mc; /* miligraus C (thermal_zone0) */
    int bat_pct;
    char bat_status[24];
    char emmc_wr[32];
    char stock_status[24];
    char data_fs[48];
    int backlight;
    int max_backlight;
    double hold_sel_sta;
    double hold_pwr;
} app_state_t;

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

static int write_int_file(const char *path, int val) {
    int fd = open(path, O_WRONLY);
    if (fd < 0) return -1;
    char buf[32];
    int len = snprintf(buf, sizeof(buf), "%d\n", val);
    ssize_t w = write(fd, buf, (size_t)len);
    close(fd);
    return (w == len) ? 0 : -1;
}

static void copy_str(char *dst, size_t dst_sz, const char *src) {
    if (dst_sz == 0) return;
    size_t n = strnlen(src, dst_sz - 1);
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void refresh_telemetry(app_state_t *st, int offline_mock) {
    if (offline_mock) {
        st->temp_mc = 49900;
        st->bat_pct = 88;
        copy_str(st->bat_status, sizeof(st->bat_status), "Discharging");
        copy_str(st->emmc_wr, sizeof(st->emmc_wr), "0");
        copy_str(st->stock_status, sizeof(st->stock_status), "RO MOUNTED");
        copy_str(st->data_fs, sizeof(st->data_fs), "exfat (/dev/mmcblk1p2)");
        st->backlight = 191;
        st->max_backlight = 255;
        return;
    }

    char buf[256];
    /* Quirk confirmado: usar thermal_zone0 (soc-thermal em miligraus C).
     * NAO usar thermal_zone7 (battery = 314100, escala 10x maior). */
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
        /* Campo 7 (1-indexed) = setores escritos */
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
    if (access("/stock/etc/os-release", R_OK) == 0) {
        copy_str(st->stock_status, sizeof(st->stock_status), "RO MOUNTED");
    } else {
        copy_str(st->stock_status, sizeof(st->stock_status), "ABSENT");
    }
    if (read_text_file("/sys/class/backlight/backlight/max_brightness", buf, sizeof(buf)) == 0) {
        int m = atoi(buf);
        if (m > 0) st->max_backlight = m;
    }
    if (read_text_file("/sys/class/backlight/backlight/brightness", buf, sizeof(buf)) == 0) {
        st->backlight = atoi(buf);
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
}

static inline uint32_t blend_px(uint32_t dst, uint8_t r, uint8_t g, uint8_t b, int alpha) {
    if (alpha <= 0) return dst;
    if (alpha >= 255) return RGB(r, g, b);
    uint32_t inv = (uint32_t)(255 - alpha);
    uint32_t dr = (dst >> 16) & 0xFFu;
    uint32_t dg = (dst >> 8) & 0xFFu;
    uint32_t db = dst & 0xFFu;
    uint32_t rr = (dr * inv + (uint32_t)r * (uint32_t)alpha) / 255u;
    uint32_t rg = (dg * inv + (uint32_t)g * (uint32_t)alpha) / 255u;
    uint32_t rb = (db * inv + (uint32_t)b * (uint32_t)alpha) / 255u;
    return RGB(rr, rg, rb);
}

static void fill_rect(uint32_t *dst, int x, int y, int w, int h, uint32_t col) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LW) w = LW - x;
    if (y + h > LH) h = LH - y;
    if (w <= 0 || h <= 0) return;
    for (int j = y; j < y + h; j++) {
        uint32_t *row = dst + j * LW + x;
        for (int i = 0; i < w; i++) row[i] = col;
    }
}

static void fill_rect_alpha(uint32_t *dst, int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, int alpha) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LW) w = LW - x;
    if (y + h > LH) h = LH - y;
    if (w <= 0 || h <= 0) return;
    for (int j = y; j < y + h; j++) {
        uint32_t *row = dst + j * LW + x;
        for (int i = 0; i < w; i++) row[i] = blend_px(row[i], r, g, b, alpha);
    }
}

static void draw_rect_border(uint32_t *dst, int x, int y, int w, int h, int t, uint32_t col) {
    fill_rect(dst, x, y, w, t, col);
    fill_rect(dst, x, y + h - t, w, t, col);
    fill_rect(dst, x, y, t, h, col);
    fill_rect(dst, x + w - t, y, t, h, col);
}

static void draw_circle(uint32_t *dst, int cx, int cy, int rad, uint32_t col) {
    int r2 = rad * rad;
    for (int dy = -rad; dy <= rad; dy++) {
        int py = cy + dy;
        if (py < 0 || py >= LH) continue;
        for (int dx = -rad; dx <= rad; dx++) {
            int px = cx + dx;
            if (px < 0 || px >= LW) continue;
            if (dx * dx + dy * dy <= r2) {
                dst[py * LW + px] = col;
            }
        }
    }
}

static void draw_panel(uint32_t *dst, int x, int y, int w, int h, uint32_t bg, int bg_alpha) {
    uint8_t br = (uint8_t)((bg >> 16) & 0xFF);
    uint8_t bgc = (uint8_t)((bg >> 8) & 0xFF);
    uint8_t bb = (uint8_t)(bg & 0xFF);
    fill_rect_alpha(dst, x, y, w, h, br, bgc, bb, bg_alpha);
    /* Chanfro industrial anodizado */
    fill_rect(dst, x, y, w, 2, RGB(70, 78, 92));
    fill_rect(dst, x, y + h - 2, w, 2, RGB(12, 14, 18));
    fill_rect(dst, x, y, 2, h, RGB(58, 65, 76));
    fill_rect(dst, x + w - 2, y, 2, h, RGB(18, 21, 27));
}

static void draw_char(uint32_t *dst, int x, int y, char c, int scale, uint32_t col) {
    if (c < 32 || c > 126) c = '?';
    const uint8_t *glyph = FONT8X8[c - 32];
    for (int row = 0; row < 8; row++) {
        uint8_t bits = glyph[row];
        for (int col_i = 0; col_i < 8; col_i++) {
            if (bits & (0x80u >> col_i)) {
                fill_rect(dst, x + col_i * scale, y + row * scale, scale, scale, col);
            }
        }
    }
}

static void draw_text(uint32_t *dst, int x, int y, const char *s, int scale, uint32_t col) {
    int cx = x;
    while (*s) {
        draw_char(dst, cx, y, *s, scale, col);
        cx += 8 * scale + (scale > 1 ? scale / 2 : 1);
        s++;
    }
}

static int text_width(const char *s, int scale) {
    int len = (int)strlen(s);
    if (len == 0) return 0;
    int adv = 8 * scale + (scale > 1 ? scale / 2 : 1);
    return len * adv - (scale > 1 ? scale / 2 : 1);
}

static void draw_text_centered(uint32_t *dst, int x, int y, int w, int h, const char *s, int scale, uint32_t col) {
    int tw = text_width(s, scale);
    int th = 8 * scale;
    draw_text(dst, x + (w - tw) / 2, y + (h - th) / 2, s, scale, col);
}

static void build_background(void) {
    for (int y = 0; y < LH; y++) {
        double ty = (double)y / (double)(LH - 1);
        /* Grafite anodizado fosco #1b1f26 -> #14171c -> #0d0f13 */
        int base_r = (int)(27.0 - ty * 14.0);
        int base_g = (int)(31.0 - ty * 16.0);
        int base_b = (int)(38.0 - ty * 19.0);
        /* Microtextura horizontal escovada discreta */
        int grain = ((y * 37) % 5 == 0) ? 2 : (((y * 17) % 7 == 0) ? -2 : 0);
        int r = base_r + grain;
        int g = base_g + grain;
        int b = base_b + grain;
        if (r < 0) r = 0;
        if (g < 0) g = 0;
        if (b < 0) b = 0;
        uint32_t col = RGB(r, g, b);
        uint32_t *row = g_bg + y * LW;
        for (int x = 0; x < LW; x++) {
            row[x] = col;
        }
    }
}

/* 2 ondas assincronas estilo PSP coloridas e limpas (#4adede + #ff9f43->#9b6bff) */
static void draw_psp_waves(uint32_t *dst, double t) {
    for (int x = 0; x < LW; x++) {
        double nx = (double)x / (double)LW;

        /* Onda 1: Ciano/agua (#4adede) */
        double y1c = LH * 0.56
            + sin(nx * 2.0 * M_PI * 1.08 + t * 0.65 + 0.4) * 102.0
            + sin(nx * 2.0 * M_PI * 2.15 - t * 0.38 + 0.9) * 28.0;
        double th1 = 128.0 + sin(nx * 2.0 * M_PI * 1.40 + t * 0.45) * 42.0;
        int y1_top = (int)(y1c - th1 * 0.5);
        int y1_bot = (int)(y1c + th1 * 0.5);
        if (y1_top < 160) y1_top = 160;
        if (y1_bot >= LH - 90) y1_bot = LH - 91;
        for (int y = y1_top; y <= y1_bot; y++) {
            double u = (double)(y - (y1c - th1 * 0.5)) / th1;
            int alpha = (int)((1.0 - fabs(u - 0.18) * 1.15) * 46.0);
            if (u < 0.035) alpha = 155;
            else if (u < 0.065) alpha = 85;
            if (alpha > 0) {
                dst[y * LW + x] = blend_px(dst[y * LW + x], 74, 222, 222, alpha);
            }
        }

        /* Onda 2: Degrade ambar (#ff9f43) -> violeta (#9b6bff) */
        double y2c = LH * 0.62
            + sin(nx * 2.0 * M_PI * 0.92 - t * 0.51 + 2.3) * 94.0
            + sin(nx * 2.0 * M_PI * 1.80 + t * 0.72 + 1.5) * 30.0;
        double th2 = 114.0 + sin(nx * 2.0 * M_PI * 1.18 - t * 0.36 + 1.2) * 38.0;
        uint8_t wr = (uint8_t)(255.0 * (1.0 - nx) + 155.0 * nx);
        uint8_t wg = (uint8_t)(159.0 * (1.0 - nx) + 107.0 * nx);
        uint8_t wb = (uint8_t)(67.0 * (1.0 - nx) + 255.0 * nx);
        int y2_top = (int)(y2c - th2 * 0.5);
        int y2_bot = (int)(y2c + th2 * 0.5);
        if (y2_top < 160) y2_top = 160;
        if (y2_bot >= LH - 90) y2_bot = LH - 91;
        for (int y = y2_top; y <= y2_bot; y++) {
            double u = (double)(y - (y2c - th2 * 0.5)) / th2;
            int alpha = (int)((1.0 - fabs(u - 0.16) * 1.2) * 44.0);
            if (u < 0.036) alpha = 150;
            else if (u < 0.068) alpha = 82;
            if (alpha > 0) {
                dst[y * LW + x] = blend_px(dst[y * LW + x], wr, wg, wb, alpha);
            }
        }
    }
}

static void draw_header(uint32_t *dst, const app_state_t *st) {
    /* Faixa superior de 4 modulos estilo deck Hi-Fi */
    fill_rect(dst, 0, 0, LW, 148, RGB(22, 26, 32));
    fill_rect(dst, 0, 148, LW, 3, RGB(44, 50, 60));

    /* Bloco 1: Placa metalica ULTRAOS a0.1 */
    draw_panel(dst, 24, 20, 410, 108, RGB(44, 50, 58), 255);
    fill_rect(dst, 36, 32, 386, 84, RGB(88, 96, 108));
    draw_rect_border(dst, 36, 32, 386, 84, 3, RGB(34, 39, 46));
    draw_circle(dst, 52, 48, 5, RGB(32, 36, 42));
    draw_circle(dst, 406, 48, 5, RGB(32, 36, 42));
    draw_circle(dst, 52, 100, 5, RGB(32, 36, 42));
    draw_circle(dst, 406, 100, 5, RGB(32, 36, 42));
    draw_text_centered(dst, 46, 36, 366, 48, "ULTRAOS", 4, RGB(20, 24, 30));
    draw_text_centered(dst, 46, 82, 366, 26, "ALPHA a0.1", 2, RGB(28, 34, 42));

    /* Bloco 2: Barra espectral LED de 8 segmentos */
    draw_panel(dst, 454, 20, 320, 108, RGB(22, 26, 32), 255);
    fill_rect(dst, 474, 46, 280, 56, RGB(9, 12, 16));
    draw_rect_border(dst, 474, 46, 280, 56, 2, RGB(60, 68, 80));
    const uint32_t spec[8] = {
        RGB(126, 249, 255), RGB(56, 189, 248), RGB(52, 211, 153), RGB(163, 230, 53),
        RGB(250, 204, 21),  RGB(251, 146, 60), RGB(244, 114, 182), RGB(167, 139, 250)
    };
    for (int i = 0; i < 8; i++) {
        fill_rect(dst, 484 + i * 33, 56, 27, 36, spec[i]);
    }

    /* Bloco 3: Visor OLED termico (thermal_zone0) */
    draw_panel(dst, 794, 20, 310, 108, RGB(22, 26, 32), 255);
    fill_rect(dst, 814, 38, 270, 72, RGB(7, 12, 15));
    draw_rect_border(dst, 814, 38, 270, 72, 2, RGB(64, 78, 86));
    char tbuf[32];
    double tc = (double)st->temp_mc / 1000.0;
    snprintf(tbuf, sizeof(tbuf), "%.1f C", tc);
    draw_text_centered(dst, 814, 42, 270, 44, tbuf, 4, RGB(110, 247, 178));
    draw_text_centered(dst, 814, 86, 270, 18, "SOC THERMAL", 2, RGB(96, 140, 128));

    /* Bloco 4: Bateria + Status */
    draw_panel(dst, 1124, 20, 452, 108, RGB(22, 26, 32), 255);
    fill_rect(dst, 1144, 38, 412, 72, RGB(10, 13, 17));
    draw_rect_border(dst, 1144, 38, 412, 72, 2, RGB(58, 66, 78));
    /* Barras Wi-Fi */
    for (int i = 0; i < 4; i++) {
        int bh = 12 + i * 8;
        fill_rect(dst, 1168 + i * 14, 88 - bh, 9, bh, RGB(110, 247, 178));
    }
    /* Icone bateria */
    draw_rect_border(dst, 1244, 54, 72, 36, 3, RGB(110, 247, 178));
    fill_rect(dst, 1316, 64, 7, 16, RGB(110, 247, 178));
    int bars = st->bat_pct / 25;
    if (bars < 0) bars = 0;
    if (bars > 4) bars = 4;
    for (int i = 0; i < 4; i++) {
        uint32_t bc = (i < bars) ? RGB(110, 247, 178) : RGB(36, 48, 44);
        fill_rect(dst, 1251 + i * 15, 61, 11, 22, bc);
    }
    char bbuf[32];
    snprintf(bbuf, sizeof(bbuf), "%d%%", st->bat_pct);
    draw_text(dst, 1344, 56, bbuf, 4, RGB(110, 247, 178));
    draw_text(dst, 1456, 64, (strcmp(st->bat_status, "Charging") == 0) ? "CHG" : "BAT", 2, RGB(255, 159, 67));
}

static void draw_btn_chip(uint32_t *dst, int x, int y, int w, int h, const char *label, int active) {
    if (active) {
        fill_rect(dst, x, y, w, h, RGB(74, 222, 222));
        draw_rect_border(dst, x, y, w, h, 3, RGB(255, 159, 67));
        draw_text_centered(dst, x, y, w, h, label, 2, RGB(12, 16, 20));
    } else {
        fill_rect(dst, x, y, w, h, RGB(22, 26, 33));
        draw_rect_border(dst, x, y, w, h, 2, RGB(74, 84, 98));
        draw_text_centered(dst, x, y, w, h, label, 2, RGB(205, 214, 226));
    }
}

static void draw_kv(uint32_t *dst, int x, int y, int w, const char *k, const char *v, uint32_t vcol) {
    fill_rect_alpha(dst, x, y, w, 68, 8, 12, 16, 190);
    fill_rect(dst, x, y, 4, 68, RGB(74, 222, 222));
    draw_text(dst, x + 22, y + 12, k, 2, RGB(150, 164, 182));
    draw_text(dst, x + 22, y + 36, v, 3, vcol);
}

static void render_frame(const app_state_t *st, double t) {
    memcpy(g_canvas, g_bg, sizeof(g_bg));
    draw_psp_waves(g_canvas, t);
    draw_header(g_canvas, st);

    /* Titulo da sessao */
    draw_text(g_canvas, 48, 196, "MODO 1 BRING-UP  //  TACTILE ANODIZED HI-FI", 3, RGB(226, 232, 240));
    fill_rect(g_canvas, 48, 234, 620, 3, RGB(74, 222, 222));
    fill_rect(g_canvas, 668, 234, 420, 3, RGB(255, 159, 67));
    fill_rect(g_canvas, 1088, 234, 464, 3, RGB(155, 107, 255));

    /* Painel Esquerdo: Diagnostico do Sistema */
    draw_panel(g_canvas, 44, 272, 736, 980, RGB(18, 22, 28), 220);
    draw_text(g_canvas, 76, 306, "DIAGNOSTICO AO VIVO", 3, RGB(74, 222, 222));
    fill_rect(g_canvas, 76, 344, 672, 2, RGB(58, 66, 78));

    char blbuf[48];
    snprintf(blbuf, sizeof(blbuf), "%d / %d", st->backlight, st->max_backlight);
    char emmc_line[64];
    snprintf(emmc_line, sizeof(emmc_line), "%s SETORES", st->emmc_wr);
    uint32_t emmc_col = (strcmp(st->emmc_wr, "0") == 0) ? RGB(110, 247, 178) : RGB(255, 159, 67);

    draw_kv(g_canvas, 76, 372, 672, "MODO DE BOOT", "100% microSD (RO eMMC)", RGB(110, 247, 178));
    draw_kv(g_canvas, 76, 458, 672, "ESCRITAS NO eMMC (mmcblk0/stat)", emmc_line, emmc_col);
    draw_kv(g_canvas, 76, 544, 672, "SISTEMA STOCK (/stock)", st->stock_status, RGB(74, 222, 222));
    draw_kv(g_canvas, 76, 630, 672, "DISPLAY LOGICO", "1600x1440 @ 60Hz (270)", RGB(238, 242, 248));
    draw_kv(g_canvas, 76, 716, 672, "AUDIO DAC", "ESS ES9018K2M (ALSA)", RGB(255, 159, 67));
    draw_kv(g_canvas, 76, 802, 672, "BACKLIGHT", blbuf, RGB(238, 242, 248));
    draw_kv(g_canvas, 76, 888, 672, "PARTICAO /data", st->data_fs, RGB(155, 107, 255));

    /* Barra de status de seguranca */
    fill_rect(g_canvas, 76, 992, 672, 112, RGB(10, 16, 18));
    draw_rect_border(g_canvas, 76, 992, 672, 112, 2, RGB(110, 247, 178));
    draw_text(g_canvas, 104, 1018, "eMMC p2 (/storage): NAO MONTADA", 2, RGB(110, 247, 178));
    draw_text(g_canvas, 104, 1054, "Tire o microSD p/ voltar ao stock", 2, RGB(180, 194, 206));

    /* Painel de feedback de hold (reboot/poweroff) */
    if (st->hold_sel_sta > 0.05) {
        int pw = (int)((st->hold_sel_sta / 1.0) * 672.0);
        if (pw > 672) pw = 672;
        fill_rect(g_canvas, 76, 1138, 672, 28, RGB(36, 40, 48));
        fill_rect(g_canvas, 76, 1138, pw, 28, RGB(255, 159, 67));
        draw_text_centered(g_canvas, 76, 1138, 672, 28, "SEGURE SEL+STA PARA REINICIAR", 2, RGB(14, 18, 22));
    } else if (st->hold_pwr > 0.05) {
        int pw = (int)((st->hold_pwr / 2.0) * 672.0);
        if (pw > 672) pw = 672;
        fill_rect(g_canvas, 76, 1138, 672, 28, RGB(36, 40, 48));
        fill_rect(g_canvas, 76, 1138, pw, 28, RGB(244, 114, 182));
        draw_text_centered(g_canvas, 76, 1138, 672, 28, "SEGURE POWER PARA DESLIGAR", 2, RGB(14, 18, 22));
    } else {
        draw_text(g_canvas, 76, 1142, "ULTRAOS a0.1  |  GKD 350H ULTRA (RK3576S)", 2, RGB(140, 154, 170));
    }

    /* Painel Direito: Testador Interativo evdev + Analogico TMR */
    draw_panel(g_canvas, 816, 272, 740, 980, RGB(18, 22, 28), 220);
    draw_text(g_canvas, 848, 306, "TESTADOR EVDEV + TMR STICK", 3, RGB(255, 159, 67));
    fill_rect(g_canvas, 848, 344, 676, 2, RGB(58, 66, 78));

    /* Ombros L1/L2/R1/R2 */
    draw_btn_chip(g_canvas, 860, 384, 112, 58, BTN_LABELS[B_L2], st->buttons[B_L2]);
    draw_btn_chip(g_canvas, 988, 384, 112, 58, BTN_LABELS[B_L1], st->buttons[B_L1]);
    draw_btn_chip(g_canvas, 1272, 384, 112, 58, BTN_LABELS[B_R1], st->buttons[B_R1]);
    draw_btn_chip(g_canvas, 1400, 384, 112, 58, BTN_LABELS[B_R2], st->buttons[B_R2]);

    /* D-Pad */
    draw_btn_chip(g_canvas, 944, 492, 92, 78, BTN_LABELS[B_UP], st->buttons[B_UP]);
    draw_btn_chip(g_canvas, 848, 578, 92, 78, BTN_LABELS[B_LT], st->buttons[B_LT]);
    draw_btn_chip(g_canvas, 1040, 578, 92, 78, BTN_LABELS[B_RT], st->buttons[B_RT]);
    draw_btn_chip(g_canvas, 944, 664, 92, 78, BTN_LABELS[B_DN], st->buttons[B_DN]);

    /* ABXY (A = leste, B = sul, X = norte, Y = oeste) */
    draw_btn_chip(g_canvas, 1344, 492, 92, 78, BTN_LABELS[B_X], st->buttons[B_X]);
    draw_btn_chip(g_canvas, 1248, 578, 92, 78, BTN_LABELS[B_Y], st->buttons[B_Y]);
    draw_btn_chip(g_canvas, 1440, 578, 92, 78, BTN_LABELS[B_A], st->buttons[B_A]);
    draw_btn_chip(g_canvas, 1344, 664, 92, 78, BTN_LABELS[B_B], st->buttons[B_B]);

    /* Sistema: SEL, STA, HOME, MENU, VOL+, VOL-, L3, PWR */
    draw_btn_chip(g_canvas, 860, 796, 140, 62, BTN_LABELS[B_SEL], st->buttons[B_SEL]);
    draw_btn_chip(g_canvas, 1020, 796, 140, 62, BTN_LABELS[B_STA], st->buttons[B_STA]);
    draw_btn_chip(g_canvas, 1212, 796, 140, 62, BTN_LABELS[B_HOME], st->buttons[B_HOME]);
    draw_btn_chip(g_canvas, 1372, 796, 140, 62, BTN_LABELS[B_MENU], st->buttons[B_MENU]);

    draw_btn_chip(g_canvas, 860, 880, 140, 58, BTN_LABELS[B_VOLM], st->buttons[B_VOLM]);
    draw_btn_chip(g_canvas, 1020, 880, 140, 58, BTN_LABELS[B_VOLP], st->buttons[B_VOLP]);
    draw_btn_chip(g_canvas, 1212, 880, 140, 58, BTN_LABELS[B_L3], st->buttons[B_L3]);
    draw_btn_chip(g_canvas, 1372, 880, 140, 58, BTN_LABELS[B_PWR], st->buttons[B_PWR]);

    /* Mira do Analogico Esquerdo TMR */
    int sx = 860, sy = 976, sw = 240, sh = 240;
    fill_rect(g_canvas, sx, sy, sw, sh, RGB(7, 11, 14));
    draw_rect_border(g_canvas, sx, sy, sw, sh, 2, RGB(74, 222, 222));
    fill_rect(g_canvas, sx + sw / 2, sy + 12, 1, sh - 24, RGB(44, 62, 68));
    fill_rect(g_canvas, sx + 12, sy + sh / 2, sw - 24, 1, RGB(44, 62, 68));
    int cx_val = st->stick_x;
    int cy_val = st->stick_y;
    if (cx_val < -900) cx_val = -900;
    if (cx_val > 900) cx_val = 900;
    if (cy_val < -900) cy_val = -900;
    if (cy_val > 900) cy_val = 900;
    int px = sx + sw / 2 + (cx_val * (sw / 2 - 20)) / 900;
    int py = sy + sh / 2 + (cy_val * (sh / 2 - 20)) / 900;
    draw_circle(g_canvas, px, py, 16, RGB(255, 159, 67));
    draw_circle(g_canvas, px, py, 8, RGB(74, 222, 222));

    char sbuf[48];
    snprintf(sbuf, sizeof(sbuf), "ABS_X: %+4d", st->stick_x);
    draw_text(g_canvas, 1136, 1020, sbuf, 3, RGB(220, 228, 238));
    snprintf(sbuf, sizeof(sbuf), "ABS_Y: %+4d", st->stick_y);
    draw_text(g_canvas, 1136, 1068, sbuf, 3, RGB(220, 228, 238));
    draw_text(g_canvas, 1136, 1132, "TMR HALL-EFFECT", 2, RGB(110, 247, 178));
    draw_text(g_canvas, 1136, 1164, "FAIXA: -900 .. +899", 2, RGB(144, 158, 176));

    /* Rodape de atalhos */
    fill_rect(g_canvas, 0, LH - 92, LW, 92, RGB(18, 21, 27));
    fill_rect(g_canvas, 0, LH - 94, LW, 2, RGB(52, 60, 72));
    draw_text(g_canvas, 44, LH - 56, "[MENU+VOL+/-] BRILHO   [SEL+STA 1s] REBOOT   [POWER 2s] DESLIGAR", 2, RGB(194, 204, 216));
    draw_text(g_canvas, 1296, LH - 56, "100% microSD", 2, RGB(110, 247, 178));
}

static int save_ppm(const char *path) {
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        perror("fopen");
        return -1;
    }
    fprintf(fp, "P6\n%d %d\n255\n", LW, LH);
    static uint8_t rowbuf[LW * 3];
    for (int y = 0; y < LH; y++) {
        uint32_t *row = g_canvas + y * LW;
        for (int x = 0; x < LW; x++) {
            uint32_t p = row[x];
            rowbuf[x * 3 + 0] = (uint8_t)((p >> 16) & 0xFF);
            rowbuf[x * 3 + 1] = (uint8_t)((p >> 8) & 0xFF);
            rowbuf[x * 3 + 2] = (uint8_t)(p & 0xFF);
        }
        if (fwrite(rowbuf, 1, sizeof(rowbuf), fp) != sizeof(rowbuf)) {
            fclose(fp);
            return -1;
        }
    }
    fclose(fp);
    return 0;
}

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

    if (!rotate_270) {
        for (int ly = 0; ly < max_y; ly++) {
            const uint32_t *src_row = g_canvas + (size_t)ly * LW;
            uint8_t *dst_row = fb + (size_t)ly * stride;
            if (bpp == 4) {
                for (int lx = 0; lx < max_x; lx++) {
                    g_fb_row32[lx] = pack_fb_color(src_row[lx], vi);
                }
                memcpy(dst_row, g_fb_row32, (size_t)max_x * 4u);
            } else {
                for (int lx = 0; lx < max_x; lx++) {
                    g_fb_row16[lx] = (uint16_t)pack_fb_color(src_row[lx], vi);
                }
                memcpy(dst_row, g_fb_row16, (size_t)max_x * 2u);
            }
        }
    } else {
        /* Rotacao 270 graus: logico (lx, ly) -> nativo (nx = ly, ny = nat_h - 1 - lx).
         * Empacota uma linha nativa inteira em RAM cacheavel e grava via memcpy linear. */
        for (int ny = nat_h - max_x; ny < nat_h; ny++) {
            int lx = nat_h - 1 - ny;
            uint8_t *dst_row = fb + (size_t)ny * stride;
            if (bpp == 4) {
                for (int nx = 0; nx < max_y; nx++) {
                    g_fb_row32[nx] = pack_fb_color(g_canvas[(size_t)nx * LW + (size_t)lx], vi);
                }
                memcpy(dst_row, g_fb_row32, (size_t)max_y * 4u);
            } else {
                for (int nx = 0; nx < max_y; nx++) {
                    g_fb_row16[nx] = (uint16_t)pack_fb_color(g_canvas[(size_t)nx * LW + (size_t)lx], vi);
                }
                memcpy(dst_row, g_fb_row16, (size_t)max_y * 2u);
            }
        }
    }
}

static void adjust_backlight(app_state_t *st, int delta) {
    int next = st->backlight + delta;
    if (next < 10) next = 10;
    if (next > st->max_backlight) next = st->max_backlight;
    if (next != st->backlight) {
        st->backlight = next;
        write_int_file("/sys/class/backlight/backlight/brightness", st->backlight);
    }
}

static void handle_input_event(app_state_t *st, const struct input_event *ev, int accept_abs) {
    if (ev->type == EV_KEY) {
        int val = (ev->value != 0) ? 1 : 0;
        switch (ev->code) {
        case BTN_DPAD_UP:         st->buttons[B_UP] = val; break;
        case BTN_DPAD_DOWN:       st->buttons[B_DN] = val; break;
        case BTN_DPAD_LEFT:       st->buttons[B_LT] = val; break;
        case BTN_DPAD_RIGHT:      st->buttons[B_RT] = val; break;
        case BTN_EAST:            st->buttons[B_A] = val; break;
        case BTN_SOUTH:           st->buttons[B_B] = val; break;
        case BTN_NORTH:           st->buttons[B_X] = val; break;
        case BTN_WEST:            st->buttons[B_Y] = val; break;
        case BTN_TL:              st->buttons[B_L1] = val; break;
        case BTN_TL2:             st->buttons[B_L2] = val; break;
        case BTN_TR:              st->buttons[B_R1] = val; break;
        case BTN_TR2:             st->buttons[B_R2] = val; break;
        case BTN_SELECT:          st->buttons[B_SEL] = val; break;
        case BTN_START:           st->buttons[B_STA] = val; break;
        case BTN_TRIGGER_HAPPY1:  st->buttons[B_HOME] = val; break;
        case BTN_MODE:            st->buttons[B_MENU] = val; break;
        case BTN_THUMBL:          st->buttons[B_L3] = val; break;
        case KEY_POWER:           st->buttons[B_PWR] = val; break;
        case KEY_VOLUMEUP:
            st->buttons[B_VOLP] = val;
            if (val && st->buttons[B_MENU]) adjust_backlight(st, 20);
            break;
        case KEY_VOLUMEDOWN:
            st->buttons[B_VOLM] = val;
            if (val && st->buttons[B_MENU]) adjust_backlight(st, -20);
            break;
        default: break;
        }
    } else if (ev->type == EV_ABS && accept_abs) {
        if (ev->code == ABS_X) st->stick_x = ev->value;
        else if (ev->code == ABS_Y) st->stick_y = ev->value;
    }
}

int main(int argc, char **argv) {
    app_state_t st;
    memset(&st, 0, sizeof(st));
    st.max_backlight = 255;
    st.backlight = 191;

    build_background();

    /* Modo offline para smoke test no host */
    if (argc >= 3 && strcmp(argv[1], "--test-render") == 0) {
        refresh_telemetry(&st, 1);
        st.buttons[B_A] = 1;
        st.buttons[B_RT] = 1;
        st.buttons[B_L1] = 1;
        st.stick_x = 340;
        st.stick_y = -210;
        render_frame(&st, 1.35);
        if (save_ppm(argv[2]) != 0) return 1;
        printf("[OK] preview gerado: %s (%dx%d P6 PPM)\n", argv[2], LW, LH);
        return 0;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    int tty_fd = open("/dev/tty0", O_RDWR);
    if (tty_fd >= 0) {
        ioctl(tty_fd, KDSETMODE, KD_GRAPHICS);
    }

    int fb_fd = open("/dev/fb0", O_RDWR);
    if (fb_fd < 0) {
        perror("open /dev/fb0");
        if (tty_fd >= 0) {
            ioctl(tty_fd, KDSETMODE, KD_TEXT);
            close(tty_fd);
        }
        return 1;
    }

    struct fb_var_screeninfo vi;
    struct fb_fix_screeninfo fi;
    if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &vi) != 0 || ioctl(fb_fd, FBIOGET_FSCREENINFO, &fi) != 0) {
        perror("fb ioctl");
        close(fb_fd);
        if (tty_fd >= 0) {
            ioctl(tty_fd, KDSETMODE, KD_TEXT);
            close(tty_fd);
        }
        return 1;
    }

    size_t fb_size = fi.smem_len;
    uint8_t *fb = mmap(NULL, fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
    if (fb == MAP_FAILED) {
        perror("mmap /dev/fb0");
        close(fb_fd);
        if (tty_fd >= 0) {
            ioctl(tty_fd, KDSETMODE, KD_TEXT);
            close(tty_fd);
        }
        return 1;
    }

    /* Abre /dev/input/event0..7 em modo nao-bloqueante, ignorando gsensor */
    int ev_fds[8];
    int ev_is_joy[8];
    for (int i = 0; i < 8; i++) {
        ev_fds[i] = -1;
        ev_is_joy[i] = 0;
        char path[32];
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        char name[128];
        memset(name, 0, sizeof(name));
        if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0) {
            if (strstr(name, "gsensor") != NULL) {
                close(fd);
                continue;
            }
            if (strstr(name, "joypad") != NULL || strstr(name, "gkd_atom") != NULL) {
                ev_is_joy[i] = 1;
            }
        }
        ev_fds[i] = fd;
    }

    refresh_telemetry(&st, 0);
    double t0 = now_sec();
    double last_tel = t0;
    double last_t = t0;
    int do_reboot = 0;
    int do_poweroff = 0;

    while (g_running) {
        double cur = now_sec();
        double dt = cur - last_t;
        last_t = cur;

        for (int i = 0; i < 8; i++) {
            if (ev_fds[i] < 0) continue;
            struct input_event ev;
            while (read(ev_fds[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                handle_input_event(&st, &ev, ev_is_joy[i]);
            }
        }

        if (st.buttons[B_SEL] && st.buttons[B_STA]) {
            st.hold_sel_sta += dt;
            if (st.hold_sel_sta >= 1.0) { do_reboot = 1; break; }
        } else {
            st.hold_sel_sta = 0.0;
        }

        if (st.buttons[B_PWR]) {
            st.hold_pwr += dt;
            if (st.hold_pwr >= 2.0) { do_poweroff = 1; break; }
        } else {
            st.hold_pwr = 0.0;
        }

        if (cur - last_tel >= 1.0) {
            refresh_telemetry(&st, 0);
            last_tel = cur;
        }

        render_frame(&st, cur - t0);
        blit_to_fb(fb, &vi, &fi);

        struct timespec req = {0, 33000000}; /* ~30 fps leves em CPU */
        nanosleep(&req, NULL);
    }

    for (int i = 0; i < 8; i++) {
        if (ev_fds[i] >= 0) close(ev_fds[i]);
    }
    munmap(fb, fb_size);
    close(fb_fd);
    if (tty_fd >= 0) {
        ioctl(tty_fd, KDSETMODE, KD_TEXT);
        close(tty_fd);
    }

    if (do_reboot) {
        sync();
        reboot(LINUX_REBOOT_CMD_RESTART);
    } else if (do_poweroff) {
        sync();
        reboot(LINUX_REBOOT_CMD_POWER_OFF);
    }
    return 0;
}
