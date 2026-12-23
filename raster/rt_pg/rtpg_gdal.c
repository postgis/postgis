/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
 * Copyright (C) 2011-2013 Regents of the University of California
 *   <bkpark@ucdavis.edu>
 * Copyright (C) 2010-2011 Jorge Arevalo <jorge.arevalo@deimos-space.com>
 * Copyright (C) 2010-2011 David Zwarg <dzwarg@azavea.com>
 * Copyright (C) 2009-2011 Pierre Racine <pierre.racine@sbf.ulaval.ca>
 * Copyright (C) 2009-2011 Mateusz Loskot <mateusz@loskot.net>
 * Copyright (C) 2008-2009 Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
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
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 *
 */

#include <postgres.h>
#include <fmgr.h>
#include <funcapi.h> /* for SRF */
#include <miscadmin.h>
#include <utils/builtins.h>      /* for text_to_cstring() */
#include <access/htup_details.h> /* for heap_form_tuple() */
#include <utils/lsyscache.h>     /* for get_typlenbyvalalign */
#include <utils/array.h>         /* for ArrayType */
#include <utils/guc.h>           /* for ArrayType */
#include <catalog/pg_type.h>     /* for INT2OID, INT4OID, FLOAT4OID, FLOAT8OID and TEXTOID */
#include <utils/memutils.h>      /* For TopMemoryContext */
#include <ctype.h>
#include <gmp.h>
#include <strings.h>
#include <math.h>

#include "../../postgis_config.h"

#include "lwgeom_pg.h"
#include "rtpostgis.h"
#include "rtpg_internal.h"
#include "stringbuffer.h"

/* Defined in rt_band.c, tracks the postgis.enable_outdb_rasters GUC */
extern bool enable_outdb_rasters;

/* convert GDAL raster to raster */
Datum RASTER_fromGDALRaster(PG_FUNCTION_ARGS);

/* convert raster to GDAL raster */
Datum RASTER_asGDALRaster(PG_FUNCTION_ARGS);
Datum RASTER_getGDALDrivers(PG_FUNCTION_ARGS);
Datum RASTER_setGDALOpenOptions(PG_FUNCTION_ARGS);

/* warp a raster using GDAL Warp API */
Datum RASTER_GDALWarp(PG_FUNCTION_ARGS);
Datum RASTER_ResampleToGrid(PG_FUNCTION_ARGS);

static void
rtpg_gdal_close_input(GDALDatasetH dataset, VSILFILE *vsi_file)
{
	if (dataset)
		GDALClose(dataset);
	if (vsi_file)
		VSIFCloseL(vsi_file);
	if (VSIUnlink("/vsimem/in.dat") != 0)
		elog(DEBUG1, "could not remove GDAL input memory file: %m");
}

Datum RASTER_isVisible(PG_FUNCTION_ARGS);

/**
 * Solve the affine inverse before rounding to a cell. Subtracting a large
 * origin or applying a rounded inverse can move a coordinate across an edge,
 * even with extended precision. All six coefficients are binary rationals.
 */
static bool
rtpg_isvisible_cells(rt_raster rast, const double *gt, const POINT4D *points, int cell[2][2])
{
	mpq_t a, b, c, d, det, dx, dy, coord, tmp;
	mpz_t index;
	const uint16_t size[] = {rt_raster_get_width(rast), rt_raster_get_height(rast)};
	bool valid, inside = true;

	for (uint32_t i = 0; i < 6; i++)
		if (!isfinite(gt[i]))
			elog(ERROR, "RASTER_isVisible: Non-finite raster transform");

	mpq_inits(a, b, c, d, det, dx, dy, coord, tmp, NULL);
	mpz_init(index);
	mpq_set_d(a, gt[1]);
	mpq_set_d(b, gt[2]);
	mpq_set_d(c, gt[4]);
	mpq_set_d(d, gt[5]);
	mpq_mul(det, a, d);
	mpq_mul(tmp, b, c);
	mpq_sub(det, det, tmp);
	valid = mpq_sgn(det) != 0;
	for (uint32_t i = 0; valid && inside && i < 2; i++)
	{
		mpq_set_d(dx, points[i].x);
		mpq_set_d(tmp, gt[0]);
		mpq_sub(dx, dx, tmp);
		mpq_set_d(dy, points[i].y);
		mpq_set_d(tmp, gt[3]);
		mpq_sub(dy, dy, tmp);
		for (uint32_t axis = 0; axis < 2; axis++)
		{
			mpq_mul(coord, axis ? a : d, axis ? dy : dx);
			mpq_mul(tmp, axis ? c : b, axis ? dx : dy);
			mpq_sub(coord, coord, tmp);
			mpq_div(coord, coord, det);
			if (mpq_sgn(coord) < 0 || mpq_cmp_ui(coord, size[axis], 1) >= 0)
			{
				inside = false;
				break;
			}
			mpz_fdiv_q(index, mpq_numref(coord), mpq_denref(coord));
			cell[i][axis] = (int)mpz_get_ui(index);
		}
	}
	mpz_clear(index);
	mpq_clears(a, b, c, d, det, dx, dy, coord, tmp, NULL);
	if (!valid)
		elog(ERROR, "RASTER_isVisible: Could not compute source raster coordinates");
	return inside;
}

/** Convert the squared length of the segment to a curvature correction
 * in the projected DEM's linear units. The spheroid radius is in metres. */
static void
rtpg_isvisible_curvature(mpq_t bulge, int32_t srid, const double *gt, int dx, int dy)
{
	double radius = 0, units = 0;
	OGRErr error = OGRERR_FAILURE;
	char *srs_text;
	OGRSpatialReferenceH srs;
	mpq_t x, y, scale;

	if (srid == SRID_UNKNOWN)
		return;
	srs_text = rtpg_getSR(srid);
	if (!srs_text)
		return;
	srs = OSRNewSpatialReference(NULL);
	if (srs && OSRSetFromUserInput(srs, srs_text) == OGRERR_NONE && OSRIsProjected(srs))
	{
		radius = OSRGetSemiMajor(srs, &error);
		units = OSRGetLinearUnits(srs, NULL);
	}
	if (srs)
		OSRDestroySpatialReference(srs);
	pfree(srs_text);
	if (error != OGRERR_NONE || !isfinite(radius) || radius <= 0 || !isfinite(units) || units <= 0)
		return;

	mpq_inits(x, y, scale, NULL);
	for (uint32_t i = 1; i <= 4; i += 3)
	{
		mpq_set_d(x, gt[i]);
		mpq_set_si(scale, dx, 1);
		mpq_mul(x, x, scale);
		mpq_set_d(y, gt[i + 1]);
		mpq_set_si(scale, dy, 1);
		mpq_mul(y, y, scale);
		mpq_add(x, x, y);
		mpq_mul(x, x, x);
		mpq_add(bulge, bulge, x);
	}
	mpq_set_d(x, units);
	mpq_set_d(y, radius);
	mpq_mul(bulge, bulge, x);
	mpq_div(bulge, bulge, y);
	/* Atmospheric refraction coefficient 0.85714 divided by two. */
	mpq_set_ui(scale, 42857, 100000);
	mpq_mul(bulge, bulge, scale);
	mpq_clears(x, y, scale, NULL);
}

typedef struct {
	mpq_t start, rise, bulge;
	mpq_t time, clearance;
	/* Reuse the working storage across all crossed patches. */
	mpq_t t, w, right, peak, tmp, span;
} rtpg_sightline;

/**
 * At a patch boundary the terrain is a weighted sum of two samples.
 * Along a segment within the patch, the bilinear surface is quadratic.
 * Use exact signs so even a one-ulp change at tangency is observable.
 */
