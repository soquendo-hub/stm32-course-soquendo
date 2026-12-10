/* Core/app_synth/app.c — aplicación del sintetizador STM32F411
 * Autor: Steven Arley Oquendo Rave
 *
 * Etapa 1: Transporte USART2 con DMA ping-pong no bloqueante + consola de comandos base.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "stm32f4xx_hal.h"
#include "app.h"
#include "system.h"
#include "cmd_parser.h"
#include "commands.h"

#define RX_BLOCK_SIZE  32U      /* Tamaño de cada bloque RX DMA (ping-pong A/B) */
#define TX_BUF_SIZE    1024U    /* Capacidad de la cola de transmisión TX no bloqueante */
#define LINE_MAX_LEN   63U      /* Longitud máxima de un comando sin contar '\0' */

/* Ensamblador de líneas: une bytes recibidos en uno o varios bloques DMA hasta Enter */
static char line[LINE_MAX_LEN + 1U];
static uint16_t line_len = 0U;
static bool line_too_long = false;

/* Bloques ping-pong de recepción UART DMA (alternan propiedad entre la ISR y app_loop) */
typedef struct {
    uint8_t data[RX_BLOCK_SIZE];
    volatile uint16_t size;
    volatile bool ready;
} rx_block_t;

static rx_block_t rx_block[2];
static volatile uint8_t rx_dma_index = 0U;
static volatile bool rx_paused = false;
static volatile uint32_t rx_pause_count = 0U;

/* Doble buffer de transmisión TX no bloqueante: app_loop llena tx_fill y DMA lee tx_dma_buf */
static UART_HandleTypeDef huart2;
static DMA_HandleTypeDef hdma_usart2_rx;
static DMA_HandleTypeDef hdma_usart2_tx;
static uint8_t tx_fill[TX_BUF_SIZE];
static uint16_t tx_fill_len = 0U;
static uint8_t tx_dma_buf[TX_BUF_SIZE];
static volatile bool tx_busy = false;

/* Contadores de errores UART registrados en ISR e impresos fuera de interrupción */
static volatile uint32_t rx_error_count = 0U;
static volatile uint32_t rx_last_error = 0U;

/* Prototipos privados */
static void uart2_init(void);
static void uart2_start_rx(void);
static void uart2_send_bytes(const uint8_t *data, uint16_t length);
static void uart2_send_text(const char *text);
static void uart2_flush(void);
static void line_add_byte(uint8_t new_byte);
static void line_execute(void);

void app_init(void)
{
    uart2_init();
    uart2_send_text("\r\nSintetizador STM32F411 - Etapa 1 lista (100 MHz, UART DMA ping-pong).\r\n"
                    "Escribe 'help' o 'info'.\r\n> ");
    uart2_start_rx();
}

void app_loop(void)
{
    static uint8_t read_index = 0U;
    static uint32_t reported_errors = 0U;
    static uint32_t reported_pauses = 0U;
    char msg[64];

    /* 1. Consumir bloque RX DMA si la ISR ya lo marcó listo */
    if (rx_block[read_index].ready) {
        bool restart_rx;

        for (uint16_t i = 0U; i < rx_block[read_index].size; i++) {
            line_add_byte(rx_block[read_index].data[i]);
        }

        /* Sección crítica breve para devolver el bloque al DMA sin race condition con la ISR */
        __disable_irq();
        rx_block[read_index].ready = false;
        restart_rx = rx_paused;
        rx_paused = false;
        __enable_irq();

        if (restart_rx) {
            rx_dma_index = read_index;
            uart2_start_rx();
        }
        read_index = (uint8_t)(1U - read_index);
    }

    /* 2. Reportar en contexto normal cualquier error UART registrado en la ISR */
    if (rx_error_count != reported_errors) {
        reported_errors = rx_error_count;
        (void)snprintf(msg, sizeof msg, "\r\n[uart error 0x%02lX, RX reiniciada]\r\n",
                       (unsigned long)rx_last_error);
        uart2_send_text(msg);
    }
    if (rx_pause_count != reported_pauses) {
        reported_pauses = rx_pause_count;
        uart2_send_text("\r\n[uart RX pausada: ambos bloques ocupados]\r\n");
    }

    /* 3. Enviar por DMA TX lo que se haya acumulado en tx_fill[] sin bloquear */
    uart2_flush();
}

