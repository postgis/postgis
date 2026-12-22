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
 *
 **********************************************************************/

#include "postgres.h"
#include "funcapi.h"
#include "access/htup_details.h"
#include "datatype/timestamp.h"
#include "utils/timestamp.h"

#include <math.h>
#include <stdbool.h>

#include "../postgis_config.h"
#include "liblwgeom.h"
#include "lwgeom_pg.h"
#include "lwgeom_transform.h"
#include "geography.h"

Datum LWGEOM_sun_position(PG_FUNCTION_ARGS);
Datum geography_sun_position(PG_FUNCTION_ARGS);
Datum LWGEOM_moon_position(PG_FUNCTION_ARGS);
Datum geography_moon_position(PG_FUNCTION_ARGS);

#if POSTGIS_PROJ_VERSION >= 80100

static double
astro_timestamptz_to_unix_sec(TimestampTz ts, const char *fn_name)
{
	if (TIMESTAMP_NOT_FINITE(ts))
		elog(ERROR, "%s: timestamp cannot be infinite", fn_name);
	return (double)ts / 1e6 + (double)((POSTGRES_EPOCH_JDATE - UNIX_EPOCH_JDATE) * SECS_PER_DAY);
}

static Datum
astro_tuple_result(FunctionCallInfo fcinfo, const char *fn_name, int ncols, bool is_null, const double *vals)
{
	TupleDesc tupdesc;
	Datum values[3] = {0, 0, 0};
	bool nulls[3] = {true, true, true};
	HeapTuple tuple;

	if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE)
		elog(ERROR, "%s: return type must be a row type", fn_name);
	if (tupdesc->natts < ncols)
		elog(ERROR, "%s: unexpected tuple column count %d", fn_name, tupdesc->natts);
	BlessTupleDesc(tupdesc);

	if (!is_null)
	{
		for (int i = 0; i < ncols; i++)
		{
			values[i] = Float8GetDatum(vals[i]);
			nulls[i] = false;
		}
	}

	tuple = heap_form_tuple(tupdesc, values, nulls);
	return HeapTupleGetDatum(tuple);
}

static LWCelestialBody
astro_validate_srid_body(FunctionCallInfo fcinfo,
			 GSERIALIZED *to_free,
			 int32_t srid,
			 bool allow_moon_mars,
			 const char *fn_name)
{
	const char *body_name = "unknown";
	LWCelestialBody body = srid_celestial_body(srid, &body_name);

	if (allow_moon_mars)
	{
		if (body != LW_CELESTIAL_EARTH && body != LW_CELESTIAL_MOON && body != LW_CELESTIAL_MARS)
		{
			if (to_free)
				PG_FREE_IF_COPY(to_free, 0);
			elog(
			    ERROR,
			    "%s: celestial body '%s' (SRID %d) is not supported; supported bodies are Earth, Moon, and Mars",
			    fn_name,
			    body_name,
			    srid);
		}
	}
	else if (body != LW_CELESTIAL_EARTH)
	{
		if (to_free)
			PG_FREE_IF_COPY(to_free, 0);
		elog(
		    ERROR,
		    "%s: celestial body '%s' (SRID %d) is not supported; only Earth spatial reference systems are supported",
		    fn_name,
		    body_name,
		    srid);
	}

	return body;
}

/* Consumes pt (frees it before returning or raising an error). */
static bool
astro_extract_point_lonlat(LWPOINT *pt,
			   int32_t srid,
			   LWCelestialBody body,
			   const char *fn_name,
			   double *lon_out,
			   double *lat_out)
{
	const POINT2D *p2d;

	if (!pt || lwpoint_is_empty(pt))
	{
		if (pt)
			lwpoint_free(pt);
		return false;
	}

	if (srid_to_geographic_point(srid, body, pt) == LW_FAILURE)
	{
		lwpoint_free(pt);
		elog(ERROR, "%s: failed to convert centroid from SRID %d to geographic coordinates", fn_name, srid);
	}

	p2d = getPoint2d_cp(pt->point, 0);
	*lon_out = p2d->x;
	*lat_out = p2d->y;
	lwpoint_free(pt);
	return true;
}

