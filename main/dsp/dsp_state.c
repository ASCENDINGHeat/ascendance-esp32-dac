#include "dsp_internal.h"
#include "audio_i2s.h"

portMUX_TYPE s_peq_lock = portMUX_INITIALIZER_UNLOCKED;
SemaphoreHandle_t s_stage_mutex = NULL;

peq_slot_t s_slots[PEQ_USER_SLOT_COUNT];
bool s_ab_bypass = false;
peq_preset_id_t s_active_preset = PEQ_SLOT_0;
peq_mixer_config_t s_mixer;
int s_sample_rate = 48000;
uint32_t s_state_gen = 0;

/* Studio Dynamics & Power Configuration (protected by s_peq_lock) */
bool                s_limiter_enabled     = true;
peq_loudness_mode_t s_loudness_mode       = PEQ_LOUDNESS_OFF;
int                 s_volume_pct          = 50;
uint8_t             s_oled_view           = 0;
uint16_t            s_auto_mute_sec       = 10;
uint16_t            s_oled_dim_sec        = 60;
bool                s_fir_enabled         = false;
bool                s_auto_preamp_enabled = false;
float               s_auto_preamp_db      = 0.0f;
peq_dsp_pro_cfg_t   s_dsp_pro_cfg;

_Atomic bool        s_tpdf_dither_rt_en   = true;
_Atomic bool        s_subsonic_rt_en      = false;
dc_block_state_t    s_subsonic_dc         = {0};
_Atomic bool        s_dynbass_rt_en       = false;
_Atomic uint8_t     s_dynbass_rt_amt      = 40U;
_Atomic bool        s_ab_bypass_rt        = false;
_Atomic uint8_t     s_output_trim_rt      = 0U;
biquad_state_t      s_dynbass_lpf         = {0};
float               s_dynbass_env         = 0.0f;
float               s_dynbass_gain        = 0.0f;
float               s_dynbass_att_c       = 0.004f;
float               s_dynbass_rel_c       = 0.00017f;
float               s_dynbass_smooth_c    = 0.001f;

/* Psychoacoustic Bass Enhancer & Harmonic Exciter (Pure FPU, zero PSRAM traffic) */
peq_harmonics_cfg_t s_harm_cfg;

/* Uploaded FIR impulse responses in DRAM */
float    s_fir_upload_l[PEQ_FIR_MAX_TAPS_48K];
float    s_fir_upload_r[PEQ_FIR_MAX_TAPS_48K];
uint16_t s_fir_taps_l = 0;
uint16_t s_fir_taps_r = 0;
float    s_fir_stage_buf_l[PEQ_FIR_MAX_TAPS_48K];
float    s_fir_stage_buf_r[PEQ_FIR_MAX_TAPS_48K];
uint16_t s_fir_stage_total_l = 0;
uint16_t s_fir_stage_total_r = 0;
uint16_t s_fir_expected_offset_l = 0;
uint16_t s_fir_expected_offset_r = 0;
bool     s_pending_fir_update = false;
bool     s_pending_fir_coeffs_update = false;

/* Staged pending updates (written on Core 0 under s_peq_lock, consumed by Core 1) */
biquad_state_t s_pending_biquads_l[PEQ_MAX_BANDS];
biquad_state_t s_pending_biquads_r[PEQ_MAX_BANDS];
biquad_state_t s_pending_tone_bq[2];     // [0]=LowShelf 100Hz, [1]=HighShelf 10kHz
biquad_state_t s_pending_loudness_bq[2]; // [0]=LowShelf 80Hz, [1]=HighShelf 10kHz
int            s_pending_num_bands_l = PEQ_DEFAULT_NUM_BANDS;
int            s_pending_num_bands_r = PEQ_DEFAULT_NUM_BANDS;
float          s_pending_preamp_linear = 1.0f;
bool           s_pending_is_flat = true;
bool           s_pending_tone_active = false;
bool           s_pending_loudness_active = false;
bool           s_pending_reset_states = false;
bool           s_pending_update = false;
float          s_pending_crossfade_step = 0.0f;
mixer_rt_t     s_pending_mixer_rt;
bool           s_pending_mixer_update = false;
bool           s_pending_mixer_reset = false;
float          s_pending_mixer_step = 0.0f;
bool           s_pending_limiter_enabled = true;
bool           s_pending_wake_ramp = false;
harm_rt_t      s_harm_pending;
bool           s_harm_pending_update = false;
bool           s_harm_pending_reset_states = false;
float          s_harm_pending_crossfade_step = 0.0f;

