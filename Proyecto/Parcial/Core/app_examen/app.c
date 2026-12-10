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

#define RX_BLOCK_SIZE  32U      /* Tamaño de cada bloque RX DMA (A y B): 32 bytes antes de forzar interrupción TC */
#define TX_BUF_SIZE    1536U    /* Capacidad de los buffers TX (tx_fill y tx_dma_buf): suficiente para el menú help (~1 KB) */
#define LINE_MAX_LEN   63U      /* Máximo de caracteres útiles por comando, sin contar el terminador '\0' */

/* Buffer del ensamblador de líneas: une bytes que llegan en 1 o varios bloques DMA hasta encontrar Enter */
static char line[LINE_MAX_LEN + 1U];        /* Arreglo de 64 bytes: hasta 63 caracteres + '\0' final */
static uint16_t line_len = 0U;              /* Número de caracteres acumulados en la línea actual */
static bool line_too_long = false;          /* true si el usuario superó 63 caracteres; descarta el comando al llegar Enter */
static char deferred_rtc_line[LINE_MAX_LEN + 1U];
static bool deferred_rtc_pending = false;

/* Bloque de recepción del esquema ping-pong: alterna la propiedad entre la ISR de DMA y app_loop() */
typedef struct {
    uint8_t data[RX_BLOCK_SIZE];            /* Zona de memoria donde DMA1_Stream5 escribe los bytes de USART2_RX */
    volatile uint16_t size;                 /* Cantidad real de bytes válidos escritos (1..32); volatile porque lo escribe la ISR */
    volatile bool ready;                    /* false = libre para DMA; true = lleno y pendiente de lectura en app_loop() */
} rx_block_t;

static rx_block_t rx_block[2];              /* Doble buffer ping-pong: rx_block[0] (A) y rx_block[1] (B) */
static volatile uint8_t rx_dma_index = 0U;  /* Índice (0 o 1) del bloque que actualmente está llenando el DMA */
static volatile bool rx_paused = false;     /* true si ambos bloques quedaron ocupados y el DMA tuvo que pausarse */
static volatile uint32_t rx_pause_count = 0U; /* Contador de cuántas veces se pausó RX (usado para avisar por UART) */

/* Doble buffer de transmisión no bloqueante: app_loop() escribe en tx_fill y DMA1_Stream6 lee de tx_dma_buf */
static DMA_HandleTypeDef hdma_usart2_tx;    /* Handle HAL de DMA1_Stream6 (TX); static porque HAL guarda un puntero a él */
static uint8_t tx_fill[TX_BUF_SIZE];        /* Cola donde uart2_send_bytes() acumula texto de forma inmediata */
static uint16_t tx_fill_len = 0U;           /* Cantidad de bytes pendientes de enviar dentro de tx_fill[] */
static uint8_t tx_dma_buf[TX_BUF_SIZE];     /* Copia congelada que lee el DMA mientras transmite (nadie la modifica en vuelo) */
static volatile bool tx_busy = false;       /* true mientras DMA1_Stream6 transmite; la ISR TxCplt lo vuelve false */


static UART_HandleTypeDef huart2;           /* Handle HAL de USART2 (115200 8N1 en PA2/PA3) */
static DMA_HandleTypeDef hdma_usart2_rx;    /* Handle HAL de DMA1_Stream5 (RX); static porque HAL lo referencia en ISR */
static volatile uint32_t rx_error_count = 0U; /* Total de errores reportados por HAL_UART_ErrorCallback() */
static volatile uint32_t rx_last_error = 0U;  /* Máscara de bits del último error UART (overrun, framing, noise, etc.) */
static volatile uint32_t last_btn_ms = 0U;        /* Instante (HAL_GetTick) de la última pulsación aceptada en PB5 (debounce 200 ms) */
static volatile bool lcd_view_change_pending = false; /* Bandera levantada por EXTI5; app_loop() rota la vista de la LCD */
static uint16_t adc_send_index = 0U;              /* Índice (0..511) de la próxima muestra pendiente de enviar en CSV */
static uint16_t joystick_x = 2048U;               /* Última lectura en vivo del eje X (PA0, 12 bits) */
static uint16_t joystick_y = 2048U;               /* Última lectura en vivo del eje Y (PA1, 12 bits) */
static bool joystick_sample_valid = false;        /* true tras completar la primera lectura puntual del joystick */
static bool lcd_ready = false;                    /* true si el backpack PCF8574 de la LCD respondió en lcd_init() */

/* Máquina de estados finitos (FSM) no bloqueante para el ciclo ADC: captura -> separación -> envío CSV. */
typedef enum {
    APP_STATE_IDLE,            /* En reposo: acepta solicitudes ADC CAPTURE o ADC SEND */
    APP_STATE_ADC_CAPTURE,     /* Esperando que DMA2_Stream0 termine las 512 parejas X/Y */
    APP_STATE_ADC_PROCESS,     /* Separa adc_dma_buf[1024] en adc_x[512] y adc_y[512] fuera de IRQ */
    APP_STATE_ADC_SEND,        /* Envía las 512 filas CSV en bloques pequeños sin desbordar tx_fill[] */
    APP_STATE_ERROR,           /* Reporta fallo por UART, limpia banderas y vuelve de forma segura a IDLE */
    APP_STATE_COUNT            /* Cantidad total de estados válidos (usado para chequeo defensivo) */
} app_state_t;

