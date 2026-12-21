import React from 'react';

export function HeaderBar({
  sampleRateHz,
  abBypass,
  connected,
  isDirty = false,
  canUndo = false,
  canRedo = false,
  debugSuite = false,
  onUndo,
  onRedo,
  onRevert,
  onToggleAb,
  onConnectToggle,
}) {
  return (
    <header>
      <div>
        <h1>
          ASCENDANCE Hi-Fi DAC
          <span className="device-badge">24-Bit Dual-Rate</span>
          <span className="rate-badge" id="rateBadge">
            {(sampleRateHz / 1000).toFixed(1)} kHz / 24b
          </span>
          {isDirty && (
            <span className="unsaved-badge" id="unsavedBadge" title="Live preview has unsaved changes (Ctrl+S to save)">
              ● Unsaved
            </span>
          )}
          {debugSuite && (
            <span
              className="device-badge"
              style={{
                background: 'rgba(210, 153, 34, 0.2)',
                color: '#d29922',
                border: '1px solid rgba(210, 153, 34, 0.5)',
              }}
            >
              DEBUG SUITE
            </span>
          )}
        </h1>
        <p style={{ fontSize: '0.8rem', color: 'var(--text-secondary)', marginTop: '4px' }}>
          Driverless USB Dual-Mono Parametric EQ, Crossfeed &amp; Channel Matrix Tuner
        </p>
      </div>
      <div className="status-panel">
        <div className="pill-group" role="group" aria-label="History Controls">
          <button
            type="button"
            id="btnUndo"
            disabled={!canUndo}
            title="Undo (Ctrl+Z)"
            onClick={onUndo}
          >
            ↶ Undo
          </button>
          <button
            type="button"
            id="btnRedo"
            disabled={!canRedo}
            title="Redo (Ctrl+Y)"
            onClick={onRedo}
          >
            ↷ Redo
          </button>
          <button
            type="button"
            id="btnRevert"
            disabled={!isDirty}
            title="Revert unsaved live changes"
            onClick={onRevert}
          >
            Revert
          </button>
        </div>
        <button
          type="button"
          id="btnAbToggle"
          className={abBypass ? 'ab-active' : ''}
          title="Instant preamp-normalized flat bypass comparison (Shortcut: B)"
          onClick={onToggleAb}
        >
          {abBypass ? 'A/B: BYPASS (Flat)' : 'A/B: EQ ON'}
        </button>
        <span
          id="connStatus"
          style={{ fontSize: '0.82rem', color: connected ? 'var(--green)' : 'var(--red)' }}
        >
          {connected ? '● Connected (USB OTG)' : '● Disconnected'}
        </span>
        <button type="button" id="btnConnect" className="primary" onClick={onConnectToggle}>
          {connected ? 'Disconnect' : 'Connect USB DAC'}
        </button>
      </div>
    </header>
  );
}
