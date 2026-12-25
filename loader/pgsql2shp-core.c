/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * Copyright (C) 2001-2003 Refractions Research Inc.
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************
 *
 * PostGIS to Shapefile converter
 *
 * Original Author: Jeff Lounsbury <jeffloun@refractions.net>
 * Contributions by: Sandro Santilli <strk@keybit.bet>
 * Enhanced by: Mark Cave-Ayland <mark.cave-ayland@siriusit.co.uk>
 * Enhanced by: Regina Obe <lr@pcorp.us>
 *
 **********************************************************************/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1 /* for vasprintf and explicit_bzero */
#endif
#ifndef __STDC_WANT_LIB_EXT1__
#define __STDC_WANT_LIB_EXT1__ 1
#endif
#include "../postgis_config.h"

#include <string.h>
#ifdef HAVE_STRINGS_H
#include <strings.h>
#endif
#include <ctype.h>
#include <stdio.h>

#include "pgsql2shp-core.h"

/* Solaris9 does not provide stdint.h */
/* #include <stdint.h> */
#include <inttypes.h>

#ifdef HAVE_UNISTD_H /* for getpid() and getopt */
#include <unistd.h>
#endif

#ifdef __CYGWIN__
#include <sys/param.h>
#endif

#include "../liblwgeom/stringbuffer.h"
#include "../liblwgeom/liblwgeom.h"  /* for LWGEOM struct and funx */
#include "lwascii.h"
#include "../liblwgeom/lwgeom_log.h" /* for LWDEBUG macros */

#if defined(_WIN32) && !defined(__CYGWIN__)
#include <windows.h>
#include <io.h>
#elif HAVE_TERMIOS_H
#include <errno.h>
#include <signal.h>
#include <sys/select.h>
#include <termios.h>
#endif

/* Maximum DBF field width (according to ARCGIS) */
#define MAX_DBF_FIELD_SIZE 254
#define USERQUERY_SOURCE_ALIAS "__pgsql2shp_query"
#define SHPDUMPER_MAX_PASSWORD_LEN 65536

/* Prototypes */
static int reverse_points(int num_points, double *x, double *y, double *z, double *m);
static int is_clockwise(int num_points, double *x, double *y, double *z);
static SHPObject *create_point(SHPDUMPERSTATE *state, LWPOINT *lwpoint);
static SHPObject *create_multipoint(SHPDUMPERSTATE *state, LWMPOINT *lwmultipoint);
static SHPObject *create_polygon(SHPDUMPERSTATE *state, LWPOLY *lwpolygon);
static SHPObject *create_multipolygon(SHPDUMPERSTATE *state, LWMPOLY *lwmultipolygon);
static SHPObject *create_linestring(SHPDUMPERSTATE *state, LWLINE *lwlinestring);
static SHPObject *create_multilinestring(SHPDUMPERSTATE *state, LWMLINE *lwmultilinestring);
static char *nullDBFValue(char fieldType);
static int getMaxFieldSize(SHPDUMPERSTATE *state, char *fname);
static int getTableInfo(SHPDUMPERSTATE *state);
static int projFileCreate(SHPDUMPERSTATE *state);
static int numeric_typmod_precision(int typmod);
static int numeric_typmod_scale(int typmod);

/**
 * @brief Make appropriate formatting of a DBF value based on type.
 * Might return untouched input or pointer to static private
 * buffer: use return value right away.
 */
static char *goodDBFValue(char *in, char fieldType);

/** @brief Binary to hexewkb conversion function */
char *convert_bytes_to_hex(uint8_t *ewkb, size_t size);

static char *core_asprintf(const char *format, ...) __attribute__((format(printf, 1, 2)));

static char *
core_asprintf(const char *format, ...)
{
	va_list ap;
	char *value;
	int err;
	va_start(ap, format);
	err = vasprintf(&value, format, ap);
	if (err < 0)
		exit(-1);
	va_end(ap);
	return value;
}

static int
numeric_typmod_precision(int typmod)
{ return (int)(((uint32_t)(typmod - 4) >> 16) & 0xffff); }

static int
numeric_typmod_scale(int typmod)
{
	int scale = (typmod - 4) & 0x7ff;

	/* PostgreSQL stores numeric scale as an 11-bit signed value. */
	if (scale & 0x400)
		scale |= ~0x7ff;

	return scale;
}

static SHPObject *
create_point_empty(SHPDUMPERSTATE *state, LWPOINT *lwpoint)
{
	SHPObject *obj;
	const uint8_t ndr_nan[8] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xf8, 0x7f};
	double double_nan;

	memcpy(&double_nan, ndr_nan, 8);
	obj = SHPCreateObject(
	    state->outshptype, -1, 0, NULL, NULL, 1, &double_nan, &double_nan, &double_nan, &double_nan);
	return obj;
}

static void
free_shape_arrays(double *x, double *y, double *z, double *m, int *parts)
{
	free(x);
	free(y);
	free(z);
	free(m);
	free(parts);
}

static SHPObject *
create_point(SHPDUMPERSTATE *state, LWPOINT *lwpoint)
{
	SHPObject *obj = NULL;
	POINT4D p4d;

	double *xpts, *ypts, *zpts, *mpts;
	/* Allocate storage for points */
	xpts = malloc(sizeof(double));
	ypts = malloc(sizeof(double));
	zpts = malloc(sizeof(double));
	mpts = malloc(sizeof(double));

	if (!xpts || !ypts || !zpts || !mpts)
	{
		free_shape_arrays(xpts, ypts, zpts, mpts, NULL);
		return NULL;
	}
	/* Grab the point: note getPoint4d will correctly handle
	the case where the POINTs don't contain Z or M coordinates */
	p4d = getPoint4d(lwpoint->point, 0);

	xpts[0] = p4d.x;
	ypts[0] = p4d.y;
	zpts[0] = p4d.z;
	mpts[0] = p4d.m;

	LWDEBUGF(4, "Point: %g %g %g %g", xpts[0], ypts[0], zpts[0], mpts[0]);

	obj = SHPCreateObject(state->outshptype, -1, 0, NULL, NULL, 1, xpts, ypts, zpts, mpts);
	free(xpts);
	free(ypts);
	free(zpts);
	free(mpts);

	return obj;
}

static SHPObject *
create_multipoint(SHPDUMPERSTATE *state, LWMPOINT *lwmultipoint)
{
	SHPObject *obj = NULL;
	POINT4D p4d;
	uint32_t i;

	double *xpts, *ypts, *zpts, *mpts;

	/* Allocate storage for points */
	xpts = malloc(sizeof(double) * lwmultipoint->ngeoms);
	ypts = malloc(sizeof(double) * lwmultipoint->ngeoms);
	zpts = malloc(sizeof(double) * lwmultipoint->ngeoms);
	mpts = malloc(sizeof(double) * lwmultipoint->ngeoms);

	/* malloc(0) may return NULL, so only treat non-NULL as a
	 * failure when a non-zero amount was actually requested. */
	if (lwmultipoint->ngeoms > 0 && (!xpts || !ypts || !zpts || !mpts))
	{
		free_shape_arrays(xpts, ypts, zpts, mpts, NULL);
		return NULL;
	}

	/* Grab the points: note getPoint4d will correctly handle
	the case where the POINTs don't contain Z or M coordinates */
	for (i = 0; i < lwmultipoint->ngeoms; i++)
	{
		p4d = getPoint4d(lwmultipoint->geoms[i]->point, 0);

		xpts[i] = p4d.x;
		ypts[i] = p4d.y;
		zpts[i] = p4d.z;
		mpts[i] = p4d.m;

		LWDEBUGF(4, "MultiPoint %d - Point: %g %g %g %g", i, xpts[i], ypts[i], zpts[i], mpts[i]);
	}

	obj = SHPCreateObject(state->outshptype, -1, 0, NULL, NULL, lwmultipoint->ngeoms, xpts, ypts, zpts, mpts);

	free(xpts);
	free(ypts);
	free(zpts);
	free(mpts);

	return obj;
}

static SHPObject *
create_polygon(SHPDUMPERSTATE *state, LWPOLY *lwpolygon)
{
	SHPObject *obj = NULL;
	POINT4D p4d;
	uint32_t i, j;

	double *xpts, *ypts, *zpts, *mpts;

	int *shpparts, shppointtotal = 0, shppoint = 0;

	/* Allocate storage for ring pointers */
	shpparts = malloc(sizeof(int) * lwpolygon->nrings);

	/* First count through all the points in each ring so we now how much memory is required */
	for (i = 0; i < lwpolygon->nrings; i++)
		shppointtotal += lwpolygon->rings[i]->npoints;

	/* Allocate storage for points */
	xpts = malloc(sizeof(double) * shppointtotal);
	ypts = malloc(sizeof(double) * shppointtotal);
	zpts = malloc(sizeof(double) * shppointtotal);
	mpts = malloc(sizeof(double) * shppointtotal);

	/* malloc(0) may return NULL, so only treat non-NULL as a
	 * failure when a non-zero amount was actually requested. */
	if ((lwpolygon->nrings > 0 && !shpparts) ||
	    (shppointtotal > 0 && (!xpts || !ypts || !zpts || !mpts)))
	{
		free_shape_arrays(xpts, ypts, zpts, mpts, shpparts);
		return NULL;
	}

	LWDEBUGF(4, "Total number of points: %d", shppointtotal);

	/* Iterate through each ring setting up shpparts to point to the beginning of each ring */
	for (i = 0; i < lwpolygon->nrings; i++)
	{
		/* For each ring, store the integer coordinate offset for the start of each ring */
		shpparts[i] = shppoint;

		for (j = 0; j < lwpolygon->rings[i]->npoints; j++)
		{
			p4d = getPoint4d(lwpolygon->rings[i], j);

			xpts[shppoint] = p4d.x;
			ypts[shppoint] = p4d.y;
			zpts[shppoint] = p4d.z;
			mpts[shppoint] = p4d.m;

			LWDEBUGF(4,
				 "Polygon Ring %d - Point: %g %g %g %g",
				 i,
				 xpts[shppoint],
				 ypts[shppoint],
				 zpts[shppoint],
				 mpts[shppoint]);

			/* Increment the point counter */
			shppoint++;
		}

		/*
		 * First ring should be clockwise,
		 * other rings should be counter-clockwise
		 */
		if (i == 0)
		{
			if (!is_clockwise(lwpolygon->rings[i]->npoints, &xpts[shpparts[i]], &ypts[shpparts[i]], NULL))
			{
				LWDEBUG(4, "Outer ring not clockwise, forcing clockwise\n");

				reverse_points(lwpolygon->rings[i]->npoints,
					       &xpts[shpparts[i]],
					       &ypts[shpparts[i]],
					       &zpts[shpparts[i]],
					       &mpts[shpparts[i]]);
			}
		}
		else
		{
			if (is_clockwise(lwpolygon->rings[i]->npoints, &xpts[shpparts[i]], &ypts[shpparts[i]], NULL))
			{
				LWDEBUGF(4, "Inner ring %d not counter-clockwise, forcing counter-clockwise\n", i);

				reverse_points(lwpolygon->rings[i]->npoints,
					       &xpts[shpparts[i]],
					       &ypts[shpparts[i]],
					       &zpts[shpparts[i]],
					       &mpts[shpparts[i]]);
			}
		}
	}

	obj = SHPCreateObject(
	    state->outshptype, -1, lwpolygon->nrings, shpparts, NULL, shppointtotal, xpts, ypts, zpts, mpts);

	free(xpts);
	free(ypts);
	free(zpts);
	free(mpts);
	free(shpparts);

	return obj;
}

