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
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 * Copyright (C) 2015 Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2011 Paul Ramsey
 *
 **********************************************************************/

#include "liblwgeom_internal.h"
#include "lwgeom_log.h"
#include "lwtree.h"
#include "measures3d.h"

typedef struct {
	double distance;
	POINT4D point;
} LWLINE_CALIBRATION_POINT;

typedef struct {
	POINT4D point;
	uint32_t index;
} LWLINE_CALIBRATION_INPUT;

typedef struct {
	const POINTARRAY *line;
	const double *distances;
	const POINT4D *point;
	double tolerance;
	LWLINE_CALIBRATION_POINT *anchor;
	double best_offset;
	uint32_t best_seg;
	uint32_t visits;
	bool ambiguous;
	bool lost_precision;
	bool cancelled;
} LWLINE_CALIBRATION_SEARCH;

static int
calibration_point_compare(const void *first, const void *second)
{
	double a = ((const LWLINE_CALIBRATION_POINT *)first)->distance;
	double b = ((const LWLINE_CALIBRATION_POINT *)second)->distance;
	return (a > b) - (a < b);
}

static int
calibration_input_compare(const void *first, const void *second)
{
	const LWLINE_CALIBRATION_INPUT *a = first, *b = second;
	if (a->point.x != b->point.x)
		return (a->point.x > b->point.x) - (a->point.x < b->point.x);
	if (a->point.y != b->point.y)
		return (a->point.y > b->point.y) - (a->point.y < b->point.y);
	return (a->index > b->index) - (a->index < b->index);
}

static int
calibration_group_order(const void *first, const void *second)
{
	uint32_t a = ((const LWLINE_CALIBRATION_INPUT *)first)->index;
	uint32_t b = ((const LWLINE_CALIBRATION_INPUT *)second)->index;
	return (a > b) - (a < b);
}

static double
calibration_box_dist(const RECT_NODE *node, const POINT4D *pt)
{
	double dx = pt->x < node->xmin ? node->xmin - pt->x : (pt->x > node->xmax ? pt->x - node->xmax : 0.0);
	double dy = pt->y < node->ymin ? node->ymin - pt->y : (pt->y > node->ymax ? pt->y - node->ymax : 0.0);
	return hypot(dx, dy);
}

static void
calibration_check_segment(LWLINE_CALIBRATION_SEARCH *s, uint32_t i)
{
	POINT4D a, b, projected;
	double offset, along, distance;

	if (s->distances[i] == s->distances[i - 1])
		return;
	getPoint4d_p(s->line, i - 1, &a);
	getPoint4d_p(s->line, i, &b);
	/* The calibration replaces M, so only interpolate the line's XYZ. */
	a.m = b.m = 0;
	offset = lw_pt_seg_project_2d(s->point, &a, &b, &projected, &along);
	if (!isfinite(offset) || offset > s->tolerance || offset > s->best_offset)
		return;

	distance = (projected.x == b.x && projected.y == b.y) ? s->distances[i]
							      : FP_MIN(s->distances[i], s->distances[i - 1] + along);
	/* Prefer the lowest segment index on ties with equal distance so tree order matches linear scan. */
	if (offset < s->best_offset || (offset == s->best_offset && distance == s->anchor->distance && i < s->best_seg))
	{
		if (offset < s->best_offset)
			s->ambiguous = false;
		s->best_offset = offset;
		s->best_seg = i;
		s->anchor->distance = distance;
		s->anchor->point = projected;
		s->anchor->point.m = s->point->m;
		s->lost_precision = (distance == s->distances[i] && (projected.x != b.x || projected.y != b.y)) ||
				    (distance == s->distances[i - 1] && (projected.x != a.x || projected.y != a.y));
	}
	else if (offset == s->best_offset && distance != s->anchor->distance)
		s->ambiguous = true;
}

static void
calibration_search_tree(LWLINE_CALIBRATION_SEARCH *s, const RECT_NODE *node)
{
	double limit, d;
	int n, order[RECT_NODE_SIZE];
	double cd[RECT_NODE_SIZE];

	if (++s->visits % 1024 == 0)
		LW_ON_INTERRUPT(s->cancelled = true; return);
	limit = FP_MIN(s->tolerance, s->best_offset);
	d = calibration_box_dist(node, s->point);
	/* 16-ULP margin accounts for projection roundoff relative to box distance. */
	if (d > limit && isfinite(d) && d * (1.0 - 16.0 * DBL_EPSILON) > limit)
		return;
	if (node->type == RECT_NODE_LEAF_TYPE)
	{
		calibration_check_segment(s, (uint32_t)node->l.seg_num + 1);
		return;
	}
	n = node->i.num_nodes;
	for (int i = 0; i < n; i++)
	{
		order[i] = i;
		cd[i] = calibration_box_dist(node->i.nodes[i], s->point);
	}
	for (int i = 1; i < n; i++)
	{
		int k = order[i], j = i - 1;
		while (j >= 0 && cd[order[j]] > cd[k])
		{
			order[j + 1] = order[j];
			j--;
		}
		order[j + 1] = k;
	}
	for (int i = 0; i < n && !s->cancelled; i++)
		calibration_search_tree(s, node->i.nodes[order[i]]);
}

/* Adjacent segments can identify the same vertex. A tie elsewhere is ambiguous. */
static bool
calibration_locate(const POINTARRAY *line,
		   const double *distances,
		   const RECT_NODE *tree,
		   const POINT4D *point,
		   double tolerance,
		   LWLINE_CALIBRATION_POINT *anchor)
{
	LWLINE_CALIBRATION_SEARCH s = {.line = line,
				       .distances = distances,
				       .point = point,
				       .tolerance = tolerance,
				       .anchor = anchor,
				       .best_offset = INFINITY,
				       .best_seg = UINT32_MAX};

	if (tree)
		calibration_search_tree(&s, tree);
	else
		for (uint32_t i = 1; i < line->npoints; i++)
		{
			if (i % 1024 == 0)
				LW_ON_INTERRUPT(return false);
			calibration_check_segment(&s, i);
		}

	if (s.cancelled)
		return false;
	if (s.ambiguous)
		lwerror("Calibration point has more than one closest location on the line");
	else if (s.lost_precision)
		lwerror("Calibration line distances exceed floating-point range or precision");
	else if (!isfinite(s.best_offset))
		lwerror("Calibration point is outside the snapping tolerance");
	return !s.ambiguous && !s.lost_precision && isfinite(s.best_offset);
}

typedef struct {
	double *distances;
	LWLINE_CALIBRATION_POINT *anchors;
	LWLINE_CALIBRATION_INPUT *inputs;
	RECT_NODE *tree;
} CalibrateLineState;

