package com.example.viewmodel

import android.app.Application
import android.net.Uri
import android.os.Process
import android.os.SystemClock
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.example.R
import com.example.io.SafFileBridge
import com.example.model.ConverterConfig
import com.example.model.ConverterMode
import com.example.model.EncodeStatus
import com.example.model.EncoderConfig
import com.example.model.EncodingProgress
import com.example.model.LogEntry
import com.example.model.MainUiState
import com.example.model.PsxFormat
import com.example.model.SpuLoopMode
import com.example.nativebridge.PsxAvEncCallback
import com.example.nativebridge.PsxAvEncNative
import com.example.service.EncodingForegroundService
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong

class MainViewModel(application: Application) : AndroidViewModel(application) {

    private val _uiState = MutableStateFlow(MainUiState())
    val uiState: StateFlow<MainUiState> = _uiState.asStateFlow()

    private val logIdCounter = AtomicLong(0L)
    private val pendingLogsLock = Any()
    private val pendingLogs = ArrayDeque<LogEntry>()
    private val localCancelFlag = AtomicBoolean(false)
    private var activeJob: Job? = null
    private var elapsedTimerJob: Job? = null
    private var lastUiProgressUpdateMs = 0L
    private var lastNotificationUpdateMs = 0L
    private var lastLogFlushMs = 0L

    private val timeFormat = SimpleDateFormat("HH:mm:ss", Locale.US)

    init {
        val info = PsxAvEncNative.getLibraryInfoSafe()
        if (info != null) {
            appendLog(PsxAvEncNative.LOG_INFO, "Loaded native engine: $info")
        } else {
            appendLog(
                PsxAvEncNative.LOG_WARN,
                "Native library libpsxavenc.so not loaded (${PsxAvEncNative.loadError ?: "missing binary"}). " +
                    "Run ./scripts/build_ffmpeg_android.sh and rebuild with Android NDK.",
            )
        }
    }

    // =========================================================================
    // Encoder Tab Selection & Configuration
    // =========================================================================

    fun onInputFileSelected(uri: Uri) {
        viewModelScope.launch {
            val selection = withContext(Dispatchers.IO) {
                SafFileBridge.querySelection(getApplication<Application>().contentResolver, uri)
            }
            _uiState.update { it.copy(inputFile = selection) }
            appendLog(
                PsxAvEncNative.LOG_INFO,
                "Selected encoder input: ${selection.displayName}" +
                    (selection.sizeBytes?.let { " (${formatBytes(it)})" } ?: ""),
            )
        }
    }

    fun onOutputFileSelected(uri: Uri) {
        viewModelScope.launch {
            val selection = withContext(Dispatchers.IO) {
                SafFileBridge.querySelection(getApplication<Application>().contentResolver, uri)
            }
            _uiState.update { it.copy(outputFile = selection) }
            appendLog(PsxAvEncNative.LOG_INFO, "Selected encoder output: ${selection.displayName}")
        }
    }

    fun updateFormat(format: PsxFormat) {
        _uiState.update { state ->
            val prev = state.config
            val extChanged = prev.format.defaultExtension != format.defaultExtension
            val adjusted = when {
                format.isXaAudio -> prev.copy(
                    format = format,
                    frequency = if (prev.frequency == 18900 || prev.frequency == 37800) prev.frequency else 37800,
                    channels = prev.channels.coerceIn(1, 2),
                    bitsPerSample = if (prev.bitsPerSample == 8) 8 else 4,
                    alignment = 2048,
                )

                format.isSpuAudio && !format.isInterleavedSpu -> prev.copy(
                    format = format,
                    bitsPerSample = 4,
                    channels = 1,
                    frequency = if (prev.frequency == 37800) 22050 else prev.frequency,
                    alignment = if (!prev.format.isSpuAudio || prev.format.isInterleavedSpu || prev.alignment >= 2048) 64 else prev.alignment,
                )

                format.isInterleavedSpu -> prev.copy(
                    format = format,
                    bitsPerSample = 4,
                    channels = prev.channels.coerceIn(2, 24),
                    frequency = if (prev.frequency == 37800) 44100 else prev.frequency,
                    interleave = if (prev.interleave < 16) 8192 else prev.interleave,
                    alignment = if (!prev.format.isInterleavedSpu) 2048 else prev.alignment,
                )

                format.isSbsVideo -> prev.copy(
                    format = format,
                    alignment = if (!prev.format.isSbsVideo) 8192 else prev.alignment,
                )

                else -> prev.copy(
                    format = format,
                    alignment = 2048,
                )
            }
            state.copy(
                config = adjusted,
                outputFile = if (extChanged) null else state.outputFile,
            )
        }
    }

