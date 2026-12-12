# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

Firmware for a Raspberry Pi Pico (RP2040) that acts as an SCPI-controlled LCU (Logic Converter Unit) controller. It exposes a SCPI command set over a serial RS485 link (UART0) for setting radio frequency, antenna, and radio selection on external hardware, and shows status on an I2C LCD. See `README.md` for the full SCPI command reference (this is the authoritative spec for parser behavior — keep it in sync with `src/main.cpp` when commands change).

Built with PlatformIO, `framework = arduino` (arduino-pico core), single environment `pico` in `platformio.ini`.

## Build / Upload / Debug

```bash
pio run                       # build
pio run -t upload             # build and flash (upload_protocol = jlink)
pio run -t clean              # clean build artifacts
pio device monitor             # serial monitor
pio check                      # static analysis (if configured)
```

There are no unit tests. Verification is done by flashing and exercising SCPI commands over the RS485/UART0 link, e.g.:

```bash
echo "*IDN?" > /dev/ttyUSB0
```

`test/e2e/` holds the Manchester end-to-end test: a second Pico (`pio run -e capture`, `test/e2e/capture/`) samples DATA at 16 MHz and streams it over USB to `test/e2e/e2e_manchester.py`, which sends `SOUR:FREQ:CW` to the DUT and decodes/compares both frames (`--selftest` checks the decoder offline). Feed it from DATA_A (non-inverted, two IC2a buffers) via a 5V→3.3V divider; DATA_B is inverted (`--invert`). BCD/CLOCK capture is not covered yet.

Debugging uses a J-Link probe (`debug_tool = custom`, see `platformio.ini` for the OpenOCD/gdb init sequence and SVD path).

Trunk (`.trunk/trunk.yaml`) runs `black`/`isort`/`ruff` on Python and `prettier`/`markdownlint` on Markdown/JSON — it does not lint the C++ firmware code. Run `trunk check` only if touching `scripts/pioasm_build.py` or docs.

## Architecture

### PIO code generation (build-time)

`src/*.pio` (currently `manchester40.pio` and `shift16.pio`) are PIO assembly programs. `scripts/pioasm_build.py` runs as a PlatformIO `pre:` extra script and invokes `pioasm` to compile each `src/<name>.pio` into `include/generated/<name>.h`.

**Gotcha:** `src/main.cpp` includes `"manchester40.pio.h"` / `"shift16.pio.h"` (note the `.pio.h` suffix), and matching pre-generated copies of these headers already exist committed directly in `src/` (`src/manchester40.pio.h`, `src/shift16.pio.h`) — these are what actually get included, since `src/` is on the include path. The `include/generated/*.h` output from the build script (named without `.pio` in the stem) is a second, separately-tracked copy. When editing a `.pio` file, regenerate and update **both** the `src/*.pio.h` file the includes resolve to and let the build script refresh `include/generated/`, or the two can silently drift. All of these `*.pio.h`/`include/generated/*.h` files are pioasm output — never hand-edit them.

### Frequency signaling — two competing encodings

The firmware currently supports two separate PIO-driven output paths for transmitting the tuned frequency to the external Logic Converter Unit, only one of which is wired up at a time in `SetFrequency()`:

- **Manchester (`manchester40.pio` / `pio0`, state machine `smManchester`)**: `ManchesterEncodeFrequency()` packs a 20-bit sync+frequency+parity word (weighted in MHz, see comment above the function) into a 5-byte buffer, sent as two identical back-to-back frames via `sendManchesterBurst()`.
- **16-bit shift-out (`shift16.pio` / `pio1`, state machine `smShift16`)**: implements the ARC 231 antenna tune interface (CE 1207 Appendix 3): `send16()` pushes a raw 16-bit word (`frequency10k`, or a BCD/exception-coded word from `bcdEncodeFrequency()`, weighted per that document's Table 3.1) that PIO1 clocks out LSB-first on DATA/CLOCK at 1.0 MHz, CLOCK idling high. STROBE (active low, idling high) is generated entirely inside the PIO program via a side-set pin with cycle-counted delays — not an ARM-core ISR — so its ~1.9us pre-delay and ~1.25us pulse width are deterministic and unaffected by other interrupts.

Which path is active is selected by `#define FREQ_ENCODING_MANCHESTER` near the top of `src/main.cpp` (default `1`), which guards both the `setup()` init call and the `SetFrequency()` encode/send call — flip it to `0` to build for shift16 instead of hand-toggling comments. Manchester is the primary encoding; shift16 is deliberately kept as a ready fallback in case it is needed later, so don't remove it as dead code.

**Gotcha:** `sendManchesterBurst()`/`send16()` end with a spin-wait on `pio_sm_is_tx_fifo_empty()`. If the corresponding state machine was never `pio_sm_set_enabled()`'d (e.g. calling `send16()` while `shift16Init()` wasn't run), this hangs forever. Since `watchdog_update()` only runs inside `loop()`, a hang anywhere in `setup()` shows up as the board watchdog-resetting every ~5s, not an obvious crash.

### Pin mapping and board variant

Only hardware v5 (RS485 interface) is supported; the pin `#define` block in `src/main.cpp` holds its GPIOs. The older v4/Uno-adapter variants are gone. `RSEL0-2`/`ANTSEL0-1` are read as tristated inputs with external pull-ups in the Logic Converter Unit hardware — `pinLow()`/`pinTristate()` drive selection by toggling direction, not output level (open-drain style signaling), matching the antenna/radio truth tables in `SetAntenna()`/`SetRadio()` and their inverse readers `ReadAntennaSelection()`/`ReadRadioSelection()`.

### SCPI command dispatch

`instrument` (`SCPI_Parser` from the vendored `lib/Vrekrer SCPI parser`) is configured once in `setup()` via `RegisterCommand()`. `loop()` calls `instrument.ProcessInput(Serial1, "\n")` whenever data is available on `Serial1` (UART0, remapped to GP0/GP1, 115200 baud). Errors are tracked in `instrument.last_error` and reported via the `SYSTem:ERRor?` handler (`GetLastError`); see the error code table in `README.md`. **When adding SCPI commands, the parser's token/command array size must be increased** (a compile-time constant in the Vrekrer library — see `README.md` notes section).

### Runtime structure

- `runtime_init_setup_sysclk()` is registered via `PICO_RUNTIME_INIT_FUNC_RUNTIME` to drop the system clock to 75 MHz *before* `setup()` runs, for power reasons; it also re-parents `clk_peri`/`clk_adc` off the now-slower `clk_sys`.
- A 5-second hardware watchdog (`watchdog_enable`) is fed once per `loop()` iteration; `*RST` triggers `watchdog_reboot()` and spins until reset.
- `running` (set by `INIT`/`ABORt` commands) gates whether `SetFrequency()` accepts a new frequency and whether the battery-status/antenna-radio-poll logic in `loop()` runs — LCD/I2C reads are skipped during active tuning to avoid disturbing timing-critical PIO output.
- `AsyncTimer batteryStatusTimer` polls the openUPS2 (SMBus/I2C via `readSmBus()`) every 60s for LCD display, only while `!running`.

### Frequency parsing

`parseFrequency10k()` accepts a free-form string with optional `Hz`/`kHz`/`MHz`/`GHz` suffix (default MHz), rounds to 10 kHz resolution, and clamps to the valid tuning range (30.00–512.00 MHz, encoded as 3000–51200 in 10 kHz units). This is independent of which downstream encoding (`ManchesterEncodeFrequency` vs `bcdEncodeFrequency`/raw `send16`) consumes the result.
