/* Interfaz del servo PWM conectado a TIM4_CH1 en PB6. */
#ifndef _SERVO_H_
#define _SERVO_H_

#include <stdbool.h>
#include <stdint.h>

bool servo_init(void);
bool servo_set_angle(uint32_t angle);
uint32_t servo_get_angle(void);
void servo_set_manual(bool enabled);
bool servo_is_manual(void);

#endif /* _SERVO_H_ */
