/* Interfaz del bus I2C1 compartido por el Tiny RTC DS1307 (0x68) y la pantalla LCD PCF8574 (0x20..0x27/0x38..0x3F). */
#ifndef _I2C_H_
#define _I2C_H_

#include <stdbool.h>          /* Define el tipo bool devuelto por i2c_init() */
#include "stm32f4xx_hal.h"    /* Define I2C_HandleTypeDef y las funciones HAL_I2C_* */

/* Handle global de I2C1 (definido en i2c.c) para que rtc.c y lcd.c compartan el mismo periférico físico */
extern I2C_HandleTypeDef hi2c1;

/* Inicializa I2C1 en PB8 (SCL) y PB9 (SDA) a 100 kHz, 7 bits; retorna true si HAL_I2C_Init() tuvo éxito */
bool i2c_init(void);

#endif /* _I2C_H_ */
