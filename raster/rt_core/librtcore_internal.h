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

#ifndef LIBRTCORE_INTERNAL_H_INCLUDED
#define LIBRTCORE_INTERNAL_H_INCLUDED

#include <assert.h>

#include "lwgeom_geos.h"

#include "librtcore.h"

#ifndef RT_MAX_ALLOC_SIZE
#define RT_MAX_ALLOC_SIZE 0x3fffffffUL
#endif

bool rt_band_read_samples(rt_band src,
			  double **vals_out,
			  uint8_t **valid_out,
			  bool *any_missing_out,
			  bool *all_nodata_out,
			  bool *all_finite_out,
			  double *bmin_out,
			  double *bmax_out);

bool rt_band_write_masked(rt_band dst,
			  const double *vals,
			  const uint8_t *valid,
			  bool any_missing,
			  bool all_nodata,
			  bool *nodata_exhausted);

bool rt_band_find_masked_nodata_checked(rt_band band, const uint8_t *selected, double *nodata, bool *exhausted);

bool rt_radnorm_median_mad(const double *vals, size_t n, double *scratch, double *med_out, double *mad_out);

void *rt_register_cleanup(void *state, size_t size, void (*cleanup)(void *));

typedef struct rt_gdal_cleanup_node rt_gdal_cleanup_node;
struct rt_gdal_cleanup_node {
	void (*cleanup)(void *arg);
	void *arg;
	rt_gdal_cleanup_node *prev;
	rt_gdal_cleanup_node *next;
	bool registered;
};

void rt_util_gdal_register_open_cleanup(rt_gdal_cleanup_node *node, void (*cleanup)(void *), void *arg);
void rt_util_gdal_unregister_open_cleanup(rt_gdal_cleanup_node *node);

/* Returns 1 on success, 0 on invalid/degenerate grid, -1 on interrupt. */
int rt_raster_compute_skewed_grid(rt_envelope extent,
				  double skew[2],
				  double scale[2],
				  double *ulx_out,
				  double *uly_out,
				  int *width_out,
				  int *height_out);

#endif /* LIBRTCORE_INTERNAL_H_INCLUDED */
