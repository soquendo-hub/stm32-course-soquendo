/* Core/app_synth/app.c — aplicación principal del sintetizador STM32F411
 * Autor: Steven Arley Oquendo Rave
 *
 * Etapa 4: Transporte USART2 DMA ping-pong + Audio I2S2/SYNTH + 12 botones + 3 encoders HW + FSM.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "stm32f4xx_hal.h"
#include "app.h"
#include "system.h"
#include "cmd_parser.h"
#include "commands.h"
#include "audio.h"
#include "synth.h"
#include "drums.h"
#include "seq.h"
#include "controls.h"
#include "i2c.h"
#include "oled.h"

#define RX_BLOCK_SIZE  32U      /* Tamaño de cada bloque RX DMA (ping-pong A/B) */
#define TX_BUF_SIZE    1024U    /* Capacidad de la cola de transmisión TX no bloqueante */
#define LINE_MAX_LEN   63U      /* Longitud máxima de un comando sin contar '\0' */
#define KEY_NOT_HELD   0xFFU    /* Marca que un botón físico no tiene nota MIDI activa */

/* Ensamblador de líneas: une bytes recibidos en uno o varios bloques DMA hasta Enter */
static char line[LINE_MAX_LEN + 1U];
static uint16_t line_len = 0U;
static bool line_too_long = false;

/* Bloques ping-pong de recepción UART DMA (alternan propiedad entre la ISR y app_loop) */
typedef struct {
    uint8_t data[RX_BLOCK_SIZE];
    volatile uint16_t size;
    volatile bool ready;
} rx_block_t;

static rx_block_t rx_block[2];
static volatile uint8_t rx_dma_index = 0U;
static volatile bool rx_paused = false;
static volatile uint32_t rx_pause_count = 0U;

/* Doble buffer de transmisión TX no bloqueante: app_loop llena tx_fill y DMA lee tx_dma_buf */
static UART_HandleTypeDef huart2;
static DMA_HandleTypeDef hdma_usart2_rx;
static DMA_HandleTypeDef hdma_usart2_tx;
static uint8_t tx_fill[TX_BUF_SIZE];
static uint16_t tx_fill_len = 0U;
static uint8_t tx_dma_buf[TX_BUF_SIZE];
static volatile bool tx_busy = false;

/* Contadores de errores UART registrados en ISR e impresos fuera de interrupción */
static volatile uint32_t rx_error_count = 0U;
static volatile uint32_t rx_last_error = 0U;

/* Recuerda qué nota MIDI disparó cada botón (0..11) para evitar notas pegadas al cambiar de octava */
static uint8_t key_midi_held[CONTROLS_KEY_COUNT];

/* ---- Máquina de Estados Finitos (FSM) no bloqueante del sintetizador ---- */
typedef enum {
    APP_STATE_SYNTH_TIMBRE = 0, /* SYNTH P1: Enc2 = Onda, Enc3 = Cutoff, SW3 = Resonancia */
    APP_STATE_SYNTH_ENV,        /* SYNTH P2: Enc2 = Attack, Enc3 = Release */
    APP_STATE_DRUMS,            /* DRUMS: Enc1 = BPM, Enc2 = Vol/Play, Enc3 = Pitch/Kit */
    APP_STATE_SEQ,              /* SEQ: Enc1 = BPM, Enc2 = Patrón/Play, Enc3 = Paso/REC */
    APP_STATE_COUNT
} app_state_t;

typedef enum {
    APP_EVENT_NONE = 0,
    APP_EVENT_ENC1_SW,          /* Pulsador Enc 1: cambio de modo principal (futuro DRUMS/SEQ) */
    APP_EVENT_ENC2_SW,          /* Pulsador Enc 2: alterna Página 1 <-> Página 2 */
    APP_EVENT_ENC3_SW,          /* Pulsador Enc 3: cicla Resonancia (LOW -> MED -> HIGH) */
    APP_EVENT_ENC1_TURN,        /* Giro Enc 1: cambia Octava */
    APP_EVENT_ENC2_TURN,        /* Giro Enc 2: Onda (P1) o Attack (P2) */
    APP_EVENT_ENC3_TURN         /* Giro Enc 3: Cutoff (P1) o Release (P2) */
} app_event_t;

static app_state_t app_current_state = APP_STATE_SYNTH_TIMBRE;
static bool        app_state_entry   = true;
static int16_t     pending_enc_delta = 0;

