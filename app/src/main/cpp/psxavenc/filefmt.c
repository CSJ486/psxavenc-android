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
#include "libpsxav.h"

#define VAG_HEADER_SIZE 0x30

static time_t get_elapsed_time(settings_t *settings)
{
	if (!settings->show_progress)
	{
		return 0;
	}
	time_t t = time(NULL) - settings->start_time;
	if (t <= settings->last_progress_update)
	{
		return 0;
	}
	settings->last_progress_update = t;
	return t;
}

static double elapsed_seconds_precise(const settings_t *settings)
{
	int64_t elapsed_ms = psxavenc_monotonic_ms() - settings->start_time_ms;
	return (elapsed_ms > 0) ? ((double)elapsed_ms / 1000.0) : 0.001;
}

static bool write_output_bytes(settings_t *settings, FILE *output, const void *buf, size_t size)
{
	if (size == 0)
	{
		return true;
	}
	if (fwrite(buf, size, 1, output) != 1)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_OUTPUT, "Failed to write %zu bytes to output file", size);
		return false;
	}
	settings->bytes_written += (int64_t)size;
	return true;
}

static psx_audio_xa_settings_t settings_to_libpsxav_xa_audio(settings_t *settings)
{
	psx_audio_xa_settings_t new_settings;
	new_settings.bits_per_sample = settings->bits_per_sample;
	new_settings.frequency = settings->frequency;
	new_settings.stereo = settings->channels == 2;
	new_settings.file_number = settings->file_number;
	new_settings.channel_number = settings->channel_number;

	switch (settings->format)
	{
	case FORMAT_XA:
	case FORMAT_STR:
	case FORMAT_STR2:
		new_settings.format = PSX_AUDIO_XA_FORMAT_XA;
		break;
	default:
		new_settings.format = PSX_AUDIO_XA_FORMAT_XACD;
		break;
	}

	return new_settings;
}

void write_vag_header(int size_per_channel, uint8_t *header, settings_t *settings)
{
	memset(header, 0, VAG_HEADER_SIZE);

	// Magic
	header[0x00] = 'V';
	header[0x01] = 'A';
	header[0x02] = 'G';
	header[0x03] = (settings->format == FORMAT_VAGI) ? 'i' : 'p';

	// Version (big-endian)
	header[0x04] = 0x00;
	header[0x05] = 0x00;
	header[0x06] = 0x00;
	header[0x07] = 0x20;

	// Interleave (little-endian)
	if (settings->format == FORMAT_VAGI)
	{
		header[0x08] = (uint8_t)settings->interleave;
		header[0x09] = (uint8_t)(settings->interleave >> 8);
		header[0x0a] = (uint8_t)(settings->interleave >> 16);
		header[0x0b] = (uint8_t)(settings->interleave >> 24);
	}

	// Length of data for each channel (big-endian)
	header[0x0c] = (uint8_t)(size_per_channel >> 24);
	header[0x0d] = (uint8_t)(size_per_channel >> 16);
	header[0x0e] = (uint8_t)(size_per_channel >> 8);
	header[0x0f] = (uint8_t)size_per_channel;

	// Sample rate (big-endian)
	header[0x10] = (uint8_t)(settings->frequency >> 24);
	header[0x11] = (uint8_t)(settings->frequency >> 16);
	header[0x12] = (uint8_t)(settings->frequency >> 8);
	header[0x13] = (uint8_t)settings->frequency;

	// Loop point in bytes (big endian, extended VAGi header)
	if (settings->format == FORMAT_VAGI && settings->loop_point_ms >= 0)
	{
		int loop_start_block = (int)(((int64_t)settings->loop_point_ms * (int64_t)settings->frequency) / ((int64_t)PSX_AUDIO_SPU_SAMPLES_PER_BLOCK * 1000LL));
		if (!settings->no_leading_dummy)
		{
			loop_start_block++;
		}
		int loop_point = loop_start_block * PSX_AUDIO_SPU_BLOCK_SIZE;
		header[0x14] = (uint8_t)(loop_point >> 24);
		header[0x15] = (uint8_t)(loop_point >> 16);
		header[0x16] = (uint8_t)(loop_point >> 8);
		header[0x17] = (uint8_t)loop_point;
	}

	// Number of channels (extended header)
	header[0x1e] = (uint8_t)settings->channels;
	header[0x1f] = 0x00;

	// Filename (up to 16 bytes, non-terminated if 16 chars per VAG spec)
	if (settings->output_path != NULL)
	{
		size_t name_offset = strlen(settings->output_path);
		while (
			name_offset > 0 &&
			settings->output_path[name_offset - 1] != '/' &&
			settings->output_path[name_offset - 1] != '\\'
		)
		{
			name_offset--;
		}
		strncpy((char *)(header + 0x20), &settings->output_path[name_offset], 16);
	}
}

