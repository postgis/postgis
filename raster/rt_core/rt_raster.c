/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
 * Copyright (C) 2013 Bborie Park <dustymugs@gmail.com>
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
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

#include <limits.h>
#include <float.h>
#include <gmp.h>
#include "librtcore.h"
#include "librtcore_internal.h"

#include <math.h>

#ifndef NAN
#define NAN 0.0 / 0.0
#endif

/**
 * Construct a raster with given dimensions.
 *
 * Transform will be set to identity.
 * Will contain no bands.
 *
 * @param width : number of pixel columns
 * @param height : number of pixel rows
 *
 * @return an rt_raster or NULL if out of memory
 */
rt_raster
rt_raster_new(uint32_t width, uint32_t height)
{
	rt_raster ret = NULL;

	ret = (rt_raster)rtalloc(sizeof(struct rt_raster_t));
	if (!ret)
	{
		rterror("Out of virtual memory creating an rt_raster");
		return NULL;
	}

	RASTER_DEBUGF(3, "Created rt_raster @ %p", ret);

	if (width > 65535 || height > 65535)
	{
		rterror("Dimensions requested exceed the maximum (65535 x 65535) permitted for a raster");
		rt_raster_destroy(ret);
		return NULL;
	}

	ret->width = width;
	ret->height = height;
	ret->scaleX = 1;
	ret->scaleY = -1;
	ret->ipX = 0.0;
	ret->ipY = 0.0;
	ret->skewX = 0.0;
	ret->skewY = 0.0;
	ret->srid = SRID_UNKNOWN;

	ret->numBands = 0;
	ret->bands = NULL;

	return ret;
}

void
rt_raster_destroy(rt_raster raster)
{
	if (raster == NULL)
		return;

	RASTER_DEBUGF(3, "Destroying rt_raster @ %p", raster);

	if (raster->bands)
		rtdealloc(raster->bands);

	rtdealloc(raster);
}

static void
_rt_raster_geotransform_warn_offline_band(rt_raster raster)
{
	int numband = 0;
	int i = 0;
	rt_band band = NULL;

	if (raster == NULL)
		return;

	numband = rt_raster_get_num_bands(raster);
	if (numband < 1)
		return;

	for (i = 0; i < numband; i++)
	{
		band = rt_raster_get_band(raster, i);
		if (NULL == band)
			continue;

		if (!rt_band_is_offline(band))
			continue;

		rtwarn(
		    "Changes made to raster geotransform matrix may affect out-db band data. Returned band data may be incorrect");
		break;
	}
}

uint16_t
rt_raster_get_width(rt_raster raster)
{

	assert(NULL != raster);

	return raster->width;
}

uint16_t
rt_raster_get_height(rt_raster raster)
{

	assert(NULL != raster);

	return raster->height;
}

void
rt_raster_set_scale(rt_raster raster, double scaleX, double scaleY)
{
	assert(NULL != raster);

	raster->scaleX = scaleX;
	raster->scaleY = scaleY;

	_rt_raster_geotransform_warn_offline_band(raster);
}

double
rt_raster_get_x_scale(rt_raster raster)
{

	assert(NULL != raster);

	return raster->scaleX;
}

double
rt_raster_get_y_scale(rt_raster raster)
{

	assert(NULL != raster);

	return raster->scaleY;
}

void
rt_raster_set_skews(rt_raster raster, double skewX, double skewY)
{
	assert(NULL != raster);

	raster->skewX = skewX;
	raster->skewY = skewY;

	_rt_raster_geotransform_warn_offline_band(raster);
}

double
rt_raster_get_x_skew(rt_raster raster)
{

	assert(NULL != raster);

	return raster->skewX;
}

double
rt_raster_get_y_skew(rt_raster raster)
{

	assert(NULL != raster);

	return raster->skewY;
}

void
rt_raster_set_offsets(rt_raster raster, double x, double y)
{

	assert(NULL != raster);

	raster->ipX = x;
	raster->ipY = y;

	_rt_raster_geotransform_warn_offline_band(raster);
}

double
rt_raster_get_x_offset(rt_raster raster)
{

	assert(NULL != raster);

	return raster->ipX;
}

double
rt_raster_get_y_offset(rt_raster raster)
{

	assert(NULL != raster);

	return raster->ipY;
}

void
rt_raster_get_phys_params(rt_raster rast, double *i_mag, double *j_mag, double *theta_i, double *theta_ij)
{
	double o11, o12, o21, o22; /* geotransform coefficients */

	if (rast == NULL)
		return;
	if ((i_mag == NULL) || (j_mag == NULL) || (theta_i == NULL) || (theta_ij == NULL))
		return;

	/* retrieve coefficients from raster */
	o11 = rt_raster_get_x_scale(rast);
	o12 = rt_raster_get_x_skew(rast);
	o21 = rt_raster_get_y_skew(rast);
	o22 = rt_raster_get_y_scale(rast);

	rt_raster_calc_phys_params(o11, o12, o21, o22, i_mag, j_mag, theta_i, theta_ij);
}

void
rt_raster_calc_phys_params(double xscale,
			   double xskew,
			   double yskew,
			   double yscale,
			   double *i_mag,
			   double *j_mag,
			   double *theta_i,
			   double *theta_ij)

{
	double theta_test;

	if ((i_mag == NULL) || (j_mag == NULL) || (theta_i == NULL) || (theta_ij == NULL))
		return;

	/* pixel size in the i direction */
	*i_mag = sqrt(xscale * xscale + yskew * yskew);

	/* pixel size in the j direction */
	*j_mag = sqrt(xskew * xskew + yscale * yscale);

	/* Rotation
	 * ========
	 * Two steps:
	 * 1] calculate the magnitude of the angle between the x axis and
	 *     the i basis vector.
	 * 2] Calculate the sign of theta_i based on the angle between the y axis
	 *     and the i basis vector.
	 */
	*theta_i = acos(xscale / (*i_mag));  /* magnitude */
	theta_test = acos(yskew / (*i_mag)); /* sign */
	if (theta_test < M_PI_2)
	{
		*theta_i = -(*theta_i);
	}

	/* Angular separation of basis vectors
	 * ===================================
	 * Two steps:
	 * 1] calculate the magnitude of the angle between the j basis vector and
	 *     the i basis vector.
	 * 2] Calculate the sign of theta_ij based on the angle between the
	 *    perpendicular of the i basis vector and the j basis vector.
	 */
	*theta_ij = acos(((xscale * xskew) + (yskew * yscale)) / ((*i_mag) * (*j_mag)));
	theta_test = acos(((-yskew * xskew) + (xscale * yscale)) / ((*i_mag) * (*j_mag)));
	if (theta_test > M_PI_2)
	{
		*theta_ij = -(*theta_ij);
	}
}

void
rt_raster_set_phys_params(rt_raster rast, double i_mag, double j_mag, double theta_i, double theta_ij)
{
	double o11, o12, o21, o22; /* calculated geotransform coefficients */
	int success;

	if (rast == NULL)
		return;

	success = rt_raster_calc_gt_coeff(i_mag, j_mag, theta_i, theta_ij, &o11, &o12, &o21, &o22);

	if (success)
	{
		rt_raster_set_scale(rast, o11, o22);
		rt_raster_set_skews(rast, o12, o21);
	}
}

int
rt_raster_calc_gt_coeff(double i_mag,
			double j_mag,
			double theta_i,
			double theta_ij,
			double *xscale,
			double *xskew,
			double *yskew,
			double *yscale)
{
	double f;        /* reflection flag 1.0 or -1.0 */
	double k_i;      /* shearing coefficient */
	double s_i, s_j; /* scaling coefficients */
	double cos_theta_i, sin_theta_i;

	if ((xscale == NULL) || (xskew == NULL) || (yskew == NULL) || (yscale == NULL))
	{
		return 0;
	}

	if ((theta_ij == 0.0) || (theta_ij == M_PI))
	{
		return 0;
	}

	/* Reflection across the i axis */
	f = 1.0;
	if (theta_ij < 0)
	{
		f = -1.0;
	}

	/* scaling along i axis */
	s_i = i_mag;

	/* shearing parallel to i axis */
	k_i = tan(f * M_PI_2 - theta_ij);

	/* scaling along j axis */
	s_j = j_mag / (sqrt(k_i * k_i + 1));

	/* putting it altogether */
	cos_theta_i = cos(theta_i);
	sin_theta_i = sin(theta_i);
	*xscale = s_i * cos_theta_i;
	*xskew = k_i * s_j * f * cos_theta_i + s_j * f * sin_theta_i;
	*yskew = -s_i * sin_theta_i;
	*yscale = -k_i * s_j * f * sin_theta_i + s_j * f * cos_theta_i;
	return 1;
}

int32_t
rt_raster_get_srid(rt_raster raster)
{
	assert(NULL != raster);

	return clamp_srid(raster->srid);
}

void
rt_raster_set_srid(rt_raster raster, int32_t srid)
{
	assert(NULL != raster);

	raster->srid = clamp_srid(srid);

	_rt_raster_geotransform_warn_offline_band(raster);
}

uint16_t
rt_raster_get_num_bands(rt_raster raster)
{

	assert(NULL != raster);

	return raster->numBands;
}

rt_band
rt_raster_get_band(rt_raster raster, int n)
{
	assert(NULL != raster);

	if (n >= raster->numBands || n < 0)
		return NULL;

	return raster->bands[n];
}

/******************************************************************************
 * rt_raster_add_band()
 ******************************************************************************/

/**
 * Add band data to a raster.
 *
 * @param raster : the raster to add a band to
 * @param band : the band to add, ownership left to caller.
 *               Band dimensions are required to match with raster ones.
 * @param index : the position where to insert the new band (0 based)
 *
 * @return identifier (position) for the just-added raster, or -1 on error
 */
int
rt_raster_add_band(rt_raster raster, rt_band band, int index)
{
	rt_band *oldbands = NULL;
	rt_band oldband = NULL;
	rt_band tmpband = NULL;
	uint16_t i = 0;

	assert(NULL != raster);
	assert(NULL != band);

	RASTER_DEBUGF(3, "Adding band %p to raster %p", band, raster);

	if (band->width != raster->width || band->height != raster->height)
	{
		rterror("Can't add a %dx%d band to a %dx%d raster",
			band->width,
			band->height,
			raster->width,
			raster->height);
		return -1;
	}

	if (index > raster->numBands)
		index = raster->numBands;

	if (index < 0)
		index = 0;

	oldbands = raster->bands;

	RASTER_DEBUGF(3, "Oldbands at %p", oldbands);

	raster->bands = (rt_band *)rtrealloc(raster->bands, sizeof(rt_band) * (raster->numBands + 1));

	RASTER_DEBUG(3, "Checking bands");

	if (NULL == raster->bands)
	{
		rterror(
		    "Out of virtual memory "
		    "reallocating band pointers");
		raster->bands = oldbands;
		return -1;
	}

	RASTER_DEBUGF(4, "realloc returned %p", raster->bands);

	for (i = 0; i <= raster->numBands; ++i)
	{
		if (i == index)
		{
			oldband = raster->bands[i];
			raster->bands[i] = band;
		}
		else if (i > index)
		{
			tmpband = raster->bands[i];
			raster->bands[i] = oldband;
			oldband = tmpband;
		}
	}

	band->raster = raster;

	raster->numBands++;

	RASTER_DEBUGF(4, "Raster now has %d bands", raster->numBands);

	return index;
}

/******************************************************************************
 * rt_raster_generate_new_band()
 ******************************************************************************/

/**
 * Generate a new inline band and add it to a raster.
 * Memory is allocated in this function for band data.
 *
 * @param raster : the raster to add a band to
 * @param pixtype : the pixel type for the new band
 * @param initialvalue : initial value for pixels
 * @param hasnodata : indicates if the band has a nodata value
 * @param nodatavalue : nodata value for the new band
 * @param index : position to add the new band in the raster
 *
 * @return identifier (position) for the just-added raster, or -1 on error
 */
int
rt_raster_generate_new_band(rt_raster raster,
			    rt_pixtype pixtype,
			    double initialvalue,
			    uint32_t hasnodata,
			    double nodatavalue,
			    int index)
{
	rt_band band = NULL;
	uint16_t width = 0;
	uint16_t height = 0;
	size_t datasize = 0;
	int oldnumbands = 0;
	int numbands = 0;
	void *mem = NULL;

	assert(NULL != raster);

	/* Make sure index is in a valid range */
	oldnumbands = rt_raster_get_num_bands(raster);
	if (index < 0)
		index = 0;
	else if (index > oldnumbands + 1)
		index = oldnumbands + 1;

	/* Determine size of memory block to allocate and allocate it */
	width = rt_raster_get_width(raster);
	height = rt_raster_get_height(raster);
	int pixbytes = rt_pixtype_size_for(__func__, pixtype);
	/*
	 * Keep this historical cap even when size_t can represent a larger
	 * allocation.  Raster serialization stores the byte count in uint32_t,
	 * so allowing a larger band here only defers rejection to a later path.
	 */
	if (!rt_band_data_size(__func__, width, height, pixbytes, UINT32_MAX, &datasize))
		return -1;

	mem = rtalloc(datasize);
	if (!mem)
	{
		rterror("Could not allocate memory for band");
		return -1;
	}

	band = rt_band_new_inline(width, height, pixtype, hasnodata, nodatavalue, mem);
	if (!band)
	{
		rterror("Could not add band to raster. Aborting");
		rtdealloc(mem);
		return -1;
	}

	rt_band_init_value(band, initialvalue);

	rt_band_set_ownsdata_flag(band, 1); /* we DO own this data!!! */
	index = rt_raster_add_band(raster, band, index);
	numbands = rt_raster_get_num_bands(raster);
	if (numbands == oldnumbands || index == -1)
	{
		rt_band_destroy(band);
		rterror("Could not add band to raster. Aborting");
		return -1;
	}

	/* set isnodata if hasnodata = TRUE and initial value = nodatavalue */
	if (hasnodata && FLT_EQ(initialvalue, nodatavalue))
		rt_band_set_isnodata_flag(band, 1);

	return index;
}

/* Scalar callers depend on the historical near-zero shortcut in
 * rt_band_init_value. Array masks need the actual marker in every missing
 * pixel, including small floating values and infinities from raster WKB. */
int
rt_raster_generate_nodata_band(rt_raster raster, rt_pixtype pixtype, double nodata, int index)
{
	bool floating = pixtype == PT_16BF || pixtype == PT_32BF || pixtype == PT_64BF;
	bool exact = floating && (isinf(nodata) || FLT_EQ(nodata, 0.0));
	double initial = exact ? 0.0 : nodata;

	index = rt_raster_generate_new_band(raster, pixtype, initial, true, initial, index);
	if (index < 0 || !exact || (nodata == 0.0 && !signbit(nodata)))
		return index;

	/* These values are in range for every floating type. Narrow once,
	 * without clamping an infinity to the largest finite value. */
	rt_band band = rt_raster_get_band(raster, index);
	size_t count = (size_t)band->width * band->height;
	if (pixtype == PT_16BF)
	{
		uint16_t *pixels = band->data.mem;
		uint16_t marker = rt_util_float_to_float16((float)nodata);
		band->nodataval = rt_util_float16_to_float(marker);
		for (size_t i = 0; i < count; i++)
			pixels[i] = marker;
	}
	else if (pixtype == PT_32BF)
	{
		float *pixels = band->data.mem;
		float marker = (float)nodata;
		band->nodataval = marker;
		for (size_t i = 0; i < count; i++)
			pixels[i] = marker;
	}
	else
	{
		double *pixels = band->data.mem;
		band->nodataval = nodata;
		for (size_t i = 0; i < count; i++)
			pixels[i] = nodata;
	}

	return index;
}

/**
 * Get 6-element array of raster inverse geotransform matrix
 *
 * @param raster : the raster to get matrix of
 * @param gt : optional input parameter, 6-element geotransform matrix
 * @param igt : output parameter, 6-element inverse geotransform matrix
 *
 * @return true if success, false if error
 */
bool
rt_raster_get_inverse_geotransform_matrix(rt_raster raster, double *gt, double *igt)
{
	double _gt[6] = {0};

	assert((raster != NULL || gt != NULL));
	assert(igt != NULL);

	if (gt == NULL)
		rt_raster_get_geotransform_matrix(raster, _gt);
	else
		memcpy(_gt, gt, sizeof(double) * 6);

	if (!GDALInvGeoTransform(_gt, igt))
	{
		rterror("Could not compute inverse geotransform matrix");
		return false;
	}

	return true;
}

/**
 * Get 6-element array of raster geotransform matrix
 *
 * @param raster : the raster to get matrix of
 * @param gt : output parameter, 6-element geotransform matrix
 *
 */
void
rt_raster_get_geotransform_matrix(rt_raster raster, double *gt)
{
	assert(NULL != raster);
	assert(NULL != gt);

	gt[0] = raster->ipX;
	gt[1] = raster->scaleX;
	gt[2] = raster->skewX;
	gt[3] = raster->ipY;
	gt[4] = raster->skewY;
	gt[5] = raster->scaleY;
}

/**
 * Set raster's geotransform using 6-element array
 *
 * @param raster : the raster to set matrix of
 * @param gt : input parameter, 6-element geotransform matrix
 *
 */
void
rt_raster_set_geotransform_matrix(rt_raster raster, double *gt)
{
	assert(NULL != raster);
	assert(NULL != gt);

	raster->ipX = gt[0];
	raster->scaleX = gt[1];
	raster->skewX = gt[2];
	raster->ipY = gt[3];
	raster->skewY = gt[4];
	raster->scaleY = gt[5];

	_rt_raster_geotransform_warn_offline_band(raster);
}