static SHPObject *
create_multipolygon(SHPDUMPERSTATE *state, LWMPOLY *lwmultipolygon)
{
	SHPObject *obj = NULL;
	POINT4D p4d;
	uint32_t i, j, k;

	double *xpts, *ypts, *zpts, *mpts;

	int *shpparts, shppointtotal = 0, shppoint = 0, shpringtotal = 0, shpring = 0;

	/* NOTE: Multipolygons are stored in shapefiles as Polygon* shapes with multiple outer rings */

	/* First count through each ring of each polygon so we now know much memory is required */
	for (i = 0; i < lwmultipolygon->ngeoms; i++)
	{
		for (j = 0; j < lwmultipolygon->geoms[i]->nrings; j++)
		{
			shpringtotal++;
			shppointtotal += lwmultipolygon->geoms[i]->rings[j]->npoints;
		}
	}

	/* Allocate storage for ring pointers */
	shpparts = malloc(sizeof(int) * shpringtotal);

	/* Allocate storage for points */
	xpts = malloc(sizeof(double) * shppointtotal);
	ypts = malloc(sizeof(double) * shppointtotal);
	zpts = malloc(sizeof(double) * shppointtotal);
	mpts = malloc(sizeof(double) * shppointtotal);

	/* malloc(0) may return NULL, so only treat non-NULL as a
	 * failure when a non-zero amount was actually requested. */
	if ((shpringtotal > 0 && !shpparts) ||
	    (shppointtotal > 0 && (!xpts || !ypts || !zpts || !mpts)))
	{
		free_shape_arrays(xpts, ypts, zpts, mpts, shpparts);
		return NULL;
	}

	LWDEBUGF(4, "Total number of rings: %d   Total number of points: %d", shpringtotal, shppointtotal);

	/* Iterate through each ring of each polygon in turn */
	for (i = 0; i < lwmultipolygon->ngeoms; i++)
	{
		for (j = 0; j < lwmultipolygon->geoms[i]->nrings; j++)
		{
			/* For each ring, store the integer coordinate offset for the start of each ring */
			shpparts[shpring] = shppoint;

			LWDEBUGF(4, "Ring offset: %d", shpring);

			for (k = 0; k < lwmultipolygon->geoms[i]->rings[j]->npoints; k++)
			{
				p4d = getPoint4d(lwmultipolygon->geoms[i]->rings[j], k);

				xpts[shppoint] = p4d.x;
				ypts[shppoint] = p4d.y;
				zpts[shppoint] = p4d.z;
				mpts[shppoint] = p4d.m;

				LWDEBUGF(4,
					 "MultiPolygon %d Polygon Ring %d - Point: %g %g %g %g",
					 i,
					 j,
					 xpts[shppoint],
					 ypts[shppoint],
					 zpts[shppoint],
					 mpts[shppoint]);

				/* Increment the point counter */
				shppoint++;
			}

			/*
			 * First ring should be clockwise,
			 * other rings should be counter-clockwise
			 */
			if (j == 0)
			{
				if (!is_clockwise(lwmultipolygon->geoms[i]->rings[j]->npoints,
						  &xpts[shpparts[shpring]],
						  &ypts[shpparts[shpring]],
						  NULL))
				{
					LWDEBUG(4, "Outer ring not clockwise, forcing clockwise\n");

					reverse_points(lwmultipolygon->geoms[i]->rings[j]->npoints,
						       &xpts[shpparts[shpring]],
						       &ypts[shpparts[shpring]],
						       &zpts[shpparts[shpring]],
						       &mpts[shpparts[shpring]]);
				}
			}
			else
			{
				if (is_clockwise(lwmultipolygon->geoms[i]->rings[j]->npoints,
						 &xpts[shpparts[shpring]],
						 &ypts[shpparts[shpring]],
						 NULL))
				{
					LWDEBUGF(
					    4, "Inner ring %d not counter-clockwise, forcing counter-clockwise\n", i);

					reverse_points(lwmultipolygon->geoms[i]->rings[j]->npoints,
						       &xpts[shpparts[shpring]],
						       &ypts[shpparts[shpring]],
						       &zpts[shpparts[shpring]],
						       &mpts[shpparts[shpring]]);
				}
			}

			/* Increment the ring counter */
			shpring++;
		}
	}

	obj =
	    SHPCreateObject(state->outshptype, -1, shpringtotal, shpparts, NULL, shppointtotal, xpts, ypts, zpts, mpts);

	free(xpts);
	free(ypts);
	free(zpts);
	free(mpts);
	free(shpparts);

	return obj;
}

static SHPObject *
create_linestring(SHPDUMPERSTATE *state, LWLINE *lwlinestring)
{
	SHPObject *obj = NULL;
	POINT4D p4d;
	uint32_t i;

	double *xpts, *ypts, *zpts, *mpts;

	/* Allocate storage for points */
	xpts = malloc(sizeof(double) * lwlinestring->points->npoints);
	ypts = malloc(sizeof(double) * lwlinestring->points->npoints);
	zpts = malloc(sizeof(double) * lwlinestring->points->npoints);
	mpts = malloc(sizeof(double) * lwlinestring->points->npoints);

	/* malloc(0) may return NULL, so only treat non-NULL as a
	 * failure when a non-zero amount was actually requested. */
	if (lwlinestring->points->npoints > 0 && (!xpts || !ypts || !zpts || !mpts))
	{
		free_shape_arrays(xpts, ypts, zpts, mpts, NULL);
		return NULL;
	}

	/* Grab the points: note getPoint4d will correctly handle
	the case where the POINTs don't contain Z or M coordinates */
	for (i = 0; i < lwlinestring->points->npoints; i++)
	{
		p4d = getPoint4d(lwlinestring->points, i);

		xpts[i] = p4d.x;
		ypts[i] = p4d.y;
		zpts[i] = p4d.z;
		mpts[i] = p4d.m;

		LWDEBUGF(4, "Linestring - Point: [%u] %g %g %g %g", i, xpts[i], ypts[i], zpts[i], mpts[i]);
	}

	obj = SHPCreateObject(
	    state->outshptype, -1, 0, NULL, NULL, lwlinestring->points->npoints, xpts, ypts, zpts, mpts);

	free(xpts);
	free(ypts);
	free(zpts);
	free(mpts);

	return obj;
}

static SHPObject *
create_multilinestring(SHPDUMPERSTATE *state, LWMLINE *lwmultilinestring)
{
	SHPObject *obj = NULL;
	POINT4D p4d;
	uint32_t i, j;

	double *xpts, *ypts, *zpts, *mpts;

	int *shpparts, shppointtotal = 0, shppoint = 0;

	/* Allocate storage for ring pointers */
	shpparts = malloc(sizeof(int) * lwmultilinestring->ngeoms);

	/* First count through all the points in each linestring so we now how much memory is required */
	for (i = 0; i < lwmultilinestring->ngeoms; i++)
		shppointtotal += lwmultilinestring->geoms[i]->points->npoints;

	LWDEBUGF(3, "Total number of points: %d", shppointtotal);

	/* Allocate storage for points */
	xpts = malloc(sizeof(double) * shppointtotal);
	ypts = malloc(sizeof(double) * shppointtotal);
	zpts = malloc(sizeof(double) * shppointtotal);
	mpts = malloc(sizeof(double) * shppointtotal);

	/* malloc(0) may return NULL, so only treat non-NULL as a
	 * failure when a non-zero amount was actually requested. */
	if ((lwmultilinestring->ngeoms > 0 && !shpparts) ||
	    (shppointtotal > 0 && (!xpts || !ypts || !zpts || !mpts)))
	{
		free_shape_arrays(xpts, ypts, zpts, mpts, shpparts);
		return NULL;
	}

	/* Iterate through each linestring setting up shpparts to point to the beginning of each line */
	for (i = 0; i < lwmultilinestring->ngeoms; i++)
	{
		/* For each linestring, store the integer coordinate offset for the start of each line */
		shpparts[i] = shppoint;

		for (j = 0; j < lwmultilinestring->geoms[i]->points->npoints; j++)
		{
			p4d = getPoint4d(lwmultilinestring->geoms[i]->points, j);

			xpts[shppoint] = p4d.x;
			ypts[shppoint] = p4d.y;
			zpts[shppoint] = p4d.z;
			mpts[shppoint] = p4d.m;

			LWDEBUGF(4,
				 "Linestring %d - Point: %g %g %g %g",
				 i,
				 xpts[shppoint],
				 ypts[shppoint],
				 zpts[shppoint],
				 mpts[shppoint]);

			/* Increment the point counter */
			shppoint++;
		}
	}

	obj = SHPCreateObject(
	    state->outshptype, -1, lwmultilinestring->ngeoms, shpparts, NULL, shppoint, xpts, ypts, zpts, mpts);

	free(shpparts);
	free(xpts);
	free(ypts);
	free(zpts);
	free(mpts);

	return obj;
}

/*Reverse the clockwise-ness of the point list... */
static int
reverse_points(int num_points, double *x, double *y, double *z, double *m)
{

	int i, j;
	double temp;
	j = num_points - 1;
	for (i = 0; i < num_points; i++)
	{
		if (j <= i)
		{
			break;
		}
		temp = x[j];
		x[j] = x[i];
		x[i] = temp;

		temp = y[j];
		y[j] = y[i];
		y[i] = temp;

		if (z)
		{
			temp = z[j];
			z[j] = z[i];
			z[i] = temp;
		}

		if (m)
		{
			temp = m[j];
			m[j] = m[i];
			m[i] = temp;
		}

		j--;
	}
	return 1;
}

/* Return 1 if the points are in clockwise order */
static int
is_clockwise(int num_points, double *x, double *y, double *z)
{
	int i;
	double x0, y0;
	double area = 0.0;

	if (num_points < 3 || !x || !y)
		return 1;

	x0 = x[0];
	y0 = y[0];

	for (i = 0; i < num_points - 1; i++)
	{
		/* calculate the area relative to the first point
		 * for safer accuracy with large coordinates */
		area += (x[i] - x0) * (y[i + 1] - y0) - (y[i] - y0) * (x[i + 1] - x0);
	}

	return area > 0.0 ? 0 : 1;
}

static char *
trim_user_query(const char *usrquery)
{
	char *query = strdup(usrquery);
	char *end;

	if (!query)
		return NULL;

	end = query + strlen(query);

	while (end > query && isspace((unsigned char)end[-1]))
		end--;

	while (end > query && end[-1] == ';')
	{
		end--;
		while (end > query && isspace((unsigned char)end[-1]))
			end--;
	}

	*end = '\0';
	return query;
}

static char *
ShpDumperGetDataSource(SHPDUMPERSTATE *state, const char *alias)
{
	char *source;

	if (state->config->usrquery)
	{
		char *query = trim_user_query(state->config->usrquery);
		if (!query)
			return NULL;
		source = core_asprintf("(%s) AS \"%s\"", query, alias ? alias : USERQUERY_SOURCE_ALIAS);
		free(query);
		return source;
	}

	{
		char *quoted_table = quote_identifier(state->table);
		char *quoted_schema = state->schema ? quote_identifier(state->schema) : NULL;
		if (!quoted_table || (state->schema && !quoted_schema))
		{
			free(quoted_table);
			free(quoted_schema);
			return NULL;
		}
		if (state->schema)
			source = core_asprintf(
			    "%s.%s%s%s", quoted_schema, quoted_table, alias ? " AS " : "", alias ? alias : "");
		else
			source = core_asprintf("%s%s%s", quoted_table, alias ? " AS " : "", alias ? alias : "");
		free(quoted_table);
		free(quoted_schema);
	}

	return source;
}

/*
 * Return the maximum octet_length from the selected source.
 * Return -1 on error.
 */
static int
getMaxFieldSize(SHPDUMPERSTATE *state, char *fname)
{
	int size;
	char *source;
	char *quoted;
	stringbuffer_t query;
	PGresult *res = NULL;

	/*( this is ugly: don't forget counting the length  */
	/* when changing the fixed query strings ) */

	source = ShpDumperGetDataSource(state, NULL);
	quoted = quote_identifier(fname);
	if (!source || !quoted)
	{
		free(source);
		free(quoted);
		return -1;
	}

	stringbuffer_init(&query);
	stringbuffer_aprintf(&query, "select max(octet_length(%s::text)) from %s", quoted, source);
	free(quoted);
	free(source);

	LWDEBUGF(4, "maxFieldLenQuery: %s\n", stringbuffer_getstring(&query));

	res = PQexec(state->conn, stringbuffer_getstring(&query));
	stringbuffer_release(&query);
	if (!res || PQresultStatus(res) != PGRES_TUPLES_OK)
	{
		printf(_("Querying for maximum field length: %s"), PQerrorMessage(state->conn));
		if (res)
			PQclear(res);
		return -1;
	}

	if (PQntuples(res) <= 0)
	{
		PQclear(res);
		return -1;
	}
	size = atoi(PQgetvalue(res, 0, 0));
	PQclear(res);
	return size;
}