/* ---- Vectores de interrupción y hooks HAL de USART2 / DMA1 ---- */

void USART2_IRQHandler(void)
{
    HAL_UART_IRQHandler(&huart2);
}

void DMA1_Stream5_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_rx);
}

void DMA1_Stream6_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_tx);
}

void HAL_UART_MspInit(UART_HandleTypeDef *huart)
{
    GPIO_InitTypeDef gpio = {0};

    if (huart->Instance != USART2) {
        return;
    }

    /* 1. Relojes de USART2 (APB1), GPIOA (PA2/PA3) y DMA1 */
    __HAL_RCC_USART2_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_DMA1_CLK_ENABLE();

    /* 2. PA2 = USART2_TX, PA3 = USART2_RX (AF7 hacia el Virtual COM del ST-Link) */
    gpio.Pin       = GPIO_PIN_2 | GPIO_PIN_3;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_PULLUP;
    gpio.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
    gpio.Alternate = GPIO_AF7_USART2;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* 3a. DMA1_Stream5 Canal 4: recepción USART2_RX -> RAM */
    hdma_usart2_rx.Instance                 = DMA1_Stream5;
    hdma_usart2_rx.Init.Channel             = DMA_CHANNEL_4;
    hdma_usart2_rx.Init.Direction           = DMA_PERIPH_TO_MEMORY;
    hdma_usart2_rx.Init.PeriphInc           = DMA_PINC_DISABLE;
    hdma_usart2_rx.Init.MemInc              = DMA_MINC_ENABLE;
    hdma_usart2_rx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_usart2_rx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;
    hdma_usart2_rx.Init.Mode                = DMA_NORMAL;
    hdma_usart2_rx.Init.Priority            = DMA_PRIORITY_MEDIUM;
    hdma_usart2_rx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE;
    if (HAL_DMA_Init(&hdma_usart2_rx) != HAL_OK) {
        Error_Handler();
    }
    __HAL_LINKDMA(huart, hdmarx, hdma_usart2_rx);

    /* 3b. DMA1_Stream6 Canal 4: transmisión RAM -> USART2_TX */
    hdma_usart2_tx.Instance                 = DMA1_Stream6;
    hdma_usart2_tx.Init.Channel             = DMA_CHANNEL_4;
    hdma_usart2_tx.Init.Direction           = DMA_MEMORY_TO_PERIPH;
    hdma_usart2_tx.Init.PeriphInc           = DMA_PINC_DISABLE;
    hdma_usart2_tx.Init.MemInc              = DMA_MINC_ENABLE;
    hdma_usart2_tx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;
    hdma_usart2_tx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;
    hdma_usart2_tx.Init.Mode                = DMA_NORMAL;
    hdma_usart2_tx.Init.Priority            = DMA_PRIORITY_LOW;
    hdma_usart2_tx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE;
    if (HAL_DMA_Init(&hdma_usart2_tx) != HAL_OK) {
        Error_Handler();
    }
    __HAL_LINKDMA(huart, hdmatx, hdma_usart2_tx);

    /* 4. Prioridad 2 en NVIC (debajo de I2S DMA en prioridad 1; arriba de TIM2=3 e I2C=4) */
    HAL_NVIC_SetPriority(DMA1_Stream5_IRQn, 2U, 0U);
    HAL_NVIC_EnableIRQ(DMA1_Stream5_IRQn);
    HAL_NVIC_SetPriority(USART2_IRQn, 2U, 0U);
    HAL_NVIC_EnableIRQ(USART2_IRQn);
    HAL_NVIC_SetPriority(DMA1_Stream6_IRQn, 2U, 0U);
    HAL_NVIC_EnableIRQ(DMA1_Stream6_IRQn);
}

