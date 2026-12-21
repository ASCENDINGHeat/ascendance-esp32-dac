#include "ui_oled_internal.h"
#include "ui_ssd1306.h"

#include <stdio.h>
#include <string.h>
#include <math.h>

static int menu_page_item_count(ui_menu_page_t page)
{
    switch (page) {
    case MENU_PAGE_EQ:         return MENU_EQ_COUNT;
    case MENU_PAGE_TONE_DSP:   return MENU_TONE_COUNT;
    case MENU_PAGE_OUTPUT_SYS: return MENU_SYS_COUNT;
    case MENU_PAGE_ROOT:
    default:                   return MENU_ROOT_COUNT;
    }
}

static const char *menu_page_title(ui_menu_page_t page)
{
    switch (page) {
    case MENU_PAGE_EQ:         return "< EQ & PRESETS >";
    case MENU_PAGE_TONE_DSP:   return "< TONE & DSP >";
    case MENU_PAGE_OUTPUT_SYS: return "< OUTPUT & SYS >";
    case MENU_PAGE_ROOT:
    default:                   return "== MAIN MENU ==";
    }
}

static void format_signed_db_x10(int8_t db_x10, char *out, size_t sz)
{
    if (db_x10 == 0) {
        snprintf(out, sz, "0.0dB");
    } else {
        int mag = (db_x10 < 0) ? -db_x10 : db_x10;
        snprintf(out, sz, "%c%d.%ddB", (db_x10 > 0) ? '+' : '-', mag / 10, mag % 10);
    }
}

