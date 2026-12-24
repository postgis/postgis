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
 * Copyright 2016 Paul Ramsey <pramsey@cleverelephant.ca>
 * Copyright 2016 Daniel Baston <dbaston@gmail.com>
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "../postgis_config.h"
#include <limits.h>

/* PostgreSQL */
#include "postgres.h"
#include "funcapi.h"
#include "miscadmin.h"
#include "utils/memutils.h"
#include "windowapi.h"
#include "utils/builtins.h"

/* PostGIS */
#include "liblwgeom.h"
#include "lwunionfind.h" /* TODO move into liblwgeom.h ? */
#include "lwgeom_geos.h"
#include "lwgeom_log.h"
#include "lwgeom_pg.h"
#include "lwgeom_transform.h"
#include "geography.h"

typedef struct {
	bool	isdone;
	bool	isnull;
	int		result[1];
	/* variable length */
} kmeans_context;

typedef struct
{
	uint32_t cluster_id;
	uint8_t is_null; /* NULL may result from a NULL geometry input, or it may be used by
							 algorithms such as DBSCAN that do not assign all inputs to a
							 cluster. */
} cluster_entry;

typedef struct
{
	uint8_t is_error;
	cluster_entry clusters[1];
} cluster_context;

static cluster_context*
fetch_cluster_context(WindowObject win_obj, uint32_t ngeoms)
{
	size_t context_sz = sizeof(cluster_context) + (ngeoms * sizeof(cluster_entry));
	cluster_context* context = WinGetPartitionLocalMemory(win_obj, context_sz);
	return context;
}

static LWGEOM*
read_lwgeom_from_partition(WindowObject win_obj, uint32_t i, bool* is_null)
{
	GSERIALIZED* g;
	Datum arg = WinGetFuncArgInPartition(win_obj, 0, i, WINDOW_SEEK_HEAD, false, is_null, NULL);

	if (*is_null) {
		/* So that the indexes in our clustering input array can match our partition positions,
		 * toss an empty point into the clustering inputs, as a pass-through.
		 * NOTE: this will cause gaps in the output cluster id sequence.
		 * */
		return lwpoint_as_lwgeom(lwpoint_construct_empty(0, 0, 0));
	}

	g = (GSERIALIZED*) PG_DETOAST_DATUM_COPY(arg);
	return lwgeom_from_gserialized(g);
}

static GEOSGeometry*
read_geos_from_partition(WindowObject win_obj, uint32_t i, bool* is_null)
{
	GSERIALIZED* g;
	LWGEOM* lwg;
	GEOSGeometry* gg;
	Datum arg = WinGetFuncArgInPartition(win_obj, 0, i, WINDOW_SEEK_HEAD, false, is_null, NULL);

	if (*is_null) {
		/* So that the indexes in our clustering input array can match our partition positions,
		 * toss an empty point into the clustering inputs, as a pass-through.
		 * NOTE: this will cause gaps in the output cluster id sequence.
		 * */
		lwg = lwpoint_as_lwgeom(lwpoint_construct_empty(0, 0, 0));
		gg = LWGEOM2GEOS(lwg, LW_FALSE);
		lwgeom_free(lwg);
		return gg;
	}

	g = (GSERIALIZED *)PG_DETOAST_DATUM(arg);
	lwg = lwgeom_from_gserialized(g);
	gg = LWGEOM2GEOS(lwg, LW_TRUE);
	lwgeom_free(lwg);
	if ((Pointer)g != DatumGetPointer(arg))
		pfree(g);
	if (!gg)
		*is_null = LW_TRUE;
	return gg;
}

typedef struct {
	MemoryContextCallback cb;
	struct DBSCANIndex *index;
} DBSCANIndexGuard;

static void
dbscan_index_guard_cleanup(void *arg)
{
	DBSCANIndexGuard *guard = (DBSCANIndexGuard *)arg;

	if (guard->index)
	{
		dbscan_index_destroy(guard->index);
		guard->index = NULL;
	}
}

/* Release GEOS allocations if a PostgreSQL error interrupts clustering. */
static int
pgis_union_dbscan(LWGEOM **geoms,
		  uint32_t ngeoms,
		  UNIONFIND *uf,
		  double tolerance,
		  uint32_t minpoints,
		  uint8_t **in_a_cluster)
{
	struct DBSCANIndex *index;
	DBSCANIndexGuard *guard;
	int result;

	guard = palloc(sizeof(*guard));
	guard->cb.func = dbscan_index_guard_cleanup;
	guard->cb.arg = guard;
	guard->index = NULL;
	MemoryContextRegisterResetCallback(CurrentMemoryContext, &guard->cb);

	index = dbscan_index_create();
	guard->index = index;

	result = union_dbscan_with_index(index, geoms, ngeoms, uf, tolerance, minpoints, in_a_cluster);
	guard->index = NULL;
	dbscan_index_destroy(index);

	return result;
}

extern Datum ST_ClusterDBSCAN(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_ClusterDBSCAN);
Datum ST_ClusterDBSCAN(PG_FUNCTION_ARGS)
{
	WindowObject win_obj = PG_WINDOW_OBJECT();
	uint32_t row = WinGetCurrentPosition(win_obj);
	uint32_t ngeoms = WinGetPartitionRowCount(win_obj);
	cluster_context* context = fetch_cluster_context(win_obj, ngeoms);

	if (row == 0) /* beginning of the partition; do all of the work now */
	{
		uint32_t i;
		uint32_t* result_ids;
		LWGEOM** geoms;
		uint8_t *is_in_cluster = NULL;
		UNIONFIND* uf;
		bool tolerance_is_null;
		bool minpoints_is_null;
		Datum tolerance_datum = WinGetFuncArgCurrent(win_obj, 1, &tolerance_is_null);
		Datum minpoints_datum = WinGetFuncArgCurrent(win_obj, 2, &minpoints_is_null);
		double tolerance = DatumGetFloat8(tolerance_datum);
		int minpoints = DatumGetInt32(minpoints_datum);

		context->is_error = LW_TRUE; /* until proven otherwise */

		/* Validate input parameters */
		if (tolerance_is_null || tolerance < 0)
		{
			lwpgerror("Tolerance must be a positive number, got %g", tolerance);
			PG_RETURN_NULL();
		}
		if (minpoints_is_null || minpoints < 0)
		{
			lwpgerror("Minpoints must be a positive number, got %d", minpoints);
		}

		geoms = lwalloc(ngeoms * sizeof(LWGEOM*));
		uf = UF_create(ngeoms);
		for (i = 0; i < ngeoms; i++)
		{
			bool geom_is_null;
			geoms[i] = read_lwgeom_from_partition(win_obj, i, &geom_is_null);
			context->clusters[i].is_null = geom_is_null;

			if (!geoms[i]) {
				/* TODO release memory ? */
				lwpgerror("Error reading geometry.");
				PG_RETURN_NULL();
			}
		}

		if (pgis_union_dbscan(geoms, ngeoms, uf, tolerance, minpoints, minpoints > 1 ? &is_in_cluster : NULL) ==
		    LW_SUCCESS)
			context->is_error = LW_FALSE;

		for (i = 0; i < ngeoms; i++)
		{
			lwgeom_free(geoms[i]);
		}
		lwfree(geoms);

		if (context->is_error)
		{
			UF_destroy(uf);
			if (is_in_cluster)
				lwfree(is_in_cluster);
			lwpgerror("Error during clustering");
			PG_RETURN_NULL();
		}

		result_ids = UF_get_collapsed_cluster_ids(uf, is_in_cluster);
		for (i = 0; i < ngeoms; i++)
		{
			if (minpoints > 1 && !is_in_cluster[i])
			{
				context->clusters[i].is_null = LW_TRUE;
			}
			else
			{
				context->clusters[i].cluster_id = result_ids[i];
			}
		}

		lwfree(result_ids);
		UF_destroy(uf);
	}

	if (context->clusters[row].is_null)
		PG_RETURN_NULL();

	PG_RETURN_INT32(context->clusters[row].cluster_id);
}

