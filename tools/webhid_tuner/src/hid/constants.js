import { clamp } from '../dsp/biquad.js';

export const WEBHID_MAGIC_16 = 0x4551; // "EQ"
export const CMD_GET_ACTIVE_PROFILE = 0x01;
export const CMD_SET_BAND_LIVE = 0x02;
export const CMD_SET_PREAMP_LIVE = 0x03;
export const CMD_SELECT_PROFILE = 0x04;
export const CMD_SAVE_TO_PRESET = 0x05;
export const CMD_RESET_TO_PRESET = 0x06;
export const CMD_SET_BAND_COUNT = 0x07;
export const CMD_SET_AB_BYPASS = 0x08;
export const CMD_SET_DUAL_MONO = 0x09;
export const CMD_RENAME_SLOT = 0x0a;
export const CMD_SET_DYNAMICS = 0x0b;
export const CMD_SET_POWER_CFG = 0x0c;
export const CMD_FACTORY_RESET_SLOT = 0x0d;
export const CMD_SET_HARMONICS = 0x0e;
export const CMD_SET_DSP_PRO = 0x0f;
export const CMD_SET_MIXER = 0x13;
export const CMD_UPLOAD_FIR_CHUNK = 0x14;

export const CMD_DEBUG_PROBE = 0x70;
export const CMD_DEBUG_TELEMETRY = 0x71;
export const CMD_DEBUG_TONE = 0x72;
export const CMD_DEBUG_LOG_CTRL = 0x73;
export const CMD_DEBUG_BOOTLOADER = 0x74;

export const SUB_DEBUG = 0xfc;
export const SUB_EXT_STATE = 0xfd;
export const SUB_MIXER = 0xfe;

export const DEBUG_SUB_PROBE_RESP = 0x01;
export const DEBUG_SUB_TELEMETRY = 0x02;
export const DEBUG_SUB_LOG_CHUNK = 0x03;

export const DEBUG_CAP_PROFILER = 0x0001;
export const DEBUG_CAP_TONE_GEN = 0x0002;
export const DEBUG_CAP_LOG_STREAM = 0x0004;
export const DEBUG_CAP_BOOTLOADER = 0x0008;
export const DEBUG_BOOTLOADER_MAGIC = 0xb00710ad;

export const CH_LINKED = 0;
export const CH_LEFT = 1;
export const CH_RIGHT = 2;

export const EXCITER_MODES = ['Tube Warmth', 'Tape', 'Air Sheen'];

export const DEFAULT_MIXER = {
  mode: 0,
  balance: 0,
  widthPct: 100,
  crossfeedLevel: 0,
  customMatrix: [1.0, 0.0, 0.0, 1.0],
};

export const DEFAULT_DYNAMICS = {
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
};

export const DEFAULT_HARMONICS = {
  bassEnabled: false,
  bassAmount: 40,
  bassFreq: 90,
  exciterEnabled: false,
  exciterMode: 0,
  exciterAmount: 30,
  exciterFreq: 4500,
};

export const DEFAULT_DSP_PRO = {
  tpdfDitherEnabled: true,
  subsonicFilterEnabled: false,
  volTaperLogEnabled: false,
  dynamicBassEnabled: false,
  dynamicBassAmount: 40,
  autoPreampEnabled: false,
  outputTrimLevel: 0,
  toneBassDb: 0.0,
  toneTrebleDb: 0.0,
};

export function defaultSlotNames() {
  return Array.from({ length: 8 }, (_, i) => `Slot ${i + 1}`);
}

export function formatSlotOptionLabel(i, rawName) {
  const defName = `Slot ${i + 1}`;
  const name = (rawName || '').trim() || defName;
  return name === defName ? name : `${i + 1}: ${name}`;
}

export function makeReport() {
  const buffer = new ArrayBuffer(64);
  const view = new DataView(buffer);
  view.setUint16(0, WEBHID_MAGIC_16, true);
  return { buffer, view };
}

export function truncateUtf8(str, maxBytes = 16) {
  const enc = new TextEncoder();
  let out = '';
  let used = 0;
  for (const ch of String(str || '').trim()) {
    const bLen = enc.encode(ch).length;
    if (used + bLen > maxBytes) break;
    out += ch;
    used += bLen;
  }
  return out;
}

export function sanitizeMixerConfig(raw = {}) {
  const src = raw && typeof raw === 'object' ? raw : {};
  const rawMat = Array.isArray(src.customMatrix) ? src.customMatrix : DEFAULT_MIXER.customMatrix;
  const customMatrix = [0, 1, 2, 3].map((idx) => {
    const def = idx === 0 || idx === 3 ? 1.0 : 0.0;
    const v = Number(rawMat[idx]);
    return Number.isFinite(v) ? clamp(v, -4.0, 4.0) : def;
  });
  const modeRaw = Number(src.mode);
  const balRaw = Number(src.balance);
  const widthRaw = Number(src.widthPct);
  const cfRaw = Number(src.crossfeedLevel);
  return {
    mode: Number.isFinite(modeRaw) ? clamp(Math.round(modeRaw), 0, 5) : 0,
    balance: Number.isFinite(balRaw) ? clamp(Math.round(balRaw), -100, 100) : 0,
    widthPct: Number.isFinite(widthRaw) ? clamp(Math.round(widthRaw), 0, 200) : 100,
    crossfeedLevel: Number.isFinite(cfRaw) ? clamp(Math.round(cfRaw), 0, 3) : 0,
    customMatrix,
  };
}

export function clampHarmonicsConfig(cfg = {}) {
  const merged = { ...DEFAULT_HARMONICS, ...(cfg || {}) };
  const exciterModeRaw = Number(merged.exciterMode);
  const bassAmountRaw = Number(merged.bassAmount);
  const exciterAmountRaw = Number(merged.exciterAmount);
  const bassFreqRaw = Number(merged.bassFreq);
  const exciterFreqRaw = Number(merged.exciterFreq);
  return {
    bassEnabled: Boolean(merged.bassEnabled),
    bassAmount: clamp(Math.round(Number.isFinite(bassAmountRaw) ? bassAmountRaw : 0), 0, 100),
    bassFreq: clamp(Math.round(Number.isFinite(bassFreqRaw) ? bassFreqRaw : 50), 50, 150),
    exciterEnabled: Boolean(merged.exciterEnabled),
    exciterMode: clamp(Math.round(Number.isFinite(exciterModeRaw) ? exciterModeRaw : 0), 0, 2),
    exciterAmount: clamp(Math.round(Number.isFinite(exciterAmountRaw) ? exciterAmountRaw : 0), 0, 100),
    exciterFreq: clamp(Math.round(Number.isFinite(exciterFreqRaw) ? exciterFreqRaw : 1500), 1500, 8000),
  };
}

export function formatHexPacket(bytes, limit = 16) {
  const arr =
    bytes instanceof Uint8Array
      ? bytes
      : new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const slice = arr.subarray(0, Math.min(arr.length, limit));
  return Array.from(slice, (b) => b.toString(16).padStart(2, '0')).join(' ');
}
