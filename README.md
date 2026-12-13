# LCU Control Pico

SCPI-controlled RS485 LCU controller based on Raspberry Pico (RP2040) with Manchester-encoded serial frequency output, antenna switching, openUPS battery monitoring, and LCD status display.

Designed for remote operation over serial RS485 interface using standard SCPI commands compatible with tools like `netcat`, LabVIEW, Python VISA clients, or custom automation software. For example Rohde&Schwarz ELEKTRA.

---

## Features

- SCPI command parser over serial RS485 (UART0)
- Frequency control with flexible units:
  - Hz
  - kHz
  - MHz
  - GHz
- Manchester-encoded 20-bit serial frequency transmission
- 4-type antenna switching
- 7-type radio switching
- LCD status display
- openUPS battery monitoring via SMBus/I2C
- Watchdog auto recovery
- Lightweight embedded implementation for Raspberry Pico (RP2040)

---

## Hardware Overview

### Main Components

| Component                     | Purpose                              |
| ----------------------------- | ------------------------------------ |
| Raspbery Pico                 | Main controller                      |
| Serial differential interface | Manchester encoded frequency output  |
| Waveshare LCD1602             | Status display                       |
| Waveshare TTL-TO-RS485        | Serial RS485 converter and interface |
| openUPS                       | Battery backup and monitoring        |
| External Logic Converter Unit | Frequency decoder / antenna tuner    |

### References

