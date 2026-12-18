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
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <libpsxav.h>
#include "args.h"
#include "decoding.h"
#include "filefmt.h"
#include "mdec.h"

static psx_audio_xa_settings_t args_to_libpsxav_xa_audio(const args_t *args) {
	psx_audio_xa_settings_t settings;

	settings.bits_per_sample = args->audio_bit_depth;
	settings.frequency = args->audio_frequency;
	settings.stereo = (args->audio_channels == 2);
	settings.file_number = args->audio_xa_file;
	settings.channel_number = args->audio_xa_channel;

	if (args->format == FORMAT_XACD || args->format == FORMAT_STRCD)
		settings.format = PSX_AUDIO_XA_FORMAT_XACD;
	else
		settings.format = PSX_AUDIO_XA_FORMAT_XA;

	return settings;
}

static void init_sector_buffer_video(const args_t *args, uint8_t *sector, int lba) {
	psx_cdrom_sector_xa_subheader_t *subheader = NULL;

	if (args->format == FORMAT_STRCD) {
		psx_cdrom_init_sector((psx_cdrom_sector_t *)sector, lba, PSX_CDROM_SECTOR_TYPE_MODE2_FORM1);
		subheader = ((psx_cdrom_sector_t *)sector)->mode2.subheader;
	} else if (args->format == FORMAT_STR) {
		subheader = (psx_cdrom_sector_xa_subheader_t *)sector;
	}

	if (subheader != NULL) {
		subheader->file = (uint8_t)args->audio_xa_file;
		subheader->channel = (uint8_t)(args->audio_xa_channel & PSX_CDROM_SECTOR_XA_CHANNEL_MASK);
		subheader->submode = PSX_CDROM_SECTOR_XA_SUBMODE_DATA | PSX_CDROM_SECTOR_XA_SUBMODE_RT;
		subheader->coding = 0;

		memcpy(subheader + 1, subheader, sizeof(psx_cdrom_sector_xa_subheader_t));
	}
}

#define VAG_HEADER_SIZE 0x30

static void write_vag_header(const args_t *args, int size_per_channel, uint8_t *header) {
	memset(header, 0, VAG_HEADER_SIZE);

	// Magic
	header[0x00] = 'V';
	header[0x01] = 'A';
	header[0x02] = 'G';
	header[0x03] = (args->format == FORMAT_VAGI) ? 'i' : 'p';

	// Version (big endian)
	header[0x04] = 0x00;
	header[0x05] = 0x00;
	header[0x06] = 0x00;
	header[0x07] = 0x20;

	// Interleave (little endian)
	if (args->format == FORMAT_VAGI) {
		header[0x08] = (uint8_t)args->audio_interleave;
		header[0x09] = (uint8_t)(args->audio_interleave >> 8);
		header[0x0A] = (uint8_t)(args->audio_interleave >> 16);
		header[0x0B] = (uint8_t)(args->audio_interleave >> 24);
	}

	// Length of data for each channel (big endian)
	header[0x0C] = (uint8_t)(size_per_channel >> 24);
	header[0x0D] = (uint8_t)(size_per_channel >> 16);
	header[0x0E] = (uint8_t)(size_per_channel >> 8);
	header[0x0F] = (uint8_t)size_per_channel;

	// Sample rate (big endian)
	header[0x10] = (uint8_t)(args->audio_frequency >> 24);
	header[0x11] = (uint8_t)(args->audio_frequency >> 16);
	header[0x12] = (uint8_t)(args->audio_frequency >> 8);
	header[0x13] = (uint8_t)args->audio_frequency;

	// Loop point in bytes (big endian, non-standard)
	if (args->format == FORMAT_VAGI && args->audio_loop_point >= 0) {
		int loop_start_block = (args->audio_loop_point * args->audio_frequency) / (PSX_AUDIO_SPU_SAMPLES_PER_BLOCK * 1000);

		if (!(args->flags & FLAG_SPU_NO_LEADING_DUMMY))
			loop_start_block++;

		int loop_point = loop_start_block * PSX_AUDIO_SPU_BLOCK_SIZE;
		header[0x14] = (uint8_t)(loop_point >> 24);
		header[0x15] = (uint8_t)(loop_point >> 16);
		header[0x16] = (uint8_t)(loop_point >> 8);
		header[0x17] = (uint8_t)loop_point;
	}

	// Number of channels (non-standard)
	header[0x1E] = (uint8_t)args->audio_channels;

	// Filename
	size_t name_offset = strlen(args->output_file);
	while (
		name_offset > 0 &&
		args->output_file[name_offset - 1] != '/' &&
		args->output_file[name_offset - 1] != '\\'
	)
		name_offset--;

	size_t copy_len = strlen(&args->output_file[name_offset]);
	if (copy_len > 16) copy_len = 16;
	memcpy(header + 0x20, &args->output_file[name_offset], copy_len);
}

