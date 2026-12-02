# Taller Joystick: ADC + UART

Guía para monitores · NUCLEO-F411RE · HAL · `Talleres/Src/mainJoystick.c`

VRx **PA0** IN0VRy **PA1** IN1 USART2 **PA2/PA3** 115200 8N1LED **PH1** TIM4 250 msMuestreo **TIM3** 100 ms

Velocidad [x] Animar el SAR bit a bit [ ] Volver al centro al soltar t = 0 ms

Atajos: Espacio reproducir/pausa · P un paso · A SAR bit a bit · R reiniciar · F pantalla completa · ← ↑ → ↓ mover el joystick · C centrar

## Joystick arrastra o usa las flechas

ARRIBA ABAJO IZQ DER

X · PA0Y · PA1 Pin ahora1,650 V1,650 V Retenido——

El cuadro punteado es la zona muerta de ±400 cuentas. «Retenido» es lo que congeló el sample-and-hold al empezar cada canal: mover la palanca durante la conversión no cambia el resultado.

## Máquina de estados

### Listo

Pulsa Reproducir o Paso.

## mainJoystick.c líneas que se ejecutan

## Terminal serial /dev/ttyACM0 · 115200 8N1

Esperando datos…

LED PH1 (encendido al arrancar)

La terminal muestra lo mismo que verían los estudiantes en VS Code. La animación va mucho más lenta que la tarjeta: en el hardware una muestra completa (ADC + UART) tarda unos 3,7 ms y llega una cada 100 ms.

## Aproximaciones sucesivas con un voltaje que tú eliges

Voltaje en el pin: **2,100 V**

0 V0,8251,652,4753,3 V

Franja de color: dónde puede estar todavía el voltaje. Línea naranja: voltaje de prueba del paso actual. Línea oscura: el voltaje del pin. Cada paso parte la franja a la mitad.

| Paso | Bit | Prueba | Dec. | V prueba | ¿Vpin ≥? | Queda |
| --- | --- | --- | --- | --- | --- | --- |

## Cómo dictarlo

**Ritmo sugerido: 15 a 20 minutos.** Primero el juego, después el circuito, al final las cuentas.

1. **El juego de adivinar.** «Pienso un número del 0 al 4095. Solo respondo sí o no. ¿Cuántas preguntas necesitan?» Casi siempre alguien llega a la búsqueda binaria: 12 preguntas, porque 212 = 4096. Eso es el SAR.
2. **Las tres piezas.** Sample-and-hold (congela el voltaje), DAC interno (fabrica la pregunta) y comparador (responde sí o no). El registro guarda las respuestas.
3. **Apilar bits.** Usa el panel de la izquierda: cada bit que queda en 1 suma su peso (2048, 1024, …, 1). El valor raw es la suma de los pesos que sobrevivieron.
4. **Del raw al voltaje.** Termina con `mV = raw × 3300 / 4095` y el porqué de multiplicar antes de dividir.

### Preguntas frecuentes

**¿Es 4095 o 4096?** El LSB ideal es 3,3 V / 4096 = 0,806 mV (4096 escalones). El código divide entre 4095 para que el raw máximo dé exactamente 3300 mV. La diferencia entre las dos fórmulas nunca pasa de 1 mV, menos que un LSB.

**¿Por qué no da 2048 con el joystick quieto?** El potenciómetro no queda justo en la mitad y el ruido mueve los últimos bits. Por eso existe la zona muerta.

**¿Por qué el resultado se queda por debajo?** El SAR ideal se queda con el escalón de abajo: el error va de 0 a 1 LSB, no de −½ a +½. Con 2,10 V da 2606 (2,0996 V), no 2607.

### Puntos a vigilar en el código

- `EOCSelection = ADC_EOC_SINGLE_CONV` es obligatorio para leer los dos canales sin DMA. Con `SEQ_CONV` solo hay un callback por secuencia: `adc_index` nunca llega a 2 y no sale ninguna línea por UART.
- Con `SINGLE_CONV` y dos rangos, la HAL no apaga `EOCIE` al terminar: el callback llega dos veces, como se necesita.
- `adc_index = 0` debe ir **antes** de `HAL_ADC_Start_IT`, porque el primer callback llega 61,5 µs después.
- **Overrun.** El muestreo es de 480 ciclos a propósito. Con 84 ciclos, Y termina 12 µs (192 ciclos de CPU) después de X, y el `HAL_ADC_IRQHandler` compilado con `-O0` no alcanza a leer `DR`: el ADC levanta OVR, aborta la secuencia, `adc_index` se queda en 1 y no sale nada por UART, aunque el LED sí parpadea. Es la causa más probable de que la primera versión (84 ciclos) no enviara nada.
- `(uint32_t) raw * 3300`: sin el cast también funciona por la promoción a `int`, pero sirve para mostrar que 13 513 500 no cabe en 16 bits.
- PA0 y PA1 en `GPIO_MODE_ANALOG` y sin pull. Un pull-up interno (unos 40 kΩ) contra el potenciómetro de 10 kΩ desplaza la lectura.
- Joystick a **3V3**. Con 5 V el raw se queda pegado en 4095 en buena parte del recorrido.

