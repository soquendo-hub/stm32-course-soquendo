#ifndef APP_H
#define APP_H

#include <stdint.h>

void app_init(void);   /* Se llama una sola vez después de configurar el reloj e iniciar el blinky */
void app_loop(void);   /* Se llama continuamente en cada iteración del bucle while(1) de main() */

#endif
