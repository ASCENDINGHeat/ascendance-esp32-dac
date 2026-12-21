#include "ui_oled.h"
#include "ui_oled_internal.h"
#include "ui_ssd1306.h"
#include "board_pins.h"
#include "dsp_peq.h"
#include "usb_hid.h"

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"

#define TAG "OLED"
#define OLED_BLANK_SEC 180U

static SemaphoreHandle_t s_ui_mutex = NULL;
static ui_display_state_t s_current_state;

static ui_mode_t s_current_ui_mode = UI_MODE_PLAYBACK;
static ui_menu_state_t s_current_menu_state;
static ui_eq_adjust_state_t s_current_eq_state;
static oled_playback_view_t s_playback_view = OLED_VIEW_HUD;

/* Temporary overlay counters (in 100ms UI ticks) */
static int s_overlay_vol_timeout = 0;
static int s_overlay_vol_val = 0;
static int s_overlay_eq_timeout = 0;
static char s_overlay_eq_name[24] = {0};

/* Dirty flag for PEQ curve cache owned by ui_oled_views.c */
static bool s_curve_dirty = true;
static bool s_unsaved_dirty = false;

/* Burn-in / Activity / Power state */
static TickType_t s_last_activity_tick = 0;
static uint16_t   s_dim_sec = 60;
static bool       s_is_dimmed = false;
static bool       s_is_blanked = false;
static bool       s_usb_suspended = false;
static int        s_probe_tick_cnt = 0;
static int        s_frame_tick_cnt = 0;

void ui_oled_get_playback_snapshot(ui_display_state_t *out_state,
                                   oled_playback_view_t *out_view,
                                   int *out_vol_timeout,
                                   int *out_vol_val,
                                   int *out_eq_timeout,
                                   char *out_eq_name,
                                   size_t eq_name_sz)
{
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    *out_state = s_current_state;
    *out_view = s_playback_view;
    *out_vol_timeout = s_overlay_vol_timeout;
    *out_vol_val = s_overlay_vol_val;
    *out_eq_timeout = s_overlay_eq_timeout;
    if (out_eq_name && eq_name_sz > 0) {
        snprintf(out_eq_name, eq_name_sz, "%.23s", s_overlay_eq_name);
    }
    if (s_overlay_vol_timeout > 0) s_overlay_vol_timeout--;
    if (s_overlay_eq_timeout > 0) s_overlay_eq_timeout--;
    xSemaphoreGive(s_ui_mutex);
}

bool ui_oled_consume_curve_dirty(void)
{
    if (!s_ui_mutex) return false;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    bool dirty = s_curve_dirty;
    s_curve_dirty = false;
    xSemaphoreGive(s_ui_mutex);
    return dirty;
}

void ui_oled_get_menu_snapshot(ui_menu_state_t *out_menu)
{
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    *out_menu = s_current_menu_state;
    xSemaphoreGive(s_ui_mutex);
}

void ui_oled_get_eq_snapshot(ui_eq_adjust_state_t *out_eq)
{
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    *out_eq = s_current_eq_state;
    xSemaphoreGive(s_ui_mutex);
}

static void render_screen(void)
{
    ui_mode_t mode;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    mode = s_current_ui_mode;
    xSemaphoreGive(s_ui_mutex);

    switch (mode) {
    case UI_MODE_MENU:
        ui_oled_render_menu_screen();
        break;
    case UI_MODE_EQ_ADJUST:
        ui_oled_render_eq_adjust_screen();
        break;
    case UI_MODE_PLAYBACK:
    default:
        ui_oled_render_playback_screen();
        break;
    }
}