static void format_menu_item_label(ui_menu_page_t page, int item_idx, const ui_menu_state_t *m, char *buf, size_t sz)
{
    static const char *const k_xf_names[4]   = { "Off", "CM", "JM", "JM+" };
    static const char *const k_loud_names[3] = { "Off", "Mild", "Full" };
    static const char *const k_view_names[5] = { "Classic", "Curve", "VU", "Split", "Spectrum" };
    static const char *const k_exc_names[PEQ_EXCITER_MODE_COUNT] = { "Tube", "Tape", "Air" };
    static const char *const k_trim_names[4] = { "0dB", "-6dB", "-12dB", "-18dB" };

    switch (page) {
    case MENU_PAGE_ROOT:
        switch (item_idx) {
        case MENU_ROOT_EQ_PRESETS:
            snprintf(buf, sz, "EQ & Presets       >");
            break;
        case MENU_ROOT_TONE_DSP:
            snprintf(buf, sz, "Tone & DSP         >");
            break;
        case MENU_ROOT_OUTPUT_SYS:
            snprintf(buf, sz, "Output & Sys       >");
            break;
        case MENU_ROOT_SAVE_DAC:
            snprintf(buf, sz, "%s", m->has_unsaved_changes ? "Save to DAC *" : "Save to DAC");
            break;
        case MENU_ROOT_EXIT:
            snprintf(buf, sz, "Exit Menu");
            break;
        default:
            snprintf(buf, sz, " ");
            break;
        }
        break;

    case MENU_PAGE_EQ:
        switch (item_idx) {
        case MENU_EQ_ADJUST:
            snprintf(buf, sz, "Live EQ Adjust     >");
            break;
        case MENU_EQ_PRESET:
            snprintf(buf, sz, "Slot:%.15s", m->current_preset[0] ? m->current_preset : "Slot 1");
            break;
        case MENU_EQ_AB_BYPASS:
            snprintf(buf, sz, "A/B:%s", m->ab_bypass ? "Bypass" : "Active");
            break;
        case MENU_EQ_PREAMP:
            snprintf(buf, sz, "Preamp:%.1fdB", m->preamp_gain_db);
            break;
        case MENU_EQ_AUTO_PREAMP:
            snprintf(buf, sz, "AutoPreamp:%s", m->auto_preamp_enabled ? "On" : "Off");
            break;
        case MENU_EQ_BACK:
            snprintf(buf, sz, "< Back");
            break;
        default:
            snprintf(buf, sz, " ");
            break;
        }
        break;

    case MENU_PAGE_TONE_DSP: {
        char db_str[10];
        switch (item_idx) {
        case MENU_TONE_BASS:
            format_signed_db_x10(m->tone_bass_db_x10, db_str, sizeof(db_str));
            snprintf(buf, sz, "Tone Bass:%s", db_str);
            break;
        case MENU_TONE_TREBLE:
            format_signed_db_x10(m->tone_treble_db_x10, db_str, sizeof(db_str));
            snprintf(buf, sz, "Tone Treble:%s", db_str);
            break;
        case MENU_TONE_BASS_ENH:
            snprintf(buf, sz, "Bass Enh:%s", m->bass_enabled ? "On" : "Off");
            break;
        case MENU_TONE_EXCITER:
            snprintf(buf, sz, "Exciter:%s",
                     m->exciter_enabled ? k_exc_names[(m->exciter_mode < PEQ_EXCITER_MODE_COUNT) ? m->exciter_mode : 0] : "Off");
            break;
        case MENU_TONE_DYN_BASS:
            snprintf(buf, sz, "Dyn Bass:%s", m->dynamic_bass_enabled ? "On" : "Off");
            break;
        case MENU_TONE_LOUDNESS:
            snprintf(buf, sz, "Loudness:%s",
                     k_loud_names[(m->loudness_mode < 3) ? m->loudness_mode : 0]);
            break;
        case MENU_TONE_CROSSFEED:
            snprintf(buf, sz, "Crossfeed:%s",
                     k_xf_names[(m->crossfeed_level < 4) ? m->crossfeed_level : 0]);
            break;
        case MENU_TONE_LIMITER:
            snprintf(buf, sz, "Limiter:%s", m->limiter_enabled ? "On" : "Off");
            break;
        case MENU_TONE_BACK:
            snprintf(buf, sz, "< Back");
            break;
        default:
            snprintf(buf, sz, " ");
            break;
        }
        break;
    }

    case MENU_PAGE_OUTPUT_SYS:
        switch (item_idx) {
        case MENU_SYS_OUT_TRIM:
            snprintf(buf, sz, "Out Trim:%s",
                     k_trim_names[(m->output_trim_level < 4) ? m->output_trim_level : 0]);
            break;
        case MENU_SYS_VOL_TAPER:
            snprintf(buf, sz, "Vol Taper:%s", m->vol_taper_log ? "Log" : "Std");
            break;
        case MENU_SYS_SUBSONIC:
            snprintf(buf, sz, "Subsonic:%s", m->subsonic_enabled ? "On" : "Off");
            break;
        case MENU_SYS_OLED_VIEW:
            snprintf(buf, sz, "OLED View:%s",
                     k_view_names[(m->oled_view < 5) ? m->oled_view : 0]);
            break;
        case MENU_SYS_AUDIO_SRC:
            snprintf(buf, sz, "Input:%.14s", m->current_source[0] ? m->current_source : "USB DAC");
            break;
        case MENU_SYS_BACK:
            snprintf(buf, sz, "< Back");
            break;
        default:
            snprintf(buf, sz, " ");
            break;
        }
        break;

    default:
        snprintf(buf, sz, " ");
        break;
    }
}