static bool write_bytes_checked(const args_t *args, FILE *output, const void *buf, size_t len) {
	if (len == 0)
		return true;
	if (fwrite(buf, 1, len, output) != len) {
		psxavenc_set_error(args->runtime, PSXAVENC_ERR_OUTPUT, "Failed to write to output file");
		return false;
	}
	if (args->runtime != NULL)
		args->runtime->bytes_written += (int64_t)len;
	return true;
}

static double elapsed_seconds_from_runtime(const psxavenc_runtime_t *runtime, int64_t fallback_start_ms) {
	int64_t start_ms = (runtime != NULL && runtime->start_time_ms > 0) ? runtime->start_time_ms : fallback_start_ms;
	int64_t diff_ms = psxavenc_monotonic_ms() - start_ms;
	return (diff_ms > 0) ? ((double)diff_ms / 1000.0) : 0.001;
}

bool encode_file_xa(const args_t *args, decoder_t *decoder, FILE *output) {
	psx_audio_xa_settings_t xa_settings = args_to_libpsxav_xa_audio(args);
	int audio_samples_per_sector = (int)psx_audio_xa_get_samples_per_sector(xa_settings);

	psx_audio_encoder_state_t audio_state;
	memset(&audio_state, 0, sizeof(psx_audio_encoder_state_t));

	int64_t fallback_start_ms = psxavenc_monotonic_ms();
	int sector_count = 0;

	for (; ensure_av_data(decoder, audio_samples_per_sector * args->audio_channels, 0); sector_count++) {
		if (psxavenc_is_cancelled(args->runtime))
			return false;

		int samples_length = decoder->audio_sample_count / args->audio_channels;
		if (samples_length > audio_samples_per_sector)
			samples_length = audio_samples_per_sector;

		// Allocate 16 bytes ahead of sector so 2336-byte XA mode safely accesses sector - 16
		uint8_t sector_raw[16 + PSX_CDROM_SECTOR_SIZE];
		memset(sector_raw, 0, sizeof(sector_raw));
		uint8_t *sector = sector_raw + 16;

		int length = psx_audio_xa_encode(
			xa_settings,
			&audio_state,
			decoder->audio_samples,
			samples_length,
			sector_count,
			sector
		);

		bool is_final_sector = decoder->end_of_input &&
			(decoder->audio_sample_count <= samples_length * args->audio_channels);
		if (is_final_sector)
			psx_audio_xa_encode_finalize(xa_settings, sector, length);

		retire_av_data(decoder, samples_length * args->audio_channels, 0);
		if (!write_bytes_checked(args, output, sector, (size_t)length))
			return false;

		double elapsed_s = elapsed_seconds_from_runtime(args->runtime, fallback_start_ms);
		double pts_sec = (double)((int64_t)(sector_count + 1) * audio_samples_per_sector) / (double)args->audio_frequency;
		double speed = pts_sec / elapsed_s;
		int64_t pts_us = (int64_t)llround(pts_sec * 1000000.0);

		psxavenc_report_progress(args->runtime, sector_count + 1, pts_us, 0.0, speed, false);
	}

	if (psxavenc_is_cancelled(args->runtime))
		return false;
	return (args->runtime == NULL || args->runtime->error_code == PSXAVENC_OK);
}

