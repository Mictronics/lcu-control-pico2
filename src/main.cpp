#include <Arduino.h>
#include <Ethernet.h>
#include <Vrekrer_scpi_parser.h>
#include <Wire.h>
#include <AsyncTimer.h>
#include <Waveshare_LCD1602.h>
#include <LittleFS.h>
#include <pico/runtime_init.h>
#include "hardware/pio.h"
#include "hardware/clocks.h"
#include "manchester40.pio.h"

#define UNUSED(x) (void)(x)
#ifndef _BV
#define _BV(bit) (1UL << (bit))
#endif

/* Reduce RP2350 system clock to minimum (75 MHz).*/
#define RP2350_SLOW_CLOCK_MHZ 75

#define OPENUPS2_Address 0x38
#define SMBUS_RSOC 0x0D
#define SMBUS_VOLTAGE 0x09
#define SMBUS_CYCLES 0x17
#define SMBUS_CURRENT 0x0A

// Line ending
#define CR 13
#define LF 10

/* LCU Control board v4 */
#if 0

#define RSEL0 15u
#define RSEL1 14u
#define RSEL2 13u
#define ANTSEL0 7u
#define ANTSEL1 6u
#define STROBE 9u
#define FAULT 3u
#define REMOTE 8u
#define CLOCK 10u
#define DATA 11u
#define ENABLE 12u

#else

/* Arduino Uno to Wiznet Adapter */
#define RSEL0 26u
#define RSEL1 27u
#define RSEL2 28u
#define ANTSEL0 14u
#define ANTSEL1 15u
#define STROBE 22u
#define FAULT 8u
#define REMOTE 9u
#define CLOCK 3u
#define DATA 2u
#define ENABLE 6u

#endif

/*
 * Ethernet configuration
 */
struct
{
  uint16_t valid = 0;
  IPAddress ip = {192, 168, 178, 248};
  IPAddress gateway = {192, 168, 178, 1};
  IPAddress subnet = {255, 255, 255, 0};
  uint16_t port = 5025;
} lanConfig;

struct __attribute__((packed)) LanConfigStorage
{
  uint16_t valid;
  uint8_t ip[4];
  uint8_t gateway[4];
  uint8_t subnet[4];
  uint16_t port;
};

byte mac[] = {0x02, 0xA7, 0x3C, 0x91, 0x5E, 0xD4};
EthernetServer server = EthernetServer(lanConfig.port);

/* LittleFS filename for LAN config */
const char *LAN_CONFIG_FILE = "/lan_config.bin";

// Create LCD display
Waveshare_LCD1602 lcd(16, 2);
// Create new device status timer
AsyncTimer batteryStatusTimer;
uint16_t batteryStatusId = 0;
// Create simulated instrument
SCPI_Parser instrument;

bool opc = true;
bool running = false;
uint8_t antenna = 0;
uint8_t radio = 0;
uint16_t frequency10k = 0;
char lastEthernetStatus = ' ';
bool ethernetHardwareOk = false;
uint8_t encodedManchesterData[5] = {0, 0, 0, 0, 0};
static PIO pio = pio0;
static uint sm = 0;

static inline void pinLow(uint pin)
{
  digitalWrite(pin, LOW);
  pinMode(pin, OUTPUT);
}

static inline void pinTristate(uint pin)
{
  pinMode(pin, INPUT);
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
  /* Set the system frequency to RP2350_SLOW_CLOCK_MHZ */
  set_sys_clock_khz(RP2350_SLOW_CLOCK_MHZ * KHZ, false);
  /* The previous line automatically detached clk_peri from clk_sys, and
     attached it to pll_usb. We need to attach clk_peri back to system PLL to keep SPI
     working at this low speed.
     For details see https://github.com/jgromes/RadioLib/discussions/938
  */
  clock_configure(clk_peri,
                  0,                                                // No glitchless mux
                  CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS, // System PLL on AUX mux
                  RP2350_SLOW_CLOCK_MHZ * MHZ,                      // Input frequency
                  RP2350_SLOW_CLOCK_MHZ * MHZ                       // Output (must be same as no divider)
  );
  /* Run also ADC on lower clk_sys. */
  clock_configure_int_divider(clk_adc,
                              0, // No GLMUX
                              CLOCKS_CLK_ADC_CTRL_AUXSRC_VALUE_CLKSRC_PLL_SYS, RP2350_SLOW_CLOCK_MHZ * MHZ, 3);
}
PICO_RUNTIME_INIT_FUNC_RUNTIME(runtime_init_setup_sysclk, PICO_RUNTIME_INIT_SYSCLK);