/**
 * Convert an xr, yr raster point to an xw, yw point on map
 *
 * @param raster : the raster to get info from
 * @param xr : the pixel's column
 * @param yr : the pixel's row
 * @param xw : output parameter, X ordinate of the geographical point
 * @param yw : output parameter, Y ordinate of the geographical point
 * @param gt : input/output parameter, 3x2 geotransform matrix
 *
 * @return true if success, false if error
 */
bool
rt_raster_cell_to_geopoint(rt_raster raster, double xr, double yr, double *xw, double *yw, double *gt)
{
	double _gt[6] = {0};

	assert(NULL != raster);
	assert(NULL != xw && NULL != yw);

	if (NULL != gt)
		memcpy(_gt, gt, sizeof(double) * 6);

	/* scale of matrix is not set */
	if (FLT_EQ(_gt[1], 0.0) || FLT_EQ(_gt[5], 0.0))
	{
		rt_raster_get_geotransform_matrix(raster, _gt);
	}

	RASTER_DEBUGF(4, "gt = (%f, %f, %f, %f, %f, %f)", _gt[0], _gt[1], _gt[2], _gt[3], _gt[4], _gt[5]);

	GDALApplyGeoTransform(_gt, xr, yr, xw, yw);
	RASTER_DEBUGF(4, "GDALApplyGeoTransform (c -> g) for (%f, %f) = (%f, %f)", xr, yr, *xw, *yw);

	return true;
}

/**
 * Convert an xw,yw map point to a xr,yr cell coordinate
 *
 * @param raster : the raster to get info from
 * @param xw : X ordinate of the geographical point
 * @param yw : Y ordinate of the geographical point
 * @param xr : output parameter, the pixel's column
 * @param yr : output parameter, the pixel's row
 * @param igt : input/output parameter, inverse geotransform matrix
 *
 * @return true if success, false if error
 */
bool
rt_raster_geopoint_to_cell(rt_raster raster, double xw, double yw, double *xr, double *yr, double *igt)
{
	double rnd = 0;

	if (!rt_raster_geopoint_to_rasterpoint(raster, xw, yw, xr, yr, igt))
		return false;

	rnd = ROUND(*xr, 0);
	if (FLT_EQ(rnd, *xr))
		*xr = rnd;
	else
		*xr = floor(*xr);

	rnd = ROUND(*yr, 0);
	if (FLT_EQ(rnd, *yr))
		*yr = rnd;
	else
		*yr = floor(*yr);

	RASTER_DEBUGF(4, "Corrected GDALApplyGeoTransform (g -> c) for (%f, %f) = (%f, %f)", xw, yw, *xr, *yr);

	return true;
}

/**
 * Convert an xw,yw map point to a xr,yr raster point
 *
 * @param raster : the raster to get info from
 * @param xw : X ordinate of the geographical point
 * @param yw : Y ordinate of the geographical point
 * @param xr : output parameter, the x ordinate in raster space
 * @param yr : output parameter, the y ordinate in raster space
 * @param igt : input/output parameter, inverse geotransform matrix
 *
 * @return true if success, false if error
 */
bool
rt_raster_geopoint_to_rasterpoint(rt_raster raster, double xw, double yw, double *xr, double *yr, double *igt)
{
	double _igt[6] = {0};

	assert(NULL != raster);
	assert(NULL != xr && NULL != yr);

	if (igt != NULL)
		memcpy(_igt, igt, sizeof(double) * 6);

	/* matrix is not set */
	if (FLT_EQ(_igt[0], 0.) && FLT_EQ(_igt[1], 0.) && FLT_EQ(_igt[2], 0.) && FLT_EQ(_igt[3], 0.) &&
	    FLT_EQ(_igt[4], 0.) && FLT_EQ(_igt[5], 0.))
	{
		if (!rt_raster_get_inverse_geotransform_matrix(raster, NULL, _igt))
		{
			rterror("Could not get inverse geotransform matrix");
			return false;
		}
	}

	GDALApplyGeoTransform(_igt, xw, yw, xr, yr);
	RASTER_DEBUGF(4, "GDALApplyGeoTransform (g -> c) for (%f, %f) = (%f, %f)", xw, yw, *xr, *yr);

	return true;
}

bool
rt_tile_origin_cell(const double gt[6], const double origin[2], double cell[2])
{
	/* Invert the linear part and subtract the translation first to avoid
	 * cancellation between large terms in the inverse transform. */
	double linear[6] = {0, gt[1], gt[2], 0, gt[4], gt[5]};
	double inverse[6];
	if (!GDALInvGeoTransform(linear, inverse))
	{
		rterror("Could not invert raster geotransform for tile origin");
		return false;
	}

	GDALApplyGeoTransform(inverse, origin[0] - gt[0], origin[1] - gt[3], &cell[0], &cell[1]);
	for (uint32_t axis = 0; axis < 2; axis++)
	{
		double nearest = round(cell[axis]);
		if (!isfinite(nearest) || fabs(nearest) > 0x1p52)
		{
			rterror("Tile origin is outside the range representable on the raster pixel grid");
			return false;
		}

		/* Allow rounding in the supplied map coordinates, measured in pixels. */
		double x = fmax(fabs(origin[0]), fabs(gt[0]));
		double y = fmax(fabs(origin[1]), fabs(gt[3]));
		double bound = fabs(inverse[axis * 3 + 1]) * x + fabs(inverse[axis * 3 + 2]) * y;
		double tolerance = fmin(0.25, 1e-8 + 2 * DBL_EPSILON * bound);
		if (fabs(cell[axis] - nearest) > tolerance)
		{
			rterror("Tile origin must align with the raster pixel grid");
			return false;
		}
		cell[axis] = nearest;
	}
	return true;
}

/* Compute a*b - c*d with one reusable temporary. */
static void
rt_grid_product_difference(mpq_t result, const mpq_t a, const mpq_t b, const mpq_t c, const mpq_t d, mpq_t temp)
{
	mpq_mul(result, a, b);
	mpq_mul(temp, c, d);
	mpq_sub(result, result, temp);
}

/* The largest finite spacing adjacent to a stored coordinate. */
static double
rt_grid_spacing(double world)
{
	double x = fabs(world);
	double next = nextafter(x, INFINITY);
	return isfinite(next) ? next - x : x - nextafter(x, 0);
}

/* Once both forward transforms agree at a corner, bound the offset in
 * each grid axis. The exact residual accounts for rounding in the affine
 * arithmetic, including cancellation. Also allow one adjacent spacing for
 * each stored origin. The total must stay below half a pixel. */
static bool
rt_grid_rounding_is_unique(mpq_t a,
			   mpq_t b,
			   mpq_t c,
			   mpq_t d,
			   mpq_t det,
			   mpq_t dx,
			   mpq_t dy,
			   const double base[6],
			   const double target[6],
			   double col,
			   double row)
{
	mpq_t x, y, m, n, temp;
	mpq_inits(x, y, m, n, temp, NULL);
	mpq_set_d(m, col);
	mpq_set_d(n, row);
	/* Subtract both products from the observed displacement. */
	mpq_mul(x, a, m);
	mpq_sub(x, dx, x);
	mpq_mul(temp, b, n);
	mpq_sub(x, x, temp);
	mpq_mul(y, c, m);
	mpq_sub(y, dy, y);
	mpq_mul(temp, d, n);
	mpq_sub(y, y, temp);
	mpq_abs(x, x);
	mpq_abs(y, y);

	mpq_set_d(m, fmax(rt_grid_spacing(base[0]), rt_grid_spacing(target[0])));
	mpq_set_d(n, fmax(rt_grid_spacing(base[3]), rt_grid_spacing(target[3])));
	mpq_mul_2exp(m, m, 1);
	mpq_mul_2exp(n, n, 1);
	mpq_add(m, m, x);
	mpq_add(n, n, y);
	mpq_abs(det, det);
	mpq_abs(a, a);
	mpq_abs(b, b);
	mpq_abs(c, c);
	mpq_abs(d, d);
	mpq_neg(b, b);
	mpq_neg(c, c);
	rt_grid_product_difference(x, d, m, b, n, temp);
	rt_grid_product_difference(y, a, n, c, m, temp);
	mpq_mul_2exp(x, x, 1);
	mpq_mul_2exp(y, y, 1);
	bool aligned = mpq_cmp(x, det) < 0 && mpq_cmp(y, det) < 0;
	mpq_clears(x, y, m, n, temp, NULL);
	return aligned;
}

bool
rt_raster_copy_grid_offset(rt_raster dst, rt_raster src, int32_t cell[2])
{
	double dst_gt[6], src_gt[6];
	rt_raster_get_geotransform_matrix(dst, dst_gt);
	rt_raster_get_geotransform_matrix(src, src_gt);
	for (size_t i = 0; i < 6; i++)
	{
		if (!isfinite(dst_gt[i]) || !isfinite(src_gt[i]) || (i != 0 && i != 3 && dst_gt[i] != src_gt[i]))
			return false;
	}

	bool same_origin = dst_gt[0] == src_gt[0] && dst_gt[3] == src_gt[3];
	if (same_origin && (dst_gt[2] == 0 || dst_gt[4] == 0))
	{
		cell[0] = cell[1] = 0;
		return dst_gt[1] != 0 && dst_gt[5] != 0;
	}

	/* Solve in rationals so that integrality is tested on the stored
	 * transform, even if intermediate products cannot fit in a double. */
	mpq_t a, b, c, d, dx, dy, det, temp, offsets[2];
	mpq_inits(a, b, c, d, dx, dy, det, temp, offsets[0], offsets[1], NULL);
	mpq_set_d(a, dst_gt[1]);
	mpq_set_d(b, dst_gt[2]);
	mpq_set_d(c, dst_gt[4]);
	mpq_set_d(d, dst_gt[5]);
	rt_grid_product_difference(det, a, d, b, c, temp);

	bool aligned = mpq_sgn(det) != 0;
	if (aligned && !same_origin)
	{
		mpq_set_d(dx, src_gt[0]);
		mpq_set_d(temp, dst_gt[0]);
		mpq_sub(dx, dx, temp);
		mpq_set_d(dy, src_gt[3]);
		mpq_set_d(temp, dst_gt[3]);
		mpq_sub(dy, dy, temp);
		rt_grid_product_difference(offsets[0], dx, d, dy, b, temp);
		rt_grid_product_difference(offsets[1], dy, a, dx, c, temp);
		mpq_div(offsets[0], offsets[0], det);
		mpq_div(offsets[1], offsets[1], det);
		aligned = mpz_cmp_ui(mpq_denref(offsets[0]), 1) == 0 && mpz_cmp_ui(mpq_denref(offsets[1]), 1) == 0;
	}
	if (aligned)
	{
		for (size_t i = 0; i < 2; i++)
		{
			/* An offset this large in either direction cannot intersect
			 * a raster with uint16 dimensions. Clip after checking both axes. */
			mpz_srcptr offset = mpq_numref(offsets[i]);
			cell[i] = mpz_cmpabs_ui(offset, UINT16_MAX) > 0 ? (int32_t)UINT16_MAX * mpz_sgn(offset)
									: mpz_get_si(offset);
		}
	}
	else if (mpq_sgn(det) != 0)
	{
		double col = round(mpq_get_d(offsets[0]));
		double row = round(mpq_get_d(offsets[1]));
		if (isfinite(col) && isfinite(row))
		{
			/* Evaluate the corner at the start of both grids' common
			 * columns and rows. Opposite-signed shifts can put that
			 * corner away from either raster's origin. */
			double dst_x, dst_y, src_x, src_y;
			GDALApplyGeoTransform(dst_gt, fmax(col, 0), fmax(row, 0), &dst_x, &dst_y);
			GDALApplyGeoTransform(src_gt, fmax(-col, 0), fmax(-row, 0), &src_x, &src_y);
			/* Equal infinities do not establish a common grid corner. */
			if (isfinite(dst_x) && isfinite(dst_y) && dst_x == src_x && dst_y == src_y &&
			    rt_grid_rounding_is_unique(a, b, c, d, det, dx, dy, dst_gt, src_gt, col, row))
			{
				/* Check alignment at the actual offset before clipping it. */
				cell[0] = fmax(-UINT16_MAX, fmin(col, UINT16_MAX));
				cell[1] = fmax(-UINT16_MAX, fmin(row, UINT16_MAX));
				aligned = true;
			}
		}
	}

	mpq_clears(a, b, c, d, dx, dy, det, temp, offsets[0], offsets[1], NULL);
	return aligned;
}

bool
rt_tile_grid_init(rt_tile_grid *grid, const double cell[2], const int dim[2], const int size[2])
{
	for (uint32_t axis = 0; axis < 2; axis++)
	{
		if (dim[axis] < 0 || size[axis] < 1)
		{
			rterror("Invalid tile grid dimensions");
			return false;
		}

		int start = (int)fmod(cell[axis], size[axis]);
		if (start > 0)
			start -= size[axis];

		grid->start[axis] = start;
		grid->size[axis] = size[axis];
		/* With -size < start <= 0, the count is at most dim. */
		grid->count[axis] = dim[axis] ? ((int64_t)dim[axis] - start + size[axis] - 1) / size[axis] : 0;
	}
	return true;
}

bool
rt_tile_grid_needs_padding(const rt_tile_grid *grid, const int dim[2], bool pad)
{
	if (!dim[0] || !dim[1])
		return false;
	for (uint32_t axis = 0; axis < 2; axis++)
	{
		if (grid->start[axis] || (pad && dim[axis] % grid->size[axis]))
			return true;
	}
	return false;
}

void
rt_tile_grid_window(const rt_tile_grid *grid,
		    const int tile[2],
		    const int dim[2],
		    bool pad,
		    bool preserve_single_tile_size,
		    int origin[2],
		    int dst_offset[2],
		    int src_size[2],
		    int dst_size[2])
{
	for (uint32_t axis = 0; axis < 2; axis++)
	{
		int64_t start = grid->start[axis] + (int64_t)tile[axis] * grid->size[axis];
		int64_t end = start + grid->size[axis];
		if (end > dim[axis])
			end = dim[axis];

		origin[axis] = (int)start;
		dst_offset[axis] = start < 0 ? (int)-start : 0;
		src_size[axis] = (int)(end - start) - dst_offset[axis];
		dst_size[axis] = (pad || (preserve_single_tile_size && grid->count[axis] == 1)) ? grid->size[axis]
												: (int)(end - start);
	}
}

/******************************************************************************
 * rt_raster_get_envelope()
 ******************************************************************************/

/**
 * Get raster's envelope.
 *
 * The envelope is the minimum bounding rectangle of the raster
 *
 * @param raster : the raster to get envelope of
 * @param env : pointer to rt_envelope
 *
 * @return true if success, false if error
 */
bool
rt_raster_get_envelope(rt_raster raster, rt_envelope *env)
{
	int i;
	int set = 0;
	double _r[2] = {0.};
	double _w[2] = {0.};
	double _gt[6] = {0.};

	assert(raster != NULL);
	assert(env != NULL);

	rt_raster_get_geotransform_matrix(raster, _gt);

	for (i = 0; i < 4; i++)
	{
		switch (i)
		{
		case 0:
			_r[0] = 0;
			_r[1] = 0;
			break;
		case 1:
			_r[0] = 0;
			_r[1] = raster->height;
			break;
		case 2:
			_r[0] = raster->width;
			_r[1] = raster->height;
			break;
		case 3:
			_r[0] = raster->width;
			_r[1] = 0;
			break;
		}

		if (!rt_raster_cell_to_geopoint(raster, _r[0], _r[1], &(_w[0]), &(_w[1]), _gt))
		{
			rterror("Could not compute spatial coordinates for raster pixel");
			return false;
		}

		if (!set)
		{
			set = 1;
			env->MinX = _w[0];
			env->MaxX = _w[0];
			env->MinY = _w[1];
			env->MaxY = _w[1];
		}
		else
		{
			if (_w[0] < env->MinX)
				env->MinX = _w[0];
			else if (_w[0] > env->MaxX)
				env->MaxX = _w[0];

			if (_w[1] < env->MinY)
				env->MinY = _w[1];
			else if (_w[1] > env->MaxY)
				env->MaxY = _w[1];
		}
	}

	return true;
}

/******************************************************************************
 * rt_raster_compute_skewed_raster()
 ******************************************************************************/

/*
 * Compute skewed raster extent that covers the given unskewed extent.
 * Uses a direct linear-algebra solution rather than an iterative approach.
 *
 * @param extent : unskewed extent of type rt_envelope
 * @param skew   : pointer to 2-element array {skew_x, skew_y}
 * @param scale  : pointer to 2-element array {fabs(scale_x), fabs(scale_y)}
 *
 * @return skewed raster whose extent covers unskewed extent, NULL on error
 */
