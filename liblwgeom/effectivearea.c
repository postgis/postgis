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
 * Copyright 2014 Nicklas Avén
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "effectivearea.h"
#include <limits.h>

EFFECTIVE_AREAS *
initiate_effectivearea(const POINTARRAY *inpts)
{
	LWDEBUG(2, "Entered  initiate_effectivearea");
	EFFECTIVE_AREAS *ea;
	size_t initial_size, result_size;
	if (inpts->npoints > INT_MAX ||
	    !lw_size_mul((size_t)inpts->npoints, sizeof(areanode), &initial_size) ||
	    !lw_size_mul((size_t)inpts->npoints, sizeof(double), &result_size) ||
	    initial_size > LW_MAX_ALLOC_SIZE || result_size > LW_MAX_ALLOC_SIZE)
	{
		lwerror("point count exceeds the maximum allocation size");
		return NULL;
	}
	ea = lwalloc(sizeof(EFFECTIVE_AREAS));
	if (!ea)
		return NULL;
	ea->initial_arealist = lwalloc(initial_size);
	ea->res_arealist = lwalloc(result_size);
	if (!ea->initial_arealist || !ea->res_arealist)
	{
		lwerror("could not allocate point areas");
		if (ea)
		{
			lwfree(ea->initial_arealist);
			lwfree(ea->res_arealist);
			lwfree(ea);
		}
		return NULL;
	}
	ea->inpts = inpts;
	return ea;
}

void
destroy_effectivearea(EFFECTIVE_AREAS *ea)
{
	lwfree(ea->initial_arealist);
	lwfree(ea->res_arealist);
	lwfree(ea);
}

static MINHEAP
initiate_minheap(int npoints)
{
	MINHEAP tree;
	tree.key_array = lwalloc(npoints * sizeof(void *));
	tree.maxSize = npoints;
	tree.usedSize = 0;
	return tree;
}

static void
destroy_minheap(MINHEAP tree)
{
	lwfree(tree.key_array);
}

/**

Calculate the area of a triangle in 2d
*/
static double
triarea2d(const double *P1, const double *P2, const double *P3)
{
	return fabs(0.5 * ((P1[0] - P2[0]) * (P3[1] - P2[1]) - (P1[1] - P2[1]) * (P3[0] - P2[0])));
}

/**

Calculate the area of a triangle in 3d space
*/
static double
triarea3d(const double *P1, const double *P2, const double *P3)
{
	LWDEBUG(2, "Entered  triarea3d");
	double ax, bx, ay, by, az, bz, cx, cy, cz, area;

	ax = P1[0] - P2[0];
	bx = P3[0] - P2[0];
	ay = P1[1] - P2[1];
	by = P3[1] - P2[1];
	az = P1[2] - P2[2];
	bz = P3[2] - P2[2];

	cx = ay * bz - az * by;
	cy = az * bx - ax * bz;
	cz = ax * by - ay * bx;

	area = fabs(0.5 * (sqrt(cx * cx + cy * cy + cz * cz)));
	return area;
}

static inline const double *
effective_point(const POINTARRAY *pa, uint32_t idx)
{ return (const double *)getPoint_internal(pa, idx); }

static double
triarea(const POINTARRAY *pa, uint32_t i1, uint32_t i2, uint32_t i3, int is3d)
{
	const double *p1 = effective_point(pa, i1);
	const double *p2 = effective_point(pa, i2);
	const double *p3 = effective_point(pa, i3);
	return is3d ? triarea3d(p1, p2, p3) : triarea2d(p1, p2, p3);
}

/**

We create the minheap by ordering the minheap array by the areas in the areanode structs that the minheap keys refer to
*/
static int
cmpfunc(const void *a, const void *b)
{
	double v1 = (*(areanode **)a)->area;
	double v2 = (*(areanode **)b)->area;
	/*qsort gives unpredictable results when comparing identical values.
	If two values is the same we force returning the last point in the point array.
	That way we get the same ordering on different machines and platforms*/
	if (v1 == v2)
		return (*(areanode **)a) - (*(areanode **)b);
	else
		return (v1 > v2) ? 1 : ((v1 < v2) ? -1 : 0);
}

