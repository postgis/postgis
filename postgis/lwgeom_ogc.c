/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * PostGIS is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * PostGIS is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with PostGIS.  If not, see <http://www.gnu.org/licenses/>.
 *
 **********************************************************************
 *
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 * Copyright 2001-2005 Refractions Research Inc.
 *
 **********************************************************************/

#include "postgres.h"

#include <math.h>
#include <float.h>
#include <string.h>
#include <stdio.h>

#include "access/gist.h"
#include "access/itup.h"

#include "fmgr.h"
#include "funcapi.h"
#include "utils/array.h"
#include "utils/builtins.h"
#include "utils/elog.h"

#include "../postgis_config.h"

#include "liblwgeom.h"
#include "liblwgeom_internal.h"
#include "lwgeom_pg.h"

/* ---- SRID(geometry) */
Datum LWGEOM_get_srid(PG_FUNCTION_ARGS);
/* ---- SetSRID(geometry, integer) */
Datum LWGEOM_set_srid(PG_FUNCTION_ARGS);
/* ---- GeometryType(geometry) */
Datum LWGEOM_getTYPE(PG_FUNCTION_ARGS);
Datum geometry_geometrytype(PG_FUNCTION_ARGS);
/* ---- NumPoints(geometry) */
Datum LWGEOM_numpoints_linestring(PG_FUNCTION_ARGS);
/* ---- NumGeometries(geometry) */
Datum LWGEOM_numgeometries_collection(PG_FUNCTION_ARGS);
/* ---- NumPatches(geometry) */
Datum LWGEOM_numpatches(PG_FUNCTION_ARGS);
/* ---- GeometryN(geometry, integer) */
Datum LWGEOM_geometryn_collection(PG_FUNCTION_ARGS);
Datum ST_GeometryN_array(PG_FUNCTION_ARGS);
/* ---- PatchN(geometry, integer) */
Datum LWGEOM_patchn(PG_FUNCTION_ARGS);
/* ---- Dimension(geometry) */
Datum LWGEOM_dimension(PG_FUNCTION_ARGS);
/* ---- ExteriorRing(geometry) */
Datum LWGEOM_exteriorring_polygon(PG_FUNCTION_ARGS);
/* ---- InteriorRingN(geometry, integer) */
Datum LWGEOM_interiorringn_polygon(PG_FUNCTION_ARGS);
Datum ST_InteriorRingN_array(PG_FUNCTION_ARGS);
/* ---- NumInteriorRings(geometry) */
Datum LWGEOM_numinteriorrings_polygon(PG_FUNCTION_ARGS);
/* ---- PointN(geometry, integer) */
Datum LWGEOM_pointn_linestring(PG_FUNCTION_ARGS);
Datum ST_PointN_set(PG_FUNCTION_ARGS);
/* ---- X(geometry) */
Datum LWGEOM_x_point(PG_FUNCTION_ARGS);
/* ---- Y(geometry) */
Datum LWGEOM_y_point(PG_FUNCTION_ARGS);
/* ---- Z(geometry) */
Datum LWGEOM_z_point(PG_FUNCTION_ARGS);
/* ---- M(geometry) */
Datum LWGEOM_m_point(PG_FUNCTION_ARGS);
/* ---- StartM(geometry) */
Datum LWGEOM_startm_curve(PG_FUNCTION_ARGS);
/* ---- EndM(geometry) */
Datum LWGEOM_endm_curve(PG_FUNCTION_ARGS);
/* ---- SetStartM(geometry, double precision) */
Datum LWGEOM_setstartm_curve(PG_FUNCTION_ARGS);
/* ---- SetEndM(geometry, double precision) */
Datum LWGEOM_setendm_curve(PG_FUNCTION_ARGS);
/* ---- StartPoint(geometry) */
Datum LWGEOM_startpoint_linestring(PG_FUNCTION_ARGS);
/* ---- EndPoint(geometry) */
Datum LWGEOM_endpoint_linestring(PG_FUNCTION_ARGS);
/* ---- AsText(geometry) */
Datum LWGEOM_asText(PG_FUNCTION_ARGS);
/* ---- AsBinary(geometry, [XDR|NDR]) */
Datum LWGEOM_asBinary(PG_FUNCTION_ARGS);
/* ---- GeometryFromText(text, integer) */
Datum LWGEOM_from_text(PG_FUNCTION_ARGS);
/* ---- GeomFromWKB(bytea, integer) */
Datum LWGEOM_from_WKB(PG_FUNCTION_ARGS);
/* ---- IsClosed(geometry) */
Datum LWGEOM_isclosed(PG_FUNCTION_ARGS);

/*------------------------------------------------------------------*/

static int
lwnurbscurve_endpoint_is_clamped(const LWNURBSCURVE *curve, int at_start)
{
	uint32_t i;
	double knot;

	if (!curve || !curve->points || curve->points->npoints == 0)
		return LW_TRUE;

	if (!curve->knots || curve->nknots == 0)
		return LW_TRUE;

	if (curve->nknots < curve->degree + 1)
		return LW_FALSE;

	if (at_start)
	{
		knot = curve->knots[0];
		for (i = 1; i <= curve->degree; i++)
			if (curve->knots[i] != knot)
				return LW_FALSE;
	}
	else
	{
		knot = curve->knots[curve->nknots - 1];
		for (i = 1; i <= curve->degree; i++)
			if (curve->knots[curve->nknots - 1 - i] != knot)
				return LW_FALSE;
	}

	return LW_TRUE;
}

/* getSRID(lwgeom) :: int4 */
PG_FUNCTION_INFO_V1(LWGEOM_get_srid);
Datum
LWGEOM_get_srid(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_HEADER(0);
	int32_t srid = gserialized_get_srid(geom);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_INT32(srid);
}

/* setSRID(lwgeom, int4) :: lwgeom */
PG_FUNCTION_INFO_V1(LWGEOM_set_srid);
Datum
LWGEOM_set_srid(PG_FUNCTION_ARGS)
{
	GSERIALIZED *g = (GSERIALIZED *)PG_DETOAST_DATUM_COPY(PG_GETARG_DATUM(0));
	int32_t srid = PG_GETARG_INT32(1);
	gserialized_set_srid(g, srid);
	PG_RETURN_POINTER(g);
}