int
rt_raster_compute_skewed_grid(rt_envelope extent,
			      double skew[2],
			      double scale[2],
			      double *ulx_out,
			      double *uly_out,
			      int *width_out,
			      int *height_out)
{
	double sx, syg, kx, ky, det;
	double col_nums[4], row_nums[4];
	double col_min, col_max, row_min, row_max;
	double K1, K2, eps;
	double ulx, uly, dw, dh;
	int i;

	/*
	 * GDAL progress callbacks do not cover this local extent calculation,
	 * so poll the registered interrupt callback in the PostGIS loop too.
	 */
	LW_ON_INTERRUPT(return -1);

	if (scale == NULL || skew == NULL || !ulx_out || !uly_out || !width_out || !height_out)
		return 0;

	if ((scale[0] == 0.0 || isnan(scale[0])) || (scale[1] == 0.0 || isnan(scale[1])))
		return 0;

	sx = fabs(scale[0]);
	syg = -fabs(scale[1]); /* gt[5]: negative for north-up */
	kx = skew[0];
	ky = skew[1];
	det = sx * syg - kx * ky;

	if (!isfinite(det) || fabs(det) <= 4.0 * DBL_EPSILON * (fabs(sx * syg) + fabs(kx * ky)))
		return 0;

	/* col_num(x,y) = syg*x - kx*y,  row_num(x,y) = -ky*x + sx*y */
	col_nums[0] = syg * extent.MinX - kx * extent.MaxY;
	col_nums[1] = syg * extent.MaxX - kx * extent.MaxY;
	col_nums[2] = syg * extent.MaxX - kx * extent.MinY;
	col_nums[3] = syg * extent.MinX - kx * extent.MinY;
	row_nums[0] = -ky * extent.MinX + sx * extent.MaxY;
	row_nums[1] = -ky * extent.MaxX + sx * extent.MaxY;
	row_nums[2] = -ky * extent.MaxX + sx * extent.MinY;
	row_nums[3] = -ky * extent.MinX + sx * extent.MinY;

	col_min = col_max = col_nums[0];
	row_min = row_max = row_nums[0];
	for (i = 1; i < 4; i++)
	{
		LW_ON_INTERRUPT(return -1);
		if (col_nums[i] < col_min)
			col_min = col_nums[i];
		if (col_nums[i] > col_max)
			col_max = col_nums[i];
		if (row_nums[i] < row_min)
			row_min = row_nums[i];
		if (row_nums[i] > row_max)
			row_max = row_nums[i];
	}

	K1 = (det < 0.0) ? col_max : col_min;
	K2 = (det < 0.0) ? row_max : row_min;

	/* Tiny safety margin so FP rounding can't place boundary corners just outside */
	eps = (fabs(K1) + fabs(K2) + fabs(det)) * DBL_EPSILON * 16.0;
	if (det < 0.0)
	{
		K1 += eps;
		K2 += eps;
	}
	else
	{
		K1 -= eps;
		K2 -= eps;
	}

	/* Solve: syg*ulx - kx*uly = K1,  -ky*ulx + sx*uly = K2 */
	ulx = (sx * K1 + kx * K2) / det;
	uly = (ky * K1 + syg * K2) / det;
	if (!isfinite(ulx) || !isfinite(uly))
		return 0;

	dw = floor((col_max - col_min) / fabs(det)) + 1.0;
	dh = floor((row_max - row_min) / fabs(det)) + 1.0;

	*ulx_out = ulx;
	*uly_out = uly;
	*width_out = (!isfinite(dw) || dw > 65535.0) ? 65536 : (dw < 0.0 ? 0 : (int)dw);
	*height_out = (!isfinite(dh) || dh > 65535.0) ? 65536 : (dh < 0.0 ? 0 : (int)dh);
	return 1;
}

rt_raster
rt_raster_compute_skewed_raster(rt_envelope extent, double *skew, double *scale)
{
	double ulx, uly;
	int width, height, rc;
	rt_raster raster;

	if (scale == NULL || skew == NULL)
		return NULL;

	if ((scale[0] == 0.0 || isnan(scale[0])) || (scale[1] == 0.0 || isnan(scale[1])))
	{
		rterror("Scale cannot be zero");
		return NULL;
	}

	rc = rt_raster_compute_skewed_grid(extent, skew, scale, &ulx, &uly, &width, &height);
	if (rc <= 0)
	{
		if (rc == 0)
			rterror("Degenerate or non-finite geotransform determinant");
		return NULL;
	}

	raster = rt_raster_new(width, height);
	if (raster == NULL)
	{
		rterror("Could not create output raster");
		return NULL;
	}
	rt_raster_set_offsets(raster, ulx, uly);
	rt_raster_set_scale(raster, fabs(scale[0]), -fabs(scale[1]));
	rt_raster_set_skews(raster, skew[0], skew[1]);

	return raster;
}

/**
 * Return TRUE if the raster is empty. i.e. is NULL, width = 0 or height = 0
 *
 * @param raster : the raster to get info from
 *
 * @return TRUE if the raster is empty, FALSE otherwise
 */
int
rt_raster_is_empty(rt_raster raster)
{
	return (!raster || raster->height == 0 || raster->width == 0);
}

/**
 * Return TRUE if the raster has a band of this number.
 *
 * @param raster : the raster to get info from
 * @param nband : the band number. 0-based
 *
 * @return TRUE if the raster has a band of this number, FALSE otherwise
 */
int
rt_raster_has_band(rt_raster raster, int nband)
{
	return !(NULL == raster || nband >= raster->numBands || nband < 0);
}

/******************************************************************************
 * rt_raster_copy_band()
 ******************************************************************************/

/**
 * Copy one band from one raster to another.  Bands are duplicated from
 * fromrast to torast using rt_band_duplicate.  The caller will need
 * to ensure that the copied band's data or path remains allocated
 * for the lifetime of the copied bands.
 *
 * @param torast : raster to copy band to
 * @param fromrast : raster to copy band from
 * @param fromindex : index of band in source raster, 0-based
 * @param toindex : index of new band in destination raster, 0-based
 *
 * @return The band index of the second raster where the new band is copied.
 *   -1 if error
 */
int
rt_raster_copy_band(rt_raster torast, rt_raster fromrast, int fromindex, int toindex)
{
	rt_band srcband = NULL;
	rt_band dstband = NULL;

	assert(NULL != torast);
	assert(NULL != fromrast);

	/* Check raster dimensions */
	if (torast->height != fromrast->height || torast->width != fromrast->width)
	{
		rtwarn("rt_raster_copy_band: Attempting to add a band with different width or height");
		return -1;
	}

	/* Check bands limits */
	if (fromrast->numBands < 1)
	{
		rtwarn("rt_raster_copy_band: Second raster has no band");
		return -1;
	}
	else if (fromindex < 0)
	{
		rtwarn("rt_raster_copy_band: Band index for second raster < 0. Defaulted to 0");
		fromindex = 0;
	}
	else if (fromindex >= fromrast->numBands)
	{
		rtwarn("rt_raster_copy_band: Band index for second raster > number of bands, truncated from %u to %u",
		       fromindex,
		       fromrast->numBands - 1);
		fromindex = fromrast->numBands - 1;
	}

	if (toindex < 0)
	{
		rtwarn("rt_raster_copy_band: Band index for first raster < 0. Defaulted to 0");
		toindex = 0;
	}
	else if (toindex > torast->numBands)
	{
		rtwarn("rt_raster_copy_band: Band index for first raster > number of bands, truncated from %u to %u",
		       toindex,
		       torast->numBands);
		toindex = torast->numBands;
	}

	/* Get band from source raster */
	srcband = rt_raster_get_band(fromrast, fromindex);
	if (!srcband)
	{
		rterror("Could not access source band");
		return -1;
	}

	/* duplicate band */
	dstband = rt_band_duplicate(srcband);
	if (!dstband)
	{
		rterror("Could not duplicate source band");
		return -1;
	}

	/* Add band to the second raster */
	{
		int added = rt_raster_add_band(torast, dstband, toindex);
		if (added < 0)
		{
			rt_band_destroy(dstband);
			return -1;
		}
		return added;
	}
}

/******************************************************************************
 * rt_raster_from_band()
 ******************************************************************************/

/**
 * Construct a new rt_raster from an existing rt_raster and an array
 * of band numbers
 *
 * @param raster : the source raster
 * @param bandNums : array of band numbers to extract from source raster
 *                   and add to the new raster (0 based)
 * @param count : number of elements in bandNums
 *
 * @return a new rt_raster or NULL on error
 */
rt_raster
rt_raster_from_band(rt_raster raster, uint32_t *bandNums, int count)
{
	rt_raster rast = NULL;
	int i = 0;
	int j = 0;
	int idx;
	int32_t flag;
	double gt[6] = {0.};

	assert(NULL != raster);
	assert(NULL != bandNums);

	RASTER_DEBUGF(3, "rt_raster_from_band: source raster has %d bands", rt_raster_get_num_bands(raster));

	/* create new raster */
	rast = rt_raster_new(raster->width, raster->height);
	if (NULL == rast)
	{
		rterror("Out of memory allocating new raster");
		return NULL;
	}

	/* copy raster attributes */
	rt_raster_get_geotransform_matrix(raster, gt);
	rt_raster_set_geotransform_matrix(rast, gt);

	/* srid */
	rt_raster_set_srid(rast, raster->srid);

	/* copy bands */
	for (i = 0; i < count; i++)
	{
		idx = bandNums[i];
		flag = rt_raster_copy_band(rast, raster, idx, i);

		if (flag < 0)
		{
			for (j = 0; j < i; j++)
				rt_band_destroy(rast->bands[j]);
			rt_raster_destroy(rast);
			rterror("Could not copy band");
			return NULL;
		}

		RASTER_DEBUGF(3, "rt_raster_from_band: band created at index %d", flag);
	}

	RASTER_DEBUGF(3, "rt_raster_from_band: new raster has %d bands", rt_raster_get_num_bands(rast));
	return rast;
}

/******************************************************************************
 * rt_raster_replace_band()
 ******************************************************************************/

/**
 * Replace band at provided index with new band
 *
 * @param raster: raster of band to be replaced
 * @param band : new band to add to raster
 * @param index : index of band to replace (0-based)
 *
 * @return NULL on error or replaced band
 */
rt_band
rt_raster_replace_band(rt_raster raster, rt_band band, int index)
{
	rt_band oldband = NULL;
	assert(NULL != raster);
	assert(NULL != band);

	if (band->width != raster->width || band->height != raster->height)
	{
		rterror("Band does not match raster's dimensions: %dx%d band to %dx%d raster",
			band->width,
			band->height,
			raster->width,
			raster->height);
		return 0;
	}

	if (index >= raster->numBands || index < 0)
	{
		rterror("Band index is not valid");
		return 0;
	}

	oldband = rt_raster_get_band(raster, index);
	if (!oldband)
		return NULL;
	RASTER_DEBUGF(3, "rt_raster_replace_band: old band at %p", oldband);
	RASTER_DEBUGF(3, "rt_raster_replace_band: new band at %p", band);

	raster->bands[index] = band;
	RASTER_DEBUGF(3, "rt_raster_replace_band: new band at %p", raster->bands[index]);

	band->raster = raster;
	oldband->raster = NULL;

	return oldband;
}

/******************************************************************************
 * rt_raster_clone()
 ******************************************************************************/

/**
 * Clone an existing raster
 *
 * @param raster : raster to clone
 * @param deep : flag indicating if bands should be cloned
 *
 * @return a new rt_raster or NULL on error
 */
rt_raster
rt_raster_clone(rt_raster raster, uint8_t deep)
{
	rt_raster rtn = NULL;
	double gt[6] = {0};

	assert(NULL != raster);

	if (deep)
	{
		int numband = rt_raster_get_num_bands(raster);
		uint32_t *nband = NULL;
		int i = 0;

		nband = rtalloc(sizeof(uint32_t) * numband);
		if (nband == NULL)
		{
			rterror("Could not allocate memory for deep clone");
			return NULL;
		}
		for (i = 0; i < numband; i++)
			nband[i] = i;

		rtn = rt_raster_from_band(raster, nband, numband);
		rtdealloc(nband);

		return rtn;
	}

	rtn = rt_raster_new(rt_raster_get_width(raster), rt_raster_get_height(raster));
	if (rtn == NULL)
	{
		rterror("Could not create cloned raster");
		return NULL;
	}

	rt_raster_get_geotransform_matrix(raster, gt);
	rt_raster_set_geotransform_matrix(rtn, gt);
	rt_raster_set_srid(rtn, rt_raster_get_srid(raster));

	return rtn;
}

/******************************************************************************
 * rt_raster_copy_to_geometry()
 ******************************************************************************/

bool
rt_raster_copy_to_geometry(rt_raster raster,
			   uint32_t bandnum,
			   char dim,
			   rt_resample_type resample,
			   const LWGEOM *lwgeom_in,
			   LWGEOM **lwgeom_out)
{
	int has_z = lwgeom_has_z(lwgeom_in);
	int has_m = lwgeom_has_m(lwgeom_in);
	LWGEOM *lwgeom;
	LWPOINTITERATOR *it;
	POINT4D p;
	double igt[6] = {0};
	rt_band band = NULL;
	double nodatavalue = 0.0;

	/* Get the band reference and read the nodatavalue */
	band = rt_raster_get_band(raster, bandnum);
	if (!band)
	{
		rterror("unable to read requested band");
		return false;
	}
	rt_band_get_nodata(band, &nodatavalue);

	/* Fluff up geometry to have space for our new dimension */
	if (dim == 'z')
	{
		if (has_z)
			lwgeom = lwgeom_clone(lwgeom_in);
		else if (has_m)
			lwgeom = lwgeom_force_4d(lwgeom_in, nodatavalue, nodatavalue);
		else
			lwgeom = lwgeom_force_3dz(lwgeom_in, nodatavalue);
	}
	else if (dim == 'm')
	{
		if (has_z)
			lwgeom = lwgeom_force_4d(lwgeom_in, nodatavalue, nodatavalue);
		else
			lwgeom = lwgeom_force_3dm(lwgeom_in, nodatavalue);
	}
	else
	{
		rterror("unknown value for dim");
		return false;
	}

	/* Read every point in the geometry */
	it = lwpointiterator_create_rw(lwgeom);
	while (lwpointiterator_has_next(it))
	{
		bool nodata;
		double xr, yr, value;
		lwpointiterator_peek(it, &p);

		/* Convert X/Y world coordinates into raster coordinates */
		if (!rt_raster_geopoint_to_rasterpoint(raster, p.x, p.y, &xr, &yr, igt))
			continue;

		/* Read the raster value for this point */
		if (!rt_band_get_pixel_resample(band, xr, yr, resample, &value, &nodata))
		{
			value = NAN;
		}

		/* Copy in the raster value */
		if (dim == 'z')
			p.z = value;
		if (dim == 'm')
			p.m = value;

		lwpointiterator_modify_next(it, &p);
	}
	lwpointiterator_destroy(it);

	if (lwgeom_out)
		*lwgeom_out = lwgeom;
	return true;
}

/******************************************************************************
 * rt_raster_to_gdal()
 ******************************************************************************/

/**
 * Return formatted GDAL raster from raster
 *
 * @param raster : the raster to convert
 * @param srs : the raster's coordinate system in OGC WKT
 * @param format : format to convert to. GDAL driver short name
 * @param options : list of format creation options. array of strings
 * @param gdalsize : will be set to the size of returned bytea
 *
 * @return formatted GDAL raster.  the calling function is responsible
 *   for freeing the returned data using CPLFree()
 */
uint8_t *
rt_raster_to_gdal(rt_raster raster, const char *srs, char *format, char **options, uint64_t *gdalsize)
{
	const char *cc;
	const char *vio;

	GDALDriverH src_drv = NULL;
	int destroy_src_drv = 0;
	GDALDatasetH src_ds = NULL;

	vsi_l_offset rtn_lenvsi;
	uint64_t rtn_len = 0;

	GDALDriverH rtn_drv = NULL;
	GDALDatasetH rtn_ds = NULL;
	uint8_t *rtn = NULL;

	assert(NULL != raster);
	assert(NULL != gdalsize);

	/* any supported format is possible */
	rt_util_gdal_register_all(0);
	RASTER_DEBUG(3, "loaded all supported GDAL formats");

	/* output format not specified */
	if (format == NULL || !strlen(format))
		format = "GTiff";
	RASTER_DEBUGF(3, "output format is %s", format);

	/* load raster into a GDAL MEM raster */
	src_ds = rt_raster_to_gdal_mem(raster, srs, NULL, NULL, 0, &src_drv, &destroy_src_drv);
	if (NULL == src_ds)
	{
		rterror("Could not convert raster to GDAL MEM format");
		return 0;
	}

	/* load driver */
	rtn_drv = GDALGetDriverByName(format);
	if (NULL == rtn_drv)
	{
		rterror("Could not load the output GDAL driver");
		GDALClose(src_ds);
		if (destroy_src_drv)
			GDALDestroyDriver(src_drv);
		return 0;
	}
	RASTER_DEBUG(3, "Output driver loaded");

	/* CreateCopy support */
	cc = GDALGetMetadataItem(rtn_drv, GDAL_DCAP_CREATECOPY, NULL);
	/* VirtualIO support */
	vio = GDALGetMetadataItem(rtn_drv, GDAL_DCAP_VIRTUALIO, NULL);

	if (cc == NULL || vio == NULL)
	{
		rterror("Output GDAL driver does not support CreateCopy and/or VirtualIO");
		GDALClose(src_ds);
		if (destroy_src_drv)
			GDALDestroyDriver(src_drv);
		return 0;
	}

	/* convert GDAL MEM raster to output format */
	RASTER_DEBUG(3, "Copying GDAL MEM raster to memory file in output format");
	rtn_ds = GDALCreateCopy(rtn_drv,
				"/vsimem/out.dat", /* should be fine assuming this is in a process */
				src_ds,
				FALSE,   /* should copy be strictly equivalent? */
				options, /* format options */
				NULL,    /* progress function */
				NULL     /* progress data */
	);

	/* close source dataset */
	GDALClose(src_ds);
	if (destroy_src_drv)
		GDALDestroyDriver(src_drv);
	RASTER_DEBUG(3, "Closed GDAL MEM raster");

	if (NULL == rtn_ds)
	{
		rterror("Could not create the output GDAL dataset");
		return 0;
	}

	RASTER_DEBUGF(4, "dataset SRS: %s", GDALGetProjectionRef(rtn_ds));

	/* close dataset, this also flushes any pending writes */
	GDALClose(rtn_ds);
	RASTER_DEBUG(3, "Closed GDAL output raster");

	RASTER_DEBUG(3, "Done copying GDAL MEM raster to memory file in output format");

	/* from memory file to buffer */
	RASTER_DEBUG(3, "Copying GDAL memory file to buffer");
	rtn = VSIGetMemFileBuffer("/vsimem/out.dat", &rtn_lenvsi, TRUE);
	RASTER_DEBUG(3, "Done copying GDAL memory file to buffer");
	if (NULL == rtn)
	{
		rterror("Could not create the output GDAL raster");
		return 0;
	}

	rtn_len = (uint64_t)rtn_lenvsi;
	*gdalsize = rtn_len;

	return rtn;
}

