/*
psxavenc-hd: MDEC video + SPU/XA-ADPCM audio encoder frontend
filefmt.c: High-Definition whole-frame MDEC STRv2 sector muxer and SPU/XA audio writers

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

#include "common.h"
#include "libpsxav.h"

static psx_audio_xa_settings_t settings_to_libpsxav_xa_audio(settings_t *settings)
{
	psx_audio_xa_settings_t new_settings;
	new_settings.bits_per_sample = settings->bits_per_sample;
	new_settings.frequency = settings->frequency;
	new_settings.stereo = (settings->channels == 2);
	new_settings.file_number = settings->file_number;
	new_settings.channel_number = settings->channel_number;

	switch (settings->format)
	{
	case FORMAT_XA:
	case FORMAT_STR2:
	case FORMAT_STR:
		new_settings.format = PSX_AUDIO_XA_FORMAT_XA;
		break;
	default:
		new_settings.format = PSX_AUDIO_XA_FORMAT_XACD;
		break;
	}

	return new_settings;
}

static void write_vag_header(int size_per_channel, uint8_t *header, settings_t *settings)
{
	header[0x00] = 'V';
	header[0x01] = 'A';
	header[0x02] = 'G';
	header[0x03] = settings->interleave ? 'i' : 'p';

	header[0x04] = 0x00;
	header[0x05] = 0x00;
	header[0x06] = 0x00;
	header[0x07] = 0x20;

	header[0x08] = (uint8_t)settings->interleave;
	header[0x09] = (uint8_t)(settings->interleave >> 8);
	header[0x0a] = (uint8_t)(settings->interleave >> 16);
	header[0x0b] = (uint8_t)(settings->interleave >> 24);

	header[0x0c] = (uint8_t)(size_per_channel >> 24);
	header[0x0d] = (uint8_t)(size_per_channel >> 16);
	header[0x0e] = (uint8_t)(size_per_channel >> 8);
	header[0x0f] = (uint8_t)size_per_channel;

	header[0x10] = (uint8_t)(settings->frequency >> 24);
	header[0x11] = (uint8_t)(settings->frequency >> 16);
	header[0x12] = (uint8_t)(settings->frequency >> 8);
	header[0x13] = (uint8_t)settings->frequency;

	header[0x1e] = (uint8_t)settings->channels;
	header[0x1f] = 0x00;

	memset(header + 0x20, 0, 16);
}

bool encode_file_spu(settings_t *settings, FILE *output)
{
	psx_audio_encoder_channel_state_t audio_state;
	int audio_samples_per_block = (int)psx_audio_spu_get_samples_per_block();
	int block_size = (int)psx_audio_spu_get_buffer_size_per_block();
	uint8_t buffer[16];
	int block_count;

	memset(&audio_state, 0, sizeof(psx_audio_encoder_channel_state_t));

	if (settings->format == FORMAT_VAG)
	{
		fseek(output, 48, SEEK_SET);
	}

	for (block_count = 0; ensure_av_data(settings, audio_samples_per_block, 0); block_count++)
	{
		if (psxavenc_is_cancelled(settings))
		{
			return false;
		}

		int samples_length = settings->audio_sample_count;
		if (samples_length > audio_samples_per_block)
			samples_length = audio_samples_per_block;

		int length = psx_audio_spu_encode(&audio_state, settings->audio_samples, samples_length, 1, buffer);
		if (settings->end_of_input)
		{
			buffer[1] |= settings->loop ? PSX_AUDIO_SPU_LOOP_REPEAT : PSX_AUDIO_SPU_LOOP_END;
		}

		retire_av_data(settings, samples_length, 0);
		if (fwrite(buffer, length, 1, output) != 1)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_OUTPUT, "Failed writing SPU output block");
			return false;
		}
		settings->bytes_written += length;

		int64_t elapsed_ms = psxavenc_monotonic_ms() - settings->start_time_ms;
		double elapsed_sec = (elapsed_ms > 0) ? ((double)elapsed_ms / 1000.0) : 0.001;
		double speed = (settings->frequency > 0)
			? ((double)(block_count * audio_samples_per_block) / (double)settings->frequency) / elapsed_sec
			: 0.0;
		int64_t current_pts_us = (settings->frequency > 0)
			? ((int64_t)block_count * (int64_t)audio_samples_per_block * 1000000LL) / (int64_t)settings->frequency
			: -1;

		psxavenc_report_progress(settings, block_count, current_pts_us, 0.0, speed, false);
	}

	if (settings->format == FORMAT_VAG)
	{
		uint8_t header[48];
		memset(header, 0, 48);
		write_vag_header(block_count * block_size, header, settings);
		fseek(output, 0, SEEK_SET);
		fwrite(header, 48, 1, output);
		settings->bytes_written += 48;
	}

	return true;
}

bool encode_file_spu_interleaved(settings_t *settings, FILE *output)
{
	int audio_state_size = sizeof(psx_audio_encoder_channel_state_t) * settings->channels;

	int buffer_size = settings->interleave + settings->alignment - 1;
	buffer_size -= buffer_size % settings->alignment;
	int header_size = 48 + settings->alignment - 1;
	header_size -= header_size % settings->alignment;

	psx_audio_encoder_channel_state_t *audio_state = malloc(audio_state_size);
	if (!audio_state)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Out of memory allocating SPU audio state");
		return false;
	}
	uint8_t *buffer = malloc(buffer_size);
	if (!buffer)
	{
		free(audio_state);
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Out of memory allocating SPU chunk buffer");
		return false;
	}

	int audio_samples_per_block = (int)psx_audio_spu_get_samples_per_block();
	int block_size = (int)psx_audio_spu_get_buffer_size_per_block();
	int audio_samples_per_chunk = settings->interleave / block_size * audio_samples_per_block;
	int chunk_count;

	memset(audio_state, 0, audio_state_size);

	if (settings->format == FORMAT_VAGI)
	{
		fseek(output, header_size, SEEK_SET);
	}

	for (chunk_count = 0; ensure_av_data(settings, audio_samples_per_chunk * settings->channels, 0); chunk_count++)
	{
		if (psxavenc_is_cancelled(settings))
		{
			free(audio_state);
			free(buffer);
			return false;
		}

		int samples_length = settings->audio_sample_count / settings->channels;
		if (samples_length > audio_samples_per_chunk)
			samples_length = audio_samples_per_chunk;

		for (int ch = 0; ch < settings->channels; ch++)
		{
			memset(buffer, 0, buffer_size);
			int length = psx_audio_spu_encode(audio_state + ch, settings->audio_samples + ch, samples_length, settings->channels, buffer);
			if (length)
			{
				if (settings->loop)
				{
					buffer[length - block_size + 1] |= PSX_AUDIO_SPU_LOOP_REPEAT;
				}
				if (settings->end_of_input)
				{
					buffer[length - block_size + 1] |= PSX_AUDIO_SPU_LOOP_END;
				}
			}

			if (fwrite(buffer, buffer_size, 1, output) != 1)
			{
				free(audio_state);
				free(buffer);
				psxavenc_set_error(settings, PSXAVENC_ERR_OUTPUT, "Failed writing interleaved SPU data");
				return false;
			}
			settings->bytes_written += buffer_size;
		}

		retire_av_data(settings, samples_length * settings->channels, 0);

		int64_t elapsed_ms = psxavenc_monotonic_ms() - settings->start_time_ms;
		double elapsed_sec = (elapsed_ms > 0) ? ((double)elapsed_ms / 1000.0) : 0.001;
		double speed = (settings->frequency > 0)
			? ((double)(chunk_count * audio_samples_per_chunk) / (double)settings->frequency) / elapsed_sec
			: 0.0;
		int64_t current_pts_us = (settings->frequency > 0)
			? ((int64_t)chunk_count * (int64_t)audio_samples_per_chunk * 1000000LL) / (int64_t)settings->frequency
			: -1;

		psxavenc_report_progress(settings, chunk_count, current_pts_us, 0.0, speed, false);
	}

	if (settings->format == FORMAT_VAGI)
	{
		uint8_t *header = malloc(header_size);
		if (header)
		{
			memset(header, 0, header_size);
			write_vag_header(chunk_count * settings->interleave, header, settings);
			fseek(output, 0, SEEK_SET);
			fwrite(header, header_size, 1, output);
			free(header);
			settings->bytes_written += header_size;
		}
	}

	free(audio_state);
	free(buffer);
	return true;
}

bool encode_file_xa(settings_t *settings, FILE *output)
{
	psx_audio_xa_settings_t xa_settings = settings_to_libpsxav_xa_audio(settings);
	psx_audio_encoder_state_t audio_state;
	int audio_samples_per_sector = (int)psx_audio_xa_get_samples_per_sector(xa_settings);
	uint8_t buffer[2352];

	memset(&audio_state, 0, sizeof(psx_audio_encoder_state_t));

	for (int j = 0; ensure_av_data(settings, audio_samples_per_sector * settings->channels, 0); j++)
	{
		if (psxavenc_is_cancelled(settings))
		{
			return false;
		}

		int samples_length = settings->audio_sample_count / settings->channels;
		if (samples_length > audio_samples_per_sector)
			samples_length = audio_samples_per_sector;
		int length = psx_audio_xa_encode(xa_settings, &audio_state, settings->audio_samples, samples_length, buffer);
		if (settings->end_of_input)
		{
			psx_audio_xa_encode_finalize(xa_settings, buffer, length);
		}

		if (settings->format == FORMAT_XACD || settings->format == FORMAT_STRCD)
		{
			int t = j + 75 * 2;
			buffer[0x00C] = (uint8_t)(((t / 75 / 60) % 10) | (((t / 75 / 60) / 10) << 4));
			buffer[0x00D] = (uint8_t)((((t / 75) % 60) % 10) | ((((t / 75) % 60) / 10) << 4));
			buffer[0x00E] = (uint8_t)(((t % 75) % 10) | (((t % 75) / 10) << 4));
		}

		retire_av_data(settings, samples_length * settings->channels, 0);
		if (fwrite(buffer, length, 1, output) != 1)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_OUTPUT, "Failed writing XA sector");
			return false;
		}
		settings->bytes_written += length;

		int64_t elapsed_ms = psxavenc_monotonic_ms() - settings->start_time_ms;
		double elapsed_sec = (elapsed_ms > 0) ? ((double)elapsed_ms / 1000.0) : 0.001;
		double speed = (settings->frequency > 0)
			? ((double)(j * audio_samples_per_sector) / (double)settings->frequency) / elapsed_sec
			: 0.0;
		int64_t current_pts_us = (settings->frequency > 0)
			? ((int64_t)j * (int64_t)audio_samples_per_sector * 1000000LL) / (int64_t)settings->frequency
			: -1;

		psxavenc_report_progress(settings, j, current_pts_us, 0.0, speed, false);
	}

	return true;
}

bool encode_file_str(settings_t *settings, FILE *output)
{
	psx_audio_xa_settings_t xa_settings = settings_to_libpsxav_xa_audio(settings);
	psx_audio_encoder_state_t audio_state;
	int sector_size = (int)psx_audio_xa_get_buffer_size_per_sector(xa_settings);
	int audio_samples_per_sector;
	uint8_t buffer[2352];

	int interleave;
	int video_sectors_per_block;
	if (settings->decoder_state_av.audio_stream)
	{
		audio_samples_per_sector = (int)psx_audio_xa_get_samples_per_sector(xa_settings);
		interleave = (int)psx_audio_xa_get_sector_interleave(xa_settings) * settings->cd_speed;
		video_sectors_per_block = interleave - 1;
	}
	else
	{
		audio_samples_per_sector = 0;
		interleave = 1;
		video_sectors_per_block = 1;
	}

	if (!settings->quiet)
	{
		psxavenc_log(settings, PSXAVENC_LOG_INFO, "Interleave: %d/%d audio, %d/%d video (cd_speed=%dx)",
			interleave - video_sectors_per_block, interleave, video_sectors_per_block, interleave, settings->cd_speed);
	}

	memset(&audio_state, 0, sizeof(psx_audio_encoder_state_t));

	// 4MB whole-frame buffer keeps L2/L3 cache hot while giving huge headroom for 1280x768 q1 MDEC frames
	const size_t BIG_FRAME_BUFFER_SIZE = 4 * 1024 * 1024;
	settings->state_vid.frame_output = (uint8_t *)malloc(BIG_FRAME_BUFFER_SIZE);
	if (!settings->state_vid.frame_output)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Failed to allocate 4MB HD frame buffer");
		return false;
	}

	int video_frame_bytes = (settings->video_width * settings->video_height * 3) / 2;
	uint8_t *last_video_frame = malloc((size_t)video_frame_bytes);
	bool has_last_video_frame = false;

	settings->state_vid.frame_index = 0;
	settings->state_vid.frame_data_offset = 0;
	settings->state_vid.frame_max_size = (int)BIG_FRAME_BUFFER_SIZE;
	settings->state_vid.frame_block_base_overflow = 0;
	settings->state_vid.frame_block_overflow_num = 0;
	settings->state_vid.frame_block_overflow_den = 1;
	settings->state_vid.quant_scale_sum = 0;
	settings->state_vid.bytes_used = 0;

	int j = 0;
	int64_t audio_sectors_written = 0;
	bool audio_finished = (audio_samples_per_sector == 0 || settings->decoder_state_av.audio_stream == NULL);
	bool success = true;

	while (1)
	{
		if (psxavenc_is_cancelled(settings))
		{
			success = false;
			break;
		}

		ensure_av_data(settings, audio_finished ? 0 : (audio_samples_per_sector * settings->channels), 1);
		if (settings->error_code != PSXAVENC_OK)
		{
			success = false;
			break;
		}

		bool have_unfinished_frame = (settings->state_vid.frame_data_offset < settings->state_vid.bytes_used);
		bool have_more_frames = (settings->video_frame_count > 0);
		bool have_more_audio = (!audio_finished && settings->audio_sample_count > 0);
		if (settings->end_of_input && !have_unfinished_frame && !have_more_frames && !have_more_audio)
		{
			break;
		}

		bool is_video_sector;
		if (audio_samples_per_sector == 0 || audio_finished)
		{
			is_video_sector = true;
		}
		else if (!have_unfinished_frame && !have_more_frames)
		{
			is_video_sector = false;
		}
		else
		{
			double audio_pts = (settings->frequency > 0)
				? ((double)audio_sectors_written * (double)audio_samples_per_sector / (double)settings->frequency)
				: 0.0;
			double frame_pts = (settings->video_fps_num > 0)
				? ((double)settings->state_vid.frame_index * (double)settings->video_fps_den / (double)settings->video_fps_num)
				: 0.0;
			bool slot = settings->trailing_audio
				? ((j % interleave) >= video_sectors_per_block)
				: ((j % interleave) == 0);

			if (have_more_audio && !have_unfinished_frame && (audio_pts + 0.001 < frame_pts))
				is_video_sector = false;
			else if (have_more_audio && slot && (audio_pts <= frame_pts + 0.02))
				is_video_sector = false;
			else
				is_video_sector = true;
		}

		if (is_video_sector)
		{
			// Video sector
			init_sector_buffer_video(buffer, settings);

			if (!have_unfinished_frame)
			{
				uint8_t *src_frame = settings->video_frames;
				if (settings->video_frame_count > 0 && last_video_frame != NULL)
				{
					memcpy(last_video_frame, settings->video_frames, (size_t)video_frame_bytes);
					has_last_video_frame = true;
				}
				else if (settings->video_frame_count == 0)
				{
					if (!has_last_video_frame)
						break;
					src_frame = last_video_frame;
				}

				settings->state_vid.frame_index++;
				if (!encode_frame_bs(src_frame, settings))
				{
					if (!psxavenc_is_cancelled(settings) && settings->error_code == PSXAVENC_OK)
					{
						psxavenc_set_error(settings, PSXAVENC_ERR_ENCODE, "Failed encoding MDEC video frame %d", settings->state_vid.frame_index);
					}
					success = false;
					break;
				}
				settings->state_vid.frame_data_offset = 0;
			}

			size_t remaining = 0;
			if (settings->state_vid.bytes_used > settings->state_vid.frame_data_offset)
			{
				remaining = (size_t)(settings->state_vid.bytes_used - settings->state_vid.frame_data_offset);
			}
			if (remaining > 2016)
			{
				remaining = 2016;
			}

			int headerOffset = (settings->format == FORMAT_STR2CD || settings->format == FORMAT_STRCD) ? 0x018 : 0x008;
			memset(buffer + headerOffset, 0, 32);

			int chunk_index = (int)(settings->state_vid.frame_data_offset / 2016);
			int chunk_count = (settings->state_vid.bytes_used + 2015) / 2016;
			if (chunk_count > 65535)
			{
				psxavenc_set_error(settings, PSXAVENC_ERR_ENCODE, "chunk_count (%d) exceeds 65535; frame is too large!", chunk_count);
				success = false;
				break;
			}

			// STRv2 signature
			buffer[headerOffset + 0] = 0x60;
			buffer[headerOffset + 1] = 0x01;

			// Chunk type = MDEC data (str_video_id, default 0x8001)
			buffer[headerOffset + 2] = (uint8_t)settings->str_video_id;
			buffer[headerOffset + 3] = (uint8_t)(settings->str_video_id >> 8);

			// Chunk index / total chunks
			buffer[headerOffset + 4] = (uint8_t)(chunk_index & 0xFF);
			buffer[headerOffset + 5] = (uint8_t)((chunk_index >> 8) & 0xFF);
			buffer[headerOffset + 6] = (uint8_t)(chunk_count & 0xFF);
			buffer[headerOffset + 7] = (uint8_t)((chunk_count >> 8) & 0xFF);

			// Frame index
			int fi = settings->state_vid.frame_index;
			buffer[headerOffset + 8] = (uint8_t)(fi & 0xFF);
			buffer[headerOffset + 9] = (uint8_t)((fi >> 8) & 0xFF);
			buffer[headerOffset + 10] = (uint8_t)((fi >> 16) & 0xFF);
			buffer[headerOffset + 11] = (uint8_t)((fi >> 24) & 0xFF);

			// Encoded frame byte count & Width / Height
			int bu = settings->state_vid.bytes_used;
			buffer[headerOffset + 0x0C] = (uint8_t)(bu & 0xFF);
			buffer[headerOffset + 0x0D] = (uint8_t)((bu >> 8) & 0xFF);
			buffer[headerOffset + 0x0E] = (uint8_t)((bu >> 16) & 0xFF);
			buffer[headerOffset + 0x0F] = (uint8_t)((bu >> 24) & 0xFF);

			buffer[headerOffset + 0x10] = (uint8_t)(settings->video_width & 0xFF);
			buffer[headerOffset + 0x11] = (uint8_t)((settings->video_width >> 8) & 0xFF);
			buffer[headerOffset + 0x12] = (uint8_t)(settings->video_height & 0xFF);
			buffer[headerOffset + 0x13] = (uint8_t)((settings->video_height >> 8) & 0xFF);
			memcpy(buffer + headerOffset + 0x14, settings->state_vid.frame_output, 8);

			if (remaining > 0)
			{
				memcpy(buffer + headerOffset + 0x20, settings->state_vid.frame_output + settings->state_vid.frame_data_offset, remaining);
			}
			if (remaining < 2016)
			{
				memset(buffer + headerOffset + 0x20 + remaining, 0, 2016 - remaining);
			}

			settings->state_vid.frame_data_offset += (int)remaining;

			if (settings->format == FORMAT_STR2CD || settings->format == FORMAT_STRCD)
			{
				int t = j + 75 * 2;
				buffer[0x00C] = (uint8_t)(((t / 75 / 60) % 10) | (((t / 75 / 60) / 10) << 4));
				buffer[0x00D] = (uint8_t)((((t / 75) % 60) % 10) | ((((t / 75) % 60) / 10) << 4));
				buffer[0x00E] = (uint8_t)(((t % 75) % 10) | (((t % 75) / 10) << 4));
				psx_cdrom_calculate_checksums(buffer, PSX_CDROM_SECTOR_TYPE_MODE2_FORM1);
			}

			if (fwrite(buffer, sector_size, 1, output) != 1)
			{
				psxavenc_set_error(settings, PSXAVENC_ERR_OUTPUT, "Failed writing STR video sector %d", j);
				success = false;
				break;
			}
			settings->bytes_written += sector_size;
		}
		else
		{
			// Audio sector
			int samples_length = settings->audio_sample_count / settings->channels;
			if (samples_length > audio_samples_per_sector)
			{
				samples_length = audio_samples_per_sector;
			}

			static int16_t zero_silence[16] = { 0 };
			int16_t *audio_ptr = (samples_length > 0 && settings->audio_samples != NULL) ? settings->audio_samples : zero_silence;

			int length = psx_audio_xa_encode(xa_settings, &audio_state, audio_ptr, samples_length, buffer);
			bool audio_exhausted = (settings->end_of_input || settings->decoder_state_av.audio_eof) &&
				(settings->audio_sample_count <= samples_length * settings->channels);
			if (audio_exhausted && !audio_finished)
			{
				psx_audio_xa_encode_finalize(xa_settings, buffer, length);
				audio_finished = true;
			}

			if (samples_length > 0)
			{
				retire_av_data(settings, samples_length * settings->channels, 0);
			}
			audio_sectors_written++;

			if (settings->format == FORMAT_STR2CD || settings->format == FORMAT_STRCD)
			{
				int t = j + 75 * 2;
				buffer[0x00C] = (uint8_t)(((t / 75 / 60) % 10) | (((t / 75 / 60) / 10) << 4));
				buffer[0x00D] = (uint8_t)((((t / 75) % 60) % 10) | ((((t / 75) % 60) / 10) << 4));
				buffer[0x00E] = (uint8_t)(((t % 75) % 10) | (((t % 75) / 10) << 4));
				psx_cdrom_calculate_checksums(buffer, PSX_CDROM_SECTOR_TYPE_MODE2_FORM2);
			}

			if (fwrite(buffer, sector_size, 1, output) != 1)
			{
				psxavenc_set_error(settings, PSXAVENC_ERR_OUTPUT, "Failed writing STR audio sector %d", j);
				success = false;
				break;
			}
			settings->bytes_written += sector_size;
		}

		j++;

		int64_t elapsed_ms = psxavenc_monotonic_ms() - settings->start_time_ms;
		double elapsed_sec = (elapsed_ms > 0) ? ((double)elapsed_ms / 1000.0) : 0.001;
		double avg_q = (settings->state_vid.frame_index > 0)
			? ((double)settings->state_vid.quant_scale_sum / (double)settings->state_vid.frame_index)
			: 0.0;
		double speed = (settings->video_fps_num > 0)
			? (((double)settings->state_vid.frame_index * (double)settings->video_fps_den) / (double)settings->video_fps_num) / elapsed_sec
			: 0.0;
		int64_t current_pts_us = (settings->video_fps_num > 0)
			? ((int64_t)settings->state_vid.frame_index * (int64_t)settings->video_fps_den * 1000000LL) / (int64_t)settings->video_fps_num
			: -1;

		psxavenc_report_progress(settings, settings->state_vid.frame_index, current_pts_us, avg_q, speed, false);
	}

	if (last_video_frame != NULL)
		free(last_video_frame);
	free(settings->state_vid.frame_output);
	settings->state_vid.frame_output = NULL;
	destroy_vid_encoder_state(settings);

	return success;
}

bool encode_file_sbs(settings_t *settings, FILE *output)
{
	bool is_sbs2 = (settings->format == FORMAT_SBS2);
	int alloc_size = is_sbs2
		? ((settings->alignment > (2 * 1024 * 1024)) ? settings->alignment : (2 * 1024 * 1024))
		: settings->alignment;

	settings->state_vid.frame_output = malloc((size_t)alloc_size);
	if (!settings->state_vid.frame_output)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Out of memory allocating SBS frame output");
		return false;
	}
	settings->state_vid.frame_data_offset = 0;
	settings->state_vid.frame_max_size = alloc_size;
	settings->state_vid.quant_scale_sum = 0;

	bool success = true;
	for (int j = 0; ensure_av_data(settings, 0, 1); j++)
	{
		if (psxavenc_is_cancelled(settings))
		{
			success = false;
			break;
		}

		settings->state_vid.frame_index = j + 1;
		if (!encode_frame_bs(settings->video_frames, settings))
		{
			success = false;
			break;
		}

		size_t write_len = is_sbs2 ? (size_t)settings->state_vid.bytes_used : (size_t)settings->alignment;
		if (!is_sbs2 && settings->state_vid.bytes_used < settings->alignment)
			memset(settings->state_vid.frame_output + settings->state_vid.bytes_used, 0, (size_t)(settings->alignment - settings->state_vid.bytes_used));

		if (fwrite(settings->state_vid.frame_output, write_len, 1, output) != 1)
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_OUTPUT, "Failed writing SBS frame %d", j);
			success = false;
			break;
		}
		settings->bytes_written += (int64_t)write_len;

		int64_t elapsed_ms = psxavenc_monotonic_ms() - settings->start_time_ms;
		double elapsed_sec = (elapsed_ms > 0) ? ((double)elapsed_ms / 1000.0) : 0.001;
		double avg_q = (double)settings->state_vid.quant_scale_sum / (double)(j + 1);
		double speed = (settings->video_fps_num > 0)
			? (((double)(j + 1) * (double)settings->video_fps_den) / (double)settings->video_fps_num) / elapsed_sec
			: 0.0;
		int64_t current_pts_us = (settings->video_fps_num > 0)
			? ((int64_t)(j + 1) * (int64_t)settings->video_fps_den * 1000000LL) / (int64_t)settings->video_fps_num
			: -1;

		psxavenc_report_progress(settings, j + 1, current_pts_us, avg_q, speed, false);
	}

	free(settings->state_vid.frame_output);
	settings->state_vid.frame_output = NULL;
	destroy_vid_encoder_state(settings);

	return success;
}