    fun updateConfig(transform: (EncoderConfig) -> EncoderConfig) {
        _uiState.update { it.copy(config = transform(it.config)) }
    }

    fun suggestedOutputFileName(): String {
        val state = _uiState.value
        val base = state.inputFile?.displayName
            ?.substringBeforeLast('.')
            ?.ifBlank { "output" }
            ?: "output"
        return "$base.${state.config.format.defaultExtension}"
    }

    // =========================================================================
    // Converter Tab Selection & Configuration (.STR -> .AVI / .XA -> .WAV)
    // =========================================================================

    fun onConverterInputSelected(uri: Uri) {
        viewModelScope.launch {
            val selection = withContext(Dispatchers.IO) {
                SafFileBridge.querySelection(getApplication<Application>().contentResolver, uri)
            }
            val lower = selection.displayName.lowercase(Locale.US)
            _uiState.update { state ->
                val detectedMode = when {
                    lower.endsWith(".xa") || lower.endsWith(".vag") || lower.endsWith(".spu") ->
                        ConverterMode.XA_TO_WAV
                    lower.endsWith(".str") || lower.endsWith(".sbs") ->
                        ConverterMode.STR_TO_AVI
                    else -> state.converterConfig.mode
                }
                val modeChanged = detectedMode != state.converterConfig.mode
                state.copy(
                    converterInputFile = selection,
                    converterConfig = state.converterConfig.copy(mode = detectedMode),
                    converterOutputFile = if (modeChanged) null else state.converterOutputFile,
                )
            }
            appendLog(
                PsxAvEncNative.LOG_INFO,
                "Selected converter input: ${selection.displayName}" +
                    (selection.sizeBytes?.let { " (${formatBytes(it)})" } ?: ""),
            )
        }
    }

    fun onConverterOutputSelected(uri: Uri) {
        viewModelScope.launch {
            val selection = withContext(Dispatchers.IO) {
                SafFileBridge.querySelection(getApplication<Application>().contentResolver, uri)
            }
            _uiState.update { it.copy(converterOutputFile = selection) }
            appendLog(PsxAvEncNative.LOG_INFO, "Selected converter output: ${selection.displayName}")
        }
    }

    fun updateConverterMode(mode: ConverterMode) {
        _uiState.update { state ->
            val changed = state.converterConfig.mode != mode
            state.copy(
                converterConfig = state.converterConfig.copy(mode = mode),
                converterOutputFile = if (changed) null else state.converterOutputFile,
            )
        }
    }

    fun updateConverterConfig(transform: (ConverterConfig) -> ConverterConfig) {
        _uiState.update { it.copy(converterConfig = transform(it.converterConfig)) }
    }

    fun suggestedConverterOutputFileName(): String {
        val state = _uiState.value
        val base = state.converterInputFile?.displayName
            ?.substringBeforeLast('.')
            ?.ifBlank { "converted" }
            ?: "converted"
        return "$base.${state.converterConfig.mode.outputExtension}"
    }

    // =========================================================================
    // Logs & Cancellation
    // =========================================================================

    fun clearLogs() {
        synchronized(pendingLogsLock) {
            pendingLogs.clear()
        }
        _uiState.update { it.copy(logs = emptyList()) }
    }

    fun exportLogsText(): String {
        return _uiState.value.logs.joinToString("\n") { entry ->
            val tag = when (entry.level) {
                PsxAvEncNative.LOG_ERROR -> "ERR"
                PsxAvEncNative.LOG_WARN -> "WRN"
                PsxAvEncNative.LOG_DEBUG -> "DBG"
                else -> "INF"
            }
            "${entry.timestamp} [$tag] ${entry.message}"
        }
    }

    fun cancelActiveJob() {
        if (!_uiState.value.status.isActive) return
        localCancelFlag.set(true)
        if (PsxAvEncNative.isLoaded) {
            PsxAvEncNative.nativeRequestCancel()
        }
        appendLog(PsxAvEncNative.LOG_WARN, "Cancellation signal sent to native C loop…")
    }

    // Backwards-compatible alias
    fun cancelEncoding() = cancelActiveJob()

    // =========================================================================
    // Native Encode Pipeline (MP4/WAV -> PS1 Formats)
    // =========================================================================

