/* Divide líneas en palabras y asigna IDs a los comandos conocidos.
 * Autor: Steven Arley Oquendo Rave
 */
#include <stddef.h>
#include <string.h>
#include "cmd_parser.h"

/* Asocia el texto del comando con el identificador que usa commands.c. */
typedef struct
{
    const char *name;  /* palabra que escribe el usuario */
    cmd_id_t id;       /* valor del enum que selecciona su acción */
} cmd_entry_t;

/* Nombres reconocidos; los argumentos se dejan para el manejador del comando. */
static const cmd_entry_t cmd_table[] =
{
    { "help",   CMD_HELP   },
    { "blinky", CMD_BLINKY },
    { "MCO",    CMD_MCO    },
    { "RTC",    CMD_RTC    },
    { "ADC",    CMD_ADC    },
    { "SERVO",  CMD_SERVO  },
    { "LCD",    CMD_LCD    }
};

#define CMD_TABLE_LEN (sizeof cmd_table / sizeof cmd_table[0])

/* Prototipo privado: reconoce espacios y caracteres de fin de línea. */
static bool is_separator(char character);

/*
 * Separa line in-place: reemplaza cada separador por '\0', de modo que cada
 * palabra sea una cadena C. cmd->argv guarda punteros a esas palabras, no copias.
 * Devuelve false para una línea vacía y marca too_many_args si excede el máximo.
 */
bool cmd_parse(char *line, cmd_t *cmd)
{
    const char *words[CMD_MAX_ARGS + 1U]; /* una posición para el nombre y otra por argumento */
    uint8_t word_count = 0U;               /* número de palabras encontradas */
    char *cursor = line;                   /* avanza por el buffer que se está separando */

    cmd->too_many_args = false;            /* cada llamada comienza sin error de cantidad */
    while (*cursor != '\0') {
        if (is_separator(*cursor)) {
            *cursor = '\0';               /* termina la palabra anterior o ignora espacios repetidos */
            cursor++;
        } else if (word_count == (CMD_MAX_ARGS + 1U)) {
            cmd->too_many_args = true;     /* ya caben nombre + argumentos máximos permitidos */
            break;
        } else {
            words[word_count] = cursor;    /* guardar el inicio de la palabra actual */
            word_count++;
            /* Saltar la palabra completa; el separador se reemplaza en la iteración siguiente. */
            while ((*cursor != '\0') && !is_separator(*cursor)) {
                cursor++;
            }
        }
    }

    if (word_count == 0U) {
        return false;                      /* no hay nombre que enviar a commands_execute() */
    }

    /* La primera palabra es el nombre. Si no aparece en la tabla, queda desconocida. */
    cmd->name = words[0];
    cmd->id = CMD_UNKNOWN;
    for (size_t index = 0U; index < CMD_TABLE_LEN; index++) {
        if (strcmp(words[0], cmd_table[index].name) == 0) {
            cmd->id = cmd_table[index].id; /* guardar la acción asociada al texto */
            break;
        }
    }

    /* Las palabras restantes son argumentos: por ejemplo MCO SOURCE HSI -> argc=2. */
    cmd->argc = (uint8_t)(word_count - 1U);
    for (uint8_t index = 0U; index < cmd->argc; index++) {
        cmd->argv[index] = words[index + 1U];
    }

    return true;                           /* se encontró al menos el nombre de un comando */
}

/* Indica qué caracteres terminan una palabra durante el análisis. */
static bool is_separator(char character)
{
    return (character == ' ') || (character == '\t') ||
           (character == '\r') || (character == '\n');
}
