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
 * Copyright 2009 Paul Ramsey <pramsey@opengeo.org>
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "postgres.h"
#include "fmgr.h"
#include "funcapi.h"
#include "access/tupmacs.h"
#include "lib/stringinfo.h"
#include "utils/datum.h"
#include "utils/array.h"
#include "utils/lsyscache.h"

#include "../postgis_config.h"

#include "liblwgeom.h"
#include "lwgeom_geos.h"
#include "lwgeom_pg.h"
#include "lwgeom_transform.h"
#include "lwgeom_accum.h"
#include "geography.h"

/* Local prototypes */
Datum PGISDirectFunctionCall1(PGFunction func, Datum arg1);
Datum PGISDirectFunctionCall2(PGFunction func, Datum arg1, Datum arg2);
Datum pgis_geometry_accum_transfn(PG_FUNCTION_ARGS);
Datum pgis_geometry_accum_combinefn(PG_FUNCTION_ARGS);
Datum pgis_geometry_accum_serialfn(PG_FUNCTION_ARGS);
Datum pgis_geometry_accum_deserialfn(PG_FUNCTION_ARGS);
Datum pgis_geometry_collect_finalfn(PG_FUNCTION_ARGS);
Datum pgis_geometry_polygonize_finalfn(PG_FUNCTION_ARGS);
Datum pgis_geometry_makeline_finalfn(PG_FUNCTION_ARGS);
Datum pgis_geometry_clusterintersecting_finalfn(PG_FUNCTION_ARGS);
Datum pgis_geometry_clusterwithin_finalfn(PG_FUNCTION_ARGS);

/* External prototypes */
Datum pgis_union_geometry_array(PG_FUNCTION_ARGS);
Datum LWGEOM_collect_garray(PG_FUNCTION_ARGS);
Datum polygonize_garray(PG_FUNCTION_ARGS);
Datum clusterintersecting_garray(PG_FUNCTION_ARGS);
Datum cluster_within_distance_garray(PG_FUNCTION_ARGS);
Datum cluster_geography_garray(PG_FUNCTION_ARGS);
Datum LWGEOM_makeline_garray(PG_FUNCTION_ARGS);
Datum ST_CoverageUnion(PG_FUNCTION_ARGS);


/**
** The transfer function builds a List of LWGEOM* allocated
** in the aggregate memory context. The pgis_accum_finalfn
** converts that List into a Pg Array.
*/
PG_FUNCTION_INFO_V1(pgis_geometry_accum_transfn);
Datum
pgis_geometry_accum_transfn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext, old;
	CollectionBuildState *state;
	LWGEOM *geom = NULL;
	LWGEOM *tmp = NULL;
	GSERIALIZED *gser = NULL;
	Datum argType = get_fn_expr_argtype(fcinfo->flinfo, 1);

	if (argType == InvalidOid)
		ereport(ERROR,
		        (errcode(ERRCODE_INVALID_PARAMETER_VALUE),
		         errmsg("could not determine input data type")));

	if ( ! AggCheckCallContext(fcinfo, &aggcontext) )
	{
		/* cannot be called directly because of dummy-type argument */
		elog(ERROR, "%s called in non-aggregate context", __func__);
		aggcontext = NULL;  /* keep compiler quiet */
	}

	if ( PG_ARGISNULL(0) )
	{
		int n = ((PG_NARGS()-2) <= CollectionBuildStateDataSize) ? (PG_NARGS()-2) : CollectionBuildStateDataSize;
		int i;

		state = MemoryContextAllocZero(aggcontext, sizeof(CollectionBuildState));
		state->geoms = NULL;
		state->geomOid = argType;

		for (i = 0; i < CollectionBuildStateDataSize; i++)
			state->dataIsNull[i] = true;

		for (i = 0; i < n; i++)
		{
			Datum argument;
			Oid dataOid;

			state->dataIsNull[i] = PG_ARGISNULL(i + 2);
			if (state->dataIsNull[i])
				continue;

			argument = PG_GETARG_DATUM(i + 2);
			dataOid = get_fn_expr_argtype(fcinfo->flinfo, i + 2);
			old = MemoryContextSwitchTo(aggcontext);
			state->data[i] = datumCopy(argument, get_typbyval(dataOid), get_typlen(dataOid));
			MemoryContextSwitchTo(old);
		}
	}
	else
	{
		state = (CollectionBuildState*) PG_GETARG_POINTER(0);
	}

	if (!PG_ARGISNULL(1))
		gser = PG_GETARG_GSERIALIZED_P(1);

	/* Decode in the per-row context so temporary LWGEOM allocations are not retained in aggcontext. */
	if (gser)
		tmp = lwgeom_from_gserialized(gser);

	/* Take a copy of the geometry into the aggregate context */
	old = MemoryContextSwitchTo(aggcontext);
	if (tmp)
		geom = lwgeom_clone_deep(tmp);

	/* Initialize or append to list as necessary */
	if (state->geoms)
		state->geoms = lappend(state->geoms, geom);
	else
		state->geoms = list_make1(geom);

	MemoryContextSwitchTo(old);
	if (tmp)
		lwgeom_free(tmp);

	PG_RETURN_POINTER(state);
}

