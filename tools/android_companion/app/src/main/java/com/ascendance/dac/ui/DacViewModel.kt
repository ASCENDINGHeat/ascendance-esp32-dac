package com.ascendance.dac.ui

import android.app.Application
import android.content.Context
import android.content.Intent
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.ascendance.dac.BuildConfig
import com.ascendance.dac.data.LocalPresetRepository
import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.DspProConfig
import com.ascendance.dac.model.DynamicsConfig
import com.ascendance.dac.model.FilterType
import com.ascendance.dac.model.HarmonicsConfig
import com.ascendance.dac.model.LocalPreset
import com.ascendance.dac.model.MixerConfig
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.model.PeqChannel
import com.ascendance.dac.ui.theme.AppThemeMode
import com.ascendance.dac.usb.AscendanceUsbTransport
import com.ascendance.dac.usb.HidIncomingMessage
import com.ascendance.dac.usb.PeqPacketCodec
import com.ascendance.dac.usb.UsbConnectionInfo
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.UUID

data class DacUiState(
    val usbInfo: UsbConnectionInfo = UsbConnectionInfo(),
    val offlineDemoMode: Boolean = true,
    val linkedStereo: Boolean = true,
    val selectedChannel: PeqChannel = PeqChannel.LINKED,
    val activePresetSlot: Int = 0,
    val slotNames: List<String> = DspDefaults.defaultSlotNames(),
    val sampleRateHz: Int = 48000,
    val preampDb: Float = 0.0f,
    val abBypass: Boolean = false,
    val leftBands: List<PeqBand> = DspDefaults.createDefaultBands(5),
    val rightBands: List<PeqBand> = DspDefaults.createDefaultBands(5),
    val selectedBandIdx: Int = 0,
    val showPhase: Boolean = false,
    val showGroupDelay: Boolean = false,
    val mixer: MixerConfig = MixerConfig(),
    val dynamics: DynamicsConfig = DynamicsConfig(),
    val harmonics: HarmonicsConfig = HarmonicsConfig(),
    val dspPro: DspProConfig = DspProConfig(),
    val localPresets: List<LocalPreset> = emptyList(),
    val logs: List<String> = emptyList(),
    val statusBanner: String? = null,
    val pendingOfflineDraft: Boolean = false,
    val hasUnsavedChanges: Boolean = false,
    val themeMode: AppThemeMode = AppThemeMode.DARK_STUDIO
) {
    val activeBands: List<PeqBand>
        get() = if (selectedChannel == PeqChannel.RIGHT && !linkedStereo) rightBands else leftBands
}

class DacViewModel(application: Application) : AndroidViewModel(application) {

    private val prefs = application.getSharedPreferences("ascendance_prefs", Context.MODE_PRIVATE)
    private val transport = AscendanceUsbTransport(application)
    private val presetRepo = LocalPresetRepository(application)

    private val _uiState = MutableStateFlow(
        DacUiState(themeMode = AppThemeMode.fromKey(prefs.getString("theme_mode", null)))
    )
    val uiState: StateFlow<DacUiState> = _uiState.asStateFlow()

    private val _debugState = MutableStateFlow(DebugSuiteState())
    val debugState: StateFlow<DebugSuiteState> = _debugState.asStateFlow()
    private val fallbackTonePlayer = AndroidFallbackTonePlayer(viewModelScope)
    private var debugProbeTimeoutJob: Job? = null

    private val bandThrottleJobs = HashMap<Pair<PeqChannel, Int>, Job>()
    private var preampThrottleJob: Job? = null
    private var mixerThrottleJob: Job? = null
    private var harmonicsThrottleJob: Job? = null
    private var dspProThrottleJob: Job? = null
    private var suppressOfflineDraftTracking = false

    private val timeFmt = SimpleDateFormat("HH:mm:ss", Locale.US)

    private fun cancelPendingBandAndPreampThrottles() {
        bandThrottleJobs.values.forEach { it.cancel() }
        bandThrottleJobs.clear()
        preampThrottleJob?.cancel()
        preampThrottleJob = null
    }

    private fun cancelAllLiveThrottles() {
        cancelPendingBandAndPreampThrottles()
        mixerThrottleJob?.cancel()
        mixerThrottleJob = null
        harmonicsThrottleJob?.cancel()
        harmonicsThrottleJob = null
        dspProThrottleJob?.cancel()
        dspProThrottleJob = null
    }

    init {
        appendLog("ASCENDANCE Android Companion ready. Plug USB-C DAC or edit offline.")

        viewModelScope.launch {
            val saved = presetRepo.loadAll()
            _uiState.update { it.copy(localPresets = saved) }
        }

        viewModelScope.launch {
            transport.connectionInfo.collect { info ->
                val wasConnected = _uiState.value.usbInfo.connected
                _uiState.update { state ->
                    state.copy(
                        usbInfo = info,
                        offlineDemoMode = if (info.connected) false else state.offlineDemoMode
                    )
                }
                if (!wasConnected && info.connected) {
                    syncFromHardware()
                    if (BuildConfig.DEBUG_SUITE) {
                        debugProbe()
                    }
                } else if (wasConnected && !info.connected) {
                    debugProbeTimeoutJob?.cancel()
                    _debugState.update { it.copy(fwDebugSupported = false, probe = null, telemetry = null) }
                }
            }
        }

        viewModelScope.launch {
            transport.incomingMessages.collect { msg ->
                handleIncomingMessage(msg)
            }
        }

        if (BuildConfig.DEBUG_SUITE) {
            viewModelScope.launch {
                transport.rawPacketTrace.collect { (dir, bytes) ->
                    if (bytes.size >= 3) {
                        val entry = DebugHidTraceEntry(
                            time = timeFmt.format(Date()),
                            dir = dir,
                            cmd = bytes[2].toInt() and 0xFF,
                            hex = PeqPacketCodec.formatHexPreview(bytes, 16)
                        )
                        _debugState.update { st ->
                            st.copy(hidTrace = (st.hidTrace + entry).takeLast(120))
                        }
                    }
                }
            }
        }

        viewModelScope.launch {
            transport.logs.collect { line ->
                appendLog(line)
            }
        }
    }

