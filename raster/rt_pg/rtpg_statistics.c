/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
 * Copyright (C) 2013 Bborie Park <dustymugs@gmail.com>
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

#include <postgres.h>
#include <fmgr.h>
#include <float.h>
#include "miscadmin.h" /* for CHECK_FOR_INTERRUPTS */
#include "utils/float.h"
#include <utils/builtins.h> /* for text_to_cstring() */
#include "utils/lsyscache.h" /* for get_typlenbyvalalign */
#include "utils/array.h" /* for ArrayType */
#include "catalog/pg_type.h" /* for INT2OID, INT4OID, FLOAT4OID, FLOAT8OID and TEXTOID */
#include "utils/syscache.h"  /* for GetSysCacheOid2 */
#include <executor/spi.h>
#include <funcapi.h> /* for SRF */

#include "../../postgis_config.h"


#include "access/htup_details.h" /* for heap_form_tuple() */

#include "lwgeom_pg.h"
#include "rtpg_internal.h"

/* Get summary stats */
Datum RASTER_summaryStats(PG_FUNCTION_ARGS);
Datum RASTER_summaryStatsGeom(PG_FUNCTION_ARGS);
Datum RASTER_blockReduce(PG_FUNCTION_ARGS);
Datum RASTER_summaryStatsCoverage(PG_FUNCTION_ARGS);

Datum RASTER_summaryStats_transfn(PG_FUNCTION_ARGS);
Datum RASTER_summaryStats_finalfn(PG_FUNCTION_ARGS);
Datum RASTER_summaryStats_combinefn(PG_FUNCTION_ARGS);
Datum RASTER_summaryStats_serialfn(PG_FUNCTION_ARGS);
Datum RASTER_summaryStats_deserialfn(PG_FUNCTION_ARGS);

/* get histogram */
Datum RASTER_histogram(PG_FUNCTION_ARGS);
Datum RASTER_histogramGeom(PG_FUNCTION_ARGS);

/* get quantiles */
Datum RASTER_quantile(PG_FUNCTION_ARGS);

/* get counts of values */
Datum RASTER_valueCount(PG_FUNCTION_ARGS);
Datum RASTER_valueCountCoverage(PG_FUNCTION_ARGS);

#define VALUES_LENGTH 6

/* Verify summarystats TupleDesc matches fixed-size values[6]/nulls[6] before heap_form_tuple(). */
static void
rtpg_validate_summarystats_tupdesc(TupleDesc tupdesc)
{
	static const Oid expected_types[VALUES_LENGTH] = {
	    INT8OID, FLOAT8OID, FLOAT8OID, FLOAT8OID, FLOAT8OID, FLOAT8OID};
	int i;

	if (!tupdesc || tupdesc->natts != VALUES_LENGTH)
		elog(ERROR, "Unexpected summarystats tuple descriptor");

	for (i = 0; i < VALUES_LENGTH; i++)
	{
		Form_pg_attribute attr = TupleDescAttr(tupdesc, i);
		if (attr->attisdropped || attr->atttypid != expected_types[i])
			elog(ERROR, "Unexpected summarystats tuple descriptor");
	}
}

/* All single-raster statistics use (rast, geom, band, exclude, touched).
 * Optional distribution parameters follow these five arguments. */
static GSERIALIZED *
rtpg_stats_geometry(FunctionCallInfo fcinfo, rt_raster raster)
{
	GSERIALIZED *gser;

	if (PG_ARGISNULL(1))
		return NULL;
	gser = PG_GETARG_GSERIALIZED_P(1);
	if (clamp_srid(rt_raster_get_srid(raster)) == clamp_srid(gserialized_get_srid(gser)))
		return gser;
	elog(NOTICE, "Geometry provided does not have the same SRID as the raster. Returning NULL");
	PG_FREE_IF_COPY(gser, 1);
	return NULL;
}

/* Rasterize the intersection only. Keeping the mask separate preserves all
 * source values, even on a binary band where both 0 and 1 are data. */
static rt_raster
rtpg_stats_mask(rt_raster raster, const GSERIALIZED *gser, bool touched, rt_band_selection *selection)
{
	rt_raster mask = NULL;
	LWGEOM *intersection = rtpg_clip_intersection(raster, gser);
	LWGEOM *geom = intersection;
	const uint32_t type = gserialized_get_type(gser);
	const bool centers = !touched && (type == POLYGONTYPE || type == MULTIPOLYGONTYPE);

	/* A polygon tangent to the tile can clip down to a point or line.
	 * Rasterizing that as a new primitive would select unrelated centers. */
	if (centers && geom->type == COLLECTIONTYPE)
		geom = lwcollection_as_lwgeom(lwcollection_extract(lwgeom_as_lwcollection(intersection), POLYGONTYPE));
	if (!lwgeom_is_empty(geom) && (!centers || lwgeom_dimension(geom) == 2))
	{
		rt_raster extent;
		double offset[4];
		mask = rtpg_clip_mask(raster, geom, touched);
		if (rt_raster_is_empty(mask))
		{
			rt_raster_destroy(mask);
			mask = NULL;
		}
		else
		{
			selection->band = rt_raster_get_band(mask, 0);
			if (!selection->band || !rt_raster_from_two_rasters(raster, mask, ET_FIRST, &extent, offset))
				elog(ERROR, "Could not align statistics mask");
			rt_raster_destroy(extent);
			selection->x = (int)offset[2];
			selection->y = (int)offset[3];
		}
	}
	/* Extracted rings borrow the coordinates of the original intersection. */
	if (geom != intersection)
		lwgeom_free(geom);
	lwgeom_free(intersection);
	return mask;
}

static rt_bandstats
rtpg_masked_stats(rt_raster raster,
		  rt_band band,
		  const GSERIALIZED *gser,
		  bool exclude,
		  bool touched,
		  bool collect_values)
{
	rt_band_selection selection;
	rt_raster mask = rtpg_stats_mask(raster, gser, touched, &selection);
	rt_bandstats stats;

	if (!mask)
		return palloc0(sizeof(*stats));
	stats = rt_band_get_masked_summary_stats(band, exclude, collect_values, &selection, NULL, NULL, NULL);
	rt_band_destroy(selection.band);
	rt_raster_destroy(mask);
	return stats;
}

static void
rtpg_masked_moments(rt_raster raster,
		    rt_band band,
		    const GSERIALIZED *gser,
		    bool exclude,
		    bool touched,
		    rt_coverage_moments *moments)
{
	rt_band_selection selection;
	rt_raster mask = rtpg_stats_mask(raster, gser, touched, &selection);

	if (!mask)
	{
		memset(moments, 0, sizeof(*moments));
		return;
	}
	rt_band_get_masked_coverage_moments(band, exclude, &selection, moments);
	rt_band_destroy(selection.band);
	rt_raster_destroy(mask);
}

/* Histograms and quantiles both need the selected values in addition to
 * the moments. Keep the value array out of the aggregate transition state. */
static rt_bandstats
rtpg_stats_values(FunctionCallInfo fcinfo, rt_raster raster, rt_band band, bool exclude, bool masked, double sample)
{
	GSERIALIZED *gser;
	rt_bandstats stats;

	if (!masked)
		return rt_band_get_summary_stats(band, exclude, sample, 1, NULL, NULL, NULL);
	gser = rtpg_stats_geometry(fcinfo, raster);
	if (!gser)
		return NULL;
	stats = rtpg_masked_stats(raster, band, gser, exclude, !PG_ARGISNULL(4) && PG_GETARG_BOOL(4), true);
	PG_FREE_IF_COPY(gser, 1);
	return stats;
}

static Datum
rtpg_summary_stats(FunctionCallInfo fcinfo, bool masked)
{
	const int band_arg = masked ? 2 : 1;
	const int exclude_arg = masked ? 3 : 2;
	rt_pgraster *pgraster = NULL;
	rt_raster raster = NULL;
	rt_band band = NULL;
	int32_t bandindex = 1;
	bool exclude_nodata_value = TRUE;
	int num_bands = 0;
	double sample = 0;
	rt_bandstats stats = NULL;

	TupleDesc tupdesc;
	Datum values[VALUES_LENGTH];
	bool nulls[VALUES_LENGTH];
	HeapTuple tuple;
	Datum result;

	/* pgraster is null, return null */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();
	pgraster = (rt_pgraster *) PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

	raster = rt_raster_deserialize(pgraster, FALSE);
	if (!raster) {
		PG_FREE_IF_COPY(pgraster, 0);
		elog(ERROR, "RASTER_summaryStats: Cannot deserialize raster");
		PG_RETURN_NULL();
	}

	/* band index is 1-based */
	if (!PG_ARGISNULL(band_arg))
		bandindex = PG_GETARG_INT32(band_arg);
	num_bands = rt_raster_get_num_bands(raster);
	if (bandindex < 1 || bandindex > num_bands) {
		elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}

	/* exclude_nodata_value flag */
	if (!PG_ARGISNULL(exclude_arg))
		exclude_nodata_value = PG_GETARG_BOOL(exclude_arg);

	/* sample % */
	if (!masked && !PG_ARGISNULL(3))
	{
		sample = PG_GETARG_FLOAT8(3);
		if (sample < 0 || sample > 1) {
			elog(NOTICE, "Invalid sample percentage (must be between 0 and 1). Returning NULL");
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			PG_RETURN_NULL();
		}
		else if (FLT_EQ(sample, 0.0))
			sample = 1;
	}
	else
		sample = 1;

	/* get band */
	band = rt_raster_get_band(raster, bandindex - 1);
	if (!band) {
		elog(NOTICE, "Cannot find band at index %d. Returning NULL", bandindex);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		PG_RETURN_NULL();
	}

	if (masked)
	{
		GSERIALIZED *gser = rtpg_stats_geometry(fcinfo, raster);
		if (!gser)
		{
			rt_band_destroy(band);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			PG_RETURN_NULL();
		}
		stats = rtpg_masked_stats(
		    raster, band, gser, exclude_nodata_value, !PG_ARGISNULL(4) && PG_GETARG_BOOL(4), false);
		PG_FREE_IF_COPY(gser, 1);
	}
	else
		stats = rt_band_get_summary_stats(band, exclude_nodata_value, sample, 0, NULL, NULL, NULL);
	rt_band_destroy(band);
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 0);
	if (NULL == stats) {
		elog(NOTICE, "Cannot compute summary statistics for band at index %d. Returning NULL", bandindex);
		PG_RETURN_NULL();
	}

	/* Build a tuple descriptor for our result type */
	if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE) {
		pfree(stats);
		ereport(ERROR, (
			errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			errmsg(
				"function returning record called in context "
				"that cannot accept type record"
			)
		));
	}

	rtpg_validate_summarystats_tupdesc(tupdesc);
	BlessTupleDesc(tupdesc);

	memset(nulls, FALSE, sizeof(bool) * VALUES_LENGTH);

	values[0] = Int64GetDatum(stats->count);
	if (stats->count > 0) {
		values[1] = Float8GetDatum(stats->sum);
		values[2] = Float8GetDatum(stats->mean);
		values[3] = Float8GetDatum(stats->stddev);
		values[4] = Float8GetDatum(stats->min);
		values[5] = Float8GetDatum(stats->max);
	}
	else {
		nulls[1] = TRUE;
		nulls[2] = TRUE;
		nulls[3] = TRUE;
		nulls[4] = TRUE;
		nulls[5] = TRUE;
	}

	/* build a tuple */
	tuple = heap_form_tuple(tupdesc, values, nulls);

	/* make the tuple into a datum */
	result = HeapTupleGetDatum(tuple);

	/* clean up */
	pfree(stats);

	PG_RETURN_DATUM(result);
}

