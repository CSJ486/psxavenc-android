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

#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <libavutil/opt.h>
#include <libavcodec/avcodec.h>
#include <libavcodec/avdct.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
#include "args.h"
#include "decoding.h"

enum {
	LOOP_TYPE_FORWARD,
	LOOP_TYPE_PING_PONG,
	LOOP_TYPE_BACKWARD
};

static int compute_decoder_threads(int max_threads) {
	if (max_threads == 1)
		return 1;
	long n = sysconf(_SC_NPROCESSORS_ONLN);
	int cap = (max_threads > 1 && max_threads < 4) ? max_threads : 4;
	if (n <= 1) return 1;
	if (n > cap) return cap;
	return (int)n;
}

static bool ensure_audio_capacity(decoder_t *decoder, size_t needed_samples_with_pad) {
	decoder_state_t *av = &(decoder->state);
	if (needed_samples_with_pad <= av->audio_buf_cap) {
		return true;
	}
	size_t new_cap = (av->audio_buf_cap > 0) ? av->audio_buf_cap : 16384;
	while (new_cap < needed_samples_with_pad) {
		new_cap *= 2;
	}
	int16_t *new_ptr = realloc(decoder->audio_samples, new_cap * sizeof(int16_t));
	if (new_ptr == NULL) {
		psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_ALLOC, "Out of memory growing audio sample buffer");
		return false;
	}
	decoder->audio_samples = new_ptr;
	av->audio_buf_cap = new_cap;
	return true;
}

static bool ensure_video_capacity(decoder_t *decoder, size_t needed_frames) {
	decoder_state_t *av = &(decoder->state);
	if (needed_frames <= av->video_buf_cap_frames) {
		return true;
	}
	size_t new_cap = (av->video_buf_cap_frames > 0) ? av->video_buf_cap_frames : 4;
	while (new_cap < needed_frames) {
		new_cap *= 2;
	}
	uint8_t *new_ptr = realloc(decoder->video_frames, new_cap * (size_t)av->video_frame_dst_size);
	if (new_ptr == NULL) {
		psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_ALLOC, "Out of memory growing video frame buffer");
		return false;
	}
	decoder->video_frames = new_ptr;
	av->video_buf_cap_frames = new_cap;
	return true;
}

// HACK: FFmpeg does not parse "smpl" chunks out of .wav files on its own, so a
// minimal RIFF chunk parser needs to be implemented here.
static int parse_wav_loop_point(AVIOContext *pb, const args_t *args) {
	if (pb == NULL || !pb->seekable) {
		if (!(args->flags & FLAG_QUIET))
			psxavenc_log(args->runtime, PSXAVENC_LOG_WARN, "Warning: input file is not seekable, cannot parse loop points");
		return -1;
	}

	int64_t saved_file_pos = avio_tell(pb);
	int start_offset = -1;

	if (avio_seek(pb, 0, SEEK_SET) != 0)
		return -1;

	avio_rl32(pb); // "RIFF" magic
	avio_rl32(pb); // File size
	avio_rl32(pb); // "WAVE" magic

	while (!avio_feof(pb)) {
		uint32_t chunk_type = avio_rl32(pb);
		uint32_t chunk_size = avio_rl32(pb);
		if (chunk_size == 0 && avio_feof(pb))
			break;

		if (chunk_type != MKTAG('s', 'm', 'p', 'l') || chunk_size < (sizeof(uint32_t) * 9)) {
			avio_skip(pb, chunk_size);
			continue;
		}

		avio_rl32(pb); // Manufacturer ID
		avio_rl32(pb); // Product ID
		avio_rl32(pb); // Sample period (ns)
		avio_rl32(pb); // MIDI unity note number
		avio_rl32(pb); // MIDI pitch fraction
		avio_rl32(pb); // SMPTE format
		avio_rl32(pb); // SMPTE offset
		uint32_t loop_count = avio_rl32(pb);
		avio_rl32(pb); // Additional data size

		if (loop_count == 0)
			break;
		if (loop_count > 1 && !(args->flags & FLAG_QUIET))
			psxavenc_log(args->runtime, PSXAVENC_LOG_WARN, "Warning: input file has %d loop points, using first one", (int)loop_count);

		avio_rl32(pb); // Loop ID
		uint32_t loop_type = avio_rl32(pb);
		start_offset = (int)avio_rl32(pb);
		avio_rl32(pb); // End offset
		avio_rl32(pb); // Sample fraction
		uint32_t play_count = avio_rl32(pb);

		if (!(args->flags & FLAG_QUIET)) {
			if (loop_type != LOOP_TYPE_FORWARD)
				psxavenc_log(args->runtime, PSXAVENC_LOG_WARN, "Warning: treating %s loop as forward loop",
					(loop_type == LOOP_TYPE_PING_PONG) ? "ping-pong" : "backward");
			if (play_count != 0)
				psxavenc_log(args->runtime, PSXAVENC_LOG_WARN, "Warning: treating loop repeating %d times as endless loop", (int)play_count);
		}
		break;
	}

	avio_seek(pb, saved_file_pos, SEEK_SET);
	return start_offset;
}