void ui_oled_render_menu_screen(void)
{
    ui_menu_state_t menu;
    ui_oled_get_menu_snapshot(&menu);

    oled_clear();

    // 1. Header (y: 0..9) — centered title (<= 16 chars)
    const char *title = menu_page_title(menu.page);
    int title_w = (int)strlen(title) * 6;
    int title_x = (OLED_WIDTH - title_w) / 2;
    if (title_x < 0) title_x = 0;
    oled_draw_string(title_x, 0, title, false);
    oled_draw_hline(0, 10, OLED_WIDTH, true);

    // 2. Menu items (Visible window of 4 items, all <= 20 chars at x = 2)
    int item_count = menu_page_item_count(menu.page);
    int top_idx = 0;
    if (item_count > 4 && menu.selected_idx >= 3) {
        top_idx = menu.selected_idx - 2;
        if (top_idx > item_count - 4) {
            top_idx = item_count - 4;
        }
    }

    char line_buf[32];
    for (int i = 0; i < 4; i++) {
        int item_idx = top_idx + i;
        if (item_idx >= item_count) break;

        format_menu_item_label(menu.page, item_idx, &menu, line_buf, sizeof(line_buf));

        bool is_selected = (item_idx == menu.selected_idx);
        int y_pos = 13 + (i * 9);
        if (is_selected) {
            oled_draw_rect(0, y_pos - 1, OLED_WIDTH, 9, true, true);
            oled_draw_string(2, y_pos, line_buf, true);
        } else {
            oled_draw_string(2, y_pos, line_buf, false);
        }
    }

    // 3. Footer (y: 52..63) — <= 19 chars at x = 2
    oled_draw_hline(0, 50, OLED_WIDTH, true);
    oled_draw_string(2, 54,
                     (menu.page == MENU_PAGE_ROOT) ? "Turn:Move  Click:OK" : "B1:Back    Click:OK",
                     false);

    oled_flush();
}

