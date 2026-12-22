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
 * Copyright (C) 2025-2026 Darafei Praliaskouski <me@komzpa.net>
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

#include "librtcore.h"
#include "librtcore_internal.h"
#include "rt_serialize.h"

/******************************************************************************
* rt_raster_perimeter()
******************************************************************************/

static bool
_rti_raster_get_band_perimeter(rt_band band, uint16_t *trim)
{
	uint16_t width = 0;
	uint16_t height = 0;
	int x = 0;
	int y = 0;
	int offset = 0;
	int done[4] = {0};
	double value = 0;
	bool nodata = false;

	assert(band != NULL);
	assert(band->raster != NULL);
	assert(trim != NULL);

	memset(trim, 0, sizeof(uint16_t) * 4);

	width = rt_band_get_width(band);
	height = rt_band_get_height(band);

	/* top */
	for (y = 0; y < height; y++) {
		for (offset = 0; offset < 3; offset++) {
			/* every third pixel */
			for (x = offset; x < width; x += 3) {
				if (!rt_band_get_pixel(band, x, y, &value, &nodata))
				{
					rterror("Could not get band pixel");
					return false;
				}

				RASTER_DEBUGF(4, "top (x, y, value, nodata) = (%d, %d, %f, %d)", x, y, value, nodata);
				if (!nodata) {
					trim[0] = y;
					done[0] = 1;
					break;
				}
			}

			if (done[0])
				break;
		}

		if (done[0])
			break;
	}

	/* right */
	for (x = width - 1; x >= 0; x--) {
		for (offset = 0; offset < 3; offset++) {
			/* every third pixel */
			for (y = offset; y < height; y += 3) {
				if (!rt_band_get_pixel(band, x, y, &value, &nodata))
				{
					rterror("Could not get band pixel");
					return false;
				}

				RASTER_DEBUGF(4, "right (x, y, value, nodata) = (%d, %d, %f, %d)", x, y, value, nodata);
				if (!nodata) {
					trim[1] = width - (x + 1);
					done[1] = 1;
					break;
				}
			}

			if (done[1])
				break;
		}

		if (done[1])
			break;
	}

	/* bottom */
	for (y = height - 1; y >= 0; y--) {
		for (offset = 0; offset < 3; offset++) {
			/* every third pixel */
			for (x = offset; x < width; x += 3) {
				if (!rt_band_get_pixel(band, x, y, &value, &nodata))
				{
					rterror("Could not get band pixel");
					return false;
				}

				RASTER_DEBUGF(4, "bottom (x, y, value, nodata) = (%d, %d, %f, %d)", x, y, value, nodata);
				if (!nodata) {
					trim[2] = height - (y + 1);
					done[2] = 1;
					break;
				}
			}

			if (done[2])
				break;
		}

		if (done[2])
			break;
	}

	/* left */
	for (x = 0; x < width; x++) {
		for (offset = 0; offset < 3; offset++) {
			/* every third pixel */
			for (y = offset; y < height; y += 3) {
				if (!rt_band_get_pixel(band, x, y, &value, &nodata))
				{
					rterror("Could not get band pixel");
					return false;
				}

				RASTER_DEBUGF(4, "left (x, , value, nodata) = (%d, %d, %f, %d)", x, y, value, nodata);
				if (!nodata) {
					trim[3] = x;
					done[3] = 1;
					break;
				}
			}

			if (done[3])
				break;
		}

		if (done[3])
			break;
	}

	RASTER_DEBUGF(4, "trim = (%d, %d, %d, %d)",
		trim[0], trim[1], trim[2], trim[3]);

	return true;
}

/**
 * Get raster perimeter
 *
 * The perimeter is a 4 vertices (5 to be closed)
 * single ring polygon bearing the raster's rotation and using
 * projection coordinates.
 *
 * @param raster : the raster to get info from
 * @param nband : the band for the perimeter. 0-based
 * value less than zero means all bands
 * @param **perimeter : pointer to perimeter
 *
 * @return true if success, false if error
 */
bool
rt_raster_get_perimeter(rt_raster raster, int nband, LWGEOM **perimeter)
{
	rt_band band = NULL;
	int numband = 0;
	uint16_t *_nband = NULL;
	int i = 0;
	int j = 0;
	uint16_t _trim[4] = {0};
	uint16_t trim[4] = {0}; /* top, right, bottom, left */
	int isset[4] = {0};
	double gt[6] = {0.0};
	int32_t srid = SRID_UNKNOWN;

	POINTARRAY *pts = NULL;
	POINT4D p4d;
	POINTARRAY **rings = NULL;
	LWPOLY* poly = NULL;

	assert(perimeter != NULL);

	*perimeter = NULL;

	/* empty raster, no perimeter */
	if (rt_raster_is_empty(raster))
		return true;

	/* raster metadata */
	srid = rt_raster_get_srid(raster);
	rt_raster_get_geotransform_matrix(raster, gt);
	numband = rt_raster_get_num_bands(raster);

	RASTER_DEBUGF(3, "rt_raster_get_perimeter: raster is %dx%d", raster->width, raster->height);

	/* nband < 0 means all bands */
	if (nband >= 0) {
		if (nband >= numband) {
			rterror("Band %d not found for raster", nband);
			return false;
		}

		numband = 1;
	}
	else
		nband = -1;

	RASTER_DEBUGF(3, "rt_raster_get_perimeter: nband, numband = %d, %d", nband, numband);

	_nband = rtalloc(sizeof(uint16_t) * numband);
	if (_nband == NULL) {
		rterror("Could not allocate memory for band indices");
		return false;
	}

	if (nband < 0) {
		for (i = 0; i < numband; i++)
			_nband[i] = i;
	}
	else
		_nband[0] = nband;

	for (i = 0; i < numband; i++) {
		band = rt_raster_get_band(raster, _nband[i]);
		if (band == NULL) {
			rterror("Could not get band at index %d", _nband[i]);
			rtdealloc(_nband);
			return false;
		}

		/* band is nodata */
		if (rt_band_get_isnodata_flag(band) != 0)
			continue;

		if (!(_rti_raster_get_band_perimeter(band, trim)))
		{
			rterror("Could not get band perimeter");
			rtdealloc(_nband);
			return false;
		}

		for (j = 0; j < 4; j++) {
			if (!isset[j] || trim[j] < _trim[j]) {
				_trim[j] = trim[j];
				isset[j] = 1;
			}
		}
	}

	/* no longer needed */
	rtdealloc(_nband);

	/* check isset, just need to check one element */
	if (!isset[0]) {
		/* return NULL as bands are empty */
		return true;
	}

	RASTER_DEBUGF(4, "trim = (%d, %d, %d, %d)",
		trim[0], trim[1], trim[2], trim[3]);

	/* only one ring */
	rings = (POINTARRAY **) rtalloc(sizeof (POINTARRAY*));
	if (!rings) {
		rterror("Could not allocate memory for polygon ring");
		return false;
	}
	rings[0] = ptarray_construct(0, 0, 5);
	if (!rings[0]) {
		rterror("Could not construct point array");
		return false;
	}
	pts = rings[0];

	/* Upper-left corner (first and last points) */
	rt_raster_cell_to_geopoint(
		raster,
		_trim[3], _trim[0],
		&p4d.x, &p4d.y,
		gt
	);
	ptarray_set_point4d(pts, 0, &p4d);
	ptarray_set_point4d(pts, 4, &p4d);

	/* Upper-right corner (we go clockwise) */
	rt_raster_cell_to_geopoint(
		raster,
		raster->width - _trim[1], _trim[0],
		&p4d.x, &p4d.y,
		gt
	);
	ptarray_set_point4d(pts, 1, &p4d);

	/* Lower-right corner */
	rt_raster_cell_to_geopoint(
		raster,
		raster->width - _trim[1], raster->height - _trim[2],
		&p4d.x, &p4d.y,
		gt
	);
	ptarray_set_point4d(pts, 2, &p4d);

	/* Lower-left corner */
	rt_raster_cell_to_geopoint(
		raster,
		_trim[3], raster->height - _trim[2],
		&p4d.x, &p4d.y,
		gt
	);
	ptarray_set_point4d(pts, 3, &p4d);

	poly = lwpoly_construct(srid, 0, 1, rings);
	*perimeter = lwpoly_as_lwgeom(poly);

	return true;
}

/******************************************************************************
* rt_raster_surface()
******************************************************************************/

/**
 * Get a raster as a surface (multipolygon).  If a band is specified,
 * those pixels with value (not NODATA) contribute to the area
 * of the output multipolygon.
 *
 * @param raster : the raster to convert to a multipolygon
 * @param nband : the 0-based band of raster rast to use
 *   if value is less than zero, bands are ignored.
 * @param *surface : raster as a surface (multipolygon).
 *   if all pixels are NODATA, NULL is set
 *
 * @return true on success, false on error
 */
