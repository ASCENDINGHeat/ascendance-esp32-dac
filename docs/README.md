# High-Fidelity ESP32-S3 Audio DSP & USB DAC: Documentation Portal

> **Authoritative Documentation Directory & Engineering Reference**  
> **Active Target Platform:** YD-ESP32-S3 (Xtensa Dual-Core LX7 @ 240 MHz, 16 MB Flash, 8 MB Octal PSRAM)  
> **Production Hardware Baseline:** Schematic 2 (`docs/schematics/DSP+DAC+SCREEN.svg` Rev 1.1)  
> **DAC & Headphone Output:** Texas Instruments GY-PCM5102A (32-bit / 384 kHz) + NXP/Philips TDA1308 Class-AB Amp  
> **Firmware Framework:** ESP-IDF v6.1 (C / FreeRTOS SMP / TinyUSB / esp-dsp)  
> **Control Interfaces:** EC11 Hardware Rotary Encoder + Dual Navigation Buttons (`SW6` & `SW8`) + WebHID PWA (`tools/webhid_tuner/`) + Native Android Companion (`tools/android_companion/`)

---

## 1. Documentation Organization & Taxonomy

To ensure rapid navigation for embedded engineers, system architects, and autonomous AI agents, the documentation is organized into four active tiers:

```
                                  DOCUMENTATION PORTAL
 ┌────────────────────────────────────────────────────────────────────────────────────────┐
 │ TIER 1: ACTIVE PRODUCTION FIRMWARE & HARDWARE SPECIFICATIONS                           │
 │ • Current Firmware Record  • Software Architecture  • Hardware & Wiring  • Schematics  │
 ├────────────────────────────────────────────────────────────────────────────────────────┤
 │ TIER 2: ACTIVE SUBSYSTEM DEEP-DIVE GUIDES                                              │
 │ • USB DAC & WebHID Stack   • Parametric EQ Engine   • UI & OLED Display  • Arbiter     │
 ├────────────────────────────────────────────────────────────────────────────────────────┤
 │ TIER 3: ENGINEERING TOOLS, ARCHITECTURE & CLIENT APPS                                  │
 │ • System Architecture  • Master AI Reference  • Troubleshooting  • WebHID & Android    │
 ├────────────────────────────────────────────────────────────────────────────────────────┤
 │ TIER 4: MODULAR PER-FUNCTION SPECIFICATIONS & PROTOCOL VECTORS                         │
 │ • 01: Audio / I2S • 03: PEQ DSP • 04: USB / HID • 06: UI / Controls • 07: Arbiter      │
 └────────────────────────────────────────────────────────────────────────────────────────┘
```

---

## 2. Master Documentation Directory

### Tier 1: Core System & Active Firmware Implementation
*Definitive technical specifications for the `v0.5.3` code compiled, flashed, and operating on hardware today.*

| Document | Primary Focus | Key Subsystems & Topics Covered |
| :--- | :--- | :--- |
| **[Current Firmware Implementation](firmware/current_firmware_implementation.md)** | **Definitive Production Record** | Verified `v0.5.3` operational state: Asynchronous UAC 1.0 (`44.1 / 48.0 kHz`, 24-bit) + WebHID composite device (`303A:4002`), Dual-Mono 1–10 band PEQ with double-precision sub-bass (`< 120 Hz`) & `esp-dsp` PIE SIMD, pure-FPU Bass Enhancer & `2×` Exciter, Dynamic Bass, 4-level BS2B Crossfeed, DAC Output Trim (`0/-6/-12/-18 dB`), 32-band 1024-pt FFT OLED view, 8-slot NVS v3 + `dsp_pro_v1`, and flash commands. |
| **[Software Architecture](firmware/software.md)** | **Software Architecture & HAL** | Modular `main/{audio,dsp,usb,ui,hal}/` C subsystems, ESP-IDF v6.1 `driver/i2s_std.h`, FreeRTOS dual-core task layout (Core 0 control/FFT vs Core 1 hard real-time audio), memory model, and developer invariants. |
| **[Hardware & Wiring Guide](hardware/hardware.md)** | **Electrical & Physical Assembly** | Complete Bill of Materials (BOM), **100% Through-Hole recommendations**, YD-ESP32-S3 physical header pinouts, 5V power routing (`IN-OUT` jumper), DAC solder jumpers, and star-grounding rules. |
| **[Hardware Schematics Guide](hardware/schematics.md)** | **Circuit Schematics & Verification** | Netlists, CLC Pi-filter calculations, pre-assembly sign-off checklists, and verified vector schematics: [`DSP+DAC+SCREEN.svg`](schematics/DSP+DAC+SCREEN.svg) (Rev 1.1, Production), [`DSP+DAC.svg`](schematics/DSP+DAC.svg) (Rev 1.3), and [`DSP+DAC+LOCAL.svg`](schematics/DSP+DAC+LOCAL.svg) (Rev 1.2). |

