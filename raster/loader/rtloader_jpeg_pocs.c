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

#include "rtloader_jpeg_pocs.h"

#include "../../postgis_config.h"
#include "librtcore.h"

#include "cpl_string.h"
#include "cpl_vsi.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef HAVE_LIBJPEG
#include <jpeglib.h>
#include <setjmp.h>

#ifndef RT_MAX_ALLOC_SIZE
#define RT_MAX_ALLOC_SIZE 0x3fffffffUL
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define POCS_LUMA_ITERATIONS 6
#define POCS_CHROMA_ITERATIONS 16
#define POCS_ALPHA 0.95
#define POCS_SIGMA 2.5
#define POCS_HALF_EPS (0.5 - 1e-4)
#define POCS_EXP_LUT_MAX 16.0
#define POCS_EXP_LUT_N 1024
#endif

void
rt_jpeg_pocs_result_free(rt_jpeg_pocs_result *res)
{
	if (!res)
		return;
	for (int i = 0; i < 3; i++)
	{
		free(res->u16_bands[i]);
		res->u16_bands[i] = NULL;
		free(res->f32_bands[i]);
		res->f32_bands[i] = NULL;
	}
	memset(res, 0, sizeof(*res));
}

int
rtloader_jpeg_pocs_have_libjpeg(void)
{
#ifdef HAVE_LIBJPEG
	return 1;
#else
	return 0;
#endif
}

int
rtloader_jpeg_pocs_is_jpeg(const char *path)
{
#ifndef HAVE_LIBJPEG
	(void)path;
	return 0;
#else
	VSILFILE *fp;
	uint8_t magic[2] = {0, 0};
	size_t nread;

	if (!path || path[0] == '\0')
		return 0;

	fp = VSIFOpenL(path, "rb");
	if (!fp)
		return 0;

	nread = VSIFReadL(magic, 1, 2, fp);
	VSIFCloseL(fp);
	return (nread == 2 && magic[0] == 0xff && magic[1] == 0xd8);
#endif
}

#ifdef HAVE_LIBJPEG

static inline double
pocs_clampd(double x, double lo, double hi)
{
	return x < lo ? lo : (x > hi ? hi : x);
}

static inline int
pocs_clampi(int x, int lo, int hi)
{
	return x < lo ? lo : (x > hi ? hi : x);
}

static int
pocs_mul_size(size_t a, size_t b, size_t *out)
{
	if (a != 0 && b > RT_MAX_ALLOC_SIZE / a)
		return 0;
	*out = a * b;
	return 1;
}

static void *
pocs_alloc_mul(size_t count, size_t elem_size)
{
	size_t bytes = 0;
	if (!pocs_mul_size(count, elem_size, &bytes) || bytes == 0)
		return NULL;
	return malloc(bytes);
}

static void
pocs_copy_metadata(GDALDatasetH src, GDALDatasetH dst)
{
	double gt[6];
	const char *proj;
	int ngcp;
	char **domains;

	if (!src || !dst)
		return;

	if (GDALGetGeoTransform(src, gt) == CE_None)
		GDALSetGeoTransform(dst, gt);

	proj = GDALGetProjectionRef(src);
	if (proj && proj[0] != '\0')
		GDALSetProjection(dst, proj);

	ngcp = GDALGetGCPCount(src);
	if (ngcp > 0)
		GDALSetGCPs(dst, ngcp, GDALGetGCPs(src), GDALGetGCPProjection(src));

	/* GDAL < 3.10 JPEG drivers omit the default domain from GetMetadataDomainList()
	 * until GetMetadata(NULL) triggers lazy EXIF loading. */
	{
		char **def_md = GDALGetMetadata(src, NULL);
		if (def_md)
			GDALSetMetadata(dst, def_md, NULL);
	}

	domains = GDALGetMetadataDomainList(src);
	if (domains)
	{
		for (int i = 0; domains[i]; i++)
		{
			char **md;
			if (domains[i][0] == '\0' || strcmp(domains[i], "IMAGE_STRUCTURE") == 0)
				continue;
			md = GDALGetMetadata(src, domains[i]);
			if (md)
				GDALSetMetadata(dst, md, domains[i]);
		}
		CSLDestroy(domains);
	}
}

static GDALDatasetH
pocs_fallback_cleanup(GDALDatasetH src, GDALDatasetH mem, uint8_t *row_u8, uint16_t *row_u16, float *row_f32)
{
	free(row_u8);
	free(row_u16);
	free(row_f32);
	if (mem)
		GDALClose(mem);
	if (src)
		GDALClose(src);
	return NULL;
}

