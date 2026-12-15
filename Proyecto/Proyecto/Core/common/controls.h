/* Core/common/controls.h — lectura no bloqueante de 12 botones de notas y 3 encoders hardware (TIM3/TIM4/TIM1)
 * Autor: Steven Arley Oquendo Rave
 */
#ifndef CONTROLS_H
#define CONTROLS_H

#include <stdbool.h>
#include <stdint.h>

#define CONTROLS_KEY_COUNT  12U   /* 12 teclas cromáticas (0=C .. 11=B) */
#define CONTROLS_ENC_COUNT   3U   /* Enc 1=TIM3, Enc 2=TIM4, Enc 3=TIM1 */

/* Índices lógicos de los 3 encoders */
typedef enum {
    ENC_1 = 0,   /* Global: Octava (TIM3: PA6/PA7, SW: PB14) */
    ENC_2 = 1,   /* Parámetro izq: Onda / Attack + cambio de página (TIM4: PB6/PB7, SW: PB10) */
    ENC_3 = 2    /* Parámetro der: Cutoff / Release + Resonancia (TIM1: PA8/PA9, SW: PA10) */
} enc_id_t;

/* Configura los 12 GPIO de teclado, los 3 pulsadores SW y los 3 Timers en Encoder Mode */
bool controls_init(void);

/*
 * Debe llamarse continuamente desde app_loop().
 * Escanea pines y contadores cada 5 ms sin bloquear (usando HAL_GetTick()).
 * Retorna true solo en el tick de 5 ms en que hubo una actualización.
 */
bool controls_update(void);

/* Eventos de flanco de las 12 teclas (se consumen al leerlos) */
bool     controls_take_key_pressed(uint8_t key_index);
bool     controls_take_key_released(uint8_t key_index);
bool     controls_is_key_down(uint8_t key_index);
uint16_t controls_get_keys_mask(void);

/* Eventos de los 3 encoders (giros en "clics"/detents y flanco de pulsador SW; se consumen al leerlos) */
int16_t  controls_take_enc_delta(enc_id_t enc);
bool     controls_take_enc_pressed(enc_id_t enc);
uint16_t controls_get_enc_raw_cnt(enc_id_t enc);
bool     controls_is_enc_sw_down(enc_id_t enc);

#endif /* CONTROLS_H */