- [Raspberry Pico Documentation](https://www.raspberrypi.com/documentation/microcontrollers/pico.html)
- [Waveshare LCD1602](https://www.waveshare.com/wiki/LCD1602_I2C_Module)
- [Waveshare TTL-TO-RS485](<https://www.waveshare.com/wiki/TTL_TO_RS485_(C)>)
- [Waveshare USB-TO-RS485](https://www.waveshare.com/wiki/USB_TO_RS485)

### System Clock

The RP2040 system clock is configured to run at 75 MHz (minimum) to optimize power consumption while maintaining functionality.

---

## Serial RS485 Interface

SCPI commands are sent via serial interface UART0 (GP0 & GP1 pins).

Example using Linux with USB to RS485 interface:

```bash
echo "*IDN?" > /dev/ttyUSB0
```

---

## Supported SCPI Commands

### Identification

#### Query Device ID

```scpi
*IDN?
```

Example:

```bash
echo "*IDN?" > /dev/ttyUSB0
```

Response:

```text
Mictronics,LCU-Control-Pico-RS485,0001,1.0
```

---

### Device Reset

#### Reboot Controller

```scpi
*RST
```

Example:

```bash
echo "*RST" > /dev/ttyUSB0
```

---

### Operation Status

#### Query Operation Complete

```scpi
*OPC?
```

Response:

| Value | Meaning            |
| ----- | ------------------ |
| `1`   | Operation complete |
| `0`   | Busy               |

#### Query Tuning Mode Status

```scpi
STATe?
```

Response:

| Value   | Meaning            |
| ------- | ------------------ |
| `RUN`   | Tuning mode active |
| `READY` | Device in standby  |

---

### Fault Monitoring

#### Query Logic Converter Fault

```scpi
*FAULT?
```

Returns the state of the FAULT input pin.

| Value | Meaning      |
| ----- | ------------ |
| `0`   | No fault     |
| `1`   | Fault active |

---

## Frequency Control

Tuning mode must be enabled on the device before sending any frequency control commands to ensure strict timing constrains.

### Enable Tuning Mode

```scpi
INIT
```

Example:

```bash
echo "INIT" > /dev/ttyUSB0
```

---

### Set Frequency

Supported command variants:

```scpi
SOURce:FREQuency:CW <value>
SOURce:FREQuency:FIXed <value>
```

### Supported Units

| Unit | Example        |
| ---- | -------------- |
| Hz   | `31458000 Hz`  |
| kHz  | `31458 kHz`    |
| MHz  | `31.458 MHz`   |
| GHz  | `0.031458 GHz` |

If no unit is supplied, MHz is assumed.

---

### Frequency Resolution

Internal tuning resolution:

```text
10 kHz
```

Valid tuning range:

```text
30.00 MHz to 512.00 MHz
```

---

### Disable Tuning Mode

```scpi
ABORt
```

Example:

```bash
echo "ABOR" > /dev/ttyUSB0
```

---

### Examples

#### Set Frequency in Hz

```bash
echo "SOUR:FREQ:CW 31458000 Hz" > /dev/ttyUSB0
```

#### Set Frequency in MHz

```bash
echo "SOUR:FREQ:CW 31.458 MHz" > /dev/ttyUSB0
```

#### Fixed Frequency Mode

```bash
echo "SOUR:FREQ:FIX 145.500 MHz" > /dev/ttyUSB0
```

---

### Query Current Frequency

```scpi
SOURce:FREQuency?
```

Example:

```bash
echo "SOUR:FREQ?" > /dev/ttyUSB0
```

Response:

```text
31458000
```

Returned value is always in Hz.

---

## Antenna Selection

### Set Antenna

```scpi
SOURce:ANTenna:SELect <n>
```

Supported antenna numbers:

| Value | Antenna   |
| ----- | --------- |
| 0     | Default 1 |
| 1     | Antenna 1 |
| 2     | Antenna 2 |
| 3     | Antenna 3 |
| 4     | Antenna 4 |

Example:

```bash
echo "SOUR:ANT:SEL 2" > /dev/ttyUSB0
```

---

### Query Active Antenna

```scpi
SOURce:ANTenna?
```

Example:

```bash
echo "SOUR:ANT?" > /dev/ttyUSB0
```

---

## Radio Selection

### Set Radio

```scpi
SOURce:RADIO:SELect <n>
```

Supported radios numbers:

| Value | Radio     |
| ----- | --------- |
| 0     | Radio 1   |
| 1     | Radio 1   |
| 2     | Radio 2   |
| 3     | Radio 3   |
| 4     | Radio 4   |
| 5     | Radio 5   |
| 6     | Radio 6   |
| 7     | Radio 7   |

Example:

```bash
echo "SOUR:RADIO:SEL 2" > /dev/ttyUSB0
```

---

### Query Active Radio

```scpi
SOURce:RADIO?
```

Example:

```bash
echo "SOUR:RADIO?" > /dev/ttyUSB0
```

---

## System Error Handling

### Query Last Error

```scpi
SYSTem:ERRor?
```

Example:

```bash
echo "SYST:ERR?" > /dev/ttyUSB0
```

Responses:

| Code | Description                                                              |
| ---- | ------------------------------------------------------------------------ |
| 0    | No error                                                                 |
| 1    | Unknown command                                                          |
| 2    | Communication timeout                                                    |
| 3    | Buffer overflow                                                          |
| 4    | Invalid parameter (also: frequency command while not in tuning mode)     |

---

## LCD Status Display

### First Line

LCD display format:

```text
F! Ax  Rx  Status
```

| Field   | Meaning                  |
| ------- | ------------------------ |
| `F!`    | LCU fault, else blank    |
| `Ax`    | Selected antenna type    |
| `Rx`    | Selected radio type      |
| `Status`| Status indicator         |

The status field shows either _Ready_ or _Run_ depending on device status. See _INIT_ and _ABORT_ SCPI commands.

The `F!` fault indicator is updated only while the device is in ready mode.

### Second Line: Battery Monitoring

Battery statistics are read periodically every 60 seconds from the openUPS2 via SMBus/I2C.

**Note:** The battery status will be updated only when device is in ready/standby mode when indicating `Ready`on the LCD. Update is disabled during tuning operations due to strict timing constrains.

LCD display format:

```text
Cycles  RSOC% C VV.V
```

Example:

```text
02   95% C 24.6V
```

| Field   | Meaning                  |
| ------- | ------------------------ |
| `CC`    | Charge cycles            |
| `RSOC%` | Relative state of charge |
| `C`     | Charging indicator       |
| `VV.V`  | Battery voltage          |

---

## Watchdog Protection

The firmware enables a 5 second RP2040 watchdog timer.

If the firmware hangs:

- MCU automatically resets
- SCPI service restarts

---

## Dependencies

- **PlatformIO**: Build system and IDE integration
- Arduino-Pico framework
- Vrekrer SCPI Parser library
- AsyncTimer library for asynchronous event handling
- Waveshare LCD1602 driver library

---

## Notes

- Commands are newline terminated.
- SCPI parser is case-insensitive.
- Frequency changes are transmitted immediately over differential serial bus.
- Frequency output transmission is interrupt-safe.
- The SCPI library allows 30 commands and tokens by default; raise the limits when exceeding that.

## openUPS Configuration

The default openUPS configuration is located in file `openUPS/openUPS.cfg`.

Update the configuration under Linux using the [openUPS tool](https://github.com/mini-box/ups.git):

```bash
sudo ./openups -t openups -i openUPS/openUPS.cfg
```

---

## License

GPL v3+ License

---

## Author

Mictronics, Michael Wolf (c) 2026
