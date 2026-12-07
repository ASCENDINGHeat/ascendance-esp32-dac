# Software Function Specifications & Agentic AI Orchestration Manual

> **Definitive Implementation Reference for Autonomous AI Coding Agents & Embedded Engineers**  
> **Target Platform:** ESP32-S3 (Xtensa Dual-Core LX7 @ 240 MHz, 16 MB Flash, 8 MB Octal PSRAM)  
> **Target Framework:** ESP-IDF v6.1 (`driver/i2s_std.h`, FreeRTOS SMP, TinyUSB, esp-dsp)  
> **Production Baseline:** Schematic 2 (`docs/schematics/DSP+DAC+SCREEN.svg`)  
> **Primary Technical Record:** [`docs/current_firmware_implementation.md`](../firmware/current_firmware_implementation.md)

---

## 1. Executive Summary & Orchestration Purpose

This directory (`docs/software_functions/`) provides the **comprehensive, function-by-function technical specification** for the ESP32-S3 High-Fidelity USB DAC & Real-Time DSP Audio System. It documents every currently compiled C function in [`main/`](../../main) alongside architectural specifications for exploratory and future subsystems.

### Why This Directory Exists for Agentic AI
When an autonomous AI coding agent (or human systems engineer) implements new features, refactors pipelines, or diagnoses anomalies, high-level summaries often omit critical micro-architectural constraints. This reference enforces:
1. **Exact C99 Function Signatures:** No guessing parameter types, const qualifiers, or pointer directions.
2. **Explicit Concurrency & Task Affinity:** FreeRTOS core assignment (Core 0 vs Core 1), priority levels, and stack budgets.
3. **Memory Ownership & Heap Caps:** Strict boundaries between internal DRAM (`MALLOC_CAP_INTERNAL`) and 8MB Octal PSRAM (`MALLOC_CAP_SPIRAM`).
4. **Error Handling & Invariants:** Specific `esp_err_t` return codes, recovery trees, and pre/post-conditions.
5. **Drop-In Production Code:** Complete, tested C reference implementations ready for modularization into `.c` and `.h` compilation units.

---

## 2. Master System Task & Core Affinity Matrix

To guarantee glitch-free audio playback at low latency while serving USB endpoints, hardware controls, and display refresh, all FreeRTOS tasks adhere to the following execution topology:

```
                  ESP32-S3 DUAL-CORE FREERTOS ARCHITECTURE
       Core 0: System, Control & Visual Subsystems   Core 1: Hard Real-Time Audio DSP & I2S
     ┌───────────────────────────────────────────┐  ┌──────────────────────────────────────┐
     │ • TinyUSB Device Stack Task (Prio 5)      │  │ • High-Priority Audio DSP (Prio 10)  │
     │ • Control Event Dispatcher (Prio 4)       │  │ • Safe Zero-Pop Sample Rate Reclock  │
     │ • Hardware PCNT Poller & Debounce (Prio 3)│  │ • Dual-Mono PEQ + FIR + Loudness     │
     │ • SSD1306 OLED Render (0x3C/0x3D, Prio 2) │  │ • Harmonics (PSRAM LUTs) + Matrix    │
     │ • NVS v3 Persistence (8 Slots/FIR/Harm)   │  │ • 24-bit Clamping -> 32-bit I2S MSB  │
     │ • Audio Source Arbiter State Machine      │  │ • Master I2S0 DMA (44.1 / 48.0 kHz)  │
     └───────────────────────────────────────────┘  └──────────────────────────────────────┘
```

| Task Identifier | Core Affinity | Priority | Stack Budget | Heap Allocation | Input Source | Output Target | Lifecycle Status |
| :--- | :---: | :---: | :---: | :--- | :--- | :--- | :---: |
| **`audio_dsp_task`** | **Core 1** | **10** | **8,192 B** | Internal DRAM / Static + PSRAM LUTs | UAC 1.0 FIFO / Synth | I2S0 DMA Channel | **Active Production** |
| **`tinyusb_task`** | **Core 0** | **5** | **4,096 B** | Internal DRAM | USB OTG PHY (GPIO 19/20) | FreeRTOS Audio Buffer | **Active Production** |
| **`ctrl_disp`** | **Core 0** | **4** | **6,144 B** | Internal DRAM | Control Event Queue | Arbiter / PEQ / OLED | **Active Production** |
| **`controls_task`** | **Core 0** | **3** | **3,072 B** | Internal DRAM | PCNT Unit 0 / GPIO Poll (50 Hz) | Control Event Queue | **Active Production** |
| **`oled_ui_task`** | **Core 0** | **2** | **4,096 B** | Internal DRAM | Display State Struct | I2C Bus (`0x3C`/`0x3D`, SDA=8, SCL=9) | **Active Production** |
| **`main` (`app_main`)** | **Core 0** | **1** | **8,192 B** | Internal DRAM / PSRAM init | Boot / NVS | System Init & Chime | **Active Production** |
| `wifi_task` *(Aux)* | Core 0 | 23 | System | Internal DRAM | 2.4 GHz RF PHY | IP Stack (`esp_netif`) | Auxiliary / Future |
| `audio_stream_task` *(Aux)*| Core 1 | 5 | 32 KB | DRAM / PSRAM | HTTP Socket / Wi-Fi | I2S Output Buffer | Auxiliary / Future |
| `sd_reader_task` *(Aux)* | Core 0 | 8 | 8 KB | 128 KB Octal PSRAM | MicroSD Card Slot 1 | Decoder Queue | Auxiliary / Future |

