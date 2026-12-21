import { clamp } from '../dsp/biquad.js';
import {
  CMD_DEBUG_BOOTLOADER,
  CMD_DEBUG_LOG_CTRL,
  CMD_DEBUG_PROBE,
  CMD_DEBUG_TELEMETRY,
  CMD_DEBUG_TONE,
  DEBUG_BOOTLOADER_MAGIC,
  DEBUG_SUB_LOG_CHUNK,
  DEBUG_SUB_PROBE_RESP,
  DEBUG_SUB_TELEMETRY,
  DEFAULT_DSP_PRO,
  DEFAULT_DYNAMICS,
  DEFAULT_HARMONICS,
  DEFAULT_MIXER,
  EXCITER_MODES,
  formatSlotOptionLabel,
  makeReport,
} from './constants.js';

export function encodeDebugProbe() {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_DEBUG_PROBE);
  view.setUint8(3, 0x00);
  return new Uint8Array(buffer);
}

export function encodeDebugTelemetry(mode = 1, rateHz = 4, resetCounters = false) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_DEBUG_TELEMETRY);
  view.setUint8(3, clamp(Number(mode) || 0, 0, 2));
  view.setUint8(4, clamp(Number(rateHz) || 4, 1, 10));
  view.setUint8(5, resetCounters ? 1 : 0);
  return new Uint8Array(buffer);
}

export function encodeDebugTone(mode = 0, negDb = 12, freqHz = 1000, sweepSec = 5) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_DEBUG_TONE);
  view.setUint8(3, clamp(Number(mode) || 0, 0, 2));
  view.setUint8(4, Math.round(clamp(Number(negDb) || 12, 3, 60)));
  view.setUint16(6, Math.round(clamp(Number(freqHz) || 1000, 20, 20000)), true);
  view.setInt16(8, Math.round(clamp(Number(sweepSec) || 5, 1, 30) * 10), true);
  return new Uint8Array(buffer);
}

export function encodeDebugLogCtrl(enabled = false, minLevel = 0, flushNow = false) {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_DEBUG_LOG_CTRL);
  view.setUint8(3, enabled ? 1 : 0);
  view.setUint8(4, clamp(Number(minLevel) || 0, 0, 4));
  view.setUint8(5, flushNow ? 1 : 0);
  return new Uint8Array(buffer);
}

export function encodeDebugBootloader() {
  const { buffer, view } = makeReport();
  view.setUint8(2, CMD_DEBUG_BOOTLOADER);
  view.setUint8(3, 0x01);
  view.setUint32(12, DEBUG_BOOTLOADER_MAGIC, true);
  return new Uint8Array(buffer);
}

export function decodeDebugReport(dataView) {
  const subType = dataView.getUint8(4);
  const protoVer = dataView.getUint8(5);
  const protoMajor = (protoVer >> 4) & 0x0f;
  const protoMinor = protoVer & 0x0f;

  if (subType === DEBUG_SUB_PROBE_RESP && dataView.byteLength >= 32) {
    const dec = new TextDecoder();
    const shaBytes = new Uint8Array(dataView.buffer, dataView.byteOffset + 12, 8);
    const verBytes = new Uint8Array(dataView.buffer, dataView.byteOffset + 20, 8);
    const trimNul = (u8) => {
      const idx = u8.indexOf(0);
      return dec.decode(idx >= 0 ? u8.subarray(0, idx) : u8).trim();
    };
    const flags = dataView.getUint8(9);
    return {
      kind: 'debugProbe',
      protoMajor,
      protoMinor,
      capMask: dataView.getUint16(6, true),
      resetReason: dataView.getUint8(8),
      telemetryActive: (flags & 0x01) !== 0,
      logActive: (flags & 0x02) !== 0,
      toneActive: (flags & 0x04) !== 0,
      crashDetected: (flags & 0x08) !== 0,
      bootCount: dataView.getUint16(10, true),
      fwGitSha: trimNul(shaBytes),
      fwVersion: trimNul(verBytes),
      uptimeSec: dataView.getUint32(28, true),
    };
  }

  if (subType === DEBUG_SUB_TELEMETRY && dataView.byteLength >= 42) {
    return {
      kind: 'debugTelemetry',
      protoMajor,
      protoMinor,
      cpuLoadPct: dataView.getUint16(6, true) / 10.0,
      avgBlockUs: dataView.getUint16(8, true),
      peakBlockUs: dataView.getUint16(10, true),
      budgetUs: dataView.getUint16(12, true),
      underrunCount: dataView.getUint32(14, true),
      clipCount: dataView.getUint32(18, true),
      limiterCount: dataView.getUint32(22, true),
      freeHeapBytes: dataView.getUint32(26, true),
      core1StackHwm: dataView.getUint16(30, true),
      core0StackHwm: dataView.getUint16(32, true),
      sampleRateHz: dataView.getUint32(34, true),
      toneMode: dataView.getUint8(38),
      logDropped: dataView.getUint8(39),
      toneFreqHz: dataView.getUint16(40, true),
    };
  }

  if (subType === DEBUG_SUB_LOG_CHUNK && dataView.byteLength >= 10) {
    const seq = dataView.getUint8(6);
    const len = Math.min(dataView.getUint8(7), Math.max(0, dataView.byteLength - 9));
    const droppedTotal = dataView.getUint8(8);
    const textBytes = new Uint8Array(dataView.buffer, dataView.byteOffset + 9, len);
    return {
      kind: 'debugLog',
      protoMajor,
      protoMinor,
      seq,
      droppedTotal,
      text: new TextDecoder().decode(textBytes),
    };
  }

  return null;
}

export function buildDebugReportBundle({
  connected = false,
  sampleRateHz = 48000,
  activeSlotIdx = 0,
  slotNames = [],
  abBypass = false,
  linkedStereo = true,
  preampDb = 0.0,
  leftBands = [],
  rightBands = [],
  dynamics = DEFAULT_DYNAMICS,
  harmonics = DEFAULT_HARMONICS,
  dspPro = DEFAULT_DSP_PRO,
  mixer = DEFAULT_MIXER,
  debugState = {},
  exportedAt = new Date().toISOString(),
} = {}) {
  const slotName = formatSlotOptionLabel(activeSlotIdx, slotNames[activeSlotIdx]);
  const excMode = clamp(Math.round(Number(harmonics?.exciterMode) || 0), 0, EXCITER_MODES.length - 1);
  return {
    exportedAt,
    client: 'ASCENDANCE WebHID Debug Suite',
    connected: Boolean(connected),
    sampleRateHz,
    activeSlot: activeSlotIdx,
    fwDebugSupported: Boolean(debugState?.fwDebugSupported),
    probe: debugState?.probe || null,
    telemetry: debugState?.telemetry || null,
    parameters: {
      slotName,
      abBypass: Boolean(abBypass),
      linkedStereo: Boolean(linkedStereo),
      preampDb,
      leftBands,
      rightBands,
      dynamics,
      harmonics: {
        ...harmonics,
        exciterModeLabel: EXCITER_MODES[excMode] || 'Tube Warmth',
      },
      dspPro,
      mixer,
    },
    fwLogs: debugState?.fwLogs || '',
    hidTrace: debugState?.hidTrace || [],
  };
}
