# USB DAC Implementation Guide & Agentic AI Reference

This guide provides the complete technical specifications, software architecture, and step-by-step implementation instructions for converting the **YD-ESP32-S3 (N16R8)** into a driverless, high-resolution **USB Audio Class (UAC) DAC** outputting to the **GY-PCM5102A** and **TDA1308**.

> **Note for Agentic AI / AI Assistants:**  
> This document contains structured architectural patterns, function prototypes, descriptor tables, and an actionable implementation checklist designed for automated code generation and refactoring.

---

## 1. System Overview & Dual-Port Topology

The YD-ESP32-S3 board features a distinctive advantage for USB audio development: **Two independent USB-C ports**.

```
                           YD-ESP32-S3 Development Board
                   ┌──────────────────────────────────────────────┐
  [Host PC / Mac]──►[ "USB" Port (Native USB OTG)               ]│
 (Digital Audio)   │  • GPIO 19: D- (USB D-)                      ││
                   │  • GPIO 20: D+ (USB D+)                      ││
                   │  • Class: USB Audio Class 1.0/2.0            ││
                   │                                              ││
                   │  [ESP32-S3 Core 1: TinyUSB Audio Task]       ││
                   │  [ESP32-S3 Core 0: Background / Web / PEQ]   ││
                   │                                              ││
                   │  • I2S Bus Output:                           ││
                   │    GPIO 4: LCK (WS) ─────────────────────────┼┼──► [GY-PCM5102A DAC]
                   │    GPIO 5: DIN (Data) ───────────────────────┼┼──► [TDA1308 Amp]
                   │    GPIO 6: BCK (Bit Clock) ──────────────────┼┼──► [Headphones]
                   │                                              ││
  [Developer PC]───►[ "COM" Port (CH343 / CP2102 Serial UART)   ]│
(Logs & Flashing)  │  • Real-time ESP_LOG monitoring             ││
                   │  • Flashing without interrupting USB Audio   ││
                   └──────────────────────────────────────────────┘
```

* **"USB" Port (Native USB OTG):** Connected directly to ESP32-S3 internal PHY (`GPIO 19: USB_D-`, `GPIO 20: USB_D+`). Receives isochronous audio stream packets from the host OS.
* **"COM" Port (UART-to-USB Bridge):** Remains connected to your development terminal. Allows simultaneous debugging, flashing, and monitoring while the "USB" port is acting as an active sound card for your PC, Mac, Android, or iOS device.

---

## 2. USB Audio Class (UAC) Standards Comparison

| Parameter | USB Audio Class 1.0 (UAC 1.0) *(Recommended)* | USB Audio Class 2.0 (UAC 2.0) |
| :--- | :--- | :--- |
| **Max Bit Depth / Rate** | Up to 24-bit / 96 kHz (16-bit / 44.1 & 48 kHz standard) | Up to 32-bit / 384 kHz |
| **Host Driver Requirements** | **100% Driverless Plug-and-Play** on Windows 10/11, macOS, Linux, Android, iOS | Driverless on macOS/Linux/iOS/modern Win10+, but can experience descriptor negotiation issues on older Windows |
| **USB Endpoint Speed** | Full Speed (12 Mbps Isochronous) | High Speed (Requires external USB PHY on ESP32-S3) |
| **Complexity** | Low / Extremely stable on TinyUSB | High / Sensitive to jitter |
| **Recommendation** | **Select UAC 1.0 (16-bit / 48 kHz stereo)** for maximum reliability and universal compatibility | Optional upgrade path |

---

## 3. TinyUSB Audio Stack Integration in ESP-IDF

ESP-IDF integrates **TinyUSB** via the `esp_tinyusb` component.

### 3.1 Component Dependency (`main/idf_component.yml`)
To equip the project with TinyUSB support, declare the dependency:
```yaml
dependencies:
  espressif/esp_tinyusb: "^2.3.0"
```

### 3.2 Kconfig Requirements (`sdkconfig.defaults`)
```ini
CONFIG_TINYUSB=y
CONFIG_TINYUSB_AUDIO_ENABLED=y
CONFIG_TINYUSB_AUDIO_SAMPLE_RATE=48000
CONFIG_TINYUSB_AUDIO_CHANNELS=2
CONFIG_TINYUSB_AUDIO_BIT_DEPTH=16
```

---

## 4. Software Architecture & Buffer Synchronization