/* Eventos que impulsan las transiciones de la FSM en cada vuelta de app_loop(). */
typedef enum {
    APP_EVENT_NONE,            /* Sin eventos pendientes en esta vuelta */
    APP_EVENT_CAPTURE_REQUEST, /* El usuario ejecutó ADC CAPTURE */
    APP_EVENT_ADC_DONE,        /* DMA2_Stream0 terminó y levantó adc_capture_data_ready */
    APP_EVENT_SEND_REQUEST,    /* El usuario ejecutó ADC SEND */
    APP_EVENT_TX_READY,        /* DMA TX y tx_fill[] están vacíos: cabe el siguiente lote CSV */
    APP_EVENT_OPERATION_ERROR  /* Falló alguna lectura/operación de la FSM */
} app_event_t;

static app_state_t app_current_state = APP_STATE_IDLE; /* Estado actual de la FSM */
static bool app_state_entry = true;                    /* true solo en la primera vuelta al entrar a un estado (acción on-entry) */
static bool app_operation_error_pending = false;       /* Marca un error detectado durante el envío CSV */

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
	if (!i2c_init()) {                             /* 1. Bus I2C1 (PB8/PB9 a 100 kHz) antes de sondear RTC y LCD */
		Error_Handler();
	}
	(void)rtc_init();                              /* 2. Tiny RTC DS1307 (0x68); si falta, no detiene el resto del sistema */
	lcd_ready = lcd_init();                        /* 3. LCD 20x4 PCF8574; si falta, sigue operando por UART */
	if (!servo_init()) {                           /* 4. PWM 50 Hz en TIM4_CH1 (PB6) para el SG90 (inicia en 90 grados) */
		Error_Handler();
	}
	if (!adc_init()) {                             /* 5. ADC1 12 bits Scan (PA0/PA1) + TIM3 TRGO (20 kHz, PC9) + DMA2 */
		Error_Handler();
	}
	joystick_button_init();                        /* 6. Pulsador SW en PB5 con EXTI5 flanco descendente y pull-up */

    uart2_init();                                  /* Configura USART2 (115200 8N1) y dispara HAL_UART_MspInit() (PA2/PA3 + DMA1) */
    uart2_send_text("\r\nParcial listo: UART, ADC, servo; RTC "); /* Encola el saludo inicial en tx_fill (se enviará en app_loop) */
    uart2_send_text(rtc_is_ready() ? "OK; LCD " : "ausente; LCD ");
    uart2_send_text(lcd_ready ? "OK. Escribe help.\r\n> " :
									"ausente. Escribe help.\r\n> ");
    uart2_start_rx();                              /* Arma la primera recepción DMA + IDLE en rx_block[0] sin esperar */
}

/*
 * Ciclo principal invocado en bucle infinito desde main().
 * Consume bloques RX listos del ping-pong, reporta errores UART, atiende
 * botón/FSM/joystick/LCD y finalmente dispara el DMA de TX si hay texto en cola.
 */