bool open_av_data(decoder_t *decoder, const args_t *args, int flags) {
	memset(decoder, 0, sizeof(decoder_t));

	decoder->video_width = args->video_width;
	decoder->video_height = args->video_height;
	decoder->video_fps_num = args->str_fps_num;
	decoder->video_fps_den = args->str_fps_den;
	decoder->end_of_input = false;
	decoder->runtime = args->runtime;

	decoder_state_t *av = &(decoder->state);
	av->video_next_pts = 0.0;
	av->audio_stream_index = -1;
	av->video_stream_index = -1;

	if (args->flags & FLAG_QUIET)
		av_log_set_level(AV_LOG_QUIET);
	else
		av_log_set_level(AV_LOG_WARNING);

	av->format = avformat_alloc_context();
	if (av->format == NULL) {
		psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_ALLOC, "Failed to allocate AVFormatContext");
		return false;
	}

	if (avformat_open_input(&(av->format), args->input_file, NULL, NULL) != 0) {
		psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Failed to open input file: %s", args->input_file);
		return false;
	}
	if (avformat_find_stream_info(av->format, NULL) < 0) {
		psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Could not find stream info in input file");
		return false;
	}

	if (flags & DECODER_USE_AUDIO) {
		for (unsigned int i = 0; i < av->format->nb_streams; i++) {
			if (av->format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
				if (av->audio_stream_index >= 0) {
					if (!(args->flags & FLAG_QUIET))
						psxavenc_log(decoder->runtime, PSXAVENC_LOG_WARN, "Input file has multiple audio tracks, using first audio track");
					break;
				}
				av->audio_stream_index = (int)i;
			}
		}

		if ((flags & DECODER_AUDIO_REQUIRED) && av->audio_stream_index == -1) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Input file has no audio data");
			return false;
		}
	}

	if (flags & DECODER_USE_VIDEO) {
		for (unsigned int i = 0; i < av->format->nb_streams; i++) {
			if (av->format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
				if (av->video_stream_index >= 0) {
					if (!(args->flags & FLAG_QUIET))
						psxavenc_log(decoder->runtime, PSXAVENC_LOG_WARN, "Input file has multiple video tracks, using first video track");
					break;
				}
				av->video_stream_index = (int)i;
			}
		}

		if ((flags & DECODER_VIDEO_REQUIRED) && av->video_stream_index == -1) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Input file has no video data");
			return false;
		}
	}

	av->audio_stream = (av->audio_stream_index != -1 ? av->format->streams[av->audio_stream_index] : NULL);
	av->video_stream = (av->video_stream_index != -1 ? av->format->streams[av->video_stream_index] : NULL);

	if (av->audio_stream != NULL) {
		const AVCodec *codec = avcodec_find_decoder(av->audio_stream->codecpar->codec_id);
		if (codec == NULL) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Unsupported audio codec");
			return false;
		}
		av->audio_codec_context = avcodec_alloc_context3(codec);
		if (av->audio_codec_context == NULL) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_ALLOC, "Failed to allocate audio decoder context");
			return false;
		}
		if (avcodec_parameters_to_context(av->audio_codec_context, av->audio_stream->codecpar) < 0) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Failed to copy audio codec parameters");
			return false;
		}
		if (avcodec_open2(av->audio_codec_context, codec, NULL) < 0) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Failed to open audio codec");
			return false;
		}

		AVChannelLayout layout;
		memset(&layout, 0, sizeof(layout));
		layout.nb_channels = args->audio_channels;

		if (args->audio_channels == 1) {
			layout.order = AV_CHANNEL_ORDER_NATIVE;
			layout.u.mask = AV_CH_LAYOUT_MONO;
		} else if (args->audio_channels == 2) {
			layout.order = AV_CHANNEL_ORDER_NATIVE;
			layout.u.mask = AV_CH_LAYOUT_STEREO;
		} else {
			layout.order = AV_CHANNEL_ORDER_UNSPEC;
		}

		if (
			args->audio_channels > av->audio_codec_context->ch_layout.nb_channels &&
			!(args->flags & FLAG_QUIET)
		)
			psxavenc_log(decoder->runtime, PSXAVENC_LOG_WARN, "Warning: input file has less than %d channels", args->audio_channels);

		av->sample_count_mul = args->audio_channels;

		if (swr_alloc_set_opts2(
			&av->resampler,
			&layout,
			AV_SAMPLE_FMT_S16,
			args->audio_frequency,
			&av->audio_codec_context->ch_layout,
			av->audio_codec_context->sample_fmt,
			av->audio_codec_context->sample_rate,
			0,
			NULL
		) < 0) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Failed to configure audio resampler");
			return false;
		}
		if (args->swresample_options) {
			if (av_opt_set_from_string(av->resampler, args->swresample_options, NULL, "=", ":,") < 0) {
				psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_ARGS, "Invalid libswresample options: %s", args->swresample_options);
				return false;
			}
		}
		if (swr_init(av->resampler) < 0) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Failed to initialize libswresample");
			return false;
		}
	}

	if (av->video_stream != NULL) {
		const AVCodec *codec = avcodec_find_decoder(av->video_stream->codecpar->codec_id);
		if (codec == NULL) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Unsupported video codec");
			return false;
		}
		av->video_codec_context = avcodec_alloc_context3(codec);
		if (av->video_codec_context == NULL) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_ALLOC, "Failed to allocate video decoder context");
			return false;
		}
		if (avcodec_parameters_to_context(av->video_codec_context, av->video_stream->codecpar) < 0) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Failed to copy video codec parameters");
			return false;
		}
		av->video_codec_context->thread_count = compute_decoder_threads(args->max_threads);
		av->video_codec_context->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
		if (avcodec_open2(av->video_codec_context, codec, NULL) < 0) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Failed to open video codec");
			return false;
		}
		if (av->video_codec_context->width <= 0 || av->video_codec_context->height <= 0) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Invalid source video dimensions");
			return false;
		}

		if (
			(decoder->video_width > av->video_codec_context->width || decoder->video_height > av->video_codec_context->height) &&
			!(args->flags & FLAG_QUIET)
		)
			psxavenc_log(decoder->runtime, PSXAVENC_LOG_WARN, "Warning: input file has resolution lower than %dx%d", decoder->video_width, decoder->video_height);

		if (!(args->flags & FLAG_BS_IGNORE_ASPECT)) {
			// Reduce the provided size so that it matches the input file's aspect ratio.
			double src_ratio = (double)av->video_codec_context->width / (double)av->video_codec_context->height;
			double dst_ratio = (double)decoder->video_width / (double)decoder->video_height;

			if (src_ratio < dst_ratio)
				decoder->video_width = ((int)round((double)decoder->video_height * src_ratio) + 15) & ~15;
			else
				decoder->video_height = ((int)round((double)decoder->video_width / src_ratio) + 15) & ~15;

			if (decoder->video_width < 16) decoder->video_width = 16;
			if (decoder->video_height < 16) decoder->video_height = 16;
		}

		int sws_algo = (
			((double)av->video_codec_context->width / (double)decoder->video_width >= 1.5) ||
			((double)av->video_codec_context->height / (double)decoder->video_height >= 1.5)
		) ? SWS_LANCZOS : SWS_BICUBIC;
		sws_algo |= SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT | SWS_FULL_CHR_H_INP;

		av->swscale_options = args->swscale_options;
		av->scaler_src_w = av->video_codec_context->width;
		av->scaler_src_h = av->video_codec_context->height;
		av->scaler_src_fmt = (int)av->video_codec_context->pix_fmt;
		int src_cs = av->video_codec_context->colorspace;
		if (src_cs == AVCOL_SPC_UNSPECIFIED)
			src_cs = (av->video_codec_context->height >= 720) ? SWS_CS_ITU709 : SWS_CS_ITU601;
		int src_fmt = av->video_codec_context->pix_fmt;
		bool is_yuvj = (src_fmt == AV_PIX_FMT_YUVJ420P || src_fmt == AV_PIX_FMT_YUVJ422P ||
			src_fmt == AV_PIX_FMT_YUVJ444P || src_fmt == AV_PIX_FMT_YUVJ440P);
		int src_range = (av->video_codec_context->color_range == AVCOL_RANGE_JPEG || is_yuvj) ? 1 : 0;
		av->scaler_src_cs = src_cs;
		av->scaler_src_range = src_range;

		av->scaler = sws_getContext(
			av->video_codec_context->width,
			av->video_codec_context->height,
			av->video_codec_context->pix_fmt,
			decoder->video_width,
			decoder->video_height,
			AV_PIX_FMT_YUVJ420P,
			sws_algo,
			NULL,
			NULL,
			NULL
		);
		if (av->scaler == NULL) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Failed to initialize libswscale");
			return false;
		}

		if (sws_setColorspaceDetails(
			av->scaler,
			sws_getCoefficients(src_cs),
			src_range,
			sws_getCoefficients(SWS_CS_ITU601),
			1,
			0,
			1 << 16,
			1 << 16
		) < 0) {
			psxavenc_log(decoder->runtime, PSXAVENC_LOG_DEBUG, "sws_setColorspaceDetails returned non-zero; continuing with defaults");
		}
		if (args->swscale_options) {
			if (av_opt_set_from_string(av->scaler, args->swscale_options, NULL, "=", ":,") < 0) {
				psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_ARGS, "Invalid libswscale options: %s", args->swscale_options);
				return false;
			}
		}

		av->video_frame_dst_size = (3 * decoder->video_width * decoder->video_height) / 2;
		av->last_scaled_frame = malloc((size_t)av->video_frame_dst_size);
		if (av->last_scaled_frame == NULL) {
			psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_ALLOC, "Out of memory allocating video hold buffer");
			return false;
		}
		av->has_last_scaled_frame = false;
	}

	// Probe duration & estimated frame count for real Android progress bars
	if (decoder->runtime != NULL) {
		int64_t duration_us = -1;
		if (av->format->duration != AV_NOPTS_VALUE && av->format->duration > 0) {
			duration_us = av_rescale_q(av->format->duration, AV_TIME_BASE_Q, (AVRational){1, 1000000});
		} else if (av->video_stream != NULL && av->video_stream->duration != AV_NOPTS_VALUE && av->video_stream->duration > 0) {
			duration_us = av_rescale_q(av->video_stream->duration, av->video_stream->time_base, (AVRational){1, 1000000});
		} else if (av->audio_stream != NULL && av->audio_stream->duration != AV_NOPTS_VALUE && av->audio_stream->duration > 0) {
			duration_us = av_rescale_q(av->audio_stream->duration, av->audio_stream->time_base, (AVRational){1, 1000000});
		}
		decoder->runtime->total_duration_us = duration_us;
		if (duration_us > 0 && av->video_stream != NULL && decoder->video_fps_den > 0) {
			double secs = (double)duration_us / 1000000.0;
			double target_fps = (double)decoder->video_fps_num / (double)decoder->video_fps_den;
			decoder->runtime->total_frames = (int64_t)llround(secs * target_fps);
		} else {
			decoder->runtime->total_frames = 0;
		}
	}

	av->frame = av_frame_alloc();
	if (av->frame == NULL) {
		psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_ALLOC, "Failed to allocate AVFrame");
		return false;
	}

	return true;
}

