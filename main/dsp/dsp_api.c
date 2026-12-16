#include "dsp_internal.h"
#include "audio_i2s.h"

/* Core 0 staging scratch buffers in static BSS (avoids >3 KB stack frames on usbd / ctrl_disp) */
static biquad_state_t s_stage_bq_l[PEQ_MAX_BANDS];
static biquad_state_t s_stage_bq_r[PEQ_MAX_BANDS];
static biquad_state_t s_stage_tone[2];
static biquad_state_t s_stage_loud[2];
static harm_rt_t      s_stage_harm;

void stage_pending_from_active_ex(bool reset_states, bool stage_mixer, bool stage_fir, bool stage_harm)
{
    if (s_stage_mutex) {
        xSemaphoreTake(s_stage_mutex, portMAX_DELAY);
    }
    for (;;) {
        taskENTER_CRITICAL(&s_peq_lock);
        uint32_t gen = s_state_gen;
        int sr = s_sample_rate;
        peq_preset_id_t slot = s_active_preset;
        bool ab_bypass = s_ab_bypass;
        bool linked = s_slots[slot].linked_stereo;
        peq_profile_t prof_l = s_slots[slot].left;
        peq_profile_t prof_r = linked ? prof_l : s_slots[slot].right;
        peq_mixer_config_t mixer_snap = s_mixer;
        peq_loudness_mode_t loud_mode = s_loudness_mode;
        int vol_pct = s_volume_pct;
        bool lim_en = s_limiter_enabled;
        bool auto_preamp_en = s_auto_preamp_enabled;
        peq_harmonics_cfg_t harm_snap = s_harm_cfg;
        peq_dsp_pro_cfg_t pro_snap = s_dsp_pro_cfg;
        taskEXIT_CRITICAL(&s_peq_lock);

        float step = (sr > 0) ? (1.0f / (0.015f * (float)sr)) : 1.0f;
        if (!isfinite(step) || step <= 0.0f) step = 1.0f;

        float local_preamp_l = 1.0f;
        float local_preamp_r = 1.0f;
        int local_nb_l = PEQ_DEFAULT_NUM_BANDS;
        int local_nb_r = PEQ_DEFAULT_NUM_BANDS;
        bool local_flat_l = true;
        bool local_flat_r = true;
        bool local_tone_en = false;
        bool local_loud_en = false;

        apply_profile_to_biquads(&prof_l, (float)sr, ab_bypass, s_stage_bq_l,
                                 &local_preamp_l, &local_nb_l, &local_flat_l);
        apply_profile_to_biquads(&prof_r, (float)sr, ab_bypass, s_stage_bq_r,
                                 &local_preamp_r, &local_nb_r, &local_flat_r);
        compute_tone_biquads(pro_snap.tone_bass_db_x10, pro_snap.tone_treble_db_x10,
                             (float)sr, ab_bypass, s_stage_tone, &local_tone_en);
        compute_loudness_biquads(loud_mode, vol_pct, (float)sr, ab_bypass,
                                 s_stage_loud, &local_loud_en);

        float computed_auto_db = 0.0f;
        if (auto_preamp_en) {
            computed_auto_db = compute_auto_preamp_db(s_stage_bq_l, local_nb_l, s_stage_bq_r, local_nb_r,
                                                      s_stage_tone, local_tone_en,
                                                      s_stage_loud, local_loud_en,
                                                      &harm_snap, &pro_snap, ab_bypass, (float)sr);
            float auto_lin = powf(10.0f, computed_auto_db / 20.0f);
            if (isfinite(auto_lin) && auto_lin < local_preamp_l) {
                local_preamp_l = auto_lin;
                if (computed_auto_db < -1e-4f) {
                    local_flat_l = false;
                }
            }
        }

        mixer_rt_t local_mixer;
        if (stage_mixer) {
            compute_mixer_rt(&mixer_snap, (float)sr, &local_mixer);
        }

        if (stage_harm) {
            compute_harm_rt(&harm_snap, sr, ab_bypass, &s_stage_harm);
        }

        taskENTER_CRITICAL(&s_peq_lock);
        if (s_state_gen == gen) {
            s_auto_preamp_db = computed_auto_db;
            s_pending_crossfade_step = step;
            memcpy(s_pending_biquads_l, s_stage_bq_l, sizeof(s_pending_biquads_l));
            memcpy(s_pending_biquads_r, s_stage_bq_r, sizeof(s_pending_biquads_r));
            memcpy(s_pending_tone_bq, s_stage_tone, sizeof(s_pending_tone_bq));
            memcpy(s_pending_loudness_bq, s_stage_loud, sizeof(s_pending_loudness_bq));
            s_pending_num_bands_l = local_nb_l;
            s_pending_num_bands_r = local_nb_r;
            s_pending_preamp_linear = local_preamp_l;
            s_pending_is_flat = local_flat_l && local_flat_r && !local_tone_en && !local_loud_en;
            s_pending_tone_active = local_tone_en;
            s_pending_loudness_active = local_loud_en;
            s_pending_limiter_enabled = lim_en;
            s_pending_reset_states = (s_pending_update && s_pending_reset_states) || reset_states;
            s_pending_update = true;
            if (stage_mixer) {
                s_pending_mixer_rt = local_mixer;
                s_pending_mixer_step = step;
                s_pending_mixer_reset = (s_pending_mixer_update && s_pending_mixer_reset) || reset_states;
                s_pending_mixer_update = true;
            }
            if (stage_fir) {
                s_pending_fir_update = true;
                if (reset_states) {
                    s_pending_fir_coeffs_update = true;
                }
            }
            if (stage_harm) {
                s_harm_pending = s_stage_harm;
                s_harm_pending_crossfade_step = step;
                s_harm_pending_reset_states = (s_harm_pending_update && s_harm_pending_reset_states) || reset_states;
                s_harm_pending_update = true;
            }
            taskEXIT_CRITICAL(&s_peq_lock);
            if (s_stage_mutex) {
                xSemaphoreGive(s_stage_mutex);
            }
            return;
        }
        taskEXIT_CRITICAL(&s_peq_lock);
    }
}

