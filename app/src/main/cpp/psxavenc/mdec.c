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

#include <pthread.h>
#include <sys/resource.h>
#include "common.h"

#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#define PSX_HAS_NEON 1
#else
#define PSX_HAS_NEON 0
#endif

enum {
	INDEX_CR = 0,
	INDEX_CB = 1,
	INDEX_Y  = 2
};

// high 8 bits = bit count, low 24 bits = value
static uint32_t huffman_encoding_map[0x10000];
static uint32_t dc_huffman_encoding_map[0x200 * 3];
static float inv_quant_dec_zz[64];
static float dz_luma_zz[64] __attribute__((aligned(16)));
static float dz_chroma_zz[64] __attribute__((aligned(16)));
static pthread_once_t dct_init_once = PTHREAD_ONCE_INIT;

#define HUFFMAN_CODE(bits, value) (((uint32_t)(bits) << 24) | (uint32_t)(value))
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

static const struct {
	int c_bits;
	uint32_t c_value;
	int dc_bits;
} dc_c_huffman_tree[] = {
	{2, 0x1,  0},
	{2, 0x2,  1},
	{3, 0x6,  2},
	{4, 0xE,  3},
	{5, 0x1E, 4},
	{6, 0x3E, 5},
	{7, 0x7E, 6},
	{8, 0xFE, 7}
};

static const struct {
	int c_bits;
	uint32_t c_value;
	int dc_bits;
} dc_y_huffman_tree[] = {
	{2, 0x0,  0},
	{2, 0x1,  1},
	{3, 0x5,  2},
	{3, 0x6,  3},
	{4, 0xE,  4},
	{5, 0x1E, 5},
	{6, 0x3E, 6},
	{7, 0x7E, 7}
};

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

// PS1 MDEC cosine constants scaled by 1/65536 (exact match to dct_scale_table / 65536.0f)
#define MDEC_C1 (32138.0f / 65536.0f)
#define MDEC_C2 (30273.0f / 65536.0f)
#define MDEC_C3 (27245.0f / 65536.0f)
#define MDEC_C4 (23170.0f / 65536.0f)
#define MDEC_C5 (18204.0f / 65536.0f)
#define MDEC_C6 (12539.0f / 65536.0f)
#define MDEC_C7 ( 6392.0f / 65536.0f)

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

	dc_huffman_encoding_map[(INDEX_CR << 9) | 0] = HUFFMAN_CODE(2, 0x0);
	dc_huffman_encoding_map[(INDEX_CB << 9) | 0] = HUFFMAN_CODE(2, 0x0);
	dc_huffman_encoding_map[(INDEX_Y  << 9) | 0] = HUFFMAN_CODE(3, 0x4);

	for (size_t i = 0; i < sizeof(dc_c_huffman_tree) / sizeof(dc_c_huffman_tree[0]); i++)
	{
		int dc_bits = dc_c_huffman_tree[i].dc_bits;
		int bits = dc_c_huffman_tree[i].c_bits + 1 + dc_bits;
		uint32_t base_value = dc_c_huffman_tree[i].c_value;
		int pos_offset = 1 << dc_bits;
		int neg_offset = pos_offset * 2 - 1;

		for (int j = 0; j < (1 << dc_bits); j++)
		{
			int pos = (j + pos_offset) & 0x1FF;
			int neg = (j - neg_offset) & 0x1FF;
			uint32_t pos_code = HUFFMAN_CODE(bits, (base_value << (dc_bits + 1)) | (1u << dc_bits) | (uint32_t)j);
			uint32_t neg_code = HUFFMAN_CODE(bits, (base_value << (dc_bits + 1)) | (0u << dc_bits) | (uint32_t)j);

			dc_huffman_encoding_map[(INDEX_CR << 9) | pos] = pos_code;
			dc_huffman_encoding_map[(INDEX_CR << 9) | neg] = neg_code;
			dc_huffman_encoding_map[(INDEX_CB << 9) | pos] = pos_code;
			dc_huffman_encoding_map[(INDEX_CB << 9) | neg] = neg_code;
		}
	}

	for (size_t i = 0; i < sizeof(dc_y_huffman_tree) / sizeof(dc_y_huffman_tree[0]); i++)
	{
		int dc_bits = dc_y_huffman_tree[i].dc_bits;
		int bits = dc_y_huffman_tree[i].c_bits + 1 + dc_bits;
		uint32_t base_value = dc_y_huffman_tree[i].c_value;
		int pos_offset = 1 << dc_bits;
		int neg_offset = pos_offset * 2 - 1;

		for (int j = 0; j < (1 << dc_bits); j++)
		{
			int pos = (j + pos_offset) & 0x1FF;
			int neg = (j - neg_offset) & 0x1FF;

			dc_huffman_encoding_map[(INDEX_Y << 9) | pos] =
				HUFFMAN_CODE(bits, (base_value << (dc_bits + 1)) | (1u << dc_bits) | (uint32_t)j);
			dc_huffman_encoding_map[(INDEX_Y << 9) | neg] =
				HUFFMAN_CODE(bits, (base_value << (dc_bits + 1)) | (0u << dc_bits) | (uint32_t)j);
		}
	}

	for (int i = 0; i < 64; i++)
	{
		inv_quant_dec_zz[i] = 1.0f / (float)quant_dec[dct_zagzig_table[i]];

		// Gentle perceptual deadzone thresholds (used ONLY during RDO compression trials,
		// never on initial passes) so gradients & chroma edges stay smooth and block-free.
		if (i < 16)
			dz_luma_zz[i] = 0.0f;
		else if (i < 34)
			dz_luma_zz[i] = 0.48f;
		else
			dz_luma_zz[i] = 0.56f;

		if (i < 8)
			dz_chroma_zz[i] = 0.0f;
		else if (i < 24)
			dz_chroma_zz[i] = 0.52f;
		else
			dz_chroma_zz[i] = 0.62f;
	}
}

static inline void store_zigzag_block(float * restrict dst_zz, const float * restrict src_dct)
{
	for (int i = 0; i < 64; i++)
	{
		dst_zz[i] = src_dct[dct_zagzig_table[i]];
	}
}

#if PSX_HAS_NEON

static inline void neon_transpose_4x4(
	float32x4_t *r0,
	float32x4_t *r1,
	float32x4_t *r2,
	float32x4_t *r3
)
{
	float32x4x2_t t01 = vtrnq_f32(*r0, *r1);
	float32x4x2_t t23 = vtrnq_f32(*r2, *r3);
	*r0 = vcombine_f32(vget_low_f32(t01.val[0]), vget_low_f32(t23.val[0]));
	*r1 = vcombine_f32(vget_low_f32(t01.val[1]), vget_low_f32(t23.val[1]));
	*r2 = vcombine_f32(vget_high_f32(t01.val[0]), vget_high_f32(t23.val[0]));
	*r3 = vcombine_f32(vget_high_f32(t01.val[1]), vget_high_f32(t23.val[1]));
}

static inline void neon_transpose_8x8(float32x4_t L[8], float32x4_t H[8])
{
	neon_transpose_4x4(&L[0], &L[1], &L[2], &L[3]);
	neon_transpose_4x4(&L[4], &L[5], &L[6], &L[7]);
	neon_transpose_4x4(&H[0], &H[1], &H[2], &H[3]);
	neon_transpose_4x4(&H[4], &H[5], &H[6], &H[7]);

	// Swap bottom-left 4x4 (L[4..7]) with top-right 4x4 (H[0..3])
	for (int i = 0; i < 4; i++)
	{
		float32x4_t tmp = L[4 + i];
		L[4 + i] = H[i];
		H[i] = tmp;
	}
}

