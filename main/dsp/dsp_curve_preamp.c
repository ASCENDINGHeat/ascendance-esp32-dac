#include "dsp_internal.h"

static inline double biquad_mag_sq(const biquad_state_t *bq, double tan_half_w,
                                   double cw, double sw, double c2w, double s2w)
{
    if (biquad_is_passthrough(bq)) {
        return 1.0;
    }
    if (bq->use_svf && bq->svf_a1 > 1e-12f && bq->svf_a2 > 1e-12f) {
        double a1 = (double)bq->svf_a1;
        double g = (double)bq->svf_a2 / a1;
        double k = ((1.0 / a1) - 1.0) / g - g;
        double u = tan_half_w / g;
        double one_minus_u2 = 1.0 - u * u;
        double ku = k * u;
        double nr = (double)bq->svf_m0 * one_minus_u2 + (double)bq->svf_m2;
        double ni = (double)bq->svf_m0 * ku + (double)bq->svf_m1 * u;
        double denom = one_minus_u2 * one_minus_u2 + ku * ku;
        return (denom > 1e-18) ? ((nr * nr + ni * ni) / denom) : 1.0;
    }
    double nr = (double)bq->b0 + (double)bq->b1 * cw + (double)bq->b2 * c2w;
    double ni = -((double)bq->b1 * sw + (double)bq->b2 * s2w);
    double dr = 1.0 + (double)bq->a1 * cw + (double)bq->a2 * c2w;
    double di = -((double)bq->a1 * sw + (double)bq->a2 * s2w);
    double denom = dr * dr + di * di;
    return (denom > 1e-18) ? ((nr * nr + ni * ni) / denom) : 1.0;
}

static double eval_total_mag_sq_at_w(const biquad_state_t *bq_l, int nb_l,
                                     const biquad_state_t *bq_r, int nb_r,
                                     bool linked_equal,
                                     const biquad_state_t *tone_bq, bool tone_en,
                                     const biquad_state_t *loud_bq, bool loud_en,
                                     double w)
{
    double cw = cos(w), sw = sin(w);
    double c2w = 2.0 * cw * cw - 1.0;
    double s2w = 2.0 * sw * cw;
    // Branch on cos(w) >= 0 to avoid 1-cos(w) cancellation near DC and 1+cos(w) near Nyquist
    double tan_half_w = (cw >= 0.0)
        ? (sw / (1.0 + cw))
        : ((sw > 1e-15) ? ((1.0 - cw) / sw) : 1e15);

    double mag_l = 1.0;
    if (bq_l) {
        for (int b = 0; b < nb_l; b++) {
            mag_l *= biquad_mag_sq(&bq_l[b], tan_half_w, cw, sw, c2w, s2w);
        }
    }

    double peak_lr = mag_l;
    if (!linked_equal) {
        double mag_r = 1.0;
        if (bq_r) {
            for (int b = 0; b < nb_r; b++) {
                mag_r *= biquad_mag_sq(&bq_r[b], tan_half_w, cw, sw, c2w, s2w);
            }
        }
        if (mag_r > peak_lr) {
            peak_lr = mag_r;
        }
    }

    double mag_extra = 1.0;
    if (tone_en && tone_bq) {
        mag_extra *= biquad_mag_sq(&tone_bq[0], tan_half_w, cw, sw, c2w, s2w);
        mag_extra *= biquad_mag_sq(&tone_bq[1], tan_half_w, cw, sw, c2w, s2w);
    }
    if (loud_en && loud_bq) {
        mag_extra *= biquad_mag_sq(&loud_bq[0], tan_half_w, cw, sw, c2w, s2w);
        mag_extra *= biquad_mag_sq(&loud_bq[1], tan_half_w, cw, sw, c2w, s2w);
    }

    return peak_lr * mag_extra;
}

