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

## Etapa 1 — Relojes, Heartbeat y Consola UART DMA *(Repasada)*

### Reloj del sistema (`Core/common/system.c`)
* **Fuente única `HSI = 16 MHz`:** no se habilita `HSE` para dejar `PH1` libre (LED heartbeat) ni `MCO1` para dejar `PA8` libre (Encoder 3 / `TIM1_CH1`).
* **Requisitos obligatorios para 100 MHz en STM32F411:**
  * `PWR_REGULATOR_VOLTAGE_SCALE1` (escala de voltaje 1, obligatoria entre 84 y 100 MHz).
  * `FLASH_LATENCY_3` (3 *wait states* porque la Flash es más lenta que la CPU a 100 MHz y 3.3 V).
* **PLL principal (3 etapas: predivisor `M` → multiplicador `N` en VCO → postdivisor `P`):**
  * `PLLM = 8` → `16 MHz / 8 = 2 MHz` (rango óptimo 1–2 MHz para mínimo *jitter*).
  * `PLLN = 100` → `2 MHz × 100 = 200 MHz` en el VCO (rango válido 100–432 MHz).
  * `PLLP = 2` → **`SYSCLK = 100 MHz`** (máximo del STM32F411).
* **Divisores de buses:** `HCLK = 100 MHz` (`/1`, CPU/DMA/GPIO), `PCLK1 = 50 MHz` (`/2`, máximo APB1; los timers en APB1 reciben **$2 \times \text{PCLK1} = 100\text{ MHz}$**), `PCLK2 = 100 MHz` (`/1`).

### Heartbeat (`Core/common/heartbeat.c`)
* Usa **`TIM2`** (prioridad NVIC `3`) específicamente para dejar `TIM1`, `TIM3` y `TIM4` libres para los 3 encoders hardware.
* Con reloj de timer `100 MHz`, `PSC = 9999` da ticks de `10 kHz` (0.1 ms) y `ARR = 2499` dispara `TIM2_IRQHandler` cada **250 ms** → `HAL_GPIO_TogglePin(GPIOH, GPIO_PIN_1)`.
* **Diagnóstico visual:** `Error_Handler()` llama a `__disable_irq()` → si el LED en `PH1` se congela, ocurrió un fallo fatal.

### Consola `USART2` DMA Ping-Pong (`Core/app_synth/app.c`, Prioridad NVIC `2`)
* **RX (`DMA1_Stream5`, Canal 4, `DMA_NORMAL`, 1 byte):** usa **`HAL_UARTEx_ReceiveToIdle_DMA()`** sobre **2 bloques independientes** (`rx_block[0]` y `rx_block[1]`, 32 bytes c/u).
  * Dispara `HAL_UARTEx_RxEventCallback()` al detectar reposo de línea (**`IDLE`**, fin de comando de longitud variable) o al llenar los 32 bytes (`TC`; `DMA_IT_HT` se deshabilita).
  * La ISR marca el bloque lleno como `ready = true` y arranca de inmediato el DMA en el otro bloque si está libre (si ambos están llenos, pausa con `rx_paused = true` sin sobrescribir datos; `app_loop()` lo reactiva en sección crítica).
  * `app_loop()` ensambla la línea carácter por carácter (eco + Backspace) y ejecuta `cmd_parse()` + `commands_execute()` (*in-place*, cero `malloc`).
* **TX (`DMA1_Stream6`, Canal 4, `DMA_NORMAL`, 1 byte):** doble buffer no bloqueante (`tx_fill[1024]` + `tx_dma_buf[1024]`). `uart2_send_text()` solo copia en `tx_fill`; `uart2_flush()` copia a `tx_dma_buf` cuando `!tx_busy` y dispara `HAL_UART_Transmit_DMA()`. `HAL_UART_TxCpltCallback()` solo pone `tx_busy = false`.
* **¿Por qué 2 buffers en `DMA_NORMAL` para UART y 1 solo buffer en `DMA_CIRCULAR` para I2S2?**
  * **UART:** tráfico **esporádico y de longitud variable** (`IDLE` en RX y `tx_fill_len` en TX); dos arreglos separados permiten congelar un mensaje exacto mientras el otro arranca limpio desde índice `0`.
  * **I2S2:** flujo **continuo, infinito y de bloques fijos** (256 `int16_t` por mitad); un solo arreglo en `DMA_CIRCULAR` permite que el hardware dé la vuelta en 0 ciclos sin detenerse jamás ni producir clics.

---