static GDALDatasetH
pocs_fallback_gdal_open(const char *path, rt_jpeg_pocs_mode mode)
{
	GDALDatasetH src = GDALOpenShared(path, GA_ReadOnly);
	GDALDriverH mem_drv;
	GDALDatasetH mem;
	GDALDataType target_dt;
	int w, h, nband;
	int has_byte = 0;
	size_t npix;
	uint8_t *row_u8 = NULL;
	uint16_t *row_u16 = NULL;
	float *row_f32 = NULL;

	if (!src)
		return NULL;

	nband = GDALGetRasterCount(src);
	if (nband <= 0)
	{
		rterror("No bands found in raster: %s", path);
		return pocs_fallback_cleanup(src, NULL, NULL, NULL, NULL);
	}

	for (int b = 1; b <= nband; b++)
	{
		GDALDataType dt = GDALGetRasterDataType(GDALGetRasterBand(src, b));
		if (GDALDataTypeIsComplex(dt))
		{
			rterror("--jpeg-pocs does not support complex pixel types in %s", path);
			return pocs_fallback_cleanup(src, NULL, NULL, NULL, NULL);
		}
		if (dt == GDT_Byte)
			has_byte = 1;
	}

	if (!has_byte)
		return src;

	w = GDALGetRasterXSize(src);
	h = GDALGetRasterYSize(src);
	if (w <= 0 || h <= 0 || !pocs_mul_size((size_t)w, (size_t)h, &npix))
	{
		rterror("Invalid raster dimensions for --jpeg-pocs promotion: %s", path);
		return pocs_fallback_cleanup(src, NULL, NULL, NULL, NULL);
	}

	target_dt = (mode == RT_JPEG_POCS_32BF) ? GDT_Float32 : GDT_UInt16;
	mem_drv = GDALGetDriverByName("MEM");
	if (!mem_drv)
	{
		rterror("GDAL MEM driver is unavailable");
		return pocs_fallback_cleanup(src, NULL, NULL, NULL, NULL);
	}

	mem = GDALCreate(mem_drv, "", w, h, 0, target_dt, NULL);
	if (!mem)
	{
		rterror("Could not create GDAL MEM dataset for %s", path);
		return pocs_fallback_cleanup(src, NULL, NULL, NULL, NULL);
	}

	row_u8 = (uint8_t *)malloc((size_t)w);
	row_u16 = (mode == RT_JPEG_POCS_16BUI) ? (uint16_t *)pocs_alloc_mul((size_t)w, sizeof(uint16_t)) : NULL;
	row_f32 = (mode == RT_JPEG_POCS_32BF) ? (float *)pocs_alloc_mul((size_t)w, sizeof(float)) : NULL;
	if (!row_u8 || (mode == RT_JPEG_POCS_16BUI && !row_u16) || (mode == RT_JPEG_POCS_32BF && !row_f32))
	{
		rterror("Out of memory promoting raster bands for %s", path);
		return pocs_fallback_cleanup(src, mem, row_u8, row_u16, row_f32);
	}

	for (int b = 1; b <= nband; b++)
	{
		GDALRasterBandH sb = GDALGetRasterBand(src, b);
		GDALDataType dt = GDALGetRasterDataType(sb);
		GDALDataType dst_dt = (dt == GDT_Byte) ? target_dt : dt;
		GDALRasterBandH db;
		int hasnodata = 0;
		double nodata = GDALGetRasterNoDataValue(sb, &hasnodata);

		if (GDALAddBand(mem, dst_dt, NULL) != CE_None)
		{
			rterror("Could not add band %d to GDAL MEM dataset for %s", b, path);
			return pocs_fallback_cleanup(src, mem, row_u8, row_u16, row_f32);
		}
		db = GDALGetRasterBand(mem, b);
		GDALSetRasterColorInterpretation(db, GDALGetRasterColorInterpretation(sb));

		if (dt == GDT_Byte)
		{
			if (hasnodata)
			{
				if (nodata >= 0.0 && nodata <= 255.0)
					nodata = (mode == RT_JPEG_POCS_32BF) ? (nodata / 255.0) : (double)lrint(nodata * 257.0);
				GDALSetRasterNoDataValue(db, nodata);
			}
			for (int y = 0; y < h; y++)
			{
				void *dst_row;
				if (GDALRasterIO(sb, GF_Read, 0, y, w, 1, row_u8, w, 1, GDT_Byte, 0, 0) != CE_None)
				{
					rterror("Failed reading band %d row %d from %s", b, y, path);
					return pocs_fallback_cleanup(src, mem, row_u8, row_u16, row_f32);
				}
				if (mode == RT_JPEG_POCS_32BF)
				{
					for (int x = 0; x < w; x++)
						row_f32[x] = (float)((double)row_u8[x] / 255.0);
					dst_row = row_f32;
				}
				else
				{
					if (!row_u16)
						return pocs_fallback_cleanup(src, mem, row_u8, row_u16, row_f32);
					for (int x = 0; x < w; x++)
						row_u16[x] = (uint16_t)row_u8[x] * 257u;
					dst_row = row_u16;
				}
				if (GDALRasterIO(db, GF_Write, 0, y, w, 1, dst_row, w, 1, target_dt, 0, 0) != CE_None)
				{
					rterror("Failed writing promoted band %d row %d for %s", b, y, path);
					return pocs_fallback_cleanup(src, mem, row_u8, row_u16, row_f32);
				}
			}
		}
		else
		{
			size_t pix_bytes = (size_t)GDALGetDataTypeSizeBytes(dt);
			void *raw = pocs_alloc_mul(npix, pix_bytes);
			if (!raw)
			{
				rterror("Out of memory copying band %d for %s", b, path);
				return pocs_fallback_cleanup(src, mem, row_u8, row_u16, row_f32);
			}
			if (hasnodata)
				GDALSetRasterNoDataValue(db, nodata);
			if (GDALRasterIO(sb, GF_Read, 0, 0, w, h, raw, w, h, dt, 0, 0) != CE_None ||
			    GDALRasterIO(db, GF_Write, 0, 0, w, h, raw, w, h, dt, 0, 0) != CE_None)
			{
				rterror("Failed copying band %d for %s", b, path);
				free(raw);
				return pocs_fallback_cleanup(src, mem, row_u8, row_u16, row_f32);
			}
			free(raw);
		}
	}

	free(row_u8);
	free(row_u16);
	free(row_f32);
	pocs_copy_metadata(src, mem);
	GDALClose(src);
	return mem;
}

typedef struct
{
	double c[8][8];
	double ct[8][8];
	double exp_lut[POCS_EXP_LUT_N + 1];
} pocs_dct_table;

typedef struct
{
	int wb;
	int hb;
	int w;
	int h;
	int q[64];
	int16_t *coef;
	float *plane;
} pocs_plane;

typedef struct
{
	int img_w;
	int img_h;
	int ncomp;
	int sub_x;
	int sub_y;
	int unsupported;
	pocs_plane planes[3];
} pocs_image;

typedef struct
{
	struct jpeg_error_mgr pub;
	jmp_buf setjmp_buf;
	char msg[JMSG_LENGTH_MAX];
} pocs_err_mgr;

