/*
 * Karabas-Pro bridge, RP2040 (README.md).
 *
 *  core 0: USB device: interface 0 USB-Blaster (JTAG of the FPGA and the CPLD), CDC 0 the AVR
 *          UART (AT+KARABAS=, docs/AT_KARABAS.md), CDC 1 the AVR ISP (STK500v1); the two PS/2
 *          devices to the board;
 *  core 1: USB host on PIO (Pico-PIO-USB, D+ GP2 / D- GP3): HID boot keyboard and mouse, their
 *          reports go to core 0 through a queue.
 */
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/util/queue.h"
#include "hardware/adc.h"
#include "hardware/clocks.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/uart.h"
#include "pio_usb.h"
#include "tusb.h"
#include "bridge.h"

bool g_blaster_only = false;

uint32_t now_ms(void) { return to_ms_since_boot(get_absolute_time()); }

/* ---------------- the board: power senses ---------------- */

static bool s_target = false;
static uint32_t s_sense_ms = 0;

static void sense_init(void)
{
  adc_init();
  adc_gpio_init(PIN_VTGT);
  adc_select_input(PIN_VTGT - 26);
  gpio_init(PIN_VJTAG);
  gpio_set_dir(PIN_VJTAG, GPIO_IN);
  gpio_disable_pulls(PIN_VJTAG); // 100k to GND on the board of the bridge
}

static void sense_task(void)
{
  uint32_t now = now_ms();
  if (now - s_sense_ms < 5) return;
  s_sense_ms = now;
  uint16_t raw = adc_read(); // 5 V * 33 / 55 = 3.0 V = 3723; on above 4.0 V, off below 3.5 V
  if (raw > 2978) s_target = true;
  else if (raw < 2606) s_target = false;
}

bool target_on(void) { return s_target; }
bool jtag_vref_on(void) { return gpio_get(PIN_VJTAG); }

/* ---------------- the AVR UART <-> CDC 0 ---------------- */

static bool s_uart_on = false;

// AVR -> USB: an interrupt ring, the main loop can be away for a few ms (PS/2 bytes, JTAG)
static uint8_t s_rx_ring[1024];
static volatile uint16_t s_rx_head, s_rx_tail;

static void uart_rx_irq(void)
{
  while (uart_is_readable(uart0)) {
    uint8_t c = (uint8_t)uart_get_hw(uart0)->dr;
    uint16_t next = (uint16_t)((s_rx_head + 1) % sizeof(s_rx_ring));
    if (next != s_rx_tail) {
      s_rx_ring[s_rx_head] = c;
      s_rx_head = next;
    }
  }
}

// GP0 is the UART only while the board is on; else an input, the 10k pull-up holds AVR_RX idle
static void uart_task(void)
{
  if (g_blaster_only) return;
  if (s_target != s_uart_on) {
    s_uart_on = s_target;
    gpio_set_function(PIN_UART_TX, s_uart_on ? GPIO_FUNC_UART : GPIO_FUNC_SIO);
  }
  uint8_t buf[64];
  uint32_t n = 0;
  while (s_rx_tail != s_rx_head && n < sizeof(buf)) {
    buf[n++] = s_rx_ring[s_rx_tail];
    s_rx_tail = (uint16_t)((s_rx_tail + 1) % sizeof(s_rx_ring));
  }
  if (n && tud_cdc_n_connected(0)) {
    tud_cdc_n_write(0, buf, n);
    tud_cdc_n_write_flush(0);
  }
  while (tud_cdc_n_available(0) && uart_is_writable(uart0)) {
    int c = tud_cdc_n_read_char(0);
    if (c < 0) break;
    if (s_uart_on) uart_putc_raw(uart0, (char)c);
  }
}

// the AVR rate follows the port setting (115200 by default, the AVR firmware's)
void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *lc)
{
  if (itf == 0 && lc->bit_rate >= 1200 && lc->bit_rate <= 1000000) uart_set_baudrate(uart0, lc->bit_rate);
}

/* ---------------- core 1 -> core 0: HID reports ---------------- */

enum { EV_KBD = 1, EV_MOUSE, EV_KBD_ON, EV_MOUSE_ON, EV_OFF };
typedef struct {
  uint8_t kind;
  uint8_t len;
  uint8_t d[8];
} hid_ev_t;
static queue_t s_q;
static bool s_kb_usb = false, s_ms_usb = false;

static void hid_events(void)
{
  hid_ev_t ev;
  while (queue_try_remove(&s_q, &ev)) {
    switch (ev.kind) {
      case EV_KBD: ps2_kbd_report(ev.d); break;
      case EV_MOUSE: ps2_mouse_report(ev.d, ev.len); break;
      case EV_KBD_ON: s_kb_usb = true; break;
      case EV_MOUSE_ON: s_ms_usb = true; break;
      case EV_OFF: // a device left: keys up
        if (ev.d[0] == HID_ITF_PROTOCOL_KEYBOARD) {
          ps2_kbd_release_all();
          s_kb_usb = false;
        } else {
          s_ms_usb = false;
        }
        break;
    }
  }
  gpio_put(PIN_LED, s_kb_usb || s_ms_usb);
}