static bool
rtpg_isvisible_patch(rtpg_sightline *line,
		     const double *z,
		     uint32_t nx,
		     uint32_t ny,
		     uint32_t ix,
		     uint32_t iy,
		     bool cross_x)
{
	const uint32_t steps = cross_x ? nx : ny;
	const uint32_t end = (cross_x ? ix : iy) + 1;
	const uint32_t offset = cross_x ? end * ny - iy * nx : end * nx - ix * ny;
	mpq_ptr t = line->t, w = line->w, right = line->right;
	mpq_ptr peak = line->peak, tmp = line->tmp, span = line->span;
	bool clear;

	mpq_set_ui(t, end, steps);
	mpq_canonicalize(t);
	mpq_set_ui(w, offset, steps);
	mpq_canonicalize(w);

	/* Clearance at t = sightline - terrain - bulge * t * (1 - t). */
	mpq_set_d(tmp, z[cross_x ? 1 : 2]);
	mpq_set_d(right, z[3]);
	mpq_sub(right, right, tmp);
	mpq_mul(right, right, w);
	mpq_add(right, right, tmp);
	mpq_sub(right, line->start, right);
	mpq_mul(tmp, line->rise, t);
	mpq_add(right, right, tmp);
	mpq_set_ui(tmp, 1, 1);
	mpq_sub(tmp, tmp, t);
	mpq_mul(tmp, tmp, t);
	mpq_mul(tmp, tmp, line->bulge);
	mpq_sub(right, right, tmp);
	clear = mpq_sgn(right) >= 0;

	if (clear)
	{
		/* For local u in [0,1], clearance equals
		 * L(1-u)^2 + R u^2 - P u(1-u). With L,R >= 0 a negative
		 * value exists precisely when P > 0 and P^2 > 4 L R. */
		mpq_set_d(peak, z[1]);
		mpq_set_d(tmp, z[2]);
		mpq_add(peak, peak, tmp);
		mpq_set_d(tmp, z[0]);
		mpq_sub(peak, peak, tmp);
		mpq_set_d(tmp, z[3]);
		mpq_sub(peak, peak, tmp);
		mpq_set_ui(tmp, nx * ny, 1);
		mpq_mul(peak, peak, tmp);
		mpq_add(peak, peak, line->bulge);
		mpq_sub(span, t, line->time);
		mpq_mul(span, span, span);
		mpq_mul(peak, peak, span);
		mpq_sub(peak, peak, line->clearance);
		mpq_sub(peak, peak, right);
		if (mpq_sgn(peak) > 0)
		{
			mpq_mul(peak, peak, peak);
			mpq_mul(tmp, line->clearance, right);
			mpq_mul_2exp(tmp, tmp, 2);
			clear = mpq_cmp(peak, tmp) <= 0;
		}
		mpq_set(line->clearance, right);
		mpq_set(line->time, t);
	}
	return clear;
}

static double
rtpg_isvisible_sample(rt_band band, int x, int y)
{
	double value;
	if (!rt_band_get_pixel(band, x, y, &value, NULL))
		elog(ERROR, "RASTER_isVisible: Could not read DEM sample");
	return value;
}

/** Follow only the intersected patches. A viewshed propagates elevations
 * from other directions and can give different results for the reverse ray. */
static bool
rtpg_isvisible_trace(rtpg_sightline *line,
		     rt_band band,
		     const double *gt,
		     int32_t srid,
		     int cell[2][2],
		     const POINT4D *points)
{
	const int dx = cell[1][0] - cell[0][0], dy = cell[1][1] - cell[0][1];
	const uint32_t nx = abs(dx), ny = abs(dy);
	const int sx = (dx > 0) - (dx < 0), sy = (dy > 0) - (dy < 0);
	uint32_t ix = 0, iy = 0;
	int x = cell[0][0], y = cell[0][1];
	double start = rtpg_isvisible_sample(band, x, y);
	double finish = rtpg_isvisible_sample(band, cell[1][0], cell[1][1]);

	if (!isfinite(start) || !isfinite(finish))
		return false;
	if (!nx && !ny)
		return true;

	rtpg_isvisible_curvature(line->bulge, srid, gt, dx, dy);
	mpq_set_d(line->clearance, points[0].z);
	mpq_set_d(line->start, start);
	mpq_add(line->start, line->start, line->clearance);
	mpq_set_d(line->rise, finish);
	mpq_set_d(line->tmp, points[1].z);
	mpq_add(line->rise, line->rise, line->tmp);
	mpq_sub(line->rise, line->rise, line->start);

	while (ix < nx || iy < ny)
	{
		/* Compare (ix + 1) / nx and (iy + 1) / ny without rounding.
		 * Each factor fits in 16 bits. At corners advance both axes. */
		const uint32_t tx = (ix + 1) * ny, ty = (iy + 1) * nx;
		double z[4];

		CHECK_FOR_INTERRUPTS();
		z[0] = rtpg_isvisible_sample(band, x, y);
		z[1] = sx ? rtpg_isvisible_sample(band, x + sx, y) : z[0];
		z[2] = sy ? rtpg_isvisible_sample(band, x, y + sy) : z[0];
		z[3] = sx && sy ? rtpg_isvisible_sample(band, x + sx, y + sy) : sx ? z[1] : z[2];
		for (uint32_t i = 0; i < 4; i++)
			if (!isfinite(z[i]))
				return false;
		if (!rtpg_isvisible_patch(line, z, nx, ny, ix, iy, tx <= ty))
			return false;

		if (tx <= ty)
		{
			ix++;
			x += sx;
		}
		if (ty <= tx)
		{
			iy++;
			y += sy;
		}
	}
	return true;
}

/* A context callback also releases GMP storage on error or cancellation
 * without a longjmp into the module on mixed MinGW/MSVC builds. */
static void
rtpg_isvisible_cleanup(void *arg)
{
	rtpg_sightline *line = arg;

	if (line)
	{
		mpq_clears(line->start, line->rise, line->bulge, line->time, line->clearance, NULL);
		mpq_clears(line->t, line->w, line->right, line->peak, line->tmp, line->span, NULL);
		pfree(line);
	}
}

static bool
rtpg_isvisible_run(rt_raster rast, const POINT4D *points, bool curvature)
{
	double gt[6];
	int cell[2][2];
	rt_band band;
	rtpg_sightline *line;
	MemoryContextCallback *cb;
	bool visible;

	if (rt_raster_is_empty(rast))
		return false;
	if (!rt_raster_get_num_bands(rast))
		elog(ERROR, "RASTER_isVisible: Raster has no bands");

	/* Reject outside points before accessing an out-of-database band. */
	rt_raster_get_geotransform_matrix(rast, gt);
	if (!rtpg_isvisible_cells(rast, gt, points, cell) || points[0].z < 0 || points[1].z < 0)
		return false;
	band = rt_raster_get_band(rast, 0);
	if (rt_band_is_offline(band) && !rt_band_get_data(band))
		elog(ERROR, "RASTER_isVisible: Could not read offline raster band");

	cb = palloc(sizeof(*cb));
	line = palloc(sizeof(*line));
	mpq_inits(line->start, line->rise, line->bulge, line->time, line->clearance, NULL);
	mpq_inits(line->t, line->w, line->right, line->peak, line->tmp, line->span, NULL);
	cb->arg = line;
	cb->func = rtpg_isvisible_cleanup;
	MemoryContextRegisterResetCallback(CurrentMemoryContext, cb);
	visible =
	    rtpg_isvisible_trace(line, band, gt, curvature ? rt_raster_get_srid(rast) : SRID_UNKNOWN, cell, points);
	rtpg_isvisible_cleanup(line);
	cb->arg = NULL;
	return visible;
}

/* ----------------------------------------------------------------
 * Returns raster from GDAL raster
 * ---------------------------------------------------------------- */
typedef struct rtpg_gdal_input {
	MemoryContextCallback cb;
	VSILFILE *vsi_file;
	GDALDatasetH dataset;
	rt_raster raster;
	const char *error;
} rtpg_gdal_input;

/*
 * Release the GDAL handles when the calling memory context goes away, which
 * also covers an ERROR raised by rterror() while loading. Winnie builds
 * PostGIS with MinGW against MSVC-built PostgreSQL, where a longjmp into a
 * PG_TRY of the module crashes the backend with STATUS_BAD_STACK, so the
 * cleanup cannot be a PG_CATCH.
 */
static void
rtpg_gdal_input_cleanup(void *arg)
{
	rtpg_gdal_input *input = (rtpg_gdal_input *)arg;

	if (input->dataset || input->vsi_file)
		rtpg_gdal_close_input(input->dataset, input->vsi_file);
	input->dataset = NULL;
	input->vsi_file = NULL;
}

static void
load_raster_from_gdal(uint8_t *data, int data_len, rtpg_gdal_input *input)
{
	/* create memory "file" */
	input->vsi_file = VSIFileFromMemBuffer("/vsimem/in.dat", data, data_len, FALSE);
	if (!input->vsi_file)
	{
		input->error = "RASTER_fromGDALRaster: Could not load bytea into memory file for use by GDAL";
		return;
	}

	/*
	 * Do not let a GDAL descriptor read its named sources while out-db access
	 * is disabled. The post-open file list below is a second check, not a gate
	 * on GDAL's open-time file access.
	 */
	if (enable_outdb_rasters)
		input->dataset = rt_util_gdal_open("/vsimem/in.dat", GA_ReadOnly, 1);
	else
		input->dataset = rt_util_gdal_open_standalone("/vsimem/in.dat", GA_ReadOnly, 1);
	if (!input->dataset)
	{
		input->error =
		    "RASTER_fromGDALRaster: Could not open bytea with GDAL. The format may be unsupported or disallowed by postgis.gdal_enabled_drivers or postgis.enable_outdb_rasters";
		return;
	}

#if POSTGIS_DEBUG_LEVEL > 3
	{
		GDALDriverH hdrv = GDALGetDatasetDriver(input->dataset);

		POSTGIS_RT_DEBUGF(4,
				  "Input GDAL Raster info: %s, (%d x %d)",
				  GDALGetDriverShortName(hdrv),
				  GDALGetRasterXSize(input->dataset),
				  GDALGetRasterYSize(input->dataset));
	}
#endif

	/*
	 * The bytea has to describe itself.  Formats such as VRT can name other
	 * files in their header, and GDAL happily opens them, which would turn
	 * this into a read of any file the server can reach.  Out-db rasters are
	 * the feature for referencing files, so require them to be enabled.
	 */
	if (!enable_outdb_rasters)
	{
		char **files = GDALGetFileList(input->dataset);
		int i;
		int nfiles = CSLCount(files);

		for (i = 0; i < nfiles; i++)
		{
			if (strcmp(files[i], "/vsimem/in.dat") == 0)
				continue;

			CSLDestroy(files);
			input->error = "RASTER_fromGDALRaster: Input references an external file. "
				       "Enable out-db rasters to permit that";
			return;
		}
		CSLDestroy(files);
	}

	/* convert GDAL dataset to raster */
	input->raster = rt_raster_from_gdal_dataset(input->dataset);
}