static void
accum_serial_check_size(size_t current, size_t add, const char *func)
{
	/* Leave room for StringInfo's trailing NUL byte (needed < MaxAllocSize). */
	if (add >= (size_t)MaxAllocSize || current >= (size_t)MaxAllocSize - add)
		ereport(ERROR,
			(errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED),
			 errmsg("%s: serialized state exceeds maximum allocation size", func)));
}

static void
accum_append_cloned_geoms(CollectionBuildState *dst, const CollectionBuildState *src, MemoryContext aggcontext)
{
	ListCell *lc;
	MemoryContext old;

	old = MemoryContextSwitchTo(aggcontext);
	foreach (lc, src->geoms)
	{
		const LWGEOM *src_geom = (const LWGEOM *)lfirst(lc);
		LWGEOM *dst_geom = src_geom ? lwgeom_clone_deep(src_geom) : NULL;

		dst->geoms = lappend(dst->geoms, dst_geom);
	}
	MemoryContextSwitchTo(old);
}

/**
 * Combine two CollectionBuildState partial states flatly into aggcontext.
 * Deep-clones state2's elements so the returned state is fully owned by
 * aggcontext and never mutates or aliases state2.
 */
PG_FUNCTION_INFO_V1(pgis_geometry_accum_combinefn);
Datum
pgis_geometry_accum_combinefn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	CollectionBuildState *state1 = NULL;
	CollectionBuildState *state2 = NULL;

	if (!AggCheckCallContext(fcinfo, &aggcontext))
		elog(ERROR, "%s called in non-aggregate context", __func__);

	if (!PG_ARGISNULL(0))
		state1 = (CollectionBuildState *)PG_GETARG_POINTER(0);
	if (!PG_ARGISNULL(1))
		state2 = (CollectionBuildState *)PG_GETARG_POINTER(1);

	if (!state1 && !state2)
		PG_RETURN_NULL();

	if (state1 && state1->geomOid == InvalidOid)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: could not determine input data type", __func__)));
	if (state2 && state2->geomOid == InvalidOid)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: could not determine input data type", __func__)));

	if (state1 && state2 && state1->geomOid != state2->geomOid)
		ereport(ERROR,
			(errcode(ERRCODE_DATA_EXCEPTION),
			 errmsg("%s: cannot combine states with different geometry types", __func__)));

	if (!state1)
	{
		MemoryContext old = MemoryContextSwitchTo(aggcontext);
		int i;

		state1 = MemoryContextAllocZero(aggcontext, sizeof(CollectionBuildState));
		state1->geomOid = state2->geomOid;
		state1->geoms = NIL;
		for (i = 0; i < CollectionBuildStateDataSize; i++)
			state1->dataIsNull[i] = true;
		MemoryContextSwitchTo(old);
	}

	if (state2)
		accum_append_cloned_geoms(state1, state2, aggcontext);

	PG_RETURN_POINTER(state1);
}

