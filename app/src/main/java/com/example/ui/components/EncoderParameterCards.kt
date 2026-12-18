package com.example.ui.components

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.AudioFile
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.ContentCopy
import androidx.compose.material.icons.filled.CreateNewFolder
import androidx.compose.material.icons.filled.ExpandLess
import androidx.compose.material.icons.filled.ExpandMore
import androidx.compose.material.icons.filled.FolderOpen
import androidx.compose.material.icons.filled.HighQuality
import androidx.compose.material.icons.filled.Info
import androidx.compose.material.icons.filled.PlaylistAdd
import androidx.compose.material.icons.filled.Queue
import androidx.compose.material.icons.filled.Save
import androidx.compose.material.icons.filled.Terminal
import androidx.compose.material.icons.filled.Tune
import androidx.compose.material.icons.filled.VideoFile
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.example.R
import com.example.model.BatchItemStatus
import com.example.model.BatchOutputFolder
import com.example.model.BatchQueueItem
import com.example.model.BsVideoCodec
import com.example.model.EncoderConfig
import com.example.model.MediaFileSelection
import com.example.model.PSX_FPS_PRESETS
import com.example.model.PSX_RESOLUTION_PRESETS
import com.example.model.PsxFormat
import com.example.model.SpuLoopMode
import com.example.model.StrVideoQuality
import com.example.model.VideoTune
import com.example.ui.theme.JetBrainsMonoFontFamily
import com.example.viewmodel.MainViewModel

@Composable
fun StudioSectionCard(
    title: String,
    icon: ImageVector,
    modifier: Modifier = Modifier,
    trailing: (@Composable () -> Unit)? = null,
    content: @Composable () -> Unit,
) {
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
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    modifier = Modifier.weight(1f),
                ) {
                    Icon(
                        imageVector = icon,
                        contentDescription = null,
                        tint = MaterialTheme.colorScheme.primary,
                        modifier = Modifier.size(20.dp),
                    )
                    Text(
                        text = title,
                        style = MaterialTheme.typography.titleMedium,
                        color = MaterialTheme.colorScheme.onSurface,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
                trailing?.invoke()
            }
            Spacer(modifier = Modifier.height(12.dp))
            content()
        }
    }
}

@Composable
fun MediaIoCard(
    inputFile: MediaFileSelection?,
    outputFile: MediaFileSelection?,
    enabled: Boolean,
    onPickInput: () -> Unit,
    onPickOutput: () -> Unit,
    modifier: Modifier = Modifier,
) {
    StudioSectionCard(
        title = stringResource(R.string.section_media_io),
        icon = Icons.Filled.FolderOpen,
        modifier = modifier,
    ) {
        FileRowItem(
            label = stringResource(R.string.label_input_file),
            value = inputFile?.let { file ->
                val sizeStr = file.sizeBytes?.let { " • ${MainViewModel.formatBytes(it)}" } ?: ""
                "${file.displayName}$sizeStr"
            } ?: stringResource(R.string.placeholder_no_input),
            hasSelection = inputFile != null,
            buttonText = stringResource(R.string.btn_pick_input),
            buttonIcon = Icons.Filled.VideoFile,
            enabled = enabled,
            testTag = "pick_input_button",
            onClick = onPickInput,
        )

        Spacer(modifier = Modifier.height(12.dp))
        HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
        Spacer(modifier = Modifier.height(12.dp))

        FileRowItem(
            label = stringResource(R.string.label_output_file),
            value = outputFile?.displayName ?: stringResource(R.string.placeholder_no_output),
            hasSelection = outputFile != null,
            buttonText = stringResource(R.string.btn_pick_output),
            buttonIcon = Icons.Filled.Save,
            enabled = enabled,
            testTag = "pick_output_button",
            onClick = onPickOutput,
        )
    }
}

