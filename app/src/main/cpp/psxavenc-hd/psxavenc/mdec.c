/*
psxavenc-hd: MDEC video + SPU/XA-ADPCM audio encoder frontend
mdec.c: MDEC DCT, Huffman and macroblock encoding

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

// high 8 bits = bit count
// low 24 bits = value
static uint32_t huffman_encoding_map[0x10000];
static bool dct_done_init = false;

#define MAKE_HUFFMAN_PAIR(zeroes, value) (((zeroes) << 10) | ((+(value)) & 0x3FF)), (((zeroes) << 10) | ((-(value)) & 0x3FF))
static const struct
{
	int c_bits;
	uint32_t c_value;
	uint16_t u_hword_pos;
	uint16_t u_hword_neg;
} huffman_lookup[] = {
		{2, 0x3, MAKE_HUFFMAN_PAIR(0, 1)},
		{3, 0x3, MAKE_HUFFMAN_PAIR(1, 1)},
		{4, 0x4, MAKE_HUFFMAN_PAIR(0, 2)},
		{4, 0x5, MAKE_HUFFMAN_PAIR(2, 1)},
		{5, 0x05, MAKE_HUFFMAN_PAIR(0, 3)},
		{5, 0x06, MAKE_HUFFMAN_PAIR(4, 1)},
		{5, 0x07, MAKE_HUFFMAN_PAIR(3, 1)},
		{6, 0x04, MAKE_HUFFMAN_PAIR(7, 1)},
		{6, 0x05, MAKE_HUFFMAN_PAIR(6, 1)},
		{6, 0x06, MAKE_HUFFMAN_PAIR(1, 2)},
		{6, 0x07, MAKE_HUFFMAN_PAIR(5, 1)},
		{7, 0x04, MAKE_HUFFMAN_PAIR(2, 2)},
		{7, 0x05, MAKE_HUFFMAN_PAIR(9, 1)},
		{7, 0x06, MAKE_HUFFMAN_PAIR(0, 4)},
		{7, 0x07, MAKE_HUFFMAN_PAIR(8, 1)},
		{8, 0x20, MAKE_HUFFMAN_PAIR(13, 1)},
		{8, 0x21, MAKE_HUFFMAN_PAIR(0, 6)},
		{8, 0x22, MAKE_HUFFMAN_PAIR(12, 1)},
		{8, 0x23, MAKE_HUFFMAN_PAIR(11, 1)},
		{8, 0x24, MAKE_HUFFMAN_PAIR(3, 2)},
		{8, 0x25, MAKE_HUFFMAN_PAIR(1, 3)},
		{8, 0x26, MAKE_HUFFMAN_PAIR(0, 5)},
		{8, 0x27, MAKE_HUFFMAN_PAIR(10, 1)},
		{10, 0x008, MAKE_HUFFMAN_PAIR(16, 1)},
		{10, 0x009, MAKE_HUFFMAN_PAIR(5, 2)},
		{10, 0x00A, MAKE_HUFFMAN_PAIR(0, 7)},
		{10, 0x00B, MAKE_HUFFMAN_PAIR(2, 3)},
		{10, 0x00C, MAKE_HUFFMAN_PAIR(1, 4)},
		{10, 0x00D, MAKE_HUFFMAN_PAIR(15, 1)},
		{10, 0x00E, MAKE_HUFFMAN_PAIR(14, 1)},
		{10, 0x00F, MAKE_HUFFMAN_PAIR(4, 2)},
		{12, 0x010, MAKE_HUFFMAN_PAIR(0, 11)},
		{12, 0x011, MAKE_HUFFMAN_PAIR(8, 2)},
		{12, 0x012, MAKE_HUFFMAN_PAIR(4, 3)},
		{12, 0x013, MAKE_HUFFMAN_PAIR(0, 10)},
		{12, 0x014, MAKE_HUFFMAN_PAIR(2, 4)},
		{12, 0x015, MAKE_HUFFMAN_PAIR(7, 2)},
		{12, 0x016, MAKE_HUFFMAN_PAIR(21, 1)},
		{12, 0x017, MAKE_HUFFMAN_PAIR(20, 1)},
		{12, 0x018, MAKE_HUFFMAN_PAIR(0, 9)},
		{12, 0x019, MAKE_HUFFMAN_PAIR(19, 1)},
		{12, 0x01A, MAKE_HUFFMAN_PAIR(18, 1)},
		{12, 0x01B, MAKE_HUFFMAN_PAIR(1, 5)},
		{12, 0x01C, MAKE_HUFFMAN_PAIR(3, 3)},
		{12, 0x01D, MAKE_HUFFMAN_PAIR(0, 8)},
		{12, 0x01E, MAKE_HUFFMAN_PAIR(6, 2)},
		{12, 0x01F, MAKE_HUFFMAN_PAIR(17, 1)},
		{13, 0x0010, MAKE_HUFFMAN_PAIR(10, 2)},
		{13, 0x0011, MAKE_HUFFMAN_PAIR(9, 2)},
		{13, 0x0012, MAKE_HUFFMAN_PAIR(5, 3)},
		{13, 0x0013, MAKE_HUFFMAN_PAIR(3, 4)},
		{13, 0x0014, MAKE_HUFFMAN_PAIR(2, 5)},
		{13, 0x0015, MAKE_HUFFMAN_PAIR(1, 7)},
		{13, 0x0016, MAKE_HUFFMAN_PAIR(1, 6)},
		{13, 0x0017, MAKE_HUFFMAN_PAIR(0, 15)},
		{13, 0x0018, MAKE_HUFFMAN_PAIR(0, 14)},
		{13, 0x0019, MAKE_HUFFMAN_PAIR(0, 13)},
		{13, 0x001A, MAKE_HUFFMAN_PAIR(0, 12)},
		{13, 0x001B, MAKE_HUFFMAN_PAIR(26, 1)},
		{13, 0x001C, MAKE_HUFFMAN_PAIR(25, 1)},
		{13, 0x001D, MAKE_HUFFMAN_PAIR(24, 1)},
		{13, 0x001E, MAKE_HUFFMAN_PAIR(23, 1)},
		{13, 0x001F, MAKE_HUFFMAN_PAIR(22, 1)},
		{14, 0x0010, MAKE_HUFFMAN_PAIR(0, 31)},
		{14, 0x0011, MAKE_HUFFMAN_PAIR(0, 30)},
		{14, 0x0012, MAKE_HUFFMAN_PAIR(0, 29)},
		{14, 0x0013, MAKE_HUFFMAN_PAIR(0, 28)},
		{14, 0x0014, MAKE_HUFFMAN_PAIR(0, 27)},
		{14, 0x0015, MAKE_HUFFMAN_PAIR(0, 26)},
		{14, 0x0016, MAKE_HUFFMAN_PAIR(0, 25)},
		{14, 0x0017, MAKE_HUFFMAN_PAIR(0, 24)},
		{14, 0x0018, MAKE_HUFFMAN_PAIR(0, 23)},
		{14, 0x0019, MAKE_HUFFMAN_PAIR(0, 22)},
		{14, 0x001A, MAKE_HUFFMAN_PAIR(0, 21)},
		{14, 0x001B, MAKE_HUFFMAN_PAIR(0, 20)},
		{14, 0x001C, MAKE_HUFFMAN_PAIR(0, 19)},
		{14, 0x001D, MAKE_HUFFMAN_PAIR(0, 18)},
		{14, 0x001E, MAKE_HUFFMAN_PAIR(0, 17)},
		{14, 0x001F, MAKE_HUFFMAN_PAIR(0, 16)},
		{15, 0x0010, MAKE_HUFFMAN_PAIR(0, 40)},
		{15, 0x0011, MAKE_HUFFMAN_PAIR(0, 39)},
		{15, 0x0012, MAKE_HUFFMAN_PAIR(0, 38)},
		{15, 0x0013, MAKE_HUFFMAN_PAIR(0, 37)},
		{15, 0x0014, MAKE_HUFFMAN_PAIR(0, 36)},
		{15, 0x0015, MAKE_HUFFMAN_PAIR(0, 35)},
		{15, 0x0016, MAKE_HUFFMAN_PAIR(0, 34)},
		{15, 0x0017, MAKE_HUFFMAN_PAIR(0, 33)},
		{15, 0x0018, MAKE_HUFFMAN_PAIR(0, 32)},
		{15, 0x0019, MAKE_HUFFMAN_PAIR(1, 14)},
		{15, 0x001A, MAKE_HUFFMAN_PAIR(1, 13)},
		{15, 0x001B, MAKE_HUFFMAN_PAIR(1, 12)},
		{15, 0x001C, MAKE_HUFFMAN_PAIR(1, 11)},
		{15, 0x001D, MAKE_HUFFMAN_PAIR(1, 10)},
		{15, 0x001E, MAKE_HUFFMAN_PAIR(1, 9)},
		{15, 0x001F, MAKE_HUFFMAN_PAIR(1, 8)},
		{16, 0x0010, MAKE_HUFFMAN_PAIR(1, 18)},
		{16, 0x0011, MAKE_HUFFMAN_PAIR(1, 17)},
		{16, 0x0012, MAKE_HUFFMAN_PAIR(1, 16)},
		{16, 0x0013, MAKE_HUFFMAN_PAIR(1, 15)},
		{16, 0x0014, MAKE_HUFFMAN_PAIR(6, 3)},
		{16, 0x0015, MAKE_HUFFMAN_PAIR(16, 2)},
		{16, 0x0016, MAKE_HUFFMAN_PAIR(15, 2)},
		{16, 0x0017, MAKE_HUFFMAN_PAIR(14, 2)},
		{16, 0x0018, MAKE_HUFFMAN_PAIR(13, 2)},
		{16, 0x0019, MAKE_HUFFMAN_PAIR(12, 2)},
		{16, 0x001A, MAKE_HUFFMAN_PAIR(11, 2)},
		{16, 0x001B, MAKE_HUFFMAN_PAIR(31, 1)},
		{16, 0x001C, MAKE_HUFFMAN_PAIR(30, 1)},
		{16, 0x001D, MAKE_HUFFMAN_PAIR(29, 1)},
		{16, 0x001E, MAKE_HUFFMAN_PAIR(28, 1)},
		{16, 0x001F, MAKE_HUFFMAN_PAIR(27, 1)},
};
#undef MAKE_HUFFMAN_PAIR

static const uint8_t quant_dec[8 * 8] = {
		2,  16, 19, 22, 26, 27, 29, 34,
		16, 16, 22, 24, 27, 29, 34, 37,
		19, 22, 26, 27, 29, 34, 34, 38,
		22, 22, 26, 27, 29, 34, 37, 40,
		22, 26, 27, 29, 32, 35, 40, 48,
		26, 27, 29, 32, 35, 40, 48, 58,
		26, 27, 29, 34, 38, 46, 56, 69,
		27, 29, 35, 38, 46, 56, 69, 83,
};

static const uint8_t dct_zagzig_table[8 * 8] = {
		0x00, 0x01, 0x08, 0x10, 0x09, 0x02, 0x03, 0x0A,
		0x11, 0x18, 0x20, 0x19, 0x12, 0x0B, 0x04, 0x05,
		0x0C, 0x13, 0x1A, 0x21, 0x28, 0x30, 0x29, 0x22,
		0x1B, 0x14, 0x0D, 0x06, 0x07, 0x0E, 0x15, 0x1C,
		0x23, 0x2A, 0x31, 0x38, 0x39, 0x32, 0x2B, 0x24,
		0x1D, 0x16, 0x0F, 0x17, 0x1E, 0x25, 0x2C, 0x33,
		0x3A, 0x3B, 0x34, 0x2D, 0x26, 0x1F, 0x27, 0x2E,
		0x35, 0x3C, 0x3D, 0x36, 0x2F, 0x37, 0x3E, 0x3F,
};

static const int16_t dct_scale_table[8 * 8] = {
		+0x5A82, +0x5A82, +0x5A82, +0x5A82, +0x5A82, +0x5A82, +0x5A82, +0x5A82,
		+0x7D8A, +0x6A6D, +0x471C, +0x18F8, -0x18F9, -0x471D, -0x6A6E, -0x7D8B,
		+0x7641, +0x30FB, -0x30FC, -0x7642, -0x7642, -0x30FC, +0x30FB, +0x7641,
		+0x6A6D, -0x18F9, -0x7D8B, -0x471D, +0x471C, +0x7D8A, +0x18F8, -0x6A6E,
		+0x5A82, -0x5A83, -0x5A83, +0x5A82, +0x5A82, -0x5A83, -0x5A83, +0x5A82,
		+0x471C, -0x7D8B, +0x18F8, +0x6A6D, -0x6A6E, -0x18F9, +0x7D8A, -0x471D,
		+0x30FB, -0x7642, +0x7641, -0x30FC, -0x30FC, +0x7641, -0x7642, +0x30FB,
		+0x18F8, -0x471D, +0x6A6D, -0x7D8B, +0x7D8A, -0x6A6E, +0x471C, -0x18F9,
};

static void init_dct_data(void)
{
	for (int i = 0; i <= 0xFFFF; i++)
	{
		huffman_encoding_map[i] = ((6 + 16) << 24) | ((0x01 << 16) | (i));
	}

	for (size_t i = 0; i < sizeof(huffman_lookup) / sizeof(huffman_lookup[0]); i++)
	{
		int bits = huffman_lookup[i].c_bits + 1;
		uint32_t base_value = huffman_lookup[i].c_value;
		huffman_encoding_map[huffman_lookup[i].u_hword_pos] = (bits << 24) | (base_value << 1) | 0;
		huffman_encoding_map[huffman_lookup[i].u_hword_neg] = (bits << 24) | (base_value << 1) | 1;
	}
}

static bool flush_bits(vid_encoder_state_t *state)
{
	if (state->bits_left < 16)
	{
		state->frame_output[state->bytes_used++] = (uint8_t)state->bits_value;
		if (state->bytes_used >= state->frame_max_size)
		{
			return false;
		}
		state->frame_output[state->bytes_used++] = (uint8_t)(state->bits_value >> 8);
	}
	state->bits_left = 16;
	state->bits_value = 0;
	return true;
}

static bool encode_bits(vid_encoder_state_t *state, int bits, uint32_t val)
{
	assert(val < (1u << bits));

	if (bits > 16)
	{
		if (!encode_bits(state, bits - 16, val >> 16))
		{
			return false;
		}
		bits = 16;
		val &= 0xFFFF;
	}

	if (state->bits_left == 0)
	{
		if (!flush_bits(state))
		{
			return false;
		}
	}

	while (bits > state->bits_left)
	{
		uint32_t outval = val;
		outval >>= bits - state->bits_left;
		assert(outval < (1 << 16));
		assert((state->bits_value & outval) == 0);
		state->bits_value |= (uint16_t)outval;
		bits -= state->bits_left;
		uint32_t mask = (1 << bits) - 1;
		val &= mask;
		if (!flush_bits(state))
		{
			return false;
		}
	}

	if (bits >= 1)
	{
		assert(bits <= 16);
		uint32_t outval = val;
		outval <<= state->bits_left - bits;
		assert(outval < (1 << 16));
		assert((state->bits_value & outval) == 0);
		state->bits_value |= (uint16_t)outval;
		state->bits_left -= bits;
	}

	return true;
}

static bool encode_ac_value(vid_encoder_state_t *state, uint16_t value)
{
	uint32_t outword = huffman_encoding_map[value];
	return encode_bits(state, outword >> 24, outword & 0xFFFFFF);
}

static void transform_dct_block(vid_encoder_state_t *state, float *block)
{
	(void)state;
	float midblock[8 * 8];

	for (int i = 0; i < 8; i++)
	{
		for (int j = 0; j < 8; j++)
		{
			float v = 0.0f;
			for (int k = 0; k < 8; k++)
			{
				v += block[8 * j + k] * (float)dct_scale_table[8 * i + k] / (float)(1 << 16);
			}
			midblock[8 * i + j] = v;
		}
	}
	for (int i = 0; i < 8; i++)
	{
		for (int j = 0; j < 8; j++)
		{
			float v = 0.0f;
			for (int k = 0; k < 8; k++)
			{
				v += midblock[8 * j + k] * (float)dct_scale_table[8 * i + k] / (float)(1 << 16);
			}
			block[8 * i + j] = v;
		}
	}
}

static bool encode_dct_block(vid_encoder_state_t *state, float *block)
{
	int16_t coeffs[64];
	float scale = 8.0f / (float)state->quant_scale;

	for (int i = 0; i < 64; i++)
	{
		float x = block[i];
		if (i)
		{
			x *= scale;
		}

		int v = (int)roundf(x / (float)quant_dec[i]);
		if (v < -0x200)
		{
			v = -0x200;
		}
		if (v > +0x1FF)
		{
			v = +0x1FF;
		}
		coeffs[i] = v;
	}

	if (!encode_bits(state, 10, coeffs[0] & 0x3FF))
	{
		return false;
	}

	uint16_t zero_rle_data[8 * 8];
	int zero_rle_words = 0;
	for (int i = 1, zeroes = 0; i < 64; i++)
	{
		int ri = dct_zagzig_table[i];
		if (coeffs[ri] == 0)
		{
			zeroes++;
		}
		else
		{
			zero_rle_data[zero_rle_words++] = (zeroes << 10) | (coeffs[ri] & 0x3FF);
			zeroes = 0;
			state->uncomp_hwords_used += 1;
		}
	}

	for (int i = 0; i < zero_rle_words; i++)
	{
		if (!encode_ac_value(state, zero_rle_data[i]))
		{
			return false;
		}
	}

	if (!encode_bits(state, 2, 0x2))
	{
		return false;
	}
	state->uncomp_hwords_used += 2;
	return true;
}

bool encode_frame_bs(uint8_t *video_frame, settings_t *settings)
{
	if (psxavenc_is_cancelled(settings))
	{
		return false;
	}

	int pitch = settings->video_width;
	uint8_t *y_plane = video_frame;
	uint8_t *c_plane = y_plane + (settings->video_width * settings->video_height);

	if (!dct_done_init)
	{
		init_dct_data();
		dct_done_init = true;
	}

	int dct_block_count_x = (settings->video_width + 15) / 16;
	int dct_block_count_y = (settings->video_height + 15) / 16;

	if (settings->state_vid.dct_block_lists[0] == NULL)
	{
		int dct_block_size = dct_block_count_x * dct_block_count_y * sizeof(float) * 8 * 8;
		for (int i = 0; i < 6; i++)
		{
			settings->state_vid.dct_block_lists[i] = malloc(dct_block_size);
			if (!settings->state_vid.dct_block_lists[i])
			{
				psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Out of memory allocating DCT block list");
				return false;
			}
		}
	}

	// Rearrange the Y/C planes returned by libswscale into macroblocks
	for (int fx = 0; fx < dct_block_count_x; fx++)
	{
		for (int fy = 0; fy < dct_block_count_y; fy++)
		{
			int block_offs = 64 * (fy * dct_block_count_x + fx);
			float *blocks[6] = {
					settings->state_vid.dct_block_lists[0] + block_offs,
					settings->state_vid.dct_block_lists[1] + block_offs,
					settings->state_vid.dct_block_lists[2] + block_offs,
					settings->state_vid.dct_block_lists[3] + block_offs,
					settings->state_vid.dct_block_lists[4] + block_offs,
					settings->state_vid.dct_block_lists[5] + block_offs,
			};

			for (int y = 0; y < 8; y++)
			{
				for (int x = 0; x < 8; x++)
				{
					int k = y * 8 + x;
					int cx = fx * 8 + x;
					int cy = fy * 8 + y;
					int lx = fx * 16 + x;
					int ly = fy * 16 + y;

					blocks[0][k] = (float)c_plane[pitch * cy + 2 * cx + 0] - 128.0f;
					blocks[1][k] = (float)c_plane[pitch * cy + 2 * cx + 1] - 128.0f;
					blocks[2][k] = (float)y_plane[pitch * (ly + 0) + (lx + 0)] - 128.0f;
					blocks[3][k] = (float)y_plane[pitch * (ly + 0) + (lx + 8)] - 128.0f;
					blocks[4][k] = (float)y_plane[pitch * (ly + 8) + (lx + 0)] - 128.0f;
					blocks[5][k] = (float)y_plane[pitch * (ly + 8) + (lx + 8)] - 128.0f;
				}
			}

			for (int i = 0; i < 6; i++)
			{
				transform_dct_block(&(settings->state_vid), blocks[i]);
			}
		}
	}

	int min_quant = 1;
	if (settings->video_quality == PSX_VIDEO_QUALITY_LOW)
	{
		min_quant = 8;
	}
	else if (settings->video_quality == PSX_VIDEO_QUALITY_MEDIUM)
	{
		min_quant = 4;
	}
	else if (settings->video_quality == PSX_VIDEO_QUALITY_HIGH)
	{
		min_quant = 1;
	}

	for (
			settings->state_vid.quant_scale = min_quant;
			settings->state_vid.quant_scale < 64;
			settings->state_vid.quant_scale++)
	{
		if (psxavenc_is_cancelled(settings))
		{
			return false;
		}

		memset(settings->state_vid.frame_output, 0, settings->state_vid.frame_max_size);

		settings->state_vid.bits_value = 0;
		settings->state_vid.bits_left = 16;
		settings->state_vid.uncomp_hwords_used = 0;
		settings->state_vid.bytes_used = 8;

		bool ok = true;
		for (int fx = 0; ok && (fx < dct_block_count_x); fx++)
		{
			for (int fy = 0; ok && (fy < dct_block_count_y); fy++)
			{
				int block_offs = 64 * (fy * dct_block_count_x + fx);
				float *blocks[6] = {
						settings->state_vid.dct_block_lists[0] + block_offs,
						settings->state_vid.dct_block_lists[1] + block_offs,
						settings->state_vid.dct_block_lists[2] + block_offs,
						settings->state_vid.dct_block_lists[3] + block_offs,
						settings->state_vid.dct_block_lists[4] + block_offs,
						settings->state_vid.dct_block_lists[5] + block_offs,
				};

				for (int i = 0; ok && (i < 6); i++)
				{
					ok = encode_dct_block(&(settings->state_vid), blocks[i]);
				}
			}
		}

		if (!ok)
		{
			continue;
		}
		if (!encode_bits(&(settings->state_vid), 10, 0x1FF))
		{
			continue;
		}
		if (!encode_bits(&(settings->state_vid), 2, 0x2))
		{
			continue;
		}
		if (!flush_bits(&(settings->state_vid)))
		{
			continue;
		}

		settings->state_vid.uncomp_hwords_used += 2;
		settings->state_vid.quant_scale_sum += settings->state_vid.quant_scale;
		break;
	}

	if (settings->state_vid.quant_scale >= 64)
	{
		settings->state_vid.quant_scale = 63;
	}

	settings->state_vid.uncomp_hwords_used = (settings->state_vid.uncomp_hwords_used + 0x3F) & ~0x3F;
	settings->state_vid.blocks_used = (settings->state_vid.uncomp_hwords_used + 1) >> 1;
	if (settings->state_vid.blocks_used > 65535)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ENCODE, "Error: blocks_used (%d) exceeds 65535; MDEC data is too large!", settings->state_vid.blocks_used);
		return false;
	}

	settings->state_vid.bytes_used = (settings->state_vid.bytes_used + 0x3) & ~0x3;

	settings->state_vid.frame_output[0x000] = (uint8_t)settings->state_vid.blocks_used;
	settings->state_vid.frame_output[0x001] = (uint8_t)(settings->state_vid.blocks_used >> 8);
	settings->state_vid.frame_output[0x002] = (uint8_t)0x00;
	settings->state_vid.frame_output[0x003] = (uint8_t)0x38;

	settings->state_vid.frame_output[0x004] = (uint8_t)settings->state_vid.quant_scale;
	settings->state_vid.frame_output[0x005] = (uint8_t)(settings->state_vid.quant_scale >> 8);

	settings->state_vid.frame_output[0x006] = 0x02;
	settings->state_vid.frame_output[0x007] = 0x00;

	retire_av_data(settings, 0, 1);
	return true;
}

void encode_sector_str(uint8_t *video_frames, uint8_t *output, settings_t *settings)
{
	uint8_t header[32];
	memset(header, 0, sizeof(header));

	while (settings->state_vid.frame_data_offset >= settings->state_vid.frame_max_size)
	{
		settings->state_vid.frame_index++;
		settings->state_vid.frame_block_overflow_num += settings->state_vid.frame_block_base_overflow;
		settings->state_vid.frame_max_size = settings->state_vid.frame_block_overflow_num / settings->state_vid.frame_block_overflow_den * 2016;
		settings->state_vid.frame_block_overflow_num %= settings->state_vid.frame_block_overflow_den;
		settings->state_vid.frame_data_offset = 0;
		encode_frame_bs(video_frames, settings);
	}

	header[0x000] = 0x60;
	header[0x001] = 0x01;
	header[0x002] = 0x01;
	header[0x003] = 0x80;

	int chunk_index = settings->state_vid.frame_data_offset / 2016;
	int chunk_count = settings->state_vid.frame_max_size / 2016;
	header[0x004] = (uint8_t)chunk_index;
	header[0x005] = (uint8_t)(chunk_index >> 8);
	header[0x006] = (uint8_t)chunk_count;
	header[0x007] = (uint8_t)(chunk_count >> 8);

	header[0x008] = (uint8_t)settings->state_vid.frame_index;
	header[0x009] = (uint8_t)(settings->state_vid.frame_index >> 8);
	header[0x00A] = (uint8_t)(settings->state_vid.frame_index >> 16);
	header[0x00B] = (uint8_t)(settings->state_vid.frame_index >> 24);

	header[0x010] = (uint8_t)settings->video_width;
	header[0x011] = (uint8_t)(settings->video_width >> 8);
	header[0x012] = (uint8_t)settings->video_height;
	header[0x013] = (uint8_t)(settings->video_height >> 8);

	header[0x014] = (uint8_t)settings->state_vid.blocks_used;
	header[0x015] = (uint8_t)(settings->state_vid.blocks_used >> 8);
	header[0x016] = 0x00;
	header[0x017] = 0x38;

	header[0x018] = (uint8_t)settings->state_vid.quant_scale;
	header[0x019] = (uint8_t)(settings->state_vid.quant_scale >> 8);

	header[0x01A] = 0x02;
	header[0x01B] = 0x00;

	header[0x00C] = (uint8_t)settings->state_vid.bytes_used;
	header[0x00D] = (uint8_t)(settings->state_vid.bytes_used >> 8);
	header[0x00E] = (uint8_t)(settings->state_vid.bytes_used >> 16);
	header[0x00F] = (uint8_t)(settings->state_vid.bytes_used >> 24);

	if (settings->format == FORMAT_STR2CD)
	{
		memcpy(output + 0x018, header, sizeof(header));
		memcpy(output + 0x018 + 0x020, settings->state_vid.frame_output + settings->state_vid.frame_data_offset, 2016);
	}
	else
	{
		memcpy(output + 0x008, header, sizeof(header));
		memcpy(output + 0x008 + 0x020, settings->state_vid.frame_output + settings->state_vid.frame_data_offset, 2016);
	}

	settings->state_vid.frame_data_offset += 2016;
}
