/*
 * ESP32-S3 DSP NVS Persistence — Defaults, Sanitization & CRC32 Delta Commits
 *
 * Boot loader & legacy migration live in main/dsp/dsp_nvs_load.c.
 */

#include "dsp_nvs_internal.h"
#include "freertos/semphr.h"

/* Core 0 static BSS scratch buffers for NVS serialization (eliminates >2 KB stack frames on tusb_task / ctrl_disp) */
static SemaphoreHandle_t    s_nvs_io_mutex = NULL;
peq_nvs_slot_v3_t           g_nvs_slot_buf;
static peq_nvs_slot_v3_t    s_nvs_slot_existing;
peq_nvs_meta_v3_t           g_nvs_meta_buf;
static peq_nvs_meta_v3_t    s_nvs_meta_existing;
peq_fir_nvs_t               g_nvs_fir_buf;
static peq_fir_nvs_t        s_nvs_fir_existing;
peq_harm_nvs_v1_t           g_nvs_harm_buf;
static peq_harm_nvs_v1_t    s_nvs_harm_existing;
peq_dsp_pro_nvs_v2_t        g_nvs_pro_buf;
static peq_dsp_pro_nvs_v2_t s_nvs_pro_existing;
peq_nvs_v2_t                g_nvs_v2_buf;
peq_profile_t               g_nvs_v1_buf;

void nvs_io_init_mutex(void)
{
    if (!s_nvs_io_mutex) {
        s_nvs_io_mutex = xSemaphoreCreateMutex();
    }
}

void nvs_io_lock(void)
{
    if (s_nvs_io_mutex) {
        xSemaphoreTake(s_nvs_io_mutex, portMAX_DELAY);
    }
}

void nvs_io_unlock(void)
{
    if (s_nvs_io_mutex) {
        xSemaphoreGive(s_nvs_io_mutex);
    }
}

uint32_t calc_crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFUL;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ ((crc & 1U) ? 0xEDB88320UL : 0UL);
        }
    }
    return ~crc;
}

void init_flat_profile(peq_profile_t *prof, const char *slot_name)
{
    memset(prof, 0, sizeof(*prof));
    snprintf(prof->name, sizeof(prof->name), "%.23s", slot_name ? slot_name : "User");
    prof->num_bands = PEQ_DEFAULT_NUM_BANDS;
    prof->preamp_gain_db = 0.0f;

    /* 5 ISO starter bands seeded @ 0.0 dB Reference Flat (passthrough in DSP when 0.0 dB) */
    prof->bands[0] = (peq_band_param_t){PEQ_FILTER_LOW_SHELF,   80.0f,   0.0f, 0.71f, true};
    prof->bands[1] = (peq_band_param_t){PEQ_FILTER_PEAKING,     250.0f,  0.0f, 1.00f, true};
    prof->bands[2] = (peq_band_param_t){PEQ_FILTER_PEAKING,     1000.0f, 0.0f, 1.00f, true};
    prof->bands[3] = (peq_band_param_t){PEQ_FILTER_PEAKING,     4000.0f, 0.0f, 1.00f, true};
    prof->bands[4] = (peq_band_param_t){PEQ_FILTER_HIGH_SHELF,  10000.0f,0.0f, 0.71f, true};
    for (int i = 5; i < PEQ_MAX_BANDS; i++) {
        prof->bands[i] = (peq_band_param_t){PEQ_FILTER_BYPASS, 1000.0f, 0.0f, 1.00f, false};
    }
}

void setup_default_slots(void)
{
    for (int i = 0; i < PEQ_USER_SLOT_COUNT; i++) {
        char default_name[PEQ_SLOT_NAME_MAX];
        snprintf(default_name, sizeof(default_name), "Slot %d", i + 1);
        s_slots[i].linked_stereo = true;
        init_flat_profile(&s_slots[i].left, default_name);
        init_flat_profile(&s_slots[i].right, default_name);
    }
    s_active_preset = PEQ_SLOT_0;
    s_limiter_enabled = true;
    s_loudness_mode = PEQ_LOUDNESS_OFF;
    s_oled_view = 0;
    s_auto_mute_sec = 10;
    s_oled_dim_sec = 60;
    s_fir_enabled = false;
    s_fir_taps_l = 0;
    s_fir_taps_r = 0;
    setup_default_mixer(&s_mixer);
    setup_default_harmonics(&s_harm_cfg);
}

