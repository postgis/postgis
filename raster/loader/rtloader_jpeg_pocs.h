/*
 *
 * PostGIS raster loader - exact DQT-constrained JPEG DCT-POCS decoding
 *
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 *
 */

#ifndef RTLOADER_JPEG_POCS_H
#define RTLOADER_JPEG_POCS_H

#include <stddef.h>
#include <stdint.h>

#include "gdal.h"

typedef enum
{
	RT_JPEG_POCS_NONE = 0,
	RT_JPEG_POCS_16BUI = 1,
	RT_JPEG_POCS_32BF = 2
} rt_jpeg_pocs_mode;

typedef struct rt_jpeg_pocs_result
{
	int width;
	int height;
	int num_bands;
	int sub_x;
	int sub_y;
	rt_jpeg_pocs_mode mode;
	uint16_t *u16_bands[3];
	float *f32_bands[3];
	int max_int_err;
	double max_frac_err;
} rt_jpeg_pocs_result;

int rtloader_jpeg_pocs_have_libjpeg(void);
int rtloader_jpeg_pocs_is_jpeg(const char *path);
void rt_jpeg_pocs_result_free(rt_jpeg_pocs_result *res);
int rtloader_jpeg_pocs_decode_buffer_ex(const uint8_t *data,
					size_t data_len,
					rt_jpeg_pocs_mode mode,
					int audit,
					rt_jpeg_pocs_result *out,
					int *unsupported_out);
int rtloader_jpeg_pocs_decode_buffer(const uint8_t *data,
				     size_t data_len,
				     rt_jpeg_pocs_mode mode,
				     rt_jpeg_pocs_result *out,
				     int *unsupported_out);
GDALDatasetH rtloader_jpeg_pocs_open(const char *path, rt_jpeg_pocs_mode mode);
GDALDatasetH rtloader_jpeg_pocs_open_auto(const char *path, rt_jpeg_pocs_mode mode);

#endif /* RTLOADER_JPEG_POCS_H */