int get_av_loop_point(decoder_t *decoder, const args_t *args) {
	decoder_state_t *av = &(decoder->state);

	if (av->format->iformat != NULL && av->format->iformat->name != NULL &&
		strcmp(av->format->iformat->name, "wav") == 0 && av->audio_stream != NULL) {
		int start_offset = parse_wav_loop_point(av->format->pb, args);

		if (start_offset >= 0 && av->audio_codec_context != NULL && av->audio_codec_context->sample_rate > 0) {
			double pts = (double)start_offset / (double)av->audio_codec_context->sample_rate;
			int loop_point = (int)round(pts * 1000.0);

			if (!(args->flags & FLAG_QUIET))
				psxavenc_log(args->runtime, PSXAVENC_LOG_INFO, "Detected loop point (from smpl data): %d ms", loop_point);
			return loop_point;
		}
	}

	AVDictionaryEntry *loop_start_tag = av_dict_get(av->format->metadata, "loop_start", 0, 0);

	if (loop_start_tag != NULL) {
		int loop_point = (int)((strtoll(loop_start_tag->value, NULL, 10) * 1000) / AV_TIME_BASE);

		if (!(args->flags & FLAG_QUIET))
			psxavenc_log(args->runtime, PSXAVENC_LOG_INFO, "Detected loop point (from metadata): %d ms", loop_point);
		return loop_point;
	}

	if (av->format->nb_chapters > 0) {
		if (av->format->nb_chapters > 1 && !(args->flags & FLAG_QUIET))
			psxavenc_log(args->runtime, PSXAVENC_LOG_WARN, "Warning: input file has %u chapters, using first one as loop point", av->format->nb_chapters);

		AVChapter *chapter = av->format->chapters[0];
		double pts = (double)chapter->start * (double)chapter->time_base.num / (double)chapter->time_base.den;
		int loop_point = (int)round(pts * 1000.0);

		if (!(args->flags & FLAG_QUIET))
			psxavenc_log(args->runtime, PSXAVENC_LOG_INFO, "Detected loop point (from first chapter): %d ms", loop_point);
		return loop_point;
	}

	return -1;
}

