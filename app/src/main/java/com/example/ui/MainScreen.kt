package com.example.ui

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.Cancel
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.Terminal
import androidx.compose.material.icons.filled.Transform
import androidx.compose.material.icons.filled.Tune
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SnackbarHost
import androidx.compose.material3.SnackbarHostState
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.core.content.ContextCompat
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.viewmodel.compose.viewModel
import com.example.R
import com.example.model.BatchItemStatus
import com.example.model.ConverterMode
import com.example.model.EncodeStatus
import com.example.model.MainUiState
import com.example.model.PsxEngine
import com.example.ui.components.AdvancedAndCliCard
import com.example.ui.components.AudioOptionsCard
import com.example.ui.components.BatchQueueCard
import com.example.ui.components.ConverterPane
import com.example.ui.components.EngineChooserCard
import com.example.ui.components.FormatSelectorCard
import com.example.ui.components.MediaIoCard
import com.example.ui.components.NativeConsoleCard
import com.example.ui.components.NativeEngineStatusBanner
import com.example.ui.components.TelemetryDashboardCard
import com.example.ui.components.VideoOptionsCard
import com.example.ui.theme.JetBrainsMonoFontFamily
import com.example.viewmodel.MainViewModel
import kotlinx.coroutines.launch

private const val TAB_ENCODE = 0
private const val TAB_CONVERTER = 1
private const val TAB_TELEMETRY = 2

private enum class PendingStartMode {
    SINGLE_ENCODE,
    BATCH_ENCODE,
    CONVERTER,
}

