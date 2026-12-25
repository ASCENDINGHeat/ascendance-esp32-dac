package com.ascendance.dac.ui

import com.ascendance.dac.BuildConfig
import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.PeqChannel
import com.ascendance.dac.usb.AscendanceUsbTransport
import com.ascendance.dac.usb.HidIncomingMessage
import com.ascendance.dac.usb.PeqPacketCodec
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

internal class HidSyncController(
    private val scope: CoroutineScope,
    private val transport: AscendanceUsbTransport?,
    private val uiState: MutableStateFlow<DacUiState>,
    private val debugState: MutableStateFlow<DebugSuiteState>,
    private val appendLog: (String) -> Unit,
    private val cancelAllThrottles: () -> Unit,
    private val onMarkClean: (Boolean) -> Unit,
    private val onConnectedDebugProbe: () -> Unit,
    private val cancelDebugProbeTimeout: () -> Unit,
    private val sendPacketOverride: ((ByteArray) -> Unit)? = null
) {
    private val timeFmt = SimpleDateFormat("HH:mm:ss", Locale.US)
    private var syncJob: Job? = null
    private var pendingResync: Boolean = false
    var suppressOfflineDraftTracking: Boolean = false
        private set

    private fun sendPacket(packet: ByteArray) {
        val override = sendPacketOverride
        if (override != null) {
            override(packet)
        } else {
            requireNotNull(transport) { "AscendanceUsbTransport is required when sendPacketOverride is null." }
                .sendPacket(packet)
        }
    }

    fun startCollectors() {
        val t = transport ?: return
        scope.launch {
            t.connectionInfo.collect { info ->
                handleConnectionInfo(info)
            }
        }

        scope.launch {
            t.incomingMessages.collect { msg ->
                handleIncomingMessage(msg)
            }
        }

        if (BuildConfig.DEBUG_SUITE) {
            scope.launch {
                t.rawPacketTrace.collect { (dir, bytes) ->
                    if (bytes.size >= 3) {
                        val entry = DebugHidTraceEntry(
                            time = timeFmt.format(Date()),
                            dir = dir,
                            cmd = bytes[2].toInt() and 0xFF,
                            hex = PeqPacketCodec.formatHexPreview(bytes, 16)
                        )
                        debugState.update { st ->
                            st.copy(hidTrace = (st.hidTrace + entry).takeLast(120))
                        }
                    }
                }
            }
        }

        scope.launch {
            t.logs.collect { line -> appendLog(line) }
        }
    }

    internal fun handleConnectionInfo(info: com.ascendance.dac.usb.UsbConnectionInfo) {
        val wasConnected = uiState.value.usbInfo.connected
        uiState.update { state ->
            state.copy(
                usbInfo = info,
                offlineDemoMode = if (info.connected) false else state.offlineDemoMode
            )
        }
        if (!wasConnected && info.connected) {
            syncFromHardware()
            if (BuildConfig.DEBUG_SUITE) {
                onConnectedDebugProbe()
            }
        } else if (wasConnected && !info.connected) {
            syncJob?.cancel()
            syncJob = null
            pendingResync = false
            suppressOfflineDraftTracking = false
            cancelDebugProbeTimeout()
            debugState.update { it.copy(fwDebugSupported = false, probe = null, telemetry = null) }
        }
    }

    fun syncFromHardware() {
        if (!uiState.value.usbInfo.connected) return
        cancelAllThrottles()
        syncJob?.cancel()
        pendingResync = false
        suppressOfflineDraftTracking = true
        // Assign syncJob before start() so even Dispatchers.Unconfined sees syncJob === coroutineContext[Job].
        val job = scope.launch(start = CoroutineStart.LAZY) {
            try {
                uiState.update { it.copy(hasUnsavedChanges = false) }
                appendLog("Syncing EQ, Matrix & Dynamics from DAC...")
                sendFullSyncPackets()
                delay(150)
                onMarkClean(true)
            } finally {
                if (syncJob === coroutineContext[Job]) {
                    suppressOfflineDraftTracking = false
                    syncJob = null
                    if (pendingResync && uiState.value.usbInfo.connected && !uiState.value.backupBusy) {
                        pendingResync = false
                        syncFromHardware()
                    }
                }
            }
        }
        syncJob = job
        job.start()
    }

    fun sendFullSyncPackets() {
        for (b in 0 until DspDefaults.MAX_BANDS) {
            sendPacket(PeqPacketCodec.buildGetBand(b, PeqChannel.LEFT))
        }
        for (b in 0 until DspDefaults.MAX_BANDS) {
            sendPacket(PeqPacketCodec.buildGetBand(b, PeqChannel.RIGHT))
        }
        sendPacket(
            PeqPacketCodec.buildGetBand(PeqPacketCodec.BAND_IDX_CUSTOM_MATRIX_QUERY, PeqChannel.LINKED)
        )
        sendPacket(
            PeqPacketCodec.buildGetBand(PeqPacketCodec.BAND_IDX_EXT_STATE_QUERY, PeqChannel.LINKED)
        )
    }

    fun pushCurrentStateToHardware(commitToNvs: Boolean = false) {
        val state = uiState.value
        if (!state.usbInfo.connected) {
            uiState.update { it.copy(statusBanner = "Connect USB DAC first to preview curves.") }
            return
        }
        cancelAllThrottles()
        sendStatePackets(state)
        if (commitToNvs) {
            sendPacket(PeqPacketCodec.buildSaveToPreset())
            onMarkClean(false)
            uiState.update {
                it.copy(
                    pendingOfflineDraft = false,
                    hasUnsavedChanges = false,
                    statusBanner = "Applied profile & saved to DAC."
                )
            }
            appendLog("Applied active settings & saved to DAC.")
        } else {
            uiState.update {
                it.copy(
                    pendingOfflineDraft = false,
                    statusBanner = "Previewing draft curve live on DAC."
                )
            }
            appendLog("Previewing active settings live on DAC.")
        }
    }

    fun sendStatePackets(state: DacUiState) {
        sendStatePacketsTo(::sendPacket, state)
    }

    companion object {
        internal fun sendStatePacketsTo(sendPacket: (ByteArray) -> Unit, state: DacUiState) {
            sendPacket(PeqPacketCodec.buildSetDualMono(state.linkedStereo))
            sendPacket(PeqPacketCodec.buildSetPreampLive(state.preampDb))
            if (state.linkedStereo) {
                sendPacket(PeqPacketCodec.buildSetBandCount(state.leftBands.size, PeqChannel.LINKED))
                state.leftBands.forEachIndexed { idx, band ->
                    sendPacket(PeqPacketCodec.buildSetBandLive(idx, PeqChannel.LINKED, band))
                }
            } else {
                sendPacket(PeqPacketCodec.buildSetBandCount(state.leftBands.size, PeqChannel.LEFT))
                state.leftBands.forEachIndexed { idx, band ->
                    sendPacket(PeqPacketCodec.buildSetBandLive(idx, PeqChannel.LEFT, band))
                }
                sendPacket(PeqPacketCodec.buildSetBandCount(state.rightBands.size, PeqChannel.RIGHT))
                state.rightBands.forEachIndexed { idx, band ->
                    sendPacket(PeqPacketCodec.buildSetBandLive(idx, PeqChannel.RIGHT, band))
                }
            }
            sendPacket(PeqPacketCodec.buildSetMixer(state.mixer))
            sendPacket(PeqPacketCodec.buildSetDynamics(state.dynamics))
            sendPacket(PeqPacketCodec.buildSetHarmonics(state.harmonics))
            sendPacket(
                PeqPacketCodec.buildSetDspPro(state.dspPro, state.dynamics.oledView, includeTone = true)
            )
            sendPacket(
                PeqPacketCodec.buildSetPowerConfig(state.dynamics.autoMuteSec, state.dynamics.oledDimSec)
            )
            sendPacket(PeqPacketCodec.buildSetAbBypass(state.abBypass))
        }
    }

    internal fun handleIncomingMessage(msg: HidIncomingMessage) {
        when (msg) {
            is HidIncomingMessage.DebugProbeReport -> {
                cancelDebugProbeTimeout()
                debugState.update { it.copy(fwDebugSupported = true, probe = msg) }
            }
            is HidIncomingMessage.DebugTelemetryReport -> {
                debugState.update { st ->
                    st.copy(
                        fwDebugSupported = true,
                        telemetry = msg,
                        toneMode = if (msg.toneMode > 0) msg.toneMode else if (st.toneSource == "firmware") 0 else st.toneMode
                    )
                }
            }
            is HidIncomingMessage.DebugLogChunkReport -> {
                debugState.update { st ->
                    val combined = st.fwLogs + msg.text
                    st.copy(
                        fwDebugSupported = true,
                        fwLogs = if (combined.length > 12000) combined.takeLast(10000) else combined
                    )
                }
            }
            is HidIncomingMessage.ExtendedStateReport -> {
                val prevSlot = uiState.value.activePresetSlot
                val validSlotChange = uiState.value.usbInfo.connected &&
                    !uiState.value.backupBusy &&
                    msg.activeSlot in 0 until DspDefaults.USER_SLOT_COUNT &&
                    msg.activeSlot != prevSlot
                uiState.update { state -> HidStateReducer.reduce(state, msg) }
                if (validSlotChange) {
                    if (syncJob?.isActive == true) {
                        pendingResync = true
                    } else if (!suppressOfflineDraftTracking) {
                        syncFromHardware()
                    }
                }
            }
            else -> uiState.update { state -> HidStateReducer.reduce(state, msg) }
        }
    }
}