char *
shapetypename(int num)
{
	switch (num)
	{
	case SHPT_NULL:
		return "Null Shape";
	case SHPT_POINT:
		return "Point";
	case SHPT_ARC:
		return "PolyLine";
	case SHPT_POLYGON:
		return "Polygon";
	case SHPT_MULTIPOINT:
		return "MultiPoint";
	case SHPT_POINTZ:
		return "PointZ";
	case SHPT_ARCZ:
		return "PolyLineZ";
	case SHPT_POLYGONZ:
		return "PolygonZ";
	case SHPT_MULTIPOINTZ:
		return "MultiPointZ";
	case SHPT_POINTM:
		return "PointM";
	case SHPT_ARCM:
		return "PolyLineM";
	case SHPT_POLYGONM:
		return "PolygonM";
	case SHPT_MULTIPOINTM:
		return "MultiPointM";
	case SHPT_MULTIPATCH:
		return "MultiPatch";
	default:
		return "Unknown";
	}
}

/* This is taken and adapted from dbfopen.c of shapelib */
static char *
nullDBFValue(char fieldType)
{
	switch (fieldType)
	{
	case FTInteger:
	case FTDouble:
		/* NULL numeric fields have value "****************" */
		return "****************";

	case FTDate:
		/* NULL date fields have value "00000000" */
		return "        ";

	case FTLogical:
		/* NULL boolean fields have value "?" */
		return "?";

	default:
		/* empty string fields are considered NULL */
		return "";
	}
}

/**
 * @brief Make appropriate formatting of a DBF value based on type.
 * 		Might return untouched input or pointer to static private
 * 		buffer: use return value right away.
 */
static char *
goodDBFValue(char *in, char fieldType)
{
	/*
	 * We only work on FTLogical and FTDate.
	 * FTLogical is 1 byte, FTDate is 8 byte (YYYYMMDD)
	 * We allocate space for 9 bytes to take
	 * terminating null into account
	 */
	static char buf[9];

	switch (fieldType)
	{
	case FTLogical:
		buf[0] = lw_ascii_toupper(in[0]);
		buf[1] = '\0';
		return buf;
	case FTDate:
		buf[0] = in[0]; /* Y */
		buf[1] = in[1]; /* Y */
		buf[2] = in[2]; /* Y */
		buf[3] = in[3]; /* Y */
		buf[4] = in[5]; /* M */
		buf[5] = in[6]; /* M */
		buf[6] = in[8]; /* D */
		buf[7] = in[9]; /* D */
		buf[8] = '\0';
		return buf;
	default:
		return in;
	}
}

/*
 * DBF names have a byte limit. Walk whole characters because a multibyte
 * client encoding can use ASCII-valued trail bytes.
 */
static void
copy_dbf_name(char *dst, const char *src, size_t limit, int encoding, bool keep_case)
{
	size_t remaining = strlen(src);
	if (remaining > limit)
		remaining = limit;

	while (remaining)
	{
		size_t width = PQmblen(src, encoding);
		if (width > remaining)
			break;

		if (width == 1 && !keep_case)
			*dst = lw_ascii_toupper(*src);
		else
			memcpy(dst, src, width);

		src += width;
		dst += width;
		remaining -= width;
	}
	*dst = '\0';
}

static bool
dbf_names_equal(const char *left, const char *right, int encoding)
{
	while (*left && *right)
	{
		int width = PQmblen(left, encoding);
		if (width != PQmblen(right, encoding))
			return false;
		if (width == 1)
		{
			if (lw_ascii_toupper(*left) != lw_ascii_toupper(*right))
				return false;
		}
		else if (strncmp(left, right, width) != 0)
			return false;
		left += width;
		right += width;
	}
	return *left == *right;
}

char *
convert_bytes_to_hex(uint8_t *ewkb, size_t size)
{
	size_t i;
	char *hexewkb;

	/* Convert the byte stream to a hex string using liblwgeom's deparse_hex function */
	hexewkb = malloc(size * 2 + 1);
	if (!hexewkb)
	{
		return NULL;
	}

	for (i = 0; i < size; ++i)
		deparse_hex(ewkb[i], &hexewkb[i * 2]);
	hexewkb[size * 2] = '\0';

	return hexewkb;
}

/**
 * @brief Creates ESRI .prj file for this shp output
 * 		It looks in the spatial_ref_sys table and outputs the srtext field for this data
 * 		If data is a table will use geometry_columns, if a query or view will read SRID from query output.
 *	@warning Will give warning and not output a .prj file if SRID is -1, Unknown, mixed SRIDS or not found in
 * spatial_ref_sys.  The dbf and shp will still be output.
 */
static int
projFileCreate(SHPDUMPERSTATE *state)
{
	FILE *fp;
	char *pszFullname, *pszBasename;
	int i;

	char *pszFilename = state->shp_file;
	char *schema = state->schema;
	char *table = state->table;
	char *geo_col_name = state->geo_col_name;

	char *srtext;
	char *query;
	char *source;
	char *quoted_geo_col_name;
	const char *paramValues[3];
	int nParams = 0;
	int result;
	PGresult *res;

	/**************************************************
	 * Get what kind of spatial ref is the selected geometry field
	 * In table mode, first look up the projection in geometry_columns. If that
	 * lookup has no match, derive it from the selected table's rows.
	 * COALESCE skips the row-derived query when the catalog has a match.
	 **************************************************/
	source = ShpDumperGetDataSource(state, "g");
	quoted_geo_col_name = quote_identifier(geo_col_name);
	if (!source || !quoted_geo_col_name)
		query = NULL;
	else if (state->config->usrquery)
	{
		query = core_asprintf(
		    "SELECT COALESCE((SELECT CASE WHEN COUNT(DISTINCT sr.srid) > 1 THEN 'm' ELSE MAX(sr.srtext) END As srtext "
		    " FROM %s INNER JOIN spatial_ref_sys sr ON sr.srid = ST_SRID((g.%s)::geometry)) , ' ') As srtext ",
		    source,
		    quoted_geo_col_name);
	}
	else if (schema)
	{
		query = core_asprintf(
		    "SELECT COALESCE((SELECT sr.srtext "
		    " FROM  geometry_columns As gc INNER JOIN spatial_ref_sys sr ON sr.srid = gc.srid "
		    " WHERE gc.f_table_schema = $1 AND gc.f_table_name = $2 AND gc.f_geometry_column = $3 LIMIT 1),  "
		    " (SELECT CASE WHEN COUNT(DISTINCT sr.srid) > 1 THEN 'm' ELSE MAX(sr.srtext) END As srtext "
		    " FROM %s INNER JOIN spatial_ref_sys sr ON sr.srid = ST_SRID((g.%s)::geometry)) , ' ') As srtext ",
		    source,
		    quoted_geo_col_name);
		paramValues[0] = schema;
		paramValues[1] = table;
		paramValues[2] = geo_col_name;
		nParams = 3;
	}
	else
	{
		query = core_asprintf(
		    "SELECT COALESCE((SELECT sr.srtext "
		    " FROM  geometry_columns As gc INNER JOIN spatial_ref_sys sr ON sr.srid = gc.srid "
		    " WHERE gc.f_table_name = $1 AND gc.f_geometry_column = $2 AND pg_table_is_visible(to_regclass(format('%%I.%%I', gc.f_table_schema, gc.f_table_name))) LIMIT 1),  "
		    " (SELECT CASE WHEN COUNT(DISTINCT sr.srid) > 1 THEN 'm' ELSE MAX(sr.srtext) END as srtext "
		    " FROM %s INNER JOIN spatial_ref_sys sr ON sr.srid = ST_SRID((g.%s)::geometry)), ' ') As srtext ",
		    source,
		    quoted_geo_col_name);
		paramValues[0] = table;
		paramValues[1] = geo_col_name;
		nParams = 2;
	}
	free(source);
	free(quoted_geo_col_name);
	if (!query)
	{
		snprintf(state->message, SHPDUMPERMSGLEN, _("WARNING: Out of memory building prj query"));
		return SHPDUMPERWARN;
	}

	LWDEBUGF(3, "%s\n", query);

	if (nParams)
		res = PQexecParams(state->conn, query, nParams, NULL, paramValues, NULL, NULL, 0);
	else
		res = PQexec(state->conn, query);

	if (!res || PQresultStatus(res) != PGRES_TUPLES_OK)
	{
		snprintf(state->message,
			 SHPDUMPERMSGLEN,
			 _("WARNING: Could not execute prj query: %s"),
			 res ? PQresultErrorMessage(res) : PQerrorMessage(state->conn));
		if (res)
			PQclear(res);
		free(query);
		return SHPDUMPERWARN;
	}

	for (i = 0; i < PQntuples(res); i++)
	{
		srtext = PQgetvalue(res, i, 0);
		if (strcmp(srtext, "m") == 0)
		{
			snprintf(state->message,
				 SHPDUMPERMSGLEN,
				 _("WARNING: Mixed set of spatial references. No prj file will be generated"));
			PQclear(res);
			free(query);
			return SHPDUMPERWARN;
		}
		else
		{
			if (srtext[0] == ' ')
			{
				snprintf(
				    state->message,
				    SHPDUMPERMSGLEN,
				    _("WARNING: Cannot determine spatial reference (empty table or unknown spatial ref). No prj file will be generated."));
				PQclear(res);
				free(query);
				return SHPDUMPERWARN;
			}
			else
			{
				/* -------------------------------------------------------------------- */
				/*	Compute the base (layer) name.  If there is any extension	*/
				/*	on the passed in filename we will strip it off.			*/
				/* -------------------------------------------------------------------- */
				pszBasename = (char *)malloc(strlen(pszFilename) + 5);
				if (!pszBasename)
				{
					snprintf(state->message,
						 SHPDUMPERMSGLEN,
						 _("Out of memory allocating filename buffer"));
					PQclear(res);
					free(query);
					return SHPDUMPERERR;
				}
				strcpy(pszBasename, pszFilename);
				for (i = (int)strlen(pszBasename) - 1;
				     i > 0 && pszBasename[i] != '.' && pszBasename[i] != '/' && pszBasename[i] != '\\';
				     i--)
				{}

				if (i >= 0 && pszBasename[i] == '.')
					pszBasename[i] = '\0';

				pszFullname = core_asprintf("%s.prj", pszBasename);
				free(pszBasename);

				/* -------------------------------------------------------------------- */
				/*      Create the file.                                                */
				/* -------------------------------------------------------------------- */
				fp = fopen(pszFullname, "wb");
				if (fp == NULL)
				{
					free(pszFullname);
					free(query);
					return 0;
				}
				else
				{
					result = fputs(srtext, fp);
					LWDEBUGF(3, "\n result %d proj SRText is %s .\n", result, srtext);
					if (result == EOF)
					{
						fclose(fp);
						free(pszFullname);
						PQclear(res);
						free(query);
						return 0;
					}
				}
				fclose(fp);
				free(pszFullname);
			}
		}
	}
	PQclear(res);
	free(query);
	return SHPDUMPEROK;
}

