/**
 * LCU Control.
 * Copyright (c) 2026 Michael Wolf <michael@mictronics.de>
 *
 * This file is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * any later version.
 *
 * This file is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#include <Arduino.h>
#include <Vrekrer_scpi_parser.h>
#include <Wire.h>
#include <AsyncTimer.h>
#include <Waveshare_LCD1602.h>
#include <pico/runtime_init.h>
#include "hardware/pio.h"
#include "hardware/irq.h"
#include "hardware/clocks.h"
#include "manchester40.pio.h"
#include "shift16.pio.h"

// Frequency encoding path to the logic converter unit: 1 = Manchester / ARC210 / MR6000 (pio0), 0 = 16-bit shift-out / ARC 231 (pio1).
#define FREQ_ENCODING_MANCHESTER 1

#define UNUSED(x) (void)(x)
#ifndef _BV
#define _BV(bit) (1UL << (bit))
#endif

/* Reduce RP2040 system clock to 75 MHz.*/
#define RP2040_SLOW_CLOCK_MHZ 75

#define OPENUPS2_Address 0x38
#define SMBUS_RSOC 0x0D
#define SMBUS_VOLTAGE 0x09
#define SMBUS_CYCLES 0x17
#define SMBUS_CURRENT 0x0A

// Line ending
#define CR 13
#define LF 10

/* LCU Control board v5 */
#define RSEL0 13u
#define RSEL1 12u
#define RSEL2 11u
#define ANTSEL0 15u
#define ANTSEL1 14u
#define STROBE 7u
#define FAULT 8u
#define REMOTE 9u
#define CLOCK 3u
#define DATA 2u
#define ENABLE 6u

// Create LCD display
Waveshare_LCD1602 lcd(16, 2);
// Create new device status timer
AsyncTimer batteryStatusTimer;
uint16_t batteryStatusId = 0;
// Create simulated instrument
SCPI_Parser instrument;

bool opc = true;
bool running = false;
bool fault = false;
uint8_t antenna = 0;
uint8_t radio = 0;
uint16_t frequency10k = 0;
uint8_t encodedManchesterData[5] = {0, 0, 0, 0, 0};
static PIO pioManchester = pio0;
static PIO pioShift16 = pio1;
static uint smManchester = 0;
static uint smShift16 = 0;

static uint8_t ReadAntennaSelection();
static uint8_t ReadRadioSelection();
static void GetAntennaRadioStatus();

static inline void pinLow(uint pin)
{
  digitalWrite(pin, LOW);
  pinMode(pin, OUTPUT);
}

static inline void pinTristate(uint pin)
{
  // Internal pull-up so the line reads a defined high with no LCU attached (its own 5V pull-up gone), not a float.
  pinMode(pin, INPUT_PULLUP);
}

/*
 * Reset device.
 */
static void Reboot()
{
  watchdog_reboot(0, 0, 0);
  while (true)
  {
  }
}

static void Reboot(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  UNUSED(cmd);
  UNUSED(para);
  UNUSED(interface);
  Reboot();
}

/*
 * Init with reduced system clock during preinit boot phase.
 */
#define PICO_RUNTIME_INIT_SYSCLK "00601"
static void runtime_init_setup_sysclk(void)
{
  /* Set the system frequency to RP2040_SLOW_CLOCK_MHZ */
  set_sys_clock_khz(RP2040_SLOW_CLOCK_MHZ * KHZ, false);
  /* The previous line automatically detached clk_peri from clk_sys, and
     attached it to pll_usb. We need to attach clk_peri back to system PLL to keep SPI
     working at this low speed.
     For details see https://github.com/jgromes/RadioLib/discussions/938
  */
  clock_configure(clk_peri,
                  0,                                                // No glitchless mux
                  CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS, // System PLL on AUX mux
                  RP2040_SLOW_CLOCK_MHZ * MHZ,                      // Input frequency
                  RP2040_SLOW_CLOCK_MHZ * MHZ                       // Output (must be same as no divider)
  );
  /* Run also ADC on lower clk_sys. */
  clock_configure_int_divider(clk_adc,
                              0, // No GLMUX
                              CLOCKS_CLK_ADC_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS, RP2040_SLOW_CLOCK_MHZ * MHZ, 3);
}
PICO_RUNTIME_INIT_FUNC_RUNTIME(runtime_init_setup_sysclk, PICO_RUNTIME_INIT_SYSCLK);

