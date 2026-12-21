#pragma once

#include "dsp_internal.h"

/* Shared Core 0 NVS I/O mutex & static BSS scratch buffers (defined in dsp_nvs.c) */
void nvs_io_init_mutex(void);
void nvs_io_lock(void);
void nvs_io_unlock(void);

extern peq_nvs_slot_v3_t    g_nvs_slot_buf;
extern peq_nvs_meta_v3_t    g_nvs_meta_buf;
extern peq_fir_nvs_t        g_nvs_fir_buf;
extern peq_harm_nvs_v1_t    g_nvs_harm_buf;
extern peq_dsp_pro_nvs_v2_t g_nvs_pro_buf;
extern peq_nvs_v2_t         g_nvs_v2_buf;
extern peq_profile_t        g_nvs_v1_buf;
