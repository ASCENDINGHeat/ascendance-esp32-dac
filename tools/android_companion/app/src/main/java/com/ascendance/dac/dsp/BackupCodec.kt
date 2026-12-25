package com.ascendance.dac.dsp

import com.ascendance.dac.model.DspDefaults
import com.ascendance.dac.model.DspProConfig
import com.ascendance.dac.model.DynamicsConfig
import com.ascendance.dac.model.HarmonicsConfig
import com.ascendance.dac.model.MixerConfig
import com.ascendance.dac.model.PeqBand
import com.ascendance.dac.usb.PeqPacketCodec
import kotlinx.serialization.Serializable
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.decodeFromJsonElement
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.TimeZone

@Serializable
data class BackupSlotJson(
    val slotIdx: Int,
    val name: String,
    val linkedStereo: Boolean = true,
    val preampDb: Float = 0.0f,
    val leftBands: List<PeqBand> = DspDefaults.createDefaultBands(5),
    val rightBands: List<PeqBand> = DspDefaults.createDefaultBands(5)
)

@Serializable
data class BackupGlobalJson(
    val mixer: MixerConfig? = null,
    val dynamics: DynamicsConfig? = null,
    val harmonics: HarmonicsConfig? = null,
    val dspPro: DspProConfig? = null
)

@Serializable
data class FullBackupJson(
    val schema: String = BackupCodec.SCHEMA_V1,
    val version: Int = 3,
    val exportedAt: String = "",
    val activeSlotIdx: Int = 0,
    val global: BackupGlobalJson = BackupGlobalJson(),
    val slots: List<BackupSlotJson> = emptyList()
)

object BackupCodec {
    const val SCHEMA_V1 = "ascendance-dac-backup-v1"

    private val json = Json {
        prettyPrint = true
        ignoreUnknownKeys = true
        encodeDefaults = true
    }

    private fun isoNow(): String {
        val fmt = SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss'Z'", Locale.US)
        fmt.timeZone = TimeZone.getTimeZone("UTC")
        return fmt.format(Date())
    }

    fun encodeFullBackup(
        activeSlotIdx: Int,
        slots: List<BackupSlotJson>,
        mixer: MixerConfig,
        dynamics: DynamicsConfig,
        harmonics: HarmonicsConfig,
        dspPro: DspProConfig
    ): String {
        val sanitizedSlots = slots.take(DspDefaults.USER_SLOT_COUNT).mapIndexed { idx, s ->
            val safeLeft = s.leftBands.take(DspDefaults.MAX_BANDS).map { it.clamped() }
                .ifEmpty { DspDefaults.createDefaultBands(5) }
            val safeRight = s.rightBands.take(DspDefaults.MAX_BANDS).map { it.clamped() }
                .ifEmpty { safeLeft }
            BackupSlotJson(
                slotIdx = s.slotIdx.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1),
                name = PeqPacketCodec.truncateUtf8Bytes(s.name, 16).ifEmpty { "Slot ${idx + 1}" },
                linkedStereo = s.linkedStereo,
                preampDb = (if (s.preampDb.isFinite()) s.preampDb else 0.0f)
                    .coerceIn(DspDefaults.MIN_PREAMP_DB, DspDefaults.MAX_PREAMP_DB),
                leftBands = safeLeft,
                rightBands = safeRight
            )
        }
        val payload = FullBackupJson(
            schema = SCHEMA_V1,
            version = 3,
            exportedAt = isoNow(),
            activeSlotIdx = activeSlotIdx.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1),
            global = BackupGlobalJson(
                mixer = mixer.sanitized(),
                dynamics = dynamics.clamped(),
                harmonics = harmonics.clamped(),
                dspPro = dspPro.clamped()
            ),
            slots = sanitizedSlots
        )
        return json.encodeToString(payload)
    }

    private fun normalizeCrossPlatformKeys(root: JsonElement): JsonElement {
        if (root !is JsonObject) return root
        val globalEl = root["global"] as? JsonObject ?: return root
        val globalMap = globalEl.toMutableMap()
        (globalEl["harmonics"] as? JsonObject)?.let { harm ->
            val m = harm.toMutableMap()
            if ("bassAmountPct" !in m && "bassAmount" in m) m["bassAmountPct"] = m.getValue("bassAmount")
            if ("bassFreqHz" !in m && "bassFreq" in m) m["bassFreqHz"] = m.getValue("bassFreq")
            if ("exciterAmountPct" !in m && "exciterAmount" in m) m["exciterAmountPct"] = m.getValue("exciterAmount")
            if ("exciterFreqHz" !in m && "exciterFreq" in m) m["exciterFreqHz"] = m.getValue("exciterFreq")
            globalMap["harmonics"] = JsonObject(m)
        }
        (globalEl["dspPro"] as? JsonObject)?.let { pro ->
            val m = pro.toMutableMap()
            if ("dynamicBassAmountPct" !in m && "dynamicBassAmount" in m) {
                m["dynamicBassAmountPct"] = m.getValue("dynamicBassAmount")
            }
            globalMap["dspPro"] = JsonObject(m)
        }
        val rootMap = root.toMutableMap()
        rootMap["global"] = JsonObject(globalMap)
        return JsonObject(rootMap)
    }

    fun decodeFullBackup(rawText: String): FullBackupJson {
        val parsed = json.decodeFromJsonElement<FullBackupJson>(
            normalizeCrossPlatformKeys(json.parseToJsonElement(rawText))
        )
        require(parsed.slots.isNotEmpty()) { "No valid preset slots found in backup file." }
        val sanitizedSlots = parsed.slots.take(DspDefaults.USER_SLOT_COUNT).mapIndexed { idx, s ->
            val safeLeft = s.leftBands.take(DspDefaults.MAX_BANDS).map { it.clamped() }
                .ifEmpty { DspDefaults.createDefaultBands(5) }
            val safeRight = s.rightBands.take(DspDefaults.MAX_BANDS).map { it.clamped() }
                .ifEmpty { safeLeft }
            BackupSlotJson(
                slotIdx = s.slotIdx.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1),
                name = PeqPacketCodec.truncateUtf8Bytes(s.name, 16).ifEmpty { "Slot ${idx + 1}" },
                linkedStereo = s.linkedStereo,
                preampDb = (if (s.preampDb.isFinite()) s.preampDb else 0.0f)
                    .coerceIn(DspDefaults.MIN_PREAMP_DB, DspDefaults.MAX_PREAMP_DB),
                leftBands = safeLeft,
                rightBands = safeRight
            )
        }
        return parsed.copy(
            activeSlotIdx = parsed.activeSlotIdx.coerceIn(0, DspDefaults.USER_SLOT_COUNT - 1),
            global = BackupGlobalJson(
                mixer = parsed.global.mixer?.sanitized(),
                dynamics = parsed.global.dynamics?.clamped(),
                harmonics = parsed.global.harmonics?.clamped(),
                dspPro = parsed.global.dspPro?.clamped()
            ),
            slots = sanitizedSlots
        )
    }
}