/* returns a string representation of this geometry's type */
PG_FUNCTION_INFO_V1(LWGEOM_getTYPE);
/**
 * Return the geometry type name for a serialized geometry.
 *
 * Examines the GSERIALIZED header of the input geometry and returns a text value
 * containing the canonical geometry type name (e.g. "POINT", "LINESTRING",
 * "POLYGON", "GEOMETRYCOLLECTION", "TIN", "NURBSCURVE", etc.). If the geometry
 * has an M dimension but no Z dimension, an "M" suffix is appended (for
 * example "POINTM"). If the type is not recognized, "UNKNOWN" is returned.
 *
 * The function expects a serialized geometry argument and returns a PostgreSQL
 * text datum with the type name.
 */
Datum
LWGEOM_getTYPE(PG_FUNCTION_ARGS)
{
	GSERIALIZED *gser;
	text *text_ob;
	char *result;
	uint8_t type;
	static int maxtyplen = 20;

	gser = PG_GETARG_GSERIALIZED_HEADER(0);
	text_ob = palloc0(VARHDRSZ + maxtyplen);
	result = VARDATA(text_ob);

	type = gserialized_get_type(gser);

	if (type == POINTTYPE)
		strcpy(result, "POINT");
	else if (type == MULTIPOINTTYPE)
		strcpy(result, "MULTIPOINT");
	else if (type == LINETYPE)
		strcpy(result, "LINESTRING");
	else if (type == CIRCSTRINGTYPE)
		strcpy(result, "CIRCULARSTRING");
	else if (type == COMPOUNDTYPE)
		strcpy(result, "COMPOUNDCURVE");
	else if (type == MULTILINETYPE)
		strcpy(result, "MULTILINESTRING");
	else if (type == MULTICURVETYPE)
		strcpy(result, "MULTICURVE");
	else if (type == POLYGONTYPE)
		strcpy(result, "POLYGON");
	else if (type == TRIANGLETYPE)
		strcpy(result, "TRIANGLE");
	else if (type == CURVEPOLYTYPE)
		strcpy(result, "CURVEPOLYGON");
	else if (type == MULTIPOLYGONTYPE)
		strcpy(result, "MULTIPOLYGON");
	else if (type == MULTISURFACETYPE)
		strcpy(result, "MULTISURFACE");
	else if (type == COLLECTIONTYPE)
		strcpy(result, "GEOMETRYCOLLECTION");
	else if (type == POLYHEDRALSURFACETYPE)
		strcpy(result, "POLYHEDRALSURFACE");
	else if (type == TINTYPE)
		strcpy(result, "TIN");
	else if (type == NURBSCURVETYPE)
		strcpy(result, "NURBSCURVE");
	else
		strcpy(result, "UNKNOWN");

	if (gserialized_has_m(gser) && !gserialized_has_z(gser))
		strcat(result, "M");

	SET_VARSIZE(text_ob, strlen(result) + VARHDRSZ); /* size of string */

	PG_FREE_IF_COPY(gser, 0);

	PG_RETURN_TEXT_P(text_ob);
}

/* Matches lwutil.c::lwgeomTypeName */
static char *stTypeName[] = {"Unknown",
			     "ST_Point",
			     "ST_LineString",
			     "ST_Polygon",
			     "ST_MultiPoint",
			     "ST_MultiLineString",
			     "ST_MultiPolygon",
			     "ST_GeometryCollection",
			     "ST_CircularString",
			     "ST_CompoundCurve",
			     "ST_CurvePolygon",
			     "ST_MultiCurve",
			     "ST_MultiSurface",
			     "ST_PolyhedralSurface",
			     "ST_Triangle",
			     "ST_Tin",
			     "ST_NurbsCurve"};

/* returns a string representation of this geometry's type */
PG_FUNCTION_INFO_V1(geometry_geometrytype);
Datum
geometry_geometrytype(PG_FUNCTION_ARGS)
{
	GSERIALIZED *gser;
	text *type_text;

	/* Read just the header from the toasted tuple */
	gser = PG_GETARG_GSERIALIZED_HEADER(0);

	/* Build a text type to store things in */
	type_text = cstring_to_text(stTypeName[gserialized_get_type(gser)]);

	PG_FREE_IF_COPY(gser, 0);
	PG_RETURN_TEXT_P(type_text);
}

/**
 * numpoints(LINESTRING) -- return the number of points in the
 * linestring, or NULL if it is not a linestring
 */
PG_FUNCTION_INFO_V1(LWGEOM_numpoints_linestring);
Datum
LWGEOM_numpoints_linestring(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	int count = -1;
	int type = lwgeom->type;

	if (type == LINETYPE || type == CIRCSTRINGTYPE || type == COMPOUNDTYPE)
		count = lwgeom_count_vertices(lwgeom);

	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);

	/* OGC says this functions is only valid on LINESTRING */
	if (count < 0)
		PG_RETURN_NULL();

	PG_RETURN_INT32(count);
}

/*
 * Count geometries with patches option
 * patches_as_geometries = true: count patches as separate geometries (for ST_NumPatches)
 * patches_as_geometries = false: treat TIN/PolyhedralSurface as unitary geometries (for ST_NumGeometries)
 */
static int32
lwgeom_count_geometries(LWGEOM *lwgeom, bool patches_as_geometries)
{
	int32 ret = 0;

	if (lwgeom_is_empty(lwgeom))
	{
		ret = 0;
	}
	else if (lwgeom_is_unitary(lwgeom))
	{
		/* If it's a TIN or PolyhedralSurface and we want to count patches */
		if (lwgeom_has_patches(lwgeom) && patches_as_geometries)
		{
			LWCOLLECTION *col = lwgeom_as_lwcollection(lwgeom);
			ret = col ? col->ngeoms : 1;
		}
		else
		{
			ret = 1;
		}
	}
	else
	{
		LWCOLLECTION *col = lwgeom_as_lwcollection(lwgeom);
		ret = col->ngeoms;
	}

	return ret;
}

PG_FUNCTION_INFO_V1(LWGEOM_numgeometries_collection);
Datum
LWGEOM_numgeometries_collection(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *lwgeom;
	int32 ret = 0;

	lwgeom = lwgeom_from_gserialized(geom);

	/* TIN and PolyhedralSurface count as 1 geometry, not their patch count */
	ret = lwgeom_count_geometries(lwgeom, false);

	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_INT32(ret);
}

