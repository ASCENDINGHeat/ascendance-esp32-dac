#include "ui_oled_internal.h"
#include "ui_ssd1306.h"
#include "dsp_peq.h"

#include <stdio.h>
#include <string.h>
#include <math.h>
#include "esp_dsp.h"

#define OLED_SPEC_BANDS 32

/* Static BSS buffers for Core 0 1024-pt FFT 32-band RTA (off task stack) */
static float s_fft_in[PEQ_FFT_SIZE];
static __attribute__((aligned(16))) float s_fft_cf[PEQ_FFT_SIZE * 2];
static float s_fft_win[PEQ_FFT_SIZE];
static float s_spec_db[OLED_SPEC_BANDS];
static float s_spec_peak_db[OLED_SPEC_BANDS];
static uint8_t s_spec_peak_hold[OLED_SPEC_BANDS];
static bool s_fft_inited = false;

/* Cached PEQ curve response in dB across 128 screen pixels */
static float s_curve_db[OLED_WIDTH];

/* VU Peak-Hold state (in dBFS) */
static float s_vu_hold_db_l = -60.0f;
static float s_vu_hold_db_r = -60.0f;
static int   s_vu_hold_ticks_l = 0;
static int   s_vu_hold_ticks_r = 0;

static void refresh_curve_cache_if_dirty(void)
{
    if (ui_oled_consume_curve_dirty()) {
        peq_dsp_eval_curve_db(s_curve_db, OLED_WIDTH, 20.0f, 20000.0f);
    }
}

static int db_to_curve_y(float db)
{
    // Body area y=12..48 (0 dB centerline at y=30, +/-12 dB -> 1.4 px/dB)
    if (db > 12.5f) db = 12.5f;
    if (db < -12.5f) db = -12.5f;
    int y = 30 - (int)lroundf(db * 1.4f);
    if (y < 12) y = 12;
    if (y > 48) y = 48;
    return y;
}

static void draw_curve_plot(int x0, int width)
{
    refresh_curve_cache_if_dirty();

    // Dotted 0 dB centerline
    for (int x = 0; x < width; x++) {
        if ((x & 3) == 0) {
            oled_draw_pixel(x0 + x, 30, true);
        }
    }

    int prev_y = -1;
    for (int x = 0; x < width; x++) {
        int idx = (width > 1) ? ((x * (OLED_WIDTH - 1)) / (width - 1)) : 0;
        int cy = db_to_curve_y(s_curve_db[idx]);
        if (prev_y < 0) prev_y = cy;
        int y_lo = (prev_y < cy) ? prev_y : cy;
        int y_hi = (prev_y > cy) ? prev_y : cy;
        for (int yy = y_lo; yy <= y_hi; yy++) {
            oled_draw_pixel(x0 + x, yy, true);
        }
        prev_y = cy;
    }
}

static void update_vu_hold(const peq_vu_metrics_t *vu)
{
    if (vu->peak_db_l >= s_vu_hold_db_l) {
        s_vu_hold_db_l = vu->peak_db_l;
        s_vu_hold_ticks_l = 3; // 300 ms hold at 10 FPS
    } else if (s_vu_hold_ticks_l > 0) {
        s_vu_hold_ticks_l--;
    } else {
        s_vu_hold_db_l -= 2.2f;
        if (s_vu_hold_db_l < -60.0f) s_vu_hold_db_l = -60.0f;
    }

    if (vu->peak_db_r >= s_vu_hold_db_r) {
        s_vu_hold_db_r = vu->peak_db_r;
        s_vu_hold_ticks_r = 3;
    } else if (s_vu_hold_ticks_r > 0) {
        s_vu_hold_ticks_r--;
    } else {
        s_vu_hold_db_r -= 2.2f;
        if (s_vu_hold_db_r < -60.0f) s_vu_hold_db_r = -60.0f;
    }
}

static int db_to_bar_px(float db, int max_px)
{
    if (db <= -60.0f) return 0;
    if (db >= 0.0f) return max_px;
    int px = (int)lroundf(((db + 60.0f) / 60.0f) * (float)max_px);
    if (px < 0) px = 0;
    if (px > max_px) px = max_px;
    return px;
}

