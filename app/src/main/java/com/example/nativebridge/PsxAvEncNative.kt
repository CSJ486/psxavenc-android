package com.example.nativebridge

import com.example.model.PsxEngine

/**
 * Callback interface invoked directly from native engine loops
 * during actual decoding and MDEC/ADPCM encoding loops.
 */
interface PsxAvEncCallback {
    fun onProgress(
        currentFrame: Long,
        totalFrames: Long,
        currentPtsUs: Long,
        totalDurationUs: Long,
        bytesWritten: Long,
        percentage: Float,
        avgQuantScale: Double,
        encodingSpeed: Double,
    )

    fun onLog(level: Int, message: String)
}

/**
 * Common contract implemented by both native engine bridges:
 * 1. [PsxAvEncStandardBridge] -> libpsxavenc.so
 * 2. [PsxAvEncHdBridge] -> libpsxavenc_hd.so
 */
interface IPsxAvEncBridge {
    val engine: PsxEngine
    val isLoaded: Boolean
    val loadError: String?

    fun getLibraryInfo(): String?

    fun nativeRequestCancel()

    fun nativeResetCancel()

    fun nativeEncode(
        inputPath: String,
        outputPath: String,
        formatName: String,
        quiet: Boolean,
        fileNumber: Int,
        channelNumber: Int,
        cdSpeed: Int,
        channels: Int,
        frequency: Int,
        bitsPerSample: Int,
        interleave: Int,
        alignment: Int,
        loop: Boolean,
        videoWidth: Int,
        videoHeight: Int,
        videoFpsNum: Int,
        videoFpsDen: Int,
        ignoreAspectRatio: Boolean,
        videoQuality: Int,
        videoCodec: Int,
        strVideoId: Int,
        trailingAudio: Boolean,
        loopPointMs: Int,
        disableLoop: Boolean,
        noLeadingDummy: Boolean,
        videoTune: Int = PsxAvEncNative.VIDEO_TUNE_BALANCED,
        maxThreads: Int = 0,
        swresampleOptions: String?,
        swscaleOptions: String?,
        callback: PsxAvEncCallback?,
    ): Int

    fun nativeConvertStrToAvi(
        inputPath: String,
        outputPath: String,
        videoCodecMode: Int,
        quality: Int,
        includeAudio: Boolean,
        overrideFps: Int,
        audioSampleRate: Int,
        callback: PsxAvEncCallback?,
    ): Int

    fun nativeConvertXaToWav(
        inputPath: String,
        outputPath: String,
        targetFileNum: Int,
        targetChannelNum: Int,
        targetSampleRate: Int,
        bitsPerSample: Int,
        callback: PsxAvEncCallback?,
    ): Int
}

/**
 * Native bridge to libpsxavenc.so (WonderfulToolchain standard engine).
 */
object PsxAvEncStandardBridge : IPsxAvEncBridge {
    override val engine: PsxEngine = PsxEngine.PSXAVENC
    override val isLoaded: Boolean
    override val loadError: String?

    init {
        var loaded = false
        var errorMessage: String? = null
        try {
            System.loadLibrary("psxavenc")
            loaded = true
        } catch (e: UnsatisfiedLinkError) {
            loaded = false
            errorMessage = e.message ?: "Failed to load libpsxavenc.so"
        }
        isLoaded = loaded
        loadError = errorMessage
    }

    override fun getLibraryInfo(): String? {
        if (!isLoaded) return null
        return try {
            nativeGetLibraryInfo()
        } catch (_: UnsatisfiedLinkError) {
            null
        }
    }

    private external fun nativeGetLibraryInfo(): String
    override external fun nativeRequestCancel()
    override external fun nativeResetCancel()

    override external fun nativeEncode(
        inputPath: String,
        outputPath: String,
        formatName: String,
        quiet: Boolean,
        fileNumber: Int,
        channelNumber: Int,
        cdSpeed: Int,
        channels: Int,
        frequency: Int,
        bitsPerSample: Int,
        interleave: Int,
        alignment: Int,
        loop: Boolean,
        videoWidth: Int,
        videoHeight: Int,
        videoFpsNum: Int,
        videoFpsDen: Int,
        ignoreAspectRatio: Boolean,
        videoQuality: Int,
        videoCodec: Int,
        strVideoId: Int,
        trailingAudio: Boolean,
        loopPointMs: Int,
        disableLoop: Boolean,
        noLeadingDummy: Boolean,
        videoTune: Int,
        maxThreads: Int,
        swresampleOptions: String?,
        swscaleOptions: String?,
        callback: PsxAvEncCallback?,
    ): Int

