package com.ascendance.dac.ui

import com.ascendance.dac.data.LocalPresetRepository
import com.ascendance.dac.dsp.BackupCodec
import com.ascendance.dac.dsp.BackupSlotJson
import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.FilterType
import com.ascendance.dac.model.LocalPreset
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.model.PeqChannel
import com.ascendance.dac.usb.AscendanceUsbTransport
import com.ascendance.dac.usb.PeqPacketCodec
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import java.util.Locale
import java.util.UUID

internal class PresetLibraryController(
    private val scope: CoroutineScope,
    private val transport: AscendanceUsbTransport?,
    private val presetRepo: LocalPresetRepository?,
    private val uiState: MutableStateFlow<DacUiState>,
    private val appendLog: (String) -> Unit,
    private val cancelAllThrottles: () -> Unit,
    private val cancelBandPreampThrottles: () -> Unit,
    private val onRecordMutation: () -> Unit,
    private val onMarkClean: (Boolean) -> Unit,
    private val syncFromHardware: () -> Unit,
    private val sendFullSyncPackets: () -> Unit,
    private val pushCurrentStateToHardware: (Boolean) -> Unit,
    private val sendPacketOverride: ((ByteArray) -> Unit)? = null
) {

    private fun sendPacket(packet: ByteArray) {
        val override = sendPacketOverride
        if (override != null) {
            override(packet)
        } else {
            requireNotNull(transport) { "AscendanceUsbTransport is required when sendPacketOverride is null." }
                .sendPacket(packet)
        }
    }

    fun loadSavedPresets() {
        scope.launch {
            val saved = presetRepo?.loadAll() ?: emptyList()
            uiState.update { it.copy(localPresets = saved) }
        }
    }

    fun selectHardwarePreset(slot: Int) {
        cancelAllThrottles()
        val safeSlot = slot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1)
        uiState.update { it.copy(activePresetSlot = safeSlot, hasUnsavedChanges = false) }
        if (uiState.value.usbInfo.connected) {
            sendPacket(PeqPacketCodec.buildSelectProfile(safeSlot))
            scope.launch {
                delay(80)
                syncFromHardware()
            }
        } else {
            onMarkClean(true)
        }
        val slotLabel = DspDefaults.formatSlotLabel(safeSlot, uiState.value.slotNames.getOrNull(safeSlot))
        appendLog("Selected Slot ${safeSlot + 1} ($slotLabel).")
    }

    fun applyStarterCurve(curveKey: String) {
        onRecordMutation()
        cancelBandPreampThrottles()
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
        uiState.update {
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
        if (uiState.value.usbInfo.connected) {
            sendPacket(PeqPacketCodec.buildSetDualMono(true))
            sendPacket(PeqPacketCodec.buildSetBandCount(bands.size, PeqChannel.LINKED))
            sendPacket(PeqPacketCodec.buildSetPreampLive(preamp))
            bands.forEachIndexed { idx, b ->
                sendPacket(PeqPacketCodec.buildSetBandLive(idx, PeqChannel.LINKED, b))
            }
        }
        appendLog("Applied '$curveKey' template to Slot ${uiState.value.activePresetSlot + 1}.")
    }

    fun renameActiveSlot(newName: String) {
        val state = uiState.value
        val slot = state.activePresetSlot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1)
        val trimmed = PeqPacketCodec.truncateUtf8Bytes(newName, 16).ifEmpty { "Slot ${slot + 1}" }
        uiState.update { cur ->
            val updated = cur.slotNames.toMutableList()
            if (slot in updated.indices) updated[slot] = trimmed
            cur.copy(slotNames = updated, statusBanner = "Renamed Slot ${slot + 1} to '$trimmed'.")
        }
        if (state.usbInfo.connected) {
            sendPacket(PeqPacketCodec.buildRenameSlot(slot, trimmed))
        }
        appendLog("Renamed Slot ${slot + 1} to '$trimmed'.")
    }

    fun factoryResetActiveSlot() {
        cancelBandPreampThrottles()
        val state = uiState.value
        val slot = state.activePresetSlot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1)
        val defaultName = "Slot ${slot + 1}"
        val flatBands = DspDefaults.createDefaultBands(5)
        uiState.update { cur ->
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
            sendPacket(PeqPacketCodec.buildFactoryResetSlot(slot))
        }
        onMarkClean(true)
        appendLog("Factory reset Slot ${slot + 1} to Reference Flat.")
    }

    fun saveToHardwareNvs() {
        if (!uiState.value.usbInfo.connected) {
            uiState.update { it.copy(statusBanner = "Connect USB DAC first to save settings.") }
            return
        }
        sendPacket(PeqPacketCodec.buildSaveToPreset())
        onMarkClean(false)
        uiState.update {
            it.copy(
                pendingOfflineDraft = false,
                hasUnsavedChanges = false,
                statusBanner = "Saved Slot ${it.activePresetSlot + 1} & Dynamics to DAC!"
            )
        }
        appendLog("Saved active slot, Matrix & Dynamics to DAC.")
    }

    fun saveCurrentAsLocalPreset(name: String) {
        val state = uiState.value
        val newPreset = LocalPreset(
            id = UUID.randomUUID().toString(),
            name = name.trim().ifEmpty { "Headphone Profile" },
            updatedAtEpochMs = System.currentTimeMillis(),
            linkedStereo = state.linkedStereo,
            preampDb = state.preampDb,
            leftBands = state.leftBands,
            rightBands = state.rightBands,
            mixer = state.mixer,
            toneBassDb = state.dspPro.toneBassDb,
            toneTrebleDb = state.dspPro.toneTrebleDb
        )
        val updated = listOf(newPreset) + state.localPresets
        uiState.update { it.copy(localPresets = updated, statusBanner = "Saved '${newPreset.name}' to phone library.") }
        scope.launch { presetRepo?.saveAll(updated) }
        appendLog("Saved local preset '${newPreset.name}'.")
    }

    fun overwriteLocalPreset(id: String) {
        val state = uiState.value
        val target = state.localPresets.firstOrNull { it.id == id } ?: return
        val updated = state.localPresets.map { p ->
            if (p.id == id) {
                p.copy(
                    updatedAtEpochMs = System.currentTimeMillis(),
                    linkedStereo = state.linkedStereo,
                    preampDb = state.preampDb,
                    leftBands = state.leftBands,
                    rightBands = state.rightBands,
                    mixer = state.mixer,
                    toneBassDb = state.dspPro.toneBassDb,
                    toneTrebleDb = state.dspPro.toneTrebleDb
                )
            } else p
        }
        uiState.update { it.copy(localPresets = updated, statusBanner = "Overwrote '${target.name}' with current tuning.") }
        scope.launch { presetRepo?.saveAll(updated) }
        appendLog("Overwrote local preset '${target.name}'.")
    }

    private fun applyLocalPresetState(preset: LocalPreset, alsoSaveToNvs: Boolean) {
        onRecordMutation()
        cancelAllThrottles()
        val safeMixer = preset.mixer.sanitized()
        val safeLeft = preset.leftBands.map { it.clamped() }.ifEmpty { DspDefaults.createDefaultBands(5) }
        val safeRight = if (preset.linkedStereo) safeLeft else preset.rightBands.map { it.clamped() }.ifEmpty { DspDefaults.createDefaultBands(5) }
        val safePreamp = (if (preset.preampDb.isFinite()) preset.preampDb else 0.0f)
            .coerceIn(DspDefaults.MIN_PREAMP_DB, DspDefaults.MAX_PREAMP_DB)
        uiState.update {
            it.copy(
                linkedStereo = preset.linkedStereo,
                selectedChannel = if (preset.linkedStereo) PeqChannel.LINKED else PeqChannel.LEFT,
                preampDb = safePreamp,
                leftBands = safeLeft,
                rightBands = safeRight,
                mixer = safeMixer,
                dspPro = it.dspPro.copy(toneBassDb = preset.toneBassDb, toneTrebleDb = preset.toneTrebleDb).clamped(),
                selectedBandIdx = 0,
                pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                hasUnsavedChanges = !alsoSaveToNvs || !it.usbInfo.connected,
                statusBanner = "Loaded '${preset.name}'."
            )
        }
    }

    fun applyLocalPreset(preset: LocalPreset, alsoSaveToNvs: Boolean = false) {
        applyLocalPresetState(preset, alsoSaveToNvs)
        if (uiState.value.usbInfo.connected) {
            pushCurrentStateToHardware(alsoSaveToNvs)
        }
        appendLog("Applied local preset '${preset.name}'.")
    }

    fun pushLocalPresetToSlot(preset: LocalPreset, targetSlot: Int) {
        val slot = targetSlot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1)
        if (!uiState.value.usbInfo.connected) {
            uiState.update { it.copy(statusBanner = "Connect USB DAC first to push to Slot ${slot + 1}.") }
            return
        }
        scope.launch {
            pushLocalPresetToSlotSuspend(preset, slot)
        }
    }

    internal suspend fun pushLocalPresetToSlotSuspend(preset: LocalPreset, slot: Int) {
        val safeSlot = slot.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1)
        if (!uiState.value.usbInfo.connected) {
            uiState.update { it.copy(statusBanner = "Connect USB DAC first to push to Slot ${safeSlot + 1}.") }
            return
        }
        uiState.update { it.copy(backupBusy = true, activePresetSlot = safeSlot) }
        try {
            sendPacket(PeqPacketCodec.buildSelectProfile(safeSlot))
            delay(70)
            applyLocalPresetState(preset, alsoSaveToNvs = false)
            HidSyncController.sendStatePacketsTo(::sendPacket, uiState.value)
            renameActiveSlot(preset.name)
            delay(40)
            sendPacket(PeqPacketCodec.buildSaveToPreset())
            onMarkClean(true)
            uiState.update {
                it.copy(
                    pendingOfflineDraft = false,
                    hasUnsavedChanges = false,
                    statusBanner = "Pushed '${preset.name}' to Slot ${safeSlot + 1} & saved."
                )
            }
            appendLog("Applied local preset '${preset.name}' and saved to Slot ${safeSlot + 1}.")
        } finally {
            uiState.update { it.copy(backupBusy = false) }
        }
    }

    fun renameLocalPreset(id: String, newName: String) {
        val clean = newName.trim()
        if (clean.isEmpty()) return
        val updated = uiState.value.localPresets.map { p ->
            if (p.id == id) p.copy(name = clean, updatedAtEpochMs = System.currentTimeMillis()) else p
        }
        uiState.update { it.copy(localPresets = updated) }
        scope.launch { presetRepo?.saveAll(updated) }
    }

    fun deleteLocalPreset(id: String) {
        val updated = uiState.value.localPresets.filterNot { it.id == id }
        uiState.update { it.copy(localPresets = updated) }
        scope.launch { presetRepo?.saveAll(updated) }
    }

    suspend fun captureFullBackupJson(): String {
        uiState.update { it.copy(backupBusy = true) }
        try {
            val slots = ArrayList<BackupSlotJson>()
            val origSlot = uiState.value.activePresetSlot
            if (uiState.value.usbInfo.connected) {
                for (s in 0 until DspDefaults.USER_SLOT_COUNT) {
                    sendPacket(PeqPacketCodec.buildSelectProfile(s))
                    delay(40)
                    sendFullSyncPackets()
                    delay(160)
                    val cur = uiState.value
                    slots.add(
                        BackupSlotJson(
                            slotIdx = s,
                            name = cur.slotNames.getOrElse(s) { "Slot ${s + 1}" },
                            linkedStereo = cur.linkedStereo,
                            preampDb = cur.preampDb,
                            leftBands = cur.leftBands,
                            rightBands = cur.rightBands
                        )
                    )
                }
                sendPacket(PeqPacketCodec.buildSelectProfile(origSlot))
                delay(40)
                sendFullSyncPackets()
            } else {
                val cur = uiState.value
                slots.add(
                    BackupSlotJson(
                        slotIdx = cur.activePresetSlot,
                        name = cur.slotNames.getOrElse(cur.activePresetSlot) { "Slot ${cur.activePresetSlot + 1}" },
                        linkedStereo = cur.linkedStereo,
                        preampDb = cur.preampDb,
                        leftBands = cur.leftBands,
                        rightBands = cur.rightBands
                    )
                )
            }
            val cur = uiState.value
            appendLog("Exported ${slots.size}-slot ASCENDANCE JSON backup.")
            return BackupCodec.encodeFullBackup(
                activeSlotIdx = origSlot,
                slots = slots,
                mixer = cur.mixer,
                dynamics = cur.dynamics,
                harmonics = cur.harmonics,
                dspPro = cur.dspPro
            )
        } finally {
            uiState.update { it.copy(backupBusy = false) }
        }
    }

    fun restoreFullBackupJson(rawText: String, fileName: String = "backup.json") {
        scope.launch {
            restoreFullBackupSuspend(rawText, fileName)
        }
    }

    internal suspend fun restoreFullBackupSuspend(rawText: String, fileName: String = "backup.json") {
        uiState.update { it.copy(backupBusy = true) }
        try {
            val parsed = BackupCodec.decodeFullBackup(rawText)
            val connected = uiState.value.usbInfo.connected
            for (slot in parsed.slots) {
                if (connected) {
                    sendPacket(PeqPacketCodec.buildSelectProfile(slot.slotIdx))
                    delay(50)
                    sendPacket(PeqPacketCodec.buildSetDualMono(slot.linkedStereo))
                    sendPacket(PeqPacketCodec.buildSetPreampLive(slot.preampDb))
                    if (slot.linkedStereo) {
                        sendPacket(PeqPacketCodec.buildSetBandCount(slot.leftBands.size, PeqChannel.LINKED))
                        slot.leftBands.forEachIndexed { i, b -> sendPacket(PeqPacketCodec.buildSetBandLive(i, PeqChannel.LINKED, b)) }
                    } else {
                        sendPacket(PeqPacketCodec.buildSetBandCount(slot.leftBands.size, PeqChannel.LEFT))
                        slot.leftBands.forEachIndexed { i, b -> sendPacket(PeqPacketCodec.buildSetBandLive(i, PeqChannel.LEFT, b)) }
                        sendPacket(PeqPacketCodec.buildSetBandCount(slot.rightBands.size, PeqChannel.RIGHT))
                        slot.rightBands.forEachIndexed { i, b -> sendPacket(PeqPacketCodec.buildSetBandLive(i, PeqChannel.RIGHT, b)) }
                    }
                    sendPacket(PeqPacketCodec.buildRenameSlot(slot.slotIdx, slot.name))
                    sendPacket(PeqPacketCodec.buildSaveToPreset())
                    delay(40)
                }
                uiState.update { cur ->
                    val nextNames = cur.slotNames.toMutableList()
                    if (slot.slotIdx in nextNames.indices) nextNames[slot.slotIdx] = slot.name
                    cur.copy(slotNames = nextNames)
                }
            }
            parsed.global.mixer?.let { m ->
                uiState.update { it.copy(mixer = m) }
                if (connected) sendPacket(PeqPacketCodec.buildSetMixer(m))
            }
            parsed.global.dynamics?.let { d ->
                val safeDyn = d.clamped()
                uiState.update { it.copy(dynamics = safeDyn) }
                if (connected) {
                    sendPacket(PeqPacketCodec.buildSetDynamics(safeDyn))
                    sendPacket(PeqPacketCodec.buildSetPowerConfig(safeDyn.autoMuteSec, safeDyn.oledDimSec))
                }
            }
            parsed.global.harmonics?.let { h ->
                uiState.update { it.copy(harmonics = h) }
                if (connected) sendPacket(PeqPacketCodec.buildSetHarmonics(h))
            }
            parsed.global.dspPro?.let { p ->
                uiState.update { it.copy(dspPro = p) }
                if (connected) sendPacket(PeqPacketCodec.buildSetDspPro(p, includeTone = true))
            }
            if (connected) {
                sendPacket(PeqPacketCodec.buildSelectProfile(parsed.activeSlotIdx))
                delay(60)
                sendPacket(PeqPacketCodec.buildSaveToPreset())
                delay(40)
                syncFromHardware()
                uiState.update { it.copy(pendingOfflineDraft = false, hasUnsavedChanges = false) }
            } else {
                val targetSlot = parsed.slots.firstOrNull { it.slotIdx == parsed.activeSlotIdx } ?: parsed.slots.first()
                uiState.update {
                    it.copy(
                        activePresetSlot = targetSlot.slotIdx,
                        linkedStereo = targetSlot.linkedStereo,
                        selectedChannel = if (targetSlot.linkedStereo) PeqChannel.LINKED else PeqChannel.LEFT,
                        preampDb = targetSlot.preampDb,
                        leftBands = targetSlot.leftBands,
                        rightBands = targetSlot.rightBands,
                        selectedBandIdx = 0
                    )
                }
            }
            onMarkClean(true)
            uiState.update { it.copy(statusBanner = "Restored ${parsed.slots.size}-slot backup ($fileName).") }
            appendLog("Restored ${parsed.slots.size}-slot backup from $fileName.")
        } catch (e: CancellationException) {
            throw e
        } catch (t: Throwable) {
            uiState.update { it.copy(statusBanner = "Backup restore error: ${t.message}") }
        } finally {
            uiState.update { it.copy(backupBusy = false) }
        }
    }

    fun importProfileText(rawText: String, fileName: String = "imported") {
        if (rawText.trim().startsWith("{") && rawText.contains("\"slots\"")) {
            restoreFullBackupJson(rawText, fileName)
            return
        }
        val state = uiState.value
        when (val outcome = PresetImportExportUseCase.parseProfileText(rawText, state.preampDb, state.sampleRateHz)) {
            is ProfileImportOutcome.Error -> uiState.update { it.copy(statusBanner = outcome.message) }
            is ProfileImportOutcome.JsonSnapshot -> {
                onRecordMutation()
                cancelAllThrottles()
                val snap = outcome.snapshot
                uiState.update {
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
                if (uiState.value.usbInfo.connected) pushCurrentStateToHardware(false)
                appendLog("Imported JSON snapshot from $fileName.")
            }
            is ProfileImportOutcome.ApoBands -> {
                applyImportedApoBands(outcome.bands, outcome.preampDb, "Imported ${outcome.bands.size} APO bands ($fileName).")
                appendLog("Imported ${outcome.bands.size} Equalizer APO filters (preamp ${outcome.preampDb} dB).")
            }
        }
    }

    fun importAutoEqQuick(rawText: String, slotName: String?, applyAutoPreamp: Boolean) {
        when (val outcome = PresetImportExportUseCase.parseAutoEqQuick(rawText, uiState.value.sampleRateHz, applyAutoPreamp)) {
            is ProfileImportOutcome.Error -> uiState.update { it.copy(statusBanner = outcome.message) }
            is ProfileImportOutcome.ApoBands -> {
                applyImportedApoBands(
                    outcome.bands,
                    outcome.preampDb,
                    "AutoEQ Quick-Import: ${outcome.bands.size} bands (Preamp ${String.format(Locale.US, "%.1f", outcome.preampDb)} dB)."
                )
                val trimmedSlot = slotName?.trim().orEmpty()
                if (trimmedSlot.isNotEmpty()) renameActiveSlot(trimmedSlot)
                val slotSuffix = if (trimmedSlot.isNotEmpty()) ", slot '$trimmedSlot'" else ""
                appendLog("AutoEQ Quick-Import: ${outcome.bands.size} bands (preamp ${outcome.preampDb} dB$slotSuffix).")
            }
            is ProfileImportOutcome.JsonSnapshot -> Unit
        }
    }

    private fun applyImportedApoBands(bands: List<PeqBand>, preampDb: Float, banner: String) {
        onRecordMutation()
        cancelBandPreampThrottles()
        val ch = uiState.value.selectedChannel
        uiState.update {
            val nextLeft = if (ch == PeqChannel.RIGHT && !it.linkedStereo) it.leftBands else bands
            val nextRight = if (it.linkedStereo || ch == PeqChannel.RIGHT) bands else it.rightBands
            it.copy(
                preampDb = preampDb,
                leftBands = nextLeft,
                rightBands = nextRight,
                selectedBandIdx = 0,
                hasUnsavedChanges = true,
                pendingOfflineDraft = !it.usbInfo.connected || it.pendingOfflineDraft,
                statusBanner = banner
            )
        }
        if (uiState.value.usbInfo.connected) {
            sendPacket(PeqPacketCodec.buildSetBandCount(bands.size, ch))
            bands.forEachIndexed { idx, b -> sendPacket(PeqPacketCodec.buildSetBandLive(idx, ch, b)) }
            sendPacket(PeqPacketCodec.buildSetPreampLive(preampDb))
        }
    }

    fun exportCurrentApoText(): String = PresetImportExportUseCase.exportApoText(uiState.value)

    fun exportCurrentJsonSnapshot(): String = PresetImportExportUseCase.exportJsonSnapshot(uiState.value)
}
