# Notas de Estudio para la Sustentación — Sintetizador STM32F411

Cuaderno vivo donde vamos registrando cada tema repasado, dudas resueltas y respuestas clave para defender el proyecto con seguridad.

---

## 0. Visión General (Apertura de 2 minutos)

* **Qué es:** Sintetizador sustractivo polifónico + caja de ritmos en tiempo real sobre **STM32F411RE** (`Breadboard_NucleoSTM_v3_rev2`), programado en **C con CMake + STM32 HAL configurado a mano** (sin CubeMX), modular, no bloqueante y dirigido por **FSM**.
* **Arquitectura en dos mundos:**
  1. **Tiempo Real Estricto (ISR `DMA1_Stream4`, Prioridad NVIC `1`):** cada ~2.9 ms (`344.6 Hz`) el DMA circular de `I2S2` dispara `HalfCplt` / `TxCplt`, y la CPU llena la mitad inactiva de `audio_buf[512]` ejecutando `synth_render()` + `drums_mix_add()`. Preempta todo lo demás → cero cortes de audio.
  2. **Cooperativo No Bloqueante (`main()` → `while(1)` → `app_loop()`):** cero `HAL_Delay()`. En cada vuelta atiende UART DMA ping-pong (Prio 2), escaneo de 12 botones + 3 encoders HW cada 5 ms, la FSM de 3 estados (`SYNTH_TIMBRE` ↔ `SYNTH_ENV` ↔ `DRUMS`) y refresco incremental de la OLED SH1106 (Prio 4, 1 página cada 10 ms ≈ 12 FPS). En paralelo, `TIM2` (Prio 3) conmuta el LED heartbeat en `PH1` cada 250 ms.

### Jerarquía de Prioridades NVIC

| Prioridad NVIC | Periférico / ISR | Por qué tiene esa prioridad |
| :---: | :--- | :--- |
| **1** (máxima) | `DMA1_Stream4` (`SPI2_TX` / Audio I2S2) | Audio continuo en tiempo real; nunca puede retrasarse o se oyen clics/cortes. |
| **2** | `USART2`, `DMA1_Stream5` (RX), `DMA1_Stream6` (TX) | Evita perder caracteres (*overrun*) en la consola serial a 115200 baudios. |
| **3** | `TIM2` (Heartbeat `PH1`) | Indicador visual de salud del sistema cada 250 ms; se congela si ocurre `Error_Handler()`. |
| **4** (mínima) | `I2C1_EV`, `I2C1_ER` (OLED SH1106) | Interfaz visual (~12 FPS); puede esperar sin que el usuario lo note. |

### Mapa Rápido de Módulos

| Archivo | Qué hace |
| :--- | :--- |
| `Core/Src/main.c` | Arranque fijo: `HAL_Init` → `SystemClock_Config` → `heartbeat_init` → `app_init` → `while(1) app_loop()`. |
| `Core/common/system.c` | PLL principal a **100 MHz** (desde `HSI 16 MHz`) + **`PLLI2S` a 135.5 MHz** + `Error_Handler()`. |
| `Core/common/heartbeat.c` | LED `PH1` con **`TIM2`** cada 250 ms (deja `TIM1`, `TIM3`, `TIM4` libres para los 3 encoders). |
| `Core/common/audio.c` | `I2S2` (`PB12/PB13/PB15`, `AF05`) + `DMA1_Stream4` circular ping-pong sobre `audio_buf[512]`. |
| `Core/common/synth.c` | 6 voces DDS (4 ondas) + envolvente AR por voz + filtro pasabajos SVF (2× oversampling). |
| `Core/common/drums.c` | 8 pads sintetizados en tiempo real + 3 kits (`ELEC`/`ACOU`/`LOFI`) + 4 ritmos de 16 pasos. |
| `Core/common/controls.c` | 12 botones (`GPIO_PULLUP`, debounce 15 ms cada 5 ms) + 3 encoders HW (`TIM3`, `TIM4`, `TIM1`) + `SW`. |
| `Core/common/i2c.c` / `oled.c` | `I2C1` 400 kHz (`PB8`/`PB9`, Open-Drain) + driver SH1106 (offset `col=2`, 1 página/turno). |
| `Core/common/cmd_parser.c` / `commands.c` | Tokenizador *in-place* (cero `malloc`) y comandos UART desacoplados del hardware serial. |
| `Core/app_synth/app.c` | Orquestador: transporte UART DMA ping-pong, teclado anti-notas pegadas, FSM de 3 estados y OLED. |