static POINTARRAY *
lwline_calibrate_work(const LWLINE *line,
		      const LWGEOM *points,
		      double tolerance,
		      const double *start_measure,
		      const double *end_measure,
		      CalibrateLineState *state,
		      const char **err_msg)
{
	const POINTARRAY *input = line->points;
	const uint32_t nvertices = input->npoints;
	const LWCOLLECTION *collection = lwgeom_as_lwcollection(points);
	const uint32_t npoints = collection ? collection->ngeoms : 1;
	const bool has_z = FLAGS_GET_Z(input->flags);
	POINTARRAY *output = NULL;
	POINT4D first, last;
	uint32_t nanchors = 0, unique = 0, previous = 0, valid_points = npoints, ngroups = 0;
	const char *validation_err = NULL;
	bool m_conflict = false;

	getPoint4d_p(input, 0, &first);
	last = first;
	state->distances[0] = 0;
	for (uint32_t i = 0; i < nvertices; i++)
	{
		POINT4D vertex;
		getPoint4d_p(input, i, &vertex);
		if (!isfinite(vertex.x) || !isfinite(vertex.y) || (has_z && !isfinite(vertex.z)))
		{
			*err_msg = "Calibration line coordinates must be finite";
			return NULL;
		}
		if (i > 0)
		{
			double length = hypot(vertex.x - last.x, vertex.y - last.y);
			state->distances[i] = state->distances[i - 1] + length;
			if (!isfinite(state->distances[i]) ||
			    (length > 0 && state->distances[i] == state->distances[i - 1]))
			{
				*err_msg = "Calibration line distances exceed floating-point range or precision";
				return NULL;
			}
		}
		last = vertex;
	}
	if (state->distances[nvertices - 1] == 0)
	{
		*err_msg = "Calibration requires a non-empty LINESTRING with positive 2D length";
		return NULL;
	}

	/* Validate up to the first bad point, deduplicate valid XY groups, then restore
	 * input order so any locate error preserves the original precedence. */
	for (uint32_t i = 0; i < npoints; i++)
	{
		const LWGEOM *geometry = collection ? collection->geoms[i] : points;
		const LWPOINT *measured = lwgeom_as_lwpoint(geometry);
		POINT4D point;
		LW_ON_INTERRUPT(return NULL);
		if (!measured || !lwgeom_has_m(geometry) || lwpoint_is_empty(measured))
		{
			validation_err = "Calibration anchors must be non-empty points with an M ordinate";
			valid_points = i;
			break;
		}
		getPoint4d_p(measured->point, 0, &point);
		if (!isfinite(point.x) || !isfinite(point.y) || !isfinite(point.m))
		{
			validation_err = "Calibration point XY coordinates and measures must be finite";
			valid_points = i;
			break;
		}
		state->inputs[i] = (LWLINE_CALIBRATION_INPUT){point, i};
	}
	if (valid_points > 0)
	{
		qsort(state->inputs, valid_points, sizeof(*state->inputs), calibration_input_compare);
		for (uint32_t i = 0; i < valid_points; i++)
		{
			if (ngroups == 0 || state->inputs[i].point.x != state->inputs[ngroups - 1].point.x ||
			    state->inputs[i].point.y != state->inputs[ngroups - 1].point.y)
				state->inputs[ngroups++] = state->inputs[i];
			else if (state->inputs[i].point.m != state->inputs[ngroups - 1].point.m)
				m_conflict = true;
		}
		qsort(state->inputs, ngroups, sizeof(*state->inputs), calibration_group_order);
		/* Build a tree only when multiple points amortize setup, within a ~140 MB node budget. */
		if (ngroups > 4 && nvertices > 16 && nvertices <= 1000000)
			state->tree = rect_tree_from_ptarray(input, LINETYPE);
		for (uint32_t i = 0; i < ngroups; i++)
		{
			LW_ON_INTERRUPT(return NULL);
			if (!calibration_locate(input,
						state->distances,
						state->tree,
						&state->inputs[i].point,
						tolerance,
						&state->anchors[nanchors]))
				return NULL;
			nanchors++;
		}
	}
	if (validation_err)
	{
		*err_msg = validation_err;
		return NULL;
	}
	if (m_conflict)
	{
		*err_msg = "Calibration anchors at the same location have different measures";
		return NULL;
	}
	if (start_measure)
	{
		first.m = *start_measure;
		state->anchors[nanchors++] = (LWLINE_CALIBRATION_POINT){0, first};
	}
	if (end_measure)
	{
		last.m = *end_measure;
		state->anchors[nanchors++] = (LWLINE_CALIBRATION_POINT){state->distances[nvertices - 1], last};
	}
	qsort(state->anchors, nanchors, sizeof(*state->anchors), calibration_point_compare);
	for (uint32_t i = 0; i < nanchors; i++)
	{
		if (unique == 0 || state->anchors[i].distance != state->anchors[unique - 1].distance)
			state->anchors[unique++] = state->anchors[i];
		else if (state->anchors[i].point.m != state->anchors[unique - 1].point.m)
		{
			*err_msg = "Calibration anchors at the same location have different measures";
			return NULL;
		}
	}
	if (unique < 2 || state->anchors[0].distance != 0 ||
	    state->anchors[unique - 1].distance != state->distances[nvertices - 1])
	{
		*err_msg = "Calibration requires measures at both line endpoints";
		return NULL;
	}

	output = ptarray_construct_empty(has_z, true, nvertices);
	for (uint32_t i = 0; i < nvertices; i++)
	{
		POINT4D vertex;
		double distance = state->distances[i];
		getPoint4d_p(input, i, &vertex);
		while (previous + 1 < unique && state->anchors[previous + 1].distance <= distance)
		{
			previous++;
			if (state->anchors[previous].distance < distance)
				ptarray_append_point(output, &state->anchors[previous].point, LW_TRUE);
		}
		vertex.m = state->anchors[previous].point.m;
		if (state->anchors[previous].distance < distance)
		{
			const LWLINE_CALIBRATION_POINT *a = &state->anchors[previous];
			const LWLINE_CALIBRATION_POINT *b = &state->anchors[previous + 1];
			double fraction = (distance - a->distance) / (b->distance - a->distance);
			double delta = b->point.m - a->point.m;
			vertex.m = isfinite(delta) ? a->point.m + fraction * delta
						   : (1 - fraction) * a->point.m + fraction * b->point.m;
		}
		ptarray_append_point(output, &vertex, LW_TRUE);
	}
	return output;
}

/** Calibrate M by 2D distance, preserving the route and inserting interior anchors. */
LWLINE *
lwline_calibrate(const LWLINE *line,
		 const LWGEOM *points,
		 double tolerance,
		 const double *start_measure,
		 const double *end_measure)
{
	const POINTARRAY *input = line->points;
	const uint32_t nvertices = input->npoints;
	const LWCOLLECTION *collection = lwgeom_as_lwcollection(points);
	const uint32_t npoints = collection ? collection->ngeoms : 1;
	const size_t nanchors_max = (size_t)npoints + (start_measure ? 1 : 0) + (end_measure ? 1 : 0);
	CalibrateLineState state = {0};
	POINTARRAY *output = NULL;
	const char *err_msg = NULL;

	if (!isfinite(tolerance) || tolerance < 0)
	{
		lwerror("Calibration tolerance must be finite and non-negative");
		return NULL;
	}
	if ((start_measure && !isfinite(*start_measure)) || (end_measure && !isfinite(*end_measure)))
	{
		lwerror("Calibration endpoint measures must be finite");
		return NULL;
	}
	if (nvertices < 2)
	{
		lwerror("Calibration requires a non-empty LINESTRING with positive 2D length");
		return NULL;
	}
	if (points->type != POINTTYPE && points->type != MULTIPOINTTYPE && points->type != COLLECTIONTYPE)
	{
		lwerror("Calibration requires a point or a collection of points");
		return NULL;
	}
	if (nanchors_max > UINT32_MAX - nvertices || nanchors_max > SIZE_MAX / sizeof(*state.anchors) ||
	    nanchors_max + nvertices > SIZE_MAX / sizeof(POINT4D))
	{
		lwerror("Too many vertices or calibration points");
		return NULL;
	}

	state.distances = lwalloc(nvertices * sizeof(*state.distances));
	state.anchors = lwalloc(nanchors_max * sizeof(*state.anchors));
	state.inputs = lwalloc(npoints * sizeof(*state.inputs));
	output = lwline_calibrate_work(line, points, tolerance, start_measure, end_measure, &state, &err_msg);
	if (state.tree)
		rect_tree_free(state.tree);
	lwfree(state.inputs);
	lwfree(state.anchors);
	lwfree(state.distances);
	if (err_msg)
	{
		lwerror("%s", err_msg);
		return NULL;
	}
	return output ? lwline_construct(line->srid, NULL, output) : NULL;
}

static inline double
interp_ord(double a, double b, double t)
{
	/* Stay exact on constant ordinates and collisions, and never escape [a, b]. */
	if (a == b)
		return a;
	double d = b - a;
	double r = isfinite(d) ? a + d * t : (1.0 - t) * a + t * b;
	if (a < b)
		return r < a ? a : (r > b ? b : r);
	return r < b ? b : (r > a ? a : r);
}

static int
segment_locate_along(const POINT4D *p1, const POINT4D *p2, double m, double offset, POINT4D *pn)
{
	double m1 = p1->m;
	double m2 = p2->m;
	double mprop;

	/* M is out of range, no new point generated. */
	if ((m < FP_MIN(m1, m2)) || (m > FP_MAX(m1, m2)))
	{
		return LW_FALSE;
	}

	if (m1 == m2)
	{
		/* Degenerate case: same M on both points.
		   If they are the same point we just return one of them. */
		if (p4d_same(p1, p2))
		{
			*pn = *p1;
			return LW_TRUE;
		}
		/* If the points are different we split the difference */
		mprop = 0.5;
	}
	else if (m == m1)
	{
		*pn = *p1;
		mprop = -1.0;
	}
	else if (m == m2)
	{
		*pn = *p2;
		mprop = -1.0;
	}
	else
	{
		mprop = (m - m1) / (m2 - m1);
		if (!isfinite(mprop) || mprop < 0.0 || mprop > 1.0)
			return LW_FALSE;
	}

	if (mprop >= 0.0)
	{
		/* Convex combination stays monotonic and exact on constant ordinates. */
		pn->x = interp_ord(p1->x, p2->x, mprop);
		pn->y = interp_ord(p1->y, p2->y, mprop);
		pn->z = interp_ord(p1->z, p2->z, mprop);
		pn->m = m;
	}

	/* Offset to the left or right, if necessary. */
	if (offset != 0.0)
	{
		double theta = atan2(p2->y - p1->y, p2->x - p1->x);
		pn->x -= sin(theta) * offset;
		pn->y += cos(theta) * offset;
	}

	return LW_TRUE;
}

