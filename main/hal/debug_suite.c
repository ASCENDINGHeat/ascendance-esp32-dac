/*
 * Project ASCENDANCE — Opt-In HID Debug Suite Implementation (ESP32-S3)
 */

#include "debug_suite.h"

#ifdef CONFIG_ASCENDANCE_DEBUG_SUITE

#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <math.h>
#include <stdatomic.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include "soc/rtc_cntl_reg.h"
#include "tusb.h"
#include "audio_i2s.h"
#include "dsp_peq.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const char *TAG = "DEBUG_SUITE";

// =============================================================================
// RTC_NOINIT Boot / Crash Counter
// =============================================================================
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

// =============================================================================
// Task Handles & Profiler Atomics (Core 1 -> Core 0 Lock-Free)
// =============================================================================
static TaskHandle_t s_task_core1_dsp  = NULL;
static TaskHandle_t s_task_core0_ctrl = NULL;

static _Atomic uint32_t s_dsp_avg_us_q4  = 0;   // EMA of elapsed_us * 16
static _Atomic uint32_t s_dsp_peak_us    = 0;
static _Atomic uint32_t s_dsp_budget_us  = 1000;
static _Atomic uint32_t s_clip_blocks    = 0;
static _Atomic uint32_t s_lim_blocks     = 0;

// =============================================================================
// Streaming Control State
// =============================================================================
static _Atomic bool     s_telem_enabled  = false;
static _Atomic uint8_t  s_telem_rate_hz  = 4;
static _Atomic bool     s_telem_oneshot  = false;

static _Atomic bool     s_log_enabled    = false;
static _Atomic bool     s_log_flush_req  = false;
static _Atomic bool     s_log_snap_req   = false;
static _Atomic uint8_t  s_log_seq        = 0;

static _Atomic bool     s_reboot_pending = false;

// =============================================================================
// Firmware-Side 24-Bit Test Tone / Log Sweep Generator (Core 1)
// =============================================================================
static _Atomic uint8_t  s_tone_mode       = 0;      // 0=off, 1=sine, 2=sweep
static _Atomic uint8_t  s_tone_neg_db     = 12;     // 3..60 (-3..-60 dBFS)
static _Atomic uint16_t s_tone_freq_hz    = 1000;   // 20..20000 Hz
static _Atomic uint16_t s_tone_sweep_dx10 = 50;     // 10..300 (1.0..30.0 s)
static _Atomic uint16_t s_tone_cur_hz     = 1000;   // Telemetry readback

static double s_tone_phase     = 0.0;
static double s_sweep_progress = 0.0;

// =============================================================================
// Lock-Free / Spinlock Static Log Ring Buffer (4 KB BSS, Zero Heap)
// =============================================================================
#define DEBUG_LOG_RING_SIZE 4096U
#define DEBUG_LOG_MASK      (DEBUG_LOG_RING_SIZE - 1U)

static portMUX_TYPE s_log_lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t      s_log_ring[DEBUG_LOG_RING_SIZE];
static uint32_t     s_log_head    = 0;
static uint32_t     s_log_tail    = 0;
static uint32_t     s_log_dropped = 0;
static vprintf_like_t s_orig_vprintf = NULL;
static char         s_log_fmt_buf[192];

static int debug_log_vprintf_hook(const char *fmt, va_list args)
{
    int ret = 0;
    if (s_orig_vprintf) {
        va_list copy;
        va_copy(copy, args);
        ret = s_orig_vprintf(fmt, copy);
        va_end(copy);
    }

    // Never touch log ring from ISR context or Core 1 real-time audio task
    if (xPortInIsrContext()) {
        return ret;
    }
    if (s_task_core1_dsp && xTaskGetCurrentTaskHandle() == s_task_core1_dsp) {
        return ret;
    }

    int len = vsnprintf(s_log_fmt_buf, sizeof(s_log_fmt_buf), fmt, args);
    if (len <= 0) {
        return ret;
    }
    if (len >= (int)sizeof(s_log_fmt_buf)) {
        len = (int)sizeof(s_log_fmt_buf) - 1;
    }

    taskENTER_CRITICAL(&s_log_lock);
    for (int i = 0; i < len; i++) {
        uint32_t used = s_log_head - s_log_tail;
        if (used >= DEBUG_LOG_RING_SIZE) {
            s_log_tail++;
            if (s_log_dropped < 0xFFFFFFFFUL) {
                s_log_dropped++;
            }
        }
        s_log_ring[s_log_head & DEBUG_LOG_MASK] = (uint8_t)s_log_fmt_buf[i];
        s_log_head++;
    }
    taskEXIT_CRITICAL(&s_log_lock);

    return ret;
}

