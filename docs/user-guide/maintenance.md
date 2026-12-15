# Maintenance

For people who install firmware or work on the hardware. Operators start at [Getting started](getting-started.md).

## Install or update the firmware

### Before you start

- The project source and [PlatformIO](https://platformio.org/).
- A USB cable to the Raspberry Pi Pico in the unit.

### Steps

1. Open the case and connect the Pico to your computer. If it is not detected, hold **BOOTSEL** while plugging it in.

   ![Open unit with the Pico's USB socket and BOOTSEL button circled](images/usb-bootsel.jpg)
2. In the project folder, run `pio run -t upload`.
3. Wait for `SUCCESS`, then check `*IDN?` over RS485.

The unit restarts in `Ready`. It stores no settings, so there is nothing to back up or reset.

## Choose the LCU interface

The firmware is built for one of two interfaces:

| Value of `FREQ_ENCODING_MANCHESTER` | Interface |
|---|---|
| `1` (default) | Manchester (ARC210 / MR6000) |
| `0` (**experimental**) | 16-bit shift-out (ARC 231) |

1. Change the value near the top of `src/main.cpp`.
2. Install the firmware as above.

The commands stay the same. The 16-bit variant sends the frequency as a plain binary number of 10 kHz steps.

> ⚠️ *To confirm: the 16-bit variant has not been field tested on an ARC 231.*

## Configure the battery backup

The settings for the openUPS2 are in `openUPS/openUPS.cfg` (6S lithium-ion, 5000 mAh, 28 V output, input starting at 24 V and shutting down above 32 V).

Connect the openUPS2 by USB and write the settings with the [openUPS tool](https://github.com/mini-box/ups.git):

```bash
sudo ./openups -t openups -i openUPS/openUPS.cfg
```

⚠️ Use these settings only with a 6S lithium-ion pack. Wrong charge settings can damage a battery.

## Signals on the Pico

| Pin | Signal |
|---|---|
| GP0 / GP1 | Serial transmit / receive to the RS485 converter |
| GP4 / GP5 | Data / clock for display and battery backup |
| GP2, GP3, GP7 | DATA, CLOCK, STROBE to the LCU |
| GP6 | Output driver enable |
| GP8 | FAULT from the LCU (open collector, low = no fault) |
| GP9 | REMOTE (not yet in use) |
| GP13, GP12, GP11 | Radio select 0, 1, 2 |
| GP15, GP14 | Antenna select 0, 1 |

This matches LCU Control board v5 only.

## Check the frequency signal

A second Pico can record the DATA signal and compare it with what was sent. This works for the Manchester interface only.

⚠️ Connect the signal through a 5 V to 3.3 V level converter (BSS138 MOSFET circuit). A direct 5 V connection can damage the Pico.

1. Flash the second Pico with `pio run -e capture -t upload`, **with only that Pico connected**.
2. Connect DATA_A through the level converter to GP2 of the second Pico, and connect the grounds of both boards.
3. Run, adjusting both port names:

   ```bash
   python test/e2e/e2e_manchester.py --dut /dev/ttyUSB0 --cap /dev/ttyACM0
   ```

4. The last line reports how many frequencies passed.

The script needs the Python package `pyserial`. Use `--invert` if you connect DATA_B.

## Schematic and PCB components