import { useCallback } from 'react';
import { STARTER_CURVES, clamp, cloneBands } from '../dsp/biquad.js';
import {
  CH_LEFT,
  CH_LINKED,
  CH_RIGHT,
  encodeDualMonoMode,
  encodeFactoryResetSlot,
  encodeMixerConfig,
  encodePreampLive,
  encodeRenameSlot,
  encodeSaveToPreset,
  encodeSelectProfile,
  encodeSetBandCount,
  encodeSetBandLive,
  sanitizeMixerConfig,
  truncateUtf8,
} from '../hid/protocol.js';
import {
  computeRecommendedPreampDb,
  downloadTextFile,
  exportEqualizerApoText,
  parseEqualizerApoText,
  sanitizeImportedBands,
  suggestSlotNameFromSource,
} from '../io/fileParsers.js';

export function usePresetLibrary({
  hidDeviceRef,
  sendReport,
  fetchAllSlotState,
  appendLog,
  replaceActiveBands,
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
}) {
  const handleSelectSlot = useCallback(
    async (slot) => {
      setActiveSlotIdx(slot);
      await sendReport(encodeSelectProfile(slot));
      if (hidDeviceRef.current?.opened) {
        await fetchAllSlotState();
      }
      appendLog(`Switched to Slot ${slot + 1}: ${slotNames[slot]}`);
    },
    [appendLog, fetchAllSlotState, hidDeviceRef, sendReport, setActiveSlotIdx, slotNames]
  );

  const handleRenameSlot = useCallback(async () => {
    const current = slotNames[activeSlotIdx] || `Slot ${activeSlotIdx + 1}`;
    const entered = prompt(`Rename Slot ${activeSlotIdx + 1} (max 16 UTF-8 bytes):`, current);
    if (entered === null) return;
    const trimmed = truncateUtf8(entered, 16) || `Slot ${activeSlotIdx + 1}`;
    setSlotNames((prev) => prev.map((n, idx) => (idx === activeSlotIdx ? trimmed : n)));
    await sendReport(encodeRenameSlot(activeSlotIdx, trimmed));
    appendLog(`Renamed Slot ${activeSlotIdx + 1} to "${trimmed}" and saved to DAC.`);
  }, [activeSlotIdx, appendLog, sendReport, setSlotNames, slotNames]);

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
  }, [
    activeSlotIdx,
    appendLog,
    sendReport,
    setLeftBands,
    setLinkedStereo,
    setPreampDb,
    setRightBands,
    setSelectedChannel,
    setSlotNames,
    slotNames,
  ]);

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
    [
      activeSlotIdx,
      appendLog,
      hidDeviceRef,
      sendReport,
      setLeftBands,
      setLinkedStereo,
      setPreampDb,
      setRightBands,
      setSelectedChannel,
    ]
  );

  const handleSaveToDac = useCallback(async () => {
    if (!hidDeviceRef.current?.opened) {
      alert('Please connect to ASCENDANCE DAC via USB first.');
      return;
    }
    if (await sendReport(encodeSaveToPreset())) {
      appendLog(`Saved Slot ${activeSlotIdx + 1} (${slotNames[activeSlotIdx]}), Dynamics & Harmonics to DAC!`);
      alert('Settings permanently saved to DAC!');
    }
  }, [activeSlotIdx, appendLog, hidDeviceRef, sendReport, slotNames]);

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
    [
      appendLog,
      leftBands,
      mixer,
      preampDb,
      replaceActiveBands,
      sampleRateHz,
      selectedChannel,
      sendReport,
      setLeftBands,
      setLinkedStereo,
      setMixer,
      setPreampDb,
      setRightBands,
      setSelectedChannel,
    ]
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
    [activeSlotIdx, appendLog, replaceActiveBands, selectedChannel, sendReport, setPreampDb, setSlotNames]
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

  return {
    handleSelectSlot,
    handleRenameSlot,
    handleResetSlot,
    handleApplyTemplate,
    handleSaveToDac,
    handleImportFile,
    handleQuickImportAutoEq,
    handleExportApo,
    handleExportJson,
  };
}
