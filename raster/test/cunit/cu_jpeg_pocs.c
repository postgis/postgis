/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute it and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "CUnit/Basic.h"
#include "cu_tester.h"

#include "../../postgis_config.h"
#include "../../loader/rtloader_jpeg_pocs.h"

#include "gdal.h"
#include "cpl_vsi.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_OPENMP) && defined(__has_include)
#if __has_include(<omp.h>)
#include <omp.h>
#define CU_HAVE_OMP_H 1
#endif
#endif

#ifdef HAVE_LIBJPEG
#include <jpeglib.h>

static int
encode_test_jpeg(const uint8_t *pixels,
		 int width,
		 int height,
		 int ncomp,
		 int quality,
		 int sub_x,
		 int sub_y,
		 uint8_t **out_buf,
		 unsigned long *out_len)
{
	struct jpeg_compress_struct cinfo;
	struct jpeg_error_mgr jerr;

	*out_buf = NULL;
	*out_len = 0;

	cinfo.err = jpeg_std_error(&jerr);
	jpeg_create_compress(&cinfo);
	jpeg_mem_dest(&cinfo, out_buf, out_len);

	cinfo.image_width = (JDIMENSION)width;
	cinfo.image_height = (JDIMENSION)height;
	cinfo.input_components = ncomp;
	cinfo.in_color_space = (ncomp == 1) ? JCS_GRAYSCALE : JCS_RGB;

	jpeg_set_defaults(&cinfo);
	jpeg_set_quality(&cinfo, quality, TRUE);

	if (ncomp == 3)
	{
		cinfo.comp_info[0].h_samp_factor = sub_x;
		cinfo.comp_info[0].v_samp_factor = sub_y;
		cinfo.comp_info[1].h_samp_factor = 1;
		cinfo.comp_info[1].v_samp_factor = 1;
		cinfo.comp_info[2].h_samp_factor = 1;
		cinfo.comp_info[2].v_samp_factor = 1;
	}

	jpeg_start_compress(&cinfo, TRUE);
	while (cinfo.next_scanline < cinfo.image_height)
	{
		JSAMPROW row = (JSAMPROW)(pixels + (size_t)cinfo.next_scanline * (size_t)width * (size_t)ncomp);
		jpeg_write_scanlines(&cinfo, &row, 1);
	}
	jpeg_finish_compress(&cinfo);
	jpeg_destroy_compress(&cinfo);
	return (*out_buf && *out_len > 0);
}

static uint8_t *
decode_baseline_rgb8(const uint8_t *jpg, unsigned long jpg_len, int *w_out, int *h_out)
{
	struct jpeg_decompress_struct cinfo;
	struct jpeg_error_mgr jerr;
	uint8_t *rgb;

	cinfo.err = jpeg_std_error(&jerr);
	jpeg_create_decompress(&cinfo);
	jpeg_mem_src(&cinfo, jpg, jpg_len);
	jpeg_read_header(&cinfo, TRUE);
	cinfo.out_color_space = JCS_RGB;
	cinfo.dct_method = JDCT_ISLOW;
	jpeg_start_decompress(&cinfo);

	*w_out = (int)cinfo.output_width;
	*h_out = (int)cinfo.output_height;
	rgb = (uint8_t *)malloc((size_t)(*w_out) * (size_t)(*h_out) * 3U);
	if (!rgb)
	{
		jpeg_destroy_decompress(&cinfo);
		return NULL;
	}
	while (cinfo.output_scanline < cinfo.output_height)
	{
		JSAMPROW row = rgb + (size_t)cinfo.output_scanline * (size_t)(*w_out) * 3U;
		jpeg_read_scanlines(&cinfo, &row, 1);
	}
	jpeg_finish_decompress(&cinfo);
	jpeg_destroy_decompress(&cinfo);
	return rgb;
}

/* Measure horizontal block boundary gradient ratio B/G on a float difference plane (a - b). */
static double
measure_blockiness_ratio(const float *a, const float *b, int w, int h, int stride)
{
	double bsum = 0.0;
	double gsum = 0.0;
	int bcnt = 0;
	int gcnt = 0;

	for (int y = 0; y < h; y++)
	{
		const float *ra = a + (size_t)y * (size_t)w;
		const float *rb = b ? (b + (size_t)y * (size_t)w) : NULL;
		for (int x = 1; x < w; x++)
		{
			double v1 = (double)ra[x] - (rb ? (double)rb[x] : 0.0);
			double v0 = (double)ra[x - 1] - (rb ? (double)rb[x - 1] : 0.0);
			double d = fabs(v1 - v0);
			if ((x % stride) == 0)
			{
				bsum += d;
				bcnt++;
			}
			else
			{
				gsum += d;
				gcnt++;
			}
		}
	}
	if (bcnt == 0 || gcnt == 0 || gsum == 0.0)
		return 1.0;
	return (bsum / (double)bcnt) / (gsum / (double)gcnt);
}