static void
pocs_init_dct_table(pocs_dct_table *tbl)
{
	for (int k = 0; k < 8; k++)
	{
		double alpha = (k == 0) ? (1.0 / sqrt(8.0)) : 0.5;
		for (int n = 0; n < 8; n++)
		{
			double v = alpha * cos(M_PI * (2.0 * n + 1.0) * k / 16.0);
			tbl->c[k][n] = v;
			tbl->ct[n][k] = v;
		}
	}
	for (int i = 0; i <= POCS_EXP_LUT_N; i++)
		tbl->exp_lut[i] = exp(-(double)i * (POCS_EXP_LUT_MAX / (double)POCS_EXP_LUT_N));
}

static inline double
pocs_exp_neg(const pocs_dct_table *tbl, double x)
{
	double pos;
	int idx;
	double frac;

	if (x >= POCS_EXP_LUT_MAX)
		return 0.0;
	pos = x * ((double)POCS_EXP_LUT_N / POCS_EXP_LUT_MAX);
	idx = (int)pos;
	frac = pos - (double)idx;
	return tbl->exp_lut[idx] + frac * (tbl->exp_lut[idx + 1] - tbl->exp_lut[idx]);
}

static void
pocs_fdct_8x8(const pocs_dct_table *tbl, const double in[64], double d[64])
{
	double tmp[64];
	for (int y = 0; y < 8; y++)
	{
		const double *ir = &in[y * 8];
		double *tr = &tmp[y * 8];
		for (int u = 0; u < 8; u++)
		{
			double s = 0.0;
			for (int x = 0; x < 8; x++)
				s += (ir[x] - 128.0) * tbl->ct[x][u];
			tr[u] = s;
		}
	}
	for (int v = 0; v < 8; v++)
	{
		const double *c = tbl->c[v];
		double *dr = &d[v * 8];
		for (int u = 0; u < 8; u++)
		{
			double s = 0.0;
			for (int y = 0; y < 8; y++)
				s += c[y] * tmp[y * 8 + u];
			dr[u] = s;
		}
	}
}

static void
pocs_idct_8x8(const pocs_dct_table *tbl, const double d[64], double out[64])
{
	double tmp[64];
	for (int y = 0; y < 8; y++)
	{
		const double *ct = tbl->ct[y];
		double *tr = &tmp[y * 8];
		for (int u = 0; u < 8; u++)
		{
			double s = 0.0;
			for (int k = 0; k < 8; k++)
				s += ct[k] * d[k * 8 + u];
			tr[u] = s;
		}
	}
	for (int y = 0; y < 8; y++)
	{
		const double *tr = &tmp[y * 8];
		double *orow = &out[y * 8];
		for (int x = 0; x < 8; x++)
		{
			double s = 0.0;
			for (int u = 0; u < 8; u++)
				s += tr[u] * tbl->c[u][x];
			orow[x] = s + 128.0;
		}
	}
}

static inline double
pocs_cubic_weight(double t)
{
	double a = fabs(t);
	if (a >= 2.0)
		return 0.0;
	if (a <= 1.0)
		return (1.5 * a - 2.5) * a * a + 1.0;
	return ((-0.5 * a + 2.5) * a - 4.0) * a + 2.0;
}

static void
pocs_image_free(pocs_image *img)
{
	if (!img)
		return;
	for (int i = 0; i < 3; i++)
	{
		free(img->planes[i].coef);
		img->planes[i].coef = NULL;
		free(img->planes[i].plane);
		img->planes[i].plane = NULL;
	}
}

static void
pocs_error_exit(j_common_ptr cinfo)
{
	pocs_err_mgr *err = (pocs_err_mgr *)cinfo->err;
	(*cinfo->err->format_message)(cinfo, err->msg);
	longjmp(err->setjmp_buf, 1);
}

static void
pocs_emit_message(j_common_ptr cinfo, int msg_level)
{
	(void)cinfo;
	(void)msg_level;
}

