# LCU Control Pico2

SCPI-controlled Ethernet LCU controller based on WizNet W5500-EVB-Pico2 (RP2350) with Manchester-encoded serial frequency output, antenna switching, openUPS battery monitoring, and LCD status display.

Designed for remote operation over TCP/IP using standard SCPI commands compatible with tools like `netcat`, LabVIEW, Python VISA clients, or custom automation software. For example Rohde&Schwarz ELEKTRA.

---

## Features

- SCPI command parser over Ethernet (TCP port 5025)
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
- Flash stored, non-volatile LAN configuration
- Watchdog auto recovery
- Ethernet link monitoring
- Compatible with Linux `nc` / `netcat`
- Lightweight embedded implementation for Raspberry Pico2 (RP2350)

---

## Hardware Overview

### Main Components

| Component                     | Purpose                                             |
| ----------------------------- | --------------------------------------------------- |
| WizNet W5500-EVB-Pico2        | Main controller with Ethernet TCP/IP SCPI interface |
| Serial differential interface | Manchester encoded frequency output                 |
| Waveshare LCD1602             | Status display                                      |
| openUPS                       | Battery backup and monitoring                       |
| External Logic Converter Unit | Frequency decoder / antenna tuner                   |

### References

- [Raspberry Pico 2 Documentation](https://www.raspberrypi.com/documentation/microcontrollers/pico.html)
- [WizNet W5500-EVB-Pico2](https://docs.wiznet.io/Product/Chip/Ethernet/W5500/w5500-evb-pico2)

### System Clock

The RP2350 system clock is configured to run at 75 MHz (minimum) to optimize power consumption while maintaining functionality.

---

## Ethernet Interface

Default network configuration:

| Parameter   | Default         |
| ----------- | --------------- |
| IP Address  | `192.168.1.248` |
| Gateway     | `192.168.1.1`   |
| Subnet Mask | `255.255.255.0` |
| TCP Port    | `5025`          |

SCPI commands are sent via raw TCP socket.

Example using Linux:

```bash
echo "*IDN?" | nc -q 1 192.168.178.232 5025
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
echo "*IDN?" | nc -q 1 192.168.178.232 5025
```

Response:

```text
Mictronics,LCU-Control,0001,1.0
```

---

### Device Reset

#### Reboot Controller

```scpi
*RST
```

Example:

```bash
echo "*RST" | nc -q 1 192.168.178.232 5025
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
echo "INIT" | nc -q 1 192.168.178.232 5025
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

### Tuning time

Tuning time from receiving and processing a frequency string via Ethernet until clocking out the entire 20-bit Manchester word: **To Be Defined**

### Disable Tuning Mode

```scpi
ABORt
```

Example:

```bash
echo "ABOR" | nc -q 1 192.168.178.232 5025
```

---

### Examples

#### Set Frequency in Hz

```bash
echo "SOUR:FREQ:CW 31458000" | nc -q 1 192.168.178.232 5025
```

#### Set Frequency in MHz

```bash
echo "SOUR:FREQ:CW 31.458 MHz" | nc -q 1 192.168.178.232 5025
```

#### Fixed Frequency Mode

```bash
echo "SOUR:FREQ:FIX 145.500 MHz" | nc -q 1 192.168.178.232 5025
```

---

### Query Current Frequency

```scpi
SOURce:FREQuency?
```

Example:

```bash
echo "SOUR:FREQ?" | nc -q 1 192.168.178.232 5025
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
echo "SOUR:ANT:SEL 2" | nc -q 1 192.168.178.232 5025
```

---

### Query Active Antenna

```scpi
SOURce:ANTenna?
```

Example:

```bash
echo "SOUR:ANT?" | nc -q 1 192.168.178.232 5025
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
| 6     | Default 6 |
| 7     | Radio 7   |

Example:

```bash
echo "SOUR:RADIO:SEL 2" | nc -q 1 192.168.178.232 5025
```

---

### Query Active Radio

```scpi
SOURce:RADIO?
```

Example:

```bash
echo "SOUR:RADIO?" | nc -q 1 192.168.178.232 5025
```

---

## System Error Handling

### Query Last Error

```scpi
SYSTem:ERRor?
```

Example:

```bash
echo "SYST:ERR?" | nc -q 1 192.168.178.232 5025
```

Responses:

| Code | Description           |
| ---- | --------------------- |
| 0    | No error              |
| -113 | Unknown command       |
| -310 | Communication timeout |
| -350 | Buffer overflow       |
| -109 | Invalid parameter     |
| -221 | Command illegal       |
| -222 | Out of range          |

---

## LAN Configuration

### Query LAN Settings

```scpi
SYSTem:LAN:CONFig?
```

Example:

```bash
echo "SYST:LAN:CONF?" | nc -q 1 192.168.178.232 5025
```

Response format:

```text
IP,GATEWAY,SUBNET,PORT
```

Example:

```text
192.168.1.248,192.168.1.1,255.255.255.0,5025
```

---

### Set LAN Configuration

```scpi
SYST:LAN:CONF <IP>,<GATEWAY>,<SUBNET>,<PORT>
```

Example:

```bash
echo "SYST:LAN:CONF 192.168.1.50,192.168.1.1,255.255.255.0,5025" | nc -q 1 192.168.178.232 5025
```

Settings are stored in flash memory.

Reboot required after changing configuration.

---

## LCD Status Display

### First Line

Ethernet status:

| Symbol | Meaning                 |
| ------ | ----------------------- |
| `L`    | Ethernet link active    |
| `-`    | Link down               |
| `E`    | Ethernet hardware error |

### Second Line: Battery Monitoring

Battery statistics are read periodically every 60 seconds from the openUPS2 via SMBus/I2C.

**Note:** The battery status will be updated only when device is in ready/standby mode when indicating `Ready`on the LCD. Update is disabled during tuning operations due to strict timing constrains.

LCD display format:

```text
Cycles  RSOC% C VV.VV
```

Example:

```text
02  95% C 12.4V
```

| Field   | Meaning                  |
| ------- | ------------------------ |
| `CC`    | Charge cycles            |
| `RSOC%` | Relative state of charge |
| `C`     | Charging indicator       |
| `VV.V`  | Battery voltage          |

---

## Watchdog Protection

The firmware enables a 5 second RP2350 watchdog timer.

If the firmware hangs:

- MCU automatically resets
- Ethernet service recovers
- SCPI service restarts

---

## Dependencies

- **PlatformIO**: Build system and IDE integration
- Arduino-Pico framework
- Vrekrer SCPI Parser library
- AsyncTimer library for asynchronous event handling
- Waveshare LCD1602 driver library
- Ethernet library for network communication
- LittleFS for flash filesystem support

---

## Notes

- Commands are newline terminated.
- SCPI parser is case-insensitive.
- Frequency changes are transmitted immediately over differential serial bus.
- LAN configuration settings persist across reboot.
- Frequency output transmission is interrupt-safe.
- When adding more SCPI commands the library's token and command array size needs to be increased.

## openUPS Configuration

The default openUPS configuration is located in file `openUPS.cfg`.

Update the configuration under Linux using the [openUPS tool](https://github.com/mini-box/ups.git):

```bash
sudo ./openups -t openups -i openUPS.cfg
```

---

## License

GPL v3+ License

---

## Author

Mictronics, Michael Wolf (c) 2026