static void oled_ui_task(void *pvParameters)
{
    (void)pvParameters;
    ESP_LOGI(TAG, "OLED UI rendering task started on Core 0.");
    while (1) {
        s_frame_tick_cnt++;

        if (!ssd1306_is_online()) {
            s_probe_tick_cnt++;
            if (s_probe_tick_cnt >= 20) { // Non-blocking 2 s hot-plug probe
                s_probe_tick_cnt = 0;
                if (ssd1306_probe_and_init() == ESP_OK) {
                    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
                    s_is_dimmed = false;
                    s_is_blanked = false;
                    xSemaphoreGive(s_ui_mutex);
                }
            }
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
        bool suspended = s_usb_suspended;
        TickType_t last_act = s_last_activity_tick;
        uint16_t dim_sec = s_dim_sec;
        bool blanked = s_is_blanked;
        bool dimmed = s_is_dimmed;
        xSemaphoreGive(s_ui_mutex);

        if (suspended) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        bool send_blank = false;
        bool send_dim = false;
        if (dim_sec > 0 && !webhid_peq_is_streaming()) {
            uint32_t idle_sec = (uint32_t)(pdTICKS_TO_MS(xTaskGetTickCount() - last_act) / 1000U);
            xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
            if (!s_usb_suspended && s_last_activity_tick == last_act) {
                if (!s_is_blanked && idle_sec >= OLED_BLANK_SEC) {
                    s_is_blanked = true;
                    blanked = true;
                    send_blank = true;
                } else if (!s_is_blanked && !s_is_dimmed && idle_sec >= dim_sec) {
                    s_is_dimmed = true;
                    dimmed = true;
                    send_dim = true;
                }
            }
            blanked = s_is_blanked;
            dimmed = s_is_dimmed;
            xSemaphoreGive(s_ui_mutex);
        }

        if (send_blank) {
            ssd1306_send_cmd1(0xAE);
        } else if (send_dim) {
            ssd1306_send_cmd2(0x81, 0x1F);
        }

        if (dimmed && (s_frame_tick_cnt % 100) == 0) {
            static const int8_t shifts[4] = { 0, 1, 0, -1 };
            int phase = (s_frame_tick_cnt / 100) & 3;
            ssd1306_set_pixel_shift(shifts[phase], shifts[(phase + 1) & 3]);
        }

        if (!blanked) {
            render_screen();
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

esp_err_t oled_display_init(void)
{
    s_ui_mutex = xSemaphoreCreateMutex();
    if (!s_ui_mutex) return ESP_ERR_NO_MEM;

    s_last_activity_tick = xTaskGetTickCount();
    s_playback_view = (oled_playback_view_t)(peq_dsp_get_oled_view() % OLED_VIEW_COUNT);
    s_dim_sec = peq_dsp_get_oled_dim_sec();

    memset(&s_current_state, 0, sizeof(s_current_state));
    snprintf(s_current_state.mode_str, sizeof(s_current_state.mode_str), "USB DAC");
    snprintf(s_current_state.sample_rate_str, sizeof(s_current_state.sample_rate_str), "48.0k 24b");
    snprintf(s_current_state.title, sizeof(s_current_state.title), "ASCENDANCE Hi-Fi");
    snprintf(s_current_state.subtitle, sizeof(s_current_state.subtitle), "Ready");
    snprintf(s_current_state.eq_preset, sizeof(s_current_state.eq_preset), "Slot 1");
    s_current_state.volume = 50;
    s_current_state.is_playing = true;

    esp_err_t ret = ssd1306_bus_init();
    if (ret != ESP_OK) {
        return ret;
    }

    if (ssd1306_probe_and_init() != ESP_OK) {
        ESP_LOGW(TAG, "No SSD1306 found on 0x3C/0x3D at boot; background hot-plug probe active.");
    }

    memset(&s_current_menu_state, 0, sizeof(s_current_menu_state));
    snprintf(s_current_menu_state.current_preset, sizeof(s_current_menu_state.current_preset), "Slot 1");
    snprintf(s_current_menu_state.current_source, sizeof(s_current_menu_state.current_source), "USB DAC");
    s_current_menu_state.limiter_enabled = peq_dsp_is_limiter_enabled();
    s_current_menu_state.loudness_mode = (uint8_t)peq_dsp_get_loudness_mode();
    s_current_menu_state.oled_view = (uint8_t)s_playback_view;
    peq_harmonics_cfg_t harm;
    peq_dsp_get_harmonics_cfg(&harm);
    s_current_menu_state.bass_enabled = harm.bass_enabled;
    s_current_menu_state.exciter_enabled = harm.exciter_enabled;
    s_current_menu_state.exciter_mode = (uint8_t)harm.exciter_mode;

    s_current_eq_state.active_band = 0;
    s_current_eq_state.num_bands = 5;
    s_current_eq_state.cursor = EQ_CURSOR_FREQ_1K;
    s_current_eq_state.band.type = PEQ_FILTER_PEAKING;
    s_current_eq_state.band.freq_hz = 1000.0f;
    s_current_eq_state.band.gain_db = 0.0f;
    s_current_eq_state.band.q_factor = 1.0f;
    s_current_eq_state.band.enabled = true;
    s_current_eq_state.saved_notification = false;

    xTaskCreatePinnedToCore(oled_ui_task, "oled_ui_task", 6144, NULL, 2, NULL, 0);
    return ESP_OK;
}

void oled_display_notify_activity(void)
{
    if (!s_ui_mutex) return;
    bool need_wake = false;
    bool need_bright = false;
    bool suspended = false;

    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    s_last_activity_tick = xTaskGetTickCount();
    suspended = s_usb_suspended;
    if (s_is_blanked) {
        s_is_blanked = false;
        s_is_dimmed = false;
        need_wake = true;
        need_bright = true;
    } else if (s_is_dimmed) {
        s_is_dimmed = false;
        need_bright = true;
    }
    xSemaphoreGive(s_ui_mutex);

    if (need_bright) ssd1306_set_pixel_shift(0, 0);
    if (!suspended) {
        if (need_wake) ssd1306_send_cmd1(0xAF);
        if (need_bright) ssd1306_send_cmd2(0x81, 0xCF);
    }
}

void oled_display_set_dim_sec(uint16_t dim_sec)
{
    if (!s_ui_mutex) return;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    s_dim_sec = dim_sec;
    xSemaphoreGive(s_ui_mutex);
    oled_display_notify_activity();
}

void oled_display_sleep(void)
{
    if (s_ui_mutex) {
        xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
        s_usb_suspended = true;
        xSemaphoreGive(s_ui_mutex);
    } else {
        s_usb_suspended = true;
    }
    ssd1306_send_cmd1(0xAE);
}

void oled_display_wake(void)
{
    if (s_ui_mutex) {
        xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
        s_usb_suspended = false;
        s_is_blanked = false;
        s_is_dimmed = false;
        s_last_activity_tick = xTaskGetTickCount();
        xSemaphoreGive(s_ui_mutex);
    } else {
        s_usb_suspended = false;
        s_is_blanked = false;
        s_is_dimmed = false;
    }
    ssd1306_set_pixel_shift(0, 0);
    if (ssd1306_is_online()) {
        ssd1306_send_cmd2(0x81, 0xCF);
        ssd1306_send_cmd1(0xAF);
    }
}

void oled_display_set_state(const ui_display_state_t *state)
{
    if (!state || !s_ui_mutex) return;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    s_current_state = *state;
    s_current_state.mode_str[sizeof(s_current_state.mode_str) - 1] = '\0';
    s_current_state.sample_rate_str[sizeof(s_current_state.sample_rate_str) - 1] = '\0';
    s_current_state.title[sizeof(s_current_state.title) - 1] = '\0';
    s_current_state.subtitle[sizeof(s_current_state.subtitle) - 1] = '\0';
    s_current_state.eq_preset[sizeof(s_current_state.eq_preset) - 1] = '\0';
    xSemaphoreGive(s_ui_mutex);
    oled_display_notify_activity();
}

void oled_display_show_volume_overlay(int volume)
{
    if (!s_ui_mutex) return;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    s_overlay_vol_timeout = 15;
    s_overlay_vol_val = volume;
    s_current_state.volume = volume;
    xSemaphoreGive(s_ui_mutex);
    oled_display_notify_activity();
}

void oled_display_show_eq_overlay(const char *preset_name)
{
    if (!s_ui_mutex || !preset_name) return;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    s_overlay_eq_timeout = 20;
    snprintf(s_overlay_eq_name, sizeof(s_overlay_eq_name), "%.23s", preset_name);
    s_curve_dirty = true;
    xSemaphoreGive(s_ui_mutex);
    oled_display_notify_activity();
}

void oled_display_set_eq_preset(const char *preset_name)
{
    if (!s_ui_mutex || !preset_name) return;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    snprintf(s_current_state.eq_preset, sizeof(s_current_state.eq_preset), "%.15s", preset_name);
    s_curve_dirty = true;
    xSemaphoreGive(s_ui_mutex);
    oled_display_notify_activity();
}

void oled_display_set_sample_rate(int sample_rate)
{
    if (!s_ui_mutex || sample_rate <= 0) return;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    snprintf(s_current_state.sample_rate_str, sizeof(s_current_state.sample_rate_str),
             "%.1fk 24b", (float)sample_rate / 1000.0f);
    s_curve_dirty = true;
    xSemaphoreGive(s_ui_mutex);
    oled_display_notify_activity();
}

void oled_display_set_ui_mode(ui_mode_t mode)
{
    if (!s_ui_mutex) return;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    s_current_ui_mode = mode;
    xSemaphoreGive(s_ui_mutex);
    oled_display_notify_activity();
}

ui_mode_t oled_display_get_ui_mode(void)
{
    if (!s_ui_mutex) return UI_MODE_PLAYBACK;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    ui_mode_t mode = s_current_ui_mode;
    xSemaphoreGive(s_ui_mutex);
    return mode;
}

void oled_display_update_menu_ex(const ui_menu_state_t *menu_state)
{
    if (!s_ui_mutex || !menu_state) return;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    s_current_menu_state = *menu_state;
    s_current_menu_state.current_preset[sizeof(s_current_menu_state.current_preset) - 1] = '\0';
    s_current_menu_state.current_source[sizeof(s_current_menu_state.current_source) - 1] = '\0';
    xSemaphoreGive(s_ui_mutex);
    oled_display_notify_activity();
}

void oled_display_update_menu(int selected_index, const char *preset_name, const char *source_name, float preamp_gain_db)
{
    if (!s_ui_mutex) return;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    s_current_menu_state.selected_idx = selected_index;
    if (preset_name) {
        snprintf(s_current_menu_state.current_preset, sizeof(s_current_menu_state.current_preset), "%.23s", preset_name);
    }
    if (source_name) {
        snprintf(s_current_menu_state.current_source, sizeof(s_current_menu_state.current_source), "%.19s", source_name);
    }
    s_current_menu_state.preamp_gain_db = preamp_gain_db;
    xSemaphoreGive(s_ui_mutex);
    oled_display_notify_activity();
}

void oled_display_update_eq_adjust(const ui_eq_adjust_state_t *eq_state)
{
    if (!s_ui_mutex || !eq_state) return;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    s_current_eq_state = *eq_state;
    s_curve_dirty = true;
    xSemaphoreGive(s_ui_mutex);
    oled_display_notify_activity();
}

void oled_display_set_playback_view(oled_playback_view_t view)
{
    if ((unsigned int)view >= OLED_VIEW_COUNT) view = OLED_VIEW_HUD;
    if (!s_ui_mutex) return;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    s_playback_view = view;
    if (view == OLED_VIEW_CURVE || view == OLED_VIEW_SPLIT) {
        s_curve_dirty = true;
    }
    xSemaphoreGive(s_ui_mutex);
    oled_display_notify_activity();
}

oled_playback_view_t oled_display_get_playback_view(void)
{
    if (!s_ui_mutex) return OLED_VIEW_HUD;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    oled_playback_view_t v = s_playback_view;
    xSemaphoreGive(s_ui_mutex);
    return v;
}

void oled_display_invalidate_curve(void)
{
    if (!s_ui_mutex) return;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    s_curve_dirty = true;
    xSemaphoreGive(s_ui_mutex);
}

void oled_display_set_unsaved_dirty(bool dirty)
{
    if (!s_ui_mutex) {
        s_unsaved_dirty = dirty;
        return;
    }
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    s_unsaved_dirty = dirty;
    s_current_menu_state.has_unsaved_changes = dirty;
    xSemaphoreGive(s_ui_mutex);
}

bool oled_display_is_unsaved_dirty(void)
{
    if (!s_ui_mutex) return s_unsaved_dirty;
    xSemaphoreTake(s_ui_mutex, portMAX_DELAY);
    bool dirty = s_unsaved_dirty;
    xSemaphoreGive(s_ui_mutex);
    return dirty;
}
