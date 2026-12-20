#include "ui_ctrl.h"

#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"

#include "audio_i2s.h"
#include "audio_arbiter.h"
#include "dsp_peq.h"
#include "ui_oled.h"
#include "usb_hid.h"

#define TAG "UI_CTRL"

static QueueHandle_t s_ctrl_queue = NULL;
static ui_mode_t s_ui_mode = UI_MODE_PLAYBACK;
static int s_menu_selection = 0;

void ui_ctrl_update_playback_ui(void)
{
    char cur_pname[24] = "Flat";
    peq_dsp_get_current_preset(cur_pname);

    char cur_sname[20] = "DSP Standalone";
    audio_source_t src = audio_source_arbiter_get_current(cur_sname);

    const char *mode_str = "USB DAC";
    if (src == AUDIO_SOURCE_TONE_TEST) {
        mode_str = "Synth";
    } else if (src == AUDIO_SOURCE_SWEEP) {
        mode_str = "Sweep";
    }

    int cur_sr = audio_pipeline_get_sample_rate();
    if (cur_sr <= 0) cur_sr = 48000;

    bool is_muted = audio_pipeline_has_mute_reason(AUDIO_MUTE_USER | AUDIO_MUTE_HOST);

    ui_display_state_t uistate;
    memset(&uistate, 0, sizeof(uistate));
    uistate.volume = audio_pipeline_get_volume();
    uistate.is_muted = is_muted;
    uistate.is_playing = true;
    snprintf(uistate.mode_str, sizeof(uistate.mode_str), "%s", mode_str);
    snprintf(uistate.sample_rate_str, sizeof(uistate.sample_rate_str), "%.1fk 24b", (float)cur_sr / 1000.0f);
    snprintf(uistate.title, sizeof(uistate.title), "ASCENDANCE Hi-Fi");
    snprintf(uistate.subtitle, sizeof(uistate.subtitle), "%s", is_muted ? "[MUTED]" : cur_sname);
    snprintf(uistate.eq_preset, sizeof(uistate.eq_preset), "%.15s", cur_pname);
    oled_display_set_state(&uistate);
}

static void update_menu_ui(void)
{
    char cur_pname[24] = "Slot 1";
    peq_preset_id_t active_id = peq_dsp_get_current_preset(cur_pname);

    char cur_sname[20] = "USB DAC";
    audio_source_arbiter_get_current(cur_sname);

    peq_profile_t prof;
    peq_dsp_get_profile(active_id, &prof);

    peq_mixer_config_t mixer;
    if (peq_dsp_get_mixer(&mixer) != ESP_OK) {
        memset(&mixer, 0, sizeof(mixer));
    }

    peq_harmonics_cfg_t harm;
    peq_dsp_get_harmonics_cfg(&harm);

    ui_menu_state_t ms;
    memset(&ms, 0, sizeof(ms));
    ms.selected_idx = s_menu_selection;
    snprintf(ms.current_preset, sizeof(ms.current_preset), "%.23s", cur_pname);
    snprintf(ms.current_source, sizeof(ms.current_source), "%.19s", cur_sname);
    ms.preamp_gain_db = prof.preamp_gain_db;
    ms.ab_bypass = peq_dsp_get_ab_bypass();
    ms.crossfeed_level = mixer.crossfeed_level;
    ms.loudness_mode = (uint8_t)peq_dsp_get_loudness_mode();
    ms.limiter_enabled = peq_dsp_is_limiter_enabled();
    ms.oled_view = (uint8_t)oled_display_get_playback_view();
    ms.bass_enabled = harm.bass_enabled;
    ms.exciter_enabled = harm.exciter_enabled;
    ms.exciter_mode = (uint8_t)harm.exciter_mode;
    ms.auto_preamp_enabled = peq_dsp_is_auto_preamp_enabled();
    peq_dsp_pro_cfg_t pro;
    peq_dsp_get_pro_cfg(&pro);
    ms.vol_taper_log = pro.vol_taper_log_enabled;
    ms.output_trim_level = pro.output_trim_level;
    ms.subsonic_enabled = pro.subsonic_filter_enabled;
    ms.dynamic_bass_enabled = pro.dynamic_bass_enabled;
    oled_display_update_menu_ex(&ms);
}

