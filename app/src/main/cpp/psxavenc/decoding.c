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

#include "common.h"

enum {
	LOOP_TYPE_FORWARD   = 0,
	LOOP_TYPE_PING_PONG = 1,
	LOOP_TYPE_BACKWARD  = 2
};

// FFmpeg does not parse "smpl" chunks out of .wav files on its own, so a
// minimal RIFF chunk parser is used alongside chapter & metadata tag fallbacks.
static int parse_wav_loop_point(AVIOContext *pb, settings_t *settings)
{
	if (pb == NULL || !pb->seekable) {
		if (!settings->quiet) {
			psxavenc_log(settings, PSXAVENC_LOG_WARN, "Warning: input file is not seekable, cannot parse loop points");
		}
		return -1;
	}

	int64_t saved_file_pos = avio_tell(pb);
	int start_offset = -1;

	if (avio_seek(pb, 0, SEEK_SET) != 0) {
		return -1;
	}

	uint32_t riff_magic = avio_rl32(pb);
	(void)avio_rl32(pb); // File size
	uint32_t wave_magic = avio_rl32(pb);
	if (riff_magic != MKTAG('R', 'I', 'F', 'F') || wave_magic != MKTAG('W', 'A', 'V', 'E')) {
		avio_seek(pb, saved_file_pos, SEEK_SET);
		return -1;
	}

	while (!avio_feof(pb)) {
		uint32_t chunk_type = avio_rl32(pb);
		uint32_t chunk_size = avio_rl32(pb);
		if (avio_feof(pb)) {
			break;
		}

		if (chunk_type != MKTAG('s', 'm', 'p', 'l') || chunk_size < (sizeof(uint32_t) * 9)) {
			avio_skip(pb, (int64_t)chunk_size + (chunk_size & 1u));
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

		if (loop_count == 0 || chunk_size < (sizeof(uint32_t) * 15)) {
			break;
		}
		if (loop_count > 1 && !settings->quiet) {
			psxavenc_log(settings, PSXAVENC_LOG_WARN, "Warning: input file has %u loop points, using first one", loop_count);
		}

		avio_rl32(pb); // Loop ID
		uint32_t loop_type = avio_rl32(pb);
		start_offset = (int)avio_rl32(pb);
		avio_rl32(pb); // End offset
		avio_rl32(pb); // Sample fraction
		uint32_t play_count = avio_rl32(pb);

		if (!settings->quiet) {
			if (loop_type != LOOP_TYPE_FORWARD) {
				psxavenc_log(settings, PSXAVENC_LOG_WARN, "Warning: treating %s loop as forward loop",
					(loop_type == LOOP_TYPE_PING_PONG) ? "ping-pong" : "backward");
			}
			if (play_count != 0) {
				psxavenc_log(settings, PSXAVENC_LOG_WARN, "Warning: treating loop repeating %u times as endless loop", play_count);
			}
		}
		break;
	}

	avio_seek(pb, saved_file_pos, SEEK_SET);
	return start_offset;
}

int get_av_loop_point(settings_t *settings)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	if (av->format == NULL || av->format->iformat == NULL) {
		return -1;
	}

	if (strcmp(av->format->iformat->name, "wav") == 0 &&
		av->audio_stream != NULL &&
		av->audio_codec_context != NULL &&
		av->audio_codec_context->sample_rate > 0) {
		int start_offset = parse_wav_loop_point(av->format->pb, settings);
		if (start_offset >= 0) {
			double pts = (double)start_offset / (double)av->audio_codec_context->sample_rate;
			int loop_point = (int)llround(pts * 1000.0);
			if (!settings->quiet) {
				psxavenc_log(settings, PSXAVENC_LOG_INFO, "Detected loop point (from smpl data): %d ms", loop_point);
			}
			return loop_point;
		}
	}

	AVDictionaryEntry *loop_start_tag = av_dict_get(av->format->metadata, "loop_start", NULL, 0);
	if (loop_start_tag != NULL && loop_start_tag->value != NULL) {
		int loop_point = (int)((strtoll(loop_start_tag->value, NULL, 10) * 1000LL) / AV_TIME_BASE);
		if (loop_point >= 0) {
			if (!settings->quiet) {
				psxavenc_log(settings, PSXAVENC_LOG_INFO, "Detected loop point (from metadata): %d ms", loop_point);
			}
			return loop_point;
		}
	}

	if (av->format->nb_chapters > 0) {
		if (av->format->nb_chapters > 1 && !settings->quiet) {
			psxavenc_log(settings, PSXAVENC_LOG_WARN, "Warning: input file has %u chapters, using first one as loop point",
				av->format->nb_chapters);
		}
		AVChapter *chapter = av->format->chapters[0];
		if (chapter->time_base.den > 0) {
			double pts = (double)chapter->start * (double)chapter->time_base.num / (double)chapter->time_base.den;
			int loop_point = (int)llround(pts * 1000.0);
			if (loop_point >= 0) {
				if (!settings->quiet) {
					psxavenc_log(settings, PSXAVENC_LOG_INFO, "Detected loop point (from first chapter): %d ms", loop_point);
				}
				return loop_point;
			}
		}
	}

	return -1;
}