void stage_pending_from_active(bool reset_states, bool stage_mixer, bool stage_fir)
{
    stage_pending_from_active_ex(reset_states, stage_mixer, stage_fir, false);
}

void stage_pending_harmonics(bool reset_states)
{
    if (s_stage_mutex) {
        xSemaphoreTake(s_stage_mutex, portMAX_DELAY);
    }
    for (;;) {
        taskENTER_CRITICAL(&s_peq_lock);
        uint32_t gen = s_state_gen;
        int sr = s_sample_rate;
        bool ab_bypass = s_ab_bypass;
        peq_harmonics_cfg_t harm_snap = s_harm_cfg;
        taskEXIT_CRITICAL(&s_peq_lock);

        float step = (sr > 0) ? (1.0f / (0.015f * (float)sr)) : 1.0f;
        if (!isfinite(step) || step <= 0.0f) step = 1.0f;

        compute_harm_rt(&harm_snap, sr, ab_bypass, &s_stage_harm);

        taskENTER_CRITICAL(&s_peq_lock);
        if (s_state_gen == gen) {
            s_harm_pending = s_stage_harm;
            s_harm_pending_crossfade_step = step;
            s_harm_pending_reset_states = (s_harm_pending_update && s_harm_pending_reset_states) || reset_states;
            s_harm_pending_update = true;
            taskEXIT_CRITICAL(&s_peq_lock);
            if (s_stage_mutex) {
                xSemaphoreGive(s_stage_mutex);
            }
            return;
        }
        taskEXIT_CRITICAL(&s_peq_lock);
    }
}

void peq_dsp_set_sample_rate(int sample_rate)
{
    if (sample_rate <= 0) return;

    taskENTER_CRITICAL(&s_peq_lock);
    if (sample_rate == s_sample_rate) {
        taskEXIT_CRITICAL(&s_peq_lock);
        return;
    }
    s_sample_rate = sample_rate;
    s_state_gen++;
    taskEXIT_CRITICAL(&s_peq_lock);

    stage_pending_from_active_ex(true, true, true, true);
}