    override external fun nativeConvertStrToAvi(
        inputPath: String,
        outputPath: String,
        videoCodecMode: Int,
        quality: Int,
        includeAudio: Boolean,
        overrideFps: Int,
        audioSampleRate: Int,
        callback: PsxAvEncCallback?,
    ): Int

    override external fun nativeConvertXaToWav(
        inputPath: String,
        outputPath: String,
        targetFileNum: Int,
        targetChannelNum: Int,
        targetSampleRate: Int,
        bitsPerSample: Int,
        callback: PsxAvEncCallback?,
    ): Int
}

/**
 * Native bridge to libpsxavenc_hd.so (psxavenc-hd High-Definition engine).
 */
object PsxAvEncHdBridge : IPsxAvEncBridge {
    override val engine: PsxEngine = PsxEngine.PSXAVENC_HD
    override val isLoaded: Boolean
    override val loadError: String?

    init {
        var loaded = false
        var errorMessage: String? = null
        try {
            System.loadLibrary("psxavenc_hd")
            loaded = true
        } catch (e: UnsatisfiedLinkError) {
            loaded = false
            errorMessage = e.message ?: "Failed to load libpsxavenc_hd.so"
        }
        isLoaded = loaded
        loadError = errorMessage
    }

    override fun getLibraryInfo(): String? {
        if (!isLoaded) return null
        return try {
            nativeGetLibraryInfo()
        } catch (_: UnsatisfiedLinkError) {
            null
        }
    }

    private external fun nativeGetLibraryInfo(): String
    override external fun nativeRequestCancel()
    override external fun nativeResetCancel()

    override external fun nativeEncode(
        inputPath: String,
        outputPath: String,
        formatName: String,
        quiet: Boolean,
        fileNumber: Int,
        channelNumber: Int,
        cdSpeed: Int,
        channels: Int,
        frequency: Int,
        bitsPerSample: Int,
        interleave: Int,
        alignment: Int,
        loop: Boolean,
        videoWidth: Int,
        videoHeight: Int,
        videoFpsNum: Int,
        videoFpsDen: Int,
        ignoreAspectRatio: Boolean,
        videoQuality: Int,
        videoCodec: Int,
        strVideoId: Int,
        trailingAudio: Boolean,
        loopPointMs: Int,
        disableLoop: Boolean,
        noLeadingDummy: Boolean,
        videoTune: Int,
        maxThreads: Int,
        swresampleOptions: String?,
        swscaleOptions: String?,
        callback: PsxAvEncCallback?,
    ): Int

    override external fun nativeConvertStrToAvi(
        inputPath: String,
        outputPath: String,
        videoCodecMode: Int,
        quality: Int,
        includeAudio: Boolean,
        overrideFps: Int,
        audioSampleRate: Int,
        callback: PsxAvEncCallback?,
    ): Int

    override external fun nativeConvertXaToWav(
        inputPath: String,
        outputPath: String,
        targetFileNum: Int,
        targetChannelNum: Int,
        targetSampleRate: Int,
        bitsPerSample: Int,
        callback: PsxAvEncCallback?,
    ): Int
}

/**
 * Master dispatcher object for native operations across both engines:
 * - [PsxEngine.PSXAVENC] -> libpsxavenc.so
 * - [PsxEngine.PSXAVENC_HD] -> libpsxavenc_hd.so
 */
object PsxAvEncNative {

    // Status codes matching app/src/main/cpp/psxavenc/common.h
    const val STATUS_OK = 0
    const val STATUS_ERR_ARGS = -1
    const val STATUS_ERR_INPUT = -2
    const val STATUS_ERR_OUTPUT = -3
    const val STATUS_ERR_ENCODE = -4
    const val STATUS_ERR_ALLOC = -5
    const val STATUS_ERR_CANCELLED = -6

    // Log levels matching app/src/main/cpp/psxavenc/common.h
    const val LOG_DEBUG = 0
    const val LOG_INFO = 1
    const val LOG_WARN = 2
    const val LOG_ERROR = 3

    // Video STR quality presets (matching common.h)
    const val VIDEO_QUALITY_HIGH = 0
    const val VIDEO_QUALITY_MEDIUM = 1
    const val VIDEO_QUALITY_LOW = 2
    const val VIDEO_QUALITY_AUTO = 3

    // Perceptual video tune modes (matching common.h)
    const val VIDEO_TUNE_BALANCED = 0
    const val VIDEO_TUNE_CRISP = 1
    const val VIDEO_TUNE_COMPACT = 2

    // BS video codecs (matching common.h)
    const val BS_CODEC_V2 = 0
    const val BS_CODEC_V3 = 1
    const val BS_CODEC_V3DC = 2

    // Video codec modes for .STR -> .AVI (matching psx_converter.h)
    const val AVI_CODEC_MJPEG = 0
    const val AVI_CODEC_MPEG4 = 1
    const val AVI_CODEC_FFV1 = 2