/*
 * Read openUPS values via SMBus.
 */
static uint16_t readSmBus(byte code)
{
  delay(1);
  Wire.beginTransmission(OPENUPS2_Address);
  Wire.write(code);
  byte error = Wire.endTransmission(false);
  if (error != 0)
  {
    return 0;
  }
  // openUPS2 has PEC (CRC-8) enabled: a word read is 3 bytes (low, high, PEC),
  // not 2. Reading only 2 leaves the PEC byte unread, which desyncs the
  // device's response for the *next* command and corrupts it.
  if (Wire.requestFrom(OPENUPS2_Address, 3) != 3)
  {
    return 0;
  }
  uint8_t vals[3]; // vals[2] is the PEC byte, unused.
  Wire.readBytes(vals, 3);
  uint16_t value = makeWord(vals[1], vals[0]);
  return value;
}

/*
 * Show battery status on LED display.
 */
static void GetBatteryStatus()
{
  uint16_t cycles = readSmBus(SMBUS_CYCLES);
  uint16_t rsoc = readSmBus(SMBUS_RSOC);
  uint16_t volt = readSmBus(SMBUS_VOLTAGE);
  int16_t current = (int16_t)readSmBus(SMBUS_CURRENT);
  char line[17];
  uint16_t voltInt = volt / 1000;
  uint16_t voltFrac = (volt % 1000) / 100;
  char charging = ' ';
  if (current > 0)
  {
    charging = 'C';
  }

  snprintf(line, sizeof(line),
           "%02u  %3u%% %c %2u.%1uV",
           cycles,
           rsoc, charging, voltInt, voltFrac);

  lcd.setCursor(0, 1);
  lcd.send_string(line);
}

/*
 * Return operation complete status.
 */
static void OperationComplete(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  interface.println(opc);
}

/*
 * Set device into running/tuning state.
 */
static void Init(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  UNUSED(cmd);
  UNUSED(para);
  UNUSED(interface);

  lcd.setCursor(11, 0);
  lcd.send_string("  Run");

  running = true;
  opc = true;
}

/*
 * Set device into stopped/ready state.
 */
static void Abort(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  UNUSED(cmd);
  UNUSED(para);
  UNUSED(interface);

  running = false;
  opc = true;

  lcd.setCursor(11, 0);
  lcd.send_string("Ready");
}

/*
 * Return actual device state of operation.
 */
static void GetState(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  UNUSED(cmd);
  UNUSED(para);

  interface.println(running ? "RUN" : "READY");
}

/*
 * Return actual selected antenna.
 */
static void GetAntenna(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  interface.println(antenna);
}

/*
 * Set desired antenna via select pins.
 * Select pins are using internal pull-ups to 5V in logic converter unit.
 */
static void SetAntenna(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  if (para.Size() == 0)
  {
    instrument.last_error = SCPI_Parser::ErrorCode::InvalidParameter;
    return;
  }

  antenna = constrain(String(para[0]).toInt(), 0, 4);
  switch (antenna)
  {
  default:
  case 0:
  case 1:
    pinTristate(ANTSEL0);
    pinTristate(ANTSEL1);
    break;

  case 2:
    pinLow(ANTSEL0);
    pinTristate(ANTSEL1);
    break;

  case 3:
    pinTristate(ANTSEL0);
    pinLow(ANTSEL1);
    break;

  case 4:
    pinLow(ANTSEL0);
    pinLow(ANTSEL1);
    break;
  }

  delayMicroseconds(10); // released lines rise through pull-ups only
  antenna = ReadAntennaSelection(); // panel switches share the lines
  GetAntennaRadioStatus();
}