PG_FUNCTION_INFO_V1(LWGEOM_numpatches);
Datum
LWGEOM_numpatches(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *lwgeom;
	int32 ret = 0;

	lwgeom = lwgeom_from_gserialized(geom);

	if (!lwgeom_has_patches(lwgeom))
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 0);
		PG_RETURN_NULL();
	}

	ret = lwgeom_count_geometries(lwgeom, true);

	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_INT32(ret);
}

/*
 * Extract geometry at given index with patches option
 */
static LWGEOM *
lwgeom_extract_geometry_n(LWGEOM *lwgeom, int32 idx, bool patches_as_geometries)
{
	LWCOLLECTION *coll = NULL;
	LWGEOM *subgeom = NULL;

	/* Empty returns NULL */
	if (lwgeom_is_empty(lwgeom))
		return NULL;

	/* Unitary geometries */
	if (lwgeom_is_unitary(lwgeom))
	{
		/* If it's a TIN or PolyhedralSurface and we want to access patches */
		if (lwgeom_has_patches(lwgeom) && patches_as_geometries)
		{
			coll = lwgeom_as_lwcollection(lwgeom);
			if (!coll)
			{
				/* Single patch case */
				if (idx == 1)
					return lwgeom;
				else
					return NULL;
			}
		}
		else
		{
			/* Standard unitary geometry handling */
			if (idx == 1)
				return lwgeom;
			else
				return NULL;
		}
	}
	else
	{
		coll = lwgeom_as_lwcollection(lwgeom);
	}

	if (!coll)
		return NULL;

	/* Handle out-of-range index value before converting to zero-based. */
	if (idx < 1 || (uint32_t)idx > coll->ngeoms)
		return NULL;
	idx -= 1;

	subgeom = coll->geoms[idx];
	return subgeom;
}

static GSERIALIZED *
pgis_serialize_accessor_part(LWGEOM *part, int32_t srid, bool add_bbox, bool multiple)
{
	/* Serialization may attach a bbox. Keep it out of the cached geometry
	 * because each returned row has a shorter memory lifetime. */
	LWGEOM *target = multiple ? lwgeom_clone(part) : part;
	GSERIALIZED *result;

	target->srid = srid;
	if (add_bbox)
		lwgeom_add_bbox(target);

	result = geometry_serialize(target);
	if (multiple)
		lwgeom_free(target);
	return result;
}

static GSERIALIZED *
lwgeom_geometryn_result(LWGEOM *lwgeom, int32_t idx, bool multiple)
{
	LWGEOM *subgeom = lwgeom_extract_geometry_n(lwgeom, idx, false);

	if (!subgeom)
		return NULL;

	return pgis_serialize_accessor_part(subgeom, lwgeom->srid, subgeom != lwgeom && lwgeom->bbox, multiple);
}

/** 1-based offset */
PG_FUNCTION_INFO_V1(LWGEOM_geometryn_collection);
Datum
LWGEOM_geometryn_collection(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	GSERIALIZED *result;
	int32 idx = PG_GETARG_INT32(1);

	result = lwgeom_geometryn_result(lwgeom, idx, false);
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);
	if (!result)
		PG_RETURN_NULL();
	PG_RETURN_POINTER(result);
}

typedef struct {
	LWGEOM *geom;
	ArrayIterator indices;
	int64_t next_index;
	int32_t last_index;
} AccessorSetState;

typedef GSERIALIZED *(*AccessorFunction)(LWGEOM *, int32_t, bool);

static Datum
pgis_accessor_set(FunctionCallInfo fcinfo, AccessorFunction accessor)
{
	FuncCallContext *funcctx;
	AccessorSetState *state;
	GSERIALIZED *result;
	int32_t index;

	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext oldcontext;
		bool has_rows;

		funcctx = SRF_FIRSTCALL_INIT();
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);
		state = palloc0(sizeof(*state));

		if (PG_NARGS() == 2)
		{
			ArrayType *array = PG_GETARG_ARRAYTYPE_P_COPY(1);

			if (ARR_NDIM(array) > 1)
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("geometry accessor indexes must be a one-dimensional array")));

			has_rows = ARR_NDIM(array) > 0;
			state->indices = array_create_iterator(array, 0, NULL);
		}
		else
		{
			state->next_index = PG_GETARG_INT32(1);
			state->last_index = PG_GETARG_INT32(2);
			has_rows = state->next_index <= state->last_index;
		}
		if (has_rows)
			state->geom = lwgeom_from_gserialized(PG_GETARG_GSERIALIZED_P_COPY(0));

		funcctx->user_fctx = state;
		MemoryContextSwitchTo(oldcontext);
	}

	funcctx = SRF_PERCALL_SETUP();
	state = funcctx->user_fctx;
	if (!state->geom)
		SRF_RETURN_DONE(funcctx);

	if (state->indices)
	{
		Datum value;
		bool isnull;

		if (!array_iterate(state->indices, &value, &isnull))
			SRF_RETURN_DONE(funcctx);
		if (isnull)
			SRF_RETURN_NEXT_NULL(funcctx);
		index = DatumGetInt32(value);
	}
	else
	{
		if (state->next_index > state->last_index)
			SRF_RETURN_DONE(funcctx);
		index = (int32_t)state->next_index++;
	}

	result = accessor(state->geom, index, true);
	if (!result)
		SRF_RETURN_NEXT_NULL(funcctx);
	fcinfo->isnull = false;
	SRF_RETURN_NEXT(funcctx, PointerGetDatum(result));
}

PG_FUNCTION_INFO_V1(ST_GeometryN_array);
Datum
ST_GeometryN_array(PG_FUNCTION_ARGS)
{ return pgis_accessor_set(fcinfo, lwgeom_geometryn_result); }

/** 1-based offset */
PG_FUNCTION_INFO_V1(LWGEOM_patchn);
Datum
LWGEOM_patchn(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	GSERIALIZED *result = NULL;
	int32 idx = PG_GETARG_INT32(1);
	LWGEOM *subgeom = NULL;

	if (!lwgeom_has_patches(lwgeom))
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 0);
		PG_RETURN_NULL();
	}

	/* Access patches individually */
	subgeom = lwgeom_extract_geometry_n(lwgeom, idx, true);

	if (!subgeom)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 0);
		PG_RETURN_NULL();
	}

	/* If returning the original geometry */
	if (subgeom == lwgeom)
		PG_RETURN_POINTER(geom);

	result = pgis_serialize_accessor_part(subgeom, lwgeom->srid, lwgeom->bbox, false);
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_POINTER(result);
}

