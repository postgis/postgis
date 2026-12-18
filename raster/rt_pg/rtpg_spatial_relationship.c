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

#include <postgres.h> /* for palloc */
#include <fmgr.h>
#include <utils/builtins.h>

#include "../../postgis_config.h"

#include "lwgeom_pg.h"
#include "rtpostgis.h"

/* determine if two rasters intersect */
Datum RASTER_intersects(PG_FUNCTION_ARGS);

/* determine if two rasters overlap */
Datum RASTER_overlaps(PG_FUNCTION_ARGS);

/* determine if two rasters touch */
Datum RASTER_touches(PG_FUNCTION_ARGS);

/* determine if the first raster contains the second raster */
Datum RASTER_contains(PG_FUNCTION_ARGS);

/* determine if the first raster contains properly the second raster */
Datum RASTER_containsProperly(PG_FUNCTION_ARGS);

/* determine if the first raster covers the second raster */
Datum RASTER_covers(PG_FUNCTION_ARGS);

/* determine if the first raster is covered by the second raster */
Datum RASTER_coveredby(PG_FUNCTION_ARGS);

/* determine if the two rasters are within the specified distance of each other */
Datum RASTER_dwithin(PG_FUNCTION_ARGS);

/* determine if the two rasters are fully within the specified distance of each other */
Datum RASTER_dfullywithin(PG_FUNCTION_ARGS);

/* determine if two rasters are aligned */
Datum RASTER_sameAlignment(PG_FUNCTION_ARGS);
Datum RASTER_notSameAlignmentReason(PG_FUNCTION_ARGS);

/* calculate the proportion of each cell in a grid covered */
/* by an input geometry */
Datum RASTER_intersectionFractions(PG_FUNCTION_ARGS);

typedef enum
{
	RT_SPATIAL_INTERSECTS = 0,
	RT_SPATIAL_OVERLAPS,
	RT_SPATIAL_TOUCHES,
	RT_SPATIAL_CONTAINS,
	RT_SPATIAL_CONTAINS_PROPERLY,
	RT_SPATIAL_COVERS,
	RT_SPATIAL_COVEREDBY,
	RT_SPATIAL_DWITHIN,
	RT_SPATIAL_DFULLYWITHIN
} rt_spatial_pred;

static void
cleanup_spatial_rasters(FunctionCallInfo fcinfo, rt_raster rast[2], rt_pgraster *pgrast[2], const int pgrastpos[2])
{
	for (uint32_t k = 0; k < 2; k++)
	{
		if (rast[k])
			rt_raster_destroy(rast[k]);
		if (pgrast[k])
			PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
	}
}