/*
 * Return actual selected radio.
 */
static void GetRadio(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  interface.println(radio);
}

/*
 * Set desired radio via select pins.
 * Select pins are using internal pull-ups to 5V in logic converter unit.
 */
static void SetRadio(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  if (para.Size() == 0)
  {
    instrument.last_error = SCPI_Parser::ErrorCode::InvalidParameter;
    return;
  }

  radio = constrain(String(para[0]).toInt(), 0, 7);
  switch (radio)
  {
  default:
  case 0:
  case 1:
    pinLow(RSEL0);
    pinTristate(RSEL1);
    pinTristate(RSEL2);
    break;

  case 2:
    pinTristate(RSEL0);
    pinLow(RSEL1);
    pinTristate(RSEL2);
    break;

  case 3:
    pinLow(RSEL0);
    pinLow(RSEL1);
    pinTristate(RSEL2);
    break;

  case 4:
    pinTristate(RSEL0);
    pinTristate(RSEL1);
    pinLow(RSEL2);
    break;

  case 5:
    pinLow(RSEL0);
    pinTristate(RSEL1);
    pinLow(RSEL2);
    break;

  case 6:
    pinTristate(RSEL0);
    pinLow(RSEL1);
    pinLow(RSEL2);
    break;

  case 7:
    pinLow(RSEL0);
    pinLow(RSEL1);
    pinLow(RSEL2);
    break;
  }

  delayMicroseconds(10); // released lines rise through pull-ups only
  radio = ReadRadioSelection(); // panel switches share the lines
  GetAntennaRadioStatus();
}

/*
 * Return logic converter unit fault status.
 */
static void GetFault(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  interface.println(digitalReadFast(FAULT) > 0); // LCU holds the line low while there is no fault
}

/*
 * Return device identification.
 */
static void Ident(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  interface.println("Mictronics,LCU-Control-Pico-RS485,0001,1.0");
}

/*
 * Return actual device error.
 */
static void GetLastError(SCPI_C commands, SCPI_P parameters, Stream &interface)
{
  switch (instrument.last_error)
  {
  case instrument.ErrorCode::BufferOverflow:
    interface.println(F("3,\"Buffer overflow error\""));
    break;
  case instrument.ErrorCode::Timeout:
    interface.println(F("2,\"Communication timeout error\""));
    break;
  case instrument.ErrorCode::UnknownCommand:
    interface.println(F("1,\"Unknown command received\""));
    break;
  case instrument.ErrorCode::InvalidParameter:
    interface.println(F("4,\"Invalid Parameter\""));
    break;
  default:
  case instrument.ErrorCode::NoError:
    interface.println(F("0,\"No error\""));
    break;
  }
  instrument.last_error = instrument.ErrorCode::NoError;
}

/*
 * Parse a frequency string into a integer with 10kHz resolution,
 * ready for Manchester encoding.
 */
