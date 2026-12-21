#include "ui_ctrl.h"

#include "esp_log.h"
#include "dsp_peq.h"
#include "ui_oled.h"

#define TAG "UI_EQ_EDIT"

static ui_eq_adjust_state_t s_eq_adjust_state;
static peq_profile_t s_revert_profile_snapshot;
static int s_saved_popup_ticks = 0;

void ui_eq_editor_enter(void)
{
    char pname[24];
    peq_preset_id_t active_id = peq_dsp_get_current_preset(pname);

    // Save snapshot of active slot for cancellation / revert
    peq_dsp_get_profile(active_id, &s_revert_profile_snapshot);

    peq_profile_t cur_prof;
    peq_dsp_get_profile(active_id, &cur_prof);

    s_eq_adjust_state.active_band = 0;
    s_eq_adjust_state.num_bands = cur_prof.num_bands;
    s_eq_adjust_state.cursor = EQ_CURSOR_FREQ_1K;
    s_eq_adjust_state.band = cur_prof.bands[0];
    s_eq_adjust_state.saved_notification = false;
    s_saved_popup_ticks = 0;

    oled_display_set_ui_mode(UI_MODE_EQ_ADJUST);
    oled_display_update_eq_adjust(&s_eq_adjust_state);
    ESP_LOGI(TAG, "Entered Live EQ Adjust mode on slot %d (\"%s\", Bands: %d).",
             (int)active_id, pname, cur_prof.num_bands);
}

static void trigger_eq_saved_notification(void)
{
    peq_preset_id_t active_id = peq_dsp_get_current_preset(NULL);
    peq_dsp_save_user_profile_nvs();
    oled_display_set_unsaved_dirty(false);
    peq_dsp_get_profile(active_id, &s_revert_profile_snapshot);
    s_eq_adjust_state.saved_notification = true;
    s_saved_popup_ticks = 15;
    oled_display_update_eq_adjust(&s_eq_adjust_state);
    ESP_LOGI(TAG, "PEQ Slot %d Profile saved to NVS.", (int)active_id);
}

static void cancel_and_revert_eq(void)
{
    ESP_LOGI(TAG, "Cancelling EQ adjustments and reverting to pre-edit snapshot...");
    for (int i = 0; i < s_revert_profile_snapshot.num_bands; i++) {
        peq_dsp_update_user_band(i, &s_revert_profile_snapshot.bands[i]);
    }
    peq_dsp_set_band_count(s_revert_profile_snapshot.num_bands);
    peq_dsp_set_preamp(s_revert_profile_snapshot.preamp_gain_db);
    oled_display_invalidate_curve();

    ui_ctrl_exit_to_playback_mode();
}

static void eq_editor_add_band(void)
{
    peq_profile_t prof;
    peq_dsp_get_profile(peq_dsp_get_current_preset(NULL), &prof);
    if (prof.num_bands < PEQ_MAX_BANDS) {
        int new_idx = prof.num_bands;
        peq_band_param_t new_b = {
            .type = PEQ_FILTER_PEAKING,
            .freq_hz = 1000.0f,
            .gain_db = 0.0f,
            .q_factor = 1.0f,
            .enabled = true,
        };
        peq_dsp_update_user_band(new_idx, &new_b);
        peq_dsp_set_band_count(new_idx + 1);
        oled_display_set_unsaved_dirty(true);

        s_eq_adjust_state.active_band = new_idx;
        s_eq_adjust_state.num_bands = new_idx + 1;
        s_eq_adjust_state.band = new_b;
        s_eq_adjust_state.cursor = EQ_CURSOR_FREQ_1K;
        oled_display_update_eq_adjust(&s_eq_adjust_state);
    }
}

static void eq_editor_remove_band(void)
{
    peq_profile_t prof;
    peq_preset_id_t active_id = peq_dsp_get_current_preset(NULL);
    peq_dsp_get_profile(active_id, &prof);
    if (prof.num_bands > 1) {
        int act = s_eq_adjust_state.active_band;
        for (int i = act; i < prof.num_bands - 1; i++) {
            prof.bands[i] = prof.bands[i + 1];
            peq_dsp_update_user_band(i, &prof.bands[i]);
        }
        int new_total = prof.num_bands - 1;
        peq_dsp_set_band_count(new_total);
        oled_display_set_unsaved_dirty(true);

        if (act >= new_total) {
            act = new_total - 1;
        }
        peq_dsp_get_profile(active_id, &prof);
        s_eq_adjust_state.active_band = act;
        s_eq_adjust_state.num_bands = new_total;
        s_eq_adjust_state.band = prof.bands[act];
        oled_display_update_eq_adjust(&s_eq_adjust_state);
    }
}