---

## 3. The 10 Golden Rules for Agentic AI Code Generation

Autonomous agents modifying or generating code in this repository MUST comply with [`AGENTS.md`](../../AGENTS.md) and these 10 invariants:

1. **Octal PSRAM Pin Protection (FATAL):** Never allocate, toggle, or mux `GPIO 33, 34, 35, 36, 37`. These are hardwired to the high-speed Octal PSRAM (`APS6404L`). Any access causes an immediate catastrophic kernel panic (`Cache disabled but cached memory region accessed`).
2. **Core 1 Isolation for Audio DSP:** All time-critical audio processing, biquad/FIR/Harmonics DSP calculations, and I2S DMA writes must be pinned to **Core 1** at high priority (Priority 10). Core 0 handles USB event loops, NVS flash commits, and display I/O.
3. **No Dynamic Allocations in Audio Loops:** Never call `malloc()`, `calloc()`, or `realloc()` inside real-time audio processing loops (`audio_dsp_task`, `peq_dsp_process_interleaved_s24_to_s32`). Pre-allocate all buffers in static BSS or initialization paths (e.g., `MALLOC_CAP_SPIRAM` LUTs in `peq_dsp_init()`).
4. **Saturation Clamping:** All floating-point DSP output samples must pass through optional `-0.5 dBFS` True-Peak Limiter safety and be clamped to signed 24-bit full-scale bounds (`[-8388608.0f, 8388607.0f]`) before shifting MSB-aligned into 32-bit I2S slots (`int32_t`).
5. **Driver Gating & DWC2 FIFO Limit:** Before changing I2S sample rates (`44.1 / 48.0 kHz` via `i2s_channel_reconfig_std_clock`), stop the channel with `i2s_channel_disable()`. Keep UAC 1.0 `EP 0x01 OUT` `wMaxPacketSize <= 294` bytes (`48 kHz / 24-bit`) to fit ESP32-S3's `1,024`-byte shared DWC2 USB FIFO.
6. **Hardware Soft Mute (`GPIO 7: XMT`) Sequencing:** When switching audio sources, changing sample rates, suspending USB, or triggering Auto-Mute on Silence, assert hardware mute (`GPIO 7 LOW`) $\ge 15\text{ ms}$, reconfigure clocks/streams, flush DMA, and release mute (`GPIO 7 HIGH`) with soft ramp.
7. **Volatile Live Tuning vs Explicit Flash Commits:** Real-time PEQ, Harmonics, Dynamic Bass, Matrix, Loudness, Limiter, DSP Pro, and A/B adjustments via WebHID or Android Companion must update active state in volatile RAM with double-buffered 15 ms crossfading. NVS v3 (`peq_slot_0..7`, `nvs_meta_v3`, `fir_taps_l`/`r`, `harm_cfg_v1`, `dsp_pro_v1`) flash writes are ONLY permitted on explicit user save commands with `memcmp()` delta checks and CRC32 verification.
8. **I2C Display Auto-Probe (`0x3C` / `0x3D`):** SSD1306 monochrome I2C OLED modules auto-probe both `0x3C` and `0x3D` on GPIO 8 (SDA) and GPIO 9 (SCL) with non-blocking `2 s` hot-plug recovery.
9. **Zero External MCLK Configuration:** The Texas Instruments GY-PCM5102A DAC has its `SCK` jumper tied to `L` (GND) to utilize its internal low-jitter PLL derived directly from BCK (GPIO 6). Never route an external MCLK line.
10. **Cross-Layer Client & UI Parity:** Keep 64-byte `0x4551` HID packets, shared golden vectors (`docs/protocol/hid_vectors.json`), accessible audiophile UI labels, and tests synchronized across `main/`, `tools/webhid_tuner/src/` (React + `esbuild` single-file bundle, never commit `dist/`), and `tools/android_companion/`.

---

## 4. Subsystem Function Directory

Detailed function specifications are organized into the following modular reference guides:

### Active Production Subsystems & Agent Customizations
| Module Guide | Primary Source File(s) | Functional Scope | Key Functions / Artifacts Documented |
| :--- | :--- | :--- | :--- |
| **[Workspace Rules & Skills](../../AGENTS.md)** | `AGENTS.md`, `.agents/skills/*` | Always-on invariants + `ascendance-hid-parity` & `ascendance-verify-build` runbooks. | `AGENTS.md`, `ascendance-hid-parity`, `ascendance-verify-build` |
| **[01. Audio Pipeline & I2S Driver](01_audio_pipeline_i2s.md)** | `main/audio/audio_i2s.c`, `driver/i2s_std.h` | I2S master 32-bit slot mode, DMA sync telemetry, quadratic & log dB volume taper, debug-gated startup chime, soft mute. | `audio_pipeline_init`, `audio_pipeline_write_s32`, `audio_pipeline_set_mute`, `audio_pipeline_set_log_volume_taper`, `audio_pipeline_set_sample_rate` |
| **[03. Parametric Equalizer (PEQ) DSP](03_parametric_eq_dsp.md)** | `main/dsp/dsp_core.c`, `dsp_biquad.c`, `dsp_harmonics.c`, `dsp_mixer_fir.c`, `dsp_nvs.c`, `dsp_peq.h` | 8 RBJ topologies, double-precision sub-bass (`< 120 Hz`) + PIE SIMD (`>= 120 Hz`), Dual-Mono PEQ, Auto-Preamp, Dynamic Bass, 4-level BS2B, 18 Hz Subsonic, Output Trim (`0/-6/-12/-18 dB`), True-Peak Limiter, TPDF Dither, `esp-dsp` FIR, PSRAM Harmonics, post-DSP VU & 1024-pt FFT capture, 8 NVS v3 slots. | `peq_dsp_init`, `peq_dsp_process_interleaved_s24_to_s32`, `peq_dsp_set_harmonics_cfg`, `peq_dsp_set_dsp_pro_cfg`, `peq_dsp_set_mixer`, `peq_dsp_save_user_profile_nvs` |
| **[04. USB Audio Class & WebHID](04_usb_audio_webhid.md)** | `main/usb/usb_uac.c`, `main/usb/usb_hid.c`, `main/usb/usb_hid.h`, `tools/webhid_tuner/src/`, `tools/android_companion/` | Asynchronous UAC 1.0 dual-rate ISO (`24-bit 44.1/48 kHz`, `294 B` EP OUT, lock-free SPSC ring buffer, 10.14 PI+EMA feedback), USB suspend PM, 64-byte HID (`0x01..0x0F`, `0x13`, `0x14`), shared `hid_vectors.json`, React & Android clients. | `webhid_peq_init`, `webhid_peq_audio_read`, `webhid_peq_consume_pending_sample_rate`, `tud_audio_set_req_ep_cb`, `tud_hid_set_report_cb`, `webhid_peq_send_band_report_ch` |
| **[06. UI Display & Hardware Controls](06_ui_display_controls.md)** | `main/hal/hal_controls.c`, `main/hal/hal_led.c`, `main/ui/ui_oled.c`, `main/ui/ui_ssd1306.c` | SSD1306 128×64 OLED (`0x3C`/`0x3D`, 5 views incl. 32-band 1024-pt FFT, `-60 dBFS` VU, 18-item menu, burn-in guard), PCNT rotary decoder, WS2812B LED, debounced buttons. | `controls_init`, `oled_display_init`, `oled_display_set_state`, `oled_display_set_sample_rate`, `oled_display_show_eq_overlay`, `oled_display_set_eq_preset` |
| **[07. Audio Source Arbiter](07_audio_source_arbiter.md)** | `main/audio/audio_arbiter.c` | Multi-mode audio router (USB DAC ↔ Tone Arpeggio ↔ Sweep), zero-pop 4-phase muting sequence. | `audio_source_arbiter_init`, `audio_source_arbiter_cycle`, `audio_source_arbiter_get_current` |

---

## 5. Agentic AI Prompting & Code Generation Guidelines

When instructing an AI subagent or performing automated refactors, reference [`AGENTS.md`](../../AGENTS.md), activate `.agents/skills/` (`ascendance-hid-parity` / `ascendance-verify-build`), and format constraints explicitly:

```markdown
Role: ESP32-S3 Audio & Cross-Layer DSP Engineer
Target Function: peq_dsp_process_interleaved_s24_to_s32 (plus WebHID/Android parity if protocol changes)
Constraints:
- Comply with AGENTS.md and read relevant docs/software_functions/* specs first.
- Core Affinity: Must run on Core 1 inside audio_dsp_task (zero malloc/flash writes).
- Forbidden GPIOs: Ensure no registers touch GPIOs 33-37.
- Verification: Firmware compiles via `idf.py build` / `.github/workflows/build.yml`; WebHID passes `npm test && npm run build`; Android passes `testDebugUnitTest`.
```
