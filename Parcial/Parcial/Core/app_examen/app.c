/* Core/app_examen/app.c — transporte UART DMA ping-pong y comandos del parcial.
 * Autor: Steven Arley Oquendo Rave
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
#include "i2c.h"
#include "rtc.h"
#include "servo.h"
#include "adc.h"
#include "lcd.h"

#define RX_BLOCK_SIZE  32U      // cada bloque puede guardar 32 bytes
#define TX_BUF_SIZE    1536U    /* Cola para respuestas multilínea y comandos CSV. */
#define LINE_MAX_LEN   63U      // máximo de caracteres del comando, sin contar el '\0'

/* aquí se reconstruye una línea aunque llegue repartida en varios bloques DMA */
static char line[LINE_MAX_LEN + 1U];      // el espacio extra guarda el terminador de cadena '\0'
static uint16_t line_len = 0U;            // cantidad de caracteres guardados
static bool line_too_long = false;        // = true cuando excede el límite
static char deferred_rtc_line[LINE_MAX_LEN + 1U];
static bool deferred_rtc_pending = false;

/* un bloque conserva los bytes recibidos hasta que app_loop() los procese */
typedef struct {
    uint8_t data[RX_BLOCK_SIZE];      // DMA deposita aquí los bytes recibidos
    volatile uint16_t size;           // número de bytes válidos dentro de data
    volatile bool ready;              // = true -> app_loop() debe procesarlo
} rx_block_t;

static rx_block_t rx_block[2];              // dos bloques alternos: A y B
static volatile uint8_t rx_dma_index = 0U;  // índice del bloque que está llenando el DMA
static volatile bool rx_paused = false;     // = true cuando A y B están ocupados al tiempo
static volatile uint32_t rx_pause_count = 0U; // cuenta las pausas de recepción

/* tx_fill recibe texto del programa; tx_dma_buf queda reservado al DMA mientras transmite */
static DMA_HandleTypeDef hdma_usart2_tx;      // static: el HAL guarda un puntero a él
static uint8_t tx_fill[TX_BUF_SIZE];          // app_loop() agrega texto aquí
static uint16_t tx_fill_len = 0U;             // bytes ocupados en tx_fill
static uint8_t tx_dma_buf[TX_BUF_SIZE];       // copia estable que el DMA lee durante el envío
static volatile bool tx_busy = false;         // ocupado: cambia a true mientras DMA está enviando


static UART_HandleTypeDef huart2;             // HAL usa este handle para configurar y operar USART2
static DMA_HandleTypeDef hdma_usart2_rx;      // Dirección que se entrega a HAL debe ser variable static
static volatile uint32_t rx_error_count = 0U; // contador de errores recibidos
static volatile uint32_t rx_last_error = 0U;  // último código de error de HAL
static volatile uint32_t last_btn_ms = 0U;     // instante de la última pulsación aceptada
static volatile bool lcd_view_change_pending = false;
static uint16_t adc_send_index = 0U;            // primera muestra pendiente del CSV
static uint16_t joystick_x = 2048U;             // lectura reciente del eje X
static uint16_t joystick_y = 2048U;             // lectura reciente del eje Y
static bool joystick_sample_valid = false;
static bool lcd_ready = false;

/* La FSM gobierna el ciclo completo de captura, procesamiento y envío ADC. */
typedef enum {
    APP_STATE_IDLE,
    APP_STATE_ADC_CAPTURE,
    APP_STATE_ADC_PROCESS,
    APP_STATE_ADC_SEND,
    APP_STATE_ERROR,
    APP_STATE_COUNT
} app_state_t;

typedef enum {
    APP_EVENT_NONE,
    APP_EVENT_CAPTURE_REQUEST,
    APP_EVENT_ADC_DONE,
    APP_EVENT_SEND_REQUEST,
    APP_EVENT_TX_READY,
    APP_EVENT_OPERATION_ERROR
} app_event_t;

static app_state_t app_current_state = APP_STATE_IDLE;
static bool app_state_entry = true;
static bool app_operation_error_pending = false;

/* funciones que convierten bytes recibidos en líneas y comandos completos */
static void line_add_byte(uint8_t new_byte);
static void line_execute(void);
static void deferred_rtc_update(void);

