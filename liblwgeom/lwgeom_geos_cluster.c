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
 * Copyright 2015-2016 Daniel Baston <dbaston@gmail.com>
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include <string.h>
#include "liblwgeom.h"
#include "liblwgeom_internal.h"
#include "lwgeom_log.h"
#include "lwgeom_geos.h"
#include "lwunionfind.h"
#include "lwtree.h"
#include "measures.h"

static const int STRTREE_NODE_CAPACITY = 10;

/* Utility struct used to accumulate items in GEOSSTRtree_query callback */
struct QueryContext
{
	void** items_found;
	uint32_t items_found_size;
	uint32_t num_items_found;
};

/* Utility struct to keep GEOSSTRtree and associated structures to be freed after use */
struct STRTree
{
	GEOSSTRtree *tree;
	/* Optional geometries owned by callers that index LWGEOM envelopes. */
	GEOSGeometry **envelopes;
	uint32_t *geom_ids;
	uint32_t num_geoms;
};

struct DBSCANIndex {
	GEOSContextHandle_t context;
	GEOSSTRtree *tree;
	GEOSGeometry **envelopes;
	GEOSGeometry *query;
	uint32_t num_envelopes;
	uint32_t *geom_ids;
	bool geos_error;
};

static int combine_geometries(UNIONFIND *uf,
			      void **geoms,
			      uint32_t num_geoms,
			      void ***clustersGeoms,
			      uint32_t *num_clusters,
			      uint8_t is_lwgeom);

/** Make an index holding the input geometries' array indices. */
static struct STRTree
make_strtree(GEOSGeometry **geoms, uint32_t num_geoms)
{
	struct STRTree tree = {0};

	tree.tree = GEOSSTRtree_create_r(lwgeom_geos_context(), STRTREE_NODE_CAPACITY);
	if (!tree.tree)
		return tree;

	tree.geom_ids = lwalloc(num_geoms * sizeof(uint32_t));
	for (uint32_t i = 0; i < num_geoms; i++)
	{
		tree.geom_ids[i] = i;
		GEOSSTRtree_insert_r(lwgeom_geos_context(), tree.tree, geoms[i], &tree.geom_ids[i]);
	}
	return tree;
}

static void
destroy_strtree(struct STRTree *tree)
{
	if (tree->tree)
		GEOSSTRtree_destroy_r(lwgeom_geos_context(), tree->tree);
	if (tree->envelopes)
	{
		for (uint32_t i = 0; i < tree->num_geoms; i++)
		{
			if (tree->envelopes[i])
				GEOSGeom_destroy_r(lwgeom_geos_context(), tree->envelopes[i]);
		}
		lwfree(tree->envelopes);
	}
	if (tree->geom_ids)
		lwfree(tree->geom_ids);
}

struct DBSCANIndex *
dbscan_index_create(void)
{
	struct DBSCANIndex *index = lwalloc(sizeof(*index));
	memset(index, 0, sizeof(*index));
	return index;
}

void
dbscan_index_destroy(struct DBSCANIndex *index)
{
	if (index->context)
	{
		if (index->tree)
			GEOSSTRtree_destroy_r(index->context, index->tree);
		if (index->query)
			GEOSGeom_destroy_r(index->context, index->query);
		for (uint32_t i = 0; i < index->num_envelopes; i++)
			GEOSGeom_destroy_r(index->context, index->envelopes[i]);
		GEOS_finish_r(index->context);
	}
	if (index->envelopes)
		lwfree(index->envelopes);
	if (index->geom_ids)
		lwfree(index->geom_ids);
	lwfree(index);
}

/* Insert and query have no status return. Capture their errors locally. */
static void
dbscan_index_error(const char *message, void *userdata)
{
	struct DBSCANIndex *index = userdata;
	(void)message;
	index->geos_error = true;
}

/* Two points suffice to encode the envelope. GEOS owns the sequence once
 * GEOSGeom_createLineString_r is called, including on failure. */
