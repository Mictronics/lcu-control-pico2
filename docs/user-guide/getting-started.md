# Tune your first frequency

This takes you from a connected unit to a tuned frequency.

## Before you start

- The unit is wired to the LCU.
- Your computer is connected to the unit's RS485 line via Waveshare USB-to-RS485 or any other RS485 interface.
- All antenna and radio switches on the unit are open (not in the **Closed** position), if you want to select by command.
- A terminal program or script that can use **115200 baud** and end each line with a **line feed only** (LF, not CR+LF).

## Power

The unit runs from its internal 6S lithium-ion battery. An external 18 to 32 V DC supply also powers it. Charging the battery needs 22 to 32 V.

Press the power button for more than 3 seconds to switch the unit on or off. Without an external supply, the unit switches itself off after 3 hours.

⚠️ The external supply must deliver **at least 3 A** and should cope with higher peak currents, which occur when the openUPS changes charging modes.

External supply socket, 3-pin Neutrik connector:

| Pin | Signal |
|---|---|
| 1 | 18 to 32 V DC |
| 2 | Ground |
| 3 | not connected |

## RS485 socket

4-pin Neutrik connector:

| Pin | Signal |
|---|---|
| 1 | not connected |
| 2 | A |
| 3 | B |
| 4 | GND |

Connect A to A, B to B and GND to GND.

![Power button above the two connectors: power supply on the left, RS485 on the right](images/power-remote-connector.jpg)

## Steps

The examples use Linux and assume the adapter is `/dev/ttyUSB0`.

1. Switch the unit on. The display shows `Ready` in the top right corner and the battery values below.

   ![Display in Ready](images/lcd-ready.png)

2. Set up the serial port, then keep a second terminal open to see the replies:

   ```bash
   stty -F /dev/ttyUSB0 115200 raw -echo
   cat /dev/ttyUSB0
   ```

3. Check the link:

   ```bash
   echo "*IDN?" > /dev/ttyUSB0
   ```

   The reply is `Mictronics,LCU-Control-Pico-RS485,0001,1.0`.
4. Enter tuning mode. The display changes to `Run`.

   ![Display in Run](images/lcd-run.png)

   ```bash
   echo "INIT" > /dev/ttyUSB0
   ```

5. Send a frequency:

   ```bash
   echo "SOUR:FREQ:CW 145.5 MHz" > /dev/ttyUSB0
   ```

6. Check it. `SOUR:FREQ?` replies `145500000` (always in Hz).

   ```bash
   echo "SOUR:FREQ?" > /dev/ttyUSB0
   ```

7. Leave tuning mode when you have finished. The display returns to `Ready`.

   ```bash
   echo "ABOR" > /dev/ttyUSB0
   ```

## Things to know

- A command that sets something sends no reply. Use `SYST:ERR?` to check that it was accepted.
- `SOUR:FREQ?` returns the last value the unit sent. It does not confirm that the LCU received it.

## Related

- [Commands and display](reference.md)
- [Troubleshooting](troubleshooting.md)