bool
rt_raster_surface(rt_raster raster, int nband, LWMPOLY **surface)
{
	rt_band band = NULL;
	LWGEOM *mpoly = NULL;
	LWGEOM *tmp = NULL;
	LWGEOM *clone = NULL;
	rt_geomval gv = NULL;
	int gvcount = 0;
	GEOSGeometry *gc = NULL;
	GEOSGeometry *gunion = NULL;
	GEOSGeometry **geoms = NULL;
	int geomscount = 0;
	int i = 0;
	int k = 0;

	assert(surface != NULL);

	/* init *surface to NULL */
	*surface = NULL;

	/* raster is empty, surface = NULL */
	if (rt_raster_is_empty(raster))
		return true;

	/* if nband < 0, return the convex hull as a multipolygon */
	if (nband < 0) {
		/*
			lwgeom_as_multi() only does a shallow clone internally
			so input and output geometries may share memory
			hence the deep clone of the output geometry for returning
			is the only way to guarantee the memory isn't shared
		*/
		if (!rt_raster_get_convex_hull(raster, &tmp))
		{
			rterror("Could not get convex hull of raster");
			return false;
		}
		mpoly = lwgeom_as_multi(tmp);
		clone = lwgeom_clone_deep(mpoly);
		lwgeom_free(tmp);
		lwgeom_free(mpoly);

		*surface = lwgeom_as_lwmpoly(clone);
		return true;
	}
	/* check that nband is valid */
	else if (nband >= rt_raster_get_num_bands(raster)) {
		rterror("The band index %d is invalid", nband);
		return false;
	}

	/* get band */
	band = rt_raster_get_band(raster, nband);
	if (band == NULL) {
		rterror("Error getting band %d from raster", nband);
		return false;
	}

	/* band does not have a NODATA flag, return convex hull */
	if (!rt_band_get_hasnodata_flag(band)) {
		/*
			lwgeom_as_multi() only does a shallow clone internally
			so input and output geometries may share memory
			hence the deep clone of the output geometry for returning
			is the only way to guarantee the memory isn't shared
		*/
		if (!rt_raster_get_convex_hull(raster, &tmp))
		{
			rterror("Could not get convex hull of raster");
			return false;
		}
		mpoly = lwgeom_as_multi(tmp);
		clone = lwgeom_clone_deep(mpoly);
		lwgeom_free(tmp);
		lwgeom_free(mpoly);

		*surface = lwgeom_as_lwmpoly(clone);
		return true;
	}
	/* band is NODATA, return NULL */
	else if (rt_band_get_isnodata_flag(band)) {
		RASTER_DEBUG(3, "Band is NODATA.  Returning NULL");
		return true;
	}

	/* use gdal polygonize */
	gv = rt_raster_gdal_polygonize(raster, nband, 1, &gvcount);
	/* no polygons returned */
	if (gvcount < 1) {
		RASTER_DEBUG(3, "All pixels of band are NODATA.  Returning NULL");
		if (gv != NULL) rtdealloc(gv);
		return true;
	}
	if (gv == NULL)
	{
		rterror("Could not polygonize raster band");
		return false;
	}
	/* more than 1 polygon */
	else if (gvcount > 1) {
		/* convert LWPOLY to GEOSGeometry */
		geomscount = gvcount;
		geoms = rtalloc(sizeof(GEOSGeometry *) * geomscount);
		if (geoms == NULL) {
			rterror("Could not allocate memory for pixel polygons as GEOSGeometry");
			for (i = 0; i < gvcount; i++) lwpoly_free(gv[i].geom);
			rtdealloc(gv);
			return false;
		}
		for (i = 0; i < gvcount; i++) {
			if (gv[i].geom == NULL) {
				for (k = 0; k < i; k++)
					GEOSGeom_destroy_r(lwgeom_geos_context(), geoms[k]);
				for (k = i; k < gvcount; k++) lwpoly_free(gv[k].geom);
				rtdealloc(gv);
				rtdealloc(geoms);
				rterror("Could not convert pixel polygon to LWGEOM");
				return false;
			}
#if POSTGIS_DEBUG_LEVEL > 3
			{
				char *wkt = lwgeom_to_wkt(lwpoly_as_lwgeom(gv[i].geom), WKT_ISO, DBL_DIG, NULL);
				RASTER_DEBUGF(4, "geom %d = %s", i, wkt);
				rtdealloc(wkt);
			}
#endif

			geoms[i] = LWGEOM2GEOS(lwpoly_as_lwgeom(gv[i].geom), 0);
			lwpoly_free(gv[i].geom);
		}
		rtdealloc(gv);

		/* create geometry collection */
		gc = GEOSGeom_createCollection_r(lwgeom_geos_context(), GEOS_GEOMETRYCOLLECTION, geoms, geomscount);

		if (gc == NULL) {
			rterror("Could not create GEOS GEOMETRYCOLLECTION from set of pixel polygons");

			for (i = 0; i < geomscount; i++)
				GEOSGeom_destroy_r(lwgeom_geos_context(), geoms[i]);
			rtdealloc(geoms);
			return false;
		}

		/* run the union */
		gunion = GEOSUnaryUnion_r(lwgeom_geos_context(), gc);

		GEOSGeom_destroy_r(lwgeom_geos_context(), gc);
		rtdealloc(geoms);

		if (gunion == NULL) {
			rterror("Could not union the pixel polygons using GEOSUnaryUnion()");
			return false;
		}

		/* convert union result from GEOSGeometry to LWGEOM */
		mpoly = GEOS2LWGEOM(gunion, 0);
		if (mpoly == NULL) {
			rterror("Could not convert union result from GEOS");
			GEOSGeom_destroy_r(lwgeom_geos_context(), gunion);
			return false;
		}
		/*
			is geometry valid?
			if not, try to make valid
		*/
		do {
			LWGEOM *mpolyValid = NULL;

			if (GEOSisValid_r(lwgeom_geos_context(), gunion))
				break;

			/* make geometry valid */
			mpolyValid = lwgeom_make_valid(mpoly);
			if (mpolyValid == NULL) {
				rtwarn("Cannot fix invalid geometry");
				break;
			}

			lwgeom_free(mpoly);
			mpoly = mpolyValid;
		}
		while (0);

		GEOSGeom_destroy_r(lwgeom_geos_context(), gunion);
	}
	else {
		mpoly = lwpoly_as_lwgeom(gv[0].geom);
		rtdealloc(gv);
		if (mpoly == NULL) {
			rterror("Could not convert polygonized pixel geometry");
			return false;
		}
#if POSTGIS_DEBUG_LEVEL > 3
			{
				char *wkt = lwgeom_to_wkt(mpoly, WKT_ISO, DBL_DIG, NULL);
				RASTER_DEBUGF(4, "geom 0 = %s", wkt);
				rtdealloc(wkt);
			}
#endif
	}

	/* specify SRID */
	lwgeom_set_srid(mpoly, rt_raster_get_srid(raster));

	/* convert to multi */
	if (!lwgeom_is_collection(mpoly)) {
		tmp = mpoly;

#if POSTGIS_DEBUG_LEVEL > 3
		{
			char *wkt = lwgeom_to_wkt(mpoly, WKT_ISO, DBL_DIG, NULL);
			RASTER_DEBUGF(4, "before multi = %s", wkt);
			rtdealloc(wkt);
		}
#endif

		RASTER_DEBUGF(4, "mpoly @ %p", mpoly);

		/*
			lwgeom_as_multi() only does a shallow clone internally
			so input and output geometries may share memory
			hence the deep clone of the output geometry for returning
			is the only way to guarantee the memory isn't shared
		*/
		mpoly = lwgeom_as_multi(tmp);
		clone = lwgeom_clone_deep(mpoly);
		lwgeom_free(tmp);
		lwgeom_free(mpoly);
		mpoly = clone;

		RASTER_DEBUGF(4, "mpoly @ %p", mpoly);

#if POSTGIS_DEBUG_LEVEL > 3
		{
			char *wkt = lwgeom_to_wkt(mpoly, WKT_ISO, DBL_DIG, NULL);
			RASTER_DEBUGF(4, "after multi = %s", wkt);
			rtdealloc(wkt);
		}
#endif
	}

#if POSTGIS_DEBUG_LEVEL > 3
	{
		char *wkt = lwgeom_to_wkt(mpoly, WKT_ISO, DBL_DIG, NULL);
		RASTER_DEBUGF(4, "returning geometry = %s", wkt);
		rtdealloc(wkt);
	}
#endif

	*surface = lwgeom_as_lwmpoly(mpoly);
	if (*surface == NULL) {
		lwgeom_free(mpoly);
		rterror("Could not convert surface geometry to multipolygon");
		return false;
	}
	return true;
}

/******************************************************************************
* rt_raster_pixel_as_polygon()
******************************************************************************/

/**
 * Get a raster pixel as a polygon.
 *
 * The pixel shape is a 4 vertices (5 to be closed) single
 * ring polygon bearing the raster's rotation
 * and using projection coordinates
 *
 * @param raster : the raster to get pixel from
 * @param x : the column number
 * @param y : the row number
 *
 * @return the pixel polygon, or NULL on error.
 *
 */
LWPOLY*
rt_raster_pixel_as_polygon(rt_raster rast, int x, int y)
{
    double scale_x, scale_y;
    double skew_x, skew_y;
    double ul_x, ul_y;
    int32_t srid;
    POINTARRAY **points;
    POINT4D p, p0;
    LWPOLY *poly;

		assert(rast != NULL);

    scale_x = rt_raster_get_x_scale(rast);
    scale_y = rt_raster_get_y_scale(rast);
    skew_x = rt_raster_get_x_skew(rast);
    skew_y = rt_raster_get_y_skew(rast);
    ul_x = rt_raster_get_x_offset(rast);
    ul_y = rt_raster_get_y_offset(rast);
    srid = rt_raster_get_srid(rast);

    points = rtalloc(sizeof(POINTARRAY *)*1);
    points[0] = ptarray_construct(0, 0, 5);

    p0.x = scale_x * x + skew_x * y + ul_x;
    p0.y = scale_y * y + skew_y * x + ul_y;
    ptarray_set_point4d(points[0], 0, &p0);

    p.x = p0.x + scale_x;
    p.y = p0.y + skew_y;
    ptarray_set_point4d(points[0], 1, &p);

    p.x = p0.x + scale_x + skew_x;
    p.y = p0.y + scale_y + skew_y;
    ptarray_set_point4d(points[0], 2, &p);

    p.x = p0.x + skew_x;
    p.y = p0.y + scale_y;
    ptarray_set_point4d(points[0], 3, &p);

    /* close it */
    ptarray_set_point4d(points[0], 4, &p0);

    poly = lwpoly_construct(srid, NULL, 1, points);

    return poly;
}

