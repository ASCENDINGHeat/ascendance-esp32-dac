import { clamp } from '../dsp/biquad.js';
import {
  CMD_GET_ACTIVE_PROFILE,
  CMD_SET_DYNAMICS,
  CMD_SET_MIXER,
  DEFAULT_DSP_PRO,
  DEFAULT_HARMONICS,
  SUB_DEBUG,
  SUB_EXT_STATE,
  WEBHID_MAGIC_16,
  sanitizeMixerConfig,
} from './constants.js';
import { decodeDebugReport } from './debugProtocol.js';

export function decodeInputReport(dataView) {
  if (!dataView || dataView.byteLength < 26) return null;
  if (dataView.getUint16(0, true) !== WEBHID_MAGIC_16) return null;

  const cmd = dataView.getUint8(2);
  if (dataView.getUint8(3) === SUB_DEBUG) {
    return decodeDebugReport(dataView);
  }

  if (cmd === CMD_SET_MIXER) {
    if (dataView.byteLength < 28) return null;
    const customMatrix = [];
    for (let i = 0; i < 4; i++) {
      customMatrix.push(dataView.getFloat32(12 + i * 4, true));
    }
    return {
      kind: 'mixer',
      mixer: sanitizeMixerConfig({
        mode: dataView.getUint8(3),
        balance: dataView.getInt8(4),
        widthPct: dataView.getUint8(5),
        crossfeedLevel: dataView.getUint16(6, true),
        customMatrix,
      }),
    };
  }

  if (cmd === CMD_SET_DYNAMICS && dataView.byteLength >= 32 && dataView.getUint8(3) === SUB_EXT_STATE) {
    const slotIdx = dataView.getUint8(4);
    const dynFlags = dataView.getUint8(5);
    const nameBytes = new Uint8Array(dataView.buffer, dataView.byteOffset + 12, 16);
    const nul = nameBytes.indexOf(0);
    const slotName = new TextDecoder().decode(nul >= 0 ? nameBytes.subarray(0, nul) : nameBytes);

    let harmonics = { ...DEFAULT_HARMONICS };
    if (dataView.byteLength >= 40) {
      const harmFlags = dataView.getUint8(32);
      harmonics = {
        bassEnabled: (harmFlags & 0x01) !== 0,
        bassAmount: clamp(dataView.getUint8(33), 0, 100),
        bassFreq: clamp(dataView.getUint16(35, true), 50, 150),
        exciterEnabled: (harmFlags & 0x02) !== 0,
        exciterMode: clamp((harmFlags >> 2) & 0x03, 0, 2),
        exciterAmount: clamp(dataView.getUint8(34), 0, 100),
        exciterFreq: clamp(dataView.getUint16(37, true), 1500, 8000),
      };
    }

    const autoPreampDb =
      dataView.byteLength >= 40 ? -(clamp(dataView.getUint8(39), 0, 180) / 10.0) : 0.0;

    let oledView = (dynFlags >> 4) & 0x03;
    let dspPro = { ...DEFAULT_DSP_PRO, autoPreampEnabled: (dynFlags & 0x40) !== 0 };
    const proSchemaVer = dataView.byteLength >= 44 ? dataView.getUint8(40) : 0;
    if (proSchemaVer >= 1) {
      const proFlags = dataView.getUint8(41);
      const hasTone = proSchemaVer >= 2 && dataView.byteLength >= 46;
      dspPro = {
        tpdfDitherEnabled: (proFlags & 0x01) !== 0,
        subsonicFilterEnabled: (proFlags & 0x02) !== 0,
        volTaperLogEnabled: (proFlags & 0x04) !== 0,
        dynamicBassEnabled: (proFlags & 0x08) !== 0,
        dynamicBassAmount: clamp(dataView.getUint8(42), 0, 100),
        autoPreampEnabled: (proFlags & 0x10) !== 0,
        outputTrimLevel: (proFlags >> 5) & 0x03,
        toneBassDb: hasTone ? clamp(dataView.getInt8(44), -60, 60) / 10.0 : 0.0,
        toneTrebleDb: hasTone ? clamp(dataView.getInt8(45), -60, 60) / 10.0 : 0.0,
      };
      oledView = clamp(dataView.getUint8(43), 0, 4);
    }

    return {
      kind: 'extState',
      slotIdx,
      slotName,
      dynamics: {
        limiterEnabled: (dynFlags & 0x01) !== 0,
        autoPreampEnabled: (dynFlags & 0x40) !== 0,
        autoPreampDb,
        loudnessMode: (dynFlags >> 1) & 0x03,
        firEnabled: (dynFlags & 0x08) !== 0,
        oledView,
        autoMuteSec: dataView.getUint16(6, true),
        oledDimSec: dataView.getUint16(8, true),
        firTapsL: dataView.getUint16(10, true),
        firTapsR: dataView.getUint16(28, true),
        firMaxTaps: dataView.getUint16(30, true),
      },
      harmonics,
      dspPro,
    };
  }

  if (cmd !== CMD_GET_ACTIVE_PROFILE) return null;

  const flags = dataView.getUint8(14);
  return {
    kind: 'profile',
    bandIdx: dataView.getUint8(3),
    band: {
      type: dataView.getUint8(4),
      freq: clamp(dataView.getUint16(6, true), 20, 20000),
      gain: clamp(dataView.getInt16(8, true) / 10.0, -24.0, 12.0),
      q: clamp(dataView.getUint16(10, true) / 100.0, 0.1, 10.0),
    },
    numBands: dataView.getUint8(12),
    channel: dataView.getUint8(13),
    linkedStereo: (flags & 0x01) !== 0,
    abBypass: (flags & 0x02) !== 0,
    activeSlot: dataView.getUint8(15),
    preampDb: dataView.getInt16(16, true) / 10.0,
    mixerPartial: {
      mode: clamp(dataView.getUint8(18), 0, 5),
      balance: clamp(dataView.getInt8(19), -100, 100),
      widthPct: clamp(dataView.getUint8(20), 0, 200),
      crossfeedLevel: clamp(dataView.getUint8(21), 0, 3),
    },
    sampleRateHz: dataView.getUint32(22, true),
  };
}