static uint16_t parseFrequency10k(String input)
{
  input.trim();
  input.toUpperCase();
  input.replace(" ", "");

  uint32_t unitsPerInput = 100; // MHz default

  if (input.endsWith("GHZ"))
  {
    unitsPerInput = 100000;
    input.remove(input.length() - 3);
  }
  else if (input.endsWith("MHZ"))
  {
    unitsPerInput = 100;
    input.remove(input.length() - 3);
  }
  else if (input.endsWith("KHZ"))
  {
    unitsPerInput = 1;
    input.remove(input.length() - 3);
  }
  else if (input.endsWith("HZ"))
  {
    unitsPerInput = 0;
    input.remove(input.length() - 2);
  }

  uint32_t whole = 0;
  uint32_t frac = 0;
  uint32_t fracScale = 1;

  int dot = input.indexOf('.');

  if (dot >= 0)
  {
    whole = input.substring(0, dot).toInt();

    String f = input.substring(dot + 1);

    while (f.length() && fracScale < 1000000UL)
    {
      char c = f[0];

      if (c < '0' || c > '9')
        break;

      frac = frac * 10 + (c - '0');
      fracScale *= 10;

      f.remove(0, 1);
    }
  }
  else
  {
    whole = input.toInt();
  }

  uint64_t value;

  if (unitsPerInput == 0)
  {
    // Hz → 10 kHz
    value = ((uint64_t)whole * fracScale + frac + 5000ULL * fracScale) / (10000ULL * fracScale);
  }
  else if (unitsPerInput == 1)
  {
    // kHz → 10 kHz
    value = ((uint64_t)whole * fracScale + frac + 5ULL * fracScale) / (10ULL * fracScale);
  }
  else
  {
    value = (uint64_t)whole * unitsPerInput;
    value += ((uint64_t)frac * unitsPerInput + fracScale / 2) / fracScale;
  }

  return constrain(value, 3000, 51200);
}

/*
 * Initialize the PIO module for 16 bit serial streaming.
 * CLOCK and STROBE are driven by the PIO program itself (shift16.pio) via its
 * "set"/side-set pins, so timing for the ~1.9us/1.25us strobe pulse is
 * cycle-exact and independent of ARM-core interrupt jitter. IC2a (74HC540) is
 * an inverting buffer between these pins and the LCU, so shift16.pio drives
 * CLOCK/STROBE idle-low here to present idle-high at the LCU.
 */
static void shift16Init()
{
  // Idle-low before handing pins to the PIO, so there is no glitch on enable.
  gpio_put(CLOCK, 0);
  gpio_put(STROBE, 0);

  uint offset = pio_add_program(pioShift16, &shift16_program);
  pio_sm_config c = shift16_program_get_default_config(offset);

  // DATA
  sm_config_set_out_pins(&c, DATA, 1);
  sm_config_set_set_pins(&c, CLOCK, 1);
  sm_config_set_sideset_pins(&c, STROBE);

  // PIO clock: 16 MHz, so shift16.pio's cycle-counted delays hit the spec's
  // 1.0 MHz bit clock and 1.9us/1.25us strobe timing.
  float div = clock_get_hz(clk_sys) / 16000000.0f;
  sm_config_set_clkdiv(&c, div);

  // OUT Shift
  sm_config_set_out_shift(&c,
                          true, // LSB first
                          true,
                          16);

  pio_gpio_init(pioShift16, DATA);
  pio_gpio_init(pioShift16, CLOCK);
  pio_gpio_init(pioShift16, STROBE);

  pio_sm_set_consecutive_pindirs(pioShift16, smShift16, DATA, 1, true);
  pio_sm_set_consecutive_pindirs(pioShift16, smShift16, CLOCK, 1, true);
  pio_sm_set_consecutive_pindirs(pioShift16, smShift16, STROBE, 1, true);

  pio_sm_init(pioShift16, smShift16, offset, &c);
  pio_sm_set_enabled(pioShift16, smShift16, true);
}

/*
 * Send 16 bit word via PIO module, driving the RS485 transceiver enable
 * around the transmission the same way sendManchesterBurst() does.
 */
static void send16(uint16_t freq)
{
  gpio_put(ENABLE, 0);
  // Bits pass through IC2a's inverting buffer on the way to the LCU, so invert here
  // to compensate; the LCU receives the un-inverted freq word.
  pio_sm_put_blocking(pioShift16, smShift16, (uint16_t)~freq);
  while (!pio_sm_is_tx_fifo_empty(pioShift16, smShift16))
    tight_loop_contents();
}

