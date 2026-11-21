// Two PS/2 devices to the board (keyboard GP4 / GP5, mouse GP6 / GP7), open drain through BSS138:
// set 2 scancodes from HID boot reports, the replies to the commands of the AVR (the PS/2 host).
// The same logic as tools/usb-ps2-bridge (arduino-pico), in C.
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "bridge.h"

#define CLK_LO 40 // us: clock low / high (12.5 kHz)
#define CLK_HI 40

typedef struct {
  uint8_t clk, dat;
  uint8_t q[128];
  uint8_t head, tail;
  uint8_t last;    // the last byte sent (FE: resend)
  uint8_t arg_cmd; // a command waiting for its argument, 0 none
} ps2dev_t;

static ps2dev_t s_kb = { PIN_KB_CLK, PIN_KB_DAT };
static ps2dev_t s_ms = { PIN_MS_CLK, PIN_MS_DAT };

static inline void lo(uint8_t pin) { gpio_set_dir(pin, GPIO_OUT); } // the output value is 0
static inline void hi(uint8_t pin) { gpio_set_dir(pin, GPIO_IN); }  // released: the pull-ups
static inline bool rd(uint8_t pin) { return gpio_get(pin); }
static inline void dly(uint32_t us) { busy_wait_us_32(us); }

static void pin_init(uint8_t pin)
{
  gpio_init(pin);
  gpio_put(pin, 0);
  gpio_set_dir(pin, GPIO_IN);
  gpio_disable_pulls(pin); // 10k to 3.3 V on the low side of the BSS138
}

static void push(ps2dev_t *p, uint8_t b)
{
  uint8_t next = (uint8_t)((p->head + 1) % sizeof(p->q));
  if (next == p->tail) return; // full: dropped
  p->q[p->head] = b;
  p->head = next;
}

static bool empty(const ps2dev_t *p) { return p->head == p->tail; }

// one byte to the host; false when the host took the bus (inhibit or request to send)
static bool ps2_write(ps2dev_t *p, uint8_t d)
{
  if (!rd(p->clk) || !rd(p->dat)) return false;
  uint16_t frame = (uint16_t)d << 1;                           // start bit 0
  frame |= (uint16_t)(!(__builtin_popcount(d) & 1)) << 9;      // odd parity
  frame |= 1u << 10;                                           // stop bit
  for (uint8_t i = 0; i < 11; i++) {
    if (frame & (1u << i)) hi(p->dat); else lo(p->dat);
    dly(15);
    lo(p->clk);
    dly(CLK_LO);
    hi(p->clk);
    dly(10); // the pull-ups bring the clock up
    if (!rd(p->clk) && i < 10) { // the host holds the clock: abort, send it again later
      hi(p->dat);
      return false;
    }
    dly(CLK_HI - 25); // + 15 us of the next bit
  }
  hi(p->dat);
  p->last = d;
  dly(50);
  return true;
}

// a byte from the host after its request to send (clock high, data low); false on an error
static bool ps2_read(ps2dev_t *p, uint8_t *v)
{
  uint16_t bits = 0;
  dly(20);
  for (uint8_t i = 0; i < 10; i++) { // d0..d7, parity, stop
    lo(p->clk);
    dly(CLK_LO);
    hi(p->clk);
    dly(CLK_HI / 2);
    if (rd(p->dat)) bits |= 1u << i;
    dly(CLK_HI / 2);
  }
  // acknowledge: data low for one more clock
  lo(p->dat);
  dly(5);
  lo(p->clk);
  dly(CLK_LO);
  hi(p->clk);
  dly(5);
  hi(p->dat);
  dly(50);
  uint8_t d = bits & 0xFF;
  bool parity = (bits >> 8) & 1;
  *v = d;
  return ((__builtin_popcount(d) + parity) & 1) == 1;
}

/* ---------------- keyboard ---------------- */

