/*
 * ESP32-S3 WebHID Outbound Report Builders & Telemetry Senders (0x4551 framing)
 */

#include "usb_hid.h"
#include "usb_internal.h"

#include <math.h>
#include <string.h>

#include "esp_err.h"
#include "tusb.h"
#include "class/hid/hid_device.h"

#include "dsp_peq.h"

static bool webhid_build_band_packet(uint8_t band_idx, peq_channel_t ch, webhid_peq_packet_t *pkt)
{
    if (!pkt) return false;

    peq_mixer_config_t mixer;
    if (peq_dsp_get_mixer(&mixer) != ESP_OK) {
        memset(&mixer, 0, sizeof(mixer));
    }

    if (band_idx == WEBHID_REPORT_SUB_MATRIX) {
        memset(pkt, 0, sizeof(*pkt));
        pkt->magic = WEBHID_MAGIC_16;
        pkt->cmd = WEBHID_CMD_SET_MIXER;
        pkt->band_idx = (uint8_t)mixer.mode;
        pkt->filter_type = (uint8_t)mixer.balance;
        pkt->enabled = mixer.width_pct;
        pkt->freq_hz = (uint16_t)mixer.crossfeed_level;
        memcpy(&pkt->reserved[0], &mixer.custom_matrix[0][0], sizeof(float) * 4);
        return true;
    }

    if (band_idx == WEBHID_REPORT_SUB_EXT_STATE) {
        peq_dynamics_cfg_t dyn;
        peq_dsp_get_dynamics_cfg(&dyn);
        char slot_name[PEQ_SLOT_NAME_MAX] = {0};
        peq_preset_id_t active = peq_dsp_get_current_preset(slot_name);
        uint32_t sr = webhid_peq_get_sample_rate();
        uint16_t fir_max = peq_dsp_get_fir_max_taps_for_sr((int)sr);

        uint8_t flags = (dyn.limiter_enabled ? 0x01 : 0x00) |
                        (((uint8_t)dyn.loudness_mode & 0x03) << 1) |
                        (dyn.fir_enabled ? 0x08 : 0x00) |
                        (((uint8_t)dyn.oled_view & 0x03) << 4) |
                        (dyn.auto_preamp_enabled ? 0x40 : 0x00);

        memset(pkt, 0, sizeof(*pkt));
        pkt->magic = WEBHID_MAGIC_16;
        pkt->cmd = WEBHID_CMD_SET_DYNAMICS;
        pkt->band_idx = WEBHID_REPORT_SUB_EXT_STATE;
        pkt->filter_type = (uint8_t)active;
        pkt->enabled = flags;
        pkt->freq_hz = dyn.auto_mute_sec;
        pkt->gain_db_x10 = (int16_t)dyn.oled_dim_sec;
        pkt->q_x100 = dyn.fir_taps_l;
        memcpy(&pkt->reserved[0], slot_name, 16);
        memcpy(&pkt->reserved[16], &dyn.fir_taps_r, sizeof(uint16_t));
        memcpy(&pkt->reserved[18], &fir_max, sizeof(uint16_t));

        peq_harmonics_cfg_t harm;
        peq_dsp_get_harmonics_cfg(&harm);
        uint8_t harm_flags = (harm.bass_enabled ? 0x01 : 0x00) |
                             (harm.exciter_enabled ? 0x02 : 0x00) |
                             (((uint8_t)harm.exciter_mode & 0x03) << 2);
        uint16_t bass_hz = harm.bass_freq_hz;
        uint16_t exc_hz = harm.exciter_freq_hz;
        pkt->reserved[20] = harm_flags;
        pkt->reserved[21] = harm.bass_amount_pct;
        pkt->reserved[22] = harm.exciter_amount_pct;
        memcpy(&pkt->reserved[23], &bass_hz, sizeof(uint16_t));
        memcpy(&pkt->reserved[25], &exc_hz, sizeof(uint16_t));
        int auto_att_x10 = (int)roundf(fabsf(dyn.auto_preamp_db) * 10.0f);
        if (auto_att_x10 < 0) auto_att_x10 = 0;
        if (auto_att_x10 > 180) auto_att_x10 = 180;
        pkt->reserved[27] = (uint8_t)auto_att_x10;

        /* v0.5.0+ / v0.6.0 DSP Pro & Tone Control telemetry mirrored in reserved[28..33] (bytes 40..45) */
        peq_dsp_pro_cfg_t pro;
        peq_dsp_get_pro_cfg(&pro);
        uint8_t pro_flags = (pro.tpdf_dither_enabled ? 0x01U : 0U) |
                            (pro.subsonic_filter_enabled ? 0x02U : 0U) |
                            (pro.vol_taper_log_enabled ? 0x04U : 0U) |
                            (pro.dynamic_bass_enabled ? 0x08U : 0U) |
                            (dyn.auto_preamp_enabled ? 0x10U : 0U) |
                            ((pro.output_trim_level & 0x03U) << 5);
        pkt->reserved[28] = 2U; /* DSP Pro telemetry schema version 2 (adds Tone Control in reserved[32..33]) */
        pkt->reserved[29] = pro_flags;
        pkt->reserved[30] = pro.dynamic_bass_amount_pct;
        pkt->reserved[31] = dyn.oled_view;
        pkt->reserved[32] = (uint8_t)pro.tone_bass_db_x10;
        pkt->reserved[33] = (uint8_t)pro.tone_treble_db_x10;
        return true;
    }

    if (band_idx >= PEQ_MAX_BANDS) {
        return false;
    }

    peq_profile_t profile;
    peq_preset_id_t active = peq_dsp_get_current_preset(NULL);
    if (peq_dsp_get_profile_ch(active, ch, &profile) != ESP_OK) {
        return false;
    }

    uint32_t sr = webhid_peq_get_sample_rate();
    int16_t preamp_x10 = (int16_t)roundf(profile.preamp_gain_db * 10.0f);
    uint8_t flags = (peq_dsp_is_linked_stereo() ? 0x01 : 0x00) |
                    (peq_dsp_get_ab_bypass() ? 0x02 : 0x00);

    memset(pkt, 0, sizeof(*pkt));
    pkt->magic = WEBHID_MAGIC_16;
    pkt->cmd = WEBHID_CMD_GET_ACTIVE_PROFILE;
    pkt->band_idx = band_idx;
    pkt->filter_type = (uint8_t)profile.bands[band_idx].type;
    pkt->enabled = profile.bands[band_idx].enabled ? 1 : 0;
    pkt->freq_hz = (uint16_t)roundf(profile.bands[band_idx].freq_hz);
    pkt->gain_db_x10 = (int16_t)roundf(profile.bands[band_idx].gain_db * 10.0f);
    pkt->q_x100 = (uint16_t)roundf(profile.bands[band_idx].q_factor * 100.0f);
    pkt->reserved[0] = profile.num_bands;
    pkt->reserved[1] = (uint8_t)ch;
    pkt->reserved[2] = flags;
    pkt->reserved[3] = (uint8_t)active;
    memcpy(&pkt->reserved[4], &preamp_x10, sizeof(preamp_x10));
    pkt->reserved[6] = (uint8_t)mixer.mode;
    pkt->reserved[7] = (uint8_t)mixer.balance;
    pkt->reserved[8] = mixer.width_pct;
    pkt->reserved[9] = mixer.crossfeed_level;
    memcpy(&pkt->reserved[10], &sr, sizeof(sr));
    return true;
}

