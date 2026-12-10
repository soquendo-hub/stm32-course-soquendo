/*
 * @file    main.c
 * @author  Steven Arley Oquendo Rave
 * @brief   Sintetizador Polifónico STM32F411 (Taller V)
 *
 * ORDEN DE INICIO
 * ---------------
 * main() inicializa HAL, el árbol de relojes a 100 MHz y el LED heartbeat (TIM2 -> PH1),
 * y luego delega en la aplicación seleccionada mediante APP en CMakeLists.txt.
 */

#include "stm32f4xx_hal.h"
#include "system.h"
#include "heartbeat.h"
#include "app.h"

int main(void)
{
    HAL_Init();

    SystemClock_Config();

    heartbeat_init(250U);

    app_init();

    while (1) {
        app_loop();
    }
}