/* Keep one result per input row, even when a NULL has no cluster number. */
static void
store_cluster_ids(cluster_context *context, UNIONFIND *uf)
{
	uint32_t *ids = UF_get_collapsed_cluster_ids(uf, NULL);
	for (uint32_t i = 0; i < uf->N; i++)
		context->clusters[i].cluster_id = ids[i];
	lwfree(ids);
}

extern Datum ST_ClusterWithinWin(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_ClusterWithinWin);
Datum ST_ClusterWithinWin(PG_FUNCTION_ARGS)
{
	WindowObject win_obj = PG_WINDOW_OBJECT();
	uint32_t row = WinGetCurrentPosition(win_obj);
	uint32_t ngeoms = WinGetPartitionRowCount(win_obj);
	cluster_context* context = fetch_cluster_context(win_obj, ngeoms);

	if (row == 0) /* beginning of the partition; do all of the work now */
	{
		uint32_t i;
		LWGEOM** geoms;
		UNIONFIND* uf;
		bool tolerance_is_null;
		double tolerance = DatumGetFloat8(WinGetFuncArgCurrent(win_obj, 1, &tolerance_is_null));

		/* Validate input parameters */
		if (tolerance_is_null || tolerance < 0)
		{
			lwpgerror("Tolerance must be a positive number, got %g", tolerance);
			PG_RETURN_NULL();
		}

		context->is_error = LW_TRUE; /* until proven otherwise */

		geoms = lwalloc(ngeoms * sizeof(LWGEOM*));
		uf = UF_create(ngeoms);
		for (i = 0; i < ngeoms; i++)
		{
			bool geom_is_null;
			geoms[i] = read_lwgeom_from_partition(win_obj, i, &geom_is_null);
			context->clusters[i].is_null = geom_is_null;

			if (!geoms[i])
			{
				lwpgerror("Error reading geometry.");
				PG_RETURN_NULL();
			}
		}

		if (pgis_union_dbscan(geoms, ngeoms, uf, tolerance, 1, NULL) == LW_SUCCESS)
			context->is_error = LW_FALSE;

		for (i = 0; i < ngeoms; i++)
		{
			lwgeom_free(geoms[i]);
		}
		lwfree(geoms);

		if (context->is_error)
		{
			UF_destroy(uf);
			lwpgerror("Error during clustering");
			PG_RETURN_NULL();
		}

		store_cluster_ids(context, uf);
		UF_destroy(uf);
	}

	if (context->clusters[row].is_null)
		PG_RETURN_NULL();

	PG_RETURN_INT32(context->clusters[row].cluster_id);
}

extern Datum ST_ClusterIntersectingWin(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_ClusterIntersectingWin);
Datum ST_ClusterIntersectingWin(PG_FUNCTION_ARGS)
{
	WindowObject win_obj = PG_WINDOW_OBJECT();
	uint32_t row = WinGetCurrentPosition(win_obj);
	uint32_t ngeoms = WinGetPartitionRowCount(win_obj);
	cluster_context* context = fetch_cluster_context(win_obj, ngeoms);

	if (row == 0) /* beginning of the partition; do all of the work now */
	{
		uint32_t i;
		GEOSGeometry** geoms = lwalloc(ngeoms * sizeof(GEOSGeometry*));
		UNIONFIND* uf = UF_create(ngeoms);

		context->is_error = LW_TRUE; /* until proven otherwise */

		lwgeom_geos_init(lwpgnotice);

		for (i = 0; i < ngeoms; i++)
		{
			bool geom_is_null;
			geoms[i] = read_geos_from_partition(win_obj, i, &geom_is_null);
			context->clusters[i].is_null = geom_is_null;

			if (!geoms[i])
			{
				lwpgerror("Error reading geometry.");
				PG_RETURN_NULL();
			}
		}

		if (union_intersecting_pairs(geoms, ngeoms, uf) == LW_SUCCESS)
			context->is_error = LW_FALSE;

		for (i = 0; i < ngeoms; i++)
		{
			GEOSGeom_destroy_r(lwgeom_geos_context(), geoms[i]);
		}
		lwfree(geoms);

		if (context->is_error)
		{
			UF_destroy(uf);
			lwpgerror("Error during clustering");
			PG_RETURN_NULL();
		}

		store_cluster_ids(context, uf);
		UF_destroy(uf);
	}

	if (context->clusters[row].is_null)
		PG_RETURN_NULL();

	PG_RETURN_INT32(context->clusters[row].cluster_id);
}

/* Both geography windows use the same pairs as the array and aggregate
 * functions.  Keep their component IDs instead of building collections. */
PG_FUNCTION_INFO_V1(cluster_geography_win);
Datum
cluster_geography_win(PG_FUNCTION_ARGS)
{
	WindowObject win = PG_WINDOW_OBJECT();
	int64 row = WinGetCurrentPosition(win);
	int64 count = WinGetPartitionRowCount(win);
	cluster_context *context;

	/* Partition offsets in WinGetFuncArgInPartition are signed ints. */
	if (count > INT_MAX)
		ereport(ERROR, (errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED), errmsg("Too many rows to cluster")));
	context = fetch_cluster_context(win, count);

	if (row == 0)
	{
		LWGEOM **geoms = lwalloc(count * sizeof(*geoms));
		int32_t srid = SRID_UNKNOWN;
		bool have_srid = false;
		double tolerance = GEOGRAPHY_INTERSECTS_TOLERANCE;

		for (int i = 0; i < count; i++)
		{
			bool is_null;

			/* A varying distance would make the result depend on row order. */
			if (PG_NARGS() == 2)
			{
				Datum arg =
				    WinGetFuncArgInPartition(win, 1, i, WINDOW_SEEK_HEAD, false, &is_null, NULL);
				double distance = is_null ? NAN : DatumGetFloat8(arg);
				geography_cluster_check_tolerance(distance, i ? &tolerance : NULL);
				tolerance = distance;
			}

			geoms[i] = read_lwgeom_from_partition(win, i, &is_null);
			context->clusters[i].is_null = is_null;
			if (is_null)
				continue;
			if (!have_srid)
			{
				srid = geoms[i]->srid;
				have_srid = true;
			}
			else if (geoms[i]->srid != srid)
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
					 errmsg("Geography clustering requires matching SRIDs (%d and %d)",
						srid,
						geoms[i]->srid)));
		}

		/* NULL rows use empty placeholders with no SRID.  A partition
		 * containing only NULLs needs neither a spheroid nor an index. */
		if (have_srid)
		{
			SPHEROID spheroid;
			UNIONFIND *uf = UF_create(count);
			spheroid_init_from_srid(srid, &spheroid);
			lwgeom_geos_init(lwpgnotice);
			if (union_geography_pairs(geoms, count, uf, &spheroid, tolerance) != LW_SUCCESS)
				elog(ERROR, "Error performing geography clustering");
			store_cluster_ids(context, uf);
			UF_destroy(uf);
		}
		for (int i = 0; i < count; i++)
			lwgeom_free(geoms[i]);
		lwfree(geoms);
	}

	if (context->clusters[row].is_null)
		PG_RETURN_NULL();
	PG_RETURN_INT32(context->clusters[row].cluster_id);
}

