/* Interfaz del parser de comandos de línea para la aplicación del parcial. */
#ifndef _CMD_PARSER_H_
#define _CMD_PARSER_H_

#include <stdbool.h>
#include <stdint.h>

#define CMD_MAX_ARGS 4U         //máximo de argumentos que cmd_t puede guardar

typedef enum                    //identificador que representa cada comando
{
    CMD_HELP,                   // imprime  lista de comandos
    CMD_BLINKY,                 // cambia el periodo del LED heartbeat
    CMD_MCO,                
    CMD_RTC,
    CMD_ADC,
    CMD_SERVO,
    CMD_LCD,
    CMD_UNKNOWN
} cmd_id_t;


/* Resultado del análisis de una línea. Los punteros apuntan dentro de line[]. */
typedef struct
{
    cmd_id_t id;                        // identificador obtenido al buscar el nombre en la tabla
    const char *name;                   // comando
    uint8_t argc;                       // cantidad de argumentos que siguen el comando
    const char *argv[CMD_MAX_ARGS];     // punteros a cada argumento
    bool too_many_args;                 // = true si había más argumentos que los que caben en argv
} cmd_t;

/*
 * Divide line en palabras reemplazando separadores por '\0', asigna el ID del
 * comando y guarda sus argumentos en cmd. Retorna false si la línea está vacía.
 */


bool cmd_parse(char *line, cmd_t *cmd);

#endif /* _CMD_PARSER_H_ */