static size_t debug_log_pop_chunk(uint8_t *dst, size_t max_len, uint8_t *out_dropped_sat)
{
    size_t count = 0;
    uint32_t dropped = 0;
    taskENTER_CRITICAL(&s_log_lock);
    while (count < max_len && s_log_tail != s_log_head) {
        dst[count++] = s_log_ring[s_log_tail & DEBUG_LOG_MASK];
        s_log_tail++;
    }
    dropped = s_log_dropped;
    taskEXIT_CRITICAL(&s_log_lock);
    if (out_dropped_sat) {
        *out_dropped_sat = (dropped > 255U) ? 255U : (uint8_t)dropped;
    }
    return count;
}

// =============================================================================
// Little-Endian Helpers (No Packed-Member Pointer Aliasing)
// =============================================================================
static inline void put_u16_le(uint8_t *buf, size_t off, uint16_t v)
{
    buf[off]     = (uint8_t)(v & 0xFFU);
    buf[off + 1] = (uint8_t)((v >> 8) & 0xFFU);
}

static inline void put_u32_le(uint8_t *buf, size_t off, uint32_t v)
{
    buf[off]     = (uint8_t)(v & 0xFFU);
    buf[off + 1] = (uint8_t)((v >> 8) & 0xFFU);
    buf[off + 2] = (uint8_t)((v >> 16) & 0xFFU);
    buf[off + 3] = (uint8_t)((v >> 24) & 0xFFU);
}

static inline uint32_t get_u32_le(const uint8_t *buf, size_t off)
{
    return (uint32_t)buf[off] |
           ((uint32_t)buf[off + 1] << 8) |
           ((uint32_t)buf[off + 2] << 16) |
           ((uint32_t)buf[off + 3] << 24);
}