/* Prototipos privados */
static void        uart2_init(void);
static void        uart2_start_rx(void);
static void        uart2_send_bytes(const uint8_t *data, uint16_t length);
static void        uart2_send_text(const char *text);
static void        uart2_flush(void);
static void        line_add_byte(uint8_t new_byte);
static void        line_execute(void);
static void        keys_update(void);
static void        release_all_held_keys(void);
static app_event_t app_get_next_event(void);
static void        app_fsm_step(void);
static void        adjust_octave(int16_t delta);
static void        adjust_wave(int16_t delta);
static void        adjust_cutoff(int16_t delta);
static void        adjust_attack(int16_t delta);
static void        adjust_release(int16_t delta);
static void        cycle_resonance(void);
static void        adjust_bpm(int16_t delta);
static void        adjust_drum_volume(int16_t delta);
static void        adjust_drum_pitch(int16_t delta);
static void        cycle_drum_kit(void);
static void        adjust_seq_pattern(int16_t delta);
static void        adjust_seq_step(int16_t delta);
static void        oled_refresh_update(void);

void app_init(void)
{
    for (uint32_t i = 0U; i < CONTROLS_KEY_COUNT; i++) {
        key_midi_held[i] = KEY_NOT_HELD;
    }

    /* 1. Inicializar motores de síntesis, batería y secuenciador ANTES de arrancar el DMA de audio */
    synth_init();
    drums_init();
    seq_init();

    /* 2. Inicializar entradas físicas (12 botones + 3 encoders HW en TIM3/TIM4/TIM1) */
    if (!controls_init()) {
        Error_Handler();
    }

    /* 3. Inicializar bus I2C1 (PB8/PB9 a 400 kHz) y sondear OLED SH1106 (si falta, sigue operando) */
    if (!i2c_init()) {
        Error_Handler();
    }
    (void)oled_init();

    /* 4. Arrancar salida I2S2 + DMA1_Stream4 circular */
    if (!audio_init()) {
        Error_Handler();
    }

    /* 5. Arrancar consola UART2 DMA ping-pong */
    uart2_init();
    uart2_send_text("\r\nSintetizador STM32F411 listo (SYNTH + DRUMS + SEQ + OLED ");
    uart2_send_text(oled_is_ready() ? "OK).\r\n" : "ausente).\r\n");
    uart2_send_text("Escribe 'help', 'info', 'inputs' o toca los botones.\r\n> ");
    uart2_start_rx();
}

void app_loop(void)
{
    static uint8_t read_index = 0U;
    static uint32_t reported_errors = 0U;
    static uint32_t reported_pauses = 0U;
    char msg[64];

    /* 1. Consumir bloque RX DMA si la ISR ya lo marcó listo */
    if (rx_block[read_index].ready) {
        bool restart_rx;

        for (uint16_t i = 0U; i < rx_block[read_index].size; i++) {
            line_add_byte(rx_block[read_index].data[i]);
        }

        __disable_irq();
        rx_block[read_index].ready = false;
        restart_rx = rx_paused;
        rx_paused = false;
        __enable_irq();

        if (restart_rx) {
            rx_dma_index = read_index;
            uart2_start_rx();
        }
        read_index = (uint8_t)(1U - read_index);
    }

    /* 2. Reportar en contexto normal cualquier error UART registrado en la ISR */
    if (rx_error_count != reported_errors) {
        reported_errors = rx_error_count;
        (void)snprintf(msg, sizeof msg, "\r\n[uart error 0x%02lX, RX reiniciada]\r\n",
                       (unsigned long)rx_last_error);
        uart2_send_text(msg);
    }
    if (rx_pause_count != reported_pauses) {
        reported_pauses = rx_pause_count;
        uart2_send_text("\r\n[uart RX pausada: ambos bloques ocupados]\r\n");
    }

    /* 3. Escanear 12 botones y 3 encoders cada 5 ms (no bloqueante) */
    if (controls_update()) {
        keys_update();
    }

    /* 4. Avanzar un paso de la máquina de estados finitos */
    app_fsm_step();

    /* 5. Refrescar OLED SH1106 (~12 FPS) por página desde app_loop(), nunca en IRQ de audio */
    oled_refresh_update();

    /* 6. Enviar por DMA TX lo que se haya acumulado en tx_fill[] sin bloquear */
    uart2_flush();
}

/* ---- Teclado de 12 botones y FSM del sintetizador ---- */

static void release_all_held_keys(void)
{
    for (uint8_t k = 0U; k < CONTROLS_KEY_COUNT; k++) {
        if (key_midi_held[k] != KEY_NOT_HELD) {
            synth_note_off(key_midi_held[k]);
            key_midi_held[k] = KEY_NOT_HELD;
        }
    }
}

