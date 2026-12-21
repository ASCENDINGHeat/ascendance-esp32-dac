/*
 * ESP32-S3 USB Composite UAC 1.0 Control & TinyUSB Lifecycle
 *
 * USB descriptors live in main/usb/usb_descriptors.c.
 * Lock-free SPSC ring buffer & IRAM 10.14 feedback ISR live in main/usb/usb_uac_spsc.c.
 * 64-byte WebHID protocol router lives in main/usb/usb_hid.c & usb_hid_reports.c.
 */

#include "usb_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "class/audio/audio_device.h"

#include "dsp_peq.h"
#include "audio_i2s.h"
#include "ui_oled.h"
#include "hal_led.h"
#include "board_pins.h"

#define TAG "WEBHID_PEQ"

/* Atomic cross-core USB state flags (written on Core 0, read on Core 1) */
static _Atomic bool s_is_mounted = false;
static _Atomic bool s_is_streaming = false;
static _Atomic bool s_is_suspended = false;
static esp_pm_lock_handle_t s_pm_lock = NULL;
static bool s_pm_lock_acquired = false;

/* Audio Control States */
static portMUX_TYPE s_uac_rate_lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t s_audio_mute[3] = {0, 0, 0};        /* [0]=master, [1]=L, [2]=R */
static int16_t s_audio_volume[3] = {0, 0, 0};      /* 1/256 dB units (0 = 0 dB) */
DRAM_ATTR _Atomic uint32_t g_usb_audio_sample_rate = 48000;
static uint32_t s_pending_sample_rate = 48000;
static bool s_sample_rate_pending = false;

/* =============================================================================
 * TinyUSB Event & Bus Power Callbacks
 * ============================================================================= */

static void tinyusb_event_callback(tinyusb_event_t *event, void *arg)
{
    (void)arg;
    switch (event->id) {
    case TINYUSB_EVENT_ATTACHED:
        atomic_store_explicit(&s_is_mounted, true, memory_order_release);
        atomic_store_explicit(&s_is_suspended, false, memory_order_release);
        webhid_update_async_feedback(true);
        ESP_LOGI(TAG, "USB Host attached and configured (Async UAC 1.0 DAC + WebHID).");
        oled_display_show_eq_overlay("USB Connected");
        break;
    case TINYUSB_EVENT_DETACHED:
        atomic_store_explicit(&s_is_mounted, false, memory_order_release);
        atomic_store_explicit(&s_is_streaming, false, memory_order_release);
        atomic_store_explicit(&s_is_suspended, false, memory_order_release);
        audio_spsc_request_flush();
        if (s_pm_lock && !s_pm_lock_acquired) {
            esp_pm_lock_acquire(s_pm_lock);
            s_pm_lock_acquired = true;
        }
        ESP_LOGI(TAG, "USB Host detached.");
        break;
    default:
        break;
    }
}

void tud_suspend_cb(bool remote_wakeup_en)
{
    (void)remote_wakeup_en;
    atomic_store_explicit(&s_is_suspended, true, memory_order_release);
    atomic_store_explicit(&s_is_streaming, false, memory_order_release);
    audio_spsc_request_flush();
    audio_pipeline_set_mute_reason(AUDIO_MUTE_USB_SUSPEND, true);
    oled_display_sleep();
    led_indicator_set_volume(0, true);
    if (s_pm_lock && s_pm_lock_acquired) {
        esp_pm_lock_release(s_pm_lock);
        s_pm_lock_acquired = false;
    }
    ESP_LOGI(TAG, "USB Bus Suspended: DAC muted, OLED asleep, CPU frequency unlocked.");
}