/**
 * Serialize a CollectionBuildState for parallel aggregation.
 * Wire format: geomOid (Oid), nelems (uint32_t), then for each element
 * is_null (uint8_t) and, when non-null, gser_len (uint32_t) + GSERIALIZED bytes.
 */
PG_FUNCTION_INFO_V1(pgis_geometry_accum_serialfn);
Datum
pgis_geometry_accum_serialfn(PG_FUNCTION_ARGS)
{
	CollectionBuildState *state;
	StringInfoData buf;
	ListCell *lc;
	uint32_t nelems;
	size_t total;
	bytea *result;

	if (!AggCheckCallContext(fcinfo, NULL))
		elog(ERROR, "%s called in non-aggregate context", __func__);

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	state = (CollectionBuildState *)PG_GETARG_POINTER(0);
	if (state->geomOid == InvalidOid)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: could not determine input data type", __func__)));

	nelems = (uint32_t)list_length(state->geoms);
	total = (size_t)VARHDRSZ;
	accum_serial_check_size(total, sizeof(state->geomOid), __func__);
	total += sizeof(state->geomOid);
	accum_serial_check_size(total, sizeof(nelems), __func__);
	total += sizeof(nelems);

	initStringInfo(&buf);
	/* Reserve space for the bytea varlena header. */
	appendStringInfoSpaces(&buf, VARHDRSZ);
	appendBinaryStringInfo(&buf, (const char *)&state->geomOid, sizeof(state->geomOid));
	appendBinaryStringInfo(&buf, (const char *)&nelems, sizeof(nelems));

	foreach (lc, state->geoms)
	{
		const LWGEOM *geom = (const LWGEOM *)lfirst(lc);
		uint8_t is_null = (geom == NULL) ? 1 : 0;

		accum_serial_check_size(total, sizeof(is_null), __func__);
		total += sizeof(is_null);
		appendBinaryStringInfo(&buf, (const char *)&is_null, sizeof(is_null));

		if (!is_null)
		{
			GSERIALIZED *gser = geometry_serialize((LWGEOM *)geom);
			uint32_t gser_len = VARSIZE(gser);

			accum_serial_check_size(total, sizeof(gser_len), __func__);
			total += sizeof(gser_len);
			accum_serial_check_size(total, (size_t)gser_len, __func__);
			total += (size_t)gser_len;

			appendBinaryStringInfo(&buf, (const char *)&gser_len, sizeof(gser_len));
			appendBinaryStringInfo(&buf, (const char *)gser, (int)gser_len);
			pfree(gser);
		}
	}

	result = (bytea *)buf.data;
	SET_VARSIZE(result, total);
	PG_RETURN_BYTEA_P(result);
}

/**
 * Deserialize a bytea produced by pgis_geometry_accum_serialfn into a
 * CollectionBuildState allocated in the caller's current memory context.
 * pgis_geometry_accum_combinefn owns copying the elements into aggcontext,
 * avoiding duplicate long-lived retention in aggcontext.
 */