static int compute_phone_safe_threads(void)
{
	long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
	if (ncpu <= 2) return 1;
	int threads = (int)(ncpu / 2);
	if (threads < 2) threads = 2;
	if (threads > 4) threads = 4;
	return threads;
}

static bool ensure_audio_append_space(settings_t *settings, size_t extra_samples_with_pad)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	size_t active = (size_t)settings->audio_sample_count;
	size_t needed_tail = av->audio_read_offset + active + extra_samples_with_pad;

	if (needed_tail <= av->audio_buf_cap && av->audio_buf_base != NULL) {
		settings->audio_samples = av->audio_buf_base + av->audio_read_offset;
		return true;
	}

	// Compact in-place first if read_offset freed enough space
	if (av->audio_buf_base != NULL && av->audio_read_offset > 0) {
		if (active > 0) {
			memmove(av->audio_buf_base, av->audio_buf_base + av->audio_read_offset, active * sizeof(int16_t));
		}
		av->audio_read_offset = 0;
		if (active + extra_samples_with_pad <= av->audio_buf_cap) {
			settings->audio_samples = av->audio_buf_base;
			return true;
		}
	}

	size_t min_cap = active + extra_samples_with_pad;
	size_t new_cap = (av->audio_buf_cap > 0) ? (av->audio_buf_cap * 2) : 65536;
	while (new_cap < min_cap) {
		new_cap *= 2;
	}

	int16_t *new_buf = (int16_t *)realloc(av->audio_buf_base, new_cap * sizeof(int16_t));
	if (new_buf == NULL) {
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Out of memory growing audio sample buffer");
		return false;
	}

	av->audio_buf_base = new_buf;
	av->audio_buf_cap = new_cap;
	settings->audio_samples = av->audio_buf_base + av->audio_read_offset;
	return true;
}

static bool ensure_video_append_space(settings_t *settings, size_t extra_frames)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	size_t frame_bytes = (size_t)av->video_frame_dst_size;
	size_t active = (size_t)settings->video_frame_count;
	size_t needed_tail = av->video_read_offset_frames + active + extra_frames;

	if (needed_tail <= av->video_buf_cap_frames && av->video_buf_base != NULL) {
		settings->video_frames = av->video_buf_base + av->video_read_offset_frames * frame_bytes;
		return true;
	}

	// Compact in-place first so we reuse allocated frames without realloc
	if (av->video_buf_base != NULL && av->video_read_offset_frames > 0) {
		if (active > 0) {
			memmove(
				av->video_buf_base,
				av->video_buf_base + av->video_read_offset_frames * frame_bytes,
				active * frame_bytes
			);
		}
		av->video_read_offset_frames = 0;
		if (active + extra_frames <= av->video_buf_cap_frames) {
			settings->video_frames = av->video_buf_base;
			return true;
		}
	}

	size_t min_cap = active + extra_frames;
	size_t new_cap = (av->video_buf_cap_frames > 0) ? (av->video_buf_cap_frames * 2) : 8;
	while (new_cap < min_cap) {
		new_cap *= 2;
	}

	uint8_t *new_buf = (uint8_t *)realloc(av->video_buf_base, new_cap * frame_bytes);
	if (new_buf == NULL) {
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Out of memory growing video frame buffer");
		return false;
	}

	av->video_buf_base = new_buf;
	av->video_buf_cap_frames = new_cap;
	settings->video_frames = av->video_buf_base + av->video_read_offset_frames * frame_bytes;
	return true;
}

