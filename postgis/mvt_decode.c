/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Pure-C Mapbox Vector Tile 2.x geometry decoding and inverse projection. */

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include "liblwgeom_internal.h"
#include "mvt_decode.h"

typedef struct {
	const uint32_t *words;
	size_t left;
	POINT4D point;
} MVTCursor;

/* MoveTo and LineTo are followed by count pairs of zigzag deltas. */
static bool
mvt_command(MVTCursor *cursor, uint32_t command, uint32_t *count_out, const char **err)
{
	uint32_t word, count;

	if (!cursor->left)
	{
		*err = "missing geometry command";
		return false;
	}
	word = *cursor->words++;
	cursor->left--;
	count = word >> 3;
	if ((word & 7) != command || count == 0 || count > cursor->left / 2)
	{
		*err = "invalid geometry command or count";
		return false;
	}
	*count_out = count;
	return true;
}

static int32_t
mvt_delta(uint32_t value)
{ return (int32_t)((value >> 1) ^ (0u - (value & 1u))); }

static bool
mvt_advance(MVTCursor *cursor, const char **err)
{
	cursor->point.x += mvt_delta(cursor->words[0]);
	cursor->point.y += mvt_delta(cursor->words[1]);
	cursor->words += 2;
	cursor->left -= 2;
	/* A double represents consecutive integers only below 2^53. */
	if (fabs(cursor->point.x) >= 0x1p53 || fabs(cursor->point.y) >= 0x1p53)
	{
		*err = "coordinate exceeds exact integer range";
		return false;
	}
	return true;
}

static bool
mvt_decode_linear_parts(MVTCursor cursor,
			size_t max_points,
			mvt_interrupt_cb check_interrupt,
			bool polygon,
			LWCOLLECTION *parts,
			const char **err)
{
	LWPOLY *poly = NULL;

	while (cursor.left)
	{
		POINT4D start;
		POINTARRAY *points;
		uint32_t move_count, count;
		double area;

		if (check_interrupt)
			check_interrupt();
		if (!mvt_command(&cursor, 1, &move_count, err))
			return false;
		if (move_count != 1)
		{
			*err = "expected a single MoveTo";
			return false;
		}
		if (!mvt_advance(&cursor, err))
			return false;
		start = cursor.point;
		if (!mvt_command(&cursor, 2, &count, err))
			return false;
		if (max_points < 2 || (size_t)count + 2 > max_points)
		{
			*err = "too many points in one part";
			return false;
		}
		points = ptarray_construct_empty(0, 0, count + 1 + polygon);
		ptarray_append_point(points, &start, LW_TRUE);
		for (uint32_t i = 0; i < count; i++)
		{
			if ((i & 4095) == 0 && check_interrupt)
				check_interrupt();
			if (!mvt_advance(&cursor, err))
			{
				ptarray_free(points);
				return false;
			}
			ptarray_append_point(points, &cursor.point, LW_TRUE);
		}
		if (!polygon)
		{
			LWLINE *line = lwline_construct(SRID_UNKNOWN, NULL, points);
			lwcollection_add_lwgeom(parts, lwline_as_lwgeom(line));
			continue;
		}

		/* ClosePath appends the first vertex without moving the cursor. */
		if (count < 2 || !cursor.left || *cursor.words != 15)
		{
			*err = "expected a polygon ring ending in ClosePath";
			ptarray_free(points);
			return false;
		}
		cursor.words++;
		cursor.left--;
		ptarray_append_point(points, &start, LW_TRUE);
		/* Tile Y increases downwards. PostGIS signed area is negative for shells. */
		area = ptarray_signed_area(points);
		if (area == 0)
		{
			*err = "zero-area polygon ring";
			ptarray_free(points);
			return false;
		}
		if (area < 0)
		{
			poly = lwpoly_construct_empty(SRID_UNKNOWN, 0, 0);
			lwcollection_add_lwgeom(parts, lwpoly_as_lwgeom(poly));
		}
		if (!poly)
		{
			*err = "interior ring before exterior ring";
			ptarray_free(points);
			return false;
		}
		if (lwpoly_add_ring(poly, points) == LW_FAILURE)
		{
			*err = "too many rings in polygon";
			ptarray_free(points);
			return false;
		}
	}

	return true;
}

