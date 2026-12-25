/*
 *
 * PostGIS Raster loader
 *
 * Copyright 2001-2003 Refractions Research Inc.
 * Copyright 2009 Paul Ramsey <pramsey@cleverelephant.ca>
 * Copyright 2009 Mark Cave-Ayland <mark.cave-ayland@siriusit.co.uk>
 * Copyright (C) 2011 Regents of the University of California
 *   <bkpark@ucdavis.edu>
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

/* For internationalization */
#ifdef ENABLE_NLS
#include <libintl.h>
#include <locale.h>
#define _(String) gettext(String)
#define PACKAGE "raster2pgsql"
#else
#define _(String) String
#endif

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "librtcore.h"
#include "gdalwarper.h"
#include "rtloader_hdr.h"

#include "../../postgis_config.h"
#include "../raster_config.h"
#include "../../loader/loader_actions.h"
#include "rtloader_jpeg_pocs.h"

static inline int
csequal(const char *a, const char *b)
{ return a != NULL && b != NULL && strcmp(a, b) == 0; }

#define CSEQUAL(a, b) csequal((a), (b))

/*
	max length of of "name" data type in PostgreSQL as
	defined in pg_config_manual.h as macro NAMEDATALEN
	default is 64 bytes (63 usable characters plus NULL)
*/
#define MAXNAMELEN 63

/* minimum and maximum overview factor */
#define MINOVFACTOR 2
#define MAXOVFACTOR 1000

/*
	maximum tile size
	based upon maximum field size as defined for PostgreSQl
	http://www.postgresql.org/about/

	1 GB = 1024 x 1024 x 1024
*/
#define MAXTILESIZE 1073741824

#define RCSID "$Id$"

typedef struct raster_loader_config {
	/* raster filename */
	uint32_t rt_file_count;
	char **rt_file;
	char **rt_filename;

	/* schema to load into */
	char *schema;

	/* table to load into */
	char *table;

	/* raster column name specified by user */
	char *raster_column;

	/* add column with raster filename, 1 = yes, 0 = no (default) */
	int file_column;
	bool file_id_enabled;
	int32_t file_id_start;
	char *file_column_name;

	/* optional raster GDAL metadata column name */
	char *metadata_column_name;
	bool no_metadata;
	bool fast;

	/* overview factor */
	uint32_t overview_count;
	int *overview;
	char **overview_table;
	GDALResampleAlg overview_resampling;

	/* case-sensitive of identifiers, 1 = yes, 0 = no (default) */
	int quoteident;

	/* SRID of input raster */
	int32_t srid;

	/* SRID of output raster (reprojection) */
	int out_srid;
	bool warp;
	bool target_aligned_pixels;
	double warp_resolution[2];

	/* bands to extract */
	int *nband; /* 1-based */
	uint32_t nband_count;

	/* output pixel type */
	rt_pixtype pixtype;

	/* Ultra HDR / ISO 21496-1 / Apple HDR gain-map decoding mode */
	rt_hdr_mode hdr_mode;
	int hdr_auto;
	int hdr_explicit;
	int hdr_disabled;
	int hdr_dequantize;
	int hdr_p3_convert;

	/* tile size */
	int tile_size[2];

	/* tile grid origin */
	bool tile_origin_set;
	double tile_origin[2];

	/* pad tiles */
	int pad_tile;

	/* register raster as of out-of-db, 1 = yes, 0 = no (default) */
	int outdb;

	bool append_band;

	/* raw action options and normalized execution plan */
	LoaderActionOptions actions;
	LoaderPlan plan;

	/* enable max extent constraint, 1 = yes (default), 0 = no */
	int max_extent;

	/* enable regular_blocking constraint, 1 = yes, 0 = no (default) */
	int regular_blocking;

	/* new table's tablespace */
	char *tablespace;

	/* new index's tablespace */
	char *idx_tablespace;

	/* flag indicating that user specified a nodata value */
	int hasnodata;
	/* nodata value for bands with no nodata value */
	double nodataval;

	/* skip NODATA value check for bands */
	bool skip_nodataval_check;

	/* use a transaction, 0 = no, 1 = yes (default) */
	int transaction;

	/* use COPY instead of INSERT */
	int copy_statements;

	/** max tiles per copy */
	uint32_t max_tiles_per_copy;

	/* video, Motion Photo, and Live Photo import */
	int motion_frames;
	int motion_frame_limit;
	int standalone_frame_limit;
	int frames_set;
	int motion_limit_set;
	double video_fps;

	/* JPEG DCT-POCS decoding */
	rt_jpeg_pocs_mode jpeg_pocs;
	int jpeg_pocs_explicit;
	int jpeg_pocs_disabled;

} RTLOADERCFG;

typedef struct rasterinfo_t {
	/* SRID of raster */
	int32_t srid;

	/* srs of raster */
	char *srs;

	/* GDAL metadata JSON escaped for the selected COPY or INSERT format */
	char *metadata;

	/* width, height */
	uint32_t dim[2];

	/* number of bands */
	int *nband; /* 1-based */
	uint32_t nband_count;

	/* array of pixeltypes */
	GDALDataType *gdalbandtype;
	rt_pixtype *bandtype;

	/* array of hasnodata flags */
	bool *hasnodata;
	/* array of nodatavals */
	double *nodataval;

	/* geotransform matrix */
	double gt[6];

	/* tile size */
	int tile_size[2];

	double tile_origin_cell[2];
} RASTERINFO;

typedef struct stringbuffer_t {
	uint32_t length;
	char **line;
} STRINGBUFFER;