PG_FUNCTION_INFO_V1(RASTER_fromGDALRaster);
Datum
RASTER_fromGDALRaster(PG_FUNCTION_ARGS)
{
	bytea *bytea_data;
	uint8_t *data;
	rtpg_gdal_input *input;
	int32_t srid;

	rt_pgraster *pgraster = NULL;
	rt_raster raster;

	/* NULL if NULL */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	/* get data */
	bytea_data = (bytea *)PG_GETARG_BYTEA_P(0);
	data = (uint8_t *)VARDATA(bytea_data);
	input = palloc0(sizeof(rtpg_gdal_input));

	/* register all GDAL drivers */
	rt_util_gdal_register_all(0);

	input->cb.func = rtpg_gdal_input_cleanup;
	input->cb.arg = input;
	MemoryContextRegisterResetCallback(CurrentMemoryContext, &input->cb);

	load_raster_from_gdal(data, VARSIZE_ANY_EXHDR(bytea_data), input);
	rtpg_gdal_input_cleanup(input);
	if (input->error)
		elog(ERROR, "%s", input->error);
	raster = input->raster;

	/* NULL srid means try to determine SRID from bytea */
	srid = PG_ARGISNULL(1) ? -1 : clamp_srid(PG_GETARG_INT32(1));

	PG_FREE_IF_COPY(bytea_data, 0);

	if (raster == NULL)
	{
		elog(ERROR, "RASTER_fromGDALRaster: Could not convert GDAL raster to raster");
		PG_RETURN_NULL();
	}

	/* apply SRID if set */
	if (srid != -1)
		rt_raster_set_srid(raster, srid);

	pgraster = rt_raster_serialize(raster);
	rt_raster_destroy(raster);
	if (!pgraster)
		PG_RETURN_NULL();

	SET_VARSIZE(pgraster, pgraster->size);
	PG_RETURN_POINTER(pgraster);
}

/**
 * Returns formatted GDAL raster as bytea object of raster
 */
PG_FUNCTION_INFO_V1(RASTER_asGDALRaster);
Datum
RASTER_asGDALRaster(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_raster raster;

	text *formattext = NULL;
	char *format = NULL;
	char **options = NULL;
	text *optiontext = NULL;
	char *option = NULL;
	int32_t srid = SRID_UNKNOWN;
	char *srs = NULL;

	ArrayType *array;
	Oid etype;
	Datum *e;
	bool *nulls;
	int16 typlen;
	bool typbyval;
	char typalign;
	int n = 0;
	int i = 0;
	int j = 0;

	uint8_t *gdal = NULL;
	uint64_t gdal_size = 0;
	bytea *result = NULL;
	uint64_t result_size = 0;

	POSTGIS_RT_DEBUG(3, "RASTER_asGDALRaster: Starting");

	/* pgraster is null, return null */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_asGDALRaster: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	/* format is required */
	if (PG_ARGISNULL(1))
	{
		elog(NOTICE, "Format must be provided");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}
	else
	{
		formattext = PG_GETARG_TEXT_P(1);
		format = text_to_cstring(formattext);
	}

	POSTGIS_RT_DEBUGF(3, "RASTER_asGDALRaster: Arg 1 (format) is %s", format);

	/* process options */
	if (!PG_ARGISNULL(2))
	{
		POSTGIS_RT_DEBUG(3, "RASTER_asGDALRaster: Processing Arg 2 (options)");
		array = PG_GETARG_ARRAYTYPE_P(2);
		etype = ARR_ELEMTYPE(array);
		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

		switch (etype)
		{
		case TEXTOID:
			break;
		default:
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_asGDALRaster: Invalid data type for options");
			PG_RETURN_NULL();
			break;
		}

		deconstruct_array(array, etype, typlen, typbyval, typalign, &e, &nulls, &n);

		if (n)
		{
			options = (char **)palloc(sizeof(char *) * (n + 1));
			if (options == NULL)
			{
				rt_raster_destroy(raster);
				PG_FREE_IF_COPY(pgraster, 0);
				elog(ERROR, "RASTER_asGDALRaster: Could not allocate memory for options");
				PG_RETURN_NULL();
			}

			/* clean each option */
			for (i = 0, j = 0; i < n; i++)
			{
				if (nulls[i])
					continue;

				option = NULL;
				switch (etype)
				{
				case TEXTOID:
					optiontext = (text *)DatumGetPointer(e[i]);
					if (NULL == optiontext)
						break;
					option = text_to_cstring(optiontext);

					/* trim string */
					option = rtpg_trim(option);
					POSTGIS_RT_DEBUGF(3, "RASTER_asGDALRaster: option is '%s'", option);
					break;
				}

				if (option && strlen(option))
				{
					options[j] = (char *)palloc(sizeof(char) * (strlen(option) + 1));
					strcpy(options[j], option);
					j++;
				}
			}

			if (j > 0)
			{
				/* trim allocation */
				options = repalloc(options, (j + 1) * sizeof(char *));

				/* add NULL to end */
				options[j] = NULL;
			}
			else
			{
				pfree(options);
				options = NULL;
			}
		}
	}

	/* process srid */
	/* NULL srid means use raster's srid */
	if (PG_ARGISNULL(3))
		srid = rt_raster_get_srid(raster);
	else
		srid = PG_GETARG_INT32(3);

	/* get srs from srid */
	if (clamp_srid(srid) != SRID_UNKNOWN)
	{
		srs = rtpg_getSR(srid);
		if (NULL == srs)
		{
			if (NULL != options)
			{
				for (i = j - 1; i >= 0; i--)
					pfree(options[i]);
				pfree(options);
			}
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_asGDALRaster: Could not find srtext for SRID (%d)", srid);
			PG_RETURN_NULL();
		}
		POSTGIS_RT_DEBUGF(3, "RASTER_asGDALRaster: Arg 3 (srs) is %s", srs);
	}
	else
		srs = NULL;

	POSTGIS_RT_DEBUG(3, "RASTER_asGDALRaster: Generating GDAL raster");
	gdal = rt_raster_to_gdal(raster, srs, format, options, &gdal_size);

	/* free memory */
	if (NULL != options)
	{
		for (i = j - 1; i >= 0; i--)
			pfree(options[i]);
		pfree(options);
	}
	if (NULL != srs)
		pfree(srs);
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);

	if (!gdal)
	{
		elog(ERROR, "RASTER_asGDALRaster: Could not allocate and generate GDAL raster");
		PG_RETURN_NULL();
	}
	POSTGIS_RT_DEBUGF(3, "RASTER_asGDALRaster: GDAL raster generated with %d bytes", (int)gdal_size);

	/* result is a varlena */
	result_size = gdal_size + VARHDRSZ;
	result = (bytea *)palloc(result_size);
	if (NULL == result)
	{
		elog(ERROR, "RASTER_asGDALRaster: Insufficient virtual memory for GDAL raster");
		PG_RETURN_NULL();
	}
	SET_VARSIZE(result, result_size);
	memcpy(VARDATA(result), gdal, VARSIZE_ANY_EXHDR(result));

	/* free gdal mem buffer */
	CPLFree(gdal);

	POSTGIS_RT_DEBUG(3, "RASTER_asGDALRaster: Returning pointer to GDAL raster");
	PG_RETURN_POINTER(result);
}

/* The GeoTIFF NoData tag is shared by every band in a page. */
static void
rtpg_check_tiff_page_nodata(rt_raster rast)
{
	double first = 0;
	bool has_first = false;

	for (uint16_t i = 0; i < rt_raster_get_num_bands(rast); i++)
	{
		rt_band band = rt_raster_get_band(rast, i);
		double nodata = 0;
		bool has_nodata = rt_band_get_hasnodata_flag(band);
		if (has_nodata && !rt_band_get_nodata(band, &nodata))
			elog(ERROR, "Could not read NoData for GeoTIFF band %u", (unsigned)i + 1);
		if (i == 0)
		{
			first = nodata;
			has_first = has_nodata;
		}
		else if (has_nodata != has_first ||
			 (has_nodata && !(nodata == first || (isnan(nodata) && isnan(first)))))
			elog(ERROR,
			     "ST_AsTIFFPages requires the same NoData value or no NoData for all bands in each page");
	}
}