static int
pocs_read_planes_inner(const uint8_t *data, size_t data_len, struct jpeg_decompress_struct *cinfo, pocs_image *img)
{
	jvirt_barray_ptr *coefs;
	int is_ycbcr;
	int is_gray;

	jpeg_create_decompress(cinfo);
	jpeg_mem_src(cinfo, data, (unsigned long)data_len);
	if (jpeg_read_header(cinfo, TRUE) != JPEG_HEADER_OK)
		return 0;

	if (cinfo->data_precision != 8 || cinfo->image_width == 0 || cinfo->image_height == 0 ||
	    cinfo->image_width > INT_MAX || cinfo->image_height > INT_MAX)
	{
		img->unsupported = 1;
		return 0;
	}

	is_ycbcr = (cinfo->num_components == 3 && cinfo->jpeg_color_space == JCS_YCbCr);
	is_gray = (cinfo->num_components == 1 && cinfo->jpeg_color_space == JCS_GRAYSCALE);
	if (!is_ycbcr && !is_gray)
	{
		img->unsupported = 1;
		return 0;
	}

	if (is_ycbcr)
	{
		int hy = cinfo->comp_info[0].h_samp_factor;
		int vy = cinfo->comp_info[0].v_samp_factor;
		int hb = cinfo->comp_info[1].h_samp_factor;
		int vb = cinfo->comp_info[1].v_samp_factor;
		int hr = cinfo->comp_info[2].h_samp_factor;
		int vr = cinfo->comp_info[2].v_samp_factor;
		int sx, sy;

		if (hb <= 0 || vb <= 0 || hb != hr || vb != vr || (hy % hb) != 0 || (vy % vb) != 0)
		{
			img->unsupported = 1;
			return 0;
		}
		sx = hy / hb;
		sy = vy / vb;
		if ((sx != 1 && sx != 2) || (sy != 1 && sy != 2))
		{
			img->unsupported = 1;
			return 0;
		}
		img->sub_x = sx;
		img->sub_y = sy;
	}
	else
	{
		img->sub_x = 1;
		img->sub_y = 1;
	}

	coefs = jpeg_read_coefficients(cinfo);
	if (!coefs)
		return 0;

	img->img_w = (int)cinfo->image_width;
	img->img_h = (int)cinfo->image_height;
	img->ncomp = cinfo->num_components;

	for (int ci = 0; ci < img->ncomp; ci++)
	{
		jpeg_component_info *info = &cinfo->comp_info[ci];
		pocs_plane *p = &img->planes[ci];
		JQUANT_TBL *qt;
		size_t nblocks = 0;
		size_t ncoef = 0;
		size_t npix = 0;

		if (info->quant_tbl_no < 0 || info->quant_tbl_no >= NUM_QUANT_TBLS)
			return 0;
		qt = cinfo->quant_tbl_ptrs[info->quant_tbl_no];
		if (!qt)
			return 0;
		for (int k = 0; k < 64; k++)
		{
			if (qt->quantval[k] == 0)
				return 0;
			p->q[k] = (int)qt->quantval[k];
		}

		if (info->width_in_blocks == 0 || info->height_in_blocks == 0 ||
		    info->width_in_blocks > (JDIMENSION)(INT_MAX / 8) ||
		    info->height_in_blocks > (JDIMENSION)(INT_MAX / 8))
			return 0;

		p->wb = (int)info->width_in_blocks;
		p->hb = (int)info->height_in_blocks;
		p->w = p->wb * 8;
		p->h = p->hb * 8;

		if (!pocs_mul_size((size_t)p->wb, (size_t)p->hb, &nblocks) || !pocs_mul_size(nblocks, 64U, &ncoef) ||
		    !pocs_mul_size((size_t)p->w, (size_t)p->h, &npix))
		{
			rterror("JPEG plane dimensions exceed allocation limit");
			return 0;
		}

		p->coef = (int16_t *)pocs_alloc_mul(ncoef, sizeof(int16_t));
		p->plane = (float *)pocs_alloc_mul(npix, sizeof(float));
		if (!p->coef || !p->plane)
		{
			rterror("Out of memory allocating JPEG coefficient plane");
			return 0;
		}

		for (int by = 0; by < p->hb; by++)
		{
			JBLOCKARRAY row =
			    cinfo->mem->access_virt_barray((j_common_ptr)cinfo, coefs[ci], (JDIMENSION)by, 1, FALSE);
			for (int bx = 0; bx < p->wb; bx++)
			{
				int16_t *dst = p->coef + ((size_t)by * (size_t)p->wb + (size_t)bx) * 64U;
				for (int k = 0; k < 64; k++)
					dst[k] = (int16_t)row[0][bx][k];
			}
		}
	}

	jpeg_finish_decompress(cinfo);
	return 1;
}

static int
pocs_try_read_planes(const uint8_t *data,
		     size_t data_len,
		     pocs_err_mgr *jerr,
		     struct jpeg_decompress_struct *cinfo,
		     pocs_image *img)
{
	if (setjmp(jerr->setjmp_buf) != 0)
		return 0;
	return pocs_read_planes_inner(data, data_len, cinfo, img);
}

