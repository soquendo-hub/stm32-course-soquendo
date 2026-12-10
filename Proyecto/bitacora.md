# Bitácora del Proyecto: Sintetizador Polifónico STM32F411

Archivo vivo para mantener el contexto, decisiones técnicas y registro paso a paso entre sesiones y computadores.

---

## 1. Contexto General y Reglas de Trabajo

* **Microcontrolador / Placa:** STM32F411RE sobre placa base `Breadboard_NucleoSTM_v3_rev2`.
* **Enfoque de desarrollo:** **CMake + STM32 HAL configurado a mano** (sin CubeMX), replicando la arquitectura limpia de `Proyecto/Parcial/`:
  * `main.c` fijo (`HAL_Init`, `SystemClock_Config`, `heartbeat_init`, `app_init`, `while(1) app_loop()`).
  * Selector `APP` en `CMakeLists.txt` para avanzar por etapas (`Core/app_*/app.c`) sin romper etapas previas.
  * Drivers modulares en `Core/common/`.
  * Transporte UART con DMA ping-pong no bloqueante + parser/comandos desacoplados (`cmd_parser.c`, `commands.c`).
  * Máquina de Estados Finitos (FSM) no bloqueante (`app_get_next_event()` + `app_fsm_step()` con `app_state_entry`).
  * **Regla de oro:** Las ISR son mínimas (banderas o intercambio de buffers); el procesamiento de interfaz y comandos ocurre en `app_loop()`.
* **Forma de trabajo:** Avanzar **paso a paso**, entendiendo primero el *cómo* y el *por qué* de cada módulo antes de implementarlo, con miras a llegar sólido a la sustentación. **Importante para el asistente:** A partir de la Etapa 2, Steven prefiere que le **indiquen qué hacer paso a paso para implementarlo él mismo** (y revisar/corregir juntos), en vez de escribir todo el código automáticamente sin que él lo construya.
* **Nota importante:** Ignorar `AGENT.md` de la raíz del repositorio (está desactualizado de un curso pasado).

---

## 2. Decisiones Técnicas y Prioridad de Alcance

* **Prioridad 1 (Objetivo principal):** Dejar el modo **`SYNTH`** 100 % funcional de punta a punta (audio I2S + DDS polifónico + filtro pasabajos + envolvente AR + 12 botones + 3 encoders + OLED SH1106 + FSM + consola UART).
* **Prioridad 2 (Si queda tiempo):** Modo **`DRUMS`** (caja de ritmos).
* **Prioridad 3 (Si queda tiempo):** Modo **`SEQ`** (secuenciador de 8 patrones).
* **Requisitos específicos confirmados:**
  * **No** se exige salida `MCO1` → `PA8` queda libre para **Encoder 3 (`TIM1_CH1`)**.
  * **No** hay comandos UART obligatorios, pero se mantiene la consola UART DMA ping-pong para depuración, pruebas sin hardware conectado y demostración en sustentación.
* **Prioridades NVIC planificadas:**
  * `DMA1_Stream4` (`SPI2_TX` / Audio I2S2): **Prioridad 0 o 1** (máxima prioridad para evitar cortes de audio).
  * `USART2` / `DMA1_Stream5` / `DMA1_Stream6`: **Prioridad 2**.
  * `TIM2` (Heartbeat `PH1`): **Prioridad 3**.
  * `I2C1` (OLED SH1106): **Prioridad 4**.

---

## 3. Documentos de Referencia en `Proyecto/`

* `especificaci_n_del_sintetizador_stm32f411.md` — Mapa completo de pines, hardware y restricciones de `Breadboard_NucleoSTM_v3_rev2`.
* `dise_o_funcional_y_modos_del_sintetizador.md` — Diseño de modos (`SYNTH`, `DRUMS`, `SEQ`), función de los 3 encoders/12 botones y distribución de la OLED 128×64.
* `guia_i2s_stm32f411.md` — Guía rápida de I2S en STM32F411 + MAX98357A (`WS`, `BCLK`, `DIN`, `PLLI2S`, DMA circular ping-pong, parámetros HAL y preguntas de sustentación).
* `Parcial/` — Proyecto de referencia con la arquitectura oficial del curso.
* `Proyecto/` — Carpeta de implementación del sintetizador (actualmente aún es la copia base de `Tarea3_Etapa5` corriendo a 16 MHz HSI).

---

## 4. Hoja de Ruta y Progreso