static inline void neon_dct_1d_cols(float32x4_t r[8])
{
	const float32x4_t c1 = vdupq_n_f32(MDEC_C1);
	const float32x4_t c2 = vdupq_n_f32(MDEC_C2);
	const float32x4_t c3 = vdupq_n_f32(MDEC_C3);
	const float32x4_t c4 = vdupq_n_f32(MDEC_C4);
	const float32x4_t c5 = vdupq_n_f32(MDEC_C5);
	const float32x4_t c6 = vdupq_n_f32(MDEC_C6);
	const float32x4_t c7 = vdupq_n_f32(MDEC_C7);

	float32x4_t s0 = vaddq_f32(r[0], r[7]);
	float32x4_t d0 = vsubq_f32(r[0], r[7]);
	float32x4_t s1 = vaddq_f32(r[1], r[6]);
	float32x4_t d1 = vsubq_f32(r[1], r[6]);
	float32x4_t s2 = vaddq_f32(r[2], r[5]);
	float32x4_t d2 = vsubq_f32(r[2], r[5]);
	float32x4_t s3 = vaddq_f32(r[3], r[4]);
	float32x4_t d3 = vsubq_f32(r[3], r[4]);

	float32x4_t a0 = vaddq_f32(s0, s3);
	float32x4_t b0 = vsubq_f32(s0, s3);
	float32x4_t a1 = vaddq_f32(s1, s2);
	float32x4_t b1 = vsubq_f32(s1, s2);

	r[0] = vmulq_f32(c4, vaddq_f32(a0, a1));
	r[4] = vmulq_f32(c4, vsubq_f32(a0, a1));
	r[2] = vmlaq_f32(vmulq_f32(c2, b0), c6, b1);
	r[6] = vmlsq_f32(vmulq_f32(c6, b0), c2, b1);

	r[1] = vmlaq_f32(vmlaq_f32(vmlaq_f32(vmulq_f32(c1, d0), c3, d1), c5, d2), c7, d3);
	r[3] = vmlsq_f32(vmlsq_f32(vmlsq_f32(vmulq_f32(c3, d0), c7, d1), c1, d2), c5, d3);
	r[5] = vmlaq_f32(vmlaq_f32(vmlsq_f32(vmulq_f32(c5, d0), c1, d1), c7, d2), c3, d3);
	r[7] = vmlsq_f32(vmlaq_f32(vmlsq_f32(vmulq_f32(c7, d0), c5, d1), c3, d2), c1, d3);
}

static inline void transform_dct_block_to_zz_neon(
	float32x4_t L[8],
	float32x4_t H[8],
	float * restrict dst_zz
)
{
	float dct_tmp[64] __attribute__((aligned(16)));

	neon_dct_1d_cols(L);
	neon_dct_1d_cols(H);
	neon_transpose_8x8(L, H);
	neon_dct_1d_cols(L);
	neon_dct_1d_cols(H);
	neon_transpose_8x8(L, H);

	for (int v = 0; v < 8; v++)
	{
		vst1q_f32(dct_tmp + v * 8 + 0, L[v]);
		vst1q_f32(dct_tmp + v * 8 + 4, H[v]);
	}

	store_zigzag_block(dst_zz, dct_tmp);
}

#else

/*
 * Scalar fallback: Fast 2D separable even/odd butterfly DCT matching PlayStation MDEC dct_scale_table.
 */
static inline void transform_dct_block_fast_to_zz(float * restrict block, float * restrict dst_zz)
{
	float mid[64];

	// Pass 1: 1D DCT along each row j, writing transposed to mid[freq * 8 + j]
	for (int j = 0; j < 8; j++)
	{
		const float *r = block + 8 * j;
		float s0 = r[0] + r[7], d0 = r[0] - r[7];
		float s1 = r[1] + r[6], d1 = r[1] - r[6];
		float s2 = r[2] + r[5], d2 = r[2] - r[5];
		float s3 = r[3] + r[4], d3 = r[3] - r[4];

		float a0 = s0 + s3, b0 = s0 - s3;
		float a1 = s1 + s2, b1 = s1 - s2;

		mid[0 * 8 + j] = MDEC_C4 * (a0 + a1);
		mid[4 * 8 + j] = MDEC_C4 * (a0 - a1);
		mid[2 * 8 + j] = MDEC_C2 * b0 + MDEC_C6 * b1;
		mid[6 * 8 + j] = MDEC_C6 * b0 - MDEC_C2 * b1;

		mid[1 * 8 + j] = MDEC_C1 * d0 + MDEC_C3 * d1 + MDEC_C5 * d2 + MDEC_C7 * d3;
		mid[3 * 8 + j] = MDEC_C3 * d0 - MDEC_C7 * d1 - MDEC_C1 * d2 - MDEC_C5 * d3;
		mid[5 * 8 + j] = MDEC_C5 * d0 - MDEC_C1 * d1 + MDEC_C7 * d2 + MDEC_C3 * d3;
		mid[7 * 8 + j] = MDEC_C7 * d0 - MDEC_C5 * d1 + MDEC_C3 * d2 - MDEC_C1 * d3;
	}

	// Pass 2: 1D DCT along each row j of mid, writing transposed back to block[freq * 8 + j]
	for (int j = 0; j < 8; j++)
	{
		const float *r = mid + 8 * j;
		float s0 = r[0] + r[7], d0 = r[0] - r[7];
		float s1 = r[1] + r[6], d1 = r[1] - r[6];
		float s2 = r[2] + r[5], d2 = r[2] - r[5];
		float s3 = r[3] + r[4], d3 = r[3] - r[4];

		float a0 = s0 + s3, b0 = s0 - s3;
		float a1 = s1 + s2, b1 = s1 - s2;

		block[0 * 8 + j] = MDEC_C4 * (a0 + a1);
		block[4 * 8 + j] = MDEC_C4 * (a0 - a1);
		block[2 * 8 + j] = MDEC_C2 * b0 + MDEC_C6 * b1;
		block[6 * 8 + j] = MDEC_C6 * b0 - MDEC_C2 * b1;

		block[1 * 8 + j] = MDEC_C1 * d0 + MDEC_C3 * d1 + MDEC_C5 * d2 + MDEC_C7 * d3;
		block[3 * 8 + j] = MDEC_C3 * d0 - MDEC_C7 * d1 - MDEC_C1 * d2 - MDEC_C5 * d3;
		block[5 * 8 + j] = MDEC_C5 * d0 - MDEC_C1 * d1 + MDEC_C7 * d2 + MDEC_C3 * d3;
		block[7 * 8 + j] = MDEC_C7 * d0 - MDEC_C5 * d1 + MDEC_C3 * d2 - MDEC_C1 * d3;
	}

	store_zigzag_block(dst_zz, block);
}

#endif

/* ============================================================================
 * Phone-Safe Persistent Thread Pool for DCT & Bitstream Quantize+RLE+Huffman
 * Scales dynamically up to 6 threads (ncpu - 2) at nice +6 priority so encoding
 * saturates big/little cores rapidly while keeping Android UI responsive.
 * ============================================================================ */

#define MDEC_MAX_WORKERS 5
#define MDEC_MAX_SLICES (MDEC_MAX_WORKERS + 1)

typedef enum {
	MDEC_JOB_DCT = 0,
	MDEC_JOB_ENCODE = 1
} mdec_job_type_t;

typedef struct {
	const uint8_t *y_plane;
	const uint8_t *u_plane;
	const uint8_t *v_plane;
	int luma_pitch;
	int chroma_pitch;
	int mb_w;
	int mb_h;
	float *dct_lists[6];
} mdec_dct_job_t;

typedef struct {
	uint16_t *words;
	int words_cap;
	int word_count;
	uint64_t acc;
	int bits_in_acc;
	int uncomp_hwords;
	bool ok;
} mdec_slice_out_t;

typedef struct {
	int mb_w;
	int mb_h;
	float * const *dct_lists;
	const float *qmul_zz;
	bool use_deadzone;
	int luma_shed_cutoff;
	int chroma_shed_cutoff;
	bool check_uncomp_limit;
} mdec_encode_job_t;

struct mdec_thread_pool_s {
	int num_workers;
	pthread_t threads[MDEC_MAX_WORKERS];
	pthread_mutex_t mutex;
	pthread_cond_t work_cv;
	pthread_cond_t done_cv;
	uint64_t generation;
	int active_workers;
	bool shutdown;
	mdec_job_type_t job_type;
	mdec_dct_job_t dct_job;
	mdec_encode_job_t encode_job;
	mdec_slice_out_t slices[MDEC_MAX_SLICES];
};

typedef struct {
	mdec_thread_pool_t *pool;
	int worker_id;
} mdec_worker_arg_t;