void app_loop(void)
{
    static uint8_t read_index = 0U;                /* Índice del siguiente bloque (0 o 1) que debe leer app_loop() */
    static uint32_t reported_errors = 0U;          /* Último conteo de errores UART ya impreso en la terminal */
    static uint32_t reported_pauses = 0U;          /* Último conteo de pausas RX ya impreso en la terminal */
    char msg[64];                                  /* Buffer temporal para formatear avisos de error UART */
    bool rotate_lcd_view;

    /* 1. Consumir el bloque RX actual si la ISR del DMA ya lo marcó como listo (ready == true) */
    if (rx_block[read_index].ready) {
        bool restart_aux;                          /* Guardará si el DMA se había pausado esperando un bloque libre */

        /* Alimentar el ensamblador de líneas con cada byte recibido en este bloque */
        for (uint16_t i = 0U; i < rx_block[read_index].size; i++)
        {
            line_add_byte(rx_block[read_index].data[i]);
        }

        /*
         * Sección crítica breve: evita condición de carrera si la ISR de USART2/DMA
         * dispara justo entre liberar ready y consultar/limpiar rx_paused.
         */
        __disable_irq();
        rx_block[read_index].ready = false;        /* Devuelve la propiedad del bloque al DMA */
        restart_aux = rx_paused;                   /* Consulta si el DMA estaba detenido por falta de bloques */
        rx_paused = false;                         /* Limpia la bandera de pausa antes de reanudar */
        __enable_irq();                            /* Reactiva de inmediato todas las IRQ (UART, DMA, TIM2, etc.) */

        if (restart_aux) {
            rx_dma_index = read_index;             /* Apunta el DMA al bloque que acabamos de liberar */
            uart2_start_rx();                      /* Reanuda la recepción ReceiveToIdle_DMA */
        }
        read_index = (uint8_t)(1U - read_index);   /* Alterna al otro bloque (0 -> 1, 1 -> 0) para mantener el orden */
    }

    /* Si el LCD ocupa I2C, atender la orden RTC al liberar el bus. */
    deferred_rtc_update();

    /* 2. Imprimir en contexto normal (nunca dentro de la ISR) cualquier error nuevo de USART2 */
    if (rx_error_count != reported_errors) {
        reported_errors = rx_error_count;          /* Actualiza el total ya informado para no repetir el aviso */
        (void)snprintf(msg, sizeof msg, "\r\n[uart error 0x%02lX, reception restarted]\r\n",
                       (unsigned long)rx_last_error); /* Muestra el código hexadecimal de HAL_UART_GetError() */
        uart2_send_text(msg);                      /* Encola el aviso en tx_fill */
    }
    /* Informar si en algún momento ambos bloques (A y B) estuvieron llenos a la vez */
    if (rx_pause_count != reported_pauses) {
        reported_pauses = rx_pause_count;          /* Actualiza el total ya informado */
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

    /* 6. Si hay texto acumulado en tx_fill y DMA TX está libre, arranca la transferencia sin bloquear */
    uart2_flush();
}

/* Evalúa las banderas del sistema en orden de prioridad y devuelve el siguiente evento para la FSM. */
static app_event_t app_get_next_event(void)
{
	if (app_operation_error_pending) {                 /* 1. Máxima prioridad: atender errores internos */
		app_operation_error_pending = false;
		return APP_EVENT_OPERATION_ERROR;
	}
	if (adc_capture_data_pending()) {                  /* 2. Fin de captura DMA2 listo para separar canales */
		return APP_EVENT_ADC_DONE;
	}
	if (app_current_state == APP_STATE_IDLE) {         /* 3. Solicitudes del usuario (solo se aceptan en IDLE) */
		if (commands_take_adc_capture_request()) {
			return APP_EVENT_CAPTURE_REQUEST;
		}
		if (commands_take_adc_send_request()) {
			return APP_EVENT_SEND_REQUEST;
		}
	}
	if (!tx_busy && (tx_fill_len == 0U)) {             /* 4. Canal UART TX libre para cargar el próximo bloque CSV */
		return APP_EVENT_TX_READY;
	}
	return APP_EVENT_NONE;
}

/* Avanza un paso de la FSM sin bloquear app_loop(); las acciones de entrada corren una sola vez con app_state_entry. */
static void app_fsm_step(void)
{
	app_event_t event;

	/* Chequeo defensivo por si el estado quedara corrupto */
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
	case APP_STATE_IDLE:                               /* Reposo: espera comando ADC CAPTURE o ADC SEND */
		if (event == APP_EVENT_CAPTURE_REQUEST) {
			app_current_state = APP_STATE_ADC_CAPTURE;
			app_state_entry = true;
		} else if (event == APP_EVENT_SEND_REQUEST) {
			app_current_state = APP_STATE_ADC_SEND;
			app_state_entry = true;
		}
		break;

	case APP_STATE_ADC_CAPTURE:                        /* Al entrar dispara DMA2; luego espera APP_EVENT_ADC_DONE */
		if (app_state_entry) {
			app_state_entry = false;
			if (!adc_start_capture()) {                /* Arranca 1024 halfwords disparados por TIM3_TRGO */
				app_current_state = APP_STATE_ERROR;
				app_state_entry = true;
			}
		} else if (event == APP_EVENT_ADC_DONE) {      /* La ISR de DMA2 terminó -> pasar a separar X e Y */
			app_current_state = APP_STATE_ADC_PROCESS;
			app_state_entry = true;
		}
		break;

	case APP_STATE_ADC_PROCESS:                        /* Separa adc_dma_buf[] en adc_x[512] y adc_y[512] y vuelve a IDLE */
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

	case APP_STATE_ADC_SEND:                           /* Transmite las 512 filas CSV por lotes de 8 filas cada vez que TX queda libre */
		if (app_state_entry) {
			adc_send_index = 0U;                       /* Empieza desde la muestra 0 */
			app_state_entry = false;
		}
		if (event == APP_EVENT_TX_READY) {             /* Solo carga el siguiente lote cuando DMA TX y tx_fill[] están vacíos */
			adc_csv_update();
		}
		if ((adc_send_index >= ADC_CAPTURE_SAMPLES) && /* Cuando ya salieron las 512 filas y el último DMA TX terminó... */
			!tx_busy && (tx_fill_len == 0U)) {
			adc_set_csv_sending(false);                /* ...libera el bloqueo de los buffers y regresa a IDLE */
			app_current_state = APP_STATE_IDLE;
			app_state_entry = true;
		}
		break;

	case APP_STATE_ERROR:                              /* Notifica el error por UART y restablece el estado seguro IDLE */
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

/* Configura PB5 (pulsador SW del joystick) como entrada activo-bajo con pull-up interno e interrupción EXTI. */
static void joystick_button_init(void)
{
    GPIO_InitTypeDef gpio = {0};

    __HAL_RCC_GPIOB_CLK_ENABLE();                  /* Enciende reloj de GPIOB (PB5) */
    __HAL_RCC_SYSCFG_CLK_ENABLE();                 /* SYSCFG enruta el puerto B hacia la línea EXTI5 */
    gpio.Pin = GPIO_PIN_5;                         /* Pin PB5 conectado al botón SW del joystick hacia GND */
    gpio.Mode = GPIO_MODE_IT_FALLING;              /* Dispara interrupción en flanco de bajada (al oprimir) */
    gpio.Pull = GPIO_PULLUP;                       /* Pull-up interno mantiene PB5 en HIGH mientras no se presiona */
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOB, &gpio);

    HAL_NVIC_SetPriority(EXTI9_5_IRQn, 3U, 0U);    /* Prioridad 3 (mismo nivel que TIM2, debajo de UART/DMA=2) */
    HAL_NVIC_EnableIRQ(EXTI9_5_IRQn);              /* Habilita la IRQ compartida de las líneas EXTI5..EXTI9 */
}

/* Vector de interrupción compartido por EXTI5..EXTI9; en este proyecto solo está activo PB5. */
void EXTI9_5_IRQHandler(void)
{
    HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_5);          /* Limpia el bit pendiente en EXTI->PR y llama al callback */
}