static void probe_media_duration_and_frames(settings_t *settings)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	settings->total_duration_us = -1;
	settings->total_frames = 0;

	if (av->format != NULL && av->format->duration != AV_NOPTS_VALUE && av->format->duration > 0) {
		settings->total_duration_us = av_rescale_q(av->format->duration, AV_TIME_BASE_Q, (AVRational){1, 1000000});
	}

	if (settings->total_duration_us <= 0 && av->video_stream != NULL &&
		av->video_stream->duration != AV_NOPTS_VALUE && av->video_stream->duration > 0) {
		settings->total_duration_us = av_rescale_q(
			av->video_stream->duration,
			av->video_stream->time_base,
			(AVRational){1, 1000000}
		);
	}

	if (settings->total_duration_us <= 0 && av->audio_stream != NULL &&
		av->audio_stream->duration != AV_NOPTS_VALUE && av->audio_stream->duration > 0) {
		settings->total_duration_us = av_rescale_q(
			av->audio_stream->duration,
			av->audio_stream->time_base,
			(AVRational){1, 1000000}
		);
	}

	if (av->video_stream != NULL) {
		if (settings->total_duration_us > 0 && settings->video_fps_den > 0) {
			double duration_sec = (double)settings->total_duration_us / 1000000.0;
			double est_frames = duration_sec * (double)settings->video_fps_num / (double)settings->video_fps_den;
			if (est_frames >= 1.0) {
				settings->total_frames = (int64_t)(est_frames + 0.5);
			}
		} else if (av->video_stream->nb_frames > 0) {
			if (av->video_stream->avg_frame_rate.num > 0 && av->video_stream->avg_frame_rate.den > 0) {
				double in_dur = (double)av->video_stream->nb_frames *
					(double)av->video_stream->avg_frame_rate.den /
					(double)av->video_stream->avg_frame_rate.num;
				settings->total_frames = (int64_t)(in_dur * (double)settings->video_fps_num / (double)settings->video_fps_den + 0.5);
				if (settings->total_duration_us <= 0 && in_dur > 0.0) {
					settings->total_duration_us = (int64_t)(in_dur * 1000000.0);
				}
			} else {
				settings->total_frames = av->video_stream->nb_frames;
			}
		}
	}
}