static int
getTableInfo(SHPDUMPERSTATE *state)
{

	/* Get some more information from the table:
		- count = total number of geometries/geographies in the table

	   and if we have found a suitable geometry column:

		- max = maximum number of dimensions within the geometry/geography column
		- geometrytype = string representing the geometry/geography type, e.g. POINT

	   Since max/geometrytype already require a sequential scan of the table, we may as
	   well get the row count too.
	 */

	PGresult *res;
	char *query = NULL;
	char *source;
	char *quoted_geo_col_name = NULL;
	int tmpint;

	source = ShpDumperGetDataSource(state, NULL);
	if (state->geo_col_name)
		quoted_geo_col_name = quote_identifier(state->geo_col_name);
	if (source && quoted_geo_col_name)
	{
		query = core_asprintf(
		    "SELECT count(1), max(ST_zmflag(%s::geometry)), geometrytype(%s::geometry) FROM %s GROUP BY 3",
		    quoted_geo_col_name,
		    quoted_geo_col_name,
		    source);
	}
	else if (source && !state->geo_col_name)
	{
		/* Otherwise... just a row count will do */
		query = core_asprintf("SELECT count(1) FROM %s", source);
	}
	free(source);
	free(quoted_geo_col_name);
	if (!query)
	{
		snprintf(state->message, SHPDUMPERMSGLEN, _("ERROR: Out of memory building table metadata query"));
		return SHPDUMPERERR;
	}

	LWDEBUGF(3, "Table metadata query: %s\n", query);

	res = PQexec(state->conn, query);
	free(query);

	if (!res || PQresultStatus(res) != PGRES_TUPLES_OK)
	{
		snprintf(state->message,
			 SHPDUMPERMSGLEN,
			 _("ERROR: Could not execute table metadata query: %s"),
			 res ? PQresultErrorMessage(res) : PQerrorMessage(state->conn));
		if (res)
			PQclear(res);
		return SHPDUMPERERR;
	}

	/* Make sure we error if the table is empty */
	if (PQntuples(res) == 0)
	{
		snprintf(state->message, SHPDUMPERMSGLEN, _("ERROR: Could not determine table metadata (empty table)"));
		PQclear(res);
		return SHPDUMPERERR;
	}

	/* If we have a geo* column, get the dimension, type and count information */
	if (state->geo_col_name)
	{
		/* If a table has a geometry column containing mixed types then
		   the metadata query will return multiple rows. We need to cycle
		   through all rows to determine if the type combinations are valid.

		   Note that if we find a combination of a MULTI and non-MULTI geometry
		   of the same type, we always choose MULTI to ensure that everything
		   gets output correctly. The create_* conversion functions are clever
		   enough to up-convert the non-MULTI geometry to a MULTI in this case. */

		int dummy, i;
		uint8_t type = 0;
		int typefound = 0, typemismatch = 0;

		state->rowcount = 0;

		for (i = 0; i < PQntuples(res); i++)
		{
			/* skip null geometries */
			if (PQgetisnull(res, i, 2))
			{
				state->rowcount += atoi(PQgetvalue(res, i, 0));
				continue;
			}

			geometry_type_from_string(PQgetvalue(res, i, 2), &type, &dummy, &dummy);

			/* We can always set typefound to that of the first column found */
			if (!typefound)
				typefound = type;

			switch (type)
			{
			case MULTIPOINTTYPE:
				if (typefound != MULTIPOINTTYPE && typefound != POINTTYPE)
					typemismatch = 1;
				else
					typefound = MULTIPOINTTYPE;
				break;

			case MULTILINETYPE:
				if (typefound != MULTILINETYPE && typefound != LINETYPE)
					typemismatch = 1;
				else
					typefound = MULTILINETYPE;
				break;

			case MULTIPOLYGONTYPE:
				if (typefound != MULTIPOLYGONTYPE && typefound != POLYGONTYPE)
					typemismatch = 1;
				else
					typefound = MULTIPOLYGONTYPE;
				break;

			case POINTTYPE:
				if (typefound != POINTTYPE && typefound != MULTIPOINTTYPE)
					typemismatch = 1;
				else if (!lwtype_is_collection(type))
					typefound = POINTTYPE;
				break;

			case LINETYPE:
				if (typefound != LINETYPE && typefound != MULTILINETYPE)
					typemismatch = 1;
				else if (!lwtype_is_collection(type))
					typefound = LINETYPE;
				break;

			case POLYGONTYPE:
				if (typefound != POLYGONTYPE && typefound != MULTIPOLYGONTYPE)
					typemismatch = 1;
				else if (!lwtype_is_collection(type))
					typefound = POLYGONTYPE;
				break;
			}

			/* Update the rowcount for each type */
			state->rowcount += atoi(PQgetvalue(res, i, 0));

			/* Set up the dimension output type (note: regardless of how many rows
				 the table metadata query returns, this value will be the same. But
				 we'll choose to use the first value anyway) */
			tmpint = atoi(PQgetvalue(res, i, 1));
			switch (tmpint)
			{
			case 0:
				state->outtype = 's';
				break;
			case 1:
				state->outtype = 'm';
				break;
			default:
				state->outtype = 'z';
				break;
			}
		}

		/* Flag an error if the table contains incompatible geometry combinations */
		if (typemismatch)
		{
			snprintf(
			    state->message, SHPDUMPERMSGLEN, _("ERROR: Incompatible mixed geometry types in table"));
			PQclear(res);
			return SHPDUMPERERR;
		}

		/* Set up the shapefile output type based upon the dimension information */
		switch (typefound)
		{
		case POINTTYPE:
			switch (state->outtype)
			{
			case 'z':
				state->outshptype = SHPT_POINTZ;
				break;

			case 'm':
				state->outshptype = SHPT_POINTM;
				break;

			default:
				state->outshptype = SHPT_POINT;
			}
			break;

		case MULTIPOINTTYPE:
			switch (state->outtype)
			{
			case 'z':
				state->outshptype = SHPT_MULTIPOINTZ;
				break;

			case 'm':
				state->outshptype = SHPT_MULTIPOINTM;
				break;

			default:
				state->outshptype = SHPT_MULTIPOINT;
			}
			break;

		case LINETYPE:
		case MULTILINETYPE:
			switch (state->outtype)
			{
			case 'z':
				state->outshptype = SHPT_ARCZ;
				break;

			case 'm':
				state->outshptype = SHPT_ARCM;
				break;

			default:
				state->outshptype = SHPT_ARC;
			}
			break;

		case POLYGONTYPE:
		case MULTIPOLYGONTYPE:
			switch (state->outtype)
			{
			case 'z':
				state->outshptype = SHPT_POLYGONZ;
				break;

			case 'm':
				state->outshptype = SHPT_POLYGONM;
				break;

			default:
				state->outshptype = SHPT_POLYGON;
			}
			break;
		}
	}
	else
	{
		/* Without a geo* column the total is simply the first (COUNT) column */
		state->rowcount = atoi(PQgetvalue(res, 0, 0));
	}

	/* Dispose of the result set */
	PQclear(res);

	return SHPDUMPEROK;
}

/* Default configuration settings */
void
set_dumper_config_defaults(SHPDUMPERCONFIG *config)
{
	config->conn = malloc(sizeof(SHPCONNECTIONCONFIG));
	if (config->conn)
	{
		config->conn->host = NULL;
		config->conn->port = NULL;
		config->conn->database = NULL;
		config->conn->username = NULL;
		config->conn->password = NULL;
	}

	config->password_prompt = SHPDUMPER_PROMPT_AUTO;
	config->table = NULL;
	config->schema = NULL;
	config->usrquery = NULL;
	config->binary = 0;
	config->shp_file = NULL;
	config->dswitchprovided = 0;
	config->includegid = 0;
	config->unescapedattrs = 0;
	config->geo_col_name = NULL;
	config->keep_fieldname_case = 0;
	config->fetchsize = 100;
	config->column_map_filename = NULL;
	config->quiet = 0;
}

/* Create a new shapefile state object */
SHPDUMPERSTATE *
ShpDumperCreate(SHPDUMPERCONFIG *config)
{
	SHPDUMPERSTATE *state;

	/* Create a new state object and assign the config to it */
	state = malloc(sizeof(SHPDUMPERSTATE));
	if (!state)
		return NULL;

	state->config = config;

	/* Set any state defaults */
	state->conn = NULL;
	state->dbf = NULL;
	state->shp = NULL;
	state->outtype = 's';
	state->outshptype = 0;
	state->geom_oid = 0;
	state->geog_oid = 0;
	state->schema = NULL;
	state->table = NULL;
	state->geo_col_name = NULL;
	state->fetch_query = NULL;
	state->fetchres = NULL;
	state->main_scan_query = NULL;
	state->dbffieldnames = NULL;
	state->dbffieldtypes = NULL;
	state->pgfieldnames = NULL;
	state->pgfieldlens = NULL;
	state->pgfieldtypmods = NULL;
	state->generate_dbf_id = LW_FALSE;
	state->message[0] = '\0';
	colmap_init(&state->column_map);

	return state;
}

static void
ShpDumperSecureZero(void *ptr, size_t len)
{
	if (!ptr || len == 0)
		return;
#if defined(_WIN32) && !defined(__CYGWIN__)
	SecureZeroMemory(ptr, len);
#elif defined(HAVE_EXPLICIT_BZERO)
	explicit_bzero(ptr, len);
#elif defined(HAVE_MEMSET_EXPLICIT)
	(void)memset_explicit(ptr, 0, len);
#elif defined(HAVE_MEMSET_S)
	(void)memset_s(ptr, len, 0, len);
#else
#error "pgsql2shp requires SecureZeroMemory, explicit_bzero, memset_s, or memset_explicit to clear passwords"
#endif
}

static void
ShpDumperFreeSecret(char *secret)
{
	if (!secret)
		return;
	ShpDumperSecureZero(secret, strlen(secret));
	free(secret);
}

/* Generate the database connection string used by a state */
char *
ShpDumperGetConnectionStringFromConn(SHPCONNECTIONCONFIG *conn)
{
	stringbuffer_t cs;
	stringbuffer_init(&cs);

	if (conn->host)
		stringbuffer_aprintf(&cs, " host=%s", conn->host);

	if (conn->port)
		stringbuffer_aprintf(&cs, " port=%s", conn->port);

	if (conn->username)
		stringbuffer_aprintf(&cs, " user=%s", conn->username);

	if (conn->database)
		stringbuffer_aprintf(&cs, " dbname=%s", conn->database);

	if (!getenv("PGCLIENTENCODING"))
		stringbuffer_append(&cs, " client_encoding=UTF8");

	/* Append password last and pre-size stringbuffer so stringbuffer_aprintf
	 * cannot reallocate and leave unwiped password bytes in an old chunk. */
	if (cs.success && conn->password)
	{
		char *password = escape_connection_string(conn->password);

		if (!password)
			cs.success = false;
		else
		{
			size_t pw_len = strlen(password);
			size_t required;
			cs.success = lw_size_add(sizeof(" password=''"), pw_len, &required) &&
				     stringbuffer_makeroom(&cs, required) &&
				     stringbuffer_aprintf(&cs, " password='%s'", password) >= 0;
			if (password != conn->password)
				ShpDumperFreeSecret(password);
		}
	}

	if (!cs.success)
	{
		ShpDumperSecureZero(cs.str_start, cs.capacity);
		stringbuffer_release(&cs);
		return NULL;
	}

	return cs.str_start;
}

static PGconn *
ShpDumperConnectWithConn(SHPCONNECTIONCONFIG *conn)
{
	PGconn *pgconn;
	char *connstring = ShpDumperGetConnectionStringFromConn(conn);
	if (!connstring)
		return NULL;
	pgconn = PQconnectdb(connstring);
	ShpDumperFreeSecret(connstring);
	return pgconn;
}

static PGconn *
ShpDumperConnectWithPassword(SHPCONNECTIONCONFIG *base, char *password)
{
	SHPCONNECTIONCONFIG conn_copy = *base;
	PGconn *pgconn;

	conn_copy.password = password;
	pgconn = ShpDumperConnectWithConn(&conn_copy);
	ShpDumperFreeSecret(password);
	return pgconn;
}

#if HAVE_TERMIOS_H || (defined(_WIN32) && !defined(__CYGWIN__))
static int
ShpDumperAppendPasswordChar(char **buf, size_t *cap, size_t *len, int ch)
{
	if (ch == '\0' || *len + 1 >= SHPDUMPER_MAX_PASSWORD_LEN)
		return 0;
	if (*len + 1 >= *cap)
	{
		size_t new_cap = *cap * 2;
		char *new_buf;
		if (new_cap > SHPDUMPER_MAX_PASSWORD_LEN)
			new_cap = SHPDUMPER_MAX_PASSWORD_LEN;
		new_buf = malloc(new_cap);
		if (!new_buf)
			return 0;
		memcpy(new_buf, *buf, *len);
		ShpDumperSecureZero(*buf, *cap);
		free(*buf);
		*buf = new_buf;
		*cap = new_cap;
	}
	(*buf)[(*len)++] = ch;
	return 1;
}

static char *
ShpDumperFinishPasswordBuf(char *buf, size_t cap, size_t len, int ok)
{
	if (!buf)
		return NULL;
	if (ok)
	{
		while (len > 0 && buf[len - 1] == '\r')
			len--;
		buf[len] = '\0';
		return buf;
	}
	ShpDumperSecureZero(buf, cap);
	free(buf);
	return NULL;
}
#endif

