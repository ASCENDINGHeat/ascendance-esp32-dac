/*
 * Project ASCENDANCE — Opt-In HID Debug Suite Core (Telemetry, Tone Gen & Task)
 *
 * Log ring buffer, vprintf hook, and DSP snapshot live in main/hal/debug_suite_log.c.
 */

#include "debug_suite_internal.h"

#ifdef CONFIG_ASCENDANCE_DEBUG_SUITE

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "soc/rtc_cntl_reg.h"
#include "tusb.h"
#include "audio_i2s.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const char *TAG = "DEBUG_SUITE";

/* =============================================================================
 * RTC_NOINIT Boot / Crash Counter
 * ============================================================================= */
#define DEBUG_RTC_MAGIC 0xA5CE0D86UL

typedef struct {
    uint32_t magic;
    uint16_t boot_count;
    uint16_t reserved;
} debug_rtc_state_t;

static RTC_NOINIT_ATTR debug_rtc_state_t s_rtc_state;
static uint8_t  s_boot_reset_reason = 0;
static bool     s_boot_was_crash    = false;
static uint16_t s_boot_count        = 1;

/* =============================================================================
 * Task Handles & Profiler Atomics (Core 1 -> Core 0 Lock-Free)
 * ============================================================================= */
TaskHandle_t g_debug_task_core1_dsp  = NULL;
static TaskHandle_t s_task_core0_ctrl = NULL;

static _Atomic uint32_t s_dsp_avg_us_q4  = 0;   /* EMA of elapsed_us * 16 */
static _Atomic uint32_t s_dsp_peak_us    = 0;
static _Atomic uint32_t s_dsp_budget_us  = 1000;
static _Atomic uint32_t s_clip_blocks    = 0;
static _Atomic uint32_t s_lim_blocks     = 0;

/* =============================================================================
 * Streaming Control State
 * ============================================================================= */
static _Atomic bool     s_telem_enabled  = false;
static _Atomic uint8_t  s_telem_rate_hz  = 4;
static _Atomic bool     s_telem_oneshot  = false;

static _Atomic bool     s_log_enabled    = false;
static _Atomic bool     s_log_flush_req  = false;
static _Atomic bool     s_log_snap_req   = false;

static _Atomic bool     s_reboot_pending = false;

/* =============================================================================
 * Firmware-Side 24-Bit Test Tone / Log Sweep Generator (Core 1)
 * ============================================================================= */
static _Atomic uint8_t  s_tone_mode       = 0;      /* 0=off, 1=sine, 2=sweep */
static _Atomic uint8_t  s_tone_neg_db     = 12;     /* 3..60 (-3..-60 dBFS) */
static _Atomic uint16_t s_tone_freq_hz    = 1000;   /* 20..20000 Hz */
static _Atomic uint16_t s_tone_sweep_dx10 = 50;     /* 10..300 (1.0..30.0 s) */
static _Atomic uint16_t s_tone_cur_hz     = 1000;   /* Telemetry readback */

static double s_tone_phase     = 0.0;
static double s_sweep_progress = 0.0;

/* =============================================================================
 * 0xFC Probe & Telemetry Senders (Core 0 Only)
 * ============================================================================= */