void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
    if ((huart->Instance == USART2) &&
        (HAL_UARTEx_GetRxEventType(huart) != HAL_UART_RXEVENT_HT)) {
        uint8_t filled_index = rx_dma_index;
        uint8_t other_index = (uint8_t)(1U - filled_index);

        rx_block[filled_index].size = Size;
        rx_block[filled_index].ready = true;
        if (!rx_block[other_index].ready) {
            rx_dma_index = other_index;
            uart2_start_rx();
        } else {
            rx_paused = true;
            rx_pause_count++;
        }
    }
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        rx_last_error = HAL_UART_GetError(huart);
        rx_error_count++;
        if (huart->gState == HAL_UART_STATE_READY) {
            tx_busy = false;
        }
        if (!rx_paused) {
            uart2_start_rx();
        }
    }
}

void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        tx_busy = false;
    }
}

/* ---- Funciones privadas de transporte UART y ensamblado de líneas ---- */

static void uart2_init(void)
{
    huart2.Instance          = USART2;
    huart2.Init.BaudRate     = 115200U;
    huart2.Init.WordLength   = UART_WORDLENGTH_8B;
    huart2.Init.StopBits     = UART_STOPBITS_1;
    huart2.Init.Parity       = UART_PARITY_NONE;
    huart2.Init.Mode         = UART_MODE_TX_RX;
    huart2.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart2.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&huart2) != HAL_OK) {
        Error_Handler();
    }
}

static void uart2_start_rx(void)
{
    if (HAL_UARTEx_ReceiveToIdle_DMA(&huart2, rx_block[rx_dma_index].data,
                                     RX_BLOCK_SIZE) == HAL_OK) {
        __HAL_DMA_DISABLE_IT(&hdma_usart2_rx, DMA_IT_HT);
    }
}

static void uart2_send_bytes(const uint8_t *data, uint16_t length)
{
    if (length > (TX_BUF_SIZE - tx_fill_len)) {
        return;
    }
    memcpy(&tx_fill[tx_fill_len], data, length);
    tx_fill_len = (uint16_t)(tx_fill_len + length);
}

static void uart2_send_text(const char *text)
{
    uart2_send_bytes((const uint8_t *)text, (uint16_t)strlen(text));
}

static void uart2_flush(void)
{
    if ((!tx_busy) && (tx_fill_len > 0U)) {
        memcpy(tx_dma_buf, tx_fill, tx_fill_len);
        tx_busy = true;
        if (HAL_UART_Transmit_DMA(&huart2, tx_dma_buf, tx_fill_len) == HAL_OK) {
            tx_fill_len = 0U;
        } else {
            tx_busy = false;
        }
    }
}

static void line_add_byte(uint8_t new_byte)
{
    static uint8_t previous_byte = 0U;

    /* Ignora el '\n' que completa una secuencia CRLF ("\r\n") */
    if ((new_byte == '\n') && (previous_byte == '\r')) {
        previous_byte = new_byte;
        return;
    }
    previous_byte = new_byte;

    if ((new_byte == '\r') || (new_byte == '\n')) {
        uart2_send_text("\r\n");
        line_execute();
        uart2_send_text("> ");
    } else if ((new_byte == '\b') || (new_byte == 0x7FU)) {
        /* Soporte básico de Backspace para corregir al escribir en la terminal */
        if (line_len > 0U) {
            line_len--;
            uart2_send_text("\b \b");
        }
    } else if (line_len < LINE_MAX_LEN) {
        line[line_len] = (char)new_byte;
        line_len++;
        uart2_send_bytes(&new_byte, 1U);
    } else {
        line_too_long = true;
    }
}

static void line_execute(void)
{
    cmd_t cmd;
    static char reply[TX_BUF_SIZE];

    if (line_too_long) {
        uart2_send_text("error: linea demasiado larga\r\n");
    } else {
        line[line_len] = '\0';
        if (cmd_parse(line, &cmd)) {
            commands_execute(&cmd, reply, sizeof reply);
            uart2_send_text(reply);
            uart2_send_text("\r\n");
        }
    }
    line_len = 0U;
    line_too_long = false;
}