/** @brief
 * 		returns 0 for points, 1 for lines, 2 for polygons, 3 for volume.
 * 		returns max dimension for a collection.
 */
PG_FUNCTION_INFO_V1(LWGEOM_dimension);
Datum
LWGEOM_dimension(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	int dimension = -1;

	dimension = lwgeom_dimension(lwgeom);
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);

	if (dimension < 0)
	{
		elog(NOTICE, "Could not compute geometry dimensions");
		PG_RETURN_NULL();
	}

	PG_RETURN_INT32(dimension);
}

/**
 * Return the outer ring of a Polygon, Triangle or CurvePolygon.
 * The current SQL binding also returns the shells of a MultiPolygon.
 */
static Datum
exteriorring_polygon(FunctionCallInfo fcinfo, bool allow_multi)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	GSERIALIZED *result;
	POINTARRAY *extring;
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	LWLINE *line;
	GBOX *bbox = NULL;

	if (allow_multi && lwgeom->type == MULTIPOLYGONTYPE)
	{
		LWGEOM *shells = lwmline_as_lwgeom(lwmpoly_exterior_rings(lwgeom_as_lwmpoly(lwgeom)));
		result = geometry_serialize(shells);
		lwgeom_free(shells);
	}
	else if (!lwgeom_has_rings(lwgeom))
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 0);
		PG_RETURN_NULL();
	}
	else if (lwgeom_is_empty(lwgeom))
	{
		line = lwline_construct_empty(lwgeom->srid, lwgeom_has_z(lwgeom), lwgeom_has_m(lwgeom));
		result = geometry_serialize(lwline_as_lwgeom(line));
	}
	else if (lwgeom->type == POLYGONTYPE)
	{
		LWPOLY *poly = lwgeom_as_lwpoly(lwgeom);

		/* Ok, now we have a polygon. Here is its exterior ring. */
		extring = poly->rings[0];

		/*
		 * This is a LWLINE constructed by exterior ring POINTARRAY
		 * If the input geom has a bbox, use it for
		 * the output geom, as exterior ring makes it up !
		 */
		if (poly->bbox)
			bbox = gbox_copy(poly->bbox);

		line = lwline_construct(poly->srid, bbox, extring);
		result = geometry_serialize((LWGEOM *)line);

		lwgeom_release((LWGEOM *)line);
	}
	else if (lwgeom->type == TRIANGLETYPE)
	{
		LWTRIANGLE *triangle = lwgeom_as_lwtriangle(lwgeom);

		/*
		 * This is a LWLINE constructed by exterior ring POINTARRAY
		 * If the input geom has a bbox, use it for
		 * the output geom, as exterior ring makes it up !
		 */
		if (triangle->bbox)
			bbox = gbox_copy(triangle->bbox);
		line = lwline_construct(triangle->srid, bbox, triangle->points);

		result = geometry_serialize((LWGEOM *)line);

		lwgeom_release((LWGEOM *)line);
	}
	else
	{
		LWCURVEPOLY *curvepoly = lwgeom_as_lwcurvepoly(lwgeom);
		result = geometry_serialize(curvepoly->rings[0]);
	}

	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_POINTER(result);
}

/* Keep the old binding available until the SQL extension is upgraded. */
PG_FUNCTION_INFO_V1(LWGEOM_exteriorring_polygon);
Datum
LWGEOM_exteriorring_polygon(PG_FUNCTION_ARGS)
{ return exteriorring_polygon(fcinfo, false); }

PG_FUNCTION_INFO_V1(LWGEOM_exteriorring_multi);
Datum
LWGEOM_exteriorring_multi(PG_FUNCTION_ARGS)
{ return exteriorring_polygon(fcinfo, true); }

/**
 * NumInteriorRings(GEOMETRY) defined for Polygon and
 * and CurvePolygon.
 *
 * @return the number of its interior rings (holes). NULL if not a polygon.
 */
PG_FUNCTION_INFO_V1(LWGEOM_numinteriorrings_polygon);
Datum
LWGEOM_numinteriorrings_polygon(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	int type = lwgeom->type;
	int result = -1;

	if (!lwgeom_has_rings(lwgeom))
		PG_RETURN_NULL();

	if (lwgeom_is_empty(lwgeom) || type == TRIANGLETYPE)
		PG_RETURN_INT32(0);

	/*
	 * POLYGON and TRIANGLE have same underlying structure
	 * with an array of nrings rings of POINTARRAY holding the
	 * rings
	 */
	if (type == POLYGONTYPE)
	{
		const LWPOLY *poly = lwgeom_as_lwpoly(lwgeom);
		result = poly->nrings - 1;
	}
	/*
	 * CURVEPOLYGON on the other hand is structured
	 * like a collection with each ring represented by
	 * a geometry in a list ngeoms long.
	 */
	else if (type == CURVEPOLYTYPE)
	{
		const LWCURVEPOLY *curv = lwgeom_as_lwcurvepoly(lwgeom);
		result = curv->nrings - 1;
	}
	/*
	 * If a new type is added to the zoo, we should error
	 * out.
	 */
	else
	{
		elog(ERROR, "%s unsupported ring type %d", __func__, type);
	}

	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);
	if (result < 0)
		PG_RETURN_NULL();
	else
		PG_RETURN_INT32(result);
}