typedef struct rtpg_tiff_pages {
	MemoryContextCallback cb;
	GDALDriverH driver;
	GDALDatasetH source;
	GDALDriverH mem_driver;
	int destroy_mem_driver;
	char **row_opts;
	bool has_pages;
	char path[96];
} rtpg_tiff_pages;

static void
rtpg_tiff_close_source(rtpg_tiff_pages *pages)
{
	if (pages->source)
	{
		GDALDatasetH source = pages->source;
		pages->source = NULL;
		GDALClose(source);
	}
	if (pages->destroy_mem_driver && pages->mem_driver)
		GDALDestroyDriver(pages->mem_driver);
	pages->mem_driver = NULL;
	pages->destroy_mem_driver = 0;
}

static void
rtpg_tiff_pages_cleanup(void *arg)
{
	rtpg_tiff_pages *pages = (rtpg_tiff_pages *)arg;

	/* Cleanup must not raise a second PostgreSQL error through GDAL's handler. */
	if (pages->source || pages->destroy_mem_driver)
	{
		CPLPushErrorHandler(CPLQuietErrorHandler);
		rtpg_tiff_close_source(pages);
		CPLPopErrorHandler();
	}
	if (pages->row_opts)
	{
		CSLDestroy(pages->row_opts);
		pages->row_opts = NULL;
	}
	if (pages->path[0])
	{
		if (VSIUnlink(pages->path) != 0)
			elog(DEBUG1, "could not remove GDAL TIFF pages memory file %s", pages->path);
		pages->path[0] = '\0';
	}
}

static void
rtpg_tiff_build_options(rtpg_tiff_pages *pages, ArrayType *array, bool append)
{
	if (pages->row_opts)
	{
		CSLDestroy(pages->row_opts);
		pages->row_opts = NULL;
	}

	if (array)
	{
		Oid etype = ARR_ELEMTYPE(array);
		int16 typlen;
		bool typbyval;
		char typalign;
		Datum *elems = NULL;
		bool *nulls = NULL;
		int n = 0;

		if (etype != TEXTOID)
			elog(ERROR, "ST_AsTIFFPages options must be a text[] array");

		get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);
		deconstruct_array(array, etype, typlen, typbyval, typalign, &elems, &nulls, &n);
		for (int i = 0; i < n; i++)
		{
			text *t;
			char *raw;
			char *trimmed;

			if (nulls[i])
				continue;
			t = (text *)DatumGetPointer(elems[i]);
			if (!t)
				continue;
			raw = text_to_cstring(t);
			trimmed = rtpg_trim(raw);
			if (strlen(trimmed) > 0)
				pages->row_opts = CSLAddString(pages->row_opts, trimmed);
			if (trimmed != raw)
				pfree(trimmed);
			pfree(raw);
		}
	}

	/* Keep caller creation options while enforcing subdataset append after page 1. */
	if (append)
		pages->row_opts = CSLSetNameValue(pages->row_opts, "APPEND_SUBDATASET", "YES");
	else if (pages->row_opts)
		pages->row_opts = CSLSetNameValue(pages->row_opts, "APPEND_SUBDATASET", NULL);
}

static void
rtpg_append_tiff_page(rtpg_tiff_pages *pages, Datum value, ArrayType *opt_array)
{
	rt_pgraster *serialized = (rt_pgraster *)PG_DETOAST_DATUM(value);
	rt_raster rast = rt_raster_deserialize(serialized, FALSE);
	int32_t srid;
	char *srs = NULL;
	GDALDatasetH output = NULL;
	CPLErr status = CE_None;

	if (!rast)
		elog(ERROR, "Could not deserialize raster for ST_AsTIFFPages");
	rtpg_check_tiff_page_nodata(rast);
	srid = rt_raster_get_srid(rast);
	if (clamp_srid(srid) != SRID_UNKNOWN)
	{
		srs = rtpg_getSR(srid);
		if (!srs)
			elog(ERROR, "Could not find srtext for SRID (%d)", srid);
	}

	/* An offline read can raise ERROR before the MEM dataset is returned. */
	for (uint16_t i = 0; i < rt_raster_get_num_bands(rast); i++)
	{
		rt_band band = rt_raster_get_band(rast, i);
		if (rt_band_is_offline(band) && !rt_band_get_data(band))
			elog(ERROR, "Could not read offline data for GeoTIFF band %u", (unsigned)i + 1);
	}

	rtpg_tiff_build_options(pages, opt_array, pages->has_pages);
	pages->source = rt_raster_to_gdal_mem(rast, srs, NULL, NULL, 0, &pages->mem_driver, &pages->destroy_mem_driver);
	if (pages->source)
	{
		output = GDALCreateCopy(pages->driver, pages->path, pages->source, TRUE, pages->row_opts, NULL, NULL);
		if (output)
		{
			CPLErrorReset();
			GDALClose(output);
			status = CPLGetLastErrorType();
		}
	}
	rtpg_tiff_close_source(pages);
	if (pages->row_opts)
	{
		CSLDestroy(pages->row_opts);
		pages->row_opts = NULL;
	}
	if (srs)
		pfree(srs);
	rt_raster_destroy_with_bands(rast);
	if ((Pointer)serialized != DatumGetPointer(value))
		pfree(serialized);
	if (!output || status >= CE_Failure)
		elog(ERROR, "Could not write GeoTIFF page");

	pages->has_pages = true;
}

static Datum
rtpg_tiff_pages_transfn(PG_FUNCTION_ARGS, bool with_options)
{
	MemoryContext aggcontext;
	rtpg_tiff_pages *pages;
	ArrayType *opt_array = NULL;

	if (!AggCheckCallContext(fcinfo, &aggcontext))
		elog(ERROR, "ST_AsTIFFPages transition called outside aggregate");

	CHECK_FOR_INTERRUPTS();

	pages = PG_ARGISNULL(0) ? NULL : (rtpg_tiff_pages *)PG_GETARG_POINTER(0);
	if (PG_ARGISNULL(1))
	{
		if (!pages)
			PG_RETURN_NULL();
		PG_RETURN_POINTER(pages);
	}

	if (with_options && !PG_ARGISNULL(2))
		opt_array = PG_GETARG_ARRAYTYPE_P(2);

	if (!pages)
	{
		GDALDriverH driver;

		if (atoi(rt_util_gdal_version("VERSION_NUM")) < 3000000)
			elog(ERROR, "ST_AsTIFFPages requires GDAL 3.0 or later");
		rt_util_gdal_register_all(0);
		driver = GDALGetDriverByName("GTiff");
		if (!driver)
			elog(ERROR, "Could not load the GTiff GDAL driver");

		pages = MemoryContextAllocZero(aggcontext, sizeof(*pages));
		pages->driver = driver;
		/* Like GDAL input cleanup, avoid a module PG_TRY on the Winnie build. */
		pages->cb.func = rtpg_tiff_pages_cleanup;
		pages->cb.arg = pages;
		MemoryContextRegisterResetCallback(aggcontext, &pages->cb);
		/* The state address is unique among live aggregate calls in this backend. */
		snprintf(pages->path, sizeof(pages->path), "/vsimem/postgis-tiff-pages-%p.tif", (void *)pages);
	}

	rtpg_append_tiff_page(pages, PG_GETARG_DATUM(1), opt_array);

	if (opt_array)
		PG_FREE_IF_COPY(opt_array, 2);

	PG_RETURN_POINTER(pages);
}

PG_FUNCTION_INFO_V1(RASTER_asTIFFPages_transfn);
Datum
RASTER_asTIFFPages_transfn(PG_FUNCTION_ARGS)
{ return rtpg_tiff_pages_transfn(fcinfo, false); }

PG_FUNCTION_INFO_V1(RASTER_asTIFFPages_opts_transfn);
Datum
RASTER_asTIFFPages_opts_transfn(PG_FUNCTION_ARGS)
{ return rtpg_tiff_pages_transfn(fcinfo, true); }