PG_FUNCTION_INFO_V1(RASTER_summaryStats);
Datum
RASTER_summaryStats(PG_FUNCTION_ARGS)
{ return rtpg_summary_stats(fcinfo, false); }

PG_FUNCTION_INFO_V1(RASTER_summaryStatsGeom);
Datum
RASTER_summaryStatsGeom(PG_FUNCTION_ARGS)
{ return rtpg_summary_stats(fcinfo, true); }

/**
 * Get summary stats of a coverage for a specific band
 */
PG_FUNCTION_INFO_V1(RASTER_summaryStatsCoverage);
Datum RASTER_summaryStatsCoverage(PG_FUNCTION_ARGS)
{
	text *tablenametext = NULL;
	char *tablename = NULL;
	text *colnametext = NULL;
	char *colname = NULL;
	int32_t bandindex = 1;
	bool exclude_nodata_value = TRUE;
	double sample = 0;

	int len = 0;
	char *sql = NULL;
	int spi_result;
	Portal portal;
	TupleDesc tupdesc;
	SPITupleTable *tuptable = NULL;
	HeapTuple tuple;
	Datum datum;
	bool isNull = FALSE;

	rt_pgraster *pgraster = NULL;
	rt_raster raster = NULL;
	rt_band band = NULL;
	int num_bands = 0;
	uint64_t cK = 0;
	double cM = 0;
	double cQ = 0;
	rt_bandstats stats = NULL;
	rt_bandstats rtn = NULL;
	Oid raster_type_oid;

	Datum values[VALUES_LENGTH];
	bool nulls[VALUES_LENGTH];
	Datum result;

	/* tablename is null, return null */
	if (PG_ARGISNULL(0)) {
		elog(NOTICE, "Table name must be provided");
		PG_RETURN_NULL();
	}
	tablenametext = PG_GETARG_TEXT_P(0);
	tablename = text_to_cstring(tablenametext);
	if (!strlen(tablename)) {
		elog(NOTICE, "Table name must be provided");
		PG_RETURN_NULL();
	}

	/* column name is null, return null */
	if (PG_ARGISNULL(1)) {
		elog(NOTICE, "Column name must be provided");
		PG_RETURN_NULL();
	}
	colnametext = PG_GETARG_TEXT_P(1);
	colname = text_to_cstring(colnametext);
	if (!strlen(colname)) {
		elog(NOTICE, "Column name must be provided");
		PG_RETURN_NULL();
	}

	/* band index is 1-based */
	if (!PG_ARGISNULL(2))
		bandindex = PG_GETARG_INT32(2);

	/* exclude_nodata_value flag */
	if (!PG_ARGISNULL(3))
		exclude_nodata_value = PG_GETARG_BOOL(3);

	/* sample % */
	if (!PG_ARGISNULL(4)) {
		sample = PG_GETARG_FLOAT8(4);
		if (sample < 0 || sample > 1) {
			elog(NOTICE, "Invalid sample percentage (must be between 0 and 1). Returning NULL");
			rt_raster_destroy(raster);
			PG_RETURN_NULL();
		}
		else if (FLT_EQ(sample, 0.0))
			sample = 1;
	}
	else
		sample = 1;

	/* iterate through rasters of coverage */
	/* connect to database */
	spi_result = SPI_connect();
	if (spi_result != SPI_OK_CONNECT) {
		pfree(sql);
		elog(ERROR, "RASTER_summaryStatsCoverage: Cannot connect to database using SPI");
		PG_RETURN_NULL();
	}

	/* create sql */
	len = sizeof(char) * (strlen("SELECT \"\" FROM \"\" WHERE \"\" IS NOT NULL") + (strlen(colname) * 2) + strlen(tablename) + 1);
	sql = (char *) palloc(len);
	if (NULL == sql) {
		if (SPI_tuptable) SPI_freetuptable(tuptable);
		SPI_finish();
		elog(ERROR, "RASTER_summaryStatsCoverage: Cannot allocate memory for sql");
		PG_RETURN_NULL();
	}

	/* get cursor */
	snprintf(sql, len, "SELECT \"%s\" FROM \"%s\" WHERE \"%s\" IS NOT NULL", colname, tablename, colname);
	portal = SPI_cursor_open_with_args(
		"coverage",
		sql,
		0, NULL,
		NULL, NULL,
		TRUE, 0
	);
	pfree(sql);

	postgis_initialize_cache();
	raster_type_oid = postgis_oid(RASTEROID);

	/* process resultset */
	SPI_cursor_fetch(portal, TRUE, 1);
	while (SPI_processed == 1 && SPI_tuptable != NULL) {
		tupdesc = SPI_tuptable->tupdesc;
		if (!OidIsValid(raster_type_oid) || getBaseType(SPI_gettypeid(tupdesc, 1)) != raster_type_oid)
		{
			SPI_freetuptable(SPI_tuptable);
			SPI_cursor_close(portal);
			SPI_finish();
			if (rtn)
				pfree(rtn);
			elog(ERROR,
			     "RASTER_summaryStatsCoverage: Column \"%s\" of table \"%s\" is not of type raster",
			     colname,
			     tablename);
			PG_RETURN_NULL();
		}
		tuple = SPI_tuptable->vals[0];

		datum = SPI_getbinval(tuple, tupdesc, 1, &isNull);
		if (SPI_result == SPI_ERROR_NOATTRIBUTE) {
			SPI_freetuptable(SPI_tuptable);
			SPI_cursor_close(portal);
			SPI_finish();

			if (NULL != rtn) pfree(rtn);
			elog(ERROR, "RASTER_summaryStatsCoverage: Cannot get raster of coverage");
			PG_RETURN_NULL();
		}
		else if (isNull) {
			SPI_cursor_fetch(portal, TRUE, 1);
			continue;
		}

		pgraster = (rt_pgraster *) PG_DETOAST_DATUM(datum);

		raster = rt_raster_deserialize(pgraster, FALSE);
		if (!raster) {
			SPI_freetuptable(SPI_tuptable);
			SPI_cursor_close(portal);
			SPI_finish();

			if (NULL != rtn) pfree(rtn);
			elog(ERROR, "RASTER_summaryStatsCoverage: Cannot deserialize raster");
			PG_RETURN_NULL();
		}

		/* inspect number of bands */
		num_bands = rt_raster_get_num_bands(raster);
		if (bandindex < 1 || bandindex > num_bands) {
			elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");

			rt_raster_destroy(raster);

			SPI_freetuptable(SPI_tuptable);
			SPI_cursor_close(portal);
			SPI_finish();

			if (NULL != rtn) pfree(rtn);
			PG_RETURN_NULL();
		}

		/* get band */
		band = rt_raster_get_band(raster, bandindex - 1);
		if (!band) {
			elog(NOTICE, "Cannot find band at index %d. Returning NULL", bandindex);

			rt_raster_destroy(raster);

			SPI_freetuptable(SPI_tuptable);
			SPI_cursor_close(portal);
			SPI_finish();

			if (NULL != rtn) pfree(rtn);
			PG_RETURN_NULL();
		}

		/* we don't need the raw values, hence the zero parameter */
		stats = rt_band_get_summary_stats(band, (int) exclude_nodata_value, sample, 0, &cK, &cM, &cQ);

		rt_band_destroy(band);
		rt_raster_destroy(raster);

		if (NULL == stats) {
			elog(NOTICE, "Cannot compute summary statistics for band at index %d. Returning NULL", bandindex);

			SPI_freetuptable(SPI_tuptable);
			SPI_cursor_close(portal);
			SPI_finish();

			if (NULL != rtn) pfree(rtn);
			PG_RETURN_NULL();
		}

		/* initialize rtn */
		if (stats->count > 0) {
			if (NULL == rtn) {
				rtn = (rt_bandstats) SPI_palloc(sizeof(struct rt_bandstats_t));
				if (NULL == rtn) {
					SPI_freetuptable(SPI_tuptable);
					SPI_cursor_close(portal);
					SPI_finish();

					elog(ERROR, "RASTER_summaryStatsCoverage: Cannot allocate memory for summary stats of coverage");
					PG_RETURN_NULL();
				}

				rtn->sample = stats->sample;
				rtn->count = stats->count;
				rtn->min = stats->min;
				rtn->max = stats->max;
				rtn->sum = stats->sum;
				rtn->mean = stats->mean;
				rtn->stddev = -1;

				rtn->values = NULL;
				rtn->sorted = 0;
			}
			else {
				rtn->count += stats->count;
				rtn->sum += stats->sum;

				if (stats->min < rtn->min)
					rtn->min = stats->min;
				if (stats->max > rtn->max)
					rtn->max = stats->max;
			}
		}

		pfree(stats);

		/* next record */
		SPI_cursor_fetch(portal, TRUE, 1);
	}

	if (SPI_tuptable) SPI_freetuptable(SPI_tuptable);
	SPI_cursor_close(portal);
	SPI_finish();

	if (NULL == rtn) {
		elog(ERROR, "RASTER_summaryStatsCoverage: Cannot compute coverage summary stats");
		PG_RETURN_NULL();
	}

	/* coverage mean and deviation */
	rtn->mean = rtn->sum / rtn->count;
	/* sample deviation */
	if (rtn->sample > 0 && rtn->sample < 1)
		rtn->stddev = sqrt(cQ / (rtn->count - 1));
	/* standard deviation */
	else
		rtn->stddev = sqrt(cQ / rtn->count);

	/* Build a tuple descriptor for our result type */
	if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE) {
		ereport(ERROR, (
			errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			errmsg(
				"function returning record called in context "
				"that cannot accept type record"
			)
		));
	}

	rtpg_validate_summarystats_tupdesc(tupdesc);
	BlessTupleDesc(tupdesc);

	memset(nulls, FALSE, sizeof(bool) * VALUES_LENGTH);

	values[0] = Int64GetDatum(rtn->count);
	if (rtn->count > 0) {
		values[1] = Float8GetDatum(rtn->sum);
		values[2] = Float8GetDatum(rtn->mean);
		values[3] = Float8GetDatum(rtn->stddev);
		values[4] = Float8GetDatum(rtn->min);
		values[5] = Float8GetDatum(rtn->max);
	}
	else {
		nulls[1] = TRUE;
		nulls[2] = TRUE;
		nulls[3] = TRUE;
		nulls[4] = TRUE;
		nulls[5] = TRUE;
	}

	/* build a tuple */
	tuple = heap_form_tuple(tupdesc, values, nulls);

	/* make the tuple into a datum */
	result = HeapTupleGetDatum(tuple);

	/* clean up */
	pfree(rtn);

	PG_RETURN_DATUM(result);
}