    fun startEncoding() {
        val state = _uiState.value
        if (state.status.isActive) return

        if (!PsxAvEncNative.isLoaded) {
            val err = "Cannot encode: libpsxavenc.so is not packaged in this APK. " +
                "Run ./scripts/build_ffmpeg_android.sh and build with Android NDK."
            appendLog(PsxAvEncNative.LOG_ERROR, err)
            _uiState.update { it.copy(status = EncodeStatus.Error(err)) }
            return
        }

        val input = state.inputFile
        val output = state.outputFile
        if (input == null || output == null) {
            val err = "Select both an input media file and an output destination first."
            appendLog(PsxAvEncNative.LOG_ERROR, err)
            _uiState.update { it.copy(status = EncodeStatus.Error(err, PsxAvEncNative.STATUS_ERR_ARGS)) }
            return
        }

        val validationError = state.config.validate()
        if (validationError != null) {
            appendLog(PsxAvEncNative.LOG_ERROR, "Invalid parameters: $validationError")
            _uiState.update { it.copy(status = EncodeStatus.Error(validationError, PsxAvEncNative.STATUS_ERR_ARGS)) }
            return
        }

        val config = state.config
        val videoBadge = if (config.format.hasVideo) {
            val qualPart = if (!config.format.isSbsVideo) " / ${config.videoQuality.label}" else ""
            " [${config.videoCodec.label}$qualPart]"
        } else {
            ""
        }
        appendLog(
            PsxAvEncNative.LOG_INFO,
            "Starting encode$videoBadge: ${config.toCliPreview(input.displayName, output.displayName)}",
        )

        val nativeLoop = config.format.isSpuAudio &&
            (config.spuLoopMode == SpuLoopMode.MANUAL || config.spuLoopMode == SpuLoopMode.END_ONLY)
        val nativeLoopPointMs = if (config.format.isSpuAudio && config.spuLoopMode == SpuLoopMode.MANUAL) {
            config.loopPointMs.coerceAtLeast(0)
        } else {
            -1
        }
        val nativeDisableLoop = config.format.isSpuAudio &&
            (config.spuLoopMode == SpuLoopMode.END_ONLY || config.spuLoopMode == SpuLoopMode.DISABLED)

        launchNativePipeline(
            jobLabel = "Encode (${config.format.label})",
            notifTitle = getApplication<Application>().getString(R.string.notif_title_encoding),
            inputUri = input.uri,
            inputDisplayName = input.displayName,
            outputUri = output.uri,
            outputDisplayName = output.displayName,
            outputExtension = config.format.defaultExtension,
            outputMimeType = config.format.mimeType,
            runningSummary = "Encoding ${config.format.label}…",
        ) { stagedInput, stagedOutput, nativeCallback ->
            PsxAvEncNative.nativeEncode(
                inputPath = stagedInput.absolutePath,
                outputPath = stagedOutput.absolutePath,
                formatName = config.format.cliName,
                quiet = config.quiet,
                fileNumber = config.fileNumber,
                channelNumber = config.channelNumber,
                cdSpeed = config.cdSpeed,
                channels = config.channels,
                frequency = config.frequency,
                bitsPerSample = config.bitsPerSample,
                interleave = if (config.format.isInterleavedSpu) config.interleave else 0,
                alignment = config.alignment,
                loop = nativeLoop,
                videoWidth = config.videoWidth,
                videoHeight = config.videoHeight,
                videoFpsNum = config.videoFpsNum,
                videoFpsDen = config.videoFpsDen,
                ignoreAspectRatio = config.ignoreAspectRatio,
                videoQuality = config.videoQuality.nativeMode,
                videoCodec = config.videoCodec.nativeMode,
                strVideoId = config.strVideoId,
                trailingAudio = config.trailingAudio && config.format.hasAudio,
                loopPointMs = nativeLoopPointMs,
                disableLoop = nativeDisableLoop,
                noLeadingDummy = config.noLeadingDummy && config.format.isSpuAudio,
                swresampleOptions = config.swresampleOptions.trim().ifEmpty { null },
                swscaleOptions = config.swscaleOptions.trim().ifEmpty { null },
                callback = nativeCallback,
            )
        }
    }

    // =========================================================================
    // Native Converter Pipeline (.STR -> .AVI / .XA -> .WAV)
    // =========================================================================