PG_FUNCTION_INFO_V1(pgis_geometry_accum_deserialfn);
Datum
pgis_geometry_accum_deserialfn(PG_FUNCTION_ARGS)
{
	bytea *serialized;
	const uint8_t *data;
	size_t remaining;
	Oid geomOid;
	uint32_t nelems;
	uint32_t i;
	CollectionBuildState *state;

	if (!AggCheckCallContext(fcinfo, NULL))
		elog(ERROR, "%s called in non-aggregate context", __func__);

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	serialized = PG_GETARG_BYTEA_PP(0);
	data = (const uint8_t *)VARDATA_ANY(serialized);
	remaining = (size_t)VARSIZE_ANY_EXHDR(serialized);

	if (remaining < sizeof(geomOid) + sizeof(nelems))
		ereport(ERROR,
			(errcode(ERRCODE_DATA_CORRUPTED), errmsg("%s: truncated serialized state header", __func__)));

	memcpy(&geomOid, data, sizeof(geomOid));
	data += sizeof(geomOid);
	remaining -= sizeof(geomOid);

	memcpy(&nelems, data, sizeof(nelems));
	data += sizeof(nelems);
	remaining -= sizeof(nelems);

	if (geomOid == InvalidOid)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("%s: invalid geometry type OID in serialized state", __func__)));

	/* Each element occupies at least 1 byte (its null flag). */
	if ((size_t)nelems > remaining)
		ereport(ERROR,
			(errcode(ERRCODE_DATA_CORRUPTED),
			 errmsg("%s: truncated serialized state element count", __func__)));

	state = palloc0(sizeof(CollectionBuildState));
	state->geomOid = geomOid;
	state->geoms = NIL;
	for (i = 0; i < CollectionBuildStateDataSize; i++)
		state->dataIsNull[i] = true;

	for (i = 0; i < nelems; i++)
	{
		uint8_t is_null;
		LWGEOM *geom = NULL;

		if (remaining < sizeof(is_null))
			ereport(ERROR,
				(errcode(ERRCODE_DATA_CORRUPTED),
				 errmsg("%s: truncated serialized state null flag", __func__)));

		is_null = *data++;
		remaining -= sizeof(is_null);

		if (is_null == 0)
		{
			uint32_t gser_len;
			GSERIALIZED *gser;
			LWGEOM *tmp;

			if (remaining < sizeof(gser_len))
				ereport(ERROR,
					(errcode(ERRCODE_DATA_CORRUPTED),
					 errmsg("%s: truncated serialized geometry length", __func__)));

			memcpy(&gser_len, data, sizeof(gser_len));
			data += sizeof(gser_len);
			remaining -= sizeof(gser_len);

			if (gser_len < VARHDRSZ || (size_t)gser_len > remaining ||
			    (size_t)gser_len >= (size_t)MaxAllocSize)
				ereport(ERROR,
					(errcode(ERRCODE_DATA_CORRUPTED),
					 errmsg("%s: invalid serialized geometry length", __func__)));

			/* Copy into an aligned temporary buffer in the caller context. */
			gser = palloc(gser_len);
			memcpy(gser, data, gser_len);
			data += gser_len;
			remaining -= gser_len;

			if (VARSIZE(gser) != gser_len)
				ereport(ERROR,
					(errcode(ERRCODE_DATA_CORRUPTED),
					 errmsg("%s: serialized geometry size mismatch", __func__)));

			tmp = lwgeom_from_gserialized(gser);
			geom = lwgeom_clone_deep(tmp);
			lwgeom_free(tmp);
			pfree(gser);
		}
		else if (is_null != 1)
		{
			ereport(ERROR,
				(errcode(ERRCODE_DATA_CORRUPTED),
				 errmsg("%s: invalid serialized state null flag", __func__)));
		}

		state->geoms = lappend(state->geoms, geom);
	}

	if (remaining != 0)
		ereport(ERROR,
			(errcode(ERRCODE_DATA_CORRUPTED),
			 errmsg("%s: unexpected trailing bytes in serialized state", __func__)));

	PG_FREE_IF_COPY(serialized, 0);
	PG_RETURN_POINTER(state);
}

static Datum pgis_accum_finalfn(CollectionBuildState *state, FunctionCallInfo fcinfo);

