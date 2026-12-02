package com.ascendance.dac.ui

import com.ascendance.dac.dsp.EqualizerApoCodec
import com.ascendance.dac.dsp.WebHidSnapshotJson
import com.ascendance.dac.model.PeqBand
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.Locale
import kotlin.math.min

internal sealed interface ProfileImportOutcome {
    data class JsonSnapshot(val snapshot: WebHidSnapshotJson) : ProfileImportOutcome
    data class ApoBands(val bands: List<PeqBand>, val preampDb: Float) : ProfileImportOutcome
    data class Error(val message: String) : ProfileImportOutcome
}

internal object PresetImportExportUseCase {

    fun parseFirImpulseBytes(bytes: ByteArray, fileName: String): FloatArray {
        val lower = fileName.lowercase(Locale.US)
        if (lower.endsWith(".wav") && bytes.size >= 44) {
            val bb = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)
            val riff = String(bytes, 0, 4, Charsets.US_ASCII)
            val wave = String(bytes, 8, 4, Charsets.US_ASCII)
            if (riff == "RIFF" && wave == "WAVE") {
                var pos = 12
                var audioFmt = 1
                var channels = 1
                var bits = 16
                while (pos + 8 <= bytes.size) {
                    val id = String(bytes, pos, 4, Charsets.US_ASCII)
                    val sz = bb.getInt(pos + 4)
                    val dataOff = pos + 8
                    if (id == "fmt " && sz >= 16) {
                        audioFmt = bb.getShort(dataOff).toInt() and 0xFFFF
                        channels = bb.getShort(dataOff + 2).toInt() and 0xFFFF
                        bits = bb.getShort(dataOff + 14).toInt() and 0xFFFF
                    } else if (id == "data" && sz > 0) {
                        val bps = maxOf(1, bits shr 3)
                        val frameBytes = bps * maxOf(1, channels)
                        val avail = minOf(sz, bytes.size - dataOff)
                        val count = avail / frameBytes
                        val out = FloatArray(count)
                        for (f in 0 until count) {
                            val off = dataOff + f * frameBytes
                            out[f] = when {
                                audioFmt == 3 && bits == 32 -> bb.getFloat(off)
                                bits == 16 -> bb.getShort(off).toFloat() / 32768.0f
                                bits == 24 -> {
                                    val b0 = bytes[off].toInt() and 0xFF
                                    val b1 = bytes[off + 1].toInt() and 0xFF
                                    val b2 = bytes[off + 2].toInt()
                                    ((b0 or (b1 shl 8) or (b2 shl 16)).toFloat()) / 8388608.0f
                                }
                                bits == 32 -> bb.getInt(off).toFloat() / 2147483648.0f
                                else -> 0.0f
                            }
                        }
                        return out
                    }
                    pos = dataOff + sz + (sz and 1)
                }
            }
        }
        val text = String(bytes, Charsets.UTF_8)
        val list = ArrayList<Float>()
        text.split(Regex("[\\s,;]+")).forEach { token ->
            val v = token.trim().toFloatOrNull()
            if (v != null && v.isFinite()) list.add(v)
        }
        return list.toFloatArray()
    }

    fun parseProfileText(rawText: String, fallbackPreampDb: Float, sampleRateHz: Int): ProfileImportOutcome {
        val trimmed = rawText.trim()
        if (trimmed.startsWith("{")) {
            return try {
                ProfileImportOutcome.JsonSnapshot(EqualizerApoCodec.importSnapshotJson(trimmed))
            } catch (t: Throwable) {
                ProfileImportOutcome.Error("Invalid JSON profile: ${t.message}")
            }
        }
        val parsed = EqualizerApoCodec.parseEqualizerApoText(rawText, fallbackPreampDb)
        if (parsed.bands.isEmpty()) {
            return ProfileImportOutcome.Error("No Equalizer APO Filter lines found.")
        }
        val effectivePreamp = if (parsed.hasExplicitPreamp) {
            parsed.preampDb
        } else {
            EqualizerApoCodec.computeRecommendedPreampDb(parsed.bands, sampleRateHz)
        }
        return ProfileImportOutcome.ApoBands(parsed.bands, effectivePreamp)
    }

    fun parseAutoEqQuick(rawText: String, sampleRateHz: Int, applyAutoPreamp: Boolean): ProfileImportOutcome {
        val parsed = EqualizerApoCodec.parseEqualizerApoText(rawText, 0.0f)
        if (parsed.bands.isEmpty()) {
            return ProfileImportOutcome.Error("No Equalizer APO Filter lines found.")
        }
        val calcPreamp = EqualizerApoCodec.computeRecommendedPreampDb(parsed.bands, sampleRateHz)
        val effectivePreamp = if (applyAutoPreamp) {
            min(calcPreamp, if (parsed.hasExplicitPreamp) parsed.preampDb else 0.0f)
        } else {
            parsed.preampDb
        }
        return ProfileImportOutcome.ApoBands(parsed.bands, effectivePreamp)
    }

    fun exportApoText(state: DacUiState): String =
        EqualizerApoCodec.exportEqualizerApoText(state.preampDb, state.activeBands)

    fun exportJsonSnapshot(state: DacUiState): String =
        EqualizerApoCodec.exportSnapshotJson(
            WebHidSnapshotJson(
                version = 2,
                linkedStereo = state.linkedStereo,
                preampDb = state.preampDb,
                leftBands = state.leftBands,
                rightBands = state.rightBands,
                mixer = state.mixer
            )
        )
}
