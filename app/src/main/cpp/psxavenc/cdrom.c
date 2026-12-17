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

void init_sector_buffer_video(uint8_t *buffer, settings_t *settings, int lba)
{
	psx_cdrom_sector_xa_subheader_t *subheader = NULL;

	if (settings->format == FORMAT_STRCD || settings->format == FORMAT_STR2CD) {
		psx_cdrom_init_sector((psx_cdrom_sector_t *)buffer, lba, PSX_CDROM_SECTOR_TYPE_MODE2_FORM1);
		subheader = ((psx_cdrom_sector_t *)buffer)->mode2.subheader;
	} else if (settings->format == FORMAT_STR || settings->format == FORMAT_STR2) {
		memset(buffer, 0, 2336);
		subheader = (psx_cdrom_sector_xa_subheader_t *)buffer;
	} else {
		// FORMAT_STRV: 2048-byte Mode 2 Form 1 user-data only (no subheader)
		memset(buffer, 0, 2048);
	}

	if (subheader != NULL) {
		subheader->file = (uint8_t)settings->file_number;
		subheader->channel = (uint8_t)(settings->channel_number & PSX_CDROM_SECTOR_XA_CHANNEL_MASK);
		subheader->submode = PSX_CDROM_SECTOR_XA_SUBMODE_DATA | PSX_CDROM_SECTOR_XA_SUBMODE_RT;
		subheader->coding = 0;

		memcpy(subheader + 1, subheader, sizeof(psx_cdrom_sector_xa_subheader_t));
	}
}

void calculate_edc_data(uint8_t *buffer)
{
	psx_cdrom_calculate_checksums((psx_cdrom_sector_t *)buffer, PSX_CDROM_SECTOR_TYPE_MODE2_FORM1);
}