/**
 * Encode frequency in bit weighted BCD.
 * Bit  BCD Frequency
 * 0    100 MHz
 * 1    200 MHz
 * 2    10 MHz
 * 3    20 MHz
 * 4    40 MHz
 * 5    80 MHz
 * 6    1 MHz
 * 7    2 MHz
 * 8    4 MHz
 * 9    8 MHz
 * 10   0.1 MHz
 * 11   0.2 MHz
 * 12   0.4 MHz
 * 13   0.8 MHz
 * 14   0.05 MHz
 * 15   0.025 MHz
 */
static uint16_t bcdEncodeFrequency(uint16_t frequency)
{
  // Convert frequency from 10 kHz units into 5 kHz units so the 25 kHz and 50 kHz bit weights
  // can be represented exactly.
  uint32_t target = (uint32_t)frequency * 2;
  static const uint32_t weights[16] = {
      20000, // bit 0: 100 MHz
      40000, // bit 1: 200 MHz
      2000,  // bit 2: 10 MHz
      4000,  // bit 3: 20 MHz
      8000,  // bit 4: 40 MHz
      16000, // bit 5: 80 MHz
      200,   // bit 6: 1 MHz
      400,   // bit 7: 2 MHz
      800,   // bit 8: 4 MHz
      1600,  // bit 9: 8 MHz
      20,    // bit 10: 0.1 MHz
      40,    // bit 11: 0.2 MHz
      80,    // bit 12: 0.4 MHz
      160,   // bit 13: 0.8 MHz
      10,    // bit 14: 0.05 MHz
      5      // bit 15: 0.025 MHz
  };

  // Maximum representable BCD frequency code is all bits high (466.575 MHz).
  const uint32_t maxBcdValue = 93315; // 466.575 MHz in 5 kHz units.
  if (target > maxBcdValue)
  {
    target = maxBcdValue;
  }

  // Greedy bit selection must visit weights largest-first (not bit-index order):
  // e.g. encoding the tens digit 90 MHz needs bits 80+10, but visiting 10,20,40,80
  // in that order spends 10+20+40=70 before reaching the 80 MHz bit, which no
  // longer fits the 20 MHz remainder, permanently losing that weight.
  static const uint8_t byDescendingWeight[16] = {
      1, 0, 5, 4, 3, 2, 9, 8, 7, 6, 13, 12, 11, 10, 14, 15};

  uint16_t code = 0;
  for (unsigned k = 0; k < 16; ++k)
  {
    uint8_t bit = byDescendingWeight[k];
    if (target >= weights[bit])
    {
      target -= weights[bit];
      code |= (uint16_t)(1u << bit);
    }
  }

  return code;
}

/*
 * Initialize the PIO module for manchester encoded serial streaming.
 */
static void manchesterInit()
{
  pio_gpio_init(pioManchester, DATA);
  pio_gpio_init(pioManchester, CLOCK);

  uint offset =
      pio_add_program(pioManchester, &manchester40_program);

  pio_sm_config c =
      manchester40_program_get_default_config(offset);

  sm_config_set_out_pins(&c, DATA, 1);

  pio_sm_set_consecutive_pindirs(pioManchester, smManchester, DATA, 1, true);

  /*
   * MSB first
   * autopull enabled
   */
  sm_config_set_out_shift(&c, false, true, 32);

  float div = clock_get_hz(clk_sys) / 4000000.0f;
  sm_config_set_clkdiv(&c, div);

  pio_sm_init(pioManchester, smManchester, offset, &c);

  pio_sm_set_enabled(pioManchester, smManchester, true);
}

/*
 * Send two identical frames with a pause handled by the PIO FIFO.
 */