bool encode_file_spu(settings_t *settings, FILE *output)
{
	psx_audio_encoder_channel_state_t audio_state;
	int audio_samples_per_block = PSX_AUDIO_SPU_SAMPLES_PER_BLOCK;
	int block_size = PSX_AUDIO_SPU_BLOCK_SIZE;
	uint8_t buffer[PSX_AUDIO_SPU_BLOCK_SIZE];
	int block_count = 0;
	int64_t samples_encoded = 0;

	memset(&audio_state, 0, sizeof(psx_audio_encoder_channel_state_t));

	if (settings->format == FORMAT_VAG)
	{
		if (fseek(output, VAG_HEADER_SIZE, SEEK_SET) != 0)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_OUTPUT, "Failed to seek past VAG header");
			return false;
		}
		settings->bytes_written += VAG_HEADER_SIZE;
	}

	if (!settings->no_leading_dummy)
	{
		// Prepend 16-byte silent block to reset SPU decoder state
		memset(buffer, 0, (size_t)block_size);
		if (!write_output_bytes(settings, output, buffer, (size_t)block_size))
		{
			return false;
		}
		block_count++;
	}

	int loop_start_block = -1;
	if (settings->loop_point_ms >= 0)
	{
		loop_start_block = block_count +
			(int)(((int64_t)settings->loop_point_ms * (int64_t)settings->frequency) / ((int64_t)audio_samples_per_block * 1000LL));
	}

	for (; ensure_av_data(settings, audio_samples_per_block, 0); block_count++)
	{
		if (psxavenc_is_cancelled(settings))
		{
			return false;
		}

		int samples_length = settings->audio_sample_count;
		if (samples_length > audio_samples_per_block)
			samples_length = audio_samples_per_block;

		bool is_last_block = settings->end_of_input && (settings->audio_sample_count <= samples_length);
		int length = psx_audio_spu_encode(&audio_state, settings->audio_samples, samples_length, 1, buffer);

		if (block_count == loop_start_block)
		{
			buffer[1] |= PSX_AUDIO_SPU_LOOP_START;
		}
		if (settings->loop && is_last_block)
		{
			buffer[1] |= PSX_AUDIO_SPU_LOOP_REPEAT;
		}

		retire_av_data(settings, samples_length, 0);
		if (!write_output_bytes(settings, output, buffer, (size_t)length))
		{
			return false;
		}

		samples_encoded += samples_length;
		int64_t current_pts_us = (settings->frequency > 0)
			? (int64_t)((double)samples_encoded * 1000000.0 / (double)settings->frequency)
			: -1;
		double speed = (settings->frequency > 0)
			? ((double)samples_encoded / ((double)settings->frequency * elapsed_seconds_precise(settings)))
			: 0.0;

		psxavenc_report_progress(settings, (int64_t)(block_count + 1), current_pts_us, 0.0, speed, false);

		time_t t = get_elapsed_time(settings);
		if (t)
		{
			psxavenc_log(settings, PSXAVENC_LOG_INFO, "Block: %6d | Encoding speed: %5.2fx",
							block_count,
							(double)(block_count * audio_samples_per_block) / (double)(settings->frequency * t));
		}
	}

	if (psxavenc_is_cancelled(settings) || settings->error_code != PSXAVENC_OK)
	{
		return false;
	}

	if (!settings->loop)
	{
		// Append trailing trap silent block with loop end + mute flags
		memset(buffer, 0, (size_t)block_size);
		buffer[1] = PSX_AUDIO_SPU_LOOP_TRAP;
		if (!write_output_bytes(settings, output, buffer, (size_t)block_size))
		{
			return false;
		}
		block_count++;
	}

	int overflow = (block_count * block_size) % settings->alignment;
	if (overflow > 0)
	{
		int pad_len = settings->alignment - overflow;
		uint8_t pad_zeros[256];
		memset(pad_zeros, 0, sizeof(pad_zeros));
		while (pad_len > 0)
		{
			size_t chunk_pad = (size_t)((pad_len > (int)sizeof(pad_zeros)) ? (int)sizeof(pad_zeros) : pad_len);
			if (!write_output_bytes(settings, output, pad_zeros, chunk_pad))
			{
				return false;
			}
			pad_len -= (int)chunk_pad;
		}
	}

	if (settings->format == FORMAT_VAG)
	{
		uint8_t header[VAG_HEADER_SIZE];
		write_vag_header(block_count * block_size, header, settings);
		if (fseek(output, 0, SEEK_SET) != 0 || fwrite(header, VAG_HEADER_SIZE, 1, output) != 1)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_OUTPUT, "Failed to write VAG header");
			return false;
		}
	}

	int64_t final_pts_us = (settings->frequency > 0)
		? (int64_t)((double)samples_encoded * 1000000.0 / (double)settings->frequency)
		: -1;
	double final_speed = (settings->frequency > 0)
		? ((double)samples_encoded / ((double)settings->frequency * elapsed_seconds_precise(settings)))
		: 0.0;
	psxavenc_report_progress(settings, (int64_t)block_count, final_pts_us, 0.0, final_speed, true);
	return true;
}