### 4.1 Clock Domain Decoupling
USB audio packets arrive every **1 ms** (USB Full-Speed Frame Interval). The ESP32 I2S hardware transmits audio clocked by the ESP32's internal PLL clock. Because the host PC clock and the ESP32 crystal clock drift slightly over time:
* An intermediate **FreeRTOS Ringbuffer** (8 KB to 16 KB) acts as an elastic buffer between TinyUSB's isochronous reception callback and the I2S DMA transmitter.
* If buffer level exceeds 75%, drop 1 frame; if buffer level falls below 25%, repeat/pad 1 frame (or implement an asynchronous feedback endpoint).

```
   [USB Host]
       │ Isochronous OUT Packets (1 ms interval)
       ▼
   tud_audio_rx_done_cb()
       │
       ▼ xRingbufferSend()
 ┌────────────────────────────────────────┐
 │ FreeRTOS Byte Ringbuffer (16 KB)       │  <── Decouples USB and I2S clocks
 └────────────────────────────────────────┘
       │
       ▼ xRingbufferReceiveUpTo()
   audio_output_task()
       │
       ▼ i2s_channel_write()
   [I2S DMA Engine] ──► GPIO 4/5/6 ──► [PCM5102A] ──► [TDA1308]
```

### 4.2 Core TinyUSB Audio Callbacks
```c
// Invoked when an Isochronous audio packet is received from the host
bool tud_audio_rx_done_pre_read_cb(uint8_t rhport, uint16_t n_bytes_received, uint8_t func_id, uint8_t ep_out, uint8_t cur_alt_setting)
{
    uint8_t buffer[256];
    uint16_t bytes_read = tud_audio_read(buffer, n_bytes_received);
    if (bytes_read > 0 && s_usb_ringbuf) {
        xRingbufferSend(s_usb_ringbuf, buffer, bytes_read, 0);
    }
    return true;
}

// Invoked when host adjusts mute or volume
bool tud_audio_set_req_channel_cb(uint8_t rhport, tusb_control_request_t const *p_request)
{
    // Handle Volume (Feature Unit) and Mute
    return true;
}
```

---

## 5. FiiO JA11 / Moondrop Style Live PEQ Tuning over USB (Composite UAC + WebHID Architecture)

Commercial audiophile dongle DACs with built-in DSP (such as the **FiiO JA11**, **Moondrop FreeDSP / Dawn Pro**, and **Qudelix 5K**) do **not** rely on Wi-Fi for parameter tuning. Instead, they stream audio and receive real-time equalization adjustments **over the exact same single USB-C cable**.

```
                     FIIO JA11 / MOONDROP STYLE USB ARCHITECTURE
  ┌─────────────────────────────────────────────────────────────────────────────┐
  │ HOST PC / MAC / ANDROID PHONE                                               │
  │   • Operating System Audio Engine (Spotify, YouTube, Foobar2000, Tidal)     │
  │   • Google Chrome / Edge Browser (WebHID API: navigator.hid)                │
  └──────────────────────────────────────┬──────────────────────────────────────┘
                                         │ Single USB Type-C Cable
                                         ▼
  ┌─────────────────────────────────────────────────────────────────────────────┐
  │ YD-ESP32-S3 NATIVE USB OTG PORT (GPIO 19: D-, GPIO 20: D+)                  │
  │                                                                             │
  │   ┌───────────────────────────────────┬─────────────────────────────────┐   │
  │   │ INTERFACE 0 & 1: USB AUDIO (UAC)  │ INTERFACE 2: VENDOR USB HID     │   │
  │   │ • Standard UAC 1.0 Isochronous    │ • Custom 64-byte Raw Reports    │   │
  │   │ • 24-bit / 44.1 & 48.0 kHz PCM    │ • WebHID Compatible (Driverless)│   │
  │   │ • 294 B EP OUT + 16 KB SW FIFO    │ • Live PEQ/Matrix Tuning & Read │   │
  │   └─────────────────┬─────────────────┴─────────────────┬───────────────┘   │
  │                     │                                   │                   │
  │                     │ Audio Frames (1 ms)               │ Tuning Packets    │
  │                     ▼                                   ▼                   │
  │         ┌───────────────────────┐           ┌───────────────────────┐       │
  │         │ TinyUSB 16 KB SW FIFO │           │ TinyUSB tud_hid_cb    │       │
  │         │ Elastic Ringbuffer    │           │ • Updates SRAM Biquads│       │
  │         └───────────┬───────────┘           │ • Explicit NVS Commit │       │
  │                     │                       └───────────┬───────────┘       │
  │                     ▼                                   ▼                   │
  │         ┌───────────────────────────────────────────────────────┐           │
  │         │ CORE 1: PEQ + FIR + HARMONICS + MATRIX + LIMITER DSP  │           │
  │         │ 15 ms Crossfade -> 24-bit Clamp -> 32-bit I2S MSB     │           │
  │         └───────────────────────────────────────────────────────┘           │
  └─────────────────────────────────────────────────────────────────────────────┘
```

