#include "dsp_internal.h"


static bool filter_uses_gain(peq_filter_type_t type)
{
    return (type == PEQ_FILTER_PEAKING ||
            type == PEQ_FILTER_LOW_SHELF ||
            type == PEQ_FILTER_HIGH_SHELF);
}

void calculate_biquad(const peq_band_param_t *band, float sample_rate, biquad_state_t *out_bq)
{
    if (!out_bq) return;

    if (!band || !band->enabled || band->type == PEQ_FILTER_BYPASS ||
        !isfinite(sample_rate) || sample_rate <= 0.0f ||
        !isfinite(band->freq_hz) || !isfinite(band->gain_db) || !isfinite(band->q_factor)) {
        set_passthrough_coeffs(out_bq);
        return;
    }

    if (filter_uses_gain(band->type) && fabsf(band->gain_db) < 0.05f) {
        set_passthrough_coeffs(out_bq);
        return;
    }

    double f0 = (double)band->freq_hz;
    double sr = (double)sample_rate;
    if (f0 < 10.0) f0 = 10.0;
    if (f0 >= sr * 0.49) f0 = sr * 0.49;

    double q = (double)band->q_factor;
    if (q < 0.05) q = 0.05;
    if (q > 10.0) q = 10.0;

    double gain_db = (double)band->gain_db;
    if (gain_db < -24.0) gain_db = -24.0;
    if (gain_db > 12.0) gain_db = 12.0;

    double omega = 2.0 * M_PI * f0 / sr;
    double cos_w = cos(omega);
    double sin_w = sin(omega);
    double alpha = sin_w / (2.0 * q);
    double A = pow(10.0, gain_db / 40.0);

    double b0 = 1.0, b1 = 0.0, b2 = 0.0;
    double a0 = 1.0, a1 = 0.0, a2 = 0.0;

    switch (band->type) {
    case PEQ_FILTER_PEAKING:
        b0 = 1.0 + alpha * A;
        b1 = -2.0 * cos_w;
        b2 = 1.0 - alpha * A;
        a0 = 1.0 + alpha / A;
        a1 = -2.0 * cos_w;
        a2 = 1.0 - alpha / A;
        break;

    case PEQ_FILTER_LOW_SHELF: {
        double sqrt_A = sqrt(A);
        b0 = A * ((A + 1.0) - (A - 1.0) * cos_w + 2.0 * sqrt_A * alpha);
        b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cos_w);
        b2 = A * ((A + 1.0) - (A - 1.0) * cos_w - 2.0 * sqrt_A * alpha);
        a0 = (A + 1.0) + (A - 1.0) * cos_w + 2.0 * sqrt_A * alpha;
        a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cos_w);
        a2 = (A + 1.0) + (A - 1.0) * cos_w - 2.0 * sqrt_A * alpha;
        break;
    }

    case PEQ_FILTER_HIGH_SHELF: {
        double sqrt_A = sqrt(A);
        b0 = A * ((A + 1.0) + (A - 1.0) * cos_w + 2.0 * sqrt_A * alpha);
        b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cos_w);
        b2 = A * ((A + 1.0) + (A - 1.0) * cos_w - 2.0 * sqrt_A * alpha);
        a0 = (A + 1.0) - (A - 1.0) * cos_w + 2.0 * sqrt_A * alpha;
        a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cos_w);
        a2 = (A + 1.0) - (A - 1.0) * cos_w - 2.0 * sqrt_A * alpha;
        break;
    }

    case PEQ_FILTER_HIGH_PASS: {
        double cos_half = cos(0.5 * omega);
        double one_plus_cos = 2.0 * cos_half * cos_half;
        b0 = 0.5 * one_plus_cos;
        b1 = -one_plus_cos;
        b2 = 0.5 * one_plus_cos;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cos_w;
        a2 = 1.0 - alpha;
        break;
    }

    case PEQ_FILTER_LOW_PASS: {
        double sin_half = sin(0.5 * omega);
        double one_minus_cos = 2.0 * sin_half * sin_half;
        b0 = 0.5 * one_minus_cos;
        b1 = one_minus_cos;
        b2 = 0.5 * one_minus_cos;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cos_w;
        a2 = 1.0 - alpha;
        break;
    }

    case PEQ_FILTER_NOTCH:
        b0 = 1.0;
        b1 = -2.0 * cos_w;
        b2 = 1.0;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cos_w;
        a2 = 1.0 - alpha;
        break;

    case PEQ_FILTER_BAND_PASS:
        b0 = alpha;
        b1 = 0.0;
        b2 = -alpha;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cos_w;
        a2 = 1.0 - alpha;
        break;

    default:
        set_passthrough_coeffs(out_bq);
        return;
    }

    if (!isfinite(a0) || fabs(a0) < 1e-12) {
        set_passthrough_coeffs(out_bq);
        return;
    }

    double db0 = b0 / a0;
    double db1 = b1 / a0;
    double db2 = b2 / a0;
    double da1 = a1 / a0;
    double da2 = a2 / a0;

    float nb0 = (float)db0;
    float nb1 = (float)db1;
    float nb2 = (float)db2;
    float na1 = (float)da1;
    float na2 = (float)da2;

    if (!isfinite(nb0) || !isfinite(nb1) || !isfinite(nb2) || !isfinite(na1) || !isfinite(na2)) {
        set_passthrough_coeffs(out_bq);
        return;
    }

    out_bq->b0 = nb0;
    out_bq->b1 = nb1;
    out_bq->b2 = nb2;
    out_bq->a1 = na1;
    out_bq->a2 = na2;

    bool use_svf = (band->enabled && band->type != PEQ_FILTER_BYPASS && f0 < 120.0);
    if (use_svf) {
        double g = tan(M_PI * f0 / sr);
        double k = 1.0 / q;
        double m0 = 1.0, m1 = 0.0, m2 = 0.0;

        switch (band->type) {
        case PEQ_FILTER_PEAKING:
            k = 1.0 / (q * A);
            m0 = 1.0;
            m1 = k * (A * A - 1.0);
            m2 = 0.0;
            break;
        case PEQ_FILTER_LOW_SHELF:
            g = g / sqrt(A);
            m0 = 1.0;
            m1 = k * (A - 1.0);
            m2 = A * A - 1.0;
            break;
        case PEQ_FILTER_HIGH_SHELF:
            g = g * sqrt(A);
            m0 = A * A;
            m1 = k * (1.0 - A) * A;
            m2 = 1.0 - A * A;
            break;
        case PEQ_FILTER_HIGH_PASS:
            m0 = 1.0;
            m1 = -k;
            m2 = -1.0;
            break;
        case PEQ_FILTER_LOW_PASS:
            m0 = 0.0;
            m1 = 0.0;
            m2 = 1.0;
            break;
        case PEQ_FILTER_NOTCH:
            m0 = 1.0;
            m1 = -k;
            m2 = 0.0;
            break;
        case PEQ_FILTER_BAND_PASS:
            m0 = 0.0;
            m1 = k;
            m2 = 0.0;
            break;
        default:
            use_svf = false;
            break;
        }

        double svf_a1 = 1.0 / (1.0 + g * (g + k));
        double svf_a2 = g * svf_a1;
        double svf_a3 = g * svf_a2;
        if (use_svf && isfinite(svf_a1) && isfinite(svf_a2) && isfinite(svf_a3) &&
            isfinite(m0) && isfinite(m1) && isfinite(m2)) {
            out_bq->svf_a1 = (float)svf_a1;
            out_bq->svf_a2 = (float)svf_a2;
            out_bq->svf_a3 = (float)svf_a3;
            out_bq->svf_m0 = (float)m0;
            out_bq->svf_m1 = (float)m1;
            out_bq->svf_m2 = (float)m2;
            out_bq->use_svf = true;
            return;
        }
    }

    out_bq->svf_a1 = 0.0f;
    out_bq->svf_a2 = 0.0f;
    out_bq->svf_a3 = 0.0f;
    out_bq->svf_m0 = 1.0f;
    out_bq->svf_m1 = 0.0f;
    out_bq->svf_m2 = 0.0f;
    out_bq->use_svf = false;
}

