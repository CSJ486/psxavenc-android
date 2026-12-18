package com.example.model

import android.net.Uri
import com.example.nativebridge.PsxAvEncNative

/**
 * All 13 output formats supported by the PSXAVEnc native engine
 * (matching common.h NUM_FORMATS = 13).
 */
enum class PsxFormat(
    val cliName: String,
    val label: String,
    val description: String,
    val defaultExtension: String,
    val mimeType: String,
    val hasVideo: Boolean,
    val hasAudio: Boolean,
    val isXaAudio: Boolean,
    val isSpuAudio: Boolean,
    val isInterleavedSpu: Boolean,
    val isSbsVideo: Boolean,
    val sectorSpec: String,
) {
    STR2CD(
        cliName = "str2cd",
        label = "STR2CD",
        description = "HD whole-frame BS video + XA audio (2352B raw CD sectors)",
        defaultExtension = "str",
        mimeType = "application/octet-stream",
        hasVideo = true,
        hasAudio = true,
        isXaAudio = true,
        isSpuAudio = false,
        isInterleavedSpu = false,
        isSbsVideo = false,
        sectorSpec = "2352 B (HD)",
    ),
    STR2(
        cliName = "str2",
        label = "STR2",
        description = "HD whole-frame BS video + XA audio (2336B sectors)",
        defaultExtension = "str",
        mimeType = "application/octet-stream",
        hasVideo = true,
        hasAudio = true,
        isXaAudio = true,
        isSpuAudio = false,
        isInterleavedSpu = false,
        isSbsVideo = false,
        sectorSpec = "2336 B (HD)",
    ),
    STRCD(
        cliName = "strcd",
        label = "STRCD",
        description = "Standard CD bitrate-budget BS video + XA audio (2352B CD sectors)",
        defaultExtension = "str",
        mimeType = "application/octet-stream",
        hasVideo = true,
        hasAudio = true,
        isXaAudio = true,
        isSpuAudio = false,
        isInterleavedSpu = false,
        isSbsVideo = false,
        sectorSpec = "2352 B/sector",
    ),
    STR(
        cliName = "str",
        label = "STR",
        description = "Standard CD bitrate-budget BS video + XA audio (2336B sectors)",
        defaultExtension = "str",
        mimeType = "application/octet-stream",
        hasVideo = true,
        hasAudio = true,
        isXaAudio = true,
        isSpuAudio = false,
        isInterleavedSpu = false,
        isSbsVideo = false,
        sectorSpec = "2336 B/sector",
    ),
    STRV(
        cliName = "strv",
        label = "STRV",
        description = "BS video only in standard 2048B CD-ROM sectors (no audio)",
        defaultExtension = "str",
        mimeType = "application/octet-stream",
        hasVideo = true,
        hasAudio = false,
        isXaAudio = false,
        isSpuAudio = false,
        isInterleavedSpu = false,
        isSbsVideo = false,
        sectorSpec = "2048 B/sector",
    ),
    SBS2(
        cliName = "sbs2",
        label = "SBS2",
        description = "HD whole-frame concatenated BS video frames (no audio)",
        defaultExtension = "sbs",
        mimeType = "application/octet-stream",
        hasVideo = true,
        hasAudio = false,
        isXaAudio = false,
        isSpuAudio = false,
        isInterleavedSpu = false,
        isSbsVideo = true,
        sectorSpec = "HD aligned",
    ),
    SBS(
        cliName = "sbs",
        label = "SBS",
        description = "Standard bitrate-budget BS frames (System 573, no audio)",
        defaultExtension = "sbs",
        mimeType = "application/octet-stream",
        hasVideo = true,
        hasAudio = false,
        isXaAudio = false,
        isSpuAudio = false,
        isInterleavedSpu = false,
        isSbsVideo = true,
        sectorSpec = "Aligned frames",
    ),
    XACD(
        cliName = "xacd",
        label = "XACD",
        description = "XA-ADPCM audio only (2352B raw CD sectors)",
        defaultExtension = "xa",
        mimeType = "application/octet-stream",
        hasVideo = false,
        hasAudio = true,
        isXaAudio = true,
        isSpuAudio = false,
        isInterleavedSpu = false,
        isSbsVideo = false,
        sectorSpec = "2352 B/sector",
    ),
    XA(
        cliName = "xa",
        label = "XA",
        description = "XA-ADPCM audio only (2336B sectors)",
        defaultExtension = "xa",
        mimeType = "application/octet-stream",
        hasVideo = false,
        hasAudio = true,
        isXaAudio = true,
        isSpuAudio = false,
        isInterleavedSpu = false,
        isSbsVideo = false,
        sectorSpec = "2336 B/sector",
    ),
    VAG(
        cliName = "vag",
        label = "VAG",
        description = "Mono SPU-ADPCM with 48-byte .VAG header",
        defaultExtension = "vag",
        mimeType = "application/octet-stream",
        hasVideo = false,
        hasAudio = true,
        isXaAudio = false,
        isSpuAudio = true,
        isInterleavedSpu = false,
        isSbsVideo = false,
        sectorSpec = "Mono + 48B hdr",
    ),
    VAGI(
        cliName = "vagi",
        label = "VAGI",
        description = "Multi-channel interleaved SPU-ADPCM (.VAGi)",
        defaultExtension = "vag",
        mimeType = "application/octet-stream",
        hasVideo = false,
        hasAudio = true,
        isXaAudio = false,
        isSpuAudio = true,
        isInterleavedSpu = true,
        isSbsVideo = false,
        sectorSpec = "Interleaved",
    ),
    SPU(
        cliName = "spu",
        label = "SPU",
        description = "Raw headerless mono SPU-ADPCM data",
        defaultExtension = "spu",
        mimeType = "application/octet-stream",
        hasVideo = false,
        hasAudio = true,
        isXaAudio = false,
        isSpuAudio = true,
        isInterleavedSpu = false,
        isSbsVideo = false,
        sectorSpec = "Raw 16B blocks",
    ),
    SPUI(
        cliName = "spui",
        label = "SPUI",
        description = "Raw headerless interleaved SPU-ADPCM data",
        defaultExtension = "spu",
        mimeType = "application/octet-stream",
        hasVideo = false,
        hasAudio = true,
        isXaAudio = false,
        isSpuAudio = true,
        isInterleavedSpu = true,
        isSbsVideo = false,
        sectorSpec = "Raw interleaved",
    ),
    ;

    val isStrVideo: Boolean
        get() = hasVideo && !isSbsVideo

    val isHdWholeFrame: Boolean
        get() = this == STR2 || this == STR2CD || this == SBS2
}

