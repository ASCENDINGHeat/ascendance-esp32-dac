import { clamp, cloneBands } from '../dsp/biquad.js';
import {
  DEFAULT_DSP_PRO,
  DEFAULT_DYNAMICS,
  DEFAULT_HARMONICS,
  DEFAULT_MIXER,
  sanitizeMixerConfig,
  truncateUtf8,
} from '../hid/protocol.js';
import { sanitizeImportedBands } from './fileParsers.js';

export const BACKUP_SCHEMA_V1 = 'ascendance-dac-backup-v1';
export const LOCAL_PRESETS_STORAGE_KEY = 'ascendance_local_presets_v1';

function isPlainObject(v) {
  return Boolean(v) && typeof v === 'object' && !Array.isArray(v);
}

function toFiniteNumber(val) {
  if (typeof val === 'number') return Number.isFinite(val) ? val : null;
  if (typeof val === 'string') {
    const trimmed = val.trim();
    if (!trimmed) return null;
    const n = Number(trimmed);
    return Number.isFinite(n) ? n : null;
  }
  return null;
}

function toSafeInt(val, def, min, max) {
  const n = toFiniteNumber(val);
  if (n === null) return def;
  const res = clamp(Math.trunc(n), min, max);
  return res === 0 ? 0 : res;
}

function toSafeFloat(val, def, min, max) {
  const n = toFiniteNumber(val);
  if (n === null) return def;
  const res = clamp(n, min, max);
  return res === 0 ? 0 : res;
}

export function sanitizeDynamicsConfig(raw = {}) {
  if (!isPlainObject(raw)) return { ...DEFAULT_DYNAMICS };
  return {
    limiterEnabled:
      raw.limiterEnabled !== undefined ? Boolean(raw.limiterEnabled) : DEFAULT_DYNAMICS.limiterEnabled,
    autoPreampEnabled:
      raw.autoPreampEnabled !== undefined
        ? Boolean(raw.autoPreampEnabled)
        : DEFAULT_DYNAMICS.autoPreampEnabled,
    autoPreampDb: toSafeFloat(raw.autoPreampDb, DEFAULT_DYNAMICS.autoPreampDb, -18.0, 0.0),
    loudnessMode: toSafeInt(raw.loudnessMode, DEFAULT_DYNAMICS.loudnessMode, 0, 2),
    firEnabled: raw.firEnabled !== undefined ? Boolean(raw.firEnabled) : DEFAULT_DYNAMICS.firEnabled,
    oledView: toSafeInt(raw.oledView, DEFAULT_DYNAMICS.oledView, 0, 4),
    autoMuteSec: toSafeInt(raw.autoMuteSec, DEFAULT_DYNAMICS.autoMuteSec, 0, 3600),
    oledDimSec: toSafeInt(raw.oledDimSec, DEFAULT_DYNAMICS.oledDimSec, 0, 3600),
    firTapsL: toSafeInt(raw.firTapsL, DEFAULT_DYNAMICS.firTapsL, 0, 256),
    firTapsR: toSafeInt(raw.firTapsR, DEFAULT_DYNAMICS.firTapsR, 0, 256),
    firMaxTaps: toSafeInt(raw.firMaxTaps, DEFAULT_DYNAMICS.firMaxTaps, 128, 256),
  };
}

function sanitizeHarmonicsSection(raw) {
  return {
    bassEnabled:
      raw.bassEnabled !== undefined ? Boolean(raw.bassEnabled) : DEFAULT_HARMONICS.bassEnabled,
    bassAmount: toSafeInt(
      raw.bassAmount ?? raw.bassAmountPct,
      DEFAULT_HARMONICS.bassAmount,
      0,
      100
    ),
    bassFreq: toSafeInt(raw.bassFreq ?? raw.bassFreqHz, DEFAULT_HARMONICS.bassFreq, 50, 150),
    exciterEnabled:
      raw.exciterEnabled !== undefined
        ? Boolean(raw.exciterEnabled)
        : DEFAULT_HARMONICS.exciterEnabled,
    exciterMode: toSafeInt(raw.exciterMode, DEFAULT_HARMONICS.exciterMode, 0, 2),
    exciterAmount: toSafeInt(
      raw.exciterAmount ?? raw.exciterAmountPct,
      DEFAULT_HARMONICS.exciterAmount,
      0,
      100
    ),
    exciterFreq: toSafeInt(
      raw.exciterFreq ?? raw.exciterFreqHz,
      DEFAULT_HARMONICS.exciterFreq,
      1500,
      8000
    ),
  };
}