## Etapa 2 — Protocolo I2S + MAX98357A + DMA Circular *(Repasada)*

### Conceptos repasados
* **Síncrono y de flujo continuo:** a diferencia de UART o I2C, I2S transmite un chorro ininterrumpido de muestras PCM a ritmo fijo para reconstruir la onda sonora.
* **Formato de muestras (`int16_t`: `-32768` a `+32767`):**
  * **`0`:** cono del parlante en reposo (`0 V` diferenciales = silencio).
  * **Positivos (`+1` a `+32767`):** empujan el cono hacia afuera (compresión del aire).
  * **Negativos (`-1` a `-32768`):** jalan el cono hacia adentro (rarefacción del aire).
  * **Amplitud** = volumen; **rapidez de oscilación** = frecuencia/nota musical.
* **¿Cómo entrega valores "negativos" el MAX98357A usando PWM y una sola alimentación (`VDD`)?**
  * Es un amplificador **Clase D sin filtro en puente H (BTL)** con salidas diferenciales `OUT+` y `OUT-` que conmutan PWM a **~330 kHz** entre `0 V` y `+VDD` (3.3 V o 5 V).
  * El parlante va conectado **entre `OUT+` y `OUT-`** (nunca a `GND`), y su bobina + inercia mecánica filtran los 330 kHz respondiendo al **voltaje promedio diferencial** $V_{\text{parlante}} = V_{\text{OUT+}} - V_{\text{OUT-}}$.
  * `sample > 0` → mayor *duty cycle* en `OUT+` que en `OUT-` → $V_{\text{parlante}} > 0$ (hasta `+VDD`).
  * `sample == 0` → mismo *duty cycle* en ambos → $V_{\text{parlante}} = 0\text{ V}$.
  * `sample < 0` → mayor *duty cycle* en `OUT-` que en `OUT+` → corriente invertida → $V_{\text{parlante}} < 0$ (hasta `-VDD`).
  * Igual que controlar un motor DC adelante/reversa con un puente H usando una sola batería.
* **Las 3 señales físicas (`I2S2` en `AF05`):**
  * **`LRC` (*Left/Right Clock*) = `WS` (*Word Select*) en `PB12`:** selecciona el canal (`0` = Izquierdo L, `1` = Derecho R). Su frecuencia es exactamente **$f_s = 44\,100\text{ Hz}$** (44.1 kHz).
  * **`BCLK` (*Bit Clock*) = `CK` en `PB13`:** reloj de cada bit individual (16 bits L + 16 bits R = 32 bits/frame):
    $$f_{\text{BCLK}} = 44\,100 \times 32 = \mathbf{1.4112\text{ MHz}}$$
  * **`DIN` = `SD` (*Serial Data*) en `PB15`:** transmite los bits de cada muestra (MSB primero).
  * Sin `MCLK`: el MAX98357A deriva su reloj internamente desde `BCLK` y `LRC`.
* **¿Por qué 44 100 Hz?**
  * Por el **Teorema de Nyquist-Shannon:** el oído humano escucha hasta ~20 kHz, así que se necesita $f_s \ge 40\text{ kHz}$ para evitar *aliasing*. Con `44.1 kHz` (estándar CD), $f_s/2 = 22.05\text{ kHz}$ deja banda de guarda para filtros reales, y ofrece el balance óptimo entre fidelidad y carga de CPU a 100 MHz.
* **¿Por qué mandamos L y R iguales si el MAX98357A es mono?**
  1. I2S siempre alterna L y R por estándar y el periférico siempre pide ambas palabras al DMA.
  2. Duplicar (`dst[2*i] = sample; dst[2*i+1] = sample;`) garantiza **100 % de volumen** sin importar si `SD` selecciona L, R o `(L+R)/2`. *(En nuestro montaje `SD` va a `3.3V` para sacarlo de Shutdown).*
* **¿Por qué los datos en `SD` arrancan desplazados 1 ciclo de `BCLK` respecto a `WS`? (Estándar I2S Philips)**
  1. **Margen de hardware:** 1 ciclo para guardar (*latchear*) la palabra del canal anterior al cambiar `WS`.
  2. **Compatibilidad entre resoluciones (16 vs 24 bits):** alinear el MSB a `WS + 1 ciclo` permite entenderse tomando los bits más significativos.