// HID usage 0x04..0x65 -> set 2 code
static const uint8_t s_set2[0x66] = {
  0, 0, 0, 0,
  0x1C, 0x32, 0x21, 0x23, 0x24, 0x2B, 0x34, 0x33, 0x43, 0x3B, 0x42, 0x4B, // a..l
  0x3A, 0x31, 0x44, 0x4D, 0x15, 0x2D, 0x1B, 0x2C, 0x3C, 0x2A, 0x1D, 0x22, // m..x
  0x35, 0x1A,                                                             // y z
  0x16, 0x1E, 0x26, 0x25, 0x2E, 0x36, 0x3D, 0x3E, 0x46, 0x45,             // 1..0
  0x5A, 0x76, 0x66, 0x0D, 0x29, 0x4E, 0x55, 0x54, 0x5B, 0x5D, 0x5D, 0x4C, // enter .. ;
  0x52, 0x0E, 0x41, 0x49, 0x4A, 0x58,                                     // ' ` , . / caps
  0x05, 0x06, 0x04, 0x0C, 0x03, 0x0B, 0x83, 0x0A, 0x01, 0x09, 0x78, 0x07, // f1..f12
  0x7C, 0x7E, 0x77,                                                       // prtscr scroll pause
  0x70, 0x6C, 0x7D, 0x71, 0x69, 0x7A, 0x74, 0x6B, 0x72, 0x75,             // ins .. up (E0)
  0x77, 0x4A, 0x7C, 0x7B, 0x79, 0x5A,                                     // num kp/ * - + enter
  0x69, 0x72, 0x7A, 0x6B, 0x73, 0x74, 0x6C, 0x75, 0x7D, 0x70, 0x71,       // kp1..kp9 kp0 kp.
  0x61, 0x2F,                                                             // non-US \, app (E0)
};

static bool usage_e0(uint8_t u)
{
  return (u >= 0x49 && u <= 0x52) || u == 0x54 || u == 0x58 || u == 0x65;
}

// modifiers (usage 0xE0 + bit): lctrl lshift lalt lgui rctrl rshift ralt rgui
static const uint8_t s_mod_code[8] = { 0x14, 0x12, 0x11, 0x1F, 0x14, 0x59, 0x11, 0x27 };
static const uint8_t s_mod_e0 = 0xD8; // 0b11011000

static void kb_code(uint8_t code, bool e0, bool up)
{
  if (e0) push(&s_kb, 0xE0);
  if (up) push(&s_kb, 0xF0);
  push(&s_kb, code);
}

static void kb_usage(uint8_t u, bool up)
{
  if (u == 0x46) { // print screen
    if (!up) { kb_code(0x12, true, false); kb_code(0x7C, true, false); }
    else { kb_code(0x7C, true, true); kb_code(0x12, true, true); }
    return;
  }
  if (u == 0x48) { // pause: a make sequence only
    if (!up) {
      static const uint8_t seq[8] = { 0xE1, 0x14, 0x77, 0xE1, 0xF0, 0x14, 0xF0, 0x77 };
      for (int i = 0; i < 8; i++) push(&s_kb, seq[i]);
    }
    return;
  }
  if (u < sizeof(s_set2) && s_set2[u]) kb_code(s_set2[u], usage_e0(u), up);
}

static uint8_t s_kb_prev[8];

void ps2_kbd_report(const uint8_t *r)
{
  if (r[2] == 0x01) return; // rollover error
  uint8_t mods = r[0], pm = s_kb_prev[0];
  for (uint8_t i = 0; i < 8; i++) {
    uint8_t m = (uint8_t)(1u << i);
    if ((pm & m) && !(mods & m)) kb_code(s_mod_code[i], (s_mod_e0 >> i) & 1, true);
  }
  for (uint8_t i = 2; i < 8; i++) { // released keys
    uint8_t u = s_kb_prev[i];
    if (!u) continue;
    bool still = false;
    for (uint8_t j = 2; j < 8; j++) still |= (r[j] == u);
    if (!still) kb_usage(u, true);
  }
  for (uint8_t i = 0; i < 8; i++) {
    uint8_t m = (uint8_t)(1u << i);
    if (!(pm & m) && (mods & m)) kb_code(s_mod_code[i], (s_mod_e0 >> i) & 1, false);
  }
  for (uint8_t i = 2; i < 8; i++) { // new keys
    uint8_t u = r[i];
    if (!u) continue;
    bool before = false;
    for (uint8_t j = 2; j < 8; j++) before |= (s_kb_prev[j] == u);
    if (!before) kb_usage(u, false);
  }
  memcpy(s_kb_prev, r, 8);
}

void ps2_kbd_release_all(void)
{
  static const uint8_t none[8] = { 0 };
  ps2_kbd_report(none);
}

static void kb_command(uint8_t c)
{
  ps2dev_t *p = &s_kb;
  if (p->arg_cmd) { // the argument of ED / F3 / F0
    uint8_t cmd = p->arg_cmd;
    p->arg_cmd = 0;
    push(p, 0xFA);
    if (cmd == 0xF0 && c == 0) push(p, 0x02); // scancode set 2
    return;
  }
  switch (c) {
    case 0xFF: p->head = p->tail = 0; push(p, 0xFA); push(p, 0xAA); break;
    case 0xFE: push(p, p->last); break;
    case 0xEE: push(p, 0xEE); break;
    case 0xF2: push(p, 0xFA); push(p, 0xAB); push(p, 0x83); break;
    case 0xED: case 0xF3: case 0xF0: p->arg_cmd = c; push(p, 0xFA); break;
    default: push(p, 0xFA); break;
  }
}