bool encode_file_spu(const args_t *args, decoder_t *decoder, FILE *output) {
	psx_audio_encoder_channel_state_t audio_state;
	memset(&audio_state, 0, sizeof(psx_audio_encoder_channel_state_t));

	if (args->format == FORMAT_VAG)
		fseek(output, VAG_HEADER_SIZE, SEEK_SET);

	uint8_t block[PSX_AUDIO_SPU_BLOCK_SIZE];
	int block_count = 0;

	if (!(args->flags & FLAG_SPU_NO_LEADING_DUMMY)) {
		memset(block, 0, PSX_AUDIO_SPU_BLOCK_SIZE);
		if (!write_bytes_checked(args, output, block, PSX_AUDIO_SPU_BLOCK_SIZE))
			return false;
		block_count++;
	}

	int loop_start_block = -1;
	if (args->audio_loop_point >= 0) {
		loop_start_block = block_count + (int)(((int64_t)args->audio_loop_point * args->audio_frequency) / (PSX_AUDIO_SPU_SAMPLES_PER_BLOCK * 1000));
	}

	int64_t fallback_start_ms = psxavenc_monotonic_ms();

	for (; ensure_av_data(decoder, PSX_AUDIO_SPU_SAMPLES_PER_BLOCK, 0); block_count++) {
		if (psxavenc_is_cancelled(args->runtime))
			return false;

		int samples_length = decoder->audio_sample_count;
		if (samples_length > PSX_AUDIO_SPU_SAMPLES_PER_BLOCK)
			samples_length = PSX_AUDIO_SPU_SAMPLES_PER_BLOCK;

		int length = psx_audio_spu_encode(
			&audio_state,
			decoder->audio_samples,
			samples_length,
			1,
			block
		);

		bool is_final_block = decoder->end_of_input && (decoder->audio_sample_count <= samples_length);
		if (block_count == loop_start_block)
			block[1] |= PSX_AUDIO_SPU_LOOP_START;
		if ((args->flags & FLAG_SPU_ENABLE_LOOP) && is_final_block)
			block[1] |= PSX_AUDIO_SPU_LOOP_REPEAT;

		retire_av_data(decoder, samples_length, 0);
		if (!write_bytes_checked(args, output, block, (size_t)length))
			return false;

		double elapsed_s = elapsed_seconds_from_runtime(args->runtime, fallback_start_ms);
		double pts_sec = (double)((int64_t)(block_count + 1) * PSX_AUDIO_SPU_SAMPLES_PER_BLOCK) / (double)args->audio_frequency;
		double speed = pts_sec / elapsed_s;
		psxavenc_report_progress(args->runtime, block_count + 1, (int64_t)llround(pts_sec * 1000000.0), 0.0, speed, false);
	}

	if (psxavenc_is_cancelled(args->runtime))
		return false;
	if (args->runtime != NULL && args->runtime->error_code != PSXAVENC_OK)
		return false;

	if (!(args->flags & FLAG_SPU_ENABLE_LOOP)) {
		memset(block, 0, PSX_AUDIO_SPU_BLOCK_SIZE);
		block[1] = PSX_AUDIO_SPU_LOOP_TRAP;
		if (!write_bytes_checked(args, output, block, PSX_AUDIO_SPU_BLOCK_SIZE))
			return false;
		block_count++;
	}

	int overflow = (block_count * PSX_AUDIO_SPU_BLOCK_SIZE) % args->alignment;
	if (overflow) {
		int pad = args->alignment - overflow;
		for (int i = 0; i < pad; i++) {
			uint8_t zero = 0;
			if (!write_bytes_checked(args, output, &zero, 1))
				return false;
		}
	}

	if (args->format == FORMAT_VAG) {
		uint8_t header[VAG_HEADER_SIZE];
		write_vag_header(args, block_count * PSX_AUDIO_SPU_BLOCK_SIZE, header);
		fseek(output, 0, SEEK_SET);
		if (fwrite(header, VAG_HEADER_SIZE, 1, output) != 1) {
			psxavenc_set_error(args->runtime, PSXAVENC_ERR_OUTPUT, "Failed to write VAG header");
			return false;
		}
		if (args->runtime != NULL)
			args->runtime->bytes_written += VAG_HEADER_SIZE;
	}

	return true;
}