/* Core 1 DSP runtime state (owned exclusively by audio_dsp_task after init) */
int            s_active_num_bands_l = PEQ_DEFAULT_NUM_BANDS;
int            s_active_num_bands_r = PEQ_DEFAULT_NUM_BANDS;
int            s_target_num_bands_l = PEQ_DEFAULT_NUM_BANDS;
int            s_target_num_bands_r = PEQ_DEFAULT_NUM_BANDS;

biquad_state_t s_active_biquads_l[PEQ_MAX_BANDS];
biquad_state_t s_active_biquads_r[PEQ_MAX_BANDS];
biquad_state_t s_target_biquads_l[PEQ_MAX_BANDS];
biquad_state_t s_target_biquads_r[PEQ_MAX_BANDS];

biquad_state_t s_active_tone_l[2];
biquad_state_t s_active_tone_r[2];
biquad_state_t s_target_tone_l[2];
biquad_state_t s_target_tone_r[2];
bool           s_active_tone_en = false;
bool           s_target_tone_en = false;

biquad_state_t s_active_loudness_l[2];
biquad_state_t s_active_loudness_r[2];
biquad_state_t s_target_loudness_l[2];
biquad_state_t s_target_loudness_r[2];
bool           s_active_loudness_en = false;
bool           s_target_loudness_en = false;

float          s_active_preamp_linear = 1.0f;
float          s_target_preamp_linear = 1.0f;

bool           s_active_is_flat = true;
bool           s_target_is_flat = true;

bool           s_in_crossfade = false;
float          s_crossfade_progress = 0.0f;
float          s_crossfade_step = 0.0f;

harm_rt_t      s_harm_active;
harm_rt_t      s_harm_target;
bool           s_harm_in_crossfade = false;
float          s_harm_crossfade_progress = 0.0f;
float          s_harm_crossfade_step = 0.0f;

mixer_rt_t       s_mixer_active;
mixer_rt_t       s_mixer_target;
mixer_cf_state_t s_cf_active;
mixer_cf_state_t s_cf_target;
bool             s_mixer_in_crossfade = false;
float            s_mixer_xfade_progress = 0.0f;
float            s_mixer_xfade_step = 0.0f;

/* Core 1 ESP-DSP SIMD FIR runtime buffers (16-byte aligned for PIE SIMD) */
__attribute__((aligned(16))) float s_fir_coeffs_l[PEQ_FIR_MAX_TAPS_48K];
__attribute__((aligned(16))) float s_fir_coeffs_r[PEQ_FIR_MAX_TAPS_48K];
__attribute__((aligned(16))) float s_fir_delay_l[PEQ_FIR_MAX_TAPS_48K + 16];
__attribute__((aligned(16))) float s_fir_delay_r[PEQ_FIR_MAX_TAPS_48K + 16];
fir_f32_t s_fir_rt_l;
fir_f32_t s_fir_rt_r;
bool      s_fir_rt_active_l     = false;
bool      s_fir_rt_active_r     = false;
bool      s_fir_rt_en           = false;
float     s_fir_wet_gain        = 0.0f;
float     s_fir_target_wet_gain = 0.0f;

/* Core 1 Lookahead Limiter runtime state */
float s_la_buf_l[LA_MAX_FRAMES];
float s_la_buf_r[LA_MAX_FRAMES];
int   s_la_pos        = 0;
int   s_la_len        = 72; // 1.5 ms @ 48 kHz
float s_la_gain       = 1.0f;
float s_la_target_g   = 1.0f;
int   s_la_hold_cnt   = 0;
float s_la_att_coeff  = 0.05f;
float s_la_rel_coeff  = 0.0002f;
bool  s_limiter_rt_en = true;
int   s_rt_sr         = 48000;