#if defined(_WIN32) && !defined(__CYGWIN__)
static HANDLE prompt_console;
static DWORD prompt_console_mode;

/* Console control callbacks run on another thread.  Restore echo before the
 * standard Ctrl-C termination so no reader can continue with echo enabled. */
static BOOL WINAPI
ShpDumperPromptConsoleControl(DWORD type)
{
	if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT)
	{
		(void)SetConsoleMode(prompt_console, prompt_console_mode);
		ExitProcess(0xC000013A); /* STATUS_CONTROL_C_EXIT */
	}
	return FALSE;
}

static char *
ShpDumperReadConsolePassword(FILE *input)
{
	size_t cap = 128;
	size_t len = 0;
	char *buf = malloc(cap);
	int ok = !!buf;
	int ch;

	while (ok && (ch = fgetc(input)) != EOF)
	{
		if (ch == '\n')
			break;
		ok = ShpDumperAppendPasswordChar(&buf, &cap, &len, ch);
	}
	if (ok && ((len == 0 && feof(input)) || ferror(input)))
		ok = 0;
	return ShpDumperFinishPasswordBuf(buf, cap, len, ok);
}

static char *
ShpDumperPromptConsole(FILE *stream, FILE *output)
{
	HANDLE input = (HANDLE)_get_osfhandle(_fileno(stream));
	DWORD old_mode;
	char *result = NULL;

	if (!GetConsoleMode(input, &old_mode))
		return NULL;
	prompt_console = input;
	prompt_console_mode = old_mode;
	if (!SetConsoleCtrlHandler(ShpDumperPromptConsoleControl, TRUE))
		return NULL;
	if (SetConsoleMode(input, old_mode & ~ENABLE_ECHO_INPUT))
	{
		if (fputs(_("Password: "), output) != EOF && fflush(output) == 0)
			result = ShpDumperReadConsolePassword(stream);
		(void)SetConsoleMode(input, old_mode);
		fputc('\n', output);
		fflush(output);
	}
	(void)SetConsoleCtrlHandler(ShpDumperPromptConsoleControl, FALSE);
	return result;
}
#endif

#if HAVE_TERMIOS_H && !(defined(_WIN32) && !defined(__CYGWIN__))
static volatile sig_atomic_t prompt_signal;

static void
ShpDumperPromptSignal(int signo)
{ prompt_signal = signo; }

/* Restore the terminal before delivering an interruption to the original
 * signal handler. A suspended prompt starts over when resumed. */
static char *
ShpDumperReadPasswordOnce(int fd, FILE *output, bool *suspended)
{
	const int signals[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGTSTP};
	const size_t nsignals = sizeof(signals) / sizeof(signals[0]);
	struct sigaction action = {0};
	struct sigaction previous[sizeof(signals) / sizeof(signals[0])];
	int hook_installed[sizeof(signals) / sizeof(signals[0])] = {0};
	sigset_t blocked, oldmask;
	struct termios original, hidden;
	char *result = NULL;
	int hooks_ok = 1;
	int echo_disabled = 0;

	*suspended = false;
	if (fd < 0 || fd >= FD_SETSIZE)
		return NULL;
	sigemptyset(&blocked);
	for (size_t i = 0; i < nsignals; i++)
		sigaddset(&blocked, signals[i]);
	if (sigprocmask(SIG_BLOCK, &blocked, &oldmask) != 0)
		return NULL;
	prompt_signal = 0;
	action.sa_handler = ShpDumperPromptSignal;
	sigemptyset(&action.sa_mask);
	for (size_t i = 0; i < nsignals; i++)
	{
		if (sigaction(signals[i], NULL, &previous[i]) != 0)
		{
			hooks_ok = 0;
			break;
		}
		if (previous[i].sa_handler != SIG_IGN)
		{
			if (sigaction(signals[i], &action, NULL) != 0)
			{
				hooks_ok = 0;
				break;
			}
			hook_installed[i] = 1;
		}
	}
	if (hooks_ok && tcgetattr(fd, &original) == 0)
	{
		hidden = original;
		hidden.c_lflag &= ~ECHO;
		echo_disabled = (tcsetattr(fd, TCSAFLUSH, &hidden) == 0);
	}
	if (echo_disabled)
	{
		size_t cap = 128;
		size_t len = 0;
		char *buf = malloc(cap);
		bool ok = buf && fputs(_("Password: "), output) != EOF && fflush(output) == 0;

		while (ok && !prompt_signal)
		{
			fd_set readable;
			int ready;
			char ch;
			ssize_t nread;

			do
			{
				FD_ZERO(&readable);
				FD_SET(fd, &readable);
				ready = pselect(fd + 1, &readable, NULL, NULL, NULL, &oldmask);
			} while (ready < 0 && errno == EINTR && !prompt_signal);
			if (ready <= 0 || prompt_signal)
			{
				ok = 0;
				break;
			}
			nread = read(fd, &ch, 1);
			if (nread < 0)
			{
				if (errno == EINTR && !prompt_signal)
					continue;
				ok = 0;
				break;
			}
			if (nread == 0)
			{
				if (len == 0)
					ok = 0;
				break;
			}
			if (ch == '\n')
				break;
			ok = ShpDumperAppendPasswordChar(&buf, &cap, &len, ch);
		}
		(void)tcsetattr(fd, TCSAFLUSH, &original);
		fputc('\n', output);
		fflush(output);
		result = ShpDumperFinishPasswordBuf(buf, cap, len, ok && !prompt_signal);
	}
	for (size_t i = 0; i < nsignals; i++)
	{
		if (hook_installed[i])
			(void)sigaction(signals[i], &previous[i], NULL);
	}
	(void)sigprocmask(SIG_SETMASK, &oldmask, NULL);
	if (prompt_signal)
	{
		*suspended = prompt_signal == SIGTSTP;
		(void)raise(prompt_signal);
	}
	return result;
}

static char *
ShpDumperReadPassword(int fd, FILE *output)
{
	char *result;
	bool suspended;

	do
	{
		result = ShpDumperReadPasswordOnce(fd, output, &suspended);
	} while (suspended);
	return result;
}
#endif

static char *
ShpDumperPromptPassword(void)
{
#if HAVE_TERMIOS_H || (defined(_WIN32) && !defined(__CYGWIN__))
	FILE *input;
	FILE *output;
	char *result = NULL;

	/* Keep the prompt visible when standard streams are redirected. */
#if defined(_WIN32) && !defined(__CYGWIN__)
	input = fopen("CONIN$", "r");
	output = fopen("CONOUT$", "w");
	if (input && output)
		result = ShpDumperPromptConsole(input, output);
	else if (_isatty(_fileno(stderr)))
		result = ShpDumperPromptConsole(stdin, stderr);
#else
	if (isatty(fileno(stdin)) && isatty(fileno(stderr)))
		return ShpDumperReadPassword(fileno(stdin), stderr);

	input = fopen("/dev/tty", "r");
	output = fopen("/dev/tty", "w");
	if (input && output)
		result = ShpDumperReadPassword(fileno(input), output);
#endif
	if (input)
		fclose(input);
	if (output)
		fclose(output);
	return result;
#else
	return NULL;
#endif
}

/* Connect to the database and identify the version of PostGIS (and any other
capabilities required) */
int
ShpDumperConnectDatabase(SHPDUMPERSTATE *state)
{
	PGresult *res;
	char *tmpvalue;

	if (state->config->password_prompt == SHPDUMPER_PROMPT_FORCE && !state->config->conn->password)
	{
		char *password = ShpDumperPromptPassword();
		if (!password)
		{
			snprintf(state->message, SHPDUMPERMSGLEN, "%s", _("Unable to prompt for password"));
			return SHPDUMPERERR;
		}
		state->conn = ShpDumperConnectWithPassword(state->config->conn, password);
	}
	else
	{
		/* Connect to the database */
		state->conn = ShpDumperConnectWithConn(state->config->conn);
		if (state->conn && PQstatus(state->conn) == CONNECTION_BAD)
		{
			if (state->config->password_prompt != SHPDUMPER_PROMPT_NEVER &&
			    !state->config->conn->password && PQconnectionNeedsPassword(state->conn))
			{
				char *password = ShpDumperPromptPassword();
				if (password)
				{
					PQfinish(state->conn);
					state->conn = ShpDumperConnectWithPassword(state->config->conn, password);
				}
			}
		}
	}

	if (!state->conn)
	{
		snprintf(state->message, SHPDUMPERMSGLEN, "%s", _("Out of memory building connection string"));
		return SHPDUMPERERR;
	}

	if (PQstatus(state->conn) == CONNECTION_BAD)
	{
		snprintf(state->message, SHPDUMPERMSGLEN, "%s", PQerrorMessage(state->conn));
		return SHPDUMPERERR;
	}

	/* Set datestyle to ISO */
	res = PQexec(state->conn, "SET DATESTYLE='ISO'");
	if (PQresultStatus(res) != PGRES_COMMAND_OK)
	{
		snprintf(state->message, SHPDUMPERMSGLEN, "%s", PQresultErrorMessage(res));
		PQclear(res);
		return SHPDUMPERERR;
	}

	PQclear(res);

	/* Retrieve PostGIS major version */
	res = PQexec(state->conn, "SELECT postgis_version()");
	if (PQresultStatus(res) != PGRES_TUPLES_OK)
	{
		snprintf(state->message, SHPDUMPERMSGLEN, "%s", PQresultErrorMessage(res));
		PQclear(res);
		return SHPDUMPERERR;
	}

	tmpvalue = PQgetvalue(res, 0, 0);
	state->pgis_major_version = atoi(tmpvalue);

	PQclear(res);

	/* Find the OID for the geometry type */
	res = PQexec(state->conn, "SELECT oid FROM pg_type WHERE typname = 'geometry'");
	if (PQresultStatus(res) != PGRES_TUPLES_OK)
	{
		snprintf(
		    state->message, SHPDUMPERMSGLEN, _("Error looking up geometry oid: %s"), PQresultErrorMessage(res));
		PQclear(res);
		return SHPDUMPERERR;
	}

	if (PQntuples(res) > 0)
	{
		tmpvalue = PQgetvalue(res, 0, 0);
		state->geom_oid = atoi(tmpvalue);
	}
	else
	{
		snprintf(state->message, SHPDUMPERMSGLEN, _("Geometry type unknown (have you enabled postgis?)"));
		PQclear(res);
		return SHPDUMPERERR;
	}

	PQclear(res);

	/* Find the OID for the geography type */
	res = PQexec(state->conn, "SELECT oid FROM pg_type WHERE typname = 'geography'");
	if (PQresultStatus(res) != PGRES_TUPLES_OK)
	{
		snprintf(state->message,
			 SHPDUMPERMSGLEN,
			 _("Error looking up geography oid: %s"),
			 PQresultErrorMessage(res));
		PQclear(res);
		return SHPDUMPERERR;
	}

	if (PQntuples(res) > 0)
	{
		/* Old databases don't have a geography type, so don't fail if we don't find it */
		tmpvalue = PQgetvalue(res, 0, 0);
		state->geog_oid = atoi(tmpvalue);
	}

	PQclear(res);

	return SHPDUMPEROK;
}

static void ShpDumperCloseTableOnError(SHPDUMPERSTATE *state);