bool open_av_data(const char *filename, settings_t *settings, bool use_audio, bool use_video, bool audio_required, bool video_required)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	memset(av, 0, sizeof(*av));
	av->audio_stream_index = -1;
	av->video_stream_index = -1;

	if (settings->quiet) {
		av_log_set_level(AV_LOG_QUIET);
	} else {
		av_log_set_level(AV_LOG_WARNING);
	}

	av->format = avformat_alloc_context();
	if (av->format == NULL) {
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Failed to allocate AVFormatContext");
		return false;
	}

	int open_ret = avformat_open_input(&(av->format), filename, NULL, NULL);
	if (open_ret < 0) {
		char errbuf[AV_ERROR_MAX_STRING_SIZE];
		av_strerror(open_ret, errbuf, sizeof(errbuf));
		psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "avformat_open_input failed: %s", errbuf);
		return false;
	}

	int info_ret = avformat_find_stream_info(av->format, NULL);
	if (info_ret < 0) {
		char errbuf[AV_ERROR_MAX_STRING_SIZE];
		av_strerror(info_ret, errbuf, sizeof(errbuf));
		psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "avformat_find_stream_info failed: %s", errbuf);
		return false;
	}

	if (use_audio) {
		for (unsigned int i = 0; i < av->format->nb_streams; i++) {
			if (av->format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
				if (av->audio_stream_index >= 0) {
					psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Input file must have a single audio track");
					return false;
				}
				av->audio_stream_index = (int)i;
			}
		}
		if (audio_required && av->audio_stream_index == -1) {
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Input file has no audio data");
			return false;
		}
	}

	if (use_video) {
		for (unsigned int i = 0; i < av->format->nb_streams; i++) {
			if (av->format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
				if (av->video_stream_index >= 0) {
					psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Input file must have a single video track");
					return false;
				}
				av->video_stream_index = (int)i;
			}
		}
		if (video_required && av->video_stream_index == -1) {
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Input file has no video data");
			return false;
		}
	}

	av->audio_stream = (av->audio_stream_index != -1 ? av->format->streams[av->audio_stream_index] : NULL);
	av->video_stream = (av->video_stream_index != -1 ? av->format->streams[av->video_stream_index] : NULL);

	if (av->audio_stream != NULL) {
		const AVCodec *codec = avcodec_find_decoder(av->audio_stream->codecpar->codec_id);
		if (codec == NULL) {
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Unsupported audio codec ID: %d", av->audio_stream->codecpar->codec_id);
			return false;
		}
		av->audio_codec_context = avcodec_alloc_context3(codec);
		if (av->audio_codec_context == NULL) {
			psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Failed to allocate audio AVCodecContext");
			return false;
		}
		if (avcodec_parameters_to_context(av->audio_codec_context, av->audio_stream->codecpar) < 0) {
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Failed to copy audio codec parameters");
			return false;
		}
		if (avcodec_open2(av->audio_codec_context, codec, NULL) < 0) {
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Failed to open audio decoder (%s)", codec->name);
			return false;
		}

		AVChannelLayout layout;
		memset(&layout, 0, sizeof(layout));
		layout.nb_channels = settings->channels;
		if (settings->channels <= 2) {
			layout.order = AV_CHANNEL_ORDER_NATIVE;
			layout.u.mask = (settings->channels == 2) ? AV_CH_LAYOUT_STEREO : AV_CH_LAYOUT_MONO;
		} else {
			layout.order = AV_CHANNEL_ORDER_UNSPEC;
		}
		if (!settings->quiet && settings->channels > av->audio_codec_context->ch_layout.nb_channels) {
			psxavenc_log(settings, PSXAVENC_LOG_WARN, "Warning: input file has less than %d channels", settings->channels);
		}

		av->sample_count_mul = settings->channels;
		if (swr_alloc_set_opts2(
			&av->resampler,
			&layout,
			AV_SAMPLE_FMT_S16,
			settings->frequency,
			&av->audio_codec_context->ch_layout,
			av->audio_codec_context->sample_fmt,
			av->audio_codec_context->sample_rate,
			0,
			NULL
		) < 0) {
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Failed to configure libswresample");
			return false;
		}
		if (settings->swresample_options && settings->swresample_options[0] != '\0') {
			if (av_opt_set_from_string(av->resampler, settings->swresample_options, NULL, "=", ":,") < 0) {
				psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid libswresample options: %s", settings->swresample_options);
				return false;
			}
		}

		if (swr_init(av->resampler) < 0) {
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Failed to initialize libswresample");
			return false;
		}
	}

	if (av->video_stream != NULL) {
		const AVCodec *codec = avcodec_find_decoder(av->video_stream->codecpar->codec_id);
		if (codec == NULL) {
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Unsupported video codec ID: %d", av->video_stream->codecpar->codec_id);
			return false;
		}
		av->video_codec_context = avcodec_alloc_context3(codec);
		if (av->video_codec_context == NULL) {
			psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Failed to allocate video AVCodecContext");
			return false;
		}
		if (avcodec_parameters_to_context(av->video_codec_context, av->video_stream->codecpar) < 0) {
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Failed to copy video codec parameters");
			return false;
		}
		// Enable phone-safe multi-threaded H.264/HEVC/VP9 decoding without starving UI cores
		av->video_codec_context->thread_count = compute_phone_safe_threads();
		av->video_codec_context->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;

		if (avcodec_open2(av->video_codec_context, codec, NULL) < 0) {
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Failed to open video decoder (%s)", codec->name);
			return false;
		}

		if (!settings->quiet && (
			settings->video_width > av->video_codec_context->width ||
			settings->video_height > av->video_codec_context->height
		)) {
			psxavenc_log(settings, PSXAVENC_LOG_WARN, "Warning: input file has resolution lower than %dx%d",
				settings->video_width, settings->video_height
			);
		}
		if (!settings->ignore_aspect_ratio) {
			double src_ratio = (double)av->video_codec_context->width / (double)av->video_codec_context->height;
			double dst_ratio = (double)settings->video_width / (double)settings->video_height;
			if (src_ratio < dst_ratio) {
				settings->video_width = (int)((double)settings->video_height * src_ratio + 15.0) & ~15;
			} else {
				settings->video_height = (int)((double)settings->video_width / src_ratio + 15.0) & ~15;
			}
			if (settings->video_width < 16) settings->video_width = 16;
			if (settings->video_height < 16) settings->video_height = 16;
		}

		// High & Auto use sharp Lanczos downscaling; Medium & Low use smooth Bicubic.
		// SWS_FULL_CHR_H_INT prevents coarse subsampled chroma stair-stepping on diagonal color edges.
		int sws_flags = (settings->video_quality == PSX_VIDEO_QUALITY_HIGH ||
						 settings->video_quality == PSX_VIDEO_QUALITY_AUTO)
			? (SWS_LANCZOS | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT)
			: (SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT);
		av->scaler = sws_getContext(
			av->video_codec_context->width,
			av->video_codec_context->height,
			av->video_codec_context->pix_fmt,
			settings->video_width,
			settings->video_height,
			AV_PIX_FMT_YUV420P,
			sws_flags,
			NULL,
			NULL,
			NULL
		);
		if (av->scaler == NULL) {
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Failed to initialize libswscale context");
			return false;
		}

		// Match MDEC full-range ITU-R BT.601 color space, defaulting unspecified HD streams to BT.709
		int src_cs = av->video_codec_context->colorspace;
		if (src_cs == AVCOL_SPC_UNSPECIFIED) {
			src_cs = (av->video_codec_context->height >= 720 || av->video_codec_context->width >= 1280)
				? SWS_CS_ITU709
				: SWS_CS_ITU601;
		}
		sws_setColorspaceDetails(
			av->scaler,
			sws_getCoefficients(src_cs),
			av->video_codec_context->color_range == AVCOL_RANGE_JPEG,
			sws_getCoefficients(SWS_CS_ITU601),
			1,
			0,
			1 << 16,
			1 << 16
		);

		if (settings->swscale_options && settings->swscale_options[0] != '\0') {
			if (av_opt_set_from_string(av->scaler, settings->swscale_options, NULL, "=", ":,") < 0) {
				psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Invalid libswscale options: %s", settings->swscale_options);
				return false;
			}
		}

		av->video_frame_dst_size = 3 * settings->video_width * settings->video_height / 2;
	}

	av->frame = av_frame_alloc();
	if (av->frame == NULL) {
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Failed to allocate AVFrame");
		return false;
	}

	settings->audio_samples = NULL;
	settings->audio_sample_count = 0;
	settings->video_frames = NULL;
	settings->video_frame_count = 0;
	settings->end_of_input = false;

	probe_media_duration_and_frames(settings);

	if (!settings->quiet) {
		if (settings->total_duration_us > 0) {
			psxavenc_log(settings, PSXAVENC_LOG_INFO, "Input duration: %.2f s (estimated video frames: %lld)",
				(double)settings->total_duration_us / 1000000.0,
				(long long)settings->total_frames
			);
		} else {
			psxavenc_log(settings, PSXAVENC_LOG_INFO, "Input duration: unknown (progress will be indeterminate)");
		}
	}

	return true;
}