static void drain_audio_frames(decoder_t *decoder) {
	decoder_state_t *av = &(decoder->state);

	for (;;) {
		int ret = avcodec_receive_frame(av->audio_codec_context, av->frame);
		if (ret == AVERROR(EAGAIN)) {
			break;
		}
		if (ret == AVERROR_EOF) {
			av->audio_eof = true;
			break;
		}
		if (ret < 0) {
			break;
		}

		int frame_sample_count = swr_get_out_samples(av->resampler, av->frame->nb_samples);
		if (frame_sample_count > 0) {
			size_t buffer_size = sizeof(int16_t) * (size_t)av->sample_count_mul * (size_t)frame_sample_count;
			if (buffer_size > av->audio_resample_buf_cap) {
				uint8_t *new_buf = realloc(av->audio_resample_buf, buffer_size);
				if (new_buf == NULL) {
					av_frame_unref(av->frame);
					psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_ALLOC, "Out of memory in audio resample buffer");
					return;
				}
				av->audio_resample_buf = new_buf;
				av->audio_resample_buf_cap = buffer_size;
			}

			int converted = swr_convert(
				av->resampler,
				&(av->audio_resample_buf),
				frame_sample_count,
				(const uint8_t **)av->frame->data,
				av->frame->nb_samples
			);
			if (converted > 0) {
				size_t needed = (size_t)decoder->audio_sample_count + (size_t)(converted + 4032) * (size_t)av->sample_count_mul;
				if (!ensure_audio_capacity(decoder, needed)) {
					av_frame_unref(av->frame);
					return;
				}
				memcpy(
					&(decoder->audio_samples[decoder->audio_sample_count]),
					av->audio_resample_buf,
					sizeof(int16_t) * (size_t)converted * (size_t)av->sample_count_mul
				);
				decoder->audio_sample_count += converted * av->sample_count_mul;
			}
		}

		av_frame_unref(av->frame);
	}
}