bool encode_file_spui(const args_t *args, decoder_t *decoder, FILE *output) {
	int audio_samples_per_chunk = (args->audio_interleave / PSX_AUDIO_SPU_BLOCK_SIZE) * PSX_AUDIO_SPU_SAMPLES_PER_BLOCK;
	int chunk_size = args->audio_interleave * args->audio_channels + args->alignment - 1;
	chunk_size -= chunk_size % args->alignment;

	int header_size = VAG_HEADER_SIZE + args->alignment - 1;
	header_size -= header_size % args->alignment;

	if (args->format == FORMAT_VAGI)
		fseek(output, header_size, SEEK_SET);
	else if (args->audio_loop_point >= 0 && !(args->flags & FLAG_QUIET))
		psxavenc_log(args->runtime, PSXAVENC_LOG_WARN, "Warning: ignoring loop point as there is no header to store it in");

	size_t audio_state_size = sizeof(psx_audio_encoder_channel_state_t) * (size_t)args->audio_channels;
	psx_audio_encoder_channel_state_t *audio_state = calloc(1, audio_state_size);
	uint8_t *chunk = malloc((size_t)chunk_size);
	if (audio_state == NULL || chunk == NULL) {
		free(audio_state);
		free(chunk);
		psxavenc_set_error(args->runtime, PSXAVENC_ERR_ALLOC, "Out of memory allocating SPU chunk buffer");
		return false;
	}

	int64_t fallback_start_ms = psxavenc_monotonic_ms();
	int chunk_count = 0;

	for (; ensure_av_data(decoder, audio_samples_per_chunk * args->audio_channels, 0); chunk_count++) {
		if (psxavenc_is_cancelled(args->runtime)) {
			free(audio_state);
			free(chunk);
			return false;
		}

		int samples_length = decoder->audio_sample_count / args->audio_channels;
		if (samples_length > audio_samples_per_chunk)
			samples_length = audio_samples_per_chunk;

		memset(chunk, 0, (size_t)chunk_size);
		uint8_t *chunk_ptr = chunk;

		if (chunk_count == 0 && !(args->flags & FLAG_SPU_NO_LEADING_DUMMY)) {
			chunk_ptr += PSX_AUDIO_SPU_BLOCK_SIZE;
			if (samples_length > PSX_AUDIO_SPU_SAMPLES_PER_BLOCK)
				samples_length -= PSX_AUDIO_SPU_SAMPLES_PER_BLOCK;
		}

		bool is_final_chunk = decoder->end_of_input &&
			(decoder->audio_sample_count <= samples_length * args->audio_channels);

		for (int ch = 0; ch < args->audio_channels; ch++, chunk_ptr += args->audio_interleave) {
			int length = psx_audio_spu_encode(
				audio_state + ch,
				decoder->audio_samples + ch,
				samples_length,
				args->audio_channels,
				chunk_ptr
			);

			if (length > 0) {
				uint8_t *last_block = chunk_ptr + length - PSX_AUDIO_SPU_BLOCK_SIZE;

				if (
					(args->flags & FLAG_SPU_ENABLE_LOOP) ||
					(is_final_chunk && args->audio_loop_point >= 0)
				) {
					last_block[1] = PSX_AUDIO_SPU_LOOP_REPEAT;
				} else if (is_final_chunk) {
					memset(last_block, 0, PSX_AUDIO_SPU_BLOCK_SIZE);
					last_block[1] = PSX_AUDIO_SPU_LOOP_TRAP;
				}
			}
		}

		retire_av_data(decoder, samples_length * args->audio_channels, 0);
		if (!write_bytes_checked(args, output, chunk, (size_t)chunk_size)) {
			free(audio_state);
			free(chunk);
			return false;
		}

		double elapsed_s = elapsed_seconds_from_runtime(args->runtime, fallback_start_ms);
		double pts_sec = (double)((int64_t)(chunk_count + 1) * audio_samples_per_chunk) / (double)args->audio_frequency;
		double speed = pts_sec / elapsed_s;
		psxavenc_report_progress(args->runtime, chunk_count + 1, (int64_t)llround(pts_sec * 1000000.0), 0.0, speed, false);
	}

	free(audio_state);
	free(chunk);

	if (psxavenc_is_cancelled(args->runtime))
		return false;
	if (args->runtime != NULL && args->runtime->error_code != PSXAVENC_OK)
		return false;

	if (args->format == FORMAT_VAGI) {
		uint8_t *header = calloc(1, (size_t)header_size);
		if (header == NULL) {
			psxavenc_set_error(args->runtime, PSXAVENC_ERR_ALLOC, "Out of memory allocating VAGi header");
			return false;
		}
		write_vag_header(args, chunk_count * args->audio_interleave, header);

		fseek(output, 0, SEEK_SET);
		bool hdr_ok = (fwrite(header, (size_t)header_size, 1, output) == 1);
		free(header);
		if (!hdr_ok) {
			psxavenc_set_error(args->runtime, PSXAVENC_ERR_OUTPUT, "Failed to write VAGi header");
			return false;
		}
		if (args->runtime != NULL)
			args->runtime->bytes_written += header_size;
	}

	return true;
}

