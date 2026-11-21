// Host stand of isp.c: CDC 1 is a pty (avrdude -c stk500v1 -P <pty>), the GPIOs drive a model
// of an ATmega328P in serial programming mode, bit by bit (SPI mode 0, MISO changes on the
// falling edge of SCK), seen through the 74HCT125 of the bridge: MOSI / SCK reach the AVR only
// while ISP_OE is low, the AVR is in reset while ISP_RST is low.
//
//   mock <flash dump> <eeprom dump> <fuses dump>   prints the pty name, runs until killed (SIGTERM
//                                                  writes the dumps)
#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 600
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include "bridge.h"
#include "tusb.h"
#include "hardware/gpio.h"

bool g_blaster_only = false;

/* ---------------- time ---------------- */

uint32_t now_ms(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}
void sleep_ms(uint32_t ms) { usleep(ms * 1000); }
void sleep_us(uint64_t us) { usleep((useconds_t)us); }
void busy_wait_at_least_cycles(uint32_t n) { (void)n; }
void reset_usb_boot(uint32_t a, uint32_t b) { (void)a; (void)b; fprintf(stderr, "BOOTSEL\n"); exit(3); }
bool target_on(void) { return true; }

/* ---------------- CDC 1 = pty ---------------- */

static int s_pty = -1;
static uint8_t s_rx[4096];
static size_t s_rx_head, s_rx_tail;
static uint8_t s_tx[4096];
static size_t s_tx_n;

static void pty_read(void)
{
  uint8_t b[512];
  ssize_t n = read(s_pty, b, sizeof(b));
  for (ssize_t i = 0; i < n; i++) {
    s_rx[s_rx_head] = b[i];
    s_rx_head = (s_rx_head + 1) % sizeof(s_rx);
  }
}

void usb_wait_poll(void)
{
  pty_read();
  if (s_rx_head == s_rx_tail) usleep(200);
}

uint32_t tud_cdc_n_available(uint8_t itf)
{
  (void)itf;
  pty_read();
  return (uint32_t)((s_rx_head + sizeof(s_rx) - s_rx_tail) % sizeof(s_rx));
}
int32_t tud_cdc_n_read_char(uint8_t itf)
{
  (void)itf;
  if (s_rx_head == s_rx_tail) return -1;
  uint8_t c = s_rx[s_rx_tail];
  s_rx_tail = (s_rx_tail + 1) % sizeof(s_rx);
  return c;
}
uint32_t tud_cdc_n_write_char(uint8_t itf, char c)
{
  (void)itf;
  if (s_tx_n < sizeof(s_tx)) s_tx[s_tx_n++] = (uint8_t)c;
  if (s_tx_n == sizeof(s_tx)) tud_cdc_n_write_flush(itf);
  return 1;
}
uint32_t tud_cdc_n_write_flush(uint8_t itf)
{
  (void)itf;
  size_t off = 0;
  while (off < s_tx_n) {
    ssize_t w = write(s_pty, s_tx + off, s_tx_n - off);
    if (w > 0) off += (size_t)w;
    else if (errno != EAGAIN) break;
  }
  s_tx_n = 0;
  return 0;
}
bool tud_cdc_n_connected(uint8_t itf) { (void)itf; return false; } // a pty has no DTR: isp.c must not need it
void tud_cdc_n_get_line_coding(uint8_t itf, cdc_line_coding_t *lc) { (void)itf; lc->bit_rate = 115200; }

/* ---------------- the AVR ---------------- */

#define FLASH_SIZE 32768
#define PAGE_WORDS 64
#define EEPROM_SIZE 1024

static uint8_t s_flash[FLASH_SIZE];
static uint8_t s_eeprom[EEPROM_SIZE];
static uint8_t s_page[PAGE_WORDS * 2];
static uint8_t s_lfuse = 0x62, s_hfuse = 0xD9, s_efuse = 0xFF, s_lock = 0xFF;

static bool s_pin[32];
static bool s_pmode = false;      // programming enabled
static uint8_t s_in, s_bits;      // the byte coming in
static uint8_t s_out;             // the byte going out
static uint8_t s_cmd[4];
static int s_pos;
static int s_errors;

static bool avr_reset(void) { return !s_pin[PIN_ISP_RST]; } // the reset channel drives 0
static bool avr_sees_spi(void) { return !s_pin[PIN_ISP_OE]; }