/**

Sift Down
*/
static void
down(MINHEAP *tree, areanode *arealist, int parent)
{
	LWDEBUG(2, "Entered  down");
	areanode **treearray = tree->key_array;
	int left = parent * 2 + 1;
	int right = left + 1;
	void *tmp;
	int swap = parent;
	double leftarea = 0;
	double rightarea = 0;

	double parentarea = ((areanode *)treearray[parent])->area;

	if (left < tree->usedSize)
	{
		leftarea = ((areanode *)treearray[left])->area;
		if (parentarea > leftarea)
			swap = left;
	}
	if (right < tree->usedSize)
	{
		rightarea = ((areanode *)treearray[right])->area;
		if (rightarea < parentarea && rightarea < leftarea)
			swap = right;
	}
	if (swap > parent)
	{
		/*ok, we have to swap something*/
		tmp = treearray[parent];
		treearray[parent] = treearray[swap];
		/*Update reference*/
		((areanode *)treearray[parent])->treeindex = parent;
		treearray[swap] = tmp;
		/*Update reference*/
		((areanode *)treearray[swap])->treeindex = swap;
		if (swap < tree->usedSize)
			down(tree, arealist, swap);
	}
	return;
}

/**

Sift Up
*/
static void
up(MINHEAP *tree, __attribute__((__unused__)) areanode *e, int c)
{
	LWDEBUG(2, "Entered  up");
	void *tmp;

	areanode **treearray = tree->key_array;

	int parent = floor((c - 1) / 2);

	while (((areanode *)treearray[c])->area < ((areanode *)treearray[parent])->area)
	{
		/*ok, we have to swap*/
		tmp = treearray[parent];
		treearray[parent] = treearray[c];
		/*Update reference*/
		((areanode *)treearray[parent])->treeindex = parent;
		treearray[c] = tmp;
		/*Update reference*/
		((areanode *)treearray[c])->treeindex = c;
		c = parent;
		parent = floor((c - 1) / 2);
	}
	return;
}

/**

Get a reference to the point with the smallest effective area from the root of the min heap
*/
static areanode *
minheap_pop(MINHEAP *tree, areanode *arealist)
{
	LWDEBUG(2, "Entered  minheap_pop");
	areanode *res = tree->key_array[0];

	/*put last value first*/
	tree->key_array[0] = tree->key_array[(tree->usedSize) - 1];
	((areanode *)tree->key_array[0])->treeindex = 0;

	tree->usedSize--;
	down(tree, arealist, 0);
	return res;
}

/**

The member of the minheap at index idx is changed. Update the tree and make restore the heap property
*/
static void
minheap_update(MINHEAP *tree, areanode *arealist, int idx)
{
	areanode **treearray = tree->key_array;
	int parent = floor((idx - 1) / 2);

	if (((areanode *)treearray[idx])->area < ((areanode *)treearray[parent])->area)
		up(tree, arealist, idx);
	else
		down(tree, arealist, idx);
	return;
}

static void
update_neighbor_area(EFFECTIVE_AREAS *ea, MINHEAP *tree, int idx, double min_area, int is3d)
{
	areanode *node = &ea->initial_arealist[idx];
	double area = triarea(ea->inpts, node->prev, idx, node->next, is3d);
	node->area = FP_MAX(area, min_area);
	minheap_update(tree, ea->initial_arealist, node->treeindex);
}