void sanitize_profile(peq_profile_t *prof)
{
    if (prof->num_bands == 0 || prof->num_bands > PEQ_MAX_BANDS) {
        prof->num_bands = PEQ_DEFAULT_NUM_BANDS;
    }
    if (!isfinite(prof->preamp_gain_db)) {
        prof->preamp_gain_db = 0.0f;
    }
    if (prof->preamp_gain_db < -12.0f) prof->preamp_gain_db = -12.0f;
    if (prof->preamp_gain_db > 0.0f) prof->preamp_gain_db = 0.0f;
    for (int i = 0; i < PEQ_MAX_BANDS; i++) {
        peq_band_param_t *b = &prof->bands[i];
        if ((unsigned int)b->type >= PEQ_FILTER_TYPE_COUNT) {
            b->type = PEQ_FILTER_BYPASS;
            b->enabled = false;
        }
        if (!isfinite(b->freq_hz)) b->freq_hz = 1000.0f;
        if (b->freq_hz < 20.0f) b->freq_hz = 20.0f;
        if (b->freq_hz > 20000.0f) b->freq_hz = 20000.0f;
        if (!isfinite(b->gain_db)) b->gain_db = 0.0f;
        if (b->gain_db < -24.0f) b->gain_db = -24.0f;
        if (b->gain_db > 12.0f) b->gain_db = 12.0f;
        if (!isfinite(b->q_factor)) b->q_factor = 1.0f;
        if (b->q_factor < 0.10f) b->q_factor = 0.10f;
        if (b->q_factor > 10.00f) b->q_factor = 10.00f;
    }
    prof->name[sizeof(prof->name) - 1] = '\0';
}

esp_err_t save_slot_nvs_internal(int slot_id)
{
    if (slot_id < 0 || slot_id >= PEQ_USER_SLOT_COUNT) return ESP_ERR_INVALID_ARG;

    nvs_io_lock();
    memset(&g_nvs_slot_buf, 0, sizeof(g_nvs_slot_buf));
    g_nvs_slot_buf.magic = PEQ_NVS_MAGIC_V3;
    g_nvs_slot_buf.version = PEQ_NVS_VERSION_V3;

    taskENTER_CRITICAL(&s_peq_lock);
    g_nvs_slot_buf.linked_stereo = s_slots[slot_id].linked_stereo ? 1 : 0;
    g_nvs_slot_buf.left = s_slots[slot_id].left;
    g_nvs_slot_buf.right = s_slots[slot_id].linked_stereo ? s_slots[slot_id].left : s_slots[slot_id].right;
    taskEXIT_CRITICAL(&s_peq_lock);

    g_nvs_slot_buf.left.name[sizeof(g_nvs_slot_buf.left.name) - 1] = '\0';
    g_nvs_slot_buf.right.name[sizeof(g_nvs_slot_buf.right.name) - 1] = '\0';
    g_nvs_slot_buf.crc32 = calc_crc32((const uint8_t *)&g_nvs_slot_buf, offsetof(peq_nvs_slot_v3_t, crc32));

    char key[16];
    snprintf(key, sizeof(key), "peq_slot_%d", slot_id);

    nvs_handle_t nvs_h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_h);
    if (err != ESP_OK) {
        nvs_io_unlock();
        return err;
    }

    size_t sz = sizeof(peq_nvs_slot_v3_t);
    bool needs_write = true;
    if (nvs_get_blob(nvs_h, key, &s_nvs_slot_existing, &sz) == ESP_OK &&
        sz == sizeof(peq_nvs_slot_v3_t) &&
        memcmp(&s_nvs_slot_existing, &g_nvs_slot_buf, sizeof(peq_nvs_slot_v3_t)) == 0) {
        needs_write = false;
    }

    if (needs_write) {
        err = nvs_set_blob(nvs_h, key, &g_nvs_slot_buf, sizeof(peq_nvs_slot_v3_t));
        if (err == ESP_OK) {
            err = nvs_commit(nvs_h);
            char log_name[PEQ_SLOT_NAME_MAX];
            memcpy(log_name, g_nvs_slot_buf.left.name, sizeof(log_name));
            log_name[sizeof(log_name) - 1] = '\0';
            ESP_LOGI(TAG, "Committed NVS v3 %s (\"%s\")", key, log_name);
        }
    }
    nvs_close(nvs_h);
    nvs_io_unlock();
    return err;
}

