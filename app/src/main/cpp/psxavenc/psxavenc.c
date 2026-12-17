/*
psxavenc: MDEC video + SPU/XA-ADPCM audio encoder frontend
Android NDK re-entrant library wrapper preserving ggieggie/psxavenc-hd + WonderfulToolchain/psxavenc updates.

Copyright (c) 2019, 2020 Adrian "asie" Siekierka
Copyright (c) 2019 Ben "GreaseMonkey" Russell
Copyright (c) 2023, 2025 spicyjpeg

This software is provided 'as-is', without any express or implied
warranty. In no event will the authors be held liable for any damages
arising from the use of this software.

Permission is granted to anyone to use this software for any purpose,
including commercial applications, and to alter it and redistribute it
freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must not
   claim that you wrote the original software. If you use this software
   in a product, an acknowledgment in the product documentation would be
   appreciated but is not required.
2. Altered source versions must be plainly marked as such, and must not
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
*/

#include "common.h"

#ifdef __ANDROID__
#include <android/log.h>
#define PSXAVENC_LOG_TAG "psxavenc"
#endif

static const char *format_names[NUM_FORMATS] = {
	"xa", "xacd",
	"spu", "spui",
	"vag", "vagi",
	"str2", "str2cd",
	"sbs2",
	"str", "strcd",
	"strv", "sbs"
};

static const char *bs_codec_labels[NUM_BS_CODECS] = {
	"BS v2",
	"BS v3",
	"BS v3 (with DC wrapping)"
};

// Thread-local active settings pointer for routing FFmpeg av_log into Logcat + JNI log callback
static _Thread_local settings_t *tls_active_settings = NULL;

int64_t psxavenc_monotonic_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((int64_t)ts.tv_sec * 1000LL) + ((int64_t)ts.tv_nsec / 1000000LL);
}

bool psxavenc_is_cancelled(const settings_t *settings)
{
	if (settings == NULL || settings->cancel_flag == NULL)
	{
		return false;
	}
	return atomic_load(settings->cancel_flag);
}

void psxavenc_log(settings_t *settings, int level, const char *fmt, ...)
{
	char msg[1024];
	va_list args;
	va_start(args, fmt);
	vsnprintf(msg, sizeof(msg), fmt, args);
	va_end(args);

	// Trim trailing CR/LF for clean log lines
	size_t len = strlen(msg);
	while (len > 0 && (msg[len - 1] == '\n' || msg[len - 1] == '\r'))
	{
		msg[--len] = '\0';
	}
	if (len == 0)
	{
		return;
	}

#ifdef __ANDROID__
	int prio = ANDROID_LOG_INFO;
	switch (level)
	{
	case PSXAVENC_LOG_DEBUG: prio = ANDROID_LOG_DEBUG; break;
	case PSXAVENC_LOG_INFO:  prio = ANDROID_LOG_INFO;  break;
	case PSXAVENC_LOG_WARN:  prio = ANDROID_LOG_WARN;  break;
	case PSXAVENC_LOG_ERROR: prio = ANDROID_LOG_ERROR; break;
	}
	__android_log_print(prio, PSXAVENC_LOG_TAG, "%s", msg);
#else
	fprintf(stderr, "%s\n", msg);
#endif

	if (settings != NULL && settings->log_cb != NULL)
	{
		settings->log_cb(level, msg, settings->callback_user_data);
	}
}

void psxavenc_set_error(settings_t *settings, int code, const char *fmt, ...)
{
	if (settings == NULL)
	{
		return;
	}
	if (settings->error_code == PSXAVENC_OK)
	{
		settings->error_code = code;
	}

	va_list args;
	va_start(args, fmt);
	vsnprintf(settings->error_message, sizeof(settings->error_message), fmt, args);
	va_end(args);

	psxavenc_log(settings, PSXAVENC_LOG_ERROR, "%s", settings->error_message);
}