static void run_dct_column_slice(const mdec_dct_job_t *job, int fx_start, int fx_end)
{
	const uint8_t *y_plane = job->y_plane;
	const uint8_t *u_plane = job->u_plane;
	const uint8_t *v_plane = job->v_plane;
	const int luma_pitch = job->luma_pitch;
	const int chroma_pitch = job->chroma_pitch;
	const int mb_h = job->mb_h;

#if PSX_HAS_NEON
	const float32x4_t bias128 = vdupq_n_f32(128.0f);
#endif

	for (int fx = fx_start; fx < fx_end; fx++)
	{
		const int cx_base = fx * 8;
		const int lx_base = fx * 16;

		for (int fy = 0; fy < mb_h; fy++)
		{
			// Column-major order (fx * mb_h + fy) matches MDEC bitstream traversal sequentially
			const int block_offs = 64 * (fx * mb_h + fy);
			float * restrict b0 = job->dct_lists[0] + block_offs;
			float * restrict b1 = job->dct_lists[1] + block_offs;
			float * restrict b2 = job->dct_lists[2] + block_offs;
			float * restrict b3 = job->dct_lists[3] + block_offs;
			float * restrict b4 = job->dct_lists[4] + block_offs;
			float * restrict b5 = job->dct_lists[5] + block_offs;

			const int cy_base = fy * 8;
			const int ly_base = fy * 16;

#if PSX_HAS_NEON
			float32x4_t L0[8], H0[8];
			float32x4_t L1[8], H1[8];
			float32x4_t L2[8], H2[8];
			float32x4_t L3[8], H3[8];
			float32x4_t L4[8], H4[8];
			float32x4_t L5[8], H5[8];

			for (int y = 0; y < 8; y++)
			{
				const uint8_t *v_row = v_plane + chroma_pitch * (cy_base + y) + cx_base;
				const uint8_t *u_row = u_plane + chroma_pitch * (cy_base + y) + cx_base;
				const uint8_t *y_top = y_plane + luma_pitch * (ly_base + y) + lx_base;
				const uint8_t *y_bot = y_plane + luma_pitch * (ly_base + y + 8) + lx_base;

				uint16x8_t v16 = vmovl_u8(vld1_u8(v_row));
				L0[y] = vsubq_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(v16))), bias128);
				H0[y] = vsubq_f32(vcvtq_f32_u32(vmovl_u16(vget_high_u16(v16))), bias128);

				uint16x8_t u16 = vmovl_u8(vld1_u8(u_row));
				L1[y] = vsubq_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(u16))), bias128);
				H1[y] = vsubq_f32(vcvtq_f32_u32(vmovl_u16(vget_high_u16(u16))), bias128);

				uint8x16_t yt = vld1q_u8(y_top);
				uint16x8_t yt_lo = vmovl_u8(vget_low_u8(yt));
				uint16x8_t yt_hi = vmovl_u8(vget_high_u8(yt));
				L2[y] = vsubq_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(yt_lo))), bias128);
				H2[y] = vsubq_f32(vcvtq_f32_u32(vmovl_u16(vget_high_u16(yt_lo))), bias128);
				L3[y] = vsubq_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(yt_hi))), bias128);
				H3[y] = vsubq_f32(vcvtq_f32_u32(vmovl_u16(vget_high_u16(yt_hi))), bias128);

				uint8x16_t yb = vld1q_u8(y_bot);
				uint16x8_t yb_lo = vmovl_u8(vget_low_u8(yb));
				uint16x8_t yb_hi = vmovl_u8(vget_high_u8(yb));
				L4[y] = vsubq_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(yb_lo))), bias128);
				H4[y] = vsubq_f32(vcvtq_f32_u32(vmovl_u16(vget_high_u16(yb_lo))), bias128);
				L5[y] = vsubq_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(yb_hi))), bias128);
				H5[y] = vsubq_f32(vcvtq_f32_u32(vmovl_u16(vget_high_u16(yb_hi))), bias128);
			}

			transform_dct_block_to_zz_neon(L0, H0, b0);
			transform_dct_block_to_zz_neon(L1, H1, b1);
			transform_dct_block_to_zz_neon(L2, H2, b2);
			transform_dct_block_to_zz_neon(L3, H3, b3);
			transform_dct_block_to_zz_neon(L4, H4, b4);
			transform_dct_block_to_zz_neon(L5, H5, b5);
#else
			float tmp0[64], tmp1[64], tmp2[64], tmp3[64], tmp4[64], tmp5[64];

			for (int y = 0; y < 8; y++)
			{
				const uint8_t *v_row = v_plane + chroma_pitch * (cy_base + y) + cx_base;
				const uint8_t *u_row = u_plane + chroma_pitch * (cy_base + y) + cx_base;
				const uint8_t *y_top = y_plane + luma_pitch * (ly_base + y) + lx_base;
				const uint8_t *y_bot = y_plane + luma_pitch * (ly_base + y + 8) + lx_base;
				const int row_off = y * 8;

				for (int x = 0; x < 8; x++)
				{
					tmp0[row_off + x] = (float)v_row[x] - 128.0f;
					tmp1[row_off + x] = (float)u_row[x] - 128.0f;
					tmp2[row_off + x] = (float)y_top[x] - 128.0f;
					tmp3[row_off + x] = (float)y_top[x + 8] - 128.0f;
					tmp4[row_off + x] = (float)y_bot[x] - 128.0f;
					tmp5[row_off + x] = (float)y_bot[x + 8] - 128.0f;
				}
			}

			transform_dct_block_fast_to_zz(tmp0, b0);
			transform_dct_block_fast_to_zz(tmp1, b1);
			transform_dct_block_fast_to_zz(tmp2, b2);
			transform_dct_block_fast_to_zz(tmp3, b3);
			transform_dct_block_fast_to_zz(tmp4, b4);
			transform_dct_block_fast_to_zz(tmp5, b5);
#endif
		}
	}
}

static void run_encode_column_slice(const mdec_encode_job_t *job, int fx_start, int fx_end, mdec_slice_out_t *out);

static void *mdec_worker_main(void *arg)
{
	mdec_worker_arg_t *warg = (mdec_worker_arg_t *)arg;
	mdec_thread_pool_t *pool = warg->pool;
	int wid = warg->worker_id;
	free(warg);

	// Keep compute priority below Android UI & RenderThread so touch/compositor stay completely smooth
	setpriority(PRIO_PROCESS, 0, 6);

	uint64_t seen_gen = 0;
	for (;;)
	{
		pthread_mutex_lock(&pool->mutex);
		while (!pool->shutdown && pool->generation == seen_gen)
		{
			pthread_cond_wait(&pool->work_cv, &pool->mutex);
		}
		if (pool->shutdown)
		{
			pthread_mutex_unlock(&pool->mutex);
			break;
		}
		seen_gen = pool->generation;
		mdec_job_type_t jtype = pool->job_type;
		mdec_dct_job_t dct_job = pool->dct_job;
		mdec_encode_job_t enc_job = pool->encode_job;
		int total_slices = pool->num_workers + 1;
		pthread_mutex_unlock(&pool->mutex);

		int slice_id = wid + 1;
		int mb_w = (jtype == MDEC_JOB_DCT) ? dct_job.mb_w : enc_job.mb_w;
		int fx_start = (mb_w * slice_id) / total_slices;
		int fx_end = (mb_w * (slice_id + 1)) / total_slices;

		if (jtype == MDEC_JOB_DCT)
		{
			if (fx_start < fx_end)
			{
				run_dct_column_slice(&dct_job, fx_start, fx_end);
			}
		}
		else
		{
			mdec_slice_out_t *out = &pool->slices[slice_id];
			run_encode_column_slice(&enc_job, fx_start, fx_end, out);
		}

		pthread_mutex_lock(&pool->mutex);
		pool->active_workers--;
		if (pool->active_workers == 0)
		{
			pthread_cond_signal(&pool->done_cv);
		}
		pthread_mutex_unlock(&pool->mutex);
	}
	return NULL;
}

