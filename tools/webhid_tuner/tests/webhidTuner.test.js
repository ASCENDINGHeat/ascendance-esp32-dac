import { describe, expect, it } from 'vitest';
import {
  GEQ_DEFAULT_Q,
  GEQ_FREQS,
  clamp,
  createDefaultBands,
  createGeqBands,
  evalCascadeAtFreq,
  isGeqBandLayout,
} from '../src/dsp/biquad.js';
import {
  CH_LEFT,
  CH_LINKED,
  CH_RIGHT,
  CMD_DEBUG_BOOTLOADER,
  CMD_DEBUG_LOG_CTRL,
  CMD_DEBUG_PROBE,
  CMD_DEBUG_TELEMETRY,
  CMD_DEBUG_TONE,
  CMD_FACTORY_RESET_SLOT,
  CMD_GET_ACTIVE_PROFILE,
  CMD_SAVE_TO_PRESET,
  CMD_SELECT_PROFILE,
  CMD_SET_AB_BYPASS,
  CMD_SET_BAND_COUNT,
  CMD_SET_BAND_LIVE,
  CMD_SET_DSP_PRO,
  CMD_SET_DUAL_MONO,
  CMD_SET_DYNAMICS,
  CMD_SET_HARMONICS,
  CMD_SET_MIXER,
  CMD_SET_POWER_CFG,
  CMD_SET_PREAMP_LIVE,
  CMD_UPLOAD_FIR_CHUNK,
  DEBUG_BOOTLOADER_MAGIC,
  DEBUG_SUB_LOG_CHUNK,
  DEBUG_SUB_PROBE_RESP,
  DEBUG_SUB_TELEMETRY,
  SUB_DEBUG,
  SUB_MIXER,
  WEBHID_MAGIC_16,
  buildDebugReportBundle,
  decodeInputReport,
  encodeAbBypass,
  encodeDebugBootloader,
  encodeDebugLogCtrl,
  encodeDebugProbe,
  encodeDebugTelemetry,
  encodeDebugTone,
  encodeDualMonoMode,
  encodeDynamicsConfig,
  encodeFactoryResetSlot,
  encodeFirChunkPackets,
  encodeGetBand,
  encodeMixerConfig,
  encodePowerConfig,
  encodePreampLive,
  encodeRenameSlot,
  encodeSaveToPreset,
  encodeSelectProfile,
  encodeSetBandCount,
  encodeSetBandLive,
  encodeSetDspPro,
  encodeSetHarmonics,
  formatSlotOptionLabel,
  truncateUtf8,
} from '../src/hid/protocol.js';
import {
  BACKUP_SCHEMA_V1,
  buildFullBackupPayload,
  parseFullBackupJson,
  sanitizeDynamicsConfig,
} from '../src/io/backupSchema.js';
import { classifyExtStateResync } from '../src/hooks/useAscendanceDevice.js';
import { restoreParsedBackup } from '../src/hooks/usePresetTransfer.js';
import {
  computeRecommendedPreampDb,
  exportEqualizerApoText,
  parseEqualizerApoText,
  parseFirFileBuffer,
  sanitizeImportedBands,
  suggestSlotNameFromSource,
} from '../src/io/fileParsers.js';