static void poll_av_packet_audio(decoder_t *decoder, AVPacket *packet) {
	decoder_state_t *av = &(decoder->state);
	if (av->audio_codec_context == NULL)
		return;

	int ret = avcodec_send_packet(av->audio_codec_context, packet);
	if (ret < 0 && ret != AVERROR_EOF)
		return;

	drain_audio_frames(decoder);
}

static bool ensure_video_scaler(decoder_t *decoder, const AVFrame *frame) {
	decoder_state_t *av = &(decoder->state);
	int src_fmt = frame->format;
	int src_cs = frame->colorspace;
	if (src_cs == AVCOL_SPC_UNSPECIFIED && av->video_codec_context != NULL)
		src_cs = av->video_codec_context->colorspace;
	if (src_cs == AVCOL_SPC_UNSPECIFIED)
		src_cs = (frame->height >= 720) ? SWS_CS_ITU709 : SWS_CS_ITU601;

	bool is_yuvj = (src_fmt == AV_PIX_FMT_YUVJ420P || src_fmt == AV_PIX_FMT_YUVJ422P ||
		src_fmt == AV_PIX_FMT_YUVJ444P || src_fmt == AV_PIX_FMT_YUVJ440P);
	int src_range = (frame->color_range == AVCOL_RANGE_JPEG || is_yuvj) ? 1 : 0;

	if (
		av->scaler != NULL &&
		av->scaler_src_w == frame->width &&
		av->scaler_src_h == frame->height &&
		av->scaler_src_fmt == src_fmt &&
		av->scaler_src_cs == src_cs &&
		av->scaler_src_range == src_range
	) {
		return true;
	}

	int sws_algo = (
		((double)frame->width / (double)decoder->video_width >= 1.5) ||
		((double)frame->height / (double)decoder->video_height >= 1.5)
	) ? SWS_LANCZOS : SWS_BICUBIC;
	sws_algo |= SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT | SWS_FULL_CHR_H_INP;

	struct SwsContext *next_scaler = sws_getCachedContext(
		av->scaler,
		frame->width,
		frame->height,
		(enum AVPixelFormat)src_fmt,
		decoder->video_width,
		decoder->video_height,
		AV_PIX_FMT_YUVJ420P,
		sws_algo,
		NULL,
		NULL,
		NULL
	);
	if (next_scaler == NULL) {
		psxavenc_set_error(decoder->runtime, PSXAVENC_ERR_INPUT, "Failed to update libswscale context");
		return false;
	}
	av->scaler = next_scaler;
	av->scaler_src_w = frame->width;
	av->scaler_src_h = frame->height;
	av->scaler_src_fmt = src_fmt;
	av->scaler_src_cs = src_cs;
	av->scaler_src_range = src_range;

	sws_setColorspaceDetails(
		av->scaler,
		sws_getCoefficients(src_cs),
		src_range,
		sws_getCoefficients(SWS_CS_ITU601),
		1,
		0,
		1 << 16,
		1 << 16
	);
	if (av->swscale_options != NULL) {
		av_opt_set_from_string(av->scaler, av->swscale_options, NULL, "=", ":,");
	}
	return true;
}