void ui_oled_render_eq_adjust_screen(void)
{
    ui_eq_adjust_state_t eq;
    ui_oled_get_eq_snapshot(&eq);

    oled_clear();

    // 1. Header (y: 0..8): "BND:[3]/5  [PEAK]"
    char band_str[8];
    snprintf(band_str, sizeof(band_str), "[%d]", eq.active_band + 1);
    char total_str[8];
    snprintf(total_str, sizeof(total_str), "/%d", eq.num_bands);

    oled_draw_string(2, 0, "BND:", false);
    bool bnd_sel = (eq.cursor == EQ_CURSOR_BAND);
    oled_draw_string(26, 0, band_str, bnd_sel);
    oled_draw_string(26 + (int)strlen(band_str) * 6, 0, total_str, false);

    const char *type_str = "PEAK";
    if (eq.band.type == PEQ_FILTER_LOW_SHELF) type_str = "L-SH";
    else if (eq.band.type == PEQ_FILTER_HIGH_SHELF) type_str = "H-SH";
    else if (eq.band.type == PEQ_FILTER_HIGH_PASS) type_str = "HPF ";
    else if (eq.band.type == PEQ_FILTER_LOW_PASS) type_str = "LPF ";
    else if (eq.band.type == PEQ_FILTER_NOTCH) type_str = "NTCH";
    else if (eq.band.type == PEQ_FILTER_BAND_PASS) type_str = "BPF ";
    else if (eq.band.type == PEQ_FILTER_BYPASS) type_str = "BYP ";

    char type_box[12];
    snprintf(type_box, sizeof(type_box), "[%s]", type_str);
    bool type_sel = (eq.cursor == EQ_CURSOR_TYPE);
    oled_draw_string(80, 0, type_box, type_sel);

    oled_draw_hline(0, 9, OLED_WIDTH, true);

    // 2. Frequency (y: 11..19): "FREQ:  0 1 0 0 0  Hz"
    int f_int = (int)roundf(eq.band.freq_hz);
    if (f_int < 20) f_int = 20;
    if (f_int > 20000) f_int = 20000;
    int f_10k = (f_int / 10000) % 10;
    int f_1k  = (f_int / 1000) % 10;
    int f_100 = (f_int / 100) % 10;
    int f_10  = (f_int / 10) % 10;
    int f_1   = f_int % 10;

    oled_draw_string(2, 11, "FREQ:", false);
    oled_draw_char(38, 11, '0' + f_10k, eq.cursor == EQ_CURSOR_FREQ_10K);
    oled_draw_char(46, 11, '0' + f_1k,  eq.cursor == EQ_CURSOR_FREQ_1K);
    oled_draw_char(54, 11, '0' + f_100, eq.cursor == EQ_CURSOR_FREQ_100);
    oled_draw_char(62, 11, '0' + f_10,  eq.cursor == EQ_CURSOR_FREQ_10);
    oled_draw_char(70, 11, '0' + f_1,   eq.cursor == EQ_CURSOR_FREQ_1);
    oled_draw_string(82, 11, "Hz", false);

    // 3. Gain (y: 21..29): "GAIN:  + 0 4 . 5  dB"
    float g = eq.band.gain_db;
    if (g < -24.0f) g = -24.0f;
    if (g > 12.0f) g = 12.0f;
    int g_x10 = (int)roundf(fabsf(g) * 10.0f);
    char g_sign = (g_x10 == 0 || g >= 0.0f) ? '+' : '-';
    int g_tens = (g_x10 / 100) % 10;
    int g_ones = (g_x10 / 10) % 10;
    int g_dec  = g_x10 % 10;

    oled_draw_string(2, 21, "GAIN:", false);
    oled_draw_char(38, 21, g_sign,       eq.cursor == EQ_CURSOR_GAIN_SIGN);
    oled_draw_char(46, 21, '0' + g_tens, eq.cursor == EQ_CURSOR_GAIN_10);
    oled_draw_char(54, 21, '0' + g_ones, eq.cursor == EQ_CURSOR_GAIN_1);
    oled_draw_char(60, 21, '.',          false);
    oled_draw_char(66, 21, '0' + g_dec,  eq.cursor == EQ_CURSOR_GAIN_DEC);
    oled_draw_string(82, 21, "dB", false);

    // 4. Q Factor (y: 31..39): "Q   :  1 . 4 1" or "1 0 . 0 0"
    float q = eq.band.q_factor;
    if (q < 0.10f) q = 0.10f;
    if (q > 10.00f) q = 10.00f;
    int q_x100 = (int)roundf(q * 100.0f);
    int q_tens = q_x100 / 1000;
    int q_ones = (q_x100 / 100) % 10;
    int q_dec1 = (q_x100 / 10) % 10;
    int q_dec2 = q_x100 % 10;

    oled_draw_string(2, 31, "Q   :", false);
    oled_draw_char(40, 31, q_tens ? ('0' + q_tens) : ' ', eq.cursor == EQ_CURSOR_Q_INT && q_tens > 0);
    oled_draw_char(46, 31, '0' + q_ones, eq.cursor == EQ_CURSOR_Q_INT);
    oled_draw_char(54, 31, '.',          false);
    oled_draw_char(60, 31, '0' + q_dec1, eq.cursor == EQ_CURSOR_Q_DEC1);
    oled_draw_char(68, 31, '0' + q_dec2, eq.cursor == EQ_CURSOR_Q_DEC2);

    // 5. Hint text (y: 41..48)
    oled_draw_string(2, 42, "< >:Move  Turn:0-9", false);

    // 6. Action Toolbar (y: 52..63) — 91 + 36 = 127 < 128 px
    oled_draw_hline(0, 50, OLED_WIDTH, true);
    oled_draw_string(1,  53, "[+B]",   eq.cursor == EQ_CURSOR_ACTION_ADD);
    oled_draw_string(27, 53, "[-B]",   eq.cursor == EQ_CURSOR_ACTION_DEL);
    oled_draw_string(53, 53, "[SAVE]", eq.cursor == EQ_CURSOR_ACTION_SAVE);
    oled_draw_string(91, 53, "[EXIT]", eq.cursor == EQ_CURSOR_ACTION_EXIT);

    // 7. Saved notification overlay popup
    if (eq.saved_notification) {
        oled_draw_rect(14, 18, 100, 26, true, false); // clear black box
        oled_draw_rect(14, 18, 100, 26, false, true); // white border
        oled_draw_string(25, 27, "SAVED TO DAC!", false);
    }

    oled_flush();
}
