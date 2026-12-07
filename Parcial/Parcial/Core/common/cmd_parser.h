/* Interfaz del parser de comandos de línea para la aplicación del parcial. */
#ifndef _CMD_PARSER_H_
#define _CMD_PARSER_H_

#include <stdbool.h> 
#include <stdint.h>  

#define CMD_MAX_ARGS 4U         /* Máximo de argumentos tras el nombre (ej. RTC SET DATE 06/12/26 usa 3) */

/* Identificador interno de cada comando base reconocido por la tabla de cmd_parser.c */
typedef enum
{
    CMD_HELP,                   /* Imprime el menú con todos los comandos disponibles */
    CMD_BLINKY,                 /* Cambia el intervalo de conmutación del LED heartbeat en PH1 */
    CMD_MCO,                    /* Consulta o configura la fuente y el preescaler de la salida MCO1 (PA8) */
    CMD_RTC,                    /* Configura o consulta fecha/hora en el Tiny RTC DS1307 por I2C1 */
    CMD_ADC,                    /* Configura frecuencia, captura 512 muestras X/Y o las envía en CSV */
    CMD_SERVO,                  /* Ajusta el ángulo del servomotor o activa/desactiva el control con joystick */
    CMD_LCD,                    /* Selecciona la vista activa en la pantalla LCD 20x4 */
    CMD_UNKNOWN                 /* Valor asignado cuando la primera palabra no coincide con ningún comando */
} cmd_id_t;


/* Resultado del análisis de una línea. Todos los punteros apuntan dentro del buffer line[] original (sin copiar texto). */
typedef struct
{
    cmd_id_t id;                        /* Identificador obtenido al buscar el nombre en cmd_table[] */
    const char *name;                   /* Puntero a la primera palabra (nombre del comando escrito) */
    uint8_t argc;                       /* Cantidad de argumentos que siguen al nombre (0..CMD_MAX_ARGS) */
    const char *argv[CMD_MAX_ARGS];     /* Arreglo de punteros a cada argumento separado por '\0' dentro de line[] */
    bool too_many_args;                 /* true si la línea contenía más de CMD_MAX_ARGS argumentos */
} cmd_t;

/*
 * Divide line in-place reemplazando separadores por '\0', asigna el ID del
 * comando y guarda punteros a sus argumentos en cmd. Retorna false si la línea está vacía.
 */
bool cmd_parse(char *line, cmd_t *cmd);

#endif /* _CMD_PARSER_H_ */
