package com.ascendance.dac

import com.ascendance.dac.dsp.BackupCodec
import com.ascendance.dac.dsp.BackupSlotJson
import com.ascendance.dac.dsp.BiquadMath
import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.DspProConfig
import com.ascendance.dac.model.DynamicsConfig
import com.ascendance.dac.model.ExciterMode
import com.ascendance.dac.model.FilterType
import com.ascendance.dac.model.HarmonicsConfig
import com.ascendance.dac.model.LoudnessMode
import com.ascendance.dac.model.MixerConfig
import com.ascendance.dac.model.MixerMode
import com.ascendance.dac.model.OledViewMode
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.model.PeqChannel
import com.ascendance.dac.ui.DacUiState
import com.ascendance.dac.ui.DebugReportFormatter
import com.ascendance.dac.ui.DebugReportJson
import com.ascendance.dac.ui.DebugSuiteState
import com.ascendance.dac.ui.HidStateReducer
import com.ascendance.dac.ui.PresetImportExportUseCase
import com.ascendance.dac.ui.theme.AppThemeMode
import com.ascendance.dac.usb.HidIncomingMessage
import com.ascendance.dac.usb.PeqPacketCodec
import kotlinx.serialization.json.Json
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder

class PeqPacketCodecTest {

    @Test
    fun encodesLiveBandDualMonoAbBypassAndMixerPackets() {
        val bandPkt = PeqPacketCodec.buildSetBandLive(
            bandIdx = 2,
            channel = PeqChannel.LEFT,
            band = PeqBand(FilterType.HIGH_PASS.code, 85, 0.0f, 0.71f)
        )
        assertEquals(64, bandPkt.size)
        val bb = ByteBuffer.wrap(bandPkt).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(0x4551, bb.getShort(0).toInt() and 0xFFFF)
        assertEquals(PeqPacketCodec.CMD_SET_BAND_LIVE, bb.get(2).toInt() and 0xFF)
        assertEquals(2, bb.get(3).toInt() and 0xFF)
        assertEquals(4, bb.get(4).toInt() and 0xFF)
        assertEquals(1, bb.get(5).toInt() and 0xFF)
        assertEquals(85, bb.getShort(6).toInt() and 0xFFFF)
        assertEquals(0, bb.getShort(8).toInt())
        assertEquals(71, bb.getShort(10).toInt() and 0xFFFF)
        assertEquals(PeqChannel.LEFT.code, bb.get(13).toInt() and 0xFF)

        val abPkt = PeqPacketCodec.buildSetAbBypass(true)
        assertEquals(PeqPacketCodec.CMD_SET_AB_BYPASS, abPkt[2].toInt() and 0xFF)
        assertEquals(1, abPkt[3].toInt() and 0xFF)

        val dmPkt = PeqPacketCodec.buildSetDualMono(false)
        assertEquals(PeqPacketCodec.CMD_SET_DUAL_MONO, dmPkt[2].toInt() and 0xFF)
        assertEquals(0, dmPkt[3].toInt() and 0xFF)

        val mixPkt = PeqPacketCodec.buildSetMixer(
            MixerConfig(
                mode = MixerMode.CUSTOM_MATRIX.code,
                balance = -15,
                widthPct = 140,
                crossfeedLevel = 2,
                customMatrix = listOf(0.8f, 0.2f, 0.1f, 0.9f)
            )
        )
        val parsedMixer = PeqPacketCodec.parseReport(mixPkt) as? HidIncomingMessage.MixerMatrixReport
        assertNotNull(parsedMixer)
        assertEquals(-15, parsedMixer!!.mixer.balance)
        assertEquals(140, parsedMixer.mixer.widthPct)
        assertEquals(2, parsedMixer.mixer.crossfeedLevel)
        assertEquals(0.8f, parsedMixer.mixer.customMatrix[0], 1e-5f)
        assertEquals(0.9f, parsedMixer.mixer.customMatrix[3], 1e-5f)
    }

    @Test
    fun decodesProfileReportWithByte12MetadataAndSampleRate() {
        val raw = ByteBuffer.allocate(64).order(ByteOrder.LITTLE_ENDIAN).apply {
            putShort(0, 0x4551)
            put(2, PeqPacketCodec.CMD_GET_ACTIVE_PROFILE.toByte())
            put(3, 1) // band 1
            put(4, FilterType.PEAKING.code.toByte())
            put(5, 1)
            putShort(6, 1000)
            putShort(8, (-35).toShort())
            putShort(10, 141)
            put(12, 7) // num_bands @ byte 12 (reserved[0])
            put(13, PeqChannel.RIGHT.code.toByte())
            put(14, 0x02) // dual-mono (linked=0) + ab_bypass=1
            put(15, 6) // Slot 7 (0..7)
            putShort(16, (-40).toShort()) // -4.0 dB preamp
            put(18, MixerMode.CROSSFEED.code.toByte())
            put(19, (-25).toByte())
            put(20, 110)
            put(21, 3) // BS2B level 3 (J. Meier 650 Hz / -9.5 dB)
            putInt(22, 96000)
        }.array()

        val msg = PeqPacketCodec.parseReport(raw) as? HidIncomingMessage.BandProfileReport
        assertNotNull(msg)
        assertEquals(7, msg!!.numBands)
        assertEquals(PeqChannel.RIGHT, msg.channel)
        assertTrue(!msg.linkedStereo)
        assertTrue(msg.abBypass)
        assertEquals(6, msg.activePresetSlot)
        assertEquals(-4.0f, msg.preampDb, 0.01f)
        assertEquals(-25, msg.mixerBalance)
        assertEquals(3, msg.mixerCrossfeedLevel)
        assertEquals(96000, msg.sampleRateHz)
        assertEquals(-3.5f, msg.band.gain, 0.01f)
        assertEquals(1.41f, msg.band.q, 0.01f)
    }