/******************************************************************************
 * rt_raster_gdal_drivers()
 ******************************************************************************/

/**
 * Returns a set of available GDAL drivers
 *
 * @param drv_count : number of GDAL drivers available
 * @param can_write : if non-zero, filter drivers to only those
 *   with support for CreateCopy and VirtualIO
 *
 * @return set of "gdaldriver" values of available GDAL drivers
 */
rt_gdaldriver
rt_raster_gdal_drivers(uint32_t *drv_count, uint8_t can_write)
{
	assert(drv_count != NULL);
	uint32_t output_driver = 0;
	rt_util_gdal_register_all(0);
	uint32_t count = (uint32_t)GDALGetDriverCount();

	rt_gdaldriver rtn = (rt_gdaldriver)rtalloc(count * sizeof(struct rt_gdaldriver_t));
	if (!rtn)
	{
		rterror("Could not allocate memory for gdaldriver structure");
		*drv_count = output_driver;
		return NULL;
	}

	for (uint32_t i = 0; i < count; i++)
	{
		GDALDriverH *drv = GDALGetDriver(i);

#ifdef GDAL_DCAP_RASTER
		/* Starting with GDAL 2.0, vector drivers can also be returned */
		/* Only keep raster drivers */
		const char *is_raster;
		is_raster = GDALGetMetadataItem(drv, GDAL_DCAP_RASTER, NULL);
		if (!is_raster || !EQUAL(is_raster, "YES"))
			continue;
#endif

		/* CreateCopy support */
		const char *cc = GDALGetMetadataItem(drv, GDAL_DCAP_CREATECOPY, NULL);
		if (can_write && !cc)
			continue;

		/* VirtualIO support */
		const char *vio = GDALGetMetadataItem(drv, GDAL_DCAP_VIRTUALIO, NULL);
		if (can_write && !vio)
			continue;

		/* we can always read what GDAL can load */
		rtn[output_driver].can_read = 1;
		/* we require CreateCopy and VirtualIO support to write to GDAL */
		rtn[output_driver].can_write = (cc != NULL && vio != NULL);

		/* index of driver */
		rtn[output_driver].idx = i;

		/* short name */
		const char *txt = GDALGetDriverShortName(drv);
		size_t txt_len = strlen(txt);
		txt_len = (txt_len + 1) * sizeof(char);
		rtn[output_driver].short_name = (char *)rtalloc(txt_len);
		memcpy(rtn[output_driver].short_name, txt, txt_len);

		/* long name */
		txt = GDALGetDriverLongName(drv);
		txt_len = strlen(txt);
		txt_len = (txt_len + 1) * sizeof(char);
		rtn[output_driver].long_name = (char *)rtalloc(txt_len);
		memcpy(rtn[output_driver].long_name, txt, txt_len);

		/* creation options */
		txt = GDALGetDriverCreationOptionList(drv);
		txt_len = strlen(txt);
		txt_len = (txt_len + 1) * sizeof(char);
		rtn[output_driver].create_options = (char *)rtalloc(txt_len);
		memcpy(rtn[output_driver].create_options, txt, txt_len);

		output_driver++;
	}

	/* free unused memory */
	rtn = rtrealloc(rtn, output_driver * sizeof(struct rt_gdaldriver_t));
	*drv_count = output_driver;

	return rtn;
}

/******************************************************************************
 * rt_raster_to_gdal_mem()
 ******************************************************************************/

/* GDAL returns block dimensions as signed ints. */
static int
rt_gdal_block_buffer_size(const char *caller, int width, int height, size_t pixel_size, size_t *size)
{
	size_t pixels;
	if (width < 1 || height < 1 ||
	    !rt_util_size_mul(rt_util_size_from_signed(width), rt_util_size_from_signed(height), &pixels) ||
	    !rt_util_size_mul(pixels, pixel_size, size))
	{
		rterror_func(caller, "Invalid or oversized GDAL block size");
		return 0;
	}
	return 1;
}

#if POSTGIS_GDAL_VERSION < 31100
/*
 * Older GDAL lacks native types for some PostGIS bands (8BSI before 3.7, 16BF before 3.11);
 * populate a widened GDAL MEM band block-by-block instead of aliasing raw band memory.
 */
static bool
_rti_gdal_mem_write_converted_band(rt_band rtband,
				   GDALRasterBandH band,
				   rt_pixtype pt,
				   GDALDataType gdal_pt,
				   uint32_t width,
				   uint32_t height)
{
	uint32_t nXBlocks, nYBlocks;
	int nXBlockSize, nYBlockSize;
	uint32_t iXBlock, iYBlock;
	size_t elem_size = (gdal_pt == GDT_Float32) ? sizeof(float) : sizeof(int16_t);
	size_t valueslen = 0;
	void *values = NULL;
	double value = 0.;

	GDALGetBlockSize(band, &nXBlockSize, &nYBlockSize);
	if (!rt_gdal_block_buffer_size(__func__, nXBlockSize, nYBlockSize, elem_size, &valueslen))
		return false;

	nXBlocks = (width + (uint32_t)nXBlockSize - 1U) / (uint32_t)nXBlockSize;
	nYBlocks = (height + (uint32_t)nYBlockSize - 1U) / (uint32_t)nYBlockSize;
	RASTER_DEBUGF(4, "(nXBlockSize, nYBlockSize) = (%d, %d)", nXBlockSize, nYBlockSize);
	RASTER_DEBUGF(4, "(nXBlocks, nYBlocks) = (%u, %u)", nXBlocks, nYBlocks);

	values = rtalloc(valueslen);
	if (NULL == values)
	{
		rterror("Could not allocate memory for GDAL band pixel values");
		return false;
	}

	for (iYBlock = 0; iYBlock < nYBlocks; iYBlock++)
	{
		for (iXBlock = 0; iXBlock < nXBlocks; iXBlock++)
		{
			uint32_t x = iXBlock * (uint32_t)nXBlockSize;
			uint32_t y = iYBlock * (uint32_t)nYBlockSize;
			uint32_t nXValid = (x + (uint32_t)nXBlockSize > width) ? (width - x) : (uint32_t)nXBlockSize;
			uint32_t nYValid = (y + (uint32_t)nYBlockSize > height) ? (height - y) : (uint32_t)nYBlockSize;
			size_t z = 0;

			memset(values, 0, valueslen);
			for (uint32_t iY = y; iY < y + nYValid; iY++)
			{
				for (uint32_t iX = x; iX < x + nXValid; iX++)
				{
					if (!rt_band_get_pixel(rtband, (int)iX, (int)iY, &value, NULL))
					{
						rterror("Could not get pixel value to convert %s", rt_pixtype_name(pt));
						rtdealloc(values);
						return false;
					}
					if (gdal_pt == GDT_Float32)
						((float *)values)[z++] = (float)value;
					else
						((int16_t *)values)[z++] = rt_util_clamp_to_16BSI(value);
				}
			}

			if (GDALRasterIO(band,
					 GF_Write,
					 (int)x,
					 (int)y,
					 (int)nXValid,
					 (int)nYValid,
					 values,
					 (int)nXValid,
					 (int)nYValid,
					 gdal_pt,
					 0,
					 0) != CE_None)
			{
				rterror("Could not write converted %s values to GDAL band", rt_pixtype_name(pt));
				rtdealloc(values);
				return false;
			}
		}
	}

	rtdealloc(values);
	return true;
}
#endif

struct _rti_gdal_mem_cleanup_state {
	GDALDatasetH ds;
	GDALDriverH drv;
	int destroy_drv;
	rt_gdal_cleanup_node gdal_node;
};

static void
_rti_gdal_mem_cleanup(void *arg)
{
	struct _rti_gdal_mem_cleanup_state *state = arg;

	if (!state)
		return;
	rt_util_gdal_unregister_open_cleanup(&state->gdal_node);
	if (state->ds)
	{
		GDALClose(state->ds);
		state->ds = NULL;
	}
	if (state->destroy_drv && state->drv)
	{
		GDALDestroyDriver(state->drv);
		state->drv = NULL;
		state->destroy_drv = 0;
	}
}

static GDALDatasetH
_rti_gdal_mem_fail(struct _rti_gdal_mem_cleanup_state *state,
		   GDALDriverH *rtn_drv,
		   int *destroy_rtn_drv,
		   uint32_t *bandNums,
		   int allocBandNums,
		   int *excludeNodataValues,
		   int allocNodataValues)
{
	if (allocBandNums)
		rtdealloc(bandNums);
	if (allocNodataValues)
		rtdealloc(excludeNodataValues);
	_rti_gdal_mem_cleanup(state);
	*rtn_drv = NULL;
	*destroy_rtn_drv = 0;
	return NULL;
}

/**
 * Return GDAL dataset using GDAL MEM driver from raster.
 *
 * @param raster : raster to convert to GDAL MEM
 * @param srs : the raster's coordinate system in OGC WKT
 * @param bandNums : array of band numbers to extract from raster
 *   and include in the GDAL dataset (0 based)
 * @param excludeNodataValues : array of zero, nonzero where if non-zero,
 *   ignore nodata values for the band
 * @param count : number of elements in bandNums
 * @param rtn_drv : is set to the GDAL driver object
 * @param destroy_rtn_drv : if non-zero, caller must destroy the MEM driver
 *
 * @return GDAL dataset using GDAL MEM driver
 */
GDALDatasetH
rt_raster_to_gdal_mem(rt_raster raster,
		      const char *srs,
		      uint32_t *bandNums,
		      int *excludeNodataValues,
		      int count,
		      GDALDriverH *rtn_drv,
		      int *destroy_rtn_drv)
{
	GDALDriverH drv = NULL;
	GDALDatasetH ds = NULL;
	double gt[6] = {0.0};
	CPLErr cplerr;
	GDALDataType gdal_pt = GDT_Unknown;
	GDALRasterBandH band;
	void *pVoid;
	char *pszDataPointer;
	char szGDALOption[50];
	char *apszOptions[4];
	double nodata = 0.0;
	int allocBandNums = 0;
	int allocNodataValues = 0;
	int destroy_drv = 0;

	int i;
	uint32_t numBands;
	uint32_t width = 0;
	uint32_t height = 0;
	rt_band rtband = NULL;
	rt_pixtype pt = PT_END;
	struct _rti_gdal_mem_cleanup_state cleanup_local = {0};
	struct _rti_gdal_mem_cleanup_state *cleanup_state = NULL;

	assert(NULL != raster);
	assert(NULL != rtn_drv);
	assert(NULL != destroy_rtn_drv);

	*rtn_drv = NULL;
	*destroy_rtn_drv = 0;

	/* store raster in GDAL MEM raster */
	if (!rt_util_gdal_driver_registered("MEM"))
	{
		RASTER_DEBUG(4, "Registering MEM driver");
		GDALRegister_MEM();
		destroy_drv = 1;
	}
	drv = GDALGetDriverByName("MEM");
	if (NULL == drv)
	{
		rterror("Could not load the MEM GDAL driver");
		return 0;
	}

	/* unload driver from GDAL driver manager */
	if (destroy_drv)
	{
		RASTER_DEBUG(4, "Deregistering MEM driver");
		GDALDeregisterDriver(drv);
	}

	/* Register before GDALCreate and band pixel reads so rterror() longjmp closes ds/drv. */
	cleanup_local.drv = drv;
	cleanup_local.destroy_drv = destroy_drv;
	cleanup_state = (struct _rti_gdal_mem_cleanup_state *)rt_register_cleanup(
	    &cleanup_local, sizeof(cleanup_local), _rti_gdal_mem_cleanup);
	rt_util_gdal_register_open_cleanup(&cleanup_state->gdal_node, _rti_gdal_mem_cleanup, cleanup_state);

	width = rt_raster_get_width(raster);
	height = rt_raster_get_height(raster);
	ds = GDALCreate(drv, "", width, height, 0, GDT_Byte, NULL);
	if (NULL == ds)
	{
		rterror("Could not create a GDALDataset to convert into");
		return _rti_gdal_mem_fail(cleanup_state, rtn_drv, destroy_rtn_drv, NULL, 0, NULL, 0);
	}
	cleanup_state->ds = ds;

	/* add geotransform */
	rt_raster_get_geotransform_matrix(raster, gt);
	cplerr = GDALSetGeoTransform(ds, gt);
	if (cplerr != CE_None)
	{
		rterror("Could not set geotransformation");
		return _rti_gdal_mem_fail(cleanup_state, rtn_drv, destroy_rtn_drv, NULL, 0, NULL, 0);
	}

	/* set spatial reference */
	if (NULL != srs && strlen(srs))
	{
		char *_srs = rt_util_gdal_convert_sr(srs, 0);
		if (_srs == NULL)
		{
			rterror("Could not convert srs to GDAL accepted format");
			return _rti_gdal_mem_fail(cleanup_state, rtn_drv, destroy_rtn_drv, NULL, 0, NULL, 0);
		}

		cplerr = GDALSetProjection(ds, _srs);
		CPLFree(_srs);
		if (cplerr != CE_None)
		{
			rterror("Could not set projection");
			return _rti_gdal_mem_fail(cleanup_state, rtn_drv, destroy_rtn_drv, NULL, 0, NULL, 0);
		}
		RASTER_DEBUGF(3, "Projection set to: %s", GDALGetProjectionRef(ds));
	}

	/* process bandNums */
	numBands = rt_raster_get_num_bands(raster);
	if (NULL != bandNums && count > 0)
	{
		for (i = 0; i < count; i++)
		{
			if (bandNums[i] >= numBands)
			{
				rterror("The band index %d is invalid", bandNums[i]);
				return _rti_gdal_mem_fail(cleanup_state, rtn_drv, destroy_rtn_drv, NULL, 0, NULL, 0);
			}
		}
	}
	else
	{
		count = numBands;
		bandNums = (uint32_t *)rtalloc(sizeof(uint32_t) * count);
		if (NULL == bandNums)
		{
			rterror("Could not allocate memory for band indices");
			return _rti_gdal_mem_fail(cleanup_state, rtn_drv, destroy_rtn_drv, NULL, 0, NULL, 0);
		}
		allocBandNums = 1;
		for (i = 0; i < count; i++)
			bandNums[i] = i;
	}

	/* process exclude_nodata_values */
	if (NULL == excludeNodataValues)
	{
		excludeNodataValues = (int *)rtalloc(sizeof(int) * count);
		if (NULL == excludeNodataValues)
		{
			rterror("Could not allocate memory for NODATA flags");
			return _rti_gdal_mem_fail(
			    cleanup_state, rtn_drv, destroy_rtn_drv, bandNums, allocBandNums, NULL, 0);
		}
		allocNodataValues = 1;
		for (i = 0; i < count; i++)
			excludeNodataValues[i] = 1;
	}

	/* add band(s) */
	for (i = 0; i < count; i++)
	{
		rtband = rt_raster_get_band(raster, bandNums[i]);
		if (NULL == rtband)
		{
			rterror("Could not get requested band index %d", bandNums[i]);
			return _rti_gdal_mem_fail(cleanup_state,
						  rtn_drv,
						  destroy_rtn_drv,
						  bandNums,
						  allocBandNums,
						  excludeNodataValues,
						  allocNodataValues);
		}

		bool convert_band = false;

		pt = rt_band_get_pixtype(rtband);
		gdal_pt = rt_util_pixtype_to_gdal_datatype(pt);
#if POSTGIS_GDAL_VERSION < 30700
		if (pt == PT_8BSI)
			convert_band = true;
#endif
#if POSTGIS_GDAL_VERSION < 31100
		if (pt == PT_16BF)
		{
			gdal_pt = GDT_Float32;
			convert_band = true;
		}
#endif
		if (gdal_pt == GDT_Unknown)
			rtwarn("rt_raster_to_gdal_mem: Unknown pixel type for band");

		if (!convert_band)
		{
			pVoid = rt_band_get_data(rtband);
			if (NULL == pVoid)
			{
				rterror("Could not retrieve band data");
				return _rti_gdal_mem_fail(cleanup_state,
							  rtn_drv,
							  destroy_rtn_drv,
							  bandNums,
							  allocBandNums,
							  excludeNodataValues,
							  allocNodataValues);
			}
			RASTER_DEBUGF(4, "Band data is at pos %p", pVoid);

			pszDataPointer = (char *)rtalloc(20 * sizeof(char));
			sprintf(pszDataPointer, "%p", pVoid);
			RASTER_DEBUGF(4, "rt_raster_to_gdal_mem: szDatapointer is %p", pszDataPointer);

			if (strncasecmp(pszDataPointer, "0x", 2) == 0)
				sprintf(szGDALOption, "DATAPOINTER=%s", pszDataPointer);
			else
				sprintf(szGDALOption, "DATAPOINTER=0x%s", pszDataPointer);

			RASTER_DEBUG(3, "Storing info for GDAL MEM raster band");

			apszOptions[0] = szGDALOption;
			apszOptions[1] = NULL; /* pixel offset, not needed */
			apszOptions[2] = NULL; /* line offset, not needed */
			apszOptions[3] = NULL;

			/* free */
			rtdealloc(pszDataPointer);

			/* add band */
			if (GDALAddBand(ds, gdal_pt, apszOptions) == CE_Failure)
			{
				rterror("Could not add GDAL raster band");
				return _rti_gdal_mem_fail(cleanup_state,
							  rtn_drv,
							  destroy_rtn_drv,
							  bandNums,
							  allocBandNums,
							  excludeNodataValues,
							  allocNodataValues);
			}
		}
		else
		{
			/* add band */
			if (GDALAddBand(ds, gdal_pt, NULL) == CE_Failure)
			{
				rterror("Could not add GDAL raster band");
				return _rti_gdal_mem_fail(cleanup_state,
							  rtn_drv,
							  destroy_rtn_drv,
							  bandNums,
							  allocBandNums,
							  excludeNodataValues,
							  allocNodataValues);
			}
		}

		/* check band count */
		if (GDALGetRasterCount(ds) != i + 1)
		{
			rterror("Error creating GDAL MEM raster band");
			return _rti_gdal_mem_fail(cleanup_state,
						  rtn_drv,
						  destroy_rtn_drv,
						  bandNums,
						  allocBandNums,
						  excludeNodataValues,
						  allocNodataValues);
		}

		/* get new band */
		band = NULL;
		band = GDALGetRasterBand(ds, i + 1);
		if (NULL == band)
		{
			rterror("Could not get GDAL band for additional processing");
			return _rti_gdal_mem_fail(cleanup_state,
						  rtn_drv,
						  destroy_rtn_drv,
						  bandNums,
						  allocBandNums,
						  excludeNodataValues,
						  allocNodataValues);
		}

#if POSTGIS_GDAL_VERSION < 31100
		if (convert_band && !_rti_gdal_mem_write_converted_band(rtband, band, pt, gdal_pt, width, height))
		{
			return _rti_gdal_mem_fail(cleanup_state,
						  rtn_drv,
						  destroy_rtn_drv,
						  bandNums,
						  allocBandNums,
						  excludeNodataValues,
						  allocNodataValues);
		}
#endif

		/* Add nodata value for band */
		if (rt_band_get_hasnodata_flag(rtband) != FALSE && excludeNodataValues[i])
		{
			rt_band_get_nodata(rtband, &nodata);
			if (GDALSetRasterNoDataValue(band, nodata) != CE_None)
				rtwarn("rt_raster_to_gdal_mem: Could not set nodata value for band");
			RASTER_DEBUGF(3, "nodata value set to %f", GDALGetRasterNoDataValue(band, NULL));
		}

#if POSTGIS_DEBUG_LEVEL > 3
		{
			GDALRasterBandH _grb = NULL;
			double _min;
			double _max;
			double _mean;
			double _stddev;

			_grb = GDALGetRasterBand(ds, i + 1);
			GDALComputeRasterStatistics(_grb, FALSE, &_min, &_max, &_mean, &_stddev, NULL, NULL);
			RASTER_DEBUGF(4, "GDAL Band %d stats: %f, %f, %f, %f", i + 1, _min, _max, _mean, _stddev);
		}
#endif
	}

	/* necessary??? */
	GDALFlushCache(ds);

	if (allocBandNums)
		rtdealloc(bandNums);
	if (allocNodataValues)
		rtdealloc(excludeNodataValues);

	rt_util_gdal_unregister_open_cleanup(&cleanup_state->gdal_node);
	cleanup_state->ds = NULL;
	cleanup_state->drv = NULL;
	cleanup_state->destroy_drv = 0;

	*rtn_drv = drv;
	*destroy_rtn_drv = destroy_drv;

	return ds;
}

