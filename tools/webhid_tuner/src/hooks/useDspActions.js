import { useCallback } from 'react';
import {
  clamp,
  cloneBands,
  createDefaultBands,
  createGeqBands,
  resizeBandList,
  suggestNewBand,
} from '../dsp/biquad.js';
import {
  CH_LEFT,
  CH_LINKED,
  CH_RIGHT,
  encodeAbBypass,
  encodeDualMonoMode,
  encodeDynamicsConfig,
  encodeFirChunkPackets,
  encodeMixerConfig,
  encodePowerConfig,
  encodePreampLive,
  encodeSetBandCount,
  encodeSetBandLive,
  encodeSetDspPro,
  encodeSetHarmonics,
  sanitizeMixerConfig,
} from '../hid/protocol.js';
import { parseFirFileBuffer } from '../io/fileParsers.js';

export function useDspActions({
  hidDeviceRef,
  sendReport,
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
}) {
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
    [selectedChannel, setLeftBands, setRightBands]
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
    [selectedChannel, sendReport, setLeftBands, setRightBands]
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

  const handleSendLiveBand = useCallback(
    (idx, effectiveBand) => {
      sendReport(encodeSetBandLive(idx, selectedChannel, effectiveBand));
    },
    [selectedChannel, sendReport]
  );

  const handleSwitchToGeq = useCallback(async () => {
    const geq = createGeqBands();
    onClearSelection?.();
    replaceActiveBands(geq);
    await sendReport(encodeSetBandCount(geq.length, selectedChannel));
    for (let i = 0; i < geq.length; i++) {
      await sendReport(encodeSetBandLive(i, selectedChannel, geq[i]));
    }
    appendLog('Switched to 10-Band Graphic EQ (31 Hz–16 kHz, Q=1.41).');
  }, [appendLog, onClearSelection, replaceActiveBands, selectedChannel, sendReport]);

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
    [appendLog, leftBands, linkedStereo, onClearSelection, sendReport, setLinkedStereo, setRightBands, setSelectedChannel]
  );

  const handleToggleAb = useCallback(async () => {
    const next = !abBypass;
    setAbBypass(next);
    await sendReport(encodeAbBypass(next));
    appendLog(next ? 'A/B Compare: EQ BYPASSED (True Flat Reference)' : 'A/B Compare: EQ ACTIVE');
  }, [abBypass, appendLog, sendReport, setAbBypass]);

  const handleChangePreamp = useCallback(
    (val) => {
      setPreampDb(val);
      sendReport(encodePreampLive(val));
    },
    [sendReport, setPreampDb]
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
  }, [activeBands.length, appendLog, replaceActiveBands, selectedChannel, sendReport, setPreampDb]);

  const handleChangeMixer = useCallback(
    (nextMixer) => {
      const safe = sanitizeMixerConfig(nextMixer);
      setMixer(safe);
      sendReport(encodeMixerConfig(safe));
    },
    [sendReport, setMixer]
  );

  const handleChangeDynamics = useCallback(
    (nextDyn) => {
      const autoPre = Boolean(nextDyn.autoPreampEnabled);
      setDynamics(nextDyn);
      setDspPro((prev) => ({ ...prev, autoPreampEnabled: autoPre }));
      sendReport(encodeDynamicsConfig(nextDyn));
    },
    [sendReport, setDspPro, setDynamics]
  );

  const handleChangeHarmonics = useCallback(
    (nextHarmonics) => {
      setHarmonics(nextHarmonics);
      sendReport(encodeSetHarmonics(nextHarmonics));
    },
    [sendReport, setHarmonics]
  );

  const handleChangeDspPro = useCallback(
    (nextPro) => {
      const autoPre = Boolean(nextPro.autoPreampEnabled);
      setDspPro(nextPro);
      setDynamics((prev) => ({ ...prev, autoPreampEnabled: autoPre }));
      sendReport(encodeSetDspPro(nextPro));
    },
    [sendReport, setDspPro, setDynamics]
  );

  const handleChangeTone = useCallback(
    (toneBassDb, toneTrebleDb) => {
      const nextPro = {
        ...dspPro,
        toneBassDb: clamp(Number(toneBassDb) || 0, -6.0, 6.0),
        toneTrebleDb: clamp(Number(toneTrebleDb) || 0, -6.0, 6.0),
      };
      setDspPro(nextPro);
      sendReport(encodeSetDspPro(nextPro));
    },
    [dspPro, sendReport, setDspPro]
  );

  const handleChangePower = useCallback(
    (autoMuteSec, oledDimSec) => {
      setDynamics((prev) => ({ ...prev, autoMuteSec, oledDimSec }));
      sendReport(encodePowerConfig(autoMuteSec, oledDimSec));
    },
    [sendReport, setDynamics]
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
    [appendLog, hidDeviceRef, sampleRateHz, selectedChannel, sendReport, setDynamics]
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
  }, [appendLog, hidDeviceRef, selectedChannel, sendReport, setDynamics]);

  return {
    replaceActiveBands,
    handleUpdateBand,
    handleSendLiveBand,
    handleSwitchToGeq,
    handleAddBand,
    handleRemoveBand,
    handleResizeBandCount,
    handleSelectChannel,
    handleToggleAb,
    handleChangePreamp,
    handleResetBands,
    handleChangeMixer,
    handleChangeDynamics,
    handleChangeHarmonics,
    handleChangeDspPro,
    handleChangeTone,
    handleChangePower,
    handleUploadFirFile,
    handleClearFir,
  };
}
