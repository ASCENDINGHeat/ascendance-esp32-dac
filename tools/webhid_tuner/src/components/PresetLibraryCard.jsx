import React, { useRef, useState } from 'react';
import { formatSlotOptionLabel } from '../hid/protocol.js';

export function PresetLibraryCard({
  connected,
  slotNames,
  localPresets,
  backupBusy,
  onSaveLocalPreset,
  onOverwriteLocalPreset,
  onPreviewLocalPreset,
  onPushLocalPresetToSlot,
  onDeleteLocalPreset,
  onExportFullBackup,
  onRestoreFullBackup,
}) {
  const [newName, setNewName] = useState('');
  const [targetSlotById, setTargetSlotById] = useState({});
  const restoreInputRef = useRef(null);

  const handleSaveNew = () => {
    const trimmed = newName.trim();
    if (!trimmed) return;
    onSaveLocalPreset?.(trimmed);
    setNewName('');
  };

  return (
    <div className="card">
      <input
        ref={restoreInputRef}
        type="file"
        id="fullBackupRestoreInput"
        accept=".json"
        style={{ display: 'none' }}
        onChange={(e) => {
          onRestoreFullBackup?.(e);
        }}
      />

      <div className="card-header">
        <span>Local Preset Library &amp; 8-Slot DAC Backup</span>
        <div style={{ display: 'flex', gap: '8px', flexWrap: 'wrap' }}>
          <button
            type="button"
            id="btnBackupAllSlots"
            disabled={backupBusy}
            title="Export all 8 DAC preset slots and global DSP settings as JSON"
            onClick={onExportFullBackup}
          >
            {backupBusy ? '⏳ Backing up...' : '⬇ Backup All 8 Slots'}
          </button>
          <button
            type="button"
            id="btnRestoreAllSlots"
            disabled={backupBusy}
            title="Restore an 8-slot ASCENDANCE JSON backup"
            onClick={() => restoreInputRef.current?.click()}
          >
            📂 Restore 8-Slot Backup
          </button>
        </div>
      </div>

      <div style={{ display: 'flex', gap: '8px', alignItems: 'center', flexWrap: 'wrap', marginBottom: '12px' }}>
        <input
          type="text"
          id="localPresetNameInput"
          maxLength={32}
          placeholder="New local preset name (e.g. HD 600 Warm)"
          value={newName}
          onChange={(e) => setNewName(e.target.value)}
          onKeyDown={(e) => {
            if (e.key === 'Enter') handleSaveNew();
          }}
          style={{
            flex: 1,
            minWidth: '200px',
            padding: '6px 10px',
            fontSize: '0.8rem',
            borderRadius: '6px',
            background: '#0b0e14',
            color: 'var(--text-primary)',
            border: '1px solid var(--border-color)',
          }}
        />
        <button
          type="button"
          id="btnSaveLocalPreset"
          className="primary"
          disabled={!newName.trim()}
          onClick={handleSaveNew}
        >
          + Save Current Locally
        </button>
      </div>

      {localPresets.length === 0 ? (
        <div style={{ fontSize: '0.78rem', color: 'var(--text-secondary)', padding: '6px 0' }}>
          No local presets saved yet. Save your current tuning to overwrite, preview, or push to any DAC Slot (1–8).
        </div>
      ) : (
        <div className="preset-list">
          {localPresets.map((preset) => {
            const targetSlot = targetSlotById[preset.id] ?? 0;
            return (
              <div key={preset.id} className="preset-row">
                <div style={{ display: 'flex', flexDirection: 'column', gap: '2px', minWidth: '150px' }}>
                  <strong style={{ fontSize: '0.82rem', color: '#f0f6fc' }}>{preset.name}</strong>
                  <span style={{ fontSize: '0.72rem', color: 'var(--text-secondary)', fontFamily: 'monospace' }}>
                    {preset.leftBands.length} bands · Preamp {preset.preampDb.toFixed(1)} dB ·{' '}
                    {preset.linkedStereo ? 'Stereo' : 'Dual-Mono'}
                  </span>
                </div>

                <div style={{ display: 'flex', gap: '6px', alignItems: 'center', flexWrap: 'wrap' }}>
                  <button
                    type="button"
                    style={{ padding: '4px 9px', fontSize: '0.74rem' }}
                    title="Preview this local preset live on the current DAC slot"
                    onClick={() => onPreviewLocalPreset?.(preset)}
                  >
                    Preview Live
                  </button>
                  <button
                    type="button"
                    style={{ padding: '4px 9px', fontSize: '0.74rem' }}
                    title="Overwrite this local preset in-place with the current tuning"
                    onClick={() => onOverwriteLocalPreset?.(preset.id)}
                  >
                    Overwrite
                  </button>
                  <select
                    style={{ width: 'auto', padding: '4px 6px', fontSize: '0.74rem' }}
                    value={targetSlot}
                    onChange={(e) =>
                      setTargetSlotById((prev) => ({
                        ...prev,
                        [preset.id]: parseInt(e.target.value, 10),
                      }))
                    }
                  >
                    {slotNames.map((name, idx) => (
                      <option key={idx} value={idx}>
                        {formatSlotOptionLabel(idx, name)}
                      </option>
                    ))}
                  </select>
                  <button
                    type="button"
                    className="primary"
                    disabled={!connected || backupBusy}
                    style={{ padding: '4px 9px', fontSize: '0.74rem', backgroundColor: '#1f6feb' }}
                    title="Load into chosen DAC Slot (1–8) and Save to DAC"
                    onClick={() => onPushLocalPresetToSlot?.(preset, targetSlot)}
                  >
                    Push to Slot
                  </button>
                  <button
                    type="button"
                    className="btn-del"
                    title={`Delete "${preset.name}"`}
                    onClick={() => onDeleteLocalPreset?.(preset.id)}
                  >
                    ✕
                  </button>
                </div>
              </div>
            );
          })}
        </div>
      )}
    </div>
  );
}