@Composable
fun MainScreen(
    viewModel: MainViewModel = viewModel(),
) {
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()
    val context = LocalContext.current
    val clipboardManager = LocalClipboardManager.current
    val snackbarHostState = remember { SnackbarHostState() }
    val scope = rememberCoroutineScope()

    var selectedTab by remember { mutableIntStateOf(TAB_ENCODE) }
    // Track which workspace (Encode = 0, Converter = 1) was last active for expanded mode & Telemetry dock
    var activeWorkspace by remember { mutableIntStateOf(TAB_ENCODE) }
    var pendingStartMode by remember { mutableStateOf(PendingStartMode.SINGLE_ENCODE) }

    BackHandler(enabled = selectedTab != TAB_ENCODE) {
        selectedTab = TAB_ENCODE
        activeWorkspace = TAB_ENCODE
    }

    // Automatically bring Telemetry & Console into focus when a native job starts on compact screens
    LaunchedEffect(uiState.status.isActive) {
        if (uiState.status.isActive) {
            selectedTab = TAB_TELEMETRY
        }
    }

    // SAF Pickers — Encoder Tab (Single + Batch)
    val openInputLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.OpenDocument(),
    ) { uri ->
        if (uri != null) {
            viewModel.onInputFileSelected(uri)
        }
    }

    val createOutputLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.CreateDocument("application/octet-stream"),
    ) { uri ->
        if (uri != null) {
            viewModel.onOutputFileSelected(uri)
        }
    }

    val addBatchFilesLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.OpenMultipleDocuments(),
    ) { uris ->
        if (uris.isNotEmpty()) {
            viewModel.onBatchInputsAdded(uris)
        }
    }

    val pickBatchFolderLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.OpenDocumentTree(),
    ) { uri ->
        if (uri != null) {
            viewModel.onBatchOutputFolderSelected(uri)
        }
    }

    // SAF Pickers — Converter Tab (.STR -> .AVI / .XA -> .WAV)
    val openConverterInputLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.OpenDocument(),
    ) { uri ->
        if (uri != null) {
            viewModel.onConverterInputSelected(uri)
        }
    }

    val createAviOutputLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.CreateDocument("video/x-msvideo"),
    ) { uri ->
        if (uri != null) {
            viewModel.onConverterOutputSelected(uri)
        }
    }

    val createWavOutputLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.CreateDocument("audio/wav"),
    ) { uri ->
        if (uri != null) {
            viewModel.onConverterOutputSelected(uri)
        }
    }

    // Optional Android 13+ notification permission for Foreground Service progress banner
    val notifPermissionLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.RequestPermission(),
    ) {
        when (pendingStartMode) {
            PendingStartMode.CONVERTER -> viewModel.startConverting()
            PendingStartMode.BATCH_ENCODE -> viewModel.startBatchEncoding()
            PendingStartMode.SINGLE_ENCODE -> viewModel.startEncoding()
        }
    }

    val launchJobWithNotifCheck: (PendingStartMode) -> Unit = { mode ->
        pendingStartMode = mode
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
            ContextCompat.checkSelfPermission(context, Manifest.permission.POST_NOTIFICATIONS)
            != PackageManager.PERMISSION_GRANTED
        ) {
            notifPermissionLauncher.launch(Manifest.permission.POST_NOTIFICATIONS)
        } else {
            when (mode) {
                PendingStartMode.CONVERTER -> viewModel.startConverting()
                PendingStartMode.BATCH_ENCODE -> viewModel.startBatchEncoding()
                PendingStartMode.SINGLE_ENCODE -> viewModel.startEncoding()
            }
        }
    }

    val onPickConverterOutput: () -> Unit = {
        val suggested = viewModel.suggestedConverterOutputFileName()
        if (uiState.converterConfig.mode == ConverterMode.STR_TO_AVI) {
            createAviOutputLauncher.launch(suggested)
        } else {
            createWavOutputLauncher.launch(suggested)
        }
    }

    val onCopyCli: (String) -> Unit = { cmd ->
        clipboardManager.setText(AnnotatedString(cmd))
        scope.launch {
            snackbarHostState.showSnackbar("Copied psxavenc command to clipboard")
        }
    }

    val onCopyLogs: () -> Unit = {
        val logText = viewModel.exportLogsText()
        if (logText.isNotEmpty()) {
            clipboardManager.setText(AnnotatedString(logText))
            scope.launch {
                snackbarHostState.showSnackbar("Copied native console logs to clipboard")
            }
        }
    }

    val onShareOutput: (EncodeStatus.Completed) -> Unit = { completed ->
        val uri = completed.outputUri
        if (uri != null) {
            val shareIntent = Intent(Intent.ACTION_SEND).apply {
                type = completed.outputMimeType
                putExtra(Intent.EXTRA_STREAM, uri)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
            val chooser = Intent.createChooser(shareIntent, completed.outputName ?: "Share Output")
            try {
                context.startActivity(chooser)
            } catch (_: Exception) {
                scope.launch {
                    snackbarHostState.showSnackbar("No app available to share this output file")
                }
            }
        }
    }

    val primaryGlow = MaterialTheme.colorScheme.primary
    val canvasColor = MaterialTheme.colorScheme.background

    BoxWithConstraints(
        modifier = Modifier
            .fillMaxSize()
            .background(canvasColor)
            .drawBehind {
                drawCircle(
                    brush = Brush.radialGradient(
                        colors = listOf(primaryGlow.copy(alpha = 0.11f), canvasColor.copy(alpha = 0f)),
                        center = Offset(size.width * 0.85f, 0f),
                        radius = size.width * 0.75f,
                    ),
                    radius = size.width * 0.75f,
                    center = Offset(size.width * 0.85f, 0f),
                )
            },
    ) {
        val isExpanded = maxWidth >= 840.dp
        val isConverterContext = if (isExpanded) {
            activeWorkspace == TAB_CONVERTER
        } else {
            when (selectedTab) {
                TAB_CONVERTER -> true
                TAB_ENCODE -> false
                else -> activeWorkspace == TAB_CONVERTER
            }
        }

        Scaffold(
            containerColor = Color.Transparent,
            contentWindowInsets = WindowInsets.safeDrawing,
            snackbarHost = { SnackbarHost(hostState = snackbarHostState) },
            topBar = {
                StudioHeaderBar(
                    uiState = uiState,
                    isConverterContext = isConverterContext,
                )
            },
            bottomBar = {
                if (!isExpanded) {
                    Column(
                        modifier = Modifier
                            .fillMaxWidth()
                            .background(MaterialTheme.colorScheme.surface),
                    ) {
                        StudioActionDock(
                            uiState = uiState,
                            isConverterContext = isConverterContext,
                            onStartEncode = { launchJobWithNotifCheck(PendingStartMode.SINGLE_ENCODE) },
                            onStartBatchEncode = { launchJobWithNotifCheck(PendingStartMode.BATCH_ENCODE) },
                            onStartConvert = { launchJobWithNotifCheck(PendingStartMode.CONVERTER) },
                            onCancel = viewModel::cancelActiveJob,
                            modifier = Modifier.padding(horizontal = 16.dp, vertical = 10.dp),
                        )
                        NavigationBar(
                            containerColor = MaterialTheme.colorScheme.surface,
                            tonalElevation = 0.dp,
                        ) {
                            NavigationBarItem(
                                selected = selectedTab == TAB_ENCODE,
                                onClick = {
                                    selectedTab = TAB_ENCODE
                                    activeWorkspace = TAB_ENCODE
                                },
                                icon = {
                                    Icon(
                                        imageVector = Icons.Filled.Tune,
                                        contentDescription = stringResource(R.string.tab_configure),
                                    )
                                },
                                label = { Text(stringResource(R.string.tab_configure)) },
                                modifier = Modifier.testTag("nav_tab_configure"),
                            )
                            NavigationBarItem(
                                selected = selectedTab == TAB_CONVERTER,
                                onClick = {
                                    selectedTab = TAB_CONVERTER
                                    activeWorkspace = TAB_CONVERTER
                                },
                                icon = {
                                    Icon(
                                        imageVector = Icons.Filled.Transform,
                                        contentDescription = stringResource(R.string.tab_converter),
                                    )
                                },
                                label = { Text(stringResource(R.string.tab_converter)) },
                                modifier = Modifier.testTag("nav_tab_converter"),
                            )
                            NavigationBarItem(
                                selected = selectedTab == TAB_TELEMETRY,
                                onClick = { selectedTab = TAB_TELEMETRY },
                                icon = {
                                    Icon(
                                        imageVector = Icons.Filled.Terminal,
                                        contentDescription = stringResource(R.string.tab_console),
                                    )
                                },
                                label = { Text(stringResource(R.string.tab_console)) },
                                modifier = Modifier.testTag("nav_tab_console"),
                            )
                        }
                    }
                }
            },
        ) { innerPadding ->
            if (isExpanded) {
                // Canonical Expanded Two-Pane Studio Layout (Tablets / Foldables / Landscape)
                Row(
                    modifier = Modifier
                        .fillMaxSize()
                        .padding(innerPadding)
                        .padding(horizontal = 20.dp, vertical = 12.dp),
                    horizontalArrangement = Arrangement.spacedBy(20.dp),
                ) {
                    Column(
                        modifier = Modifier
                            .weight(1.1f)
                            .fillMaxHeight(),
                    ) {
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(bottom = 10.dp),
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            FilterChip(
                                selected = activeWorkspace == TAB_ENCODE,
                                onClick = { activeWorkspace = TAB_ENCODE },
                                leadingIcon = {
                                    Icon(
                                        imageVector = Icons.Filled.Tune,
                                        contentDescription = null,
                                        modifier = Modifier.size(18.dp),
                                    )
                                },
                                label = { Text(stringResource(R.string.tab_configure)) },
                                modifier = Modifier
                                    .heightIn(min = 48.dp)
                                    .testTag("expanded_tab_encode"),
                                colors = FilterChipDefaults.filterChipColors(
                                    selectedContainerColor = MaterialTheme.colorScheme.primary,
                                    selectedLabelColor = MaterialTheme.colorScheme.onPrimary,
                                    selectedLeadingIconColor = MaterialTheme.colorScheme.onPrimary,
                                ),
                            )
                            FilterChip(
                                selected = activeWorkspace == TAB_CONVERTER,
                                onClick = { activeWorkspace = TAB_CONVERTER },
                                leadingIcon = {
                                    Icon(
                                        imageVector = Icons.Filled.Transform,
                                        contentDescription = null,
                                        modifier = Modifier.size(18.dp),
                                    )
                                },
                                label = { Text(stringResource(R.string.tab_converter)) },
                                modifier = Modifier
                                    .heightIn(min = 48.dp)
                                    .testTag("expanded_tab_converter"),
                                colors = FilterChipDefaults.filterChipColors(
                                    selectedContainerColor = MaterialTheme.colorScheme.primary,
                                    selectedLabelColor = MaterialTheme.colorScheme.onPrimary,
                                    selectedLeadingIconColor = MaterialTheme.colorScheme.onPrimary,
                                ),
                            )
                        }

                        if (activeWorkspace == TAB_CONVERTER) {
                            ConverterPane(
                                uiState = uiState,
                                onSelectMode = viewModel::updateConverterMode,
                                onUpdateConfig = viewModel::updateConverterConfig,
                                onPickInput = { openConverterInputLauncher.launch(arrayOf("*/*")) },
                                onPickOutput = onPickConverterOutput,
                                onSelectEngine = viewModel::selectEngine,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .weight(1f),
                            )
                        } else {
                            ConfigurationPane(
                                uiState = uiState,
                                onSelectEngine = viewModel::selectEngine,
                                onPickInput = { openInputLauncher.launch(arrayOf("video/*", "audio/*", "*/*")) },
                                onPickOutput = { createOutputLauncher.launch(viewModel.suggestedOutputFileName()) },
                                onAddBatchFiles = { addBatchFilesLauncher.launch(arrayOf("video/*", "audio/*", "*/*")) },
                                onPickBatchFolder = { pickBatchFolderLauncher.launch(null) },
                                onRemoveBatchItem = viewModel::removeBatchItem,
                                onRetryBatchItems = viewModel::retryFailedOrCancelledBatchItems,
                                onClearBatchQueue = viewModel::clearBatchQueue,
                                onSelectFormat = viewModel::updateFormat,
                                onUpdateConfig = viewModel::updateConfig,
                                onCopyCli = onCopyCli,
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .weight(1f),
                            )
                        }
                    }

                    Column(
                        modifier = Modifier
                            .weight(0.9f)
                            .fillMaxHeight()
                            .verticalScroll(rememberScrollState())
                            .navigationBarsPadding(),
                        verticalArrangement = Arrangement.spacedBy(14.dp),
                    ) {
                        NativeEngineStatusBanner(
                            isLoaded = uiState.isNativeLoaded,
                            libraryInfo = uiState.nativeLibraryInfo,
                            loadError = uiState.nativeLoadError,
                        )
                        StudioActionDock(
                            uiState = uiState,
                            isConverterContext = isConverterContext,
                            onStartEncode = { launchJobWithNotifCheck(PendingStartMode.SINGLE_ENCODE) },
                            onStartBatchEncode = { launchJobWithNotifCheck(PendingStartMode.BATCH_ENCODE) },
                            onStartConvert = { launchJobWithNotifCheck(PendingStartMode.CONVERTER) },
                            onCancel = viewModel::cancelActiveJob,
                        )
                        TelemetryDashboardCard(
                            status = uiState.status,
                            progress = uiState.progress,
                            activeJobLabel = uiState.activeJobLabel,
                            batchQueue = uiState.batchQueue,
                            batchActiveIndex = uiState.batchActiveIndex,
                            onShareOutput = onShareOutput,
                        )
                        NativeConsoleCard(
                            logs = uiState.logs,
                            onClearLogs = viewModel::clearLogs,
                            onCopyLogs = onCopyLogs,
                        )
                    }
                }
            } else {
                // Compact Handheld Layout
                Box(
                    modifier = Modifier
                        .fillMaxSize()
                        .padding(innerPadding),
                ) {
                    when (selectedTab) {
                        TAB_ENCODE -> {
                            ConfigurationPane(
                                uiState = uiState,
                                onSelectEngine = viewModel::selectEngine,
                                onPickInput = { openInputLauncher.launch(arrayOf("video/*", "audio/*", "*/*")) },
                                onPickOutput = { createOutputLauncher.launch(viewModel.suggestedOutputFileName()) },
                                onAddBatchFiles = { addBatchFilesLauncher.launch(arrayOf("video/*", "audio/*", "*/*")) },
                                onPickBatchFolder = { pickBatchFolderLauncher.launch(null) },
                                onRemoveBatchItem = viewModel::removeBatchItem,
                                onRetryBatchItems = viewModel::retryFailedOrCancelledBatchItems,
                                onClearBatchQueue = viewModel::clearBatchQueue,
                                onSelectFormat = viewModel::updateFormat,
                                onUpdateConfig = viewModel::updateConfig,
                                onCopyCli = onCopyCli,
                                includeEngineBanner = true,
                                modifier = Modifier
                                    .fillMaxSize()
                                    .padding(horizontal = 16.dp),
                            )
                        }

                        TAB_CONVERTER -> {
                            ConverterPane(
                                uiState = uiState,
                                onSelectMode = viewModel::updateConverterMode,
                                onUpdateConfig = viewModel::updateConverterConfig,
                                onPickInput = { openConverterInputLauncher.launch(arrayOf("*/*")) },
                                onPickOutput = onPickConverterOutput,
                                onSelectEngine = viewModel::selectEngine,
                                includeEngineBanner = true,
                                modifier = Modifier
                                    .fillMaxSize()
                                    .padding(horizontal = 16.dp),
                            )
                        }

                        else -> {
                            Column(
                                modifier = Modifier
                                    .fillMaxSize()
                                    .verticalScroll(rememberScrollState())
                                    .padding(horizontal = 16.dp, vertical = 12.dp),
                                verticalArrangement = Arrangement.spacedBy(14.dp),
                            ) {
                                NativeEngineStatusBanner(
                                    isLoaded = uiState.isNativeLoaded,
                                    libraryInfo = uiState.nativeLibraryInfo,
                                    loadError = uiState.nativeLoadError,
                                )
                                TelemetryDashboardCard(
                                    status = uiState.status,
                                    progress = uiState.progress,
                                    activeJobLabel = uiState.activeJobLabel,
                                    batchQueue = uiState.batchQueue,
                                    batchActiveIndex = uiState.batchActiveIndex,
                                    onShareOutput = onShareOutput,
                                )
                                NativeConsoleCard(
                                    logs = uiState.logs,
                                    onClearLogs = viewModel::clearLogs,
                                    onCopyLogs = onCopyLogs,
                                )
                                Spacer(modifier = Modifier.height(12.dp))
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun StudioHeaderBar(
    uiState: MainUiState,
    isConverterContext: Boolean,
) {
    Surface(
        color = MaterialTheme.colorScheme.surface.copy(alpha = 0.94f),
        border = BorderStroke(0.5.dp, MaterialTheme.colorScheme.outlineVariant),
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .statusBarsPadding()
                .padding(horizontal = 16.dp, vertical = 10.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween,
        ) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                modifier = Modifier.weight(1f),
            ) {
                Surface(
                    shape = RoundedCornerShape(10.dp),
                    color = Color.White,
                    border = BorderStroke(1.dp, MaterialTheme.colorScheme.outlineVariant),
                    modifier = Modifier.size(40.dp),
                ) {
                    Image(
                        painter = painterResource(id = R.drawable.ic_psxavenc_logo),
                        contentDescription = stringResource(R.string.cd_app_icon),
                        contentScale = ContentScale.Crop,
                        modifier = Modifier
                            .fillMaxSize()
                            .clip(RoundedCornerShape(10.dp)),
                    )
                }

                Column(modifier = Modifier.weight(1f)) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                    ) {
                        Text(
                            text = stringResource(R.string.app_name),
                            style = MaterialTheme.typography.titleLarge,
                            color = MaterialTheme.colorScheme.onSurface,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                        )
                        Surface(
                            shape = RoundedCornerShape(6.dp),
                            color = MaterialTheme.colorScheme.primaryContainer,
                        ) {
                            Text(
                                text = if (uiState.selectedEngine == PsxEngine.JPSXDEC) "JAVA" else "NDK",
                                style = MaterialTheme.typography.labelSmall.copy(
                                    fontFamily = JetBrainsMonoFontFamily,
                                    fontWeight = FontWeight.Bold,
                                ),
                                color = MaterialTheme.colorScheme.onPrimaryContainer,
                                modifier = Modifier.padding(horizontal = 6.dp, vertical = 2.dp),
                            )
                        }
                        Surface(
                            shape = RoundedCornerShape(6.dp),
                            color = MaterialTheme.colorScheme.tertiaryContainer,
                        ) {
                            Text(
                                text = uiState.selectedEngine.shortName,
                                style = MaterialTheme.typography.labelSmall.copy(
                                    fontFamily = JetBrainsMonoFontFamily,
                                    fontWeight = FontWeight.Bold,
                                ),
                                color = MaterialTheme.colorScheme.onTertiaryContainer,
                                modifier = Modifier.padding(horizontal = 6.dp, vertical = 2.dp),
                            )
                        }
                    }
                    Text(
                        text = stringResource(R.string.app_subtitle),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
            }

            Spacer(modifier = Modifier.width(8.dp))

            Surface(
                shape = RoundedCornerShape(8.dp),
                color = MaterialTheme.colorScheme.surfaceContainerHigh,
            ) {
                Text(
                    text = if (isConverterContext) {
                        uiState.converterConfig.mode.shortBadge
                    } else {
                        uiState.config.format.label
                    },
                    style = MaterialTheme.typography.labelMedium.copy(
                        fontFamily = JetBrainsMonoFontFamily,
                        fontWeight = FontWeight.SemiBold,
                    ),
                    color = MaterialTheme.colorScheme.primary,
                    modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp),
                )
            }
        }
    }
}

@Composable
private fun ConfigurationPane(
    uiState: MainUiState,
    onSelectEngine: (PsxEngine) -> Unit,
    onPickInput: () -> Unit,
    onPickOutput: () -> Unit,
    onAddBatchFiles: () -> Unit,
    onPickBatchFolder: () -> Unit,
    onRemoveBatchItem: (Long) -> Unit,
    onRetryBatchItems: () -> Unit,
    onClearBatchQueue: () -> Unit,
    onSelectFormat: (com.example.model.PsxFormat) -> Unit,
    onUpdateConfig: ((com.example.model.EncoderConfig) -> com.example.model.EncoderConfig) -> Unit,
    onCopyCli: (String) -> Unit,
    modifier: Modifier = Modifier,
    includeEngineBanner: Boolean = false,
) {
    val editable = !uiState.status.isActive
    Column(
        modifier = modifier.verticalScroll(rememberScrollState()),
        verticalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        Spacer(modifier = Modifier.height(4.dp))

        EngineChooserCard(
            selectedEngine = uiState.selectedEngine,
            onSelectEngine = onSelectEngine,
            isLoaded = uiState.isNativeLoaded,
            libraryInfo = uiState.nativeLibraryInfo,
            loadError = uiState.nativeLoadError,
            enabled = editable,
        )

        if (includeEngineBanner && !uiState.isNativeLoaded) {
            NativeEngineStatusBanner(
                isLoaded = uiState.isNativeLoaded,
                libraryInfo = uiState.nativeLibraryInfo,
                loadError = uiState.nativeLoadError,
            )
        }


        MediaIoCard(
            inputFile = uiState.inputFile,
            outputFile = uiState.outputFile,
            enabled = editable,
            onPickInput = onPickInput,
            onPickOutput = onPickOutput,
        )

        BatchQueueCard(
            queue = uiState.batchQueue,
            outputFolder = uiState.batchOutputFolder,
            activeIndex = uiState.batchActiveIndex,
            enabled = editable,
            onAddFiles = onAddBatchFiles,
            onPickFolder = onPickBatchFolder,
            onRemoveItem = onRemoveBatchItem,
            onRetryFailed = onRetryBatchItems,
            onClearQueue = onClearBatchQueue,
        )

        FormatSelectorCard(
            selectedFormat = uiState.config.format,
            enabled = editable,
            onSelectFormat = onSelectFormat,
        )

        if (uiState.config.format.hasVideo) {
            VideoOptionsCard(
                config = uiState.config,
                enabled = editable,
                onUpdateConfig = onUpdateConfig,
            )
        }

        if (uiState.config.format.hasAudio) {
            AudioOptionsCard(
                config = uiState.config,
                enabled = editable,
                onUpdateConfig = onUpdateConfig,
            )
        }

        AdvancedAndCliCard(
            config = uiState.config,
            inputName = uiState.inputFile?.displayName,
            outputName = uiState.outputFile?.displayName,
            enabled = editable,
            onUpdateConfig = onUpdateConfig,
            onCopyCli = onCopyCli,
        )

        Spacer(modifier = Modifier.height(16.dp))
    }
}

@Composable
private fun StudioActionDock(
    uiState: MainUiState,
    isConverterContext: Boolean,
    onStartEncode: () -> Unit,
    onStartBatchEncode: () -> Unit,
    onStartConvert: () -> Unit,
    onCancel: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val isActive = uiState.status.isActive

    if (isActive) {
        Button(
            onClick = onCancel,
            modifier = modifier
                .fillMaxWidth()
                .heightIn(min = 52.dp)
                .testTag("cancel_encode_button"),
            shape = RoundedCornerShape(14.dp),
            colors = ButtonDefaults.buttonColors(
                containerColor = MaterialTheme.colorScheme.error,
                contentColor = MaterialTheme.colorScheme.onError,
            ),
            contentPadding = PaddingValues(vertical = 12.dp, horizontal = 16.dp),
        ) {
            Icon(
                imageVector = Icons.Filled.Cancel,
                contentDescription = null,
                modifier = Modifier.size(20.dp),
            )
            Spacer(modifier = Modifier.width(8.dp))
            Text(
                text = stringResource(R.string.btn_cancel_job),
                style = MaterialTheme.typography.labelLarge,
            )
        }
    } else if (isConverterContext) {
        val canConvert = uiState.converterInputFile != null && uiState.converterOutputFile != null
        val buttonLabel = if (uiState.converterConfig.mode == ConverterMode.STR_TO_AVI) {
            stringResource(R.string.btn_start_convert_str)
        } else {
            stringResource(R.string.btn_start_convert_xa)
        }
        Button(
            onClick = onStartConvert,
            enabled = canConvert,
            modifier = modifier
                .fillMaxWidth()
                .heightIn(min = 52.dp)
                .testTag("start_convert_button"),
            shape = RoundedCornerShape(14.dp),
            colors = ButtonDefaults.buttonColors(
                containerColor = MaterialTheme.colorScheme.primary,
                contentColor = MaterialTheme.colorScheme.onPrimary,
            ),
            contentPadding = PaddingValues(vertical = 12.dp, horizontal = 16.dp),
        ) {
            Icon(
                imageVector = Icons.Filled.Transform,
                contentDescription = null,
                modifier = Modifier.size(20.dp),
            )
            Spacer(modifier = Modifier.width(8.dp))
            Text(
                text = buttonLabel,
                style = MaterialTheme.typography.labelLarge,
            )
        }
    } else {
        val pendingBatchCount = uiState.batchQueue.count { it.status == BatchItemStatus.PENDING }
        val batchReady = pendingBatchCount > 0 && uiState.batchOutputFolder != null
        val singleReady = uiState.inputFile != null && uiState.outputFile != null
        val useBatchMode = batchReady || (pendingBatchCount > 0 && !singleReady)

        Button(
            onClick = if (useBatchMode) onStartBatchEncode else onStartEncode,
            enabled = if (useBatchMode) batchReady else singleReady,
            modifier = modifier
                .fillMaxWidth()
                .heightIn(min = 52.dp)
                .testTag("start_encode_button"),
            shape = RoundedCornerShape(14.dp),
            colors = ButtonDefaults.buttonColors(
                containerColor = MaterialTheme.colorScheme.primary,
                contentColor = MaterialTheme.colorScheme.onPrimary,
            ),
            contentPadding = PaddingValues(vertical = 12.dp, horizontal = 16.dp),
        ) {
            Icon(
                imageVector = Icons.Filled.PlayArrow,
                contentDescription = null,
                modifier = Modifier.size(22.dp),
            )
            Spacer(modifier = Modifier.width(8.dp))
            Text(
                text = if (useBatchMode) {
                    stringResource(R.string.btn_start_batch_encode, pendingBatchCount)
                } else {
                    stringResource(R.string.btn_start_encode)
                },
                style = MaterialTheme.typography.labelLarge,
            )
        }
    }
}
