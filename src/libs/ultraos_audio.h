#ifndef ULTRAOS_AUDIO_H
#define ULTRAOS_AUDIO_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    SFX_CAT_MOVE = 0,  /* Whoom suave e espacial (troca de categoria XMB) */
    SFX_ITEM_MOVE,     /* Tik-bloom cristalino (troca de item vertical) */
    SFX_CONFIRM,       /* Zhoom harmonico ascendente (confirmar A) */
    SFX_BACK,          /* Woosh descendente suave (voltar B) */
    SFX_PULSE,         /* Pulse etereo (menu rapido HOME) */
    SFX_CHIME,         /* Arpejo cristalino (teste DAC / notificacao) */
    SFX_COUNT
} ultraos_sfx_t;

/* Inicializa sintese dos SFX PS5, descobre mixer em /dev/snd/controlC0
 * e inicia thread de reproducao nao-bloqueante (exceto se offline != 0). */
int ultraos_audio_init(int offline);

/* Dispara SFX de forma nao-bloqueante (respeita sfx_mode). */
void ultraos_audio_play(ultraos_sfx_t sfx);

/* Toca sequencia demonstrativa dos SFX PS5 no DAC. */
void ultraos_audio_play_demo(void);

/* Ajusta volume hardware/mixer (0..100). */
void ultraos_audio_set_volume(int pct);
int ultraos_audio_get_volume(void);

/* Modo de SFX: 0 = Mudo, 1 = Baixo, 2 = Ligado. */
void ultraos_audio_set_sfx_mode(int mode);
int ultraos_audio_get_sfx_mode(void);

/* Retorna energia momentanea (0.0..1.0) para animacao da barra espectral LED. */
float ultraos_audio_get_peak(void);

/* Copia resumo legivel do mixer/formato ALSA para exibicao na UI. */
void ultraos_audio_get_info(char *buf, size_t sz);

/* Hooks obrigatorios para Deep Sleep (ESS ES9018K2M perde volume no suspend). */
void ultraos_audio_suspend(void);
void ultraos_audio_resume(void);

/* Controle direto do mixer (/dev/snd/controlC0) enquanto SFX/PCM estao suspensos (em jogo). */
void ultraos_audio_set_volume_hw_only(int pct);
void ultraos_audio_wake_restore_hw_only(void);

/* Streaming PCM Hi-Fi (48 kHz estereo s16le) compartilhando o mesmo DAC ALSA. */
void ultraos_audio_music_set_active(int active);
void ultraos_audio_music_set_paused(int paused);
void ultraos_audio_music_flush(void);
size_t ultraos_audio_music_free_frames(void);
size_t ultraos_audio_music_queued_frames(void);
size_t ultraos_audio_music_write(const int16_t *stereo_s16, size_t frames);

/* Telemetria visual ao vivo para osciloscopio e analisador de 8 barras. */
void ultraos_audio_get_waveform(float *out_l, float *out_r, int count);
void ultraos_audio_get_bands(float out8[8]);

/* Encerra thread e libera recursos. */
void ultraos_audio_shutdown(void);

#endif /* ULTRAOS_AUDIO_H */
