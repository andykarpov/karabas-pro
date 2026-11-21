// TinyUSB: device on the native USB (rhport 0, core 0), host on PIO (rhport 1, core 1).
#pragma once

#ifndef CFG_TUSB_MCU
#error CFG_TUSB_MCU must be defined
#endif
#ifndef CFG_TUSB_OS
#define CFG_TUSB_OS           OPT_OS_NONE
#endif
#define CFG_TUSB_DEBUG        0

#define CFG_TUD_ENABLED       1
#define CFG_TUD_MAX_SPEED     OPT_MODE_FULL_SPEED
#define CFG_TUH_ENABLED       1
#define CFG_TUH_MAX_SPEED     OPT_MODE_FULL_SPEED
#define CFG_TUH_RPI_PIO_USB   1

#define CFG_TUD_MEM_SECTION
#define CFG_TUD_MEM_ALIGN     __attribute__ ((aligned(4)))
#define CFG_TUH_MEM_SECTION
#define CFG_TUH_MEM_ALIGN     __attribute__ ((aligned(4)))

// the FT245 of a USB-Blaster has 8 bytes on EP0
#define CFG_TUD_ENDPOINT0_SIZE 8

// interface 0: USB-Blaster (vendor); CDC 0: AVR UART, CDC 1: AVR ISP (STK500v1)
#define CFG_TUD_VENDOR            1
#define CFG_TUD_VENDOR_EPSIZE     64
#define CFG_TUD_VENDOR_RX_BUFSIZE 64
#define CFG_TUD_VENDOR_TX_BUFSIZE 64
#define CFG_TUD_CDC               2
#define CFG_TUD_CDC_RX_BUFSIZE    512
#define CFG_TUD_CDC_TX_BUFSIZE    512
#define CFG_TUD_CDC_EP_BUFSIZE    64

#define CFG_TUH_ENUMERATION_BUFSIZE 256
#define CFG_TUH_HUB                 1
#define CFG_TUH_DEVICE_MAX          4
#define CFG_TUH_HID                 8
#define CFG_TUH_HID_EPIN_BUFSIZE    64
#define CFG_TUH_HID_EPOUT_BUFSIZE   64
