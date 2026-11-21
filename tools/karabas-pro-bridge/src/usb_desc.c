// USB descriptors. Interface 0 is the USB-Blaster (VID / PID, EP 0x81 IN / 0x02 OUT, bcdDevice
// 4.00 as the original FT245 one), then two CDC ports: the AVR UART and the AVR ISP. In the
// Blaster-only mode (MODE held at power-up) the device is the Blaster alone, like the original.
#include <string.h>
#include "tusb.h"
#include "pico/unique_id.h"
#include "bridge.h"

enum { ITF_BLASTER = 0, ITF_CDC0, ITF_CDC0_DATA, ITF_CDC1, ITF_CDC1_DATA, ITF_TOTAL };
enum { STR_LANG = 0, STR_MANUF, STR_PRODUCT, STR_SERIAL, STR_CDC0, STR_CDC1 };

#define EP_BLASTER_IN  0x81
#define EP_BLASTER_OUT 0x02
#define EP_CDC0_NOTIF  0x83
#define EP_CDC0_OUT    0x04
#define EP_CDC0_IN     0x84
#define EP_CDC1_NOTIF  0x85
#define EP_CDC1_OUT    0x06
#define EP_CDC1_IN     0x86

static tusb_desc_device_t s_dev = {
  .bLength = sizeof(tusb_desc_device_t),
  .bDescriptorType = TUSB_DESC_DEVICE,
  .bcdUSB = 0x0200,
  .bDeviceClass = TUSB_CLASS_MISC, // IAD for the CDC ports; 0 in the Blaster-only mode
  .bDeviceSubClass = MISC_SUBCLASS_COMMON,
  .bDeviceProtocol = MISC_PROTOCOL_IAD,
  .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
  .idVendor = 0x09FB,  // USB-Blaster: Quartus jtagd looks for this
  .idProduct = 0x6001,
  .bcdDevice = 0x0400,
  .iManufacturer = STR_MANUF,
  .iProduct = STR_PRODUCT,
  .iSerialNumber = STR_SERIAL,
  .bNumConfigurations = 1,
};

uint8_t const *tud_descriptor_device_cb(void)
{
  if (g_blaster_only) {
    s_dev.bcdUSB = 0x0110;
    s_dev.bDeviceClass = 0;
    s_dev.bDeviceSubClass = 0;
    s_dev.bDeviceProtocol = 0;
  }
  return (uint8_t const *)&s_dev;
}

// the interface of the original: class / subclass / protocol FF, IN endpoint first
#define BLASTER_DESC(_itf, _epout, _epin, _size) \
  9, TUSB_DESC_INTERFACE, _itf, 0, 2, TUSB_CLASS_VENDOR_SPECIFIC, 0xFF, 0xFF, 0, \
  7, TUSB_DESC_ENDPOINT, _epin, TUSB_XFER_BULK, U16_TO_U8S_LE(_size), 0, \
  7, TUSB_DESC_ENDPOINT, _epout, TUSB_XFER_BULK, U16_TO_U8S_LE(_size), 0
#define BLASTER_DESC_LEN (9 + 7 + 7)

#define CONFIG_LEN (TUD_CONFIG_DESC_LEN + BLASTER_DESC_LEN + 2 * TUD_CDC_DESC_LEN)
#define CONFIG_LEN_BLASTER (TUD_CONFIG_DESC_LEN + BLASTER_DESC_LEN)

static uint8_t const s_cfg[] = {
  TUD_CONFIG_DESCRIPTOR(1, ITF_TOTAL, 0, CONFIG_LEN, 0x80, 250),
  BLASTER_DESC(ITF_BLASTER, EP_BLASTER_OUT, EP_BLASTER_IN, CFG_TUD_VENDOR_EPSIZE),
  TUD_CDC_DESCRIPTOR(ITF_CDC0, STR_CDC0, EP_CDC0_NOTIF, 8, EP_CDC0_OUT, EP_CDC0_IN, 64),
  TUD_CDC_DESCRIPTOR(ITF_CDC1, STR_CDC1, EP_CDC1_NOTIF, 8, EP_CDC1_OUT, EP_CDC1_IN, 64),
};

static uint8_t const s_cfg_blaster[] = {
  TUD_CONFIG_DESCRIPTOR(1, 1, 0, CONFIG_LEN_BLASTER, 0x80, 250),
  BLASTER_DESC(ITF_BLASTER, EP_BLASTER_OUT, EP_BLASTER_IN, CFG_TUD_VENDOR_EPSIZE),
};

uint8_t const *tud_descriptor_configuration_cb(uint8_t index)
{
  (void)index;
  return g_blaster_only ? s_cfg_blaster : s_cfg;
}

static char const *const s_str[] = {
  [STR_MANUF] = "Karabas",
  [STR_PRODUCT] = "USB-Blaster",
  [STR_SERIAL] = NULL, // the flash unique id
  [STR_CDC0] = "Karabas-Pro AVR UART",
  [STR_CDC1] = "Karabas-Pro AVR ISP",
};

static uint16_t s_buf[33];

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
  (void)langid;
  size_t n = 0;
  if (index == STR_LANG) {
    s_buf[1] = 0x0409;
    n = 1;
  } else if (index == STR_SERIAL) {
    char id[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
    pico_get_unique_board_id_string(id, sizeof(id));
    for (n = 0; id[n] && n < 32; n++) s_buf[1 + n] = (uint16_t)id[n];
  } else {
    if (index >= sizeof(s_str) / sizeof(s_str[0]) || !s_str[index]) return NULL;
    char const *s = s_str[index];
    for (n = 0; s[n] && n < 32; n++) s_buf[1 + n] = (uint16_t)s[n];
  }
  s_buf[0] = (uint16_t)((TUSB_DESC_STRING << 8) | (2 * n + 2));
  return s_buf;
}
