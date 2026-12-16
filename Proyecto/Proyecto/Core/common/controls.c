/* Core/common/controls.c — teclado de 12 botones con debounce (5 ms) y 3 encoders hardware (TIM3/TIM4/TIM1)
 * Autor: Steven Arley Oquendo Rave
 *
 * MAPA DE PINES (especificaci_n_del_sintetizador_stm32f411.md):
 *   Teclado (12 botones activos en bajo, GPIO_PULLUP -> GND):
 *     0(C)=PC10, 1(C#)=PC12, 2(D)=PC11, 3(D#)=PD2, 4(E)=PC2, 5(F)=PC3,
 *     6(F#)=PC0, 7(G)=PC1, 8(G#)=PB0, 9(A)=PA4, 10(A#)=PA1, 11(B)=PA0
 *
 *   Encoders hardware (Encoder Mode TI1+TI2 con filtro digital interno ICFilter=0x0F):
 *     Enc 1: PA6 (TIM3_CH1), PA7 (TIM3_CH2), AF2 | SW = PA12
 *     Enc 2: PB6 (TIM4_CH1), PB7 (TIM4_CH2), AF2 | SW = PC13
 *     Enc 3: PA8 (TIM1_CH1), PA9 (TIM1_CH2), AF1 | SW = PB5
 */
#include "stm32f4xx_hal.h"
#include "controls.h"

#define CONTROLS_POLL_MS         5U   /* Periodo de escaneo no bloqueante (5 ms -> 200 Hz) */
#define CONTROLS_DEBOUNCE_TICKS  3U   /* 3 lecturas consecutivas iguales = 15 ms de debounce */
#define ENC_COUNTS_PER_DETENT    4    /* Encoders EC11/KY-040: 4 flancos TI12 por clic físico */

typedef struct {
    GPIO_TypeDef *port;
    uint16_t      pin;
} gpio_pin_t;

typedef struct {
    bool    stable;
    uint8_t cnt;
    bool    pressed_evt;
    bool    released_evt;
} btn_state_t;

typedef struct {
    TIM_HandleTypeDef htim;
    uint16_t          last_cnt;
    int32_t           accum;
    int16_t           pending_steps;
    btn_state_t       sw;
} enc_state_t;

/* Tabla fija de los 12 botones de la escala cromática (0=C .. 11=B) */
static const gpio_pin_t key_pins[CONTROLS_KEY_COUNT] = {
    { GPIOC, GPIO_PIN_10 }, /* 0:  C  */
    { GPIOC, GPIO_PIN_12 }, /* 1:  C# */
    { GPIOC, GPIO_PIN_11 }, /* 2:  D  */
    { GPIOD, GPIO_PIN_2  }, /* 3:  D# */
    { GPIOC, GPIO_PIN_2  }, /* 4:  E  */
    { GPIOC, GPIO_PIN_3  }, /* 5:  F  */
    { GPIOC, GPIO_PIN_0  }, /* 6:  F# */
    { GPIOC, GPIO_PIN_1  }, /* 7:  G  */
    { GPIOB, GPIO_PIN_0  }, /* 8:  G# */
    { GPIOA, GPIO_PIN_4  }, /* 9:  A  */
    { GPIOA, GPIO_PIN_1  }, /* 10: A# */
    { GPIOA, GPIO_PIN_0  }  /* 11: B  */
};

/* Pulsadores SW de los 3 encoders (activos en bajo con pull-up interno) */
static const gpio_pin_t enc_sw_pins[CONTROLS_ENC_COUNT] = {
    { GPIOA, GPIO_PIN_12 }, /* Enc 1 SW */
    { GPIOC, GPIO_PIN_13 }, /* Enc 2 SW (compartido con B1 de Nucleo, activo en bajo) */
    { GPIOB, GPIO_PIN_5  }  /* Enc 3 SW */
};

static btn_state_t keys[CONTROLS_KEY_COUNT];
static enc_state_t encs[CONTROLS_ENC_COUNT];
static uint32_t    last_poll_ms = 0U;

/* Prototipos privados */
static bool init_encoder_timer(TIM_HandleTypeDef *htim, TIM_TypeDef *instance);
static void update_button(btn_state_t *btn, bool raw_pressed);