static void sendManchesterBurst(uint8_t *data)
{
  uint32_t word0 =
      ((uint32_t)data[0] << 24) |
      ((uint32_t)data[1] << 16) |
      ((uint32_t)data[2] << 8) |
      ((uint32_t)data[3]);

  uint32_t word1 =
      ((uint32_t)data[4] << 24);

  word1 &= 0xFF000000; // Drive DATA LOW after LSB for interframe delay

  gpio_put(ENABLE, 0);

  // Push first frame.
  pio_sm_put_blocking(pio0, smManchester, word0);
  pio_sm_put_blocking(pio0, smManchester, word1);

  // Push second (identical) frame.
  pio_sm_put_blocking(pio0, smManchester, word0);
  pio_sm_put_blocking(pio0, smManchester, word1);

  // Wait until PIO state machine consumed FIFO.
  while (!pio_sm_is_tx_fifo_empty(pio0, smManchester))
    tight_loop_contents();
}

/*
 * Encode frequency into 20 bit manchester word.
 * @param frequency given in 10kHz units.
 * @param result Pointer to manchester word array.
 *
 *  Bit
 *  0	Sync
 *  1	Sync
 *  2	Sync
 *  Bit	weighting in MHz
 *  3	  327.680 (MSB)
 *  4	  163.840
 *  5	  81.920
 *  6	  40.960
 *  7	  20.480
 *  8	  10.240
 *  9	  5.120
 *  10	2.560
 *  11	1.280
 *  12	0.640
 *  13	0.320
 *  14	0.160
 *  15	0.080
 *  16	0.040
 *  17	0.020
 *  18	0.010 (LSB)
 *  19 Parity
 */
static void ManchesterEncodeFrequency(uint16_t frequency, uint8_t *result)
{
  memset(encodedManchesterData, 0, sizeof(encodedManchesterData));
  uint8_t parity = 0;
  // =========================================================
  // BYTE 0
  // =========================================================
  // Sync
  // 1 1/2 High
  result[0] |= _BV(7);
  result[0] |= _BV(6);
  result[0] |= _BV(5);
  // 1 1/2 Low
  result[0] &= ~_BV(4);
  result[0] &= ~_BV(3);
  result[0] &= ~_BV(2);

  if (frequency >= 32768)
  {
    frequency -= 32768;
    result[0] |= _BV(1);
    parity++;
  }
  else
  {
    result[0] |= _BV(0);
  }

  // =========================================================
  // BYTE 1
  // =========================================================
  if (frequency >= 16384)
  {
    frequency -= 16384;
    result[1] |= _BV(7);
    parity++;
  }
  else
  {
    result[1] |= _BV(6);
  }

  if (frequency >= 8192)
  {
    frequency -= 8192;
    result[1] |= _BV(5);
    parity++;
  }
  else
  {
    result[1] |= _BV(4);
  }

  if (frequency >= 4096)
  {
    frequency -= 4096;
    result[1] |= _BV(3);
    parity++;
  }
  else
  {
    result[1] |= _BV(2);
  }

  if (frequency >= 2048)
  {
    frequency -= 2048;
    result[1] |= _BV(1);
    parity++;
  }
  else
  {
    result[1] |= _BV(0);
  }

  // =========================================================
  // BYTE 2
  // =========================================================
  if (frequency >= 1024)
  {
    frequency -= 1024;
    result[2] |= _BV(7);
    parity++;
  }
  else
  {
    result[2] |= _BV(6);
  }

  if (frequency >= 512)
  {
    frequency -= 512;
    result[2] |= _BV(5);
    parity++;
  }
  else
  {
    result[2] |= _BV(4);
  }

  if (frequency >= 256)
  {
    frequency -= 256;
    result[2] |= _BV(3);
    parity++;
  }
  else
  {
    result[2] |= _BV(2);
  }

  if (frequency >= 128)
  {
    frequency -= 128;
    result[2] |= _BV(1);
    parity++;
  }
  else
  {
    result[2] |= _BV(0);
  }

  // =========================================================
  // BYTE 3
  // =========================================================
  if (frequency >= 64)
  {
    frequency -= 64;
    result[3] |= _BV(7);
    parity++;
  }
  else
  {
    result[3] |= _BV(6);
  }

  if (frequency >= 32)
  {
    frequency -= 32;
    result[3] |= _BV(5);
    parity++;
  }
  else
  {
    result[3] |= _BV(4);
  }

  if (frequency >= 16)
  {
    frequency -= 16;
    result[3] |= _BV(3);
    parity++;
  }
  else
  {
    result[3] |= _BV(2);
  }

  if (frequency >= 8)
  {
    frequency -= 8;
    result[3] |= _BV(1);
    parity++;
  }
  else
  {
    result[3] |= _BV(0);
  }

  // =========================================================
  // BYTE 4
  // =========================================================
  if (frequency >= 4)
  {
    frequency -= 4;
    result[4] |= _BV(7);
    parity++;
  }
  else
  {
    result[4] |= _BV(6);
  }

  if (frequency >= 2)
  {
    frequency -= 2;
    result[4] |= _BV(5);
    parity++;
  }
  else
  {
    result[4] |= _BV(4);
  }

  if (frequency >= 1)
  {
    frequency -= 1;
    result[4] |= _BV(3);
    parity++;
  }
  else
  {
    result[4] |= _BV(2);
  }

  if (parity % 2 == 0)
  {
    // Even parity set bit to 1
    result[4] |= _BV(1);
  }
  else
  {
    result[4] |= _BV(0);
  }
}