- [x] **Etapa 1 — Base limpia + Reloj 100 MHz:** Limpiar `Proyecto/Proyecto` (quitar código heredado de `Tarea3_Etapa5`), configurar `SYSCLK = 100 MHz` (`HSI 16 MHz → PLL`), migrar heartbeat de `TIM4` a `TIM2` (liberando `TIM4` para Encoder 2) y dejar funcionando consola UART DMA ping-pong (`help`, `info`, `blinky <ms>`). Compila limpio (`Proyecto.elf`, 0 warnings). *(Pendiente de flashear y probar con Nucleo por USB).*
- [ ] **Etapa 2 — I2S2 + `PLLI2S` + DMA Circular Ping-Pong:** *(En progreso: 2.1 y 2.2 completados y compilando limpio)*
  - [x] **Paso 2.1:** Drivers HAL `stm32f4xx_hal_rcc_ex.c`, `stm32f4xx_hal_i2s.c` y `stm32f4xx_hal_i2s_ex.c` copiados a `Drivers/STM32F4xx_HAL_Driver/Src/`, agregados en `CMakeLists.txt`, y `#define HAL_I2S_MODULE_ENABLED` habilitado en `Core/Inc/stm32f4xx_hal_conf.h`.
  - [x] **Paso 2.2:** `PLLI2S` configurado en `Core/common/system.c` (`PLLI2SM=16`, `PLLI2SN=271`, `PLLI2SR=2` → `135.5 MHz` para `44.1 kHz`). Compila con 0 errores y 0 advertencias.
  - [ ] **Paso 2.3:** Crear módulo `Core/common/audio.h` y `Core/common/audio.c` (agregar `audio.c` a `CMakeLists.txt`): `HAL_I2S_MspInit` (`PB12`/`PB13`/`PB15` en `AF05`, `DMA1_Stream4` Canal 0 circular `HALFWORD` prioridad NVIC 1), `audio_init()` (`SPI2`, `I2S_MODE_MASTER_TX`, `I2S_STANDARD_PHILIPS`, `I2S_DATAFORMAT_16B`, `I2S_AUDIOFREQ_44K`, `MCLKOutput=DISABLE`, `FullDuplexMode=DISABLE`), `DMA1_Stream4_IRQHandler` y callbacks ping-pong `HAL_I2S_TxHalfCpltCallback` / `HAL_I2S_TxCpltCallback` sobre `int16_t audio_buf[512]`.
  - [ ] **Paso 2.4:** Implementar generador senoidal de prueba con LUT de 256 muestras y acumulador de fase DDS de 32 bits (`audio_set_test_tone(freq_hz)`) + contador `audio_get_irq_count()` para verificar el DMA desde UART incluso sin parlante.
  - [ ] **Paso 2.5:** Llamar `audio_init()` en `app_synth/app.c`, agregar comando `tone <hz>` en `cmd_parser`/`commands` y reportar `audio_get_irq_count()` en `info`. Probar en hardware.
- [ ] **Etapa 3 — Motor `SYNTH`:** Implementar oscilador DDS polifónico (Sierra, Cuadrada, Triángulo, Seno), filtro pasabajos (Cutoff + Resonancia) y envolvente Attack/Release. Probar primero disparando notas y cambiando parámetros por comandos UART.
- [ ] **Etapa 4 — Entradas físicas:** Lectura con *debounce* no bloqueante de los 12 botones cromáticos + configuración en modo *Encoder* hardware de `TIM3`, `TIM4`, `TIM1` y sus 3 pulsadores `SW`.
- [ ] **Etapa 5 — Pantalla OLED SH1106 (`I2C1`):** Habilitar driver HAL de `I2C`, implementar driver SH1106 en `PB8`/`PB9` y refrescar la interfaz (~10–15 FPS) en `app_loop()` sin bloquear el audio.
- [ ] **Etapa 6 — Integración final de la FSM `SYNTH`:** Conectar todos los módulos bajo una FSM limpia (`STATE_SYNTH_TIMBRE` ↔ `STATE_SYNTH_ENV`, preparada para extender con `STATE_DRUMS` y `STATE_SEQ`).
- [ ] **Opcional (si alcanza el tiempo):** Implementar modo `DRUMS` y luego modo `SEQ`.

---

## 5. Registro de Sesiones