static void drain_video_frames(decoder_t *decoder) {
	decoder_state_t *av = &(decoder->state);
	double pts_step = (double)decoder->video_fps_den / (double)decoder->video_fps_num;
	double eps = pts_step * 0.005;
	int y_plane_size = decoder->video_width * decoder->video_height;
	int c_plane_size = (decoder->video_width / 2) * (decoder->video_height / 2);
	int dst_strides[3] = {
		decoder->video_width,
		decoder->video_width / 2,
		decoder->video_width / 2
	};

	for (;;) {
		int ret = avcodec_receive_frame(av->video_codec_context, av->frame);
		if (ret == AVERROR(EAGAIN)) {
			break;
		}
		if (ret == AVERROR_EOF) {
			av->video_eof = true;
			break;
		}
		if (ret < 0) {
			break;
		}

		if (!av->frame->width || !av->frame->height || !av->frame->data[0]) {
			av_frame_unref(av->frame);
			continue;
		}

		int64_t raw_pts = av->frame->best_effort_timestamp;
		if (raw_pts == AV_NOPTS_VALUE)
			raw_pts = av->frame->pts;

		double pts;
		if (raw_pts != AV_NOPTS_VALUE && av->video_stream->time_base.den > 0)
			pts = (double)raw_pts * (double)av->video_stream->time_base.num / (double)av->video_stream->time_base.den;
		else
			pts = av->video_started ? av->video_next_pts : 0.0;

		if (!av->video_started) {
			av->video_started = true;
			av->video_next_pts = pts;
		} else if (pts + eps < av->video_next_pts) {
			av_frame_unref(av->frame);
			continue;
		}

		if (!ensure_video_scaler(decoder, av->frame)) {
			av_frame_unref(av->frame);
			return;
		}

		// Insert duplicate frames if input frame rate is lower than target frame rate.
		int dupe_frames = 0;
		if (av->has_last_scaled_frame && pts > av->video_next_pts + pts_step - eps) {
			dupe_frames = (int)floor((pts - av->video_next_pts + eps) / pts_step);
			if (dupe_frames < 0)
				dupe_frames = 0;
			if (dupe_frames > 300) {
				dupe_frames = 0;
				av->video_next_pts = pts;
			}
		}

		size_t needed_frames = (size_t)decoder->video_frame_count + (size_t)dupe_frames + 1;
		if (!ensure_video_capacity(decoder, needed_frames)) {
			av_frame_unref(av->frame);
			return;
		}

		for (; dupe_frames > 0 && av->has_last_scaled_frame; dupe_frames--) {
			memcpy(
				decoder->video_frames + (size_t)av->video_frame_dst_size * (size_t)decoder->video_frame_count,
				av->last_scaled_frame,
				(size_t)av->video_frame_dst_size
			);
			decoder->video_frame_count += 1;
			av->video_next_pts += pts_step;
		}

		uint8_t *dst_frame = decoder->video_frames + (size_t)av->video_frame_dst_size * (size_t)decoder->video_frame_count;
		uint8_t *dst_pointers[3] = {
			dst_frame,
			dst_frame + y_plane_size,
			dst_frame + y_plane_size + c_plane_size
		};

		sws_scale(
			av->scaler,
			(const uint8_t *const *)av->frame->data,
			av->frame->linesize,
			0,
			av->frame->height,
			dst_pointers,
			dst_strides
		);

		if (av->last_scaled_frame != NULL) {
			memcpy(av->last_scaled_frame, dst_frame, (size_t)av->video_frame_dst_size);
			av->has_last_scaled_frame = true;
		}

		decoder->video_frame_count += 1;
		av->video_next_pts += pts_step;
		av_frame_unref(av->frame);
	}
}