void peq_dsp_select_preset(peq_preset_id_t preset_id)
{
    if ((unsigned int)preset_id >= PEQ_USER_SLOT_COUNT) return;

    peq_preset_id_t prev_id;
    peq_profile_t prev_prof, next_prof;
    taskENTER_CRITICAL(&s_peq_lock);
    if (preset_id == s_active_preset) {
        taskEXIT_CRITICAL(&s_peq_lock);
        return;
    }
    prev_id = s_active_preset;
    prev_prof = s_slots[prev_id].left;
    next_prof = s_slots[preset_id].left;
    s_active_preset = preset_id;
    s_state_gen++;
    taskEXIT_CRITICAL(&s_peq_lock);

    prev_prof.name[sizeof(prev_prof.name) - 1] = '\0';
    next_prof.name[sizeof(next_prof.name) - 1] = '\0';
    ESP_LOGI(TAG, "Switching PEQ slot %d -> %d (\"%s\" -> \"%s\")",
             (int)prev_id, (int)preset_id, prev_prof.name, next_prof.name);

    stage_pending_from_active(true, false, false);
}

peq_preset_id_t peq_dsp_cycle_preset(void)
{
    taskENTER_CRITICAL(&s_peq_lock);
    peq_preset_id_t next = (peq_preset_id_t)((s_active_preset + 1) % PEQ_USER_SLOT_COUNT);
    taskEXIT_CRITICAL(&s_peq_lock);

    peq_dsp_select_preset(next);
    return next;
}

peq_preset_id_t peq_dsp_get_current_preset(char *out_name)
{
    peq_preset_id_t preset;
    char name_buf[PEQ_SLOT_NAME_MAX];

    taskENTER_CRITICAL(&s_peq_lock);
    preset = s_active_preset;
    if (out_name) {
        memcpy(name_buf, s_slots[preset].left.name, sizeof(name_buf));
    }
    taskEXIT_CRITICAL(&s_peq_lock);

    if (out_name) {
        memcpy(out_name, name_buf, sizeof(name_buf) - 1);
        out_name[sizeof(name_buf) - 1] = '\0';
    }
    return preset;
}

esp_err_t peq_dsp_update_user_band_ch(peq_channel_t ch, int band_idx, const peq_band_param_t *param)
{
    if (band_idx < 0 || band_idx >= PEQ_MAX_BANDS || !param) return ESP_ERR_INVALID_ARG;
    if ((unsigned int)param->type >= PEQ_FILTER_TYPE_COUNT ||
        !isfinite(param->freq_hz) || !isfinite(param->gain_db) || !isfinite(param->q_factor)) {
        return ESP_ERR_INVALID_ARG;
    }

    peq_band_param_t clean = *param;
    if (clean.freq_hz < 20.0f) clean.freq_hz = 20.0f;
    if (clean.freq_hz > 20000.0f) clean.freq_hz = 20000.0f;
    if (clean.gain_db < -24.0f) clean.gain_db = -24.0f;
    if (clean.gain_db > 12.0f) clean.gain_db = 12.0f;
    if (clean.q_factor < 0.10f) clean.q_factor = 0.10f;
    if (clean.q_factor > 10.00f) clean.q_factor = 10.00f;

    taskENTER_CRITICAL(&s_peq_lock);
    peq_slot_t *slot = &s_slots[s_active_preset];
    bool write_l = (ch == PEQ_CH_LINKED || ch == PEQ_CH_LEFT || slot->linked_stereo);
    bool write_r = (ch == PEQ_CH_LINKED || ch == PEQ_CH_RIGHT || slot->linked_stereo);

    if (write_l) {
        if (band_idx >= slot->left.num_bands) {
            slot->left.num_bands = (uint8_t)(band_idx + 1);
        }
        slot->left.bands[band_idx] = clean;
    }
    if (write_r) {
        if (band_idx >= slot->right.num_bands) {
            slot->right.num_bands = (uint8_t)(band_idx + 1);
        }
        slot->right.bands[band_idx] = clean;
    }
    s_state_gen++;
    taskEXIT_CRITICAL(&s_peq_lock);

    stage_pending_from_active(false, false, false);
    return ESP_OK;
}

