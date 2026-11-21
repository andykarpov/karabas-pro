// USB-Blaster (FT245 + CPLD protocol) on the vendor interface, JTAG only: TCK GP8, TMS GP9,
// TDI GP10, TDO GP11, 3.3 V straight to J2 of the board (FPGA and CPLD in one chain).
//
// Based on pico-usb-blaster by thisiseth (MIT License, Copyright (c) 2024 thisiseth,
// https://github.com/thisiseth/pico-usb-blaster): the protocol, the FT245 EEPROM image and the
// IN packet framing; karabas: own pins (not contiguous), JTAG only, outputs only while the
// board's 3.3 V is on J2.
//
// Host -> device bytes:
//   bit 7 = 0: bit-bang: bit 0 TCK, 1 TMS, 4 TDI, 5 output enable (LED), 6 read back
//              (bit 0 TDO, bit 1 nSTATUS / DATAOUT: not wired, 0);
//   bit 7 = 1: shift: the next (bits 5..0) bytes are shifted out on TDI LSB first with TCK
//              pulses, bit 6 = the TDO bits come back as bytes.
// Every IN packet starts with the two FTDI modem status bytes 31 60.
//
// The licence of pico-usb-blaster, for the parts taken from it:
//
// MIT License
//
// Copyright (c) 2024 thisiseth
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "tusb.h"
#include "bridge.h"

#define OUT_MASK ((1u << PIN_TCK) | (1u << PIN_TMS) | (1u << PIN_TDI))

static bool s_init = false;
static bool s_oe = false;
static int s_shift_left = 0;
static bool s_shift_read = false;

static inline void delay_cycles(void)
{
  __asm volatile("nop\n nop\n nop\n nop\n nop\n");
}

static void pins_init(void)
{
  gpio_init_mask(OUT_MASK | (1u << PIN_TDO));
  gpio_put_masked(OUT_MASK, 0);
  gpio_set_dir_in_masked(OUT_MASK | (1u << PIN_TDO)); // high-Z: the board's own pull-ups
  gpio_disable_pulls(PIN_TCK);
  gpio_disable_pulls(PIN_TMS);
  gpio_disable_pulls(PIN_TDI);
  gpio_pull_up(PIN_TDO); // a TDO of nothing reads 1, as on an open cable
  gpio_init(PIN_LED_JTAG);
  gpio_set_dir(PIN_LED_JTAG, GPIO_OUT);
  gpio_put(PIN_LED_JTAG, 0);
  s_init = true;
}

static void output_enable(bool en)
{
  en = en && jtag_vref_on(); // never drive a board that is off
  if (en == s_oe) return;
  s_oe = en;
  gpio_put(PIN_LED_JTAG, en);
  if (en) gpio_set_dir_out_masked(OUT_MASK);
  else gpio_set_dir_in_masked(OUT_MASK);
}

static inline uint8_t bitbang(uint8_t b)
{
  uint8_t ret = gpio_get(PIN_TDO) ? 1 : 0;
  delay_cycles();
  uint32_t v = ((b & 0x01) ? (1u << PIN_TCK) : 0) |
               ((b & 0x02) ? (1u << PIN_TMS) : 0) |
               ((b & 0x10) ? (1u << PIN_TDI) : 0);
  gpio_put_masked(OUT_MASK, v);
  return ret;
}

// 8 bits, LSB first: TDI set and TDO sampled while TCK is low, the rising edge clocks both
static inline uint8_t shift(uint8_t d)
{
  uint8_t ret = 0;
  for (int i = 0; i < 8; i++) {
    gpio_put(PIN_TDI, d & 1);
    delay_cycles(); // TDO of the previous falling edge through the cable
    ret >>= 1;
    if (gpio_get(PIN_TDO)) ret |= 0x80;
    gpio_put(PIN_TCK, 1);
    delay_cycles();
    delay_cycles();
    gpio_put(PIN_TCK, 0);
    d >>= 1;
  }
  return ret;
}

void blaster_reset(void)
{
  if (!s_init) pins_init();
  s_shift_left = 0;
  output_enable(false);
  gpio_put_masked(OUT_MASK, 0);
}