esp_err_t save_meta_nvs_internal(void)
{
    nvs_io_lock();
    memset(&g_nvs_meta_buf, 0, sizeof(g_nvs_meta_buf));
    g_nvs_meta_buf.magic = PEQ_META_MAGIC_V3;
    g_nvs_meta_buf.version = PEQ_META_VERSION_V3;

    taskENTER_CRITICAL(&s_peq_lock);
    g_nvs_meta_buf.active_slot = (uint8_t)s_active_preset;
    g_nvs_meta_buf.limiter_enabled = s_limiter_enabled ? 1 : 0;
    g_nvs_meta_buf.loudness_mode = (uint8_t)s_loudness_mode;
    g_nvs_meta_buf.oled_view = s_oled_view;
    g_nvs_meta_buf.fir_enabled = s_fir_enabled ? 1 : 0;
    g_nvs_meta_buf.reserved = s_auto_preamp_enabled ? 0x01 : 0x00;
    g_nvs_meta_buf.auto_mute_sec = s_auto_mute_sec;
    g_nvs_meta_buf.oled_dim_sec = s_oled_dim_sec;
    g_nvs_meta_buf.mixer = s_mixer;
    taskEXIT_CRITICAL(&s_peq_lock);

    g_nvs_meta_buf.crc32 = calc_crc32((const uint8_t *)&g_nvs_meta_buf, offsetof(peq_nvs_meta_v3_t, crc32));

    nvs_handle_t nvs_h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_h);
    if (err != ESP_OK) {
        nvs_io_unlock();
        return err;
    }

    size_t sz = sizeof(peq_nvs_meta_v3_t);
    bool needs_write = true;
    if (nvs_get_blob(nvs_h, NVS_KEY_META_V3, &s_nvs_meta_existing, &sz) == ESP_OK &&
        sz == sizeof(peq_nvs_meta_v3_t) &&
        memcmp(&s_nvs_meta_existing, &g_nvs_meta_buf, sizeof(peq_nvs_meta_v3_t)) == 0) {
        needs_write = false;
    }

    if (needs_write) {
        err = nvs_set_blob(nvs_h, NVS_KEY_META_V3, &g_nvs_meta_buf, sizeof(peq_nvs_meta_v3_t));
        if (err == ESP_OK) {
            err = nvs_commit(nvs_h);
        }
    }
    nvs_close(nvs_h);
    nvs_io_unlock();
    return err;
}

void save_fir_nvs_internal(peq_channel_t ch)
{
    const char *key = (ch == PEQ_CH_RIGHT) ? NVS_KEY_FIR_R : NVS_KEY_FIR_L;

    nvs_io_lock();
    memset(&g_nvs_fir_buf, 0, sizeof(g_nvs_fir_buf));
    g_nvs_fir_buf.magic = PEQ_FIR_MAGIC;

    taskENTER_CRITICAL(&s_peq_lock);
    uint16_t count = (ch == PEQ_CH_RIGHT) ? s_fir_taps_r : s_fir_taps_l;
    if (count > PEQ_FIR_MAX_TAPS_48K) count = PEQ_FIR_MAX_TAPS_48K;
    g_nvs_fir_buf.num_taps = count;
    if (count > 0) {
        const float *src = (ch == PEQ_CH_RIGHT) ? s_fir_upload_r : s_fir_upload_l;
        memcpy(g_nvs_fir_buf.taps, src, sizeof(float) * count);
    }
    taskEXIT_CRITICAL(&s_peq_lock);

    g_nvs_fir_buf.crc32 = calc_crc32((const uint8_t *)&g_nvs_fir_buf, offsetof(peq_fir_nvs_t, crc32));

    nvs_handle_t nvs_h;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_h) != ESP_OK) {
        nvs_io_unlock();
        return;
    }

    size_t sz = sizeof(peq_fir_nvs_t);
    bool needs_write = true;
    if (nvs_get_blob(nvs_h, key, &s_nvs_fir_existing, &sz) == ESP_OK &&
        sz == sizeof(peq_fir_nvs_t) &&
        memcmp(&s_nvs_fir_existing, &g_nvs_fir_buf, sizeof(peq_fir_nvs_t)) == 0) {
        needs_write = false;
    }
    if (needs_write) {
        if (nvs_set_blob(nvs_h, key, &g_nvs_fir_buf, sizeof(peq_fir_nvs_t)) == ESP_OK) {
            nvs_commit(nvs_h);
        }
    }
    nvs_close(nvs_h);
    nvs_io_unlock();
}