static void render_vu_body(void)
{
    peq_vu_metrics_t vu;
    peq_dsp_get_vu_metrics(&vu, false);
    update_vu_hold(&vu);

    const int bar_x = 12;
    const int bar_w = 88; // x=12..99

    oled_draw_string(2, 15, "L", false);
    oled_draw_rect(bar_x, 15, bar_w, 8, false, true);
    int rms_w_l = db_to_bar_px(vu.rms_db_l, bar_w - 4);
    int pk_w_l  = db_to_bar_px(vu.peak_db_l, bar_w - 4);
    int hd_x_l  = db_to_bar_px(s_vu_hold_db_l, bar_w - 5);
    if (rms_w_l > 0) oled_draw_rect(bar_x + 2, 17, rms_w_l, 4, true, true);
    if (pk_w_l > rms_w_l) oled_draw_hline(bar_x + 2 + rms_w_l, 19, pk_w_l - rms_w_l, true);
    if (hd_x_l > 0) oled_draw_vline(bar_x + 2 + hd_x_l, 16, 6, true);

    oled_draw_string(2, 26, "R", false);
    oled_draw_rect(bar_x, 26, bar_w, 8, false, true);
    int rms_w_r = db_to_bar_px(vu.rms_db_r, bar_w - 4);
    int pk_w_r  = db_to_bar_px(vu.peak_db_r, bar_w - 4);
    int hd_x_r  = db_to_bar_px(s_vu_hold_db_r, bar_w - 5);
    if (rms_w_r > 0) oled_draw_rect(bar_x + 2, 28, rms_w_r, 4, true, true);
    if (pk_w_r > rms_w_r) oled_draw_hline(bar_x + 2 + rms_w_r, 30, pk_w_r - rms_w_r, true);
    if (hd_x_r > 0) oled_draw_vline(bar_x + 2 + hd_x_r, 27, 6, true);

    if (vu.clip_latched) {
        oled_draw_string(103, 15, "CLIP", true);
    } else if (vu.limiter_active) {
        oled_draw_string(106, 15, "LIM", true);
    } else {
        oled_draw_string(106, 15, "0dB", false);
    }
    oled_draw_string(104, 26, peq_dsp_is_limiter_enabled() ? "L:ON" : "L:--", false);

    // Scale legend & Peak readout
    char db_str[28];
    if (peq_dsp_is_signal_silent()) {
        snprintf(db_str, sizeof(db_str), "SILENCE AUTO-MUTE");
    } else {
        float max_pk = (vu.peak_db_l > vu.peak_db_r) ? vu.peak_db_l : vu.peak_db_r;
        if (max_pk < -90.0f) {
            snprintf(db_str, sizeof(db_str), "-60  -36  -18  -6  0");
        } else {
            snprintf(db_str, sizeof(db_str), "PK:%5.1f  RMS:%5.1f", max_pk,
                     0.5f * (vu.rms_db_l + vu.rms_db_r));
        }
    }
    oled_draw_string(2, 39, db_str, false);
}

static void render_split_body(void)
{
    peq_vu_metrics_t vu;
    peq_dsp_get_vu_metrics(&vu, false);
    update_vu_hold(&vu);

    // Left 94px: Frequency Response Curve
    draw_curve_plot(0, 94);
    oled_draw_vline(95, 12, 37, true);

    // Right 30px (x=98..127): Vertical L & R VU Bars
    const int vh = 26;
    oled_draw_rect(99, 13, 11, vh + 2, false, true);
    oled_draw_rect(114, 13, 11, vh + 2, false, true);

    int rms_hl = db_to_bar_px(vu.rms_db_l, vh - 2);
    int pk_hl  = db_to_bar_px(s_vu_hold_db_l, vh - 2);
    if (rms_hl > 0) {
        oled_draw_rect(101, 13 + vh - rms_hl, 7, rms_hl, true, true);
    }
    if (pk_hl > 0) {
        oled_draw_hline(101, 13 + vh - pk_hl, 7, true);
    }

    int rms_hr = db_to_bar_px(vu.rms_db_r, vh - 2);
    int pk_hr  = db_to_bar_px(s_vu_hold_db_r, vh - 2);
    if (rms_hr > 0) {
        oled_draw_rect(116, 13 + vh - rms_hr, 7, rms_hr, true, true);
    }
    if (pk_hr > 0) {
        oled_draw_hline(116, 13 + vh - pk_hr, 7, true);
    }

    oled_draw_string(102, 42, "L", vu.clip_latched);
    oled_draw_string(117, 42, "R", vu.limiter_active);
}