/* ---------------------------------------------------------------- */
/* Aggregate ST_SummaryStatsAgg                                     */
/* ---------------------------------------------------------------- */

/* Keep the working precision of the core accumulator while storing only
 * its occupied signed digits per group. The carried digits fit in int32.
 * This layout has no pointers and is also the worker payload. */
typedef struct rtpg_summarystats_arg_t *rtpg_summarystats_arg;
struct rtpg_summarystats_arg_t {
	unsigned char moments_prefix[offsetof(rt_coverage_moments, sum)];
	double nonfinite;
	uint8_t capacity;
	uint8_t low;
	uint8_t sum_digits;
	uint8_t square_digits;
	bool sampled;
	int32_t digits[FLEXIBLE_ARRAY_MEMBER];
};

#define SUMMARY_HEADER_SIZE offsetof(struct rtpg_summarystats_arg_t, digits)
#define SUMMARY_SIZE(n) (SUMMARY_HEADER_SIZE + (n) * sizeof(int32_t))

static rtpg_summarystats_arg
rtpg_summarystats_new(void)
{
	/* A finite pixel needs at most three sum digits plus room for a carry. */
	rtpg_summarystats_arg state = palloc0(SUMMARY_SIZE(4));

	state->capacity = 4;
	return state;
}

static void
rtpg_summarystats_unpack(const struct rtpg_summarystats_arg_t *state, rt_coverage_moments *moments)
{
	memset(moments, 0, sizeof(*moments));
	memcpy(moments, state->moments_prefix, sizeof(state->moments_prefix));
	moments->sampled = state->sampled;
	moments->sum.nonfinite = state->nonfinite;
	moments->sum.low = state->low;
	moments->sum.high = state->low + Max(1, state->sum_digits) - 1;
	for (int i = 0; i < state->sum_digits; i++)
		moments->sum.digits[state->low + i] = state->digits[i];
	for (int i = 0; i < state->square_digits; i++)
		moments->squares[i] = state->digits[state->sum_digits + i];
}

static rtpg_summarystats_arg
rtpg_summarystats_pack(rtpg_summarystats_arg state, const rt_coverage_moments *moments)
{
	int sum_digits = moments->sum.high - moments->sum.low + 1;
	/* Squares are only accumulated for pixels above 2^982. */
	int square_digits = moments->unit > 1 ? lengthof(moments->squares) : 0;
	int needed;

	while (square_digits && !moments->squares[square_digits - 1])
		square_digits--;
	needed = sum_digits + square_digits;
	if (needed > state->capacity)
	{
		int limit = lengthof(moments->sum.digits) + lengthof(moments->squares);
		int capacity = Min(limit, Max(needed, 2 * state->capacity));
		state = repalloc(state, SUMMARY_SIZE(capacity));
		state->capacity = capacity;
	}
	memcpy(state->moments_prefix, moments, sizeof(state->moments_prefix));
	state->sampled = moments->sampled;
	state->nonfinite = moments->sum.nonfinite;
	state->low = moments->sum.low;
	state->sum_digits = sum_digits;
	state->square_digits = square_digits;
	for (int i = 0; i < sum_digits; i++)
		state->digits[i] = moments->sum.digits[state->low + i];
	for (int i = 0; i < square_digits; i++)
		state->digits[sum_digits + i] = moments->squares[i];
	return state;
}

/* Each band and each worker contributes one partial result. */
static rtpg_summarystats_arg
rtpg_summarystats_accumulate(rtpg_summarystats_arg state, const rt_coverage_moments *partial)
{
	rt_coverage_moments dst;

	if (!partial->count)
		return state;
	if (!state->sum_digits)
		return rtpg_summarystats_pack(state, partial);
	rtpg_summarystats_unpack(state, &dst);
	rt_coverage_moments_merge(&dst, partial);
	return rtpg_summarystats_pack(state, &dst);
}

PG_FUNCTION_INFO_V1(RASTER_summaryStats_transfn);
Datum RASTER_summaryStats_transfn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	MemoryContext oldcontext;
	rtpg_summarystats_arg state = NULL;
	rt_coverage_moments moments;

	/* A NULL or omitted argument uses the default for this row. */
	int32_t band_index = 1;
	bool exclude_nodata_value = true;
	double sample = 1;
	const bool masked = PG_NARGS() == 6;
	bool touched = false;

	rt_pgraster *pgraster = NULL;
	rt_raster raster = NULL;
	rt_band band = NULL;
	GSERIALIZED *mask = NULL;
	int num_bands = 0;

	POSTGIS_RT_DEBUG(3, "Starting...");

	/* cannot be called directly as this is exclusive aggregate function */
	if (!AggCheckCallContext(fcinfo, &aggcontext)) {
		elog(
			ERROR,
			"RASTER_summaryStats_transfn: Cannot be called in a non-aggregate context"
		);
		PG_RETURN_NULL();
	}

	/* switch to aggcontext */
	oldcontext = MemoryContextSwitchTo(aggcontext);

	if (PG_ARGISNULL(0)) {
		POSTGIS_RT_DEBUG(3, "Creating state variable");

		state = rtpg_summarystats_new();
	}
	else {
		POSTGIS_RT_DEBUG(3, "State variable already exists");
		state = (rtpg_summarystats_arg) PG_GETARG_POINTER(0);
	}

	/* Keep detoasted inputs, intersection and mask in the per-row context. */
	MemoryContextSwitchTo(oldcontext);

	/* raster arg is NOT NULL */
	if (!PG_ARGISNULL(1)) {
		/* deserialize raster */
		pgraster = (rt_pgraster *) PG_DETOAST_DATUM(PG_GETARG_DATUM(1));

		/* Get raster object */
		raster = rt_raster_deserialize(pgraster, FALSE);
		if (raster == NULL) {

			pfree(state);
			PG_FREE_IF_COPY(pgraster, 1);

			elog(ERROR, "RASTER_summaryStats_transfn: Cannot deserialize raster");
			PG_RETURN_NULL();
		}
	}

	do {
		Oid calltype;
		int nargs = 0;

		/* Existing overloads use four or five args; the masked overload uses six. */
		nargs = PG_NARGS();
		POSTGIS_RT_DEBUGF(4, "nargs = %d", nargs);

		for (int i = masked ? 3 : 2; i < nargs; i++)
		{
			if (PG_ARGISNULL(i))
				continue;

			calltype = get_fn_expr_argtype(fcinfo->flinfo, i);

			/* band index */
			if ((calltype == INT2OID || calltype == INT4OID) && i == (masked ? 3 : 2))
			{
				if (calltype == INT2OID)
					band_index = PG_GETARG_INT16(i);
				else
					band_index = PG_GETARG_INT32(i);

				/* basic check, > 0 */
				if (band_index < 1)
				{
					pfree(state);
					if (raster != NULL) {
						rt_raster_destroy(raster);
						PG_FREE_IF_COPY(pgraster, 1);
					}

					elog(
						ERROR,
						"RASTER_summaryStats_transfn: Invalid band index (must use 1-based). Returning NULL"
					);
					PG_RETURN_NULL();
				}
			}
			/* exclude_nodata_value */
			else if (calltype == BOOLOID && ((masked && i == 4) || (!masked && (i == 2 || i == 3))))
			{
				exclude_nodata_value = PG_GETARG_BOOL(i);
			}
			else if (masked && calltype == BOOLOID && i == 5)
			{
				touched = PG_GETARG_BOOL(i);
			}
			/* sample rate */
			else if (!masked && (calltype == FLOAT4OID || calltype == FLOAT8OID) && (i == 3 || i == 4))
			{
				if (calltype == FLOAT4OID)
					sample = PG_GETARG_FLOAT4(i);
				else
					sample = PG_GETARG_FLOAT8(i);

				/* basic check, 0 <= sample <= 1 */
				if (!(sample >= 0. && sample <= 1.))
				{
					pfree(state);
					if (raster != NULL) {
						rt_raster_destroy(raster);
						PG_FREE_IF_COPY(pgraster, 1);
					}

					elog(
						ERROR,
						"Invalid sample percentage (must be between 0 and 1). Returning NULL"
					);

					PG_RETURN_NULL();
				}
				else if (FLT_EQ(sample, 0.0))
					sample = 1;
			}
			/* unknown arg */
			else {
				pfree(state);
				if (raster != NULL) {
					rt_raster_destroy(raster);
					PG_FREE_IF_COPY(pgraster, 1);
				}

				elog(
					ERROR,
					"RASTER_summaryStats_transfn: Unknown function parameter at index %d",
					i
				);
				PG_RETURN_NULL();
			}
		}
	}
	while (0);

	/* null raster, return */
	if (PG_ARGISNULL(1)) {
		POSTGIS_RT_DEBUG(4, "NULL raster so processing required");
		PG_RETURN_POINTER(state);
	}
	if (masked && PG_ARGISNULL(2))
	{
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 1);
		PG_RETURN_POINTER(state);
	}

	/* inspect number of bands */
	num_bands = rt_raster_get_num_bands(raster);
	if (band_index > num_bands)
	{
		elog(NOTICE, "Raster does not have band at index %d. Skipping raster", band_index);

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 1);

		PG_RETURN_POINTER(state);
	}

	/* get band */
	band = rt_raster_get_band(raster, band_index - 1);
	if (!band) {
		elog(NOTICE, "Cannot find band at index %d. Skipping raster", band_index);

		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 1);

		PG_RETURN_POINTER(state);
	}

	if (masked)
	{
		mask = PG_GETARG_GSERIALIZED_P(2);
		if (clamp_srid(rt_raster_get_srid(raster)) != clamp_srid(gserialized_get_srid(mask)))
		{
			elog(NOTICE, "Geometry provided does not have the same SRID as the raster. Skipping raster");
			PG_FREE_IF_COPY(mask, 2);
			rt_band_destroy(band);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 1);
			PG_RETURN_POINTER(state);
		}
		rtpg_masked_moments(raster, band, mask, exclude_nodata_value, touched, &moments);
		PG_FREE_IF_COPY(mask, 2);
	}
	else
		rt_band_get_coverage_moments(band, exclude_nodata_value, sample, &moments);
	state = rtpg_summarystats_accumulate(state, &moments);

	rt_band_destroy(band);
	rt_raster_destroy(raster);
	PG_FREE_IF_COPY(pgraster, 1);

	POSTGIS_RT_DEBUG(3, "Finished");

	PG_RETURN_POINTER(state);
}

