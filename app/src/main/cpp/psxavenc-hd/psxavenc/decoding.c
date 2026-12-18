/*
psxavenc-hd: MDEC video + SPU/XA-ADPCM audio encoder frontend
decoding.c: High-speed multi-threaded FFmpeg demuxer, audio resampler, and scaler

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
2. Altered source versions must be plainly marked as such, and must not
   misrepresented as being the original software.
3. This notice may not be removed or altered from any source distribution.
*/

#include "common.h"

static int compute_decoder_threads(int max_threads)
{
	if (max_threads == 1)
		return 1;
	long n = sysconf(_SC_NPROCESSORS_ONLN);
	int cap = (max_threads > 1 && max_threads < 4) ? max_threads : 4;
	if (n <= 1) return 1;
	if (n > cap) return cap;
	return (int)n;
}

static bool ensure_audio_capacity(settings_t *settings, size_t needed_samples_with_pad)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	if (needed_samples_with_pad <= av->audio_buf_cap)
		return true;

	size_t new_cap = (av->audio_buf_cap > 0) ? av->audio_buf_cap : 16384;
	while (new_cap < needed_samples_with_pad)
		new_cap *= 2;

	int16_t *new_ptr = realloc(settings->audio_samples, new_cap * sizeof(int16_t));
	if (new_ptr == NULL)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Out of memory growing audio sample buffer");
		return false;
	}
	settings->audio_samples = new_ptr;
	av->audio_buf_cap = new_cap;
	return true;
}

static bool ensure_video_capacity(settings_t *settings, size_t needed_frames)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	if (needed_frames <= av->video_buf_cap_frames)
		return true;

	size_t new_cap = (av->video_buf_cap_frames > 0) ? av->video_buf_cap_frames : 4;
	while (new_cap < needed_frames)
		new_cap *= 2;

	uint8_t *new_ptr = realloc(settings->video_frames, new_cap * (size_t)av->video_frame_dst_size);
	if (new_ptr == NULL)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Out of memory growing video frame buffer");
		return false;
	}
	settings->video_frames = new_ptr;
	av->video_buf_cap_frames = new_cap;
	return true;
}

