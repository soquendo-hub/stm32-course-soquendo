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
- [x] **Etapa 2 — I2S2 + `PLLI2S` + DMA Circular Ping-Pong:** *(Completada y compilando limpio; lista para flashear y probar en hardware)*
  - [x] **Paso 2.1:** Drivers HAL `stm32f4xx_hal_rcc_ex.c`, `stm32f4xx_hal_i2s.c` y `stm32f4xx_hal_i2s_ex.c` copiados a `Drivers/STM32F4xx_HAL_Driver/Src/`, agregados en `CMakeLists.txt`, y `#define HAL_I2S_MODULE_ENABLED` habilitado en `Core/Inc/stm32f4xx_hal_conf.h`.
  - [x] **Paso 2.2:** `PLLI2S` configurado en `Core/common/system.c` (`PLLI2SM=16`, `PLLI2SN=271`, `PLLI2SR=2` → `135.5 MHz` para `44.1 kHz`). Compila con 0 errores y 0 advertencias.
  - [x] **Paso 2.3:** Módulo `Core/common/audio.h` y `Core/common/audio.c` creados y enlazados en `CMakeLists.txt` (`I2S2` + `DMA1_Stream4` circular `HALFWORD` prioridad NVIC 1 + callbacks ping-pong `HalfCplt`/`TxCplt`).
  - [x] **Paso 2.4:** Generador senoidal DDS implementado en `Core/common/audio.c` (`sine_lut[256]`, `audio_build_sine_lut()`, `test_phase`, `test_phase_inc`, `audio_set_test_tone()`, `audio_fill_half()`).
  - [x] **Paso 2.5:** `audio_init()` conectado en `Core/app_synth/app.c`, comando `tone <hz>` añadido en `cmd_parser`/`commands` y `audio_irq` reportado en `info`. `Proyecto.elf` compilado limpio (`RAM: 9400 B / 7.17 %`, `FLASH: 61028 B / 11.64 %`).
