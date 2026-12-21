/*
 * ESP32-S3 Composite USB Descriptors (UAC 1.0 Asynchronous Speaker + WebHID)
 */

#include "usb_internal.h"

#include "class/hid/hid_device.h"
#include "class/audio/audio_device.h"

/* 64-byte Generic In/Out Raw Report Descriptor for WebHID */
static const uint8_t s_hid_report_desc[] = {
    TUD_HID_REPORT_DESC_GENERIC_INOUT(WEBHID_REPORT_SIZE)
};

/* String Descriptor Index */
enum {
    STRID_LANGID = 0,
    STRID_MANUFACTURER,
    STRID_PRODUCT,
    STRID_SERIAL,
    STRID_AUDIO_INTERFACE,
    STRID_HID_INTERFACE,
};

/* Device Descriptor */
static const tusb_desc_device_t s_device_desc = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    /* Use Interface Association Descriptor (IAD) for Audio + HID Composite */
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    .idVendor = 0x303A,  /* Espressif Vendor ID */
    .idProduct = 0x4002, /* TinyUSB Composite Product ID */
    .bcdDevice = 0x0100,
    .iManufacturer = STRID_MANUFACTURER,
    .iProduct = STRID_PRODUCT,
    .iSerialNumber = STRID_SERIAL,
    .bNumConfigurations = 0x01
};

/* String Descriptors */
static const char *s_string_desc[] = {
    (char[]){0x09, 0x04},        /* 0: English (0x0409) */
    "Ascension Audio",           /* 1: Manufacturer */
    "ESP32-S3 Hi-Fi DSP DAC",    /* 2: Product */
    "123456",                    /* 3: Serial */
    "Ascension Hi-Fi Audio",     /* 4: Audio Interface String */
    "WebHID Live PEQ Interface", /* 5: HID Interface String */
};

/* Endpoint Definitions (strictly partitioned: EP1 = Audio/Feedback, EP2 = WebHID) */
#define EPNUM_AUDIO_OUT 0x01
#define EPNUM_AUDIO_FB  0x81
#define EPNUM_HID_OUT   0x02
#define EPNUM_HID_IN    0x82

/* Interface Association Descriptor Macro for UAC 1.0 */
#define TUD_AUDIO10_DESC_IAD_LEN 8
#define TUD_AUDIO10_DESC_IAD(_firstitf, _nitfs, _stridx) \
    8, TUSB_DESC_INTERFACE_ASSOCIATION, _firstitf, _nitfs, TUSB_CLASS_AUDIO, AUDIO_FUNCTION_SUBCLASS_UNDEFINED, AUDIO_FUNC_PROTOCOL_CODE_V1, _stridx

/* Audio Descriptor Length Calculation */
#define CONFIG_AUDIO_LEN ( \
    TUD_AUDIO10_DESC_IAD_LEN + \
    TUD_AUDIO10_DESC_STD_AC_LEN + \
    TUD_AUDIO10_DESC_CS_AC_LEN(1) + \
    TUD_AUDIO10_DESC_INPUT_TERM_LEN + \
    TUD_AUDIO10_DESC_OUTPUT_TERM_LEN + \
    TUD_AUDIO10_DESC_FEATURE_UNIT_LEN(2) + \
    TUD_AUDIO10_DESC_STD_AS_LEN + \
    TUD_AUDIO10_DESC_STD_AS_LEN + \
    TUD_AUDIO10_DESC_CS_AS_INT_LEN + \
    TUD_AUDIO10_DESC_TYPE_I_FORMAT_LEN(2) + \
    TUD_AUDIO10_DESC_STD_AS_ISO_EP_LEN + \
    TUD_AUDIO10_DESC_CS_AS_ISO_EP_LEN + \
    TUD_AUDIO10_DESC_STD_AS_ISO_SYNC_EP_LEN \
)

#define CONFIG_TOTAL_LEN (TUD_CONFIG_DESC_LEN + CONFIG_AUDIO_LEN + TUD_HID_INOUT_DESC_LEN)