extern Datum ST_ClusterRelateWin(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_ClusterRelateWin);
Datum ST_ClusterRelateWin(PG_FUNCTION_ARGS)
{
#if POSTGIS_GEOS_VERSION < 31300
	lwpgerror("The GEOS version this PostGIS binary "
	          "was compiled against (%d) doesn't support "
	          "'ST_ClusterRelateWin' function (3.13.0+ required)",
	          POSTGIS_GEOS_VERSION);
	          PG_RETURN_NULL();
#else

	WindowObject win_obj = PG_WINDOW_OBJECT();
	uint32_t row = WinGetCurrentPosition(win_obj);
	uint32_t ngeoms = WinGetPartitionRowCount(win_obj);
	cluster_context* context = fetch_cluster_context(win_obj, ngeoms);

	if (row == 0) /* beginning of the partition; do all of the work now */
	{
		bool matrix_is_null = false;
		uint32_t i;
		uint32_t* result_ids;
		GEOSGeometry** geoms = palloc0(ngeoms * sizeof(GEOSGeometry*));
		UNIONFIND* uf = UF_create(ngeoms);
		char *matrix;
		/*
		 * Window arguments must be checked for NULL before detoasting.
		 * DatumGetTextP() is not allowed to inspect a NULL Datum.
		 */
		Datum matrix_datum = WinGetFuncArgCurrent(win_obj, 1, &matrix_is_null);
		text *txtIm;

		if (matrix_is_null)
		{
			elog(ERROR, "Invalid relate matrix provided");
		}

		txtIm = DatumGetTextP(matrix_datum);
		if (VARSIZE_ANY_EXHDR(txtIm) != 9)
		{
			elog(ERROR, "Invalid relate matrix provided");
		}
		matrix = text_to_cstring(txtIm);

		context->is_error = LW_TRUE; /* until proven otherwise */
		lwgeom_geos_init(lwpgnotice);

		for (i = 0; i < ngeoms; i++)
		{
			bool geom_is_null;
			geoms[i] = read_geos_from_partition(win_obj, i, &geom_is_null);
			context->clusters[i].is_null = geom_is_null;

			if (!geoms[i])
			{
				elog(ERROR, "Error reading geometry");
				PG_RETURN_NULL();
			}
		}

		if (union_related_pairs(geoms, ngeoms, matrix, uf) == LW_SUCCESS)
			context->is_error = LW_FALSE;

		for (i = 0; i < ngeoms; i++)
		{
			GEOSGeom_destroy_r(lwgeom_geos_context(), geoms[i]);
		}
		pfree(geoms);
		pfree(matrix);

		if (context->is_error)
		{
			UF_destroy(uf);
			elog(ERROR, "Error during clustering");
			PG_RETURN_NULL();
		}

		result_ids = UF_get_collapsed_cluster_ids(uf, NULL);
		for (i = 0; i < ngeoms; i++)
		{
			context->clusters[i].cluster_id = result_ids[i];
		}

		pfree(result_ids);
		UF_destroy(uf);
	}

	if (context->clusters[row].is_null)
		PG_RETURN_NULL();

	PG_RETURN_INT32(context->clusters[row].cluster_id);
#endif
}


PG_FUNCTION_INFO_V1(ST_ClusterKMeans);
Datum
ST_ClusterKMeans(PG_FUNCTION_ARGS)
{
	WindowObject winobj = PG_WINDOW_OBJECT();
	kmeans_context *context;
	int64_t curpos, rowcount;

	rowcount = WinGetPartitionRowCount(winobj);
	/* Bound the coordinate array before narrowing the row count. */
	if (rowcount > (int64_t)(MaxAllocSize / sizeof(POINT4D)))
		lwpgerror("K-means partition is too large");
	context = (kmeans_context *)
		WinGetPartitionLocalMemory(winobj,
			sizeof(kmeans_context) + sizeof(int) * rowcount);

	if (!context->isdone)
	{
		int k;
		uint32_t n;
		bool read_weight = PG_NARGS() > 3;
		bool first_weight_is_null = false;
		bool isnull;
		double max_radius = 0.0;
		double *weights = NULL;
		LWGEOM **geoms;
		int *r;
		Datum argdatum;

		/* What is K? If it's NULL or invalid, we can't proceed */
		argdatum = WinGetFuncArgCurrent(winobj, 1, &isnull);
		k = isnull ? 0 : DatumGetInt32(argdatum);
		if (k <= 0 || rowcount <= 0)
		{
			context->isdone = true;
			context->isnull = true;
			PG_RETURN_NULL();
		}
		n = rowcount;

		/* Views can still call the two- and three-argument signatures after an upgrade. */
		if (PG_NARGS() > 2)
		{
			argdatum = WinGetFuncArgCurrent(winobj, 2, &isnull);
			if (!isnull)
				max_radius = fmax(0.0, DatumGetFloat8(argdatum));
		}

		if (rowcount < k)
			lwpgerror("K (%d) must be smaller than the number of rows in the group (%u)", k, n);

		geoms = palloc(sizeof(LWGEOM *) * n);
		for (uint32_t i = 0; i < n; i++)
		{
			/* All NULL weights select the original M-coordinate behavior. */
			if (read_weight)
			{
				argdatum =
				    WinGetFuncArgInPartition(winobj, 3, i, WINDOW_SEEK_HEAD, false, &isnull, NULL);
				if (i == 0)
				{
					first_weight_is_null = isnull;
					if (!isnull)
						weights = palloc(sizeof(double) * n);
					else if (get_fn_expr_arg_stable(fcinfo->flinfo, 3))
						read_weight = false; /* Includes the default NULL. */
				}
				else if (isnull != first_weight_is_null)
					lwpgerror("ST_ClusterKMeans cannot mix NULL and non-NULL weights");

				if (weights)
				{
					weights[i] = DatumGetFloat8(argdatum);
					if (!isfinite(weights[i]) || weights[i] <= 0)
						lwpgerror("ST_ClusterKMeans weight must be positive and finite");
				}
			}

			geoms[i] = read_lwgeom_from_partition(winobj, i, &isnull);
		}

		/* Calculate k-means on the list! */
		r = lwgeom_cluster_kmeans_weighted((const LWGEOM **)geoms, n, k, weights, max_radius);

		/* Clean up */
		for (uint32_t i = 0; i < n; i++)
			if (geoms[i])
				lwgeom_free(geoms[i]);

		pfree(geoms);
		if (weights)
			pfree(weights);

		if (!r)
		{
			context->isdone = true;
			context->isnull = true;
			PG_RETURN_NULL();
		}

		/* Save the result */
		memcpy(context->result, r, sizeof(int) * n);
		lwfree(r);
		context->isdone = true;
	}

	if (context->isnull)
		PG_RETURN_NULL();

	curpos = WinGetCurrentPosition(winobj);
	PG_RETURN_INT32(context->result[curpos]);
}

