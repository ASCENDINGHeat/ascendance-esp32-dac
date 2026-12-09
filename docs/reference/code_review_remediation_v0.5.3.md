# Engineering Task Specification — `v0.5.2` Code Review Remediation (`v0.5.3` Target)

> **Baseline:** `v0.5.2` (`e3cd0b7`)  
> **Handover Companion:** [`../../HANDOVER.md`](../../HANDOVER.md)  
> **Governing Contracts:** [`../../AGENTS.md`](../../AGENTS.md), [`agentic_ai_reference.md`](agentic_ai_reference.md), [`../protocol/hid_vectors.json`](../protocol/hid_vectors.json)

This specification translates all verified findings from the `v0.5.2` cross-layer code review into five self-contained work packages (`WP-1`..`WP-5`) with exact file/line references, root causes, implementation instructions, and acceptance checks.

---

## Work Package Overview

| ID | Scope | Priority | Key Risk Addressed |
| :--- | :--- | :--- | :--- |
| **`WP-1`** | Cross-Layer HID Protocol & State Parity | **P0 (Blocker)** | Broken Crossfeed `Off`, `autoPreampEnabled` revert bug, BS2B level 3 clamp loss |
| **`WP-2`** | ESP32-S3 Firmware Safety, Concurrency & UI | **P0 (Blocker)** | `2 KB` NVS stack hazard on `4 KB` USB task, Core 0/1 FIR race, dropped encoder steps, I2C OLED race & clipped UI |
| **`WP-3`** | WebHID Tuner Reliability, Parsers & UX | **P1 (High)** | USB unplug wedge, concurrent `sendReport` / FIR corruption, WAV/text FIR parser bugs, stale PWA cache |
| **`WP-4`** | Android Companion USB, Offline Push & SAF | **P1 (High)** | Unordered USB packet race, incomplete offline state push, SAF `.wav` import failure, `NaN` crash |
| **`WP-5`** | Versioning, CI Workflows & Documentation Sync | **P2 (Medium)** | Stale `PSRAM LUT` / `3-level Chu Moy` docs, `0.5.0` client versions, missing CI vector triggers |

---

## WP-1: Cross-Layer HID Protocol & State Parity

### Task 1.1 — Fix BS2B Headphone Crossfeed `Off` Transition Across Firmware, WebHID & Android
- **Locations:**
  - `tools/webhid_tuner/src/components/MatrixCard.jsx:92-96`
  - `tools/android_companion/app/src/main/java/com/ascendance/dac/ui/screens/tone/ToneMatrixCrossfeedCard.kt:150-158`
  - `main/dsp/dsp_mixer_fir.c:29-36`
- **Problem:** Selecting Crossfeed levels `1..3` switches `mixer.mode` from `0` (`STEREO`) to `4` (`CROSSFEED`). Selecting `Off` (`crossfeedLevel = 0`) keeps `mixer.mode = 4`, and `compute_mixer_rt()` (`dsp_mixer_fir.c:30`) treats `crossfeed_level == 0` under `MIXER_MODE_CROSSFEED` as `lvl = 1` (`Chu Moy`), so Crossfeed never turns off.
- **Implementation:**
  1. In `MatrixCard.jsx` and `ToneMatrixCrossfeedCard.kt`, compute:
     - If `nextCf > 0 && mixer.mode == 0` → `nextMode = 4` (`CROSSFEED`).
     - If `nextCf == 0 && mixer.mode == 4` → `nextMode = 0` (`STEREO`).
  2. In `main/dsp/dsp_mixer_fir.c:30`, if `cfg->crossfeed_level == 0`, leave `cf_en = false` (passthrough stereo) instead of coercing `0` to `1`.
  3. Update dropdown/enum label `"Headphone Crossfeed (Chu Moy)"` to `"Headphone Crossfeed (BS2B)"` in `MatrixCard.jsx:37` and `DspModels.kt:39`.

### Task 1.2 — Synchronize `autoPreampEnabled` Between `dynamics` (`0x0B`) and `dspPro` (`0x0F`)
- **Locations:**
  - `tools/webhid_tuner/src/hooks/useAscendanceDevice.js:533-555`
  - `tools/android_companion/app/src/main/java/com/ascendance/dac/ui/DacViewModel.kt:534-545, 565-579`
  - `main/usb/usb_hid.c:298, 406`
