#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>

#include "esp_attr.h"
#include "tusb.h"
#include "usb_hid.h"

/* Interface Numbers */
enum {
    ITF_NUM_AUDIO_CONTROL = 0,
    ITF_NUM_AUDIO_STREAMING,
    ITF_NUM_HID,
    ITF_NUM_TOTAL
};

/* Entity IDs for UAC 1.0 */
#define UAC1_ENTITY_INPUT_TERMINAL   0x01
#define UAC1_ENTITY_FEATURE_UNIT     0x02
#define UAC1_ENTITY_OUTPUT_TERMINAL  0x03

/* Shared atomic sample rate (written Core 0 UAC EP SET_CUR, read Core 0 ISR & Core 1) */
extern _Atomic uint32_t g_usb_audio_sample_rate;

/* Composite USB Descriptors (usb_descriptors.c) */
const tusb_desc_device_t *usb_desc_get_device(void);
const char **usb_desc_get_strings(size_t *out_count);
const uint8_t *usb_desc_get_config(void);

/* Lock-free SPSC ring buffer & 10.14 Async feedback (usb_uac_spsc.c) */
void audio_spsc_request_flush(void);
void webhid_update_async_feedback(bool nominal_only);

/* Inbound 64-byte WebHID command router (usb_hid.c) */
void webhid_hid_handle_set_report(const uint8_t *buffer, uint16_t bufsize);
