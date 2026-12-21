#pragma once

#include "debug_suite.h"

#ifdef CONFIG_ASCENDANCE_DEBUG_SUITE

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* Core 1 DSP task handle shared with vprintf hook to prevent Core 1 log ring access */
extern TaskHandle_t g_debug_task_core1_dsp;

/* Little-Endian Helpers (No Packed-Member Pointer Aliasing) */
static inline void debug_put_u16_le(uint8_t *buf, size_t off, uint16_t v)
{
    buf[off]     = (uint8_t)(v & 0xFFU);
    buf[off + 1] = (uint8_t)((v >> 8) & 0xFFU);
}

static inline void debug_put_u32_le(uint8_t *buf, size_t off, uint32_t v)
{
    buf[off]     = (uint8_t)(v & 0xFFU);
    buf[off + 1] = (uint8_t)((v >> 8) & 0xFFU);
    buf[off + 2] = (uint8_t)((v >> 16) & 0xFFU);
    buf[off + 3] = (uint8_t)((v >> 24) & 0xFFU);
}

static inline uint32_t debug_get_u32_le(const uint8_t *buf, size_t off)
{
    return (uint32_t)buf[off] |
           ((uint32_t)buf[off + 1] << 8) |
           ((uint32_t)buf[off + 2] << 16) |
           ((uint32_t)buf[off + 3] << 24);
}

/* Log ring buffer, DSP snapshot & 0xFC chunk sender (debug_suite_log.c) */
void debug_log_init(void);
uint32_t debug_log_get_dropped(void);
bool debug_log_send_chunk(void);
void debug_log_dsp_snapshot(void);

#endif /* CONFIG_ASCENDANCE_DEBUG_SUITE */
