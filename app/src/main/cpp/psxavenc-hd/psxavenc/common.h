/*
psxavenc-hd: High-Definition MDEC video + SPU/XA-ADPCM audio encoder frontend
Android NDK re-entrant library port preserving ggieggie/psxavenc-hd.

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

#ifndef __PSXAVENC_HD_COMMON_H__
#define __PSXAVENC_HD_COMMON_H__

#include <assert.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <time.h>
#include <unistd.h>

#include <libavutil/opt.h>
#include <libavutil/log.h>
#include <libavutil/mathematics.h>
#include <libavcodec/avcodec.h>
#include <libavcodec/avdct.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
#include <libpsxav.h>
#include <pthread.h>

#define NUM_FORMATS   9
#define FORMAT_XA     0
#define FORMAT_XACD   1
#define FORMAT_SPU    2
#define FORMAT_SPUI   3
#define FORMAT_VAG    4
#define FORMAT_VAGI   5
#define FORMAT_STR2   6
#define FORMAT_STR2CD 7
#define FORMAT_SBS2   8

// Format aliases for seamless compatibility with standard CLI format names
#define FORMAT_STR    9
#define FORMAT_STRCD  10
#define FORMAT_STRV   11
#define FORMAT_SBS    12
#define TOTAL_HD_FORMAT_NAMES 13

// Video STR quality presets (High q1, Medium q2, Compact q3, Auto Smart VBR q1-q4)
#define PSX_VIDEO_QUALITY_HIGH   0
#define PSX_VIDEO_QUALITY_MEDIUM 1
#define PSX_VIDEO_QUALITY_LOW    2
#define PSX_VIDEO_QUALITY_AUTO   3

// Video tune modes
#define PSX_VIDEO_TUNE_BALANCED  0
#define PSX_VIDEO_TUNE_CRISP     1
#define PSX_VIDEO_TUNE_COMPACT   2

// Android library return codes
#define PSXAVENC_OK            0
#define PSXAVENC_ERR_ARGS     -1
#define PSXAVENC_ERR_INPUT    -2
#define PSXAVENC_ERR_OUTPUT   -3
#define PSXAVENC_ERR_ENCODE   -4
#define PSXAVENC_ERR_ALLOC    -5
#define PSXAVENC_ERR_CANCELLED -6

// Log levels
#define PSXAVENC_LOG_DEBUG 0
#define PSXAVENC_LOG_INFO  1
#define PSXAVENC_LOG_WARN  2
#define PSXAVENC_LOG_ERROR 3

typedef void (*psxavenc_log_callback_t)(int level, const char *message, void *user_data);

typedef void (*psxavenc_progress_callback_t)(
	int64_t current_frame,
	int64_t total_frames,
	int64_t current_pts_us,
	int64_t total_duration_us,
	int64_t bytes_written,
	float percentage,
	double avg_quant_scale,
	double encoding_speed,
	void *user_data
);

typedef struct {
	const char *input_path;
	const char *output_path;
	const char *format_name;
	bool quiet;

	int file_number;
	int channel_number;
	int cd_speed;
	int channels;
	int frequency;
	int bits_per_sample;
	int interleave;
	int alignment;
	bool loop;

	int video_width;
	int video_height;
	int video_fps_num;
	int video_fps_den;
	bool ignore_aspect_ratio;
	int video_quality;

	int video_codec;       // 0=v2, 1=v3, 2=v3dc
	int str_video_id;      // Default 0x8001
	bool trailing_audio;
	int loop_point_ms;
	bool disable_loop;
	bool no_leading_dummy;
	int video_tune;        // 0=Balanced, 1=Crisp, 2=Compact
	int max_threads;       // 0=Auto (up to 4 workers), 1=Single-threaded eco

	const char *swresample_options;
	const char *swscale_options;
} psxavenc_android_config_t;

typedef struct {
	int frame_index;
	int frame_data_offset;
	int frame_max_size;
	int frame_block_base_overflow;
	int frame_block_overflow_num;
	int frame_block_overflow_den;
	int block_type;
	int16_t last_dc_values[3];
	uint16_t bits_value;
	int bits_left;
	uint8_t *frame_output;
	int bytes_used;
	int blocks_used;
	int uncomp_hwords_used;
	int quant_scale;
	int quant_scale_sum;
	int auto_prev_target_q;
	AVDCT *dct_context;
	void *worker_pool;
	uint32_t *ac_huffman_map;
	uint32_t *dc_huffman_map;
	int16_t *coeff_clamp_map;
	int16_t *dct_block_lists[6];
} vid_encoder_state_t;

typedef struct {
	int video_frame_dst_size;
	int audio_stream_index;
	int video_stream_index;
	AVFormatContext* format;
	AVStream* audio_stream;
	AVStream* video_stream;
	AVCodecContext* audio_codec_context;
	AVCodecContext* video_codec_context;
	struct SwrContext* resampler;
	struct SwsContext* scaler;
	AVFrame* frame;

	size_t audio_buf_cap;
	size_t video_buf_cap_frames;
	uint8_t *audio_resample_buf;
	size_t audio_resample_buf_cap;
	bool audio_eof;
	bool video_eof;
	bool audio_flushed;
	bool video_flushed;

	int sample_count_mul;
	double video_next_pts;
	bool video_started;
	uint8_t *last_scaled_frame;
	bool has_last_scaled_frame;
	int scaler_src_w;
	int scaler_src_h;
	int scaler_src_fmt;
	int scaler_src_cs;
	int scaler_src_range;
} av_decoder_state_t;

typedef struct settings_s {
	bool quiet;
	bool show_progress;

	int format; // FORMAT_*
	int channels;
	int cd_speed; // 1 or 2
	int frequency; // 18900 or 37800 Hz
	int bits_per_sample; // 4 or 8
	int file_number; // 00-FF
	int channel_number; // 00-1F
	int interleave;
	int alignment;
	bool loop;

	int video_width;
	int video_height;
	int video_fps_num; // FPS numerator
	int video_fps_den; // FPS denominator
	bool ignore_aspect_ratio;
	int video_quality;
	int video_codec;
	int str_video_id;
	bool trailing_audio;
	int video_tune;
	int max_threads;

	char *swresample_options;
	char *swscale_options;

	int16_t *audio_samples;
	int audio_sample_count;
	uint8_t *video_frames;
	int video_frame_count;

	av_decoder_state_t decoder_state_av;
	vid_encoder_state_t state_vid;
	bool end_of_input;

	time_t start_time;
	time_t last_progress_update;

	// Android re-entrant & callback fields
	_Atomic(bool) *cancel_flag;
	psxavenc_log_callback_t log_cb;
	psxavenc_progress_callback_t progress_cb;
	void *callback_user_data;
	int error_code;
	char error_message[512];
	int64_t start_time_ms;
	int64_t last_progress_report_ms;
	int64_t total_frames;
	int64_t total_duration_us;
	int64_t bytes_written;
} settings_t;

// cdrom.c
void init_sector_buffer_video(uint8_t *buffer, settings_t *settings);
void calculate_edc_data(uint8_t *buffer);

// decoding.c
bool open_av_data(const char *filename, settings_t *settings, bool use_audio, bool use_video, bool audio_required, bool video_required);
bool poll_av_data(settings_t *settings);
bool ensure_av_data(settings_t *settings, int needed_audio_samples, int needed_video_frames);
void retire_av_data(settings_t *settings, int retired_audio_samples, int retired_video_frames);
void close_av_data(settings_t *settings);

// filefmt.c
bool encode_file_spu(settings_t *settings, FILE *output);
bool encode_file_spu_interleaved(settings_t *settings, FILE *output);
bool encode_file_xa(settings_t *settings, FILE *output);
bool encode_file_str(settings_t *settings, FILE *output);
bool encode_file_sbs(settings_t *settings, FILE *output);

// mdec.c
bool encode_frame_bs(uint8_t *video_frame, settings_t *settings);
void encode_sector_str(uint8_t *video_frames, uint8_t *output, settings_t *settings);
void destroy_vid_encoder_state(settings_t *settings);

// psxavenc.c Android NDK support
int64_t psxavenc_monotonic_ms(void);
bool psxavenc_is_cancelled(const settings_t *settings);
void psxavenc_log(settings_t *settings, int level, const char *fmt, ...);
void psxavenc_set_error(settings_t *settings, int code, const char *fmt, ...);
void psxavenc_report_progress(
	settings_t *settings,
	int64_t current_frame,
	int64_t current_pts_us,
	double avg_quant_scale,
	double encoding_speed,
	bool force
);

int psxavenc_android_run(
	const psxavenc_android_config_t *config,
	_Atomic(bool) *cancel_flag,
	psxavenc_log_callback_t log_cb,
	psxavenc_progress_callback_t progress_cb,
	void *callback_user_data,
	char *err_buf,
	size_t err_buf_size
);

#endif /* __PSXAVENC_HD_COMMON_H__ */