esp_err_t peq_dsp_update_user_band(int band_idx, const peq_band_param_t *param)
{
    return peq_dsp_update_user_band_ch(PEQ_CH_LINKED, band_idx, param);
}

esp_err_t peq_dsp_save_user_profile_nvs(void)
{
    int slot;
    taskENTER_CRITICAL(&s_peq_lock);
    slot = (int)s_active_preset;
    taskEXIT_CRITICAL(&s_peq_lock);

    esp_err_t err = save_slot_nvs_internal(slot);
    if (err != ESP_OK) return err;
    err = save_meta_nvs_internal();
    if (err != ESP_OK) return err;
    err = save_harm_nvs_internal();
    if (err != ESP_OK) return err;
    return save_dsp_pro_nvs_internal();
}

esp_err_t peq_dsp_rename_slot(int slot_id, const char *new_name)
{
    if (slot_id < 0 || slot_id >= PEQ_USER_SLOT_COUNT || !new_name) return ESP_ERR_INVALID_ARG;

    taskENTER_CRITICAL(&s_peq_lock);
    snprintf(s_slots[slot_id].left.name, PEQ_SLOT_NAME_MAX, "%.23s", new_name);
    snprintf(s_slots[slot_id].right.name, PEQ_SLOT_NAME_MAX, "%.23s", new_name);
    if (s_slots[slot_id].left.name[0] == '\0') {
        snprintf(s_slots[slot_id].left.name, PEQ_SLOT_NAME_MAX, "Slot %d", slot_id + 1);
        snprintf(s_slots[slot_id].right.name, PEQ_SLOT_NAME_MAX, "Slot %d", slot_id + 1);
    }
    taskEXIT_CRITICAL(&s_peq_lock);

    return save_slot_nvs_internal(slot_id);
}

esp_err_t peq_dsp_reset_slot_to_flat(int slot_id)
{
    if (slot_id < 0 || slot_id >= PEQ_USER_SLOT_COUNT) return ESP_ERR_INVALID_ARG;

    char default_name[PEQ_SLOT_NAME_MAX];
    snprintf(default_name, sizeof(default_name), "Slot %d", slot_id + 1);

    bool is_active = false;
    taskENTER_CRITICAL(&s_peq_lock);
    s_slots[slot_id].linked_stereo = true;
    init_flat_profile(&s_slots[slot_id].left, default_name);
    init_flat_profile(&s_slots[slot_id].right, default_name);
    s_state_gen++;
    is_active = ((int)s_active_preset == slot_id);
    taskEXIT_CRITICAL(&s_peq_lock);

    if (is_active) {
        stage_pending_from_active(true, false, false);
    }
    return save_slot_nvs_internal(slot_id);
}

esp_err_t peq_dsp_get_profile_ch(peq_preset_id_t preset_id, peq_channel_t ch, peq_profile_t *out_profile)
{
    if ((unsigned int)preset_id >= PEQ_USER_SLOT_COUNT || !out_profile) return ESP_ERR_INVALID_ARG;

    taskENTER_CRITICAL(&s_peq_lock);
    if (ch == PEQ_CH_RIGHT && !s_slots[preset_id].linked_stereo) {
        *out_profile = s_slots[preset_id].right;
    } else {
        *out_profile = s_slots[preset_id].left;
    }
    taskEXIT_CRITICAL(&s_peq_lock);
    return ESP_OK;
}

esp_err_t peq_dsp_get_profile(peq_preset_id_t preset_id, peq_profile_t *out_profile)
{
    return peq_dsp_get_profile_ch(preset_id, PEQ_CH_LEFT, out_profile);
}

esp_err_t peq_dsp_get_user_dual_mono(bool *out_linked, peq_profile_t *out_left, peq_profile_t *out_right)
{
    taskENTER_CRITICAL(&s_peq_lock);
    const peq_slot_t *slot = &s_slots[s_active_preset];
    if (out_linked) *out_linked = slot->linked_stereo;
    if (out_left)   *out_left = slot->left;
    if (out_right)  *out_right = slot->linked_stereo ? slot->left : slot->right;
    taskEXIT_CRITICAL(&s_peq_lock);
    return ESP_OK;
}

