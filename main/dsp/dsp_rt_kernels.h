#pragma once

#include "dsp_internal.h"

/* 13th-order elliptic 2x half-band polyphase allpass coefficients (>94 dB stopband) */
static const float k_hb_a0[HARM_HB_SECTIONS] = { 0.04536216f, 0.33714969f, 0.70806414f };
static const float k_hb_a1[HARM_HB_SECTIONS] = { 0.16808748f, 0.52237785f, 0.89744559f };

static inline int16_t clamp_s16(float val)
{
    if (!isfinite(val)) return 0;
    if (val > 32767.0f) return 32767;
    if (val < -32768.0f) return -32768;
    return (int16_t)roundf(val);
}

static inline float soft_clip_s24(float val, bool *clipped)
{
    if (!isfinite(val)) return 0.0f;
    float av = fabsf(val);
    if (av <= SOFT_KNEE_S24) {
        return val;
    }
    if (av >= FULLSCALE_S24_F) {
        if (clipped) *clipped = true;
    }
    /* Smooth asymptotic tanh-like soft saturation from -0.2 dBFS toward 0 dBFS */
    float span = 8388607.0f - SOFT_KNEE_S24;
    float excess = (av - SOFT_KNEE_S24) / span;
    float compressed = SOFT_KNEE_S24 + span * (excess / (1.0f + excess));
    if (compressed > 8388607.0f) compressed = 8388607.0f;
    return (val >= 0.0f) ? compressed : -compressed;
}

/* Fast Core 1 xorshift32 TPDF dither: triangular PDF in [-1.0, +1.0) LSB at bit 24 */
static inline float tpdf_dither_lsb(uint32_t *rng)
{
    uint32_t x = *rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    uint32_t r1 = x;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *rng = x;
    return ((float)(int32_t)r1 - (float)(int32_t)x) * (1.0f / 4294967296.0f);
}

static inline int32_t clamp_s24_to_s32(float val)
{
    if (!isfinite(val)) return 0;
    if (val > 8388607.0f) return 0x7FFFFF00L;
    if (val < -8388608.0f) return (int32_t)0x80000000UL;
    return (int32_t)((uint32_t)(int32_t)lrintf(val) << 8);
}

static inline int32_t clamp_s24_to_s32_dither(float val, bool apply_dither, uint32_t *rng)
{
    if (!isfinite(val)) return 0;
    if (apply_dither) {
        val += tpdf_dither_lsb(rng);
    }
    return clamp_s24_to_s32(val);
}

/* In-line biquad / Cytomic TPT SVF filter step for single sample */
static inline float biquad_filter_sample(biquad_state_t *bq, float in, float *w1, float *w2)
{
    if (bq->use_svf) {
        float ic1 = *w1;
        float ic2 = *w2;
        float v3 = in - ic2;
        float v1 = bq->svf_a1 * ic1 + bq->svf_a2 * v3;
        float v2 = ic2 + bq->svf_a2 * ic1 + bq->svf_a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        if (fabsf(ic1) < 1e-15f) ic1 = 0.0f;
        if (fabsf(ic2) < 1e-15f) ic2 = 0.0f;
        *w1 = ic1;
        *w2 = ic2;
        return bq->svf_m0 * in + bq->svf_m1 * v1 + bq->svf_m2 * v2;
    }
    float out = bq->b0 * in + *w1;
    *w1 = bq->b1 * in - bq->a1 * out + *w2;
    *w2 = bq->b2 * in - bq->a2 * out;
    if (fabsf(*w1) < 1e-15f) *w1 = 0.0f;
    if (fabsf(*w2) < 1e-15f) *w2 = 0.0f;
    return out;
}

/* Band-major biquad block evaluator:
 * - Sub-bass bands (f0 < 120 Hz): Hardware float32 Cytomic TPT SVF (zero quantization noise, ~8 FMA ops/sample)
 * - Mid/high bands (f0 >= 120 Hz): ESP32-S3 PIE SIMD dsps_biquad_f32 (band-major cache locality)
 */
