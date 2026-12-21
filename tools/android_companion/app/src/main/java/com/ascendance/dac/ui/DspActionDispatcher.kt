package com.ascendance.dac.ui

import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.DspProConfig
import com.ascendance.dac.model.DynamicsConfig
import com.ascendance.dac.model.FilterType
import com.ascendance.dac.model.HarmonicsConfig
import com.ascendance.dac.model.MixerConfig
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.model.PeqChannel
import com.ascendance.dac.usb.AscendanceUsbTransport
import com.ascendance.dac.usb.PeqPacketCodec
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

internal data class TuningHistorySnapshot(
    val linkedStereo: Boolean,
    val selectedChannel: PeqChannel,
    val preampDb: Float,
    val leftBands: List<PeqBand>,
    val rightBands: List<PeqBand>,
    val mixer: MixerConfig,
    val dynamics: DynamicsConfig,
    val harmonics: HarmonicsConfig,
    val dspPro: DspProConfig
)

internal class DspActionDispatcher(
    private val scope: CoroutineScope,
    private val transport: AscendanceUsbTransport,
    private val uiState: MutableStateFlow<DacUiState>,
    private val appendLog: (String) -> Unit,
    private val isSuppressingOfflineTracking: () -> Boolean,
    private val sendStatePackets: (DacUiState) -> Unit,
    private val syncFromHardware: () -> Unit
) {
    private val bandThrottleJobs = HashMap<Pair<PeqChannel, Int>, Job>()
    private var preampThrottleJob: Job? = null
    private var mixerThrottleJob: Job? = null
    private var harmonicsThrottleJob: Job? = null
    private var dspProThrottleJob: Job? = null

    private val undoStack = ArrayDeque<TuningHistorySnapshot>()
    private val redoStack = ArrayDeque<TuningHistorySnapshot>()
    private var savedSnapshot: TuningHistorySnapshot = captureSnapshot(uiState.value)
    private var lastCoalesceKey: String = ""
    private var lastCoalesceMs: Long = 0L

    companion object {
        const val MAX_UNDO_STEPS = 30
    }

    private fun captureSnapshot(s: DacUiState): TuningHistorySnapshot = TuningHistorySnapshot(
        linkedStereo = s.linkedStereo,
        selectedChannel = s.selectedChannel,
        preampDb = s.preampDb,
        leftBands = s.leftBands,
        rightBands = s.rightBands,
        mixer = s.mixer,
        dynamics = s.dynamics,
        harmonics = s.harmonics,
        dspPro = s.dspPro
    )

    fun recordBeforeMutation(coalesceKey: String = "") {
        val now = System.currentTimeMillis()
        val shouldCoalesce = coalesceKey.isNotEmpty() &&
            lastCoalesceKey == coalesceKey &&
            (now - lastCoalesceMs) < 450L &&
            undoStack.isNotEmpty()
        if (!shouldCoalesce) {
            undoStack.addLast(captureSnapshot(uiState.value))
            while (undoStack.size > MAX_UNDO_STEPS) undoStack.removeFirst()
        }
        lastCoalesceKey = coalesceKey
        lastCoalesceMs = now
        redoStack.clear()
        syncHistoryFlags()
    }

    fun markClean(clearStacks: Boolean = false) {
        savedSnapshot = captureSnapshot(uiState.value)
        if (clearStacks) {
            undoStack.clear()
            redoStack.clear()
            lastCoalesceKey = ""
            lastCoalesceMs = 0L
        }
        uiState.update {
            it.copy(
                hasUnsavedChanges = false,
                canUndo = undoStack.isNotEmpty(),
                canRedo = redoStack.isNotEmpty()
            )
        }
    }

    private fun syncHistoryFlags() {
        uiState.update {
            it.copy(canUndo = undoStack.isNotEmpty(), canRedo = redoStack.isNotEmpty())
        }
    }

    fun undo() {
        if (undoStack.isEmpty()) return
        val target = undoStack.removeLast()
        redoStack.addLast(captureSnapshot(uiState.value))
        while (redoStack.size > MAX_UNDO_STEPS) redoStack.removeFirst()
        lastCoalesceKey = ""
        applyHistorySnapshot(target, "Undo last tuning change.")
    }

    fun redo() {
        if (redoStack.isEmpty()) return
        val target = redoStack.removeLast()
        undoStack.addLast(captureSnapshot(uiState.value))
        while (undoStack.size > MAX_UNDO_STEPS) undoStack.removeFirst()
        lastCoalesceKey = ""
        applyHistorySnapshot(target, "Redo tuning change.")
    }

    fun revertUnsaved() {
        if (uiState.value.usbInfo.connected) {
            syncFromHardware()
            appendLog("Reverted unsaved changes from DAC.")
        } else {
            applyHistorySnapshot(savedSnapshot, "Reverted unsaved changes.")
            markClean(clearStacks = true)
        }
    }

    private fun applyHistorySnapshot(snap: TuningHistorySnapshot, logMsg: String) {
        cancelAllLiveThrottles()
        uiState.update { cur ->
            val active = if (snap.selectedChannel == PeqChannel.RIGHT && !snap.linkedStereo) {
                snap.rightBands
            } else {
                snap.leftBands
            }
            cur.copy(
                linkedStereo = snap.linkedStereo,
                selectedChannel = snap.selectedChannel,
                preampDb = snap.preampDb,
                leftBands = snap.leftBands,
                rightBands = snap.rightBands,
                selectedBandIdx = cur.selectedBandIdx.coerceIn(0, maxOf(0, active.lastIndex)),
                mixer = snap.mixer,
                dynamics = snap.dynamics,
                harmonics = snap.harmonics,
                dspPro = snap.dspPro,
                hasUnsavedChanges = true,
                canUndo = undoStack.isNotEmpty(),
                canRedo = redoStack.isNotEmpty()
            )
        }
        if (uiState.value.usbInfo.connected) {
            sendStatePackets(uiState.value)
        }
        appendLog(logMsg)
    }

    fun cancelPendingBandAndPreampThrottles() {
        bandThrottleJobs.values.forEach { it.cancel() }
        bandThrottleJobs.clear()
        preampThrottleJob?.cancel()
        preampThrottleJob = null
    }

    fun cancelAllLiveThrottles() {
        cancelPendingBandAndPreampThrottles()
        mixerThrottleJob?.cancel()
        mixerThrottleJob = null
        harmonicsThrottleJob?.cancel()
        harmonicsThrottleJob = null
        dspProThrottleJob?.cancel()
        dspProThrottleJob = null
    }

    fun selectBand(idx: Int) {
        val count = uiState.value.activeBands.size
        if (count == 0) return
        uiState.update { it.copy(selectedBandIdx = idx.coerceIn(0, count - 1)) }
    }

    fun selectEditorChannel(ch: PeqChannel) {
        cancelPendingBandAndPreampThrottles()
        val prev = uiState.value
        when (ch) {
            PeqChannel.LINKED -> {
                uiState.update {
                    it.copy(
                        linkedStereo = true,
                        selectedChannel = PeqChannel.LINKED,
                        rightBands = it.leftBands,
                        selectedBandIdx = it.selectedBandIdx.coerceIn(0, it.leftBands.lastIndex)
                    )
                }
                if (prev.usbInfo.connected) {
                    transport.sendPacket(PeqPacketCodec.buildSetDualMono(true))
                    uiState.value.leftBands.forEachIndexed { idx, band ->
                        transport.sendPacket(PeqPacketCodec.buildSetBandLive(idx, PeqChannel.LINKED, band))
                    }
                }
                appendLog("Switched to Stereo Linked PEQ (L mirrored to R).")
            }
            PeqChannel.LEFT, PeqChannel.RIGHT -> {
                val wasLinked = prev.linkedStereo
                uiState.update {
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
        val next = !uiState.value.abBypass
        uiState.update { it.copy(abBypass = next) }
        transport.sendPacket(PeqPacketCodec.buildSetAbBypass(next))
        appendLog(if (next) "A/B Compare: EQ BYPASSED (Preamp-normalized)" else "A/B Compare: EQ ACTIVE")
    }

    fun updatePreamp(gainDb: Float) {
        val safeGain = if (gainDb.isFinite()) gainDb else 0.0f
        val clamped = safeGain.coerceIn(DspDefaults.MIN_PREAMP_DB, DspDefaults.MAX_PREAMP_DB)
        recordBeforeMutation("preamp")
        uiState.update {
            it.copy(
                preampDb = clamped,
                pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                hasUnsavedChanges = true
            )
        }
        preampThrottleJob?.cancel()
        preampThrottleJob = scope.launch {
            delay(16)
            transport.sendPacket(PeqPacketCodec.buildSetPreampLive(clamped))
        }
    }

    fun updateBand(index: Int, updated: PeqBand, throttleMs: Long = 16L) {
        val clamped = updated.clamped()
        val state = uiState.value
        val ch = state.selectedChannel
        val targetList = state.activeBands
        if (index !in targetList.indices) return
        recordBeforeMutation("band_$index")
        val nextList = targetList.toMutableList().apply { this[index] = clamped }
        uiState.update { cur ->
            val draftFlag = if (!cur.usbInfo.connected && !isSuppressingOfflineTracking()) true else cur.pendingOfflineDraft
            when {
                cur.linkedStereo -> cur.copy(leftBands = nextList, rightBands = nextList, pendingOfflineDraft = draftFlag, hasUnsavedChanges = true)
                ch == PeqChannel.RIGHT -> cur.copy(rightBands = nextList, pendingOfflineDraft = draftFlag, hasUnsavedChanges = true)
                else -> cur.copy(leftBands = nextList, pendingOfflineDraft = draftFlag, hasUnsavedChanges = true)
            }
        }
        val key = ch to index
        bandThrottleJobs[key]?.cancel()
        bandThrottleJobs[key] = scope.launch {
            if (throttleMs > 0) delay(throttleMs)
            transport.sendPacket(PeqPacketCodec.buildSetBandLive(index, ch, clamped))
        }
    }

    fun sendLiveBandOverride(index: Int, effectiveBand: PeqBand) {
        val ch = uiState.value.selectedChannel
        transport.sendPacket(PeqPacketCodec.buildSetBandLive(index, ch, effectiveBand))
    }

    fun switchToGeq() {
        recordBeforeMutation()
        cancelPendingBandAndPreampThrottles()
        val geq = DspDefaults.createGeqBands()
        val ch = uiState.value.selectedChannel
        uiState.update {
            when {
                it.linkedStereo -> it.copy(leftBands = geq, rightBands = geq, selectedBandIdx = 0, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
                ch == PeqChannel.RIGHT -> it.copy(rightBands = geq, selectedBandIdx = 0, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
                else -> it.copy(leftBands = geq, selectedBandIdx = 0, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
            }
        }
        if (uiState.value.usbInfo.connected) {
            transport.sendPacket(PeqPacketCodec.buildSetBandCount(geq.size, ch))
            geq.forEachIndexed { idx, b -> transport.sendPacket(PeqPacketCodec.buildSetBandLive(idx, ch, b)) }
        }
        appendLog("Switched to 10-Band Graphic EQ (31 Hz–16 kHz, Q=1.41).")
    }

    fun addBand(freqHz: Int? = null, gainDb: Float = 0.0f) {
        val state = uiState.value
        val cur = state.activeBands
        if (cur.size >= DspDefaults.MAX_BANDS) return
        recordBeforeMutation()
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
        uiState.update {
            when {
                it.linkedStereo -> it.copy(leftBands = newList, rightBands = newList, selectedBandIdx = newList.lastIndex, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
                ch == PeqChannel.RIGHT -> it.copy(rightBands = newList, selectedBandIdx = newList.lastIndex, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
                else -> it.copy(leftBands = newList, selectedBandIdx = newList.lastIndex, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
            }
        }
        transport.sendPacket(PeqPacketCodec.buildSetBandCount(newList.size, ch))
        transport.sendPacket(PeqPacketCodec.buildSetBandLive(newList.lastIndex, ch, newBand))
        appendLog("Added Band ${newList.size} @ ${newFreq}Hz")
    }

    fun removeBand(idx: Int) {
        val state = uiState.value
        val cur = state.activeBands
        if (cur.size <= DspDefaults.MIN_BANDS || idx !in cur.indices) return
        recordBeforeMutation()
        cancelPendingBandAndPreampThrottles()
        val newList = cur.toMutableList().apply { removeAt(idx) }
        val ch = state.selectedChannel
        uiState.update {
            val nextSel = it.selectedBandIdx.coerceIn(0, newList.lastIndex)
            when {
                it.linkedStereo -> it.copy(leftBands = newList, rightBands = newList, selectedBandIdx = nextSel, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
                ch == PeqChannel.RIGHT -> it.copy(rightBands = newList, selectedBandIdx = nextSel, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
                else -> it.copy(leftBands = newList, selectedBandIdx = nextSel, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
            }
        }
        transport.sendPacket(PeqPacketCodec.buildSetBandCount(newList.size, ch))
        newList.forEachIndexed { bIdx, b -> transport.sendPacket(PeqPacketCodec.buildSetBandLive(bIdx, ch, b)) }
        appendLog("Removed band ${idx + 1} (${newList.size} bands active).")
    }

    fun updateMixer(config: MixerConfig) {
        val safe = config.sanitized()
        recordBeforeMutation("mixer")
        uiState.update {
            it.copy(mixer = safe, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
        }
        mixerThrottleJob?.cancel()
        mixerThrottleJob = scope.launch {
            delay(16)
            transport.sendPacket(PeqPacketCodec.buildSetMixer(safe))
        }
    }

    fun updateDynamics(config: DynamicsConfig) {
        recordBeforeMutation("dynamics")
        uiState.update {
            it.copy(
                dynamics = config,
                dspPro = it.dspPro.copy(autoPreampEnabled = config.autoPreampEnabled),
                pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                hasUnsavedChanges = true
            )
        }
        if (uiState.value.usbInfo.connected) {
            transport.sendPacket(PeqPacketCodec.buildSetDynamics(config))
        }
    }

    fun updateHarmonics(config: HarmonicsConfig) {
        val safe = config.clamped()
        recordBeforeMutation("harmonics")
        uiState.update {
            it.copy(harmonics = safe, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
        }
        harmonicsThrottleJob?.cancel()
        harmonicsThrottleJob = scope.launch {
            delay(16)
            if (uiState.value.usbInfo.connected) {
                transport.sendPacket(PeqPacketCodec.buildSetHarmonics(safe))
            }
        }
    }

    fun updateDspPro(config: DspProConfig, includeTone: Boolean = false) {
        val safe = config.clamped()
        recordBeforeMutation("dspPro")
        uiState.update {
            it.copy(
                dspPro = safe,
                dynamics = it.dynamics.copy(autoPreampEnabled = safe.autoPreampEnabled),
                pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                hasUnsavedChanges = true
            )
        }
        dspProThrottleJob?.cancel()
        dspProThrottleJob = scope.launch {
            delay(16)
            if (uiState.value.usbInfo.connected) {
                transport.sendPacket(PeqPacketCodec.buildSetDspPro(safe, includeTone = includeTone))
            }
        }
    }

    fun updateToneControl(bassDb: Float, trebleDb: Float) {
        val next = uiState.value.dspPro.copy(
            toneBassDb = bassDb.coerceIn(DspDefaults.MIN_TONE_DB, DspDefaults.MAX_TONE_DB),
            toneTrebleDb = trebleDb.coerceIn(DspDefaults.MIN_TONE_DB, DspDefaults.MAX_TONE_DB)
        ).clamped()
        updateDspPro(next, includeTone = true)
    }

    fun updatePowerConfig(autoMuteSec: Int, oledDimSec: Int) {
        val safeMute = autoMuteSec.coerceIn(0, 3600)
        val safeDim = oledDimSec.coerceIn(0, 3600)
        uiState.update {
            it.copy(dynamics = it.dynamics.copy(autoMuteSec = safeMute, oledDimSec = safeDim), hasUnsavedChanges = true)
        }
        if (uiState.value.usbInfo.connected) {
            transport.sendPacket(PeqPacketCodec.buildSetPowerConfig(safeMute, safeDim))
        }
        appendLog("Updated Power Cfg: Auto-Mute=${safeMute}s, OLED Dim=${safeDim}s.")
    }

    fun uploadFirFile(bytes: ByteArray, fileName: String) {
        val state = uiState.value
        val ch = state.selectedChannel
        val parsed = PresetImportExportUseCase.parseFirImpulseBytes(bytes, fileName)
        if (parsed.isEmpty()) {
            uiState.update { it.copy(statusBanner = "No valid FIR taps found in $fileName.") }
            return
        }
        val maxCap = if (state.sampleRateHz > 48000) 128 else 256
        val taps = if (parsed.size > maxCap) parsed.copyOf(maxCap) else parsed
        uiState.update { cur ->
            val nextL = if (ch == PeqChannel.LINKED || ch == PeqChannel.LEFT) taps.size else cur.dynamics.firTapsL
            val nextR = if (ch == PeqChannel.LINKED || ch == PeqChannel.RIGHT) taps.size else cur.dynamics.firTapsR
            cur.copy(
                dynamics = cur.dynamics.copy(firEnabled = true, firTapsL = nextL, firTapsR = nextR, firMaxTaps = maxCap),
                statusBanner = "Uploaded ${taps.size}-tap FIR ($fileName) to ${ch.label}."
            )
        }
        if (state.usbInfo.connected) {
            PeqPacketCodec.buildUploadFirChunks(ch, taps, commitNvs = true).forEach { transport.sendPacket(it) }
        }
        appendLog("Uploaded ${taps.size}-tap FIR (${ch.label}) from $fileName.")
    }

    fun clearFirImpulse() {
        val state = uiState.value
        val ch = state.selectedChannel
        uiState.update { cur ->
            val nextL = if (ch == PeqChannel.LINKED || ch == PeqChannel.LEFT) 0 else cur.dynamics.firTapsL
            val nextR = if (ch == PeqChannel.LINKED || ch == PeqChannel.RIGHT) 0 else cur.dynamics.firTapsR
            cur.copy(
                dynamics = cur.dynamics.copy(firEnabled = (nextL > 0 || nextR > 0), firTapsL = nextL, firTapsR = nextR),
                statusBanner = "Cleared FIR taps on ${ch.label}."
            )
        }
        if (state.usbInfo.connected) {
            PeqPacketCodec.buildUploadFirChunks(ch, FloatArray(0), commitNvs = true).forEach { transport.sendPacket(it) }
        }
        appendLog("Cleared FIR taps on ${ch.label}.")
    }

    fun resetActiveChannelFlat() {
        recordBeforeMutation()
        cancelPendingBandAndPreampThrottles()
        val state = uiState.value
        val fresh = DspDefaults.createDefaultBands(state.activeBands.size)
        val ch = state.selectedChannel
        uiState.update {
            when {
                it.linkedStereo -> it.copy(leftBands = fresh, rightBands = fresh, preampDb = 0.0f, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
                ch == PeqChannel.RIGHT -> it.copy(rightBands = fresh, preampDb = 0.0f, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
                else -> it.copy(leftBands = fresh, preampDb = 0.0f, pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft, hasUnsavedChanges = true)
            }
        }
        fresh.forEachIndexed { idx, b -> transport.sendPacket(PeqPacketCodec.buildSetBandLive(idx, ch, b)) }
        transport.sendPacket(PeqPacketCodec.buildSetPreampLive(0.0f))
        appendLog("Reset ${ch.label} curve (${fresh.size} bands) to 0.0 dB flat.")
    }
}