---

## Etapa 1 — Relojes, Heartbeat y Consola UART DMA *(Pendiente de repasar)*

*(Se completará al repasar Etapa 1).*

---

## Etapa 2 — Protocolo I2S + MAX98357A + DMA Circular *(En repaso)*

### Conceptos repasados
* **Síncrono y de flujo continuo:** a diferencia de UART o I2C, I2S transmite un chorro ininterrumpido de muestras PCM a ritmo fijo para reconstruir la onda sonora.
* **Formato de muestras:** enteros con signo de 16 bits (`int16_t`: `-32768` a `+32767`), donde `0` es silencio (cono del parlante en reposo).
* **Las 3 señales físicas (`I2S2` en `AF05`):**
  * **`LRC` (*Left/Right Clock*) = `WS` (*Word Select*) en `PB12`:** selecciona el canal (`0` = Izquierdo L, `1` = Derecho R). Un ciclo completo (L + R) dura 1 periodo de muestreo → su frecuencia es exactamente **$f_s = 44\,100\text{ Hz}$** (44.1 kHz).
  * **`BCLK` (*Bit Clock*) = `CK` en `PB13`:** reloj de cada bit individual. Como cada muestra tiene 16 bits L + 16 bits R = **32 bits/frame**, su frecuencia es:
    $$f_{\text{BCLK}} = 44\,100 \times 32 = \mathbf{1.4112\text{ MHz}}$$
  * **`DIN` = `SD` (*Serial Data*) en `PB15`:** transmite los bits de cada muestra (MSB primero).
* **¿Por qué mandamos L y R iguales si el MAX98357A es mono?**
  1. El protocolo I2S siempre es estéreo por norma: el periférico `I2S2` siempre alterna L y R y siempre pide ambas palabras al DMA.
  2. El MAX98357A recibe L y R, y según el pin `SD` elige L, R o `(L+R)/2`. Duplicar la misma muestra en L y R (`dst[2*i] = sample; dst[2*i+1] = sample;`) asegura **100 % de volumen** independientemente del modo de `SD`. *(En nuestro montaje, `SD` va conectado a `3.3V` para sacarlo de Shutdown).*
* **¿Por qué los datos en `SD` arrancan desplazados 1 ciclo de `BCLK` respecto a `WS`? (Estándar I2S Philips)**
  1. **Margen de hardware:** al cambiar `WS`, el receptor necesita 1 ciclo de reloj para guardar (*latchear*) la palabra del canal anterior que acaba de terminar antes de empezar a capturar el MSB de la nueva muestra.
  2. **Compatibilidad entre resoluciones (16 vs 24 bits):** alinear el MSB siempre a `WS + 1 ciclo` permite que transmisor y receptor de distinta profundidad de bits se entiendan automáticamente tomando los bits más significativos.

### Preguntas de práctica abiertas (Etapa 2)
1. ¿Por qué configuramos un `PLLI2S` aparte (`135.5 MHz`) si ya tenemos el PLL principal a `100 MHz`?
2. ¿Por qué el DMA de I2S (`DMA1_Stream4`, Canal 0) va en modo `DMA_CIRCULAR` con `HalfCplt` y `TxCplt`, y por qué tiene prioridad NVIC `1`?

---

## Etapa 3 — Motor `SYNTH` (DDS, Polifonía, Envolvente AR, Filtro SVF) *(Pendiente de repasar)*

*(Se completará al repasar Etapa 3).*

---

## Etapa 4 — Entradas Físicas (12 Botones y 3 Encoders Hardware) *(Pendiente de repasar)*

*(Se completará al repasar Etapa 4).*

---

## Etapa 5 — Bus `I2C1` y Pantalla OLED SH1106 *(Pendiente de repasar)*

*(Se completará al repasar Etapa 5).*

---

## Etapa 6 — Modo `DRUMS`, FSM Completa y Concurrencia *(Pendiente de repasar)*

*(Se completará al repasar Etapa 6).*