/**
** The final function reads the List of LWGEOM* from the aggregate
** memory context and constructs an Array using construct_md_array()
*/
static Datum
pgis_accum_finalfn(CollectionBuildState *state, __attribute__((__unused__)) FunctionCallInfo fcinfo)
{
	ListCell *l;
	size_t nelems = 0;
	Datum *elems;
	bool *nulls;
	int16 elmlen;
	bool elmbyval;
	char elmalign;
	size_t i = 0;
	ArrayType *arr;
	int dims[1];
	int lbs[1] = {1};

	/* cannot be called directly because of internal-type argument */
	Assert(fcinfo->context &&
	       (IsA(fcinfo->context, AggState) ||
	        IsA(fcinfo->context, WindowAggState))
	       );

	/* Retrieve geometry type metadata */
	get_typlenbyvalalign(state->geomOid, &elmlen, &elmbyval, &elmalign);
	nelems = list_length(state->geoms);

	/* Build up an array, because that's what we pass to all the */
	/* specific final functions */
	elems = palloc(nelems * sizeof(Datum));
	nulls = palloc(nelems * sizeof(bool));

	foreach (l, state->geoms)
	{
		LWGEOM *geom = (LWGEOM*)(lfirst(l));
		Datum elem = (Datum)0;
		bool isNull = true;
		if (geom)
		{
			GSERIALIZED *gser = geometry_serialize(geom);
			elem = PointerGetDatum(gser);
			isNull = false;
		}
		elems[i] = elem;
		nulls[i] = isNull;
		i++;
	}

	/* Turn element array into PgSQL array */
	dims[0] = nelems;
	arr = construct_md_array(elems, nulls, 1, dims, lbs, state->geomOid,
	                         elmlen, elmbyval, elmalign);

	return PointerGetDatum(arr);
}

static Datum
pgis_geometry_accum_final_call(PG_FUNCTION_ARGS, PGFunction func)
{
	CollectionBuildState *p;
	Datum result;
	Datum geometry_array;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL(); /* returns null iff no input values */

	p = (CollectionBuildState *)PG_GETARG_POINTER(0);
	geometry_array = pgis_accum_finalfn(p, fcinfo);
	result = PGISDirectFunctionCall1(func, geometry_array);
	if (!result)
		PG_RETURN_NULL();

	PG_RETURN_DATUM(result);
}

/**
 * The "collect" final function passes the geometry[] to a geometrycollection
 * conversion before returning the result.
 */
PG_FUNCTION_INFO_V1(pgis_geometry_collect_finalfn);
Datum
pgis_geometry_collect_finalfn(PG_FUNCTION_ARGS)
{ return pgis_geometry_accum_final_call(fcinfo, LWGEOM_collect_garray); }

/**
* The "polygonize" final function passes the geometry[] to a polygonization
* before returning the result.
*/
PG_FUNCTION_INFO_V1(pgis_geometry_polygonize_finalfn);
Datum
pgis_geometry_polygonize_finalfn(PG_FUNCTION_ARGS)
{ return pgis_geometry_accum_final_call(fcinfo, polygonize_garray); }

/**
* The "makeline" final function passes the geometry[] to a line builder
* before returning the result.
*/
PG_FUNCTION_INFO_V1(pgis_geometry_makeline_finalfn);
Datum
pgis_geometry_makeline_finalfn(PG_FUNCTION_ARGS)
{ return pgis_geometry_accum_final_call(fcinfo, LWGEOM_makeline_garray); }

/* Unlike grid size, the geography cluster tolerance describes the whole group. */
PG_FUNCTION_INFO_V1(pgis_geography_clusterwithin_transfn);
Datum
pgis_geography_clusterwithin_transfn(PG_FUNCTION_ARGS)
{
	CollectionBuildState *state = PG_ARGISNULL(0) ? NULL : (CollectionBuildState *)PG_GETARG_POINTER(0);
	double tolerance = PG_ARGISNULL(2) ? NAN : PG_GETARG_FLOAT8(2);
	double previous = state ? DatumGetFloat8(state->data[0]) : 0;

	geography_cluster_check_tolerance(tolerance, state ? &previous : NULL);

	return pgis_geometry_accum_transfn(fcinfo);
}