static int process(const uint8_t *rx, int n, uint8_t *tx)
{
  int t = 0;
  for (int i = 0; i < n; i++) {
    uint8_t b = rx[i];
    if (s_shift_left > 0) {
      uint8_t in = shift(b);
      if (s_shift_read) tx[t++] = in;
      s_shift_left--;
    } else if (b & 0x80) {
      s_shift_read = (b & 0x40) != 0;
      s_shift_left = b & 0x3F;
      gpio_put(PIN_TCK, 0);
    } else {
      output_enable((b & 0x20) != 0);
      uint8_t in = bitbang(b);
      if (b & 0x40) tx[t++] = in;
    }
  }
  return t;
}

/* ---------------- FT245 EEPROM and vendor requests ---------------- */

// the EEPROM of an original USB-Blaster (from pico-usb-blaster, derived from
// http://sa89a.net/mp.cgi/ele/ub.htm)
static const uint8_t s_eeprom[128] = {
  0x00, 0x00, 0xFB, 0x09, 0x01, 0x60, 0x00, 0x04, 0x80, 0x28, 0x1C, 0x00, 0x10, 0x01, 0x94, 0x0E,
  0xA2, 0x18, 0xBA, 0x12, 0x0E, 0x03, 0x41, 0x00, 0x6C, 0x00, 0x74, 0x00, 0x65, 0x00, 0x72, 0x00,
  0x61, 0x00, 0x18, 0x03, 0x55, 0x00, 0x53, 0x00, 0x42, 0x00, 0x2D, 0x00, 0x42, 0x00, 0x6C, 0x00,
  0x61, 0x00, 0x73, 0x00, 0x74, 0x00, 0x65, 0x00, 0x72, 0x00, 0x12, 0x03, 0x30, 0x00, 0x30, 0x00,
  0x30, 0x00, 0x30, 0x00, 0x30, 0x00, 0x30, 0x00, 0x30, 0x00, 0x30, 0x00, 0x01, 0x02, 0x03, 0x01,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x85, 0xD0,
};

// FTDI vendor requests (recipient device): 0x90 reads an EEPROM word, other IN requests get the
// modem status, OUT requests (reset, latency, baud...) are accepted and ignored
bool tud_vendor_control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const *req)
{
  static uint8_t resp[2];
  if (stage != CONTROL_STAGE_SETUP) return true;
  if (req->bmRequestType_bit.type != TUSB_REQ_TYPE_VENDOR) return false;
  if (req->bmRequestType_bit.direction == TUSB_DIR_IN) {
    if (req->bRequest == 0x90) {
      uint16_t a = (uint16_t)(req->wIndex * 2);
      resp[0] = (a + 1 < sizeof(s_eeprom)) ? s_eeprom[a] : 0;
      resp[1] = (a + 1 < sizeof(s_eeprom)) ? s_eeprom[a + 1] : 0;
    } else {
      resp[0] = 0x36;
      resp[1] = 0x83;
    }
    return tud_control_xfer(rhport, req, resp, req->wLength < 2 ? req->wLength : 2);
  }
  if (req->wLength) return tud_control_xfer(rhport, req, NULL, 0);
  return tud_control_status(rhport, req);
}

/* ---------------- bulk ---------------- */

static uint8_t s_tx[2 + 64 * 2] = { 0x31, 0x60 };
static int s_tx_ready = 0;
static uint32_t s_tx_ms = 0;

void blaster_task(void)
{
  if (!tud_mounted()) {
    s_tx_ready = 0;
    return;
  }
  if (!jtag_vref_on()) output_enable(false); // the board went off
  // 64 bytes in can make 64 bytes to send
  if (tud_vendor_available() && s_tx_ready <= 64) {
    uint8_t buf[64];
    int n = (int)tud_vendor_read(buf, sizeof(buf));
    s_tx_ready += process(buf, n, s_tx + 2 + s_tx_ready);
  }
  uint32_t now = now_ms();
  if (s_tx_ready + 2 >= 64 || now - s_tx_ms >= 10) {
    int n = s_tx_ready > 62 ? 62 : s_tx_ready;
    if (tud_vendor_write_available() < (uint32_t)(n + 2)) return;
    tud_vendor_write(s_tx, (uint32_t)(n + 2));
    tud_vendor_write_flush();
    s_tx_ms = now;
    s_tx_ready -= n;
    if (s_tx_ready > 0) memmove(s_tx + 2, s_tx + 2 + n, (size_t)s_tx_ready);
  }
}