bool biquad_is_passthrough(const biquad_state_t *bq)
{
    return (bq->b0 == 1.0f && bq->b1 == 0.0f && bq->b2 == 0.0f &&
            bq->a1 == 0.0f && bq->a2 == 0.0f);
}

void compute_loudness_biquads(peq_loudness_mode_t mode, int vol_pct, float sample_rate,
                                     bool ab_bypass, biquad_state_t out_loud[2], bool *out_active)
{
    memset(out_loud, 0, sizeof(biquad_state_t) * 2);
    set_passthrough_coeffs(&out_loud[0]);
    set_passthrough_coeffs(&out_loud[1]);

    if (ab_bypass || mode == PEQ_LOUDNESS_OFF || vol_pct >= 80) {
        if (out_active) *out_active = false;
        return;
    }

    float c = (80.0f - (float)vol_pct) / 60.0f;
    if (c < 0.0f) c = 0.0f;
    if (c > 1.0f) c = 1.0f;

    float max_bass_db = (mode >= PEQ_LOUDNESS_FULL) ? 6.5f : 4.0f;
    float max_treb_db = (mode >= PEQ_LOUDNESS_FULL) ? 2.5f : 1.5f;

    peq_band_param_t bass = {
        .type = PEQ_FILTER_LOW_SHELF,
        .freq_hz = 80.0f,
        .gain_db = max_bass_db * c,
        .q_factor = 0.65f,
        .enabled = true,
    };
    peq_band_param_t treb = {
        .type = PEQ_FILTER_HIGH_SHELF,
        .freq_hz = 10000.0f,
        .gain_db = max_treb_db * c,
        .q_factor = 0.71f,
        .enabled = true,
    };

    calculate_biquad(&bass, sample_rate, &out_loud[0]);
    calculate_biquad(&treb, sample_rate, &out_loud[1]);
    if (out_active) {
        *out_active = (!biquad_is_passthrough(&out_loud[0]) || !biquad_is_passthrough(&out_loud[1]));
    }
}

