/* Interfaz del servomotor controlado por PWM de 50 Hz en TIM4_CH1 (pin PB6). */
#ifndef _SERVO_H_
#define _SERVO_H_

#include <stdbool.h> /* Define bool para indicar éxito y estado del modo joystick */
#include <stdint.h>  /* Define uint32_t para el ángulo en grados (0..180) */

/* Configura TIM4 (50 Hz, 1 us/tick) y PB6 (AF2), y posiciona inicialmente el servo en 90 grados (1,5 ms) */
bool servo_init(void);

/* Convierte angle (0..180 grados) en un pulso de 500..2500 us (SG90) y actualiza TIM4->CCR1 */
bool servo_set_angle(uint32_t angle);

/* Devuelve el último ángulo (0..180) aplicado al servomotor */
uint32_t servo_get_angle(void);

/* Activa (true) o desactiva (false) el seguimiento automático del servo con el eje X del joystick */
void servo_set_manual(bool enabled);

/* Indica si el servo está siendo gobernado por el joystick (true) o solo por comandos Terminal (false) */
bool servo_is_manual(void);

#endif /* _SERVO_H_ */
