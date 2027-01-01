#ifndef ULTRAOS_IMG_H
#define ULTRAOS_IMG_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int w;
    int h;
    uint32_t *argb; /* 0xAARRGGBB compativel com blit_rgba_alpha */
} ultraos_img_t;

/* Carrega imagem PNG/JPG/BMP mantendo proporcao para caber em (max_w, max_h). Retorna 0 em sucesso. */
int ultraos_img_load_fit(const char *path, int max_w, int max_h, ultraos_img_t *out);
void ultraos_img_free(ultraos_img_t *img);

/* Cache LRU em RAM (48 slots) chaveado por (path, max_w, max_h, mtime, size) + cache negativo curto. */
const ultraos_img_t *ultraos_img_cache_get(const char *path, int max_w, int max_h);
void ultraos_img_cache_invalidate(const char *path);
void ultraos_img_cache_clear(void);

/* Resolucao e remocao de artes locais no microSD (/mnt/sd/ultraos/media/...) */
void ultraos_art_rom_stem(const char *rom_filename, char *out, size_t sz);
int ultraos_art_find_system(const char *sys_dir, char *out, size_t sz);
int ultraos_art_find_rom(const char *sys_dir, const char *rom_filename, char *out, size_t sz);
int ultraos_art_remove_system(const char *sys_dir);
int ultraos_art_remove_rom(const char *sys_dir, const char *rom_filename);

#endif /* ULTRAOS_IMG_H */