LWGEOM *
mvt_decode_geometry(const VectorTile__Tile__Feature *feature,
		    size_t max_points,
		    mvt_interrupt_cb check_interrupt,
		    const char **err)
{
	MVTCursor cursor;
	uint32_t type;
	LWCOLLECTION *parts;

	if (!feature || !feature->n_geometry || !feature->geometry)
	{
		*err = "missing geometry";
		return NULL;
	}

	cursor = (MVTCursor){.words = feature->geometry, .left = feature->n_geometry};
	type = feature->type;

	if (type == VECTOR_TILE__TILE__GEOM_TYPE__POINT)
	{
		uint32_t count;

		if (!mvt_command(&cursor, 1, &count, err))
			return NULL;
		if (cursor.left != 2 * (size_t)count)
		{
			*err = "unexpected command after points";
			return NULL;
		}
		if ((size_t)count > max_points)
		{
			*err = "too many points in one part";
			return NULL;
		}
		if (count == 1)
		{
			if (!mvt_advance(&cursor, err))
				return NULL;
			return lwpoint_as_lwgeom(lwpoint_make2d(SRID_UNKNOWN, cursor.point.x, cursor.point.y));
		}
		parts = lwcollection_construct_empty(MULTIPOINTTYPE, SRID_UNKNOWN, 0, 0);
		for (uint32_t i = 0; i < count; i++)
		{
			LWPOINT *point;
			if ((i & 4095) == 0 && check_interrupt)
				check_interrupt();
			if (!mvt_advance(&cursor, err))
			{
				lwcollection_free(parts);
				return NULL;
			}
			point = lwpoint_make2d(SRID_UNKNOWN, cursor.point.x, cursor.point.y);
			lwcollection_add_lwgeom(parts, lwpoint_as_lwgeom(point));
		}
	}
	else
	{
		bool polygon = type == VECTOR_TILE__TILE__GEOM_TYPE__POLYGON;
		if (!polygon && type != VECTOR_TILE__TILE__GEOM_TYPE__LINESTRING)
		{
			*err = "unsupported geometry type";
			return NULL;
		}

		parts = lwcollection_construct_empty(polygon ? MULTIPOLYGONTYPE : MULTILINETYPE, SRID_UNKNOWN, 0, 0);
		if (!mvt_decode_linear_parts(cursor, max_points, check_interrupt, polygon, parts, err))
		{
			lwcollection_free(parts);
			return NULL;
		}
	}

	if (parts->ngeoms == 1)
	{
		LWGEOM *single = parts->geoms[0];
		parts->ngeoms = 0;
		lwcollection_free(parts);
		return single;
	}
	return lwcollection_as_lwgeom(parts);
}

bool
mvt_unproject_geometry(LWGEOM *geom, const GBOX *bounds, uint32_t extent, int32_t srid, const char **err)
{
	AFFINE affine = {0};
	GBOX outbox;
	double width, height, afac, efac;

	if (!geom || !bounds || !extent)
	{
		*err = "invalid bounds or extent for unprojection";
		return false;
	}
	if (!isfinite(bounds->xmin) || !isfinite(bounds->xmax) || !isfinite(bounds->ymin) || !isfinite(bounds->ymax))
	{
		*err = "non-finite bounds";
		return false;
	}
	width = bounds->xmax - bounds->xmin;
	height = bounds->ymax - bounds->ymin;
	if (!isfinite(width) || !isfinite(height) || width <= 0.0 || height <= 0.0)
	{
		*err = "bounds must have positive width and height";
		return false;
	}
	afac = width / (double)extent;
	efac = -height / (double)extent;
	if (!isfinite(afac) || !isfinite(efac))
	{
		*err = "non-finite unprojection scale";
		return false;
	}

	affine.afac = afac;
	affine.efac = efac;
	affine.ifac = 1.0;
	affine.xoff = bounds->xmin;
	affine.yoff = bounds->ymax;
	lwgeom_drop_bbox(geom);
	lwgeom_affine(geom, &affine);

	if (lwgeom_calculate_gbox(geom, &outbox) == LW_FAILURE || !isfinite(outbox.xmin) || !isfinite(outbox.xmax) ||
	    !isfinite(outbox.ymin) || !isfinite(outbox.ymax))
	{
		*err = "unprojected coordinates overflow finite range";
		return false;
	}

	lwgeom_set_srid(geom, srid);
	return true;
}

bool
mvt_validate_feature_tags(const VectorTile__Tile__Layer *layer,
			  const VectorTile__Tile__Feature *feature,
			  mvt_interrupt_cb check_interrupt,
			  const char **err)
{
	if (!layer || !feature)
	{
		*err = "missing layer or feature";
		return false;
	}
	if (feature->n_tags % 2)
	{
		*err = "incomplete property pair";
		return false;
	}
	for (size_t i = 0; i < feature->n_tags; i += 2)
	{
		uint32_t key = feature->tags[i];
		uint32_t value = feature->tags[i + 1];
		const VectorTile__Tile__Value *v;

		if ((i & 4095) == 0 && check_interrupt)
			check_interrupt();
		if (key >= layer->n_keys || value >= layer->n_values)
		{
			*err = "property index out of range";
			return false;
		}
		v = layer->values[value];
		if (!v)
		{
			*err = "missing property value";
			return false;
		}
		switch (v->test_oneof_case)
		{
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_STRING_VALUE:
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_BOOL_VALUE:
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_INT_VALUE:
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_SINT_VALUE:
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_UINT_VALUE:
			break;
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_FLOAT_VALUE:
			if (!isfinite(v->float_value))
			{
				*err = "non-finite property value";
				return false;
			}
			break;
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_DOUBLE_VALUE:
			if (!isfinite(v->double_value))
			{
				*err = "non-finite property value";
				return false;
			}
			break;
		default:
			*err = "missing property value";
			return false;
		}
	}
	return true;
}
