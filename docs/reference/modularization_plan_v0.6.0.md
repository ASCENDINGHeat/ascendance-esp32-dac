# Project ASCENDANCE — Codebase Modularization & Micro-WP Plan (`v0.6.0`)

> **Status:** Active Architecture & Execution Plan  
> **Baseline:** `dev` @ `e964afe` after **WP-0**, **WP-0b** (CI `49771049737` green), **WP-1a** (CI `50666824804` green), **WP-1b** (`e964afe`, CI triggered), and local **WP-2a** (WebHID core split + `v0.6.0` codec parity)  
> **Scope:** Broad sweep of all source files `> 500 LOC` across Firmware (`main/`), WebHID (`tools/webhid_tuner/src/`), and Android Companion (`tools/android_companion/`)  
> **Execution Strategy:** Interleaved per Work Package, sliced into short single-session **Micro-WPs** so autonomous agents and reviewers never wrestle with monoliths or run marathon turns.

---

## 1. Design Principles & Non-Negotiable Guardrails

1. **Target File Size (`250–450 LOC`):** Every newly split or refactored source file should land between `250` and `450` lines and stay under `500 LOC`.
2. **Zero Core 1 Hot-Path Regression:** Per-sample Core 1 DSP kernels (TPT SVF, biquad DF2T, FMA polynomial waveshapers, DC blocker, crossfeed, lookahead limiter, soft clipper, TPDF dither) must stay `static inline` in internal headers so splitting `dsp_core.c` adds **zero** cross-TU function call overhead and **zero** heap allocation.
3. **Stable Public Facades:**
   - Firmware public headers (`dsp_peq.h`, `ui_oled.h`, `usb_hid.h`, `audio_i2s.h`, `debug_suite.h`) remain unchanged for external callers; only `main/CMakeLists.txt` adds the new `.c` units.
   - WebHID `useAscendanceDevice()` and `hid/protocol.js` remain re-exporting/composing facades so `App.jsx` and `tests/webhidTuner.test.js` stay green at every step.
   - Android `DacViewModel` and `PeqPacketCodec` remain stable facades delegating to focused domain controllers/codecs (matching the existing `DebugSuiteController.kt` pattern) so `PeqPacketCodecTest.kt` and UI screens stay decoupled.
4. **Micro-WP Session Budget:** Each Micro-WP touches **1 subsystem**, **2–6 files**, and ends with a deterministic local/CI verification gate (Vitest, Gradle, or ESP-IDF CI). Never mix a large structural split with an unrelated feature rewrite in the same Micro-WP.

---

## 2. Inventory of Monoliths (`> 500 LOC`)

