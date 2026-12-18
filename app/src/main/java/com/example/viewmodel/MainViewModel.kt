package com.example.viewmodel

import android.app.Application
import android.net.Uri
import android.os.Process
import android.os.SystemClock
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.example.R
import com.example.io.SafFileBridge
import com.example.model.BatchItemStatus
import com.example.model.BatchOutputFolder
import com.example.model.BatchQueueItem
import com.example.model.ConverterConfig
import com.example.model.ConverterMode
import com.example.model.EncodeStatus
import com.example.model.EncoderConfig
import com.example.model.EncodingProgress
import com.example.model.LogEntry
import com.example.model.MainUiState
import com.example.model.PsxEngine
import com.example.model.PsxFormat
import com.example.model.SpuLoopMode
import com.example.model.StrVideoQuality
import com.example.model.VideoTune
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
    private val batchItemIdCounter = AtomicLong(0L)
    private val pendingLogsLock = Any()
    private val pendingLogs = ArrayDeque<LogEntry>()
    private val localCancelFlag = AtomicBoolean(false)
    private var activeJob: Job? = null
    private var elapsedTimerJob: Job? = null
    @Volatile
    private var lastNativeErrorMessage: String? = null
    private var encodingPhaseStartMs = 0L
    private var lastUiProgressUpdateMs = 0L
    private var lastNotificationUpdateMs = 0L
    private var lastLogFlushMs = 0L

    private val timeFormat = SimpleDateFormat("HH:mm:ss", Locale.US)

    init {
        val initialEngine = _uiState.value.selectedEngine
        PsxAvEncNative.activeEngine = initialEngine
        val info = PsxAvEncNative.getLibraryInfoSafe()
        if (info != null) {
            appendLog(PsxAvEncNative.LOG_INFO, "Loaded native engine: $info")
        } else {
            appendLog(
                PsxAvEncNative.LOG_WARN,
                "Engine ${initialEngine.displayName} not loaded (${PsxAvEncNative.loadError ?: "missing binary"}). " +
                    "Run ./scripts/build_ffmpeg_android.sh and rebuild with Android NDK.",
            )
        }
    }

    /**
     * Switch active native engine between psxavenc (libpsxavenc.so)
     * and psxavenc-hd (libpsxavenc_hd.so).
     */
    fun selectEngine(engine: PsxEngine) {
        if (_uiState.value.selectedEngine == engine) return
        PsxAvEncNative.activeEngine = engine
        val loaded = PsxAvEncNative.isLoaded
        val info = PsxAvEncNative.getLibraryInfoSafe()
        val err = PsxAvEncNative.loadError
        _uiState.update {
            it.copy(
                selectedEngine = engine,
                isNativeLoaded = loaded,
                nativeLibraryInfo = info,
                nativeLoadError = err,
            )
        }
        if (loaded && info != null) {
            appendLog(PsxAvEncNative.LOG_INFO, "Switched active engine to: ${engine.displayName}. $info")
        } else {
            appendLog(
                PsxAvEncNative.LOG_WARN,
                "Switched engine to: ${engine.displayName}, but library is not loaded (${err ?: "missing binary"}).",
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
            val (targetWidth, targetHeight) = adjustResolutionForFormat(prev, format)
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
                    videoWidth = targetWidth,
                    videoHeight = targetHeight,
                    alignment = if (!prev.format.isSbsVideo) 8192 else prev.alignment,
                )

                else -> prev.copy(
                    format = format,
                    videoWidth = targetWidth,
                    videoHeight = targetHeight,
                    alignment = 2048,
                )
            }
            state.copy(
                config = adjusted,
                outputFile = if (extChanged) null else state.outputFile,
            )
        }
    }

    // =========================================================================
    // Batch Queue Management (Encode Tab)
    // =========================================================================

    fun onBatchInputsAdded(uris: List<Uri>) {
        if (_uiState.value.status.isActive || uris.isEmpty()) return
        viewModelScope.launch {
            val resolver = getApplication<Application>().contentResolver
            val selections = withContext(Dispatchers.IO) {
                uris.map { uri -> SafFileBridge.querySelection(resolver, uri) }
            }
            var addedCount = 0
            _uiState.update { state ->
                val existingUris = state.batchQueue.map { it.input.uri }.toHashSet()
                val newItems = selections
                    .filter { existingUris.add(it.uri) }
                    .map { selection ->
                        addedCount++
                        BatchQueueItem(
                            id = batchItemIdCounter.incrementAndGet(),
                            input = selection,
                        )
                    }
                if (newItems.isEmpty()) state else state.copy(batchQueue = state.batchQueue + newItems)
            }
            if (addedCount > 0) {
                appendLog(PsxAvEncNative.LOG_INFO, "Added $addedCount file(s) to sequential batch queue.")
            }
        }
    }

    fun onBatchOutputFolderSelected(uri: Uri) {
        if (_uiState.value.status.isActive) return
        viewModelScope.launch {
            val appContext = getApplication<Application>().applicationContext
            val displayName = withContext(Dispatchers.IO) {
                SafFileBridge.takePersistableTreePermission(appContext, uri)
                SafFileBridge.queryTreeDisplayName(appContext.contentResolver, uri)
            }
            _uiState.update {
                it.copy(batchOutputFolder = BatchOutputFolder(treeUri = uri, displayName = displayName))
            }
            appendLog(PsxAvEncNative.LOG_INFO, "Selected batch output folder: $displayName")
        }
    }

    fun removeBatchItem(id: Long) {
        if (_uiState.value.status.isActive) return
        _uiState.update { state ->
            state.copy(
                batchQueue = state.batchQueue.filterNot { it.id == id },
                batchActiveIndex = -1,
            )
        }
    }

    fun clearBatchQueue() {
        if (_uiState.value.status.isActive) return
        _uiState.update { state ->
            state.copy(batchQueue = emptyList(), batchActiveIndex = -1)
        }
        appendLog(PsxAvEncNative.LOG_INFO, "Cleared batch queue.")
    }

    fun retryFailedOrCancelledBatchItems() {
        if (_uiState.value.status.isActive) return
        var resetCount = 0
        _uiState.update { state ->
            val updated = state.batchQueue.map { item ->
                if (item.status == BatchItemStatus.FAILED || item.status == BatchItemStatus.CANCELLED) {
                    resetCount++
                    item.copy(status = BatchItemStatus.PENDING, errorMessage = null)
                } else {
                    item
                }
            }
            state.copy(batchQueue = updated, batchActiveIndex = -1)
        }
        if (resetCount > 0) {
            appendLog(PsxAvEncNative.LOG_INFO, "Reset $resetCount failed/cancelled item(s) back to Pending.")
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
        val state = _uiState.value
        if (!state.status.isActive) return
        localCancelFlag.set(true)
        if (PsxAvEncNative.isLoaded) {
            PsxAvEncNative.nativeRequestCancel()
        }
        val targetLabel = if (state.selectedEngine == PsxEngine.JPSXDEC) "Java engine loop" else "native C loop"
        appendLog(PsxAvEncNative.LOG_WARN, "Cancellation signal sent to $targetLabel…")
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
            val err = "Cannot encode: ${state.selectedEngine.libraryFileName} is not available in this APK."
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
                videoTune = config.videoTune.nativeMode,
                maxThreads = if (config.turboMultiCore) 0 else 1,
                swresampleOptions = config.swresampleOptions.trim().ifEmpty { null },
                swscaleOptions = config.swscaleOptions.trim().ifEmpty { null },
                callback = nativeCallback,
            )
        }
    }

    fun startBatchEncoding() {
        val state = _uiState.value
        if (state.status.isActive) return

        if (!PsxAvEncNative.isLoaded) {
            val err = "Cannot encode batch: ${state.selectedEngine.libraryFileName} is not available in this APK."
            appendLog(PsxAvEncNative.LOG_ERROR, err)
            _uiState.update { it.copy(status = EncodeStatus.Error(err)) }
            return
        }

        val folder = state.batchOutputFolder
        if (folder == null) {
            val err = "Select a batch output folder before starting the queue."
            appendLog(PsxAvEncNative.LOG_ERROR, err)
            _uiState.update { it.copy(status = EncodeStatus.Error(err, PsxAvEncNative.STATUS_ERR_ARGS)) }
            return
        }

        val pendingCount = state.batchQueue.count { it.status == BatchItemStatus.PENDING }
        if (pendingCount == 0) {
            val err = "No pending files in batch queue. Add files to begin."
            appendLog(PsxAvEncNative.LOG_ERROR, err)
            _uiState.update { it.copy(status = EncodeStatus.Error(err, PsxAvEncNative.STATUS_ERR_ARGS)) }
            return
        }

        val config = state.config
        val validationError = config.validate()
        if (validationError != null) {
            appendLog(PsxAvEncNative.LOG_ERROR, "Invalid parameters: $validationError")
            _uiState.update { it.copy(status = EncodeStatus.Error(validationError, PsxAvEncNative.STATUS_ERR_ARGS)) }
            return
        }

        val nativeLoop = config.format.isSpuAudio &&
            (config.spuLoopMode == SpuLoopMode.MANUAL || config.spuLoopMode == SpuLoopMode.END_ONLY)
        val nativeLoopPointMs = if (config.format.isSpuAudio && config.spuLoopMode == SpuLoopMode.MANUAL) {
            config.loopPointMs.coerceAtLeast(0)
        } else {
            -1
        }
        val nativeDisableLoop = config.format.isSpuAudio &&
            (config.spuLoopMode == SpuLoopMode.END_ONLY || config.spuLoopMode == SpuLoopMode.DISABLED)

        localCancelFlag.set(false)
        PsxAvEncNative.activeEngine = state.selectedEngine
        PsxAvEncNative.nativeResetCancel()

        val appContext = getApplication<Application>().applicationContext
        val batchStartMs = SystemClock.elapsedRealtime()
        val notifTitle = getApplication<Application>().getString(R.string.notif_title_encoding)

        appendLog(
            PsxAvEncNative.LOG_INFO,
            "Starting sequential batch encode ($pendingCount file(s)) -> ${folder.displayName} [${config.format.label}]",
        )

        activeJob = viewModelScope.launch(Dispatchers.IO) {
            val usedOutputNames = state.batchQueue
                .mapNotNull { it.outputName?.lowercase(Locale.US) }
                .toMutableSet()
            var completedCount = 0
            var failedCount = 0
            var totalBytesWritten = 0L
            var lastCompletedUri: Uri? = null
            var lastCompletedName: String? = null
            var processedSoFar = 0

            try {
                EncodingForegroundService.start(
                    context = appContext,
                    summary = "Batch 1/$pendingCount (${config.format.label})…",
                    title = notifTitle,
                )

                val queueSnapshot = _uiState.value.batchQueue
                for ((index, item) in queueSnapshot.withIndex()) {
                    if (item.status != BatchItemStatus.PENDING) continue
                    if (localCancelFlag.get()) {
                        updateBatchItemStatus(item.id, BatchItemStatus.CANCELLED)
                        continue
                    }

                    processedSoFar++
                    val itemLabel = "Batch $processedSoFar/$pendingCount (${config.format.label})"
                    val itemStartMs = SystemClock.elapsedRealtime()
                    encodingPhaseStartMs = 0L
                    lastUiProgressUpdateMs = 0L
                    lastNotificationUpdateMs = 0L

                    _uiState.update { cur ->
                        cur.copy(
                            activeJobLabel = itemLabel,
                            batchActiveIndex = index,
                            status = EncodeStatus.StagingInput,
                            progress = EncodingProgress(percentage = -1f, elapsedMs = 0L),
                            batchQueue = cur.batchQueue.map {
                                if (it.id == item.id) it.copy(status = BatchItemStatus.PROCESSING, errorMessage = null) else it
                            },
                        )
                    }
                    startElapsedTicker(itemStartMs)
                    EncodingForegroundService.updateProgress(
                        appContext,
                        "$processedSoFar/$pendingCount • Staging ${item.input.displayName}…",
                        -1f,
                    )

                    var stagedInputFile: File? = null
                    var stagedOutputFile: File? = null
                    try {
                        stagedInputFile = SafFileBridge.stageInputUriToCache(
                            context = appContext,
                            inputUri = item.input.uri,
                            displayName = item.input.displayName,
                            cancelFlag = localCancelFlag,
                            onBytesCopied = { /* staged input copy */ },
                        )

                        if (localCancelFlag.get()) {
                            throw SafFileBridge.InterruptedIOException("Batch cancelled before encoding ${item.input.displayName}")
                        }

                        val plannedName = buildBatchOutputFileName(
                            inputDisplayName = item.input.displayName,
                            format = config.format,
                            existingNames = usedOutputNames,
                        )
                        val (destUri, actualName) = SafFileBridge.createOutputFileInTree(
                            context = appContext,
                            treeUri = folder.treeUri,
                            mimeType = config.format.mimeType,
                            fileName = plannedName,
                        )

                        stagedOutputFile = SafFileBridge.createStagedOutputFile(
                            context = appContext,
                            extension = config.format.defaultExtension,
                        )

                        encodingPhaseStartMs = SystemClock.elapsedRealtime()
                        _uiState.update { it.copy(status = EncodeStatus.Encoding) }
                        EncodingForegroundService.updateProgress(
                            appContext,
                            "$processedSoFar/$pendingCount • Encoding ${item.input.displayName}…",
                            -1f,
                        )

                        lastNativeErrorMessage = null
                        val nativeCallback = buildNativeCallback(
                            appContext = appContext,
                            jobStartTimeMs = itemStartMs,
                            notificationPrefix = "$processedSoFar/$pendingCount • ",
                        )

                        val prevPriority = lowerThreadPrioritySafe()
                        val nativeResult = try {
                            PsxAvEncNative.nativeEncode(
                                inputPath = stagedInputFile.absolutePath,
                                outputPath = stagedOutputFile.absolutePath,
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
                                videoTune = config.videoTune.nativeMode,
                                maxThreads = if (config.turboMultiCore) 0 else 1,
                                swresampleOptions = config.swresampleOptions.trim().ifEmpty { null },
                                swscaleOptions = config.swscaleOptions.trim().ifEmpty { null },
                                callback = nativeCallback,
                            )
                        } finally {
                            restoreThreadPrioritySafe(prevPriority)
                            flushPendingLogs()
                        }

                        when (nativeResult) {
                            PsxAvEncNative.STATUS_OK -> {
                                _uiState.update { it.copy(status = EncodeStatus.WritingOutput) }
                                val writtenBytes = SafFileBridge.copyOutputToSafUri(
                                    context = appContext,
                                    sourceFile = stagedOutputFile,
                                    outputUri = destUri,
                                    cancelFlag = localCancelFlag,
                                )
                                completedCount++
                                totalBytesWritten += writtenBytes
                                lastCompletedUri = destUri
                                lastCompletedName = actualName
                                updateBatchItemStatus(
                                    id = item.id,
                                    status = BatchItemStatus.COMPLETED,
                                    outputName = actualName,
                                    outputBytes = writtenBytes,
                                )
                                appendLog(
                                    PsxAvEncNative.LOG_INFO,
                                    "[$processedSoFar/$pendingCount] Saved ${formatBytes(writtenBytes)} -> $actualName",
                                )
                            }

                            PsxAvEncNative.STATUS_ERR_CANCELLED -> {
                                updateBatchItemStatus(item.id, BatchItemStatus.CANCELLED)
                                localCancelFlag.set(true)
                                appendLog(PsxAvEncNative.LOG_WARN, "Batch cancelled during ${item.input.displayName}.")
                                break
                            }

                            else -> {
                                failedCount++
                                val err = lastNativeErrorMessage ?: "Engine error $nativeResult"
                                updateBatchItemStatus(item.id, BatchItemStatus.FAILED, errorMessage = err)
                                appendLog(PsxAvEncNative.LOG_ERROR, "[$processedSoFar/$pendingCount] Failed ${item.input.displayName}: $err")
                            }
                        }
                    } catch (e: SafFileBridge.InterruptedIOException) {
                        updateBatchItemStatus(item.id, BatchItemStatus.CANCELLED)
                        localCancelFlag.set(true)
                        appendLog(PsxAvEncNative.LOG_WARN, e.message ?: "Batch cancelled.")
                        break
                    } catch (e: Exception) {
                        failedCount++
                        val err = e.message ?: "Unexpected batch error"
                        updateBatchItemStatus(item.id, BatchItemStatus.FAILED, errorMessage = err)
                        appendLog(PsxAvEncNative.LOG_ERROR, "[$processedSoFar/$pendingCount] Error on ${item.input.displayName}: $err")
                    } finally {
                        stopElapsedTicker()
                        SafFileBridge.cleanupStagedFiles(stagedInputFile, stagedOutputFile)
                    }
                }

                val totalBatchElapsed = SystemClock.elapsedRealtime() - batchStartMs
                if (localCancelFlag.get()) {
                    _uiState.update { it.copy(status = EncodeStatus.Cancelled, batchActiveIndex = -1) }
                } else if (completedCount > 0) {
                    val summaryLabel = if (failedCount == 0) {
                        "$completedCount file(s) in ${folder.displayName}"
                    } else {
                        "$completedCount OK, $failedCount failed"
                    }
                    _uiState.update { cur ->
                        cur.copy(
                            batchActiveIndex = -1,
                            status = EncodeStatus.Completed(
                                totalBytes = totalBytesWritten,
                                elapsedMs = totalBatchElapsed,
                                outputUri = if (completedCount == 1) lastCompletedUri else null,
                                outputMimeType = config.format.mimeType,
                                outputName = lastCompletedName ?: summaryLabel,
                            ),
                            progress = cur.progress.copy(
                                bytesWritten = totalBytesWritten,
                                percentage = 100f,
                                elapsedMs = totalBatchElapsed,
                                estimatedRemainingMs = 0L,
                            ),
                        )
                    }
                } else {
                    _uiState.update {
                        it.copy(
                            batchActiveIndex = -1,
                            status = EncodeStatus.Error("All $failedCount queued file(s) failed to encode."),
                        )
                    }
                }
            } finally {
                stopElapsedTicker()
                EncodingForegroundService.stop(appContext)
            }
        }
    }

    private fun updateBatchItemStatus(
        id: Long,
        status: BatchItemStatus,
        outputName: String? = null,
        outputBytes: Long? = null,
        errorMessage: String? = null,
    ) {
        _uiState.update { state ->
            state.copy(
                batchQueue = state.batchQueue.map { item ->
                    if (item.id == id) {
                        item.copy(
                            status = status,
                            outputName = outputName ?: item.outputName,
                            outputBytes = outputBytes ?: item.outputBytes,
                            errorMessage = errorMessage,
                        )
                    } else {
                        item
                    }
                },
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
            val err = "Cannot convert: ${state.selectedEngine.libraryFileName} is not loaded in this APK."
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
        PsxAvEncNative.activeEngine = _uiState.value.selectedEngine
        PsxAvEncNative.nativeResetCancel()

        val appContext = getApplication<Application>().applicationContext
        val startTimeMs = SystemClock.elapsedRealtime()
        encodingPhaseStartMs = 0L
        lastUiProgressUpdateMs = 0L
        lastNotificationUpdateMs = 0L

        _uiState.update {
            it.copy(
                activeJobLabel = jobLabel,
                batchActiveIndex = -1,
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

                encodingPhaseStartMs = SystemClock.elapsedRealtime()
                _uiState.update { it.copy(status = EncodeStatus.Encoding) }
                EncodingForegroundService.updateProgress(appContext, runningSummary, -1f)

                lastNativeErrorMessage = null
                val nativeCallback = buildNativeCallback(
                    appContext = appContext,
                    jobStartTimeMs = startTimeMs,
                )

                val prevPriority = lowerThreadPrioritySafe()
                val nativeResult = try {
                    nativeBlock(stagedInputFile, stagedOutputFile, nativeCallback)
                } finally {
                    restoreThreadPrioritySafe(prevPriority)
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
                                    estimatedRemainingMs = 0L,
                                ),
                            )
                        }
                    }

                    PsxAvEncNative.STATUS_ERR_CANCELLED -> {
                        appendLog(PsxAvEncNative.LOG_WARN, "Native job stopped cleanly after cancellation.")
                        _uiState.update { it.copy(status = EncodeStatus.Cancelled) }
                    }

                    else -> {
                        val msg = lastNativeErrorMessage
                            ?: "Native engine exited with code $nativeResult. Check console log above for details."
                        appendLog(PsxAvEncNative.LOG_ERROR, "Encode/convert failed ($nativeResult): $msg")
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

    private fun buildNativeCallback(
        appContext: android.content.Context,
        jobStartTimeMs: Long,
        notificationPrefix: String = "",
    ): PsxAvEncCallback = object : PsxAvEncCallback {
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
            val elapsed = now - jobStartTimeMs
            val encodeElapsed = if (encodingPhaseStartMs > 0L) {
                (now - encodingPhaseStartMs).coerceAtLeast(1L)
            } else {
                elapsed.coerceAtLeast(1L)
            }
            val fps = computeEncodingFps(
                currentFrame = currentFrame,
                encodingElapsedMs = encodeElapsed,
            )
            val etaMs = computeEstimatedRemainingMs(
                percentage = percentage,
                currentFrame = currentFrame,
                totalFrames = totalFrames,
                encodingElapsedMs = encodeElapsed,
            )
            val streamDurationMs = if (currentPtsUs > 0L) currentPtsUs / 1000L else encodeElapsed
            val bitrateKbps = computeOutputBitrateKbps(
                bytesWritten = bytesWritten,
                durationMs = streamDurationMs,
            )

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
                            encodingFps = fps,
                            outputBitrateKbps = bitrateKbps,
                            elapsedMs = elapsed,
                            estimatedRemainingMs = etaMs,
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
                val fpsPart = if (fps > 0.0) String.format(Locale.US, " • %.1f fps", fps) else ""
                val etaPart = if (etaMs > 0L) " • ETA ${formatDuration(etaMs)}" else ""
                EncodingForegroundService.updateProgress(
                    appContext,
                    "$notificationPrefix$pctText$fpsPart$etaPart • ${formatBytes(bytesWritten)}",
                    percentage,
                )
            }
        }

        override fun onLog(level: Int, message: String) {
            if (level == PsxAvEncNative.LOG_ERROR && message.isNotBlank()) {
                lastNativeErrorMessage = message.trim()
            }
            appendLog(level, message)
        }
    }

    private fun lowerThreadPrioritySafe(): Int? = try {
        val current = Process.getThreadPriority(Process.myTid())
        Process.setThreadPriority(Process.THREAD_PRIORITY_DEFAULT + 6)
        current
    } catch (_: Throwable) {
        null
    }

    private fun restoreThreadPrioritySafe(prevPriority: Int?) {
        if (prevPriority != null) {
            try {
                Process.setThreadPriority(prevPriority)
            } catch (_: Throwable) {
                // Ignore priority restore failure on non-Android JVM unit tests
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

        fun adjustResolutionForFormat(prev: EncoderConfig, newFormat: PsxFormat): Pair<Int, Int> {
            if (!newFormat.hasVideo) return prev.videoWidth to prev.videoHeight
            return when {
                prev.format.isHdWholeFrame && !newFormat.isHdWholeFrame && prev.videoWidth > 512 ->
                    320 to 240
                !prev.format.isHdWholeFrame && newFormat.isHdWholeFrame &&
                    prev.videoWidth == 320 && prev.videoHeight == 240 ->
                    720 to 416
                else -> prev.videoWidth to prev.videoHeight
            }
        }

        fun computeEncodingFps(
            currentFrame: Long,
            encodingElapsedMs: Long,
        ): Double {
            if (currentFrame <= 0L || encodingElapsedMs <= 0L) return 0.0
            return (currentFrame.toDouble() * 1000.0) / encodingElapsedMs.toDouble()
        }

        fun computeOutputBitrateKbps(
            bytesWritten: Long,
            durationMs: Long,
        ): Double {
            if (bytesWritten <= 0L || durationMs <= 0L) return 0.0
            return (bytesWritten.toDouble() * 8.0) / durationMs.toDouble()
        }

        data class StreamBudgetEstimate(
            val approxMbPerMinute: Double,
            val approxKbps: Double,
            val summaryLine: String,
            val isHighPressureForCd: Boolean,
        )

        fun estimateStreamBudgetSummary(config: EncoderConfig): StreamBudgetEstimate {
            val fps = (config.videoFpsNum.toDouble() / config.videoFpsDen.coerceAtLeast(1).toDouble())
                .coerceIn(1.0, 60.0)
            val sectorBytes = when (config.format) {
                PsxFormat.STR2CD, PsxFormat.STRCD, PsxFormat.XACD -> 2352.0
                PsxFormat.STR2, PsxFormat.STR, PsxFormat.XA -> 2336.0
                else -> 2048.0
            }
            val approxKbps: Double
            val isHighPressureForCd: Boolean
            if (!config.format.hasVideo) {
                approxKbps = if (config.format.isXaAudio) {
                    val sectorsPerSec = if (config.frequency == 18900) {
                        if (config.channels == 1) 18.75 else 37.5
                    } else {
                        if (config.channels == 1) 37.5 else 75.0
                    }
                    val bpsFactor = if (config.bitsPerSample == 8) 2.0 else 1.0
                    (sectorsPerSec * bpsFactor * sectorBytes * 8.0) / 1000.0
                } else {
                    (config.frequency.toDouble() / 28.0) * 16.0 * config.channels.coerceAtLeast(1) * 8.0 / 1000.0
                }
                isHighPressureForCd = false
            } else if (config.format.isHdWholeFrame) {
                val pixels = config.videoWidth.toDouble() * config.videoHeight.toDouble()
                val qFactor = when (config.videoQuality) {
                    StrVideoQuality.HIGH -> 1.15
                    StrVideoQuality.MEDIUM -> 0.85
                    StrVideoQuality.LOW -> 0.68
                    StrVideoQuality.AUTO -> 0.88
                }
                val tuneFactor = when (config.videoTune) {
                    VideoTune.CRISP -> 1.15
                    VideoTune.BALANCED -> 1.0
                    VideoTune.COMPACT -> 0.82
                }
                val codecFactor = when (config.videoCodec) {
                    com.example.model.BsVideoCodec.V2 -> 1.0
                    com.example.model.BsVideoCodec.V3 -> 0.88
                    com.example.model.BsVideoCodec.V3DC -> 0.84
                }
                val audioKbps = if (config.format.hasAudio) {
                    37.8 * config.channels.coerceIn(1, 2) * (if (config.bitsPerSample == 8) 4.0 else 2.0)
                } else {
                    0.0
                }
                approxKbps = ((pixels * fps * 0.38 * qFactor * tuneFactor * codecFactor) / 1000.0) + audioKbps
                isHighPressureForCd = false
            } else {
                val sectorsPerSec = 75.0 * config.cdSpeed.coerceIn(1, 2)
                approxKbps = (sectorsPerSec * sectorBytes * 8.0) / 1000.0
                isHighPressureForCd = !config.format.isSbsVideo && config.videoWidth > 512
            }
            val approxMbPerMinute = (approxKbps * 1000.0 / 8.0) * 60.0 / (1024.0 * 1024.0)
            val summaryLine = String.format(
                Locale.US,
                "Est. ~%.1f MB/min (%.0f kbps)",
                approxMbPerMinute,
                approxKbps,
            )
            return StreamBudgetEstimate(
                approxMbPerMinute = approxMbPerMinute,
                approxKbps = approxKbps,
                summaryLine = summaryLine,
                isHighPressureForCd = isHighPressureForCd,
            )
        }

        fun computeEstimatedRemainingMs(
            percentage: Float,
            currentFrame: Long,
            totalFrames: Long,
            encodingElapsedMs: Long,
        ): Long {
            if (encodingElapsedMs <= 0L) return -1L
            if (percentage >= 100f) return 0L
            if (totalFrames > 0L && currentFrame > 0L) {
                if (currentFrame >= totalFrames) return 0L
                val minProgress = (currentFrame.toDouble() / totalFrames.toDouble())
                if (minProgress >= 0.005 || currentFrame >= 3L) {
                    val remainingFrames = (totalFrames - currentFrame).toDouble()
                    return ((remainingFrames * encodingElapsedMs.toDouble()) / currentFrame.toDouble())
                        .toLong()
                        .coerceAtLeast(0L)
                }
            }
            if (percentage >= 1.0f && percentage < 100f) {
                return ((encodingElapsedMs.toDouble() * (100.0 - percentage)) / percentage.toDouble())
                    .toLong()
                    .coerceAtLeast(0L)
            }
            return -1L
        }

        fun buildBatchOutputFileName(
            inputDisplayName: String,
            format: PsxFormat,
            existingNames: MutableSet<String>,
        ): String {
            val rawBase = inputDisplayName.substringBeforeLast('.').ifBlank { "output" }
            val ext = format.defaultExtension
            var candidate = "$rawBase.$ext"
            var suffix = 2
            while (!existingNames.add(candidate.lowercase(Locale.US))) {
                candidate = "${rawBase}_($suffix).$ext"
                suffix++
            }
            return candidate
        }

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