bool encode_file_spu_interleaved(settings_t *settings, FILE *output)
{
	size_t audio_state_size = sizeof(psx_audio_encoder_channel_state_t) * (size_t)settings->channels;

	// NOTE: since the interleaved .vag format is not standardized, some tools
	// (such as vgmstream) will not properly play files with interleave < 2048,
	// alignment != 2048 or channels != 2.
	int buffer_size = settings->interleave * settings->channels + settings->alignment - 1;
	buffer_size -= buffer_size % settings->alignment;
	int header_size = VAG_HEADER_SIZE + settings->alignment - 1;
	header_size -= header_size % settings->alignment;

	psx_audio_encoder_channel_state_t *audio_state = (psx_audio_encoder_channel_state_t *)malloc(audio_state_size);
	uint8_t *chunk = (uint8_t *)malloc((size_t)buffer_size);
	if (audio_state == NULL || chunk == NULL)
	{
		free(audio_state);
		free(chunk);
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Failed to allocate interleaved SPU encoder buffers");
		return false;
	}

	int audio_samples_per_block = PSX_AUDIO_SPU_SAMPLES_PER_BLOCK;
	int block_size = PSX_AUDIO_SPU_BLOCK_SIZE;
	int audio_samples_per_chunk = (settings->interleave / block_size) * audio_samples_per_block;
	int chunk_count = 0;
	int64_t samples_encoded = 0;
	bool ok = true;

	memset(audio_state, 0, audio_state_size);

	if (settings->format == FORMAT_VAGI)
	{
		if (fseek(output, header_size, SEEK_SET) != 0)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_OUTPUT, "Failed to seek past VAGi header");
			free(audio_state);
			free(chunk);
			return false;
		}
		settings->bytes_written += header_size;
	}
	else if (settings->loop_point_ms >= 0 && !settings->quiet)
	{
		psxavenc_log(settings, PSXAVENC_LOG_WARN, "Warning: ignoring loop point as spui has no header to store it in");
	}

	for (chunk_count = 0; ensure_av_data(settings, audio_samples_per_chunk * settings->channels, 0); chunk_count++)
	{
		if (psxavenc_is_cancelled(settings))
		{
			ok = false;
			break;
		}

		int samples_length = settings->audio_sample_count / settings->channels;
		if (samples_length > audio_samples_per_chunk)
			samples_length = audio_samples_per_chunk;

		memset(chunk, 0, (size_t)buffer_size);
		uint8_t *chunk_ptr = chunk;

		if (chunk_count == 0 && !settings->no_leading_dummy && settings->interleave >= 32)
		{
			chunk_ptr += block_size;
			if (samples_length > audio_samples_per_chunk - audio_samples_per_block)
			{
				samples_length = audio_samples_per_chunk - audio_samples_per_block;
			}
		}

		bool is_last_chunk = settings->end_of_input && (settings->audio_sample_count <= samples_length * settings->channels);

		for (int ch = 0; ch < settings->channels; ch++, chunk_ptr += settings->interleave)
		{
			int length = psx_audio_spu_encode(audio_state + ch, settings->audio_samples + ch, samples_length, settings->channels, chunk_ptr);
			if (length > 0)
			{
				uint8_t *last_block = chunk_ptr + length - block_size;
				if (settings->loop || (is_last_chunk && settings->loop_point_ms >= 0))
				{
					last_block[1] = PSX_AUDIO_SPU_LOOP_REPEAT;
				}
				else if (is_last_chunk)
				{
					memset(last_block, 0, (size_t)block_size);
					last_block[1] = PSX_AUDIO_SPU_LOOP_TRAP;
				}
			}
		}

		if (!write_output_bytes(settings, output, chunk, (size_t)buffer_size))
		{
			ok = false;
			break;
		}

		retire_av_data(settings, samples_length * settings->channels, 0);
		samples_encoded += samples_length;

		int64_t current_pts_us = (settings->frequency > 0)
			? (int64_t)((double)samples_encoded * 1000000.0 / (double)settings->frequency)
			: -1;
		double speed = (settings->frequency > 0)
			? ((double)samples_encoded / ((double)settings->frequency * elapsed_seconds_precise(settings)))
			: 0.0;

		psxavenc_report_progress(settings, (int64_t)(chunk_count + 1), current_pts_us, 0.0, speed, false);

		time_t t = get_elapsed_time(settings);
		if (t)
		{
			psxavenc_log(settings, PSXAVENC_LOG_INFO, "Chunk: %6d | Encoding speed: %5.2fx",
							chunk_count,
							(double)(chunk_count * audio_samples_per_chunk) / (double)(settings->frequency * t));
		}
	}

	if (ok && !psxavenc_is_cancelled(settings) && settings->error_code == PSXAVENC_OK)
	{
		if (settings->format == FORMAT_VAGI)
		{
			uint8_t *header = (uint8_t *)malloc((size_t)header_size);
			if (header == NULL)
			{
				psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Failed to allocate VAGi header buffer");
				ok = false;
			}
			else
			{
				memset(header, 0, (size_t)header_size);
				write_vag_header(chunk_count * settings->interleave, header, settings);
				if (fseek(output, 0, SEEK_SET) != 0 || fwrite(header, (size_t)header_size, 1, output) != 1)
				{
					psxavenc_set_error(settings, PSXAVENC_ERR_OUTPUT, "Failed to write VAGi header");
					ok = false;
				}
				free(header);
			}
		}
	}
	else
	{
		ok = false;
	}

	free(audio_state);
	free(chunk);

	if (ok)
	{
		int64_t final_pts_us = (settings->frequency > 0)
			? (int64_t)((double)samples_encoded * 1000000.0 / (double)settings->frequency)
			: -1;
		double final_speed = (settings->frequency > 0)
			? ((double)samples_encoded / ((double)settings->frequency * elapsed_seconds_precise(settings)))
			: 0.0;
		psxavenc_report_progress(settings, (int64_t)chunk_count, final_pts_us, 0.0, final_speed, true);
	}
	return ok;
}

