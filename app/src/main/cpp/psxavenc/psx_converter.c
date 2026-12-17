/*
PSXAVEnc HD Android NDK — Real PlayStation 1 Media Converter
- .XA (2352B raw CD-XA, 2336B Mode 2 Form 2, RIFF-CDXA, or .STR audio track) -> High-Quality 16/24-bit PCM .WAV
- .STR (2352B str2cd, 2336B str2, psxavenc-hd STRv2, or RIFF-CDXA .STR) -> Smooth Multi-Threaded .AVI + HQ PCM Audio
All progress, byte counts, frame counts, and speeds are reported genuinely from native decode/mux loops.
*/

#include "psx_converter.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <android/log.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavformat/avio.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libavutil/mathematics.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#define CONV_LOG_TAG "psxavenc-conv"
#define CONV_IO_BUF_SIZE (256 * 1024)
#define PSX_STR_MAGIC 0x80010160u
#define PSX_STR_CHUNK_PAYLOAD 2016

static const uint8_t CD_SYNC_PATTERN[12] = {
	0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00
};

static const int32_t XA_FILTER_K1[4] = { 0, 60, 115, 98 };
static const int32_t XA_FILTER_K2[4] = { 0, 0, -52, -55 };

static void conv_log(psxavenc_log_callback_t log_cb, void *user_data, int level, const char *fmt, ...)
{
	char buf[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);

	int android_prio = ANDROID_LOG_INFO;
	switch (level)
	{
	case PSXAVENC_LOG_DEBUG: android_prio = ANDROID_LOG_DEBUG; break;
	case PSXAVENC_LOG_WARN:  android_prio = ANDROID_LOG_WARN;  break;
	case PSXAVENC_LOG_ERROR: android_prio = ANDROID_LOG_ERROR; break;
	default:                 android_prio = ANDROID_LOG_INFO;  break;
	}
	__android_log_print(android_prio, CONV_LOG_TAG, "%s", buf);

	if (log_cb != NULL)
	{
		log_cb(level, buf, user_data);
	}
}

static void conv_set_err(
	char *err_buf,
	size_t err_buf_size,
	psxavenc_log_callback_t log_cb,
	void *user_data,
	const char *fmt,
	...
)
{
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);

	if (err_buf != NULL && err_buf_size > 0)
	{
		snprintf(err_buf, err_buf_size, "%s", buf);
	}
	conv_log(log_cb, user_data, PSXAVENC_LOG_ERROR, "%s", buf);
}

static bool conv_cancelled(atomic_bool *cancel_flag)
{
	return (cancel_flag != NULL) && atomic_load(cancel_flag);
}

static int conv_phone_safe_threads(void)
{
	long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
	int t = (int)(ncpu / 2);
	if (t < 2) t = 2;
	if (t > 4) t = 4;
	return t;
}

static inline uint16_t read_le16(const uint8_t *p)
{
	return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t read_le32(const uint8_t *p)
{
	return (uint32_t)p[0]
		| ((uint32_t)p[1] << 8)
		| ((uint32_t)p[2] << 16)
		| ((uint32_t)p[3] << 24);
}

static inline void write_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)(v & 0xFF);
	p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static inline void write_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v & 0xFF);
	p[1] = (uint8_t)((v >> 8) & 0xFF);
	p[2] = (uint8_t)((v >> 16) & 0xFF);
	p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static inline int16_t clamp_s16(int32_t v)
{
	if (v > 32767) return 32767;
	if (v < -32768) return -32768;
	return (int16_t)v;
}

static bool write_wav_header(
	FILE *out,
	uint32_t sample_rate,
	uint16_t channels,
	uint16_t bits_per_sample,
	uint32_t data_bytes
)
{
	uint8_t hdr[44];
	uint16_t block_align = (uint16_t)(channels * (bits_per_sample / 8));
	uint32_t byte_rate = sample_rate * block_align;
	uint32_t riff_size = (data_bytes <= 0xFFFFFFFFu - 36u) ? (data_bytes + 36u) : 0xFFFFFFFFu;

	memcpy(hdr + 0, "RIFF", 4);
	write_le32(hdr + 4, riff_size);
	memcpy(hdr + 8, "WAVE", 4);
	memcpy(hdr + 12, "fmt ", 4);
	write_le32(hdr + 16, 16);
	write_le16(hdr + 20, 1); // PCM
	write_le16(hdr + 22, channels);
	write_le32(hdr + 24, sample_rate);
	write_le32(hdr + 28, byte_rate);
	write_le16(hdr + 32, block_align);
	write_le16(hdr + 34, bits_per_sample);
	memcpy(hdr + 36, "data", 4);
	write_le32(hdr + 40, data_bytes);

	return fwrite(hdr, 1, sizeof(hdr), out) == sizeof(hdr);
}

/*
 * Creates a high-precision Kaiser-windowed sinc libswresample context for crystal-clear
 * upsampling from PlayStation 18,900 / 37,800 Hz to 44,100 / 48,000 Hz (or format conversion).
 */
static SwrContext *create_hq_swr(
	int in_rate,
	int in_channels,
	enum AVSampleFormat in_fmt,
	int out_rate,
	int out_channels,
	enum AVSampleFormat out_fmt
)
{
	SwrContext *swr = NULL;
	AVChannelLayout in_layout, out_layout;
	av_channel_layout_default(&in_layout, in_channels);
	av_channel_layout_default(&out_layout, out_channels);

	int ret = swr_alloc_set_opts2(
		&swr,
		&out_layout,
		out_fmt,
		out_rate,
		&in_layout,
		in_fmt,
		in_rate,
		0,
		NULL
	);
	av_channel_layout_uninit(&in_layout);
	av_channel_layout_uninit(&out_layout);

	if (ret < 0 || swr == NULL)
	{
		return NULL;
	}

	// Studio-grade Kaiser-windowed sinc interpolation + triangular high-pass dithering
	av_opt_set_int(swr, "filter_type", SWR_FILTER_TYPE_KAISER, 0);
	av_opt_set_double(swr, "kaiser_beta", 9.0, 0);
	av_opt_set_int(swr, "filter_size", 32, 0);
	av_opt_set_int(swr, "phase_shift", 10, 0);
	av_opt_set_double(swr, "cutoff", 0.98, 0);
	av_opt_set_int(swr, "dither_method", SWR_DITHER_TRIANGULAR_HIGHPASS, 0);

	if (swr_init(swr) < 0)
	{
		swr_free(&swr);
		return NULL;
	}
	return swr;
}

/*
 * Probes a file to see if it starts with a RIFF-CDXA container and/or 2352-byte or 2336-byte
 * PlayStation CD-XA sectors.
 * Returns sector_size (2352 or 2336), or 0 if not recognized as CD-XA sectors.
 */
static int probe_cdxa_layout(
	FILE *fp,
	int64_t file_size,
	int64_t *out_data_offset,
	int64_t *out_data_size,
	bool *out_has_riff
)
{
	*out_data_offset = 0;
	*out_data_size = file_size;
	*out_has_riff = false;

	if (file_size < 2336)
	{
		return 0;
	}

	uint8_t head[64];
	if (fseeko(fp, 0, SEEK_SET) != 0) return 0;
	size_t n = fread(head, 1, sizeof(head), fp);
	if (n < 32) return 0;

	int64_t data_off = 0;
	int64_t data_len = file_size;

	// Check for RIFF/CDXA container wrapper
	if (memcmp(head, "RIFF", 4) == 0 && memcmp(head + 8, "CDXA", 4) == 0)
	{
		*out_has_riff = true;
		int64_t pos = 12;
		uint8_t chunk[8];
		while (pos + 8 <= file_size)
		{
			if (fseeko(fp, pos, SEEK_SET) != 0) break;
			if (fread(chunk, 1, 8, fp) != 8) break;
			uint32_t csize = read_le32(chunk + 4);
			if (memcmp(chunk, "data", 4) == 0)
			{
				data_off = pos + 8;
				int64_t avail = file_size - data_off;
				data_len = ((int64_t)csize > 0 && (int64_t)csize <= avail) ? (int64_t)csize : avail;
				break;
			}
			pos += 8 + (int64_t)csize + (csize & 1u);
		}
	}

	if (data_len < 2336) return 0;
	if (fseeko(fp, data_off, SEEK_SET) != 0) return 0;

	uint8_t probe[2400];
	size_t probe_read = fread(probe, 1, sizeof(probe), fp);
	if (probe_read < 2336) return 0;

	// 1. Check 2352-byte raw CD sectors (sync pattern 00 FF*10 00)
	if (memcmp(probe, CD_SYNC_PATTERN, 12) == 0)
	{
		if (data_len < 2352 * 2)
		{
			*out_data_offset = data_off;
			*out_data_size = data_len;
			return 2352;
		}
		if (probe_read >= 2352 + 12 && memcmp(probe + 2352, CD_SYNC_PATTERN, 12) == 0)
		{
			*out_data_offset = data_off;
			*out_data_size = data_len;
			return 2352;
		}
	}

	// 2. Check 2336-byte Mode 2 Form 2 sectors (subheader bytes 0..3 duplicated at 4..7)
	if (memcmp(probe, probe + 4, 4) == 0)
	{
		uint8_t submode = probe[2];
		bool valid_submode = ((submode & 0x04) != 0 || (submode & 0x08) != 0 || (submode & 0x02) != 0 || submode == 0);
		if (valid_submode)
		{
			if (data_len >= 2336 * 2)
			{
				if (probe_read >= 2336 + 8 && memcmp(probe + 2336, probe + 2336 + 4, 4) == 0)
				{
					*out_data_offset = data_off;
					*out_data_size = data_len;
					return 2336;
				}
			}
			else if ((submode & 0x24) == 0x24 || read_le32(probe + 8) == PSX_STR_MAGIC)
			{
				*out_data_offset = data_off;
				*out_data_size = data_len;
				return 2336;
			}
		}
	}

	// 3. Fallback check: direct STR magic at +8 (2336B) even if subheader copy differs
	if (read_le32(probe + 8) == PSX_STR_MAGIC && (data_len % 2336) == 0)
	{
		*out_data_offset = data_off;
		*out_data_size = data_len;
		return 2336;
	}

	return 0;
}

/* ============================================================================
 * Spec-Accurate PlayStation CD-XA ADPCM Decoder (4-bit & 8-bit, Mono & Stereo)
 * ============================================================================ */

typedef struct {
	int32_t prev1;
	int32_t prev2;
	// Optional 50/15 us CD-XA de-emphasis filter state
	double deemph_x1;
	double deemph_y1;
} xa_chan_state_t;

static inline uint8_t read_xa_hdr_4bit(const uint8_t *group, int unit_index)
{
	// Standard CD-ROM XA Green Book / PS1 hardware places primary headers at bytes 4..11:
	//   bytes 0..3: redundant copy of 4..7 (often zeroed in retail PS1 files!)
	//   bytes 4..7: sound parameters for units 0..3
	//   bytes 8..11: sound parameters for units 4..7
	//   bytes 12..15: redundant copy of 8..11
	if (unit_index < 4)
	{
		bool primary_present = ((group[4] | group[5] | group[6] | group[7]) != 0);
		return primary_present ? group[4 + unit_index] : group[unit_index];
	}
	else
	{
		int hi = unit_index - 4;
		bool primary_present = ((group[8] | group[9] | group[10] | group[11]) != 0);
		return primary_present ? group[8 + hi] : group[12 + hi];
	}
}

static inline uint8_t read_xa_hdr_8bit(const uint8_t *group, int unit_index)
{
	bool primary_present = ((group[4] | group[5] | group[6] | group[7]) != 0);
	return primary_present ? group[4 + unit_index] : group[unit_index];
}