/* Antirrebote por software (200 ms) con SysTick; nunca hace I2C en la ISR, solo levanta una bandera. */
void HAL_GPIO_EXTI_Callback(uint16_t gpio_pin)
{
    uint32_t now_ms = HAL_GetTick();               /* Lee el contador de milisegundos actual */

    /* Acepta la pulsación solo si pasaron más de 200 ms desde la última (ignora rebotes mecánicos) */
    if ((gpio_pin == GPIO_PIN_5) && ((now_ms - last_btn_ms) > 200U)) {
        last_btn_ms = now_ms;
        lcd_view_change_pending = true;            /* app_loop() consumirá esta bandera para llamar a lcd_next_view() */
    }
}

/*
 * Muestrea PA0/PA1 cada 50 ms cuando no hay captura DMA de 512 muestras en curso.
 * Si "SERVO JOYSTICK ON" está activo, aplica zona muerta de +-400 cuentas alrededor de 2048
 * para evitar vibración en reposo y mapea el eje X (0..4095) al ángulo del servo (0..180 grados).
 */
static void joystick_sample_update(void)
{
    static uint32_t last_sample_ms = 0U;           /* Último instante en que se leyó el joystick */
    uint32_t now_ms = HAL_GetTick();

	if (adc_capture_is_busy() || ((now_ms - last_sample_ms) < 50U)) { /* Respeta captura DMA activa y periodo de 50 ms */
        return;
    }

    last_sample_ms = now_ms;
	if (adc_read_xy_once(&joystick_x, &joystick_y)) { /* Toma 1 par [X, Y] en vivo por DMA2 + TIM3_TRGO */
		joystick_sample_valid = true;
		if (servo_is_manual()) {                   /* Solo mueve el servo si SERVO JOYSTICK ON está activo */
			uint32_t distance = (joystick_x > 2048U) ?
				(uint32_t)(joystick_x - 2048U) :
				(uint32_t)(2048U - joystick_x);    /* Distancia absoluta respecto al centro 2048 */
			if (distance > 400U) {                 /* Fuera de la zona muerta de +-400 cuentas */
				uint32_t angle = ((uint32_t)joystick_x * 180U) / 4095U; /* Mapeo lineal entero 0..4095 -> 0..180 grados */
				(void)servo_set_angle(angle);      /* Actualiza TIM4->CCR1 (500..2500 us para SG90) */
			}
		}
	}
}

/* Refresca la vista activa de la LCD 20x4 cada 150 ms desde app_loop() (nunca desde una IRQ). */
static void lcd_refresh(void)
{
	static uint32_t last_refresh_ms = 0U;          /* Último instante de refresco de pantalla */
	uint32_t now_ms = HAL_GetTick();

	if (!lcd_ready || lcd_is_busy() ||
		((now_ms - last_refresh_ms) < 150U)) {     /* Limita el tráfico I2C1 a ~6,6 Hz (150 ms) */
		return;
	}
	last_refresh_ms = now_ms;

	switch (lcd_get_view()) {
	case VIEW_RTC:                                 /* Lee DS1307 por I2C1 y dibuja hora/fecha */
		{
			rtc_datetime_t datetime;
			if (rtc_get_datetime(&datetime)) {
				lcd_render_rtc(&datetime);
			} else {
				lcd_render_rtc(NULL);
			}
		}
		break;
	case VIEW_JOYSTICK:                            /* Dibuja barras X/Y y cuadrado continuo con el último par X/Y */
		if (joystick_sample_valid) {
			lcd_render_joystick(joystick_x, joystick_y);
		} else {
			lcd_render_joystick(2048U, 2048U);
		}
		break;
	case VIEW_SERVO:                               /* Dibuja ángulo actual y modo (joystick / Terminal) */
		lcd_render_servo(servo_get_angle(), servo_is_manual());
		break;
	default:
		lcd_set_view(VIEW_RTC);
		break;
	}

	(void)lcd_update();
}

/*
 * Empaqueta y encola hasta 8 filas CSV ("x,y\r\n") por llamada.
 * Las 512 filas suman ~6 KB (> TX_BUF_SIZE = 1536 B), por eso se dosifican en lotes
 * pequeños de hasta 128 B esperando a que tx_busy == false y tx_fill_len == 0.
 */