static GSERIALIZED *
lwgeom_interiorringn_result(LWGEOM *lwgeom, int32_t wanted_index, bool multiple)
{
	int type = lwgeom->type;

	if (wanted_index < 1)
		return NULL;

	if ((type != POLYGONTYPE) && (type != CURVEPOLYTYPE))
		return NULL;

	if (lwgeom_is_empty(lwgeom))
		return NULL;

	if (type == POLYGONTYPE)
	{
		LWPOLY *poly = lwgeom_as_lwpoly(lwgeom);
		POINTARRAY *ring;
		LWLINE *line;
		GBOX *bbox = NULL;
		GSERIALIZED *result;

		if ((uint32_t)wanted_index >= poly->nrings)
			return NULL;

		ring = poly->rings[wanted_index];
		if (poly->bbox)
		{
			bbox = gbox_new(ring->flags);
			if (ptarray_calculate_gbox_cartesian(ring, bbox) != LW_SUCCESS)
			{
				lwfree(bbox);
				bbox = NULL;
			}
		}

		line = lwline_construct(poly->srid, bbox, ring);
		result = geometry_serialize((LWGEOM *)line);
		lwline_release(line);
		return result;
	}
	else
	{
		LWCURVEPOLY *curvepoly = lwgeom_as_lwcurvepoly(lwgeom);
		LWGEOM *ring;

		if ((uint32_t)wanted_index >= curvepoly->nrings)
			return NULL;

		ring = curvepoly->rings[wanted_index];
		return pgis_serialize_accessor_part(ring, ring->srid, false, multiple);
	}
}

/**
 * InteriorRingN(GEOMETRY) -- find the first polygon in GEOMETRY, Index is 1-based.
 * @return its Nth interior ring (as a linestring).
 * 		Return NULL if there is no POLYGON(..) in (first level of) GEOMETRY.
 *
 */
PG_FUNCTION_INFO_V1(LWGEOM_interiorringn_polygon);
Datum
LWGEOM_interiorringn_polygon(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom;
	int32 wanted_index;
	LWGEOM *lwgeom;
	GSERIALIZED *result;
	int type;

	POSTGIS_DEBUG(2, "LWGEOM_interiorringn_polygon called.");

	wanted_index = PG_GETARG_INT32(1);
	if (wanted_index < 1)
		PG_RETURN_NULL(); /* index out of range */

	geom = PG_GETARG_GSERIALIZED_P(0);
	type = gserialized_get_type(geom);
	if ((type != POLYGONTYPE) && (type != CURVEPOLYTYPE))
	{
		PG_FREE_IF_COPY(geom, 0);
		PG_RETURN_NULL();
	}

	lwgeom = lwgeom_from_gserialized(geom);
	result = lwgeom_interiorringn_result(lwgeom, wanted_index, false);
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);

	if (!result)
		PG_RETURN_NULL();

	PG_RETURN_POINTER(result);
}

PG_FUNCTION_INFO_V1(ST_InteriorRingN_array);
Datum
ST_InteriorRingN_array(PG_FUNCTION_ARGS)
{ return pgis_accessor_set(fcinfo, lwgeom_interiorringn_result); }

static GSERIALIZED *
lwgeom_pointn_result(LWGEOM *lwgeom, int32_t where, bool multiple)
{
	int type = lwgeom->type;
	int64_t pos = where;
	uint32_t index;
	LWPOINT *lwpoint;
	GSERIALIZED *result;

	if (type != LINETYPE && type != CIRCSTRINGTYPE && type != COMPOUNDTYPE)
		return NULL;

	if (pos < 1 || (multiple && type == COMPOUNDTYPE))
	{
		uint32_t count = lwgeom_count_vertices(lwgeom);

		if (pos < 1)
			pos += (int64_t)count + 1;

		/* The scalar compound accessor reports an error past the end.
		 * Set-returning calls emit a NULL row for that index. */
		if (pos < 1 || (multiple && pos > count))
			return NULL;
	}

	index = (uint32_t)(pos - 1);
	if (type == COMPOUNDTYPE)
		lwpoint = lwcompound_get_lwpoint(lwgeom_as_lwcompound(lwgeom), index);
	else
		lwpoint = lwline_get_lwpoint((LWLINE *)lwgeom, index);

	if (!lwpoint)
		return NULL;

	result = geometry_serialize(lwpoint_as_lwgeom(lwpoint));
	lwpoint_free(lwpoint);
	return result;
}

/**
 * PointN(GEOMETRY,INTEGER) -- find the first linestring in GEOMETRY,
 * @return the point at index INTEGER (1 is 1st point).  Return NULL if
 * 		there is no LINESTRING(..) in GEOMETRY or INTEGER is out of bounds.
 */
PG_FUNCTION_INFO_V1(LWGEOM_pointn_linestring);
Datum
LWGEOM_pointn_linestring(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	int32 where = PG_GETARG_INT32(1);
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	GSERIALIZED *result = lwgeom_pointn_result(lwgeom, where, false);

	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);

	if (!result)
		PG_RETURN_NULL();

	PG_RETURN_POINTER(result);
}

PG_FUNCTION_INFO_V1(ST_PointN_set);
Datum
ST_PointN_set(PG_FUNCTION_ARGS)
{ return pgis_accessor_set(fcinfo, lwgeom_pointn_result); }

/**
 * X(GEOMETRY) -- return X value of the point.
 * @return an error if input is not a point.
 */
PG_FUNCTION_INFO_V1(LWGEOM_x_point);
Datum
LWGEOM_x_point(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	POINT4D pt;

	if (gserialized_get_type(geom) != POINTTYPE)
		lwpgerror("Argument to ST_X() must have type POINT");

	if (gserialized_peek_first_point(geom, &pt) == LW_FAILURE)
	{
		PG_RETURN_NULL();
	}
	PG_RETURN_FLOAT8(pt.x);
}

/**
 * Y(GEOMETRY) -- return Y value of the point.
 * 	Raise an error if input is not a point.
 */
PG_FUNCTION_INFO_V1(LWGEOM_y_point);
Datum
LWGEOM_y_point(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	POINT4D pt;

	if (gserialized_get_type(geom) != POINTTYPE)
		lwpgerror("Argument to ST_Y() must have type POINT");

	if (gserialized_peek_first_point(geom, &pt) == LW_FAILURE)
	{
		PG_RETURN_NULL();
	}
	PG_RETURN_FLOAT8(pt.y);
}

/**
 * Z(GEOMETRY) -- return Z value of the point.
 * @return NULL if there is no Z in the point.
 * 		Raise an error if input is not a point.
 */
PG_FUNCTION_INFO_V1(LWGEOM_z_point);
Datum
LWGEOM_z_point(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	POINT4D pt;

	if (gserialized_get_type(geom) != POINTTYPE)
		lwpgerror("Argument to ST_Z() must have type POINT");

	if (!gserialized_has_z(geom) || (gserialized_peek_first_point(geom, &pt) == LW_FAILURE))
	{
		PG_RETURN_NULL();
	}
	PG_RETURN_FLOAT8(pt.z);
}