    @Test
    fun encodesV020SlotDynamicsPowerFirAndDecodesExtState() {
        val selPkt = PeqPacketCodec.buildSelectProfile(7)
        assertEquals(7, selPkt[3].toInt() and 0xFF)

        val renamePkt = PeqPacketCodec.buildRenameSlot(5, "HD600 Harman")
        assertEquals(PeqPacketCodec.CMD_RENAME_SLOT, renamePkt[2].toInt() and 0xFF)
        assertEquals(5, renamePkt[3].toInt() and 0xFF)
        assertEquals('H'.code.toByte(), renamePkt[12])

        val dynPkt = PeqPacketCodec.buildSetDynamics(
            DynamicsConfig(
                limiterEnabled = true,
                loudnessMode = LoudnessMode.FULL.code,
                firEnabled = true,
                oledView = OledViewMode.SPLIT.code,
                autoPreampEnabled = true
            )
        )
        assertEquals(PeqPacketCodec.CMD_SET_DYNAMICS, dynPkt[2].toInt() and 0xFF)
        assertEquals(OledViewMode.SPLIT.code, dynPkt[3].toInt() and 0xFF)
        assertEquals(LoudnessMode.FULL.code, dynPkt[4].toInt() and 0xFF)
        assertEquals(0x07, dynPkt[5].toInt() and 0xFF)

        val pwrPkt = ByteBuffer.wrap(PeqPacketCodec.buildSetPowerConfig(30, 120)).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(30, pwrPkt.getShort(6).toInt() and 0xFFFF)
        assertEquals(120, pwrPkt.getShort(10).toInt() and 0xFFFF)

        val taps = FloatArray(14) { i -> i * 0.05f }
        val chunks = PeqPacketCodec.buildUploadFirChunks(PeqChannel.LEFT, taps, commitNvs = true)
        assertEquals(2, chunks.size)
        assertEquals(12, chunks[0][4].toInt() and 0xFF)
        assertEquals(0, chunks[0][5].toInt() and 0xFF)
        assertEquals(2, chunks[1][4].toInt() and 0xFF)
        assertEquals(1, chunks[1][5].toInt() and 0xFF)

        val extRaw = ByteBuffer.allocate(64).order(ByteOrder.LITTLE_ENDIAN).apply {
            putShort(0, 0x4551)
            put(2, PeqPacketCodec.CMD_SET_DYNAMICS.toByte())
            put(3, PeqPacketCodec.BAND_IDX_EXT_STATE_QUERY.toByte())
            put(4, 5)
            put(5, (0x01 or (2 shl 1) or 0x08 or (3 shl 4) or 0x40).toByte())
            putShort(6, 15)
            putShort(8, 90)
            putShort(10, 256)
            "HD600 Harman".toByteArray(Charsets.UTF_8).forEachIndexed { idx, b -> put(12 + idx, b) }
            putShort(28, 128)
            putShort(30, 256)
            put(39, 42)
        }.array()

        val extMsg = PeqPacketCodec.parseReport(extRaw) as? HidIncomingMessage.ExtendedStateReport
        assertNotNull(extMsg)
        assertEquals(5, extMsg!!.activeSlot)
        assertEquals("HD600 Harman", extMsg.slotName)
        assertTrue(extMsg.dynamics.limiterEnabled)
        assertEquals(2, extMsg.dynamics.loudnessMode)
        assertTrue(extMsg.dynamics.firEnabled)
        assertEquals(3, extMsg.dynamics.oledView)
        assertTrue(extMsg.dynamics.autoPreampEnabled)
        assertEquals(-4.2f, extMsg.dynamics.autoPreampDb, 0.01f)
        assertEquals(15, extMsg.dynamics.autoMuteSec)
        assertEquals(90, extMsg.dynamics.oledDimSec)
        assertEquals(256, extMsg.dynamics.firTapsL)
        assertEquals(128, extMsg.dynamics.firTapsR)
    }

    @Test
    fun formatsDefaultAndCustomSlotLabels() {
        val defaults = DspDefaults.defaultSlotNames()
        assertEquals(8, defaults.size)
        assertEquals("Slot 1", defaults[0])
        assertEquals("Slot 8", defaults[7])
        assertEquals("Slot 1", DspDefaults.formatSlotLabel(0, "Slot 1"))
        assertEquals("Slot 2", DspDefaults.formatSlotLabel(1, ""))
        assertEquals("1: HD600", DspDefaults.formatSlotLabel(0, "HD600"))
        assertEquals("3: Bass", DspDefaults.formatSlotLabel(2, " Bass "))
    }

    @Test
    fun encodesHarmonicsGoldenVector() {
        val pkt = PeqPacketCodec.buildSetHarmonics(
            HarmonicsConfig(
                bassEnabled = true,
                bassAmountPct = 60,
                bassFreqHz = 90,
                exciterEnabled = true,
                exciterMode = ExciterMode.TAPE.code,
                exciterAmountPct = 35,
                exciterFreqHz = 4500
            )
        )
        assertEquals(64, pkt.size)
        val expected = ByteArray(64)
        val header = byteArrayOf(
            0x51,
            0x45,
            0x0E,
            0x07,
            0x3C,
            0x23,
            0x5A,
            0x00,
            0x00,
            0x00,
            0x94.toByte(),
            0x11
        )
        System.arraycopy(header, 0, expected, 0, header.size)
        assertArrayEquals(expected, pkt)
    }

    @Test
    fun clampsOutOfRangeHarmonicsInputs() {
        val lowPkt = PeqPacketCodec.buildSetHarmonics(
            HarmonicsConfig(
                bassEnabled = false,
                bassAmountPct = -25,
                bassFreqHz = 10,
                exciterEnabled = false,
                exciterMode = 99,
                exciterAmountPct = -5,
                exciterFreqHz = 400
            )
        )
        val lowBb = ByteBuffer.wrap(lowPkt).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(0x4551, lowBb.getShort(0).toInt() and 0xFFFF)
        assertEquals(PeqPacketCodec.CMD_SET_HARMONICS, lowBb.get(2).toInt() and 0xFF)
        assertEquals(0x00, lowBb.get(3).toInt() and 0xFF)
        assertEquals(0, lowBb.get(4).toInt() and 0xFF)
        assertEquals(0, lowBb.get(5).toInt() and 0xFF)
        assertEquals(50, lowBb.getShort(6).toInt() and 0xFFFF)
        assertEquals(1500, lowBb.getShort(10).toInt() and 0xFFFF)

        val highPkt = PeqPacketCodec.buildSetHarmonics(
            HarmonicsConfig(
                bassEnabled = true,
                bassAmountPct = 250,
                bassFreqHz = 400,
                exciterEnabled = true,
                exciterMode = ExciterMode.AIR.code,
                exciterAmountPct = 180,
                exciterFreqHz = 16000
            )
        )
        val highBb = ByteBuffer.wrap(highPkt).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(0x0B, highBb.get(3).toInt() and 0xFF)
        assertEquals(100, highBb.get(4).toInt() and 0xFF)
        assertEquals(100, highBb.get(5).toInt() and 0xFF)
        assertEquals(150, highBb.getShort(6).toInt() and 0xFFFF)
        assertEquals(8000, highBb.getShort(10).toInt() and 0xFFFF)
    }