    fun startConverting() {
        val state = _uiState.value
        if (state.status.isActive) return

        if (!PsxAvEncNative.isLoaded) {
            val err = "Cannot convert: libpsxavenc.so is not loaded in this APK."
            appendLog(PsxAvEncNative.LOG_ERROR, err)
            _uiState.update { it.copy(status = EncodeStatus.Error(err)) }
            return
        }

        val input = state.converterInputFile
        val output = state.converterOutputFile
        if (input == null || output == null) {
            val err = "Select both a source PS1 file and an output destination first."
            appendLog(PsxAvEncNative.LOG_ERROR, err)
            _uiState.update { it.copy(status = EncodeStatus.Error(err, PsxAvEncNative.STATUS_ERR_ARGS)) }
            return
        }

        val cfg = state.converterConfig
        val validationError = cfg.validate()
        if (validationError != null) {
            appendLog(PsxAvEncNative.LOG_ERROR, "Invalid converter parameters: $validationError")
            _uiState.update { it.copy(status = EncodeStatus.Error(validationError, PsxAvEncNative.STATUS_ERR_ARGS)) }
            return
        }

        appendLog(
            PsxAvEncNative.LOG_INFO,
            "Starting ${cfg.mode.shortBadge}: ${input.displayName} -> ${output.displayName}",
        )

        launchNativePipeline(
            jobLabel = cfg.mode.shortBadge,
            notifTitle = getApplication<Application>().getString(R.string.notif_title_converting),
            inputUri = input.uri,
            inputDisplayName = input.displayName,
            outputUri = output.uri,
            outputDisplayName = output.displayName,
            outputExtension = cfg.mode.outputExtension,
            outputMimeType = cfg.mode.outputMimeType,
            runningSummary = "Converting ${cfg.mode.shortBadge}…",
        ) { stagedInput, stagedOutput, nativeCallback ->
            when (cfg.mode) {
                ConverterMode.STR_TO_AVI -> PsxAvEncNative.nativeConvertStrToAvi(
                    inputPath = stagedInput.absolutePath,
                    outputPath = stagedOutput.absolutePath,
                    videoCodecMode = cfg.aviCodec.nativeMode,
                    quality = cfg.aviQuality,
                    includeAudio = cfg.includeAudioInAvi,
                    overrideFps = cfg.overrideFps,
                    audioSampleRate = cfg.audioSampleRate,
                    callback = nativeCallback,
                )

                ConverterMode.XA_TO_WAV -> PsxAvEncNative.nativeConvertXaToWav(
                    inputPath = stagedInput.absolutePath,
                    outputPath = stagedOutput.absolutePath,
                    targetFileNum = if (cfg.xaAutoDetectStream) -1 else cfg.xaFileNumber,
                    targetChannelNum = if (cfg.xaAutoDetectStream) -1 else cfg.xaChannelNumber,
                    targetSampleRate = cfg.audioSampleRate,
                    bitsPerSample = cfg.wavBitDepth,
                    callback = nativeCallback,
                )
            }
        }
    }

    // =========================================================================
    // Shared Native Job Runner (SAF Staging + JNI Callbacks + Cleanup)
    // =========================================================================

