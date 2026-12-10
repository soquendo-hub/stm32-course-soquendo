# Guía de Referencia: I2S en STM32F411 + MAX98357A

Guía de consulta rápida para entender, configurar y defender en la sustentación el motor de audio I2S del sintetizador.

---

## 1. ¿Qué es I2S?

**I2S (Inter-IC Sound)** es un bus serial síncrono creado por Philips específicamente para transmitir **audio digital PCM** entre circuitos integrados (en nuestro caso, del **STM32F411** al DAC/amplificador **MAX98357A**).

* **Flujo continuo:** A diferencia de UART o I2C (que envían paquetes esporádicos), I2S exige un flujo ininterrumpido de muestras a una frecuencia fija $f_s$ (por ejemplo, **44.1 kHz** o **48 kHz**). Cualquier pausa produce clics, distorsión o silencio.
* **Hardware compartido en STM32:** El periférico `I2S2` comparte silicio y registros con `SPI2`. Por eso en el código y en las tablas del Reference Manual verás referencias a `SPI2`, `SPI2->DR`, `AF05` y `DMA1_Stream4` (`SPI2_TX`).

---

## 2. Señales físicas y pines del proyecto

Cada muestra es un entero de 16 bits con signo (`int16_t`, rango `-32768` a `+32767`), donde `0` representa silencio (cono del parlante en reposo).

| Pin MAX98357A | Señal STM32 | Pin STM32 | AF | Función | Frecuencia típica ($f_s = 44.1\text{ kHz}$) |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **`LRC`** | `I2S2_WS` (Word Select) | `PB12` | `AF05` | Selecciona canal: `0` = Izquierdo (L), `1` = Derecho (R). Su frecuencia es exactamente $f_s$. | **44.1 kHz** |
| **`BCLK`** | `I2S2_CK` (Bit Clock) | `PB13` | `AF05` | Reloj de cada bit transmitido: $f_{\text{BCLK}} = 32 \times f_s$ (16 bits L + 16 bits R). | **1.4112 MHz** |
| **`DIN`** | `I2S2_SD` (Serial Data) | `PB15` | `AF05` | Bits de la muestra de audio (MSB primero). | Sincronizado con `BCLK` |

### Diagrama temporal (Estándar I2S Philips — 16 bits)

```text
WS (LRC)  : ‾‾‾‾|______________ L (16 bits) ______________|‾‾‾‾‾‾‾‾‾‾‾‾‾‾ R (16 bits) ‾‾‾‾‾‾‾‾‾‾‾‾‾‾|____
BCLK      : _|‾|_|‾|_|‾|_|‾|_|‾| ... (16 pulsos) ... _|‾|_|‾|_|‾|_|‾|_|‾| ... (16 pulsos) ... _|‾|_|‾|_
DIN (SD)  :        [b15][b14][b13] ... [b0]                 [b15][b14][b13] ... [b0]
                   ^ 1 ciclo de BCLK de retraso tras el flanco de WS
```

> [!NOTE]
> **¿Por qué no usamos `MCLK` (Master Clock)?**
> El MAX98357A genera internamente su reloj a partir de `BCLK` y `LRC`, por lo que no requiere señal `MCLK`. En HAL se deja `MCLKOutput = I2S_MCLKOUTPUT_DISABLE`.

> [!TIP]
> **Audio mono en un bus estéreo:**
> El protocolo I2S siempre alterna canal L y canal R. En el buffer escribimos **la misma muestra en L y en R** (`buf[2*i] = sample; buf[2*i + 1] = sample;`). Así el MAX98357A siempre reproduce la señal al 100 % sin importar si su pin `SD` selecciona canal L, R o `(L+R)/2`.

---

## 3. El reloj de audio: `PLLI2S`

El STM32F411 cuenta con un **PLL exclusivo para audio (`PLLI2S`)**, independiente del PLL principal que corre la CPU a 100 MHz.

* **¿Por qué existe?** Dividir 100 MHz con enteros para obtener $1.4112\text{ MHz}$ introduce error de frecuencia que **desafina las notas musicales**. `PLLI2S` permite generar frecuencias exactas de audio sin afectar a `SYSCLK`.
* **Fórmula del reloj I2S en STM32F411 (desde `HSI = 16 MHz`):**

$$\text{I2SCLK} = \frac{\text{HSI}}{\text{PLLI2SM}} \times \frac{\text{PLLI2SN}}{\text{PLLI2SR}}$$

* **Fórmula de frecuencia de muestreo (16 bits sin MCLK, 32 bits/frame):**

$$f_s = \frac{\text{I2SCLK}}{32 \times (2 \times \text{I2SDIV} + \text{ODD})}$$

*(La HAL calcula automáticamente `I2SDIV` y `ODD` a partir de `I2SCLK` y `AudioFreq`.)*

### Configuraciones exactas recomendadas (`HSI = 16 MHz`)

| $f_s$ objetivo | `PLLI2SM` | `PLLI2SN` | `PLLI2SR` | `I2SCLK` resultante | $f_s$ real | Error |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **44.1 kHz** | `16` | `271` | `2` | 135.5 MHz | 44 108.1 Hz | +0.018 % |
| **48.0 kHz** | `8` | `192` | `5` | 76.8 MHz | 48 000.0 Hz | **0.000 %** |

---

## 4. DMA Circular + Doble Buffer (Ping-Pong)