    private val ffmpegSharedLibs = listOf(
        "c++_shared",
        "avutil",
        "swresample",
        "swscale",
        "avcodec",
        "avformat",
        "ffmpeg",
    )

    init {
        // Preload shared FFmpeg dependencies
        for (lib in ffmpegSharedLibs) {
            try {
                System.loadLibrary(lib)
            } catch (_: UnsatisfiedLinkError) {
            }
        }
        // Force initialization of both engine singletons
        PsxAvEncStandardBridge.isLoaded
        PsxAvEncHdBridge.isLoaded
    }

    @Volatile
    var activeEngine: PsxEngine = PsxEngine.PSXAVENC

    fun getBridge(engine: PsxEngine = activeEngine): IPsxAvEncBridge = when (engine) {
        PsxEngine.PSXAVENC -> PsxAvEncStandardBridge
        PsxEngine.PSXAVENC_HD -> PsxAvEncHdBridge
        PsxEngine.JPSXDEC -> JpsxdecJavaBridge
    }

    val isLoaded: Boolean
        get() = getBridge().isLoaded

    val loadError: String?
        get() = getBridge().loadError

    fun getLibraryInfoSafe(): String? =
        getBridge().getLibraryInfo()

    fun getEngineLibraryInfo(engine: PsxEngine): String? =
        getBridge(engine).getLibraryInfo()

    fun isEngineLoaded(engine: PsxEngine): Boolean =
        getBridge(engine).isLoaded

    fun getEngineLoadError(engine: PsxEngine): String? =
        getBridge(engine).loadError

    fun nativeRequestCancel() {
        PsxAvEncStandardBridge.nativeRequestCancel()
        PsxAvEncHdBridge.nativeRequestCancel()
        JpsxdecJavaBridge.nativeRequestCancel()
    }

    fun nativeResetCancel() {
        PsxAvEncStandardBridge.nativeResetCancel()
        PsxAvEncHdBridge.nativeResetCancel()
        JpsxdecJavaBridge.nativeResetCancel()
    }

    fun nativeGetLibraryInfo(): String =
        getLibraryInfoSafe() ?: "psxavenc native library (offline)"

    fun nativeEncode(
        inputPath: String,
        outputPath: String,
        formatName: String,
        quiet: Boolean,
        fileNumber: Int,
        channelNumber: Int,
        cdSpeed: Int,
        channels: Int,
        frequency: Int,
        bitsPerSample: Int,
        interleave: Int,
        alignment: Int,
        loop: Boolean,
        videoWidth: Int,
        videoHeight: Int,
        videoFpsNum: Int,
        videoFpsDen: Int,
        ignoreAspectRatio: Boolean,
        videoQuality: Int,
        videoCodec: Int,
        strVideoId: Int,
        trailingAudio: Boolean,
        loopPointMs: Int,
        disableLoop: Boolean,
        noLeadingDummy: Boolean,
        videoTune: Int = VIDEO_TUNE_BALANCED,
        maxThreads: Int = 0,
        swresampleOptions: String?,
        swscaleOptions: String?,
        callback: PsxAvEncCallback?,
    ): Int {
        return getBridge().nativeEncode(
            inputPath, outputPath, formatName, quiet, fileNumber, channelNumber, cdSpeed,
            channels, frequency, bitsPerSample, interleave, alignment, loop,
            videoWidth, videoHeight, videoFpsNum, videoFpsDen, ignoreAspectRatio,
            videoQuality, videoCodec, strVideoId, trailingAudio, loopPointMs,
            disableLoop, noLeadingDummy, videoTune, maxThreads,
            swresampleOptions, swscaleOptions, callback,
        )
    }

    fun nativeConvertStrToAvi(
        inputPath: String,
        outputPath: String,
        videoCodecMode: Int,
        quality: Int,
        includeAudio: Boolean,
        overrideFps: Int,
        audioSampleRate: Int,
        callback: PsxAvEncCallback?,
    ): Int {
        return getBridge().nativeConvertStrToAvi(
            inputPath, outputPath, videoCodecMode, quality, includeAudio,
            overrideFps, audioSampleRate, callback
        )
    }

    fun nativeConvertXaToWav(
        inputPath: String,
        outputPath: String,
        targetFileNum: Int,
        targetChannelNum: Int,
        targetSampleRate: Int,
        bitsPerSample: Int,
        callback: PsxAvEncCallback?,
    ): Int {
        return getBridge().nativeConvertXaToWav(
            inputPath, outputPath, targetFileNum, targetChannelNum,
            targetSampleRate, bitsPerSample, callback
        )
    }
}
