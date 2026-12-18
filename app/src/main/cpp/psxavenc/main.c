/*
psxavenc: MDEC video + SPU/XA-ADPCM audio encoder frontend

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

#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <libpsxav.h>

#ifdef __ANDROID__
#include <android/log.h>
#define PSXAVENC_LOG_TAG "psxavenc"
#endif

#include "args.h"
#include "common.h"
#include "decoding.h"
#include "filefmt.h"

static const char *const bs_codec_labels[NUM_BS_CODECS] = {
	"BS v2",
	"BS v3",
	"BS v3 (with DC wrapping)"
};

static const uint8_t decoder_flags[NUM_FORMATS] = {
	DECODER_USE_AUDIO | DECODER_AUDIO_REQUIRED, // xa
	DECODER_USE_AUDIO | DECODER_AUDIO_REQUIRED, // xacd
	DECODER_USE_AUDIO | DECODER_AUDIO_REQUIRED, // spu
	DECODER_USE_AUDIO | DECODER_AUDIO_REQUIRED, // vag
	DECODER_USE_AUDIO | DECODER_AUDIO_REQUIRED, // spui
	DECODER_USE_AUDIO | DECODER_AUDIO_REQUIRED, // vagi
	DECODER_USE_AUDIO | DECODER_USE_VIDEO | DECODER_VIDEO_REQUIRED, // str
	DECODER_USE_AUDIO | DECODER_USE_VIDEO | DECODER_VIDEO_REQUIRED, // strcd
	DECODER_USE_AUDIO | DECODER_USE_VIDEO | DECODER_VIDEO_REQUIRED, // strspu
	DECODER_USE_VIDEO | DECODER_VIDEO_REQUIRED, // strv
	DECODER_USE_VIDEO | DECODER_VIDEO_REQUIRED  // sbs
};

static _Thread_local psxavenc_runtime_t *tls_active_runtime = NULL;

int64_t psxavenc_monotonic_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ((int64_t)ts.tv_sec * 1000LL) + ((int64_t)ts.tv_nsec / 1000000LL);
}

bool psxavenc_is_cancelled(const psxavenc_runtime_t *runtime) {
	if (runtime == NULL || runtime->cancel_flag == NULL)
		return false;
	return atomic_load(runtime->cancel_flag);
}

void psxavenc_log(psxavenc_runtime_t *runtime, int level, const char *fmt, ...) {
	char msg[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);

	size_t len = strlen(msg);
	while (len > 0 && (msg[len - 1] == '\n' || msg[len - 1] == '\r')) {
		msg[--len] = '\0';
	}
	if (len == 0)
		return;

#ifdef __ANDROID__
	int prio = ANDROID_LOG_INFO;
	switch (level) {
		case PSXAVENC_LOG_DEBUG: prio = ANDROID_LOG_DEBUG; break;
		case PSXAVENC_LOG_WARN:  prio = ANDROID_LOG_WARN;  break;
		case PSXAVENC_LOG_ERROR: prio = ANDROID_LOG_ERROR; break;
		default:                 prio = ANDROID_LOG_INFO;  break;
	}
	__android_log_print(prio, PSXAVENC_LOG_TAG, "%s", msg);
#else
	fprintf(stderr, "%s\n", msg);
#endif

	if (runtime != NULL && runtime->log_cb != NULL)
		runtime->log_cb(level, msg, runtime->callback_user_data);
}

void psxavenc_set_error(psxavenc_runtime_t *runtime, int code, const char *fmt, ...) {
	char msg[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);

	if (runtime != NULL) {
		if (runtime->error_code == PSXAVENC_OK)
			runtime->error_code = code;
		snprintf(runtime->error_message, sizeof(runtime->error_message), "%s", msg);
	}

	psxavenc_log(runtime, PSXAVENC_LOG_ERROR, "%s", msg);
}

void psxavenc_report_progress(
	psxavenc_runtime_t *runtime,
	int64_t current_frame,
	int64_t current_pts_us,
	double avg_quant_scale,
	double encoding_speed,
	bool force
) {
	if (runtime == NULL || runtime->progress_cb == NULL)
		return;

	int64_t now_ms = psxavenc_monotonic_ms();
	if (avg_quant_scale > 0.0)
		runtime->last_avg_quant_scale = avg_quant_scale;
	if (!force && (now_ms - runtime->last_progress_report_ms) < 80)
		return;
	runtime->last_progress_report_ms = now_ms;

	float percentage = -1.0f;
	if (runtime->total_duration_us > 0 && current_pts_us >= 0) {
		double pct = ((double)current_pts_us * 100.0) / (double)runtime->total_duration_us;
		if (pct < 0.0) pct = 0.0;
		if (pct > 99.9) pct = 99.9;
		percentage = (float)pct;
	} else if (runtime->total_frames > 0 && current_frame >= 0) {
		double pct = ((double)current_frame * 100.0) / (double)runtime->total_frames;
		if (pct < 0.0) pct = 0.0;
		if (pct > 99.9) pct = 99.9;
		percentage = (float)pct;
	}

	runtime->progress_cb(
		current_frame,
		runtime->total_frames,
		current_pts_us,
		runtime->total_duration_us,
		runtime->bytes_written,
		percentage,
		avg_quant_scale,
		encoding_speed,
		runtime->callback_user_data
	);
}

static void ffmpeg_av_log_bridge(void *ptr, int level, const char *fmt, va_list vl) {
	if (level > av_log_get_level())
		return;

	char line[1024];
	int print_prefix = 1;
	av_log_format_line2(ptr, level, fmt, vl, line, (int)sizeof(line), &print_prefix);

	int mapped_level = PSXAVENC_LOG_INFO;
	if (level <= AV_LOG_ERROR)
		mapped_level = PSXAVENC_LOG_ERROR;
	else if (level <= AV_LOG_WARNING)
		mapped_level = PSXAVENC_LOG_WARN;
	else if (level >= AV_LOG_DEBUG)
		mapped_level = PSXAVENC_LOG_DEBUG;

	psxavenc_log(tls_active_runtime, mapped_level, "[ffmpeg] %s", line);
}

static format_t resolve_android_format(const char *format_name, psxavenc_runtime_t *runtime, bool *out_whole_frame_hd) {
	if (out_whole_frame_hd != NULL)
		*out_whole_frame_hd = false;
	if (format_name == NULL)
		return FORMAT_INVALID;

	if (strcmp(format_name, "xa") == 0) return FORMAT_XA;
	if (strcmp(format_name, "xacd") == 0) return FORMAT_XACD;
	if (strcmp(format_name, "spu") == 0) return FORMAT_SPU;
	if (strcmp(format_name, "vag") == 0) return FORMAT_VAG;
	if (strcmp(format_name, "spui") == 0) return FORMAT_SPUI;
	if (strcmp(format_name, "vagi") == 0) return FORMAT_VAGI;
	if (strcmp(format_name, "str") == 0) return FORMAT_STR;
	if (strcmp(format_name, "strcd") == 0) return FORMAT_STRCD;
	if (strcmp(format_name, "strv") == 0) return FORMAT_STRV;
	if (strcmp(format_name, "sbs") == 0) return FORMAT_SBS;

	if (strcmp(format_name, "str2") == 0) {
		if (out_whole_frame_hd != NULL) *out_whole_frame_hd = true;
		psxavenc_log(runtime, PSXAVENC_LOG_INFO, "psxavenc engine: using 'str2' whole-frame VBR HD (2336B sectors)");
		return FORMAT_STR;
	}
	if (strcmp(format_name, "str2cd") == 0) {
		if (out_whole_frame_hd != NULL) *out_whole_frame_hd = true;
		psxavenc_log(runtime, PSXAVENC_LOG_INFO, "psxavenc engine: using 'str2cd' whole-frame VBR HD (2352B sectors)");
		return FORMAT_STRCD;
	}
	if (strcmp(format_name, "sbs2") == 0) {
		if (out_whole_frame_hd != NULL) *out_whole_frame_hd = true;
		psxavenc_log(runtime, PSXAVENC_LOG_INFO, "psxavenc engine: using 'sbs2' whole-frame VBR HD");
		return FORMAT_SBS;
	}

	return FORMAT_INVALID;
}

static bool build_args_from_android_config(
	args_t *args,
	const psxavenc_android_config_t *config,
	psxavenc_runtime_t *runtime
) {
	if (config == NULL || config->input_path == NULL || config->output_path == NULL || config->format_name == NULL) {
		psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Missing required input path, output path, or format");
		return false;
	}

	bool whole_frame_hd = false;
	format_t fmt = resolve_android_format(config->format_name, runtime, &whole_frame_hd);
	if (fmt == FORMAT_INVALID) {
		psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Unsupported format: %s", config->format_name);
		return false;
	}

	memset(args, 0, sizeof(args_t));
	init_format_defaults(args, fmt);
	args->runtime = runtime;
	args->input_file = config->input_path;
	args->output_file = config->output_path;
	args->swresample_options = config->swresample_options;
	args->swscale_options = config->swscale_options;

	if (whole_frame_hd)
		args->flags |= FLAG_STR_WHOLE_FRAME;
	if (config->quiet)
		args->flags |= FLAG_QUIET | FLAG_HIDE_PROGRESS;
	if (config->ignore_aspect_ratio)
		args->flags |= FLAG_BS_IGNORE_ASPECT;
	if (config->trailing_audio)
		args->flags |= FLAG_STR_TRAILING_AUDIO;
	if (config->no_leading_dummy)
		args->flags |= FLAG_SPU_NO_LEADING_DUMMY;

	args->audio_xa_file = config->file_number;
	if (args->audio_xa_file < 0 || args->audio_xa_file > 255) {
		psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid XA file number: %d (must be 0-255)", args->audio_xa_file);
		return false;
	}

	args->audio_xa_channel = config->channel_number;
	if (args->audio_xa_channel < 0 || args->audio_xa_channel > 31) {
		psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid XA channel number: %d (must be 0-31)", args->audio_xa_channel);
		return false;
	}

	if (config->cd_speed > 0)
		args->str_cd_speed = config->cd_speed;
	if (args->str_cd_speed != 1 && args->str_cd_speed != 2) {
		psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid CD-ROM speed: %d (must be 1 or 2)", args->str_cd_speed);
		return false;
	}

	if (config->frequency > 0)
		args->audio_frequency = config->frequency;
	if (config->channels > 0)
		args->audio_channels = config->channels;
	if (config->bits_per_sample > 0)
		args->audio_bit_depth = config->bits_per_sample;
	if (config->interleave > 0)
		args->audio_interleave = (config->interleave + 15) & ~15;
	if (config->alignment > 0)
		args->alignment = config->alignment;

	if (config->disable_loop) {
		args->flags |= FLAG_OVERRIDE_LOOP_POINT;
		args->audio_loop_point = -1;
	} else if (config->loop_point_ms >= 0) {
		args->flags |= FLAG_OVERRIDE_LOOP_POINT | FLAG_SPU_ENABLE_LOOP;
		args->audio_loop_point = config->loop_point_ms;
	} else if (config->loop) {
		args->flags |= FLAG_OVERRIDE_LOOP_POINT | FLAG_SPU_ENABLE_LOOP;
		args->audio_loop_point = -1;
	}

	if (config->video_width > 0)
		args->video_width = (config->video_width + 15) & ~15;
	if (config->video_height > 0)
		args->video_height = (config->video_height + 15) & ~15;
	if (args->video_width < 16 || args->video_width > 1280) {
		psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid video width: %d (must be 16-1280)", args->video_width);
		return false;
	}
	if (args->video_height < 16 || args->video_height > 768) {
		psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid video height: %d (must be 16-768)", args->video_height);
		return false;
	}

	args->video_quality = config->video_quality;
	args->video_tune = (config->video_tune >= 0 && config->video_tune <= 2) ? config->video_tune : PSX_VIDEO_TUNE_BALANCED;
	args->max_threads = config->max_threads;
	if (config->video_codec >= 0 && config->video_codec < NUM_BS_CODECS)
		args->video_codec = (bs_codec_t)config->video_codec;
	else {
		psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid BS video codec: %d", config->video_codec);
		return false;
	}

	if (config->str_video_id >= 0)
		args->str_video_id = config->str_video_id;
	if (args->str_video_id < 0 || args->str_video_id > 0xFFFF) {
		psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid .str video track ID: 0x%X", args->str_video_id);
		return false;
	}

	if (config->video_fps_num > 0)
		args->str_fps_num = config->video_fps_num;
	if (config->video_fps_den > 0)
		args->str_fps_den = config->video_fps_den;
	if (args->str_fps_den <= 0 || (args->str_fps_num / args->str_fps_den) < 1 || (args->str_fps_num / args->str_fps_den) > 60) {
		psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid frame rate: %d/%d", args->str_fps_num, args->str_fps_den);
		return false;
	}

	// Per-format validation
	if (fmt == FORMAT_XA || fmt == FORMAT_XACD || fmt == FORMAT_STR || fmt == FORMAT_STRCD) {
		if (args->audio_frequency != PSX_AUDIO_XA_FREQ_SINGLE && args->audio_frequency != PSX_AUDIO_XA_FREQ_DOUBLE) {
			psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid XA-ADPCM frequency: %d Hz (must be 18900 or 37800)", args->audio_frequency);
			return false;
		}
		if (args->audio_channels < 1 || args->audio_channels > 2) {
			psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid XA-ADPCM channel count: %d (must be 1 or 2)", args->audio_channels);
			return false;
		}
		if (args->audio_bit_depth != 4 && args->audio_bit_depth != 8) {
			psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid XA-ADPCM bit depth: %d (must be 4 or 8)", args->audio_bit_depth);
			return false;
		}
	} else if (fmt == FORMAT_SPU || fmt == FORMAT_VAG) {
		if (args->audio_channels != 1) {
			psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Mono SPU/VAG requires 1 channel");
			return false;
		}
		if (args->alignment < 1) {
			psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid alignment: %d", args->alignment);
			return false;
		}
	} else if (fmt == FORMAT_SPUI || fmt == FORMAT_VAGI) {
		if (args->audio_channels < 1) {
			psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid channel count: %d", args->audio_channels);
			return false;
		}
		if (args->audio_interleave < 16) {
			psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid interleave: %d", args->audio_interleave);
			return false;
		}
	} else if (fmt == FORMAT_SBS) {
		if (args->alignment < 256) {
			psxavenc_set_error(runtime, PSXAVENC_ERR_ARGS, "Invalid SBS frame size: %d (must be >= 256)", args->alignment);
			return false;
		}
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
) {
	psxavenc_runtime_t runtime;
	memset(&runtime, 0, sizeof(runtime));
	runtime.cancel_flag = cancel_flag;
	runtime.log_cb = log_cb;
	runtime.progress_cb = progress_cb;
	runtime.callback_user_data = user_data;
	runtime.error_code = PSXAVENC_OK;
	runtime.total_duration_us = -1;
	runtime.quiet = (config != NULL) ? config->quiet : false;
	runtime.video_quality = (config != NULL) ? config->video_quality : PSX_VIDEO_QUALITY_HIGH;

	tls_active_runtime = &runtime;
	av_log_set_callback(ffmpeg_av_log_bridge);

	args_t args;
	decoder_t decoder;
	memset(&decoder, 0, sizeof(decoder));
	FILE *output = NULL;
	bool av_opened = false;
	int result_code = PSXAVENC_OK;

	if (!build_args_from_android_config(&args, config, &runtime)) {
		result_code = runtime.error_code;
		goto cleanup;
	}

	psxavenc_log(&runtime, PSXAVENC_LOG_INFO, "psxavenc (libpsxavenc.so) engine active [WonderfulToolchain + FFmpeg AVDCT]");
	psxavenc_log(&runtime, PSXAVENC_LOG_INFO, "Opening input media...");

	if (!open_av_data(&decoder, &args, decoder_flags[args.format])) {
		if (runtime.error_code == PSXAVENC_OK)
			psxavenc_set_error(&runtime, PSXAVENC_ERR_INPUT, "Failed to open input file: %s", args.input_file);
		result_code = runtime.error_code;
		goto cleanup;
	}
	av_opened = true;

	output = fopen(args.output_file, "wb");
	if (output == NULL) {
		psxavenc_set_error(&runtime, PSXAVENC_ERR_OUTPUT, "Failed to open output file: %s", args.output_file);
		result_code = runtime.error_code;
		goto cleanup;
	}
	setvbuf(output, NULL, _IOFBF, 512 * 1024);

	runtime.start_time_ms = psxavenc_monotonic_ms();
	runtime.last_progress_report_ms = 0;

	bool encode_ok = false;

	switch (args.format) {
		case FORMAT_XA:
		case FORMAT_XACD:
			if (!(args.flags & FLAG_QUIET)) {
				psxavenc_log(&runtime, PSXAVENC_LOG_INFO,
					"Audio format: XA-ADPCM, %d Hz %d-bit %s, F=%d C=%d",
					args.audio_frequency,
					args.audio_bit_depth,
					(args.audio_channels == 2) ? "stereo" : "mono",
					args.audio_xa_file,
					args.audio_xa_channel);
			}
			encode_ok = encode_file_xa(&args, &decoder, output);
			break;

		case FORMAT_SPU:
		case FORMAT_VAG:
			if (!(args.flags & FLAG_OVERRIDE_LOOP_POINT)) {
				args.audio_loop_point = get_av_loop_point(&decoder, &args);
				if (args.audio_loop_point >= 0)
					args.flags |= FLAG_SPU_ENABLE_LOOP;
			}
			if (!(args.flags & FLAG_QUIET)) {
				psxavenc_log(&runtime, PSXAVENC_LOG_INFO, "Audio format: SPU-ADPCM, %d Hz mono", args.audio_frequency);
			}
			encode_ok = encode_file_spu(&args, &decoder, output);
			break;

		case FORMAT_SPUI:
		case FORMAT_VAGI:
			if (!(args.flags & FLAG_OVERRIDE_LOOP_POINT))
				args.audio_loop_point = get_av_loop_point(&decoder, &args);
			if (!(args.flags & FLAG_QUIET)) {
				psxavenc_log(&runtime, PSXAVENC_LOG_INFO,
					"Audio format: SPU-ADPCM, %d Hz %d channels, interleave=%d",
					args.audio_frequency,
					args.audio_channels,
					args.audio_interleave);
			}
			encode_ok = encode_file_spui(&args, &decoder, output);
			break;

		case FORMAT_STR:
		case FORMAT_STRCD:
		case FORMAT_STRV:
			if (!(args.flags & FLAG_QUIET)) {
				if (decoder.state.audio_stream != NULL && args.format != FORMAT_STRV) {
					psxavenc_log(&runtime, PSXAVENC_LOG_INFO,
						"Audio format: XA-ADPCM, %d Hz %d-bit %s, F=%d C=%d",
						args.audio_frequency,
						args.audio_bit_depth,
						(args.audio_channels == 2) ? "stereo" : "mono",
						args.audio_xa_file,
						args.audio_xa_channel);
				}
				const char *q_label = "High (q1)";
				if (args.video_quality == PSX_VIDEO_QUALITY_AUTO) q_label = "Auto (q1-q4)";
				else if (args.video_quality == PSX_VIDEO_QUALITY_MEDIUM) q_label = "Medium (q2)";
				else if (args.video_quality == PSX_VIDEO_QUALITY_LOW) q_label = "Compact (q3)";
				const char *tune_label = (args.video_tune == PSX_VIDEO_TUNE_CRISP) ? "Crisp" : ((args.video_tune == PSX_VIDEO_TUNE_COMPACT) ? "Compact" : "Balanced");
				psxavenc_log(&runtime, PSXAVENC_LOG_INFO,
					"Video format: %s, %dx%d, %.2f fps | Quality: %s (%s) | Threads: %s | ID=0x%04X",
					bs_codec_labels[args.video_codec],
					decoder.video_width,
					decoder.video_height,
					(double)args.str_fps_num / (double)args.str_fps_den,
					q_label,
					tune_label,
					(args.max_threads == 1) ? "1 (Eco)" : "Turbo Multi-Core",
					args.str_video_id);
			}
			encode_ok = encode_file_str(&args, &decoder, output);
			break;

		case FORMAT_SBS:
			if (!(args.flags & FLAG_QUIET)) {
				psxavenc_log(&runtime, PSXAVENC_LOG_INFO,
					"Video format: %s, %dx%d, %.2f fps, frame size=%d",
					bs_codec_labels[args.video_codec],
					decoder.video_width,
					decoder.video_height,
					(double)args.str_fps_num / (double)args.str_fps_den,
					args.alignment);
			}
			encode_ok = encode_file_sbs(&args, &decoder, output);
			break;

		default:
			psxavenc_set_error(&runtime, PSXAVENC_ERR_ARGS, "Unsupported output format");
			encode_ok = false;
			break;
	}

	if (psxavenc_is_cancelled(&runtime)) {
		psxavenc_set_error(&runtime, PSXAVENC_ERR_CANCELLED, "Encoding cancelled by user.");
		result_code = PSXAVENC_ERR_CANCELLED;
	} else if (!encode_ok || runtime.error_code != PSXAVENC_OK) {
		result_code = (runtime.error_code != PSXAVENC_OK) ? runtime.error_code : PSXAVENC_ERR_ENCODE;
	} else {
		if (runtime.progress_cb != NULL) {
			int64_t final_frame = runtime.total_frames;
			int64_t elapsed_ms = psxavenc_monotonic_ms() - runtime.start_time_ms;
			double elapsed_sec = (elapsed_ms > 0) ? ((double)elapsed_ms / 1000.0) : 0.001;
			double speed = (runtime.total_duration_us > 0)
				? (((double)runtime.total_duration_us / 1000000.0) / elapsed_sec)
				: 0.0;

			runtime.progress_cb(
				final_frame,
				runtime.total_frames,
				(runtime.total_duration_us > 0) ? runtime.total_duration_us : -1,
				runtime.total_duration_us,
				runtime.bytes_written,
				100.0f,
				runtime.last_avg_quant_scale,
				speed,
				runtime.callback_user_data
			);
		}
		psxavenc_log(&runtime, PSXAVENC_LOG_INFO, "Done. Total bytes written: %lld", (long long)runtime.bytes_written);
		result_code = PSXAVENC_OK;
	}

cleanup:
	if (output != NULL) {
		fflush(output);
		fclose(output);
		output = NULL;
	}
	if (av_opened || decoder.state.format != NULL) {
		close_av_data(&decoder);
	}
	if (err_buf != NULL && err_buf_size > 0) {
		if (result_code != PSXAVENC_OK && runtime.error_message[0] != '\0')
			snprintf(err_buf, err_buf_size, "%s", runtime.error_message);
		else
			err_buf[0] = '\0';
	}

	av_log_set_callback(av_log_default_callback);
	tls_active_runtime = NULL;
	return result_code;
}

#if !defined(PSXAVENC_ANDROID)
int main(int argc, const char **argv) {
	args_t args;
	decoder_t decoder;
	FILE *output;

	memset(&args, 0, sizeof(args));
	args.format = FORMAT_INVALID;

	if (!parse_args(&args, argv + 1, argc - 1))
		return 1;
	if (!open_av_data(&decoder, &args, decoder_flags[args.format])) {
		fprintf(stderr, "Failed to open input file: %s\n", args.input_file);
		return 1;
	}

	output = fopen(args.output_file, "wb");
	if (output == NULL) {
		fprintf(stderr, "Failed to open output file: %s\n", args.output_file);
		close_av_data(&decoder);
		return 1;
	}

	switch (args.format) {
		case FORMAT_XA:
		case FORMAT_XACD:
			encode_file_xa(&args, &decoder, output);
			break;
		case FORMAT_SPU:
		case FORMAT_VAG:
			if (!(args.flags & FLAG_OVERRIDE_LOOP_POINT)) {
				args.audio_loop_point = get_av_loop_point(&decoder, &args);
				if (args.audio_loop_point >= 0)
					args.flags |= FLAG_SPU_ENABLE_LOOP;
			}
			encode_file_spu(&args, &decoder, output);
			break;
		case FORMAT_SPUI:
		case FORMAT_VAGI:
			if (!(args.flags & FLAG_OVERRIDE_LOOP_POINT))
				args.audio_loop_point = get_av_loop_point(&decoder, &args);
			encode_file_spui(&args, &decoder, output);
			break;
		case FORMAT_STR:
		case FORMAT_STRCD:
			encode_file_str(&args, &decoder, output);
			break;
		case FORMAT_STRV:
			encode_file_strspu(&args, &decoder, output);
			break;
		case FORMAT_SBS:
			encode_file_sbs(&args, &decoder, output);
			break;
		default:
			break;
	}

	fclose(output);
	close_av_data(&decoder);
	return 0;
}
#endif