static bool
astro_resolve_geom_lonlat(FunctionCallInfo fcinfo,
			  const char *fn_name,
			  bool allow_moon_mars,
			  LWCelestialBody *body_out,
			  double *lon_out,
			  double *lat_out,
			  double *unix_time_sec_out)
{
	GSERIALIZED *geom;
	TimestampTz ts;
	int32_t srid;
	LWCelestialBody body;
	LWGEOM *lwgeom;
	LWGEOM *centroid;

	ts = PG_GETARG_TIMESTAMPTZ(1);
	*unix_time_sec_out = astro_timestamptz_to_unix_sec(ts, fn_name);

	geom = PG_GETARG_GSERIALIZED_P(0);
	if (gserialized_is_empty(geom))
	{
		PG_FREE_IF_COPY(geom, 0);
		*body_out = LW_CELESTIAL_UNKNOWN;
		return false;
	}

	srid = gserialized_get_srid(geom);
	if (srid == SRID_UNKNOWN)
	{
		PG_FREE_IF_COPY(geom, 0);
		elog(ERROR, "%s: input geometry has unknown (%d) SRID", fn_name, SRID_UNKNOWN);
	}

	body = astro_validate_srid_body(fcinfo, geom, srid, allow_moon_mars, fn_name);
	*body_out = body;

	lwgeom = lwgeom_from_gserialized(geom);
	centroid = lwgeom_centroid(lwgeom);
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 0);

	if (!centroid || lwgeom_is_empty(centroid) || centroid->type != POINTTYPE)
	{
		if (centroid)
			lwgeom_free(centroid);
		return false;
	}

	return astro_extract_point_lonlat(lwgeom_as_lwpoint(centroid), srid, body, fn_name, lon_out, lat_out);
}

static bool
astro_resolve_geog_lonlat(FunctionCallInfo fcinfo,
			  const char *fn_name,
			  bool allow_moon_mars,
			  LWCelestialBody *body_out,
			  double *lon_out,
			  double *lat_out,
			  double *unix_time_sec_out)
{
	GSERIALIZED *g;
	TimestampTz ts;
	int32_t srid;
	LWCelestialBody body;
	LWGEOM *lwgeom;
	LWPOINT *centroid;
	char caller[64];

	ts = PG_GETARG_TIMESTAMPTZ(1);
	*unix_time_sec_out = astro_timestamptz_to_unix_sec(ts, fn_name);

	g = PG_GETARG_GSERIALIZED_P(0);
	if (gserialized_is_empty(g))
	{
		PG_FREE_IF_COPY(g, 0);
		*body_out = LW_CELESTIAL_UNKNOWN;
		return false;
	}

	srid = gserialized_get_srid(g);
	if (srid == SRID_UNKNOWN)
		srid = SRID_DEFAULT;

	body = astro_validate_srid_body(fcinfo, g, srid, allow_moon_mars, fn_name);
	*body_out = body;

	lwgeom = lwgeom_from_gserialized(g);
	if (!lwgeom || lwgeom_is_empty(lwgeom))
	{
		if (lwgeom)
			lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(g, 0);
		return false;
	}

	snprintf(caller, sizeof(caller), "%s(geography)", fn_name);
	centroid = geography_centroid_point(lwgeom, true, caller);
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(g, 0);

	if (!centroid || lwpoint_is_empty(centroid))
	{
		if (centroid)
			lwpoint_free(centroid);
		return false;
	}

	return astro_extract_point_lonlat(centroid, srid, body, fn_name, lon_out, lat_out);
}

static Datum
astro_run_sun(FunctionCallInfo fcinfo,
	      bool has_point,
	      LWCelestialBody body,
	      double lon,
	      double lat,
	      double unix_time_sec)
{
	double vals[2] = {0.0, 0.0};
	int rc = LW_FAILURE;

	if (!has_point)
		return astro_tuple_result(fcinfo, "ST_SunPosition", 2, true, vals);

	switch (body)
	{
	case LW_CELESTIAL_EARTH:
		rc = lw_sun_position(lon, lat, unix_time_sec, &vals[0], &vals[1]);
		break;
	case LW_CELESTIAL_MOON:
		rc = lw_sun_position_moon(lon, lat, unix_time_sec, &vals[0], &vals[1]);
		break;
	case LW_CELESTIAL_MARS:
		rc = lw_sun_position_mars(lon, lat, unix_time_sec, &vals[0], &vals[1]);
		break;
	default:
		elog(ERROR, "ST_SunPosition: unsupported celestial body");
	}

	if (rc != LW_SUCCESS)
		elog(ERROR, "ST_SunPosition: coordinates out of valid geographic range (lon=%.6g, lat=%.6g)", lon, lat);

	return astro_tuple_result(fcinfo, "ST_SunPosition", 2, false, vals);
}

