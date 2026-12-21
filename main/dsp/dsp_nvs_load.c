/*
 * ESP32-S3 DSP NVS Persistence — Boot Loader & Schema Migration (v1/v2 -> v3, DSP Pro v1 -> v2)
 */

#include "dsp_nvs_internal.h"

static void load_fir_channel_nvs(nvs_handle_t nvs_h, const char *key, uint16_t *out_taps, float *out_buf)
{
    size_t req_fir = sizeof(peq_fir_nvs_t);
    if (nvs_get_blob(nvs_h, key, &g_nvs_fir_buf, &req_fir) == ESP_OK &&
        req_fir == sizeof(peq_fir_nvs_t) &&
        g_nvs_fir_buf.magic == PEQ_FIR_MAGIC &&
        g_nvs_fir_buf.num_taps <= PEQ_FIR_MAX_TAPS_48K &&
        calc_crc32((const uint8_t *)&g_nvs_fir_buf, offsetof(peq_fir_nvs_t, crc32)) == g_nvs_fir_buf.crc32) {
        bool valid = true;
        for (uint16_t t = 0; t < g_nvs_fir_buf.num_taps; t++) {
            if (!isfinite(g_nvs_fir_buf.taps[t])) {
                valid = false;
                break;
            }
        }
        if (valid) {
            *out_taps = g_nvs_fir_buf.num_taps;
            memcpy(out_buf, g_nvs_fir_buf.taps, sizeof(float) * PEQ_FIR_MAX_TAPS_48K);
        }
    }
}

static void load_dsp_pro_nvs(nvs_handle_t nvs_h)
{
    /* v0.5.0+ / v0.6.0 DSP Pro + Tone Control configuration (dsp_pro_v1, v1->v2 safe migration) */
    size_t req_pro = sizeof(peq_dsp_pro_nvs_v2_t);
    if (nvs_get_blob(nvs_h, NVS_KEY_DSP_PRO_V1, &g_nvs_pro_buf, &req_pro) != ESP_OK) {
        return;
    }

    if (req_pro == sizeof(peq_dsp_pro_nvs_v2_t) &&
        g_nvs_pro_buf.magic == PEQ_DSP_PRO_MAGIC_V1 &&
        g_nvs_pro_buf.version == PEQ_DSP_PRO_VERSION_V2 &&
        calc_crc32((const uint8_t *)&g_nvs_pro_buf, offsetof(peq_dsp_pro_nvs_v2_t, crc32)) == g_nvs_pro_buf.crc32) {
        s_dsp_pro_cfg.tpdf_dither_enabled = (g_nvs_pro_buf.flags & 0x01U) != 0U;
        s_dsp_pro_cfg.subsonic_filter_enabled = (g_nvs_pro_buf.flags & 0x02U) != 0U;
        s_dsp_pro_cfg.vol_taper_log_enabled = (g_nvs_pro_buf.flags & 0x04U) != 0U;
        s_dsp_pro_cfg.dynamic_bass_enabled = (g_nvs_pro_buf.flags & 0x08U) != 0U;
        s_dsp_pro_cfg.dynamic_bass_amount_pct = (g_nvs_pro_buf.dynamic_bass_amount_pct <= 100U)
                                                ? g_nvs_pro_buf.dynamic_bass_amount_pct : 100U;
        s_dsp_pro_cfg.output_trim_level = (g_nvs_pro_buf.flags >> 5) & 0x03U;
        int8_t tb = g_nvs_pro_buf.tone_bass_db_x10;
        int8_t tt = g_nvs_pro_buf.tone_treble_db_x10;
        if (tb < -60) tb = -60;
        if (tb > 60) tb = 60;
        if (tt < -60) tt = -60;
        if (tt > 60) tt = 60;
        s_dsp_pro_cfg.tone_bass_db_x10 = tb;
        s_dsp_pro_cfg.tone_treble_db_x10 = tt;
    } else if (req_pro == sizeof(peq_dsp_pro_nvs_v1_t)) {
        peq_dsp_pro_nvs_v1_t legacy_v1;
        memcpy(&legacy_v1, &g_nvs_pro_buf, sizeof(legacy_v1));
        if (legacy_v1.magic == PEQ_DSP_PRO_MAGIC_V1 &&
            legacy_v1.version == PEQ_DSP_PRO_VERSION_V1 &&
            calc_crc32((const uint8_t *)&legacy_v1, offsetof(peq_dsp_pro_nvs_v1_t, crc32)) == legacy_v1.crc32) {
            s_dsp_pro_cfg.tpdf_dither_enabled = (legacy_v1.flags & 0x01U) != 0U;
            s_dsp_pro_cfg.subsonic_filter_enabled = (legacy_v1.flags & 0x02U) != 0U;
            s_dsp_pro_cfg.vol_taper_log_enabled = (legacy_v1.flags & 0x04U) != 0U;
            s_dsp_pro_cfg.dynamic_bass_enabled = (legacy_v1.flags & 0x08U) != 0U;
            s_dsp_pro_cfg.dynamic_bass_amount_pct = (legacy_v1.dynamic_bass_amount_pct <= 100U)
                                                    ? legacy_v1.dynamic_bass_amount_pct : 100U;
            s_dsp_pro_cfg.output_trim_level = (legacy_v1.flags >> 5) & 0x03U;
            s_dsp_pro_cfg.tone_bass_db_x10 = 0;
            s_dsp_pro_cfg.tone_treble_db_x10 = 0;
            ESP_LOGI(TAG, "Migrated v0.5.x %s v1 -> v2 (Tone Control initialized to 0.0 dB)", NVS_KEY_DSP_PRO_V1);
        }
    }
}