esp_err_t peq_dsp_set_linked_stereo(bool linked)
{
    taskENTER_CRITICAL(&s_peq_lock);
    peq_slot_t *slot = &s_slots[s_active_preset];
    if (slot->linked_stereo != linked) {
        slot->linked_stereo = linked;
        if (linked) {
            slot->right = slot->left;
        }
        s_state_gen++;
    }
    taskEXIT_CRITICAL(&s_peq_lock);

    stage_pending_from_active(false, false, false);
    ESP_LOGI(TAG, "Slot %d Dual-Mono Link: %s", (int)s_active_preset, linked ? "LINKED" : "INDEPENDENT L/R");
    return ESP_OK;
}

bool peq_dsp_is_linked_stereo(void)
{
    taskENTER_CRITICAL(&s_peq_lock);
    bool linked = s_slots[s_active_preset].linked_stereo;
    taskEXIT_CRITICAL(&s_peq_lock);
    return linked;
}

esp_err_t peq_dsp_set_preamp(float gain_db)
{
    if (!isfinite(gain_db)) return ESP_ERR_INVALID_ARG;
    if (gain_db < -12.0f) gain_db = -12.0f;
    if (gain_db > 0.0f) gain_db = 0.0f;

    taskENTER_CRITICAL(&s_peq_lock);
    s_slots[s_active_preset].left.preamp_gain_db = gain_db;
    s_slots[s_active_preset].right.preamp_gain_db = gain_db;
    s_state_gen++;
    taskEXIT_CRITICAL(&s_peq_lock);

    stage_pending_from_active(false, false, false);
    return ESP_OK;
}

int peq_dsp_get_band_count_ch(peq_channel_t ch)
{
    taskENTER_CRITICAL(&s_peq_lock);
    const peq_slot_t *slot = &s_slots[s_active_preset];
    int count = (ch == PEQ_CH_RIGHT && !slot->linked_stereo)
                ? slot->right.num_bands : slot->left.num_bands;
    taskEXIT_CRITICAL(&s_peq_lock);
    if (count < 1 || count > PEQ_MAX_BANDS) count = PEQ_DEFAULT_NUM_BANDS;
    return count;
}

int peq_dsp_get_band_count(void)
{
    return peq_dsp_get_band_count_ch(PEQ_CH_LEFT);
}

esp_err_t peq_dsp_set_band_count_ch(peq_channel_t ch, int num_bands)
{
    if (num_bands < 1 || num_bands > PEQ_MAX_BANDS) return ESP_ERR_INVALID_ARG;

    taskENTER_CRITICAL(&s_peq_lock);
    peq_slot_t *slot = &s_slots[s_active_preset];
    bool write_l = (ch == PEQ_CH_LINKED || ch == PEQ_CH_LEFT || slot->linked_stereo);
    bool write_r = (ch == PEQ_CH_LINKED || ch == PEQ_CH_RIGHT || slot->linked_stereo);
    if (write_l) slot->left.num_bands = (uint8_t)num_bands;
    if (write_r) slot->right.num_bands = (uint8_t)num_bands;
    s_state_gen++;
    taskEXIT_CRITICAL(&s_peq_lock);

    stage_pending_from_active(false, false, false);
    return ESP_OK;
}

esp_err_t peq_dsp_set_band_count(int num_bands)
{
    return peq_dsp_set_band_count_ch(PEQ_CH_LINKED, num_bands);
}

void peq_dsp_set_ab_bypass(bool bypass)
{
    taskENTER_CRITICAL(&s_peq_lock);
    if (s_ab_bypass == bypass) {
        taskEXIT_CRITICAL(&s_peq_lock);
        return;
    }
    s_ab_bypass = bypass;
    s_state_gen++;
    taskEXIT_CRITICAL(&s_peq_lock);
    atomic_store_explicit(&s_ab_bypass_rt, bypass, memory_order_release);

    ESP_LOGI(TAG, "Instant A/B Bypass: %s", bypass ? "BYPASSED (Flat)" : "EQ ACTIVE");
    stage_pending_from_active_ex(false, false, true, true);
}