    fun setThemeMode(mode: AppThemeMode) {
        prefs.edit().putString("theme_mode", mode.key).apply()
        _uiState.update { it.copy(themeMode = mode) }
    }

    fun handleNewIntent(intent: Intent?) {
        transport.handleNewIntent(intent)
    }

    fun connectUsb() {
        transport.scanAndConnect()
    }

    fun disconnectUsb() {
        cancelAllLiveThrottles()
        transport.disconnect()
        _uiState.update { it.copy(offlineDemoMode = true) }
    }

    fun setOfflineDemoMode(enabled: Boolean) {
        if (!enabled && !_uiState.value.usbInfo.connected) {
            connectUsb()
        } else {
            _uiState.update { it.copy(offlineDemoMode = enabled) }
        }
    }

    fun dismissBanner() {
        _uiState.update { it.copy(statusBanner = null) }
    }

    fun syncFromHardware() {
        if (!_uiState.value.usbInfo.connected) return
        cancelAllLiveThrottles()
        viewModelScope.launch {
            suppressOfflineDraftTracking = true
            _uiState.update { it.copy(hasUnsavedChanges = false) }
            appendLog("Syncing EQ, Matrix & Dynamics from DAC...")
            for (b in 0 until DspDefaults.MAX_BANDS) {
                transport.sendPacket(PeqPacketCodec.buildGetBand(b, PeqChannel.LEFT))
            }
            for (b in 0 until DspDefaults.MAX_BANDS) {
                transport.sendPacket(PeqPacketCodec.buildGetBand(b, PeqChannel.RIGHT))
            }
            transport.sendPacket(
                PeqPacketCodec.buildGetBand(PeqPacketCodec.BAND_IDX_CUSTOM_MATRIX_QUERY, PeqChannel.LINKED)
            )
            transport.sendPacket(
                PeqPacketCodec.buildGetBand(PeqPacketCodec.BAND_IDX_EXT_STATE_QUERY, PeqChannel.LINKED)
            )
            delay(150)
            suppressOfflineDraftTracking = false
        }
    }

    fun pushCurrentStateToHardware(commitToNvs: Boolean = false) {
        val state = _uiState.value
        if (!state.usbInfo.connected) {
            _uiState.update { it.copy(statusBanner = "Connect USB DAC first to preview curves.") }
            return
        }
        cancelAllLiveThrottles()
        viewModelScope.launch {
            transport.sendPacket(PeqPacketCodec.buildSetDualMono(state.linkedStereo))
            transport.sendPacket(PeqPacketCodec.buildSetPreampLive(state.preampDb))
            if (state.linkedStereo) {
                transport.sendPacket(PeqPacketCodec.buildSetBandCount(state.leftBands.size, PeqChannel.LINKED))
                state.leftBands.forEachIndexed { idx, band ->
                    transport.sendPacket(PeqPacketCodec.buildSetBandLive(idx, PeqChannel.LINKED, band))
                }
            } else {
                transport.sendPacket(PeqPacketCodec.buildSetBandCount(state.leftBands.size, PeqChannel.LEFT))
                state.leftBands.forEachIndexed { idx, band ->
                    transport.sendPacket(PeqPacketCodec.buildSetBandLive(idx, PeqChannel.LEFT, band))
                }
                transport.sendPacket(PeqPacketCodec.buildSetBandCount(state.rightBands.size, PeqChannel.RIGHT))
                state.rightBands.forEachIndexed { idx, band ->
                    transport.sendPacket(PeqPacketCodec.buildSetBandLive(idx, PeqChannel.RIGHT, band))
                }
            }
            transport.sendPacket(PeqPacketCodec.buildSetMixer(state.mixer))
            transport.sendPacket(PeqPacketCodec.buildSetDynamics(state.dynamics))
            transport.sendPacket(PeqPacketCodec.buildSetHarmonics(state.harmonics))
            transport.sendPacket(PeqPacketCodec.buildSetDspPro(state.dspPro, state.dynamics.oledView))
            transport.sendPacket(
                PeqPacketCodec.buildSetPowerConfig(state.dynamics.autoMuteSec, state.dynamics.oledDimSec)
            )
            transport.sendPacket(PeqPacketCodec.buildSetAbBypass(state.abBypass))
            if (commitToNvs) {
                transport.sendPacket(PeqPacketCodec.buildSaveToPreset())
                _uiState.update {
                    it.copy(
                        pendingOfflineDraft = false,
                        hasUnsavedChanges = false,
                        statusBanner = "Applied profile & saved to DAC."
                    )
                }
                appendLog("Applied active settings & saved to DAC.")
            } else {
                _uiState.update {
                    it.copy(
                        pendingOfflineDraft = false,
                        statusBanner = "Previewing draft curve live on DAC."
                    )
                }
                appendLog("Previewing active settings live on DAC.")
            }
        }
    }