/* Core 1 Soft Wake Ramp, Per-Sample Volume Smoother & Silence Tracker */
float    s_wake_ramp_gain   = 1.0f;
float    s_wake_ramp_step   = 0.02f;
float    s_vol_smooth       = -1.0f;    // Negative sentinel snaps to initial volume on first block
float    s_vol_smooth_coeff = 0.00208f; // ~10 ms 1-pole time constant @ 48 kHz
uint64_t s_silence_samples  = 0;

/* Lock-free VU & Auto-Mute telemetry (written on Core 1 without spinlocks, read on Core 0) */
_Atomic uint32_t s_vu_peak_u32_l   = 0U;
_Atomic uint32_t s_vu_peak_u32_r   = 0U;
_Atomic uint32_t s_vu_rms_u32_l    = 0U;
_Atomic uint32_t s_vu_rms_u32_r    = 0U;
_Atomic bool     s_vu_lim_active   = false;
_Atomic bool     s_vu_clip_latched = false;
_Atomic uint32_t s_vu_silence_ms   = 0U;
_Atomic uint32_t s_vu_clear_gen    = 0U;

/* Lock-free 1024-sample mono snapshot for Core 0 32-band FFT Spectrum OLED view */
float            s_fft_snap[PEQ_FFT_SIZE];
_Atomic bool     s_fft_snap_req    = false;
_Atomic bool     s_fft_snap_ready  = false;
_Atomic int      s_fft_snap_sr     = 48000;

void configure_limiter_rt_for_sr(int sample_rate)
{
    if (sample_rate <= 0) sample_rate = 48000;
    s_rt_sr = sample_rate;

    int la = (int)lroundf(0.0015f * (float)sample_rate);
    if (la < 16) la = 16;
    if (la > LA_MAX_FRAMES) la = LA_MAX_FRAMES;
    s_la_len = la;
    s_la_pos = 0;
    memset(s_la_buf_l, 0, sizeof(s_la_buf_l));
    memset(s_la_buf_r, 0, sizeof(s_la_buf_r));
    s_la_gain = 1.0f;
    s_la_target_g = 1.0f;
    s_la_hold_cnt = 0;

    s_la_att_coeff = 1.0f - expf(-1.0f / (0.0004f * (float)sample_rate));
    s_la_rel_coeff = 1.0f - expf(-1.0f / (0.1000f * (float)sample_rate));
    s_vol_smooth_coeff = 1.0f - expf(-1.0f / (0.0100f * (float)sample_rate)); // 10 ms zipper-free volume ramp
    s_wake_ramp_step = 1.0f / (0.001f * (float)sample_rate);
    if (s_wake_ramp_step <= 0.0f) s_wake_ramp_step = 0.02f;

    /* 1st-order 18 Hz Subsonic / DC Blocker pole: r = exp(-2*pi*18 / fs) */
    s_subsonic_dc.r = expf(-2.0f * (float)M_PI * 18.0f / (float)sample_rate);
    s_subsonic_dc.x1_l = 0.0f; s_subsonic_dc.y1_l = 0.0f;
    s_subsonic_dc.x1_r = 0.0f; s_subsonic_dc.y1_r = 0.0f;

    /* Dynamic Bass 2nd-order 90 Hz Butterworth LPF + 5ms/120ms envelope follower */
    calc_butterworth_lpf(90.0, (double)sample_rate, &s_dynbass_lpf);
    s_dynbass_lpf.w1_l = 0.0f; s_dynbass_lpf.w2_l = 0.0f;
    s_dynbass_lpf.w1_r = 0.0f; s_dynbass_lpf.w2_r = 0.0f;
    s_dynbass_env = 0.0f;
    s_dynbass_gain = 0.0f;
    s_dynbass_att_c = 1.0f - expf(-1.0f / (0.005f * (float)sample_rate));
    s_dynbass_rel_c = 1.0f - expf(-1.0f / (0.120f * (float)sample_rate));
    s_dynbass_smooth_c = 1.0f - expf(-1.0f / (0.020f * (float)sample_rate));
}

