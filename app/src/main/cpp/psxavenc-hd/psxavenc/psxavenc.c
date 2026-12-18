/*
psxavenc-hd: High-Definition MDEC video + SPU/XA-ADPCM audio encoder frontend
Android NDK re-entrant library wrapper preserving ggieggie/psxavenc-hd.

Copyright (c) 2019, 2020 Adrian "asie" Siekierka
Copyright (c) 2019 Ben "GreaseMonkey" Russell
Copyright (c) 2023 spicyjpeg
Copyright (c) 2024 ggieggie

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
2. Altered source versions must be plainly marked as such, and must not be
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
*/

#include "common.h"

#ifdef __ANDROID__
#include <android/log.h>
#define PSXAVENC_HD_LOG_TAG "psxavenc-hd"
#endif

static const char *format_names[TOTAL_HD_FORMAT_NAMES] = {
	"xa", "xacd",
	"spu", "spui",
	"vag", "vagi",
	"str2", "str2cd",
	"sbs2",
	"str", "strcd",
	"strv", "sbs"
};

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
	__android_log_print(prio, PSXAVENC_HD_LOG_TAG, "%s", msg);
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

int psxavenc_android_run(
	const psxavenc_android_config_t *config,
	_Atomic(bool) *cancel_flag,
	psxavenc_log_callback_t log_cb,
	psxavenc_progress_callback_t progress_cb,
	void *callback_user_data,
	char *err_buf,
	size_t err_buf_size
)
{
	if (config == NULL)
	{
		if (err_buf && err_buf_size > 0)
		{
			snprintf(err_buf, err_buf_size, "Null configuration passed to psxavenc-hd");
		}
		return PSXAVENC_ERR_ARGS;
	}

	settings_t settings;
	memset(&settings, 0, sizeof(settings));

	settings.cancel_flag = cancel_flag;
	settings.log_cb = log_cb;
	settings.progress_cb = progress_cb;
	settings.callback_user_data = callback_user_data;
	settings.error_code = PSXAVENC_OK;
	settings.error_message[0] = '\0';
	settings.start_time_ms = psxavenc_monotonic_ms();
	settings.last_progress_report_ms = 0;
	settings.total_frames = -1;
	settings.total_duration_us = -1;
	settings.bytes_written = 0;

	tls_active_settings = &settings;
	av_log_set_callback(ffmpeg_av_log_bridge);

	if (config->quiet)
	{
		av_log_set_level(AV_LOG_QUIET);
		settings.quiet = true;
	}
	else
	{
		av_log_set_level(AV_LOG_INFO);
		settings.quiet = false;
	}

	settings.format = -1;
	if (config->format_name != NULL)
	{
		for (int i = 0; i < TOTAL_HD_FORMAT_NAMES; i++)
		{
			if (!strcasecmp(config->format_name, format_names[i]))
			{
				if (i == FORMAT_STR)
				{
					settings.format = FORMAT_STR2;
				}
				else if (i == FORMAT_STRCD)
				{
					settings.format = FORMAT_STR2CD;
				}
				else if (i == FORMAT_STRV || i == FORMAT_SBS)
				{
					settings.format = FORMAT_SBS2;
				}
				else
				{
					settings.format = i;
				}
				break;
			}
		}
	}

	if (settings.format < 0)
	{
		psxavenc_set_error(&settings, PSXAVENC_ERR_ARGS, "Unsupported or unknown format: %s",
			(config->format_name != NULL) ? config->format_name : "(null)");
		goto cleanup;
	}

	settings.file_number = config->file_number;
	settings.channel_number = config->channel_number;
	settings.cd_speed = (config->cd_speed > 0) ? config->cd_speed : 2;
	if (config->channels > 0)
	{
		settings.channels = config->channels;
	}
	else
	{
		bool is_mono_spu = (settings.format == FORMAT_SPU || settings.format == FORMAT_VAG);
		settings.channels = is_mono_spu ? 1 : 2;
	}
	settings.frequency = (config->frequency > 0) ? config->frequency : PSX_AUDIO_XA_FREQ_DOUBLE;
	settings.bits_per_sample = (config->bits_per_sample > 0) ? config->bits_per_sample : 4;
	settings.interleave = (config->interleave > 0) ? config->interleave : 0;
	settings.alignment = (config->alignment > 0) ? config->alignment : 2048;
	settings.loop = config->loop;
	settings.video_width = (config->video_width > 0) ? config->video_width : 1280;
	settings.video_height = (config->video_height > 0) ? config->video_height : 768;
	settings.video_fps_num = (config->video_fps_num > 0) ? config->video_fps_num : 15;
	settings.video_fps_den = (config->video_fps_den > 0) ? config->video_fps_den : 1;
	settings.ignore_aspect_ratio = config->ignore_aspect_ratio;
	settings.video_quality = config->video_quality;
	settings.video_codec = (config->video_codec >= 0 && config->video_codec <= 2) ? config->video_codec : 0;
	settings.str_video_id = (config->str_video_id >= 0 && config->str_video_id <= 0xFFFF) ? config->str_video_id : 0x8001;
	settings.trailing_audio = config->trailing_audio;
	settings.video_tune = (config->video_tune >= 0 && config->video_tune <= 2) ? config->video_tune : PSX_VIDEO_TUNE_BALANCED;
	settings.max_threads = config->max_threads;

	if (config->swresample_options != NULL)
	{
		settings.swresample_options = strdup(config->swresample_options);
	}
	if (config->swscale_options != NULL)
	{
		settings.swscale_options = strdup(config->swscale_options);
	}

	bool has_audio = (settings.format != FORMAT_SBS2);
	bool has_video = (settings.format == FORMAT_STR2 || settings.format == FORMAT_STR2CD || settings.format == FORMAT_SBS2);

	psxavenc_log(&settings, PSXAVENC_LOG_INFO, "psxavenc-hd: Opening input file: %s", config->input_path);
	bool did_open = open_av_data(config->input_path, &settings, has_audio, has_video, !has_video, has_video);
	if (!did_open)
	{
		if (settings.error_code == PSXAVENC_OK)
		{
			psxavenc_set_error(&settings, PSXAVENC_ERR_INPUT, "Could not open input media: %s", config->input_path);
		}
		goto cleanup;
	}

	FILE *output = fopen(config->output_path, "wb");
	if (output == NULL)
	{
		psxavenc_set_error(&settings, PSXAVENC_ERR_OUTPUT, "Could not open output destination: %s", config->output_path);
		goto cleanup;
	}
	setvbuf(output, NULL, _IOFBF, 512 * 1024);

	psxavenc_log(&settings, PSXAVENC_LOG_INFO, "psxavenc-hd: Encoding %s (tune=%d, threads=%s) -> %s",
		config->format_name, settings.video_tune,
		(settings.max_threads == 1) ? "1 (Eco)" : "Turbo Multi-Core",
		config->output_path);

	bool encode_ok = false;
	switch (settings.format)
	{
	case FORMAT_XA:
	case FORMAT_XACD:
		encode_ok = encode_file_xa(&settings, output);
		break;
	case FORMAT_SPU:
	case FORMAT_VAG:
		encode_ok = encode_file_spu(&settings, output);
		break;
	case FORMAT_SPUI:
	case FORMAT_VAGI:
		encode_ok = encode_file_spu_interleaved(&settings, output);
		break;
	case FORMAT_STR2:
	case FORMAT_STR2CD:
		encode_ok = encode_file_str(&settings, output);
		break;
	case FORMAT_SBS2:
		encode_ok = encode_file_sbs(&settings, output);
		break;
	}

	if (output != NULL)
	{
		fflush(output);
		fclose(output);
		output = NULL;
	}

	if (psxavenc_is_cancelled(&settings))
	{
		psxavenc_set_error(&settings, PSXAVENC_ERR_CANCELLED, "Encoding cancelled by user.");
		settings.error_code = PSXAVENC_ERR_CANCELLED;
	}
	else if (!encode_ok || settings.error_code != PSXAVENC_OK)
	{
		if (settings.error_code == PSXAVENC_OK)
		{
			settings.error_code = PSXAVENC_ERR_ENCODE;
		}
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
		psxavenc_log(&settings, PSXAVENC_LOG_INFO, "psxavenc-hd: Finished encoding successfully. Written: %lld bytes",
			(long long)settings.bytes_written);
		settings.error_code = PSXAVENC_OK;
	}

cleanup:
	if (settings.swresample_options != NULL)
	{
		free(settings.swresample_options);
		settings.swresample_options = NULL;
	}
	if (settings.swscale_options != NULL)
	{
		free(settings.swscale_options);
		settings.swscale_options = NULL;
	}

	destroy_vid_encoder_state(&settings);
	close_av_data(&settings);

	int res = settings.error_code;
	if (err_buf != NULL && err_buf_size > 0)
	{
		if (res != PSXAVENC_OK && settings.error_message[0] != '\0')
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

	return res;
}