static void adc_csv_update(void)
{
    char csv_chunk[128];                               /* Lote temporal para hasta 8 líneas ("4095,4095\r\n" = 11 B máx c/u) */
    size_t used = 0U;                                  /* Bytes escritos dentro de csv_chunk[] */
    uint8_t rows = 0U;                                 /* Filas agregadas en esta llamada (máx 8) */

    if (tx_busy || (tx_fill_len != 0U)) {              /* Espera a que el lote anterior termine de salir por DMA TX */
        return;
    }

    while ((adc_send_index < ADC_CAPTURE_SAMPLES) && (rows < 8U)) {
        uint16_t x_value;
        uint16_t y_value;
        int written;

        if (!adc_get_sample(adc_send_index, &x_value, &y_value)) { /* Lee adc_x[i] y adc_y[i] */
            adc_set_csv_sending(false);
            app_operation_error_pending = true;        /* Fuerza transición a APP_STATE_ERROR en el siguiente paso */
            return;
        }

        written = snprintf(&csv_chunk[used], sizeof csv_chunk - used,
                           "%u,%u\r\n", (unsigned int)x_value,
                           (unsigned int)y_value);     /* Formatea una fila CSV con enteros sin signo (sin %f) */
        if ((written < 0) || ((size_t)written >= (sizeof csv_chunk - used))) {
            break;                                     /* Si no cabe otra fila en csv_chunk[], se envía en el siguiente lote */
        }

        used += (size_t)written;                       /* Avanza el puntero dentro de csv_chunk[] */
        adc_send_index++;                              /* Avanza hacia la muestra 512 */
        rows++;                                        /* Cuenta la fila empaquetada */
    }

    if (used > 0U) {
        uart2_send_bytes((const uint8_t *)csv_chunk, (uint16_t)used); /* Encola el lote en tx_fill[] para que uart2_flush() lo envíe por DMA */
    }

}

/* Vector de interrupción de USART2: atiende el evento de línea IDLE (fin de ráfaga) y errores de recepción */
void USART2_IRQHandler(void)
{
    HAL_UART_IRQHandler(&huart2);                  /* Limpia banderas en USART2->SR e invoca RxEventCallback o ErrorCallback */
}

/* Vector de interrupción de DMA1_Stream5 (USART2_RX): atiende bloque lleno (TC) o error de DMA */
void DMA1_Stream5_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_rx);           /* Limpia banderas de DMA1 y despacha HAL_UARTEx_RxEventCallback() */
}

/* Vector de interrupción de DMA1_Stream6 (USART2_TX): atiende fin de transmisión (TC) o error de DMA */
void DMA1_Stream6_IRQHandler(void)
{
    HAL_DMA_IRQHandler(&hdma_usart2_tx);           /* Limpia banderas de DMA1 y despacha HAL_UART_TxCpltCallback() */
}

