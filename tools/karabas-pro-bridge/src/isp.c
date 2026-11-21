// AVR ISP on CDC 1: the STK500v1 subset of ArduinoISP, so `avrdude -c stk500v1` works.
// SPI is bit-banged (GP12 MOSI, GP13 SCK, GP14 MISO) through the 74HCT125 / 74LVC125 to J5 of
// the board; GP15 low holds the AVR in reset, GP16 low lets MOSI / SCK out. Both are released
// (high, and pulled up on the board of the bridge) whenever the ISP is not programming, so the
// AVR <-> FPGA SPI link of the board works as without the bridge.
#include <string.h>
#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "hardware/gpio.h"
#include "tusb.h"
#include "bridge.h"

#define ITF 1 // CDC 1

// STK500v1
#define STK_OK      0x10
#define STK_FAILED  0x11
#define STK_UNKNOWN 0x12
#define STK_INSYNC  0x14
#define STK_NOSYNC  0x15
#define CRC_EOP     0x20

static bool s_pmode = false;
static uint32_t s_half_cycles = 60; // SCK half period in clk_sys cycles
static uint16_t s_here;             // LOAD_ADDRESS: words for the flash, bytes for the EEPROM
static uint16_t s_pagesize = 128;   // bytes, of SET_DEVICE
static uint16_t s_eepromsize = 1024;
static uint8_t s_buf[256 + 16];
static bool s_error = false;
static uint32_t s_last_ms = 0;      // the last command: the AVR is let go 2 s after it

/* ---------------- pins and SPI ---------------- */

void isp_init(void)
{
  gpio_init(PIN_ISP_RST);
  gpio_put(PIN_ISP_RST, 1);
  gpio_set_dir(PIN_ISP_RST, GPIO_OUT);
  gpio_init(PIN_ISP_OE);
  gpio_put(PIN_ISP_OE, 1);
  gpio_set_dir(PIN_ISP_OE, GPIO_OUT);
  gpio_init(PIN_ISP_MOSI);
  gpio_put(PIN_ISP_MOSI, 0);
  gpio_set_dir(PIN_ISP_MOSI, GPIO_OUT);
  gpio_init(PIN_ISP_SCK);
  gpio_put(PIN_ISP_SCK, 0);
  gpio_set_dir(PIN_ISP_SCK, GPIO_OUT);
  gpio_init(PIN_ISP_MISO);
  gpio_set_dir(PIN_ISP_MISO, GPIO_IN);
  gpio_pull_up(PIN_ISP_MISO);
  gpio_init(PIN_LED_ISP);
  gpio_set_dir(PIN_LED_ISP, GPIO_OUT);
  gpio_put(PIN_LED_ISP, 0);
}

void isp_release(void)
{
  gpio_put(PIN_ISP_OE, 1);  // MOSI / SCK high-Z
  gpio_put(PIN_ISP_MOSI, 0);
  gpio_put(PIN_ISP_SCK, 0);
  gpio_put(PIN_ISP_RST, 1); // the AVR runs
  gpio_put(PIN_LED_ISP, 0);
  s_pmode = false;
}

static inline void half(void) { busy_wait_at_least_cycles(s_half_cycles); }

static uint8_t spi_byte(uint8_t d)
{
  uint8_t r = 0;
  for (int i = 0; i < 8; i++) { // mode 0, MSB first
    gpio_put(PIN_ISP_MOSI, (d & 0x80) != 0);
    d <<= 1;
    half();
    gpio_put(PIN_ISP_SCK, 1);
    r = (uint8_t)((r << 1) | (gpio_get(PIN_ISP_MISO) ? 1 : 0));
    half();
    gpio_put(PIN_ISP_SCK, 0);
  }
  return r;
}

static uint8_t spi4(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
  spi_byte(a);
  spi_byte(b);
  spi_byte(c);
  return spi_byte(d);
}

// programming enable echoes 0x53 in its third byte when the AVR is in sync
static bool prog_enable(void)
{
  spi_byte(0xAC);
  spi_byte(0x53);
  uint8_t echo = spi_byte(0x00);
  spi_byte(0x00);
  return echo == 0x53;
}

static void wait_ready(void)
{
  uint32_t t0 = now_ms();
  while (spi4(0xF0, 0x00, 0x00, 0x00) & 1) {
    if (now_ms() - t0 > 20) break; // poll RDY/BSY, a write takes 4.5 ms at most
  }
}