PG_FUNCTION_INFO_V1(RASTER_summaryStats_combinefn);
Datum
RASTER_summaryStats_combinefn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	MemoryContext oldcontext;
	rtpg_summarystats_arg state1 = NULL;
	rtpg_summarystats_arg state2 = NULL;

	if (!AggCheckCallContext(fcinfo, &aggcontext))
	{
		elog(ERROR, "RASTER_summaryStats_combinefn: Cannot be called in a non-aggregate context");
		PG_RETURN_NULL();
	}

	if (PG_ARGISNULL(0) && PG_ARGISNULL(1))
		PG_RETURN_NULL();

	oldcontext = MemoryContextSwitchTo(aggcontext);

	if (!PG_ARGISNULL(0))
		state1 = (rtpg_summarystats_arg)PG_GETARG_POINTER(0);
	if (!PG_ARGISNULL(1))
		state2 = (rtpg_summarystats_arg)PG_GETARG_POINTER(1);

	if (state2)
	{
		if (!state1)
			state1 = rtpg_summarystats_new();
		if (state2->sum_digits)
		{
			rt_coverage_moments src;

			rtpg_summarystats_unpack(state2, &src);
			state1 = rtpg_summarystats_accumulate(state1, &src);
		}
		pfree(state2);
	}

	MemoryContextSwitchTo(oldcontext);

	PG_RETURN_POINTER(state1);
}

PG_FUNCTION_INFO_V1(RASTER_summaryStats_serialfn);
Datum
RASTER_summaryStats_serialfn(PG_FUNCTION_ARGS)
{
	rtpg_summarystats_arg state;
	bytea *result;
	Size size;

	if (!AggCheckCallContext(fcinfo, NULL))
	{
		elog(ERROR, "RASTER_summaryStats_serialfn: Cannot be called in a non-aggregate context");
		PG_RETURN_NULL();
	}

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	state = (rtpg_summarystats_arg)PG_GETARG_POINTER(0);

	size = SUMMARY_SIZE(state->sum_digits + state->square_digits);

	result = palloc(VARHDRSZ + size);
	SET_VARSIZE(result, VARHDRSZ + size);
	memcpy(VARDATA(result), state, size);
	PG_RETURN_BYTEA_P(result);
}

PG_FUNCTION_INFO_V1(RASTER_summaryStats_deserialfn);
Datum
RASTER_summaryStats_deserialfn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	MemoryContext oldcontext;
	bytea *serialized_bytea;
	rtpg_summarystats_arg state;
	struct rtpg_summarystats_arg_t header;
	Size size;

	if (!AggCheckCallContext(fcinfo, &aggcontext))
	{
		elog(ERROR, "RASTER_summaryStats_deserialfn: Cannot be called in a non-aggregate context");
		PG_RETURN_NULL();
	}

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	oldcontext = MemoryContextSwitchTo(aggcontext);

	serialized_bytea = PG_GETARG_BYTEA_P(0);
	size = VARSIZE_ANY_EXHDR(serialized_bytea);
	if (size < SUMMARY_HEADER_SIZE)
		elog(ERROR, "RASTER_summaryStats_deserialfn: Invalid serialized state size");
	memcpy(&header, VARDATA(serialized_bytea), SUMMARY_HEADER_SIZE);
	if (header.low + header.sum_digits > lengthof(((rt_coverage_moments){0}).sum.digits) ||
	    header.square_digits > lengthof(((rt_coverage_moments){0}).squares) ||
	    size != SUMMARY_SIZE(header.sum_digits + header.square_digits))
		elog(ERROR, "RASTER_summaryStats_deserialfn: Invalid serialized digit span");
	state = palloc(size);
	memcpy(state, VARDATA(serialized_bytea), size);
	state->capacity = header.sum_digits + header.square_digits;
	PG_FREE_IF_COPY(serialized_bytea, 0);

	MemoryContextSwitchTo(oldcontext);

	PG_RETURN_POINTER(state);
}

PG_FUNCTION_INFO_V1(RASTER_summaryStats_finalfn);
Datum RASTER_summaryStats_finalfn(PG_FUNCTION_ARGS)
{
	rtpg_summarystats_arg state = NULL;
	rt_coverage_moments moments;

	TupleDesc tupdesc;
	HeapTuple tuple;
	Datum values[VALUES_LENGTH];
	bool nulls[VALUES_LENGTH];
	Datum result;

	POSTGIS_RT_DEBUG(3, "Starting...");

	/* cannot be called directly as this is exclusive aggregate function */
	if (!AggCheckCallContext(fcinfo, NULL)) {
		elog(ERROR, "RASTER_summaryStats_finalfn: Cannot be called in a non-aggregate context");
		PG_RETURN_NULL();
	}

	/* NULL, return null */
	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	state = (rtpg_summarystats_arg) PG_GETARG_POINTER(0);

	if (NULL == state) {
		elog(ERROR, "RASTER_summaryStats_finalfn: Cannot compute coverage summary stats");
		PG_RETURN_NULL();
	}

	/* Build a tuple descriptor for our result type */
	if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE) {
		pfree(state);
		ereport(ERROR, (
			errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			errmsg(
				"function returning record called in context "
				"that cannot accept type record"
			)
		));
	}

	rtpg_validate_summarystats_tupdesc(tupdesc);
	BlessTupleDesc(tupdesc);

	memset(nulls, FALSE, sizeof(bool) * VALUES_LENGTH);

	rtpg_summarystats_unpack(state, &moments);
	values[0] = Int64GetDatum(moments.count);
	if (moments.count > 0)
	{
		values[1] = Float8GetDatum(rt_coverage_sum(&moments));
		values[2] = Float8GetDatum(rt_coverage_mean(&moments));
		values[3] = Float8GetDatum(rt_coverage_stddev(&moments, moments.sampled));
		values[4] = Float8GetDatum(moments.min);
		values[5] = Float8GetDatum(moments.max);
	}
	else {
		nulls[1] = TRUE;
		nulls[2] = TRUE;
		nulls[3] = TRUE;
		nulls[4] = TRUE;
		nulls[5] = TRUE;
	}

	/* build a tuple */
	tuple = heap_form_tuple(tupdesc, values, nulls);

	/* make the tuple into a datum */
	result = HeapTupleGetDatum(tuple);

	/* Leave state intact for window functions (#4770). */
	PG_RETURN_DATUM(result);
}

#undef VALUES_LENGTH
#define VALUES_LENGTH 4

/**
 * Returns histogram for a band
 */