bool encode_file_str(const args_t *args, decoder_t *decoder, FILE *output) {
	psx_audio_xa_settings_t xa_settings = args_to_libpsxav_xa_audio(args);
	int sector_size = (int)psx_audio_xa_get_buffer_size_per_sector(xa_settings);
	if (args->format == FORMAT_STRV)
		sector_size = 2048;

	int interleave;
	int audio_samples_per_sector;
	int video_sectors_per_block;

	if (decoder->state.audio_stream != NULL && args->format != FORMAT_STRV) {
		interleave = (int)psx_audio_xa_get_sector_interleave(xa_settings) * args->str_cd_speed;
		audio_samples_per_sector = (int)psx_audio_xa_get_samples_per_sector(xa_settings);
		video_sectors_per_block = interleave - 1;

		if (!(args->flags & FLAG_QUIET)) {
			psxavenc_log(args->runtime, PSXAVENC_LOG_INFO,
				"Interleave: %d/%d audio, %d/%d video",
				interleave - video_sectors_per_block,
				interleave,
				video_sectors_per_block,
				interleave);
		}
	} else {
		interleave = 1;
		audio_samples_per_sector = 0;
		video_sectors_per_block = 1;
	}

	psx_audio_encoder_state_t audio_state;
	memset(&audio_state, 0, sizeof(psx_audio_encoder_state_t));

	mdec_encoder_t encoder;
	if (!init_mdec_encoder(&encoder, args->video_codec, decoder->video_width, decoder->video_height, args->video_quality, args->video_tune, args->max_threads, args->runtime))
		return false;

	bool is_whole_frame_hd = (args->flags & FLAG_STR_WHOLE_FRAME) != 0;
	encoder.state.frame_block_base_overflow = (75 * args->str_cd_speed) * video_sectors_per_block * args->str_fps_den;
	encoder.state.frame_block_overflow_den = interleave * args->str_fps_num;
	double frame_size = (double)encoder.state.frame_block_base_overflow / (double)encoder.state.frame_block_overflow_den;

	int alloc_bytes;
	if (is_whole_frame_hd) {
		alloc_bytes = 4 * 1024 * 1024;
		encoder.state.whole_frame_hd = true;
		encoder.state.whole_frame_alloc_size = alloc_bytes;
		if (!(args->flags & FLAG_QUIET))
			psxavenc_log(args->runtime, PSXAVENC_LOG_INFO, "Whole-frame VBR HD mode active (unbounded frame sectors)");
	} else {
		int max_frame_sectors = (int)ceil(frame_size);
		if (max_frame_sectors < 1) max_frame_sectors = 1;
		alloc_bytes = 2016 * max_frame_sectors;
		if (!(args->flags & FLAG_QUIET))
			psxavenc_log(args->runtime, PSXAVENC_LOG_INFO, "Frame size budget: %.2f sectors", frame_size);
	}

	encoder.state.frame_output = malloc((size_t)alloc_bytes);
	if (encoder.state.frame_output == NULL) {
		destroy_mdec_encoder(&encoder);
		psxavenc_set_error(args->runtime, PSXAVENC_ERR_ALLOC, "Out of memory allocating MDEC frame buffer");
		return false;
	}
	encoder.state.frame_index = 0;
	encoder.state.frame_data_offset = 0;
	encoder.state.frame_max_size = 0;
	encoder.state.frame_block_overflow_num = 0;
	encoder.state.quant_scale_sum = 0;

	int video_frame_bytes = (decoder->video_width * decoder->video_height * 3) / 2;
	uint8_t *last_video_frame = malloc((size_t)video_frame_bytes);
	bool has_last_video_frame = false;

	int frames_needed = is_whole_frame_hd ? 2 : (int)ceil((double)video_sectors_per_block / frame_size);
	if (frames_needed < 2)
		frames_needed = 2;

	int64_t fallback_start_ms = psxavenc_monotonic_ms();
	int64_t audio_sectors_written = 0;
	bool audio_finished = (audio_samples_per_sector == 0 || decoder->state.audio_stream == NULL);
	int sector_count = 0;
	bool success = true;

	for (; ; sector_count++) {
		if (psxavenc_is_cancelled(args->runtime)) {
			success = false;
			break;
		}

		ensure_av_data(decoder, audio_finished ? 0 : (audio_samples_per_sector * args->audio_channels), frames_needed);
		if (args->runtime != NULL && args->runtime->error_code != PSXAVENC_OK) {
			success = false;
			break;
		}

		bool have_unfinished_frame = (encoder.state.frame_data_offset < encoder.state.frame_max_size);
		bool have_more_frames = (decoder->video_frame_count > 0);
		bool have_more_audio = (!audio_finished && decoder->audio_sample_count > 0);
		if (decoder->end_of_input && !have_unfinished_frame && !have_more_frames && (!is_whole_frame_hd || !have_more_audio))
			break;

		// Allocate 16 bytes ahead of sector so 2336-byte XA mode safely accesses sector - 16
		uint8_t sector_raw[16 + PSX_CDROM_SECTOR_SIZE];
		memset(sector_raw, 0, sizeof(sector_raw));
		uint8_t *sector = sector_raw + 16;

		bool is_video_sector;
		if (audio_samples_per_sector == 0 || (is_whole_frame_hd && audio_finished)) {
			is_video_sector = true;
		} else if (is_whole_frame_hd) {
			if (!have_unfinished_frame && !have_more_frames) {
				is_video_sector = false;
			} else {
				double audio_pts = (args->audio_frequency > 0)
					? ((double)audio_sectors_written * (double)audio_samples_per_sector / (double)args->audio_frequency)
					: 0.0;
				double frame_pts = (args->str_fps_num > 0)
					? ((double)encoder.state.frame_index * (double)args->str_fps_den / (double)args->str_fps_num)
					: 0.0;
				bool slot = (args->flags & FLAG_STR_TRAILING_AUDIO)
					? ((sector_count % interleave) >= video_sectors_per_block)
					: ((sector_count % interleave) == 0);

				if (have_more_audio && !have_unfinished_frame && (audio_pts + 0.001 < frame_pts))
					is_video_sector = false;
				else if (have_more_audio && slot && (audio_pts <= frame_pts + 0.02))
					is_video_sector = false;
				else
					is_video_sector = true;
			}
		} else if (args->flags & FLAG_STR_TRAILING_AUDIO) {
			is_video_sector = (sector_count % interleave) < video_sectors_per_block;
		} else {
			is_video_sector = (sector_count % interleave) > 0;
		}

		if (is_video_sector) {
			if (!have_unfinished_frame && decoder->video_frame_count == 0) {
				// Input ended while waiting for remaining audio in CBR mode; hold last frame cleanly
				if (!has_last_video_frame)
					break;
				init_sector_buffer_video(args, sector, sector_count);
				int used = encode_sector_str(&encoder, args->format, (uint16_t)args->str_video_id, last_video_frame, sector);
				if (used < 0) {
					success = false;
					break;
				}
			} else {
				const uint8_t *src_frames = decoder->video_frames;
				if (decoder->video_frame_count > 0 && last_video_frame != NULL) {
					int last_idx = decoder->video_frame_count - 1;
					memcpy(last_video_frame, decoder->video_frames + (size_t)last_idx * (size_t)video_frame_bytes, (size_t)video_frame_bytes);
					has_last_video_frame = true;
				} else if (src_frames == NULL && has_last_video_frame) {
					src_frames = last_video_frame;
				}

				init_sector_buffer_video(args, sector, sector_count);
				int frames_used = encode_sector_str(
					&encoder,
					args->format,
					(uint16_t)args->str_video_id,
					src_frames,
					sector
				);
				if (frames_used < 0) {
					success = false;
					break;
				}

				if (frames_used > 0)
					retire_av_data(decoder, 0, frames_used);
			}

			if (args->format == FORMAT_STRCD)
				psx_cdrom_calculate_checksums((psx_cdrom_sector_t *)sector, PSX_CDROM_SECTOR_TYPE_MODE2_FORM1);
		} else {
			int samples_length = decoder->audio_sample_count / args->audio_channels;
			if (samples_length > audio_samples_per_sector)
				samples_length = audio_samples_per_sector;

			static const int16_t zero_silence[16] = { 0 };
			const int16_t *audio_ptr = (samples_length > 0 && decoder->audio_samples != NULL) ? decoder->audio_samples : zero_silence;

			int length = psx_audio_xa_encode(
				xa_settings,
				&audio_state,
				audio_ptr,
				samples_length,
				sector_count,
				sector
			);

			bool audio_exhausted = (decoder->end_of_input || decoder->state.audio_eof) &&
				(decoder->audio_sample_count <= samples_length * args->audio_channels);
			bool is_final_audio = is_whole_frame_hd
				? audio_exhausted
				: (decoder->end_of_input && audio_exhausted &&
					(decoder->video_frame_count == 0) &&
					(encoder.state.frame_data_offset >= encoder.state.frame_max_size));
			if (is_final_audio && !audio_finished) {
				psx_audio_xa_encode_finalize(xa_settings, sector, length);
				if (is_whole_frame_hd)
					audio_finished = true;
			}

			if (samples_length > 0)
				retire_av_data(decoder, samples_length * args->audio_channels, 0);
			audio_sectors_written++;
		}

		if (!write_bytes_checked(args, output, sector, (size_t)sector_size)) {
			success = false;
			break;
		}

		if (encoder.state.frame_index > 0) {
			double elapsed_s = elapsed_seconds_from_runtime(args->runtime, fallback_start_ms);
			double avg_q = (double)encoder.state.quant_scale_sum / (double)encoder.state.frame_index;
			double pts_sec = (double)(encoder.state.frame_index * args->str_fps_den) / (double)args->str_fps_num;
			double speed = pts_sec / elapsed_s;
			int64_t pts_us = (int64_t)llround(pts_sec * 1000000.0);

			psxavenc_report_progress(args->runtime, encoder.state.frame_index, pts_us, avg_q, speed, false);
		}
	}

	free(last_video_frame);
	free(encoder.state.frame_output);
	destroy_mdec_encoder(&encoder);
	return success;
}