static inline void run_biquad_block(biquad_state_t *bq, float *buf, size_t len, bool is_right)
{
    if (biquad_is_passthrough(bq)) {
        return;
    }
    if (bq->use_svf) {
        float ic1 = is_right ? bq->w1_r : bq->w1_l;
        float ic2 = is_right ? bq->w2_r : bq->w2_l;
        const float a1 = bq->svf_a1, a2 = bq->svf_a2, a3 = bq->svf_a3;
        const float m0 = bq->svf_m0, m1 = bq->svf_m1, m2 = bq->svf_m2;
        for (size_t i = 0; i < len; i++) {
            float v0 = buf[i];
            float v3 = v0 - ic2;
            float v1 = a1 * ic1 + a2 * v3;
            float v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.0f * v1 - ic1;
            ic2 = 2.0f * v2 - ic2;
            buf[i] = m0 * v0 + m1 * v1 + m2 * v2;
        }
        if (fabsf(ic1) < 1e-15f) ic1 = 0.0f;
        if (fabsf(ic2) < 1e-15f) ic2 = 0.0f;
        if (is_right) {
            bq->w1_r = ic1; bq->w2_r = ic2;
        } else {
            bq->w1_l = ic1; bq->w2_l = ic2;
        }
        return;
    }

    float coef[5] = { bq->b0, bq->b1, bq->b2, bq->a1, bq->a2 };
    float w[2] = { is_right ? bq->w1_r : bq->w1_l, is_right ? bq->w2_r : bq->w2_l };
    dsps_biquad_f32(buf, buf, (int)len, coef, w);
    if (fabsf(w[0]) < 1e-15f) w[0] = 0.0f;
    if (fabsf(w[1]) < 1e-15f) w[1] = 0.0f;
    if (is_right) {
        bq->w1_r = w[0]; bq->w2_r = w[1];
    } else {
        bq->w1_l = w[0]; bq->w2_l = w[1];
    }
}

static inline float dc_block_sample(dc_block_state_t *dc, float in, bool is_right)
{
    float *x1 = is_right ? &dc->x1_r : &dc->x1_l;
    float *y1 = is_right ? &dc->y1_r : &dc->y1_l;
    float out = in - *x1 + dc->r * (*y1);
    *x1 = in;
    *y1 = (fabsf(out) < 1e-15f) ? 0.0f : out;
    return out;
}

static inline float hb_allpass_cascade(float x, float *state, const float *coeffs)
{
    float v = x;
    for (int k = 0; k < HARM_HB_SECTIONS; k++) {
        float t = v - coeffs[k] * state[k];
        float y = coeffs[k] * t + state[k];
        if (fabsf(t) < 1e-15f) t = 0.0f;
        state[k] = t;
        v = y;
    }
    return v;
}

/* Division-free C1-smooth cubic soft saturator: f(0)=0, f'(0)=1, f(±1.5)=±1, f'(±1.5)=0.
 * Zero software fdiv, zero hard-clamp derivative kink, strictly degree-3 band-limited. */
static inline float soft_sat_f(float x)
{
    if (x >= 1.5f) return 1.0f;
    if (x <= -1.5f) return -1.0f;
    return x * (1.0f - (4.0f / 27.0f) * x * x);
}

/* Pure-FPU division-free Bass Enhancer waveshaper (2f + 3f missing-fundamental generator).
 * Input is already LPF'd to <= 150 Hz so 1x rate has zero audible aliasing (< -110 dB). */
static inline float eval_bass_sample(float x)
{
    if (!isfinite(x)) return 0.0f;
    float s = soft_sat_f(x);
    float s2 = s * s;
    float even = s2 * (0.75f - 0.25f * s2);
    float odd  = s * s2 * (0.55f - 0.15f * s2);
    return even + odd;
}

/* Division-free, band-limited FMA polynomial Exciter waveshaper (f(0)=0, f'(0)=0 -> zero comb-filtering).
 * Eliminates all software fdiv instructions and |u|=3 hard-clamp kinks in 2x oversampled path. */
static inline float eval_exciter_sample(peq_exciter_mode_t mode, float x)
{
    if (!isfinite(x)) return 0.0f;
    float s = soft_sat_f(x);
    float s2 = s * s;

    if (mode == PEQ_EXCITER_TUBE) {
        /* Warm 2nd-order even harmonics (C1 smooth, strictly even) */
        return s2 * (0.90f - 0.35f * s2);
    } else if (mode == PEQ_EXCITER_TAPE) {
        /* Smooth 3rd-order odd harmonics (C1 smooth, strictly odd, zero fundamental) */
        return s * s2 * (0.62f - 0.18f * s2);
    } else {
        /* Crisp 2nd + 3rd harmonic sheen (band-limited for 2x oversampling) */
        float even = s2 * (0.65f - 0.25f * s2);
        float odd  = s * s2 * (0.50f - 0.15f * s2);
        return even + odd;
    }
}

static inline float exciter_waveshape_sample(peq_exciter_mode_t mode, float in,
                                             hb_os2x_state_t *os, bool use_oversampling)
{
    if (!use_oversampling) {
        return eval_exciter_sample(mode, in);
    }
    float y0 = hb_allpass_cascade(in, os->up_s0, k_hb_a0);
    float y1 = hb_allpass_cascade(in, os->up_s1, k_hb_a1);
    float w0 = eval_exciter_sample(mode, y0);
    float w1 = eval_exciter_sample(mode, y1);
    return 0.5f * (hb_allpass_cascade(w1, os->dn_s0, k_hb_a0) +
                   hb_allpass_cascade(w0, os->dn_s1, k_hb_a1));
}