/* Open the specified table in preparation for extracting rows */
int
ShpDumperOpenTable(SHPDUMPERSTATE *state)
{
	PGresult *res = NULL;

	char buf[256];
	int encoding = PQclientEncoding(state->conn);
	int gidfound = 0, i, j, status;
	int ret = SHPDUMPEROK;
	int fieldtuples;
	stringbuffer_t sb;
	char *quoted = NULL;

	/* Open the column map if one was specified */
	if (state->config->column_map_filename)
	{
		int colmap_ret = colmap_read(
		    state->config->column_map_filename, &state->column_map, state->message, SHPDUMPERMSGLEN);
		if (!colmap_ret)
			return SHPDUMPERERR;
	}

	/* If a user-defined query has been specified, describe its output columns
	 * without materializing it. */
	if (state->config->usrquery)
	{
		char *source = ShpDumperGetDataSource(state, NULL);
		if (!source)
		{
			snprintf(state->message, SHPDUMPERMSGLEN, _("Out of memory building user query"));
			return SHPDUMPERERR;
		}
		state->table = strdup(USERQUERY_SOURCE_ALIAS);
		if (!state->table)
		{
			free(source);
			snprintf(state->message, SHPDUMPERMSGLEN, _("Out of memory building user query"));
			return SHPDUMPERERR;
		}
		stringbuffer_init(&sb);
		stringbuffer_aprintf(&sb, "SELECT * FROM %s LIMIT 0", source);
		free(source);

		res = PQexec(state->conn, stringbuffer_getstring(&sb));
		stringbuffer_release(&sb);
		if (!res || PQresultStatus(res) != PGRES_TUPLES_OK)
		{
			snprintf(state->message,
				 SHPDUMPERMSGLEN,
				 _("Error executing user query: %s"),
				 res ? PQresultErrorMessage(res) : PQerrorMessage(state->conn));
			if (res)
				PQclear(res);
			return SHPDUMPERERR;
		}
	}
	else
	{
		/* Simply point the state to copies of the supplied schema and table */
		state->table = strdup(state->config->table);
		if (state->config->schema)
			state->schema = strdup(state->config->schema);
	}

	if (!state->config->usrquery)
	{
		const char *metadataQuery;
		const char *paramValues[2];
		int paramCount;

		/* Get the list of columns and their types for the selected table */
		if (state->schema)
		{
			metadataQuery =
			    "SELECT a.attname, a.atttypid, a.atttypmod, a.attlen FROM "
			    "pg_attribute a, pg_class c, pg_namespace n WHERE "
			    "n.nspname = $1 AND a.attrelid = c.oid AND "
			    "n.oid = c.relnamespace AND a.atttypid != 0 AND "
			    "a.attnum > 0 AND c.relname = $2";
			paramValues[0] = state->schema;
			paramValues[1] = state->table;
			paramCount = 2;
		}
		else
		{
			metadataQuery =
			    "SELECT a.attname, a.atttypid, a.atttypmod, a.attlen FROM "
			    "pg_attribute a, pg_class c WHERE a.attrelid = c.oid "
			    "AND a.attnum > 0 AND a.atttypid != 0 AND c.relname = $1 "
			    "AND pg_catalog.pg_table_is_visible(c.oid)";
			paramValues[0] = state->table;
			paramCount = 1;
		}

		LWDEBUGF(3, "query is: %s\n", metadataQuery);
		res = PQexecParams(state->conn, metadataQuery, paramCount, NULL, paramValues, NULL, NULL, 0);

		if (!res || PQresultStatus(res) != PGRES_TUPLES_OK)
		{
			snprintf(state->message,
				 SHPDUMPERMSGLEN,
				 _("Error querying for attributes: %s"),
				 res ? PQresultErrorMessage(res) : PQerrorMessage(state->conn));
			if (res)
				PQclear(res);
			return SHPDUMPERERR;
		}

		if (!PQntuples(res))
		{
			snprintf(state->message, SHPDUMPERMSGLEN, _("Table %s does not exist"), state->table);
			PQclear(res);
			return SHPDUMPERERR;
		}
	}

	/* If a shapefile name was specified, use it. Otherwise simply use the table name. */
	if (state->config->shp_file != NULL)
		state->shp_file = state->config->shp_file;
	else
		state->shp_file = state->table;

	/* Create the dbf file: */
	/* If there's a user-specified encoding hanging around, try and use that. */
	/* Otherwise, just use UTF-8 encoding, since that's usually our client encoding. */
	if (getenv("PGCLIENTENCODING"))
	{
		char *codepage = encoding2codepage(getenv("PGCLIENTENCODING"));
		if (!codepage)
			return SHPDUMPERERR;
		state->dbf = DBFCreateEx(state->shp_file, codepage);
		free(codepage);
	}
	else
	{
		state->dbf = DBFCreateEx(state->shp_file, "UTF-8");
	}

	if (!state->dbf)
	{
		snprintf(state->message, SHPDUMPERMSGLEN, _("Could not create dbf file %s"), state->shp_file);
		return SHPDUMPERERR;
	}

	/* Mimic old behaviour and skip the EOF character (1A) */
	DBFSetWriteEndOfFileChar(state->dbf, 0);

	/*
	 * Scan the result setting fields to be returned in mainscan
	 * query, filling the type_ary, and creating .dbf and .shp files.
	 */
	fieldtuples = state->config->usrquery ? PQnfields(res) : PQntuples(res);
	state->dbffieldnames = malloc(sizeof(char *) * fieldtuples);
	state->dbffieldtypes = malloc(sizeof(int) * fieldtuples);
	state->pgfieldnames = malloc(sizeof(char *) * fieldtuples);
	state->pgfieldlens = malloc(sizeof(int) * fieldtuples);
	state->pgfieldtypmods = malloc(sizeof(int) * fieldtuples);
	state->fieldcount = 0;
	int tmpint = 1;

	for (i = 0; i < fieldtuples; i++)
	{
		char *ptr;

		int pgfieldtype, pgtypmod, pgfieldlen;
		char *pgfieldname;

		int dbffieldtype, dbffieldsize, dbffielddecs;
		char *dbffieldname;
		const char *mapped;

		if (state->config->usrquery)
		{
			pgfieldname = PQfname(res, i);
			pgfieldtype = PQftype(res, i);
			pgtypmod = PQfmod(res, i);
			pgfieldlen = PQfsize(res, i);
		}
		else
		{
			pgfieldname = PQgetvalue(res, i, 0);
			pgfieldtype = atoi(PQgetvalue(res, i, 1));
			pgtypmod = atoi(PQgetvalue(res, i, 2));
			pgfieldlen = atoi(PQgetvalue(res, i, 3));
		}
		dbffieldtype = -1;
		dbffieldsize = 0;
		dbffielddecs = 0;

		/*
		 * This is a geometry/geography column
		 */
		if (pgfieldtype == state->geom_oid || pgfieldtype == state->geog_oid)
		{
			/* If no geometry/geography column has been found yet... */
			if (!state->geo_col_name)
			{
				/* If either no geo* column name was provided (in which case this is
				   the first match) or we match the provided column name, we have
				   found our geo* column */
				if (!state->config->geo_col_name || !strcmp(state->config->geo_col_name, pgfieldname))
				{
					dbffieldtype = 9;

					state->geo_col_name = strdup(pgfieldname);
				}
			}
		}

		/*
		 * Everything else (non geometries) will be
		 * a DBF attribute.
		 */

		/* Skip gid (if not asked to do otherwise */
		if (!strcmp(pgfieldname, "gid"))
		{
			gidfound = 1;

			if (!state->config->includegid)
				continue;
		}

		/* Unescape any reserved column names */
		ptr = pgfieldname;
		if (!state->config->unescapedattrs)
		{
			if (*ptr == '_')
				ptr += 2;
		}

		/*
		 * This needs special handling since both xmin and _xmin
		 * becomes __xmin when escaped
		 */

		dbffieldname = NULL;
		if (dbffieldtype != 9)
		{
			/* Apply the column map and the DBF limit of ten bytes. */
			mapped = colmap_dbf_by_pg(&state->column_map, pgfieldname);
			dbffieldname = malloc(11);
			if (!dbffieldname)
			{
				snprintf(state->message, SHPDUMPERMSGLEN, _("Out of memory naming DBF field"));
				PQclear(res);
				ShpDumperCloseTableOnError(state);
				return SHPDUMPERERR;
			}
			copy_dbf_name(
			    dbffieldname, mapped ? mapped : ptr, 10, encoding, state->config->keep_fieldname_case);

			/* Rescan suffixes until the matching index reaches fieldcount. */
			for (tmpint = 0; tmpint <= 100; tmpint++)
			{
				if (tmpint > 0)
				{
					copy_dbf_name(
					    dbffieldname, ptr, 7, encoding, state->config->keep_fieldname_case);
					sprintf(dbffieldname + strlen(dbffieldname), "_%.2d", tmpint % 100);
				}
				for (j = 0; j < state->fieldcount; j++)
					if (dbf_names_equal(dbffieldname, state->dbffieldnames[j], encoding))
						break;
				if (j == state->fieldcount)
					break;
			}
			if (tmpint > 100)
			{
				snprintf(state->message,
					 SHPDUMPERMSGLEN,
					 _("Unable to generate a unique DBF field name for %s\n"),
					 pgfieldname);
				free(dbffieldname);
				PQclear(res);
				ShpDumperCloseTableOnError(state);
				return SHPDUMPERERR;
			}
		}

		/* Issue warning if column has been renamed */
		if (dbffieldname && !dbf_names_equal(dbffieldname, pgfieldname, encoding))
		{
			snprintf(buf, sizeof(buf), _("Warning, field %s renamed to %s\n"), pgfieldname, dbffieldname);
			/* Note: we concatenate all warnings from the main loop as this is useful information */
			if (SHPDUMPERMSGLEN > (strlen(state->message) + 1))
				strncat(state->message, buf, SHPDUMPERMSGLEN - (strlen(state->message) + 1));

			ret = SHPDUMPERWARN;
		}

		/*
		 * Find appropriate type of dbf attributes
		 */

		/* int2 type */
		if (pgfieldtype == 21)
		{
			/*
			 * Longest text representation for
			 * an int2 type (16bit) is 6 bytes
			 * (-32768)
			 */
			dbffieldtype = FTInteger;
			dbffieldsize = 6;
			dbffielddecs = 0;
		}

		/* int4 type */
		else if (pgfieldtype == 23)
		{
			/*
			 * Longest text representation for
			 * an int4 type (32bit) is 11 bytes
			 * (-2147483648)
			 */
			dbffieldtype = FTInteger;
			dbffieldsize = 11;
			dbffielddecs = 0;
		}

		/* int8 type */
		else if (pgfieldtype == 20)
		{
			/*
			 * Longest text representation for
			 * an int8 type (64bit) is 20 bytes
			 * (-9223372036854775808)
			 */
			dbffieldtype = FTInteger;
			dbffieldsize = 19;
			dbffielddecs = 0;
		}

		/*
		 * double types:
		 *    700: float4
		 *    701: float8
		 */
		else if (pgfieldtype == 700 || pgfieldtype == 701)
		{
			dbffieldtype = FTDouble;
			dbffieldsize = 32;
			dbffielddecs = 10;
		}

		/*
		 * Numeric type (1700). Preserve declared precision and scale
		 * when PostgreSQL exposes a typmod and DBF can represent it.
		 */
		else if (pgfieldtype == 1700)
		{
			dbffieldtype = FTDouble;
			dbffieldsize = 32;
			dbffielddecs = 10;

			if (pgtypmod >= 0)
			{
				int precision = numeric_typmod_precision(pgtypmod);
				int scale = numeric_typmod_scale(pgtypmod);
				int integral_digits = precision - scale;
				int dbfsize;

				if (integral_digits < 1)
					integral_digits = 1;

				if (scale > 0)
					dbfsize = 1 + integral_digits + 1 + scale;
				else
					dbfsize = 1 + precision - scale;

				if (dbfsize <= MAX_DBF_FIELD_SIZE)
				{
					dbffieldsize = dbfsize;
					dbffielddecs = (scale > 0) ? scale : 0;
					if (dbffielddecs == 0)
						dbffieldtype = FTInteger;
				}
			}
		}

		/*
		 * Boolean field, we use FTLogical
		 */
		else if (pgfieldtype == 16)
		{
			dbffieldtype = FTLogical;
			dbffieldsize = 1;
			dbffielddecs = 0;
		}

		/*
		 * Date field
		 */
		else if (pgfieldtype == 1082)
		{
			dbffieldtype = FTDate;
			dbffieldsize = 8;
			dbffielddecs = 0;
		}

		/*
		 * time, timetz, timestamp, or timestamptz field.
		 */
		else if (pgfieldtype == 1083 || pgfieldtype == 1266 || pgfieldtype == 1114 || pgfieldtype == 1184)
		{
			int secondsize;

			switch (pgtypmod)
			{
			case -1:
				secondsize = 6 + 1;
				break;
			case 0:
				secondsize = 0;
				break;
			default:
				secondsize = pgtypmod + 1;
				break;
			}

			/* We assume the worst case scenario for all of these:
			 * date = '5874897-12-31' = 13
			 * date = '294276-11-20' = 12 (with --enable-interger-datetimes)
			 * time = '00:00:00' = 8
			 * zone = '+01:39:52' = 9 (see Europe/Helsinki around 1915)
			 */

			/* time */
			if (pgfieldtype == 1083)
			{
				dbffieldsize = 8 + secondsize;
			}
			/* timetz */
			else if (pgfieldtype == 1266)
			{
				dbffieldsize = 8 + secondsize + 9;
			}
			/* timestamp */
			else if (pgfieldtype == 1114)
			{
				dbffieldsize = 13 + 1 + 8 + secondsize;
			}
			/* timestamptz */
			else if (pgfieldtype == 1184)
			{
				dbffieldsize = 13 + 1 + 8 + secondsize + 9;
			}

			dbffieldtype = FTString;
			dbffielddecs = 0;
		}

		/*
		 * uuid type 36 bytes (12345678-9012-3456-7890-123456789012)
		 */
		else if (pgfieldtype == 2950)
		{
			dbffieldtype = FTString;
			dbffieldsize = 36;
			dbffielddecs = 0;
		}

		/*
		 * For variable-sized fields we know about, we use
		 * the maximum allowed size.
		 * 1042 is bpchar,  1043 is varchar
		 */
		else if ((pgfieldtype == 1042 || pgfieldtype == 1043) && pgtypmod != -1)
		{
			/*
			 * mod is maximum allowed size, including
			 * header which contains *real* size.
			 */
			dbffieldtype = FTString;
			dbffieldsize = pgtypmod - 4; /* 4 is header size */
			dbffielddecs = 0;
		}

		/* For all other valid non-geometry/geography fields... */
		else if (dbffieldtype == -1)
		{
			/*
			 * For types we don't know anything about, all
			 * we can do is query the table for the maximum field
			 * size.
			 */
			dbffieldsize = getMaxFieldSize(state, pgfieldname);
			if (dbffieldsize == -1)
			{
				free(dbffieldname);
				PQclear(res);
				return 0;
			}

			if (!dbffieldsize)
				dbffieldsize = 32;

			/* might 0 be a good size ? */

			dbffieldtype = FTString;
			dbffielddecs = 0;

			/* Check to make sure the final field size isn't too large */
			if (dbffieldsize > MAX_DBF_FIELD_SIZE)
			{
				/* Note: we concatenate all warnings from the main loop as this is useful information */
				snprintf(buf,
					 sizeof(buf),
					 _("Warning: values of field '%s' exceeding maximum dbf field width (%d) "
					   "will be truncated.\n"),
					 dbffieldname,
					 MAX_DBF_FIELD_SIZE);

				if (SHPDUMPERMSGLEN > (strlen(state->message) + 1))
					strncat(state->message, buf, SHPDUMPERMSGLEN - (strlen(state->message) + 1));

				dbffieldsize = MAX_DBF_FIELD_SIZE;

				ret = SHPDUMPERWARN;
			}
		}

		if (dbffieldtype != 9)
		{
			LWDEBUGF(3, "DBF FIELD_NAME: %s, SIZE: %d\n", dbffieldname, dbffieldsize);
			/* Add the field to the DBF file */
			if (DBFAddField(state->dbf, dbffieldname, dbffieldtype, dbffieldsize, dbffielddecs) == -1)
			{
				snprintf(state->message,
					 SHPDUMPERMSGLEN,
					 _("Error: field %s of type %d could not be created."),
					 dbffieldname,
					 dbffieldtype);
				free(dbffieldname);

				return SHPDUMPERERR;
			}

			/* Add the field information to our field arrays */
			state->dbffieldnames[state->fieldcount] = dbffieldname;
			state->dbffieldtypes[state->fieldcount] = dbffieldtype;
			state->pgfieldnames[state->fieldcount] = pgfieldname;
			state->pgfieldlens[state->fieldcount] = pgfieldlen;
			state->pgfieldtypmods[state->fieldcount] = pgtypmod;

			state->fieldcount++;
		}
		else
		{
			free(dbffieldname);
		}
	}

	if (state->geo_col_name && !state->fieldcount)
	{
		if (DBFAddField(state->dbf, "GID", FTInteger, 11, 0) == -1)
		{
			snprintf(
			    state->message, SHPDUMPERMSGLEN, _("Error: generated field GID could not be created."));
			PQclear(res);
			return SHPDUMPERERR;
		}

		state->generate_dbf_id = LW_TRUE;
		snprintf(buf,
			 sizeof(buf),
			 _("Warning: no DBF attributes found, generating a GID field for compatibility.\n"));
		if (SHPDUMPERMSGLEN > (strlen(state->message) + 1))
			strncat(state->message, buf, SHPDUMPERMSGLEN - (strlen(state->message) + 1));
		ret = SHPDUMPERWARN;
	}

	/* Now we have generated the field lists, grab some info about the table */
	status = getTableInfo(state);
	if (status == SHPDUMPERERR)
	{
		PQclear(res);
		return SHPDUMPERERR;
	}

	LWDEBUGF(3, "rows: %d\n", state->rowcount);
	LWDEBUGF(3, "shptype: %c\n", state->outtype);
	LWDEBUGF(3, "shpouttype: %d\n", state->outshptype);

	/* If we didn't find a geometry/geography column... */
	if (!state->geo_col_name)
	{
		if (state->config->geo_col_name)
		{
			/* A geo* column was specified, but not found */
			snprintf(state->message,
				 SHPDUMPERMSGLEN,
				 _("%s: no such attribute in table %s"),
				 state->config->geo_col_name,
				 state->table);

			return SHPDUMPERERR;
		}
		else
		{
			/* No geo* column specified so we can only create the DBF section -
			   but let's issue a warning... */
			snprintf(
			    buf,
			    sizeof(buf),
			    _("No geometry column found.\nThe DBF file will be created but not the shx or shp files.\n"));
			if (SHPDUMPERMSGLEN > (strlen(state->message) + 1))
				strncat(state->message, buf, SHPDUMPERMSGLEN - (strlen(state->message) + 1));

			state->shp = NULL;

			ret = SHPDUMPERWARN;
		}
	}
	else
	{
		/* Since we have found a geo* column, open the shapefile */
		state->shp = SHPCreate(state->shp_file, state->outshptype);
		if (!state->shp)
		{
			snprintf(state->message, SHPDUMPERMSGLEN, _("Could not open shapefile %s!"), state->shp_file);

			return SHPDUMPERERR;
		}
	}

	/* Now we have the complete list of fieldnames, let's generate the SQL query. First let's make sure
	   we reserve enough space for tables with lots of columns */
	j = 0;

	/*TODO: this really should be rewritten to use stringbuffer */
	for (i = 0; i < state->fieldcount; i++)
		j += strlen(state->pgfieldnames[i]) + 10; /*add extra space for the quotes to quote identify and any
							     embedded quotes that may need escaping */

	stringbuffer_init(&sb);

	stringbuffer_append(&sb, "DECLARE cur ");
	if (state->config->binary)
		stringbuffer_append(&sb, "BINARY ");

	if (state->config->usrquery)
	{
		/* A holdable cursor materializes the export rows at COMMIT, letting
		 * us count and rewind the cursor without requiring CREATE TEMP
		 * privileges or re-running the final user query. */
		stringbuffer_append(&sb, "SCROLL CURSOR WITH HOLD FOR SELECT ");
	}
	else
	{
		stringbuffer_append(&sb, "CURSOR FOR SELECT ");
	}

	for (i = 0; i < state->fieldcount; i++)
	{
		/* Comma-separated column names */
		if (i > 0)
		{
			stringbuffer_append(&sb, ",");
		}

		quoted = quote_identifier(state->pgfieldnames[i]);
		if (state->config->binary)
		{
			stringbuffer_aprintf(&sb, "%s::text", quoted);
		}
		else
		{
			stringbuffer_append(&sb, quoted);
		}
		free(quoted);
	}

	/* If we found a valid geometry/geography column then use it */
	if (state->geo_col_name)
	{
		/* If this is the (only) column, no need for the initial comma */
		if (state->fieldcount > 0)
		{
			stringbuffer_append(&sb, ",");
		}

		quoted = quote_identifier(state->geo_col_name);
#ifndef WORDS_BIGENDIAN
		if (state->pgis_major_version > 0)
		{
			stringbuffer_aprintf(&sb, "ST_asEWKB(ST_SetSRID(%s::geometry, 0), 'XDR') AS _geoX", quoted);
		}
		else
		{
			stringbuffer_aprintf(&sb, "asbinary(%s::geometry, 'XDR') AS _geoX", quoted);
		}
#else
		if (state->pgis_major_version > 0)
		{
			stringbuffer_aprintf(&sb, "ST_AsEWKB(ST_SetSRID(%s::geometry, 0), 'NDR') AS _geoX", quoted);
		}
		else
		{
			stringbuffer_aprintf(&sb, "asbinary(%s::geometry, 'NDR') AS _geoX", quoted);
		}
#endif
		free(quoted);
	}

	{
		char *source = ShpDumperGetDataSource(state, NULL);
		if (!source)
		{
			snprintf(state->message, SHPDUMPERMSGLEN, _("Out of memory building main scan query"));
			PQclear(res);
			stringbuffer_release(&sb);
			return SHPDUMPERERR;
		}
		stringbuffer_aprintf(&sb, " FROM %s", source);
		free(source);
	}

	/* Order by 'gid' (if found) */
	if (gidfound)
	{
		stringbuffer_append(&sb, " ORDER BY \"gid\"");
	}

	/* Now we've finished with the result set, we can dispose of it */
	PQclear(res);

	LWDEBUGF(3, "FINAL QUERY: %s\n", stringbuffer_getstring(&sb));

	/*
	 * Begin the transaction
	 * (a cursor can only be defined inside a transaction block)
	 */
	res = PQexec(state->conn, "BEGIN");
	if (!res || PQresultStatus(res) != PGRES_COMMAND_OK)
	{
		snprintf(state->message,
			 SHPDUMPERMSGLEN,
			 _("Error starting transaction: %s"),
			 res ? PQresultErrorMessage(res) : PQerrorMessage(state->conn));
		if (res)
			PQclear(res);
		return SHPDUMPERERR;
	}

	PQclear(res);

	/* Execute the main scan query */
	state->main_scan_query = stringbuffer_getstringcopy(&sb);
	stringbuffer_release(&sb);
	res = PQexec(state->conn, state->main_scan_query);
	if (!res || PQresultStatus(res) != PGRES_COMMAND_OK)
	{
		snprintf(state->message,
			 SHPDUMPERMSGLEN,
			 _("Error executing main scan query: %s"),
			 res ? PQresultErrorMessage(res) : PQerrorMessage(state->conn));
		if (res)
			PQclear(res);
		return SHPDUMPERERR;
	}

	PQclear(res);

	if (state->config->usrquery)
	{
		res = PQexec(state->conn, "COMMIT");
		if (!res || PQresultStatus(res) != PGRES_COMMAND_OK)
		{
			snprintf(state->message,
				 SHPDUMPERMSGLEN,
				 _("Error materializing main scan query: %s"),
				 res ? PQresultErrorMessage(res) : PQerrorMessage(state->conn));
			if (res)
				PQclear(res);
			return SHPDUMPERERR;
		}
		PQclear(res);

		res = PQexec(state->conn, "MOVE FORWARD ALL FROM cur");
		if (!res || PQresultStatus(res) != PGRES_COMMAND_OK)
		{
			snprintf(state->message,
				 SHPDUMPERMSGLEN,
				 _("Error counting main scan cursor: %s"),
				 res ? PQresultErrorMessage(res) : PQerrorMessage(state->conn));
			if (res)
				PQclear(res);
			return SHPDUMPERERR;
		}
		state->rowcount = atoi(PQcmdTuples(res));
		PQclear(res);

		res = PQexec(state->conn, "MOVE ABSOLUTE 0 FROM cur");
		if (!res || PQresultStatus(res) != PGRES_COMMAND_OK)
		{
			snprintf(state->message,
				 SHPDUMPERMSGLEN,
				 _("Error rewinding main scan cursor: %s"),
				 res ? PQresultErrorMessage(res) : PQerrorMessage(state->conn));
			if (res)
				PQclear(res);
			return SHPDUMPERERR;
		}
		PQclear(res);
	}

	/* Setup initial scan state */
	state->currow = 0;
	state->curresrow = 0;
	state->currescount = 0;
	state->fetchres = NULL;

	/* Generate the fetch query */
	state->fetch_query = core_asprintf("FETCH %d FROM cur", state->config->fetchsize);

	return ret;
}


