/* Core/common/i2c.h — configuración del bus I2C1 (PB8=SCL, PB9=SDA) para la pantalla OLED SH1106
 * Autor: Steven Arley Oquendo Rave
 */
#ifndef I2C_H
#define I2C_H

#include <stdbool.h>
#include "stm32f4xx_hal.h"

/* Handle global de HAL para I2C1 usado por oled.c */
extern I2C_HandleTypeDef hi2c1;

/* Inicializa I2C1 en modo Maestro Fast Mode (400 kHz, direccionamiento 7 bits) */
bool i2c_init(void);

#endif /* I2C_H */