/* Invoked when host requests a report via GET_REPORT */
uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer, uint16_t reqlen)
{
    (void)instance; (void)report_id; (void)report_type;
    if (reqlen < sizeof(webhid_peq_packet_t)) {
        return 0;
    }

    webhid_peq_packet_t pkt;
    if (!webhid_build_band_packet(0, PEQ_CH_LEFT, &pkt)) {
        return 0;
    }
    memcpy(buffer, &pkt, sizeof(pkt));
    return sizeof(pkt);
}

/* Invoked when host sends a report via SET_REPORT (WebHID live tuning packets).
 * Defined alongside tud_hid_get_report_cb so lib__idf_main.a always pulls in usb_hid.c. */
void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer, uint16_t bufsize)
{
    (void)instance; (void)report_id; (void)report_type;
    webhid_hid_handle_set_report(buffer, bufsize);
}

esp_err_t webhid_peq_send_band_report_ch(uint8_t band_idx, peq_channel_t ch)
{
    if (band_idx != WEBHID_REPORT_SUB_MATRIX &&
        band_idx != WEBHID_REPORT_SUB_EXT_STATE &&
        band_idx >= PEQ_MAX_BANDS) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!tud_hid_n_ready(0)) return ESP_ERR_NOT_FOUND;

    webhid_peq_packet_t pkt;
    if (!webhid_build_band_packet(band_idx, ch, &pkt)) {
        return ESP_FAIL;
    }

    bool res = tud_hid_n_report(0, 0, &pkt, sizeof(pkt));
    return res ? ESP_OK : ESP_FAIL;
}

esp_err_t webhid_peq_send_band_report(uint8_t band_idx)
{
    return webhid_peq_send_band_report_ch(band_idx, PEQ_CH_LEFT);
}

esp_err_t webhid_peq_notify_state_changed(void)
{
    return webhid_peq_send_band_report(WEBHID_REPORT_SUB_EXT_STATE);
}