* **Reloj dedicado `PLLI2S` (`Core/common/system.c` + `audio.c`):**
  * El STM32F411 tiene `PLLI2SM` independiente del PLL principal: `PLLI2SM = 16` (`16/16 = 1 MHz`) → `PLLI2SN = 271` (`VCO = 271 MHz`) → `PLLI2SR = 2` → **`I2SCLK = 135.5 MHz`**.
  * `HAL_I2S_Init()` calcula automáticamente `I2SDIV = 48`, `ODD = 0` en `SPI2->I2SPR`:
    $$f_s = \frac{135\,500\,000}{32 \times (2 \times 48 + 0)} = \mathbf{44\,108.1\text{ Hz}} \quad (\text{error de }+0.018\%, \text{ inaudible})$$
  * Así no se desafinan las notas y la CPU sigue corriendo a `100 MHz` completos.
* **`I2S2 TX` + `DMA1_Stream4` (Canal 0) Circular Ping-Pong (`Core/common/audio.c`):**
  * `audio_buf[512]` (`int16_t`) = Mitad A `[0..255]` (128 frames) + Mitad B `[256..511]` (128 frames).
  * `I2S2` pide 1 *half-word* cada `11.3 µs` (`88 200/s`) desde `audio_buf[]` (`MemInc=ENABLE`) hacia `SPI2->DR` (`PeriphInc=DISABLE`). Al llegar a `511` el hardware vuelve solo a `0`.
  * En `HAL_I2S_Transmit_DMA(&hi2s2, (uint16_t *)audio_buf, 512)`:
    * El registro **`NDTR`** del DMA NO cuenta bytes, sino **número de transferencias** del tamaño definido por `DataAlignment` (`HALFWORD` = 16 bits → `512` half-words = `1024 bytes` = 256 por mitad = 128 frames estéreo L+R por mitad). Pasar `1024` haría que el DMA leyera `2048 bytes` saliéndose del arreglo.
    * Por dentro hace 4 cosas una sola vez al arrancar: (1) conecta los callbacks `HalfCplt`/`TxCplt`, (2) carga `M0AR=&audio_buf[0]`, `PAR=&SPI2->DR`, `NDTR=512` y activa `HTIE`/`TCIE`, (3) enciende `SPI_CR2_TXDMAEN` (pedido automático de DMA), (4) enciende `SPI_I2SCFGR_I2SE` (arrancan `BCLK` y `WS`). `NDTR` baja cada `11.3 µs`; en `256` salta `HT` (Mitad A) y en `0` se recarga solo a `512` y salta `TC` (Mitad B).
    * `memset` a ceros antes de arrancar evita chasquido inicial.
  * Cada **2.90 ms** (`344.6 IRQ/s`): `HalfCplt` llena Mitad A mientras el DMA lee Mitad B; `TxCplt` llena Mitad B mientras el DMA lee Mitad A → **cero colisiones**.
  * **Prioridad NVIC `1` (máxima) + `DMA_PRIORITY_VERY_HIGH`:** preempta UART/TIM2/I2C para garantizar el plazo de 2.9 ms; superarlo causaría ***underrun*** (chasquidos/cortes audibles).

---

## Etapa 3 — Motor `SYNTH` (DDS, Polifonía, Envolvente AR, Mezcla y Filtro SVF) *(Repasada)*

### Cadena de audio por muestra en `synth_render()` (`Core/common/synth.c`)
`6 voces (DDS + Env AR)` → `Suma (mix)` → `× 0.25` → `Filtro SVF (2×)` → `Clamp [-1, +1]` → `× 24000` → `int16_t (L=R)` → `+ drums_mix_add()` (en `int32_t`).

### 1. Cómo nace una nota — DDS y tabla `sine_lut[256]`
* Una nota musical de frecuencia $f$ repite su onda $f$ veces/s (ej. La4 = `440 Hz` → `44100 / 440 ≈ 100.23` muestras/ciclo).
* **Acumulador de fase `uint32_t phase`:** reloj circular de `0` a $2^{32}-1$ (1 vuelta = 1 ciclo). En cada muestra solo hace `phase += phase_inc;`; el *overflow* natural de 32 bits conserva la fracción exacta sin perder afinación.
* **`midi_phase_inc[128]`** se precalcula **una sola vez en `synth_init()`** ($f = 440 \cdot 2^{(\text{midi}-69)/12}$, $\text{phase\_inc} = f \cdot 2^{32} / f_s$) → cero `powf()`/`sinf()` en tiempo real. Cambiar de nota = cambiar `phase_inc` (más grande = más aguda).
* **Dos momentos distintos de `sine_lut[256]`:**
  1. **`synth_init()` (1 sola vez al encender):** calcula 256 puntos de 1 ciclo de seno (`0..2π`) y los guarda fijos en RAM.
  2. **`synth_render()` (cada muestra):** NO recalcula el seno; solo **consulta** `sine_lut[phase >> 24U]`.
     * `phase >> 24U` toma los **8 bits MÁS significativos (izquierda, bits `31..24`)** → índice exacto `0..255` (parte entera, imposible salirse del arreglo).
     * Los **24 bits bajos** (`23..0`) actúan como **parte decimal/fraccionaria** que acumula precisión y empuja acarreos hacia los 8 bits altos.