@Composable
fun BatchQueueCard(
    queue: List<BatchQueueItem>,
    outputFolder: BatchOutputFolder?,
    activeIndex: Int,
    enabled: Boolean,
    onAddFiles: () -> Unit,
    onPickFolder: () -> Unit,
    onRemoveItem: (Long) -> Unit,
    onRetryFailed: () -> Unit,
    onClearQueue: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val hasRetryableItems = queue.any {
        it.status == BatchItemStatus.FAILED || it.status == BatchItemStatus.CANCELLED
    }
    StudioSectionCard(
        title = stringResource(R.string.section_batch_queue),
        icon = Icons.Filled.Queue,
        modifier = modifier,
        trailing = {
            if (queue.isNotEmpty()) {
                Row(horizontalArrangement = Arrangement.spacedBy(2.dp)) {
                    if (hasRetryableItems) {
                        TextButton(
                            onClick = onRetryFailed,
                            enabled = enabled,
                            modifier = Modifier
                                .heightIn(min = 48.dp)
                                .testTag("batch_retry_button"),
                        ) {
                            Text(
                                text = stringResource(R.string.btn_retry_batch),
                                style = MaterialTheme.typography.labelLarge,
                            )
                        }
                    }
                    TextButton(
                        onClick = onClearQueue,
                        enabled = enabled,
                        modifier = Modifier
                            .heightIn(min = 48.dp)
                            .testTag("batch_clear_button"),
                    ) {
                        Text(
                            text = stringResource(R.string.btn_clear_batch),
                            style = MaterialTheme.typography.labelLarge,
                        )
                    }
                }
            }
        },
    ) {
        FileRowItem(
            label = stringResource(R.string.btn_pick_batch_folder),
            value = outputFolder?.displayName ?: stringResource(R.string.placeholder_batch_folder),
            hasSelection = outputFolder != null,
            buttonText = stringResource(R.string.btn_pick_batch_folder),
            buttonIcon = Icons.Filled.CreateNewFolder,
            enabled = enabled,
            testTag = "batch_pick_folder_button",
            onClick = onPickFolder,
        )

        Spacer(modifier = Modifier.height(10.dp))

        OutlinedButton(
            onClick = onAddFiles,
            enabled = enabled,
            modifier = Modifier
                .fillMaxWidth()
                .heightIn(min = 48.dp)
                .testTag("batch_add_files_button"),
            shape = RoundedCornerShape(12.dp),
        ) {
            Icon(
                imageVector = Icons.Filled.PlaylistAdd,
                contentDescription = null,
                modifier = Modifier.size(18.dp),
            )
            Spacer(modifier = Modifier.width(8.dp))
            Text(
                text = if (queue.isEmpty()) {
                    stringResource(R.string.btn_add_batch_files)
                } else {
                    "${stringResource(R.string.btn_add_batch_files)} (${queue.size} queued)"
                },
                style = MaterialTheme.typography.labelLarge,
            )
        }

        Spacer(modifier = Modifier.height(10.dp))

        if (queue.isEmpty()) {
            Text(
                text = stringResource(R.string.placeholder_batch_empty),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        } else {
            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                queue.forEachIndexed { index, item ->
                    val isCurrent = index == activeIndex
                    val statusBadge = when (item.status) {
                        BatchItemStatus.PENDING -> "Pending"
                        BatchItemStatus.PROCESSING -> "Encoding…"
                        BatchItemStatus.COMPLETED -> item.outputBytes?.let {
                            "Done • ${MainViewModel.formatBytes(it)}"
                        } ?: "Done"
                        BatchItemStatus.FAILED -> item.errorMessage?.let { "Failed: $it" } ?: "Failed"
                        BatchItemStatus.CANCELLED -> "Cancelled"
                    }
                    val badgeColor = when (item.status) {
                        BatchItemStatus.PROCESSING -> MaterialTheme.colorScheme.primary
                        BatchItemStatus.COMPLETED -> MaterialTheme.colorScheme.tertiary
                        BatchItemStatus.FAILED -> MaterialTheme.colorScheme.error
                        BatchItemStatus.CANCELLED -> MaterialTheme.colorScheme.secondary
                        BatchItemStatus.PENDING -> MaterialTheme.colorScheme.onSurfaceVariant
                    }
                    Surface(
                        shape = RoundedCornerShape(10.dp),
                        color = if (isCurrent) {
                            MaterialTheme.colorScheme.primaryContainer.copy(alpha = 0.45f)
                        } else {
                            MaterialTheme.colorScheme.surfaceContainerLowest
                        },
                        border = BorderStroke(
                            1.dp,
                            if (isCurrent) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.outlineVariant,
                        ),
                        modifier = Modifier.fillMaxWidth(),
                    ) {
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(start = 12.dp, end = 4.dp, top = 6.dp, bottom = 6.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            Column(modifier = Modifier.weight(1f)) {
                                Text(
                                    text = "${index + 1}. ${item.input.displayName}",
                                    style = MaterialTheme.typography.bodyMedium.copy(
                                        fontFamily = JetBrainsMonoFontFamily,
                                    ),
                                    color = MaterialTheme.colorScheme.onSurface,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis,
                                )
                                Text(
                                    text = buildString {
                                        append(statusBadge)
                                        item.input.sizeBytes?.let {
                                            append(" • ")
                                            append(MainViewModel.formatBytes(it))
                                        }
                                    },
                                    style = MaterialTheme.typography.labelSmall,
                                    color = badgeColor,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis,
                                )
                            }
                            IconButton(
                                onClick = { onRemoveItem(item.id) },
                                enabled = enabled,
                                modifier = Modifier.testTag("remove_batch_item_${item.id}"),
                            ) {
                                Icon(
                                    imageVector = Icons.Filled.Close,
                                    contentDescription = stringResource(R.string.cd_remove_batch_item),
                                    modifier = Modifier.size(18.dp),
                                )
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun FileRowItem(
    label: String,
    value: String,
    hasSelection: Boolean,
    buttonText: String,
    buttonIcon: ImageVector,
    enabled: Boolean,
    testTag: String,
    onClick: () -> Unit,
) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Column(modifier = Modifier.weight(1f)) {
            Text(
                text = label,
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            Spacer(modifier = Modifier.height(2.dp))
            Text(
                text = value,
                style = MaterialTheme.typography.bodyMedium.copy(
                    fontFamily = if (hasSelection) JetBrainsMonoFontFamily else MaterialTheme.typography.bodyMedium.fontFamily,
                ),
                color = if (hasSelection) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.onSurfaceVariant,
                maxLines = 2,
                overflow = TextOverflow.Ellipsis,
            )
        }
        OutlinedButton(
            onClick = onClick,
            enabled = enabled,
            modifier = Modifier
                .heightIn(min = 48.dp)
                .testTag(testTag),
            shape = RoundedCornerShape(12.dp),
        ) {
            Icon(
                imageVector = buttonIcon,
                contentDescription = null,
                modifier = Modifier.size(18.dp),
            )
            Spacer(modifier = Modifier.width(6.dp))
            Text(text = buttonText, style = MaterialTheme.typography.labelLarge)
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun FormatSelectorCard(
    selectedFormat: PsxFormat,
    enabled: Boolean,
    onSelectFormat: (PsxFormat) -> Unit,
    modifier: Modifier = Modifier,
) {
    StudioSectionCard(
        title = stringResource(R.string.section_output_format),
        icon = Icons.Filled.Tune,
        modifier = modifier,
        trailing = {
            Surface(
                shape = RoundedCornerShape(8.dp),
                color = MaterialTheme.colorScheme.primaryContainer,
            ) {
                Text(
                    text = selectedFormat.sectorSpec,
                    style = MaterialTheme.typography.labelSmall,
                    color = MaterialTheme.colorScheme.onPrimaryContainer,
                    modifier = Modifier.padding(horizontal = 8.dp, vertical = 4.dp),
                )
            }
        },
    ) {
        FlowRow(
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
            modifier = Modifier.fillMaxWidth(),
        ) {
            PsxFormat.entries.forEach { format ->
                val isSelected = format == selectedFormat
                FilterChip(
                    selected = isSelected,
                    enabled = enabled,
                    onClick = { onSelectFormat(format) },
                    label = {
                        Text(
                            text = format.label,
                            style = MaterialTheme.typography.labelLarge.copy(fontFamily = JetBrainsMonoFontFamily),
                        )
                    },
                    modifier = Modifier
                        .heightIn(min = 48.dp)
                        .testTag("format_chip_${format.cliName}"),
                    colors = FilterChipDefaults.filterChipColors(
                        selectedContainerColor = MaterialTheme.colorScheme.primary,
                        selectedLabelColor = MaterialTheme.colorScheme.onPrimary,
                    ),
                )
            }
        }
        Spacer(modifier = Modifier.height(8.dp))
        Text(
            text = selectedFormat.description,
            style = MaterialTheme.typography.bodySmall,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
    }
}

@Composable
fun VideoOptionsCard(
    config: EncoderConfig,
    enabled: Boolean,
    onUpdateConfig: ((EncoderConfig) -> EncoderConfig) -> Unit,
    modifier: Modifier = Modifier,
) {
    StudioSectionCard(
        title = stringResource(R.string.section_video_options),
        icon = Icons.Filled.HighQuality,
        modifier = modifier,
    ) {
        // BS Video Codec (-v v2|v3|v3dc)
        Text(
            text = stringResource(R.string.label_bs_video_codec),
            style = MaterialTheme.typography.labelMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        Spacer(modifier = Modifier.height(6.dp))
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            BsVideoCodec.entries.forEach { codec ->
                FilterChip(
                    selected = config.videoCodec == codec,
                    enabled = enabled,
                    onClick = { onUpdateConfig { it.copy(videoCodec = codec) } },
                    label = {
                        Column {
                            Text(
                                text = codec.label,
                                style = MaterialTheme.typography.labelMedium.copy(
                                    fontFamily = JetBrainsMonoFontFamily,
                                    fontWeight = FontWeight.SemiBold,
                                ),
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                            )
                            Text(
                                text = codec.subtitle,
                                style = MaterialTheme.typography.labelSmall,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                            )
                        }
                    },
                    modifier = Modifier
                        .weight(1f)
                        .heightIn(min = 48.dp)
                        .testTag("bs_codec_${codec.cliName}"),
                    colors = FilterChipDefaults.filterChipColors(
                        selectedContainerColor = MaterialTheme.colorScheme.primary,
                        selectedLabelColor = MaterialTheme.colorScheme.onPrimary,
                    ),
                )
            }
        }

        Spacer(modifier = Modifier.height(12.dp))

        // HD Resolution presets row
        Text(
            text = stringResource(R.string.label_resolution_presets),
            style = MaterialTheme.typography.labelMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        Spacer(modifier = Modifier.height(6.dp))
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .horizontalScroll(rememberScrollState()),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            PSX_RESOLUTION_PRESETS.forEach { preset ->
                val selected = config.videoWidth == preset.width && config.videoHeight == preset.height
                FilterChip(
                    selected = selected,
                    enabled = enabled,
                    onClick = {
                        onUpdateConfig { it.copy(videoWidth = preset.width, videoHeight = preset.height) }
                    },
                    label = {
                        Column(horizontalAlignment = Alignment.CenterHorizontally) {
                            Text(
                                text = preset.label,
                                style = MaterialTheme.typography.labelMedium.copy(
                                    fontFamily = JetBrainsMonoFontFamily,
                                    fontWeight = FontWeight.SemiBold,
                                ),
                            )
                            Text(
                                text = preset.note,
                                style = MaterialTheme.typography.labelSmall,
                            )
                        }
                    },
                    modifier = Modifier
                        .heightIn(min = 48.dp)
                        .testTag("res_preset_${preset.width}x${preset.height}"),
                )
            }
        }

        Spacer(modifier = Modifier.height(12.dp))

        // Width & Height custom inputs
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            NumericInputField(
                label = stringResource(R.string.label_width),
                value = config.videoWidth,
                enabled = enabled,
                testTag = "video_width_input",
                modifier = Modifier.weight(1f),
                onValueChange = { w -> onUpdateConfig { it.copy(videoWidth = w) } },
            )
            NumericInputField(
                label = stringResource(R.string.label_height),
                value = config.videoHeight,
                enabled = enabled,
                testTag = "video_height_input",
                modifier = Modifier.weight(1f),
                onValueChange = { h -> onUpdateConfig { it.copy(videoHeight = h) } },
            )
        }

        Spacer(modifier = Modifier.height(10.dp))

        // MDEC 65,535-word HD advisory & Live Bitrate / MB-per-minute Budget Advisor
        val budgetEstimate = remember(config) { MainViewModel.estimateStreamBudgetSummary(config) }
        val resolutionHint = if (budgetEstimate.isHighPressureForCd) {
            "Standard ${config.format.label} uses a CD-ROM VBR sector buffer (${budgetEstimate.summaryLine}). " +
                "Tap Fit 320×240 for crisp, block-free PS1 playback."
        } else {
            "${budgetEstimate.summaryLine} • ${stringResource(R.string.hint_hd_mdec_limit)}"
        }
        Surface(
            shape = RoundedCornerShape(10.dp),
            color = MaterialTheme.colorScheme.secondaryContainer.copy(alpha = 0.65f),
            modifier = Modifier.fillMaxWidth(),
        ) {
            Column(
                modifier = Modifier.padding(10.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                Row(
                    verticalAlignment = Alignment.Top,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Icon(
                        imageVector = Icons.Filled.Info,
                        contentDescription = null,
                        tint = MaterialTheme.colorScheme.secondary,
                        modifier = Modifier.size(18.dp),
                    )
                    Text(
                        text = resolutionHint,
                        style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSecondaryContainer,
                    )
                }
                if (budgetEstimate.isHighPressureForCd) {
                    FilterChip(
                        selected = false,
                        enabled = enabled,
                        onClick = {
                            onUpdateConfig { it.copy(videoWidth = 320, videoHeight = 240) }
                        },
                        label = {
                            Text(
                                text = stringResource(R.string.btn_fit_320x240),
                                style = MaterialTheme.typography.labelLarge.copy(fontFamily = JetBrainsMonoFontFamily),
                            )
                        },
                        modifier = Modifier
                            .heightIn(min = 48.dp)
                            .testTag("advisor_fit_320x240_button"),
                    )
                }
            }
        }

        Spacer(modifier = Modifier.height(12.dp))

        // Ignore Aspect Ratio (-I)
        SwitchRowItem(
            label = stringResource(R.string.label_ignore_aspect),
            checked = config.ignoreAspectRatio,
            enabled = enabled,
            testTag = "ignore_aspect_switch",
            onCheckedChange = { checked -> onUpdateConfig { it.copy(ignoreAspectRatio = checked) } },
        )

        Spacer(modifier = Modifier.height(12.dp))

        // Frame rate presets + num/den (-r)
        Text(
            text = stringResource(R.string.label_fps),
            style = MaterialTheme.typography.labelMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        Spacer(modifier = Modifier.height(6.dp))
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .horizontalScroll(rememberScrollState()),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            PSX_FPS_PRESETS.forEach { preset ->
                val selected = config.videoFpsNum == preset.num && config.videoFpsDen == preset.den
                FilterChip(
                    selected = selected,
                    enabled = enabled,
                    onClick = {
                        onUpdateConfig { it.copy(videoFpsNum = preset.num, videoFpsDen = preset.den) }
                    },
                    label = {
                        Text(
                            text = "${preset.label} fps",
                            style = MaterialTheme.typography.labelMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                        )
                    },
                    modifier = Modifier
                        .heightIn(min = 48.dp)
                        .testTag("fps_preset_${preset.label}"),
                )
            }
        }
        Spacer(modifier = Modifier.height(8.dp))
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            NumericInputField(
                label = stringResource(R.string.label_fps_num),
                value = config.videoFpsNum,
                enabled = enabled,
                testTag = "fps_num_input",
                modifier = Modifier.weight(1f),
                onValueChange = { n -> onUpdateConfig { it.copy(videoFpsNum = n) } },
            )
            NumericInputField(
                label = stringResource(R.string.label_fps_den),
                value = config.videoFpsDen,
                enabled = enabled,
                testTag = "fps_den_input",
                modifier = Modifier.weight(1f),
                onValueChange = { d -> onUpdateConfig { it.copy(videoFpsDen = d) } },
            )
        }

        Spacer(modifier = Modifier.height(12.dp))

        if (!config.format.isSbsVideo) {
            // CD-ROM speed (-x 1|2)
            Text(
                text = stringResource(R.string.label_cd_speed),
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            Spacer(modifier = Modifier.height(6.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                listOf(1, 2).forEach { speed ->
                    FilterChip(
                        selected = config.cdSpeed == speed,
                        enabled = enabled,
                        onClick = { onUpdateConfig { it.copy(cdSpeed = speed) } },
                        label = {
                            Text(
                                text = "${speed}x CD-ROM",
                                style = MaterialTheme.typography.labelMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                            )
                        },
                        modifier = Modifier
                            .heightIn(min = 48.dp)
                            .testTag("cd_speed_${speed}x"),
                    )
                }
            }

            Spacer(modifier = Modifier.height(12.dp))

            // Video STR Quality (Auto buffered q1-q8 / High q1 / Medium q4 / Low q8)
            Text(
                text = stringResource(R.string.label_str_video_quality),
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            Spacer(modifier = Modifier.height(6.dp))
            Column(
                modifier = Modifier.fillMaxWidth(),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                StrVideoQuality.entries.chunked(2).forEach { rowItems ->
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        rowItems.forEach { quality ->
                            FilterChip(
                                selected = config.videoQuality == quality,
                                enabled = enabled,
                                onClick = { onUpdateConfig { it.copy(videoQuality = quality) } },
                                label = {
                                    Column {
                                        Text(
                                            text = quality.label,
                                            style = MaterialTheme.typography.labelLarge.copy(
                                                fontFamily = JetBrainsMonoFontFamily,
                                                fontWeight = FontWeight.SemiBold,
                                            ),
                                            maxLines = 1,
                                            overflow = TextOverflow.Ellipsis,
                                        )
                                        Text(
                                            text = quality.subtitle,
                                            style = MaterialTheme.typography.labelSmall,
                                            maxLines = 1,
                                            overflow = TextOverflow.Ellipsis,
                                        )
                                    }
                                },
                                modifier = Modifier
                                    .weight(1f)
                                    .heightIn(min = 48.dp)
                                    .testTag("str_video_quality_${quality.name.lowercase()}"),
                                colors = FilterChipDefaults.filterChipColors(
                                    selectedContainerColor = MaterialTheme.colorScheme.primary,
                                    selectedLabelColor = MaterialTheme.colorScheme.onPrimary,
                                ),
                            )
                        }
                    }
                }
            }

            Spacer(modifier = Modifier.height(12.dp))

            // STR Video Chunk ID (-T 0x8001 default)
            Hex16InputField(
                label = stringResource(R.string.label_str_video_id),
                value = config.strVideoId,
                enabled = enabled,
                testTag = "str_video_id_input",
                modifier = Modifier.fillMaxWidth(),
                onValueChange = { id -> onUpdateConfig { it.copy(strVideoId = id) } },
            )

            if (config.format.hasAudio) {
                Spacer(modifier = Modifier.height(8.dp))
                SwitchRowItem(
                    label = stringResource(R.string.label_trailing_audio),
                    checked = config.trailingAudio,
                    enabled = enabled,
                    testTag = "trailing_audio_switch",
                    onCheckedChange = { checked -> onUpdateConfig { it.copy(trailingAudio = checked) } },
                )
            }
        } else {
            // SBS / SBS2 frame size (-a)
            NumericInputField(
                label = stringResource(R.string.label_alignment),
                value = config.alignment,
                enabled = enabled,
                testTag = "sbs_alignment_input",
                modifier = Modifier.fillMaxWidth(),
                onValueChange = { a -> onUpdateConfig { it.copy(alignment = a) } },
            )
        }

        Spacer(modifier = Modifier.height(12.dp))

        // Video Tune (Balanced / Crisp / Compact noise & MB optimizer)
        Text(
            text = stringResource(R.string.label_video_tune),
            style = MaterialTheme.typography.labelMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        Spacer(modifier = Modifier.height(6.dp))
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            VideoTune.entries.forEach { tune ->
                FilterChip(
                    selected = config.videoTune == tune,
                    enabled = enabled,
                    onClick = { onUpdateConfig { it.copy(videoTune = tune) } },
                    label = {
                        Column {
                            Text(
                                text = tune.label,
                                style = MaterialTheme.typography.labelMedium.copy(
                                    fontFamily = JetBrainsMonoFontFamily,
                                    fontWeight = FontWeight.SemiBold,
                                ),
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                            )
                            Text(
                                text = tune.subtitle,
                                style = MaterialTheme.typography.labelSmall,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                            )
                        }
                    },
                    modifier = Modifier
                        .weight(1f)
                        .heightIn(min = 48.dp)
                        .testTag("video_tune_${tune.name.lowercase()}"),
                    colors = FilterChipDefaults.filterChipColors(
                        selectedContainerColor = MaterialTheme.colorScheme.primary,
                        selectedLabelColor = MaterialTheme.colorScheme.onPrimary,
                    ),
                )
            }
        }

        Spacer(modifier = Modifier.height(8.dp))

        SwitchRowItem(
            label = stringResource(R.string.label_turbo_multicore),
            checked = config.turboMultiCore,
            enabled = enabled,
            testTag = "turbo_multicore_switch",
            onCheckedChange = { checked -> onUpdateConfig { it.copy(turboMultiCore = checked) } },
        )
    }
}

@Composable
fun AudioOptionsCard(
    config: EncoderConfig,
    enabled: Boolean,
    onUpdateConfig: ((EncoderConfig) -> EncoderConfig) -> Unit,
    modifier: Modifier = Modifier,
) {
    StudioSectionCard(
        title = stringResource(R.string.section_audio_options),
        icon = Icons.Filled.AudioFile,
        modifier = modifier,
    ) {
        if (config.format.isXaAudio) {
            // XA-ADPCM frequency (18900 or 37800 Hz)
            Text(
                text = stringResource(R.string.label_sample_rate),
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            Spacer(modifier = Modifier.height(6.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                listOf(18900, 37800).forEach { hz ->
                    FilterChip(
                        selected = config.frequency == hz,
                        enabled = enabled,
                        onClick = { onUpdateConfig { it.copy(frequency = hz) } },
                        label = {
                            Text(
                                text = "$hz Hz",
                                style = MaterialTheme.typography.labelMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                            )
                        },
                        modifier = Modifier
                            .heightIn(min = 48.dp)
                            .testTag("xa_freq_$hz"),
                    )
                }
            }

            Spacer(modifier = Modifier.height(12.dp))

            // Bit depth (-b 4|8)
            Text(
                text = stringResource(R.string.label_bit_depth),
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            Spacer(modifier = Modifier.height(6.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                listOf(4, 8).forEach { bits ->
                    FilterChip(
                        selected = config.bitsPerSample == bits,
                        enabled = enabled,
                        onClick = { onUpdateConfig { it.copy(bitsPerSample = bits) } },
                        label = {
                            Text(
                                text = "${bits}-bit",
                                style = MaterialTheme.typography.labelMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                            )
                        },
                        modifier = Modifier
                            .heightIn(min = 48.dp)
                            .testTag("xa_bits_$bits"),
                    )
                }
            }

            Spacer(modifier = Modifier.height(12.dp))

            // Channels (-c 1|2)
            Text(
                text = stringResource(R.string.label_channels),
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            Spacer(modifier = Modifier.height(6.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                listOf(1 to "Mono", 2 to "Stereo").forEach { (ch, label) ->
                    FilterChip(
                        selected = config.channels == ch,
                        enabled = enabled,
                        onClick = { onUpdateConfig { it.copy(channels = ch) } },
                        label = { Text(text = label, style = MaterialTheme.typography.labelMedium) },
                        modifier = Modifier
                            .heightIn(min = 48.dp)
                            .testTag("xa_channels_$ch"),
                    )
                }
            }

            Spacer(modifier = Modifier.height(12.dp))

            // XA File Number (-F 0-255) & Channel Number (-C 0-31)
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                NumericInputField(
                    label = stringResource(R.string.label_xa_file_num),
                    value = config.fileNumber,
                    enabled = enabled,
                    testTag = "xa_file_number_input",
                    modifier = Modifier.weight(1f),
                    onValueChange = { v -> onUpdateConfig { it.copy(fileNumber = v) } },
                )
                NumericInputField(
                    label = stringResource(R.string.label_xa_chan_num),
                    value = config.channelNumber,
                    enabled = enabled,
                    testTag = "xa_channel_number_input",
                    modifier = Modifier.weight(1f),
                    onValueChange = { v -> onUpdateConfig { it.copy(channelNumber = v) } },
                )
            }
        } else if (config.format.isSpuAudio) {
            // SPU / VAG frequency presets + custom Hz
            Text(
                text = stringResource(R.string.label_sample_rate),
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            Spacer(modifier = Modifier.height(6.dp))
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                listOf(11025, 22050, 32000, 44100).forEach { hz ->
                    FilterChip(
                        selected = config.frequency == hz,
                        enabled = enabled,
                        onClick = { onUpdateConfig { it.copy(frequency = hz) } },
                        label = {
                            Text(
                                text = "$hz Hz",
                                style = MaterialTheme.typography.labelMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                            )
                        },
                        modifier = Modifier
                            .heightIn(min = 48.dp)
                            .testTag("spu_freq_$hz"),
                    )
                }
            }
            Spacer(modifier = Modifier.height(8.dp))
            NumericInputField(
                label = stringResource(R.string.label_sample_rate),
                value = config.frequency,
                enabled = enabled,
                testTag = "spu_freq_input",
                modifier = Modifier.fillMaxWidth(),
                onValueChange = { hz -> onUpdateConfig { it.copy(frequency = hz) } },
            )

            if (config.format.isInterleavedSpu) {
                Spacer(modifier = Modifier.height(12.dp))
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    NumericInputField(
                        label = stringResource(R.string.label_channels),
                        value = config.channels,
                        enabled = enabled,
                        testTag = "spui_channels_input",
                        modifier = Modifier.weight(1f),
                        onValueChange = { ch -> onUpdateConfig { it.copy(channels = ch) } },
                    )
                    NumericInputField(
                        label = stringResource(R.string.label_interleave),
                        value = config.interleave,
                        enabled = enabled,
                        testTag = "spui_interleave_input",
                        modifier = Modifier.weight(1f),
                        onValueChange = { il -> onUpdateConfig { it.copy(interleave = il) } },
                    )
                    NumericInputField(
                        label = stringResource(R.string.label_alignment),
                        value = config.alignment,
                        enabled = enabled,
                        testTag = "spui_alignment_input",
                        modifier = Modifier.weight(1f),
                        onValueChange = { al -> onUpdateConfig { it.copy(alignment = al) } },
                    )
                }
            } else {
                Spacer(modifier = Modifier.height(12.dp))
                NumericInputField(
                    label = stringResource(R.string.label_alignment),
                    value = config.alignment,
                    enabled = enabled,
                    testTag = "spu_alignment_input",
                    modifier = Modifier.fillMaxWidth(),
                    onValueChange = { al -> onUpdateConfig { it.copy(alignment = al) } },
                )
            }

            Spacer(modifier = Modifier.height(12.dp))
            Text(
                text = stringResource(R.string.label_spu_loop_mode),
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            Spacer(modifier = Modifier.height(6.dp))
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                SpuLoopMode.entries.forEach { mode ->
                    FilterChip(
                        selected = config.spuLoopMode == mode,
                        enabled = enabled,
                        onClick = { onUpdateConfig { it.copy(spuLoopMode = mode) } },
                        label = {
                            Column {
                                Text(
                                    text = mode.label,
                                    style = MaterialTheme.typography.labelMedium.copy(
                                        fontWeight = FontWeight.SemiBold,
                                    ),
                                )
                                Text(
                                    text = mode.subtitle,
                                    style = MaterialTheme.typography.labelSmall,
                                )
                            }
                        },
                        modifier = Modifier
                            .heightIn(min = 48.dp)
                            .testTag("spu_loop_mode_${mode.name.lowercase()}"),
                        colors = FilterChipDefaults.filterChipColors(
                            selectedContainerColor = MaterialTheme.colorScheme.primary,
                            selectedLabelColor = MaterialTheme.colorScheme.onPrimary,
                        ),
                    )
                }
            }

            if (config.spuLoopMode == SpuLoopMode.MANUAL) {
                Spacer(modifier = Modifier.height(8.dp))
                NumericInputField(
                    label = stringResource(R.string.label_loop_point_ms),
                    value = config.loopPointMs,
                    enabled = enabled,
                    testTag = "spu_loop_point_ms_input",
                    modifier = Modifier.fillMaxWidth(),
                    onValueChange = { ms -> onUpdateConfig { it.copy(loopPointMs = ms) } },
                )
            }

            Spacer(modifier = Modifier.height(8.dp))
            SwitchRowItem(
                label = stringResource(R.string.label_no_leading_dummy),
                checked = config.noLeadingDummy,
                enabled = enabled,
                testTag = "spu_no_leading_dummy_switch",
                onCheckedChange = { checked -> onUpdateConfig { it.copy(noLeadingDummy = checked) } },
            )
        }
    }
}

@Composable
fun AdvancedAndCliCard(
    config: EncoderConfig,
    inputName: String?,
    outputName: String?,
    enabled: Boolean,
    onUpdateConfig: ((EncoderConfig) -> EncoderConfig) -> Unit,
    onCopyCli: (String) -> Unit,
    modifier: Modifier = Modifier,
) {
    var expanded by remember { mutableStateOf(false) }
    val cliPreview = remember(config, inputName, outputName) {
        config.toCliPreview(inputName, outputName)
    }

    StudioSectionCard(
        title = stringResource(R.string.section_cli_preview),
        icon = Icons.Filled.Terminal,
        modifier = modifier,
        trailing = {
            Row(verticalAlignment = Alignment.CenterVertically) {
                IconButton(
                    onClick = { onCopyCli(cliPreview) },
                    modifier = Modifier.testTag("copy_cli_button"),
                ) {
                    Icon(
                        imageVector = Icons.Filled.ContentCopy,
                        contentDescription = stringResource(R.string.cd_copy_command),
                        tint = MaterialTheme.colorScheme.primary,
                        modifier = Modifier.size(20.dp),
                    )
                }
                IconButton(
                    onClick = { expanded = !expanded },
                    modifier = Modifier.testTag("toggle_advanced_button"),
                ) {
                    Icon(
                        imageVector = if (expanded) Icons.Filled.ExpandLess else Icons.Filled.ExpandMore,
                        contentDescription = stringResource(R.string.section_advanced_options),
                        modifier = Modifier.size(22.dp),
                    )
                }
            }
        },
    ) {
        Surface(
            shape = RoundedCornerShape(10.dp),
            color = MaterialTheme.colorScheme.surfaceContainerLowest,
            border = BorderStroke(1.dp, MaterialTheme.colorScheme.outlineVariant),
            modifier = Modifier.fillMaxWidth(),
        ) {
            Text(
                text = cliPreview,
                style = MaterialTheme.typography.labelSmall.copy(fontFamily = JetBrainsMonoFontFamily),
                color = MaterialTheme.colorScheme.primary,
                modifier = Modifier.padding(12.dp),
            )
        }

        AnimatedVisibility(visible = expanded) {
            Column(modifier = Modifier.padding(top = 12.dp)) {
                SwitchRowItem(
                    label = stringResource(R.string.label_quiet_mode),
                    checked = config.quiet,
                    enabled = enabled,
                    testTag = "quiet_mode_switch",
                    onCheckedChange = { checked -> onUpdateConfig { it.copy(quiet = checked) } },
                )
                if (config.format.hasVideo) {
                    Spacer(modifier = Modifier.height(8.dp))
                    OutlinedTextField(
                        value = config.swscaleOptions,
                        onValueChange = { s -> onUpdateConfig { it.copy(swscaleOptions = s) } },
                        enabled = enabled,
                        singleLine = true,
                        label = { Text(stringResource(R.string.label_swscale_opts)) },
                        placeholder = { Text("e.g. sws_flags=lanczos") },
                        modifier = Modifier
                            .fillMaxWidth()
                            .testTag("swscale_options_input"),
                    )
                }
                if (config.format.hasAudio) {
                    Spacer(modifier = Modifier.height(8.dp))
                    OutlinedTextField(
                        value = config.swresampleOptions,
                        onValueChange = { r -> onUpdateConfig { it.copy(swresampleOptions = r) } },
                        enabled = enabled,
                        singleLine = true,
                        label = { Text(stringResource(R.string.label_swresample_opts)) },
                        placeholder = { Text("e.g. dither_method=triangular") },
                        modifier = Modifier
                            .fillMaxWidth()
                            .testTag("swresample_options_input"),
                    )
                }
            }
        }
    }
}

@Composable
private fun NumericInputField(
    label: String,
    value: Int,
    enabled: Boolean,
    testTag: String,
    modifier: Modifier = Modifier,
    onValueChange: (Int) -> Unit,
) {
    var text by remember { mutableStateOf(value.toString()) }
    LaunchedEffect(value) {
        if (text.toIntOrNull() != value) {
            text = value.toString()
        }
    }
    OutlinedTextField(
        value = text,
        onValueChange = { raw ->
            val filtered = raw.filter { it.isDigit() }
            text = filtered
            filtered.toIntOrNull()?.let(onValueChange)
        },
        enabled = enabled,
        singleLine = true,
        label = { Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis) },
        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Number),
        textStyle = MaterialTheme.typography.bodyMedium.copy(fontFamily = JetBrainsMonoFontFamily),
        modifier = modifier.testTag(testTag),
    )
}

@Composable
private fun Hex16InputField(
    label: String,
    value: Int,
    enabled: Boolean,
    testTag: String,
    modifier: Modifier = Modifier,
    onValueChange: (Int) -> Unit,
) {
    var text by remember { mutableStateOf("%04X".format(value and 0xFFFF)) }
    LaunchedEffect(value) {
        val parsed = text.toIntOrNull(16)
        if (parsed != (value and 0xFFFF)) {
            text = "%04X".format(value and 0xFFFF)
        }
    }
    OutlinedTextField(
        value = text,
        onValueChange = { raw ->
            val cleaned = raw.removePrefix("0x").removePrefix("0X")
                .filter { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' }
                .take(4)
                .uppercase()
            text = cleaned
            cleaned.toIntOrNull(16)?.let { parsed ->
                onValueChange(parsed.coerceIn(0, 0xFFFF))
            }
        },
        enabled = enabled,
        singleLine = true,
        prefix = { Text("0x", style = MaterialTheme.typography.bodyMedium.copy(fontFamily = JetBrainsMonoFontFamily)) },
        label = { Text(label, maxLines = 1, overflow = TextOverflow.Ellipsis) },
        textStyle = MaterialTheme.typography.bodyMedium.copy(fontFamily = JetBrainsMonoFontFamily),
        modifier = modifier.testTag(testTag),
    )
}

@Composable
private fun SwitchRowItem(
    label: String,
    checked: Boolean,
    enabled: Boolean,
    testTag: String,
    onCheckedChange: (Boolean) -> Unit,
) {
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .heightIn(min = 48.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.SpaceBetween,
    ) {
        Text(
            text = label,
            style = MaterialTheme.typography.bodyMedium,
            color = MaterialTheme.colorScheme.onSurface,
            modifier = Modifier.weight(1f),
        )
        Switch(
            checked = checked,
            enabled = enabled,
            onCheckedChange = onCheckedChange,
            modifier = Modifier.testTag(testTag),
        )
    }
}