- **Problem:** Firmware stores one `s_auto_preamp_enabled` boolean modified by both `CMD_SET_DYNAMICS` (`0x0B`) and `CMD_SET_DSP_PRO` (`0x0F`). Both client apps update only `dynamics.autoPreampEnabled` when toggling Auto-Preamp, so any subsequent `0x0F` packet sends stale `dspPro.autoPreampEnabled` and reverts the setting on the DAC.
- **Implementation:**
  1. In `useAscendanceDevice.js`: inside `handleChangeDynamics(nextDyn)`, also call `setDspPro(prev => ({ ...prev, autoPreampEnabled: Boolean(nextDyn.autoPreampEnabled) }))`; inside `handleChangeDspPro(nextPro)`, also sync `dynamics.autoPreampEnabled`.
  2. In `DacViewModel.kt`: mirror `config.autoPreampEnabled` into `dspPro` inside `updateDynamics()` and into `dynamics` inside `updateDspPro()`, and ensure `HidStateReducer.kt` keeps both fields identical on `ExtendedStateReport`.

### Task 1.3 — Fix Android `BandProfileReport` BS2B Level 3 Clamp
- **Location:** `tools/android_companion/app/src/main/java/com/ascendance/dac/usb/PeqPacketCodec.kt:371`
- **Problem:** `mixerCrossfeedLevel = mixerCrossfeedLevel.coerceIn(0, 2)` drops level `3` (`J. Meier 650 Hz / -9.5 dB`) during hardware sync.
- **Implementation:** Change `.coerceIn(0, 2)` to `.coerceIn(0, 3)` and add a unit test in `PeqPacketCodecTest.kt` verifying `mixerCrossfeedLevel = 3` round-trips through `0x01` `BandProfileReport`.

### WP-1 Acceptance Criteria
- [x] Selecting Crossfeed `1..3` then `Off` restores `identity = true` (`cf_en = false`, `mode = 0`) across WebHID, Android, and firmware.
- [x] Toggling Auto-Preamp `On` (`0x0B`) followed by changing Output Trim or Dynamic Bass (`0x0F`) preserves `autoPreampEnabled = true` in both clients and firmware.
- [x] `BandProfileReport` preserves `crossfeedLevel = 3` in `PeqPacketCodecTest.kt`.

---

## WP-2: ESP32-S3 Firmware Safety, Concurrency, DSP & UI

### Task 2.1 — Eliminate Multi-Kilobyte NVS Stack Buffers & Raise `tusb_task` Stack
- **Locations:** `main/dsp/dsp_nvs.c:69-111, 157-193, 302-454`, `main/usb/usb_uac.c:645`
- **Problem:** `save_fir_nvs_internal()` allocates two `peq_fir_nvs_t` structs (`2 × 1,036 B = 2,072 B`) on the caller stack (`tusb_task`, `4,096 B` at `usb_uac.c:645`) prior to `nvs_set_blob()` / flash I/O. `save_slot_nvs_internal()` similarly allocates `~952 B` on stack, and `dsp_nvs.c:106` logs `s_slots[slot_id].left.name` outside `s_peq_lock`.
- **Implementation:**
  1. Introduce a Core 0 `static SemaphoreHandle_t s_nvs_io_mutex` and `static` BSS scratch structs (`s_nvs_fir_buf`, `s_nvs_fir_existing`, `s_nvs_slot_buf`, `s_nvs_slot_existing`) in `dsp_nvs.c` (matching the pattern used for `s_stage_mutex` in `dsp_core.c:9-13`).
  2. Log `v3.left.name` instead of unlocked `s_slots[slot_id].left.name` at `dsp_nvs.c:106`.
  3. Increase `tusb_cfg.task.size` from `4096` to `6144` in `main/usb/usb_uac.c:645`.