static uint8_t instr(const uint8_t *c) // the fourth byte out for a whole instruction
{
  uint16_t a = (uint16_t)((c[1] << 8) | c[2]);
  switch (c[0]) {
    case 0x30: { static const uint8_t sig[3] = { 0x1E, 0x95, 0x0F }; return sig[c[2] % 3]; }
    case 0x38: return 0x9A;
    case 0x50: return c[1] == 0x08 ? s_efuse : s_lfuse;
    case 0x58: return c[1] == 0x08 ? s_hfuse : s_lock;
    case 0xF0: return 0x00; // ready
    case 0x40: s_page[(c[2] % PAGE_WORDS) * 2] = c[3]; return 0;
    case 0x48: s_page[(c[2] % PAGE_WORDS) * 2 + 1] = c[3]; return 0;
    case 0x4C: {
      uint32_t base = (uint32_t)(a & ~(PAGE_WORDS - 1)) * 2;
      if (a & (PAGE_WORDS - 1)) s_errors++; // not a page start
      if (base + sizeof(s_page) <= FLASH_SIZE) {
        for (size_t i = 0; i < sizeof(s_page); i++) s_flash[base + i] &= s_page[i]; // no erase: AND
      }
      memset(s_page, 0xFF, sizeof(s_page));
      return 0;
    }
    case 0x20: return ((uint32_t)a * 2 < FLASH_SIZE) ? s_flash[a * 2] : 0xFF;
    case 0x28: return ((uint32_t)a * 2 + 1 < FLASH_SIZE) ? s_flash[a * 2 + 1] : 0xFF;
    case 0xA0: return a < EEPROM_SIZE ? s_eeprom[a] : 0xFF;
    case 0xC0: if (a < EEPROM_SIZE) s_eeprom[a] = c[3]; return 0;
    case 0xAC:
      switch (c[1]) {
        case 0x80: memset(s_flash, 0xFF, sizeof(s_flash)); if (s_hfuse & 0x08) memset(s_eeprom, 0xFF, sizeof(s_eeprom)); s_lock = 0xFF; break;
        case 0xA0: s_lfuse = c[3]; break;
        case 0xA8: s_hfuse = c[3]; break;
        case 0xA4: s_efuse = c[3]; break;
        case 0xE0: s_lock = c[3]; break;
        default: fprintf(stderr, "AVR: unknown AC %02X\n", c[1]); s_errors++; break;
      }
      return 0;
    default:
      fprintf(stderr, "AVR: unknown instruction %02X %02X %02X %02X\n", c[0], c[1], c[2], c[3]);
      s_errors++;
      return 0;
  }
}

static void avr_byte(uint8_t b)
{
  s_cmd[s_pos] = b;
  if (!s_pmode) { // until programming enable: AC 53 xx yy, 53 echoed in the third byte
    if (s_pos == 0) { s_out = 0; s_pos = (b == 0xAC) ? 1 : 0; return; }
    if (s_pos == 1) { s_out = b; if (b != 0x53) { s_pos = 0; return; } s_pos = 2; return; }
    if (s_pos == 2) { s_out = 0; s_pos = 3; return; }
    s_pmode = true;
    s_pos = 0;
    s_out = 0;
    return;
  }
  bool rd = s_cmd[0] == 0x30 || s_cmd[0] == 0x38 || s_cmd[0] == 0x50 || s_cmd[0] == 0x58 ||
            s_cmd[0] == 0xF0 || s_cmd[0] == 0x20 || s_cmd[0] == 0x28 || s_cmd[0] == 0xA0;
  if (s_pos < 3) { // bytes 2 and 3 echo the byte before; a read result goes out in byte 4
    s_out = b;
    if (s_pos == 2 && rd) s_out = instr(s_cmd);
    s_pos++;
    return;
  }
  if (!rd) instr(s_cmd); // writes need byte 4
  s_pos = 0;
  s_out = 0;
}

void gpio_init(unsigned pin) { s_pin[pin] = false; }
void gpio_set_dir(unsigned pin, bool out) { (void)pin; (void)out; }
void gpio_pull_up(unsigned pin) { (void)pin; }

void gpio_put(unsigned pin, bool v)
{
  bool old = s_pin[pin];
  s_pin[pin] = v;
  if (pin == PIN_ISP_RST && !avr_reset()) { s_pmode = false; s_pos = 0; s_bits = 0; } // runs
  if (pin != PIN_ISP_SCK || !avr_reset() || !avr_sees_spi() || old == v) return;
  if (v) { // rising: sample MOSI
    s_in = (uint8_t)((s_in << 1) | (s_pin[PIN_ISP_MOSI] ? 1 : 0));
  } else { // falling: next bit out
    if (++s_bits == 8) {
      s_bits = 0;
      avr_byte(s_in);
    }
  }
}

bool gpio_get(unsigned pin)
{
  if (pin != PIN_ISP_MISO) return s_pin[pin];
  if (!avr_reset()) return true; // MISO floats: the pull-up
  return (s_out >> (7 - s_bits)) & 1;
}

/* ---------------- main ---------------- */

static const char *s_dump[3];

static void dump(int sig)
{
  (void)sig;
  FILE *f = fopen(s_dump[0], "wb"); if (f) { fwrite(s_flash, 1, sizeof(s_flash), f); fclose(f); }
  f = fopen(s_dump[1], "wb"); if (f) { fwrite(s_eeprom, 1, sizeof(s_eeprom), f); fclose(f); }
  f = fopen(s_dump[2], "w");
  if (f) { fprintf(f, "lfuse=%02X hfuse=%02X efuse=%02X lock=%02X errors=%d\n", s_lfuse, s_hfuse, s_efuse, s_lock, s_errors); fclose(f); }
  _exit(0);
}

int main(int argc, char **argv)
{
  if (argc < 4) return 2;
  s_dump[0] = argv[1]; s_dump[1] = argv[2]; s_dump[2] = argv[3];
  memset(s_flash, 0xFF, sizeof(s_flash));
  memset(s_eeprom, 0xFF, sizeof(s_eeprom));
  memset(s_page, 0xFF, sizeof(s_page));
  for (int i = 0; i < FLASH_SIZE; i++) s_flash[i] = (uint8_t)(i * 7); // old firmware
  s_pty = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
  grantpt(s_pty);
  unlockpt(s_pty);
  struct termios t;
  int slave = open(ptsname(s_pty), O_RDWR | O_NOCTTY);
  tcgetattr(slave, &t);
  cfmakeraw(&t);
  tcsetattr(slave, TCSANOW, &t);
  printf("%s\n", ptsname(s_pty));
  fflush(stdout);
  signal(SIGTERM, dump);
  isp_init();
  for (;;) {
    isp_task();
    usb_wait_poll();
  }
}