/******************************************************************************
 * rt_raster_from_gdal_dataset()
 ******************************************************************************/

void
rt_raster_destroy_with_bands(rt_raster raster)
{
	uint16_t band_count;

	if (!raster)
		return;

	band_count = rt_raster_get_num_bands(raster);
	/* rt_raster_destroy() frees the band array but does not own its bands. */
	for (uint16_t i = 0; i < band_count; i++)
		rt_band_destroy(rt_raster_get_band(raster, i));
	rt_raster_destroy(raster);
}

/**
 * Return a raster from a GDAL dataset
 *
 * @param ds : the GDAL dataset to convert to a raster
 *
 * @return raster or NULL
 */
rt_raster
rt_raster_from_gdal_dataset(GDALDatasetH ds)
{
	rt_raster rast = NULL;
	double gt[6] = {0};
	CPLErr cplerr;
	uint32_t width = 0;
	uint32_t height = 0;
	uint32_t numBands = 0;
	uint32_t i = 0;
	char *authname = NULL;
	char *authcode = NULL;

	GDALRasterBandH gdband = NULL;
	GDALDataType gdpixtype = GDT_Unknown;
	rt_band band;
	int32_t idx;
	rt_pixtype pt = PT_END;
	uint32_t ptlen = 0;
	int hasnodata = 0;
	double nodataval;

	int x;
	int y;

	uint32_t nXBlocks, nYBlocks;
	int nXBlockSize, nYBlockSize;
	uint32_t iXBlock, iYBlock;
	uint32_t nXValid, nYValid;
	uint32_t iY;

	uint8_t *values = NULL;
	size_t valueslen = 0;
	uint8_t *ptr = NULL;

	assert(NULL != ds);

	/* raster size */
	width = GDALGetRasterXSize(ds);
	height = GDALGetRasterYSize(ds);
	RASTER_DEBUGF(3, "Raster dimensions (width x height): %d x %d", width, height);

	/* create new raster */
	RASTER_DEBUG(3, "Creating new raster");
	rast = rt_raster_new(width, height);
	if (NULL == rast)
	{
		rterror("Out of memory allocating new raster");
		return NULL;
	}
	RASTER_DEBUGF(3, "Created raster dimensions (width x height): %d x %d", rast->width, rast->height);

	/* get raster attributes */
	cplerr = GDALGetGeoTransform(ds, gt);
	if (cplerr != CE_None)
	{
		RASTER_DEBUG(4, "Using default geotransform matrix (0, 1, 0, 0, 0, -1)");
		gt[0] = 0;
		gt[1] = 1;
		gt[2] = 0;
		gt[3] = 0;
		gt[4] = 0;
		gt[5] = -1;
	}

	/* apply raster attributes */
	rt_raster_set_geotransform_matrix(rast, gt);

	RASTER_DEBUGF(3, "Raster geotransform (%f, %f, %f, %f, %f, %f)", gt[0], gt[1], gt[2], gt[3], gt[4], gt[5]);

	/* srid */
	if ((rt_util_gdal_sr_auth_info(ds, &authname, &authcode)))
	{
		if (authname != NULL && strcmp(authname, "EPSG") == 0 && authcode != NULL)
		{
			rt_raster_set_srid(rast, atoi(authcode));
			RASTER_DEBUGF(3, "New raster's SRID = %d", rast->srid);
		}

		if (authname != NULL)
			rtdealloc(authname);
		if (authcode != NULL)
			rtdealloc(authcode);
	}

	numBands = GDALGetRasterCount(ds);

#if POSTGIS_DEBUG_LEVEL > 3
	for (i = 1; i <= numBands; i++)
	{
		GDALRasterBandH _grb = NULL;
		double _min;
		double _max;
		double _mean;
		double _stddev;

		_grb = GDALGetRasterBand(ds, i);
		GDALComputeRasterStatistics(_grb, FALSE, &_min, &_max, &_mean, &_stddev, NULL, NULL);
		RASTER_DEBUGF(4, "GDAL Band %d stats: %f, %f, %f, %f", i, _min, _max, _mean, _stddev);
	}
#endif

	/* copy bands */
	for (i = 1; i <= numBands; i++)
	{
		/* Poll while copying outside GDAL progress callbacks. */
		LW_ON_INTERRUPT(rt_raster_destroy_with_bands(rast); return NULL);
		RASTER_DEBUGF(3, "Processing band %d of %d", i, numBands);
		gdband = NULL;
		gdband = GDALGetRasterBand(ds, i);
		if (NULL == gdband)
		{
			rterror("Could not get GDAL band");
			rt_raster_destroy_with_bands(rast);
			return NULL;
		}
		RASTER_DEBUGF(4, "gdband @ %p", gdband);

		/* pixtype */
		gdpixtype = GDALGetRasterDataType(gdband);
		RASTER_DEBUGF(
		    4, "gdpixtype, size = %s, %d", GDALGetDataTypeName(gdpixtype), GDALGetDataTypeSizeBytes(gdpixtype));
		pt = rt_util_gdal_datatype_to_pixtype(gdpixtype);
		if (pt == PT_END)
		{
			rterror("Unknown pixel type for GDAL band");
			rt_raster_destroy_with_bands(rast);
			return NULL;
		}
		{
			int _ptlen = rt_pixtype_size_for(__func__, pt);
			if (_ptlen < 1)
			{
				rt_raster_destroy_with_bands(rast);
				return NULL;
			}
			ptlen = (uint32_t)_ptlen;
		}

		/* size: width and height */
		width = GDALGetRasterBandXSize(gdband);
		height = GDALGetRasterBandYSize(gdband);
		RASTER_DEBUGF(3, "GDAL band dimensions (width x height): %d x %d", width, height);

		/* nodata */
		nodataval = GDALGetRasterNoDataValue(gdband, &hasnodata);
		RASTER_DEBUGF(3, "(hasnodata, nodataval) = (%d, %f)", hasnodata, nodataval);

		/* create band object */
		idx = hasnodata ? rt_raster_generate_nodata_band(rast, pt, nodataval, rt_raster_get_num_bands(rast))
				: rt_raster_generate_new_band(rast, pt, 0, 0, 0, rt_raster_get_num_bands(rast));
		if (idx < 0)
		{
			rterror("Could not allocate memory for raster band");
			rt_raster_destroy_with_bands(rast);
			return NULL;
		}
		band = rt_raster_get_band(rast, idx);
		RASTER_DEBUGF(3, "Created band of dimension (width x height): %d x %d", band->width, band->height);

		/* this makes use of GDAL's "natural" blocks */
		GDALGetBlockSize(gdband, &nXBlockSize, &nYBlockSize);
		if (!rt_gdal_block_buffer_size(__func__, nXBlockSize, nYBlockSize, ptlen, &valueslen))
		{
			rt_raster_destroy_with_bands(rast);
			return NULL;
		}
		nXBlocks = (width + nXBlockSize - 1) / nXBlockSize;
		nYBlocks = (height + nYBlockSize - 1) / nYBlockSize;
		RASTER_DEBUGF(4, "(nXBlockSize, nYBlockSize) = (%d, %d)", nXBlockSize, nYBlockSize);
		RASTER_DEBUGF(4, "(nXBlocks, nYBlocks) = (%d, %d)", nXBlocks, nYBlocks);

		/* allocate memory for values */
		values = rtalloc(valueslen);
		if (values == NULL)
		{
			rterror("Could not allocate memory for GDAL band pixel values");
			rt_raster_destroy_with_bands(rast);
			return NULL;
		}
		RASTER_DEBUGF(3, "values @ %p of length = %zu", values, valueslen);

		for (iYBlock = 0; iYBlock < nYBlocks; iYBlock++)
		{
			for (iXBlock = 0; iXBlock < nXBlocks; iXBlock++)
			{
				LW_ON_INTERRUPT(rtdealloc(values); rt_raster_destroy_with_bands(rast); return NULL);
				x = iXBlock * nXBlockSize;
				y = iYBlock * nYBlockSize;
				RASTER_DEBUGF(4, "(iXBlock, iYBlock) = (%d, %d)", iXBlock, iYBlock);
				RASTER_DEBUGF(4, "(x, y) = (%d, %d)", x, y);

				memset(values, 0, valueslen);

				/* valid block width */
				if ((iXBlock + 1) * nXBlockSize > width)
					nXValid = width - (iXBlock * nXBlockSize);
				else
					nXValid = nXBlockSize;

				/* valid block height */
				if ((iYBlock + 1) * nYBlockSize > height)
					nYValid = height - (iYBlock * nYBlockSize);
				else
					nYValid = nYBlockSize;

				RASTER_DEBUGF(4, "(nXValid, nYValid) = (%d, %d)", nXValid, nYValid);

				cplerr = GDALRasterIO(
				    gdband, GF_Read, x, y, nXValid, nYValid, values, nXValid, nYValid, gdpixtype, 0, 0);
				if (cplerr != CE_None)
				{
					rterror("Could not get data from GDAL raster");
					rtdealloc(values);
					rt_raster_destroy_with_bands(rast);
					return NULL;
				}

				/* if block width is same as raster width, shortcut */
				if (nXBlocks == 1 && nYBlockSize > 1 && nXValid == width)
				{
					if (nYValid > 0 && nXValid > UINT32_MAX / nYValid)
					{
						rterror("GDAL block pixel count is too large");
						rtdealloc(values);
						rt_raster_destroy(rast);
						return NULL;
					}
					uint32_t valid_pixels = nXValid * nYValid;
					x = 0;
					y = nYBlockSize * iYBlock;

					RASTER_DEBUGF(4,
						      "Setting set of pixel lines at (%d, %d) for %d pixels",
						      x,
						      y,
						      valid_pixels);
					if (!rt_band_set_pixel_line(band, x, y, values, valid_pixels))
					{
						rterror("Could not set raster band pixels");
						rtdealloc(values);
						rt_raster_destroy(rast);
						return NULL;
					}
				}
				else
				{
					ptr = values;
					x = nXBlockSize * iXBlock;
					for (iY = 0; iY < nYValid; iY++)
					{
						y = iY + (nYBlockSize * iYBlock);

						RASTER_DEBUGF(
						    4, "Setting pixel line at (%d, %d) for %d pixels", x, y, nXValid);
						if (!rt_band_set_pixel_line(band, x, y, ptr, nXValid))
						{
							rterror("Could not set raster band pixels");
							rtdealloc(values);
							rt_raster_destroy(rast);
							return NULL;
						}
						ptr += (nXValid * ptlen);
					}
				}
			}
		}

		/* free memory */
		rtdealloc(values);
	}

	return rast;
}

/******************************************************************************
 * rt_raster_gdal_rasterize()
 ******************************************************************************/

typedef struct _rti_rasterize_arg_t *_rti_rasterize_arg;
struct _rti_rasterize_arg_t {
	uint8_t noband;

	uint32_t numbands;

	OGRSpatialReferenceH src_sr;

	rt_pixtype *pixtype;
	double *init;
	double *nodata;
	uint8_t *hasnodata;
	double *value;
	int *bandlist;
};

static _rti_rasterize_arg
_rti_rasterize_arg_init()
{
	_rti_rasterize_arg arg = NULL;

	arg = rtalloc(sizeof(struct _rti_rasterize_arg_t));
	if (arg == NULL)
	{
		rterror("Could not allocate memory for _rti_rasterize_arg");
		return NULL;
	}

	arg->noband = 0;

	arg->numbands = 0;

	arg->src_sr = NULL;

	arg->pixtype = NULL;
	arg->init = NULL;
	arg->nodata = NULL;
	arg->hasnodata = NULL;
	arg->value = NULL;
	arg->bandlist = NULL;

	return arg;
}

static void
_rti_rasterize_arg_destroy(_rti_rasterize_arg arg)
{
	if (arg->noband)
	{
		if (arg->pixtype != NULL)
			rtdealloc(arg->pixtype);
		if (arg->init != NULL)
			rtdealloc(arg->init);
		if (arg->nodata != NULL)
			rtdealloc(arg->nodata);
		if (arg->hasnodata != NULL)
			rtdealloc(arg->hasnodata);
		if (arg->value != NULL)
			rtdealloc(arg->value);
	}

	if (arg->bandlist != NULL)
		rtdealloc(arg->bandlist);

	if (arg->src_sr != NULL)
		OSRDestroySpatialReference(arg->src_sr);

	rtdealloc(arg);
}

/**
 * Return a raster of the provided geometry
 *
 * @param wkb : WKB representation of the geometry to convert
 * @param wkb_len : length of the WKB representation of the geometry
 * @param srs : the geometry's coordinate system in OGC WKT
 * @param num_bands : number of bands in the output raster
 * @param pixtype : data type of each band
 * @param init : array of values to initialize each band with
 * @param value : array of values for pixels of geometry
 * @param nodata : array of nodata values for each band
 * @param hasnodata : array flagging the presence of nodata for each band
 * @param width : the number of columns of the raster
 * @param height : the number of rows of the raster
 * @param scale_x : the pixel width of the raster
 * @param scale_y : the pixel height of the raster
 * @param ul_xw : the X value of upper-left corner of the raster
 * @param ul_yw : the Y value of upper-left corner of the raster
 * @param grid_xw : the X value of point on grid to align raster to
 * @param grid_yw : the Y value of point on grid to align raster to
 * @param skew_x : the X skew of the raster
 * @param skew_y : the Y skew of the raster
 * @param options : array of options.  only option is "ALL_TOUCHED"
 *
 * @return the raster of the provided geometry or NULL
 */