### Task 2.2 — Fix Cross-Core `s_fir_upload_l/r` Data Race & Persist `nvs_meta_v3` on FIR Clear
- **Locations:** `main/dsp/dsp_core.c:1327-1346`, `main/dsp/dsp_mixer_fir.c:114-148, 212-279`, `main/usb/usb_hid.c:380-388`
- **Problem:**
  1. `consume_pending_updates_core1()` releases `s_peq_lock` before calling `rebuild_fir_rt_locked()`, which `memcpy`s `s_fir_upload_l/r` without synchronization against Core 0 uploads.
  2. Clearing FIR (`total_taps == 0`, `commit_nvs == true`) sets `s_fir_enabled = false` in RAM (`dsp_mixer_fir.c:223`) without calling `save_meta_nvs_internal()`.
  3. `usb_hid.c:380` coerces `pkt->filter_type > 12` to `count = 0` instead of rejecting malformed packets, and `peq_dsp_upload_fir_chunk()` does not validate sequential `offset` / matching `total_taps`.
- **Implementation:**
  1. Snapshot `s_fir_upload_l/r` into `s_fir_coeffs_l/r` while holding `s_peq_lock` (or guard via double-buffered coefficients), then run `dsps_fir_init_f32()` outside the spinlock.
  2. Call `save_meta_nvs_internal()` inside the `total_taps == 0 && commit_nvs` branch (`dsp_mixer_fir.c:228-231`).
  3. Reject `pkt->filter_type > 12` (and `count == 0` when `total_taps > 0`) in `usb_hid.c:380`, and enforce `offset == s_fir_expected_offset` + `total_taps == s_fir_stage_total` in `peq_dsp_upload_fir_chunk()`.

### Task 2.3 — Compute Auto-Preamp on Boot & Smooth Rapid (`< 15 ms`) Crossfades
- **Locations:** `main/dsp/dsp_core.c:450-503, 559-569, 605, 1220-1229, 1266-1270, 1725-1756`, `main/usb/usb_hid.c:191-199, 435-448`, `main/dsp/dsp_nvs.c:56-67`
- **Problem:**
  1. `peq_dsp_init()` loads `s_auto_preamp_enabled` from NVS but never invokes `compute_auto_preamp_db()`, leaving Auto-Preamp at `0.0 dB` after reboot until a parameter changes.
  2. `biquad_stage_target_ch()` (`dsp_core.c:1220`) compares `src->use_double != act->use_double` even when `in_xfade == true`, repeatedly zeroing `dw1/dw2` during fast `< 120 Hz` slider drags.
  3. Enabling `s_limiter_rt_en` mid-stream reads stale samples from `s_la_buf_l/r`.
  4. `peq_dsp_update_user_band_ch()` (`dsp_core.c:605`) skips `isfinite()` checks when `!param->enabled`; Schema B (`usb_hid.c:435`) and `sanitize_profile()` (`dsp_nvs.c:56`) don't clamp band fields; `peq_dsp_select_preset()` (`dsp_core.c:561-568`) overwrites `s_active_preset` before logging the previous slot index.
- **Implementation:**
  1. Call `compute_auto_preamp_db()` in `peq_dsp_init()` when `s_auto_preamp_enabled` is true and set `s_auto_preamp_db`, `init_preamp_l`, and `init_flat_l`.
  2. In `biquad_stage_target_ch()`, compare `src->use_double != (in_xfade ? dst->use_double : act->use_double)`, and defer consuming a new `s_pending_update` while `s_in_crossfade` is in flight (except when `s_pending_reset_states` is true).
  3. Clear `s_la_buf_l/r` and reset `s_la_pos = 0`, `s_la_gain = 1.0f` when `s_limiter_rt_en` transitions `false -> true`.
  4. Enforce unconditional `isfinite()` + range clamping on all band parameters (`type`, `freq_hz`, `gain_db`, `q_factor`) in `peq_dsp_update_user_band_ch()`, Schema B, and `sanitize_profile()`. Save `prev_id = s_active_preset` before overwriting in `peq_dsp_select_preset()`.

### Task 2.4 — Retain Rotary Encoder PCNT Quadrature Remainder
- **Location:** `main/hal/hal_controls.c:20-32, 153, 191, 251-264`
- **Problem:** `controls_read_encoder_delta()` clears `s_pcnt_unit` whenever `count != 0` and divides by 4, discarding `±1..3` edge counts that straddle the 20 ms polling interval.
- **Implementation:**
  1. Keep `static int s_enc_rem = 0;`, add `s_enc_rem += count; pcnt_unit_clear_count(s_pcnt_unit); int delta = s_enc_rem / 4; s_enc_rem %= 4; return delta;`.
  2. Unify double-click threshold (`300 ms`) across lines `153` and `191`, and wait for `controls_task` exit before freeing `s_pcnt_unit`/`s_ctrl_queue` in `controls_deinit()`.