bool controls_init(void)
{
    GPIO_InitTypeDef gpio = {0};

    /* 1. Encender relojes de puertos GPIO y de los 3 timers de encoders */
    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_TIM3_CLK_ENABLE();
    __HAL_RCC_TIM4_CLK_ENABLE();
    __HAL_RCC_TIM1_CLK_ENABLE();

    /* 2. Configurar los 12 botones de notas como entradas con Pull-Up interno */
    gpio.Mode  = GPIO_MODE_INPUT;
    gpio.Pull  = GPIO_PULLUP;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;
    for (uint32_t i = 0U; i < CONTROLS_KEY_COUNT; i++) {
        gpio.Pin = key_pins[i].pin;
        HAL_GPIO_Init(key_pins[i].port, &gpio);
        keys[i].stable       = false;
        keys[i].cnt          = 0U;
        keys[i].pressed_evt  = false;
        keys[i].released_evt = false;
    }

    /* 3. Configurar los 3 pulsadores SW de encoders como entradas con Pull-Up interno */
    for (uint32_t i = 0U; i < CONTROLS_ENC_COUNT; i++) {
        gpio.Pin = enc_sw_pins[i].pin;
        HAL_GPIO_Init(enc_sw_pins[i].port, &gpio);
        encs[i].sw.stable       = false;
        encs[i].sw.cnt          = 0U;
        encs[i].sw.pressed_evt  = false;
        encs[i].sw.released_evt = false;
    }

    /* 4. Configurar pines de cuadratura (AF + Pull-Up interno) de los 3 encoders */
    gpio.Mode  = GPIO_MODE_AF_PP;
    gpio.Pull  = GPIO_PULLUP;
    gpio.Speed = GPIO_SPEED_FREQ_LOW;

    /* Encoder 1: PA6 (TIM3_CH1) y PA7 (TIM3_CH2) en AF2 */
    gpio.Pin       = GPIO_PIN_6 | GPIO_PIN_7;
    gpio.Alternate = GPIO_AF2_TIM3;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* Encoder 2: PB6 (TIM4_CH1) y PB7 (TIM4_CH2) en AF2 */
    gpio.Pin       = GPIO_PIN_6 | GPIO_PIN_7;
    gpio.Alternate = GPIO_AF2_TIM4;
    HAL_GPIO_Init(GPIOB, &gpio);

    /* Encoder 3: PA8 (TIM1_CH1) y PA9 (TIM1_CH2) en AF1 */
    gpio.Pin       = GPIO_PIN_8 | GPIO_PIN_9;
    gpio.Alternate = GPIO_AF1_TIM1;
    HAL_GPIO_Init(GPIOA, &gpio);

    /* 5. Arrancar TIM3, TIM4 y TIM1 en modo Encoder hardware */
    if (!init_encoder_timer(&encs[ENC_1].htim, TIM3) ||
        !init_encoder_timer(&encs[ENC_2].htim, TIM4) ||
        !init_encoder_timer(&encs[ENC_3].htim, TIM1)) {
        return false;
    }

    for (uint32_t i = 0U; i < CONTROLS_ENC_COUNT; i++) {
        encs[i].last_cnt      = (uint16_t)__HAL_TIM_GET_COUNTER(&encs[i].htim);
        encs[i].accum         = 0;
        encs[i].pending_steps = 0;
    }

    last_poll_ms = HAL_GetTick();
    return true;
}

bool controls_update(void)
{
    uint32_t now_ms = HAL_GetTick();

    if ((now_ms - last_poll_ms) < CONTROLS_POLL_MS) {
        return false;
    }
    last_poll_ms = now_ms;

    /* 1. Leer y filtrar (debounce) los 12 botones de notas (lógica activa en bajo: RESET = presionado) */
    for (uint32_t i = 0U; i < CONTROLS_KEY_COUNT; i++) {
        bool raw = (HAL_GPIO_ReadPin(key_pins[i].port, key_pins[i].pin) == GPIO_PIN_RESET);
        update_button(&keys[i], raw);
    }

    /* 2. Leer los 3 encoders hardware (delta de 16 bits con signo) y sus pulsadores SW */
    for (uint32_t i = 0U; i < CONTROLS_ENC_COUNT; i++) {
        uint16_t now_cnt = (uint16_t)__HAL_TIM_GET_COUNTER(&encs[i].htim);
        int16_t  diff    = (int16_t)(now_cnt - encs[i].last_cnt); /* Maneja wrap 65535<->0 automático */
        encs[i].last_cnt = now_cnt;

        if (diff != 0) {
            encs[i].accum += (int32_t)diff;
            int32_t steps = encs[i].accum / ENC_COUNTS_PER_DETENT;
            if (steps != 0) {
                encs[i].accum -= steps * ENC_COUNTS_PER_DETENT;
                encs[i].pending_steps = (int16_t)(encs[i].pending_steps + steps);
            }
        }

        bool raw_sw = (HAL_GPIO_ReadPin(enc_sw_pins[i].port, enc_sw_pins[i].pin) == GPIO_PIN_RESET);
        update_button(&encs[i].sw, raw_sw);
    }

    return true;
}