/* ---------------- core 0 ---------------- */

void usb_wait_poll(void)
{
  tud_task();
  sense_task();
}

static void core1_main(void);

// the USB stack did not start: the USB LED blinks fast, for ever
static void fail_blink(void)
{
  for (;;) {
    gpio_xor_mask(1u << PIN_LED);
    sleep_ms(100);
  }
}

int main(void)
{
  set_sys_clock_khz(120000, true); // Pico-PIO-USB: 120 or 240 MHz

  gpio_init(PIN_MODE);
  gpio_set_dir(PIN_MODE, GPIO_IN);
  gpio_pull_up(PIN_MODE);
  gpio_init(PIN_LED);
  gpio_set_dir(PIN_LED, GPIO_OUT);
  sleep_ms(2);
  g_blaster_only = !gpio_get(PIN_MODE);

  sense_init();
  isp_init(); // first: the ISP lines released
  blaster_reset();
  ps2_init();

  uart_init(uart0, AVR_BAUD);
  gpio_set_function(PIN_UART_RX, GPIO_FUNC_UART);
  gpio_pull_up(PIN_UART_RX);
  gpio_init(PIN_UART_TX); // input until the board is seen (10k pull-up on the board of the bridge)
  gpio_set_dir(PIN_UART_TX, GPIO_IN);
  gpio_disable_pulls(PIN_UART_TX);
  irq_set_exclusive_handler(UART0_IRQ, uart_rx_irq);
  irq_set_enabled(UART0_IRQ, true);
  uart_set_irq_enables(uart0, true, false);

  queue_init(&s_q, sizeof(hid_ev_t), 64);
  multicore_launch_core1(core1_main);

  tusb_rhport_init_t dev = { .role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_AUTO };
  if (!tusb_init(0, &dev)) fail_blink();

  for (;;) {
    tud_task();
    sense_task();
    blaster_task();
    isp_task();
    uart_task();
    hid_events();
    ps2_task();
  }
}

void tud_mount_cb(void) { blaster_reset(); }
void tud_umount_cb(void) { blaster_reset(); isp_release(); }
void tud_suspend_cb(bool remote_wakeup_en) { (void)remote_wakeup_en; blaster_reset(); }
void tud_resume_cb(void) { blaster_reset(); }

/* ---------------- core 1: USB host ---------------- */

static void post(uint8_t kind, const uint8_t *d, uint8_t len)
{
  hid_ev_t ev = { kind, len, { 0 } };
  if (len > sizeof(ev.d)) len = sizeof(ev.d);
  if (d) memcpy(ev.d, d, len);
  queue_try_add(&s_q, &ev);
}

static void core1_main(void)
{
  pio_usb_configuration_t cfg = PIO_USB_DEFAULT_CONFIG;
  cfg.pin_dp = PIN_USBH_DP;
  tuh_configure(1, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &cfg);
  tusb_rhport_init_t host = { .role = TUSB_ROLE_HOST, .speed = TUSB_SPEED_AUTO };
  if (!tusb_init(1, &host)) return; // core 1 stops; PS/2 from USB stays off, the rest works
  for (;;) tuh_task();
}

void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t instance, uint8_t const *desc, uint16_t len)
{
  (void)desc;
  (void)len;
  uint8_t proto = tuh_hid_interface_protocol(dev_addr, instance);
  if (proto == HID_ITF_PROTOCOL_KEYBOARD || proto == HID_ITF_PROTOCOL_MOUSE) {
    tuh_hid_set_protocol(dev_addr, instance, HID_PROTOCOL_BOOT);
    post(proto == HID_ITF_PROTOCOL_KEYBOARD ? EV_KBD_ON : EV_MOUSE_ON, NULL, 0);
    tuh_hid_receive_report(dev_addr, instance);
  }
}

void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t instance)
{
  uint8_t proto = tuh_hid_interface_protocol(dev_addr, instance);
  post(EV_OFF, &proto, 1);
}

void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t instance, uint8_t const *report, uint16_t len)
{
  uint8_t proto = tuh_hid_interface_protocol(dev_addr, instance);
  if (proto == HID_ITF_PROTOCOL_KEYBOARD && len >= 8) post(EV_KBD, report, 8);
  else if (proto == HID_ITF_PROTOCOL_MOUSE) post(EV_MOUSE, report, (uint8_t)(len > 8 ? 8 : len));
  tuh_hid_receive_report(dev_addr, instance);
}
