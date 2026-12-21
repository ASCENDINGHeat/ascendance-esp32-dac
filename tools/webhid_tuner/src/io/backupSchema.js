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
    activeSlotIdx: clamp(Number(activeSlotIdx) || 0, 0, 7),
    global: {
      mixer: sanitizeMixerConfig(mixer),
      dynamics: { ...DEFAULT_DYNAMICS, ...dynamics },
      harmonics: { ...DEFAULT_HARMONICS, ...harmonics },
      dspPro: {
        ...DEFAULT_DSP_PRO,
        ...dspPro,
        toneBassDb: clamp(Number(dspPro?.toneBassDb) || 0, -6.0, 6.0),
        toneTrebleDb: clamp(Number(dspPro?.toneTrebleDb) || 0, -6.0, 6.0),
      },
    },
    slots: slots.slice(0, 8).map((slot, idx) => ({
      slotIdx: clamp(Number(slot?.slotIdx ?? idx), 0, 7),
      name: truncateUtf8(slot?.name || `Slot ${idx + 1}`, 16) || `Slot ${idx + 1}`,
      linkedStereo: slot?.linkedStereo !== false,
      preampDb: clamp(Number(slot?.preampDb) || 0, -12.0, 0.0),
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
  if (!obj || typeof obj !== 'object') {
    throw new Error('Backup JSON must be an object.');
  }

  if (Array.isArray(obj.slots) && obj.slots.length > 0) {
    const slots = obj.slots
      .slice(0, 8)
      .map((slot, idx) => {
        const left = sanitizeImportedBands(slot?.leftBands);
        if (!left) return null;
        const right = sanitizeImportedBands(slot?.rightBands) || cloneBands(left);
        return {
          slotIdx: clamp(Number(slot?.slotIdx ?? idx), 0, 7),
          name: truncateUtf8(slot?.name || `Slot ${idx + 1}`, 16) || `Slot ${idx + 1}`,
          linkedStereo: slot?.linkedStereo !== false,
          preampDb: clamp(Number(slot?.preampDb) || 0, -12.0, 0.0),
          leftBands: left,
          rightBands: right,
        };
      })
      .filter(Boolean);

    if (slots.length === 0) {
      throw new Error('No valid preset slots found in backup file.');
    }

    const g = obj.global && typeof obj.global === 'object' ? obj.global : {};
    return {
      kind: 'fullBackup',
      activeSlotIdx: clamp(Number(obj.activeSlotIdx) || 0, 0, 7),
      slots,
      global: {
        mixer: g.mixer ? sanitizeMixerConfig({ ...DEFAULT_MIXER, ...g.mixer }) : null,
        dynamics: g.dynamics ? { ...DEFAULT_DYNAMICS, ...g.dynamics } : null,
        harmonics: g.harmonics
          ? {
              ...DEFAULT_HARMONICS,
              ...g.harmonics,
              bassAmount: clamp(
                Number(g.harmonics.bassAmount ?? g.harmonics.bassAmountPct ?? DEFAULT_HARMONICS.bassAmount) || 0,
                0,
                100
              ),
              bassFreq: clamp(
                Number(g.harmonics.bassFreq ?? g.harmonics.bassFreqHz ?? DEFAULT_HARMONICS.bassFreq) || 80,
                50,
                150
              ),
              exciterAmount: clamp(
                Number(
                  g.harmonics.exciterAmount ??
                    g.harmonics.exciterAmountPct ??
                    DEFAULT_HARMONICS.exciterAmount
                ) || 0,
                0,
                100
              ),
              exciterFreq: clamp(
                Number(
                  g.harmonics.exciterFreq ?? g.harmonics.exciterFreqHz ?? DEFAULT_HARMONICS.exciterFreq
                ) || 3500,
                1500,
                8000
              ),
            }
          : null,
        dspPro: g.dspPro
          ? {
              ...DEFAULT_DSP_PRO,
              ...g.dspPro,
              dynamicBassAmount: clamp(
                Number(
                  g.dspPro.dynamicBassAmount ??
                    g.dspPro.dynamicBassAmountPct ??
                    DEFAULT_DSP_PRO.dynamicBassAmount
                ) || 0,
                0,
                100
              ),
              toneBassDb: clamp(Number(g.dspPro.toneBassDb) || 0, -6.0, 6.0),
              toneTrebleDb: clamp(Number(g.dspPro.toneTrebleDb) || 0, -6.0, 6.0),
            }
          : null,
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
    preampDb: clamp(Number(obj.preampDb) || 0, -12.0, 0.0),
    leftBands: left,
    rightBands: right,
    mixer: obj.mixer ? sanitizeMixerConfig({ ...DEFAULT_MIXER, ...obj.mixer }) : null,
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