float compute_auto_preamp_db(const biquad_state_t *bq_l, int nb_l,
                             const biquad_state_t *bq_r, int nb_r,
                             const biquad_state_t *tone_bq, bool tone_en,
                             const biquad_state_t *loud_bq, bool loud_en,
                             const peq_harmonics_cfg_t *harm,
                             const peq_dsp_pro_cfg_t *pro,
                             bool ab_bypass, float sample_rate)
{
    if (ab_bypass || sample_rate <= 0.0f) {
        return 0.0f;
    }

    bool linked_equal = (bq_l != NULL && bq_r != NULL &&
                         (bq_r == bq_l ||
                          (nb_l > 0 && nb_l == nb_r &&
                           memcmp(bq_l, bq_r, (size_t)nb_l * sizeof(biquad_state_t)) == 0)));
    bool has_r = (!linked_equal && bq_r != NULL && nb_r > 0);

    const int num_pts = 96;
    float log_min = logf(20.0f);
    float max_f = sample_rate * 0.48f;
    if (max_f > 20000.0f) max_f = 20000.0f;
    float log_max = logf(max_f);
    double max_mag_sq = 1.0;

    for (int i = 0; i < num_pts; i++) {
        float t = (float)i / (float)(num_pts - 1);
        float f = expf(log_min + t * (log_max - log_min));
        double w = 2.0 * M_PI * (double)f / (double)sample_rate;
        double total = eval_total_mag_sq_at_w(bq_l, nb_l, bq_r, nb_r, linked_equal,
                                              tone_bq, tone_en, loud_bq, loud_en, w);
        if (total > max_mag_sq) {
            max_mag_sq = total;
        }
    }

    /* Evaluate exact center frequency (and resonant shelf pole angle) of each active band */
    const biquad_state_t *ch_bqs[2] = { bq_l, bq_r };
    const int ch_nbs[2] = { nb_l, nb_r };
    for (int ch = 0; ch < 2; ch++) {
        if (ch == 0 && (!bq_l || nb_l <= 0)) continue;
        if (ch == 1 && !has_r) continue;
        const biquad_state_t *bq = ch_bqs[ch];
        int nb = ch_nbs[ch];
        for (int b = 0; b < nb; b++) {
            if (biquad_is_passthrough(&bq[b])) continue;
            if (bq[b].use_svf) {
                if (bq[b].svf_a1 > 1e-12f && bq[b].svf_a2 > 1e-12f) {
                    double w0 = 2.0 * atan((double)bq[b].svf_a2 / (double)bq[b].svf_a1);
                    if (w0 > 0.0 && w0 < M_PI) {
                        double total = eval_total_mag_sq_at_w(bq_l, nb_l, bq_r, nb_r, linked_equal,
                                                              tone_bq, tone_en, loud_bq, loud_en, w0);
                        if (total > max_mag_sq) {
                            max_mag_sq = total;
                        }
                    }
                }
            } else {
                double one_plus_a2 = 1.0 + (double)bq[b].a2;
                if (fabs(one_plus_a2) > 1e-12) {
                    double cw0 = -(double)bq[b].a1 / one_plus_a2;
                    if (cw0 > 1.0) cw0 = 1.0;
                    else if (cw0 < -1.0) cw0 = -1.0;
                    double w0 = acos(cw0);
                    if (w0 > 0.0 && w0 < M_PI) {
                        double total = eval_total_mag_sq_at_w(bq_l, nb_l, bq_r, nb_r, linked_equal,
                                                              tone_bq, tone_en, loud_bq, loud_en, w0);
                        if (total > max_mag_sq) {
                            max_mag_sq = total;
                        }
                    }
                }
                if (bq[b].a2 > 1e-6f) {
                    double c_pole = -(double)bq[b].a1 / (2.0 * sqrt((double)bq[b].a2));
                    if (c_pole > 1.0) c_pole = 1.0;
                    else if (c_pole < -1.0) c_pole = -1.0;
                    double w_pole = acos(c_pole);
                    if (w_pole > 0.0 && w_pole < M_PI) {
                        double total = eval_total_mag_sq_at_w(bq_l, nb_l, bq_r, nb_r, linked_equal,
                                                              tone_bq, tone_en, loud_bq, loud_en, w_pole);
                        if (total > max_mag_sq) {
                            max_mag_sq = total;
                        }
                    }
                }
            }
        }
    }

    float peak_boost_db = (max_mag_sq > 1.0) ? (10.0f * log10f((float)max_mag_sq)) : 0.0f;

    /* Account for additive harmonic energy when Bass Enhancer / Exciter are active */
    if (harm) {
        if (harm->bass_enabled && harm->bass_amount_pct > 0U) {
            peak_boost_db += 2.5f * ((float)harm->bass_amount_pct / 100.0f);
        }
        if (harm->exciter_enabled && harm->exciter_amount_pct > 0U) {
            peak_boost_db += 1.5f * ((float)harm->exciter_amount_pct / 100.0f);
        }
    }

    /* Account for Dynamic Bass parallel sub-bass boost (up to +6.02 dB at 100%) */
    if (pro && pro->dynamic_bass_enabled && pro->dynamic_bass_amount_pct > 0U) {
        peak_boost_db += 20.0f * log10f(1.0f + (float)pro->dynamic_bass_amount_pct * 0.01f);
    }

    if (peak_boost_db <= 0.05f) {
        return 0.0f;
    }
    float auto_db = -peak_boost_db;
    if (auto_db < -18.0f) auto_db = -18.0f;
    return auto_db;
}

