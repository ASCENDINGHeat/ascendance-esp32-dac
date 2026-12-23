#include "dsp_internal.h"
#include "dsp_rt_kernels.h"
#include "debug_suite.h"

/* Core 1-private SIMD scratch buffers & telemetry state */
static __attribute__((aligned(16))) float s_fir_in_l[FIR_BLOCK_MAX];
static __attribute__((aligned(16))) float s_fir_in_r[FIR_BLOCK_MAX];
static __attribute__((aligned(16))) float s_fir_out_l[FIR_BLOCK_MAX];
static __attribute__((aligned(16))) float s_fir_out_r[FIR_BLOCK_MAX];
static __attribute__((aligned(16))) float s_xfade_tgt_l[FIR_BLOCK_MAX];
static __attribute__((aligned(16))) float s_xfade_tgt_r[FIR_BLOCK_MAX];

static uint32_t s_dither_rng    = 0x13579BDFUL;
static uint32_t s_vu_clear_seen = 0U;
static float    s_vu_rms_rt_l   = 0.0f;
static float    s_vu_rms_rt_r   = 0.0f;
static uint32_t s_fft_wr        = 0U;

/* Core 1-private snapshot BSS buffers for lock-minimized pending staging */
static biquad_state_t s_snap_biquads_l[PEQ_MAX_BANDS];
static biquad_state_t s_snap_biquads_r[PEQ_MAX_BANDS];
static biquad_state_t s_snap_tone_bq[2];
static biquad_state_t s_snap_loudness_bq[2];
static harm_rt_t      s_snap_harm;
static mixer_rt_t     s_snap_mixer;