static bool send_debug_probe_resp(uint8_t trigger_cmd)
{
    if (!tud_hid_n_ready(0)) return false;

    uint8_t raw[WEBHID_REPORT_SIZE];
    memset(raw, 0, sizeof(raw));
    debug_put_u16_le(raw, 0, WEBHID_MAGIC_16);
    raw[2] = trigger_cmd;
    raw[3] = WEBHID_REPORT_SUB_DEBUG;
    raw[4] = DEBUG_SUB_PROBE_RESP;
    raw[5] = DEBUG_SUITE_PROTO_VER;

    uint16_t caps = DEBUG_CAP_PROFILER | DEBUG_CAP_TONE_GEN | DEBUG_CAP_LOG_STREAM | DEBUG_CAP_BOOTLOADER;
    debug_put_u16_le(raw, 6, caps);
    raw[8] = s_boot_reset_reason;

    uint8_t flags = 0;
    if (atomic_load_explicit(&s_telem_enabled, memory_order_relaxed)) flags |= (1U << 0);
    if (atomic_load_explicit(&s_log_enabled, memory_order_relaxed))   flags |= (1U << 1);
    if (atomic_load_explicit(&s_tone_mode, memory_order_relaxed) > 0) flags |= (1U << 2);
    if (s_boot_was_crash)                                             flags |= (1U << 3);
    raw[9] = flags;
    debug_put_u16_le(raw, 10, s_boot_count);

    const esp_app_desc_t *desc = esp_app_get_description();
    if (desc) {
        /* 8-char ASCII firmware version / short identifier */
        size_t vlen = strnlen(desc->version, 8);
        memcpy(&raw[20], desc->version, vlen);
        /* First 4 bytes of ELF SHA-256 formatted as 8 hex chars */
        static const char hex[] = "0123456789abcdef";
        for (int i = 0; i < 4; i++) {
            uint8_t b = desc->app_elf_sha256[i];
            raw[12 + i * 2]     = (uint8_t)hex[(b >> 4) & 0x0F];
            raw[12 + i * 2 + 1] = (uint8_t)hex[b & 0x0F];
        }
    } else {
        memcpy(&raw[12], "dev-dbg ", 8);
        memcpy(&raw[20], "0.6.0-d ", 8);
    }

    uint32_t uptime_sec = (uint32_t)(esp_timer_get_time() / 1000000LL);
    debug_put_u32_le(raw, 28, uptime_sec);

    return tud_hid_n_report(0, 0, raw, sizeof(raw));
}

static bool send_debug_telemetry(void)
{
    if (!tud_hid_n_ready(0)) return false;

    uint32_t avg_us    = atomic_load_explicit(&s_dsp_avg_us_q4, memory_order_relaxed) >> 4;
    uint32_t peak_us   = atomic_load_explicit(&s_dsp_peak_us, memory_order_relaxed);
    uint32_t budget_us = atomic_load_explicit(&s_dsp_budget_us, memory_order_relaxed);
    if (budget_us == 0) budget_us = 1000;

    uint32_t cpu_x10 = (avg_us * 1000U) / budget_us;
    if (cpu_x10 > 1000U) cpu_x10 = 1000U;

    uint32_t underruns = 0;
    audio_pipeline_get_dma_sync(NULL, NULL, &underruns);

    uint32_t clips    = atomic_load_explicit(&s_clip_blocks, memory_order_relaxed);
    uint32_t lims     = atomic_load_explicit(&s_lim_blocks, memory_order_relaxed);
    uint32_t free_ram = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);

    uint16_t hwm_c1 = 0;
    uint16_t hwm_c0 = 0;
    if (g_debug_task_core1_dsp) {
        UBaseType_t w = uxTaskGetStackHighWaterMark(g_debug_task_core1_dsp);
        hwm_c1 = (w * sizeof(StackType_t) > 65535U) ? 65535U : (uint16_t)(w * sizeof(StackType_t));
    }
    if (s_task_core0_ctrl) {
        UBaseType_t w = uxTaskGetStackHighWaterMark(s_task_core0_ctrl);
        hwm_c0 = (w * sizeof(StackType_t) > 65535U) ? 65535U : (uint16_t)(w * sizeof(StackType_t));
    }

    uint32_t sr_hz = webhid_peq_get_sample_rate();
    if (sr_hz == 0) sr_hz = 48000U;

    uint32_t dropped = debug_log_get_dropped();

    uint8_t raw[WEBHID_REPORT_SIZE];
    memset(raw, 0, sizeof(raw));
    debug_put_u16_le(raw, 0, WEBHID_MAGIC_16);
    raw[2] = WEBHID_CMD_DEBUG_TELEMETRY;
    raw[3] = WEBHID_REPORT_SUB_DEBUG;
    raw[4] = DEBUG_SUB_TELEMETRY;
    raw[5] = DEBUG_SUITE_PROTO_VER;

    debug_put_u16_le(raw, 6,  (uint16_t)cpu_x10);
    debug_put_u16_le(raw, 8,  (avg_us > 65535U) ? 65535U : (uint16_t)avg_us);
    debug_put_u16_le(raw, 10, (peak_us > 65535U) ? 65535U : (uint16_t)peak_us);
    debug_put_u16_le(raw, 12, (budget_us > 65535U) ? 65535U : (uint16_t)budget_us);
    debug_put_u32_le(raw, 14, underruns);
    debug_put_u32_le(raw, 18, clips);
    debug_put_u32_le(raw, 22, lims);
    debug_put_u32_le(raw, 26, free_ram);
    debug_put_u16_le(raw, 30, hwm_c1);
    debug_put_u16_le(raw, 32, hwm_c0);
    debug_put_u32_le(raw, 34, sr_hz);
    raw[38] = atomic_load_explicit(&s_tone_mode, memory_order_relaxed);
    raw[39] = (dropped > 255U) ? 255U : (uint8_t)dropped;
    debug_put_u16_le(raw, 40, atomic_load_explicit(&s_tone_cur_hz, memory_order_relaxed));

    return tud_hid_n_report(0, 0, raw, sizeof(raw));
}