static void
test_jpeg_pocs_subsampling_roundtrip(void)
{
	static const int subs[4][2] = {{1, 1}, {2, 1}, {2, 2}, {1, 2}};
	const int w = 37;
	const int h = 29;
	uint8_t *rgb = (uint8_t *)malloc((size_t)w * (size_t)h * 3U);
	CU_ASSERT_PTR_NOT_NULL_FATAL(rgb);

	for (int y = 0; y < h; y++)
	{
		for (int x = 0; x < w; x++)
		{
			size_t o = ((size_t)y * (size_t)w + (size_t)x) * 3U;
			rgb[o + 0] = (uint8_t)((x * 6 + y * 2) % 256);
			rgb[o + 1] = (uint8_t)((y * 7 + x * 3) % 256);
			rgb[o + 2] = (uint8_t)((255 - x * 5 + y * 4) % 256);
		}
	}

	for (int s = 0; s < 4; s++)
	{
		uint8_t *jpg = NULL;
		unsigned long jpg_len = 0;
		rt_jpeg_pocs_result res;
		int unsupported = -1;
		int ok;

		CU_ASSERT_TRUE_FATAL(encode_test_jpeg(rgb, w, h, 3, 60, subs[s][0], subs[s][1], &jpg, &jpg_len));
		memset(&res, 0, sizeof(res));
		ok = rtloader_jpeg_pocs_decode_buffer(jpg, (size_t)jpg_len, RT_JPEG_POCS_16BUI, &res, &unsupported);
		CU_ASSERT_TRUE(ok);
		CU_ASSERT_EQUAL(unsupported, 0);
		CU_ASSERT_EQUAL(res.width, w);
		CU_ASSERT_EQUAL(res.height, h);
		CU_ASSERT_EQUAL(res.num_bands, 3);
		CU_ASSERT_EQUAL(res.sub_x, subs[s][0]);
		CU_ASSERT_EQUAL(res.sub_y, subs[s][1]);
		CU_ASSERT_EQUAL(res.max_int_err, 0);
		CU_ASSERT_TRUE(res.max_frac_err < 0.5);
		rt_jpeg_pocs_result_free(&res);
		free(jpg);
	}

	free(rgb);
}