| Layer | File | Current LOC | Primary Mixed Concerns | Planned Split Target | Scheduled In |
| :--- | :--- | :---: | :--- | :--- | :---: |
| **Firmware** | [`main/dsp/dsp_core.c`](../../main/dsp/dsp_core.c) | 2,284 | Core 0 API + staging + Core 1 PEQ/Tone/Loudness/FIR/Harmonics/Mixer/Limiter/Telemetry | 4 files (`250–450` LOC each) | **WP-0b** |
| **Firmware** | [`main/ui/ui_oled.c`](../../main/ui/ui_oled.c) | 1,016 | OLED task/state + 5 playback views (incl. 32-band FFT) + menu/EQ editor rendering | 3 files (`300–400` LOC each) | **WP-1a** |
| **Firmware** | [`main/main.c`](../../main/main.c) | 985 | `app_main` + Core 1 `audio_dsp_task` + Core 0 menu dispatcher + on-device PEQ editor | 3 files (`250–380` LOC each) | **WP-1a** |
| **Firmware** | [`main/usb/usb_uac.c`](../../main/usb/usb_uac.c) | 767 | TinyUSB UAC1/HID descriptors + IRAM audio ISR + SPSC ring + 10.14 async feedback | 2 files (`~380` LOC each) | **WP-4c** |
| **Firmware** | [`main/hal/debug_suite.c`](../../main/hal/debug_suite.c) | 677 | HID router/task + profiler/tone gen + `vprintf` log ring + DSP snapshot formatter | 2 files (`~340` LOC each) | **WP-4c** |
| **Firmware** | [`main/dsp/dsp_biquad.c`](../../main/dsp/dsp_biquad.c) | 580 | RBJ/SVF coefficient math + magnitude evaluator + Auto-Preamp + OLED curve | 2 files (`~290` LOC each) | **WP-0b** |
| **Firmware** | [`main/dsp/dsp_nvs.c`](../../main/dsp/dsp_nvs.c) | 576 | NVS v3 read/write/CRC32 + default profiles/sanitization + legacy v1/v2 migration | 2 files (`~290` LOC each) | **WP-4c** |
| **Firmware** | [`main/usb/usb_hid.c`](../../main/usb/usb_hid.c) | 516 | Outbound report builders (`0x01`/`0xFD`/`0xFE`) + inbound `SET_REPORT` command switch | 2 files (`~260` LOC each) | **WP-4c** |
| **WebHID** | [`tools/webhid_tuner/src/hooks/useAscendanceDevice.js`](../../tools/webhid_tuner/src/hooks/useAscendanceDevice.js) | 995 | HID transport + DSP actions + preset import/export + debug suite | Facade + 4 domain hooks | **WP-2a** |
| **WebHID** | [`tools/webhid_tuner/src/hid/protocol.js`](../../tools/webhid_tuner/src/hid/protocol.js) | 617 | Constants + encoders + decoders + debug protocol | Facade + 4 modules | **WP-2a** |
| **WebHID** | [`tools/webhid_tuner/src/components/BandGrid.jsx`](../../tools/webhid_tuner/src/components/BandGrid.jsx) | 514 | Grid layout/toolbar + per-band row controls & formatting | 2 components | **WP-2b** |
| **Android** | [`tools/android_companion/.../ui/DacViewModel.kt`](../../tools/android_companion/app/src/main/java/com/ascendance/dac/ui/DacViewModel.kt) | 1,043 | USB sync + DSP actions + local presets/import-export + debug delegation | Facade + 3 controllers (+ existing `DebugSuiteController`) | **WP-3a** |
| **Android** | [`tools/android_companion/.../usb/PeqPacketCodec.kt`](../../tools/android_companion/app/src/main/java/com/ascendance/dac/usb/PeqPacketCodec.kt) | 567 | Constants + packet builders + report parser + debug codec | Facade + 3 codec files | **WP-3a** |
| **Android** | [`tools/android_companion/.../ui/screens/PresetsTab.kt`](../../tools/android_companion/app/src/main/java/com/ascendance/dac/ui/screens/PresetsTab.kt) | 503 | DAC 1–8 slot list + local presets + AutoEQ/APO import/export | Replaced by Effect-Rack sheets/cards | **WP-3c** |

---

## 3. Subsystem Split Blueprints

### 3.1 Firmware — `main/dsp/`

#### `dsp_core.c` (2,284 LOC) → 4 Files + `dsp_biquad.c` (580 LOC) → 2 Files
Split strictly along the **Core 0 control/staging** vs. **Core 1 real-time audio** seam:

- `main/dsp/dsp_state.c` (~320 LOC): Shared `s_peq_lock`, global Core 0/1 state definitions, `configure_limiter_rt_for_sr()`, and `peq_dsp_init()`.
- `main/dsp/dsp_api.c` (~450 LOC): All Core 0 public setters/getters (`peq_dsp_select_preset`, `peq_dsp_update_user_band_ch`, `peq_dsp_set_pro_cfg`, `peq_dsp_set_ab_bypass`, `peq_dsp_get_vu_metrics`, `peq_dsp_read_fft_snapshot`, etc.) + `stage_pending_from_active_ex()` / `stage_pending_harmonics()`.
- `main/dsp/dsp_rt_kernels.h` (~380 LOC, `static inline` only):
  - `biquad_filter_sample()` & `run_biquad_block()` (Cytomic TPT SVF `< 120 Hz` + `dsps_biquad_f32`)
  - `dc_block_sample()`, `hb_allpass_cascade()`, `soft_sat_f()`, `eval_bass_sample()`, `eval_exciter_sample()`, `exciter_waveshape_sample()`
  - `soft_clip_s24()`, `tpdf_dither_lsb()`, `clamp_s24_to_s32_dither()`
- `main/dsp/dsp_rt_pipeline.c` (~450 LOC): Core 1 exclusive runtime (`consume_pending_updates_core1()`, `process_peq_loudness_block()`, `process_harmonics_sample()`, `process_mixer_sample()`, `apply_limiter_and_ramp()`, `publish_block_metrics()`, `peq_dsp_process_interleaved_s24_to_s32()`, `peq_dsp_process_interleaved_s16_to_s32()`, `peq_dsp_process_interleaved_s16()`).
- `main/dsp/dsp_biquad.c` (~320 LOC): `calculate_biquad()`, `biquad_is_passthrough()`, `compute_loudness_biquads()`, `compute_tone_biquads()`, `apply_profile_to_biquads()`, `calc_butterworth_lpf()`, `calc_butterworth_hpf()`.
- `main/dsp/dsp_curve_preamp.c` (~260 LOC): `biquad_mag_sq()`, `compute_auto_preamp_db()`, `peq_dsp_eval_curve_db()`.