// =============================================================================
// 0xFC Packet Builders & Senders (Core 0 Only)
// =============================================================================
static bool send_debug_probe_resp(uint8_t trigger_cmd)
{
    if (!tud_hid_n_ready(0)) return false;

    uint8_t raw[WEBHID_REPORT_SIZE];
    memset(raw, 0, sizeof(raw));
    put_u16_le(raw, 0, WEBHID_MAGIC_16);
    raw[2] = trigger_cmd;
    raw[3] = WEBHID_REPORT_SUB_DEBUG;
    raw[4] = DEBUG_SUB_PROBE_RESP;
    raw[5] = DEBUG_SUITE_PROTO_VER;

    uint16_t caps = DEBUG_CAP_PROFILER | DEBUG_CAP_TONE_GEN | DEBUG_CAP_LOG_STREAM | DEBUG_CAP_BOOTLOADER;
    put_u16_le(raw, 6, caps);
    raw[8] = s_boot_reset_reason;

    uint8_t flags = 0;
    if (atomic_load_explicit(&s_telem_enabled, memory_order_relaxed)) flags |= (1U << 0);
    if (atomic_load_explicit(&s_log_enabled, memory_order_relaxed))   flags |= (1U << 1);
    if (atomic_load_explicit(&s_tone_mode, memory_order_relaxed) > 0) flags |= (1U << 2);
    if (s_boot_was_crash)                                             flags |= (1U << 3);
    raw[9] = flags;
    put_u16_le(raw, 10, s_boot_count);

    const esp_app_desc_t *desc = esp_app_get_description();
    if (desc) {
        // 8-char ASCII firmware version / short identifier
        size_t vlen = strnlen(desc->version, 8);
        memcpy(&raw[20], desc->version, vlen);
        // First 4 bytes of ELF SHA-256 formatted as 8 hex chars
        static const char hex[] = "0123456789abcdef";
        for (int i = 0; i < 4; i++) {
            uint8_t b = desc->app_elf_sha256[i];
            raw[12 + i * 2]     = (uint8_t)hex[(b >> 4) & 0x0F];
            raw[12 + i * 2 + 1] = (uint8_t)hex[b & 0x0F];
        }
    } else {
        memcpy(&raw[12], "dev-dbg ", 8);
        memcpy(&raw[20], "0.5.3-d ", 8);
    }

    uint32_t uptime_sec = (uint32_t)(esp_timer_get_time() / 1000000LL);
    put_u32_le(raw, 28, uptime_sec);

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
    if (s_task_core1_dsp) {
        UBaseType_t w = uxTaskGetStackHighWaterMark(s_task_core1_dsp);
        hwm_c1 = (w * sizeof(StackType_t) > 65535U) ? 65535U : (uint16_t)(w * sizeof(StackType_t));
    }
    if (s_task_core0_ctrl) {
        UBaseType_t w = uxTaskGetStackHighWaterMark(s_task_core0_ctrl);
        hwm_c0 = (w * sizeof(StackType_t) > 65535U) ? 65535U : (uint16_t)(w * sizeof(StackType_t));
    }

    uint32_t sr_hz = webhid_peq_get_sample_rate();
    if (sr_hz == 0) sr_hz = 48000U;

    uint32_t dropped = 0;
    taskENTER_CRITICAL(&s_log_lock);
    dropped = s_log_dropped;
    taskEXIT_CRITICAL(&s_log_lock);

    uint8_t raw[WEBHID_REPORT_SIZE];
    memset(raw, 0, sizeof(raw));
    put_u16_le(raw, 0, WEBHID_MAGIC_16);
    raw[2] = WEBHID_CMD_DEBUG_TELEMETRY;
    raw[3] = WEBHID_REPORT_SUB_DEBUG;
    raw[4] = DEBUG_SUB_TELEMETRY;
    raw[5] = DEBUG_SUITE_PROTO_VER;

    put_u16_le(raw, 6,  (uint16_t)cpu_x10);
    put_u16_le(raw, 8,  (avg_us > 65535U) ? 65535U : (uint16_t)avg_us);
    put_u16_le(raw, 10, (peak_us > 65535U) ? 65535U : (uint16_t)peak_us);
    put_u16_le(raw, 12, (budget_us > 65535U) ? 65535U : (uint16_t)budget_us);
    put_u32_le(raw, 14, underruns);
    put_u32_le(raw, 18, clips);
    put_u32_le(raw, 22, lims);
    put_u32_le(raw, 26, free_ram);
    put_u16_le(raw, 30, hwm_c1);
    put_u16_le(raw, 32, hwm_c0);
    put_u32_le(raw, 34, sr_hz);
    raw[38] = atomic_load_explicit(&s_tone_mode, memory_order_relaxed);
    raw[39] = (dropped > 255U) ? 255U : (uint8_t)dropped;
    put_u16_le(raw, 40, atomic_load_explicit(&s_tone_cur_hz, memory_order_relaxed));

    return tud_hid_n_report(0, 0, raw, sizeof(raw));
}