void tud_resume_cb(void)
{
    if (s_pm_lock && !s_pm_lock_acquired) {
        esp_pm_lock_acquire(s_pm_lock);
        s_pm_lock_acquired = true;
    }
    atomic_store_explicit(&s_is_suspended, false, memory_order_release);
    peq_dsp_trigger_wake_ramp();
    oled_display_wake();
    audio_pipeline_set_mute_reason(AUDIO_MUTE_USB_SUSPEND, false);
    led_indicator_set_volume(audio_pipeline_get_volume(), audio_pipeline_is_muted());
    ESP_LOGI(TAG, "USB Bus Resumed: CPU locked max, OLED awake.");
}

/* =============================================================================
 * UAC 1.0 Class-Specific Control Callbacks
 * ============================================================================= */

#if CFG_TUD_AUDIO_ENABLE_EP_OUT && CFG_TUD_AUDIO_ENABLE_FEEDBACK_EP
void tud_audio_feedback_params_cb(uint8_t func_id, uint8_t alt_itf, audio_feedback_params_t *feedback_param)
{
    (void)func_id;
    (void)alt_itf;
    /* Manual feedback computed from our C11 SPSC ring buffer occupancy via tud_audio_fb_set() */
    feedback_param->method = AUDIO_FEEDBACK_METHOD_DISABLED;
    feedback_param->sample_freq = webhid_peq_get_sample_rate();
}
#endif

bool tud_audio_set_itf_cb(uint8_t rhport, tusb_control_request_t const *p_request)
{
    (void)rhport;
    uint8_t const itf = tu_u16_low(p_request->wIndex);
    uint8_t const alt = tu_u16_low(p_request->wValue);
    if (itf == ITF_NUM_AUDIO_STREAMING) {
        bool streaming = (alt != 0);
        atomic_store_explicit(&s_is_streaming, streaming, memory_order_release);
        audio_spsc_request_flush();
        ESP_LOGI(TAG, "UAC 1.0 Audio Streaming: %s (%lu Hz 24-bit Async)",
                 streaming ? "ACTIVE" : "STOPPED",
                 (unsigned long)webhid_peq_get_sample_rate());
        if (streaming) {
            webhid_update_async_feedback(true);
            oled_display_show_eq_overlay("USB DAC Active");
        }
    }
    return true;
}

bool tud_audio_set_itf_close_ep_cb(uint8_t rhport, tusb_control_request_t const *p_request)
{
    (void)rhport;
    uint8_t const itf = tu_u16_low(p_request->wIndex);
    uint8_t const alt = tu_u16_low(p_request->wValue);
    if (itf == ITF_NUM_AUDIO_STREAMING && alt == 0) {
        atomic_store_explicit(&s_is_streaming, false, memory_order_release);
        audio_spsc_request_flush();
    }
    return true;
}

bool tud_audio_get_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request)
{
    uint8_t channelNum = TU_U16_LOW(p_request->wValue);
    uint8_t ctrlSel = TU_U16_HIGH(p_request->wValue);
    uint8_t entityID = TU_U16_HIGH(p_request->wIndex);

    if (channelNum > 2) channelNum = 0;

    if (entityID == UAC1_ENTITY_FEATURE_UNIT) {
        switch (ctrlSel) {
        case AUDIO10_FU_CTRL_MUTE:
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &s_audio_mute[channelNum], 1);

        case AUDIO10_FU_CTRL_VOLUME:
            switch (p_request->bRequest) {
            case AUDIO10_CS_REQ_GET_CUR:
                return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &s_audio_volume[channelNum], sizeof(int16_t));
            case AUDIO10_CS_REQ_GET_MIN: {
                int16_t min_vol = -90 * 256; /* -90 dB */
                return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &min_vol, sizeof(int16_t));
            }
            case AUDIO10_CS_REQ_GET_MAX: {
                int16_t max_vol = 0; /* 0 dB */
                return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &max_vol, sizeof(int16_t));
            }
            case AUDIO10_CS_REQ_GET_RES: {
                int16_t res_vol = 256; /* 1.0 dB */
                return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &res_vol, sizeof(int16_t));
            }
            default:
                return false;
            }
        default:
            return false;
        }
    }
    return false;
}

