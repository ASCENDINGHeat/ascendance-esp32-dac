# Project ASCENDANCE — Session Handover (`v0.6.0` & Debug Suite)

**Last Updated:** 2026-12-23
**Active Branch:** `dev` (pushed through `d2e5056`; all `WP-0`..`WP-4c` complete)
**Latest CI Status:** Pushed `WP-4c` (`7702ce5`) + ESP-IDF v6.1 header attribute fix (`693262b`) + TinyUSB linker reachability fix (`d2e5056`) to `dev` (`debug-suite.yml`, CI run `5097937...` triggered).
**Hardware Constraint (CRITICAL):** On-board CH340/CH430P USB-UART bridge is **dead**. Firmware is flashed via ESP32-S3 native USB-Serial/JTAG Download Mode (`GPIO 19/20`), and TinyUSB owns `GPIO 19/20` once booted — therefore **HID (`EP 0x02`/`0x82`) is the sole live diagnostic/log channel** (never add USB CDC, which would exhaust ESP32-S3's `1,024 B` shared DWC2 FIFO).

---

## 0. External Agent Onboarding (Environment-Agnostic)

Read these repository files before making edits:
1. [`AGENTS.md`](AGENTS.md) — Non-negotiable firmware/DSP invariants (forbids `GPIO 33–37`, Core 1 zero-heap/isolation, `15 ms` crossfading, `GPIO 7` mute-before-reclock, DWC2 `<= 294 B` packet limit, OLED `<= 20` chars/line, accessible audiophile UI copy).
2. [`docs/reference/modularization_plan_v0.6.0.md`](docs/reference/modularization_plan_v0.6.0.md) — Exact monolith split blueprints (`250–450 LOC` target per file) and Micro-WP execution roadmap.
3. [`docs/reference/agentic_ai_reference.md`](docs/reference/agentic_ai_reference.md) & [`docs/software_functions/README.md`](docs/software_functions/README.md) — Hardware & subsystem reference.

### Verification Commands (Run per Touched Subsystem)
- **WebHID (`tools/webhid_tuner/`):**
  ```bash
  cd tools/webhid_tuner && npm test && npm run build
  node -e "const fs=require('fs'),h=fs.readFileSync('dist/index.html','utf8'),m=h.match(/<script[^>]*>([\s\S]*?)<\/script>/); if(!m) process.exit(1); new Function(m[1]); console.log('dist/index.html JS OK');"
  ```
  *(Never commit `tools/webhid_tuner/dist/` or `node_modules/`.)*
- **Android (`tools/android_companion/`):**
  ```bash
  cd tools/android_companion && ./gradlew testDebugUnitTest lintDebug
  ```
- **ESP32-S3 Firmware (`main/`):**
  - Local (if ESP-IDF v6.1 is installed): `idf.py set-target esp32s3 && idf.py build` (add `-DSDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.debug"` for Debug Suite build).
  - CI: Push to `dev` (or any non-`main` branch) to trigger [`.github/workflows/debug-suite.yml`](.github/workflows/debug-suite.yml). Append `[skip ci]` to docs-only commits. Only check that the CI run has started (`gh run list`); do not watch/block until completion.

---

## 1. Bug Tracker (`v0.6.0`)

| ID | Subsystem | Symptom | Verified Root Cause | Status |
| :--- | :--- | :--- | :--- | :--- |
| **BUG-01** | Android | Software keyboard (IME) covers focused text inputs (preset rename, AutoEQ/slot fields, dialogs). | [`MainActivity.kt`](tools/android_companion/app/src/main/java/com/ascendance/dac/MainActivity.kt#L102) enables `enableEdgeToEdge()` while [`AndroidManifest.xml`](tools/android_companion/app/src/main/AndroidManifest.xml#L21) sets `adjustResize`, but **no `Modifier.imePadding()`** is applied to `Scaffold` content, scrollable lists, bottom sheets, or input dialogs. | **Fixed in `84f7ce3` (WP-3a) & `WP-3b`/`WP-3c`** |
| **BUG-02** | Firmware DSP | Harmonic Exciter `Tape` and `Sheen` distort while `Tube` is clean. | `eval_exciter_sample()` ran inside 2× OS calling `fast_tanh_f()` software divisions (`8–12` `fdiv`/sample) + hard-clamp kink at `\|u\|=3`, pushing Core 1 to `109.4%` CPU. | **Fixed in `35d19a2` (WP-0)** *(pending HW capture)* |
| **BUG-03** | Firmware DSP | Toggling all Dynamics ON causes distortion. | Compounding Core 1 CPU underrun (software `double` + `fdiv`) and uncapped gain staging (`compute_auto_preamp_db()` omitted Dynamic Bass & capped at `-12 dB`). | **Fixed in `35d19a2` (WP-0)** *(pending HW capture)* |
| **BUG-04** | Firmware DSP | Any PEQ band `< 80–120 Hz` distorts even at `-37 dBFS`. | `calculate_biquad()` set `use_double = (freq_hz < 120.0f)`, invoking software-emulated `double` DF2T on Xtensa LX7 (`+246 µs/ms`, `96.6%` CPU + active DMA underruns). | **Fixed in `35d19a2` (WP-0)** *(pending HW capture)* |

---

## 2. Verified `v0.6.0` HID Wire Contract (Authoritative for `WP-2a` / `WP-3a`)

Packet struct [`webhid_peq_packet_t`](main/usb/usb_hid.h#L59-L69): 64 bytes, header bytes `0..11` (`magic=0x4551`, `cmd`, `band_idx`, `filter_type`, `enabled`, `freq_hz`, `gain_db_x10`, `q_x100`), payload `reserved[0..51]` at **packet bytes `12..63`**.

- **Host → DAC: `0x0F` `WEBHID_CMD_SET_DSP_PRO`** ([`main/usb/usb_hid.c`](main/usb/usb_hid.c#L406-L435)):
  - Byte `3` (`band_idx`): `flags` bitmask: `0x01` TPDF Dither, `0x02` Subsonic HPF, `0x04` Log Vol Taper, `0x08` Dynamic Bass, `0x10` Auto-Preamp, `bits 5..6` Output Trim (`0..3`), **`0x80` Tone Control Present** (100% backwards-compatible with `v0.5.x` clients that leave bit 7 = `0`).
  - Byte `4` (`filter_type`): `dynamic_bass_amount_pct` (`0..100`).
  - Byte `5` (`enabled`): `oled_view` (`0..OLED_VIEW_COUNT-1`, or `0xFF` = unchanged).
  - Byte `12` (`reserved[0]`): `int8_t tone_bass_db_x10` (`-60..+60` = `-6.0..+6.0 dB`, `100 Hz` Low Shelf, `0.5 dB` UI steps) — applied only when `flags & 0x80`.
  - Byte `13` (`reserved[1]`): `int8_t tone_treble_db_x10` (`-60..+60` = `-6.0..+6.0 dB`, `10 kHz` High Shelf, `0.5 dB` UI steps) — applied only when `flags & 0x80`.
- **DAC → Host: `0xFD` `WEBHID_REPORT_SUB_EXT_STATE`** ([`main/usb/usb_hid.c`](main/usb/usb_hid.c#L85-L106)):
  - Byte `39` (`reserved[27]`): `uint8_t auto_preamp_att_x10` (`0..180` = `0.0` to `-18.0 dB`; extended from `120` in `v0.5.x`).
  - Byte `40` (`reserved[28]`): `2` (DSP Pro telemetry schema v2; `1` on `v0.5.x` firmware).
  - Byte `41` (`reserved[29]`): `pro_flags` (`bits 0..6` matching `0x0F`).
  - Byte `42` (`reserved[30]`): `dynamic_bass_amount_pct` (`0..100`).
  - Byte `43` (`reserved[31]`): `oled_view`.
  - Byte `44` (`reserved[32]`): `int8_t tone_bass_db_x10` (`-60..+60`, valid when `reserved[28] >= 2`).
  - Byte `45` (`reserved[33]`): `int8_t tone_treble_db_x10` (`-60..+60`, valid when `reserved[28] >= 2`).

---

## 3. Completed — Phase 1 (`WP-D1` Debug Suite & `WP-D2` CI Refactoring)

### WP-D1 — Opt-In Debug Suite (`6528f99`, `5ad97d3`, `5ca1846`)
Implemented single-codebase, backwards- & forwards-compatible **Debug Suite** across Firmware (`CONFIG_ASCENDANCE_DEBUG_SUITE` / `sdkconfig.debug`), WebHID (`VITE_DEBUG_SUITE=1`), and Android (`BuildConfig.DEBUG_SUITE` + side-by-side `.debug` APK):
- **Frozen Opt-In Diagnostic HID Protocol (`v1.0`, Magic `0x4551`, 64 B):**
  - `0x70` `CMD_DEBUG_PROBE` → `0xFC` `sub_type=0x01` (`proto_ver=0x10`, `cap_mask` bits `0..3`, `esp_reset_reason()`, `crash_detected`, `RTC_NOINIT` `boot_count`, 8-char ELF SHA, 8-char FW version, `uptime_sec`).
  - `0x71` `CMD_DEBUG_TELEMETRY` → streams `0xFC` `sub_type=0x02` (Core 1 `cpu_load_pct_x10`, `avg_block_us`, `peak_block_us`, `budget_us`, `underrun_count`, `clip_count`, `limiter_count`, `free_heap_bytes`, `core1_stack_hwm`, `core0_stack_hwm`, `sample_rate_hz`, `tone_mode`, `log_dropped`, `tone_freq_hz`).
  - `0x72` `CMD_DEBUG_TONE` → pre-DSP 24-bit float32 sine/log-sweep (`neg_db` clamped `3..60`), auto-stops on USB disconnect; clients fall back to WebAudio / Android `AudioTrack` on Release FW.
  - `0x73` `CMD_DEBUG_LOG_CTRL` → streams `0xFC` `sub_type=0x03` from static `4 KB` BSS ring via `esp_log_set_vprintf()` (never blocks Core 1), emitting a Core 0 `DSP Snapshot` + `DSP Modules` summary on enable/flush.
  - `0x74` `CMD_DEBUG_BOOTLOADER` (`band_idx=1`, `reserved[0..3]=0xB00710AD`) → asserts `GPIO 7 LOW` (`25 ms`), writes `RTC_CNTL_FORCE_DOWNLOAD_BOOT`, calls `esp_restart()`.
  - **Unified Diagnostic JSON Export:** Android (`DebugReportFormatter.buildJson()`) and WebHID (`buildDebugReportBundle()`) export `probe`, `telemetry`, full live `parameters`, and `fwLogs`.

### WP-D2 — CI Trigger Refactoring (`4f45afe`)
- Split `.github/workflows/build.yml` into path-filtered `main`-only [`firmware.yml`](.github/workflows/firmware.yml), [`webhid.yml`](.github/workflows/webhid.yml), and [`android.yml`](.github/workflows/android.yml).
- Added [`.github/workflows/debug-suite.yml`](.github/workflows/debug-suite.yml) (`branches-ignore: ["main"]` + `workflow_dispatch` toggles, 14-day artifact retention, no release tag).

---

## 4. Baseline Hardware Capture (`5ad97d3`, Pre-WP-0) & Completed Phase 2 / `WP-0` (`35d19a2`)

- **Pre-WP-0 Baseline (`5ad97d3`, `48 kHz`):** `freeHeap=235,167 B`, `hwmC1=6888 B`, `hwmC0=4688 B`. Idle DSP load was `72.0%` (`720 µs/ms`) due to missing `-O2`/240 MHz; `< 120 Hz` PEQ pushed Core 1 to `96.6%` (`+42` active DMA underruns); Exciter `Tape` pushed Core 1 to `109.4%` (`1094 µs/ms`).
- **WP-0 Implemented & CI-Verified (`35d19a2`, run `48611440645` green; pending post-flash HW capture):**
  1. **BUG-04 Fix (TPT SVF `< 120 Hz`):** Hardware `float32` Cytomic/TPT SVF in [`main/dsp/dsp_biquad.c`](main/dsp/dsp_biquad.c) / [`main/dsp/dsp_core.c`](main/dsp/dsp_core.c) (`0.000188 dB` worst mag error vs. `float64` RBJ).
  2. **BUG-02 Fix (Division-Free FMA Harmonics):** `C1`-smooth `soft_sat_f()` + degree-2/3 FMA polynomial waveshapers in `eval_bass_sample()` / `eval_exciter_sample()`.
  3. **Dedicated Firmware Tone Control (`Bass 100 Hz` / `Treble 10 kHz`, `±6.0 dB`):** Post-PEQ with 15 ms crossfade, lossless `dsp_pro_v1` NVS `v1 -> v2` migration (`peq_dsp_pro_nvs_v2_t`), `0x0F`/`0xFD` v2 HID wiring.
  4. **BUG-03 Fix (Auto-Preamp Headroom):** Includes Tone Control + Dynamic Bass in `compute_auto_preamp_db()`, floor extended to `-18 dB`.
  5. **Perf & Telemetry Accuracy:** `CONFIG_COMPILER_OPTIMIZATION_PERF=y` (`-O2`) + `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y` in [`sdkconfig.defaults`](sdkconfig.defaults); gated `s_dma_underruns` on active streaming in [`main/audio/audio_i2s.c`](main/audio/audio_i2s.c) + [`main/main.c`](main/main.c); normalized `avgUs`/`peakUs` per `1000 µs` budget in [`main/hal/debug_suite.c`](main/hal/debug_suite.c).

---

## 5. Immediate Next Step & Queued Micro-WP Roadmap (`v0.6.0`)

Each Micro-WP touches **1 subsystem**, **2–6 files**, keeps every file within `250–450 LOC`, and ends with a deterministic verification gate (full split blueprints in [`docs/reference/modularization_plan_v0.6.0.md`](docs/reference/modularization_plan_v0.6.0.md)):

1. **`WP-0b` *(done — `0ef1acb`, CI `49771049737` green)*:** Split `dsp_core.c` (`2,284` LOC) → `dsp_state.c` (`360`), `dsp_api.c` (`724`), `dsp_rt_kernels.h` (`387`, `static inline` Core 1 hot path), `dsp_rt_pipeline.c` (`808`); split `dsp_biquad.c` (`580` → `419`) + `dsp_curve_preamp.c` (`162`); updated `dsp_internal.h` & `main/CMakeLists.txt`.
2. **`WP-1a` *(done — `8b8e8d1`, CI `50666824804` green)*:** Split `ui_oled.c` (`1,016` → `449` LOC) + `ui_oled_internal.h` (`22`) + `ui_oled_views.c` (`388`) + `ui_oled_menu.c` (`235`); split `main.c` (`985` → `324` LOC) + `ui_ctrl.h` (`30`) + `ui_menu_ctrl.c` (`386`) + `ui_eq_editor.c` (`312`); updated `main/CMakeLists.txt`.
3. **`WP-1b` *(pushed — `e964afe`, CI triggered)*:** 2-level categorized OLED menu (`EQ & Presets >`, `Tone & DSP >`, `Output & Sys >`, `Save to DAC *`, `Exit Menu`) across `ui_oled.h` (`174`), `ui_oled.c` (`471`), `ui_oled_menu.c` (`330`), `ui_menu_ctrl.c` (`483`), `ui_eq_editor.c` (`316`) + `Tone Bass` / `Tone Treble` (`±6.0 dB`, `1.0 dB` steps) + thread-safe unsaved `*` dirty badge; verified `<= 20` chars/line (`162` draws, `0` failures).
4. **`WP-2a` *(done — `381a94e`, CI `5076178...` green)*:** Split `tools/webhid_tuner/src/hid/protocol.js` (`617` → `4` LOC barrel) into `constants.js`, `encoders.js`, `decoders.js`, `debugProtocol.js`; split `useAscendanceDevice.js` (`995` → `300` LOC facade) into `useHidTransport.js`, `useDspActions.js`, `usePresetLibrary.js`, `useDebugSuite.js`; added `v0.6.0` `0x0F`/`0xFD` v2 Tone Control & `-18 dB` Auto-Preamp parity.
5. **`WP-2b` *(pushed — `131795d`)*:** Split `BandGrid.jsx` (`437`) + `BandRow.jsx` (`332`); added PEQ / 10-Band GEQ (`31 Hz–16 kHz`, `Q=1.41`) switcher, client-side per-band Bypass/Solo, `ToneControlCard.jsx` (`107`), and click-to-edit inline numeric pills (`19/19` Vitest + Release/Debug `esbuild` OK).
6. **`WP-2c` *(pushed — `fb523bf`)*:** Added unsaved badge, 30-step Undo/Redo + Revert (`useTuningHistory.js`, `120`), keyboard shortcuts (`Ctrl+Z`/`Y`/`S`, `B`), WebHID auto-reconnect, Local Preset in-place overwrite + push to any slot (1–8), and 8-slot JSON backup/restore (`backupSchema.js`, `PresetLibraryCard.jsx`, `usePresetTransfer.js`; `20/20` Vitest + Release/Debug `esbuild` OK).
7. **`WP-3a` *(pushed — `84f7ce3`)*:** Split `PeqPacketCodec.kt` (`196`) into `PeqPacketEncoder.kt` (`218`), `PeqPacketDecoder.kt` (`169`), `DebugPacketCodec.kt` (`119`); split `DacViewModel.kt` (`262`) into `HidSyncController.kt` (`203`), `DspActionDispatcher.kt` (`490`), `PresetLibraryController.kt` (`486`) + `BackupCodec.kt` (`129`); added `v0.6.0` Tone Control / `-18 dB` Auto-Preamp parity, 30-step Undo/Redo, JUnit tests, and **BUG-01** `Modifier.imePadding()` fix.
8. **`WP-3b` *(pushed — `a48555e`)*:** Implemented Grouped Effect-Rack screen (`EffectRackScreen.kt`, `EqRackCard.kt`, `ToneControlRackCard.kt`, `RackCard.kt`, `NumericValueDialog.kt`) with `EQ & FILTERING` / `HARMONICS & DYNAMICS` / `SPATIAL & OUTPUT`, collapsible PEQ/GEQ + Tone card, sticky top bar with Undo, and tap-value-pill IME-safe numeric dialog.
9. **`WP-3c` *(pushed — `37ba998`, CI `5077209...` triggered)*:** Replaced `PresetsTab.kt` monolith with `PresetsSlotsSheet.kt` (`249`), `DacOledSheet.kt` (`77`), `LocalPresetCard.kt` (`187`), `BackupRestoreSection.kt` (`161`) with Local Preset in-place overwrite, push to any slot (1–8), and 8-slot JSON backup/restore parity with WebHID.
10. **`WP-4a` *(pushed — `96c842e`, CI `5078800...` triggered)*:** Updated `docs/protocol/hid_vectors.json` (schema v2: `setDspProTone`, `extStateV060`), added shared cross-platform 8-slot fixture `docs/protocol/backup_v1_sample.json`, added bidirectional WebHID↔Android key normalization (`bassAmount`/`bassAmountPct`, `dynamicBassAmount`/`dynamicBassAmountPct`, etc.) in `backupSchema.js` & `BackupCodec.kt`, and wired golden-vector + shared-backup parity tests into both `webhidTuner.test.js` (`20/20` Vitest OK) and `PeqPacketCodecTest.kt`. Also fixed `EffectRackScreen.kt` subpackage imports (`a7bab21`).
11. **`WP-4b` *(pushed — `eb285a3`)*:** Synced `README.md`, `docs/guides/usb_dac_guide.md`, `docs/firmware/software.md`, `docs/firmware/current_firmware_implementation.md`, and `docs/guides/ui_and_controls_guide.md` with `v0.6.0` DSP/HID/OLED/WebHID/Android features.
12. **`WP-4c` *(pushed — `7702ce5`, followed by ESP-IDF fixes `693262b` & `d2e5056`, CI `5097937...` triggered)*:** Split remaining `500–770 LOC` firmware files with zero behavior change:
    - `main/usb/usb_uac.c` (`767` → `392` LOC) + `usb_descriptors.c` (`159`) + `usb_uac_spsc.c` (`238`) + `usb_internal.h` (`35`)
    - `main/usb/usb_hid.c` (`516` → `344` LOC) + `usb_hid_reports.c` (`178`)
    - `main/hal/debug_suite.c` (`677` → `470` LOC) + `debug_suite_log.c` (`213`) + `debug_suite_internal.h` (`45`)
    - `main/dsp/dsp_nvs.c` (`576` → `391` LOC) + `dsp_nvs_load.c` (`201`) + `dsp_nvs_internal.h` (`17`)
    - Updated `main/CMakeLists.txt`.

### Post-`WP-4c` Hardening Queue (`v0.6.0` Static Audit)
- Full remediation tracker: [`docs/reference/code_review_remediation_v0.6.0.md`](docs/reference/code_review_remediation_v0.6.0.md) (`WP-H1`..`WP-H3`: 4 `P1`, 5 `P2`, 1 `P3`; zero `P0` findings; also mirrored on `agent-bridge` board key `v0.6.0-review-audit`).
- **Status (`WP-H1`–`WP-H3`):** Implemented in the working tree (uncommitted, awaiting user commit and push to `dev`).
  - **WebHID (`WP-H3`):** `22/22` Vitest tests passed (`tests/webhidTuner.test.js`), `npm run build` (`esbuild` single-file `dist/index.html`, `255.6 KB`) and inline `<script>` JS syntax check passed.
  - **Android (`WP-H3`):** `25/25` JUnit unit tests (`testDebugUnitTest`) and `lintDebug` passed locally.
  - **Firmware (`WP-H1`, `WP-H2`):** Verified via `clang -Wall -Wextra -Werror` syntax/warning compilation, C host differential/boundary probes, and cold-start static audit (`idf.py` is unavailable locally).
  - **CI Delegation:** ESP-IDF firmware and full CI builds (`.github/workflows/debug-suite.yml` and workflow builds) are delegated to GitHub Actions CI on push to `dev`.