static void consume_pending_updates_core1(void)
{
    int sr_for_rebuild = 0;
    int sr_for_fir = 0;
    bool fir_en_snap = false;
    uint16_t fir_tl = 0, fir_tr = 0;
    bool do_fir_coeffs = false;
    bool do_fir_toggle = false;
    bool reset_limiter_delay = false;

    bool do_peq_stage = false;
    int snap_nb_l = 0, snap_nb_r = 0;
    float snap_preamp = 1.0f;
    bool snap_is_flat = true;
    bool snap_tone_en = false;
    bool snap_loud_en = false;
    float snap_xfade_step = 0.0f;
    bool snap_peq_reset = false;
    int snap_sr = 0;

    bool do_harm_stage = false;
    float snap_harm_step = 0.0f;
    bool snap_harm_reset = false;

    bool do_mixer_stage = false;
    float snap_mixer_step = 0.0f;
    bool snap_mixer_reset = false;

    taskENTER_CRITICAL(&s_peq_lock);
    if (s_pending_limiter_enabled != s_limiter_rt_en) {
        bool prev_lim = s_limiter_rt_en;
        s_limiter_rt_en = s_pending_limiter_enabled;
        if (s_limiter_rt_en && !prev_lim) {
            reset_limiter_delay = true;
        }
    }
    if (s_pending_update && (!s_in_crossfade || s_pending_reset_states)) {
        do_peq_stage = true;
        memcpy(s_snap_biquads_l, s_pending_biquads_l, sizeof(s_snap_biquads_l));
        memcpy(s_snap_biquads_r, s_pending_biquads_r, sizeof(s_snap_biquads_r));
        memcpy(s_snap_tone_bq, s_pending_tone_bq, sizeof(s_snap_tone_bq));
        memcpy(s_snap_loudness_bq, s_pending_loudness_bq, sizeof(s_snap_loudness_bq));
        snap_nb_l = s_pending_num_bands_l;
        snap_nb_r = s_pending_num_bands_r;
        snap_preamp = s_pending_preamp_linear;
        snap_is_flat = s_pending_is_flat;
        snap_tone_en = s_pending_tone_active;
        snap_loud_en = s_pending_loudness_active;
        snap_xfade_step = s_pending_crossfade_step;
        snap_peq_reset = s_pending_reset_states;
        snap_sr = s_sample_rate;
        s_pending_update = false;
        s_pending_reset_states = false;
    }
    if (s_harm_pending_update && (!s_harm_in_crossfade || s_harm_pending_reset_states)) {
        do_harm_stage = true;
        s_snap_harm = s_harm_pending;
        snap_harm_step = s_harm_pending_crossfade_step;
        snap_harm_reset = s_harm_pending_reset_states;
        s_harm_pending_update = false;
        s_harm_pending_reset_states = false;
    }
    if (s_pending_mixer_update && (!s_mixer_in_crossfade || s_pending_mixer_reset)) {
        do_mixer_stage = true;
        s_snap_mixer = s_pending_mixer_rt;
        snap_mixer_step = s_pending_mixer_step;
        snap_mixer_reset = s_pending_mixer_reset;
        s_pending_mixer_update = false;
        s_pending_mixer_reset = false;
    }
    if (s_pending_fir_coeffs_update) {
        do_fir_coeffs = true;
        sr_for_fir = s_sample_rate;
        fir_en_snap = (s_fir_enabled && !s_ab_bypass);
        fir_tl = (s_fir_taps_l <= PEQ_FIR_MAX_TAPS_48K) ? s_fir_taps_l : PEQ_FIR_MAX_TAPS_48K;
        fir_tr = (s_fir_taps_r <= PEQ_FIR_MAX_TAPS_48K) ? s_fir_taps_r : PEQ_FIR_MAX_TAPS_48K;
        if (fir_tl > 0) {
            memcpy(s_fir_coeffs_l, s_fir_upload_l, sizeof(float) * fir_tl);
        }
        if (fir_tr > 0) {
            memcpy(s_fir_coeffs_r, s_fir_upload_r, sizeof(float) * fir_tr);
        }
        s_pending_fir_coeffs_update = false;
        s_pending_fir_update = false;
    } else if (s_pending_fir_update) {
        do_fir_toggle = true;
        fir_en_snap = (s_fir_enabled && !s_ab_bypass);
        s_pending_fir_update = false;
    }
    if (s_pending_wake_ramp) {
        s_wake_ramp_gain = 0.0f;
        s_pending_wake_ramp = false;
    }
    taskEXIT_CRITICAL(&s_peq_lock);

    if (do_peq_stage) {
        bool prev_xfade = s_in_crossfade;
        for (int i = 0; i < PEQ_MAX_BANDS; i++) {
            biquad_stage_target_ch(&s_target_biquads_l[i], &s_snap_biquads_l[i],
                                   &s_active_biquads_l[i], false, snap_peq_reset, prev_xfade);
            biquad_stage_target_ch(&s_target_biquads_r[i], &s_snap_biquads_r[i],
                                   &s_active_biquads_r[i], true, snap_peq_reset, prev_xfade);
        }
        for (int t = 0; t < 2; t++) {
            biquad_stage_target_ch(&s_target_tone_l[t], &s_snap_tone_bq[t],
                                   &s_active_tone_l[t], false, snap_peq_reset, prev_xfade);
            biquad_stage_target_ch(&s_target_tone_r[t], &s_snap_tone_bq[t],
                                   &s_active_tone_r[t], true, snap_peq_reset, prev_xfade);
        }
        for (int l = 0; l < 2; l++) {
            biquad_stage_target_ch(&s_target_loudness_l[l], &s_snap_loudness_bq[l],
                                   &s_active_loudness_l[l], false, snap_peq_reset, prev_xfade);
            biquad_stage_target_ch(&s_target_loudness_r[l], &s_snap_loudness_bq[l],
                                   &s_active_loudness_r[l], true, snap_peq_reset, prev_xfade);
        }
        s_target_num_bands_l = snap_nb_l;
        s_target_num_bands_r = snap_nb_r;
        s_target_preamp_linear = snap_preamp;
        s_target_is_flat = snap_is_flat;
        s_target_tone_en = snap_tone_en;
        s_target_loudness_en = snap_loud_en;
        s_crossfade_step = snap_xfade_step;
        s_crossfade_progress = 0.0f;
        s_in_crossfade = true;

        if (snap_sr != s_rt_sr) {
            sr_for_rebuild = snap_sr;
        }
    }

    if (do_harm_stage) {
        bool prev_harm_xfade = s_harm_in_crossfade;
        s_harm_target.bass_active = s_snap_harm.bass_active;
        s_harm_target.exc_active = s_snap_harm.exc_active;
        s_harm_target.exc_mode = s_snap_harm.exc_mode;
        s_harm_target.bass_mix = s_snap_harm.bass_mix;
        s_harm_target.exc_mix = s_snap_harm.exc_mix;
        s_harm_target.use_oversampling = s_snap_harm.use_oversampling;

        stage_harm_biquad_target(&s_harm_target.bass_pre_lpf, &s_snap_harm.bass_pre_lpf,
                                 &s_harm_active.bass_pre_lpf, snap_harm_reset, prev_harm_xfade);
        stage_harm_biquad_target(&s_harm_target.bass_post_lpf, &s_snap_harm.bass_post_lpf,
                                 &s_harm_active.bass_post_lpf, snap_harm_reset, prev_harm_xfade);
        stage_harm_biquad_target(&s_harm_target.exc_pre_hpf, &s_snap_harm.exc_pre_hpf,
                                 &s_harm_active.exc_pre_hpf, snap_harm_reset, prev_harm_xfade);
        stage_harm_biquad_target(&s_harm_target.exc_post_hpf, &s_snap_harm.exc_post_hpf,
                                 &s_harm_active.exc_post_hpf, snap_harm_reset, prev_harm_xfade);

        s_harm_target.bass_dc.r = s_snap_harm.bass_dc.r;
        s_harm_target.exc_dc.r = s_snap_harm.exc_dc.r;
        if (snap_harm_reset) {
            s_harm_target.bass_dc.x1_l = 0.0f; s_harm_target.bass_dc.y1_l = 0.0f;
            s_harm_target.bass_dc.x1_r = 0.0f; s_harm_target.bass_dc.y1_r = 0.0f;
            s_harm_target.exc_dc.x1_l = 0.0f;  s_harm_target.exc_dc.y1_l = 0.0f;
            s_harm_target.exc_dc.x1_r = 0.0f;  s_harm_target.exc_dc.y1_r = 0.0f;
            memset(&s_harm_target.exc_os_l, 0, sizeof(s_harm_target.exc_os_l));
            memset(&s_harm_target.exc_os_r, 0, sizeof(s_harm_target.exc_os_r));
        } else if (!prev_harm_xfade) {
            s_harm_target.bass_dc.x1_l = s_harm_active.bass_dc.x1_l;
            s_harm_target.bass_dc.y1_l = s_harm_active.bass_dc.y1_l;
            s_harm_target.bass_dc.x1_r = s_harm_active.bass_dc.x1_r;
            s_harm_target.bass_dc.y1_r = s_harm_active.bass_dc.y1_r;
            s_harm_target.exc_dc.x1_l = s_harm_active.exc_dc.x1_l;
            s_harm_target.exc_dc.y1_l = s_harm_active.exc_dc.y1_l;
            s_harm_target.exc_dc.x1_r = s_harm_active.exc_dc.x1_r;
            s_harm_target.exc_dc.y1_r = s_harm_active.exc_dc.y1_r;
            s_harm_target.exc_os_l = s_harm_active.exc_os_l;
            s_harm_target.exc_os_r = s_harm_active.exc_os_r;
        }

        s_harm_crossfade_step = snap_harm_step;
        s_harm_crossfade_progress = 0.0f;
        s_harm_in_crossfade = true;
    }

    if (do_mixer_stage) {
        bool prev_mixer_xfade = s_mixer_in_crossfade;
        s_mixer_target = s_snap_mixer;
        if (snap_mixer_reset || !s_mixer_active.crossfeed_en) {
            memset(&s_cf_target, 0, sizeof(s_cf_target));
        } else if (!prev_mixer_xfade) {
            s_cf_target = s_cf_active;
        }
        s_mixer_xfade_step = (snap_mixer_step > 0.0f) ? snap_mixer_step : s_crossfade_step;
        s_mixer_xfade_progress = 0.0f;
        s_mixer_in_crossfade = true;
    }

    if (reset_limiter_delay) {
        memset(s_la_buf_l, 0, sizeof(s_la_buf_l));
        memset(s_la_buf_r, 0, sizeof(s_la_buf_r));
        s_la_pos = 0;
        s_la_gain = 1.0f;
        s_la_target_g = 1.0f;
        s_la_hold_cnt = 0;
    }
    if (sr_for_rebuild > 0 && sr_for_rebuild != s_rt_sr) {
        configure_limiter_rt_for_sr(sr_for_rebuild);
    }
    if (do_fir_coeffs) {
        rebuild_fir_rt_from_coeffs(sr_for_fir, fir_tl, fir_tr);
        s_fir_rt_en = fir_en_snap;
        s_fir_wet_gain = 0.0f;
        s_fir_target_wet_gain = (fir_en_snap && (s_fir_rt_active_l || s_fir_rt_active_r)) ? 1.0f : 0.0f;
    } else if (do_fir_toggle) {
        float next_wet = (fir_en_snap && (s_fir_rt_active_l || s_fir_rt_active_r)) ? 1.0f : 0.0f;
        if (s_fir_wet_gain <= 0.0f && next_wet > 0.0f) {
            memset(s_fir_delay_l, 0, sizeof(s_fir_delay_l));
            memset(s_fir_delay_r, 0, sizeof(s_fir_delay_r));
        }
        s_fir_rt_en = fir_en_snap;
        s_fir_target_wet_gain = next_wet;
    }
}