static void ffmpeg_av_log_bridge(void *ptr, int level, const char *fmt, va_list vl)
{
	if (level > av_log_get_level())
	{
		return;
	}

	char line[1024];
	int print_prefix = 1;
	av_log_format_line2(ptr, level, fmt, vl, line, (int)sizeof(line), &print_prefix);

	int mapped_level = PSXAVENC_LOG_INFO;
	if (level <= AV_LOG_ERROR)
	{
		mapped_level = PSXAVENC_LOG_ERROR;
	}
	else if (level <= AV_LOG_WARNING)
	{
		mapped_level = PSXAVENC_LOG_WARN;
	}
	else if (level >= AV_LOG_DEBUG)
	{
		mapped_level = PSXAVENC_LOG_DEBUG;
	}

	psxavenc_log(tls_active_settings, mapped_level, "[ffmpeg] %s", line);
}

void psxavenc_report_progress(
	settings_t *settings,
	int64_t current_frame,
	int64_t current_pts_us,
	double avg_quant_scale,
	double encoding_speed,
	bool force
)
{
	if (settings == NULL || settings->progress_cb == NULL)
	{
		return;
	}

	int64_t now_ms = psxavenc_monotonic_ms();
	if (!force && (now_ms - settings->last_progress_report_ms) < 80)
	{
		return;
	}
	settings->last_progress_report_ms = now_ms;

	float percentage = -1.0f;
	if (settings->total_duration_us > 0 && current_pts_us >= 0)
	{
		double pct = ((double)current_pts_us * 100.0) / (double)settings->total_duration_us;
		if (pct < 0.0) pct = 0.0;
		if (pct > 99.9) pct = 99.9;
		percentage = (float)pct;
	}
	else if (settings->total_frames > 0 && current_frame >= 0)
	{
		double pct = ((double)current_frame * 100.0) / (double)settings->total_frames;
		if (pct < 0.0) pct = 0.0;
		if (pct > 99.9) pct = 99.9;
		percentage = (float)pct;
	}

	settings->progress_cb(
		current_frame,
		settings->total_frames,
		current_pts_us,
		settings->total_duration_us,
		settings->bytes_written,
		percentage,
		avg_quant_scale,
		encoding_speed,
		settings->callback_user_data
	);
}