static mdec_thread_pool_t *mdec_get_or_create_pool(vid_encoder_state_t *state, int mb_w)
{
	if (state->thread_pool != NULL)
	{
		return state->thread_pool;
	}

	long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
	// Leave ~2 cores for Android UI & FFmpeg decoder, up to 6 concurrent MDEC threads
	int target_total = (ncpu > 3) ? (int)(ncpu - 2) : (int)ncpu;
	if (target_total < 2) target_total = 2;
	if (target_total > (MDEC_MAX_WORKERS + 1)) target_total = MDEC_MAX_WORKERS + 1;
	if (mb_w < 8) target_total = 1;

	int num_workers = target_total - 1;
	if (num_workers <= 0)
	{
		return NULL;
	}
	if (num_workers > MDEC_MAX_WORKERS)
	{
		num_workers = MDEC_MAX_WORKERS;
	}

	mdec_thread_pool_t *pool = (mdec_thread_pool_t *)calloc(1, sizeof(mdec_thread_pool_t));
	if (pool == NULL)
	{
		return NULL;
	}

	pthread_mutex_init(&pool->mutex, NULL);
	pthread_cond_init(&pool->work_cv, NULL);
	pthread_cond_init(&pool->done_cv, NULL);

	int started = 0;
	for (int i = 0; i < num_workers; i++)
	{
		mdec_worker_arg_t *arg = (mdec_worker_arg_t *)malloc(sizeof(mdec_worker_arg_t));
		if (arg == NULL) break;
		arg->pool = pool;
		arg->worker_id = i;
		if (pthread_create(&pool->threads[started], NULL, mdec_worker_main, arg) == 0)
		{
			started++;
		}
		else
		{
			free(arg);
			break;
		}
	}

	if (started == 0)
	{
		pthread_cond_destroy(&pool->done_cv);
		pthread_cond_destroy(&pool->work_cv);
		pthread_mutex_destroy(&pool->mutex);
		free(pool);
		return NULL;
	}

	pool->num_workers = started;
	state->thread_pool = pool;
	return pool;
}

void mdec_destroy_thread_pool(vid_encoder_state_t *state)
{
	if (state == NULL || state->thread_pool == NULL)
	{
		return;
	}
	mdec_thread_pool_t *pool = state->thread_pool;
	state->thread_pool = NULL;

	pthread_mutex_lock(&pool->mutex);
	pool->shutdown = true;
	pthread_cond_broadcast(&pool->work_cv);
	pthread_mutex_unlock(&pool->mutex);

	for (int i = 0; i < pool->num_workers; i++)
	{
		pthread_join(pool->threads[i], NULL);
	}

	for (int i = 0; i < MDEC_MAX_SLICES; i++)
	{
		free(pool->slices[i].words);
		pool->slices[i].words = NULL;
		pool->slices[i].words_cap = 0;
	}

	pthread_cond_destroy(&pool->done_cv);
	pthread_cond_destroy(&pool->work_cv);
	pthread_mutex_destroy(&pool->mutex);
	free(pool);
}

static bool mdec_ensure_slice_buffers(mdec_thread_pool_t *pool, int total_slices, int max_bytes)
{
	int needed_words = (max_bytes / 2) + 256;
	if (needed_words > 262144)
	{
		needed_words = 262144;
	}
	for (int i = 0; i < total_slices; i++)
	{
		if (pool->slices[i].words_cap < needed_words)
		{
			uint16_t *nb = (uint16_t *)realloc(pool->slices[i].words, (size_t)needed_words * sizeof(uint16_t));
			if (nb == NULL)
			{
				return false;
			}
			pool->slices[i].words = nb;
			pool->slices[i].words_cap = needed_words;
		}
	}
	return true;
}

/* ============================================================================
 * Fast 64-bit Bitstream Writer & NEON-Vectorized Quantize+RLE+Huffman Block Coder
 * ============================================================================ */

typedef struct {
	uint8_t *out;
	int pos;
	int max_bytes;
	uint64_t acc;
	int bits_in_acc;
	int uncomp_hwords;
} fast_bitwriter_t;

static inline bool bw_put_bits(fast_bitwriter_t *bw, int nbits, uint32_t val)
{
	bw->acc = (bw->acc << nbits) | (uint64_t)val;
	bw->bits_in_acc += nbits;

	while (bw->bits_in_acc >= 16)
	{
		if (bw->pos + 2 > bw->max_bytes)
		{
			return false;
		}
		bw->bits_in_acc -= 16;
		uint16_t word = (uint16_t)(bw->acc >> bw->bits_in_acc);
		bw->out[bw->pos++] = (uint8_t)(word & 0xFFu);
		bw->out[bw->pos++] = (uint8_t)(word >> 8);
	}
	return true;
}

static inline bool bw_flush(fast_bitwriter_t *bw)
{
	if (bw->bits_in_acc > 0)
	{
		if (bw->pos + 2 > bw->max_bytes)
		{
			return false;
		}
		uint16_t word = (uint16_t)(bw->acc << (16 - bw->bits_in_acc));
		bw->out[bw->pos++] = (uint8_t)(word & 0xFFu);
		bw->out[bw->pos++] = (uint8_t)(word >> 8);
		bw->bits_in_acc = 0;
		bw->acc = 0;
	}
	return true;
}

static inline bool sbw_put_bits(mdec_slice_out_t *sbw, int nbits, uint32_t val)
{
	sbw->acc = (sbw->acc << nbits) | (uint64_t)val;
	sbw->bits_in_acc += nbits;

	while (sbw->bits_in_acc >= 16)
	{
		if (sbw->word_count >= sbw->words_cap)
		{
			return false;
		}
		sbw->bits_in_acc -= 16;
		sbw->words[sbw->word_count++] = (uint16_t)(sbw->acc >> sbw->bits_in_acc);
	}
	return true;
}

static inline bool bw_append_slice(fast_bitwriter_t * restrict bw, const mdec_slice_out_t * restrict s)
{
	int n = s->word_count;
	if (bw->pos + n * 2 > bw->max_bytes)
	{
		return false;
	}
	int shift = bw->bits_in_acc;
	if (shift == 0)
	{
		if (n > 0)
		{
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
			memcpy(bw->out + bw->pos, s->words, (size_t)n * sizeof(uint16_t));
#else
			uint8_t * restrict dst = bw->out + bw->pos;
			const uint16_t * restrict src = s->words;
			for (int k = 0; k < n; k++)
			{
				uint16_t w = src[k];
				dst[2 * k + 0] = (uint8_t)(w & 0xFFu);
				dst[2 * k + 1] = (uint8_t)(w >> 8);
			}
#endif
			bw->pos += n * 2;
		}
	}
	else
	{
		uint64_t acc = bw->acc & ((1ULL << shift) - 1ULL);
		uint8_t * restrict dst = bw->out + bw->pos;
		const uint16_t * restrict src = s->words;
		for (int k = 0; k < n; k++)
		{
			acc = (acc << 16) | (uint64_t)src[k];
			uint16_t w = (uint16_t)(acc >> shift);
			dst[2 * k + 0] = (uint8_t)(w & 0xFFu);
			dst[2 * k + 1] = (uint8_t)(w >> 8);
		}
		bw->pos += n * 2;
		bw->acc = acc & ((1ULL << shift) - 1ULL);
	}

	if (s->bits_in_acc > 0)
	{
		uint32_t tail = (uint32_t)(s->acc & ((1ULL << s->bits_in_acc) - 1ULL));
		if (!bw_put_bits(bw, s->bits_in_acc, tail))
		{
			return false;
		}
	}
	return true;
}

static inline int clamp_mdec_coeff(int v)
{
	if (v < -0x200) return -0x200;
	if (v > +0x1FE) return +0x1FE; // +0x1FF reserved as v2 end-of-frame marker
	return v;
}

static inline void quantize_block_zz(
	const float * restrict block_zz,
	const float * restrict qmul_zz,
	const float * restrict dz_zz,
	int shed_cutoff,
	int32_t out_q[64]
)
{
#if PSX_HAS_NEON
	const int32x4_t min_v = vdupq_n_s32(-0x200);
	const int32x4_t max_v = vdupq_n_s32(+0x1FE);
#ifndef __aarch64__
	const float32x4_t zero = vdupq_n_f32(0.0f);
	const float32x4_t pos_half = vdupq_n_f32(0.5f);
	const float32x4_t neg_half = vdupq_n_f32(-0.5f);
#endif
	for (int i = 0; i < 64; i += 4)
	{
		float32x4_t v = vmulq_f32(vld1q_f32(block_zz + i), vld1q_f32(qmul_zz + i));
		if (dz_zz != NULL)
		{
			float32x4_t abs_v = vabsq_f32(v);
			uint32x4_t keep = vcgeq_f32(abs_v, vld1q_f32(dz_zz + i));
			v = vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(v), keep));
		}
#ifdef __aarch64__
		int32x4_t qi = vcvtnq_s32_f32(v);
#else
		uint32x4_t is_neg = vcltq_f32(v, zero);
		float32x4_t rounded = vaddq_f32(v, vbslq_f32(is_neg, neg_half, pos_half));
		int32x4_t qi = vcvtq_s32_f32(rounded);