### 3.2 Firmware — `main/ui/` & `main/main.c`

#### `ui_oled.c` (1,016 LOC) → 3 Files
- `main/ui/ui_oled.c` (~320 LOC): `oled_ui_task`, mutex-protected state setters/getters, auto-dim/sleep timer, overlay timeouts, and top-level frame dispatch.
- `main/ui/ui_oled_views.c` (~400 LOC): Playback views (`Classic HUD`, `EQ Curve`, `VU Meters`, `Split`, `32-Band 1024-pt FFT Spectrum` + Hann window & peak-hold).
- `main/ui/ui_oled_menu.c` (~320 LOC): 2-level categorized menu renderer (`EQ & Presets >`, `Tone & DSP >`, `Output & Sys >`, `Save to DAC *`, `Exit Menu`) + On-Device PEQ Editor screen renderer (with `<= 20` chars/line fit).

#### `main/main.c` (985 LOC) → 3 Files
- `main/main.c` (~300 LOC): `app_main()` boot orchestration + Core 1 `audio_dsp_task()`.
- `main/ui/ui_menu_ctrl.c` (~360 LOC): Core 0 `control_dispatcher_task()`, playback input handler, and 2-level submenu action routing.
- `main/ui/ui_eq_editor.c` (~300 LOC): On-device PEQ band editor state machine (`enter_eq_adjust_mode`, `eq_editor_add_band`, `eq_editor_remove_band`, `cancel_and_revert_eq`, `handle_eq_adjust_event`).

### 3.3 Firmware — Secondary Hygiene Splits (`WP-4c`, Zero Behavior Change)

- `main/usb/usb_uac.c` (767 LOC) → `usb_uac_desc.c` (~350 LOC, descriptors + string/class callbacks) + `usb_uac.c` (~420 LOC, IRAM audio ISR, SPSC ring buffer, 10.14 async feedback).
- `main/usb/usb_hid.c` (516 LOC) → `usb_hid_reports.c` (~220 LOC, `0x01`/`0xFD`/`0xFE` report builders & senders) + `usb_hid.c` (~300 LOC, inbound `SET_REPORT` command router).
- `main/hal/debug_suite.c` (677 LOC) → `debug_log_ring.c` (~260 LOC, `vprintf` hook, 4 KB BSS ring, `debug_log_dsp_snapshot()`) + `debug_suite.c` (~410 LOC, HID command router, `debug_hid_task`, profiler, 24-bit tone generator).
- `main/dsp/dsp_nvs.c` (576 LOC) → `dsp_nvs.c` (~350 LOC, NVS v3 save/load + CRC32 delta writes) + `dsp_nvs_migrate.c` (~230 LOC, `init_flat_profile`, `setup_default_slots`, `setup_default_dsp_pro`, `sanitize_profile`, v1/v2 migration).

### 3.4 WebHID — `tools/webhid_tuner/src/`

#### `hooks/useAscendanceDevice.js` (995 LOC) → Thin Facade + 4 Domain Hooks
- `hooks/useAscendanceDevice.js` (~220 LOC): Composes the 4 domain hooks below and preserves the exact return shape consumed by `App.jsx`.
- `hooks/useHidTransport.js` (~260 LOC): WebHID connect/disconnect, auto-reconnect, `sendPacket`, report listener, and initial device sync (`0x01`..`0xFE`).
- `hooks/useDspActions.js` (~300 LOC): PEQ/GEQ band updates, Tone Control, Preamp, A/B bypass, Dual-Mono, Dynamics, Harmonics, DSP Pro, Mixer, and chunked FIR upload.
- `hooks/usePresetLibrary.js` (~280 LOC): 8-slot DAC operations, Local Preset Library (with in-place overwrite), 8-slot JSON backup/restore, AutoEQ/APO import/export, and 30-step Undo/Redo + Revert history.
- `hooks/useDebugSuite.js` (~220 LOC): Opt-in Debug Suite probe, telemetry stream, firmware/WebAudio tone fallback, log stream, and unified JSON report export.