/**

To get the effective area, we have to check what area a point results in when all smaller areas are eliminated
*/
static void
tune_areas(EFFECTIVE_AREAS *ea, int avoid_collapse, int set_area, double trshld, bool is_ring)
{
	LWDEBUG(2, "Entered  tune_areas");
	int npoints = ea->inpts->npoints - is_ring;
	int is3d = FLAGS_GET_Z(ea->inpts->flags);
	int stop_size = is_ring ? 3 : 2;
	double check_order_min_area = 0;
	MINHEAP tree = initiate_minheap(npoints);

	/* Add all keys (index in initial_arealist) into minheap array */
	for (int i = 0; i < npoints; i++)
		tree.key_array[i] = ea->initial_arealist + i;
	tree.usedSize = npoints;

	/* Order the keys by area, small to big */
	qsort(tree.key_array, npoints, sizeof(void *), cmpfunc);
	for (int i = 0; i < npoints; i++)
		tree.key_array[i]->treeindex = i;

	while (tree.usedSize > stop_size)
	{
		if (is_ring && tree.key_array[0]->area == INFINITY)
			break;
		if (!set_area && tree.key_array[0]->area >= trshld)
			break;

		/* Pop the vertex with the smallest effective area. */
		int current = minheap_pop(&tree, ea->initial_arealist) - ea->initial_arealist;
		double area =
		    (is_ring || tree.usedSize >= avoid_collapse) ? ea->initial_arealist[current].area : FLT_MAX;
		ea->res_arealist[current] = area;

		if (area < check_order_min_area)
			lwerror(
			    "Oh no, this is a bug. For some reason the minHeap returned our points in the wrong order. Please file a ticket in PostGIS ticket system, or send a mail at the mailing list.Returned area = %lf, and last area = %lf",
			    area,
			    check_order_min_area);
		check_order_min_area = area;

		int before_current = ea->initial_arealist[current].prev;
		int after_current = ea->initial_arealist[current].next;

		/* Unlink current before recomputing adjacent triangles. */
		ea->initial_arealist[before_current].next = after_current;
		ea->initial_arealist[after_current].prev = before_current;

		/* Update adjacent vertices; line endpoints keep their assigned areas. */
		if (is_ring || before_current > 0)
			update_neighbor_area(ea, &tree, before_current, area, is3d);
		if (is_ring || after_current < npoints - 1)
			update_neighbor_area(ea, &tree, after_current, area, is3d);
	}

	if (is_ring && !avoid_collapse && tree.usedSize == 3)
	{
		/* Remaining vertices of a hole share its collapse area. */
		double collapse_area = tree.key_array[0]->area;
		for (int i = 0; i < 3; i++)
			ea->res_arealist[tree.key_array[i] - ea->initial_arealist] = collapse_area;
	}

	destroy_minheap(tree);
}

static void
ptarray_calc_effective_areas(EFFECTIVE_AREAS *ea, int avoid_collapse, int set_area, double trshld, bool is_ring)
{
	LWDEBUG(2, "Entered  ptarray_calc_effective_areas");
	int npoints = ea->inpts->npoints - is_ring;
	int is3d = FLAGS_GET_Z(ea->inpts->flags);
	int min_points = is_ring ? 3 : 2;

	if (npoints < min_points)
		lwerror("%s: not enough points provided", __func__);

	for (int i = 0; i < npoints; i++)
	{
		int prev = i > 0 ? i - 1 : (is_ring ? npoints - 1 : 0);
		int next = i + 1 < npoints ? i + 1 : (is_ring ? 0 : npoints - 1);
		bool is_endpoint = !is_ring && (i == 0 || i == npoints - 1);

		ea->initial_arealist[i].prev = prev;
		ea->initial_arealist[i].next = next;
		ea->initial_arealist[i].area = is_endpoint ? FLT_MAX : triarea(ea->inpts, prev, i, next, is3d);
		ea->res_arealist[i] = is_endpoint ? FLT_MAX : (is_ring ? INFINITY : FLT_MAX);
	}

	tune_areas(ea, avoid_collapse, set_area, trshld, is_ring);
}

/**

We calculate the effective area for the first time
*/
void
ptarray_calc_areas(EFFECTIVE_AREAS *ea, int avoid_collaps, int set_area, double trshld)
{ ptarray_calc_effective_areas(ea, avoid_collaps, set_area, trshld, false); }

static POINTARRAY *
ptarray_set_effective_area(const POINTARRAY *inpts, int avoid_collapse, int set_area, double trshld, bool is_ring)
{
	LWDEBUG(2, "Entered  ptarray_set_effective_area");
	EFFECTIVE_AREAS *ea = initiate_effectivearea(inpts);
	if (!ea)
		return NULL;

	int set_m = set_area ? 1 : FLAGS_GET_M(inpts->flags);
	POINTARRAY *opts = ptarray_construct_empty(FLAGS_GET_Z(inpts->flags), set_m, inpts->npoints);
	uint32_t nvertices = inpts->npoints - is_ring;

	ptarray_calc_effective_areas(ea, avoid_collapse, set_area, trshld, is_ring);

	uint32_t first = 0;
	if (is_ring && set_area)
	{
		/* Start measured rings at a maximum-M vertex so ST_FilterByM keeps them closed. */
		double max_area = -1;
		for (uint32_t i = 0; i < nvertices; i++)
		{
			double area = ea->res_arealist[i];
			double measure = area == INFINITY ? FLT_MAX : area;
			if (area >= trshld && measure > max_area)
			{
				first = i;
				max_area = measure;
			}
		}
	}

	for (uint32_t n = 0, i = first; n < nvertices; n++, i = (i + 1) % nvertices)
	{
		double area = ea->res_arealist[i];
		if (area >= trshld)
		{
			POINT4D pt = getPoint4d(inpts, i);
			if (set_area)
				pt.m = area == INFINITY ? FLT_MAX : area;
			ptarray_append_point(opts, &pt, LW_TRUE);
		}
	}

	if (is_ring && opts->npoints)
	{
		/* Preserve the original closing M when unmeasured and vertex 0 survived. */
		POINT4D pt =
		    !set_area && ea->res_arealist[0] >= trshld ? getPoint4d(inpts, nvertices) : getPoint4d(opts, 0);
		ptarray_append_point(opts, &pt, LW_TRUE);
	}

	destroy_effectivearea(ea);

	return opts;
}