#if POSTGIS_GEOS_VERSION >= 31200

/*
 * ST_VoronoiCell builds one diagram for the whole partition using GEOS >= 3.12
 * ordered Voronoi output over sorted deduplicated XY sites. Keep each row's
 * unique cell index so duplicate XY rows share one serialized polygon and
 * NULL/empty rows map to -1.
 */
typedef struct {
	POINT4D point;
	int row;
} VoronoiSite;

typedef struct {
	bool ready;
	GSERIALIZED **unique_cells;
	int32_t row_cell_idx[FLEXIBLE_ARRAY_MEMBER];
} VoronoiWindow;

static int
voronoi_site_compare(const void *left, const void *right)
{
	const VoronoiSite *a = (const VoronoiSite *)left;
	const VoronoiSite *b = (const VoronoiSite *)right;

	if (a->point.x != b->point.x)
		return (a->point.x > b->point.x) - (a->point.x < b->point.x);
	if (a->point.y != b->point.y)
		return (a->point.y > b->point.y) - (a->point.y < b->point.y);
	return (a->row > b->row) - (a->row < b->row);
}

/** Read this row's extend_to argument. Return false for the default extent. */
static bool
voronoi_read_window_args(WindowObject win, int row, GBOX *extent)
{
	bool is_null;
	Datum arg = WinGetFuncArgInPartition(win, 1, row, WINDOW_SEEK_HEAD, false, &is_null, NULL);
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	bool has_extent;

	if (is_null)
		return false;
	geom = (GSERIALIZED *)PG_DETOAST_DATUM(arg);
	lwgeom = lwgeom_from_gserialized(geom);
	/* Compute double-precision bounds directly; gserialized_get_gbox_p rounds Infinity to FLT_MAX. */
	has_extent = lwgeom && !lwgeom_is_empty(lwgeom) && lwgeom_calculate_gbox(lwgeom, extent) == LW_SUCCESS;
	if (lwgeom)
		lwgeom_free(lwgeom);
	if ((Pointer)geom != DatumGetPointer(arg))
		pfree(geom);
	if (!has_extent || !isfinite(extent->xmin) || !isfinite(extent->ymin) || !isfinite(extent->xmax) ||
	    !isfinite(extent->ymax))
		lwpgerror("ST_VoronoiCell requires a finite non-empty extent");
	return true;
}

static inline bool
voronoi_extent_equals(const GBOX *a, const GBOX *b)
{ return a->xmin == b->xmin && a->xmax == b->xmax && a->ymin == b->ymin && a->ymax == b->ymax; }

/**
 * Collect the sites and check the parameters shared by the partition.
 * Even a row without a site can supply a different extent.
 * Only the XY bounds of extend_to affect the diagram.
 */
static int
voronoi_read_sites(WindowObject win, int rows, VoronoiSite *sites, int32_t *srid, GBOX *box, bool *has_box)
{
	int nsites = 0;

	*has_box = voronoi_read_window_args(win, 0, box);
	for (int row = 0; row < rows; row++)
	{
		bool is_null;
		Datum arg;
		GSERIALIZED *geom;

		CHECK_FOR_INTERRUPTS();
		if (row > 0)
		{
			GBOX extent = {0};
			bool has_extent = voronoi_read_window_args(win, row, &extent);
			if (has_extent != *has_box || (has_extent && !voronoi_extent_equals(box, &extent)))
				lwpgerror("ST_VoronoiCell requires the same extent throughout a partition");
		}

		arg = WinGetFuncArgInPartition(win, 0, row, WINDOW_SEEK_HEAD, false, &is_null, NULL);
		if (is_null)
			continue;
		geom = (GSERIALIZED *)PG_DETOAST_DATUM(arg);
		if (gserialized_get_type(geom) != POINTTYPE)
			lwpgerror("ST_VoronoiCell requires Point input");

		if (!gserialized_is_empty(geom))
		{
			POINT4D point;
			int32_t input_srid = gserialized_get_srid(geom);
			if (nsites == 0)
				*srid = input_srid;
			else if (input_srid != *srid)
				lwpgerror("ST_VoronoiCell requires the same SRID for all sites in a partition");

			if (!gserialized_peek_first_point(geom, &point) || !isfinite(point.x) || !isfinite(point.y))
				lwpgerror("ST_VoronoiCell requires finite point coordinates");

			/*
			 * Equal XY sites must also have identical coordinates in GEOS.
			 * Adding zero is optimized away under -fno-signed-zeros.
			 */
			point.x = copysign(point.x, point.x == 0.0 ? 1.0 : point.x);
			point.y = copysign(point.y, point.y == 0.0 ? 1.0 : point.y);
			sites[nsites++] = (VoronoiSite){{point.x, point.y, 0, 0}, row};
		}
		if ((Pointer)geom != DatumGetPointer(arg))
			pfree(geom);
	}
	return nsites;
}