### Task 2.5 — Serialize OLED I2C Access, Fix Layout Clipping/Overlap & Remove `"NVS"` UI Jargon
- **Locations:** `main/ui/ui_ssd1306.c:236-344`, `main/ui/ui_oled.c:184, 343-356, 631-635, 673-718, 775-829`, `main/usb/usb_hid.c:242, 447`
- **Problem:**
  1. `oled_ui_task`, `ctrl_disp`, and `tusb_task` issue concurrent I2C transactions (`ssd1306_send_cmd*`, `oled_flush`, `ssd1306_probe_and_init`) without an I2C bus mutex and mutate `s_is_blanked`/`s_is_dimmed`/`s_usb_suspended` unsafely.
  2. `[EXIT]` at `x = 101` (`ui_oled.c:634`) clips to `"[EXI"` (`101 + 36 > 128`).
  3. Playback `header_left` (`"[USB DAC] 48.0k 24b"`, `114 px`) overlaps `header_right` (`"V:100%"` at `x = 92`).
  4. VU line `"PK:%5.1fdB  RMS:%5.1f"` (`ui_oled.c:184`) is 21 chars (`> 20` char budget at `x = 2`).
  5. `usb_hid.c:242, 447` shows `"Saved to NVS"` on OLED instead of `"Saved to DAC"`.
- **Implementation:**
  1. Add a recursive or dedicated `s_i2c_mutex` in `ui_ssd1306.c` wrapping every `i2c_master_*` call, and route sleep/wake/activity state transitions cleanly under `s_ui_mutex` in `ui_oled.c`.
  2. Set EQ Adjust toolbar X positions to `1` (`[+B]`), `27` (`[-B]`), `53` (`[SAVE]`), `91` (`[EXIT]`, `91 + 36 = 127 < 128`).
  3. Truncate/compact `header_left` so it never exceeds `right_x - 6`, shorten `ui_oled.c:184` to `"PK:%5.1f  RMS:%5.1f"` (19 chars), and replace `"Saved to NVS"` with `"Saved to DAC"` in `usb_hid.c:242, 447`.

### Task 2.6 — Enforce `GPIO 7` Mute Bitmask & `>= 15 ms` Delay in `audio_pipeline_deinit()`
- **Locations:** `main/audio/audio_i2s.c:390-402`, `main/main.c:86-94, 154-163`, `main/audio/audio_arbiter.c:65-97`
- **Problem:** `audio_pipeline_deinit()` calls `i2s_channel_disable()` immediately after `audio_pipeline_set_mute(true)` with `0 ms` delay (violating Invariant 6 `>= 15 ms`), and independent callers (`user`, `usb_suspend`, `reclock`, `arbiter`, `auto_silence`) overwrite a single boolean mute state.
- **Implementation:**
  1. Insert `vTaskDelay(pdMS_TO_TICKS(16));` between `audio_pipeline_set_mute(true)` and `i2s_channel_disable(s_tx_chan)` in `audio_pipeline_deinit()`, and use `pdMS_TO_TICKS(16)` in `main.c:87` and `audio_arbiter.c:66`.
  2. Maintain an atomic mute-reason bitmask (`AUDIO_MUTE_USER`, `AUDIO_MUTE_USB_SUSPEND`, `AUDIO_MUTE_ARBITER`, `AUDIO_MUTE_RECLOCK`, `AUDIO_MUTE_SILENCE`) in `audio_i2s.c` so `GPIO 7` goes HIGH (`unmuted`) only when the bitmask is `0`.

### WP-2 Acceptance Criteria
- [x] Zero `> 256 B` structs allocated on `tusb_task` or `ctrl_disp` stacks during NVS save; `tusb_cfg.task.size == 6144`.
- [x] No unlocked cross-core reads of `s_fir_upload_l/r`; FIR clear persists `fir_enabled = 0` across reboot.
- [x] Booting with `auto_preamp_enabled = true` and a `+9 dB` boost immediately applies `~ -9 dB` headroom attenuation on first audio block.
- [x] Every single EC11 encoder detent registers reliably regardless of rotation speed.
- [x] All OLED strings fit `128×64` without clipping/overlap and contain zero chip/SDK jargon (`"NVS"`).