static const uint8_t s_config_desc[] = {
    /* Configuration Descriptor: 1 config, 3 interfaces, bus powered, 100mA */
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, CONFIG_TOTAL_LEN, 0x00, 100),

    /* Interface Association Descriptor (IAD) for Audio Class (AC + AS) */
    TUD_AUDIO10_DESC_IAD(ITF_NUM_AUDIO_CONTROL, 2, STRID_AUDIO_INTERFACE),

    /* Standard AC Interface Descriptor (Interface 0, 0 EPs) */
    TUD_AUDIO10_DESC_STD_AC(ITF_NUM_AUDIO_CONTROL, 0x00, STRID_AUDIO_INTERFACE),

    /* Class-Specific AC Interface Header Descriptor (1 streaming interface) */
    TUD_AUDIO10_DESC_CS_AC(0x0100, (TUD_AUDIO10_DESC_INPUT_TERM_LEN + TUD_AUDIO10_DESC_OUTPUT_TERM_LEN + TUD_AUDIO10_DESC_FEATURE_UNIT_LEN(2)), ITF_NUM_AUDIO_STREAMING),

    /* Input Terminal Descriptor (Terminal 1, USB Streaming, 2-ch stereo) */
    TUD_AUDIO10_DESC_INPUT_TERM(UAC1_ENTITY_INPUT_TERMINAL, AUDIO_TERM_TYPE_USB_STREAMING, 0x00, 0x02, AUDIO10_CHANNEL_CONFIG_LEFT_FRONT | AUDIO10_CHANNEL_CONFIG_RIGHT_FRONT, 0x00, 0x00),

    /* Output Terminal Descriptor (Terminal 3, Generic Speaker / DAC, Source FU 2) */
    TUD_AUDIO10_DESC_OUTPUT_TERM(UAC1_ENTITY_OUTPUT_TERMINAL, AUDIO_TERM_TYPE_OUT_GENERIC_SPEAKER, 0x00, UAC1_ENTITY_FEATURE_UNIT, 0x00),

    /* Feature Unit Descriptor (Unit 2, Source IT 1, Mute + Volume on Master, Ch1, Ch2) */
    TUD_AUDIO10_DESC_FEATURE_UNIT(UAC1_ENTITY_FEATURE_UNIT, UAC1_ENTITY_INPUT_TERMINAL, 0x00, \
        (AUDIO10_FU_CONTROL_BM_MUTE | AUDIO10_FU_CONTROL_BM_VOLUME), \
        (AUDIO10_FU_CONTROL_BM_MUTE | AUDIO10_FU_CONTROL_BM_VOLUME), \
        (AUDIO10_FU_CONTROL_BM_MUTE | AUDIO10_FU_CONTROL_BM_VOLUME)),

    /* Standard AS Interface (Interface 1, Alt 0, 0 EPs - zero bandwidth idle) */
    TUD_AUDIO10_DESC_STD_AS_INT(ITF_NUM_AUDIO_STREAMING, 0x00, 0x00, 0x00),

    /* Standard AS Interface (Interface 1, Alt 1, 2 EPs: EP 0x01 OUT + EP 0x81 IN Feedback) */
    TUD_AUDIO10_DESC_STD_AS_INT(ITF_NUM_AUDIO_STREAMING, 0x01, 0x02, 0x00),

    /* Class-Specific AS Interface Header (link to Terminal 1, 1 frame delay, PCM format) */
    TUD_AUDIO10_DESC_CS_AS_INT(UAC1_ENTITY_INPUT_TERMINAL, 0x01, AUDIO10_DATA_FORMAT_TYPE_I_PCM),

    /* Type I Format Type Descriptor (2 channels, 3 bytes/sample, 24 bits, 44.1/48 kHz) */
    TUD_AUDIO10_DESC_TYPE_I_FORMAT(0x02, 3, 24, 44100, 48000),

    /* Standard AS Isochronous Audio Data Endpoint (EP 0x01 OUT, Asynchronous, 294 B max, 1 ms, synch EP 0x81) */
    TUD_AUDIO10_DESC_STD_AS_ISO_EP(EPNUM_AUDIO_OUT, (uint8_t)(TUSB_XFER_ISOCHRONOUS | TUSB_ISO_EP_ATT_ASYNCHRONOUS | TUSB_ISO_EP_ATT_DATA), 294, 0x01, EPNUM_AUDIO_FB),

    /* Class-Specific AS Isochronous Audio Data Endpoint (sampling freq control enabled) */
    TUD_AUDIO10_DESC_CS_AS_ISO_EP(AUDIO10_CS_AS_ISO_DATA_EP_ATT_SAMPLING_FRQ, AUDIO10_CS_AS_ISO_DATA_EP_LOCK_DELAY_UNIT_UNDEFINED, 0x0000),

    /* Standard AS Isochronous Synch/Feedback Endpoint (EP 0x81 IN, 3-byte 10.14, bInterval=1, bRefresh=3 -> 8 ms) */
    TUD_AUDIO10_DESC_STD_AS_ISO_SYNC_EP(EPNUM_AUDIO_FB, 0x03),

    /* HID Interface Descriptor (Interface 2, String 5, EP 0x02 OUT, EP 0x82 IN, 64-byte raw reports, bInterval=4 ms) */
    TUD_HID_INOUT_DESCRIPTOR(ITF_NUM_HID, STRID_HID_INTERFACE, HID_ITF_PROTOCOL_NONE, sizeof(s_hid_report_desc), EPNUM_HID_OUT, EPNUM_HID_IN, WEBHID_REPORT_SIZE, 4)
};

TU_VERIFY_STATIC(sizeof(s_config_desc) == CONFIG_TOTAL_LEN, "s_config_desc size mismatch");

/* Invoked when received GET HID REPORT DESCRIPTOR */
uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return s_hid_report_desc;
}

const tusb_desc_device_t *usb_desc_get_device(void)
{
    return &s_device_desc;
}

const char **usb_desc_get_strings(size_t *out_count)
{
    if (out_count) {
        *out_count = sizeof(s_string_desc) / sizeof(s_string_desc[0]);
    }
    return s_string_desc;
}

const uint8_t *usb_desc_get_config(void)
{
    return s_config_desc;
}
