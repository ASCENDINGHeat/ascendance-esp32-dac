/*
 * ESP32-S3 High-Fidelity Audio DSP/DAC System (Schematic 2: DSP+DAC+SCREEN)
 *
 * Subsystems:
 *   - YD-ESP32-S3 (N16R8, 16MB Flash, 8MB Octal PSRAM)
 *   - Texas Instruments GY-PCM5102A 32-bit DAC via Master I2S0:
 *       LCK (WS)   : GPIO 4
 *       DIN (DOUT) : GPIO 5
 *       BCK (BCLK) : GPIO 6
 *       XMST (Mute): GPIO 7 (Active-LOW soft mute)
 *   - Philips TDA1308 Class-AB Headphone Amplifier to 3.5mm Stereo Jack (J3)
 *   - SSD1306 128x64 Monochrome I2C OLED Display (0x3C):
 *       SDA        : GPIO 8
 *       SCL        : GPIO 9
 *   - EC11 Quadrature Rotary Encoder with Push Switch:
 *       Phase A    : GPIO 15 (Hardware PCNT unit with 1000ns glitch filter)
 *       Phase B    : GPIO 16 (Hardware PCNT unit with 1000ns glitch filter)
 *       Push SW    : GPIO 17 (Active-LOW, 10k hardware pull-up)
 *   - Tactile Mode Pushbutton:
 *       SW6 (Mode) : GPIO 18 (Active-LOW, 10k hardware pull-up)
 *   - Dynamic Parametric Equalizer (PEQ) DSP Engine (1 to 10 Bands, RBJ Audio Cookbook)
 *       Presets: Flat, Warm Bass Boost (+4.5dB), Harman OE2018 Target, User Custom
 *       15 ms click-free crossfade, hard float saturation clamping [-32768, 32767]
 *   - Driverless USB WebHID Live Tuner (TinyUSB OTG, 60 FPS, 0 flash wear)
 *   - 4-Phase Zero-Pop Audio Source Arbiter
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "esp_system.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "driver/gpio.h"

#include "audio_i2s.h"
#include "hal_controls.h"
#include "ui_oled.h"
#include "ui_ctrl.h"
#include "dsp_peq.h"
#include "audio_arbiter.h"
#include "usb_hid.h"
#include "board_pins.h"
#include "debug_suite.h"

#define TAG "AUDIO_DAC_DSP"

static QueueHandle_t s_ctrl_queue = NULL;

/******************************************************************************
 * Core 1 Real-Time Audio Synth / Generator Task
 ******************************************************************************/

static uint8_t s_usb_raw_buf[256 * 6]; // 256 stereo 24-bit packed frames (1536 B)
static int16_t s_synth_s16_buf[256 * 2];
static int32_t s_dsp_s32_buf[256 * 2]; // 256 stereo 32-bit MSB-aligned frames (2048 B)

