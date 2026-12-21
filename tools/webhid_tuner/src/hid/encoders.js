import { clamp } from '../dsp/biquad.js';
import {
  CMD_FACTORY_RESET_SLOT,
  CMD_GET_ACTIVE_PROFILE,
  CMD_RENAME_SLOT,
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
  DEFAULT_DSP_PRO,
  clampHarmonicsConfig,
  makeReport,
  sanitizeMixerConfig,
  truncateUtf8,
} from './constants.js';

export function encodeGetBand(bandIdx, ch) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_GET_ACTIVE_PROFILE);
  view.setUint8(3, bandIdx);
  view.setUint8(13, ch);
  return new Uint8Array(buffer);
}

export function encodeSetBandCount(count, ch) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_SET_BAND_COUNT);
  view.setUint8(3, count);
  view.setUint8(13, ch);
  return new Uint8Array(buffer);
}

export function encodeSetBandLive(bandIdx, ch, band) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_SET_BAND_LIVE);
  view.setUint8(3, bandIdx);
  view.setUint8(4, band.type);
  view.setUint8(5, band.type !== 0 ? 1 : 0);
  view.setUint16(6, Math.round(band.freq), true);
  view.setInt16(8, Math.round(band.gain * 10), true);
  view.setUint16(10, Math.round(band.q * 100), true);
  view.setUint8(13, ch);
  return new Uint8Array(buffer);
}

export function encodePreampLive(gainDb) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_SET_PREAMP_LIVE);
  view.setInt16(8, Math.round(gainDb * 10), true);
  return new Uint8Array(buffer);
}

export function encodeSelectProfile(slot) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_SELECT_PROFILE);
  view.setUint8(3, clamp(slot, 0, 7));
  return new Uint8Array(buffer);
}

export function encodeSaveToPreset() {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_SAVE_TO_PRESET);
  return new Uint8Array(buffer);
}

export function encodeAbBypass(bypass) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_SET_AB_BYPASS);
  view.setUint8(3, bypass ? 1 : 0);
  return new Uint8Array(buffer);
}

export function encodeDualMonoMode(linked) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_SET_DUAL_MONO);
  view.setUint8(3, linked ? 1 : 0);
  return new Uint8Array(buffer);
}

export function encodeMixerConfig(mixer) {
  const safe = sanitizeMixerConfig(mixer);
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_SET_MIXER);
  view.setUint8(3, safe.mode);
  view.setInt8(4, safe.balance);
  view.setUint8(5, safe.widthPct);
  view.setUint16(6, safe.crossfeedLevel, true);
  for (let i = 0; i < 4; i++) {
    view.setFloat32(12 + i * 4, safe.customMatrix[i], true);
  }
  return new Uint8Array(buffer);
}

export function encodeRenameSlot(slot, nameStr) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_RENAME_SLOT);
  view.setUint8(3, clamp(slot, 0, 7));
  const bytes = new TextEncoder().encode(truncateUtf8(nameStr, 16));
  new Uint8Array(buffer, 12, 16).set(bytes.subarray(0, 16));
  return new Uint8Array(buffer);
}

export function encodeDynamicsConfig(dynamics) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_SET_DYNAMICS);
  view.setUint8(3, clamp(dynamics.oledView, 0, 4));
  view.setUint8(4, clamp(dynamics.loudnessMode, 0, 2));
  const flags =
    (dynamics.limiterEnabled ? 0x01 : 0x00) |
    (dynamics.firEnabled ? 0x02 : 0x00) |
    (dynamics.autoPreampEnabled ? 0x04 : 0x00);
  view.setUint8(5, flags);
  return new Uint8Array(buffer);
}

export function encodePowerConfig(autoMuteSec, oledDimSec) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_SET_POWER_CFG);
  view.setUint16(6, clamp(autoMuteSec, 0, 3600), true);
  view.setUint16(10, clamp(oledDimSec, 0, 3600), true);
  return new Uint8Array(buffer);
}

export function encodeFactoryResetSlot(slot) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_FACTORY_RESET_SLOT);
  view.setUint8(3, clamp(slot, 0, 7));
  return new Uint8Array(buffer);
}

export function encodeFirChunkPackets(ch, floatArray, commitNvs = true) {
  const packets = [];
  const total = floatArray.length;
  if (total === 0) {
    const { buffer, view } = makeReport();
    view.setUint8(2, CMD_UPLOAD_FIR_CHUNK);
    view.setUint8(3, ch);
    view.setUint8(4, 0);
    view.setUint8(5, commitNvs ? 1 : 0);
    view.setUint16(6, 0, true);
    view.setUint16(10, 0, true);
    packets.push(new Uint8Array(buffer));
    return packets;
  }
  for (let offset = 0; offset < total; offset += 12) {
    const count = Math.min(12, total - offset);
    const isLast = offset + count >= total;
    const { buffer, view } = makeReport();
    view.setUint8(2, CMD_UPLOAD_FIR_CHUNK);
    view.setUint8(3, ch);
    view.setUint8(4, count);
    view.setUint8(5, commitNvs && isLast ? 1 : 0);
    view.setUint16(6, total, true);
    view.setUint16(10, offset, true);
    for (let k = 0; k < count; k++) {
      view.setFloat32(12 + k * 4, floatArray[offset + k], true);
    }
    packets.push(new Uint8Array(buffer));
  }
  return packets;
}

export function encodeSetHarmonics(cfg) {
  const safe = clampHarmonicsConfig(cfg);
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_SET_HARMONICS);
  const flags =
    (safe.bassEnabled ? 0x01 : 0x00) |
    (safe.exciterEnabled ? 0x02 : 0x00) |
    ((safe.exciterMode & 0x03) << 2);
  view.setUint8(3, flags);
  view.setUint8(4, safe.bassAmount);
  view.setUint8(5, safe.exciterAmount);
  view.setUint16(6, safe.bassFreq, true);
  view.setUint16(10, safe.exciterFreq, true);
  return new Uint8Array(buffer);
}

export function encodeSetDspPro(cfg = {}, oledViewOverride = 0xff) {
  const merged = { ...DEFAULT_DSP_PRO, ...(cfg || {}) };
  const hasTone =
    Boolean(cfg) && (cfg.toneBassDb !== undefined || cfg.toneTrebleDb !== undefined);
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_SET_DSP_PRO);
  const trimLvl = Math.round(clamp(Number(merged.outputTrimLevel) || 0, 0, 3));
  const flags =
    (merged.tpdfDitherEnabled ? 0x01 : 0x00) |
    (merged.subsonicFilterEnabled ? 0x02 : 0x00) |
    (merged.volTaperLogEnabled ? 0x04 : 0x00) |
    (merged.dynamicBassEnabled ? 0x08 : 0x00) |
    (merged.autoPreampEnabled ? 0x10 : 0x00) |
    ((trimLvl & 0x03) << 5) |
    (hasTone ? 0x80 : 0x00);
  view.setUint8(3, flags);
  view.setUint8(4, Math.round(clamp(Number(merged.dynamicBassAmount) || 0, 0, 100)));
  const viewByte = oledViewOverride === 0xff ? 0xff : clamp(Number(oledViewOverride) || 0, 0, 4);
  view.setUint8(5, viewByte);
  if (hasTone) {
    const toneBassX10 = Math.round(clamp(Number(merged.toneBassDb) || 0, -6.0, 6.0) * 10);
    const toneTrebleX10 = Math.round(clamp(Number(merged.toneTrebleDb) || 0, -6.0, 6.0) * 10);
    view.setInt8(12, toneBassX10);
    view.setInt8(13, toneTrebleX10);
  }
  return new Uint8Array(buffer);
}
