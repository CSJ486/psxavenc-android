package com.example.nativebridge

import com.example.jpsxdec.JpsxdecEngineRunner
import com.example.model.PsxEngine

/**
 * Pure-Java engine bridge for the jPSXdec engine ([PsxEngine.JPSXDEC]).
 * Executes MDEC BS v2/v3/v3dc video encoding and XA/SPU ADPCM audio encoding
 * in 100% pure Java without JNI or native C calls.
 */
object JpsxdecJavaBridge : IPsxAvEncBridge {
    private val runner = JpsxdecEngineRunner()

    override val engine: PsxEngine = PsxEngine.JPSXDEC
    override val isLoaded: Boolean = true
    override val loadError: String? = null

    override fun getLibraryInfo(): String = runner.libraryInfo

    override fun nativeRequestCancel() {
        runner.requestCancel()
    }

    override fun nativeResetCancel() {
        runner.resetCancel()
    }

    override fun nativeEncode(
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
    ): Int {
        return runner.encode(
            inputPath,
            outputPath,
            formatName,
            quiet,
            fileNumber,
            channelNumber,
            cdSpeed,
            channels,
            frequency,
            bitsPerSample,
            interleave,
            alignment,
            loop,
            videoWidth,
            videoHeight,
            videoFpsNum,
            videoFpsDen,
            ignoreAspectRatio,
            videoQuality,
            videoCodec,
            strVideoId,
            trailingAudio,
            loopPointMs,
            disableLoop,
            noLeadingDummy,
            videoTune,
            maxThreads,
            callback,
        )
    }

    override fun nativeConvertStrToAvi(
        inputPath: String,
        outputPath: String,
        videoCodecMode: Int,
        quality: Int,
        includeAudio: Boolean,
        overrideFps: Int,
        audioSampleRate: Int,
        callback: PsxAvEncCallback?,
    ): Int {
        return if (PsxAvEncStandardBridge.isLoaded) {
            callback?.onLog(
                PsxAvEncNative.LOG_INFO,
                "Converting .STR → .AVI via standard converter pipeline…",
            )
            PsxAvEncStandardBridge.nativeConvertStrToAvi(
                inputPath,
                outputPath,
                videoCodecMode,
                quality,
                includeAudio,
                overrideFps,
                audioSampleRate,
                callback,
            )
        } else {
            callback?.onLog(
                PsxAvEncNative.LOG_ERROR,
                ".STR → .AVI conversion requires libpsxavenc.so native library.",
            )
            PsxAvEncNative.STATUS_ERR_ARGS
        }
    }

    override fun nativeConvertXaToWav(
        inputPath: String,
        outputPath: String,
        targetFileNum: Int,
        targetChannelNum: Int,
        targetSampleRate: Int,
        bitsPerSample: Int,
        callback: PsxAvEncCallback?,
    ): Int {
        return runner.convertXaToWav(
            inputPath,
            outputPath,
            targetFileNum,
            targetChannelNum,
            callback,
        )
    }
}