static inline void process_peq_loudness_sample(float in_l, float in_r, float *out_l_ptr, float *out_r_ptr)
{
    float out_l = in_l;
    float out_r = in_r;

    if (!(s_active_is_flat && !s_in_crossfade)) {
        float act_l = in_l * s_active_preamp_linear;
        float act_r = in_r * s_active_preamp_linear;

        for (int b = 0; b < s_active_num_bands_l; b++) {
            act_l = biquad_filter_sample(&s_active_biquads_l[b], act_l,
                                         &s_active_biquads_l[b].w1_l, &s_active_biquads_l[b].w2_l);
        }
        for (int b = 0; b < s_active_num_bands_r; b++) {
            act_r = biquad_filter_sample(&s_active_biquads_r[b], act_r,
                                         &s_active_biquads_r[b].w1_r, &s_active_biquads_r[b].w2_r);
        }
        if (s_active_tone_en) {
            act_l = biquad_filter_sample(&s_active_tone_l[0], act_l,
                                         &s_active_tone_l[0].w1_l, &s_active_tone_l[0].w2_l);
            act_l = biquad_filter_sample(&s_active_tone_l[1], act_l,
                                         &s_active_tone_l[1].w1_l, &s_active_tone_l[1].w2_l);
            act_r = biquad_filter_sample(&s_active_tone_r[0], act_r,
                                         &s_active_tone_r[0].w1_r, &s_active_tone_r[0].w2_r);
            act_r = biquad_filter_sample(&s_active_tone_r[1], act_r,
                                         &s_active_tone_r[1].w1_r, &s_active_tone_r[1].w2_r);
        }
        if (s_active_loudness_en) {
            act_l = biquad_filter_sample(&s_active_loudness_l[0], act_l,
                                         &s_active_loudness_l[0].w1_l, &s_active_loudness_l[0].w2_l);
            act_l = biquad_filter_sample(&s_active_loudness_l[1], act_l,
                                         &s_active_loudness_l[1].w1_l, &s_active_loudness_l[1].w2_l);
            act_r = biquad_filter_sample(&s_active_loudness_r[0], act_r,
                                         &s_active_loudness_r[0].w1_r, &s_active_loudness_r[0].w2_r);
            act_r = biquad_filter_sample(&s_active_loudness_r[1], act_r,
                                         &s_active_loudness_r[1].w1_r, &s_active_loudness_r[1].w2_r);
        }

        out_l = act_l;
        out_r = act_r;

        if (s_in_crossfade) {
            float tgt_l = in_l * s_target_preamp_linear;
            float tgt_r = in_r * s_target_preamp_linear;

            for (int b = 0; b < s_target_num_bands_l; b++) {
                tgt_l = biquad_filter_sample(&s_target_biquads_l[b], tgt_l,
                                             &s_target_biquads_l[b].w1_l, &s_target_biquads_l[b].w2_l);
            }
            for (int b = 0; b < s_target_num_bands_r; b++) {
                tgt_r = biquad_filter_sample(&s_target_biquads_r[b], tgt_r,
                                             &s_target_biquads_r[b].w1_r, &s_target_biquads_r[b].w2_r);
            }
            if (s_target_tone_en) {
                tgt_l = biquad_filter_sample(&s_target_tone_l[0], tgt_l,
                                             &s_target_tone_l[0].w1_l, &s_target_tone_l[0].w2_l);
                tgt_l = biquad_filter_sample(&s_target_tone_l[1], tgt_l,
                                             &s_target_tone_l[1].w1_l, &s_target_tone_l[1].w2_l);
                tgt_r = biquad_filter_sample(&s_target_tone_r[0], tgt_r,
                                             &s_target_tone_r[0].w1_r, &s_target_tone_r[0].w2_r);
                tgt_r = biquad_filter_sample(&s_target_tone_r[1], tgt_r,
                                             &s_target_tone_r[1].w1_r, &s_target_tone_r[1].w2_r);
            }
            if (s_target_loudness_en) {
                tgt_l = biquad_filter_sample(&s_target_loudness_l[0], tgt_l,
                                             &s_target_loudness_l[0].w1_l, &s_target_loudness_l[0].w2_l);
                tgt_l = biquad_filter_sample(&s_target_loudness_l[1], tgt_l,
                                             &s_target_loudness_l[1].w1_l, &s_target_loudness_l[1].w2_l);
                tgt_r = biquad_filter_sample(&s_target_loudness_r[0], tgt_r,
                                             &s_target_loudness_r[0].w1_r, &s_target_loudness_r[0].w2_r);
                tgt_r = biquad_filter_sample(&s_target_loudness_r[1], tgt_r,
                                             &s_target_loudness_r[1].w1_r, &s_target_loudness_r[1].w2_r);
            }

            float p = s_crossfade_progress;
            out_l = (1.0f - p) * act_l + p * tgt_l;
            out_r = (1.0f - p) * act_r + p * tgt_r;

            s_crossfade_progress += s_crossfade_step;
            if (s_crossfade_progress >= 1.0f) {
                memcpy(s_active_biquads_l, s_target_biquads_l, sizeof(s_active_biquads_l));
                memcpy(s_active_biquads_r, s_target_biquads_r, sizeof(s_active_biquads_r));
                memcpy(s_active_tone_l, s_target_tone_l, sizeof(s_active_tone_l));
                memcpy(s_active_tone_r, s_target_tone_r, sizeof(s_active_tone_r));
                memcpy(s_active_loudness_l, s_target_loudness_l, sizeof(s_active_loudness_l));
                memcpy(s_active_loudness_r, s_target_loudness_r, sizeof(s_active_loudness_r));
                s_active_preamp_linear = s_target_preamp_linear;
                s_active_num_bands_l = s_target_num_bands_l;
                s_active_num_bands_r = s_target_num_bands_r;
                s_active_is_flat = s_target_is_flat;
                s_active_tone_en = s_target_tone_en;
                s_active_loudness_en = s_target_loudness_en;
                s_in_crossfade = false;

                int clear_l = s_active_is_flat ? 0 : s_active_num_bands_l;
                for (int i = clear_l; i < PEQ_MAX_BANDS; i++) {
                    s_active_biquads_l[i].w1_l = 0.0f;
                    s_active_biquads_l[i].w2_l = 0.0f;
                }
                int clear_r = s_active_is_flat ? 0 : s_active_num_bands_r;
                for (int i = clear_r; i < PEQ_MAX_BANDS; i++) {
                    s_active_biquads_r[i].w1_r = 0.0f;
                    s_active_biquads_r[i].w2_r = 0.0f;
                }
            }
        }
    }

    *out_l_ptr = out_l;
    *out_r_ptr = out_r;
}

