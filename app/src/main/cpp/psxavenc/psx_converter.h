#ifndef PSXAVENC_CONVERTER_H
#define PSXAVENC_CONVERTER_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdatomic.h>

#if !defined(__PSXAVENC_COMMON_H__) && !defined(__PSXAVENC_HD_COMMON_H__)
#include "common.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

// Video codec selection for .STR -> .AVI conversion
#define PSX_AVI_CODEC_MJPEG 0
#define PSX_AVI_CODEC_MPEG4 1
#define PSX_AVI_CODEC_FFV1  2

/**
 * Converts a PlayStation 1 .STR video file (2352B raw CD-XA sectors, 2336B Mode 2 Form 2 sectors,
 * psxavenc-hd STRv2 streams with demuxed_size == 0, or RIFF-CDXA wrapped .STR) into a standard
 * .AVI video file with high-quality resampled PCM audio.
 *
 * @param input_path        Seekable path to input .STR file
 * @param output_path       Seekable path to output .AVI file
 * @param video_codec_mode  PSX_AVI_CODEC_MJPEG (0), PSX_AVI_CODEC_MPEG4 (1), or PSX_AVI_CODEC_FFV1 (2)
 * @param quality           Quantizer quality 2..15 (lower = higher quality; ignored for lossless FFV1)
 * @param include_audio     Whether to include decoded XA audio track as PCM_S16LE in the AVI
 * @param override_fps      Optional FPS override (0 = auto-detect from stream/audio duration, fallback 15 fps)
 * @param audio_sample_rate Target audio sample rate in Hz (0 = native PS1 rate, 44100, or 48000)
 * @param cancel_flag       Atomic cancel signal checked on every sector/packet
 * @param log_cb            Native log callback
 * @param progress_cb       Native progress callback (real frames/sectors/bytes)
 * @param user_data         Opaque pointer passed to callbacks
 * @param err_buf           Optional error message buffer
 * @param err_buf_size      Size of err_buf
 * @return PSXAVENC_OK (0) on success, PSXAVENC_ERR_CANCELLED (-6), or negative error code
 */
int psx_convert_str_to_avi(
	const char *input_path,
	const char *output_path,
	int video_codec_mode,
	int quality,
	bool include_audio,
	int override_fps,
	int audio_sample_rate,
	atomic_bool *cancel_flag,
	psxavenc_log_callback_t log_cb,
	psxavenc_progress_callback_t progress_cb,
	void *user_data,
	char *err_buf,
	size_t err_buf_size
);

/**
 * Converts a PlayStation 1 .XA audio file (2352B raw CD-XA sectors, 2336B Mode 2 Form 2 sectors,
 * RIFF-CDXA .XA, or audio track extracted from a .STR file) into a high-quality PCM .WAV file.
 * Falls back cleanly to FFmpeg decoding if the input is a non-CDXA format (e.g. .VAG or standard audio).
 *
 * @param input_path         Seekable path to input .XA (or .STR/.VAG) file
 * @param output_path        Seekable path to output .WAV file
 * @param target_file_num    XA File number filter (0..255), or -1 to auto-select first audio stream
 * @param target_channel_num XA Channel number filter (0..31), or -1 to auto-select first audio channel
 * @param target_sample_rate Output WAV sample rate in Hz (0 = native PS1 rate, 44100, or 48000)
 * @param bits_per_sample    Output WAV PCM bit depth (16 or 24)
 * @param cancel_flag        Atomic cancel signal checked on every sector
 * @param log_cb             Native log callback
 * @param progress_cb        Native progress callback (real sector / byte progress)
 * @param user_data          Opaque pointer passed to callbacks
 * @param err_buf            Optional error message buffer
 * @param err_buf_size       Size of err_buf
 * @return PSXAVENC_OK (0) on success, PSXAVENC_ERR_CANCELLED (-6), or negative error code
 */
int psx_convert_xa_to_wav(
	const char *input_path,
	const char *output_path,
	int target_file_num,
	int target_channel_num,
	int target_sample_rate,
	int bits_per_sample,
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

#endif // PSXAVENC_CONVERTER_H