PG_FUNCTION_INFO_V1(RASTER_asTIFFPages_finalfn);
Datum
RASTER_asTIFFPages_finalfn(PG_FUNCTION_ARGS)
{
	rtpg_tiff_pages *pages;
	vsi_l_offset size;
	const GByte *data;
	bytea *result;

	if (!AggCheckCallContext(fcinfo, NULL))
		elog(ERROR, "ST_AsTIFFPages final function called outside aggregate");

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	pages = (rtpg_tiff_pages *)PG_GETARG_POINTER(0);
	if (!pages || !pages->has_pages)
		PG_RETURN_NULL();

	/* Do not unlink here so window frames can evaluate finalfn per row; aggcontext owns cleanup. */
	data = VSIGetMemFileBuffer(pages->path, &size, FALSE);
	if (!data || size == 0 || size > MaxAllocSize - VARHDRSZ)
		elog(ERROR, "Could not return the GeoTIFF as bytea");

	result = palloc(size + VARHDRSZ);
	SET_VARSIZE(result, size + VARHDRSZ);
	memcpy(VARDATA(result), data, size);
	PG_RETURN_BYTEA_P(result);
}

#define VALUES_LENGTH 6

/**
 * Returns available GDAL drivers
 */
PG_FUNCTION_INFO_V1(RASTER_getGDALDrivers);
Datum
RASTER_getGDALDrivers(PG_FUNCTION_ARGS)
{
	FuncCallContext *funcctx;
	TupleDesc tupdesc;

	uint32_t drv_count;
	rt_gdaldriver drv_set;
	rt_gdaldriver drv_set2;
	int call_cntr;
	int max_calls;

	/* first call of function */
	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext oldcontext;

		/* create a function context for cross-call persistence */
		funcctx = SRF_FIRSTCALL_INIT();

		/* switch to memory context appropriate for multiple function calls */
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);

		drv_set = rt_raster_gdal_drivers(&drv_count, 0);
		if (NULL == drv_set || !drv_count)
		{
			elog(NOTICE, "No GDAL drivers found");
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		POSTGIS_RT_DEBUGF(3, "%d drivers returned", (int)drv_count);

		/* Store needed information */
		funcctx->user_fctx = drv_set;

		/* total number of tuples to be returned */
		funcctx->max_calls = drv_count;

		/* Build a tuple descriptor for our result type */
		if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE)
		{
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("function returning record called in context "
					"that cannot accept type record")));
		}

		BlessTupleDesc(tupdesc);
		funcctx->tuple_desc = tupdesc;
		MemoryContextSwitchTo(oldcontext);
	}

	/* stuff done on every call of the function */
	funcctx = SRF_PERCALL_SETUP();

	call_cntr = funcctx->call_cntr;
	max_calls = funcctx->max_calls;
	tupdesc = funcctx->tuple_desc;
	drv_set2 = funcctx->user_fctx;

	/* do when there is more left to send */
	if (call_cntr < max_calls)
	{
		Datum values[VALUES_LENGTH];
		bool nulls[VALUES_LENGTH];
		HeapTuple tuple;
		Datum result;

		POSTGIS_RT_DEBUGF(3, "Result %d", call_cntr);

		memset(nulls, FALSE, sizeof(bool) * VALUES_LENGTH);

		values[0] = Int32GetDatum(drv_set2[call_cntr].idx);
		values[1] = CStringGetTextDatum(drv_set2[call_cntr].short_name);
		values[2] = CStringGetTextDatum(drv_set2[call_cntr].long_name);
		values[3] = BoolGetDatum(drv_set2[call_cntr].can_read);
		values[4] = BoolGetDatum(drv_set2[call_cntr].can_write);
		values[5] = CStringGetTextDatum(drv_set2[call_cntr].create_options);

		POSTGIS_RT_DEBUGF(4, "Result %d, Index %d", call_cntr, drv_set2[call_cntr].idx);
		POSTGIS_RT_DEBUGF(4, "Result %d, Short Name %s", call_cntr, drv_set2[call_cntr].short_name);
		POSTGIS_RT_DEBUGF(4, "Result %d, Full Name %s", call_cntr, drv_set2[call_cntr].long_name);
		POSTGIS_RT_DEBUGF(4, "Result %d, Can Read %u", call_cntr, drv_set2[call_cntr].can_read);
		POSTGIS_RT_DEBUGF(4, "Result %d, Can Write %u", call_cntr, drv_set2[call_cntr].can_write);
		POSTGIS_RT_DEBUGF(5, "Result %d, Create Options %s", call_cntr, drv_set2[call_cntr].create_options);

		/* build a tuple */
		tuple = heap_form_tuple(tupdesc, values, nulls);

		/* make the tuple into a datum */
		result = HeapTupleGetDatum(tuple);

		/* clean up */
		pfree(drv_set2[call_cntr].short_name);
		pfree(drv_set2[call_cntr].long_name);
		pfree(drv_set2[call_cntr].create_options);

		SRF_RETURN_NEXT(funcctx, result);
	}
	/* do when there is no more left */
	else
	{
		pfree(drv_set2);
		SRF_RETURN_DONE(funcctx);
	}
}

/************************************************************************
 * ST_Contour(
 *   rast raster,
 *   bandnumber integer DEFAULT 1,
 *   level_interval float8 DEFAULT 100.0,
 *   level_base float8 DEFAULT 0.0,
 *   fixed_levels float8[] DEFAULT ARRAY[]::float8[],
 *   polygonize boolean DEFAULT false
 * )
 * RETURNS table(geom geometry, value float8, id integer)
 ************************************************************************/

PG_FUNCTION_INFO_V1(RASTER_Contour);
Datum
RASTER_Contour(PG_FUNCTION_ARGS)
{
	/* For return values */
	typedef struct gdal_contour_result_t {
		size_t ncontours;
		struct rt_contour_t *contours;
	} gdal_contour_result_t;

	FuncCallContext *funcctx;

	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext oldcontext;
		TupleDesc tupdesc;
		gdal_contour_result_t *result;
		rt_pgraster *pgraster = NULL;

		/* For reading the raster */
		int src_srid = SRID_UNKNOWN;
		char *src_srs = NULL;
		rt_raster raster = NULL;
		int num_bands;
		int band, rv;

		/* For reading the levels[] */
		ArrayType *array;
		size_t array_size = 0;

		/* For the level parameters */
		double level_base = 0.0;
		double level_interval = 100.0;
		double *fixed_levels = NULL;
		size_t fixed_levels_count = 0;

		/* for the polygonize flag */
		bool polygonize = false;

		/* create a function context for cross-call persistence */
		funcctx = SRF_FIRSTCALL_INIT();

		/* switch to memory context appropriate for multiple function calls */
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);

		/* To carry the output from rt_raster_gdal_contour */
		result = palloc0(sizeof(gdal_contour_result_t));

		/* Build a tuple descriptor for our return result */
		if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE)
		{
			MemoryContextSwitchTo(oldcontext);
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("function returning record called in context "
					"that cannot accept type record")));
		}
		BlessTupleDesc(tupdesc);
		funcctx->tuple_desc = tupdesc;

		/* Read the raster */
		pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
		raster = rt_raster_deserialize(pgraster, FALSE);
		num_bands = rt_raster_get_num_bands(raster);
		src_srid = clamp_srid(rt_raster_get_srid(raster));
		src_srs = rtpg_getSR(src_srid);

		/* Read the band number */
		band = PG_GETARG_INT32(1);
		if (band < 1 || band > num_bands)
		{
			elog(ERROR, "%s: band number must be between 1 and %u inclusive", __func__, num_bands);
		}

		/* Read the level_interval */
		level_interval = PG_GETARG_FLOAT8(2);

		/* Read the level_base */
		level_base = PG_GETARG_FLOAT8(3);

		if (level_interval <= 0.0)
		{
			elog(ERROR, "%s: level interval must be greater than zero", __func__);
		}

		/* Read the polygonize flag */
		polygonize = PG_GETARG_BOOL(5);

		/* Read the levels array */
		array = PG_GETARG_ARRAYTYPE_P(4);
		array_size = ArrayGetNItems(ARR_NDIM(array), ARR_DIMS(array));
		if (array_size > 0)
		{
			Datum value;
			bool isnull;
			ArrayIterator iterator = array_create_iterator(array, 0, NULL);
			fixed_levels = palloc0(array_size * sizeof(double));
			while (array_iterate(iterator, &value, &isnull))
			{
				/* Skip nulls */
				if (isnull)
					continue;

				/* Can out if for some reason we are about to blow memory */
				if (fixed_levels_count >= array_size)
					break;

				fixed_levels[fixed_levels_count++] = DatumGetFloat8(value);
			}
		}

		/* Run the contouring routine */
		rv = rt_raster_gdal_contour(
		    /* input parameters */
		    raster,
		    band,
		    src_srid,
		    src_srs,
		    level_interval,
		    level_base,
		    fixed_levels_count,
		    fixed_levels,
		    polygonize,
		    /* output parameters */
		    &(result->ncontours),
		    &(result->contours));

		/* No-op on bad return */
		if (rv == FALSE)
		{
			PG_RETURN_NULL();
		}

		funcctx->user_fctx = result;
		funcctx->max_calls = result->ncontours;
		MemoryContextSwitchTo(oldcontext);
	}

	/* stuff done on every call of the function */
	funcctx = SRF_PERCALL_SETUP();

	/* do when there is more left to send */
	if (funcctx->call_cntr < funcctx->max_calls)
	{

		HeapTuple tuple;
		Datum srf_result;
		Datum values[3] = {0, 0, 0};
		bool nulls[3] = {0, 0, 0};

		gdal_contour_result_t *result = funcctx->user_fctx;
		struct rt_contour_t c = result->contours[funcctx->call_cntr];

		if (c.geom)
		{
			values[0] = PointerGetDatum(c.geom);
			values[1] = Int32GetDatum(c.id);
			values[2] = Float8GetDatum(c.elevation);
		}
		else
		{
			nulls[0] = true;
			nulls[1] = true;
			nulls[2] = true;
		}

		/* return a tuple */
		tuple = heap_form_tuple(funcctx->tuple_desc, values, nulls);
		srf_result = HeapTupleGetDatum(tuple);
		SRF_RETURN_NEXT(funcctx, srf_result);
	}
	else
	{
		SRF_RETURN_DONE(funcctx);
	}
}