static inline void stage_harm_biquad_target(biquad_state_t *tgt, const biquad_state_t *pend,
                                            const biquad_state_t *act, bool reset_states,
                                            bool in_crossfade)
{
    bool prev_svf = in_crossfade ? tgt->use_svf : act->use_svf;
    tgt->b0 = pend->b0;
    tgt->b1 = pend->b1;
    tgt->b2 = pend->b2;
    tgt->a1 = pend->a1;
    tgt->a2 = pend->a2;
    tgt->svf_a1 = pend->svf_a1;
    tgt->svf_a2 = pend->svf_a2;
    tgt->svf_a3 = pend->svf_a3;
    tgt->svf_m0 = pend->svf_m0;
    tgt->svf_m1 = pend->svf_m1;
    tgt->svf_m2 = pend->svf_m2;
    tgt->use_svf = pend->use_svf;

    if (reset_states || (pend->use_svf != prev_svf)) {
        tgt->w1_l = 0.0f;
        tgt->w2_l = 0.0f;
        tgt->w1_r = 0.0f;
        tgt->w2_r = 0.0f;
    } else if (!in_crossfade) {
        tgt->w1_l = act->w1_l;
        tgt->w2_l = act->w2_l;
        tgt->w1_r = act->w1_r;
        tgt->w2_r = act->w2_r;
    }
}

static inline void reset_harm_bass_states(harm_rt_t *rt)
{
    rt->bass_pre_lpf.w1_l = 0.0f;  rt->bass_pre_lpf.w2_l = 0.0f;
    rt->bass_pre_lpf.w1_r = 0.0f;  rt->bass_pre_lpf.w2_r = 0.0f;
    rt->bass_post_lpf.w1_l = 0.0f; rt->bass_post_lpf.w2_l = 0.0f;
    rt->bass_post_lpf.w1_r = 0.0f; rt->bass_post_lpf.w2_r = 0.0f;
    rt->bass_dc.x1_l = 0.0f;       rt->bass_dc.y1_l = 0.0f;
    rt->bass_dc.x1_r = 0.0f;       rt->bass_dc.y1_r = 0.0f;
}

static inline void reset_harm_exc_states(harm_rt_t *rt)
{
    rt->exc_pre_hpf.w1_l = 0.0f;  rt->exc_pre_hpf.w2_l = 0.0f;
    rt->exc_pre_hpf.w1_r = 0.0f;  rt->exc_pre_hpf.w2_r = 0.0f;
    rt->exc_post_hpf.w1_l = 0.0f; rt->exc_post_hpf.w2_l = 0.0f;
    rt->exc_post_hpf.w1_r = 0.0f; rt->exc_post_hpf.w2_r = 0.0f;
    rt->exc_dc.x1_l = 0.0f;       rt->exc_dc.y1_l = 0.0f;
    rt->exc_dc.x1_r = 0.0f;       rt->exc_dc.y1_r = 0.0f;
    memset(&rt->exc_os_l, 0, sizeof(rt->exc_os_l));
    memset(&rt->exc_os_r, 0, sizeof(rt->exc_os_r));
}

static inline void biquad_stage_target_ch(biquad_state_t *dst, const biquad_state_t *src,
                                          const biquad_state_t *act, bool is_right,
                                          bool reset_states, bool in_xfade)
{
    bool prev_svf = in_xfade ? dst->use_svf : act->use_svf;
    dst->b0 = src->b0;         dst->b1 = src->b1;         dst->b2 = src->b2;
    dst->a1 = src->a1;         dst->a2 = src->a2;
    dst->svf_a1 = src->svf_a1; dst->svf_a2 = src->svf_a2; dst->svf_a3 = src->svf_a3;
    dst->svf_m0 = src->svf_m0; dst->svf_m1 = src->svf_m1; dst->svf_m2 = src->svf_m2;
    dst->use_svf = src->use_svf;

    bool mode_changed = (src->use_svf != prev_svf);
    if (reset_states || mode_changed) {
        if (is_right) {
            dst->w1_r = 0.0f; dst->w2_r = 0.0f;
        } else {
            dst->w1_l = 0.0f; dst->w2_l = 0.0f;
        }
    } else if (!in_xfade) {
        if (is_right) {
            dst->w1_r = act->w1_r; dst->w2_r = act->w2_r;
        } else {
            dst->w1_l = act->w1_l; dst->w2_l = act->w2_l;
        }
    }
}