bool encode_file_xa(settings_t *settings, FILE *output)
{
	psx_audio_xa_settings_t xa_settings = settings_to_libpsxav_xa_audio(settings);
	psx_audio_encoder_state_t audio_state;
	int audio_samples_per_sector = (int)psx_audio_xa_get_samples_per_sector(xa_settings);
	uint8_t buffer[PSX_CDROM_SECTOR_SIZE];
	int64_t samples_encoded = 0;
	int j = 0;

	memset(&audio_state, 0, sizeof(psx_audio_encoder_state_t));

	for (j = 0; ensure_av_data(settings, audio_samples_per_sector * settings->channels, 0); j++)
	{
		if (psxavenc_is_cancelled(settings))
		{
			return false;
		}

		int samples_length = settings->audio_sample_count / settings->channels;
		if (samples_length > audio_samples_per_sector)
			samples_length = audio_samples_per_sector;

		bool is_last_sector = settings->end_of_input && (settings->audio_sample_count <= samples_length * settings->channels);
		int length = psx_audio_xa_encode(xa_settings, &audio_state, settings->audio_samples, samples_length, j, buffer);
		if (is_last_sector)
		{
			psx_audio_xa_encode_finalize(xa_settings, buffer, length);
		}

		retire_av_data(settings, samples_length * settings->channels, 0);
		if (!write_output_bytes(settings, output, buffer, (size_t)length))
		{
			return false;
		}

		samples_encoded += samples_length;
		int64_t current_pts_us = (settings->frequency > 0)
			? (int64_t)((double)samples_encoded * 1000000.0 / (double)settings->frequency)
			: -1;
		double speed = (settings->frequency > 0)
			? ((double)samples_encoded / ((double)settings->frequency * elapsed_seconds_precise(settings)))
			: 0.0;

		psxavenc_report_progress(settings, (int64_t)(j + 1), current_pts_us, 0.0, speed, false);

		time_t t = get_elapsed_time(settings);
		if (t)
		{
			psxavenc_log(settings, PSXAVENC_LOG_INFO, "LBA: %6d | Encoding speed: %5.2fx",
							j,
							(double)(j * audio_samples_per_sector) / (double)(settings->frequency * t));
		}
	}

	if (psxavenc_is_cancelled(settings) || settings->error_code != PSXAVENC_OK)
	{
		return false;
	}

	int64_t final_pts_us = (settings->frequency > 0)
		? (int64_t)((double)samples_encoded * 1000000.0 / (double)settings->frequency)
		: -1;
	double final_speed = (settings->frequency > 0)
		? ((double)samples_encoded / ((double)settings->frequency * elapsed_seconds_precise(settings)))
		: 0.0;
	psxavenc_report_progress(settings, (int64_t)j, final_pts_us, 0.0, final_speed, true);
	return true;
}