### 5.1 Why USB HID + WebHID?
* **100% Driverless:** USB Audio Class and USB Human Interface Device (HID) are natively supported by Windows 10/11, macOS, Linux, and Android out of the box without installing proprietary drivers or kernel extensions.
* **Zero Desktop Software Installation:** Modern Chromium-based browsers (Chrome, Edge, Brave, Opera, and Android Chrome) feature the **WebHID API** (`navigator.hid`). A static HTML page can open the HID channel, read current curves, and stream slider updates at 60 FPS directly over USB.
* **Completely Offline:** Works on airplanes, trains, or in locations with zero Wi-Fi or cellular connectivity.

---

### 5.2 TinyUSB Composite Descriptor Configuration

To enable both Audio Streaming and HID tuning concurrently, configure TinyUSB with a composite descriptor:

```c
#include "tusb.h"

// Report descriptor defining a 64-byte bi-directional raw data channel
static const uint8_t desc_hid_report[] = {
    TUD_HID_REPORT_DESC_GENERIC_INOUT(64)
};

// Composite Configuration Descriptor
enum {
    ITF_NUM_AUDIO_CONTROL = 0,
    ITF_NUM_AUDIO_STREAMING,
    ITF_NUM_HID,
    ITF_NUM_TOTAL
};

#define CONFIG_TOTAL_LEN  (TUD_CONFIG_DESC_LEN + TUD_AUDIO10_SPEAKER_STEREO_TRIRATE_DESC_LEN + TUD_HID_INOUT_DESC_LEN)
```

---

### 5.3 64-Byte Raw HID Tuning Packet Schema

Tuning commands and profile queries travel in fixed 64-byte packets (`webhid_peq_packet_t` in [`main/usb/usb_hid.h`](../../main/usb/usb_hid.h)):

```c
#define WEBHID_PEQ_REPORT_SIZE      64
#define WEBHID_MAGIC_16             0x4551  // "EQ" in ASCII
#define WEBHID_REPORT_SUB_EXT_STATE 0xFD    // Extended State / Dynamics / Slot Name telemetry
#define WEBHID_REPORT_SUB_MATRIX    0xFE    // 2x2 Channel Matrix & Crossfeed query

typedef enum {
    WEBHID_CMD_GET_ACTIVE_PROFILE = 0x01,  // Query band profile, 0xFE mixer, or 0xFD extended state
    WEBHID_CMD_SET_BAND_LIVE      = 0x02,  // Real-time slider move (volatile SRAM only, 0 flash writes)
    WEBHID_CMD_SET_PREAMP_LIVE    = 0x03,  // Preamp headroom change (volatile SRAM only)
    WEBHID_CMD_SELECT_PROFILE     = 0x04,  // Switch active user slot (0..7)
    WEBHID_CMD_SAVE_TO_PRESET     = 0x05,  // Explicit flash commit to NVS v3 (CRC32 + Delta-checked)
    WEBHID_CMD_RESET_TO_PRESET    = 0x06,  // Reset active slot to Reference Flat
    WEBHID_CMD_SET_BAND_COUNT     = 0x07,  // Dynamically configure active band count (1 to 10 bands)
    WEBHID_CMD_SET_AB_BYPASS      = 0x08,  // Instant A/B bypass toggle (transient, 15 ms crossfade)
    WEBHID_CMD_SET_DUAL_MONO      = 0x09,  // Linked Stereo (1) vs Independent Dual-Mono L/R (0)
    WEBHID_CMD_RENAME_SLOT        = 0x0A,  // Rename user slot (0..7) with 16-byte UTF-8 name
    WEBHID_CMD_SET_DYNAMICS       = 0x0B,  // Set Limiter, Equal Loudness (ISO 226), FIR enable & OLED view
    WEBHID_CMD_SET_POWER_CFG      = 0x0C,  // Set Auto-Mute on Silence sec & OLED Auto-Dim sec
    WEBHID_CMD_FACTORY_RESET_SLOT = 0x0D,  // Reset specific slot (0..7) to Reference Flat + "Slot N"
    WEBHID_CMD_SET_HARMONICS      = 0x0E,  // Configure Bass Enhancer & Tube/Tape/Air Harmonic Exciter
    WEBHID_CMD_SET_DSP_PRO        = 0x0F,  // Configure TPDF Dither, Subsonic, Vol Taper, DynBass, Auto-Preamp & Trim
    WEBHID_CMD_SET_MIXER          = 0x13,  // 2x2 Channel Matrix & 4-Level BS2B Crossfeed configuration
    WEBHID_CMD_UPLOAD_FIR_CHUNK   = 0x14   // Stream float32 FIR impulse chunks (up to 12 floats/report)
} webhid_cmd_t;

typedef struct __attribute__((packed)) {
    uint16_t magic;         // WEBHID_MAGIC_16 (0x4551) [bytes 0..1]
    uint8_t  cmd;           // webhid_cmd_t             [byte 2]
    uint8_t  band_idx;      // Band/slot/toggle/sub arg (or harmonics/pro flags) [byte 3]
    uint8_t  filter_type;   // 0=Bypass..7=BPF (or int8 balance / loudness / bass_amount_pct) [byte 4]
    uint8_t  enabled;       // 1=Active, 0=Bypass (or width_pct / dynamics flags / exciter_amount_pct) [byte 5]
    uint16_t freq_hz;       // 20..20000 Hz (or crossfeed / auto_mute_sec / fir_total / bass_freq_hz) [bytes 6..7]
    int16_t  gain_db_x10;   // e.g. +35 = +3.5 dB (or oled_dim_sec)                   [bytes 8..9]
    uint16_t q_x100;        // e.g. 141 = 1.41 (or fir_taps_l / fir_offset / exciter_freq_hz) [bytes 10..11]
    uint8_t  reserved[52];  // bytes 12..63: metadata, slot name UTF-8, matrix, FIR floats, or 0xFD harmonics/DSP Pro mirror
} webhid_peq_packet_t;
```

