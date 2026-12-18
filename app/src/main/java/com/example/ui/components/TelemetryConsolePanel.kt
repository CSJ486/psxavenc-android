package com.example.ui.components

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.ContentCopy
import androidx.compose.material.icons.filled.DeleteSweep
import androidx.compose.material.icons.filled.Memory
import androidx.compose.material.icons.filled.Share
import androidx.compose.material.icons.filled.Speed
import androidx.compose.material.icons.filled.Terminal
import androidx.compose.material.icons.filled.Warning
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.example.R
import com.example.model.BatchItemStatus
import com.example.model.BatchQueueItem
import com.example.model.EncodeStatus
import com.example.model.EncodingProgress
import com.example.model.LogEntry
import com.example.nativebridge.PsxAvEncNative
import com.example.ui.theme.JetBrainsMonoFontFamily
import com.example.viewmodel.MainViewModel
import java.util.Locale

@Composable
fun NativeEngineStatusBanner(
    isLoaded: Boolean,
    libraryInfo: String?,
    loadError: String?,
    modifier: Modifier = Modifier,
) {
    if (isLoaded) {
        Surface(
            modifier = modifier.fillMaxWidth(),
            shape = RoundedCornerShape(14.dp),
            color = MaterialTheme.colorScheme.tertiaryContainer.copy(alpha = 0.55f),
            border = BorderStroke(1.dp, MaterialTheme.colorScheme.tertiary.copy(alpha = 0.45f)),
        ) {
            Row(
                modifier = Modifier.padding(horizontal = 14.dp, vertical = 10.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                Icon(
                    imageVector = Icons.Filled.CheckCircle,
                    contentDescription = null,
                    tint = MaterialTheme.colorScheme.tertiary,
                    modifier = Modifier.size(18.dp),
                )
                Text(
                    text = libraryInfo ?: "libpsxavenc.so loaded",
                    style = MaterialTheme.typography.labelSmall.copy(fontFamily = JetBrainsMonoFontFamily),
                    color = MaterialTheme.colorScheme.onTertiaryContainer,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        }
    } else {
        Surface(
            modifier = modifier.fillMaxWidth(),
            shape = RoundedCornerShape(14.dp),
            color = MaterialTheme.colorScheme.secondaryContainer.copy(alpha = 0.7f),
            border = BorderStroke(1.dp, MaterialTheme.colorScheme.secondary.copy(alpha = 0.5f)),
        ) {
            Row(
                modifier = Modifier.padding(14.dp),
                verticalAlignment = Alignment.Top,
                horizontalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                Icon(
                    imageVector = Icons.Filled.Warning,
                    contentDescription = null,
                    tint = MaterialTheme.colorScheme.secondary,
                    modifier = Modifier.size(20.dp),
                )
                Column {
                    Text(
                        text = stringResource(R.string.native_missing_title),
                        style = MaterialTheme.typography.titleSmall,
                        color = MaterialTheme.colorScheme.onSecondaryContainer,
                    )
                    Spacer(modifier = Modifier.height(2.dp))
                    Text(
                        text = stringResource(R.string.native_missing_body),
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSecondaryContainer,
                    )
                    if (!loadError.isNullOrBlank()) {
                        Spacer(modifier = Modifier.height(4.dp))
                        Text(
                            text = loadError,
                            style = MaterialTheme.typography.labelSmall.copy(fontFamily = JetBrainsMonoFontFamily),
                            color = MaterialTheme.colorScheme.onSecondaryContainer.copy(alpha = 0.8f),
                            maxLines = 2,
                            overflow = TextOverflow.Ellipsis,
                        )
                    }
                }
            }
        }
    }
}

@Composable
fun TelemetryDashboardCard(
    status: EncodeStatus,
    progress: EncodingProgress,
    activeJobLabel: String = "Encode",
    batchQueue: List<BatchQueueItem> = emptyList(),
    batchActiveIndex: Int = -1,
    onShareOutput: ((EncodeStatus.Completed) -> Unit)? = null,
    modifier: Modifier = Modifier,
) {
    val (statusText, ledColor) = when (status) {
        EncodeStatus.Idle -> stringResource(R.string.status_idle) to MaterialTheme.colorScheme.onSurfaceVariant
        EncodeStatus.StagingInput -> stringResource(R.string.status_staging) to MaterialTheme.colorScheme.secondary
        EncodeStatus.Encoding -> stringResource(R.string.status_encoding) to MaterialTheme.colorScheme.primary
        EncodeStatus.WritingOutput -> stringResource(R.string.status_writing_output) to MaterialTheme.colorScheme.primary
        is EncodeStatus.Completed -> stringResource(R.string.status_completed) to MaterialTheme.colorScheme.tertiary
        EncodeStatus.Cancelled -> stringResource(R.string.status_cancelled) to MaterialTheme.colorScheme.secondary
        is EncodeStatus.Error -> stringResource(R.string.status_error) to MaterialTheme.colorScheme.error
    }

    StudioSectionCard(
        title = "${stringResource(R.string.section_telemetry)} • $activeJobLabel",
        icon = Icons.Filled.Speed,
        modifier = modifier,
        trailing = {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(6.dp),
            ) {
                Box(
                    modifier = Modifier
                        .size(8.dp)
                        .clip(CircleShape)
                        .background(ledColor),
                )
                Text(
                    text = statusText,
                    style = MaterialTheme.typography.labelMedium,
                    color = ledColor,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        },
    ) {
        // Real progress indicator: determinate ONLY when native C reports percentage >= 0f;
        // honest indeterminate bar when container duration/frame count is unknown (-1f).
        when {
            status is EncodeStatus.Completed -> {
                LinearProgressIndicator(
                    progress = { 1f },
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(8.dp)
                        .clip(RoundedCornerShape(4.dp))
                        .testTag("encode_progress_bar"),
                    color = MaterialTheme.colorScheme.tertiary,
                    trackColor = MaterialTheme.colorScheme.surfaceContainerHigh,
                )
            }

            status.isActive && progress.percentage >= 0f -> {
                LinearProgressIndicator(
                    progress = { (progress.percentage / 100f).coerceIn(0f, 1f) },
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(8.dp)
                        .clip(RoundedCornerShape(4.dp))
                        .testTag("encode_progress_bar"),
                    color = MaterialTheme.colorScheme.primary,
                    trackColor = MaterialTheme.colorScheme.surfaceContainerHigh,
                )
            }

            status.isActive && progress.percentage < 0f -> {
                LinearProgressIndicator(
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(8.dp)
                        .clip(RoundedCornerShape(4.dp))
                        .testTag("encode_progress_indeterminate"),
                    color = MaterialTheme.colorScheme.primary,
                    trackColor = MaterialTheme.colorScheme.surfaceContainerHigh,
                )
            }

            else -> {
                LinearProgressIndicator(
                    progress = {
                        if (progress.percentage >= 0f) (progress.percentage / 100f).coerceIn(0f, 1f) else 0f
                    },
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(8.dp)
                        .clip(RoundedCornerShape(4.dp))
                        .testTag("encode_progress_bar"),
                    color = if (status is EncodeStatus.Error) {
                        MaterialTheme.colorScheme.error
                    } else {
                        MaterialTheme.colorScheme.primary
                    },
                    trackColor = MaterialTheme.colorScheme.surfaceContainerHigh,
                )
            }
        }

        if (status is EncodeStatus.Error) {
            Spacer(modifier = Modifier.height(10.dp))
            Surface(
                shape = RoundedCornerShape(10.dp),
                color = MaterialTheme.colorScheme.errorContainer,
                modifier = Modifier.fillMaxWidth(),
            ) {
                Text(
                    text = status.message,
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onErrorContainer,
                    modifier = Modifier.padding(10.dp),
                )
            }
        }

        Spacer(modifier = Modifier.height(14.dp))

        if (batchQueue.isNotEmpty() && (batchActiveIndex in batchQueue.indices || activeJobLabel.startsWith("Batch"))) {
            val doneCount = batchQueue.count { it.status == BatchItemStatus.COMPLETED }
            val currentName = batchQueue.getOrNull(batchActiveIndex)?.input?.displayName
            Surface(
                shape = RoundedCornerShape(10.dp),
                color = MaterialTheme.colorScheme.primaryContainer.copy(alpha = 0.55f),
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(bottom = 10.dp),
            ) {
                Text(
                    text = if (currentName != null) {
                        "Queue: ${batchActiveIndex + 1}/${batchQueue.size} • $currentName ($doneCount done)"
                    } else {
                        "Batch Summary: $doneCount / ${batchQueue.size} completed"
                    },
                    style = MaterialTheme.typography.labelMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                    color = MaterialTheme.colorScheme.onPrimaryContainer,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.padding(horizontal = 10.dp, vertical = 7.dp),
                )
            }
        }

        val pctDisplay = when {
            status is EncodeStatus.Completed -> "100.0%"
            progress.percentage >= 0f -> String.format(Locale.US, "%.1f%%", progress.percentage)
            status.isActive -> stringResource(R.string.metric_indeterminate)
            else -> "—"
        }

        val frameDisplay = if (progress.totalFrames > 0L) {
            "${progress.currentFrame} / ${progress.totalFrames}"
        } else {
            progress.currentFrame.toString()
        }

        val fpsDisplay = if (progress.encodingFps > 0.0) {
            String.format(Locale.US, "%.1f fps", progress.encodingFps)
        } else {
            "—"
        }

        val speedDisplay = if (progress.encodingSpeed > 0.0) {
            String.format(Locale.US, "%.2fx", progress.encodingSpeed)
        } else {
            "—"
        }

        val quantDisplay = if (progress.avgQuantScale > 0.0) {
            String.format(Locale.US, "%.2f", progress.avgQuantScale)
        } else {
            "—"
        }

        val bitrateDisplay = when {
            progress.outputBitrateKbps >= 1000.0 ->
                String.format(Locale.US, "%.2f Mbps", progress.outputBitrateKbps / 1000.0)
            progress.outputBitrateKbps > 0.0 ->
                String.format(Locale.US, "%.0f kbps", progress.outputBitrateKbps)
            else -> "—"
        }

        val streamPosDisplay = if (progress.currentPtsUs >= 0L) {
            MainViewModel.formatDuration(progress.currentPtsUs / 1000L)
        } else {
            "—"
        }

        val etaDisplay = when {
            status is EncodeStatus.Completed -> "00:00"
            progress.estimatedRemainingMs >= 0L -> MainViewModel.formatDuration(progress.estimatedRemainingMs)
            status == EncodeStatus.Encoding || status == EncodeStatus.StagingInput ->
                stringResource(R.string.metric_calculating)
            else -> "—"
        }

        // 4 rows x 2 spacious telemetry tiles: Progress, Frames, Speed (FPS), Realtime Rate, Elapsed, ETA, Output Written, Avg Q-Scale
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            TelemetryMetricTile(
                label = stringResource(R.string.metric_progress),
                value = pctDisplay,
                highlight = status.isActive || status is EncodeStatus.Completed,
                modifier = Modifier.weight(1f),
            )
            TelemetryMetricTile(
                label = stringResource(R.string.metric_frames),
                value = frameDisplay,
                highlight = false,
                modifier = Modifier.weight(1f),
            )
        }

        Spacer(modifier = Modifier.height(8.dp))

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            TelemetryMetricTile(
                label = stringResource(R.string.metric_fps),
                value = fpsDisplay,
                highlight = status.isActive && progress.encodingFps > 0.0,
                modifier = Modifier.weight(1f),
            )
            TelemetryMetricTile(
                label = stringResource(R.string.metric_speed),
                value = speedDisplay,
                highlight = false,
                modifier = Modifier.weight(1f),
            )
        }

        Spacer(modifier = Modifier.height(8.dp))

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            TelemetryMetricTile(
                label = stringResource(R.string.metric_elapsed),
                value = MainViewModel.formatDuration(progress.elapsedMs),
                highlight = status.isActive,
                modifier = Modifier.weight(1f),
            )
            TelemetryMetricTile(
                label = stringResource(R.string.metric_eta),
                value = etaDisplay,
                highlight = status.isActive && progress.estimatedRemainingMs >= 0L,
                modifier = Modifier.weight(1f),
            )
        }

        Spacer(modifier = Modifier.height(8.dp))

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            TelemetryMetricTile(
                label = stringResource(R.string.metric_written),
                value = MainViewModel.formatBytes(progress.bytesWritten),
                highlight = false,
                modifier = Modifier.weight(1f),
            )
            TelemetryMetricTile(
                label = stringResource(R.string.metric_quant),
                value = quantDisplay,
                highlight = false,
                modifier = Modifier.weight(1f),
            )
        }

        Spacer(modifier = Modifier.height(8.dp))

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            TelemetryMetricTile(
                label = stringResource(R.string.metric_bitrate),
                value = bitrateDisplay,
                highlight = status.isActive && progress.outputBitrateKbps > 0.0,
                modifier = Modifier.weight(1f),
            )
            TelemetryMetricTile(
                label = stringResource(R.string.metric_stream_pos),
                value = streamPosDisplay,
                highlight = false,
                modifier = Modifier.weight(1f),
            )
        }

        if (status is EncodeStatus.Completed && status.outputUri != null && onShareOutput != null) {
            Spacer(modifier = Modifier.height(12.dp))
            OutlinedButton(
                onClick = { onShareOutput(status) },
                modifier = Modifier
                    .fillMaxWidth()
                    .heightIn(min = 48.dp)
                    .testTag("share_output_button"),
                shape = RoundedCornerShape(12.dp),
            ) {
                Icon(
                    imageVector = Icons.Filled.Share,
                    contentDescription = stringResource(R.string.cd_share_output),
                    modifier = Modifier.size(18.dp),
                )
                Spacer(modifier = Modifier.width(8.dp))
                Text(
                    text = status.outputName?.let { "${stringResource(R.string.btn_share_output)} ($it)" }
                        ?: stringResource(R.string.btn_share_output),
                    style = MaterialTheme.typography.labelLarge,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        }
    }
}

@Composable
private fun TelemetryMetricTile(
    label: String,
    value: String,
    highlight: Boolean,
    modifier: Modifier = Modifier,
) {
    Surface(
        modifier = modifier,
        shape = RoundedCornerShape(10.dp),
        color = MaterialTheme.colorScheme.surfaceContainerLowest,
        border = BorderStroke(1.dp, MaterialTheme.colorScheme.outlineVariant),
    ) {
        Column(modifier = Modifier.padding(horizontal = 10.dp, vertical = 8.dp)) {
            Text(
                text = label,
                style = MaterialTheme.typography.labelSmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
            Spacer(modifier = Modifier.height(2.dp))
            Text(
                text = value,
                style = MaterialTheme.typography.titleSmall.copy(
                    fontFamily = JetBrainsMonoFontFamily,
                    fontWeight = FontWeight.SemiBold,
                ),
                color = if (highlight) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.onSurface,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}

@Composable
fun NativeConsoleCard(
    logs: List<LogEntry>,
    onClearLogs: () -> Unit,
    onCopyLogs: (() -> Unit)? = null,
    modifier: Modifier = Modifier,
) {
    val listState = rememberLazyListState()

    LaunchedEffect(logs.lastOrNull()?.id) {
        if (logs.isNotEmpty()) {
            // Direct scrollToItem prevents animation backlog lag during rapid native log bursts
            listState.scrollToItem(logs.lastIndex)
        }
    }

    Card(
        modifier = modifier.fillMaxWidth(),
        shape = RoundedCornerShape(16.dp),
        colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.surface),
        border = BorderStroke(1.dp, MaterialTheme.colorScheme.outlineVariant),
    ) {
        Column(modifier = Modifier.padding(16.dp)) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    modifier = Modifier.weight(1f),
                ) {
                    Icon(
                        imageVector = Icons.Filled.Terminal,
                        contentDescription = null,
                        tint = MaterialTheme.colorScheme.primary,
                        modifier = Modifier.size(20.dp),
                    )
                    Text(
                        text = stringResource(R.string.section_native_log),
                        style = MaterialTheme.typography.titleMedium,
                        color = MaterialTheme.colorScheme.onSurface,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
                Row(verticalAlignment = Alignment.CenterVertically) {
                    if (onCopyLogs != null) {
                        IconButton(
                            onClick = onCopyLogs,
                            enabled = logs.isNotEmpty(),
                            modifier = Modifier.testTag("copy_logs_button"),
                        ) {
                            Icon(
                                imageVector = Icons.Filled.ContentCopy,
                                contentDescription = stringResource(R.string.cd_copy_logs),
                                modifier = Modifier.size(20.dp),
                            )
                        }
                    }
                    IconButton(
                        onClick = onClearLogs,
                        enabled = logs.isNotEmpty(),
                        modifier = Modifier.testTag("clear_logs_button"),
                    ) {
                        Icon(
                            imageVector = Icons.Filled.DeleteSweep,
                            contentDescription = stringResource(R.string.cd_clear_logs),
                            modifier = Modifier.size(20.dp),
                        )
                    }
                }
            }

            Spacer(modifier = Modifier.height(8.dp))

            Surface(
                modifier = Modifier
                    .fillMaxWidth()
                    .heightIn(min = 200.dp, max = 380.dp),
                shape = RoundedCornerShape(12.dp),
                color = MaterialTheme.colorScheme.surfaceContainerLowest,
                border = BorderStroke(1.dp, MaterialTheme.colorScheme.outlineVariant),
            ) {
                if (logs.isEmpty()) {
                    Box(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(24.dp),
                        contentAlignment = Alignment.Center,
                    ) {
                        Column(horizontalAlignment = Alignment.CenterHorizontally) {
                            Icon(
                                imageVector = Icons.Filled.Memory,
                                contentDescription = null,
                                tint = MaterialTheme.colorScheme.onSurfaceVariant.copy(alpha = 0.5f),
                                modifier = Modifier.size(28.dp),
                            )
                            Spacer(modifier = Modifier.height(8.dp))
                            Text(
                                text = stringResource(R.string.empty_log_message),
                                style = MaterialTheme.typography.bodySmall,
                                color = MaterialTheme.colorScheme.onSurfaceVariant,
                            )
                        }
                    }
                } else {
                    LazyColumn(
                        state = listState,
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(10.dp)
                            .testTag("native_console_list"),
                        verticalArrangement = Arrangement.spacedBy(4.dp),
                    ) {
                        items(logs, key = { it.id }) { entry ->
                            LogLineRow(entry = entry)
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun LogLineRow(entry: LogEntry) {
    val msgColor: Color = when (entry.level) {
        PsxAvEncNative.LOG_ERROR -> MaterialTheme.colorScheme.error
        PsxAvEncNative.LOG_WARN -> MaterialTheme.colorScheme.secondary
        PsxAvEncNative.LOG_DEBUG -> MaterialTheme.colorScheme.onSurfaceVariant
        else -> MaterialTheme.colorScheme.onSurface
    }
    val tag = when (entry.level) {
        PsxAvEncNative.LOG_ERROR -> "ERR"
        PsxAvEncNative.LOG_WARN -> "WRN"
        PsxAvEncNative.LOG_DEBUG -> "DBG"
        else -> "INF"
    }

    Row(modifier = Modifier.fillMaxWidth()) {
        Text(
            text = "${entry.timestamp} [$tag]",
            style = MaterialTheme.typography.labelSmall.copy(fontFamily = JetBrainsMonoFontFamily),
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        Spacer(modifier = Modifier.width(8.dp))
        Text(
            text = entry.message,
            style = MaterialTheme.typography.labelSmall.copy(fontFamily = JetBrainsMonoFontFamily),
            color = msgColor,
            modifier = Modifier.weight(1f),
        )
    }
}