static Datum
raster_spatial_relationship(PG_FUNCTION_ARGS, rt_spatial_pred pred, const char *fn_name)
{
	const uint32_t set_count = 2;
	rt_pgraster *pgrast[2] = {NULL, NULL};
	int pgrastpos[2] = {-1, -1};
	rt_raster rast[2] = {NULL, NULL};
	uint32_t bandindex[2] = {0};
	uint32_t hasbandindex[2] = {0};
	double distance = 0;
	bool result = false;
	int nband0;
	int nband1;

	for (uint32_t i = 0, j = 0; i < set_count; i++)
	{
		uint32_t numBands;

		/* pgrast is null, return null */
		if (PG_ARGISNULL(j))
		{
			cleanup_spatial_rasters(fcinfo, rast, pgrast, pgrastpos);
			PG_RETURN_NULL();
		}
		pgrast[i] = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(j));
		pgrastpos[i] = (int)j;
		j++;

		/* raster */
		rast[i] = rt_raster_deserialize(pgrast[i], FALSE);
		if (!rast[i])
		{
			cleanup_spatial_rasters(fcinfo, rast, pgrast, pgrastpos);
			elog(ERROR, "%s: Could not deserialize the %s raster", fn_name, i < 1 ? "first" : "second");
			PG_RETURN_NULL();
		}

		/* numbands */
		numBands = rt_raster_get_num_bands(rast[i]);
		if (numBands < 1)
		{
			elog(NOTICE, "The %s raster provided has no bands", i < 1 ? "first" : "second");
			cleanup_spatial_rasters(fcinfo, rast, pgrast, pgrastpos);
			PG_RETURN_NULL();
		}

		/* band index */
		if (!PG_ARGISNULL(j))
		{
			bandindex[i] = PG_GETARG_INT32(j);
			if (bandindex[i] < 1 || bandindex[i] > numBands)
			{
				elog(NOTICE,
				     "Invalid band index (must use 1-based) for the %s raster. Returning NULL",
				     i < 1 ? "first" : "second");
				cleanup_spatial_rasters(fcinfo, rast, pgrast, pgrastpos);
				PG_RETURN_NULL();
			}
			hasbandindex[i] = 1;
		}
		else
			hasbandindex[i] = 0;
		POSTGIS_RT_DEBUGF(4, "hasbandindex[%u] = %u", i, hasbandindex[i]);
		POSTGIS_RT_DEBUGF(4, "bandindex[%u] = %u", i, bandindex[i]);
		j++;
	}

	/* Check optional distance before band balance and SRID to preserve diagnostic order. */
	if (pred == RT_SPATIAL_DWITHIN || pred == RT_SPATIAL_DFULLYWITHIN)
	{
		if (PG_ARGISNULL(4))
		{
			elog(NOTICE, "Distance cannot be NULL.  Returning NULL");
			cleanup_spatial_rasters(fcinfo, rast, pgrast, pgrastpos);
			PG_RETURN_NULL();
		}

		distance = PG_GETARG_FLOAT8(4);
		if (distance < 0)
		{
			elog(NOTICE, "Distance cannot be less than zero.  Returning NULL");
			cleanup_spatial_rasters(fcinfo, rast, pgrast, pgrastpos);
			PG_RETURN_NULL();
		}
	}

	/* hasbandindex must be balanced */
	if ((hasbandindex[0] && !hasbandindex[1]) || (!hasbandindex[0] && hasbandindex[1]))
	{
		elog(NOTICE,
		     "Missing band index.  Band indices must be provided for both rasters if any one is provided");
		cleanup_spatial_rasters(fcinfo, rast, pgrast, pgrastpos);
		PG_RETURN_NULL();
	}

	/* SRID must match */
	if (rt_raster_get_srid(rast[0]) != rt_raster_get_srid(rast[1]))
	{
		cleanup_spatial_rasters(fcinfo, rast, pgrast, pgrastpos);
		elog(ERROR, "The two rasters provided have different SRIDs");
		PG_RETURN_NULL();
	}

	nband0 = hasbandindex[0] ? (int)bandindex[0] - 1 : -1;
	nband1 = hasbandindex[1] ? (int)bandindex[1] - 1 : -1;

	switch (pred)
	{
	case RT_SPATIAL_INTERSECTS:
		result = rt_raster_intersects(rast[0], nband0, rast[1], nband1);
		break;
	case RT_SPATIAL_OVERLAPS:
		result = rt_raster_overlaps(rast[0], nband0, rast[1], nband1);
		break;
	case RT_SPATIAL_TOUCHES:
		result = rt_raster_touches(rast[0], nband0, rast[1], nband1);
		break;
	case RT_SPATIAL_CONTAINS:
		result = rt_raster_contains(rast[0], nband0, rast[1], nband1);
		break;
	case RT_SPATIAL_CONTAINS_PROPERLY:
		result = rt_raster_contains_properly(rast[0], nband0, rast[1], nband1);
		break;
	case RT_SPATIAL_COVERS:
		result = rt_raster_covers(rast[0], nband0, rast[1], nband1);
		break;
	case RT_SPATIAL_COVEREDBY:
		result = rt_raster_coveredby(rast[0], nband0, rast[1], nband1);
		break;
	case RT_SPATIAL_DWITHIN:
		result = rt_raster_within_distance(rast[0], nband0, rast[1], nband1, distance);
		break;
	case RT_SPATIAL_DFULLYWITHIN:
		result = rt_raster_fully_within_distance(rast[0], nband0, rast[1], nband1, distance);
		break;
	}

	cleanup_spatial_rasters(fcinfo, rast, pgrast, pgrastpos);
	PG_RETURN_BOOL(result);
}

/**
 * See if two rasters intersect
 */
