/* Core/common/seq.h — secuenciador por pasos (8 patrones x 16 pasos, estilo Groovebox)
 * Autor: Steven Arley Oquendo Rave
 */
#ifndef SEQ_H
#define SEQ_H

#include <stdbool.h>
#include <stdint.h>

#define SEQ_PATTERN_COUNT  8U      /* Bancos 1..4 precargados + 5..8 vacíos de usuario */
#define SEQ_STEPS          16U     /* 16 semicorcheas por patrón */
#define SEQ_NOTE_REST      0xFFU   /* Paso vacío (silencio) */

/* Inicializa los 4 patrones de fábrica, 4 vacíos y el estado del secuenciador */
void seq_init(void);

/*
 * Avanza el reloj del secuenciador 'frames' muestras (invocado desde audio.c justo antes
 * de synth_render()) y dispara synth_note_on / synth_note_off con gate del 65 %.
 */
void seq_process_block(uint16_t frames);

/* Reproducción y sincronización con BPM compartido de DRUMS */
void seq_set_playing(bool playing);
void seq_toggle_play(void);
bool seq_is_playing(void);
void seq_update_bpm(uint16_t bpm);
void seq_get_clock_phase(uint8_t *step_out, uint32_t *sample_cnt_out);

/* Selección de patrón, paso de edición y modo grabación (REC) */
bool    seq_set_pattern(uint8_t pattern_idx);
uint8_t seq_get_pattern(void);
void    seq_set_edit_step(uint8_t step_idx);
void    seq_move_edit_step(int16_t delta);
uint8_t seq_get_edit_step(void);
uint8_t seq_get_play_step(void);
void    seq_set_rec(bool rec);
void    seq_toggle_rec(void);
bool    seq_is_rec(void);

/* Grabación y edición de pasos */
bool seq_record_midi_at_edit(uint8_t midi_note); /* Retorna true si grabó (auto-avanza), false si borró */
bool seq_set_step_note(uint8_t pattern_idx, uint8_t step_idx, uint8_t midi_note);
void seq_clear_step(uint8_t step_idx);
void seq_clear_pattern(uint8_t pattern_idx);

/* Consultas para OLED y consola UART */
uint8_t     seq_get_step_note(uint8_t pattern_idx, uint8_t step_idx);
uint16_t    seq_get_pattern_mask(uint8_t pattern_idx);
const char *seq_pattern_name(uint8_t pattern_idx);
void        seq_format_note(uint8_t midi_note, char *buf, uint32_t size);

#endif /* SEQ_H */