static POINTARRAY *
ptarray_locate_along(const POINTARRAY *pa, double m, double offset)
{
	uint32_t i;
	POINT4D p1, p2, pn;
	POINTARRAY *dpa = NULL;

	/* Can't do anything with degenerate point arrays */
	if (!pa || pa->npoints < 2)
		return NULL;

	/* Walk through each segment in the point array */
	for (i = 1; i < pa->npoints; i++)
	{
		getPoint4d_p(pa, i - 1, &p1);
		getPoint4d_p(pa, i, &p2);

		/* No derived point? Move to next segment. */
		if (segment_locate_along(&p1, &p2, m, offset, &pn) == LW_FALSE)
			continue;

		/* No pointarray, make a fresh one */
		if (dpa == NULL)
			dpa = ptarray_construct_empty(ptarray_has_z(pa), ptarray_has_m(pa), 8);

		/* Add our new point to the array */
		ptarray_append_point(dpa, &pn, 0);
	}

	return dpa;
}

static LWMPOINT *
lwline_locate_along(const LWLINE *lwline, double m, double offset)
{
	POINTARRAY *opa = NULL;
	LWMPOINT *mp = NULL;
	LWGEOM *lwg = lwline_as_lwgeom(lwline);
	int hasz, hasm, srid;

	/* Return degenerates upwards */
	if (!lwline)
		return NULL;

	/* Create empty return shell */
	srid = lwgeom_get_srid(lwg);
	hasz = lwgeom_has_z(lwg);
	hasm = lwgeom_has_m(lwg);

	if (hasm)
	{
		/* Find points along */
		opa = ptarray_locate_along(lwline->points, m, offset);
	}
	else
	{
		LWLINE *lwline_measured = lwline_measured_from_lwline(lwline, 0.0, 1.0);
		opa = ptarray_locate_along(lwline_measured->points, m, offset);
		lwline_free(lwline_measured);
	}

	/* Return NULL as EMPTY */
	if (!opa)
		return lwmpoint_construct_empty(srid, hasz, hasm);

	/* Convert pointarray into a multipoint */
	mp = lwmpoint_construct(srid, opa);
	ptarray_free(opa);
	return mp;
}

static LWMPOINT *
lwmline_locate_along(const LWMLINE *lwmline, double m, double offset)
{
	LWMPOINT *lwmpoint = NULL;
	LWGEOM *lwg = lwmline_as_lwgeom(lwmline);
	uint32_t i, j;

	if (!lwmline)
		return NULL;

	/* Construct return */
	lwmpoint = lwmpoint_construct_empty(lwgeom_get_srid(lwg), lwgeom_has_z(lwg), lwgeom_has_m(lwg));

	/* Locate along each sub-line */
	for (i = 0; i < lwmline->ngeoms; i++)
	{
		LWMPOINT *along = lwline_locate_along(lwmline->geoms[i], m, offset);
		if (along)
		{
			if (!lwgeom_is_empty((LWGEOM *)along))
			{
				for (j = 0; j < along->ngeoms; j++)
				{
					lwmpoint_add_lwpoint(lwmpoint, along->geoms[j]);
				}
			}
			/* Free the containing geometry, but leave the sub-geometries around */
			along->ngeoms = 0;
			lwmpoint_free(along);
		}
	}
	return lwmpoint;
}

static LWMPOINT *
lwpoint_locate_along(const LWPOINT *lwpoint, double m, __attribute__((__unused__)) double offset)
{
	double point_m = lwpoint_get_m(lwpoint);
	LWGEOM *lwg = lwpoint_as_lwgeom(lwpoint);
	LWMPOINT *r = lwmpoint_construct_empty(lwgeom_get_srid(lwg), lwgeom_has_z(lwg), lwgeom_has_m(lwg));
	if (FP_EQUALS(m, point_m))
	{
		lwmpoint_add_lwpoint(r, lwpoint_clone(lwpoint));
	}
	return r;
}

static LWMPOINT *
lwmpoint_locate_along(const LWMPOINT *lwin, double m, __attribute__((__unused__)) double offset)
{
	LWGEOM *lwg = lwmpoint_as_lwgeom(lwin);
	LWMPOINT *lwout = NULL;
	uint32_t i;

	/* Construct return */
	lwout = lwmpoint_construct_empty(lwgeom_get_srid(lwg), lwgeom_has_z(lwg), lwgeom_has_m(lwg));

	for (i = 0; i < lwin->ngeoms; i++)
	{
		double point_m = lwpoint_get_m(lwin->geoms[i]);
		if (FP_EQUALS(m, point_m))
		{
			lwmpoint_add_lwpoint(lwout, lwpoint_clone(lwin->geoms[i]));
		}
	}

	return lwout;
}

LWGEOM *
lwgeom_locate_along(const LWGEOM *lwin, double m, double offset)
{
	if (!lwin)
		return NULL;

	if (!lwgeom_has_m(lwin))
		lwerror("Input geometry does not have a measure dimension");

	switch (lwin->type)
	{
	case POINTTYPE:
		return (LWGEOM *)lwpoint_locate_along((LWPOINT *)lwin, m, offset);
	case MULTIPOINTTYPE:
		return (LWGEOM *)lwmpoint_locate_along((LWMPOINT *)lwin, m, offset);
	case LINETYPE:
		return (LWGEOM *)lwline_locate_along((LWLINE *)lwin, m, offset);
	case MULTILINETYPE:
		return (LWGEOM *)lwmline_locate_along((LWMLINE *)lwin, m, offset);
	/* Only line types supported right now */
	/* TO DO: CurveString, CompoundCurve, MultiCurve */
	/* TO DO: Point, MultiPoint */
	default:
		lwerror("Only linear geometries are supported, %s provided.", lwtype_name(lwin->type));
		return NULL;
	}
	return NULL;
}

/**
 * Given a POINT4D and an ordinate number, return
 * the value of the ordinate.
 * @param p input point
 * @param ordinate number (1=x, 2=y, 3=z, 4=m)
 * @return d value at that ordinate
 */
inline double
lwpoint_get_ordinate(const POINT4D *p, char ordinate)
{
	if (!p)
	{
		lwerror("Null input geometry.");
		return 0.0;
	}

	switch (ordinate)
	{
	case 'X':
		return p->x;
	case 'Y':
		return p->y;
	case 'Z':
		return p->z;
	case 'M':
		return p->m;
	}
	lwerror("Cannot extract %c ordinate.", ordinate);
	return 0.0;
}

/**
 * Given a point, ordinate number and value, set that ordinate on the
 * point.
 */
inline void
lwpoint_set_ordinate(POINT4D *p, char ordinate, double value)
{
	if (!p)
	{
		lwerror("Null input geometry.");
		return;
	}

	switch (ordinate)
	{
	case 'X':
		p->x = value;
		return;
	case 'Y':
		p->y = value;
		return;
	case 'Z':
		p->z = value;
		return;
	case 'M':
		p->m = value;
		return;
	}
	lwerror("Cannot set %c ordinate.", ordinate);
	return;
}

/**
 * Given two points, a dimensionality, an ordinate, and an interpolation value
 * generate a new point that is proportionally between the input points,
 * using the values in the provided dimension as the scaling factors.
 */
inline int
point_interpolate(const POINT4D *p1,
		  const POINT4D *p2,
		  POINT4D *p,
		  int hasz,
		  int hasm,
		  char ordinate,
		  double interpolation_value)
{
	static char *dims = "XYZM";
	double p1_value = lwpoint_get_ordinate(p1, ordinate);
	double p2_value = lwpoint_get_ordinate(p2, ordinate);
	double proportion;
	int i = 0;

	assert(ordinate == 'X' || ordinate == 'Y' ||
	       ordinate == 'Z' || ordinate == 'M');
	assert(FP_MIN(p1_value, p2_value) <= interpolation_value &&
	       FP_MAX(p1_value, p2_value) >= interpolation_value);

	proportion = (interpolation_value - p1_value) / (p2_value - p1_value);

	for (i = 0; i < 4; i++)
	{
		if (dims[i] == 'Z' && !hasz)
			continue;
		if (dims[i] == 'M' && !hasm)
			continue;
		if (dims[i] == ordinate)
			lwpoint_set_ordinate(p, dims[i], interpolation_value);
		else
		{
			double newordinate = 0.0;
			p1_value = lwpoint_get_ordinate(p1, dims[i]);
			p2_value = lwpoint_get_ordinate(p2, dims[i]);
			newordinate = p1_value + proportion * (p2_value - p1_value);
			lwpoint_set_ordinate(p, dims[i], newordinate);
		}
	}

	return LW_SUCCESS;
}