bool peq_dsp_get_ab_bypass(void)
{
    taskENTER_CRITICAL(&s_peq_lock);
    bool bypass = s_ab_bypass;
    taskEXIT_CRITICAL(&s_peq_lock);
    return bypass;
}

void peq_dsp_set_limiter_enabled(bool enabled)
{
    taskENTER_CRITICAL(&s_peq_lock);
    if (s_limiter_enabled == enabled) {
        taskEXIT_CRITICAL(&s_peq_lock);
        return;
    }
    s_limiter_enabled = enabled;
    s_state_gen++;
    taskEXIT_CRITICAL(&s_peq_lock);
    stage_pending_from_active(false, false, false);
}

bool peq_dsp_is_limiter_enabled(void)
{
    taskENTER_CRITICAL(&s_peq_lock);
    bool en = s_limiter_enabled;
    taskEXIT_CRITICAL(&s_peq_lock);
    return en;
}

void peq_dsp_set_auto_preamp_enabled(bool enabled)
{
    taskENTER_CRITICAL(&s_peq_lock);
    if (s_auto_preamp_enabled == enabled) {
        taskEXIT_CRITICAL(&s_peq_lock);
        return;
    }
    s_auto_preamp_enabled = enabled;
    s_state_gen++;
    taskEXIT_CRITICAL(&s_peq_lock);
    stage_pending_from_active(false, false, false);
}

bool peq_dsp_is_auto_preamp_enabled(void)
{
    taskENTER_CRITICAL(&s_peq_lock);
    bool en = s_auto_preamp_enabled;
    taskEXIT_CRITICAL(&s_peq_lock);
    return en;
}

void peq_dsp_set_loudness_mode(peq_loudness_mode_t mode)
{
    if ((unsigned int)mode >= PEQ_LOUDNESS_COUNT) return;
    taskENTER_CRITICAL(&s_peq_lock);
    if (s_loudness_mode == mode) {
        taskEXIT_CRITICAL(&s_peq_lock);
        return;
    }
    s_loudness_mode = mode;
    s_state_gen++;
    taskEXIT_CRITICAL(&s_peq_lock);
    stage_pending_from_active(false, false, false);
}

peq_loudness_mode_t peq_dsp_get_loudness_mode(void)
{
    taskENTER_CRITICAL(&s_peq_lock);
    peq_loudness_mode_t mode = s_loudness_mode;
    taskEXIT_CRITICAL(&s_peq_lock);
    return mode;
}

void peq_dsp_notify_volume_pct(int volume_pct)
{
    if (volume_pct < 0) volume_pct = 0;
    if (volume_pct > 100) volume_pct = 100;

    bool dirty = false;
    taskENTER_CRITICAL(&s_peq_lock);
    if (s_volume_pct != volume_pct) {
        s_volume_pct = volume_pct;
        if (s_loudness_mode != PEQ_LOUDNESS_OFF) {
            s_state_gen++;
            dirty = true;
        }
    }
    taskEXIT_CRITICAL(&s_peq_lock);

    if (dirty) {
        stage_pending_from_active(false, false, false);
    }
}

void peq_dsp_set_oled_view(uint8_t view)
{
    if (view >= 5) view = 0;
    taskENTER_CRITICAL(&s_peq_lock);
    s_oled_view = view;
    taskEXIT_CRITICAL(&s_peq_lock);
}

uint8_t peq_dsp_get_oled_view(void)
{
    taskENTER_CRITICAL(&s_peq_lock);
    uint8_t v = s_oled_view;
    taskEXIT_CRITICAL(&s_peq_lock);
    return v;
}

void peq_dsp_set_auto_mute_sec(uint16_t sec)
{
    if (sec > 3600) sec = 3600;
    taskENTER_CRITICAL(&s_peq_lock);
    s_auto_mute_sec = sec;
    taskEXIT_CRITICAL(&s_peq_lock);
}

uint16_t peq_dsp_get_auto_mute_sec(void)
{
    taskENTER_CRITICAL(&s_peq_lock);
    uint16_t s = s_auto_mute_sec;
    taskEXIT_CRITICAL(&s_peq_lock);
    return s;
}

