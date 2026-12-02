/* Interfaz del bus I2C1 compartido por el RTC y la pantalla LCD. */
#ifndef _I2C_H_
#define _I2C_H_

#include <stdbool.h>
#include "stm32f4xx_hal.h"

extern I2C_HandleTypeDef hi2c1;

bool i2c_init(void);

#endif /* _I2C_H_ */