static LWLINE *
lwline_set_effective_area(const LWLINE *iline, int set_area, double trshld)
{
	LWDEBUG(2, "Entered  lwline_set_effective_area");

	/* Skip empty case or too small to simplify */
	if (lwline_is_empty(iline) || iline->points->npoints < 3)
		return lwline_clone(iline);

	POINTARRAY *pa = ptarray_set_effective_area(iline->points, 2, set_area, trshld, false);
	if (!pa)
		return NULL;

	LWLINE *oline = lwline_construct(iline->srid, NULL, pa);
	oline->type = iline->type;
	return oline;
}

static LWPOLY *
lwpoly_set_effective_area(const LWPOLY *ipoly, int set_area, double trshld)
{
	LWDEBUG(2, "Entered  lwpoly_set_effective_area");
	int set_m = set_area ? 1 : FLAGS_GET_M(ipoly->flags);
	int avoid_collapse = 4;
	LWPOLY *opoly = lwpoly_construct_empty(ipoly->srid, FLAGS_GET_Z(ipoly->flags), set_m);

	if (lwpoly_is_empty(ipoly))
		return opoly;

	bool failed = false;
	for (uint32_t i = 0; i < ipoly->nrings; i++)
	{
		if (ipoly->rings[i]->npoints < 4)
			continue;

		POINTARRAY *pa = ptarray_set_effective_area(
		    ipoly->rings[i], avoid_collapse, set_area, trshld, ptarray_is_closed_z(ipoly->rings[i]));
		if (!pa)
		{
			failed = true;
			break;
		}
		if (pa->npoints >= 4)
		{
			if (lwpoly_add_ring(opoly, pa) == LW_FAILURE)
			{
				ptarray_free(pa);
				failed = true;
				break;
			}
		}
		else
			ptarray_free(pa);
		/* Inner rings we allow to collapse and then we remove them */
		avoid_collapse = 0;
	}

	opoly->type = ipoly->type;

	if (failed || lwpoly_is_empty(opoly))
	{
		lwpoly_free(opoly);
		return NULL;
	}

	return opoly;
}

static LWCOLLECTION *
lwcollection_set_effective_area(const LWCOLLECTION *igeom, int set_area, double trshld)
{
	LWDEBUG(2, "Entered  lwcollection_set_effective_area");
	uint32_t i;
	int set_m;
	if (set_area)
		set_m = 1;
	else
		set_m = FLAGS_GET_M(igeom->flags);
	LWCOLLECTION *out = lwcollection_construct_empty(igeom->type, igeom->srid, FLAGS_GET_Z(igeom->flags), set_m);

	if (lwcollection_is_empty(igeom))
		return out; /* should we return NULL instead ? */

	for (i = 0; i < igeom->ngeoms; i++)
	{
		LWGEOM *ngeom = lwgeom_set_effective_area(igeom->geoms[i], set_area, trshld);
		if (ngeom)
			out = lwcollection_add_lwgeom(out, ngeom);
	}

	return out;
}

LWGEOM *
lwgeom_set_effective_area(const LWGEOM *igeom, int set_area, double trshld)
{
	LWDEBUG(2, "Entered  lwgeom_set_effective_area");
	switch (igeom->type)
	{
	case POINTTYPE:
	case MULTIPOINTTYPE:
		return lwgeom_clone(igeom);
	case LINETYPE:
		return (LWGEOM *)lwline_set_effective_area((LWLINE *)igeom, set_area, trshld);
	case POLYGONTYPE:
		return (LWGEOM *)lwpoly_set_effective_area((LWPOLY *)igeom, set_area, trshld);
	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
	case COLLECTIONTYPE:
		return (LWGEOM *)lwcollection_set_effective_area((LWCOLLECTION *)igeom, set_area, trshld);
	default:
		lwerror("lwgeom_simplify: unsupported geometry type: %s", lwtype_name(igeom->type));
	}
	return NULL;
}