/**  M(GEOMETRY) -- find the first POINT(..) in GEOMETRY, returns its M value.
 * @return NULL if there is no POINT(..) in GEOMETRY.
 * 		Return NULL if there is no M in this geometry.
 */
PG_FUNCTION_INFO_V1(LWGEOM_m_point);
Datum
LWGEOM_m_point(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	POINT4D pt;

	if (gserialized_get_type(geom) != POINTTYPE)
		lwpgerror("Argument to ST_M() must have type POINT");

	if (!gserialized_has_m(geom) || (gserialized_peek_first_point(geom, &pt) == LW_FAILURE))
	{
		PG_RETURN_NULL();
	}
	PG_RETURN_FLOAT8(pt.m);
}

/**
 * ST_StartM(GEOMETRY)
 * Returns the M coordinate of the start point of a curve geometry.
 * Supports LINESTRING, CIRCULARSTRING, COMPOUNDCURVE, and NURBSCURVE.
 * @return M value as double precision, or NULL if geometry has no M dimension
 */
PG_FUNCTION_INFO_V1(LWGEOM_startm_curve);
Datum
LWGEOM_startm_curve(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	POINT4D pt;
	int type = lwgeom->type;
	POINTARRAY *pa = NULL;
	LWNURBSCURVE *curve = NULL;

	/* Check if geometry has M dimension */
	if (!lwgeom_has_m(lwgeom))
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 0);
		PG_RETURN_NULL();
	}

	if (type == LINETYPE || type == CIRCSTRINGTYPE)
	{
		LWLINE *line = (LWLINE *)lwgeom;
		pa = line->points;
	}
	else if (type == NURBSCURVETYPE)
	{
		curve = (LWNURBSCURVE *)lwgeom;
	}
	else if (type == COMPOUNDTYPE)
	{
		LWCOMPOUND *comp = (LWCOMPOUND *)lwgeom;
		if (comp->ngeoms > 0)
		{
			LWGEOM *first = comp->geoms[0];
			if (first->type == LINETYPE || first->type == CIRCSTRINGTYPE)
			{
				pa = ((LWLINE *)first)->points;
			}
			else if (first->type == NURBSCURVETYPE)
			{
				curve = (LWNURBSCURVE *)first;
			}
		}
	}

	if (curve)
	{
		LWPOINT *point = lwnurbscurve_evaluate(curve, 0.0);
		if (point && point->point && point->point->npoints > 0)
		{
			getPoint4d_p(point->point, 0, &pt);
			lwpoint_free(point);
			lwgeom_free(lwgeom);
			PG_FREE_IF_COPY(geom, 0);
			PG_RETURN_FLOAT8(pt.m);
		}
		lwpoint_free(point);
	}

	/* Extract M coordinate from first point */
	if (pa && pa->npoints > 0)
	{
		getPoint4d_p(pa, 0, &pt);
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 0);
		PG_RETURN_FLOAT8(pt.m);
	}

	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_NULL();
}

/**
 * ST_EndM(GEOMETRY)
 * Returns the M coordinate of the end point of a curve geometry.
 * Supports LINESTRING, CIRCULARSTRING, COMPOUNDCURVE, and NURBSCURVE.
 * @return M value as double precision, or NULL if geometry has no M dimension
 */
PG_FUNCTION_INFO_V1(LWGEOM_endm_curve);
Datum
LWGEOM_endm_curve(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	POINT4D pt;
	int type = lwgeom->type;
	POINTARRAY *pa = NULL;
	LWNURBSCURVE *curve = NULL;

	/* Check if geometry has M dimension */
	if (!lwgeom_has_m(lwgeom))
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 0);
		PG_RETURN_NULL();
	}

	/* Get the endpoint based on geometry type */
	if (type == LINETYPE || type == CIRCSTRINGTYPE)
	{
		LWLINE *line = (LWLINE *)lwgeom;
		pa = line->points;
	}
	else if (type == NURBSCURVETYPE)
	{
		curve = (LWNURBSCURVE *)lwgeom;
	}
	else if (type == COMPOUNDTYPE)
	{
		LWCOMPOUND *comp = (LWCOMPOUND *)lwgeom;
		if (comp->ngeoms > 0)
		{
			LWGEOM *last = comp->geoms[comp->ngeoms - 1];
			if (last->type == LINETYPE || last->type == CIRCSTRINGTYPE)
			{
				pa = ((LWLINE *)last)->points;
			}
			else if (last->type == NURBSCURVETYPE)
			{
				curve = (LWNURBSCURVE *)last;
			}
		}
	}

	if (curve)
	{
		LWPOINT *point = lwnurbscurve_evaluate(curve, 1.0);
		if (point && point->point && point->point->npoints > 0)
		{
			getPoint4d_p(point->point, 0, &pt);
			lwpoint_free(point);
			lwgeom_free(lwgeom);
			PG_FREE_IF_COPY(geom, 0);
			PG_RETURN_FLOAT8(pt.m);
		}
		lwpoint_free(point);
	}

	/* Extract M coordinate from last point */
	if (pa && pa->npoints > 0)
	{
		getPoint4d_p(pa, pa->npoints - 1, &pt);
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 0);
		PG_RETURN_FLOAT8(pt.m);
	}

	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_NULL();
}

/**
 * ST_SetStartM(GEOMETRY, M)
 * Sets the M coordinate of the start point of a curve geometry.
 * Supports LINESTRING, CIRCULARSTRING, COMPOUNDCURVE, and NURBSCURVE.
 * If geometry doesn't have M dimension, it will be added.
 * @return Modified geometry with new M value at start point
 */