---

## WP-3: WebHID Tuner Reliability, Parsers & UX (`tools/webhid_tuner/`)

### Task 3.1 — Serialize `sendReport`, Handle USB `disconnect` Events & Harden FIR Chunk Upload
- **Location:** `tools/webhid_tuner/src/hooks/useAscendanceDevice.js:77-95, 165-197, 565-607`
- **Implementation:**
  1. Subscribe to `navigator.hid.addEventListener('disconnect', ...)` in `useEffect` to clear `hidDeviceRef.current`, detach `oninputreport`, and `setConnected(false)`.
  2. Wrap `await curDev.close()` in `try / finally` so `hidDeviceRef.current = null` and `setConnected(false)` always run; guard `if (!device.opened) await device.open()`.
  3. Chain `dev.sendReport(0x00, bytes)` through a single async promise queue (`sendQueueRef`), returning `true`/`false` on success/failure.
  4. In `handleUploadFirFile()` and `handleClearFir()`, verify `hidDeviceRef.current?.opened`, abort immediately on the first failed chunk (preventing a partial `commitNvs = true` commit), and update `dynamics.firEnabled` / tap counts after upload succeeds.

### Task 3.2 — Fix React Updater Purity, `0x13` Packet Bounds, Import Sanitizers & FIR File Parser
- **Locations:**
  - `tools/webhid_tuner/src/hooks/useAscendanceDevice.js:140-156, 421, 431`
  - `tools/webhid_tuner/src/hid/protocol.js:170-171, 283, 289-310`
  - `tools/webhid_tuner/src/io/fileParsers.js:118-123, 157-184`
- **Implementation:**
  1. Move `setRightBands(...)` out of `setLeftBands`'s functional updater in `handleInputReport`.
  2. Require `dataView.byteLength >= 28` for `CMD_SET_MIXER` (`0x13`) in `decodeInputReport()` (`protocol.js:293`), verify `dataView.getUint8(3) === SUB_EXT_STATE` (`0xFD`) at `protocol.js:310`, sanitize decoded/imported `mixer` objects (`customMatrix` 4 finite floats in `[-4, 4]`), and truncate UTF-8 slot names on code-point boundaries (`<= 16` bytes).
  3. Update `parseFirFileBuffer()` (`fileParsers.js:157-184`) to support `WAVE_FORMAT_EXTENSIBLE` (`0xFFFE` with IEEE float SubFormat GUID), filter non-finite float32 samples, handle 8-bit unsigned PCM (`(u8 - 128) / 128`), strip `#` / `//` comment lines in `.txt`/`.csv` FIR files, and guard null elements in `sanitizeImportedBands()`.

### Task 3.3 — Harden Numeric `clamp()` / Blur Editing, Update Header Copy & Bust PWA Cache
- **Locations:**
  - `tools/webhid_tuner/src/dsp/biquad.js:71-74`
  - `tools/webhid_tuner/src/components/BandGrid.jsx:37-53`, `VisualizerCard.jsx:36-48`, `MatrixCard.jsx:114-124`, `HeaderBar.jsx:15`
  - `tools/webhid_tuner/public/sw.js`, `scripts/build-singlefile.mjs`, `tests/webhidTuner.test.js`
- **Implementation:**
  1. Make `clamp(val, min, max)` check `const n = Number(val); if (!Number.isFinite(n)) return min;`, and revert cleared/non-numeric inputs in `BandGrid.jsx` / `VisualizerCard.jsx` to the prior valid value on blur instead of snapping to `-24 dB` / `20 Hz`. Add local draft string state for `MatrixCard.jsx` custom matrix inputs.
  2. Update `HeaderBar.jsx:15` from `"24-Bit Tri-Rate"` to `"24-Bit Dual-Rate"` and `VisualizerCard.jsx:48` tooltip from `"unwrapped"` to `"wrapped"`.
  3. Switch `public/sw.js` to network-first (with cache fallback) for navigation/HTML requests and bump cache version automatically with releases.
  4. Expand `tests/webhidTuner.test.js` to cover all 16 encoders, `0x13`/`0xFE` decode & short-buffer bounds, FIR clear packet, `WAVE_FORMAT_EXTENSIBLE` + commented `.txt` FIR parsing, and `sanitizeImportedBands`.

