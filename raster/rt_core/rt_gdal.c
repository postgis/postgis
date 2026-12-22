/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
 * Copyright (C) 2021 Paul Ramsey <pramsey@cleverelephant.ca>
 * Copyright (C) 2025 Darafei Praliaskouski <me@komzpa.net>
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

#include "../../postgis_config.h"
/* #define POSTGIS_DEBUG_LEVEL 4 */

#include "librtcore.h"
#include "librtcore_internal.h"
#include "stringbuffer.h"

/******************************************************************************
* rt_raster_gdal_contour()
******************************************************************************/

typedef struct
{
	struct {
		GDALDatasetH ds;
		GDALDriverH drv;
		int destroy_drv;
	} src;

	struct {
		OGRSFDriverH drv;
		OGRDataSourceH ds;
		OGRLayerH lyr;
		int srid;
		OGRwkbGeometryType gtype;
	} dst;

} _rti_contour_arg;


/* ---------------------------------------------------------------- */
/*  GDAL progress callback for interrupt handling */
/* ---------------------------------------------------------------- */

/*
 * WHY: We surface a single callback so every GDAL routine invoked from the
 * raster core can honour PostgreSQL cancellations consistently.  Returning
 * FALSE forces the GDAL algorithm to unwind immediately when liblwgeom has
 * recorded an interrupt request (#4222).
 */
int
rt_util_gdal_progress_func(double dfComplete, const char *pszMessage, void *pProgressArg)
{
	(void)dfComplete;
	(void)pszMessage;

	if (_lwgeom_interrupt_callback)
		(*_lwgeom_interrupt_callback)();

	if (_lwgeom_interrupt_requested)
	{
		// rtwarn("%s interrupted at %g", (const char*)pProgressArg, dfComplete);
		lwgeom_cancel_interrupt();
		return FALSE;
	}
	else
		return TRUE;
}

static void
_rti_contour_arg_init(_rti_contour_arg* arg)
{
	memset(arg, 0, sizeof(_rti_contour_arg));
	return;
}


static int
_rti_contour_arg_destroy(_rti_contour_arg* arg)
{
	if(arg->src.ds != NULL)
		GDALClose(arg->src.ds);

	if (arg->src.drv != NULL && arg->src.destroy_drv) {
		GDALDeregisterDriver(arg->src.drv);
		GDALDestroyDriver(arg->src.drv);
	}

	if (arg->dst.ds != NULL)
		OGR_DS_Destroy(arg->dst.ds);

	return FALSE;
}

struct rt_contour_wkb {
	int id;
	double elevation;
	unsigned char *wkb;
	size_t sz;
};

struct rt_contour_wkb_state {
	struct rt_contour_wkb *items;
	int count;
};

static void
_rti_contour_wkb_cleanup(void *ptr)
{
	struct rt_contour_wkb_state *st = (struct rt_contour_wkb_state *)ptr;
	if (!st || !st->items)
		return;
	for (int k = 0; k < st->count; k++)
	{
		free(st->items[k].wkb);
		st->items[k].wkb = NULL;
	}
	free(st->items);
	st->items = NULL;
	st->count = 0;
}

/**
 * Return palloc'ed list of contours.
 * @param src_raster : raster to generate contour from
 * @param src_band : band to use as input
 * @param src_srid : srid of raster
 * @param src_srs : Coordinate reference system string for raster
 * @param options : CSList of OPTION=VALUE strings for the
 *   contour routine, see https://gdal.org/api/gdal_alg.html?highlight=contour#_CPPv419GDALContourGenerate15GDALRasterBandHddiPdidPvii16GDALProgressFuncPv
 * @param ncontours : Output parameter for length of contour list
 * @param contours : Output palloc'ed list of contours, caller to free
 */