/* funciones privadas para inicializar UART/DMA y enviar respuestas sin bloquear */
static void uart2_init(void);
static void uart2_start_rx(void);
static void uart2_send_text(const char *text);

static void uart2_send_bytes(const uint8_t *data, uint16_t length);
static void uart2_flush(void);
static void joystick_button_init(void);
static void joystick_sample_update(void);
static void adc_csv_update(void);
static void lcd_refresh(void);
static app_event_t app_get_next_event(void);
static void app_fsm_step(void);



/*
 * Inicializa el bus compartido, el RTC y el servo antes del transporte UART.
 * Si el DS1307 no responde, el resto de la aplicación permanece disponible.
 */
void app_init(void)
{
	if (!i2c_init()) {
		Error_Handler();
	}
	(void)rtc_init();
	lcd_ready = lcd_init();
	if (!servo_init()) {
		Error_Handler();
	}
	if (!adc_init()) {
		Error_Handler();
	}
	joystick_button_init();

    uart2_init();                                  // configura USART2 y DMA
    uart2_send_text("\r\nParcial listo: UART, ADC, servo; RTC ");
    uart2_send_text(rtc_is_ready() ? "OK; LCD " : "ausente; LCD ");
    uart2_send_text(lcd_ready ? "OK. Escribe help.\r\n> " :
									"ausente. Escribe help.\r\n> ");
    uart2_start_rx();                             // recibe en el bloque indicado por rx_dma_index
}

/*
se ejecuta en cada ciclo del while loop desde main(). Usa el siguiente bloque
cuando el DMA ya lo terminó, lo devuelve, y reinicia la recepción si estaba
en pausa
*/
void app_loop(void)
{
    static uint8_t read_index = 0U;               // siguiente bloque: A o B
    static uint32_t reported_errors = 0U;         // último total de errores informados
    static uint32_t reported_pauses = 0U;         // último total de pausas informadas
    char msg[64];                                 // texto temporal de errores UART
    bool rotate_lcd_view;

    /* 1. usar el siguiente bloque, si el DMA ya lo terminó */
    if (rx_block[read_index].ready) {
        bool restart_aux;                         // si el DMA quedó pausado por falta de bloques

        /* el bloque ya está listo; añadir sus bytes a la línea, uno por uno */
        for (uint16_t i = 0U; i < rx_block[read_index].size; i++)
        {
            line_add_byte(rx_block[read_index].data[i]);
        }

        /* actualizar ready y rx_paused sin permitir que el callback interrumpa a mitad */
        __disable_irq();
        rx_block[read_index].ready = false;       // ready = false -> disponible para DMA
        restart_aux = rx_paused;
        rx_paused = false;   
        __enable_irq();                          // reactivar UART, DMA y heartbeat al terminar la sección crítica                   

        if (restart_aux) {
            rx_dma_index = read_index;            // el DMA esperaba que este bloque quedara libre
            uart2_start_rx();
        }
        read_index = (uint8_t)(1U - read_index);  // alterna: 0 pasa a 1 y 1 pasa a 0
    }

    /* Si el LCD ocupa I2C, atender la orden RTC al liberar el bus. */
    deferred_rtc_update();

    /* 2. mostrar cada error nuevo que haya registrado la interrupción de UART */
    if (rx_error_count != reported_errors) {
        reported_errors = rx_error_count;
        (void)snprintf(msg, sizeof msg, "\r\n[uart error 0x%02lX, reception restarted]\r\n",
                       (unsigned long)rx_last_error);
        uart2_send_text(msg);
    }
    /* informar cuando ambos bloques estuvieron ocupados y se perdieron bytes */
    if (rx_pause_count != reported_pauses) {
        reported_pauses = rx_pause_count;
        uart2_send_text("\r\n[reception paused: both blocks busy, data lost]\r\n");
    }

    /* La ISR solo deja una marca; el cambio de vista se aplica aquí en contexto normal. */
    __disable_irq();
    rotate_lcd_view = lcd_view_change_pending;
    lcd_view_change_pending = false;
    __enable_irq();
    if (rotate_lcd_view) {
        lcd_next_view();
    }

    /* La FSM consume eventos y avanza una transición sin esperar a periféricos. */
    app_fsm_step();

    /* Mantener la lectura X/Y actualizada cada 50 ms fuera de capturas DMA. */
    joystick_sample_update();

    /* Dibujar y transferir la vista desde el hilo principal, nunca desde una IRQ. */
    lcd_refresh();

    /* Vaciar la cola TX sin bloquear la CPU. */
    uart2_flush();
}