## Trama 8N1 de un carácter

Carácter

Línea TX en reposo en 1. Bit de start en 0, los 8 bits de datos del **menos** al **más** significativo, bit de stop en 1. A 115200 baudios cada bit dura 8,68 µs y el carácter completo 86,8 µs.

## Lo que tarda una línea

| Baudios | Bit | Carácter (10 bits) | Línea de 43 caracteres | ¿Cabe en 100 ms? |
| --- | --- | --- | --- | --- |

## Cómo dictarlo

**Ritmo sugerido: 10 minutos**, y que cada grupo abra su terminal antes de seguir.

1. La UART no lleva reloj: los dos lados acuerdan la velocidad (baudios) y el formato (8N1) de antemano.
2. Dibuja en el tablero la trama de la letra `X` (0x58): `0 | 0 0 0 1 1 0 1 0 | 1`. Que noten que el bit 0 sale primero.
3. Cuenta los caracteres de la línea (43 con `\r\n`) y calcula los 3,7 ms. Pregunta si eso bloquea la FSM: sí, pero mucho menos que los 100 ms entre muestras.
4. Muestra `sprintf`: `%04u`, `%4lu` y por qué se le pasa `len` a `HAL_UART_Transmit`. Ojo: `sprintf` no conoce el tamaño de `line`; la línea más larga ocupa 48 de las 64 posiciones (47 caracteres + `'\0'`). Si alguien agranda el formato sin agrandar `line`, se pisa la pila y el síntoma puede ser un HardFault lejos de la causa.

### Ayuda para la terminal

- **No llega nada pero el LED parpadea:** pausar y mirar `adc_index` y `hadc1.ErrorCode`. Si `adc_index` está en 1 y `ErrorCode` tiene el bit de overrun (0x02), el muestreo es demasiado corto (ver «ADC paso a paso»).
- **No llega nada:** revisar que el puerto sea el del ST-Link (`/dev/ttyACM0` en Linux, «STMicroelectronics STLink Virtual COM Port» en Windows) y que el programa no esté detenido en un breakpoint.
- **Llegan símbolos raros:** los baudios de la terminal no coinciden con 115200. También pasa si se cambia el reloj sin avisarle a la HAL: `HAL_UART_Init` calcula el BRR con la frecuencia que le reporta `HAL_RCC`.
- **Linux, «permiso denegado»:** el usuario debe estar en el grupo `dialout` (cerrar sesión después de agregarlo).
- **Las líneas se montan unas sobre otras:** falta el `\r`, o la terminal no hace el salto de línea.
- **Se cuelga en `HAL_UART_Transmit`:** casi siempre falta `HAL_IncTick()` en `SysTick_Handler` y el timeout nunca vence.

### Depuración del camino completo

- Breakpoint en `HAL_TIM_PeriodElapsedCallback`: se detiene con TIM3 y con TIM4. Mirar `htim->Instance`.
- Breakpoint en `HAL_ADC_ConvCpltCallback`: dos paradas por muestra, con `adc_index` en 0 y luego en 1.
- En Peripherals → ADC1: `SQR1.L = 1` (2 conversiones), `SQR3.SQ1 = 0`, `SQR3.SQ2 = 1`, `CR1.SCAN = 1`, `CR2.EOCS = 1`.
- Con el programa detenido el LED se congela y la terminal deja de recibir: el núcleo y sus interrupciones están parados.

## Talleres/Src/mainJoystick.c

Para compilarlo: en `cmake/files.cmake`, `set(MAIN_SRC "mainJoystick.c")`. El `CMakeLists.txt` ya agrega `stm32f4xx_it.c` y los drivers HAL de ADC y UART, y `Inc/stm32f4xx_hal_conf.h` ya activa sus módulos. Son dos archivos, como en los pasos 7 y 9 del tutorial de HAL.

## Talleres/Src/stm32f4xx_it.c

Los cuatro vectores de interrupción, con los `extern` de los handles de `mainJoystick.c`. Si no está en `target_sources()`, el proyecto compila sin errores pero se cuelga en `Default_Handler` con el primer SysTick (ni el LED parpadea).