    private fun handleIncomingMessage(msg: HidIncomingMessage) {
        when (msg) {
            is HidIncomingMessage.DebugProbeReport -> {
                debugProbeTimeoutJob?.cancel()
                _debugState.update { it.copy(fwDebugSupported = true, probe = msg) }
                return
            }
            is HidIncomingMessage.DebugTelemetryReport -> {
                _debugState.update { st ->
                    st.copy(
                        fwDebugSupported = true,
                        telemetry = msg,
                        toneMode = if (msg.toneMode > 0) msg.toneMode else if (st.toneSource == "firmware") 0 else st.toneMode
                    )
                }
                return
            }
            is HidIncomingMessage.DebugLogChunkReport -> {
                _debugState.update { st ->
                    val combined = st.fwLogs + msg.text
                    st.copy(
                        fwDebugSupported = true,
                        fwLogs = if (combined.length > 12000) combined.takeLast(10000) else combined
                    )
                }
                return
            }
            else -> _uiState.update { state -> HidStateReducer.reduce(state, msg) }
        }
    }

    fun selectBand(idx: Int) {
        val count = _uiState.value.activeBands.size
        if (count == 0) return
        _uiState.update { it.copy(selectedBandIdx = idx.coerceIn(0, count - 1)) }
    }

    fun togglePhase(show: Boolean) {
        _uiState.update { it.copy(showPhase = show) }
    }

    fun toggleGroupDelay(show: Boolean) {
        _uiState.update { it.copy(showGroupDelay = show) }
    }

    fun selectEditorChannel(ch: PeqChannel) {
        cancelPendingBandAndPreampThrottles()
        val prev = _uiState.value
        when (ch) {
            PeqChannel.LINKED -> {
                _uiState.update {
                    it.copy(
                        linkedStereo = true,
                        selectedChannel = PeqChannel.LINKED,
                        rightBands = it.leftBands,
                        selectedBandIdx = it.selectedBandIdx.coerceIn(0, it.leftBands.lastIndex)
                    )
                }
                if (prev.usbInfo.connected) {
                    transport.sendPacket(PeqPacketCodec.buildSetDualMono(true))
                    _uiState.value.leftBands.forEachIndexed { idx, band ->
                        transport.sendPacket(PeqPacketCodec.buildSetBandLive(idx, PeqChannel.LINKED, band))
                    }
                }
                appendLog("Switched to Stereo Linked PEQ (L mirrored to R).")
            }
            PeqChannel.LEFT, PeqChannel.RIGHT -> {
                val wasLinked = prev.linkedStereo
                _uiState.update {
                    val target = if (ch == PeqChannel.RIGHT) it.rightBands else it.leftBands
                    it.copy(
                        linkedStereo = false,
                        selectedChannel = ch,
                        selectedBandIdx = it.selectedBandIdx.coerceIn(0, target.lastIndex)
                    )
                }
                if (wasLinked && prev.usbInfo.connected) {
                    transport.sendPacket(PeqPacketCodec.buildSetDualMono(false))
                }
                appendLog("Editing ${ch.label} Channel (Dual-Mono).")
            }
        }
    }

    fun toggleAbBypass() {
        val next = !_uiState.value.abBypass
        _uiState.update { it.copy(abBypass = next) }
        transport.sendPacket(PeqPacketCodec.buildSetAbBypass(next))
        appendLog(if (next) "A/B Compare: EQ BYPASSED (Preamp-normalized)" else "A/B Compare: EQ ACTIVE")
    }

    fun updatePreamp(gainDb: Float) {
        val safeGain = if (gainDb.isFinite()) gainDb else 0.0f
        val clamped = safeGain.coerceIn(DspDefaults.MIN_PREAMP_DB, DspDefaults.MAX_PREAMP_DB)
        _uiState.update {
            it.copy(
                preampDb = clamped,
                pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                hasUnsavedChanges = true
            )
        }
        preampThrottleJob?.cancel()
        preampThrottleJob = viewModelScope.launch {
            delay(16)
            transport.sendPacket(PeqPacketCodec.buildSetPreampLive(clamped))
        }
    }

    fun updateBand(index: Int, updated: PeqBand, throttleMs: Long = 16L) {
        val clamped = updated.clamped()
        val state = _uiState.value
        val ch = state.selectedChannel
        val targetList = state.activeBands
        if (index !in targetList.indices) return

        val nextList = targetList.toMutableList().apply { this[index] = clamped }
        _uiState.update { cur ->
            val draftFlag = if (!cur.usbInfo.connected && !suppressOfflineDraftTracking) true else cur.pendingOfflineDraft
            when {
                cur.linkedStereo -> cur.copy(
                    leftBands = nextList,
                    rightBands = nextList,
                    pendingOfflineDraft = draftFlag,
                    hasUnsavedChanges = true
                )
                ch == PeqChannel.RIGHT -> cur.copy(
                    rightBands = nextList,
                    pendingOfflineDraft = draftFlag,
                    hasUnsavedChanges = true
                )
                else -> cur.copy(
                    leftBands = nextList,
                    pendingOfflineDraft = draftFlag,
                    hasUnsavedChanges = true
                )
            }
        }

        val key = ch to index
        bandThrottleJobs[key]?.cancel()
        bandThrottleJobs[key] = viewModelScope.launch {
            if (throttleMs > 0) delay(throttleMs)
            transport.sendPacket(PeqPacketCodec.buildSetBandLive(index, ch, clamped))
        }
    }