static void keys_update(void)
{
    char msg[64];

    if (app_current_state == APP_STATE_DRUMS) {
        for (uint8_t k = 0U; k < CONTROLS_KEY_COUNT; k++) {
            /* Consumir eventos de soltado para mantener el buffer limpio al volver a SYNTH */
            (void)controls_take_key_released(k);
            if (controls_take_key_pressed(k)) {
                audio_set_test_tone(0U);
                if (k < DRUMS_PAD_COUNT) {
                    drums_trigger((drum_pad_t)k);
                } else {
                    uint8_t pat = (uint8_t)(k - DRUMS_PAD_COUNT);
                    drums_select_pattern(pat, true);
                    (void)snprintf(msg, sizeof msg, "\r\n[DRUMS] Ritmo %u: %s (PLAY)\r\n> ",
                                   (unsigned int)(pat + 1U), drums_pattern_name(pat));
                    uart2_send_text(msg);
                }
            }
        }
        return;
    }

    if (app_current_state == APP_STATE_SEQ) {
        for (uint8_t k = 0U; k < CONTROLS_KEY_COUNT; k++) {
            if (controls_take_key_pressed(k)) {
                uint8_t midi = (uint8_t)(((synth_get_octave() + 1U) * 12U) + k);
                audio_set_test_tone(0U);
                key_midi_held[k] = midi;
                synth_note_on(midi);

                if (seq_is_rec()) {
                    uint8_t edited_step = seq_get_edit_step();
                    bool recorded = seq_record_midi_at_edit(midi);
                    char note_str[8];
                    seq_format_note(midi, note_str, sizeof note_str);
                    if (recorded) {
                        (void)snprintf(msg, sizeof msg, "\r\n[SEQ REC] P%u S%02u = %s (-> S%02u)\r\n> ",
                                       (unsigned int)(seq_get_pattern() + 1U),
                                       (unsigned int)(edited_step + 1U),
                                       note_str,
                                       (unsigned int)(seq_get_edit_step() + 1U));
                    } else {
                        (void)snprintf(msg, sizeof msg, "\r\n[SEQ REC] P%u S%02u borrado (---)\r\n> ",
                                       (unsigned int)(seq_get_pattern() + 1U),
                                       (unsigned int)(edited_step + 1U));
                    }
                    uart2_send_text(msg);
                }
            }
            if (controls_take_key_released(k)) {
                if (key_midi_held[k] != KEY_NOT_HELD) {
                    synth_note_off(key_midi_held[k]);
                    key_midi_held[k] = KEY_NOT_HELD;
                }
            }
        }
        return;
    }

    for (uint8_t k = 0U; k < CONTROLS_KEY_COUNT; k++) {
        if (controls_take_key_pressed(k)) {
            uint8_t midi = (uint8_t)(((synth_get_octave() + 1U) * 12U) + k);
            audio_set_test_tone(0U);
            key_midi_held[k] = midi;
            synth_note_on(midi);
        }
        if (controls_take_key_released(k)) {
            if (key_midi_held[k] != KEY_NOT_HELD) {
                synth_note_off(key_midi_held[k]);
                key_midi_held[k] = KEY_NOT_HELD;
            }
        }
    }
}

/* Evalúa los eventos de los encoders en orden de prioridad y devuelve el siguiente evento para la FSM */
static app_event_t app_get_next_event(void)
{
    int16_t delta;

    if (controls_take_enc_pressed(ENC_1)) {
        return APP_EVENT_ENC1_SW;
    }
    if (controls_take_enc_pressed(ENC_2)) {
        return APP_EVENT_ENC2_SW;
    }
    if (controls_take_enc_pressed(ENC_3)) {
        return APP_EVENT_ENC3_SW;
    }

    delta = controls_take_enc_delta(ENC_1);
    if (delta != 0) {
        pending_enc_delta = delta;
        return APP_EVENT_ENC1_TURN;
    }
    delta = controls_take_enc_delta(ENC_2);
    if (delta != 0) {
        pending_enc_delta = delta;
        return APP_EVENT_ENC2_TURN;
    }
    delta = controls_take_enc_delta(ENC_3);
    if (delta != 0) {
        pending_enc_delta = delta;
        return APP_EVENT_ENC3_TURN;
    }

    return APP_EVENT_NONE;
}

