/*
psxavenc: MDEC video + SPU/XA-ADPCM audio encoder frontend
Android NDK library interface for standard WonderfulToolchain psxavenc engine.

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

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <libavutil/avutil.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>

#ifdef __cplusplus
extern "C" {
#endif

// Video STR quality presets (High q1, Medium q2, Compact q3, Auto Smart VBR q1-q4)
#define PSX_VIDEO_QUALITY_HIGH   0
#define PSX_VIDEO_QUALITY_MEDIUM 1
#define PSX_VIDEO_QUALITY_LOW    2
#define PSX_VIDEO_QUALITY_AUTO   3

// Video tune modes for noise/bandwidth vs file-size trade-off
#define PSX_VIDEO_TUNE_BALANCED  0
#define PSX_VIDEO_TUNE_CRISP     1
#define PSX_VIDEO_TUNE_COMPACT   2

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

	int video_codec;       // 0=v2, 1=v3, 2=v3dc
	int str_video_id;      // Default 0x8001
	bool trailing_audio;   // -X: place audio sectors after video sectors
	int loop_point_ms;     // -1 = auto-detect unless disable_loop; >= 0 = explicit ms
	bool disable_loop;     // -n / -L override auto-detection
	bool no_leading_dummy; // -D: skip 16-byte silent block at SPU start
	int video_tune;        // 0=Balanced, 1=Crisp, 2=Compact
	int max_threads;       // 0=Auto (up to 4 workers), 1=Single-threaded eco

	const char *swresample_options;
	const char *swscale_options;
} psxavenc_android_config_t;

typedef struct {
	atomic_bool *cancel_flag;
	psxavenc_log_callback_t log_cb;
	psxavenc_progress_callback_t progress_cb;
	void *callback_user_data;

	int error_code;
	char error_message[512];

	bool quiet;
	int video_quality;

	int64_t total_duration_us;
	int64_t total_frames;
	int64_t bytes_written;
	double last_avg_quant_scale;
	int64_t start_time_ms;
	int64_t last_progress_report_ms;
} psxavenc_runtime_t;

int64_t psxavenc_monotonic_ms(void);
bool psxavenc_is_cancelled(const psxavenc_runtime_t *runtime);
void psxavenc_log(psxavenc_runtime_t *runtime, int level, const char *fmt, ...);
void psxavenc_set_error(psxavenc_runtime_t *runtime, int code, const char *fmt, ...);
void psxavenc_report_progress(
	psxavenc_runtime_t *runtime,
	int64_t current_frame,
	int64_t current_pts_us,
	double avg_quant_scale,
	double encoding_speed,
	bool force
);

int psxavenc_android_run(
	const psxavenc_android_config_t *config,
	atomic_bool *cancel_flag,
	psxavenc_log_callback_t log_cb,
	psxavenc_progress_callback_t progress_cb,
	void *user_data,
	char *err_buf,
	size_t err_buf_size
);

#ifdef __cplusplus
}
#endif

#endif /* __PSXAVENC_COMMON_H__ */
