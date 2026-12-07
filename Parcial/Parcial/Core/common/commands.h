/* Interfaz de ejecución de los comandos interpretados por cmd_parser. */
#ifndef _COMMANDS_H_
#define _COMMANDS_H_

#include <stddef.h>      /* Define size_t para indicar el tamaño del buffer reply */
#include "cmd_parser.h"  /* Define la estructura cmd_t generada por cmd_parse() */

/*
 * Ejecuta el comando descrito en cmd y escribe el texto de respuesta terminado en '\0'
 * dentro de reply (con capacidad reply_size). Esta capa está desacoplada del UART:
 * nunca transmite bytes por sí misma; app.c se encarga de encolarlos al DMA.
 */
void commands_execute(const cmd_t *cmd, char *reply, size_t reply_size);

/* Consumidas por la FSM de app.c para disparar envío CSV o captura DMA de ADC sin bloquear */
bool commands_take_adc_send_request(void);
bool commands_take_adc_capture_request(void);

#endif /* _COMMANDS_H_ */