bool encode_file_str(settings_t *settings, FILE *output)
{
	psx_audio_xa_settings_t xa_settings = settings_to_libpsxav_xa_audio(settings);
	psx_audio_encoder_state_t audio_state;
	const bool is_strv = (settings->format == FORMAT_STRV);
	const bool has_cdxa_header = (settings->format == FORMAT_STRCD || settings->format == FORMAT_STR2CD);
	const bool fixed_budget = (settings->format == FORMAT_STR || settings->format == FORMAT_STRCD || settings->format == FORMAT_STRV);
	const int sector_size = is_strv ? 2048 : (int)psx_audio_xa_get_buffer_size_per_sector(xa_settings);
	int audio_samples_per_sector;
	uint8_t video_buf[PSX_CDROM_SECTOR_SIZE];
	uint8_t audio_buf[PSX_CDROM_SECTOR_SIZE];

	int interleave;
	int video_sectors_per_block;
	if (!is_strv && settings->decoder_state_av.audio_stream != NULL)
	{
		// 1/N audio, (N-1)/N video
		audio_samples_per_sector = (int)psx_audio_xa_get_samples_per_sector(xa_settings);
		interleave = (int)psx_audio_xa_get_sector_interleave(xa_settings) * settings->cd_speed;
		video_sectors_per_block = interleave - 1;
	}
	else
	{
		// 0/1 audio, 1/1 video
		audio_samples_per_sector = 0;
		interleave = 1;
		video_sectors_per_block = 1;
	}

	if (!settings->quiet)
	{
		psxavenc_log(settings, PSXAVENC_LOG_INFO, "Interleave: %d/%d audio, %d/%d video",
						interleave - video_sectors_per_block, interleave, video_sectors_per_block, interleave);
	}

	memset(&audio_state, 0, sizeof(psx_audio_encoder_state_t));
	init_sector_buffer_video(video_buf, settings, 0);
	memset(audio_buf, 0, sizeof(audio_buf));

	int headerOffset = 0x008;
	if (has_cdxa_header)
		headerOffset = 0x018;
	else if (is_strv)
		headerOffset = 0x000;

	// Static fields of the 32-byte STR header written once into template
	memset(video_buf + headerOffset, 0, 32);
	video_buf[headerOffset + 0] = 0x60;
	video_buf[headerOffset + 1] = 0x01;
	video_buf[headerOffset + 2] = (uint8_t)settings->str_video_id;
	video_buf[headerOffset + 3] = (uint8_t)(settings->str_video_id >> 8);
	video_buf[headerOffset + 0x10] = (uint8_t)(settings->video_width & 0xFF);
	video_buf[headerOffset + 0x11] = (uint8_t)((settings->video_width >> 8) & 0xFF);
	video_buf[headerOffset + 0x12] = (uint8_t)(settings->video_height & 0xFF);
	video_buf[headerOffset + 0x13] = (uint8_t)((settings->video_height >> 8) & 0xFF);
	video_buf[headerOffset + 0x16] = 0x00;
	video_buf[headerOffset + 0x17] = 0x38;
	video_buf[headerOffset + 0x1A] = (settings->video_codec == BS_CODEC_V2) ? 0x02 : 0x03;
	video_buf[headerOffset + 0x1B] = 0x00;

	int min_q = 1;
	if (settings->video_quality == PSX_VIDEO_QUALITY_MEDIUM)
		min_q = 4;
	else if (settings->video_quality == PSX_VIDEO_QUALITY_LOW)
		min_q = 8;

	const bool has_audio_sync = (!is_strv && settings->decoder_state_av.audio_stream != NULL);

	settings->state_vid.fixed_frame_budget = fixed_budget;
	settings->state_vid.frame_index = 0;
	settings->state_vid.frame_data_offset = 0;
	settings->state_vid.bytes_used = 0;
	settings->state_vid.quant_scale_sum = 0;
	settings->state_vid.min_quant_scale = min_q;
	settings->state_vid.prev_quant_scale = (settings->video_quality == PSX_VIDEO_QUALITY_AUTO) ? 2 : min_q;
	settings->state_vid.auto_prev_target_q = 2;
	settings->state_vid.sector_bank = 0;
	settings->state_vid.frame_has_audio_sync = has_audio_sync;

	int max_frame_sectors = 0;
	size_t frame_buf_size;
	if (fixed_budget)
	{
		settings->state_vid.frame_block_base_overflow = (75 * settings->cd_speed) * video_sectors_per_block * settings->video_fps_den;
		settings->state_vid.frame_block_overflow_den = interleave * settings->video_fps_num;
		settings->state_vid.frame_block_overflow_num = 0;
		double frame_sectors = (double)settings->state_vid.frame_block_base_overflow / (double)settings->state_vid.frame_block_overflow_den;
		if (frame_sectors < 1.0)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_ARGS,
				"Selected FPS/CD speed gives %.2f sectors/frame (< 1.0); reduce FPS or use 2x speed", frame_sectors);
			return false;
		}
		int max_bank = (int)lround(frame_sectors * 2.0);
		if (max_bank < 6) max_bank = 6;
		if (max_bank > 24) max_bank = 24;

		int max_borrow = (int)floor(frame_sectors * 0.5);
		if (max_borrow < 2) max_borrow = 2;
		if (max_borrow > 6) max_borrow = 6;

		settings->state_vid.max_sector_bank = max_bank;
		settings->state_vid.max_sector_borrow = max_borrow;
		max_frame_sectors = (int)ceil(frame_sectors) + max_bank + max_borrow + 4;

		if (!settings->quiet)
		{
			psxavenc_log(settings, PSXAVENC_LOG_INFO,
				"Frame budget: %.2f sectors (VBR buffer +%d/-%d sectors)",
				frame_sectors, max_bank, max_borrow);
		}
		frame_buf_size = (size_t)max_frame_sectors * 2016;
		settings->state_vid.frame_max_size = 0;
		settings->state_vid.frame_soft_max_size = 0;
	}
	else
	{
		// HD whole-frame mode (str2 / str2cd): 2MB frame buffer preserves full HD resolution without CD budget truncation
		frame_buf_size = 2 * 1024 * 1024;
		settings->state_vid.frame_max_size = (int)frame_buf_size;
		settings->state_vid.frame_soft_max_size = (int)frame_buf_size;
		settings->state_vid.frame_block_base_overflow = 0;
		settings->state_vid.frame_block_overflow_num = 0;
		settings->state_vid.frame_block_overflow_den = 1;
		settings->state_vid.max_sector_bank = 0;
		settings->state_vid.max_sector_borrow = 0;
	}

	settings->state_vid.frame_output = (uint8_t *)malloc(frame_buf_size);
	if (!settings->state_vid.frame_output)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Failed to allocate %zu-byte frame buffer", frame_buf_size);
		return false;
	}

	int j = 0;
	bool ok = true;
	bool audio_ended = (audio_samples_per_sector == 0);

	while (1)
	{
		if (psxavenc_is_cancelled(settings))
		{
			ok = false;
			break;
		}

		bool is_video_sector;
		if (audio_ended)
		{
			is_video_sector = true;
		}
		else if (settings->trailing_audio)
		{
			is_video_sector = (j % interleave) < video_sectors_per_block;
		}
		else
		{
			is_video_sector = (j % interleave) > 0;
		}

		int frame_limit = fixed_budget ? settings->state_vid.frame_max_size : settings->state_vid.bytes_used;

		if (is_video_sector)
		{
			// [Video Sector]
			bool encoded_new_frame = false;
			if (settings->state_vid.frame_data_offset >= frame_limit)
			{
				if (!ensure_av_data(settings, 0, 1))
				{
					if (psxavenc_is_cancelled(settings) || settings->error_code != PSXAVENC_OK)
					{
						ok = false;
						break;
					}
					if (settings->video_frame_count <= 0)
					{
						break;
					}
				}
				if (settings->video_frame_count <= 0)
				{
					break;
				}

				settings->state_vid.frame_index++;
				int nominal_sectors = 0;
				int prev_bank = settings->state_vid.sector_bank;
				if (fixed_budget)
				{
					settings->state_vid.frame_block_overflow_num += settings->state_vid.frame_block_base_overflow;
					nominal_sectors = settings->state_vid.frame_block_overflow_num / settings->state_vid.frame_block_overflow_den;
					settings->state_vid.frame_block_overflow_num %= settings->state_vid.frame_block_overflow_den;
					if (nominal_sectors < 1)
					{
						nominal_sectors = 1;
					}

					int max_borrow = settings->state_vid.max_sector_borrow;
					int soft_sectors = nominal_sectors;
					int hard_sectors = nominal_sectors;

					if (settings->video_quality == PSX_VIDEO_QUALITY_HIGH || settings->video_quality == PSX_VIDEO_QUALITY_AUTO)
					{
						int bank_share = (prev_bank > 0) ? ((prev_bank + 1) / 2) : -((-prev_bank + 1) / 2);
						soft_sectors = nominal_sectors + bank_share;
						hard_sectors = nominal_sectors + prev_bank + max_borrow;
					}
					else if (settings->video_quality == PSX_VIDEO_QUALITY_MEDIUM)
					{
						int bank_share = (prev_bank > 0) ? (prev_bank / 2) : -((-prev_bank + 1) / 2);
						soft_sectors = nominal_sectors + bank_share;
						hard_sectors = nominal_sectors + (prev_bank > 0 ? ((prev_bank * 3 + 3) / 4) : prev_bank) + (max_borrow / 2);
					}
					else
					{
						soft_sectors = nominal_sectors;
						hard_sectors = nominal_sectors + (prev_bank > 0 ? (prev_bank < 3 ? prev_bank : 3) : 0);
					}

					if (soft_sectors < 1) soft_sectors = 1;
					if (hard_sectors < soft_sectors) hard_sectors = soft_sectors;
					if (hard_sectors < 1) hard_sectors = 1;
					if (hard_sectors > max_frame_sectors) hard_sectors = max_frame_sectors;
					if (soft_sectors > hard_sectors) soft_sectors = hard_sectors;

					settings->state_vid.frame_soft_max_size = soft_sectors * 2016;
					settings->state_vid.frame_max_size = hard_sectors * 2016;
				}

				if (!encode_frame_bs(settings->video_frames, settings))
				{
					ok = false;
					break;
				}
				settings->state_vid.frame_data_offset = 0;
				encoded_new_frame = true;

				if (fixed_budget)
				{
					int actual_sectors = (settings->state_vid.bytes_used + 2015) / 2016;
					if (actual_sectors < 1) actual_sectors = 1;

					int new_bank = prev_bank + nominal_sectors - actual_sectors;
					if (has_audio_sync && new_bank > settings->state_vid.max_sector_bank)
					{
						actual_sectors += (new_bank - settings->state_vid.max_sector_bank);
						new_bank = settings->state_vid.max_sector_bank;
					}
					if (new_bank > settings->state_vid.max_sector_bank)
					{
						new_bank = settings->state_vid.max_sector_bank;
					}
					else if (new_bank < -settings->state_vid.max_sector_borrow)
					{
						new_bank = -settings->state_vid.max_sector_borrow;
					}
					settings->state_vid.sector_bank = new_bank;

					if (actual_sectors > max_frame_sectors) actual_sectors = max_frame_sectors;
					settings->state_vid.frame_max_size = actual_sectors * 2016;
					if (settings->state_vid.bytes_used < settings->state_vid.frame_max_size)
					{
						memset(
							settings->state_vid.frame_output + settings->state_vid.bytes_used,
							0,
							(size_t)(settings->state_vid.frame_max_size - settings->state_vid.bytes_used)
						);
					}
				}

				frame_limit = fixed_budget ? settings->state_vid.frame_max_size : settings->state_vid.bytes_used;
				int chunk_count = fixed_budget
					? (settings->state_vid.frame_max_size / 2016)
					: ((settings->state_vid.bytes_used + 2015) / 2016);
				if (chunk_count > 65535)
				{
					psxavenc_set_error(settings, PSXAVENC_ERR_ENCODE,
						"Error: chunk_count (%d) exceeds 65535; frame is too large!", chunk_count);
					ok = false;
					break;
				}
				int fi = settings->state_vid.frame_index;
				uint32_t bu = (uint32_t)settings->state_vid.bytes_used;
				video_buf[headerOffset + 6] = (uint8_t)(chunk_count & 0xFF);
				video_buf[headerOffset + 7] = (uint8_t)((chunk_count >> 8) & 0xFF);
				video_buf[headerOffset + 8] = (uint8_t)(fi & 0xFF);
				video_buf[headerOffset + 9] = (uint8_t)((fi >> 8) & 0xFF);
				video_buf[headerOffset + 10] = (uint8_t)((fi >> 16) & 0xFF);
				video_buf[headerOffset + 11] = (uint8_t)((fi >> 24) & 0xFF);
				video_buf[headerOffset + 0x0C] = (uint8_t)(bu & 0xFF);
				video_buf[headerOffset + 0x0D] = (uint8_t)((bu >> 8) & 0xFF);
				video_buf[headerOffset + 0x0E] = (uint8_t)((bu >> 16) & 0xFF);
				video_buf[headerOffset + 0x0F] = (uint8_t)((bu >> 24) & 0xFF);
				video_buf[headerOffset + 0x14] = (uint8_t)(settings->state_vid.blocks_used & 0xFF);
				video_buf[headerOffset + 0x15] = (uint8_t)((settings->state_vid.blocks_used >> 8) & 0xFF);
				video_buf[headerOffset + 0x18] = (uint8_t)(settings->state_vid.quant_scale & 0xFF);
				video_buf[headerOffset + 0x19] = (uint8_t)((settings->state_vid.quant_scale >> 8) & 0xFF);
			}

			size_t remaining = (size_t)(frame_limit - settings->state_vid.frame_data_offset);
			if (remaining > 2016)
			{
				remaining = 2016;
			}

			int chunk_index = settings->state_vid.frame_data_offset / 2016;
			video_buf[headerOffset + 4] = (uint8_t)(chunk_index & 0xFF);
			video_buf[headerOffset + 5] = (uint8_t)((chunk_index >> 8) & 0xFF);

			if (remaining > 0)
			{
				memcpy(
					video_buf + headerOffset + 0x20,
					settings->state_vid.frame_output + settings->state_vid.frame_data_offset,
					remaining
				);
			}
			if (remaining < 2016)
			{
				memset(video_buf + headerOffset + 0x20 + remaining, 0, 2016 - remaining);
			}

			settings->state_vid.frame_data_offset += (int)remaining;

			if (has_cdxa_header)
			{
				int t = j + 75 * 2;
				video_buf[0x00C] = (uint8_t)(((t / 75 / 60) % 10) | (((t / 75 / 60) / 10) << 4));
				video_buf[0x00D] = (uint8_t)((((t / 75) % 60) % 10) | ((((t / 75) % 60) / 10) << 4));
				video_buf[0x00E] = (uint8_t)(((t % 75) % 10) | (((t % 75) / 10) << 4));
				calculate_edc_data(video_buf);
			}

			if (!write_output_bytes(settings, output, video_buf, (size_t)sector_size))
			{
				ok = false;
				break;
			}

			if (encoded_new_frame)
			{
				double avg_q = (settings->state_vid.frame_index > 0)
					? ((double)settings->state_vid.quant_scale_sum / (double)settings->state_vid.frame_index)
					: 0.0;
				int64_t current_pts_us = (settings->video_fps_num > 0)
					? (int64_t)((double)settings->state_vid.frame_index * (double)settings->video_fps_den * 1000000.0 / (double)settings->video_fps_num)
					: -1;
				double speed = (settings->video_fps_num > 0)
					? (((double)settings->state_vid.frame_index * (double)settings->video_fps_den) / ((double)settings->video_fps_num * elapsed_seconds_precise(settings)))
					: 0.0;

				psxavenc_report_progress(settings, (int64_t)settings->state_vid.frame_index, current_pts_us, avg_q, speed, false);
			}
		}
		else
		{
			// [Audio Sector]
			if (!ensure_av_data(settings, audio_samples_per_sector * settings->channels, 0))
			{
				if (psxavenc_is_cancelled(settings) || settings->error_code != PSXAVENC_OK)
				{
					ok = false;
					break;
				}
			}

			int samples_length = settings->audio_sample_count / settings->channels;
			if (samples_length > audio_samples_per_sector)
			{
				samples_length = audio_samples_per_sector;
			}

			bool is_last_audio = settings->end_of_input && (settings->audio_sample_count <= samples_length * settings->channels);
			if (samples_length == 0 && settings->end_of_input)
			{
				audio_ended = true;
				continue;
			}

			int length = psx_audio_xa_encode(
				xa_settings,
				&audio_state,
				settings->audio_samples,
				samples_length,
				j,
				audio_buf
			);
			if (is_last_audio)
			{
				psx_audio_xa_encode_finalize(xa_settings, audio_buf, length);
				audio_ended = true;
			}

			retire_av_data(settings, samples_length * settings->channels, 0);

			if (!write_output_bytes(settings, output, audio_buf, (size_t)sector_size))
			{
				ok = false;
				break;
			}
		}

		j++;

		frame_limit = fixed_budget ? settings->state_vid.frame_max_size : settings->state_vid.bytes_used;
		if (settings->end_of_input &&
			settings->video_frame_count <= 0 &&
			(settings->state_vid.frame_data_offset >= frame_limit))
		{
			break;
		}

		time_t t = get_elapsed_time(settings);
		if (t)
		{
			double avg_q = 0.0;
			if (settings->state_vid.frame_index > 0)
			{
				avg_q = (double)settings->state_vid.quant_scale_sum / (double)settings->state_vid.frame_index;
			}

			psxavenc_log(settings, PSXAVENC_LOG_INFO,
							"Frame: %4d | LBA: %6d | Avg. q. scale: %5.2f | Encoding speed: %5.2fx",
							settings->state_vid.frame_index,
							j,
							avg_q,
							(double)(settings->state_vid.frame_index * settings->video_fps_den) / (double)(t * settings->video_fps_num));
		}
	}

	free(settings->state_vid.frame_output);
	settings->state_vid.frame_output = NULL;

	if (ok && !psxavenc_is_cancelled(settings) && settings->error_code == PSXAVENC_OK)
	{
		double avg_q = (settings->state_vid.frame_index > 0)
			? ((double)settings->state_vid.quant_scale_sum / (double)settings->state_vid.frame_index)
			: 0.0;
		int64_t final_pts_us = (settings->video_fps_num > 0)
			? (int64_t)((double)settings->state_vid.frame_index * (double)settings->video_fps_den * 1000000.0 / (double)settings->video_fps_num)
			: -1;
		double speed = (settings->video_fps_num > 0)
			? (((double)settings->state_vid.frame_index * (double)settings->video_fps_den) / ((double)settings->video_fps_num * elapsed_seconds_precise(settings)))
			: 0.0;
		psxavenc_report_progress(settings, (int64_t)settings->state_vid.frame_index, final_pts_us, avg_q, speed, true);
		return true;
	}

	return false;
}