/* Prioriza el fin de una captura y luego solicitudes de operación del parser. */
static app_event_t app_get_next_event(void)
{
	if (app_operation_error_pending) {
		app_operation_error_pending = false;
		return APP_EVENT_OPERATION_ERROR;
	}
	if (adc_capture_data_pending()) {
		return APP_EVENT_ADC_DONE;
	}
	if (app_current_state == APP_STATE_IDLE) {
		if (commands_take_adc_capture_request()) {
			return APP_EVENT_CAPTURE_REQUEST;
		}
		if (commands_take_adc_send_request()) {
			return APP_EVENT_SEND_REQUEST;
		}
	}
	if (!tx_busy && (tx_fill_len == 0U)) {
		return APP_EVENT_TX_READY;
	}
	return APP_EVENT_NONE;
}

/* FSM no bloqueante: las acciones de hardware ocurren una vez al entrar al estado. */
static void app_fsm_step(void)
{
	app_event_t event;

	if ((uint32_t)app_current_state >= (uint32_t)APP_STATE_COUNT) {
		app_current_state = APP_STATE_ERROR;
		app_state_entry = true;
	}
	event = app_get_next_event();
	if ((event == APP_EVENT_OPERATION_ERROR) &&
		(app_current_state != APP_STATE_IDLE)) {
		app_current_state = APP_STATE_ERROR;
		app_state_entry = true;
	}

	switch (app_current_state) {
	case APP_STATE_IDLE:
		if (event == APP_EVENT_CAPTURE_REQUEST) {
			app_current_state = APP_STATE_ADC_CAPTURE;
			app_state_entry = true;
		} else if (event == APP_EVENT_SEND_REQUEST) {
			app_current_state = APP_STATE_ADC_SEND;
			app_state_entry = true;
		}
		break;

	case APP_STATE_ADC_CAPTURE:
		if (app_state_entry) {
			app_state_entry = false;
			if (!adc_start_capture()) {
				app_current_state = APP_STATE_ERROR;
				app_state_entry = true;
			}
		} else if (event == APP_EVENT_ADC_DONE) {
			app_current_state = APP_STATE_ADC_PROCESS;
			app_state_entry = true;
		}
		break;

	case APP_STATE_ADC_PROCESS:
		if (app_state_entry) {
			app_state_entry = false;
			if (adc_process_capture()) {
				app_current_state = APP_STATE_IDLE;
				app_state_entry = true;
			} else {
				app_current_state = APP_STATE_ERROR;
				app_state_entry = true;
			}
		}
		break;

	case APP_STATE_ADC_SEND:
		if (app_state_entry) {
			adc_send_index = 0U;
			app_state_entry = false;
		}
		if (event == APP_EVENT_TX_READY) {
			adc_csv_update();
		}
		if ((adc_send_index >= ADC_CAPTURE_SAMPLES) &&
			!tx_busy && (tx_fill_len == 0U)) {
			adc_set_csv_sending(false);
			app_current_state = APP_STATE_IDLE;
			app_state_entry = true;
		}
		break;

	case APP_STATE_ERROR:
		uart2_send_text("error: ADC state-machine operation failed\r\n");
		adc_set_csv_sending(false);
		app_current_state = APP_STATE_IDLE;
		app_state_entry = true;
		break;

	case APP_STATE_COUNT:
	default:
		app_current_state = APP_STATE_ERROR;
		app_state_entry = true;
		break;
	}
}

/* Configura PB5 como botón activo-bajo con interrupción EXTI de flanco descendente. */
static void joystick_button_init(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_SYSCFG_CLK_ENABLE();
    gpio.Pin = GPIO_PIN_5;
    gpio.Mode = GPIO_MODE_IT_FALLING;
    gpio.Pull = GPIO_PULLUP;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOB, &gpio);

    HAL_NVIC_SetPriority(EXTI9_5_IRQn, 3U, 0U);
    HAL_NVIC_EnableIRQ(EXTI9_5_IRQn);
}