PG_FUNCTION_INFO_V1(RASTER_isVisible);
Datum
RASTER_isVisible(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	rt_raster rast = rt_raster_deserialize(pgraster, FALSE);
	POINT4D points[2];
	bool visible;

	if (!rast)
		elog(ERROR, "%s: Could not deserialize raster", __func__);
	for (uint32_t i = 0; i < 2; i++)
	{
		GSERIALIZED *gser = PG_GETARG_GSERIALIZED_P(i + 1);
		POINT4D *pt = &points[i];

		if (gserialized_get_type(gser) != POINTTYPE || gserialized_peek_first_point(gser, pt) == LW_FAILURE)
			elog(ERROR, "%s: point %c must be a non-empty point geometry", __func__, 'A' + (int)i);
		if (gserialized_get_srid(gser) != clamp_srid(rt_raster_get_srid(rast)))
			elog(ERROR, "%s: Raster and point geometries do not have the same SRID", __func__);
		if (!gserialized_has_z(gser))
			pt->z = 0;
		if (!isfinite(pt->x) || !isfinite(pt->y) || !isfinite(pt->z))
			elog(ERROR, "%s: point coordinates must be finite", __func__);
		PG_FREE_IF_COPY(gser, i + 1);
	}
	visible = rtpg_isvisible_run(rast, points, PG_GETARG_BOOL(3));
	for (uint16_t i = 0; i < rt_raster_get_num_bands(rast); i++)
		rt_band_destroy(rt_raster_get_band(rast, i));
	rt_raster_destroy(rast);
	PG_FREE_IF_COPY(pgraster, 0);
	PG_RETURN_BOOL(visible);
}

static int
rtpg_util_gdal_progress_func(double dfComplete, const char *pszMessage, void *pProgressArg)
{
	(void)dfComplete;
	(void)pszMessage;

	/* return 0 to cancel processing, 1 to continue */
	return !(QueryCancelPending || ProcDiePending);
}

/************************************************************************
 *  RASTER_InterpolateRaster
 *
 * CREATE OR REPLACE FUNCTION ST_InterpolateRaster(
 *   geom geometry,
 *   rast raster,
 *   options text,
 *   bandnumber integer DEFAULT 1
 * 	) RETURNS raster
 *
 * https://gdal.org/api/gdal_alg.html?highlight=contour#_CPPv414GDALGridCreate17GDALGridAlgorithmPKv7GUInt32PKdPKdPKddddd7GUInt327GUInt3212GDALDataTypePv16GDALProgressFuncPv
 ************************************************************************/

PG_FUNCTION_INFO_V1(RASTER_InterpolateRaster);
Datum
RASTER_InterpolateRaster(PG_FUNCTION_ARGS)
{
	rt_pgraster *in_pgrast = NULL;
	rt_pgraster *out_pgrast = NULL;
	rt_raster in_rast = NULL;
	rt_raster out_rast = NULL;
	uint32_t out_rast_bands[1] = {0};
	rt_band in_band = NULL;
	rt_band out_band = NULL;
	int band_number;
	uint16_t in_band_width, in_band_height;
	uint32_t npoints;
	rt_pixtype in_band_pixtype;
	GDALDataType in_band_gdaltype;
	size_t in_band_gdaltype_size;

	rt_envelope env;

	GDALGridAlgorithm algorithm;
	text *options_txt = NULL;
	void *options_struct = NULL;
	CPLErr err;
	uint8_t *out_data;

	/* Input points */
	LWPOINTITERATOR *iterator;
	POINT4D pt;
	size_t coord_count = 0;
	LWGEOM *lwgeom;
	double *xcoords, *ycoords, *zcoords;

	GSERIALIZED *gser = (GSERIALIZED *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

	/* Z value is required to drive the grid heights */
	if (!gserialized_has_z(gser))
		elog(ERROR, "%s: input geometry does not have Z values", __func__);

	/* Cannot process empties */
	if (gserialized_is_empty(gser))
		PG_RETURN_NULL();

	in_pgrast = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(2));
	in_rast = rt_raster_deserialize(in_pgrast, FALSE);
	if (!in_rast)
		elog(ERROR, "%s: Could not deserialize raster", __func__);

	/* GDAL cannot grid a skewed raster */
	if (rt_raster_get_x_skew(in_rast) != 0.0 || rt_raster_get_y_skew(in_rast) != 0.0)
	{
		elog(ERROR, "%s: Cannot generate a grid into a skewed raster", __func__);
	}

	/* Flat JSON map of options from user */
	options_txt = PG_GETARG_TEXT_P(1);
	/* 1-base band number from user */
	band_number = PG_GETARG_INT32(3);
	if (band_number < 1)
		elog(ERROR, "%s: Invalid band number %d", __func__, band_number);

	lwgeom = lwgeom_from_gserialized(gser);
	npoints = lwgeom_count_vertices(lwgeom);
	/* This shouldn't happen, but just in case... */
	if (npoints < 1)
		elog(ERROR, "%s: Geometry has no points", __func__);

	in_band = rt_raster_get_band(in_rast, band_number - 1);
	if (!in_band)
		elog(ERROR, "%s: Cannot access raster band %d", __func__, band_number);

	if (!rt_raster_get_envelope(in_rast, &env))
		elog(ERROR, "%s: Unable to calculate envelope", __func__);

	/* Get geometry of input raster */
	in_band_width = rt_band_get_width(in_band);
	in_band_height = rt_band_get_height(in_band);
	in_band_pixtype = rt_band_get_pixtype(in_band);
	in_band_gdaltype = rt_util_pixtype_to_gdal_datatype(in_band_pixtype);
	in_band_gdaltype_size = GDALGetDataTypeSizeBytes(in_band_gdaltype);

	/* Quickly copy options struct into local memory context, so we */
	/* don't have malloc'ed memory lying around */
	// if (err == CE_None && options_struct) {
	// 	void *tmp = options_struct;
	// 	switch (algorithm) {
	// 		case GGA_InverseDistanceToAPower:
	// 			options_struct = palloc(sizeof(GDALGridInverseDistanceToAPowerOptions));
	// 			memcpy(options_struct, tmp, sizeof(GDALGridInverseDistanceToAPowerOptions));
	// 			break;
	// 		case GGA_InverseDistanceToAPowerNearestNeighbor:
	// 			options_struct = palloc(sizeof(GDALGridInverseDistanceToAPowerNearestNeighborOptions));
	// 			memcpy(options_struct, tmp,
	// sizeof(GDALGridInverseDistanceToAPowerNearestNeighborOptions)); 			break; 		case GGA_MovingAverage: 			options_struct
	// = palloc(sizeof(GDALGridMovingAverageOptions)); 			memcpy(options_struct, tmp,
	// sizeof(GDALGridMovingAverageOptions)); 			break; 		case GGA_NearestNeighbor: 			options_struct =
	// palloc(sizeof(GDALGridNearestNeighborOptions)); 			memcpy(options_struct, tmp,
	// sizeof(GDALGridNearestNeighborOptions)); 			break; 		case GGA_Linear: 			options_struct =
	// palloc(sizeof(GDALGridLinearOptions)); 			memcpy(options_struct, tmp, sizeof(GDALGridLinearOptions)); 			break;
	// 		default:
	// 			elog(ERROR, "%s: Unsupported gridding algorithm %d", __func__, algorithm);
	// 	}
	// 	free(tmp);
	// }

	/* Prepare destination grid buffer for output */
	out_data = palloc(in_band_gdaltype_size * in_band_width * in_band_height);

	/* Prepare input points for processing */
	xcoords = palloc(sizeof(double) * npoints);
	ycoords = palloc(sizeof(double) * npoints);
	zcoords = palloc(sizeof(double) * npoints);

	/* Populate input points */
	iterator = lwpointiterator_create(lwgeom);
	while (lwpointiterator_next(iterator, &pt) == LW_SUCCESS)
	{
		if (coord_count >= npoints)
			elog(ERROR, "%s: More points from iterator than expected", __func__);
		xcoords[coord_count] = pt.x;
		ycoords[coord_count] = pt.y;
		zcoords[coord_count] = pt.z;
		coord_count++;
	}
	lwpointiterator_destroy(iterator);

	/* Extract algorithm and options from options text */
	/* This malloc's the options struct, so clean up right away */
	err = ParseAlgorithmAndOptions(text_to_cstring(options_txt), &algorithm, &options_struct);
	if (err != CE_None)
	{
		if (options_struct)
			free(options_struct);
		elog(ERROR, "%s: Unable to parse options string: %s", __func__, CPLGetLastErrorMsg());
	}

	/* Run the gridding algorithm */
	err = GDALGridCreate(algorithm,
			     options_struct,
			     npoints,
			     xcoords,
			     ycoords,
			     zcoords,
			     env.MinX,
			     env.MaxX,
			     env.MinY,
			     env.MaxY,
			     in_band_width,
			     in_band_height,
			     in_band_gdaltype,
			     out_data,
			     rtpg_util_gdal_progress_func, /* GDALProgressFunc */
			     NULL                          /* ProgressArgs */
	);

	/* Quickly clean up malloc'ed memory */
	if (options_struct)
		free(options_struct);

	if (err != CE_None)
	{
		elog(ERROR, "%s: GDALGridCreate failed: %s", __func__, CPLGetLastErrorMsg());
	}

	out_rast_bands[0] = band_number - 1;
	out_rast = rt_raster_from_band(in_rast, out_rast_bands, 1);
	out_band = rt_raster_get_band(out_rast, 0);
	if (!out_band)
		elog(ERROR, "%s: Cannot access output raster band", __func__);

	/* Copy the data from the output buffer into the destination band */
	for (uint32_t y = 0; y < in_band_height; y++)
	{
		size_t offset = (in_band_height - y - 1) * (in_band_gdaltype_size * in_band_width);
		rt_band_set_pixel_line(out_band, 0, y, out_data + offset, in_band_width);
	}

	out_pgrast = rt_raster_serialize(out_rast);
	rt_raster_destroy(out_rast);
	rt_raster_destroy(in_rast);

	if (NULL == out_pgrast)
		PG_RETURN_NULL();

	SET_VARSIZE(out_pgrast, out_pgrast->size);
	PG_RETURN_POINTER(out_pgrast);
}