rt_raster
rt_raster_gdal_rasterize(const unsigned char *wkb,
			 uint32_t wkb_len,
			 const char *srs,
			 uint32_t num_bands,
			 rt_pixtype *pixtype,
			 double *init,
			 double *value,
			 double *nodata,
			 uint8_t *hasnodata,
			 int *width,
			 int *height,
			 double *scale_x,
			 double *scale_y,
			 double *ul_xw,
			 double *ul_yw,
			 double *grid_xw,
			 double *grid_yw,
			 double *skew_x,
			 double *skew_y,
			 char **options)
{
	rt_raster rast = NULL;
	uint32_t i = 0;
	bool success = true;

	_rti_rasterize_arg arg = NULL;

	int _dim[2] = {0};
	double _scale[2] = {0};
	double _skew[2] = {0};

	OGRErr ogrerr;
	OGRGeometryH src_geom;
	OGREnvelope src_env;
	rt_envelope extent;
	OGRwkbGeometryType wkbtype = wkbUnknown;

	int ul_user = 0;

	CPLErr cplerr;
	double _gt[6] = {0};
	GDALDriverH _drv = NULL;
	int unload_drv = 0;
	GDALDatasetH _ds = NULL;
	GDALRasterBandH _band = NULL;

	uint16_t _width;
	uint16_t _height;

	RASTER_DEBUG(3, "starting");

	assert(NULL != wkb);
	assert(0 != wkb_len);

	/* internal variables */
	arg = _rti_rasterize_arg_init();
	if (arg == NULL)
	{
		rterror("Could not initialize internal variables");
		return NULL;
	}

	/* no bands, raster is a mask */
	if (num_bands < 1)
	{
		arg->noband = 1;
		arg->numbands = 1;

		arg->pixtype = (rt_pixtype *)rtalloc(sizeof(rt_pixtype));
		arg->pixtype[0] = PT_8BUI;

		arg->init = (double *)rtalloc(sizeof(double));
		arg->init[0] = 0;

		arg->nodata = (double *)rtalloc(sizeof(double));
		arg->nodata[0] = 0;

		arg->hasnodata = (uint8_t *)rtalloc(sizeof(uint8_t));
		arg->hasnodata[0] = 1;

		arg->value = (double *)rtalloc(sizeof(double));
		arg->value[0] = 1;
	}
	else
	{
		arg->noband = 0;
		arg->numbands = num_bands;

		arg->pixtype = pixtype;
		arg->init = init;
		arg->nodata = nodata;
		arg->hasnodata = hasnodata;
		arg->value = value;
	}

	/* OGR spatial reference */
	if (NULL != srs && strlen(srs))
	{
		arg->src_sr = OSRNewSpatialReference(NULL);
		if (OSRSetFromUserInput(arg->src_sr, srs) != OGRERR_NONE)
		{
			rterror("Could not create OSR spatial reference using the provided srs: %s", srs);
			_rti_rasterize_arg_destroy(arg);
			return NULL;
		}
	}

	/* convert WKB to OGR Geometry */
	ogrerr = OGR_G_CreateFromWkb((unsigned char *)wkb, arg->src_sr, &src_geom, wkb_len);
	if (ogrerr != OGRERR_NONE)
	{
		rterror("Could not create OGR Geometry from WKB");

		_rti_rasterize_arg_destroy(arg);
		/* OGRCleanupAll(); */

		return NULL;
	}

	/* OGR Geometry is empty */
	if (OGR_G_IsEmpty(src_geom))
	{
		rtinfo("Geometry provided is empty. Returning empty raster");

		OGR_G_DestroyGeometry(src_geom);
		_rti_rasterize_arg_destroy(arg);
		/* OGRCleanupAll(); */

		return rt_raster_new(0, 0);
	}

	/* get envelope */
	OGR_G_GetEnvelope(src_geom, &src_env);
	rt_util_from_ogr_envelope(src_env, &extent);

	RASTER_DEBUGF(
	    3, "Suggested raster envelope: %f, %f, %f, %f", extent.MinX, extent.MinY, extent.MaxX, extent.MaxY);

	/* user-defined scale */
	if ((NULL != scale_x) && (NULL != scale_y) && (FLT_NEQ(*scale_x, 0.0)) && (FLT_NEQ(*scale_y, 0.0)))
	{
		/* for now, force scale to be in left-right, top-down orientation */
		_scale[0] = fabs(*scale_x);
		_scale[1] = fabs(*scale_y);
	}
	/* user-defined width/height */
	else if ((NULL != width) && (NULL != height) && (*width != 0) && (*height != 0))
	{
		_dim[0] = abs(*width);
		_dim[1] = abs(*height);

		if (FLT_NEQ(extent.MaxX, extent.MinX))
			_scale[0] = fabs((extent.MaxX - extent.MinX) / _dim[0]);
		else
			_scale[0] = 1.;

		if (FLT_NEQ(extent.MaxY, extent.MinY))
			_scale[1] = fabs((extent.MaxY - extent.MinY) / _dim[1]);
		else
			_scale[1] = 1.;
	}
	else
	{
		rterror("Values must be provided for width and height or X and Y of scale");

		OGR_G_DestroyGeometry(src_geom);
		_rti_rasterize_arg_destroy(arg);
		/* OGRCleanupAll(); */

		return NULL;
	}
	RASTER_DEBUGF(3, "scale (x, y) = %f, %f", _scale[0], -1 * _scale[1]);
	RASTER_DEBUGF(3, "dim (x, y) = %d, %d", _dim[0], _dim[1]);

	/* user-defined skew */
	if (NULL != skew_x)
	{
		_skew[0] = *skew_x;

		/*
			negative scale-x affects skew
			for now, force skew to be in left-right, top-down orientation
		*/
		if (NULL != scale_x && *scale_x < 0.)
		{
			_skew[0] *= -1;
		}
	}
	if (NULL != skew_y)
	{
		_skew[1] = *skew_y;

		/*
			positive scale-y affects skew
			for now, force skew to be in left-right, top-down orientation
		*/
		if (NULL != scale_y && *scale_y > 0.)
		{
			_skew[1] *= -1;
		}
	}

	/*
		if geometry is a point, a linestring or set of either and bounds not set,
		increase extent by a pixel to avoid missing points on border

		a whole pixel is used instead of half-pixel due to backward
		compatibility with GDAL 1.6, 1.7 and 1.8.  1.9+ works fine with half-pixel.
	*/
	wkbtype = wkbFlatten(OGR_G_GetGeometryType(src_geom));
#if GDAL_VERSION_NUM >= GDAL_COMPUTE_VERSION(3, 14, 0)
	/*
	 * GDAL 3.14 rasterizes curve line types as their linear counterparts. Use
	 * the same type mapping for extent padding so native and pre-linearized
	 * curves receive identical bounds.
	 */
	wkbtype = wkbFlatten(OGR_GT_GetLinear(wkbtype));
#endif
	if (((wkbtype == wkbPoint) || (wkbtype == wkbMultiPoint) || (wkbtype == wkbLineString) ||
	     (wkbtype == wkbMultiLineString)) &&
	    _dim[0] == 0 && _dim[1] == 0)
	{

#if POSTGIS_GDAL_VERSION > 10800

		RASTER_DEBUG(3, "Adjusting extent for GDAL > 1.8 by half the scale on X-axis");
		extent.MinX -= (_scale[0] / 2.);
		extent.MaxX += (_scale[0] / 2.);

		RASTER_DEBUG(3, "Adjusting extent for GDAL > 1.8 by half the scale on Y-axis");
		extent.MinY -= (_scale[1] / 2.);
		extent.MaxY += (_scale[1] / 2.);

#else

		RASTER_DEBUG(3, "Adjusting extent for GDAL <= 1.8 by the scale on X-axis");
		extent.MinX -= _scale[0];
		extent.MaxX += _scale[0];

		RASTER_DEBUG(3, "Adjusting extent for GDAL <= 1.8 by the scale on Y-axis");
		extent.MinY -= _scale[1];
		extent.MaxY += _scale[1];

#endif

		RASTER_DEBUGF(3, "Adjusted extent: %f, %f, %f, %f", extent.MinX, extent.MinY, extent.MaxX, extent.MaxY);

		extent.UpperLeftX = extent.MinX;
		extent.UpperLeftY = extent.MaxY;
	}

	/* reprocess extent if skewed */
	if (FLT_NEQ(_skew[0], 0.0) || FLT_NEQ(_skew[1], 0.0))
	{
		rt_raster skewedrast;

		RASTER_DEBUG(3, "Computing skewed extent's envelope");

		skewedrast = rt_raster_compute_skewed_raster(extent, _skew, _scale);
		if (skewedrast == NULL)
		{
			rterror("Could not compute skewed raster");

			OGR_G_DestroyGeometry(src_geom);
			_rti_rasterize_arg_destroy(arg);
			/* OGRCleanupAll(); */

			return NULL;
		}

		_dim[0] = skewedrast->width;
		_dim[1] = skewedrast->height;

		extent.UpperLeftX = skewedrast->ipX;
		extent.UpperLeftY = skewedrast->ipY;

		rt_raster_destroy(skewedrast);
	}

	/* raster dimensions */
	if (!_dim[0])
		_dim[0] = (int)fmax((fabs(extent.MaxX - extent.MinX) + (_scale[0] / 2.)) / _scale[0], 1);
	if (!_dim[1])
		_dim[1] = (int)fmax((fabs(extent.MaxY - extent.MinY) + (_scale[1] / 2.)) / _scale[1], 1);

	/* temporary raster */
	rast = rt_raster_new(_dim[0], _dim[1]);
	if (rast == NULL)
	{
		rterror("Out of memory allocating temporary raster");

		OGR_G_DestroyGeometry(src_geom);
		_rti_rasterize_arg_destroy(arg);
		/* OGRCleanupAll(); */

		return NULL;
	}

	/* set raster's spatial attributes */
	rt_raster_set_offsets(rast, extent.UpperLeftX, extent.UpperLeftY);
	rt_raster_set_scale(rast, _scale[0], -1 * _scale[1]);
	rt_raster_set_skews(rast, _skew[0], _skew[1]);

	rt_raster_get_geotransform_matrix(rast, _gt);
	RASTER_DEBUGF(
	    3, "Temp raster's geotransform: %f, %f, %f, %f, %f, %f", _gt[0], _gt[1], _gt[2], _gt[3], _gt[4], _gt[5]);
	RASTER_DEBUGF(3, "Temp raster's dimensions (width x height): %d x %d", _dim[0], _dim[1]);

	/* user-specified upper-left corner */
	if (NULL != ul_xw && NULL != ul_yw)
	{
		ul_user = 1;

		RASTER_DEBUGF(4, "Using user-specified upper-left corner: %f, %f", *ul_xw, *ul_yw);

		/* set upper-left corner */
		rt_raster_set_offsets(rast, *ul_xw, *ul_yw);
		extent.UpperLeftX = *ul_xw;
		extent.UpperLeftY = *ul_yw;
	}
	else if (((NULL != ul_xw) && (NULL == ul_yw)) || ((NULL == ul_xw) && (NULL != ul_yw)))
	{
		rterror("Both X and Y upper-left corner values must be provided");

		rt_raster_destroy(rast);
		OGR_G_DestroyGeometry(src_geom);
		_rti_rasterize_arg_destroy(arg);
		/* OGRCleanupAll(); */

		return NULL;
	}

	/* alignment only considered if upper-left corner not provided */
	if (!ul_user && ((NULL != grid_xw) || (NULL != grid_yw)))
	{

		if (((NULL != grid_xw) && (NULL == grid_yw)) || ((NULL == grid_xw) && (NULL != grid_yw)))
		{
			rterror("Both X and Y alignment values must be provided");

			rt_raster_destroy(rast);
			OGR_G_DestroyGeometry(src_geom);
			_rti_rasterize_arg_destroy(arg);
			/* OGRCleanupAll(); */

			return NULL;
		}

		RASTER_DEBUGF(4, "Aligning extent to user-specified grid: %f, %f", *grid_xw, *grid_yw);

		do
		{
			double _r[2] = {0};
			double _w[2] = {0};

			/* raster is already aligned */
			if (DBL_EQ(*grid_xw, extent.UpperLeftX) && DBL_EQ(*grid_yw, extent.UpperLeftY))
			{
				RASTER_DEBUG(3, "Skipping raster alignment as it is already aligned to grid");
				break;
			}

			extent.UpperLeftX = rast->ipX;
			extent.UpperLeftY = rast->ipY;
			rt_raster_set_offsets(rast, *grid_xw, *grid_yw);

			/* process upper-left corner */
			if (!rt_raster_geopoint_to_cell(
				rast, extent.UpperLeftX, extent.UpperLeftY, &(_r[0]), &(_r[1]), NULL))
			{
				rterror("Could not compute raster pixel for spatial coordinates");

				rt_raster_destroy(rast);
				OGR_G_DestroyGeometry(src_geom);
				_rti_rasterize_arg_destroy(arg);
				/* OGRCleanupAll(); */

				return NULL;
			}

			if (!rt_raster_cell_to_geopoint(rast, _r[0], _r[1], &(_w[0]), &(_w[1]), NULL))
			{
				rterror("Could not compute spatial coordinates for raster pixel");

				rt_raster_destroy(rast);
				OGR_G_DestroyGeometry(src_geom);
				_rti_rasterize_arg_destroy(arg);
				/* OGRCleanupAll(); */

				return NULL;
			}

			/* shift occurred */
			if (FLT_NEQ(_w[0], extent.UpperLeftX))
			{
				if (NULL == width)
					rast->width++;
				else if (NULL == scale_x)
				{
					double _c[2] = {0};

					rt_raster_set_offsets(rast, extent.UpperLeftX, extent.UpperLeftY);

					/* get upper-right corner */
					if (!rt_raster_cell_to_geopoint(rast, rast->width, 0, &(_c[0]), &(_c[1]), NULL))
					{
						rterror("Could not compute spatial coordinates for raster pixel");

						rt_raster_destroy(rast);
						OGR_G_DestroyGeometry(src_geom);
						_rti_rasterize_arg_destroy(arg);
						/* OGRCleanupAll(); */

						return NULL;
					}

					rast->scaleX = fabs((_c[0] - _w[0]) / ((double)rast->width));
				}
			}
			if (FLT_NEQ(_w[1], extent.UpperLeftY))
			{
				if (NULL == height)
					rast->height++;
				else if (NULL == scale_y)
				{
					double _c[2] = {0};

					rt_raster_set_offsets(rast, extent.UpperLeftX, extent.UpperLeftY);

					/* get upper-right corner */
					if (!rt_raster_cell_to_geopoint(
						rast, 0, rast->height, &(_c[0]), &(_c[1]), NULL))
					{
						rterror("Could not compute spatial coordinates for raster pixel");

						rt_raster_destroy(rast);
						OGR_G_DestroyGeometry(src_geom);
						_rti_rasterize_arg_destroy(arg);
						/* OGRCleanupAll(); */

						return NULL;
					}

					rast->scaleY = -1 * fabs((_c[1] - _w[1]) / ((double)rast->height));
				}
			}

			rt_raster_set_offsets(rast, _w[0], _w[1]);
		} while (0);
	}

	/*
		after this point, rt_envelope extent is no longer used
	*/

	/* get key attributes from rast */
	_dim[0] = rast->width;
	_dim[1] = rast->height;
	rt_raster_get_geotransform_matrix(rast, _gt);

	/* scale-x is negative or scale-y is positive */
	if (((NULL != scale_x) && (*scale_x < 0.)) || ((NULL != scale_y) && (*scale_y > 0)))
	{
		double _w[2] = {0};

		/* negative scale-x */
		if ((NULL != scale_x) && (*scale_x < 0.))
		{
			RASTER_DEBUG(3, "Processing negative scale-x");

			if (!rt_raster_cell_to_geopoint(rast, _dim[0], 0, &(_w[0]), &(_w[1]), NULL))
			{
				rterror("Could not compute spatial coordinates for raster pixel");

				rt_raster_destroy(rast);
				OGR_G_DestroyGeometry(src_geom);
				_rti_rasterize_arg_destroy(arg);
				/* OGRCleanupAll(); */

				return NULL;
			}

			_gt[0] = _w[0];
			_gt[1] = *scale_x;

			/* check for skew */
			if (NULL != skew_x && FLT_NEQ(*skew_x, 0.0))
				_gt[2] = *skew_x;
		}
		/* positive scale-y */
		if ((NULL != scale_y) && (*scale_y > 0))
		{
			RASTER_DEBUG(3, "Processing positive scale-y");

			if (!rt_raster_cell_to_geopoint(rast, 0, _dim[1], &(_w[0]), &(_w[1]), NULL))
			{
				rterror("Could not compute spatial coordinates for raster pixel");

				rt_raster_destroy(rast);
				OGR_G_DestroyGeometry(src_geom);
				_rti_rasterize_arg_destroy(arg);
				/* OGRCleanupAll(); */

				return NULL;
			}

			_gt[3] = _w[1];
			_gt[5] = *scale_y;

			/* check for skew */
			if (NULL != skew_y && FLT_NEQ(*skew_y, 0.0))
				_gt[4] = *skew_y;
		}
	}

	rt_raster_destroy(rast);
	rast = NULL;

	RASTER_DEBUGF(
	    3, "Applied geotransform: %f, %f, %f, %f, %f, %f", _gt[0], _gt[1], _gt[2], _gt[3], _gt[4], _gt[5]);
	RASTER_DEBUGF(3, "Raster dimensions (width x height): %d x %d", _dim[0], _dim[1]);

	/* load GDAL mem */
	if (!rt_util_gdal_driver_registered("MEM"))
	{
		RASTER_DEBUG(4, "Registering MEM driver");
		GDALRegister_MEM();
		unload_drv = 1;
	}
	_drv = GDALGetDriverByName("MEM");
	if (NULL == _drv)
	{
		rterror("Could not load the MEM GDAL driver");

		OGR_G_DestroyGeometry(src_geom);
		_rti_rasterize_arg_destroy(arg);
		/* OGRCleanupAll(); */

		return NULL;
	}

	/* unload driver from GDAL driver manager */
	if (unload_drv)
	{
		RASTER_DEBUG(4, "Deregistering MEM driver");
		GDALDeregisterDriver(_drv);
	}

	_ds = GDALCreate(_drv, "", _dim[0], _dim[1], 0, GDT_Byte, NULL);
	if (NULL == _ds)
	{
		rterror("Could not create a GDALDataset to rasterize the geometry into");

		OGR_G_DestroyGeometry(src_geom);
		_rti_rasterize_arg_destroy(arg);
		/* OGRCleanupAll(); */
		if (unload_drv)
			GDALDestroyDriver(_drv);

		return NULL;
	}

	/* set geotransform */
	cplerr = GDALSetGeoTransform(_ds, _gt);
	if (cplerr != CE_None)
	{
		rterror("Could not set geotransform on GDALDataset");

		OGR_G_DestroyGeometry(src_geom);
		_rti_rasterize_arg_destroy(arg);
		/* OGRCleanupAll(); */

		GDALClose(_ds);
		if (unload_drv)
			GDALDestroyDriver(_drv);

		return NULL;
	}

	/* set SRS */
	if (NULL != arg->src_sr)
	{
		char *_srs = NULL;
		OSRExportToWkt(arg->src_sr, &_srs);

		cplerr = GDALSetProjection(_ds, _srs);
		CPLFree(_srs);
		if (cplerr != CE_None)
		{
			rterror("Could not set projection on GDALDataset");

			OGR_G_DestroyGeometry(src_geom);
			_rti_rasterize_arg_destroy(arg);
			/* OGRCleanupAll(); */

			GDALClose(_ds);
			if (unload_drv)
				GDALDestroyDriver(_drv);

			return NULL;
		}
	}

	/* set bands */
	for (i = 0; i < arg->numbands; i++)
	{
		success = true;

		do
		{
			/* add band */
			cplerr = GDALAddBand(_ds, rt_util_pixtype_to_gdal_datatype(arg->pixtype[i]), NULL);
			if (cplerr != CE_None)
			{
				rterror("Could not add band to GDALDataset");
				success = false;
				break;
			}

			_band = GDALGetRasterBand(_ds, i + 1);
			if (NULL == _band)
			{
				rterror("Could not get band %d from GDALDataset", i + 1);
				success = false;
				break;
			}

			/* nodata value */
			if (arg->hasnodata[i])
			{
				RASTER_DEBUGF(4, "Setting NODATA value of band %d to %f", i, arg->nodata[i]);
				cplerr = GDALSetRasterNoDataValue(_band, arg->nodata[i]);
				if (cplerr != CE_None)
				{
					rterror("Could not set nodata value");
					success = false;
					break;
				}
				RASTER_DEBUGF(4, "NODATA value set to %f", GDALGetRasterNoDataValue(_band, NULL));
			}

			/* initial value */
			cplerr = GDALFillRaster(_band, arg->init[i], 0);
			if (cplerr != CE_None)
			{
				rterror("Could not set initial value");
				success = false;
				break;
			}
		} while (0);

		if (!success)
		{

			OGR_G_DestroyGeometry(src_geom);
			_rti_rasterize_arg_destroy(arg);

			/* OGRCleanupAll(); */

			GDALClose(_ds);
			if (unload_drv)
				GDALDestroyDriver(_drv);

			return NULL;
		}
	}

	arg->bandlist = (int *)rtalloc(sizeof(int) * arg->numbands);
	for (i = 0; i < arg->numbands; i++)
		arg->bandlist[i] = i + 1;

	/* GDAL uses the first band's type for the whole working buffer.
	 * Burn runs of matching types together to preserve values and NoData. */
	i = 0;
	do
	{
		int *bands = arg->bandlist + i;
		double *values = arg->value + i;
		uint32_t count = 1;

		while (i + count < arg->numbands && arg->pixtype[i + count] == arg->pixtype[i])
			count++;

		cplerr =
		    GDALRasterizeGeometries(_ds, count, bands, 1, &src_geom, NULL, NULL, values, options, NULL, NULL);
		i += count;
	} while (cplerr == CE_None && i < arg->numbands);

	if (cplerr != CE_None)
	{
		rterror("Could not rasterize geometry");

		OGR_G_DestroyGeometry(src_geom);
		_rti_rasterize_arg_destroy(arg);
		/* OGRCleanupAll(); */

		GDALClose(_ds);
		if (unload_drv)
			GDALDestroyDriver(_drv);

		return NULL;
	}

	/* convert gdal dataset to raster */
	GDALFlushCache(_ds);
	RASTER_DEBUG(3, "Converting GDAL dataset to raster");
	rast = rt_raster_from_gdal_dataset(_ds);

	OGR_G_DestroyGeometry(src_geom);
	/* OGRCleanupAll(); */

	GDALClose(_ds);
	if (unload_drv)
		GDALDestroyDriver(_drv);

	if (NULL == rast)
	{
		rterror("Could not rasterize geometry");
		return NULL;
	}

	/* width, height */
	_width = rt_raster_get_width(rast);
	_height = rt_raster_get_height(rast);

	/* check each band for pixtype */
	for (i = 0; i < arg->numbands; i++)
	{
		uint8_t *data = NULL;
		rt_band band = NULL;
		rt_band oldband = NULL;

		double val = 0;
		bool nodata = false;
		uint32_t hasnodata = 0;
		double nodataval = 0;

		oldband = rt_raster_get_band(rast, i);
		if (!oldband)
		{
			rterror("Could not get band %d of output raster", i);
			_rti_rasterize_arg_destroy(arg);
			rt_raster_destroy(rast);
			return NULL;
		}

		/* band is of user-specified type */
		if (rt_band_get_pixtype(oldband) == arg->pixtype[i])
			continue;

		/* hasnodata, nodataval */
		hasnodata = rt_band_get_hasnodata_flag(oldband) != 0;
		if (hasnodata)
			rt_band_get_nodata(oldband, &nodataval);

		/* allocate data */
		{
			size_t datasize;
			int pixbytes = rt_pixtype_size_for(__func__, arg->pixtype[i]);
			if (!rt_band_data_size(__func__, _width, _height, pixbytes, SIZE_MAX, &datasize))
			{
				_rti_rasterize_arg_destroy(arg);
				rt_raster_destroy(rast);
				return NULL;
			}
			data = rtalloc(datasize);
			if (!data)
			{
				rterror("Could not allocate memory for band data");
				_rti_rasterize_arg_destroy(arg);
				rt_raster_destroy(rast);
				return NULL;
			}
			memset(data, 0, datasize);
		}

		/* create new band of correct type */
		band = rt_band_new_inline(_width, _height, arg->pixtype[i], hasnodata, nodataval, data);
		if (!band)
		{
			rterror("Could not create band");
			rtdealloc(data);
			_rti_rasterize_arg_destroy(arg);
			rt_raster_destroy(rast);
			return NULL;
		}

		/* give ownership of data to band */
		rt_band_set_ownsdata_flag(band, 1);

		/* copy pixel by pixel */
		for (uint16_t x = 0; x < _width; x++)
		{
			for (uint16_t y = 0; y < _height; y++)
			{
				if (!rt_band_get_pixel(oldband, x, y, &val, &nodata))
				{
					rterror("Could not get pixel value");
					_rti_rasterize_arg_destroy(arg);
					rt_raster_destroy(rast);
					rt_band_destroy(band);
					return NULL;
				}

				if (nodata)
					val = nodataval;

				if (!rt_band_set_pixel(band, x, y, val, NULL))
				{
					rterror("Could not set pixel value");
					_rti_rasterize_arg_destroy(arg);
					rt_raster_destroy(rast);
					rt_band_destroy(band);
					return NULL;
				}
			}
		}

		/* replace band */
		oldband = rt_raster_replace_band(rast, band, i);
		if (oldband == NULL)
		{
			rterror("Could not replace band %d of output raster", i);
			_rti_rasterize_arg_destroy(arg);
			rt_raster_destroy(rast);
			rt_band_destroy(band);
			return NULL;
		}

		/* free oldband */
		rt_band_destroy(oldband);
	}

	_rti_rasterize_arg_destroy(arg);

	RASTER_DEBUG(3, "done");

	return rast;
}