/******************************************************************************
* rt_raster_pixel_as_centroid_point()
******************************************************************************/

/**
 * Get a raster pixel centroid point.
 *
 * @param raster : the raster to get pixel from
 * @param x : the column number
 * @param y : the row number
 *
 * @return the pixel centroid point, or NULL on error.
 */
LWPOINT*
rt_raster_pixel_as_centroid_point(rt_raster rast, int x, int y)
{
    double scale_x, scale_y;
    double skew_x, skew_y;
    double ul_x, ul_y;
    int32_t srid;
    double center_x, center_y;
    LWPOINT* point;

    scale_x = rt_raster_get_x_scale(rast);
    scale_y = rt_raster_get_y_scale(rast);
    skew_x = rt_raster_get_x_skew(rast);
    skew_y = rt_raster_get_y_skew(rast);
    ul_x = rt_raster_get_x_offset(rast);
    ul_y = rt_raster_get_y_offset(rast);
    srid = rt_raster_get_srid(rast);

    center_x = scale_x * x + skew_x * y + ul_x + (scale_x + skew_x) * 0.5;
    center_y = scale_y * y + skew_y * x + ul_y + (scale_y + skew_y) * 0.5;
    point = lwpoint_make2d(srid, center_x, center_y);

    return point;
}

/******************************************************************************
* rt_raster_get_envelope_geom()
******************************************************************************/

/**
 * Get raster's envelope as a geometry
 *
 * @param raster : the raster to get info from
 * @param **env : pointer to envelope
 *
 * @return true if success, false if error
 */
bool
rt_raster_get_envelope_geom(rt_raster raster, LWGEOM **env)
{
	double gt[6] = {0.0};
	int32_t srid = SRID_UNKNOWN;

	POINTARRAY *pts = NULL;
	POINT4D p4d;

	assert(env != NULL);
	*env = NULL;

	/* raster is NULL, envelope is NULL */
	if (raster == NULL)
		return true;

	/* raster metadata */
	srid = rt_raster_get_srid(raster);
	rt_raster_get_geotransform_matrix(raster, gt);

	RASTER_DEBUGF(
		3,
		"rt_raster_get_envelope: raster is %dx%d",
		raster->width,
		raster->height
	);

	/* return point or line since at least one of the two dimensions is 0 */
	if ((!raster->width) || (!raster->height)) {
		p4d.x = gt[0];
		p4d.y = gt[3];

		/* return point */
		if (!raster->width && !raster->height) {
			LWPOINT *point = lwpoint_make2d(srid, p4d.x, p4d.y);
			*env = lwpoint_as_lwgeom(point);
		}
		/* return linestring */
		else {
			LWLINE *line = NULL;
			pts = ptarray_construct_empty(0, 0, 2);

			/* first point of line */
			ptarray_append_point(pts, &p4d, LW_TRUE);

			/* second point of line */
			if (!rt_raster_cell_to_geopoint(
				raster, rt_raster_get_width(raster), rt_raster_get_height(raster), &p4d.x, &p4d.y, gt))
			{
				rterror("Could not get second point for linestring");
				return false;
			}
			ptarray_append_point(pts, &p4d, LW_TRUE);
			line = lwline_construct(srid, NULL, pts);

			*env = lwline_as_lwgeom(line);
		}

		return true;
	}
	else {
		rt_envelope rtenv;
		bool success = true;
		POINTARRAY **rings = NULL;
		LWPOLY* poly = NULL;

		/* only one ring */
		rings = (POINTARRAY **) rtalloc(sizeof (POINTARRAY*));
		if (!rings) {
			rterror("Could not allocate memory for polygon ring");
			return false;
		}
		rings[0] = ptarray_construct(0, 0, 5);
		if (!rings[0]) {
			rterror("Could not construct point array");
			return false;
		}
		pts = rings[0];

		success = rt_raster_get_envelope(raster, &rtenv);
		if (!success)
		{
			rterror("Could not get raster envelope");
			return success;
		}

		/* build ring */

		/* minx, maxy */
		p4d.x = rtenv.MinX;
		p4d.y = rtenv.MaxY;
		ptarray_set_point4d(pts, 0, &p4d);
		ptarray_set_point4d(pts, 4, &p4d);

		/* maxx, maxy */
		p4d.x = rtenv.MaxX;
		p4d.y = rtenv.MaxY;
		ptarray_set_point4d(pts, 1, &p4d);

		/* maxx, miny */
		p4d.x = rtenv.MaxX;
		p4d.y = rtenv.MinY;
		ptarray_set_point4d(pts, 2, &p4d);

		/* minx, miny */
		p4d.x = rtenv.MinX;
		p4d.y = rtenv.MinY;
		ptarray_set_point4d(pts, 3, &p4d);

		poly = lwpoly_construct(srid, 0, 1, rings);
		*env = lwpoly_as_lwgeom(poly);
	}

	return true;
}

/******************************************************************************
* rt_raster_get_convex_hull()
******************************************************************************/

/**
 * Get raster's convex hull.
 *
 * The convex hull is typically a 4 vertices (5 to be closed)
 * single ring polygon bearing the raster's rotation and using
 * projection coordinates.
 *
 * @param raster : the raster to get info from
 * @param **hull : pointer to convex hull
 *
 * @return true if success, false if error
 */
bool
rt_raster_get_convex_hull(rt_raster raster, LWGEOM **hull)
{
	double gt[6] = {0.0};
	int32_t srid = SRID_UNKNOWN;

	POINTARRAY *pts = NULL;
	POINT4D p4d;

	assert(hull != NULL);
	*hull = NULL;

	/* raster is NULL, convex hull is NULL */
	if (raster == NULL)
		return true;

	/* raster metadata */
	srid = rt_raster_get_srid(raster);
	rt_raster_get_geotransform_matrix(raster, gt);

	RASTER_DEBUGF(3, "rt_raster_get_convex_hull: raster is %dx%d", raster->width, raster->height);

	/* return point or line since at least one of the two dimensions is 0 */
	if ((!raster->width) || (!raster->height)) {
		p4d.x = gt[0];
		p4d.y = gt[3];

		/* return point */
		if (!raster->width && !raster->height) {
			LWPOINT *point = lwpoint_make2d(srid, p4d.x, p4d.y);
			*hull = lwpoint_as_lwgeom(point);
		}
		/* return linestring */
		else {
			LWLINE *line = NULL;
			pts = ptarray_construct_empty(0, 0, 2);

			/* first point of line */
			ptarray_append_point(pts, &p4d, LW_TRUE);

			/* second point of line */
			if (!rt_raster_cell_to_geopoint(
				raster, rt_raster_get_width(raster), rt_raster_get_height(raster), &p4d.x, &p4d.y, gt))
			{
				rterror("Could not get second point for linestring");
				return false;
			}
			ptarray_append_point(pts, &p4d, LW_TRUE);
			line = lwline_construct(srid, NULL, pts);

			*hull = lwline_as_lwgeom(line);
		}

		return true;
	}
	else {
		POINTARRAY **rings = NULL;
		LWPOLY* poly = NULL;

		/* only one ring */
		rings = (POINTARRAY **) rtalloc(sizeof (POINTARRAY*));
		if (!rings) {
			rterror("Could not allocate memory for polygon ring");
			return false;
		}
		rings[0] = ptarray_construct(0, 0, 5);
		/* TODO: handle error on ptarray construction */
		/* XXX jorgearevalo: the error conditions aren't managed in ptarray_construct */
		if (!rings[0]) {
			rterror("Could not construct point array");
			return false;
		}
		pts = rings[0];

		/* Upper-left corner (first and last points) */
		p4d.x = gt[0];
		p4d.y = gt[3];
		ptarray_set_point4d(pts, 0, &p4d);
		ptarray_set_point4d(pts, 4, &p4d);

		/* Upper-right corner (we go clockwise) */
		rt_raster_cell_to_geopoint(
			raster,
			raster->width, 0,
			&p4d.x, &p4d.y,
			gt
		);
		ptarray_set_point4d(pts, 1, &p4d);

		/* Lower-right corner */
		rt_raster_cell_to_geopoint(
			raster,
			raster->width, raster->height,
			&p4d.x, &p4d.y,
			gt
		);
		ptarray_set_point4d(pts, 2, &p4d);

		/* Lower-left corner */
		rt_raster_cell_to_geopoint(
			raster,
			0, raster->height,
			&p4d.x, &p4d.y,
			gt
		);
		ptarray_set_point4d(pts, 3, &p4d);

		poly = lwpoly_construct(srid, 0, 1, rings);
		*hull = lwpoly_as_lwgeom(poly);
	}

	return true;
}