#### `WEBHID_CMD_SET_HARMONICS` (`0x0E`) & `0xFD` Telemetry Extension
`WEBHID_CMD_SET_HARMONICS` (`0x0E`) updates the global **Psychoacoustic Bass Enhancer** and **Tube/Tape/Air Harmonic Exciter** in volatile RAM with a `15 ms` click-free wet/dry crossfade (persisted only on explicit save under global NVS key `"harm_cfg_v1"`, struct `peq_harm_nvs_v1_t`, with CRC32 + `memcmp` delta verification). Signal processing runs on Core 1 after PEQ/Loudness and FIR filtering (and before the 2×2 Matrix, Volume/Output Trim, Lookahead Limiter, and 24-bit clamp) using pure Core 1 FPU-register waveshapers (`1×` Bass Enhancer + `2×` polyphase half-band oversampled Aphex-style Exciter with static internal DIRAM filter/oversampling states and zero PSRAM traffic); engaging `ab_bypass == true` (`0x08`) smoothly crossfades FIR, Dynamic Bass, and both harmonic stages to dry bypass over `15 ms`. Upon receiving `0x0E`, the firmware clamps inputs and broadcasts an updated `0xFD` (`WEBHID_REPORT_SUB_EXT_STATE`) report.

| Byte Offset | `webhid_peq_packet_t` Member | `0x0E` Command Field | Valid Range / Encoding |
| :---: | :--- | :--- | :--- |
| `0..1` | `magic` | Magic header | `0x4551` little-endian (`51 45`) |
| `2` | `cmd` | Command ID | `0x0E` (`WEBHID_CMD_SET_HARMONICS`) |
| `3` | `band_idx` | `flags` | `bit 0 = bass_enabled`, `bit 1 = exciter_enabled`, `bits 2..3 = exciter_mode` (`0=Tube`, `1=Tape`, `2=Air`) |
| `4` | `filter_type` | `bass_amount_pct` | `0..100` (%) |
| `5` | `enabled` | `exciter_amount_pct` | `0..100` (%) |
| `6..7` | `freq_hz` | `bass_freq_hz` | `uint16` LE, `50..150` Hz |
| `8..9` | `gain_db_x10` | Unused | `0` |
| `10..11` | `q_x100` | `exciter_freq_hz` | `uint16` LE, `1500..8000` Hz |
| `12..63` | `reserved[0..51]` | Padding | `0` |

* **Golden Test Vector** (Bass On, Exciter On, Mode `Tape (1)`, Bass `60 %`, Exciter `35 %`, Bass `90 Hz`, Exciter `4500 Hz`):
  * Bytes `0..11`: `51 45 0E 07 3C 23 5A 00 00 00 94 11` (bytes `12..63` all `00`).