static void decode_xa_unit_4bit(
	const uint8_t *group,
	int unit_index,
	xa_chan_state_t *st,
	int16_t *dst,
	int stride
)
{
	uint8_t hdr = read_xa_hdr_4bit(group, unit_index);
	int shift = hdr & 0x0F;
	if (shift > 12) shift = 9;
	int filter = (hdr >> 4) & 0x03;
	int32_t k1 = XA_FILTER_K1[filter];
	int32_t k2 = XA_FILTER_K2[filter];

	int byte_off = unit_index >> 1;      // 0..3
	int nibble_shift = (unit_index & 1) ? 4 : 0;

	int32_t p1 = st->prev1;
	int32_t p2 = st->prev2;

	for (int s = 0; s < 28; s++)
	{
		uint8_t raw_byte = group[16 + s * 4 + byte_off];
		int32_t nibble = (raw_byte >> nibble_shift) & 0x0F;
		int32_t delta = ((int32_t)(int16_t)(nibble << 12)) >> shift;
		int32_t pred = (k1 * p1 + k2 * p2 + 32) >> 6;
		int16_t out = clamp_s16(delta + pred);
		dst[s * stride] = out;
		p2 = p1;
		p1 = out;
	}

	st->prev1 = p1;
	st->prev2 = p2;
}

static void decode_xa_unit_8bit(
	const uint8_t *group,
	int unit_index,
	xa_chan_state_t *st,
	int16_t *dst,
	int stride
)
{
	uint8_t hdr = read_xa_hdr_8bit(group, unit_index);
	int shift = hdr & 0x0F;
	if (shift > 8) shift = 8;
	int filter = (hdr >> 4) & 0x03;
	int32_t k1 = XA_FILTER_K1[filter];
	int32_t k2 = XA_FILTER_K2[filter];

	int32_t p1 = st->prev1;
	int32_t p2 = st->prev2;

	for (int s = 0; s < 28; s++)
	{
		uint8_t raw_byte = group[16 + s * 4 + unit_index];
		int32_t delta = ((int32_t)(int16_t)((uint16_t)raw_byte << 8)) >> shift;
		int32_t pred = (k1 * p1 + k2 * p2 + 32) >> 6;
		int16_t out = clamp_s16(delta + pred);
		dst[s * stride] = out;
		p2 = p1;
		p1 = out;
	}

	st->prev1 = p1;
	st->prev2 = p2;
}

static int decode_xa_group(
	const uint8_t *group,
	bool stereo,
	bool is_8bit,
	xa_chan_state_t *left_st,
	xa_chan_state_t *right_st,
	int16_t *pcm_out
)
{
	if (!is_8bit)
	{
		if (stereo)
		{
			for (int pair = 0; pair < 4; pair++)
			{
				decode_xa_unit_4bit(group, pair * 2,     left_st,  pcm_out + pair * 56,     2);
				decode_xa_unit_4bit(group, pair * 2 + 1, right_st, pcm_out + pair * 56 + 1, 2);
			}
			return 224;
		}
		else
		{
			for (int u = 0; u < 8; u++)
			{
				decode_xa_unit_4bit(group, u, left_st, pcm_out + u * 28, 1);
			}
			return 224;
		}
	}
	else
	{
		if (stereo)
		{
			for (int pair = 0; pair < 2; pair++)
			{
				decode_xa_unit_8bit(group, pair * 2,     left_st,  pcm_out + pair * 56,     2);
				decode_xa_unit_8bit(group, pair * 2 + 1, right_st, pcm_out + pair * 56 + 1, 2);
			}
			return 112;
		}
		else
		{
			for (int u = 0; u < 4; u++)
			{
				decode_xa_unit_8bit(group, u, left_st, pcm_out + u * 28, 1);
			}
			return 112;
		}
	}
}

static void apply_cdxa_deemphasis(
	int16_t *pcm,
	int num_frames,
	int channels,
	uint32_t sample_rate,
	xa_chan_state_t *left_st,
	xa_chan_state_t *right_st
)
{
	// Bilinear transform of standard 50us / 15us CD-XA de-emphasis shelving filter
	double fs = (double)(sample_rate > 0 ? sample_rate : 37800);
	double t1 = 50e-6;
	double t2 = 15e-6;
	double k = 2.0 * fs;
	double denom = 1.0 + k * t1;
	double b0 = (1.0 + k * t2) / denom;
	double b1 = (1.0 - k * t2) / denom;
	double a1 = (1.0 - k * t1) / denom;

	for (int i = 0; i < num_frames; i++)
	{
		double xL = (double)pcm[i * channels];
		double yL = b0 * xL + b1 * left_st->deemph_x1 - a1 * left_st->deemph_y1;
		left_st->deemph_x1 = xL;
		left_st->deemph_y1 = yL;
		pcm[i * channels] = clamp_s16((int32_t)llround(yL));

		if (channels == 2)
		{
			double xR = (double)pcm[i * 2 + 1];
			double yR = b0 * xR + b1 * right_st->deemph_x1 - a1 * right_st->deemph_y1;
			right_st->deemph_x1 = xR;
			right_st->deemph_y1 = yR;
			pcm[i * 2 + 1] = clamp_s16((int32_t)llround(yR));
		}
	}
}

static bool write_wav_pcm_samples(
	FILE *out,
	const uint8_t *buf,
	int nb_samples,
	int channels,
	int out_bits,
	uint8_t **pack24_buf,
	size_t *pack24_cap,
	int64_t *total_pcm_bytes
)
{
	if (nb_samples <= 0) return true;
	size_t total_vals = (size_t)nb_samples * (size_t)channels;

	if (out_bits == 24)
	{
		size_t needed = total_vals * 3;
		if (needed > *pack24_cap)
		{
			uint8_t *nb = (uint8_t *)realloc(*pack24_buf, needed);
			if (nb == NULL) return false;
			*pack24_buf = nb;
			*pack24_cap = needed;
		}
		const int32_t *src = (const int32_t *)buf;
		uint8_t *dst = *pack24_buf;
		for (size_t i = 0; i < total_vals; i++)
		{
			uint32_t v = (uint32_t)(src[i] >> 8);
			dst[i * 3 + 0] = (uint8_t)(v & 0xFF);
			dst[i * 3 + 1] = (uint8_t)((v >> 8) & 0xFF);
			dst[i * 3 + 2] = (uint8_t)((v >> 16) & 0xFF);
		}
		if (fwrite(dst, 1, needed, out) != needed) return false;
		*total_pcm_bytes += (int64_t)needed;
		return true;
	}
	else
	{
		size_t chunk_bytes = total_vals * 2;
		if (fwrite(buf, 1, chunk_bytes, out) != chunk_bytes) return false;
		*total_pcm_bytes += (int64_t)chunk_bytes;
		return true;
	}
}

/*
 * Fallback WAV decoder via FFmpeg for non-CDXA audio formats (e.g., .VAG, .SPU, or generic audio).
 */
static int convert_generic_audio_to_wav_ffmpeg(
	const char *input_path,
	const char *output_path,
	int target_sample_rate,
	int bits_per_sample,
	atomic_bool *cancel_flag,
	psxavenc_log_callback_t log_cb,
	psxavenc_progress_callback_t progress_cb,
	void *user_data,
	char *err_buf,
	size_t err_buf_size
)
{
	int status = PSXAVENC_ERR_ENCODE;
	AVFormatContext *in_fmt = NULL;
	AVCodecContext *dec_ctx = NULL;
	SwrContext *swr = NULL;
	AVPacket *pkt = NULL;
	AVFrame *frame = NULL;
	FILE *out = NULL;
	uint8_t *resample_buf = NULL;
	int resample_buf_samples = 0;
	uint8_t *pack24_buf = NULL;
	size_t pack24_cap = 0;

	int out_bits = (bits_per_sample == 24) ? 24 : 16;
	enum AVSampleFormat out_av_fmt = (out_bits == 24) ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_S16;
	size_t bytes_per_val = (out_bits == 24) ? 4 : 2;

	int ret = avformat_open_input(&in_fmt, input_path, NULL, NULL);
	if (ret < 0)
	{
		char av_err[128];
		av_strerror(ret, av_err, sizeof(av_err));
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to open audio input: %s", av_err);
		status = PSXAVENC_ERR_INPUT;
		goto cleanup;
	}

	if (avformat_find_stream_info(in_fmt, NULL) < 0)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to read audio stream metadata.");
		status = PSXAVENC_ERR_INPUT;
		goto cleanup;
	}

	int audio_idx = av_find_best_stream(in_fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
	if (audio_idx < 0)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "No audio stream found in input file.");
		status = PSXAVENC_ERR_INPUT;
		goto cleanup;
	}

	AVStream *st = in_fmt->streams[audio_idx];
	const AVCodec *dec = avcodec_find_decoder(st->codecpar->codec_id);
	if (dec == NULL)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Unsupported audio codec in input file.");
		status = PSXAVENC_ERR_INPUT;
		goto cleanup;
	}

	dec_ctx = avcodec_alloc_context3(dec);
	if (dec_ctx == NULL || avcodec_parameters_to_context(dec_ctx, st->codecpar) < 0 || avcodec_open2(dec_ctx, dec, NULL) < 0)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to initialize FFmpeg audio decoder.");
		status = PSXAVENC_ERR_INPUT;
		goto cleanup;
	}

	int in_channels = dec_ctx->ch_layout.nb_channels;
	if (in_channels <= 0 || in_channels > 8) in_channels = 2;
	int in_rate = (dec_ctx->sample_rate > 0) ? dec_ctx->sample_rate : 44100;
	int out_rate = (target_sample_rate >= 8000 && target_sample_rate <= 96000) ? target_sample_rate : in_rate;

	swr = create_hq_swr(in_rate, in_channels, dec_ctx->sample_fmt, out_rate, in_channels, out_av_fmt);
	if (swr == NULL)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to initialize high-quality audio resampler.");
		goto cleanup;
	}

	out = fopen(output_path, "wb");
	if (out == NULL)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Unable to create WAV output file: %s", strerror(errno));
		status = PSXAVENC_ERR_OUTPUT;
		goto cleanup;
	}
	setvbuf(out, NULL, _IOFBF, CONV_IO_BUF_SIZE);

	if (!write_wav_header(out, (uint32_t)out_rate, (uint16_t)in_channels, (uint16_t)out_bits, 0))
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to write WAV header.");
		status = PSXAVENC_ERR_OUTPUT;
		goto cleanup;
	}

	pkt = av_packet_alloc();
	frame = av_frame_alloc();
	if (pkt == NULL || frame == NULL)
	{
		status = PSXAVENC_ERR_ALLOC;
		goto cleanup;
	}

	conv_log(log_cb, user_data, PSXAVENC_LOG_INFO,
		"FFmpeg HQ WAV: %s (%d Hz, %d ch) -> %d Hz %d-bit PCM WAV",
		dec->name, in_rate, in_channels, out_rate, out_bits);

	int64_t start_ms = psxavenc_monotonic_ms();
	int64_t last_cb_ms = 0;
	int64_t file_size = avio_size(in_fmt->pb);
	int64_t total_pcm_bytes = 0;
	int64_t total_frames = 0;
	int64_t total_duration_us = (in_fmt->duration > 0) ? in_fmt->duration : -1;
	int out_frame_bytes = in_channels * (out_bits / 8);

	while (av_read_frame(in_fmt, pkt) >= 0)
	{
		if (conv_cancelled(cancel_flag))
		{
			status = PSXAVENC_ERR_CANCELLED;
			av_packet_unref(pkt);
			goto cleanup;
		}

		if (pkt->stream_index == audio_idx)
		{
			if (avcodec_send_packet(dec_ctx, pkt) >= 0)
			{
				while (avcodec_receive_frame(dec_ctx, frame) == 0)
				{
					int dst_samples = (int)av_rescale_rnd(
						swr_get_delay(swr, in_rate) + frame->nb_samples,
						out_rate,
						in_rate,
						AV_ROUND_UP
					);
					if (dst_samples > resample_buf_samples)
					{
						uint8_t *new_buf = (uint8_t *)realloc(resample_buf, (size_t)dst_samples * (size_t)in_channels * bytes_per_val);
						if (new_buf == NULL)
						{
							status = PSXAVENC_ERR_ALLOC;
							av_packet_unref(pkt);
							goto cleanup;
						}
						resample_buf = new_buf;
						resample_buf_samples = dst_samples;
					}

					uint8_t *out_planes[1] = { resample_buf };
					int converted = swr_convert(swr, out_planes, dst_samples, (const uint8_t **)frame->extended_data, frame->nb_samples);
					if (converted > 0)
					{
						if (!write_wav_pcm_samples(out, resample_buf, converted, in_channels, out_bits, &pack24_buf, &pack24_cap, &total_pcm_bytes))
						{
							conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Disk write error while writing WAV data.");
							status = PSXAVENC_ERR_OUTPUT;
							av_packet_unref(pkt);
							goto cleanup;
						}
						total_frames++;
					}
					av_frame_unref(frame);
				}
			}

			int64_t now_ms = psxavenc_monotonic_ms();
			if (progress_cb != NULL && (now_ms - last_cb_ms >= 66))
			{
				last_cb_ms = now_ms;
				int64_t cur_pos = avio_tell(in_fmt->pb);
				float pct = (file_size > 0 && cur_pos >= 0)
					? (float)((double)cur_pos * 100.0 / (double)file_size)
					: -1.0f;
				if (pct > 99.5f) pct = 99.5f;
				double audio_sec = (double)total_pcm_bytes / (double)(out_rate * out_frame_bytes);
				double elapsed_sec = (now_ms > start_ms) ? ((double)(now_ms - start_ms) / 1000.0) : 0.001;
				progress_cb(
					total_frames, 0,
					(int64_t)(audio_sec * 1000000.0), total_duration_us,
					total_pcm_bytes + 44, pct, 0.0, audio_sec / elapsed_sec, user_data
				);
			}
		}
		av_packet_unref(pkt);
	}

	// Drain resampler tail
	if (resample_buf != NULL && resample_buf_samples > 0)
	{
		uint8_t *out_planes[1] = { resample_buf };
		int flushed = swr_convert(swr, out_planes, resample_buf_samples, NULL, 0);
		if (flushed > 0)
		{
			write_wav_pcm_samples(out, resample_buf, flushed, in_channels, out_bits, &pack24_buf, &pack24_cap, &total_pcm_bytes);
		}
	}

	if (fseeko(out, 0, SEEK_SET) == 0)
	{
		uint32_t clamped_bytes = (total_pcm_bytes <= 0xFFFFFFFFLL) ? (uint32_t)total_pcm_bytes : 0xFFFFFFFFu;
		write_wav_header(out, (uint32_t)out_rate, (uint16_t)in_channels, (uint16_t)out_bits, clamped_bytes);
	}
	fflush(out);

	if (progress_cb != NULL)
	{
		double audio_sec = (double)total_pcm_bytes / (double)(out_rate * out_frame_bytes);
		double elapsed_sec = (psxavenc_monotonic_ms() > start_ms)
			? ((double)(psxavenc_monotonic_ms() - start_ms) / 1000.0)
			: 0.001;
		progress_cb(
			total_frames, total_frames,
			(int64_t)(audio_sec * 1000000.0), (int64_t)(audio_sec * 1000000.0),
			total_pcm_bytes + 44, 100.0f, 0.0, audio_sec / elapsed_sec, user_data
		);
	}

	conv_log(log_cb, user_data, PSXAVENC_LOG_INFO,
		"WAV conversion complete: %lld bytes written (%.2f s, %d Hz %d-bit).",
		(long long)(total_pcm_bytes + 44),
		(double)total_pcm_bytes / (double)(out_rate * out_frame_bytes),
		out_rate, out_bits);
	status = PSXAVENC_OK;