#### `hid/protocol.js` (617 LOC) → Facade + 4 Modules
- `hid/constants.js` (~120 LOC): Magic, command IDs, filter/mixer/loudness/exciter enums, clamp helpers.
- `hid/encoders.js` (~220 LOC): `buildSetBandPacket`, `buildSetDspProPacket` (with `0x80` Tone Control flag), `buildSetHarmonicsPacket`, `buildFirChunkPackets`, etc.
- `hid/decoders.js` (~200 LOC): `parseInputReport` (`0x01`, `0xFD` v2 with Tone Control & `-18 dB` auto-preamp, `0xFE`).
- `hid/debugProtocol.js` (~150 LOC): `0x70..0x74` encoders + `0xFC` decoders.
- `hid/protocol.js` (~40 LOC): Barrel re-export preserving 100% import compatibility.

#### `components/BandGrid.jsx` (514 LOC) → 2 Components
- `components/BandGrid.jsx` (~280 LOC): Header toolbar, PEQ / 10-band GEQ switcher, active band count, and list container.
- `components/BandRow.jsx` (~240 LOC): Single band row with frequency/gain/Q sliders, click-to-edit inline numeric inputs, and per-band Bypass/Solo buttons.

### 3.5 Android Companion — `tools/android_companion/`

#### `ui/DacViewModel.kt` (1,043 LOC) → Thin Facade + 3 Controllers (+ existing `DebugSuiteController.kt`)
- `ui/DacViewModel.kt` (~260 LOC): Owns `MutableStateFlow<DacUiState>`, `viewModelScope`, and delegates all actions to controllers.
- `ui/HidSyncController.kt` (~260 LOC): USB attach/detach/permission, polling/report dispatch, `HidStateReducer` bridge, and connection lifecycle.
- `ui/DspActionDispatcher.kt` (~320 LOC): Live PEQ/GEQ, Tone Control, Preamp, A/B, Dual-Mono, Dynamics, Harmonics, DSP Pro, Mixer, and FIR commands + 30-step Undo/Redo stack.
- `ui/PresetLibraryController.kt` (~280 LOC): DAC Slots 1–8, Local Preset Library (in-place overwrite), 8-slot JSON backup/restore, and AutoEQ/APO import/export.

#### `usb/PeqPacketCodec.kt` (567 LOC) → Facade + 3 Codecs
- `usb/PeqPacketEncoder.kt` (~240 LOC): Standard `0x01..0x14` builders (including `0x0F` Tone Control bit 7).
- `usb/PeqPacketDecoder.kt` (~220 LOC): `0x01`, `0xFD` (v2 Tone Control + `-18 dB` auto-preamp), `0xFE` parsers.
- `usb/DebugPacketCodec.kt` (~150 LOC): `0x70..0x74` builders + `0xFC` parsers.
- `usb/PeqPacketCodec.kt` (~80 LOC): Object facade preserving all existing `PeqPacketCodec.*` call sites and `PeqPacketCodecTest.kt`.

#### `ui/screens/PresetsTab.kt` (503 LOC) → Effect-Rack Sheets & Cards (`WP-3c`)
- Replaced during the WP-3 Effect-Rack redesign by `ui/sheets/PresetsSlotsSheet.kt` (~240 LOC), `ui/components/LocalPresetCard.kt` (~160 LOC), and `ui/components/BackupRestoreSection.kt` (~140 LOC).

---

## 4. Right-Sized `v0.6.0` Micro-WP Execution Roadmap

To keep every agent session fast, reviewable, and low-risk, the remaining `v0.6.0` roadmap is sliced into **short, single-subsystem Micro-WPs** (each ~15–30 min of focused edits, `<= 6` files touched):