static Datum
rtpg_histogram(FunctionCallInfo fcinfo, bool masked)
{
	const int band_arg = masked ? 2 : 1;
	const int exclude_arg = masked ? 3 : 2;
	const int bins_arg = masked ? 5 : 4;
	FuncCallContext *funcctx;
	TupleDesc tupdesc;

	int i;
	rt_histogram hist;
	rt_histogram hist2;
	int call_cntr;
	int max_calls;

	/* first call of function */
	if (SRF_IS_FIRSTCALL()) {
		MemoryContext oldcontext;

		rt_pgraster *pgraster = NULL;
		rt_raster raster = NULL;
		rt_band band = NULL;
		int32_t bandindex = 1;
		int num_bands = 0;
		bool exclude_nodata_value = TRUE;
		double sample = 0;
		uint32_t bin_count = 0;
		double *bin_width = NULL;
		uint32_t bin_width_count = 0;
		double width = 0;
		bool right = FALSE;
		double min = 0;
		double max = 0;
		rt_bandstats stats = NULL;
		uint32_t count;

		int j;
		int n;

		ArrayType *array;
		Oid etype;
		Datum *e;
		bool *nulls;
		int16 typlen;
		bool typbyval;
		char typalign;

		POSTGIS_RT_DEBUG(3, "RASTER_histogram: Starting");

		/* create a function context for cross-call persistence */
		funcctx = SRF_FIRSTCALL_INIT();

		/* switch to memory context appropriate for multiple function calls */
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);

		/* pgraster is null, return nothing */
		if (PG_ARGISNULL(0) || (masked && PG_ARGISNULL(1)))
		{
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		pgraster = (rt_pgraster *) PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

		raster = rt_raster_deserialize(pgraster, FALSE);
		if (!raster) {
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_histogram: Cannot deserialize raster");
			SRF_RETURN_DONE(funcctx);
		}

		/* band index is 1-based */
		if (!PG_ARGISNULL(band_arg))
			bandindex = PG_GETARG_INT32(band_arg);
		num_bands = rt_raster_get_num_bands(raster);
		if (bandindex < 1 || bandindex > num_bands) {
			elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* exclude_nodata_value flag */
		if (!PG_ARGISNULL(exclude_arg))
			exclude_nodata_value = PG_GETARG_BOOL(exclude_arg);

		/* sample % */
		if (!masked && !PG_ARGISNULL(3))
		{
			sample = PG_GETARG_FLOAT8(3);
			if (sample < 0 || sample > 1) {
				elog(NOTICE, "Invalid sample percentage (must be between 0 and 1). Returning NULL");
				rt_raster_destroy(raster);
				PG_FREE_IF_COPY(pgraster, 0);
				MemoryContextSwitchTo(oldcontext);
				SRF_RETURN_DONE(funcctx);
			}
			else if (FLT_EQ(sample, 0.0))
				sample = 1;
		}
		else
			sample = 1;

		/* bin_count */
		if (!PG_ARGISNULL(bins_arg))
		{
			int32 requested = PG_GETARG_INT32(bins_arg);
			bin_count = requested < 1 ? 0 : requested;
		}

		/* bin_width */
		if (!masked && !PG_ARGISNULL(5))
		{
			array = PG_GETARG_ARRAYTYPE_P(5);
			etype = ARR_ELEMTYPE(array);
			get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

			switch (etype) {
				case FLOAT4OID:
				case FLOAT8OID:
					break;
				default:
					rt_raster_destroy(raster);
					PG_FREE_IF_COPY(pgraster, 0);
					MemoryContextSwitchTo(oldcontext);
					elog(ERROR, "RASTER_histogram: Invalid data type for width");
					SRF_RETURN_DONE(funcctx);
					break;
			}

			deconstruct_array(array, etype, typlen, typbyval, typalign, &e,
				&nulls, &n);

			bin_width = palloc(sizeof(double) * n);
			for (i = 0, j = 0; i < n; i++) {
				if (nulls[i]) continue;

				switch (etype) {
					case FLOAT4OID:
						width = (double) DatumGetFloat4(e[i]);
						break;
					case FLOAT8OID:
						width = (double) DatumGetFloat8(e[i]);
						break;
				}

				if (width < 0 || FLT_EQ(width, 0.0)) {
					elog(NOTICE, "Invalid value for width (must be greater than 0). Returning NULL");
					pfree(bin_width);
					rt_raster_destroy(raster);
					PG_FREE_IF_COPY(pgraster, 0);
					MemoryContextSwitchTo(oldcontext);
					SRF_RETURN_DONE(funcctx);
				}

				bin_width[j] = width;
				POSTGIS_RT_DEBUGF(5, "bin_width[%d] = %f", j, bin_width[j]);
				j++;
			}
			bin_width_count = j;

			if (j < 1) {
				pfree(bin_width);
				bin_width = NULL;
			}
		}

		/* right */
		if (!masked && !PG_ARGISNULL(6))
			right = PG_GETARG_BOOL(6);

		/* min */
		if (!masked && !PG_ARGISNULL(7))
			min = PG_GETARG_FLOAT8(7);

		/* max */
		if (!masked && !PG_ARGISNULL(8))
			max = PG_GETARG_FLOAT8(8);

		/* get band */
		band = rt_raster_get_band(raster, bandindex - 1);
		if (!band) {
			elog(NOTICE, "Cannot find band at index %d. Returning NULL", bandindex);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		stats = rtpg_stats_values(fcinfo, raster, band, exclude_nodata_value, masked, sample);
		rt_band_destroy(band);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		if (masked && (!stats || !stats->count))
		{
			if (stats)
			{
				if (stats->values)
					pfree(stats->values);
				pfree(stats);
			}
			if (bin_width_count)
				pfree(bin_width);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		if (NULL == stats || NULL == stats->values) {
			elog(NOTICE, "Cannot compute summary statistics for band at index %d", bandindex);
			if (stats)
				pfree(stats);
			if (bin_width_count)
				pfree(bin_width);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		else if (stats->count < 1) {
			elog(NOTICE, "Cannot compute histogram for band at index %d as the band has no values", bandindex);
			pfree(stats->values);
			pfree(stats);
			if (bin_width_count)
				pfree(bin_width);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* get histogram */
		hist = rt_band_get_histogram(stats, (uint32_t)bin_count, bin_width, bin_width_count, right, min, max, &count);
		if (bin_width_count) pfree(bin_width);
		pfree(stats->values);
		pfree(stats);
		if (NULL == hist || !count) {
			elog(NOTICE, "Cannot compute histogram for band at index %d", bandindex);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		POSTGIS_RT_DEBUGF(3, "%d bins returned", count);

		/* Store needed information */
		funcctx->user_fctx = hist;

		/* total number of tuples to be returned */
		funcctx->max_calls = count;

		/* Build a tuple descriptor for our result type */
		if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE) {
			ereport(ERROR, (
				errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				errmsg(
					"function returning record called in context "
					"that cannot accept type record"
				)
			));
		}

		BlessTupleDesc(tupdesc);
		funcctx->tuple_desc = tupdesc;

		MemoryContextSwitchTo(oldcontext);
	}

	/* stuff done on every call of the function */
	funcctx = SRF_PERCALL_SETUP();

	call_cntr = funcctx->call_cntr;
	max_calls = funcctx->max_calls;
	tupdesc = funcctx->tuple_desc;
	hist2 = funcctx->user_fctx;

	/* do when there is more left to send */
	if (call_cntr < max_calls) {
		Datum values[VALUES_LENGTH];
		bool nulls[VALUES_LENGTH];
		HeapTuple tuple;
		Datum result;

		POSTGIS_RT_DEBUGF(3, "Result %d", call_cntr);

		memset(nulls, FALSE, sizeof(bool) * VALUES_LENGTH);

		values[0] = Float8GetDatum(hist2[call_cntr].min);
		values[1] = Float8GetDatum(hist2[call_cntr].max);
		values[2] = Int64GetDatum(hist2[call_cntr].count);
		values[3] = Float8GetDatum(hist2[call_cntr].percent);

		/* build a tuple */
		tuple = heap_form_tuple(tupdesc, values, nulls);

		/* make the tuple into a datum */
		result = HeapTupleGetDatum(tuple);

		SRF_RETURN_NEXT(funcctx, result);
	}
	/* do when there is no more left */
	else {
		pfree(hist2);
		SRF_RETURN_DONE(funcctx);
	}
}

PG_FUNCTION_INFO_V1(RASTER_histogram);
Datum
RASTER_histogram(PG_FUNCTION_ARGS)
{ return rtpg_histogram(fcinfo, false); }

PG_FUNCTION_INFO_V1(RASTER_histogramGeom);
Datum
RASTER_histogramGeom(PG_FUNCTION_ARGS)
{ return rtpg_histogram(fcinfo, true); }

#undef VALUES_LENGTH
#define VALUES_LENGTH 2

/**
 * Returns quantiles for a band
 */
PG_FUNCTION_INFO_V1(RASTER_quantile);
Datum RASTER_quantile(PG_FUNCTION_ARGS)
{
	const bool masked = PG_NARGS() == 6;
	const int band_arg = masked ? 2 : 1;
	const int exclude_arg = masked ? 3 : 2;
	const int quantiles_arg = masked ? 5 : 4;
	FuncCallContext *funcctx;
	TupleDesc tupdesc;

	int i;
	rt_quantile quant;
	rt_quantile quant2;
	int call_cntr;
	int max_calls;

	/* first call of function */
	if (SRF_IS_FIRSTCALL()) {
		MemoryContext oldcontext;

		rt_pgraster *pgraster = NULL;
		rt_raster raster = NULL;
		rt_band band = NULL;
		int32_t bandindex = 0;
		int num_bands = 0;
		bool exclude_nodata_value = TRUE;
		double sample = 0;
		double *quantiles = NULL;
		uint32_t quantiles_count = 0;
		double quantile = 0;
		rt_bandstats stats = NULL;
		uint32_t count;

		int j;
		int n;

		ArrayType *array;
		Oid etype;
		Datum *e;
		bool *nulls;
		int16 typlen;
		bool typbyval;
		char typalign;

		/* create a function context for cross-call persistence */
		funcctx = SRF_FIRSTCALL_INIT();

		/* switch to memory context appropriate for multiple function calls */
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);

		/* pgraster is null, return nothing */
		if (PG_ARGISNULL(0) || (masked && PG_ARGISNULL(1)))
		{
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		pgraster = (rt_pgraster *) PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

		raster = rt_raster_deserialize(pgraster, FALSE);
		if (!raster) {
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_quantile: Cannot deserialize raster");
			SRF_RETURN_DONE(funcctx);
		}

		/* band index is 1-based */
		bandindex = PG_ARGISNULL(band_arg) ? 1 : PG_GETARG_INT32(band_arg);
		num_bands = rt_raster_get_num_bands(raster);
		if (bandindex < 1 || bandindex > num_bands) {
			elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* exclude_nodata_value flag */
		if (!PG_ARGISNULL(exclude_arg))
			exclude_nodata_value = PG_GETARG_BOOL(exclude_arg);

		/* sample % */
		if (!masked && !PG_ARGISNULL(3))
		{
			sample = PG_GETARG_FLOAT8(3);
			if (sample < 0 || sample > 1) {
				elog(NOTICE, "Invalid sample percentage (must be between 0 and 1). Returning NULL");
				rt_raster_destroy(raster);
				PG_FREE_IF_COPY(pgraster, 0);
				MemoryContextSwitchTo(oldcontext);
				SRF_RETURN_DONE(funcctx);
			}
			else if (FLT_EQ(sample, 0.0))
				sample = 1;
		}
		else
			sample = 1;

		/* quantiles */
		if (!PG_ARGISNULL(quantiles_arg))
		{
			array = PG_GETARG_ARRAYTYPE_P(quantiles_arg);
			etype = ARR_ELEMTYPE(array);
			get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

			switch (etype) {
				case FLOAT4OID:
				case FLOAT8OID:
					break;
				default:
					rt_raster_destroy(raster);
					PG_FREE_IF_COPY(pgraster, 0);
					MemoryContextSwitchTo(oldcontext);
					elog(ERROR, "RASTER_quantile: Invalid data type for quantiles");
					SRF_RETURN_DONE(funcctx);
					break;
			}

			deconstruct_array(array, etype, typlen, typbyval, typalign, &e,
				&nulls, &n);

			quantiles = palloc(sizeof(double) * n);
			for (i = 0, j = 0; i < n; i++) {
				if (nulls[i]) continue;

				switch (etype) {
					case FLOAT4OID:
						quantile = (double) DatumGetFloat4(e[i]);
						break;
					case FLOAT8OID:
						quantile = (double) DatumGetFloat8(e[i]);
						break;
				}

				if (quantile < 0 || quantile > 1) {
					elog(NOTICE, "Invalid value for quantile (must be between 0 and 1). Returning NULL");
					pfree(quantiles);
					rt_raster_destroy(raster);
					PG_FREE_IF_COPY(pgraster, 0);
					MemoryContextSwitchTo(oldcontext);
					SRF_RETURN_DONE(funcctx);
				}

				quantiles[j] = quantile;
				POSTGIS_RT_DEBUGF(5, "quantiles[%d] = %f", j, quantiles[j]);
				j++;
			}
			quantiles_count = j;

			if (j < 1) {
				pfree(quantiles);
				quantiles = NULL;
			}
		}

		/* get band */
		band = rt_raster_get_band(raster, bandindex - 1);
		if (!band) {
			elog(NOTICE, "Cannot find band at index %d. Returning NULL", bandindex);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		stats = rtpg_stats_values(fcinfo, raster, band, exclude_nodata_value, masked, sample);
		rt_band_destroy(band);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		if (masked && (!stats || !stats->count))
		{
			if (stats)
			{
				if (stats->values)
					pfree(stats->values);
				pfree(stats);
			}
			if (quantiles_count)
				pfree(quantiles);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		if (NULL == stats || NULL == stats->values) {
			elog(NOTICE, "Cannot retrieve summary statistics for band at index %d", bandindex);
			if (stats)
				pfree(stats);
			if (quantiles_count)
				pfree(quantiles);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		else if (stats->count < 1) {
			elog(NOTICE, "Cannot compute quantiles for band at index %d as the band has no values", bandindex);
			pfree(stats->values);
			pfree(stats);
			if (quantiles_count)
				pfree(quantiles);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* get quantiles */
		quant = rt_band_get_quantiles(stats, quantiles, quantiles_count, &count);
		if (quantiles_count) pfree(quantiles);
		pfree(stats->values);
		pfree(stats);
		if (NULL == quant || !count) {
			elog(NOTICE, "Cannot compute quantiles for band at index %d", bandindex);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		POSTGIS_RT_DEBUGF(3, "%d quantiles returned", count);

		/* Store needed information */
		funcctx->user_fctx = quant;

		/* total number of tuples to be returned */
		funcctx->max_calls = count;

		/* Build a tuple descriptor for our result type */
		if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE) {
			ereport(ERROR, (
				errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				errmsg(
					"function returning record called in context "
					"that cannot accept type record"
				)
			));
		}

		BlessTupleDesc(tupdesc);
		funcctx->tuple_desc = tupdesc;

		MemoryContextSwitchTo(oldcontext);
	}

	/* stuff done on every call of the function */
	funcctx = SRF_PERCALL_SETUP();

	call_cntr = funcctx->call_cntr;
	max_calls = funcctx->max_calls;
	tupdesc = funcctx->tuple_desc;
	quant2 = funcctx->user_fctx;

	/* do when there is more left to send */
	if (call_cntr < max_calls) {
		Datum values[VALUES_LENGTH];
		bool nulls[VALUES_LENGTH];
		HeapTuple tuple;
		Datum result;

		POSTGIS_RT_DEBUGF(3, "Result %d", call_cntr);

		memset(nulls, FALSE, sizeof(bool) * VALUES_LENGTH);

		values[0] = Float8GetDatum(quant2[call_cntr].quantile);
		values[1] = Float8GetDatum(quant2[call_cntr].value);

		/* build a tuple */
		tuple = heap_form_tuple(tupdesc, values, nulls);

		/* make the tuple into a datum */
		result = HeapTupleGetDatum(tuple);

		SRF_RETURN_NEXT(funcctx, result);
	}
	/* do when there is no more left */
	else {
		pfree(quant2);
		SRF_RETURN_DONE(funcctx);
	}
}

#undef VALUES_LENGTH
#define VALUES_LENGTH 3

/* get counts of values */
PG_FUNCTION_INFO_V1(RASTER_valueCount);
Datum RASTER_valueCount(PG_FUNCTION_ARGS) {
	const bool masked = PG_NARGS() == 7;
	const int band_arg = masked ? 2 : 1;
	const int exclude_arg = masked ? 3 : 2;
	const int values_arg = masked ? 5 : 3;
	const int round_arg = masked ? 6 : 4;
	FuncCallContext *funcctx;
	TupleDesc tupdesc;

	int i;
	rt_valuecount vcnts;
	rt_valuecount vcnts2;
	int call_cntr;
	int max_calls;

	/* first call of function */
	if (SRF_IS_FIRSTCALL()) {
		MemoryContext oldcontext;

		rt_pgraster *pgraster = NULL;
		rt_raster raster = NULL;
		rt_band band = NULL;
		int32_t bandindex = 0;
		int num_bands = 0;
		bool exclude_nodata_value = TRUE;
		double *search_values = NULL;
		uint32_t search_values_count = 0;
		double roundto = 0;
		uint32_t count = 0;

		int j;
		int n;

		ArrayType *array;
		Oid etype;
		Datum *e;
		bool *nulls;
		int16 typlen;
		bool typbyval;
		char typalign;

		/* create a function context for cross-call persistence */
		funcctx = SRF_FIRSTCALL_INIT();

		/* switch to memory context appropriate for multiple function calls */
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);

		/* pgraster is null, return nothing */
		if (PG_ARGISNULL(0) || (masked && PG_ARGISNULL(1)))
		{
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		pgraster = (rt_pgraster *) PG_DETOAST_DATUM(PG_GETARG_DATUM(0));

		raster = rt_raster_deserialize(pgraster, FALSE);
		if (!raster) {
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_valueCount: Cannot deserialize raster");
			SRF_RETURN_DONE(funcctx);
		}

		/* band index is 1-based */
		bandindex = PG_ARGISNULL(band_arg) ? 1 : PG_GETARG_INT32(band_arg);
		num_bands = rt_raster_get_num_bands(raster);
		if (bandindex < 1 || bandindex > num_bands) {
			elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		/* exclude_nodata_value flag */
		if (!PG_ARGISNULL(exclude_arg))
			exclude_nodata_value = PG_GETARG_BOOL(exclude_arg);

		/* search values */
		if (!PG_ARGISNULL(values_arg))
		{
			array = PG_GETARG_ARRAYTYPE_P(values_arg);
			etype = ARR_ELEMTYPE(array);
			get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

			switch (etype) {
				case FLOAT4OID:
				case FLOAT8OID:
					break;
				default:
					rt_raster_destroy(raster);
					PG_FREE_IF_COPY(pgraster, 0);
					MemoryContextSwitchTo(oldcontext);
					elog(ERROR, "RASTER_valueCount: Invalid data type for values");
					SRF_RETURN_DONE(funcctx);
					break;
			}

			deconstruct_array(array, etype, typlen, typbyval, typalign, &e,
				&nulls, &n);

			search_values = palloc(sizeof(double) * n);
			for (i = 0, j = 0; i < n; i++) {
				if (nulls[i]) continue;

				switch (etype) {
					case FLOAT4OID:
						search_values[j] = (double) DatumGetFloat4(e[i]);
						break;
					case FLOAT8OID:
						search_values[j] = (double) DatumGetFloat8(e[i]);
						break;
				}

				POSTGIS_RT_DEBUGF(5, "search_values[%d] = %f", j, search_values[j]);
				j++;
			}
			search_values_count = j;

			if (j < 1) {
				pfree(search_values);
				search_values = NULL;
			}
		}

		/* roundto */
		if (!PG_ARGISNULL(round_arg))
		{
			roundto = PG_GETARG_FLOAT8(round_arg);
			if (roundto < 0.) roundto = 0;
		}

		/* get band */
		band = rt_raster_get_band(raster, bandindex - 1);
		if (!band) {
			elog(NOTICE, "Cannot find band at index %d. Returning NULL", bandindex);
			if (search_values_count)
				pfree(search_values);
			rt_raster_destroy(raster);
			PG_FREE_IF_COPY(pgraster, 0);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		if (masked)
		{
			GSERIALIZED *gser = rtpg_stats_geometry(fcinfo, raster);
			rt_band_selection selection;
			rt_raster mask = NULL;

			vcnts = NULL;
			if (gser)
			{
				mask = rtpg_stats_mask(raster, gser, !PG_ARGISNULL(4) && PG_GETARG_BOOL(4), &selection);
				PG_FREE_IF_COPY(gser, 1);
			}
			if (mask)
			{
				vcnts = rt_band_get_masked_value_count(band,
								       exclude_nodata_value,
								       search_values,
								       search_values_count,
								       roundto,
								       NULL,
								       &count,
								       &selection);
				rt_band_destroy(selection.band);
				rt_raster_destroy(mask);
			}
		}
		else
			vcnts = rt_band_get_value_count(
			    band, exclude_nodata_value, search_values, search_values_count, roundto, NULL, &count);
		if (search_values_count)
			pfree(search_values);
		rt_band_destroy(band);
		rt_raster_destroy(raster);
		PG_FREE_IF_COPY(pgraster, 0);
		if (NULL == vcnts || !count) {
			if (!masked)
				elog(NOTICE, "Cannot count the values for band at index %d", bandindex);
			if (vcnts)
				pfree(vcnts);
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}

		POSTGIS_RT_DEBUGF(3, "%d value counts returned", count);

		/* Store needed information */
		funcctx->user_fctx = vcnts;

		/* total number of tuples to be returned */
		funcctx->max_calls = count;

		/* Build a tuple descriptor for our result type */
		if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE) {
			ereport(ERROR, (
				errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				errmsg(
					"function returning record called in context "
					"that cannot accept type record"
				)
			));
		}

		BlessTupleDesc(tupdesc);
		funcctx->tuple_desc = tupdesc;

		MemoryContextSwitchTo(oldcontext);
	}

	/* stuff done on every call of the function */
	funcctx = SRF_PERCALL_SETUP();

	call_cntr = funcctx->call_cntr;
	max_calls = funcctx->max_calls;
	tupdesc = funcctx->tuple_desc;
	vcnts2 = funcctx->user_fctx;

	/* do when there is more left to send */
	if (call_cntr < max_calls) {
		Datum values[VALUES_LENGTH];
		bool nulls[VALUES_LENGTH];
		HeapTuple tuple;
		Datum result;

		POSTGIS_RT_DEBUGF(3, "Result %d", call_cntr);

		memset(nulls, FALSE, sizeof(bool) * VALUES_LENGTH);

		values[0] = Float8GetDatum(vcnts2[call_cntr].value);
		values[1] = UInt32GetDatum(vcnts2[call_cntr].count);
		values[2] = Float8GetDatum(vcnts2[call_cntr].percent);

		/* build a tuple */
		tuple = heap_form_tuple(tupdesc, values, nulls);

		/* make the tuple into a datum */
		result = HeapTupleGetDatum(tuple);

		SRF_RETURN_NEXT(funcctx, result);
	}
	/* do when there is no more left */
	else {
		pfree(vcnts2);
		SRF_RETURN_DONE(funcctx);
	}
}

/* get counts of values for a coverage */
PG_FUNCTION_INFO_V1(RASTER_valueCountCoverage);
Datum RASTER_valueCountCoverage(PG_FUNCTION_ARGS) {
	FuncCallContext *funcctx;
	TupleDesc tupdesc;

	uint32_t i;
	uint64_t covcount = 0;
	uint64_t covtotal = 0;
	rt_valuecount covvcnts = NULL;
	rt_valuecount covvcnts2;
	int call_cntr;
	int max_calls;

	POSTGIS_RT_DEBUG(3, "RASTER_valueCountCoverage: Starting");

	/* first call of function */
	if (SRF_IS_FIRSTCALL()) {
		MemoryContext oldcontext;

		text *tablenametext = NULL;
		char *tablename = NULL;
		text *colnametext = NULL;
		char *colname = NULL;
		int32_t bandindex = 1;
		bool exclude_nodata_value = TRUE;
		double *search_values = NULL;
		uint32_t search_values_count = 0;
		double roundto = 0;

		int len = 0;
		char *sql = NULL;
		int spi_result;
		Portal portal;
		HeapTuple tuple;
		Datum datum;
		bool isNull = FALSE;
		rt_pgraster *pgraster = NULL;
		rt_raster raster = NULL;
		rt_band band = NULL;
		int num_bands = 0;
		uint32_t count;
		uint32_t total;
		rt_valuecount vcnts = NULL;
		int exists = 0;

		uint32_t j;
		int n;
		Oid raster_type_oid;

		ArrayType *array;
		Oid etype;
		Datum *e;
		bool *nulls;
		int16 typlen;
		bool typbyval;
		char typalign;

		/* create a function context for cross-call persistence */
		funcctx = SRF_FIRSTCALL_INIT();

		/* switch to memory context appropriate for multiple function calls */
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);

		/* tablename is null, return null */
		if (PG_ARGISNULL(0)) {
			elog(NOTICE, "Table name must be provided");
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		tablenametext = PG_GETARG_TEXT_P(0);
		tablename = text_to_cstring(tablenametext);
		if (!strlen(tablename)) {
			elog(NOTICE, "Table name must be provided");
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		POSTGIS_RT_DEBUGF(3, "tablename = %s", tablename);

		/* column name is null, return null */
		if (PG_ARGISNULL(1)) {
			elog(NOTICE, "Column name must be provided");
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		colnametext = PG_GETARG_TEXT_P(1);
		colname = text_to_cstring(colnametext);
		if (!strlen(colname)) {
			elog(NOTICE, "Column name must be provided");
			MemoryContextSwitchTo(oldcontext);
			SRF_RETURN_DONE(funcctx);
		}
		POSTGIS_RT_DEBUGF(3, "colname = %s", colname);

		/* band index is 1-based */
		if (!PG_ARGISNULL(2))
			bandindex = PG_GETARG_INT32(2);

		/* exclude_nodata_value flag */
		if (!PG_ARGISNULL(3))
			exclude_nodata_value = PG_GETARG_BOOL(3);

		/* search values */
		if (!PG_ARGISNULL(4)) {
			array = PG_GETARG_ARRAYTYPE_P(4);
			etype = ARR_ELEMTYPE(array);
			get_typlenbyvalalign(etype, &typlen, &typbyval, &typalign);

			switch (etype) {
				case FLOAT4OID:
				case FLOAT8OID:
					break;
				default:
					MemoryContextSwitchTo(oldcontext);
					elog(ERROR, "RASTER_valueCountCoverage: Invalid data type for values");
					SRF_RETURN_DONE(funcctx);
					break;
			}

			deconstruct_array(array, etype, typlen, typbyval, typalign, &e,
				&nulls, &n);

			search_values = palloc(sizeof(double) * n);
			for (i = 0, j = 0; i < (uint32_t) n; i++) {
				if (nulls[i]) continue;

				switch (etype) {
					case FLOAT4OID:
						search_values[j] = (double) DatumGetFloat4(e[i]);
						break;
					case FLOAT8OID:
						search_values[j] = (double) DatumGetFloat8(e[i]);
						break;
				}

				POSTGIS_RT_DEBUGF(5, "search_values[%d] = %f", j, search_values[j]);
				j++;
			}
			search_values_count = j;

			if (j < 1) {
				pfree(search_values);
				search_values = NULL;
			}
		}

		/* roundto */
		if (!PG_ARGISNULL(5)) {
			roundto = PG_GETARG_FLOAT8(5);
			if (roundto < 0.) roundto = 0;
		}

		/* Resolve the raster type in the function's schema. */
		raster_type_oid = GetSysCacheOid2(TYPENAMENSP,
						  Anum_pg_type_oid,
						  PointerGetDatum("raster"),
						  ObjectIdGetDatum(get_func_namespace(fcinfo->flinfo->fn_oid)));
		if (!OidIsValid(raster_type_oid))
			elog(ERROR, "RASTER_valueCountCoverage: raster type is not installed");

		/* iterate through rasters of coverage */
		/* connect to database */
		spi_result = SPI_connect();
		if (spi_result != SPI_OK_CONNECT) {

			if (search_values_count) pfree(search_values);

			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_valueCountCoverage: Cannot connect to database using SPI");
			SRF_RETURN_DONE(funcctx);
		}

		/* create sql */
		len = sizeof(char) * (strlen("SELECT \"\" FROM \"\" WHERE \"\" IS NOT NULL") + (strlen(colname) * 2) + strlen(tablename) + 1);
		sql = (char *) palloc(len);
		if (NULL == sql) {

			if (SPI_tuptable) SPI_freetuptable(SPI_tuptable);
			SPI_finish();

			if (search_values_count) pfree(search_values);

			MemoryContextSwitchTo(oldcontext);
			elog(ERROR, "RASTER_valueCountCoverage: Cannot allocate memory for sql");
			SRF_RETURN_DONE(funcctx);
		}

		/* get cursor */
		snprintf(sql, len, "SELECT \"%s\" FROM \"%s\" WHERE \"%s\" IS NOT NULL", colname, tablename, colname);
		POSTGIS_RT_DEBUGF(3, "RASTER_valueCountCoverage: %s", sql);
		portal = SPI_cursor_open_with_args(
			"coverage",
			sql,
			0, NULL,
			NULL, NULL,
			TRUE, 0
		);
		pfree(sql);

		/* process resultset */
		SPI_cursor_fetch(portal, TRUE, 1);
		while (SPI_processed == 1 && SPI_tuptable != NULL) {
			bool band_isnodata = false;
			tupdesc = SPI_tuptable->tupdesc;
			if (getBaseType(SPI_gettypeid(tupdesc, 1)) != raster_type_oid)
			{
				SPI_freetuptable(SPI_tuptable);
				SPI_cursor_close(portal);
				SPI_finish();
				if (NULL != covvcnts)
					pfree(covvcnts);
				if (search_values_count)
					pfree(search_values);
				MemoryContextSwitchTo(oldcontext);
				elog(ERROR, "RASTER_valueCountCoverage: Column %s is not of type raster", colname);
				SRF_RETURN_DONE(funcctx);
			}
			tuple = SPI_tuptable->vals[0];

			datum = SPI_getbinval(tuple, tupdesc, 1, &isNull);
			if (SPI_result == SPI_ERROR_NOATTRIBUTE) {

				SPI_freetuptable(SPI_tuptable);
				SPI_cursor_close(portal);
				SPI_finish();

				if (NULL != covvcnts) pfree(covvcnts);
				if (search_values_count) pfree(search_values);

				MemoryContextSwitchTo(oldcontext);
				elog(ERROR, "RASTER_valueCountCoverage: Cannot get raster of coverage");
				SRF_RETURN_DONE(funcctx);
			}
			else if (isNull) {
				SPI_cursor_fetch(portal, TRUE, 1);
				continue;
			}

			pgraster = (rt_pgraster *) PG_DETOAST_DATUM(datum);

			raster = rt_raster_deserialize(pgraster, FALSE);
			if (!raster) {

				SPI_freetuptable(SPI_tuptable);
				SPI_cursor_close(portal);
				SPI_finish();

				if (NULL != covvcnts) pfree(covvcnts);
				if (search_values_count) pfree(search_values);

				MemoryContextSwitchTo(oldcontext);
				elog(ERROR, "RASTER_valueCountCoverage: Cannot deserialize raster");
				SRF_RETURN_DONE(funcctx);
			}

			/* Skip zero-area/empty tiles before band lookup so bandless empties
			 * do not discard valid tiles in the coverage. */
			if (rt_raster_is_empty(raster))
			{
				rt_raster_destroy(raster);
				SPI_cursor_fetch(portal, TRUE, 1);
				continue;
			}

			/* inspect number of bands*/
			num_bands = rt_raster_get_num_bands(raster);
			if (bandindex < 1 || bandindex > num_bands) {
				elog(NOTICE, "Invalid band index (must use 1-based). Returning NULL");

				rt_raster_destroy(raster);

				SPI_freetuptable(SPI_tuptable);
				SPI_cursor_close(portal);
				SPI_finish();

				if (NULL != covvcnts) pfree(covvcnts);
				if (search_values_count) pfree(search_values);

				MemoryContextSwitchTo(oldcontext);
				SRF_RETURN_DONE(funcctx);
			}

			/* get band */
			band = rt_raster_get_band(raster, bandindex - 1);
			if (!band) {
				elog(NOTICE, "Cannot find band at index %d. Returning NULL", bandindex);

				rt_raster_destroy(raster);

				SPI_freetuptable(SPI_tuptable);
				SPI_cursor_close(portal);
				SPI_finish();

				if (NULL != covvcnts) pfree(covvcnts);
				if (search_values_count) pfree(search_values);

				MemoryContextSwitchTo(oldcontext);
				SRF_RETURN_DONE(funcctx);
			}

			/* get counts of values */
			band_isnodata = rt_band_get_isnodata_flag(band);
			vcnts = rt_band_get_value_count(band, (int) exclude_nodata_value, search_values, search_values_count, roundto, &total, &count);
			rt_band_destroy(band);
			rt_raster_destroy(raster);
			if (NULL == vcnts || !count) {
				if (total == 0 && !band_isnodata)
				{
					/* Unflagged empty/all-NODATA tile contributes no samples; keep other tiles. */
					SPI_cursor_fetch(portal, TRUE, 1);
					continue;
				}
				elog(NOTICE, "Cannot count the values for band at index %d", bandindex);

				SPI_freetuptable(SPI_tuptable);
				SPI_cursor_close(portal);
				SPI_finish();

				if (NULL != covvcnts) pfree(covvcnts);
				if (search_values_count) pfree(search_values);

				MemoryContextSwitchTo(oldcontext);
				SRF_RETURN_DONE(funcctx);
			}

			POSTGIS_RT_DEBUGF(3, "%d value counts returned", count);

			if (NULL == covvcnts) {
				covvcnts = (rt_valuecount) SPI_palloc(sizeof(struct rt_valuecount_t) * count);
				if (NULL == covvcnts) {

					SPI_freetuptable(SPI_tuptable);
					SPI_cursor_close(portal);
					SPI_finish();

					if (search_values_count) pfree(search_values);

					MemoryContextSwitchTo(oldcontext);
					elog(ERROR, "RASTER_valueCountCoverage: Cannot allocate memory for value counts of coverage");
					SRF_RETURN_DONE(funcctx);
				}

				for (i = 0; i < count; i++) {
					covvcnts[i].value = vcnts[i].value;
					covvcnts[i].count = vcnts[i].count;
					covvcnts[i].percent = -1;
				}

				covcount = count;
			}
			else {
				for (i = 0; i < count; i++) {
					exists = 0;

					for (j = 0; j < covcount; j++) {
						if (FLT_EQ(vcnts[i].value, covvcnts[j].value)) {
							exists = 1;
							break;
						}
					}

					if (exists) {
						covvcnts[j].count += vcnts[i].count;
					}
					else {
						covcount++;
						covvcnts = SPI_repalloc(covvcnts, sizeof(struct rt_valuecount_t) * covcount);
						if (!covvcnts) {
							SPI_freetuptable(SPI_tuptable);
							SPI_cursor_close(portal);
							SPI_finish();

							if (search_values_count) pfree(search_values);

							MemoryContextSwitchTo(oldcontext);
							elog(ERROR, "RASTER_valueCountCoverage: Cannot change allocated memory for value counts of coverage");
							SRF_RETURN_DONE(funcctx);
						}

						covvcnts[covcount - 1].value = vcnts[i].value;
						covvcnts[covcount - 1].count = vcnts[i].count;
						covvcnts[covcount - 1].percent = -1;
					}
				}
			}

			covtotal += total;

			pfree(vcnts);

			/* next record */
			SPI_cursor_fetch(portal, TRUE, 1);
		}

		if (SPI_tuptable) SPI_freetuptable(SPI_tuptable);
		SPI_cursor_close(portal);
		SPI_finish();

		if (search_values_count) pfree(search_values);

		/* compute percentages */
		for (i = 0; i < covcount; i++) {
			covvcnts[i].percent = (double) covvcnts[i].count / covtotal;
		}

		/* Store needed information */
		funcctx->user_fctx = covvcnts;

		/* total number of tuples to be returned */
		funcctx->max_calls = covcount;

		/* Build a tuple descriptor for our result type */
		if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE) {
			ereport(ERROR, (
				errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				errmsg(
					"function returning record called in context "
					"that cannot accept type record"
				)
			));
		}

		BlessTupleDesc(tupdesc);
		funcctx->tuple_desc = tupdesc;

		MemoryContextSwitchTo(oldcontext);
	}

	/* stuff done on every call of the function */
	funcctx = SRF_PERCALL_SETUP();

	call_cntr = funcctx->call_cntr;
	max_calls = funcctx->max_calls;
	tupdesc = funcctx->tuple_desc;
	covvcnts2 = funcctx->user_fctx;

	/* do when there is more left to send */
	if (call_cntr < max_calls) {
		Datum values[VALUES_LENGTH];
		bool nulls[VALUES_LENGTH];
		HeapTuple tuple;
		Datum result;

		POSTGIS_RT_DEBUGF(3, "Result %d", call_cntr);

		memset(nulls, FALSE, sizeof(bool) * VALUES_LENGTH);

		values[0] = Float8GetDatum(covvcnts2[call_cntr].value);
		values[1] = UInt32GetDatum(covvcnts2[call_cntr].count);
		values[2] = Float8GetDatum(covvcnts2[call_cntr].percent);

		/* build a tuple */
		tuple = heap_form_tuple(tupdesc, values, nulls);

		/* make the tuple into a datum */
		result = HeapTupleGetDatum(tuple);

		SRF_RETURN_NEXT(funcctx, result);
	}
	/* do when there is no more left */
	else {
		if (covvcnts2) pfree(covvcnts2);
		SRF_RETURN_DONE(funcctx);
	}
}

typedef enum
{
	RT_BLOCK_SUM,
	RT_BLOCK_COUNT,
	RT_BLOCK_MEAN,
	RT_BLOCK_MAX,
	RT_BLOCK_MIN,
	RT_BLOCK_MEDIAN
} rtpg_block_operation;

static rtpg_block_operation
rtpg_block_parse_operation(text *argument)
{
	static const char *const names[] = {"sum", "count", "mean", "max", "min", "median"};
	char *name = text_to_cstring(argument);

	for (size_t i = 0; i < lengthof(names); i++)
	{
		if (pg_strcasecmp(name, names[i]) == 0)
		{
			pfree(name);
			return (rtpg_block_operation)i;
		}
	}

	ereport(ERROR, (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("Unknown raster block statistic: %s", name)));
	pg_unreachable();
}

static int
rtpg_block_compare(const void *a, const void *b)
{ return float8_cmp_internal(*(const double *)a, *(const double *)b); }

/* Average without overflowing when both inputs are large and have the same sign. */
static double
rtpg_block_midpoint(double a, double b)
{
	if (fabs(a) <= DBL_MAX / 2 && fabs(b) <= DBL_MAX / 2)
		return (a + b) / 2;
	return a / 2 + b / 2;
}

static double
rtpg_block_value(rt_band band, int x0, int y0, int x1, int y1, rtpg_block_operation operation, double *median)
{
	size_t count = 0;
	double extreme = 0;
	long double sum = 0;
	long double correction = 0;
	double scale = 0;

	for (int y = y0; y < y1; y++)
	{
		CHECK_FOR_INTERRUPTS();
		for (int x = x0; x < x1; x++)
		{
			double value;
			bool isnodata;

			if (!rt_band_get_pixel(band, x, y, &value, &isnodata))
				elog(ERROR, "Could not read source pixel for ST_BlockReduce");
			if (isnodata)
				continue;

			switch (operation)
			{
			case RT_BLOCK_SUM:
			case RT_BLOCK_MEAN:
				/*
				 * Some platforms use double for long double. Sum in units of
				 * the largest magnitude so partial sums cannot overflow.
				 * Keep Neumaier's correction in the same units across rescaling.
				 */
				if (!isfinite(value) || !isfinite(sum))
					sum += value;
				else if (value != 0)
				{
					double magnitude = fabs(value);
					long double scaled, next;

					if (magnitude > scale)
					{
						long double ratio = (long double)scale / magnitude;
						sum *= ratio;
						correction *= ratio;
						scale = magnitude;
					}
					scaled = (long double)value / scale;
					next = sum + scaled;
					if (fabsl(sum) >= fabsl(scaled))
						correction += (sum - next) + scaled;
					else
						correction += (scaled - next) + sum;
					sum = next;
				}
				if (sum == 0 && correction == 0)
					scale = 0;
				else if (scale > 0 && isfinite(sum) && isfinite(correction))
				{
					long double mag =
					    fabsl(sum) >= fabsl(correction) ? fabsl(sum) : fabsl(correction);
					if (mag > 0 && mag < 0.25L)
					{
						int exp, scale_exp, min_exp;

						frexpl(mag, &exp);
						frexp(scale, &scale_exp);
						min_exp = DBL_MIN_EXP - scale_exp;
						if (exp < min_exp)
							exp = min_exp;
						if (exp < 0)
						{
							sum = ldexpl(sum, -exp);
							correction = ldexpl(correction, -exp);
							scale = ldexp(scale, exp);
						}
					}
				}
				break;
			case RT_BLOCK_MAX:
				if (!count || float8_cmp_internal(value, extreme) > 0)
					extreme = value;
				break;
			case RT_BLOCK_MIN:
				if (!count || float8_cmp_internal(value, extreme) < 0)
					extreme = value;
				break;
			case RT_BLOCK_MEDIAN:
				median[count] = value;
				break;
			case RT_BLOCK_COUNT:
				break;
			}
			count++;
		}
	}

	if (!count && operation != RT_BLOCK_COUNT)
		return get_float8_nan();

	switch (operation)
	{
	case RT_BLOCK_SUM:
		return isfinite(sum) ? (double)((sum + correction) * scale) : (double)sum;
	case RT_BLOCK_MEAN:
		return isfinite(sum) ? (double)(((sum + correction) / count) * scale) : (double)sum;
	case RT_BLOCK_MIN:
	case RT_BLOCK_MAX:
		return extreme;
	case RT_BLOCK_MEDIAN:
		qsort(median, count, sizeof(*median), rtpg_block_compare);
		if (count % 2)
			return median[count / 2];
		return rtpg_block_midpoint(median[count / 2 - 1], median[count / 2]);
	case RT_BLOCK_COUNT:
		return (double)count;
	}
	pg_unreachable();
}

PG_FUNCTION_INFO_V1(RASTER_blockReduce);
Datum
RASTER_blockReduce(PG_FUNCTION_ARGS)
{
	int block_width = PG_GETARG_INT32(1);
	int block_height = PG_GETARG_INT32(2);
	rtpg_block_operation operation = rtpg_block_parse_operation(PG_GETARG_TEXT_PP(3));
	rt_pgraster *input, *output;
	rt_raster source, result;
	int width, height, output_width, output_height;
	int bands;
	bool count_only = operation == RT_BLOCK_COUNT;
	double nodata = get_float8_nan();
	double *median = NULL;
	double gt[6];

	if (block_width <= 0 || block_height <= 0)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("Raster block dimensions must be positive")));

	input = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	source = rt_raster_deserialize(input, FALSE);
	if (!source)
		elog(ERROR, "Could not deserialize raster for ST_BlockReduce");
	width = rt_raster_get_width(source);
	height = rt_raster_get_height(source);
	bands = rt_raster_get_num_bands(source);

	output_width = width ? 1 + (width - 1) / block_width : 0;
	output_height = height ? 1 + (height - 1) / block_height : 0;
	result = rt_raster_new(output_width, output_height);
	if (!result)
		elog(ERROR, "Could not create output raster for ST_BlockReduce");

	rt_raster_set_srid(result, rt_raster_get_srid(source));
	rt_raster_get_geotransform_matrix(source, gt);
	gt[1] *= block_width;
	gt[4] *= block_width;
	gt[2] *= block_height;
	gt[5] *= block_height;
	if (!isfinite(gt[1]) || !isfinite(gt[4]) || !isfinite(gt[2]) || !isfinite(gt[5]))
		ereport(ERROR,
			(errcode(ERRCODE_NUMERIC_VALUE_OUT_OF_RANGE), errmsg("Raster block scale is out of range")));
	rt_raster_set_geotransform_matrix(result, gt);

	if (operation == RT_BLOCK_MEDIAN && bands && width && height)
	{
		size_t bytes;
		size_t cells = (size_t)Min(block_width, width) * Min(block_height, height);

		if (!rt_util_size_mul(cells, sizeof(*median), &bytes) || !AllocSizeIsValid(bytes))
			ereport(
			    ERROR,
			    (errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED), errmsg("Raster block is too large for median")));
		median = palloc(bytes);
	}

	for (int i = 0; i < bands; i++)
	{
		rt_band in_band = rt_raster_get_band(source, i);
		rt_band out_band;

		if (rt_raster_generate_new_band(result,
						count_only ? PT_32BUI : PT_64BF,
						count_only ? 0 : nodata,
						!count_only,
						count_only ? 0 : nodata,
						i) < 0)
			elog(ERROR, "Could not create output band for ST_BlockReduce");
		out_band = rt_raster_get_band(result, i);
		if (!rt_band_get_isnodata_flag(in_band))
		{
			for (int y = 0; y < output_height; y++)
			{
				for (int x = 0; x < output_width; x++)
				{
					int x0 = x * block_width;
					int y0 = y * block_height;
					int x1 = x0 + Min(block_width, width - x0);
					int y1 = y0 + Min(block_height, height - y0);
					double value = rtpg_block_value(in_band, x0, y0, x1, y1, operation, median);

					if (!rt_band_set_pixel(out_band, x, y, value, NULL))
						elog(ERROR, "Could not write output pixel for ST_BlockReduce");
				}
			}
		}
		rt_band_destroy(in_band);
	}

	if (median)
		pfree(median);
	output = rt_raster_serialize(result);
	for (int i = 0; i < bands; i++)
		rt_band_destroy(rt_raster_get_band(result, i));
	rt_raster_destroy(result);
	rt_raster_destroy(source);
	PG_FREE_IF_COPY(input, 0);
	if (!output)
		elog(ERROR, "Could not serialize raster for ST_BlockReduce");

	SET_VARSIZE(output, output->size);
	PG_RETURN_POINTER(output);
}