#endif
		qi = vmaxq_s32(qi, min_v);
		qi = vminq_s32(qi, max_v);
		vst1q_s32(out_q + i, qi);
	}
#else
	for (int i = 0; i < 64; i++)
	{
		float v = block_zz[i] * qmul_zz[i];
		if (dz_zz != NULL && fabsf(v) < dz_zz[i])
		{
			out_q[i] = 0;
		}
		else
		{
			out_q[i] = clamp_mdec_coeff((int)lrintf(v));
		}
	}
#endif

	if (shed_cutoff < 64)
	{
		for (int i = shed_cutoff; i < 64; i++)
		{
			if (out_q[i] == 1 || out_q[i] == -1)
			{
				out_q[i] = 0;
			}
		}
	}
}

static inline bool encode_dct_block_fast_v2(
	fast_bitwriter_t * restrict bw,
	const float * restrict block_zz,
	const float * restrict qmul_zz,
	const float * restrict dz_zz,
	int shed_cutoff
)
{
	int32_t qcoeff[64] __attribute__((aligned(16)));
	quantize_block_zz(block_zz, qmul_zz, dz_zz, shed_cutoff, qcoeff);

	if (!bw_put_bits(bw, 10, (uint32_t)(qcoeff[0] & 0x3FF)))
	{
		return false;
	}

	int zeroes = 0;
	for (int i = 1; i < 64; i++)
	{
		int v = qcoeff[i];
		if (v == 0)
		{
			zeroes++;
		}
		else
		{
			uint16_t rle_key = (uint16_t)((zeroes << 10) | (v & 0x3FF));
			uint32_t code = huffman_encoding_map[rle_key];
			if (!bw_put_bits(bw, (int)(code >> 24), code & 0xFFFFFFu))
			{
				return false;
			}
			zeroes = 0;
			bw->uncomp_hwords += 1;
		}
	}

	if (!bw_put_bits(bw, 2, 0x2u))
	{
		return false;
	}
	bw->uncomp_hwords += 2;
	return true;
}

static inline bool encode_dct_block_fast_v3(
	fast_bitwriter_t * restrict bw,
	const float * restrict block_zz,
	const float * restrict qmul_zz,
	const float * restrict dz_zz,
	int shed_cutoff,
	int index,
	int last_dc_values[3],
	int video_codec
)
{
	int32_t qcoeff[64] __attribute__((aligned(16)));
	quantize_block_zz(block_zz, qmul_zz, dz_zz, shed_cutoff, qcoeff);

	int dc = qcoeff[0];
	int diff = dc - last_dc_values[index];
	int delta = (diff >= 0) ? ((diff + 2) >> 2) : -((-diff + 2) >> 2);
	last_dc_values[index] += delta * 4;

	if (video_codec == BS_CODEC_V3DC)
	{
		if (delta < -0x80)
			delta += 0x100;
		else if (delta > +0x80)
			delta -= 0x100;
	}

	uint32_t dc_code = dc_huffman_encoding_map[(index << 9) | (delta & 0x1FF)];
	if (!bw_put_bits(bw, (int)(dc_code >> 24), dc_code & 0xFFFFFFu))
	{
		return false;
	}

	int zeroes = 0;
	for (int i = 1; i < 64; i++)
	{
		int v = qcoeff[i];
		if (v == 0)
		{
			zeroes++;
		}
		else
		{
			uint16_t rle_key = (uint16_t)((zeroes << 10) | (v & 0x3FF));
			uint32_t code = huffman_encoding_map[rle_key];
			if (!bw_put_bits(bw, (int)(code >> 24), code & 0xFFFFFFu))
			{
				return false;
			}
			zeroes = 0;
			bw->uncomp_hwords += 1;
		}
	}

	if (!bw_put_bits(bw, 2, 0x2u))
	{
		return false;
	}
	bw->uncomp_hwords += 2;
	return true;
}

static inline bool encode_dct_block_slice_v2(
	mdec_slice_out_t * restrict sbw,
	const float * restrict block_zz,
	const float * restrict qmul_zz,
	const float * restrict dz_zz,
	int shed_cutoff
)
{
	int32_t qcoeff[64] __attribute__((aligned(16)));
	quantize_block_zz(block_zz, qmul_zz, dz_zz, shed_cutoff, qcoeff);

	if (!sbw_put_bits(sbw, 10, (uint32_t)(qcoeff[0] & 0x3FF)))
	{
		return false;
	}

	int zeroes = 0;
	for (int i = 1; i < 64; i++)
	{
		int v = qcoeff[i];
		if (v == 0)
		{
			zeroes++;
		}
		else
		{
			uint16_t rle_key = (uint16_t)((zeroes << 10) | (v & 0x3FF));
			uint32_t code = huffman_encoding_map[rle_key];
			if (!sbw_put_bits(sbw, (int)(code >> 24), code & 0xFFFFFFu))
			{
				return false;
			}
			zeroes = 0;
			sbw->uncomp_hwords += 1;
		}
	}

	if (!sbw_put_bits(sbw, 2, 0x2u))
	{
		return false;
	}
	sbw->uncomp_hwords += 2;
	return true;
}

static void run_encode_column_slice(const mdec_encode_job_t *job, int fx_start, int fx_end, mdec_slice_out_t *out)
{
	out->word_count = 0;
	out->acc = 0;
	out->bits_in_acc = 0;
	out->uncomp_hwords = 0;
	out->ok = true;

	const int mb_h = job->mb_h;
	const float *qmul_zz = job->qmul_zz;
	const float *dz_c = job->use_deadzone ? dz_chroma_zz : NULL;
	const float *dz_y = job->use_deadzone ? dz_luma_zz : NULL;
	const int cut_c = job->chroma_shed_cutoff;
	const int cut_y = job->luma_shed_cutoff;

	for (int fx = fx_start; fx < fx_end; fx++)
	{
		for (int fy = 0; fy < mb_h; fy++)
		{
			int block_offs = 64 * (fx * mb_h + fy);
			for (int i = 0; i < 6; i++)
			{
				const float *dz = (i < 2) ? dz_c : dz_y;
				int cut = (i < 2) ? cut_c : cut_y;
				if (!encode_dct_block_slice_v2(out, job->dct_lists[i] + block_offs, qmul_zz, dz, cut))
				{
					out->ok = false;
					return;
				}
			}
			if (job->check_uncomp_limit && out->uncomp_hwords >= 131007)
			{
				out->ok = false;
				return;
			}
		}
	}
}

