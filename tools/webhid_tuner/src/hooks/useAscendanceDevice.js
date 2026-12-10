import { useCallback, useEffect, useRef, useState } from 'react';
import {
  STARTER_CURVES,
  clamp,
  cloneBands,
  createDefaultBands,
  resizeBandList,
  suggestNewBand,
} from '../dsp/biquad.js';
import {
  CH_LEFT,
  CH_LINKED,
  CH_RIGHT,
  DEBUG_CAP_TONE_GEN,
  DEFAULT_DSP_PRO,
  DEFAULT_DYNAMICS,
  DEFAULT_HARMONICS,
  DEFAULT_MIXER,
  SUB_EXT_STATE,
  SUB_MIXER,
  buildDebugReportBundle,
  decodeInputReport,
  defaultSlotNames,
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
  formatHexPacket,
  sanitizeMixerConfig,
  truncateUtf8,
} from '../hid/protocol.js';
import {
  computeRecommendedPreampDb,
  downloadTextFile,
  exportEqualizerApoText,
  parseEqualizerApoText,
  parseFirFileBuffer,
  sanitizeImportedBands,
  suggestSlotNameFromSource,
} from '../io/fileParsers.js';

function applyProfileBandUpdate(prev, decoded) {
  const next =
    decoded.numBands >= 1 && decoded.numBands <= 10 && prev.length !== decoded.numBands
      ? resizeBandList(prev, decoded.numBands)
      : cloneBands(prev);
  if (decoded.bandIdx < next.length) {
    next[decoded.bandIdx] = { ...decoded.band };
  }
  return next;
}

const INITIAL_DEBUG_STATE = {
  fwDebugSupported: false,
  probe: null,
  telemetry: null,
  fwLogs: '',
  hidTrace: [],
  toneMode: 0,
  toneSource: 'client',
};