bool tud_audio_set_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request, uint8_t *pBuff)
{
    (void)rhport;
    uint8_t channelNum = TU_U16_LOW(p_request->wValue);
    uint8_t ctrlSel = TU_U16_HIGH(p_request->wValue);
    uint8_t entityID = TU_U16_HIGH(p_request->wIndex);

    if (channelNum > 2) channelNum = 0;

    if (entityID == UAC1_ENTITY_FEATURE_UNIT) {
        switch (ctrlSel) {
        case AUDIO10_FU_CTRL_MUTE:
            if (p_request->bRequest == AUDIO10_CS_REQ_SET_CUR && p_request->wLength == 1) {
                s_audio_mute[channelNum] = pBuff[0];
                ESP_LOGI(TAG, "UAC1 Set Mute: ch %u -> %u", channelNum, pBuff[0]);
                if (channelNum == 0) {
                    audio_pipeline_set_mute_reason(AUDIO_MUTE_HOST, pBuff[0] != 0);
                }
                return true;
            }
            return false;

        case AUDIO10_FU_CTRL_VOLUME:
            if (p_request->bRequest == AUDIO10_CS_REQ_SET_CUR && p_request->wLength == 2) {
                s_audio_volume[channelNum] = (int16_t)tu_unaligned_read16(pBuff);
                if (channelNum == 0) {
                    int vol_db = s_audio_volume[channelNum] / 256;
                    int pct;
                    if (vol_db <= -80) {
                        pct = 0;
                    } else {
                        pct = (int)roundf(100.0f * powf(10.0f, (float)vol_db / 40.0f));
                        if (pct < 0) pct = 0;
                        if (pct > 100) pct = 100;
                    }
                    audio_pipeline_set_volume(pct);
                }
                return true;
            }
            return false;

        default:
            return false;
        }
    }
    return false;
}

bool tud_audio_get_req_ep_cb(uint8_t rhport, tusb_control_request_t const *p_request)
{
    uint8_t ctrlSel = TU_U16_HIGH(p_request->wValue);
    if (ctrlSel == AUDIO10_EP_CTRL_SAMPLING_FREQ) {
        if (p_request->bRequest == AUDIO10_CS_REQ_GET_CUR) {
            uint32_t sr = atomic_load_explicit(&g_usb_audio_sample_rate, memory_order_acquire);
            uint8_t freq[3];
            freq[0] = (uint8_t)(sr & 0xFF);
            freq[1] = (uint8_t)((sr >> 8) & 0xFF);
            freq[2] = (uint8_t)((sr >> 16) & 0xFF);
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, freq, sizeof(freq));
        }
    }
    return false;
}

bool tud_audio_set_req_ep_cb(uint8_t rhport, tusb_control_request_t const *p_request, uint8_t *pBuff)
{
    (void)rhport;
    uint8_t ctrlSel = TU_U16_HIGH(p_request->wValue);
    if (ctrlSel == AUDIO10_EP_CTRL_SAMPLING_FREQ) {
        if (p_request->bRequest == AUDIO10_CS_REQ_SET_CUR && p_request->wLength == 3) {
            uint32_t req_rate = (uint32_t)pBuff[0] | ((uint32_t)pBuff[1] << 8) | ((uint32_t)pBuff[2] << 16);
            if (req_rate != 44100 && req_rate != 48000) {
                ESP_LOGW(TAG, "UAC1 Rejected unsupported sample rate: %lu Hz", (unsigned long)req_rate);
                return false;
            }
            bool changed = false;
            taskENTER_CRITICAL(&s_uac_rate_lock);
            if (req_rate != atomic_load_explicit(&g_usb_audio_sample_rate, memory_order_relaxed)) {
                atomic_store_explicit(&g_usb_audio_sample_rate, req_rate, memory_order_release);
                s_pending_sample_rate = req_rate;
                s_sample_rate_pending = true;
                changed = true;
            }
            taskEXIT_CRITICAL(&s_uac_rate_lock);
            if (changed) {
                audio_spsc_request_flush();
            }
            /* Always prime nominal 10.14 feedback even if rate unchanged (hosts often send SET_CUR right before Alt 1) */
            webhid_update_async_feedback(true);
            ESP_LOGI(TAG, "UAC1 Host Set Sample Rate: %lu Hz (24-bit Async)", (unsigned long)req_rate);
            return true;
        }
    }
    return false;
}

