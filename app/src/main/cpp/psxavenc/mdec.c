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

enum {
	INDEX_CR = 0,
	INDEX_CB = 1,
	INDEX_Y  = 2
};

// high 8 bits = bit count, low 24 bits = value
static uint32_t huffman_encoding_map[0x10000];
static uint32_t dc_huffman_encoding_map[0x200 * 3];
static float inv_quant_dec[64];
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
		inv_quant_dec[i] = 1.0f / (float)quant_dec[i];
	}
}

/*
 * Fast 2D separable even/odd butterfly DCT matching PlayStation MDEC dct_scale_table.
 * Eliminates all float divisions and reduces multiplies by ~3x compared to naive matrix multiply.
 */
static inline void transform_dct_block_fast(float * restrict block)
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
}

/* ============================================================================
 * Phone-Safe Persistent Thread Pool for DCT & Bitstream Quantize+RLE+Huffman
 * Uses at most half the device's cores (capped at 4) at nice +6 priority so
 * encoding flies while keeping Android UI & touch response completely freeze-free.
 * ============================================================================ */

#define MDEC_MAX_WORKERS 3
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

	for (int fx = fx_start; fx < fx_end; fx++)
	{
		const int cx_base = fx * 8;
		const int lx_base = fx * 16;

		for (int fy = 0; fy < mb_h; fy++)
		{
			// Column-major order (fx * mb_h + fy) matches MDEC bitstream traversal sequentially
			const int block_offs = 64 * (fx * mb_h + fy);
			float *b0 = job->dct_lists[0] + block_offs;
			float *b1 = job->dct_lists[1] + block_offs;
			float *b2 = job->dct_lists[2] + block_offs;
			float *b3 = job->dct_lists[3] + block_offs;
			float *b4 = job->dct_lists[4] + block_offs;
			float *b5 = job->dct_lists[5] + block_offs;

			const int cy_base = fy * 8;
			const int ly_base = fy * 16;

			for (int y = 0; y < 8; y++)
			{
				const uint8_t *v_row = v_plane + chroma_pitch * (cy_base + y) + cx_base;
				const uint8_t *u_row = u_plane + chroma_pitch * (cy_base + y) + cx_base;
				const uint8_t *y_top = y_plane + luma_pitch * (ly_base + y) + lx_base;
				const uint8_t *y_bot = y_plane + luma_pitch * (ly_base + y + 8) + lx_base;
				const int row_off = y * 8;

				for (int x = 0; x < 8; x++)
				{
					b0[row_off + x] = (float)v_row[x] - 128.0f;
					b1[row_off + x] = (float)u_row[x] - 128.0f;
					b2[row_off + x] = (float)y_top[x] - 128.0f;
					b3[row_off + x] = (float)y_top[x + 8] - 128.0f;
					b4[row_off + x] = (float)y_bot[x] - 128.0f;
					b5[row_off + x] = (float)y_bot[x + 8] - 128.0f;
				}
			}

			transform_dct_block_fast(b0);
			transform_dct_block_fast(b1);
			transform_dct_block_fast(b2);
			transform_dct_block_fast(b3);
			transform_dct_block_fast(b4);
			transform_dct_block_fast(b5);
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
	// Total active DCT threads = num_workers + 1 (caller). Keep <= half of device cores, max 4 total.
	int target_total = (int)(ncpu / 2);
	if (target_total < 2) target_total = 2;
	if (target_total > 4) target_total = 4;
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
 * Fast 64-bit Bitstream Writer & Single-Pass Quantize+RLE+Huffman Block Coder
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

static inline bool encode_dct_block_fast_v2(
	fast_bitwriter_t * restrict bw,
	const float * restrict block,
	const float * restrict qmul_zz
)
{
	int dc = clamp_mdec_coeff((int)lrintf(block[0] * qmul_zz[0]));
	if (!bw_put_bits(bw, 10, (uint32_t)(dc & 0x3FF)))
	{
		return false;
	}

	int zeroes = 0;
	for (int i = 1; i < 64; i++)
	{
		int ri = dct_zagzig_table[i];
		int v = clamp_mdec_coeff((int)lrintf(block[ri] * qmul_zz[i]));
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
	const float * restrict block,
	const float * restrict qmul_zz,
	int index,
	int last_dc_values[3],
	int video_codec
)
{
	int dc = clamp_mdec_coeff((int)lrintf(block[0] * qmul_zz[0]));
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
		int ri = dct_zagzig_table[i];
		int v = clamp_mdec_coeff((int)lrintf(block[ri] * qmul_zz[i]));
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
	const float * restrict block,
	const float * restrict qmul_zz
)
{
	int dc = clamp_mdec_coeff((int)lrintf(block[0] * qmul_zz[0]));
	if (!sbw_put_bits(sbw, 10, (uint32_t)(dc & 0x3FF)))
	{
		return false;
	}

	int zeroes = 0;
	for (int i = 1; i < 64; i++)
	{
		int ri = dct_zagzig_table[i];
		int v = clamp_mdec_coeff((int)lrintf(block[ri] * qmul_zz[i]));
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

	for (int fx = fx_start; fx < fx_end; fx++)
	{
		for (int fy = 0; fy < mb_h; fy++)
		{
			int block_offs = 64 * (fx * mb_h + fy);
			for (int i = 0; i < 6; i++)
			{
				if (!encode_dct_block_slice_v2(out, job->dct_lists[i] + block_offs, qmul_zz))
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

	// Parallelize macroblock extraction & fast butterfly 2D-DCT across phone-safe worker pool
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
	if (start_q < 1) start_q = 1;
	if (start_q > 63) start_q = 63;

	const int video_codec = settings->video_codec;
	const uint32_t end_of_block = (video_codec == BS_CODEC_V2) ? 0x1FFu : 0x3FFu;

	// BS v2 macroblocks have independent DC values so slice-parallel VLC encoding is safe;
	// BS v3 / v3dc carry sequential DC prediction across macroblocks and stream via 64-bit fast_bitwriter_t.
	bool use_parallel_encode = (video_codec == BS_CODEC_V2) && (pool != NULL) &&
		mdec_ensure_slice_buffers(pool, pool->num_workers + 1, settings->state_vid.frame_max_size);

	for (
			settings->state_vid.quant_scale = start_q;
			settings->state_vid.quant_scale < 64;
			settings->state_vid.quant_scale++)
	{
		if (psxavenc_is_cancelled(settings))
		{
			return false;
		}

		float qmul_zz[64];
		float scale = 8.0f / (float)settings->state_vid.quant_scale;
		qmul_zz[0] = inv_quant_dec[0];
		for (int i = 1; i < 64; i++)
		{
			qmul_zz[i] = scale * inv_quant_dec[dct_zagzig_table[i]];
		}

		fast_bitwriter_t bw;
		bw.out = settings->state_vid.frame_output;
		bw.pos = 8;
		bw.max_bytes = settings->state_vid.frame_max_size;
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
			pool->encode_job.dct_lists = dct_job.dct_lists;
			pool->encode_job.qmul_zz = qmul_zz;
			pool->encode_job.check_uncomp_limit = (settings->state_vid.quant_scale < 63);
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
			bool ok = true;
			for (int s = 0; s < total_slices; s++)
			{
				if (!pool->slices[s].ok)
				{
					ok = false;
					break;
				}
				total_uncomp_hwords += pool->slices[s].uncomp_hwords;
			}
			if (!ok) continue;

			int uncomp_hwords = (total_uncomp_hwords + 2 + 0x3F) & ~0x3F;
			int blocks_used = (uncomp_hwords + 1) >> 1;
			if (blocks_used > 65535 && settings->state_vid.quant_scale < 63)
			{
				continue;
			}

			bool stitch_ok = true;
			for (int s = 0; s < total_slices && stitch_ok; s++)
			{
				stitch_ok = bw_append_slice(&bw, &pool->slices[s]);
			}
			if (!stitch_ok) continue;
			if (!bw_put_bits(&bw, 10, end_of_block)) continue;
			if (!bw_put_bits(&bw, 2, 0x2u)) continue;
			if (!bw_flush(&bw)) continue;

			settings->state_vid.bytes_used = bw.pos;
			settings->state_vid.uncomp_hwords_used = uncomp_hwords;
			settings->state_vid.blocks_used = blocks_used;
			settings->state_vid.quant_scale_sum += settings->state_vid.quant_scale;
			break;
		}
		else
		{
			bool check_limit = (settings->state_vid.quant_scale < 63);
			bool ok = true;
			int last_dc_values[3] = { 0, 0, 0 };

			for (int fx = 0; ok && (fx < dct_block_count_x); fx++)
			{
				for (int fy = 0; ok && (fy < dct_block_count_y); fy++)
				{
					int block_offs = 64 * (fx * dct_block_count_y + fy);
					if (video_codec == BS_CODEC_V2)
					{
						for (int i = 0; ok && (i < 6); i++)
						{
							ok = encode_dct_block_fast_v2(&bw, dct_job.dct_lists[i] + block_offs, qmul_zz);
						}
					}
					else
					{
						for (int i = 0; ok && (i < 6); i++)
						{
							int index = (i > INDEX_Y) ? INDEX_Y : i;
							ok = encode_dct_block_fast_v3(&bw, dct_job.dct_lists[i] + block_offs, qmul_zz, index, last_dc_values, video_codec);
						}
					}
					if (check_limit && bw.uncomp_hwords >= 131007)
					{
						ok = false;
					}
				}
			}

			if (!ok) continue;
			if (!bw_put_bits(&bw, 10, end_of_block)) continue;
			if (video_codec == BS_CODEC_V2)
			{
				if (!bw_put_bits(&bw, 2, 0x2u)) continue;
			}
			if (!bw_flush(&bw)) continue;

			// Ensure MDEC uncompressed words fit within 16-bit hardware limit (<= 65535 words)
			int uncomp_hwords = (bw.uncomp_hwords + 2 + 0x3F) & ~0x3F;
			int blocks_used = (uncomp_hwords + 1) >> 1;
			if (blocks_used > 65535 && settings->state_vid.quant_scale < 63)
			{
				continue;
			}

			settings->state_vid.bytes_used = bw.pos;
			settings->state_vid.uncomp_hwords_used = uncomp_hwords;
			settings->state_vid.blocks_used = blocks_used;
			settings->state_vid.quant_scale_sum += settings->state_vid.quant_scale;
			break;
		}
	}

	if (settings->state_vid.quant_scale >= 64)
	{
		psxavenc_set_error(settings, PSXAVENC_ERR_ENCODE,
			"Frame %d exceeded frame_max_size (%d bytes) even at maximum quantization scale 63",
			settings->state_vid.frame_index, settings->state_vid.frame_max_size);
		return false;
	}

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
