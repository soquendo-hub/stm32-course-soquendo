# Especificación Técnica: Sintetizador Polifónico STM32F411 (Taller V)

## 1. Resumen del Hardware

* **Microcontrolador:** STM32F411 (sobre placa base `Breadboard_NucleoSTM_v3_rev2`).

* **Audio (DAC + Amplificador):** Módulo I2S **MAX98357A** (Clase D, mono).

* **Pantalla:** OLED 1.3" **SH1106** por I2C.

* **Teclado:** 12 botones pulsadores directos a GPIO (escala cromática completa de 1 octava).

* **Controles:** 3 encoders rotativos con pulsador (todos por hardware Timer).

* **Comunicación y Estado:** `USART2` (ST-Link Virtual COM) y LED de estado en `PH1`.

## 2. Arquitectura del Firmware

1. **Motor de Audio (Alta Prioridad - I2S2 + DMA Circular):**

   * **Síntesis Digital Directa (DDS):** Acumulador de fase de 32 bits por voz ($\text{phase\_inc} = \frac{f_{\text{nota}} \cdot 2^{32}}{f_s}$).

   * **Frecuencia de muestreo (**$f_s$**):** 44.1 kHz (o 48 kHz / 32 kHz), 16 bits, Estéreo (se escribe la misma muestra en L y R).

   * **Ping-Pong Buffer:** Uso de `HAL_I2S_TxHalfCpltCallback` y `HAL_I2S_TxCpltCallback` para calcular la mitad inactiva del buffer mientras el DMA transmite la otra mitad al MAX98357A.

   * **Polifonía y Envolvente:** Suma de voces activas con escalado por desplazamiento de bits y envolvente simple (Attack/Release) para evitar clics.

2. **Interfaz de Usuario (Baja Prioridad - Bucle `while(1)` / SysTick):**

   * Lectura y *debounce* de los 12 botones cada \~5–10 ms.

   * Lectura de los 3 encoders por hardware (registros `CNT` de `TIM1`, `TIM3`, `TIM4`).

   * Actualización de la pantalla SH1106 por `I2C1` a \~10–15 FPS (nunca dentro de interrupciones de audio).

## 3. Mapa Completo de Pines y Configuración GPIO

### 3.1. Audio, Pantalla, UART y Estado

| Periférico | Señal | Pin STM32 | Conector | Función Alternativa | Modo GPIO | Pull-Up / Pull-Down | Velocidad | 
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | :--- | 
| **MAX98357A** | `LRC` (`I2S2_WS`) | `PB12` | `CN10` | `AF05` | AF Push-Pull | No Pull | High | 
| **MAX98357A** | `BCLK` (`I2S2_CK`) | `PB13` | `CN10` | `AF05` | AF Push-Pull | No Pull | High | 
| **MAX98357A** | `DIN` (`I2S2_SD`) | `PB15` | `CN10` | `AF05` | AF Push-Pull | No Pull | High | 
| **OLED SH1106** | `SCL` (`I2C1_SCL`) | `PB8` | `CN10` | `AF04` | AF **Open-Drain** | Pull-Up | Very High | 
| **OLED SH1106** | `SDA` (`I2C1_SDA`) | `PB9` | `CN10` | `AF04` | AF **Open-Drain** | Pull-Up | Very High | 
| **USART2** | `TX` | `PA2` | Interno ST-Link | `AF07` | AF Push-Pull | Pull-Up | Very High | 
| **USART2** | `RX` | `PA3` | Interno ST-Link | `AF07` | AF Push-Pull | Pull-Up | Very High | 
| **LED Estado** | `LED` | `PH1` | `J1` | N/A | Output Push-Pull | No Pull | Low | 

### 3.2. Encoders (3 por Hardware Timer)