static void app_fsm_step(void)
{
    app_event_t event;
    char msg[96];

    if ((uint32_t)app_current_state >= (uint32_t)APP_STATE_COUNT) {
        app_current_state = APP_STATE_SYNTH_TIMBRE;
        app_state_entry = true;
    }

    event = app_get_next_event();

    switch (app_current_state) {
    case APP_STATE_SYNTH_TIMBRE:
        if (app_state_entry) {
            app_state_entry = false;
            (void)snprintf(msg, sizeof msg,
                           "\r\n[SYNTH P1/2 Timbre] Oct:%u Wave:%s Cutoff:%uHz Res:%s\r\n> ",
                           (unsigned int)synth_get_octave(),
                           synth_wave_name(synth_get_wave()),
                           (unsigned int)synth_get_cutoff_hz(),
                           synth_res_name(synth_get_resonance()));
            uart2_send_text(msg);
        }

        if (event == APP_EVENT_ENC2_SW) {
            app_current_state = APP_STATE_SYNTH_ENV;
            app_state_entry = true;
        } else if (event == APP_EVENT_ENC1_SW) {
            release_all_held_keys();
            app_current_state = APP_STATE_DRUMS;
            app_state_entry = true;
        } else if (event == APP_EVENT_ENC3_SW) {
            cycle_resonance();
        } else if (event == APP_EVENT_ENC1_TURN) {
            adjust_octave(pending_enc_delta);
        } else if (event == APP_EVENT_ENC2_TURN) {
            adjust_wave(pending_enc_delta);
        } else if (event == APP_EVENT_ENC3_TURN) {
            adjust_cutoff(pending_enc_delta);
        }
        break;

    case APP_STATE_SYNTH_ENV:
        if (app_state_entry) {
            app_state_entry = false;
            (void)snprintf(msg, sizeof msg,
                           "\r\n[SYNTH P2/2 Envolvente] Oct:%u Attack:%ums Release:%ums\r\n> ",
                           (unsigned int)synth_get_octave(),
                           (unsigned int)synth_get_attack_ms(),
                           (unsigned int)synth_get_release_ms());
            uart2_send_text(msg);
        }

        if (event == APP_EVENT_ENC2_SW) {
            app_current_state = APP_STATE_SYNTH_TIMBRE;
            app_state_entry = true;
        } else if (event == APP_EVENT_ENC1_SW) {
            release_all_held_keys();
            app_current_state = APP_STATE_DRUMS;
            app_state_entry = true;
        } else if (event == APP_EVENT_ENC3_SW) {
            cycle_resonance();
        } else if (event == APP_EVENT_ENC1_TURN) {
            adjust_octave(pending_enc_delta);
        } else if (event == APP_EVENT_ENC2_TURN) {
            adjust_attack(pending_enc_delta);
        } else if (event == APP_EVENT_ENC3_TURN) {
            adjust_release(pending_enc_delta);
        }
        break;

    case APP_STATE_DRUMS:
        if (app_state_entry) {
            app_state_entry = false;
            (void)snprintf(msg, sizeof msg,
                           "\r\n[DRUMS] BPM:%u Vol:%u%% Pitch:%u%% Kit:%s Pat:%s (%s)\r\n> ",
                           (unsigned int)drums_get_bpm(),
                           (unsigned int)drums_get_volume(),
                           (unsigned int)drums_get_pitch_pct(),
                           drums_kit_name(drums_get_kit()),
                           drums_pattern_name(drums_get_pattern()),
                           drums_is_playing() ? "PLAY" : "STOP");
            uart2_send_text(msg);
        }

        if (event == APP_EVENT_ENC1_SW) {
            app_current_state = APP_STATE_SEQ;
            app_state_entry = true;
        } else if (event == APP_EVENT_ENC2_SW) {
            audio_set_test_tone(0U);
            drums_toggle_play();
            (void)snprintf(msg, sizeof msg, "\r\n[DRUMS] %s (%s)\r\n> ",
                           drums_is_playing() ? "PLAY" : "STOP",
                           drums_pattern_name(drums_get_pattern()));
            uart2_send_text(msg);
        } else if (event == APP_EVENT_ENC3_SW) {
            cycle_drum_kit();
        } else if (event == APP_EVENT_ENC1_TURN) {
            adjust_bpm(pending_enc_delta);
        } else if (event == APP_EVENT_ENC2_TURN) {
            adjust_drum_volume(pending_enc_delta);
        } else if (event == APP_EVENT_ENC3_TURN) {
            adjust_drum_pitch(pending_enc_delta);
        }
        break;

    case APP_STATE_SEQ:
        if (app_state_entry) {
            app_state_entry = false;
            char note_str[8];
            seq_format_note(seq_get_step_note(seq_get_pattern(), seq_get_edit_step()),
                            note_str, sizeof note_str);
            (void)snprintf(msg, sizeof msg,
                           "\r\n[SEQ] P%u/8 (%s) BPM:%u %s REC:%s S%02u=%s\r\n> ",
                           (unsigned int)(seq_get_pattern() + 1U),
                           seq_pattern_name(seq_get_pattern()),
                           (unsigned int)drums_get_bpm(),
                           seq_is_playing() ? "PLAY" : "STOP",
                           seq_is_rec() ? "ON" : "OFF",
                           (unsigned int)(seq_get_edit_step() + 1U),
                           note_str);
            uart2_send_text(msg);
        }

        if (event == APP_EVENT_ENC1_SW) {
            release_all_held_keys();
            app_current_state = APP_STATE_SYNTH_TIMBRE;
            app_state_entry = true;
        } else if (event == APP_EVENT_ENC2_SW) {
            audio_set_test_tone(0U);
            seq_toggle_play();
            (void)snprintf(msg, sizeof msg, "\r\n[SEQ] %s (P%u %s @ %u BPM)\r\n> ",
                           seq_is_playing() ? "PLAY" : "STOP",
                           (unsigned int)(seq_get_pattern() + 1U),
                           seq_pattern_name(seq_get_pattern()),
                           (unsigned int)drums_get_bpm());
            uart2_send_text(msg);
        } else if (event == APP_EVENT_ENC3_SW) {
            seq_toggle_rec();
            (void)snprintf(msg, sizeof msg, "\r\n[SEQ] REC = %s\r\n> ",
                           seq_is_rec() ? "ON" : "OFF");
            uart2_send_text(msg);
        } else if (event == APP_EVENT_ENC1_TURN) {
            adjust_bpm(pending_enc_delta);
        } else if (event == APP_EVENT_ENC2_TURN) {
            adjust_seq_pattern(pending_enc_delta);
        } else if (event == APP_EVENT_ENC3_TURN) {
            adjust_seq_step(pending_enc_delta);
        }
        break;

    case APP_STATE_COUNT:
    default:
        app_current_state = APP_STATE_SYNTH_TIMBRE;
        app_state_entry = true;
        break;
    }
}