    @Test
    fun decodesExtendedStateReportHarmonicsRoundTrip() {
        val goldenRaw = ByteBuffer.allocate(64).order(ByteOrder.LITTLE_ENDIAN).apply {
            putShort(0, 0x4551)
            put(2, PeqPacketCodec.CMD_SET_DYNAMICS.toByte())
            put(3, PeqPacketCodec.BAND_IDX_EXT_STATE_QUERY.toByte())
            put(4, 2)
            put(5, 0x01)
            putShort(6, 10)
            putShort(8, 60)
            putShort(10, 0)
            "Slot 3".toByteArray(Charsets.UTF_8).forEachIndexed { idx, b -> put(12 + idx, b) }
            putShort(28, 0)
            putShort(30, 256)
            // reserved[20..27] at packet bytes 32..39
            put(32, 0x07) // bass=1, exciter=1, mode=TAPE(1)
            put(33, 60)
            put(34, 35)
            putShort(35, 90)
            putShort(37, 4500)
            put(39, 0)
        }.array()

        val msg = PeqPacketCodec.parseReport(goldenRaw) as? HidIncomingMessage.ExtendedStateReport
        assertNotNull(msg)
        assertTrue(msg!!.harmonics.bassEnabled)
        assertEquals(60, msg.harmonics.bassAmountPct)
        assertEquals(90, msg.harmonics.bassFreqHz)
        assertTrue(msg.harmonics.exciterEnabled)
        assertEquals(ExciterMode.TAPE.code, msg.harmonics.exciterMode)
        assertEquals(ExciterMode.TAPE, msg.harmonics.exciterModeEnum)
        assertEquals(35, msg.harmonics.exciterAmountPct)
        assertEquals(4500, msg.harmonics.exciterFreqHz)

        val clampedRaw = ByteBuffer.allocate(64).order(ByteOrder.LITTLE_ENDIAN).apply {
            putShort(0, 0x4551)
            put(2, PeqPacketCodec.CMD_SET_DYNAMICS.toByte())
            put(3, PeqPacketCodec.BAND_IDX_EXT_STATE_QUERY.toByte())
            put(4, 0)
            put(5, 0x01)
            putShort(30, 256)
            // reserved[20..27]: bass off, exciter on, mode AIR(2), out-of-range amounts/freqs
            put(32, (0x02 or (ExciterMode.AIR.code shl 2)).toByte())
            put(33, 200.toByte())
            put(34, 150.toByte())
            putShort(35, 20)
            putShort(37, 12000)
            put(39, 0)
        }.array()

        val clampedMsg = PeqPacketCodec.parseReport(clampedRaw) as? HidIncomingMessage.ExtendedStateReport
        assertNotNull(clampedMsg)
        assertFalse(clampedMsg!!.harmonics.bassEnabled)
        assertEquals(100, clampedMsg.harmonics.bassAmountPct)
        assertEquals(50, clampedMsg.harmonics.bassFreqHz)
        assertTrue(clampedMsg.harmonics.exciterEnabled)
        assertEquals(ExciterMode.AIR.code, clampedMsg.harmonics.exciterMode)
        assertEquals(100, clampedMsg.harmonics.exciterAmountPct)
        assertEquals(8000, clampedMsg.harmonics.exciterFreqHz)
    }

    @Test
    fun resolvesPersistedAppThemeModeKeys() {
        assertEquals(AppThemeMode.DARK_STUDIO, AppThemeMode.fromKey("dark_studio"))
        assertEquals(AppThemeMode.AMOLED_BLACK, AppThemeMode.fromKey("amoled_black"))
        assertEquals(AppThemeMode.DYNAMIC_YOU, AppThemeMode.fromKey("dynamic_you"))
        assertEquals(AppThemeMode.DARK_STUDIO, AppThemeMode.fromKey(null))
        assertEquals(AppThemeMode.DARK_STUDIO, AppThemeMode.fromKey("unknown_key"))
    }

    @Test
    fun encodesDspProGoldenVectorAndDecodesExtTelemetry() {
        val pkt = PeqPacketCodec.buildSetDspPro(
            DspProConfig(
                tpdfDitherEnabled = true,
                subsonicFilterEnabled = true,
                volTaperLogEnabled = true,
                dynamicBassEnabled = true,
                dynamicBassAmountPct = 65,
                autoPreampEnabled = true
            ),
            oledViewOverride = 4
        )
        assertEquals(64, pkt.size)
        assertArrayEquals(
            byteArrayOf(0x51, 0x45, 0x0F, 0x1F, 65, 4),
            pkt.copyOfRange(0, 6)
        )

        val extRaw = ByteBuffer.allocate(64).order(ByteOrder.LITTLE_ENDIAN).apply {
            putShort(0, 0x4551)
            put(2, PeqPacketCodec.CMD_SET_DYNAMICS.toByte())
            put(3, PeqPacketCodec.BAND_IDX_EXT_STATE_QUERY.toByte())
            put(4, 1)
            put(5, 0x41)
            put(40, 1)
            put(41, 0x5D)
            put(42, 72)
            put(43, 4)
        }.array()

        val msg = PeqPacketCodec.parseReport(extRaw) as? HidIncomingMessage.ExtendedStateReport
        assertNotNull(msg)
        assertEquals(4, msg!!.dynamics.oledView)
        assertTrue(msg.dspPro.tpdfDitherEnabled)
        assertFalse(msg.dspPro.subsonicFilterEnabled)
        assertTrue(msg.dspPro.volTaperLogEnabled)
        assertTrue(msg.dspPro.dynamicBassEnabled)
        assertEquals(72, msg.dspPro.dynamicBassAmountPct)
        assertTrue(msg.dspPro.autoPreampEnabled)
        assertEquals(2, msg.dspPro.outputTrimLevel)
    }