static bool drain_decoded_audio_frames(settings_t *settings)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);

	while (avcodec_receive_frame(av->audio_codec_context, av->frame) == 0) {
		int out_samples = swr_get_out_samples(av->resampler, av->frame->nb_samples);
		if (out_samples > 0) {
			size_t needed_bytes = sizeof(int16_t) * (size_t)av->sample_count_mul * (size_t)out_samples;
			if (needed_bytes > av->audio_resample_buf_cap) {
				size_t new_cap = (av->audio_resample_buf_cap > 0) ? (av->audio_resample_buf_cap * 2) : 32768;
				while (new_cap < needed_bytes) new_cap *= 2;
				uint8_t *nb = (uint8_t *)realloc(av->audio_resample_buf, new_cap);
				if (nb == NULL) {
					av_frame_unref(av->frame);
					psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Out of memory allocating audio resample buffer");
					return false;
				}
				av->audio_resample_buf = nb;
				av->audio_resample_buf_cap = new_cap;
			}

			uint8_t *out_planes[1] = { av->audio_resample_buf };
			int frame_sample_count = swr_convert(
				av->resampler,
				out_planes,
				out_samples,
				(const uint8_t **)av->frame->data,
				av->frame->nb_samples
			);
			if (frame_sample_count > 0) {
				size_t incoming_vals = (size_t)frame_sample_count * (size_t)av->sample_count_mul;
				size_t pad_vals = 4032u * (size_t)av->sample_count_mul;
				if (!ensure_audio_append_space(settings, incoming_vals + pad_vals)) {
					av_frame_unref(av->frame);
					return false;
				}
				memcpy(
					settings->audio_samples + settings->audio_sample_count,
					av->audio_resample_buf,
					incoming_vals * sizeof(int16_t)
				);
				settings->audio_sample_count += (int)incoming_vals;
			}
		}
		av_frame_unref(av->frame);
	}
	return true;
}

