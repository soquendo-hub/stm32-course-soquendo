NUCLEO-F411RE · HAL drivers · VS Code and CMake

# UART + DMA + Commands

A step-by-step guide from a blinking LED to a robust serial command interface: polling, interrupts, DMA with the IDLE line, ping-pong buffers and a command parser.

Draft 1.0, 2026-11-24. Stages 0 to 5 verified on hardware.

The reply “OK” as it leaves the TX pin: each byte is a start bit, eight data bits sent least significant bit first, and a stop bit.

Contents

1. [How to use this guide](#how-to-use-this-guide)
2. [Stage 0 — Preparation](#stage-0-preparation)
   - [0.A — Compile the UART driver](#checkpoint-0a-compile-the-uart-driver)
   - [0.B — Add the app selector](#checkpoint-0b-add-the-app-selector)
   - [0.C — Move the heartbeat into shared modules](#checkpoint-0c-move-the-heartbeat-into-shared-modules)
   - [0.D — Prepare the serial terminal](#checkpoint-0d-prepare-the-serial-terminal)
3. [Stage 1 — Polling](#stage-1-polling)
   - [1.A — Add the stage to the build](#checkpoint-1a-add-the-stage-to-the-build)
   - [1.B — Initialize USART2 and print a banner](#checkpoint-1b-initialize-usart2-and-print-a-banner)
   - [1.C — Echo keys and print a tick](#checkpoint-1c-echo-keys-and-print-a-tick)
4. [Stage 2 — Interrupt and first commands](#stage-2-interrupt-and-first-commands)
   - [2.A — Add the stage to the build](#checkpoint-2a-add-the-stage-to-the-build)
   - [2.B — Receive by interrupt into a ring buffer](#checkpoint-2b-receive-by-interrupt-into-a-ring-buffer)
   - [2.C — Assemble lines](#checkpoint-2c-assemble-lines)
   - [2.D — Parse and run commands](#checkpoint-2d-parse-and-run-commands)
5. [Stage 3 — DMA and the IDLE line](#stage-3-dma-and-the-idle-line)
   - [3.A — Add the stage to the build](#checkpoint-3a-add-the-stage-to-the-build)
   - [3.B — Receive by DMA until the line goes idle](#checkpoint-3b-receive-by-dma-until-the-line-goes-idle)
   - [3.C — Long bursts and error recovery](#checkpoint-3c-long-bursts-and-error-recovery)
6. [Stage 4 — Ping-pong buffers, DMA transmission and commands](#stage-4-ping-pong-buffers-dma-transmission-and-commands)
   - [4.A — Add the stage to the build](#checkpoint-4a-add-the-stage-to-the-build)
   - [4.B — Two blocks for reception](#checkpoint-4b-two-blocks-for-reception)
   - [4.C — Transmit by DMA](#checkpoint-4c-transmit-by-dma)
   - [4.D — Lines and commands again](#checkpoint-4d-lines-and-commands-again)
7. [Stage 5 — Add your own command: pwm](#stage-5-add-your-own-command-pwm)
   - [5.A — Teach the parser a new word](#checkpoint-5a-teach-the-parser-a-new-word)
   - [5.B — Add the PWM module](#checkpoint-5b-add-the-pwm-module)
   - [5.C — Connect the command to the output](#checkpoint-5c-connect-the-command-to-the-output)
8. [How the pieces fit together](#how-the-pieces-fit-together)

## How to use this guide

This guide takes a working NUCLEO-F411RE blinky project to a robust UART command interface in four stages. The project has one fixed `main.c`; each stage is its own application file (`app.c`), and CMake decides which one is built.

**Starting point.** You already have a VS Code + CMake project (STM32 extension, no STM32CubeMX) that blinks LD2 (PA5) from a timer interrupt through `HAL_TIM_PeriodElapsedCallback`. You know how to bring up a peripheral with the HAL: enable its clocks, configure its pins and NVIC, fill a handle and call `HAL_xxx_Init`.

**Reference manual.** Every HAL function is cited against the trimmed UM1725 for the F411 (chapter 70 UART, chapter 21 DMA, chapter 31 GPIO, chapter 11 CORTEX/NVIC). Read the cited section when a step uses a function for the first time.

| Stage | `APP` value | What it adds | Problem it exposes |
| --- | --- | --- | --- |
| 0 | `blinky` | UART driver in the build, CMake app selector, shared heartbeat module | None: behavior stays the same |
| 1 | `polling` | `HAL_UART_Transmit` / `HAL_UART_Receive` | The CPU is blocked while it waits |
| 2 | `interrupt` | RX interrupt per byte, line assembly, command parser | One interrupt per byte; a reception error silently stops RX |
| 3 | `dma_idle` | DMA reception ended by the IDLE line, `HAL_UART_MspInit` | One buffer is overwritten while it is processed; long bursts split |
| 4 | `pingpong` | Two RX buffers, protected mailbox, DMA transmission | None: this is the final design |
| 5 | `pingpong` | A new command, `pwm`, and a PWM module | None: it shows how to extend the design |

**Stage template.** Every stage follows the same order: Goal, New concepts, Checkpoints, Break it, Review questions. A checkpoint has at most three steps and ends with a test on the board. Do not start the next checkpoint until the current one passes.

**Type the application code.** From Stage 1 on, the listings of each stage's `app.c` are pictures, not text, so they cannot be copied and pasted. Typing them is part of the exercise: you read every line, and the compiler's complaints about your typos teach you what each line needs.

**The heartbeat rule.** LD2 is the system's heartbeat and no command ever turns it off. If LD2 stops blinking, the CPU is stuck (HardFault, or an interrupt that never returns). If LD2 keeps blinking but the board does not answer, the CPU is fine and the UART path is broken. Use this rule every time something fails.

Stage 0

## Preparation

Stage 0 changes the build, not the behavior. At the end the same blinky runs, but now `main.c` is fixed, the program's behavior comes from an application file chosen by a CMake app selector, the UART driver is compiled in, and the heartbeat lives in a shared module that every later stage reuses.

### Goal

- The HAL UART driver is compiled and linked.
- One fixed `main.c` and one application file per stage; the CMake variable `APP` selects which application is built.
- The heartbeat (TIM2 + LD2) and the clock setup live in `Core/common/`.
- A serial terminal on the PC is ready to talk to the board.

Project layout at the end of Stage 0. Each later stage adds its own `app_N_<name>/` folder next to `app_0_blinky/`.

```
<project>/
├── CMakeLists.txt              ← APP selector, HAL sources (your file)
├── cmake/                      ← generated by the extension: never edit
├── Core/
│   ├── Src/main.c              ← fixed main(): HAL, clock, heartbeat, app
│   ├── common/
│   │   ├── app.h               ← app_init(), app_loop()
│   │   ├── system.c/.h         ← SystemClock_Config(), Error_Handler()
│   │   └── heartbeat.c/.h      ← TIM2 + LD2 (PA5), its IRQ and callback
│   └── app_0_blinky/app.c      ← Stage 0: no UART yet
└── startup file, linker script, stm32f4xx_hal_conf.h, stm32f4xx_it.c (unchanged)
```

Keep the `app_N_<name>/` folders outside `Core/Src/`. If the regenerated file ever picks up every `.c` file in that folder, all the applications would be compiled together and the linker would report `multiple definition of app_init`.

**Why one `main` and many apps.** The project wizard lists `Core/Src/main.c` in a CMake file that the STM32 extension regenerates, so any edit you make to that list is overwritten. We therefore never move or unlist `main.c`. Instead, `main()` always does the same bring-up (HAL, clock, heartbeat) and then calls two functions, `app_init()` and `app_loop()`. Each stage provides its own version of those two functions in its own `app.c`, and the selector in `CMakeLists.txt`, which is your file, decides which `app.c` is compiled.

### New concepts

**USART2 on the NUCLEO-F411RE.** USART2 TX is PA2 and RX is PA3, both on alternate function 7 (AF7). On the Nucleo these two pins are wired to the on-board ST-LINK, which appears on the PC as a USB virtual COM port (`/dev/ttyACM0` on Linux). The USB cable is all you need. By default PA2 and PA3 are not connected to the Arduino pins D1/D0; check the board manual (UM1724, solder bridges) before you use those headers.

**The UART frame (8N1).** Each byte travels as 1 start bit (low), 8 data bits (least significant bit first), no parity and 1 stop bit (high). That is 10 bit times per byte. Between bytes the line rests high (idle). The figure shows the letter `A` (0x41 = 0100 0001).

At 115200 baud one bit lasts 8.68 µs, one byte lasts 86.8 µs, and the maximum rate is 11 520 bytes/s. Keep the 86.8 µs in mind: in Stage 3 the IDLE event fires one frame time after the last byte.

**Who sets the baud rate.** `HAL_UART_Init` computes the baud-rate register (`USART_BRR`) from the APB1 clock that it reads with `HAL_RCC_GetPCLK1Freq()`, because USART2 sits on APB1. So `SystemClock_Config()` must be correct, and APB1 must not exceed 50 MHz. A wrong clock shows up as garbage characters in the terminal.

**RS-232 is not the UART pins.** The MCU pins use 0 V / 3.3 V logic. RS-232 is an electrical standard with inverted, bipolar levels: logic 1 is −3 to −15 V and logic 0 is +3 to +15 V. Never wire a PC DB9 connector straight to PA2/PA3. Use a transceiver that runs at 3.3 V, such as the MAX3232 (the classic MAX232 needs a 5 V supply). This guide never needs one: the ST-LINK carries the UART over USB.

**One HAL driver = one define + one `.c` file.** In `stm32f4xx_hal_conf.h` you enable a driver by writing `#define HAL_xxx_MODULE_ENABLED`, where `xxx` is the module name (`UART`, `TIM`, `DMA`...). Each define has two effects:

1. The configuration header includes `stm32f4xx_hal_uart.h` only when `HAL_UART_MODULE_ENABLED` is defined. Without it, `UART_HandleTypeDef` is unknown and the compiler stops.
2. The whole body of `stm32f4xx_hal_uart.c` is wrapped in `#ifdef HAL_UART_MODULE_ENABLED`. The file can be compiled and still be empty, and the linker then reports `undefined reference to HAL_UART_Init`. You get the same link error if the define is set but the `.c` file is missing from CMake.

The define and the source file always go together.

**Weak functions.** The HAL defines its callbacks (`HAL_TIM_PeriodElapsedCallback`, `HAL_UART_RxCpltCallback`, ...) as `__weak` functions that do nothing, and the startup file does the same for every interrupt handler (`TIM2_IRQHandler`, `USART2_IRQHandler`, ...). When your code defines a function with the same name, the linker uses yours instead; no registration is needed (`USE_HAL_UART_REGISTER_CALLBACKS` stays at 0). The catch: each of these names can be defined only once in the whole program. That is why every stage keeps its UART interrupt handler and callbacks inside its own `app.c`, and why the selector compiles exactly one `app.c` at a time. The HAL has one more kind of weak hook, `HAL_xxx_MspInit`; Stage 3 introduces it.

### 0.ACompile the UART driver

1. Open `stm32f4xx_hal_conf.h`. Your project enables only the modules it uses, each with its own line following the pattern `#define HAL_xxx_MODULE_ENABLED`, where `xxx` is the module name. Write the new line for the UART next to the existing ones:

   ```
   #define HAL_UART_MODULE_ENABLED     /* new: UART driver */
   ```

   While you are there, confirm that the lines for `DMA`, `GPIO`, `RCC`, `CORTEX` and `TIM` are already written. The blinky needs them; DMA is required because the TIM handle contains DMA handle pointers.
2. In `CMakeLists.txt`, add the UART driver source next to the HAL files you already compile:

   ```
   ${CMAKE_SOURCE_DIR}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_hal_uart.c
   ```
3. Rebuild and flash.

Verify on the board

the build finishes with no new errors or warnings, and LD2 still blinks. No UART code runs yet; this checkpoint only proves the driver compiles and links.

### 0.BAdd the app selector

1. Create two new files.

   **File `Core/common/app.h`** declares the two functions that every application must provide:

   ```
   /* Core/common/app.h — the two functions every stage provides */
   #ifndef APP_H
   #define APP_H

   void app_init(void);   /* called once, after the clock and the heartbeat are running */
   void app_loop(void);   /* called forever from the while (1) loop in main() */

   #endif
   ```

   **File `Core/app_0_blinky/app.c`** is the first application. Both functions are empty for now:

   ```
   /* Core/app_0_blinky/app.c — Stage 0: no UART yet */
   #include "app.h"

   void app_init(void)
   {
       /* nothing yet */
   }

   void app_loop(void)
   {
       /* nothing: the heartbeat runs from the TIM2 interrupt */
   }
   ```
2. Add the selector to `CMakeLists.txt`, after `add_executable(...)`. Do not touch the regenerated CMake file: `main.c` stays listed there.

   ```
   # ---- Application selector ---------------------------------------------
   # One fixed main.c, several applications: APP decides which app.c is compiled.
   # Each new stage adds its name to the STRINGS list and one APP_DIR_<name> line.
   set(APP "blinky" CACHE STRING "Application to build")
   set_property(CACHE APP PROPERTY STRINGS blinky)

   set(APP_DIR_blinky ${CMAKE_SOURCE_DIR}/Core/app_0_blinky)

   if(NOT DEFINED APP_DIR_${APP})
       message(FATAL_ERROR "Unknown APP='${APP}': there is no APP_DIR_${APP} line in CMakeLists.txt")
   endif()

   target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE ${CMAKE_SOURCE_DIR}/Core/common)
   target_sources(${CMAKE_PROJECT_NAME} PRIVATE ${APP_DIR_${APP}}/app.c)
   message(STATUS ">>> Building APP = ${APP}")
   ```
3. Select the application in `.vscode/settings.json`. The extension already created a `"cmake.configureArgs"` list there; add `-DAPP=blinky` as a second item (mind the comma). Then configure from VS Code with `Ctrl+Shift+P` → **CMake: Configure**, and build with the usual build button.

   ```
   "cmake.configureArgs": [
       "-DCMAKE_COMMAND=cube-cmake",
       "-DAPP=blinky"
   ],
   ```

**Why `configureArgs` and not `configureSettings`.** The project configures through a CMake preset (`Debug`). In that mode VS Code adds the items of `"cmake.configureArgs"` to the CMake command line, but it does not pass the `"cmake.configureSettings"` entries, so an `APP` written there is silently ignored and the old application keeps being built. You can always check what reached CMake: the `[proc] Executing command:` line in the CMake output panel must contain `-DAPP=...`.

**Why configure from VS Code and not from a terminal.** The STM32 extension installs the compiler in its own folder (`~/.local/share/stm32cube/bundles/`) and runs CMake through its wrapper, `cube-cmake`, which adds that folder to the path. A plain terminal running `cmake --preset Debug` cannot find the compiler and stops with `CMAKE_C_COMPILER: arm-none-eabi-gcc is not a full path and was not found in the PATH`. If that happens, delete the half-made build folder (`rm -rf build/Debug`) and run **CMake: Delete Cache and Reconfigure** from VS Code.

**Why a cache variable.** CMake stores `APP` in `build/Debug/CMakeCache.txt` and remembers it between builds. VS Code passes `-DAPP=...` from `settings.json` every time it configures, and that value replaces the one in the cache (the `"blinky"` in `set(APP "blinky" CACHE ...)` is only the starting value). To switch applications, change the `-DAPP=` item in `settings.json` and run **CMake: Configure** before building; a plain build keeps compiling the old application. The `>>> Building APP = ...` line in the CMake output panel tells you which application you are about to flash, so read it every time.

Verify on the board

the CMake output panel shows `>>> Building APP = blinky`, and the build succeeds. `main.c` does not call the application yet, so after flashing LD2 blinks exactly as before. Then change the item to `-DAPP=foo` and configure again: the `Executing command` line shows `-DAPP=foo`, and configuration must stop with the `Unknown APP='foo'` message. Change it back to `-DAPP=blinky` and configure again before you continue.

### 0.CMove the heartbeat into shared modules

1. Create two new files, `Core/common/system.h` and `Core/common/system.c`. Move your existing `SystemClock_Config()` from `main.c` into `system.c` unchanged, and write the new `Error_Handler()` shown below. If your clock function has another name, keep your name and adjust `system.h`.

   **File `Core/common/system.h`:**

   ```
   /* Core/common/system.h */
   #ifndef SYSTEM_H
   #define SYSTEM_H

   void SystemClock_Config(void);
   void Error_Handler(void);   /* disables interrupts and loops forever */

   #endif
   ```

   **File `Core/common/system.c`:**

   ```
   /* Core/common/system.c */
   #include "stm32f4xx_hal.h"
   #include "system.h"

   void SystemClock_Config(void)
   {
       /* your existing clock configuration, moved here unchanged */
   }

   void Error_Handler(void)
   {
       __disable_irq();     /* stop every interrupt: the heartbeat freezes, a visible "CPU stuck" */
       while (1) {
           /* stay here; the debugger shows where we ended up */
       }
   }
   ```

   **Why a new `Error_Handler()`.** From now on, every HAL call that returns a status (`HAL_TIM_Base_Init`, `HAL_UART_Init`, ...) is checked, and a failure must end somewhere visible. `Error_Handler()` stops all interrupts, so LD2 freezes: the heartbeat rule's "CPU stuck" signature. In the debugger, the call stack shows which call failed.
2. Create `Core/common/heartbeat.h` and `Core/common/heartbeat.c`, and move your timer code into them. The version below uses TIM2; if your blinky uses another TIMx, keep yours and only adopt the interface. Delete the moved functions (the TIM IRQ handler, `HAL_TIM_PeriodElapsedCallback`, and `HAL_TIM_Base_MspInit` if you have one) from their old files, otherwise the linker reports `multiple definition`.

   **File `Core/common/heartbeat.h`:**

   ```
   /* Core/common/heartbeat.h */
   #ifndef HEARTBEAT_H
   #define HEARTBEAT_H

   #include <stdbool.h>
   #include <stdint.h>

   #define HEARTBEAT_MIN_MS    50U
   #define HEARTBEAT_MAX_MS  5000U

   void     heartbeat_init(uint32_t toggle_ms);
   bool     heartbeat_set_period(uint32_t toggle_ms);  /* used by the "blink" command in Stage 2 */
   uint32_t heartbeat_get_period(void);

   #endif
   ```

   **File `Core/common/heartbeat.c`:**

   ```
   /* Core/common/heartbeat.c */
   #include "stm32f4xx_hal.h"
   #include "heartbeat.h"
   #include "system.h"

   #define HB_TIM       TIM2
   #define HB_TICK_HZ   10000U        /* counter runs at 10 kHz: 1 tick = 0.1 ms */
   #define HB_LED_PORT  GPIOA
   #define HB_LED_PIN   GPIO_PIN_5    /* LD2 */

   static TIM_HandleTypeDef htim_hb;  /* static: only this file can touch it */
   static volatile uint32_t hb_period_ms;

   /* TIM2 sits on APB1: its clock is PCLK1, or 2 x PCLK1 when the APB1 prescaler is not 1 */
   static uint32_t hb_timer_clock_hz(void)
   {
       uint32_t pclk1 = HAL_RCC_GetPCLK1Freq();
       if ((RCC->CFGR & RCC_CFGR_PPRE1) == RCC_CFGR_PPRE1_DIV1) {
           return pclk1;
       }
       return 2U * pclk1;
   }

   void heartbeat_init(uint32_t toggle_ms)
   {
       GPIO_InitTypeDef gpio = {0};

       /* 1. Clocks: GPIOA for the LED, TIM2 for the timer */
       __HAL_RCC_GPIOA_CLK_ENABLE();
       __HAL_RCC_TIM2_CLK_ENABLE();

       /* 2. LED pin */
       gpio.Pin   = HB_LED_PIN;
       gpio.Mode  = GPIO_MODE_OUTPUT_PP;
       gpio.Pull  = GPIO_NOPULL;
       gpio.Speed = GPIO_SPEED_FREQ_LOW;
       HAL_GPIO_Init(HB_LED_PORT, &gpio);

       /* 3. Timer registers */
       hb_period_ms = toggle_ms;
       htim_hb.Instance               = HB_TIM;
       htim_hb.Init.Prescaler         = (hb_timer_clock_hz() / HB_TICK_HZ) - 1U;
       htim_hb.Init.CounterMode       = TIM_COUNTERMODE_UP;
       htim_hb.Init.Period            = (toggle_ms * (HB_TICK_HZ / 1000U)) - 1U;
       htim_hb.Init.ClockDivision     = TIM_CLOCKDIVISION_DIV1;
       htim_hb.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
       if (HAL_TIM_Base_Init(&htim_hb) != HAL_OK) {
           Error_Handler();
       }

       /* 4. Interrupt: NVIC first, then start the timer with its update interrupt */
       HAL_NVIC_SetPriority(TIM2_IRQn, 3, 0);
       HAL_NVIC_EnableIRQ(TIM2_IRQn);
       if (HAL_TIM_Base_Start_IT(&htim_hb) != HAL_OK) {
           Error_Handler();
       }
   }

   bool heartbeat_set_period(uint32_t toggle_ms)
   {
       if ((toggle_ms < HEARTBEAT_MIN_MS) || (toggle_ms > HEARTBEAT_MAX_MS)) {
           return false;                  /* reject: the heartbeat must stay visible */
       }
       hb_period_ms = toggle_ms;
       __HAL_TIM_SET_AUTORELOAD(&htim_hb, (toggle_ms * (HB_TICK_HZ / 1000U)) - 1U);
       return true;
   }

   uint32_t heartbeat_get_period(void)
   {
       return hb_period_ms;
   }

   /* ---- Interrupt handler and HAL callback (weak functions overridden here) ---- */
   void TIM2_IRQHandler(void)
   {
       HAL_TIM_IRQHandler(&htim_hb);
   }

   void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
   {
       if (htim->Instance == HB_TIM) {
           HAL_GPIO_TogglePin(HB_LED_PORT, HB_LED_PIN);
       }
   }
   ```
3. Replace the contents of `Core/Src/main.c` with the fixed version below. The file stays where the wizard put it, and stays listed in the regenerated CMake file; only its contents change. Everything the old `main.c` contained has moved to `system.c` and `heartbeat.c`. Then add the two common sources to `CMakeLists.txt`, next to the selector.

   **File `Core/Src/main.c`** (replace everything in it):

   ```
   /* Core/Src/main.c — the same for every stage; never edited again */
   #include "stm32f4xx_hal.h"
   #include "system.h"
   #include "heartbeat.h"
   #include "app.h"

   int main(void)
   {
       HAL_Init();
       SystemClock_Config();
       heartbeat_init(250U);   /* toggle every 250 ms = 2 Hz blink */
       app_init();             /* provided by the selected stage */

       while (1) {
           app_loop();         /* provided by the selected stage */
       }
   }
   ```

   **In `CMakeLists.txt`**, after the selector:

   ```
   target_sources(${CMAKE_PROJECT_NAME} PRIVATE
       ${CMAKE_SOURCE_DIR}/Core/common/system.c
       ${CMAKE_SOURCE_DIR}/Core/common/heartbeat.c
   )
   ```

**Why the order inside `heartbeat_init()`.** A peripheral's registers ignore every write while its clock is off, so the clocks come first. The NVIC is enabled before the timer starts, so the first update interrupt has somewhere to go. Stages 1 and 2 bring up USART2 in exactly the same order: clocks, pins, peripheral, NVIC, start.

**Why the timer reads its own clock.** `hb_timer_clock_hz()` computes the prescaler from the real APB1 clock, so the blink rate stays correct if `SystemClock_Config()` changes later. The timer counts at 10 kHz, and `Period` converts milliseconds into ticks.

**Why auto-reload preload is on.** `heartbeat_set_period()` changes `ARR` while the timer runs. With preload enabled, the new value takes effect only at the next update event. Without it, shortening the period while the counter is already past the new `ARR` makes the counter run all the way to its maximum before it wraps (2^32 ticks, about 5 days for 32-bit TIM2 at 10 kHz, so the LED simply stops).

Verify on the board

rebuild (no reconfigure is needed, since `APP` did not change) and flash. LD2 blinks at 2 Hz: about 10 flashes in 5 seconds. Then, in `Core/app_0_blinky/app.c`, add `#include "stm32f4xx_hal.h"` and `#include "heartbeat.h"`, and put `HAL_Delay(5000U); heartbeat_set_period(1000U);` inside `app_init()`: after 5 seconds the blink must slow to 0.5 Hz. Remove those two lines afterwards.

### 0.DPrepare the serial terminal

Any serial terminal works: CoolTerm (graphical, the one we use in class), minicom or picocom. What matters is that it is ready and configured before Stage 1.

1. Plug in the Nucleo and run `ls /dev/ttyACM*`; you should see `/dev/ttyACM0`. If the terminal later reports `Permission denied`, your user is missing from the `dialout` group (see the udev section of the installation guide).
2. Configure the terminal for `/dev/ttyACM0` at 115200 baud, 8 data bits, no parity, 1 stop bit (8N1), no flow control, and connect. In CoolTerm these settings are under **Options → Serial Port**. A command-line alternative is picocom (`sudo apt install picocom`, then `picocom -b 115200 /dev/ttyACM0`; exit with `Ctrl-A` then `Ctrl-X`).
3. Find out what your Enter key sends: a carriage return (`\r`, 0x0D), a line feed (`\n`, 0x0A) or both (`\r\n`). In CoolTerm it is the **Enter Key Emulation** option under **Options → Terminal**; picocom sends `\r`. Write down your terminal's setting: Stage 2 accepts all three, but the Break it exercises depend on knowing it.

Most terminals do not show what you type unless local echo is enabled. You will see nothing until the board starts echoing in Stage 1.

Verify on the board

the terminal connects to `/dev/ttyACM0` without errors. Typing produces no output yet, which is correct: the board has no UART code.

Break it

In `Core/app_0_blinky/app.c`, add `#include "stm32f4xx_hal.h"` and `#include "system.h"`, put `HAL_Delay(3000U); Error_Handler();` inside `app_init()`, and flash. After 3 seconds LD2 freezes, either on or off. This is the heartbeat rule's "CPU stuck" signature: `Error_Handler()` disables interrupts, so the TIM2 interrupt can no longer toggle the LED. Remember this picture; it is how you will tell a stuck CPU from a broken UART in the next stages. Remove the two lines when you are done.

### Review questions

1. What error do you get, and at which stage of the build (compile or link), if `HAL_UART_MODULE_ENABLED` is defined but `stm32f4xx_hal_uart.c` is missing from CMake? And in the reverse case?
2. Why does each stage keep its own `USART2_IRQHandler` and UART callbacks inside its `app.c` instead of sharing them in `Core/common/`?
3. Why do we never move `Core/Src/main.c` or remove it from the CMake file the extension generates? What does the selector change instead?
4. At 115200 baud with 8N1 framing, how long does one byte take, and what is the maximum number of bytes per second?
5. Why must PA2 never be connected directly to pin 3 of a PC's DB9 serial port?
6. You changed `APP` in `.vscode/settings.json` but the old application still runs after flashing. What did you forget?
7. LD2 stops blinking and the terminal stays silent. What does the heartbeat rule tell you? What if LD2 keeps blinking?

Stage 1

## Polling

Stage 1 makes the board talk: it sends text with `HAL_UART_Transmit` and reads keys with `HAL_UART_Receive`. Both calls block, so the CPU waits inside them, and this stage shows exactly what that waiting costs.

### Goal

- USART2 is initialized by hand, in the same order as the heartbeat: clocks, pins, peripheral.
- The board prints a banner, a `tick` line every second, and a description of every key you press.
- You can see, on the board, the two weaknesses of polling: the loop freezes while it waits, and bytes are lost while it is busy.

Project layout at the end of Stage 1 (new: `app_1_polling/`):

```
<project>/
├── CMakeLists.txt              ← selector now lists: blinky polling
├── Core/
│   ├── Src/main.c              ← unchanged
│   ├── common/                 ← unchanged
│   ├── app_0_blinky/app.c
│   └── app_1_polling/app.c     ← Stage 1
└── ...
```

### New concepts

**The UART handle.** Like `TIM_HandleTypeDef` for the heartbeat, a `UART_HandleTypeDef` holds everything the HAL needs: `Instance` (which peripheral, `USART2`) and `Init` (baud rate, word length, stop bits, parity, direction, flow control, oversampling). `HAL_UART_Init()` turns `Init` into register values (UM1725 ch. 70, `HAL_UART_Init`).

**`HAL_UART_Init` calls `HAL_UART_MspInit`.** Just before writing the USART registers, `HAL_UART_Init()` calls the weak, empty `HAL_UART_MspInit()`. We do not use that hook until Stage 3, so the clocks and pins must already be configured when `HAL_UART_Init()` runs. That is the same rule as in `heartbeat_init()`: clocks first.

**Blocking calls.** `HAL_UART_Transmit(&huart2, data, size, timeout)` returns only when every byte has left the shift register, or when `timeout` milliseconds have passed. `HAL_UART_Receive(&huart2, buffer, size, timeout)` returns when `size` bytes have arrived (`HAL_OK`) or when the timeout expires (`HAL_TIMEOUT`). The timeout is counted with `HAL_GetTick()`, so it needs the SysTick that `HAL_Init()` started. `HAL_MAX_DELAY` means "wait forever".

**The receiver holds one byte.** The USART has a single receive data register. If a second byte finishes arriving before the CPU reads the first one, the hardware raises the overrun flag and the new byte is lost. With polling, the CPU reads only while it sits inside `HAL_UART_Receive`. Every millisecond spent elsewhere (printing, computing) is a window where incoming bytes can be dropped.

### C language notes

Four details of C appear in this stage's code. None of them is specific to the STM32: you will meet them in every program from now on.

**Unsigned constants: `0U`, `100U`, `0x20U`.** A number written alone, such as `100`, is an `int`, a signed integer. The suffix `U` tells the compiler that the constant is unsigned (`unsigned int`), and it works the same in hexadecimal (`0x20U`). Almost every value in this code is unsigned: register contents, sizes, counters and times in milliseconds (`uint8_t`, `uint16_t`, `uint32_t`). When one expression mixes signed and unsigned values, C silently converts one of them, with surprising results: `-1 < 1U` is false, because `-1` becomes the unsigned value 4 294 967 295. Writing `U` keeps both sides of every operation of the same kind, and coding standards such as MISRA C require it. Related suffixes are `L` (long) and `UL` (unsigned long).

**Casts: `(type)value`.** A type written in parentheses before a value converts the value to that type. This stage uses three:

- `(uint16_t)strlen(text)`: `strlen()` returns a `size_t`, but `HAL_UART_Transmit()` takes the length as a `uint16_t`. The cast makes the conversion visible, and you take responsibility that the value fits in 16 bits.
- `(const uint8_t *)text`: the text is a pointer to `char`, and the HAL expects a pointer to bytes. The bytes in memory do not change; only the type the compiler sees does.
- `(unsigned long)tick_count`: makes the argument match the `%lu` conversion of `snprintf()` (see below).

**`(void)` in front of a call.** `HAL_UART_Transmit()` returns a status (`HAL_OK`, `HAL_TIMEOUT`, ...). Writing `(void)HAL_UART_Transmit(...)` converts that result to "nothing". It tells the reader, and any tool that checks the code, that the value is ignored on purpose. Without the cast the line compiles the same, but nobody can tell whether the check was forgotten. Rule 7 of the "Power of 10" asks you to check every return value, or to discard it explicitly like this. The same cast on a name, `(void)param;`, marks a function parameter that is unused on purpose and silences the compiler's "unused parameter" warning.

**How `snprintf()` builds a line of text.** `snprintf(buffer, size, format, ...)` works like `printf()`, but writes into a character array instead of a screen.

- `buffer` and `size` say where to write and how many bytes fit. It writes at most `size - 1` characters and always adds the final `'\0'`. Pass `sizeof buffer`, so the size can never be wrong.
- `format` is copied character by character, except for the conversions that start with `%`. Each conversion is replaced by the next argument, in order.
- It returns how many characters the complete text needs, without the `'\0'`. A result equal to or larger than `size` means the text was cut.

| Conversion | Argument type | Example | Result |
| --- | --- | --- | --- |
| `%d` | `int` | `"%d", -5` | `-5` |
| `%u` | `unsigned int` | `"%u ms", 50U` | `50 ms` |
| `%lu` | `unsigned long` | `"%lu", (unsigned long)1234U` | `1234` |
| `%ld` | `long` | `"%ld", -7L` | `-7` |
| `%X` | `unsigned int`, in hexadecimal | `"0x%X", 255U` | `0xFF` |
| `%02X` | the same, at least 2 digits, filled with `0` | `"0x%02X", 13U` | `0x0D` |
| `%c` | one character | `"'%c'", 'a'` | `'a'` |
| `%s` | a C string, printed up to its `'\0'` | `"[%s]", "hi"` | `[hi]` |
| `%%` | none: prints one `%` | `"100%%"` | `100%` |

The argument must match its conversion, because `snprintf()` cannot check types while the program runs. A `uint32_t` is an `unsigned long` on the STM32 but an `unsigned int` on a PC, so the code casts it to `(unsigned long)` and uses `%lu`, which is right on both. GCC warns about many mismatches (`-Wformat`): read those warnings.

`\r` and `\n` are not conversions. They are escape sequences that the compiler turns into one character each: carriage return (0x0D) and line feed (0x0A). A terminal needs both, `\r\n`, to start a new line at the left margin.

One limit to remember: the small C library used by most STM32 projects (newlib-nano) leaves out `%f` to save flash, so a `float` prints as nothing. Print values as integers instead, for example millivolts with `%lu`.

### 1.AAdd the stage to the build

1. Create the folder `Core/app_1_polling/` and copy `Core/app_0_blinky/app.c` into it, unchanged. It is a placeholder for now.
2. In `CMakeLists.txt`, add the new name to the list and one directory line:

   ```
   set_property(CACHE APP PROPERTY STRINGS blinky polling)

   set(APP_DIR_blinky  ${CMAKE_SOURCE_DIR}/Core/app_0_blinky)
   set(APP_DIR_polling ${CMAKE_SOURCE_DIR}/Core/app_1_polling)
   ```
3. In `.vscode/settings.json`, change the item to `-DAPP=polling`, then run **CMake: Configure** and build.

Verify on the board

the CMake output shows `>>> Building APP = polling`, the build succeeds, and LD2 blinks at 2 Hz after flashing. Nothing else happens yet.

### 1.BInitialize USART2 and print a banner

1. Replace `Core/app_1_polling/app.c` with the version below. Read `uart2_init()` from top to bottom: it follows the same order as `heartbeat_init()`.

   **File `Core/app_1_polling/app.c`:**

   Picture of Core/app_1_polling/app.c: type it in yourself

   Picture of the code: type it in yourself.
2. Build and flash, with the terminal connected.
3. Press the black RESET button (B2) on the Nucleo.

Verify on the board

the terminal shows `Stage 1: polling. Type something.` after every reset, and LD2 keeps blinking. If you see garbage characters instead, the baud rate in the terminal and in `Init.BaudRate` do not match, or `SystemClock_Config()` is not the clock you think it is.

### 1.CEcho keys and print a tick

1. Replace the empty `app_loop()` with the version below, and add the two new defines next to `TX_TIMEOUT_MS`.

   **In `Core/app_1_polling/app.c`:**

   Picture of the new app_loop() in Core/app_1_polling/app.c: type it in yourself

   Picture of the code: type it in yourself.
2. Build and flash.
3. Type a few keys slowly, then press Enter.

Verify on the board

a `tick N at T ms` line appears every second, with `T` growing by about 1000. Every key you type produces one `rx:` line, for example `rx: 'a' 0x61`. Enter shows as `rx: '.' 0x0D` (and `0x0A` if your terminal sends `\r\n`): this is the line ending you wrote down in Checkpoint 0.D.

**Why print the time in the tick line.** The time is the evidence for the Break it exercise: when the loop is blocked, the tick lines stop, and the next one shows a jump in `T` much larger than 1000 ms.

**Why `snprintf` and not `sprintf`.** `snprintf` receives the size of `msg` and never writes past it. `sprintf` writes as many characters as the format produces, and a long value silently overwrites whatever sits after `msg` on the stack.

Break it

Two experiments, one after the other.

First, change `RX_TIMEOUT_MS` to `HAL_MAX_DELAY` and flash. The tick lines stop: `app_loop()` now waits forever inside `HAL_UART_Receive` until a key arrives. LD2 keeps blinking, because the heartbeat runs from its own interrupt: the heartbeat rule says the CPU is alive and only the loop is stuck. Press a key and look at the next tick line: `T` has jumped by the time you waited. Put `RX_TIMEOUT_MS` back to `10U`.

Second, copy the text `0123456789` and paste it into the terminal window in one go. Count the `rx:` lines: only a few of the 10 characters come back. Each `rx:` line is 14 characters, which takes about 1.2 ms to transmit at 115200 baud, while a new pasted character arrives every 0.087 ms. During each transmission the receiver overruns and characters are dropped. Stage 2 fixes this with an interrupt that catches every byte, whatever the main loop is doing.

### Review questions

1. In `uart2_init()`, why must `__HAL_RCC_USART2_CLK_ENABLE()` come before `HAL_UART_Init()`? What would happen if the order were reversed?
2. `HAL_UART_Init()` calls `HAL_UART_MspInit()`. Why does the UART still work in this stage, even though we never wrote that function?
3. What does `HAL_UART_Receive` return when no key is pressed during `RX_TIMEOUT_MS`, and how does `app_loop()` use that value?
4. With `RX_TIMEOUT_MS = HAL_MAX_DELAY`, the tick lines stop but LD2 keeps blinking. Explain both observations.
5. In the paste experiment, about how many characters can arrive while one `rx:` line is being transmitted? Show the calculation.
6. Why is `huart2` declared `static`? If two `app.c` files were compiled together by mistake, which names would clash at link time, and which would not?

Stage 2

## Interrupt and first commands

Stage 2 stops losing bytes. An interrupt catches every byte the moment it arrives and stores it in a ring buffer, and the main loop takes bytes out whenever it has time. On top of that, the main loop assembles lines and runs the first commands: `help`, `info`, `blink <ms>` and `echo <text>`.

### Goal

- USART2 receives by interrupt, one byte per interrupt, and no pasted character is lost.
- Typed characters are echoed, and Enter ends a line, whatever line ending the terminal sends.
- A hardware-independent parser splits a line into a command and its arguments, and a command module answers.
- A reception error never silences the UART for good.

Project layout at the end of Stage 2 (new: `app_2_interrupt/`, `cmd_parser`, `commands`):

```
<project>/
├── CMakeLists.txt              ← selector: blinky polling interrupt; two new common sources
├── Core/
│   ├── Src/main.c              ← unchanged
│   ├── common/
│   │   ├── app.h, system.c/.h, heartbeat.c/.h
│   │   ├── cmd_parser.c/.h     ← splits a line into words; no hardware, compiles on a PC
│   │   └── commands.c/.h       ← what each command does
│   ├── app_0_blinky/app.c
│   ├── app_1_polling/app.c
│   └── app_2_interrupt/app.c   ← Stage 2
└── ...
```

### New concepts

**Reception by interrupt.** `HAL_UART_Receive_IT(&huart2, &rx_byte, 1)` returns at once. It turns on the USART's receive interrupt and lets the hardware work. When the byte arrives, the CPU jumps to `USART2_IRQHandler()`, which calls `HAL_UART_IRQHandler()`. The HAL copies the byte into `rx_byte` and calls `HAL_UART_RxCpltCallback()`, still in interrupt context (UM1725 ch. 70, `HAL_UART_Receive_IT`). One call receives one batch only, so the callback must ask for the next byte every time.

**Two switches.** For an interrupt to reach the CPU, two switches must be on, as in the timer recipe: the peripheral must be allowed to request it, and the NVIC must accept it. `HAL_UART_Receive_IT()` turns on the first one (the receive and error interrupts inside USART2). `HAL_NVIC_EnableIRQ(USART2_IRQn)` turns on the second.

**Priorities.** At 115200 baud a byte arrives every 86.8 µs, and the receive register holds only one. USART2 therefore gets priority 2, more urgent than the heartbeat's 3: a blink that starts a few microseconds late is invisible, a byte read late is lost.

**The ring buffer.** The interrupt (producer) writes bytes at `rx_head`, and `app_loop()` (consumer) reads them at `rx_tail`. Each index is written by one side only, and a 16-bit store is a single instruction on the Cortex-M4, so neither side can see a half-written value. `volatile` makes the compiler read both indices from memory every time. With a size that is a power of two, `& (RX_RING_SIZE - 1U)` wraps an index back to 0. One slot always stays empty, so that "full" (`next == rx_tail`) and "empty" (`rx_tail == rx_head`) look different.

**Errors stop reception.** When a byte arrives before the previous one was read, the USART sets the overrun flag. The HAL then aborts the reception and calls `HAL_UART_ErrorCallback()`. If that callback does not start a new reception, the UART stays deaf forever, while everything else keeps running. Framing and noise errors are reported through the same callback, but reception keeps running after them; restarting it then returns `HAL_BUSY`, which is harmless.

**Commands without function pointers.** The parser maps the first word to an `enum` value through a table, and `commands_execute()` uses a `switch` to call the right handler. Every call is direct and visible to the compiler and to a static analyzer, as rule 9 of NASA's "Power of 10" asks.

### C language notes

**A string is an array of characters that ends with `'\0'`.** C has no string type. What C calls a string is an array of `char` in which the text is followed by the null character, written `'\0'`. Its value is 0; it is not the digit `'0'`, which is 0x30. Every string function (`strlen()`, `strcmp()`, `snprintf()` with `%s`, and our parser) starts at the first character and walks forward until it finds a `'\0'`. That byte is the only way a function knows where the text ends.

Four consequences show up in this stage's code:

- A string literal such as `"hi"` takes 3 bytes, because the compiler adds the `'\0'` for you.
- The array needs one byte more than the longest text it will hold. That is why the line buffer is `line[LINE_MAX_LEN + 1U]`.
- Bytes received from the UART do not come with a `'\0'`. `line_execute()` writes it, `line[line_len] = '\0';`, before it hands the line to any string function. Without it, `strcmp()` would keep reading past the typed characters into whatever follows in memory (leftovers of an earlier, longer line, or other variables), and the command would not match.
- `sizeof line` is the size of the whole array and never changes. `strlen(line)` counts only the characters before the first `'\0'`.

### 2.AAdd the stage to the build

1. Create `Core/app_2_interrupt/` and copy `Core/app_1_polling/app.c` into it, unchanged.
2. In `CMakeLists.txt`, add the name to the list and one directory line:

   ```
   set_property(CACHE APP PROPERTY STRINGS blinky polling interrupt)

   set(APP_DIR_interrupt ${CMAKE_SOURCE_DIR}/Core/app_2_interrupt)
   ```
3. Change the item in `.vscode/settings.json` to `-DAPP=interrupt`, run **CMake: Configure**, build and flash.

Verify on the board

the CMake output shows `>>> Building APP = interrupt`, and the board behaves exactly like Stage 1: banner, tick lines and `rx:` lines.

### 2.BReceive by interrupt into a ring buffer

1. Rewrite `Core/app_2_interrupt/app.c` following the picture below. In `uart2_init()`, keep steps 1 to 3 exactly as they are in the copy from Stage 1, and add step 4. The tick lines are gone: from now on LD2 alone shows that the CPU is alive.

   **File `Core/app_2_interrupt/app.c`:**

   Picture of Core/app_2_interrupt/app.c, Checkpoint 2.B: type it in yourself

   Picture of the code: type it in yourself.
2. Build and flash.
3. Repeat the paste experiment from Stage 1: paste `0123456789` in one go.

Verify on the board

all ten characters come back, one `rx:` line each, in order. In Stage 1 most of them were lost. The interrupt stored every byte in the ring while `app_loop()` was busy transmitting.

**Why `rx_byte` is not `volatile`.** It is written by the HAL inside the interrupt and read only by `HAL_UART_RxCpltCallback()`, which runs in the same interrupt, right after. The main loop never touches it. The two ring indices are different: one side writes them and the other side reads them, so they must be `volatile`.

### 2.CAssemble lines

1. Add the line buffer and its two functions to `Core/app_2_interrupt/app.c`, next to the other `static` variables and prototypes, and change part 1 of `app_loop()` as shown.

   **In `Core/app_2_interrupt/app.c`:**

   Picture of the line assembly added to Core/app_2_interrupt/app.c, Checkpoint 2.C: type it in yourself

   Picture of the code: type it in yourself.
2. Add a prompt at the end of the banner in `app_init()`: change the banner to `"\r\nStage 2: interrupt reception.\r\n> "`.
3. Build and flash. Type `hello world` and press Enter. Then type a line of more than 63 characters.

Verify on the board

each character appears as you type it, and Enter prints `line: 'hello world'` and a new `>` prompt. Only one `line:` appears per Enter, whether your terminal sends `\r`, `\n` or `\r\n`. An empty Enter prints only a new prompt, and the long line answers `error: line too long`.

If it fails

Two typing mistakes are common in this checkpoint, and each one has a clear symptom.

- Each new line still contains the previous ones (`line: 'hellohello again'`), and after a few lines every line is "too long". `line_execute()` does not empty the line. Check that `line_len = 0U;` and `line_too_long = false;` are at the end of the function, outside the `if`/`else`, so they run in every case.
- Every Enter prints two prompts, or a long line reports its error twice. The test for the second half of `\r\n` is wrong: it must look at `previous_byte`, as in `if ((new_byte == '\n') && (previous_byte == '\r'))`, not at `new_byte` twice. A compiler warning that `previous_byte` is set but not used points at the same mistake. Do not silence it with `(void)previous_byte;`: fix the condition.

**Why the line ending is handled like this.** `\r` and `\n` both end a line, so every terminal works. A `\n` right after a `\r` is the second half of a Windows-style `\r\n`, already handled, so it is skipped instead of producing a second, empty line.

### 2.DParse and run commands

1. Create the parser, two new files. The header is the interface; type the `.c` file from the picture.

   **File `Core/common/cmd_parser.h`:**

   ```
   /* Core/common/cmd_parser.h — split a text line into a command and its arguments */
   #ifndef CMD_PARSER_H
   #define CMD_PARSER_H

   #include <stdbool.h>
   #include <stdint.h>

   #define CMD_MAX_ARGS  4U

   typedef enum {
       CMD_HELP,
       CMD_INFO,
       CMD_BLINK,
       CMD_ECHO,
       CMD_UNKNOWN
   } cmd_id_t;

   typedef struct {
       cmd_id_t    id;                    /* which command; CMD_UNKNOWN if not in the table */
       const char *name;                  /* the first word, as typed */
       uint8_t     argc;                  /* number of arguments after the name */
       const char *argv[CMD_MAX_ARGS];    /* the arguments, each one ending in '\0' */
       bool        too_many_args;
   } cmd_t;

   /* Splits 'line' in place: separators become '\0'. Returns false for an empty line. */
   bool cmd_parse(char *line, cmd_t *cmd);

   #endif
   ```

   **File `Core/common/cmd_parser.c`:**

   Picture of Core/common/cmd_parser.c: type it in yourself

   Picture of the code: type it in yourself.
2. Create the command module, two more files, and add both `.c` files to `CMakeLists.txt`, next to the other common sources.

   **File `Core/common/commands.h`:**

   ```
   /* Core/common/commands.h — what each command does */
   #ifndef COMMANDS_H
   #define COMMANDS_H

   #include <stddef.h>
   #include "cmd_parser.h"

   /* Runs 'cmd' and writes the answer (one line, no line ending) into 'reply'. */
   void commands_execute(const cmd_t *cmd, char *reply, size_t reply_size);

   #endif
   ```

   **File `Core/common/commands.c`:**

   Picture of Core/common/commands.c: type it in yourself

   Picture of the code: type it in yourself.

   **In `CMakeLists.txt`:**

   ```
   target_sources(${CMAKE_PROJECT_NAME} PRIVATE
       ${CMAKE_SOURCE_DIR}/Core/common/system.c
       ${CMAKE_SOURCE_DIR}/Core/common/heartbeat.c
       ${CMAKE_SOURCE_DIR}/Core/common/cmd_parser.c
       ${CMAKE_SOURCE_DIR}/Core/common/commands.c
   )
   ```
3. In `Core/app_2_interrupt/app.c`, add the two includes and replace `line_execute()` with the version below. Build and flash.

   **In `Core/app_2_interrupt/app.c`:**

   Picture of the new line_execute() in Core/app_2_interrupt/app.c, Checkpoint 2.D: type it in yourself

   Picture of the code: type it in yourself.

Verify on the board

try each line below and compare the answers.

| You type | The board answers |
| --- | --- |
| `help` | `commands: help, info, blink <ms>, echo <text>` |
| `info` | `uptime ... ms, blink 250 ms` |
| `blink 1000` | `ok: blink 1000 ms`, and LD2 slows down |
| `blink 10` | `error: blink accepts 50 to 5000 ms`, and LD2 does not change |
| `blink abc` | `error: 'abc' is not a number` |
| `echo two words` | `two words` |
| `reboot` | `error: unknown command 'reboot' (type help)` |
| `echo a b c d e` | `error: too many arguments` |

**How `cmd_echo()` builds its answer.** It writes one word at a time, each one right after the previous, at `&reply[used]`; `used` counts the characters already in `reply`. `snprintf()` returns how many characters it handled for that piece, without the final `'\0'`, and that number is added to `used`. For `echo two words` (`size` = 96):

| Step | Writes at | Room left | Writes | Returns | Used after | Reply now |
| --- | --- | --- | --- | --- | --- | --- |
| start |  |  | `'\0'` |  | 0 | `""` |
| `i = 0` | `&reply[0]` | 96 | `"two"` | 3 | 3 | `"two"` |
| `i = 1` | `&reply[3]` | 93 | `" words"` | 6 | 9 | `"two words"` |

Each piece overwrites the `'\0'` of the previous one, so the words join into one string. If a piece does not fit, `snprintf()` returns a number equal to or larger than the room left: the loop stops there, and `reply` is still a complete, shorter string.

**Why three layers.** `app.c` moves bytes (the transport), `cmd_parser.c` turns a line into words (the parser) and `commands.c` decides what to do (the application). Stages 3 and 4 replace only the transport; the parser and the commands stay exactly as they are. The parser contains no hardware at all, so you can also compile it with `gcc` on your PC and test it with a small `main()`.

Break it

First, provoke an overrun. Add the block below at the start of `app_loop()`. Every 5 seconds it disables all interrupts for a moment, so incoming bytes have nowhere to go.

**In `app_loop()`, temporarily:**

```
static uint32_t last_stall_ms = 0U;

if ((HAL_GetTick() - last_stall_ms) >= 5000U) {    /* BREAK IT: remove afterwards */
    last_stall_ms = HAL_GetTick();
    __disable_irq();                              /* no interrupt can run now */
    for (volatile uint32_t i = 0U; i < 1000000U; i++) {
    }
    __enable_irq();
}
```

Flash it, then hold a key down for several seconds so the terminal keeps sending. Every 5 seconds a line such as `[uart error 0x08, reception restarted]` appears (0x08 is `HAL_UART_ERROR_ORE`, the overrun), a few characters are missing, and typing goes on working. LD2 also hesitates during each stall, because the heartbeat's interrupt has to wait too.

Second, remove the recovery. In `HAL_UART_ErrorCallback()`, comment out the call to `uart2_start_rx()` and flash again. After the first overrun the board stops echoing anything, for good, while LD2 keeps blinking. The heartbeat rule says it: the CPU is alive, the UART path is broken. This is the "program that suddenly stops working" from the original conversation. Restore the call and delete the stall block when you are done.

### Review questions

1. Why must `HAL_UART_Receive_IT()` be called again inside `HAL_UART_RxCpltCallback()`? What happens after the first byte if it is not?
2. Name the two switches that must be on for USART2 to interrupt the CPU, and the line of code that turns on each one.
3. The interrupt and `app_loop()` share the ring buffer without disabling interrupts. Why is that safe here? What would break if both sides wrote `rx_head`?
4. Why does USART2 get a more urgent priority (2) than the heartbeat (3)?
5. Your terminal sends `\r\n`. Trace what `line_add_byte()` does with each of the two bytes.
6. What does `cmd_parse()` produce for `blink 500` (extra spaces), and why does `blink 10` fail? Where is that limit defined?
7. In the second Break it experiment, why does LD2 keep blinking while the terminal stays silent?
8. Optional exercise: make `line_add_byte()` understand Backspace (0x08 or 0x7F). It should remove the last character from `line[]` and erase it on the screen by sending `"\b \b"`.

Stage 3

## DMA and the IDLE line

Stage 3 hands reception to the DMA controller. The DMA copies every byte from USART2 into a buffer without the CPU, and the IDLE line tells the CPU when a burst has ended. The CPU now wakes up once per burst instead of once per byte. This stage only prints each burst; the commands come back in Stage 4, on top of a safer buffer scheme.

### Goal

- USART2 reception is served by DMA1, stream 5, channel 4, and the CPU gets one event per burst.
- `HAL_UART_MspInit()` gathers all the hardware around USART2 in one function, called by the HAL.
- The events "line idle" (IDLE) and "buffer full" (TC) are told apart, and the half-transfer event (HT) is switched off.
- You can see the two limits of a single buffer: it is overwritten while you read it, and a long burst is split.

Project layout at the end of Stage 3 (new: `app_3_dma_idle/`):

```
<project>/
├── CMakeLists.txt              ← selector: blinky polling interrupt dma_idle
├── Core/
│   ├── Src/main.c              ← unchanged
│   ├── common/                 ← unchanged (the parser waits for Stage 4)
│   ├── app_0_blinky/app.c
│   ├── app_1_polling/app.c
│   ├── app_2_interrupt/app.c
│   └── app_3_dma_idle/app.c    ← Stage 3
└── ...
```

### New concepts

**DMA.** The DMA controller (Direct Memory Access) copies data between a peripheral and memory by itself. You tell it where to read (the USART2 data register, always the same address), where to write (a buffer, one position further each time) and how many items to move. Each time USART2 has a byte ready, it sends a request, and the DMA moves that byte. The CPU does nothing. In Stage 2 the CPU took one interrupt per byte; now it takes one per burst.

**Streams and channels.** The STM32F411 has two DMA controllers, DMA1 and DMA2. Each one has 8 streams, and each stream picks one of 8 request channels. The pairing is fixed by the hardware: USART2_RX is DMA1, stream 5, channel 4 (USART2_TX, used in Stage 4, is stream 6, channel 4). You find these pairs in the DMA1 request mapping table of the reference manual (RM0383).

**The IDLE line.** After the last byte of a burst, the RX line stays high. When it has stayed high for one whole frame (86.8 µs at 115200 baud), USART2 raises the IDLE flag: "the sender paused". `HAL_UARTEx_ReceiveToIdle_DMA(&huart2, buffer, size)` starts the DMA and turns on the IDLE interrupt. The reception ends at the first IDLE, or when the buffer is full, whichever comes first (UM1725 ch. 70, `HAL_UARTEx_ReceiveToIdle_DMA`).

**Three events, one callback.** The HAL reports the end of a block through `HAL_UARTEx_RxEventCallback(huart, Size)`, where `Size` is the number of bytes now in the buffer. Three different events call it, and `HAL_UARTEx_GetRxEventType()` says which one:

| Event | Meaning | Does it stop the reception? |
| --- | --- | --- |
| `HAL_UART_RXEVENT_IDLE` | the line went quiet before the buffer was full | yes |
| `HAL_UART_RXEVENT_TC` | transfer complete: the buffer is full | yes |
| `HAL_UART_RXEVENT_HT` | half transfer: the buffer is half full | no |

The HAL switches HT on by itself every time a reception starts. We want whole blocks only, so `uart2_start_rx()` switches it off again right after each start, with `__HAL_DMA_DISABLE_IT(&hdma_usart2_rx, DMA_IT_HT)`. Because IDLE and TC stop the reception, the callback must start a new one each time, as in Stage 2.

**Two interrupt handlers.** The IDLE flag and the reception errors belong to USART2, so they arrive through `USART2_IRQHandler()`. "Buffer full" and DMA errors belong to the DMA stream, so they arrive through `DMA1_Stream5_IRQHandler()`, which passes them to `HAL_DMA_IRQHandler()`. Both handlers are needed, and both names must match the vector table exactly.

**`HAL_UART_MspInit()`.** The hardware around USART2 now has four parts: clocks, pins, a DMA stream and two interrupts, and the order matters. The DMA clock must run before `HAL_DMA_Init()` writes the stream registers, or the settings are silently lost. `HAL_UART_Init()` calls `HAL_UART_MspInit()` at the right moment, just before it writes the USART registers. Until now the HAL's empty `__weak` version ran; from this stage on we write our own and put the four parts in it, in order. `uart2_init()` keeps only the handle settings. `__HAL_LINKDMA()` connects the two handles both ways, so the UART handle knows its DMA stream and the DMA handle knows its UART.

**The DMA handle must live as long as the program.** `__HAL_LINKDMA()` stores the address of `hdma_usart2_rx` inside `huart2`, and the HAL uses it in every interrupt. That is why the handle is a `static` variable at file level. Declared inside `HAL_UART_MspInit()`, it would disappear when the function returns, and the HAL would keep using a dead address.

**Claiming an event.** The callback writes three variables: the size, the type and the flag `rx_event_ready`. `app_loop()` reads the first two and clears the flag with interrupts switched off for a few instructions (`__disable_irq()` ... `__enable_irq()`). A new event can therefore never change the size after the loop has read it but before it has read the type.

### C language notes

**Lifetime of a variable.** A variable declared inside a function (a local variable) lives on the stack only while the function runs. When the function returns, its memory is reused by the next call. A variable declared outside any function, or declared `static`, lives for the whole program. Any address you hand to the hardware or to the HAL for later use, such as a DMA buffer or a DMA handle, must point to a variable of the second kind.

**Writing a result into the caller's array.** `event_name()` does not return the name. `print_block()` lends it an array, `name`, and the function writes the word into it, as `rx_ring_get()` writes into `*byte_to_get` in Stage 2. The array belongs to the caller, so it still exists after `event_name()` returns.

### 3.AAdd the stage to the build

1. Create `Core/app_3_dma_idle/` and copy `Core/app_2_interrupt/app.c` into it, unchanged.
2. In `CMakeLists.txt`, add the name to the list and one directory line:

   ```
   set_property(CACHE APP PROPERTY STRINGS blinky polling interrupt dma_idle)

   set(APP_DIR_dma_idle ${CMAKE_SOURCE_DIR}/Core/app_3_dma_idle)
   ```
3. Change the item in `.vscode/settings.json` to `-DAPP=dma_idle`, run **CMake: Configure**, build and flash.

Verify on the board

the CMake output shows `>>> Building APP = dma_idle`, and the board behaves exactly like Stage 2. The DMA driver is already in the build because the timer driver needs it, so nothing else changes.

### 3.BReceive by DMA until the line goes idle

1. Rewrite `Core/app_3_dma_idle/app.c` following the picture below. The stage starts from a new structure: there is no ring buffer and no line assembly, and the hardware setup moves into `HAL_UART_MspInit()`.

   **File `Core/app_3_dma_idle/app.c`:**

   Picture of Core/app_3_dma_idle/app.c: type it in yourself

   Picture of the code: type it in yourself.
2. Build and flash.
3. Type a few keys slowly. Then copy `hello world` and paste it in one go, and press Enter.

Verify on the board

each key you type arrives as its own block, for example `[IDLE 1 bytes] 'a'`: between two keystrokes the line is quiet for far longer than 86.8 µs. The pasted text arrives as one block, `[IDLE 11 bytes] 'hello world'`, and Enter shows as `'.'` (or two of them with `\r\n`). LD2 keeps blinking.

If it fails

two symptoms are typical in this checkpoint.

- Nothing arrives at all, or only the first block. Check that `uart2_start_rx()` is called both in `app_init()` and in the callback, and that the callback is named exactly `HAL_UARTEx_RxEventCallback`. A misspelled callback compiles without complaint: the HAL keeps calling its own empty version.
- Still no block arrives after those checks. Check that `__HAL_RCC_DMA1_CLK_ENABLE()` comes before `HAL_DMA_Init()` in `HAL_UART_MspInit()`: a DMA stream whose clock is off ignores every setting, so it never moves a byte.

### 3.CLong bursts and error recovery

1. Paste a 40-character text in one go, for example `0123456789abcdefghijklmnopqrstuvwxyzABCD`.
2. Disconnect the terminal, set it to 9600 baud, connect again and type a few keys. The board still listens at 115200, so these frames arrive with the wrong timing.
3. Set the terminal back to 115200 baud and type again.

Verify on the board

the 40-character paste arrives as two blocks: `[TC 32 bytes]` with the first 32 characters, then `[IDLE 8 bytes]` with the rest. The buffer filled up before the line went quiet, so the burst was split. At 9600 baud you see garbage and one or more lines such as `[uart error 0x04, reception restarted]` (0x04 is a framing error, 0x02 noise; the HAL can report several at once). Back at 115200, reception works again: in DMA mode every error stops the reception, and `HAL_UART_ErrorCallback()` started it again.

**Why the split matters.** A block ends when the line pauses or when the buffer is full, not when a command ends. If each block were parsed on its own, a command cut in two would reach the parser as two broken pieces. Stage 4 avoids that by feeding every block, byte by byte, into the line assembler from Stage 2, which puts the command back together.

Break it

First, process slowly. In `app_loop()`, add a 2-second delay right after the event is claimed:

**In `app_loop()`, temporarily:**

```
__enable_irq();

HAL_Delay(2000U);          /* BREAK IT: remove afterwards */
print_block(type_aux, size_aux);
```

Flash it, paste `hello`, and within 2 seconds press `x`. The board prints `[IDLE 5 bytes] 'xello'`, then `[IDLE 1 bytes] 'x'`. While the loop was waiting, the DMA was already filling the same buffer again from position 0, and the `x` overwrote the `h` before it was printed. Press two keys within the 2 seconds and one event disappears completely: there is room for one announced event only. This is the problem Stage 4 solves with two buffers. Remove the delay.

Second, forget the half-transfer event. In `uart2_start_rx()`, comment out the `__HAL_DMA_DISABLE_IT(...)` line, flash, and paste the 26 letters `abcdefghijklmnopqrstuvwxyz`. Two blocks appear: `[HT 16 bytes] 'abcdefghijklmnop'`, then `[IDLE 26 bytes] 'abcdefghijklmnopqrstuvwxyz'`. The first half is printed twice, because HT does not stop the reception: the restart in the callback is refused with `HAL_BUSY`, and the IDLE block counts from the start of the buffer again. Put the line back.

Third, misspell a handler. Rename `DMA1_Stream5_IRQHandler` to `DMA1_Stream5_IRQHandle` (one letter less) and flash. It builds without errors, and typing still works. Now paste the 40-character text: LD2 stops blinking, and the board does not answer anymore. The full buffer raised the DMA interrupt, the vector table found no function with the right name, and the CPU went to the startup file's `Default_Handler`, an endless loop. The heartbeat rule says it: the CPU is stuck. Typing kept working because an IDLE block stops the DMA without raising its interrupt. Fix the name.

### Review questions

1. You paste `hello world` and Enter (12 bytes). How many interrupts does the CPU take in Stage 2, and how many in Stage 3?
2. Which DMA controller, stream and channel serve USART2_RX, and where in the documentation do you find that pair?
3. What does the IDLE event mean on the wire, and how long after the last byte does it happen at 115200 baud?
4. Why is HT switched off after every call to `HAL_UARTEx_ReceiveToIdle_DMA()`, and not once in `uart2_init()`?
5. Why must `hdma_usart2_rx` be a `static` variable at file level, and not a local variable of `HAL_UART_MspInit()`?
6. Typing gives one block per key, but pasting gives one block per text. Why?
7. Explain the `'xello'` of the first Break it experiment. What would you need so that the loop can read one block while the DMA fills another?
8. In the third experiment, why does the board build and run normally until the buffer fills, and why does LD2 then stop?

Stage 4

## Ping-pong buffers, DMA transmission and commands

Stage 4 is the final design. Reception uses two blocks in turn, so the DMA never writes into the block the program is reading. Transmission also goes through DMA, so sending a reply no longer stops the program. On top of that, the line assembler, the parser and the commands from Stage 2 come back unchanged.

### Goal

- Two reception blocks, A and B, with a clear owner at every moment: the DMA side or `app_loop()`.
- When both blocks are busy, reception pauses and the loss is reported: data may be lost, but it is never corrupted.
- Text is sent by DMA from a buffer that nobody touches while it is being sent, so `uart2_send_text()` returns at once.
- Commands work again, even when one command arrives split across two blocks.

Project layout at the end of Stage 4 (new: `app_4_pingpong/`):

```
<project>/
├── CMakeLists.txt              ← selector: blinky polling interrupt dma_idle pingpong
├── Core/
│   ├── Src/main.c              ← unchanged
│   ├── common/                 ← unchanged: cmd_parser and commands come back as they are
│   ├── app_0_blinky/app.c
│   ├── app_1_polling/app.c
│   ├── app_2_interrupt/app.c
│   ├── app_3_dma_idle/app.c
│   └── app_4_pingpong/app.c    ← Stage 4
└── ...
```

### New concepts

**Ping-pong: two blocks, one owner each.** Stage 3 failed because the DMA and `app_loop()` used the same buffer. Now there are two blocks, A and B, and each block has a flag, `ready`. While `ready` is false, the block belongs to the DMA side: the DMA may fill it. When the callback sets `ready` to true, the block belongs to `app_loop()`, and the DMA side does not touch it again until `app_loop()` sets `ready` back to false. The callback then receives into the other block, if that one is free.

**When both blocks are busy.** If a second block fills up while `app_loop()` is still working on the first, there is no free block left. The callback does not overwrite anything: it sets `rx_paused`, counts the event and stops. Bytes that arrive during the pause are lost. When `app_loop()` gives its block back, it sees the pause and starts the reception again. Compare this with Stage 3: there the data was silently changed (`'xello'`); here it is either intact or missing, and the program says so.

**Giving a block back.** When `app_loop()` has finished with a block, it does two things together: it sets `ready` to false and reads `rx_paused`. Interrupts are off during those few instructions. Without that, the callback could run in between: it would see the block still busy and pause, right after `app_loop()` had decided that no restart was needed, and the reception would stay paused forever.

**Blocks are not lines.** A block ends at a pause on the wire or when it is full; a line ends with Enter. `app_loop()` therefore feeds every byte of a block into the same `line_add_byte()` as Stage 2. A command that arrives as `[A 32 bytes]` plus `[B 12 bytes]` is put back together, byte by byte, before it reaches the parser.

**Transmission by DMA, from a buffer nobody touches.** `HAL_UART_Transmit_DMA()` returns at once, and the DMA keeps reading the buffer for as long as the transmission lasts (about 87 µs per byte). The buffer must therefore stay unchanged and alive until the end. The design uses two buffers:

- `tx_fill`: `uart2_send_text()` and `uart2_send_bytes()` append text here and return at once.
- `tx_dma_buf`: at the end of every `app_loop()`, `uart2_flush()` checks whether the DMA is free. If it is and text is waiting, it copies `tx_fill` into `tx_dma_buf`, starts the DMA and empties `tx_fill`.

`tx_busy` is set before the DMA starts and cleared by `HAL_UART_TxCpltCallback()` when the last byte has left. Both buffers are `static`, for the reason explained in Stage 3: the DMA keeps using the address after the function returns. USART2_TX uses DMA1, stream 6, channel 4.

**Three interrupt handlers now.** `USART2_IRQHandler()` (IDLE, errors and the end of a transmission), `DMA1_Stream5_IRQHandler()` (reception stream) and `DMA1_Stream6_IRQHandler()` (transmission stream).

### C language notes

**Structures.** `typedef struct { ... } rx_block_t;` defines a new type that groups the variables of one block: its bytes, how many arrived and who owns it. `static rx_block_t rx_block[2];` creates an array of two such groups. Read `rx_block[read_index].data[i]` from left to right: block number `read_index`, its field `data`, element `i`.

**`memcpy(destination, source, count)`.** It copies `count` bytes, from `<string.h>`. Unlike the string functions, it does not stop at a `'\0'` and does not add one: it is meant for raw bytes, such as the text waiting in `tx_fill`.

**Switching between 0 and 1.** `1U - index` turns 0 into 1 and 1 into 0. The code uses it to go from block A to block B and back.

### 4.AAdd the stage to the build

1. Create `Core/app_4_pingpong/` and copy `Core/app_3_dma_idle/app.c` into it, unchanged.
2. In `CMakeLists.txt`, add the name to the list and one directory line:

   ```
   set_property(CACHE APP PROPERTY STRINGS blinky polling interrupt dma_idle pingpong)

   set(APP_DIR_pingpong ${CMAKE_SOURCE_DIR}/Core/app_4_pingpong)
   ```
3. Change the item in `.vscode/settings.json` to `-DAPP=pingpong`, run **CMake: Configure**, build and flash.

Verify on the board

the CMake output shows `>>> Building APP = pingpong`, and the board behaves exactly like Stage 3.

### 4.BTwo blocks for reception

1. In `Core/app_4_pingpong/app.c`, change the first line to `/* Core/app_4_pingpong/app.c — Stage 4: ping-pong reception, DMA transmission, commands */`. Delete `RX_DMA_SIZE`, `rx_dma_buf` and the three `rx_event_...` variables, and put the block type and its variables in their place.

   **In `Core/app_4_pingpong/app.c`, before `huart2`:**

   Picture of the reception blocks in Core/app_4_pingpong/app.c, Checkpoint 4.B: type it in yourself

   Picture of the code: type it in yourself.
2. Replace `HAL_UARTEx_RxEventCallback()` and `uart2_start_rx()` with the versions below. In `HAL_UART_ErrorCallback()`, put the restart inside an `if`, so an error never restarts a paused reception.

   **In `Core/app_4_pingpong/app.c`:**

   Picture of the new RxEventCallback and uart2_start_rx() in Core/app_4_pingpong/app.c, Checkpoint 4.B: type it in yourself

   Picture of the code: type it in yourself.

   **In `HAL_UART_ErrorCallback()`, instead of the plain call to `uart2_start_rx()`:**

   ```
   if (!rx_paused) {
       uart2_start_rx();                    /* every error stops the reception */
   }
   ```
3. Replace `app_loop()` and `print_block()` with the versions below, delete `event_name()` and its prototype, and change the prototype of `print_block()` to `static void print_block(uint8_t block_index);`. Change the banner in `app_init()` to `"\r\nStage 4: ping-pong reception.\r\n"`. Build and flash.

   **In `Core/app_4_pingpong/app.c`:**

   Picture of the new app_loop() and print_block() in Core/app_4_pingpong/app.c, Checkpoint 4.B: type it in yourself

   Picture of the code: type it in yourself.

Verify on the board

keys typed one by one alternate between the blocks: `[A 1 bytes] 'a'`, `[B 1 bytes] 's'`, `[A 1 bytes] 'd'`. A pasted `hello world` arrives in one block. The 40-character text from Checkpoint 3.C arrives as `[A 32 bytes]` and `[B 8 bytes]` (or B then A), and the first block is printed complete and correct.

### 4.CTransmit by DMA

1. Add the transmission buffers and the two new prototypes next to the other `static` variables. In `HAL_UART_MspInit()`, add step 3b after the reception DMA, and enable one more interrupt in step 4.

   **In `Core/app_4_pingpong/app.c`, next to the other variables:**

   Picture of the transmission buffers in Core/app_4_pingpong/app.c, Checkpoint 4.C: type it in yourself

   Picture of the code: type it in yourself.

   **In `HAL_UART_MspInit()`:**

   Picture of the transmission DMA in HAL_UART_MspInit(), Checkpoint 4.C: type it in yourself

   Picture of the code: type it in yourself.
2. Add the handler of the TX stream and the transmission callback. In `HAL_UART_ErrorCallback()`, add the `tx_busy` lines right after `rx_error_count++;`.

   **In `Core/app_4_pingpong/app.c`, on the interrupt side:**

   Picture of DMA1_Stream6_IRQHandler() and HAL_UART_TxCpltCallback(), Checkpoint 4.C: type it in yourself

   Picture of the code: type it in yourself.

   **In `HAL_UART_ErrorCallback()`:**

   ```
   if (huart->gState == HAL_UART_STATE_READY) {
       tx_busy = false;                     /* a transmission error also ends here */
   }
   ```
3. Replace `uart2_send_text()` with the three functions below, delete `TX_TIMEOUT_MS`, and add the call to `uart2_flush()` as the last part of `app_loop()`. Build and flash.

   **In `Core/app_4_pingpong/app.c`:**

   Picture of uart2_send_bytes(), uart2_send_text() and uart2_flush(), Checkpoint 4.C: type it in yourself

   Picture of the code: type it in yourself.

   **At the end of `app_loop()`:**

   ```
   /* 3. Start sending the text that is waiting */
   uart2_flush();
   ```

Verify on the board

the output is exactly the same as in Checkpoint 4.B: banner, blocks A and B, the 40-character test. The difference is invisible but real: `app_loop()` no longer waits about 3 ms for every line it prints, it only copies the text and moves on.

If it fails

two symptoms are typical in this checkpoint.

- The banner appears, then nothing more is ever printed, while LD2 keeps blinking. `tx_busy` never goes back to false: check the exact name `HAL_UART_TxCpltCallback`, and that `DMA1_Stream6_IRQHandler()` exists and calls `HAL_DMA_IRQHandler(&hdma_usart2_tx)`.
- Nothing is printed at all, not even the banner, but LD2 keeps blinking. Check that `uart2_flush()` is called at the end of `app_loop()`: text is only added to `tx_fill`, and nothing ever starts the DMA.
- LD2 stops blinking right after reset. Check the line `__HAL_LINKDMA(huart, hdmatx, hdma_usart2_tx)` in `HAL_UART_MspInit()`. Without it, the UART handle has no transmission stream, `HAL_UART_Transmit_DMA()` uses an empty (NULL) pointer, and the CPU faults: the heartbeat rule's "CPU stuck".

### 4.DLines and commands again

1. Add the two includes and the line assembly from Stage 2: the same variables and functions, with one change. The echo of each typed character now goes through `uart2_send_bytes()` instead of a blocking transmission. Put the includes with the other includes, the variables and prototypes with the others, and the two functions at the end of the file.

   **In `Core/app_4_pingpong/app.c`:**

   Picture of the line assembly in Core/app_4_pingpong/app.c, Checkpoint 4.D: type it in yourself

   Picture of the code: type it in yourself.
2. In `app_loop()`, replace the call `print_block(read_index);` with the loop below, which hands every byte of the block to the line. Then delete `print_block()` and its prototype.

   **In `app_loop()`:**

   Picture of the loop that feeds the block into the line, Checkpoint 4.D: type it in yourself

   Picture of the code: type it in yourself.
3. Add the prompt at the end of the banner: `"\r\nStage 4: ping-pong reception.\r\n> "`. Build and flash.

Verify on the board

every line from the command table of Checkpoint 2.D gives the same answer as in Stage 2. Then paste this 42-character command in one go, and press Enter:

```
echo 0123456789 abcdefghijklmnopqrstuvwxyz
```

The board answers `0123456789 abcdefghijklmnopqrstuvwxyz`. The command arrived as two blocks, 32 bytes and then 10, and the line assembler put it back together.

Break it

First, process slowly, as in Stage 3. Add a 2-second delay at the start of the block processing:

**In `app_loop()`, temporarily:**

```
if (rx_block[read_index].ready) {
    bool restart_aux;

    HAL_Delay(2000U);          /* BREAK IT: remove afterwards */
```

Flash it, paste `hello`, then press `x` and `y` within 2 seconds. After a while `hello` and `x` appear, unchanged: no `'xello'` this time. The `y` is missing, and `[reception paused: both blocks busy, data lost]` appears. Block A (`hello`) was being processed, block B (`x`) was full and waiting, and the DMA had nowhere to write the `y`. The data was lost in plain view instead of being corrupted in silence. Remove the delay.

Second, misspell the transmission callback. Rename `HAL_UART_TxCpltCallback` to `HAL_UART_TxCompleteCallback` and flash. The banner appears, and then nothing more is ever printed. Type `blink 1000` and Enter anyway: LD2 slows down. The board receives, parses and runs commands perfectly; only the transmission is stuck, because the HAL keeps calling its own empty callback and `tx_busy` never becomes false again. The heartbeat rule told you the CPU was fine; the `blink` command tells you the reception and the parser are fine too. Fix the name.

### Review questions

1. In the ping-pong scheme, who may write a block while its `ready` flag is false, and who may read it while `ready` is true?
2. What happens when both blocks are busy? Why is that better than what Stage 3 did?
3. `app_loop()` clears `ready` and reads `rx_paused` with interrupts switched off. Describe the timing that would leave the reception paused forever without that protection.
4. A command arrives split as `[A 32 bytes]` and `[B 12 bytes]`. Why does it still reach the parser complete?
5. Why does `uart2_send_text()` no longer wait? What decides when the text actually leaves the board?
6. Why does the DMA read from `tx_dma_buf` and not directly from `tx_fill`? What could go wrong if `app_loop()` added text to the buffer the DMA is reading?
7. Why must `tx_dma_buf` be `static`? What would happen if it were a local array of `uart2_flush()`?
8. In the second Break it experiment, why does `blink 1000` still change LD2 while nothing is printed?

Stage 5

## Add your own command: `pwm`

Stage 5 does not create a new application: it extends Stage 4 with a new command, `pwm <percent>`, that sets the brightness of an LED through a PWM output. The point is the recipe. Every command you will ever add goes through the same four places, and the hardware it controls lives in its own module, as the heartbeat does.

### Goal

- Add a command in the four places the parser and the command module need, and nowhere else.
- Add a small hardware module, `pwm.c`, that owns one PWM output: TIM3, channel 1, on PA6 (Arduino pin D12), at 1 kHz.
- Connect the two: `pwm 25` sets the duty cycle to 25 %.

Project layout at the end of Stage 5 (new: `common/pwm`):

```
<project>/
├── CMakeLists.txt              ← one new common source: pwm.c
├── Core/
│   ├── Src/main.c              ← unchanged
│   ├── common/
│   │   ├── cmd_parser.c/.h     ← one new enum value, one new table entry
│   │   ├── commands.c/.h       ← one new case, one new handler, new help text
│   │   └── pwm.c/.h            ← new: the PWM output
│   └── app_4_pingpong/app.c    ← one new line in app_init()
└── ...
```

### New concepts

**The four places of a command.** The parser and the command module were built so that adding a command touches only these places:

| File | What you add | What it does |
| --- | --- | --- |
| `cmd_parser.h` | `CMD_PWM` in the `enum` | gives the command its identity |
| `cmd_parser.c` | `{ "pwm", CMD_PWM }` in `cmd_table` | connects the typed word to that identity |
| `commands.c` | `case CMD_PWM:` and the handler `cmd_pwm()` | decides what the command does |
| `commands.c` | `pwm <0..100>` in the `help` text | lets the user discover it |

The transport (`app.c`), the line assembler and the tokenizer do not change at all: they never knew which commands exist.

**The hardware lives in its own module.** `commands.c` decides what `pwm 25` means, but it does not touch timer registers. That is the job of `pwm.c`, which offers three functions: `pwm_init()`, `pwm_set_duty()` and `pwm_get_duty()`. It is the same split as `blink`, which calls `heartbeat_set_period()`. Because `commands.c` is shared by Stages 2, 3 and 4, `pwm_set_duty()` refuses to work (returns `false`) if `pwm_init()` was never called in the running application.

**The PWM output.** TIM3 counts at 1 MHz from 0 to 999, so one period lasts 1 ms (1 kHz). Channel 1 keeps PA6 high while the counter is below the compare value, so a compare value of 250 gives 25 % duty. `pwm_set_duty()` writes `percent × 10` into the compare register. For PWM channels the HAL turns on the compare-register preload, so a new value takes effect at the end of the current period, never in the middle of one. The "Peripheral Setup Recipes" page describes the same steps without register names (recipe C).

**The wiring.** PA6 is pin D12 of the Arduino header on the NUCLEO-F411RE. Connect D12 to a resistor of 330 Ω to 1 kΩ, the resistor to the anode (long leg) of an LED, and the cathode to GND. An oscilloscope on D12 shows the duty cycle directly.

### 5.ATeach the parser a new word

1. In `Core/common/cmd_parser.h`, add `CMD_PWM` to the `enum`, before `CMD_UNKNOWN`. In `Core/common/cmd_parser.c`, add one entry to `cmd_table`.

   **In `Core/common/cmd_parser.h`:**

   ```
   typedef enum {
       CMD_HELP,
       CMD_INFO,
       CMD_BLINK,
       CMD_ECHO,
       CMD_PWM,        /* new */
       CMD_UNKNOWN
   } cmd_id_t;
   ```

   **In `Core/common/cmd_parser.c`:**

   ```
   static const cmd_entry_t cmd_table[] = {
       { "help",  CMD_HELP  },
       { "info",  CMD_INFO  },
       { "blink", CMD_BLINK },
       { "echo",  CMD_ECHO  },
       { "pwm",   CMD_PWM   },     /* new */
   };
   ```
2. In `Core/common/commands.c`, add the prototype of `cmd_pwm()` next to the other two, update the `help` text, add the new `case` before `case CMD_UNKNOWN:`, and add the handler at the end of the file. For now the handler only checks its argument and answers.

   **In `Core/common/commands.c`:**

   Picture of the pwm case and a first cmd_pwm() in Core/common/commands.c, Checkpoint 5.A: type it in yourself

   Picture of the code: type it in yourself.
3. Build and flash, with `APP` still set to `pingpong`.

Verify on the board

compare the answers.

| You type | The board answers |
| --- | --- |
| `help` | `commands: help, info, blink <ms>, echo <text>, pwm <0..100>` |
| `pwm 25` | `ok: pwm 25 %` |
| `pwm 150` | `error: pwm accepts 0 to 100 %` |
| `pwm abc` | `error: 'abc' is not a number` |
| `pwm` | `usage: pwm <0..100>` |

Nothing changes on the board yet: the command is understood, but it does not control anything.

**Why `%%` in the replies.** In a `snprintf` format, `%` starts a conversion. To print the character `%` itself, the format must contain `%%` (see the table in Stage 1's C language notes).

### 5.BAdd the PWM module

1. Create the module, two new files, and add `pwm.c` to the common sources in `CMakeLists.txt`.

   **File `Core/common/pwm.h`:**

   ```
   /* Core/common/pwm.h — one PWM output: TIM3 channel 1 on PA6 (Arduino D12), 1 kHz */
   #ifndef PWM_H
   #define PWM_H

   #include <stdbool.h>
   #include <stdint.h>

   void     pwm_init(void);                     /* starts the output at 0 % */
   bool     pwm_set_duty(uint32_t percent);     /* 0..100; false if not started */
   uint32_t pwm_get_duty(void);

   #endif
   ```

   **File `Core/common/pwm.c`:**

   Picture of Core/common/pwm.c: type it in yourself

   Picture of the code: type it in yourself.

   **In `CMakeLists.txt`, in the list of common sources:**

   ```
   ${CMAKE_SOURCE_DIR}/Core/common/pwm.c
   ```
2. In `Core/app_4_pingpong/app.c`, include `pwm.h` and call `pwm_init()` in `app_init()`, right after `uart2_init()`.

   **In `Core/app_4_pingpong/app.c`:**

   ```
   #include "pwm.h"

   void app_init(void)
   {
       uart2_init();
       pwm_init();                                /* new: the PWM output, at 0 % */
       uart2_send_text("\r\nStage 4: ping-pong reception.\r\n> ");
       uart2_start_rx();
   }
   ```
3. Wire the LED to D12 as described above, then build and flash.

Verify on the board

the LED on D12 stays off (0 %), LD2 keeps blinking, and the commands from Checkpoint 5.A answer as before. With an oscilloscope, D12 stays low.

### 5.CConnect the command to the output

1. In `Core/common/commands.c`, include `pwm.h` and replace `cmd_pwm()` with the version below. The only new part is the call to `pwm_set_duty()` and its error message.

   **In `Core/common/commands.c`:**

   Picture of the final cmd_pwm() in Core/common/commands.c, Checkpoint 5.C: type it in yourself

   Picture of the code: type it in yourself.
2. Build and flash.
3. Type `pwm 100`, `pwm 50`, `pwm 10`, `pwm 0`, one after the other.

Verify on the board

the LED is fully on at 100 %, clearly dimmer at 50 % and 10 %, and off at 0 %. Each command answers `ok: pwm ... %`. With an oscilloscope, D12 shows a 1 kHz square wave whose high time is 0.5 ms at 50 % and 0.1 ms at 10 %.

Break it

First, run the command where it was never started. Change the item in `.vscode/settings.json` to `-DAPP=interrupt`, configure, build and flash: this is the Stage 2 application, which uses the same `commands.c` but never calls `pwm_init()`. Type `help`: `pwm` is listed, because the help text and the parser are shared. Type `pwm 50`: the board answers `error: pwm is not started in this application`. The check inside `pwm_set_duty()` kept the command from writing into a timer nobody configured. Switch back to `-DAPP=pingpong`.

Second, forget one of the four places. Remove the `{ "pwm", CMD_PWM }` line from `cmd_table` and flash. `pwm 50` now answers `error: unknown command 'pwm' (type help)`, although `help` still lists it and the handler is still there. The compiler gave no warning: the `enum` value, the `case` and the handler are all valid code, but nothing connects the typed word to them anymore. When a new command is not recognized, check the four places in order. Put the line back.

### Review questions

1. List the four places a new command needs, and what each one does.
2. Which files did you not have to touch to add `pwm`, and why?
3. Why does `commands.c` call `pwm_set_duty()` instead of writing the TIM3 compare register itself?
4. With the timer counting at 1 MHz up to 999, what compare value gives 30 % duty, and what is the PWM frequency?
5. Why does `pwm_set_duty()` check that `pwm_init()` was called? Which applications in this project would otherwise write into an unconfigured timer?
6. In the second Break it experiment, why did the compiler not warn about the missing table entry?
7. Exercise: make `pwm` with no argument answer the current duty cycle, for example `pwm 50 %`, using `pwm_get_duty()`. Which of the four places do you change, and which do you leave alone?

## How the pieces fit together

The final project is a stack of layers. Each C file belongs to one layer, and each layer has one job. Calls only go down; events from the hardware come up through two fixed doors, the vector table and the HAL callbacks.

**1. `main.c`: the start-up.** It brings the system up in a fixed order: `HAL_Init()`, the clock, the heartbeat. Then it calls `app_init()` once and `app_loop()` forever. It knows nothing about the UART or the commands, which is why it never changes from one stage to the next.

**2. `app.c`: transport and lines.** This is the only layer that changes from stage to stage, and it holds two jobs:

- Transport: moving bytes between USART2 and memory. That covers `HAL_UART_MspInit()`, the ping-pong reception blocks, the transmission buffers with `uart2_flush()`, the interrupt handlers and the HAL callbacks.
- Lines: turning the stream of bytes into lines. It echoes each character, recognizes Enter (`\r`, `\n` or `\r\n`) and protects the 63-character line buffer.

Both jobs share one file, but they are separate layers. The transport can change, as it did from Stage 2 to Stage 4, while the line assembler stays the same.

**3. `cmd_parser.c` and `commands.c`: the application.** `cmd_parser.c` turns a line into words and connects the first word to a `cmd_id_t`; it contains no hardware at all. `commands.c` decides what each command does and writes the reply text; it does not know that a UART exists.

**4. `system.c`, `heartbeat.c` and `pwm.c`: the device modules.** Each module owns one piece of hardware and offers a few functions to the layers above. `system.c` owns the clock and the error trap, `heartbeat.c` owns TIM2 and LD2, and `pwm.c` owns TIM3 and PA6. A command never touches registers: it asks a module, as `pwm 25` does through `pwm_set_duty()`.

**5. The ST HAL drivers.** They turn the settings in a handle into register values, run the transfers, and decide which callback to call.

**6. CMSIS and the startup file.** CMSIS gives names to the registers, such as `USART2` and `RCC->CFGR`. The startup file holds the vector table, which connects every interrupt to a function name, and the `Default_Handler` trap.

**7. The hardware.** The peripherals that do the actual work: USART2, DMA1, TIM2, TIM3, GPIOA and the NVIC.

**How the layers talk.** Each layer calls the layers below it, never the ones above: `commands.c` calls `pwm.c`, and `pwm.c` never calls `commands.c`. Events travel up through two doors with fixed names. The vector table calls an interrupt handler by its exact name, and the HAL calls a callback by its exact name. That is why a misspelled `DMA1_Stream5_IRQHandler` or `HAL_UART_TxCpltCallback` fails without any error message, as the Break it experiments showed.

Built on 2026-11-24 from uart-dma-guide-EN.md. Reference: UM1725 Rev 8, trimmed to the STM32F411 chapters.