static bool try_encode_frame_with_q(
	settings_t *settings,
	mdec_thread_pool_t *pool,
	const mdec_dct_job_t *dct_job,
	int dct_block_count_x,
	int dct_block_count_y,
	int video_codec,
	uint32_t end_of_block,
	bool use_parallel_encode,
	int qscale,
	bool use_deadzone,
	int luma_shed_cutoff,
	int chroma_shed_cutoff,
	int max_bytes_limit
)
{
	float qmul_zz[64] __attribute__((aligned(16)));
	float scale = 8.0f / (float)qscale;
	qmul_zz[0] = inv_quant_dec_zz[0];
	for (int i = 1; i < 64; i++)
	{
		qmul_zz[i] = scale * inv_quant_dec_zz[i];
	}

	fast_bitwriter_t bw;
	bw.out = settings->state_vid.frame_output;
	bw.pos = 8;
	bw.max_bytes = max_bytes_limit;
	bw.acc = 0;
	bw.bits_in_acc = 0;
	bw.uncomp_hwords = 0;

	if (use_parallel_encode)
	{
		int total_slices = pool->num_workers + 1;

		pthread_mutex_lock(&pool->mutex);
		pool->job_type = MDEC_JOB_ENCODE;
		pool->encode_job.mb_w = dct_block_count_x;
		pool->encode_job.mb_h = dct_block_count_y;
		pool->encode_job.dct_lists = dct_job->dct_lists;
		pool->encode_job.qmul_zz = qmul_zz;
		pool->encode_job.use_deadzone = use_deadzone;
		pool->encode_job.luma_shed_cutoff = luma_shed_cutoff;
		pool->encode_job.chroma_shed_cutoff = chroma_shed_cutoff;
		pool->encode_job.check_uncomp_limit = (qscale < 63);
		pool->active_workers = pool->num_workers;
		pool->generation++;
		pthread_cond_broadcast(&pool->work_cv);
		pthread_mutex_unlock(&pool->mutex);

		int fx_end = dct_block_count_x / total_slices;
		run_encode_column_slice(&pool->encode_job, 0, fx_end, &pool->slices[0]);

		pthread_mutex_lock(&pool->mutex);
		while (pool->active_workers > 0)
		{
			pthread_cond_wait(&pool->done_cv, &pool->mutex);
		}
		pthread_mutex_unlock(&pool->mutex);

		int total_uncomp_hwords = 0;
		for (int s = 0; s < total_slices; s++)
		{
			if (!pool->slices[s].ok)
			{
				return false;
			}
			total_uncomp_hwords += pool->slices[s].uncomp_hwords;
		}

		int uncomp_hwords = (total_uncomp_hwords + 2 + 0x3F) & ~0x3F;
		int blocks_used = (uncomp_hwords + 1) >> 1;
		if (blocks_used > 65535 && qscale < 63)
		{
			return false;
		}

		for (int s = 0; s < total_slices; s++)
		{
			if (!bw_append_slice(&bw, &pool->slices[s]))
			{
				return false;
			}
		}
		if (!bw_put_bits(&bw, 10, end_of_block)) return false;
		if (!bw_put_bits(&bw, 2, 0x2u)) return false;
		if (!bw_flush(&bw)) return false;

		settings->state_vid.quant_scale = qscale;
		settings->state_vid.bytes_used = bw.pos;
		settings->state_vid.uncomp_hwords_used = uncomp_hwords;
		settings->state_vid.blocks_used = blocks_used;
		return true;
	}
	else
	{
		const float *dz_c = use_deadzone ? dz_chroma_zz : NULL;
		const float *dz_y = use_deadzone ? dz_luma_zz : NULL;
		bool check_limit = (qscale < 63);
		int last_dc_values[3] = { 0, 0, 0 };

		for (int fx = 0; fx < dct_block_count_x; fx++)
		{
			for (int fy = 0; fy < dct_block_count_y; fy++)
			{
				int block_offs = 64 * (fx * dct_block_count_y + fy);
				if (video_codec == BS_CODEC_V2)
				{
					for (int i = 0; i < 6; i++)
					{
						const float *dz = (i < 2) ? dz_c : dz_y;
						int cut = (i < 2) ? chroma_shed_cutoff : luma_shed_cutoff;
						if (!encode_dct_block_fast_v2(&bw, dct_job->dct_lists[i] + block_offs, qmul_zz, dz, cut))
						{
							return false;
						}
					}
				}
				else
				{
					for (int i = 0; i < 6; i++)
					{
						int index = (i > INDEX_Y) ? INDEX_Y : i;
						const float *dz = (i < 2) ? dz_c : dz_y;
						int cut = (i < 2) ? chroma_shed_cutoff : luma_shed_cutoff;
						if (!encode_dct_block_fast_v3(&bw, dct_job->dct_lists[i] + block_offs, qmul_zz, dz, cut, index, last_dc_values, video_codec))
						{
							return false;
						}
					}
				}
				if (check_limit && bw.uncomp_hwords >= 131007)
				{
					return false;
				}
			}
		}

		if (!bw_put_bits(&bw, 10, end_of_block)) return false;
		if (video_codec == BS_CODEC_V2)
		{
			if (!bw_put_bits(&bw, 2, 0x2u)) return false;
		}
		if (!bw_flush(&bw)) return false;

		int uncomp_hwords = (bw.uncomp_hwords + 2 + 0x3F) & ~0x3F;
		int blocks_used = (uncomp_hwords + 1) >> 1;
		if (blocks_used > 65535 && qscale < 63)
		{
			return false;
		}

		settings->state_vid.quant_scale = qscale;
		settings->state_vid.bytes_used = bw.pos;
		settings->state_vid.uncomp_hwords_used = uncomp_hwords;
		settings->state_vid.blocks_used = blocks_used;
		return true;
	}
}

static int compute_auto_quality_start_q(
	settings_t *settings,
	const mdec_dct_job_t *dct_job,
	int mb_w,
	int mb_h
)
{
	int total_mbs = mb_w * mb_h;
	if (total_mbs <= 0)
	{
		return 2;
	}

	int step = (total_mbs > 900) ? (total_mbs / 600) : 1;
	int sampled = 0;
	double sum_low_ac = 0.0;
	double sum_high_ac = 0.0;
	double sum_chroma_ac = 0.0;

	for (int idx = 0; idx < total_mbs; idx += step)
	{
		int offs = idx * 64;
		double mb_low = 0.0;
		double mb_high = 0.0;
		for (int b = 2; b < 6; b++)
		{
			const float *zz = dct_job->dct_lists[b] + offs;
			for (int k = 1; k <= 12; k++)
			{
				mb_low += (double)fabsf(zz[k]);
			}
			for (int k = 15; k < 44; k += 2)
			{
				mb_high += (double)fabsf(zz[k]);
			}
		}
		double mb_chr = 0.0;
		for (int b = 0; b < 2; b++)
		{
			const float *zz = dct_job->dct_lists[b] + offs;
			for (int k = 1; k <= 10; k++)
			{
				mb_chr += (double)fabsf(zz[k]);
			}
		}
		sum_low_ac += mb_low;
		sum_high_ac += mb_high;
		sum_chroma_ac += mb_chr;
		sampled++;
	}

	if (sampled <= 0)
	{
		return 2;
	}

	double avg_low = sum_low_ac / (double)sampled;
	double avg_high = sum_high_ac / (double)sampled;
	double avg_chr = sum_chroma_ac / (double)sampled;

	// Buffer health in [0.0, 1.0]: >0.5 means buffered surplus available for High (q1-q3);
	// <0.25 means buffer is tightening so Auto blends toward Low (q6-q8) to avoid block spikes.
	float buf_ratio = 0.72f;
	if (settings->state_vid.fixed_frame_budget)
	{
		int span = settings->state_vid.max_sector_bank + settings->state_vid.max_sector_borrow;
		if (span > 0)
		{
			buf_ratio = (float)(settings->state_vid.sector_bank + settings->state_vid.max_sector_borrow) / (float)span;
			if (buf_ratio < 0.0f) buf_ratio = 0.0f;
			if (buf_ratio > 1.0f) buf_ratio = 1.0f;
		}
	}

	// Instant target Q in [1..8]:
	// - Rich low/chroma edges with healthy buffer -> High (q1-q2)
	// - Very busy/noisy texture or tight buffer -> mixes toward Low (q5-q8)
	int instant_q = 2;
	if (settings->state_vid.fixed_frame_budget)
	{
		if (buf_ratio >= 0.65f)
		{
			instant_q = (avg_high > 620.0) ? 3 : 1;
		}
		else if (buf_ratio >= 0.40f)
		{
			if (avg_high > 580.0)
				instant_q = 5;
			else if (avg_low > 520.0 || avg_chr > 140.0)
				instant_q = 2;
			else
				instant_q = 3;
		}
		else if (buf_ratio >= 0.22f)
		{
			instant_q = (avg_high > 450.0) ? 7 : 5;
		}
		else
		{
			instant_q = (avg_low < 180.0) ? 6 : 8;
		}
	}
	else
	{
		// Whole-frame HD formats (str2/str2cd/sbs2): mix High (q1-q2) on detailed scenes
		// and compact Low (q5-q8) on very simple/flat or heavily noisy frames.
		if (avg_low > 420.0 || avg_chr > 120.0)
			instant_q = (avg_high > 700.0) ? 3 : 1;
		else if (avg_low > 180.0)
			instant_q = (avg_high > 500.0) ? 5 : 3;
		else
			instant_q = 7;
	}

	int prev_q = settings->state_vid.auto_prev_target_q;
	if (prev_q < 1 || prev_q > 8) prev_q = 2;
	int smoothed_q = (instant_q * 2 + prev_q + 1) / 3;
	if (smoothed_q < 1) smoothed_q = 1;
	if (smoothed_q > 8) smoothed_q = 8;
	settings->state_vid.auto_prev_target_q = smoothed_q;
	return smoothed_q;
}

