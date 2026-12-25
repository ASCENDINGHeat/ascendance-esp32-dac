# Engineering Task Specification — `v0.6.0` Code Review Remediation & Hardening

> **Baseline:** `dev` @ `c1ad771` (`v0.6.0` `WP-0`..`WP-4c`, CI `5097937` green)  
> **Handover Companion:** [`../../HANDOVER.md`](../../HANDOVER.md)  
> **Governing Contracts:** [`../../AGENTS.md`](../../AGENTS.md), [`agentic_ai_reference.md`](agentic_ai_reference.md), [`../protocol/hid_vectors.json`](../protocol/hid_vectors.json), [`../protocol/backup_v1_sample.json`](../protocol/backup_v1_sample.json)  
> **Audit Source:** Multi-agent static audit (`codex` + `agy`, board key `v0.6.0-review-audit`; zero `P0` defects found)

This specification tracks all 10 verified findings (`4 P1`, `5 P2`, `1 P3`) from the `v0.6.0` cross-layer static code review, organized into three single-subsystem hardening work packages (`WP-H1`..`WP-H3`) with exact file/line references, root causes, minimal fixes, and acceptance criteria.

---

## Work Package Overview

| ID | Scope | Priority | Findings Covered | Status |
| :--- | :--- | :--- | :--- | :--- |
| **`WP-H1`** | Firmware DSP, Concurrency & Debug Suite | **P1 (High)** | #1 (`debug_suite_log.c` race), #4 (`dsp_rt_pipeline.c` spinlock), #5 (`DSP Modules:` truncation), #8 (`dsp_curve_preamp.c` narrow peaks) | `[x] Done (CI 51294314354 green — ce3ba34)` |
| **`WP-H2`** | Firmware OLED ↔ HID State & Menu Sync | **P1 (High)** | #2 (`usb_hid.c` unsaved `*` badge sync), #7 (`ui_menu_ctrl.c` HID notify), #10 (`step_tone_db_x10` rounding) | `[x] Done (CI 51294314354 green — ce3ba34)` |
| **`WP-H3`** | WebHID & Android Backup/Restore & Races | **P1 (High)** | #3 (8-slot restore `activeSlotIdx` + `0x0C` Power Config), #6 (`pushLocalPresetToSlot` race), #9 (`encodeSetDspPro` partial tone) | `[x] Done (CI 51294314354 green — ce3ba34)` |

---

## WP-H1: Firmware DSP, Concurrency & Debug Suite

