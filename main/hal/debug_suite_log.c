/*
 * Project ASCENDANCE — Debug Suite Log Ring Buffer & DSP Snapshot (ESP32-S3)
 */

#include "debug_suite_internal.h"

#ifdef CONFIG_ASCENDANCE_DEBUG_SUITE

#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "tusb.h"
#include "dsp_peq.h"

static const char *TAG = "DEBUG_SUITE";

/* =============================================================================
 * Lock-Free / Spinlock Static Log Ring Buffer (4 KB BSS, Zero Heap)
 * ============================================================================= */
#define DEBUG_LOG_RING_SIZE 4096U
#define DEBUG_LOG_MASK      (DEBUG_LOG_RING_SIZE - 1U)

static portMUX_TYPE   s_log_lock = portMUX_INITIALIZER_UNLOCKED;
static uint8_t        s_log_ring[DEBUG_LOG_RING_SIZE];
static uint32_t       s_log_head     = 0;
static uint32_t       s_log_tail     = 0;
static uint32_t       s_log_dropped  = 0;
static vprintf_like_t s_orig_vprintf = NULL;
static _Atomic uint8_t s_log_seq     = 0;

/* Keep 320 B formatting buffer off ISR and Core 1 early-return frames */
__attribute__((noinline))
static void debug_log_push_formatted(const char *fmt, va_list args)
{
    char fmt_buf[320];
    int len = vsnprintf(fmt_buf, sizeof(fmt_buf), fmt, args);
    if (len <= 0) {
        return;
    }
    if (len >= (int)sizeof(fmt_buf)) {
        len = (int)sizeof(fmt_buf) - 1;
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
        s_log_ring[s_log_head & DEBUG_LOG_MASK] = (uint8_t)fmt_buf[i];
        s_log_head++;
    }
    taskEXIT_CRITICAL(&s_log_lock);
}

static int debug_log_vprintf_hook(const char *fmt, va_list args)
{
    int ret = 0;
    if (s_orig_vprintf) {
        va_list copy;
        va_copy(copy, args);
        ret = s_orig_vprintf(fmt, copy);
        va_end(copy);
    }

    /* Never touch log ring from ISR context or Core 1 real-time audio task */
    if (xPortInIsrContext()) {
        return ret;
    }
    if (g_debug_task_core1_dsp && xTaskGetCurrentTaskHandle() == g_debug_task_core1_dsp) {
        return ret;
    }

    debug_log_push_formatted(fmt, args);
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

void debug_log_init(void)
{
    s_orig_vprintf = esp_log_set_vprintf(debug_log_vprintf_hook);
}

uint32_t debug_log_get_dropped(void)
{
    uint32_t dropped = 0;
    taskENTER_CRITICAL(&s_log_lock);
    dropped = s_log_dropped;
    taskEXIT_CRITICAL(&s_log_lock);
    return dropped;
}

bool debug_log_send_chunk(void)
{
    if (!tud_hid_n_ready(0)) return false;

    uint8_t chunk[55];
    uint8_t dropped_sat = 0;
    size_t n = debug_log_pop_chunk(chunk, sizeof(chunk), &dropped_sat);
    if (n == 0) return false;

    uint8_t raw[WEBHID_REPORT_SIZE];
    memset(raw, 0, sizeof(raw));
    debug_put_u16_le(raw, 0, WEBHID_MAGIC_16);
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

void debug_log_dsp_snapshot(void)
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

#endif /* CONFIG_ASCENDANCE_DEBUG_SUITE */
