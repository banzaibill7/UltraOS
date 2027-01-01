#ifndef ULTRAOS_MUSIC_DEC_H
#define ULTRAOS_MUSIC_DEC_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    char codec[24];      /* "FLAC", "MP3", "WAV", "OGG" */
    int sample_rate;     /* Hz (ex: 44100, 48000, 96000) */
    int channels;        /* 1, 2, ... */
    int bits;            /* 16, 24, 32 */
    int dur_sec;         /* duracao total em segundos (0 se desconhecida) */
} ultraos_music_info_t;

typedef struct ultraos_music_dec ultraos_music_dec_t;

/* Le metadados do arquivo sem iniciar stream completo. Retorna 0 em sucesso. */
int ultraos_dec_probe(const char *path, ultraos_music_info_t *info);

/* Abre stream de audio nativo (FLAC/MP3/WAV/OGG). Retorna NULL se nao suportado. */
ultraos_music_dec_t *ultraos_dec_open(const char *path, ultraos_music_info_t *info);

/* Reposiciona stream para o segundo solicitado. Retorna 0 em sucesso. */
int ultraos_dec_seek_sec(ultraos_music_dec_t *dec, int sec);

/* Retorna numero de frames estereo 48 kHz produzidos em out_stereo48 (0 = EOF). */
size_t ultraos_dec_read_48k(ultraos_music_dec_t *dec, int16_t *out_stereo48, size_t max_frames);

/* Fecha e libera todos os recursos do decodificador. */
void ultraos_dec_close(ultraos_music_dec_t *dec);

#endif /* ULTRAOS_MUSIC_DEC_H */