static void audio_dsp_task(void *pvParameters)
{
    (void)pvParameters;
    ESP_LOGI(TAG, "Audio DSP Task started on Core 1 (24-bit / 44.1-48 kHz).");
    const int buffer_pairs = 256;

    float phase = 0.0f;
    float current_freq = 440.0f;
    float sweep_freq = 100.0f;
    float sweep_dir = 1.0f;

    // Chord arpeggio frequencies for Tone Test (A minor arpeggio: A4, C5, E5, A5)
    static const float arpeggio_notes[] = {440.00f, 523.25f, 659.25f, 880.00f};
    int arp_idx = 0;
    int arp_counter = 0;
    bool auto_muted_by_silence = false;
    uint32_t usb_idle_ms = 0;

    while (1) {
        // Safely execute host-requested sample rate switches on Core 1 outside active DMA writes
        uint32_t new_sr = 0;
        if (webhid_peq_consume_pending_sample_rate(&new_sr)) {
            ESP_LOGI(TAG, "Core 1 zero-pop reclocking to %lu Hz", (unsigned long)new_sr);
            auto_muted_by_silence = false;
            usb_idle_ms = 0;
            audio_pipeline_set_stream_active(false);
            audio_pipeline_set_mute_reason(AUDIO_MUTE_SILENCE, false);
            audio_pipeline_set_mute_reason(AUDIO_MUTE_RECLOCK, true);
            vTaskDelay(pdMS_TO_TICKS(16));
            audio_pipeline_set_sample_rate((int)new_sr);
            peq_dsp_set_sample_rate((int)new_sr);
            oled_display_set_sample_rate((int)new_sr);
            vTaskDelay(pdMS_TO_TICKS(16));
            peq_dsp_trigger_wake_ramp();
            audio_pipeline_set_mute_reason(AUDIO_MUTE_RECLOCK, false);
        }

        audio_source_t source = audio_source_arbiter_get_current(NULL);
        float vol_factor = audio_pipeline_get_volume_factor();
        uint16_t am_sec = peq_dsp_get_auto_mute_sec();

        if (source == AUDIO_SOURCE_STANDALONE) {
#ifdef CONFIG_ASCENDANCE_DEBUG_SUITE
            // Opt-in Firmware-side 24-bit Test Tone / Log Sweep injected directly before Core 1 DSP
            if (debug_suite_is_tone_active()) {
                uint32_t cur_sr = webhid_peq_get_sample_rate();
                if (cur_sr == 0) cur_sr = 48000U;
                const uint16_t tone_pairs = 48U;
                debug_suite_fill_tone_s24(s_usb_raw_buf, tone_pairs, cur_sr);
                usb_idle_ms = 0;
                if (auto_muted_by_silence) {
                    auto_muted_by_silence = false;
                    peq_dsp_trigger_wake_ramp();
                    audio_pipeline_set_mute_reason(AUDIO_MUTE_SILENCE, false);
                }
                int64_t t0 = esp_timer_get_time();
                peq_dsp_process_interleaved_s24_to_s32(s_usb_raw_buf, s_dsp_s32_buf, tone_pairs, vol_factor);
                int64_t dt = esp_timer_get_time() - t0;
                uint32_t budget_us = (uint32_t)(((uint64_t)tone_pairs * 1000000ULL) / (uint64_t)cur_sr);
                debug_suite_record_dsp_block((dt > 0) ? (uint32_t)dt : 0U, budget_us);
                audio_pipeline_set_stream_active(true);
                audio_pipeline_write_s32(s_dsp_s32_buf, tone_pairs * 2 * sizeof(int32_t));
                continue;
            }
#endif
            // Standalone / USB DAC Mode: Read 24-bit packed stereo frames (6 bytes/frame)
            uint16_t avail = webhid_peq_audio_available();
            if (avail >= 24) {
                uint16_t to_read = avail > sizeof(s_usb_raw_buf) ? sizeof(s_usb_raw_buf) : avail;
                to_read = (to_read / 6) * 6; // Ensure 24-bit stereo frame alignment (6 bytes/pair)
                if (to_read > 0) {
                    uint16_t n_read = webhid_peq_audio_read(s_usb_raw_buf, to_read);
                    uint16_t pairs = n_read / 6;
                    if (pairs > 0) {
                        usb_idle_ms = 0;
#ifdef CONFIG_ASCENDANCE_DEBUG_SUITE
                        int64_t t0 = esp_timer_get_time();
#endif
                        peq_dsp_process_interleaved_s24_to_s32(s_usb_raw_buf, s_dsp_s32_buf, pairs, vol_factor);
#ifdef CONFIG_ASCENDANCE_DEBUG_SUITE
                        int64_t dt = esp_timer_get_time() - t0;
                        uint32_t cur_sr = webhid_peq_get_sample_rate();
                        if (cur_sr == 0) cur_sr = 48000U;
                        uint32_t budget_us = (uint32_t)(((uint64_t)pairs * 1000000ULL) / (uint64_t)cur_sr);
                        debug_suite_record_dsp_block((dt > 0) ? (uint32_t)dt : 0U, budget_us);
#endif
                        if (am_sec > 0 && peq_dsp_is_signal_silent()) {
                            if (!auto_muted_by_silence && !webhid_peq_is_suspended()) {
                                auto_muted_by_silence = true;
                                audio_pipeline_set_mute_reason(AUDIO_MUTE_SILENCE, true);
                                ESP_LOGI(TAG, "Zero-signal auto-mute engaged (%us silence).", am_sec);
                            }
                        } else if (auto_muted_by_silence) {
                            auto_muted_by_silence = false;
                            peq_dsp_trigger_wake_ramp();
                            audio_pipeline_set_mute_reason(AUDIO_MUTE_SILENCE, false);
                            ESP_LOGI(TAG, "Signal resumed: auto-mute released (1ms wake ramp).");
                        }
                        audio_pipeline_set_stream_active(true);
                        audio_pipeline_write_s32(s_dsp_s32_buf, pairs * 2 * sizeof(int32_t));
                        continue;
                    }
                }
            }

            if (usb_idle_ms >= 10) {
                audio_pipeline_set_stream_active(false);
            }
            if (usb_idle_ms == 100) {
                peq_dsp_clear_vu_metrics();
            }

            if (am_sec > 0 && !webhid_peq_is_suspended()) {
                if (usb_idle_ms < ((uint32_t)am_sec * 1000UL)) {
                    usb_idle_ms++;
                } else if (!auto_muted_by_silence) {
                    auto_muted_by_silence = true;
                    audio_pipeline_set_mute_reason(AUDIO_MUTE_SILENCE, true);
                    ESP_LOGI(TAG, "USB stream idle auto-mute engaged (%us).", am_sec);
                }
            } else {
                if (usb_idle_ms < 1000UL) {
                    usb_idle_ms++;
                }
                if (am_sec == 0 && auto_muted_by_silence) {
                    auto_muted_by_silence = false;
                    peq_dsp_trigger_wake_ramp();
                    audio_pipeline_set_mute_reason(AUDIO_MUTE_SILENCE, false);
                }
            }

            // CONFIG_FREERTOS_HZ=1000 -> 1 ms sleep keeps 44.1/48 kHz / 24-bit SPSC ring buffer responsive
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }

        if (auto_muted_by_silence) {
            auto_muted_by_silence = false;
            peq_dsp_trigger_wake_ramp();
            audio_pipeline_set_mute_reason(AUDIO_MUTE_SILENCE, false);
        }
        usb_idle_ms = 0;

        int sample_rate = audio_pipeline_get_sample_rate();
        if (sample_rate <= 0) sample_rate = 48000;

        // Determine target frequency based on active source mode
        if (source == AUDIO_SOURCE_TONE_TEST) {
            int arp_buffers = (sample_rate / (4 * buffer_pairs));
            if (arp_buffers < 1) arp_buffers = 1;
            arp_counter++;
            if (arp_counter >= arp_buffers) {
                arp_counter = 0;
                arp_idx = (arp_idx + 1) % 4;
            }
            current_freq = arpeggio_notes[arp_idx];
        } else if (source == AUDIO_SOURCE_SWEEP) {
            sweep_freq += sweep_dir * 15.0f;
            if (sweep_freq >= 4000.0f) {
                sweep_freq = 4000.0f;
                sweep_dir = -1.0f;
            } else if (sweep_freq <= 100.0f) {
                sweep_freq = 100.0f;
                sweep_dir = 1.0f;
            }
            current_freq = sweep_freq;
        }

        const float phase_step = (2.0f * (float)M_PI * current_freq) / (float)sample_rate;

        // Synthesize stereo sine frame
        for (int i = 0; i < buffer_pairs; i++) {
            float amp = 10000.0f; // Safe level (~-10 dBFS)
            float val = sinf(phase) * amp;
            int16_t s16 = (int16_t)roundf(val);
            s_synth_s16_buf[2 * i]     = s16; // Left
            s_synth_s16_buf[2 * i + 1] = s16; // Right

            phase += phase_step;
            if (phase >= 2.0f * (float)M_PI) {
                phase -= 2.0f * (float)M_PI;
            }
        }

        // Process synthesized audio through active PEQ + Matrix/Crossfeed into 32-bit I2S frames
        peq_dsp_process_interleaved_s16_to_s32(s_synth_s16_buf, s_dsp_s32_buf, buffer_pairs, vol_factor);
        audio_pipeline_set_stream_active(true);
        audio_pipeline_write_s32(s_dsp_s32_buf, buffer_pairs * 2 * sizeof(int32_t));
    }

    vTaskDelete(NULL);
}