    fun addBand(freqHz: Int? = null, gainDb: Float = 0.0f) {
        val state = _uiState.value
        val cur = state.activeBands
        if (cur.size >= DspDefaults.MAX_BANDS) return

        val newFreq = (freqHz ?: DspDefaults.suggestNextFrequency(cur))
            .coerceIn(DspDefaults.MIN_FREQ_HZ, DspDefaults.MAX_FREQ_HZ)
        val newBand = PeqBand(
            type = FilterType.PEAKING.code,
            freq = newFreq,
            gain = gainDb.coerceIn(DspDefaults.MIN_GAIN_DB, DspDefaults.MAX_GAIN_DB),
            q = 1.00f
        )
        val newList = cur + newBand
        val ch = state.selectedChannel

        _uiState.update {
            when {
                it.linkedStereo -> it.copy(
                    leftBands = newList,
                    rightBands = newList,
                    selectedBandIdx = newList.lastIndex,
                    pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                    hasUnsavedChanges = true
                )
                ch == PeqChannel.RIGHT -> it.copy(
                    rightBands = newList,
                    selectedBandIdx = newList.lastIndex,
                    pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                    hasUnsavedChanges = true
                )
                else -> it.copy(
                    leftBands = newList,
                    selectedBandIdx = newList.lastIndex,
                    pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                    hasUnsavedChanges = true
                )
            }
        }
        transport.sendPacket(PeqPacketCodec.buildSetBandCount(newList.size, ch))
        transport.sendPacket(PeqPacketCodec.buildSetBandLive(newList.lastIndex, ch, newBand))
        appendLog("Added Band ${newList.size} @ ${newFreq}Hz")
    }

    fun removeBand(idx: Int) {
        val state = _uiState.value
        val cur = state.activeBands
        if (cur.size <= DspDefaults.MIN_BANDS || idx !in cur.indices) return
        cancelPendingBandAndPreampThrottles()
        val newList = cur.toMutableList().apply { removeAt(idx) }
        val ch = state.selectedChannel

        _uiState.update {
            val nextSel = it.selectedBandIdx.coerceIn(0, newList.lastIndex)
            when {
                it.linkedStereo -> it.copy(
                    leftBands = newList,
                    rightBands = newList,
                    selectedBandIdx = nextSel,
                    pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                    hasUnsavedChanges = true
                )
                ch == PeqChannel.RIGHT -> it.copy(
                    rightBands = newList,
                    selectedBandIdx = nextSel,
                    pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                    hasUnsavedChanges = true
                )
                else -> it.copy(
                    leftBands = newList,
                    selectedBandIdx = nextSel,
                    pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                    hasUnsavedChanges = true
                )
            }
        }
        transport.sendPacket(PeqPacketCodec.buildSetBandCount(newList.size, ch))
        newList.forEachIndexed { bIdx, b ->
            transport.sendPacket(PeqPacketCodec.buildSetBandLive(bIdx, ch, b))
        }
        appendLog("Removed band ${idx + 1} (${newList.size} bands active).")
    }

    fun updateMixer(config: MixerConfig) {
        val safe = config.sanitized()
        _uiState.update {
            it.copy(
                mixer = safe,
                pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                hasUnsavedChanges = true
            )
        }
        mixerThrottleJob?.cancel()
        mixerThrottleJob = viewModelScope.launch {
            delay(16)
            transport.sendPacket(PeqPacketCodec.buildSetMixer(safe))
        }
    }

