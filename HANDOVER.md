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

## 3. Immediate Next Step — Phase 2 / WP-0 (Firmware DSP, Perf & Telemetry Fixes)

Implement **WP-0 (Firmware DSP)**:
1. **BUG-04 Fix (TPT SVF `< 120 Hz`):** Replace `use_double` software-emulated `double` DF2T in `main/dsp/dsp_biquad.c` with hardware `float32` **Cytomic/TPT State Variable Filter (SVF)** for `< 120 Hz` PEQ bands, Equal Loudness `80 Hz` shelf, and Tone Control Bass `100 Hz` shelf.
2. **BUG-02 Fix (Division-Free FMA Harmonics):** Replace `fast_tanh_f()` software divisions and `|u|=3` hard-clamp kinks in `eval_exciter_sample()` / Bass Enhancer (`main/dsp/dsp_core.c`, `main/dsp/dsp_harmonics.c`) with division-free, band-limited FMA polynomial waveshapers.
3. **Dedicated Firmware Tone Control (`Bass / Treble ±6.0 dB`, `0.5 dB` steps):** Stack after 10-band PEQ with click-free 15 ms crossfade, additive HID/NVS fields (`dsp_pro_v1` / `0xFD` `reserved` bytes) and safe `v0.5.x` migration.
4. **BUG-03 Fix (Auto-Preamp Headroom):** Include Dynamic Bass and Tone Control boosts in `compute_auto_preamp_db()` and extend Auto-Preamp floor from `-12 dB` to `-18 dB`.
5. **Compiler Perf & Telemetry Accuracy:** Enable `CONFIG_COMPILER_OPTIMIZATION_PERF=y` (`-O2`) + `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y` in [`sdkconfig.defaults`](sdkconfig.defaults); gate `s_dma_underruns` on active streaming in [`main/audio/audio_i2s.c`](main/audio/audio_i2s.c); normalize `avgUs`/`peakUs` per `1000 µs` budget in [`main/hal/debug_suite.c`](main/hal/debug_suite.c).

---

## 4. Queued Roadmap — Remaining Phase 2 (`v0.6.0` QoL & Android Effect-Rack Redesign)

### Confirmed Bugs (Root Causes Verified in Code)
- **BUG-01 (Android IME Overlap):** `MainActivity.kt` calls `enableEdgeToEdge()` without `Modifier.imePadding()` on lists/sheets/dialogs.
- **BUG-02 (Exciter `Tape` & `Sheen` Distort, `Tube` Clean):** `eval_exciter_sample()` in `main/dsp/dsp_core.c` runs inside 2× OS (`24` allpass/stereo sample); `Tape` (`8` `fdiv`/sample) & `Sheen` (`12` `fdiv`/sample) call `fast_tanh_f()` twice (software ~20-cycle division on Xtensa LX7) + hard-clamp kink at `|u|=3` causing aliasing. **Fix:** Division-free, band-limited FMA polynomial waveshapers for Exciter & Bass Enhancer.
- **BUG-03 (All Dynamics ON Distorts):** Cumulative Core 1 CPU underrun (Loudness `80 Hz` software `double` + Harmonics divisions) + `compute_auto_preamp_db()` omits Dynamic Bass (`+6 dB`) and caps at `-12 dB`. **Fix:** TPT SVF + division-free harmonics + include Dynamic Bass & Tone Control in Auto-Preamp with `-18 dB` floor.
- **BUG-04 (Sub-Bass PEQ `< 120 Hz` Distorts for All Filter Types):** `dsp_biquad.c:160` sets `use_double = (freq_hz < 120.0f)`, running software-emulated `double` DF2T (~700 cycles/sample/ch, 4× during crossfade) on Xtensa LX7. **Fix:** Replace `use_double` with hardware `float32` **Cytomic/TPT State Variable Filter (SVF)** for `< 120 Hz` PEQ, Loudness `80 Hz`, and Tone Control Bass `100 Hz`.

### Locked `v0.6.0` Feature & UI Decisions
- **WP-0 (Firmware DSP):** TPT SVF (`< 120 Hz`), division-free FMA harmonics, **Dedicated Firmware Tone Control (`Bass / Treble ±6.0 dB`, `0.5 dB` steps)** stacked after 10-band PEQ (additive HID/NVS fields with safe `v0.5.x` migration), updated Auto-Preamp (`-18 dB` cap).
- **WP-1 (Firmware OLED):** Replace 18-item flat menu with 2-level categorized submenus (`EQ & Presets >`, `Tone & DSP >`, `Output & Sys >`, `Save to DAC *`, `Exit Menu`) + unsaved `*` dirty badge (`<= 20` chars/line).
- **WP-2 (WebHID):** Parametric / **Client-side 10-Band Graphic EQ (`31 Hz–16 kHz`, `Q=1.41`)** switcher, Tone Control card, unsaved badge, 30-step Undo/Redo + Revert, keyboard shortcuts, auto-reconnect, **Local Preset Library with in-place overwrite** + push to any slot (1–8), 8-slot JSON backup/restore, client-side per-band Bypass/Solo, click-to-edit inline numeric input on all sliders.
- **WP-3 (Android Companion Redesign):** Full **ViPER4Android / Wavelet Grouped Effect-Rack** UI (`EQ & FILTERING` / `HARMONICS & DYNAMICS` / `SPATIAL & OUTPUT`) with collapsible live PEQ/GEQ card, 1-tap switches, sticky top bar (`Slot · Name ▾` + `Unsaved` + Undo + A/B + Save), `Presets & Slots` & `DAC & OLED` `ModalBottomSheet`s, tap-value-pill IME-safe numeric dialog on all sliders, Local Preset in-place overwrite, 8-slot JSON backup/restore parity with WebHID, and **BUG-01** `imePadding()` fix.
- **WP-4 (Parity, Tests & Docs):** Sync `v0.6.0` HID protocol, shared 8-slot JSON schema tests, Vitest + Gradle + ESP-IDF v6.1 CI verification, and updated docs.