### Task 1.1 (`P1` + `P2`) — Fix Concurrent Log Formatting Race & `DSP Modules:` Truncation
- **Location:** [`main/hal/debug_suite_log.c:32, 53-73, 201-210`](../../main/hal/debug_suite_log.c#L32-L76)
- **Root Cause:**
  1. `static char s_log_fmt_buf[192]` is shared across all Core 0 tasks and written by `vsnprintf()` (L53) *outside* `s_log_lock` (L61). Task preemption between L53 and L61 lets another Core 0 task (`tusb_task`, `ctrl_disp`, `oled_ui_task`, `debug_hid_task`) overwrite the buffer mid-push, garbling streamed HID logs.
  2. `ESP_LOGI(TAG, "DSP Modules: ...")` (L201–210) plus ESP-IDF's timestamp/tag prefix exceeds `192` bytes, silently truncating `tone=` and `mix(...)`.
- **Implementation:**
  1. Remove `static char s_log_fmt_buf[192]` and allocate a stack-local `char fmt_buf[256]` (or `320`) inside `debug_log_vprintf_hook()`.
  2. Verify `DSP Modules:` fits within `fmt_buf` (or split into two concise `ESP_LOGI` lines).

### Task 1.2 (`P1`) — Minimize Core 1 `s_peq_lock` Spinlock Scope
- **Location:** [`main/dsp/dsp_rt_pipeline.c:29-155`](../../main/dsp/dsp_rt_pipeline.c#L29-L155)
- **Root Cause:** `consume_pending_updates_core1()` holds `taskENTER_CRITICAL(&s_peq_lock)` (masking Core 1 interrupts and spinning Core 0 callers) while running 28 biquad/harmonics staging helpers and copying up to `2,048` B of FIR taps (`s_fir_upload_l/r`).
- **Implementation:**
  1. Inside `taskENTER_CRITICAL(&s_peq_lock)`, copy pending parameters/flags into Core 1-private local/static snapshot structs and clear the pending flags.
  2. Release `s_peq_lock`, then run `biquad_stage_target_ch()`, `stage_harm_biquad_target()`, and state transfers outside the critical section.

### Task 1.3 (`P2`) — Capture Narrow High-Q Peaks in Auto-Preamp Sweep
- **Location:** [`main/dsp/dsp_curve_preamp.c:41-80`](../../main/dsp/dsp_curve_preamp.c#L41-L80)
- **Root Cause:** `compute_auto_preamp_db()` evaluates only 48 fixed log-spaced frequencies (`~15%` spacing). A narrow high-Q (`Q = 5–10`) peaking boost sitting between grid points can be under-measured, leaving insufficient headroom.
- **Implementation:**
  1. In addition to the 48 log-spaced points, evaluate the exact center frequency `freq_hz` of each active band (or increase sweep density while retaining the `-18.0 dB` floor).

### WP-H1 Acceptance Criteria
- [x] `debug_log_vprintf_hook()` uses no shared unlocked static buffer and streams full `DSP Modules:` lines without truncating `tone=` or `mix(...)`.
- [x] `consume_pending_updates_core1()` executes biquad/harmonics staging outside `s_peq_lock`.
- [x] `compute_auto_preamp_db()` accurately captures narrow high-Q peaking boosts while preserving the `-18.0 dB` cap.
- [x] ESP-IDF v6.1 Debug Suite CI (`debug-suite.yml`) builds cleanly *(`debug-suite.yml` run `51294314354` green on `ce3ba34` — ESP32-S3 ESP-IDF v6.1 firmware passed in `2m26s`; also verified locally via `clang -Wall -Wextra -Werror`, Gate 2 static audit, and C host differential probes)*.

---

## WP-H2: Firmware OLED ↔ HID State & Menu Sync

### Task 2.1 (`P1`) — Synchronize OLED Unsaved `*` Dirty Badge with WebHID / Android
- **Location:** [`main/usb/usb_hid.c:53-297`](../../main/usb/usb_hid.c#L53-L297)
- **Root Cause:** Live HID tuning commands (`0x02`, `0x03`, `0x04`, `0x07`, `0x08`, `0x0B`, `0x0C`, `0x0E`, `0x0F`, `0x13`) never call `oled_display_set_unsaved_dirty(true)`, and explicit `0x05 WEBHID_CMD_SAVE_TO_PRESET` (L105–110) never calls `oled_display_set_unsaved_dirty(false)`.
- **Implementation:**
  1. Call `oled_display_set_unsaved_dirty(true)` on all live RAM-only HID tuning commands.
  2. Call `oled_display_set_unsaved_dirty(false)` on `WEBHID_CMD_SAVE_TO_PRESET` (`0x05`), `WEBHID_CMD_RESET_TO_PRESET` (`0x06`), and `WEBHID_CMD_FACTORY_RESET_SLOT` (`0x0D`, when targeting the active slot), plus Schema B `cmd == 0x02` save.

### Task 2.2 (`P2`) — Emit Consistent HID Notifications on OLED Menu Edits
- **Location:** [`main/ui/ui_menu_ctrl.c:263-395`](../../main/ui/ui_menu_ctrl.c#L263-L395)
- **Root Cause:** OLED menu actions for `MENU_EQ_PRESET`, `MENU_EQ_AB_BYPASS`, `MENU_EQ_PREAMP`, `MENU_TONE_LOUDNESS`, `MENU_TONE_CROSSFEED`, `MENU_TONE_LIMITER`, and `MENU_SYS_OLED_VIEW` pass `notify_hid = false` to `menu_commit_change()`, leaving connected WebHID/Android clients stale when toggled on the DAC.
- **Implementation:**
  1. Pass `notify_hid = true` in `menu_commit_change()` for all DSP, slot, and OLED view mutations.
  2. Also call `webhid_peq_notify_state_changed()` on playback-mode `BTN2_CLICK` (preset cycle) and `BTN2_DOUBLE_CLICK` (OLED view cycle).

### Task 2.3 (`P3`) — Fix Negative Half-dB Truncation in `step_tone_db_x10()`
- **Location:** [`main/ui/ui_menu_ctrl.c:36-41`](../../main/ui/ui_menu_ctrl.c#L36-L41)
- **Root Cause:** `((cur / 10) * 10) + 10` truncates `-5 / 10` to `0` in C, jumping `-0.5 dB` directly to `+1.0 dB` and skipping `0.0 dB`.
- **Implementation:**
  1. Floor negative values to the lower `1.0 dB` grid before adding `+10` (e.g., `int floored = (cur >= 0) ? ((cur / 10) * 10) : (((cur - 9) / 10) * 10); int next = floored + 10;`).

### WP-H2 Acceptance Criteria
- [x] Editing via WebHID/Android sets OLED `Save to DAC *`; saving via `0x05` (and `0x06`, active-slot `0x0D`, Schema B `0x02` save) clears `*` in `usb_hid.c`.
- [x] Toggling any OLED menu DSP/view/slot item (and playback `BTN2_CLICK` / `BTN2_DOUBLE_CLICK` / `BTN1_LONG_PRESS` in `ui_menu_ctrl.c`) emits `0xFD` to connected HID clients.
- [x] `step_tone_db_x10(-5)` steps to `0` (`0.0 dB`), and `step_tone_db_x10(60)` wraps to `-60` (`-6.0 dB`).
- [x] ESP-IDF v6.1 Debug Suite CI (`debug-suite.yml`) builds cleanly *(`debug-suite.yml` run `51294314354` green on `ce3ba34` — ESP32-S3 ESP-IDF v6.1 firmware passed in `2m26s`; also verified locally via `clang -Wall -Wextra -Werror`, Gate 2 static audit, and C host boundary test)*.

---

## WP-H3: WebHID & Android Backup/Restore & Race Hardening

### Task 3.1 (`P1`) — Fix 8-Slot Backup Restore `activeSlotIdx` Order & Power Config (`0x0C`)
- **Locations:**
  - [`tools/android_companion/app/src/main/java/com/ascendance/dac/ui/PresetLibraryController.kt:360-394`](../../tools/android_companion/app/src/main/java/com/ascendance/dac/ui/PresetLibraryController.kt#L360-L394)
  - [`tools/webhid_tuner/src/hooks/usePresetTransfer.js:184-212`](../../tools/webhid_tuner/src/hooks/usePresetTransfer.js#L184-L212)
- **Root Cause:**
  1. Both clients send `SaveToPreset (0x05)` *before* `SelectProfile(parsed.activeSlotIdx)`, so `nvs_meta_v3.active_slot` in flash persists the last restored slot instead of `parsed.activeSlotIdx`.
  2. Offline restore loads `parsed.slots[0]` instead of matching `parsed.activeSlotIdx`.
  3. Neither client sends `0x0C SET_POWER_CFG` (`autoMuteSec`, `oledDimSec`) from `parsed.global.dynamics` during restore.
- **Implementation:**
  1. When `parsed.global.dynamics` is present and connected, send `buildSetPowerConfig` / `encodePowerConfig` (`autoMuteSec`, `oledDimSec`).
  2. Switch to `parsed.activeSlotIdx` (with short settle delay) *before* sending the final `SaveToPreset (0x05)`, then sync state.
  3. On offline restore, select the slot matching `parsed.activeSlotIdx` (fallback to `parsed.slots[0]`).

### Task 3.2 (`P2`) — Fix Android `pushLocalPresetToSlot()` Un-awaited Coroutine Race
- **Locations:**
  - [`tools/android_companion/app/src/main/java/com/ascendance/dac/ui/PresetLibraryController.kt:241-256`](../../tools/android_companion/app/src/main/java/com/ascendance/dac/ui/PresetLibraryController.kt#L241-L256)
  - [`tools/android_companion/app/src/main/java/com/ascendance/dac/ui/HidSyncController.kt:114-144`](../../tools/android_companion/app/src/main/java/com/ascendance/dac/ui/HidSyncController.kt#L114-L144)
- **Root Cause:** `pushLocalPresetToSlot()` calls `applyLocalPreset(preset, alsoSaveToNvs = false)` → `pushCurrentStateToHardware(false)`, which spawns a detached `scope.launch { sendStatePackets(state) }`. Waiting a fixed `delay(60)` can race `renameActiveSlot()` and `buildSaveToPreset()` ahead of the band/DSP packets.
- **Implementation:**
  1. Execute `sendStatePackets()` directly within the `pushLocalPresetToSlot()` coroutine before `renameActiveSlot()` and `buildSaveToPreset()`.

### Task 3.3 (`P2`) — Guard Partial Tone Payload in WebHID `encodeSetDspPro()`
- **Location:** [`tools/webhid_tuner/src/hid/encoders.js:188-213`](../../tools/webhid_tuner/src/hid/encoders.js#L188-L213)
- **Root Cause:** `hasTone` is set when *either* `toneBassDb` or `toneTrebleDb` is defined, causing firmware (`usb_hid.c:278-287`) to overwrite *both* axes (the omitted axis defaults to `0.0 dB`).
- **Implementation:**
  1. Require `cfg.toneBassDb !== undefined && cfg.toneTrebleDb !== undefined` to set flag bit `0x80` (matching the paired wire payload).

### WP-H3 Acceptance Criteria
- [x] Restoring `docs/protocol/backup_v1_sample.json` selects `activeSlotIdx = 1` before final `0x05` Save and sends `0x0C` (`autoMuteSec = 15`, `oledDimSec = 90`), and offline restore selects the slot matching `parsed.activeSlotIdx`.
- [x] Android `pushLocalPresetToSlot()` completes all `sendStatePackets()` calls before `renameActiveSlot()` and `buildSaveToPreset()`.
- [x] `encodeSetDspPro({ toneBassDb: 2.0 })` without `toneTrebleDb` leaves bit `0x80` clear; passing both sets bit `0x80`.
- [x] WebHID (`22/22` Vitest + `npm run build` + inline `<script>` syntax check) and Android (`25/25` JUnit `testDebugUnitTest` + `lintDebug`) passed locally; `Build ASCENDANCE Debug Suite` CI run `51294314354` passed green on `ce3ba34` (WebHID `9s`, Android `1m48s`, ESP-IDF v6.1 Firmware `2m26s`).

---

## Post-`ce3ba34` Review Follow-Up (Fixes #1–#8)

Post-merge code review of commit `ce3ba34` (`WP-H1`..`WP-H3`) identified 8 follow-up hardening items (`3` High, `4` Medium, `1` Test/Doc). All 8 fixes are implemented and verified locally in the working tree; full ESP-IDF v6.1 firmware (`idf.py`) and Android APK (`assembleDebug` / `assembleRelease`) CI builds remain deferred to GitHub Actions on push.

### Follow-Up Overview

| Fix | Severity | Subsystem | Modified / Added Files | Status |
| :--- | :--- | :--- | :--- | :--- |
| **#1** | **High** | WebHID & Android `0xFD` Sync | `useAscendanceDevice.js`, `HidStateReducer.kt`, `HidSyncController.kt` | `[x] Verified locally (CI pending push)` |
| **#2** | **High** | Firmware OLED ↔ HID Reports | `main/ui/ui_menu_ctrl.c` | `[x] Verified locally (CI pending push)` |
| **#3** | **High** | Firmware Debug Log Stack Frame | `main/hal/debug_suite_log.c` | `[x] Verified locally (CI pending push)` |
| **#4** | **Medium** | Backup `dynamics` & Slot Validation | `backupSchema.js`, `usePresetTransfer.js`, `DspModels.kt`, `BackupCodec.kt`, `PresetLibraryController.kt` | `[x] Verified locally (CI pending push)` |
| **#5** | **Medium** | WebHID Post-`0x05` Settle Delay | `tools/webhid_tuner/src/hooks/usePresetTransfer.js` | `[x] Verified locally (CI pending push)` |
| **#6** | **Medium** | Android Restore Cancellation & Clean State | `tools/android_companion/.../PresetLibraryController.kt` | `[x] Verified locally (CI pending push)` |
| **#7** | **Medium** | Firmware Auto-Preamp Optimization | `main/dsp/dsp_curve_preamp.c` | `[x] Verified locally (CI pending push)` |
| **#8** | **Tests/Doc** | Android Test Coverage & Remediation Doc | `HidSyncControllerTest.kt` *(new)*, `PresetLibraryControllerTest.kt`, `webhidTuner.test.js`, `code_review_remediation_v0.6.0.md` | `[x] Verified locally (CI pending push)` |

### Implemented Fixes (#1–#8)

1. **Fix #1 (High) — Preset-switch `0xFD` client resync:**
   - **Root Cause:** Hardware preset switches emit `0xFD` (`ExtendedStateReport`), which carries `slotIdx`, `slotName`, `dynamics`, `harmonics`, and `dspPro`, but omits per-slot `bands`, `preampDb`, and `linkedStereo`, leaving client UI state stale after on-DAC slot changes.
   - **Fix (`tools/webhid_tuner/src/hooks/useAscendanceDevice.js`, `tools/android_companion/.../ui/HidStateReducer.kt`, `HidSyncController.kt`):** WebHID tracks synchronous `activeSlotIdxRef`, `backupBusyRef`, `resyncInFlightRef`, and `resyncPendingRef` with pure `classifyExtStateResync()` so incoming `0xFD` slot transitions (outside `backupBusy` and initial `0x01` profile syncs) invoke `fetchAllSlotState()` and coalesce a follow-up sync if another switch arrives mid-flight. Android bounds-guards `activeSlot` in `HidStateReducer.kt` and triggers `syncFromHardware()` from `HidSyncController.handleIncomingMessage()` on valid `ExtendedStateReport` slot changes with `CoroutineStart.LAZY` `syncJob` tracking, `pendingResync` coalescing, `suppressOfflineDraftTracking` gating, and disconnect cancellation.
2. **Fix #2 (High) — OLED `AB_BYPASS`, `PREAMP`, and `CROSSFEED` HID notifications:**
   - **Root Cause:** `MENU_EQ_AB_BYPASS`, `MENU_EQ_PREAMP`, and `MENU_TONE_CROSSFEED` emitted only `0xFD`, which does not carry `ab_bypass`/`preamp_gain_db` (`0x01` profile report) or `mixer` (`0x13` / `0xFE`); TinyUSB HID instance 0 also has a single 64-byte IN report slot.
   - **Fix (`main/ui/ui_menu_ctrl.c`):** Pass `notify_hid = false` to `menu_commit_change()` and emit `webhid_peq_send_band_report(0)` for `MENU_EQ_AB_BYPASS` and `MENU_EQ_PREAMP`, and `webhid_peq_send_band_report(WEBHID_REPORT_SUB_MATRIX)` (`0xFE`) for `MENU_TONE_CROSSFEED`.
3. **Fix #3 (High) — Reduce stack pressure in `debug_log_vprintf_hook()`:**
   - **Root Cause:** Allocating `char fmt_buf[320]` directly in `debug_log_vprintf_hook()` inflated stack usage on ISR and Core 1 `audio_dsp_task` callers that return early without pushing to `s_log_ring`.
   - **Fix (`main/hal/debug_suite_log.c`):** Isolated `fmt_buf[320]`, `vsnprintf()`, and the `s_log_lock` ring push into `__attribute__((noinline)) debug_log_push_formatted()`, leaving `debug_log_vprintf_hook()` lean for `s_orig_vprintf` and ISR/Core-1 early returns.
4. **Fix #4 (Medium) — JSON backup validation for `dynamics` (`0x0C`) and slot indices:**
   - **Root Cause:** Backup parsing/restoration lacked strict clamping for `dynamics` (`0x0B`/`0x0C` fields), allowed fractional or coerced empty-string/boolean slot indices in WebHID, and accepted non-plain-object `global` sections (`dynamics`, `harmonics`, `dspPro`).
   - **Fix (`tools/webhid_tuner/src/io/backupSchema.js`, `usePresetTransfer.js`, `tools/android_companion/.../model/DspModels.kt`, `dsp/BackupCodec.kt`, `ui/PresetLibraryController.kt`):** Added `isPlainObject()`, `toSafeInt()` (`Math.trunc`), `toSafeFloat()`, and `sanitizeDynamicsConfig()` in WebHID and normalized `activeSlotIdx`/`slotIdx`/`dynamics` in `restoreParsedBackup()`; added `DynamicsConfig.clamped()` on Android and applied it in `BackupCodec` (`encodeFullBackup`/`decodeFullBackup`) and `PresetLibraryController.restoreFullBackupSuspend()`.
5. **Fix #5 (Medium) — WebHID post-`0x05` settle delay:**
   - **Root Cause:** Connected backup restore called `fetchAllSlotState()` immediately after `encodeSaveToPreset()` (`0x05`) without waiting for NVS commit completion.
   - **Fix (`tools/webhid_tuner/src/hooks/usePresetTransfer.js`):** Added `await delayFn(40)` strictly between `encodeSaveToPreset()` and `fetchAllSlotState()` (matching per-slot delays and Android's `delay(40)`).
6. **Fix #6 (Medium) — Android `restoreFullBackupSuspend()` cancellation & clean state:**
   - **Root Cause:** `catch (t: Throwable)` swallowed coroutine `CancellationException` into `statusBanner`, and the connected restore branch skipped `onMarkClean(true)`.
   - **Fix (`tools/android_companion/.../ui/PresetLibraryController.kt`):** Added `catch (e: CancellationException) { throw e }` ahead of `catch (t: Throwable)`, cleared `pendingOfflineDraft`/`hasUnsavedChanges` in the connected branch, and invoked `onMarkClean(true)` across both connected and offline restore paths.
7. **Fix #7 (Medium) — Optimize `compute_auto_preamp_db()`:**
   - **Root Cause:** `compute_auto_preamp_db()` evaluated identical L/R channels twice when linked and invoked `tan(0.5 * w)`, `cos(2.0 * w)`, and `sin(2.0 * w)` inside the per-biquad inner loop.
   - **Fix (`main/dsp/dsp_curve_preamp.c`):** Detected `linked_equal` (`bq_r == bq_l` or `memcmp == 0`) to skip redundant channel R magnitude and active-band sweeps (preserving `max(mag_l, 1.0)` semantics when `bq_r == NULL || nb_r <= 0`), and computed `cw`, `sw`, `c2w`, `s2w`, and numerically stable `tan_half_w` once per frequency point in `eval_total_mag_sq_at_w()` and `peq_dsp_eval_curve_db()`.
8. **Fix #8 (Tests & Doc) — Android test coverage & remediation doc:**
   - **Fix (`tools/android_companion/app/src/test/java/com/ascendance/dac/HidSyncControllerTest.kt`, `PresetLibraryControllerTest.kt`, `tools/webhid_tuner/tests/webhidTuner.test.js`):** Added `HidSyncControllerTest.kt` (`5` tests covering `pushCurrentStateToHardware(commitToNvs = false/true)`, `0xFD` slot-change resync/coalescing, and USB disconnect cancellation), added `0x09`/`0x0B`/`0x0E`/`0x0F`-before-`0x04`/`0x05` ordering, `onMarkClean(true)`, `CancellationException`, and `DynamicsConfig.clamped()` assertions in `PresetLibraryControllerTest.kt`, added WebHID tests for `classifyExtStateResync()`, `sanitizeDynamicsConfig()`, `parseFullBackupJson()`, and post-`0x05` delay ordering, and updated this document.

### Local Verification Results (Post-`ce3ba34`)

- **WebHID (`tools/webhid_tuner/`):**
  - `node --stack-size=8192 ./node_modules/vitest/vitest.mjs run --pool=forks --no-file-parallelism`: **25/25 passed** (`tests/webhidTuner.test.js`, `0` failed, `0` skipped).
  - `npm run build`: **PASS** (`dist/index.html`, `258.2 KB`; gitignored and untracked).
  - Inline `<script>` syntax verification (`257,386` bytes): **PASS** via `new Function(...)` and `node --check`.
- **Android Companion (`tools/android_companion/`, Gradle 8.11.1, `ANDROID_HOME=/root/android-sdk`):**
  - `gradle testDebugUnitTest lintDebug --console=plain`: **PASS** (`BUILD SUCCESSFUL in 57s`).
  - Unit tests: **32/32 passed** (`BiquadMathTest` 2, `EqualizerApoCodecTest` 2, `HidSyncControllerTest` 5, `PeqPacketCodecTest` 18, `PresetLibraryControllerTest` 5; `0` failures, `0` errors, `0` skipped).
  - `lintDebug`: **PASS** (**0 errors**, 23 pre-existing warnings).
- **Firmware C (`main/`, host `clang` 21.1.8 `aarch64-unknown-linux-android24`):**
  - Isolated `-Wall -Wextra -Werror` compiles: **PASS** (0 warnings/errors) for `main/ui/ui_menu_ctrl.c`, `main/hal/debug_suite_log.c` (`-DCONFIG_ASCENDANCE_DEBUG_SUITE=1`), and `main/dsp/dsp_curve_preamp.c` (with `main/dsp/dsp_biquad.c`).
  - Stack frame check (`clang -O2 -Wframe-larger-than=256 -DCONFIG_ASCENDANCE_DEBUG_SUITE=1`): **PASS** — `debug_log_vprintf_hook()` frame `<= 256 B` (0 warnings); only `__attribute__((noinline)) debug_log_push_formatted()` (`384 B`, containing `fmt_buf[320]`) exceeds `256 B`.
  - Host behavioral harnesses (`ui_menu_ctrl.c`, `debug_suite_log.c`): **PASS** (`ALL ASSERTIONS PASSED`).
  - Host 10-case differential test on `compute_auto_preamp_db()` vs. unoptimized dual-channel reference: **PASS** (`max |diff| = 0.000e+00 dB < 1e-6 dB`).
- **Deferred CI Builds:** Full ESP-IDF v6.1 firmware compilation (`idf.py`) and full Android APK builds (`assembleDebug` / `assembleRelease`) were intentionally deferred to GitHub Actions CI on push.
