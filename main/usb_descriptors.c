/* USB descriptors: USB Audio 2.0 stereo output (48 kHz, 16 bits, asynchronous with feedback) and CDC console. */
#include <string.h>

#include "esp_mac.h"
#include "tusb.h"
#include "usb_ids.h"

#define EP_AUDIO 0x01
#define EP_FEEDBACK 0x81
#define EP_CDC_NOTIFY 0x82
#define EP_CDC_OUT 0x03
#define EP_CDC_IN 0x83

enum { STRING_LANGUAGE, STRING_MANUFACTURER, STRING_PRODUCT, STRING_SERIAL, STRING_CONSOLE };

static const tusb_desc_device_t device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC, /* interface association descriptors */
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x303A, /* Espressif */
    .idProduct = 0x4011,
    .bcdDevice = 0x0100,
    .iManufacturer = STRING_MANUFACTURER,
    .iProduct = STRING_PRODUCT,
    .iSerialNumber = STRING_SERIAL,
    .bNumConfigurations = 1,
};

#define AUDIO_CONTROL_LENGTH                                                                                 \
    (TUD_AUDIO20_DESC_CLK_SRC_LEN + TUD_AUDIO20_DESC_INPUT_TERM_LEN + TUD_AUDIO20_DESC_OUTPUT_TERM_LEN +     \
     TUD_AUDIO20_DESC_FEATURE_UNIT_LEN(2))
#define AUDIO_LENGTH                                                                                         \
    (TUD_AUDIO20_DESC_IAD_LEN + TUD_AUDIO20_DESC_STD_AC_LEN + TUD_AUDIO20_DESC_CS_AC_LEN +                   \
     AUDIO_CONTROL_LENGTH + 2 * TUD_AUDIO20_DESC_STD_AS_LEN + TUD_AUDIO20_DESC_CS_AS_INT_LEN +               \
     TUD_AUDIO20_DESC_TYPE_I_FORMAT_LEN + TUD_AUDIO20_DESC_STD_AS_ISO_EP_LEN +                               \
     TUD_AUDIO20_DESC_CS_AS_ISO_EP_LEN + TUD_AUDIO20_DESC_STD_AS_ISO_FB_EP_LEN)
#define CONFIGURATION_LENGTH (TUD_CONFIG_DESC_LEN + AUDIO_LENGTH + TUD_CDC_DESC_LEN)

#define FRONT_LEFT_RIGHT (AUDIO20_CHANNEL_CONFIG_FRONT_LEFT | AUDIO20_CHANNEL_CONFIG_FRONT_RIGHT)
#define MUTE (AUDIO20_CTRL_RW << AUDIO20_FEATURE_UNIT_CTRL_MUTE_POS)
#define VOLUME (AUDIO20_CTRL_RW << AUDIO20_FEATURE_UNIT_CTRL_VOLUME_POS)

static const uint8_t configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, INTERFACES, 0, CONFIGURATION_LENGTH, 0, 250),

    TUD_AUDIO20_DESC_IAD(INTERFACE_AUDIO_CONTROL, 2, 0),
    TUD_AUDIO20_DESC_STD_AC(INTERFACE_AUDIO_CONTROL, 0, STRING_PRODUCT),
    TUD_AUDIO20_DESC_CS_AC(0x0200, AUDIO20_FUNC_HEADSET, AUDIO_CONTROL_LENGTH, 0),
    TUD_AUDIO20_DESC_CLK_SRC(ENTITY_CLOCK, AUDIO20_CLOCK_SOURCE_ATT_INT_FIX_CLK,
                             (AUDIO20_CTRL_R << AUDIO20_CLOCK_SOURCE_CTRL_CLK_FRQ_POS), ENTITY_INPUT, 0),
    TUD_AUDIO20_DESC_INPUT_TERM(ENTITY_INPUT, AUDIO_TERM_TYPE_USB_STREAMING, 0, ENTITY_CLOCK, 2, FRONT_LEFT_RIGHT, 0,
                                0, 0),
    TUD_AUDIO20_DESC_OUTPUT_TERM(ENTITY_OUTPUT, AUDIO_TERM_TYPE_OUT_HEADPHONES, ENTITY_INPUT, ENTITY_VOLUME,
                                 ENTITY_CLOCK, 0, 0),
    TUD_AUDIO20_DESC_FEATURE_UNIT(ENTITY_VOLUME, ENTITY_INPUT, 0, MUTE, VOLUME, VOLUME),
    TUD_AUDIO20_DESC_STD_AS_INT(INTERFACE_AUDIO_STREAM, 0, 0, 0), /* idle */
    TUD_AUDIO20_DESC_STD_AS_INT(INTERFACE_AUDIO_STREAM, 1, 2, 0), /* streaming */
    TUD_AUDIO20_DESC_CS_AS_INT(ENTITY_INPUT, AUDIO20_CTRL_NONE, AUDIO20_FORMAT_TYPE_I, AUDIO20_DATA_FORMAT_TYPE_I_PCM,
                               2, FRONT_LEFT_RIGHT, 0),
    TUD_AUDIO20_DESC_TYPE_I_FORMAT(2, 16),
    TUD_AUDIO20_DESC_STD_AS_ISO_EP(EP_AUDIO,
                                   (uint8_t)((uint8_t)TUSB_XFER_ISOCHRONOUS | (uint8_t)TUSB_ISO_EP_ATT_ASYNCHRONOUS |
                                             (uint8_t)TUSB_ISO_EP_ATT_DATA),
                                   CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX, 1),
    TUD_AUDIO20_DESC_CS_AS_ISO_EP(AUDIO20_CS_AS_ISO_DATA_EP_ATT_NON_MAX_PACKETS_OK, AUDIO20_CTRL_NONE,
                                  AUDIO20_CS_AS_ISO_DATA_EP_LOCK_DELAY_UNIT_UNDEFINED, 0),
    TUD_AUDIO20_DESC_STD_AS_ISO_FB_EP(EP_FEEDBACK, 4, 1),

    TUD_CDC_DESCRIPTOR(INTERFACE_CDC, STRING_CONSOLE, EP_CDC_NOTIFY, 8, EP_CDC_OUT, EP_CDC_IN, 64),
};
_Static_assert(sizeof configuration == CONFIGURATION_LENGTH, "configuration length");

static const char *const strings[] = {
    [STRING_MANUFACTURER] = "esp2ear",
    [STRING_PRODUCT] = "Hearing aids",
    [STRING_CONSOLE] = "Hearing aids console",
};

const uint8_t *tud_descriptor_device_cb(void)
{
    return (const uint8_t *)&device;
}

const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    (void)index;
    return configuration;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t language)
{
    (void)language;
    static uint16_t text[32];
    char serial[13];
    const char *s = NULL;
    unsigned count = 0;
    if (index == STRING_LANGUAGE) {
        text[1] = 0x0409;
        count = 1;
    } else if (index == STRING_SERIAL) {
        uint8_t mac[6] = {0};
        esp_efuse_mac_get_default(mac);
        snprintf(serial, sizeof serial, "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        s = serial;
    } else if (index < sizeof strings / sizeof strings[0]) {
        s = strings[index];
    }
    if (index != STRING_LANGUAGE) {
        if (s == NULL)
            return NULL;
        for (; s[count] && count < 31; count++)
            text[1 + count] = (uint8_t)s[count];
    }
    text[0] = (uint16_t)(TUSB_DESC_STRING << 8 | (2 * count + 2));
    return text;
}