/******************************************************************************
 * rt_raster_from_two_rasters()
 ******************************************************************************/

/*
 * Return raster of computed extent specified extenttype applied
 * on two input rasters.  The raster returned should be freed by
 * the caller
 *
 * @param rast1 : the first raster
 * @param rast2 : the second raster
 * @param extenttype : type of extent for the output raster
 * @param *rtnraster : raster of computed extent
 * @param *offset : 4-element array indicating the X,Y offsets
 * for each raster. 0,1 for rast1 X,Y. 2,3 for rast2 X,Y.
 *
 * @return true if success, false if error
 */
bool
rt_raster_from_two_rasters(rt_raster rast1,
			   rt_raster rast2,
			   rt_extenttype extenttype,
			   rt_raster *rtnraster,
			   double *offset)
{
	int i;

	rt_raster _rast[2] = {rast1, rast2};
	double _offset[2][4] = {{0.}};
	uint16_t _dim[2][2] = {{0}};

	rt_raster raster = NULL;
	int dim[2] = {0};
	double gt[6] = {0.};

	assert(NULL != rast1);
	assert(NULL != rast2);
	assert(NULL != rtnraster);

	/* set rtnraster to NULL */
	*rtnraster = NULL;

	/* rasters must be aligned */
	if (!rt_raster_same_alignment(rast1, rast2, NULL))
	{
		rterror("The two rasters provided do not have the same alignment");
		return false;
	}

	/* dimensions */
	_dim[0][0] = rast1->width;
	_dim[0][1] = rast1->height;
	_dim[1][0] = rast2->width;
	_dim[1][1] = rast2->height;

	/* get raster offsets */
	if (!rt_raster_geopoint_to_cell(
		_rast[1], _rast[0]->ipX, _rast[0]->ipY, &(_offset[1][0]), &(_offset[1][1]), NULL))
	{
		rterror("Could not compute offsets of the second raster relative to the first raster");
		return false;
	}
	_offset[1][0] = -1 * _offset[1][0];
	_offset[1][1] = -1 * _offset[1][1];
	_offset[1][2] = _offset[1][0] + _dim[1][0] - 1;
	_offset[1][3] = _offset[1][1] + _dim[1][1] - 1;

	i = -1;
	switch (extenttype)
	{
	case ET_FIRST:
		i = 0;
		_offset[0][0] = 0.;
		_offset[0][1] = 0.;
		/* FALLTHROUGH */
	case ET_LAST:
	case ET_SECOND:
		if (i < 0)
		{
			i = 1;
			_offset[0][0] = -1 * _offset[1][0];
			_offset[0][1] = -1 * _offset[1][1];
			_offset[1][0] = 0.;
			_offset[1][1] = 0.;
		}

		dim[0] = _dim[i][0];
		dim[1] = _dim[i][1];
		raster = rt_raster_new(dim[0], dim[1]);
		if (raster == NULL)
		{
			rterror("Could not create output raster");
			return false;
		}
		rt_raster_set_srid(raster, _rast[i]->srid);
		rt_raster_get_geotransform_matrix(_rast[i], gt);
		rt_raster_set_geotransform_matrix(raster, gt);
		break;
	case ET_UNION: {
		double off[4] = {0};
		double width, height;

		rt_raster_get_geotransform_matrix(_rast[0], gt);
		RASTER_DEBUGF(4, "gt = (%f, %f, %f, %f, %f, %f)", gt[0], gt[1], gt[2], gt[3], gt[4], gt[5]);

		/* new raster upper left offset */
		off[0] = 0;
		if (_offset[1][0] < 0)
			off[0] = _offset[1][0];
		off[1] = 0;
		if (_offset[1][1] < 0)
			off[1] = _offset[1][1];

		/* new raster lower right offset */
		off[2] = _dim[0][0] - 1;
		if (_offset[1][2] >= _dim[0][0])
			off[2] = _offset[1][2];
		off[3] = _dim[0][1] - 1;
		if (_offset[1][3] >= _dim[0][1])
			off[3] = _offset[1][3];

		/* Raster offsets can exceed integer range even if each input is small. */
		width = off[2] - off[0] + 1;
		height = off[3] - off[1] + 1;
		if (!(width >= 0 && width <= UINT16_MAX && height >= 0 && height <= UINT16_MAX))
		{
			rterror("Union extent exceeds the maximum raster dimensions (65535 x 65535)");
			return false;
		}

		/* upper left corner */
		if (!rt_raster_cell_to_geopoint(_rast[0], off[0], off[1], &(gt[0]), &(gt[3]), NULL))
		{
			rterror("Could not get spatial coordinates of upper-left pixel of output raster");
			return false;
		}

		RASTER_DEBUGF(4, "off = (%f, %f, %f, %f)", off[0], off[1], off[2], off[3]);

		raster = rt_raster_new((uint32_t)width, (uint32_t)height);
		if (raster == NULL)
		{
			rterror("Could not create output raster");
			return false;
		}
		rt_raster_set_srid(raster, _rast[0]->srid);
		rt_raster_set_geotransform_matrix(raster, gt);
		RASTER_DEBUGF(4, "gt = (%f, %f, %f, %f, %f, %f)", gt[0], gt[1], gt[2], gt[3], gt[4], gt[5]);

		/* get offsets */
		if (!rt_raster_geopoint_to_cell(_rast[0], gt[0], gt[3], &(_offset[0][0]), &(_offset[0][1]), NULL))
		{
			rterror("Could not get offsets of the FIRST raster relative to the output raster");
			rt_raster_destroy(raster);
			return false;
		}
		_offset[0][0] *= -1;
		_offset[0][1] *= -1;

		if (!rt_raster_geopoint_to_cell(_rast[1], gt[0], gt[3], &(_offset[1][0]), &(_offset[1][1]), NULL))
		{
			rterror("Could not get offsets of the SECOND raster relative to the output raster");
			rt_raster_destroy(raster);
			return false;
		}
		_offset[1][0] *= -1;
		_offset[1][1] *= -1;
		break;
	}
	case ET_INTERSECTION: {
		double off[4] = {0};

		/* no intersection */
		if ((_offset[1][2] < 0 || _offset[1][0] > (_dim[0][0] - 1)) ||
		    (_offset[1][3] < 0 || _offset[1][1] > (_dim[0][1] - 1)))
		{
			RASTER_DEBUG(3, "The two rasters provided have no intersection.  Returning no band raster");

			raster = rt_raster_new(0, 0);
			if (raster == NULL)
			{
				rterror("Could not create output raster");
				return false;
			}
			rt_raster_set_srid(raster, _rast[0]->srid);
			rt_raster_set_scale(raster, 0, 0);

			/* set offsets if provided */
			if (NULL != offset)
			{
				for (i = 0; i < 4; i++)
					offset[i] = _offset[i / 2][i % 2];
			}

			*rtnraster = raster;
			return true;
		}

		if (_offset[1][0] > 0)
			off[0] = _offset[1][0];
		if (_offset[1][1] > 0)
			off[1] = _offset[1][1];

		off[2] = _dim[0][0] - 1;
		if (_offset[1][2] < _dim[0][0])
			off[2] = _offset[1][2];
		off[3] = _dim[0][1] - 1;
		if (_offset[1][3] < _dim[0][1])
			off[3] = _offset[1][3];

		dim[0] = off[2] - off[0] + 1;
		dim[1] = off[3] - off[1] + 1;
		raster = rt_raster_new(dim[0], dim[1]);
		if (raster == NULL)
		{
			rterror("Could not create output raster");
			return false;
		}
		rt_raster_set_srid(raster, _rast[0]->srid);

		/* get upper-left corner */
		rt_raster_get_geotransform_matrix(_rast[0], gt);
		if (!rt_raster_cell_to_geopoint(_rast[0], off[0], off[1], &(gt[0]), &(gt[3]), gt))
		{
			rterror("Could not get spatial coordinates of upper-left pixel of output raster");
			rt_raster_destroy(raster);
			return false;
		}

		rt_raster_set_geotransform_matrix(raster, gt);

		/* get offsets */
		if (!rt_raster_geopoint_to_cell(_rast[0], gt[0], gt[3], &(_offset[0][0]), &(_offset[0][1]), NULL))
		{
			rterror(
			    "Could not get pixel coordinates to compute the offsets of the FIRST raster relative to the output raster");
			rt_raster_destroy(raster);
			return false;
		}
		_offset[0][0] *= -1;
		_offset[0][1] *= -1;

		if (!rt_raster_geopoint_to_cell(_rast[1], gt[0], gt[3], &(_offset[1][0]), &(_offset[1][1]), NULL))
		{
			rterror(
			    "Could not get pixel coordinates to compute the offsets of the SECOND raster relative to the output raster");
			rt_raster_destroy(raster);
			return false;
		}
		_offset[1][0] *= -1;
		_offset[1][1] *= -1;
		break;
	}
	case ET_CUSTOM:
		rterror("Extent type ET_CUSTOM is not supported by this function");
		break;
	}

	/* set offsets if provided */
	if (NULL != offset)
	{
		for (i = 0; i < 4; i++)
			offset[i] = _offset[i / 2][i % 2];
	}

	*rtnraster = raster;
	return true;
}

typedef struct rt_burn_band_t {
	rt_band band;
	double nodataval;
	bool hasnodata;
	bool is_int;
} rt_burn_band;

