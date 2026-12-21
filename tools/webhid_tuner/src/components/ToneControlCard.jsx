import React from 'react';
import { clamp } from '../dsp/biquad.js';

function formatSignedDb(val) {
  const n = Number(val) || 0;
  return `${n >= 0 ? '+' : ''}${n.toFixed(1)} dB`;
}

export function ToneControlCard({ toneBassDb = 0.0, toneTrebleDb = 0.0, onChangeTone }) {
  const bass = clamp(Number(toneBassDb) || 0, -6.0, 6.0);
  const treble = clamp(Number(toneTrebleDb) || 0, -6.0, 6.0);
  const isFlat = Math.abs(bass) < 0.05 && Math.abs(treble) < 0.05;

  const updateBass = (next) => {
    const snapped = Math.round(clamp(next, -6.0, 6.0) * 2) / 2;
    onChangeTone?.(snapped, treble);
  };

  const updateTreble = (next) => {
    const snapped = Math.round(clamp(next, -6.0, 6.0) * 2) / 2;
    onChangeTone?.(bass, snapped);
  };

  return (
    <div className="card">
      <div className="card-header">
        <div style={{ display: 'flex', alignItems: 'center', gap: '10px', flexWrap: 'wrap' }}>
          <span>Tone Control</span>
          <span style={{ fontSize: '0.75rem', color: 'var(--text-secondary)', fontWeight: 400 }}>
            Post-PEQ Analog-Style Shelving (Bass 100 Hz / Treble 10 kHz)
          </span>
        </div>
        <button
          type="button"
          id="btnResetTone"
          disabled={isFlat}
          style={{ padding: '4px 10px', fontSize: '0.75rem' }}
          onClick={() => onChangeTone?.(0.0, 0.0)}
        >
          ↺ Reset Flat
        </button>
      </div>

      <div className="tone-grid">
        <div className="control-group" style={{ marginBottom: 0 }}>
          <div className="control-label-row">
            <label htmlFor="toneBassSlider">Bass (100 Hz Low Shelf)</label>
            <span
              id="toneBassValue"
              style={{
                fontFamily: 'monospace',
                fontWeight: 600,
                color: Math.abs(bass) >= 0.05 ? 'var(--accent-color)' : 'var(--text-secondary)',
              }}
            >
              {formatSignedDb(bass)}
            </span>
          </div>
          <input
            type="range"
            id="toneBassSlider"
            min={-6.0}
            max={6.0}
            step={0.5}
            value={bass}
            onChange={(e) => updateBass(parseFloat(e.target.value))}
          />
          <div className="tone-ticks">
            <span>-6.0 dB</span>
            <span>0.0 dB</span>
            <span>+6.0 dB</span>
          </div>
        </div>

        <div className="control-group" style={{ marginBottom: 0 }}>
          <div className="control-label-row">
            <label htmlFor="toneTrebleSlider">Treble (10 kHz High Shelf)</label>
            <span
              id="toneTrebleValue"
              style={{
                fontFamily: 'monospace',
                fontWeight: 600,
                color: Math.abs(treble) >= 0.05 ? 'var(--accent-color)' : 'var(--text-secondary)',
              }}
            >
              {formatSignedDb(treble)}
            </span>
          </div>
          <input
            type="range"
            id="toneTrebleSlider"
            min={-6.0}
            max={6.0}
            step={0.5}
            value={treble}
            onChange={(e) => updateTreble(parseFloat(e.target.value))}
          />
          <div className="tone-ticks">
            <span>-6.0 dB</span>
            <span>0.0 dB</span>
            <span>+6.0 dB</span>
          </div>
        </div>
      </div>
    </div>
  );
}