/************************************************************************
 * Warp a raster using GDAL Warp API
 ************************************************************************/

PG_FUNCTION_INFO_V1(RASTER_GDALWarp);
Datum
RASTER_GDALWarp(PG_FUNCTION_ARGS)
{
	rt_pgraster *pgraster = NULL;
	rt_pgraster *pgrast = NULL;
	rt_raster raster = NULL;
	rt_raster rast = NULL;

	text *algtext = NULL;
	char *algchar = NULL;
	GDALResampleAlg alg = GRA_NearestNeighbour;
	double max_err = 0.125;

	int src_srid = SRID_UNKNOWN;
	char *src_srs = NULL;
	int dst_srid = SRID_UNKNOWN;
	char *dst_srs = NULL;
	int no_srid = 0;

	double scale[2] = {0};
	double *scale_x = NULL;
	double *scale_y = NULL;

	double gridw[2] = {0};
	double *grid_xw = NULL;
	double *grid_yw = NULL;

	double skew[2] = {0};
	double *skew_x = NULL;
	double *skew_y = NULL;

	int dim[2] = {0};
	int *dim_x = NULL;
	int *dim_y = NULL;

	POSTGIS_RT_DEBUG(3, "RASTER_GDALWarp: Starting");

	/* pgraster is null, return null */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	pgraster = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

	/* raster */
	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster)
	{
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_GDALWarp: Could not deserialize raster");
		PG_RETURN_NULL();
	}

	/* resampling algorithm */
	if (!PG_ARGISNULL(1))
	{
		algtext = PG_GETARG_TEXT_P(1);
		algchar = rtpg_trim(rtpg_strtoupper(text_to_cstring(algtext)));
		alg = rt_util_gdal_resample_alg(algchar);
	}
	POSTGIS_RT_DEBUGF(4, "Resampling algorithm: %d", alg);

	/* max error */
	if (!PG_ARGISNULL(2))
	{
		max_err = PG_GETARG_FLOAT8(2);
		if (max_err < 0.)
			max_err = 0.;
	}
	POSTGIS_RT_DEBUGF(4, "max_err: %f", max_err);

	/* source SRID */
	src_srid = clamp_srid(rt_raster_get_srid(raster));
	POSTGIS_RT_DEBUGF(4, "source SRID: %d", src_srid);

	/* target SRID */
	if (!PG_ARGISNULL(3))
	{
		dst_srid = clamp_srid(PG_GETARG_INT32(3));
		if (dst_srid == SRID_UNKNOWN)
		{
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_GDALWarp: %d is an invalid target SRID", dst_srid);
			PG_RETURN_NULL();
		}
	}
	else
		dst_srid = src_srid;
	POSTGIS_RT_DEBUGF(4, "destination SRID: %d", dst_srid);

	/* target SRID != src SRID, error */
	if (src_srid == SRID_UNKNOWN && dst_srid != src_srid)
	{
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_GDALWarp: Input raster has unknown (%d) SRID", src_srid);
		PG_RETURN_NULL();
	}
	/* target SRID == src SRID, no reprojection */
	else if (dst_srid == src_srid)
	{
		no_srid = 1;
	}

	/* scale x */
	if (!PG_ARGISNULL(4))
	{
		scale[0] = PG_GETARG_FLOAT8(4);
		if (!isnan(scale[0]) && scale[0] != 0.0)
			scale_x = &scale[0];
	}

	/* scale y */
	if (!PG_ARGISNULL(5))
	{
		scale[1] = PG_GETARG_FLOAT8(5);
		if (!isnan(scale[1]) && scale[1] != 0.0)
			scale_y = &scale[1];
	}

	/* grid alignment x */
	if (!PG_ARGISNULL(6))
	{
		gridw[0] = PG_GETARG_FLOAT8(6);
		grid_xw = &gridw[0];
	}

	/* grid alignment y */
	if (!PG_ARGISNULL(7))
	{
		gridw[1] = PG_GETARG_FLOAT8(7);
		grid_yw = &gridw[1];
	}

	/* skew x */
	if (!PG_ARGISNULL(8))
	{
		skew[0] = PG_GETARG_FLOAT8(8);
		if (!isnan(skew[0]) && skew[0] != 0.0)
			skew_x = &skew[0];
	}

	/* skew y */
	if (!PG_ARGISNULL(9))
	{
		skew[1] = PG_GETARG_FLOAT8(9);
		if (!isnan(skew[1]) && skew[1] != 0.0)
			skew_y = &skew[1];
	}

	/* width */
	if (!PG_ARGISNULL(10))
	{
		dim[0] = PG_GETARG_INT32(10);
		if (dim[0] < 0)
			dim[0] = 0;
		if (dim[0] > 0)
			dim_x = &dim[0];
	}

	/* height */
	if (!PG_ARGISNULL(11))
	{
		dim[1] = PG_GETARG_INT32(11);
		if (dim[1] < 0)
			dim[1] = 0;
		if (dim[1] > 0)
			dim_y = &dim[1];
	}

	/* check that at least something is to be done */
	if ((dst_srid == SRID_UNKNOWN) && (scale_x == NULL) && (scale_y == NULL) && (grid_xw == NULL) &&
	    (grid_yw == NULL) && (skew_x == NULL) && (skew_y == NULL) && (dim_x == NULL) && (dim_y == NULL))
	{
		elog(NOTICE, "No resampling parameters provided.  Returning original raster");
		rt_raster_destroy(raster);
		PG_RETURN_POINTER(pgraster);
	}
	/* both values of alignment must be provided if any one is provided */
	else if ((grid_xw != NULL && grid_yw == NULL) || (grid_xw == NULL && grid_yw != NULL))
	{
		elog(
		    NOTICE,
		    "Values must be provided for both X and Y when specifying the alignment.  Returning original raster");
		rt_raster_destroy(raster);
		PG_RETURN_POINTER(pgraster);
	}
	/* both values of scale must be provided if any one is provided */
	else if ((scale_x != NULL && scale_y == NULL) || (scale_x == NULL && scale_y != NULL))
	{
		elog(NOTICE,
		     "Values must be provided for both X and Y when specifying the scale.  Returning original raster");
		rt_raster_destroy(raster);
		PG_RETURN_POINTER(pgraster);
	}
	/* scale and width/height provided */
	else if ((scale_x != NULL || scale_y != NULL) && (dim_x != NULL || dim_y != NULL))
	{
		elog(
		    NOTICE,
		    "Scale X/Y and width/height are mutually exclusive.  Only provide one.  Returning original raster");
		rt_raster_destroy(raster);
		PG_RETURN_POINTER(pgraster);
	}

	/* get srses from srids */
	if (!no_srid)
	{
		/* source srs */
		src_srs = rtpg_getSR(src_srid);
		if (NULL == src_srs)
		{
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_GDALWarp: Input raster has unknown SRID (%d)", src_srid);
			PG_RETURN_NULL();
		}
		POSTGIS_RT_DEBUGF(4, "src srs: %s", src_srs);

		dst_srs = rtpg_getSR(dst_srid);
		if (NULL == dst_srs)
		{
			pfree(src_srs);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			elog(ERROR, "RASTER_GDALWarp: Target SRID (%d) is unknown", dst_srid);
			PG_RETURN_NULL();
		}
		POSTGIS_RT_DEBUGF(4, "dst srs: %s", dst_srs);
	}

	rast = rt_raster_gdal_warp(raster,
				   src_srs,
				   dst_srs,
				   scale_x,
				   scale_y,
				   dim_x,
				   dim_y,
				   NULL,
				   NULL,
				   grid_xw,
				   grid_yw,
				   skew_x,
				   skew_y,
				   alg,
				   max_err);
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);
	if (!no_srid)
	{
		pfree(src_srs);
		pfree(dst_srs);
	}
	if (!rast)
	{
		elog(ERROR, "RASTER_band: Could not create transformed raster");
		PG_RETURN_NULL();
	}

	/* add target SRID */
	rt_raster_set_srid(rast, dst_srid);

	pgrast = rt_raster_serialize(rast);
	rt_raster_destroy(rast);

	if (NULL == pgrast)
		PG_RETURN_NULL();

	POSTGIS_RT_DEBUG(3, "RASTER_GDALWarp: done");

	SET_VARSIZE(pgrast, pgrast->size);
	PG_RETURN_POINTER(pgrast);
}