/* ---- Helpers de ajuste de parámetros desde los encoders ---- */

static void adjust_octave(int16_t delta)
{
    int32_t next = (int32_t)synth_get_octave() + (int32_t)delta;
    char msg[48];

    if (next < (int32_t)SYNTH_MIN_OCTAVE) {
        next = (int32_t)SYNTH_MIN_OCTAVE;
    } else if (next > (int32_t)SYNTH_MAX_OCTAVE) {
        next = (int32_t)SYNTH_MAX_OCTAVE;
    }

    if ((uint8_t)next != synth_get_octave()) {
        (void)synth_set_octave((uint8_t)next);
        (void)snprintf(msg, sizeof msg, "\r\n[ENC1] Octava = %ld\r\n> ", (long)next);
        uart2_send_text(msg);
    }
}

static void adjust_wave(int16_t delta)
{
    int32_t count = (int32_t)SYNTH_WAVE_COUNT;
    int32_t idx   = ((int32_t)synth_get_wave() + (int32_t)delta) % count;
    char msg[48];

    if (idx < 0) {
        idx += count;
    }
    synth_set_wave((synth_wave_t)idx);
    (void)snprintf(msg, sizeof msg, "\r\n[ENC2 P1] Wave = %s\r\n> ",
                   synth_wave_name(synth_get_wave()));
    uart2_send_text(msg);
}

static void adjust_cutoff(int16_t delta)
{
    int32_t cur  = (int32_t)synth_get_cutoff_hz();
    int32_t step = (cur < 500) ? 50 : ((cur < 2000) ? 100 : 250);
    int32_t next = cur + ((int32_t)delta * step);
    char msg[48];

    if (next < (int32_t)SYNTH_MIN_CUTOFF_HZ) {
        next = (int32_t)SYNTH_MIN_CUTOFF_HZ;
    } else if (next > (int32_t)SYNTH_MAX_CUTOFF_HZ) {
        next = (int32_t)SYNTH_MAX_CUTOFF_HZ;
    }

    if ((uint16_t)next != synth_get_cutoff_hz()) {
        (void)synth_set_cutoff_hz((uint16_t)next);
        (void)snprintf(msg, sizeof msg, "\r\n[ENC3 P1] Cutoff = %ld Hz\r\n> ", (long)next);
        uart2_send_text(msg);
    }
}

static void adjust_attack(int16_t delta)
{
    int32_t cur  = (int32_t)synth_get_attack_ms();
    int32_t step = (cur < 100) ? 10 : ((cur < 500) ? 25 : 100);
    int32_t next = cur + ((int32_t)delta * step);
    char msg[48];

    if (next < (int32_t)SYNTH_MIN_ATTACK_MS) {
        next = (int32_t)SYNTH_MIN_ATTACK_MS;
    } else if (next > (int32_t)SYNTH_MAX_ATTACK_MS) {
        next = (int32_t)SYNTH_MAX_ATTACK_MS;
    }

    if ((uint16_t)next != synth_get_attack_ms()) {
        (void)synth_set_attack_ms((uint16_t)next);
        (void)snprintf(msg, sizeof msg, "\r\n[ENC2 P2] Attack = %ld ms\r\n> ", (long)next);
        uart2_send_text(msg);
    }
}