static void render_spectrum_body(void)
{
    if (!s_fft_inited) {
        dsps_fft2r_init_fc32(NULL, PEQ_FFT_SIZE);
        dsps_wind_hann_f32(s_fft_win, PEQ_FFT_SIZE);
        for (int b = 0; b < OLED_SPEC_BANDS; b++) {
            s_spec_db[b] = -60.0f;
            s_spec_peak_db[b] = -60.0f;
            s_spec_peak_hold[b] = 0;
        }
        s_fft_inited = true;
    }

    int sr = 48000;
    if (peq_dsp_read_fft_snapshot(s_fft_in, &sr)) {
        if (sr <= 0) sr = 48000;
        for (int i = 0; i < PEQ_FFT_SIZE; i++) {
            s_fft_cf[2 * i]     = s_fft_in[i] * s_fft_win[i];
            s_fft_cf[2 * i + 1] = 0.0f;
        }
        dsps_fft2r_fc32(s_fft_cf, PEQ_FFT_SIZE);
        dsps_bit_rev_fc32(s_fft_cf, PEQ_FFT_SIZE);

        /* Group bins 1..511 into 32 log-spaced bands (47 Hz .. 18 kHz) */
        const float f_min = 47.0f;
        const float f_max = fminf(18000.0f, 0.45f * (float)sr);
        const float ratio = powf(f_max / f_min, 1.0f / (float)OLED_SPEC_BANDS);
        const float norm_scale = 4.0f / (float)PEQ_FFT_SIZE; // Hann coherent gain = 0.5, single-sided = 2x
        int prev_hi = 1;

        for (int b = 0; b < OLED_SPEC_BANDS; b++) {
            float f_lo = f_min * powf(ratio, (float)b);
            float f_hi = f_lo * ratio;
            int b0 = (int)lroundf(f_lo * (float)PEQ_FFT_SIZE / (float)sr);
            int b1 = (int)lroundf(f_hi * (float)PEQ_FFT_SIZE / (float)sr);
            if (b0 < prev_hi) b0 = prev_hi;
            if (b0 < 1) b0 = 1;
            if (b1 <= b0) b1 = b0 + 1;
            if (b1 > (PEQ_FFT_SIZE / 2)) b1 = PEQ_FFT_SIZE / 2;
            prev_hi = b1;

            float max_mag2 = 0.0f;
            for (int k = b0; k < b1; k++) {
                float re = s_fft_cf[2 * k];
                float im = s_fft_cf[2 * k + 1];
                float m2 = re * re + im * im;
                if (m2 > max_mag2) max_mag2 = m2;
            }

            float mag = sqrtf(max_mag2) * norm_scale;
            float db = (mag > 1e-4f) ? (20.0f * log10f(mag)) : -60.0f;
            if (db < -60.0f) db = -60.0f;
            if (db > 0.0f) db = 0.0f;

            /* Fast attack, smooth decay */
            if (db > s_spec_db[b]) {
                s_spec_db[b] = 0.70f * db + 0.30f * s_spec_db[b];
            } else {
                s_spec_db[b] = 0.25f * db + 0.75f * s_spec_db[b];
            }

            /* Peak-hold dot with 6-tick (~600 ms) hold */
            if (s_spec_db[b] >= s_spec_peak_db[b]) {
                s_spec_peak_db[b] = s_spec_db[b];
                s_spec_peak_hold[b] = 6;
            } else if (s_spec_peak_hold[b] > 0) {
                s_spec_peak_hold[b]--;
            } else {
                s_spec_peak_db[b] -= 2.5f;
                if (s_spec_peak_db[b] < -60.0f) s_spec_peak_db[b] = -60.0f;
            }
        }
    } else {
        /* Gentle idle decay when no new audio frames arrive */
        for (int b = 0; b < OLED_SPEC_BANDS; b++) {
            s_spec_db[b] -= 3.0f;
            if (s_spec_db[b] < -60.0f) s_spec_db[b] = -60.0f;
            s_spec_peak_db[b] -= 2.0f;
            if (s_spec_peak_db[b] < -60.0f) s_spec_peak_db[b] = -60.0f;
        }
    }

    /* Draw 32 bars across 128 px (3 px bar + 1 px gap), y = 12..48 (36 px height) */
    const int base_y = 48;
    const int max_h = 36;
    for (int b = 0; b < OLED_SPEC_BANDS; b++) {
        int x = b * 4;
        int h = db_to_bar_px(s_spec_db[b], max_h);
        if (h > 0) {
            oled_draw_rect(x, base_y - h, 3, h, true, true);
        }
        int ph = db_to_bar_px(s_spec_peak_db[b], max_h);
        if (ph > 0) {
            oled_draw_hline(x, base_y - ph, 3, true);
        }
    }
}