static void poll_av_packet_video(decoder_t *decoder, AVPacket *packet) {
	decoder_state_t *av = &(decoder->state);
	if (av->video_codec_context == NULL)
		return;

	int ret = avcodec_send_packet(av->video_codec_context, packet);
	if (ret < 0 && ret != AVERROR_EOF)
		return;

	drain_video_frames(decoder);
}

bool poll_av_data(decoder_t *decoder) {
	decoder_state_t *av = &(decoder->state);

	if (decoder->end_of_input)
		return false;
	if (psxavenc_is_cancelled(decoder->runtime))
		return false;

	AVPacket packet;
	memset(&packet, 0, sizeof(packet));

	if (av_read_frame(av->format, &packet) >= 0) {
		if (packet.stream_index == av->audio_stream_index)
			poll_av_packet_audio(decoder, &packet);
		else if (packet.stream_index == av->video_stream_index)
			poll_av_packet_video(decoder, &packet);

		av_packet_unref(&packet);
		return (decoder->runtime == NULL || decoder->runtime->error_code == PSXAVENC_OK);
	} else {
		// Flush decoders & resampler at EOF
		if (av->audio_codec_context != NULL && !av->audio_flushed) {
			av->audio_flushed = true;
			avcodec_send_packet(av->audio_codec_context, NULL);
			drain_audio_frames(decoder);

			if (av->resampler != NULL) {
				int rem = swr_get_out_samples(av->resampler, 0);
				if (rem > 0) {
					size_t buf_sz = sizeof(int16_t) * (size_t)av->sample_count_mul * (size_t)rem;
					if (buf_sz > av->audio_resample_buf_cap) {
						uint8_t *nb = realloc(av->audio_resample_buf, buf_sz);
						if (nb != NULL) {
							av->audio_resample_buf = nb;
							av->audio_resample_buf_cap = buf_sz;
						}
					}
					if (av->audio_resample_buf != NULL && av->audio_resample_buf_cap >= buf_sz) {
						int flushed = swr_convert(av->resampler, &(av->audio_resample_buf), rem, NULL, 0);
						if (flushed > 0 && ensure_audio_capacity(decoder, (size_t)decoder->audio_sample_count + (size_t)(flushed + 4032) * (size_t)av->sample_count_mul)) {
							memcpy(&(decoder->audio_samples[decoder->audio_sample_count]), av->audio_resample_buf, sizeof(int16_t) * (size_t)flushed * (size_t)av->sample_count_mul);
							decoder->audio_sample_count += flushed * av->sample_count_mul;
						}
					}
				}
			}
		}

		if (av->video_codec_context != NULL && !av->video_flushed) {
			av->video_flushed = true;
			avcodec_send_packet(av->video_codec_context, NULL);
			drain_video_frames(decoder);
		}

		// Pad trailing audio samples with 4032 zero frames to simplify block calculations.
		if (av->audio_stream != NULL && av->sample_count_mul > 0) {
			size_t padded_needed = (size_t)decoder->audio_sample_count + (size_t)4032 * (size_t)av->sample_count_mul;
			if (ensure_audio_capacity(decoder, padded_needed) && decoder->audio_samples != NULL) {
				memset(
					decoder->audio_samples + decoder->audio_sample_count,
					0,
					(size_t)4032 * (size_t)av->sample_count_mul * sizeof(int16_t)
				);
			}
		}

		decoder->end_of_input = true;
		return false;
	}
}