/* =============================================================================
 * Public Initialization & Cross-Core State Accessors
 * ============================================================================= */

esp_err_t webhid_peq_init(void)
{
    ESP_LOGI(TAG, "Initializing TinyUSB Async UAC 1.0 (24-bit 44.1/48 kHz) + WebHID on GPIO %d/%d...",
             BOARD_USB_DM_PIN, BOARD_USB_DP_PIN);

#ifdef CONFIG_PM_ENABLE
    esp_pm_config_t pm_cfg = {
        .max_freq_mhz = 240,
        .min_freq_mhz = 80,
        .light_sleep_enable = false
    };
    esp_err_t pm_ret = esp_pm_configure(&pm_cfg);
    if (pm_ret == ESP_OK) {
        if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "dac_dsp_max", &s_pm_lock) == ESP_OK && s_pm_lock) {
            esp_pm_lock_acquire(s_pm_lock);
            s_pm_lock_acquired = true;
        }
    } else {
        ESP_LOGW(TAG, "esp_pm_configure warning: %s", esp_err_to_name(pm_ret));
    }
#endif

    size_t str_count = 0;
    const tusb_desc_device_t *dev_desc = usb_desc_get_device();
    const char **str_desc = usb_desc_get_strings(&str_count);

    tinyusb_config_t const tusb_cfg = {
        .port = TINYUSB_PORT_FULL_SPEED_0,
        .phy = {
            .skip_setup = false,
            .self_powered = false,
            .vbus_monitor_io = -1,
        },
        .task = {
            .size = 6144,
            .priority = 5,
            .xCoreID = 0, /* Pinned strictly to Core 0 (Golden Rule 1: DSP on Core 1, USB on Core 0) */
        },
        .descriptor = {
            .device = dev_desc,
            .qualifier = NULL,
            .string = str_desc,
            .string_count = str_count,
            .full_speed_config = usb_desc_get_config(),
            .high_speed_config = NULL,
        },
        .pm_lock_enable = false,
        .event_cb = tinyusb_event_callback,
        .event_arg = NULL,
    };

    esp_err_t ret = tinyusb_driver_install(&tusb_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb_driver_install failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGI(TAG, "TinyUSB Async UAC 1.0 + WebHID initialized (VID: 0x%04X, PID: 0x%04X).",
             dev_desc->idVendor, dev_desc->idProduct);
    return ESP_OK;
}

bool webhid_peq_is_mounted(void)
{
    return atomic_load_explicit(&s_is_mounted, memory_order_acquire);
}

bool webhid_peq_is_suspended(void)
{
    return atomic_load_explicit(&s_is_suspended, memory_order_acquire);
}

bool webhid_peq_is_streaming(void)
{
    return atomic_load_explicit(&s_is_streaming, memory_order_acquire);
}

bool webhid_peq_consume_pending_sample_rate(uint32_t *out_sample_rate)
{
    bool pending = false;
    uint32_t rate = 48000;
    taskENTER_CRITICAL(&s_uac_rate_lock);
    if (s_sample_rate_pending) {
        pending = true;
        rate = s_pending_sample_rate;
        s_sample_rate_pending = false;
    }
    taskEXIT_CRITICAL(&s_uac_rate_lock);
    if (pending && out_sample_rate) {
        *out_sample_rate = rate;
    }
    return pending;
}

uint32_t webhid_peq_get_sample_rate(void)
{
    return atomic_load_explicit(&g_usb_audio_sample_rate, memory_order_acquire);
}