data class ResolutionPreset(
    val label: String,
    val width: Int,
    val height: Int,
    val note: String,
)

val PSX_RESOLUTION_PRESETS = listOf(
    ResolutionPreset("320×240", 320, 240, "PS1 4:3 Standard"),
    ResolutionPreset("320×176", 320, 176, "PS1 16:9 Classic"),
    ResolutionPreset("512×288", 512, 288, "Enhanced SD"),
    ResolutionPreset("640×368", 640, 368, "High SD"),
    ResolutionPreset("720×416", 720, 416, "MDEC Safe Max"),
    ResolutionPreset("960×544", 960, 544, "HD Experimental"),
    ResolutionPreset("1280×768", 1280, 768, "Fork Max (HD)"),
)

data class FpsPreset(
    val label: String,
    val num: Int,
    val den: Int,
)

val PSX_FPS_PRESETS = listOf(
    FpsPreset("15", 15, 1),
    FpsPreset("24", 24, 1),
    FpsPreset("25", 25, 1),
    FpsPreset("29.97", 30000, 1001),
    FpsPreset("30", 30, 1),
    FpsPreset("60", 60, 1),
)

data class MediaFileSelection(
    val uri: Uri,
    val displayName: String,
    val sizeBytes: Long? = null,
)

enum class StrVideoQuality(
    val nativeMode: Int,
    val label: String,
    val subtitle: String,
) {
    AUTO(
        nativeMode = PsxAvEncNative.VIDEO_QUALITY_AUTO,
        label = "Auto",
        subtitle = "Smart VBR (q1–q4)",
    ),
    HIGH(
        nativeMode = PsxAvEncNative.VIDEO_QUALITY_HIGH,
        label = "High",
        subtitle = "Ultra Crisp (q1)",
    ),
    MEDIUM(
        nativeMode = PsxAvEncNative.VIDEO_QUALITY_MEDIUM,
        label = "Medium",
        subtitle = "Balanced (q2)",
    ),
    LOW(
        nativeMode = PsxAvEncNative.VIDEO_QUALITY_LOW,
        label = "Compact",
        subtitle = "Sharp Small (q3)",
    ),
}

