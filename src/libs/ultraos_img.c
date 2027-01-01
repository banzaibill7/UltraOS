/*
 * UltraOS 0.6 - Carregador de imagens (PNG/JPG/BMP) com cache LRU e resolucao de artes
 *
 * Usa stb_image.h (MIT / Public Domain) sem dependencias externas.
 */

#define _DEFAULT_SOURCE
#include "ultraos_img.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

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

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_GIF
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb_image.h"

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#define IMG_CACHE_SLOTS 48
#define IMG_MAX_DIM 8192

typedef struct {
    int used;
    int negative;
    char path[256];
    int max_w;
    int max_h;
    time_t mtime;
    off_t size;
    uint64_t last_use;
    double neg_until;
    ultraos_img_t img;
} img_cache_slot_t;

static img_cache_slot_t g_img_cache[IMG_CACHE_SLOTS];
static uint64_t g_img_lru_tick = 1;

static double img_now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void img_copy_str(char *dst, size_t sz, const char *src) {
    if (!dst || sz == 0) return;
    size_t i = 0;
    while (src && i + 1 < sz && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int img_has_ext_ci(const char *s, const char *ext) {
    size_t sl = strlen(s);
    size_t el = strlen(ext);
    if (sl < el) return 0;
    return strcasecmp(s + sl - el, ext) == 0;
}

int ultraos_img_load_fit(const char *path, int max_w, int max_h, ultraos_img_t *out) {
    if (!path || !path[0] || !out || max_w <= 0 || max_h <= 0) return -1;
    out->w = 0;
    out->h = 0;
    out->argb = NULL;

    int sw = 0, sh = 0, comp = 0;
    unsigned char *rgba = stbi_load(path, &sw, &sh, &comp, 4);
    if (!rgba) return -1;
    if (sw <= 0 || sh <= 0 || sw > IMG_MAX_DIM || sh > IMG_MAX_DIM) {
        stbi_image_free(rgba);
        return -1;
    }

    double sx_fit = (double)max_w / (double)sw;
    double sy_fit = (double)max_h / (double)sh;
    double scale = (sx_fit < sy_fit) ? sx_fit : sy_fit;
    int dw = (int)floor((double)sw * scale + 0.5);
    int dh = (int)floor((double)sh * scale + 0.5);
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    if (dw > max_w) dw = max_w;
    if (dh > max_h) dh = max_h;

    uint32_t *dst = (uint32_t *)malloc((size_t)dw * (size_t)dh * sizeof(uint32_t));
    if (!dst) {
        stbi_image_free(rgba);
        return -1;
    }

    int downscale = (dw < sw || dh < sh);
    for (int y = 0; y < dh; y++) {
        if (downscale) {
            double fy0 = (double)y * (double)sh / (double)dh;
            double fy1 = (double)(y + 1) * (double)sh / (double)dh;
            int iy0 = (int)floor(fy0);
            int iy1 = (int)ceil(fy1);
            if (iy0 < 0) iy0 = 0;
            if (iy1 > sh) iy1 = sh;
            if (iy1 <= iy0) iy1 = iy0 + 1;

            for (int x = 0; x < dw; x++) {
                double fx0 = (double)x * (double)sw / (double)dw;
                double fx1 = (double)(x + 1) * (double)sw / (double)dw;
                int ix0 = (int)floor(fx0);
                int ix1 = (int)ceil(fx1);
                if (ix0 < 0) ix0 = 0;
                if (ix1 > sw) ix1 = sw;
                if (ix1 <= ix0) ix1 = ix0 + 1;

                double sum_r = 0.0, sum_g = 0.0, sum_b = 0.0, sum_a = 0.0, sum_w = 0.0;
                for (int sy = iy0; sy < iy1; sy++) {
                    double wy = 1.0;
                    if ((double)sy < fy0) wy -= (fy0 - (double)sy);
                    if ((double)(sy + 1) > fy1) wy -= ((double)(sy + 1) - fy1);
                    if (wy <= 0.0) continue;
                    const unsigned char *srow = rgba + ((size_t)sy * (size_t)sw) * 4u;
                    for (int sx = ix0; sx < ix1; sx++) {
                        double wx = 1.0;
                        if ((double)sx < fx0) wx -= (fx0 - (double)sx);
                        if ((double)(sx + 1) > fx1) wx -= ((double)(sx + 1) - fx1);
                        if (wx <= 0.0) continue;
                        double w = wx * wy;
                        const unsigned char *p = srow + (size_t)sx * 4u;
                        double af = (double)p[3] / 255.0;
                        sum_r += (double)p[0] * af * w;
                        sum_g += (double)p[1] * af * w;
                        sum_b += (double)p[2] * af * w;
                        sum_a += (double)p[3] * w;
                        sum_w += w;
                    }
                }
                if (sum_w <= 1e-6) {
                    dst[(size_t)y * (size_t)dw + (size_t)x] = 0u;
                } else {
                    double a = sum_a / sum_w;
                    double af = a / 255.0;
                    unsigned int ia = (unsigned int)(a + 0.5);
                    if (ia > 255u) ia = 255u;
                    unsigned int ir = 0, ig = 0, ib = 0;
                    if (af > 1e-5) {
                        ir = (unsigned int)((sum_r / sum_w) / af + 0.5);
                        ig = (unsigned int)((sum_g / sum_w) / af + 0.5);
                        ib = (unsigned int)((sum_b / sum_w) / af + 0.5);
                        if (ir > 255u) ir = 255u;
                        if (ig > 255u) ig = 255u;
                        if (ib > 255u) ib = 255u;
                    }
                    dst[(size_t)y * (size_t)dw + (size_t)x] =
                        (ia << 24) | (ir << 16) | (ig << 8) | ib;
                }
            }
        } else {
            double fy = ((double)y + 0.5) * (double)sh / (double)dh - 0.5;
            if (fy < 0.0) fy = 0.0;
            if (fy > (double)(sh - 1)) fy = (double)(sh - 1);
            int y0 = (int)floor(fy);
            int y1 = (y0 + 1 < sh) ? (y0 + 1) : y0;
            double ty = fy - (double)y0;
            for (int x = 0; x < dw; x++) {
                double fx = ((double)x + 0.5) * (double)sw / (double)dw - 0.5;
                if (fx < 0.0) fx = 0.0;
                if (fx > (double)(sw - 1)) fx = (double)(sw - 1);
                int x0 = (int)floor(fx);
                int x1 = (x0 + 1 < sw) ? (x0 + 1) : x0;
                double tx = fx - (double)x0;

                const unsigned char *p00 = rgba + ((size_t)y0 * (size_t)sw + (size_t)x0) * 4u;
                const unsigned char *p10 = rgba + ((size_t)y0 * (size_t)sw + (size_t)x1) * 4u;
                const unsigned char *p01 = rgba + ((size_t)y1 * (size_t)sw + (size_t)x0) * 4u;
                const unsigned char *p11 = rgba + ((size_t)y1 * (size_t)sw + (size_t)x1) * 4u;
                double ch[4];
                for (int c = 0; c < 4; c++) {
                    double top = (double)p00[c] * (1.0 - tx) + (double)p10[c] * tx;
                    double bot = (double)p01[c] * (1.0 - tx) + (double)p11[c] * tx;
                    ch[c] = top * (1.0 - ty) + bot * ty;
                    if (ch[c] < 0.0) ch[c] = 0.0;
                    if (ch[c] > 255.0) ch[c] = 255.0;
                }
                dst[(size_t)y * (size_t)dw + (size_t)x] =
                    ((unsigned int)(ch[3] + 0.5) << 24) |
                    ((unsigned int)(ch[0] + 0.5) << 16) |
                    ((unsigned int)(ch[1] + 0.5) << 8) |
                    ((unsigned int)(ch[2] + 0.5));
            }
        }
    }

    stbi_image_free(rgba);
    out->w = dw;
    out->h = dh;
    out->argb = dst;
    return 0;
}

void ultraos_img_free(ultraos_img_t *img) {
    if (!img) return;
    free(img->argb);
    img->argb = NULL;
    img->w = 0;
    img->h = 0;
}

static int find_lru_slot(void) {
    int best = 0;
    uint64_t best_tick = g_img_cache[0].last_use;
    for (int i = 0; i < IMG_CACHE_SLOTS; i++) {
        if (!g_img_cache[i].used) return i;
        if (g_img_cache[i].last_use < best_tick) {
            best_tick = g_img_cache[i].last_use;
            best = i;
        }
    }
    return best;
}

const ultraos_img_t *ultraos_img_cache_get(const char *path, int max_w, int max_h) {
    if (!path || !path[0] || max_w <= 0 || max_h <= 0) return NULL;
    double now = img_now_sec();

    int neg_slot = -1;
    for (int i = 0; i < IMG_CACHE_SLOTS; i++) {
        img_cache_slot_t *s = &g_img_cache[i];
        if (!s->used) continue;
        if (s->max_w == max_w && s->max_h == max_h && strcmp(s->path, path) == 0) {
            if (s->negative) {
                if (now < s->neg_until) {
                    s->last_use = g_img_lru_tick++;
                    return NULL;
                }
                neg_slot = i;
                break;
            }
            struct stat st;
            if (stat(path, &st) == 0 && st.st_mtime == s->mtime && st.st_size == s->size) {
                s->last_use = g_img_lru_tick++;
                return &s->img;
            }
            ultraos_img_free(&s->img);
            s->used = 0;
            neg_slot = i;
            break;
        }
    }

    struct stat st;
    int slot = (neg_slot >= 0) ? neg_slot : find_lru_slot();
    img_cache_slot_t *dst = &g_img_cache[slot];
    ultraos_img_free(&dst->img);
    dst->used = 1;
    img_copy_str(dst->path, sizeof(dst->path), path);
    dst->max_w = max_w;
    dst->max_h = max_h;
    dst->last_use = g_img_lru_tick++;

    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 16) {
        dst->negative = 1;
        dst->mtime = 0;
        dst->size = 0;
        dst->neg_until = now + 1.5;
        return NULL;
    }

    if (ultraos_img_load_fit(path, max_w, max_h, &dst->img) != 0) {
        dst->negative = 1;
        dst->mtime = st.st_mtime;
        dst->size = st.st_size;
        dst->neg_until = now + 1.5;
        return NULL;
    }

    dst->negative = 0;
    dst->mtime = st.st_mtime;
    dst->size = st.st_size;
    dst->neg_until = 0.0;
    return &dst->img;
}

void ultraos_img_cache_invalidate(const char *path) {
    if (!path || !path[0]) return;
    for (int i = 0; i < IMG_CACHE_SLOTS; i++) {
        if (g_img_cache[i].used && strcmp(g_img_cache[i].path, path) == 0) {
            ultraos_img_free(&g_img_cache[i].img);
            g_img_cache[i].used = 0;
        }
    }
}

void ultraos_img_cache_clear(void) {
    for (int i = 0; i < IMG_CACHE_SLOTS; i++) {
        ultraos_img_free(&g_img_cache[i].img);
        memset(&g_img_cache[i], 0, sizeof(g_img_cache[i]));
    }
}

void ultraos_art_rom_stem(const char *rom_filename, char *out, size_t sz) {
    if (!out || sz == 0) return;
    if (!rom_filename || !rom_filename[0]) { out[0] = '\0'; return; }

    char tmp[256];
    img_copy_str(tmp, sizeof(tmp), rom_filename);
    size_t len = strlen(tmp);
    if (img_has_ext_ci(tmp, ".p8.png") && len > 7) {
        tmp[len - 7] = '\0';
    } else {
        char *dot = strrchr(tmp, '.');
        if (dot && dot > tmp) {
            size_t elen = strlen(dot + 1);
            if (elen >= 1 && elen <= 6) {
                int alnum_ok = 1;
                for (size_t i = 0; i < elen; i++) {
                    if (!isalnum((unsigned char)dot[1 + i])) { alnum_ok = 0; break; }
                }
                if (alnum_ok) *dot = '\0';
            }
        }
    }
    for (size_t i = 0; tmp[i]; i++) {
        if (tmp[i] == '/' || tmp[i] == '\\') tmp[i] = '_';
    }
    img_copy_str(out, sz, tmp);
}

static int find_art_with_exts(const char *base_no_ext, char *out, size_t sz) {
    static const char *exts[3] = { ".png", ".jpg", ".jpeg" };
    char cand[384];
    for (int i = 0; i < 3; i++) {
        int w = snprintf(cand, sizeof(cand), "%s%s", base_no_ext, exts[i]);
        if (w <= 0 || (size_t)w >= sizeof(cand)) continue;
        struct stat st;
        if (stat(cand, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 16) {
            img_copy_str(out, sz, cand);
            return 0;
        }
    }
    return -1;
}

static int remove_art_with_exts(const char *base_no_ext) {
    static const char *exts[3] = { ".png", ".jpg", ".jpeg" };
    char cand[384];
    int removed = 0;
    for (int i = 0; i < 3; i++) {
        int w = snprintf(cand, sizeof(cand), "%s%s", base_no_ext, exts[i]);
        if (w <= 0 || (size_t)w >= sizeof(cand)) continue;
        ultraos_img_cache_invalidate(cand);
        if (unlink(cand) == 0) removed++;
    }
    return removed;
}

int ultraos_art_find_system(const char *sys_dir, char *out, size_t sz) {
    if (!sys_dir || !sys_dir[0] || !out || sz == 0) return -1;
    char base[320];
    int w = snprintf(base, sizeof(base), "/mnt/sd/ultraos/media/systems/%s", sys_dir);
    if (w <= 0 || (size_t)w >= sizeof(base)) return -1;
    return find_art_with_exts(base, out, sz);
}

int ultraos_art_find_rom(const char *sys_dir, const char *rom_filename, char *out, size_t sz) {
    if (!sys_dir || !sys_dir[0] || !rom_filename || !rom_filename[0] || !out || sz == 0) return -1;
    char stem[192];
    ultraos_art_rom_stem(rom_filename, stem, sizeof(stem));
    if (!stem[0]) return -1;
    char base[320];
    int w = snprintf(base, sizeof(base), "/mnt/sd/ultraos/media/roms/%s/%s", sys_dir, stem);
    if (w <= 0 || (size_t)w >= sizeof(base)) return -1;
    return find_art_with_exts(base, out, sz);
}

int ultraos_art_remove_system(const char *sys_dir) {
    if (!sys_dir || !sys_dir[0]) return 0;
    char base[320];
    int w = snprintf(base, sizeof(base), "/mnt/sd/ultraos/media/systems/%s", sys_dir);
    if (w <= 0 || (size_t)w >= sizeof(base)) return 0;
    return remove_art_with_exts(base);
}

int ultraos_art_remove_rom(const char *sys_dir, const char *rom_filename) {
    if (!sys_dir || !sys_dir[0] || !rom_filename || !rom_filename[0]) return 0;
    char stem[192];
    ultraos_art_rom_stem(rom_filename, stem, sizeof(stem));
    if (!stem[0]) return 0;
    char base[320];
    int w = snprintf(base, sizeof(base), "/mnt/sd/ultraos/media/roms/%s/%s", sys_dir, stem);
    if (w <= 0 || (size_t)w >= sizeof(base)) return 0;
    return remove_art_with_exts(base);
}