- [x] **Etapa 3 — Motor `SYNTH`:** Módulo `Core/common/synth.h/.c` implementado con 6 voces polifónicas DDS (Sierra, Cuadrada, Triángulo, Seno), tabla MIDI precalculada, envolvente AR independiente por voz y filtro pasabajos resonante SVF (2x sobremuestreo, Cutoff 150..8000 Hz + Resonancia Low/Med/High). Conectado a `audio.c` y probado por comandos UART `synth`. Compila limpio (`RAM: 8.49 %`, `FLASH: 13.28 %`).
- [x] **Etapa 4 — Entradas físicas:** Módulo `Core/common/controls.h/.c` implementado con escaneo no bloqueante cada 5 ms (debounce 15 ms) para los 12 botones cromáticos y 3 encoders hardware (`TIM3`, `TIM4`, `TIM1` en `TIM_ENCODERMODE_TI12` + filtro `ICFilter=0x0F` + pulsadores `SW`). Integrado con la FSM `APP_STATE_SYNTH_TIMBRE` ↔ `APP_STATE_SYNTH_ENV` en `app.c` y comando `inputs`. Compila limpio (`RAM: 8.74 %`, `FLASH: 14.25 %`).
- [x] **Etapa 5 — Pantalla OLED SH1106 (`I2C1`):** Driver `Core/common/i2c.h/.c` (400 kHz, `PB8`/`PB9` AF4 Open-Drain, prioridad NVIC 4) y `Core/common/oled.h/.c` (SH1106 128×64, offset columna = 2, fuente 5×7 en Flash, autodetect `0x3C`/`0x3D`, refresco incremental 1 página/10 ms ≈ 12 FPS en `app_loop()`). Integrado en `app.c` e `info`. Compila limpio (`RAM: 9.60 %`, `FLASH: 16.71 %`).
- [x] **Etapa 6 — Integración final de la FSM `SYNTH`:** Todos los módulos (`system`, `heartbeat`, `audio`, `synth`, `controls`, `i2c`, `oled`, `cmd_parser`, `commands`) integrados y verificados funcionando en hardware bajo la FSM `APP_STATE_SYNTH_TIMBRE` ↔ `APP_STATE_SYNTH_ENV`.
- [x] **Fase 2 — Modo `DRUMS` (Caja de ritmos):** Módulo `Core/common/drums.h/.c` implementado con 8 pads sintetizados en tiempo real (Kick, Snare, CHH, OHH con *choke*, Tom1, Tom2, Clap multi-ráfaga, Crash), ruido blanco Xorshift32, 3 kits (`ELEC`, `ACOU`, `LOFI` 8-bit), 4 ritmos de 16 semicorcheas (`ROCK`, `HOUSE`, `FUNK`, `DEMBOW`), reloj de BPM exacto en muestras (`661500 / BPM`), mezcla simultánea `SYNTH + DRUMS` en `audio.c`, vista `oled_render_drums()`, estado `APP_STATE_DRUMS` en la FSM y comando UART `drums`. Compila limpio (`RAM: 10.72 %`, `FLASH: 18.25 %`).
- [x] **Modo `SEQ` (Secuenciador Groovebox — rama `feature/sequencer`):** Módulo `Core/common/seq.h/.c` implementado (8 patrones × 16 pasos, 4 precargados `SYNTHW`/`ACID`/`ARP`/`GROOVE` + 4 vacíos `USER5..USER8`, gate del 65 %, REC con auto-avance y borrado al repetir nota, sincronización al sample exacto con `DRUMS` en BPM y paso, grilla visual de 16 cuadritos en `oled_render_seq()`, estado `APP_STATE_SEQ` en la FSM `SYNTH → DRUMS → SEQ → SYNTH` y comando UART `seq`). Compila limpio (`RAM: 10.84 %`, `FLASH: 19.43 %`).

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
### Sesión 2 — 2026-12-14
* **Qué se hizo:**
  * Se completaron y revisaron conceptualmente los pasos **2.3, 2.4 y 2.5** (cierre de **Etapa 2**):
    * `Core/common/audio.h` y `audio.c`: motor `I2S2` + `DMA1_Stream4` circular ping-pong + generador senoidal DDS (`sine_lut[256]`, acumulador de fase de 32 bits).
    * `Core/app_synth/app.c`: inicialización de `audio_init()` en `app_init()`.
    * `Core/common/cmd_parser.h/.c` y `commands.c`: comando `tone <hz>` (0 = silencio, 20..20000 Hz) y lectura `audio_irq` en `info`.
    * Compilado `build/Debug/Proyecto.elf` con 0 errores y 0 advertencias (`RAM: 7.17 %`, `FLASH: 11.64 %`).
  * **Prueba en hardware EXITOSA:** `info` confirmó `SYSCLK=100 MHz` y `audio_irq ≈ 344.6 irq/s` (idéntico al teórico `44108/128`). Con el MAX98357A alimentado (`VIN`/`GND`) y `SD` conectado a `3.3V` (`LRC=PB12`, `BCLK=PB13`, `DIN=PB15`), `tone 440` suena limpio en el parlante.
  * **Etapa 3 implementada y compilada (0 errores, 0 advertencias):**
    * `Core/common/synth.h` y `synth.c`: 6 voces DDS (4 formas de onda: `SAW`, `SQR`, `TRI`, `SIN`), tabla `midi_phase_inc[128]`, envolvente AR por voz, filtro pasabajos SVF 2x sobremuestreado (`Cutoff` 150..8000 Hz, `Resonancia` Low/Med/High), secciones críticas en `note_on`/`note_off`.
    * `Core/common/audio.c`: `audio_fill_half()` llama a `synth_render()` cuando `tone` está apagado.
    * `Core/app_synth/app.c`: llama `synth_init()` antes de `audio_init()`.
    * `Core/common/cmd_parser.h/.c` y `commands.c`: comando `synth` completo (`status`, `note`, `off`, `chord`, `stop`, `panic`, `wave`, `oct`, `cutoff`, `res`, `attack`, `release`).
    * Compilado `build/Debug/Proyecto.elf` (`RAM: 11128 B / 8.49 %`, `FLASH: 69644 B / 13.28 %`).
  * **Etapa 3 probada en hardware EXITOSA.**
  * **Etapa 4 implementada y compilada (0 errores, 0 advertencias):**
    * `Core/common/controls.h` y `controls.c`: 12 botones cromáticos (`PC10:C, PC12:C#, PC11:D, PD2:D#, PC2:E, PC3:F, PC0:F#, PC1:G, PB0:G#, PA4:A, PA1:A#, PA0:B` con `GPIO_PULLUP`, debounce 15 ms cada 5 ms) + 3 encoders en modo Hardware Timer (`TIM3`=`PA6/PA7` SW `PA12`, `TIM4`=`PB6/PB7` SW `PC13`, `TIM1`=`PA8/PA9` SW `PB5`, `ICFilter=0x0F`, 4 cuentas por detent).
    * `Core/app_synth/app.c`: mapa anti-notas pegadas (`key_midi_held[12]`) + FSM no bloqueante (`APP_STATE_SYNTH_TIMBRE` ↔ `APP_STATE_SYNTH_ENV`) con feedback por UART al girar o pulsar encoders.
    * `Core/common/cmd_parser.h/.c` y `commands.c`: comando de diagnóstico `inputs`.
    * Compilado `build/Debug/Proyecto.elf` (`RAM: 11456 B / 8.74 %`, `FLASH: 74732 B / 14.25 %`).
  * **Mapeo de 12 botones ajustado al orden físico izq→der de `J1`/`J3`:** `PC10:C, PC12:C#, PC11:D, PD2:D#, PC2:E, PC3:F, PC0:F#, PC1:G, PB0:G#, PA4:A, PA1:A#, PA0:B` (actualizado en `controls.c` y `especificaci_n_del_sintetizador_stm32f411.md`).
  * **Etapa 5 implementada y compilada (0 errores, 0 advertencias):**
    * `Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_hal_i2c.c` copiado y `HAL_I2C_MODULE_ENABLED` habilitado en `stm32f4xx_hal_conf.h`.
    * `Core/common/i2c.h/.c`: `I2C1` en `PB8`/`PB9` (`AF04`, Open-Drain) a 400 kHz, prioridad NVIC 4.
    * `Core/common/oled.h/.c`: driver SH1106 (offset `col=2`, framebuffer 1024 B, fuente 5×7 en Flash, autodetect `0x3C`/`0x3D`, refresco por página sin bloquear audio ni botones) + interfaz `[SYNTH] OCT:X P:1/2`, barras de Enc 2 / Enc 3, nota activa y voces.
    * `Core/app_synth/app.c` y `commands.c`: refresco incremental `oled_refresh_update()` y reporte `oled=OK|OFF` en banner e `info`.
    * Compilado `build/Debug/Proyecto.elf` (`RAM: 12584 B / 9.60 %`, `FLASH: 87620 B / 16.71 %`).
  * **Prueba en hardware EXITOSA:** Botones cromáticos (12), encoders hardware y pantalla OLED SH1106 funcionando en conjunto con el motor `SYNTH` y el audio I2S sin cortes.
  * **Modo `DRUMS` implementado y compilado (0 errores, 0 advertencias):**
    * `Core/common/drums.h` y `drums.c`:
      * **Síntesis en tiempo real (sin `.wav`):** Kick/Tom1/Tom2 (seno con *pitch envelope* exponencial + decaimiento exponencial); Snare (cuerpo tonal + ruido blanco Xorshift32 pasa-altos); CHH/OHH (ruido pasa-altos con *choke*: CHH apaga OHH); Clap (3 micro-ráfagas separadas ~12 ms + cola); Crash (ruido + 2 cuadradas metálicas con cola larga).
      * **3 Kits (`ELEC`, `ACOU`, `LOFI`):** `ELEC` estilo 808; `ACOU` colas más secas/naturales; `LOFI` con *sample-and-hold* x4 + cuantización retro 8-bit.
      * **4 Ritmos automáticos de 16 pasos (`ROCK`, `HOUSE`, `FUNK`, `DEMBOW`):** arreglos de 16 bytes (máscara de bits por instrumento) sincronizados al reloj de audio de 44.1 kHz (`samples_per_step = 661500 / BPM`, cero jitter).
    * `Core/common/audio.c`: `audio_fill_half()` ejecuta `synth_render()` seguido de `drums_mix_add()` (suma con saturación a `±32767`), permitiendo dejar un ritmo de batería corriendo de fondo mientras se toca `SYNTH` en vivo.
    * `Core/common/oled.h/.c`: añadida vista `oled_render_drums()` (`[DRUMS] BPM PLY/STP`, barra `VOL`, barra `PIT + KIT`, último pad, ritmo y paso `S01..S16`).
    * `Core/app_synth/app.c`: FSM ampliada a 3 estados (`APP_STATE_SYNTH_TIMBRE`, `APP_STATE_SYNTH_ENV`, `APP_STATE_DRUMS`). Pulsador **Enc 1** cambia `SYNTH ↔ DRUMS` (liberando teclas sostenidas al salir de `SYNTH` para cero notas pegadas); en `DRUMS`: botones 1–8 disparan pads, botones 9–12 eligen y arrancan los 4 ritmos, Enc 1 gira BPM (60–180), Enc 2 gira Volumen y SW hace Play/Stop, Enc 3 gira Pitch (60–160 %) y SW cicla Kit.
    * `Core/common/cmd_parser.h/.c` y `commands.c`: comando `drums` completo (`status`, `play`, `stop`, `pad`, `pat`, `bpm`, `vol`, `pitch`, `kit`).
    * Compilado `build/Debug/Proyecto.elf` (`RAM: 14056 B / 10.72 %`, `FLASH: 95684 B / 18.25 %`).
