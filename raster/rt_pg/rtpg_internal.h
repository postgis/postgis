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

#ifndef RTPG_INTERNAL_H_INCLUDED
#define RTPG_INTERNAL_H_INCLUDED

#include "rtpostgis.h"

/***************************************************************
 * Internal functions must be prefixed with rtpg_.  This is
 * keeping inline with the use of pgis_ for ./postgis C utility
 * functions.
 ****************************************************************/

char
*rtpg_strreplace(
	const char *str,
	const char *oldstr, const char *newstr,
	int *count
);

char *
rtpg_strtoupper(char *str);

char *
rtpg_chartrim(const char* input, char *remove);

char **
rtpg_strsplit(const char *str, const char *delimiter, uint32_t *n);

char *
rtpg_removespaces(char *str);

char *
rtpg_trim(const char* input);

char *
rtpg_strrstr(const char *s1, const char *s2);

char *rtpg_getSR(int32_t srid);

/* Validate EXECUTE privilege and the callback signature before fmgr calls. */
void rtpg_assert_callback(const char *caller, Oid proc, Oid expected_return, int nargs, const Oid *expected);

void rtpg_assert_neighborhood_size(const char *caller, int32_t distancex, int32_t distancey);

LWGEOM *rtpg_clip_intersection(rt_raster raster, const GSERIALIZED *gser);
rt_raster rtpg_geometry_mask(double gt[6], const LWGEOM *geom, bool touched);
rt_raster rtpg_clip_mask(rt_raster raster, const LWGEOM *geom, bool touched);
rt_raster rtpg_asraster_from_ref(GSERIALIZED *gser,
				 bool has_ref,
				 double scale_x,
				 double scale_y,
				 double ul_x,
				 double ul_y,
				 double skew_x,
				 double skew_y,
				 int32_t ref_srid,
				 const char *pixeltype,
				 bool has_val,
				 double val,
				 bool has_nodata,
				 double nodataval,
				 bool touched);

enum
{
	RTPG_BAND_FAIL_NONE = 0,
	RTPG_BAND_FAIL_NODATA_EXHAUSTED = 1U << 0,
	RTPG_BAND_FAIL_NODATA_1BB = 1U << 1,
	RTPG_BAND_FAIL_OVERFLOW = 1U << 2,
	RTPG_BAND_FAIL_DIV_ZERO = 1U << 3
};

void rtpg_parse_nband_pixtype(FunctionCallInfo fcinfo,
			      const char *caller,
			      int band_arg,
			      int pt_arg,
			      bool warn_null_band,
			      bool upper_pixtype,
			      int32_t *nband_out,
			      rt_pixtype *pixtype_out);

void rtpg_clamp_notice(double *val, double lo, double hi, const char *name);

Datum rtpg_finish_raster(FunctionCallInfo fcinfo, rt_raster out_rast);
bool rtpg_prepare_band_filter(FunctionCallInfo fcinfo,
			      const char *caller,
			      int32_t nband,
			      rt_pixtype *pixtype_io,
			      bool copy_nodata,
			      rt_pgraster **pgraster_out,
			      rt_raster *src_rast_out,
			      rt_raster *out_rast_out,
			      rt_band *src_band_out,
			      rt_band *dst_band_out,
			      Datum *early_return_out);
Datum rtpg_finish_band_filter(FunctionCallInfo fcinfo,
			      const char *caller,
			      rt_pgraster *pgraster,
			      rt_raster src_rast,
			      rt_raster out_rast,
			      rt_pixtype pixtype,
			      bool ok,
			      unsigned fail_flags,
			      const char *nodata_1bb_msg,
			      const char *fail_msg);

#endif /* RTPG_INTERNAL_H_INCLUDED */