/* ---------------- mouse ---------------- */

static bool s_ms_on = false;     // reporting enabled (F4)
static uint8_t s_ms_rate = 100;  // samples per second (F3)
static uint8_t s_ms_btn = 0;
static int16_t s_ms_x = 0, s_ms_y = 0;
static bool s_ms_dirty = false;
static uint32_t s_ms_t = 0;

static int16_t clamp255(int16_t v) { return v < -255 ? -255 : (v > 255 ? 255 : v); }

static void ms_packet(void)
{
  int16_t x = clamp255(s_ms_x), y = clamp255(s_ms_y);
  uint8_t b0 = (uint8_t)(0x08 | (s_ms_btn & 7) | (x < 0 ? 0x10 : 0) | (y < 0 ? 0x20 : 0));
  push(&s_ms, b0);
  push(&s_ms, (uint8_t)x);
  push(&s_ms, (uint8_t)y);
  s_ms_x = (int16_t)(s_ms_x - x);
  s_ms_y = (int16_t)(s_ms_y - y);
  s_ms_dirty = s_ms_x || s_ms_y;
}

void ps2_mouse_report(const uint8_t *r, uint8_t len)
{
  if (len < 3) return;
  uint8_t btn = r[0] & 7;
  if (btn != s_ms_btn) s_ms_dirty = true;
  s_ms_btn = btn;
  s_ms_x = (int16_t)(s_ms_x + (int8_t)r[1]);
  s_ms_y = (int16_t)(s_ms_y - (int8_t)r[2]); // PS/2: up is positive
  if (r[1] || r[2]) s_ms_dirty = true;
}

static void ms_command(uint8_t c)
{
  ps2dev_t *p = &s_ms;
  if (p->arg_cmd) { // the argument of F3 / E8
    if (p->arg_cmd == 0xF3 && c) s_ms_rate = c;
    p->arg_cmd = 0;
    push(p, 0xFA);
    return;
  }
  switch (c) {
    case 0xFF:
      p->head = p->tail = 0;
      s_ms_on = false;
      s_ms_rate = 100;
      push(p, 0xFA); push(p, 0xAA); push(p, 0x00);
      break;
    case 0xFE: push(p, p->last); break;
    case 0xF2: push(p, 0xFA); push(p, 0x00); break;
    case 0xF3: case 0xE8: p->arg_cmd = c; push(p, 0xFA); break;
    case 0xF4: s_ms_on = true; push(p, 0xFA); break;
    case 0xF5: s_ms_on = false; push(p, 0xFA); break;
    case 0xF6: s_ms_rate = 100; push(p, 0xFA); break;
    case 0xE9:
      push(p, 0xFA);
      push(p, (uint8_t)((s_ms_on ? 0x20 : 0) | (s_ms_btn & 7)));
      push(p, 0x02);
      push(p, s_ms_rate);
      break;
    case 0xEB: push(p, 0xFA); ms_packet(); break;
    default: push(p, 0xFA); break;
  }
}

/* ---------------- service ---------------- */

static void service(ps2dev_t *p, void (*command)(uint8_t))
{
  if (rd(p->clk) && !rd(p->dat)) { // the host asks to send
    uint8_t c;
    if (ps2_read(p, &c)) command(c);
    else push(p, 0xFE);
    return;
  }
  if (!empty(p) && ps2_write(p, p->q[p->tail])) {
    p->tail = (uint8_t)((p->tail + 1) % sizeof(p->q));
  }
}

void ps2_init(void)
{
  pin_init(PIN_KB_CLK);
  pin_init(PIN_KB_DAT);
  pin_init(PIN_MS_CLK);
  pin_init(PIN_MS_DAT);
  // power-on self test passed, as a keyboard and a mouse say it
  push(&s_kb, 0xAA);
  push(&s_ms, 0xAA);
  push(&s_ms, 0x00);
}

void ps2_task(void)
{
  if (!target_on()) return; // no board: the lines are not pulled up
  // mouse packets at the sample rate, while reporting is on
  uint32_t now = now_ms();
  if (s_ms_on && s_ms_dirty && empty(&s_ms) && now - s_ms_t >= 1000u / s_ms_rate) {
    s_ms_t = now;
    ms_packet();
  }
  service(&s_kb, kb_command);
  service(&s_ms, ms_command);
}