PG_FUNCTION_INFO_V1(RASTER_intersects);
Datum
RASTER_intersects(PG_FUNCTION_ARGS)
{ return raster_spatial_relationship(fcinfo, RT_SPATIAL_INTERSECTS, "RASTER_intersects"); }

/**
 * See if two rasters overlap
 */
PG_FUNCTION_INFO_V1(RASTER_overlaps);
Datum
RASTER_overlaps(PG_FUNCTION_ARGS)
{ return raster_spatial_relationship(fcinfo, RT_SPATIAL_OVERLAPS, "RASTER_overlaps"); }

/**
 * See if two rasters touch
 */
PG_FUNCTION_INFO_V1(RASTER_touches);
Datum
RASTER_touches(PG_FUNCTION_ARGS)
{ return raster_spatial_relationship(fcinfo, RT_SPATIAL_TOUCHES, "RASTER_touches"); }

/**
 * See if the first raster contains the second raster
 */
PG_FUNCTION_INFO_V1(RASTER_contains);
Datum
RASTER_contains(PG_FUNCTION_ARGS)
{ return raster_spatial_relationship(fcinfo, RT_SPATIAL_CONTAINS, "RASTER_contains"); }

/**
 * See if the first raster contains properly the second raster
 */
PG_FUNCTION_INFO_V1(RASTER_containsProperly);
Datum
RASTER_containsProperly(PG_FUNCTION_ARGS)
{ return raster_spatial_relationship(fcinfo, RT_SPATIAL_CONTAINS_PROPERLY, "RASTER_containsProperly"); }

/**
 * See if the first raster covers the second raster
 */
PG_FUNCTION_INFO_V1(RASTER_covers);
Datum
RASTER_covers(PG_FUNCTION_ARGS)
{ return raster_spatial_relationship(fcinfo, RT_SPATIAL_COVERS, "RASTER_covers"); }

/**
 * See if the first raster is covered by the second raster
 */
PG_FUNCTION_INFO_V1(RASTER_coveredby);
Datum
RASTER_coveredby(PG_FUNCTION_ARGS)
{ return raster_spatial_relationship(fcinfo, RT_SPATIAL_COVEREDBY, "RASTER_coveredby"); }

/**
 * See if the two rasters are within the specified distance of each other
 */
PG_FUNCTION_INFO_V1(RASTER_dwithin);
Datum
RASTER_dwithin(PG_FUNCTION_ARGS)
{ return raster_spatial_relationship(fcinfo, RT_SPATIAL_DWITHIN, "RASTER_dwithin"); }

/**
 * See if the two rasters are fully within the specified distance of each other
 */
PG_FUNCTION_INFO_V1(RASTER_dfullywithin);
Datum
RASTER_dfullywithin(PG_FUNCTION_ARGS)
{ return raster_spatial_relationship(fcinfo, RT_SPATIAL_DFULLYWITHIN, "RASTER_dfullywithin"); }

/**
 * See if two rasters are aligned
 */
PG_FUNCTION_INFO_V1(RASTER_sameAlignment);
Datum RASTER_sameAlignment(PG_FUNCTION_ARGS)
{
	const uint32_t set_count = 2;
	rt_pgraster *pgrast[2];
	int pgrastpos[2] = {-1, -1};
	rt_raster rast[2] = {NULL};

	uint32_t i;
	uint32_t j;
	uint32_t k;
	bool aligned = false;
	char *reason = NULL;

	for (i = 0, j = 0; i < set_count; i++) {
		/* pgrast is null, return null */
		if (PG_ARGISNULL(j)) {
			for (k = 0; k < i; k++) {
				rt_raster_destroy(rast[k]);
				PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
			}
			PG_RETURN_NULL();
		}
		pgrast[i] = (rt_pgraster *) PG_DETOAST_DATUM_SLICE(PG_GETARG_DATUM(j), 0, sizeof(struct rt_raster_serialized_t));
		pgrastpos[i] = j;
		j++;

		/* raster */
		rast[i] = rt_raster_deserialize(pgrast[i], TRUE);
		if (!rast[i]) {
			for (k = 0; k <= i; k++) {
				if (k < i)
					rt_raster_destroy(rast[k]);
				PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
			}
			elog(ERROR, "RASTER_sameAlignment: Could not deserialize the %s raster", i < 1 ? "first" : "second");
			PG_RETURN_NULL();
		}
	}

	aligned = rt_raster_same_alignment(rast[0], rast[1], &reason);
	for (k = 0; k < set_count; k++) {
		rt_raster_destroy(rast[k]);
		PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
	}

	/* only output reason if not aligned */
	if (reason != NULL && !aligned)
		elog(NOTICE, "%s", reason);

	PG_RETURN_BOOL(aligned);
}

