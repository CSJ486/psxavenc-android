/*
psxavenc: MDEC video + SPU/XA-ADPCM audio encoder frontend

Copyright (c) 2019, 2020 Adrian "asie" Siekierka
Copyright (c) 2019 Ben "GreaseMonkey" Russell
Copyright (c) 2023 spicyjpeg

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
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <libavcodec/avdct.h>
#include "args.h"
#include "mdec.h"

#define AC_PAIR(zeroes, value) \
	(((zeroes) << 10) | ((+(value)) & 0x3FF)), \
	(((zeroes) << 10) | ((-(value)) & 0x3FF))

static const struct {
	int c_bits;
	uint32_t c_value;
	uint16_t u_hword_pos;
	uint16_t u_hword_neg;
} ac_huffman_tree[] = {
	{ 2, 0x3,    AC_PAIR( 0,  1)},
	{ 3, 0x3,    AC_PAIR( 1,  1)},
	{ 4, 0x4,    AC_PAIR( 0,  2)},
	{ 4, 0x5,    AC_PAIR( 2,  1)},
	{ 5, 0x05,   AC_PAIR( 0,  3)},
	{ 5, 0x06,   AC_PAIR( 4,  1)},
	{ 5, 0x07,   AC_PAIR( 3,  1)},
	{ 6, 0x04,   AC_PAIR( 7,  1)},
	{ 6, 0x05,   AC_PAIR( 6,  1)},
	{ 6, 0x06,   AC_PAIR( 1,  2)},
	{ 6, 0x07,   AC_PAIR( 5,  1)},
	{ 7, 0x04,   AC_PAIR( 2,  2)},
	{ 7, 0x05,   AC_PAIR( 9,  1)},
	{ 7, 0x06,   AC_PAIR( 0,  4)},
	{ 7, 0x07,   AC_PAIR( 8,  1)},
	{ 8, 0x20,   AC_PAIR(13,  1)},
	{ 8, 0x21,   AC_PAIR( 0,  6)},
	{ 8, 0x22,   AC_PAIR(12,  1)},
	{ 8, 0x23,   AC_PAIR(11,  1)},
	{ 8, 0x24,   AC_PAIR( 3,  2)},
	{ 8, 0x25,   AC_PAIR( 1,  3)},
	{ 8, 0x26,   AC_PAIR( 0,  5)},
	{ 8, 0x27,   AC_PAIR(10,  1)},
	{10, 0x008,  AC_PAIR(16,  1)},
	{10, 0x009,  AC_PAIR( 5,  2)},
	{10, 0x00A,  AC_PAIR( 0,  7)},
	{10, 0x00B,  AC_PAIR( 2,  3)},
	{10, 0x00C,  AC_PAIR( 1,  4)},
	{10, 0x00D,  AC_PAIR(15,  1)},
	{10, 0x00E,  AC_PAIR(14,  1)},
	{10, 0x00F,  AC_PAIR( 4,  2)},
	{12, 0x010,  AC_PAIR( 0, 11)},
	{12, 0x011,  AC_PAIR( 8,  2)},
	{12, 0x012,  AC_PAIR( 4,  3)},
	{12, 0x013,  AC_PAIR( 0, 10)},
	{12, 0x014,  AC_PAIR( 2,  4)},
	{12, 0x015,  AC_PAIR( 7,  2)},
	{12, 0x016,  AC_PAIR(21,  1)},
	{12, 0x017,  AC_PAIR(20,  1)},
	{12, 0x018,  AC_PAIR( 0,  9)},
	{12, 0x019,  AC_PAIR(19,  1)},
	{12, 0x01A,  AC_PAIR(18,  1)},
	{12, 0x01B,  AC_PAIR( 1,  5)},
	{12, 0x01C,  AC_PAIR( 3,  3)},
	{12, 0x01D,  AC_PAIR( 0,  8)},
	{12, 0x01E,  AC_PAIR( 6,  2)},
	{12, 0x01F,  AC_PAIR(17,  1)},
	{13, 0x0010, AC_PAIR(10,  2)},
	{13, 0x0011, AC_PAIR( 9,  2)},
	{13, 0x0012, AC_PAIR( 5,  3)},
	{13, 0x0013, AC_PAIR( 3,  4)},
	{13, 0x0014, AC_PAIR( 2,  5)},
	{13, 0x0015, AC_PAIR( 1,  7)},
	{13, 0x0016, AC_PAIR( 1,  6)},
	{13, 0x0017, AC_PAIR( 0, 15)},
	{13, 0x0018, AC_PAIR( 0, 14)},
	{13, 0x0019, AC_PAIR( 0, 13)},
	{13, 0x001A, AC_PAIR( 0, 12)},
	{13, 0x001B, AC_PAIR(26,  1)},
	{13, 0x001C, AC_PAIR(25,  1)},
	{13, 0x001D, AC_PAIR(24,  1)},
	{13, 0x001E, AC_PAIR(23,  1)},
	{13, 0x001F, AC_PAIR(22,  1)},
	{14, 0x0010, AC_PAIR( 0, 31)},
	{14, 0x0011, AC_PAIR( 0, 30)},
	{14, 0x0012, AC_PAIR( 0, 29)},
	{14, 0x0013, AC_PAIR( 0, 28)},
	{14, 0x0014, AC_PAIR( 0, 27)},
	{14, 0x0015, AC_PAIR( 0, 26)},
	{14, 0x0016, AC_PAIR( 0, 25)},
	{14, 0x0017, AC_PAIR( 0, 24)},
	{14, 0x0018, AC_PAIR( 0, 23)},
	{14, 0x0019, AC_PAIR( 0, 22)},
	{14, 0x001A, AC_PAIR( 0, 21)},
	{14, 0x001B, AC_PAIR( 0, 20)},
	{14, 0x001C, AC_PAIR( 0, 19)},
	{14, 0x001D, AC_PAIR( 0, 18)},
	{14, 0x001E, AC_PAIR( 0, 17)},
	{14, 0x001F, AC_PAIR( 0, 16)},
	{15, 0x0010, AC_PAIR( 0, 40)},
	{15, 0x0011, AC_PAIR( 0, 39)},
	{15, 0x0012, AC_PAIR( 0, 38)},
	{15, 0x0013, AC_PAIR( 0, 37)},
	{15, 0x0014, AC_PAIR( 0, 36)},
	{15, 0x0015, AC_PAIR( 0, 35)},
	{15, 0x0016, AC_PAIR( 0, 34)},
	{15, 0x0017, AC_PAIR( 0, 33)},
	{15, 0x0018, AC_PAIR( 0, 32)},
	{15, 0x0019, AC_PAIR( 1, 14)},
	{15, 0x001A, AC_PAIR( 1, 13)},
	{15, 0x001B, AC_PAIR( 1, 12)},
	{15, 0x001C, AC_PAIR( 1, 11)},
	{15, 0x001D, AC_PAIR( 1, 10)},
	{15, 0x001E, AC_PAIR( 1,  9)},
	{15, 0x001F, AC_PAIR( 1,  8)},
	{16, 0x0010, AC_PAIR( 1, 18)},
	{16, 0x0011, AC_PAIR( 1, 17)},
	{16, 0x0012, AC_PAIR( 1, 16)},
	{16, 0x0013, AC_PAIR( 1, 15)},
	{16, 0x0014, AC_PAIR( 6,  3)},
	{16, 0x0015, AC_PAIR(16,  2)},
	{16, 0x0016, AC_PAIR(15,  2)},
	{16, 0x0017, AC_PAIR(14,  2)},
	{16, 0x0018, AC_PAIR(13,  2)},
	{16, 0x0019, AC_PAIR(12,  2)},
	{16, 0x001A, AC_PAIR(11,  2)},
	{16, 0x001B, AC_PAIR(31,  1)},
	{16, 0x001C, AC_PAIR(30,  1)},
	{16, 0x001D, AC_PAIR(29,  1)},
	{16, 0x001E, AC_PAIR(28,  1)},
	{16, 0x001F, AC_PAIR(27,  1)}
};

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

static const uint8_t quant_dec[8*8] = {
	 2, 16, 19, 22, 26, 27, 29, 34,
	16, 16, 22, 24, 27, 29, 34, 37,
	19, 22, 26, 27, 29, 34, 34, 38,
	22, 22, 26, 27, 29, 34, 37, 40,
	22, 26, 27, 29, 32, 35, 40, 48,
	26, 27, 29, 32, 35, 40, 48, 58,
	26, 27, 29, 34, 38, 46, 56, 69,
	27, 29, 35, 38, 46, 56, 69, 83
};

static const uint8_t dct_zagzig_table[8*8] = {
	 0,  1,  8, 16,  9,  2,  3, 10,
	17, 24, 32, 25, 18, 11,  4,  5,
	12, 19, 26, 33, 40, 48, 41, 34,
	27, 20, 13,  6,  7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36,
	29, 22, 15, 23, 30, 37, 44, 51,
	58, 59, 52, 45, 38, 31, 39, 46,
	53, 60, 61, 54, 47, 55, 62, 63
};

enum {
	INDEX_CR,
	INDEX_CB,
	INDEX_Y
};

#define HUFFMAN_CODE(bits, value) (((uint32_t)(bits) << 24) | (uint32_t)(value))

static inline int divide_rounded(int n, int d) {
	if (n >= 0)
		return (n + (d >> 1)) / d;
	return -(((-n) + (d >> 1)) / d);
}

static void init_dct_data(mdec_encoder_state_t *state, bs_codec_t codec) {
	(void)codec;
	for (int i = 0; i <= 0xFFFF; i++) {
		state->ac_huffman_map[i] = HUFFMAN_CODE(6 + 16, (0x1u << 16) | (uint32_t)i);

		int16_t coeff = (int16_t)i;
		if (coeff < -0x200)
			coeff = -0x200;
		else if (coeff > +0x1FE)
			coeff = +0x1FE; // 0x1FF = v2 end of frame

		state->coeff_clamp_map[i] = coeff;
	}

	state->dc_huffman_map[(INDEX_CR << 9) | 0] = HUFFMAN_CODE(2, 0x0);
	state->dc_huffman_map[(INDEX_CB << 9) | 0] = HUFFMAN_CODE(2, 0x0);
	state->dc_huffman_map[(INDEX_Y  << 9) | 0] = HUFFMAN_CODE(3, 0x4);

	int ac_tree_item_count = (int)(sizeof(ac_huffman_tree) / sizeof(ac_huffman_tree[0]));
	int dc_c_tree_item_count = (int)(sizeof(dc_c_huffman_tree) / sizeof(dc_c_huffman_tree[0]));
	int dc_y_tree_item_count = (int)(sizeof(dc_y_huffman_tree) / sizeof(dc_y_huffman_tree[0]));

	for (int i = 0; i < ac_tree_item_count; i++) {
		int bits = ac_huffman_tree[i].c_bits + 1;
		uint32_t base_value = ac_huffman_tree[i].c_value;

		state->ac_huffman_map[ac_huffman_tree[i].u_hword_pos] = HUFFMAN_CODE(bits, (base_value << 1) | 0u);
		state->ac_huffman_map[ac_huffman_tree[i].u_hword_neg] = HUFFMAN_CODE(bits, (base_value << 1) | 1u);
	}
	for (int i = 0; i < dc_c_tree_item_count; i++) {
		int dc_bits = dc_c_huffman_tree[i].dc_bits;
		int bits = dc_c_huffman_tree[i].c_bits + 1 + dc_bits;
		uint32_t base_value = dc_c_huffman_tree[i].c_value;

		int pos_offset = 1 << dc_bits;
		int neg_offset = pos_offset * 2 - 1;

		for (int j = 0; j < (1 << dc_bits); j++) {
			int pos = (j + pos_offset) & 0x1FF;
			int neg = (j - neg_offset) & 0x1FF;

			state->dc_huffman_map[(INDEX_CR << 9) | pos] = HUFFMAN_CODE(bits, (base_value << (dc_bits + 1)) | (1u << dc_bits) | (uint32_t)j);
			state->dc_huffman_map[(INDEX_CR << 9) | neg] = HUFFMAN_CODE(bits, (base_value << (dc_bits + 1)) | (0u << dc_bits) | (uint32_t)j);
			state->dc_huffman_map[(INDEX_CB << 9) | pos] = HUFFMAN_CODE(bits, (base_value << (dc_bits + 1)) | (1u << dc_bits) | (uint32_t)j);
			state->dc_huffman_map[(INDEX_CB << 9) | neg] = HUFFMAN_CODE(bits, (base_value << (dc_bits + 1)) | (0u << dc_bits) | (uint32_t)j);
		}
	}
	for (int i = 0; i < dc_y_tree_item_count; i++) {
		int dc_bits = dc_y_huffman_tree[i].dc_bits;
		int bits = dc_y_huffman_tree[i].c_bits + 1 + dc_bits;
		uint32_t base_value = dc_y_huffman_tree[i].c_value;

		int pos_offset = 1 << dc_bits;
		int neg_offset = pos_offset * 2 - 1;

		for (int j = 0; j < (1 << dc_bits); j++) {
			int pos = (j + pos_offset) & 0x1FF;
			int neg = (j - neg_offset) & 0x1FF;

			state->dc_huffman_map[(INDEX_Y << 9) | pos] = HUFFMAN_CODE(bits, (base_value << (dc_bits + 1)) | (1u << dc_bits) | (uint32_t)j);
			state->dc_huffman_map[(INDEX_Y << 9) | neg] = HUFFMAN_CODE(bits, (base_value << (dc_bits + 1)) | (0u << dc_bits) | (uint32_t)j);
		}
	}
}

static bool flush_bits(mdec_encoder_state_t *state, int limit_bytes) {
	if (state->bits_left < 16) {
		if (state->bytes_used + 2 > limit_bytes)
			return false;

		state->frame_output[state->bytes_used++] = (uint8_t)state->bits_value;
		state->frame_output[state->bytes_used++] = (uint8_t)(state->bits_value >> 8);
	}

	state->bits_left = 16;
	state->bits_value = 0;
	return true;
}

static bool encode_bits(mdec_encoder_state_t *state, int bits, uint32_t val, int limit_bytes) {
	if (bits > 16) {
		if (!encode_bits(state, bits - 16, val >> 16, limit_bytes))
			return false;

		bits = 16;
		val &= 0xFFFFu;
	}

	if (state->bits_left == 0) {
		if (!flush_bits(state, limit_bytes))
			return false;
	}

	while (bits > state->bits_left) {
		uint32_t outval = val >> (bits - state->bits_left);
		state->bits_value |= (uint16_t)outval;
		bits -= state->bits_left;
		val &= (1u << bits) - 1u;
		if (!flush_bits(state, limit_bytes))
			return false;
	}

	if (bits >= 1) {
		uint32_t outval = val << (state->bits_left - bits);
		state->bits_value |= (uint16_t)outval;
		state->bits_left -= bits;
	}

	return true;
}

static void pack_and_fdct_range(
	AVDCT *dct,
	const uint8_t *y_plane,
	const uint8_t *cb_plane,
	const uint8_t *cr_plane,
	int y_pitch,
	int c_pitch,
	int dct_block_count_x,
	int16_t *const dct_block_lists[6],
	int mb_start,
	int mb_end
) {
	for (int mb = mb_start; mb < mb_end; mb++) {
		int fy = mb / dct_block_count_x;
		int fx = mb % dct_block_count_x;
		int block_offs = 64 * mb;
		int16_t *blocks[6] = {
			dct_block_lists[0] + block_offs,
			dct_block_lists[1] + block_offs,
			dct_block_lists[2] + block_offs,
			dct_block_lists[3] + block_offs,
			dct_block_lists[4] + block_offs,
			dct_block_lists[5] + block_offs
		};

		for (int y = 0; y < 8; y++) {
			int cy = fy * 8 + y;
			int ly = fy * 16 + y;
			const uint8_t *cr_row = cr_plane + c_pitch * cy + fx * 8;
			const uint8_t *cb_row = cb_plane + c_pitch * cy + fx * 8;
			const uint8_t *y_row_top = y_plane + y_pitch * (ly + 0) + fx * 16;
			const uint8_t *y_row_bot = y_plane + y_pitch * (ly + 8) + fx * 16;
			int row_off = y * 8;

			for (int x = 0; x < 8; x++) {
				int k = row_off + x;
				blocks[0][k] = (int16_t)cr_row[x] - 128;
				blocks[1][k] = (int16_t)cb_row[x] - 128;
				blocks[2][k] = (int16_t)y_row_top[x + 0] - 128;
				blocks[3][k] = (int16_t)y_row_top[x + 8] - 128;
				blocks[4][k] = (int16_t)y_row_bot[x + 0] - 128;
				blocks[5][k] = (int16_t)y_row_bot[x + 8] - 128;
			}
		}

		for (int i = 0; i < 6; i++)
			dct->fdct(blocks[i]);
	}
}

#define MAX_MDEC_WORKERS 4

typedef struct mdec_worker_pool mdec_worker_pool_t;

typedef struct {
	int worker_id;
	pthread_t thread;
	AVDCT *dct;
	mdec_worker_pool_t *pool;
	bool started;
} mdec_worker_t;

struct mdec_worker_pool {
	pthread_mutex_t mutex;
	pthread_cond_t start_cond;
	pthread_cond_t done_cond;
	bool stop;
	uint64_t job_seq;
	int worker_count;
	int remaining_workers;

	const uint8_t *y_plane;
	const uint8_t *cb_plane;
	const uint8_t *cr_plane;
	int y_pitch;
	int c_pitch;
	int dct_block_count_x;
	int mb_total;
	int16_t *const *dct_block_lists;

	mdec_worker_t workers[MAX_MDEC_WORKERS];
};

static void *mdec_worker_entry(void *arg) {
	mdec_worker_t *w = (mdec_worker_t *)arg;
	mdec_worker_pool_t *pool = w->pool;
	uint64_t last_seq = 0;

	for (;;) {
		pthread_mutex_lock(&pool->mutex);
		while (!pool->stop && pool->job_seq == last_seq) {
			pthread_cond_wait(&pool->start_cond, &pool->mutex);
		}
		if (pool->stop) {
			pthread_mutex_unlock(&pool->mutex);
			break;
		}
		last_seq = pool->job_seq;

		const uint8_t *y_plane = pool->y_plane;
		const uint8_t *cb_plane = pool->cb_plane;
		const uint8_t *cr_plane = pool->cr_plane;
		int y_pitch = pool->y_pitch;
		int c_pitch = pool->c_pitch;
		int blk_x = pool->dct_block_count_x;
		int mb_total = pool->mb_total;
		int16_t *const *lists = pool->dct_block_lists;
		int count = pool->worker_count;
		pthread_mutex_unlock(&pool->mutex);

		int mb_start = (mb_total * w->worker_id) / count;
		int mb_end = (mb_total * (w->worker_id + 1)) / count;
		pack_and_fdct_range(w->dct, y_plane, cb_plane, cr_plane, y_pitch, c_pitch, blk_x, lists, mb_start, mb_end);

		pthread_mutex_lock(&pool->mutex);
		pool->remaining_workers--;
		if (pool->remaining_workers == 0)
			pthread_cond_signal(&pool->done_cond);
		pthread_mutex_unlock(&pool->mutex);
	}
	return NULL;
}

static mdec_worker_pool_t *create_worker_pool(int max_threads) {
	if (max_threads == 1)
		return NULL;

	long cores = sysconf(_SC_NPROCESSORS_ONLN);
	int cap = (max_threads > 1 && max_threads < MAX_MDEC_WORKERS) ? max_threads : MAX_MDEC_WORKERS;
	int count = (cores > 1) ? (int)cores : 1;
	if (count > cap)
		count = cap;
	if (count <= 1)
		return NULL;

	mdec_worker_pool_t *pool = calloc(1, sizeof(mdec_worker_pool_t));
	if (pool == NULL)
		return NULL;

	pthread_mutex_init(&pool->mutex, NULL);
	pthread_cond_init(&pool->start_cond, NULL);
	pthread_cond_init(&pool->done_cond, NULL);
	pool->worker_count = count;

	for (int i = 0; i < count; i++) {
		pool->workers[i].worker_id = i;
		pool->workers[i].pool = pool;
		pool->workers[i].dct = avcodec_dct_alloc();
		if (pool->workers[i].dct == NULL || avcodec_dct_init(pool->workers[i].dct) < 0) {
			pool->worker_count = i;
			break;
		}
		if (pthread_create(&pool->workers[i].thread, NULL, mdec_worker_entry, &pool->workers[i]) != 0) {
			av_free(pool->workers[i].dct);
			pool->workers[i].dct = NULL;
			pool->worker_count = i;
			break;
		}
		pool->workers[i].started = true;
	}

	if (pool->worker_count <= 1) {
		pthread_mutex_lock(&pool->mutex);
		pool->stop = true;
		pthread_cond_broadcast(&pool->start_cond);
		pthread_mutex_unlock(&pool->mutex);
		for (int i = 0; i < MAX_MDEC_WORKERS; i++) {
			if (pool->workers[i].started)
				pthread_join(pool->workers[i].thread, NULL);
			if (pool->workers[i].dct != NULL)
				av_free(pool->workers[i].dct);
		}
		pthread_cond_destroy(&pool->done_cond);
		pthread_cond_destroy(&pool->start_cond);
		pthread_mutex_destroy(&pool->mutex);
		free(pool);
		return NULL;
	}

	return pool;
}

static void destroy_worker_pool(mdec_worker_pool_t *pool) {
	if (pool == NULL)
		return;

	pthread_mutex_lock(&pool->mutex);
	pool->stop = true;
	pthread_cond_broadcast(&pool->start_cond);
	pthread_mutex_unlock(&pool->mutex);

	for (int i = 0; i < pool->worker_count; i++) {
		if (pool->workers[i].started)
			pthread_join(pool->workers[i].thread, NULL);
		if (pool->workers[i].dct != NULL) {
			av_free(pool->workers[i].dct);
			pool->workers[i].dct = NULL;
		}
	}

	pthread_cond_destroy(&pool->done_cond);
	pthread_cond_destroy(&pool->start_cond);
	pthread_mutex_destroy(&pool->mutex);
	free(pool);
}

static bool encode_dct_block(
	mdec_encoder_state_t *state,
	bs_codec_t codec,
	const int16_t *block,
	const int16_t *quant_table,
	int limit_bytes,
	bool allow_ac,
	int max_ac_idx
) {
	int dc = divide_rounded(block[0], quant_table[0]);
	dc = state->coeff_clamp_map[dc & 0xFFFF];

	if (codec == BS_CODEC_V2) {
		if (!encode_bits(state, 10, (uint32_t)(dc & 0x3FF), limit_bytes))
			return false;
	} else {
		int index = state->block_type;
		if (index > INDEX_Y)
			index = INDEX_Y;

		int delta = divide_rounded(dc - state->last_dc_values[index], 4);
		state->last_dc_values[index] += delta * 4;

		if (codec == BS_CODEC_V3DC) {
			if (delta < -0x80)
				delta += 0x100;
			else if (delta > +0x80)
				delta -= 0x100;
		}

		uint32_t outword = state->dc_huffman_map[(index << 9) | (delta & 0x1FF)];
		if (!encode_bits(state, (int)(outword >> 24), outword & 0xFFFFFFu, limit_bytes))
			return false;
	}

	if (allow_ac && max_ac_idx > 1) {
		int eff_max_ac = max_ac_idx;
		int hf_prune_start = 64;
		int dz_shift = 0;

		if (state->video_quality == PSX_VIDEO_QUALITY_HIGH || state->video_tune == PSX_VIDEO_TUNE_CRISP) {
			hf_prune_start = 64;
			dz_shift = 0;
		} else if (state->video_tune == PSX_VIDEO_TUNE_COMPACT) {
			if (eff_max_ac > 54)
				eff_max_ac = 54;
			hf_prune_start = 32;
			dz_shift = 4; // qt / 16 deadzone
		} else if (state->video_tune == PSX_VIDEO_TUNE_BALANCED) {
			hf_prune_start = 52;
			dz_shift = 5; // qt / 32 subtle deadzone preserving wall gradients
		}

		for (int i = 1, zeroes = 0; i < eff_max_ac; i++) {
			int ri = dct_zagzig_table[i];
			int v = block[ri];
			int qt = quant_table[ri];
			int ac;

			if (dz_shift == 0) {
				ac = divide_rounded(v, qt);
			} else {
				int abs_v = (v >= 0) ? v : -v;
				int dz = qt >> dz_shift;
				if (abs_v <= dz) {
					ac = 0;
				} else {
					int q = (abs_v - dz + (qt >> 1)) / qt;
					ac = (v >= 0) ? q : -q;
				}
			}

			if (i >= hf_prune_start && ac >= -1 && ac <= 1)
				ac = 0;
			else
				ac = state->coeff_clamp_map[ac & 0xFFFF];

			if (ac == 0) {
				zeroes++;
			} else {
				uint32_t outword = state->ac_huffman_map[(zeroes << 10) | (ac & 0x3FF)];
				if (!encode_bits(state, (int)(outword >> 24), outword & 0xFFFFFFu, limit_bytes))
					return false;

				zeroes = 0;
				state->uncomp_hwords_used++;
			}
		}
	}

	// Store end of block
	if (!encode_bits(state, 2, 0x2u, limit_bytes))
		return false;

	state->block_type++;
	state->block_type %= 6;
	state->uncomp_hwords_used += 2;
	return true;
}

static int compute_start_quant_scale(const mdec_encoder_t *encoder) {
	const mdec_encoder_state_t *state = &(encoder->state);

	if (state->video_quality == PSX_VIDEO_QUALITY_LOW)
		return 3; // Compact Crisp (sharp, zero blocking, smaller file size)
	if (state->video_quality == PSX_VIDEO_QUALITY_MEDIUM)
		return 2;
	if (state->video_quality != PSX_VIDEO_QUALITY_AUTO)
		return 1; // PSX_VIDEO_QUALITY_HIGH

	// Auto Smart VBR: analyze AC energy across macroblocks to adapt smoothly between q=1 and q=4
	int mb_count = ((encoder->video_width + 15) / 16) * ((encoder->video_height + 15) / 16);
	if (mb_count <= 0)
		return 1;

	int64_t total_ac_energy = 0;
	for (int mb = 0; mb < mb_count; mb++) {
		int off = mb * 64;
		for (int b = 2; b < 6; b++) {
			const int16_t *blk = state->dct_block_lists[b] + off;
			for (int k = 1; k < 16; k++) {
				int v = blk[k];
				total_ac_energy += (v >= 0) ? v : -v;
			}
		}
	}

	double avg_ac = (double)total_ac_energy / (double)(mb_count * 4 * 15);
	int target_q = 1;
	if (avg_ac > 155.0)
		target_q = 4;
	else if (avg_ac > 105.0)
		target_q = 3;
	else if (avg_ac > 65.0)
		target_q = 2;
	else
		target_q = 1;

	// Smooth inter-frame transitions (+1 / -1) to avoid quality pumping
	int prev_q = (state->auto_prev_target_q >= 1 && state->auto_prev_target_q <= 4) ? state->auto_prev_target_q : target_q;
	if (target_q > prev_q + 1)
		target_q = prev_q + 1;
	else if (target_q < prev_q - 1)
		target_q = prev_q - 1;

	return target_q;
}

bool init_mdec_encoder(
	mdec_encoder_t *encoder,
	bs_codec_t video_codec,
	int video_width,
	int video_height,
	int video_quality,
	int video_tune,
	int max_threads,
	psxavenc_runtime_t *runtime
) {
	memset(encoder, 0, sizeof(mdec_encoder_t));
	encoder->video_codec = video_codec;
	encoder->video_width = video_width;
	encoder->video_height = video_height;
	encoder->runtime = runtime;

	mdec_encoder_state_t *state = &(encoder->state);
	state->video_quality = video_quality;
	state->video_tune = video_tune;
	state->max_threads = max_threads;
	state->auto_prev_target_q = 1;

	state->dct_context = avcodec_dct_alloc();
	state->ac_huffman_map = malloc(0x10000 * sizeof(uint32_t));
	state->dc_huffman_map = malloc(0x200 * 3 * sizeof(uint32_t));
	state->coeff_clamp_map = malloc(0x10000 * sizeof(int16_t));

	if (
		state->dct_context == NULL ||
		state->ac_huffman_map == NULL ||
		state->dc_huffman_map == NULL ||
		state->coeff_clamp_map == NULL
	) {
		psxavenc_set_error(runtime, PSXAVENC_ERR_ALLOC, "Failed to allocate MDEC encoder lookup tables");
		destroy_mdec_encoder(encoder);
		return false;
	}

	int dct_block_count_x = (video_width + 15) / 16;
	int dct_block_count_y = (video_height + 15) / 16;
	size_t dct_block_size = (size_t)dct_block_count_x * (size_t)dct_block_count_y * sizeof(int16_t) * 64;

	for (int i = 0; i < 6; i++) {
		state->dct_block_lists[i] = av_malloc(dct_block_size);
		if (state->dct_block_lists[i] == NULL) {
			psxavenc_set_error(runtime, PSXAVENC_ERR_ALLOC, "Failed to allocate MDEC DCT block buffer");
			destroy_mdec_encoder(encoder);
			return false;
		}
	}

	if (avcodec_dct_init(state->dct_context) < 0) {
		psxavenc_set_error(runtime, PSXAVENC_ERR_ENCODE, "Failed to initialize FFmpeg AVDCT context");
		destroy_mdec_encoder(encoder);
		return false;
	}

	state->worker_pool = create_worker_pool(max_threads);
	init_dct_data(state, video_codec);
	return true;
}

void destroy_mdec_encoder(mdec_encoder_t *encoder) {
	mdec_encoder_state_t *state = &(encoder->state);

	if (state->worker_pool != NULL) {
		destroy_worker_pool((mdec_worker_pool_t *)state->worker_pool);
		state->worker_pool = NULL;
	}
	if (state->dct_context != NULL) {
		av_free(state->dct_context);
		state->dct_context = NULL;
	}
	if (state->ac_huffman_map != NULL) {
		free(state->ac_huffman_map);
		state->ac_huffman_map = NULL;
	}
	if (state->dc_huffman_map != NULL) {
		free(state->dc_huffman_map);
		state->dc_huffman_map = NULL;
	}
	if (state->coeff_clamp_map != NULL) {
		free(state->coeff_clamp_map);
		state->coeff_clamp_map = NULL;
	}
	for (int i = 0; i < 6; i++) {
		if (state->dct_block_lists[i] != NULL) {
			av_free(state->dct_block_lists[i]);
			state->dct_block_lists[i] = NULL;
		}
	}
}

static bool run_quant_pass(
	mdec_encoder_t *encoder,
	int dct_block_count_x,
	int dct_block_count_y,
	uint32_t end_of_block,
	int qscale,
	int max_ac_idx,
	bool dc_only_fallback
) {
	mdec_encoder_state_t *state = &(encoder->state);
	int16_t quant_table[8*8];

	// The DC coefficient's quantization scale is always 8.
	quant_table[0] = quant_dec[0] * 8;
	for (int i = 1; i < 64; i++)
		quant_table[i] = (int16_t)(quant_dec[i] * qscale);

	// Avoid multi-megabyte memset per pass; header & tail alignment bytes are explicitly written.
	memset(state->frame_output, 0, 8);

	state->block_type = 0;
	state->last_dc_values[INDEX_CR] = 0;
	state->last_dc_values[INDEX_CB] = 0;
	state->last_dc_values[INDEX_Y] = 0;

	state->bits_value = 0;
	state->bits_left = 16;
	state->uncomp_hwords_used = 0;
	state->bytes_used = 8;

	// Reserve 4 bytes at the tail of frame_max_size for EOB + flush_bits
	int payload_limit = state->frame_max_size - 4;
	if (payload_limit < 12)
		return false;

	bool ok = true;
	for (int fx = 0; ok && (fx < dct_block_count_x); fx++) {
		for (int fy = 0; ok && (fy < dct_block_count_y); fy++) {
			int block_offs = 64 * (fy * dct_block_count_x + fx);
			for (int i = 0; ok && (i < 6); i++) {
				const int16_t *blk = state->dct_block_lists[i] + block_offs;
				bool allow_ac = !dc_only_fallback || (state->bytes_used < (payload_limit - 32));
				ok = encode_dct_block(state, encoder->video_codec, blk, quant_table, payload_limit, allow_ac, max_ac_idx);
			}
		}
	}

	if (!ok)
		return false;
	if (!encode_bits(state, 10, end_of_block, state->frame_max_size))
		return false;
	if (!flush_bits(state, state->frame_max_size))
		return false;

	return true;
}

bool encode_frame_bs(mdec_encoder_t *encoder, const uint8_t *video_frame) {
	mdec_encoder_state_t *state = &(encoder->state);

	if (state->dct_context == NULL || state->frame_output == NULL || video_frame == NULL) {
		psxavenc_set_error(encoder->runtime, PSXAVENC_ERR_ENCODE, "MDEC encoder state not initialized");
		return false;
	}
	if ((encoder->video_width % 16) != 0 || (encoder->video_height % 16) != 0) {
		psxavenc_set_error(encoder->runtime, PSXAVENC_ERR_ARGS, "Video dimensions (%dx%d) must be multiples of 16", encoder->video_width, encoder->video_height);
		return false;
	}

	int y_pitch = encoder->video_width;
	int c_pitch = encoder->video_width / 2;
	const uint8_t *y_plane = video_frame;
	const uint8_t *cb_plane = y_plane + (encoder->video_width * encoder->video_height);
	const uint8_t *cr_plane = cb_plane + ((encoder->video_width / 2) * (encoder->video_height / 2));

	int dct_block_count_x = encoder->video_width / 16;
	int dct_block_count_y = encoder->video_height / 16;
	int mb_total = dct_block_count_x * dct_block_count_y;

	mdec_worker_pool_t *pool = (mdec_worker_pool_t *)state->worker_pool;
	if (pool != NULL && mb_total >= 64) {
		pthread_mutex_lock(&pool->mutex);
		pool->y_plane = y_plane;
		pool->cb_plane = cb_plane;
		pool->cr_plane = cr_plane;
		pool->y_pitch = y_pitch;
		pool->c_pitch = c_pitch;
		pool->dct_block_count_x = dct_block_count_x;
		pool->mb_total = mb_total;
		pool->dct_block_lists = state->dct_block_lists;
		pool->remaining_workers = pool->worker_count;
		pool->job_seq++;
		pthread_cond_broadcast(&pool->start_cond);
		while (pool->remaining_workers > 0) {
			pthread_cond_wait(&pool->done_cond, &pool->mutex);
		}
		pthread_mutex_unlock(&pool->mutex);
	} else {
		pack_and_fdct_range(state->dct_context, y_plane, cb_plane, cr_plane, y_pitch, c_pitch, dct_block_count_x, state->dct_block_lists, 0, mb_total);
	}

	uint32_t end_of_block = (encoder->video_codec == BS_CODEC_V2) ? 0x1FFu : 0x3FFu;
	int start_q = compute_start_quant_scale(encoder);
	if (state->video_quality == PSX_VIDEO_QUALITY_AUTO)
		state->auto_prev_target_q = start_q;

	bool fitted = false;
	state->quant_scale = start_q;
	if (run_quant_pass(encoder, dct_block_count_x, dct_block_count_y, end_of_block, state->quant_scale, 64, false)) {
		fitted = true;
	}

	if (!fitted) {
		int gentle_end = (start_q < 4) ? 4 : start_q;
		for (int q = start_q + 1; q <= gentle_end && !psxavenc_is_cancelled(encoder->runtime); q++) {
			if (run_quant_pass(encoder, dct_block_count_x, dct_block_count_y, end_of_block, q, 64, false)) {
				state->quant_scale = q;
				fitted = true;
				break;
			}
		}
	}

	if (!fitted) {
		// Binary search [5..24] keeping full 64 AC coefficients for crisp, unblocky CBR frames
		int lo = (start_q > 5) ? (start_q + 1) : 5;
		int hi = 24;
		int best_q = -1;
		while (lo <= hi && !psxavenc_is_cancelled(encoder->runtime)) {
			int mid = lo + ((hi - lo) >> 1);
			if (run_quant_pass(encoder, dct_block_count_x, dct_block_count_y, end_of_block, mid, 64, false)) {
				best_q = mid;
				hi = mid - 1;
			} else {
				lo = mid + 1;
			}
		}
		if (best_q > 0) {
			run_quant_pass(encoder, dct_block_count_x, dct_block_count_y, end_of_block, best_q, 64, false);
			state->quant_scale = best_q;
			fitted = true;
		}
	}

	if (!fitted) {
		// Progressive upper range search [25..48] with graceful AC trimming only if CBR budget is saturated
		int lo = (start_q > 25) ? start_q : 25;
		int hi = 48;
		int best_q = -1;
		int ac_limit = state->whole_frame_hd ? 64 : 44;
		while (lo <= hi && !psxavenc_is_cancelled(encoder->runtime)) {
			int mid = lo + ((hi - lo) >> 1);
			if (run_quant_pass(encoder, dct_block_count_x, dct_block_count_y, end_of_block, mid, ac_limit, false)) {
				best_q = mid;
				hi = mid - 1;
			} else {
				lo = mid + 1;
			}
		}
		if (best_q > 0) {
			run_quant_pass(encoder, dct_block_count_x, dct_block_count_y, end_of_block, best_q, ac_limit, false);
			state->quant_scale = best_q;
			fitted = true;
		}
	}

	if (!fitted && !psxavenc_is_cancelled(encoder->runtime)) {
		if (run_quant_pass(encoder, dct_block_count_x, dct_block_count_y, end_of_block, 48, 28, true)) {
			state->quant_scale = 48;
			fitted = true;
		} else if (run_quant_pass(encoder, dct_block_count_x, dct_block_count_y, end_of_block, 63, 64, true)) {
			state->quant_scale = 63;
			fitted = true;
		}
	}

	if (!fitted) {
		if (!psxavenc_is_cancelled(encoder->runtime)) {
			psxavenc_set_error(encoder->runtime, PSXAVENC_ERR_ENCODE,
				"Frame %d at %dx%d exceeds sector budget even at max quantization (try Fit 320x240 or STR2CD)",
				state->frame_index, encoder->video_width, encoder->video_height);
		}
		return false;
	}

	state->uncomp_hwords_used += 2;
	state->quant_scale_sum += state->quant_scale;

	// MDEC DMA transfers data in 32-word chunks.
	state->uncomp_hwords_used = (state->uncomp_hwords_used + 0x3F) & ~0x3F;
	state->blocks_used = (state->uncomp_hwords_used + 1) >> 1;

	// Zero-pad 4-byte alignment tail
	int aligned_bytes = (state->bytes_used + 0x3) & ~0x3;
	if (aligned_bytes > state->frame_max_size)
		aligned_bytes = state->frame_max_size;
	for (int p = state->bytes_used; p < aligned_bytes; p++)
		state->frame_output[p] = 0;
	state->bytes_used = aligned_bytes;

	// MDEC command header (8 bytes)
	state->frame_output[0x000] = (uint8_t)state->blocks_used;
	state->frame_output[0x001] = (uint8_t)(state->blocks_used >> 8);
	state->frame_output[0x002] = 0x00;
	state->frame_output[0x003] = 0x38;

	state->frame_output[0x004] = (uint8_t)state->quant_scale;
	state->frame_output[0x005] = (uint8_t)(state->quant_scale >> 8);
	state->frame_output[0x006] = (encoder->video_codec == BS_CODEC_V2) ? 0x02 : 0x03;
	state->frame_output[0x007] = 0x00;
	return true;
}

int encode_sector_str(
	mdec_encoder_t *encoder,
	format_t format,
	uint16_t str_video_id,
	const uint8_t *video_frames,
	uint8_t *output
) {
	mdec_encoder_state_t *state = &(encoder->state);
	int frame_size = (encoder->video_width * encoder->video_height * 3) / 2;
	int frames_used = 0;

	while (state->frame_data_offset >= state->frame_max_size) {
		state->frame_index++;
		if (state->whole_frame_hd) {
			state->frame_max_size = state->whole_frame_alloc_size;
			state->frame_data_offset = 0;

			if (!encode_frame_bs(encoder, video_frames))
				return -1;

			int padded_sectors = (state->bytes_used + 2015) / 2016;
			if (padded_sectors < 1) padded_sectors = 1;
			state->frame_max_size = padded_sectors * 2016;
			if (state->frame_max_size > state->whole_frame_alloc_size)
				state->frame_max_size = state->whole_frame_alloc_size;
			if (state->bytes_used < state->frame_max_size)
				memset(state->frame_output + state->bytes_used, 0, (size_t)(state->frame_max_size - state->bytes_used));
		} else {
			state->frame_block_overflow_num += state->frame_block_base_overflow;
			state->frame_max_size = (state->frame_block_overflow_num / state->frame_block_overflow_den) * 2016;
			state->frame_block_overflow_num %= state->frame_block_overflow_den;
			state->frame_data_offset = 0;

			if (!encode_frame_bs(encoder, video_frames))
				return -1;

			if (state->bytes_used < state->frame_max_size)
				memset(state->frame_output + state->bytes_used, 0, (size_t)(state->frame_max_size - state->bytes_used));
		}

		video_frames += frame_size;
		frames_used++;
	}

	uint8_t header[32];
	memset(header, 0, sizeof(header));

	header[0x000] = 0x60;
	header[0x001] = 0x01;
	header[0x002] = (uint8_t)str_video_id;
	header[0x003] = (uint8_t)(str_video_id >> 8);

	int chunk_index = state->frame_data_offset / 2016;
	int chunk_count = state->frame_max_size / 2016;
	header[0x004] = (uint8_t)chunk_index;
	header[0x005] = (uint8_t)(chunk_index >> 8);
	header[0x006] = (uint8_t)chunk_count;
	header[0x007] = (uint8_t)(chunk_count >> 8);

	header[0x008] = (uint8_t)state->frame_index;
	header[0x009] = (uint8_t)(state->frame_index >> 8);
	header[0x00A] = (uint8_t)(state->frame_index >> 16);
	header[0x00B] = (uint8_t)(state->frame_index >> 24);

	header[0x00C] = (uint8_t)state->bytes_used;
	header[0x00D] = (uint8_t)(state->bytes_used >> 8);
	header[0x00E] = (uint8_t)(state->bytes_used >> 16);
	header[0x00F] = (uint8_t)(state->bytes_used >> 24);

	header[0x010] = (uint8_t)encoder->video_width;
	header[0x011] = (uint8_t)(encoder->video_width >> 8);
	header[0x012] = (uint8_t)encoder->video_height;
	header[0x013] = (uint8_t)(encoder->video_height >> 8);

	memcpy(header + 0x014, state->frame_output, 8);

	int offset;
	if (format == FORMAT_STR)
		offset = 0x008;
	else if (format == FORMAT_STRCD)
		offset = 0x018;
	else
		offset = 0x000;

	memcpy(output + offset, header, sizeof(header));
	memcpy(output + offset + 0x020, state->frame_output + state->frame_data_offset, 2016);

	state->frame_data_offset += 2016;
	return frames_used;
}