bool ensure_av_data(decoder_t *decoder, int needed_audio_samples, int needed_video_frames) {
	while (
		(needed_audio_samples && decoder->audio_sample_count <= needed_audio_samples) ||
		(needed_video_frames && decoder->video_frame_count <= needed_video_frames)
	) {
		if (psxavenc_is_cancelled(decoder->runtime))
			return false;
		if (!poll_av_data(decoder)) {
			if (decoder->runtime != NULL && decoder->runtime->error_code != PSXAVENC_OK)
				return false;
			return
				(decoder->audio_sample_count > 0 || !needed_audio_samples) &&
				(decoder->video_frame_count > 0 || !needed_video_frames);
		}
	}

	return true;
}

void retire_av_data(decoder_t *decoder, int retired_audio_samples, int retired_video_frames) {
	if (retired_audio_samples > decoder->audio_sample_count)
		retired_audio_samples = decoder->audio_sample_count;
	if (retired_video_frames > decoder->video_frame_count)
		retired_video_frames = decoder->video_frame_count;

	int sample_size = (int)sizeof(int16_t);
	int frame_size = decoder->state.video_frame_dst_size;

	if (retired_audio_samples > 0 && decoder->audio_samples != NULL) {
		if (decoder->audio_sample_count > retired_audio_samples) {
			memmove(
				decoder->audio_samples,
				decoder->audio_samples + retired_audio_samples,
				(size_t)(decoder->audio_sample_count - retired_audio_samples) * (size_t)sample_size
			);
		}
		decoder->audio_sample_count -= retired_audio_samples;
	}
	if (retired_video_frames > 0 && decoder->video_frames != NULL) {
		if (decoder->video_frame_count > retired_video_frames) {
			memmove(
				decoder->video_frames,
				decoder->video_frames + (size_t)retired_video_frames * (size_t)frame_size,
				(size_t)(decoder->video_frame_count - retired_video_frames) * (size_t)frame_size
			);
		}
		decoder->video_frame_count -= retired_video_frames;
	}
}

void close_av_data(decoder_t *decoder) {
	decoder_state_t *av = &(decoder->state);

	if (av->frame != NULL)
		av_frame_free(&(av->frame));
	if (av->resampler != NULL)
		swr_free(&(av->resampler));
	if (av->scaler != NULL) {
		sws_freeContext(av->scaler);
		av->scaler = NULL;
	}
	if (av->audio_codec_context != NULL)
		avcodec_free_context(&(av->audio_codec_context));
	if (av->video_codec_context != NULL)
		avcodec_free_context(&(av->video_codec_context));
	if (av->format != NULL)
		avformat_close_input(&(av->format));

	if (av->audio_resample_buf != NULL) {
		free(av->audio_resample_buf);
		av->audio_resample_buf = NULL;
		av->audio_resample_buf_cap = 0;
	}
	if (decoder->audio_samples != NULL) {
		free(decoder->audio_samples);
		decoder->audio_samples = NULL;
		av->audio_buf_cap = 0;
	}
	if (av->last_scaled_frame != NULL) {
		free(av->last_scaled_frame);
		av->last_scaled_frame = NULL;
		av->has_last_scaled_frame = false;
	}
	if (decoder->video_frames != NULL) {
		free(decoder->video_frames);
		decoder->video_frames = NULL;
		av->video_buf_cap_frames = 0;
	}
}