static bool apply_and_validate_config(settings_t *settings, const psxavenc_android_config_t *config)
{
	if (config == NULL || config->input_path == NULL || config->output_path == NULL || config->format_name == NULL)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Missing required input path, output path, or format");
		return false;
	}

	settings->quiet = config->quiet;
	settings->show_progress = !config->quiet;
	settings->output_path = config->output_path;

	settings->format = -1;
	for (int i = 0; i < NUM_FORMATS; i++)
	{
		if (strcmp(config->format_name, format_names[i]) == 0)
		{
			settings->format = i;
			break;
		}
	}
	if (settings->format < 0)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid format: %s", config->format_name);
		return false;
	}

	settings->file_number = config->file_number;
	if (settings->file_number < 0 || settings->file_number > 255)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid file number: %d (must be 0-255)", settings->file_number);
		return false;
	}

	settings->channel_number = config->channel_number;
	if (settings->channel_number < 0 || settings->channel_number > 31)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid channel number: %d (must be 0-31)", settings->channel_number);
		return false;
	}

	settings->cd_speed = (config->cd_speed > 0) ? config->cd_speed : 2;
	if (settings->cd_speed < 1 || settings->cd_speed > 2)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid CD-ROM speed: %d (must be 1 or 2)", settings->cd_speed);
		return false;
	}

	if (config->frequency > 0)
	{
		settings->frequency = config->frequency;
	}
	else if (
		settings->format == FORMAT_XA ||
		settings->format == FORMAT_XACD ||
		settings->format == FORMAT_STR ||
		settings->format == FORMAT_STRCD ||
		settings->format == FORMAT_STR2 ||
		settings->format == FORMAT_STR2CD
	)
	{
		settings->frequency = PSX_AUDIO_XA_FREQ_DOUBLE;
	}
	else
	{
		settings->frequency = 44100;
	}

	settings->bits_per_sample = (config->bits_per_sample > 0) ? config->bits_per_sample : 4;
	if (settings->bits_per_sample != 4 && settings->bits_per_sample != 8)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid bit depth: %d (must be 4 or 8)", settings->bits_per_sample);
		return false;
	}

	settings->channels = (config->channels > 0) ? config->channels : 1;
	if (settings->channels < 1 || settings->channels > 24)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid channel count: %d (must be 1-24)", settings->channels);
		return false;
	}

	settings->loop = config->loop;
	settings->loop_point_ms = (config->loop_point_ms >= 0) ? config->loop_point_ms : -1;
	settings->disable_loop = config->disable_loop;
	settings->no_leading_dummy = config->no_leading_dummy;
	if (settings->disable_loop)
	{
		settings->loop_point_ms = -1;
	}

	if (config->interleave > 0)
	{
		settings->interleave = (config->interleave + 15) & ~15;
		if (settings->interleave < 16)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid interleave: %d", settings->interleave);
			return false;
		}
	}
	else
	{
		settings->interleave = 0;
	}

	if (config->alignment > 0)
	{
		settings->alignment = config->alignment;
	}
	else if (settings->format == FORMAT_SPU || settings->format == FORMAT_VAG)
	{
		settings->alignment = 64;
	}
	else if (settings->format == FORMAT_SBS || settings->format == FORMAT_SBS2)
	{
		settings->alignment = 8192;
	}
	else
	{
		settings->alignment = 2048;
	}
	if (settings->alignment < 1)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid alignment: %d", settings->alignment);
		return false;
	}

	// HD resolution bounds preserved from ggieggie/psxavenc-hd (16..1280 x 16..768)
	int raw_w = (config->video_width > 0) ? config->video_width : 1280;
	int raw_h = (config->video_height > 0) ? config->video_height : 768;
	settings->video_width = (raw_w + 15) & ~15;
	settings->video_height = (raw_h + 15) & ~15;

	if (settings->video_width < 16 || settings->video_width > 1280)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid video width: %d (must be 16-1280)", settings->video_width);
		return false;
	}
	if (settings->video_height < 16 || settings->video_height > 768)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid video height: %d (must be 16-768)", settings->video_height);
		return false;
	}

	settings->ignore_aspect_ratio = config->ignore_aspect_ratio;
	if (config->video_quality == PSX_VIDEO_QUALITY_AUTO)
		settings->video_quality = PSX_VIDEO_QUALITY_AUTO;
	else if (config->video_quality == PSX_VIDEO_QUALITY_LOW)
		settings->video_quality = PSX_VIDEO_QUALITY_LOW;
	else if (config->video_quality == PSX_VIDEO_QUALITY_MEDIUM)
		settings->video_quality = PSX_VIDEO_QUALITY_MEDIUM;
	else
		settings->video_quality = PSX_VIDEO_QUALITY_HIGH;

	settings->video_codec = config->video_codec;
	if (settings->video_codec < 0 || settings->video_codec >= NUM_BS_CODECS)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid BS video codec: %d", settings->video_codec);
		return false;
	}

	settings->str_video_id = (config->str_video_id >= 0) ? config->str_video_id : 0x8001;
	if (settings->str_video_id < 0 || settings->str_video_id > 0xFFFF)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid .str video track type ID: 0x%X (must be 0x0000-0xFFFF)",
			settings->str_video_id);
		return false;
	}
	settings->trailing_audio = config->trailing_audio;

	settings->video_fps_num = (config->video_fps_num > 0) ? config->video_fps_num : 15;
	settings->video_fps_den = (config->video_fps_den > 0) ? config->video_fps_den : 1;
	if (settings->video_fps_den <= 0)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid frame rate denominator");
		return false;
	}
	int fps_int = settings->video_fps_num / settings->video_fps_den;
	if (fps_int < 1 || fps_int > 60)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid frame rate: %d/%d (must be 1-60 fps)",
			settings->video_fps_num, settings->video_fps_den);
		return false;
	}

	settings->swresample_options = config->swresample_options;
	settings->swscale_options = config->swscale_options;

	// Per-format validation
	switch (settings->format)
	{
	case FORMAT_XA:
	case FORMAT_XACD:
	case FORMAT_STR:
	case FORMAT_STRCD:
	case FORMAT_STR2:
	case FORMAT_STR2CD:
		if (settings->frequency != PSX_AUDIO_XA_FREQ_SINGLE && settings->frequency != PSX_AUDIO_XA_FREQ_DOUBLE)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_ARGS,
				"Invalid XA-ADPCM frequency: %d Hz (must be %d or %d Hz)",
				settings->frequency, PSX_AUDIO_XA_FREQ_SINGLE, PSX_AUDIO_XA_FREQ_DOUBLE);
			return false;
		}
		if (settings->channels > 2)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_ARGS,
				"Invalid XA-ADPCM channel count: %d (must be 1 or 2)", settings->channels);
			return false;
		}
		if (settings->loop)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "XA-ADPCM does not support loop markers");
			return false;
		}
		break;
	case FORMAT_STRV:
		break;
	case FORMAT_SPU:
	case FORMAT_VAG:
		if (settings->bits_per_sample != 4)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_ARGS,
				"Invalid SPU-ADPCM bit depth: %d (must be 4)", settings->bits_per_sample);
			return false;
		}
		if (settings->channels != 1)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_ARGS,
				"Invalid SPU-ADPCM channel count: %d (must be 1)", settings->channels);
			return false;
		}
		if (settings->interleave)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Interleave cannot be specified for mono SPU-ADPCM");
			return false;
		}
		break;
	case FORMAT_SPUI:
	case FORMAT_VAGI:
		if (settings->bits_per_sample != 4)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_ARGS,
				"Invalid SPU-ADPCM bit depth: %d (must be 4)", settings->bits_per_sample);
			return false;
		}
		if (!settings->interleave)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Interleave must be specified for interleaved SPU-ADPCM");
			return false;
		}
		break;
	case FORMAT_SBS:
	case FORMAT_SBS2:
		if (settings->alignment < 256)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_ARGS,
				"Invalid frame size: %d (must be at least 256)", settings->alignment);
			return false;
		}
		break;
	default:
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Output format must be specified");
		return false;
	}

	return true;
}