void compute_tone_biquads(int8_t bass_db_x10, int8_t treble_db_x10, float sample_rate,
                          bool ab_bypass, biquad_state_t out_tone[2], bool *out_active)
{
    memset(out_tone, 0, sizeof(biquad_state_t) * 2);
    set_passthrough_coeffs(&out_tone[0]);
    set_passthrough_coeffs(&out_tone[1]);

    if (ab_bypass) {
        if (out_active) *out_active = false;
        return;
    }

    if (bass_db_x10 < -60) bass_db_x10 = -60;
    if (bass_db_x10 > 60) bass_db_x10 = 60;
    if (treble_db_x10 < -60) treble_db_x10 = -60;
    if (treble_db_x10 > 60) treble_db_x10 = 60;

    if (bass_db_x10 != 0) {
        peq_band_param_t bass = {
            .type = PEQ_FILTER_LOW_SHELF,
            .freq_hz = 100.0f,
            .gain_db = (float)bass_db_x10 * 0.1f,
            .q_factor = 0.71f,
            .enabled = true,
        };
        calculate_biquad(&bass, sample_rate, &out_tone[0]);
    }

    if (treble_db_x10 != 0) {
        peq_band_param_t treb = {
            .type = PEQ_FILTER_HIGH_SHELF,
            .freq_hz = 10000.0f,
            .gain_db = (float)treble_db_x10 * 0.1f,
            .q_factor = 0.71f,
            .enabled = true,
        };
        calculate_biquad(&treb, sample_rate, &out_tone[1]);
    }

    if (out_active) {
        *out_active = (!biquad_is_passthrough(&out_tone[0]) || !biquad_is_passthrough(&out_tone[1]));
    }
}