/*
 * Deserialize LAN configuration to LittleFS on external flash.
 */
static bool loadLanConfigFromFS()
{
  if (!LittleFS.exists(LAN_CONFIG_FILE))
    return false;

  LanConfigStorage s;
  File f = LittleFS.open(LAN_CONFIG_FILE, "r");
  if (!f)
    return false;
  size_t got = f.read((uint8_t *)&s, sizeof(s));
  f.close();
  if (got != sizeof(s))
  {
    return false;
  }
  if (s.valid != 0xDEAD)
  {
    return false;
  }
  lanConfig.valid = s.valid;
  memcpy(&lanConfig.ip[0], s.ip, 4);
  memcpy(&lanConfig.gateway[0], s.gateway, 4);
  memcpy(&lanConfig.subnet[0], s.subnet, 4);
  lanConfig.port = s.port;
  return true;
}

/*
 * Serialize LAN configuration to LittleFS on external flash.
 */
static bool saveLanConfigToFS()
{
  LanConfigStorage s;
  s.valid = lanConfig.valid;
  memcpy(s.ip, &lanConfig.ip[0], 4);
  memcpy(s.gateway, &lanConfig.gateway[0], 4);
  memcpy(s.subnet, &lanConfig.subnet[0], 4);
  s.port = lanConfig.port;
  File f = LittleFS.open(LAN_CONFIG_FILE, "w");
  if (!f)
    return false;
  size_t written = f.write((const uint8_t *)&s, sizeof(s));
  // ensure data is flushed to storage
  f.flush();
  f.close();
  if (written != sizeof(s))
  {
    // remove incomplete file
    LittleFS.remove(LAN_CONFIG_FILE);
    return false;
  }
  return true;
}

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
  if (Wire.requestFrom(OPENUPS2_Address, 2) != 2)
  {
    return 0;
  }
  uint8_t vals[2];
  Wire.readBytes(vals, 2);
  Wire.endTransmission();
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
 * Set default LAN configuration.
 */
static void SetDefaultLanConfig()
{
  lanConfig.ip[0] = 192;
  lanConfig.ip[1] = 168;
  lanConfig.ip[2] = 178;
  lanConfig.ip[3] = 248;
  lanConfig.gateway[0] = 192;
  lanConfig.gateway[1] = 168;
  lanConfig.gateway[2] = 178;
  lanConfig.gateway[3] = 1;
  lanConfig.subnet[0] = 255;
  lanConfig.subnet[1] = 255;
  lanConfig.subnet[2] = 255;
  lanConfig.subnet[3] = 0;
  lanConfig.port = 5025;
  lanConfig.valid = 0xDEAD;
  saveLanConfigToFS();
  Reboot();
}

/*
 * Get actual LAN configuration.
 */
static void GetLanConfig(SCPI_C commands, SCPI_P parameters, Stream &interface)
{
  UNUSED(parameters);
  UNUSED(commands);
  char s[60];
  snprintf(s, sizeof(s), "%u.%u.%u.%u,%u.%u.%u.%u,%u.%u.%u.%u,%u\n",
           lanConfig.ip[0], lanConfig.ip[1], lanConfig.ip[2], lanConfig.ip[3],
           lanConfig.gateway[0], lanConfig.gateway[1], lanConfig.gateway[2], lanConfig.gateway[3],
           lanConfig.subnet[0], lanConfig.subnet[1], lanConfig.subnet[2], lanConfig.subnet[3],
           lanConfig.port);
  interface.print(s);
}

/*
 * Set new LAN configuration.
 */
static void SetLanConfig(SCPI_C commands, SCPI_P parameters, Stream &interface)
{
  UNUSED(commands);
  uint8_t len = parameters.Size();
  if (len != 4)
  {
    instrument.last_error = SCPI_Parser::ErrorCode::InvalidParameter;
    return;
  }
  // Do not change order! LIFO reading.
  String str_port = String(parameters.Pop());
  String str_subnet = String(parameters.Pop());
  String str_gateway = String(parameters.Pop());
  String str_ip = String(parameters.Pop());
  if (!lanConfig.subnet.fromString(str_subnet))
  {
    instrument.last_error = SCPI_Parser::ErrorCode::InvalidParameter;
    return;
  }
  if (!lanConfig.gateway.fromString(str_gateway))
  {
    instrument.last_error = SCPI_Parser::ErrorCode::InvalidParameter;
    return;
  }
  if (!lanConfig.ip.fromString(str_ip))
  {
    instrument.last_error = SCPI_Parser::ErrorCode::InvalidParameter;
    return;
  }
  lanConfig.port = str_port.toInt();
  if (lanConfig.port == 0)
  {
    instrument.last_error = SCPI_Parser::ErrorCode::InvalidParameter;
    return;
  }
  lanConfig.valid = 0xDEAD;
  saveLanConfigToFS();
  instrument.last_error = SCPI_Parser::ErrorCode::NoError;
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
}

