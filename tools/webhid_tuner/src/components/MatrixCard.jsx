import React, { useEffect, useState } from 'react';
import { clamp } from '../dsp/biquad.js';

export function MatrixCard({ mixer, onChangeMixer }) {
  const [cellDrafts, setCellDrafts] = useState(() =>
    [0, 1, 2, 3].map((i) => Number(mixer.customMatrix?.[i] ?? (i === 0 || i === 3 ? 1 : 0)).toFixed(2))
  );
  const [focusedIdx, setFocusedIdx] = useState(-1);

  useEffect(() => {
    setCellDrafts((prev) =>
      [0, 1, 2, 3].map((i) =>
        i === focusedIdx
          ? prev[i]
          : Number(mixer.customMatrix?.[i] ?? (i === 0 || i === 3 ? 1 : 0)).toFixed(2)
      )
    );
  }, [mixer.customMatrix, focusedIdx]);

  const balanceText =
    mixer.balance === 0
      ? 'Center (0)'
      : mixer.balance < 0
      ? `L ${Math.abs(mixer.balance)}%`
      : `R ${mixer.balance}%`;

  const handleDraftChange = (idx, raw) => {
    setCellDrafts((prev) => prev.map((v, i) => (i === idx ? raw : v)));
    const parsed = parseFloat(raw);
    if (Number.isFinite(parsed) && parsed >= -4 && parsed <= 4) {
      const nextMat = [...mixer.customMatrix];
      nextMat[idx] = parsed;
      onChangeMixer({ ...mixer, mode: 5, customMatrix: nextMat });
    }
  };

  const commitMatrixCell = (idx) => {
    setFocusedIdx(-1);
    const parsed = parseFloat(cellDrafts[idx]);
    if (!Number.isFinite(parsed)) {
      const fallback = Number(mixer.customMatrix?.[idx] ?? (idx === 0 || idx === 3 ? 1 : 0));
      setCellDrafts((prev) => prev.map((v, i) => (i === idx ? fallback.toFixed(2) : v)));
      return;
    }
    const val = Math.round(clamp(parsed, -4, 4) * 100) / 100;
    setCellDrafts((prev) => prev.map((v, i) => (i === idx ? val.toFixed(2) : v)));
    const nextMat = [...mixer.customMatrix];
    nextMat[idx] = val;
    onChangeMixer({ ...mixer, mode: 5, customMatrix: nextMat });
  };

  return (
    <div className="card">
      <div className="card-header">
        <span>Channel Matrix &amp; Headphone Crossfeed</span>
        <select
          id="mixerModeSelect"
          style={{ width: 'auto', padding: '5px 10px' }}
          value={mixer.mode}
          onChange={(e) => {
            const nextMode = parseInt(e.target.value, 10);
            const nextCf =
              nextMode === 4 && mixer.crossfeedLevel === 0
                ? 1
                : nextMode === 0
                ? 0
                : mixer.crossfeedLevel;
            onChangeMixer({ ...mixer, mode: nextMode, crossfeedLevel: nextCf });
          }}
        >
          <option value={0}>Normal Stereo</option>
          <option value={1}>Mono Summed (Downmix)</option>
          <option value={2}>Channel Swap (L ↔ R)</option>
          <option value={3}>M/S Stereo Width</option>
          <option value={4}>Headphone Crossfeed (BS2B)</option>
          <option value={5}>Custom Channel Matrix</option>
        </select>
      </div>

      <div className="mixer-grid">
        <div>
          <div className="control-label-row">
            <span>Balance (L / R):</span>
            <span id="balanceLabel" style={{ fontFamily: 'monospace', color: 'var(--accent-color)' }}>
              {balanceText}
            </span>
          </div>
          <input
            type="range"
            id="balanceSlider"
            min={-100}
            max={100}
            step={1}
            value={mixer.balance}
            onChange={(e) => onChangeMixer({ ...mixer, balance: parseInt(e.target.value, 10) })}
          />
        </div>

        <div>
          <div className="control-label-row">
            <span>M/S Stereo Width:</span>
            <span id="widthLabel" style={{ fontFamily: 'monospace', color: 'var(--accent-color)' }}>
              {mixer.widthPct}%
            </span>
          </div>
          <input
            type="range"
            id="widthSlider"
            min={0}
            max={200}
            step={5}
            value={mixer.widthPct}
            onChange={(e) =>
              onChangeMixer({
                ...mixer,
                mode: mixer.mode !== 3 ? 3 : mixer.mode,
                widthPct: parseInt(e.target.value, 10),
              })
            }
          />
        </div>

        <div>
          <div className="control-label-row">
            <span>Headphone Crossfeed (BS2B):</span>
          </div>
          <select
            id="crossfeedSelect"
            value={mixer.crossfeedLevel}
            onChange={(e) => {
              const nextCf = parseInt(e.target.value, 10);
              const nextMode =
                nextCf > 0 && mixer.mode === 0
                  ? 4
                  : nextCf === 0 && mixer.mode === 4
                  ? 0
                  : mixer.mode;
              onChangeMixer({ ...mixer, mode: nextMode, crossfeedLevel: nextCf });
            }}
          >
            <option value={0}>Off (Bypassed)</option>
            <option value={1}>Chu Moy (700 Hz / -4.5 dB)</option>
            <option value={2}>Jan Meier (700 Hz / -6.0 dB)</option>
            <option value={3}>J. Meier (650 Hz / -9.5 dB)</option>
          </select>
        </div>

        <div className="matrix-box">
          {[
            ['mLL', 'L→L', 0],
            ['mRL', 'R→L', 1],
            ['mLR', 'L→R', 2],
            ['mRR', 'R→R', 3],
          ].map(([key, label, idx]) => (
            <div className="matrix-cell" key={key}>
              <span>{label}</span>
              <input
                type="number"
                className="num-input"
                id={key.replace('m', 'mat')}
                step={0.05}
                min={-4}
                max={4}
                style={{ width: '58px' }}
                value={cellDrafts[idx] ?? '0.00'}
                onFocus={() => setFocusedIdx(idx)}
                onChange={(e) => handleDraftChange(idx, e.target.value)}
                onBlur={() => commitMatrixCell(idx)}
                onKeyDown={(e) => {
                  if (e.key === 'Enter') e.currentTarget.blur();
                }}
              />
            </div>
          ))}
        </div>
      </div>
    </div>
  );
}