static void
test_jpeg_pocs_blockiness_and_modes(void)
{
	const int w = 64;
	const int h = 64;
	uint8_t *rgb = (uint8_t *)malloc((size_t)w * (size_t)h * 3U);
	uint8_t *jpg = NULL;
	unsigned long jpg_len = 0;
	uint8_t *base8 = NULL;
	int bw = 0, bh = 0;
	float *base_r = (float *)malloc((size_t)w * (size_t)h * sizeof(float));
	float *base_g = (float *)malloc((size_t)w * (size_t)h * sizeof(float));
	float *base_b = (float *)malloc((size_t)w * (size_t)h * sizeof(float));
	rt_jpeg_pocs_result res16, res32;
	int unsupported = -1;
	int has_subcode = 0;
	double max_mode_diff = 0.0;
	double base_bg, pocs_bg;

	CU_ASSERT_PTR_NOT_NULL_FATAL(rgb);
	CU_ASSERT_PTR_NOT_NULL_FATAL(base_r);
	CU_ASSERT_PTR_NOT_NULL_FATAL(base_g);
	CU_ASSERT_PTR_NOT_NULL_FATAL(base_b);

	for (int y = 0; y < h; y++)
	{
		for (int x = 0; x < w; x++)
		{
			size_t o = ((size_t)y * (size_t)w + (size_t)x) * 3U;
			rgb[o + 0] = (uint8_t)(100 + x / 2 + y / 4);
			rgb[o + 1] = (uint8_t)(128 + y / 4);
			rgb[o + 2] = (uint8_t)(190 - x / 2 + y / 4);
		}
	}

	CU_ASSERT_TRUE_FATAL(encode_test_jpeg(rgb, w, h, 3, 75, 2, 2, &jpg, &jpg_len));
	base8 = decode_baseline_rgb8(jpg, jpg_len, &bw, &bh);
	CU_ASSERT_PTR_NOT_NULL_FATAL(base8);
	for (int i = 0; i < w * h; i++)
	{
		base_r[i] = (float)base8[i * 3 + 0] / 255.0f;
		base_g[i] = (float)base8[i * 3 + 1] / 255.0f;
		base_b[i] = (float)base8[i * 3 + 2] / 255.0f;
	}

	memset(&res16, 0, sizeof(res16));
	memset(&res32, 0, sizeof(res32));
	CU_ASSERT_TRUE_FATAL(rtloader_jpeg_pocs_decode_buffer(jpg, (size_t)jpg_len, RT_JPEG_POCS_16BUI, &res16, &unsupported));
	CU_ASSERT_EQUAL(res16.max_int_err, 0);
	CU_ASSERT_TRUE_FATAL(rtloader_jpeg_pocs_decode_buffer(jpg, (size_t)jpg_len, RT_JPEG_POCS_32BF, &res32, &unsupported));
	CU_ASSERT_EQUAL(res32.max_int_err, 0);

	for (int i = 0; i < w * h; i++)
	{
		if ((res16.u16_bands[0][i] % 257u) != 0u)
			has_subcode = 1;
		double d = fabs(((double)res16.u16_bands[0][i] / 65535.0) - (double)res32.f32_bands[0][i]);
		if (d > max_mode_diff)
			max_mode_diff = d;
		CU_ASSERT_TRUE(res32.f32_bands[0][i] >= 0.0f && res32.f32_bands[0][i] <= 1.0f);
		CU_ASSERT_TRUE(res32.f32_bands[1][i] >= 0.0f && res32.f32_bands[1][i] <= 1.0f);
		CU_ASSERT_TRUE(res32.f32_bands[2][i] >= 0.0f && res32.f32_bands[2][i] <= 1.0f);
	}
	CU_ASSERT_TRUE(has_subcode);
	CU_ASSERT_TRUE(max_mode_diff < 2e-5);

	base_bg = measure_blockiness_ratio(base_b, base_g, w, h, 16);
	pocs_bg = measure_blockiness_ratio(res32.f32_bands[2], res32.f32_bands[1], w, h, 16);
	CU_ASSERT_TRUE(pocs_bg < base_bg);

	rt_jpeg_pocs_result_free(&res16);
	rt_jpeg_pocs_result_free(&res32);
	free(base_r);
	free(base_g);
	free(base_b);
	free(base8);
	free(jpg);
	free(rgb);
}

static void
test_jpeg_pocs_sharp_edge_preservation(void)
{
	const int w = 32;
	const int h = 32;
	uint8_t *gray = (uint8_t *)malloc((size_t)w * (size_t)h);
	uint8_t *jpg = NULL;
	unsigned long jpg_len = 0;
	rt_jpeg_pocs_result res;
	int unsupported = -1;
	double left_mean = 0.0;
	double right_mean = 0.0;

	CU_ASSERT_PTR_NOT_NULL_FATAL(gray);
	for (int y = 0; y < h; y++)
	{
		for (int x = 0; x < w; x++)
			gray[y * w + x] = (x < 16) ? 20u : 235u;
	}

	CU_ASSERT_TRUE_FATAL(encode_test_jpeg(gray, w, h, 1, 75, 1, 1, &jpg, &jpg_len));
	memset(&res, 0, sizeof(res));
	CU_ASSERT_TRUE_FATAL(rtloader_jpeg_pocs_decode_buffer(jpg, (size_t)jpg_len, RT_JPEG_POCS_32BF, &res, &unsupported));
	CU_ASSERT_EQUAL(res.num_bands, 1);
	CU_ASSERT_EQUAL(res.max_int_err, 0);

	for (int y = 0; y < h; y++)
	{
		left_mean += (double)res.f32_bands[0][y * w + 15];
		right_mean += (double)res.f32_bands[0][y * w + 16];
	}
	left_mean /= (double)h;
	right_mean /= (double)h;
	CU_ASSERT_TRUE((right_mean - left_mean) > 0.70);

	rt_jpeg_pocs_result_free(&res);
	free(jpg);
	free(gray);
}

