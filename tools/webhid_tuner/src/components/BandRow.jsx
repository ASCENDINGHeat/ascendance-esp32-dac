import React, { useEffect, useRef, useState } from 'react';
import { BAND_COLORS, FILTER_NAMES, clamp, filterUsesGain } from '../dsp/biquad.js';

function InlineValuePill({
  id,
  value,
  displayText,
  min,
  max,
  step,
  disabled = false,
  onCommit,
}) {
  const [editing, setEditing] = useState(false);
  const [draft, setDraft] = useState(String(value));
  const inputRef = useRef(null);

  useEffect(() => {
    if (!editing) setDraft(String(value));
  }, [value, editing]);

  useEffect(() => {
    if (editing && inputRef.current) {
      inputRef.current.focus();
      inputRef.current.select();
    }
  }, [editing]);

  const commit = () => {
    setEditing(false);
    const parsed = parseFloat(draft);
    if (!Number.isFinite(parsed)) {
      setDraft(String(value));
      return;
    }
    onCommit(clamp(parsed, min, max));
  };

  if (editing && !disabled) {
    return (
      <input
        ref={inputRef}
        type="number"
        className="num-input"
        id={id}
        min={min}
        max={max}
        step={step}
        value={draft}
        onChange={(e) => setDraft(e.target.value)}
        onBlur={commit}
        onKeyDown={(e) => {
          if (e.key === 'Enter') {
            e.preventDefault();
            commit();
          } else if (e.key === 'Escape') {
            e.preventDefault();
            setDraft(String(value));
            setEditing(false);
          }
        }}
      />
    );
  }

  return (
    <button
      type="button"
      id={id}
      className="value-pill"
      disabled={disabled}
      title={disabled ? 'Not used for this filter type' : 'Click to type exact value'}
      onClick={() => {
        if (!disabled) {
          setDraft(String(value));
          setEditing(true);
        }
      }}
    >
      {displayText}
    </button>
  );
}

function formatFreqShort(hz) {
  if (hz >= 1000) {
    const khz = hz / 1000;
    return `${Number.isInteger(khz) ? khz : khz.toFixed(1)}k`;
  }
  return `${Math.round(hz)}`;
}