enum class VideoTune(
    val nativeMode: Int,
    val label: String,
    val subtitle: String,
) {
    BALANCED(
        nativeMode = PsxAvEncNative.VIDEO_TUNE_BALANCED,
        label = "Balanced",
        subtitle = "Smart noise trim",
    ),
    CRISP(
        nativeMode = PsxAvEncNative.VIDEO_TUNE_CRISP,
        label = "Crisp",
        subtitle = "Max detail",
    ),
    COMPACT(
        nativeMode = PsxAvEncNative.VIDEO_TUNE_COMPACT,
        label = "Compact",
        subtitle = "Smallest MB size",
    ),
}

enum class BsVideoCodec(
    val nativeMode: Int,
    val cliName: String,
    val label: String,
    val subtitle: String,
) {
    V2(
        nativeMode = PsxAvEncNative.BS_CODEC_V2,
        cliName = "v2",
        label = "BS v2",
        subtitle = "All decoders",
    ),
    V3(
        nativeMode = PsxAvEncNative.BS_CODEC_V3,
        cliName = "v3",
        label = "BS v3",
        subtitle = "Smaller frames",
    ),
    V3DC(
        nativeMode = PsxAvEncNative.BS_CODEC_V3DC,
        cliName = "v3dc",
        label = "BS v3dc",
        subtitle = "Max ratio",
    ),
}

enum class SpuLoopMode(
    val label: String,
    val subtitle: String,
) {
    AUTO("Auto", "WAV/chapter cue"),
    MANUAL("Manual", "At -l ms"),
    END_ONLY("End (-L)", "Full loop"),
    DISABLED("None (-n)", "No loop"),
}