static void
test_jpeg_pocs_grayscale_and_errors(void)
{
	const int w = 16;
	const int h = 16;
	uint8_t *gray = (uint8_t *)malloc((size_t)w * (size_t)h);
	uint8_t *jpg = NULL;
	unsigned long jpg_len = 0;
	uint8_t corrupt[16] = {0xff, 0xd8, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x00};
	uint8_t png_magic[8] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
	rt_jpeg_pocs_result res;
	int unsupported = -1;

	CU_ASSERT_PTR_NOT_NULL_FATAL(gray);
	for (int i = 0; i < w * h; i++)
		gray[i] = (uint8_t)(i);

	CU_ASSERT_TRUE_FATAL(encode_test_jpeg(gray, w, h, 1, 50, 1, 1, &jpg, &jpg_len));
	memset(&res, 0, sizeof(res));
	CU_ASSERT_TRUE_FATAL(rtloader_jpeg_pocs_decode_buffer(jpg, (size_t)jpg_len, RT_JPEG_POCS_16BUI, &res, &unsupported));
	CU_ASSERT_EQUAL(res.num_bands, 1);
	CU_ASSERT_EQUAL(res.max_int_err, 0);
	rt_jpeg_pocs_result_free(&res);
	free(jpg);
	free(gray);

	/* Corrupt JPEG must fail cleanly without exit/crash and not mark unsupported */
	cu_error_msg_reset();
	CU_ASSERT_FALSE(rtloader_jpeg_pocs_decode_buffer(corrupt, sizeof(corrupt), RT_JPEG_POCS_16BUI, &res, &unsupported));
	CU_ASSERT_EQUAL(unsupported, 0);

	/* Non-JPEG bytes must signal fallback via unsupported_out = 1 */
	CU_ASSERT_FALSE(
	    rtloader_jpeg_pocs_decode_buffer(png_magic, sizeof(png_magic), RT_JPEG_POCS_16BUI, &res, &unsupported));
	CU_ASSERT_EQUAL(unsupported, 1);
}

static void
test_jpeg_pocs_gdal_fallback(void)
{
	const char *u8_path = "/vsimem/cu_jpeg_pocs_fallback_u8.tif";
	const char *cf_path = "/vsimem/cu_jpeg_pocs_fallback_cf32.tif";
	GDALDriverH drv;
	GDALDatasetH ds;
	GDALDatasetH opened;
	uint8_t pix[4] = {0, 85, 170, 255};
	float cf_pix[8] = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f};
	uint16_t out16[4] = {0};
	float out32[4] = {0};

	GDALAllRegister();
	drv = GDALGetDriverByName("GTiff");
	CU_ASSERT_PTR_NOT_NULL_FATAL(drv);

	ds = GDALCreate(drv, u8_path, 2, 2, 1, GDT_Byte, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ds);
	CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(ds, 1), GF_Write, 0, 0, 2, 2, pix, 2, 2, GDT_Byte, 0, 0),
			CE_None);
	GDALClose(ds);

	opened = rtloader_jpeg_pocs_open(u8_path, RT_JPEG_POCS_16BUI);
	CU_ASSERT_PTR_NOT_NULL_FATAL(opened);
	CU_ASSERT_EQUAL(GDALGetRasterDataType(GDALGetRasterBand(opened, 1)), GDT_UInt16);
	CU_ASSERT_EQUAL(
	    GDALRasterIO(GDALGetRasterBand(opened, 1), GF_Read, 0, 0, 2, 2, out16, 2, 2, GDT_UInt16, 0, 0), CE_None);
	CU_ASSERT_EQUAL(out16[0], 0);
	CU_ASSERT_EQUAL(out16[1], 85 * 257);
	CU_ASSERT_EQUAL(out16[3], 65535);
	GDALClose(opened);

	opened = rtloader_jpeg_pocs_open(u8_path, RT_JPEG_POCS_32BF);
	CU_ASSERT_PTR_NOT_NULL_FATAL(opened);
	CU_ASSERT_EQUAL(GDALGetRasterDataType(GDALGetRasterBand(opened, 1)), GDT_Float32);
	CU_ASSERT_EQUAL(
	    GDALRasterIO(GDALGetRasterBand(opened, 1), GF_Read, 0, 0, 2, 2, out32, 2, 2, GDT_Float32, 0, 0), CE_None);
	CU_ASSERT_DOUBLE_EQUAL(out32[0], 0.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(out32[3], 1.0, 1e-6);
	GDALClose(opened);

	/* Complex pixel type must be rejected cleanly */
	ds = GDALCreate(drv, cf_path, 2, 2, 1, GDT_CFloat32, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ds);
	CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(ds, 1), GF_Write, 0, 0, 2, 2, cf_pix, 2, 2, GDT_CFloat32, 0, 0),
			CE_None);
	GDALClose(ds);

	cu_error_msg_reset();
	opened = rtloader_jpeg_pocs_open(cf_path, RT_JPEG_POCS_16BUI);
	CU_ASSERT_PTR_NULL(opened);
	CU_ASSERT_PTR_NOT_NULL(strstr(cu_error_msg, "complex"));

	/* Auto mode must leave non-JPEG files untouched in their native pixel type */
	CU_ASSERT_EQUAL(rtloader_jpeg_pocs_is_jpeg(u8_path), 0);
	opened = rtloader_jpeg_pocs_open_auto(u8_path, RT_JPEG_POCS_16BUI);
	CU_ASSERT_PTR_NOT_NULL_FATAL(opened);
	CU_ASSERT_EQUAL(GDALGetRasterDataType(GDALGetRasterBand(opened, 1)), GDT_Byte);
	GDALClose(opened);

	opened = rtloader_jpeg_pocs_open_auto(cf_path, RT_JPEG_POCS_16BUI);
	CU_ASSERT_PTR_NOT_NULL_FATAL(opened);
	CU_ASSERT_EQUAL(GDALGetRasterDataType(GDALGetRasterBand(opened, 1)), GDT_CFloat32);
	GDALClose(opened);

	VSIUnlink(u8_path);
	VSIUnlink(cf_path);
}