static void enter_menu_mode(void)
{
    s_ui_mode = UI_MODE_MENU;
    s_menu_selection = 0;
    oled_display_set_ui_mode(UI_MODE_MENU);
    update_menu_ui();
    ESP_LOGI(TAG, "Entered Main Menu mode.");
}

void ui_ctrl_exit_to_playback_mode(void)
{
    s_ui_mode = UI_MODE_PLAYBACK;
    oled_display_set_ui_mode(UI_MODE_PLAYBACK);
    ui_ctrl_update_playback_ui();
    ESP_LOGI(TAG, "Exited to Playback mode.");
}

static void handle_playback_event(const control_event_t *evt)
{
    switch (evt->type) {
    case CONTROL_EVT_ROTARY_DELTA: {
        int delta_pct = evt->value * 2;
        int vol = audio_pipeline_adjust_volume(delta_pct);
        oled_display_show_volume_overlay(vol);
        break;
    }
    case CONTROL_EVT_ENC_CLICK: {
        bool user_muted = audio_pipeline_has_mute_reason(AUDIO_MUTE_USER | AUDIO_MUTE_HOST);
        if (user_muted) {
            audio_pipeline_set_mute_reason(AUDIO_MUTE_USER | AUDIO_MUTE_HOST, false);
            peq_dsp_trigger_wake_ramp();
        } else {
            audio_pipeline_set_mute_reason(AUDIO_MUTE_USER, true);
        }
        ui_ctrl_update_playback_ui();
        break;
    }
    case CONTROL_EVT_ENC_DOUBLE_CLICK: {
        peq_dsp_save_user_profile_nvs();
        oled_display_show_eq_overlay("Saved to DAC");
        break;
    }
    case CONTROL_EVT_ENC_LONG_PRESS: {
        audio_source_arbiter_cycle();
        char sname[20];
        audio_source_arbiter_get_current(sname);
        oled_display_show_eq_overlay(sname);
        ui_ctrl_update_playback_ui();
        break;
    }
    case CONTROL_EVT_BTN1_CLICK: {
        enter_menu_mode();
        break;
    }
    case CONTROL_EVT_BTN2_CLICK: {
        peq_dsp_cycle_preset();
        char pname[24];
        peq_dsp_get_current_preset(pname);
        oled_display_show_eq_overlay(pname);
        ui_ctrl_update_playback_ui();
        break;
    }
    case CONTROL_EVT_BTN2_DOUBLE_CLICK: {
        oled_playback_view_t next_view = (oled_playback_view_t)((oled_display_get_playback_view() + 1) % OLED_VIEW_COUNT);
        peq_dsp_set_oled_view((uint8_t)next_view);
        oled_display_set_playback_view(next_view);
        static const char *view_labels[OLED_VIEW_COUNT] = { "View: HUD", "View: EQ Curve", "View: VU Meter", "View: Split", "View: Spectrum" };
        oled_display_show_eq_overlay(view_labels[next_view]);
        break;
    }
    case CONTROL_EVT_BTN1_LONG_PRESS: {
        char pname[24];
        peq_preset_id_t cur = peq_dsp_get_current_preset(pname);
        peq_preset_id_t prev = (cur + PEQ_USER_SLOT_COUNT - 1) % PEQ_USER_SLOT_COUNT;
        peq_dsp_select_preset(prev);
        peq_dsp_get_current_preset(pname);
        oled_display_show_eq_overlay(pname);
        ui_ctrl_update_playback_ui();
        break;
    }
    default:
        break;
    }
}

