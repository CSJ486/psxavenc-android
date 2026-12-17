/*
libpsxav: MDEC video + SPU/XA-ADPCM audio library

Copyright (c) 2019, 2020 Adrian "asie" Siekierka
Copyright (c) 2019 Ben "GreaseMonkey" Russell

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

#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include "libpsxav.h"

#define EDC_CRC32_POLYNOMIAL 0xD8018001u

static uint32_t edc_crc32_lut[256];
static pthread_once_t edc_lut_once = PTHREAD_ONCE_INIT;

static void init_edc_lut(void) {
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t edc = i;
		for (int j = 0; j < 8; j++) {
			edc = (edc >> 1) ^ (EDC_CRC32_POLYNOMIAL * (edc & 0x1u));
		}
		edc_crc32_lut[i] = edc;
	}
}

uint32_t psx_cdrom_edc_crc32(const uint8_t *data, int length) {
	pthread_once(&edc_lut_once, init_edc_lut);

	uint32_t edc = 0;
	const uint8_t *p = data;
	const uint8_t *end = data + length;
	while (p < end) {
		edc = (edc >> 8) ^ edc_crc32_lut[(edc ^ *p++) & 0xFFu];
	}
	return edc;
}

#define TO_BCD(x) ((uint8_t)(((x) % 10) + (((x) / 10) << 4)))

void psx_cdrom_init_xa_subheader(psx_cdrom_sector_xa_subheader_t *subheader, psx_cdrom_sector_type_t type) {
	memset(subheader, 0, sizeof(psx_cdrom_sector_xa_subheader_t) * 2);
	subheader->submode = PSX_CDROM_SECTOR_XA_SUBMODE_DATA;

	if (type == PSX_CDROM_SECTOR_TYPE_MODE2_FORM2)
		subheader->submode |= PSX_CDROM_SECTOR_XA_SUBMODE_FORM2;

	memcpy(subheader + 1, subheader, sizeof(psx_cdrom_sector_xa_subheader_t));
}

void psx_cdrom_init_sector(psx_cdrom_sector_t *sector, int lba, psx_cdrom_sector_type_t type) {
	// Sync sequence
	memset(sector->mode1.sync + 1, 0xff, 10);
	sector->mode1.sync[0x0] = 0x00;
	sector->mode1.sync[0xB] = 0x00;

	// Timecode (MSF starting at 00:02:00)
	lba += 150;
	int mins = (lba / 4500) % 100;
	sector->mode1.header.minute = TO_BCD(mins);
	sector->mode1.header.second = TO_BCD((lba / 75) % 60);
	sector->mode1.header.sector = TO_BCD(lba % 75);

	// Mode
	if (type == PSX_CDROM_SECTOR_TYPE_MODE1) {
		sector->mode1.header.mode = 0x01;
	} else {
		sector->mode2.header.mode = 0x02;
		psx_cdrom_init_xa_subheader(sector->mode2.subheader, type);
	}
}

void psx_cdrom_calculate_checksums(psx_cdrom_sector_t *sector, psx_cdrom_sector_type_t type) {
	uint8_t *data = (uint8_t *)sector;
	uint32_t edc;

	switch (type) {
		case PSX_CDROM_SECTOR_TYPE_MODE1:
			edc = psx_cdrom_edc_crc32(data, 0x810);

			data[0x810] = (uint8_t)(edc);
			data[0x811] = (uint8_t)(edc >> 8);
			data[0x812] = (uint8_t)(edc >> 16);
			data[0x813] = (uint8_t)(edc >> 24);
			memset(data + 0x814, 0, 8);
			// TODO: ECC
			break;

		case PSX_CDROM_SECTOR_TYPE_MODE2_FORM1:
			edc = psx_cdrom_edc_crc32(data + 0x10, 0x808);

			data[0x818] = (uint8_t)(edc);
			data[0x819] = (uint8_t)(edc >> 8);
			data[0x81A] = (uint8_t)(edc >> 16);
			data[0x81B] = (uint8_t)(edc >> 24);
			// TODO: ECC
			break;

		case PSX_CDROM_SECTOR_TYPE_MODE2_FORM2:
			edc = psx_cdrom_edc_crc32(data + 0x10, 0x91C);

			data[0x92C] = (uint8_t)(edc);
			data[0x92D] = (uint8_t)(edc >> 8);
			data[0x92E] = (uint8_t)(edc >> 16);
			data[0x92F] = (uint8_t)(edc >> 24);
			break;
	}
}