    private fun launchNativePipeline(
        jobLabel: String,
        notifTitle: String,
        inputUri: Uri,
        inputDisplayName: String,
        outputUri: Uri,
        outputDisplayName: String,
        outputExtension: String,
        outputMimeType: String,
        runningSummary: String,
        nativeBlock: (File, File, PsxAvEncCallback) -> Int,
    ) {
        localCancelFlag.set(false)
        PsxAvEncNative.nativeResetCancel()

        val appContext = getApplication<Application>().applicationContext
        val startTimeMs = SystemClock.elapsedRealtime()
        lastUiProgressUpdateMs = 0L
        lastNotificationUpdateMs = 0L

        _uiState.update {
            it.copy(
                activeJobLabel = jobLabel,
                status = EncodeStatus.StagingInput,
                progress = EncodingProgress(percentage = -1f, elapsedMs = 0L),
            )
        }

        startElapsedTicker(startTimeMs)

        activeJob = viewModelScope.launch(Dispatchers.IO) {
            var stagedInputFile: File? = null
            var stagedOutputFile: File? = null

            try {
                EncodingForegroundService.start(
                    context = appContext,
                    summary = "Staging $inputDisplayName…",
                    title = notifTitle,
                )

                stagedInputFile = SafFileBridge.stageInputUriToCache(
                    context = appContext,
                    inputUri = inputUri,
                    displayName = inputDisplayName,
                    cancelFlag = localCancelFlag,
                    onBytesCopied = { /* staged input copy */ },
                )

                if (localCancelFlag.get()) {
                    throw SafFileBridge.InterruptedIOException("Cancelled before native processing")
                }

                stagedOutputFile = SafFileBridge.createStagedOutputFile(
                    context = appContext,
                    extension = outputExtension,
                )

                _uiState.update { it.copy(status = EncodeStatus.Encoding) }
                EncodingForegroundService.updateProgress(appContext, runningSummary, -1f)

                val nativeCallback = object : PsxAvEncCallback {
                    override fun onProgress(
                        currentFrame: Long,
                        totalFrames: Long,
                        currentPtsUs: Long,
                        totalDurationUs: Long,
                        bytesWritten: Long,
                        percentage: Float,
                        avgQuantScale: Double,
                        encodingSpeed: Double,
                    ) {
                        val now = SystemClock.elapsedRealtime()
                        val elapsed = now - startTimeMs

                        // Throttle Compose UI updates to ~15 fps max to eliminate UI lag during fast native loops
                        if (now - lastUiProgressUpdateMs >= 66L || percentage >= 100f || currentFrame <= 1L) {
                            lastUiProgressUpdateMs = now
                            _uiState.update { current ->
                                current.copy(
                                    progress = EncodingProgress(
                                        currentFrame = currentFrame,
                                        totalFrames = totalFrames,
                                        currentPtsUs = currentPtsUs,
                                        totalDurationUs = totalDurationUs,
                                        bytesWritten = bytesWritten,
                                        percentage = percentage,
                                        avgQuantScale = avgQuantScale,
                                        encodingSpeed = encodingSpeed,
                                        elapsedMs = elapsed,
                                    ),
                                )
                            }
                        }

                        if (now - lastNotificationUpdateMs >= 450L || percentage >= 100f) {
                            lastNotificationUpdateMs = now
                            val pctText = if (percentage >= 0f) {
                                String.format(Locale.US, "%.1f%%", percentage)
                            } else {
                                "Unit $currentFrame"
                            }
                            EncodingForegroundService.updateProgress(
                                appContext,
                                "$pctText • ${formatBytes(bytesWritten)}",
                                percentage,
                            )
                        }
                    }

                    override fun onLog(level: Int, message: String) {
                        appendLog(level, message)
                    }
                }

                // Slightly lower worker priority so Compose UI & RenderThread stay freeze-free during heavy encode
                val prevPriority = try {
                    val current = Process.getThreadPriority(Process.myTid())
                    Process.setThreadPriority(Process.THREAD_PRIORITY_DEFAULT + 6)
                    current
                } catch (_: Throwable) {
                    null
                }
                val nativeResult = try {
                    nativeBlock(stagedInputFile, stagedOutputFile, nativeCallback)
                } finally {
                    if (prevPriority != null) {
                        try {
                            Process.setThreadPriority(prevPriority)
                        } catch (_: Throwable) {
                            // Ignore priority restore failure on non-Android JVM unit tests
                        }
                    }
                    flushPendingLogs()
                }

                when (nativeResult) {
                    PsxAvEncNative.STATUS_OK -> {
                        _uiState.update { it.copy(status = EncodeStatus.WritingOutput) }
                        EncodingForegroundService.updateProgress(
                            appContext,
                            "Saving to $outputDisplayName…",
                            100f,
                        )

                        val finalBytes = SafFileBridge.copyOutputToSafUri(
                            context = appContext,
                            sourceFile = stagedOutputFile,
                            outputUri = outputUri,
                            cancelFlag = localCancelFlag,
                        )
                        val totalElapsed = SystemClock.elapsedRealtime() - startTimeMs
                        appendLog(
                            PsxAvEncNative.LOG_INFO,
                            "Saved ${formatBytes(finalBytes)} to $outputDisplayName in ${formatDuration(totalElapsed)}.",
                        )
                        _uiState.update { current ->
                            current.copy(
                                status = EncodeStatus.Completed(
                                    totalBytes = finalBytes,
                                    elapsedMs = totalElapsed,
                                    outputUri = outputUri,
                                    outputMimeType = outputMimeType,
                                    outputName = outputDisplayName,
                                ),
                                progress = current.progress.copy(
                                    bytesWritten = finalBytes,
                                    percentage = 100f,
                                    elapsedMs = totalElapsed,
                                ),
                            )
                        }
                    }

                    PsxAvEncNative.STATUS_ERR_CANCELLED -> {
                        appendLog(PsxAvEncNative.LOG_WARN, "Native job stopped cleanly after cancellation.")
                        _uiState.update { it.copy(status = EncodeStatus.Cancelled) }
                    }

                    else -> {
                        val msg = "Native engine exited with code $nativeResult. Check console log above for details."
                        appendLog(PsxAvEncNative.LOG_ERROR, msg)
                        _uiState.update { it.copy(status = EncodeStatus.Error(msg, nativeResult)) }
                    }
                }
            } catch (e: SafFileBridge.InterruptedIOException) {
                appendLog(PsxAvEncNative.LOG_WARN, e.message ?: "Operation cancelled.")
                _uiState.update { it.copy(status = EncodeStatus.Cancelled) }
            } catch (e: Exception) {
                val msg = e.message ?: "Unexpected I/O error during processing"
                appendLog(PsxAvEncNative.LOG_ERROR, msg)
                _uiState.update { it.copy(status = EncodeStatus.Error(msg)) }
            } finally {
                stopElapsedTicker()
                SafFileBridge.cleanupStagedFiles(stagedInputFile, stagedOutputFile)
                EncodingForegroundService.stop(appContext)
            }
        }
    }

