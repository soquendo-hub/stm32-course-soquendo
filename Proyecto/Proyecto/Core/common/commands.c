/* Core/common/commands.c — ejecuta los comandos de consola sin depender del transporte UART
 * Autor: Steven Arley Oquendo Rave
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include "stm32f4xx_hal.h"
#include "commands.h"
#include "heartbeat.h"

static void cmd_blinky(const cmd_t *cmd, char *reply, size_t size);

void commands_execute(const cmd_t *cmd, char *reply, size_t reply_size)
{
    if ((cmd == NULL) || (reply == NULL) || (reply_size == 0U)) {
        return;
    }

    if (cmd->too_many_args) {
        (void)snprintf(reply, reply_size, "error: too many arguments");
        return;
    }

    switch (cmd->id) {
    case CMD_HELP:
        (void)snprintf(reply, reply_size,
                       "Comandos disponibles:\r\n"
                       "  %-18s %s\r\n"
                       "  %-18s %s\r\n"
                       "  %-18s %s",
                       "help",        "Muestra los comandos disponibles.",
                       "info",        "Muestra relojes (SYSCLK/PCLK1), uptime y blinky.",
                       "blinky <ms>", "Ajusta el intervalo del heartbeat (50..5000 ms).");
        break;

    case CMD_INFO:
        (void)snprintf(reply, reply_size,
                       "SYSCLK=%lu Hz | PCLK1=%lu Hz | PCLK2=%lu Hz | uptime=%lu ms | blinky=%lu ms",
                       (unsigned long)HAL_RCC_GetSysClockFreq(),
                       (unsigned long)HAL_RCC_GetPCLK1Freq(),
                       (unsigned long)HAL_RCC_GetPCLK2Freq(),
                       (unsigned long)HAL_GetTick(),
                       (unsigned long)heartbeat_get_period());
        break;

    case CMD_BLINKY:
        cmd_blinky(cmd, reply, reply_size);
        break;

    case CMD_UNKNOWN:
    default:
        (void)snprintf(reply, reply_size, "error: comando desconocido '%s' (escribe help)", cmd->name);
        break;
    }
}

static void cmd_blinky(const cmd_t *cmd, char *reply, size_t size)
{
    char *end = NULL;
    long period_ms;

    if (cmd->argc != 1U) {
        (void)snprintf(reply, size, "uso: blinky <ms>");
        return;
    }

    period_ms = strtol(cmd->argv[0], &end, 10);
    if ((end == cmd->argv[0]) || (*end != '\0')) {
        (void)snprintf(reply, size, "error: '%s' no es un numero valido", cmd->argv[0]);
    } else if ((period_ms < 0L) || !heartbeat_set_period((uint32_t)period_ms)) {
        (void)snprintf(reply, size, "error: blinky acepta entre %u y %u ms",
                       HEARTBEAT_MIN_MS, HEARTBEAT_MAX_MS);
    } else {
        (void)snprintf(reply, size, "ok: blinky = %ld ms", period_ms);
    }
}