/**
 * Clip an input POINT between two values, on any ordinate input.
 */
static inline LWCOLLECTION *
lwpoint_clip_to_ordinate_range(const LWPOINT *point, char ordinate, double from, double to)
{
	LWCOLLECTION *lwgeom_out = NULL;
	char hasz, hasm;
	POINT4D p4d;
	double ordinate_value;

	/* Read Z/M info */
	hasz = lwgeom_has_z(lwpoint_as_lwgeom(point));
	hasm = lwgeom_has_m(lwpoint_as_lwgeom(point));

	/* Prepare return object */
	lwgeom_out = lwcollection_construct_empty(MULTIPOINTTYPE, point->srid, hasz, hasm);

	/* Test if ordinate is in range */
	if (!lwpoint_getPoint4d_p(point, &p4d))
		return lwgeom_out;
	ordinate_value = lwpoint_get_ordinate(&p4d, ordinate);
	if (from <= ordinate_value && to >= ordinate_value)
	{
		LWPOINT *lwp = lwpoint_clone(point);
		lwcollection_add_lwgeom(lwgeom_out, lwpoint_as_lwgeom(lwp));
	}

	return lwgeom_out;
}

/**
 * Clip an input MULTIPOINT between two values, on any ordinate input.
 */
static inline LWCOLLECTION *
lwmpoint_clip_to_ordinate_range(const LWMPOINT *mpoint, char ordinate, double from, double to)
{
	LWCOLLECTION *lwgeom_out = NULL;
	char hasz, hasm;
	uint32_t i;

	/* Read Z/M info */
	hasz = lwgeom_has_z(lwmpoint_as_lwgeom(mpoint));
	hasm = lwgeom_has_m(lwmpoint_as_lwgeom(mpoint));

	/* Prepare return object */
	lwgeom_out = lwcollection_construct_empty(MULTIPOINTTYPE, mpoint->srid, hasz, hasm);

	/* For each point, is its ordinate value between from and to? */
	for (i = 0; i < mpoint->ngeoms; i++)
	{
		POINT4D p4d;
		double ordinate_value;

		if (!lwpoint_getPoint4d_p(mpoint->geoms[i], &p4d))
			continue;
		ordinate_value = lwpoint_get_ordinate(&p4d, ordinate);

		if (from <= ordinate_value && to >= ordinate_value)
		{
			LWPOINT *lwp = lwpoint_clone(mpoint->geoms[i]);
			lwcollection_add_lwgeom(lwgeom_out, lwpoint_as_lwgeom(lwp));
		}
	}

	/* Set the bbox, if necessary */
	if (mpoint->bbox)
		lwgeom_refresh_bbox((LWGEOM *)lwgeom_out);

	return lwgeom_out;
}

static inline POINTARRAY *
ptarray_clamp_to_ordinate_range(const POINTARRAY *ipa, char ordinate, double from, double to, uint8_t is_closed)
{
	POINT4D p1, p2;
	POINTARRAY *opa;
	double ovp1, ovp2;
	POINT4D *t;
	int8_t p1out, p2out; /* -1 - smaller than from, 0 - in range, 1 - larger than to */
	uint32_t i;
	uint8_t hasz = FLAGS_GET_Z(ipa->flags);
	uint8_t hasm = FLAGS_GET_M(ipa->flags);

	assert(from <= to);

	t = lwalloc(sizeof(POINT4D));

	/* Initial storage */
	opa = ptarray_construct_empty(hasz, hasm, ipa->npoints);

	/* Add first point */
	getPoint4d_p(ipa, 0, &p1);
	ovp1 = lwpoint_get_ordinate(&p1, ordinate);

	p1out = (ovp1 < from) ? -1 : ((ovp1 > to) ? 1 : 0);

	if (from <= ovp1 && ovp1 <= to)
		ptarray_append_point(opa, &p1, LW_FALSE);

	/* Loop on all other input points */
	for (i = 1; i < ipa->npoints; i++)
	{
		getPoint4d_p(ipa, i, &p2);
		ovp2 = lwpoint_get_ordinate(&p2, ordinate);
		p2out = (ovp2 < from) ? -1 : ((ovp2 > to) ? 1 : 0);

		if (p1out == 0 && p2out == 0) /* both visible */
		{
			ptarray_append_point(opa, &p2, LW_FALSE);
		}
		else if (p1out == p2out && p1out != 0) /* both invisible on the same side */
		{
			/* skip */
		}
		else if (p1out == -1 && p2out == 0)
		{
			point_interpolate(&p1, &p2, t, hasz, hasm, ordinate, from);
			ptarray_append_point(opa, t, LW_FALSE);
			ptarray_append_point(opa, &p2, LW_FALSE);
		}
		else if (p1out == -1 && p2out == 1)
		{
			point_interpolate(&p1, &p2, t, hasz, hasm, ordinate, from);
			ptarray_append_point(opa, t, LW_FALSE);
			point_interpolate(&p1, &p2, t, hasz, hasm, ordinate, to);
			ptarray_append_point(opa, t, LW_FALSE);
		}
		else if (p1out == 0 && p2out == -1)
		{
			point_interpolate(&p1, &p2, t, hasz, hasm, ordinate, from);
			ptarray_append_point(opa, t, LW_FALSE);
		}
		else if (p1out == 0 && p2out == 1)
		{
			point_interpolate(&p1, &p2, t, hasz, hasm, ordinate, to);
			ptarray_append_point(opa, t, LW_FALSE);
		}
		else if (p1out == 1 && p2out == -1)
		{
			point_interpolate(&p1, &p2, t, hasz, hasm, ordinate, to);
			ptarray_append_point(opa, t, LW_FALSE);
			point_interpolate(&p1, &p2, t, hasz, hasm, ordinate, from);
			ptarray_append_point(opa, t, LW_FALSE);
		}
		else if (p1out == 1 && p2out == 0)
		{
			point_interpolate(&p1, &p2, t, hasz, hasm, ordinate, to);
			ptarray_append_point(opa, t, LW_FALSE);
			ptarray_append_point(opa, &p2, LW_FALSE);
		}

		p1 = p2;
		p1out = p2out;
		LW_ON_INTERRUPT(ptarray_free(opa); return NULL);
	}

	if (is_closed && opa->npoints > 2)
	{
		getPoint4d_p(opa, 0, &p1);
		ptarray_append_point(opa, &p1, LW_FALSE);
	}
	lwfree(t);

	return opa;
}

/**
 * Take in a LINESTRING and return a MULTILINESTRING of those portions of the
 * LINESTRING between the from/to range for the specified ordinate (XYZM)
 */
