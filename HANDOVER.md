# Project ASCENDANCE — Engineering Handover (`v0.5.2` → `v0.5.3`)

> **Status:** **Completed (`WP-1`..`WP-5` implemented & verified)**  
> **Baseline Commit:** `e3cd0b7` (tag `v0.5.2`) → **Target Release:** `v0.5.3`  
> **Detailed Task Spec:** [`docs/reference/code_review_remediation_v0.5.3.md`](docs/reference/code_review_remediation_v0.5.3.md)

---

## 1. Completed Work Packages (`WP-1`..`WP-5`)

1. **`WP-1` — Cross-Layer Protocol & DSP Parity (`060f2c0`):**
   - Restored true `Off` bypass when `MIXER_MODE_CROSSFEED` (`7`) is paired with `crossfeed_level == 0` in [`main/dsp/dsp_mixer_fir.c`](main/dsp/dsp_mixer_fir.c), and reset `mixer.mode` to `0` (`STEREO`) when Crossfeed `Off` is selected in [`MatrixCard.jsx`](tools/webhid_tuner/src/components/MatrixCard.jsx) and [`ToneMatrixCrossfeedCard.kt`](tools/android_companion/app/src/main/java/com/ascendance/dac/ui/screens/tone/ToneMatrixCrossfeedCard.kt).
   - Fixed Android [`PeqPacketCodec.kt`](tools/android_companion/app/src/main/java/com/ascendance/dac/usb/PeqPacketCodec.kt) crossfeed clamping from `0..2` to `0..3` so level `3` (`J. Meier 650 Hz / -9.5 dB`) survives hardware sync.
   - Unified `autoPreampEnabled` across `CMD_SET_DYNAMICS` (`0x0B` bit 2) and `CMD_SET_DSP_PRO` (`0x0F` bit 4) in firmware, WebHID, and Android Companion.
2. **`WP-2` — ESP32-S3 Firmware Stack Safety, Concurrency, UI & Zero-Pop Muting (`133c138`):**
   - Offloaded multi-KB NVS blobs (`peq_fir_nvs_t` `2,072 B`, `peq_slot_nvs_v3_t` `568 B`) in [`main/dsp/dsp_nvs.c`](main/dsp/dsp_nvs.c) into Core 0 `static` BSS guarded by `s_nvs_io_mutex`, sanitized all 10 bands on boot, and raised `tusb_cfg.task.size` to `6,144 B` in [`main/usb/usb_uac.c`](main/usb/usb_uac.c).
   - Eliminated unlocked `s_fir_upload_l/r` reads via `s_peq_lock` snapshot staging, validated sequential FIR chunk offsets, persisted `nvs_meta_v3` on FIR clear, added 15 ms linear crossfading for live `mixer` and `fir_enabled` transitions, and bypassed FIR during `A/B Bypass` (`0x08`).
   - Computed boot-time `compute_auto_preamp_db()` in `peq_dsp_init()`, smoothed rapid `< 15 ms` crossfades without resetting `double`-precision sub-bass states, cleared lookahead limiter delay buffers on `false -> true` enable, and enforced unconditional `isfinite()` checks on band & HID updates.
   - Retained PCNT quadrature sub-detent remainders (`s_enc_rem %= 4`) in [`main/hal/hal_controls.c`](main/hal/hal_controls.c), serialized multi-task SSD1306 I2C calls under `s_i2c_mutex`, fixed OLED `EQ Adjust` `[EXIT]` toolbar clipping and playback header overlap, replaced `"Saved to NVS"` with `"Saved to DAC"`, and implemented an atomic `audio_mute_reason_t` bitmask + `>= 15 ms` hold before `i2s_channel_disable()` in [`main/audio/audio_i2s.c`](main/audio/audio_i2s.c).
3. **`WP-3` — WebHID Tuner Transport, Parsers & PWA (`ca868d7`):**
   - Serialized WebHID `sendReport` writes via a FIFO Promise queue, added `navigator.hid` `disconnect` handling, cancelled active band throttles on curve/channel transitions, fixed React updater purity, hardened `0x13`/`0xFD` bounds, added `WAVE_FORMAT_EXTENSIBLE` float32 + 8-bit/signed 24-bit PCM + comment-stripped `.txt` FIR parsing, hardened `NaN` & blur-revert inputs, and switched `public/sw.js` to network-first HTML navigation with version-stamped cache names.
4. **`WP-4` — Android Companion Transport, Offline Push, SAF & Compose (`31bf007`):**
   - Replaced unordered `scope.launch` fallback in [`AscendanceUsbTransport.kt`](tools/android_companion/app/src/main/java/com/ascendance/dac/usb/AscendanceUsbTransport.kt) with a 256-slot FIFO `DROP_OLDEST` `Channel`, `@Volatile` handles, disconnect queue draining, and `scope.cancel()` on `release()`.
   - Added `0x0F`, `0x0C`, and `0x08` packets to `DacViewModel.pushCurrentStateToHardware()`, added `dspProThrottleJob` and stale-throttle cancellation, detected WAV FIR files by `RIFF`/`WAVE` header magic for opaque SAF `content://` URIs with `OpenableColumns.DISPLAY_NAME` resolution, added `isFinite()` guards, code-point-safe 16-byte UTF-8 slot truncation, right-channel `HidStateReducer` clamping, and focus-safe `MatrixCoeffField` editing.
5. **`WP-5` — Versioning, CI Workflows & Documentation Sync:**
   - Bumped WebHID (`0.5.3`) and Android Companion (`versionCode = 6`, `versionName = "0.5.3"`), backfilled `[v0.5.1]`/`[v0.5.2]` and added `[v0.5.3]` in [`CHANGELOG.md`](CHANGELOG.md), tightened `.github/workflows/{build,android,release}.yml`, and synced all architecture documentation in [`README.md`](README.md) and `docs/`.

---

## 2. Resolved Design Decisions

1. **`auto_preamp_enabled` (`0x0B` vs `0x0F`):** Firmware continues accepting `auto_preamp_enabled` on both `CMD_SET_DYNAMICS` (`0x0B` bit 2) and `CMD_SET_DSP_PRO` (`0x0F` bit 4) for backward compatibility, while WebHID and Android mirror the boolean across `dynamics` and `dspPro` state slices.
2. **Live FIR & Mixer Switching:** Live `fir_enabled` (wet/dry) and `mixer` transitions route through a 15 ms linear crossfade on Core 1 in addition to `s_peq_lock` snapshot staging (Invariant 5).
3. **`A/B Bypass` Scope for FIR:** `A/B Bypass` (`0x08`) also bypasses FIR convolution over the 15 ms crossfade so A/B compares full DSP against a true flat reference.
4. **Release Tagging:** `WP-1`..`WP-5` are committed as 5 distinct commits on `main` and verified via local tests + GitHub Actions CI (`build.yml` & `android.yml`); `v0.5.3` git tag creation is deferred until explicitly requested.
