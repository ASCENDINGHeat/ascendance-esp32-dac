import { useCallback, useEffect, useRef, useState } from 'react';
import { clamp } from '../dsp/biquad.js';
import {
  DEBUG_CAP_TONE_GEN,
  buildDebugReportBundle,
  encodeDebugBootloader,
  encodeDebugLogCtrl,
  encodeDebugProbe,
  encodeDebugTelemetry,
  encodeDebugTone,
  formatHexPacket,
} from '../hid/protocol.js';
import { downloadTextFile } from '../io/fileParsers.js';

const INITIAL_DEBUG_STATE = {
  fwDebugSupported: false,
  probe: null,
  telemetry: null,
  fwLogs: '',
  hidTrace: [],
  toneMode: 0,
  toneSource: 'client',
};

export function useDebugSuite({
  enableDebugSuite = false,
  hidDeviceRef,
  sendReport,
  appendLog,
  snapshot,
}) {
  const [debugState, setDebugState] = useState(INITIAL_DEBUG_STATE);
  const debugProbeTimerRef = useRef(null);
  const webAudioRef = useRef({ ctx: null, osc: null, gain: null, sweepTimer: null });
  const fwDebugRef = useRef({ supported: false, caps: 0 });

  const recordHidTrace = useCallback(
    (dir, bytes) => {
      if (!enableDebugSuite || !bytes) return;
      const u8 =
        bytes instanceof Uint8Array
          ? bytes
          : new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength);
      if (u8.length < 3) return;
      const entry = {
        time: new Date().toLocaleTimeString(),
        dir,
        cmd: u8[2],
        hex: formatHexPacket(u8, 16),
      };
      setDebugState((prev) => ({
        ...prev,
        hidTrace: [...prev.hidTrace.slice(-119), entry],
      }));
    },
    [enableDebugSuite]
  );

  const handleDebugReport = useCallback((decoded) => {
    if (decoded.kind === 'debugProbe') {
      if (debugProbeTimerRef.current) {
        clearTimeout(debugProbeTimerRef.current);
        debugProbeTimerRef.current = null;
      }
      fwDebugRef.current = { supported: true, caps: decoded.capMask };
      setDebugState((prev) => ({
        ...prev,
        fwDebugSupported: true,
        probe: decoded,
      }));
      return true;
    }

    if (decoded.kind === 'debugTelemetry') {
      setDebugState((prev) => ({
        ...prev,
        fwDebugSupported: true,
        telemetry: decoded,
        toneMode: decoded.toneMode > 0 ? decoded.toneMode : prev.toneSource === 'firmware' ? 0 : prev.toneMode,
      }));
      return true;
    }

    if (decoded.kind === 'debugLog') {
      setDebugState((prev) => {
        const combined = prev.fwLogs + decoded.text;
        return {
          ...prev,
          fwDebugSupported: true,
          fwLogs: combined.length > 12000 ? combined.slice(-10000) : combined,
        };
      });
      return true;
    }

    return false;
  }, []);

  const resetDebugOnDisconnect = useCallback(() => {
    if (debugProbeTimerRef.current) {
      clearTimeout(debugProbeTimerRef.current);
      debugProbeTimerRef.current = null;
    }
    fwDebugRef.current = { supported: false, caps: 0 };
    setDebugState((prev) => ({ ...prev, fwDebugSupported: false, probe: null, telemetry: null }));
  }, []);

  const handleDebugProbe = useCallback(async () => {
    if (!enableDebugSuite) return;
    if (debugProbeTimerRef.current) clearTimeout(debugProbeTimerRef.current);
    fwDebugRef.current = { supported: false, caps: 0 };
    debugProbeTimerRef.current = setTimeout(() => {
      if (!fwDebugRef.current.supported) {
        setDebugState((prev) => ({ ...prev, fwDebugSupported: false, probe: null }));
      }
    }, 350);
    await sendReport(encodeDebugProbe());
  }, [enableDebugSuite, sendReport]);

  const stopClientTone = useCallback(() => {
    const wa = webAudioRef.current;
    if (wa.sweepTimer) {
      clearInterval(wa.sweepTimer);
      wa.sweepTimer = null;
    }
    if (wa.osc) {
      try {
        wa.osc.stop();
        wa.osc.disconnect();
      } catch (_) {}
      wa.osc = null;
    }
    if (wa.gain) {
      try {
        wa.gain.disconnect();
      } catch (_) {}
      wa.gain = null;
    }
  }, []);

  useEffect(() => () => stopClientTone(), [stopClientTone]);

  const handleDebugTelemetry = useCallback(
    async (enabled, rateHz = 4, resetCounters = false) => {
      await sendReport(encodeDebugTelemetry(enabled ? 1 : 0, rateHz, resetCounters));
    },
    [sendReport]
  );

  const handleDebugLogCtrl = useCallback(
    async (enabled, flushNow = false) => {
      await sendReport(encodeDebugLogCtrl(enabled, 0, flushNow));
    },
    [sendReport]
  );

  const handleDebugTone = useCallback(
    async (mode, negDb = 12, freqHz = 1000, sweepSec = 8) => {
      const safeNegDb = clamp(Number(negDb) || 12, 3, 60);
      const safeFreq = clamp(Number(freqHz) || 1000, 20, 20000);
      const safeSweep = clamp(Number(sweepSec) || 8, 1, 30);

      const useFw =
        hidDeviceRef.current?.opened &&
        fwDebugRef.current.supported &&
        (fwDebugRef.current.caps & DEBUG_CAP_TONE_GEN) !== 0;

      stopClientTone();

      if (useFw) {
        await sendReport(encodeDebugTone(mode, safeNegDb, safeFreq, safeSweep));
        setDebugState((prev) => ({ ...prev, toneMode: mode, toneSource: 'firmware' }));
        return;
      }

      if (mode === 0) {
        setDebugState((prev) => ({ ...prev, toneMode: 0, toneSource: 'client' }));
        return;
      }

      const AudioCtx = window.AudioContext || window.webkitAudioContext;
      if (!AudioCtx) {
        appendLog('WebAudio unavailable for client fallback tone.');
        return;
      }
      const wa = webAudioRef.current;
      if (!wa.ctx) wa.ctx = new AudioCtx();
      if (wa.ctx.state === 'suspended') await wa.ctx.resume();

      const osc = wa.ctx.createOscillator();
      const gain = wa.ctx.createGain();
      osc.type = 'sine';
      gain.gain.value = Math.pow(10, -safeNegDb / 20);
      osc.frequency.setValueAtTime(mode === 2 ? 20 : safeFreq, wa.ctx.currentTime);
      osc.connect(gain);
      gain.connect(wa.ctx.destination);
      osc.start();
      wa.osc = osc;
      wa.gain = gain;

      if (mode === 2) {
        const startSweep = () => {
          if (!wa.osc || !wa.ctx) return;
          const now = wa.ctx.currentTime;
          wa.osc.frequency.cancelScheduledValues(now);
          wa.osc.frequency.setValueAtTime(20, now);
          wa.osc.frequency.exponentialRampToValueAtTime(20000, now + safeSweep);
        };
        startSweep();
        wa.sweepTimer = setInterval(startSweep, safeSweep * 1000);
      }

      setDebugState((prev) => ({ ...prev, toneMode: mode, toneSource: 'client' }));
    },
    [appendLog, hidDeviceRef, sendReport, stopClientTone]
  );

  const handleDebugBootloader = useCallback(async () => {
    stopClientTone();
    await sendReport(encodeDebugBootloader());
    appendLog('Sent Reboot-to-Download-Mode (0x74) command.');
  }, [appendLog, sendReport, stopClientTone]);

  const handleClearDebugLogs = useCallback(() => {
    setDebugState((prev) => ({ ...prev, fwLogs: '' }));
  }, []);

  const handleClearHidTrace = useCallback(() => {
    setDebugState((prev) => ({ ...prev, hidTrace: [] }));
  }, []);

  const handleExportDebugBundle = useCallback(() => {
    const bundle = buildDebugReportBundle({
      ...snapshot,
      debugState,
    });
    downloadTextFile(
      `ascendance-debug-report-${Date.now()}.json`,
      JSON.stringify(bundle, null, 2),
      'application/json'
    );
  }, [debugState, snapshot]);

  return {
    debugState,
    recordHidTrace,
    handleDebugReport,
    resetDebugOnDisconnect,
    handleDebugProbe,
    handleDebugTelemetry,
    handleDebugLogCtrl,
    handleDebugTone,
    handleDebugBootloader,
    handleClearDebugLogs,
    handleClearHidTrace,
    handleExportDebugBundle,
  };
}