PG_FUNCTION_INFO_V1(LWGEOM_setstartm_curve);
Datum
LWGEOM_setstartm_curve(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	double mval = PG_GETARG_FLOAT8(1);
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	LWGEOM *lwgeom_result;
	GSERIALIZED *result;
	POINT4D pt;
	POINTARRAY *pa = NULL;
	LWNURBSCURVE *curve = NULL;
	int type;

	/* Ensure geometry has M dimension */
	if (!lwgeom_has_m(lwgeom))
	{
		lwgeom_result =
		    lwgeom_has_z(lwgeom) ? lwgeom_force_4d(lwgeom, 0.0, 0.0) : lwgeom_force_3dm(lwgeom, 0.0);
		lwgeom_free(lwgeom);
		lwgeom = lwgeom_result;
	}
	else
	{
		/* Clone geometry to avoid modifying input */
		lwgeom_result = lwgeom_clone_deep(lwgeom);
		lwgeom_free(lwgeom);
		lwgeom = lwgeom_result;
	}

	type = lwgeom->type;

	/* Get pointarray based on geometry type */
	if (type == LINETYPE || type == CIRCSTRINGTYPE)
	{
		pa = ((LWLINE *)lwgeom)->points;
	}
	else if (type == NURBSCURVETYPE)
	{
		curve = (LWNURBSCURVE *)lwgeom;
		pa = curve->points;
	}
	else if (type == COMPOUNDTYPE)
	{
		LWCOMPOUND *comp = (LWCOMPOUND *)lwgeom;
		if (comp->ngeoms > 0)
		{
			LWGEOM *first = comp->geoms[0];
			if (first->type == LINETYPE || first->type == CIRCSTRINGTYPE)
			{
				pa = ((LWLINE *)first)->points;
			}
			else if (first->type == NURBSCURVETYPE)
			{
				curve = (LWNURBSCURVE *)first;
				pa = curve->points;
			}
		}
	}

	if (!pa)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 0);
		PG_RETURN_NULL();
	}

	/* Set M value on first point */
	if (pa->npoints > 0)
	{
		if (curve && !lwnurbscurve_endpoint_is_clamped(curve, LW_TRUE))
		{
			lwgeom_free(lwgeom);
			PG_FREE_IF_COPY(geom, 0);
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("ST_SetStartM only supports clamped NURBSCURVE endpoints")));
		}
		getPoint4d_p(pa, 0, &pt);
		pt.m = mval;
		ptarray_set_point4d(pa, 0, &pt);
		if (!lwgeom_has_arc(lwgeom))
			lwgeom_drop_bbox(lwgeom);
	}

	result = geometry_serialize(lwgeom);
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_POINTER(result);
}

/**
 * ST_SetEndM(GEOMETRY, M)
 * Sets the M coordinate of the end point of a curve geometry.
 * Supports LINESTRING, CIRCULARSTRING, COMPOUNDCURVE, and NURBSCURVE.
 * If geometry doesn't have M dimension, it will be added.
 * @return Modified geometry with new M value at end point
 */
PG_FUNCTION_INFO_V1(LWGEOM_setendm_curve);
Datum
LWGEOM_setendm_curve(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	double mval = PG_GETARG_FLOAT8(1);
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	LWGEOM *lwgeom_result;
	GSERIALIZED *result;
	POINT4D pt;
	POINTARRAY *pa = NULL;
	LWNURBSCURVE *curve = NULL;
	int type;

	/* Ensure geometry has M dimension */
	if (!lwgeom_has_m(lwgeom))
	{
		lwgeom_result =
		    lwgeom_has_z(lwgeom) ? lwgeom_force_4d(lwgeom, 0.0, 0.0) : lwgeom_force_3dm(lwgeom, 0.0);
		lwgeom_free(lwgeom);
		lwgeom = lwgeom_result;
	}
	else
	{
		/* Clone geometry to avoid modifying input */
		lwgeom_result = lwgeom_clone_deep(lwgeom);
		lwgeom_free(lwgeom);
		lwgeom = lwgeom_result;
	}

	type = lwgeom->type;

	/* Get pointarray based on geometry type */
	if (type == LINETYPE || type == CIRCSTRINGTYPE)
	{
		pa = ((LWLINE *)lwgeom)->points;
	}
	else if (type == NURBSCURVETYPE)
	{
		curve = (LWNURBSCURVE *)lwgeom;
		pa = curve->points;
	}
	else if (type == COMPOUNDTYPE)
	{
		LWCOMPOUND *comp = (LWCOMPOUND *)lwgeom;
		if (comp->ngeoms > 0)
		{
			LWGEOM *last = comp->geoms[comp->ngeoms - 1];
			if (last->type == LINETYPE || last->type == CIRCSTRINGTYPE)
			{
				pa = ((LWLINE *)last)->points;
			}
			else if (last->type == NURBSCURVETYPE)
			{
				curve = (LWNURBSCURVE *)last;
				pa = curve->points;
			}
		}
	}

	if (!pa)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 0);
		PG_RETURN_NULL();
	}

	/* Set M value on last point */
	if (pa->npoints > 0)
	{
		if (curve && !lwnurbscurve_endpoint_is_clamped(curve, LW_FALSE))
		{
			lwgeom_free(lwgeom);
			PG_FREE_IF_COPY(geom, 0);
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("ST_SetEndM only supports clamped NURBSCURVE endpoints")));
		}
		getPoint4d_p(pa, pa->npoints - 1, &pt);
		pt.m = mval;
		ptarray_set_point4d(pa, pa->npoints - 1, &pt);
		if (!lwgeom_has_arc(lwgeom))
			lwgeom_drop_bbox(lwgeom);
	}

	result = geometry_serialize(lwgeom);
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_POINTER(result);
}

/**
 * ST_StartPoint(GEOMETRY)
 * @return the first point of a geometry.
 */
PG_FUNCTION_INFO_V1(LWGEOM_startpoint_linestring);
Datum
LWGEOM_startpoint_linestring(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	GSERIALIZED *ret;
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	LWGEOM *lwpoint = NULL;
	POINT4D pt;

	if (lwgeom_startpoint(lwgeom, &pt) == LW_FAILURE)
	{
		PG_RETURN_NULL();
	}

	lwpoint = (LWGEOM *)lwpoint_make(lwgeom->srid, lwgeom_has_z(lwgeom), lwgeom_has_m(lwgeom), &pt);
	ret = geometry_serialize(lwpoint);

	lwgeom_free(lwgeom);
	lwgeom_free(lwpoint);

	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_POINTER(ret);
}

/** EndPoint(GEOMETRY) -- find the first linestring or NURBS curve in GEOMETRY,
 * @return the last point.
 * 	Return NULL if there is no LINESTRING(..) or NURBSCURVE(..) in GEOMETRY
 */