/*
 * Return logic converter unit fault status.
 */
static void GetFault(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  interface.println(digitalReadFast(FAULT) > 0);
}

/*
 * Return device identification.
 */
static void Ident(SCPI_C cmd, SCPI_Parameters para, Stream &interface)
{
  interface.println("Mictronics,LCU-Control-Pico2,0001,2.0");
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
 * Initialize the PIO module for manchester encoded serial streaming.
 */
static void manchesterInit()
{
  pio_gpio_init(pio, DATA);
  pio_gpio_init(pio, CLOCK);

  uint offset =
      pio_add_program(
          pio,
          &manchester40_program);

  pio_sm_config c =
      manchester40_program_get_default_config(
          offset);

  sm_config_set_out_pins(
      &c,
      DATA,
      1);

  pio_sm_set_consecutive_pindirs(
      pio,
      sm,
      DATA,
      1,
      true);

  /*
   * MSB first
   * autopull enabled
   */
  sm_config_set_out_shift(
      &c,
      false,
      true,
      32);

  /*
   * Tune later.
   */
  sm_config_set_clkdiv(
      &c,
      18.75f);

  pio_sm_init(
      pio,
      sm,
      offset,
      &c);

  pio_sm_set_enabled(
      pio,
      sm,
      true);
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
  pio_sm_put_blocking(pio0, sm, word0);
  pio_sm_put_blocking(pio0, sm, word1);

  // Push second (identical) frame.
  pio_sm_put_blocking(pio0, sm, word0);
  pio_sm_put_blocking(pio0, sm, word1);

  // Wait until PIO state machine consumed FIFO.
  while (!pio_sm_is_tx_fifo_empty(pio0, sm))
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
    ManchesterEncodeFrequency(frequency10k, encodedManchesterData);
    noInterrupts();
    sendManchesterBurst(encodedManchesterData);
    interrupts();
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
    return 3;
  if (sel0 && !sel1)
    return 2;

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

  pinMode(ANTSEL0, INPUT);
  pinMode(ANTSEL1, INPUT);
  pinMode(RSEL0, INPUT);
  pinMode(RSEL1, INPUT);
  pinMode(RSEL2, INPUT);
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
  instrument.RegisterCommand(F("SYSTem:LAN:CONFig?"), &GetLanConfig);
  instrument.RegisterCommand(F("SYSTem:LAN:CONFig"), &SetLanConfig);

  watchdog_enable(5000, true);

  lcd.init();

  manchesterInit();

  // Initialize filesystem and read LAN config from external flash
  if (!LittleFS.begin())
  {
    // failed to mount LittleFS, use defaults
    LittleFS.format();
    SetDefaultLanConfig();
  }
  else
  {
    if (!loadLanConfigFromFS())
    {
      SetDefaultLanConfig();
    }
  }
  // Initialize the ethernet device
  server = EthernetServer(lanConfig.port);
  Ethernet.init(17);
  Ethernet.begin(mac, lanConfig.ip, lanConfig.gateway, lanConfig.subnet);

  ethernetHardwareOk = (Ethernet.hardwareStatus() != EthernetNoHardware);
  // Start listening for clients
  server.begin();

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
  }

  if (!ethernetHardwareOk)
  {
    if (lastEthernetStatus != 'E')
    {
      lastEthernetStatus = 'E';
      lcd.setCursor(0, 0);
      lcd.write_char('E');
    }
    return;
  }

  auto link = Ethernet.linkStatus();
  char newStatus = (link == Unknown || link == LinkOFF) ? '-' : 'L';

  if (newStatus != lastEthernetStatus)
  {
    lastEthernetStatus = newStatus;
    lcd.setCursor(0, 0);
    lcd.write_char(newStatus);
  }

  EthernetClient client = server.available();
  if (client && client.connected())
  {
    instrument.ProcessInput(client, "\n");
  }

  watchdog_update();
}