static inline LWCOLLECTION *
lwline_clip_to_ordinate_range(const LWLINE *line, char ordinate, double from, double to)
{
	POINTARRAY *pa_in = NULL;
	LWCOLLECTION *lwgeom_out = NULL;
	POINTARRAY *dp = NULL;
	uint32_t i;
	int added_last_point = 0;
	POINT4D *p = NULL, *q = NULL, *r = NULL;
	double ordinate_value_p = 0.0, ordinate_value_q = 0.0;
	char hasz, hasm;
	char dims;

	/* Null input, nothing we can do. */
	assert(line);
	hasz = lwgeom_has_z(lwline_as_lwgeom(line));
	hasm = lwgeom_has_m(lwline_as_lwgeom(line));
	dims = FLAGS_NDIMS(line->flags);

	/* Asking for an ordinate we don't have. Error. */
	if ((ordinate == 'Z' && !hasz) || (ordinate == 'M' && !hasm))
	{
		lwerror("Cannot clip on ordinate %d in a %d-d geometry.", ordinate, dims);
		return NULL;
	}

	/* Prepare our working point objects. */
	p = lwalloc(sizeof(POINT4D));
	q = lwalloc(sizeof(POINT4D));
	r = lwalloc(sizeof(POINT4D));

	/* Construct a collection to hold our outputs. */
	lwgeom_out = lwcollection_construct_empty(MULTILINETYPE, line->srid, hasz, hasm);

	/* Get our input point array */
	pa_in = line->points;

	for (i = 0; i < pa_in->npoints; i++)
	{
		if (i > 0)
		{
			*q = *p;
			ordinate_value_q = ordinate_value_p;
		}
		getPoint4d_p(pa_in, i, p);
		ordinate_value_p = lwpoint_get_ordinate(p, ordinate);

		/* Is this point inside the ordinate range? Yes. */
		if (ordinate_value_p >= from && ordinate_value_p <= to)
		{

			if (!added_last_point)
			{
				/* We didn't add the previous point, so this is a new segment.
				 *  Make a new point array. */
				dp = ptarray_construct_empty(hasz, hasm, 32);

				/* We're transiting into the range so add an interpolated
				 *  point at the range boundary.
				 *  If we're on a boundary and crossing from the far side,
				 *  we also need an interpolated point. */
				if (i > 0 &&
				    (/* Don't try to interpolate if this is the first point */
				     (ordinate_value_p > from && ordinate_value_p < to) ||  /* Inside */
				     (ordinate_value_p == from && ordinate_value_q > to) || /* Hopping from above */
				     (ordinate_value_p == to && ordinate_value_q < from)))  /* Hopping from below */
				{
					double interpolation_value;
					(ordinate_value_q > to) ? (interpolation_value = to)
								: (interpolation_value = from);
					point_interpolate(q, p, r, hasz, hasm, ordinate, interpolation_value);
					ptarray_append_point(dp, r, LW_FALSE);
				}
			}
			/* Add the current vertex to the point array. */
			ptarray_append_point(dp, p, LW_FALSE);
			if (ordinate_value_p == from || ordinate_value_p == to)
				added_last_point = 2; /* Added on boundary. */
			else
				added_last_point = 1; /* Added inside range. */
		}
		/* Is this point inside the ordinate range? No. */
		else
		{
			if (added_last_point == 1)
			{
				/* We're transiting out of the range, so add an interpolated point
				 *  to the point array at the range boundary. */
				double interpolation_value;
				(ordinate_value_p > to) ? (interpolation_value = to) : (interpolation_value = from);
				point_interpolate(q, p, r, hasz, hasm, ordinate, interpolation_value);
				ptarray_append_point(dp, r, LW_FALSE);
			}
			else if (added_last_point == 2)
			{
				/* We're out and the last point was on the boundary.
				 *  If the last point was the near boundary, nothing to do.
				 *  If it was the far boundary, we need an interpolated point. */
				if (from != to && ((ordinate_value_q == from && ordinate_value_p > from) ||
						   (ordinate_value_q == to && ordinate_value_p < to)))
				{
					double interpolation_value;
					(ordinate_value_p > to) ? (interpolation_value = to)
								: (interpolation_value = from);
					point_interpolate(q, p, r, hasz, hasm, ordinate, interpolation_value);
					ptarray_append_point(dp, r, LW_FALSE);
				}
			}
			else if (i && ordinate_value_q < from && ordinate_value_p > to)
			{
				/* We just hopped over the whole range, from bottom to top,
				 *  so we need to add *two* interpolated points! */
				dp = ptarray_construct(hasz, hasm, 2);
				/* Interpolate lower point. */
				point_interpolate(p, q, r, hasz, hasm, ordinate, from);
				ptarray_set_point4d(dp, 0, r);
				/* Interpolate upper point. */
				point_interpolate(p, q, r, hasz, hasm, ordinate, to);
				ptarray_set_point4d(dp, 1, r);
			}
			else if (i && ordinate_value_q > to && ordinate_value_p < from)
			{
				/* We just hopped over the whole range, from top to bottom,
				 *  so we need to add *two* interpolated points! */
				dp = ptarray_construct(hasz, hasm, 2);
				/* Interpolate upper point. */
				point_interpolate(p, q, r, hasz, hasm, ordinate, to);
				ptarray_set_point4d(dp, 0, r);
				/* Interpolate lower point. */
				point_interpolate(p, q, r, hasz, hasm, ordinate, from);
				ptarray_set_point4d(dp, 1, r);
			}
			/* We have an extant point-array, save it out to a multi-line. */
			if (dp)
			{
				/* Only one point, so we have to make an lwpoint to hold this
				 *  and set the overall output type to a generic collection. */
				if (dp->npoints == 1)
				{
					LWPOINT *opoint = lwpoint_construct(line->srid, NULL, dp);
					lwgeom_out->type = COLLECTIONTYPE;
					lwgeom_out = lwcollection_add_lwgeom(lwgeom_out, lwpoint_as_lwgeom(opoint));
				}
				else
				{
					LWLINE *oline = lwline_construct(line->srid, NULL, dp);
					lwgeom_out = lwcollection_add_lwgeom(lwgeom_out, lwline_as_lwgeom(oline));
				}

				/* Pointarray is now owned by lwgeom_out, so drop reference to it */
				dp = NULL;
			}
			added_last_point = 0;
		}
	}

	/* Still some points left to be saved out. */
	if (dp)
	{
		if (dp->npoints == 1)
		{
			LWPOINT *opoint = lwpoint_construct(line->srid, NULL, dp);
			lwgeom_out->type = COLLECTIONTYPE;
			lwgeom_out = lwcollection_add_lwgeom(lwgeom_out, lwpoint_as_lwgeom(opoint));
		}
		else if (dp->npoints > 1)
		{
			LWLINE *oline = lwline_construct(line->srid, NULL, dp);
			lwgeom_out = lwcollection_add_lwgeom(lwgeom_out, lwline_as_lwgeom(oline));
		}
		else
			ptarray_free(dp);
	}

	lwfree(p);
	lwfree(q);
	lwfree(r);

	if (line->bbox && lwgeom_out->ngeoms > 0)
		lwgeom_refresh_bbox((LWGEOM *)lwgeom_out);

	return lwgeom_out;
}

/**
 * Clip an input LWPOLY between two values, on any ordinate input.
 */
static inline LWCOLLECTION *
lwpoly_clip_to_ordinate_range(const LWPOLY *poly, char ordinate, double from, double to)
{
	assert(poly);
	char hasz = FLAGS_GET_Z(poly->flags), hasm = FLAGS_GET_M(poly->flags);
	LWPOLY *poly_res = lwpoly_construct_empty(poly->srid, hasz, hasm);
	LWCOLLECTION *lwgeom_out = lwcollection_construct_empty(MULTIPOLYGONTYPE, poly->srid, hasz, hasm);

	for (uint32_t i = 0; i < poly->nrings; i++)
	{
		/* Ret number of points */
		POINTARRAY *pa = ptarray_clamp_to_ordinate_range(poly->rings[i], ordinate, from, to, LW_TRUE);

		if (!pa)
			return NULL;

		if (pa->npoints >= 4)
			lwpoly_add_ring(poly_res, pa);
		else
		{
			ptarray_free(pa);
			if (i == 0)
				break;
		}
	}
	if (poly_res->nrings > 0)
		lwgeom_out = lwcollection_add_lwgeom(lwgeom_out, (LWGEOM *)poly_res);
	else
		lwpoly_free(poly_res);

	return lwgeom_out;
}

/**
 * Clip an input LWTRIANGLE between two values, on any ordinate input.
 */
static inline LWCOLLECTION *
lwtriangle_clip_to_ordinate_range(const LWTRIANGLE *tri, char ordinate, double from, double to)
{
	assert(tri);
	char hasz = FLAGS_GET_Z(tri->flags), hasm = FLAGS_GET_M(tri->flags);
	LWCOLLECTION *lwgeom_out = lwcollection_construct_empty(TINTYPE, tri->srid, hasz, hasm);
	POINTARRAY *pa = ptarray_clamp_to_ordinate_range(tri->points, ordinate, from, to, LW_TRUE);

	if (!pa)
		return NULL;

	if (pa->npoints >= 4)
	{
		POINT4D first = getPoint4d(pa, 0);
		for (uint32_t i = 1; i < pa->npoints - 2; i++)
		{
			POINT4D p;
			POINTARRAY *tpa = ptarray_construct_empty(hasz, hasm, 4);
			ptarray_append_point(tpa, &first, LW_TRUE);
			getPoint4d_p(pa, i, &p);
			ptarray_append_point(tpa, &p, LW_TRUE);
			getPoint4d_p(pa, i + 1, &p);
			ptarray_append_point(tpa, &p, LW_TRUE);
			ptarray_append_point(tpa, &first, LW_TRUE);
			LWTRIANGLE *otri = lwtriangle_construct(tri->srid, NULL, tpa);
			lwgeom_out = lwcollection_add_lwgeom(lwgeom_out, (LWGEOM *)otri);
		}
	}
	ptarray_free(pa);
	return lwgeom_out;
}

/**
 * Clip an input COLLECTION between two values, on any ordinate input.
 */