static rt_burn_band *
rt_raster_burn_init_targets(rt_raster rast, uint32_t nvals, const char *caller)
{
	rt_burn_band *targets = rtalloc(sizeof(rt_burn_band) * nvals);
	if (!targets)
	{
		rterror("%s: Out of memory", caller);
		return NULL;
	}

	for (uint32_t b = 0; b < nvals; b++)
	{
		rt_pixtype pt;
		targets[b].band = rt_raster_get_band(rast, (int)b);
		if (!targets[b].band)
		{
			rtdealloc(targets);
			rterror("%s: Could not get band %u", caller, b);
			return NULL;
		}
		targets[b].hasnodata = rt_band_get_hasnodata_flag(targets[b].band) != 0;
		targets[b].nodataval = 0.0;
		if (targets[b].hasnodata)
			rt_band_get_nodata(targets[b].band, &targets[b].nodataval);
		pt = rt_band_get_pixtype(targets[b].band);
		targets[b].is_int = (pt != PT_16BF && pt != PT_32BF && pt != PT_64BF);
	}

	return targets;
}

static bool
rt_raster_burn_pixel_bands(const rt_burn_band *targets,
			   uint32_t nvals,
			   int rx,
			   int ry,
			   const double *vals,
			   const bool *val_is_null,
			   bool keep_nodata,
			   double alpha)
{
	if (alpha <= 0.0)
		return true;

	for (uint32_t b = 0; b < nvals; b++)
	{
		double cur = 0.0;
		bool cur_nodata = false;

		if (val_is_null[b])
		{
			if (alpha < 0.5 || !targets[b].hasnodata)
				continue;
			if (keep_nodata)
			{
				if (!rt_band_get_pixel(targets[b].band, rx, ry, &cur, &cur_nodata))
					return false;
				if (cur_nodata)
					continue;
			}
			if (!rt_band_set_pixel(targets[b].band, rx, ry, targets[b].nodataval, NULL))
				return false;
			continue;
		}

		if (alpha >= 1.0 && (!keep_nodata || !targets[b].hasnodata))
		{
			if (!rt_band_set_pixel(targets[b].band, rx, ry, vals[b], NULL))
				return false;
			continue;
		}

		if (!rt_band_get_pixel(targets[b].band, rx, ry, &cur, &cur_nodata))
			return false;

		if (cur_nodata)
		{
			if (keep_nodata)
				continue;
			/* Overwrite NODATA directly instead of blending against the sentinel value. */
			if (!rt_band_set_pixel(targets[b].band, rx, ry, vals[b], NULL))
				return false;
			continue;
		}

		{
			double out_val = vals[b];
			if (alpha < 1.0)
			{
				double blended = cur * (1.0 - alpha) + vals[b] * alpha;
				out_val = targets[b].is_int ? round(blended) : blended;
			}
			if (!rt_band_set_pixel(targets[b].band, rx, ry, out_val, NULL))
				return false;
		}
	}
	return true;
}

static bool
rt_raster_apply_burn_mask(rt_raster rast,
			  rt_raster mask,
			  int ox,
			  int oy,
			  int x0,
			  int y0,
			  int x1,
			  int y1,
			  uint32_t nvals,
			  const double *vals,
			  const bool *val_is_null,
			  bool keep_nodata)
{
	rt_band maskband = rt_raster_get_band(mask, 0);
	uint16_t mw = rt_raster_get_width(mask);
	const uint8_t *maskdata = NULL;
	rt_burn_band *targets = NULL;

	if (!maskband)
	{
		rterror("rt_raster_burn_geom: Could not get mask band");
		return false;
	}

	if (rt_band_get_isnodata_flag(maskband))
		return true;

	targets = rt_raster_burn_init_targets(rast, nvals, "rt_raster_burn_geom");
	if (!targets)
		return false;

	if (rt_band_get_pixtype(maskband) == PT_8BUI && !rt_band_is_offline(maskband))
		maskdata = (const uint8_t *)rt_band_get_data(maskband);

	for (int my = y0; my < y1; my++)
	{
		int ry = my + oy;
		LW_ON_INTERRUPT({
			rtdealloc(targets);
			return false;
		});

		for (int mx = x0; mx < x1; mx++)
		{
			bool burn = false;
			if (maskdata)
				burn = maskdata[(size_t)my * mw + (size_t)mx] != 0;
			else
			{
				double mval = 0.0;
				bool mnodata = false;
				if (!rt_band_get_pixel(maskband, mx, my, &mval, &mnodata))
				{
					rtdealloc(targets);
					return false;
				}
				burn = !mnodata && mval != 0.0;
			}

			if (burn && !rt_raster_burn_pixel_bands(
					targets, nvals, mx + ox, ry, vals, val_is_null, keep_nodata, 1.0))
			{
				rtdealloc(targets);
				return false;
			}
		}
	}

	rtdealloc(targets);
	return true;
}

static uint8_t *
rt_raster_rasterize_submask(OGRGeometryH ogr_geom,
			    const double *gt,
			    int x0,
			    int y0,
			    int w,
			    int h,
			    int scale,
			    bool touched)
{
	int sub_w;
	int sub_h;
	uint8_t *mask_buf = NULL;
	int unload_drv = 0;
	GDALDriverH drv = NULL;
	GDALDatasetH ds = NULL;
	GDALRasterBandH band = NULL;
	double sub_gt[6];
	int band_num = 1;
	double burn_val = 1.0;
	char *opts[] = {"ALL_TOUCHED=TRUE", NULL};
	CPLErr err = CE_Failure;

	if (w <= 0 || h <= 0 || scale <= 0 || w > INT_MAX / scale || h > INT_MAX / scale)
	{
		rterror("rt_raster_burn_geom_blend: Subpixel mask dimensions overflow");
		return NULL;
	}

	sub_w = w * scale;
	sub_h = h * scale;
	if ((size_t)sub_w > SIZE_MAX / (size_t)sub_h)
	{
		rterror("rt_raster_burn_geom_blend: Subpixel mask size overflow");
		return NULL;
	}

	mask_buf = rtalloc((size_t)sub_w * (size_t)sub_h);
	if (!mask_buf)
	{
		rterror("rt_raster_burn_geom_blend: Out of memory");
		return NULL;
	}

	if (!rt_util_gdal_driver_registered("MEM"))
	{
		GDALRegister_MEM();
		unload_drv = 1;
	}
	drv = GDALGetDriverByName("MEM");
	if (!drv)
	{
		rtdealloc(mask_buf);
		rterror("rt_raster_burn_geom_blend: Could not load the MEM GDAL driver");
		return NULL;
	}
	if (unload_drv)
		GDALDeregisterDriver(drv);

	ds = GDALCreate(drv, "", sub_w, sub_h, 1, GDT_Byte, NULL);
	if (!ds)
	{
		rtdealloc(mask_buf);
		if (unload_drv)
			GDALDestroyDriver(drv);
		rterror("rt_raster_burn_geom_blend: Could not create GDALDataset");
		return NULL;
	}

	sub_gt[0] = gt[0] + (double)x0 * gt[1] + (double)y0 * gt[2];
	sub_gt[1] = gt[1] / (double)scale;
	sub_gt[2] = gt[2] / (double)scale;
	sub_gt[3] = gt[3] + (double)x0 * gt[4] + (double)y0 * gt[5];
	sub_gt[4] = gt[4] / (double)scale;
	sub_gt[5] = gt[5] / (double)scale;

	if (GDALSetGeoTransform(ds, sub_gt) != CE_None)
	{
		GDALClose(ds);
		if (unload_drv)
			GDALDestroyDriver(drv);
		rtdealloc(mask_buf);
		rterror("rt_raster_burn_geom_blend: Could not set geotransform");
		return NULL;
	}

	band = GDALGetRasterBand(ds, 1);
	if (band && GDALFillRaster(band, 0.0, 0.0) == CE_None)
	{
		err = GDALRasterizeGeometries(
		    ds, 1, &band_num, 1, &ogr_geom, NULL, NULL, &burn_val, touched ? opts : NULL, NULL, NULL);
		if (err == CE_None)
			err = GDALRasterIO(band, GF_Read, 0, 0, sub_w, sub_h, mask_buf, sub_w, sub_h, GDT_Byte, 0, 0);
	}

	GDALClose(ds);
	if (unload_drv)
		GDALDestroyDriver(drv);

	if (err != CE_None)
	{
		rtdealloc(mask_buf);
		rterror("rt_raster_burn_geom_blend: Could not rasterize geometry");
		return NULL;
	}

	return mask_buf;
}

bool
rt_raster_burn_geom(rt_raster rast,
		    const unsigned char *wkb,
		    uint32_t wkb_len,
		    uint32_t nvals,
		    const double *vals,
		    const bool *val_is_null,
		    bool keep_nodata,
		    bool touched)
{
	uint16_t num_bands;
	uint16_t rw;
	uint16_t rh;
	double gt[6] = {0};
	double igt[6] = {0};
	char *opts[] = {"ALL_TOUCHED=TRUE", NULL};
	rt_raster mask = NULL;
	uint16_t mw;
	uint16_t mh;
	double fx = 0.0;
	double fy = 0.0;
	int ox;
	int oy;
	int x0;
	int y0;
	int x1;
	int y1;
	bool ok;

	if (!rast || !wkb || wkb_len == 0 || nvals == 0 || !vals || !val_is_null)
	{
		rterror("rt_raster_burn_geom: Invalid arguments");
		return false;
	}

	num_bands = rt_raster_get_num_bands(rast);
	if (nvals > num_bands)
	{
		rterror("rt_raster_burn_geom: Number of values (%u) exceeds raster band count (%u)", nvals, num_bands);
		return false;
	}

	rw = rt_raster_get_width(rast);
	rh = rt_raster_get_height(rast);
	if (rw == 0 || rh == 0)
		return true;

	rt_raster_get_geotransform_matrix(rast, gt);
	if (!rt_raster_get_inverse_geotransform_matrix(NULL, gt, igt))
		return false;

	mask = rt_raster_gdal_rasterize(wkb,
					wkb_len,
					NULL,
					0,
					NULL,
					NULL,
					NULL,
					NULL,
					NULL,
					NULL,
					NULL,
					&gt[1],
					&gt[5],
					NULL,
					NULL,
					&gt[0],
					&gt[3],
					&gt[2],
					&gt[4],
					touched ? opts : NULL);
	if (!mask)
		return false;

	if (rt_raster_is_empty(mask))
	{
		rt_raster_destroy_with_bands(mask);
		return true;
	}

	mw = rt_raster_get_width(mask);
	mh = rt_raster_get_height(mask);

	if (!rt_raster_geopoint_to_cell(rast, mask->ipX, mask->ipY, &fx, &fy, igt))
	{
		rt_raster_destroy_with_bands(mask);
		return false;
	}

	/* Avoid signed overflow in llround/int when geometry lies far outside rast. */
	if (!isfinite(fx) || !isfinite(fy) || fx < -((double)mw + 1.0) || fx > (double)rw + 1.0 ||
	    fy < -((double)mh + 1.0) || fy > (double)rh + 1.0)
	{
		rt_raster_destroy_with_bands(mask);
		return true;
	}

	ox = (int)llround(fx);
	oy = (int)llround(fy);
	x0 = ox < 0 ? -ox : 0;
	y0 = oy < 0 ? -oy : 0;
	x1 = (ox + (int)mw > (int)rw) ? (int)rw - ox : (int)mw;
	y1 = (oy + (int)mh > (int)rh) ? (int)rh - oy : (int)mh;
	if (x0 >= x1 || y0 >= y1)
	{
		rt_raster_destroy_with_bands(mask);
		return true;
	}

	ok = rt_raster_apply_burn_mask(rast, mask, ox, oy, x0, y0, x1, y1, nvals, vals, val_is_null, keep_nodata);
	rt_raster_destroy_with_bands(mask);
	return ok;
}

bool
rt_raster_burn_geom_blend(rt_raster rast,
			  const unsigned char *wkb,
			  uint32_t wkb_len,
			  uint32_t nvals,
			  const double *vals,
			  const bool *val_is_null,
			  bool keep_nodata,
			  bool touched,
			  double opacity,
			  bool antialias)
{
	uint16_t num_bands;
	uint16_t rw;
	uint16_t rh;
	double gt[6] = {0};
	double igt[6] = {0};
	OGRGeometryH ogr_geom = NULL;
	OGREnvelope env;
	double min_fx = DBL_MAX;
	double max_fx = -DBL_MAX;
	double min_fy = DBL_MAX;
	double max_fy = -DBL_MAX;
	double lo_x;
	double lo_y;
	double hi_x;
	double hi_y;
	int x0;
	int y0;
	int x1;
	int y1;
	int scale;
	int sub_w;
	double inv_sub_area;
	uint8_t *mask = NULL;
	rt_burn_band *targets = NULL;

	if (!rast || !wkb || wkb_len == 0 || nvals == 0 || !vals || !val_is_null)
	{
		rterror("rt_raster_burn_geom_blend: Invalid arguments");
		return false;
	}

	if (!isfinite(opacity) || opacity < 0.0 || opacity > 1.0)
	{
		rterror("rt_raster_burn_geom_blend: opacity must be between 0 and 1");
		return false;
	}

	num_bands = rt_raster_get_num_bands(rast);
	if (nvals > num_bands)
	{
		rterror("rt_raster_burn_geom_blend: Number of values (%u) exceeds raster band count (%u)",
			nvals,
			num_bands);
		return false;
	}

	if (!antialias && opacity == 1.0)
		return rt_raster_burn_geom(rast, wkb, wkb_len, nvals, vals, val_is_null, keep_nodata, touched);

	rw = rt_raster_get_width(rast);
	rh = rt_raster_get_height(rast);
	if (rw == 0 || rh == 0 || opacity == 0.0)
		return true;

	rt_raster_get_geotransform_matrix(rast, gt);
	if (!rt_raster_get_inverse_geotransform_matrix(NULL, gt, igt))
		return false;

	if (OGR_G_CreateFromWkb((unsigned char *)wkb, NULL, &ogr_geom, wkb_len) != OGRERR_NONE)
	{
		rterror("rt_raster_burn_geom_blend: Could not create OGR geometry from WKB");
		return false;
	}

	if (OGR_G_IsEmpty(ogr_geom))
	{
		OGR_G_DestroyGeometry(ogr_geom);
		return true;
	}

	OGR_G_GetEnvelope(ogr_geom, &env);
	{
		double xs[2] = {env.MinX, env.MaxX};
		double ys[2] = {env.MinY, env.MaxY};
		for (int ix = 0; ix < 2; ix++)
		{
			for (int iy = 0; iy < 2; iy++)
			{
				double fx = 0.0;
				double fy = 0.0;
				if (!rt_raster_geopoint_to_cell(rast, xs[ix], ys[iy], &fx, &fy, igt) || !isfinite(fx) ||
				    !isfinite(fy))
				{
					OGR_G_DestroyGeometry(ogr_geom);
					return false;
				}
				if (fx < min_fx)
					min_fx = fx;
				if (fx > max_fx)
					max_fx = fx;
				if (fy < min_fy)
					min_fy = fy;
				if (fy > max_fy)
					max_fy = fy;
			}
		}
	}

	/* Pad by 1 pixel so subpixel edges and touched boundary cells are captured. */
	lo_x = floor(min_fx - 1.0);
	lo_y = floor(min_fy - 1.0);
	hi_x = ceil(max_fx + 1.0);
	hi_y = ceil(max_fy + 1.0);
	if (hi_x <= 0.0 || hi_y <= 0.0 || lo_x >= (double)rw || lo_y >= (double)rh)
	{
		OGR_G_DestroyGeometry(ogr_geom);
		return true;
	}

	x0 = lo_x < 0.0 ? 0 : (int)lo_x;
	y0 = lo_y < 0.0 ? 0 : (int)lo_y;
	x1 = hi_x > (double)rw ? (int)rw : (int)hi_x;
	y1 = hi_y > (double)rh ? (int)rh : (int)hi_y;
	if (x0 >= x1 || y0 >= y1)
	{
		OGR_G_DestroyGeometry(ogr_geom);
		return true;
	}

	scale = antialias ? 4 : 1;
	mask = rt_raster_rasterize_submask(ogr_geom, gt, x0, y0, x1 - x0, y1 - y0, scale, touched);
	OGR_G_DestroyGeometry(ogr_geom);
	if (!mask)
		return false;

	targets = rt_raster_burn_init_targets(rast, nvals, "rt_raster_burn_geom_blend");
	if (!targets)
	{
		rtdealloc(mask);
		return false;
	}

	sub_w = (x1 - x0) * scale;
	inv_sub_area = 1.0 / (double)(scale * scale);
	for (int ry = y0; ry < y1; ry++)
	{
		int base_sy = (ry - y0) * scale;
		LW_ON_INTERRUPT({
			rtdealloc(targets);
			rtdealloc(mask);
			return false;
		});

		for (int rx = x0; rx < x1; rx++)
		{
			double cov = 0.0;
			double alpha;

			if (scale == 1)
			{
				cov = mask[(size_t)base_sy * (size_t)sub_w + (size_t)(rx - x0)] ? 1.0 : 0.0;
			}
			else
			{
				int base_sx = (rx - x0) * scale;
				int sum = 0;
				for (int sy = 0; sy < scale; sy++)
				{
					const uint8_t *row =
					    mask + (size_t)(base_sy + sy) * (size_t)sub_w + (size_t)base_sx;
					for (int sx = 0; sx < scale; sx++)
						sum += (row[sx] != 0);
				}
				cov = (double)sum * inv_sub_area;
			}

			alpha = cov * opacity;
			if (alpha > 0.0 &&
			    !rt_raster_burn_pixel_bands(targets, nvals, rx, ry, vals, val_is_null, keep_nodata, alpha))
			{
				rtdealloc(targets);
				rtdealloc(mask);
				return false;
			}
		}
	}

	rtdealloc(targets);
	rtdealloc(mask);
	return true;
}
