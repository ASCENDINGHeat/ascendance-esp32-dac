/*
 * ESP32-S3 Lock-Free SPSC Audio Ring Buffer & IRAM 10.14 Async Feedback ISR
 *
 * Producer: Core 0 TinyUSB RX ISR (tud_audio_rx_done_isr)
 * Consumer: Core 1 audio_dsp_task (webhid_peq_audio_available / webhid_peq_audio_read)
 */

#include "usb_internal.h"

#include <string.h>
#include "class/audio/audio_device.h"
#include "audio_i2s.h"

/* Capacity: 2048 stereo 24-bit frames (12,288 B, ~42.7 ms @ 48 kHz) */
#define AUDIO_SPSC_FRAME_CAP   2048U   /* Must be power of 2 */
#define AUDIO_SPSC_FRAME_MASK  (AUDIO_SPSC_FRAME_CAP - 1U)
#define AUDIO_BYTES_PER_FRAME  6U      /* 2 channels * 3 bytes (24-bit packed) */

typedef struct {
    uint8_t data[AUDIO_SPSC_FRAME_CAP * AUDIO_BYTES_PER_FRAME];
    _Atomic uint32_t wr_frames; /* Written only by Core 0 (TinyUSB ISR) */
    _Atomic uint32_t rd_frames; /* Written only by Core 1 (audio_dsp_task) */
    _Atomic uint32_t flush_gen; /* Incremented by Core 0 on stream stop/start/reclock */
    uint32_t cons_gen;          /* Owned exclusively by Core 1 */
} audio_spsc_t;

static DRAM_ATTR audio_spsc_t s_audio_spsc;

static inline uint32_t IRAM_ATTR audio_spsc_level_frames(void)
{
    uint32_t wr = atomic_load_explicit(&s_audio_spsc.wr_frames, memory_order_acquire);
    uint32_t rd = atomic_load_explicit(&s_audio_spsc.rd_frames, memory_order_acquire);
    return wr - rd;
}

void audio_spsc_request_flush(void)
{
    atomic_fetch_add_explicit(&s_audio_spsc.flush_gen, 1U, memory_order_release);
}

/* Producer: Core 0 only (TinyUSB RX ISR) */
static uint32_t IRAM_ATTR audio_spsc_push_frames(const uint8_t *src, uint32_t num_frames)
{
    uint32_t wr = atomic_load_explicit(&s_audio_spsc.wr_frames, memory_order_relaxed);
    uint32_t rd = atomic_load_explicit(&s_audio_spsc.rd_frames, memory_order_acquire);
    uint32_t free_frames = AUDIO_SPSC_FRAME_CAP - (wr - rd);
    if (num_frames > free_frames) {
        num_frames = free_frames;
    }
    if (num_frames == 0) {
        return 0;
    }

    uint32_t idx = wr & AUDIO_SPSC_FRAME_MASK;
    uint32_t first = AUDIO_SPSC_FRAME_CAP - idx;
    if (first > num_frames) {
        first = num_frames;
    }

    memcpy(&s_audio_spsc.data[idx * AUDIO_BYTES_PER_FRAME],
           src, first * AUDIO_BYTES_PER_FRAME);

    uint32_t second = num_frames - first;
    if (second > 0) {
        memcpy(&s_audio_spsc.data[0],
               src + (first * AUDIO_BYTES_PER_FRAME),
               second * AUDIO_BYTES_PER_FRAME);
    }

    /* Release fence guarantees payload writes are visible to Core 1 before wr_frames advances */
    atomic_store_explicit(&s_audio_spsc.wr_frames, wr + num_frames, memory_order_release);
    return num_frames;
}

/*
 * Compute and push I2S-DMA-coupled PI + EMA-filtered 10.14 async feedback to EP 0x81 IN.
 * CRITICAL: Called from TinyUSB hardware ISR (tud_audio_rx_done_isr) -> MUST use pure integer math
 * (NO float/FPU, NO taskENTER_CRITICAL, NO ESP_LOG) to avoid Xtensa CoprocessorException!
 */