* **`0xFD` Extended-State Telemetry Mirror (`reserved[20..27]`):** Existing `reserved[0..19]` bytes remain unchanged (`reserved[0..15]` = 16-byte UTF-8 slot name, `reserved[16..17]` = `fir_taps_r`, `reserved[18..19]` = `fir_max`). Bytes `reserved[20..27]` (packet offsets `32..39`) mirror the harmonics state:
  * `reserved[20]` = `flags` (`bit 0 = bass_enabled`, `bit 1 = exciter_enabled`, `bits 2..3 = exciter_mode`)
  * `reserved[21]` = `bass_amount_pct` (`0..100`)
  * `reserved[22]` = `exciter_amount_pct` (`0..100`)
  * `reserved[23..24]` = `bass_freq_hz` (`uint16` LE, `50..150`)
  * `reserved[25..26]` = `exciter_freq_hz` (`uint16` LE, `1500..8000`)
  * `reserved[27]` (byte `39`) = `auto_att_x10` (`uint8`, `0..180` = `0.0..-18.0 dB` live Auto-Preamp headroom attenuation in `0.1 dB` units; `0x0B` bit `0x04` and `0x0F` bit `0x10` enable Auto-Preamp, `0xFD` `reserved` flags bit `0x40` & `pro_flags` bit `0x10` mirror active state)
  * `reserved[28..33]` (bytes `40..45`) = **DSP Pro Telemetry Mirror (v2)** (`dsp_pro_version = 2` in byte `40`, `pro_flags` in byte `41`, `dynamic_bass_amount_pct` `0..100` in byte `42`, `oled_view_ext` `0..4` in byte `43`, `tone_bass_db_x10` `int8` `-60..+60` in byte `44`, `tone_treble_db_x10` `int8` `-60..+60` in byte `45`; older v1 firmware leaves `dsp_pro_version == 1` and bytes `44..45 == 0`)

#### `WEBHID_CMD_SET_DSP_PRO` (`0x0F`) & `dsp_pro_v1` Persistence
`WEBHID_CMD_SET_DSP_PRO` (`0x0F`) configures DSP Pro and Tone Control parameters in volatile RAM (persisted only on explicit save under global NVS key `"dsp_pro_v1"` with CRC32 + `memcmp` delta verification):
* `byte 3` (`pro_flags`): `bit 0 = tpdf_dither_en`, `bit 1 = subsonic_18hz_en`, `bit 2 = vol_taper_log_en`, `bit 3 = dynamic_bass_en`, `bit 4 = auto_preamp_en`, `bits 5..6 = output_trim_level` (`0 = 0 dB`, `1 = -6 dB`, `2 = -12 dB`, `3 = -18 dB`), `bit 7 (0x80) = tone_valid` (when set, firmware applies bytes `12..13`).
* `byte 4`: `dynamic_bass_amount_pct` (`0..100`).
* `byte 5`: `oled_view` (`0=Classic`, `1=EQ Curve`, `2=VU`, `3=Split`, `4=32-Band FFT Spectrum`, or `0xFF` unchanged).
* `byte 12` (`reserved[0]`): `tone_bass_db_x10` (`int8`, `-60..+60` = `-6.0..+6.0 dB` `100 Hz` Low Shelf, applied when `pro_flags & 0x80`).
* `byte 13` (`reserved[1]`): `tone_treble_db_x10` (`int8`, `-60..+60` = `-6.0..+6.0 dB` `10 kHz` High Shelf, applied when `pro_flags & 0x80`).

---

### 5.4 TinyUSB HID Event Callbacks & Flash Protection

```c
// Invoked when host sends a 64-byte HID feature report over USB
void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id,
                           hid_report_type_t report_type, uint8_t const* buffer, uint16_t bufsize)
{
    if (bufsize == sizeof(peq_hid_packet_t)) {
        peq_hid_packet_t *pkt = (peq_hid_packet_t *)buffer;
        if (pkt->magic != PEQ_HID_MAGIC) return;

        if (pkt->cmd == CMD_SET_BAND_LIVE) {
            // 1. Update active Biquad coefficients in volatile SRAM (Auditioning Mode)
            peq_update_band_live(pkt->band_idx, pkt->filter_type, 
                                pkt->freq_hz, pkt->gain_db_x10 / 10.0f, pkt->q_x100 / 100.0f);
            
            // 2. Trigger 15ms double-buffered crossfade on Core 1
            peq_trigger_crossfade();
            
            // 3. Mark dirty flag; ZERO bytes written to flash while dragging!
            s_peq_dirty = true;
        } 
        else if (pkt->cmd == CMD_SET_BAND_COUNT) {
            // Dynamically scale active band count (1 to 10 bands) with 15ms crossfade
            peq_dsp_set_band_count(pkt->band_idx);
        }
        else if (pkt->cmd == CMD_SAVE_TO_PRESET) {
            // Explicit user save to preset: Delta check + commit to NVS
            const char *label = (const char *)&pkt->reserved[0];
            peq_storage_save_active_to_preset(pkt->band_idx, label);
        }
        else if (pkt->cmd == CMD_SELECT_PROFILE) {
            peq_select_profile_slot(pkt->band_idx);
        }
    }
}
```