void peq_dsp_eval_curve_db(float *out_db, int num_points, float min_hz, float max_hz)
{
    if (!out_db || num_points <= 0) return;

    taskENTER_CRITICAL(&s_peq_lock);
    int sr = s_sample_rate;
    peq_profile_t prof = s_slots[s_active_preset].left;
    bool ab_bypass = s_ab_bypass;
    peq_loudness_mode_t loud_mode = s_loudness_mode;
    int vol_pct = s_volume_pct;
    int8_t tone_bass_x10 = s_dsp_pro_cfg.tone_bass_db_x10;
    int8_t tone_treb_x10 = s_dsp_pro_cfg.tone_treble_db_x10;
    taskEXIT_CRITICAL(&s_peq_lock);

    if (sr <= 0) sr = 48000;
    /* Static BSS scratch (called exclusively on Core 0 oled_ui_task; avoids stack bloat) */
    static biquad_state_t bq[PEQ_MAX_BANDS];
    static biquad_state_t tone_bq[2];
    static biquad_state_t loud_bq[2];
    float preamp_lin = 1.0f;
    int nb = PEQ_DEFAULT_NUM_BANDS;
    bool flat = true;
    bool tone_en = false;
    bool loud_en = false;

    apply_profile_to_biquads(&prof, (float)sr, ab_bypass, bq, &preamp_lin, &nb, &flat);
    compute_tone_biquads(tone_bass_x10, tone_treb_x10, (float)sr, ab_bypass, tone_bq, &tone_en);
    compute_loudness_biquads(loud_mode, vol_pct, (float)sr, ab_bypass, loud_bq, &loud_en);

    float preamp_db = isfinite(prof.preamp_gain_db) ? prof.preamp_gain_db : 0.0f;
    float log_min = logf((min_hz > 5.0f) ? min_hz : 20.0f);
    float log_max = logf((max_hz < (float)sr * 0.49f) ? max_hz : ((float)sr * 0.49f));

    for (int i = 0; i < num_points; i++) {
        float t = (num_points > 1) ? ((float)i / (float)(num_points - 1)) : 0.0f;
        float f = expf(log_min + t * (log_max - log_min));
        double w = 2.0 * M_PI * (double)f / (double)sr;
        double cw = cos(w), sw = sin(w);
        double c2w = 2.0 * cw * cw - 1.0;
        double s2w = 2.0 * sw * cw;
        double tan_half_w = (cw >= 0.0)
            ? (sw / (1.0 + cw))
            : ((sw > 1e-15) ? ((1.0 - cw) / sw) : 1e15);

        double mag_sq = 1.0;
        for (int b = 0; b < nb; b++) {
            mag_sq *= biquad_mag_sq(&bq[b], tan_half_w, cw, sw, c2w, s2w);
        }
        if (tone_en) {
            mag_sq *= biquad_mag_sq(&tone_bq[0], tan_half_w, cw, sw, c2w, s2w);
            mag_sq *= biquad_mag_sq(&tone_bq[1], tan_half_w, cw, sw, c2w, s2w);
        }
        if (loud_en) {
            mag_sq *= biquad_mag_sq(&loud_bq[0], tan_half_w, cw, sw, c2w, s2w);
            mag_sq *= biquad_mag_sq(&loud_bq[1], tan_half_w, cw, sw, c2w, s2w);
        }
        float db = (mag_sq > 1e-12) ? (10.0f * log10f((float)mag_sq)) : -60.0f;
        out_db[i] = db + preamp_db;
    }
}