void apply_profile_to_biquads(const peq_profile_t *prof, float sample_rate, bool ab_bypass,
                                     biquad_state_t *target, float *preamp_lin,
                                     int *out_num_bands, bool *out_is_flat)
{
    memset(target, 0, sizeof(biquad_state_t) * PEQ_MAX_BANDS);

    float preamp = 1.0f;
    if (isfinite(prof->preamp_gain_db)) {
        float lin = powf(10.0f, prof->preamp_gain_db / 20.0f);
        if (isfinite(lin) && lin >= 0.0f) {
            preamp = lin;
        }
    }
    *preamp_lin = preamp;

    int count = (prof->num_bands > 0 && prof->num_bands <= PEQ_MAX_BANDS)
                ? prof->num_bands : PEQ_DEFAULT_NUM_BANDS;
    *out_num_bands = ab_bypass ? 0 : count;

    bool is_flat = (!isfinite(prof->preamp_gain_db) || fabsf(prof->preamp_gain_db) < 1e-4f);
    for (int i = 0; i < PEQ_MAX_BANDS; i++) {
        if (!ab_bypass && i < count) {
            calculate_biquad(&prof->bands[i], sample_rate, &target[i]);
            if (!biquad_is_passthrough(&target[i])) {
                is_flat = false;
            }
        } else {
            set_passthrough_coeffs(&target[i]);
        }
    }
    *out_is_flat = is_flat;
}


void calc_butterworth_lpf(double fc, double sr, biquad_state_t *out)
{
    memset(out, 0, sizeof(*out));
    if (sr <= 0.0 || fc <= 0.0) {
        set_passthrough_coeffs(out);
        return;
    }
    if (fc >= sr * 0.49) fc = sr * 0.49;

    double w = 2.0 * M_PI * fc / sr;
    double cos_w = cos(w);
    double sin_w = sin(w);
    double sin_half = sin(0.5 * w);
    double one_minus_cos = 2.0 * sin_half * sin_half;
    double alpha = sin_w / (2.0 * 0.7071067811865476);
    double a0 = 1.0 + alpha;

    out->b0 = (float)((0.5 * one_minus_cos) / a0);
    out->b1 = (float)(one_minus_cos / a0);
    out->b2 = out->b0;
    out->a1 = (float)((-2.0 * cos_w) / a0);
    out->a2 = (float)((1.0 - alpha) / a0);

    if (fc < 120.0) {
        double g = tan(M_PI * fc / sr);
        double k = 1.4142135623730951; // 1 / 0.70710678...
        double svf_a1 = 1.0 / (1.0 + g * (g + k));
        double svf_a2 = g * svf_a1;
        double svf_a3 = g * svf_a2;
        out->svf_a1 = (float)svf_a1;
        out->svf_a2 = (float)svf_a2;
        out->svf_a3 = (float)svf_a3;
        out->svf_m0 = 0.0f;
        out->svf_m1 = 0.0f;
        out->svf_m2 = 1.0f;
        out->use_svf = true;
    }
}

void calc_butterworth_hpf(double fc, double sr, biquad_state_t *out)
{
    memset(out, 0, sizeof(*out));
    if (sr <= 0.0 || fc <= 0.0) {
        set_passthrough_coeffs(out);
        return;
    }
    if (fc >= sr * 0.49) fc = sr * 0.49;

    double w = 2.0 * M_PI * fc / sr;
    double cos_w = cos(w);
    double sin_w = sin(w);
    double cos_half = cos(0.5 * w);
    double one_plus_cos = 2.0 * cos_half * cos_half;
    double alpha = sin_w / (2.0 * 0.7071067811865476);
    double a0 = 1.0 + alpha;

    out->b0 = (float)((0.5 * one_plus_cos) / a0);
    out->b1 = (float)((-one_plus_cos) / a0);
    out->b2 = out->b0;
    out->a1 = (float)((-2.0 * cos_w) / a0);
    out->a2 = (float)((1.0 - alpha) / a0);
}