static bool poll_av_packet_audio(settings_t *settings, AVPacket *packet)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	int ret = avcodec_send_packet(av->audio_codec_context, packet);
	if (ret < 0 && ret != AVERROR(EAGAIN) && ret != AVERROR_EOF) {
		return true;
	}
	return drain_decoded_audio_frames(settings);
}

static bool drain_decoded_video_frames(settings_t *settings)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	double pts_step = ((double)settings->video_fps_den) / (double)settings->video_fps_num;
	int plane_size = settings->video_width * settings->video_height;
	int chroma_width = settings->video_width / 2;
	int chroma_plane_size = plane_size / 4;
	int dst_strides[3] = { settings->video_width, chroma_width, chroma_width };

	while (avcodec_receive_frame(av->video_codec_context, av->frame) == 0) {
		if (!av->frame->width || !av->frame->height || !av->frame->data[0]) {
			av_frame_unref(av->frame);
			continue;
		}

		int64_t raw_pts = (av->frame->pts != AV_NOPTS_VALUE) ? av->frame->pts : av->frame->best_effort_timestamp;
		double pts = (raw_pts != AV_NOPTS_VALUE)
			? (((double)raw_pts) * (double)av->video_stream->time_base.num) / (double)av->video_stream->time_base.den
			: av->video_next_pts;

		if (av->video_pts_initialized && (pts + pts_step * 0.25) < av->video_next_pts) {
			av_frame_unref(av->frame);
			continue;
		}
		if (!av->video_pts_initialized) {
			av->video_pts_initialized = true;
			av->video_next_pts = pts;
		}

		int dupe_frames = (int)floor((pts - av->video_next_pts) / pts_step + 0.0001);
		if (dupe_frames < 0) dupe_frames = 0;
		if (dupe_frames > 30) dupe_frames = 30; // Guard against corrupt timestamp jumps

		if (!ensure_video_append_space(settings, (size_t)dupe_frames + 1)) {
			av_frame_unref(av->frame);
			return false;
		}

		size_t frame_bytes = (size_t)av->video_frame_dst_size;
		for (; dupe_frames > 0 && settings->video_frame_count > 0; dupe_frames--) {
			memcpy(
				settings->video_frames + frame_bytes * (size_t)settings->video_frame_count,
				settings->video_frames + frame_bytes * (size_t)(settings->video_frame_count - 1),
				frame_bytes
			);
			settings->video_frame_count += 1;
			av->video_next_pts += pts_step;
		}

		uint8_t *dst_frame = settings->video_frames + frame_bytes * (size_t)settings->video_frame_count;
		uint8_t *dst_pointers[3] = {
			dst_frame,
			dst_frame + plane_size,
			dst_frame + plane_size + chroma_plane_size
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

		settings->video_frame_count += 1;
		av->video_next_pts += pts_step;
		av_frame_unref(av->frame);
	}
	return true;
}

static bool poll_av_packet_video(settings_t *settings, AVPacket *packet)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	int ret = avcodec_send_packet(av->video_codec_context, packet);
	if (ret < 0 && ret != AVERROR(EAGAIN) && ret != AVERROR_EOF) {
		return true;
	}
	return drain_decoded_video_frames(settings);
}