cleanup:
	if (pack24_buf != NULL) free(pack24_buf);
	if (resample_buf != NULL) free(resample_buf);
	if (out != NULL) fclose(out);
	if (frame != NULL) av_frame_free(&frame);
	if (pkt != NULL) av_packet_free(&pkt);
	if (swr != NULL) swr_free(&swr);
	if (dec_ctx != NULL) avcodec_free_context(&dec_ctx);
	if (in_fmt != NULL) avformat_close_input(&in_fmt);
	return status;
}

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
)
{
	if (input_path == NULL || output_path == NULL)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Missing input or output path.");
		return PSXAVENC_ERR_ARGS;
	}

	int out_bits = (bits_per_sample == 24) ? 24 : 16;

	FILE *in = fopen(input_path, "rb");
	if (in == NULL)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to open input file: %s", strerror(errno));
		return PSXAVENC_ERR_INPUT;
	}
	setvbuf(in, NULL, _IOFBF, CONV_IO_BUF_SIZE);

	if (fseeko(in, 0, SEEK_END) != 0)
	{
		fclose(in);
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to determine input file size.");
		return PSXAVENC_ERR_INPUT;
	}
	int64_t file_size = ftello(in);

	int64_t data_offset = 0;
	int64_t data_size = file_size;
	bool has_riff = false;
	int sector_size = probe_cdxa_layout(in, file_size, &data_offset, &data_size, &has_riff);

	if (sector_size == 0)
	{
		fclose(in);
		conv_log(log_cb, user_data, PSXAVENC_LOG_INFO,
			"Input is not raw 2352B/2336B CD-XA sectors; decoding via FFmpeg HQ -> WAV.");
		return convert_generic_audio_to_wav_ffmpeg(
			input_path, output_path, target_sample_rate, out_bits,
			cancel_flag, log_cb, progress_cb, user_data, err_buf, err_buf_size
		);
	}

	int subhdr_offset = (sector_size == 2352) ? 16 : 0;
	int payload_offset = subhdr_offset + 8;
	int64_t total_sectors = data_size / sector_size;

	conv_log(log_cb, user_data, PSXAVENC_LOG_INFO,
		"Detected PlayStation CD-XA stream: %dB sectors%s (%lld sectors, %lld bytes)",
		sector_size,
		has_riff ? " inside RIFF-CDXA" : "",
		(long long)total_sectors,
		(long long)data_size);

	FILE *out = fopen(output_path, "wb");
	if (out == NULL)
	{
		fclose(in);
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to create WAV output file: %s", strerror(errno));
		return PSXAVENC_ERR_OUTPUT;
	}
	setvbuf(out, NULL, _IOFBF, CONV_IO_BUF_SIZE);

	if (!write_wav_header(out, 48000, 2, (uint16_t)out_bits, 0))
	{
		fclose(out);
		fclose(in);
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to write initial WAV header.");
		return PSXAVENC_ERR_OUTPUT;
	}

	if (fseeko(in, data_offset, SEEK_SET) != 0)
	{
		fclose(out);
		fclose(in);
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to seek to CD-XA sector data.");
		return PSXAVENC_ERR_INPUT;
	}

	uint8_t sector[2352];
	int16_t pcm_buf[18 * 224]; // Max 4032 int16 samples per sector
	xa_chan_state_t left_st;
	xa_chan_state_t right_st;
	memset(&left_st, 0, sizeof(left_st));
	memset(&right_st, 0, sizeof(right_st));

	SwrContext *swr = NULL;
	uint8_t *resample_buf = NULL;
	int resample_buf_samples = 0;
	uint8_t *pack24_buf = NULL;
	size_t pack24_cap = 0;

	int locked_file = target_file_num;
	int locked_channel = target_channel_num;
	bool params_locked = false;
	uint32_t src_rate = 37800;
	uint32_t out_rate = 48000;
	uint16_t channels = 2;
	bool is_8bit = false;
	bool has_emphasis = false;
	bool use_swr = false;

	enum AVSampleFormat out_av_fmt = (out_bits == 24) ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_S16;
	size_t swr_bytes_per_val = (out_bits == 24) ? 4 : 2;

	int64_t audio_sectors_decoded = 0;
	int64_t total_pcm_bytes = 0;
	int64_t start_ms = psxavenc_monotonic_ms();
	int64_t last_cb_ms = 0;
	int status = PSXAVENC_OK;

	for (int64_t s = 0; s < total_sectors; s++)
	{
		if (conv_cancelled(cancel_flag))
		{
			status = PSXAVENC_ERR_CANCELLED;
			break;
		}

		if (fread(sector, 1, (size_t)sector_size, in) != (size_t)sector_size)
		{
			break;
		}

		const uint8_t *subhdr = sector + subhdr_offset;
		uint8_t file_num = subhdr[0];
		uint8_t chan_num = subhdr[1] & 0x1F;
		uint8_t submode = subhdr[2];
		uint8_t coding = subhdr[3];

		// Audio sector: Form 2 Audio (0x24) or Audio bit set without Video/Data bits
		bool is_audio_sector = ((submode & 0x24) == 0x24) || ((submode & 0x0E) == 0x04);
		if (is_audio_sector)
		{
			if (locked_file < 0) locked_file = (int)file_num;
			if (locked_channel < 0) locked_channel = (int)chan_num;

			if ((int)file_num == locked_file && (int)chan_num == locked_channel)
			{
				bool stereo = ((coding & 0x03) == 1);
				uint32_t rate = (((coding >> 2) & 0x03) == 1) ? 18900u : 37800u;
				bool bits8 = (((coding >> 4) & 0x03) == 1);
				bool emph = ((coding & 0x40) != 0);

				if (!params_locked)
				{
					params_locked = true;
					src_rate = rate;
					channels = stereo ? 2 : 1;
					is_8bit = bits8;
					has_emphasis = emph;
					out_rate = (target_sample_rate >= 8000 && target_sample_rate <= 96000)
						? (uint32_t)target_sample_rate
						: src_rate;
					use_swr = (out_rate != src_rate || out_bits == 24);

					if (use_swr)
					{
						swr = create_hq_swr(
							(int)src_rate, (int)channels, AV_SAMPLE_FMT_S16,
							(int)out_rate, (int)channels, out_av_fmt
						);
						if (swr == NULL)
						{
							conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to initialize HQ Kaiser-sinc resampler.");
							status = PSXAVENC_ERR_ALLOC;
							break;
						}
					}

					conv_log(log_cb, user_data, PSXAVENC_LOG_INFO,
						"Decoding XA [File %d, Ch %d]: %u Hz %s %d-bit ADPCM%s -> %u Hz %d-bit HQ PCM WAV%s",
						locked_file, locked_channel, src_rate,
						stereo ? "Stereo" : "Mono",
						is_8bit ? 8 : 4,
						has_emphasis ? " (De-emphasis)" : "",
						out_rate, out_bits,
						use_swr ? " (Kaiser-Sinc HQ)" : " (Bit-Exact Native)");
				}

				const uint8_t *payload = sector + payload_offset;
				int total_samples_this_sector = 0;
				for (int g = 0; g < 18; g++)
				{
					int produced = decode_xa_group(
						payload + g * 128,
						channels == 2,
						bits8,
						&left_st,
						&right_st,
						pcm_buf + total_samples_this_sector
					);
					total_samples_this_sector += produced;
				}

				int nb_frames = total_samples_this_sector / channels;
				if (has_emphasis)
				{
					apply_cdxa_deemphasis(pcm_buf, nb_frames, channels, src_rate, &left_st, &right_st);
				}

				if (use_swr && swr != NULL)
				{
					int dst_samples = (int)av_rescale_rnd(
						swr_get_delay(swr, (int64_t)src_rate) + nb_frames,
						(int64_t)out_rate,
						(int64_t)src_rate,
						AV_ROUND_UP
					);
					if (dst_samples > resample_buf_samples)
					{
						uint8_t *nb = (uint8_t *)realloc(resample_buf, (size_t)dst_samples * (size_t)channels * swr_bytes_per_val);
						if (nb == NULL)
						{
							status = PSXAVENC_ERR_ALLOC;
							break;
						}
						resample_buf = nb;
						resample_buf_samples = dst_samples;
					}

					const uint8_t *in_planes[1] = { (const uint8_t *)pcm_buf };
					uint8_t *out_planes[1] = { resample_buf };
					int converted = swr_convert(swr, out_planes, dst_samples, in_planes, nb_frames);
					if (converted > 0)
					{
						if (!write_wav_pcm_samples(out, resample_buf, converted, channels, out_bits, &pack24_buf, &pack24_cap, &total_pcm_bytes))
						{
							conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Write failed while saving HQ WAV data.");
							status = PSXAVENC_ERR_OUTPUT;
							break;
						}
					}
				}
				else
				{
					if (!write_wav_pcm_samples(out, (const uint8_t *)pcm_buf, nb_frames, channels, 16, &pack24_buf, &pack24_cap, &total_pcm_bytes))
					{
						conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Write failed while saving PCM WAV data.");
						status = PSXAVENC_ERR_OUTPUT;
						break;
					}
				}

				audio_sectors_decoded++;

				if ((submode & 0x80) != 0 && target_channel_num >= 0)
				{
					left_st.prev1 = 0;
					left_st.prev2 = 0;
					right_st.prev1 = 0;
					right_st.prev2 = 0;
				}
			}
		}

		int64_t now_ms = psxavenc_monotonic_ms();
		if (progress_cb != NULL && ((now_ms - last_cb_ms >= 66) || s == total_sectors - 1))
		{
			last_cb_ms = now_ms;
			float pct = (total_sectors > 0) ? (float)((double)(s + 1) * 100.0 / (double)total_sectors) : -1.0f;
			int frame_bytes = channels * (out_bits / 8);
			double audio_sec = (out_rate > 0 && frame_bytes > 0)
				? ((double)total_pcm_bytes / (double)(out_rate * frame_bytes))
				: 0.0;
			double elapsed_sec = (now_ms > start_ms) ? ((double)(now_ms - start_ms) / 1000.0) : 0.001;
			progress_cb(
				s + 1, total_sectors,
				(int64_t)(audio_sec * 1000000.0), -1,
				total_pcm_bytes + 44, pct, 0.0, audio_sec / elapsed_sec, user_data
			);
		}
	}

	// Drain resampler tail cleanly
	if (status == PSXAVENC_OK && use_swr && swr != NULL && resample_buf != NULL && resample_buf_samples > 0)
	{
		uint8_t *out_planes[1] = { resample_buf };
		int flushed = swr_convert(swr, out_planes, resample_buf_samples, NULL, 0);
		if (flushed > 0)
		{
			write_wav_pcm_samples(out, resample_buf, flushed, channels, out_bits, &pack24_buf, &pack24_cap, &total_pcm_bytes);
		}
	}

	if (status == PSXAVENC_OK)
	{
		if (audio_sectors_decoded == 0)
		{
			conv_set_err(
				err_buf, err_buf_size, log_cb, user_data,
				"No matching CD-XA audio sectors found (File=%d, Channel=%d).",
				locked_file, locked_channel
			);
			status = PSXAVENC_ERR_INPUT;
		}
		else
		{
			if (fseeko(out, 0, SEEK_SET) != 0)
			{
				conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to seek back to patch WAV header.");
				status = PSXAVENC_ERR_OUTPUT;
			}
			else
			{
				uint32_t data_bytes_u32 = (total_pcm_bytes <= 0xFFFFFFFFLL)
					? (uint32_t)total_pcm_bytes
					: 0xFFFFFFFFu;
				write_wav_header(out, out_rate, channels, (uint16_t)out_bits, data_bytes_u32);
				fflush(out);

				int frame_bytes = channels * (out_bits / 8);
				double audio_sec = (double)total_pcm_bytes / (double)(out_rate * frame_bytes);
				conv_log(log_cb, user_data, PSXAVENC_LOG_INFO,
					"Decoded %lld XA sectors -> %.2f s HQ WAV (%lld bytes, %u Hz %d-bit %s).",
					(long long)audio_sectors_decoded,
					audio_sec,
					(long long)(total_pcm_bytes + 44),
					out_rate,
					out_bits,
					channels == 2 ? "Stereo" : "Mono");
			}
		}
	}

	if (pack24_buf != NULL) free(pack24_buf);
	if (resample_buf != NULL) free(resample_buf);
	if (swr != NULL) swr_free(&swr);
	fclose(out);
	fclose(in);
	return status;
}