static inline LWCOLLECTION *
lwcollection_clip_to_ordinate_range(const LWCOLLECTION *icol, char ordinate, double from, double to)
{
	LWCOLLECTION *lwgeom_out;

	assert(icol);
	if (icol->ngeoms == 1)
		lwgeom_out = lwgeom_clip_to_ordinate_range(icol->geoms[0], ordinate, from, to, 0);
	else
	{
		LWCOLLECTION *col;
		char hasz = lwgeom_has_z(lwcollection_as_lwgeom(icol));
		char hasm = lwgeom_has_m(lwcollection_as_lwgeom(icol));
		uint32_t i;
		lwgeom_out = lwcollection_construct_empty(icol->type, icol->srid, hasz, hasm);
		FLAGS_SET_Z(lwgeom_out->flags, hasz);
		FLAGS_SET_M(lwgeom_out->flags, hasm);
		for (i = 0; i < icol->ngeoms; i++)
		{
			col = lwgeom_clip_to_ordinate_range(icol->geoms[i], ordinate, from, to, 0);
			if (col)
			{
				if (col->type != icol->type)
					lwgeom_out->type = COLLECTIONTYPE;
				lwgeom_out = lwcollection_concat_in_place(lwgeom_out, col);
				lwfree(col->geoms);
				lwcollection_release(col);
			}
		}
	}

	if (icol->bbox)
		lwgeom_refresh_bbox((LWGEOM *)lwgeom_out);

	return lwgeom_out;
}

LWCOLLECTION *
lwgeom_clip_to_ordinate_range(const LWGEOM *lwin, char ordinate, double from, double to, double offset)
{
	LWCOLLECTION *out_col;
	LWCOLLECTION *out_offset;
	uint32_t i;

	/* Ensure 'from' is less than 'to'. */
	if (to < from)
	{
		double t = from;
		from = to;
		to = t;
	}

	if (!lwin)
	{
		lwerror("null input geometry!");
		return NULL;
	}

	switch (lwin->type)
	{
	case LINETYPE:
		out_col = lwline_clip_to_ordinate_range((LWLINE *)lwin, ordinate, from, to);
		break;
	case MULTIPOINTTYPE:
		out_col = lwmpoint_clip_to_ordinate_range((LWMPOINT *)lwin, ordinate, from, to);
		break;
	case POINTTYPE:
		out_col = lwpoint_clip_to_ordinate_range((LWPOINT *)lwin, ordinate, from, to);
		break;
	case POLYGONTYPE:
		out_col = lwpoly_clip_to_ordinate_range((LWPOLY *)lwin, ordinate, from, to);
		break;
	case TRIANGLETYPE:
		out_col = lwtriangle_clip_to_ordinate_range((LWTRIANGLE *)lwin, ordinate, from, to);
		break;
	case TINTYPE:
	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
	case COLLECTIONTYPE:
	case POLYHEDRALSURFACETYPE:
		out_col = lwcollection_clip_to_ordinate_range((LWCOLLECTION *)lwin, ordinate, from, to);
		break;
	default:
		lwerror("This function does not accept %s geometries.", lwtype_name(lwin->type));
		return NULL;
	}

	/* Stop if result is NULL */
	if (!out_col)
	{
		lwerror("Clipping routine returned NULL");
		return NULL;
	}

	/* Return if we aren't going to offset the result */
	if (FP_IS_ZERO(offset) || lwgeom_is_empty(lwcollection_as_lwgeom(out_col)))
		return out_col;

	/* Construct a collection to hold our outputs. */
	/* Things get ugly: GEOS offset drops Z's and M's so we have to drop ours */
	out_offset = lwcollection_construct_empty(MULTILINETYPE, lwin->srid, 0, 0);

	/* Try and offset the linear portions of the return value */
	for (i = 0; i < out_col->ngeoms; i++)
	{
		int type = out_col->geoms[i]->type;
		if (type == POINTTYPE)
		{
			lwnotice("lwgeom_clip_to_ordinate_range cannot offset a clipped point");
			continue;
		}
		else if (type == LINETYPE)
		{
			/* lwgeom_offsetcurve(line, offset, quadsegs, joinstyle (round), mitrelimit) */
			LWGEOM *lwoff = lwgeom_offsetcurve(out_col->geoms[i], offset, 8, 1, 5.0);
			if (!lwoff)
			{
				lwcollection_free(out_offset);
				lwcollection_free(out_col);
				lwerror("lwgeom_offsetcurve returned null");
				return NULL;
			}
			lwcollection_add_lwgeom(out_offset, lwoff);
		}
		else
		{
			lwcollection_free(out_offset);
			lwcollection_free(out_col);
			lwerror("Unexpected type (%s) in the offset routine", lwtype_name(type));
			return NULL;
		}
	}

	lwcollection_free(out_col);
	return out_offset;
}

LWCOLLECTION *
lwgeom_locate_between(const LWGEOM *lwin, double from, double to, double offset)
{
	if (!lwgeom_has_m(lwin))
	{
		lwerror("Input geometry does not have a measure dimension");
		return NULL;
	}

	return lwgeom_clip_to_ordinate_range(lwin, 'M', from, to, offset);
}

double
lwgeom_interpolate_point(const LWGEOM *lwin, const LWPOINT *lwpt)
{
	POINT4D p, p_proj = {0};

	if (!lwin)
	{
		lwerror("null input geometry!");
		return 0.0;
	}

	if (!lwgeom_has_m(lwin))
	{
		lwerror("Input geometry does not have a measure dimension");
		return 0.0;
	}

	if (lwgeom_is_empty(lwin) || lwpoint_is_empty(lwpt))
	{
		lwerror("Input geometry is empty");
		return 0.0;
	}

	switch (lwin->type)
	{
	case LINETYPE:
	{
		LWLINE *lwline = lwgeom_as_lwline(lwin);
		if (!lwpoint_getPoint4d_p(lwpt, &p))
		{
			lwerror("Input geometry is empty");
			return 0.0;
		}
		ptarray_locate_point(lwline->points, &p, NULL, &p_proj);
		return p_proj.m;
	}
	default:
		lwerror("This function does not accept %s geometries.", lwtype_name(lwin->type));
		return 0.0;
	}
}

double
lwgeom_interpolate_point_3d(const LWGEOM *lwin, const LWPOINT *lwpt)
{
	POINT4D p, A, B, closest;
	double mindist2 = DBL_MAX;
	double best_m = 0.0;
	uint32_t i;

	if (!lwin)
	{
		lwerror("null input geometry!");
		return 0.0;
	}

	if (!lwgeom_has_m(lwin))
	{
		lwerror("Input geometry does not have a measure dimension");
		return 0.0;
	}

	if (!lwgeom_has_z(lwin))
	{
		lwerror("Input geometry does not have a Z dimension");
		return 0.0;
	}

	if (lwgeom_is_empty(lwin) || lwpoint_is_empty(lwpt))
	{
		lwerror("Input geometry is empty");
		return 0.0;
	}

	switch (lwin->type)
	{
	case LINETYPE:
	{
		LWLINE *lwline = lwgeom_as_lwline(lwin);
		POINTARRAY *pa = lwline->points;

		if (!lwpoint_getPoint4d_p(lwpt, &p))
			lwerror("Input geometry is empty");

		if (pa->npoints == 1)
		{
			getPoint4d_p(pa, 0, &closest);
			return closest.m;
		}

		for (i = 0; i < pa->npoints - 1; i++)
		{
			double dx, dy, dz, len2, r;
			double cx, cy, cz, d2;

			getPoint4d_p(pa, i, &A);
			getPoint4d_p(pa, i + 1, &B);

			dx = B.x - A.x;
			dy = B.y - A.y;
			dz = B.z - A.z;
			len2 = dx * dx + dy * dy + dz * dz;

			if (len2 == 0.0)
			{
				/* Degenerate segment: distance to point A */
				r = 0.0;
			}
			else
			{
				r = ((p.x - A.x) * dx + (p.y - A.y) * dy + (p.z - A.z) * dz) / len2;
				if (r < 0.0) r = 0.0;
				if (r > 1.0) r = 1.0;
			}

			cx = A.x + r * dx;
			cy = A.y + r * dy;
			cz = A.z + r * dz;

			d2 = (p.x - cx) * (p.x - cx) + (p.y - cy) * (p.y - cy) + (p.z - cz) * (p.z - cz);

			if (d2 < mindist2)
			{
				mindist2 = d2;
				best_m = A.m + r * (B.m - A.m);
			}
		}
		break;
	}
	default:
		lwerror("This function does not accept %s geometries.", lwtype_name(lwin->type));
	}
	return best_m;
}