static inline void process_peq_loudness_block(size_t chunk)
{
    if (s_active_is_flat && !s_in_crossfade) {
        return;
    }

    if (!s_in_crossfade) {
        float pre = s_active_preamp_linear;
        if (pre != 1.0f) {
            for (size_t i = 0; i < chunk; i++) {
                s_fir_in_l[i] *= pre;
                s_fir_in_r[i] *= pre;
            }
        }
        for (int b = 0; b < s_active_num_bands_l; b++) {
            run_biquad_block(&s_active_biquads_l[b], s_fir_in_l, chunk, false);
        }
        for (int b = 0; b < s_active_num_bands_r; b++) {
            run_biquad_block(&s_active_biquads_r[b], s_fir_in_r, chunk, true);
        }
        if (s_active_tone_en) {
            run_biquad_block(&s_active_tone_l[0], s_fir_in_l, chunk, false);
            run_biquad_block(&s_active_tone_l[1], s_fir_in_l, chunk, false);
            run_biquad_block(&s_active_tone_r[0], s_fir_in_r, chunk, true);
            run_biquad_block(&s_active_tone_r[1], s_fir_in_r, chunk, true);
        }
        if (s_active_loudness_en) {
            run_biquad_block(&s_active_loudness_l[0], s_fir_in_l, chunk, false);
            run_biquad_block(&s_active_loudness_l[1], s_fir_in_l, chunk, false);
            run_biquad_block(&s_active_loudness_r[0], s_fir_in_r, chunk, true);
            run_biquad_block(&s_active_loudness_r[1], s_fir_in_r, chunk, true);
        }
        return;
    }

    float pre_act = s_active_preamp_linear;
    float pre_tgt = s_target_preamp_linear;
    for (size_t i = 0; i < chunk; i++) {
        float raw_l = s_fir_in_l[i];
        float raw_r = s_fir_in_r[i];
        s_fir_in_l[i]    = raw_l * pre_act;
        s_fir_in_r[i]    = raw_r * pre_act;
        s_xfade_tgt_l[i] = raw_l * pre_tgt;
        s_xfade_tgt_r[i] = raw_r * pre_tgt;
    }

    for (int b = 0; b < s_active_num_bands_l; b++) {
        run_biquad_block(&s_active_biquads_l[b], s_fir_in_l, chunk, false);
    }
    for (int b = 0; b < s_active_num_bands_r; b++) {
        run_biquad_block(&s_active_biquads_r[b], s_fir_in_r, chunk, true);
    }
    if (s_active_tone_en) {
        run_biquad_block(&s_active_tone_l[0], s_fir_in_l, chunk, false);
        run_biquad_block(&s_active_tone_l[1], s_fir_in_l, chunk, false);
        run_biquad_block(&s_active_tone_r[0], s_fir_in_r, chunk, true);
        run_biquad_block(&s_active_tone_r[1], s_fir_in_r, chunk, true);
    }
    if (s_active_loudness_en) {
        run_biquad_block(&s_active_loudness_l[0], s_fir_in_l, chunk, false);
        run_biquad_block(&s_active_loudness_l[1], s_fir_in_l, chunk, false);
        run_biquad_block(&s_active_loudness_r[0], s_fir_in_r, chunk, true);
        run_biquad_block(&s_active_loudness_r[1], s_fir_in_r, chunk, true);
    }

    for (int b = 0; b < s_target_num_bands_l; b++) {
        run_biquad_block(&s_target_biquads_l[b], s_xfade_tgt_l, chunk, false);
    }
    for (int b = 0; b < s_target_num_bands_r; b++) {
        run_biquad_block(&s_target_biquads_r[b], s_xfade_tgt_r, chunk, true);
    }
    if (s_target_tone_en) {
        run_biquad_block(&s_target_tone_l[0], s_xfade_tgt_l, chunk, false);
        run_biquad_block(&s_target_tone_l[1], s_xfade_tgt_l, chunk, false);
        run_biquad_block(&s_target_tone_r[0], s_xfade_tgt_r, chunk, true);
        run_biquad_block(&s_target_tone_r[1], s_xfade_tgt_r, chunk, true);
    }
    if (s_target_loudness_en) {
        run_biquad_block(&s_target_loudness_l[0], s_xfade_tgt_l, chunk, false);
        run_biquad_block(&s_target_loudness_l[1], s_xfade_tgt_l, chunk, false);
        run_biquad_block(&s_target_loudness_r[0], s_xfade_tgt_r, chunk, true);
        run_biquad_block(&s_target_loudness_r[1], s_xfade_tgt_r, chunk, true);
    }

    float p = s_crossfade_progress;
    float step = s_crossfade_step;
    bool finished = false;
    for (size_t i = 0; i < chunk; i++) {
        float w = (p >= 1.0f) ? 1.0f : p;
        s_fir_in_l[i] = (1.0f - w) * s_fir_in_l[i] + w * s_xfade_tgt_l[i];
        s_fir_in_r[i] = (1.0f - w) * s_fir_in_r[i] + w * s_xfade_tgt_r[i];
        p += step;
        if (p >= 1.0f) {
            finished = true;
        }
    }
    s_crossfade_progress = p;
    if (finished) {
        memcpy(s_active_biquads_l, s_target_biquads_l, sizeof(s_active_biquads_l));
        memcpy(s_active_biquads_r, s_target_biquads_r, sizeof(s_active_biquads_r));
        memcpy(s_active_tone_l, s_target_tone_l, sizeof(s_active_tone_l));
        memcpy(s_active_tone_r, s_target_tone_r, sizeof(s_active_tone_r));
        memcpy(s_active_loudness_l, s_target_loudness_l, sizeof(s_active_loudness_l));
        memcpy(s_active_loudness_r, s_target_loudness_r, sizeof(s_active_loudness_r));
        s_active_preamp_linear = s_target_preamp_linear;
        s_active_num_bands_l = s_target_num_bands_l;
        s_active_num_bands_r = s_target_num_bands_r;
        s_active_is_flat = s_target_is_flat;
        s_active_tone_en = s_target_tone_en;
        s_active_loudness_en = s_target_loudness_en;
        s_in_crossfade = false;

        int clear_l = s_active_is_flat ? 0 : s_active_num_bands_l;
        for (int i = clear_l; i < PEQ_MAX_BANDS; i++) {
            s_active_biquads_l[i].w1_l = 0.0f;  s_active_biquads_l[i].w2_l = 0.0f;
        }
        int clear_r = s_active_is_flat ? 0 : s_active_num_bands_r;
        for (int i = clear_r; i < PEQ_MAX_BANDS; i++) {
            s_active_biquads_r[i].w1_r = 0.0f;  s_active_biquads_r[i].w2_r = 0.0f;
        }
    }
}

