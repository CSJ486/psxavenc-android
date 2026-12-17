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
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.AudioFile
import androidx.compose.material.icons.filled.FolderOpen
import androidx.compose.material.icons.filled.Info
import androidx.compose.material.icons.filled.Movie
import androidx.compose.material.icons.filled.MusicNote
import androidx.compose.material.icons.filled.Save
import androidx.compose.material.icons.filled.Transform
import androidx.compose.material.icons.filled.VideoFile
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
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
import com.example.model.AviVideoCodec
import com.example.model.ConverterConfig
import com.example.model.ConverterMode
import com.example.model.MainUiState
import com.example.model.PsxEngine
import com.example.ui.theme.JetBrainsMonoFontFamily
import com.example.viewmodel.MainViewModel

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun ConverterPane(
    uiState: MainUiState,
    onSelectMode: (ConverterMode) -> Unit,
    onUpdateConfig: ((ConverterConfig) -> ConverterConfig) -> Unit,
    onPickInput: () -> Unit,
    onPickOutput: () -> Unit,
    modifier: Modifier = Modifier,
    includeEngineBanner: Boolean = false,
    onSelectEngine: ((PsxEngine) -> Unit)? = null,
) {
    val editable = !uiState.status.isActive
    val cfg = uiState.converterConfig

    Column(
        modifier = modifier.verticalScroll(rememberScrollState()),
        verticalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        Spacer(modifier = Modifier.height(4.dp))

        if (onSelectEngine != null) {
            EngineChooserCard(
                selectedEngine = uiState.selectedEngine,
                onSelectEngine = onSelectEngine,
                isLoaded = uiState.isNativeLoaded,
                libraryInfo = uiState.nativeLibraryInfo,
                loadError = uiState.nativeLoadError,
                enabled = editable,
            )
        } else if (includeEngineBanner) {
            NativeEngineStatusBanner(
                isLoaded = uiState.isNativeLoaded,
                libraryInfo = uiState.nativeLibraryInfo,
                loadError = uiState.nativeLoadError,
            )
        }


        // 1. Conversion Mode Selector (.STR -> .AVI vs .XA -> .WAV)
        StudioSectionCard(
            title = stringResource(R.string.section_converter_mode),
            icon = Icons.Filled.Transform,
            trailing = {
                Surface(
                    shape = RoundedCornerShape(8.dp),
                    color = MaterialTheme.colorScheme.primaryContainer,
                ) {
                    Text(
                        text = cfg.mode.shortBadge,
                        style = MaterialTheme.typography.labelSmall.copy(
                            fontFamily = JetBrainsMonoFontFamily,
                            fontWeight = FontWeight.Bold,
                        ),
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
                ConverterMode.entries.forEach { mode ->
                    val selected = cfg.mode == mode
                    FilterChip(
                        selected = selected,
                        enabled = editable,
                        onClick = { onSelectMode(mode) },
                        leadingIcon = {
                            Icon(
                                imageVector = if (mode == ConverterMode.STR_TO_AVI) {
                                    Icons.Filled.Movie
                                } else {
                                    Icons.Filled.MusicNote
                                },
                                contentDescription = null,
                                modifier = Modifier.size(18.dp),
                            )
                        },
                        label = {
                            Text(
                                text = mode.label,
                                style = MaterialTheme.typography.labelLarge.copy(fontFamily = JetBrainsMonoFontFamily),
                            )
                        },
                        modifier = Modifier
                            .heightIn(min = 48.dp)
                            .testTag("converter_mode_${mode.name.lowercase()}"),
                        colors = FilterChipDefaults.filterChipColors(
                            selectedContainerColor = MaterialTheme.colorScheme.primary,
                            selectedLabelColor = MaterialTheme.colorScheme.onPrimary,
                            selectedLeadingIconColor = MaterialTheme.colorScheme.onPrimary,
                        ),
                    )
                }
            }

            Spacer(modifier = Modifier.height(8.dp))
            Text(
                text = cfg.mode.description,
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }

        // 2. Converter SAF Input & Output Picker Card
        StudioSectionCard(
            title = stringResource(R.string.section_converter_io),
            icon = Icons.Filled.FolderOpen,
        ) {
            ConverterFileRow(
                label = stringResource(R.string.label_input_file),
                value = uiState.converterInputFile?.let { file ->
                    val sizeStr = file.sizeBytes?.let { " • ${MainViewModel.formatBytes(it)}" } ?: ""
                    "${file.displayName}$sizeStr"
                } ?: cfg.mode.inputHint,
                hasSelection = uiState.converterInputFile != null,
                buttonText = stringResource(R.string.btn_pick_input),
                buttonIcon = if (cfg.mode == ConverterMode.STR_TO_AVI) {
                    Icons.Filled.VideoFile
                } else {
                    Icons.Filled.AudioFile
                },
                enabled = editable,
                testTag = "converter_pick_input_button",
                onClick = onPickInput,
            )

            Spacer(modifier = Modifier.height(12.dp))
            HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
            Spacer(modifier = Modifier.height(12.dp))

            ConverterFileRow(
                label = stringResource(R.string.label_output_file),
                value = uiState.converterOutputFile?.displayName
                    ?: "Tap to save .${cfg.mode.outputExtension.uppercase()} output",
                hasSelection = uiState.converterOutputFile != null,
                buttonText = stringResource(R.string.btn_pick_output),
                buttonIcon = Icons.Filled.Save,
                enabled = editable,
                testTag = "converter_pick_output_button",
                onClick = onPickOutput,
            )
        }

        // 3. Mode-Specific Native Decoder / Muxer Options
        if (cfg.mode == ConverterMode.STR_TO_AVI) {
            StrToAviOptionsCard(
                config = cfg,
                enabled = editable,
                onUpdateConfig = onUpdateConfig,
            )
        } else {
            XaToWavOptionsCard(
                config = cfg,
                enabled = editable,
                onUpdateConfig = onUpdateConfig,
            )
        }

        Spacer(modifier = Modifier.height(16.dp))
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun StrToAviOptionsCard(
    config: ConverterConfig,
    enabled: Boolean,
    onUpdateConfig: ((ConverterConfig) -> ConverterConfig) -> Unit,
) {
    StudioSectionCard(
        title = stringResource(R.string.section_converter_avi_opts),
        icon = Icons.Filled.Movie,
    ) {
        Text(
            text = stringResource(R.string.label_avi_codec),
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
            AviVideoCodec.entries.forEach { codec ->
                FilterChip(
                    selected = config.aviCodec == codec,
                    enabled = enabled,
                    onClick = { onUpdateConfig { it.copy(aviCodec = codec) } },
                    label = {
                        Column(horizontalAlignment = Alignment.CenterHorizontally) {
                            Text(
                                text = codec.label,
                                style = MaterialTheme.typography.labelMedium.copy(
                                    fontFamily = JetBrainsMonoFontFamily,
                                    fontWeight = FontWeight.SemiBold,
                                ),
                            )
                            Text(
                                text = codec.subtitle,
                                style = MaterialTheme.typography.labelSmall,
                            )
                        }
                    },
                    modifier = Modifier
                        .heightIn(min = 48.dp)
                        .testTag("avi_codec_${codec.name.lowercase()}"),
                )
            }
        }

        if (config.aviCodec != AviVideoCodec.FFV1) {
            Spacer(modifier = Modifier.height(12.dp))
            Text(
                text = stringResource(R.string.label_avi_quality),
                style = MaterialTheme.typography.labelMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            Spacer(modifier = Modifier.height(6.dp))
            FlowRow(
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                listOf(
                    2 to "Best (q2)",
                    3 to "High (q3)",
                    5 to "Balanced (q5)",
                    8 to "Compact (q8)",
                ).forEach { (q, label) ->
                    FilterChip(
                        selected = config.aviQuality == q,
                        enabled = enabled,
                        onClick = { onUpdateConfig { it.copy(aviQuality = q) } },
                        label = {
                            Text(
                                text = label,
                                style = MaterialTheme.typography.labelMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                            )
                        },
                        modifier = Modifier
                            .heightIn(min = 48.dp)
                            .testTag("avi_quality_q$q"),
                    )
                }
            }
        }

        Spacer(modifier = Modifier.height(12.dp))
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .heightIn(min = 48.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween,
        ) {
            Text(
                text = stringResource(R.string.label_avi_include_audio),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurface,
                modifier = Modifier.weight(1f),
            )
            Switch(
                checked = config.includeAudioInAvi,
                enabled = enabled,
                onCheckedChange = { checked -> onUpdateConfig { it.copy(includeAudioInAvi = checked) } },
                modifier = Modifier.testTag("avi_include_audio_switch"),
            )
        }

        AnimatedVisibility(visible = config.includeAudioInAvi) {
            Column {
                Spacer(modifier = Modifier.height(10.dp))
                AudioSampleRateSelector(
                    selectedRate = config.audioSampleRate,
                    enabled = enabled,
                    tagPrefix = "avi_audio_rate",
                    onSelectRate = { rate -> onUpdateConfig { it.copy(audioSampleRate = rate) } },
                )
            }
        }

        Spacer(modifier = Modifier.height(12.dp))
        Text(
            text = stringResource(R.string.label_avi_fps),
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
            listOf(
                0 to "Auto",
                15 to "15 fps",
                24 to "24 fps",
                25 to "25 fps",
                30 to "30 fps",
            ).forEach { (fps, label) ->
                FilterChip(
                    selected = config.overrideFps == fps,
                    enabled = enabled,
                    onClick = { onUpdateConfig { it.copy(overrideFps = fps) } },
                    label = {
                        Text(
                            text = label,
                            style = MaterialTheme.typography.labelMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                        )
                    },
                    modifier = Modifier
                        .heightIn(min = 48.dp)
                        .testTag("avi_fps_$fps"),
                )
            }
        }

        Spacer(modifier = Modifier.height(12.dp))
        ConverterInfoBox(text = stringResource(R.string.hint_str_to_avi))
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun XaToWavOptionsCard(
    config: ConverterConfig,
    enabled: Boolean,
    onUpdateConfig: ((ConverterConfig) -> ConverterConfig) -> Unit,
) {
    StudioSectionCard(
        title = stringResource(R.string.section_converter_xa_opts),
        icon = Icons.Filled.MusicNote,
    ) {
        AudioSampleRateSelector(
            selectedRate = config.audioSampleRate,
            enabled = enabled,
            tagPrefix = "xa_audio_rate",
            onSelectRate = { rate -> onUpdateConfig { it.copy(audioSampleRate = rate) } },
        )

        Spacer(modifier = Modifier.height(12.dp))
        Text(
            text = stringResource(R.string.label_wav_bit_depth),
            style = MaterialTheme.typography.labelMedium,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        Spacer(modifier = Modifier.height(6.dp))
        FlowRow(
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            listOf(
                16 to stringResource(R.string.wav_depth_16),
                24 to stringResource(R.string.wav_depth_24),
            ).forEach { (bits, label) ->
                FilterChip(
                    selected = config.wavBitDepth == bits,
                    enabled = enabled,
                    onClick = { onUpdateConfig { it.copy(wavBitDepth = bits) } },
                    label = {
                        Text(
                            text = label,
                            style = MaterialTheme.typography.labelMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                        )
                    },
                    modifier = Modifier
                        .heightIn(min = 48.dp)
                        .testTag("wav_bit_depth_$bits"),
                )
            }
        }

        Spacer(modifier = Modifier.height(12.dp))
        HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
        Spacer(modifier = Modifier.height(8.dp))

        Row(
            modifier = Modifier
                .fillMaxWidth()
                .heightIn(min = 48.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween,
        ) {
            Text(
                text = stringResource(R.string.label_xa_auto_stream),
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurface,
                modifier = Modifier.weight(1f),
            )
            Switch(
                checked = config.xaAutoDetectStream,
                enabled = enabled,
                onCheckedChange = { checked -> onUpdateConfig { it.copy(xaAutoDetectStream = checked) } },
                modifier = Modifier.testTag("xa_auto_stream_switch"),
            )
        }

        if (!config.xaAutoDetectStream) {
            Spacer(modifier = Modifier.height(10.dp))
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                ConverterNumericField(
                    label = stringResource(R.string.label_xa_file_num),
                    value = config.xaFileNumber,
                    enabled = enabled,
                    testTag = "converter_xa_file_input",
                    modifier = Modifier.weight(1f),
                    onValueChange = { v -> onUpdateConfig { it.copy(xaFileNumber = v) } },
                )
                ConverterNumericField(
                    label = stringResource(R.string.label_xa_chan_num),
                    value = config.xaChannelNumber,
                    enabled = enabled,
                    testTag = "converter_xa_channel_input",
                    modifier = Modifier.weight(1f),
                    onValueChange = { v -> onUpdateConfig { it.copy(xaChannelNumber = v) } },
                )
            }
        }

        Spacer(modifier = Modifier.height(12.dp))
        ConverterInfoBox(text = stringResource(R.string.hint_xa_to_wav))
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun AudioSampleRateSelector(
    selectedRate: Int,
    enabled: Boolean,
    tagPrefix: String,
    onSelectRate: (Int) -> Unit,
) {
    Text(
        text = stringResource(R.string.label_converter_audio_rate),
        style = MaterialTheme.typography.labelMedium,
        color = MaterialTheme.colorScheme.onSurfaceVariant,
    )
    Spacer(modifier = Modifier.height(6.dp))
    FlowRow(
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        listOf(
            48000 to stringResource(R.string.audio_rate_48k),
            44100 to stringResource(R.string.audio_rate_44k),
            0 to stringResource(R.string.audio_rate_native),
        ).forEach { (rate, label) ->
            FilterChip(
                selected = selectedRate == rate,
                enabled = enabled,
                onClick = { onSelectRate(rate) },
                label = {
                    Text(
                        text = label,
                        style = MaterialTheme.typography.labelMedium.copy(fontFamily = JetBrainsMonoFontFamily),
                    )
                },
                modifier = Modifier
                    .heightIn(min = 48.dp)
                    .testTag("${tagPrefix}_$rate"),
            )
        }
    }
}

@Composable
private fun ConverterInfoBox(text: String) {
    Surface(
        shape = RoundedCornerShape(10.dp),
        color = MaterialTheme.colorScheme.secondaryContainer.copy(alpha = 0.65f),
        modifier = Modifier.fillMaxWidth(),
    ) {
        Row(
            modifier = Modifier.padding(10.dp),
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
                text = text,
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSecondaryContainer,
            )
        }
    }
}

@Composable
private fun ConverterFileRow(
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

@Composable
private fun ConverterNumericField(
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