static int
pocs_run_plane(const pocs_dct_table *tbl,
	       pocs_plane *p,
	       float *nxt,
	       int iterations,
	       int *max_int_err,
	       double *max_frac_err)
{
	const int w = p->w;
	const int h = p->h;
	const int wb = p->wb;
	const int hb = p->hb;
	const double inv_2sig2 = 1.0 / (2.0 * POCS_SIGMA * POCS_SIGMA);
	double qd[64];

	for (int k = 0; k < 64; k++)
		qd[k] = (double)p->q[k];

	/* Initial exact float IDCT from quantized DCT coefficients */
#ifdef _OPENMP
#pragma omp parallel for schedule(static)
#endif
	for (int by = 0; by < hb; by++)
	{
		double dblk[64];
		double blk_out[64];
		const size_t y0 = (size_t)by * 8U;
		for (int bx = 0; bx < wb; bx++)
		{
			const size_t x0 = (size_t)bx * 8U;
			const int16_t *qc = p->coef + ((size_t)by * (size_t)wb + (size_t)bx) * 64U;
			for (int k = 0; k < 64; k++)
				dblk[k] = (double)qc[k] * qd[k];
			pocs_idct_8x8(tbl, dblk, blk_out);
			for (int r = 0; r < 8; r++)
			{
				float *dr = p->plane + (y0 + (size_t)r) * (size_t)w + x0;
				for (int k = 0; k < 8; k++)
					dr[k] = (float)blk_out[r * 8 + k];
			}
		}
	}

	/* POCS iterations: fused block-row diffusion + [0,255] clamp + DCT box projection.
	 * Each block row keeps its own 8 left/up weights so rows run safely in parallel.
	 * The read plane stays immutable until every block row writes the next plane. */
	for (int it = 0; it < iterations; it++)
	{
		const float *src = (it & 1) ? nxt : p->plane;
		float *dst = (it & 1) ? p->plane : nxt;
#ifdef _OPENMP
#pragma omp parallel for schedule(static)
#endif
		for (int by = 0; by < hb; by++)
		{
			double dblk[64];
			double blk[64];
			double left_w[8];
			double up_w[8];
			const size_t y0 = (size_t)by * 8U;

			for (int r = 0; r < 8; r++)
				left_w[r] = 1.0;

			for (int bx = 0; bx < wb; bx++)
			{
				const size_t x0 = (size_t)bx * 8U;
				const int16_t *qc = p->coef + ((size_t)by * (size_t)wb + (size_t)bx) * 64U;

				for (int r = 0; r < 8; r++)
				{
					const int y = by * 8 + r;
					const size_t ym = (y > 0) ? (size_t)(y - 1) : 0U;
					const size_t yp = (y + 1 < h) ? (size_t)(y + 1) : (size_t)(h - 1);
					const float *rc = src + (size_t)y * (size_t)w;
					const float *ru = src + ym * (size_t)w;
					const float *rd = src + yp * (size_t)w;
					double prev_w = left_w[r];

					for (int col = 0; col < 8; col++)
					{
						const int x = bx * 8 + col;
						const double c = (double)rc[x];
						const int xm = (x > 0) ? x - 1 : 0;
						const int xp = (x + 1 < w) ? x + 1 : w - 1;
						const double dL = (double)rc[xm] - c;
						const double dR = (double)rc[xp] - c;
						const double dU = (double)ru[x] - c;
						const double dD = (double)rd[x] - c;
						const double wL = prev_w;
						const double wR =
						    (x + 1 < w) ? pocs_exp_neg(tbl, (dR * dR) * inv_2sig2) : 1.0;
						const double wU =
						    r ? up_w[col]
						      : ((y > 0) ? pocs_exp_neg(tbl, (dU * dU) * inv_2sig2) : 1.0);
						const double wD =
						    (y + 1 < h) ? pocs_exp_neg(tbl, (dD * dD) * inv_2sig2) : 1.0;
						const double wsum = wL + wR + wU + wD;
						const double delta =
						    (wL * dL + wR * dR + wU * dU + wD * dD) / (1.0 + wsum);
						prev_w = wR;
						up_w[col] = wD;
						blk[r * 8 + col] = (double)(float)pocs_clampd(c + POCS_ALPHA * delta, 0.0, 255.0);
					}
					left_w[r] = prev_w;
				}

				pocs_fdct_8x8(tbl, blk, dblk);
				for (int k = 0; k < 64; k++)
				{
					const double qv = qd[k];
					const double center = (double)qc[k] * qv;
					const double half = POCS_HALF_EPS * qv;
					const double lo = center - half;
					const double hi = center + half;
					if (dblk[k] < lo)
						dblk[k] = lo;
					else if (dblk[k] > hi)
						dblk[k] = hi;
				}
				pocs_idct_8x8(tbl, dblk, blk);
				for (int r = 0; r < 8; r++)
				{
					float *dr = dst + (y0 + (size_t)r) * (size_t)w + x0;
					for (int k = 0; k < 8; k++)
						dr[k] = (float)blk[r * 8 + k];
				}
			}
		}
	}

	if (iterations & 1)
		memcpy(p->plane, nxt, (size_t)w * (size_t)h * sizeof(float));

	if (max_int_err || max_frac_err)
	{
		double blk_in[64];
		double dblk[64];
		for (int by = 0; by < hb; by++)
		{
			const size_t y0 = (size_t)by * 8U;
			for (int bx = 0; bx < wb; bx++)
			{
				const size_t x0 = (size_t)bx * 8U;
				const int16_t *qc = p->coef + ((size_t)by * (size_t)wb + (size_t)bx) * 64U;
				for (int r = 0; r < 8; r++)
				{
					const float *sr = p->plane + (y0 + (size_t)r) * (size_t)w + x0;
					for (int k = 0; k < 8; k++)
						blk_in[r * 8 + k] = (double)sr[k];
				}
				pocs_fdct_8x8(tbl, blk_in, dblk);
				for (int k = 0; k < 64; k++)
				{
					double qf = dblk[k] / qd[k];
					double ferr = fabs(qf - (double)qc[k]);
					int ierr = abs((int)llround(qf) - (int)qc[k]);
					if (max_frac_err && ferr > *max_frac_err)
						*max_frac_err = ferr;
					if (max_int_err && ierr > *max_int_err)
						*max_int_err = ierr;
				}
			}
		}
	}

	return 1;
}