static inline void process_harmonics_sample(float in_l, float in_r,
                                            float inv_fs, float fs,
                                            float *out_l_ptr, float *out_r_ptr)
{
    bool active_any = (s_harm_active.bass_active || s_harm_active.exc_active);
    if (!active_any && !s_harm_in_crossfade) {
        *out_l_ptr = in_l;
        *out_r_ptr = in_r;
        return;
    }

    float act_l, act_r;
    process_harm_rt_sample(&s_harm_active, in_l, in_r, inv_fs, fs, &act_l, &act_r);

    if (!s_harm_in_crossfade) {
        *out_l_ptr = act_l;
        *out_r_ptr = act_r;
        return;
    }

    float tgt_l, tgt_r;
    process_harm_rt_sample(&s_harm_target, in_l, in_r, inv_fs, fs, &tgt_l, &tgt_r);

    float p = s_harm_crossfade_progress;
    *out_l_ptr = (1.0f - p) * act_l + p * tgt_l;
    *out_r_ptr = (1.0f - p) * act_r + p * tgt_r;

    s_harm_crossfade_progress += s_harm_crossfade_step;
    if (s_harm_crossfade_progress >= 1.0f) {
        s_harm_active = s_harm_target;
        s_harm_in_crossfade = false;
        if (!s_harm_active.bass_active) {
            reset_harm_bass_states(&s_harm_active);
        }
        if (!s_harm_active.exc_active) {
            reset_harm_exc_states(&s_harm_active);
        }
    }
}

static inline void process_mixer_sample(float in_l, float in_r, float *out_l_ptr, float *out_r_ptr)
{
    if (!s_mixer_in_crossfade) {
        eval_mixer_rt_sample(&s_mixer_active, &s_cf_active, in_l, in_r, out_l_ptr, out_r_ptr);
        return;
    }

    float act_l, act_r, tgt_l, tgt_r;
    eval_mixer_rt_sample(&s_mixer_active, &s_cf_active, in_l, in_r, &act_l, &act_r);
    eval_mixer_rt_sample(&s_mixer_target, &s_cf_target, in_l, in_r, &tgt_l, &tgt_r);

    float p = s_mixer_xfade_progress;
    float w = (p >= 1.0f) ? 1.0f : p;
    *out_l_ptr = (1.0f - w) * act_l + w * tgt_l;
    *out_r_ptr = (1.0f - w) * act_r + w * tgt_r;

    s_mixer_xfade_progress += s_mixer_xfade_step;
    if (s_mixer_xfade_progress >= 1.0f) {
        s_mixer_active = s_mixer_target;
        s_cf_active = s_cf_target;
        s_mixer_in_crossfade = false;
        if (!s_mixer_active.crossfeed_en) {
            memset(&s_cf_active, 0, sizeof(s_cf_active));
        }
    }
}