data class EncoderConfig(
    val format: PsxFormat = PsxFormat.STR2CD,
    val videoWidth: Int = 720,
    val videoHeight: Int = 416,
    val ignoreAspectRatio: Boolean = false,
    val videoFpsNum: Int = 15,
    val videoFpsDen: Int = 1,
    val cdSpeed: Int = 2,
    val videoQuality: StrVideoQuality = StrVideoQuality.HIGH,
    val videoCodec: BsVideoCodec = BsVideoCodec.V2,
    val strVideoId: Int = 0x8001,
    val trailingAudio: Boolean = false,
    val frequency: Int = 37800,
    val bitsPerSample: Int = 4,
    val channels: Int = 2,
    val fileNumber: Int = 0,
    val channelNumber: Int = 0,
    val interleave: Int = 8192,
    val alignment: Int = 2048,
    val spuLoopMode: SpuLoopMode = SpuLoopMode.AUTO,
    val loopPointMs: Int = 0,
    val noLeadingDummy: Boolean = false,
    val videoTune: VideoTune = VideoTune.BALANCED,
    val turboMultiCore: Boolean = true,
    val quiet: Boolean = false,
    val swresampleOptions: String = "",
    val swscaleOptions: String = "",
) {
    /**
     * Generates the exact equivalent psxavenc CLI invocation.
     */
    fun toCliPreview(inputName: String?, outputName: String?): String {
        val parts = mutableListOf("psxavenc")
        if (quiet) parts += "-q"
        parts += listOf("-t", format.cliName)

        if (format.isXaAudio) {
            parts += listOf("-f", frequency.toString())
            parts += listOf("-b", bitsPerSample.toString())
            parts += listOf("-c", channels.coerceIn(1, 2).toString())
            if (fileNumber != 0) parts += listOf("-F", fileNumber.toString())
            if (channelNumber != 0) parts += listOf("-C", channelNumber.toString())
        } else if (format.isSpuAudio) {
            parts += listOf("-f", frequency.toString())
            if (format.isInterleavedSpu) {
                parts += listOf("-c", channels.coerceIn(1, 24).toString())
                parts += listOf("-i", interleave.toString())
                parts += listOf("-a", alignment.toString())
            } else if (alignment != 64) {
                parts += listOf("-a", alignment.toString())
            }
            when (spuLoopMode) {
                SpuLoopMode.AUTO -> Unit
                SpuLoopMode.MANUAL -> parts += listOf("-l", loopPointMs.coerceAtLeast(0).toString())
                SpuLoopMode.END_ONLY -> parts += "-L"
                SpuLoopMode.DISABLED -> parts += "-n"
            }
            if (noLeadingDummy) parts += "-D"
        }

        if (format.hasVideo) {
            if (videoCodec != BsVideoCodec.V2) {
                parts += listOf("-v", videoCodec.cliName)
            }
            parts += listOf("-s", "${videoWidth}x${videoHeight}")
            if (ignoreAspectRatio) parts += "-I"
            val fpsStr = if (videoFpsDen == 1) "$videoFpsNum" else "$videoFpsNum/$videoFpsDen"
            parts += listOf("-r", fpsStr)
            if (!format.isSbsVideo) {
                parts += listOf("-x", cdSpeed.toString())
                if (strVideoId != 0x8001) {
                    parts += listOf("-T", "0x%04X".format(strVideoId and 0xFFFF))
                }
                if (trailingAudio && format.hasAudio) {
                    parts += "-X"
                }
            } else {
                parts += listOf("-a", alignment.toString())
            }
        }

        if (swresampleOptions.isNotBlank() && format.hasAudio) {
            parts += listOf("-R", swresampleOptions.trim())
        }
        if (swscaleOptions.isNotBlank() && format.hasVideo) {
            parts += listOf("-S", swscaleOptions.trim())
        }

        parts += inputName ?: "<input>"
        parts += outputName ?: "<output.${format.defaultExtension}>"
        return parts.joinToString(" ")
    }

    /**
     * Validates configuration against the exact rules in psxavenc.c before starting native work.
     */
    fun validate(): String? {
        if (format.isXaAudio) {
            if (frequency != 18900 && frequency != 37800) {
                return "XA-ADPCM sample rate must be 18900 or 37800 Hz."
            }
            if (bitsPerSample != 4 && bitsPerSample != 8) {
                return "XA-ADPCM bit depth must be 4 or 8."
            }
            if (channels !in 1..2) {
                return "XA-ADPCM supports 1 or 2 channels."
            }
            if (fileNumber !in 0..255) {
                return "XA file number (-F) must be 0–255."
            }
            if (channelNumber !in 0..31) {
                return "XA channel number (-C) must be 0–31."
            }
        }
        if (format.isSpuAudio) {
            if (frequency < 1000 || frequency > 192000) {
                return "SPU sample rate must be between 1000 and 192000 Hz."
            }
            if (!format.isInterleavedSpu && channels != 1) {
                return "Mono SPU/VAG requires exactly 1 channel."
            }
            if (format.isInterleavedSpu) {
                if (channels !in 1..24) {
                    return "Interleaved SPU/VAGi supports 1–24 channels."
                }
                if (interleave < 16) {
                    return "Interleave (-i) must be at least 16 bytes."
                }
            }
            if (alignment < 1) {
                return "Alignment (-a) must be at least 1 byte."
            }
            if (spuLoopMode == SpuLoopMode.MANUAL && loopPointMs < 0) {
                return "Manual loop point (-l) must be 0 ms or greater."
            }
        }
        if (format.hasVideo) {
            if (videoWidth !in 16..1280) {
                return "Video width must be 16–1280."
            }
            if (videoHeight !in 16..768) {
                return "Video height must be 16–768."
            }
            if (videoFpsDen <= 0) {
                return "FPS denominator must be positive."
            }
            val fps = videoFpsNum / videoFpsDen
            if (fps !in 1..60) {
                return "Frame rate (-r) must be between 1 and 60 fps."
            }
            if (!format.isSbsVideo) {
                if (cdSpeed !in 1..2) {
                    return "CD-ROM speed (-x) must be 1 or 2."
                }
                if (strVideoId !in 0..0xFFFF) {
                    return "STR video track ID (-T) must be 0x0000–0xFFFF."
                }
            }
            if (format.isSbsVideo && alignment < 256) {
                return "SBS frame size (-a) must be at least 256 bytes."
            }
        }
        return null
    }
}

