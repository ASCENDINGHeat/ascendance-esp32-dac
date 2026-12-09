package com.ascendance.dac.ui

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import com.ascendance.dac.usb.HidIncomingMessage
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlin.math.PI
import kotlin.math.exp
import kotlin.math.ln
import kotlin.math.pow
import kotlin.math.sin

data class DebugHidTraceEntry(
    val time: String,
    val dir: String,
    val cmd: Int,
    val hex: String
)

data class DebugSuiteState(
    val fwDebugSupported: Boolean = false,
    val probe: HidIncomingMessage.DebugProbeReport? = null,
    val telemetry: HidIncomingMessage.DebugTelemetryReport? = null,
    val fwLogs: String = "",
    val hidTrace: List<DebugHidTraceEntry> = emptyList(),
    val toneMode: Int = 0,          // 0=off, 1=sine, 2=sweep
    val toneSource: String = "client"
)

/**
 * Android AudioTrack fallback test-tone / log-sweep generator used when the
 * Debug Suite app is connected to Release / Legacy firmware (no 0x72 support).
 */
internal class AndroidFallbackTonePlayer(private val scope: CoroutineScope) {
    private var playJob: Job? = null

    fun stop() {
        playJob?.cancel()
        playJob = null
    }

    fun start(mode: Int, negDb: Int, freqHz: Int, sweepSec: Int) {
        stop()
        if (mode == 0) return

        val safeNegDb = negDb.coerceIn(3, 60)
        val safeFreq = freqHz.coerceIn(20, 20000).toDouble()
        val safeSweep = sweepSec.coerceIn(1, 30).toDouble()
        val sr = 48000
        val amp = 32767.0 * 10.0.pow(-safeNegDb / 20.0)

        playJob = scope.launch(Dispatchers.Default) {
            val minBuf = AudioTrack.getMinBufferSize(
                sr,
                AudioFormat.CHANNEL_OUT_STEREO,
                AudioFormat.ENCODING_PCM_16BIT
            ).coerceAtLeast(4096)

            val track = AudioTrack.Builder()
                .setAudioAttributes(
                    AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                        .build()
                )
                .setAudioFormat(
                    AudioFormat.Builder()
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .setSampleRate(sr)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                        .build()
                )
                .setBufferSizeInBytes(minBuf)
                .setTransferMode(AudioTrack.MODE_STREAM)
                .build()

            val frames = 512
            val pcm = ShortArray(frames * 2)
            var phase = 0.0
            var sweepProg = 0.0
            val lnRatio = ln(20000.0 / 20.0)
            val sweepStep = 1.0 / (sr * safeSweep)

            try {
                track.play()
                while (isActive) {
                    for (i in 0 until frames) {
                        val f = if (mode == 2) {
                            val cur = 20.0 * exp(lnRatio * sweepProg)
                            sweepProg += sweepStep
                            if (sweepProg >= 1.0) sweepProg -= 1.0
                            cur
                        } else {
                            safeFreq
                        }
                        val sample = (sin(phase) * amp).toInt().coerceIn(-32767, 32767).toShort()
                        phase += (2.0 * PI * f) / sr
                        if (phase >= 2.0 * PI) phase -= 2.0 * PI
                        pcm[i * 2] = sample
                        pcm[i * 2 + 1] = sample
                    }
                    track.write(pcm, 0, pcm.size)
                }
            } finally {
                runCatching {
                    track.stop()
                    track.release()
                }
            }
        }
    }
}