static GEOSGeometry *
dbscan_segment(GEOSContextHandle_t ctx, double x1, double y1, double x2, double y2)
{
	const double xy[] = {x1, y1, x2, y2};
	GEOSCoordSequence *seq = GEOSCoordSeq_copyFromBuffer_r(ctx, xy, 2, 0, 0);
	return seq ? GEOSGeom_createLineString_r(ctx, seq) : NULL;
}

static GEOSGeometry *
dbscan_envelope(GEOSContextHandle_t ctx, const LWGEOM *g)
{
	if (lwgeom_is_empty(g))
		return GEOSGeom_createEmptyPolygon_r(ctx);

	if (g->type == POINTTYPE)
	{
		const POINT2D *point = getPoint2d_cp(lwgeom_as_lwpoint(g)->point, 0);
		return GEOSGeom_createPointFromXY_r(ctx, point->x, point->y);
	}

	const GBOX *box = lwgeom_get_bbox(g);
	return box ? dbscan_segment(ctx, box->xmin, box->ymin, box->xmax, box->ymax) : NULL;
}

static bool
dbscan_index_build(struct DBSCANIndex *index, LWGEOM **geoms, uint32_t num_geoms)
{
	index->envelopes = lwalloc(num_geoms * sizeof(*index->envelopes));
	index->geom_ids = lwalloc(num_geoms * sizeof(*index->geom_ids));

	index->context = GEOS_init_r();
	if (!index->context)
		return false;
	GEOSContext_setErrorMessageHandler_r(index->context, dbscan_index_error, index);
	index->tree = GEOSSTRtree_create_r(index->context, STRTREE_NODE_CAPACITY);
	if (!index->tree)
		return false;

	for (uint32_t i = 0; i < num_geoms; i++)
	{
		GEOSGeometry *envelope = dbscan_envelope(index->context, geoms[i]);
		if (!envelope)
			return false;
		index->envelopes[index->num_envelopes++] = envelope;
		index->geom_ids[i] = i;
		GEOSSTRtree_insert_r(index->context, index->tree, envelope, &index->geom_ids[i]);
		if (index->geos_error)
			return false;
	}
	return true;
}

static void
query_accumulate(void* item, void* userdata)
{
	struct QueryContext *cxt = userdata;
	if (!cxt->items_found)
	{
		cxt->items_found_size = 8;
		cxt->items_found = lwalloc(cxt->items_found_size * sizeof(void*));
	}

	if (cxt->num_items_found >= cxt->items_found_size)
	{
		cxt->items_found_size = 2 * cxt->items_found_size;
		cxt->items_found = lwrealloc(cxt->items_found, cxt->items_found_size * sizeof(void*));
	}
	cxt->items_found[cxt->num_items_found++] = item;
}

/* Identify intersecting geometries and mark them as being in the same set */
int
union_intersecting_pairs(GEOSGeometry** geoms, uint32_t num_geoms, UNIONFIND* uf)
{
	uint32_t p, i;
	struct STRTree tree;
	struct QueryContext cxt =
	{
		.items_found = NULL,
		.num_items_found = 0,
		.items_found_size = 0
	};
	int success = LW_SUCCESS;

	if (num_geoms <= 1)
		return LW_SUCCESS;

	tree = make_strtree(geoms, num_geoms);
	if (tree.tree == NULL)
	{
		destroy_strtree(&tree);
		return LW_FAILURE;
	}

	for (p = 0; p < num_geoms; p++)
	{
		const GEOSPreparedGeometry* prep = NULL;

		if (!geoms[p] || GEOSisEmpty_r(lwgeom_geos_context(), geoms[p]))
			continue;

		cxt.num_items_found = 0;
		GEOSSTRtree_query_r(lwgeom_geos_context(), tree.tree, geoms[p], &query_accumulate, &cxt);

		for (i = 0; i < cxt.num_items_found; i++)
		{
			uint32_t q = *((uint32_t*) cxt.items_found[i]);

			if (p != q && UF_find(uf, p) != UF_find(uf, q))
			{
				int geos_type = GEOSGeomTypeId_r(lwgeom_geos_context(), geoms[p]);
				int geos_result;

				/* Don't build prepared a geometry around a Point or MultiPoint -
				 * there are some problems in the implementation, and it's not clear
				 * there would be a performance benefit in any case.  (See #3433)
				 */
				if (geos_type != GEOS_POINT && geos_type != GEOS_MULTIPOINT)
				{
					/* Lazy initialize prepared geometry */
					if (prep == NULL)
					{
						prep = GEOSPrepare_r(lwgeom_geos_context(), geoms[p]);
						if (!prep)
						{
							success = LW_FAILURE;
							break;
						}
					}
					geos_result = GEOSPreparedIntersects_r(lwgeom_geos_context(), prep, geoms[q]);
				}
				else
				{
					geos_result = GEOSIntersects_r(lwgeom_geos_context(), geoms[p], geoms[q]);
				}
				if (geos_result > 1)
				{
					success = LW_FAILURE;
					break;
				}
				else if (geos_result)
				{
					UF_union(uf, p, q);
				}
			}
		}

		if (prep)
			GEOSPreparedGeom_destroy_r(lwgeom_geos_context(), prep);

		if (!success)
			break;
	}

	if (cxt.items_found)
		lwfree(cxt.items_found);

	destroy_strtree(&tree);
	return success;
}