static int
pocs_upsample_chroma(const pocs_image *img, float **cb_out, float **cr_out)
{
	const int img_w = img->img_w;
	const int img_h = img->img_h;
	const int cw = img->planes[1].w;
	const int ch = img->planes[1].h;
	const int sx = img->sub_x;
	const int sy = img->sub_y;
	const int max_cx = pocs_clampi((img_w + sx - 1) / sx - 1, 0, cw - 1);
	const int max_cy = pocs_clampi((img_h + sy - 1) / sy - 1, 0, ch - 1);
	const int work_h = max_cy + 1;
	size_t full_pix = 0;
	size_t horiz_pix = 0;
	float *cb_full = NULL;
	float *cr_full = NULL;
	float *cb_h = NULL;
	float *cr_h = NULL;
	int *ix_arr = NULL;
	double *wx_arr = NULL;

	if (!pocs_mul_size((size_t)img_w, (size_t)img_h, &full_pix))
		return 0;

	cb_full = (float *)pocs_alloc_mul(full_pix, sizeof(float));
	cr_full = (float *)pocs_alloc_mul(full_pix, sizeof(float));
	if (!cb_full || !cr_full)
	{
		free(cb_full);
		free(cr_full);
		return 0;
	}

	if (sx == 1 && sy == 1)
	{
		for (int y = 0; y < img_h; y++)
		{
			memcpy(cb_full + (size_t)y * (size_t)img_w,
			       img->planes[1].plane + (size_t)y * (size_t)cw,
			       (size_t)img_w * sizeof(float));
			memcpy(cr_full + (size_t)y * (size_t)img_w,
			       img->planes[2].plane + (size_t)y * (size_t)cw,
			       (size_t)img_w * sizeof(float));
		}
		*cb_out = cb_full;
		*cr_out = cr_full;
		return 1;
	}

	if (!pocs_mul_size((size_t)img_w, (size_t)work_h, &horiz_pix))
	{
		free(cb_full);
		free(cr_full);
		return 0;
	}

	cb_h = (float *)pocs_alloc_mul(horiz_pix, sizeof(float));
	cr_h = (float *)pocs_alloc_mul(horiz_pix, sizeof(float));
	ix_arr = (int *)pocs_alloc_mul((size_t)img_w, sizeof(int));
	wx_arr = (double *)pocs_alloc_mul((size_t)img_w * 4U, sizeof(double));
	if (!cb_h || !cr_h || !ix_arr || !wx_arr)
	{
		free(cb_h);
		free(cr_h);
		free(ix_arr);
		free(wx_arr);
		free(cb_full);
		free(cr_full);
		return 0;
	}

	for (int x = 0; x < img_w; x++)
	{
		double fx = ((double)x + 0.5) / (double)sx - 0.5;
		int ix = (int)floor(fx);
		double dx = fx - (double)ix;
		ix_arr[x] = ix;
		for (int i = 0; i < 4; i++)
			wx_arr[(size_t)x * 4U + (size_t)i] = pocs_cubic_weight(dx - (double)(i - 1));
	}

	for (int cy = 0; cy < work_h; cy++)
	{
		const float *cb_r = img->planes[1].plane + (size_t)cy * (size_t)cw;
		const float *cr_r = img->planes[2].plane + (size_t)cy * (size_t)cw;
		float *cb_o = cb_h + (size_t)cy * (size_t)img_w;
		float *cr_o = cr_h + (size_t)cy * (size_t)img_w;
		for (int x = 0; x < img_w; x++)
		{
			int ix = ix_arr[x];
			const double *w = &wx_arr[(size_t)x * 4U];
			double sb = 0.0;
			double sr = 0.0;
			for (int i = 0; i < 4; i++)
			{
				int xx = pocs_clampi(ix + i - 1, 0, max_cx);
				sb += w[i] * (double)cb_r[xx];
				sr += w[i] * (double)cr_r[xx];
			}
			cb_o[x] = (float)sb;
			cr_o[x] = (float)sr;
		}
	}

	for (int y = 0; y < img_h; y++)
	{
		double fy = ((double)y + 0.5) / (double)sy - 0.5;
		int iy = (int)floor(fy);
		double dy = fy - (double)iy;
		double wy[4];
		int yy[4];
		const float *cb0, *cb1, *cb2, *cb3;
		const float *cr0, *cr1, *cr2, *cr3;
		float *cbo = cb_full + (size_t)y * (size_t)img_w;
		float *cro = cr_full + (size_t)y * (size_t)img_w;

		for (int j = 0; j < 4; j++)
		{
			wy[j] = pocs_cubic_weight(dy - (double)(j - 1));
			yy[j] = pocs_clampi(iy + j - 1, 0, max_cy);
		}
		cb0 = cb_h + (size_t)yy[0] * (size_t)img_w;
		cb1 = cb_h + (size_t)yy[1] * (size_t)img_w;
		cb2 = cb_h + (size_t)yy[2] * (size_t)img_w;
		cb3 = cb_h + (size_t)yy[3] * (size_t)img_w;
		cr0 = cr_h + (size_t)yy[0] * (size_t)img_w;
		cr1 = cr_h + (size_t)yy[1] * (size_t)img_w;
		cr2 = cr_h + (size_t)yy[2] * (size_t)img_w;
		cr3 = cr_h + (size_t)yy[3] * (size_t)img_w;
		for (int x = 0; x < img_w; x++)
		{
			cbo[x] = (float)(wy[0] * (double)cb0[x] + wy[1] * (double)cb1[x] + wy[2] * (double)cb2[x] +
					 wy[3] * (double)cb3[x]);
			cro[x] = (float)(wy[0] * (double)cr0[x] + wy[1] * (double)cr1[x] + wy[2] * (double)cr2[x] +
					 wy[3] * (double)cr3[x]);
		}
	}

	free(cb_h);
	free(cr_h);
	free(ix_arr);
	free(wx_arr);
	*cb_out = cb_full;
	*cr_out = cr_full;
	return 1;
}

static inline uint16_t
pocs_to_u16(double v)
{
	return (uint16_t)lrint(pocs_clampd(v, 0.0, 255.0) * 257.0);
}

static inline float
pocs_to_f32(double v)
{
	return (float)(pocs_clampd(v, 0.0, 255.0) / 255.0);
}

#endif /* HAVE_LIBJPEG */