/* Hook invocado automáticamente por HAL_UART_Init() para configurar relojes, pines, DMA1 y NVIC de USART2 */
void HAL_UART_MspInit(UART_HandleTypeDef *huart)
{
    GPIO_InitTypeDef gpio = {0};                   /* Estructura de configuración GPIO inicializada en ceros */

    /* Este bloque solo configura recursos de USART2; ignora cualquier otro handle UART */
    if (huart->Instance != USART2) {
        return;
    }

    /* 1. Encender relojes de USART2 (APB1), GPIOA (PA2/PA3) y DMA1 (Streams 5 y 6) */
    __HAL_RCC_USART2_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_DMA1_CLK_ENABLE();

    /* 2. Conectar PA2 (TX) y PA3 (RX) a USART2 mediante la función alternativa AF7 (conectados al ST-LINK) */
    gpio.Pin       = GPIO_PIN_2 | GPIO_PIN_3;      /* PA2 = USART2_TX, PA3 = USART2_RX */
    gpio.Mode      = GPIO_MODE_AF_PP;              /* Función alternativa push-pull */
    gpio.Pull      = GPIO_PULLUP;                  /* Pull-up mantiene la línea en reposo (estado lógico alto en UART) */
    gpio.Speed     = GPIO_SPEED_FREQ_HIGH;         /* Velocidad alta para flancos limpios a 115200 baudios */
    gpio.Alternate = GPIO_AF7_USART2;              /* AF7 enlaza PA2/PA3 con el periférico USART2 */
    HAL_GPIO_Init(GPIOA, &gpio);                   /* Aplica la configuración a los registros de GPIOA */

    /* 3a. Configurar DMA1_Stream5 Canal 4 para recepción (USART2_RX -> rx_block[].data) */
    hdma_usart2_rx.Instance                 = DMA1_Stream5;         /* Stream fijo en la tabla DMA1 para USART2_RX */
    hdma_usart2_rx.Init.Channel             = DMA_CHANNEL_4;        /* Canal 4 selecciona la solicitud de USART2_RX */
    hdma_usart2_rx.Init.Direction           = DMA_PERIPH_TO_MEMORY; /* Lee de USART2->DR y escribe en RAM */
    hdma_usart2_rx.Init.PeriphInc           = DMA_PINC_DISABLE;     /* Siempre lee del mismo registro USART2->DR */
    hdma_usart2_rx.Init.MemInc              = DMA_MINC_ENABLE;      /* Avanza por data[0], data[1], ... en memoria */
    hdma_usart2_rx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;  /* Cada dato UART recibido ocupa 1 byte (8 bits) */
    hdma_usart2_rx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;  /* Guarda unidades de 1 byte en uint8_t data[] */
    hdma_usart2_rx.Init.Mode                = DMA_NORMAL;           /* Se detiene al llenar 32 B o por IDLE; ping-pong lo relanza */
    hdma_usart2_rx.Init.Priority            = DMA_PRIORITY_HIGH;    /* Prioridad alta en el bus DMA para evitar overrun en RX */
    hdma_usart2_rx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE; /* Modo directo sin FIFO interno: cada byte pasa directo a RAM */
    if (HAL_DMA_Init(&hdma_usart2_rx) != HAL_OK) {                  /* Aplica la configuración a DMA1_Stream5 */
        Error_Handler();
    }
    __HAL_LINKDMA(huart, hdmarx, hdma_usart2_rx);  /* Vincula bidireccionalmente huart2 con su handle DMA RX */

    /* 3b. Configurar DMA1_Stream6 Canal 4 para transmisión (tx_dma_buf -> USART2_TX) */
    hdma_usart2_tx.Instance                 = DMA1_Stream6;         /* Stream fijo en la tabla DMA1 para USART2_TX */
    hdma_usart2_tx.Init.Channel             = DMA_CHANNEL_4;        /* Canal 4 selecciona la solicitud de USART2_TX */
    hdma_usart2_tx.Init.Direction           = DMA_MEMORY_TO_PERIPH; /* Lee de tx_dma_buf[] y escribe en USART2->DR */
    hdma_usart2_tx.Init.PeriphInc           = DMA_PINC_DISABLE;     /* Siempre escribe en el mismo registro USART2->DR */
    hdma_usart2_tx.Init.MemInc              = DMA_MINC_ENABLE;      /* Avanza byte a byte por tx_dma_buf[] */
    hdma_usart2_tx.Init.PeriphDataAlignment = DMA_PDATAALIGN_BYTE;  /* Envía 1 byte por trama UART */
    hdma_usart2_tx.Init.MemDataAlignment    = DMA_MDATAALIGN_BYTE;  /* Lee 1 byte de memoria por transferencia */
    hdma_usart2_tx.Init.Mode                = DMA_NORMAL;           /* Envía exactamente tx_fill_len bytes y se detiene */
    hdma_usart2_tx.Init.Priority            = DMA_PRIORITY_LOW;     /* Prioridad menor que RX para privilegiar recepción sin pérdidas */
    hdma_usart2_tx.Init.FIFOMode            = DMA_FIFOMODE_DISABLE; /* Modo directo sin FIFO interno */
    if (HAL_DMA_Init(&hdma_usart2_tx) != HAL_OK) {                  /* Aplica la configuración a DMA1_Stream6 */
        Error_Handler();
    }
    __HAL_LINKDMA(huart, hdmatx, hdma_usart2_tx);  /* Vincula bidireccionalmente huart2 con su handle DMA TX */

    /* 4. Habilitar las tres IRQ en el NVIC con prioridad 2 (mayor que TIM2/EXTI en 3 e I2C en 4) */
    HAL_NVIC_SetPriority(DMA1_Stream5_IRQn, 2, 0); /* IRQ de DMA RX */
    HAL_NVIC_EnableIRQ(DMA1_Stream5_IRQn);
    HAL_NVIC_SetPriority(USART2_IRQn, 2, 0);       /* IRQ de USART2 (IDLE, TC final y errores) */
    HAL_NVIC_EnableIRQ(USART2_IRQn);
    HAL_NVIC_SetPriority(DMA1_Stream6_IRQn, 2, 0); /* IRQ de DMA TX */
    HAL_NVIC_EnableIRQ(DMA1_Stream6_IRQn);
}



/*
 * Callback invocado por HAL en contexto de interrupción cuando termina una recepción DMA
 * por línea IDLE (dejó de entrar texto) o por TC (se llenaron los 32 bytes del bloque).
 * Aquí ocurre el cambio "ping-pong" al otro bloque sin perder tiempo esperando a app_loop().
 */
void HAL_UARTEx_RxEventCallback(UART_HandleTypeDef *huart, uint16_t Size)
{
    /* Ignora eventos HT (Half Transfer, ya desactivado); procesa únicamente IDLE y TC */
    if ((huart->Instance == USART2) &&
        (HAL_UARTEx_GetRxEventType(huart) != HAL_UART_RXEVENT_HT)) {
        uint8_t filled_index = rx_dma_index;                /* Índice del bloque que el DMA acaba de llenar */
        uint8_t other_index = (uint8_t)(1U - filled_index); /* Índice del bloque alterno (0 <-> 1) */

        rx_block[filled_index].size = Size;                 /* Guarda cuántos bytes válidos escribió el DMA */
        rx_block[filled_index].ready = true;                /* Cede el bloque a app_loop() para que lo procese */
        if (!rx_block[other_index].ready) {                 /* Si el otro bloque está libre... */
            rx_dma_index = other_index;                     /* ...cambia el DMA hacia el bloque libre... */
            uart2_start_rx();                               /* ...y reanuda la recepción de inmediato */
        } else {
            rx_paused = true;                               /* Ambos bloques están ocupados: pausa RX hasta liberar uno */
            rx_pause_count++;                               /* Registra el evento para notificarlo desde app_loop() */
        }
    }
}