### 1. Tabla SAR para 0,90 V

Bits, de b11 a b0: `0 1 0 0 0 1 0 1 1 1 0 1` → `0100 0101 1101` = **1117** (0x45D).\
El callback calcula 1117 × 3300 / 4095 = 900,15 → **900 mV**. Se puede comprobar en la pestaña «ADC paso a paso» con el control en 0,900 V.

### 2. raw = 3500

3500 × 3300 / 4095 = **2820 mV** (2,82 V). Con Y = 2048: dx = 1452 y dy = 0. Como |dx| ≥ 400 y |dx| ≥ |dy| con dx > 0, reporta **DERECHA**.

### 3. ADC de 10 bits

Máximo 210 − 1 = **1023**. LSB = 3,3 V / 1024 = **3,22 mV**. Conversión de un canal: 10 ciclos de SAR + 480 de muestreo = 490 ciclos = 61,25 µs.\
En el callback: `adc_raw[adc_index] * 3300 / 1023`. En `get_direction`: centro 512 y zona muerta 100 (400 / 4) para conservar el mismo voltaje.

### 4. Muestreo cada 50 ms

`htim3.Init.Period = 50 - 1;` en `init_timer3`. Llegan **20 líneas por segundo**.

### 5. 9600 baudios

43 caracteres × 10 bits / 9600 = **44,8 ms**. Sí sale antes de la siguiente muestra (100 ms), pero la FSM queda bloqueada 45 ms dentro de `HAL_UART_Transmit`: el LED puede cambiar con hasta 45 ms de retraso. El timeout de 100 ms todavía alcanza, pero ya con poco margen.

### 6. ¿Por qué START_ADC no espera?

Por la regla de no bloqueo: el estado da la orden y vuelve a IDLE, y el resultado llega como otro evento (`EV_ADC_DONE`). Con `HAL_ADC_PollForConversion` el `while(1)` se queda parado esperando. Aquí la secuencia dura 123 µs y no se notaría, pero si el ADC nunca terminara (por ejemplo, porque no se arrancó) la FSM quedaría detenida hasta que venza el timeout, y mientras tanto el LED no parpadea ni se envía nada.

### 7. ADC_EOC_SEQ_CONV

Solo hay **una** interrupción, al final de la secuencia, y en ese momento `DR` tiene el valor de **Y**. El callback lo guarda en `adc_raw[0]`, `adc_index` queda en 1 y `adc_done_flag` nunca se levanta. Resultado: **no sale ninguna línea por UART**; el LED sigue parpadeando. (Además la HAL apaga `EOCIE` porque `EOCS = 0`; el siguiente `HAL_ADC_Start_IT` lo vuelve a encender.)

### 8. Diagonales

Una solución: decidir cada eje por separado y combinar.

```
typedef enum { DIR_CENTRO, DIR_ARRIBA, DIR_ABAJO, DIR_IZQUIERDA, DIR_DERECHA,
               DIR_ARRIBA_DERECHA, DIR_ARRIBA_IZQUIERDA, DIR_ABAJO_DERECHA, DIR_ABAJO_IZQUIERDA } Dir_t;

Dir_t get_direction(uint16_t x, uint16_t y){
    int32_t dx = (int32_t) x - 2048;
    int32_t dy = (int32_t) y - 2048;
    int8_t hx = 0; //-1 izquierda, 0 centro, 1 derecha
    int8_t hy = 0; //-1 arriba, 0 centro, 1 abajo

    if (dx > 400) {
        hx = 1;
    }
    else if (dx < -400) {
        hx = -1;
    }

    if (dy > 400) {
        hy = 1;
    }
    else if (dy < -400) {
        hy = -1;
    }

    if ((hx == 0) && (hy == 0)) {
        return DIR_CENTRO;
    }
    else if (hx == 0) { //Solo se movió Y
        if (hy > 0) {
            return DIR_ABAJO;
        }
        else {
            return DIR_ARRIBA;
        }
    }
    else if (hy == 0) { //Solo se movió X
        if (hx > 0) {
            return DIR_DERECHA;
        }
        else {
            return DIR_IZQUIERDA;
        }
    }
    else if (hy > 0) { //Diagonal hacia abajo
        if (hx > 0) {
            return DIR_ABAJO_DERECHA;
        }
        else {
            return DIR_ABAJO_IZQUIERDA;
        }
    }
    else { //Diagonal hacia arriba
        if (hx > 0) {
            return DIR_ARRIBA_DERECHA;
        }
        else {
            return DIR_ARRIBA_IZQUIERDA;
        }
    }
}
```