bool encode_file_strspu(const args_t *args, decoder_t *decoder, FILE *output) {
	(void)decoder;
	(void)output;
	psxavenc_set_error(args->runtime, PSXAVENC_ERR_ARGS, "Format 'strspu' is not supported");
	return false;
}

bool encode_file_sbs(const args_t *args, decoder_t *decoder, FILE *output) {
	mdec_encoder_t encoder;
	if (!init_mdec_encoder(&encoder, args->video_codec, decoder->video_width, decoder->video_height, args->video_quality, args->video_tune, args->max_threads, args->runtime))
		return false;

	bool is_whole_frame_hd = (args->flags & FLAG_STR_WHOLE_FRAME) != 0;
	int alloc_size = is_whole_frame_hd
		? ((args->alignment > (2 * 1024 * 1024)) ? args->alignment : (2 * 1024 * 1024))
		: args->alignment;

	encoder.state.frame_output = malloc((size_t)alloc_size);
	if (encoder.state.frame_output == NULL) {
		destroy_mdec_encoder(&encoder);
		psxavenc_set_error(args->runtime, PSXAVENC_ERR_ALLOC, "Out of memory allocating SBS frame buffer");
		return false;
	}
	encoder.state.whole_frame_hd = is_whole_frame_hd;
	encoder.state.whole_frame_alloc_size = alloc_size;
	encoder.state.frame_data_offset = 0;
	encoder.state.frame_max_size = alloc_size;
	encoder.state.quant_scale_sum = 0;

	int64_t fallback_start_ms = psxavenc_monotonic_ms();
	bool success = true;

	for (int j = 0; ensure_av_data(decoder, 0, 1); j++) {
		if (psxavenc_is_cancelled(args->runtime)) {
			success = false;
			break;
		}

		encoder.state.frame_index = j + 1;
		if (!encode_frame_bs(&encoder, decoder->video_frames)) {
			success = false;
			break;
		}

		retire_av_data(decoder, 0, 1);
		size_t write_len = is_whole_frame_hd ? (size_t)encoder.state.bytes_used : (size_t)args->alignment;
		if (!is_whole_frame_hd && encoder.state.bytes_used < args->alignment) {
			memset(encoder.state.frame_output + encoder.state.bytes_used, 0, (size_t)(args->alignment - encoder.state.bytes_used));
		}
		if (!write_bytes_checked(args, output, encoder.state.frame_output, write_len)) {
			success = false;
			break;
		}

		double elapsed_s = elapsed_seconds_from_runtime(args->runtime, fallback_start_ms);
		double avg_q = (double)encoder.state.quant_scale_sum / (double)(j + 1);
		double pts_sec = (double)((j + 1) * args->str_fps_den) / (double)args->str_fps_num;
		double speed = pts_sec / elapsed_s;
		int64_t pts_us = (int64_t)llround(pts_sec * 1000000.0);

		psxavenc_report_progress(args->runtime, j + 1, pts_us, avg_q, speed, false);
	}

	if (psxavenc_is_cancelled(args->runtime))
		success = false;
	if (args->runtime != NULL && args->runtime->error_code != PSXAVENC_OK)
		success = false;

	free(encoder.state.frame_output);
	destroy_mdec_encoder(&encoder);
	return success;
}