/* Callback invocado por HAL cuando USART2 detecta un error (overrun, ruido, framing o paridad) */
void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        rx_last_error = HAL_UART_GetError(huart);   /* Guarda el código de error para imprimirlo fuera de la ISR */
        rx_error_count++;                           /* Incrementa contador para que app_loop() note el error nuevo */
        if (huart->gState == HAL_UART_STATE_READY) {
            tx_busy = false;                        /* Si el canal TX quedó libre tras el error, desbloquea la cola TX */
        }
        if (!rx_paused) {
            uart2_start_rx();                       /* Rearma el DMA RX automáticamente para no dejar colgada la consola */
        }
    }
}

/* Callback invocado por HAL cuando DMA1_Stream6 y USART2 terminaron de enviar tx_dma_buf[] */
void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART2) {
        tx_busy = false;                            /* Libera tx_dma_buf[]; el próximo uart2_flush() podrá enviar tx_fill[] */
    }
}


/* FUNCIONES PRIVADAS DE TRANSPORTE UART Y ENSAMBLADO DE LÍNEAS */

/* Configura USART2 a 115200 baudios, 8N1, modo TX+RX, sin control de flujo y sobremuestreo x16 */
static void uart2_init(void)
{
    huart2.Instance          = USART2;              /* Periférico USART2 (conectado al puerto COM virtual del ST-LINK) */
    huart2.Init.BaudRate     = 115200U;             /* Velocidad: 115 200 bits/s (~11,5 KB/s) */
    huart2.Init.WordLength   = UART_WORDLENGTH_8B;  /* 8 bits de datos por carácter */
    huart2.Init.StopBits     = UART_STOPBITS_1;     /* 1 bit de parada */
    huart2.Init.Parity       = UART_PARITY_NONE;    /* Sin bit de paridad */
    huart2.Init.Mode         = UART_MODE_TX_RX;     /* Habilita tanto transmisión como recepción */
    huart2.Init.HwFlowCtl    = UART_HWCONTROL_NONE; /* Sin señales físicas RTS/CTS */
    huart2.Init.OverSampling = UART_OVERSAMPLING_16;/* 16 muestras por bit (mayor inmunidad al ruido) */
    if (HAL_UART_Init(&huart2) != HAL_OK) {         /* Llama internamente a HAL_UART_MspInit() y calcula BRR con PCLK1=50 MHz */
        Error_Handler();
    }
}

/*
 * Arma el DMA RX sobre el bloque activo (rx_block[rx_dma_index]).
 * Finaliza al llenarse 32 bytes (TC) o al quedar la línea en reposo (IDLE).
 * Desactiva DMA_IT_HT (Half Transfer) para no interrumpir a mitad del bloque (16 bytes).
 */
static void uart2_start_rx(void)
{
    if (HAL_UARTEx_ReceiveToIdle_DMA(&huart2, rx_block[rx_dma_index].data,
                                     RX_BLOCK_SIZE) == HAL_OK) {
        __HAL_DMA_DISABLE_IT(&hdma_usart2_rx, DMA_IT_HT); /* Apaga la IRQ de mitad de transferencia */
    }
}

/* Copia bytes al final de tx_fill[] sin bloquear la CPU; si no caben completos, descarta ese bloque */
static void uart2_send_bytes(const uint8_t *data, uint16_t length)
{
    /* Verifica que haya espacio suficiente para evitar desbordamiento de tx_fill[] */
    if (length > (TX_BUF_SIZE - tx_fill_len)) {
        return;                                     /* Descarta el mensaje entero en lugar de truncar a mitad */
    }
    memcpy(&tx_fill[tx_fill_len], data, length);    /* Copia los bytes al final de la cola pendiente */
    tx_fill_len = (uint16_t)(tx_fill_len + length); /* Actualiza el número de bytes acumulados en tx_fill[] */
}

/* Envoltorio cómodo para encolar una cadena C terminada en '\0' en tx_fill[] */
static void uart2_send_text(const char *text)
{
    uart2_send_bytes((const uint8_t *)text, (uint16_t)strlen(text)); /* Calcula longitud y encola sin bloquear */
}