    @Test
    fun matchesSharedProtocolGoldenVectors() {
        val candidates = listOf(
            java.io.File("../../../docs/protocol/hid_vectors.json"),
            java.io.File("../../docs/protocol/hid_vectors.json"),
            java.io.File("docs/protocol/hid_vectors.json")
        )
        val file = candidates.firstOrNull { it.exists() }
            ?: error("Could not locate docs/protocol/hid_vectors.json from ${java.io.File(".").absolutePath}")
        val text = file.readText()
        fun extractHex(key: String, field: String): ByteArray {
            val blockRegex = Regex(""""$key"\s*:\s*\{[^}]*"$field"\s*:\s*"([^"]+)"""")
            val match = blockRegex.find(text) ?: error("Missing $key.$field in hid_vectors.json")
            val clean = match.groupValues[1].replace(Regex("\\s+"), "")
            return ByteArray(clean.length / 2) { i ->
                clean.substring(i * 2, i * 2 + 2).toInt(16).toByte()
            }
        }

        val harmExp = extractHex("setHarmonicsTape", "prefixHex")
        val harmPkt = PeqPacketCodec.buildSetHarmonics(
            HarmonicsConfig(
                bassEnabled = true,
                bassAmountPct = 60,
                bassFreqHz = 90,
                exciterEnabled = true,
                exciterMode = ExciterMode.TAPE.code,
                exciterAmountPct = 35,
                exciterFreqHz = 4500
            )
        )
        assertArrayEquals(harmExp, harmPkt.copyOfRange(0, harmExp.size))

        val dynExp = extractHex("setDynamicsAutoPreamp", "prefixHex")
        val dynPkt = PeqPacketCodec.buildSetDynamics(
            DynamicsConfig(
                oledView = 3,
                loudnessMode = 2,
                limiterEnabled = true,
                firEnabled = true,
                autoPreampEnabled = true
            )
        )
        assertArrayEquals(dynExp, dynPkt.copyOfRange(0, dynExp.size))

        val proExp = extractHex("setDspProFull", "prefixHex")
        val proPkt = PeqPacketCodec.buildSetDspPro(
            DspProConfig(
                tpdfDitherEnabled = true,
                subsonicFilterEnabled = true,
                volTaperLogEnabled = true,
                dynamicBassEnabled = true,
                dynamicBassAmountPct = 65,
                autoPreampEnabled = true
            ),
            oledViewOverride = 4
        )
        assertArrayEquals(proExp, proPkt.copyOfRange(0, proExp.size))

        val proTrimExp = extractHex("setDspProTrim", "prefixHex")
        val proTrimPkt = PeqPacketCodec.buildSetDspPro(
            DspProConfig(
                tpdfDitherEnabled = true,
                subsonicFilterEnabled = true,
                volTaperLogEnabled = true,
                dynamicBassEnabled = true,
                dynamicBassAmountPct = 65,
                autoPreampEnabled = true,
                outputTrimLevel = 2
            ),
            oledViewOverride = 4
        )
        assertArrayEquals(proTrimExp, proTrimPkt.copyOfRange(0, proTrimExp.size))

        val proToneExp = extractHex("setDspProTone", "prefixHex")
        val proTonePkt = PeqPacketCodec.buildSetDspPro(
            DspProConfig(
                tpdfDitherEnabled = true,
                subsonicFilterEnabled = false,
                volTaperLogEnabled = true,
                dynamicBassEnabled = false,
                dynamicBassAmountPct = 40,
                autoPreampEnabled = true,
                outputTrimLevel = 1,
                toneBassDb = 3.5f,
                toneTrebleDb = -4.5f
            ),
            oledViewOverride = 0xFF,
            includeTone = true
        )
        assertArrayEquals(proToneExp, proTonePkt.copyOfRange(0, proToneExp.size))

        val extRaw = extractHex("extStateV050", "fullHex")
        assertEquals(64, extRaw.size)
        val extMsg = PeqPacketCodec.parseReport(extRaw) as? HidIncomingMessage.ExtendedStateReport
        assertNotNull(extMsg)
        assertEquals(1, extMsg!!.activeSlot)
        assertEquals("Studio", extMsg.slotName)
        assertEquals(4, extMsg.dynamics.oledView)
        assertEquals(-4.2f, extMsg.dynamics.autoPreampDb, 0.01f)
        assertEquals(72, extMsg.dspPro.dynamicBassAmountPct)
        assertEquals(0, extMsg.dspPro.outputTrimLevel)
        assertEquals(4500, extMsg.harmonics.exciterFreqHz)

        val extV060Raw = extractHex("extStateV060", "fullHex")
        assertEquals(64, extV060Raw.size)
        val extV060 = PeqPacketCodec.parseReport(extV060Raw) as? HidIncomingMessage.ExtendedStateReport
        assertNotNull(extV060)
        assertEquals(2, extV060!!.activeSlot)
        assertEquals("Harman", extV060.slotName)
        assertEquals(2, extV060.dynamics.oledView)
        assertEquals(-18.0f, extV060.dynamics.autoPreampDb, 0.01f)
        assertEquals(40, extV060.dspPro.dynamicBassAmountPct)
        assertEquals(1, extV060.dspPro.outputTrimLevel)
        assertEquals(3.5f, extV060.dspPro.toneBassDb, 0.01f)
        assertEquals(-4.5f, extV060.dspPro.toneTrebleDb, 0.01f)

        // Shared cross-platform 8-slot backup fixture (docs/protocol/backup_v1_sample.json)
        val backupFile = java.io.File(file.parentFile, "backup_v1_sample.json")
        assertTrue("Expected ${backupFile.path} to exist", backupFile.exists())
        val sharedBackup = BackupCodec.decodeFullBackup(backupFile.readText())
        assertEquals(BackupCodec.SCHEMA_V1, sharedBackup.schema)
        assertEquals(3, sharedBackup.version)
        assertEquals(1, sharedBackup.activeSlotIdx)
        assertEquals(2, sharedBackup.slots.size)
        assertEquals("HD 600", sharedBackup.slots[0].name)
        assertTrue(DspDefaults.isGeqLayout(sharedBackup.slots[1].leftBands))
        assertEquals(55, sharedBackup.global.harmonics!!.bassAmountPct)
        assertEquals(85, sharedBackup.global.harmonics!!.bassFreqHz)
        assertEquals(30, sharedBackup.global.harmonics!!.exciterAmountPct)
        assertEquals(4500, sharedBackup.global.harmonics!!.exciterFreqHz)
        assertEquals(60, sharedBackup.global.dspPro!!.dynamicBassAmountPct)
        assertEquals(2.5f, sharedBackup.global.dspPro!!.toneBassDb, 0.01f)
        assertEquals(-1.5f, sharedBackup.global.dspPro!!.toneTrebleDb, 0.01f)
    }

    @Test
    fun parsesSafHeaderMagicWavExtensibleSigned24AndCommentedTextFir() {
        // 1. Standard IEEE float32 WAV with opaque SAF document name (no .wav extension) + NaN filtering
        val floatWav = ByteBuffer.allocate(44 + 12).order(ByteOrder.LITTLE_ENDIAN).apply {
            put("RIFF".toByteArray(Charsets.US_ASCII))
            putInt(36 + 12)
            put("WAVE".toByteArray(Charsets.US_ASCII))
            put("fmt ".toByteArray(Charsets.US_ASCII))
            putInt(16)
            putShort(3) // IEEE float
            putShort(1) // mono
            putInt(48000)
            putInt(48000 * 4)
            putShort(4)
            putShort(32)
            put("data".toByteArray(Charsets.US_ASCII))
            putInt(12)
            putFloat(0.5f)
            putFloat(Float.NaN)
            putFloat(-0.25f)
        }.array()
        val safTaps = PresetImportExportUseCase.parseFirImpulseBytes(floatWav, "document:10492")
        assertEquals(2, safTaps.size)
        assertEquals(0.5f, safTaps[0], 1e-6f)
        assertEquals(-0.25f, safTaps[1], 1e-6f)

        // 2. WAVE_FORMAT_EXTENSIBLE (0xFFFE) 40-byte fmt chunk with IEEE float SubFormat = 0x0003
        val extWav = ByteBuffer.allocate(12 + 48 + 8 + 8).order(ByteOrder.LITTLE_ENDIAN).apply {
            put("RIFF".toByteArray(Charsets.US_ASCII))
            putInt(4 + 48 + 16)
            put("WAVE".toByteArray(Charsets.US_ASCII))
            put("fmt ".toByteArray(Charsets.US_ASCII))
            putInt(40)
            putShort(0xFFFE.toShort()) // WAVE_FORMAT_EXTENSIBLE
            putShort(1)
            putInt(48000)
            putInt(48000 * 4)
            putShort(4)
            putShort(32)
            putShort(22) // cbSize
            putShort(32) // wValidBitsPerSample
            putInt(0x04) // dwChannelMask
            putShort(0x0003) // SubFormat GUID head = IEEE float
            put(ByteArray(14))
            put("data".toByteArray(Charsets.US_ASCII))
            putInt(8)
            putFloat(0.75f)
            putFloat(-0.125f)
        }.array()
        val extTaps = PresetImportExportUseCase.parseFirImpulseBytes(extWav, "msf:8831")
        assertEquals(2, extTaps.size)
        assertEquals(0.75f, extTaps[0], 1e-6f)
        assertEquals(-0.125f, extTaps[1], 1e-6f)

        // 3. Signed 24-bit PCM (+0.5 = 0x400000, -0.5 = 0xC00000)
        val pcm24Wav = ByteBuffer.allocate(44 + 6).order(ByteOrder.LITTLE_ENDIAN).apply {
            put("RIFF".toByteArray(Charsets.US_ASCII))
            putInt(36 + 6)
            put("WAVE".toByteArray(Charsets.US_ASCII))
            put("fmt ".toByteArray(Charsets.US_ASCII))
            putInt(16)
            putShort(1) // PCM
            putShort(1)
            putInt(48000)
            putInt(48000 * 3)
            putShort(3)
            putShort(24)
            put("data".toByteArray(Charsets.US_ASCII))
            putInt(6)
            put(0x00); put(0x00); put(0x40) // +0.5
            put(0x00); put(0x00); put(0xC0.toByte()) // -0.5
        }.array()
        val pcm24Taps = PresetImportExportUseCase.parseFirImpulseBytes(pcm24Wav, "impulse")
        assertEquals(2, pcm24Taps.size)
        assertEquals(0.5f, pcm24Taps[0], 1e-5f)
        assertEquals(-0.5f, pcm24Taps[1], 1e-5f)

        // 4. Commented .txt FIR impulse (must ignore numbers inside # and // comments)
        val txtBytes = """
            # REW FIR export 48000 Hz 256 taps
            0.25, -0.5 // tap 1 & tap 2
            // full comment line 999
            0.125 # trailing note 42
        """.trimIndent().toByteArray(Charsets.UTF_8)
        val txtTaps = PresetImportExportUseCase.parseFirImpulseBytes(txtBytes, "fir.txt")
        assertArrayEquals(floatArrayOf(0.25f, -0.5f, 0.125f), txtTaps, 1e-6f)
    }

    @Test
    fun clampsNonFiniteFloatsAndTruncatesUtf8SlotNamesOnCodePointBoundaries() {
        val nanBand = PeqBand(
            type = FilterType.PEAKING.code,
            freq = 1000,
            gain = Float.NaN,
            q = Float.POSITIVE_INFINITY
        ).clamped()
        assertEquals(0.0f, nanBand.gain, 1e-6f)
        assertEquals(0.71f, nanBand.q, 1e-6f)

        val liveBandPkt = PeqPacketCodec.buildSetBandLive(0, PeqChannel.LINKED, nanBand)
        assertEquals(64, liveBandPkt.size)

        val preampPkt = PeqPacketCodec.buildSetPreampLive(Float.NaN)
        val preampBb = ByteBuffer.wrap(preampPkt).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(0, preampBb.getShort(8).toInt())

        val curve = BiquadMath.sampleCurve(
            bands = listOf(PeqBand(FilterType.PEAKING.code, 1000, Float.NaN, Float.NaN)),
            preampDb = Float.NaN,
            abBypass = false,
            sampleRateHz = 48000,
            steps = 16
        )
        assertTrue(curve.all { it.magDb.isFinite() && it.phaseDeg.isFinite() && it.groupDelayMs.isFinite() })

        // 4-byte emoji surrogate pairs: 5 emojis = 20 UTF-8 bytes -> truncated cleanly to 4 emojis (16 bytes)
        val emojiTrunc = PeqPacketCodec.truncateUtf8Bytes("🎧🎧🎧🎧🎧", 16)
        assertEquals("🎧🎧🎧🎧", emojiTrunc)
        assertEquals(16, emojiTrunc.toByteArray(Charsets.UTF_8).size)

        // 3-byte CJK code points: 6 chars (18 bytes) -> 5 chars (15 bytes + NUL); 5 chars + "AB" -> 16 bytes
        val cjkOnlyPkt = PeqPacketCodec.buildRenameSlot(2, "音楽スタジオ")
        val rawCjkOnly = cjkOnlyPkt.copyOfRange(12, 28)
        val nulIdx = rawCjkOnly.indexOf(0.toByte())
        assertEquals(15, nulIdx)
        val decodedCjkOnly = String(rawCjkOnly, 0, nulIdx, Charsets.UTF_8)
        assertEquals("音楽スタジ", decodedCjkOnly)
        assertFalse(decodedCjkOnly.contains('\uFFFD'))

        val cjkMixedPkt = PeqPacketCodec.buildRenameSlot(2, "音楽スタジAB")
        val decodedMixed = String(cjkMixedPkt.copyOfRange(12, 28), Charsets.UTF_8)
        assertEquals("音楽スタジA", decodedMixed)
        assertFalse(decodedMixed.contains('\uFFFD'))

        // Non-0xFD CMD_SET_DYNAMICS packets or short <28-byte buffers return null
        val nonExtDyn = PeqPacketCodec.buildSetDynamics(DynamicsConfig())
        assertNull(PeqPacketCodec.parseReport(nonExtDyn))
        assertNull(PeqPacketCodec.parseReport(ByteArray(20)))
    }

    @Test
    fun reducesRightChannelBandSelectionAndAutoPreampParity() {
        val initial = DacUiState(
            linkedStereo = false,
            selectedChannel = PeqChannel.RIGHT,
            leftBands = DspDefaults.createDefaultBands(3),
            rightBands = DspDefaults.createDefaultBands(8),
            selectedBandIdx = 6
        )
        val rightReport = HidIncomingMessage.BandProfileReport(
            bandIdx = 6,
            band = PeqBand(FilterType.PEAKING.code, 4000, 2.5f, 1.2f),
            numBands = 8,
            channel = PeqChannel.RIGHT,
            linkedStereo = false,
            abBypass = false,
            activePresetSlot = 0,
            preampDb = -2.5f,
            mixerMode = MixerMode.STEREO.code,
            mixerBalance = 0,
            mixerWidthPct = 100,
            mixerCrossfeedLevel = 3,
            sampleRateHz = 48000
        )
        val afterRight = HidStateReducer.reduce(initial, rightReport)
        assertEquals(6, afterRight.selectedBandIdx)
        assertEquals(3, afterRight.mixer.crossfeedLevel)

        val shrunkRight = HidStateReducer.reduce(afterRight, rightReport.copy(numBands = 4, bandIdx = 0))
        assertEquals(3, shrunkRight.selectedBandIdx)

        val extReport = HidIncomingMessage.ExtendedStateReport(
            activeSlot = 1,
            slotName = "Harman",
            dynamics = DynamicsConfig(autoPreampEnabled = true),
            harmonics = HarmonicsConfig(),
            dspPro = DspProConfig(autoPreampEnabled = false)
        )
        val afterExt = HidStateReducer.reduce(shrunkRight, extReport)
        assertTrue(afterExt.dynamics.autoPreampEnabled)
        assertTrue(afterExt.dspPro.autoPreampEnabled)
    }

    @Test
    fun encodesAndDecodesDebugSuitePacketsWithForwardCompat() {
        val probePkt = PeqPacketCodec.buildDebugProbe()
        assertEquals(64, probePkt.size)
        assertEquals(PeqPacketCodec.CMD_DEBUG_PROBE, probePkt[2].toInt() and 0xFF)

        val telemPkt = PeqPacketCodec.buildDebugTelemetry(mode = 1, rateHz = 25, resetCounters = true)
        assertEquals(PeqPacketCodec.CMD_DEBUG_TELEMETRY, telemPkt[2].toInt() and 0xFF)
        assertEquals(10, telemPkt[4].toInt() and 0xFF)
        assertEquals(1, telemPkt[5].toInt() and 0xFF)

        val tonePkt = PeqPacketCodec.buildDebugTone(mode = 2, negDb = 1, freqHz = 60, sweepSec = 8)
        val toneBb = ByteBuffer.wrap(tonePkt).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(PeqPacketCodec.CMD_DEBUG_TONE, toneBb.get(2).toInt() and 0xFF)
        assertEquals(3, toneBb.get(4).toInt() and 0xFF) // ear-safety floor -3 dBFS
        assertEquals(60, toneBb.getShort(6).toInt() and 0xFFFF)
        assertEquals(80, toneBb.getShort(8).toInt())

        val bootPkt = PeqPacketCodec.buildDebugBootloader()
        val bootBb = ByteBuffer.wrap(bootPkt).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(PeqPacketCodec.CMD_DEBUG_BOOTLOADER, bootBb.get(2).toInt() and 0xFF)
        assertEquals(1, bootBb.get(3).toInt() and 0xFF)
        assertEquals(PeqPacketCodec.DEBUG_BOOTLOADER_MAGIC, bootBb.getInt(12))

        // 0xFC Probe Response
        val probeRaw = ByteArray(64)
        val pBb = ByteBuffer.wrap(probeRaw).order(ByteOrder.LITTLE_ENDIAN)
        pBb.putShort(0, PeqPacketCodec.MAGIC_16.toShort())
        pBb.put(2, PeqPacketCodec.CMD_DEBUG_PROBE.toByte())
        pBb.put(3, PeqPacketCodec.BAND_IDX_DEBUG_SUB.toByte())
        pBb.put(4, PeqPacketCodec.DEBUG_SUB_PROBE_RESP.toByte())
        pBb.put(5, 0x10.toByte())
        pBb.putShort(6, 0x000F.toShort())
        pBb.put(8, 4.toByte())
        pBb.put(9, 0x09.toByte())
        pBb.putShort(10, 7.toShort())
        "deadbeef".toByteArray(Charsets.UTF_8).copyInto(probeRaw, 12)
        "0.5.3-d".toByteArray(Charsets.UTF_8).copyInto(probeRaw, 20)
        pBb.putInt(28, 1234)

        val probeMsg = PeqPacketCodec.parseReport(probeRaw) as HidIncomingMessage.DebugProbeReport
        assertEquals(1, probeMsg.protoMajor)
        assertEquals(0x000F, probeMsg.capMask)
        assertTrue(probeMsg.crashDetected)
        assertEquals(7, probeMsg.bootCount)
        assertEquals("deadbeef", probeMsg.fwGitSha)
        assertEquals("0.5.3-d", probeMsg.fwVersion)
        assertEquals(1234L, probeMsg.uptimeSec)

        // 0xFC Telemetry Response
        val telemRaw = ByteArray(64)
        val mBb = ByteBuffer.wrap(telemRaw).order(ByteOrder.LITTLE_ENDIAN)
        mBb.putShort(0, PeqPacketCodec.MAGIC_16.toShort())
        mBb.put(2, PeqPacketCodec.CMD_DEBUG_TELEMETRY.toByte())
        mBb.put(3, PeqPacketCodec.BAND_IDX_DEBUG_SUB.toByte())
        mBb.put(4, PeqPacketCodec.DEBUG_SUB_TELEMETRY.toByte())
        mBb.put(5, 0x10.toByte())
        mBb.putShort(6, 425.toShort())
        mBb.putShort(8, 425.toShort())
        mBb.putShort(10, 780.toShort())
        mBb.putShort(12, 1000.toShort())
        mBb.putInt(14, 3)
        mBb.putInt(18, 2)
        mBb.putInt(22, 9)
        mBb.putInt(26, 131072)
        mBb.putShort(30, 3200.toShort())
        mBb.putShort(32, 2400.toShort())
        mBb.putInt(34, 48000)
        mBb.put(38, 1.toByte())
        mBb.put(39, 0.toByte())
        mBb.putShort(40, 60.toShort())

        val telemMsg = PeqPacketCodec.parseReport(telemRaw) as HidIncomingMessage.DebugTelemetryReport
        assertEquals(42.5f, telemMsg.cpuLoadPct, 0.05f)
        assertEquals(780, telemMsg.peakBlockUs)
        assertEquals(3L, telemMsg.underrunCount)
        assertEquals(131072L, telemMsg.freeHeapBytes)
        assertEquals(60, telemMsg.toneFreqHz)

        // 0xFC Log Chunk
        val logRaw = ByteArray(64)
        val gBb = ByteBuffer.wrap(logRaw).order(ByteOrder.LITTLE_ENDIAN)
        gBb.putShort(0, PeqPacketCodec.MAGIC_16.toShort())
        gBb.put(2, PeqPacketCodec.CMD_DEBUG_LOG_CTRL.toByte())
        gBb.put(3, PeqPacketCodec.BAND_IDX_DEBUG_SUB.toByte())
        gBb.put(4, PeqPacketCodec.DEBUG_SUB_LOG_CHUNK.toByte())
        gBb.put(5, 0x10.toByte())
        gBb.put(6, 11.toByte())
        val msgBytes = "I (12) DSP: ok\n".toByteArray(Charsets.UTF_8)
        gBb.put(7, msgBytes.size.toByte())
        gBb.put(8, 0.toByte())
        msgBytes.copyInto(logRaw, 9)

        val logMsg = PeqPacketCodec.parseReport(logRaw) as HidIncomingMessage.DebugLogChunkReport
        assertEquals(11, logMsg.seq)
        assertEquals("I (12) DSP: ok\n", logMsg.text)

        // Forward-compat: unknown future 0xFC subtype safely returns null
        val futureRaw = ByteArray(64)
        val fBb = ByteBuffer.wrap(futureRaw).order(ByteOrder.LITTLE_ENDIAN)
        fBb.putShort(0, PeqPacketCodec.MAGIC_16.toShort())
        fBb.put(2, 0x7F.toByte())
        fBb.put(3, PeqPacketCodec.BAND_IDX_DEBUG_SUB.toByte())
        fBb.put(4, 0x99.toByte())
        assertNull(PeqPacketCodec.parseReport(futureRaw))
    }

    @Test
    fun buildsDebugReportJsonWithCurrentParameters() {
        val state = DacUiState(
            activePresetSlot = 2,
            slotNames = List(8) { if (it == 2) "SubBass" else "Slot ${it + 1}" },
            sampleRateHz = 48000,
            preampDb = -4.5f,
            abBypass = false,
            linkedStereo = true,
            leftBands = listOf(PeqBand(FilterType.LOW_SHELF.code, 80, 4.5f, 0.71f)),
            rightBands = listOf(PeqBand(FilterType.LOW_SHELF.code, 80, 4.5f, 0.71f)),
            harmonics = HarmonicsConfig(
                bassEnabled = true,
                bassAmountPct = 40,
                bassFreqHz = 85,
                exciterEnabled = true,
                exciterMode = ExciterMode.TAPE.code,
                exciterAmountPct = 30,
                exciterFreqHz = 3500
            ),
            dspPro = DspProConfig(
                tpdfDitherEnabled = true,
                subsonicFilterEnabled = true,
                dynamicBassEnabled = true,
                dynamicBassAmountPct = 50,
                outputTrimLevel = 1
            ),
            mixer = MixerConfig(mode = MixerMode.CROSSFEED.code, crossfeedLevel = 2)
        )
        val dbg = DebugSuiteState(
            fwDebugSupported = true,
            fwLogs = "I (1200) DEBUG_SUITE: \"ok\"\nLine 2"
        )

        val rawJson = DebugReportFormatter.buildJson(state, dbg)
        val parsed = Json.decodeFromString<DebugReportJson>(rawJson)

        assertEquals("ASCENDANCE Android Debug Suite", parsed.client)
        assertEquals(2, parsed.activeSlot)
        assertEquals(48000, parsed.sampleRateHz)
        assertTrue(parsed.parameters.slotName.contains("SubBass"))
        assertEquals(-4.5f, parsed.parameters.preampDb, 0.01f)
        assertEquals(1, parsed.parameters.leftBands.size)
        assertEquals(80, parsed.parameters.leftBands[0].freq)
        assertEquals("Low Shelf", parsed.parameters.leftBands[0].typeLabel)
        assertTrue(parsed.parameters.harmonics.exciterEnabled)
        assertEquals("Tape", parsed.parameters.harmonics.exciterModeLabel)
        assertTrue(parsed.parameters.dspPro.dynamicBassEnabled)
        assertEquals(1, parsed.parameters.dspPro.outputTrimLevel)
        assertEquals("Headphone Crossfeed (BS2B)", parsed.parameters.mixer.modeLabel)
        assertEquals("I (1200) DEBUG_SUITE: \"ok\"\nLine 2", parsed.fwLogs)
    }

    @Test
    fun encodesV060ToneControlAndDecodesExtStateV2And18DbAutoPreamp() {
        val pkt = PeqPacketCodec.buildSetDspPro(
            DspProConfig(
                tpdfDitherEnabled = true,
                subsonicFilterEnabled = false,
                volTaperLogEnabled = true,
                dynamicBassEnabled = false,
                dynamicBassAmountPct = 40,
                autoPreampEnabled = true,
                outputTrimLevel = 1,
                toneBassDb = 3.5f,
                toneTrebleDb = -4.5f
            ),
            oledViewOverride = 0xFF,
            includeTone = true
        )
        assertEquals(64, pkt.size)
        val bb = ByteBuffer.wrap(pkt).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(PeqPacketCodec.CMD_SET_DSP_PRO, bb.get(2).toInt() and 0xFF)
        assertEquals(0xB5, bb.get(3).toInt() and 0xFF)
        assertEquals(40, bb.get(4).toInt() and 0xFF)
        assertEquals(0xFF, bb.get(5).toInt() and 0xFF)
        assertEquals(35, bb.get(12).toInt())
        assertEquals(-45, bb.get(13).toInt())

        val extRaw = ByteBuffer.allocate(64).order(ByteOrder.LITTLE_ENDIAN).apply {
            putShort(0, 0x4551)
            put(2, PeqPacketCodec.CMD_SET_DYNAMICS.toByte())
            put(3, PeqPacketCodec.BAND_IDX_EXT_STATE_QUERY.toByte())
            put(4, 0)
            put(5, 0x41)
            put(39, 180.toByte())
            put(40, 2)
            put(41, 0x35)
            put(42, 40)
            put(43, 2)
            put(44, 35)
            put(45, (-45).toByte())
        }.array()

        val ext = PeqPacketCodec.parseReport(extRaw) as? HidIncomingMessage.ExtendedStateReport
        assertNotNull(ext)
        assertEquals(-18.0f, ext!!.dynamics.autoPreampDb, 0.01f)
        assertEquals(2, ext.dynamics.oledView)
        assertEquals(3.5f, ext.dspPro.toneBassDb, 0.01f)
        assertEquals(-4.5f, ext.dspPro.toneTrebleDb, 0.01f)
    }

    @Test
    fun omitsToneBit0x80WhenIncludeToneIsFalseAndEncodesPowerConfig() {
        val noTonePkt = PeqPacketCodec.buildSetDspPro(
            DspProConfig(
                tpdfDitherEnabled = true,
                toneBassDb = 3.5f,
                toneTrebleDb = -4.5f
            ),
            oledViewOverride = 0xFF,
            includeTone = false
        )
        assertEquals(0, noTonePkt[3].toInt() and 0x80)
        assertEquals(0, noTonePkt[12].toInt())
        assertEquals(0, noTonePkt[13].toInt())

        val pwrBb = ByteBuffer.wrap(PeqPacketCodec.buildSetPowerConfig(15, 90)).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(PeqPacketCodec.CMD_SET_POWER_CFG, pwrBb.get(2).toInt() and 0xFF)
        assertEquals(15, pwrBb.getShort(6).toInt() and 0xFFFF)
        assertEquals(90, pwrBb.getShort(10).toInt() and 0xFFFF)
    }

    @Test
    fun createsGeqLayoutAndRoundTrips8SlotBackupSchema() {
        val geq = DspDefaults.createGeqBands()
        assertEquals(10, geq.size)
        assertTrue(DspDefaults.isGeqLayout(geq))
        assertFalse(DspDefaults.isGeqLayout(DspDefaults.createDefaultBands(5)))

        val raw = BackupCodec.encodeFullBackup(
            activeSlotIdx = 2,
            slots = listOf(
                BackupSlotJson(0, "HD 600", true, -3.5f, DspDefaults.createDefaultBands(5), DspDefaults.createDefaultBands(5)),
                BackupSlotJson(1, "IE 600", false, -2.0f, geq, geq)
            ),
            mixer = MixerConfig(mode = MixerMode.CROSSFEED.code, crossfeedLevel = 2),
            dynamics = DynamicsConfig(limiterEnabled = true, autoPreampEnabled = true),
            harmonics = HarmonicsConfig(bassEnabled = true, bassAmountPct = 45),
            dspPro = DspProConfig(toneBassDb = 2.5f, toneTrebleDb = -1.5f)
        )
        val decoded = BackupCodec.decodeFullBackup(raw)
        assertEquals(BackupCodec.SCHEMA_V1, decoded.schema)
        assertEquals(3, decoded.version)
        assertEquals(2, decoded.activeSlotIdx)
        assertEquals(2, decoded.slots.size)
        assertEquals("HD 600", decoded.slots[0].name)
        assertEquals(10, decoded.slots[1].leftBands.size)
        assertEquals(2.5f, decoded.global.dspPro!!.toneBassDb, 0.01f)
        assertEquals(-1.5f, decoded.global.dspPro!!.toneTrebleDb, 0.01f)
    }
}