static inline void apply_limiter_and_ramp(float in_l, float in_r, float *out_l, float *out_r,
                                          bool *lim_active, bool *clipped)
{
    float l = in_l;
    float r = in_r;

    if (s_limiter_rt_en) {
        float abs_pk = fmaxf(fabsf(in_l), fabsf(in_r));
        float req_g = (abs_pk > PEAK_CEILING_S24) ? (PEAK_CEILING_S24 / abs_pk) : 1.0f;

        if (req_g < s_la_target_g) {
            s_la_target_g = req_g;
            s_la_hold_cnt = s_la_len;
        } else if (s_la_hold_cnt > 0) {
            s_la_hold_cnt--;
        } else {
            s_la_target_g = 1.0f;
        }

        if (s_la_target_g < s_la_gain) {
            s_la_gain += s_la_att_coeff * (s_la_target_g - s_la_gain);
        } else {
            s_la_gain += s_la_rel_coeff * (s_la_target_g - s_la_gain);
        }
        if (s_la_gain > 1.0f) s_la_gain = 1.0f;
        if (s_la_gain < 0.0f) s_la_gain = 0.0f;

        float del_l = s_la_buf_l[s_la_pos];
        float del_r = s_la_buf_r[s_la_pos];
        s_la_buf_l[s_la_pos] = in_l;
        s_la_buf_r[s_la_pos] = in_r;
        s_la_pos++;
        if (s_la_pos >= s_la_len) s_la_pos = 0;

        l = del_l * s_la_gain;
        r = del_r * s_la_gain;
        if (s_la_gain < 0.999f && lim_active) *lim_active = true;
    }

    if (s_wake_ramp_gain < 1.0f) {
        l *= s_wake_ramp_gain;
        r *= s_wake_ramp_gain;
        s_wake_ramp_gain += s_wake_ramp_step;
        if (s_wake_ramp_gain > 1.0f) s_wake_ramp_gain = 1.0f;
    }

    *out_l = soft_clip_s24(l, clipped);
    *out_r = soft_clip_s24(r, clipped);
}

void peq_dsp_process_interleaved_s16(int16_t *samples, size_t num_frames)
{
    if (!samples || num_frames == 0) return;

    consume_pending_updates_core1();

    bool mixer_identity = (!s_mixer_in_crossfade && s_mixer_active.identity);
    bool harm_bypassed = (!s_harm_active.bass_active && !s_harm_active.exc_active && !s_harm_in_crossfade);
    if (s_active_is_flat && !s_in_crossfade && harm_bypassed && mixer_identity) {
        return;
    }

    for (size_t f = 0; f < num_frames; f++) {
        float eq_l, eq_r, hm_l, hm_r, mx_l, mx_r;
        process_peq_loudness_sample((float)samples[2 * f], (float)samples[2 * f + 1], &eq_l, &eq_r);
        process_harmonics_sample(eq_l, eq_r, 1.0f / 32768.0f, 32768.0f, &hm_l, &hm_r);
        process_mixer_sample(hm_l, hm_r, &mx_l, &mx_r);
        samples[2 * f]     = clamp_s16(mx_l);
        samples[2 * f + 1] = clamp_s16(mx_r);
    }
}

static inline void atomic_max_u32(_Atomic uint32_t *dst, uint32_t val)
{
    uint32_t cur = atomic_load_explicit(dst, memory_order_relaxed);
    while (val > cur && !atomic_compare_exchange_weak_explicit(
               dst, &cur, val, memory_order_release, memory_order_relaxed)) {
    }
}

static void publish_block_metrics(float pk_l, float pk_r, float sq_sum_l, float sq_sum_r,
                                  size_t total_frames, bool lim_active, bool clipped)
{
    float rms_l = sqrtf(sq_sum_l / (float)total_frames);
    float rms_r = sqrtf(sq_sum_r / (float)total_frames);
    uint32_t sil_ms = (s_rt_sr > 0) ? (uint32_t)((s_silence_samples * 1000ULL) / (uint64_t)s_rt_sr) : 0U;

    uint32_t clr_gen = atomic_load_explicit(&s_vu_clear_gen, memory_order_acquire);
    if (clr_gen != s_vu_clear_seen) {
        s_vu_rms_rt_l = 0.0f;
        s_vu_rms_rt_r = 0.0f;
        s_vu_clear_seen = clr_gen;
    }

    s_vu_rms_rt_l = (rms_l > s_vu_rms_rt_l)
                    ? (0.50f * rms_l + 0.50f * s_vu_rms_rt_l)
                    : (0.15f * rms_l + 0.85f * s_vu_rms_rt_l);
    s_vu_rms_rt_r = (rms_r > s_vu_rms_rt_r)
                    ? (0.50f * rms_r + 0.50f * s_vu_rms_rt_r)
                    : (0.15f * rms_r + 0.85f * s_vu_rms_rt_r);
    if (s_vu_rms_rt_l < 1.0f) s_vu_rms_rt_l = 0.0f;
    if (s_vu_rms_rt_r < 1.0f) s_vu_rms_rt_r = 0.0f;

    uint32_t pk_l_u = (pk_l > 0.0f) ? (uint32_t)pk_l : 0U;
    uint32_t pk_r_u = (pk_r > 0.0f) ? (uint32_t)pk_r : 0U;
    atomic_max_u32(&s_vu_peak_u32_l, pk_l_u);
    atomic_max_u32(&s_vu_peak_u32_r, pk_r_u);
    atomic_store_explicit(&s_vu_rms_u32_l, (uint32_t)s_vu_rms_rt_l, memory_order_release);
    atomic_store_explicit(&s_vu_rms_u32_r, (uint32_t)s_vu_rms_rt_r, memory_order_release);
    if (lim_active) atomic_store_explicit(&s_vu_lim_active, true, memory_order_release);
    if (clipped)    atomic_store_explicit(&s_vu_clip_latched, true, memory_order_release);
    debug_suite_record_clip_lim(clipped, lim_active);
    atomic_store_explicit(&s_vu_silence_ms, sil_ms, memory_order_release);
}