void load_user_profile_nvs(void)
{
    nvs_io_init_mutex();
    nvs_io_lock();

    nvs_handle_t nvs_h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_h);
    if (err != ESP_OK) {
        nvs_io_unlock();
        return;
    }

    bool found_v3 = false;

    /* 1. Load NVS v3 global metadata */
    size_t req_meta = sizeof(peq_nvs_meta_v3_t);
    if (nvs_get_blob(nvs_h, NVS_KEY_META_V3, &g_nvs_meta_buf, &req_meta) == ESP_OK &&
        req_meta == sizeof(peq_nvs_meta_v3_t) &&
        g_nvs_meta_buf.magic == PEQ_META_MAGIC_V3 &&
        g_nvs_meta_buf.version == PEQ_META_VERSION_V3 &&
        calc_crc32((const uint8_t *)&g_nvs_meta_buf, offsetof(peq_nvs_meta_v3_t, crc32)) == g_nvs_meta_buf.crc32) {
        found_v3 = true;
        if (g_nvs_meta_buf.active_slot < PEQ_USER_SLOT_COUNT) {
            s_active_preset = (peq_preset_id_t)g_nvs_meta_buf.active_slot;
        }
        s_limiter_enabled = (g_nvs_meta_buf.limiter_enabled != 0);
        s_loudness_mode = (g_nvs_meta_buf.loudness_mode < PEQ_LOUDNESS_COUNT)
                          ? (peq_loudness_mode_t)g_nvs_meta_buf.loudness_mode : PEQ_LOUDNESS_OFF;
        s_oled_view = (g_nvs_meta_buf.oled_view < 5) ? g_nvs_meta_buf.oled_view : 0;
        s_fir_enabled = (g_nvs_meta_buf.fir_enabled != 0);
        s_auto_preamp_enabled = ((g_nvs_meta_buf.reserved & 0x01) != 0);
        s_auto_mute_sec = (g_nvs_meta_buf.auto_mute_sec <= 3600) ? g_nvs_meta_buf.auto_mute_sec : 3600;
        s_oled_dim_sec = (g_nvs_meta_buf.oled_dim_sec <= 3600) ? g_nvs_meta_buf.oled_dim_sec : 3600;

        peq_mixer_config_t tmp_mixer = g_nvs_meta_buf.mixer;
        if ((unsigned int)tmp_mixer.mode < MIXER_MODE_COUNT) {
            if (tmp_mixer.width_pct > 200) tmp_mixer.width_pct = 200;
            if (tmp_mixer.crossfeed_level > 3) tmp_mixer.crossfeed_level = 3;
            s_mixer = tmp_mixer;
        }
    }

    /* 2. Load each NVS v3 user slot (0..7) */
    for (int i = 0; i < PEQ_USER_SLOT_COUNT; i++) {
        char key[16];
        snprintf(key, sizeof(key), "peq_slot_%d", i);
        size_t req_slot = sizeof(peq_nvs_slot_v3_t);
        if (nvs_get_blob(nvs_h, key, &g_nvs_slot_buf, &req_slot) == ESP_OK &&
            req_slot == sizeof(peq_nvs_slot_v3_t) &&
            g_nvs_slot_buf.magic == PEQ_NVS_MAGIC_V3 &&
            g_nvs_slot_buf.version == PEQ_NVS_VERSION_V3 &&
            calc_crc32((const uint8_t *)&g_nvs_slot_buf, offsetof(peq_nvs_slot_v3_t, crc32)) == g_nvs_slot_buf.crc32) {
            g_nvs_v1_buf = g_nvs_slot_buf.left;
            sanitize_profile(&g_nvs_v1_buf);
            s_slots[i].left = g_nvs_v1_buf;
            g_nvs_v1_buf = g_nvs_slot_buf.right;
            sanitize_profile(&g_nvs_v1_buf);
            s_slots[i].linked_stereo = (g_nvs_slot_buf.linked_stereo != 0);
            s_slots[i].right = s_slots[i].linked_stereo ? s_slots[i].left : g_nvs_v1_buf;
            if (i == 0) found_v3 = true;
        }
    }

    /* 3. Load optional FIR taps */
    load_fir_channel_nvs(nvs_h, NVS_KEY_FIR_L, &s_fir_taps_l, s_fir_upload_l);
    load_fir_channel_nvs(nvs_h, NVS_KEY_FIR_R, &s_fir_taps_r, s_fir_upload_r);

    /* 3b. Load global harmonics configuration (harm_cfg_v1) */
    size_t req_harm = sizeof(peq_harm_nvs_v1_t);
    if (nvs_get_blob(nvs_h, NVS_KEY_HARM_V1, &g_nvs_harm_buf, &req_harm) == ESP_OK &&
        req_harm == sizeof(peq_harm_nvs_v1_t) &&
        g_nvs_harm_buf.magic == PEQ_HARM_MAGIC_V1 &&
        g_nvs_harm_buf.version == PEQ_HARM_VERSION_V1 &&
        calc_crc32((const uint8_t *)&g_nvs_harm_buf, offsetof(peq_harm_nvs_v1_t, crc32)) == g_nvs_harm_buf.crc32) {
        peq_harmonics_cfg_t loaded_harm;
        memset(&loaded_harm, 0, sizeof(loaded_harm));
        loaded_harm.bass_enabled = (g_nvs_harm_buf.bass_enabled != 0U);
        loaded_harm.bass_amount_pct = g_nvs_harm_buf.bass_amount_pct;
        loaded_harm.bass_freq_hz = g_nvs_harm_buf.bass_freq_hz;
        loaded_harm.exciter_enabled = (g_nvs_harm_buf.exciter_enabled != 0U);
        loaded_harm.exciter_mode = (peq_exciter_mode_t)g_nvs_harm_buf.exciter_mode;
        loaded_harm.exciter_amount_pct = g_nvs_harm_buf.exciter_amount_pct;
        loaded_harm.exciter_freq_hz = g_nvs_harm_buf.exciter_freq_hz;
        clamp_harmonics_cfg(&loaded_harm);
        s_harm_cfg = loaded_harm;
    }

    /* 3c. Load DSP Pro + Tone Control */
    load_dsp_pro_nvs(nvs_h);

    /* 4. Migrate legacy v0.1.0 NVS v2 / v1 into Slot 0 if NVS v3 absent */
    if (!found_v3) {
        size_t req_v2 = sizeof(peq_nvs_v2_t);
        if (nvs_get_blob(nvs_h, NVS_KEY_USER_V2, &g_nvs_v2_buf, &req_v2) == ESP_OK &&
            req_v2 == sizeof(peq_nvs_v2_t) &&
            g_nvs_v2_buf.magic == PEQ_NVS_MAGIC_V2 &&
            g_nvs_v2_buf.version == PEQ_NVS_VERSION_V2 &&
            calc_crc32((const uint8_t *)&g_nvs_v2_buf, offsetof(peq_nvs_v2_t, crc32)) == g_nvs_v2_buf.crc32) {
            g_nvs_v1_buf = g_nvs_v2_buf.left;
            sanitize_profile(&g_nvs_v1_buf);
            s_slots[0].left = g_nvs_v1_buf;
            g_nvs_v1_buf = g_nvs_v2_buf.right;
            sanitize_profile(&g_nvs_v1_buf);
            peq_mixer_config_t tmp_m = g_nvs_v2_buf.mixer;
            s_slots[0].linked_stereo = (g_nvs_v2_buf.linked_stereo != 0);
            s_slots[0].right = s_slots[0].linked_stereo ? s_slots[0].left : g_nvs_v1_buf;
            if ((unsigned int)tmp_m.mode < MIXER_MODE_COUNT) {
                s_mixer = tmp_m;
            }
            ESP_LOGI(TAG, "Migrated v0.1.0 NVS v2 profile into Slot 0 (\"%s\")", s_slots[0].left.name);
        } else {
            size_t req_v1 = sizeof(peq_profile_t);
            if (nvs_get_blob(nvs_h, NVS_KEY_USER_V1, &g_nvs_v1_buf, &req_v1) == ESP_OK &&
                req_v1 == sizeof(peq_profile_t)) {
                sanitize_profile(&g_nvs_v1_buf);
                s_slots[0].linked_stereo = true;
                s_slots[0].left = g_nvs_v1_buf;
                s_slots[0].right = g_nvs_v1_buf;
                ESP_LOGI(TAG, "Migrated legacy NVS v1 profile into Slot 0 (\"%s\")", s_slots[0].left.name);
            }
        }
    }

    nvs_close(nvs_h);
    nvs_io_unlock();
}
