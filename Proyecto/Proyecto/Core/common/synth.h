/* Core/common/synth.h — motor de síntesis sustractiva polifónica (DDS -> LPF SVF -> Envolvente AR)
 * Autor: Steven Arley Oquendo Rave
 */
#ifndef SYNTH_H
#define SYNTH_H

#include <stdbool.h>
#include <stdint.h>

#define SYNTH_MAX_VOICES     6U      /* Máximo de notas simultáneas (polifonía) */
#define SYNTH_MIN_OCTAVE     2U      /* Octava mínima (C2 = MIDI 36) */
#define SYNTH_MAX_OCTAVE     6U      /* Octava máxima (C6 = MIDI 84) */
#define SYNTH_MIN_CUTOFF_HZ  150U    /* Frecuencia mínima del filtro pasabajos */
#define SYNTH_MAX_CUTOFF_HZ  8000U   /* Frecuencia máxima del filtro pasabajos */
#define SYNTH_MIN_ATTACK_MS  5U      /* Attack mínimo (evita clics bruscos) */
#define SYNTH_MAX_ATTACK_MS  2000U   /* Attack máximo */
#define SYNTH_MIN_RELEASE_MS 10U     /* Release mínimo */
#define SYNTH_MAX_RELEASE_MS 3000U   /* Release máximo */

/* Formas de onda disponibles (Encoder 2, Página 1) */
typedef enum {
    SYNTH_WAVE_SAW = 0,
    SYNTH_WAVE_SQUARE,
    SYNTH_WAVE_TRIANGLE,
    SYNTH_WAVE_SINE,
    SYNTH_WAVE_COUNT
} synth_wave_t;

/* Niveles de resonancia del filtro pasabajos (Pulsador Encoder 3) */
typedef enum {
    SYNTH_RES_LOW = 0,
    SYNTH_RES_MED,
    SYNTH_RES_HIGH,
    SYNTH_RES_COUNT
} synth_res_t;

/* Precalcula las tablas de seno y notas MIDI e inicializa parámetros por defecto */
void synth_init(void);

/* Genera 'frames' muestras mono y las escribe en estéreo L=R dentro de dst[] (invocada desde audio.c) */
void synth_render(int16_t *dst, uint16_t frames);

/* Disparar / soltar notas usando tecla cromática (0=C .. 11=B) en la octava actual */
void synth_key_on(uint8_t key_index);
void synth_key_off(uint8_t key_index);

/* Disparar / soltar notas directamente por número MIDI (0..127, ej. 60=C4, 69=A4) */
void synth_note_on(uint8_t midi_note);
void synth_note_off(uint8_t midi_note);

/* Pasa todas las voces activas a Release (o silencio inmediato si hard == true) */
void synth_all_notes_off(bool hard);

/* Setters con validación de rango */
bool synth_set_octave(uint8_t octave);
void synth_set_wave(synth_wave_t wave);
bool synth_set_cutoff_hz(uint16_t cutoff_hz);
void synth_set_resonance(synth_res_t res);
bool synth_set_attack_ms(uint16_t attack_ms);
bool synth_set_release_ms(uint16_t release_ms);

/* Getters para consola UART y pantalla OLED */
uint8_t      synth_get_octave(void);
synth_wave_t synth_get_wave(void);
uint16_t     synth_get_cutoff_hz(void);
synth_res_t  synth_get_resonance(void);
uint16_t     synth_get_attack_ms(void);
uint16_t     synth_get_release_ms(void);
uint8_t      synth_get_active_voices(void);
const char  *synth_wave_name(synth_wave_t wave);
const char  *synth_res_name(synth_res_t res);
const char  *synth_get_last_note_name(void);

#endif /* SYNTH_H */