/*
 * Send frequency encoded to logic converter unit.
 */
static void SetFrequency(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  if (!running)
  {
    instrument.last_error = SCPI_Parser::ErrorCode::InvalidParameter;
    return;
  }

  opc = false;
  // Measurement frequency
  if (para.Size() > 0)
  {
    frequency10k = parseFrequency10k(String(para[0]));
#if FREQ_ENCODING_MANCHESTER
    ManchesterEncodeFrequency(frequency10k, encodedManchesterData);
    noInterrupts();
    sendManchesterBurst(encodedManchesterData);
    interrupts();
#else
    noInterrupts();
    send16(frequency10k);
    interrupts();
#endif
  }
  opc = true;
}

/*
 * Return actual tuned frequency on query.
 */
static void GetFrequency(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  UNUSED(cmd);
  UNUSED(para);
  interface.println((uint32_t)frequency10k * 10000UL);
}

/*
 * Read current antenna selection from pin coding.
 */
static uint8_t ReadAntennaSelection()
{
  bool sel0 = digitalReadFast(ANTSEL0);
  bool sel1 = digitalReadFast(ANTSEL1);

  if (!sel0 && !sel1)
    return 4;
  if (!sel0 && sel1)
    return 2;
  if (sel0 && !sel1)
    return 3;

  return (antenna <= 1) ? antenna : 1;
}

/*
 * Read current radio selection from pin coding.
 */
static uint8_t ReadRadioSelection()
{
  bool sel0 = digitalReadFast(RSEL0);
  bool sel1 = digitalReadFast(RSEL1);
  bool sel2 = digitalReadFast(RSEL2);

  if (!sel0 && sel1 && sel2)
    return 1;
  if (sel0 && !sel1 && sel2)
    return 2;
  if (!sel0 && !sel1 && sel2)
    return 3;
  if (sel0 && sel1 && !sel2)
    return 4;
  if (!sel0 && sel1 && !sel2)
    return 5;
  if (sel0 && !sel1 && !sel2)
    return 6;
  if (!sel0 && !sel1 && !sel2)
    return 7;

  return (radio <= 1) ? radio : 1;
}

/*
 * Show selected antenna and radio on LCD.
 */
static void GetAntennaRadioStatus()
{
  char line[8];
  snprintf(line, sizeof(line), "A%1u  R%1u", antenna, radio);
  lcd.setCursor(3, 0);
  lcd.send_string(line);
}

