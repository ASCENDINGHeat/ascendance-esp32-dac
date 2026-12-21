import { useCallback, useRef, useState } from 'react';
import { cloneBands } from '../dsp/biquad.js';

export const MAX_UNDO_STEPS = 30;

export function cloneTuningSnapshot(s) {
  return {
    linkedStereo: Boolean(s.linkedStereo),
    selectedChannel: s.selectedChannel,
    leftBands: cloneBands(s.leftBands || []),
    rightBands: cloneBands(s.rightBands || []),
    preampDb: Number(s.preampDb) || 0,
    mixer: { ...(s.mixer || {}) },
    dynamics: { ...(s.dynamics || {}) },
    harmonics: { ...(s.harmonics || {}) },
    dspPro: { ...(s.dspPro || {}) },
  };
}

export function useTuningHistory(initialSnapshot) {
  const undoStackRef = useRef([]);
  const redoStackRef = useRef([]);
  const savedSnapshotRef = useRef(cloneTuningSnapshot(initialSnapshot));
  const lastCoalesceRef = useRef({ key: '', ts: 0 });

  const [isDirty, setIsDirty] = useState(false);
  const [canUndo, setCanUndo] = useState(false);
  const [canRedo, setCanRedo] = useState(false);

  const syncFlags = useCallback(() => {
    setCanUndo(undoStackRef.current.length > 0);
    setCanRedo(redoStackRef.current.length > 0);
  }, []);

  const recordBeforeMutation = useCallback(
    (currentSnapshot, coalesceKey = '') => {
      const now = Date.now();
      const shouldCoalesce =
        Boolean(coalesceKey) &&
        lastCoalesceRef.current.key === coalesceKey &&
        now - lastCoalesceRef.current.ts < 450 &&
        undoStackRef.current.length > 0;

      if (!shouldCoalesce) {
        const nextUndo = [...undoStackRef.current, cloneTuningSnapshot(currentSnapshot)];
        if (nextUndo.length > MAX_UNDO_STEPS) {
          nextUndo.splice(0, nextUndo.length - MAX_UNDO_STEPS);
        }
        undoStackRef.current = nextUndo;
      }
      lastCoalesceRef.current = { key: coalesceKey, ts: now };
      redoStackRef.current = [];
      setIsDirty(true);
      syncFlags();
    },
    [syncFlags]
  );

  const markClean = useCallback(
    (snapshot, clearStacks = false) => {
      savedSnapshotRef.current = cloneTuningSnapshot(snapshot);
      setIsDirty(false);
      if (clearStacks) {
        undoStackRef.current = [];
        redoStackRef.current = [];
        lastCoalesceRef.current = { key: '', ts: 0 };
      }
      syncFlags();
    },
    [syncFlags]
  );

  const popUndo = useCallback(
    (currentSnapshot) => {
      if (undoStackRef.current.length === 0) return null;
      const target = undoStackRef.current[undoStackRef.current.length - 1];
      undoStackRef.current = undoStackRef.current.slice(0, -1);
      redoStackRef.current = [...redoStackRef.current, cloneTuningSnapshot(currentSnapshot)].slice(
        -MAX_UNDO_STEPS
      );
      lastCoalesceRef.current = { key: '', ts: 0 };
      setIsDirty(true);
      syncFlags();
      return cloneTuningSnapshot(target);
    },
    [syncFlags]
  );

  const popRedo = useCallback(
    (currentSnapshot) => {
      if (redoStackRef.current.length === 0) return null;
      const target = redoStackRef.current[redoStackRef.current.length - 1];
      redoStackRef.current = redoStackRef.current.slice(0, -1);
      undoStackRef.current = [...undoStackRef.current, cloneTuningSnapshot(currentSnapshot)].slice(
        -MAX_UNDO_STEPS
      );
      lastCoalesceRef.current = { key: '', ts: 0 };
      setIsDirty(true);
      syncFlags();
      return cloneTuningSnapshot(target);
    },
    [syncFlags]
  );

  const getSavedSnapshot = useCallback(
    () => cloneTuningSnapshot(savedSnapshotRef.current),
    []
  );

  return {
    isDirty,
    canUndo,
    canRedo,
    recordBeforeMutation,
    markClean,
    popUndo,
    popRedo,
    getSavedSnapshot,
  };
}