/******************************************************************************
 * rt_raster_extent_*()
 ******************************************************************************/

static void
_rti_set_reason(char *reason, size_t reason_len, const char *fmt, ...)
{
	va_list ap;

	if (!reason || !reason_len)
		return;

	va_start(ap, fmt);
	vsnprintf(reason, reason_len, fmt, ap);
	va_end(ap);
}

static bool
_rti_extent_check_gt(const double *gt, double *igt, char *reason, size_t reason_len)
{
	double det;
	double gt_copy[6];

	for (uint32_t i = 0; i < 6; i++)
	{
		if (!isfinite(gt[i]))
		{
			_rti_set_reason(reason, reason_len, "raster has a singular geotransform");
			return false;
		}
		gt_copy[i] = gt[i];
	}

	det = gt[1] * gt[5] - gt[2] * gt[4];
	if (det == 0.0 || !GDALInvGeoTransform(gt_copy, igt))
	{
		_rti_set_reason(reason, reason_len, "raster has a singular geotransform");
		return false;
	}

	return true;
}

/*
 * Allow floating-point noise, such as cos(pi/2), relative to the length
 * of the pixel axis. A wider tolerance can accept a different pixel size
 * and clip the far edge of a tile when we accumulate integer bounds.
 */
static double
_rti_extent_roundoff(double a, double b, double c, double d)
{ return 8 * DBL_EPSILON * fmax(fmax(fabs(a), fabs(b)), fmax(fabs(c), fabs(d))); }

static void
_rti_extent_apply_gt(const double *gt, double col, double row, double *x, double *y)
{
	*x = gt[0] + gt[1] * col + gt[2] * row;
	*y = gt[3] + gt[4] * col + gt[5] * row;
}

/* Keep pixel coordinates and sums of partial bounds exactly representable as doubles. */
static const int64_t extent_grid_limit = INT64_C(1000000000000000);

static bool
_rti_extent_origin_on_grid(const double *gt,
			   const double *igt,
			   double ox,
			   double oy,
			   int64_t *col_out,
			   int64_t *row_out)
{
	double xr;
	double yr;
	double xw;
	double yw;
	int64_t col;
	int64_t row;

	/* Subtract the grid origin before applying the inverse basis. Using
	 * the inverse translation would cancel large world coordinates. */
	double dx = ox - gt[0];
	double dy = oy - gt[3];
	xr = igt[1] * dx + igt[2] * dy;
	yr = igt[4] * dx + igt[5] * dy;
	if (!isfinite(xr) || !isfinite(yr) || fabs(xr) > extent_grid_limit || fabs(yr) > extent_grid_limit)
		return false;

	col = llround(xr);
	row = llround(yr);
	if (fabs(xr - col) > 1e-3 || fabs(yr - row) > 1e-3)
		return false;

	_rti_extent_apply_gt(gt, col, row, &xw, &yw);
	/* Only roundoff in the affine transform is allowed in world units.
	 * A fixed absolute tolerance can hide a fractional pixel on fine grids. */
	if (fabs(xw - ox) > _rti_extent_roundoff(ox, gt[0], gt[1] * col, gt[2] * row) ||
	    fabs(yw - oy) > _rti_extent_roundoff(oy, gt[3], gt[4] * col, gt[5] * row))
		return false;

	if (col_out)
		*col_out = col;
	if (row_out)
		*row_out = row;
	return true;
}

static bool
_rti_extent_grid_offset(const rt_raster_extent_state *ref,
			int32_t srid,
			const double *gt,
			const double *igt,
			int64_t *col0,
			int64_t *row0,
			int *sx,
			int *sy,
			char *reason,
			size_t reason_len)
{
	double x_tol = _rti_extent_roundoff(ref->gt[1], ref->gt[4], gt[1], gt[4]);
	double y_tol = _rti_extent_roundoff(ref->gt[5], ref->gt[2], gt[5], gt[2]);
	bool x_flip = signbit(ref->gt[1]) != signbit(gt[1]) && fmax(fabs(ref->gt[1]), fabs(gt[1])) > x_tol;
	bool y_flip = signbit(ref->gt[5]) != signbit(gt[5]) && fmax(fabs(ref->gt[5]), fabs(gt[5])) > y_tol;
	bool skewed = ref->gt[2] != 0.0 || ref->gt[4] != 0.0 || gt[2] != 0.0 || gt[4] != 0.0;
	bool different_basis = ref->gt[1] != gt[1] || ref->gt[2] != gt[2] || ref->gt[4] != gt[4] || ref->gt[5] != gt[5];

	if (ref->srid != srid)
	{
		_rti_set_reason(reason, reason_len, "rasters have different SRIDs (%d and %d)", ref->srid, srid);
		return false;
	}

	if (fabs(ref->gt[2] - gt[2]) > y_tol || fabs(ref->gt[4] - gt[4]) > x_tol || (skewed && (x_flip || y_flip)))
	{
		_rti_set_reason(reason, reason_len, "rasters have different rotation or skew");
		return false;
	}

	if (fabs(fabs(ref->gt[1]) - fabs(gt[1])) > x_tol || fabs(fabs(ref->gt[5]) - fabs(gt[5])) > y_tol)
	{
		_rti_set_reason(reason, reason_len, "rasters have different pixel sizes");
		return false;
	}

	/*
	 * A small difference in pixel size can accumulate over a long offset.
	 * Check both origins so exchanging the reference tile cannot turn a
	 * misaligned pair into an aligned one.
	 */
	if (!_rti_extent_origin_on_grid(ref->gt, ref->igt, gt[0], gt[3], col0, row0) ||
	    (different_basis && !_rti_extent_origin_on_grid(gt, igt, ref->gt[0], ref->gt[3], NULL, NULL)))
	{
		_rti_set_reason(reason, reason_len, "rasters are not aligned to the reference pixel grid");
		return false;
	}

	*sx = x_flip ? -1 : 1;
	*sy = y_flip ? -1 : 1;
	return true;
}

static bool
_rti_extent_expand(rt_raster_extent_state *state,
		   int64_t c1,
		   int64_t c2,
		   int64_t r1,
		   int64_t r2,
		   char *reason,
		   size_t reason_len)
{
	if (c1 > c2)
	{
		int64_t tmp = c1;
		c1 = c2;
		c2 = tmp;
	}
	if (r1 > r2)
	{
		int64_t tmp = r1;
		r1 = r2;
		r2 = tmp;
	}

	if (c1 > state->min_col)
		c1 = state->min_col;
	if (c2 < state->max_col)
		c2 = state->max_col;
	if (r1 > state->min_row)
		r1 = state->min_row;
	if (r2 < state->max_row)
		r2 = state->max_row;

	/* Bound the span so the same limit applies whichever raster sets the origin. */
	if (c2 - c1 > extent_grid_limit || r2 - r1 > extent_grid_limit)
	{
		_rti_set_reason(reason, reason_len, "raster extent overflows grid coordinates");
		return false;
	}

	state->min_col = c1;
	state->max_col = c2;
	state->min_row = r1;
	state->max_row = r2;
	return true;
}

bool
rt_raster_extent_add(rt_raster_extent_state *state, rt_raster rast, char *reason, size_t reason_len)
{
	double gt[6];
	double igt[6];
	int32_t srid;
	int64_t w;
	int64_t h;
	int64_t col0;
	int64_t row0;
	int sx;
	int sy;

	assert(state);
	assert(rast);

	rt_raster_get_geotransform_matrix(rast, gt);
	if (!_rti_extent_check_gt(gt, igt, reason, reason_len))
		return false;

	srid = rt_raster_get_srid(rast);
	w = rt_raster_get_width(rast);
	h = rt_raster_get_height(rast);

	if (!state->initialized)
	{
		state->initialized = 1;
		state->srid = srid;
		memcpy(state->gt, gt, sizeof(state->gt));
		memcpy(state->igt, igt, sizeof(state->igt));
		state->min_col = 0;
		state->max_col = w;
		state->min_row = 0;
		state->max_row = h;
		return true;
	}

	if (!_rti_extent_grid_offset(state, srid, gt, igt, &col0, &row0, &sx, &sy, reason, reason_len))
		return false;

	return _rti_extent_expand(state, col0, col0 + sx * w, row0, row0 + sy * h, reason, reason_len);
}

bool
rt_raster_extent_merge(rt_raster_extent_state *dst, const rt_raster_extent_state *src, char *reason, size_t reason_len)
{
	int64_t col0;
	int64_t row0;
	int sx;
	int sy;

	assert(dst);
	assert(src);

	if (!_rti_extent_grid_offset(dst, src->srid, src->gt, src->igt, &col0, &row0, &sx, &sy, reason, reason_len))
		return false;

	/*
	 * Workers can start with different tiles. Express both corners in
	 * dst's grid, reversing an axis if the pixel scales have opposite
	 * signs. Each partial extent contains its origin, so its bounds and
	 * the origin offsets are each within extent_grid_limit before addition.
	 */
	return _rti_extent_expand(dst,
				  col0 + sx * src->min_col,
				  col0 + sx * src->max_col,
				  row0 + sy * src->min_row,
				  row0 + sy * src->max_row,
				  reason,
				  reason_len);
}