void IRAM_ATTR webhid_update_async_feedback(bool nominal_only)
{
#if CFG_TUD_AUDIO_ENABLE_EP_OUT && CFG_TUD_AUDIO_ENABLE_FEEDBACK_EP
    static DRAM_ATTR int32_t s_err_ema_q8 = 0;       /* Q24.8 EMA-filtered SPSC error (frames * 256) */
    static DRAM_ATTR int32_t s_integrator_q8 = 0;    /* Q24.8 integral term (10.14 LSBs * 256) */
    static DRAM_ATTR uint32_t s_prev_dma_frames = 0; /* Last observed I2S DMA cumulative frame count */
    static DRAM_ATTR uint8_t s_dma_idle_ms = 20;     /* Counts 1 ms RX ticks since last I2S DMA completion */

    uint32_t sr = atomic_load_explicit(&g_usb_audio_sample_rate, memory_order_relaxed);
    /* Exact Full-Speed UAC 1.0 nominal 10.14 rate: (sr * 2^14) / 1000
     * 48000 Hz -> 786432 (48.000 * 16384), 44100 Hz -> 722534 (44.100 * 16384) */
    int32_t nom_10_14 = (int32_t)(((uint64_t)sr << 14) / 1000ULL);
    int32_t fb_10_14 = nom_10_14;

    uint32_t dma_frames = 0;
    audio_pipeline_get_dma_sync(&dma_frames, NULL, NULL);

    if (nominal_only) {
        s_err_ema_q8 = 0;
        s_integrator_q8 = 0;
        s_prev_dma_frames = dma_frames;
        s_dma_idle_ms = 20;
    } else {
        const int32_t target_frames = (int32_t)(AUDIO_SPSC_FRAME_CAP / 2U); /* 1024 frames */
        const int32_t cur_frames = (int32_t)audio_spsc_level_frames();
        const int32_t raw_err_q8 = (target_frames - cur_frames) << 8; /* >0 => host sends slightly faster */

        /* Pure-integer EMA low-pass filter (alpha = 1/16, tau ~16 ms) removes 256-frame DMA burst ripple */
        s_err_ema_q8 += (raw_err_q8 - s_err_ema_q8) >> 4;
        int32_t err_frames = s_err_ema_q8 >> 8;

        /* Track I2S DMA liveness (256-frame descriptors complete every ~5.3 ms @ 48 kHz) */
        if (dma_frames != s_prev_dma_frames) {
            s_prev_dma_frames = dma_frames;
            s_dma_idle_ms = 0;
        } else if (s_dma_idle_ms < 20) {
            s_dma_idle_ms++;
        }

        /* Only integrate while I2S DMA is actively shifting frames (prevents windup on mute/reclock/stall) */
        int32_t abs_err = (err_frames < 0) ? -err_frames : err_frames;
        if (s_dma_idle_ms < 20 && abs_err < (target_frames - (target_frames >> 3))) {
            /* Ki = 4/256 = 0.015625 LSB_10.14 / (frame * ms), anti-windup clamp +/- 4096 LSB (+/- 0.25 sample/ms) */
            s_integrator_q8 += err_frames * 4;
            const int32_t int_limit_q8 = (1 << 12) << 8; /* +/- 4096 * 256 */
            if (s_integrator_q8 > int_limit_q8)  s_integrator_q8 = int_limit_q8;
            if (s_integrator_q8 < -int_limit_q8) s_integrator_q8 = -int_limit_q8;
        }

        /* Proportional (Kp = 4 LSB_10.14 / frame) + Integral control */
        int32_t adj = (err_frames * 4) + (s_integrator_q8 >> 8);
        fb_10_14 = nom_10_14 + adj;

        /* Hard clamp to nominal +/- 1.0 sample/ms to prevent host starvation or feedback jitter blowout */
        int32_t min_10_14 = nom_10_14 - (1 << 14);
        int32_t max_10_14 = nom_10_14 + (1 << 14);
        if (fb_10_14 < min_10_14) fb_10_14 = min_10_14;
        if (fb_10_14 > max_10_14) fb_10_14 = max_10_14;
    }

    /* TinyUSB tud_audio_fb_set() expects Q16.16 and automatically converts >> 2 to 10.14 on FS */
    tud_audio_fb_set((uint32_t)fb_10_14 << 2);
#else
    (void)nominal_only;
#endif
}

