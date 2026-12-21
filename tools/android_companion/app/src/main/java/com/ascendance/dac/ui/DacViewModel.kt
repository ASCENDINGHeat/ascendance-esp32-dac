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
import com.ascendance.dac.model.HarmonicsConfig
import com.ascendance.dac.model.LocalPreset
import com.ascendance.dac.model.MixerConfig
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.model.PeqChannel
import com.ascendance.dac.ui.theme.AppThemeMode
import com.ascendance.dac.usb.AscendanceUsbTransport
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
    val canUndo: Boolean = false,
    val canRedo: Boolean = false,
    val backupBusy: Boolean = false,
    val themeMode: AppThemeMode = AppThemeMode.DARK_STUDIO
) {
    val activeBands: List<PeqBand>
        get() = if (selectedChannel == PeqChannel.RIGHT && !linkedStereo) rightBands else leftBands
}

class DacViewModel(application: Application) : AndroidViewModel(application) {

    private val prefs = application.getSharedPreferences("ascendance_prefs", Context.MODE_PRIVATE)
    private val transport = AscendanceUsbTransport(application)
    private val presetRepo = LocalPresetRepository(application)
    private val timeFmt = SimpleDateFormat("HH:mm:ss", Locale.US)

    private val _uiState = MutableStateFlow(
        DacUiState(themeMode = AppThemeMode.fromKey(prefs.getString("theme_mode", null)))
    )
    val uiState: StateFlow<DacUiState> = _uiState.asStateFlow()

    private val _debugState = MutableStateFlow(DebugSuiteState())
    val debugState: StateFlow<DebugSuiteState> = _debugState.asStateFlow()
    private val fallbackTonePlayer = AndroidFallbackTonePlayer(viewModelScope)
    private var debugProbeTimeoutJob: Job? = null

    private lateinit var syncController: HidSyncController
    private lateinit var dspDispatcher: DspActionDispatcher
    private lateinit var presetController: PresetLibraryController

    init {
        syncController = HidSyncController(
            scope = viewModelScope,
            transport = transport,
            uiState = _uiState,
            debugState = _debugState,
            appendLog = ::appendLog,
            cancelAllThrottles = { dspDispatcher.cancelAllLiveThrottles() },
            onMarkClean = { clear -> dspDispatcher.markClean(clear) },
            onConnectedDebugProbe = ::debugProbe,
            cancelDebugProbeTimeout = { debugProbeTimeoutJob?.cancel() }
        )

        dspDispatcher = DspActionDispatcher(
            scope = viewModelScope,
            transport = transport,
            uiState = _uiState,
            appendLog = ::appendLog,
            isSuppressingOfflineTracking = { syncController.suppressOfflineDraftTracking },
            sendStatePackets = { st -> syncController.sendStatePackets(st) },
            syncFromHardware = { syncController.syncFromHardware() }
        )

        presetController = PresetLibraryController(
            scope = viewModelScope,
            transport = transport,
            presetRepo = presetRepo,
            uiState = _uiState,
            appendLog = ::appendLog,
            cancelAllThrottles = { dspDispatcher.cancelAllLiveThrottles() },
            cancelBandPreampThrottles = { dspDispatcher.cancelPendingBandAndPreampThrottles() },
            onRecordMutation = { dspDispatcher.recordBeforeMutation() },
            onMarkClean = { clear -> dspDispatcher.markClean(clear) },
            syncFromHardware = { syncController.syncFromHardware() },
            sendFullSyncPackets = { syncController.sendFullSyncPackets() },
            pushCurrentStateToHardware = { commit -> syncController.pushCurrentStateToHardware(commit) }
        )

        appendLog("ASCENDANCE Android Companion ready. Plug USB-C DAC or edit offline.")
        presetController.loadSavedPresets()
        syncController.startCollectors()
    }

    fun setThemeMode(mode: AppThemeMode) {
        prefs.edit().putString("theme_mode", mode.key).apply()
        _uiState.update { it.copy(themeMode = mode) }
    }

    fun handleNewIntent(intent: Intent?) = transport.handleNewIntent(intent)
    fun connectUsb() = transport.scanAndConnect()