export function useAscendanceDevice({ onClearSelection, enableDebugSuite = false } = {}) {
  const [linkedStereo, setLinkedStereo] = useState(true);
  const [selectedChannel, setSelectedChannel] = useState(CH_LINKED);
  const [leftBands, setLeftBands] = useState(() => createDefaultBands(5));
  const [debugState, setDebugState] = useState(INITIAL_DEBUG_STATE);
  const debugProbeTimerRef = useRef(null);
  const webAudioRef = useRef({ ctx: null, osc: null, gain: null, sweepTimer: null });
  const fwDebugRef = useRef({ supported: false, caps: 0 });
  const [rightBands, setRightBands] = useState(() => createDefaultBands(5));
  const [preampDb, setPreampDb] = useState(0.0);
  const [abBypass, setAbBypass] = useState(false);
  const [sampleRateHz, setSampleRateHz] = useState(48000);
  const [connected, setConnected] = useState(false);
  const [activeSlotIdx, setActiveSlotIdx] = useState(0);
  const [slotNames, setSlotNames] = useState(() => defaultSlotNames());
  const [mixer, setMixer] = useState(() => ({ ...DEFAULT_MIXER }));
  const [dynamics, setDynamics] = useState(() => ({ ...DEFAULT_DYNAMICS }));
  const [harmonics, setHarmonics] = useState(() => ({ ...DEFAULT_HARMONICS }));
  const [dspPro, setDspPro] = useState(() => ({ ...DEFAULT_DSP_PRO }));
  const [logs, setLogs] = useState([]);

  const hidDeviceRef = useRef(null);
  const sendQueueRef = useRef(Promise.resolve(false));
  const selectedChannelRef = useRef(selectedChannel);
  selectedChannelRef.current = selectedChannel;

  const activeBands = selectedChannel === CH_RIGHT ? rightBands : leftBands;

  const appendLog = useCallback((msg) => {
    const time = new Date().toLocaleTimeString();
    setLogs((prev) => [`[${time}] ${msg}`, ...prev].slice(0, 100));
  }, []);

  useEffect(() => {
    if (typeof navigator === 'undefined' || !navigator.hid) return undefined;
    const onDisconnect = (evt) => {
      const cur = hidDeviceRef.current;
      if (
        (cur && evt.device === cur) ||
        (evt.device?.vendorId === 0x303a && evt.device?.productId === 0x4002 && cur)
      ) {
        cur.oninputreport = null;
        hidDeviceRef.current = null;
        sendQueueRef.current = Promise.resolve(false);
        setConnected(false);
        appendLog('USB DAC disconnected.');
      }
    };
    navigator.hid.addEventListener('disconnect', onDisconnect);
    return () => {
      navigator.hid.removeEventListener('disconnect', onDisconnect);
    };
  }, [appendLog]);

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

  const sendReport = useCallback(
    (bytes) => {
      const dev = hidDeviceRef.current;
      if (!dev || !dev.opened) return Promise.resolve(false);
      const next = sendQueueRef.current.then(async () => {
        const activeDev = hidDeviceRef.current;
        if (!activeDev || !activeDev.opened) return false;
        try {
          await activeDev.sendReport(0x00, bytes);
          recordHidTrace('TX', bytes);
          return true;
        } catch (e) {
          appendLog(`HID send error: ${e.message}`);
          return false;
        }
      });
      sendQueueRef.current = next.catch(() => false);
      return next;
    },
    [appendLog, recordHidTrace]
  );

  const fetchAllSlotState = useCallback(async () => {
    for (let b = 0; b < 10; b++) await sendReport(encodeGetBand(b, CH_LEFT));
    for (let b = 0; b < 10; b++) await sendReport(encodeGetBand(b, CH_RIGHT));
    await sendReport(encodeGetBand(SUB_MIXER, CH_LINKED));
    await sendReport(encodeGetBand(SUB_EXT_STATE, CH_LINKED));
  }, [sendReport]);

  const handleInputReport = useCallback(
    (evt) => {
      recordHidTrace('RX', evt.data);
      const decoded = decodeInputReport(evt.data);
      if (!decoded) return;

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
        return;
      }

      if (decoded.kind === 'debugTelemetry') {
        setDebugState((prev) => ({
          ...prev,
          fwDebugSupported: true,
          telemetry: decoded,
          toneMode: decoded.toneMode > 0 ? decoded.toneMode : prev.toneSource === 'firmware' ? 0 : prev.toneMode,
        }));
        return;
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
        return;
      }

      if (decoded.kind === 'mixer') {
        setMixer(decoded.mixer);
        return;
      }

      if (decoded.kind === 'extState') {
        if (decoded.slotIdx < 8) {
          setActiveSlotIdx(decoded.slotIdx);
          if (decoded.slotName) {
            setSlotNames((prev) => {
              const next = [...prev];
              next[decoded.slotIdx] = decoded.slotName;
              return next;
            });
          }
        }
        const unifiedAutoPreamp = Boolean(
          decoded.dynamics?.autoPreampEnabled ?? decoded.dspPro?.autoPreampEnabled
        );
        setDynamics({ ...decoded.dynamics, autoPreampEnabled: unifiedAutoPreamp });
        if (decoded.harmonics) setHarmonics(decoded.harmonics);
        if (decoded.dspPro) setDspPro({ ...decoded.dspPro, autoPreampEnabled: unifiedAutoPreamp });
        return;
      }

      if (decoded.kind === 'profile') {
        setLinkedStereo(decoded.linkedStereo);
        setAbBypass(decoded.abBypass);
        if (
          decoded.sampleRateHz === 44100 ||
          decoded.sampleRateHz === 48000 ||
          decoded.sampleRateHz === 96000
        ) {
          setSampleRateHz(decoded.sampleRateHz);
        }
        setPreampDb(decoded.preampDb);
        if (decoded.activeSlot < 8) setActiveSlotIdx(decoded.activeSlot);
        setMixer((prev) =>
          sanitizeMixerConfig({
            ...prev,
            ...decoded.mixerPartial,
          })
        );

        const isRightTarget = decoded.channel === CH_RIGHT && !decoded.linkedStereo;
        if (isRightTarget) {
          setRightBands((prev) => applyProfileBandUpdate(prev, decoded));
        } else {
          setLeftBands((prev) => applyProfileBandUpdate(prev, decoded));
          if (decoded.linkedStereo) {
            setRightBands((prev) => applyProfileBandUpdate(prev, decoded));
          }
        }

        if (decoded.linkedStereo) {
          setSelectedChannel(CH_LINKED);
        } else if (selectedChannelRef.current === CH_LINKED) {
          setSelectedChannel(CH_LEFT);
        }
      }
    },
    [recordHidTrace]
  );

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

  const handleConnectToggle = useCallback(async () => {
    const curDev = hidDeviceRef.current;
    if (curDev) {
      curDev.oninputreport = null;
      try {
        if (curDev.opened) {
          await curDev.close();
        }
      } catch (err) {
        appendLog(`Close notice: ${err.message}`);
      } finally {
        hidDeviceRef.current = null;
        sendQueueRef.current = Promise.resolve(false);
        setConnected(false);
        fwDebugRef.current = { supported: false, caps: 0 };
        setDebugState((prev) => ({ ...prev, fwDebugSupported: false, probe: null, telemetry: null }));
        appendLog('Disconnected from device.');
      }
      return;
    }
    if (!navigator.hid) {
      alert('WebHID is not supported in this browser. Please use Google Chrome or Microsoft Edge.');
      return;
    }
    try {
      const paired = await navigator.hid.getDevices();
      let device = paired.find((d) => d.vendorId === 0x303a && d.productId === 0x4002);
      if (!device) {
        const devices = await navigator.hid.requestDevice({
          filters: [{ vendorId: 0x303a, productId: 0x4002 }],
        });
        if (devices.length === 0) return;
        device = devices[0];
      }
      if (!device.opened) {
        await device.open();
      }
      device.oninputreport = handleInputReport;
      hidDeviceRef.current = device;
      sendQueueRef.current = Promise.resolve(true);
      setConnected(true);
      appendLog(`Connected to ${device.productName || 'ASCENDANCE Hi-Fi DAC'}`);
      await fetchAllSlotState();
      if (enableDebugSuite) {
        await handleDebugProbe();
      }
    } catch (err) {
      appendLog(`Connection error: ${err.message}`);
    }
  }, [appendLog, enableDebugSuite, fetchAllSlotState, handleDebugProbe, handleInputReport]);

  const replaceActiveBands = useCallback(
    (nextBands) => {
      if (selectedChannel === CH_LINKED) {
        setLeftBands(cloneBands(nextBands));
        setRightBands(cloneBands(nextBands));
      } else if (selectedChannel === CH_LEFT) {
        setLeftBands(cloneBands(nextBands));
      } else {
        setRightBands(cloneBands(nextBands));
      }
    },
    [selectedChannel]
  );

  const handleUpdateBand = useCallback(
    (idx, nextBand) => {
      const targetSetter =
        selectedChannel === CH_RIGHT
          ? setRightBands
          : selectedChannel === CH_LEFT
          ? setLeftBands
          : null;
      if (targetSetter) {
        targetSetter((prev) => prev.map((b, i) => (i === idx ? nextBand : b)));
      } else {
        setLeftBands((prev) => prev.map((b, i) => (i === idx ? nextBand : b)));
        setRightBands((prev) => prev.map((b, i) => (i === idx ? nextBand : b)));
      }
      sendReport(encodeSetBandLive(idx, selectedChannel, nextBand));
    },
    [selectedChannel, sendReport]
  );

  const handleAddBand = useCallback(
    async (freq, gain) => {
      if (activeBands.length >= 10) {
        appendLog('Maximum of 10 bands supported by hardware DSP.');
        return;
      }
      const added = suggestNewBand(activeBands, freq, gain);
      const next = [...activeBands, added];
      replaceActiveBands(next);
      await sendReport(encodeSetBandCount(next.length, selectedChannel));
      for (let i = 0; i < next.length; i++) {
        await sendReport(encodeSetBandLive(i, selectedChannel, next[i]));
      }
    },
    [activeBands, appendLog, replaceActiveBands, selectedChannel, sendReport]
  );

  const handleRemoveBand = useCallback(
    async (idx) => {
      if (activeBands.length <= 1) {
        alert('Minimum 1 active EQ band required.');
        return;
      }
      const next = activeBands.filter((_, i) => i !== idx);
      onClearSelection?.();
      replaceActiveBands(next);
      await sendReport(encodeSetBandCount(next.length, selectedChannel));
      for (let i = 0; i < next.length; i++) {
        await sendReport(encodeSetBandLive(i, selectedChannel, next[i]));
      }
    },
    [activeBands, onClearSelection, replaceActiveBands, selectedChannel, sendReport]
  );

  const handleResizeBandCount = useCallback(
    async (targetCount, resetToDefaults = false) => {
      const count = clamp(targetCount, 1, 10);
      const next = resetToDefaults
        ? createDefaultBands(count)
        : resizeBandList(activeBands, count);
      replaceActiveBands(next);
      await sendReport(encodeSetBandCount(count, selectedChannel));
      for (let i = 0; i < count; i++) {
        await sendReport(encodeSetBandLive(i, selectedChannel, next[i]));
      }
    },
    [activeBands, replaceActiveBands, selectedChannel, sendReport]
  );

  const handleSelectChannel = useCallback(
    async (ch) => {
      const wasLinked = linkedStereo;
      onClearSelection?.();
      if (ch === CH_LINKED) {
        const synced = cloneBands(leftBands);
        setRightBands(synced);
        setLinkedStereo(true);
        setSelectedChannel(CH_LINKED);
        await sendReport(encodeDualMonoMode(true));
        for (let i = 0; i < synced.length; i++) {
          await sendReport(encodeSetBandLive(i, CH_LINKED, synced[i]));
        }
        appendLog('Switched to Stereo Linked PEQ (L mirrored to R).');
      } else {
        setLinkedStereo(false);
        setSelectedChannel(ch);
        if (wasLinked) await sendReport(encodeDualMonoMode(false));
        appendLog(`Editing ${ch === CH_LEFT ? 'Left' : 'Right'} Channel (Dual-Mono).`);
      }
    },
    [appendLog, leftBands, linkedStereo, onClearSelection, sendReport]
  );

  const handleToggleAb = useCallback(async () => {
    const next = !abBypass;
    setAbBypass(next);
    await sendReport(encodeAbBypass(next));
    appendLog(next ? 'A/B Compare: EQ BYPASSED (True Flat Reference)' : 'A/B Compare: EQ ACTIVE');
  }, [abBypass, appendLog, sendReport]);

  const handleChangePreamp = useCallback(
    (val) => {
      setPreampDb(val);
      sendReport(encodePreampLive(val));
    },
    [sendReport]
  );

  const handleSelectSlot = useCallback(
    async (slot) => {
      setActiveSlotIdx(slot);
      await sendReport(encodeSelectProfile(slot));
      if (hidDeviceRef.current?.opened) {
        await fetchAllSlotState();
      }
      appendLog(`Switched to Slot ${slot + 1}: ${slotNames[slot]}`);
    },
    [appendLog, fetchAllSlotState, sendReport, slotNames]
  );

  const handleRenameSlot = useCallback(async () => {
    const current = slotNames[activeSlotIdx] || `Slot ${activeSlotIdx + 1}`;
    const entered = prompt(`Rename Slot ${activeSlotIdx + 1} (max 16 UTF-8 bytes):`, current);
    if (entered === null) return;
    const trimmed = truncateUtf8(entered, 16) || `Slot ${activeSlotIdx + 1}`;
    setSlotNames((prev) => prev.map((n, idx) => (idx === activeSlotIdx ? trimmed : n)));
    await sendReport(encodeRenameSlot(activeSlotIdx, trimmed));
    appendLog(`Renamed Slot ${activeSlotIdx + 1} to "${trimmed}" and saved to DAC.`);
  }, [activeSlotIdx, appendLog, sendReport, slotNames]);

  const handleResetSlot = useCallback(async () => {
    if (!confirm(`Reset Slot ${activeSlotIdx + 1} (${slotNames[activeSlotIdx]}) to Reference Flat?`)) {
      return;
    }
    const flat = STARTER_CURVES.flat;
    const flatBandsL = cloneBands(flat.bands);
    const flatBandsR = cloneBands(flat.bands);
    setSlotNames((prev) =>
      prev.map((n, idx) => (idx === activeSlotIdx ? `Slot ${activeSlotIdx + 1}` : n))
    );
    setPreampDb(0.0);
    setLeftBands(flatBandsL);
    setRightBands(flatBandsR);
    setLinkedStereo(true);
    setSelectedChannel(CH_LINKED);
    await sendReport(encodeFactoryResetSlot(activeSlotIdx));
    appendLog(`Reset Slot ${activeSlotIdx + 1} to Reference Flat.`);
  }, [activeSlotIdx, appendLog, sendReport, slotNames]);

  const handleApplyTemplate = useCallback(
    async (key) => {
      const p = STARTER_CURVES[key];
      if (!p) return;
      const bandsL = cloneBands(p.bands);
      const bandsR = cloneBands(p.bands);
      setPreampDb(p.preamp);
      setLeftBands(bandsL);
      setRightBands(bandsR);
      setLinkedStereo(true);
      setSelectedChannel(CH_LINKED);
      if (hidDeviceRef.current?.opened) {
        await sendReport(encodeDualMonoMode(true));
        await sendReport(encodeSetBandCount(bandsL.length, CH_LINKED));
        await sendReport(encodePreampLive(p.preamp));
        for (let i = 0; i < bandsL.length; i++) {
          await sendReport(encodeSetBandLive(i, CH_LINKED, bandsL[i]));
        }
      }
      appendLog(`Loaded "${key}" preset template into active Slot ${activeSlotIdx + 1}.`);
    },
    [activeSlotIdx, appendLog, sendReport]
  );

  const handleResetBands = useCallback(async () => {
    const count = activeBands.length;
    const fresh = createDefaultBands(count);
    replaceActiveBands(fresh);
    setPreampDb(0.0);
    for (let i = 0; i < count; i++) {
      await sendReport(encodeSetBandLive(i, selectedChannel, fresh[i]));
    }
    await sendReport(encodePreampLive(0.0));
    appendLog(`Reset ${count} EQ bands to flat (0.0 dB).`);
  }, [activeBands.length, appendLog, replaceActiveBands, selectedChannel, sendReport]);

  const handleSaveToDac = useCallback(async () => {
    if (!hidDeviceRef.current?.opened) {
      alert('Please connect to ASCENDANCE DAC via USB first.');
      return;
    }
    if (await sendReport(encodeSaveToPreset())) {
      appendLog(`Saved Slot ${activeSlotIdx + 1} (${slotNames[activeSlotIdx]}), Dynamics & Harmonics to DAC!`);
      alert('Settings permanently saved to DAC!');
    }
  }, [activeSlotIdx, appendLog, sendReport, slotNames]);

  const handleImportFile = useCallback(
    async (e) => {
      const file = e.target.files?.[0];
      if (!file) return;
      const text = await file.text();
      e.target.value = '';

      if (file.name.toLowerCase().endsWith('.json')) {
        try {
          const obj = JSON.parse(text);
          const nextPreamp =
            typeof obj.preampDb === 'number' && Number.isFinite(obj.preampDb)
              ? clamp(obj.preampDb, -12.0, 0.0)
              : preampDb;
          const nextL = sanitizeImportedBands(obj.leftBands) || leftBands;
          const nextR = sanitizeImportedBands(obj.rightBands) || cloneBands(nextL);
          const nextMixer = obj.mixer ? sanitizeMixerConfig({ ...mixer, ...obj.mixer }) : mixer;
          const wantLinked = obj.linkedStereo !== false;

          setPreampDb(nextPreamp);
          setLeftBands(nextL);
          setRightBands(nextR);
          setMixer(nextMixer);
          setLinkedStereo(wantLinked);
          setSelectedChannel(wantLinked ? CH_LINKED : CH_LEFT);

          if (obj.mixer) await sendReport(encodeMixerConfig(nextMixer));
          await sendReport(encodeDualMonoMode(wantLinked));
          await sendReport(encodePreampLive(nextPreamp));
          await sendReport(encodeSetBandCount(nextL.length, CH_LEFT));
          for (let i = 0; i < nextL.length; i++) {
            await sendReport(encodeSetBandLive(i, CH_LEFT, nextL[i]));
          }
          if (!wantLinked) {
            await sendReport(encodeSetBandCount(nextR.length, CH_RIGHT));
            for (let i = 0; i < nextR.length; i++) {
              await sendReport(encodeSetBandLive(i, CH_RIGHT, nextR[i]));
            }
          }
          appendLog(`Imported JSON profile: ${file.name}`);
        } catch (err) {
          alert(`Invalid JSON file: ${err.message}`);
        }
        return;
      }

      const parsed = parseEqualizerApoText(text, preampDb);
      if (parsed.bands.length === 0) {
        alert('No valid Equalizer APO / AutoEQ Filter lines found.');
        return;
      }
      const nextPreamp = parsed.hasExplicitPreamp
        ? parsed.preamp
        : computeRecommendedPreampDb(parsed.bands, sampleRateHz);
      setPreampDb(nextPreamp);
      replaceActiveBands(parsed.bands);
      await sendReport(encodePreampLive(nextPreamp));
      await sendReport(encodeSetBandCount(parsed.bands.length, selectedChannel));
      for (let i = 0; i < parsed.bands.length; i++) {
        await sendReport(encodeSetBandLive(i, selectedChannel, parsed.bands[i]));
      }
      const suggestedName = suggestSlotNameFromSource(file.name, text);
      appendLog(
        `Imported ${parsed.bands.length} bands from ${file.name} (Preamp ${nextPreamp.toFixed(1)} dB${suggestedName ? `, suggested slot "${suggestedName}"` : ''}).`
      );
    },
    [appendLog, leftBands, mixer, preampDb, replaceActiveBands, sampleRateHz, selectedChannel, sendReport]
  );

  const handleQuickImportAutoEq = useCallback(
    async ({ bands: nextBands, preamp: nextPreamp, slotName }) => {
      if (!Array.isArray(nextBands) || nextBands.length === 0) return;
      setPreampDb(nextPreamp);
      replaceActiveBands(nextBands);
      await sendReport(encodePreampLive(nextPreamp));
      await sendReport(encodeSetBandCount(nextBands.length, selectedChannel));
      for (let i = 0; i < nextBands.length; i++) {
        await sendReport(encodeSetBandLive(i, selectedChannel, nextBands[i]));
      }
      const safeSlot = truncateUtf8(slotName, 16);
      if (safeSlot) {
        setSlotNames((prev) => {
          const next = [...prev];
          next[activeSlotIdx] = safeSlot;
          return next;
        });
        await sendReport(encodeRenameSlot(activeSlotIdx, safeSlot));
      }
      appendLog(
        `AutoEQ Quick-Import: ${nextBands.length} bands (Preamp ${nextPreamp.toFixed(1)} dB${safeSlot ? `, Slot -> "${safeSlot}"` : ''}).`
      );
    },
    [activeSlotIdx, appendLog, replaceActiveBands, selectedChannel, sendReport]
  );

  const handleExportApo = useCallback(() => {
    downloadTextFile(
      'ascendance_peq_apo.txt',
      exportEqualizerApoText(activeBands, preampDb),
      'text/plain'
    );
    appendLog('Exported Equalizer APO .txt profile.');
  }, [activeBands, appendLog, preampDb]);

  const handleExportJson = useCallback(() => {
    const payload = {
      version: 2,
      linkedStereo,
      preampDb,
      leftBands,
      rightBands,
      mixer,
    };
    downloadTextFile(
      'ascendance_dsp_backup.json',
      JSON.stringify(payload, null, 2),
      'application/json'
    );
    appendLog('Exported full Dual-Mono + Matrix JSON backup.');
  }, [appendLog, leftBands, linkedStereo, mixer, preampDb, rightBands]);

  const handleChangeMixer = useCallback(
    (nextMixer) => {
      const safe = sanitizeMixerConfig(nextMixer);
      setMixer(safe);
      sendReport(encodeMixerConfig(safe));
    },
    [sendReport]
  );

  const handleChangeDynamics = useCallback(
    (nextDyn) => {
      const autoPre = Boolean(nextDyn.autoPreampEnabled);
      setDynamics(nextDyn);
      setDspPro((prev) => ({ ...prev, autoPreampEnabled: autoPre }));
      sendReport(encodeDynamicsConfig(nextDyn));
    },
    [sendReport]
  );

  const handleChangeHarmonics = useCallback(
    (nextHarmonics) => {
      setHarmonics(nextHarmonics);
      sendReport(encodeSetHarmonics(nextHarmonics));
    },
    [sendReport]
  );

  const handleChangeDspPro = useCallback(
    (nextPro) => {
      const autoPre = Boolean(nextPro.autoPreampEnabled);
      setDspPro(nextPro);
      setDynamics((prev) => ({ ...prev, autoPreampEnabled: autoPre }));
      sendReport(encodeSetDspPro(nextPro));
    },
    [sendReport]
  );

  const handleChangePower = useCallback(
    (autoMuteSec, oledDimSec) => {
      setDynamics((prev) => ({ ...prev, autoMuteSec, oledDimSec }));
      sendReport(encodePowerConfig(autoMuteSec, oledDimSec));
    },
    [sendReport]
  );

  const handleUploadFirFile = useCallback(
    async (file) => {
      const buf = await file.arrayBuffer();
      let taps = parseFirFileBuffer(file.name, buf);
      if (taps.length === 0) {
        alert('No valid FIR impulse samples found in file.');
        return;
      }
      const maxCap = sampleRateHz > 48000 ? 128 : 256;
      if (taps.length > maxCap) {
        appendLog(`FIR notice: truncated ${taps.length} taps to ${maxCap} for ${sampleRateHz} Hz.`);
        taps = taps.slice(0, maxCap);
      }
      if (!hidDeviceRef.current?.opened) {
        appendLog('Connect USB DAC first to upload FIR impulse taps.');
        alert('Please connect to ASCENDANCE DAC via USB before uploading FIR impulse taps.');
        return;
      }
      const packets = encodeFirChunkPackets(selectedChannel, taps, true);
      for (const pkt of packets) {
        if (!(await sendReport(pkt))) {
          appendLog('FIR upload aborted due to USB write error.');
          return;
        }
      }
      setDynamics((prev) => ({
        ...prev,
        firTapsL: selectedChannel === CH_LINKED || selectedChannel === CH_LEFT ? taps.length : prev.firTapsL,
        firTapsR:
          selectedChannel === CH_LINKED || selectedChannel === CH_RIGHT ? taps.length : prev.firTapsR,
        firEnabled: true,
      }));
      appendLog(`Uploaded ${taps.length}-tap FIR impulse from ${file.name} to Ch${selectedChannel}.`);
    },
    [appendLog, sampleRateHz, selectedChannel, sendReport]
  );

  const handleClearFir = useCallback(async () => {
    if (hidDeviceRef.current?.opened) {
      for (const pkt of encodeFirChunkPackets(selectedChannel, [], true)) {
        if (!(await sendReport(pkt))) {
          appendLog('FIR clear failed due to USB write error.');
          return;
        }
      }
    }
    setDynamics((prev) => {
      const nextL = selectedChannel === CH_LINKED || selectedChannel === CH_LEFT ? 0 : prev.firTapsL;
      const nextR = selectedChannel === CH_LINKED || selectedChannel === CH_RIGHT ? 0 : prev.firTapsR;
      return {
        ...prev,
        firTapsL: nextL,
        firTapsR: nextR,
        firEnabled: nextL === 0 && nextR === 0 ? false : prev.firEnabled,
      };
    });
    appendLog(`Cleared FIR impulse on Ch${selectedChannel}.`);
  }, [appendLog, selectedChannel, sendReport]);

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
    [appendLog, sendReport, stopClientTone]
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
      connected,
      sampleRateHz,
      activeSlotIdx,
      slotNames,
      abBypass,
      linkedStereo,
      preampDb,
      leftBands,
      rightBands,
      dynamics,
      harmonics,
      dspPro,
      mixer,
      debugState,
    });
    downloadTextFile(
      `ascendance-debug-report-${Date.now()}.json`,
      JSON.stringify(bundle, null, 2),
      'application/json'
    );
  }, [
    abBypass,
    activeSlotIdx,
    connected,
    debugState,
    dspPro,
    dynamics,
    harmonics,
    leftBands,
    linkedStereo,
    mixer,
    preampDb,
    rightBands,
    sampleRateHz,
    slotNames,
  ]);

  return {
    state: {
      linkedStereo,
      selectedChannel,
      leftBands,
      rightBands,
      activeBands,
      preampDb,
      abBypass,
      sampleRateHz,
      connected,
      activeSlotIdx,
      slotNames,
      mixer,
      dynamics,
      harmonics,
      dspPro,
      logs,
      debugState,
    },
    actions: {
      handleConnectToggle,
      handleUpdateBand,
      handleAddBand,
      handleRemoveBand,
      handleResizeBandCount,
      handleSelectChannel,
      handleToggleAb,
      handleChangePreamp,
      handleSelectSlot,
      handleRenameSlot,
      handleResetSlot,
      handleApplyTemplate,
      handleResetBands,
      handleSaveToDac,
      handleImportFile,
      handleQuickImportAutoEq,
      handleExportApo,
      handleExportJson,
      handleChangeMixer,
      handleChangeDynamics,
      handleChangeHarmonics,
      handleChangeDspPro,
      handleChangePower,
      handleUploadFirFile,
      handleClearFir,
      handleDebugProbe,
      handleDebugTelemetry,
      handleDebugLogCtrl,
      handleDebugTone,
      handleDebugBootloader,
      handleClearDebugLogs,
      handleClearHidTrace,
      handleExportDebugBundle,
    },
  };
}