static void adjust_release(int16_t delta)
{
    int32_t cur  = (int32_t)synth_get_release_ms();
    int32_t step = (cur < 100) ? 10 : ((cur < 500) ? 50 : 150);
    int32_t next = cur + ((int32_t)delta * step);
    char msg[48];

    if (next < (int32_t)SYNTH_MIN_RELEASE_MS) {
        next = (int32_t)SYNTH_MIN_RELEASE_MS;
    } else if (next > (int32_t)SYNTH_MAX_RELEASE_MS) {
        next = (int32_t)SYNTH_MAX_RELEASE_MS;
    }

    if ((uint16_t)next != synth_get_release_ms()) {
        (void)synth_set_release_ms((uint16_t)next);
        (void)snprintf(msg, sizeof msg, "\r\n[ENC3 P2] Release = %ld ms\r\n> ", (long)next);
        uart2_send_text(msg);
    }
}

static void cycle_resonance(void)
{
    synth_res_t next = (synth_res_t)(((uint32_t)synth_get_resonance() + 1U) % (uint32_t)SYNTH_RES_COUNT);
    char msg[48];

    synth_set_resonance(next);
    (void)snprintf(msg, sizeof msg, "\r\n[ENC3 SW] Res = %s\r\n> ",
                   synth_res_name(synth_get_resonance()));
    uart2_send_text(msg);
}

static void adjust_bpm(int16_t delta)
{
    int32_t next = (int32_t)drums_get_bpm() + ((int32_t)delta * 2);
    char msg[48];

    if (next < (int32_t)DRUMS_MIN_BPM) {
        next = (int32_t)DRUMS_MIN_BPM;
    } else if (next > (int32_t)DRUMS_MAX_BPM) {
        next = (int32_t)DRUMS_MAX_BPM;
    }

    if ((uint16_t)next != drums_get_bpm()) {
        (void)drums_set_bpm((uint16_t)next);
        (void)snprintf(msg, sizeof msg, "\r\n[DRUMS ENC1] BPM = %ld\r\n> ", (long)next);
        uart2_send_text(msg);
    }
}

static void adjust_drum_volume(int16_t delta)
{
    int32_t next = (int32_t)drums_get_volume() + ((int32_t)delta * 5);
    char msg[48];

    if (next < 0) {
        next = 0;
    } else if (next > 100) {
        next = 100;
    }

    if ((uint8_t)next != drums_get_volume()) {
        (void)drums_set_volume((uint8_t)next);
        (void)snprintf(msg, sizeof msg, "\r\n[DRUMS ENC2] Vol = %ld%%\r\n> ", (long)next);
        uart2_send_text(msg);
    }
}

static void adjust_drum_pitch(int16_t delta)
{
    int32_t next = (int32_t)drums_get_pitch_pct() + ((int32_t)delta * 5);
    char msg[48];

    if (next < (int32_t)DRUMS_MIN_PITCH_PCT) {
        next = (int32_t)DRUMS_MIN_PITCH_PCT;
    } else if (next > (int32_t)DRUMS_MAX_PITCH_PCT) {
        next = (int32_t)DRUMS_MAX_PITCH_PCT;
    }

    if ((uint16_t)next != drums_get_pitch_pct()) {
        (void)drums_set_pitch_pct((uint16_t)next);
        (void)snprintf(msg, sizeof msg, "\r\n[DRUMS ENC3] Pitch = %ld%%\r\n> ", (long)next);
        uart2_send_text(msg);
    }
}

static void cycle_drum_kit(void)
{
    drum_kit_t next = (drum_kit_t)(((uint32_t)drums_get_kit() + 1U) % (uint32_t)DRUM_KIT_COUNT);
    char msg[48];

    drums_set_kit(next);
    (void)snprintf(msg, sizeof msg, "\r\n[DRUMS ENC3 SW] Kit = %s\r\n> ",
                   drums_kit_name(drums_get_kit()));
    uart2_send_text(msg);
}

static void adjust_seq_pattern(int16_t delta)
{
    int32_t count = (int32_t)SEQ_PATTERN_COUNT;
    int32_t next  = ((int32_t)seq_get_pattern() + (int32_t)delta) % count;
    char msg[64];

    if (next < 0) {
        next += count;
    }
    (void)seq_set_pattern((uint8_t)next);
    (void)snprintf(msg, sizeof msg, "\r\n[SEQ ENC2] Patron %ld/8 (%s)\r\n> ",
                   (long)(next + 1), seq_pattern_name((uint8_t)next));
    uart2_send_text(msg);
}

static void adjust_seq_step(int16_t delta)
{
    char note_str[8];
    char msg[64];

    seq_move_edit_step(delta);
    seq_format_note(seq_get_step_note(seq_get_pattern(), seq_get_edit_step()),
                    note_str, sizeof note_str);
    (void)snprintf(msg, sizeof msg, "\r\n[SEQ ENC3] Paso %02u/16 = %s\r\n> ",
                   (unsigned int)(seq_get_edit_step() + 1U), note_str);
    uart2_send_text(msg);
}

