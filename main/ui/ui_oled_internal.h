#pragma once

#include "ui_oled.h"
#include <stddef.h>
#include <stdbool.h>

/* Mutex-safe snapshots owned by ui_oled.c */
void ui_oled_get_playback_snapshot(ui_display_state_t *out_state,
                                   oled_playback_view_t *out_view,
                                   int *out_vol_timeout,
                                   int *out_vol_val,
                                   int *out_eq_timeout,
                                   char *out_eq_name,
                                   size_t eq_name_sz);
bool ui_oled_consume_curve_dirty(void);
void ui_oled_get_menu_snapshot(ui_menu_state_t *out_menu);
void ui_oled_get_eq_snapshot(ui_eq_adjust_state_t *out_eq);

/* Screen renderers implemented in ui_oled_views.c and ui_oled_menu.c */
void ui_oled_render_playback_screen(void);
void ui_oled_render_menu_screen(void);
void ui_oled_render_eq_adjust_screen(void);