/* ============================================================================
 * Native PlayStation .STR -> .AVI Converter
 * Handles 2352B str2cd, 2336B str2, RIFF-CDXA, AND psxavenc-hd STRv2 (demuxed_size == 0)
 * with auto A/V FPS synchronization, multi-threaded AVI encoding, and HQ Kaiser-sinc PCM audio.
 * ============================================================================ */

static int flush_encoder_to_muxer(
	AVCodecContext *enc_ctx,
	AVStream *out_st,
	AVFormatContext *out_fmt,
	AVPacket *out_pkt,
	AVFrame *frame,
	int64_t *bytes_written
)
{
	int ret = avcodec_send_frame(enc_ctx, frame);
	if (ret < 0 && ret != AVERROR_EOF)
	{
		return ret;
	}

	while (true)
	{
		ret = avcodec_receive_packet(enc_ctx, out_pkt);
		if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF)
		{
			return 0;
		}
		if (ret < 0)
		{
			return ret;
		}

		av_packet_rescale_ts(out_pkt, enc_ctx->time_base, out_st->time_base);
		out_pkt->stream_index = out_st->index;
		int pkt_size = out_pkt->size;
		ret = av_interleaved_write_frame(out_fmt, out_pkt);
		av_packet_unref(out_pkt);
		if (ret < 0)
		{
			return ret;
		}
		if (bytes_written != NULL && pkt_size > 0)
		{
			*bytes_written += pkt_size;
		}
	}
}

typedef struct {
	bool found_video;
	int video_width;
	int video_height;
	int64_t total_video_frames;
	int max_chunk_count;

	bool found_audio;
	int audio_file;
	int audio_channel;
	uint32_t audio_rate;
	int audio_channels;
	bool audio_bits8;
	bool audio_emphasis;
	int64_t total_audio_sectors;
	int64_t last_nonzero_audio_sectors;
	int64_t last_nonzero_audio_sector_idx;
} str_prescan_info_t;

static inline bool is_str_video_sector(const uint8_t *subhdr, const uint8_t *payload)
{
	uint8_t submode = subhdr[2];
	uint8_t type = submode & 0x0E;
	if (type == 0x04) return false; // audio sector
	uint32_t magic = read_le32(payload);
	if (magic == PSX_STR_MAGIC) return true;
	// Standard STR video/data sector check
	if ((type == 0x02 || type == 0x08) && (magic & 0xFFFFu) == 0x0160u) return true;
	return false;
}

static inline bool is_str_audio_sector(const uint8_t *subhdr)
{
	uint8_t submode = subhdr[2];
	return ((submode & 0x24) == 0x24) || ((submode & 0x0E) == 0x04);
}

static bool is_xa_sector_silent(const uint8_t *payload)
{
	for (int g = 0; g < 18; g++)
	{
		const uint8_t *grp = payload + g * 128 + 16;
		for (int b = 0; b < 112; b++)
		{
			if (grp[b] != 0)
			{
				return false;
			}
		}
	}
	return true;
}

static void prescan_str_stream(
	FILE *fp,
	int64_t data_offset,
	int sector_size,
	int64_t total_sectors,
	atomic_bool *cancel_flag,
	str_prescan_info_t *info
)
{
	memset(info, 0, sizeof(*info));
	info->audio_file = -1;
	info->audio_channel = -1;
	info->last_nonzero_audio_sector_idx = -1;

	if (fseeko(fp, data_offset, SEEK_SET) != 0) return;

	int subhdr_offset = (sector_size == 2352) ? 16 : 0;
	int payload_offset = subhdr_offset + 8;
	uint8_t sector[2352];

	for (int64_t s = 0; s < total_sectors; s++)
	{
		if ((s & 255) == 0 && conv_cancelled(cancel_flag)) break;
		if (fread(sector, 1, (size_t)sector_size, fp) != (size_t)sector_size) break;

		const uint8_t *subhdr = sector + subhdr_offset;
		const uint8_t *payload = sector + payload_offset;

		if (is_str_audio_sector(subhdr))
		{
			int fn = (int)subhdr[0];
			int cn = (int)(subhdr[1] & 0x1F);
			if (!info->found_audio)
			{
				uint8_t coding = subhdr[3];
				info->found_audio = true;
				info->audio_file = fn;
				info->audio_channel = cn;
				info->audio_channels = ((coding & 0x03) == 1) ? 2 : 1;
				info->audio_rate = (((coding >> 2) & 0x03) == 1) ? 18900u : 37800u;
				info->audio_bits8 = (((coding >> 4) & 0x03) == 1);
				info->audio_emphasis = ((coding & 0x40) != 0);
			}
			if (fn == info->audio_file && cn == info->audio_channel)
			{
				info->total_audio_sectors++;
				if (!is_xa_sector_silent(payload))
				{
					info->last_nonzero_audio_sectors = info->total_audio_sectors;
					info->last_nonzero_audio_sector_idx = s;
				}
			}
		}
		else if (is_str_video_sector(subhdr, payload))
		{
			uint16_t chunk_idx = read_le16(payload + 4);
			uint16_t chunk_cnt = read_le16(payload + 6);
			uint16_t w = read_le16(payload + 16);
			uint16_t h = read_le16(payload + 18);

			if (chunk_cnt > 0 && chunk_idx < chunk_cnt && w >= 16 && w <= 2048 && h >= 16 && h <= 2048)
			{
				if (!info->found_video)
				{
					info->found_video = true;
					info->video_width = (int)w;
					info->video_height = (int)h;
				}
				if ((int)chunk_cnt > info->max_chunk_count)
				{
					info->max_chunk_count = (int)chunk_cnt;
				}
				if (chunk_idx == chunk_cnt - 1)
				{
					info->total_video_frames++;
				}
			}
		}
	}
}

static AVRational compute_str_fps(int override_fps, const str_prescan_info_t *info)
{
	if (override_fps >= 1 && override_fps <= 60)
	{
		return (AVRational){ override_fps, 1 };
	}

	int64_t effective_audio_sectors = (info->last_nonzero_audio_sectors > 0)
		? info->last_nonzero_audio_sectors
		: info->total_audio_sectors;

	if (info->found_audio && effective_audio_sectors > 0 && info->total_video_frames > 1 && info->audio_rate > 0)
	{
		int samples_per_group = (info->audio_bits8 ? 112 : 224) / info->audio_channels;
		double total_audio_frames = (double)effective_audio_sectors * 18.0 * (double)samples_per_group;
		double audio_sec = total_audio_frames / (double)info->audio_rate;
		if (audio_sec > 0.1)
		{
			double est = (double)info->total_video_frames / audio_sec;
			// Snap cleanly to standard PlayStation / NTSC / PAL frame rates if within 6%
			static const struct { double val; int num; int den; } std_rates[] = {
				{ 15.0,    15,    1 },
				{ 23.976,  24000, 1001 },
				{ 24.0,    24,    1 },
				{ 25.0,    25,    1 },
				{ 29.97,   30000, 1001 },
				{ 30.0,    30,    1 },
			};
			for (size_t i = 0; i < sizeof(std_rates) / sizeof(std_rates[0]); i++)
			{
				if (fabs(est - std_rates[i].val) / std_rates[i].val <= 0.06)
				{
					return (AVRational){ std_rates[i].num, std_rates[i].den };
				}
			}
			// Guard against distorted slow-motion rates (<10 fps) caused by over-budget HD video sectors
			if (est >= 10.0 && est <= 31.0)
			{
				AVRational r = { (int)llround(est * 100.0), 100 };
				av_reduce(&r.num, &r.den, r.num, r.den, 60000);
				if (r.num > 0 && r.den > 0) return r;
			}
		}
	}

	return (AVRational){ 15, 1 };
}