int psxavenc_android_run(
	const psxavenc_android_config_t *config,
	atomic_bool *cancel_flag,
	psxavenc_log_callback_t log_cb,
	psxavenc_progress_callback_t progress_cb,
	void *user_data,
	char *err_buf,
	size_t err_buf_size
)
{
	settings_t settings;
	memset(&settings, 0, sizeof(settings_t));

	settings.cancel_flag = cancel_flag;
	settings.log_cb = log_cb;
	settings.progress_cb = progress_cb;
	settings.callback_user_data = user_data;
	settings.error_code = PSXAVENC_OK;
	settings.total_duration_us = -1;
	settings.total_frames = 0;
	settings.bytes_written = 0;
	settings.last_progress_report_ms = 0;
	settings.loop_point_ms = -1;

	for (int i = 0; i < 6; i++)
	{
		settings.state_vid.dct_block_lists[i] = NULL;
	}

	tls_active_settings = &settings;
	av_log_set_callback(ffmpeg_av_log_bridge);

	FILE *output = NULL;
	bool av_opened = false;
	int result_code = PSXAVENC_OK;

	if (!apply_and_validate_config(&settings, config))
	{
		result_code = settings.error_code;
		goto cleanup;
	}

	bool has_audio = (settings.format != FORMAT_SBS) &&
					 (settings.format != FORMAT_SBS2) &&
					 (settings.format != FORMAT_STRV);
	bool has_video = (settings.format == FORMAT_STR) ||
					 (settings.format == FORMAT_STRCD) ||
					 (settings.format == FORMAT_STRV) ||
					 (settings.format == FORMAT_STR2) ||
					 (settings.format == FORMAT_STR2CD) ||
					 (settings.format == FORMAT_SBS) ||
					 (settings.format == FORMAT_SBS2);

	psxavenc_log(&settings, PSXAVENC_LOG_INFO, "Opening input media...");
	av_opened = open_av_data(config->input_path, &settings, has_audio, has_video, !has_video, has_video);
	if (!av_opened)
	{
		if (settings.error_code == PSXAVENC_OK)
		{
			psxavenc_set_error(&settings, PSXAVENC_ERR_INPUT, "Could not open input file!");
		}
		result_code = settings.error_code;
		goto cleanup;
	}

	output = fopen(config->output_path, "wb");
	if (output == NULL)
	{
		psxavenc_set_error(&settings, PSXAVENC_ERR_OUTPUT, "Could not open output file for writing!");
		result_code = settings.error_code;
		goto cleanup;
	}
	setvbuf(output, NULL, _IOFBF, 512 * 1024);

	settings.start_time = time(NULL);
	settings.start_time_ms = psxavenc_monotonic_ms();
	settings.last_progress_update = 0;

	bool encode_ok = false;

	switch (settings.format)
	{
	case FORMAT_XA:
	case FORMAT_XACD:
		if (!settings.quiet)
		{
			psxavenc_log(&settings, PSXAVENC_LOG_INFO, "Audio format: XA-ADPCM, %d Hz %d-bit %s, F=%d C=%d",
				settings.frequency, settings.bits_per_sample,
				(settings.channels == 2) ? "stereo" : "mono",
				settings.file_number, settings.channel_number);
		}
		encode_ok = encode_file_xa(&settings, output);
		break;

	case FORMAT_SPU:
	case FORMAT_VAG:
		if (!settings.disable_loop && settings.loop_point_ms < 0)
		{
			settings.loop_point_ms = get_av_loop_point(&settings);
			if (settings.loop_point_ms >= 0)
			{
				settings.loop = true;
			}
		}
		else if (settings.loop_point_ms >= 0)
		{
			settings.loop = true;
		}
		if (!settings.quiet)
		{
			psxavenc_log(&settings, PSXAVENC_LOG_INFO, "Audio format: SPU-ADPCM, %d Hz mono (loop=%s, loopPoint=%d ms)",
				settings.frequency,
				settings.loop ? "on" : "off",
				settings.loop_point_ms);
		}
		encode_ok = encode_file_spu(&settings, output);
		break;

	case FORMAT_SPUI:
	case FORMAT_VAGI:
		if (!settings.disable_loop && settings.loop_point_ms < 0)
		{
			settings.loop_point_ms = get_av_loop_point(&settings);
		}
		if (!settings.quiet)
		{
			psxavenc_log(&settings, PSXAVENC_LOG_INFO, "Audio format: SPU-ADPCM, %d Hz %d channels, interleave=%d",
				settings.frequency, settings.channels, settings.interleave);
		}
		encode_ok = encode_file_spu_interleaved(&settings, output);
		break;

	case FORMAT_STR:
	case FORMAT_STRCD:
	case FORMAT_STRV:
	case FORMAT_STR2:
	case FORMAT_STR2CD:
		if (!settings.quiet)
		{
			if (settings.decoder_state_av.audio_stream)
			{
				psxavenc_log(&settings, PSXAVENC_LOG_INFO, "Audio format: XA-ADPCM, %d Hz %d-bit %s, F=%d C=%d",
					settings.frequency, settings.bits_per_sample,
					(settings.channels == 2) ? "stereo" : "mono",
					settings.file_number, settings.channel_number);
			}
			const char *mode_desc = (settings.format == FORMAT_STR2 || settings.format == FORMAT_STR2CD)
				? "HD whole-frame"
				: ((settings.format == FORMAT_STRV) ? "2048B video-only" : "CD bitrate budget");
			const char *quality_label = "High (q1)";
			if (settings.video_quality == PSX_VIDEO_QUALITY_AUTO)
				quality_label = "Auto (Buffered q1-q8)";
			else if (settings.video_quality == PSX_VIDEO_QUALITY_MEDIUM)
				quality_label = "Medium (q4)";
			else if (settings.video_quality == PSX_VIDEO_QUALITY_LOW)
				quality_label = "Low (q8)";

			psxavenc_log(&settings, PSXAVENC_LOG_INFO,
				"Video format: %s (%s), %dx%d, %.2f fps | Quality: %s | ID=0x%04X",
				bs_codec_labels[settings.video_codec],
				mode_desc,
				settings.video_width, settings.video_height,
				(double)settings.video_fps_num / (double)settings.video_fps_den,
				quality_label,
				settings.str_video_id);
		}
		encode_ok = encode_file_str(&settings, output);
		break;

	case FORMAT_SBS:
	case FORMAT_SBS2:
		if (!settings.quiet)
		{
			psxavenc_log(&settings, PSXAVENC_LOG_INFO, "Video format: %s, %dx%d, %.2f fps, frame size=%d",
				bs_codec_labels[settings.video_codec],
				settings.video_width, settings.video_height,
				(double)settings.video_fps_num / (double)settings.video_fps_den,
				settings.alignment);
		}
		encode_ok = encode_file_sbs(&settings, output);
		break;
	}

	if (psxavenc_is_cancelled(&settings))
	{
		psxavenc_set_error(&settings, PSXAVENC_ERR_CANCELLED, "Encoding cancelled by user.");
		result_code = PSXAVENC_ERR_CANCELLED;
	}
	else if (!encode_ok || settings.error_code != PSXAVENC_OK)
	{
		result_code = (settings.error_code != PSXAVENC_OK) ? settings.error_code : PSXAVENC_ERR_ENCODE;
	}
	else
	{
		if (settings.progress_cb != NULL)
		{
			int64_t final_frame = (settings.state_vid.frame_index > 0) ? (int64_t)settings.state_vid.frame_index : settings.total_frames;
			double avg_q = (settings.state_vid.frame_index > 0)
				? ((double)settings.state_vid.quant_scale_sum / (double)settings.state_vid.frame_index)
				: 0.0;
			int64_t elapsed_ms = psxavenc_monotonic_ms() - settings.start_time_ms;
			double elapsed_sec = (elapsed_ms > 0) ? ((double)elapsed_ms / 1000.0) : 0.001;
			double speed = (settings.total_duration_us > 0)
				? (((double)settings.total_duration_us / 1000000.0) / elapsed_sec)
				: 0.0;

			settings.progress_cb(
				final_frame,
				(settings.total_frames > 0) ? settings.total_frames : final_frame,
				(settings.total_duration_us > 0) ? settings.total_duration_us : -1,
				settings.total_duration_us,
				settings.bytes_written,
				100.0f,
				avg_q,
				speed,
				settings.callback_user_data
			);
		}
		psxavenc_log(&settings, PSXAVENC_LOG_INFO, "Done. Total bytes written: %lld", (long long)settings.bytes_written);
		result_code = PSXAVENC_OK;
	}

cleanup:
	if (output != NULL)
	{
		fflush(output);
		fclose(output);
		output = NULL;
	}

	close_av_data(&settings);

	if (err_buf != NULL && err_buf_size > 0)
	{
		if (result_code != PSXAVENC_OK && settings.error_message[0] != '\0')
		{
			snprintf(err_buf, err_buf_size, "%s", settings.error_message);
		}
		else
		{
			err_buf[0] = '\0';
		}
	}

	av_log_set_callback(av_log_default_callback);
	tls_active_settings = NULL;

	return result_code;
}
