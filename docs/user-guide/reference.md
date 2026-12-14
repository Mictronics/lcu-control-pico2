# Commands and display

## Sending commands

- 115200 baud. End each command with a line feed (LF) only.
- Upper and lower case both work. Use either the short form (`SOUR:FREQ:CW`) or the full words (`SOURce:FREQuency:CW`).

## Commands

| Command | What it does | Reply |
|---|---|---|
| `*IDN?` | Identifies the unit | `Mictronics,LCU-Control-Pico-RS485,0001,1.0` |
| `*RST` | Restarts the unit | none |
| `*OPC?` | Asks whether the last operation is finished | `1` yes, `0` busy |
| `*FAULT?` | Reads the fault signal from the LCU | `0` no fault, `1` fault |
| `INIT` | Enters tuning mode | none |
| `ABOR` | Leaves tuning mode | none |
| `STAT?` | Asks for the mode | `RUN` or `READY` |
| `SOUR:FREQ:CW <value>` (also `:FIX`) | Tunes. Needs tuning mode | none |
| `SOUR:FREQ?` | Last frequency sent, in Hz (`0` after a restart) | for example `145500000` |
| `SOUR:ANT:SEL <0-4>` | Selects the antenna | none |
| `SOUR:ANT?` | Asks for the antenna | `0` to `4` |
| `SOUR:RADIO:SEL <0-7>` | Selects the radio | none |
| `SOUR:RADIO?` | Asks for the radio | `0` to `7` |
| `SYST:ERR?` | Reads the last error and clears it | see below |

## Frequency values

| You can write | Meaning |
|---|---|
| `145.5` | 145.5 MHz (MHz is assumed) |
| `145500 kHz` | 145.5 MHz |
| `145500000 Hz` | 145.5 MHz |
| `0.1455 GHz` | 145.5 MHz |

- Range: **30.00 to 512.00 MHz** in steps of 10 kHz. Values are rounded to the nearest step: `31.458 MHz` becomes 31.46 MHz.
- ⚠️ A value outside the range is **not rejected**. The unit tunes to 30 MHz or 512 MHz instead, without an error.
- ⚠️ Text that is not a number also tunes to 30 MHz.
- ⚠️ Use a decimal point. In `145,5` everything after the comma is ignored.

## Antenna and radio

- You can select them in either mode; `INIT` is not needed.
- Antenna `0` and `1` both select antenna 1. Radio `0` and `1` both select radio 1.
- After selecting radio `0`, `SOUR:RADIO?` replies `1`.
- A number above the range selects the highest one (antenna 4, radio 7).

## Switches on the unit

The unit has three radio select and two antenna select switches. They use the same lines to the LCU as the commands, and they take priority: a command cannot undo what a switch has set. A switch is on in the position marked **Closed**.

![Antenna switches 0 and 1 on the left, radio switches 0, 1 and 2 on the right](images/antenna-radio-select.jpg)

⚠️ With a switch closed, a command can **add to it** and give a third selection. For remote control, set all switches open. `SOUR:ANT?` and `SOUR:RADIO?` reply with what is actually selected.

## Error replies

| Reply | Meaning |
|---|---|
| `0,"No error"` | Nothing went wrong |
| `1,"Unknown command received"` | Misspelled command, or wrong line ending |
| `2,"Communication timeout error"` | A command arrived incomplete |
| `3,"Buffer overflow error"` | The line was too long |
| `4,"Invalid Parameter"` | A selection number is missing, or you sent a frequency outside tuning mode |

Only the most recent error is kept.

## Display

![Display in Ready while charging](images/lcd-charging.png)

| Field | Meaning |
|---|---|
| `F!` | Fault signal from the LCU, hidden when there is no fault |
| `A0` | Antenna |
| `R0` | Radio |
| `Ready` / `Run` | Standby / tuning mode |
| `00` | Battery charge cycles |
| `95%` | Battery charge |
| `C` | Shown while the battery is charging |
| `24.6V` | Battery voltage |

- `A` and `R` follow your commands. In `Ready` they also follow the switches; in `Run` a switch change shows after `ABOR`.
- `F!` also appears with no LCU connected. It only changes in `Ready`.
- The battery line is updated once a minute, and only in `Ready`.

With a fault signal from the LCU:

![Display with the fault indicator](images/lcd-fault.png)