static int decode_and_mux_mdec_frame(
	AVCodecContext *v_dec,
	AVCodecContext *v_enc,
	AVStream *out_v_st,
	AVFormatContext *out_fmt,
	struct SwsContext **sws_ptr,
	int *last_src_w,
	int *last_src_h,
	int *last_src_fmt,
	AVPacket *in_pkt,
	AVPacket *out_pkt,
	AVFrame *dec_frame,
	AVFrame *enc_v_frame,
	uint8_t *mdec_data,
	int mdec_size,
	int64_t *video_frames_encoded,
	int64_t *bytes_written
)
{
	av_packet_unref(in_pkt);
	in_pkt->data = mdec_data;
	in_pkt->size = mdec_size;
	in_pkt->pts = *video_frames_encoded;
	in_pkt->dts = *video_frames_encoded;

	int ret = avcodec_send_packet(v_dec, in_pkt);
	if (ret < 0)
	{
		return 0; // Skip damaged single frame gracefully rather than aborting whole movie
	}

	while (avcodec_receive_frame(v_dec, dec_frame) == 0)
	{
		AVFrame *frame_to_encode = NULL;

		// Zero-copy fast path when pixel format and dimensions already match (e.g. MDEC YUVJ420P -> MJPEG YUVJ420P)
		if (dec_frame->format == v_enc->pix_fmt &&
			dec_frame->width == v_enc->width &&
			dec_frame->height == v_enc->height)
		{
			dec_frame->pts = *video_frames_encoded;
			dec_frame->quality = v_enc->global_quality;
			dec_frame->pict_type = AV_PICTURE_TYPE_NONE;
			frame_to_encode = dec_frame;
		}
		else
		{
			if (*sws_ptr == NULL ||
				*last_src_w != dec_frame->width ||
				*last_src_h != dec_frame->height ||
				*last_src_fmt != dec_frame->format)
			{
				if (*sws_ptr != NULL) sws_freeContext(*sws_ptr);
				*sws_ptr = sws_getContext(
					dec_frame->width, dec_frame->height, (enum AVPixelFormat)dec_frame->format,
					v_enc->width, v_enc->height, v_enc->pix_fmt,
					SWS_FAST_BILINEAR, NULL, NULL, NULL
				);
				if (*sws_ptr != NULL)
				{
					// Proper full-range JPEG YUV -> limited-range MPEG YUV color conversion
					int src_full = (dec_frame->format == AV_PIX_FMT_YUVJ420P || dec_frame->color_range == AVCOL_RANGE_JPEG) ? 1 : 0;
					int dst_full = (v_enc->pix_fmt == AV_PIX_FMT_YUVJ420P) ? 1 : 0;
					const int *coeffs = sws_getCoefficients(SWS_CS_ITU601);
					sws_setColorspaceDetails(*sws_ptr, coeffs, src_full, coeffs, dst_full, 0, 1 << 16, 1 << 16);
				}
				*last_src_w = dec_frame->width;
				*last_src_h = dec_frame->height;
				*last_src_fmt = dec_frame->format;
			}

			if (*sws_ptr != NULL && av_frame_make_writable(enc_v_frame) >= 0)
			{
				sws_scale(
					*sws_ptr,
					(const uint8_t *const *)dec_frame->data,
					dec_frame->linesize,
					0,
					dec_frame->height,
					enc_v_frame->data,
					enc_v_frame->linesize
				);
				enc_v_frame->pts = *video_frames_encoded;
				enc_v_frame->quality = v_enc->global_quality;
				enc_v_frame->pict_type = AV_PICTURE_TYPE_NONE;
				frame_to_encode = enc_v_frame;
			}
		}

		if (frame_to_encode != NULL)
		{
			int mux_ret = flush_encoder_to_muxer(v_enc, out_v_st, out_fmt, out_pkt, frame_to_encode, bytes_written);
			if (mux_ret < 0)
			{
				av_frame_unref(dec_frame);
				return mux_ret;
			}
			(*video_frames_encoded)++;
		}
		av_frame_unref(dec_frame);
	}

	return 0;
}

static int mux_pcm_audio_samples(
	AVCodecContext *a_enc,
	AVStream *out_a_st,
	AVFormatContext *out_fmt,
	AVPacket *out_pkt,
	AVFrame *enc_a_frame,
	int *enc_a_cap,
	SwrContext *swr,
	uint32_t src_rate,
	uint32_t out_rate,
	int channels,
	const int16_t *pcm_in,
	int nb_in_frames,
	int64_t *audio_samples_encoded,
	int64_t *bytes_written
)
{
	int dst_nb = (swr != NULL)
		? (int)av_rescale_rnd(swr_get_delay(swr, (int64_t)src_rate) + nb_in_frames, (int64_t)out_rate, (int64_t)src_rate, AV_ROUND_UP)
		: nb_in_frames;
	if (dst_nb <= 0) return 0;

	if (dst_nb > *enc_a_cap)
	{
		av_frame_unref(enc_a_frame);
		enc_a_frame->format = AV_SAMPLE_FMT_S16;
		enc_a_frame->sample_rate = (int)out_rate;
		enc_a_frame->nb_samples = dst_nb + 1024;
		av_channel_layout_copy(&enc_a_frame->ch_layout, &a_enc->ch_layout);
		if (av_frame_get_buffer(enc_a_frame, 0) < 0)
		{
			return AVERROR(ENOMEM);
		}
		*enc_a_cap = enc_a_frame->nb_samples;
	}

	if (av_frame_make_writable(enc_a_frame) < 0)
	{
		return AVERROR(ENOMEM);
	}

	int produced = 0;
	if (swr != NULL)
	{
		const uint8_t *in_planes[1] = { (const uint8_t *)pcm_in };
		produced = swr_convert(swr, enc_a_frame->extended_data, dst_nb, (pcm_in != NULL) ? in_planes : NULL, nb_in_frames);
	}
	else if (pcm_in != NULL)
	{
		memcpy(enc_a_frame->data[0], pcm_in, (size_t)nb_in_frames * (size_t)channels * sizeof(int16_t));
		produced = nb_in_frames;
	}

	if (produced > 0)
	{
		enc_a_frame->nb_samples = produced;
		enc_a_frame->pts = *audio_samples_encoded;
		*audio_samples_encoded += produced;
		return flush_encoder_to_muxer(a_enc, out_a_st, out_fmt, out_pkt, enc_a_frame, bytes_written);
	}
	return 0;
}

/*
 * Generic FFmpeg container fallback when input is not raw 2352B/2336B CD-XA sectors.
 */