int rt_raster_gdal_contour(
	/* input parameters */
	rt_raster src_raster,
	int src_band,
	int src_srid,
	const char* src_srs,
	double contour_interval,
	double contour_base,
	int fixed_level_count,
	double *fixed_levels,
	int polygonize,
	/* output parameters */
	size_t *ncontours,
	struct rt_contour_t **contours
	)
{
	CPLErr cplerr;
	OGRErr ogrerr;
	GDALRasterBandH hBand;
	int nfeatures = 0;
	OGRFeatureH hFeat;

	/* For building out options list */
	stringbuffer_t sb;
	char **papszOptList = NULL;
	const char* elev_field = polygonize ? "ELEV_FIELD_MIN" : "ELEV_FIELD";
	struct rt_contour_wkb_state wkb_local = {0};
	struct rt_contour_wkb_state *wkb_state =
	    (struct rt_contour_wkb_state *)rt_register_cleanup(&wkb_local, sizeof(wkb_local), _rti_contour_wkb_cleanup);

	_rti_contour_arg arg;
	_rti_contour_arg_init(&arg);

	/* Load raster into GDAL memory */
	arg.src.ds = rt_raster_to_gdal_mem(src_raster, src_srs, NULL, NULL, 0, &(arg.src.drv), &(arg.src.destroy_drv));
	/* Extract the desired band */
	hBand = GDALGetRasterBand(arg.src.ds, src_band);

	/* Set up the OGR destination data store */
	arg.dst.srid = src_srid;
	arg.dst.drv = OGRGetDriverByName("Memory");
	if (!arg.dst.drv)
		return _rti_contour_arg_destroy(&arg);

	arg.dst.ds = OGR_Dr_CreateDataSource(arg.dst.drv, "contour_ds", NULL);
	if (!arg.dst.ds)
		return _rti_contour_arg_destroy(&arg);

	/* Polygonize is 2.4+ only */
#if POSTGIS_GDAL_VERSION >= 20400
	arg.dst.gtype = polygonize ? wkbPolygon : wkbLineString;
#else
	arg.dst.gtype = wkbLineString;
#endif

	/* Layer has geometry, elevation, id */
	arg.dst.lyr = OGR_DS_CreateLayer(arg.dst.ds, "contours", NULL, arg.dst.gtype, NULL);
	if (!arg.dst.lyr)
		return _rti_contour_arg_destroy(&arg);

	/* ID field */
	OGRFieldDefnH hFldId = OGR_Fld_Create("id", OFTInteger);
	if (!hFldId)
		return _rti_contour_arg_destroy(&arg);
	ogrerr = OGR_L_CreateField(arg.dst.lyr, hFldId, TRUE);
	OGR_Fld_Destroy(hFldId);
	if (ogrerr != OGRERR_NONE)
		return _rti_contour_arg_destroy(&arg);

	/* ELEVATION field */
	OGRFieldDefnH hFldElevation = OGR_Fld_Create("elevation", OFTReal);
	if (!hFldElevation)
		return _rti_contour_arg_destroy(&arg);
	ogrerr = OGR_L_CreateField(arg.dst.lyr, hFldElevation, TRUE);
	OGR_Fld_Destroy(hFldElevation);
	if (ogrerr != OGRERR_NONE)
		return _rti_contour_arg_destroy(&arg);

	int use_no_data = 0;
	double no_data_value = GDALGetRasterNoDataValue(hBand, &use_no_data);

	// LEVEL_INTERVAL=f
	//   The elevation interval between contours generated.
	// LEVEL_BASE=f
	//   The "base" relative to which contour intervals are applied. This is normally zero, but could be different. To generate 10m contours at 5, 15, 25, ... the LEVEL_BASE would be 5.
	// LEVEL_EXP_BASE=f
	//   If greater than 0, contour levels are generated on an exponential scale. Levels will then be generated by LEVEL_EXP_BASE^k where k is a positive integer.
	// FIXED_LEVELS=f[,f]*
	//   The list of fixed contour levels at which contours should be generated. This option has precedence on LEVEL_INTERVAL
	// NODATA=f
	//   The value to use as a "nodata" value. That is, a pixel value which should be ignored in generating contours as if the value of the pixel were not known.
	// ID_FIELD=d
	//   This will be used as a field index to indicate where a unique id should be written for each feature (contour) written.
	// ELEV_FIELD=d
	//   This will be used as a field index to indicate where the elevation value of the contour should be written. Only used in line contouring mode.
	// ELEV_FIELD_MIN=d
	//   This will be used as a field index to indicate where the minimum elevation value of the polygon contour should be written. Only used in polygonal contouring mode.
	// ELEV_FIELD_MAX=d
	//   This will be used as a field index to indicate where the maximum elevation value of the polygon contour should be written. Only used in polygonal contouring mode.
	// POLYGONIZE=YES|NO

	/* Options strings list */
	stringbuffer_init(&sb);

	if (use_no_data)
		stringbuffer_aprintf(&sb, "NODATA=%g ", no_data_value);

	if (fixed_level_count > 0) {
		int i = 0;
		stringbuffer_append(&sb, "FIXED_LEVELS=");
		for (i = 0; i < fixed_level_count; i++) {
			if (i) stringbuffer_append_char(&sb, ',');
			stringbuffer_aprintf(&sb, "%g", fixed_levels[i]);
		}
		stringbuffer_append_char(&sb, ' ');
	}
	else {
		stringbuffer_aprintf(&sb, "LEVEL_INTERVAL=%g ", contour_interval);
		stringbuffer_aprintf(&sb, "LEVEL_BASE=%g ", contour_base);
	}

	stringbuffer_aprintf(&sb, "ID_FIELD=%d ", 0);
	stringbuffer_aprintf(&sb, "%s=%d ", elev_field, 1);

	stringbuffer_aprintf(&sb, "POLYGONIZE=%s ", polygonize ? "YES" : "NO");

	papszOptList = CSLTokenizeString(stringbuffer_getstring(&sb));

	// CPLSetConfigOption("OGR_GEOMETRY_ACCEPT_UNCLOSED_RING", "NO");

	/* Run the contouring routine, filling up the OGR layer */
	cplerr = GDALContourGenerateEx(
		hBand,
		arg.dst.lyr,
		papszOptList,      // Options
		rt_util_gdal_progress_func,  // GDALProgressFunc pfnProgress
		(void*)"GDALContourGenerateEx" // void *pProgressArg
		);
	CSLDestroy(papszOptList);

	// /* Run the contouring routine, filling up the OGR layer */
	// cplerr = GDALContourGenerate(
	// 	hBand,
	// 	contour_interval, contour_base,
	// 	fixed_level_count, fixed_levels,
	// 	use_no_data, no_data_value,
	// 	arg.dst.lyr, 0, 1, // OGRLayer, idFieldNum, elevFieldNum
	// 	NULL,              // GDALProgressFunc pfnProgress
	// 	NULL               // void *pProgressArg
	// 	);

	if (cplerr >= CE_Failure) {
		stringbuffer_release(&sb);
		return _rti_contour_arg_destroy(&arg); // FALSE
	}

	/* Phase 1: export OGR features to WKB, then close all GDAL/OGR handles before lwgeom_from_wkb. */
	int dst_srid = arg.dst.srid;

	*ncontours = 0;
	*contours = NULL;
	nfeatures = OGR_L_GetFeatureCount(arg.dst.lyr, TRUE);
	if (nfeatures < 0)
	{
		stringbuffer_release(&sb);
		return _rti_contour_arg_destroy(&arg);
	}

	if (nfeatures > 0)
	{
		size_t wkbs_bytes = 0;
		if (!rt_util_size_mul((size_t)nfeatures, sizeof(*wkb_state->items), &wkbs_bytes))
		{
			stringbuffer_release(&sb);
			return _rti_contour_arg_destroy(&arg);
		}
		wkb_state->items = calloc(1, wkbs_bytes);
		if (!wkb_state->items)
		{
			stringbuffer_release(&sb);
			return _rti_contour_arg_destroy(&arg);
		}
	}

	OGR_L_ResetReading(arg.dst.lyr);
	while ((hFeat = OGR_L_GetNextFeature(arg.dst.lyr))) {
		size_t szWkb;
		unsigned char *bufWkb;
		OGRGeometryH hGeom;

		if (wkb_state->count >= nfeatures)
		{
			OGR_F_Destroy(hFeat);
			break;
		}

		if (!(hGeom = OGR_F_GetGeometryRef(hFeat)))
		{
			OGR_F_Destroy(hFeat);
			continue;
		}
		szWkb = (size_t)OGR_G_WkbSize(hGeom);
		bufWkb = malloc(szWkb ? szWkb : 1U);
		if (!bufWkb)
		{
			OGR_F_Destroy(hFeat);
			_rti_contour_wkb_cleanup(wkb_state);
			stringbuffer_release(&sb);
			_rti_contour_arg_destroy(&arg);
			rterror("Out of memory allocating contour WKB buffer");
			return FALSE;
		}
		{
			int idx = wkb_state->count;
			wkb_state->items[idx].id = OGR_F_GetFieldAsInteger(hFeat, 0);
			wkb_state->items[idx].elevation = OGR_F_GetFieldAsDouble(hFeat, 1);
			wkb_state->items[idx].wkb = bufWkb;
			wkb_state->items[idx].sz = szWkb;
			wkb_state->count = idx + 1;
		}
		if (OGR_G_ExportToWkb(hGeom, wkbNDR, bufWkb) != OGRERR_NONE)
		{
			OGR_F_Destroy(hFeat);
			_rti_contour_wkb_cleanup(wkb_state);
			stringbuffer_release(&sb);
			_rti_contour_arg_destroy(&arg);
			rterror("Could not export contour geometry to WKB");
			return FALSE;
		}
		OGR_F_Destroy(hFeat);
	}

	_rti_contour_arg_destroy(&arg);
	stringbuffer_release(&sb);

	if (wkb_state->count == 0)
	{
		_rti_contour_wkb_cleanup(wkb_state);
		return TRUE;
	}

	/* Phase 2: decode WKB into PostGIS geometries with zero live GDAL/OGR handles. */
	int nout = wkb_state->count;
	*contours = rtalloc((size_t)nout * sizeof(struct rt_contour_t));
	if (!*contours)
	{
		_rti_contour_wkb_cleanup(wkb_state);
		return FALSE;
	}

	for (int k = 0; k < nout; k++)
	{
		LWGEOM *geom = lwgeom_from_wkb(wkb_state->items[k].wkb, wkb_state->items[k].sz, LW_PARSER_CHECK_NONE);
		if (!geom)
		{
			_rti_contour_wkb_cleanup(wkb_state);
			for (int m = 0; m < k; m++)
				lwfree((*contours)[m].geom);
			rtdealloc(*contours);
			*contours = NULL;
			*ncontours = 0;
			rterror("invalid wkb");
			return FALSE;
		}
		free(wkb_state->items[k].wkb);
		wkb_state->items[k].wkb = NULL;
		lwgeom_set_srid(geom, dst_srid);
		(*contours)[k].id = wkb_state->items[k].id;
		(*contours)[k].elevation = wkb_state->items[k].elevation;
		(*contours)[k].geom = gserialized_from_lwgeom(geom, NULL);
		lwgeom_free(geom);
	}
	_rti_contour_wkb_cleanup(wkb_state);

	*ncontours = (size_t)nout;
	return TRUE;
}
