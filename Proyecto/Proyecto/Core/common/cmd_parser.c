/* Core/common/cmd_parser.c — tokeniza líneas de comandos in-place sin usar malloc
 * Autor: Steven Arley Oquendo Rave
 */
#include <stddef.h>
#include <string.h>
#include "cmd_parser.h"

typedef struct {
    const char *name;
    cmd_id_t    id;
} cmd_entry_t;

/* Tabla de comandos reconocidos almacenada en Flash (static const) */
static const cmd_entry_t cmd_table[] = {
    { "help",   CMD_HELP   },
    { "info",   CMD_INFO   },
    { "blinky", CMD_BLINKY },
    { "tone",   CMD_TONE   },
    { "synth",  CMD_SYNTH  },
    { "drums",  CMD_DRUMS  },
    { "seq",    CMD_SEQ    },
    { "inputs", CMD_INPUTS }
};

#define CMD_TABLE_LEN (sizeof cmd_table / sizeof cmd_table[0])

static bool is_separator(char character);

bool cmd_parse(char *line, cmd_t *cmd)
{
    const char *words[CMD_MAX_ARGS + 1U];
    uint8_t word_count = 0U;
    char *cursor = line;

    cmd->too_many_args = false;

    while (*cursor != '\0') {
        if (is_separator(*cursor)) {
            *cursor = '\0';
            cursor++;
        } else if (word_count == (CMD_MAX_ARGS + 1U)) {
            cmd->too_many_args = true;
            break;
        } else {
            words[word_count] = cursor;
            word_count++;
            while ((*cursor != '\0') && !is_separator(*cursor)) {
                cursor++;
            }
        }
    }

    if (word_count == 0U) {
        return false;
    }

    cmd->name = words[0];
    cmd->id = CMD_UNKNOWN;
    for (size_t index = 0U; index < CMD_TABLE_LEN; index++) {
        if (strcmp(words[0], cmd_table[index].name) == 0) {
            cmd->id = cmd_table[index].id;
            break;
        }
    }

    cmd->argc = (uint8_t)(word_count - 1U);
    for (uint8_t index = 0U; index < cmd->argc; index++) {
        cmd->argv[index] = words[index + 1U];
    }

    return true;
}

static bool is_separator(char character)
{
    return (character == ' ') || (character == '\t') ||
           (character == '\r') || (character == '\n');
}
