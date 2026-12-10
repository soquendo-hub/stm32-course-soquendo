# Diseño Funcional y Experiencia de Usuario: Sintetizador STM32F411

Este documento complementa la especificación de hardware (`sintetizador_stm32f411.md`) y define la lógica de modos, el mapeo de controles y la interfaz gráfica para el desarrollo del firmware.

## 1. Alcance del Proyecto
* **Fase 1 (Core):** Sintetizador Sustractivo Polifónico (`SYNTH`) + Caja de Ritmos (`DRUMS`).
* **Fase 2 (Expansión):** Secuenciador de 8 patrones (`SEQ`).

## 2. Filosofía de Control (3 Encoders + 12 Botones)
* **Encoder 1 (Global / Navegación):** Su pulsador cambia entre modos principales (`SYNTH` → `DRUMS` → `SEQ`). Su giro controla el parámetro global del modo activo (Octava o BPM).
* **Encoders 2 y 3 (Parámetros):** Sus funciones cambian dinámicamente según el modo activo y la página seleccionada.
* **12 Botones:** Funcionan como teclado cromático en modo `SYNTH`, como pads de percusión/ritmos en modo `DRUMS`, y como entrada de notas en modo `SEQ`.

---

## 3. Detalle por Modos de Operación

### 3.1. Modo `SYNTH` (Sintetizador Sustractivo)
Cadena de audio: Oscilador (DDS) → Filtro Pasabajos (LPF) → Envolvente (AR).
Para controlar todos los parámetros con 2 encoders, se divide en **2 páginas**:

* **Encoder 1:**
  * *Giro:* Cambia la **Octava** (ej. C3, C4, C5).
  * *Pulsador:* Cambia al modo `DRUMS`.
* **Encoder 2:**
  * *Giro (Página 1 - Timbre):* Selecciona **Forma de Onda** (Sierra, Cuadrada, Triángulo, Seno).
  * *Giro (Página 2 - Envolvente):* Ajusta **Attack** (tiempo de entrada de la nota).
  * *Pulsador:* Alterna entre **Página 1** y **Página 2**.
* **Encoder 3:**
  * *Giro (Página 1 - Timbre):* Ajusta **Cutoff** (frecuencia de corte del filtro pasabajos).
  * *Giro (Página 2 - Envolvente):* Ajusta **Release** (cola de la nota al soltar el botón).
  * *Pulsador:* Cambia el nivel de **Resonancia** del filtro (Baja / Media / Alta).
* **12 Botones:** Tocan las 12 notas de la escala cromática (C a B) en la octava seleccionada.

---

### 3.2. Modo `DRUMS` (Caja de Ritmos)
Generación de percusión mediante muestras cortas (*samples* de 16 bits en memoria flash) o síntesis de percusión ligera (seno con caída rápida de pitch para bombo, ruido blanco filtrado para caja/hi-hat).

* **Encoder 1:**
  * *Giro:* Ajusta el **BPM** (60 a 180 BPM) para los ritmos automáticos.
  * *Pulsador:* Cambia al modo `SEQ` (o regresa a `SYNTH` si `SEQ` aún no está implementado).
* **Encoder 2:**
  * *Giro:* **Volumen** general de la batería.
  * *Pulsador:* **Play / Stop** del ritmo seleccionado.
* **Encoder 3:**
  * *Giro:* **Filtro Maestro / Pitch** global de la batería.
  * *Pulsador:* Cambia de **Kit de batería** (ej. Acústico / Electrónico / Lo-Fi).
* **12 Botones:**
  * *Botones 1 al 8:* Disparan sonidos individuales en vivo (1: Bombo, 2: Caja, 3: Hi-Hat cerrado, 4: Hi-Hat abierto, 5: Tom 1, 6: Tom 2, 7: Clap, 8: Crash).
  * *Botones 9 al 12:* Seleccionan y disparan 4 ritmos básicos preprogramados.

---

### 3.3. Modo `SEQ` (Secuenciador de 8 Patrones — Fase 2)
* **Encoder 1:**
  * *Giro:* Ajusta el **BPM**.
  * *Pulsador:* Regresa al modo `SYNTH`.
* **Encoder 2:**
  * *Giro:* Selecciona el **Patrón activo (1 al 8)**.
  * *Pulsador:* **Play / Stop** de la secuencia.
* **Encoder 3:**
  * *Giro:* Navega por los **pasos** del patrón actual.
  * *Pulsador:* Activa/desactiva modo **REC** (graba la nota presionada en los 12 botones dentro del paso actual).

---

## 4. Diseño de Interfaz OLED (SH1106 128×64)
La pantalla se actualiza a ~10–15 FPS en el bucle principal (`while(1)`), nunca dentro de interrupciones de audio:

* **Barra Superior (16 px de alto):** Muestra el modo activo, el parámetro global (Octava o BPM) y la página actual (si aplica).
  * Ejemplo: `[SYNTH]  Oct:4  P:1/2`
* **Área Principal (48 px restantes):**
  * Mitad izquierda: Nombre y barra de progreso del parámetro del **Encoder 2**.
  * Mitad derecha: Nombre y barra de progreso del parámetro del **Encoder 3**.
  * Indicador inferior/central de la última nota o pad disparado.