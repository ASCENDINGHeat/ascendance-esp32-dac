# Project ASCENDANCE — Session Handover (`v0.6.0` & Debug Suite)

**Date:** 2026-12-10
**Active Branch:** `dev` (`5ad97d3`, branched from `main` @ `v0.5.3` / `ce39fa7`, pushed to `origin/dev`)
**Hardware Constraint (CRITICAL):** On-board CH340/CH430P USB-UART bridge is **dead**. Firmware is flashed via ESP32-S3 native USB-Serial/JTAG Download Mode (`GPIO 19/20`), and TinyUSB owns `GPIO 19/20` once booted — therefore **HID (`EP 0x02`/`0x82`) is the sole live diagnostic/log channel** (never add USB CDC, which would exhaust ESP32-S3's `1,024 B` shared DWC2 FIFO).

---

## 1. Completed — Phase 1 (WP-D1 Debug Suite & WP-D2 CI Trigger Refactoring)

### WP-D1 — Opt-In Debug Suite (`6528f99`, `5ad97d3`)
Implemented the single-codebase, backwards- & forwards-compatible **Debug Suite** across Firmware, WebHID, and Android:

- **Frozen Opt-In Diagnostic HID Protocol (`v1.0`, Magic `0x4551`, 64 B):**
  - `0x70` `CMD_DEBUG_PROBE` → replies `0xFC` `sub_type=0x01` (`proto_ver=0x10`, `cap_mask` bits `0..3`, `esp_reset_reason()`, `crash_detected` flag, `RTC_NOINIT` `boot_count`, 8-char ELF SHA, 8-char FW version, `uptime_sec`).
  - `0x71` `CMD_DEBUG_TELEMETRY` (`mode` 0/1/2, `rate_hz` 1..10, `reset_counters`) → streams `0xFC` `sub_type=0x02` (Core 1 `cpu_load_pct_x10`, `avg_block_us`, `peak_block_us`, `budget_us`, `underrun_count`, `clip_count`, `limiter_count`, `free_heap_bytes`, `core1_stack_hwm`, `core0_stack_hwm`, `sample_rate_hz`, `tone_mode`, `log_dropped`, `tone_freq_hz`).
  - `0x72` `CMD_DEBUG_TONE` (`mode` 0=off/1=sine/2=log-sweep, `neg_db` clamped `3..60` for ear safety, `freq_hz` `20..20000`, `sweep_sec_x10` `10..300`) → injects 24-bit float32-generated stereo test signal pre-DSP on Core 1; auto-stops on USB disconnect. Clients gracefully fall back to WebAudio / Android `AudioTrack` when connected to Release/Legacy FW.
  - `0x73` `CMD_DEBUG_LOG_CTRL` (`enabled`, `min_level`, `flush_now`) → streams `0xFC` `sub_type=0x03` (`seq`, `chunk_len <= 55`, `dropped_total`, UTF-8 log bytes) from a static `4 KB` BSS ring buffer hooked via `esp_log_set_vprintf()` (never blocks Core 1), and emits a Core 0 `DSP Snapshot` + `DSP Modules` parameter summary on stream enable/flush.
  - `0x74` `CMD_DEBUG_BOOTLOADER` (`band_idx=1`, `reserved[0..3]=0xB00710AD`) → asserts `GPIO 7 LOW` (`AUDIO_MUTE_RECLOCK`) for `25 ms`, writes `RTC_CNTL_FORCE_DOWNLOAD_BOOT`, calls `esp_restart()`.
  - **Unified Diagnostic JSON Export:** Both Android (`DebugReportFormatter.buildJson()`) and WebHID (`buildDebugReportBundle()`) export `probe`, `telemetry`, full live `parameters` (`slotName`, `abBypass`, `linkedStereo`, `preampDb`, `leftBands`, `rightBands`, `dynamics`, `harmonics`, `dspPro`, `mixer`), and `fwLogs`.
- **Backwards & Forwards Compat:** Release FW (`v0.5.x`) safely ignores `0x70..0x74`; Debug clients detect probe timeout (`350 ms`) and switch to Release FW Compat Mode. Release clients never send `0x70..0x74` so Debug FW emits zero unsolicited `0xFC` frames. Unknown future `0xFC` `sub_type`s safely return `null`.
- **Files Changed / Added:**
  - **Firmware:** [`main/Kconfig.projbuild`](main/Kconfig.projbuild) (`CONFIG_ASCENDANCE_DEBUG_SUITE`), [`sdkconfig.debug`](sdkconfig.debug), [`main/usb/usb_hid.h`](main/usb/usb_hid.h), [`main/usb/usb_hid.c`](main/usb/usb_hid.c), [`main/hal/debug_suite.h`](main/hal/debug_suite.h), [`main/hal/debug_suite.c`](main/hal/debug_suite.c), [`main/CMakeLists.txt`](main/CMakeLists.txt), [`main/dsp/dsp_core.c`](main/dsp/dsp_core.c), [`main/main.c`](main/main.c).
  - **WebHID (`VITE_DEBUG_SUITE=1`):** [`tools/webhid_tuner/scripts/build-singlefile.mjs`](tools/webhid_tuner/scripts/build-singlefile.mjs), [`tools/webhid_tuner/src/hid/protocol.js`](tools/webhid_tuner/src/hid/protocol.js), [`tools/webhid_tuner/src/hooks/useAscendanceDevice.js`](tools/webhid_tuner/src/hooks/useAscendanceDevice.js), [`tools/webhid_tuner/src/components/DebugSuitePanel.jsx`](tools/webhid_tuner/src/components/DebugSuitePanel.jsx), [`tools/webhid_tuner/src/components/HeaderBar.jsx`](tools/webhid_tuner/src/components/HeaderBar.jsx), [`tools/webhid_tuner/src/App.jsx`](tools/webhid_tuner/src/App.jsx), [`tools/webhid_tuner/tests/webhidTuner.test.js`](tools/webhid_tuner/tests/webhidTuner.test.js).
  - **Android (`BuildConfig.DEBUG_SUITE` + side-by-side `.debug` APK):** [`tools/android_companion/app/build.gradle.kts`](tools/android_companion/app/build.gradle.kts), [`tools/android_companion/app/src/debug/res/values/strings.xml`](tools/android_companion/app/src/debug/res/values/strings.xml) (`"ASCENDANCE Debug"`), [`PeqPacketCodec.kt`](tools/android_companion/app/src/main/java/com/ascendance/dac/usb/PeqPacketCodec.kt), [`AscendanceUsbTransport.kt`](tools/android_companion/app/src/main/java/com/ascendance/dac/usb/AscendanceUsbTransport.kt), [`HidStateReducer.kt`](tools/android_companion/app/src/main/java/com/ascendance/dac/ui/HidStateReducer.kt), [`DebugSuiteController.kt`](tools/android_companion/app/src/main/java/com/ascendance/dac/ui/DebugSuiteController.kt), [`DebugTab.kt`](tools/android_companion/app/src/main/java/com/ascendance/dac/ui/screens/DebugTab.kt), [`DacViewModel.kt`](tools/android_companion/app/src/main/java/com/ascendance/dac/ui/DacViewModel.kt), [`MainActivity.kt`](tools/android_companion/app/src/main/java/com/ascendance/dac/MainActivity.kt), [`PeqPacketCodecTest.kt`](tools/android_companion/app/src/test/java/com/ascendance/dac/PeqPacketCodecTest.kt).

### WP-D2 — CI Trigger Refactoring (`4f45afe`, verified green @ `5ad97d3`)
- Split `.github/workflows/build.yml` (removed) into path-filtered `main`-only [`.github/workflows/firmware.yml`](.github/workflows/firmware.yml) and [`.github/workflows/webhid.yml`](.github/workflows/webhid.yml).
- Narrowed [`.github/workflows/android.yml`](.github/workflows/android.yml) to `push` / `pull_request` on `main`.
- Added [`.github/workflows/debug-suite.yml`](.github/workflows/debug-suite.yml) (`branches-ignore: ["main"]` + `workflow_dispatch` boolean toggles, 14-day artifact retention, no release tag) and updated CI links in [`README.md`](README.md).
- **CI Verification:** Run `48413177988` (`5ad97d3` on `dev`) passed all 3 jobs green:
  - `Build Debug Firmware (ESP32-S3 - ESP-IDF v6.1)` — `success` (`ASCENDANCE_debug_merged.bin` + `.elf`)
  - `Build & Test Debug WebHID Tuner (VITE_DEBUG_SUITE=1)` — `success` (`index.html`)
  - `Build & Test Debug Android Companion APK` — `success` (`.debug` APK)

---

## 2. Baseline Hardware Capture (`5ad97d3`, SHA `0b1dbfcd`) & Correlation

Captured via **ASCENDANCE Android Debug Suite** (`48 kHz`, `uptime 258 s`, `resetReason=1`, `crash=false`, `bootCount=1`):
- **Healthy:** `freeHeap=235,167 B`, `hwmC1=6888 B` (of `8192 B`), `hwmC0=4688 B` (of `6144 B`), `clips=0`, `limiter=0`; USB suspend/resume + `GPIO 7` zero-pop mute verified cleanly.
- **Confirmed BUG-03 / BUG-04 CPU Saturation:**
  - *Capture 1 (`uptime 258 s`):* `cpuPct=72.0%` (`avgUs=720 µs` / `budgetUs=1000 µs`), `limiter=0`, `underruns=6817` (`~36.1 s` pre-tone idle × `187.5 desc/s` ≈ `6,769`).
  - *Capture 2 (`uptime 107 s`, `< 120 Hz` PEQ enabled, audible distortion even at `-37 dBFS`):* **`cpuPct=96.6%`** (`avgUs=966 µs` / `1000 µs`, **`+246 µs`** from adding `< 120 Hz` `use_double` DF2T!), `peakUs=19882 µs`, `limiter=33628`, `underruns=3717` (`~19.6 s` idle ≈ `3,675` → **`+42` real active DMA underruns** because `966 µs` DSP + `~80 µs` tone gen exceeds `1000 µs` real-time budget).
  - *Capture 3 (`uptime 489 s`, Harmonic Exciter `Tape` enabled, distorts at `-33 dBFS` with `clips=0, limiter=0`):* **`cpuPct=100.0%` (clamped; actual `109.4%`)**, **`avgUs=1094 µs` / `1000 µs`** (`+128 µs` from `Tape` mode's 2× OS `fast_tanh_f()` software divisions) — confirms **BUG-02** pushes Core 1 permanently past real-time budget.
- **New Findings Discovered from Capture (added to WP-0):**
  1. **Unoptimized Firmware Build (`-Og`):** [`sdkconfig.defaults`](sdkconfig.defaults) omits `CONFIG_COMPILER_OPTIMIZATION_PERF=y` (`-O2`) and `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y`, so ESP-IDF defaults to `-Og` and `160 MHz` at boot — heavily inflating Core 1 DSP time (`720 µs/ms`).
  2. **False-Positive Idle Underruns (`underruns=6817`):** `i2s_tx_on_send_q_ovf_cb` in [`main/audio/audio_i2s.c`](main/audio/audio_i2s.c) increments `s_dma_underruns` even while I2S is idle (`~36.1 s` pre-tone idle × `187.5 desc/s` ≈ `6,769`). Must gate on an active-stream flag.
  3. **Unnormalized `peakUs` (`21760 µs`):** `debug_suite_record_dsp_block()` in [`main/hal/debug_suite.c`](main/hal/debug_suite.c) records raw `elapsed_us` across variable block sizes (`48` vs. up to `256` frames) and wall-clock SPI flash stalls (~15–25 ms during Core 0 NVS commits) against the latest `1000 µs` `budgetUs`.

---

## 3. Completed — Phase 2 / WP-0 (Firmware DSP, Perf & Telemetry Fixes)

Implemented **WP-0** on `dev` (pending CI + hardware capture verification):
1. **BUG-04 Fix (TPT SVF `< 120 Hz`):** Replaced software-emulated `double` DF2T in [`main/dsp/dsp_biquad.c`](main/dsp/dsp_biquad.c) / [`main/dsp/dsp_core.c`](main/dsp/dsp_core.c) with hardware `float32` **Cytomic/TPT SVF** for `< 120 Hz` PEQ bands, Equal Loudness `80 Hz` shelf, Tone Control Bass `100 Hz` shelf, Dynamic Bass `90 Hz` LPF, and Bass Enhancer `< 120 Hz` LPF (`0.000188 dB` worst mag error vs. `float64` RBJ).
2. **BUG-02 Fix (Division-Free FMA Harmonics):** Replaced `fast_tanh_f()` software divisions and `|u|=3` hard-clamp kinks in `eval_bass_sample()` / `eval_exciter_sample()` with `C1`-smooth `soft_sat_f()` + degree-2/3 FMA polynomial waveshapers.
3. **Dedicated Firmware Tone Control (`Bass 100 Hz` / `Treble 10 kHz`, `±6.0 dB`):** Stacked after 10-band PEQ with 15 ms double-buffered crossfade, lossless `dsp_pro_v1` NVS `v1 -> v2` migration (`peq_dsp_pro_nvs_v2_t`), `0xFD` telemetry (`reserved[28]=2`, `reserved[32..33]`), and `0x0F` parsing gated on `flags & 0x80` (100% backwards-compatible with `v0.5.x` clients).
4. **BUG-03 Fix (Auto-Preamp Headroom):** Included Tone Control shelves and Dynamic Bass (`20·log10(1 + amount/100)`) in `compute_auto_preamp_db()` and extended floor from `-12 dB` to `-18 dB` (`0xFD` `reserved[27]` cap `180`).
5. **Compiler Perf & Telemetry Accuracy:** Enabled `CONFIG_COMPILER_OPTIMIZATION_PERF=y` (`-O2`) + `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y` in [`sdkconfig.defaults`](sdkconfig.defaults); gated `s_dma_underruns` on active streaming in [`main/audio/audio_i2s.c`](main/audio/audio_i2s.c) + [`main/main.c`](main/main.c); normalized `avgUs`/`peakUs` per fixed `1000 µs` budget in [`main/hal/debug_suite.c`](main/hal/debug_suite.c).

---

## 4. Immediate Next Step & Queued Micro-WP Roadmap (`v0.6.0`)

To keep agent sessions short, focused (`1` subsystem, `2–6` files per turn), and keep every source file within `250–450 LOC`, the remaining `v0.6.0` work follows the **Micro-WP sequence** defined in [`docs/reference/modularization_plan_v0.6.0.md`](docs/reference/modularization_plan_v0.6.0.md):

- **Next Up — `WP-0b` (Firmware DSP Split, zero behavior change):** Split `dsp_core.c` (`2,284` LOC) → `dsp_state.c`, `dsp_api.c`, `dsp_rt_kernels.h` (`static inline` Core 1 hot path), `dsp_rt_pipeline.c`; split `dsp_biquad.c` → `+ dsp_curve_preamp.c`; update `main/CMakeLists.txt`.
- **`WP-1a` (Firmware UI Split):** Split `ui_oled.c` (`+ ui_oled_views.c`, `ui_oled_menu.c`) and `main.c` (`+ ui_menu_ctrl.c`, `ui_eq_editor.c`).
- **`WP-1b` (Firmware OLED 2-Level Menu):** Categorized submenus (`EQ & Presets >`, `Tone & DSP >`, `Output & Sys >`, `Save to DAC *`, `Exit Menu`) + Tone Control items + unsaved `*` dirty badge (`<= 20` chars/line).
- **`WP-2a` (WebHID Core Split + Codec Parity):** Split `hid/protocol.js` & `useAscendanceDevice.js` (thin facade + 4 domain hooks); add `0x0F`/`0xFD` Tone Control & `-18 dB` Auto-Preamp parity.
- **`WP-2b` (WebHID EQ & Tone UI):** Split `BandGrid.jsx` (`+ BandRow.jsx`); add PEQ / 10-Band GEQ (`31 Hz–16 kHz`, `Q=1.41`) switcher, per-band Bypass/Solo, Tone Control card, and inline click-to-edit numeric inputs.
- **`WP-2c` (WebHID Workflow QoL):** Unsaved badge, 30-step Undo/Redo + Revert, keyboard shortcuts, auto-reconnect, Local Preset in-place overwrite + push to any slot (1–8), 8-slot JSON backup/restore.
- **`WP-3a` (Android Core Split + Codec + BUG-01):** Split `PeqPacketCodec.kt` & `DacViewModel.kt` (thin facade + 3 controllers); add `v0.6.0` Tone Control / `-18 dB` parity, Undo/Redo, and **BUG-01** `Modifier.imePadding()` fix.
- **`WP-3b` (Android Effect-Rack UI):** ViPER4Android/Wavelet Grouped Effect-Rack (`EQ & FILTERING` / `HARMONICS & DYNAMICS` / `SPATIAL & OUTPUT`), collapsible PEQ/GEQ + Tone card, sticky top bar, tap-value-pill IME-safe numeric dialog.
- **`WP-3c` (Android Sheets & Backup):** Replace `PresetsTab.kt` with `PresetsSlotsSheet` & `DacOledSheet` `ModalBottomSheet`s, Local Preset in-place overwrite, 8-slot JSON backup/restore parity.
- **`WP-4a` / `WP-4b` / `WP-4c` (Tests, Docs & Firmware Hygiene):** Sync `docs/protocol/hid_vectors.json` + shared 8-slot JSON schema tests (`WP-4a`), update `docs/` & `README.md` (`WP-4b`), optional split of remaining `500–770 LOC` firmware files (`usb_uac.c`, `usb_hid.c`, `debug_suite.c`, `dsp_nvs.c`) (`WP-4c`).

