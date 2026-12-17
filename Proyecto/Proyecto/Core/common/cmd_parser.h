/* Core/common/cmd_parser.h — interfaz del parser de comandos de línea (sin memoria dinámica) */
#ifndef CMD_PARSER_H
#define CMD_PARSER_H

#include <stdbool.h>
#include <stdint.h>

#define CMD_MAX_ARGS 4U /* Máximo de argumentos tras el nombre del comando */

/* Identificador interno de cada comando reconocido por la tabla de cmd_parser.c */
typedef enum {
    CMD_HELP,       /* Muestra la lista de comandos disponibles */
    CMD_INFO,       /* Muestra relojes (SYSCLK/PCLK1), uptime y periodo de heartbeat */
    CMD_BLINKY,     /* Cambia el intervalo de parpadeo del LED heartbeat en PH1 */
    CMD_TONE,       /* Genera un tono senoidal de prueba por I2S2 (0 = silencio) */
    CMD_SYNTH,      /* Controla notas, ondas, filtro y envolvente del sintetizador */
    CMD_DRUMS,      /* Controla pads, ritmos, BPM, volumen, pitch y kit de batería */
    CMD_SEQ,        /* Controla el secuenciador de 8 patrones x 16 pasos */
    CMD_INPUTS,     /* Muestra estado en vivo de los 12 botones y 3 encoders HW */
    CMD_UNKNOWN     /* Comando no reconocido */
} cmd_id_t;

/* Resultado del análisis de una línea; los punteros apuntan in-place dentro de line[] */
typedef struct {
    cmd_id_t    id;
    const char *name;
    uint8_t     argc;
    const char *argv[CMD_MAX_ARGS];
    bool        too_many_args;
} cmd_t;

/*
 * Divide line in-place reemplazando separadores por '\0', asigna el ID del comando
 * y guarda punteros a sus argumentos en cmd. Retorna false si la línea está vacía.
 */
bool cmd_parse(char *line, cmd_t *cmd);

#endif /* CMD_PARSER_H */
