import React, { useState } from 'react';
import {
  DEBUG_CAP_BOOTLOADER,
  DEBUG_CAP_LOG_STREAM,
  DEBUG_CAP_PROFILER,
  DEBUG_CAP_TONE_GEN,
} from '../hid/protocol.js';

const RESET_REASON_NAMES = [
  'Unknown',
  'Power-On',
  'External Pin',
  'Software Reset',
  'Kernel Panic / Exception',
  'Interrupt Watchdog',
  'Task Watchdog',
  'Other Watchdog',
  'Deep Sleep Wake',
  'Brownout',
  'SDIO',
  'USB Reset',
  'JTAG Reset',
  'eFuse',
  'Power Glitch',
  'CPU Lockup',
];

const TONE_PRESETS = [40, 60, 80, 100, 1000, 4000, 8000];

export function DebugSuitePanel({ connected, debugState, actions }) {
  const [open, setOpen] = useState(true);
  const [toneFreq, setToneFreq] = useState(60);
  const [toneNegDb, setToneNegDb] = useState(12);
  const [sweepSec, setSweepSec] = useState(8);

  const { fwDebugSupported, probe, telemetry, fwLogs, hidTrace, toneMode, toneSource } = debugState;
  const caps = probe?.capMask ?? 0;
  const resetName = probe ? RESET_REASON_NAMES[probe.resetReason] || `Code ${probe.resetReason}` : '—';

  const handleBootloader = () => {
    if (
      window.confirm(
        'Reboot DAC into USB-Serial/JTAG Download Mode?\n\nHardware mute (GPIO 7) will engage first. Audio will stop until you flash or power-cycle the board.'
      )
    ) {
      actions.handleDebugBootloader();
    }
  };

  return (
    <section
      className="card"
      style={{
        border: '1px solid rgba(210, 153, 34, 0.45)',
        background: 'rgba(210, 153, 34, 0.04)',
      }}
    >
      <div
        style={{
          display: 'flex',
          alignItems: 'center',
          justifyContent: 'space-between',
          gap: '10px',
          flexWrap: 'wrap',
        }}
      >
        <div style={{ display: 'flex', alignItems: 'center', gap: '8px', flexWrap: 'wrap' }}>
          <h2 style={{ margin: 0, fontSize: '1rem', color: '#d29922' }}>
            Diagnostics &amp; Debug Suite
          </h2>
          <span
            style={{
              fontSize: '0.75rem',
              padding: '2px 8px',
              borderRadius: '999px',
              background: fwDebugSupported ? 'rgba(63,185,80,0.18)' : 'rgba(139,148,158,0.18)',
              color: fwDebugSupported ? 'var(--green)' : 'var(--text-secondary)',
            }}
          >
            {!connected
              ? 'Offline'
              : fwDebugSupported
                ? `Debug FW v${probe?.protoMajor ?? 1}.${probe?.protoMinor ?? 0} · ${probe?.fwGitSha || 'dev'}`
                : 'Release / Legacy FW (Compat Mode)'}
          </span>
        </div>
        <div style={{ display: 'flex', gap: '6px', flexWrap: 'wrap' }}>
          <button onClick={actions.handleDebugProbe} disabled={!connected}>
            Re-Probe
          </button>
          <button onClick={actions.handleExportDebugBundle}>Export Bug Report JSON</button>
          <button onClick={() => setOpen((v) => !v)}>{open ? 'Hide' : 'Show'}</button>
        </div>
      </div>

      {open && (
        <div style={{ marginTop: '14px', display: 'grid', gap: '12px' }}>
          {/* Reset Reason + Bootloader Row */}
          {probe && (
            <div
              style={{
                display: 'flex',
                alignItems: 'center',
                justifyContent: 'space-between',
                flexWrap: 'wrap',
                gap: '8px',
                padding: '8px 12px',
                borderRadius: '8px',
                background: probe.crashDetected
                  ? 'rgba(248, 81, 73, 0.14)'
                  : 'rgba(255, 255, 255, 0.03)',
                border: probe.crashDetected
                  ? '1px solid rgba(248, 81, 73, 0.5)'
                  : '1px solid var(--border)',
                fontSize: '0.82rem',
              }}
            >
              <div>
                <strong>Boot #{probe.bootCount}</strong> · Reset: <span>{resetName}</span> · Uptime:{' '}
                <span>{probe.uptimeSec}s</span> · FW: <code>{probe.fwVersion || 'debug'}</code>
                {probe.crashDetected && (
                  <strong style={{ color: 'var(--red)', marginLeft: '8px' }}>
                    ⚠ Previous Crash Detected
                  </strong>
                )}
              </div>
              {(caps & DEBUG_CAP_BOOTLOADER) !== 0 && (
                <button
                  onClick={handleBootloader}
                  disabled={!connected}
                  style={{
                    borderColor: 'rgba(248, 81, 73, 0.6)',
                    color: '#f85149',
                  }}
                >
                  Reboot to Flash Mode (USB-JTAG)
                </button>
              )}
            </div>
          )}

          {/* Core 1 DSP Profiler */}
          <div
            style={{
              padding: '10px 12px',
              borderRadius: '8px',
              border: '1px solid var(--border)',
              background: 'rgba(0,0,0,0.2)',
            }}
          >
            <div
              style={{
                display: 'flex',
                justifyContent: 'space-between',
                alignItems: 'center',
                flexWrap: 'wrap',
                gap: '8px',
                marginBottom: '8px',
              }}
            >
              <strong style={{ fontSize: '0.88rem' }}>Core 1 DSP Profiler &amp; Health</strong>
              <div style={{ display: 'flex', gap: '6px' }}>
                <button
                  onClick={() => actions.handleDebugTelemetry(true, 4, false)}
                  disabled={!connected || !(caps & DEBUG_CAP_PROFILER)}
                >
                  Start (4 Hz)
                </button>
                <button
                  onClick={() => actions.handleDebugTelemetry(false, 4, false)}
                  disabled={!connected || !(caps & DEBUG_CAP_PROFILER)}
                >
                  Stop
                </button>
                <button
                  onClick={() => actions.handleDebugTelemetry(true, 4, true)}
                  disabled={!connected || !(caps & DEBUG_CAP_PROFILER)}
                >
                  Reset Peaks
                </button>
              </div>
            </div>
            <div
              style={{
                display: 'grid',
                gridTemplateColumns: 'repeat(auto-fit, minmax(135px, 1fr))',
                gap: '8px',
                fontSize: '0.8rem',
              }}
            >
              <div>
                CPU Load:{' '}
                <strong
                  style={{
                    color:
                      (telemetry?.cpuLoadPct ?? 0) > 85
                        ? 'var(--red)'
                        : (telemetry?.cpuLoadPct ?? 0) > 65
                          ? '#d29922'
                          : 'var(--green)',
                  }}
                >
                  {telemetry ? `${telemetry.cpuLoadPct.toFixed(1)}%` : '—'}
                </strong>
              </div>
              <div>
                Block Avg / Peak:{' '}
                <strong>
                  {telemetry
                    ? `${telemetry.avgBlockUs} / ${telemetry.peakBlockUs} µs (/${telemetry.budgetUs}µs)`
                    : '—'}
                </strong>
              </div>
              <div>
                DMA Underruns:{' '}
                <strong style={{ color: (telemetry?.underrunCount ?? 0) > 0 ? 'var(--red)' : 'inherit' }}>
                  {telemetry ? telemetry.underrunCount : '—'}
                </strong>
              </div>
              <div>
                Clips / Limiter:{' '}
                <strong>
                  {telemetry ? `${telemetry.clipCount} / ${telemetry.limiterCount}` : '—'}
                </strong>
              </div>
              <div>
                Stack HWM (C1/C0):{' '}
                <strong>
                  {telemetry ? `${telemetry.core1StackHwm}B / ${telemetry.core0StackHwm}B` : '—'}
                </strong>
              </div>
              <div>
                Free SRAM:{' '}
                <strong>
                  {telemetry ? `${(telemetry.freeHeapBytes / 1024).toFixed(1)} KB` : '—'}
                </strong>
              </div>
            </div>
          </div>

          {/* Test Tone / Sweep Generator */}
          <div
            style={{
              padding: '10px 12px',
              borderRadius: '8px',
              border: '1px solid var(--border)',
              background: 'rgba(0,0,0,0.2)',
            }}
          >
            <div
              style={{
                display: 'flex',
                justifyContent: 'space-between',
                alignItems: 'center',
                flexWrap: 'wrap',
                gap: '8px',
                marginBottom: '8px',
              }}
            >
              <strong style={{ fontSize: '0.88rem' }}>
                Test Tone &amp; Log Sweep Generator
                <span style={{ fontWeight: 400, color: 'var(--text-secondary)', marginLeft: '8px', fontSize: '0.78rem' }}>
                  ({fwDebugSupported && (caps & DEBUG_CAP_TONE_GEN) ? 'Firmware 24-bit Pre-DSP' : 'Browser WebAudio Fallback'})
                </span>
              </strong>
              <div style={{ display: 'flex', gap: '6px' }}>
                <button
                  className={toneMode === 1 ? 'primary' : ''}
                  onClick={() => actions.handleDebugTone(1, toneNegDb, toneFreq, sweepSec)}
                >
                  {toneMode === 1 ? `Sine Active (${toneFreq} Hz)` : 'Play Sine'}
                </button>
                <button
                  className={toneMode === 2 ? 'primary' : ''}
                  onClick={() => actions.handleDebugTone(2, toneNegDb, toneFreq, sweepSec)}
                >
                  {toneMode === 2
                    ? `Sweep (${telemetry?.toneFreqHz || '...'} Hz)`
                    : `Log Sweep (${sweepSec}s)`}
                </button>
                <button onClick={() => actions.handleDebugTone(0, toneNegDb, toneFreq, sweepSec)}>
                  Stop Tone
                </button>
              </div>
            </div>
            <div style={{ display: 'flex', gap: '6px', flexWrap: 'wrap', alignItems: 'center', fontSize: '0.8rem' }}>
              {TONE_PRESETS.map((hz) => (
                <button
                  key={hz}
                  onClick={() => {
                    setToneFreq(hz);
                    if (toneMode === 1) actions.handleDebugTone(1, toneNegDb, hz, sweepSec);
                  }}
                  style={{ padding: '2px 7px', fontSize: '0.76rem' }}
                >
                  {hz >= 1000 ? `${hz / 1000}k` : `${hz}Hz`}
                </button>
              ))}
              <label style={{ marginLeft: '6px' }}>
                Hz:
                <input
                  type="number"
                  min={20}
                  max={20000}
                  value={toneFreq}
                  onChange={(e) => setToneFreq(Number(e.target.value) || 60)}
                  style={{ width: '74px', marginLeft: '4px' }}
                />
              </label>
              <label>
                Level (-dBFS):
                <input
                  type="number"
                  min={3}
                  max={60}
                  value={toneNegDb}
                  onChange={(e) => setToneNegDb(Math.max(3, Math.min(60, Number(e.target.value) || 12)))}
                  style={{ width: '56px', marginLeft: '4px' }}
                />
              </label>
              <label>
                Sweep(s):
                <input
                  type="number"
                  min={1}
                  max={30}
                  value={sweepSec}
                  onChange={(e) => setSweepSec(Math.max(1, Math.min(30, Number(e.target.value) || 8)))}
                  style={{ width: '50px', marginLeft: '4px' }}
                />
              </label>
              {toneMode > 0 && (
                <span style={{ color: '#d29922' }}>Active via {toneSource}</span>
              )}
            </div>
          </div>

          {/* Live Firmware Log Stream + HID Trace Side-by-Side */}
          <div style={{ display: 'grid', gridTemplateColumns: 'repeat(auto-fit, minmax(290px, 1fr))', gap: '10px' }}>
            <div
              style={{
                padding: '10px',
                borderRadius: '8px',
                border: '1px solid var(--border)',
                background: 'rgba(0,0,0,0.25)',
              }}
            >
              <div style={{ display: 'flex', justifyContent: 'space-between', marginBottom: '6px' }}>
                <strong style={{ fontSize: '0.84rem' }}>Live Firmware Logs (0x73)</strong>
                <div style={{ display: 'flex', gap: '4px' }}>
                  <button
                    onClick={() => actions.handleDebugLogCtrl(true, true)}
                    disabled={!connected || !(caps & DEBUG_CAP_LOG_STREAM)}
                    style={{ fontSize: '0.74rem', padding: '2px 6px' }}
                  >
                    Stream
                  </button>
                  <button
                    onClick={() => actions.handleDebugLogCtrl(false, false)}
                    disabled={!connected || !(caps & DEBUG_CAP_LOG_STREAM)}
                    style={{ fontSize: '0.74rem', padding: '2px 6px' }}
                  >
                    Pause
                  </button>
                  <button
                    onClick={actions.handleClearDebugLogs}
                    style={{ fontSize: '0.74rem', padding: '2px 6px' }}
                  >
                    Clear
                  </button>
                </div>
              </div>
              <pre
                style={{
                  margin: 0,
                  height: '150px',
                  overflowY: 'auto',
                  fontSize: '0.72rem',
                  whiteSpace: 'pre-wrap',
                  color: '#c9d1d9',
                }}
              >
                {fwLogs || '(No firmware log chunks yet — click Stream when connected to Debug FW)'}
              </pre>
            </div>

            <div
              style={{
                padding: '10px',
                borderRadius: '8px',
                border: '1px solid var(--border)',
                background: 'rgba(0,0,0,0.25)',
              }}
            >
              <div style={{ display: 'flex', justifyContent: 'space-between', marginBottom: '6px' }}>
                <strong style={{ fontSize: '0.84rem' }}>HID Packet Inspector ({hidTrace.length})</strong>
                <button
                  onClick={actions.handleClearHidTrace}
                  style={{ fontSize: '0.74rem', padding: '2px 6px' }}
                >
                  Clear
                </button>
              </div>
              <pre
                style={{
                  margin: 0,
                  height: '150px',
                  overflowY: 'auto',
                  fontSize: '0.72rem',
                  whiteSpace: 'pre',
                  color: '#8b949e',
                }}
              >
                {hidTrace.length === 0
                  ? '(Connect DAC to inspect live 64-byte TX/RX packets)'
                  : hidTrace
                      .slice(-40)
                      .map((e) => `${e.time} ${e.dir} 0x${e.cmd.toString(16).padStart(2, '0')} | ${e.hex}`)
                      .join('\n')}
              </pre>
            </div>
          </div>
        </div>
      )}
    </section>
  );
}