/* Handler compartido de EXTI5..9: aquí solo se habilitó PB5. */
void EXTI9_5_IRQHandler(void)
{
    HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_5);
}

/* Filtra rebotes y deja una marca para que app_loop cambie la vista. */
void HAL_GPIO_EXTI_Callback(uint16_t gpio_pin)
{
    uint32_t now_ms = HAL_GetTick();

    if ((gpio_pin == GPIO_PIN_5) && ((now_ms - last_btn_ms) > 200U)) {
        last_btn_ms = now_ms;
        lcd_view_change_pending = true;
    }
}

/*
 * Lee PA0/PA1 cada 50 ms cuando no hay captura. Si MANUAL está activo, la zona
 * muerta de ±400 cuentas en X evita pequeños movimientos y el resto mapea servo.
 */
static void joystick_sample_update(void)
{
    static uint32_t last_sample_ms = 0U;
    uint32_t now_ms = HAL_GetTick();

	if (adc_capture_is_busy() || ((now_ms - last_sample_ms) < 50U)) {
        return;
    }

    last_sample_ms = now_ms;
	if (adc_read_xy_once(&joystick_x, &joystick_y)) {
		joystick_sample_valid = true;
		if (servo_is_manual()) {
			uint32_t distance = (joystick_x > 2048U) ?
				(uint32_t)(joystick_x - 2048U) :
				(uint32_t)(2048U - joystick_x);
			if (distance > 400U) {
				uint32_t angle = ((uint32_t)joystick_x * 180U) / 4095U;
				(void)servo_set_angle(angle);
			}
		}
	}
}

/* Actualiza la vista seleccionada cada 150 ms y realiza I2C solo en app_loop. */
static void lcd_refresh(void)
{
	static uint32_t last_refresh_ms = 0U;
	uint32_t now_ms = HAL_GetTick();

	if (!lcd_ready || lcd_is_busy() ||
		((now_ms - last_refresh_ms) < 150U)) {
		return;
	}
	last_refresh_ms = now_ms;

	switch (lcd_get_view()) {
	case VIEW_RTC:
		{
			rtc_datetime_t datetime;
			if (rtc_get_datetime(&datetime)) {
				lcd_render_rtc(&datetime);
			} else {
				lcd_render_rtc(NULL);
			}
		}
		break;
	case VIEW_JOYSTICK:
		if (joystick_sample_valid) {
			lcd_render_joystick(joystick_x, joystick_y);
		} else {
			lcd_render_joystick(2048U, 2048U);
		}
		break;
	case VIEW_SERVO:
		lcd_render_servo(servo_get_angle(), servo_is_manual());
		break;
	default:
		lcd_set_view(VIEW_RTC);
		break;
	}

	(void)lcd_update();
}

/*
 * UART transmite 512 filas (~6 KB) en paquetes pequeños. Espera a que tx_fill
 * y el DMA estén libres antes de cargar hasta ocho filas, evitando desbordes.
 */
static void adc_csv_update(void)
{
    char csv_chunk[128];
    size_t used = 0U;
    uint8_t rows = 0U;

    if (tx_busy || (tx_fill_len != 0U)) {
        return;
    }

    while ((adc_send_index < ADC_CAPTURE_SAMPLES) && (rows < 8U)) {
        uint16_t x_value;
        uint16_t y_value;
        int written;

        if (!adc_get_sample(adc_send_index, &x_value, &y_value)) {
            adc_set_csv_sending(false);
            app_operation_error_pending = true;
            return;
        }

        written = snprintf(&csv_chunk[used], sizeof csv_chunk - used,
                           "%u,%u\r\n", (unsigned int)x_value,
                           (unsigned int)y_value);
        if ((written < 0) || ((size_t)written >= (sizeof csv_chunk - used))) {
            break;
        }

        used += (size_t)written;
        adc_send_index++;
        rows++;
    }

    if (used > 0U) {
        uart2_send_bytes((const uint8_t *)csv_chunk, (uint16_t)used);
    }

}

/* la interrupción de USART2 avisa sobre IDLE y errores de recepción */
void USART2_IRQHandler(void)
{
    HAL_UART_IRQHandler(&huart2);
}