export function BandRow({
  index,
  band,
  totalBands,
  eqMode = 'peq',
  isActive,
  isBypassed,
  isSolo,
  isMutedBySolo,
  onHover,
  onUpdateBand,
  onRemoveBand,
  onToggleBypass,
  onToggleSolo,
}) {
  const bandColor = BAND_COLORS[index % BAND_COLORS.length];
  const gainDisabled = !filterUsesGain(band.type);
  const dimmed = isBypassed || isMutedBySolo || band.type === 0;

  const cardClasses = [
    'band-card',
    eqMode === 'geq' ? 'geq-card' : '',
    isActive ? 'active-band' : '',
    dimmed ? 'band-bypassed' : '',
    isSolo ? 'band-solo' : '',
  ]
    .filter(Boolean)
    .join(' ');

  if (eqMode === 'geq') {
    return (
      <div
        className={cardClasses}
        onMouseEnter={() => onHover(index)}
        onMouseLeave={() => onHover(-1)}
      >
        <div className="band-title" style={{ marginBottom: '6px' }}>
          <span style={{ display: 'flex', alignItems: 'center', gap: '5px' }}>
            <span className="band-color-dot" style={{ backgroundColor: bandColor }} />
            <span>{formatFreqShort(band.freq)} Hz</span>
          </span>
          <div style={{ display: 'flex', gap: '3px' }}>
            <button
              type="button"
              className={`btn-mini ${isBypassed ? 'mini-bypass-on' : ''}`}
              title="Bypass this band (preview only)"
              onClick={() => onToggleBypass(index)}
            >
              B
            </button>
            <button
              type="button"
              className={`btn-mini ${isSolo ? 'mini-solo-on' : ''}`}
              title="Solo this band (preview only)"
              onClick={() => onToggleSolo(index)}
            >
              S
            </button>
          </div>
        </div>

        <div className="control-group" style={{ marginBottom: 0 }}>
          <div className="control-label-row">
            <label htmlFor={`gain_${index}`}>Gain</label>
            <InlineValuePill
              id={`num_g_${index}`}
              value={Number(band.gain.toFixed(1))}
              displayText={`${band.gain >= 0 ? '+' : ''}${band.gain.toFixed(1)} dB`}
              min={-24.0}
              max={12.0}
              step={0.1}
              onCommit={(val) =>
                onUpdateBand(index, { ...band, gain: Math.round(val * 10) / 10 })
              }
            />
          </div>
          <input
            type="range"
            id={`gain_${index}`}
            min={-24.0}
            max={12.0}
            step={0.1}
            value={band.gain}
            onChange={(e) =>
              onUpdateBand(index, { ...band, gain: parseFloat(e.target.value) })
            }
          />
        </div>
      </div>
    );
  }

  return (
    <div
      className={cardClasses}
      onMouseEnter={() => onHover(index)}
      onMouseLeave={() => onHover(-1)}
    >
      <div className="band-title">
        <span style={{ display: 'flex', alignItems: 'center', gap: '6px' }}>
          <span className="band-color-dot" style={{ backgroundColor: bandColor }} />
          B{index + 1}
        </span>
        <div style={{ display: 'flex', alignItems: 'center', gap: '4px' }}>
          <button
            type="button"
            className={`btn-mini ${isBypassed ? 'mini-bypass-on' : ''}`}
            id={`bypass_${index}`}
            title="Bypass this band without losing gain"
            onClick={() => onToggleBypass(index)}
          >
            B
          </button>
          <button
            type="button"
            className={`btn-mini ${isSolo ? 'mini-solo-on' : ''}`}
            id={`solo_${index}`}
            title="Solo this band"
            onClick={() => onToggleSolo(index)}
          >
            S
          </button>
          <select
            id={`type_${index}`}
            style={{ width: 'auto' }}
            value={band.type}
            onChange={(e) =>
              onUpdateBand(index, { ...band, type: parseInt(e.target.value, 10) }, true)
            }
          >
            <option value={1}>{FILTER_NAMES[1]}</option>
            <option value={2}>{FILTER_NAMES[2]}</option>
            <option value={3}>{FILTER_NAMES[3]}</option>
            <option value={4}>{FILTER_NAMES[4]}</option>
            <option value={5}>{FILTER_NAMES[5]}</option>
            <option value={6}>{FILTER_NAMES[6]}</option>
            <option value={7}>{FILTER_NAMES[7]}</option>
            <option value={0}>{FILTER_NAMES[0]}</option>
          </select>
          <button
            type="button"
            className="btn-del"
            id={`del_${index}`}
            title={`Delete Band ${index + 1}`}
            disabled={totalBands <= 1}
            style={totalBands <= 1 ? { opacity: 0.3, cursor: 'not-allowed' } : undefined}
            onClick={(e) => {
              e.stopPropagation();
              onRemoveBand(index);
            }}
          >
            ✕
          </button>
        </div>
      </div>

      <div className="control-group">
        <div className="control-label-row">
          <label htmlFor={`freq_${index}`}>Freq (Hz):</label>
          <InlineValuePill
            id={`num_f_${index}`}
            value={Math.round(band.freq)}
            displayText={`${Math.round(band.freq)} Hz`}
            min={20}
            max={20000}
            step={1}
            onCommit={(val) => onUpdateBand(index, { ...band, freq: Math.round(val) })}
          />
        </div>
        <input
          type="range"
          id={`freq_${index}`}
          min={20}
          max={20000}
          step={1}
          value={Math.round(band.freq)}
          onChange={(e) =>
            onUpdateBand(index, { ...band, freq: parseFloat(e.target.value) })
          }
        />
      </div>

      <div className="control-group" style={{ opacity: gainDisabled ? 0.45 : 1 }}>
        <div className="control-label-row">
          <label htmlFor={`gain_${index}`}>Gain (dB):</label>
          <InlineValuePill
            id={`num_g_${index}`}
            value={Number(band.gain.toFixed(1))}
            displayText={`${band.gain >= 0 ? '+' : ''}${band.gain.toFixed(1)} dB`}
            min={-24.0}
            max={12.0}
            step={0.1}
            disabled={gainDisabled}
            onCommit={(val) =>
              onUpdateBand(index, { ...band, gain: Math.round(val * 10) / 10 })
            }
          />
        </div>
        <input
          type="range"
          id={`gain_${index}`}
          min={-24.0}
          max={12.0}
          step={0.1}
          disabled={gainDisabled}
          value={band.gain}
          onChange={(e) =>
            onUpdateBand(index, { ...band, gain: parseFloat(e.target.value) })
          }
        />
      </div>

      <div className="control-group" style={{ marginBottom: 0 }}>
        <div className="control-label-row">
          <label htmlFor={`q_${index}`}>Q Factor:</label>
          <InlineValuePill
            id={`num_q_${index}`}
            value={Number(band.q.toFixed(2))}
            displayText={band.q.toFixed(2)}
            min={0.1}
            max={10.0}
            step={0.01}
            onCommit={(val) =>
              onUpdateBand(index, { ...band, q: Math.round(val * 100) / 100 })
            }
          />
        </div>
        <input
          type="range"
          id={`q_${index}`}
          min={0.1}
          max={10.0}
          step={0.05}
          value={band.q}
          onChange={(e) => onUpdateBand(index, { ...band, q: parseFloat(e.target.value) })}
        />
      </div>
    </div>
  );
}