static void eq_adjust_apply_band_edit(bool promote_bypass_to_peaking)
{
    if (promote_bypass_to_peaking && s_eq_adjust_state.band.type == PEQ_FILTER_BYPASS) {
        s_eq_adjust_state.band.type = PEQ_FILTER_PEAKING;
    }
    s_eq_adjust_state.band.enabled = true;
    peq_dsp_update_user_band(s_eq_adjust_state.active_band, &s_eq_adjust_state.band);
    oled_display_set_unsaved_dirty(true);
    oled_display_update_eq_adjust(&s_eq_adjust_state);
}

void ui_eq_editor_handle_event(const control_event_t *evt)
{
    switch (evt->type) {
    case CONTROL_EVT_BTN2_CLICK: {
        // Button 2 (►): Move cursor to the right
        s_eq_adjust_state.cursor = (eq_cursor_pos_t)((s_eq_adjust_state.cursor + 1) % EQ_CURSOR_COUNT);
        oled_display_update_eq_adjust(&s_eq_adjust_state);
        break;
    }
    case CONTROL_EVT_BTN1_CLICK: {
        // Button 1 (◄): Move cursor to the left
        s_eq_adjust_state.cursor = (eq_cursor_pos_t)((s_eq_adjust_state.cursor + EQ_CURSOR_COUNT - 1) % EQ_CURSOR_COUNT);
        oled_display_update_eq_adjust(&s_eq_adjust_state);
        break;
    }
    case CONTROL_EVT_BTN2_DOUBLE_CLICK: {
        // Shortcut: Add Band
        eq_editor_add_band();
        break;
    }
    case CONTROL_EVT_BTN1_DOUBLE_CLICK: {
        // Shortcut: Remove Band
        eq_editor_remove_band();
        break;
    }
    case CONTROL_EVT_ENC_LONG_PRESS: {
        // Instant Save to NVS
        trigger_eq_saved_notification();
        break;
    }
    case CONTROL_EVT_BTN1_LONG_PRESS: {
        // Instant Cancel & Revert
        cancel_and_revert_eq();
        break;
    }
    case CONTROL_EVT_ENC_CLICK: {
        // Switch / Select
        switch (s_eq_adjust_state.cursor) {
        case EQ_CURSOR_ACTION_ADD:
            eq_editor_add_band();
            break;
        case EQ_CURSOR_ACTION_DEL:
            eq_editor_remove_band();
            break;
        case EQ_CURSOR_ACTION_SAVE:
            trigger_eq_saved_notification();
            break;
        case EQ_CURSOR_ACTION_EXIT:
            ui_ctrl_exit_to_playback_mode();
            break;
        case EQ_CURSOR_BAND:
        case EQ_CURSOR_TYPE:
            s_eq_adjust_state.cursor = EQ_CURSOR_FREQ_1K;
            oled_display_update_eq_adjust(&s_eq_adjust_state);
            break;
        case EQ_CURSOR_FREQ_10K:
        case EQ_CURSOR_FREQ_1K:
        case EQ_CURSOR_FREQ_100:
        case EQ_CURSOR_FREQ_10:
        case EQ_CURSOR_FREQ_1:
            s_eq_adjust_state.cursor = EQ_CURSOR_GAIN_1;
            oled_display_update_eq_adjust(&s_eq_adjust_state);
            break;
        case EQ_CURSOR_GAIN_SIGN:
        case EQ_CURSOR_GAIN_10:
        case EQ_CURSOR_GAIN_1:
        case EQ_CURSOR_GAIN_DEC:
            s_eq_adjust_state.cursor = EQ_CURSOR_Q_DEC1;
            oled_display_update_eq_adjust(&s_eq_adjust_state);
            break;
        case EQ_CURSOR_Q_INT:
        case EQ_CURSOR_Q_DEC1:
        case EQ_CURSOR_Q_DEC2:
            s_eq_adjust_state.cursor = EQ_CURSOR_ACTION_SAVE;
            oled_display_update_eq_adjust(&s_eq_adjust_state);
            break;
        default:
            s_eq_adjust_state.cursor = EQ_CURSOR_BAND;
            oled_display_update_eq_adjust(&s_eq_adjust_state);
            break;
        }
        break;
    }
    case CONTROL_EVT_ROTARY_DELTA: {
        int delta = evt->value;
        switch (s_eq_adjust_state.cursor) {
        case EQ_CURSOR_BAND: {
            int new_band = s_eq_adjust_state.active_band + delta;
            if (new_band < 0) new_band = 0;
            if (new_band >= s_eq_adjust_state.num_bands) new_band = s_eq_adjust_state.num_bands - 1;
            if (new_band != s_eq_adjust_state.active_band) {
                // Save current band before switching
                peq_dsp_update_user_band(s_eq_adjust_state.active_band, &s_eq_adjust_state.band);
                peq_profile_t prof;
                peq_dsp_get_profile(peq_dsp_get_current_preset(NULL), &prof);
                s_eq_adjust_state.active_band = new_band;
                s_eq_adjust_state.band = prof.bands[new_band];
                oled_display_update_eq_adjust(&s_eq_adjust_state);
            }
            break;
        }
        case EQ_CURSOR_TYPE: {
            int t = (int)s_eq_adjust_state.band.type + delta;
            if (t < (int)PEQ_FILTER_PEAKING) t = (int)PEQ_FILTER_BAND_PASS;
            if (t > (int)PEQ_FILTER_BAND_PASS) t = (int)PEQ_FILTER_PEAKING;
            s_eq_adjust_state.band.type = (peq_filter_type_t)t;
            eq_adjust_apply_band_edit(false);
            break;
        }
        case EQ_CURSOR_FREQ_10K:
        case EQ_CURSOR_FREQ_1K:
        case EQ_CURSOR_FREQ_100:
        case EQ_CURSOR_FREQ_10:
        case EQ_CURSOR_FREQ_1: {
            float step = 1.0f;
            if (s_eq_adjust_state.cursor == EQ_CURSOR_FREQ_10K) step = 10000.0f;
            else if (s_eq_adjust_state.cursor == EQ_CURSOR_FREQ_1K) step = 1000.0f;
            else if (s_eq_adjust_state.cursor == EQ_CURSOR_FREQ_100) step = 100.0f;
            else if (s_eq_adjust_state.cursor == EQ_CURSOR_FREQ_10) step = 10.0f;

            float f = s_eq_adjust_state.band.freq_hz + ((float)delta * step);
            if (f < 20.0f) f = 20.0f;
            if (f > 20000.0f) f = 20000.0f;
            s_eq_adjust_state.band.freq_hz = f;
            eq_adjust_apply_band_edit(true);
            break;
        }
        case EQ_CURSOR_GAIN_SIGN: {
            s_eq_adjust_state.band.gain_db = -s_eq_adjust_state.band.gain_db;
            if (s_eq_adjust_state.band.gain_db < -24.0f) s_eq_adjust_state.band.gain_db = -24.0f;
            if (s_eq_adjust_state.band.gain_db > 12.0f) s_eq_adjust_state.band.gain_db = 12.0f;
            eq_adjust_apply_band_edit(true);
            break;
        }
        case EQ_CURSOR_GAIN_10:
        case EQ_CURSOR_GAIN_1:
        case EQ_CURSOR_GAIN_DEC: {
            float step = 0.1f;
            if (s_eq_adjust_state.cursor == EQ_CURSOR_GAIN_10) step = 10.0f;
            else if (s_eq_adjust_state.cursor == EQ_CURSOR_GAIN_1) step = 1.0f;

            float g = s_eq_adjust_state.band.gain_db + ((float)delta * step);
            if (g < -24.0f) g = -24.0f;
            if (g > 12.0f) g = 12.0f;
            s_eq_adjust_state.band.gain_db = g;
            eq_adjust_apply_band_edit(true);
            break;
        }
        case EQ_CURSOR_Q_INT:
        case EQ_CURSOR_Q_DEC1:
        case EQ_CURSOR_Q_DEC2: {
            float step = 0.01f;
            if (s_eq_adjust_state.cursor == EQ_CURSOR_Q_INT) step = 1.0f;
            else if (s_eq_adjust_state.cursor == EQ_CURSOR_Q_DEC1) step = 0.1f;

            float q = s_eq_adjust_state.band.q_factor + ((float)delta * step);
            if (q < 0.10f) q = 0.10f;
            if (q > 10.00f) q = 10.00f;
            s_eq_adjust_state.band.q_factor = q;
            eq_adjust_apply_band_edit(true);
            break;
        }
        case EQ_CURSOR_ACTION_ADD:
        case EQ_CURSOR_ACTION_DEL:
        case EQ_CURSOR_ACTION_SAVE:
        case EQ_CURSOR_ACTION_EXIT: {
            int act = (int)s_eq_adjust_state.cursor + delta;
            if (act < (int)EQ_CURSOR_ACTION_ADD) act = (int)EQ_CURSOR_ACTION_EXIT;
            if (act > (int)EQ_CURSOR_ACTION_EXIT) act = (int)EQ_CURSOR_ACTION_ADD;
            s_eq_adjust_state.cursor = (eq_cursor_pos_t)act;
            oled_display_update_eq_adjust(&s_eq_adjust_state);
            break;
        }
        default:
            break;
        }
        break;
    }
    default:
        break;
    }
}

void ui_eq_editor_tick_100ms(void)
{
    if (s_saved_popup_ticks > 0) {
        s_saved_popup_ticks--;
        if (s_saved_popup_ticks == 0 && s_eq_adjust_state.saved_notification) {
            s_eq_adjust_state.saved_notification = false;
            oled_display_update_eq_adjust(&s_eq_adjust_state);
        }
    }
}