bool IRAM_ATTR tud_audio_rx_done_isr(uint8_t rhport, uint16_t n_bytes_received, uint8_t func_id,
                                     uint8_t ep_out, uint8_t cur_alt_setting)
{
    (void)rhport;
    (void)n_bytes_received;
    (void)func_id;
    (void)ep_out;
    (void)cur_alt_setting;

    /* Drain TinyUSB software RX FIFO strictly on Core 0 ISR into our lock-free C11 SPSC ring buffer */
    static DRAM_ATTR uint8_t s_rx_tmp[294];
    uint16_t avail = tud_audio_available();
    while (avail >= AUDIO_BYTES_PER_FRAME) {
        uint16_t chunk = (avail > sizeof(s_rx_tmp)) ? (uint16_t)sizeof(s_rx_tmp) : avail;
        chunk = (uint16_t)((chunk / AUDIO_BYTES_PER_FRAME) * AUDIO_BYTES_PER_FRAME);
        uint16_t got = tud_audio_read(s_rx_tmp, chunk);
        if (got >= AUDIO_BYTES_PER_FRAME) {
            audio_spsc_push_frames(s_rx_tmp, got / AUDIO_BYTES_PER_FRAME);
        } else {
            break;
        }
        avail = tud_audio_available();
    }

    /* Resync guard: if a partial FIFO overrun ever left 1..5 orphaned bytes, discard them
     * immediately so the 24-bit stereo byte phase (L0 L1 L2 R0 R1 R2) can never shift. */
    if (avail > 0 && avail < AUDIO_BYTES_PER_FRAME) {
        uint8_t trash[AUDIO_BYTES_PER_FRAME];
        (void)tud_audio_read(trash, avail);
    }

    webhid_update_async_feedback(false);
    return true;
}

static inline void audio_spsc_sync_flush_consumer(void)
{
    uint32_t gen = atomic_load_explicit(&s_audio_spsc.flush_gen, memory_order_acquire);
    if (gen != s_audio_spsc.cons_gen) {
        uint32_t wr = atomic_load_explicit(&s_audio_spsc.wr_frames, memory_order_acquire);
        atomic_store_explicit(&s_audio_spsc.rd_frames, wr, memory_order_release);
        s_audio_spsc.cons_gen = gen;
    }
}

uint16_t webhid_peq_audio_available(void)
{
    audio_spsc_sync_flush_consumer();
    uint32_t avail_frames = audio_spsc_level_frames();
    uint32_t avail_bytes = avail_frames * AUDIO_BYTES_PER_FRAME;
    return (avail_bytes > UINT16_MAX) ? UINT16_MAX : (uint16_t)avail_bytes;
}

uint16_t webhid_peq_audio_read(void *buffer, uint16_t bufsize)
{
    if (!buffer || bufsize < AUDIO_BYTES_PER_FRAME) {
        return 0;
    }
    audio_spsc_sync_flush_consumer();

    uint32_t req_frames = bufsize / AUDIO_BYTES_PER_FRAME;
    uint32_t rd = atomic_load_explicit(&s_audio_spsc.rd_frames, memory_order_relaxed);
    uint32_t wr = atomic_load_explicit(&s_audio_spsc.wr_frames, memory_order_acquire);
    uint32_t avail = wr - rd;
    if (req_frames > avail) {
        req_frames = avail;
    }
    if (req_frames == 0) {
        return 0;
    }

    uint32_t idx = rd & AUDIO_SPSC_FRAME_MASK;
    uint32_t first = AUDIO_SPSC_FRAME_CAP - idx;
    if (first > req_frames) {
        first = req_frames;
    }

    uint8_t *dst = (uint8_t *)buffer;
    memcpy(dst, &s_audio_spsc.data[idx * AUDIO_BYTES_PER_FRAME],
           first * AUDIO_BYTES_PER_FRAME);

    uint32_t second = req_frames - first;
    if (second > 0) {
        memcpy(dst + (first * AUDIO_BYTES_PER_FRAME),
               &s_audio_spsc.data[0],
               second * AUDIO_BYTES_PER_FRAME);
    }

    /* Release fence ensures Core 1 finishes copying before Core 0 can reuse those slots */
    atomic_store_explicit(&s_audio_spsc.rd_frames, rd + req_frames, memory_order_release);
    return (uint16_t)(req_frames * AUDIO_BYTES_PER_FRAME);
}