bool
rt_raster_extent_to_geom(const rt_raster_extent_state *state, LWGEOM **geom)
{
	POINT4D p[4] = {0};

	assert(state);
	assert(geom);

	*geom = NULL;
	const int64_t cols[] = {state->min_col, state->max_col, state->max_col, state->min_col};
	const int64_t rows[] = {state->min_row, state->min_row, state->max_row, state->max_row};
	for (uint32_t i = 0; i < 4; i++)
	{
		_rti_extent_apply_gt(state->gt, cols[i], rows[i], &p[i].x, &p[i].y);
		if (!isfinite(p[i].x) || !isfinite(p[i].y))
			return false;
	}

	/* Only a zero span in the grid can legitimately reduce the dimension.
	 * At a large world origin rounding can also collapse distinct corners. */
	if (state->min_col == state->max_col && state->min_row == state->max_row)
	{
		*geom = lwpoint_as_lwgeom(lwpoint_make2d(state->srid, p[0].x, p[0].y));
		return true;
	}

	if (state->min_col == state->max_col || state->min_row == state->max_row)
	{
		POINTARRAY *pts;
		if (p4d_same(&p[0], &p[2]))
			return false;
		pts = ptarray_construct(0, 0, 2);
		ptarray_set_point4d(pts, 0, &p[0]);
		ptarray_set_point4d(pts, 1, &p[2]);
		*geom = lwline_as_lwgeom(lwline_construct(state->srid, NULL, pts));
		return true;
	}

	/* An invertible affine transform makes all four turns nonzero and
	 * keeps them in the same direction, even on a skewed grid. */
	int turn = 0;
	for (uint32_t i = 0; i < 4; i++)
	{
		int side = lw_segment_side(
		    (const POINT2D *)&p[i], (const POINT2D *)&p[(i + 1) % 4], (const POINT2D *)&p[(i + 2) % 4]);
		if (!side || (turn && turn != side))
			return false;
		turn = side;
	}

	*geom = lwpoly_as_lwgeom(lwpoly_construct_rectangle(0, 0, &p[0], &p[1], &p[2], &p[3]));
	lwgeom_set_srid(*geom, state->srid);
	return true;
}

/******************************************************************************
* rt_raster_gdal_polygonize()
******************************************************************************/

struct rt_poly_wkb {
	double val;
	unsigned char *wkb;
	int sz;
};

struct rt_poly_wkb_state {
	struct rt_poly_wkb *items;
	int count;
};