void peq_dsp_set_oled_dim_sec(uint16_t sec)
{
    if (sec > 3600) sec = 3600;
    taskENTER_CRITICAL(&s_peq_lock);
    s_oled_dim_sec = sec;
    taskEXIT_CRITICAL(&s_peq_lock);
}

uint16_t peq_dsp_get_oled_dim_sec(void)
{
    taskENTER_CRITICAL(&s_peq_lock);
    uint16_t s = s_oled_dim_sec;
    taskEXIT_CRITICAL(&s_peq_lock);
    return s;
}

void peq_dsp_get_dynamics_cfg(peq_dynamics_cfg_t *out_cfg)
{
    if (!out_cfg) return;
    taskENTER_CRITICAL(&s_peq_lock);
    out_cfg->limiter_enabled = s_limiter_enabled;
    out_cfg->loudness_mode = s_loudness_mode;
    out_cfg->oled_view = s_oled_view;
    out_cfg->auto_mute_sec = s_auto_mute_sec;
    out_cfg->oled_dim_sec = s_oled_dim_sec;
    out_cfg->fir_enabled = s_fir_enabled;
    out_cfg->fir_taps_l = s_fir_taps_l;
    out_cfg->fir_taps_r = s_fir_taps_r;
    out_cfg->auto_preamp_enabled = s_auto_preamp_enabled;
    out_cfg->auto_preamp_db = s_auto_preamp_db;
    taskEXIT_CRITICAL(&s_peq_lock);
}

void peq_dsp_set_pro_cfg(const peq_dsp_pro_cfg_t *cfg)
{
    if (!cfg) return;
    peq_dsp_pro_cfg_t clamped = *cfg;
    if (clamped.dynamic_bass_amount_pct > 100U) {
        clamped.dynamic_bass_amount_pct = 100U;
    }
    if (clamped.output_trim_level > 3U) {
        clamped.output_trim_level = 3U;
    }
    if (clamped.tone_bass_db_x10 < -60) clamped.tone_bass_db_x10 = -60;
    if (clamped.tone_bass_db_x10 > 60) clamped.tone_bass_db_x10 = 60;
    if (clamped.tone_treble_db_x10 < -60) clamped.tone_treble_db_x10 = -60;
    if (clamped.tone_treble_db_x10 > 60) clamped.tone_treble_db_x10 = 60;

    bool need_stage = false;
    taskENTER_CRITICAL(&s_peq_lock);
    bool tone_changed = (s_dsp_pro_cfg.tone_bass_db_x10 != clamped.tone_bass_db_x10 ||
                         s_dsp_pro_cfg.tone_treble_db_x10 != clamped.tone_treble_db_x10);
    bool dyn_bass_changed = (s_dsp_pro_cfg.dynamic_bass_enabled != clamped.dynamic_bass_enabled ||
                             s_dsp_pro_cfg.dynamic_bass_amount_pct != clamped.dynamic_bass_amount_pct);
    s_dsp_pro_cfg = clamped;
    if (tone_changed || (dyn_bass_changed && s_auto_preamp_enabled)) {
        s_state_gen++;
        need_stage = true;
    }
    taskEXIT_CRITICAL(&s_peq_lock);
    atomic_store_explicit(&s_tpdf_dither_rt_en, clamped.tpdf_dither_enabled, memory_order_release);
    atomic_store_explicit(&s_subsonic_rt_en, clamped.subsonic_filter_enabled, memory_order_release);
    atomic_store_explicit(&s_dynbass_rt_en, clamped.dynamic_bass_enabled, memory_order_release);
    atomic_store_explicit(&s_dynbass_rt_amt, clamped.dynamic_bass_amount_pct, memory_order_release);
    atomic_store_explicit(&s_output_trim_rt, clamped.output_trim_level, memory_order_release);
    audio_pipeline_set_log_volume_taper(clamped.vol_taper_log_enabled);
    if (need_stage) {
        stage_pending_from_active(false, false, false);
    }
}