static inline void process_dsp_chunk_f32_to_s32(size_t chunk, int32_t *dst_s32, float volume_factor,
                                                float *blk_pk_l, float *blk_pk_r,
                                                float *blk_sq_l, float *blk_sq_r,
                                                bool *blk_lim, bool *blk_clip)
{
    /* Stage 2: Optional ESP-DSP SIMD FIR Convolution with 15 ms click-free wet/dry crossfade */
    const float *ch_l_ptr = s_fir_in_l;
    const float *ch_r_ptr = s_fir_in_r;
    if ((s_fir_wet_gain > 0.0f || s_fir_target_wet_gain > 0.0f) && (s_fir_rt_active_l || s_fir_rt_active_r)) {
        if (s_fir_rt_active_l) {
            dsps_fir_f32(&s_fir_rt_l, s_fir_in_l, s_fir_out_l, (int)chunk);
        }
        if (s_fir_rt_active_r) {
            dsps_fir_f32(&s_fir_rt_r, s_fir_in_r, s_fir_out_r, (int)chunk);
        }
        if (s_fir_wet_gain >= 1.0f && s_fir_target_wet_gain >= 1.0f) {
            if (s_fir_rt_active_l) ch_l_ptr = s_fir_out_l;
            if (s_fir_rt_active_r) ch_r_ptr = s_fir_out_r;
        } else {
            float w = s_fir_wet_gain;
            float tgt_w = s_fir_target_wet_gain;
            float step_w = (s_crossfade_step > 0.0f) ? s_crossfade_step : 1.0f;
            for (size_t i = 0; i < chunk; i++) {
                if (w < tgt_w) {
                    w += step_w;
                    if (w > tgt_w) w = tgt_w;
                } else if (w > tgt_w) {
                    w -= step_w;
                    if (w < tgt_w) w = tgt_w;
                }
                float dry_l = s_fir_in_l[i];
                float dry_r = s_fir_in_r[i];
                float wet_l = s_fir_rt_active_l ? s_fir_out_l[i] : dry_l;
                float wet_r = s_fir_rt_active_r ? s_fir_out_r[i] : dry_r;
                s_fir_out_l[i] = (1.0f - w) * dry_l + w * wet_l;
                s_fir_out_r[i] = (1.0f - w) * dry_r + w * wet_r;
            }
            s_fir_wet_gain = w;
            ch_l_ptr = s_fir_out_l;
            ch_r_ptr = s_fir_out_r;
        }
    }

    /* Stage 3: Harmonics -> Mixer / Crossfeed -> Smooth Volume + Output Trim -> Lookahead Limiter -> TPDF Dither -> 24-bit I2S Pack */
    static const float k_trim_gain[4] = { 1.0f, 0.50118723f, 0.25118864f, 0.12589254f };
    uint8_t trim_lvl = atomic_load_explicit(&s_output_trim_rt, memory_order_relaxed) & 0x03U;
    float target_vol = volume_factor * k_trim_gain[trim_lvl];
    if (s_vol_smooth < 0.0f) {
        s_vol_smooth = target_vol;
    }
    float pk_l = *blk_pk_l;
    float pk_r = *blk_pk_r;
    float sq_l = *blk_sq_l;
    float sq_r = *blk_sq_r;
    bool  tpdf_en = atomic_load_explicit(&s_tpdf_dither_rt_en, memory_order_relaxed);
    bool  subsonic_en = atomic_load_explicit(&s_subsonic_rt_en, memory_order_relaxed);
    bool  ab_bypass_rt = atomic_load_explicit(&s_ab_bypass_rt, memory_order_relaxed);
    bool  dynbass_en = !ab_bypass_rt && atomic_load_explicit(&s_dynbass_rt_en, memory_order_relaxed);
    float dynbass_max = (float)atomic_load_explicit(&s_dynbass_rt_amt, memory_order_relaxed) * 0.01f;
    bool  dynbass_run = dynbass_en || (s_dynbass_gain >= 1e-4f);
    bool  fft_cap = atomic_load_explicit(&s_fft_snap_req, memory_order_acquire);
    if (!subsonic_en) {
        s_subsonic_dc.x1_l = 0.0f; s_subsonic_dc.y1_l = 0.0f;
        s_subsonic_dc.x1_r = 0.0f; s_subsonic_dc.y1_r = 0.0f;
    }
    if (!dynbass_run) {
        s_dynbass_lpf.w1_l = 0.0f; s_dynbass_lpf.w2_l = 0.0f;
        s_dynbass_lpf.w1_r = 0.0f; s_dynbass_lpf.w2_r = 0.0f;
        s_dynbass_env = 0.0f;
        s_dynbass_gain = 0.0f;
    }
    for (size_t i = 0; i < chunk; i++) {
        float hm_l, hm_r, mx_l, mx_r, fin_l, fin_r;
        s_vol_smooth += s_vol_smooth_coeff * (target_vol - s_vol_smooth);
        if (fabsf(target_vol - s_vol_smooth) < 1e-6f) {
            s_vol_smooth = target_vol;
        }
        float vol_cur = s_vol_smooth;
        process_harmonics_sample(ch_l_ptr[i], ch_r_ptr[i], 1.0f / FULLSCALE_S24_F, FULLSCALE_S24_F, &hm_l, &hm_r);
        if (dynbass_run) {
            float sub_l = biquad_filter_sample(&s_dynbass_lpf, hm_l, &s_dynbass_lpf.w1_l, &s_dynbass_lpf.w2_l);
            float sub_r = biquad_filter_sample(&s_dynbass_lpf, hm_r, &s_dynbass_lpf.w1_r, &s_dynbass_lpf.w2_r);
            float sub_pk = fmaxf(fabsf(sub_l), fabsf(sub_r)) * (1.0f / FULLSCALE_S24_F);
            s_dynbass_env += ((sub_pk > s_dynbass_env) ? s_dynbass_att_c : s_dynbass_rel_c) * (sub_pk - s_dynbass_env);
            float duck = (s_dynbass_env <= 0.125f) ? 1.0f
                       : ((s_dynbass_env >= 0.707f) ? 0.0f : (0.707f - s_dynbass_env) * (1.0f / (0.707f - 0.125f)));
            float tgt_g = dynbass_en ? (dynbass_max * duck) : 0.0f;
            s_dynbass_gain += s_dynbass_smooth_c * (tgt_g - s_dynbass_gain);
            hm_l += s_dynbass_gain * sub_l;
            hm_r += s_dynbass_gain * sub_r;
        }
        process_mixer_sample(hm_l, hm_r, &mx_l, &mx_r);
        if (subsonic_en) {
            mx_l = dc_block_sample(&s_subsonic_dc, mx_l, false);
            mx_r = dc_block_sample(&s_subsonic_dc, mx_r, true);
        }
        apply_limiter_and_ramp(mx_l * vol_cur, mx_r * vol_cur,
                               &fin_l, &fin_r, blk_lim, blk_clip);

        /* Meter true post-DSP output (post-volume, post-limiter, post-soft-clip, pre-dither) */
        float al = fabsf(fin_l);
        float ar = fabsf(fin_r);
        if (al > pk_l) pk_l = al;
        if (ar > pk_r) pk_r = ar;
        sq_l += fin_l * fin_l;
        sq_r += fin_r * fin_r;

        if (fft_cap) {
            s_fft_snap[s_fft_wr++] = 0.5f * (fin_l + fin_r) * (1.0f / FULLSCALE_S24_F);
            if (s_fft_wr >= PEQ_FFT_SIZE) {
                s_fft_wr = 0U;
                fft_cap = false;
                atomic_store_explicit(&s_fft_snap_sr, s_rt_sr, memory_order_relaxed);
                atomic_store_explicit(&s_fft_snap_req, false, memory_order_relaxed);
                atomic_store_explicit(&s_fft_snap_ready, true, memory_order_release);
            }
        }

        bool dither_en = tpdf_en && (al > 0.5f || ar > 0.5f);
        dst_s32[i * 2]     = clamp_s24_to_s32_dither(fin_l, dither_en, &s_dither_rng);
        dst_s32[i * 2 + 1] = clamp_s24_to_s32_dither(fin_r, dither_en, &s_dither_rng);
    }
    *blk_pk_l = pk_l;
    *blk_pk_r = pk_r;
    *blk_sq_l = sq_l;
    *blk_sq_r = sq_r;
}