/***********************************************************************/
/* Support for hooking up GDAL logging to PgSQL error/debug reporting */

#define gdalErrorTypesSize 17

static const char *const gdalErrorTypes[gdalErrorTypesSize] = {"None",
							       "AppDefined",
							       "OutOfMemory",
							       "FileIO",
							       "OpenFailed",
							       "IllegalArg",
							       "NotSupported",
							       "AssertionFailed",
							       "NoWriteAccess",
							       "UserInterrupt",
							       "ObjectNull",
							       "HttpResponse",
							       "AWSBucketNotFound",
							       "AWSObjectNotFound",
							       "AWSAccessDenied",
							       "AWSInvalidCredentials",
							       "AWSSignatureDoesNotMatch"};

static void
rtpg_gdal_redact_message(char *msg)
{
	static const struct {
		const char *text;
		bool header_value;
	} sensitive[] = {{"access_key=", false},
			 {"access_token=", false},
			 {"authorization:", true},
			 {"cookie:", true},
			 {"key=", false},
			 {"password=", false},
			 {"secret=", false},
			 {"sig=", false},
			 {"signature=", false},
			 {"token=", false},
			 {"x-amz-credential=", false},
			 {"x-amz-security-token:", true},
			 {"x-amz-security-token=", false}};
	char *p;
	size_t i;

	for (p = msg; *p; p++)
	{
		for (i = 0; i < sizeof(sensitive) / sizeof(sensitive[0]); i++)
		{
			size_t n = strlen(sensitive[i].text);
			char *v;

			if (strncasecmp(p, sensitive[i].text, n) != 0)
				continue;

			v = p + n;
			while (*v && isspace((unsigned char)*v))
				v++;
			while (*v && *v != '\r' && *v != '\n' &&
			       (sensitive[i].header_value ||
				(!isspace((unsigned char)*v) && *v != '&' && *v != ';' && *v != ',')))
			{
				*v = 'x';
				v++;
			}
			p = v > p ? v - 1 : p;
			break;
		}
	}
}

static void
ogrErrorHandler(CPLErr eErrClass, int err_no, const char *msg)
{
	const char *gdalErrType = "unknown type";
	char *redacted = pstrdup(msg ? msg : "");

	/* GDAL debug/error text can include VSI URLs, headers, or tokens.
	 * Always redact before forwarding messages to PostgreSQL clients/logs. */
	rtpg_gdal_redact_message(redacted);

	if (err_no >= 0 && err_no < gdalErrorTypesSize)
	{
		gdalErrType = gdalErrorTypes[err_no];
	}

	ereport(LOG_SERVER_ONLY, (errmsg_internal("GDAL %s [%d] %s", gdalErrType, err_no, redacted)));

	switch (eErrClass)
	{
	case CE_None:
		elog(NOTICE, "GDAL %s [%d] notice; see server log for details", gdalErrType, err_no);
		break;
	case CE_Debug:
		elog(DEBUG2, "GDAL %s [%d] debug message; see server log for details", gdalErrType, err_no);
		break;
	case CE_Warning:
		elog(WARNING, "GDAL %s [%d] warning; see server log for details", gdalErrType, err_no);
		break;
	case CE_Failure:
	case CE_Fatal:
	default:
		elog(ERROR, "GDAL %s [%d] error; see server log for details", gdalErrType, err_no);
		break;
	}
	pfree(redacted);
	return;
}

void
rtpg_gdal_set_cpl_debug(bool value, void *extra)
{
	(void)extra;
	CPLSetConfigOption("CPL_DEBUG", value ? "ON" : "OFF");
	/* Hook up the GDAL error handlers to PgSQL elog() */
	CPLSetErrorHandler(value ? ogrErrorHandler : NULL);
	CPLSetCurrentErrorHandlerCatchDebug(value);
}

PG_FUNCTION_INFO_V1(RASTER_ResampleToGrid);
Datum
RASTER_ResampleToGrid(PG_FUNCTION_ARGS)
{
	rt_pgraster *input = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	rt_pgraster *ref =
	    (rt_pgraster *)PG_DETOAST_DATUM_SLICE(PG_GETARG_DATUM(1), 0, sizeof(struct rt_raster_serialized_t));
	rt_raster raster = rt_raster_deserialize(input, FALSE);
	rt_raster grid = rt_raster_deserialize(ref, TRUE);
	rt_raster result;
	rt_pgraster *output;
	int src_srid, dst_srid;
	char *src_srs = NULL, *dst_srs = NULL;
	char *algorithm;
	double max_err = PG_GETARG_FLOAT8(3);

	if (!raster || !grid)
		elog(ERROR, "ST_ResampleToGrid: Could not deserialize raster");
	if (rt_raster_is_empty(grid))
		elog(ERROR, "ST_ResampleToGrid: Reference raster dimensions must be positive");
	if (rt_raster_is_empty(raster) || !rt_raster_get_num_bands(raster))
		elog(ERROR, "ST_ResampleToGrid: Source raster must have pixels and at least one band");
	if (!isfinite(max_err) || max_err < 0)
		elog(ERROR, "ST_ResampleToGrid: Maximum error must be finite and nonnegative");

	src_srid = rt_raster_get_srid(raster);
	dst_srid = rt_raster_get_srid(grid);
	if (src_srid != dst_srid)
	{
		if (src_srid == SRID_UNKNOWN || dst_srid == SRID_UNKNOWN)
			elog(ERROR, "ST_ResampleToGrid: Both SRIDs must be known to reproject");
		src_srs = rtpg_getSR(src_srid);
		dst_srs = rtpg_getSR(dst_srid);
		if (!src_srs || !dst_srs)
			elog(ERROR, "ST_ResampleToGrid: Could not resolve source or reference SRID");
	}

	algorithm = rtpg_trim(rtpg_strtoupper(text_to_cstring(PG_GETARG_TEXT_PP(2))));
	result =
	    rt_raster_gdal_warp_to_grid(raster, grid, src_srs, dst_srs, rt_util_gdal_resample_alg(algorithm), max_err);
	for (uint16_t i = 0; i < rt_raster_get_num_bands(raster); i++)
		rt_band_destroy(rt_raster_get_band(raster, i));
	rt_raster_destroy(raster);
	rt_raster_destroy(grid);
	PG_FREE_IF_COPY(input, 0);
	PG_FREE_IF_COPY(ref, 1);
	if (!result)
		elog(ERROR, "ST_ResampleToGrid: Could not warp raster to reference grid");

	rt_raster_set_srid(result, dst_srid);
	output = rt_raster_serialize(result);
	for (uint16_t i = 0; i < rt_raster_get_num_bands(result); i++)
		rt_band_destroy(rt_raster_get_band(result, i));
	rt_raster_destroy(result);
	if (!output)
		PG_RETURN_NULL();
	SET_VARSIZE(output, output->size);
	PG_RETURN_POINTER(output);
}
