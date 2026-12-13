# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

Firmware for a Raspberry Pi Pico (RP2040, despite the repo name) that acts as an SCPI-controlled LCU (Logic Converter Unit) controller. It exposes a SCPI command set over a serial RS485 link (UART0) for setting radio frequency, antenna, and radio selection on external hardware, and shows status on an I2C LCD. See `README.md` for the SCPI command reference; update it when commands change, and where the two disagree `src/main.cpp` is correct.

Built with PlatformIO, `framework = arduino` (arduino-pico core). Environments: `pico` (firmware, the default) and `capture` (e2e logic-capture Pico).

## Build / Upload / Debug

```bash
pio run                       # build firmware
pio run -t upload             # build and flash via picotool
pio run -e capture            # build the e2e capture firmware
pio run -t clean              # clean build artifacts
pio device monitor -b 115200  # serial monitor
python test/e2e/e2e_manchester.py --selftest   # offline decoder check, no hardware
```

There are no unit tests. Verification is done by flashing and exercising SCPI commands over the RS485/UART0 link, e.g.:

```bash
stty -F /dev/ttyUSB0 115200 raw && echo "*IDN?" > /dev/ttyUSB0
```

`test/e2e/` holds the Manchester end-to-end test: a second Pico (`pio run -e capture`, `test/e2e/capture/`) samples DATA at 16 MHz and streams it over USB to `test/e2e/e2e_manchester.py`, which sends `SOUR:FREQ:CW` to the DUT and decodes/compares both frames (`--selftest` checks the decoder offline). Feed it from DATA_A (non-inverted, two IC2a buffers) via a 5V→3.3V level shifter (BSS138); DATA_B is inverted (`--invert`). BCD/CLOCK capture is not covered yet.

Debugging: `debug_tool = custom`, gdb attaches to a server on `localhost:3333` (see `platformio.ini` for the init sequence and SVD path).

Trunk (`.trunk/trunk.yaml`) runs `black`/`isort`/`ruff` on Python and `prettier`/`markdownlint` on Markdown/JSON; it does not lint the C++ firmware code. Run `trunk check` only if touching Python or docs.

## Architecture

### PIO code generation (build-time)

`src/*.pio` (`manchester40.pio`, `shift16.pio`) are PIO assembly programs. The PlatformIO platform regenerates `src/<name>.pio.h`, which `src/main.cpp` includes, whenever the `.pio` file is newer. Commit both together and never hand-edit the header. `test/e2e/capture/capture.pio.h` is outside `src/`, so regenerate it manually with `pioasm`.

### Frequency signaling — two competing encodings

The firmware currently supports two separate PIO-driven output paths for transmitting the tuned frequency to the external Logic Converter Unit, only one of which is wired up at a time in `SetFrequency()`:

- **Manchester (`manchester40.pio` / `pio0`, state machine `smManchester`)**: `ManchesterEncodeFrequency()` packs a 20-bit sync+frequency+parity word (weighted in MHz, see comment above the function) into a 5-byte buffer, sent as two identical back-to-back frames via `sendManchesterBurst()`.
- **16-bit shift-out (`shift16.pio` / `pio1`, state machine `smShift16`)**: implements the ARC 231 antenna tune interface (CE 1207 Appendix 3): `send16()` pushes a raw 16-bit word (`frequency10k`, or a BCD/exception-coded word from `bcdEncodeFrequency()`, weighted per that document's Table 3.1) that PIO1 clocks out LSB-first on DATA/CLOCK at 1.0 MHz, CLOCK idling high. STROBE (active low, idling high) is generated entirely inside the PIO program via a side-set pin with cycle-counted delays — not an ARM-core ISR — so its ~1.9us pre-delay and ~1.25us pulse width are deterministic and unaffected by other interrupts. Those levels are at the LCU: the buffer IC2a (74HC540) inverts, so `shift16.pio` idles CLOCK/STROBE low and `send16()` sends `~freq`.

Which path is active is selected by `#define FREQ_ENCODING_MANCHESTER` near the top of `src/main.cpp` (default `1`), which guards both the `setup()` init call and the `SetFrequency()` encode/send call — flip it to `0` to build for shift16 instead of hand-toggling comments. Manchester is the primary encoding; shift16 is deliberately kept as a ready fallback in case it is needed later, so don't remove it as dead code.

**Gotcha:** `sendManchesterBurst()`/`send16()` end with a spin-wait on `pio_sm_is_tx_fifo_empty()`. If the corresponding state machine was never `pio_sm_set_enabled()`'d (e.g. calling `send16()` while `shift16Init()` wasn't run), this hangs forever. Since `watchdog_update()` only runs inside `loop()`, a hang anywhere in `setup()` shows up as the board watchdog-resetting every ~5s, not an obvious crash.

### Pin mapping and board variant

Only hardware v5 (RS485 interface) is supported; the pin `#define` block in `src/main.cpp` holds its GPIOs. The older v4/Uno-adapter variants are gone. `RSEL0-2`/`ANTSEL0-1` are released as `INPUT_PULLUP` inputs (the Logic Converter Unit has its own pull-ups; the internal one keeps them high with no LCU attached) — `pinLow()`/`pinTristate()` drive selection by toggling direction, not output level (open-drain style signaling), matching the antenna/radio truth tables in `SetAntenna()`/`SetRadio()` and their inverse readers `ReadAntennaSelection()`/`ReadRadioSelection()`. Front-panel switches share these lines and can only add low levels, so the setters read the pins back. FAULT is open collector: the LCU pulls it low for no fault, high means fault (pull-up in hardware).

### SCPI command dispatch

`instrument` (`SCPI_Parser` from the vendored `lib/Vrekrer SCPI parser`) is configured once in `setup()` via `RegisterCommand()`. `loop()` calls `instrument.ProcessInput(Serial1, "\n")` whenever data is available on `Serial1` (UART0, remapped to GP0/GP1, 115200 baud). Errors are tracked in `instrument.last_error` and reported via the `SYSTem:ERRor?` handler (`GetLastError`); see the error code table in `README.md`. The Vrekrer parser defaults are `SCPI_MAX_COMMANDS`/`SCPI_MAX_TOKENS` = 30; raise them only when exceeding that.

### Runtime structure

- `runtime_init_setup_sysclk()` is registered via `PICO_RUNTIME_INIT_FUNC_RUNTIME` to drop the system clock to 75 MHz *before* `setup()` runs, for power reasons; it also re-parents `clk_peri`/`clk_adc` off the now-slower `clk_sys`.
- A 5-second hardware watchdog (`watchdog_enable`) is fed once per `loop()` iteration; `*RST` triggers `watchdog_reboot()` and spins until reset.
- `running` (set by `INIT`/`ABORt` commands) gates whether `SetFrequency()` accepts a new frequency and whether the battery-status/antenna-radio-poll logic in `loop()` runs — LCD/I2C reads are skipped during active tuning to avoid disturbing timing-critical PIO output.
- `AsyncTimer batteryStatusTimer` polls the openUPS2 (SMBus/I2C via `readSmBus()`) every 60s for LCD display, only while `!running`.

### Frequency parsing

`parseFrequency10k()` accepts a free-form string with optional `Hz`/`kHz`/`MHz`/`GHz` suffix (default MHz), rounds to 10 kHz resolution, and clamps to the valid tuning range (30.00–512.00 MHz, encoded as 3000–51200 in 10 kHz units). This is independent of which downstream encoding (`ManchesterEncodeFrequency` vs `bcdEncodeFrequency`/raw `send16`) consumes the result.