void peq_dsp_process_interleaved_s24_to_s32(const uint8_t *src_s24_packed, int32_t *dst_s32,
                                            size_t num_frames, float volume_factor)
{
    if (!src_s24_packed || !dst_s32 || num_frames == 0) return;

    consume_pending_updates_core1();

    float blk_pk_l = 0.0f, blk_pk_r = 0.0f;
    float blk_sq_l = 0.0f, blk_sq_r = 0.0f;
    bool  blk_lim = false, blk_clip = false;

    size_t pos = 0;
    while (pos < num_frames) {
        size_t chunk = num_frames - pos;
        if (chunk > FIR_BLOCK_MAX) chunk = FIR_BLOCK_MAX;

        /* Stage 1: Unpack 24-bit + silence detector, then band-major PEQ/Loudness (TPT SVF < 120 Hz + PIE SIMD) */
        for (size_t i = 0; i < chunk; i++) {
            const uint8_t *p = &src_s24_packed[(pos + i) * 6];
            int32_t s24_l = (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)(int8_t)p[2] << 16));
            int32_t s24_r = (int32_t)((uint32_t)p[3] | ((uint32_t)p[4] << 8) | ((uint32_t)(int8_t)p[5] << 16));

            if (s24_l >= -2 && s24_l <= 2 && s24_r >= -2 && s24_r <= 2) {
                s_silence_samples++;
            } else {
                s_silence_samples = 0;
            }

            s_fir_in_l[i] = (float)s24_l;
            s_fir_in_r[i] = (float)s24_r;
        }
        process_peq_loudness_block(chunk);

        process_dsp_chunk_f32_to_s32(chunk, &dst_s32[pos * 2], volume_factor,
                                     &blk_pk_l, &blk_pk_r, &blk_sq_l, &blk_sq_r,
                                     &blk_lim, &blk_clip);
        pos += chunk;
    }

    publish_block_metrics(blk_pk_l, blk_pk_r, blk_sq_l, blk_sq_r, num_frames, blk_lim, blk_clip);
}

void peq_dsp_process_interleaved_s16_to_s32(const int16_t *src_s16, int32_t *dst_s32,
                                            size_t num_frames, float volume_factor)
{
    if (!src_s16 || !dst_s32 || num_frames == 0) return;

    consume_pending_updates_core1();

    float blk_pk_l = 0.0f, blk_pk_r = 0.0f;
    float blk_sq_l = 0.0f, blk_sq_r = 0.0f;
    bool  blk_lim = false, blk_clip = false;

    size_t pos = 0;
    while (pos < num_frames) {
        size_t chunk = num_frames - pos;
        if (chunk > FIR_BLOCK_MAX) chunk = FIR_BLOCK_MAX;

        for (size_t i = 0; i < chunk; i++) {
            int16_t s_l = src_s16[(pos + i) * 2];
            int16_t s_r = src_s16[(pos + i) * 2 + 1];
            if (s_l == 0 && s_r == 0) {
                s_silence_samples++;
            } else {
                s_silence_samples = 0;
            }

            s_fir_in_l[i] = (float)s_l * 256.0f;
            s_fir_in_r[i] = (float)s_r * 256.0f;
        }
        process_peq_loudness_block(chunk);

        process_dsp_chunk_f32_to_s32(chunk, &dst_s32[pos * 2], volume_factor,
                                     &blk_pk_l, &blk_pk_r, &blk_sq_l, &blk_sq_r,
                                     &blk_lim, &blk_clip);
        pos += chunk;
    }

    publish_block_metrics(blk_pk_l, blk_pk_r, blk_sq_l, blk_sq_r, num_frames, blk_lim, blk_clip);
}