bool controls_take_key_pressed(uint8_t key_index)
{
    if ((key_index >= CONTROLS_KEY_COUNT) || !keys[key_index].pressed_evt) {
        return false;
    }
    keys[key_index].pressed_evt = false;
    return true;
}

bool controls_take_key_released(uint8_t key_index)
{
    if ((key_index >= CONTROLS_KEY_COUNT) || !keys[key_index].released_evt) {
        return false;
    }
    keys[key_index].released_evt = false;
    return true;
}

bool controls_is_key_down(uint8_t key_index)
{
    if (key_index >= CONTROLS_KEY_COUNT) {
        return false;
    }
    return keys[key_index].stable;
}

uint16_t controls_get_keys_mask(void)
{
    uint16_t mask = 0U;
    for (uint8_t i = 0U; i < CONTROLS_KEY_COUNT; i++) {
        if (keys[i].stable) {
            mask |= (uint16_t)(1U << i);
        }
    }
    return mask;
}

int16_t controls_take_enc_delta(enc_id_t enc)
{
    if ((uint32_t)enc >= CONTROLS_ENC_COUNT) {
        return 0;
    }
    int16_t delta = encs[enc].pending_steps;
    encs[enc].pending_steps = 0;
    return delta;
}

bool controls_take_enc_pressed(enc_id_t enc)
{
    if (((uint32_t)enc >= CONTROLS_ENC_COUNT) || !encs[enc].sw.pressed_evt) {
        return false;
    }
    encs[enc].sw.pressed_evt = false;
    return true;
}

uint16_t controls_get_enc_raw_cnt(enc_id_t enc)
{
    if ((uint32_t)enc >= CONTROLS_ENC_COUNT) {
        return 0U;
    }
    return (uint16_t)__HAL_TIM_GET_COUNTER(&encs[enc].htim);
}

bool controls_is_enc_sw_down(enc_id_t enc)
{
    if ((uint32_t)enc >= CONTROLS_ENC_COUNT) {
        return false;
    }
    return encs[enc].sw.stable;
}

/* ---- Funciones privadas ---- */

/* Configura un Timer de 16 bits en modo Encoder cuadratura TI1+TI2 con filtro digital máximo (0x0F) */
static bool init_encoder_timer(TIM_HandleTypeDef *htim, TIM_TypeDef *instance)
{
    TIM_Encoder_InitTypeDef enc_cfg = {0};

    htim->Instance               = instance;
    htim->Init.Prescaler         = 0U;
    htim->Init.CounterMode       = TIM_COUNTERMODE_UP;
    htim->Init.Period            = 0xFFFFU;
    htim->Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
    htim->Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;

    enc_cfg.EncoderMode  = TIM_ENCODERMODE_TI12;
    enc_cfg.IC1Polarity  = TIM_ICPOLARITY_RISING;
    enc_cfg.IC1Selection = TIM_ICSELECTION_DIRECTTI;
    enc_cfg.IC1Prescaler = TIM_ICPSC_DIV1;
    enc_cfg.IC1Filter    = 0x0FU; /* Filtro digital hardware contra rebotes de contactos */
    enc_cfg.IC2Polarity  = TIM_ICPOLARITY_RISING;
    enc_cfg.IC2Selection = TIM_ICSELECTION_DIRECTTI;
    enc_cfg.IC2Prescaler = TIM_ICPSC_DIV1;
    enc_cfg.IC2Filter    = 0x0FU;

    if (HAL_TIM_Encoder_Init(htim, &enc_cfg) != HAL_OK) {
        return false;
    }
    __HAL_TIM_SET_COUNTER(htim, 0U);
    return HAL_TIM_Encoder_Start(htim, TIM_CHANNEL_ALL) == HAL_OK;
}

/* Debounce por contador: exige CONTROLS_DEBOUNCE_TICKS (15 ms) estables antes de emitir evento de flanco */
static void update_button(btn_state_t *btn, bool raw_pressed)
{
    if (raw_pressed == btn->stable) {
        btn->cnt = 0U;
        return;
    }

    btn->cnt++;
    if (btn->cnt >= CONTROLS_DEBOUNCE_TICKS) {
        btn->cnt    = 0U;
        btn->stable = raw_pressed;
        if (raw_pressed) {
            btn->pressed_evt = true;
        } else {
            btn->released_evt = true;
        }
    }
}