esp_err_t peq_dsp_init(int sample_rate)
{
    if (sample_rate <= 0) sample_rate = 48000;
    if (!s_stage_mutex) {
        s_stage_mutex = xSemaphoreCreateMutex();
    }

    setup_default_slots();
    setup_default_dsp_pro(&s_dsp_pro_cfg);
    load_user_profile_nvs();
    atomic_store_explicit(&s_tpdf_dither_rt_en, s_dsp_pro_cfg.tpdf_dither_enabled, memory_order_release);
    atomic_store_explicit(&s_subsonic_rt_en, s_dsp_pro_cfg.subsonic_filter_enabled, memory_order_release);
    atomic_store_explicit(&s_dynbass_rt_en, s_dsp_pro_cfg.dynamic_bass_enabled, memory_order_release);
    atomic_store_explicit(&s_dynbass_rt_amt, s_dsp_pro_cfg.dynamic_bass_amount_pct, memory_order_release);
    atomic_store_explicit(&s_ab_bypass_rt, false, memory_order_release);
    atomic_store_explicit(&s_output_trim_rt, s_dsp_pro_cfg.output_trim_level & 0x03U, memory_order_release);
    audio_pipeline_set_log_volume_taper(s_dsp_pro_cfg.vol_taper_log_enabled);

    float crossfade_step = 1.0f / (0.015f * (float)sample_rate);
    static biquad_state_t init_bq_l[PEQ_MAX_BANDS];
    static biquad_state_t init_bq_r[PEQ_MAX_BANDS];
    static biquad_state_t init_tone[2];
    static biquad_state_t init_loud[2];
    float init_preamp_l = 1.0f, init_preamp_r = 1.0f;
    int init_nb_l = PEQ_DEFAULT_NUM_BANDS, init_nb_r = PEQ_DEFAULT_NUM_BANDS;
    bool init_flat_l = true, init_flat_r = true, init_tone_en = false, init_loud_en = false;

    peq_profile_t *p_l = &s_slots[s_active_preset].left;
    peq_profile_t *p_r = s_slots[s_active_preset].linked_stereo ? p_l : &s_slots[s_active_preset].right;

    apply_profile_to_biquads(p_l, (float)sample_rate, false,
                             init_bq_l, &init_preamp_l, &init_nb_l, &init_flat_l);
    apply_profile_to_biquads(p_r, (float)sample_rate, false,
                             init_bq_r, &init_preamp_r, &init_nb_r, &init_flat_r);
    compute_tone_biquads(s_dsp_pro_cfg.tone_bass_db_x10, s_dsp_pro_cfg.tone_treble_db_x10,
                         (float)sample_rate, false, init_tone, &init_tone_en);
    compute_loudness_biquads(s_loudness_mode, s_volume_pct, (float)sample_rate, false,
                             init_loud, &init_loud_en);

    float init_auto_db = 0.0f;
    if (s_auto_preamp_enabled) {
        init_auto_db = compute_auto_preamp_db(init_bq_l, init_nb_l, init_bq_r, init_nb_r,
                                              init_tone, init_tone_en,
                                              init_loud, init_loud_en,
                                              &s_harm_cfg, &s_dsp_pro_cfg, false, (float)sample_rate);
        float auto_lin = powf(10.0f, init_auto_db / 20.0f);
        if (isfinite(auto_lin) && auto_lin < init_preamp_l) {
            init_preamp_l = auto_lin;
            if (init_auto_db < -1e-4f) {
                init_flat_l = false;
            }
        }
    }

    mixer_rt_t init_mixer;
    compute_mixer_rt(&s_mixer, (float)sample_rate, &init_mixer);

    harm_rt_t init_harm;
    compute_harm_rt(&s_harm_cfg, sample_rate, false, &init_harm);

    configure_limiter_rt_for_sr(sample_rate);
    memcpy(s_fir_coeffs_l, s_fir_upload_l, sizeof(s_fir_coeffs_l));
    memcpy(s_fir_coeffs_r, s_fir_upload_r, sizeof(s_fir_coeffs_r));
    rebuild_fir_rt_from_coeffs(sample_rate, s_fir_taps_l, s_fir_taps_r);
    s_fir_rt_en = s_fir_enabled;
    float init_fir_wet = (s_fir_enabled && (s_fir_rt_active_l || s_fir_rt_active_r)) ? 1.0f : 0.0f;
    s_fir_wet_gain = init_fir_wet;
    s_fir_target_wet_gain = init_fir_wet;

    taskENTER_CRITICAL(&s_peq_lock);
    s_sample_rate = sample_rate;
    s_state_gen = 0;
    s_ab_bypass = false;
    s_auto_preamp_db = init_auto_db;

    s_crossfade_step = crossfade_step;
    s_pending_crossfade_step = crossfade_step;

    memcpy(s_active_biquads_l, init_bq_l, sizeof(s_active_biquads_l));
    memcpy(s_active_biquads_r, init_bq_r, sizeof(s_active_biquads_r));
    memcpy(s_target_biquads_l, init_bq_l, sizeof(s_target_biquads_l));
    memcpy(s_target_biquads_r, init_bq_r, sizeof(s_target_biquads_r));
    memcpy(s_active_tone_l, init_tone, sizeof(s_active_tone_l));
    memcpy(s_active_tone_r, init_tone, sizeof(s_active_tone_r));
    memcpy(s_target_tone_l, init_tone, sizeof(s_target_tone_l));
    memcpy(s_target_tone_r, init_tone, sizeof(s_target_tone_r));
    s_active_tone_en = init_tone_en;
    s_target_tone_en = init_tone_en;
    memcpy(s_active_loudness_l, init_loud, sizeof(s_active_loudness_l));
    memcpy(s_active_loudness_r, init_loud, sizeof(s_active_loudness_r));
    memcpy(s_target_loudness_l, init_loud, sizeof(s_target_loudness_l));
    memcpy(s_target_loudness_r, init_loud, sizeof(s_target_loudness_r));
    s_active_loudness_en = init_loud_en;
    s_target_loudness_en = init_loud_en;

    s_active_num_bands_l = init_nb_l;
    s_active_num_bands_r = init_nb_r;
    s_target_num_bands_l = init_nb_l;
    s_target_num_bands_r = init_nb_r;
    s_active_preamp_linear = init_preamp_l;
    s_target_preamp_linear = init_preamp_l;
    s_active_is_flat = init_flat_l && init_flat_r && !init_tone_en && !init_loud_en;
    s_target_is_flat = s_active_is_flat;
    s_in_crossfade = false;
    s_crossfade_progress = 0.0f;
    s_pending_update = false;
    s_pending_reset_states = false;
    s_pending_fir_update = false;
    s_pending_fir_coeffs_update = false;
    s_pending_limiter_enabled = s_limiter_enabled;
    s_limiter_rt_en = s_limiter_enabled;

    s_harm_active = init_harm;
    s_harm_target = init_harm;
    s_harm_pending = init_harm;
    s_harm_in_crossfade = false;
    s_harm_crossfade_progress = 0.0f;
    s_harm_crossfade_step = crossfade_step;
    s_harm_pending_crossfade_step = crossfade_step;
    s_harm_pending_update = false;
    s_harm_pending_reset_states = false;

    s_mixer_active = init_mixer;
    s_mixer_target = init_mixer;
    s_pending_mixer_rt = init_mixer;
    s_pending_mixer_update = false;
    s_pending_mixer_reset = false;
    s_pending_mixer_step = crossfade_step;
    s_mixer_in_crossfade = false;
    s_mixer_xfade_progress = 0.0f;
    s_mixer_xfade_step = crossfade_step;
    memset(&s_cf_active, 0, sizeof(s_cf_active));
    memset(&s_cf_target, 0, sizeof(s_cf_target));
    s_silence_samples = 0;
    s_wake_ramp_gain = 1.0f;
    taskEXIT_CRITICAL(&s_peq_lock);

    ESP_LOGI(TAG, "PEQ DSP v0.5.3 init @ %d Hz (Slot %d: \"%s\", Lim=%d, Loud=%d, FIR=%d, AutoPre=%.1fdB, Bass=%d, Exc=%d)",
             sample_rate, s_active_preset, s_slots[s_active_preset].left.name,
             s_limiter_enabled ? 1 : 0, (int)s_loudness_mode, s_fir_enabled ? 1 : 0,
             init_auto_db, s_harm_cfg.bass_enabled ? 1 : 0, s_harm_cfg.exciter_enabled ? 1 : 0);
    return ESP_OK;
}
