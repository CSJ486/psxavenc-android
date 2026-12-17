package com.example.nativebridge

/**
 * Callback interface invoked directly from libpsxavenc.so (psxavenc_jni.c)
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
 * JNI bridge to libpsxavenc.so (PSXAVEnc Android NDK engine).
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

    private val ffmpegSharedLibs = listOf(
        "c++_shared",
        "avutil",
        "swresample",
        "swscale",
        "avcodec",
        "avformat",
        "ffmpeg",
    )

    val isLoaded: Boolean
    val loadError: String?

    init {
        var loaded = false
        var errorMessage: String? = null

        // Load FFmpeg shared dependencies in strict topological order (if built as shared .so).
        // If FFmpeg was linked statically into libpsxavenc.so, individual .so loads are skipped safely.
        for (lib in ffmpegSharedLibs) {
            try {
                System.loadLibrary(lib)
            } catch (_: UnsatisfiedLinkError) {
                // Continue; libpsxavenc load below will verify final link satisfaction.
            }
        }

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

    fun getLibraryInfoSafe(): String? {
        if (!isLoaded) return null
        return try {
            nativeGetLibraryInfo()
        } catch (_: UnsatisfiedLinkError) {
            null
        }
    }

    // Video STR quality presets (matching common.h)
    const val VIDEO_QUALITY_HIGH = 0
    const val VIDEO_QUALITY_MEDIUM = 1
    const val VIDEO_QUALITY_LOW = 2
    const val VIDEO_QUALITY_AUTO = 3

    // BS video codecs (matching common.h)
    const val BS_CODEC_V2 = 0
    const val BS_CODEC_V3 = 1
    const val BS_CODEC_V3DC = 2

    external fun nativeEncode(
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
        swresampleOptions: String?,
        swscaleOptions: String?,
        callback: PsxAvEncCallback?,
    ): Int

    // Video codec modes for .STR -> .AVI (matching psx_converter.h)
    const val AVI_CODEC_MJPEG = 0
    const val AVI_CODEC_MPEG4 = 1
    const val AVI_CODEC_FFV1 = 2

    external fun nativeConvertStrToAvi(
        inputPath: String,
        outputPath: String,
        videoCodecMode: Int,
        quality: Int,
        includeAudio: Boolean,
        overrideFps: Int,
        audioSampleRate: Int,
        callback: PsxAvEncCallback?,
    ): Int

    external fun nativeConvertXaToWav(
        inputPath: String,
        outputPath: String,
        targetFileNum: Int,
        targetChannelNum: Int,
        targetSampleRate: Int,
        bitsPerSample: Int,
        callback: PsxAvEncCallback?,
    ): Int

    external fun nativeRequestCancel()

    external fun nativeResetCancel()

    external fun nativeGetLibraryInfo(): String
}
