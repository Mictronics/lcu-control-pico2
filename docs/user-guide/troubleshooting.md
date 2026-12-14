# Troubleshooting

| Symptom | Likely cause | What to do |
|---|---|---|
| No reply to `*IDN?` | Wrong port or baud rate, wiring, or no power | Check that the display is lit, use 115200 baud, check the RS485 wiring |
| Error `1` for a correct command | Line ends with CR+LF, or an unfinished line was still waiting | Send LF only; send the command again |
| Frequency does not change, error `4` | Not in tuning mode | Send `INIT`, then the frequency |
| Unit tunes to 30 or 512 MHz | Value out of range or not a number | See [frequency values](reference.md#frequency-values) |
| Antenna or radio differs from what you selected | A switch on the unit is closed | Open all switches and select again |
| Battery line shows `00    0%    0.0V` | The unit cannot read the battery backup | Check the openUPS2 and its data cable |
| Battery values do not change | Tuning mode is active | Send `ABOR` and wait up to a minute |
| `*FAULT?` replies `1`, or the display shows `F!` | The LCU signals a fault, or is not connected | Check the LCU and its cable |
| Display returns to `Ready` by itself | The unit restarted, for example after `*RST`, a power dip or an automatic recovery | Send `INIT` again and repeat your selections |
| Unit restarts every few seconds | Start-up is stuck | Check the display and battery cabling, then see [maintenance](maintenance.md) |

The unit restarts itself if it stops responding for 5 seconds.