    private fun startElapsedTicker(startTimeMs: Long) {
        stopElapsedTicker()
        elapsedTimerJob = viewModelScope.launch {
            while (isActive) {
                delay(200L)
                flushPendingLogs()
                val elapsed = SystemClock.elapsedRealtime() - startTimeMs
                _uiState.update { state ->
                    if (state.status.isActive) {
                        state.copy(progress = state.progress.copy(elapsedMs = elapsed))
                    } else {
                        state
                    }
                }
            }
        }
    }

    private fun stopElapsedTicker() {
        elapsedTimerJob?.cancel()
        elapsedTimerJob = null
    }

    private fun appendLog(level: Int, message: String) {
        val trimmed = message.trim()
        if (trimmed.isEmpty()) return
        val entry = LogEntry(
            id = logIdCounter.incrementAndGet(),
            timestamp = synchronized(timeFormat) { timeFormat.format(Date()) },
            level = level,
            message = trimmed,
        )
        val shouldFlushNow: Boolean
        synchronized(pendingLogsLock) {
            if (pendingLogs.size >= MAX_LOG_LINES) {
                pendingLogs.removeFirst()
            }
            pendingLogs.addLast(entry)
            val now = SystemClock.elapsedRealtime()
            shouldFlushNow = !_uiState.value.status.isActive || (now - lastLogFlushMs >= 150L)
        }
        if (shouldFlushNow) {
            flushPendingLogs()
        }
    }

    private fun flushPendingLogs() {
        val drained: List<LogEntry>
        synchronized(pendingLogsLock) {
            if (pendingLogs.isEmpty()) return
            drained = pendingLogs.toList()
            pendingLogs.clear()
            lastLogFlushMs = SystemClock.elapsedRealtime()
        }
        _uiState.update { state ->
            val combinedSize = state.logs.size + drained.size
            val updated = if (combinedSize > MAX_LOG_LINES) {
                val overflow = combinedSize - MAX_LOG_LINES
                if (overflow >= state.logs.size) {
                    drained.takeLast(MAX_LOG_LINES)
                } else {
                    state.logs.drop(overflow) + drained
                }
            } else {
                state.logs + drained
            }
            state.copy(logs = updated)
        }
    }

    override fun onCleared() {
        if (_uiState.value.status.isActive) {
            cancelActiveJob()
        }
        stopElapsedTicker()
        SafFileBridge.cleanupAllCache(getApplication())
        super.onCleared()
    }

    companion object {
        private const val MAX_LOG_LINES = 500

        fun formatBytes(bytes: Long): String {
            if (bytes < 1024L) return "$bytes B"
            val kb = bytes / 1024.0
            if (kb < 1024.0) return String.format(Locale.US, "%.1f KB", kb)
            val mb = kb / 1024.0
            if (mb < 1024.0) return String.format(Locale.US, "%.2f MB", mb)
            val gb = mb / 1024.0
            return String.format(Locale.US, "%.2f GB", gb)
        }

        fun formatDuration(ms: Long): String {
            val totalSeconds = (ms / 1000L).coerceAtLeast(0L)
            val hours = totalSeconds / 3600L
            val minutes = (totalSeconds % 3600L) / 60L
            val seconds = totalSeconds % 60L
            return if (hours > 0L) {
                String.format(Locale.US, "%d:%02d:%02d", hours, minutes, seconds)
            } else {
                String.format(Locale.US, "%02d:%02d", minutes, seconds)
            }
        }
    }
}