static bool enqueue_video_packet(settings_t *settings, AVPacket *src_pkt)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	video_pkt_node_t *node = (video_pkt_node_t *)malloc(sizeof(video_pkt_node_t));
	if (node == NULL) {
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Out of memory queuing compressed video packet");
		return false;
	}
	node->pkt = av_packet_alloc();
	if (node->pkt == NULL) {
		free(node);
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Out of memory allocating AVPacket");
		return false;
	}
	av_packet_move_ref(node->pkt, src_pkt);
	node->next = NULL;
	if (av->video_pkt_tail != NULL) {
		av->video_pkt_tail->next = node;
	} else {
		av->video_pkt_head = node;
	}
	av->video_pkt_tail = node;
	return true;
}

static AVPacket *dequeue_video_packet(av_decoder_state_t *av)
{
	video_pkt_node_t *node = av->video_pkt_head;
	if (node == NULL) {
		return NULL;
	}
	av->video_pkt_head = node->next;
	if (av->video_pkt_head == NULL) {
		av->video_pkt_tail = NULL;
	}
	AVPacket *pkt = node->pkt;
	free(node);
	return pkt;
}

static void clear_video_pkt_queue(av_decoder_state_t *av)
{
	while (av->video_pkt_head != NULL) {
		AVPacket *pkt = dequeue_video_packet(av);
		av_packet_free(&pkt);
	}
}

static bool poll_av_data_ex(settings_t *settings, bool need_audio, bool need_video)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	AVPacket packet;

	if (settings->end_of_input || psxavenc_is_cancelled(settings) || settings->error_code != PSXAVENC_OK) {
		return false;
	}

	// Keep uncompressed YUV queue bounded to <= 8 frames by holding compressed AVPackets until needed.
	// This prevents multi-hundred-MB RAM spikes and zRAM freezes on long HD STR encodes.
	if (av->video_pkt_head != NULL && (need_video || settings->video_frame_count < 8)) {
		AVPacket *qpkt = dequeue_video_packet(av);
		bool ok = poll_av_packet_video(settings, qpkt);
		av_packet_free(&qpkt);
		return ok;
	}

	if (av->demux_eof) {
		if (av->video_pkt_head == NULL) {
			if (av->video_codec_context != NULL && !av->video_flushed) {
				av->video_flushed = true;
				avcodec_send_packet(av->video_codec_context, NULL);
				if (!drain_decoded_video_frames(settings)) {
					return false;
				}
			}
			settings->end_of_input = true;
			return false;
		}
		(void)need_audio;
		return false;
	}

	if (av_read_frame(av->format, &packet) >= 0) {
		bool ok = true;
		if (packet.stream_index == av->audio_stream_index) {
			ok = poll_av_packet_audio(settings, &packet);
			av_packet_unref(&packet);
		} else if (packet.stream_index == av->video_stream_index) {
			if (!need_video && settings->video_frame_count >= 8) {
				ok = enqueue_video_packet(settings, &packet);
			} else {
				ok = poll_av_packet_video(settings, &packet);
				av_packet_unref(&packet);
			}
		} else {
			av_packet_unref(&packet);
		}
		return ok;
	} else {
		av->demux_eof = true;

		if (av->audio_codec_context != NULL && !av->audio_flushed) {
			av->audio_flushed = true;
			avcodec_send_packet(av->audio_codec_context, NULL);
			if (!drain_decoded_audio_frames(settings)) {
				return false;
			}
		}

		// Pad trailing audio buffer with 4032 silent frames for safe sector boundary reads
		if (av->audio_stream != NULL && settings->audio_samples != NULL) {
			size_t pad_vals = 4032u * (size_t)av->sample_count_mul;
			if (ensure_audio_append_space(settings, pad_vals)) {
				memset(settings->audio_samples + settings->audio_sample_count, 0, pad_vals * sizeof(int16_t));
			}
		}

		if (av->video_pkt_head == NULL) {
			if (av->video_codec_context != NULL && !av->video_flushed) {
				av->video_flushed = true;
				avcodec_send_packet(av->video_codec_context, NULL);
				if (!drain_decoded_video_frames(settings)) {
					return false;
				}
			}
			settings->end_of_input = true;
			return false;
		}

		if (need_video || settings->video_frame_count < 8) {
			AVPacket *qpkt = dequeue_video_packet(av);
			bool ok = poll_av_packet_video(settings, qpkt);
			av_packet_free(&qpkt);
			return ok;
		}
		return false;
	}
}