    fun disconnectUsb() {
        dspDispatcher.cancelAllLiveThrottles()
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

    fun dismissBanner() = _uiState.update { it.copy(statusBanner = null) }
    fun syncFromHardware() = syncController.syncFromHardware()
    fun pushCurrentStateToHardware(commitToNvs: Boolean = false) = syncController.pushCurrentStateToHardware(commitToNvs)

    fun undo() = dspDispatcher.undo()
    fun redo() = dspDispatcher.redo()
    fun revertUnsaved() = dspDispatcher.revertUnsaved()

    fun selectBand(idx: Int) = dspDispatcher.selectBand(idx)
    fun togglePhase(show: Boolean) = _uiState.update { it.copy(showPhase = show) }
    fun toggleGroupDelay(show: Boolean) = _uiState.update { it.copy(showGroupDelay = show) }
    fun selectEditorChannel(ch: PeqChannel) = dspDispatcher.selectEditorChannel(ch)
    fun toggleAbBypass() = dspDispatcher.toggleAbBypass()
    fun updatePreamp(gainDb: Float) = dspDispatcher.updatePreamp(gainDb)
    fun updateBand(index: Int, updated: PeqBand, throttleMs: Long = 16L) = dspDispatcher.updateBand(index, updated, throttleMs)
    fun sendLiveBandOverride(index: Int, effectiveBand: PeqBand) = dspDispatcher.sendLiveBandOverride(index, effectiveBand)
    fun switchToGeq() = dspDispatcher.switchToGeq()
    fun addBand(freqHz: Int? = null, gainDb: Float = 0.0f) = dspDispatcher.addBand(freqHz, gainDb)
    fun removeBand(idx: Int) = dspDispatcher.removeBand(idx)
    fun updateMixer(config: MixerConfig) = dspDispatcher.updateMixer(config)
    fun updateDynamics(config: DynamicsConfig) = dspDispatcher.updateDynamics(config)
    fun updateHarmonics(config: HarmonicsConfig) = dspDispatcher.updateHarmonics(config)
    fun updateDspPro(config: DspProConfig) = dspDispatcher.updateDspPro(config)
    fun updateToneControl(bassDb: Float, trebleDb: Float) = dspDispatcher.updateToneControl(bassDb, trebleDb)
    fun updatePowerConfig(autoMuteSec: Int, oledDimSec: Int) = dspDispatcher.updatePowerConfig(autoMuteSec, oledDimSec)
    fun uploadFirFile(bytes: ByteArray, fileName: String) = dspDispatcher.uploadFirFile(bytes, fileName)
    fun clearFirImpulse() = dspDispatcher.clearFirImpulse()
    fun resetActiveChannelFlat() = dspDispatcher.resetActiveChannelFlat()

    fun selectHardwarePreset(slot: Int) = presetController.selectHardwarePreset(slot)
    fun applyStarterCurve(curveKey: String) = presetController.applyStarterCurve(curveKey)
    fun renameActiveSlot(newName: String) = presetController.renameActiveSlot(newName)
    fun factoryResetActiveSlot() = presetController.factoryResetActiveSlot()
    fun saveToHardwareNvs() = presetController.saveToHardwareNvs()
    fun saveCurrentAsLocalPreset(name: String) = presetController.saveCurrentAsLocalPreset(name)
    fun overwriteLocalPreset(id: String) = presetController.overwriteLocalPreset(id)
    fun applyLocalPreset(preset: LocalPreset, alsoSaveToNvs: Boolean = false) = presetController.applyLocalPreset(preset, alsoSaveToNvs)
    fun pushLocalPresetToSlot(preset: LocalPreset, targetSlot: Int) = presetController.pushLocalPresetToSlot(preset, targetSlot)
    fun renameLocalPreset(id: String, newName: String) = presetController.renameLocalPreset(id, newName)
    fun deleteLocalPreset(id: String) = presetController.deleteLocalPreset(id)
    fun importProfileText(rawText: String, fileName: String = "imported") = presetController.importProfileText(rawText, fileName)
    fun importAutoEqQuick(rawText: String, slotName: String?, applyAutoPreamp: Boolean) = presetController.importAutoEqQuick(rawText, slotName, applyAutoPreamp)
    fun exportCurrentApoText(): String = presetController.exportCurrentApoText()
    fun exportCurrentJsonSnapshot(): String = presetController.exportCurrentJsonSnapshot()
    suspend fun captureFullBackupJson(): String = presetController.captureFullBackupJson()
    fun restoreFullBackupJson(rawText: String, fileName: String = "backup.json") = presetController.restoreFullBackupJson(rawText, fileName)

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
        transport.sendPacket(PeqPacketCodec.buildDebugTelemetry(if (enabled) 1 else 0, rateHz, resetCounters))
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
            if (safeMode > 0) fallbackTonePlayer.start(safeMode, safeNegDb, safeFreq, safeSweep)
            _debugState.update { it.copy(toneMode = safeMode, toneSource = "client") }
        }
    }

    fun debugRebootBootloader() {
        fallbackTonePlayer.stop()
        if (!_uiState.value.usbInfo.connected) return
        transport.sendPacket(PeqPacketCodec.buildDebugBootloader())
        appendLog("Sent Reboot-to-Download-Mode (0x74) command.")
    }

    fun clearDebugLogs() = _debugState.update { it.copy(fwLogs = "") }
    fun clearHidTrace() = _debugState.update { it.copy(hidTrace = emptyList()) }
    fun buildDebugReportJson(): String = DebugReportFormatter.buildJson(_uiState.value, _debugState.value)

    private fun appendLog(line: String) {
        val stamped = "[${timeFmt.format(Date())}] $line"
        _uiState.update { state -> state.copy(logs = (state.logs + stamped).takeLast(80)) }
    }

    override fun onCleared() {
        super.onCleared()
        fallbackTonePlayer.stop()
        transport.release()
    }
}
