import React, { useCallback, useEffect, useState } from 'react';
import { clamp, isGeqBandLayout } from '../dsp/biquad.js';
import {
  computeRecommendedPreampDb,
  parseEqualizerApoText,
  suggestSlotNameFromSource,
} from '../io/fileParsers.js';
import { BandRow } from './BandRow.jsx';

export function BandGrid({
  bands,
  selectedChannel,
  hoveredBandIdx,
  draggedBandIdx,
  onSelectChannel,
  onBandCountPreset,
  onSetCustomBandCount,
  onSwitchToGeq,
  onAddBand,
  onUpdateBand,
  onSendLiveBand,
  onRemoveBand,
  onHoverBand,
  onImportClick,
  onQuickImportAutoEq,
  sampleRateHz = 48000,
  onExportApo,
  onExportJson,
  onResetBands,
  onSaveToDac,
  isDirty = false,
}) {
  const [countDraft, setCountDraft] = useState(String(bands.length));
  const [eqMode, setEqMode] = useState('peq');
  const [bypassedIndices, setBypassedIndices] = useState([]);
  const [soloIdx, setSoloIdx] = useState(-1);
  const [quickOpen, setQuickOpen] = useState(false);
  const [quickText, setQuickText] = useState('');
  const [quickSlotName, setQuickSlotName] = useState('');
  const [quickAutoPreamp, setQuickAutoPreamp] = useState(true);

  useEffect(() => {
    setCountDraft(String(bands.length));
    setBypassedIndices((prev) => prev.filter((idx) => idx < bands.length));
    setSoloIdx((prev) => (prev >= bands.length ? -1 : prev));
  }, [bands.length]);

  useEffect(() => {
    setBypassedIndices([]);
    setSoloIdx(-1);
  }, [selectedChannel]);

  const syncEffectiveBands = useCallback(
    (nextBypassed, nextSolo) => {
      if (!onSendLiveBand) return;
      const bypassSet = new Set(nextBypassed);
      bands.forEach((band, idx) => {
        const muted = bypassSet.has(idx) || (nextSolo !== -1 && nextSolo !== idx);
        onSendLiveBand(idx, muted ? { ...band, type: 0 } : band);
      });
    },
    [bands, onSendLiveBand]
  );

  const handleToggleBypass = useCallback(
    (idx) => {
      setBypassedIndices((prev) => {
        const exists = prev.includes(idx);
        const next = exists ? prev.filter((i) => i !== idx) : [...prev, idx];
        syncEffectiveBands(next, soloIdx);
        return next;
      });
    },
    [soloIdx, syncEffectiveBands]
  );

  const handleToggleSolo = useCallback(
    (idx) => {
      setSoloIdx((prev) => {
        const nextSolo = prev === idx ? -1 : idx;
        syncEffectiveBands(bypassedIndices, nextSolo);
        return nextSolo;
      });
    },
    [bypassedIndices, syncEffectiveBands]
  );

  const handleClearBypassSolo = useCallback(() => {
    setBypassedIndices([]);
    setSoloIdx(-1);
    syncEffectiveBands([], -1);
  }, [syncEffectiveBands]);

  const handleSelectEqMode = useCallback(
    (mode) => {
      if (mode === eqMode) return;
      if (mode === 'geq') {
        if (!isGeqBandLayout(bands)) {
          onSwitchToGeq?.();
        }
        setBypassedIndices([]);
        setSoloIdx(-1);
      }
      setEqMode(mode);
    },
    [bands, eqMode, onSwitchToGeq]
  );

  const handleUpdateBandWithMute = useCallback(
    (idx, nextBand, immediate) => {
      onUpdateBand(idx, nextBand, immediate);
      if (bypassedIndices.includes(idx) || (soloIdx !== -1 && soloIdx !== idx)) {
        onSendLiveBand?.(idx, { ...nextBand, type: 0 });
      }
    },
    [bypassedIndices, onSendLiveBand, onUpdateBand, soloIdx]
  );

  const quickParsed = quickText.trim() ? parseEqualizerApoText(quickText, 0.0) : null;
  const quickCalcPreamp =
    quickParsed && quickParsed.bands.length > 0
      ? computeRecommendedPreampDb(quickParsed.bands, sampleRateHz)
      : 0.0;
  const quickEffectivePreamp = quickAutoPreamp
    ? Math.min(quickCalcPreamp, quickParsed?.hasExplicitPreamp ? quickParsed.preamp : 0.0)
    : quickParsed?.preamp ?? 0.0;

  const presetVal = [3, 5, 7, 10].includes(bands.length) ? String(bands.length) : 'custom';
  const hasMuteState = bypassedIndices.length > 0 || soloIdx !== -1;

  return (
    <div className="card">
      <div className="card-header">
        <div style={{ display: 'flex', alignItems: 'center', gap: '10px', flexWrap: 'wrap' }}>
          <span>
            {eqMode === 'geq' ? '10-Band Graphic EQ' : 'Parametric EQ'} (
            <span id="bandCountLabel">{bands.length}</span> Bands)
          </span>

          <div className="pill-group" role="group" aria-label="EQ Mode Switcher">
            <button
              type="button"
              id="btnModePeq"
              className={eqMode === 'peq' ? 'seg-active' : ''}
              title="Full Parametric EQ (1–10 bands, custom filter types, Freq & Q)"
              onClick={() => handleSelectEqMode('peq')}
            >
              PEQ
            </button>
            <button
              type="button"
              id="btnModeGeq"
              className={eqMode === 'geq' ? 'seg-active' : ''}
              title="10-Band ISO Graphic EQ (31 Hz–16 kHz, Q=1.41)"
              onClick={() => handleSelectEqMode('geq')}
            >
              10-Band GEQ
            </button>
          </div>

          <div className="pill-group" role="group" aria-label="Dual-Mono Channel Selector">
            <button
              type="button"
              id="btnChLinked"
              className={selectedChannel === 0 ? 'seg-active' : ''}
              title="Edit Left & Right channels identically"
              onClick={() => onSelectChannel(0)}
            >
              Stereo Linked
            </button>
            <button
              type="button"
              id="btnChLeft"
              className={selectedChannel === 1 ? 'seg-active' : ''}
              title="Edit Left channel independently (Dual-Mono)"
              onClick={() => onSelectChannel(1)}
            >
              Left (L)
            </button>
            <button
              type="button"
              id="btnChRight"
              className={selectedChannel === 2 ? 'seg-active' : ''}
              title="Edit Right channel independently (Dual-Mono)"
              onClick={() => onSelectChannel(2)}
            >
              Right (R)
            </button>
          </div>
        </div>

        <div style={{ display: 'flex', gap: '8px', alignItems: 'center', flexWrap: 'wrap' }}>
          {hasMuteState && (
            <button
              type="button"
              id="btnClearBypassSolo"
              className="ab-active"
              style={{ padding: '4px 10px', fontSize: '0.75rem' }}
              onClick={handleClearBypassSolo}
            >
              Clear {soloIdx !== -1 ? 'Solo' : `Bypass (${bypassedIndices.length})`}
            </button>
          )}
          {eqMode === 'peq' && (
            <>
              <label style={{ fontSize: '0.75rem', color: 'var(--text-secondary)' }}>Bands:</label>
              <input
                type="number"
                id="customBandCountInput"
                min={1}
                max={10}
                step={1}
                className="num-input"
                style={{ width: '50px' }}
                value={countDraft}
                onChange={(e) => setCountDraft(e.target.value)}
                onBlur={() => {
                  const val = clamp(parseInt(countDraft, 10) || bands.length, 1, 10);
                  setCountDraft(String(val));
                  onSetCustomBandCount(val);
                }}
                onKeyDown={(e) => {
                  if (e.key === 'Enter') e.currentTarget.blur();
                }}
              />
              <select
                id="bandCountSelect"
                style={{ width: 'auto', padding: '3px 8px' }}
                value={presetVal}
                onChange={(e) => {
                  if (e.target.value !== 'custom') onBandCountPreset(parseInt(e.target.value, 10));
                }}
              >
                <option value="custom" disabled hidden>
                  Custom
                </option>
                <option value="3">3 Bands (Tone)</option>
                <option value="5">5 Bands (Standard)</option>
                <option value="7">7 Bands (Extended)</option>
                <option value="10">10 Bands (Mastering)</option>
              </select>
              <button
                type="button"
                id="btnAddBand"
                className="primary"
                style={{ padding: '4px 10px', fontSize: '0.75rem' }}
                disabled={bands.length >= 10}
                onClick={onAddBand}
              >
                + Add Band
              </button>
            </>
          )}
        </div>
      </div>

      <div
        className={eqMode === 'geq' ? 'geq-grid' : 'controls-grid'}
        id="bandsContainer"
      >
        {bands.map((band, i) => (
          <BandRow
            key={i}
            index={i}
            band={band}
            totalBands={bands.length}
            eqMode={eqMode}
            isActive={i === hoveredBandIdx || i === draggedBandIdx}
            isBypassed={bypassedIndices.includes(i)}
            isSolo={soloIdx === i}
            isMutedBySolo={soloIdx !== -1 && soloIdx !== i}
            onHover={(idx) => {
              if (draggedBandIdx === -1) onHoverBand(idx);
            }}
            onUpdateBand={handleUpdateBandWithMute}
            onRemoveBand={onRemoveBand}
            onToggleBypass={handleToggleBypass}
            onToggleSolo={handleToggleSolo}
          />
        ))}
      </div>

      <div className="footer-actions">
        <div style={{ display: 'flex', gap: '8px', flexWrap: 'wrap' }}>
          <button
            type="button"
            id="btnImportFile"
            title="Import Equalizer APO / AutoEQ .txt or .json backup"
            onClick={onImportClick}
          >
            📂 Import APO / JSON
          </button>
          <button
            type="button"
            id="btnAutoEqQuick"
            className={quickOpen ? 'seg-active' : ''}
            title="Paste or drop AutoEQ ParametricEQ.txt with 1-click Auto-Preamp and Slot Name"
            onClick={() => setQuickOpen((v) => !v)}
          >
            ⚡ AutoEQ Quick-Import
          </button>
          <button
            type="button"
            id="btnExportApo"
            title="Export active channel as Equalizer APO .txt"
            onClick={onExportApo}
          >
            ⬇ Export APO .txt
          </button>
          <button
            type="button"
            id="btnExportJson"
            title="Export full Dual-Mono + Matrix JSON backup"
            onClick={onExportJson}
          >
            ⬇ Export JSON
          </button>
        </div>
        <div style={{ display: 'flex', gap: '8px', flexWrap: 'wrap' }}>
          <button type="button" id="btnReset" onClick={onResetBands}>
            ↺ Reset to Flat
          </button>
          <button
            type="button"
            id="btnSave"
            className="primary"
            style={{ backgroundColor: '#1f6feb' }}
            onClick={onSaveToDac}
          >
            💾 Save to DAC{isDirty ? ' *' : ''}
          </button>
        </div>
      </div>

      {quickOpen && (
        <div
          style={{
            marginTop: '12px',
            padding: '12px',
            borderRadius: '8px',
            border: '1px dashed var(--border-color)',
            background: 'rgba(13, 17, 23, 0.55)',
            display: 'flex',
            flexDirection: 'column',
            gap: '8px',
          }}
          onDragOver={(e) => e.preventDefault()}
          onDrop={async (e) => {
            e.preventDefault();
            const f = e.dataTransfer?.files?.[0];
            if (!f) return;
            const txt = await f.text();
            setQuickText(txt);
            const suggested = suggestSlotNameFromSource(f.name, txt);
            if (suggested) setQuickSlotName(suggested);
          }}
        >
          <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center', flexWrap: 'wrap', gap: '8px' }}>
            <strong style={{ fontSize: '0.82rem' }}>AutoEQ Quick-Import (Paste or Drop ParametricEQ.txt)</strong>
            <span style={{ fontSize: '0.75rem', color: 'var(--text-secondary)' }}>
              {quickParsed && quickParsed.bands.length > 0
                ? `${quickParsed.bands.length} bands · Headroom Preamp: ${quickEffectivePreamp.toFixed(1)} dB`
                : 'Paste Filter lines or drop a .txt file'}
            </span>
          </div>
          <textarea
            id="txtAutoEqQuick"
            rows={4}
            placeholder={'# Sennheiser HD 600\nPreamp: -6.2 dB\nFilter 1: ON PK Fc 105 Hz Gain 5.5 dB Q 0.70'}
            value={quickText}
            onChange={(e) => {
              const v = e.target.value;
              setQuickText(v);
              if (!quickSlotName.trim()) {
                const suggested = suggestSlotNameFromSource('', v);
                if (suggested) setQuickSlotName(suggested);
              }
            }}
            style={{
              width: '100%',
              boxSizing: 'border-box',
              fontFamily: 'monospace',
              fontSize: '0.76rem',
              padding: '8px',
              borderRadius: '6px',
              background: '#0d1117',
              color: 'var(--text-primary)',
              border: '1px solid var(--border-color)',
            }}
          />
          <div style={{ display: 'flex', alignItems: 'center', gap: '10px', flexWrap: 'wrap' }}>
            <label style={{ display: 'flex', alignItems: 'center', gap: '6px', fontSize: '0.78rem', cursor: 'pointer' }}>
              <input
                type="checkbox"
                checked={quickAutoPreamp}
                onChange={(e) => setQuickAutoPreamp(e.target.checked)}
              />
              Auto-Preamp Headroom
            </label>
            <input
              type="text"
              maxLength={16}
              placeholder="Optional Slot Name (16 chars)"
              value={quickSlotName}
              onChange={(e) => setQuickSlotName(e.target.value.slice(0, 16))}
              style={{
                width: '190px',
                padding: '4px 8px',
                fontSize: '0.78rem',
                borderRadius: '6px',
                background: '#0d1117',
                color: 'var(--text-primary)',
                border: '1px solid var(--border-color)',
              }}
            />
            <button
              type="button"
              id="btnApplyAutoEqQuick"
              className="primary"
              disabled={!quickParsed || quickParsed.bands.length === 0}
              onClick={() => {
                if (!quickParsed || quickParsed.bands.length === 0) return;
                onQuickImportAutoEq?.({
                  bands: quickParsed.bands,
                  preamp: quickEffectivePreamp,
                  slotName: quickSlotName.trim(),
                });
                setQuickOpen(false);
              }}
            >
              ⚡ Preview Live
            </button>
          </div>
        </div>
      )}
    </div>
  );
}