---

### 5.5 Frontend WebHID Implementation (Browser JavaScript)

Users can tune the PEQ by visiting a web application in Chrome, Edge, or Android Chrome:

```javascript
class UsbDacTuner {
    constructor() {
        this.device = null;
    }

    async connect() {
        // Filter for Espressif Vendor ID (0x303A)
        const filters = [{ vendorId: 0x303A, productId: 0x4002 }];
        const [selectedDevice] = await navigator.hid.requestDevice({ filters });
        
        if (!selectedDevice) return;
        this.device = selectedDevice;
        await this.device.open();
        console.log("Connected to ESP32-S3 DSP DAC via WebHID!");

        // Listen for profile feedback from the DAC
        this.device.oninputreport = (event) => {
            this.handleInputReport(event.data);
        };
    }

    // Called on slider drag (60 FPS smooth tuning over USB - VOLATILE ONLY)
    sendBandLive(bandIdx, type, freqHz, gainDb, qVal) {
        if (!this.device || !this.device.opened) return;

        const buffer = new ArrayBuffer(64);
        const view = new DataView(buffer);

        view.setUint16(0, 0x4551, true);        // Magic "EQ"
        view.setUint8(2, 0x02);                 // CMD_SET_BAND_LIVE
        view.setUint8(3, bandIdx);              // Band (0-9)
        view.setUint8(4, type);                 // Filter Type
        view.setUint8(5, 1);                    // Enabled = true
        view.setUint16(6, freqHz, true);        // Frequency in Hz
        view.setInt16(8, Math.round(gainDb * 10), true); // Gain x10
        view.setUint16(10, Math.round(qVal * 100), true); // Q x100

        // Transmitted over USB-C in <1 millisecond!
        this.device.sendReport(0x00, new Uint8Array(buffer));
    }

    // Explicit Save to Preset (Called when user clicks "💾 Save to Hardware")
    saveCurrentToPreset(slot = 0, name = "User Preset") {
        if (!this.device || !this.device.opened) return;

        const buffer = new ArrayBuffer(64);
        const view = new DataView(buffer);

        view.setUint16(0, 0x4551, true);        // Magic "EQ"
        view.setUint8(2, 0x05);                 // CMD_SAVE_TO_PRESET
        view.setUint8(3, slot);                 // Target Preset Slot (0 = User Slot)

        // Encode preset name in reserved padding bytes
        const encoder = new TextEncoder();
        const nameBytes = encoder.encode(name.slice(0, 31));
        new Uint8Array(buffer, 12, nameBytes.length).set(nameBytes);

        this.device.sendReport(0x00, new Uint8Array(buffer));
        console.log(`Explicitly committed active EQ to hardware preset slot ${slot}`);
    }

    // Dynamic Band Count Selector (3, 5, 7, 10 bands)
    setBandCount(numBands) {
        if (!this.device || !this.device.opened) return;

        const buffer = new ArrayBuffer(64);
        const view = new DataView(buffer);

        view.setUint16(0, 0x4551, true);        // Magic "EQ"
        view.setUint8(2, 0x07);                 // CMD_SET_BAND_COUNT
        view.setUint8(3, numBands);             // Desired active band count (1-10)

        this.device.sendReport(0x00, new Uint8Array(buffer));
        console.log(`Requested active band count change to ${numBands}`);
    }

    // Bidirectional sync handler reading hardware reports
    handleInputReport(data) {
        if (data.byteLength < 64) return;
        const magic = data.getUint16(0, true);
        if (magic !== 0x4551) return;

        const bandIdx = data.getUint8(3);
        const filterType = data.getUint8(4);
        const freqHz = data.getUint16(6, true);
        const gainDb = data.getInt16(8, true) / 10.0;
        const qFactor = data.getUint16(10, true) / 100.0;

        // Byte offset 12 (reserved[0]) carries the active dynamic band count
        const activeBandCount = data.getUint8(12);
        if (activeBandCount >= 1 && activeBandCount <= 10) {
            this.syncBandCountUI(activeBandCount);
        }

        this.updateBandUI(bandIdx, filterType, freqHz, gainDb, qFactor);
    }
}
```