sealed interface EncodeStatus {
    data object Idle : EncodeStatus
    data object StagingInput : EncodeStatus
    data object Encoding : EncodeStatus
    data object WritingOutput : EncodeStatus
    data class Completed(
        val totalBytes: Long,
        val elapsedMs: Long,
        val outputUri: Uri? = null,
        val outputMimeType: String = "*/*",
        val outputName: String? = null,
    ) : EncodeStatus
    data object Cancelled : EncodeStatus
    data class Error(val message: String, val code: Int = PsxAvEncNative.STATUS_ERR_ENCODE) : EncodeStatus

    val isActive: Boolean
        get() = this is StagingInput || this is Encoding || this is WritingOutput
}

data class EncodingProgress(
    val currentFrame: Long = 0L,
    val totalFrames: Long = 0L,
    val currentPtsUs: Long = -1L,
    val totalDurationUs: Long = -1L,
    val bytesWritten: Long = 0L,
    val percentage: Float = -1f, // -1f means honest indeterminate (unknown duration/frames)
    val avgQuantScale: Double = 0.0,
    val encodingSpeed: Double = 0.0,
    val encodingFps: Double = 0.0,
    val outputBitrateKbps: Double = 0.0,
    val elapsedMs: Long = 0L,
    val estimatedRemainingMs: Long = -1L,
)

enum class BatchItemStatus {
    PENDING,
    PROCESSING,
    COMPLETED,
    FAILED,
    CANCELLED,
}

data class BatchQueueItem(
    val id: Long,
    val input: MediaFileSelection,
    val status: BatchItemStatus = BatchItemStatus.PENDING,
    val outputName: String? = null,
    val outputBytes: Long? = null,
    val errorMessage: String? = null,
)

data class BatchOutputFolder(
    val treeUri: Uri,
    val displayName: String,
)

data class LogEntry(
    val id: Long,
    val timestamp: String,
    val level: Int,
    val message: String,
)

enum class ConverterMode(
    val label: String,
    val shortBadge: String,
    val description: String,
    val inputHint: String,
    val outputExtension: String,
    val outputMimeType: String,
) {
    STR_TO_AVI(
        label = ".STR → .AVI (Video)",
        shortBadge = "STR → AVI",
        description = "Decode PlayStation MDEC .STR video (retail & PSXAVEnc 2352B/2336B) + HQ resampled XA audio to AVI.",
        inputHint = "Tap to choose .STR video file",
        outputExtension = "avi",
        outputMimeType = "video/x-msvideo",
    ),
    XA_TO_WAV(
        label = ".XA → .WAV (Audio)",
        shortBadge = "XA → WAV",
        description = "Decode PlayStation CD-XA ADPCM audio (or .STR audio track) with Kaiser-sinc HQ resampling to PCM WAV.",
        inputHint = "Tap to choose .XA (or .STR) audio file",
        outputExtension = "wav",
        outputMimeType = "audio/wav",
    ),
}

enum class AviVideoCodec(
    val nativeMode: Int,
    val label: String,
    val subtitle: String,
) {
    MJPEG(PsxAvEncNative.AVI_CODEC_MJPEG, "MJPEG", "Fast, universal"),
    MPEG4(PsxAvEncNative.AVI_CODEC_MPEG4, "MPEG-4", "Smaller file"),
    FFV1(PsxAvEncNative.AVI_CODEC_FFV1, "FFV1", "Lossless pixels"),
}