/**
 * Return a reason why two rasters are not aligned
 */
PG_FUNCTION_INFO_V1(RASTER_notSameAlignmentReason);
Datum RASTER_notSameAlignmentReason(PG_FUNCTION_ARGS)
{
	const uint32_t set_count = 2;
	rt_pgraster *pgrast[2];
	int pgrastpos[2] = {-1, -1};
	rt_raster rast[2] = {NULL};

	uint32_t i;
	uint32_t j;
	uint32_t k;
	char *reason = NULL;
	text *result = NULL;

	for (i = 0, j = 0; i < set_count; i++) {
		/* pgrast is null, return null */
		if (PG_ARGISNULL(j)) {
			for (k = 0; k < i; k++) {
				rt_raster_destroy(rast[k]);
				PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
			}
			PG_RETURN_NULL();
		}
		pgrast[i] = (rt_pgraster *) PG_DETOAST_DATUM_SLICE(PG_GETARG_DATUM(j), 0, sizeof(struct rt_raster_serialized_t));
		pgrastpos[i] = j;
		j++;

		/* raster */
		rast[i] = rt_raster_deserialize(pgrast[i], TRUE);
		if (!rast[i]) {
			for (k = 0; k <= i; k++) {
				if (k < i)
					rt_raster_destroy(rast[k]);
				PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
			}
			elog(ERROR, "RASTER_notSameAlignmentReason: Could not deserialize the %s raster", i < 1 ? "first" : "second");
			PG_RETURN_NULL();
		}
	}

	rt_raster_same_alignment(rast[0], rast[1], &reason);
	for (k = 0; k < set_count; k++) {
		rt_raster_destroy(rast[k]);
		PG_FREE_IF_COPY(pgrast[k], pgrastpos[k]);
	}

	result = cstring_to_text(reason);
	PG_RETURN_TEXT_P(result);
}


/* calculate the proportion of each cell in a grid covered */
/* by an input geometry */
PG_FUNCTION_INFO_V1(RASTER_intersectionFractions);
Datum RASTER_intersectionFractions(PG_FUNCTION_ARGS)
{
#if POSTGIS_GEOS_VERSION < 31400
	elog(ERROR, "The GEOS version this PostGIS binary "
	            "was compiled against (%d) does not include the "
	            "'GEOSGridIntersectionFractions' function (3.14.0+ required)",
	            POSTGIS_GEOS_VERSION);
	            PG_RETURN_NULL();
#else
	rt_pgraster *pgrast_in = (rt_pgraster *) PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	GSERIALIZED *gser = (GSERIALIZED *) PG_DETOAST_DATUM(PG_GETARG_DATUM(1));
	LWGEOM *lwg = lwgeom_from_gserialized(gser);
	rt_raster rast_out = NULL;
	rt_pgraster *pgrast_out = NULL;
	rt_raster rast_in = rt_raster_deserialize(pgrast_in, FALSE);

	int gtype = lwgeom_get_type(lwg);
	if (gtype != POLYGONTYPE && gtype != MULTIPOLYGONTYPE &&
		gtype != LINETYPE && gtype != MULTILINETYPE)
	{
		elog(ERROR, "ST_IntersectionFractions: Unsupported geometry type '%s'", lwtype_name(gtype));
	}

	rast_out = rt_raster_intersection_fractions(rast_in, lwg);
	if (!rast_out)
		elog(ERROR, "ST_IntersectionFractions: calculation returned NULL");

	pgrast_out = rt_raster_serialize(rast_out);
	rt_raster_destroy(rast_out);
	if (!pgrast_out)
		PG_RETURN_NULL();

	SET_VARSIZE(pgrast_out, pgrast_out->size);
	PG_RETURN_POINTER(pgrast_out);

#endif /* POSTGIS_GEOS_VERSION < 31400 */
}