static void
_rti_poly_wkb_cleanup(void *ptr)
{
	struct rt_poly_wkb_state *st = (struct rt_poly_wkb_state *)ptr;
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
 * Returns a set of "geomval" value, one for each group of pixel
 * sharing the same value for the provided band.
 *
 * A "geomval" value is a complex type composed of a geometry
 * in LWPOLY representation (one for each group of pixel sharing
 * the same value) and the value associated with this geometry.
 *
 * @param raster : the raster to get info from.
 * @param nband : the band to polygonize. 0-based
 * @param exclude_nodata_value : if non-zero, ignore nodata values
 * to check for pixels with value
 *
 * @return A set of "geomval" values, one for each group of pixels
 * sharing the same value for the provided band. The returned values are
 * LWPOLY geometries.
 */
rt_geomval
rt_raster_gdal_polygonize(
	rt_raster raster, int nband,
	int exclude_nodata_value,
	int *pnElements
) {
	CPLErr cplerr = CE_None;
	long j;
	OGRSFDriverH ogr_drv = NULL;
	GDALDriverH gdal_drv = NULL;
	int destroy_gdal_drv = 0;
	GDALDatasetH memdataset = NULL;
	GDALRasterBandH gdal_band = NULL;
	OGRDataSourceH memdatasource = NULL;
	rt_geomval pols = NULL;
	OGRLayerH hLayer = NULL;
	OGRFeatureH hFeature = NULL;
	OGRGeometryH hGeom = NULL;
	OGRFieldDefnH hFldDfn = NULL;
	unsigned char *wkb = NULL;
	int wkbsize = 0;
	LWGEOM *lwgeom = NULL;
	int nFeatureCount = 0;
	rt_band band = NULL;
	int iPixVal = -1;
	double dValue = 0.0;
	int iBandHasNodataValue = FALSE;
	double dBandNoData = 0.0;
	rt_pixtype pixtype = PT_END;

	uint32_t bandNums[1] = {nband};

	/* checks */
	assert(NULL != raster);
	assert(NULL != pnElements);

	RASTER_DEBUG(2, "In rt_raster_gdal_polygonize");

	*pnElements = 0;

	/*******************************
	 * Get band
	 *******************************/
	band = rt_raster_get_band(raster, nband);
	if (NULL == band) {
		rterror("Error getting band %d from raster", nband);
		return NULL;
	}
	pixtype = rt_band_get_pixtype(band);

	if (exclude_nodata_value) {

		/* band is NODATA */
		if (rt_band_get_isnodata_flag(band)) {
			RASTER_DEBUG(3, "Band is NODATA.  Returning null");
			*pnElements = 0;
			return NULL;
		}

		iBandHasNodataValue = rt_band_get_hasnodata_flag(band);
		if (iBandHasNodataValue)
			rt_band_get_nodata(band, &dBandNoData);
		else
			exclude_nodata_value = FALSE;
	}

	struct rt_poly_wkb_state wkb_local = {0};
	struct rt_poly_wkb_state *wkb_state =
	    (struct rt_poly_wkb_state *)rt_register_cleanup(&wkb_local, sizeof(wkb_local), _rti_poly_wkb_cleanup);

	/*****************************************************
	 * Convert raster to GDAL MEM dataset
	 *****************************************************/
	int excludeNodataValues[1] = {exclude_nodata_value};
	memdataset = rt_raster_to_gdal_mem(raster, NULL, bandNums, excludeNodataValues, 1, &gdal_drv, &destroy_gdal_drv);
	if (NULL == memdataset) {
		rterror("Couldn't convert raster to GDAL MEM dataset");
		return NULL;
	}

	/*****************************
	 * Register ogr mem driver
	 *****************************/
#ifdef GDAL_DCAP_RASTER
	/* in GDAL 2.0, OGRRegisterAll() is an alias to GDALAllRegister() */
	rt_util_gdal_register_all(0);
#else
	OGRRegisterAll();
#endif

	RASTER_DEBUG(3, "creating OGR MEM vector");

	/*****************************************************
	 * Create an OGR in-memory vector for layers
	 *****************************************************/
	ogr_drv = OGRGetDriverByName("Memory");
	memdatasource = OGR_Dr_CreateDataSource(ogr_drv, "", NULL);
	if (NULL == memdatasource) {
		rterror("Couldn't create a OGR Datasource to store pols");
		GDALClose(memdataset);
		if (destroy_gdal_drv) GDALDestroyDriver(gdal_drv);
		return NULL;
	}

	/* Can MEM driver create new layers? */
	if (!OGR_DS_TestCapability(memdatasource, ODsCCreateLayer)) {
		rterror("MEM driver can't create new layers, aborting");

		/* xxx jorgearevalo: what should we do now? */
		GDALClose(memdataset);
		if (destroy_gdal_drv) GDALDestroyDriver(gdal_drv);
		OGRReleaseDataSource(memdatasource);

		return NULL;
	}

	RASTER_DEBUG(3, "polygonizying GDAL MEM raster band");

	/*****************************
	 * Polygonize the raster band
	 *****************************/

	/**
	 * From GDALPolygonize function header: "Polygon features will be
	 * created on the output layer, with polygon geometries representing
	 * the polygons". So,the WKB geometry type should be "wkbPolygon"
	 **/
	hLayer = OGR_DS_CreateLayer(memdatasource, "PolygonizedLayer", NULL, wkbPolygon, NULL);

	if (NULL == hLayer) {
		rterror("Couldn't create layer to store polygons");

		GDALClose(memdataset);
		if (destroy_gdal_drv) GDALDestroyDriver(gdal_drv);
		OGRReleaseDataSource(memdatasource);

		return NULL;
	}

	/**
	 * Create a new field in the layer, to store the px value
	 */

	/* First, create a field definition to create the field */
	hFldDfn = OGR_Fld_Create("PixelValue", OFTReal);

	/* Second, create the field */
	if (OGR_L_CreateField(hLayer, hFldDfn, TRUE) != OGRERR_NONE) {
		rtwarn("Couldn't create a field in OGR Layer. The polygons generated won't be able to store the pixel value");
		iPixVal = -1;
	}
	else {
		/* Index to the new field created in the layer */
		iPixVal = 0;
	}

	/* Get GDAL raster band */
	gdal_band = GDALGetRasterBand(memdataset, 1);
	if (NULL == gdal_band) {
		GDALClose(memdataset);
		if (destroy_gdal_drv) GDALDestroyDriver(gdal_drv);
		OGR_Fld_Destroy(hFldDfn);
		OGR_DS_DeleteLayer(memdatasource, 0);
		OGRReleaseDataSource(memdatasource);
		rterror("Couldn't get GDAL band to polygonize");
		return NULL;
	}

	/*
	 * Why: We pass the shared interrupt-aware progress callback so GDAL can
	 * unwind promptly when PostgreSQL requests cancellation (#4222).
	 * Use the band's nodata mask so large/infinite nodata values are excluded
	 * before polygonizing, bypassing the broken %f string-format filter (#6010).
	 * Polygonize integer bands through GDAL's integer buffer so nearby large
	 * values do not coalesce in GDALFPolygonize's Float32 buffer (#3776).
	 */
	GDALRasterBandH mask_band = iBandHasNodataValue
	    ? GDALGetMaskBand(gdal_band)
	    : NULL;
	if (pixtype == PT_16BF || pixtype == PT_32BF || pixtype == PT_64BF)
	{
		cplerr = GDALFPolygonize(
		    gdal_band, mask_band, hLayer, iPixVal, NULL, rt_util_gdal_progress_func, (void *)"GDALFPolygonize");
	}
	else
	{
		cplerr = GDALPolygonize(
		    gdal_band, mask_band, hLayer, iPixVal, NULL, rt_util_gdal_progress_func, (void *)"GDALPolygonize");
	}

	if (cplerr != CE_None) {
		GDALClose(memdataset);
		if (destroy_gdal_drv) GDALDestroyDriver(gdal_drv);
		OGR_Fld_Destroy(hFldDfn);
		OGR_DS_DeleteLayer(memdatasource, 0);
		OGRReleaseDataSource(memdatasource);
		rterror("Could not polygonize GDAL band");
		return NULL;
	}

	/*********************************************************************
	 * Phase 1: Transform OGR layers to WKB buffers, then release all
	 * GDAL/OGR handles before lwgeom_from_wkb (which can longjmp).
	 *********************************************************************/
	nFeatureCount = OGR_L_GetFeatureCount(hLayer, TRUE);
	int srid = rt_raster_get_srid(raster);

	if (nFeatureCount < 0)
	{
		GDALClose(memdataset);
		if (destroy_gdal_drv)
			GDALDestroyDriver(gdal_drv);
		OGR_Fld_Destroy(hFldDfn);
		OGR_DS_DeleteLayer(memdatasource, 0);
		OGRReleaseDataSource(memdatasource);
		rterror("Could not count polygonized features");
		return NULL;
	}

	if (nFeatureCount > 0)
	{
		size_t wkbs_bytes = 0;
		if (!rt_util_size_mul((size_t)nFeatureCount, sizeof(*wkb_state->items), &wkbs_bytes))
		{
			GDALClose(memdataset);
			if (destroy_gdal_drv)
				GDALDestroyDriver(gdal_drv);
			OGR_Fld_Destroy(hFldDfn);
			OGR_DS_DeleteLayer(memdatasource, 0);
			OGRReleaseDataSource(memdatasource);
			rterror("Could not allocate memory for geomval set");
			return NULL;
		}
		wkb_state->items = calloc(1, wkbs_bytes);
		if (!wkb_state->items)
		{
			GDALClose(memdataset);
			if (destroy_gdal_drv)
				GDALDestroyDriver(gdal_drv);
			OGR_Fld_Destroy(hFldDfn);
			OGR_DS_DeleteLayer(memdatasource, 0);
			OGRReleaseDataSource(memdatasource);
			rterror("Could not allocate memory for geomval set");
			return NULL;
		}
	}

	RASTER_DEBUGF(3, "storing polygons (%d)", nFeatureCount);

	OGR_L_ResetReading(hLayer);
	for (j = 0; j < nFeatureCount; j++)
	{
		hFeature = OGR_L_GetNextFeature(hLayer);
		if (!hFeature)
			break;

		dValue = OGR_F_GetFieldAsDouble(hFeature, iPixVal);
		hGeom = OGR_F_GetGeometryRef(hFeature);
		if (!hGeom)
		{
			OGR_F_Destroy(hFeature);
			_rti_poly_wkb_cleanup(wkb_state);
			GDALClose(memdataset);
			if (destroy_gdal_drv)
				GDALDestroyDriver(gdal_drv);
			OGR_Fld_Destroy(hFldDfn);
			OGR_DS_DeleteLayer(memdatasource, 0);
			OGRReleaseDataSource(memdatasource);
			rterror("Could not extract geometry from OGR feature");
			return NULL;
		}

		wkbsize = OGR_G_WkbSize(hGeom);
		wkb = malloc((size_t)(wkbsize > 0 ? wkbsize : 1));
		if (wkb == NULL)
		{
			OGR_F_Destroy(hFeature);
			_rti_poly_wkb_cleanup(wkb_state);
			GDALClose(memdataset);
			if (destroy_gdal_drv)
				GDALDestroyDriver(gdal_drv);
			OGR_Fld_Destroy(hFldDfn);
			OGR_DS_DeleteLayer(memdatasource, 0);
			OGRReleaseDataSource(memdatasource);
			rterror("Could not allocate memory for WKB buffer");
			return NULL;
		}
		{
			int idx = wkb_state->count;
			wkb_state->items[idx].val = dValue;
			wkb_state->items[idx].wkb = wkb;
			wkb_state->items[idx].sz = wkbsize;
			wkb_state->count = idx + 1;
		}

		if (OGR_G_ExportToWkb(hGeom, wkbNDR, wkb) != OGRERR_NONE)
		{
			OGR_F_Destroy(hFeature);
			_rti_poly_wkb_cleanup(wkb_state);
			GDALClose(memdataset);
			if (destroy_gdal_drv)
				GDALDestroyDriver(gdal_drv);
			OGR_Fld_Destroy(hFldDfn);
			OGR_DS_DeleteLayer(memdatasource, 0);
			OGRReleaseDataSource(memdatasource);
			rterror("Could not export OGR geometry to WKB");
			return NULL;
		}

#if POSTGIS_DEBUG_LEVEL > 3
		{
			char *wkt = NULL;
			OGR_G_ExportToWkt(hGeom, &wkt);
			RASTER_DEBUGF(4, "GDAL wkt = %s", wkt);
			CPLFree(wkt);

			d_print_binary_hex("GDAL wkb", wkb, wkbsize);
		}
#endif

		OGR_F_Destroy(hFeature);
	}

	RASTER_DEBUG(3, "destroying GDAL MEM raster");
	GDALClose(memdataset);
	if (destroy_gdal_drv)
		GDALDestroyDriver(gdal_drv);

	RASTER_DEBUG(3, "destroying OGR MEM vector");
	OGR_Fld_Destroy(hFldDfn);
	OGR_DS_DeleteLayer(memdatasource, 0);
	OGRReleaseDataSource(memdatasource);

	if (wkb_state->count == 0)
	{
		_rti_poly_wkb_cleanup(wkb_state);
		*pnElements = 0;
		pols = (rt_geomval)rtalloc(sizeof(struct rt_geomval_t));
		if (NULL == pols)
			rterror("Could not allocate memory for geomval set");
		return pols;
	}

	/* Phase 2: convert WKB buffers to LWPOLY with zero live GDAL/OGR handles. */
	lwgeom_geos_init(rtinfo);

	int nout = wkb_state->count;
	pols = (rt_geomval)rtalloc((size_t)nout * sizeof(struct rt_geomval_t));
	if (NULL == pols)
	{
		_rti_poly_wkb_cleanup(wkb_state);
		rterror("Could not allocate memory for geomval set");
		return NULL;
	}

	for (int k = 0; k < nout; k++)
	{
		lwgeom = lwgeom_from_wkb(wkb_state->items[k].wkb, (size_t)wkb_state->items[k].sz, LW_PARSER_CHECK_NONE);
		if (!lwgeom)
		{
			_rti_poly_wkb_cleanup(wkb_state);
			for (int m = 0; m < k; m++)
				lwpoly_free(pols[m].geom);
			rtdealloc(pols);
			rterror("invalid wkb");
			return NULL;
		}
		free(wkb_state->items[k].wkb);
		wkb_state->items[k].wkb = NULL;

		lwgeom_set_srid(lwgeom, srid);
		pols[k].geom = lwgeom_as_lwpoly(lwgeom);

#if POSTGIS_DEBUG_LEVEL > 3
		{
			char *wkt = lwgeom_to_wkt(lwgeom, WKT_ISO, DBL_DIG, NULL);
			RASTER_DEBUGF(4, "LWGEOM wkt = %s", wkt);
			rtdealloc(wkt);

			lwvarlena_t *lwwkb = lwgeom_to_wkb_varlena(lwgeom, WKB_ISO | WKB_NDR);
			size_t lwwkbsize = LWSIZE_GET(lwwkb->size) - LWVARHDRSZ;
			if (lwwkbsize)
			{
				d_print_binary_hex("LWGEOM wkb", (const uint8_t *)lwwkb->data, lwwkbsize);
				rtdealloc(lwwkb);
			}
		}
#endif

		pols[k].val = wkb_state->items[k].val;
	}
	_rti_poly_wkb_cleanup(wkb_state);

	*pnElements = nout;
	return pols;
}

/******************************************************************************
 * rt_raster_new_from_geom()
 ******************************************************************************/

static bool
_rti_extract_ortho_rect(const LWGEOM *geom, POINT2D p[4])
{
	const LWPOLY *poly;
	const POINTARRAY *ring;
	POINT2D p4;
	double dx[4], dy[4], len[4];
	double max_len = 0.0;

	if (geom->type != POLYGONTYPE)
		return false;

	poly = lwgeom_as_lwpoly(geom);
	if (!poly || poly->nrings != 1 || !poly->rings[0] || poly->rings[0]->npoints != 5)
		return false;

	ring = poly->rings[0];
	for (int i = 0; i < 4; i++)
	{
		getPoint2d_p(ring, i, &p[i]);
		if (!isfinite(p[i].x) || !isfinite(p[i].y))
			return false;
	}
	getPoint2d_p(ring, 4, &p4);
	if (!isfinite(p4.x) || !isfinite(p4.y))
		return false;

	for (int i = 0; i < 4; i++)
	{
		int next = (i + 1) % 4;
		dx[i] = p[next].x - p[i].x;
		dy[i] = p[next].y - p[i].y;
		len[i] = hypot(dx[i], dy[i]);
		if (!isfinite(len[i]) || len[i] <= 0.0)
			return false;
		if (len[i] > max_len)
			max_len = len[i];
	}

	if (hypot(p4.x - p[0].x, p4.y - p[0].y) > 1e-9 * max_len)
		return false;
	if (fabs(len[0] - len[2]) > 1e-7 * max_len || fabs(len[1] - len[3]) > 1e-7 * max_len)
		return false;
	/* Three right angles with equal opposite sides guarantee a rectangle. */
	for (int i = 0; i < 3; i++)
	{
		int next = (i + 1) % 4;
		if (fabs(dx[i] * dx[next] + dy[i] * dy[next]) > 1e-7 * len[i] * len[next])
			return false;
	}

	return true;
}

static int
_rti_oriented_rect_corners(const LWGEOM *geom, POINT2D p[4])
{
	GEOSContextHandle_t ctx;
	GEOSGeometry *g_in;
	GEOSGeometry *g_rect;
	int g_type;
	LWGEOM *rect_geom;
	const LWPOLY *poly;
	const POINTARRAY *ring;

	if (_rti_extract_ortho_rect(geom, p))
		return 1;

	lwgeom_geos_init(rtinfo);
	ctx = lwgeom_geos_context();
	g_in = LWGEOM2GEOS(geom, 0);
	if (!g_in)
	{
		rterror("rt_raster_new_from_geom: Could not convert geometry to GEOS");
		return -1;
	}

	g_rect = GEOSMinimumRotatedRectangle_r(ctx, g_in);
	GEOSGeom_destroy_r(ctx, g_in);
	if (!g_rect)
	{
		rterror("rt_raster_new_from_geom: Could not compute oriented envelope");
		return -1;
	}

	g_type = GEOSGeomTypeId_r(ctx, g_rect);
	if (g_type != GEOS_POLYGON)
	{
		GEOSGeom_destroy_r(ctx, g_rect);
		return 0;
	}

	rect_geom = GEOS2LWGEOM(g_rect, 0);
	GEOSGeom_destroy_r(ctx, g_rect);
	if (!rect_geom)
	{
		rterror("rt_raster_new_from_geom: Could not convert oriented envelope from GEOS");
		return -1;
	}

	poly = lwgeom_as_lwpoly(rect_geom);
	if (!poly || poly->nrings < 1 || !poly->rings[0] || poly->rings[0]->npoints != 5)
	{
		lwgeom_free(rect_geom);
		return 0;
	}

	ring = poly->rings[0];
	for (int i = 0; i < 4; i++)
	{
		getPoint2d_p(ring, i, &p[i]);
		if (!isfinite(p[i].x) || !isfinite(p[i].y))
		{
			lwgeom_free(rect_geom);
			rterror("rt_raster_new_from_geom: Non-finite coordinate in oriented envelope");
			return -1;
		}
	}
	lwgeom_free(rect_geom);
	return 1;
}

static rt_raster
_rti_empty_raster_with_transform(double ipx,
				 double ipy,
				 double scalex,
				 double scaley,
				 double skewx,
				 double skewy,
				 int32_t srid)
{
	rt_raster raster = rt_raster_new(0, 0);
	if (!raster)
		return NULL;
	rt_raster_set_scale(raster, scalex == 0.0 ? 0.0 : scalex, scaley == 0.0 ? 0.0 : scaley);
	rt_raster_set_skews(raster, skewx == 0.0 ? 0.0 : skewx, skewy == 0.0 ? 0.0 : skewy);
	rt_raster_set_offsets(raster, ipx == 0.0 ? 0.0 : ipx, ipy == 0.0 ? 0.0 : ipy);
	rt_raster_set_srid(raster, srid);
	return raster;
}

rt_raster
rt_raster_new_from_geom(const LWGEOM *geom, double px, double py, int32_t srid)
{
	POINT2D p[4];
	int rc;
	double dx0, dy0, l0, dx1, dy1, l1;
	double ux, uy, vx, vy;
	double ox, oy, min_u = 0.0, max_u = 0.0, min_v = 0.0, max_v = 0.0;
	double len_u, len_v, raw_w, raw_h;
	double scalex, scaley, skewx, skewy, ipx, ipy;
	uint32_t width, height;
	rt_raster raster;

	if (!geom)
	{
		rterror("rt_raster_new_from_geom: Geometry must not be NULL");
		return NULL;
	}
	if (!isfinite(px) || !isfinite(py) || px <= 0.0 || py <= 0.0)
	{
		rterror("rt_raster_new_from_geom: Pixel sizes must be finite and positive");
		return NULL;
	}

	if (lwgeom_is_empty(geom))
		return _rti_empty_raster_with_transform(0.0, 0.0, px, -py, 0.0, 0.0, srid);

	rc = _rti_oriented_rect_corners(geom, p);
	if (rc < 0)
		return NULL;
	if (rc == 0)
		return _rti_empty_raster_with_transform(0.0, 0.0, px, -py, 0.0, 0.0, srid);

	dx0 = p[1].x - p[0].x;
	dy0 = p[1].y - p[0].y;
	l0 = hypot(dx0, dy0);
	dx1 = p[2].x - p[1].x;
	dy1 = p[2].y - p[1].y;
	l1 = hypot(dx1, dy1);
	if (!isfinite(l0) || !isfinite(l1) || l0 <= 0.0 || l1 <= 0.0)
		return _rti_empty_raster_with_transform(0.0, 0.0, px, -py, 0.0, 0.0, srid);

	/* Prefer the longer edge; for near-squares prefer the edge closer to +X. */
	if (fabs(l0 - l1) <= 1e-9 * fmax(l0, l1))
	{
		if (fabs(dx1) / l1 > fabs(dx0) / l0)
		{
			ux = dx1 / l1;
			uy = dy1 / l1;
		}
		else
		{
			ux = dx0 / l0;
			uy = dy0 / l0;
		}
	}
	else if (l1 > l0)
	{
		ux = dx1 / l1;
		uy = dy1 / l1;
	}
	else
	{
		ux = dx0 / l0;
		uy = dy0 / l0;
	}

	/* Keep image right-side up: column axis points into the right half-plane. */
	if (ux < -1e-12 || (fabs(ux) <= 1e-12 && uy < 0.0))
	{
		ux = -ux;
		uy = -uy;
	}
	if (fabs(ux) <= 1e-15)
		ux = 0.0;
	if (fabs(uy) <= 1e-15)
		uy = 0.0;

	/* Downward image axis gives determinant ux*vy - uy*vx = -1 (matches north-up). */
	vx = uy;
	vy = -ux;

	/* Subtract p[0] before projecting to avoid cancellation in large CRS coordinates. */
	ox = p[0].x;
	oy = p[0].y;
	for (int i = 1; i < 4; i++)
	{
		double dx = p[i].x - ox;
		double dy = p[i].y - oy;
		double cu = dx * ux + dy * uy;
		double cv = dx * vx + dy * vy;
		if (cu < min_u)
			min_u = cu;
		if (cu > max_u)
			max_u = cu;
		if (cv < min_v)
			min_v = cv;
		if (cv > max_v)
			max_v = cv;
	}

	len_u = max_u - min_u;
	len_v = max_v - min_v;
	raw_w = floor(len_u / px);
	raw_h = floor(len_v / py);
	if (!isfinite(raw_w) || !isfinite(raw_h) || raw_w > 65535.0 || raw_h > 65535.0)
	{
		rterror("Dimensions requested exceed the maximum (65535 x 65535) permitted for a raster");
		return NULL;
	}

	scalex = px * ux;
	skewy = px * uy;
	skewx = py * vx;
	scaley = py * vy;

	if (raw_w < 1.0 || raw_h < 1.0)
	{
		ipx = ox + min_u * ux + min_v * vx;
		ipy = oy + min_u * uy + min_v * vy;
		return _rti_empty_raster_with_transform(ipx, ipy, scalex, scaley, skewx, skewy, srid);
	}

	width = (uint32_t)raw_w;
	height = (uint32_t)raw_h;
	/* Center the floored pixel grid symmetrically inside [min_u, max_u] x [min_v, max_v]. */
	double u0 = min_u + 0.5 * (len_u - (double)width * px);
	double v0 = min_v + 0.5 * (len_v - (double)height * py);
	ipx = ox + u0 * ux + v0 * vx;
	ipy = oy + u0 * uy + v0 * vy;

	raster = rt_raster_new(width, height);
	if (!raster)
		return NULL;

	rt_raster_set_scale(raster, scalex == 0.0 ? 0.0 : scalex, scaley == 0.0 ? 0.0 : scaley);
	rt_raster_set_skews(raster, skewx == 0.0 ? 0.0 : skewx, skewy == 0.0 ? 0.0 : skewy);
	rt_raster_set_offsets(raster, ipx == 0.0 ? 0.0 : ipx, ipy == 0.0 ? 0.0 : ipy);
	rt_raster_set_srid(raster, srid);
	return raster;
}

/******************************************************************************
 * rt_raster_raster_to_world() / rt_raster_world_to_raster()
 ******************************************************************************/

typedef struct {
	double gt[6];
	double inv[4];
	bool inverse;
} rt_geom_gt_xform;

static bool
_rti_geom_gt_prepare(rt_raster raster, bool inverse, rt_geom_gt_xform *xform, char *reason, size_t reason_len)
{
	double a, b, d, e, m;
	double na, nb, nd, ne, ndet, nmag;

	rt_raster_get_geotransform_matrix(raster, xform->gt);
	for (uint32_t i = 0; i < 6; i++)
	{
		if (!isfinite(xform->gt[i]))
		{
			_rti_set_reason(reason, reason_len, "Raster has a non-finite geotransform");
			return false;
		}
	}

	a = xform->gt[1];
	b = xform->gt[2];
	d = xform->gt[4];
	e = xform->gt[5];
	/* Normalize by max entry before computing determinant to prevent subnormal underflow. */
	m = fmax(fmax(fabs(a), fabs(b)), fmax(fabs(d), fabs(e)));
	if (!isfinite(m) || m == 0.0)
	{
		_rti_set_reason(reason, reason_len, "Raster has a singular geotransform");
		return false;
	}

	na = a / m;
	nb = b / m;
	nd = d / m;
	ne = e / m;
	ndet = na * ne - nb * nd;
	nmag = fabs(na * ne) + fabs(nb * nd);
	if (!isfinite(ndet) || !isfinite(nmag) || ndet == 0.0 || fabs(ndet) <= 1e-14 * nmag)
	{
		_rti_set_reason(reason, reason_len, "Raster has a singular geotransform");
		return false;
	}

	xform->inverse = inverse;
	if (inverse)
	{
		xform->inv[0] = (ne / ndet) / m;
		xform->inv[1] = (-nb / ndet) / m;
		xform->inv[2] = (-nd / ndet) / m;
		xform->inv[3] = (na / ndet) / m;
		for (uint32_t i = 0; i < 4; i++)
		{
			if (!isfinite(xform->inv[i]))
			{
				_rti_set_reason(reason, reason_len, "Raster has a singular geotransform");
				return false;
			}
		}
	}

	return true;
}

static bool
_rti_gt_is_similarity(const double gt[6])
{
	double a = gt[1];
	double b = gt[2];
	double d = gt[4];
	double e = gt[5];
	double m = fmax(fmax(fabs(a), fabs(b)), fmax(fabs(d), fabs(e)));
	double na, nb, nd, ne;
	double len0_sq, len1_sq, scale2, tol;

	if (!isfinite(m) || m == 0.0)
		return false;

	na = a / m;
	nb = b / m;
	nd = d / m;
	ne = e / m;

	len0_sq = na * na + nd * nd;
	len1_sq = nb * nb + ne * ne;
	scale2 = fmax(len0_sq, len1_sq);
	tol = 64.0 * DBL_EPSILON * scale2;

	return fabs(na * nb + nd * ne) <= tol && fabs(len0_sq - len1_sq) <= tol;
}

static bool
_rti_geom_has_circular_arc(const LWGEOM *geom)
{
	if (!geom)
		return false;

	switch (geom->type)
	{
	case CIRCSTRINGTYPE:
		return !lwgeom_is_empty(geom);
	case NURBSCURVETYPE:
		return false;
	case CURVEPOLYTYPE: {
		const LWCURVEPOLY *cpoly = (const LWCURVEPOLY *)geom;
		for (uint32_t i = 0; i < cpoly->nrings; i++)
		{
			if (_rti_geom_has_circular_arc(cpoly->rings[i]))
				return true;
		}
		return false;
	}
	default:
		if (lwgeom_is_collection(geom))
		{
			const LWCOLLECTION *col = (const LWCOLLECTION *)geom;
			for (uint32_t i = 0; i < col->ngeoms; i++)
			{
				if (_rti_geom_has_circular_arc(col->geoms[i]))
					return true;
			}
		}
		return false;
	}
}

static void
_rti_geom_transform_ptarray(POINTARRAY *pa, const rt_geom_gt_xform *xform)
{
	if (!pa)
		return;

	if (xform->inverse)
	{
		for (uint32_t i = 0; i < pa->npoints; i++)
		{
			POINT2D *pt = (POINT2D *)getPoint_internal(pa, i);
			/* Subtract world origin before inverse linear transform to avoid cancellation. */
			double dx = pt->x - xform->gt[0];
			double dy = pt->y - xform->gt[3];
			pt->x = xform->inv[0] * dx + xform->inv[1] * dy + 1.0;
			pt->y = xform->inv[2] * dx + xform->inv[3] * dy + 1.0;
		}
	}
	else
	{
		for (uint32_t i = 0; i < pa->npoints; i++)
		{
			POINT2D *pt = (POINT2D *)getPoint_internal(pa, i);
			double dc = pt->x - 1.0;
			double dr = pt->y - 1.0;
			/* Sum local displacements before adding origin to avoid large-origin cancellation. */
			pt->x = xform->gt[0] + (xform->gt[1] * dc + xform->gt[2] * dr);
			pt->y = xform->gt[3] + (xform->gt[4] * dc + xform->gt[5] * dr);
		}
	}
}

static bool
_rti_geom_transform_lwgeom(LWGEOM *geom, const rt_geom_gt_xform *xform, char *reason, size_t reason_len)
{
	uint32_t i;

	if (!geom)
		return true;

	switch (geom->type)
	{
	case POINTTYPE:
		_rti_geom_transform_ptarray(((LWPOINT *)geom)->point, xform);
		break;
	case LINETYPE:
		_rti_geom_transform_ptarray(((LWLINE *)geom)->points, xform);
		break;
	case CIRCSTRINGTYPE:
		_rti_geom_transform_ptarray(((LWCIRCSTRING *)geom)->points, xform);
		break;
	case TRIANGLETYPE:
		_rti_geom_transform_ptarray(((LWTRIANGLE *)geom)->points, xform);
		break;
	case NURBSCURVETYPE:
		_rti_geom_transform_ptarray(((LWNURBSCURVE *)geom)->points, xform);
		break;
	case POLYGONTYPE: {
		LWPOLY *poly = (LWPOLY *)geom;
		for (i = 0; i < poly->nrings; i++)
			_rti_geom_transform_ptarray(poly->rings[i], xform);
		break;
	}
	case CURVEPOLYTYPE: {
		LWCURVEPOLY *cpoly = (LWCURVEPOLY *)geom;
		for (i = 0; i < cpoly->nrings; i++)
		{
			if (!_rti_geom_transform_lwgeom(cpoly->rings[i], xform, reason, reason_len))
				return false;
		}
		break;
	}
	default:
		if (lwgeom_is_collection(geom))
		{
			LWCOLLECTION *col = (LWCOLLECTION *)geom;
			for (i = 0; i < col->ngeoms; i++)
			{
				if (!_rti_geom_transform_lwgeom(col->geoms[i], xform, reason, reason_len))
					return false;
			}
		}
		else
		{
			_rti_set_reason(reason, reason_len, "Unsupported geometry type '%s'", lwtype_name(geom->type));
			return false;
		}
		break;
	}

	if (geom->bbox)
		lwgeom_refresh_bbox(geom);

	return true;
}

static bool
_rti_raster_transform_geom(rt_raster raster,
			   const LWGEOM *geom_in,
			   bool inverse,
			   LWGEOM **geom_out,
			   char *reason,
			   size_t reason_len)
{
	rt_geom_gt_xform xform = {0};
	int32_t rast_srid;
	int32_t geom_srid;
	int32_t out_srid;
	LWGEOM *copy;

	if (!geom_out)
		return false;
	*geom_out = NULL;

	if (!raster || !geom_in)
	{
		_rti_set_reason(reason, reason_len, "Raster and geometry must not be null");
		return false;
	}

	rast_srid = clamp_srid(rt_raster_get_srid(raster));
	geom_srid = clamp_srid(geom_in->srid);
	if (inverse)
	{
		if (rast_srid != geom_srid)
		{
			_rti_set_reason(reason, reason_len, "Raster and geometry do not have the same SRID");
			return false;
		}
		out_srid = SRID_UNKNOWN;
	}
	else
	{
		if (geom_srid != SRID_UNKNOWN)
		{
			_rti_set_reason(reason, reason_len, "Input geometry must have unknown SRID (0)");
			return false;
		}
		out_srid = rast_srid;
	}

	if (!_rti_geom_gt_prepare(raster, inverse, &xform, reason, reason_len))
		return false;

	if (_rti_geom_has_circular_arc(geom_in) && !_rti_gt_is_similarity(xform.gt))
	{
		_rti_set_reason(
		    reason,
		    reason_len,
		    "Cannot transform circular arc geometry with non-similarity raster geotransform; linearize with ST_CurveToLine");
		return false;
	}

	copy = lwgeom_clone_deep(geom_in);
	if (!copy)
	{
		_rti_set_reason(reason, reason_len, "Could not clone geometry");
		return false;
	}

	if (!_rti_geom_transform_lwgeom(copy, &xform, reason, reason_len))
	{
		lwgeom_free(copy);
		return false;
	}

	lwgeom_set_srid(copy, out_srid);
	*geom_out = copy;
	return true;
}

bool
rt_raster_raster_to_world(rt_raster raster, const LWGEOM *geom_in, LWGEOM **geom_out, char *reason, size_t reason_len)
{ return _rti_raster_transform_geom(raster, geom_in, false, geom_out, reason, reason_len); }

bool
rt_raster_world_to_raster(rt_raster raster, const LWGEOM *geom_in, LWGEOM **geom_out, char *reason, size_t reason_len)
{ return _rti_raster_transform_geom(raster, geom_in, true, geom_out, reason, reason_len); }