bool open_av_data(const char *filename, settings_t *settings, bool use_audio, bool use_video, bool audio_required, bool video_required)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	memset(av, 0, sizeof(av_decoder_state_t));
	av->video_next_pts = 0.0;
	av->audio_stream_index = -1;
	av->video_stream_index = -1;

	if (settings->quiet)
		av_log_set_level(AV_LOG_QUIET);

	av->format = avformat_alloc_context();
	if (av->format == NULL)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Failed allocating AVFormatContext");
		return false;
	}

	if (avformat_open_input(&(av->format), filename, NULL, NULL) < 0)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Could not open input file: %s", filename);
		return false;
	}
	if (avformat_find_stream_info(av->format, NULL) < 0)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Could not find stream info in file: %s", filename);
		return false;
	}

	if (use_audio)
	{
		for (unsigned int i = 0; i < av->format->nb_streams; i++)
		{
			if (av->format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO)
			{
				if (av->audio_stream_index >= 0)
				{
					psxavenc_log(settings, PSXAVENC_LOG_WARN, "Multiple audio tracks found, using first track");
					break;
				}
				av->audio_stream_index = (int)i;
			}
		}
		if (audio_required && av->audio_stream_index == -1)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Input file has no audio stream");
			return false;
		}
	}

	if (use_video)
	{
		for (unsigned int i = 0; i < av->format->nb_streams; i++)
		{
			if (av->format->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
			{
				if (av->video_stream_index >= 0)
				{
					psxavenc_log(settings, PSXAVENC_LOG_WARN, "Multiple video tracks found, using first track");
					break;
				}
				av->video_stream_index = (int)i;
			}
		}
		if (video_required && av->video_stream_index == -1)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Input file has no video stream");
			return false;
		}
	}

	av->audio_stream = (av->audio_stream_index != -1 ? av->format->streams[av->audio_stream_index] : NULL);
	av->video_stream = (av->video_stream_index != -1 ? av->format->streams[av->video_stream_index] : NULL);

	if (av->audio_stream != NULL)
	{
		const AVCodec *codec = avcodec_find_decoder(av->audio_stream->codecpar->codec_id);
		if (!codec)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Audio decoder not found");
			return false;
		}
		av->audio_codec_context = avcodec_alloc_context3(codec);
		if (av->audio_codec_context == NULL)
			return false;
		if (avcodec_parameters_to_context(av->audio_codec_context, av->audio_stream->codecpar) < 0)
			return false;
		if (avcodec_open2(av->audio_codec_context, codec, NULL) < 0)
			return false;

		AVChannelLayout layout;
		memset(&layout, 0, sizeof(layout));
		layout.nb_channels = settings->channels;
		if (settings->channels == 1)
		{
			layout.order = AV_CHANNEL_ORDER_NATIVE;
			layout.u.mask = AV_CH_LAYOUT_MONO;
		}
		else if (settings->channels == 2)
		{
			layout.order = AV_CHANNEL_ORDER_NATIVE;
			layout.u.mask = AV_CH_LAYOUT_STEREO;
		}
		else
		{
			layout.order = AV_CHANNEL_ORDER_UNSPEC;
		}
		if (!settings->quiet && settings->channels > av->audio_codec_context->ch_layout.nb_channels)
			psxavenc_log(settings, PSXAVENC_LOG_WARN, "Warning: input file has less than %d channels", settings->channels);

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
		) < 0)
			return false;

		if (settings->swresample_options)
		{
			if (av_opt_set_from_string(av->resampler, settings->swresample_options, NULL, "=", ":,") < 0)
				return false;
		}

		if (swr_init(av->resampler) < 0)
			return false;
	}

	if (av->video_stream != NULL)
	{
		const AVCodec *codec = avcodec_find_decoder(av->video_stream->codecpar->codec_id);
		if (!codec)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Video decoder not found");
			return false;
		}
		av->video_codec_context = avcodec_alloc_context3(codec);
		if (av->video_codec_context == NULL)
			return false;
		if (avcodec_parameters_to_context(av->video_codec_context, av->video_stream->codecpar) < 0)
			return false;

		av->video_codec_context->thread_count = compute_decoder_threads(settings->max_threads);
		av->video_codec_context->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;

		if (avcodec_open2(av->video_codec_context, codec, NULL) < 0)
			return false;
		if (av->video_codec_context->width <= 0 || av->video_codec_context->height <= 0)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Invalid video stream dimensions");
			return false;
		}

		if (!settings->quiet && (
			settings->video_width > av->video_codec_context->width ||
			settings->video_height > av->video_codec_context->height
		))
		{
			psxavenc_log(settings, PSXAVENC_LOG_WARN, "Warning: input file resolution lower than %dx%d",
				settings->video_width, settings->video_height);
		}
		if (!settings->ignore_aspect_ratio)
		{
			double src_ratio = (double)av->video_codec_context->width / (double)av->video_codec_context->height;
			double dst_ratio = (double)settings->video_width / (double)settings->video_height;
			if (src_ratio < dst_ratio)
				settings->video_width = ((int)round((double)settings->video_height * src_ratio) + 15) & ~15;
			else
				settings->video_height = ((int)round((double)settings->video_width / src_ratio) + 15) & ~15;
		}
		else
		{
			settings->video_width = (settings->video_width + 15) & ~15;
			settings->video_height = (settings->video_height + 15) & ~15;
		}
		if (settings->video_width < 16) settings->video_width = 16;
		if (settings->video_height < 16) settings->video_height = 16;

		int sws_algo = (
			((double)av->video_codec_context->width / (double)settings->video_width >= 1.5) ||
			((double)av->video_codec_context->height / (double)settings->video_height >= 1.5)
		) ? SWS_LANCZOS : SWS_BICUBIC;
		sws_algo |= SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT | SWS_FULL_CHR_H_INP;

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
			settings->video_width,
			settings->video_height,
			AV_PIX_FMT_YUVJ420P,
			sws_algo,
			NULL,
			NULL,
			NULL
		);
		if (av->scaler == NULL)
			return false;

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

		if (settings->swscale_options)
		{
			if (av_opt_set_from_string(av->scaler, settings->swscale_options, NULL, "=", ":,") < 0)
				return false;
		}

		av->video_frame_dst_size = (3 * settings->video_width * settings->video_height) / 2;
		av->last_scaled_frame = malloc((size_t)av->video_frame_dst_size);
		if (av->last_scaled_frame == NULL)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Out of memory allocating video hold buffer");
			return false;
		}
		av->has_last_scaled_frame = false;
	}

	// Probe duration & estimated output frame count
	int64_t duration_us = -1;
	if (av->format->duration != AV_NOPTS_VALUE && av->format->duration > 0)
		duration_us = av_rescale_q(av->format->duration, AV_TIME_BASE_Q, (AVRational){1, 1000000});
	else if (av->video_stream != NULL && av->video_stream->duration != AV_NOPTS_VALUE && av->video_stream->duration > 0)
		duration_us = av_rescale_q(av->video_stream->duration, av->video_stream->time_base, (AVRational){1, 1000000});
	else if (av->audio_stream != NULL && av->audio_stream->duration != AV_NOPTS_VALUE && av->audio_stream->duration > 0)
		duration_us = av_rescale_q(av->audio_stream->duration, av->audio_stream->time_base, (AVRational){1, 1000000});

	settings->total_duration_us = duration_us;
	if (duration_us > 0 && av->video_stream != NULL && settings->video_fps_den > 0)
	{
		double secs = (double)duration_us / 1000000.0;
		double target_fps = (double)settings->video_fps_num / (double)settings->video_fps_den;
		settings->total_frames = (int64_t)llround(secs * target_fps);
	}
	else if (av->video_stream != NULL && av->video_stream->nb_frames > 0)
	{
		settings->total_frames = av->video_stream->nb_frames;
	}

	av->frame = av_frame_alloc();
	if (av->frame == NULL)
		return false;

	settings->audio_samples = NULL;
	settings->audio_sample_count = 0;
	settings->video_frames = NULL;
	settings->video_frame_count = 0;
	settings->end_of_input = false;

	return true;
}