static bool send_debug_log_chunk(void)
{
    if (!tud_hid_n_ready(0)) return false;

    uint8_t chunk[55];
    uint8_t dropped_sat = 0;
    size_t n = debug_log_pop_chunk(chunk, sizeof(chunk), &dropped_sat);
    if (n == 0) return false;

    uint8_t raw[WEBHID_REPORT_SIZE];
    memset(raw, 0, sizeof(raw));
    put_u16_le(raw, 0, WEBHID_MAGIC_16);
    raw[2] = WEBHID_CMD_DEBUG_LOG_CTRL;
    raw[3] = WEBHID_REPORT_SUB_DEBUG;
    raw[4] = DEBUG_SUB_LOG_CHUNK;
    raw[5] = DEBUG_SUITE_PROTO_VER;
    raw[6] = atomic_fetch_add_explicit(&s_log_seq, 1U, memory_order_relaxed);
    raw[7] = (uint8_t)n;
    raw[8] = dropped_sat;
    memcpy(&raw[9], chunk, n);

    return tud_hid_n_report(0, 0, raw, sizeof(raw));
}

static void debug_log_dsp_snapshot(void)
{
    static peq_profile_t s_prof_l;
    static peq_profile_t s_prof_r;
    static char s_bands_buf[192];

    char slot_name[PEQ_SLOT_NAME_MAX] = {0};
    peq_preset_id_t slot = peq_dsp_get_current_preset(slot_name);
    bool linked = peq_dsp_is_linked_stereo();
    bool bypass = peq_dsp_get_ab_bypass();

    memset(&s_prof_l, 0, sizeof(s_prof_l));
    memset(&s_prof_r, 0, sizeof(s_prof_r));
    (void)peq_dsp_get_profile_ch(slot, PEQ_CH_LEFT, &s_prof_l);
    if (!linked) {
        (void)peq_dsp_get_profile_ch(slot, PEQ_CH_RIGHT, &s_prof_r);
    }

    peq_dynamics_cfg_t dyn;
    peq_harmonics_cfg_t harm;
    peq_dsp_pro_cfg_t pro;
    peq_mixer_config_t mix;
    peq_dsp_get_dynamics_cfg(&dyn);
    peq_dsp_get_harmonics_cfg(&harm);
    peq_dsp_get_pro_cfg(&pro);
    (void)peq_dsp_get_mixer(&mix);

    static const char *k_ft_short[] = { "BYP", "PK", "LS", "HS", "HP", "LP", "NT", "BP" };
    static const char *k_exc_name[] = { "Tube", "Tape", "Air" };

    int pos = 0;
    int sub120_cnt = 0;
    int active_cnt = 0;
    s_bands_buf[0] = '\0';
    int n_l = (s_prof_l.num_bands > PEQ_MAX_BANDS) ? PEQ_MAX_BANDS : (int)s_prof_l.num_bands;
    for (int i = 0; i < n_l; i++) {
        const peq_band_param_t *b = &s_prof_l.bands[i];
        if (!b->enabled || b->type == PEQ_FILTER_BYPASS) continue;
        active_cnt++;
        if (b->freq_hz < 120.0f) sub120_cnt++;
        const char *ft = ((unsigned)b->type < 8U) ? k_ft_short[b->type] : "?";
        int rem = (int)sizeof(s_bands_buf) - pos;
        if (rem > 16) {
            int w = snprintf(&s_bands_buf[pos], (size_t)rem, "%sB%d:%s@%.0fHz%+.1fdB/Q%.2f",
                             (pos > 0) ? " " : "", i + 1, ft,
                             (double)b->freq_hz, (double)b->gain_db, (double)b->q_factor);
            if (w > 0) pos += (w < rem) ? w : (rem - 1);
        }
    }

    const char *exc_str = ((unsigned)harm.exciter_mode < 3U) ? k_exc_name[harm.exciter_mode] : "?";
    if (!linked) {
        int r_active = 0, r_sub120 = 0;
        int n_r = (s_prof_r.num_bands > PEQ_MAX_BANDS) ? PEQ_MAX_BANDS : (int)s_prof_r.num_bands;
        for (int i = 0; i < n_r; i++) {
            const peq_band_param_t *b = &s_prof_r.bands[i];
            if (!b->enabled || b->type == PEQ_FILTER_BYPASS) continue;
            r_active++;
            if (b->freq_hz < 120.0f) r_sub120++;
        }
        ESP_LOGI(TAG, "DSP Snapshot: slot=%d('%s') bypass=%d linked=0 preamp=%.1fdB L=%d(sub120=%d) R=%d(sub120=%d) [%s]",
                 (int)slot, slot_name, bypass ? 1 : 0, (double)s_prof_l.preamp_gain_db,
                 active_cnt, sub120_cnt, r_active, r_sub120, (pos > 0) ? s_bands_buf : "flat");
    } else {
        ESP_LOGI(TAG, "DSP Snapshot: slot=%d('%s') bypass=%d linked=1 preamp=%.1fdB bands=%d(sub120=%d) [%s]",
                 (int)slot, slot_name, bypass ? 1 : 0, (double)s_prof_l.preamp_gain_db,
                 active_cnt, sub120_cnt, (pos > 0) ? s_bands_buf : "flat");
    }
    ESP_LOGI(TAG, "DSP Modules: lim=%d loud=%d autoPre=%d(%.1fdB) fir=%d(%u/%u) bass=%d(%u%%@%uHz) exc=%d(%s,%u%%@%uHz) pro(dith=%d sub=%d dynB=%d/%u%% trim=%u tone=%+.1f/%+.1fdB) mix(m=%d bal=%d w=%u%% cf=%u)",
             dyn.limiter_enabled ? 1 : 0, (int)dyn.loudness_mode,
             dyn.auto_preamp_enabled ? 1 : 0, (double)dyn.auto_preamp_db,
             dyn.fir_enabled ? 1 : 0, (unsigned)dyn.fir_taps_l, (unsigned)dyn.fir_taps_r,
             harm.bass_enabled ? 1 : 0, (unsigned)harm.bass_amount_pct, (unsigned)harm.bass_freq_hz,
             harm.exciter_enabled ? 1 : 0, exc_str, (unsigned)harm.exciter_amount_pct, (unsigned)harm.exciter_freq_hz,
             pro.tpdf_dither_enabled ? 1 : 0, pro.subsonic_filter_enabled ? 1 : 0,
             pro.dynamic_bass_enabled ? 1 : 0, (unsigned)pro.dynamic_bass_amount_pct, (unsigned)pro.output_trim_level,
             (double)pro.tone_bass_db_x10 * 0.1, (double)pro.tone_treble_db_x10 * 0.1,
             (int)mix.mode, (int)mix.balance, (unsigned)mix.width_pct, (unsigned)mix.crossfeed_level);
}