static bool search_best_q_within_limit(
	settings_t *settings,
	mdec_thread_pool_t *pool,
	const mdec_dct_job_t *dct_job,
	int dct_block_count_x,
	int dct_block_count_y,
	int video_codec,
	uint32_t end_of_block,
	bool use_parallel_encode,
	int start_q,
	int q_init,
	int q_upper,
	int max_bytes_limit,
	int *out_best_q,
	bool *out_last_was_best
)
{
	int best_q = -1;
	bool last_was_best = false;

	if (q_init < start_q) q_init = start_q;
	if (q_init > q_upper) q_init = q_upper;

	if (try_encode_frame_with_q(
			settings, pool, dct_job, dct_block_count_x, dct_block_count_y,
			video_codec, end_of_block, use_parallel_encode, q_init, false, 64, 64, max_bytes_limit))
	{
		best_q = q_init;
		last_was_best = true;

		if (q_init > start_q)
		{
			if (try_encode_frame_with_q(
					settings, pool, dct_job, dct_block_count_x, dct_block_count_y,
					video_codec, end_of_block, use_parallel_encode, q_init - 1, false, 64, 64, max_bytes_limit))
			{
				best_q = q_init - 1;
				last_was_best = true;

				if (best_q > start_q)
				{
					int lo = start_q;
					int hi = best_q - 1;
					while (lo <= hi)
					{
						if (psxavenc_is_cancelled(settings)) return false;
						int mid = lo + ((hi - lo) >> 1);
						if (try_encode_frame_with_q(
								settings, pool, dct_job, dct_block_count_x, dct_block_count_y,
								video_codec, end_of_block, use_parallel_encode, mid, false, 64, 64, max_bytes_limit))
						{
							best_q = mid;
							last_was_best = true;
							hi = mid - 1;
						}
						else
						{
							last_was_best = false;
							lo = mid + 1;
						}
					}
				}
			}
			else
			{
				last_was_best = false;
			}
		}
	}
	else if (q_init < q_upper)
	{
		int lo = q_init + 1;
		int hi = q_upper;
		while (lo <= hi)
		{
			if (psxavenc_is_cancelled(settings)) return false;
			int mid = lo + ((hi - lo) >> 1);
			if (try_encode_frame_with_q(
					settings, pool, dct_job, dct_block_count_x, dct_block_count_y,
					video_codec, end_of_block, use_parallel_encode, mid, false, 64, 64, max_bytes_limit))
			{
				best_q = mid;
				last_was_best = true;
				hi = mid - 1;
			}
			else
			{
				last_was_best = false;
				lo = mid + 1;
			}
		}
	}

	*out_best_q = best_q;
	*out_last_was_best = last_was_best;
	return true;
}

