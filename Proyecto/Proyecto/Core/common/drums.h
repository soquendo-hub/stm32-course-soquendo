/* Core/common/drums.h — caja de ritmos sintetizada en tiempo real (8 pads, 3 kits, 4 ritmos)
 * Autor: Steven Arley Oquendo Rave
 */
#ifndef DRUMS_H
#define DRUMS_H

#include <stdbool.h>
#include <stdint.h>

#define DRUMS_PAD_COUNT      8U    /* Botones 1..8: pads de percusión */
#define DRUMS_PATTERN_COUNT  4U    /* Botones 9..12: 4 ritmos automáticos */
#define DRUMS_STEPS          16U   /* 16 semicorcheas por compás 4/4 */
#define DRUMS_MIN_BPM        60U
#define DRUMS_MAX_BPM        180U
#define DRUMS_MIN_PITCH_PCT  60U   /* 0.60x */
#define DRUMS_MAX_PITCH_PCT  160U  /* 1.60x */

/* Los 8 pads de percusión (mapeados a botones 0..7) */
typedef enum {
    DRUM_KICK = 0,
    DRUM_SNARE,
    DRUM_CHH,
    DRUM_OHH,
    DRUM_TOM1,
    DRUM_TOM2,
    DRUM_CLAP,
    DRUM_CRASH
} drum_pad_t;

/* Los 3 kits de batería (cambiados con SW del Encoder 3) */
typedef enum {
    DRUM_KIT_ELEC = 0,  /* Estilo 808 electrónico */
    DRUM_KIT_ACOU,      /* Percusión más seca/acústica */
    DRUM_KIT_LOFI,      /* Retro 8-bit (bitcrush + sample-and-hold) */
    DRUM_KIT_COUNT
} drum_kit_t;

/* Inicializa la tabla de seno, parámetros por defecto y silencia todas las voces */
void drums_init(void);

/*
 * Avanza el reloj de ritmos (si playing==true), sintetiza los pads activos y
 * SUMA la señal de batería al buffer estéreo dst[] (ya llenado por synth_render()).
 */
void drums_mix_add(int16_t *dst, uint16_t frames);

/* Dispara uno de los 8 pads en vivo (0..7) */
void drums_trigger(drum_pad_t pad);

/* Control de ritmos automáticos (patrones 0..3) */
void drums_select_pattern(uint8_t pattern_idx, bool auto_play);
void drums_set_playing(bool playing);
void drums_toggle_play(void);

/* Setters con validación de rango */
bool drums_set_bpm(uint16_t bpm);
bool drums_set_volume(uint8_t volume_pct);
bool drums_set_pitch_pct(uint16_t pitch_pct);
void drums_set_kit(drum_kit_t kit);

/* Getters para OLED y consola UART */
uint16_t    drums_get_bpm(void);
uint8_t     drums_get_volume(void);
uint16_t    drums_get_pitch_pct(void);
drum_kit_t  drums_get_kit(void);
bool        drums_is_playing(void);
uint8_t     drums_get_pattern(void);
uint8_t     drums_get_current_step(void);
void        drums_get_clock_phase(uint8_t *step_out, uint32_t *sample_cnt_out);
void        drums_sync_start(uint8_t step, uint32_t sample_cnt);
const char *drums_kit_name(drum_kit_t kit);
const char *drums_pattern_name(uint8_t pattern_idx);
const char *drums_pad_name(drum_pad_t pad);
const char *drums_get_last_pad_name(void);

#endif /* DRUMS_H */