static void
voronoi_compute_partition(WindowObject win, VoronoiWindow *context, int rows)
{
	VoronoiSite *sites = palloc(rows * sizeof(*sites));
	int32_t srid = SRID_UNKNOWN;
	GBOX extent;
	bool has_extent;
	int nsites;

	for (int row = 0; row < rows; row++)
		context->row_cell_idx[row] = -1;

	nsites = voronoi_read_sites(win, rows, sites, &srid, &extent, &has_extent);

	if (nsites >= 2)
	{
		LWMPOINT *mpoint;
		LWGEOM *diagram;
		LWCOLLECTION *cells;
		MemoryContext partition_context = GetMemoryChunkContext(context);
		int nunique = 0;
		int flags = 0;

		/*
		 * Sort sites by XY so diagram construction does not depend on
		 * window row order, then deduplicate identical XY sites.
		 */
		qsort(sites, nsites, sizeof(*sites), voronoi_site_compare);
		for (int i = 0; i < nsites; i++)
		{
			int row = sites[i].row;
			if (nunique == 0 || sites[i].point.x != sites[nunique - 1].point.x ||
			    sites[i].point.y != sites[nunique - 1].point.y)
				sites[nunique++].point = sites[i].point;
			context->row_cell_idx[row] = nunique - 1;
		}

		mpoint = lwmpoint_construct_empty(srid, 0, 0);
		if (nunique == 1)
		{
			/*
			 * GEOS PRESERVE_ORDER rejects duplicate coordinates; build a
			 * 2-point multipoint without ordering for a single unique site.
			 */
			lwmpoint_add_lwpoint(mpoint, lwpoint_make(srid, 0, 0, &sites[0].point));
			lwmpoint_add_lwpoint(mpoint, lwpoint_make(srid, 0, 0, &sites[0].point));
		}
		else
		{
			for (int i = 0; i < nunique; i++)
				lwmpoint_add_lwpoint(mpoint, lwpoint_make(srid, 0, 0, &sites[i].point));
			flags = LW_VORONOI_PRESERVE_ORDER;
		}

		diagram = lwgeom_voronoi_diagram(lwmpoint_as_lwgeom(mpoint), has_extent ? &extent : NULL, 0.0, flags);
		lwmpoint_free(mpoint);
		if (!diagram)
			lwpgerror("ST_VoronoiCell could not compute a Voronoi diagram");
		if (diagram->type != COLLECTIONTYPE)
			lwpgerror("ST_VoronoiCell expected a Voronoi collection");

		cells = (LWCOLLECTION *)diagram;
		if (nunique == 1)
		{
			if (cells->ngeoms > 1)
				lwpgerror("ST_VoronoiCell received an unexpected number of cells");
			if (cells->ngeoms == 1 && cells->geoms[0]->type == POLYGONTYPE)
			{
				MemoryContext oldcontext = MemoryContextSwitchTo(partition_context);
				context->unique_cells = palloc0(sizeof(*context->unique_cells));
				lwgeom_set_srid(cells->geoms[0], srid);
				context->unique_cells[0] = geometry_serialize(cells->geoms[0]);
				MemoryContextSwitchTo(oldcontext);
			}
		}
		else if (cells->ngeoms)
		{
			MemoryContext oldcontext;
			if (cells->ngeoms != (uint32_t)nunique)
				lwpgerror("ST_VoronoiCell received an unexpected number of cells");

			oldcontext = MemoryContextSwitchTo(partition_context);
			context->unique_cells = palloc0(nunique * sizeof(*context->unique_cells));
			for (int i = 0; i < nunique; i++)
			{
				LWGEOM *cell = cells->geoms[i];
				CHECK_FOR_INTERRUPTS();
				if (cell->type != POLYGONTYPE)
					continue;
				lwgeom_set_srid(cell, srid);
				context->unique_cells[i] = geometry_serialize(cell);
			}
			MemoryContextSwitchTo(oldcontext);
		}
		lwgeom_free(diagram);
	}
	pfree(sites);
}

#endif /* POSTGIS_GEOS_VERSION >= 31200 */

extern Datum ST_VoronoiCell(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_VoronoiCell);
Datum
ST_VoronoiCell(PG_FUNCTION_ARGS)
{
#if POSTGIS_GEOS_VERSION < 31200
	lwpgerror(
	    "The GEOS version this PostGIS binary "
	    "was compiled against (%d) doesn't support "
	    "'ST_VoronoiCell' function (3.12.0+ required)",
	    POSTGIS_GEOS_VERSION);
	PG_RETURN_NULL();
#else
	WindowObject win = PG_WINDOW_OBJECT();
	int64_t rows = WinGetPartitionRowCount(win);
	int64_t row = WinGetCurrentPosition(win);
	VoronoiWindow *context;
	int32_t cell_idx;

	if (rows > (int64_t)(MaxAllocSize / sizeof(VoronoiSite)))
		lwpgerror("ST_VoronoiCell partition is too large");
	context = WinGetPartitionLocalMemory(
	    win, offsetof(VoronoiWindow, row_cell_idx) + rows * sizeof(*context->row_cell_idx));
	if (!context->ready)
	{
		voronoi_compute_partition(win, context, rows);
		context->ready = true;
	}

	/* All cells are cached, so the executor may discard earlier input rows. */
	WinSetMarkPosition(win, row);
	cell_idx = context->row_cell_idx[row];
	if (cell_idx < 0 || !context->unique_cells || !context->unique_cells[cell_idx])
		PG_RETURN_NULL();
	PG_RETURN_POINTER(context->unique_cells[cell_idx]);
#endif
}

/********************************************************************************
 * GEOS Coverage Functions
 *
 * The GEOS "coverage" support is a set of functions for working with
 * "implicit coverages". That is, collections of polygonal geometry
 * that have perfectly shared edges. Since perfectly matched edges are
 * fast to detect, "building a coverage" on these inputs is fast, so
 * operations like edge simplification and so on can include the "build"
 * step with relatively low cost.
 *
 */

/*
 * For CoverageUnion and CoverageSimplify, clean up
 * the start of a collection if things fail in mid-stream.
 */
static void
coverage_destroy_geoms(GEOSGeometry **geoms, uint32 ngeoms)
{
	if (!geoms) return;
	if (!ngeoms) return;
	for (uint32 i = 0; i < ngeoms; i++)
	{
		if(geoms[i])
			GEOSGeom_destroy_r(lwgeom_geos_context(), geoms[i]);
	}
}

#if POSTGIS_GEOS_VERSION >= 31200

/*
 * Map input rows to members of the result collection. GEOS coverage
 * operations do not always retain the SRID of the input polygons.
 */
typedef struct {
	bool	isdone;
	bool	isnull;
	int32_t srid;
	LWCOLLECTION *geom;
	int64   idx[0];
	/* variable length */
} coverage_context;

/*
 * For CoverageIsValid and CoverageSimplify, read the context
 * out of the WindowObject.
 */
static coverage_context *
coverage_context_fetch(WindowObject winobj, int64 rowcount)
{
	size_t ctx_size = sizeof(coverage_context) + rowcount * sizeof(int64);
	coverage_context *ctx = (coverage_context*) WinGetPartitionLocalMemory(
		winobj, ctx_size);
	return ctx;
}

/*
 * For CoverageIsValid and CoverageSimplify, read all the
 * geometries in this partition and form a GEOS geometry
 * collection out of them.
 */
static GEOSGeometry*
coverage_read_partition_into_collection(
	WindowObject winobj,
	coverage_context* context)
{
	int64 rowcount = WinGetPartitionRowCount(winobj);
	GEOSGeometry* geos;
	GEOSGeometry** geoms;
	uint32 i, ngeoms = 0, gtype;

	/* Read in all the geometries in this partition */
	geoms = palloc(rowcount * sizeof(GEOSGeometry*));
	for (i = 0; i < rowcount; i++)
	{
		GSERIALIZED* gser;
		bool isnull, isout;
		bool isempty, ispolygonal;
		int32_t srid;
		Datum d;

		/* Read geometry in first argument */
		d = WinGetFuncArgInPartition(winobj, 0, i,
				WINDOW_SEEK_HEAD, false, &isnull, &isout);

		/*
		 * The input to the GEOS function will be smaller than
		 * the input to this window, since we will not feed
		 * GEOS nulls or empties. So we need to maintain a
		 * map (context->idx) from the window position of the
		 * input to the GEOS position, so we can put the
		 * right result in the output stream. Things we want to
		 * skip get an index of -1.
		 */

		/* Skip NULL inputs and move on */
		if (isnull)
		{
			context->idx[i] = -1;
			continue;
		}

		gser = (GSERIALIZED*)PG_DETOAST_DATUM(d);
		gtype = gserialized_get_type(gser);
		isempty = gserialized_is_empty(gser);
		ispolygonal = (gtype == MULTIPOLYGONTYPE) || (gtype == POLYGONTYPE);

		/* Skip empty or non-polygonal inputs */
		if (isempty || !ispolygonal)
		{
			context->idx[i] = -1;
			continue;
		}

		/* Skip failed inputs */
		geos = POSTGIS2GEOS(gser);
		if (!geos)
		{
			context->idx[i] = -1;
			continue;
		}

		geoms[ngeoms] = geos;
		srid = gserialized_get_srid(gser);
		if (ngeoms == 0)
			context->srid = srid;
		else if (srid != context->srid)
		{
			coverage_destroy_geoms(geoms, ngeoms + 1);
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("Coverage requires matching SRIDs (%d and %d)", context->srid, srid)));
		}

		context->idx[i] = ngeoms;
		ngeoms++;
	}

	/*
	 * Create the GEOS input collection! The new
	 * collection takes ownership of the input GEOSGeometry
	 * objects, leaving just the geoms array, which
	 * will be cleaned up on function exit.
	 */
	geos = GEOSGeom_createCollection_r(lwgeom_geos_context(), GEOS_GEOMETRYCOLLECTION, geoms, ngeoms);

	/*
	 * If the creation failed, the objects will still be
	 * hanging around, so clean them up first. Should
	 * never happen, really.
	 */
	if (!geos)
	{
		coverage_destroy_geoms(geoms, ngeoms);
		return NULL;
	}

	pfree(geoms);
	return geos;
}


