# Guía Gráfica de Sustentación — Parcial Taller V (STM32F411RE)

> [!IMPORTANT]
> **Regla de oro de la sustentación (40–50 % de la nota):** Eres responsable de **cada cable** conectado a la Nucleo y de **cada sentencia** del código. Todos los enlaces de esta guía apuntan directo a tu proyecto en [Parcial/Parcial](file:///home/soquendo/github/stm32-course-soquendo/Parcial/Parcial).

---

## 1. Arquitectura General por Capas y Prioridades NVIC

Las llamadas siempre bajan de capa (`app.c` → `commands.c` → drivers → HAL → hardware). Los eventos del hardware suben únicamente por **dos puertas de nombre fijo**: la tabla de vectores (`*_IRQHandler`) y los *callbacks* de HAL (`HAL_*_Callback`).

```mermaid
flowchart TB
    MAIN["main.c: HAL_Init -> SystemClock_Config -> heartbeat_init -> app_init -> app_loop"]
    APP["app.c: Transporte UART DMA + Linea + FSM ADC + Boton EXTI + Joystick 50 ms + LCD 150 ms"]
    PARSER["cmd_parser.c: Tokenizacion in-place sin malloc -> cmd_t"]
    CMDS["commands.c: Validacion de subcomandos/rangos y texto reply"]

    subgraph DRIVERS["Capa de Drivers de Hardware en Core/common/"]
        SYS["system.c: Relojes 100 MHz + MCO1 PA8 + Error_Handler"]
        HB["heartbeat.c: TIM2 + LED PH1 cada 250 ms"]
        I2C["i2c.c: Bus I2C1 PB8/PB9 100 kHz Open-Drain"]
        RTC["rtc.c: Tiny RTC DS1307 0x68 BCD"]
        LCD["lcd.c: LCD 20x4 PCF8574 4-bit + CGRAM 0..7"]
        ADC["adc.c: ADC1 12-bit + TIM3 TRGO + DMA2 Stream0"]
        SRV["servo.c: TIM4_CH1 PB6 PWM 50 Hz 500..2500 us"]
    end

    MAIN --> SYS
    MAIN --> HB
    MAIN --> APP
    APP --> PARSER
    APP --> CMDS
    CMDS --> HB
    CMDS --> SYS
    CMDS --> RTC
    CMDS --> ADC
    CMDS --> SRV
    CMDS --> LCD
    RTC --> I2C
    LCD --> I2C
```

### Jerarquía de interrupciones (NVIC) — menor número = mayor urgencia

| Prioridad NVIC | Interrupciones | Por qué tiene esa prioridad |
| :---: | :--- | :--- |
| **0** (más alta) | `SysTick_Handler` (1 ms) | Base de tiempo global de `HAL_GetTick()` y timeouts |
| **2** | `USART2_IRQn`, `DMA1_Stream5_IRQn`, `DMA1_Stream6_IRQn`, `DMA2_Stream0_IRQn` | Evita *overrun* en bytes seriales y muestras ADC a 40 kHz |
| **3** | `TIM2_IRQn` (blinky `PH1`), `EXTI9_5_IRQn` (botón `PB5`) | Retrasar unos µs un LED o un botón es imperceptible |
| **4** (más baja) | `I2C1_EV_IRQn`, `I2C1_ER_IRQn` | Bus lento (100 kHz); actualmente RTC y LCD corren por polling en `app_loop()` |

---

## 2. Árbol de Relojes a 100 MHz, Blinky y MCO1 (Puntos 1 y 2)

Configurado en [system.c](file:///home/soquendo/github/stm32-course-soquendo/Parcial/Parcial/Core/common/system.c) y [heartbeat.c](file:///home/soquendo/github/stm32-course-soquendo/Parcial/Parcial/Core/common/heartbeat.c).

```mermaid
flowchart LR
    HSI["HSI interno 16 MHz"] --> PLLM["PLLM /8 -> 2 MHz VCO in"]
    PLLM --> PLLN["PLLN x100 -> 200 MHz VCO"]
    PLLN --> PLLP["PLLP /2 -> PLLCLK 100 MHz"]
    LSE["LSE cristal externo 32.768 kHz"] --> MCO_MUX["Mux MCO1 + PRE /1..5 -> PA8 AF0"]
    HSI --> MCO_MUX
    PLLP --> MCO_MUX

    PLLP --> SYSCLK["SYSCLK / HCLK = 100 MHz + Flash 3 Wait States"]
    SYSCLK --> APB1["APB1 /2 -> PCLK1 = 50 MHz max"]
    SYSCLK --> APB2["APB2 /1 -> PCLK2 = 100 MHz max"]

    APB1 --> APB1_PER["USART2 115200 bps + I2C1 100 kHz"]
    APB1 --> TIM_X2["Multiplicador x2 -> Timers APB1 = 100 MHz"]
    TIM_X2 --> TIM2["TIM2 Blinky: PSC=9999 -> 10 kHz, ARR=2499 -> 250 ms PH1"]
    TIM_X2 --> TIM3["TIM3 ADC TRGO: PSC=0, ARR=4999 -> 20 kHz + monitor PC9"]
    TIM_X2 --> TIM4["TIM4 Servo: PSC=99 -> 1 MHz, ARR=19999 -> 50 Hz PB6"]
    APB2 --> ADCCLK["ADC1 Prescaler /4 -> ADCCLK = 25 MHz max 36 MHz"]
```

> [!TIP]
> **Fórmulas clave para recitar en la sustentación:**
> - **PLL:** $(16\text{ MHz} / 8) \times 100 / 2 = \mathbf{100\text{ MHz}}$ (`FLASH_LATENCY_3` obligatorio entre 90 y 100 MHz a 3.3 V).
> - **MCO1 en `PA8` (`AF0`, `VERY_HIGH`):** al arrancar mide `PLL / 5 = 20 MHz`. Con `MCO SOURCE HSI` + `MCO PRE 1` mide `16 MHz`. Con `MCO SOURCE LSE` + `MCO PRE 1` mide `32.768 kHz`.
> - **Blinky (`PH1`, `TIM2`):** `TIM2` recibe `2 × PCLK1 = 100 MHz`. `PSC = 9999` → tick de `0.1 ms`; `ARR = 2499` → **toggle cada 250 ms** (ciclo completo = `500 ms` = `2 Hz`). Con `ARPE` activo, cambiar `ARR` por `blinky <50..5000>` nunca desborda `CNT`.
> - **Regla del Heartbeat:** si `PH1` se congela, la CPU entró en `Error_Handler()` (`__disable_irq()` + `while(1)`). Si sigue parpadeando pero no responde la consola, la CPU está viva y el problema es UART.

---

## 3. Transporte UART + DMA Ping-Pong y Parser (Punto 3)

Implementado en [app.c](file:///home/soquendo/github/stm32-course-soquendo/Parcial/Parcial/Core/app_examen/app.c), [cmd_parser.c](file:///home/soquendo/github/stm32-course-soquendo/Parcial/Parcial/Core/common/cmd_parser.c) y [commands.c](file:///home/soquendo/github/stm32-course-soquendo/Parcial/Parcial/Core/common/commands.c).

```mermaid
sequenceDiagram
    participant PC as Terminal PC (115200 8N1)
    participant DMA_RX as DMA1_Stream5 Ch4 (RX)
    participant ISR as RxEventCallback / TxCplt
    participant LOOP as app_loop + line_add_byte
    participant PARSE as cmd_parse + commands_execute
    participant DMA_TX as DMA1_Stream6 Ch4 (TX)

    PC->>DMA_RX: Envia bytes por PA3 (ej. "MCO PRE 4\r\n")
    DMA_RX->>ISR: Evento IDLE o bloque lleno (32 B) [HT desactivada]
    ISR->>ISR: rx_block[A].ready = true; cambia DMA a rx_block[B]
    LOOP->>LOOP: Lee rx_block[A], hace eco y reconstruye line[64]
    LOOP->>LOOP: __disable_irq -> ready=false, lee rx_paused -> __enable_irq
    LOOP->>PARSE: Al llegar \r o \n -> cmd_parse in-place ("MCO\0PRE\04\0")
    PARSE-->>LOOP: Ejecuta cmd_mco() y escribe respuesta en reply[]
    LOOP->>LOOP: uart2_send_text() copia reply en tx_fill[1536]
    LOOP->>DMA_TX: uart2_flush() copia tx_fill -> tx_dma_buf y lanza DMA TX
    DMA_TX->>PC: Transmite respuesta por PA2 sin bloquear la CPU
    DMA_TX->>ISR: TxCpltCallback -> tx_busy = false
```

### Por qué cada pieza existe (preguntas fijas de la guía)
1. **Doble buffer RX (`rx_block[0]` y `rx_block[1]`, 32 B):** `ready = false` pertenece al DMA, `ready = true` a `app_loop()`. Si ambos se llenan, pausa RX (`rx_paused = true`) y reporta pérdida en vez de corromper datos silenciosamente.
2. **Sección crítica (`__disable_irq()` / `__enable_irq()`):** devuelve `ready = false` y lee `rx_paused` de forma atómica para que la ISR no pause RX justo en medio y deje la consola muda para siempre.
3. **Doble buffer TX (`tx_fill` + `tx_dma_buf`, 1536 B):** `uart2_send_text()` retorna al instante; `tx_dma_buf` es `static` y congelado para que el DMA lo lea (~87 µs/byte) mientras `app_loop()` sigue acumulando texto nuevo en `tx_fill`.
4. **Parser *in-place*:** reemplaza separadores (`' '`, `'\t'`, `'\r'`, `'\n'`) por `'\0'` dentro de `line[]` sin usar `malloc`, y busca `words[0]` en `cmd_table[]`.

---

## 4. ADC1 (12 bits) + TIM3 TRGO + DMA2 + FSM (Punto 5)

Implementado en [adc.c](file:///home/soquendo/github/stm32-course-soquendo/Parcial/Parcial/Core/common/adc.c) y la FSM de [app.c](file:///home/soquendo/github/stm32-course-soquendo/Parcial/Parcial/Core/app_examen/app.c#L211-L320).

### Cadena hardware sin interrupción del timer
```mermaid
flowchart LR
    TIM3["TIM3 APB1=100 MHz, PSC=0, ARR=4999 (20 kHz, sin IRQ)"] -->|TRGO interno MMS=UPDATE| ADC1["ADC1 12-bit Scan: Rank1=PA0 X, Rank2=PA1 Y (EXTEN+EXTSEL)"]
    TIM3 -->|TIM3_CH4 PWM 50%| PC9["PC9: pin monitor de frecuencia en osciloscopio"]
    ADC1 -->|Peticion DMA DDS=1| DMA2["DMA2_Stream0 Ch0: 1024 halfwords uint16_t"]
    DMA2 -->|Fin transferencia IRQ prio 2| BUF["adc_dma_buf: X0,Y0,X1,Y1..."]
    BUF -->|FSM APP_STATE_ADC_PROCESS| SEP["adc_x[512] y adc_y[512]"]
```

### Máquina de Estados Finitos (FSM) no bloqueante en `app.c`
```mermaid
stateDiagram-v2
    [*] --> APP_STATE_IDLE
    APP_STATE_IDLE --> APP_STATE_ADC_CAPTURE : Comando ADC CAPTURE
    APP_STATE_IDLE --> APP_STATE_ADC_SEND : Comando ADC SEND (si captura lista)
    APP_STATE_ADC_CAPTURE --> APP_STATE_ADC_PROCESS : DMA2 termina (APP_EVENT_ADC_DONE)
    APP_STATE_ADC_CAPTURE --> APP_STATE_ERROR : Falla adc_start_capture()
    APP_STATE_ADC_PROCESS --> APP_STATE_IDLE : adc_process_capture() separa X/Y
    APP_STATE_ADC_SEND --> APP_STATE_ADC_SEND : APP_EVENT_TX_READY -> envia lote de 8 filas CSV
    APP_STATE_ADC_SEND --> APP_STATE_IDLE : 512 filas enviadas y TX libre
    APP_STATE_ADC_SEND --> APP_STATE_ERROR : Falla lectura muestra
    APP_STATE_ERROR --> APP_STATE_IDLE : Reporta error UART y limpia estado
```

> [!CAUTION]
> **Protección obligatoria con el generador de señales (800 Hz – 3000 Hz):**
> 1. Verificar **primero en el osciloscopio**: **offset DC = 1.65 V**, amplitud **≤ 2.4 Vpp** (la señal queda en `0.45 V..2.85 V`, nunca negativa ni mayor a `3.3 V`).
> 2. Conectar **resistencia de 1 kΩ en serie** entre el generador y `PA0`/`PA1` (limita la corriente en los diodos de protección internos a `< 5 mA` ante cualquier descuido, sin distorsionar la lectura porque `1 kΩ × 4 pF` es ~nanosegundos).
> 3. Unir **GND del generador con GND de la Nucleo**.
> 4. **Nyquist:** para 3000 Hz se requiere > 6 kHz; con `ADC RATE` entre **10 y 40 kHz** (default 20 kHz) la onda se reconstruye con sobra. Cada par X+Y tarda solo `~2.16 µs` (`ADCCLK = 25 MHz`, `15+12` ciclos/canal).

---

## 5. Bus Compartido I2C1 (RTC DS1307 + LCD 2004A) y Servo SG90 (Puntos 4, 7 y 8)

```mermaid
flowchart LR
    MCU["STM32F411RE: I2C1 100 kHz, 7-bit, PB8=SCL PB9=SDA AF4 Open-Drain"]
    PU["Pull-ups externos a 3.3 V"]
    DS["Tiny RTC DS1307 addr 0x68 (0xD0 HAL): 7 regs BCD 0x00..0x06 + bit CH"]
    LCD["LCD 2004A + PCF8574 addr 0x20..0x27 / 0x38..0x3F: 4-bit + CGRAM 0..7"]

    MCU --- PU
    PU --- DS
    PU --- LCD
```

### Puntos clave del RTC DS1307 ([rtc.c](file:///home/soquendo/github/stm32-course-soquendo/Parcial/Parcial/Core/common/rtc.c))
* **100 kHz obligatorio:** ni el DS1307 ni el PCF8574 soportan 400 kHz.
* **Bit `CH` (bit 7 de `0x00`):** si es `1`, el reloj está congelado; `rtc_init()` lo borra (`& 0x7F`) para arrancar el oscilador de 32.768 kHz.
* **Lectura en ráfaga de 7 bytes (`0x00..0x06`):** evita inconsistencias si cambia de segundo/minuto a mitad de lectura.
* **BCD (`dec_to_bcd` / `bcd_to_dec`):** `45` decimal = `0x45` (decenas en nibble alto, unidades en nibble bajo).
* **Validación de calendario:** comprueba días por mes (incluye 29 de febrero en bisiestos `year % 4 == 0`), calcula el día de semana (`1..7`) con Sakamoto y convierte 12 h → 24 h si el chip venía en 12 h.

### Las 3 vistas de la LCD 20×4 ([lcd.c](file:///home/soquendo/github/stm32-course-soquendo/Parcial/Parcial/Core/common/lcd.c)) — rotables por UART o botón `PB5` (`EXTI`, debounce 200 ms)

```text
   VISTA 1: LCD VIEW RTC          VISTA 2: LCD VIEW JOYSTICK         VISTA 3: LCD VIEW SERVO
+----------------------+      +----------------------+            +----------------------+
|RELOJ / RTC           |      |X            ┌─────┐  |            |CONTROL DE SERVO      |
|Hora 14:35:08         |      |[----|████]  │     │  |            |Angulo:  90 grados    |
|Fecha 07/12/2026      |      |Y            │  ▪  │  |            |Control: Terminal     |
|SW: cambiar vista     |      |[--██|----]  └─────┘  |            |SW: cambiar vista     |
+----------------------+      +----------------------+            +----------------------+
```

* **Vista Joystick:** usa los **8 espacios de CGRAM** (`0..6` bordes continuos de 1 px cargados una vez en `lcd_init()`, y `7` celda dinámica que combina el borde + el punto `2×2`), logrando un cuadrado físico ~1:1 (`21.3 × 20.8 mm`) sobre las 4 filas completas (22 × 26 posiciones) y barras centradas `[----|----]` con zona muerta `±400`.
* **Escritura rápida:** `lcd_write_row_data()` envía los 20 caracteres en una sola ráfaga I2C de 80 bytes (4 bytes PCF8574 por carácter: nibble alto E=1/E=0, nibble bajo E=1/E=0) a direcciones DDRAM `0x00, 0x40, 0x14, 0x54`.

### Servomotor SG90 en `PB6` ([servo.c](file:///home/soquendo/github/stm32-course-soquendo/Parcial/Parcial/Core/common/servo.c))
* `TIM4_CH1` (`AF2`) a **50 Hz** (`PSC = 99` → 1 µs/tick, `ARR = 19999` → 20 ms).
* Pulso ajustado para **SG90 180°**: `500 µs` (`0°`, 2.5 %) → `1500 µs` (`90°`, 7.5 %) → `2500 µs` (`180°`, 12.5 %).
* Con `SERVO JOYSTICK ON`, `joystick_sample_update()` (cada 50 ms) aplica zona muerta `±400` en X y mapea `0..4095 → 0..180°`. **Alimentar el servo con 5 V externos y GND común** (nunca desde 3.3 V de la Nucleo).

---

## 6. Mapa Consolidado de Cables y los 18 Comandos UART

### Cableado físico (NUCLEO-F411RE)

| Pin Nucleo | Función | Conectado a | Nota crítica |
| :--- | :--- | :--- | :--- |
| **`PH1`** | `GPIO_OUTPUT_PP` | LED de estado + resistencia | Heartbeat `TIM2` cada 250 ms |
| **`PA8`** | `AF0_MCO` (`MCO1`) | Punta osciloscopio | Arranca en `PLL / 5 = 20 MHz` |
| **`PA2` / `PA3`** | `AF7_USART2` (TX/RX) | ST-LINK integrado (PC) | `115200 8N1`, DMA1 Streams 5 y 6 |
| **`PA0` / `PA1`** | `GPIO_MODE_ANALOG` | Joystick X/Y o Generador (+ `1 kΩ`) | Estrictamente `0..3.3 V`, `NOPULL` |
| **`PC9`** | `AF2_TIM3` (`CH4`) | Punta osciloscopio (opcional) | PWM 50 % a la frecuencia de muestreo ADC |
| **`PB5`** | `EXTI5` (`IT_FALLING`) | Botón `SW` del joystick → GND | `GPIO_PULLUP` interno + debounce 200 ms |
| **`PB6`** | `AF2_TIM4` (`CH1`) | Señal naranja/amarilla del SG90 | Servo alimentado a **5 V externos + GND común** |
| **`PB8` / `PB9`** | `AF4_I2C1` (SCL/SDA) | DS1307 y PCF8574 en paralelo | `AF_OD`, `NOPULL`, 100 kHz, pull-ups externos |

### Lista completa de tus 18 comandos (rúbrica exige mínimo 10)

| Categoría | Comandos |
| :--- | :--- |
| **Sistema / Blinky** | `help` · `blinky <50..5000>` |
| **MCO1 (3)** | `MCO STATUS` · `MCO SOURCE <HSI\|LSE\|PLL>` · `MCO PRE <1..5>` |
| **RTC DS1307 (4)** | `RTC SET DATE DD/MM/AA` · `RTC SET TIME HH:MM:SS` · `RTC GET DATE` · `RTC GET TIME` |
| **ADC + DMA (4)** | `ADC CAPTURE` · `ADC SEND` · `ADC STATUS` · `ADC RATE <10..40>` |
| **Servomotor (2)** | `SERVO SET <0..180>` · `SERVO JOYSTICK ON\|OFF` |
| **LCD 20×4 (3)** | `LCD VIEW RTC` · `LCD VIEW JOYSTICK` · `LCD VIEW SERVO` |

---

## 7. Top 10 Preguntas Rápidas de Sustentación (repaso en 2 minutos)

1. **¿Por qué `TIM2`, `TIM3` y `TIM4` corren a 100 MHz si están en APB1 (50 MHz)?**
   En STM32F4, cuando el prescaler de APB1 es distinto de `/1` (aquí es `/2`), el reloj de los timers en APB1 se multiplica automáticamente por 2 (`2 × 50 MHz = 100 MHz`).
2. **¿Por qué `FLASH_LATENCY_3` en `SystemClock_Config()`?**
   A 3.3 V y 90–100 MHz la Flash requiere 3 ciclos de espera (*wait states*) por lectura; sin ellos la CPU lee instrucciones corruptas y cae en *HardFault*.
3. **¿Por qué desactivas `DMA_IT_HT` en la recepción UART?**
   Para procesar el bloque solo al ocurrir **IDLE** (fin de ráfaga) o **TC** (32 bytes llenos), no a mitad del buffer (16 bytes).
4. **¿Qué evita la sección crítica `__disable_irq()`/`__enable_irq()` en `app_loop()`?**
   Evita una condición de carrera entre poner `rx_block[i].ready = false` y leer `rx_paused`, que podría dejar el DMA RX pausado para siempre.
5. **¿Por qué `tx_dma_buf` y `rx_block` deben ser `static`?**
   Porque el DMA lee/escribe esas direcciones en segundo plano después de que la función retorna; si estuvieran en el *stack* se corromperían.
6. **¿Cómo aseguras que el ADC dispare por hardware y NO por interrupción de `TIM3`?**
   `TIM3` no tiene IRQ habilitada; emite `TIM_TRGO_UPDATE` y `ADC1` configura `EXTEN` (`RISING`) y `EXTSEL` (`T3_TRGO`) en `ADC_CR2`.
7. **¿Por qué los arreglos del ADC son `uint16_t[512]` y no `uint8_t` ni `float`?**
   Cada conversión de 12 bits (`0..4095`) necesita 12 bits → el tipo entero mínimo exacto es `uint16_t` (halfword de 16 bits, igual que el alineamiento del DMA2).
8. **¿Por qué I2C1 usa `GPIO_MODE_AF_OD`, `GPIO_NOPULL` y 100 kHz?**
   *Open-drain* evita cortocircuitos en bus compartido; `NOPULL` deja el trabajo a los pull-ups externos (~4.7 kΩ vs ~40 kΩ internos); 100 kHz es el máximo del DS1307 y del PCF8574.
9. **¿Por qué `rtc_get_datetime()` lee los 7 registros en una sola transacción I2C?**
   Para obtener una instantánea coherente y evitar leer un segundo/minuto desfasado si cambia justo en medio de varias lecturas sueltas.
10. **¿Por qué el servo usa `500..2500 µs` en vez de `1000..2000 µs`, y por qué NO hace I2C dentro de `HAL_GPIO_EXTI_Callback()`?**
    El SG90 requiere `0.5..2.5 ms` para recorrer sus 180° completos (`1..2 ms` solo da ~90°). Y en la ISR del botón `PB5` jamás se hace I2C bloqueante (tardaría milisegundos y bloquearía otras IRQ); solo se levanta `lcd_view_change_pending = true` y `app_loop()` cambia la vista.