### Sesión 3 — 2026-12-17 (Post-sustentación — Rama `feature/sequencer`)
* **Respaldo de entrega:** Se congeló la versión sustentada en la rama `week-06` con el tag **`v1.0-sustentacion`** y se creó la rama **`feature/sequencer`** para experimentar y pulir el proyecto sin modificar la entrega.
* **Modo `SEQ` (Opción C — Groovebox) implementado y compilado (0 errores, 0 advertencias):**
  * `Core/common/seq.h` y `seq.c`: 8 patrones × 16 semicorcheas (bancos 1–4 precargados: `SYNTHW`, `ACID`, `ARP`, `GROOVE`; bancos 5–8 vacíos: `USER5..USER8`), gate musical del 65 % del paso, grabación con auto-avance (tocar la misma nota en el paso la borra a `---`) y reloj a 44.1 kHz sincronizado al sample exacto con `DRUMS` (comparten BPM y fase de paso).
  * `Core/common/audio.c`: ejecuta `seq_process_block()` antes de `synth_render()` y `drums_mix_add()`.
  * `Core/common/oled.h/.c`: vista `oled_render_seq()` con grilla gráfica de 16 pasos (cuadro lleno = nota, cursor superior = reproducción en vivo, marcador inferior = paso en edición).
  * `Core/app_synth/app.c`: FSM de 4 estados (`SYNTH_TIMBRE` ↔ `SYNTH_ENV` → `DRUMS` → `SEQ` → `SYNTH_TIMBRE` con `SW` de Enc 1).
  * `Core/common/cmd_parser.h/.c` y `commands.c`: comando `seq` (`status`, `play`, `stop`, `rec`, `pat <1..8>`, `clear`, `dump`, `step <1..16> <midi|rest>`).
  * Compilado `build/Debug/Proyecto.elf` (`RAM: 14208 B / 10.84 %`, `FLASH: 101852 B / 19.43 %`).
* **Próximo paso:**
  * Flashear y jugar con `SYNTH + DRUMS + SEQ` juntos, e ir puliendo lo que Steven quiera ajustar.