/*
 * The coverage_window_calculation function is just
 * the shared machinery of the two window functions
 * CoverageIsValid and CoverageSimplify which are almost
 * the same except the GEOS function they call. That
 * operating mode is controlled with this enumeration.
 */
enum {
	 COVERAGE_SIMPLIFY = 0
	,COVERAGE_ISVALID  = 1
#if POSTGIS_GEOS_VERSION >= 31400
	,COVERAGE_CLEAN    = 2
#endif
};

#if POSTGIS_GEOS_VERSION >= 31400

static char * overlapMergeStrategies[] = {
    /* Merge strategy that chooses polygon with longest common border */
    "MERGE_LONGEST_BORDER",
    /* Merge strategy that chooses polygon with maximum area */
    "MERGE_MAX_AREA",
    /* Merge strategy that chooses polygon with minimum area */
    "MERGE_MIN_AREA",
    /* Merge strategy that chooses polygon with smallest input index */
    "MERGE_MIN_INDEX"
};

static int
coverage_merge_strategy(const char *strategy)
{
	size_t stratLen = sizeof(overlapMergeStrategies) / sizeof(overlapMergeStrategies[0]);
	for (size_t i = 0; i < stratLen; i++)
	{
		if (strcasecmp(strategy, overlapMergeStrategies[i]) == 0)
		{
			return i;
		}
	}
	return -1;
}

#endif

/*
 * This calculation is shared by both coverage operations
 * since they have the same pattern of "consume collection,
 * return collection", and are both window functions.
 */
static Datum
coverage_window_calculation(PG_FUNCTION_ARGS, int mode)
{
	WindowObject winobj = PG_WINDOW_OBJECT();
	int64 curpos = WinGetCurrentPosition(winobj);
	int64 rowcount = WinGetPartitionRowCount(winobj);
	coverage_context *context = coverage_context_fetch(winobj, rowcount);
	GSERIALIZED* result;
	MemoryContext uppercontext = fcinfo->flinfo->fn_mcxt;
	MemoryContext oldcontext;
	const LWGEOM* subgeom;

	if (!context->isdone)
	{
		bool isnull;
		GEOSGeometry *output = NULL;
		GEOSGeometry *input = NULL;
		Datum d;

		if (!fcinfo->flinfo)
			elog(ERROR, "%s: Could not find upper context", __func__);

		if (rowcount == 0)
		{
			context->isdone = true;
			context->isnull = true;
			PG_RETURN_NULL();
		}

		lwgeom_geos_init(lwpgnotice);

		input = coverage_read_partition_into_collection(winobj, context);
		if (!input)
			return handle_geos_error(fcinfo, "Failed to create collection");

		/* Run the correct GEOS function for the calling mode */
		if (mode == COVERAGE_SIMPLIFY)
		{
			bool simplifyBoundary = true;
			double tolerance = 0.0;

			d = WinGetFuncArgCurrent(winobj, 1, &isnull);
			if (!isnull) tolerance = DatumGetFloat8(d);

			d = WinGetFuncArgCurrent(winobj, 2, &isnull);
			/* The third SQL argument is boolean, which matters on 32-bit builds. */
			if (!isnull)
				simplifyBoundary = DatumGetBool(d);

			/* GEOSCoverageSimplifyVW is "preserveBoundary" so we invert simplifyBoundary */
			output = GEOSCoverageSimplifyVW_r(lwgeom_geos_context(), input, tolerance, !simplifyBoundary);
		}
		else if (mode == COVERAGE_ISVALID)
		{
			double tolerance = 0.0;
			d = WinGetFuncArgCurrent(winobj, 1, &isnull);
			if (!isnull) tolerance = DatumGetFloat8(d);
			GEOSCoverageIsValid_r(lwgeom_geos_context(), input, tolerance, &output);
		}

#if POSTGIS_GEOS_VERSION >= 31400

		else if (mode == COVERAGE_CLEAN)
		{
			double snappingDistance = 0.0;
			double gapMaximumWidth = 0.0;
			text *overlapMergeStrategyText;
			int overlapMergeStrategy;
			GEOSCoverageCleanParams *params = NULL;

			d = WinGetFuncArgCurrent(winobj, 1, &isnull);
			if (!isnull) gapMaximumWidth = DatumGetFloat8(d);

			d = WinGetFuncArgCurrent(winobj, 2, &isnull);
			if (!isnull) snappingDistance = DatumGetFloat8(d);

			d = WinGetFuncArgCurrent(winobj, 3, &isnull);
			if (!isnull)
			{
				overlapMergeStrategyText = DatumGetTextP(d);
				overlapMergeStrategy = coverage_merge_strategy(text_to_cstring(overlapMergeStrategyText));
			}
			else
			{
				overlapMergeStrategy = 0; /* Default to MERGE_LONGEST_BORDER */
			}
			if (overlapMergeStrategy < 0)
			{
				GEOSGeom_destroy_r(lwgeom_geos_context(), input);
				return handle_geos_error(fcinfo, "Invalid OverlapMergeStrategy");
			}

			params = GEOSCoverageCleanParams_create_r(lwgeom_geos_context());
			GEOSCoverageCleanParams_setGapMaximumWidth_r(lwgeom_geos_context(), params, gapMaximumWidth);
			GEOSCoverageCleanParams_setSnappingDistance_r(lwgeom_geos_context(), params, snappingDistance);
			if (!GEOSCoverageCleanParams_setOverlapMergeStrategy_r(
				lwgeom_geos_context(), params, overlapMergeStrategy))
			{
				GEOSCoverageCleanParams_destroy_r(lwgeom_geos_context(), params);
				GEOSGeom_destroy_r(lwgeom_geos_context(), input);
				return handle_geos_error(fcinfo, "Invalid OverlapMergeStrategy");
			}

			output = GEOSCoverageCleanWithParams_r(lwgeom_geos_context(), input, params);
			GEOSCoverageCleanParams_destroy_r(lwgeom_geos_context(), params);
		}
#endif
		else
		{
			elog(ERROR, "Unknown mode, never get here");
		}

		GEOSGeom_destroy_r(lwgeom_geos_context(), input);

		if (!output)
		{
			return handle_geos_error(fcinfo, "Failed to process collection");
		}

		oldcontext = MemoryContextSwitchTo(uppercontext);
		context->geom = (LWCOLLECTION *)GEOS2LWGEOM(output, GEOSHasZ_r(lwgeom_geos_context(), output));
		MemoryContextSwitchTo(oldcontext);
		GEOSGeom_destroy_r(lwgeom_geos_context(), output);

		context->isdone = true;
	}

	/* Bomb out of any errors */
	if (context->isnull)
		PG_RETURN_NULL();

	/* Propagate the null entries */
	if (context->idx[curpos] < 0)
		PG_RETURN_NULL();

	/*
	 * Geometry serialization is not const-safe! (we
	 * calculate bounding boxes on demand) so we need
	 * to make sure we have a persistent context when
	 * we call the serialization, lest we create dangling
	 * pointers in the object. It's possible we could
	 * ignore them, skip the manual lwcollection_free
	 * and let the aggcontext deletion take
	 * care of the memory.
	 */
	oldcontext = MemoryContextSwitchTo(uppercontext);
	subgeom = lwcollection_getsubgeom(context->geom, context->idx[curpos]);
	if (mode == COVERAGE_ISVALID && lwgeom_is_empty(subgeom))
	{
		result = NULL;
	}
	else
	{
		result = geometry_serialize((LWGEOM*)subgeom);
		gserialized_set_srid(result, context->srid);
	}
	MemoryContextSwitchTo(oldcontext);

	/* When at the end of the partition, release the */
	/* simplified collection we have been reading. */
	if (curpos == rowcount - 1)
		lwcollection_free(context->geom);

	if (!result) PG_RETURN_NULL();

	PG_RETURN_POINTER(result);

}
#endif /* POSTGIS_GEOS_VERSION >= 31200 */