static bool start_pmode(void)
{
  if (!target_on()) return false; // no board: drive nothing
  gpio_put(PIN_LED_ISP, 1);
  gpio_put(PIN_ISP_SCK, 0);
  gpio_put(PIN_ISP_MOSI, 0);
  gpio_put(PIN_ISP_RST, 0); // reset first, then the SPI lines (the AVR lets them go in reset)
  sleep_ms(2);
  gpio_put(PIN_ISP_OE, 0);
  // 1 MHz SCK for a 16 MHz AVR first, then 100 kHz for a new chip on 1 MHz (factory fuses);
  // between attempts a positive pulse on reset, as the datasheet says
  static const uint32_t speeds[2] = { 60, 600 };
  for (int s = 0; s < 2; s++) {
    s_half_cycles = speeds[s];
    for (int tries = 0; tries < 4; tries++) {
      sleep_ms(25);
      if (prog_enable()) {
        s_pmode = true;
        return true;
      }
      gpio_put(PIN_ISP_RST, 1);
      sleep_us(100);
      gpio_put(PIN_ISP_RST, 0);
    }
  }
  s_pmode = true; // avrdude reads the signature next and reports the failure
  return false;
}

/* ---------------- serial ---------------- */

static int getch(void)
{
  uint32_t t0 = now_ms();
  while (!tud_cdc_n_available(ITF)) { // DTR is not looked at: avrdude may leave it low
    usb_wait_poll();
    if (now_ms() - t0 > 500) return -1;
  }
  return tud_cdc_n_read_char(ITF);
}

static void put(uint8_t c) { tud_cdc_n_write_char(ITF, (char)c); }

static void flush(void)
{
  tud_cdc_n_write_flush(ITF);
}

static bool fill(int n)
{
  for (int i = 0; i < n; i++) {
    int c = getch();
    if (c < 0) return false;
    s_buf[i] = (uint8_t)c;
  }
  return true;
}

static bool eop(void)
{
  if (getch() == CRC_EOP) {
    put(STK_INSYNC);
    return true;
  }
  s_error = true;
  put(STK_NOSYNC);
  return false;
}

static void empty_reply(void)
{
  if (eop()) put(STK_OK);
}

static void byte_reply(uint8_t b)
{
  if (eop()) {
    put(b);
    put(STK_OK);
  }
}

static void get_parameter(uint8_t p)
{
  switch (p) {
    case 0x80: byte_reply(2); break;   // hardware version
    case 0x81: byte_reply(1); break;   // software major
    case 0x82: byte_reply(18); break;  // software minor
    case 0x93: byte_reply('S'); break; // serial programmer
    default: byte_reply(0); break;
  }
}

static uint16_t page_of(uint16_t word)
{
  uint16_t words = (uint16_t)(s_pagesize / 2);
  if (words == 0) words = 1;
  return (uint16_t)(word & ~(words - 1));
}

static void commit(uint16_t page)
{
  spi4(0x4C, (uint8_t)(page >> 8), (uint8_t)page, 0);
  wait_ready();
}

static uint8_t write_flash(int len)
{
  uint16_t here = s_here, page = page_of(here);
  for (int x = 0; x < len; x += 2) {
    if (page != page_of(here)) {
      commit(page);
      page = page_of(here);
    }
    spi4(0x40, (uint8_t)(here >> 8), (uint8_t)here, s_buf[x]);
    spi4(0x48, (uint8_t)(here >> 8), (uint8_t)here, x + 1 < len ? s_buf[x + 1] : 0xFF);
    here++;
  }
  commit(page);
  return STK_OK;
}

// EEPROM addresses: avrdude 7.1 with -c stk500v1 loads byte addresses for the EEPROM (word
// addresses only with -c arduino, as ArduinoISP expects, but that type skips the chip erase);
// other avrdude versions are not tried
static uint8_t write_eeprom(int len)
{
  uint32_t start = s_here; // byte address
  if (start + (uint32_t)len > s_eepromsize) return STK_FAILED;
  for (int x = 0; x < len; x++) {
    uint16_t a = (uint16_t)(start + (uint32_t)x);
    spi4(0xC0, (uint8_t)(a >> 8), (uint8_t)a, s_buf[x]);
    wait_ready();
  }
  return STK_OK;
}

static void program_page(void)
{
  int hi = getch(), lo = getch(), mem = getch();
  if (hi < 0 || lo < 0 || mem < 0) { s_error = true; return; }
  int len = (hi << 8) | lo;
  if (len > 256) { put(STK_FAILED); return; }
  if (!fill(len)) { s_error = true; return; }
  if (getch() != CRC_EOP) {
    s_error = true;
    put(STK_NOSYNC);
    return;
  }
  put(STK_INSYNC);
  if (mem == 'F') put(write_flash(len));
  else if (mem == 'E') put(write_eeprom(len));
  else put(STK_FAILED);
}

