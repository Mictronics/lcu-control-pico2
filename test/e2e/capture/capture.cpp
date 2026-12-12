// Logic capture for the Manchester e2e test (runs on a SECOND Pico).
// Protocol over USB CDC: 'I'/'N' = invert/normal input; 'A' -> we arm and reply "R\n" -> after the
// trigger we send CAP_WORDS*4 raw bytes (bit0 of first byte = first sample).
#include <Arduino.h>
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/clocks.h"
#include "capture.pio.h"

#ifndef CAP_PIN
#define CAP_PIN 2u // wire to DUT DATA (GP2) + common GND
#endif
#define CAP_WORDS 64u         // 64*32 = 2048 samples
#define SAMPLE_HZ 16000000.0f // 8 samples per 0.5 us Manchester cell

static uint32_t buf[CAP_WORDS];
static int dmaCh;

void setup()
{
  Serial.begin(115200);
  pio_gpio_init(pio0, CAP_PIN);
  gpio_set_dir(CAP_PIN, GPIO_IN);
  gpio_pull_down(CAP_PIN);
  pio_add_program_at_offset(pio0, &capture_program, 0);
  pio_sm_config c = capture_program_get_default_config(0);
  sm_config_set_in_pins(&c, CAP_PIN);
  sm_config_set_in_shift(&c, true, true, 32); // LSB-first: first sample = bit0
  sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
  sm_config_set_clkdiv(&c, clock_get_hz(clk_sys) / SAMPLE_HZ);
  pio_sm_init(pio0, 0, 0, &c);
  dmaCh = dma_claim_unused_channel(true);
}

static void arm()
{
  pio_sm_set_enabled(pio0, 0, false);
  dma_channel_abort(dmaCh);
  pio_sm_clear_fifos(pio0, 0);
  pio_sm_restart(pio0, 0);
  pio_sm_exec(pio0, 0, pio_encode_jmp(0));
  dma_channel_config d = dma_channel_get_default_config(dmaCh);
  channel_config_set_transfer_data_size(&d, DMA_SIZE_32);
  channel_config_set_read_increment(&d, false);
  channel_config_set_write_increment(&d, true);
  channel_config_set_dreq(&d, pio_get_dreq(pio0, 0, false));
  dma_channel_configure(dmaCh, &d, buf, &pio0->rxf[0], CAP_WORDS, true);
  pio_sm_set_enabled(pio0, 0, true);
}

void loop()
{
  if (!Serial.available())
    return;
  int cmd = Serial.read();
  if (cmd == 'I' || cmd == 'N') // pad-level invert, so PIO trigger and samples both follow
    gpio_set_inover(CAP_PIN, cmd == 'I' ? GPIO_OVERRIDE_INVERT : GPIO_OVERRIDE_NORMAL);
  else if (cmd == 'A')
  {
    arm();
    Serial.print("R\n");
    Serial.flush();
    while (dma_channel_is_busy(dmaCh))
    {
      if (Serial.available() && Serial.peek() == 'A') // host gave up, re-arm
        return;
    }
    pio_sm_set_enabled(pio0, 0, false);
    Serial.write((uint8_t *)buf, sizeof(buf));
    Serial.flush();
  }
}