void ui_oled_render_playback_screen(void)
{
    ui_display_state_t state;
    oled_playback_view_t view = OLED_VIEW_HUD;
    int vol_timeout = 0;
    int vol_val = 0;
    int eq_timeout = 0;
    char eq_name[24];
    ui_oled_get_playback_snapshot(&state, &view, &vol_timeout, &vol_val,
                                  &eq_timeout, eq_name, sizeof(eq_name));

    oled_clear();

    // 1. Header (y: 0..9)
    char header_right[16];
    if (state.is_muted) {
        snprintf(header_right, sizeof(header_right), "MUTED");
    } else {
        snprintf(header_right, sizeof(header_right), "V:%d%%", state.volume);
    }
    int right_x = OLED_WIDTH - (int)strlen(header_right) * 6;
    int max_left_chars = (right_x - 4) / 6;
    if (max_left_chars < 0) max_left_chars = 0;

    const char *mode_s = state.mode_str[0] ? state.mode_str : "USB DAC";
    const char *sr_s = state.sample_rate_str[0] ? state.sample_rate_str : "48.0k";
    char header_left[32];
    snprintf(header_left, sizeof(header_left), "[%s] %s", mode_s, sr_s);
    if ((int)strlen(header_left) > max_left_chars && strcmp(mode_s, "USB DAC") == 0) {
        snprintf(header_left, sizeof(header_left), "[USB] %s", sr_s);
        if ((int)strlen(header_left) > max_left_chars) {
            snprintf(header_left, sizeof(header_left), "[USB]%s", sr_s);
        }
    }
    if ((int)strlen(header_left) > max_left_chars && max_left_chars < (int)sizeof(header_left)) {
        header_left[max_left_chars] = '\0';
    }
    oled_draw_string(0, 0, header_left, false);
    oled_draw_string(right_x, 0, header_right, state.is_muted);

    oled_draw_hline(0, 10, OLED_WIDTH, true);

    // 2. Main Content Body (y: 12..48)
    if (vol_timeout > 0) {
        oled_draw_rect(10, 16, 108, 30, true, false);
        oled_draw_rect(10, 16, 108, 30, false, true);
        char v_str[16];
        snprintf(v_str, sizeof(v_str), "VOLUME: %d%%", vol_val);
        oled_draw_string(24, 20, v_str, false);
        oled_draw_progress_bar(16, 32, 96, 9, vol_val);
    } else if (eq_timeout > 0) {
        oled_draw_rect(10, 16, 108, 30, true, false);
        oled_draw_rect(10, 16, 108, 30, false, true);
        oled_draw_string(19, 20, "<< EQ SLOT >>", false);
        int name_len = (int)strlen(eq_name);
        if (name_len > 17) {
            eq_name[17] = '\0';
            name_len = 17;
        }
        int eq_x = 10 + (108 - name_len * 6) / 2;
        oled_draw_string(eq_x, 32, eq_name, false);
    } else {
        switch (view) {
        case OLED_VIEW_CURVE:
            draw_curve_plot(0, OLED_WIDTH);
            break;
        case OLED_VIEW_VU:
            render_vu_body();
            break;
        case OLED_VIEW_SPLIT:
            render_split_body();
            break;
        case OLED_VIEW_SPECTRUM:
            render_spectrum_body();
            break;
        case OLED_VIEW_HUD:
        default:
            oled_draw_string(2, 16, state.title[0] ? state.title : "ASCENDANCE Hi-Fi", false);
            oled_draw_string(2, 28, state.subtitle[0] ? state.subtitle : "Active", false);
            oled_draw_progress_bar(2, 40, 124, 6, state.volume);
            break;
        }
    }

    // 3. Footer (y: 52..63)
    oled_draw_hline(0, 50, OLED_WIDTH, true);
    char footer_eq[24];
    snprintf(footer_eq, sizeof(footer_eq), "%.14s", state.eq_preset[0] ? state.eq_preset : "Slot 1");
    oled_draw_string(0, 54, footer_eq, false);

    const char *status_str = state.is_muted ? "MUTE" : (state.is_playing ? "PLAY" : "IDLE");
    int status_x = OLED_WIDTH - (int)strlen(status_str) * 6;
    oled_draw_string(status_x, 54, status_str, state.is_muted);

    oled_flush();
}
