NUCLEO-F411RE · HAL drivers · VS Code and CMake

# ADC on the NUCLEO-F411RE

Three ADC projects built by hand in VS Code: polling, interrupts and DMA. Every piece of `main.c` is written one function at a time.

Version 1.1, 2026-11-19 · All three projects verified on hardware; appendix C notes added.

Contents

1. [How to use this guide](#how-to-use-this-guide)
2. [Project 1 — Polling](#project-1-polling)
   - [1.A — Check the starting point](#checkpoint-1a-check-the-starting-point)
   - [1.B — Compile the ADC driver](#checkpoint-1b-compile-the-adc-driver)
   - [1.C — Initialize ADC1](#checkpoint-1c-initialize-adc1)
   - [1.D — Read and print twice per second](#checkpoint-1d-read-and-print-twice-per-second)
3. [Project 2 — Interrupts](#project-2-interrupts)
   - [2.A — Create the project from Project 1](#checkpoint-2a-create-the-project-from-project-1)
   - [2.B — Receive commands by interrupt](#checkpoint-2b-receive-commands-by-interrupt)
   - [2.C — Read the ADC by interrupt](#checkpoint-2c-read-the-adc-by-interrupt)
4. [Project 3 — Timer trigger and DMA](#project-3-timer-trigger-and-dma)
   - [3.A — Create the project from Project 2](#checkpoint-3a-create-the-project-from-project-2)
   - [3.B — The sampling clock: TIM3 on PC9](#checkpoint-3b-the-sampling-clock-tim3-on-pc9)
   - [3.C — Capture 1024 samples with DMA](#checkpoint-3c-capture-1024-samples-with-dma)
   - [3.D — Measure the capture](#checkpoint-3d-measure-the-capture)
   - [3.E — Measure a frequency and plot the signal](#checkpoint-3e-measure-a-frequency-and-plot-the-signal)
5. [Appendix — C notes](#appendix-c-notes)

## How to use this guide

This guide builds three ADC projects in VS Code, by hand, one step at a time. Each project adds one idea on top of the previous one:

| Project | Folder | What it adds | Problem it exposes |
| --- | --- | --- | --- |
| 1 | `hal_simple_adc` | One conversion at a time: start, wait, read | The CPU waits for every result, and samples only when the loop gets there |
| 2 | `hal_adc_interrupt` | Commands by interrupt; the end of conversion arrives as an interrupt | Every conversion costs one interrupt, and the program still decides when each sample is taken |
| 3 | `hal_adc_dma` | TIM3 starts every conversion at 40 kHz; the DMA stores 1024 samples | One capture at a time: a continuous stream needs a circular buffer |

**Starting point.** You already have a VS Code + CMake project (STM32 extension) with three peripherals brought up by hand in `main.c`: `gpio_Init()` makes PH1 an output, `tim11_Init()` toggles the LED on PH1 every 250 ms from the TIM11 interrupt, and `usart2_Init()` sets USART2 to 115200 8N1, which `main()` uses once to print `Hello from STM32`. The clock is the HSI at 16 MHz, with every bus at 16 MHz.

**Where things go.** You write every line of the setup yourself, and it goes in only two files: `Core/Src/main.c` (setup, main loop, callbacks) and, from Project 2 on, `Core/Src/stm32f4xx_it.c` (interrupt handlers).

**Reference documents.** HAL functions are cited against UM1725 (chapters "HAL ADC Generic Driver" and "HAL ADC Extension Driver"). The ADC hardware is described in RM0383, the STM32F411 reference manual, chapter "Analog-to-digital converter (ADC)".

**Project template.** Every project follows the same order: Goal, New concepts, Checkpoints, Break it, Review questions. A checkpoint has at most three steps and ends with a test on the board. Do not start the next checkpoint until the current one passes.

**Type the code.** The pieces of `main.c` are pictures, not text, so they cannot be copied and pasted. Each picture is one function, or one part of a function, and the text around it says where it goes. Typing it is part of the exercise.

**C notes.** Four details of C appear from Project 1 on: the `U` after numbers (`4095U`), casts such as `(uint8_t *)msg`, strings that end with `'\0'`, and `snprintf()`. The appendix "C notes", at the end of the guide, explains them; read it the first time you meet them.

**The heartbeat rule.** The LED on PH1 is the system's heartbeat. If it stops blinking, the CPU is stuck (HardFault, `Error_Handler()`, or an interrupt that never returns). If it keeps blinking but the terminal goes silent, the CPU is fine and the main loop is stuck.

Project 1

## Polling

Project 1 reads the analog voltage on PB0 twice per second and prints it. Each time, the main loop starts one conversion, waits until the ADC finishes, reads the result and sends it over USART2.

### Goal

- The HAL ADC driver is compiled and linked.
- ADC1 is initialized by hand in `main.c`: clocks, pin, peripheral, channel.
- The terminal shows the raw value and the voltage on PB0 every 500 ms.
- You can see, on the board, what happens when the main loop waits for a conversion that never ends.

Project layout at the end of Project 1:

```
hal_simple_adc/
├── CMakeLists.txt                   ← + the two ADC driver sources (your file)
├── CMakePresets.json, project-description.json
├── cmake/                           ← generated by the extension: never edit
├── Core/
│   ├── Inc/
│   │   ├── main.h                   ← unchanged
│   │   └── stm32f4xx_hal_conf.h     ← + HAL_ADC_MODULE_ENABLED
│   └── Src/
│       ├── main.c                   ← + three new functions and the loop
│       ├── stm32f4xx_it.c           ← unchanged: polling uses no ADC interrupt
│       └── startup_stm32f411xx.S, syscall.c, sysmem.c (unchanged)
├── Drivers/STM32F4xx_HAL_Driver/Src/ ← + stm32f4xx_hal_adc.c, stm32f4xx_hal_adc_ex.c
└── stm32f411xe_flash.ld
```

### New concepts

**What the ADC measures.** The ADC compares the voltage on its input with a reference and turns it into a number. With 12 bits, 0 V gives 0 and the reference voltage gives 4095. On the NUCLEO-F411RE the reference (VREF+) is the 3.3 V supply, so one count is about 0.8 mV:

```
code = Vin × 4095 / 3.3 V           Vin = code × 3.3 V / 4095
```

The input must stay between 0 V and 3.3 V. Never connect an ADC pin to 5 V.

**Channels and pins.** The STM32F411 has one ADC (ADC1) with 16 external inputs, IN0 to IN15, each tied to a fixed pin, plus internal channels (temperature sensor, internal reference, battery voltage). This project uses IN8, which is PB0 (pin A3 of the Arduino header on the Nucleo). The pin must be in analog mode: that disconnects the pin's digital input circuit, which would otherwise draw current and add noise at mid-range voltages.

**The ADC clock and the conversion time.** The ADC clock comes from APB2 through a prescaler (/2, /4, /6 or /8) and must not exceed 36 MHz. APB2 runs at 16 MHz, so `ADC_CLOCK_SYNC_PCLK_DIV2` gives 8 MHz. A conversion lasts the sampling time plus 12 cycles for 12 bits:

```
Tconv = (15 + 12) cycles / 8 MHz = 3.375 µs
```

**Sampling time.** During sampling, the ADC charges a small internal capacitor through the source. A source with high resistance charges it slowly and needs more sampling cycles; a 10 kΩ potentiometer is fine with 15 cycles.

**Two calls to configure.** `HAL_ADC_Init()` configures what belongs to the whole ADC: clock prescaler, resolution, alignment, how conversions are started, how many conversions make a sequence. `HAL_ADC_ConfigChannel()` configures one channel: which input, its position (rank) in the sequence, and its sampling time.

**One conversion by software.** With `ContinuousConvMode = DISABLE` and `ExternalTrigConv = ADC_SOFTWARE_START`, the ADC does exactly one conversion each time the program starts it, and then stops:

1. `HAL_ADC_Start()` powers the ADC (if needed) and starts the conversion.
2. When it finishes, the hardware sets the end-of-conversion flag (EOC). `HAL_ADC_PollForConversion()` waits for that flag, or gives up after its timeout and returns `HAL_TIMEOUT`.
3. `HAL_ADC_GetValue()` reads the data register; reading it also clears EOC.

The next reading needs a new `HAL_ADC_Start()`.

**No MSP in this guide.** `HAL_ADC_Init()` calls the weak, empty `HAL_ADC_MspInit()` just before it writes the ADC registers. That hook is meant for the clocks and the pins, but this guide leaves it empty, so `adc1_Init()` must turn on the clocks and configure the pin itself, before `HAL_ADC_Init()`, exactly as `usart2_Init()` already does for USART2. A peripheral ignores every register write while its clock is off.

### 1.ACheck the starting point

1. Open the `hal_simple_adc` folder in VS Code (**File → Open Folder**) and build.
2. Flash the board and connect the serial terminal (115200 8N1).
3. Press the black RESET button (B2).

Verify on the board

the LED on PH1 blinks (about 2 flashes per second), and the terminal shows `Hello from STM32` after every reset. Do not go on until both work: every later step builds on them.

### 1.BCompile the ADC driver

1. Open `Core/Inc/stm32f4xx_hal_conf.h`. Your project enables only the modules it uses, each on its own line. Write the new line for the ADC next to the existing ones:

   ```
   #define HAL_ADC_MODULE_ENABLED      /* new: ADC driver */
   ```
2. Look in `Drivers/STM32F4xx_HAL_Driver/Src/` for `stm32f4xx_hal_adc.c` and `stm32f4xx_hal_adc_ex.c`. If they are not there, copy both from the firmware package. Run these two lines in a terminal opened in the project folder:

   ```
   HAL_SRC=~/STM32Cube/Repository/STM32Cube_FW_F4_V1.28.3/Drivers/STM32F4xx_HAL_Driver/Src
   cp $HAL_SRC/stm32f4xx_hal_adc*.c Drivers/STM32F4xx_HAL_Driver/Src/
   ```
3. In `CMakeLists.txt`, add the two files next to the HAL sources you already compile. Build and flash.

   ```
   ${CMAKE_SOURCE_DIR}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_hal_adc.c
   ${CMAKE_SOURCE_DIR}/Drivers/STM32F4xx_HAL_Driver/Src/stm32f4xx_hal_adc_ex.c
   ```

Verify on the board

the build finishes with no new errors or warnings, and the board behaves exactly as in Checkpoint 1.A.

**Why two files.** The ADC driver is split in a generic part (`stm32f4xx_hal_adc.c`) and an extension part (`stm32f4xx_hal_adc_ex.c`, injected channels and multi-ADC modes). The generic part calls functions defined in the extension part: for example, the ADC interrupt handler `HAL_ADC_IRQHandler()` calls `HAL_ADCEx_InjectedConvCpltCallback()`. This polling project never uses that handler, and the linker may throw it away and link without the `_ex` file. Project 2 does use it, so add both files now. The define and the source files always go together: without the define the ADC types are unknown to the compiler; without the `.c` files the linker reports `undefined reference to HAL_ADC_Init`.

### 1.CInitialize ADC1

1. Prepare `main.c`. At the top, add the two standard headers next to `#include "stm32f4xx_hal.h"`, the ADC handle next to `huart2`, and the prototypes of the two new functions next to the other prototypes.

   **In `Core/Src/main.c`, top of the file:**

   ```
   #include <stdio.h>     /* snprintf */
   #include <string.h>    /* strlen   */

   /* ADC1 handle — global, like htim11 */
   ADC_HandleTypeDef hadc1;

   static void adc1_Init(void);
   static void Error_Handler(void);
   ```

   Then write `Error_Handler()` at the end of the file. From now on, every HAL call in `adc1_Init()` is checked, and a failure must end somewhere visible.

   **In `Core/Src/main.c`, at the end:**

   Code to type: Error_Handler()
2. Write `adc1_Init()` after `usart2_Init()`. It has five steps, in the same order as every peripheral: clocks, pin, peripheral, channel, NVIC. Type it in three parts.

   Part 1 opens the function, turns on the clocks and configures the pin.

   **In `Core/Src/main.c`, `adc1_Init()`, part 1:**

   Code to type: adc1_Init(), part 1: clocks and pin

   Part 2 configures the whole ADC: one conversion, started by software, 12 bits, result aligned to the right.

   **In `Core/Src/main.c`, `adc1_Init()`, part 2:**

   Code to type: adc1_Init(), part 2: HAL_ADC_Init

   Part 3 chooses the channel and closes the function.

   **In `Core/Src/main.c`, `adc1_Init()`, part 3:**

   Code to type: adc1_Init(), part 3: HAL_ADC_ConfigChannel
3. In `main()`, call the new function after `usart2_Init()`. Build and flash.

   **In `Core/Src/main.c`, `main()`:**

   ```
   usart2_Init();
   adc1_Init();          /* configure ADC1: channel 8 (PB0), software start */
   ```

Verify on the board

the build has no new warnings, and the board behaves as before: LED blinking, `Hello from STM32` after reset. The ADC is configured but nothing reads it yet. If the LED freezes right after reset and the message never appears, one of the two HAL calls failed and `Error_Handler()` stopped the CPU. Start a debug session to see which one.

**Why the pin is configured here and not in `gpio_Init()`.** The pin belongs to the ADC, not to the LED, so it is configured with the peripheral that uses it, as `usart2_Init()` does with PA2 and PA3. It also keeps `adc1_Init()` complete: reading this one function tells you everything the ADC needs.

### 1.DRead and print twice per second

1. Wire the input. Connect a 10 kΩ potentiometer with one end to 3.3 V, the other end to GND, and the middle pin (the wiper) to PB0 (A3).
2. Write the function that reads and prints one value. Its three constants go at the top of `main.c`, its prototype next to the others, and the function itself after `adc1_Init()`.

   **In `Core/Src/main.c`, top of the file:**

   ```
   #define ADC_TIMEOUT_MS   10U      /* far longer than one conversion (3.4 µs) */
   #define ADC_FULL_SCALE   4095U    /* largest 12-bit result                   */
   #define VREF_MV          3300U    /* VREF+ = 3.3 V on the Nucleo             */

   static void adc1_ReadAndPrint(void);
   ```

   **In `Core/Src/main.c`, after `adc1_Init()`:**

   Code to type: adc1_ReadAndPrint()
3. In `main()`, add the constant for the period at the top of the file, and replace the empty `while (1)` loop with the version below. Build and flash.

   **In `Core/Src/main.c`, top of the file:**

   ```
   #define ADC_PERIOD_MS    500U     /* one reading every 500 ms */
   ```

   **In `Core/Src/main.c`, `main()`, replacing the empty loop:**

   Code to type: the new while (1) loop in main()

Verify on the board

a new `adc = ...` line appears every half second. Turn the potentiometer and compare.

| Potentiometer | The terminal shows |
| --- | --- |
| Turned fully to GND | `adc = 0 (0 mV)`, or a few counts above 0 |
| In the middle | about `adc = 2048 (1650 mV)` |
| Turned fully to 3.3 V | `adc = 4095 (3300 mV)`, or a few counts below |

A change of a few counts between two readings at the same position is normal: it is noise. Check the middle reading with a multimeter on PB0: the voltages should agree within a few tens of millivolts.

**Why `HAL_GetTick()` and not `HAL_Delay(500)`.** `HAL_Delay()` would also give one reading every 500 ms, but the CPU would do nothing else during the wait. `HAL_GetTick()` returns the milliseconds since reset (counted by the SysTick that `HAL_Init()` started), so the loop only checks whether 500 ms have passed and stays free for other work. The subtraction `HAL_GetTick() - lastReadMs` also stays correct when the counter wraps around after 49 days.

**Why a timeout and not `HAL_MAX_DELAY`.** One conversion takes 3.4 µs, so 10 ms is thousands of times longer than needed. If the conversion never ends, the function prints an error and the loop goes on. With `HAL_MAX_DELAY` it would wait forever; the Break it shows what that looks like.

**Why `snprintf` and not `sprintf`.** `snprintf` receives the size of `msg` and never writes past it. `sprintf` writes as many characters as the format produces, and a long result silently overwrites whatever sits after `msg` on the stack. The appendix "C notes" explains how `snprintf()` builds the text, what `%lu` means, and why the values carry the cast `(unsigned long)`.

Break it

Two experiments, one after the other.

First, in `adc1_Init()`, comment out `__HAL_RCC_ADC1_CLK_ENABLE();` and flash. Every 500 ms the terminal shows `error: ADC timeout`. With its clock off, the ADC ignored every register write, but `HAL_ADC_Init()` and `HAL_ADC_ConfigChannel()` still returned `HAL_OK`: they write registers and do not read them back, so they cannot know. The problem only shows up when a conversion is expected and never arrives. The LED keeps blinking: the CPU is fine.

Second, keep the clock commented out, and in `adc1_ReadAndPrint()` change `ADC_TIMEOUT_MS` in the call to `HAL_ADC_PollForConversion()` to `HAL_MAX_DELAY`. Flash it. After `Hello from STM32` the terminal stays silent, and the LED keeps blinking. The heartbeat rule says it: the CPU is alive (the TIM11 interrupt still runs), but the main loop is stuck inside `HAL_ADC_PollForConversion()`, waiting for an EOC that will never come. Restore the clock line and the timeout when you are done.

### Review questions

1. Why must `__HAL_RCC_ADC1_CLK_ENABLE()` come before `HAL_ADC_Init()`? Which empty HAL hook is called inside `HAL_ADC_Init()`, and why does that matter here?
2. What is the ADC clock in this project? How long does one conversion take with 15-cycle sampling? Show the calculation.
3. What raw value do you expect for 1.0 V on PB0? And for 2.5 V?
4. Why must `HAL_ADC_Start()` be called again before every reading in this project? Which setting would change that?
5. In the first Break it experiment, `HAL_ADC_Init()` returned `HAL_OK` with the ADC clock off. Why could it not detect the problem, and which call finally did?
6. In the second experiment, the terminal goes silent but the LED keeps blinking. Explain both observations.
7. Why must the potentiometer be connected to 3.3 V and never to 5 V?
8. The loop reads the ADC every 500 ms. If it also had to do another job that takes 20 ms, how exact would the reading instants be? What would you need to take readings at exactly 1 ms intervals?

Project 2

## Interrupts

Project 2 stops waiting. The board now answers commands from the terminal: `m` prints the greeting and `c` reads the ADC. Both directions use interrupts. A key that arrives on USART2 interrupts the CPU, and so does the end of every conversion. The main loop only reacts to what the interrupts leave behind.

### Goal

- USART2 receives one character at a time by interrupt, and the main loop runs the commands `m` and `c`.
- `c` starts a conversion with `HAL_ADC_Start_IT()` and returns at once; the result arrives in `HAL_ADC_ConvCpltCallback()`.
- The interrupt handlers live in `stm32f4xx_it.c`, the callbacks in `main.c`.
- You can see, in the debugger, the chain of calls from the hardware event to your callback.

Project layout at the end of Project 2:

```
hal_adc_interrupt/                   ← a copy of hal_simple_adc (Project 1)
├── CMakeLists.txt                   ← unchanged
├── Core/
│   ├── Inc/                         ← unchanged
│   └── Src/
│       ├── main.c                   ← + commands, ADC by interrupt, callbacks
│       └── stm32f4xx_it.c           ← + USART2_IRQHandler(), ADC_IRQHandler()
└── Drivers/, startup file, linker script (unchanged)
```

### New concepts

**Start, and be told when it is done.** `HAL_ADC_Start_IT()` starts the conversion like `HAL_ADC_Start()`, and also allows the ADC to request an interrupt at the end of conversion (EOC). It returns at once: the CPU does not wait. When the conversion ends, the ADC raises its request and the CPU leaves whatever it was doing to run the interrupt chain. `HAL_UART_Receive_IT()` works the same way for one received character.

**The interrupt chain.** Every interrupt goes through the same four links. The hardware event raises a request; the NVIC accepts it and jumps to the handler whose name is in the vector table; your handler in `stm32f4xx_it.c` calls the HAL handler; the HAL handler finds out what happened, clears the flags and calls the matching callback, which you write in `main.c`.

**Two switches.** An interrupt reaches the CPU only when both switches are on. The peripheral must be allowed to request it: `HAL_ADC_Start_IT()` and `HAL_UART_Receive_IT()` do that. The NVIC must accept requests from that peripheral: `HAL_NVIC_EnableIRQ()` does that, once, in the init function. In single-conversion mode the HAL turns the ADC's switch off again after each conversion, so every reading needs a new `HAL_ADC_Start_IT()`, just as every character needs a new `HAL_UART_Receive_IT()`.

**The handler's name is a contract.** The startup file (`startup_stm32f411xx.S`) holds the vector table: one entry per interrupt, with a fixed name such as `ADC_IRQHandler` or `USART2_IRQHandler`. Each entry is a weak function that jumps to `Default_Handler`, an endless loop. Your function replaces it only if its name is exactly the same. A misspelled name (`ADC1_IRQHandler`, say) compiles and links without a single warning, and the first interrupt lands in the endless loop.

**The handler needs the handle.** `ADC_IRQHandler()` lives in `stm32f4xx_it.c`, but `hadc1` is defined in `main.c`. The line `extern ADC_HandleTypeDef hadc1;` tells the compiler that the variable exists in another file. That is why the handles are global and not `static`: a `static` handle would be invisible to `stm32f4xx_it.c`, and the linker would report `undefined reference to hadc1`.

**One callback for every instance.** There is only one `HAL_ADC_ConvCpltCallback()` in the program, whichever ADC finished. That is why every callback starts by checking `hadc->Instance`, as `HAL_TIM_PeriodElapsedCallback()` already does for TIM11.

**Callbacks run in interrupt context.** While a callback runs, the main loop is frozen, and interrupts of the same or lower priority wait. A callback should therefore do the minimum: store the value, raise a flag, and leave. Slow work, like formatting text and sending it over the UART, stays in the main loop.

**`volatile`: the value can change behind the compiler's back.** `adcDone` is written by the interrupt and read by the main loop. The compiler does not know about interrupts: in a loop that never writes `adcDone`, an optimizing compiler may read it once into a register and never look at the memory again, so the loop never sees the change. `volatile` forces a real memory read every time. Every variable shared between an interrupt and the main loop must be `volatile`.

**Priorities.** Each interrupt has a priority; a lower number is more urgent. `tim11_Init()` sets none, so TIM11 keeps the reset value, 0, the most urgent. USART2 and the ADC get priority 1: the heartbeat can interrupt them, but they cannot interrupt the heartbeat.

### 2.ACreate the project from Project 1

1. Copy the folder `hal_simple_adc` and name the copy `hal_adc_interrupt`. Delete the `build/` folder inside the copy: the CMake cache stored there remembers the absolute path of the original folder, and CMake refuses to use it from another place.
2. Open `hal_adc_interrupt` in VS Code (**File → Open Folder**) and build. The program file keeps its old name, `hal_simple_adc.elf`: that is expected.
3. Flash the board and connect the serial terminal.

Verify on the board

the board behaves exactly like Project 1: LED blinking, `Hello from STM32` after reset, and one `adc = ...` line every 500 ms.

### 2.BReceive commands by interrupt

1. Prepare the reception. At the top of `main.c`, next to the handles, declare the variable that receives each character. Then add steps 4 and 5 at the end of `usart2_Init()`, after `HAL_UART_Init(&huart2);`.

   **In `Core/Src/main.c`, top of the file:**

   ```
   /* Last character received by USART2 — written in the interrupt, read in the loop */
   volatile uint8_t dataReceive = 0;
   ```

   **In `Core/Src/main.c`, end of `usart2_Init()`:**

   Code to type: usart2_Init(), new steps 4 and 5
2. Connect the interrupt. In `stm32f4xx_it.c`, declare the UART handle after the `#include` lines, and add the handler at the end of the file. In `main.c`, add the callback at the end of the file, next to `HAL_TIM_PeriodElapsedCallback()`.

   **In `Core/Src/stm32f4xx_it.c`, after the `#include` lines:**

   ```
   extern UART_HandleTypeDef huart2;   /* defined in main.c */
   ```

   **In `Core/Src/stm32f4xx_it.c`, at the end:**

   Code to type: USART2_IRQHandler() in stm32f4xx_it.c

   **In `Core/Src/main.c`, at the end:**

   Code to type: HAL_UART_RxCpltCallback() in main.c
3. Replace the `while (1)` loop of `main()` with the version below, and delete the line `uint32_t lastReadMs = 0;` and the define `ADC_PERIOD_MS`: the readings are no longer periodic. Build and flash.

   **In `Core/Src/main.c`, `main()`, replacing the loop:**

   Code to type: the while (1) loop of Checkpoint 2.B

Verify on the board

the periodic lines are gone. Sending `m` prints `Hello from STM32`, sending `c` prints one `adc = ...` line, and any other key does nothing. The LED keeps blinking.

**Why the cast `(uint8_t *)&dataReceive`.** `HAL_UART_Receive_IT()` expects a plain `uint8_t *`, and `dataReceive` is `volatile`. Passing its address without the cast makes the compiler warn that the `volatile` qualifier is discarded. The cast says it on purpose: the HAL writes the character from inside the interrupt, and the main loop, which is the side that needs `volatile`, still reads `dataReceive` through its `volatile` name.

**Why the callback asks for the next character.** One call to `HAL_UART_Receive_IT()` receives exactly one character and then switches the receive interrupt off. If the callback does not ask again, the second key is never received.

### 2.CRead the ADC by interrupt

1. Prepare the ADC side. At the top of `main.c`, declare the two variables the interrupt shares with the loop and the prototype of a new function. Then replace step 5 at the end of `adc1_Init()` with the NVIC lines below.

   **In `Core/Src/main.c`, top of the file:**

   ```
   /* ADC result — written in the interrupt, read in the loop */
   volatile uint32_t adcRawData = 0;
   volatile uint8_t  adcDone    = 0;

   static void adc1_PrintValue(uint32_t raw);
   ```

   **In `Core/Src/main.c`, end of `adc1_Init()`, replacing step 5:**

   Code to type: adc1_Init(), new step 5
2. Connect the interrupt, as in Checkpoint 2.B: the handle and the handler in `stm32f4xx_it.c`, the callback at the end of `main.c`.

   **In `Core/Src/stm32f4xx_it.c`, after the `#include` lines:**

   ```
   extern ADC_HandleTypeDef hadc1;     /* defined in main.c */
   ```

   **In `Core/Src/stm32f4xx_it.c`, at the end:**

   Code to type: ADC_IRQHandler() in stm32f4xx_it.c

   **In `Core/Src/main.c`, at the end:**

   Code to type: HAL_ADC_ConvCpltCallback() in main.c
3. Move the printing out of the old reading function. Write `adc1_PrintValue()` after `adc1_Init()`, delete `adc1_ReadAndPrint()`, its prototype and the define `ADC_TIMEOUT_MS`, and replace the `while (1)` loop with the final version. Build and flash.

   **In `Core/Src/main.c`, after `adc1_Init()`:**

   Code to type: adc1_PrintValue()

   **In `Core/Src/main.c`, `main()`, replacing the loop:**

   Code to type: the final while (1) loop of Project 2

Verify on the board

on the terminal nothing changes: `m` prints the greeting and `c` prints one reading, which follows the potentiometer as in Project 1. To see that the interrupt really delivers it, start a debug session, set a breakpoint inside `HAL_ADC_ConvCpltCallback()` and send `c`. The program stops there, and the call stack shows the chain from the figure: `ADC_IRQHandler` → `HAL_ADC_IRQHandler` → `HAL_ADC_ConvCpltCallback`.

**Why `c` no longer waits.** `HAL_ADC_Start_IT()` returns as soon as the conversion has started. The 3.4 µs of conversion pass while the loop goes on, and the result comes back through `adcDone`. With one conversion the saving is tiny, but the pattern is what matters: start, keep working, and react when the hardware says it is done.

**Why the `if` combines two conditions.** C evaluates `&&` from left to right and stops at the first false operand. So `HAL_ADC_Start_IT()` is called only when the command is `c`, and the error message appears only if that call fails.

Break it

Two experiments, one after the other.

First, in `adc1_Init()`, comment out `HAL_NVIC_EnableIRQ(ADC_IRQn);` and flash. `m` still answers, the LED keeps blinking, but `c` never answers. The conversion does happen and the EOC flag is set, but the second switch is off: the NVIC ignores the request, so the callback never runs and `adcDone` stays 0. Restore the line.

Second, in `HAL_UART_RxCpltCallback()`, comment out the call to `HAL_UART_Receive_IT()` and flash. The first key you send works; every key after it is ignored, while the LED keeps blinking. The first reception switched the receive interrupt off, and nobody asked for the next character. The heartbeat rule says it: the CPU is fine, the path from the terminal is broken. Restore the line when you are done.

### Review questions

1. `HAL_ADC_Start_IT()` returns before the conversion ends. Where, and by which function, is the result read?
2. Name the two switches that must be on for the ADC to interrupt the CPU, and the line of code that turns on each one.
3. Write the four links of the interrupt chain for the ADC, and say in which file each one lives.
4. You name the handler `ADC1_IRQHandler`. Does the project compile? What happens the first time you send `c`?
5. Why are `hadc1` and `huart2` global, while `adc1_PrintValue()` is `static`?
6. Why are `dataReceive`, `adcRawData` and `adcDone` `volatile`? What could an optimizing compiler do to the loop without it?
7. Why does `HAL_ADC_ConvCpltCallback()` only store the value and raise a flag, instead of printing the result itself?
8. A second key arrives between the test `dataReceive == 'c'` and the line `dataReceive = 0;`. What happens to it? Is that a problem for a person typing? And for a program sending commands quickly?
9. To sample a signal 10 000 times per second with this design, how many ADC interrupts per second would the CPU serve? What would you like the hardware to do instead?

Project 3

## Timer trigger and DMA

Project 3 turns the board into a small sampling instrument. TIM3 starts one conversion every 25 µs, exactly, without the CPU. The DMA copies each result into a buffer of 1024 samples, also without the CPU. When `c` arrives, the board captures 25.6 ms of signal, measures it, and can send the whole waveform to CoolTerm to be plotted.

### Goal

- TIM3 runs at 40 kHz, sends a trigger to the ADC at every update, and shows that sampling clock on PC9.
- One command `c` captures 1024 samples into RAM through DMA2 Stream0, while PA11 marks the capture.
- The board prints the minimum, maximum, mean, peak-to-peak voltage and frequency of the captured signal, using only integer math.
- The command `s` sends the capture, one value per line, so CoolTerm can plot it.
- You can see aliasing happen: a 39 kHz signal that the board measures as 1 kHz.

Project layout at the end of Project 3:

```
hal_adc_dma/                         ← a copy of hal_adc_interrupt (Project 2)
├── CMakeLists.txt                   ← unchanged
├── Core/
│   ├── Inc/                         ← unchanged
│   └── Src/
│       ├── main.c                   ← + TIM3, DMA, capture, measurements
│       └── stm32f4xx_it.c           ← + DMA2_Stream0_IRQHandler()
└── Drivers/, startup file, linker script (unchanged)
```

### New concepts

**Sampling at a fixed rate.** To describe a signal with samples, the samples must be taken at equal intervals: every Ts seconds, which is a sampling rate fs = 1/Ts. In Projects 1 and 2 the program decided when to start each conversion, so the interval depended on what the loop was doing. Here a timer decides, and the interval is as exact as the clock.

**TIM3 as the sampling clock.** TIM3 counts at 16 MHz (APB1 runs at 16 MHz). With prescaler 0 and ARR = 399 it overflows every 400 counts:

```
fs = 16 MHz / ((PSC + 1) × (ARR + 1)) = 16 MHz / (1 × 400) = 40 kHz      Ts = 25 µs
```

At every overflow (update event) TIM3 can send a pulse called TRGO to other peripherals. The ADC is configured to start a conversion on the rising edge of TIM3's TRGO (`ADC_EXTERNALTRIGCONV_T3_TRGO`). One conversion takes 3.4 µs, well inside the 25 µs.

**Seeing the sampling clock.** A trigger is an internal signal; you cannot probe it. So channel 4 of TIM3 also drives a PWM on PC9: high while the counter is below 200, low from 200 to 399. Its rising edge happens at the update event, the same instant as the trigger. On the oscilloscope, every rising edge on PC9 is one sample.

**The DMA moves the results.** At 40 kHz, an interrupt per conversion would cost the CPU 40 000 interrupts per second. The DMA (direct memory access) controller does the copying instead: each time the ADC finishes a conversion it asks the DMA, which copies the result from the ADC data register to the next position of `adcBuffer` and counts down. After 1024 copies it raises one interrupt: transfer complete. The CPU is involved once per capture, not once per sample.

**Stream, channel and width.** The STM32F411 has two DMA controllers with 8 streams each, and each stream serves a few peripherals through a channel number. ADC1 is served by DMA2, stream 0, channel 0 (the request mapping table is in RM0383, chapter "DMA controller"). The ADC result is 12 bits, so both sides of the transfer are half-words (16 bits), and the buffer is an array of `uint16_t`. In normal mode the stream stops after the last transfer: one capture per start.

**The DMA handle and `__HAL_LINKDMA`.** The DMA stream has its own handle, `hdma_adc1`. `__HAL_LINKDMA(&hadc1, DMA_Handle, hdma_adc1)` stores its address inside `hadc1`, and that is how `HAL_ADC_Start_DMA()` finds the stream. The handle must be global: a handle declared inside a function disappears when the function returns, and the DMA would later use memory that belongs to something else.

**The same callback, a different path.** When the transfer completes, the chain is `DMA2_Stream0_IRQHandler()` → `HAL_DMA_IRQHandler()` → the HAL's internal ADC function → `HAL_ADC_ConvCpltCallback()`. Your callback has the same name as in Project 2, but now it means "the buffer is full", not "one conversion ended".

**Nyquist and aliasing.** Sampled at fs, a signal can only be described up to fs/2, here 20 kHz. A faster signal does not disappear: its samples land on a slower wave, called an alias. A 39 kHz sine sampled at 40 kHz gives exactly the same samples as a 1 kHz sine. After sampling, nothing in the numbers can tell them apart. That is why real instruments put an analog low-pass filter in front of the ADC.

**Connecting a signal generator.** The ADC pin accepts only 0 V to 3.3 V. A generator's default output swings around 0 V, so the negative half would be outside the range. Set a DC offset of 1.65 V and an amplitude of at most 2.4 Vpp (the signal then stays between 0.45 V and 2.85 V), check it with the oscilloscope before you connect it, and put a 1 kΩ resistor in series between the generator and PB0. Connect the generator's ground to the board's GND.

**Integer math only.** Printing a `float` with `%f` needs extra support in the C library, which the project does not include: the number would simply not appear. Every value in this project is computed and printed as an integer, in millivolts and hertz.

### 3.ACreate the project from Project 2

1. Copy the folder `hal_adc_interrupt` and name the copy `hal_adc_dma`. Delete the `build/` folder inside the copy.
2. Open `hal_adc_dma` in VS Code and build.
3. Flash the board and connect the serial terminal.

Verify on the board

the board behaves exactly like Project 2: `m` prints the greeting and `c` prints one reading.

### 3.BThe sampling clock: TIM3 on PC9

1. At the top of `main.c`, add the two constants of the sampling clock, the TIM3 handle next to `htim11`, and the prototype of its init function. The TIM driver is already compiled: the heartbeat uses it.

   **In `Core/Src/main.c`, top of the file:**

   ```
   #define SAMPLE_RATE_HZ       40000U   /* TIM3 update rate = ADC trigger rate */
   #define SAMPLE_PERIOD_TICKS  400U     /* 16 MHz / 40 kHz                     */

   TIM_HandleTypeDef htim3;

   static void tim3_Init(void);
   ```
2. Write `tim3_Init()` after `tim11_Init()`, in three parts: clocks and pin, time base and channel, trigger and start.

   **In `Core/Src/main.c`, `tim3_Init()`, part 1:**

   Code to type: tim3_Init(), part 1: clocks and PC9

   **In `Core/Src/main.c`, `tim3_Init()`, part 2:**

   Code to type: tim3_Init(), part 2: time base and PWM channel

   **In `Core/Src/main.c`, `tim3_Init()`, part 3:**

   Code to type: tim3_Init(), part 3: TRGO and start
3. In `main()`, call `tim3_Init()` after `adc1_Init()`. Build and flash, and connect an oscilloscope probe to PC9.

   **In `Core/Src/main.c`, `main()`:**

   ```
   adc1_Init();
   tim3_Init();          /* sampling clock: 40 kHz on PC9, TRGO for the ADC */
   ```

Verify on the board

the oscilloscope shows a square wave on PC9: 40.0 kHz, period 25 µs, high for 12.5 µs. The terminal behaves as before; nothing uses the trigger yet.

**Why no interrupt for TIM3.** The timer does its whole job in hardware: it produces the PWM and the trigger by itself. The CPU never needs to know when TIM3 overflows.

### 3.CCapture 1024 samples with DMA

1. Prepare the capture. At the top of `main.c`, add the buffer, the DMA handle, the marker pin and the new prototypes. Delete what Project 2 used for single readings: `adcRawData`, `adc1_PrintValue()` and its prototype. Then add PA11 at the end of `gpio_Init()`.

   **In `Core/Src/main.c`, top of the file:**

   ```
   #define ADC_BUFFER_SIZE      1024U    /* 1024 samples = 25.6 ms at 40 kHz */
   #define MARK_PORT            GPIOA    /* PA11: high while a capture runs   */
   #define MARK_PIN             GPIO_PIN_11

   DMA_HandleTypeDef hdma_adc1;                  /* global: stm32f4xx_it.c needs it */
   static uint16_t adcBuffer[ADC_BUFFER_SIZE];   /* filled by the DMA               */

   static void adc1_StartCapture(void);
   ```

   **In `Core/Src/main.c`, end of `gpio_Init()`:**

   Code to type: gpio_Init(), the new PA11 marker
2. Rewrite `adc1_Init()` from the beginning: it now also brings up the DMA stream, and the ADC waits for TIM3 instead of a software start. Type it in four parts. Then add the DMA handler to `stm32f4xx_it.c`.

   **In `Core/Src/main.c`, `adc1_Init()`, part 1:**

   Code to type: adc1_Init() for DMA, part 1: clocks and pin

   **In `Core/Src/main.c`, `adc1_Init()`, part 2:**

   Code to type: adc1_Init() for DMA, part 2: the DMA stream

   **In `Core/Src/main.c`, `adc1_Init()`, part 3:**

   Code to type: adc1_Init() for DMA, part 3: HAL_ADC_Init with the TIM3 trigger

   **In `Core/Src/main.c`, `adc1_Init()`, part 4:**

   Code to type: adc1_Init() for DMA, part 4: channel and NVIC

   **In `Core/Src/stm32f4xx_it.c`, after the `#include` lines:**

   ```
   extern DMA_HandleTypeDef hdma_adc1;   /* defined in main.c */
   ```

   **In `Core/Src/stm32f4xx_it.c`, at the end:**

   Code to type: DMA2_Stream0_IRQHandler() in stm32f4xx_it.c
3. Start and finish a capture. Write `adc1_StartCapture()` after `adc1_Init()`, replace `HAL_ADC_ConvCpltCallback()` with the new version, and replace the `while (1)` loop. Build and flash.

   **In `Core/Src/main.c`, after `adc1_Init()`:**

   Code to type: adc1_StartCapture()

   **In `Core/Src/main.c`, replacing `HAL_ADC_ConvCpltCallback()`:**

   Code to type: HAL_ADC_ConvCpltCallback() for DMA

   **In `Core/Src/main.c`, `main()`, replacing the loop:**

   Code to type: the while (1) loop of Checkpoint 3.C

Verify on the board

each `c` prints `capture done`. On the oscilloscope, trigger on PA11: it goes high when `c` arrives and low 25.6 ms later, while PC9 keeps running. Count the PC9 rising edges inside the PA11 pulse: 1024 samples, one per edge.

**Why the ADC is stopped in the callback.** After the last transfer the DMA stops, but TIM3 keeps sending triggers and the ADC keeps converting. The next result would find the previous one still in the data register, and the ADC would report an overrun. `HAL_ADC_Stop_DMA()` switches the ADC off until the next `c`.

**Why the cast `(uint32_t *)adcBuffer`.** `HAL_ADC_Start_DMA()` declares its buffer as `uint32_t *` for every possible configuration. The DMA does not look at the C type: it writes half-words, because that is what `MemDataAlignment` says. The cast only satisfies the compiler; the buffer really is 1024 `uint16_t`.

### 3.DMeasure the capture

1. Add a small structure for the statistics and the prototypes of three new functions, at the top of `main.c`.

   **In `Core/Src/main.c`, top of the file:**

   ```
   /* Statistics of one capture, in raw counts */
   typedef struct
   {
       uint32_t min;
       uint32_t max;
       uint32_t mean;
   } AdcStats;

   static uint32_t adc1_ToMillivolts(uint32_t raw);
   static AdcStats adc1_ComputeStats(void);
   static void adc1_PrintMeasurements(void);
   ```
2. Write the three functions after `adc1_StartCapture()`.

   **In `Core/Src/main.c`, after `adc1_StartCapture()`:**

   Code to type: adc1_ToMillivolts() and adc1_ComputeStats()

   Code to type: adc1_PrintMeasurements()
3. In the loop, replace the line that prints `capture done` with a call to the new function. Build and flash.

   **In `Core/Src/main.c`, inside `while (1)`, part 2 of the loop:**

   ```
   if (adcDone)
   {
       adcDone = 0;
       adc1_PrintMeasurements();
   }
   ```

Verify on the board

with the potentiometer on PB0, `c` prints a line such as `min 1642 max 1650 mean 1646 Vpp 8 (mV)`. The three voltages are close to each other, and to your multimeter: the input is DC. The few millivolts of `Vpp` are the noise of 1024 samples, now visible at once.

**Why the sum fits in 32 bits.** The largest possible sum is 1024 × 4095 = 4 193 280, far below the 4 294 967 295 that `uint32_t` can hold. With a buffer 1000 times longer it would no longer fit: always check the worst case of an accumulator.

### 3.EMeasure a frequency and plot the signal

1. Connect the signal generator, following the rules in New concepts: sine, 1 kHz, offset 1.65 V, 2 Vpp, 1 kΩ in series, grounds connected. Check it on the oscilloscope first.
2. Add the frequency measurement. Write `adc1_MeasureFrequency()` with its constant and prototype, and add the frequency lines at the end of `adc1_PrintMeasurements()`, after its `HAL_UART_Transmit()`.

   **In `Core/Src/main.c`, top of the file:**

   ```
   #define MIN_SWING_COUNTS     100U     /* below ~80 mV peak-to-peak: no signal */

   static uint32_t adc1_MeasureFrequency(AdcStats st);
   ```

   **In `Core/Src/main.c`, after `adc1_ComputeStats()`:**

   Code to type: adc1_MeasureFrequency()

   **In `Core/Src/main.c`, end of `adc1_PrintMeasurements()`:**

   Code to type: the frequency lines at the end of adc1_PrintMeasurements()
3. Add the command that sends the capture. Write `adc1_SendSamples()` with its prototype, and add the `s` command to the loop, next to `c`. Build and flash.

   **In `Core/Src/main.c`, top of the file:**

   ```
   static void adc1_SendSamples(void);
   ```

   **In `Core/Src/main.c`, after `adc1_PrintMeasurements()`:**

   Code to type: adc1_SendSamples()

   **In `Core/Src/main.c`, inside `while (1)`, next to the `c` command:**

   ```
   if (dataReceive == 's')
   {
       adc1_SendSamples();              /* the last capture, for the plot */
   }
   ```

Verify on the board

`c` prints the statistics and `f = 1000 Hz (40 samples per period)`; change the generator to 500 Hz and 2 kHz and the board follows. With the potentiometer instead of the generator it answers `f: no period found`. Then send `c` followed by `s`, and open CoolTerm's plot tab: 1024 points, 25 periods of a clean sine, 40 points per period, between about 650 mV and 2650 mV.

**Why hysteresis.** Near the mean, noise makes the signal cross back and forth several times in a few samples. Counting every crossing would give a frequency far too high. With hysteresis a crossing counts only when the signal goes above the middle level plus 1/8 of the swing, and the next one only after it has gone below the middle level minus 1/8 of the swing. The middle level is (min + max) / 2: for a sine it equals the mean, and it can never drop below 0, so the unsigned subtraction is always safe.

**Why first and last crossing, and not "crossings per 25.6 ms".** Counting whole periods inside the window gives an error of up to one period: at 1 kHz that is 1 in 25, a 4 % error. Measuring the time between the first and the last crossing gives an error of up to one sample in about 1000: 0.1 %.

Break it

Two experiments, one after the other.

First, aliasing. Keep the generator connected, send `c` at 1 kHz, and note the result: `f = 1000 Hz`. Now set the generator to 39 kHz and send `c`, then `s`. The board says `f = 1000 Hz`, and CoolTerm plots a clean 1 kHz sine. Nothing in the samples is wrong: a 39 kHz sine sampled every 25 µs gives the same numbers as a 1 kHz sine. Try 35 kHz and 45 kHz: the board measures 5 kHz for both. Any input above fs/2 = 20 kHz folds back below it, to its distance from the nearest multiple of fs. (Avoid inputs close to 20 kHz or their aliases: with only about two samples per period, the crossing detector itself starts to miss periods.) The oscilloscope, which samples much faster, shows the real 39 kHz.

Second, forget the link. In `adc1_Init()`, comment out the line `__HAL_LINKDMA(&hadc1, DMA_Handle, hdma_adc1);` and flash. The program starts normally, but the first `c` freezes the LED. The heartbeat rule says the CPU is stuck. `HAL_ADC_Start_DMA()` writes through `hadc1.DMA_Handle`, which is still a null pointer; that write is illegal and the CPU ends in `HardFault_Handler()`. In a debug session, pause the program to see where it stopped. Restore the line when you are done.

### Review questions

1. With PSC = 0 and ARR = 399 the sampling rate is 40 kHz. Which ARR gives 8 kHz? Which is the highest frequency you could then measure without aliasing?
2. Why does a rising edge on PC9 mark the instant the ADC starts a conversion?
3. Name the four settings of the DMA stream that describe the transfer (direction, the two increments, the width), and why each one has the value it has.
4. What does `__HAL_LINKDMA` do, and what happened in the Break it when it was missing?
5. In Project 2, `HAL_ADC_ConvCpltCallback()` meant "one conversion ended". What does it mean in Project 3, and which interrupt handler calls it?
6. How many interrupts does the CPU serve for one capture of 1024 samples in Project 3? And how many would Project 2's design need for the same capture?
7. What would the board measure for a 41 kHz input? And for 30 kHz? Draw the samples to check your answer.
8. Why does the frequency measurement need hysteresis and a minimum swing? What would it print for the potentiometer without them?
9. The capture is 25.6 ms long. What is the lowest frequency the board can measure with at least two rising crossings? How would you change the program to measure 10 Hz?

## Appendix — C notes

Four details of the C language appear in every project of this guide. Each note below explains one of them; read it the first time you meet it in the code.

### Unsigned constants: `0U`, `64U`, `0x20U`

A number written in the code, like `64`, is a constant of type `int`: a signed integer. The suffix `U` makes it `unsigned int`: `64U` has the same value, but its type is unsigned. The suffix works with hexadecimal numbers too: `0x20U` is 32, unsigned. In this guide you meet it in `4095U`, `3300U`, `40000U` and `1024U`.

Almost everything in a microcontroller program is unsigned: register values, sizes, counters, ADC results (`uint32_t`, `uint16_t`). When C mixes a signed and an unsigned value in one operation, it first converts the signed one to unsigned, and a negative number becomes a huge positive one:

```
-1 < 1      /* true:  both values are signed                          */
-1 < 1U     /* false: -1 becomes 4294967295 before the comparison     */
```

Writing `U` keeps both sides of an operation unsigned, so this conversion never happens by surprise. The compiler warns about such mixes (`comparison of integer expressions of different signedness`), and coding standards for embedded C, such as MISRA C, require the `U` on every unsigned constant.

The suffix is a good habit, not something the compiler always needs: `lastReadMs = 0` works because 0 is the same value in both types. On the Cortex-M4, `int` and `unsigned int` are 32 bits wide, so `U` covers any 32-bit value.

### Casts and `(void)`

A cast is a type name in parentheses written in front of an expression: `(type)expression`. For a value, it converts the value to that type. For a pointer, it tells the compiler to treat the address as pointing to another type. The guide uses three of them:

| In the guide | What the cast does |
| --- | --- |
| `(uint8_t *)msg` | `HAL_UART_Transmit()` expects a pointer to bytes (`uint8_t *`), and `msg` is an array of `char`. The bytes in memory are the same; only the type the compiler sees changes. |
| `(uint32_t *)adcBuffer` | `HAL_ADC_Start_DMA()` declares its buffer as `uint32_t *`; the DMA writes half-words anyway (Project 3). |
| `(unsigned long)raw` | Converts the value to the exact type that `%lu` expects in `snprintf()` (see the last note). |

A cast on a pointer changes no data in memory. A cast on a value can change the value when the new type is smaller: `(uint8_t)300` is 44, because only the lowest 8 bits are kept (300 is `0x12C`, and the lowest 8 bits are `0x2C`). Write a cast only when you know why the two types differ.

`(void)` has two more uses. Written in front of a function call, it throws the returned value away on purpose:

```
(void)HAL_UART_Transmit(&huart2, (uint8_t *)msg, strlen(msg), 100);
```

`HAL_UART_Transmit()` returns a status (`HAL_OK`, `HAL_TIMEOUT`...). The program behaves the same with or without the `(void)`; it tells the reader, and the tools that check code against rules such as MISRA C, that ignoring the status was a decision and not a mistake. In this guide the text messages ignore that status without writing `(void)`, to keep the lines short, and every call whose failure matters (`HAL_ADC_Init()`, `HAL_ADC_Start_DMA()`...) is checked with an `if`.

Written between the parentheses of a function declaration, `(void)` means "this function takes no parameters": `static void adc1_Init(void)`. Empty parentheses, `adc1_Init()`, mean "parameters not specified" in C, so the compiler cannot check the calls; with `(void)` it rejects a wrong call such as `adc1_Init(5)`.

### Strings end with `'\0'`

C has no string type. A string is an array of `char` whose text ends with the null character `'\0'`: a byte with the value 0 (not to be confused with the `NULL` pointer). Every function that works with strings, such as `strlen()`, `strcmp()` or `snprintf()` with `%s`, reads characters until it finds that `'\0'`: it is the only way to know where the text ends.

```
char msg[] = "Hello";              /* 6 bytes: 'H' 'e' 'l' 'l' 'o' '\0'          */
sizeof(msg)                        /* 6: the size of the array, '\0' included    */
strlen(msg)                        /* 5: the characters before the '\0'          */
char letters[3] = {'a', 'b', 'c'}; /* an array of char, but NOT a string: no '\0' */
```

The compiler adds the `'\0'` to every text written between double quotes. That is why `main()` sends `sizeof(msg) - 1` bytes: the terminal must receive the 5 letters, not the invisible `'\0'`. With an array that has no `'\0'`, like `letters`, `strlen()` keeps reading past the end of the array into whatever memory follows, and returns a wrong length or crashes the program.

### How `snprintf()` works

`snprintf()` writes formatted text into an array of `char`:

```
snprintf(buffer, size, format, value1, value2, ...);
```

- `buffer` is the array that receives the text, and `size` is its size, usually written `sizeof(buffer)`.
- `format` is a text in which each conversion, starting with `%`, is replaced by the next value, in order.
- It always ends the text with `'\0'`, and never writes more than `size` bytes, the `'\0'` included. A text that does not fit is cut.
- It returns the length the complete text would have, without the `'\0'`. A returned value equal to or larger than `size` means the text was cut.

An example from Project 1, with `raw` = 2048 and `millivolts` = 1650:

```
snprintf(msg, sizeof(msg), "adc = %lu (%lu mV)\r\n",
         (unsigned long)raw, (unsigned long)millivolts);
/* msg now holds "adc = 2048 (1650 mV)\r\n" and its '\0'; the call returns 22 */
```

The basic conversions:

| Conversion | Prints | Value | Result |
| --- | --- | --- | --- |
| `%d` | a signed integer, in decimal | `-7` | `-7` |
| `%u` | an unsigned integer, in decimal | `42U` | `42` |
| `%lu` | an `unsigned long`, in decimal | `(unsigned long)2048` | `2048` |
| `%x`, `%X` | an unsigned integer, in hexadecimal | `255U` | `ff`, `FF` |
| `%c` | one character | `'A'` | `A` |
| `%s` | a string, up to its `'\0'` | `"PB0"` | `PB0` |
| `%%` | the character `%` itself | (none) | `%` |

A number between the `%` and the letter sets a minimum width. A leading `0` fills the width with zeros, and a `-` aligns the value to the left:

| Format | Value | Result |
| --- | --- | --- |
| `[%5u]` | 42 | `[ 42]` |
| `[%-5u]` | 42 | `[42 ]` |
| `[%05u]` | 42 | `[00042]` |
| `0x%02X` | 10 | `0x0A` |

The conversion must match the type of its value: `%lu` reads an `unsigned long`, and given another type it prints garbage. `uint32_t` is `unsigned long` with the ARM compiler but `unsigned int` with most PC compilers, so the guide always writes the cast `(unsigned long)` in front of the value: then `%lu` is right on any compiler.

`\r` and `\n` are not conversions. They are escape sequences of C text: carriage return and line feed, which together end a line in the terminal. And `%f`, which prints `float` values, is not available in these projects (see "Integer math only" in Project 3).

**Why the size argument matters.** With `char small[8];`, the call `snprintf(small, sizeof(small), "adc = %u", 4095U)` stores `adc = 4` and its `'\0'` (8 bytes) and returns 10: the text was cut, but nothing outside `small` was touched. `sprintf()`, which has no size argument, would have written all 11 bytes into the 8-byte array and damaged the memory that follows it.

Built on 2026-11-19 from adc-guide-EN.md. References: UM1725 (HAL drivers) and RM0383 (STM32F411 reference manual).