/* el flujo 5 avisa cuando termina o falla una recepción por DMA */
void DMA1_Stream5_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_rx);
}

/* el flujo 6 avisa cuando termina o falla una transmisión por DMA */
void DMA1_Stream6_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_tx);
}

/* la HAL llama esta función para configurar los recursos usados por USART2 */
void HAL_UART_MspInit(UART_HandleTypeDef *huart)    
{
    GPIO_InitTypeDef gpio = {0};

    /* este módulo configura recursos solo para USART2; ignora otros UART si los hubiera */
    if (huart->Instance != USART2) {
        return;
    }

    /* 1. Señal de reloj: USART2, GPIOA y DMA1 */
     __HAL_RCC_USART2_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_DMA1_CLK_ENABLE();

    /* 2. conectar PA2/PA3 con USART2 usando la función alternativa AF7 */
    gpio.Pin       = GPIO_PIN_2 | GPIO_PIN_3;
    gpio.Mode      = GPIO_MODE_AF_PP;
    gpio.Pull      = GPIO_PULLUP;
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;
    gpio.Alternate = GPIO_AF7_USART2;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* 3a. preparar el DMA de recepción: USART2_RX está conectado al flujo 5, canal 4 */
    hdma_usart2_rx.Instance                 = DMA1_Stream5;         // stream5
    hdma_usart2_rx.Init.Channel             = DMA_CHANNEL_4;        // canal 4 USART2_RX
    hdma_usart2_rx.Init.Direction           = DMA_PERIPH_TO_MEMORY; // dirección: periférico -> memoria
    hdma_usart2_rx.Init.PeriphInc           = DMA_PINC_DISABLE;     // dirección fija
    hdma_usart2_rx.Init.MemInc              = DMA_MINC_ENABLE;      // avanza por las posiciones del buffer
    hdma_usart2_rx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;  // lee unidades de un byte del periférico
    hdma_usart2_rx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;  // escribre unidades de un byte en memoria
    hdma_usart2_rx.Init.Mode                = DMA_NORMAL;           // se detiene al completar el bloque
    hdma_usart2_rx.Init.Priority            = DMA_PRIORITY_HIGH;    // prioridad alta entre flujos DMA
    hdma_usart2_rx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE; //Desactiva FIFO (Memoria temporal interna del DMA.First In, First Out: el primer dato que entra es el primero que sale)
    if (HAL_DMA_Init(&hdma_usart2_rx) != HAL_OK) {
        Error_Handler();
    }
    __HAL_LINKDMA(huart, hdmarx, hdma_usart2_rx);   // asocia el DMA de recepción con el handle USART

    /* 3b. preparar el DMA de transmisión: USART2_TX está conectado al flujo 6, canal 4 */
    hdma_usart2_tx.Instance                 = DMA1_Stream6;         // stream6
    hdma_usart2_tx.Init.Channel             = DMA_CHANNEL_4;        // canal 4 (USART_TX)
    hdma_usart2_tx.Init.Direction           = DMA_MEMORY_TO_PERIPH; // dirección: memoria -> periférico
    hdma_usart2_tx.Init.PeriphInc           = DMA_PINC_DISABLE;     // dirección fija
    hdma_usart2_tx.Init.MemInc              = DMA_MINC_ENABLE;      // avanza por las posiciones del buffer
    hdma_usart2_tx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;  // lee unidades de un byte del periférico
    hdma_usart2_tx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;  // escribre unidades de un byte en memoria
    hdma_usart2_tx.Init.Mode                = DMA_NORMAL;           // se detiene al completar el bloque
    hdma_usart2_tx.Init.Priority            = DMA_PRIORITY_LOW;     // prioridad baja frente a otros flujos DMA
    hdma_usart2_tx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE; //Desactiva FIFO (Memoria temporal interna del DMA.First In, First Out: el primer dato que entra es el primero que sale)
    if (HAL_DMA_Init(&hdma_usart2_tx) != HAL_OK) {
        Error_Handler();
    }
    __HAL_LINKDMA(huart, hdmatx, hdma_usart2_tx);

    /* 4. dar prioridad y habilitar las IRQ de RX DMA, USART2 (IDLE/errores) y TX DMA */
    HAL_NVIC_SetPriority(DMA1_Stream5_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(DMA1_Stream5_IRQn);
    HAL_NVIC_SetPriority(USART2_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(USART2_IRQn);
    HAL_NVIC_SetPriority(DMA1_Stream6_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(DMA1_Stream6_IRQn);
}



/* HAL llama este callback cuando ocurre un evento de recepción por DMA */
void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
    /* HT se desactiva al iniciar RX; se atienden IDLE y bloque completo (TC). */
    if ((huart->Instance == USART2) &&
        (HAL_UARTEx_GetRxEventType(huart) != HAL_UART_RXEVENT_HT)) {
        uint8_t filled_index = rx_dma_index;                // bloque que acaba de llenar  DMA
        uint8_t other_index = (uint8_t)(1U - filled_index); // el otro bloque podría estar libre

        rx_block[filled_index].size = Size;                 // registrar cuántos bytes válidos llegaron
        rx_block[filled_index].ready = true;                // ready = true -> bloque de app_loop()
        if (!rx_block[other_index].ready) {
            rx_dma_index = other_index;                     // cambiar al otro bloque y seguir recibiendo
            uart2_start_rx();
        } else {
            rx_paused = true;                               // no hay dónde recibir hasta liberar un bloque
            rx_pause_count++;
        }
    }
}

/* HAL llama este callback cuando USART2 reporta un error de comunicación */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        rx_last_error = HAL_UART_GetError(huart);   // guardar la causa para mostrarla desde app_loop()
        rx_error_count++;                           // señalar que ocurrió un error nuevo
        if (huart->gState == HAL_UART_STATE_READY) {
            tx_busy = false;                        // liberar TX tras finalizar o abortar la transmisión
        }
        if (!rx_paused) {
            uart2_start_rx();                       // reiniciar RX si el sistema no la pausó por falta de bloques
        }
    }
}