bool encode_file_sbs(settings_t *settings, FILE *output)
{
	settings->state_vid.frame_output = (uint8_t *)malloc((size_t)settings->alignment);
	if (settings->state_vid.frame_output == NULL)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Failed to allocate SBS frame buffer (%d bytes)", settings->alignment);
		return false;
	}

	settings->state_vid.fixed_frame_budget = true;
	settings->state_vid.frame_index = 0;
	settings->state_vid.frame_data_offset = 0;
	settings->state_vid.frame_max_size = settings->alignment;
	settings->state_vid.frame_soft_max_size = settings->alignment;
	settings->state_vid.sector_bank = 0;
	settings->state_vid.max_sector_bank = 0;
	settings->state_vid.max_sector_borrow = 0;
	settings->state_vid.frame_has_audio_sync = false;
	settings->state_vid.quant_scale_sum = 0;
	int min_q = 1;
	if (settings->video_quality == PSX_VIDEO_QUALITY_MEDIUM)
		min_q = 4;
	else if (settings->video_quality == PSX_VIDEO_QUALITY_LOW)
		min_q = 8;

	settings->state_vid.min_quant_scale = min_q;
	settings->state_vid.prev_quant_scale = (settings->video_quality == PSX_VIDEO_QUALITY_AUTO) ? 2 : min_q;
	settings->state_vid.auto_prev_target_q = 2;

	bool ok = true;
	int j = 0;
	for (j = 0; ensure_av_data(settings, 0, 1); j++)
	{
		if (psxavenc_is_cancelled(settings))
		{
			ok = false;
			break;
		}

		settings->state_vid.frame_index = j + 1;
		if (!encode_frame_bs(settings->video_frames, settings))
		{
			ok = false;
			break;
		}
		if (!write_output_bytes(settings, output, settings->state_vid.frame_output, (size_t)settings->alignment))
		{
			ok = false;
			break;
		}

		double avg_q = (double)settings->state_vid.quant_scale_sum / (double)(j + 1);
		int64_t current_pts_us = (settings->video_fps_num > 0)
			? (int64_t)((double)(j + 1) * (double)settings->video_fps_den * 1000000.0 / (double)settings->video_fps_num)
			: -1;
		double speed = (settings->video_fps_num > 0)
			? (((double)(j + 1) * (double)settings->video_fps_den) / ((double)settings->video_fps_num * elapsed_seconds_precise(settings)))
			: 0.0;

		psxavenc_report_progress(settings, (int64_t)(j + 1), current_pts_us, avg_q, speed, false);

		time_t t = get_elapsed_time(settings);
		if (t)
		{
			psxavenc_log(settings, PSXAVENC_LOG_INFO, "Frame: %4d | Avg. q. scale: %5.2f | Encoding speed: %5.2fx",
							j + 1,
							avg_q,
							(double)((j + 1) * settings->video_fps_den) / (double)(t * settings->video_fps_num));
		}
	}

	free(settings->state_vid.frame_output);
	settings->state_vid.frame_output = NULL;

	if (!ok || psxavenc_is_cancelled(settings) || settings->error_code != PSXAVENC_OK)
	{
		return false;
	}

	return true;
}
