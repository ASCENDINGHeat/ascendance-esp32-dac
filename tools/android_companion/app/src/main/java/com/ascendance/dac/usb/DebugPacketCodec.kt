package com.ascendance.dac.usb

import java.nio.ByteBuffer

internal object DebugPacketCodec {

    fun buildDebugProbe(): ByteArray {
        val bb = PeqPacketEncoder.newPacket(PeqPacketCodec.CMD_DEBUG_PROBE)
        bb.put(3, 0x00)
        return bb.array()
    }

    fun buildDebugTelemetry(mode: Int = 1, rateHz: Int = 4, resetCounters: Boolean = false): ByteArray {
        val bb = PeqPacketEncoder.newPacket(PeqPacketCodec.CMD_DEBUG_TELEMETRY)
        bb.put(3, mode.coerceIn(0, 2).toByte())
        bb.put(4, rateHz.coerceIn(1, 10).toByte())
        bb.put(5, if (resetCounters) 1.toByte() else 0.toByte())
        return bb.array()
    }

    fun buildDebugTone(mode: Int = 0, negDb: Int = 12, freqHz: Int = 1000, sweepSec: Int = 8): ByteArray {
        val bb = PeqPacketEncoder.newPacket(PeqPacketCodec.CMD_DEBUG_TONE)
        bb.put(3, mode.coerceIn(0, 2).toByte())
        bb.put(4, negDb.coerceIn(3, 60).toByte())
        bb.putShort(6, freqHz.coerceIn(20, 20000).toShort())
        bb.putShort(8, (sweepSec.coerceIn(1, 30) * 10).toShort())
        return bb.array()
    }

    fun buildDebugLogCtrl(enabled: Boolean, minLevel: Int = 0, flushNow: Boolean = false): ByteArray {
        val bb = PeqPacketEncoder.newPacket(PeqPacketCodec.CMD_DEBUG_LOG_CTRL)
        bb.put(3, if (enabled) 1.toByte() else 0.toByte())
        bb.put(4, minLevel.coerceIn(0, 4).toByte())
        bb.put(5, if (flushNow) 1.toByte() else 0.toByte())
        return bb.array()
    }

    fun buildDebugBootloader(): ByteArray {
        val bb = PeqPacketEncoder.newPacket(PeqPacketCodec.CMD_DEBUG_BOOTLOADER)
        bb.put(3, 0x01)
        bb.putInt(12, PeqPacketCodec.DEBUG_BOOTLOADER_MAGIC)
        return bb.array()
    }

    fun formatHexPreview(raw: ByteArray, limit: Int = 16): String {
        val n = raw.size.coerceAtMost(limit)
        val sb = StringBuilder(n * 3)
        for (i in 0 until n) {
            if (i > 0) sb.append(' ')
            val v = raw[i].toInt() and 0xFF
            sb.append(String.format("%02x", v))
        }
        return sb.toString()
    }

    fun parseDebugReport(raw: ByteArray, bb: ByteBuffer): HidIncomingMessage? {
        val subType = bb.get(4).toInt() and 0xFF
        val protoVer = bb.get(5).toInt() and 0xFF
        val protoMajor = (protoVer shr 4) and 0x0F
        val protoMinor = protoVer and 0x0F

        if (subType == PeqPacketCodec.DEBUG_SUB_PROBE_RESP && raw.size >= 32) {
            fun readAscii(start: Int, len: Int): String {
                val slice = raw.copyOfRange(start, start + len)
                val nul = slice.indexOf(0.toByte())
                return String(slice, 0, if (nul >= 0) nul else slice.size, Charsets.UTF_8).trim()
            }
            val flags = bb.get(9).toInt() and 0xFF
            return HidIncomingMessage.DebugProbeReport(
                protoMajor = protoMajor,
                protoMinor = protoMinor,
                capMask = bb.getShort(6).toInt() and 0xFFFF,
                resetReason = bb.get(8).toInt() and 0xFF,
                telemetryActive = (flags and 0x01) != 0,
                logActive = (flags and 0x02) != 0,
                toneActive = (flags and 0x04) != 0,
                crashDetected = (flags and 0x08) != 0,
                bootCount = bb.getShort(10).toInt() and 0xFFFF,
                fwGitSha = readAscii(12, 8),
                fwVersion = readAscii(20, 8),
                uptimeSec = bb.getInt(28).toLong() and 0xFFFFFFFFL
            )
        }
        if (subType == PeqPacketCodec.DEBUG_SUB_TELEMETRY && raw.size >= 42) {
            return HidIncomingMessage.DebugTelemetryReport(
                protoMajor = protoMajor,
                protoMinor = protoMinor,
                cpuLoadPct = (bb.getShort(6).toInt() and 0xFFFF) / 10.0f,
                avgBlockUs = bb.getShort(8).toInt() and 0xFFFF,
                peakBlockUs = bb.getShort(10).toInt() and 0xFFFF,
                budgetUs = bb.getShort(12).toInt() and 0xFFFF,
                underrunCount = bb.getInt(14).toLong() and 0xFFFFFFFFL,
                clipCount = bb.getInt(18).toLong() and 0xFFFFFFFFL,
                limiterCount = bb.getInt(22).toLong() and 0xFFFFFFFFL,
                freeHeapBytes = bb.getInt(26).toLong() and 0xFFFFFFFFL,
                core1StackHwm = bb.getShort(30).toInt() and 0xFFFF,
                core0StackHwm = bb.getShort(32).toInt() and 0xFFFF,
                sampleRateHz = bb.getInt(34),
                toneMode = bb.get(38).toInt() and 0xFF,
                logDropped = bb.get(39).toInt() and 0xFF,
                toneFreqHz = bb.getShort(40).toInt() and 0xFFFF
            )
        }
        if (subType == PeqPacketCodec.DEBUG_SUB_LOG_CHUNK && raw.size >= 10) {
            val seq = bb.get(6).toInt() and 0xFF
            val len = (bb.get(7).toInt() and 0xFF).coerceAtMost((raw.size - 9).coerceAtLeast(0))
            val dropped = bb.get(8).toInt() and 0xFF
            val text = String(raw, 9, len, Charsets.UTF_8)
            return HidIncomingMessage.DebugLogChunkReport(
                protoMajor = protoMajor,
                protoMinor = protoMinor,
                seq = seq,
                droppedTotal = dropped,
                text = text
            )
        }
        return null
    }
}