/******************************************************************************
 * Main Application Entry Point
 ******************************************************************************/

void app_main(void)
{
    ESP_LOGI(TAG, "=================================================");
    ESP_LOGI(TAG, "  ESP32-S3 Audio DSP/DAC System (Schematic 2)   ");
    ESP_LOGI(TAG, "  LCK (WS)   : GPIO %d                           ", BOARD_I2S_WS_PIN);
    ESP_LOGI(TAG, "  DIN (DOUT) : GPIO %d                           ", BOARD_I2S_DATA_OUT_PIN);
    ESP_LOGI(TAG, "  BCK        : GPIO %d                           ", BOARD_I2S_BCK_PIN);
    ESP_LOGI(TAG, "  MUTE (XMT) : GPIO %d                           ", BOARD_DAC_MUTE_PIN);
    ESP_LOGI(TAG, "  I2C SDA/SCL: GPIO %d / GPIO %d                 ", BOARD_I2C_SDA_PIN, BOARD_I2C_SCL_PIN);
    ESP_LOGI(TAG, "  ENC A / B  : GPIO %d / GPIO %d                 ", BOARD_ENC_A_PIN, BOARD_ENC_B_PIN);
    ESP_LOGI(TAG, "  ENC SW     : GPIO %d                           ", BOARD_ENC_SW_PIN);
    ESP_LOGI(TAG, "  BTN 1 (◄)  : GPIO %d (Menu / Back)             ", BOARD_BTN_1_PIN);
    ESP_LOGI(TAG, "  BTN 2 (►)  : GPIO %d (Next / Preset)           ", BOARD_BTN_2_PIN);
    ESP_LOGI(TAG, "  USB D-/D+  : GPIO %d / GPIO %d                 ", BOARD_USB_DM_PIN, BOARD_USB_DP_PIN);
    ESP_LOGI(TAG, "  WS2812B LED: GPIO %d (RMT Volume Loudness)     ", BOARD_RGB_LED_PIN);
    ESP_LOGI(TAG, "=================================================");

    // Initialize NVS (required for persistent settings and PEQ custom profiles)
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // Initialize I2S peripheral and PCM5102A hardware soft mute on GPIO 7
    ESP_ERROR_CHECK(audio_pipeline_init(48000));

    // Initialize Parametric Equalizer (PEQ) DSP engine & sync boot volume for loudness
    ESP_ERROR_CHECK(peq_dsp_init(48000));
    peq_dsp_notify_volume_pct(audio_pipeline_get_volume());

    // Initialize Audio Source Arbiter (Default: Standalone DSP DAC mode)
    ESP_ERROR_CHECK(audio_source_arbiter_init(AUDIO_SOURCE_STANDALONE));

#ifdef CONFIG_ASCENDANCE_STARTUP_CHIME
    // Play verification chime on startup (C5 - E5 - G5 - C6) in diagnostic/debug builds
    audio_pipeline_play_startup_chime();
#endif

    // Initialize SSD1306 128x64 OLED Display (auto-probing 0x3C/0x3D) and sync state
    ESP_ERROR_CHECK(oled_display_init());
    ui_ctrl_update_playback_ui();

    // Initialize EC11 Rotary Encoder (PCNT on GPIO 15/16) and Buttons (GPIO 17/18/10)
    ESP_ERROR_CHECK(controls_init(&s_ctrl_queue));
    TaskHandle_t ctrl_task_h = NULL;
    ui_ctrl_start(s_ctrl_queue, &ctrl_task_h);

    // Initialize WebHID live PEQ tuning interface on Native USB OTG (GPIO 19/20) on Core 0
    ESP_ERROR_CHECK(webhid_peq_init());

    // Start Core 1 real-time audio generator & DSP task
    // Stack: 8192 bytes, Priority 10, Core 1
    TaskHandle_t audio_task_h = NULL;
    xTaskCreatePinnedToCore(audio_dsp_task, "audio_dsp_task", 8192, NULL, 10, &audio_task_h, 1);

    // Opt-in HID Debug Suite (compiles to zero-cost no-op in release builds)
    debug_suite_set_task_handles(audio_task_h, ctrl_task_h);
    debug_suite_init();

    ESP_LOGI(TAG, "ESP32-S3 High-Fidelity Audio DSP/DAC ready.");
}