function sanitizeDspProSection(raw) {
  return {
    tpdfDitherEnabled:
      raw.tpdfDitherEnabled !== undefined
        ? Boolean(raw.tpdfDitherEnabled)
        : DEFAULT_DSP_PRO.tpdfDitherEnabled,
    subsonicFilterEnabled:
      raw.subsonicFilterEnabled !== undefined
        ? Boolean(raw.subsonicFilterEnabled)
        : DEFAULT_DSP_PRO.subsonicFilterEnabled,
    volTaperLogEnabled:
      raw.volTaperLogEnabled !== undefined
        ? Boolean(raw.volTaperLogEnabled)
        : DEFAULT_DSP_PRO.volTaperLogEnabled,
    dynamicBassEnabled:
      raw.dynamicBassEnabled !== undefined
        ? Boolean(raw.dynamicBassEnabled)
        : DEFAULT_DSP_PRO.dynamicBassEnabled,
    dynamicBassAmount: toSafeInt(
      raw.dynamicBassAmount ?? raw.dynamicBassAmountPct,
      DEFAULT_DSP_PRO.dynamicBassAmount,
      0,
      100
    ),
    autoPreampEnabled:
      raw.autoPreampEnabled !== undefined
        ? Boolean(raw.autoPreampEnabled)
        : DEFAULT_DSP_PRO.autoPreampEnabled,
    outputTrimLevel: toSafeInt(raw.outputTrimLevel, DEFAULT_DSP_PRO.outputTrimLevel, 0, 3),
    toneBassDb: toSafeFloat(raw.toneBassDb, DEFAULT_DSP_PRO.toneBassDb, -6.0, 6.0),
    toneTrebleDb: toSafeFloat(raw.toneTrebleDb, DEFAULT_DSP_PRO.toneTrebleDb, -6.0, 6.0),
  };
}

export function buildFullBackupPayload({
  activeSlotIdx = 0,
  slots = [],
  mixer = DEFAULT_MIXER,
  dynamics = DEFAULT_DYNAMICS,
  harmonics = DEFAULT_HARMONICS,
  dspPro = DEFAULT_DSP_PRO,
}) {
  return {
    schema: BACKUP_SCHEMA_V1,
    version: 3,
    exportedAt: new Date().toISOString(),
    activeSlotIdx: toSafeInt(activeSlotIdx, 0, 0, 7),
    global: {
      mixer: sanitizeMixerConfig(mixer),
      dynamics: sanitizeDynamicsConfig(dynamics),
      harmonics: isPlainObject(harmonics)
        ? sanitizeHarmonicsSection(harmonics)
        : { ...DEFAULT_HARMONICS },
      dspPro: isPlainObject(dspPro) ? sanitizeDspProSection(dspPro) : { ...DEFAULT_DSP_PRO },
    },
    slots: slots.slice(0, 8).map((slot, idx) => ({
      slotIdx: toSafeInt(slot?.slotIdx, idx, 0, 7),
      name: truncateUtf8(slot?.name || `Slot ${idx + 1}`, 16) || `Slot ${idx + 1}`,
      linkedStereo: slot?.linkedStereo !== false,
      preampDb: toSafeFloat(slot?.preampDb, 0, -12.0, 0.0),
      leftBands: cloneBands(sanitizeImportedBands(slot?.leftBands) || []),
      rightBands: cloneBands(
        sanitizeImportedBands(slot?.rightBands) ||
          sanitizeImportedBands(slot?.leftBands) ||
          []
      ),
    })),
  };
}