static void read_page(void)
{
  int hi = getch(), lo = getch(), mem = getch();
  if (hi < 0 || lo < 0 || mem < 0) { s_error = true; return; }
  int len = (hi << 8) | lo;
  if (getch() != CRC_EOP) {
    s_error = true;
    put(STK_NOSYNC);
    return;
  }
  put(STK_INSYNC);
  if (mem == 'F') {
    uint16_t here = s_here;
    for (int x = 0; x < len; x += 2) {
      put(spi4(0x20, (uint8_t)(here >> 8), (uint8_t)here, 0));
      if (x + 1 < len) put(spi4(0x28, (uint8_t)(here >> 8), (uint8_t)here, 0));
      here++;
      if ((x & 63) == 62) usb_wait_poll(); // keep the CDC FIFO moving
    }
  } else if (mem == 'E') {
    uint32_t start = s_here; // byte address, as in write_eeprom()
    for (int x = 0; x < len; x++) {
      uint16_t a = (uint16_t)(start + (uint32_t)x);
      put(spi4(0xA0, (uint8_t)(a >> 8), (uint8_t)a, 0));
    }
  } else {
    put(STK_FAILED);
    return;
  }
  put(STK_OK);
}

static void read_signature(void)
{
  if (getch() != CRC_EOP) {
    s_error = true;
    put(STK_NOSYNC);
    return;
  }
  put(STK_INSYNC);
  put(spi4(0x30, 0x00, 0x00, 0x00));
  put(spi4(0x30, 0x00, 0x01, 0x00));
  put(spi4(0x30, 0x00, 0x02, 0x00));
  put(STK_OK);
}

static void command(uint8_t c)
{
  switch (c) {
    case '0': empty_reply(); break; // get sync
    case '1':                       // sign on
      if (getch() == CRC_EOP) {
        put(STK_INSYNC);
        const char *s = "AVR ISP";
        while (*s) put((uint8_t)*s++);
        put(STK_OK);
      } else {
        s_error = true;
        put(STK_NOSYNC);
      }
      break;
    case 'A': { int p = getch(); if (p >= 0) get_parameter((uint8_t)p); break; }
    case 'B': // set device: 20 bytes
      if (fill(20)) {
        s_pagesize = (uint16_t)((s_buf[12] << 8) | s_buf[13]);
        s_eepromsize = (uint16_t)((s_buf[14] << 8) | s_buf[15]);
        empty_reply();
      }
      break;
    case 'E': if (fill(5)) empty_reply(); break; // set device ext
    case 'P':
      if (!s_pmode) start_pmode();
      empty_reply();
      break;
    case 'U': // load address (words)
      if (fill(2)) {
        s_here = (uint16_t)(s_buf[0] | (s_buf[1] << 8));
        empty_reply();
      }
      break;
    case '`': case 'a': // program flash / data byte: unused by avrdude
      if (fill(c == '`' ? 2 : 1)) empty_reply();
      break;
    case 'd': program_page(); break;
    case 't': read_page(); break;
    case 'V': // universal
      if (fill(4)) byte_reply(spi4(s_buf[0], s_buf[1], s_buf[2], s_buf[3]));
      break;
    case 'u': read_signature(); break;
    case 'Q': isp_release(); empty_reply(); break;
    case 'R': empty_reply(); break; // chip erase: avrdude sends it as universal
    case CRC_EOP: // expecting a command, not EOP
      s_error = true;
      put(STK_NOSYNC);
      break;
    default:
      if (getch() == CRC_EOP) put(STK_UNKNOWN);
      else put(STK_NOSYNC);
      break;
  }
  flush();
}

void isp_task(void)
{
  if (g_blaster_only) return;
  // avrdude ends with LEAVE_PROGMODE; if it is killed, the AVR runs again after 2 s of silence
  if (s_pmode && (!target_on() || now_ms() - s_last_ms > 2000)) isp_release();
  while (tud_cdc_n_available(ITF)) {
    s_error = false;
    command((uint8_t)tud_cdc_n_read_char(ITF));
    s_last_ms = now_ms();
  }
}

// a 1200 baud open and close of CDC 1 reboots into BOOTSEL (as the Arduino boards do): a new
// firmware of the bridge without the button
void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts)
{
  (void)rts;
  if (itf != ITF || dtr) return;
  cdc_line_coding_t lc;
  tud_cdc_n_get_line_coding(ITF, &lc);
  if (lc.bit_rate == 1200) {
    isp_release();
    reset_usb_boot(1u << PIN_LED, 0);
  }
}