extern Datum ST_CoverageSimplify(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_CoverageSimplify);
Datum ST_CoverageSimplify(PG_FUNCTION_ARGS)
{
#if POSTGIS_GEOS_VERSION < 31200

	lwpgerror("The GEOS version this PostGIS binary "
		"was compiled against (%d) not include "
		"'GEOSCoverageSimplifyVW' function (3.12 or greater required)",
		POSTGIS_GEOS_VERSION);
	PG_RETURN_NULL();

#else /* POSTGIS_GEOS_VERSION >= 31200 */

	return coverage_window_calculation(fcinfo, COVERAGE_SIMPLIFY);

#endif
}


extern Datum ST_CoverageInvalidEdges(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_CoverageInvalidEdges);
Datum ST_CoverageInvalidEdges(PG_FUNCTION_ARGS)
{
#if POSTGIS_GEOS_VERSION < 31200

	lwpgerror("The GEOS version this PostGIS binary "
		"was compiled against (%d) does not include "
		"'GEOSCoverageIsValid' function (3.12 or greater required)",
		POSTGIS_GEOS_VERSION);
	PG_RETURN_NULL();

#else /* POSTGIS_GEOS_VERSION >= 31200 */

	return coverage_window_calculation(fcinfo, COVERAGE_ISVALID);

#endif
}

extern Datum ST_CoverageClean(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_CoverageClean);
Datum ST_CoverageClean(PG_FUNCTION_ARGS)
{
#if POSTGIS_GEOS_VERSION < 31400

	lwpgerror("The GEOS version this PostGIS binary "
		"was compiled against (%d) not include "
		"'GEOSCoverageClean' function (3.14 or greater required)",
		POSTGIS_GEOS_VERSION);
	PG_RETURN_NULL();

#else /* POSTGIS_GEOS_VERSION >= 31400 */

	return coverage_window_calculation(fcinfo, COVERAGE_CLEAN);

#endif
}

/**********************************************************************
 * ST_CoverageUnion(geometry[])
 *
 */

Datum ST_CoverageUnion(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_CoverageUnion);
Datum ST_CoverageUnion(PG_FUNCTION_ARGS)
{
	GSERIALIZED *result = NULL;

	Datum value;
	bool isnull;

	GEOSGeometry **geoms = NULL;
	GEOSGeometry *geos = NULL;
	GEOSGeometry *geos_result = NULL;
	uint32 ngeoms = 0;
	int srid = SRID_UNKNOWN;

	ArrayType *array = PG_GETARG_ARRAYTYPE_P(0);
	uint32 nelems = ArrayGetNItems(ARR_NDIM(array), ARR_DIMS(array));
	ArrayIterator iterator = array_create_iterator(array, 0, NULL);

	/* Return null on 0-elements input array */
	if (nelems == 0)
		PG_RETURN_NULL();

	/* Convert all geometries into GEOSGeometry array */
	geoms = palloc(sizeof(GEOSGeometry *) * nelems);

	lwgeom_geos_init(lwpgnotice);

	while (array_iterate(iterator, &value, &isnull))
	{
		GSERIALIZED *gser;
		/* Omit nulls */
		if (isnull) continue;

		/* Omit empty */
		gser = (GSERIALIZED *)DatumGetPointer(value);
		if (gserialized_is_empty(gser)) continue;

		/* Get SRID from first non-null element */
		if (srid == SRID_UNKNOWN)
			srid = gserialized_get_srid(gser);

		/* Omit unconvertible */
		geos = POSTGIS2GEOS(gser);
		if (!geos) continue;

		geoms[ngeoms++] = geos;
	}
	array_free_iterator(iterator);

	if (ngeoms == 0)
	{
		PG_RETURN_NULL();
	}

	geos = GEOSGeom_createCollection_r(lwgeom_geos_context(), GEOS_GEOMETRYCOLLECTION, geoms, ngeoms);

	if (!geos)
	{
		coverage_destroy_geoms(geoms, ngeoms);
		return handle_geos_error(fcinfo, "Geometry could not be converted");
	}

	GEOSSetSRID_r(lwgeom_geos_context(), geos, srid);

	geos_result = GEOSCoverageUnion_r(lwgeom_geos_context(), geos);
	GEOSGeom_destroy_r(lwgeom_geos_context(), geos);
	if (!geos_result)
		return handle_geos_error(fcinfo, "Error computing coverage union");

	result = GEOS2POSTGIS(geos_result, LW_FALSE);
	GEOSGeom_destroy_r(lwgeom_geos_context(), geos_result);

	PG_RETURN_POINTER(result);
}


/**********************************************************************
 * ST_CoverageEdges(geometry, edgetype)
 * ST_CoverageEdges(geometry[], edgetype)
 *
 */