    fun selectHardwarePreset(slot: Int) {
        cancelAllLiveThrottles()
        val safeSlot = slot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1)
        _uiState.update { it.copy(activePresetSlot = safeSlot, hasUnsavedChanges = false) }
        if (_uiState.value.usbInfo.connected) {
            transport.sendPacket(PeqPacketCodec.buildSelectProfile(safeSlot))
            viewModelScope.launch {
                delay(80)
                syncFromHardware()
            }
        }
        val slotLabel = DspDefaults.formatSlotLabel(safeSlot, _uiState.value.slotNames.getOrNull(safeSlot))
        appendLog("Selected Slot ${safeSlot + 1} ($slotLabel).")
    }

    fun applyStarterCurve(curveKey: String) {
        cancelPendingBandAndPreampThrottles()
        val (preamp, bands) = when (curveKey) {
            "bass" -> -2.5f to listOf(
                PeqBand(FilterType.LOW_SHELF.code, 80, 4.5f, 0.71f),
                PeqBand(FilterType.PEAKING.code, 250, 1.5f, 1.00f),
                PeqBand(FilterType.PEAKING.code, 1000, 0.0f, 1.00f),
                PeqBand(FilterType.PEAKING.code, 4000, -1.0f, 1.00f),
                PeqBand(FilterType.HIGH_SHELF.code, 10000, 0.5f, 0.71f)
            )
            "harman" -> -4.0f to listOf(
                PeqBand(FilterType.LOW_SHELF.code, 105, 5.0f, 0.71f),
                PeqBand(FilterType.PEAKING.code, 200, -1.5f, 1.20f),
                PeqBand(FilterType.PEAKING.code, 1200, 1.0f, 1.40f),
                PeqBand(FilterType.PEAKING.code, 3000, 2.5f, 1.80f),
                PeqBand(FilterType.HIGH_SHELF.code, 8000, -1.0f, 0.71f)
            )
            else -> 0.0f to DspDefaults.createDefaultBands(5)
        }
        _uiState.update {
            it.copy(
                linkedStereo = true,
                selectedChannel = PeqChannel.LINKED,
                preampDb = preamp,
                leftBands = bands,
                rightBands = bands,
                selectedBandIdx = 0,
                pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                hasUnsavedChanges = true,
                statusBanner = "Loaded '$curveKey' template into Slot ${it.activePresetSlot + 1}."
            )
        }
        if (_uiState.value.usbInfo.connected) {
            transport.sendPacket(PeqPacketCodec.buildSetDualMono(true))
            transport.sendPacket(PeqPacketCodec.buildSetBandCount(bands.size, PeqChannel.LINKED))
            transport.sendPacket(PeqPacketCodec.buildSetPreampLive(preamp))
            bands.forEachIndexed { idx, b ->
                transport.sendPacket(PeqPacketCodec.buildSetBandLive(idx, PeqChannel.LINKED, b))
            }
        }
        appendLog("Applied '$curveKey' template to Slot ${_uiState.value.activePresetSlot + 1}.")
    }

    fun renameActiveSlot(newName: String) {
        val state = _uiState.value
        val slot = state.activePresetSlot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1)
        val trimmed = PeqPacketCodec.truncateUtf8Bytes(newName, 16).ifEmpty { "Slot ${slot + 1}" }
        _uiState.update { cur ->
            val updated = cur.slotNames.toMutableList()
            if (slot in updated.indices) updated[slot] = trimmed
            cur.copy(slotNames = updated, statusBanner = "Renamed Slot ${slot + 1} to '$trimmed'.")
        }
        if (state.usbInfo.connected) {
            transport.sendPacket(PeqPacketCodec.buildRenameSlot(slot, trimmed))
        }
        appendLog("Renamed Slot ${slot + 1} to '$trimmed'.")
    }

    fun factoryResetActiveSlot() {
        cancelPendingBandAndPreampThrottles()
        val state = _uiState.value
        val slot = state.activePresetSlot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1)
        val defaultName = "Slot ${slot + 1}"
        val flatBands = DspDefaults.createDefaultBands(5)
        _uiState.update { cur ->
            val updated = cur.slotNames.toMutableList()
            if (slot in updated.indices) updated[slot] = defaultName
            cur.copy(
                slotNames = updated,
                linkedStereo = true,
                selectedChannel = PeqChannel.LINKED,
                preampDb = 0.0f,
                leftBands = flatBands,
                rightBands = flatBands,
                selectedBandIdx = 0,
                hasUnsavedChanges = false,
                statusBanner = "Reset Slot ${slot + 1} to Reference Flat."
            )
        }
        if (state.usbInfo.connected) {
            transport.sendPacket(PeqPacketCodec.buildFactoryResetSlot(slot))
        }
        appendLog("Factory reset Slot ${slot + 1} to Reference Flat.")
    }

    fun updateDynamics(config: DynamicsConfig) {
        _uiState.update {
            it.copy(
                dynamics = config,
                dspPro = it.dspPro.copy(autoPreampEnabled = config.autoPreampEnabled),
                pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                hasUnsavedChanges = true
            )
        }
        if (_uiState.value.usbInfo.connected) {
            transport.sendPacket(PeqPacketCodec.buildSetDynamics(config))
        }
    }

    fun updateHarmonics(config: HarmonicsConfig) {
        val safe = config.clamped()
        _uiState.update {
            it.copy(
                harmonics = safe,
                pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                hasUnsavedChanges = true
            )
        }
        harmonicsThrottleJob?.cancel()
        harmonicsThrottleJob = viewModelScope.launch {
            delay(16)
            if (_uiState.value.usbInfo.connected) {
                transport.sendPacket(PeqPacketCodec.buildSetHarmonics(safe))
            }
        }
    }

    fun updateDspPro(config: DspProConfig) {
        val safe = config.clamped()
        _uiState.update {
            it.copy(
                dspPro = safe,
                dynamics = it.dynamics.copy(autoPreampEnabled = safe.autoPreampEnabled),
                pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                hasUnsavedChanges = true
            )
        }
        dspProThrottleJob?.cancel()
        dspProThrottleJob = viewModelScope.launch {
            delay(16)
            if (_uiState.value.usbInfo.connected) {
                transport.sendPacket(PeqPacketCodec.buildSetDspPro(safe))
            }
        }
    }

    fun updatePowerConfig(autoMuteSec: Int, oledDimSec: Int) {
        val safeMute = autoMuteSec.coerceIn(0, 3600)
        val safeDim = oledDimSec.coerceIn(0, 3600)
        _uiState.update {
            it.copy(
                dynamics = it.dynamics.copy(autoMuteSec = safeMute, oledDimSec = safeDim),
                hasUnsavedChanges = true
            )
        }
        if (_uiState.value.usbInfo.connected) {
            transport.sendPacket(PeqPacketCodec.buildSetPowerConfig(safeMute, safeDim))
        }
        appendLog("Updated Power Cfg: Auto-Mute=${safeMute}s, OLED Dim=${safeDim}s.")
    }

    fun uploadFirFile(bytes: ByteArray, fileName: String) {
        val state = _uiState.value
        val ch = state.selectedChannel
        val parsed = PresetImportExportUseCase.parseFirImpulseBytes(bytes, fileName)
        if (parsed.isEmpty()) {
            _uiState.update { it.copy(statusBanner = "No valid FIR taps found in $fileName.") }
            return
        }
        val maxCap = if (state.sampleRateHz > 48000) 128 else 256
        val taps = if (parsed.size > maxCap) parsed.copyOf(maxCap) else parsed
        _uiState.update { cur ->
            val nextL = if (ch == PeqChannel.LINKED || ch == PeqChannel.LEFT) taps.size else cur.dynamics.firTapsL
            val nextR = if (ch == PeqChannel.LINKED || ch == PeqChannel.RIGHT) taps.size else cur.dynamics.firTapsR
            cur.copy(
                dynamics = cur.dynamics.copy(
                    firEnabled = true,
                    firTapsL = nextL,
                    firTapsR = nextR,
                    firMaxTaps = maxCap
                ),
                statusBanner = "Uploaded ${taps.size}-tap FIR (${fileName}) to ${ch.label}."
            )
        }
        if (state.usbInfo.connected) {
            PeqPacketCodec.buildUploadFirChunks(ch, taps, commitNvs = true).forEach { pkt ->
                transport.sendPacket(pkt)
            }
        }
        appendLog("Uploaded ${taps.size}-tap FIR (${ch.label}) from $fileName.")
    }

    fun clearFirImpulse() {
        val state = _uiState.value
        val ch = state.selectedChannel
        _uiState.update { cur ->
            val nextL = if (ch == PeqChannel.LINKED || ch == PeqChannel.LEFT) 0 else cur.dynamics.firTapsL
            val nextR = if (ch == PeqChannel.LINKED || ch == PeqChannel.RIGHT) 0 else cur.dynamics.firTapsR
            cur.copy(
                dynamics = cur.dynamics.copy(
                    firEnabled = (nextL > 0 || nextR > 0),
                    firTapsL = nextL,
                    firTapsR = nextR
                ),
                statusBanner = "Cleared FIR taps on ${ch.label}."
            )
        }
        if (state.usbInfo.connected) {
            PeqPacketCodec.buildUploadFirChunks(ch, FloatArray(0), commitNvs = true).forEach { pkt ->
                transport.sendPacket(pkt)
            }
        }
        appendLog("Cleared FIR taps on ${ch.label}.")
    }

    fun saveToHardwareNvs() {
        if (!_uiState.value.usbInfo.connected) {
            _uiState.update { it.copy(statusBanner = "Connect USB DAC first to save settings.") }
            return
        }
        transport.sendPacket(PeqPacketCodec.buildSaveToPreset())
        _uiState.update {
            it.copy(
                pendingOfflineDraft = false,
                hasUnsavedChanges = false,
                statusBanner = "Saved Slot ${it.activePresetSlot + 1} & Dynamics to DAC!"
            )
        }
        appendLog("Saved active slot, Matrix & Dynamics to DAC.")
    }

    fun resetActiveChannelFlat() {
        cancelPendingBandAndPreampThrottles()
        val state = _uiState.value
        val fresh = DspDefaults.createDefaultBands(state.activeBands.size)
        val ch = state.selectedChannel
        _uiState.update {
            when {
                it.linkedStereo -> it.copy(
                    leftBands = fresh,
                    rightBands = fresh,
                    preampDb = 0.0f,
                    pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                    hasUnsavedChanges = true
                )
                ch == PeqChannel.RIGHT -> it.copy(
                    rightBands = fresh,
                    preampDb = 0.0f,
                    pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                    hasUnsavedChanges = true
                )
                else -> it.copy(
                    leftBands = fresh,
                    preampDb = 0.0f,
                    pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                    hasUnsavedChanges = true
                )
            }
        }
        fresh.forEachIndexed { idx, b -> transport.sendPacket(PeqPacketCodec.buildSetBandLive(idx, ch, b)) }
        transport.sendPacket(PeqPacketCodec.buildSetPreampLive(0.0f))
        appendLog("Reset ${ch.label} curve (${fresh.size} bands) to 0.0 dB flat.")
    }

    // Unlimited Local Phone Preset Library
    fun saveCurrentAsLocalPreset(name: String) {
        val state = _uiState.value
        val newPreset = LocalPreset(
            id = UUID.randomUUID().toString(),
            name = name.trim().ifEmpty { "Headphone Profile" },
            updatedAtEpochMs = System.currentTimeMillis(),
            linkedStereo = state.linkedStereo,
            preampDb = state.preampDb,
            leftBands = state.leftBands,
            rightBands = state.rightBands,
            mixer = state.mixer
        )
        val updated = listOf(newPreset) + state.localPresets
        _uiState.update {
            it.copy(
                localPresets = updated,
                statusBanner = "Saved '${newPreset.name}' to phone library."
            )
        }
        viewModelScope.launch { presetRepo.saveAll(updated) }
        appendLog("Saved local preset '${newPreset.name}'.")
    }

    fun applyLocalPreset(preset: LocalPreset, alsoSaveToNvs: Boolean = false) {
        cancelPendingBandAndPreampThrottles()
        mixerThrottleJob?.cancel()
        mixerThrottleJob = null
        val safeMixer = preset.mixer.sanitized()
        val safeLeft = preset.leftBands.map { it.clamped() }.ifEmpty { DspDefaults.createDefaultBands(5) }
        val safeRight = if (preset.linkedStereo) {
            safeLeft
        } else {
            preset.rightBands.map { it.clamped() }.ifEmpty { DspDefaults.createDefaultBands(5) }
        }
        val safePreamp = (if (preset.preampDb.isFinite()) preset.preampDb else 0.0f)
            .coerceIn(DspDefaults.MIN_PREAMP_DB, DspDefaults.MAX_PREAMP_DB)
        _uiState.update {
            it.copy(
                linkedStereo = preset.linkedStereo,
                selectedChannel = if (preset.linkedStereo) PeqChannel.LINKED else PeqChannel.LEFT,
                preampDb = safePreamp,
                leftBands = safeLeft,
                rightBands = safeRight,
                mixer = safeMixer,
                selectedBandIdx = 0,
                pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                hasUnsavedChanges = !alsoSaveToNvs || !it.usbInfo.connected,
                statusBanner = "Loaded '${preset.name}'."
            )
        }
        if (_uiState.value.usbInfo.connected) {
            pushCurrentStateToHardware(commitToNvs = alsoSaveToNvs)
        }
        appendLog("Applied local preset '${preset.name}'.")
    }

    fun renameLocalPreset(id: String, newName: String) {
        val clean = newName.trim()
        if (clean.isEmpty()) return
        val updated = _uiState.value.localPresets.map { p ->
            if (p.id == id) p.copy(name = clean, updatedAtEpochMs = System.currentTimeMillis()) else p
        }
        _uiState.update { it.copy(localPresets = updated) }
        viewModelScope.launch { presetRepo.saveAll(updated) }
    }

    fun deleteLocalPreset(id: String) {
        val updated = _uiState.value.localPresets.filterNot { it.id == id }
        _uiState.update { it.copy(localPresets = updated) }
        viewModelScope.launch { presetRepo.saveAll(updated) }
    }

    // Equalizer APO / AutoEQ .txt & JSON Import / Export
    fun importProfileText(rawText: String, fileName: String = "imported") {
        val state = _uiState.value
        when (val outcome = PresetImportExportUseCase.parseProfileText(rawText, state.preampDb, state.sampleRateHz)) {
            is ProfileImportOutcome.Error -> {
                _uiState.update { it.copy(statusBanner = outcome.message) }
            }
            is ProfileImportOutcome.JsonSnapshot -> {
                cancelPendingBandAndPreampThrottles()
                mixerThrottleJob?.cancel()
                mixerThrottleJob = null
                val snap = outcome.snapshot
                _uiState.update {
                    it.copy(
                        linkedStereo = snap.linkedStereo,
                        selectedChannel = if (snap.linkedStereo) PeqChannel.LINKED else PeqChannel.LEFT,
                        preampDb = snap.preampDb,
                        leftBands = snap.leftBands,
                        rightBands = if (snap.linkedStereo) snap.leftBands else snap.rightBands,
                        mixer = snap.mixer,
                        selectedBandIdx = 0,
                        pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                        hasUnsavedChanges = true,
                        statusBanner = "Imported JSON snapshot ($fileName)."
                    )
                }
                if (_uiState.value.usbInfo.connected) pushCurrentStateToHardware(commitToNvs = false)
                appendLog("Imported JSON snapshot from $fileName.")
            }
            is ProfileImportOutcome.ApoBands -> {
                applyImportedApoBands(
                    bands = outcome.bands,
                    preampDb = outcome.preampDb,
                    banner = "Imported ${outcome.bands.size} APO bands ($fileName).",
                    markUnsaved = true
                )
                appendLog("Imported ${outcome.bands.size} Equalizer APO filters (preamp ${outcome.preampDb} dB).")
            }
        }
    }

    fun importAutoEqQuick(rawText: String, slotName: String?, applyAutoPreamp: Boolean) {
        when (val outcome = PresetImportExportUseCase.parseAutoEqQuick(rawText, _uiState.value.sampleRateHz, applyAutoPreamp)) {
            is ProfileImportOutcome.Error -> {
                _uiState.update { it.copy(statusBanner = outcome.message) }
            }
            is ProfileImportOutcome.ApoBands -> {
                applyImportedApoBands(
                    bands = outcome.bands,
                    preampDb = outcome.preampDb,
                    banner = "AutoEQ Quick-Import: ${outcome.bands.size} bands (Preamp ${String.format(Locale.US, "%.1f", outcome.preampDb)} dB).",
                    markUnsaved = true
                )
                val trimmedSlot = slotName?.trim().orEmpty()
                if (trimmedSlot.isNotEmpty()) {
                    renameActiveSlot(trimmedSlot)
                }
                val slotSuffix = if (trimmedSlot.isNotEmpty()) ", slot '$trimmedSlot'" else ""
                appendLog("AutoEQ Quick-Import: ${outcome.bands.size} bands (preamp ${outcome.preampDb} dB$slotSuffix).")
            }
            is ProfileImportOutcome.JsonSnapshot -> Unit
        }
    }

    private fun applyImportedApoBands(
        bands: List<PeqBand>,
        preampDb: Float,
        banner: String,
        markUnsaved: Boolean
    ) {
        cancelPendingBandAndPreampThrottles()
        val ch = _uiState.value.selectedChannel
        _uiState.update {
            val nextLeft = if (ch == PeqChannel.RIGHT && !it.linkedStereo) it.leftBands else bands
            val nextRight = if (it.linkedStereo || ch == PeqChannel.RIGHT) bands else it.rightBands
            it.copy(
                preampDb = preampDb,
                leftBands = nextLeft,
                rightBands = nextRight,
                selectedBandIdx = 0,
                hasUnsavedChanges = markUnsaved || it.hasUnsavedChanges,
                pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                statusBanner = banner
            )
        }
        if (_uiState.value.usbInfo.connected) {
            transport.sendPacket(PeqPacketCodec.buildSetBandCount(bands.size, ch))
            bands.forEachIndexed { idx, b ->
                transport.sendPacket(PeqPacketCodec.buildSetBandLive(idx, ch, b))
            }
            transport.sendPacket(PeqPacketCodec.buildSetPreampLive(preampDb))
        }
    }

    fun exportCurrentApoText(): String = PresetImportExportUseCase.exportApoText(_uiState.value)

    fun exportCurrentJsonSnapshot(): String = PresetImportExportUseCase.exportJsonSnapshot(_uiState.value)

    fun debugProbe() {
        if (!BuildConfig.DEBUG_SUITE || !_uiState.value.usbInfo.connected) return
        debugProbeTimeoutJob?.cancel()
        debugProbeTimeoutJob = viewModelScope.launch {
            delay(350)
            if (_debugState.value.probe == null) {
                _debugState.update { it.copy(fwDebugSupported = false) }
            }
        }
        transport.sendPacket(PeqPacketCodec.buildDebugProbe())
    }

    fun debugSetTelemetry(enabled: Boolean, rateHz: Int = 4, resetCounters: Boolean = false) {
        if (!_uiState.value.usbInfo.connected) return
        transport.sendPacket(
            PeqPacketCodec.buildDebugTelemetry(
                mode = if (enabled) 1 else 0,
                rateHz = rateHz,
                resetCounters = resetCounters
            )
        )
    }

    fun debugSetLogStream(enabled: Boolean, flushNow: Boolean = false) {
        if (!_uiState.value.usbInfo.connected) return
        transport.sendPacket(PeqPacketCodec.buildDebugLogCtrl(enabled, 0, flushNow))
    }

    fun debugSetTone(mode: Int, negDb: Int, freqHz: Int, sweepSec: Int) {
        val safeMode = mode.coerceIn(0, 2)
        val safeNegDb = negDb.coerceIn(3, 60)
        val safeFreq = freqHz.coerceIn(20, 20000)
        val safeSweep = sweepSec.coerceIn(1, 30)
        val probe = _debugState.value.probe
        val useFw = _uiState.value.usbInfo.connected &&
            _debugState.value.fwDebugSupported &&
            ((probe?.capMask ?: 0) and PeqPacketCodec.DEBUG_CAP_TONE_GEN) != 0

        fallbackTonePlayer.stop()
        if (useFw) {
            transport.sendPacket(PeqPacketCodec.buildDebugTone(safeMode, safeNegDb, safeFreq, safeSweep))
            _debugState.update { it.copy(toneMode = safeMode, toneSource = "firmware") }
        } else {
            if (safeMode > 0) {
                fallbackTonePlayer.start(safeMode, safeNegDb, safeFreq, safeSweep)
            }
            _debugState.update { it.copy(toneMode = safeMode, toneSource = "client") }
        }
    }

    fun debugRebootBootloader() {
        fallbackTonePlayer.stop()
        if (!_uiState.value.usbInfo.connected) return
        transport.sendPacket(PeqPacketCodec.buildDebugBootloader())
        appendLog("Sent Reboot-to-Download-Mode (0x74) command.")
    }

    fun clearDebugLogs() {
        _debugState.update { it.copy(fwLogs = "") }
    }

    fun clearHidTrace() {
        _debugState.update { it.copy(hidTrace = emptyList()) }
    }

    fun buildDebugReportJson(): String {
        val st = _uiState.value
        val dbg = _debugState.value
        val p = dbg.probe
        val t = dbg.telemetry
        return buildString {
            append("{\n")
            append("  \"client\": \"ASCENDANCE Android Debug Suite\",\n")
            append("  \"connected\": ${st.usbInfo.connected},\n")
            append("  \"sampleRateHz\": ${st.sampleRateHz},\n")
            append("  \"activeSlot\": ${st.activePresetSlot},\n")
            append("  \"fwDebugSupported\": ${dbg.fwDebugSupported},\n")
            if (p != null) {
                append("  \"probe\": {\"proto\": \"${p.protoMajor}.${p.protoMinor}\", \"sha\": \"${p.fwGitSha}\", \"ver\": \"${p.fwVersion}\", \"bootCount\": ${p.bootCount}, \"resetReason\": ${p.resetReason}, \"crash\": ${p.crashDetected}, \"uptimeSec\": ${p.uptimeSec}},\n")
            }
            if (t != null) {
                append("  \"telemetry\": {\"cpuPct\": ${t.cpuLoadPct}, \"avgUs\": ${t.avgBlockUs}, \"peakUs\": ${t.peakBlockUs}, \"budgetUs\": ${t.budgetUs}, \"underruns\": ${t.underrunCount}, \"clips\": ${t.clipCount}, \"limiter\": ${t.limiterCount}, \"freeHeap\": ${t.freeHeapBytes}, \"hwmC1\": ${t.core1StackHwm}, \"hwmC0\": ${t.core0StackHwm}},\n")
            }
            val safeLogs = dbg.fwLogs.replace("\\", "\\\\").replace("\"", "\\\"").replace("\n", "\\n")
            append("  \"fwLogs\": \"$safeLogs\"\n")
            append("}\n")
        }
    }

    private fun appendLog(line: String) {
        val stamped = "[${timeFmt.format(Date())}] $line"
        _uiState.update { state ->
            state.copy(logs = (state.logs + stamped).takeLast(80))
        }
    }

    override fun onCleared() {
        super.onCleared()
        fallbackTonePlayer.stop()
        transport.release()
    }
}