// =============================================================================
// Core 0 Background Debug HID Task
// =============================================================================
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
            // Auto-stop tone & streams on USB disconnect for ear safety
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
            // Drain up to 2 chunks per 20 ms tick without starving control reports
            for (int i = 0; i < 2; i++) {
                if (!send_debug_log_chunk()) break;
                vTaskDelay(pdMS_TO_TICKS(2));
            }
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// =============================================================================
// Public API
// =============================================================================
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

    s_orig_vprintf = esp_log_set_vprintf(debug_log_vprintf_hook);

    xTaskCreatePinnedToCore(debug_hid_task, "debug_hid", 4096, NULL, 2, NULL, 0);
    ESP_LOGI(TAG, "Debug Suite ready (boot=%u, rst=%u, crash=%d)",
             (unsigned)s_boot_count, (unsigned)s_boot_reset_reason, s_boot_was_crash ? 1 : 0);
}

void debug_suite_set_task_handles(TaskHandle_t core1_dsp, TaskHandle_t core0_ctrl)
{
    s_task_core1_dsp  = core1_dsp;
    s_task_core0_ctrl = core0_ctrl;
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
        if (neg_db < 3U) neg_db = 3U;   // Hard -3 dBFS ear-safety ceiling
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
        uint32_t magic = get_u32_le(pkt->reserved, 0);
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
    const float ln_ratio = 6.90775528f; // ln(20000 / 20) = ln(1000)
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
        p[0] = b0; p[1] = b1; p[2] = b2; // Left
        p[3] = b0; p[4] = b1; p[5] = b2; // Right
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