/*
 * Identify geometries that match the relate pattern
 * and mark them as being in the same set
 */
int
union_related_pairs(
	GEOSGeometry** geoms,
	uint32_t num_geoms,
	const char* matrix,
	UNIONFIND* uf)
{
#if POSTGIS_GEOS_VERSION >= 31300
	int success = LW_SUCCESS;
	uint32_t p, i;
	struct STRTree tree;
	struct QueryContext cxt =
	{
		.items_found = NULL,
		.num_items_found = 0,
		.items_found_size = 0
	};

	if (num_geoms <= 1)
		return LW_SUCCESS;

	tree = make_strtree(geoms, num_geoms);
	if (tree.tree == NULL)
	{
		destroy_strtree(&tree);
		return LW_FAILURE;
	}

	for (p = 0; p < num_geoms; p++)
	{
		const GEOSPreparedGeometry* prep = NULL;

		if (!geoms[p] || GEOSisEmpty_r(lwgeom_geos_context(), geoms[p]))
			continue;

		cxt.num_items_found = 0;
		GEOSSTRtree_query_r(lwgeom_geos_context(), tree.tree, geoms[p], &query_accumulate, &cxt);

		/*
		 * II BI EI
		 * IB BB EB
		 * IE BE EE
		 */
		for (i = 0; i < cxt.num_items_found; i++)
		{
			uint32_t q = *((uint32_t*) cxt.items_found[i]);

			if (p != q && UF_find(uf, p) != UF_find(uf, q))
			{
				int geos_result;

				if (prep == NULL)
				{
					prep = GEOSPrepare_r(lwgeom_geos_context(), geoms[p]);
					if (!prep)
					{
						success = LW_FAILURE;
						break;
					}
				}
				geos_result =
				    GEOSPreparedRelatePattern_r(lwgeom_geos_context(), prep, geoms[q], matrix);

				if (geos_result > 1)
				{
					success = LW_FAILURE;
					break;
				}
				else if (geos_result)
				{
					UF_union(uf, p, q);
				}
			}
		}

		if (prep)
			GEOSPreparedGeom_destroy_r(lwgeom_geos_context(), prep);

		if (!success)
			break;
	}

	if (cxt.items_found)
		lwfree(cxt.items_found);

	destroy_strtree(&tree);
	return success;

#else /* POSTGIS_GEOS_VERSION >= 31300 */
	return LW_FAILURE;
#endif
}


/** Takes an array of GEOSGeometry* and constructs an array of GEOSGeometry*, where each element in the constructed
 *  array is a GeometryCollection representing a set of interconnected geometries. Caller is responsible for
 *  freeing the input array, but not for destroying the GEOSGeometry* items inside it.  */
int
cluster_intersecting(GEOSGeometry** geoms, uint32_t num_geoms, GEOSGeometry*** clusterGeoms, uint32_t* num_clusters)
{
	int cluster_success;
	UNIONFIND* uf = UF_create(num_geoms);

	if (union_intersecting_pairs(geoms, num_geoms, uf) == LW_FAILURE)
	{
		geos_destroy_array(num_geoms, geoms);
		UF_destroy(uf);
		return LW_FAILURE;
	}

	cluster_success = combine_geometries(uf, (void**) geoms, num_geoms, (void***) clusterGeoms, num_clusters, 0);
	UF_destroy(uf);
	return cluster_success;
}