void peq_dsp_get_pro_cfg(peq_dsp_pro_cfg_t *out_cfg)
{
    if (!out_cfg) return;
    taskENTER_CRITICAL(&s_peq_lock);
    *out_cfg = s_dsp_pro_cfg;
    taskEXIT_CRITICAL(&s_peq_lock);
}

void peq_dsp_get_vu_metrics(peq_vu_metrics_t *out_vu, bool clear_clip)
{
    if (!out_vu) return;
    /* Atomic read-and-reset of inter-frame peak/limiter accumulators without blocking Core 1 */
    float pk_l = (float)atomic_exchange_explicit(&s_vu_peak_u32_l, 0U, memory_order_acq_rel) / FULLSCALE_S24_F;
    float pk_r = (float)atomic_exchange_explicit(&s_vu_peak_u32_r, 0U, memory_order_acq_rel) / FULLSCALE_S24_F;
    float rm_l = (float)atomic_load_explicit(&s_vu_rms_u32_l, memory_order_acquire) / FULLSCALE_S24_F;
    float rm_r = (float)atomic_load_explicit(&s_vu_rms_u32_r, memory_order_acquire) / FULLSCALE_S24_F;
    out_vu->limiter_active = atomic_exchange_explicit(&s_vu_lim_active, false, memory_order_acq_rel);
    out_vu->clip_latched   = clear_clip
                             ? atomic_exchange_explicit(&s_vu_clip_latched, false, memory_order_acq_rel)
                             : atomic_load_explicit(&s_vu_clip_latched, memory_order_acquire);
    out_vu->silence_ms     = atomic_load_explicit(&s_vu_silence_ms, memory_order_acquire);

    out_vu->peak_db_l = (pk_l > 1e-5f) ? (20.0f * log10f(pk_l)) : -96.0f;
    out_vu->peak_db_r = (pk_r > 1e-5f) ? (20.0f * log10f(pk_r)) : -96.0f;
    out_vu->rms_db_l  = (rm_l > 1e-5f) ? (20.0f * log10f(rm_l)) : -96.0f;
    out_vu->rms_db_r  = (rm_r > 1e-5f) ? (20.0f * log10f(rm_r)) : -96.0f;
}

void peq_dsp_clear_vu_metrics(void)
{
    atomic_store_explicit(&s_vu_peak_u32_l, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_vu_peak_u32_r, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_vu_rms_u32_l, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_vu_rms_u32_r, 0U, memory_order_relaxed);
    atomic_store_explicit(&s_vu_lim_active, false, memory_order_relaxed);
    atomic_fetch_add_explicit(&s_vu_clear_gen, 1U, memory_order_release);
}

bool peq_dsp_read_fft_snapshot(float out_samples[PEQ_FFT_SIZE], int *out_sample_rate)
{
    if (!out_samples) return false;
    if (atomic_exchange_explicit(&s_fft_snap_ready, false, memory_order_acq_rel)) {
        memcpy(out_samples, s_fft_snap, sizeof(float) * PEQ_FFT_SIZE);
        if (out_sample_rate) {
            *out_sample_rate = atomic_load_explicit(&s_fft_snap_sr, memory_order_acquire);
        }
        atomic_store_explicit(&s_fft_snap_req, true, memory_order_release);
        return true;
    }
    if (!atomic_load_explicit(&s_fft_snap_req, memory_order_relaxed)) {
        atomic_store_explicit(&s_fft_snap_req, true, memory_order_release);
    }
    return false;
}

void peq_dsp_trigger_wake_ramp(void)
{
    taskENTER_CRITICAL(&s_peq_lock);
    s_pending_wake_ramp = true;
    taskEXIT_CRITICAL(&s_peq_lock);
}

bool peq_dsp_is_signal_silent(void)
{
    taskENTER_CRITICAL(&s_peq_lock);
    uint16_t sec = s_auto_mute_sec;
    taskEXIT_CRITICAL(&s_peq_lock);
    uint32_t sil_ms = atomic_load_explicit(&s_vu_silence_ms, memory_order_acquire);
    return (sec > 0 && sil_ms >= (uint32_t)sec * 1000UL);
}