/* la HAL llama esta función cuando el DMA terminó de enviar el bloque */
void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        tx_busy = false;                    // ya terminó; uart2_flush() podrá iniciar el siguiente envío
    }
}


/* fUNCIONES PRIVADAS */

/* configura USART2 a 115200 baudios, formato 8N1, sin control de flujo y con sobremuestreo por 16 */
static void uart2_init(void)
{
    huart2.Instance          = USART2;                 // USART2
    huart2.Init.BaudRate     = 115200U;                // 115200 baudios 
    huart2.Init.WordLength   = UART_WORDLENGTH_8B;     // 8its
    huart2.Init.StopBits     = UART_STOPBITS_1;        // 1 bit de parada
    huart2.Init.Parity       = UART_PARITY_NONE;       // sin paridad
    huart2.Init.Mode         = UART_MODE_TX_RX;        // transmisión y recepción
    huart2.Init.HwFlowCtl    = UART_HWCONTROL_NONE;    // sin RTS/CTS
    huart2.Init.OverSampling = UART_OVERSAMPLING_16;   // sobremuestreo por 16
    if (HAL_UART_Init(&huart2) != HAL_OK) {
        Error_Handler();
    }
}

/*
empieza a recibir en el bloque elegido; termina por IDLE o cuando el bloque se llena
desactiva HT porque esta aplicación procesa bloques completos, no medias transferencias
*/
static void uart2_start_rx(void)
{
    if (HAL_UARTEx_ReceiveToIdle_DMA(&huart2, rx_block[rx_dma_index].data,
                                     RX_BLOCK_SIZE) == HAL_OK) {
        __HAL_DMA_DISABLE_IT(&hdma_usart2_rx, DMA_IT_HT);
    }
}

/* agrega datos a la cola TX sin esperar; si no hay espacio, descarta el bloque entero */
static void uart2_send_bytes(const uint8_t *data, uint16_t length)
{
    /* evitar copiar más bytes que el espacio libre que queda en tx_fill */
    if (length > (TX_BUF_SIZE - tx_fill_len)) {
        return;
    }
    /* copiar al final de los datos pendientes y actualizar el total ocupado */
    memcpy(&tx_fill[tx_fill_len], data, length);
    tx_fill_len = (uint16_t)(tx_fill_len + length);
}

/* convierte la cadena C a bytes y los deja en cola para transmisión por DMA */
static void uart2_send_text(const char *text)
{
    uart2_send_bytes((const uint8_t *)text, (uint16_t)strlen(text));
}

