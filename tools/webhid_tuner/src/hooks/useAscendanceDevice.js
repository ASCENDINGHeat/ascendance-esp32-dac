import { useCallback, useMemo, useRef, useState } from 'react';
import { cloneBands, createDefaultBands, resizeBandList } from '../dsp/biquad.js';
import {
  CH_LEFT,
  CH_LINKED,
  CH_RIGHT,
  DEFAULT_DSP_PRO,
  DEFAULT_DYNAMICS,
  DEFAULT_HARMONICS,
  DEFAULT_MIXER,
  decodeInputReport,
  defaultSlotNames,
  encodeDualMonoMode,
  encodeDynamicsConfig,
  encodeMixerConfig,
  encodePreampLive,
  encodeSetBandCount,
  encodeSetBandLive,
  encodeSetDspPro,
  encodeSetHarmonics,
  sanitizeMixerConfig,
} from '../hid/protocol.js';
import { useHidTransport } from './useHidTransport.js';
import { useDspActions } from './useDspActions.js';
import { usePresetLibrary } from './usePresetLibrary.js';
import { useDebugSuite } from './useDebugSuite.js';
import { useTuningHistory } from './useTuningHistory.js';

export function classifyExtStateResync({
  prevSlot,
  nextSlot,
  backupBusy = false,
  resyncInFlight = false,
}) {
  if (
    !Number.isInteger(nextSlot) ||
    nextSlot < 0 ||
    nextSlot >= 8 ||
    nextSlot === prevSlot ||
    backupBusy
  ) {
    return 'none';
  }
  return resyncInFlight ? 'queue' : 'sync';
}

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

