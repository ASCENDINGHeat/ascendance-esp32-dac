import React, { useCallback, useRef, useState } from 'react';
import { useAscendanceDevice } from './hooks/useAscendanceDevice.js';
import { HeaderBar } from './components/HeaderBar.jsx';
import { VisualizerCard } from './components/VisualizerCard.jsx';
import { BandGrid } from './components/BandGrid.jsx';
import { ToneControlCard } from './components/ToneControlCard.jsx';
import { MatrixCard } from './components/MatrixCard.jsx';
import { DynamicsCard } from './components/DynamicsCard.jsx';
import { LogPanel } from './components/LogPanel.jsx';
import { DebugSuitePanel } from './components/DebugSuitePanel.jsx';

const IS_DEBUG_SUITE =
  typeof __ASCENDANCE_DEBUG_SUITE__ !== 'undefined' && Boolean(__ASCENDANCE_DEBUG_SUITE__);

export default function App() {
  const [showPhase, setShowPhase] = useState(false);
  const [showGroupDelay, setShowGroupDelay] = useState(false);
  const [hoveredBandIdx, setHoveredBandIdx] = useState(-1);
  const [draggedBandIdx, setDraggedBandIdx] = useState(-1);
  const fileImportRef = useRef(null);

  const handleClearSelection = useCallback(() => {
    setHoveredBandIdx(-1);
    setDraggedBandIdx(-1);
  }, []);

  const { state, actions } = useAscendanceDevice({
    onClearSelection: handleClearSelection,
    enableDebugSuite: IS_DEBUG_SUITE,
  });

  return (
    <div className="container">
      <input
        ref={fileImportRef}
        type="file"
        id="fileImportInput"
        accept=".txt,.json"
        style={{ display: 'none' }}
        onChange={actions.handleImportFile}
      />

      <HeaderBar
        sampleRateHz={state.sampleRateHz}
        abBypass={state.abBypass}
        connected={state.connected}
        debugSuite={IS_DEBUG_SUITE}
        onToggleAb={actions.handleToggleAb}
        onConnectToggle={actions.handleConnectToggle}
      />

      {IS_DEBUG_SUITE && (
        <DebugSuitePanel
          connected={state.connected}
          debugState={state.debugState}
          actions={actions}
        />
      )}

      <VisualizerCard
        bands={state.activeBands}
        preampDb={state.preampDb}
        sampleRateHz={state.sampleRateHz}
        abBypass={state.abBypass}
        showPhase={showPhase}
        showGroupDelay={showGroupDelay}
        activeSlotIdx={state.activeSlotIdx}
        slotNames={state.slotNames}
        hoveredBandIdx={hoveredBandIdx}
        draggedBandIdx={draggedBandIdx}
        onTogglePhase={setShowPhase}
        onToggleGroupDelay={setShowGroupDelay}
        onSelectSlot={actions.handleSelectSlot}
        onRenameSlot={actions.handleRenameSlot}
        onResetSlot={actions.handleResetSlot}
        onApplyTemplate={actions.handleApplyTemplate}
        onChangePreamp={actions.handleChangePreamp}
        onHoverBand={setHoveredBandIdx}
        onDragBand={setDraggedBandIdx}
        onDragEnd={() => setDraggedBandIdx(-1)}
        onUpdateBand={actions.handleUpdateBand}
        onAddBandAt={actions.handleAddBand}
      />

      <BandGrid
        bands={state.activeBands}
        selectedChannel={state.selectedChannel}
        hoveredBandIdx={hoveredBandIdx}
        draggedBandIdx={draggedBandIdx}
        onSelectChannel={actions.handleSelectChannel}
        onBandCountPreset={(count) => actions.handleResizeBandCount(count, true)}
        onSetCustomBandCount={(count) => actions.handleResizeBandCount(count, false)}
        onSwitchToGeq={actions.handleSwitchToGeq}
        onAddBand={() => actions.handleAddBand()}
        onUpdateBand={actions.handleUpdateBand}
        onSendLiveBand={actions.handleSendLiveBand}
        onRemoveBand={actions.handleRemoveBand}
        onHoverBand={setHoveredBandIdx}
        onImportClick={() => fileImportRef.current?.click()}
        onQuickImportAutoEq={actions.handleQuickImportAutoEq}
        sampleRateHz={state.sampleRateHz}
        onExportApo={actions.handleExportApo}
        onExportJson={actions.handleExportJson}
        onResetBands={actions.handleResetBands}
        onSaveToDac={actions.handleSaveToDac}
      />

      <ToneControlCard
        toneBassDb={state.dspPro.toneBassDb}
        toneTrebleDb={state.dspPro.toneTrebleDb}
        onChangeTone={actions.handleChangeTone}
      />

      <MatrixCard mixer={state.mixer} onChangeMixer={actions.handleChangeMixer} />

      <DynamicsCard
        dynamics={state.dynamics}
        harmonics={state.harmonics}
        dspPro={state.dspPro}
        sampleRateHz={state.sampleRateHz}
        onChangeDynamics={actions.handleChangeDynamics}
        onChangeHarmonics={actions.handleChangeHarmonics}
        onChangeDspPro={actions.handleChangeDspPro}
        onChangePower={actions.handleChangePower}
        onUploadFirFile={actions.handleUploadFirFile}
        onClearFir={actions.handleClearFir}
      />

      <LogPanel logs={state.logs} />
    </div>
  );
}
