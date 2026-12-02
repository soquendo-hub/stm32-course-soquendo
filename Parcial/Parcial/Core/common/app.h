#ifndef APP_H
#define APP_H

#include <stdint.h>

void app_init(void);   //se llama una sola ves después de configurar el reloj e inicial el blinky
void app_loop(void);   //se llama en cada cliclo del while loop

#endif
