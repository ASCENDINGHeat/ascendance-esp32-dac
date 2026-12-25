package com.ascendance.dac

import com.ascendance.dac.dsp.BackupCodec
import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.DspProConfig
import com.ascendance.dac.model.DynamicsConfig
import com.ascendance.dac.model.FilterType
import com.ascendance.dac.model.LocalPreset
import com.ascendance.dac.model.LoudnessMode
import com.ascendance.dac.model.MixerConfig
import com.ascendance.dac.model.MixerMode
import com.ascendance.dac.model.OledViewMode
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.model.PeqChannel
import com.ascendance.dac.ui.DacUiState
import com.ascendance.dac.ui.PresetLibraryController
import com.ascendance.dac.usb.PeqPacketCodec
import com.ascendance.dac.usb.UsbConnectionInfo
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder

class PresetLibraryControllerTest {

    private fun locateBackupSample(): String {
        val candidates = listOf(
            File("../../../docs/protocol/backup_v1_sample.json"),
            File("../../docs/protocol/backup_v1_sample.json"),
            File("docs/protocol/backup_v1_sample.json")
        )
        val file = candidates.firstOrNull { it.exists() }
            ?: error("Could not locate docs/protocol/backup_v1_sample.json from ${File(".").absolutePath}")
        return file.readText()
    }

    private fun createController(
        uiState: MutableStateFlow<DacUiState>,
        sentPackets: MutableList<ByteArray>,
        events: MutableList<String>,
        markCleanCalls: MutableList<Boolean> = mutableListOf()
    ): PresetLibraryController {
        val scope = CoroutineScope(SupervisorJob() + Dispatchers.Unconfined)
        return PresetLibraryController(
            scope = scope,
            transport = null,
            presetRepo = null,
            uiState = uiState,
            appendLog = {},
            cancelAllThrottles = {},
            cancelBandPreampThrottles = {},
            onRecordMutation = {},
            onMarkClean = { clear -> markCleanCalls += clear },
            syncFromHardware = { events += "syncFromHardware" },
            sendFullSyncPackets = {},
            pushCurrentStateToHardware = {},
            sendPacketOverride = { pkt ->
                sentPackets += pkt
                events += "pkt:${pkt[2].toInt() and 0xFF}"
            }
        )
    }

    @Test
    fun restoreFullBackupSuspendConnectedEmitsPowerConfigSelectsActiveSlotBeforeSaveAndSyncs() {
        val rawJson = locateBackupSample()
        val uiState = MutableStateFlow(
            DacUiState(usbInfo = UsbConnectionInfo(connected = true))
        )
        val sentPackets = mutableListOf<ByteArray>()
        val events = mutableListOf<String>()
        val markCleanCalls = mutableListOf<Boolean>()
        val controller = createController(uiState, sentPackets, events, markCleanCalls)

        runBlocking {
            controller.restoreFullBackupSuspend(rawJson, "backup_v1_sample.json")
        }

        val powerPkt = sentPackets.firstOrNull {
            (it[2].toInt() and 0xFF) == PeqPacketCodec.CMD_SET_POWER_CFG
        }
        assertNotNull("Expected CMD_SET_POWER_CFG (0x0C) to be emitted", powerPkt)
        val powerBb = ByteBuffer.wrap(powerPkt!!).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(15, powerBb.getShort(6).toInt() and 0xFFFF)
        assertEquals(90, powerBb.getShort(10).toInt() and 0xFFFF)

        val finalSelectEventIdx = events.lastIndexOf("pkt:${PeqPacketCodec.CMD_SELECT_PROFILE}")
        val finalSaveEventIdx = events.lastIndexOf("pkt:${PeqPacketCodec.CMD_SAVE_TO_PRESET}")
        val syncEventIdx = events.lastIndexOf("syncFromHardware")

        assertTrue(finalSelectEventIdx >= 0)
        assertTrue(
            "Final CMD_SELECT_PROFILE must precede final CMD_SAVE_TO_PRESET",
            finalSaveEventIdx > finalSelectEventIdx
        )
        assertTrue(
            "syncFromHardware must follow final CMD_SAVE_TO_PRESET",
            syncEventIdx > finalSaveEventIdx
        )

        val requiredGlobalCmds = listOf(
            PeqPacketCodec.CMD_SET_DUAL_MONO,
            PeqPacketCodec.CMD_SET_DYNAMICS,
            PeqPacketCodec.CMD_SET_POWER_CFG,
            PeqPacketCodec.CMD_SET_HARMONICS,
            PeqPacketCodec.CMD_SET_DSP_PRO,
            PeqPacketCodec.CMD_SET_MIXER
        )
        for (cmd in requiredGlobalCmds) {
            val idx = events.lastIndexOf("pkt:$cmd")
            assertTrue("Expected command 0x${cmd.toString(16)} to be emitted", idx >= 0)
            assertTrue(
                "Command 0x${cmd.toString(16)} must precede final CMD_SELECT_PROFILE",
                idx < finalSelectEventIdx
            )
            assertTrue(
                "Command 0x${cmd.toString(16)} must precede final CMD_SAVE_TO_PRESET",
                idx < finalSaveEventIdx
            )
        }

        val finalSelectPkt = sentPackets.last {
            (it[2].toInt() and 0xFF) == PeqPacketCodec.CMD_SELECT_PROFILE
        }
        assertEquals(1, finalSelectPkt[3].toInt() and 0xFF)
        assertEquals(listOf(true), markCleanCalls)
        assertFalse(uiState.value.pendingOfflineDraft)
        assertFalse(uiState.value.hasUnsavedChanges)
        assertFalse(uiState.value.backupBusy)
    }