bool poll_av_data(settings_t *settings)
{
	return poll_av_data_ex(settings, true, true);
}

bool ensure_av_data(settings_t *settings, int needed_audio_samples, int needed_video_frames)
{
	while (settings->audio_sample_count < needed_audio_samples || settings->video_frame_count < needed_video_frames) {
		if (psxavenc_is_cancelled(settings) || settings->error_code != PSXAVENC_OK) {
			return false;
		}
		bool need_audio = (settings->audio_sample_count < needed_audio_samples);
		bool need_video = (settings->video_frame_count < needed_video_frames);
		if (!poll_av_data_ex(settings, need_audio, need_video)) {
			if (psxavenc_is_cancelled(settings) || settings->error_code != PSXAVENC_OK) {
				return false;
			}
			return (settings->audio_sample_count || !needed_audio_samples)
				&& (settings->video_frame_count || !needed_video_frames);
		}
	}

	return true;
}

void retire_av_data(settings_t *settings, int retired_audio_samples, int retired_video_frames)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);

	if (retired_audio_samples > settings->audio_sample_count) {
		retired_audio_samples = settings->audio_sample_count;
	}
	if (retired_video_frames > settings->video_frame_count) {
		retired_video_frames = settings->video_frame_count;
	}

	// O(1) ring-offset advance — ZERO memmove per packet/frame!
	if (retired_audio_samples > 0 && av->audio_buf_base != NULL) {
		settings->audio_sample_count -= retired_audio_samples;
		if (settings->audio_sample_count == 0) {
			av->audio_read_offset = 0;
		} else {
			av->audio_read_offset += (size_t)retired_audio_samples;
		}
		settings->audio_samples = av->audio_buf_base + av->audio_read_offset;
	}

	if (retired_video_frames > 0 && av->video_buf_base != NULL) {
		settings->video_frame_count -= retired_video_frames;
		if (settings->video_frame_count == 0) {
			av->video_read_offset_frames = 0;
		} else {
			av->video_read_offset_frames += (size_t)retired_video_frames;
		}
		settings->video_frames = av->video_buf_base + av->video_read_offset_frames * (size_t)av->video_frame_dst_size;
	}
}

void close_av_data(settings_t *settings)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);

	mdec_destroy_thread_pool(&(settings->state_vid));
	clear_video_pkt_queue(av);

	if (av->frame != NULL) {
		av_frame_free(&(av->frame));
	}
	if (av->resampler != NULL) {
		swr_free(&(av->resampler));
	}
	if (av->scaler != NULL) {
		sws_freeContext(av->scaler);
		av->scaler = NULL;
	}
	if (av->audio_codec_context != NULL) {
		avcodec_free_context(&(av->audio_codec_context));
	}
	if (av->video_codec_context != NULL) {
		avcodec_free_context(&(av->video_codec_context));
	}
	if (av->format != NULL) {
		avformat_close_input(&(av->format));
	}

	if (av->audio_resample_buf != NULL) {
		free(av->audio_resample_buf);
		av->audio_resample_buf = NULL;
	}
	av->audio_resample_buf_cap = 0;

	if (av->audio_buf_base != NULL) {
		free(av->audio_buf_base);
		av->audio_buf_base = NULL;
	}
	av->audio_buf_cap = 0;
	av->audio_read_offset = 0;
	settings->audio_samples = NULL;
	settings->audio_sample_count = 0;

	if (av->video_buf_base != NULL) {
		free(av->video_buf_base);
		av->video_buf_base = NULL;
	}
	av->video_buf_cap_frames = 0;
	av->video_read_offset_frames = 0;
	settings->video_frames = NULL;
	settings->video_frame_count = 0;

	for (int i = 0; i < 6; i++) {
		if (settings->state_vid.dct_block_lists[i] != NULL) {
			free(settings->state_vid.dct_block_lists[i]);
			settings->state_vid.dct_block_lists[i] = NULL;
		}
	}
}
