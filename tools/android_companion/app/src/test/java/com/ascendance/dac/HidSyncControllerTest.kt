package com.ascendance.dac

import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.DspProConfig
import com.ascendance.dac.model.DynamicsConfig
import com.ascendance.dac.model.FilterType
import com.ascendance.dac.model.HarmonicsConfig
import com.ascendance.dac.model.MixerConfig
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.model.PeqChannel
import com.ascendance.dac.ui.DacUiState
import com.ascendance.dac.ui.DebugSuiteState
import com.ascendance.dac.ui.HidSyncController
import com.ascendance.dac.usb.HidIncomingMessage
import com.ascendance.dac.usb.PeqPacketCodec
import com.ascendance.dac.usb.UsbConnectionInfo
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class HidSyncControllerTest {

    private fun createController(
        scope: CoroutineScope,
        uiState: MutableStateFlow<DacUiState>,
        sentPackets: MutableList<ByteArray>,
        markCleanCalls: MutableList<Boolean>
    ): HidSyncController = HidSyncController(
        scope = scope,
        transport = null,
        uiState = uiState,
        debugState = MutableStateFlow(DebugSuiteState()),
        appendLog = {},
        cancelAllThrottles = {},
        onMarkClean = { clear -> markCleanCalls += clear },
        onConnectedDebugProbe = {},
        cancelDebugProbeTimeout = {},
        sendPacketOverride = { pkt -> sentPackets += pkt }
    )

    private fun extStateReport(slot: Int, name: String = "Slot ${slot + 1}") =
        HidIncomingMessage.ExtendedStateReport(
            activeSlot = slot,
            slotName = name,
            dynamics = DynamicsConfig(),
            harmonics = HarmonicsConfig(),
            dspPro = DspProConfig()
        )

    @Test
    fun pushCurrentStateToHardwareGuardedWhenDisconnected() {
        val uiState = MutableStateFlow(
            DacUiState(
                usbInfo = UsbConnectionInfo(connected = false),
                pendingOfflineDraft = true,
                hasUnsavedChanges = true
            )
        )
        val sentPackets = mutableListOf<ByteArray>()
        val markCleanCalls = mutableListOf<Boolean>()
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Unconfined)
        try {
            val controller = createController(scope, uiState, sentPackets, markCleanCalls)
            controller.pushCurrentStateToHardware(commitToNvs = true)

            assertTrue(sentPackets.isEmpty())
            assertTrue(markCleanCalls.isEmpty())
            assertEquals("Connect USB DAC first to preview curves.", uiState.value.statusBanner)
            assertTrue(uiState.value.pendingOfflineDraft)
        } finally {
            scope.cancel()
        }
    }

    @Test
    fun pushCurrentStateToHardwareRespectsCommitToNvsFlag() {
        val bands = listOf(
            PeqBand(FilterType.LOW_SHELF.code, 90, 2.5f, 0.71f),
            PeqBand(FilterType.PEAKING.code, 1000, -1.0f, 1.0f)
        )
        val uiState = MutableStateFlow(
            DacUiState(
                usbInfo = UsbConnectionInfo(connected = true),
                linkedStereo = true,
                preampDb = -2.0f,
                leftBands = bands,
                rightBands = bands,
                mixer = MixerConfig(),
                dynamics = DynamicsConfig(),
                harmonics = HarmonicsConfig(),
                dspPro = DspProConfig(),
                pendingOfflineDraft = true,
                hasUnsavedChanges = true
            )
        )
        val sentPackets = mutableListOf<ByteArray>()
        val markCleanCalls = mutableListOf<Boolean>()
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Unconfined)
        try {
            val controller = createController(scope, uiState, sentPackets, markCleanCalls)

            controller.pushCurrentStateToHardware(commitToNvs = false)
            val previewCmds = sentPackets.map { it[2].toInt() and 0xFF }
            val expectedStateCmds = listOf(
                PeqPacketCodec.CMD_SET_DUAL_MONO,
                PeqPacketCodec.CMD_SET_PREAMP_LIVE,
                PeqPacketCodec.CMD_SET_BAND_COUNT,
                PeqPacketCodec.CMD_SET_BAND_LIVE,
                PeqPacketCodec.CMD_SET_BAND_LIVE,
                PeqPacketCodec.CMD_SET_MIXER,
                PeqPacketCodec.CMD_SET_DYNAMICS,
                PeqPacketCodec.CMD_SET_HARMONICS,
                PeqPacketCodec.CMD_SET_DSP_PRO,
                PeqPacketCodec.CMD_SET_POWER_CFG,
                PeqPacketCodec.CMD_SET_AB_BYPASS
            )
            assertEquals(expectedStateCmds, previewCmds)
            assertTrue(markCleanCalls.isEmpty())
            assertFalse(uiState.value.pendingOfflineDraft)
            assertTrue(uiState.value.hasUnsavedChanges)
            assertEquals("Previewing draft curve live on DAC.", uiState.value.statusBanner)

            sentPackets.clear()
            controller.pushCurrentStateToHardware(commitToNvs = true)
            val commitCmds = sentPackets.map { it[2].toInt() and 0xFF }
            assertEquals(expectedStateCmds + PeqPacketCodec.CMD_SAVE_TO_PRESET, commitCmds)
            assertEquals(listOf(false), markCleanCalls)
            assertFalse(uiState.value.pendingOfflineDraft)
            assertFalse(uiState.value.hasUnsavedChanges)
            assertEquals("Applied profile & saved to DAC.", uiState.value.statusBanner)
        } finally {
            scope.cancel()
        }
    }

    @Test
    fun extendedStateReportSlotChangeTriggersSingleFullSyncAndQueuesMidSyncChange() = runBlocking {
        val uiState = MutableStateFlow(
            DacUiState(
                usbInfo = UsbConnectionInfo(connected = true),
                activePresetSlot = 0
            )
        )
        val sentPackets = mutableListOf<ByteArray>()
        val markCleanCalls = mutableListOf<Boolean>()
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Unconfined)
        try {
            val controller = createController(scope, uiState, sentPackets, markCleanCalls)

            controller.handleIncomingMessage(extStateReport(slot = 2, name = "Studio"))
            assertEquals(2, uiState.value.activePresetSlot)
            assertEquals("Studio", uiState.value.slotNames[2])
            assertTrue(controller.suppressOfflineDraftTracking)

            val expectedPerSyncPackets = DspDefaults.MAX_BANDS * 2 + 2
            assertEquals(expectedPerSyncPackets, sentPackets.size)

            // Double hardware slot switch mid-sync should coalesce into one follow-up sync.
            controller.handleIncomingMessage(extStateReport(slot = 4, name = "Vocal"))
            controller.handleIncomingMessage(extStateReport(slot = 5, name = "Warm"))
            assertEquals(5, uiState.value.activePresetSlot)

            delay(400)

            assertFalse(controller.suppressOfflineDraftTracking)
            assertEquals(expectedPerSyncPackets * 2, sentPackets.size)
            assertEquals(listOf(true, true), markCleanCalls)
        } finally {
            scope.cancel()
        }
    }

    @Test
    fun extendedStateReportSuppressesRedundantOrGuardedSyncs() = runBlocking {
        val uiState = MutableStateFlow(
            DacUiState(
                usbInfo = UsbConnectionInfo(connected = true),
                activePresetSlot = 1,
                backupBusy = false
            )
        )
        val sentPackets = mutableListOf<ByteArray>()
        val markCleanCalls = mutableListOf<Boolean>()
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Unconfined)
        try {
            val controller = createController(scope, uiState, sentPackets, markCleanCalls)

            // Unchanged slot
            controller.handleIncomingMessage(extStateReport(slot = 1, name = "Renamed"))
            assertEquals("Renamed", uiState.value.slotNames[1])
            assertTrue(sentPackets.isEmpty())

            // Out-of-range slot leaves activePresetSlot untouched
            controller.handleIncomingMessage(extStateReport(slot = 99, name = "Invalid"))
            assertEquals(1, uiState.value.activePresetSlot)
            assertTrue(sentPackets.isEmpty())

            // backupBusy suppresses resync while still updating reduced state
            uiState.value = uiState.value.copy(backupBusy = true)
            controller.handleIncomingMessage(extStateReport(slot = 3, name = "BackupSlot"))
            assertEquals(3, uiState.value.activePresetSlot)
            assertTrue(sentPackets.isEmpty())
        } finally {
            scope.cancel()
        }
    }

    @Test
    fun usbDisconnectCancelsInFlightSyncAndPreventsPostDisconnectMarkClean() = runBlocking {
        val uiState = MutableStateFlow(
            DacUiState(
                usbInfo = UsbConnectionInfo(connected = true),
                activePresetSlot = 0
            )
        )
        val sentPackets = mutableListOf<ByteArray>()
        val markCleanCalls = mutableListOf<Boolean>()
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Unconfined)
        try {
            val controller = createController(scope, uiState, sentPackets, markCleanCalls)

            controller.handleIncomingMessage(extStateReport(slot = 2, name = "Slot 3"))
            controller.handleIncomingMessage(extStateReport(slot = 4, name = "Slot 5"))
            assertTrue(controller.suppressOfflineDraftTracking)

            val packetsBeforeDisconnect = sentPackets.size
            controller.handleConnectionInfo(UsbConnectionInfo(connected = false))

            assertFalse(controller.suppressOfflineDraftTracking)
            delay(250)

            assertTrue(markCleanCalls.isEmpty())
            assertEquals(packetsBeforeDisconnect, sentPackets.size)
        } finally {
            scope.cancel()
        }
    }
}