static void drain_audio_frames(settings_t *settings)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);

	for (;;)
	{
		int ret = avcodec_receive_frame(av->audio_codec_context, av->frame);
		if (ret == AVERROR(EAGAIN))
			break;
		if (ret == AVERROR_EOF)
		{
			av->audio_eof = true;
			break;
		}
		if (ret < 0)
			break;

		int frame_sample_count = swr_get_out_samples(av->resampler, av->frame->nb_samples);
		if (frame_sample_count > 0)
		{
			size_t buf_sz = sizeof(int16_t) * (size_t)av->sample_count_mul * (size_t)frame_sample_count;
			if (buf_sz > av->audio_resample_buf_cap)
			{
				uint8_t *nb = realloc(av->audio_resample_buf, buf_sz);
				if (nb == NULL)
				{
					av_frame_unref(av->frame);
					psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Out of memory in audio resample buffer");
					return;
				}
				av->audio_resample_buf = nb;
				av->audio_resample_buf_cap = buf_sz;
			}

			int converted = swr_convert(
				av->resampler,
				&(av->audio_resample_buf),
				frame_sample_count,
				(const uint8_t **)av->frame->data,
				av->frame->nb_samples
			);
			if (converted > 0)
			{
				size_t needed = (size_t)settings->audio_sample_count + (size_t)(converted + 4032) * (size_t)av->sample_count_mul;
				if (!ensure_audio_capacity(settings, needed))
				{
					av_frame_unref(av->frame);
					return;
				}
				memcpy(
					&(settings->audio_samples[settings->audio_sample_count]),
					av->audio_resample_buf,
					sizeof(int16_t) * (size_t)converted * (size_t)av->sample_count_mul
				);
				settings->audio_sample_count += converted * av->sample_count_mul;
			}
		}

		av_frame_unref(av->frame);
	}
}

static void poll_av_packet_audio(settings_t *settings, AVPacket *packet)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	if (av->audio_codec_context == NULL)
		return;

	int ret = avcodec_send_packet(av->audio_codec_context, packet);
	if (ret < 0 && ret != AVERROR_EOF)
		return;

	drain_audio_frames(settings);
}

static bool ensure_video_scaler(settings_t *settings, const AVFrame *frame)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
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
	)
		return true;

	int sws_algo = (
		((double)frame->width / (double)settings->video_width >= 1.5) ||
		((double)frame->height / (double)settings->video_height >= 1.5)
	) ? SWS_LANCZOS : SWS_BICUBIC;
	sws_algo |= SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT | SWS_FULL_CHR_H_INP;

	struct SwsContext *next_scaler = sws_getCachedContext(
		av->scaler,
		frame->width,
		frame->height,
		(enum AVPixelFormat)src_fmt,
		settings->video_width,
		settings->video_height,
		AV_PIX_FMT_YUVJ420P,
		sws_algo,
		NULL,
		NULL,
		NULL
	);
	if (next_scaler == NULL)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_INPUT, "Failed updating libswscale context");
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
	if (settings->swscale_options != NULL)
		av_opt_set_from_string(av->scaler, settings->swscale_options, NULL, "=", ":,");
	return true;
}