/*
 * The STRtree filters whole geometries. For overlapping line boxes the
 * ordinary distance path can still compare every pair of segments. Index
 * the query line lazily and keep only one candidate tree at a time.
 */
static double
dbscan_distance(const LWGEOM *a, const LWGEOM *b, double eps, RECT_NODE **query)
{
	RECT_NODE *candidate;
	POINTARRAY first_a, first_b;
	DISTPTS dl;
	double distance;

	/* On short lines building the trees can cost more than the scan.
	 * Disjoint boxes already use the fast path in lw_dist2d_recursive. */
	if (a == b || a->type != LINETYPE || b->type != LINETYPE || ((const LWLINE *)a)->points->npoints < 64 ||
	    ((const LWLINE *)b)->points->npoints < 64 || !gbox_overlaps_2d(lwgeom_get_bbox(a), lwgeom_get_bbox(b)))
		return lwgeom_mindistance2d_tolerance(a, b, eps);

	/* Lines often meet near the start. Check one node's worth of
	 * segments before allocating either tree. The views borrow storage. */
	first_a = *((const LWLINE *)a)->points;
	first_b = *((const LWLINE *)b)->points;
	first_a.npoints = FP_MIN(first_a.npoints, RECT_NODE_SIZE + 1);
	first_b.npoints = FP_MIN(first_b.npoints, RECT_NODE_SIZE + 1);
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	dl.tolerance = eps;
	lw_dist2d_ptarray_ptarray(&first_a, &first_b, &dl);
	if (dl.distance <= eps)
		return dl.distance;

	if (!*query)
		*query = rect_tree_from_lwgeom(a);
	if (!*query)
		return lwgeom_mindistance2d_tolerance(a, b, eps);

	/* A line consisting only of zero-length segments has no tree. */
	candidate = rect_tree_from_lwgeom(b);
	if (!candidate)
		return lwgeom_mindistance2d_tolerance(a, b, eps);

	/* The tree calls lw_dist2d_seg_seg with the second leaf first. */
	distance = rect_tree_distance_tree(candidate, *query, eps);
	rect_tree_free(candidate);
	return distance;
}

static int
dbscan_update_context(struct DBSCANIndex *index, struct QueryContext *cxt, LWGEOM **geoms, uint32_t p, double eps)
{
	cxt->num_items_found = 0;

	LW_ON_INTERRUPT(return LW_FAILURE);

	if (geoms[p]->type == POINTTYPE)
	{
		const POINT2D* pt = getPoint2d_cp(lwgeom_as_lwpoint(geoms[p])->point, 0);
		index->query = dbscan_segment(index->context, pt->x - eps, pt->y - eps, pt->x + eps, pt->y + eps);
	} else {
		const GBOX* box = lwgeom_get_bbox(geoms[p]);
		if (!box)
			return LW_FAILURE;
		index->query =
		    dbscan_segment(index->context, box->xmin - eps, box->ymin - eps, box->xmax + eps, box->ymax + eps);
	}

	if (!index->query)
		return LW_FAILURE;

	GEOSSTRtree_query_r(index->context, index->tree, index->query, &query_accumulate, cxt);
	GEOSGeom_destroy_r(index->context, index->query);
	index->query = NULL;
	return index->geos_error ? LW_FAILURE : LW_SUCCESS;
}

/* Union p's cluster with q's cluster, if q is not a border point of another cluster.
 * Applicable to DBSCAN with minpoints > 1.
 */
static void
union_if_available(UNIONFIND *uf, uint32_t p, uint32_t q, uint8_t *is_in_core, uint8_t *in_a_cluster)
{
	if (in_a_cluster[q])
	{
		/* Can we merge p's cluster with q's cluster?  We can do this only
		 * if both p and q are considered _core_ points of their respective
		 * clusters.
		 */
		 if (is_in_core[q])
		 {
			 UF_union(uf, p, q);
		 }
	}
	else
	{
		UF_union(uf, p, q);
		in_a_cluster[q] = LW_TRUE;
	}
}

