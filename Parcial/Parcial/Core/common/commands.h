/* Interfaz de ejecución de los comandos interpretados por cmd_parser. */
#ifndef _COMMANDS_H_
#define _COMMANDS_H_

#include <stddef.h>
#include "cmd_parser.h"

/*
 * Ejecuta cmd y escribe una respuesta terminada en '\0' en reply.
 * reply_size es la capacidad completa del buffer; esta capa no transmite.
 */
void commands_execute(const cmd_t *cmd, char *reply, size_t reply_size);
bool commands_take_adc_send_request(void);
bool commands_take_adc_capture_request(void);

#endif /* _COMMANDS_H_ */