int
rtloader_jpeg_pocs_decode_buffer_ex(const uint8_t *data,
				    size_t data_len,
				    rt_jpeg_pocs_mode mode,
				    int audit,
				    rt_jpeg_pocs_result *out,
				    int *unsupported_out)
{
#ifndef HAVE_LIBJPEG
	(void)data;
	(void)data_len;
	(void)mode;
	(void)audit;
	if (out)
		memset(out, 0, sizeof(*out));
	if (unsupported_out)
		*unsupported_out = 1;
	return 0;
#else
	struct jpeg_decompress_struct cinfo;
	pocs_err_mgr jerr;
	pocs_image img;
	pocs_dct_table tbl;
	float *nxt = NULL;
	float *cb_full = NULL;
	float *cr_full = NULL;
	size_t npix = 0;
	size_t ypix = 0;
	int ok;

	if (unsupported_out)
		*unsupported_out = 0;
	if (!out || !data || data_len < 2 || (mode != RT_JPEG_POCS_16BUI && mode != RT_JPEG_POCS_32BF))
		return 0;

	memset(out, 0, sizeof(*out));
	if (data[0] != 0xff || data[1] != 0xd8)
	{
		if (unsupported_out)
			*unsupported_out = 1;
		return 0;
	}
	if (data_len > RT_MAX_ALLOC_SIZE || data_len > (size_t)ULONG_MAX)
	{
		rterror("JPEG input exceeds maximum supported size (%lu bytes)", (unsigned long)RT_MAX_ALLOC_SIZE);
		return 0;
	}

	memset(&cinfo, 0, sizeof(cinfo));
	memset(&jerr, 0, sizeof(jerr));
	memset(&img, 0, sizeof(img));
	cinfo.err = jpeg_std_error(&jerr.pub);
	jerr.pub.error_exit = pocs_error_exit;
	jerr.pub.emit_message = pocs_emit_message;

	ok = pocs_try_read_planes(data, data_len, &jerr, &cinfo, &img);
	jpeg_destroy_decompress(&cinfo);
	if (!ok)
	{
		if (img.unsupported)
		{
			if (unsupported_out)
				*unsupported_out = 1;
		}
		else if (jerr.msg[0] != '\0')
		{
			rterror("JPEG DCT-POCS decode failed: %s", jerr.msg);
		}
		pocs_image_free(&img);
		return 0;
	}

	if (!pocs_mul_size((size_t)img.img_w, (size_t)img.img_h, &npix) ||
	    !pocs_mul_size((size_t)img.planes[0].w, (size_t)img.planes[0].h, &ypix))
	{
		rterror("JPEG image dimensions exceed allocation limit");
		pocs_image_free(&img);
		return 0;
	}

	nxt = (float *)pocs_alloc_mul(ypix, sizeof(float));
	if (!nxt)
	{
		rterror("Out of memory allocating JPEG POCS scratch plane");
		pocs_image_free(&img);
		return 0;
	}

	pocs_init_dct_table(&tbl);
	for (int ci = 0; ci < img.ncomp; ci++)
	{
		int iters = (ci == 0) ? POCS_LUMA_ITERATIONS : POCS_CHROMA_ITERATIONS;
		pocs_run_plane(&tbl,
			       &img.planes[ci],
			       nxt,
			       iters,
			       audit ? &out->max_int_err : NULL,
			       audit ? &out->max_frac_err : NULL);
	}
	free(nxt);

	out->width = img.img_w;
	out->height = img.img_h;
	out->num_bands = img.ncomp;
	out->sub_x = img.sub_x;
	out->sub_y = img.sub_y;
	out->mode = mode;

	for (int ci = 0; ci < img.ncomp; ci++)
	{
		if (mode == RT_JPEG_POCS_16BUI)
			out->u16_bands[ci] = (uint16_t *)pocs_alloc_mul(npix, sizeof(uint16_t));
		else
			out->f32_bands[ci] = (float *)pocs_alloc_mul(npix, sizeof(float));
		if ((mode == RT_JPEG_POCS_16BUI && !out->u16_bands[ci]) ||
		    (mode == RT_JPEG_POCS_32BF && !out->f32_bands[ci]))
		{
			rterror("Out of memory allocating JPEG POCS output band");
			rt_jpeg_pocs_result_free(out);
			pocs_image_free(&img);
			return 0;
		}
	}

	if (img.ncomp == 1)
	{
		const int yw = img.planes[0].w;
		for (int y = 0; y < img.img_h; y++)
		{
			const float *yr = img.planes[0].plane + (size_t)y * (size_t)yw;
			size_t row_off = (size_t)y * (size_t)img.img_w;
			for (int x = 0; x < img.img_w; x++)
			{
				if (mode == RT_JPEG_POCS_16BUI)
					out->u16_bands[0][row_off + (size_t)x] = pocs_to_u16((double)yr[x]);
				else
					out->f32_bands[0][row_off + (size_t)x] = pocs_to_f32((double)yr[x]);
			}
		}
	}
	else
	{
		const int yw = img.planes[0].w;
		if (img.ncomp < 3 || !pocs_upsample_chroma(&img, &cb_full, &cr_full) ||
		    (mode == RT_JPEG_POCS_16BUI &&
		     (!out->u16_bands[0] || !out->u16_bands[1] || !out->u16_bands[2])) ||
		    (mode == RT_JPEG_POCS_32BF &&
		     (!out->f32_bands[0] || !out->f32_bands[1] || !out->f32_bands[2])))
		{
			rterror("Out of memory during JPEG chroma upsampling");
			rt_jpeg_pocs_result_free(out);
			pocs_image_free(&img);
			return 0;
		}

		for (int y = 0; y < img.img_h; y++)
		{
			const float *yr = img.planes[0].plane + (size_t)y * (size_t)yw;
			const float *cbr = cb_full + (size_t)y * (size_t)img.img_w;
			const float *crr = cr_full + (size_t)y * (size_t)img.img_w;
			size_t row_off = (size_t)y * (size_t)img.img_w;
			for (int x = 0; x < img.img_w; x++)
			{
				double yv = (double)yr[x];
				double cb = (double)cbr[x] - 128.0;
				double cr = (double)crr[x] - 128.0;
				double r = yv + 1.402 * cr;
				double g = yv - 0.34413628620102216 * cb - 0.71413628620102216 * cr;
				double b = yv + 1.772 * cb;
				size_t idx = row_off + (size_t)x;
				if (mode == RT_JPEG_POCS_16BUI)
				{
					out->u16_bands[0][idx] = pocs_to_u16(r);
					out->u16_bands[1][idx] = pocs_to_u16(g);
					out->u16_bands[2][idx] = pocs_to_u16(b);
				}
				else
				{
					out->f32_bands[0][idx] = pocs_to_f32(r);
					out->f32_bands[1][idx] = pocs_to_f32(g);
					out->f32_bands[2][idx] = pocs_to_f32(b);
				}
			}
		}
		free(cb_full);
		free(cr_full);
	}

	pocs_image_free(&img);
	return 1;
#endif
}

int
rtloader_jpeg_pocs_decode_buffer(const uint8_t *data,
				 size_t data_len,
				 rt_jpeg_pocs_mode mode,
				 rt_jpeg_pocs_result *out,
				 int *unsupported_out)
{
	return rtloader_jpeg_pocs_decode_buffer_ex(data, data_len, mode, 1, out, unsupported_out);
}

