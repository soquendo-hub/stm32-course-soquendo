/* Core/common/oled.h — driver gráfico modular para pantalla OLED 1.3" SH1106 (128x64) por I2C1
 * Autor: Steven Arley Oquendo Rave
 */
#ifndef OLED_H
#define OLED_H

#include <stdbool.h>
#include <stdint.h>

#define OLED_WIDTH   128U
#define OLED_HEIGHT   64U
#define OLED_PAGES     8U  /* 64 píxeles / 8 píxeles por página */

/*
 * Autodetecta la SH1106 en I2C1 (direcciones 0x3C o 0x3D), envía la secuencia de inicio
 * y limpia la pantalla. Retorna false si no está conectada (sin detener el sintetizador).
 */
bool oled_init(void);

/* Informa si la pantalla SH1106 respondió correctamente al iniciar */
bool oled_is_ready(void);

/* Informa si hay un envío incremental de páginas en curso */
bool oled_is_flushing(void);

/* Primitivas de dibujo sobre el framebuffer local en RAM (1024 bytes) */
void oled_clear(void);
void oled_draw_pixel(uint8_t x, uint8_t y, bool on);
void oled_draw_hline(uint8_t x, uint8_t y, uint8_t len);
void oled_draw_vline(uint8_t x, uint8_t y, uint8_t len);
void oled_draw_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h);
void oled_fill_rect(uint8_t x, uint8_t y, uint8_t w, uint8_t h, bool on);
void oled_draw_bar(uint8_t x, uint8_t y, uint8_t w, uint8_t h, uint8_t percent);
void oled_draw_text(uint8_t x, uint8_t y, const char *text);

/* Marca el framebuffer como modificado para enviarlo por páginas en oled_flush_step() */
void oled_mark_dirty(void);

/*
 * Envía 1 sola página (128 bytes ≈ 3 ms a 400 kHz) por llamada desde app_loop()
 * cuando hay cambios pendientes. Retorna true si aún quedan páginas por enviar.
 */
bool oled_flush_step(void);

/*
 * Dibuja la vista completa del modo SYNTH (barra superior, barras Enc2/Enc3, nota y voces)
 * siguiendo dise_o_funcional_y_modos_del_sintetizador.md y marca el framebuffer para envío.
 */
void oled_render_synth(uint8_t page, uint8_t octave,
                       const char *wave_name, uint8_t wave_idx,
                       uint16_t cutoff_hz, const char *res_name,
                       uint16_t attack_ms, uint16_t release_ms,
                       const char *last_note, uint8_t active_voices,
                       uint8_t max_voices);

/* Dibuja la vista completa del modo DRUMS (BPM, Play/Stop, Vol, Pitch/Kit, patrón y paso) */
void oled_render_drums(uint16_t bpm, bool playing,
                       uint8_t volume_pct, uint16_t pitch_pct,
                       const char *kit_name, const char *pattern_name,
                       uint8_t step_idx, const char *last_pad);

/* Dibuja la vista del modo SEQ con grilla visual de 16 pasos (cursores Play y Edit + REC) */
void oled_render_seq(uint16_t bpm, bool playing, bool rec,
                     uint8_t pat_idx, const char *pat_name,
                     uint8_t edit_step, uint8_t play_step,
                     uint16_t step_mask, const char *edit_note_str);

#endif /* OLED_H */