A 44.1 kHz estéreo se transfieren **88 200 valores `int16_t` por segundo** (1 cada **11.3 µs**). Atender una interrupción por cada muestra saturaría la CPU.

La solución es usar **`DMA1_Stream4` (Canal 0 → `SPI2_TX`) en modo Circular** sobre un buffer en RAM dividido en dos mitades iguales:

```mermaid
flowchart LR
    subgraph RAM["Buffer circular en RAM: int16_t audio_buf[N]"]
        A["Mitad A: indices 0 .. N/2-1"]
        B["Mitad B: indices N/2 .. N-1"]
    end
    DMA["DMA1_Stream4 (Circular, Half-Word 16b)"]
    I2S["SPI2 / I2S2 (PB12, PB13, PB15)"]
    AMP["MAX98357A -> Parlante"]

    RAM --> DMA --> I2S --> AMP
```

### Ciclo de trabajo sin colisiones

Supongamos `audio_buf[512]` (`int16_t`):
* **Total:** 512 half-words = 256 pares estéreo `(L, R)`.
* **Cada mitad:** 256 half-words = **128 muestras de audio** $\approx \frac{128}{44\,100} \approx \mathbf{2.9\text{ ms}}$ de latencia (imperceptible al oído).

1. **`HAL_I2S_TxHalfCpltCallback()`** — Se dispara cuando el DMA termina de enviar la **Mitad A** y empieza a leer la **Mitad B**.
   * **Acción:** La CPU calcula 128 muestras nuevas y llena la **Mitad A** (`audio_buf[0..255]`).
2. **`HAL_I2S_TxCpltCallback()`** — Se dispara cuando el DMA termina de enviar la **Mitad B** y el modo circular vuelve solo al índice `0` (**Mitad A**).
   * **Acción:** La CPU calcula 128 muestras nuevas y llena la **Mitad B** (`audio_buf[256..511]`).

> [!IMPORTANT]
> **Prioridad NVIC:**
> La interrupción `DMA1_Stream4_IRQn` debe tener la **máxima prioridad del sistema** (por ejemplo, prioridad `0` o `1`, por encima de UART/DMA, `TIM2` e `I2C1`). Así, aunque la OLED esté transfiriendo por I2C o entren comandos por UART, el audio nunca se entrecorta.

---

## 5. Parámetros clave de configuración en HAL (sin CubeMX)

1. **Habilitar en `stm32f4xx_hal_conf.h`:**
   * `#define HAL_I2S_MODULE_ENABLED`
   * Compilar en `CMakeLists.txt`: `stm32f4xx_hal_i2s.c`, `stm32f4xx_hal_i2s_ex.c` y `stm32f4xx_hal_rcc_ex.c`.
2. **Parámetros de `I2S_HandleTypeDef` (`hi2s2`):**
   * `Instance = SPI2`
   * `Init.Mode = I2S_MODE_MASTER_TX`
   * `Init.Standard = I2S_STANDARD_PHILIPS`
   * `Init.DataFormat = I2S_DATAFORMAT_16B`
   * `Init.MCLKOutput = I2S_MCLKOUTPUT_DISABLE`
   * `Init.AudioFreq = I2S_AUDIOFREQ_44K` *(o `I2S_AUDIOFREQ_48K`)*
   * `Init.CPOL = I2S_CPOL_LOW`
   * `Init.ClockSource = I2S_CLOCK_PLL`
3. **Parámetros de `DMA_HandleTypeDef` (`hdma_spi2_tx`):**
   * `Instance = DMA1_Stream4` | `Channel = DMA_CHANNEL_0`
   * `Direction = DMA_MEMORY_TO_PERIPH`
   * `PeriphInc = DMA_PINC_DISABLE` | `MemInc = DMA_MINC_ENABLE`
   * `PeriphDataAlignment = DMA_PDATAALIGN_HALFWORD` *(16 bits)*
   * `MemDataAlignment = DMA_MDATAALIGN_HALFWORD` *(16 bits)*
   * `Mode = DMA_CIRCULAR`
   * `Priority = DMA_PRIORITY_VERY_HIGH`
4. **Ojo con el parámetro `Size` en `HAL_I2S_Transmit_DMA()`:**
   * En formato de 16 bits (`I2S_DATAFORMAT_16B`), `Size` es la cantidad de **elementos de 16 bits (`half-words`)**, contando L y R. Si declaras `int16_t audio_buf[512]`, pasas `512` (no `1024` bytes).

---

## 6. Preguntas rápidas para la sustentación

* **¿Por qué usan I2S y no el DAC interno o PWM?**
  El STM32F411 **no tiene DAC interno**. Usar PWM requiere filtros analógicos complejos y da menos resolución; con I2S enviamos audio digital puro de 16 bits directo al DAC/amplificador Clase D (MAX98357A), evitando ruido analógico.
* **¿Qué pasa si la CPU tarda más de 2.9 ms en llenar una mitad del buffer?**
  Ocurre un *underrun*: el DMA alcanza a la CPU y reproduce datos viejos o a medio escribir, generando chasquidos audibles. Por eso corremos la CPU a 100 MHz, usamos aritmética entera/rápida y damos máxima prioridad al DMA de audio.
* **¿Por qué no hacer el refresco de la OLED dentro del callback de audio?**
  Porque I2C a 100–400 kHz tarda varios milisegundos, lo que bloquearía el llenado de la otra mitad del buffer I2S. La regla es: el audio corre en alta prioridad y la interfaz (OLED, botones, encoders, UART) corre en `app_loop()`.
