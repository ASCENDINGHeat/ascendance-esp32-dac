import { useCallback, useState } from 'react';
import { STARTER_CURVES, clamp, cloneBands } from '../dsp/biquad.js';
import {
  CH_LEFT,
  CH_LINKED,
  CH_RIGHT,
  encodeDualMonoMode,
  encodeFactoryResetSlot,
  encodePreampLive,
  encodeRenameSlot,
  encodeSaveToPreset,
  encodeSelectProfile,
  encodeSetBandCount,
  encodeSetBandLive,
  encodeSetDspPro,
  truncateUtf8,
} from '../hid/protocol.js';
import { loadLocalPresets, saveLocalPresets } from '../io/backupSchema.js';
import { usePresetTransfer } from './usePresetTransfer.js';

const sleepMs = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

export function usePresetLibrary(params) {
  const {
    hidDeviceRef,
    sendReport,
    fetchAllSlotState,
    appendLog,
    onRecordMutation,
    onMarkClean,
    activeSlotIdx,
    setActiveSlotIdx,
    slotNames,
    setSlotNames,
    linkedStereo,
    setLinkedStereo,
    setSelectedChannel,
    leftBands,
    setLeftBands,
    rightBands,
    setRightBands,
    preampDb,
    setPreampDb,
    dspPro,
    setDspPro,
  } = params;

  const [localPresets, setLocalPresets] = useState(() => loadLocalPresets());
  const [backupBusy, setBackupBusy] = useState(false);

  const pushProfileToDac = useCallback(
    async ({ linked, preamp, left, right }) => {
      await sendReport(encodeDualMonoMode(linked));
      await sendReport(encodePreampLive(preamp));
      if (linked) {
        await sendReport(encodeSetBandCount(left.length, CH_LINKED));
        for (let i = 0; i < left.length; i++) {
          await sendReport(encodeSetBandLive(i, CH_LINKED, left[i]));
        }
      } else {
        await sendReport(encodeSetBandCount(left.length, CH_LEFT));
        for (let i = 0; i < left.length; i++) {
          await sendReport(encodeSetBandLive(i, CH_LEFT, left[i]));
        }
        await sendReport(encodeSetBandCount(right.length, CH_RIGHT));
        for (let i = 0; i < right.length; i++) {
          await sendReport(encodeSetBandLive(i, CH_RIGHT, right[i]));
        }
      }
    },
    [sendReport]
  );

  const transfer = usePresetTransfer({
    ...params,
    pushProfileToDac,
    setBackupBusy,
  });

  const handleSelectSlot = useCallback(
    async (slot) => {
      setActiveSlotIdx(slot);
      await sendReport(encodeSelectProfile(slot));
      if (hidDeviceRef.current?.opened) {
        await fetchAllSlotState();
      }
      onMarkClean?.(true);
      appendLog(`Switched to Slot ${slot + 1}: ${slotNames[slot]}`);
    },
    [appendLog, fetchAllSlotState, hidDeviceRef, onMarkClean, sendReport, setActiveSlotIdx, slotNames]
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
    setSlotNames((prev) =>
      prev.map((n, idx) => (idx === activeSlotIdx ? `Slot ${activeSlotIdx + 1}` : n))
    );
    setPreampDb(0.0);
    setLeftBands(cloneBands(flat.bands));
    setRightBands(cloneBands(flat.bands));
    setLinkedStereo(true);
    setSelectedChannel(CH_LINKED);
    await sendReport(encodeFactoryResetSlot(activeSlotIdx));
    onMarkClean?.(true);
    appendLog(`Reset Slot ${activeSlotIdx + 1} to Reference Flat.`);
  }, [
    activeSlotIdx,
    appendLog,
    onMarkClean,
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
      onRecordMutation?.();
      const bandsL = cloneBands(p.bands);
      const bandsR = cloneBands(p.bands);
      setPreampDb(p.preamp);
      setLeftBands(bandsL);
      setRightBands(bandsR);
      setLinkedStereo(true);
      setSelectedChannel(CH_LINKED);
      if (hidDeviceRef.current?.opened) {
        await pushProfileToDac({ linked: true, preamp: p.preamp, left: bandsL, right: bandsR });
      }
      appendLog(`Loaded "${key}" preset template into active Slot ${activeSlotIdx + 1}.`);
    },
    [
      activeSlotIdx,
      appendLog,
      hidDeviceRef,
      onRecordMutation,
      pushProfileToDac,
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
      onMarkClean?.(false);
      appendLog(`Saved Slot ${activeSlotIdx + 1} (${slotNames[activeSlotIdx]}), Dynamics & Harmonics to DAC!`);
    }
  }, [activeSlotIdx, appendLog, hidDeviceRef, onMarkClean, sendReport, slotNames]);

  const handleSaveLocalPreset = useCallback(
    (name) => {
      const safeName = truncateUtf8(name, 32) || 'Untitled Preset';
      const entry = {
        id: `lp_${Date.now()}_${Math.random().toString(36).slice(2, 7)}`,
        name: safeName,
        updatedAt: new Date().toISOString(),
        linkedStereo,
        preampDb,
        leftBands: cloneBands(leftBands),
        rightBands: cloneBands(rightBands),
        toneBassDb: dspPro.toneBassDb ?? 0.0,
        toneTrebleDb: dspPro.toneTrebleDb ?? 0.0,
      };
      setLocalPresets((prev) => {
        const next = [entry, ...prev];
        saveLocalPresets(next);
        return next;
      });
      appendLog(`Saved local preset "${safeName}".`);
    },
    [appendLog, dspPro.toneBassDb, dspPro.toneTrebleDb, leftBands, linkedStereo, preampDb, rightBands]
  );

  const handleOverwriteLocalPreset = useCallback(
    (id) => {
      setLocalPresets((prev) => {
        const target = prev.find((p) => p.id === id);
        if (!target) return prev;
        const next = prev.map((p) =>
          p.id === id
            ? {
                ...p,
                updatedAt: new Date().toISOString(),
                linkedStereo,
                preampDb,
                leftBands: cloneBands(leftBands),
                rightBands: cloneBands(rightBands),
                toneBassDb: dspPro.toneBassDb ?? 0.0,
                toneTrebleDb: dspPro.toneTrebleDb ?? 0.0,
              }
            : p
        );
        saveLocalPresets(next);
        appendLog(`Overwrote local preset "${target.name}" with current tuning.`);
        return next;
      });
    },
    [appendLog, dspPro.toneBassDb, dspPro.toneTrebleDb, leftBands, linkedStereo, preampDb, rightBands]
  );

  const handlePreviewLocalPreset = useCallback(
    async (preset) => {
      if (!preset) return;
      onRecordMutation?.();
      const left = cloneBands(preset.leftBands);
      const right = cloneBands(preset.rightBands || preset.leftBands);
      const linked = preset.linkedStereo !== false;
      const nextPro = {
        ...dspPro,
        toneBassDb: clamp(Number(preset.toneBassDb) || 0, -6.0, 6.0),
        toneTrebleDb: clamp(Number(preset.toneTrebleDb) || 0, -6.0, 6.0),
      };
      setLinkedStereo(linked);
      setSelectedChannel(linked ? CH_LINKED : CH_LEFT);
      setPreampDb(preset.preampDb);
      setLeftBands(left);
      setRightBands(right);
      setDspPro(nextPro);
      await pushProfileToDac({ linked, preamp: preset.preampDb, left, right });
      await sendReport(encodeSetDspPro(nextPro));
      appendLog(`Previewing local preset "${preset.name}" live.`);
    },
    [
      appendLog,
      dspPro,
      onRecordMutation,
      pushProfileToDac,
      sendReport,
      setDspPro,
      setLeftBands,
      setLinkedStereo,
      setPreampDb,
      setRightBands,
      setSelectedChannel,
    ]
  );

  const handlePushLocalPresetToSlot = useCallback(
    async (preset, targetSlot) => {
      if (!preset || !hidDeviceRef.current?.opened) return;
      const slot = clamp(targetSlot, 0, 7);
      setBackupBusy(true);
      try {
        const left = cloneBands(preset.leftBands);
        const right = cloneBands(preset.rightBands || preset.leftBands);
        const linked = preset.linkedStereo !== false;
        const slotLabel = truncateUtf8(preset.name, 16) || `Slot ${slot + 1}`;
        setActiveSlotIdx(slot);
        await sendReport(encodeSelectProfile(slot));
        await sleepMs(60);
        await pushProfileToDac({ linked, preamp: preset.preampDb, left, right });
        await sendReport(encodeRenameSlot(slot, slotLabel));
        await sendReport(encodeSaveToPreset());
        setSlotNames((prev) => prev.map((n, i) => (i === slot ? slotLabel : n)));
        setLinkedStereo(linked);
        setSelectedChannel(linked ? CH_LINKED : CH_LEFT);
        setPreampDb(preset.preampDb);
        setLeftBands(left);
        setRightBands(right);
        onMarkClean?.(true);
        appendLog(`Pushed "${preset.name}" to DAC Slot ${slot + 1} and saved.`);
      } finally {
        setBackupBusy(false);
      }
    },
    [
      appendLog,
      hidDeviceRef,
      onMarkClean,
      pushProfileToDac,
      sendReport,
      setActiveSlotIdx,
      setLeftBands,
      setLinkedStereo,
      setPreampDb,
      setRightBands,
      setSelectedChannel,
      setSlotNames,
    ]
  );

  const handleDeleteLocalPreset = useCallback(
    (id) => {
      setLocalPresets((prev) => {
        const target = prev.find((p) => p.id === id);
        const next = prev.filter((p) => p.id !== id);
        saveLocalPresets(next);
        if (target) appendLog(`Deleted local preset "${target.name}".`);
        return next;
      });
    },
    [appendLog]
  );

  return {
    localPresets,
    backupBusy,
    handleSelectSlot,
    handleRenameSlot,
    handleResetSlot,
    handleApplyTemplate,
    handleSaveToDac,
    handleSaveLocalPreset,
    handleOverwriteLocalPreset,
    handlePreviewLocalPreset,
    handlePushLocalPresetToSlot,
    handleDeleteLocalPreset,
    ...transfer,
  };
}
