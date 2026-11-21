// Karabas-Pro bridge: what the parts share.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "board.h"

extern bool g_blaster_only; // MODE held at power-up: the USB device is the Blaster alone

uint32_t now_ms(void);
bool target_on(void);     // the 5 V of the board is there (PS/2 pin 4)
bool jtag_vref_on(void);  // the 3.3 V of the board is on J2 pin 4
void usb_wait_poll(void); // tud_task() from inside a long wait of a part

// PS/2 keyboard and mouse to the board (ps2dev.c)
void ps2_init(void);
void ps2_task(void);
void ps2_kbd_report(const uint8_t *r);   // HID boot keyboard report, 8 bytes
void ps2_mouse_report(const uint8_t *r, uint8_t len);
void ps2_kbd_release_all(void);

// USB-Blaster on the vendor interface (blaster.c)
void blaster_reset(void);
void blaster_task(void);

// AVR ISP, STK500v1 on CDC 1 (isp.c)
void isp_init(void);
void isp_task(void);
void isp_release(void);