static int convert_generic_video_to_avi_ffmpeg(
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
)
{
	int status = PSXAVENC_ERR_ENCODE;
	AVFormatContext *in_fmt = NULL;
	AVFormatContext *out_fmt = NULL;
	AVCodecContext *v_dec = NULL;
	AVCodecContext *a_dec = NULL;
	AVCodecContext *v_enc = NULL;
	AVCodecContext *a_enc = NULL;
	AVStream *out_v_st = NULL;
	AVStream *out_a_st = NULL;
	struct SwsContext *sws = NULL;
	SwrContext *swr = NULL;
	AVPacket *in_pkt = NULL;
	AVPacket *out_pkt = NULL;
	AVFrame *dec_frame = NULL;
	AVFrame *enc_v_frame = NULL;
	AVFrame *enc_a_frame = NULL;
	int enc_a_cap = 0;

	int ret = avformat_open_input(&in_fmt, input_path, NULL, NULL);
	if (ret < 0)
	{
		char av_err[128];
		av_strerror(ret, av_err, sizeof(av_err));
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to open video input: %s", av_err);
		status = PSXAVENC_ERR_INPUT;
		goto cleanup;
	}

	if (avformat_find_stream_info(in_fmt, NULL) < 0)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to probe input video streams.");
		status = PSXAVENC_ERR_INPUT;
		goto cleanup;
	}

	int v_idx = av_find_best_stream(in_fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
	int a_idx = include_audio ? av_find_best_stream(in_fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0) : -1;
	if (v_idx < 0)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "No video stream found in input file.");
		status = PSXAVENC_ERR_INPUT;
		goto cleanup;
	}

	AVStream *in_v_st = in_fmt->streams[v_idx];
	const AVCodec *v_dec_codec = avcodec_find_decoder(in_v_st->codecpar->codec_id);
	v_dec = (v_dec_codec != NULL) ? avcodec_alloc_context3(v_dec_codec) : NULL;
	if (v_dec != NULL)
	{
		if (avcodec_parameters_to_context(v_dec, in_v_st->codecpar) < 0)
		{
			avcodec_free_context(&v_dec);
		}
		else
		{
			v_dec->thread_count = conv_phone_safe_threads();
			v_dec->thread_type = FF_THREAD_SLICE;
		}
	}
	if (v_dec == NULL || avcodec_open2(v_dec, v_dec_codec, NULL) < 0)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to open video decoder.");
		status = PSXAVENC_ERR_INPUT;
		goto cleanup;
	}

	if (a_idx >= 0)
	{
		AVStream *in_a_st = in_fmt->streams[a_idx];
		const AVCodec *a_dec_codec = avcodec_find_decoder(in_a_st->codecpar->codec_id);
		if (a_dec_codec != NULL)
		{
			a_dec = avcodec_alloc_context3(a_dec_codec);
			if (a_dec == NULL || avcodec_parameters_to_context(a_dec, in_a_st->codecpar) < 0 || avcodec_open2(a_dec, a_dec_codec, NULL) < 0)
			{
				avcodec_free_context(&a_dec);
				a_idx = -1;
			}
		}
		else
		{
			a_idx = -1;
		}
	}

	if (avformat_alloc_output_context2(&out_fmt, NULL, "avi", output_path) < 0 || out_fmt == NULL)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to allocate AVI muxer.");
		status = PSXAVENC_ERR_OUTPUT;
		goto cleanup;
	}

	enum AVCodecID target_v_id = (video_codec_mode == PSX_AVI_CODEC_MPEG4) ? AV_CODEC_ID_MPEG4
		: (video_codec_mode == PSX_AVI_CODEC_FFV1 ? AV_CODEC_ID_FFV1 : AV_CODEC_ID_MJPEG);
	enum AVPixelFormat target_pix_fmt = (target_v_id == AV_CODEC_ID_MJPEG) ? AV_PIX_FMT_YUVJ420P : AV_PIX_FMT_YUV420P;
	const AVCodec *v_enc_codec = avcodec_find_encoder(target_v_id);
	if (v_enc_codec == NULL)
	{
		v_enc_codec = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
		target_v_id = AV_CODEC_ID_MJPEG;
		target_pix_fmt = AV_PIX_FMT_YUVJ420P;
	}
	if (v_enc_codec == NULL)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "No AVI video encoder available.");
		goto cleanup;
	}

	AVRational fps = { 30, 1 };
	if (override_fps >= 1 && override_fps <= 60)
	{
		fps = (AVRational){ override_fps, 1 };
	}
	else
	{
		AVRational cand = (in_v_st->avg_frame_rate.num > 0 && in_v_st->avg_frame_rate.den > 0)
			? in_v_st->avg_frame_rate
			: av_guess_frame_rate(in_fmt, in_v_st, NULL);
		if (cand.num > 0 && cand.den > 0)
		{
			double d = av_q2d(cand);
			if (d >= 1.0 && d <= 60.0)
			{
				fps = cand;
			}
			else if (d > 60.0)
			{
				fps = (AVRational){ 30, 1 };
			}
		}
		av_reduce(&fps.num, &fps.den, fps.num, fps.den, 60000);
		if (fps.num <= 0 || fps.den <= 0)
		{
			fps = (AVRational){ 30, 1 };
		}
	}

	int width = (v_dec->width > 0 ? v_dec->width : 320) & ~1;
	int height = (v_dec->height > 0 ? v_dec->height : 240) & ~1;
	int clamped_q = (quality < 2) ? 2 : (quality > 15 ? 15 : quality);

	out_v_st = avformat_new_stream(out_fmt, NULL);
	v_enc = avcodec_alloc_context3(v_enc_codec);
	if (out_v_st == NULL || v_enc == NULL) { status = PSXAVENC_ERR_ALLOC; goto cleanup; }

	v_enc->width = width;
	v_enc->height = height;
	v_enc->pix_fmt = target_pix_fmt;
	v_enc->time_base = av_inv_q(fps);
	v_enc->framerate = fps;
	v_enc->gop_size = (target_v_id == AV_CODEC_ID_MJPEG) ? 1 : 12;
	v_enc->max_b_frames = 0;
	v_enc->thread_count = conv_phone_safe_threads();
	v_enc->thread_type = (target_v_id == AV_CODEC_ID_FFV1) ? (FF_THREAD_SLICE | FF_THREAD_FRAME) : FF_THREAD_SLICE;
	if (target_v_id == AV_CODEC_ID_MJPEG || target_v_id == AV_CODEC_ID_MPEG4)
	{
		v_enc->flags |= AV_CODEC_FLAG_QSCALE;
		v_enc->global_quality = FF_QP2LAMBDA * clamped_q;
		v_enc->qmin = clamped_q;
		v_enc->qmax = clamped_q;
		v_enc->strict_std_compliance = FF_COMPLIANCE_UNOFFICIAL;
	}
	if (out_fmt->oformat->flags & AVFMT_GLOBALHEADER)
	{
		v_enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	}
	if (avcodec_open2(v_enc, v_enc_codec, NULL) < 0)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to open AVI video encoder.");
		goto cleanup;
	}
	avcodec_parameters_from_context(out_v_st->codecpar, v_enc);
	out_v_st->time_base = v_enc->time_base;
	out_v_st->avg_frame_rate = fps;

	int out_a_rate = 48000;
	int out_a_ch = 2;
	if (a_idx >= 0 && a_dec != NULL)
	{
		const AVCodec *a_enc_codec = avcodec_find_encoder(AV_CODEC_ID_PCM_S16LE);
		if (a_enc_codec != NULL)
		{
			int in_a_rate = (a_dec->sample_rate > 0) ? a_dec->sample_rate : 37800;
			out_a_rate = (audio_sample_rate >= 8000 && audio_sample_rate <= 96000) ? audio_sample_rate : in_a_rate;
			out_a_ch = (a_dec->ch_layout.nb_channels > 0 && a_dec->ch_layout.nb_channels <= 2) ? a_dec->ch_layout.nb_channels : 2;
			out_a_st = avformat_new_stream(out_fmt, NULL);
			a_enc = avcodec_alloc_context3(a_enc_codec);
			if (out_a_st != NULL && a_enc != NULL)
			{
				a_enc->sample_rate = out_a_rate;
				a_enc->sample_fmt = AV_SAMPLE_FMT_S16;
				av_channel_layout_default(&a_enc->ch_layout, out_a_ch);
				a_enc->time_base = (AVRational){ 1, out_a_rate };
				swr = create_hq_swr(in_a_rate, out_a_ch, a_dec->sample_fmt, out_a_rate, out_a_ch, AV_SAMPLE_FMT_S16);
				if (swr != NULL && avcodec_open2(a_enc, a_enc_codec, NULL) >= 0)
				{
					avcodec_parameters_from_context(out_a_st->codecpar, a_enc);
					out_a_st->time_base = a_enc->time_base;
				}
				else
				{
					avcodec_free_context(&a_enc);
					swr_free(&swr);
					a_idx = -1;
				}
			}
		}
	}

	if (!(out_fmt->oformat->flags & AVFMT_NOFILE) && avio_open(&out_fmt->pb, output_path, AVIO_FLAG_WRITE) < 0)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to open AVI output.");
		status = PSXAVENC_ERR_OUTPUT;
		goto cleanup;
	}
	if (avformat_write_header(out_fmt, NULL) < 0)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to write AVI header.");
		status = PSXAVENC_ERR_OUTPUT;
		goto cleanup;
	}

	in_pkt = av_packet_alloc();
	out_pkt = av_packet_alloc();
	dec_frame = av_frame_alloc();
	enc_v_frame = av_frame_alloc();
	enc_a_frame = av_frame_alloc();
	if (!in_pkt || !out_pkt || !dec_frame || !enc_v_frame || !enc_a_frame) { status = PSXAVENC_ERR_ALLOC; goto cleanup; }

	enc_v_frame->format = v_enc->pix_fmt;
	enc_v_frame->width = v_enc->width;
	enc_v_frame->height = v_enc->height;
	if (av_frame_get_buffer(enc_v_frame, 32) < 0) { status = PSXAVENC_ERR_ALLOC; goto cleanup; }

	int64_t video_frames_encoded = 0;
	int64_t audio_samples_encoded = 0;
	int64_t bytes_written = 0;
	int64_t start_ms = psxavenc_monotonic_ms();
	int64_t last_cb_ms = 0;
	int64_t total_input_bytes = avio_size(in_fmt->pb);
	int64_t total_duration_us = (in_fmt->duration > 0) ? in_fmt->duration : -1;
	int last_src_w = -1, last_src_h = -1, last_src_fmt = -1;
	bool have_start_pts = false;
	int64_t first_v_pts = 0;

	while (av_read_frame(in_fmt, in_pkt) >= 0)
	{
		if (conv_cancelled(cancel_flag)) { av_packet_unref(in_pkt); status = PSXAVENC_ERR_CANCELLED; goto cleanup; }

		if (in_pkt->stream_index == v_idx)
		{
			if (avcodec_send_packet(v_dec, in_pkt) >= 0)
			{
				while (avcodec_receive_frame(v_dec, dec_frame) == 0)
				{
					int64_t raw_ts = (dec_frame->best_effort_timestamp != AV_NOPTS_VALUE)
						? dec_frame->best_effort_timestamp
						: dec_frame->pts;
					if (!have_start_pts && raw_ts != AV_NOPTS_VALUE)
					{
						have_start_pts = true;
						first_v_pts = raw_ts;
					}
					bool should_skip = false;
					int dup_count = 0;
					if (have_start_pts && raw_ts != AV_NOPTS_VALUE && in_v_st->time_base.den > 0)
					{
						double sec = (double)(raw_ts - first_v_pts) * av_q2d(in_v_st->time_base);
						double target_idx = sec * av_q2d(fps);
						if (video_frames_encoded > 0 && target_idx < (double)video_frames_encoded - 0.5)
						{
							should_skip = true;
						}
						else if (target_idx > (double)video_frames_encoded + 0.5)
						{
							dup_count = (int)floor((target_idx - (double)video_frames_encoded) + 0.5);
							if (dup_count > 30) dup_count = 30;
						}
					}

					if (!should_skip)
					{
						if (sws == NULL || last_src_w != dec_frame->width || last_src_h != dec_frame->height || last_src_fmt != dec_frame->format)
						{
							if (sws != NULL) sws_freeContext(sws);
							sws = sws_getContext(dec_frame->width, dec_frame->height, (enum AVPixelFormat)dec_frame->format,
								v_enc->width, v_enc->height, v_enc->pix_fmt, SWS_FAST_BILINEAR, NULL, NULL, NULL);
							last_src_w = dec_frame->width; last_src_h = dec_frame->height; last_src_fmt = dec_frame->format;
						}
						if (sws != NULL && av_frame_make_writable(enc_v_frame) >= 0)
						{
							sws_scale(sws, (const uint8_t *const *)dec_frame->data, dec_frame->linesize, 0, dec_frame->height,
								enc_v_frame->data, enc_v_frame->linesize);
							for (int d = 0; d <= dup_count; d++)
							{
								enc_v_frame->pts = video_frames_encoded;
								enc_v_frame->quality = v_enc->global_quality;
								enc_v_frame->pict_type = AV_PICTURE_TYPE_NONE;
								if (flush_encoder_to_muxer(v_enc, out_v_st, out_fmt, out_pkt, enc_v_frame, &bytes_written) < 0)
								{
									av_frame_unref(dec_frame); av_packet_unref(in_pkt); goto cleanup;
								}
								video_frames_encoded++;
							}
						}
					}
					av_frame_unref(dec_frame);
				}
			}
		}
		else if (a_idx >= 0 && in_pkt->stream_index == a_idx && a_dec != NULL && a_enc != NULL && swr != NULL)
		{
			if (avcodec_send_packet(a_dec, in_pkt) >= 0)
			{
				while (avcodec_receive_frame(a_dec, dec_frame) == 0)
				{
					int dst_nb = (int)av_rescale_rnd(
						swr_get_delay(swr, a_dec->sample_rate > 0 ? a_dec->sample_rate : out_a_rate) + dec_frame->nb_samples,
						out_a_rate, a_dec->sample_rate > 0 ? a_dec->sample_rate : out_a_rate, AV_ROUND_UP);
					if (dst_nb > enc_a_cap)
					{
						av_frame_unref(enc_a_frame);
						enc_a_frame->format = AV_SAMPLE_FMT_S16;
						enc_a_frame->sample_rate = out_a_rate;
						enc_a_frame->nb_samples = dst_nb + 1024;
						av_channel_layout_copy(&enc_a_frame->ch_layout, &a_enc->ch_layout);
						if (av_frame_get_buffer(enc_a_frame, 0) >= 0) enc_a_cap = enc_a_frame->nb_samples;
					}
					if (enc_a_cap >= dst_nb && av_frame_make_writable(enc_a_frame) >= 0)
					{
						int conv = swr_convert(swr, enc_a_frame->extended_data, dst_nb,
							(const uint8_t **)dec_frame->extended_data, dec_frame->nb_samples);
						if (conv > 0)
						{
							enc_a_frame->nb_samples = conv;
							enc_a_frame->pts = audio_samples_encoded;
							audio_samples_encoded += conv;
							flush_encoder_to_muxer(a_enc, out_a_st, out_fmt, out_pkt, enc_a_frame, &bytes_written);
						}
					}
					av_frame_unref(dec_frame);
				}
			}
		}
		av_packet_unref(in_pkt);

		int64_t now_ms = psxavenc_monotonic_ms();
		if (progress_cb != NULL && (now_ms - last_cb_ms >= 66))
		{
			last_cb_ms = now_ms;
			int64_t cur_pos = avio_tell(in_fmt->pb);
			float pct = (total_input_bytes > 0 && cur_pos >= 0) ? (float)((double)cur_pos * 100.0 / (double)total_input_bytes) : -1.0f;
			if (pct > 99.5f) pct = 99.5f;
			double vid_sec = (double)video_frames_encoded / av_q2d(fps);
			double elapsed_sec = (now_ms > start_ms) ? ((double)(now_ms - start_ms) / 1000.0) : 0.001;
			progress_cb(video_frames_encoded, 0, (int64_t)(vid_sec * 1000000.0), total_duration_us, bytes_written, pct, (double)clamped_q, vid_sec / elapsed_sec, user_data);
		}
	}

	// Flush delayed frames from video decoder before flushing video encoder
	if (avcodec_send_packet(v_dec, NULL) >= 0)
	{
		while (avcodec_receive_frame(v_dec, dec_frame) == 0)
		{
			if (sws != NULL && av_frame_make_writable(enc_v_frame) >= 0)
			{
				sws_scale(sws, (const uint8_t *const *)dec_frame->data, dec_frame->linesize, 0, dec_frame->height,
					enc_v_frame->data, enc_v_frame->linesize);
				enc_v_frame->pts = video_frames_encoded;
				enc_v_frame->quality = v_enc->global_quality;
				enc_v_frame->pict_type = AV_PICTURE_TYPE_NONE;
				if (flush_encoder_to_muxer(v_enc, out_v_st, out_fmt, out_pkt, enc_v_frame, &bytes_written) >= 0)
				{
					video_frames_encoded++;
				}
			}
			av_frame_unref(dec_frame);
		}
	}

	flush_encoder_to_muxer(v_enc, out_v_st, out_fmt, out_pkt, NULL, &bytes_written);
	if (a_enc != NULL && out_a_st != NULL) flush_encoder_to_muxer(a_enc, out_a_st, out_fmt, out_pkt, NULL, &bytes_written);
	av_write_trailer(out_fmt);
	status = (video_frames_encoded > 0) ? PSXAVENC_OK : PSXAVENC_ERR_INPUT;

	if (status == PSXAVENC_OK && progress_cb != NULL)
	{
		double vid_sec = (double)video_frames_encoded / av_q2d(fps);
		int64_t final_bytes = (out_fmt->pb != NULL) ? avio_tell(out_fmt->pb) : bytes_written;
		double elapsed_sec = (psxavenc_monotonic_ms() > start_ms) ? ((double)(psxavenc_monotonic_ms() - start_ms) / 1000.0) : 0.001;
		progress_cb(video_frames_encoded, video_frames_encoded, (int64_t)(vid_sec * 1000000.0), (int64_t)(vid_sec * 1000000.0),
			final_bytes > 0 ? final_bytes : bytes_written, 100.0f, (double)clamped_q, vid_sec / elapsed_sec, user_data);
	}