/* An optimized DBSCAN union for the case where min_points == 1.
 * If min_points == 1, then we don't care how many neighbors we find; we can union clusters
 * on the fly, as we go through the distance calculations.  This potentially allows us
 * to avoid some distance computations altogether.
 */
static int
union_dbscan_minpoints_1(struct DBSCANIndex *index,
			 LWGEOM **geoms,
			 uint32_t num_geoms,
			 UNIONFIND *uf,
			 double eps,
			 uint8_t **in_a_cluster_ret)
{
	uint32_t p, i;
	struct QueryContext cxt =
	{
		.items_found = NULL,
		.num_items_found = 0,
		.items_found_size = 0
	};
	int success = LW_SUCCESS;

	if (in_a_cluster_ret)
	{
		uint8_t *in_a_cluster = lwalloc(num_geoms * sizeof(uint8_t));
		for (i = 0; i < num_geoms; i++)
			in_a_cluster[i] = LW_TRUE;
		*in_a_cluster_ret = in_a_cluster;
	}

	if (num_geoms <= 1)
		return LW_SUCCESS;

	if (!dbscan_index_build(index, geoms, num_geoms))
		return LW_FAILURE;

	for (p = 0; p < num_geoms; p++)
	{
		RECT_NODE *query = NULL;
		int rv = LW_SUCCESS;
		if (lwgeom_is_empty(geoms[p]))
			continue;

		rv = dbscan_update_context(index, &cxt, geoms, p, eps);
		if (rv == LW_FAILURE)
		{
			success = LW_FAILURE;
			break;
		}
		for (i = 0; i < cxt.num_items_found; i++)
		{
			uint32_t q = *((uint32_t*) cxt.items_found[i]);

			if (UF_find(uf, p) != UF_find(uf, q))
			{
				double mindist = dbscan_distance(geoms[p], geoms[q], eps, &query);
				if (mindist == FLT_MAX)
				{
					success = LW_FAILURE;
					break;
				}

				if (mindist <= eps)
					UF_union(uf, p, q);
			}
		}
		rect_tree_free(query);
	}

	if (cxt.items_found)
		lwfree(cxt.items_found);


	return success;
}