> [!TIP]
> **Complete WebHID Tuner Web App & PWA:**  
> A modular React + Vite WebHID tuner & installable PWA (compiled via `npm run build` + `vite-plugin-singlefile` into standalone `dist/index.html`) lives in [`tools/webhid_tuner/`](../../tools/webhid_tuner/) (`src/`, `public/`). It features:
> * **Interactive HTML5 Canvas Frequency Response, Phase & Group Delay Visualizer:**
>   * **Draggable Control Nodes:** Direct manipulation of band center points across all **8 RBJ filter topologies** (`Bypass`, `Peaking`, `Low Shelf`, `High Shelf`, `High Pass`, `Low Pass`, `Notch`, `Band Pass`) plus optional Phase (`-180°..+180°`) and Group Delay (`ms`) traces.
>   * **Mouse Wheel / Scroll Q Adjustment & Double-Click Actions:** Scroll to adjust `Q` (`0.10..10.00`) with `-3 dB` guides; double-click node to reset gain or empty canvas to add a band.
> * **Dual-Mono L/R PEQ & Preamp-Normalized A/B Toggle:** Switch between **Linked Stereo** and independent **Left / Right** 10-band curves, or toggle **A/B Bypass** (`0x08`) transiently over 15 ms crossfade.
> * **Channel Matrix & Headphone Crossfeed:** Stereo, Mono Mix, L-Only, R-Only, Swap L/R, Mid-Side Width (`0–200%`), L/R Balance, **Custom Channel Matrix**, and 4-level **BS2B Headphone Crossfeed** (`Off / Chu Moy / Jan Meier / J. Meier`).
> * **Bass Enhancer & Harmonic Exciter:** Psychoacoustic **Bass Enhancer** (`0–100%`, `50–150 Hz`) and **Harmonic Exciter** (`Tube Warmth / Tape / Air Sheen`, `0–100%`, `1.5–8.0 kHz`) via `0x0E` with `0xFD` `reserved[20..27]` telemetry sync.
> * **Equalizer APO / AutoEQ Import & Export:** One-click `.txt` (APO syntax) and `.json` snapshot import/export with clamped `Freq` (`20..20,000 Hz`), `Gain` (`-24.0..+12.0 dB`), `Q` (`0.10..10.00`), and `Preamp` (`-12.0..0.0 dB`).
> * **60 FPS Live Preview Tuning & DAC Preset Storage:** Streams live updates in volatile memory with **0 flash wear**; commits Dual-Mono, Matrix, Dynamics (`nvs_meta_v3` / `peq_slot_0..7`), global Harmonics (`harm_cfg_v1`), and DSP Pro (`dsp_pro_v1`) via explicit **Save to DAC** with CRC32 and delta checks.
>
> **Native Android Companion App (`tools/android_companion/`):**  
> Because Android Chrome does not implement the WebHID API (`navigator.hid`), a native Kotlin + Jetpack Compose Android companion app (`com.ascendance.dac`, Android 8.0+) is provided in [`tools/android_companion/`](../../tools/android_companion/). It uses `android.hardware.usb.UsbManager` to claim **only USB control interface #2** (`EP 0x02 OUT` / `EP 0x82 IN`, `VID 0x303A` / `PID 0x4002`), keeping UAC 1.0 Audio Interfaces `0`/`1` free so Spotify/Tidal/Android audio continues uninterrupted while tuning Dual-Mono L/R PEQ, Channel Matrix & 4-level BS2B Crossfeed, **Bass Enhancer & Harmonic Exciter**, A/B Toggle, **DAC Presets (1–8)**, AutoEQ/APO `.txt`/`.json` profiles, **FIR Impulse Filters**, and an unlimited local phone profile library (plus **Offline Preview Mode**).

---

## 6. Reference for AI Agents: Implementation Checklist & Invariants