static inline void process_harm_rt_sample(harm_rt_t *rt, float in_l, float in_r,
                                          float inv_fs, float fs,
                                          float *out_l_ptr, float *out_r_ptr)
{
    if (!rt->bass_active && !rt->exc_active) {
        *out_l_ptr = in_l;
        *out_r_ptr = in_r;
        return;
    }

    float x_l = in_l * inv_fs;
    float x_r = in_r * inv_fs;
    float add_l = 0.0f;
    float add_r = 0.0f;

    if (rt->bass_active) {
        float pre_l = biquad_filter_sample(&rt->bass_pre_lpf, x_l,
                                           &rt->bass_pre_lpf.w1_l, &rt->bass_pre_lpf.w2_l);
        float pre_r = biquad_filter_sample(&rt->bass_pre_lpf, x_r,
                                           &rt->bass_pre_lpf.w1_r, &rt->bass_pre_lpf.w2_r);
        float ws_l = eval_bass_sample(pre_l);
        float ws_r = eval_bass_sample(pre_r);
        float post_l = biquad_filter_sample(&rt->bass_post_lpf, ws_l,
                                            &rt->bass_post_lpf.w1_l, &rt->bass_post_lpf.w2_l);
        float post_r = biquad_filter_sample(&rt->bass_post_lpf, ws_r,
                                            &rt->bass_post_lpf.w1_r, &rt->bass_post_lpf.w2_r);
        float dc_l = dc_block_sample(&rt->bass_dc, post_l, false);
        float dc_r = dc_block_sample(&rt->bass_dc, post_r, true);
        add_l += rt->bass_mix * dc_l;
        add_r += rt->bass_mix * dc_r;
    }

    if (rt->exc_active) {
        peq_exciter_mode_t mode = ((uint32_t)rt->exc_mode < (uint32_t)PEQ_EXCITER_MODE_COUNT)
                                  ? rt->exc_mode : PEQ_EXCITER_TUBE;
        float pre_l = biquad_filter_sample(&rt->exc_pre_hpf, x_l,
                                           &rt->exc_pre_hpf.w1_l, &rt->exc_pre_hpf.w2_l);
        float pre_r = biquad_filter_sample(&rt->exc_pre_hpf, x_r,
                                           &rt->exc_pre_hpf.w1_r, &rt->exc_pre_hpf.w2_r);
        float ws_l = exciter_waveshape_sample(mode, pre_l,
                                              &rt->exc_os_l, rt->use_oversampling);
        float ws_r = exciter_waveshape_sample(mode, pre_r,
                                              &rt->exc_os_r, rt->use_oversampling);
        float post_l = biquad_filter_sample(&rt->exc_post_hpf, ws_l,
                                            &rt->exc_post_hpf.w1_l, &rt->exc_post_hpf.w2_l);
        float post_r = biquad_filter_sample(&rt->exc_post_hpf, ws_r,
                                            &rt->exc_post_hpf.w1_r, &rt->exc_post_hpf.w2_r);
        float dc_l = dc_block_sample(&rt->exc_dc, post_l, false);
        float dc_r = dc_block_sample(&rt->exc_dc, post_r, true);
        add_l += rt->exc_mix * dc_l;
        add_r += rt->exc_mix * dc_r;
    }

    *out_l_ptr = in_l + add_l * fs;
    *out_r_ptr = in_r + add_r * fs;
}

static inline void eval_mixer_rt_sample(const mixer_rt_t *rt, mixer_cf_state_t *cf,
                                        float in_l, float in_r,
                                        float *out_l_ptr, float *out_r_ptr)
{
    if (rt->identity) {
        *out_l_ptr = in_l;
        *out_r_ptr = in_r;
        return;
    }

    float mx_l = rt->m_ll * in_l + rt->m_rl * in_r;
    float mx_r = rt->m_lr * in_l + rt->m_rr * in_r;

    if (rt->crossfeed_en) {
        cf->delay_l[cf->idx] = mx_l;
        cf->delay_r[cf->idx] = mx_r;
        int read_idx = (cf->idx + CROSSFEED_MAX_DELAY - rt->cf_delay_samples) & (CROSSFEED_MAX_DELAY - 1);
        float del_l = cf->delay_l[read_idx];
        float del_r = cf->delay_r[read_idx];
        cf->idx = (cf->idx + 1) & (CROSSFEED_MAX_DELAY - 1);

        float a = rt->cf_alpha;
        cf->lp_l = (1.0f - a) * del_l + a * cf->lp_l;
        cf->lp_r = (1.0f - a) * del_r + a * cf->lp_r;
        if (fabsf(cf->lp_l) < 1e-15f) cf->lp_l = 0.0f;
        if (fabsf(cf->lp_r) < 1e-15f) cf->lp_r = 0.0f;

        mx_l += rt->crossfeed_gain * cf->lp_r;
        mx_r += rt->crossfeed_gain * cf->lp_l;
    }

    *out_l_ptr = mx_l;
    *out_r_ptr = mx_r;
}