/*
 * Dibuja el framebuffer cada 80 ms (~12.5 FPS) y envía 1 página (128 B ≈ 3 ms) cada 10 ms.
 * Así los botones (cada 5 ms) y el audio I2S (DMA prioridad 1) nunca sufren bloqueos.
 */
static void oled_refresh_update(void)
{
    static uint32_t last_render_ms = 0U;
    static uint32_t last_page_ms   = 0U;
    uint32_t now_ms = HAL_GetTick();

    if (!oled_is_ready()) {
        return;
    }

    if (!oled_is_flushing() && ((now_ms - last_render_ms) >= 80U)) {
        last_render_ms = now_ms;
        if (app_current_state == APP_STATE_DRUMS) {
            oled_render_drums(drums_get_bpm(),
                              drums_is_playing(),
                              drums_get_volume(),
                              drums_get_pitch_pct(),
                              drums_kit_name(drums_get_kit()),
                              drums_pattern_name(drums_get_pattern()),
                              drums_get_current_step(),
                              drums_get_last_pad_name());
        } else if (app_current_state == APP_STATE_SEQ) {
            char note_str[8];
            uint8_t pat = seq_get_pattern();
            uint8_t edit_step = seq_get_edit_step();
            seq_format_note(seq_get_step_note(pat, edit_step), note_str, sizeof note_str);
            oled_render_seq(drums_get_bpm(),
                            seq_is_playing(),
                            seq_is_rec(),
                            pat,
                            seq_pattern_name(pat),
                            edit_step,
                            seq_get_play_step(),
                            seq_get_pattern_mask(pat),
                            note_str);
        } else {
            uint8_t page = (app_current_state == APP_STATE_SYNTH_ENV) ? 2U : 1U;
            oled_render_synth(page,
                              synth_get_octave(),
                              synth_wave_name(synth_get_wave()),
                              (uint8_t)synth_get_wave(),
                              synth_get_cutoff_hz(),
                              synth_res_name(synth_get_resonance()),
                              synth_get_attack_ms(),
                              synth_get_release_ms(),
                              synth_get_last_note_name(),
                              synth_get_active_voices(),
                              SYNTH_MAX_VOICES);
        }
    }

    if ((now_ms - last_page_ms) >= 10U) {
        last_page_ms = now_ms;
        (void)oled_flush_step();
    }
}

/* ---- Vectores de interrupción y hooks HAL de USART2 / DMA1 ---- */

void USART2_IRQHandler(void)
{
    HAL_UART_IRQHandler(&huart2);
}

void DMA1_Stream5_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_rx);
}

void DMA1_Stream6_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_tx);
}

void HAL_UART_MspInit(UART_HandleTypeDef *huart)
{
    GPIO_InitTypeDef gpio = {0};

    if (huart->Instance != USART2) {
        return;
    }

    __HAL_RCC_USART2_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_DMA1_CLK_ENABLE();

    gpio.Pin       = GPIO_PIN_2 | GPIO_PIN_3;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_PULLUP;
    gpio.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
    gpio.Alternate = GPIO_AF7_USART2;
    HAL_GPIO_Init(GPIOA, &gpio);

    hdma_usart2_rx.Instance                 = DMA1_Stream5;
    hdma_usart2_rx.Init.Channel             = DMA_CHANNEL_4;
    hdma_usart2_rx.Init.Direction           = DMA_PERIPH_TO_MEMORY;
    hdma_usart2_rx.Init.PeriphInc           = DMA_PINC_DISABLE;
    hdma_usart2_rx.Init.MemInc              = DMA_MINC_ENABLE;
    hdma_usart2_rx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_usart2_rx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;
    hdma_usart2_rx.Init.Mode                = DMA_NORMAL;
    hdma_usart2_rx.Init.Priority            = DMA_PRIORITY_MEDIUM;
    hdma_usart2_rx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE;
    if (HAL_DMA_Init(&hdma_usart2_rx) != HAL_OK) {
        Error_Handler();
    }
    __HAL_LINKDMA(huart, hdmarx, hdma_usart2_rx);

    hdma_usart2_tx.Instance                 = DMA1_Stream6;
    hdma_usart2_tx.Init.Channel             = DMA_CHANNEL_4;
    hdma_usart2_tx.Init.Direction           = DMA_MEMORY_TO_PERIPH;
    hdma_usart2_tx.Init.PeriphInc           = DMA_PINC_DISABLE;
    hdma_usart2_tx.Init.MemInc              = DMA_MINC_ENABLE;
    hdma_usart2_tx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_usart2_tx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;
    hdma_usart2_tx.Init.Mode                = DMA_NORMAL;
    hdma_usart2_tx.Init.Priority            = DMA_PRIORITY_LOW;
    hdma_usart2_tx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE;
    if (HAL_DMA_Init(&hdma_usart2_tx) != HAL_OK) {
        Error_Handler();
    }
    __HAL_LINKDMA(huart, hdmatx, hdma_usart2_tx);

    HAL_NVIC_SetPriority(DMA1_Stream5_IRQn, 2U, 0U);
    HAL_NVIC_EnableIRQ(DMA1_Stream5_IRQn);
    HAL_NVIC_SetPriority(USART2_IRQn, 2U, 0U);
    HAL_NVIC_EnableIRQ(USART2_IRQn);
    HAL_NVIC_SetPriority(DMA1_Stream6_IRQn, 2U, 0U);
    HAL_NVIC_EnableIRQ(DMA1_Stream6_IRQn);
}