    @Test
    fun restoreFullBackupSuspendRethrowsCancellationWithoutSettingErrorBanner() {
        val rawJson = locateBackupSample()
        val uiState = MutableStateFlow(
            DacUiState(usbInfo = UsbConnectionInfo(connected = true))
        )
        val sentPackets = mutableListOf<ByteArray>()
        val events = mutableListOf<String>()
        val controller = createController(uiState, sentPackets, events)
        var cancellationRethrown = false

        runBlocking {
            val job = launch {
                try {
                    controller.restoreFullBackupSuspend(rawJson, "cancel.json")
                } catch (e: CancellationException) {
                    cancellationRethrown = true
                    throw e
                }
            }
            delay(15)
            job.cancel()
            job.join()
        }

        assertTrue("CancellationException must propagate out of restoreFullBackupSuspend", cancellationRethrown)
        assertNull(uiState.value.statusBanner)
        assertFalse(uiState.value.backupBusy)
    }

    @Test
    fun dynamicsConfigClampedAndDecodeFullBackupEnforceBounds() {
        val dirty = DynamicsConfig(
            limiterEnabled = false,
            autoPreampEnabled = true,
            autoPreampDb = Float.NaN,
            loudnessMode = 99,
            firEnabled = true,
            oledView = -4,
            autoMuteSec = 9999,
            oledDimSec = -10,
            firTapsL = 512,
            firTapsR = -5,
            firMaxTaps = 64
        ).clamped()

        assertEquals(0.0f, dirty.autoPreampDb, 0.001f)
        assertEquals(LoudnessMode.entries.lastIndex, dirty.loudnessMode)
        assertEquals(0, dirty.oledView)
        assertEquals(3600, dirty.autoMuteSec)
        assertEquals(0, dirty.oledDimSec)
        assertEquals(256, dirty.firTapsL)
        assertEquals(0, dirty.firTapsR)
        assertEquals(128, dirty.firMaxTaps)

        val outOfBoundsJson = """
            {
              "schema": "ascendance-dac-backup-v1",
              "version": 3,
              "activeSlotIdx": 0,
              "global": {
                "dynamics": {
                  "limiterEnabled": true,
                  "autoPreampEnabled": true,
                  "autoPreampDb": -40.0,
                  "loudnessMode": 8,
                  "firEnabled": false,
                  "oledView": 99,
                  "autoMuteSec": 5000,
                  "oledDimSec": -1,
                  "firTapsL": 300,
                  "firTapsR": -2,
                  "firMaxTaps": 512
                }
              },
              "slots": [
                {
                  "slotIdx": 0,
                  "name": "Test",
                  "linkedStereo": true,
                  "preampDb": 0.0,
                  "leftBands": [{ "type": 1, "freq": 1000, "gain": 0.0, "q": 1.0 }],
                  "rightBands": [{ "type": 1, "freq": 1000, "gain": 0.0, "q": 1.0 }]
                }
              ]
            }
        """.trimIndent()

        val decodedDyn = BackupCodec.decodeFullBackup(outOfBoundsJson).global.dynamics
        assertNotNull(decodedDyn)
        assertEquals(-18.0f, decodedDyn!!.autoPreampDb, 0.001f)
        assertEquals(LoudnessMode.entries.lastIndex, decodedDyn.loudnessMode)
        assertEquals(OledViewMode.entries.lastIndex, decodedDyn.oledView)
        assertEquals(3600, decodedDyn.autoMuteSec)
        assertEquals(0, decodedDyn.oledDimSec)
        assertEquals(256, decodedDyn.firTapsL)
        assertEquals(0, decodedDyn.firTapsR)
        assertEquals(256, decodedDyn.firMaxTaps)
    }