/*
 * Time of closest point of approach
 *
 * Given two vectors (p1-p2 and q1-q2) and
 * a time range (t1-t2) return the time in which
 * a point p is closest to a point q on their
 * respective vectors, and the actual points
 *
 * Here we use algorithm from softsurfer.com
 * that can be found here
 * http://softsurfer.com/Archive/algorithm_0106/algorithm_0106.htm
 *
 * @param p0 start of first segment, will be set to actual
 *           closest point of approach on segment.
 * @param p1 end of first segment
 * @param q0 start of second segment, will be set to actual
 *           closest point of approach on segment.
 * @param q1 end of second segment
 * @param t0 start of travel time
 * @param t1 end of travel time
 *
 * @return time of closest point of approach
 *
 */
static double
segments_tcpa(POINT4D *p0, const POINT4D *p1, POINT4D *q0, const POINT4D *q1, double t0, double t1)
{
	POINT3DZ pv; /* velocity of p, aka u */
	POINT3DZ qv; /* velocity of q, aka v */
	POINT3DZ dv; /* velocity difference */
	POINT3DZ w0; /* vector between first points */

	/*
	  lwnotice("FROM %g,%g,%g,%g -- %g,%g,%g,%g",
	    p0->x, p0->y, p0->z, p0->m,
	    p1->x, p1->y, p1->z, p1->m);
	  lwnotice("  TO %g,%g,%g,%g -- %g,%g,%g,%g",
	    q0->x, q0->y, q0->z, q0->m,
	    q1->x, q1->y, q1->z, q1->m);
	*/

	/* PV aka U */
	pv.x = (p1->x - p0->x);
	pv.y = (p1->y - p0->y);
	pv.z = (p1->z - p0->z);
	/*lwnotice("PV:  %g, %g, %g", pv.x, pv.y, pv.z);*/

	/* QV aka V */
	qv.x = (q1->x - q0->x);
	qv.y = (q1->y - q0->y);
	qv.z = (q1->z - q0->z);
	/*lwnotice("QV:  %g, %g, %g", qv.x, qv.y, qv.z);*/

	dv.x = pv.x - qv.x;
	dv.y = pv.y - qv.y;
	dv.z = pv.z - qv.z;
	/*lwnotice("DV:  %g, %g, %g", dv.x, dv.y, dv.z);*/

	/* Distance at any given time, with t0 */
	w0.x = (p0->x - q0->x);
	w0.y = (p0->y - q0->y);
	w0.z = (p0->z - q0->z);

	double dscale = fmax(fmax(fabs(dv.x), fabs(dv.y)), fabs(dv.z));
	double wscale = fmax(fmax(fabs(w0.x), fabs(w0.y)), fabs(w0.z));
	if (dscale == 0.0 || wscale == 0.0)
		return t0;

	/* Keep unscaled dot products in the safe magnitude range to avoid extra rounding. */
	double t;
	if (dscale >= 1e-150 && dscale < 1e150 && wscale >= 1e-150 && wscale < 1e150)
	{
		double dv2 = DOT(dv, dv);
		if (dv2 == 0.0)
			return t0;
		t = -DOT(w0, dv) / dv2;
	}
	else if (isfinite(dscale) && isfinite(wscale))
	{
		/* Scale by exact powers of two so mantissas and exact orthogonality are preserved. */
		int dexp = 0, wexp = 0;
		frexp(dscale, &dexp);
		frexp(wscale, &wexp);
		VECTOR3D ds = {ldexp(dv.x, -dexp), ldexp(dv.y, -dexp), ldexp(dv.z, -dexp)};
		VECTOR3D ws = {ldexp(w0.x, -wexp), ldexp(w0.y, -wexp), ldexp(w0.z, -wexp)};
		double num = DOT(ws, ds);
		if (num == 0.0)
			return t0;
		t = ldexp(-num / DOT(ds, ds), wexp - dexp);
	}
	else
	{
		double dv2 = DOT(dv, dv);
		if (dv2 == 0.0)
			return t0;
		t = -DOT(w0, dv) / dv2;
	}
	/*lwnotice("CLOSEST TIME (fraction): %g", t);*/

	if (isnan(t) || t <= 0.0)
		return t0;
	if (t >= 1.0)
	{
		*p0 = *p1;
		*q0 = *q1;
		return t1;
	}

	/* Interpolate with convex weights while preserving constant ordinates. */
	p0->x = interp_ord(p0->x, p1->x, t);
	p0->y = interp_ord(p0->y, p1->y, t);
	p0->z = interp_ord(p0->z, p1->z, t);
	q0->x = interp_ord(q0->x, q1->x, t);
	q0->y = interp_ord(q0->y, q1->y, t);
	q0->z = interp_ord(q0->z, q1->z, t);
	return interp_ord(t0, t1, t);
}

static int
ptarray_collect_mvals(const POINTARRAY *pa, double tmin, double tmax, double *mvals)
{
	POINT4D pbuf;
	uint32_t i, n = 0;
	for (i = 0; i < pa->npoints; ++i)
	{
		getPoint4d_p(pa, i, &pbuf); /* could be optimized */
		if (pbuf.m >= tmin && pbuf.m <= tmax)
			mvals[n++] = pbuf.m;
	}
	return n;
}

static int
compare_double(const void *pa, const void *pb)
{
	double a = *((double *)pa);
	double b = *((double *)pb);
	if (a < b)
		return -1;
	else if (a > b)
		return 1;
	else
		return 0;
}

/* Return number of elements in unique array */
static int
uniq(double *vals, int nvals)
{
	int i, last = 0;

	if (nvals < 1)
		return 0;

	for (i = 1; i < nvals; ++i)
	{
		// lwnotice("(I%d):%g", i, vals[i]);
		if (vals[i] != vals[last])
		{
			vals[++last] = vals[i];
			// lwnotice("(O%d):%g", last, vals[last]);
		}
	}
	return last + 1;
}

/*
 * Find point at a given measure
 *
 * The function assumes measures are linear so that always a single point
 * is returned for a single measure.
 *
 * @param pa the point array to perform search on
 * @param m the measure to search for
 * @param p the point to write result into
 * @param from the segment number to start from
 *
 * @return the segment number the point was found into
 *         or -1 if given measure was out of the known range.
 */
static int
ptarray_locate_along_linear(const POINTARRAY *pa, double m, POINT4D *p, uint32_t from)
{
	uint32_t i = from;
	POINT4D p1, p2;

	/* Walk through each segment in the point array */
	getPoint4d_p(pa, i, &p1);
	for (i = from + 1; i < pa->npoints; i++)
	{
		getPoint4d_p(pa, i, &p2);

		if (segment_locate_along(&p1, &p2, m, 0, p) == LW_TRUE)
			return i - 1; /* found */

		p1 = p2;
	}

	return -1; /* not found */
}

static int
lwgeom_cpa_lines(const LWGEOM *g1, const LWGEOM *g2, const LWLINE **l1, const LWLINE **l2)
{
	if (!lwgeom_has_m(g1) || !lwgeom_has_m(g2))
	{
		lwerror("Both input geometries must have a measure dimension");
		return LW_FAILURE;
	}

	*l1 = lwgeom_as_lwline(g1);
	*l2 = lwgeom_as_lwline(g2);
	if (!*l1 || !*l2)
	{
		lwerror("Both input geometries must be linestrings");
		return LW_FAILURE;
	}

	if ((*l1)->points->npoints < 2 || (*l2)->points->npoints < 2)
	{
		lwerror("Both input lines must have at least 2 points");
		return LW_FAILURE;
	}
	return LW_SUCCESS;
}

static double *
lwline_cpa_mvals(const LWLINE *l1, const LWLINE *l2, double *tmin, int *nmvals)
{
	GBOX gbox1 = {0}, gbox2 = {0};

	/* Cached boxes may have lost precision through float rounding. */
	lwgeom_calculate_gbox(lwline_as_lwgeom(l1), &gbox1);
	lwgeom_calculate_gbox(lwline_as_lwgeom(l2), &gbox2);
	*tmin = FP_MAX(gbox1.mmin, gbox2.mmin);
	double tmax = FP_MIN(gbox1.mmax, gbox2.mmax);
	if (tmax < *tmin)
		return NULL;

	double *values = lwalloc(sizeof(double) * (l1->points->npoints + l2->points->npoints));
	int count = ptarray_collect_mvals(l1->points, *tmin, tmax, values);
	count += ptarray_collect_mvals(l2->points, *tmin, tmax, values + count);
	qsort(values, count, sizeof(double), compare_double);
	*nmvals = uniq(values, count);

	/* An overlapping box range may still yield no usable measures. */
	if (!*nmvals)
	{
		lwfree(values);
		return NULL;
	}
	return values;
}