### Sesión 1 — 2026-12-09 (PC Universidad)
* **Estado del hardware:** Nada cableado aún en protoboard.
* **Qué se hizo:**
  * Se revisó la especificación de pines (`especificaci_n_del_sintetizador_stm32f411.md`) y el diseño funcional (`dise_o_funcional_y_modos_del_sintetizador.md`).
  * Se analizó la estructura de `Proyecto/Parcial/` (CMake selector `APP`, reloj 100 MHz, heartbeat `TIM2`, UART DMA ping-pong, `cmd_parser`/`commands`, FSM no bloqueante) y el estado inicial de `Proyecto/Proyecto/` (copia de `Tarea3_Etapa5` a 16 MHz, sin drivers HAL de I2S/I2C/RCC_Ex todavía).
  * Se confirmó que `MCO1` no es obligatorio (liberando `PA8` para Encoder 3) y que la prioridad es completar el modo `SYNTH`.
  * Se estudió cómo funciona I2S en STM32F411 + MAX98357A (`LRC/WS`, `BCLK`, `DIN`, `PLLI2S`, DMA circular ping-pong con `HalfCplt` y `TxCplt`) y se guardó la guía en `Proyecto/guia_i2s_stm32f411.md`.
  * Se creó esta `bitacora.md` para retomar desde otro PC.
  * **Etapa 1 implementada y compilada (0 errores, 0 advertencias):**
    * Se eliminaron los archivos heredados de `Tarea3_Etapa5` (`app_1_polling`..`app_4_pingpong`, `pwm.c/h` que ocupaba `TIM3`).
    * `Core/common/system.c`: configurado `HSI 16 MHz → PLL` a **100 MHz** (`PLLM=8, PLLN=100, PLLP=2`, `HCLK=100 MHz`, `PCLK1=50 MHz`, `PCLK2=100 MHz`, `FLASH_LATENCY_3`, `PWR_REGULATOR_VOLTAGE_SCALE1`), sin `HSE` (deja `PH1` libre) y sin `MCO1` (deja `PA8` libre para Encoder 3).
    * `Core/common/heartbeat.c`: migrado de `TIM4` a **`TIM2`** (prioridad NVIC 3) para evitar colisión con **Encoder 2 (`TIM4_CH1/CH2`)**.
    * `Core/app_synth/app.c`: creado transporte `USART2` (115200 8N1) con DMA ping-pong RX (`DMA1_Stream5`) y doble buffer TX (`DMA1_Stream6`), prioridad NVIC 2, y soporte de Backspace en consola.
    * `Core/common/cmd_parser.c` y `commands.c`: comandos base `help`, `info` (reporta `SYSCLK`, `PCLK1`, `PCLK2`, `uptime`, `blinky`) y `blinky <ms>`.
    * `CMakeLists.txt`, `.vscode/settings.json` (`-DAPP=synth`) y `project-description.json`: renombrado a `Proyecto`, selector `APP=synth` por defecto y enlazado con `-lm`.
  * **Etapa 2 (Pasos 2.1 y 2.2 completados por Steven y verificados):**
    * Copiados y enlazados en `CMakeLists.txt`: `stm32f4xx_hal_rcc_ex.c`, `stm32f4xx_hal_i2s.c` y `stm32f4xx_hal_i2s_ex.c`.
    * Corregido en `Core/Inc/stm32f4xx_hal_conf.h`: `#define HAL_I2S_MODULE_ENABLED` habilitado (y `HAL_I2C_MODULE_ENABLED` comentado hasta Etapa 5).
    * Configurado `PLLI2S` en `Core/common/system.c` (`135.5 MHz` para 44.1 kHz).
    * Build verificado con **0 errores y 0 advertencias** (`RAM: 7680 B / 5.86 %`, `FLASH: 52356 B / 9.99 %`).
* **Próximo paso exacto al retomar en casa (PC Casa):**
  1. Hacer `git pull` en el PC de la casa.
  2. Retomar en **Etapa 2 — Paso 2.3**: guiar a Steven para que escriba `Core/common/audio.h` y `Core/common/audio.c` (configuración `I2S2` + `DMA1_Stream4` circular ping-pong) y luego **Pasos 2.4 y 2.5** (`tone <hz>` + verificación en hardware).
  3. (Opcional antes de 2.3) Si ya conecta la Nucleo en casa, puede flashear el `Proyecto.elf` actual y probar `info` y `blinky 100` en la terminal a 115200 8N1.