    @Test
    fun restoreFullBackupSuspendOfflineLoadsActiveSlotAndFallsBackToFirstSlot() {
        val rawJson = locateBackupSample()
        val uiState = MutableStateFlow(
            DacUiState(usbInfo = UsbConnectionInfo(connected = false))
        )
        val sentPackets = mutableListOf<ByteArray>()
        val events = mutableListOf<String>()
        val markCleanCalls = mutableListOf<Boolean>()
        val controller = createController(uiState, sentPackets, events, markCleanCalls)

        runBlocking {
            controller.restoreFullBackupSuspend(rawJson, "backup_v1_sample.json")
        }

        assertTrue("Offline restore must not emit HID packets", sentPackets.isEmpty())
        assertTrue(events.isEmpty())
        assertEquals(1, uiState.value.activePresetSlot)
        assertEquals("GEQ Studio", uiState.value.slotNames[1])
        assertFalse(uiState.value.linkedStereo)
        assertEquals(PeqChannel.LEFT, uiState.value.selectedChannel)
        assertEquals(-2.0f, uiState.value.preampDb, 0.01f)
        assertTrue(DspDefaults.isGeqLayout(uiState.value.leftBands))
        assertTrue(DspDefaults.isGeqLayout(uiState.value.rightBands))
        assertEquals(listOf(true), markCleanCalls)

        // Fallback to slots.first() when activeSlotIdx (5) is absent from slots
        val missingActiveJson = rawJson.replace("\"activeSlotIdx\": 1", "\"activeSlotIdx\": 5")
        runBlocking {
            controller.restoreFullBackupSuspend(missingActiveJson, "fallback.json")
        }

        assertEquals(0, uiState.value.activePresetSlot)
        assertTrue(uiState.value.linkedStereo)
        assertEquals(PeqChannel.LINKED, uiState.value.selectedChannel)
        assertEquals(-3.5f, uiState.value.preampDb, 0.01f)
        assertEquals(2, uiState.value.leftBands.size)
        assertEquals(80, uiState.value.leftBands[0].freq)
    }