describe('WebHID Tuner DSP, Protocol & Parsers', () => {
  it('formats default and custom slot labels cleanly', () => {
    expect(formatSlotOptionLabel(0, 'Slot 1')).toBe('Slot 1');
    expect(formatSlotOptionLabel(1, '')).toBe('Slot 2');
    expect(formatSlotOptionLabel(0, 'HD600')).toBe('1: HD600');
    expect(formatSlotOptionLabel(2, ' Bass ')).toBe('3: Bass');
  });

  it('evaluates RBJ peaking boost accurately at center frequency', () => {
    const bands = [{ type: 1, freq: 1000, gain: 6.0, q: 1.41 }];
    const atCenter = evalCascadeAtFreq(bands, 1000, 48000);
    expect(atCenter.magDb).toBeCloseTo(6.0, 1);
  });

  it('round-trips Equalizer APO text import and export', () => {
    const raw = [
      'Preamp: -4.5 dB',
      'Filter 1: ON LSC Fc 80 Hz Gain 4.5 dB Q 0.71',
      'Filter 2: ON PK Fc 1000 Hz Gain -3.0 dB Q 1.50',
      'Filter 3: ON HPQ Fc 30 Hz Q 0.71',
    ].join('\n');

    const parsed = parseEqualizerApoText(raw, 0);
    expect(parsed.preamp).toBe(-4.5);
    expect(parsed.bands).toHaveLength(3);
    expect(parsed.bands[2].type).toBe(4);

    const exported = exportEqualizerApoText(parsed.bands, parsed.preamp);
    expect(exported).toContain('Preamp: -4.5 dB');
    expect(exported).toContain('Filter 1: ON LSC Fc 80 Hz Gain 4.5 dB Q 0.71');
    expect(exported).toContain('Filter 3: ON HPQ Fc 30 Hz Q 0.71');
  });

  it('encodes 64-byte live band, rename slot, and chunked FIR packets', () => {
    const bands = createDefaultBands(5);
    const pkt = encodeSetBandLive(2, CH_LINKED, bands[2]);
    const dv = new DataView(pkt.buffer);
    expect(pkt).toHaveLength(64);
    expect(dv.getUint16(0, true)).toBe(WEBHID_MAGIC_16);
    expect(dv.getUint8(2)).toBe(CMD_SET_BAND_LIVE);
    expect(dv.getUint8(3)).toBe(2);
    expect(dv.getUint16(6, true)).toBe(1000);

    const rename = encodeRenameSlot(3, 'HD650 Warm');
    const decodedName = new TextDecoder().decode(rename.subarray(12, 22));
    expect(decodedName).toBe('HD650 Warm');

    const firPkts = encodeFirChunkPackets(
      1,
      Array.from({ length: 14 }, (_, i) => i * 0.1),
      true
    );
    expect(firPkts).toHaveLength(2);
    expect(firPkts[0][4]).toBe(12);
    expect(firPkts[1][4]).toBe(2);
    expect(firPkts[1][5]).toBe(1);
  });

  it('encodes CMD_SET_HARMONICS (0x0E) matching the golden vector', () => {
    const pkt = encodeSetHarmonics({
      bassEnabled: true,
      exciterEnabled: true,
      exciterMode: 1,
      bassAmount: 60,
      exciterAmount: 35,
      bassFreq: 90,
      exciterFreq: 4500,
    });

    expect(pkt).toHaveLength(64);
    expect(CMD_SET_HARMONICS).toBe(0x0e);
    expect(Array.from(pkt.slice(0, 12))).toEqual([
      0x51, 0x45, 0x0e, 0x07, 0x3c, 0x23, 0x5a, 0x00, 0x00, 0x00, 0x94, 0x11,
    ]);
    expect(Array.from(pkt.slice(12)).every((b) => b === 0)).toBe(true);
  });

  it('clamps out-of-range inputs in encodeSetHarmonics()', () => {
    const lowPkt = encodeSetHarmonics({
      bassEnabled: false,
      exciterEnabled: true,
      exciterMode: -5,
      bassAmount: -10,
      exciterAmount: -1,
      bassFreq: 20,
      exciterFreq: 500,
    });
    const lowDv = new DataView(lowPkt.buffer);
    expect(lowDv.getUint8(2)).toBe(CMD_SET_HARMONICS);
    expect(lowDv.getUint8(3)).toBe(0x02);
    expect(lowDv.getUint8(4)).toBe(0);
    expect(lowDv.getUint8(5)).toBe(0);
    expect(lowDv.getUint16(6, true)).toBe(50);
    expect(lowDv.getUint16(10, true)).toBe(1500);

    const highPkt = encodeSetHarmonics({
      bassEnabled: true,
      exciterEnabled: false,
      exciterMode: 7,
      bassAmount: 180,
      exciterAmount: 255,
      bassFreq: 400,
      exciterFreq: 16000,
    });
    const highDv = new DataView(highPkt.buffer);
    expect(highDv.getUint8(3)).toBe(0x01 | (2 << 2));
    expect(highDv.getUint8(4)).toBe(100);
    expect(highDv.getUint8(5)).toBe(100);
    expect(highDv.getUint16(6, true)).toBe(150);
    expect(highDv.getUint16(10, true)).toBe(8000);
  });

  it('encodes CMD_SET_DYNAMICS (0x0B) with autoPreampEnabled bit 0x04', () => {
    const pkt = encodeDynamicsConfig({
      limiterEnabled: true,
      firEnabled: true,
      autoPreampEnabled: true,
      loudnessMode: 2,
      oledView: 3,
    });
    const dv = new DataView(pkt.buffer);
    expect(pkt).toHaveLength(64);
    expect(dv.getUint16(0, true)).toBe(WEBHID_MAGIC_16);
    expect(dv.getUint8(2)).toBe(CMD_SET_DYNAMICS);
    expect(dv.getUint8(3)).toBe(3);
    expect(dv.getUint8(4)).toBe(2);
    expect(dv.getUint8(5)).toBe(0x07);
  });

  it('decodes extended dynamics (0xFD) including harmonics reserved[20..26], autoPreamp byte 39, and profile (0x01)', () => {
    const buf = new ArrayBuffer(64);
    const dv = new DataView(buf);
    dv.setUint16(0, WEBHID_MAGIC_16, true);
    dv.setUint8(2, CMD_SET_DYNAMICS);
    dv.setUint8(3, 0xfd);
    dv.setUint8(4, 2);
    dv.setUint8(5, 0x01 | (2 << 1) | 0x08 | (3 << 4) | 0x40);
    dv.setUint16(6, 30, true);
    dv.setUint16(8, 120, true);
    dv.setUint16(10, 256, true);
    new Uint8Array(buf, 12, 16).set(new TextEncoder().encode('Planar Eq'));
    dv.setUint16(28, 128, true);
    dv.setUint16(30, 256, true);

    const encodedHarm = encodeSetHarmonics({
      bassEnabled: true,
      exciterEnabled: true,
      exciterMode: 2,
      bassAmount: 75,
      exciterAmount: 42,
      bassFreq: 110,
      exciterFreq: 6200,
    });
    const harmView = new DataView(encodedHarm.buffer);
    dv.setUint8(32, harmView.getUint8(3));
    dv.setUint8(33, harmView.getUint8(4));
    dv.setUint8(34, harmView.getUint8(5));
    dv.setUint16(35, harmView.getUint16(6, true), true);
    dv.setUint16(37, harmView.getUint16(10, true), true);
    dv.setUint8(39, 42);

    const ext = decodeInputReport(dv);
    expect(ext.kind).toBe('extState');
    expect(ext.slotIdx).toBe(2);
    expect(ext.slotName).toBe('Planar Eq');
    expect(ext.dynamics.loudnessMode).toBe(2);
    expect(ext.dynamics.oledView).toBe(3);
    expect(ext.dynamics.autoPreampEnabled).toBe(true);
    expect(ext.dynamics.autoPreampDb).toBeCloseTo(-4.2, 2);
    expect(ext.dynamics.firTapsL).toBe(256);
    expect(ext.harmonics).toEqual({
      bassEnabled: true,
      bassAmount: 75,
      bassFreq: 110,
      exciterEnabled: true,
      exciterMode: 2,
      exciterAmount: 42,
      exciterFreq: 6200,
    });

    const pBuf = new ArrayBuffer(64);
    const pdv = new DataView(pBuf);
    pdv.setUint16(0, WEBHID_MAGIC_16, true);
    pdv.setUint8(2, CMD_GET_ACTIVE_PROFILE);
    pdv.setUint8(3, 1);
    pdv.setUint8(4, 1);
    pdv.setUint16(6, 2000, true);
    pdv.setInt16(8, -25, true);
    pdv.setUint16(10, 141, true);
    pdv.setUint8(12, 5);
    pdv.setUint8(18, 4);
    pdv.setUint8(21, 3);
    pdv.setUint32(22, 96000, true);

    const prof = decodeInputReport(pdv);
    expect(prof.kind).toBe('profile');
    expect(prof.sampleRateHz).toBe(96000);
    expect(prof.mixerPartial.mode).toBe(4);
    expect(prof.mixerPartial.crossfeedLevel).toBe(3);
    expect(prof.band.gain).toBeCloseTo(-2.5, 2);
  });

  it('parses FIR .txt and PCM16 .wav impulse buffers', () => {
    const txtBuf = new TextEncoder().encode('1.0, -0.5\n0.25').buffer;
    expect(parseFirFileBuffer('room.txt', txtBuf)).toEqual([1.0, -0.5, 0.25]);

    const wavBuf = new ArrayBuffer(44 + 4);
    const dv = new DataView(wavBuf);
    [0x52, 0x49, 0x46, 0x46].forEach((b, i) => dv.setUint8(i, b));
    dv.setUint32(4, 36 + 4, true);
    [0x57, 0x41, 0x56, 0x45, 0x66, 0x6d, 0x74, 0x20].forEach((b, i) => dv.setUint8(8 + i, b));
    dv.setUint32(16, 16, true);
    dv.setUint16(20, 1, true);
    dv.setUint16(22, 1, true);
    dv.setUint16(34, 16, true);
    [0x64, 0x61, 0x74, 0x61].forEach((b, i) => dv.setUint8(36 + i, b));
    dv.setUint32(40, 4, true);
    dv.setInt16(44, 16384, true);
    dv.setInt16(46, -16384, true);

    const wavTaps = parseFirFileBuffer('impulse.wav', wavBuf);
    expect(wavTaps[0]).toBeCloseTo(0.5, 4);
    expect(wavTaps[1]).toBeCloseTo(-0.5, 4);
  });

  it('encodes CMD_SET_DSP_PRO (0x0F) and decodes 0xFD[40..43] with v0.4.x backward compat', () => {
    const pkt = encodeSetDspPro(
      {
        tpdfDitherEnabled: true,
        subsonicFilterEnabled: true,
        volTaperLogEnabled: true,
        dynamicBassEnabled: true,
        dynamicBassAmount: 65,
        autoPreampEnabled: true,
      },
      4
    );
    expect(pkt).toHaveLength(64);
    expect(CMD_SET_DSP_PRO).toBe(0x0f);
    expect(Array.from(pkt.slice(0, 6))).toEqual([0x51, 0x45, 0x0f, 0x1f, 65, 4]);

    const buf = new ArrayBuffer(64);
    const dv = new DataView(buf);
    dv.setUint16(0, WEBHID_MAGIC_16, true);
    dv.setUint8(2, CMD_SET_DYNAMICS);
    dv.setUint8(3, 0xfd);
    dv.setUint8(4, 1);
    dv.setUint8(5, 0x41);
    dv.setUint8(40, 1);
    dv.setUint8(41, 0x5d); // tpdf(1) | log(4) | dynBass(8) | autoPreamp(16) | outputTrim=2(64)
    dv.setUint8(42, 72);
    dv.setUint8(43, 4);

    const ext = decodeInputReport(dv);
    expect(ext.dynamics.oledView).toBe(4);
    expect(ext.dspPro).toEqual({
      tpdfDitherEnabled: true,
      subsonicFilterEnabled: false,
      volTaperLogEnabled: true,
      dynamicBassEnabled: true,
      dynamicBassAmount: 72,
      autoPreampEnabled: true,
      outputTrimLevel: 2,
      toneBassDb: 0,
      toneTrebleDb: 0,
    });
  });

  it('encodes v0.6.0 CMD_SET_DSP_PRO (0x0F) Tone Control bit 0x80 and decodes 0xFD v2 + -18 dB Auto-Preamp', () => {
    const tonePkt = encodeSetDspPro(
      {
        tpdfDitherEnabled: true,
        subsonicFilterEnabled: false,
        volTaperLogEnabled: true,
        dynamicBassEnabled: false,
        dynamicBassAmount: 40,
        autoPreampEnabled: true,
        outputTrimLevel: 1,
        toneBassDb: 3.5,
        toneTrebleDb: -4.5,
      },
      0xff
    );
    const tdv = new DataView(tonePkt.buffer);
    expect(tonePkt).toHaveLength(64);
    expect(tdv.getUint8(2)).toBe(CMD_SET_DSP_PRO);
    // flags: tpdf(0x01) | log(0x04) | autoPreamp(0x10) | trim=1(0x20) | tone(0x80) = 0xB5
    expect(tdv.getUint8(3)).toBe(0xb5);
    expect(tdv.getUint8(4)).toBe(40);
    expect(tdv.getUint8(5)).toBe(0xff);
    expect(tdv.getInt8(12)).toBe(35);
    expect(tdv.getInt8(13)).toBe(-45);

    // Clamping out-of-range tone values to [-6.0, +6.0] dB
    const clampedPkt = encodeSetDspPro({ toneBassDb: 12.0, toneTrebleDb: -15.0 });
    const cdv = new DataView(clampedPkt.buffer);
    expect(cdv.getUint8(3) & 0x80).toBe(0x80);
    expect(cdv.getInt8(12)).toBe(60);
    expect(cdv.getInt8(13)).toBe(-60);

    // Decode 0xFD schema v2 with Tone Control (bytes 44..45) and -18.0 dB Auto-Preamp (byte 39 = 180)
    const buf = new ArrayBuffer(64);
    const dv = new DataView(buf);
    dv.setUint16(0, WEBHID_MAGIC_16, true);
    dv.setUint8(2, CMD_SET_DYNAMICS);
    dv.setUint8(3, 0xfd);
    dv.setUint8(4, 0);
    dv.setUint8(5, 0x41);
    dv.setUint8(39, 180); // -18.0 dB Auto-Preamp ceiling
    dv.setUint8(40, 2); // schema version 2
    dv.setUint8(41, 0x35); // tpdf(1) | log(4) | autoPreamp(16) | trim=1(32)
    dv.setUint8(42, 40);
    dv.setUint8(43, 2);
    dv.setInt8(44, 35); // +3.5 dB Bass
    dv.setInt8(45, -45); // -4.5 dB Treble

    const ext = decodeInputReport(dv);
    expect(ext.kind).toBe('extState');
    expect(ext.dynamics.autoPreampDb).toBeCloseTo(-18.0, 2);
    expect(ext.dynamics.oledView).toBe(2);
    expect(ext.dspPro.toneBassDb).toBeCloseTo(3.5, 2);
    expect(ext.dspPro.toneTrebleDb).toBeCloseTo(-4.5, 2);

    // Values > 180 in byte 39 clamp to -18.0 dB; tone bytes outside [-60, 60] clamp to [-6.0, +6.0] dB
    dv.setUint8(39, 250);
    dv.setInt8(44, 100);
    dv.setInt8(45, -100);
    const extClamped = decodeInputReport(dv);
    expect(extClamped.dynamics.autoPreampDb).toBeCloseTo(-18.0, 2);
    expect(extClamped.dspPro.toneBassDb).toBeCloseTo(6.0, 2);
    expect(extClamped.dspPro.toneTrebleDb).toBeCloseTo(-6.0, 2);
  });

  it('creates and detects 10-Band ISO Graphic EQ layout (31 Hz–16 kHz, Q=1.41)', () => {
    const geq = createGeqBands();
    expect(geq).toHaveLength(10);
    expect(geq.map((b) => b.freq)).toEqual(GEQ_FREQS);
    expect(geq.every((b) => b.type === 1 && b.q === GEQ_DEFAULT_Q && b.gain === 0.0)).toBe(true);
    expect(isGeqBandLayout(geq)).toBe(true);
    expect(isGeqBandLayout(createDefaultBands(5))).toBe(false);
  });

  it('round-trips 8-slot JSON backup payload and preserves legacy v2 single-slot restore', () => {
    const payload = buildFullBackupPayload({
      activeSlotIdx: 2,
      slots: [
        {
          slotIdx: 0,
          name: 'HD 600',
          linkedStereo: true,
          preampDb: -3.5,
          leftBands: createDefaultBands(5),
          rightBands: createDefaultBands(5),
        },
        {
          slotIdx: 1,
          name: 'IE 600',
          linkedStereo: false,
          preampDb: -2.0,
          leftBands: createGeqBands(),
          rightBands: createGeqBands(),
        },
      ],
      dspPro: { toneBassDb: 2.5, toneTrebleDb: -1.5, autoPreampEnabled: true },
    });
    expect(payload.schema).toBe(BACKUP_SCHEMA_V1);
    expect(payload.version).toBe(3);

    const restored = parseFullBackupJson(JSON.stringify(payload));
    expect(restored.kind).toBe('fullBackup');
    expect(restored.activeSlotIdx).toBe(2);
    expect(restored.slots).toHaveLength(2);
    expect(restored.slots[0].name).toBe('HD 600');
    expect(restored.slots[1].leftBands).toHaveLength(10);
    expect(restored.global.dspPro.toneBassDb).toBeCloseTo(2.5, 2);
    expect(restored.global.dspPro.toneTrebleDb).toBeCloseTo(-1.5, 2);

    const legacy = parseFullBackupJson(
      JSON.stringify({
        version: 2,
        linkedStereo: true,
        preampDb: -4.0,
        leftBands: createDefaultBands(3),
      })
    );
    expect(legacy.kind).toBe('singleSlot');
    expect(legacy.preampDb).toBeCloseTo(-4.0, 2);
    expect(legacy.leftBands).toHaveLength(3);
  });

  it('suggests 16-char AutoEQ slot names and computes Auto-Preamp headroom', () => {
    expect(suggestSlotNameFromSource('Sennheiser HD 600 ParametricEQ.txt')).toBe('Sennheiser HD 60');
    expect(suggestSlotNameFromSource('Moondrop_Aria_AutoEQ.txt')).toBe('Moondrop Aria');
    expect(suggestSlotNameFromSource('', '# Sony IER-M9\nFilter 1: ON PK Fc 100 Hz Gain 5.0 dB Q 1.0')).toBe('Sony IER-M9');

    const parsed = parseEqualizerApoText('Filter 1: ON PK Fc 100 Hz Gain 5.5 dB Q 1.0\n');
    expect(parsed.hasExplicitPreamp).toBe(false);
    expect(computeRecommendedPreampDb(parsed.bands, 48000)).toBeLessThanOrEqual(-5.4);
    expect(computeRecommendedPreampDb(parsed.bands, 48000)).toBeGreaterThanOrEqual(-6.0);
  });

  it('matches shared cross-platform golden vectors in docs/protocol/hid_vectors.json', async () => {
    const fs = await import('node:fs');
    const path = await import('node:path');
    const vectorsPath = path.resolve(process.cwd(), '../../docs/protocol/hid_vectors.json');
    const spec = JSON.parse(fs.readFileSync(vectorsPath, 'utf8'));
    const hexToBytes = (hex) => {
      const clean = hex.replace(/\s+/g, '');
      const out = new Uint8Array(clean.length / 2);
      for (let i = 0; i < out.length; i++) out[i] = parseInt(clean.slice(i * 2, i * 2 + 2), 16);
      return out;
    };

    const harm = encodeSetHarmonics({
      bassEnabled: true,
      bassAmount: 60,
      bassFreq: 90,
      exciterEnabled: true,
      exciterMode: 1,
      exciterAmount: 35,
      exciterFreq: 4500,
    });
    const harmExp = hexToBytes(spec.vectors.setHarmonicsTape.prefixHex);
    expect(Array.from(harm.slice(0, harmExp.length))).toEqual(Array.from(harmExp));

    const dyn = encodeDynamicsConfig({
      oledView: 3,
      loudnessMode: 2,
      limiterEnabled: true,
      firEnabled: true,
      autoPreampEnabled: true,
    });
    const dynExp = hexToBytes(spec.vectors.setDynamicsAutoPreamp.prefixHex);
    expect(Array.from(dyn.slice(0, dynExp.length))).toEqual(Array.from(dynExp));

    const pro = encodeSetDspPro(
      {
        tpdfDitherEnabled: true,
        subsonicFilterEnabled: true,
        volTaperLogEnabled: true,
        dynamicBassEnabled: true,
        dynamicBassAmount: 65,
        autoPreampEnabled: true,
      },
      4
    );
    const proExp = hexToBytes(spec.vectors.setDspProFull.prefixHex);
    expect(Array.from(pro.slice(0, proExp.length))).toEqual(Array.from(proExp));

    const proTrim = encodeSetDspPro(
      {
        tpdfDitherEnabled: true,
        subsonicFilterEnabled: true,
        volTaperLogEnabled: true,
        dynamicBassEnabled: true,
        dynamicBassAmount: 65,
        autoPreampEnabled: true,
        outputTrimLevel: 2,
      },
      4
    );
    const proTrimExp = hexToBytes(spec.vectors.setDspProTrim.prefixHex);
    expect(Array.from(proTrim.slice(0, proTrimExp.length))).toEqual(Array.from(proTrimExp));

    const proTone = encodeSetDspPro(
      {
        tpdfDitherEnabled: true,
        subsonicFilterEnabled: false,
        volTaperLogEnabled: true,
        dynamicBassEnabled: false,
        dynamicBassAmount: 40,
        autoPreampEnabled: true,
        outputTrimLevel: 1,
        toneBassDb: 3.5,
        toneTrebleDb: -4.5,
      },
      0xff
    );
    const proToneExp = hexToBytes(spec.vectors.setDspProTone.prefixHex);
    expect(Array.from(proTone.slice(0, proToneExp.length))).toEqual(Array.from(proToneExp));

    const extBytes = hexToBytes(spec.vectors.extStateV050.fullHex);
    expect(extBytes.length).toBe(64);
    const ext = decodeInputReport(new DataView(extBytes.buffer));
    expect(ext.kind).toBe('extState');
    expect(ext.slotIdx).toBe(1);
    expect(ext.slotName).toBe('Studio');
    expect(ext.dynamics.oledView).toBe(4);
    expect(ext.dynamics.autoPreampDb).toBeCloseTo(-4.2, 2);
    expect(ext.dspPro.dynamicBassAmount).toBe(72);
    expect(ext.dspPro.outputTrimLevel).toBe(0);
    expect(ext.harmonics.exciterFreq).toBe(4500);

    const extV060Bytes = hexToBytes(spec.vectors.extStateV060.fullHex);
    expect(extV060Bytes.length).toBe(64);
    const extV060 = decodeInputReport(new DataView(extV060Bytes.buffer));
    expect(extV060.kind).toBe('extState');
    expect(extV060.slotIdx).toBe(2);
    expect(extV060.slotName).toBe('Harman');
    expect(extV060.dynamics.oledView).toBe(2);
    expect(extV060.dynamics.autoPreampDb).toBeCloseTo(-18.0, 2);
    expect(extV060.dspPro.dynamicBassAmount).toBe(40);
    expect(extV060.dspPro.outputTrimLevel).toBe(1);
    expect(extV060.dspPro.toneBassDb).toBeCloseTo(3.5, 2);
    expect(extV060.dspPro.toneTrebleDb).toBeCloseTo(-4.5, 2);

    // Shared 8-slot backup schema parity (docs/protocol/backup_v1_sample.json)
    const backupSamplePath = path.resolve(process.cwd(), '../../docs/protocol/backup_v1_sample.json');
    const parsedSample = parseFullBackupJson(fs.readFileSync(backupSamplePath, 'utf8'));
    expect(parsedSample.kind).toBe('fullBackup');
    expect(parsedSample.activeSlotIdx).toBe(1);
    expect(parsedSample.slots).toHaveLength(2);
    expect(parsedSample.slots[0].name).toBe('HD 600');
    expect(isGeqBandLayout(parsedSample.slots[1].leftBands)).toBe(true);
    expect(parsedSample.global.harmonics.bassAmount).toBe(55);
    expect(parsedSample.global.harmonics.exciterFreq).toBe(4500);
    expect(parsedSample.global.dspPro.dynamicBassAmount).toBe(60);
    expect(parsedSample.global.dspPro.toneBassDb).toBeCloseTo(2.5, 2);
    expect(parsedSample.global.dspPro.toneTrebleDb).toBeCloseTo(-1.5, 2);

    // Android-keyed field aliases (*Pct / *Hz) normalize cleanly in WebHID
    const androidKeyed = parseFullBackupJson(
      JSON.stringify({
        schema: BACKUP_SCHEMA_V1,
        version: 3,
        activeSlotIdx: 0,
        global: {
          harmonics: {
            bassEnabled: true,
            bassAmountPct: 68,
            bassFreqHz: 95,
            exciterEnabled: true,
            exciterMode: 2,
            exciterAmountPct: 44,
            exciterFreqHz: 5200,
          },
          dspPro: {
            dynamicBassEnabled: true,
            dynamicBassAmountPct: 77,
            toneBassDb: 1.5,
            toneTrebleDb: -2.0,
          },
        },
        slots: [{ slotIdx: 0, name: 'Android', leftBands: createDefaultBands(3) }],
      })
    );
    expect(androidKeyed.global.harmonics.bassAmount).toBe(68);
    expect(androidKeyed.global.harmonics.bassFreq).toBe(95);
    expect(androidKeyed.global.harmonics.exciterAmount).toBe(44);
    expect(androidKeyed.global.harmonics.exciterFreq).toBe(5200);
    expect(androidKeyed.global.dspPro.dynamicBassAmount).toBe(77);
  });

  it('encodes remaining HID commands (0x01, 0x03..0x0C, 0x0D, 0x13, 0x14 clear) and truncates UTF-8 slot names cleanly', () => {
    const getPkt = encodeGetBand(SUB_MIXER, CH_RIGHT);
    expect(getPkt[2]).toBe(CMD_GET_ACTIVE_PROFILE);
    expect(getPkt[3]).toBe(SUB_MIXER);
    expect(getPkt[13]).toBe(CH_RIGHT);

    const cntPkt = encodeSetBandCount(8, CH_LEFT);
    expect(cntPkt[2]).toBe(CMD_SET_BAND_COUNT);
    expect(cntPkt[3]).toBe(8);
    expect(cntPkt[13]).toBe(CH_LEFT);

    const prePkt = encodePreampLive(-6.5);
    expect(prePkt[2]).toBe(CMD_SET_PREAMP_LIVE);
    expect(new DataView(prePkt.buffer).getInt16(8, true)).toBe(-65);

    const selPkt = encodeSelectProfile(99);
    expect(selPkt[2]).toBe(CMD_SELECT_PROFILE);
    expect(selPkt[3]).toBe(7);

    const savePkt = encodeSaveToPreset();
    expect(savePkt[2]).toBe(CMD_SAVE_TO_PRESET);

    const abPkt = encodeAbBypass(true);
    expect(abPkt[2]).toBe(CMD_SET_AB_BYPASS);
    expect(abPkt[3]).toBe(1);

    const dmPkt = encodeDualMonoMode(false);
    expect(dmPkt[2]).toBe(CMD_SET_DUAL_MONO);
    expect(dmPkt[3]).toBe(0);

    const pwrPkt = encodePowerConfig(45, 180);
    const pwrDv = new DataView(pwrPkt.buffer);
    expect(pwrPkt[2]).toBe(CMD_SET_POWER_CFG);
    expect(pwrDv.getUint16(6, true)).toBe(45);
    expect(pwrDv.getUint16(10, true)).toBe(180);

    const rstPkt = encodeFactoryResetSlot(4);
    expect(rstPkt[2]).toBe(CMD_FACTORY_RESET_SLOT);
    expect(rstPkt[3]).toBe(4);

    const clearFir = encodeFirChunkPackets(CH_LINKED, [], true);
    expect(clearFir).toHaveLength(1);
    expect(clearFir[0][2]).toBe(CMD_UPLOAD_FIR_CHUNK);
    expect(clearFir[0][4]).toBe(0);
    expect(clearFir[0][5]).toBe(1);

    // Multi-byte UTF-8 boundary check: 5 × 3-byte chars = 15 bytes (6th 3-byte char would be 18 > 16)
    const utf8Safe = truncateUtf8('スタジオ音質テスト', 16);
    expect(new TextEncoder().encode(utf8Safe).length).toBeLessThanOrEqual(16);
    expect(utf8Safe).toBe('スタジオ音');
    const renPkt = encodeRenameSlot(2, 'スタジオ音質テスト');
    const nulIdx = renPkt.subarray(12, 28).indexOf(0);
    const decodedSlot = new TextDecoder('utf-8', { fatal: true }).decode(
      renPkt.subarray(12, nulIdx >= 0 ? 12 + nulIdx : 28)
    );
    expect(decodedSlot).toBe('スタジオ音');
  });

  it('validates 0x13 mixer decode bounds, NaN matrix sanitization, and 0xFD sub-tag filtering', () => {
    const mixPkt = encodeMixerConfig({
      mode: 5,
      balance: -20,
      widthPct: 135,
      crossfeedLevel: 3,
      customMatrix: [0.85, NaN, -9.0, 0.95],
    });
    expect(mixPkt[2]).toBe(CMD_SET_MIXER);
    const decoded = decodeInputReport(new DataView(mixPkt.buffer));
    expect(decoded.kind).toBe('mixer');
    expect(decoded.mixer.mode).toBe(5);
    expect(decoded.mixer.balance).toBe(-20);
    expect(decoded.mixer.widthPct).toBe(135);
    expect(decoded.mixer.crossfeedLevel).toBe(3);
    expect(decoded.mixer.customMatrix[0]).toBeCloseTo(0.85, 4);
    expect(decoded.mixer.customMatrix[1]).toBe(0.0);
    expect(decoded.mixer.customMatrix[2]).toBe(-4.0);
    expect(decoded.mixer.customMatrix[3]).toBeCloseTo(0.95, 4);

    // Short 26-byte mixer buffer (< 28 bytes needed for 4 floats) must return null instead of throwing RangeError
    expect(decodeInputReport(new DataView(mixPkt.buffer, 0, 26))).toBeNull();

    // Outbound-shaped 0x0B packet without 0xFD sub-tag at byte 3 must be ignored
    const nonExt = new ArrayBuffer(64);
    const ndv = new DataView(nonExt);
    ndv.setUint16(0, WEBHID_MAGIC_16, true);
    ndv.setUint8(2, CMD_SET_DYNAMICS);
    ndv.setUint8(3, 0x02);
    expect(decodeInputReport(ndv)).toBeNull();
  });

  it('handles clamp() edge cases, sanitizeImportedBands nulls, WAVE_FORMAT_EXTENSIBLE float32 WAV, and commented FIR text', () => {
    expect(clamp(NaN, -24, 12)).toBe(-24);
    expect(clamp(Infinity, -24, 12)).toBe(-24);
    expect(clamp('', 20, 20000)).toBe(20);
    expect(clamp(null, -12, 0)).toBe(-12);
    expect(clamp('6.5', -24, 12)).toBe(6.5);

    const bands = sanitizeImportedBands([
      null,
      'bad',
      { type: 0, freq: 120, gain: 0, q: 1.2 },
      { type: 99, freq: 50000, gain: 30, q: -1 },
    ]);
    expect(bands).toHaveLength(2);
    expect(bands[0]).toEqual({ type: 0, freq: 120, gain: 0, q: 1.2 });
    expect(bands[1]).toEqual({ type: 7, freq: 20000, gain: 12, q: 0.1 });
    expect(sanitizeImportedBands([null, undefined])).toBeNull();

    // Commented .txt FIR
    const commentedTxt = new TextEncoder().encode(
      '# REW Impulse Export 48kHz\n0.5, -0.25 // first two taps\n0.125 # tail\n'
    ).buffer;
    expect(parseFirFileBuffer('rew_ir.txt', commentedTxt)).toEqual([0.5, -0.25, 0.125]);

    // WAVE_FORMAT_EXTENSIBLE (0xFFFE, 40-byte fmt chunk, SubFormat = 0x0003 IEEE float32) with opaque SAF filename
    const extWav = new ArrayBuffer(12 + 48 + 8 + 8);
    const wdv = new DataView(extWav);
    [0x52, 0x49, 0x46, 0x46].forEach((b, i) => wdv.setUint8(i, b));
    wdv.setUint32(4, extWav.byteLength - 8, true);
    [0x57, 0x41, 0x56, 0x45, 0x66, 0x6d, 0x74, 0x20].forEach((b, i) => wdv.setUint8(8 + i, b));
    wdv.setUint32(16, 40, true); // extensible fmt size = 40
    wdv.setUint16(20, 0xfffe, true); // WAVE_FORMAT_EXTENSIBLE
    wdv.setUint16(22, 1, true); // mono
    wdv.setUint16(34, 32, true); // 32-bit
    wdv.setUint16(36, 22, true); // cbSize = 22
    wdv.setUint16(44, 0x0003, true); // SubFormat GUID prefix: IEEE float
    [0x64, 0x61, 0x74, 0x61].forEach((b, i) => wdv.setUint8(60 + i, b));
    wdv.setUint32(64, 8, true);
    wdv.setFloat32(68, 0.75, true);
    wdv.setFloat32(72, -0.125, true);

    const extTaps = parseFirFileBuffer('document:100004921', extWav);
    expect(extTaps).toHaveLength(2);
    expect(extTaps[0]).toBeCloseTo(0.75, 5);
    expect(extTaps[1]).toBeCloseTo(-0.125, 5);
  });

  it('encodes Debug Suite 0x70..0x74 commands and decodes 0xFC probe, telemetry, log, and unknown future subtypes', () => {
    const probePkt = encodeDebugProbe();
    expect(probePkt).toHaveLength(64);
    expect(new DataView(probePkt.buffer).getUint8(2)).toBe(CMD_DEBUG_PROBE);

    const telemPkt = encodeDebugTelemetry(1, 20, true);
    const tdv = new DataView(telemPkt.buffer);
    expect(tdv.getUint8(2)).toBe(CMD_DEBUG_TELEMETRY);
    expect(tdv.getUint8(3)).toBe(1);
    expect(tdv.getUint8(4)).toBe(10); // clamped max rate
    expect(tdv.getUint8(5)).toBe(1);

    const tonePkt = encodeDebugTone(2, 1, 60, 8);
    const tndv = new DataView(tonePkt.buffer);
    expect(tndv.getUint8(2)).toBe(CMD_DEBUG_TONE);
    expect(tndv.getUint8(3)).toBe(2);
    expect(tndv.getUint8(4)).toBe(3); // clamped ear-safety floor -3 dBFS
    expect(tndv.getUint16(6, true)).toBe(60);
    expect(tndv.getInt16(8, true)).toBe(80);

    const logPkt = encodeDebugLogCtrl(true, 3, true);
    const ldv = new DataView(logPkt.buffer);
    expect(ldv.getUint8(2)).toBe(CMD_DEBUG_LOG_CTRL);
    expect(ldv.getUint8(3)).toBe(1);
    expect(ldv.getUint8(5)).toBe(1);

    const bootPkt = encodeDebugBootloader();
    const bdv = new DataView(bootPkt.buffer);
    expect(bdv.getUint8(2)).toBe(CMD_DEBUG_BOOTLOADER);
    expect(bdv.getUint8(3)).toBe(1);
    expect(bdv.getUint32(12, true)).toBe(DEBUG_BOOTLOADER_MAGIC);

    // Decode 0xFC Probe Response
    const pBuf = new ArrayBuffer(64);
    const pdv = new DataView(pBuf);
    pdv.setUint16(0, WEBHID_MAGIC_16, true);
    pdv.setUint8(2, CMD_DEBUG_PROBE);
    pdv.setUint8(3, SUB_DEBUG);
    pdv.setUint8(4, DEBUG_SUB_PROBE_RESP);
    pdv.setUint8(5, 0x10);
    pdv.setUint16(6, 0x000f, true);
    pdv.setUint8(8, 4); // ESP_RST_PANIC
    pdv.setUint8(9, 0x09); // telem active + crashDetected
    pdv.setUint16(10, 7, true);
    new Uint8Array(pBuf, 12, 8).set(new TextEncoder().encode('deadbeef'));
    new Uint8Array(pBuf, 20, 7).set(new TextEncoder().encode('0.5.3-d'));
    pdv.setUint32(28, 1234, true);

    const probe = decodeInputReport(pdv);
    expect(probe.kind).toBe('debugProbe');
    expect(probe.protoMajor).toBe(1);
    expect(probe.capMask).toBe(0x000f);
    expect(probe.crashDetected).toBe(true);
    expect(probe.bootCount).toBe(7);
    expect(probe.fwGitSha).toBe('deadbeef');
    expect(probe.fwVersion).toBe('0.5.3-d');
    expect(probe.uptimeSec).toBe(1234);

    // Decode 0xFC Telemetry
    const mBuf = new ArrayBuffer(64);
    const mdv = new DataView(mBuf);
    mdv.setUint16(0, WEBHID_MAGIC_16, true);
    mdv.setUint8(2, CMD_DEBUG_TELEMETRY);
    mdv.setUint8(3, SUB_DEBUG);
    mdv.setUint8(4, DEBUG_SUB_TELEMETRY);
    mdv.setUint8(5, 0x10);
    mdv.setUint16(6, 425, true);
    mdv.setUint16(8, 425, true);
    mdv.setUint16(10, 780, true);
    mdv.setUint16(12, 1000, true);
    mdv.setUint32(14, 3, true);
    mdv.setUint32(18, 2, true);
    mdv.setUint32(22, 9, true);
    mdv.setUint32(26, 131072, true);
    mdv.setUint16(30, 3200, true);
    mdv.setUint16(32, 2400, true);
    mdv.setUint32(34, 48000, true);
    mdv.setUint8(38, 1);
    mdv.setUint8(39, 0);
    mdv.setUint16(40, 60, true);

    const telem = decodeInputReport(mdv);
    expect(telem.kind).toBe('debugTelemetry');
    expect(telem.cpuLoadPct).toBeCloseTo(42.5, 1);
    expect(telem.peakBlockUs).toBe(780);
    expect(telem.underrunCount).toBe(3);
    expect(telem.freeHeapBytes).toBe(131072);
    expect(telem.toneFreqHz).toBe(60);

    // Decode 0xFC Log Chunk
    const gBuf = new ArrayBuffer(64);
    const gdv = new DataView(gBuf);
    gdv.setUint16(0, WEBHID_MAGIC_16, true);
    gdv.setUint8(2, CMD_DEBUG_LOG_CTRL);
    gdv.setUint8(3, SUB_DEBUG);
    gdv.setUint8(4, DEBUG_SUB_LOG_CHUNK);
    gdv.setUint8(5, 0x10);
    gdv.setUint8(6, 11);
    const msg = new TextEncoder().encode('I (12) DSP: ok\n');
    gdv.setUint8(7, msg.length);
    gdv.setUint8(8, 0);
    new Uint8Array(gBuf, 9, msg.length).set(msg);

    const logChunk = decodeInputReport(gdv);
    expect(logChunk.kind).toBe('debugLog');
    expect(logChunk.seq).toBe(11);
    expect(logChunk.text).toBe('I (12) DSP: ok\n');

    // Forward-compat: unknown future 0xFC subType safely returns null
    const fBuf = new ArrayBuffer(64);
    const fdv = new DataView(fBuf);
    fdv.setUint16(0, WEBHID_MAGIC_16, true);
    fdv.setUint8(2, 0x7f);
    fdv.setUint8(3, SUB_DEBUG);
    fdv.setUint8(4, 0x99);
    expect(decodeInputReport(fdv)).toBeNull();
  });

  it('builds unified Debug Suite JSON bundle including current DSP parameters', () => {
    const bundle = buildDebugReportBundle({
      connected: true,
      sampleRateHz: 48000,
      activeSlotIdx: 1,
      slotNames: ['Flat', 'BassLab'],
      abBypass: false,
      linkedStereo: true,
      preampDb: -4.5,
      leftBands: [{ type: 2, freq: 80, gain: 4.5, q: 0.71 }],
      rightBands: [{ type: 2, freq: 80, gain: 4.5, q: 0.71 }],
      harmonics: {
        bassEnabled: true,
        bassAmount: 40,
        bassFreq: 85,
        exciterEnabled: true,
        exciterMode: 1,
        exciterAmount: 30,
        exciterFreq: 3500,
      },
      debugState: {
        fwDebugSupported: true,
        fwLogs: 'I (100) DEBUG_SUITE: ok\n',
        telemetry: { cpuLoadPct: 72.0, avgBlockUs: 720, budgetUs: 1000 },
      },
      exportedAt: '2026-12-10T00:00:00.000Z',
    });

    expect(bundle.client).toBe('ASCENDANCE WebHID Debug Suite');
    expect(bundle.activeSlot).toBe(1);
    expect(bundle.parameters.slotName).toContain('BassLab');
    expect(bundle.parameters.preampDb).toBe(-4.5);
    expect(bundle.parameters.linkedStereo).toBe(true);
    expect(bundle.parameters.leftBands).toHaveLength(1);
    expect(bundle.parameters.leftBands[0].freq).toBe(80);
    expect(bundle.parameters.harmonics.exciterModeLabel).toBe('Tape');
    expect(bundle.fwLogs).toContain('DEBUG_SUITE');
  });

  it('requires both toneBassDb and toneTrebleDb to set bit 0x80 in encodeSetDspPro()', () => {
    const bassOnly = encodeSetDspPro({ toneBassDb: 2.0 });
    expect(bassOnly[3] & 0x80).toBe(0);
    expect(bassOnly[12]).toBe(0);
    expect(bassOnly[13]).toBe(0);

    const trebleOnly = encodeSetDspPro({ toneTrebleDb: -1.5 });
    expect(trebleOnly[3] & 0x80).toBe(0);
    expect(trebleOnly[12]).toBe(0);
    expect(trebleOnly[13]).toBe(0);

    const both = encodeSetDspPro({ toneBassDb: 2.0, toneTrebleDb: -1.5 });
    const dv = new DataView(both.buffer);
    expect(both[3] & 0x80).toBe(0x80);
    expect(dv.getInt8(12)).toBe(20);
    expect(dv.getInt8(13)).toBe(-15);
  });

  it('restores docs/protocol/backup_v1_sample.json cleanly in connected and offline modes', async () => {
    const fs = await import('node:fs');
    const path = await import('node:path');
    const samplePath = path.resolve(process.cwd(), '../../docs/protocol/backup_v1_sample.json');
    const parsed = parseFullBackupJson(fs.readFileSync(samplePath, 'utf8'));

    // Connected restore: verifies 0x0C power config and final 0x04(slot=1) -> 0x05 -> fetchAllSlotState order
    const sentPackets = [];
    const callOrder = [];
    let slotNames = Array.from({ length: 8 }, (_, i) => `Slot ${i + 1}`);
    let mixerState = null;
    let dynamicsState = null;
    let harmonicsState = null;
    let dspProState = null;
    let cleanArg = null;

    await restoreParsedBackup({
      parsed,
      connected: true,
      sendReport: async (pkt) => {
        sentPackets.push(pkt);
        callOrder.push(`send:${pkt[2]}`);
      },
      fetchAllSlotState: async () => {
        callOrder.push('fetchAllSlotState');
      },
      pushProfileToDac: async () => {
        callOrder.push('pushProfileToDac');
      },
      setSlotNames: (updater) => {
        slotNames = updater(slotNames);
      },
      setMixer: (m) => {
        mixerState = m;
      },
      setDynamics: (d) => {
        dynamicsState = d;
      },
      setHarmonics: (h) => {
        harmonicsState = h;
      },
      setDspPro: (p) => {
        dspProState = p;
      },
      setActiveSlotIdx: () => {},
      setLinkedStereo: () => {},
      setSelectedChannel: () => {},
      setPreampDb: () => {},
      setLeftBands: () => {},
      setRightBands: () => {},
      onMarkClean: (flag) => {
        cleanArg = flag;
      },
      delayFn: async (ms) => {
        callOrder.push(`delay:${ms}`);
      },
    });

    expect(slotNames[0]).toBe('HD 600');
    expect(slotNames[1]).toBe('GEQ Studio');
    expect(mixerState?.mode).toBe(4);
    expect(dynamicsState?.autoMuteSec).toBe(15);
    expect(harmonicsState?.bassAmount).toBe(55);
    expect(dspProState?.toneBassDb).toBeCloseTo(2.5, 2);
    expect(cleanArg).toBe(true);

    const powerPkt = sentPackets.find((p) => p[2] === CMD_SET_POWER_CFG);
    expect(powerPkt).toBeDefined();
    const powerDv = new DataView(powerPkt.buffer);
    expect(powerDv.getUint16(6, true)).toBe(15);
    expect(powerDv.getUint16(10, true)).toBe(90);

    const selectSlot1Idx = callOrder.reduce(
      (last, ev, idx) =>
        ev === `send:${CMD_SELECT_PROFILE}` &&
        sentPackets[callOrder.slice(0, idx + 1).filter((e) => e.startsWith('send:')).length - 1][3] === 1
          ? idx
          : last,
      -1
    );
    const finalSelectIdx = callOrder.lastIndexOf(`send:${CMD_SELECT_PROFILE}`);
    const finalSaveIdx = callOrder.lastIndexOf(`send:${CMD_SAVE_TO_PRESET}`);
    const fetchIdx = callOrder.lastIndexOf('fetchAllSlotState');

    expect(selectSlot1Idx).toBe(finalSelectIdx);
    expect(finalSelectIdx).toBeGreaterThan(-1);
    expect(finalSaveIdx).toBeGreaterThan(finalSelectIdx);
    expect(callOrder[finalSaveIdx + 1]).toBe('delay:40');
    expect(fetchIdx).toBeGreaterThan(finalSaveIdx + 1);

    // Offline restore: loads activeSlotIdx (1) and GEQ Studio bands without sending HID reports
    const offlineSent = [];
    let offlineSlotIdx = -1;
    let offlineLinked = true;
    let offlineCh = -1;
    let offlinePreamp = 0;
    let offlineLeft = [];
    let offlineRight = [];
    let offlineClean = null;

    await restoreParsedBackup({
      parsed,
      connected: false,
      sendReport: async (pkt) => offlineSent.push(pkt),
      fetchAllSlotState: async () => {
        throw new Error('should not fetch when offline');
      },
      pushProfileToDac: async () => {
        throw new Error('should not push when offline');
      },
      setSlotNames: () => {},
      setMixer: () => {},
      setDynamics: () => {},
      setHarmonics: () => {},
      setDspPro: () => {},
      setActiveSlotIdx: (idx) => {
        offlineSlotIdx = idx;
      },
      setLinkedStereo: (linked) => {
        offlineLinked = linked;
      },
      setSelectedChannel: (ch) => {
        offlineCh = ch;
      },
      setPreampDb: (db) => {
        offlinePreamp = db;
      },
      setLeftBands: (b) => {
        offlineLeft = b;
      },
      setRightBands: (b) => {
        offlineRight = b;
      },
      onMarkClean: (flag) => {
        offlineClean = flag;
      },
      delayFn: async () => {},
    });

    expect(offlineSent).toHaveLength(0);
    expect(offlineSlotIdx).toBe(1);
    expect(offlineLinked).toBe(false);
    expect(offlineCh).toBe(CH_LEFT);
    expect(offlinePreamp).toBeCloseTo(-2.0, 2);
    expect(isGeqBandLayout(offlineLeft)).toBe(true);
    expect(isGeqBandLayout(offlineRight)).toBe(true);
    expect(offlineClean).toBe(true);

    // Offline fallback: when activeSlotIdx is absent from slots, falls back to slots[0]
    let fallbackSlotIdx = -1;
    let fallbackLinked = false;
    let fallbackCh = -1;
    let fallbackPreamp = 0;
    let fallbackLeft = [];

    await restoreParsedBackup({
      parsed: { ...parsed, activeSlotIdx: 5 },
      connected: false,
      sendReport: async () => {},
      fetchAllSlotState: async () => {},
      pushProfileToDac: async () => {},
      setSlotNames: () => {},
      setMixer: () => {},
      setDynamics: () => {},
      setHarmonics: () => {},
      setDspPro: () => {},
      setActiveSlotIdx: (idx) => {
        fallbackSlotIdx = idx;
      },
      setLinkedStereo: (linked) => {
        fallbackLinked = linked;
      },
      setSelectedChannel: (ch) => {
        fallbackCh = ch;
      },
      setPreampDb: (db) => {
        fallbackPreamp = db;
      },
      setLeftBands: (b) => {
        fallbackLeft = b;
      },
      setRightBands: () => {},
      onMarkClean: () => {},
      delayFn: async () => {},
    });

    expect(fallbackSlotIdx).toBe(0);
    expect(fallbackLinked).toBe(true);
    expect(fallbackCh).toBe(CH_LINKED);
    expect(fallbackPreamp).toBeCloseTo(-3.5, 2);
    expect(fallbackLeft).toHaveLength(2);
    expect(fallbackLeft[0].freq).toBe(80);
  });

  it('classifies 0xFD preset-switch resync transitions without redundant or overlapping syncs', () => {
    expect(
      classifyExtStateResync({ prevSlot: 0, nextSlot: 2, backupBusy: false, resyncInFlight: false })
    ).toBe('sync');
    expect(
      classifyExtStateResync({ prevSlot: 0, nextSlot: 2, backupBusy: false, resyncInFlight: true })
    ).toBe('queue');
    expect(
      classifyExtStateResync({ prevSlot: 0, nextSlot: 2, backupBusy: true, resyncInFlight: false })
    ).toBe('none');
    expect(
      classifyExtStateResync({ prevSlot: 3, nextSlot: 3, backupBusy: false, resyncInFlight: false })
    ).toBe('none');
    expect(classifyExtStateResync({ prevSlot: 0, nextSlot: -1 })).toBe('none');
    expect(classifyExtStateResync({ prevSlot: 0, nextSlot: 8 })).toBe('none');
    expect(classifyExtStateResync({ prevSlot: 0, nextSlot: 2.5 })).toBe('none');
    expect(classifyExtStateResync({ prevSlot: 0, nextSlot: '2' })).toBe('none');
    expect(classifyExtStateResync({ prevSlot: 0, nextSlot: NaN })).toBe('none');
  });

  it('sanitizes dynamics bounds, truncates backup slot indices, and rejects invalid/non-object sections', () => {
    expect(sanitizeDynamicsConfig(null)).toEqual({
      limiterEnabled: true,
      autoPreampEnabled: false,
      autoPreampDb: 0.0,
      loudnessMode: 0,
      firEnabled: false,
      oledView: 0,
      autoMuteSec: 10,
      oledDimSec: 60,
      firTapsL: 0,
      firTapsR: 0,
      firMaxTaps: 256,
    });
    expect(sanitizeDynamicsConfig(['bad'])).toEqual(sanitizeDynamicsConfig(undefined));

    const clampedDyn = sanitizeDynamicsConfig({
      limiterEnabled: false,
      autoPreampEnabled: true,
      autoPreampDb: -30,
      loudnessMode: 1.9,
      firEnabled: true,
      oledView: 9,
      autoMuteSec: 9999,
      oledDimSec: 45.9,
      firTapsL: 512,
      firTapsR: -3,
      firMaxTaps: 64,
    });
    expect(clampedDyn).toEqual({
      limiterEnabled: false,
      autoPreampEnabled: true,
      autoPreampDb: -18.0,
      loudnessMode: 1,
      firEnabled: true,
      oledView: 4,
      autoMuteSec: 3600,
      oledDimSec: 45,
      firTapsL: 256,
      firTapsR: 0,
      firMaxTaps: 128,
    });

    const fallbackDyn = sanitizeDynamicsConfig({
      autoPreampDb: '',
      loudnessMode: true,
      oledView: ' ',
      autoMuteSec: NaN,
      oledDimSec: Infinity,
      firTapsL: null,
      firTapsR: false,
      firMaxTaps: 'bad',
    });
    expect(fallbackDyn.autoPreampDb).toBe(0.0);
    expect(fallbackDyn.loudnessMode).toBe(0);
    expect(fallbackDyn.oledView).toBe(0);
    expect(fallbackDyn.autoMuteSec).toBe(10);
    expect(fallbackDyn.oledDimSec).toBe(60);
    expect(fallbackDyn.firTapsL).toBe(0);
    expect(fallbackDyn.firTapsR).toBe(0);
    expect(fallbackDyn.firMaxTaps).toBe(256);

    const parsed = parseFullBackupJson(
      JSON.stringify({
        activeSlotIdx: 2.9,
        global: {
          mixer: ['not', 'an', 'object'],
          dynamics: 'not-an-object',
          harmonics: 42,
          dspPro: [],
        },
        slots: [
          'skip-non-object',
          { slotIdx: 1.8, name: 'Truncated', leftBands: createDefaultBands(3) },
          { slotIdx: '', name: 'EmptyIdx', leftBands: createDefaultBands(3) },
          { slotIdx: true, name: 'BoolIdx', leftBands: createDefaultBands(3) },
        ],
      })
    );
    expect(parsed.activeSlotIdx).toBe(2);
    expect(parsed.slots).toHaveLength(3);
    expect(parsed.slots[0].slotIdx).toBe(1);
    expect(parsed.slots[1].slotIdx).toBe(2);
    expect(parsed.slots[2].slotIdx).toBe(3);
    expect(parsed.global.mixer).toBeNull();
    expect(parsed.global.dynamics).toBeNull();
    expect(parsed.global.harmonics).toBeNull();
    expect(parsed.global.dspPro).toBeNull();

    const parsedHarmPro = parseFullBackupJson(
      JSON.stringify({
        activeSlotIdx: '',
        global: {
          harmonics: {
            bassEnabled: 1,
            exciterEnabled: 0,
            exciterMode: 1.9,
            bassAmount: '',
            exciterFreq: 99999,
          },
          dspPro: {
            tpdfDitherEnabled: false,
            outputTrimLevel: 2.8,
            dynamicBassAmount: 150,
            toneBassDb: 9.0,
            toneTrebleDb: -10.0,
          },
        },
        slots: [{ slotIdx: 0, leftBands: createDefaultBands(3) }],
      })
    );
    expect(parsedHarmPro.activeSlotIdx).toBe(0);
    expect(parsedHarmPro.global.harmonics.bassEnabled).toBe(true);
    expect(parsedHarmPro.global.harmonics.exciterEnabled).toBe(false);
    expect(parsedHarmPro.global.harmonics.exciterMode).toBe(1);
    expect(parsedHarmPro.global.harmonics.bassAmount).toBe(40);
    expect(parsedHarmPro.global.harmonics.exciterFreq).toBe(8000);
    expect(parsedHarmPro.global.dspPro.outputTrimLevel).toBe(2);
    expect(parsedHarmPro.global.dspPro.dynamicBassAmount).toBe(100);
    expect(parsedHarmPro.global.dspPro.toneBassDb).toBe(6.0);
    expect(parsedHarmPro.global.dspPro.toneTrebleDb).toBe(-6.0);
  });

  it('sanitizes unvalidated dynamics and fractional slot indices inside restoreParsedBackup()', async () => {
    const sent = [];
    let dynOut = null;
    let activeOut = -1;
    await restoreParsedBackup({
      parsed: {
        activeSlotIdx: 2.9,
        slots: [
          {
            slotIdx: 2.7,
            name: 'Direct',
            linkedStereo: true,
            preampDb: -1.0,
            leftBands: createDefaultBands(3),
            rightBands: createDefaultBands(3),
          },
        ],
        global: {
          dynamics: {
            oledView: 9,
            loudnessMode: 5,
            autoMuteSec: 9999,
            oledDimSec: '',
            limiterEnabled: false,
          },
        },
      },
      connected: true,
      sendReport: async (pkt) => sent.push(pkt),
      fetchAllSlotState: async () => {},
      pushProfileToDac: async () => {},
      setSlotNames: () => {},
      setMixer: () => {},
      setDynamics: (d) => {
        dynOut = d;
      },
      setHarmonics: () => {},
      setDspPro: () => {},
      setActiveSlotIdx: (i) => {
        activeOut = i;
      },
      setLinkedStereo: () => {},
      setSelectedChannel: () => {},
      setPreampDb: () => {},
      setLeftBands: () => {},
      setRightBands: () => {},
      onMarkClean: () => {},
      delayFn: async () => {},
    });

    expect(dynOut).toEqual({
      limiterEnabled: false,
      autoPreampEnabled: false,
      autoPreampDb: 0.0,
      loudnessMode: 2,
      firEnabled: false,
      oledView: 4,
      autoMuteSec: 3600,
      oledDimSec: 60,
      firTapsL: 0,
      firTapsR: 0,
      firMaxTaps: 256,
    });
    const powerPkt = sent.find((p) => p[2] === CMD_SET_POWER_CFG);
    const powerDv = new DataView(powerPkt.buffer);
    expect(powerDv.getUint16(6, true)).toBe(3600);
    expect(powerDv.getUint16(10, true)).toBe(60);
    const selectPkts = sent.filter((p) => p[2] === CMD_SELECT_PROFILE);
    expect(selectPkts.every((p) => p[3] === 2)).toBe(true);
    expect(activeOut).toBe(-1);
  });
});
