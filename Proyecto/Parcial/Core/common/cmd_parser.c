/* Divide líneas en palabras (in-place, sin memoria dinámica) y asigna IDs a los comandos conocidos.
 * Autor: Steven Arley Oquendo Rave
 */
#include <stddef.h>      
#include <string.h>      
#include "cmd_parser.h"   

/* Estructura de una fila de la tabla: asocia el texto del comando con el enum usado en commands.c. */
typedef struct
{
    const char *name;     /* Palabra exacta (sensible a mayúsculas) que debe escribir el usuario */
    cmd_id_t id;          /* Valor del enum cmd_id_t que selecciona su manejador en commands_execute() */
} cmd_entry_t;

/* Tabla de comandos base en Flash (static const); los subcomandos/argumentos los valida cada manejador. */
static const cmd_entry_t cmd_table[] =
{
    { "help",   CMD_HELP   }, /* Muestra la lista de comandos y su sintaxis */
    { "blinky", CMD_BLINKY }, /* Ajusta el periodo del heartbeat en PH1 (TIM2) */
    { "MCO",    CMD_MCO    }, /* Control de la salida de reloj MCO1 en PA8 (SOURCE y PRE) */
    { "RTC",    CMD_RTC    }, /* Lectura y ajuste de fecha/hora en el DS1307 por I2C1 */
    { "ADC",    CMD_ADC    }, /* Control de frecuencia, captura DMA y envío CSV del ADC1 */
    { "SERVO",  CMD_SERVO  }, /* Control de ángulo PWM o modo manual por joystick */
    { "LCD",    CMD_LCD    }  /* Cambio de vista de la pantalla LCD 20x4 por I2C1 */
};

/* Calcula automáticamente cuántas entradas tiene cmd_table[] en tiempo de compilación. */
#define CMD_TABLE_LEN (sizeof cmd_table / sizeof cmd_table[0])

/* Prototipo privado: indica si un carácter separa palabras (espacio, tabulador o fin de línea). */
static bool is_separator(char character);

/*
 * Separa line in-place: reemplaza cada separador por '\0', de modo que cada
 * palabra quede terminada como una cadena C dentro del mismo arreglo line[].
 * cmd->argv guarda punteros a esas palabras (cero copias y cero uso de malloc).
 * Devuelve false para una línea vacía y marca too_many_args si excede el máximo.
 */
bool cmd_parse(char *line, cmd_t *cmd)
{
    const char *words[CMD_MAX_ARGS + 1U]; /* Guarda hasta 5 punteros: words[0] = nombre, words[1..4] = argumentos */
    uint8_t word_count = 0U;              /* Contador de palabras encontradas hasta el momento */
    char *cursor = line;                  /* Puntero móvil que recorre line[] carácter por carácter */

    cmd->too_many_args = false;           /* Reinicia la bandera de exceso de argumentos en cada análisis */
    while (*cursor != '\0') {             /* Recorre la cadena hasta el terminador '\0' puesto por line_execute() */
        if (is_separator(*cursor)) {      /* Si el carácter actual es espacio/tab/CR/LF... */
            *cursor = '\0';               /* ...lo sustituye por '\0' para cerrar la palabra anterior (o saltar espacios extra) */
            cursor++;                     /* Avanza al siguiente carácter */
        } else if (word_count == (CMD_MAX_ARGS + 1U)) { /* Ya encontramos 1 nombre + 4 argumentos y apareció otra palabra */
            cmd->too_many_args = true;    /* Marca error para que commands_execute() rechace la línea completa */
            break;                        /* Detiene el escaneo porque ya no caben más punteros en words[] */
        } else {
            words[word_count] = cursor;   /* Registra la dirección donde comienza esta nueva palabra */
            word_count++;                 /* Incrementa el total de palabras detectadas */
            /* Avanza hasta el final de la palabra actual; el separador siguiente se volverá '\0' en la próxima vuelta. */
            while ((*cursor != '\0') && !is_separator(*cursor)) {
                cursor++;
            }
        }
    }

    if (word_count == 0U) {               /* El usuario presionó solo Enter o escribió solo espacios/tabs */
        return false;                     /* Indica a line_execute() que no hay comando por ejecutar */
    }

    /* La primera palabra es el nombre del comando; por defecto se asume desconocido hasta encontrarla en cmd_table[]. */
    cmd->name = words[0];                 /* Guarda el puntero al nombre (útil también para el mensaje de error si es desconocido) */
    cmd->id = CMD_UNKNOWN;                /* Valor por defecto si ningún strcmp() coincide */
    for (size_t index = 0U; index < CMD_TABLE_LEN; index++) {
        if (strcmp(words[0], cmd_table[index].name) == 0) { /* Comparación exacta (sensible a mayúsculas) */
            cmd->id = cmd_table[index].id;/* Asigna el ID del comando encontrado */
            break;                        /* Termina la búsqueda apenas encuentra coincidencia */
        }
    }

    /* Las palabras restantes son los argumentos: por ejemplo "MCO SOURCE HSI" -> argc = 2, argv = {"SOURCE", "HSI"}. */
    cmd->argc = (uint8_t)(word_count - 1U); /* Descuenta words[0] (el nombre del comando) */
    for (uint8_t index = 0U; index < cmd->argc; index++) {
        cmd->argv[index] = words[index + 1U]; /* Copia el puntero de cada argumento a cmd->argv[] */
    }

    return true;                          /* Devuelve true: cmd contiene al menos un nombre listo para commands_execute() */
}

/* Devuelve true si character actúa como separador de palabras durante la tokenización. */
static bool is_separator(char character)
{
    return (character == ' ') || (character == '\t') ||
           (character == '\r') || (character == '\n');
}
