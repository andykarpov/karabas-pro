// Karabas-Pro bridge: pins of the RP2040 (schematic pcb/karabas-pro-bridge). GP0..GP15 are the
// same on a plain Pico, so the firmware also runs on a Pico wired by hand.
#pragma once

#define PIN_UART_TX   0  // -> AVR RX (J6 pin 4), through the 74HCT125 (5 V)
#define PIN_UART_RX   1  // <- AVR TX (J6 pin 3), through the 74LVC125 (3.3 V, 5 V tolerant)
#define PIN_USBH_DP   2  // USB host D+ (Pico-PIO-USB), D- is GP3
#define PIN_KB_CLK    4  // PS/2 keyboard, open drain through BSS138
#define PIN_KB_DAT    5
#define PIN_MS_CLK    6  // PS/2 mouse
#define PIN_MS_DAT    7
#define PIN_TCK       8  // FPGA JTAG (J2 of the board, 3.3 V, direct)
#define PIN_TMS       9
#define PIN_TDI      10
#define PIN_TDO      11  // input
#define PIN_ISP_MOSI 12  // AVR ISP (J5 of the board), through the 74HCT125
#define PIN_ISP_SCK  13
#define PIN_ISP_MISO 14  // input, through the 74LVC125
#define PIN_ISP_RST  15  // low = /OE of the reset channel (its input is GND): AVR in reset
#define PIN_ISP_OE   16  // low = /OE of MOSI and SCK: the ISP drives the AVR SPI lines
#define PIN_MODE     18  // button to GND: held at power-up = USB-Blaster only (no serial ports)
#define PIN_LED_JTAG 19
#define PIN_LED_ISP  20
#define PIN_LED      25  // a USB keyboard or mouse is connected
#define PIN_VTGT     26  // ADC0: the 5 V of the board (PS/2 pin 4) through 22k / 33k
#define PIN_VJTAG    27  // the 3.3 V of the board (J2 pin 4) through 10k, 100k to GND

#define AVR_BAUD 115200