### 6.1 Critical Invariants
1. **Never Reconfigure GPIO 19 & 20:** When USB is enabled, GPIO 19 (`USB_D-`) and GPIO 20 (`USB_D+`) are locked to the internal USB-OTG PHY. Never assign I2S, I2C, or buttons to these pins.
2. **Interrupt Context Rules:** Avoid blocking calls inside USB callbacks; drain ISO PCM packets into the `12,288 B` `DRAM_ATTR` C11 `_Atomic` SPSC ringbuffer and defer Core 1 I2S reclocking cleanly via atomic pending sample-rate flags.
3. **Volatile Auditioning & Explicit Save Rule:** `tud_hid_set_report_cb` MUST update volatile SRAM state only on live commands (`0x02`, `0x03`, `0x08`, `0x09`, `0x0B`, `0x0C`, `0x0E`, `0x0F`, `0x13`). Committing to NVS v3 (`peq_slot_0..7`, `nvs_meta_v3`, `harm_cfg_v1`, and `dsp_pro_v1`) occurs ONLY on explicit `WEBHID_CMD_SAVE_TO_PRESET` (`0x05`) or explicit save triggers with CRC32 + `memcmp` delta checking.

### 6.2 Implementation Checklist
Future AI agents tasked with maintaining or extending this USB DAC stack should follow this architecture:

- [x] **Step 1:** Add `espressif/esp_tinyusb: "^2.3.0"` to `main/idf_component.yml`.
- [x] **Step 2:** Configure root `CMakeLists.txt` & `sdkconfig.defaults`:
  - Enable `CFG_TUD_AUDIO=1`, `CFG_TUD_AUDIO_FUNC_1_SAMPLE_RATE=48000`, `CFG_TUD_AUDIO_ENABLE_FEEDBACK_EP=1`, `EP_OUT_SZ_MAX=294` (fits ESP32-S3's `1,024`-byte shared DWC2 hardware FIFO at `860 B` total), `EP_OUT_SW_BUF_SZ=4704` (`16 × 294 B` = `784 × 6 B` frame-aligned, drained on Core 0 into a `12,288 B` `DRAM_ATTR` C11 SPSC ring buffer), `N_BYTES_PER_SAMPLE_RX=3`, `RESOLUTION_RX=24`, `CONFIG_FREERTOS_HZ=1000`, and `CONFIG_ESP_MAIN_TASK_STACK_SIZE=8192`.
  - Set USB Device Vendor ID (`0x303A`), Product ID (`0x4002`), and Device Strings (`"Ascension Audio ESP32-S3 Hi-Fi DSP DAC"`).
- [x] **Step 3:** Implement the Composite USB descriptor:
  - 1 AC (Audio Control) Interface (with Volume and Mute feature units).
  - 1 AS (Audio Streaming) Interface (24-bit stereo, `44.1 / 48.0 kHz` Asynchronous Isochronous OUT `EP 0x01`, `294` max bytes + `EP 0x81 IN` 3-byte 10.14 feedback endpoint, `bRefresh = 3`).
  - 1 HID Interface (64-byte Generic IN/OUT raw report descriptor for WebHID on `EP 0x02 OUT` / `EP 0x82 IN`, `bInterval = 4` ms).
- [x] **Step 4:** Implement TinyUSB Audio & HID callbacks:
  - Audio: `tud_audio_rx_done_isr`, `tud_audio_feedback_params_cb`, `tud_audio_set_itf_cb`, `tud_audio_set_itf_close_ep_cb`, `tud_audio_set_req_entity_cb`, `tud_audio_get_req_entity_cb`, `tud_audio_set_req_ep_cb`, `tud_audio_get_req_ep_cb`.
  - HID: `tud_hid_set_report_cb`, `tud_hid_get_report_cb`, `tud_hid_descriptor_report_cb`.
- [x] **Step 5:** Create the audio pipeline routing on Core 1:
  - In `AUDIO_SOURCE_STANDALONE`, check `webhid_peq_consume_pending_sample_rate()` for zero-pop reclocking, then stream 24-bit PCM from `webhid_peq_audio_read()` through `peq_dsp_process_interleaved_s24_to_s32()` into `audio_pipeline_write_s32()` (32-bit I2S slots).
- [x] **Step 6:** Verify compilation with `idf.py build`, flash via UART, and verify driverless UAC 1.0 dual-rate (`44.1 / 48 kHz`) soundcard + WebHID live tuning.

---

## 7. Cross-Platform Protocol Parity & Golden Test Vectors

Every 64-byte `0x4551` HID command (`0x01..0x0F`, `0x13`, `0x14`) and `0xFD`/`0xFE` report layout is verified across the React WebHID Tuner (`Vitest`) and Android Companion (`JUnit`) using shared golden test vectors in **[`docs/protocol/hid_vectors.json`](../protocol/hid_vectors.json)**, and cross-platform 8-slot JSON backup parity (`ascendance-dac-backup-v1`) is verified against **[`docs/protocol/backup_v1_sample.json`](../protocol/backup_v1_sample.json)**.