/*
 * Finalize the DBF and SHP output files after a row-processing error.
 * Unlike ShpDumperCloseTable() this does not generate the projection
 * file, whose core_asprintf() would exit() the process on out-of-memory
 * and whose messages could overwrite the recorded error. Closing the
 * files here only releases resources (no allocation), so the recorded
 * error is left intact for the caller to report.
 */
static void
ShpDumperCloseTableOnError(SHPDUMPERSTATE *state)
{
	if (state->fetchres)
		PQclear(state->fetchres);
	state->fetchres = NULL;

	if (state->dbf)
		DBFClose(state->dbf);
	if (state->shp)
		SHPClose(state->shp);
}

/* Append the next row to the output shapefile */
int
ShpLoaderGenerateShapeRow(SHPDUMPERSTATE *state)
{
	char *hexewkb = NULL;
	unsigned char *hexewkb_binary = NULL;
	size_t hexewkb_len;
	char *val;
	SHPObject *obj = NULL;
	LWGEOM *lwgeom;

	int i, geocolnum = 0;

	/* If we try to go pass the end of the table, fail immediately */
	if (state->currow > state->rowcount)
	{
		snprintf(state->message, SHPDUMPERMSGLEN, _("Tried to read past end of table!"));
		PQclear(state->fetchres);
		return SHPDUMPERERR;
	}

	/* If we have reached the end of the current batch, fetch a new one */
	if (state->curresrow == state->currescount && state->currow < state->rowcount)
	{
		/* Clear the previous batch results */
		if (state->fetchres)
			PQclear(state->fetchres);

		state->fetchres = PQexec(state->conn, state->fetch_query);
		if (!state->fetchres || PQresultStatus(state->fetchres) != PGRES_TUPLES_OK)
		{
			snprintf(state->message,
				 SHPDUMPERMSGLEN,
				 _("Error executing fetch query: %s"),
				 state->fetchres ? PQresultErrorMessage(state->fetchres) : PQerrorMessage(state->conn));
			if (state->fetchres)
				PQclear(state->fetchres);
			state->fetchres = NULL;
			return SHPDUMPERERR;
		}

		state->curresrow = 0;
		state->currescount = PQntuples(state->fetchres);
	}

	/* Grab the id of the geo column if we have one */
	if (state->geo_col_name)
		geocolnum = PQfnumber(state->fetchres, "_geoX");

	/* Process the next record within the batch. First write out all of
	the non-geo fields */
	for (i = 0; i < state->fieldcount; i++)
	{
		/*
		 * Transform NULL numbers to '0'
		 * This is because the shapelib
		 * won't easily take care of setting
		 * nulls unless paying the acquisition
		 * of a bug in long integer values
		 */
		if (PQgetisnull(state->fetchres, state->curresrow, i))
		{
			val = nullDBFValue(state->dbffieldtypes[i]);
		}
		else
		{
			val = PQgetvalue(state->fetchres, state->curresrow, i);
			val = goodDBFValue(val, state->dbffieldtypes[i]);
		}

		/* Write it to the DBF file */
		if (!DBFWriteAttributeDirectly(state->dbf, state->currow, i, val))
		{
			snprintf(
			    state->message, SHPDUMPERMSGLEN, _("Error: record %d could not be created"), state->currow);
			PQclear(state->fetchres);
			return SHPDUMPERERR;
		}
	}

	if (state->generate_dbf_id)
	{
		if (!DBFWriteIntegerAttribute(state->dbf, state->currow, 0, state->currow + 1))
		{
			snprintf(state->message,
				 SHPDUMPERMSGLEN,
				 _("Error: generated GID for record %d could not be created"),
				 state->currow);
			PQclear(state->fetchres);
			return SHPDUMPERERR;
		}
	}

	/* Now process the geo field, if present */
	if (state->geo_col_name)
	{
		/* Handle NULL shapes */
		if (PQgetisnull(state->fetchres, state->curresrow, geocolnum))
		{
			obj = SHPCreateSimpleObject(SHPT_NULL, 0, NULL, NULL, NULL);
			if (obj == NULL)
			{
				snprintf(state->message, SHPDUMPERMSGLEN, _("Error: out of memory creating NULL shape for record %d"), state->currow);
				ShpDumperCloseTableOnError(state);
				return SHPDUMPERERR;
			}
			if (SHPWriteObject(state->shp, -1, obj) == -1)
			{
				snprintf(state->message,
					 SHPDUMPERMSGLEN,
					 _("Error writing NULL shape for record %d"),
					 state->currow);
				PQclear(state->fetchres);
				SHPDestroyObject(obj);
				return SHPDUMPERERR;
			}
			SHPDestroyObject(obj);
		}
		else
		{
			/* Get the value from the result set */
			val = PQgetvalue(state->fetchres, state->curresrow, geocolnum);

			if (!state->config->binary)
			{
				if (state->pgis_major_version > 0)
				{
					LWDEBUG(4, "PostGIS >= 1.0, non-binary cursor");

					/* Input is bytea encoded text field, so it must be unescaped and
					then converted to hexewkb string */
					hexewkb_binary = PQunescapeBytea((unsigned char *)val, &hexewkb_len);
					if (!hexewkb_binary)
					{
						snprintf(state->message, SHPDUMPERMSGLEN, _("Error: out of memory unescaping geometry for record %d"), state->currow);
						ShpDumperCloseTableOnError(state);
						return SHPDUMPERERR;
					}
					hexewkb = convert_bytes_to_hex(hexewkb_binary, hexewkb_len);
				}
				else
				{
					LWDEBUG(4, "PostGIS < 1.0, non-binary cursor");

					/* Input is already hexewkb string, so we can just
					copy directly to hexewkb */
					hexewkb_len = PQgetlength(state->fetchres, state->curresrow, geocolnum);
					hexewkb = malloc(hexewkb_len + 1);
					if (hexewkb == NULL)
					{
						snprintf(state->message, SHPDUMPERMSGLEN, _("Error: out of memory decoding geometry for record %d"), state->currow);
						ShpDumperCloseTableOnError(state);
						return SHPDUMPERERR;
					}
					strncpy(hexewkb, val, hexewkb_len + 1);
				}
			}
			else /* binary */
			{
				LWDEBUG(4, "PostGIS (any version) using binary cursor");

				/* Input is binary field - must convert to hexewkb string */
				hexewkb_len = PQgetlength(state->fetchres, state->curresrow, geocolnum);
				hexewkb = convert_bytes_to_hex((unsigned char *)val, hexewkb_len);
			}

			if (hexewkb == NULL)
			{
				snprintf(state->message, SHPDUMPERMSGLEN, _("Error: out of memory decoding geometry for record %d"), state->currow);
				ShpDumperCloseTableOnError(state);
				if (hexewkb_binary) PQfreemem(hexewkb_binary);
				return SHPDUMPERERR;
			}

			LWDEBUGF(4, "HexEWKB - length: %lu  value: %s", strlen(hexewkb), hexewkb);

			/* Deserialize the LWGEOM */
			lwgeom = lwgeom_from_hexwkb(hexewkb, LW_PARSER_CHECK_NONE);
			if (!lwgeom)
			{
				snprintf(state->message,
					 SHPDUMPERMSGLEN,
					 _("Error parsing HEXEWKB for record %d"),
					 state->currow);
				PQclear(state->fetchres);
				if (hexewkb_binary) PQfreemem(hexewkb_binary);
				free(hexewkb);
				return SHPDUMPERERR;
			}

			/* Call the relevant method depending upon the geometry type */
			LWDEBUGF(4, "geomtype: %s\n", lwtype_name(lwgeom->type));

			switch (lwgeom->type)
			{
			case POINTTYPE:
				if (lwgeom_is_empty(lwgeom))
				{
					obj = create_point_empty(state, lwgeom_as_lwpoint(lwgeom));
				}
				else
				{
					obj = create_point(state, lwgeom_as_lwpoint(lwgeom));
				}
				break;

			case MULTIPOINTTYPE:
				obj = create_multipoint(state, lwgeom_as_lwmpoint(lwgeom));
				break;

			case POLYGONTYPE:
				obj = create_polygon(state, lwgeom_as_lwpoly(lwgeom));
				break;

			case MULTIPOLYGONTYPE:
				obj = create_multipolygon(state, lwgeom_as_lwmpoly(lwgeom));
				break;

			case LINETYPE:
				obj = create_linestring(state, lwgeom_as_lwline(lwgeom));
				break;

			case MULTILINETYPE:
				obj = create_multilinestring(state, lwgeom_as_lwmline(lwgeom));
				break;

			default:
				snprintf(state->message,
					 SHPDUMPERMSGLEN,
					 _("Unknown WKB type (%d) for record %d"),
					 lwgeom->type,
					 state->currow);
				ShpDumperCloseTableOnError(state);
				free(hexewkb);
				if (hexewkb_binary) PQfreemem(hexewkb_binary);
				SHPDestroyObject(obj);
				lwgeom_free(lwgeom);
				return SHPDUMPERERR;
			}

			if (obj == NULL)
			{
				snprintf(state->message,
					 SHPDUMPERMSGLEN,
					 _("Error: out of memory creating shape for record %d"),
					 state->currow);
				ShpDumperCloseTableOnError(state);
				free(hexewkb);
				if (hexewkb_binary) PQfreemem(hexewkb_binary);
				lwgeom_free(lwgeom);
				return SHPDUMPERERR;
			}

			/* Free both the original and geometries */
			lwgeom_free(lwgeom);

			/* Write the shape out to the file */
			if (SHPWriteObject(state->shp, -1, obj) == -1)
			{
				snprintf(state->message, SHPDUMPERMSGLEN, _("Error writing shape %d"), state->currow);
				PQclear(state->fetchres);
				free(hexewkb);
				if (hexewkb_binary) PQfreemem(hexewkb_binary);
				SHPDestroyObject(obj);
				return SHPDUMPERERR;
			}

			SHPDestroyObject(obj);

			/* Free the hexewkb (and temporary bytea unescaped string if used) */
			if (hexewkb)
				free(hexewkb);
			if (hexewkb_binary)
				PQfreemem(hexewkb_binary);
		}
	}

	/* Increment ready for next time */
	state->curresrow++;
	state->currow++;

	return SHPDUMPEROK;
}