export function useAscendanceDevice({ onClearSelection, enableDebugSuite = false } = {}) {
  const [linkedStereo, setLinkedStereo] = useState(true);
  const [selectedChannel, setSelectedChannel] = useState(CH_LINKED);
  const [leftBands, setLeftBands] = useState(() => createDefaultBands(5));
  const [rightBands, setRightBands] = useState(() => createDefaultBands(5));
  const [preampDb, setPreampDb] = useState(0.0);
  const [abBypass, setAbBypass] = useState(false);
  const [sampleRateHz, setSampleRateHz] = useState(48000);
  const [activeSlotIdx, setActiveSlotIdx] = useState(0);
  const [slotNames, setSlotNames] = useState(() => defaultSlotNames());
  const [mixer, setMixer] = useState(() => ({ ...DEFAULT_MIXER }));
  const [dynamics, setDynamics] = useState(() => ({ ...DEFAULT_DYNAMICS }));
  const [harmonics, setHarmonics] = useState(() => ({ ...DEFAULT_HARMONICS }));
  const [dspPro, setDspPro] = useState(() => ({ ...DEFAULT_DSP_PRO }));
  const [logs, setLogs] = useState([]);

  const hidDeviceRef = useRef(null);
  const selectedChannelRef = useRef(selectedChannel);
  selectedChannelRef.current = selectedChannel;
  const activeSlotIdxRef = useRef(0);
  const backupBusyRef = useRef(false);
  const resyncInFlightRef = useRef(false);
  const resyncPendingRef = useRef(false);

  const setActiveSlotIdxSynced = useCallback((nextOrUpdater) => {
    if (typeof nextOrUpdater === 'function') {
      setActiveSlotIdx((prev) => {
        const next = nextOrUpdater(prev);
        activeSlotIdxRef.current = next;
        return next;
      });
    } else {
      activeSlotIdxRef.current = nextOrUpdater;
      setActiveSlotIdx(nextOrUpdater);
    }
  }, []);

  const liveStateRef = useRef(null);
  liveStateRef.current = {
    linkedStereo,
    selectedChannel,
    leftBands,
    rightBands,
    preampDb,
    slotNames,
    mixer,
    dynamics,
    harmonics,
    dspPro,
  };

  const recordHidTraceRef = useRef(null);
  const onInputReportRef = useRef(null);
  const onConnectedRef = useRef(null);
  const onDisconnectedRef = useRef(null);

  const activeBands = selectedChannel === CH_RIGHT ? rightBands : leftBands;

  const appendLog = useCallback((msg) => {
    const time = new Date().toLocaleTimeString();
    setLogs((prev) => [`[${time}] ${msg}`, ...prev].slice(0, 100));
  }, []);

  const history = useTuningHistory(liveStateRef.current);

  const recordMutation = useCallback(
    (coalesceKey = '') => {
      history.recordBeforeMutation(liveStateRef.current, coalesceKey);
    },
    [history]
  );

  const markClean = useCallback(
    (clearStacks = false) => {
      history.markClean(liveStateRef.current, clearStacks);
    },
    [history]
  );

  const transport = useHidTransport({
    hidDeviceRef,
    appendLog,
    recordHidTraceRef,
    onInputReportRef,
    onConnectedRef,
    onDisconnectedRef,
  });

  const runSlotResync = useCallback(() => {
    resyncInFlightRef.current = true;
    transport
      .fetchAllSlotState()
      .then(() => {
        if (hidDeviceRef.current?.opened) markClean(true);
      })
      .catch(() => {})
      .finally(() => {
        // Queue at most one follow-up sync if another hardware slot switch arrived mid-transfer.
        if (resyncPendingRef.current && !backupBusyRef.current && hidDeviceRef.current?.opened) {
          resyncPendingRef.current = false;
          runSlotResync();
        } else {
          resyncPendingRef.current = false;
          resyncInFlightRef.current = false;
        }
      });
  }, [markClean, transport]);

  const applySnapshot = useCallback(
    async (snap, label) => {
      if (!snap) return;
      setLinkedStereo(snap.linkedStereo);
      setSelectedChannel(snap.selectedChannel);
      setLeftBands(cloneBands(snap.leftBands));
      setRightBands(cloneBands(snap.rightBands));
      setPreampDb(snap.preampDb);
      setMixer({ ...DEFAULT_MIXER, ...snap.mixer });
      setDynamics({ ...DEFAULT_DYNAMICS, ...snap.dynamics });
      setHarmonics({ ...DEFAULT_HARMONICS, ...snap.harmonics });
      setDspPro({ ...DEFAULT_DSP_PRO, ...snap.dspPro });

      if (hidDeviceRef.current?.opened) {
        await transport.sendReport(encodeDualMonoMode(snap.linkedStereo));
        await transport.sendReport(encodePreampLive(snap.preampDb));
        if (snap.linkedStereo) {
          await transport.sendReport(encodeSetBandCount(snap.leftBands.length, CH_LINKED));
          for (let i = 0; i < snap.leftBands.length; i++) {
            await transport.sendReport(encodeSetBandLive(i, CH_LINKED, snap.leftBands[i]));
          }
        } else {
          await transport.sendReport(encodeSetBandCount(snap.leftBands.length, CH_LEFT));
          for (let i = 0; i < snap.leftBands.length; i++) {
            await transport.sendReport(encodeSetBandLive(i, CH_LEFT, snap.leftBands[i]));
          }
          await transport.sendReport(encodeSetBandCount(snap.rightBands.length, CH_RIGHT));
          for (let i = 0; i < snap.rightBands.length; i++) {
            await transport.sendReport(encodeSetBandLive(i, CH_RIGHT, snap.rightBands[i]));
          }
        }
        await transport.sendReport(encodeMixerConfig(snap.mixer));
        await transport.sendReport(encodeDynamicsConfig(snap.dynamics));
        await transport.sendReport(encodeSetHarmonics(snap.harmonics));
        await transport.sendReport(encodeSetDspPro(snap.dspPro));
      }
      if (label) appendLog(label);
    },
    [appendLog, transport]
  );

  const handleUndo = useCallback(async () => {
    const target = history.popUndo(liveStateRef.current);
    if (target) await applySnapshot(target, 'Undo last tuning change.');
  }, [applySnapshot, history]);

  const handleRedo = useCallback(async () => {
    const target = history.popRedo(liveStateRef.current);
    if (target) await applySnapshot(target, 'Redo tuning change.');
  }, [applySnapshot, history]);

  const handleRevert = useCallback(async () => {
    if (hidDeviceRef.current?.opened) {
      await transport.fetchAllSlotState();
      markClean(true);
      appendLog('Reverted unsaved changes from DAC.');
      return;
    }
    const saved = history.getSavedSnapshot();
    await applySnapshot(saved, 'Reverted unsaved changes.');
    markClean(true);
  }, [appendLog, applySnapshot, history, markClean, transport]);

  const debugSnapshot = useMemo(
    () => ({
      connected: transport.connected,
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
    }),
    [
      abBypass,
      activeSlotIdx,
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
      transport.connected,
    ]
  );

  const debug = useDebugSuite({
    enableDebugSuite,
    hidDeviceRef,
    sendReport: transport.sendReport,
    appendLog,
    snapshot: debugSnapshot,
  });

  const handleInputReport = useCallback(
    (evt) => {
      debug.recordHidTrace('RX', evt.data);
      const decoded = decodeInputReport(evt.data);
      if (!decoded) return;

      if (debug.handleDebugReport(decoded)) return;

      if (decoded.kind === 'mixer') {
        setMixer(decoded.mixer);
        return;
      }

      if (decoded.kind === 'extState') {
        const prevSlot = activeSlotIdxRef.current;
        if (decoded.slotIdx >= 0 && decoded.slotIdx < 8) {
          activeSlotIdxRef.current = decoded.slotIdx;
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

        // 0xFD does not carry per-slot bands/preamp/linkedStereo, so resync when the DAC switches slots.
        const resyncAction = classifyExtStateResync({
          prevSlot,
          nextSlot: decoded.slotIdx,
          backupBusy: backupBusyRef.current,
          resyncInFlight: resyncInFlightRef.current,
        });
        if (resyncAction === 'queue') {
          resyncPendingRef.current = true;
        } else if (resyncAction === 'sync') {
          runSlotResync();
        }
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
        if (decoded.activeSlot >= 0 && decoded.activeSlot < 8) {
          activeSlotIdxRef.current = decoded.activeSlot;
          setActiveSlotIdx(decoded.activeSlot);
        }
        setMixer((prev) => sanitizeMixerConfig({ ...prev, ...decoded.mixerPartial }));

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
    [debug, runSlotResync]
  );

  recordHidTraceRef.current = debug.recordHidTrace;
  onInputReportRef.current = handleInputReport;
  onConnectedRef.current = () => {
    markClean(true);
    if (enableDebugSuite) return debug.handleDebugProbe();
    return undefined;
  };
  onDisconnectedRef.current = () => {
    resyncPendingRef.current = false;
    resyncInFlightRef.current = false;
    markClean(true);
    debug.resetDebugOnDisconnect();
  };

  const dspActions = useDspActions({
    hidDeviceRef,
    sendReport: transport.sendReport,
    appendLog,
    onClearSelection,
    linkedStereo,
    setLinkedStereo,
    selectedChannel,
    setSelectedChannel,
    leftBands,
    setLeftBands,
    setRightBands,
    activeBands,
    setPreampDb,
    abBypass,
    setAbBypass,
    sampleRateHz,
    setMixer,
    setDynamics,
    setHarmonics,
    dspPro,
    setDspPro,
  });

  const presetActions = usePresetLibrary({
    hidDeviceRef,
    sendReport: transport.sendReport,
    fetchAllSlotState: transport.fetchAllSlotState,
    appendLog,
    replaceActiveBands: dspActions.replaceActiveBands,
    onRecordMutation: recordMutation,
    onMarkClean: markClean,
    liveStateRef,
    activeSlotIdx,
    setActiveSlotIdx: setActiveSlotIdxSynced,
    slotNames,
    setSlotNames,
    linkedStereo,
    setLinkedStereo,
    selectedChannel,
    setSelectedChannel,
    leftBands,
    setLeftBands,
    rightBands,
    setRightBands,
    activeBands,
    preampDb,
    setPreampDb,
    sampleRateHz,
    mixer,
    setMixer,
    dynamics,
    setDynamics,
    harmonics,
    setHarmonics,
    dspPro,
    setDspPro,
  });

  backupBusyRef.current = presetActions.backupBusy;

  const runWithBackupBusyRef = useCallback(
    (fn) =>
      async (...args) => {
        backupBusyRef.current = true;
        try {
          return await fn(...args);
        } finally {
          backupBusyRef.current = false;
        }
      },
    []
  );

  const wrap = useCallback(
    (fn, coalesceKey = '') =>
      (...args) => {
        recordMutation(coalesceKey);
        return fn(...args);
      },
    [recordMutation]
  );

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
      connected: transport.connected,
      activeSlotIdx,
      slotNames,
      mixer,
      dynamics,
      harmonics,
      dspPro,
      logs,
      isDirty: history.isDirty,
      canUndo: history.canUndo,
      canRedo: history.canRedo,
      localPresets: presetActions.localPresets,
      backupBusy: presetActions.backupBusy,
      debugState: debug.debugState,
    },
    actions: {
      handleConnectToggle: transport.handleConnectToggle,
      handleUndo,
      handleRedo,
      handleRevert,
      handleUpdateBand: (idx, nextBand, immediate) => {
        recordMutation(`band_${idx}`);
        return dspActions.handleUpdateBand(idx, nextBand, immediate);
      },
      handleSendLiveBand: dspActions.handleSendLiveBand,
      handleSwitchToGeq: wrap(dspActions.handleSwitchToGeq),
      handleAddBand: wrap(dspActions.handleAddBand),
      handleRemoveBand: wrap(dspActions.handleRemoveBand),
      handleResizeBandCount: wrap(dspActions.handleResizeBandCount),
      handleSelectChannel: dspActions.handleSelectChannel,
      handleToggleAb: dspActions.handleToggleAb,
      handleChangePreamp: wrap(dspActions.handleChangePreamp, 'preamp'),
      handleSelectSlot: presetActions.handleSelectSlot,
      handleRenameSlot: presetActions.handleRenameSlot,
      handleResetSlot: presetActions.handleResetSlot,
      handleApplyTemplate: presetActions.handleApplyTemplate,
      handleResetBands: wrap(dspActions.handleResetBands),
      handleSaveToDac: presetActions.handleSaveToDac,
      handleSaveLocalPreset: presetActions.handleSaveLocalPreset,
      handleOverwriteLocalPreset: presetActions.handleOverwriteLocalPreset,
      handlePreviewLocalPreset: presetActions.handlePreviewLocalPreset,
      handlePushLocalPresetToSlot: presetActions.handlePushLocalPresetToSlot,
      handleDeleteLocalPreset: presetActions.handleDeleteLocalPreset,
      handleExportFullBackup: runWithBackupBusyRef(presetActions.handleExportFullBackup),
      handleRestoreFullBackup: runWithBackupBusyRef(presetActions.handleRestoreFullBackup),
      handleImportFile: presetActions.handleImportFile,
      handleQuickImportAutoEq: presetActions.handleQuickImportAutoEq,
      handleExportApo: presetActions.handleExportApo,
      handleExportJson: presetActions.handleExportJson,
      handleChangeMixer: wrap(dspActions.handleChangeMixer, 'mixer'),
      handleChangeDynamics: wrap(dspActions.handleChangeDynamics, 'dynamics'),
      handleChangeHarmonics: wrap(dspActions.handleChangeHarmonics, 'harmonics'),
      handleChangeDspPro: wrap(dspActions.handleChangeDspPro, 'dspPro'),
      handleChangeTone: wrap(dspActions.handleChangeTone, 'tone'),
      handleChangePower: wrap(dspActions.handleChangePower, 'power'),
      handleUploadFirFile: dspActions.handleUploadFirFile,
      handleClearFir: dspActions.handleClearFir,
      handleDebugProbe: debug.handleDebugProbe,
      handleDebugTelemetry: debug.handleDebugTelemetry,
      handleDebugLogCtrl: debug.handleDebugLogCtrl,
      handleDebugTone: debug.handleDebugTone,
      handleDebugBootloader: debug.handleDebugBootloader,
      handleClearDebugLogs: debug.handleClearDebugLogs,
      handleClearHidTrace: debug.handleClearHidTrace,
      handleExportDebugBundle: debug.handleExportDebugBundle,
    },
  };
}