static int
union_dbscan_general(struct DBSCANIndex *index,
		     LWGEOM **geoms,
		     uint32_t num_geoms,
		     UNIONFIND *uf,
		     double eps,
		     uint32_t min_points,
		     uint8_t **in_a_cluster_ret)
{
	uint32_t p, i;
	struct QueryContext cxt =
	{
		.items_found = NULL,
		.num_items_found = 0,
		.items_found_size = 0
	};
	int success = LW_SUCCESS;
	uint32_t* neighbors;
	uint8_t *in_a_cluster;
	uint8_t *is_in_core;

	in_a_cluster = lwalloc(num_geoms * sizeof(uint8_t));
	memset(in_a_cluster, 0, num_geoms * sizeof(uint8_t));

	if (in_a_cluster_ret)
		*in_a_cluster_ret = in_a_cluster;

	/* Bail if we don't even have enough inputs to make a cluster. */
	if (num_geoms < min_points)
	{
		if (!in_a_cluster_ret)
			lwfree(in_a_cluster);
		return LW_SUCCESS;
	}

	if (!dbscan_index_build(index, geoms, num_geoms))
	{
		if (!in_a_cluster_ret)
			lwfree(in_a_cluster);
		return LW_FAILURE;
	}

	is_in_core = lwalloc(num_geoms * sizeof(uint8_t));
	memset(is_in_core, 0, num_geoms * sizeof(uint8_t));
	neighbors = lwalloc(min_points * sizeof(uint32_t));

	for (p = 0; p < num_geoms; p++)
	{
		RECT_NODE *query = NULL;
		uint32_t num_neighbors = 0;
		int rv;

		if (lwgeom_is_empty(geoms[p]))
			continue;

		rv = dbscan_update_context(index, &cxt, geoms, p, eps);
		if (rv == LW_FAILURE)
		{
			success = LW_FAILURE;
			break;
		}

		/* We didn't find enough points to do anything, even if they are all within eps. */
		if (cxt.num_items_found < min_points)
			continue;

		for (i = 0; i < cxt.num_items_found; i++)
		{
			uint32_t q = *((uint32_t*) cxt.items_found[i]);

			if (num_neighbors >= min_points)
			{
				/* If we've already identified p as a core point, and it's already
				 * in the same cluster in q, then there's nothing to learn by
				 * computing the distance.
				 */
				if (UF_find(uf, p) == UF_find(uf, q))
					continue;

				/* Similarly, if q is already identified as a border point of another
				 * cluster, there's no point figuring out what the distance is.
				 */
				if (in_a_cluster[q] && !is_in_core[q])
					continue;
			}

			double mindist = dbscan_distance(geoms[p], geoms[q], eps, &query);
			if (mindist == FLT_MAX)
			{
				success = LW_FAILURE;
				break;
			}

			if (mindist <= eps)
			{
				/* If we haven't hit min_points yet, we don't know if we can union p and q.
				 * Just set q aside for now.
				 */
				if (num_neighbors < min_points)
				{
					neighbors[num_neighbors++] = q;

					/* If we just hit min_points, we can now union all of the neighbor geometries
					 * we've been saving.
					 */
					if (num_neighbors == min_points)
					{
						uint32_t j;
						is_in_core[p] = LW_TRUE;
						in_a_cluster[p] = LW_TRUE;
						for (j = 0; j < num_neighbors; j++)
						{
							union_if_available(uf, p, neighbors[j], is_in_core, in_a_cluster);
						}
					}
				}
				else
				{
					/* If we're above min_points, no need to store our neighbors, just go ahead
					 * and union them now.  This may allow us to cut out some distance
					 * computations.
					 */
					union_if_available(uf, p, q, is_in_core, in_a_cluster);
				}
			}
		}

		rect_tree_free(query);
		if (!success)
			break;
	}

	lwfree(neighbors);
	lwfree(is_in_core);

	/* Free in_a_cluster if we're not giving it to our caller */
	if (!in_a_cluster_ret)
		lwfree(in_a_cluster);

	if (cxt.items_found)
		lwfree(cxt.items_found);

	return success;
}

int
union_dbscan_with_index(struct DBSCANIndex *index,
			LWGEOM **geoms,
			uint32_t num_geoms,
			UNIONFIND *uf,
			double eps,
			uint32_t min_points,
			uint8_t **in_a_cluster_ret)
{
	if (min_points <= 1)
		return union_dbscan_minpoints_1(index, geoms, num_geoms, uf, eps, in_a_cluster_ret);
	else
		return union_dbscan_general(index, geoms, num_geoms, uf, eps, min_points, in_a_cluster_ret);
}

int
union_dbscan(LWGEOM **geoms,
	     uint32_t num_geoms,
	     UNIONFIND *uf,
	     double eps,
	     uint32_t min_points,
	     uint8_t **in_a_cluster_ret)
{
	struct DBSCANIndex *index = dbscan_index_create();
	int result = union_dbscan_with_index(index, geoms, num_geoms, uf, eps, min_points, in_a_cluster_ret);
	dbscan_index_destroy(index);
	return result;
}

/** Takes an array of LWGEOM* and constructs an array of LWGEOM*, where each element in the constructed array is a
 *  GeometryCollection representing a set of geometries separated by no more than the specified tolerance. Caller is
 *  responsible for freeing the input array, but not the LWGEOM* items inside it. */
int
cluster_within_distance_with_index(struct DBSCANIndex *index,
				   LWGEOM **geoms,
				   uint32_t num_geoms,
				   double tolerance,
				   LWGEOM ***clusterGeoms,
				   uint32_t *num_clusters)
{
	int cluster_success;
	UNIONFIND* uf = UF_create(num_geoms);

	if (union_dbscan_with_index(index, geoms, num_geoms, uf, tolerance, 1, NULL) == LW_FAILURE)
	{
		UF_destroy(uf);
		return LW_FAILURE;
	}

	cluster_success = combine_geometries(uf, (void**) geoms, num_geoms, (void***) clusterGeoms, num_clusters, 1);
	UF_destroy(uf);
	return cluster_success;
}