void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
    if ((huart->Instance == USART2) &&
        (HAL_UARTEx_GetRxEventType(huart) != HAL_UART_RXEVENT_HT)) {
        uint8_t filled_index = rx_dma_index;
        uint8_t other_index = (uint8_t)(1U - filled_index);

        rx_block[filled_index].size = Size;
        rx_block[filled_index].ready = true;
        if (!rx_block[other_index].ready) {
            rx_dma_index = other_index;
            uart2_start_rx();
        } else {
            rx_paused = true;
            rx_pause_count++;
        }
    }
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        rx_last_error = HAL_UART_GetError(huart);
        rx_error_count++;
        if (huart->gState == HAL_UART_STATE_READY) {
            tx_busy = false;
        }
        if (!rx_paused) {
            uart2_start_rx();
        }
    }
}

void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        tx_busy = false;
    }
}

/* ---- Funciones privadas de transporte UART y ensamblado de líneas ---- */

static void uart2_init(void)
{
    huart2.Instance          = USART2;
    huart2.Init.BaudRate     = 115200U;
    huart2.Init.WordLength   = UART_WORDLENGTH_8B;
    huart2.Init.StopBits     = UART_STOPBITS_1;
    huart2.Init.Parity       = UART_PARITY_NONE;
    huart2.Init.Mode         = UART_MODE_TX_RX;
    huart2.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart2.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&huart2) != HAL_OK) {
        Error_Handler();
    }
}

static void uart2_start_rx(void)
{
    if (HAL_UARTEx_ReceiveToIdle_DMA(&huart2, rx_block[rx_dma_index].data,
                                     RX_BLOCK_SIZE) == HAL_OK) {
        __HAL_DMA_DISABLE_IT(&hdma_usart2_rx, DMA_IT_HT);
    }
}

static void uart2_send_bytes(const uint8_t *data, uint16_t length)
{
    if (length > (TX_BUF_SIZE - tx_fill_len)) {
        return;
    }
    memcpy(&tx_fill[tx_fill_len], data, length);
    tx_fill_len = (uint16_t)(tx_fill_len + length);
}

static void uart2_send_text(const char *text)
{
    uart2_send_bytes((const uint8_t *)text, (uint16_t)strlen(text));
}

static void uart2_flush(void)
{
    if ((!tx_busy) && (tx_fill_len > 0U)) {
        memcpy(tx_dma_buf, tx_fill, tx_fill_len);
        tx_busy = true;
        if (HAL_UART_Transmit_DMA(&huart2, tx_dma_buf, tx_fill_len) == HAL_OK) {
            tx_fill_len = 0U;
        } else {
            tx_busy = false;
        }
    }
}

static void line_add_byte(uint8_t new_byte)
{
    static uint8_t previous_byte = 0U;

    if ((new_byte == '\n') && (previous_byte == '\r')) {
        previous_byte = new_byte;
        return;
    }
    previous_byte = new_byte;

    if ((new_byte == '\r') || (new_byte == '\n')) {
        uart2_send_text("\r\n");
        line_execute();
        uart2_send_text("> ");
    } else if ((new_byte == '\b') || (new_byte == 0x7FU)) {
        if (line_len > 0U) {
            line_len--;
            uart2_send_text("\b \b");
        }
    } else if (line_len < LINE_MAX_LEN) {
        line[line_len] = (char)new_byte;
        line_len++;
        uart2_send_bytes(&new_byte, 1U);
    } else {
        line_too_long = true;
    }
}

static void line_execute(void)
{
    cmd_t cmd;
    static char reply[TX_BUF_SIZE];

    if (line_too_long) {
        uart2_send_text("error: linea demasiado larga\r\n");
    } else {
        line[line_len] = '\0';
        if (cmd_parse(line, &cmd)) {
            commands_execute(&cmd, reply, sizeof reply);
            uart2_send_text(reply);
            uart2_send_text("\r\n");
        }
    }
    line_len = 0U;
    line_too_long = false;
}
