#include "tusb.h"
#include "pico/unique_id.h"

#include <string.h>

enum { CONFIG_LEN = TUD_CONFIG_DESC_LEN + 2 * TUD_CDC_DESC_LEN };

static const tusb_desc_device_t device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0xcafe,
    .idProduct = 0x4021,
    .bcdDevice = 0x0101,
    .iManufacturer = 1,
    .iProduct = 2,
    .iSerialNumber = 3,
    .bNumConfigurations = 1
};

static const uint8_t config[] = {
    TUD_CONFIG_DESCRIPTOR(1, 4, 0, CONFIG_LEN, 0, 100),
    TUD_CDC_DESCRIPTOR(0, 4, 0x81, 8, 0x02, 0x82, 64),
    TUD_CDC_DESCRIPTOR(2, 5, 0x83, 8, 0x04, 0x84, 64)
};

_Static_assert(sizeof config == CONFIG_LEN, "USB configuration length mismatch");

const uint8_t *tud_descriptor_device_cb(void)
{
    return (const uint8_t *)&device;
}

const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    return index == 0 ? config : NULL;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t langid)
{
    (void)langid;
    static const char *const strings[] = {
        NULL, "RP1", "RP2040 NOR Filesystem", NULL, "Main data", "Debug"
    };
    static uint16_t desc[32];
    if (index >= sizeof strings / sizeof *strings)
        return NULL;
    if (!index) {
        desc[0] = TUSB_DESC_STRING << 8 | 4;
        desc[1] = 0x0409;
        return desc;
    }
    char serial[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];
    const char *value = strings[index];
    if (index == 3) {
        pico_get_unique_board_id_string(serial, sizeof serial);
        value = serial;
    }
    size_t len = strlen(value);
    for (size_t i = 0; i < len; ++i)
        desc[i + 1] = (uint8_t)value[i];
    desc[0] = (uint16_t)(TUSB_DESC_STRING << 8 | (2 * len + 2));
    return desc;
}
