/*
 * Project ASCENDANCE — Opt-In HID Debug Suite (ESP32-S3)
 *
 * Provides UART-less diagnostics over the existing 64-byte WebHID endpoint
 * (opcodes 0x70..0x74, response sub-tag 0xFC) with zero extra USB endpoints
 * and zero DWC2 FIFO overhead:
 *   - 0x70 CMD_DEBUG_PROBE:      Protocol version, capability bitmask, reset reason, git SHA
 *   - 0x71 CMD_DEBUG_TELEMETRY:  Core 1 DSP CPU%, block avg/peak us, underruns, clips, stacks, SRAM
 *   - 0x72 CMD_DEBUG_TONE:       24-bit pre-DSP test sine / log sweep (20 Hz..20 kHz, safe <= -3 dBFS)
 *   - 0x73 CMD_DEBUG_LOG_CTRL:   Live ESP_LOG ring-buffer stream (non-blocking Core 0 drain)
 *   - 0x74 CMD_DEBUG_BOOTLOADER: Guarded 1-click reboot to USB-Serial/JTAG download mode
 *
 * When CONFIG_ASCENDANCE_DEBUG_SUITE is disabled (production release builds),
 * every API compiles down to a zero-cost inline no-op.
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "usb_hid.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DEBUG_SUITE_PROTO_VER        0x10U       // v1.0 (major=1, minor=0)
#define DEBUG_SUB_PROBE_RESP         0x01U
#define DEBUG_SUB_TELEMETRY          0x02U
#define DEBUG_SUB_LOG_CHUNK          0x03U

#define DEBUG_CAP_PROFILER           (1U << 0)
#define DEBUG_CAP_TONE_GEN           (1U << 1)
#define DEBUG_CAP_LOG_STREAM         (1U << 2)
#define DEBUG_CAP_BOOTLOADER         (1U << 3)

#define DEBUG_BOOTLOADER_MAGIC       0xB00710ADUL

#ifdef CONFIG_ASCENDANCE_DEBUG_SUITE

void debug_suite_init(void);
void debug_suite_set_task_handles(TaskHandle_t core1_dsp, TaskHandle_t core0_ctrl);
void debug_suite_handle_hid_packet(const webhid_peq_packet_t *pkt);
void debug_suite_record_dsp_block(uint32_t elapsed_us, uint32_t budget_us);
void debug_suite_record_clip_lim(bool clipped, bool lim_active);
bool debug_suite_is_tone_active(void);
void debug_suite_fill_tone_s24(uint8_t *dst_s24_packed, size_t num_frames, uint32_t sample_rate);

#else

static inline void debug_suite_init(void) {}
static inline void debug_suite_set_task_handles(TaskHandle_t core1_dsp, TaskHandle_t core0_ctrl)
{
    (void)core1_dsp;
    (void)core0_ctrl;
}
static inline void debug_suite_handle_hid_packet(const webhid_peq_packet_t *pkt) { (void)pkt; }
static inline void debug_suite_record_dsp_block(uint32_t elapsed_us, uint32_t budget_us)
{
    (void)elapsed_us;
    (void)budget_us;
}
static inline void debug_suite_record_clip_lim(bool clipped, bool lim_active)
{
    (void)clipped;
    (void)lim_active;
}
static inline bool debug_suite_is_tone_active(void) { return false; }
static inline void debug_suite_fill_tone_s24(uint8_t *dst_s24_packed, size_t num_frames, uint32_t sample_rate)
{
    (void)dst_s24_packed;
    (void)num_frames;
    (void)sample_rate;
}

#endif /* CONFIG_ASCENDANCE_DEBUG_SUITE */

#ifdef __cplusplus
}
#endif