### WP-3 Acceptance Criteria
- [x] `npm --prefix tools/webhid_tuner test -- --run` passes all new + existing tests.
- [x] `npm --prefix tools/webhid_tuner run build` and `node --check` on extracted inline script succeed cleanly.

---

## WP-4: Android Companion USB Transport, Offline Push, SAF & Compose (`tools/android_companion/`)

### Task 4.1 — Fix `AscendanceUsbTransport` FIFO Packet Ordering & Clean Disconnect/Release
- **Location:** `tools/android_companion/app/src/main/java/com/ascendance/dac/usb/AscendanceUsbTransport.kt:153-240, 270-300`
- **Implementation:**
  1. Replace the `trySend` + unordered `scope.launch { writeChannel.send(packet) }` fallback (`lines 237-239`) with a larger FIFO `Channel<ByteArray>(capacity = 256, onBufferOverflow = BufferOverflow.DROP_OLDEST)` or a single sequential actor/Flow so multi-packet FIR uploads (`22+` packets) never reorder.
  2. Drain `writeChannel` on `disconnect()`, guard `connection`/`claimedInterface` under `@Volatile` / mutex coordination with `readerJob` & `writerJob`, and call `scope.cancel()` in `release()`.

### Task 4.2 — Complete `pushCurrentStateToHardware()` & Fix SAF `.wav` FIR Header Detection
- **Locations:**
  - `tools/android_companion/app/src/main/java/com/ascendance/dac/ui/DacViewModel.kt:173-220, 706-723, 748-775`
  - `tools/android_companion/app/src/main/java/com/ascendance/dac/ui/PresetImportExportUseCase.kt:19-64`
  - `tools/android_companion/app/src/main/java/com/ascendance/dac/MainActivity.kt:146`
- **Implementation:**
  1. Add `buildSetDspPro(state.dspPro, state.dynamics.oledView)`, `buildSetPowerConfig(state.dynamics.autoMuteSec, state.dynamics.oledDimSec)`, and `buildSetAbBypass(state.abBypass)` to `pushCurrentStateToHardware()` before `buildSaveToPreset()`.
  2. Set `hasUnsavedChanges = true` and `pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft` consistently in `applyLocalPreset(alsoSaveToNvs = false)` and `importProfileText()`.
  3. In `PresetImportExportUseCase.parseFirImpulseBytes()`, detect WAV files by `bytes.size >= 44 && RIFF/WAVE magic` regardless of `fileName` extension (fixing SAF `content://` opaque document IDs), support `WAVE_FORMAT_EXTENSIBLE` float32, strip `#`/`//` comments in text FIR files, and break if `sz < 0` (`line 61`). Resolve `OpenableColumns.DISPLAY_NAME` in `MainActivity.kt` for readable logs.

### Task 4.3 — Add `Float.isFinite()` Guards, Throttle Cancellation & Compose UI Fixes
- **Locations:**
  - `DspModels.kt:158-163`, `PeqPacketCodec.kt:138-142, 245`, `BiquadMath.kt:46-51`
  - `DacViewModel.kt:294-336, 430-434, 565-579`
  - `HidStateReducer.kt:55`
  - `ToneMatrixCrossfeedCard.kt:229-237`, `PresetsTab.kt:193`, `ToneFirCard.kt:87`
- **Implementation:**
  1. Guard `!gain.isFinite()` / `!q.isFinite()` / `!preampDb.isFinite()` before `.coerceIn()` and `.roundToInt()`.
  2. Add a 16 ms `dspProThrottleJob` to `DacViewModel.updateDspPro()`, and cancel active `bandThrottleJobs` / `preampThrottleJob` when resetting, removing bands, switching channels, or loading presets.
  3. Clamp `selectedBandIdx` in `HidStateReducer.kt:55` against `(if (nextChannel == PeqChannel.RIGHT) nextRight else nextLeft).lastIndex`.
  4. Fix `MatrixCoeffField` (`ToneMatrixCrossfeedCard.kt:229-237`) so local text draft isn't overwritten with `%.2f` mid-keystroke; truncate UTF-8 slot names on code-point boundaries (`<= 16` bytes) in `PeqPacketCodec.buildRenameSlot()`; fix `"Flatten Bands"` (`PresetsTab.kt:193`) and `44.1k` formatting (`ToneFirCard.kt:87`).

