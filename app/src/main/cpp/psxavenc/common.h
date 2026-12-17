/*
psxavenc: MDEC video + SPU/XA-ADPCM audio encoder frontend
Android NDK library port preserving ggieggie/psxavenc-hd behavior + WonderfulToolchain/psxavenc updates.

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

#ifndef __PSXAVENC_COMMON_H__
#define __PSXAVENC_COMMON_H__

#include <assert.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <unistd.h>

#include <libavutil/opt.h>
#include <libavutil/log.h>
#include <libavutil/mathematics.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
#include <libpsxav.h>

#define NUM_FORMATS   13
#define FORMAT_XA     0
#define FORMAT_XACD   1
#define FORMAT_SPU    2
#define FORMAT_SPUI   3
#define FORMAT_VAG    4
#define FORMAT_VAGI   5
#define FORMAT_STR2   6
#define FORMAT_STR2CD 7
#define FORMAT_SBS2   8
#define FORMAT_STR    9
#define FORMAT_STRCD  10
#define FORMAT_STRV   11
#define FORMAT_SBS    12

// BS video codecs
#define NUM_BS_CODECS 3
#define BS_CODEC_V2   0
#define BS_CODEC_V3   1
#define BS_CODEC_V3DC 2

// Video STR quality presets (High q1, Medium q4, Low q8, Auto buffered q1-q8)
#define PSX_VIDEO_QUALITY_HIGH   0
#define PSX_VIDEO_QUALITY_MEDIUM 1
#define PSX_VIDEO_QUALITY_LOW    2
#define PSX_VIDEO_QUALITY_AUTO   3

// Android library return codes (replaces process-killing exit() calls)
#define PSXAVENC_OK            0
#define PSXAVENC_ERR_ARGS     -1
#define PSXAVENC_ERR_INPUT    -2
#define PSXAVENC_ERR_OUTPUT   -3
#define PSXAVENC_ERR_ENCODE   -4
#define PSXAVENC_ERR_ALLOC    -5
#define PSXAVENC_ERR_CANCELLED -6

// Log levels mapped to Android Logcat priorities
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

	int video_codec;      // BS_CODEC_*
	int str_video_id;     // Default 0x8001
	bool trailing_audio;  // -X: place audio sectors after video sectors
	int loop_point_ms;    // -1 = auto-detect unless disable_loop; >= 0 = explicit ms
	bool disable_loop;    // -n / -L override auto-detection
	bool no_leading_dummy;// -D: skip 16-byte silent block at SPU start

	const char *swresample_options;
	const char *swscale_options;
} psxavenc_android_config_t;

typedef struct mdec_thread_pool_s mdec_thread_pool_t;

typedef struct {
	int frame_index;
	int frame_data_offset;
	int frame_max_size;
	int frame_soft_max_size;
	int frame_block_base_overflow;
	int frame_block_overflow_num;
	int frame_block_overflow_den;
	bool fixed_frame_budget;
	int sector_bank;
	int max_sector_bank;
	int max_sector_borrow;
	bool frame_has_audio_sync;
	int auto_prev_target_q;
	uint16_t bits_value;
	int bits_left;
	uint8_t *frame_output;
	int bytes_used;
	int blocks_used;
	int uncomp_hwords_used;
	int quant_scale;
	int quant_scale_sum;
	int min_quant_scale;
	int prev_quant_scale;
	int block_type;
	int last_dc_values[3];
	float *dct_block_lists[6];
	mdec_thread_pool_t *thread_pool;
} vid_encoder_state_t;

typedef struct video_pkt_node_s {
	AVPacket *pkt;
	struct video_pkt_node_s *next;
} video_pkt_node_t;

typedef struct {
	int video_frame_dst_size;
	int audio_stream_index;
	int video_stream_index;
	AVFormatContext *format;
	AVStream *audio_stream;
	AVStream *video_stream;
	AVCodecContext *audio_codec_context;
	AVCodecContext *video_codec_context;
	struct SwrContext *resampler;
	struct SwsContext *scaler;
	AVFrame *frame;

	int sample_count_mul;

	double video_next_pts;
	bool video_pts_initialized;

	// Amortized O(1) ring-like buffer tracking (eliminates O(N^2) realloc & memmove)
	int16_t *audio_buf_base;
	size_t audio_buf_cap;
	size_t audio_read_offset;

	uint8_t *video_buf_base;
	size_t video_buf_cap_frames;
	size_t video_read_offset_frames;

	// Compressed video packet FIFO to cap uncompressed YUV buffer RAM when audio/video skew occurs
	video_pkt_node_t *video_pkt_head;
	video_pkt_node_t *video_pkt_tail;
	bool demux_eof;
	bool audio_flushed;
	bool video_flushed;

	// Reusable scratch buffer for libswresample (zero per-packet malloc/free)
	uint8_t *audio_resample_buf;
	size_t audio_resample_buf_cap;
} av_decoder_state_t;

typedef struct {
	bool quiet;
	bool show_progress;

	const char *output_path;
	int format; // FORMAT_*
	int channels;
	int cd_speed; // 1 or 2
	int frequency; // 18900 or 37800 Hz for XA/STR, arbitrary for SPU/VAG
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
	int video_quality; // PSX_VIDEO_QUALITY_HIGH (0), MEDIUM (1), LOW (2), or AUTO (3)

	int video_codec;      // BS_CODEC_*
	int str_video_id;     // 0x0000 - 0xFFFF
	bool trailing_audio;  // -X
	int loop_point_ms;    // -1 or >= 0
	bool disable_loop;    // -n / -L
	bool no_leading_dummy;// -D

	const char *swresample_options;
	const char *swscale_options;

	int16_t *audio_samples;
	int audio_sample_count;
	uint8_t *video_frames;
	int video_frame_count;

	av_decoder_state_t decoder_state_av;
	vid_encoder_state_t state_vid;
	bool end_of_input;

	time_t start_time;
	time_t last_progress_update;

	// Android NDK re-entrant library state, cancellation, and real progress tracking
	atomic_bool *cancel_flag;
	psxavenc_log_callback_t log_cb;
	psxavenc_progress_callback_t progress_cb;
	void *callback_user_data;

	int error_code;
	char error_message[512];

	int64_t total_duration_us; // -1 if container reports unknown duration
	int64_t total_frames;      // 0 if unknown
	int64_t bytes_written;
	int64_t start_time_ms;
	int64_t last_progress_report_ms;
} settings_t;

// Logging, error handling, cancellation, and real progress reporting (psxavenc.c)
void psxavenc_log(settings_t *settings, int level, const char *fmt, ...);
void psxavenc_set_error(settings_t *settings, int code, const char *fmt, ...);
bool psxavenc_is_cancelled(const settings_t *settings);
int64_t psxavenc_monotonic_ms(void);
void psxavenc_report_progress(
	settings_t *settings,
	int64_t current_frame,
	int64_t current_pts_us,
	double avg_quant_scale,
	double encoding_speed,
	bool force
);

// Re-entrant Android library entry point (psxavenc.c)
int psxavenc_android_run(
	const psxavenc_android_config_t *config,
	atomic_bool *cancel_flag,
	psxavenc_log_callback_t log_cb,
	psxavenc_progress_callback_t progress_cb,
	void *user_data,
	char *err_buf,
	size_t err_buf_size
);

// cdrom.c
void init_sector_buffer_video(uint8_t *buffer, settings_t *settings, int lba);
void calculate_edc_data(uint8_t *buffer);

// decoding.c
bool open_av_data(const char *filename, settings_t *settings, bool use_audio, bool use_video, bool audio_required, bool video_required);
int get_av_loop_point(settings_t *settings);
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
bool encode_sector_str(uint8_t *video_frames, uint8_t *output, settings_t *settings);
void mdec_destroy_thread_pool(vid_encoder_state_t *state);

#endif /* __PSXAVENC_COMMON_H__ */
