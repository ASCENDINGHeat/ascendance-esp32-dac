---
name: ascendance-verify-build
description: >-
  Use this skill to run local and CI build/test verification across ESP32-S3
  firmware, the React WebHID single-file bundle, and the Android Companion app,
  or to monitor GitHub Actions and create release tags cleanly.
---

# ASCENDANCE Build & Verification Workflow

Execute only the verification steps matching the subsystems touched. Ensure Android environment rules (`PATH`, `HOME`, `GIT_CONFIG_NOSYSTEM=1`) and `noexec` storage constraints are respected when running locally.

## 1. WebHID React App (`tools/webhid_tuner/`)

- **On desktop Linux/macOS/CI:**
  ```bash
  cd tools/webhid_tuner
  npm ci
  npm test
  npm run build
  ```
- **On Android Termux (AntiGem environment):**
  ```bash
  cd tools/webhid_tuner
  (ulimit -s 16384 2>/dev/null || true) && node ./node_modules/vitest/vitest.mjs run --pool=forks --no-file-parallelism
  npm run build
  ```
- **Validate Built Output:**
  Confirm `dist/index.html` parses cleanly as JavaScript (`new Function(m[1])` on the `<script>` tag), and verify `tools/webhid_tuner/dist/` and `node_modules/` remain untracked via `git status -s`.

## 2. Android Companion (`tools/android_companion/`)

- **On CI / systems with JDK 17 + Gradle 8.11.1:**
  ```bash
  cd tools/android_companion
  gradle testDebugUnitTest lintDebug assembleDebug
  ```
- **Without local JDK/Gradle:** Verify balanced Kotlin/XML delimiters locally and rely on GitHub Actions workflow `.github/workflows/android.yml` after pushing.

## 3. ESP32-S3 Firmware (`main/`)

- **With ESP-IDF v6.1 installed:**
  ```bash
  idf.py set-target esp32s3
  idf.py build
  ```
- **Audit C Changes Locally First:** Check no packed-struct member address-taking (`-Waddress-of-packed-member`), no `IRAM_ATTR`/`DRAM_ATTR` on `.h` declarations (ESP-IDF `__COUNTER__` section conflict), TinyUSB callbacks reachable from a referenced `main` TU, no writes to forbidden GPIOs `33..37`, and OLED UI lines remain `<= 20` chars.
- **CI Workflows:** Pushing to `dev` (or any non-`main` branch) triggers `.github/workflows/debug-suite.yml`; pushing to `main` triggers path-filtered `firmware.yml`, `webhid.yml`, and `android.yml`. Append `[skip ci]` to docs-only commits.

## 4. Monitoring CI & Tagging Releases

- Check CI trigger status via `gh run list --limit 3` (do not run `gh run watch` or block waiting for completion).
- **Only** create/push a `vX.Y.Z` annotated release tag when the user explicitly requests a release tag (triggering `.github/workflows/release.yml` to compile firmware, signed APK, and `dist/index.html`).