* Las otras ondas salen directo de `phase`: `SQUARE` (`phase < 0x80000000`), `SAW` (rampa de `phase >> 16`), `TRIANGLE` (sube/baja lineal).

### 2. Polifonía (6 voces), *Voice Stealing* y llenado del buffer
* Arreglo `voices[6]`, cada voz con su `midi_note`, `phase`, `phase_inc`, `env_state`, `env_level` y `age`.
* **`synth_note_on()`** (en sección crítica `__disable_irq()` / `__enable_irq()` para no chocar con la ISR I2S): (1) reutiliza la voz si esa nota ya suena, (2) busca una voz libre (`ENV_OFF`), o (3) **roba la voz más vieja** buscando el **menor `age`** con un `for` (hay un contador `voice_age_counter++` tipo turno de banco: número menor = llegó antes).
* **Llenado del buffer (2 `for` anidados, sin buffers extra por voz):**
  * `for (n = 0; n < 128; n++)` (recorre cada instante de la mitad de `audio_buf`):
    * `for (v = 0; v < 6; v++)` suma el aporte `osc * env_level` de todas las voces activas en `mix`, escala, filtra y escribe `dst[2*n]` (L) y `dst[2*n + 1]` (R).

### 3. Envolvente AR (*Attack / Release*) por voz
* Evita clics bruscos al pulsar/soltar teclas multiplicando la onda por `env_level` (`0.0 .. 1.0`).
* Al cambiar Attack/Release en ms, `synth_update_env_steps()` precalcula el paso por muestra: `step = 1.0f / (ms * 44.1)`.
* Mini FSM por voz: `ENV_OFF` → (pulsar) `ENV_ATTACK` (`+= a_step` hasta `1.0`) → `ENV_SUSTAIN` (fijo en `1.0`) → (soltar) `ENV_RELEASE` (`-= r_step` hasta `0.0`) → `ENV_OFF` (libera voz). Re-disparar en medio de `Release` sube desde el nivel actual sin caer a `0`.

### 4. Mezcla y saturación segura
* **Dentro de `synth.c`:** suma las 6 voces en `float mix`, multiplica por **`0.25f`** (*headroom* para hasta 4 voces a tope), aplica filtro SVF, hace **clamp `[-1.0, +1.0]`** y escala por **`24000.0f`** (dejando colchón bajo `32767` para la batería).
* **Mezcla `SYNTH + DRUMS` (`drums_mix_add()` en `drums.c`):** lee `dst[2*n]`, suma la batería en **`int32_t`** (evita *wrap-around* de 16 bits), satura limpiamente en `[-32767, +32767]` y vuelve a escribir en L y R.

### 5. Filtro Pasabajos Resonante SVF (Chamberlin, 2× sobremuestreo)
* Parte de la ecuación diferencial clásica del sistema **masa–resorte–amortiguador forzado**:
  $$m\ddot{y} + b\dot{y} + ky = ku(t) \;\Longrightarrow\; \frac{\ddot{y}}{\omega_0^2} = u(t) - y - q\left(\frac{\dot{y}}{\omega_0}\right)$$
  donde $\omega_0 = 2\pi f_c$ (**Cutoff**) y $q = 1/Q$ (**inverso de Resonancia**, amortiguamiento).
* Correspondencia exacta con las variables de `synth.c`: $u(t) \leftrightarrow \text{mix}$, $y \leftrightarrow \text{svf\_low}$ (pasabajos), $\dot{y}/\omega_0 \leftrightarrow \text{svf\_band}$ (pasabanda), $\ddot{y}/\omega_0^2 \leftrightarrow \text{high}$ (pasa-altos):
  * `svf_low += f * svf_band;` → integración de Euler de la posición ($\Delta y = (\omega_0 \Delta t)\,\text{svf\_band}$).
  * `high = mix - svf_low - (q * svf_band);` → ecuación de Newton despejada.
  * `svf_band += f * high;` → integración de Euler de la velocidad.