static Datum
astro_run_moon(FunctionCallInfo fcinfo, bool has_point, double lon, double lat, double unix_time_sec)
{
	double vals[3] = {0.0, 0.0, 0.0};

	if (!has_point)
		return astro_tuple_result(fcinfo, "ST_MoonPosition", 3, true, vals);

	if (lw_moon_position(lon, lat, unix_time_sec, &vals[0], &vals[1], &vals[2]) != LW_SUCCESS)
		elog(
		    ERROR, "ST_MoonPosition: coordinates out of valid geographic range (lon=%.6g, lat=%.6g)", lon, lat);

	return astro_tuple_result(fcinfo, "ST_MoonPosition", 3, false, vals);
}

#endif /* POSTGIS_PROJ_VERSION >= 80100 */

PG_FUNCTION_INFO_V1(LWGEOM_sun_position);
Datum
LWGEOM_sun_position(PG_FUNCTION_ARGS)
{
#if POSTGIS_PROJ_VERSION < 80100
	lwpgerror(
	    "The PROJ version this PostGIS binary was compiled against (%d) doesn't support '%s' function (8.1.0+ required)",
	    POSTGIS_PROJ_VERSION,
	    "ST_SunPosition");
	PG_RETURN_NULL();
#else
	LWCelestialBody body = LW_CELESTIAL_UNKNOWN;
	double lon = 0.0, lat = 0.0, unix_time_sec = 0.0;
	bool ok = astro_resolve_geom_lonlat(fcinfo, "ST_SunPosition", true, &body, &lon, &lat, &unix_time_sec);
	return astro_run_sun(fcinfo, ok, body, lon, lat, unix_time_sec);
#endif
}

PG_FUNCTION_INFO_V1(geography_sun_position);
Datum
geography_sun_position(PG_FUNCTION_ARGS)
{
#if POSTGIS_PROJ_VERSION < 80100
	lwpgerror(
	    "The PROJ version this PostGIS binary was compiled against (%d) doesn't support '%s' function (8.1.0+ required)",
	    POSTGIS_PROJ_VERSION,
	    "ST_SunPosition");
	PG_RETURN_NULL();
#else
	LWCelestialBody body = LW_CELESTIAL_UNKNOWN;
	double lon = 0.0, lat = 0.0, unix_time_sec = 0.0;
	bool ok = astro_resolve_geog_lonlat(fcinfo, "ST_SunPosition", true, &body, &lon, &lat, &unix_time_sec);
	return astro_run_sun(fcinfo, ok, body, lon, lat, unix_time_sec);
#endif
}

PG_FUNCTION_INFO_V1(LWGEOM_moon_position);
Datum
LWGEOM_moon_position(PG_FUNCTION_ARGS)
{
#if POSTGIS_PROJ_VERSION < 80100
	lwpgerror(
	    "The PROJ version this PostGIS binary was compiled against (%d) doesn't support '%s' function (8.1.0+ required)",
	    POSTGIS_PROJ_VERSION,
	    "ST_MoonPosition");
	PG_RETURN_NULL();
#else
	LWCelestialBody body = LW_CELESTIAL_UNKNOWN;
	double lon = 0.0, lat = 0.0, unix_time_sec = 0.0;
	bool ok = astro_resolve_geom_lonlat(fcinfo, "ST_MoonPosition", false, &body, &lon, &lat, &unix_time_sec);
	return astro_run_moon(fcinfo, ok, lon, lat, unix_time_sec);
#endif
}

PG_FUNCTION_INFO_V1(geography_moon_position);
Datum
geography_moon_position(PG_FUNCTION_ARGS)
{
#if POSTGIS_PROJ_VERSION < 80100
	lwpgerror(
	    "The PROJ version this PostGIS binary was compiled against (%d) doesn't support '%s' function (8.1.0+ required)",
	    POSTGIS_PROJ_VERSION,
	    "ST_MoonPosition");
	PG_RETURN_NULL();
#else
	LWCelestialBody body = LW_CELESTIAL_UNKNOWN;
	double lon = 0.0, lat = 0.0, unix_time_sec = 0.0;
	bool ok = astro_resolve_geog_lonlat(fcinfo, "ST_MoonPosition", false, &body, &lon, &lat, &unix_time_sec);
	return astro_run_moon(fcinfo, ok, lon, lat, unix_time_sec);
#endif
}