---

### Tier 2: Subsystem Deep-Dive Guides
*Comprehensive engineering guides detailing the active software and DSP algorithms.*

| Document | Primary Focus | Key Subsystems & Topics Covered |
| :--- | :--- | :--- |
| **[USB Audio Class (UAC) DAC Guide](guides/usb_dac_guide.md)** | **USB Audio & HID Stack** | Native USB OTG (GPIO 19/20), TinyUSB Asynchronous UAC 1.0 dual-rate 24-bit isochronous streaming (`44.1 / 48.0 kHz`, `294 B` max packet fitting ESP32-S3's `1,024 B` DWC2 FIFO), I2S-DMA-coupled 10.14 PI+EMA feedback, 64-byte raw WebHID protocol (`0x01..0x0F`, `0x13`, `0x14`), and Android `UsbManager` HID-only coexistence. |
| **[Parametric Equalizer (PEQ) DSP Guide](guides/parametric_eq_guide.md)** | **DSP Audio Engine** | RBJ biquad math, double-precision sub-bass (`< 120 Hz`) + band-major `esp-dsp` PIE SIMD, 1–10 band scaling, Auto-Preamp Headroom Guard, Dynamic Bass, 4-level BS2B Crossfeed, 18 Hz Subsonic, 24-bit TPDF Dither, DAC Output Trim, 15 ms click-free crossfade, and NVS v3 flash persistence. |
| **[User Interface, Display & Controls](guides/ui_and_controls_guide.md)** | **Physical UI & Visualizer** | SSD1306 128×64 OLED graphics driver (I2C 400 kHz @ `0x3C`/`0x3D`), 5 cycleable OLED Screen Views (`Classic`, `EQ Curve`, `VU Meters`, `Split`, `32-Band FFT Spectrum`), 18-item Main Menu, On-Device PEQ Editor, hardware PCNT rotary decoding (GPIO 15/16), WS2812B RMT LED, and dual navigation buttons. |
| **[Audio Switching & Handover Guide](guides/mode_switching_guide.md)** | **Source Arbiter & Muting** | Central audio source arbiter, 4-phase zero-pop hardware muting protocol (`GPIO 7: XMT`), diagnostic tone arpeggio generator, and continuous frequency sweep. |

---

### Tier 3: Architecture, Engineering Tools & Client Apps
*System trade-offs, autonomous AI references, diagnostic post-mortems, and client applications.*

| Document | Primary Focus | Key Subsystems & Topics Covered |
| :--- | :--- | :--- |
| **[System Architecture & Overview](reference/architecture.md)** | **High-Level Design & Trade-offs** | System dataflow, DSP boundaries, dual-core workload distribution, and technical comparison of USB UAC vs wireless/local transports. |
| **[Modularization & Micro-WP Plan (`v0.6.0`)](reference/modularization_plan_v0.6.0.md)** | **Codebase Split & Execution Slicing** | Blueprint for splitting all `> 500 LOC` files (`250–450 LOC` target, zero Core 1 hot-path overhead, stable facades) interleaved across bounded `v0.6.0` Micro-WPs (`WP-0b`..`WP-4c`). |
| **[Master Agentic AI Developer Reference](reference/agentic_ai_reference.md)** | **Autonomous AI Developer Manual** | The 10 Golden Invariants (`v0.5.3`), master pinout definitions, FreeRTOS task matrix, automated diagnostic triage tree, and links to local workspace [`AGENTS.md`](../AGENTS.md) & [`.agents/skills/`](../.agents/skills/). |
| **[Troubleshooting & Root Cause Analysis](guides/troubleshooting.md)** | **Post-Mortems & Preventative Eng** | Deep-dive post-mortems: eliminating 1 kHz USB frame buzz, star-grounding architecture, subnormal float DSP slowdowns, Core 1 cache panics during NVS commits, DWC2 FIFO limits, and brownout resets. |
| **[WebHID Live Tuner Application](../tools/webhid_tuner/)** | **Driverless React + Vite PWA (`v0.5.3`)** | Modular Chromium browser interactive client (`src/` compiled via `npm run build` into single-file `dist/index.html`): HTML5 Canvas magnitude/phase/GD visualizer, Dual-Mono L/R, AutoEQ Quick-Import, Channel Matrix & 4-level BS2B Crossfeed, Bass Enhancer / Dynamic Bass / Exciter, FIR Impulse Filter, and DAC Output Trim. |
| **[Android Companion Application](../tools/android_companion/)** | **Native Mobile USB App (`v0.5.3`)** | Kotlin + Jetpack Compose Android app claiming control interface #2 without interrupting OS audio; pinch-to-Q Canvas, AutoEQ Quick-Import, Offline Preview Mode, DAC Presets (1–8), DAC Output Trim, and local phone profile library. |

---

### Tier 4: Modular Per-Function Specifications & Protocol Vectors
*Exact C99 function signatures, FreeRTOS task models, stack budgets, and cross-platform HID golden test vectors.*

* **[Software Functions Overview & AI Manual](software_functions/README.md):** Function directory, master task matrix, and AI prompting schema.
* **[01. Audio Pipeline & Master I2S Driver](software_functions/01_audio_pipeline_i2s.md):** Standard Philips I2S0, DMA buffers, hardware soft mute, debug-gated startup chime.
* **[03. Parametric Equalizer (PEQ) DSP Engine](software_functions/03_parametric_eq_dsp.md):** Double-precision sub-bass & PIE SIMD biquad kernels, Dynamic Bass, BS2B, harmonics, crossfader, TPDF dither, saturation clamping, NVS v3 presets.
* **[04. USB Audio Class 1.0 & WebHID Subsystem](software_functions/04_usb_audio_webhid.md):** TinyUSB composite stack, Asynchronous UAC 1.0 (`44.1 / 48 kHz`) + SPSC ring buffer, 64-byte HID packets (`0x01..0x0F`, `0x13`, `0x14`).
* **[06. UI Display & Hardware Controls](software_functions/06_ui_display_controls.md):** SSD1306 framebuffer renderer (5 views incl. 32-band FFT), 18-item menu, PCNT rotary encoder, debounced buttons.
* **[07. Audio Source Arbiter & Zero-Pop Protocol](software_functions/07_audio_source_arbiter.md):** 4-Phase zero-pop muting, source state machine, tone/sweep generators.
* **[Shared HID Protocol Golden Vectors](protocol/hid_vectors.json):** Cross-platform JSON test vectors validating `0xFD`, `0x0F`, `0x0E`, and packet encoding parity between WebHID (`Vitest`) and Android (`JUnit`).

---

## 3. Production Hardware Quick Reference (Schematic 2: `DSP+DAC+SCREEN.svg` Rev 1.1)

```
                           YD-ESP32-S3 (N16R8)
             ┌──────────────────────────────────────────────┐
             │ GPIO 4  ────────► PCM5102A LCK (I2S WS)      │
             │ GPIO 5  ────────► PCM5102A DIN (I2S DOUT)    │
             │ GPIO 6  ────────► PCM5102A BCK (I2S Clock)   │
             │ GPIO 7  ────────► PCM5102A XMT (Soft-Mute)   │
             │ GPIO 8  ────────► SSD1306 OLED SDA (I2C)     │
             │ GPIO 9  ────────► SSD1306 OLED SCL (I2C)     │
             │ GPIO 10 ────────► Nav Button 2 (SW8, Right)  │
             │ GPIO 15 ────────► EC11 Encoder Phase A (PCNT)│
             │ GPIO 16 ────────► EC11 Encoder Phase B (PCNT)│
             │ GPIO 17 ────────► EC11 Encoder Push Switch   │
             │ GPIO 18 ────────► Nav Button 1 (SW6, Left)   │
             │ GPIO 19 ────────► Native USB D-              │
             │ GPIO 20 ────────► Native USB D+              │
             │ 5Vin    ────────► PCM5102A & TDA1308 VCC     │
             │                   (Bridge IN-OUT Jumper!)    │
             └──────────────────────────────────────────────┘
```

### 3.1 Mandatory Hardware Solder Jumpers

1. **GY-PCM5102A DAC Module (Underside SMD Pads):**
   * **`SCK` $\rightarrow$ `L` (GND):** **Mandatory.** Enables internal PLL to synthesize MCLK from BCK. (Without this: complete silence).
   * **`FMT` $\rightarrow$ `L` (GND):** **Mandatory.** Selects standard Philips I2S format. (Bridging to H causes loud digital static).
   * **`FLT` $\rightarrow$ `L` (GND):** Normal latency FIR filter rolloff.
   * **`DMP` $\rightarrow$ `L` (GND):** De-emphasis filter off.
   * **`XMT` (Front Pin):** Connect to **GPIO 7**. **Never leave floating** (floating causes random muting).

2. **YD-ESP32-S3 Development Board (Underside Jumper):**
   * **Bridge `IN-OUT` SMD Jumper:** Connects USB-C VBUS to the `5V` header pin to power the DAC and headphone amplifier.

3. **Single-Point Star Grounding (Preventing 1 kHz USB Frame Whine):**
   * Connect digital grounds (ESP32, OLED, encoder) and analog grounds (PCM5102A AGND, TDA1308 GND) to a single common star point at the power entry.
   * **Golden Rule:** Connect the 3.5mm headphone jack sleeve ground **directly to the TDA1308 analog ground pad**, never to the ESP32 digital ground pin.