/* Si el DMA TX está libre y hay bytes pendientes en tx_fill[], dispara una transmisión DMA no bloqueante */
static void uart2_flush(void)
{
    if ((!tx_busy) && (tx_fill_len > 0U)) {         /* Solo inicia si no hay envío en curso y la cola no está vacía */
        memcpy(tx_dma_buf, tx_fill, tx_fill_len);   /* Congela una copia estable para que el DMA la lea sin riesgo de cambios */
        tx_busy = true;                             /* Marca TX ocupado ANTES de llamar a HAL para evitar race conditions */
        if (HAL_UART_Transmit_DMA(&huart2, tx_dma_buf, tx_fill_len) == HAL_OK) {
            tx_fill_len = 0U;                       /* Vacía tx_fill[] para aceptar mensajes nuevos mientras el DMA envía */
        } else {
            tx_busy = false;                        /* Si HAL rechazó el envío, libera la bandera y reintentará en la próxima vuelta */
        }
    }
}



/*
 * Ensamblador de líneas: recibe un byte proveniente de rx_block[], le hace eco
 * en la terminal y lo acumula en line[64] hasta encontrar Enter (\r, \n o \r\n).
 */
static void line_add_byte(uint8_t new_byte)
{
    static uint8_t previous_byte = 0U;              /* Recuerda el byte anterior para detectar secuencias CRLF ("\r\n") */

    /* Si '\r' ya cerró el comando, ignora el '\n' inmediato que completa "\r\n" (evita doble ejecución) */
    if ((new_byte == '\n') && (previous_byte == '\r')) {
        previous_byte = new_byte;
        return;                                     /* Descarta la segunda mitad de CRLF */
    }
    previous_byte = new_byte;                       /* Guarda el byte actual para evaluarlo contra el siguiente */

    if ((new_byte == '\r') || (new_byte == '\n')) { /* Llegó fin de línea (CR o LF): el comando está completo */
        uart2_send_text("\r\n");                    /* Salto de línea en la terminal antes de imprimir la respuesta */
        line_execute();                             /* Parsear, ejecutar el comando y encolar su respuesta */
        uart2_send_text("> ");                      /* Imprimir el prompt para el siguiente comando */
    } else if (line_len < LINE_MAX_LEN) {           /* Aún hay espacio dentro de los 63 caracteres permitidos */
        line[line_len] = (char)new_byte;            /* Almacena el carácter en el buffer de línea */
        line_len++;                                 /* Incrementa la longitud acumulada */
        uart2_send_bytes(&new_byte, 1U);            /* Hace eco del carácter al usuario para que vea lo que teclea */
    } else {
        line_too_long = true;                       /* Superó 63 bytes: sigue leyendo hasta Enter para rechazar toda la línea */
    }
}

/*
 * Cierra line[] con '\0', la entrega a cmd_parse() y luego a commands_execute(),
 * encola la respuesta en el transporte TX y reinicia el ensamblador para la siguiente línea.
 */
static void line_execute(void)
{
    cmd_t cmd;                                      /* Estructura donde cmd_parse() deposita id, name, argc y argv[] */
    static char reply[TX_BUF_SIZE];                 /* static (1536 B) para no consumir el stack; guarda el texto de respuesta */

    if (line_too_long) {                            /* Si excedió LINE_MAX_LEN, no intenta parsear un comando truncado */
        uart2_send_text("error: line too long\r\n");
    } else {
        line[line_len] = '\0';                      /* Convierte los bytes acumulados en una cadena C válida */
        if (cmd_parse(line, &cmd)) {                /* Divide line in-place; devuelve false si la línea estaba vacía */
            /* Si es una orden RTC y la LCD está usando I2C1, la difiere para ejecutarla al liberarse el bus */
            if ((cmd.id == CMD_RTC) && lcd_is_busy()) {
                if (!deferred_rtc_pending) {
                    memcpy(deferred_rtc_line, line, line_len + 1U);
                    deferred_rtc_pending = true;
                } else {
                    uart2_send_text("error: RTC command queue full; retry\r\n");
                }
            } else {
                commands_execute(&cmd, reply, sizeof reply); /* Ejecuta la orden y rellena reply[] sin tocar USART2 */
                uart2_send_text(reply);             /* Encola la respuesta en tx_fill[] */
                uart2_send_text("\r\n");            /* Cierra la respuesta con salto de línea */
            }
        }
    }
    line_len = 0U;                                  /* Reinicia el acumulador para el siguiente comando */
    line_too_long = false;                          /* Limpia la bandera de exceso de longitud */
}

/* Ejecuta una orden RTC que se haya diferido si la pantalla estaba ocupando I2C1 (resguardo de bus compartido). */
static void deferred_rtc_update(void)
{
	char command_line[LINE_MAX_LEN + 1U];          /* Copia local de la línea guardada para parsearla in-place */
	char reply[224];                               /* Buffer temporal para la respuesta del comando RTC */
	cmd_t cmd;                                     /* Comando parseado */

	if (!deferred_rtc_pending || lcd_is_busy()) {  /* Nada pendiente o el bus I2C1 aún sigue ocupado */
		return;
	}

	memcpy(command_line, deferred_rtc_line, sizeof command_line); /* Copia la línea pendiente antes de limpiarla */
	deferred_rtc_pending = false;                  /* Libera la ranura para futuras órdenes */
	if (cmd_parse(command_line, &cmd)) {           /* Re-parsea y ejecuta el comando RTC diferido */
		commands_execute(&cmd, reply, sizeof reply);
		uart2_send_text(reply);
		uart2_send_text("\r\n");
	}
}