PG_FUNCTION_INFO_V1(LWGEOM_endpoint_linestring);
Datum
LWGEOM_endpoint_linestring(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	LWPOINT *lwpoint = NULL;
	int type = lwgeom->type;

	if (type == LINETYPE || type == CIRCSTRINGTYPE)
	{
		LWLINE *line = (LWLINE *)lwgeom;
		if (line->points && line->points->npoints > 0)
			lwpoint = lwline_get_lwpoint((LWLINE *)lwgeom, line->points->npoints - 1);
	}
	else if (type == NURBSCURVETYPE)
	{
		LWNURBSCURVE *curve = (LWNURBSCURVE *)lwgeom;
		if (curve->points && curve->points->npoints > 0)
			lwpoint = lwnurbscurve_evaluate(curve, 1.0);
	}
	else if (type == COMPOUNDTYPE)
	{
		lwpoint = lwcompound_get_endpoint((LWCOMPOUND *)lwgeom);
	}

	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);

	if (!lwpoint)
		PG_RETURN_NULL();

	PG_RETURN_POINTER(geometry_serialize(lwpoint_as_lwgeom(lwpoint)));
}

/**
 * @brief Returns a geometry Given an OGC WKT (and optionally a SRID)
 * @return a geometry.
 * @note Note that this is a a stricter version
 * 		of geometry_in, where we refuse to
 * 		accept (HEX)WKB or EWKT.
 */
PG_FUNCTION_INFO_V1(LWGEOM_from_text);
Datum
LWGEOM_from_text(PG_FUNCTION_ARGS)
{
	text *wkttext = PG_GETARG_TEXT_P(0);
	char *wkt = text_to_cstring(wkttext);
	LWGEOM_PARSER_RESULT lwg_parser_result;
	GSERIALIZED *geom_result = NULL;
	LWGEOM *lwgeom;

	POSTGIS_DEBUG(2, "LWGEOM_from_text");
	POSTGIS_DEBUGF(3, "wkt: [%s]", wkt);

	if (lwgeom_parse_wkt(&lwg_parser_result, wkt, LW_PARSER_CHECK_ALL) == LW_FAILURE)
		PG_PARSER_ERROR(lwg_parser_result);

	lwgeom = lwg_parser_result.geom;

	if (lwgeom->srid != SRID_UNKNOWN)
	{
		elog(WARNING, "OGC WKT expected, EWKT provided - use GeomFromEWKT() for this");
	}

	/* read user-requested SRID if any */
	if (PG_NARGS() > 1)
		lwgeom_set_srid(lwgeom, PG_GETARG_INT32(1));

	geom_result = geometry_serialize(lwgeom);
	lwgeom_parser_result_free(&lwg_parser_result);

	PG_RETURN_POINTER(geom_result);
}

/**
 * Given an OGC WKB (and optionally a SRID)
 * 		return a geometry.
 *
 * @note that this is a wrapper around
 * 		lwgeom_from_wkb, where we throw
 *      a warning if ewkb passed in
 * 		accept EWKB.
 */
PG_FUNCTION_INFO_V1(LWGEOM_from_WKB);
Datum
LWGEOM_from_WKB(PG_FUNCTION_ARGS)
{
	bytea *bytea_wkb = PG_GETARG_BYTEA_P(0);
	int32 srid = 0;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	uint8_t *wkb = (uint8_t *)VARDATA(bytea_wkb);

	lwgeom = lwgeom_from_wkb(wkb, VARSIZE_ANY_EXHDR(bytea_wkb), LW_PARSER_CHECK_ALL);
	if (!lwgeom)
		lwpgerror("Unable to parse WKB");

	geom = geometry_serialize(lwgeom);
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(bytea_wkb, 0);

	if (gserialized_get_srid(geom) != SRID_UNKNOWN)
	{
		elog(WARNING, "OGC WKB expected, EWKB provided - use GeometryFromEWKB() for this");
	}

	if (PG_NARGS() > 1)
	{
		srid = PG_GETARG_INT32(1);
		if (srid != gserialized_get_srid(geom))
			gserialized_set_srid(geom, srid);
	}

	PG_RETURN_POINTER(geom);
}

/** convert LWGEOM to wkt (in TEXT format) */
PG_FUNCTION_INFO_V1(LWGEOM_asText);
Datum
LWGEOM_asText(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);

	int dbl_dig_for_wkt = OUT_DEFAULT_DECIMAL_DIGITS;
	if (PG_NARGS() > 1)
		dbl_dig_for_wkt = PG_GETARG_INT32(1);

	PG_RETURN_TEXT_P(lwgeom_to_wkt_varlena(lwgeom, WKT_ISO, dbl_dig_for_wkt));
}

/** convert LWGEOM to wkb (in BINARY format) */
PG_FUNCTION_INFO_V1(LWGEOM_asBinary);
Datum
LWGEOM_asBinary(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	uint8_t variant = WKB_ISO;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	/* Get a 2D version of the geometry */
	geom = PG_GETARG_GSERIALIZED_P(0);
	lwgeom = lwgeom_from_gserialized(geom);

	/* If user specified endianness, respect it */
	if ((PG_NARGS() > 1) && (!PG_ARGISNULL(1)))
	{
		text *wkb_endian = PG_GETARG_TEXT_P(1);

		if (!strncmp(VARDATA(wkb_endian), "xdr", 3) || !strncmp(VARDATA(wkb_endian), "XDR", 3))
		{
			variant = variant | WKB_XDR;
		}
		else
		{
			variant = variant | WKB_NDR;
		}
	}

	/* Write to WKB and free the geometry */
	PG_RETURN_BYTEA_P(lwgeom_to_wkb_varlena(lwgeom, variant));
}

/**
 * @brief IsClosed(GEOMETRY) if geometry is a linestring then returns
 * 		startpoint == endpoint.  If its not a linestring then return NULL.
 * 		If it's a collection containing multiple linestrings,
 * @return true only if all the linestrings have startpoint=endpoint.
 */
PG_FUNCTION_INFO_V1(LWGEOM_isclosed);
Datum
LWGEOM_isclosed(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom = PG_GETARG_GSERIALIZED_P(0);
	LWGEOM *lwgeom = lwgeom_from_gserialized(geom);
	int closed = lwgeom_is_closed(lwgeom);

	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);
	PG_RETURN_BOOL(closed);
}