/* =============================================================================
 * Core 0 Background Debug HID Task
 * ============================================================================= */
static void debug_hid_task(void *arg)
{
    (void)arg;
    int64_t last_telem_us = 0;

    while (1) {
        if (atomic_load_explicit(&s_reboot_pending, memory_order_acquire)) {
            ESP_LOGW(TAG, "Rebooting to USB-Serial/JTAG Download Mode...");
            audio_pipeline_set_mute_reason(AUDIO_MUTE_RECLOCK, true);
            vTaskDelay(pdMS_TO_TICKS(25));
            REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT);
            esp_restart();
        }

        if (!webhid_peq_is_mounted()) {
            /* Auto-stop tone & streams on USB disconnect for ear safety */
            if (atomic_load_explicit(&s_tone_mode, memory_order_relaxed) != 0) {
                atomic_store_explicit(&s_tone_mode, 0, memory_order_release);
            }
            atomic_store_explicit(&s_telem_enabled, false, memory_order_relaxed);
            atomic_store_explicit(&s_log_enabled, false, memory_order_relaxed);
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        int64_t now_us = esp_timer_get_time();
        bool do_oneshot = atomic_exchange_explicit(&s_telem_oneshot, false, memory_order_acq_rel);
        if (do_oneshot) {
            (void)send_debug_telemetry();
            last_telem_us = now_us;
        } else if (atomic_load_explicit(&s_telem_enabled, memory_order_relaxed)) {
            uint8_t rate = atomic_load_explicit(&s_telem_rate_hz, memory_order_relaxed);
            if (rate < 1U) rate = 1U;
            if (rate > 10U) rate = 10U;
            int64_t period_us = 1000000LL / (int64_t)rate;
            if ((now_us - last_telem_us) >= period_us) {
                if (send_debug_telemetry()) {
                    last_telem_us = now_us;
                }
            }
        }

        if (atomic_exchange_explicit(&s_log_snap_req, false, memory_order_acq_rel)) {
            debug_log_dsp_snapshot();
        }

        bool do_flush = atomic_exchange_explicit(&s_log_flush_req, false, memory_order_acq_rel);
        if (do_flush || atomic_load_explicit(&s_log_enabled, memory_order_relaxed)) {
            /* Drain up to 2 chunks per 20 ms tick without starving control reports */
            for (int i = 0; i < 2; i++) {
                if (!debug_log_send_chunk()) break;
                vTaskDelay(pdMS_TO_TICKS(2));
            }
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* =============================================================================
 * Public API
 * ============================================================================= */
void debug_suite_init(void)
{
    esp_reset_reason_t reason = esp_reset_reason();
    s_boot_reset_reason = (uint8_t)reason;
    s_boot_was_crash = (reason == ESP_RST_PANIC ||
                        reason == ESP_RST_INT_WDT ||
                        reason == ESP_RST_TASK_WDT ||
                        reason == ESP_RST_WDT ||
                        reason == ESP_RST_BROWNOUT);

    if (s_rtc_state.magic == DEBUG_RTC_MAGIC) {
        s_rtc_state.boot_count++;
    } else {
        s_rtc_state.magic = DEBUG_RTC_MAGIC;
        s_rtc_state.boot_count = 1;
        s_rtc_state.reserved = 0;
    }
    s_boot_count = s_rtc_state.boot_count;

    debug_log_init();

    xTaskCreatePinnedToCore(debug_hid_task, "debug_hid", 4096, NULL, 2, NULL, 0);
    ESP_LOGI(TAG, "Debug Suite ready (boot=%u, rst=%u, crash=%d)",
             (unsigned)s_boot_count, (unsigned)s_boot_reset_reason, s_boot_was_crash ? 1 : 0);
}

void debug_suite_set_task_handles(TaskHandle_t core1_dsp, TaskHandle_t core0_ctrl)
{
    g_debug_task_core1_dsp = core1_dsp;
    s_task_core0_ctrl      = core0_ctrl;
}

void debug_suite_handle_hid_packet(const webhid_peq_packet_t *pkt)
{
    if (!pkt) return;

    switch (pkt->cmd) {
    case WEBHID_CMD_DEBUG_PROBE:
        (void)send_debug_probe_resp(WEBHID_CMD_DEBUG_PROBE);
        break;

    case WEBHID_CMD_DEBUG_TELEMETRY: {
        uint8_t mode = pkt->band_idx;
        uint8_t rate = pkt->filter_type;
        bool reset_cnt = (pkt->enabled & 0x01U) != 0U;

        if (reset_cnt) {
            atomic_store_explicit(&s_dsp_peak_us, 0U, memory_order_relaxed);
            atomic_store_explicit(&s_clip_blocks, 0U, memory_order_relaxed);
            atomic_store_explicit(&s_lim_blocks, 0U, memory_order_relaxed);
            audio_pipeline_reset_dma_underruns();
        }
        if (rate == 0U) rate = 4U;
        if (rate > 10U) rate = 10U;
        atomic_store_explicit(&s_telem_rate_hz, rate, memory_order_relaxed);

        if (mode == 2U) {
            atomic_store_explicit(&s_telem_oneshot, true, memory_order_release);
        } else {
            atomic_store_explicit(&s_telem_enabled, mode != 0U, memory_order_release);
            if (mode != 0U) {
                atomic_store_explicit(&s_telem_oneshot, true, memory_order_release);
            }
        }
        break;
    }

    case WEBHID_CMD_DEBUG_TONE: {
        uint8_t mode = pkt->band_idx;
        if (mode > 2U) mode = 0U;
        uint8_t neg_db = pkt->filter_type;
        if (neg_db < 3U) neg_db = 3U;   /* Hard -3 dBFS ear-safety ceiling */
        if (neg_db > 60U) neg_db = 60U;
        uint16_t freq = pkt->freq_hz;
        if (freq < 20U) freq = 20U;
        if (freq > 20000U) freq = 20000U;
        uint16_t sweep_dx10 = (uint16_t)pkt->gain_db_x10;
        if (sweep_dx10 < 10U) sweep_dx10 = 10U;
        if (sweep_dx10 > 300U) sweep_dx10 = 300U;

        atomic_store_explicit(&s_tone_neg_db, neg_db, memory_order_relaxed);
        atomic_store_explicit(&s_tone_freq_hz, freq, memory_order_relaxed);
        atomic_store_explicit(&s_tone_sweep_dx10, sweep_dx10, memory_order_relaxed);
        atomic_store_explicit(&s_tone_mode, mode, memory_order_release);

        ESP_LOGI(TAG, "Test tone: mode=%u, -%u dBFS, %u Hz, sweep=%.1fs",
                 (unsigned)mode, (unsigned)neg_db, (unsigned)freq, (double)sweep_dx10 * 0.1);
        (void)send_debug_probe_resp(WEBHID_CMD_DEBUG_TONE);
        break;
    }

    case WEBHID_CMD_DEBUG_LOG_CTRL: {
        bool en = (pkt->band_idx != 0U);
        bool flush = (pkt->enabled != 0U);
        atomic_store_explicit(&s_log_enabled, en, memory_order_release);
        if (flush) {
            atomic_store_explicit(&s_log_flush_req, true, memory_order_release);
        }
        if (en || flush) {
            atomic_store_explicit(&s_log_snap_req, true, memory_order_release);
        }
        (void)send_debug_probe_resp(WEBHID_CMD_DEBUG_LOG_CTRL);
        break;
    }

    case WEBHID_CMD_DEBUG_BOOTLOADER: {
        uint32_t magic = debug_get_u32_le(pkt->reserved, 0);
        if (pkt->band_idx == 1U && magic == DEBUG_BOOTLOADER_MAGIC) {
            atomic_store_explicit(&s_reboot_pending, true, memory_order_release);
        } else {
            ESP_LOGW(TAG, "Rejected bootloader cmd (bad magic 0x%08lX)", (unsigned long)magic);
        }
        break;
    }

    default:
        break;
    }
}

void debug_suite_record_dsp_block(uint32_t elapsed_us, uint32_t budget_us)
{
    if (budget_us == 0U) {
        return;
    }
    /* Normalize execution time to a fixed 1000 us (1 ms) real-time budget across variable block sizes */
    uint32_t norm_us = (uint32_t)(((uint64_t)elapsed_us * 1000ULL + (uint64_t)(budget_us >> 1)) / (uint64_t)budget_us);
    atomic_store_explicit(&s_dsp_budget_us, 1000U, memory_order_relaxed);

    uint32_t prev_q4 = atomic_load_explicit(&s_dsp_avg_us_q4, memory_order_relaxed);
    uint32_t next_q4 = (prev_q4 == 0U) ? (norm_us << 4)
                                       : (prev_q4 - (prev_q4 >> 4) + norm_us);
    atomic_store_explicit(&s_dsp_avg_us_q4, next_q4, memory_order_relaxed);

    uint32_t peak = atomic_load_explicit(&s_dsp_peak_us, memory_order_relaxed);
    if (norm_us > peak) {
        atomic_store_explicit(&s_dsp_peak_us, norm_us, memory_order_relaxed);
    }
}

void debug_suite_record_clip_lim(bool clipped, bool lim_active)
{
    if (clipped) {
        atomic_fetch_add_explicit(&s_clip_blocks, 1U, memory_order_relaxed);
    }
    if (lim_active) {
        atomic_fetch_add_explicit(&s_lim_blocks, 1U, memory_order_relaxed);
    }
}

bool debug_suite_is_tone_active(void)
{
    return atomic_load_explicit(&s_tone_mode, memory_order_acquire) != 0U;
}

void debug_suite_fill_tone_s24(uint8_t *dst_s24_packed, size_t num_frames, uint32_t sample_rate)
{
    if (!dst_s24_packed || num_frames == 0) return;
    if (sample_rate == 0) sample_rate = 48000U;

    uint8_t mode = atomic_load_explicit(&s_tone_mode, memory_order_acquire);
    uint8_t neg_db = atomic_load_explicit(&s_tone_neg_db, memory_order_relaxed);
    float amp = 8388607.0f * powf(10.0f, -(float)neg_db / 20.0f);
    float sr = (float)sample_rate;
    float cur_hz = (float)atomic_load_explicit(&s_tone_freq_hz, memory_order_relaxed);
    float sweep_sec = (float)atomic_load_explicit(&s_tone_sweep_dx10, memory_order_relaxed) * 0.1f;
    if (sweep_sec < 1.0f) sweep_sec = 1.0f;

    const float f_min = 20.0f;
    const float ln_ratio = 6.90775528f; /* ln(20000 / 20) = ln(1000) */
    const float two_pi = 6.28318531f;
    float phase = (float)s_tone_phase;
    float prog  = (float)s_sweep_progress;
    float prog_step = 1.0f / (sr * sweep_sec);

    for (size_t i = 0; i < num_frames; i++) {
        float f = cur_hz;
        if (mode == 2U) {
            f = f_min * expf(ln_ratio * prog);
            prog += prog_step;
            if (prog >= 1.0f) prog -= 1.0f;
        }
        float s = sinf(phase) * amp;
        phase += (two_pi * f) / sr;
        if (phase >= two_pi) phase -= two_pi;

        int32_t v = (int32_t)s;
        if (v > 8388607) v = 8388607;
        if (v < -8388608) v = -8388608;

        uint8_t b0 = (uint8_t)(v & 0xFF);
        uint8_t b1 = (uint8_t)((v >> 8) & 0xFF);
        uint8_t b2 = (uint8_t)((v >> 16) & 0xFF);

        uint8_t *p = &dst_s24_packed[i * 6];
        p[0] = b0; p[1] = b1; p[2] = b2; /* Left */
        p[3] = b0; p[4] = b1; p[5] = b2; /* Right */
    }

    s_tone_phase = (double)phase;
    s_sweep_progress = (double)prog;

    if (mode == 2U) {
        float f_now = f_min * expf(ln_ratio * prog);
        atomic_store_explicit(&s_tone_cur_hz, (uint16_t)f_now, memory_order_relaxed);
    } else {
        atomic_store_explicit(&s_tone_cur_hz, (uint16_t)cur_hz, memory_order_relaxed);
    }
}

#endif /* CONFIG_ASCENDANCE_DEBUG_SUITE */