cleanup:
	if (enc_a_frame) av_frame_free(&enc_a_frame);
	if (enc_v_frame) av_frame_free(&enc_v_frame);
	if (dec_frame) av_frame_free(&dec_frame);
	if (out_pkt) av_packet_free(&out_pkt);
	if (in_pkt) av_packet_free(&in_pkt);
	if (swr) swr_free(&swr);
	if (sws) sws_freeContext(sws);
	if (a_enc) avcodec_free_context(&a_enc);
	if (v_enc) avcodec_free_context(&v_enc);
	if (a_dec) avcodec_free_context(&a_dec);
	if (v_dec) avcodec_free_context(&v_dec);
	if (out_fmt)
	{
		if (!(out_fmt->oformat->flags & AVFMT_NOFILE) && out_fmt->pb) avio_closep(&out_fmt->pb);
		avformat_free_context(out_fmt);
	}
	if (in_fmt) avformat_close_input(&in_fmt);
	return status;
}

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
)
{
	if (input_path == NULL || output_path == NULL)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Missing input or output path.");
		return PSXAVENC_ERR_ARGS;
	}

	FILE *fp = fopen(input_path, "rb");
	if (fp == NULL)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Unable to open input .STR file: %s", strerror(errno));
		return PSXAVENC_ERR_INPUT;
	}
	setvbuf(fp, NULL, _IOFBF, CONV_IO_BUF_SIZE);

	if (fseeko(fp, 0, SEEK_END) != 0)
	{
		fclose(fp);
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to determine .STR file size.");
		return PSXAVENC_ERR_INPUT;
	}
	int64_t raw_file_size = ftello(fp);

	int64_t data_offset = 0;
	int64_t data_size = raw_file_size;
	bool has_riff = false;
	int sector_size = probe_cdxa_layout(fp, raw_file_size, &data_offset, &data_size, &has_riff);

	if (sector_size == 0)
	{
		fclose(fp);
		conv_log(log_cb, user_data, PSXAVENC_LOG_INFO,
			"Input is not raw CD-XA sectors; decoding via FFmpeg container -> AVI.");
		return convert_generic_video_to_avi_ffmpeg(
			input_path, output_path, video_codec_mode, quality, include_audio,
			override_fps, audio_sample_rate, cancel_flag, log_cb, progress_cb,
			user_data, err_buf, err_buf_size
		);
	}

	int64_t total_sectors = data_size / sector_size;
	int subhdr_offset = (sector_size == 2352) ? 16 : 0;
	int payload_offset = subhdr_offset + 8;

	// Fast single-pass header pre-scan: finds exact dimensions, frame count, audio spec, and true FPS
	str_prescan_info_t scan;
	prescan_str_stream(fp, data_offset, sector_size, total_sectors, cancel_flag, &scan);

	if (conv_cancelled(cancel_flag))
	{
		fclose(fp);
		return PSXAVENC_ERR_CANCELLED;
	}

	if (!scan.found_video)
	{
		fclose(fp);
		conv_set_err(err_buf, err_buf_size, log_cb, user_data,
			"No PlayStation MDEC video sectors found in this file. For audio-only .XA files, use XA -> WAV mode.");
		return PSXAVENC_ERR_INPUT;
	}

	int status = PSXAVENC_ERR_ENCODE;
	AVFormatContext *out_fmt = NULL;
	AVCodecContext *v_dec = NULL;
	AVCodecContext *v_enc = NULL;
	AVCodecContext *a_enc = NULL;
	AVStream *out_v_st = NULL;
	AVStream *out_a_st = NULL;
	struct SwsContext *sws = NULL;
	SwrContext *swr = NULL;
	AVPacket *in_pkt = NULL;
	AVPacket *out_pkt = NULL;
	AVFrame *dec_frame = NULL;
	AVFrame *enc_v_frame = NULL;
	AVFrame *enc_a_frame = NULL;
	uint8_t *mdec_buf = NULL;
	size_t mdec_buf_cap = 0;
	int enc_a_cap = 0;

	// Open FFmpeg MDEC hardware-compatible video decoder directly
	const AVCodec *v_dec_codec = avcodec_find_decoder(AV_CODEC_ID_MDEC);
	if (v_dec_codec == NULL)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "MDEC video decoder is not available in FFmpeg.");
		status = PSXAVENC_ERR_INPUT;
		goto cleanup;
	}

	v_dec = avcodec_alloc_context3(v_dec_codec);
	if (v_dec == NULL)
	{
		status = PSXAVENC_ERR_ALLOC;
		goto cleanup;
	}
	v_dec->width = scan.video_width;
	v_dec->height = scan.video_height;
	v_dec->coded_width = scan.video_width;
	v_dec->coded_height = scan.video_height;
	v_dec->thread_count = conv_phone_safe_threads();
	v_dec->thread_type = FF_THREAD_SLICE;
	if (avcodec_open2(v_dec, v_dec_codec, NULL) < 0)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to initialize MDEC video decoder (%dx%d).", scan.video_width, scan.video_height);
		status = PSXAVENC_ERR_INPUT;
		goto cleanup;
	}

	// Allocate AVI output muxer
	int ret = avformat_alloc_output_context2(&out_fmt, NULL, "avi", output_path);
	if (ret < 0 || out_fmt == NULL)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to allocate AVI output muxer.");
		status = PSXAVENC_ERR_OUTPUT;
		goto cleanup;
	}

	enum AVCodecID target_v_id = AV_CODEC_ID_MJPEG;
	enum AVPixelFormat target_pix_fmt = AV_PIX_FMT_YUVJ420P;
	const char *codec_label = "MJPEG";

	if (video_codec_mode == PSX_AVI_CODEC_MPEG4)
	{
		target_v_id = AV_CODEC_ID_MPEG4;
		target_pix_fmt = AV_PIX_FMT_YUV420P;
		codec_label = "MPEG-4";
	}
	else if (video_codec_mode == PSX_AVI_CODEC_FFV1)
	{
		target_v_id = AV_CODEC_ID_FFV1;
		target_pix_fmt = AV_PIX_FMT_YUV420P;
		codec_label = "FFV1 Lossless";
	}

	const AVCodec *v_enc_codec = avcodec_find_encoder(target_v_id);
	if (v_enc_codec == NULL)
	{
		v_enc_codec = avcodec_find_encoder(AV_CODEC_ID_MJPEG);
		target_v_id = AV_CODEC_ID_MJPEG;
		target_pix_fmt = AV_PIX_FMT_YUVJ420P;
		codec_label = "MJPEG";
	}
	if (v_enc_codec == NULL)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "No AVI video encoder available in FFmpeg.");
		status = PSXAVENC_ERR_ENCODE;
		goto cleanup;
	}

	AVRational fps = compute_str_fps(override_fps, &scan);
	av_reduce(&fps.num, &fps.den, fps.num, fps.den, 60000);
	if (fps.num <= 0 || fps.den <= 0)
	{
		fps = (AVRational){ 15, 1 };
	}
	int width = scan.video_width & ~1;
	int height = scan.video_height & ~1;
	int clamped_q = quality;
	if (clamped_q < 2) clamped_q = 2;
	if (clamped_q > 15) clamped_q = 15;

	out_v_st = avformat_new_stream(out_fmt, NULL);
	v_enc = avcodec_alloc_context3(v_enc_codec);
	if (out_v_st == NULL || v_enc == NULL)
	{
		status = PSXAVENC_ERR_ALLOC;
		goto cleanup;
	}

	v_enc->width = width;
	v_enc->height = height;
	v_enc->pix_fmt = target_pix_fmt;
	v_enc->time_base = av_inv_q(fps);
	v_enc->framerate = fps;
	v_enc->gop_size = (target_v_id == AV_CODEC_ID_MJPEG) ? 1 : 12;
	v_enc->max_b_frames = 0;
	v_enc->thread_count = conv_phone_safe_threads(); // Phone-safe threading keeps UI smooth
	v_enc->thread_type = (target_v_id == AV_CODEC_ID_FFV1) ? (FF_THREAD_SLICE | FF_THREAD_FRAME) : FF_THREAD_SLICE;

	AVDictionary *v_opts = NULL;
	if (target_v_id == AV_CODEC_ID_MJPEG || target_v_id == AV_CODEC_ID_MPEG4)
	{
		v_enc->flags |= AV_CODEC_FLAG_QSCALE;
		v_enc->global_quality = FF_QP2LAMBDA * clamped_q;
		v_enc->qmin = clamped_q;
		v_enc->qmax = clamped_q;
		v_enc->strict_std_compliance = FF_COMPLIANCE_UNOFFICIAL;
	}
	else if (target_v_id == AV_CODEC_ID_FFV1)
	{
		av_dict_set(&v_opts, "level", "3", 0);
		av_dict_set(&v_opts, "slices", "4", 0);
		av_dict_set(&v_opts, "slicecrc", "0", 0);
	}
	if (out_fmt->oformat->flags & AVFMT_GLOBALHEADER)
	{
		v_enc->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
	}

	ret = avcodec_open2(v_enc, v_enc_codec, &v_opts);
	av_dict_free(&v_opts);
	if (ret < 0)
	{
		char av_err[128];
		av_strerror(ret, av_err, sizeof(av_err));
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to open AVI video encoder (%s): %s", codec_label, av_err);
		status = PSXAVENC_ERR_ENCODE;
		goto cleanup;
	}

	avcodec_parameters_from_context(out_v_st->codecpar, v_enc);
	out_v_st->time_base = v_enc->time_base;
	out_v_st->avg_frame_rate = fps;

	// Setup HQ PCM_S16LE Audio stream inside AVI using our native CD-XA decoder + Kaiser-sinc resampler
	bool do_audio = (include_audio && scan.found_audio && scan.total_audio_sectors > 0);
	uint32_t out_a_rate = scan.audio_rate;
	if (do_audio)
	{
		const AVCodec *a_enc_codec = avcodec_find_encoder(AV_CODEC_ID_PCM_S16LE);
		if (a_enc_codec != NULL)
		{
			out_a_rate = (audio_sample_rate >= 8000 && audio_sample_rate <= 96000)
				? (uint32_t)audio_sample_rate
				: scan.audio_rate;

			out_a_st = avformat_new_stream(out_fmt, NULL);
			a_enc = avcodec_alloc_context3(a_enc_codec);
			if (out_a_st != NULL && a_enc != NULL)
			{
				a_enc->sample_rate = (int)out_a_rate;
				a_enc->sample_fmt = AV_SAMPLE_FMT_S16;
				av_channel_layout_default(&a_enc->ch_layout, scan.audio_channels);
				a_enc->time_base = (AVRational){ 1, (int)out_a_rate };

				bool swr_ok = true;
				if (out_a_rate != scan.audio_rate)
				{
					swr = create_hq_swr(
						(int)scan.audio_rate, scan.audio_channels, AV_SAMPLE_FMT_S16,
						(int)out_a_rate, scan.audio_channels, AV_SAMPLE_FMT_S16
					);
					swr_ok = (swr != NULL);
				}

				if (swr_ok && avcodec_open2(a_enc, a_enc_codec, NULL) >= 0)
				{
					avcodec_parameters_from_context(out_a_st->codecpar, a_enc);
					out_a_st->time_base = a_enc->time_base;
				}
				else
				{
					avcodec_free_context(&a_enc);
					swr_free(&swr);
					do_audio = false;
				}
			}
			else
			{
				do_audio = false;
			}
		}
		else
		{
			do_audio = false;
		}
	}

	if (!(out_fmt->oformat->flags & AVFMT_NOFILE))
	{
		ret = avio_open(&out_fmt->pb, output_path, AVIO_FLAG_WRITE);
		if (ret < 0)
		{
			char av_err[128];
			av_strerror(ret, av_err, sizeof(av_err));
			conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to open AVI output file: %s", av_err);
			status = PSXAVENC_ERR_OUTPUT;
			goto cleanup;
		}
	}

	ret = avformat_write_header(out_fmt, NULL);
	if (ret < 0)
	{
		char av_err[128];
		av_strerror(ret, av_err, sizeof(av_err));
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to write AVI header: %s", av_err);
		status = PSXAVENC_ERR_OUTPUT;
		goto cleanup;
	}

	in_pkt = av_packet_alloc();
	out_pkt = av_packet_alloc();
	dec_frame = av_frame_alloc();
	enc_v_frame = av_frame_alloc();
	enc_a_frame = av_frame_alloc();
	if (!in_pkt || !out_pkt || !dec_frame || !enc_v_frame || !enc_a_frame)
	{
		status = PSXAVENC_ERR_ALLOC;
		goto cleanup;
	}

	enc_v_frame->format = v_enc->pix_fmt;
	enc_v_frame->width = v_enc->width;
	enc_v_frame->height = v_enc->height;
	if (av_frame_get_buffer(enc_v_frame, 32) < 0)
	{
		status = PSXAVENC_ERR_ALLOC;
		goto cleanup;
	}

	size_t init_mdec_cap = (size_t)((scan.max_chunk_count > 0 ? scan.max_chunk_count : 16) * PSX_STR_CHUNK_PAYLOAD + AV_INPUT_BUFFER_PADDING_SIZE);
	mdec_buf = (uint8_t *)calloc(1, init_mdec_cap);
	if (mdec_buf == NULL)
	{
		status = PSXAVENC_ERR_ALLOC;
		goto cleanup;
	}
	mdec_buf_cap = init_mdec_cap;

	conv_log(log_cb, user_data, PSXAVENC_LOG_INFO,
		"Native STR demuxer: %dB%s (%lld sectors, %lld frames) | %dx%d @ %.2f fps (%s q=%d)",
		sector_size, has_riff ? " RIFF-CDXA" : "",
		(long long)total_sectors, (long long)scan.total_video_frames,
		width, height, av_q2d(fps), codec_label, clamped_q);
	if (do_audio)
	{
		conv_log(log_cb, user_data, PSXAVENC_LOG_INFO,
			"Audio track [File %d, Ch %d]: %u Hz %d-bit %s XA -> %u Hz 16-bit HQ PCM",
			scan.audio_file, scan.audio_channel,
			scan.audio_rate, scan.audio_bits8 ? 8 : 4,
			scan.audio_channels == 2 ? "Stereo" : "Mono",
			out_a_rate);
	}

	if (fseeko(fp, data_offset, SEEK_SET) != 0)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to rewind .STR stream for decoding.");
		status = PSXAVENC_ERR_INPUT;
		goto cleanup;
	}

	uint8_t sector[2352];
	int16_t pcm_buf[18 * 224];
	xa_chan_state_t left_st, right_st;
	memset(&left_st, 0, sizeof(left_st));
	memset(&right_st, 0, sizeof(right_st));

	int64_t video_frames_encoded = 0;
	int64_t audio_samples_encoded = 0;
	int64_t bytes_written = 0;
	int64_t start_ms = psxavenc_monotonic_ms();
	int64_t last_cb_ms = 0;
	int last_src_w = -1, last_src_h = -1, last_src_fmt = -1;

	uint32_t cur_frame_no = 0xFFFFFFFFu;
	uint16_t cur_chunk_cnt = 0;
	uint32_t cur_demuxed_size = 0;
	int cur_chunks_received = 0;
	int min_mdec_bytes = ((scan.video_width + 15) / 16) * ((scan.video_height + 15) / 16) * 3;
	double target_video_sec = (scan.total_video_frames > 0) ? ((double)scan.total_video_frames / av_q2d(fps)) : 0.0;
	int64_t max_audio_samples = (target_video_sec > 0.0)
		? (int64_t)llround((target_video_sec + 0.15) * (double)out_a_rate)
		: INT64_MAX;

	for (int64_t s = 0; s < total_sectors; s++)
	{
		if (conv_cancelled(cancel_flag))
		{
			status = PSXAVENC_ERR_CANCELLED;
			goto cleanup;
		}

		if (fread(sector, 1, (size_t)sector_size, fp) != (size_t)sector_size)
		{
			break;
		}

		const uint8_t *subhdr = sector + subhdr_offset;
		const uint8_t *payload = sector + payload_offset;

		if (do_audio && is_str_audio_sector(subhdr))
		{
			int fn = (int)subhdr[0];
			int cn = (int)(subhdr[1] & 0x1F);
			bool past_real_audio = (scan.last_nonzero_audio_sector_idx >= 0 && s > scan.last_nonzero_audio_sector_idx);
			if (fn == scan.audio_file && cn == scan.audio_channel && !past_real_audio && audio_samples_encoded < max_audio_samples)
			{
				uint8_t coding = subhdr[3];
				bool bits8 = (((coding >> 4) & 0x03) == 1);
				int total_samples = 0;
				for (int g = 0; g < 18; g++)
				{
					total_samples += decode_xa_group(
						payload + g * 128,
						scan.audio_channels == 2,
						bits8,
						&left_st,
						&right_st,
						pcm_buf + total_samples
					);
				}
				int nb_frames = total_samples / scan.audio_channels;
				if (scan.audio_emphasis)
				{
					apply_cdxa_deemphasis(pcm_buf, nb_frames, scan.audio_channels, scan.audio_rate, &left_st, &right_st);
				}
				if (max_audio_samples != INT64_MAX)
				{
					int64_t rem_out = max_audio_samples - audio_samples_encoded;
					int64_t max_in = (rem_out > 0 && out_a_rate > 0)
						? (int64_t)llround((double)rem_out * (double)scan.audio_rate / (double)out_a_rate)
						: 0;
					if (max_in <= 0)
					{
						nb_frames = 0;
					}
					else if ((int64_t)nb_frames > max_in)
					{
						nb_frames = (int)max_in;
					}
				}
				if (nb_frames > 0)
				{
					ret = mux_pcm_audio_samples(
						a_enc, out_a_st, out_fmt, out_pkt, enc_a_frame, &enc_a_cap,
						swr, scan.audio_rate, out_a_rate, scan.audio_channels,
						pcm_buf, nb_frames, &audio_samples_encoded, &bytes_written
					);
					if (ret < 0)
					{
						conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to mux HQ audio packet into AVI.");
						status = PSXAVENC_ERR_ENCODE;
						goto cleanup;
					}
				}
			}
		}
		else if (is_str_video_sector(subhdr, payload))
		{
			uint16_t chunk_idx = read_le16(payload + 4);
			uint16_t chunk_cnt = read_le16(payload + 6);
			uint32_t frame_no = read_le32(payload + 8);
			uint32_t demuxed_size = read_le32(payload + 12);

			if (chunk_cnt > 0 && chunk_idx < chunk_cnt)
			{
				if (frame_no != cur_frame_no)
				{
					cur_frame_no = frame_no;
					cur_chunk_cnt = chunk_cnt;
					cur_demuxed_size = demuxed_size;
					cur_chunks_received = 0;

					size_t needed = (size_t)chunk_cnt * PSX_STR_CHUNK_PAYLOAD + AV_INPUT_BUFFER_PADDING_SIZE;
					if (needed > mdec_buf_cap)
					{
						uint8_t *nb = (uint8_t *)realloc(mdec_buf, needed);
						if (nb == NULL)
						{
							status = PSXAVENC_ERR_ALLOC;
							goto cleanup;
						}
						mdec_buf = nb;
						mdec_buf_cap = needed;
					}
					memset(mdec_buf, 0, needed);
				}
				else if (demuxed_size > 0 && cur_demuxed_size == 0)
				{
					cur_demuxed_size = demuxed_size;
				}

				if (chunk_idx < cur_chunk_cnt)
				{
					memcpy(
						mdec_buf + (size_t)chunk_idx * PSX_STR_CHUNK_PAYLOAD,
						payload + 32,
						PSX_STR_CHUNK_PAYLOAD
					);
					cur_chunks_received++;
				}

				if (chunk_idx == cur_chunk_cnt - 1 && cur_chunks_received > 0)
				{
					size_t assembled_bytes = (size_t)cur_chunk_cnt * PSX_STR_CHUNK_PAYLOAD;
					memset(mdec_buf + assembled_bytes, 0, AV_INPUT_BUFFER_PADDING_SIZE);

					// Critical fix for psxavenc-hd (.STR files where demuxed_size at 0x0C is 0):
					// Use demuxed_size only if valid; otherwise pass full assembled_bytes to MDEC decoder.
					int pkt_size = (cur_demuxed_size >= (uint32_t)min_mdec_bytes && (size_t)cur_demuxed_size <= assembled_bytes)
						? (int)cur_demuxed_size
						: (int)assembled_bytes;

					ret = decode_and_mux_mdec_frame(
						v_dec, v_enc, out_v_st, out_fmt,
						&sws, &last_src_w, &last_src_h, &last_src_fmt,
						in_pkt, out_pkt, dec_frame, enc_v_frame,
						mdec_buf, pkt_size, &video_frames_encoded, &bytes_written
					);
					if (ret < 0)
					{
						conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to encode/mux AVI video frame.");
						status = PSXAVENC_ERR_ENCODE;
						goto cleanup;
					}
					cur_chunks_received = 0;
					cur_frame_no = 0xFFFFFFFFu;
				}
			}
		}

		int64_t now_ms = psxavenc_monotonic_ms();
		if (progress_cb != NULL && ((now_ms - last_cb_ms >= 66) || s == total_sectors - 1))
		{
			last_cb_ms = now_ms;
			float pct = (total_sectors > 0) ? (float)((double)(s + 1) * 100.0 / (double)total_sectors) : -1.0f;
			if (pct > 99.5f) pct = 99.5f;
			double vid_sec = (double)video_frames_encoded / av_q2d(fps);
			double elapsed_sec = (now_ms > start_ms) ? ((double)(now_ms - start_ms) / 1000.0) : 0.001;
			int64_t out_pos = (out_fmt->pb != NULL) ? avio_tell(out_fmt->pb) : bytes_written;
			progress_cb(
				video_frames_encoded,
				scan.total_video_frames,
				(int64_t)(vid_sec * 1000000.0),
				(scan.total_video_frames > 0) ? (int64_t)((double)scan.total_video_frames * 1000000.0 / av_q2d(fps)) : -1,
				out_pos > 0 ? out_pos : bytes_written,
				pct,
				(double)clamped_q,
				vid_sec / elapsed_sec,
				user_data
			);
		}
	}

	// Drain resampler tail & flush encoders cleanly
	if (do_audio && a_enc != NULL && out_a_st != NULL)
	{
		if (swr != NULL)
		{
			mux_pcm_audio_samples(
				a_enc, out_a_st, out_fmt, out_pkt, enc_a_frame, &enc_a_cap,
				swr, scan.audio_rate, out_a_rate, scan.audio_channels,
				NULL, 0, &audio_samples_encoded, &bytes_written
			);
		}
		flush_encoder_to_muxer(a_enc, out_a_st, out_fmt, out_pkt, NULL, &bytes_written);
	}
	flush_encoder_to_muxer(v_enc, out_v_st, out_fmt, out_pkt, NULL, &bytes_written);

	ret = av_write_trailer(out_fmt);
	if (ret < 0)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "Failed to finalize AVI index trailer.");
		status = PSXAVENC_ERR_OUTPUT;
		goto cleanup;
	}

	int64_t final_out_bytes = (out_fmt->pb != NULL) ? avio_tell(out_fmt->pb) : bytes_written;
	if (video_frames_encoded == 0)
	{
		conv_set_err(err_buf, err_buf_size, log_cb, user_data, "No decodable MDEC video frames were found in this .STR file.");
		status = PSXAVENC_ERR_INPUT;
		goto cleanup;
	}

	if (progress_cb != NULL)
	{
		double vid_sec = (double)video_frames_encoded / av_q2d(fps);
		double elapsed_sec = (psxavenc_monotonic_ms() > start_ms)
			? ((double)(psxavenc_monotonic_ms() - start_ms) / 1000.0)
			: 0.001;
		progress_cb(
			video_frames_encoded,
			video_frames_encoded,
			(int64_t)(vid_sec * 1000000.0),
			(int64_t)(vid_sec * 1000000.0),
			final_out_bytes > 0 ? final_out_bytes : bytes_written,
			100.0f,
			(double)clamped_q,
			vid_sec / elapsed_sec,
			user_data
		);
	}

	conv_log(log_cb, user_data, PSXAVENC_LOG_INFO,
		"STR -> AVI complete: %lld video frames (%.2f s @ %.2f fps), %lld bytes written.",
		(long long)video_frames_encoded,
		(double)video_frames_encoded / av_q2d(fps),
		av_q2d(fps),
		(long long)(final_out_bytes > 0 ? final_out_bytes : bytes_written));
	status = PSXAVENC_OK;

cleanup:
	if (mdec_buf != NULL) free(mdec_buf);
	if (enc_a_frame != NULL) av_frame_free(&enc_a_frame);
	if (enc_v_frame != NULL) av_frame_free(&enc_v_frame);
	if (dec_frame != NULL) av_frame_free(&dec_frame);
	if (out_pkt != NULL) av_packet_free(&out_pkt);
	if (in_pkt != NULL) av_packet_free(&in_pkt);
	if (swr != NULL) swr_free(&swr);
	if (sws != NULL) sws_freeContext(sws);
	if (a_enc != NULL) avcodec_free_context(&a_enc);
	if (v_enc != NULL) avcodec_free_context(&v_enc);
	if (v_dec != NULL) avcodec_free_context(&v_dec);
	if (out_fmt != NULL)
	{
		if (!(out_fmt->oformat->flags & AVFMT_NOFILE) && out_fmt->pb != NULL)
		{
			avio_closep(&out_fmt->pb);
		}
		avformat_free_context(out_fmt);
	}
	if (fp != NULL)
	{
		fclose(fp);
	}
	return status;
}