Hay que agregar los cuatro nombres a `dir_names[]` en el mismo orden. «ARRIBA_IZQUIERDA» tiene 16 letras: la línea más larga pasa a 54 caracteres (55 con el `'\0'`) y todavía cabe en `line[64]`: con `sprintf` hay que hacer esta cuenta.

### 9. Botón SW por EXTI

Ejemplo con SW en **PB5** (pull-up, flanco de bajada):

```
//init_GPIO
__HAL_RCC_GPIOB_CLK_ENABLE();
gpio.Pin = GPIO_PIN_5;
gpio.Mode = GPIO_MODE_IT_FALLING;
gpio.Pull = GPIO_PULLUP;
HAL_GPIO_Init(GPIOB, &gpio);
HAL_NVIC_SetPriority(EXTI9_5_IRQn, 4, 0);
HAL_NVIC_EnableIRQ(EXTI9_5_IRQn);

//vector y callback
void EXTI9_5_IRQHandler(void){
    HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_5);
}

void HAL_GPIO_EXTI_Callback(uint16_t pin){
    if (pin == GPIO_PIN_5) {
        button_flag = 1;
    }
}
```

En la FSM: evento `EV_BUTTON` en `get_next_event` y estado `STATE_SEND_BUTTON`, que hace `HAL_UART_Transmit(&huart2, (uint8_t *) "BOTON\r\n", 7, 100)` y vuelve a IDLE. No hace falta otro driver: `HAL_GPIO_EXTI_IRQHandler` está en `stm32f4xx_hal_gpio.c`. Vigilar el rebote: puede llegar más de un `BOTON` por pulsación.

### 10. Formato CSV

`sprintf(line, "%u,%u\r\n", (unsigned) adc_raw[0], (unsigned) adc_raw[1]);`\
Sirve cualquier graficador serial a 115200 baudios (por ejemplo, una extensión de Serial Plotter en VS Code o el del IDE de Arduino).

## Especificaciones usadas en el taller

Fuentes: [datasheet STM32F411xC/xE (DS10314)](https://www.st.com/resource/en/datasheet/stm32f411re.pdf), [manual de referencia RM0383](https://www.st.com/resource/en/reference_manual/rm0383-stm32f411xce-advanced-armbased-32bit-mcus-stmicroelectronics.pdf) y [manual de la NUCLEO-64 (UM1724)](https://www.st.com/resource/en/user_manual/um1724-stm32-nucleo64-boards-mb1136-stmicroelectronics.pdf).

| Parámetro | Valor del fabricante | En este taller |
| --- | --- | --- |
| Tipo de ADC | Aproximaciones sucesivas (SAR); un solo ADC (ADC1) con 16 canales externos | Canales 0 (PA0) y 1 (PA1) |
| Resolución | 12, 10, 8 o 6 bits configurable | 12 bits: 0 a 4095 |
| Tiempo de conversión | Tconv = muestreo + 12 ciclos con 12 bits (10, 8 o 6 ciclos con menos bits) | 480 + 12 = 492 ciclos = 61,5 µs |
| Tiempos de muestreo | 3, 15, 28, 56, 84, 112, 144 o 480 ciclos | 480 ciclos (60 µs), el máximo: deja tiempo al callback y evita el overrun |
| Reloj del ADC | fADC hasta 36 MHz (VDDA 2,4–3,6 V); preescaler de PCLK2 de ÷2, ÷4, ÷6 o ÷8 | 16 MHz ÷ 2 = 8 MHz |
| Referencia | VREF+; en el encapsulado LQFP64 de la NUCLEO está unida a VDDA | 3,3 V → LSB = 0,806 mV |
| Rango de entrada | VSSA a VREF+ | Joystick a 3V3, nunca a 5 V |
| Modo scan | Grupo regular de hasta 16 conversiones (`SQR1.L` = número − 1) | L = 1 → 2 conversiones |
| Bandera EOC | `CR2.EOCS` = 0: al final de la secuencia; = 1: al final de cada conversión | EOCS = 1 (`ADC_EOC_SINGLE_CONV`) |
| USART2 | En APB1; PA2 = TX y PA3 = RX con AF7 | 115200 baudios, 8N1, sobremuestreo ×16 |
| Puerto virtual del ST-Link | En la NUCLEO-F411RE, PA2/PA3 van al ST-LINK por defecto (puentes SB13/SB14) | Se ve en el PC sin cables extra |
| Joystick (módulo típico KY-023) | Dos potenciómetros de unos 10 kΩ y un pulsador | Solo los ejes |

Las cifras de tiempo derivadas (61,5 µs por canal, 3,7 ms por línea) salen de esta configuración. Si en clase se cambia el reloj, el preescaler del ADC o los baudios, hay que recalcularlas.