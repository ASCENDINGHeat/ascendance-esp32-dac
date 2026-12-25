import { useCallback } from 'react';
import { clamp, cloneBands } from '../dsp/biquad.js';
import {
  CH_LEFT,
  CH_LINKED,
  encodeDynamicsConfig,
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
import {
  buildFullBackupPayload,
  parseFullBackupJson,
  sanitizeDynamicsConfig,
} from '../io/backupSchema.js';

const sleepMs = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

export async function restoreParsedBackup({
  parsed,
  connected,
  sendReport,
  fetchAllSlotState,
  pushProfileToDac,
  setSlotNames,
  setMixer,
  setDynamics,
  setHarmonics,
  setDspPro,
  setActiveSlotIdx,
  setLinkedStereo,
  setSelectedChannel,
  setPreampDb,
  setLeftBands,
  setRightBands,
  onMarkClean,
  delayFn = sleepMs,
}) {
  const activeSlotIdx = clamp(Math.trunc(Number(parsed.activeSlotIdx) || 0), 0, 7);

  for (const slot of parsed.slots) {
    const slotIdx = clamp(Math.trunc(Number(slot.slotIdx) || 0), 0, 7);
    if (connected) {
      await sendReport(encodeSelectProfile(slotIdx));
      await delayFn(50);
      await pushProfileToDac({
        linked: slot.linkedStereo,
        preamp: slot.preampDb,
        left: slot.leftBands,
        right: slot.rightBands,
      });
      await sendReport(encodeRenameSlot(slotIdx, slot.name));
      await sendReport(encodeSaveToPreset());
      await delayFn(40);
    }
    setSlotNames((prev) => prev.map((n, i) => (i === slotIdx ? slot.name : n)));
  }

  if (parsed.global?.mixer) {
    setMixer(parsed.global.mixer);
    if (connected) await sendReport(encodeMixerConfig(parsed.global.mixer));
  }
  if (parsed.global?.dynamics) {
    const safeDynamics = sanitizeDynamicsConfig(parsed.global.dynamics);
    setDynamics(safeDynamics);
    if (connected) {
      await sendReport(encodeDynamicsConfig(safeDynamics));
      await sendReport(
        encodePowerConfig(safeDynamics.autoMuteSec, safeDynamics.oledDimSec)
      );
    }
  }
  if (parsed.global?.harmonics) {
    setHarmonics(parsed.global.harmonics);
    if (connected) await sendReport(encodeSetHarmonics(parsed.global.harmonics));
  }
  if (parsed.global?.dspPro) {
    setDspPro(parsed.global.dspPro);
    if (connected) await sendReport(encodeSetDspPro(parsed.global.dspPro));
  }
  if (connected) {
    await sendReport(encodeSelectProfile(activeSlotIdx));
    await delayFn(60);
    await sendReport(encodeSaveToPreset());
    // Allow firmware NVS commit (0x05) to settle before querying active slot state.
    await delayFn(40);
    await fetchAllSlotState();
  } else {
    const targetSlot =
      parsed.slots.find(
        (s) => clamp(Math.trunc(Number(s.slotIdx) || 0), 0, 7) === activeSlotIdx
      ) || parsed.slots[0];
    const targetSlotIdx = clamp(Math.trunc(Number(targetSlot.slotIdx) || 0), 0, 7);
    setActiveSlotIdx(targetSlotIdx);
    setLinkedStereo(targetSlot.linkedStereo);
    setSelectedChannel(targetSlot.linkedStereo ? CH_LINKED : CH_LEFT);
    setPreampDb(targetSlot.preampDb);
    setLeftBands(targetSlot.leftBands);
    setRightBands(targetSlot.rightBands);
  }
  onMarkClean?.(true);
}

export function usePresetTransfer({
  hidDeviceRef,
  sendReport,
  fetchAllSlotState,
  appendLog,
  replaceActiveBands,
  pushProfileToDac,
  onRecordMutation,
  onMarkClean,
  liveStateRef,
  setBackupBusy,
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
  dynamics,
  setDynamics,
  harmonics,
  setHarmonics,
  dspPro,
  setDspPro,
}) {
  const handleExportFullBackup = useCallback(async () => {
    setBackupBusy(true);
    try {
      const slots = [];
      if (hidDeviceRef.current?.opened) {
        const origSlot = activeSlotIdx;
        for (let s = 0; s < 8; s++) {
          await sendReport(encodeSelectProfile(s));
          await fetchAllSlotState();
          await sleepMs(160);
          const cur = liveStateRef.current;
          slots.push({
            slotIdx: s,
            name: cur.slotNames[s] || `Slot ${s + 1}`,
            linkedStereo: cur.linkedStereo,
            preampDb: cur.preampDb,
            leftBands: cloneBands(cur.leftBands),
            rightBands: cloneBands(cur.rightBands),
          });
        }
        await sendReport(encodeSelectProfile(origSlot));
        await fetchAllSlotState();
      } else {
        slots.push({
          slotIdx: activeSlotIdx,
          name: slotNames[activeSlotIdx] || `Slot ${activeSlotIdx + 1}`,
          linkedStereo,
          preampDb,
          leftBands: cloneBands(leftBands),
          rightBands: cloneBands(rightBands),
        });
      }

      const payload = buildFullBackupPayload({
        activeSlotIdx,
        slots,
        mixer,
        dynamics,
        harmonics,
        dspPro,
      });
      downloadTextFile(
        'ascendance_8slot_backup.json',
        JSON.stringify(payload, null, 2),
        'application/json'
      );
      appendLog(`Exported ${slots.length}-slot ASCENDANCE JSON backup.`);
    } finally {
      setBackupBusy(false);
    }
  }, [
    activeSlotIdx,
    appendLog,
    dspPro,
    dynamics,
    fetchAllSlotState,
    harmonics,
    hidDeviceRef,
    leftBands,
    linkedStereo,
    liveStateRef,
    mixer,
    preampDb,
    rightBands,
    sendReport,
    setBackupBusy,
    slotNames,
  ]);

  const handleRestoreFullBackup = useCallback(
    async (e) => {
      const file = e.target.files?.[0];
      if (!file) return;
      const text = await file.text();
      e.target.value = '';
      setBackupBusy(true);
      try {
        const parsed = parseFullBackupJson(text);
        if (parsed.kind === 'singleSlot') {
          onRecordMutation?.();
          setLinkedStereo(parsed.linkedStereo);
          setSelectedChannel(parsed.linkedStereo ? CH_LINKED : CH_LEFT);
          setPreampDb(parsed.preampDb);
          setLeftBands(parsed.leftBands);
          setRightBands(parsed.rightBands);
          if (parsed.mixer) {
            setMixer(parsed.mixer);
            await sendReport(encodeMixerConfig(parsed.mixer));
          }
          await pushProfileToDac({
            linked: parsed.linkedStereo,
            preamp: parsed.preampDb,
            left: parsed.leftBands,
            right: parsed.rightBands,
          });
          appendLog(`Restored single-slot JSON from ${file.name}.`);
          return;
        }

        const connected = Boolean(hidDeviceRef.current?.opened);
        await restoreParsedBackup({
          parsed,
          connected,
          sendReport,
          fetchAllSlotState,
          pushProfileToDac,
          setSlotNames,
          setMixer,
          setDynamics,
          setHarmonics,
          setDspPro,
          setActiveSlotIdx,
          setLinkedStereo,
          setSelectedChannel,
          setPreampDb,
          setLeftBands,
          setRightBands,
          onMarkClean,
        });
        appendLog(`Restored ${parsed.slots.length}-slot backup from ${file.name}.`);
      } catch (err) {
        alert(`Backup restore error: ${err.message}`);
      } finally {
        setBackupBusy(false);
      }
    },
    [
      appendLog,
      fetchAllSlotState,
      hidDeviceRef,
      onMarkClean,
      onRecordMutation,
      pushProfileToDac,
      sendReport,
      setActiveSlotIdx,
      setBackupBusy,
      setDspPro,
      setDynamics,
      setHarmonics,
      setLeftBands,
      setLinkedStereo,
      setMixer,
      setPreampDb,
      setRightBands,
      setSelectedChannel,
      setSlotNames,
    ]
  );

  const handleImportFile = useCallback(
    async (e) => {
      const file = e.target.files?.[0];
      if (!file) return;
      const text = await file.text();
      e.target.value = '';

      if (file.name.toLowerCase().endsWith('.json')) {
        try {
          const obj = JSON.parse(text);
          if (Array.isArray(obj.slots)) {
            await handleRestoreFullBackup({ target: { files: [new File([text], file.name)], value: '' } });
            return;
          }
          onRecordMutation?.();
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
          await pushProfileToDac({ linked: wantLinked, preamp: nextPreamp, left: nextL, right: nextR });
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
      onRecordMutation?.();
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
      handleRestoreFullBackup,
      leftBands,
      mixer,
      onRecordMutation,
      preampDb,
      pushProfileToDac,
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
      onRecordMutation?.();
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
    [
      activeSlotIdx,
      appendLog,
      onRecordMutation,
      replaceActiveBands,
      selectedChannel,
      sendReport,
      setPreampDb,
      setSlotNames,
    ]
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
    handleExportFullBackup,
    handleRestoreFullBackup,
    handleImportFile,
    handleQuickImportAutoEq,
    handleExportApo,
    handleExportJson,
  };
}