bool encode_frame_bs(uint8_t *video_frame, settings_t *settings)
{
	if (video_frame == NULL)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ENCODE, "Null video frame buffer passed to MDEC encoder");
		return false;
	}

	if ((settings->video_width % 16) != 0 || (settings->video_height % 16) != 0)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ARGS, "Video dimensions (%dx%d) must be multiples of 16",
			settings->video_width, settings->video_height);
		return false;
	}

	int luma_pitch = settings->video_width;
	int chroma_pitch = settings->video_width / 2;
	int plane_size = luma_pitch * settings->video_height;
	const uint8_t *y_plane = video_frame;
	const uint8_t *u_plane = y_plane + plane_size;
	const uint8_t *v_plane = u_plane + (plane_size / 4);

	pthread_once(&dct_init_once, init_dct_data);

	int dct_block_count_x = (settings->video_width + 15) / 16;
	int dct_block_count_y = (settings->video_height + 15) / 16;

	if (settings->state_vid.dct_block_lists[0] == NULL)
	{
		size_t dct_block_size = (size_t)dct_block_count_x * (size_t)dct_block_count_y * sizeof(float) * 8 * 8;
		for (int i = 0; i < 6; i++)
		{
			settings->state_vid.dct_block_lists[i] = (float *)malloc(dct_block_size);
			if (settings->state_vid.dct_block_lists[i] == NULL)
			{
				psxavenc_set_error(settings, PSXAVENC_ERR_ALLOC, "Failed to allocate DCT macroblock buffer (%zu bytes)", dct_block_size);
				return false;
			}
		}
	}

	if (psxavenc_is_cancelled(settings))
	{
		return false;
	}

	// Parallelize macroblock extraction & fast NEON butterfly 2D-DCT across phone-safe worker pool
	mdec_dct_job_t dct_job;
	dct_job.y_plane = y_plane;
	dct_job.u_plane = u_plane;
	dct_job.v_plane = v_plane;
	dct_job.luma_pitch = luma_pitch;
	dct_job.chroma_pitch = chroma_pitch;
	dct_job.mb_w = dct_block_count_x;
	dct_job.mb_h = dct_block_count_y;
	for (int i = 0; i < 6; i++)
	{
		dct_job.dct_lists[i] = settings->state_vid.dct_block_lists[i];
	}

	mdec_thread_pool_t *pool = mdec_get_or_create_pool(&(settings->state_vid), dct_block_count_x);
	if (pool != NULL)
	{
		pthread_mutex_lock(&pool->mutex);
		pool->job_type = MDEC_JOB_DCT;
		pool->dct_job = dct_job;
		pool->active_workers = pool->num_workers;
		pool->generation++;
		pthread_cond_broadcast(&pool->work_cv);
		pthread_mutex_unlock(&pool->mutex);

		int total_slices = pool->num_workers + 1;
		int fx_end = dct_block_count_x / total_slices;
		if (fx_end > 0)
		{
			run_dct_column_slice(&dct_job, 0, fx_end);
		}

		pthread_mutex_lock(&pool->mutex);
		while (pool->active_workers > 0)
		{
			pthread_cond_wait(&pool->done_cv, &pool->mutex);
		}
		pthread_mutex_unlock(&pool->mutex);
	}
	else
	{
		run_dct_column_slice(&dct_job, 0, dct_block_count_x);
	}

	int start_q = settings->state_vid.min_quant_scale;
	if (settings->video_quality == PSX_VIDEO_QUALITY_AUTO)
	{
		start_q = compute_auto_quality_start_q(settings, &dct_job, dct_block_count_x, dct_block_count_y);
	}
	if (start_q < 1) start_q = 1;
	if (start_q > 63) start_q = 63;

	const int video_codec = settings->video_codec;
	const uint32_t end_of_block = (video_codec == BS_CODEC_V2) ? 0x1FFu : 0x3FFu;
	const bool fixed_budget = settings->state_vid.fixed_frame_budget;
	const int hard_max_bytes = settings->state_vid.frame_max_size;
	const int soft_max_bytes = (fixed_budget && settings->state_vid.frame_soft_max_size > 0 &&
								settings->state_vid.frame_soft_max_size <= hard_max_bytes)
		? settings->state_vid.frame_soft_max_size
		: hard_max_bytes;

	// BS v2 macroblocks have independent DC values so slice-parallel VLC encoding is safe;
	// BS v3 / v3dc carry sequential DC prediction across macroblocks and stream via 64-bit fast_bitwriter_t.
	bool use_parallel_encode = (video_codec == BS_CODEC_V2) && (pool != NULL) &&
		mdec_ensure_slice_buffers(pool, pool->num_workers + 1, hard_max_bytes);

	int q_soft_limit = 3;
	if (settings->video_quality == PSX_VIDEO_QUALITY_MEDIUM)
		q_soft_limit = 5;
	else if (settings->video_quality == PSX_VIDEO_QUALITY_LOW)
		q_soft_limit = 10;
	else if (settings->video_quality == PSX_VIDEO_QUALITY_AUTO)
		q_soft_limit = (start_q + 2 < 8) ? (start_q + 2) : 8;

	int active_max_bytes = soft_max_bytes;
	int best_q = -1;
	bool last_was_best = false;

	if (!search_best_q_within_limit(
			settings, pool, &dct_job, dct_block_count_x, dct_block_count_y,
			video_codec, end_of_block, use_parallel_encode,
			start_q, settings->state_vid.prev_quant_scale, 63, soft_max_bytes,
			&best_q, &last_was_best))
	{
		return false;
	}

	// If soft sector target forced high quant_scale (blocky) and VBR reservoir headroom exists,
	// unlock hard_max_bytes to pull quant_scale down smoothly.
	if (fixed_budget && hard_max_bytes > soft_max_bytes && (best_q < 0 || best_q > q_soft_limit))
	{
		int hard_upper = (best_q > start_q) ? (best_q - 1) : 63;
		int hard_init = (q_soft_limit < hard_upper) ? q_soft_limit : hard_upper;
		int hard_best_q = -1;
		bool hard_last_was_best = false;

		if (!search_best_q_within_limit(
				settings, pool, &dct_job, dct_block_count_x, dct_block_count_y,
				video_codec, end_of_block, use_parallel_encode,
				start_q, hard_init, hard_upper, hard_max_bytes,
				&hard_best_q, &hard_last_was_best))
		{
			return false;
		}

		if (hard_best_q > 0 && (best_q < 0 || hard_best_q < best_q))
		{
			best_q = hard_best_q;
			last_was_best = hard_last_was_best;
			active_max_bytes = hard_max_bytes;
		}
		else
		{
			// Probe overwrote frame_output; mark dirty so final encode restores best_q cleanly
			last_was_best = false;
		}
	}

	if (best_q < 0)
	{
		settings->state_vid.quant_scale = 64;
		psxavenc_set_error(settings, PSXAVENC_ERR_ENCODE,
			"Frame %d exceeded frame_max_size (%d bytes) even at maximum quantization scale 63",
			settings->state_vid.frame_index, hard_max_bytes);
		return false;
	}

	// Multi-step perceptual RDO AC-shedding pass for CD-budget formats:
	// lowers quant_scale up to 3 steps below best_q by pruning tiny +/-1 high-frequency AC coeffs
	// while keeping DC and low/mid frequencies crisp (prevents 8x8 staircase macroblocking).
	bool rdo_fitted = false;
	if (fixed_budget && best_q > start_q)
	{
		int rdo_budget = (best_q > q_soft_limit && hard_max_bytes > active_max_bytes)
			? hard_max_bytes
			: active_max_bytes;
		int max_steps = (best_q - start_q < 3) ? (best_q - start_q) : 3;
		int rdo_best_q = best_q;
		int rdo_best_luma_cut = 64;
		int rdo_best_chroma_cut = 64;

		for (int step_q = best_q - 1; step_q >= best_q - max_steps; step_q--)
		{
			if (psxavenc_is_cancelled(settings)) return false;

			static const int luma_cuts[3] = { 46, 34, 24 };
			static const int chroma_cuts[3] = { 28, 20, 14 };
			bool step_ok = false;

			for (int lvl = 0; lvl < 3; lvl++)
			{
				if (try_encode_frame_with_q(
						settings, pool, &dct_job, dct_block_count_x, dct_block_count_y,
						video_codec, end_of_block, use_parallel_encode,
						step_q, true, luma_cuts[lvl], chroma_cuts[lvl], rdo_budget))
				{
					rdo_best_q = step_q;
					rdo_best_luma_cut = luma_cuts[lvl];
					rdo_best_chroma_cut = chroma_cuts[lvl];
					active_max_bytes = rdo_budget;
					last_was_best = true;
					rdo_fitted = true;
					step_ok = true;
					break;
				}
				last_was_best = false;
			}
			if (!step_ok)
			{
				break;
			}
		}

		if (rdo_fitted)
		{
			best_q = rdo_best_q;
			if (!last_was_best)
			{
				if (!try_encode_frame_with_q(
						settings, pool, &dct_job, dct_block_count_x, dct_block_count_y,
						video_codec, end_of_block, use_parallel_encode,
						best_q, true, rdo_best_luma_cut, rdo_best_chroma_cut, active_max_bytes))
				{
					psxavenc_set_error(settings, PSXAVENC_ERR_ENCODE,
						"Failed to re-encode frame %d at RDO quant_scale %d",
						settings->state_vid.frame_index, best_q);
					return false;
				}
				last_was_best = true;
			}
		}
	}

	if (!last_was_best && !rdo_fitted)
	{
		if (!try_encode_frame_with_q(
				settings, pool, &dct_job, dct_block_count_x, dct_block_count_y,
				video_codec, end_of_block, use_parallel_encode, best_q, false, 64, 64, active_max_bytes))
		{
			psxavenc_set_error(settings, PSXAVENC_ERR_ENCODE,
				"Failed to re-encode frame %d at quant_scale %d",
				settings->state_vid.frame_index, best_q);
			return false;
		}
	}

	settings->state_vid.quant_scale = best_q;
	settings->state_vid.prev_quant_scale = best_q;
	settings->state_vid.quant_scale_sum += best_q;

	if (settings->state_vid.blocks_used > 65535)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ENCODE,
			"Error: blocks_used (%d) exceeds 65535; MDEC data is too large! Try a lower resolution (e.g. <= 720x416).",
			settings->state_vid.blocks_used);
		return false;
	}

	// Zero-pad only the 0..3 trailing bytes needed for 4-byte alignment
	while ((settings->state_vid.bytes_used & 3) != 0 &&
		   settings->state_vid.bytes_used < settings->state_vid.frame_max_size)
	{
		settings->state_vid.frame_output[settings->state_vid.bytes_used++] = 0;
	}

	// For fixed-size frames (SBS/SBS2 or CD-budget STR), zero any remaining unused tail once
	if ((settings->state_vid.fixed_frame_budget ||
		 settings->format == FORMAT_SBS ||
		 settings->format == FORMAT_SBS2) &&
		settings->state_vid.bytes_used < settings->state_vid.frame_max_size)
	{
		memset(
			settings->state_vid.frame_output + settings->state_vid.bytes_used,
			0,
			(size_t)(settings->state_vid.frame_max_size - settings->state_vid.bytes_used)
		);
	}

	// MDEC command (size of decompressed MDEC data)
	settings->state_vid.frame_output[0x000] = (uint8_t)settings->state_vid.blocks_used;
	settings->state_vid.frame_output[0x001] = (uint8_t)(settings->state_vid.blocks_used >> 8);
	settings->state_vid.frame_output[0x002] = (uint8_t)0x00;
	settings->state_vid.frame_output[0x003] = (uint8_t)0x38;

	// Quantization scale
	settings->state_vid.frame_output[0x004] = (uint8_t)settings->state_vid.quant_scale;
	settings->state_vid.frame_output[0x005] = (uint8_t)(settings->state_vid.quant_scale >> 8);

	// BS version
	settings->state_vid.frame_output[0x006] = (video_codec == BS_CODEC_V2) ? 0x02 : 0x03;
	settings->state_vid.frame_output[0x007] = 0x00;

	retire_av_data(settings, 0, 1);
	return true;
}

bool encode_sector_str(uint8_t *video_frames, uint8_t *output, settings_t *settings)
{
	uint8_t header[32];
	memset(header, 0, sizeof(header));

	while (settings->state_vid.frame_data_offset >= settings->state_vid.frame_max_size)
	{
		settings->state_vid.frame_index++;
		settings->state_vid.frame_block_overflow_num += settings->state_vid.frame_block_base_overflow;
		settings->state_vid.frame_max_size = (settings->state_vid.frame_block_overflow_num / settings->state_vid.frame_block_overflow_den) * 2016;
		settings->state_vid.frame_block_overflow_num %= settings->state_vid.frame_block_overflow_den;
		settings->state_vid.frame_soft_max_size = settings->state_vid.frame_max_size;
		settings->state_vid.frame_data_offset = 0;
		if (!encode_frame_bs(video_frames, settings))
		{
			return false;
		}
	}

	header[0x000] = 0x60;
	header[0x001] = 0x01;
	header[0x002] = (uint8_t)settings->str_video_id;
	header[0x003] = (uint8_t)(settings->str_video_id >> 8);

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

	header[0x00C] = (uint8_t)settings->state_vid.bytes_used;
	header[0x00D] = (uint8_t)(settings->state_vid.bytes_used >> 8);
	header[0x00E] = (uint8_t)(settings->state_vid.bytes_used >> 16);
	header[0x00F] = (uint8_t)(settings->state_vid.bytes_used >> 24);

	header[0x010] = (uint8_t)settings->video_width;
	header[0x011] = (uint8_t)(settings->video_width >> 8);
	header[0x012] = (uint8_t)settings->video_height;
	header[0x013] = (uint8_t)(settings->video_height >> 8);

	memcpy(header + 0x014, settings->state_vid.frame_output, 8);

	int offset = 0x008;
	if (settings->format == FORMAT_STRCD || settings->format == FORMAT_STR2CD)
		offset = 0x018;
	else if (settings->format == FORMAT_STRV)
		offset = 0x000;

	memcpy(output + offset, header, sizeof(header));
	memcpy(output + offset + 0x020, settings->state_vid.frame_output + settings->state_vid.frame_data_offset, 2016);

	settings->state_vid.frame_data_offset += 2016;
	return true;
}