data class ConverterConfig(
    val mode: ConverterMode = ConverterMode.STR_TO_AVI,
    val aviCodec: AviVideoCodec = AviVideoCodec.MJPEG,
    val aviQuality: Int = 3,
    val includeAudioInAvi: Boolean = true,
    val overrideFps: Int = 0, // 0 = auto-detect from stream
    val audioSampleRate: Int = 48000, // 48000 (HQ), 44100 (CD), or 0 (Native PS1 37.8/18.9 kHz)
    val wavBitDepth: Int = 16, // 16 or 24 bit PCM for WAV output
    val xaAutoDetectStream: Boolean = true,
    val xaFileNumber: Int = 0,
    val xaChannelNumber: Int = 0,
) {
    fun validate(): String? {
        if (audioSampleRate !in listOf(0, 44100, 48000)) {
            return "Audio output sample rate must be 48000, 44100, or Native (0)."
        }
        if (mode == ConverterMode.STR_TO_AVI) {
            if (aviQuality !in 2..15) return "AVI quality scale must be 2–15."
            if (overrideFps != 0 && overrideFps !in 1..60) return "FPS override must be 0 (Auto) or 1–60."
        } else {
            if (wavBitDepth != 16 && wavBitDepth != 24) {
                return "WAV bit depth must be 16 or 24 bit."
            }
            if (!xaAutoDetectStream) {
                if (xaFileNumber !in 0..255) return "XA file number must be 0–255."
                if (xaChannelNumber !in 0..31) return "XA channel number must be 0–31."
            }
        }
        return null
    }
}

/**
 * Encoder engine options:
 * 1. psxavenc (libpsxavenc.so) - WonderfulToolchain standard native engine
 * 2. psxavenc-hd (libpsxavenc_hd.so) - High-Definition MDEC whole-frame native engine
 * 3. jpsxdec (Pure Java) - Pure-Java MDEC/XA/SPU encoder engine ported from jPSXdec
 */
enum class PsxEngine(
    val id: String,
    val shortName: String,
    val libraryFileName: String,
    val displayName: String,
    val description: String,
) {
    PSXAVENC(
        id = "psxavenc",
        shortName = "psxavenc",
        libraryFileName = "libpsxavenc.so",
        displayName = "psxavenc (libpsxavenc.so)",
        description = "Standard upstream engine • libpsxavenc.so",
    ),
    PSXAVENC_HD(
        id = "psxavenc-hd",
        shortName = "psxavenc-hd",
        libraryFileName = "libpsxavenc_hd.so",
        displayName = "psxavenc-hd (libpsxavenc_hd.so)",
        description = "High-definition engine • libpsxavenc_hd.so",
    ),
    JPSXDEC(
        id = "jpsxdec",
        shortName = "jpsxdec",
        libraryFileName = "Pure Java",
        displayName = "jpsxdec (Pure Java)",
        description = "Pure Java MDEC/XA/SPU engine • Parallel FDCT",
    );

    companion object {
        fun fromId(id: String?): PsxEngine =
            entries.firstOrNull { it.id.equals(id, ignoreCase = true) } ?: PSXAVENC
    }
}

data class MainUiState(
    val inputFile: MediaFileSelection? = null,
    val outputFile: MediaFileSelection? = null,
    val config: EncoderConfig = EncoderConfig(),
    val selectedEngine: PsxEngine = PsxEngine.PSXAVENC,
    val batchQueue: List<BatchQueueItem> = emptyList(),
    val batchOutputFolder: BatchOutputFolder? = null,
    val batchActiveIndex: Int = -1,
    val converterInputFile: MediaFileSelection? = null,
    val converterOutputFile: MediaFileSelection? = null,
    val converterConfig: ConverterConfig = ConverterConfig(),
    val activeJobLabel: String = "Encode",
    val status: EncodeStatus = EncodeStatus.Idle,
    val progress: EncodingProgress = EncodingProgress(),
    val logs: List<LogEntry> = emptyList(),
    val isNativeLoaded: Boolean = PsxAvEncNative.isLoaded,
    val nativeLoadError: String? = PsxAvEncNative.loadError,
    val nativeLibraryInfo: String? = PsxAvEncNative.getLibraryInfoSafe(),
)