### WP-4 Acceptance Criteria
- [x] `gradle -p tools/android_companion testDebugUnitTest lintDebug` passes with new tests for BS2B level 3, SAF header-based WAV FIR parsing, `NaN` clamping, and UTF-8 slot rename boundaries.

---

## WP-5: Versioning, CI Workflows & Documentation Sync

### Task 5.1 — Align Client Versions, Backfill `CHANGELOG.md` & Tighten CI Workflows
- **Locations:**
  - `tools/webhid_tuner/package.json`, `tools/webhid_tuner/package-lock.json`
  - `tools/android_companion/app/build.gradle.kts`
  - `CHANGELOG.md`
  - `.github/workflows/build.yml`, `.github/workflows/android.yml`, `.github/workflows/release.yml`
- **Implementation:**
  1. Bump WebHID (`package.json` / `package-lock.json`) and Android (`versionName` / `versionCode`) versions in lockstep with the next firmware tag (`v0.5.3`), and add missing `[v0.5.1]` and `[v0.5.2]` sections plus `[v0.5.3]` to `CHANGELOG.md`.
  2. Add `docs/protocol/hid_vectors.json` to `paths:` in `build.yml` and `android.yml`.
  3. Add `lintDebug` and the `node --check` inline-script syntax check on `tools/webhid_tuner/dist/index.html` to `release.yml`.

### Task 5.2 — Purge Stale Architecture Claims Across `README.md` & `docs/`
- **Locations & Corrections:**
  1. [`README.md:20`](../../README.md) — Replace `"Global PSRAM-backed (4096-pt LUTs + 2× polyphase half-band oversampling)"` with `"Pure-FPU 1× Bass Enhancer + 2× polyphase half-band oversampled Aphex-style Tube/Tape/Air Harmonic Exciter (zero PSRAM traffic)"`.
  2. [`docs/README.md:38,42,67,69,70`](../README.md) — Update release baseline references from `v0.5.0` to `v0.5.3`.
  3. [`docs/firmware/current_firmware_implementation.md:32-33,317,349`](../firmware/current_firmware_implementation.md) — Update ASCII diagram (`Pure-FPU Bass & 2x Exciter`, `4-Level BS2B`), section header (`4-Level BS2B`), and version footer.
  4. [`docs/firmware/software.md:38,89,184,255-281,375,388`](../firmware/software.md) — Remove PSRAM-LUT claims in diagram & Invariant 3, update repository tree (`tools/webhid_tuner/src/`), sync 18-item OLED menu & 4-level BS2B descriptions, and update `ctrl_disp` (`6,144 B`) & `tusb_task` (`6,144 B`) stack table.
  5. [`docs/guides/usb_dac_guide.md:203-236,420,442`](../guides/usb_dac_guide.md) — Add `WEBHID_CMD_SET_DSP_PRO = 0x0F` to `webhid_cmd_t`, replace `4096-point PSRAM LUTs` with pure-FPU waveshapers, update BS2B to 4 levels, and update `EP_OUT_SW_BUF_SZ=4704`.
  6. [`docs/reference/agentic_ai_reference.md:141`](agentic_ai_reference.md) & [`docs/software_functions/README.md:36,44,49,62,82`](../software_functions/README.md) — Remove obsolete `PSRAM LUTs` / `MALLOC_CAP_SPIRAM LUTs` references.
  7. [`docs/software_functions/04_usb_audio_webhid.md:31`](../software_functions/04_usb_audio_webhid.md) & [`docs/reference/architecture.md:13,24,37,52`](architecture.md) — Update `PSRAM Ringbuffer` to internal-SRAM `DRAM_ATTR` SPSC ring buffer and `48 kHz / 16-bit` to `44.1 / 48.0 kHz 24-bit`.

### WP-5 Acceptance Criteria
- [x] `rg -i "PSRAM.?LUT|4096-pt LUT|4096-point.*LUT|3-level.*(Chu Moy|crossfeed)" README.md docs/` returns zero stale matches in active architecture docs.
- [x] Firmware tag, `CHANGELOG.md`, `tools/webhid_tuner/package.json`, and `tools/android_companion/app/build.gradle.kts` share matching version metadata.