* **`Cutoff` (`svf_f` = $2\sin(\pi f_c / f_{s,2\times}) \approx \omega_0 \Delta t$, 150..8000 Hz):** qué tan rápido responde el filtro (`f` pequeño = solo graves/opaco; `f` grande = brillante).
* **`Resonance` (`svf_q` = $1/Q$, fricción):** `LOW = 1.00` (mucha fricción, plano), `MED = 0.45`, `HIGH = 0.22` (poca fricción → pico resonante en $f_c$).
* **¿Por qué 2× sobremuestreo ($f_s = 44\,100\text{ Hz} \Rightarrow f_{s,2\times} = 88\,200\text{ Hz}$, 2 sub-pasos de $\Delta t/2$)?** Porque en Euler discreto, cuando $f \to 1$ la integración diverge (~7.3 kHz sin oversampling); a 2× el máximo en `8000 Hz` es solo `f ≈ 0.562` → **100 % estable** incluso en `HIGH`, acelerado en la **FPU del Cortex-M4**.

---

## Etapa 4 — Entradas Físicas (12 Botones y 3 Encoders Hardware) *(Pendiente de repasar)*

*(Se completará al repasar Etapa 4).*

---

## Etapa 5 — Bus `I2C1` y Pantalla OLED SH1106 *(Pendiente de repasar)*

*(Se completará al repasar Etapa 5).*

---

## Etapa 6 — Modo `DRUMS`, FSM Completa y Concurrencia *(En repaso)*

### Síntesis de batería en tiempo real (`Core/common/drums.c`)
* **Sin archivos `.wav`:** 8 voces independientes (`voices[0..7]`) sintetizadas en vivo (< 2 KB Flash), permitiendo cambiar Pitch y Kits dinámicamente.
* **Receta general de cada pad:** `muestra = (componente tonal × tone_amp) + (componente ruido × noise_amp)`, donde las amplitudes decaen exponencialmente en cada muestra (`amp *= decay`).
  * `decay_from_ms(ms)` calcula una sola vez al golpear el pad $\text{decay} = e^{-4.605 / (ms \cdot 44.1)}$ (cae al 1 % / −40 dB en `ms` milisegundos).
* **Componente tonal (DDS + *Pitch Envelope*):** usa `drum_sine_lut[phase >> 24]` con caída exponencial de frecuencia (`freq_hz = freq_end + (freq_hz - freq_end) * freq_decay`) simulando el estiramiento inicial del parche:
  * **Kick (`165→46 Hz`, 260 ms)**, **Tom1 (`260→130 Hz`, 190 ms)**, **Tom2 (`185→92 Hz`, 220 ms)**.
* **Componente ruido (Xorshift32 + Pasa-altos de 1.er orden):**
  * `fast_noise()` genera ruido blanco `[-1, +1]` en 3 desplazamientos + 3 XOR (sin `rand()`).
  * Filtro pasa-altos en 1 resta: `hp = raw - hp_prev` (señales lentas/graves se cancelan; cambios bruscos/agudos pasan).
  * **CHH** (ruido 38 ms + *choke* que apaga `OHH`), **OHH** (ruido 260 ms), **Snare** (cuerpo tonal `220→135 Hz` + ruido 160 ms), **Clap** (3 micro-ráfagas separadas ~12 ms / 530 muestras + cola 175 ms), **Crash** (ruido 70 % + 2 ondas cuadradas disonantes `316 Hz`/`543 Hz` 30 %, cola 620 ms).
* **Pitch y 3 Kits:** `Pitch` (`60..160 %`) escala frecuencias al disparar; `ELEC` = base 808; `ACOU` = colas `0.72×` más secas y caja con más cuerpo; `LOFI` = *sample-and-hold ×4* (~11 kHz) + cuantización de amplitud (~5 bits).
* **4 Ritmos automáticos (`ROCK`, `HOUSE`, `FUNK`, `DEMBOW`):** `drum_patterns[4][16]` (16 semicorcheas, máscara de 8 bits por paso). Reloj exacto contando muestras a 44.1 kHz (`samples_per_step = 661500 / BPM`, cero *jitter*).
* **Mezcla simultánea `SYNTH + DRUMS`:** `audio.c` llama `synth_render()` y luego `drums_mix_add()`, que suma sobre `dst[]` en `int32_t` saturando a `[-32767, +32767]`.

*(FSM completa y concurrencia pendientes de repasar).*