/* Return a count of the number of rows in the table being dumped */
int
ShpDumperGetRecordCount(SHPDUMPERSTATE *state)
{
	return state->rowcount;
}

/* Close the specified table and flush all files to disk */
int
ShpDumperCloseTable(SHPDUMPERSTATE *state)
{
	int ret = SHPDUMPEROK;

	/* Clear the current batch fetch resource */
	PQclear(state->fetchres);

	/* If a geo column is present, generate the projection file */
	if (state->geo_col_name)
		ret = projFileCreate(state);

	/* Close the DBF and SHP files */
	if (state->dbf)
		DBFClose(state->dbf);
	if (state->shp)
		SHPClose(state->shp);

	return ret;
}

void
ShpDumperDestroy(SHPDUMPERSTATE *state)
{
	/* Destroy a state object created with ShpDumperConnect */
	int i;

	if (state != NULL)
	{
		/* Disconnect from the database */
		if (state->conn)
			PQfinish(state->conn);

		/* Free the query strings */
		free(state->fetch_query);
		free(state->main_scan_query);

		/* Free the DBF information fields */
		if (state->dbffieldnames)
		{
			for (i = 0; i < state->fieldcount; i++)
				free(state->dbffieldnames[i]);
			free(state->dbffieldnames);
		}

		free(state->dbffieldtypes);
		free(state->pgfieldnames);
		free(state->pgfieldlens);
		free(state->pgfieldtypmods);

		/* Free any column map fieldnames if specified */
		colmap_clean(&state->column_map);

		/* Free other names */
		free(state->table);
		free(state->schema);
		free(state->geo_col_name);

		/* Free the state itself */
		free(state);
	}
}