/* inicia TX si no hay un envío activo y existen bytes en la cola */
static void uart2_flush(void)
{
    if ((!tx_busy) && (tx_fill_len > 0U)) {
        memcpy(tx_dma_buf, tx_fill, tx_fill_len);   // el DMA usa una copia que no cambia durante el envío
        tx_busy = true;                             // marcar ocupado antes de pedirle el envío a HAL
        if (HAL_UART_Transmit_DMA(&huart2, tx_dma_buf, tx_fill_len) == HAL_OK) {
            tx_fill_len = 0U;                       // se limpia para nuevos mensajes
        } else {
            tx_busy = false;                        // si HAL no lo inició, se volverá a intentar en otro ciclo
        }
    }
}



/*
agrega un byte recibido a la línea que se está escribiendo, y le hace eco
enter (\r, \n o \r\n) termina la línea y ejecuta line_execute()
*/
static void line_add_byte(uint8_t new_byte)
{
    static uint8_t previous_byte = 0U; // recuerda el byte anterior para reconocer el final CRLF

    /* si CR ya cerró la línea, ignorar el LF que forma la segunda mitad de CRLF */
    if ((new_byte == '\n') && (previous_byte == '\r')) {
        previous_byte = new_byte;
        return;                                 // segunda mitad de "\r\n"
    }
    previous_byte = new_byte;                   // guardar este byte para comparar con el siguiente

    if ((new_byte == '\r') || (new_byte == '\n')) {     // CR o LF indica que terminó el comando
        uart2_send_text("\r\n");                // avanzar a una línea en la terminal
        line_execute();                             // analizar y ejecutar el texto acumulado
        uart2_send_text("> ");                  // mostrar el prompt para el siguiente comando
    } else if (line_len < LINE_MAX_LEN) {
        line[line_len] = (char)new_byte;         // guardar el carácter al final de la línea actual
        line_len++;                              // actualizar la cantidad de caracteres acumulados
        uart2_send_bytes(&new_byte, 1U);        /* hacerle eco: se agrega al texto por enviar */
    } else {
        line_too_long = true;                   // seguir consumiendo bytes, pero rechazar el comando completo
    }
}

/*
convierte la línea terminada en una cadena C, la analiza y ejecuta el comando,
y luego vacía la línea para la siguiente. las líneas vacías se ignoran
*/
static void line_execute(void)
{
    cmd_t cmd;                                  // aquí cmd_parse deja el nombre y sus argumentos
    static char reply[TX_BUF_SIZE];             // respuesta grande para el menú multilínea

    /* no ejecutar una línea que superó el máximo permitido */
    if (line_too_long) {
        uart2_send_text("error: line too long\r\n");
    } else {
        line[line_len] = '\0';                  // convertir los bytes acumulados en una cadena C
        if (cmd_parse(line, &cmd)) {            // false significa que el usuario solo envió enter
            if ((cmd.id == CMD_RTC) && lcd_is_busy()) {
                if (!deferred_rtc_pending) {
                    memcpy(deferred_rtc_line, line, line_len + 1U);
                    deferred_rtc_pending = true;
                } else {
                    uart2_send_text("error: RTC command queue full; retry\r\n");
                }
            } else {
                commands_execute(&cmd, reply, sizeof reply);
                uart2_send_text(reply);
                uart2_send_text("\r\n");
            }
        }
    }
    line_len = 0U;                              // preparar el buffer para el próximo comando
    line_too_long = false;                      // quitar la marca de exceso para la nueva línea
}

/* Ejecuta una orden RTC pendiente cuando la transferencia de pantalla libera I2C1. */
static void deferred_rtc_update(void)
{
	char command_line[LINE_MAX_LEN + 1U];
	char reply[224];
	cmd_t cmd;

	if (!deferred_rtc_pending || lcd_is_busy()) {
		return;
	}

	memcpy(command_line, deferred_rtc_line, sizeof command_line);
	deferred_rtc_pending = false;
	if (cmd_parse(command_line, &cmd)) {
		commands_execute(&cmd, reply, sizeof reply);
		uart2_send_text(reply);
		uart2_send_text("\r\n");
	}
}