export function parseFullBackupJson(rawText) {
  const obj = typeof rawText === 'string' ? JSON.parse(rawText) : rawText;
  if (!isPlainObject(obj)) {
    throw new Error('Backup JSON must be an object.');
  }

  if (Array.isArray(obj.slots) && obj.slots.length > 0) {
    const slots = obj.slots
      .slice(0, 8)
      .map((slot, idx) => {
        if (!isPlainObject(slot)) return null;
        const left = sanitizeImportedBands(slot.leftBands);
        if (!left) return null;
        const right = sanitizeImportedBands(slot.rightBands) || cloneBands(left);
        return {
          slotIdx: toSafeInt(slot.slotIdx, idx, 0, 7),
          name: truncateUtf8(slot.name || `Slot ${idx + 1}`, 16) || `Slot ${idx + 1}`,
          linkedStereo: slot.linkedStereo !== false,
          preampDb: toSafeFloat(slot.preampDb, 0, -12.0, 0.0),
          leftBands: left,
          rightBands: right,
        };
      })
      .filter(Boolean);

    if (slots.length === 0) {
      throw new Error('No valid preset slots found in backup file.');
    }

    const g = isPlainObject(obj.global) ? obj.global : {};
    return {
      kind: 'fullBackup',
      activeSlotIdx: toSafeInt(obj.activeSlotIdx, 0, 0, 7),
      slots,
      global: {
        mixer: isPlainObject(g.mixer) ? sanitizeMixerConfig({ ...DEFAULT_MIXER, ...g.mixer }) : null,
        dynamics: isPlainObject(g.dynamics) ? sanitizeDynamicsConfig(g.dynamics) : null,
        harmonics: isPlainObject(g.harmonics) ? sanitizeHarmonicsSection(g.harmonics) : null,
        dspPro: isPlainObject(g.dspPro) ? sanitizeDspProSection(g.dspPro) : null,
      },
    };
  }

  const left = sanitizeImportedBands(obj.leftBands);
  if (!left) {
    throw new Error('No valid EQ bands found in JSON file.');
  }
  const right = sanitizeImportedBands(obj.rightBands) || cloneBands(left);
  return {
    kind: 'singleSlot',
    linkedStereo: obj.linkedStereo !== false,
    preampDb: toSafeFloat(obj.preampDb, 0, -12.0, 0.0),
    leftBands: left,
    rightBands: right,
    mixer: isPlainObject(obj.mixer) ? sanitizeMixerConfig({ ...DEFAULT_MIXER, ...obj.mixer }) : null,
  };
}

export function loadLocalPresets() {
  if (typeof localStorage === 'undefined') return [];
  try {
    const raw = localStorage.getItem(LOCAL_PRESETS_STORAGE_KEY);
    if (!raw) return [];
    const arr = JSON.parse(raw);
    if (!Array.isArray(arr)) return [];
    return arr
      .filter((p) => p && typeof p === 'object' && typeof p.id === 'string' && typeof p.name === 'string')
      .map((p) => ({
        id: p.id,
        name: truncateUtf8(p.name, 32) || 'Untitled Preset',
        updatedAt: p.updatedAt || new Date().toISOString(),
        linkedStereo: p.linkedStereo !== false,
        preampDb: clamp(Number(p.preampDb) || 0, -12.0, 0.0),
        leftBands: sanitizeImportedBands(p.leftBands) || [],
        rightBands: sanitizeImportedBands(p.rightBands) || sanitizeImportedBands(p.leftBands) || [],
        toneBassDb: clamp(Number(p.toneBassDb) || 0, -6.0, 6.0),
        toneTrebleDb: clamp(Number(p.toneTrebleDb) || 0, -6.0, 6.0),
      }))
      .filter((p) => p.leftBands.length > 0);
  } catch {
    return [];
  }
}

export function saveLocalPresets(presets) {
  if (typeof localStorage === 'undefined') return;
  try {
    localStorage.setItem(LOCAL_PRESETS_STORAGE_KEY, JSON.stringify(presets));
  } catch {
    // Ignore storage quota errors in restricted contexts
  }
}