#ifdef HAVE_LIBJPEG
static GDALDatasetH
pocs_open_fallback(const char *path, rt_jpeg_pocs_mode mode, int promote_fallback)
{
	if (promote_fallback)
		return pocs_fallback_gdal_open(path, mode);
	return GDALOpenShared(path, GA_ReadOnly);
}

static GDALDatasetH
pocs_open_internal(const char *path, rt_jpeg_pocs_mode mode, int promote_fallback)
{
	VSILFILE *fp;
	vsi_l_offset file_size;
	uint8_t magic[2] = {0, 0};
	uint8_t *buf;
	rt_jpeg_pocs_result res;
	int unsupported = 0;
	int ok;
	GDALDriverH mem_drv;
	GDALDatasetH mem;
	GDALDatasetH meta;
	GDALDataType dt;

	if (!path || (mode != RT_JPEG_POCS_16BUI && mode != RT_JPEG_POCS_32BF))
		return NULL;

	fp = VSIFOpenL(path, "rb");
	if (!fp)
		return pocs_open_fallback(path, mode, promote_fallback);

	if (VSIFReadL(magic, 1, 2, fp) != 2 || magic[0] != 0xff || magic[1] != 0xd8)
	{
		VSIFCloseL(fp);
		return pocs_open_fallback(path, mode, promote_fallback);
	}

	if (VSIFSeekL(fp, 0, SEEK_END) != 0)
	{
		VSIFCloseL(fp);
		return pocs_open_fallback(path, mode, promote_fallback);
	}
	file_size = VSIFTellL(fp);
	if (file_size < 2)
	{
		VSIFCloseL(fp);
		return pocs_open_fallback(path, mode, promote_fallback);
	}
	if (file_size > RT_MAX_ALLOC_SIZE || file_size > (vsi_l_offset)ULONG_MAX)
	{
		VSIFCloseL(fp);
		rterror("JPEG input exceeds maximum supported size (%lu bytes): %s",
			(unsigned long)RT_MAX_ALLOC_SIZE,
			path);
		return NULL;
	}
	if (VSIFSeekL(fp, 0, SEEK_SET) != 0)
	{
		VSIFCloseL(fp);
		rterror("Failed seeking JPEG input: %s", path);
		return NULL;
	}

	buf = (uint8_t *)malloc((size_t)file_size);
	if (!buf)
	{
		VSIFCloseL(fp);
		rterror("Out of memory reading JPEG input: %s", path);
		return NULL;
	}
	if (VSIFReadL(buf, 1, (size_t)file_size, fp) != (size_t)file_size)
	{
		free(buf);
		VSIFCloseL(fp);
		rterror("Failed reading JPEG input: %s", path);
		return NULL;
	}
	VSIFCloseL(fp);

	memset(&res, 0, sizeof(res));
	ok = rtloader_jpeg_pocs_decode_buffer_ex(buf, (size_t)file_size, mode, 0, &res, &unsupported);
	free(buf);
	if (!ok)
	{
		rt_jpeg_pocs_result_free(&res);
		if (unsupported)
			return pocs_open_fallback(path, mode, promote_fallback);
		return NULL;
	}

	mem_drv = GDALGetDriverByName("MEM");
	if (!mem_drv)
	{
		rterror("GDAL MEM driver is unavailable");
		rt_jpeg_pocs_result_free(&res);
		return NULL;
	}

	dt = (mode == RT_JPEG_POCS_32BF) ? GDT_Float32 : GDT_UInt16;
	mem = GDALCreate(mem_drv, "", res.width, res.height, res.num_bands, dt, NULL);
	if (!mem)
	{
		rterror("Could not create GDAL MEM dataset for %s", path);
		rt_jpeg_pocs_result_free(&res);
		return NULL;
	}

	for (int b = 0; b < res.num_bands; b++)
	{
		GDALRasterBandH band = GDALGetRasterBand(mem, b + 1);
		void *src_ptr = (mode == RT_JPEG_POCS_32BF) ? (void *)res.f32_bands[b] : (void *)res.u16_bands[b];
		if (GDALRasterIO(band, GF_Write, 0, 0, res.width, res.height, src_ptr, res.width, res.height, dt, 0, 0) !=
		    CE_None)
		{
			rterror("Failed writing decoded band %d for %s", b + 1, path);
			rt_jpeg_pocs_result_free(&res);
			GDALClose(mem);
			return NULL;
		}
		if (res.num_bands == 1)
			GDALSetRasterColorInterpretation(band, GCI_GrayIndex);
		else if (b == 0)
			GDALSetRasterColorInterpretation(band, GCI_RedBand);
		else if (b == 1)
			GDALSetRasterColorInterpretation(band, GCI_GreenBand);
		else
			GDALSetRasterColorInterpretation(band, GCI_BlueBand);
	}

	rt_jpeg_pocs_result_free(&res);

	meta = GDALOpenShared(path, GA_ReadOnly);
	if (meta)
	{
		pocs_copy_metadata(meta, mem);
		GDALClose(meta);
	}

	return mem;
}
#endif /* HAVE_LIBJPEG */

GDALDatasetH
rtloader_jpeg_pocs_open(const char *path, rt_jpeg_pocs_mode mode)
{
#ifndef HAVE_LIBJPEG
	(void)mode;
	rterror("--jpeg-pocs requires raster2pgsql built with --with-libjpeg: %s", path ? path : "");
	return NULL;
#else
	return pocs_open_internal(path, mode, 1);
#endif
}

GDALDatasetH
rtloader_jpeg_pocs_open_auto(const char *path, rt_jpeg_pocs_mode mode)
{
#ifndef HAVE_LIBJPEG
	(void)mode;
	return GDALOpenShared(path, GA_ReadOnly);
#else
	return pocs_open_internal(path, mode, 0);
#endif
}