PG_FUNCTION_INFO_V1(pgis_geography_cluster_finalfn);
Datum
pgis_geography_cluster_finalfn(PG_FUNCTION_ARGS)
{
	CollectionBuildState *state;
	Datum array, result;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	state = (CollectionBuildState *)PG_GETARG_POINTER(0);
	array = pgis_accum_finalfn(state, fcinfo);
	if (PG_NARGS() > 1)
		result = PGISDirectFunctionCall2(cluster_geography_garray, array, state->data[0]);
	else
		result = PGISDirectFunctionCall1(cluster_geography_garray, array);
	if (!result)
		PG_RETURN_NULL();
	PG_RETURN_DATUM(result);
}

/**
 * The "clusterintersecting" final function passes the geometry[] to a
 * clustering function before returning the result.
*/
PG_FUNCTION_INFO_V1(pgis_geometry_clusterintersecting_finalfn);
Datum
pgis_geometry_clusterintersecting_finalfn(PG_FUNCTION_ARGS)
{ return pgis_geometry_accum_final_call(fcinfo, clusterintersecting_garray); }

/**
 * The "cluster_within_distance" final function passes the geometry[] to a
 * clustering function before returning the result.
*/
PG_FUNCTION_INFO_V1(pgis_geometry_clusterwithin_finalfn);
Datum
pgis_geometry_clusterwithin_finalfn(PG_FUNCTION_ARGS)
{
	CollectionBuildState *p;
	Datum result = 0;
	Datum geometry_array = 0;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	p = (CollectionBuildState*) PG_GETARG_POINTER(0);

	if (p->dataIsNull[0])
	{
		elog(ERROR, "Tolerance not defined");
		PG_RETURN_NULL();
	}

	geometry_array = pgis_accum_finalfn(p, fcinfo);
	result = PGISDirectFunctionCall2( cluster_within_distance_garray, geometry_array, p->data[0]);
	if (!result)
		PG_RETURN_NULL();

	PG_RETURN_DATUM(result);
}



/**
* The "coverage union" final function passes the geometry[] to a
* GEOSCoverageUnion call before returning the result.
*/
PG_FUNCTION_INFO_V1(pgis_geometry_coverageunion_finalfn);
Datum
pgis_geometry_coverageunion_finalfn(PG_FUNCTION_ARGS)
{ return pgis_geometry_accum_final_call(fcinfo, ST_CoverageUnion); }

/**
* A modified version of PostgreSQL's DirectFunctionCall1 which allows NULL results; this
* is required for aggregates that return NULL.
*/
Datum
PGISDirectFunctionCall1(PGFunction func, Datum arg1)
{
	LOCAL_FCINFO(fcinfo, 1);
	Datum result;

	InitFunctionCallInfoData(*fcinfo, NULL, 1, InvalidOid, NULL, NULL);

	fcinfo->args[0].value = arg1;
	fcinfo->args[0].isnull = false;

	result = (*func)(fcinfo);

	/* Check for null result, returning a "NULL" Datum if indicated */
	if (fcinfo->isnull)
		return (Datum)0;

	return result;
}

/**
* A modified version of PostgreSQL's DirectFunctionCall2 which allows NULL results; this
* is required for aggregates that return NULL.
*/
Datum
PGISDirectFunctionCall2(PGFunction func, Datum arg1, Datum arg2)
{
	LOCAL_FCINFO(fcinfo, 2);
	Datum result;

	InitFunctionCallInfoData(*fcinfo, NULL, 2, InvalidOid, NULL, NULL);

	fcinfo->args[0].value = arg1;
	fcinfo->args[1].value = arg2;
	fcinfo->args[0].isnull = false;
	fcinfo->args[1].isnull = false;

	result = (*func)(fcinfo);

	/* Check for null result, returning a "NULL" Datum if indicated */
	if (fcinfo->isnull)
		return (Datum)0;

	return result;
}
