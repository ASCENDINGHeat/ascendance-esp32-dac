#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "hal_controls.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Refresh the OLED playback screen state from current audio/DSP/source state.
 */
void ui_ctrl_update_playback_ui(void);

/**
 * @brief Start the Core 0 control dispatcher task (Playback, Menu, Live EQ Adjust).
 */
void ui_ctrl_start(QueueHandle_t ctrl_queue, TaskHandle_t *out_task_handle);

/* Internal coordination between ui_menu_ctrl.c and ui_eq_editor.c */
void ui_ctrl_exit_to_playback_mode(void);
void ui_eq_editor_enter(void);
void ui_eq_editor_handle_event(const control_event_t *evt);
void ui_eq_editor_tick_100ms(void);

#ifdef __cplusplus
}
#endif