static void handle_menu_event(const control_event_t *evt)
{
    switch (evt->type) {
    case CONTROL_EVT_ROTARY_DELTA: {
        s_menu_selection = (s_menu_selection + evt->value) % MENU_ITEM_COUNT;
        if (s_menu_selection < 0) s_menu_selection += MENU_ITEM_COUNT;
        update_menu_ui();
        break;
    }
    case CONTROL_EVT_BTN1_CLICK: {
        ui_ctrl_exit_to_playback_mode();
        break;
    }
    case CONTROL_EVT_BTN2_CLICK: {
        s_menu_selection = (s_menu_selection + 1) % MENU_ITEM_COUNT;
        update_menu_ui();
        break;
    }
    case CONTROL_EVT_ENC_CLICK: {
        switch (s_menu_selection) {
        case MENU_ITEM_EQ_ADJUST:
            s_ui_mode = UI_MODE_EQ_ADJUST;
            ui_eq_editor_enter();
            break;
        case MENU_ITEM_EQ_PRESET:
            peq_dsp_cycle_preset();
            oled_display_invalidate_curve();
            update_menu_ui();
            break;
        case MENU_ITEM_AB_BYPASS:
            peq_dsp_set_ab_bypass(!peq_dsp_get_ab_bypass());
            oled_display_invalidate_curve();
            update_menu_ui();
            break;
        case MENU_ITEM_CROSSFEED: {
            peq_mixer_config_t mixer;
            if (peq_dsp_get_mixer(&mixer) == ESP_OK) {
                mixer.crossfeed_level = (uint8_t)((mixer.crossfeed_level + 1) % 4);
                if (mixer.crossfeed_level > 0 && mixer.mode == MIXER_MODE_STEREO) {
                    mixer.mode = MIXER_MODE_CROSSFEED;
                } else if (mixer.crossfeed_level == 0 && mixer.mode == MIXER_MODE_CROSSFEED) {
                    mixer.mode = MIXER_MODE_STEREO;
                }
                peq_dsp_set_mixer(&mixer);
            }
            update_menu_ui();
            break;
        }
        case MENU_ITEM_LOUDNESS: {
            peq_loudness_mode_t next_ld = (peq_loudness_mode_t)((peq_dsp_get_loudness_mode() + 1) % PEQ_LOUDNESS_COUNT);
            peq_dsp_set_loudness_mode(next_ld);
            oled_display_invalidate_curve();
            update_menu_ui();
            break;
        }
        case MENU_ITEM_LIMITER:
            peq_dsp_set_limiter_enabled(!peq_dsp_is_limiter_enabled());
            update_menu_ui();
            break;
        case MENU_ITEM_OLED_VIEW: {
            oled_playback_view_t nv = (oled_playback_view_t)((oled_display_get_playback_view() + 1) % OLED_VIEW_COUNT);
            peq_dsp_set_oled_view((uint8_t)nv);
            oled_display_set_playback_view(nv);
            update_menu_ui();
            break;
        }
        case MENU_ITEM_BASS_ENH: {
            peq_harmonics_cfg_t harm;
            peq_dsp_get_harmonics_cfg(&harm);
            harm.bass_enabled = !harm.bass_enabled;
            peq_dsp_set_harmonics_cfg(&harm);
            update_menu_ui();
            webhid_peq_notify_state_changed();
            break;
        }
        case MENU_ITEM_EXCITER: {
            peq_harmonics_cfg_t harm;
            peq_dsp_get_harmonics_cfg(&harm);
            if (!harm.exciter_enabled) {
                harm.exciter_enabled = true;
                harm.exciter_mode = PEQ_EXCITER_TUBE;
            } else if (harm.exciter_mode == PEQ_EXCITER_TUBE) {
                harm.exciter_mode = PEQ_EXCITER_TAPE;
            } else if (harm.exciter_mode == PEQ_EXCITER_TAPE) {
                harm.exciter_mode = PEQ_EXCITER_AIR;
            } else {
                harm.exciter_enabled = false;
                harm.exciter_mode = PEQ_EXCITER_TUBE;
            }
            peq_dsp_set_harmonics_cfg(&harm);
            update_menu_ui();
            webhid_peq_notify_state_changed();
            break;
        }
        case MENU_ITEM_PREAMP_GAIN: {
            peq_profile_t prof;
            peq_dsp_get_profile(peq_dsp_get_current_preset(NULL), &prof);
            float g = prof.preamp_gain_db - 2.0f;
            if (g < -6.5f) g = 0.0f;
            peq_dsp_set_preamp(g);
            oled_display_invalidate_curve();
            update_menu_ui();
            break;
        }
        case MENU_ITEM_AUTO_PREAMP:
            peq_dsp_set_auto_preamp_enabled(!peq_dsp_is_auto_preamp_enabled());
            oled_display_invalidate_curve();
            update_menu_ui();
            webhid_peq_notify_state_changed();
            break;
        case MENU_ITEM_VOL_TAPER: {
            peq_dsp_pro_cfg_t pro;
            peq_dsp_get_pro_cfg(&pro);
            pro.vol_taper_log_enabled = !pro.vol_taper_log_enabled;
            peq_dsp_set_pro_cfg(&pro);
            update_menu_ui();
            webhid_peq_notify_state_changed();
            break;
        }
        case MENU_ITEM_OUTPUT_TRIM: {
            peq_dsp_pro_cfg_t pro;
            peq_dsp_get_pro_cfg(&pro);
            pro.output_trim_level = (uint8_t)((pro.output_trim_level + 1U) % 4U);
            peq_dsp_set_pro_cfg(&pro);
            update_menu_ui();
            webhid_peq_notify_state_changed();
            break;
        }
        case MENU_ITEM_SUBSONIC: {
            peq_dsp_pro_cfg_t pro;
            peq_dsp_get_pro_cfg(&pro);
            pro.subsonic_filter_enabled = !pro.subsonic_filter_enabled;
            peq_dsp_set_pro_cfg(&pro);
            update_menu_ui();
            webhid_peq_notify_state_changed();
            break;
        }
        case MENU_ITEM_DYN_BASS: {
            peq_dsp_pro_cfg_t pro;
            peq_dsp_get_pro_cfg(&pro);
            pro.dynamic_bass_enabled = !pro.dynamic_bass_enabled;
            peq_dsp_set_pro_cfg(&pro);
            update_menu_ui();
            webhid_peq_notify_state_changed();
            break;
        }
        case MENU_ITEM_AUDIO_SOURCE:
            audio_source_arbiter_cycle();
            update_menu_ui();
            break;
        case MENU_ITEM_SAVE_NVS:
            peq_dsp_save_user_profile_nvs();
            oled_display_show_eq_overlay("Saved to DAC");
            break;
        case MENU_ITEM_EXIT:
            ui_ctrl_exit_to_playback_mode();
            break;
        default:
            break;
        }
        break;
    }
    case CONTROL_EVT_ENC_LONG_PRESS: {
        peq_dsp_save_user_profile_nvs();
        oled_display_show_eq_overlay("Saved to DAC");
        break;
    }
    default:
        break;
    }
}

static void control_dispatcher_task(void *pvParameters)
{
    (void)pvParameters;
    control_event_t evt;
    while (1) {
        if (xQueueReceive(s_ctrl_queue, &evt, pdMS_TO_TICKS(100)) == pdTRUE) {
            switch (s_ui_mode) {
            case UI_MODE_MENU:
                handle_menu_event(&evt);
                break;
            case UI_MODE_EQ_ADJUST:
                ui_eq_editor_handle_event(&evt);
                break;
            case UI_MODE_PLAYBACK:
            default:
                handle_playback_event(&evt);
                break;
            }
        }

        if (s_ui_mode == UI_MODE_EQ_ADJUST) {
            ui_eq_editor_tick_100ms();
        }
    }
}

void ui_ctrl_start(QueueHandle_t ctrl_queue, TaskHandle_t *out_task_handle)
{
    s_ctrl_queue = ctrl_queue;
    xTaskCreatePinnedToCore(control_dispatcher_task, "ctrl_disp", 6144, NULL, 4, out_task_handle, 0);
}