int
cluster_within_distance(LWGEOM **geoms,
			uint32_t num_geoms,
			double tolerance,
			LWGEOM ***clusterGeoms,
			uint32_t *num_clusters)
{
	struct DBSCANIndex *index = dbscan_index_create();
	int result = cluster_within_distance_with_index(index, geoms, num_geoms, tolerance, clusterGeoms, num_clusters);
	dbscan_index_destroy(index);
	return result;
}
/* The tree indexes geocentric X/Y envelopes. Check Z before calculating
 * distances. An ellipsoid's smallest metric factor is b²/a for an oblate
 * spheroid (a²/b for a prolate one), and a unit chord is no longer than its
 * central angle. This gives a conservative expansion for meter distances. */
static int
union_geography_pairs_work(LWGEOM **geoms,
			   uint32_t count,
			   UNIONFIND *uf,
			   const SPHEROID *s,
			   double tolerance,
			   double expansion,
			   struct STRTree *tree,
			   struct QueryContext *query,
			   GBOX *boxes)
{
	tree->tree = GEOSSTRtree_create_r(lwgeom_geos_context(), STRTREE_NODE_CAPACITY);
	if (!tree->tree)
		return LW_FAILURE;

	tree->envelopes = lwalloc0(count * sizeof(*tree->envelopes));
	tree->geom_ids = lwalloc(count * sizeof(*tree->geom_ids));
	tree->num_geoms = count;
	for (uint32_t i = 0; i < count; i++)
	{
		const GBOX *box;
		LW_ON_INTERRUPT(return LW_FAILURE);
		if (lwgeom_is_empty(geoms[i]))
			continue;
		box = lwgeom_get_bbox(geoms[i]);
		if (!box)
			return LW_FAILURE;
		boxes[i] = *box;
		tree->geom_ids[i] = i;
		tree->envelopes[i] = make_geos_segment(box->xmin, box->ymin, box->xmax, box->ymax);
		if (!tree->envelopes[i])
			return LW_FAILURE;
		GEOSSTRtree_insert_r(lwgeom_geos_context(), tree->tree, tree->envelopes[i], &tree->geom_ids[i]);
	}

	for (uint32_t i = 0; i < count && uf->num_clusters > 1; i++)
	{
		GEOSGeometry *envelope;
		GBOX box;
		LW_ON_INTERRUPT(return LW_FAILURE);
		if (!tree->envelopes[i])
			continue;

		box = boxes[i];
		gbox_expand(&box, fmin(2.0, expansion));
		envelope = make_geos_segment(box.xmin, box.ymin, box.xmax, box.ymax);
		if (!envelope)
			return LW_FAILURE;
		query->num_items_found = 0;
		GEOSSTRtree_query_r(lwgeom_geos_context(), tree->tree, envelope, query_accumulate, query);
		GEOSGeom_destroy_r(lwgeom_geos_context(), envelope);
		for (uint32_t j = 0; j < query->num_items_found; j++)
		{
			uint32_t other = *(uint32_t *)query->items_found[j];
			double distance;
			LW_ON_INTERRUPT(return LW_FAILURE);
			if (other <= i || UF_find(uf, i) == UF_find(uf, other) || boxes[other].zmin > box.zmax ||
			    boxes[other].zmax < box.zmin)
				continue;

			distance = lwgeom_distance_spheroid(geoms[i], geoms[other], s, tolerance);
			if (distance < 0.0)
				return LW_FAILURE;
			if (distance <= tolerance)
				UF_union(uf, i, other);
		}
	}
	return LW_SUCCESS;
}