    @Test
    fun pushLocalPresetToSlotSuspendSendsOrderedStatePacketsBeforeRenameAndSave() {
        val leftBands = listOf(
            PeqBand(FilterType.LOW_SHELF.code, 90, 3.0f, 0.71f),
            PeqBand(FilterType.PEAKING.code, 1000, -1.5f, 1.41f),
            PeqBand(FilterType.HIGH_SHELF.code, 8000, 1.0f, 0.71f)
        )
        val rightBands = listOf(
            PeqBand(FilterType.PEAKING.code, 200, 1.5f, 1.2f),
            PeqBand(FilterType.PEAKING.code, 4000, -2.0f, 1.5f)
        )
        val preset = LocalPreset(
            id = "preset-1",
            name = "Planar Studio",
            updatedAtEpochMs = 1_700_000_000_000L,
            linkedStereo = false,
            preampDb = -3.0f,
            leftBands = leftBands,
            rightBands = rightBands,
            mixer = MixerConfig(mode = MixerMode.CROSSFEED.code, crossfeedLevel = 2),
            toneBassDb = 2.0f,
            toneTrebleDb = -1.5f
        )
        val uiState = MutableStateFlow(
            DacUiState(
                usbInfo = UsbConnectionInfo(connected = true),
                activePresetSlot = 0,
                dynamics = DynamicsConfig(autoMuteSec = 20, oledDimSec = 120),
                dspPro = DspProConfig(tpdfDitherEnabled = true, autoPreampEnabled = true),
                pendingOfflineDraft = true,
                hasUnsavedChanges = true
            )
        )
        val sentPackets = mutableListOf<ByteArray>()
        val events = mutableListOf<String>()
        val markCleanCalls = mutableListOf<Boolean>()
        val controller = createController(uiState, sentPackets, events, markCleanCalls)

        runBlocking {
            controller.pushLocalPresetToSlotSuspend(preset, 3)
        }

        val expectedCmdOrder = listOf(
            PeqPacketCodec.CMD_SELECT_PROFILE,
            PeqPacketCodec.CMD_SET_DUAL_MONO,
            PeqPacketCodec.CMD_SET_PREAMP_LIVE,
            PeqPacketCodec.CMD_SET_BAND_COUNT,
            PeqPacketCodec.CMD_SET_BAND_LIVE,
            PeqPacketCodec.CMD_SET_BAND_LIVE,
            PeqPacketCodec.CMD_SET_BAND_LIVE,
            PeqPacketCodec.CMD_SET_BAND_COUNT,
            PeqPacketCodec.CMD_SET_BAND_LIVE,
            PeqPacketCodec.CMD_SET_BAND_LIVE,
            PeqPacketCodec.CMD_SET_MIXER,
            PeqPacketCodec.CMD_SET_DYNAMICS,
            PeqPacketCodec.CMD_SET_HARMONICS,
            PeqPacketCodec.CMD_SET_DSP_PRO,
            PeqPacketCodec.CMD_SET_POWER_CFG,
            PeqPacketCodec.CMD_SET_AB_BYPASS,
            PeqPacketCodec.CMD_RENAME_SLOT,
            PeqPacketCodec.CMD_SAVE_TO_PRESET
        )
        val actualCmdOrder = sentPackets.map { it[2].toInt() and 0xFF }
        assertEquals(expectedCmdOrder, actualCmdOrder)

        assertEquals(3, sentPackets[0][3].toInt() and 0xFF)
        val dspProPkt = sentPackets.first { (it[2].toInt() and 0xFF) == PeqPacketCodec.CMD_SET_DSP_PRO }
        assertEquals(0x80, dspProPkt[3].toInt() and 0x80)
        assertEquals(20, dspProPkt[12].toInt())
        assertEquals(-15, dspProPkt[13].toInt())

        val renamePkt = sentPackets.last { (it[2].toInt() and 0xFF) == PeqPacketCodec.CMD_RENAME_SLOT }
        assertEquals(3, renamePkt[3].toInt() and 0xFF)
        val rawName = renamePkt.copyOfRange(12, 28)
        val nulIdx = rawName.indexOf(0.toByte())
        val decodedName = String(rawName, 0, if (nulIdx >= 0) nulIdx else rawName.size, Charsets.UTF_8)
        assertEquals("Planar Studio", decodedName)

        assertEquals(3, uiState.value.activePresetSlot)
        assertFalse(uiState.value.pendingOfflineDraft)
        assertFalse(uiState.value.hasUnsavedChanges)
        assertFalse(uiState.value.backupBusy)
        assertEquals(listOf(true), markCleanCalls)
    }
}