static void drain_video_frames(settings_t *settings)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	double pts_step = (double)settings->video_fps_den / (double)settings->video_fps_num;
	double eps = pts_step * 0.005;
	int y_plane_size = settings->video_width * settings->video_height;
	int c_plane_size = (settings->video_width / 2) * (settings->video_height / 2);
	int dst_strides[3] = {
		settings->video_width,
		settings->video_width / 2,
		settings->video_width / 2
	};

	for (;;)
	{
		int ret = avcodec_receive_frame(av->video_codec_context, av->frame);
		if (ret == AVERROR(EAGAIN))
			break;
		if (ret == AVERROR_EOF)
		{
			av->video_eof = true;
			break;
		}
		if (ret < 0)
			break;

		if (!av->frame->width || !av->frame->height || !av->frame->data[0])
		{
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

		if (!av->video_started)
		{
			av->video_started = true;
			av->video_next_pts = pts;
		}
		else if (pts + eps < av->video_next_pts)
		{
			av_frame_unref(av->frame);
			continue;
		}

		if (!ensure_video_scaler(settings, av->frame))
		{
			av_frame_unref(av->frame);
			return;
		}

		int dupe_frames = 0;
		if (av->has_last_scaled_frame && pts > av->video_next_pts + pts_step - eps)
		{
			dupe_frames = (int)floor((pts - av->video_next_pts + eps) / pts_step);
			if (dupe_frames < 0) dupe_frames = 0;
			if (dupe_frames > 300)
			{
				dupe_frames = 0;
				av->video_next_pts = pts;
			}
		}

		size_t needed_frames = (size_t)settings->video_frame_count + (size_t)dupe_frames + 1;
		if (!ensure_video_capacity(settings, needed_frames))
		{
			av_frame_unref(av->frame);
			return;
		}

		for (; dupe_frames > 0 && av->has_last_scaled_frame; dupe_frames--)
		{
			memcpy(
				settings->video_frames + (size_t)av->video_frame_dst_size * (size_t)settings->video_frame_count,
				av->last_scaled_frame,
				(size_t)av->video_frame_dst_size
			);
			settings->video_frame_count += 1;
			av->video_next_pts += pts_step;
		}

		uint8_t *dst_frame = settings->video_frames + (size_t)av->video_frame_dst_size * (size_t)settings->video_frame_count;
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

		if (av->last_scaled_frame != NULL)
		{
			memcpy(av->last_scaled_frame, dst_frame, (size_t)av->video_frame_dst_size);
			av->has_last_scaled_frame = true;
		}

		settings->video_frame_count += 1;
		av->video_next_pts += pts_step;
		av_frame_unref(av->frame);
	}
}

static void poll_av_packet_video(settings_t *settings, AVPacket *packet)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);
	if (av->video_codec_context == NULL)
		return;

	int ret = avcodec_send_packet(av->video_codec_context, packet);
	if (ret < 0 && ret != AVERROR_EOF)
		return;

	drain_video_frames(settings);
}

bool poll_av_data(settings_t *settings)
{
	if (settings->end_of_input || psxavenc_is_cancelled(settings))
		return false;

	av_decoder_state_t *av = &(settings->decoder_state_av);
	AVPacket packet;
	memset(&packet, 0, sizeof(packet));

	if (av_read_frame(av->format, &packet) >= 0)
	{
		if (packet.stream_index == av->audio_stream_index)
			poll_av_packet_audio(settings, &packet);
		else if (packet.stream_index == av->video_stream_index)
			poll_av_packet_video(settings, &packet);

		av_packet_unref(&packet);
		return (settings->error_code == PSXAVENC_OK);
	}
	else
	{
		// Flush decoders & resampler cleanly at EOF
		if (av->audio_codec_context != NULL && !av->audio_flushed)
		{
			av->audio_flushed = true;
			avcodec_send_packet(av->audio_codec_context, NULL);
			drain_audio_frames(settings);

			if (av->resampler != NULL)
			{
				int rem = swr_get_out_samples(av->resampler, 0);
				if (rem > 0)
				{
					size_t buf_sz = sizeof(int16_t) * (size_t)av->sample_count_mul * (size_t)rem;
					if (buf_sz > av->audio_resample_buf_cap)
					{
						uint8_t *nb = realloc(av->audio_resample_buf, buf_sz);
						if (nb != NULL)
						{
							av->audio_resample_buf = nb;
							av->audio_resample_buf_cap = buf_sz;
						}
					}
					if (av->audio_resample_buf != NULL && av->audio_resample_buf_cap >= buf_sz)
					{
						int flushed = swr_convert(av->resampler, &(av->audio_resample_buf), rem, NULL, 0);
						if (flushed > 0 && ensure_audio_capacity(settings, (size_t)settings->audio_sample_count + (size_t)(flushed + 4032) * (size_t)av->sample_count_mul))
						{
							memcpy(&(settings->audio_samples[settings->audio_sample_count]), av->audio_resample_buf, sizeof(int16_t) * (size_t)flushed * (size_t)av->sample_count_mul);
							settings->audio_sample_count += flushed * av->sample_count_mul;
						}
					}
				}
			}
		}

		if (av->video_codec_context != NULL && !av->video_flushed)
		{
			av->video_flushed = true;
			avcodec_send_packet(av->video_codec_context, NULL);
			drain_video_frames(settings);
		}

		if (av->audio_stream != NULL && av->sample_count_mul > 0)
		{
			size_t padded_needed = (size_t)settings->audio_sample_count + (size_t)4032 * (size_t)av->sample_count_mul;
			if (ensure_audio_capacity(settings, padded_needed) && settings->audio_samples != NULL)
			{
				memset(
					settings->audio_samples + settings->audio_sample_count,
					0,
					(size_t)4032 * (size_t)av->sample_count_mul * sizeof(int16_t)
				);
			}
		}

		settings->end_of_input = true;
		return false;
	}
}