esp_err_t save_harm_nvs_internal(void)
{
    nvs_io_lock();
    memset(&g_nvs_harm_buf, 0, sizeof(g_nvs_harm_buf));
    g_nvs_harm_buf.magic = PEQ_HARM_MAGIC_V1;
    g_nvs_harm_buf.version = PEQ_HARM_VERSION_V1;

    taskENTER_CRITICAL(&s_peq_lock);
    peq_harmonics_cfg_t snap = s_harm_cfg;
    taskEXIT_CRITICAL(&s_peq_lock);

    clamp_harmonics_cfg(&snap);
    g_nvs_harm_buf.bass_enabled = snap.bass_enabled ? 1U : 0U;
    g_nvs_harm_buf.bass_amount_pct = snap.bass_amount_pct;
    g_nvs_harm_buf.bass_freq_hz = snap.bass_freq_hz;
    g_nvs_harm_buf.exciter_enabled = snap.exciter_enabled ? 1U : 0U;
    g_nvs_harm_buf.exciter_mode = (uint8_t)snap.exciter_mode;
    g_nvs_harm_buf.exciter_amount_pct = snap.exciter_amount_pct;
    g_nvs_harm_buf.exciter_freq_hz = snap.exciter_freq_hz;
    g_nvs_harm_buf.crc32 = calc_crc32((const uint8_t *)&g_nvs_harm_buf, offsetof(peq_harm_nvs_v1_t, crc32));

    nvs_handle_t nvs_h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_h);
    if (err != ESP_OK) {
        nvs_io_unlock();
        return err;
    }

    size_t sz = sizeof(peq_harm_nvs_v1_t);
    bool needs_write = true;
    if (nvs_get_blob(nvs_h, NVS_KEY_HARM_V1, &s_nvs_harm_existing, &sz) == ESP_OK &&
        sz == sizeof(peq_harm_nvs_v1_t) &&
        memcmp(&s_nvs_harm_existing, &g_nvs_harm_buf, sizeof(peq_harm_nvs_v1_t)) == 0) {
        needs_write = false;
    }

    if (needs_write) {
        err = nvs_set_blob(nvs_h, NVS_KEY_HARM_V1, &g_nvs_harm_buf, sizeof(peq_harm_nvs_v1_t));
        if (err == ESP_OK) {
            err = nvs_commit(nvs_h);
            ESP_LOGI(TAG, "Committed NVS %s (bass=%u/%u%%@%uHz, exc=%u/%u/%u%%@%uHz)",
                     NVS_KEY_HARM_V1,
                     (unsigned)g_nvs_harm_buf.bass_enabled, (unsigned)g_nvs_harm_buf.bass_amount_pct, (unsigned)g_nvs_harm_buf.bass_freq_hz,
                     (unsigned)g_nvs_harm_buf.exciter_enabled, (unsigned)g_nvs_harm_buf.exciter_mode,
                     (unsigned)g_nvs_harm_buf.exciter_amount_pct, (unsigned)g_nvs_harm_buf.exciter_freq_hz);
        }
    }
    nvs_close(nvs_h);
    nvs_io_unlock();
    return err;
}