double
lwgeom_tcpa(const LWGEOM *g1, const LWGEOM *g2, double *mindist)
{
	const LWLINE *l1, *l2;
	int i;
	double tmin;
	int nmvals;
	double mintime;
	double best_dist = DBL_MAX;
	double best_dist2 = DBL_MAX;

	if (!lwgeom_cpa_lines(g1, g2, &l1, &l2))
		return -1;

	double *mvals = lwline_cpa_mvals(l1, l2, &tmin, &nmvals);
	if (!mvals)
		return -2;

	if (nmvals < 2)
	{
		{
			/* there's a single time, must be that one... */
			double t0 = mvals[0];
			POINT4D p0, p1;
			LWDEBUGF(1, "Inputs only exist both at a single time (%g)", t0);
			if (mindist)
			{
				if (-1 == ptarray_locate_along_linear(l1->points, t0, &p0, 0))
				{
					lwfree(mvals);
					lwerror("Could not find point with M=%g on first geom", t0);
					return -1;
				}
				if (-1 == ptarray_locate_along_linear(l2->points, t0, &p1, 0))
				{
					lwfree(mvals);
					lwerror("Could not find point with M=%g on second geom", t0);
					return -1;
				}
				*mindist = lw_hypot3d(p1.x - p0.x, p1.y - p0.y, p1.z - p0.z);
			}
			lwfree(mvals);
			return t0;
		}
	}

	/*
	 * For each consecutive pair of measures, compute time of closest point
	 * approach and actual distance between points at that time
	 */
	mintime = tmin;
	for (i = 1; i < nmvals; ++i)
	{
		double t0 = mvals[i - 1];
		double t1 = mvals[i];
		double t;
		POINT4D p0, p1, q0, q1;
		int seg;

		// lwnotice("T %g-%g", t0, t1);

		seg = ptarray_locate_along_linear(l1->points, t0, &p0, 0);
		if (-1 == seg)
			continue; /* possible, if GBOX is approximated */
		// lwnotice("Measure %g on segment %d of line 1: %g, %g, %g", t0, seg, p0.x, p0.y, p0.z);

		seg = ptarray_locate_along_linear(l1->points, t1, &p1, seg);
		if (-1 == seg)
			continue; /* possible, if GBOX is approximated */
		// lwnotice("Measure %g on segment %d of line 1: %g, %g, %g", t1, seg, p1.x, p1.y, p1.z);

		seg = ptarray_locate_along_linear(l2->points, t0, &q0, 0);
		if (-1 == seg)
			continue; /* possible, if GBOX is approximated */
		// lwnotice("Measure %g on segment %d of line 2: %g, %g, %g", t0, seg, q0.x, q0.y, q0.z);

		seg = ptarray_locate_along_linear(l2->points, t1, &q1, seg);
		if (-1 == seg)
			continue; /* possible, if GBOX is approximated */
		// lwnotice("Measure %g on segment %d of line 2: %g, %g, %g", t1, seg, q1.x, q1.y, q1.z);

		t = segments_tcpa(&p0, &p1, &q0, &q1, t0, t1);

		/*
		lwnotice("Closest points: %g,%g,%g and %g,%g,%g at time %g",
		p0.x, p0.y, p0.z,
		q0.x, q0.y, q0.z, t);
		*/

		double dx = q0.x - p0.x;
		double dy = q0.y - p0.y;
		double dz = q0.z - p0.z;
		double ax = fabs(dx), ay = fabs(dy), az = fabs(dz);
		double dist2 = (ax < 1e150 && ay < 1e150 && az < 1e150 &&
				(ax >= 1e-150 || ay >= 1e-150 || az >= 1e-150 || (ax == 0.0 && ay == 0.0 && az == 0.0)))
				   ? dx * dx + dy * dy + dz * dz
				   : INFINITY;
		double dist = isfinite(dist2) ? sqrt(dist2) : lw_hypot3d(dx, dy, dz);
		if (dist < best_dist || (dist == best_dist && dist2 < best_dist2))
		{
			best_dist = dist;
			best_dist2 = dist2;
			mintime = t;
			// lwnotice("MINTIME: %g", mintime);
		}
	}

	/*
	 * Release memory
	 */

	lwfree(mvals);

	if (mindist)
	{
		*mindist = best_dist;
	}
	/*lwnotice("MINDIST: %g", sqrt(mindist2));*/

	return mintime;
}

int
lwgeom_cpa_within(const LWGEOM *g1, const LWGEOM *g2, double maxdist)
{
	const LWLINE *l1, *l2;
	int i;
	double tmin;
	int nmvals;
	double maxdist2 = (maxdist == 0.0 || (maxdist >= 1e-150 && maxdist < 1e150)) ? maxdist * maxdist : -1.0;
	int within = LW_FALSE;

	if (!lwgeom_cpa_lines(g1, g2, &l1, &l2))
		return LW_FALSE;

	double *mvals = lwline_cpa_mvals(l1, l2, &tmin, &nmvals);
	if (!mvals)
		return LW_FALSE;

	if (nmvals < 2)
	{
		/* there's a single time, must be that one... */
		double t0 = mvals[0];
		POINT4D p0, p1;
		LWDEBUGF(1, "Inputs only exist both at a single time (%g)", t0);
		if (-1 == ptarray_locate_along_linear(l1->points, t0, &p0, 0))
		{
			lwnotice("Could not find point with M=%g on first geom", t0);
			return LW_FALSE;
		}
		if (-1 == ptarray_locate_along_linear(l2->points, t0, &p1, 0))
		{
			lwnotice("Could not find point with M=%g on second geom", t0);
			return LW_FALSE;
		}
		if (lw_hypot3d(p1.x - p0.x, p1.y - p0.y, p1.z - p0.z) <= maxdist)
			within = LW_TRUE;
		lwfree(mvals);
		return within;
	}

	/*
	 * For each consecutive pair of measures, compute time of closest point
	 * approach and actual distance between points at that time
	 */
	for (i = 1; i < nmvals; ++i)
	{
		double t0 = mvals[i - 1];
		double t1 = mvals[i];
#if POSTGIS_DEBUG_LEVEL >= 1
		double t;
#endif
		POINT4D p0, p1, q0, q1;
		int seg;

		// lwnotice("T %g-%g", t0, t1);

		seg = ptarray_locate_along_linear(l1->points, t0, &p0, 0);
		if (-1 == seg)
			continue; /* possible, if GBOX is approximated */
		// lwnotice("Measure %g on segment %d of line 1: %g, %g, %g", t0, seg, p0.x, p0.y, p0.z);

		seg = ptarray_locate_along_linear(l1->points, t1, &p1, seg);
		if (-1 == seg)
			continue; /* possible, if GBOX is approximated */
		// lwnotice("Measure %g on segment %d of line 1: %g, %g, %g", t1, seg, p1.x, p1.y, p1.z);

		seg = ptarray_locate_along_linear(l2->points, t0, &q0, 0);
		if (-1 == seg)
			continue; /* possible, if GBOX is approximated */
		// lwnotice("Measure %g on segment %d of line 2: %g, %g, %g", t0, seg, q0.x, q0.y, q0.z);

		seg = ptarray_locate_along_linear(l2->points, t1, &q1, seg);
		if (-1 == seg)
			continue; /* possible, if GBOX is approximated */
			// lwnotice("Measure %g on segment %d of line 2: %g, %g, %g", t1, seg, q1.x, q1.y, q1.z);

#if POSTGIS_DEBUG_LEVEL >= 1
		t =
#endif
		    segments_tcpa(&p0, &p1, &q0, &q1, t0, t1);

		/*
		lwnotice("Closest points: %g,%g,%g and %g,%g,%g at time %g",
		p0.x, p0.y, p0.z,
		q0.x, q0.y, q0.z, t);
		*/

		double dx = q0.x - p0.x;
		double dy = q0.y - p0.y;
		double dz = q0.z - p0.z;
		double ax = fabs(dx), ay = fabs(dy), az = fabs(dz);
		int hit;
		if (maxdist2 >= 0.0 && ax < 1e150 && ay < 1e150 && az < 1e150 &&
		    (ax >= 1e-150 || ay >= 1e-150 || az >= 1e-150 || (ax == 0.0 && ay == 0.0 && az == 0.0)))
			hit = (dx * dx + dy * dy + dz * dz <= maxdist2);
		else
			hit = (lw_hypot3d(dx, dy, dz) <= maxdist);
		if (hit)
		{
			LWDEBUGF(1, "Within distance %g at time %g, breaking", lw_hypot3d(dx, dy, dz), t);
			within = LW_TRUE;
			break;
		}
	}

	/*
	 * Release memory
	 */

	lwfree(mvals);

	return within;
}