Datum ST_CoverageEdges(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_CoverageEdges);
Datum ST_CoverageEdges(PG_FUNCTION_ARGS)
{
#if POSTGIS_GEOS_VERSION < 31500
	lwpgerror("The GEOS version this PostGIS binary "
	          "was compiled against (%d) doesn't support "
	          "'ST_CoverageEdges' function (3.15.0+ required)",
	          POSTGIS_GEOS_VERSION);
	PG_RETURN_NULL();
#else
	GSERIALIZED *result = NULL;
	GSERIALIZED *gser = PG_GETARG_GSERIALIZED_P(0);
	int edgetype = PG_GETARG_INT32(1);
	GEOSGeometry *geos = NULL;
	GEOSGeometry *geos_result = NULL;

	if (gserialized_is_empty(gser))
		PG_RETURN_NULL();

	lwgeom_geos_init(lwpgnotice);

	geos = POSTGIS2GEOS(gser);
	if (!geos)
		return handle_geos_error(fcinfo, "Geometry could not be converted");

	geos_result = GEOSCoverageEdges_r(lwgeom_geos_context(), geos, edgetype);
	GEOSGeom_destroy_r(lwgeom_geos_context(), geos);
	if (!geos_result)
		return handle_geos_error(fcinfo, "Error computing coverage edges");

	result = GEOS2POSTGIS(geos_result, LW_FALSE);
	GEOSGeom_destroy_r(lwgeom_geos_context(), geos_result);

	PG_RETURN_POINTER(result);
#endif
}

Datum ST_CoverageEdges_array(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_CoverageEdges_array);
Datum ST_CoverageEdges_array(PG_FUNCTION_ARGS)
{
#if POSTGIS_GEOS_VERSION < 31500
	lwpgerror("The GEOS version this PostGIS binary "
	          "was compiled against (%d) doesn't support "
	          "'ST_CoverageEdges' function (3.15.0+ required)",
	          POSTGIS_GEOS_VERSION);
	PG_RETURN_NULL();
#else
	GSERIALIZED *result = NULL;
	int edgetype = PG_GETARG_INT32(1);

	Datum value;
	bool isnull;

	GEOSGeometry **geoms = NULL;
	GEOSGeometry *geos = NULL;
	GEOSGeometry *geos_result = NULL;
	uint32 ngeoms = 0;
	int srid = SRID_UNKNOWN;

	ArrayType *array = PG_GETARG_ARRAYTYPE_P(0);
	uint32 nelems = ArrayGetNItems(ARR_NDIM(array), ARR_DIMS(array));
	ArrayIterator iterator = array_create_iterator(array, 0, NULL);

	/* Return null on 0-elements input array */
	if (nelems == 0)
		PG_RETURN_NULL();

	/* Convert all geometries into GEOSGeometry array */
	geoms = palloc(sizeof(GEOSGeometry *) * nelems);

	lwgeom_geos_init(lwpgnotice);

	while (array_iterate(iterator, &value, &isnull))
	{
		GSERIALIZED *gser;
		/* Omit nulls */
		if (isnull) continue;

		/* Omit empty */
		gser = (GSERIALIZED *)DatumGetPointer(value);
		if (gserialized_is_empty(gser)) continue;

		/* Get SRID from first non-null element */
		if (srid == SRID_UNKNOWN)
			srid = gserialized_get_srid(gser);

		/* Omit unconvertible */
		geos = POSTGIS2GEOS(gser);
		if (!geos) continue;

		geoms[ngeoms++] = geos;
	}
	array_free_iterator(iterator);

	if (ngeoms == 0)
	{
		PG_RETURN_NULL();
	}

	geos = GEOSGeom_createCollection_r(lwgeom_geos_context(), GEOS_GEOMETRYCOLLECTION, geoms, ngeoms);

	if (!geos)
	{
		coverage_destroy_geoms(geoms, ngeoms);
		return handle_geos_error(fcinfo, "Geometry could not be converted");
	}

	GEOSSetSRID_r(lwgeom_geos_context(), geos, srid);

	geos_result = GEOSCoverageEdges_r(lwgeom_geos_context(), geos, edgetype);
	GEOSGeom_destroy_r(lwgeom_geos_context(), geos);
	if (!geos_result)
		return handle_geos_error(fcinfo, "Error computing coverage edges");

	result = GEOS2POSTGIS(geos_result, LW_FALSE);
	GEOSGeom_destroy_r(lwgeom_geos_context(), geos_result);

	PG_RETURN_POINTER(result);
#endif
}


extern Datum ST_MinimumSpanningTree(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_MinimumSpanningTree);
Datum ST_MinimumSpanningTree(PG_FUNCTION_ARGS)
{
#if POSTGIS_GEOS_VERSION < 31500
	lwpgerror("The GEOS version this PostGIS binary "
	          "was compiled against (%d) doesn't support "
	          "'ST_MinimumSpanningTree' function (3.15.0+ required)",
	          POSTGIS_GEOS_VERSION);
	PG_RETURN_NULL();
#else

	WindowObject win_obj = PG_WINDOW_OBJECT();
	uint32_t row = WinGetCurrentPosition(win_obj);
	uint32_t ngeoms = WinGetPartitionRowCount(win_obj);
	cluster_context* context = fetch_cluster_context(win_obj, ngeoms);

	if (row == 0) /* beginning of the partition; do all of the work now */
	{
		uint32_t i;
		GEOSGeometry** geoms = palloc(ngeoms * sizeof(GEOSGeometry*));
		size_t* cluster_ids;

		context->is_error = LW_TRUE; /* until proven otherwise */

		lwgeom_geos_init(lwpgnotice);

		for (i = 0; i < ngeoms; i++)
		{
			bool geom_is_null;
			geoms[i] = read_geos_from_partition(win_obj, i, &geom_is_null);

			if (!geoms[i])
			{
				lwpgerror("Error reading geometry.");
				PG_RETURN_NULL();
			}

			context->clusters[i].is_null = geom_is_null;
			/* If read_geos_from_partition returned a value (even empty) for a
			   non-null input, we keep it. If it was null, is_null is true. */
		}

		/* Call GEOS */
		/* Note: GEOSMinimumSpanningTree signature assumed:
		   size_t* GEOSMinimumSpanningTree(GEOSGeometry* const* geoms, size_t ngeoms);
		*/
		cluster_ids =
		    GEOSMinimumSpanningTree_r(lwgeom_geos_context(), (const GEOSGeometry *const *)geoms, ngeoms);

		if (cluster_ids)
		{
			context->is_error = LW_FALSE;
			for (i = 0; i < ngeoms; i++)
			{
				context->clusters[i].cluster_id = (uint32_t)cluster_ids[i];
			}
			/* Release the array returned by GEOS */
			GEOSFree_r(lwgeom_geos_context(), cluster_ids);
		}
		else
		{
			/* Usually GEOS functions return NULL on error, but also check for context error */
			/* However, if ngeoms is 0, it might return NULL but that's handled by loop */
			/* If GEOS failed, we error out */
			if (ngeoms > 0)
				lwpgerror("GEOSMinimumSpanningTree failed");
			else
				context->is_error = LW_FALSE; /* Empty set is fine */
		}

		for (i = 0; i < ngeoms; i++)
		{
			if (geoms[i])
				GEOSGeom_destroy_r(lwgeom_geos_context(), geoms[i]);
		}
		pfree(geoms);

		if (context->is_error)
		{
			lwpgerror("Error during MST clustering");
			PG_RETURN_NULL();
		}
	}

	if (context->clusters[row].is_null)
		PG_RETURN_NULL();

	PG_RETURN_INT32(context->clusters[row].cluster_id);
#endif
}
