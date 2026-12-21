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
  sanitizeMixerConfig,
} from '../hid/protocol.js';
import { useHidTransport } from './useHidTransport.js';
import { useDspActions } from './useDspActions.js';
import { usePresetLibrary } from './usePresetLibrary.js';
import { useDebugSuite } from './useDebugSuite.js';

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

  const recordHidTraceRef = useRef(null);
  const onInputReportRef = useRef(null);
  const onConnectedRef = useRef(null);
  const onDisconnectedRef = useRef(null);

  const activeBands = selectedChannel === CH_RIGHT ? rightBands : leftBands;

  const appendLog = useCallback((msg) => {
    const time = new Date().toLocaleTimeString();
    setLogs((prev) => [`[${time}] ${msg}`, ...prev].slice(0, 100));
  }, []);

  const transport = useHidTransport({
    hidDeviceRef,
    appendLog,
    recordHidTraceRef,
    onInputReportRef,
    onConnectedRef,
    onDisconnectedRef,
  });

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
    [debug]
  );

  recordHidTraceRef.current = debug.recordHidTrace;
  onInputReportRef.current = handleInputReport;
  onConnectedRef.current = () => {
    if (enableDebugSuite) return debug.handleDebugProbe();
    return undefined;
  };
  onDisconnectedRef.current = debug.resetDebugOnDisconnect;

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
    activeSlotIdx,
    setActiveSlotIdx,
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
  });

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
      debugState: debug.debugState,
    },
    actions: {
      handleConnectToggle: transport.handleConnectToggle,
      handleUpdateBand: dspActions.handleUpdateBand,
      handleSendLiveBand: dspActions.handleSendLiveBand,
      handleSwitchToGeq: dspActions.handleSwitchToGeq,
      handleAddBand: dspActions.handleAddBand,
      handleRemoveBand: dspActions.handleRemoveBand,
      handleResizeBandCount: dspActions.handleResizeBandCount,
      handleSelectChannel: dspActions.handleSelectChannel,
      handleToggleAb: dspActions.handleToggleAb,
      handleChangePreamp: dspActions.handleChangePreamp,
      handleSelectSlot: presetActions.handleSelectSlot,
      handleRenameSlot: presetActions.handleRenameSlot,
      handleResetSlot: presetActions.handleResetSlot,
      handleApplyTemplate: presetActions.handleApplyTemplate,
      handleResetBands: dspActions.handleResetBands,
      handleSaveToDac: presetActions.handleSaveToDac,
      handleImportFile: presetActions.handleImportFile,
      handleQuickImportAutoEq: presetActions.handleQuickImportAutoEq,
      handleExportApo: presetActions.handleExportApo,
      handleExportJson: presetActions.handleExportJson,
      handleChangeMixer: dspActions.handleChangeMixer,
      handleChangeDynamics: dspActions.handleChangeDynamics,
      handleChangeHarmonics: dspActions.handleChangeHarmonics,
      handleChangeDspPro: dspActions.handleChangeDspPro,
      handleChangeTone: dspActions.handleChangeTone,
      handleChangePower: dspActions.handleChangePower,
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