void setup_default_dsp_pro(peq_dsp_pro_cfg_t *cfg)
{
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->tpdf_dither_enabled = true;
    cfg->subsonic_filter_enabled = false;
    cfg->vol_taper_log_enabled = false;
    cfg->dynamic_bass_enabled = false;
    cfg->dynamic_bass_amount_pct = 40;
    cfg->output_trim_level = 0;
    cfg->tone_bass_db_x10 = 0;
    cfg->tone_treble_db_x10 = 0;
}

esp_err_t save_dsp_pro_nvs_internal(void)
{
    nvs_io_lock();
    memset(&g_nvs_pro_buf, 0, sizeof(g_nvs_pro_buf));
    g_nvs_pro_buf.magic = PEQ_DSP_PRO_MAGIC_V1;
    g_nvs_pro_buf.version = PEQ_DSP_PRO_VERSION_V2;

    taskENTER_CRITICAL(&s_peq_lock);
    peq_dsp_pro_cfg_t snap = s_dsp_pro_cfg;
    taskEXIT_CRITICAL(&s_peq_lock);

    if (snap.dynamic_bass_amount_pct > 100) snap.dynamic_bass_amount_pct = 100;
    if (snap.output_trim_level > 3) snap.output_trim_level = 3;
    if (snap.tone_bass_db_x10 < -60) snap.tone_bass_db_x10 = -60;
    if (snap.tone_bass_db_x10 > 60) snap.tone_bass_db_x10 = 60;
    if (snap.tone_treble_db_x10 < -60) snap.tone_treble_db_x10 = -60;
    if (snap.tone_treble_db_x10 > 60) snap.tone_treble_db_x10 = 60;

    g_nvs_pro_buf.flags = (snap.tpdf_dither_enabled ? 0x01U : 0U) |
                          (snap.subsonic_filter_enabled ? 0x02U : 0U) |
                          (snap.vol_taper_log_enabled ? 0x04U : 0U) |
                          (snap.dynamic_bass_enabled ? 0x08U : 0U) |
                          ((snap.output_trim_level & 0x03U) << 5);
    g_nvs_pro_buf.dynamic_bass_amount_pct = snap.dynamic_bass_amount_pct;
    g_nvs_pro_buf.tone_bass_db_x10 = snap.tone_bass_db_x10;
    g_nvs_pro_buf.tone_treble_db_x10 = snap.tone_treble_db_x10;
    g_nvs_pro_buf.crc32 = calc_crc32((const uint8_t *)&g_nvs_pro_buf, offsetof(peq_dsp_pro_nvs_v2_t, crc32));

    nvs_handle_t nvs_h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_h);
    if (err != ESP_OK) {
        nvs_io_unlock();
        return err;
    }

    size_t sz = sizeof(peq_dsp_pro_nvs_v2_t);
    bool needs_write = true;
    if (nvs_get_blob(nvs_h, NVS_KEY_DSP_PRO_V1, &s_nvs_pro_existing, &sz) == ESP_OK &&
        sz == sizeof(peq_dsp_pro_nvs_v2_t) &&
        memcmp(&s_nvs_pro_existing, &g_nvs_pro_buf, sizeof(peq_dsp_pro_nvs_v2_t)) == 0) {
        needs_write = false;
    }

    if (needs_write) {
        err = nvs_set_blob(nvs_h, NVS_KEY_DSP_PRO_V1, &g_nvs_pro_buf, sizeof(peq_dsp_pro_nvs_v2_t));
        if (err == ESP_OK) {
            err = nvs_commit(nvs_h);
            ESP_LOGI(TAG, "Committed NVS %s v2 (flags=0x%02X, dyn_bass=%u%%, toneB=%+.1fdB, toneT=%+.1fdB)",
                     NVS_KEY_DSP_PRO_V1, (unsigned)g_nvs_pro_buf.flags,
                     (unsigned)g_nvs_pro_buf.dynamic_bass_amount_pct,
                     (double)g_nvs_pro_buf.tone_bass_db_x10 * 0.1,
                     (double)g_nvs_pro_buf.tone_treble_db_x10 * 0.1);
        }
    }
    nvs_close(nvs_h);
    nvs_io_unlock();
    return err;
}