| Encoder | Señal | Pin STM32 | Conector | Función Alternativa / Timer | Modo GPIO | Pull-Up / Pull-Down | 
| :--- | :--- | :--- | :--- | :--- | :--- | :--- | 
| **Encoder 1** | Pin A (CLK) | `PA6` | `CN10` | `AF02` (`TIM3_CH1`) | Alternate Function | Pull-Up | 
| **Encoder 1** | Pin B (DT) | `PA7` | `CN10` | `AF02` (`TIM3_CH2`) | Alternate Function | Pull-Up | 
| **Encoder 1** | Pulsador (SW) | `PB14` | `CN10` | N/A | Input | Pull-Up | 
| **Encoder 2** | Pin A (CLK) | `PB6` | `CN10` | `AF02` (`TIM4_CH1`) | Alternate Function | Pull-Up | 
| **Encoder 2** | Pin B (DT) | `PB7` | `J1` | `AF02` (`TIM4_CH2`) | Alternate Function | Pull-Up | 
| **Encoder 2** | Pulsador (SW) | `PB10` | `CN10` | N/A | Input | Pull-Up | 
| **Encoder 3** | Pin A (CLK) | `PA8` | `CN10` | `AF01` (`TIM1_CH1`) | Alternate Function | Pull-Up | 
| **Encoder 3** | Pin B (DT) | `PA9` | `CN10` | `AF01` (`TIM1_CH2`) | Alternate Function | Pull-Up | 
| **Encoder 3** | Pulsador (SW) | `PA10` | `CN10` | N/A | Input | Pull-Up | 

### 3.3. Los 12 Botones de Notas

Todos configurados como `GPIO_Input` con **Pull-Up interno** (`GPIO_PULLUP`), conectando el otro extremo a `GND` (lógica activa en bajo: `0` al presionar).

| Nota (Ejemplo) | Pin STM32 | Conector | Nota (Ejemplo) | Pin STM32 | Conector | 
| :--- | :--- | :--- | :--- | :--- | :--- | 
| **Botón 1 (C)** | `PA0` | `J3` | **Botón 7 (F#)** | `PC3` | `J1` | 
| **Botón 2 (C#)** | `PA1` | `J3` | **Botón 8 (G)** | `PC2` | `J1` | 
| **Botón 3 (D)** | `PA4` | `J3` | **Botón 9 (G#)** | `PD2` | `J1` | 
| **Botón 4 (D#)** | `PB0` | `J3` | **Botón 10 (A)** | `PC11` | `J1` | 
| **Botón 5 (E)** | `PC1` | `J3` | **Botón 11 (A#)** | `PC12` | `J1` | 
| **Botón 6 (F)** | `PC0` | `J3` | **Botón 12 (B)** | `PC10` | `J1` | 

## 4. Configuraciones Clave en STM32CubeMX

1. **SYS → Debug:** Seleccionar `Serial Wire` (mantiene `PA13`/`PA14` para ST-Link).

2. **RCC → High Speed Clock (HSE):** Seleccionar `Disable` (necesario para usar `PH1` como GPIO de salida).

3. **I2S2:**

   * Mode: `Half-Duplex Master` | Transmission Mode: `Mode Master Transmit`.

   * Standard: `I2S Philips` | Data Format: `16 Bits Data on 16 Bits Frame`.

   * Audio Frequency: `44 KHz` (ajustar `PLLI2S` en Clock Configuration).

   * **DMA (`SPI2_TX`):** Mode `Circular`, Data Width `Half Word` (16 bits) en Peripheral y Memory.

4. **TIM1, TIM3, TIM4:** Combined Channels → `Encoder Mode` (`TI1 and TI2`).

## 5. Restricciones de la Placa (`Breadboard_NucleoSTM_v3_rev2`)

* **Pines no disponibles en headers:** `PA2`, `PA3`, `PA13`, `PA14`, `PA15`, `PB3`, `PB4`, `PC14`, `PC15`.

* **Pines reservados / evitar:** `PB2` (`BOOT1`), `PC13` (botón `B1` con pull-up externo en Nucleo).