bool ensure_av_data(settings_t *settings, int needed_audio_samples, int needed_video_frames)
{
	while (
		(needed_audio_samples > 0 && settings->audio_sample_count < needed_audio_samples) ||
		(needed_video_frames > 0 && settings->video_frame_count < needed_video_frames)
	)
	{
		if (psxavenc_is_cancelled(settings))
			return false;

		if (!poll_av_data(settings))
		{
			if (settings->error_code != PSXAVENC_OK)
				return false;
			return (settings->audio_sample_count > 0 || !needed_audio_samples)
				&& (settings->video_frame_count > 0 || !needed_video_frames);
		}
	}
	return true;
}

void retire_av_data(settings_t *settings, int retired_audio_samples, int retired_video_frames)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);

	if (retired_audio_samples > settings->audio_sample_count)
		retired_audio_samples = settings->audio_sample_count;
	if (retired_video_frames > settings->video_frame_count)
		retired_video_frames = settings->video_frame_count;

	if (retired_audio_samples > 0 && settings->audio_samples != NULL)
	{
		if (settings->audio_sample_count > retired_audio_samples)
		{
			memmove(
				settings->audio_samples,
				settings->audio_samples + retired_audio_samples,
				(size_t)(settings->audio_sample_count - retired_audio_samples) * sizeof(int16_t)
			);
		}
		settings->audio_sample_count -= retired_audio_samples;
	}

	int frame_size = av->video_frame_dst_size;
	if (retired_video_frames > 0 && settings->video_frames != NULL)
	{
		if (settings->video_frame_count > retired_video_frames)
		{
			memmove(
				settings->video_frames,
				settings->video_frames + (size_t)retired_video_frames * (size_t)frame_size,
				(size_t)(settings->video_frame_count - retired_video_frames) * (size_t)frame_size
			);
		}
		settings->video_frame_count -= retired_video_frames;
	}
}

void close_av_data(settings_t *settings)
{
	av_decoder_state_t *av = &(settings->decoder_state_av);

	if (av->frame != NULL)
		av_frame_free(&(av->frame));
	if (av->resampler != NULL)
		swr_free(&(av->resampler));
	if (av->scaler != NULL)
	{
		sws_freeContext(av->scaler);
		av->scaler = NULL;
	}
	if (av->audio_codec_context != NULL)
		avcodec_free_context(&(av->audio_codec_context));
	if (av->video_codec_context != NULL)
		avcodec_free_context(&(av->video_codec_context));
	if (av->format != NULL)
		avformat_close_input(&(av->format));

	if (av->audio_resample_buf != NULL)
	{
		free(av->audio_resample_buf);
		av->audio_resample_buf = NULL;
		av->audio_resample_buf_cap = 0;
	}
	if (settings->audio_samples != NULL)
	{
		free(settings->audio_samples);
		settings->audio_samples = NULL;
		av->audio_buf_cap = 0;
	}
	if (settings->video_frames != NULL)
	{
		free(settings->video_frames);
		settings->video_frames = NULL;
		av->video_buf_cap_frames = 0;
	}
	if (av->last_scaled_frame != NULL)
	{
		free(av->last_scaled_frame);
		av->last_scaled_frame = NULL;
		av->has_last_scaled_frame = false;
	}
}