int
union_geography_pairs(LWGEOM **geoms, uint32_t count, UNIONFIND *uf, const SPHEROID *s, double tolerance)
{
	struct STRTree tree = {0};
	struct QueryContext query = {0};
	GBOX *boxes = lwalloc(count * sizeof(*boxes));
	double min_axis = fmin(s->a, s->b);
	double max_axis = fmax(s->a, s->b);
	double expansion = tolerance / (min_axis * (min_axis / max_axis)) + FP_TOLERANCE;
	int result = union_geography_pairs_work(geoms, count, uf, s, tolerance, expansion, &tree, &query, boxes);

	if (tree.tree)
		destroy_strtree(&tree);
	if (query.items_found)
		lwfree(query.items_found);
	lwfree(boxes);
	return result;
}

int
cluster_geography(LWGEOM **geoms,
		  uint32_t count,
		  const SPHEROID *spheroid,
		  double tolerance,
		  LWGEOM ***clusters,
		  uint32_t *nclusters)
{
	UNIONFIND *uf = UF_create(count);
	int result = union_geography_pairs(geoms, count, uf, spheroid, tolerance);

	if (result == LW_SUCCESS)
		result = combine_geometries(uf, (void **)geoms, count, (void ***)clusters, nclusters, LW_TRUE);
	UF_destroy(uf);
	return result;
}

/** Uses a UNIONFIND to identify the set with which each input geometry is associated, and groups the geometries into
 *  GeometryCollections.  Supplied geometry array may be of either LWGEOM* or GEOSGeometry*; is_lwgeom is used to
 *  identify which. Caller is responsible for freeing input geometry array but not the items contained within it. */
static int
combine_geometries(UNIONFIND *uf,
		   void **geoms,
		   uint32_t num_geoms,
		   void ***clusterGeoms,
		   uint32_t *num_clusters,
		   uint8_t is_lwgeom)
{
	size_t i, j, k;

	/* Combine components of each cluster into their own GeometryCollection */
	*num_clusters = uf->num_clusters;
	*clusterGeoms = lwalloc(*num_clusters * sizeof(void*));

	void** geoms_in_cluster = lwalloc(num_geoms * sizeof(void*));
	uint32_t* ordered_components = UF_ordered_by_cluster(uf);
	for (i = 0, j = 0, k = 0; i < num_geoms; i++)
	{
		geoms_in_cluster[j++] = geoms[ordered_components[i]];

		/* Is this the last geometry in the component? */
		if ((i == num_geoms - 1) ||
		        (UF_find(uf, ordered_components[i]) != UF_find(uf, ordered_components[i+1])))
		{
			if (k >= uf->num_clusters)
			{
				/* Should not get here - it means that we have more clusters than uf->num_clusters thinks we should. */
				lwfree(geoms_in_cluster);
				lwfree(ordered_components);
				return LW_FAILURE;
			}

			if (is_lwgeom)
			{
				LWGEOM** components = lwalloc(j * sizeof(LWGEOM*));
				memcpy(components, geoms_in_cluster, j * sizeof(LWGEOM*));
				(*clusterGeoms)[k++] = lwcollection_construct(COLLECTIONTYPE, components[0]->srid, NULL, j, (LWGEOM**) components);
			}
			else
			{
				int srid = GEOSGetSRID_r(lwgeom_geos_context(), ((GEOSGeometry **)geoms_in_cluster)[0]);
				GEOSGeometry *combined = GEOSGeom_createCollection_r(lwgeom_geos_context(),
										     GEOS_GEOMETRYCOLLECTION,
										     (GEOSGeometry **)geoms_in_cluster,
										     j);
				if (!combined)
				{
					geos_destroy_array(k, (GEOSGeometry *const *)(*clusterGeoms));
					for (size_t r = i + 1; r < num_geoms; r++)
						GEOSGeom_destroy_r(lwgeom_geos_context(), geoms[ordered_components[r]]);
					lwfree(geoms_in_cluster);
					lwfree(ordered_components);
					lwfree(*clusterGeoms);
					*clusterGeoms = NULL;
					*num_clusters = 0;
					return LW_FAILURE;
				}
				GEOSSetSRID_r(lwgeom_geos_context(), combined, srid);
				(*clusterGeoms)[k++] = combined;
			}
			j = 0;
		}
	}

	lwfree(geoms_in_cluster);
	lwfree(ordered_components);

	return LW_SUCCESS;
}