static void
test_jpeg_pocs_auto_jpeg_open(void)
{
	const char *jpg_path = "/vsimem/cu_jpeg_pocs_auto.jpg";
	const int w = 16;
	const int h = 16;
	uint8_t *gray = (uint8_t *)malloc((size_t)w * (size_t)h);
	uint8_t *jpg = NULL;
	unsigned long jpg_len = 0;
	VSILFILE *fp;
	GDALDatasetH opened;

	CU_ASSERT_PTR_NOT_NULL_FATAL(gray);
	for (int i = 0; i < w * h; i++)
		gray[i] = (uint8_t)i;
	CU_ASSERT_TRUE_FATAL(encode_test_jpeg(gray, w, h, 1, 60, 1, 1, &jpg, &jpg_len));
	fp = VSIFileFromMemBuffer(jpg_path, jpg, (vsi_l_offset)jpg_len, FALSE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(fp);
	VSIFCloseL(fp);
	free(gray);

	GDALAllRegister();
	CU_ASSERT_EQUAL(rtloader_jpeg_pocs_is_jpeg(jpg_path), 1);
	opened = rtloader_jpeg_pocs_open_auto(jpg_path, RT_JPEG_POCS_16BUI);
	CU_ASSERT_PTR_NOT_NULL_FATAL(opened);
	CU_ASSERT_EQUAL(GDALGetRasterDataType(GDALGetRasterBand(opened, 1)), GDT_UInt16);
	CU_ASSERT_EQUAL(GDALGetRasterXSize(opened), w);
	CU_ASSERT_EQUAL(GDALGetRasterYSize(opened), h);
	GDALClose(opened);

	VSIUnlink(jpg_path);
	free(jpg);
}

static void
test_jpeg_pocs_no_audit_and_openmp_exact(void)
{
	const int w = 64;
	const int h = 64;
	const size_t n = (size_t)w * (size_t)h;
	uint8_t *rgb = (uint8_t *)malloc(n * 3U);
	uint8_t *jpg = NULL;
	unsigned long jpg_len = 0;
	rt_jpeg_pocs_result ref16, noaud16, ref32, noaud32;
	int unsupported = 0;
#ifdef CU_HAVE_OMP_H
	int saved_threads = omp_get_max_threads();
#endif

	CU_ASSERT_PTR_NOT_NULL_FATAL(rgb);
	for (int y = 0; y < h; y++)
	{
		for (int x = 0; x < w; x++)
		{
			size_t i = ((size_t)y * (size_t)w + (size_t)x) * 3U;
			rgb[i] = (uint8_t)((x * 4) & 255);
			rgb[i + 1] = (uint8_t)((y * 4) & 255);
			rgb[i + 2] = (uint8_t)(((x + y) * 2) & 255);
		}
	}
	CU_ASSERT_TRUE_FATAL(encode_test_jpeg(rgb, w, h, 3, 75, 2, 2, &jpg, &jpg_len));
	free(rgb);

#ifdef CU_HAVE_OMP_H
	omp_set_num_threads(1);
#endif
	memset(&ref16, 0, sizeof(ref16));
	CU_ASSERT_TRUE_FATAL(rtloader_jpeg_pocs_decode_buffer(jpg, (size_t)jpg_len, RT_JPEG_POCS_16BUI, &ref16, &unsupported));
	CU_ASSERT_EQUAL(ref16.max_int_err, 0);
	CU_ASSERT_TRUE(ref16.max_frac_err < 0.5);

	memset(&ref32, 0, sizeof(ref32));
	CU_ASSERT_TRUE_FATAL(rtloader_jpeg_pocs_decode_buffer(jpg, (size_t)jpg_len, RT_JPEG_POCS_32BF, &ref32, &unsupported));

#ifdef CU_HAVE_OMP_H
	omp_set_num_threads(4);
#endif
	memset(&noaud16, 0, sizeof(noaud16));
	CU_ASSERT_TRUE_FATAL(
	    rtloader_jpeg_pocs_decode_buffer_ex(jpg, (size_t)jpg_len, RT_JPEG_POCS_16BUI, 0, &noaud16, &unsupported));
	CU_ASSERT_EQUAL(noaud16.max_int_err, 0);
	CU_ASSERT_EQUAL(noaud16.max_frac_err, 0.0);

	memset(&noaud32, 0, sizeof(noaud32));
	CU_ASSERT_TRUE_FATAL(
	    rtloader_jpeg_pocs_decode_buffer_ex(jpg, (size_t)jpg_len, RT_JPEG_POCS_32BF, 0, &noaud32, &unsupported));
	CU_ASSERT_EQUAL(noaud32.max_int_err, 0);
	CU_ASSERT_EQUAL(noaud32.max_frac_err, 0.0);

	for (int b = 0; b < 3; b++)
	{
		CU_ASSERT_EQUAL(memcmp(ref16.u16_bands[b], noaud16.u16_bands[b], n * sizeof(uint16_t)), 0);
		CU_ASSERT_EQUAL(memcmp(ref32.f32_bands[b], noaud32.f32_bands[b], n * sizeof(float)), 0);
	}

	rt_jpeg_pocs_result_free(&ref16);
	rt_jpeg_pocs_result_free(&noaud16);
	rt_jpeg_pocs_result_free(&ref32);
	rt_jpeg_pocs_result_free(&noaud32);
	free(jpg);
#ifdef CU_HAVE_OMP_H
	omp_set_num_threads(saved_threads);
#endif
}

#else

static void
test_jpeg_pocs_disabled_stub(void)
{
	rt_jpeg_pocs_result res;
	int unsupported = 0;
	uint8_t dummy[4] = {0xff, 0xd8, 0xff, 0xd9};

	CU_ASSERT_EQUAL(rtloader_jpeg_pocs_have_libjpeg(), 0);
	CU_ASSERT_FALSE(rtloader_jpeg_pocs_decode_buffer(dummy, sizeof(dummy), RT_JPEG_POCS_16BUI, &res, &unsupported));
	CU_ASSERT_EQUAL(unsupported, 1);
}

#endif /* HAVE_LIBJPEG */

void jpeg_pocs_suite_setup(void);
void
jpeg_pocs_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("jpeg_pocs", NULL, NULL);
	if (!suite)
		return;
#ifdef HAVE_LIBJPEG
	PG_ADD_TEST(suite, test_jpeg_pocs_subsampling_roundtrip);
	PG_ADD_TEST(suite, test_jpeg_pocs_blockiness_and_modes);
	PG_ADD_TEST(suite, test_jpeg_pocs_sharp_edge_preservation);
	PG_ADD_TEST(suite, test_jpeg_pocs_grayscale_and_errors);
	PG_ADD_TEST(suite, test_jpeg_pocs_gdal_fallback);
	PG_ADD_TEST(suite, test_jpeg_pocs_auto_jpeg_open);
	PG_ADD_TEST(suite, test_jpeg_pocs_no_audit_and_openmp_exact);
#else
	PG_ADD_TEST(suite, test_jpeg_pocs_disabled_stub);
#endif
}