| Micro-WP | Subsystem | Type | Exact Scope | Exit Verification Gate |
| :--- | :--- | :--- | :--- | :--- |
| **WP-0** *(done)* | Firmware DSP | Feature / Fix | TPT SVF `< 120 Hz`, FMA harmonics, Tone Control DSP/NVS/HID, Auto-Preamp `-18 dB`, `-O2`/240 MHz, telemetry accuracy | Math check + CI green on `dev` |
| **WP-0b** *(done)* | Firmware DSP | Refactor | Split `dsp_core.c` → `dsp_state.c`, `dsp_api.c`, `dsp_rt_kernels.h`, `dsp_rt_pipeline.c`; split `dsp_biquad.c` → `+ dsp_curve_preamp.c`; update `main/CMakeLists.txt` | ESP-IDF v6.1 CI green (`0ef1acb`, run `49771049737`) |
| **WP-1a** *(done)* | Firmware UI | Refactor | Split `ui_oled.c` → `+ ui_oled_views.c`, `ui_oled_menu.c`; split `main.c` → `+ ui_menu_ctrl.c`, `ui_eq_editor.c` | ESP-IDF v6.1 CI green (`8b8e8d1`, run `50666824804`) |
| **WP-1b** *(done)* | Firmware UI | Feature | Implement 2-level categorized OLED submenu (`EQ & Presets >`, `Tone & DSP >`, `Output & Sys >`, `Save to DAC *`, `Exit Menu`) + Tone Control menu items + unsaved `*` dirty badge (`<= 20` chars/line) | ESP-IDF v6.1 CI green (`e964afe`, run `5076075...`) |
| **WP-2a** *(done)* | WebHID Core | Refactor + Codec | Split `hid/protocol.js` (`constants`/`encoders`/`decoders`/`debugProtocol`) & `useAscendanceDevice.js` (4 domain hooks); add `0x0F`/`0xFD` Tone Control & `-18 dB` Auto-Preamp parity | CI green (`381a94e`, run `5076178...`) |
| **WP-2b** *(pushed)* | WebHID EQ UI | Refactor + Feature | Split `BandGrid.jsx` (`+ BandRow.jsx`); add PEQ / 10-band GEQ (`31 Hz–16 kHz`, `Q=1.41`) switcher, client-side per-band Bypass/Solo, Tone Control card, and click-to-edit inline numeric inputs | Vitest `19/19` + Release/Debug `esbuild` OK (`131795d`) |
| **WP-2c** *(pushed)* | WebHID Workflow | Feature | Add unsaved badge, 30-step Undo/Redo + Revert, keyboard shortcuts, auto-reconnect, Local Preset in-place overwrite + push to any slot (1–8), and 8-slot JSON backup/restore | Vitest `20/20` + Release/Debug `esbuild` OK (`fb523bf`) |
| **WP-3a** *(pushed)* | Android Core | Refactor + Codec | Split `PeqPacketCodec.kt` (`Encoder`/`Decoder`/`Debug`) & `DacViewModel.kt` (`HidSync`/`DspAction`/`PresetLibrary`); add `0x0F`/`0xFD` Tone Control, `-18 dB` Auto-Preamp, Undo/Redo, and **BUG-01** `Modifier.imePadding()` audit | CI triggered (`84f7ce3`, run `5077209...`) |
| **WP-3b** *(pushed)* | Android Effect-Rack | Feature | Build ViPER4Android/Wavelet Grouped Effect-Rack screen (`EQ & FILTERING` / `HARMONICS & DYNAMICS` / `SPATIAL & OUTPUT`), collapsible PEQ/GEQ + Tone card, sticky top bar (`Slot · Name ▾`, `Unsaved`, Undo, A/B, Save), tap-value-pill IME-safe numeric dialog | CI triggered (`a48555e`, run `5077209...`) |
| **WP-3c** *(pushed)* | Android Sheets | Feature | Replace `PresetsTab.kt` with `PresetsSlotsSheet` & `DacOledSheet` `ModalBottomSheet`s, Local Preset in-place overwrite, and 8-slot JSON backup/restore parity with WebHID | CI triggered (`37ba998`, run `5077209...`) |
| **WP-4a** *(working tree)* | Cross-Layer Tests | Verification | Update `docs/protocol/hid_vectors.json` for `v0.6.0` (`0x0F` Tone, `0xFD` v2, `-18 dB` Auto-Preamp) + shared `docs/protocol/backup_v1_sample.json` & bidirectional key normalization in Vitest & JUnit | Vitest `20/20` + `esbuild` OK; Gradle pending push |
| **WP-4b** *(working tree)* | Documentation | Docs | Sync `docs/guides/usb_dac_guide.md`, `docs/firmware/current_firmware_implementation.md`, `docs/firmware/software.md`, `docs/guides/ui_and_controls_guide.md`, and `README.md` | Docs & link review complete |
| **WP-4c** *(optional)* | Firmware Hygiene | Refactor | **Implemented in working tree** — split `usb_uac.c` (`392`) + `usb_descriptors.c` (`159`) + `usb_uac_spsc.c` (`238`), `usb_hid.c` (`344`) + `usb_hid_reports.c` (`178`), `debug_suite.c` (`470`) + `debug_suite_log.c` (`213`), `dsp_nvs.c` (`391`) + `dsp_nvs_load.c` (`201`) | ESP-IDF v6.1 CI green |