void setup()
{
  pinMode(ENABLE, OUTPUT);
  pinMode(CLOCK, OUTPUT);
  pinMode(DATA, OUTPUT);
  digitalWrite(ENABLE, LOW);
  digitalWrite(CLOCK, LOW);
  digitalWrite(DATA, LOW);

  digitalWrite(ANTSEL0, LOW);
  digitalWrite(ANTSEL1, LOW);
  digitalWrite(RSEL0, LOW);
  digitalWrite(RSEL1, LOW);
  digitalWrite(RSEL2, LOW);

  pinMode(ANTSEL0, INPUT_PULLUP);
  pinMode(ANTSEL1, INPUT_PULLUP);
  pinMode(RSEL0, INPUT_PULLUP);
  pinMode(RSEL1, INPUT_PULLUP);
  pinMode(RSEL2, INPUT_PULLUP);
  pinMode(FAULT, INPUT);
  pinMode(REMOTE, OUTPUT);

  instrument.RegisterCommand(F("*OPC?"), &OperationComplete);
  instrument.RegisterCommand(F("*FAULT?"), &GetFault);
  instrument.RegisterCommand(F("*IDN?"), &Ident);
  instrument.RegisterCommand(F("*RST"), &Reboot);
  instrument.RegisterCommand(F("INIT"), &Init);
  instrument.RegisterCommand(F("ABORt"), &Abort);
  instrument.RegisterCommand(F("STATe?"), &GetState);
  instrument.RegisterCommand(F("SOURce:FREQuency:CW"), &SetFrequency);
  instrument.RegisterCommand(F("SOURce:FREQuency:FIX"), &SetFrequency);
  instrument.RegisterCommand(F("SOURce:FREQuency:FIXed"), &SetFrequency);
  instrument.RegisterCommand(F("SOURce:FREQuency?"), &GetFrequency);
  instrument.RegisterCommand(F("SOURce:ANTenna:SELect"), &SetAntenna);
  instrument.RegisterCommand(F("SOURce:ANTenna?"), &GetAntenna);
  instrument.RegisterCommand(F("SOURce:RADIO:SELect"), &SetRadio);
  instrument.RegisterCommand(F("SOURce:RADIO?"), &GetRadio);
  instrument.RegisterCommand(F("SYSTem:ERRor?"), &GetLastError);

  watchdog_enable(5000, true);

  Serial1.setTX(0); // GP0 UART0 TX
  Serial1.setRX(1); // GP1 UART0 RX
  Serial1.setFIFOSize(256);
  Serial1.setTimeout(10);
  Serial1.begin(115200);

  lcd.init();
#if FREQ_ENCODING_MANCHESTER
  manchesterInit();
#else
  shift16Init();
#endif
  lcd.setCursor(9, 0);
  lcd.send_string("  Ready");

  // Read and show initial radio and antenna selection.
  antenna = ReadAntennaSelection();
  radio = ReadRadioSelection();
  GetAntennaRadioStatus();

  // Show initial battery status
  GetBatteryStatus();
  // Update device status frequently
  batteryStatusId = batteryStatusTimer.setInterval([]()
                                                   {
    if (!running) {
      GetBatteryStatus();
    } },
                                                   60000);
}

void loop()
{
  // Process timer handler
  batteryStatusTimer.handle();

  if (!running)
  {
    uint8_t newAntenna = ReadAntennaSelection();
    uint8_t newRadio = ReadRadioSelection();
    if (newAntenna != antenna || newRadio != radio)
    {
      antenna = newAntenna;
      radio = newRadio;
      GetAntennaRadioStatus();
    }

    bool newFault = digitalReadFast(FAULT); // high = fault
    if (newFault != fault)
    {
      fault = newFault;
      lcd.setCursor(0, 0);
      lcd.send_string(fault ? "F!" : "  ");
    }
  }

  while (Serial1.available())
  {
    instrument.ProcessInput(Serial1, "\n");
  }

  watchdog_update();
}
