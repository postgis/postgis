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
 * Copyright 2009 Paul Ramsey <pramsey@cleverelephant.ca>
 * Copyright 2017 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

/*
*  GSERIALIZED version 2 includes an optional extended flags uint64_t
*  before the optional bounding box. There may be other optional
*  components before the data area, but they all must be double
*  aligned to that the ordinates remain double aligned.
*
*  <size> size        Used by PgSQL VARSIZE   g->size
*  <srid               3 bytes                g->srid
*   gflags>            1 byte                 g->gflags
*  [<extendedflags>   Optional extended flags (check flags for cue)
*   <extendedflags>]
*  [<bbox-xmin>       Optional bounding box (check flags for cue)
*   <bbox-xmax>       Number of dimensions is variable
*   <bbox-ymin>       and also indicated in the flags
*   <bbox-ymax>]
*  ...
*  data area
*/

#include "liblwgeom_internal.h"
#include "lwgeom_log.h"
#include "lwgeodetic.h"
#include "gserialized2.h"

#include <stddef.h>
#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define POSTGIS_ASAN_ALLOCATOR_SIZE 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__)
#define POSTGIS_ASAN_ALLOCATOR_SIZE 1
#endif
#if defined(POSTGIS_ASAN_ALLOCATOR_SIZE)
#include <sanitizer/allocator_interface.h>
#endif

/***********************************************************************
* GSERIALIZED metadata utility functions.
*/

static int gserialized2_read_gbox_p(const GSERIALIZED *g, GBOX *gbox);
static int gserialized2_payload_bounds(const GSERIALIZED *g, uint8_t **start, uint8_t **end);
static int gserialized2_validate_geometry_buffer(uint8_t *data_ptr, uint8_t *data_end, lwflags_t lwflags, size_t *size);

static int
gserialized2_validate_nurbs(uint32_t npoints,
			    uint32_t degree,
			    uint32_t nweights,
			    uint32_t nknots,
			    const double *weights,
			    const double *knots)
{
	uint32_t i;
	size_t expected_nknots;

	if (degree < 1 || degree > 10)
	{
		lwerror("NURBS: degree %u outside valid range [1,10]", degree);
		return LW_FAILURE;
	}

	if (npoints == 0)
	{
		if (nweights != 0 || nknots != 0)
		{
			lwerror("NURBS: empty curve cannot declare weights or knots");
			return LW_FAILURE;
		}
		return LW_SUCCESS;
	}

	if (npoints < degree + 1)
	{
		lwerror("NURBS: npoints (%u) must be at least degree + 1 (%u)", npoints, degree + 1);
		return LW_FAILURE;
	}

	if (nweights > 0 && nweights != npoints)
	{
		lwerror("NURBS: nweights (%u) must equal number of control points (%u)", nweights, npoints);
		return LW_FAILURE;
	}

	expected_nknots = (size_t)npoints + degree + 1;
	if (nknots > 0 && nknots != expected_nknots)
	{
		lwerror("NURBS: nknots (%u) must equal npoints + degree + 1 (%zu)", nknots, expected_nknots);
		return LW_FAILURE;
	}

	for (i = 0; i < nweights; i++)
	{
		if (!isfinite(weights[i]) || weights[i] <= 0.0)
		{
			lwerror("NURBS: weight[%u] = %g must be finite and > 0", i, weights[i]);
			return LW_FAILURE;
		}
	}

	for (i = 1; i < nknots; i++)
	{
		if (!isfinite(knots[i]) || knots[i] < knots[i - 1])
		{
			lwerror("NURBS: knot[%u] = %g must be finite and >= knot[%u] = %g",
				i,
				knots[i],
				i - 1,
				knots[i - 1]);
			return LW_FAILURE;
		}
	}

	return LW_SUCCESS;
}

static size_t
gserialized2_buffer_size(const GSERIALIZED *g)
{
	size_t gsize = LWSIZE_GET(g->size);
#if defined(POSTGIS_ASAN_ALLOCATOR_SIZE)
	size_t allocated_size = __sanitizer_get_allocated_size(g);
	if (allocated_size > 0 && allocated_size < gsize)
		return allocated_size;
#endif
	return gsize;
}

lwflags_t gserialized2_get_lwflags(const GSERIALIZED *g)
{
	lwflags_t lwflags = 0;
	uint8_t gflags = g->gflags;
	size_t gsize = gserialized2_buffer_size(g);
	FLAGS_SET_Z(lwflags, G2FLAGS_GET_Z(gflags));
	FLAGS_SET_M(lwflags, G2FLAGS_GET_M(gflags));
	FLAGS_SET_BBOX(lwflags, G2FLAGS_GET_BBOX(gflags));
	FLAGS_SET_GEODETIC(lwflags, G2FLAGS_GET_GEODETIC(gflags));
	if (G2FLAGS_GET_EXTENDED(gflags))
	{
		uint64_t xflags = 0;
		if (gsize < offsetof(GSERIALIZED, data) + sizeof(uint64_t))
		{
			lwerror("%s: GSERIALIZED too small for extended flags", __func__);
			return lwflags;
		}
		memcpy(&xflags, g->data, sizeof(uint64_t));
		FLAGS_SET_SOLID(lwflags, xflags & G2FLAG_X_SOLID);
	}
	return lwflags;
}

static int lwflags_uses_extended_flags(lwflags_t lwflags)
{
	lwflags_t core_lwflags = LWFLAG_Z | LWFLAG_M | LWFLAG_BBOX | LWFLAG_GEODETIC;
	return (lwflags & (~core_lwflags)) != 0;
}


static inline size_t gserialized2_box_size(const GSERIALIZED *g)
{
	if (G2FLAGS_GET_GEODETIC(g->gflags))
		return 6 * sizeof(float);
	else
		return 2 * G2FLAGS_NDIMS(g->gflags) * sizeof(float);
}

static inline size_t gserialized2_header_size(const GSERIALIZED *g)
{
	uint32_t sz = 8; /* varsize (4) + srid(3) + flags (1) */

	if (gserialized2_has_extended(g))
		sz += 8;

	if (gserialized2_has_bbox(g))
		sz += gserialized2_box_size(g);

	return sz;
}

/* Returns a pointer to the start of the geometry data */
static inline uint8_t *
gserialized2_get_geometry_p(const GSERIALIZED *g)
{
	uint32_t extra_data_bytes = 0;
	if (gserialized2_has_extended(g))
		extra_data_bytes += sizeof(uint64_t);

	if (gserialized2_has_bbox(g))
		extra_data_bytes += gserialized2_box_size(g);

	return ((uint8_t *)g->data) + extra_data_bytes;
}

uint8_t lwflags_get_g2flags(lwflags_t lwflags)
{
	uint8_t gflags = 0;
	G2FLAGS_SET_Z(gflags, FLAGS_GET_Z(lwflags));
	G2FLAGS_SET_M(gflags, FLAGS_GET_M(lwflags));
	G2FLAGS_SET_BBOX(gflags, FLAGS_GET_BBOX(lwflags));
	G2FLAGS_SET_GEODETIC(gflags, FLAGS_GET_GEODETIC(lwflags));
	G2FLAGS_SET_EXTENDED(gflags, lwflags_uses_extended_flags(lwflags));
	G2FLAGS_SET_VERSION(gflags, 1);
	return gflags;
}

/* handle missaligned uint32_t data */
static inline uint32_t gserialized2_get_uint32_t(const uint8_t *loc)
{
	return *((uint32_t*)loc);
}

uint8_t g2flags(int has_z, int has_m, int is_geodetic)
{
	uint8_t gflags = 0;
	if (has_z)
		G2FLAGS_SET_Z(gflags, 1);
	if (has_m)
		G2FLAGS_SET_M(gflags, 1);
	if (is_geodetic)
		G2FLAGS_SET_GEODETIC(gflags, 1);
	return gflags;
}

int gserialized2_has_bbox(const GSERIALIZED *g)
{
	return G2FLAGS_GET_BBOX(g->gflags);
}

int gserialized2_has_extended(const GSERIALIZED *g)
{
	return G2FLAGS_GET_EXTENDED(g->gflags);
}

int gserialized2_has_z(const GSERIALIZED *g)
{
	return G2FLAGS_GET_Z(g->gflags);
}

int gserialized2_has_m(const GSERIALIZED *g)
{
	return G2FLAGS_GET_M(g->gflags);
}

int gserialized2_ndims(const GSERIALIZED *g)
{
	return G2FLAGS_NDIMS(g->gflags);
}

int gserialized2_is_geodetic(const GSERIALIZED *g)
{
	  return G2FLAGS_GET_GEODETIC(g->gflags);
}

uint32_t gserialized2_max_header_size(void)
{
	/* GSERIALIZED size + max bbox according gbox_serialized_size (XYZM*2) + extended flags + type */
	return offsetof(GSERIALIZED, data) + 8 * sizeof(float) + sizeof(uint64_t) + sizeof(uint32_t);
}


uint32_t gserialized2_get_type(const GSERIALIZED *g)
{
	uint8_t *ptr = gserialized2_get_geometry_p(g);
	size_t hsz = gserialized2_header_size(g);
	size_t gsize = gserialized2_buffer_size(g);
	if (gsize < hsz + sizeof(uint32_t))
	{
		lwerror("%s: GSERIALIZED too small for geometry type", __func__);
		return 0;
	}
	return *((uint32_t*)(ptr));
}

int32_t gserialized2_get_srid(const GSERIALIZED *g)
{
	uint32_t srid = 0;
	srid = srid | ((uint32_t)g->srid[0] << 16);
	srid = srid | ((uint32_t)g->srid[1] << 8);
	srid = srid | (uint32_t)g->srid[2];
	/* Only the first 21 bits are set. Sign-extend without signed shift UB. */
	if (srid & 0x00100000)
		srid |= 0xFFE00000;

	/* 0 is our internal unknown value. We'll map back and forth here for now */
	if (srid == 0)
		return SRID_UNKNOWN;
	else
		return (int32_t)srid;
}

void gserialized2_set_srid(GSERIALIZED *g, int32_t srid)
{
	LWDEBUGF(3, "%s called with srid = %d", __func__, srid);

	srid = clamp_srid(srid);

	/* 0 is our internal unknown value.
	 * We'll map back and forth here for now */
	if (srid == SRID_UNKNOWN)
		srid = 0;

	g->srid[0] = (srid & 0x001F0000) >> 16;
	g->srid[1] = (srid & 0x0000FF00) >> 8;
	g->srid[2] = (srid & 0x000000FF);
}

static int
gserialized2_range_available(const uint8_t *ptr, const uint8_t *end, size_t len)
{
	return ptr <= end && len <= (size_t)(end - ptr);
}

static int
gserialized2_payload_bounds(const GSERIALIZED *g, uint8_t **start, uint8_t **end)
{
	size_t hsz;
	size_t gsize;

	if (!g)
		return LW_FAILURE;

	hsz = gserialized2_header_size(g);
	gsize = gserialized2_buffer_size(g);
	if (gsize < hsz)
		return LW_FAILURE;

	if (start)
		*start = (uint8_t *)g + hsz;
	if (end)
		*end = (uint8_t *)g + gsize;
	return LW_SUCCESS;
}

static uint32_t
gserialized2_read_uint32_checked(uint8_t *ptr, uint8_t *end, const char *field)
{
	uint32_t value = 0;
	if (!gserialized2_range_available(ptr, end, sizeof(uint32_t)))
	{
		lwerror("%s: GSERIALIZED too small for %s", __func__, field);
		return 0;
	}
	memcpy(&value, ptr, sizeof(uint32_t));
	return value;
}

static int
gserialized2_pointarray_payload_size(uint32_t npoints, lwflags_t lwflags, size_t *nbytes)
{
	if (!lw_size_mul((size_t)npoints, sizeof(double) * FLAGS_NDIMS(lwflags), nbytes))
	{
		lwerror("%s: GSERIALIZED point count overflows payload size", __func__);
		return LW_FAILURE;
	}
	return LW_SUCCESS;
}

static int
gserialized2_validate_geometry_buffer_depth(uint8_t *data_ptr,
					    uint8_t *data_end,
					    lwflags_t lwflags,
					    size_t *size,
					    uint32_t depth)
{
	uint32_t type, count;
	size_t consumed = 0;

	if (!gserialized2_range_available(data_ptr, data_end, 2 * sizeof(uint32_t)))
	{
		lwerror("%s: GSERIALIZED geometry payload is too short", __func__);
		return LW_FAILURE;
	}

	type = gserialized2_read_uint32_checked(data_ptr, data_end, "geometry type");
	count = gserialized2_read_uint32_checked(data_ptr + sizeof(uint32_t), data_end, "geometry count");

	switch (type)
	{
	case POINTTYPE:
		if (count > 1)
		{
			lwerror("%s: invalid point count %u", __func__, count);
			return LW_FAILURE;
		}
		/* fall through */
	case LINETYPE:
	case CIRCSTRINGTYPE:
	case TRIANGLETYPE: {
		size_t point_bytes;
		if (gserialized2_pointarray_payload_size(count, lwflags, &point_bytes) == LW_FAILURE)
			return LW_FAILURE;
		consumed = 2 * sizeof(uint32_t) + point_bytes;
		break;
	}

	case POLYGONTYPE: {
		size_t ring_counts_size, ring_counts_padded_size, point_bytes_sum = 0;
		uint8_t *ring_counts = data_ptr + 2 * sizeof(uint32_t);
		uint32_t i;

		if (!lw_size_mul((size_t)count, sizeof(uint32_t), &ring_counts_size))
		{
			lwerror("%s: GSERIALIZED ring count overflows payload size", __func__);
			return LW_FAILURE;
		}
		ring_counts_padded_size = ring_counts_size + ((count % 2) ? sizeof(uint32_t) : 0);
		if (!gserialized2_range_available(ring_counts, data_end, ring_counts_padded_size))
		{
			lwerror("%s: GSERIALIZED polygon ring table exceeds payload size", __func__);
			return LW_FAILURE;
		}

		for (i = 0; i < count; i++)
		{
			size_t ring_point_bytes;
			uint32_t npoints = gserialized2_read_uint32_checked(
			    ring_counts + i * sizeof(uint32_t), data_end, "ring point count");
			if (npoints == 0)
			{
				lwerror("Polygon ring must contain at least one point");
				return LW_FAILURE;
			}
			if (gserialized2_pointarray_payload_size(npoints, lwflags, &ring_point_bytes) == LW_FAILURE)
				return LW_FAILURE;
			if (!lw_size_add(point_bytes_sum, ring_point_bytes, &point_bytes_sum))
			{
				lwerror("%s: GSERIALIZED polygon coordinate size overflows", __func__);
				return LW_FAILURE;
			}
		}
		consumed = 2 * sizeof(uint32_t) + ring_counts_padded_size;
		if (!lw_size_add(consumed, point_bytes_sum, &consumed))
		{
			lwerror("%s: GSERIALIZED polygon size overflows", __func__);
			return LW_FAILURE;
		}
		break;
	}

	case MULTIPOINTTYPE:
	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
	case COMPOUNDTYPE:
	case CURVEPOLYTYPE:
	case MULTICURVETYPE:
	case MULTISURFACETYPE:
	case POLYHEDRALSURFACETYPE:
	case TINTYPE:
	case COLLECTIONTYPE: {
		uint8_t *subgeom_ptr = data_ptr + 2 * sizeof(uint32_t);
		lwflags_t subflags = lwflags;
		if (lwgeom_check_gserialized_depth(depth) == LW_FAILURE)
			return LW_FAILURE;
		FLAGS_SET_BBOX(subflags, 0);
		for (uint32_t i = 0; i < count; i++)
		{
			size_t subsize = 0;
			uint32_t subtype =
			    gserialized2_read_uint32_checked(subgeom_ptr, data_end, "collection subtype");
			if (!lwcollection_allows_subtype(type, subtype))
			{
				lwerror("Invalid subtype (%s) for collection type (%s)",
					lwtype_name(subtype),
					lwtype_name(type));
				return LW_FAILURE;
			}
			if (gserialized2_validate_geometry_buffer_depth(
				subgeom_ptr, data_end, subflags, &subsize, depth + 1) == LW_FAILURE)
				return LW_FAILURE;
			if (subsize == 0)
			{
				lwerror("%s: GSERIALIZED collection member has zero size", __func__);
				return LW_FAILURE;
			}
			subgeom_ptr += subsize;
		}
		consumed = (size_t)(subgeom_ptr - data_ptr);
		break;
	}

	case NURBSCURVETYPE: {
		uint32_t degree, nweights, nknots;
		size_t weight_bytes, knot_bytes, point_bytes;
		const uint8_t *weights_ptr, *knots_ptr;
		consumed = 6 * sizeof(uint32_t);
		if (!gserialized2_range_available(data_ptr, data_end, consumed))
		{
			lwerror("%s: GSERIALIZED NURBS header exceeds payload size", __func__);
			return LW_FAILURE;
		}
		degree = gserialized2_read_uint32_checked(data_ptr + 2 * sizeof(uint32_t), data_end, "NURBS degree");
		nweights =
		    gserialized2_read_uint32_checked(data_ptr + 3 * sizeof(uint32_t), data_end, "NURBS weight count");
		nknots =
		    gserialized2_read_uint32_checked(data_ptr + 4 * sizeof(uint32_t), data_end, "NURBS knot count");
		if (!lw_size_mul((size_t)nweights, sizeof(double), &weight_bytes) ||
		    !lw_size_mul((size_t)nknots, sizeof(double), &knot_bytes))
		{
			lwerror("%s: GSERIALIZED NURBS vector size overflows", __func__);
			return LW_FAILURE;
		}
		if (gserialized2_pointarray_payload_size(count, lwflags, &point_bytes) == LW_FAILURE)
			return LW_FAILURE;
		if (!lw_size_add(consumed, weight_bytes, &consumed) || !lw_size_add(consumed, knot_bytes, &consumed) ||
		    !lw_size_add(consumed, point_bytes, &consumed))
		{
			lwerror("%s: GSERIALIZED NURBS size overflows", __func__);
			return LW_FAILURE;
		}
		if (!gserialized2_range_available(data_ptr, data_end, consumed))
		{
			lwerror("%s: GSERIALIZED NURBS payload exceeds declared size", __func__);
			return LW_FAILURE;
		}
		weights_ptr = data_ptr + 6 * sizeof(uint32_t);
		knots_ptr = weights_ptr + weight_bytes;
		if (gserialized2_validate_nurbs(
			count, degree, nweights, nknots, (const double *)weights_ptr, (const double *)knots_ptr) ==
		    LW_FAILURE)
			return LW_FAILURE;
		break;
	}

	default:
		lwerror("Unknown geometry type: %d - %s", type, lwtype_name(type));
		return LW_FAILURE;
	}

	if (!gserialized2_range_available(data_ptr, data_end, consumed))
	{
		lwerror("%s: GSERIALIZED geometry payload exceeds declared size", __func__);
		return LW_FAILURE;
	}

	if (size)
		*size = consumed;
	return LW_SUCCESS;
}

static int
gserialized2_validate_geometry_buffer(uint8_t *data_ptr, uint8_t *data_end, lwflags_t lwflags, size_t *size)
{ return gserialized2_validate_geometry_buffer_depth(data_ptr, data_end, lwflags, size, 0); }

static size_t gserialized2_is_empty_recurse(const uint8_t *p, int *isempty, uint32_t depth);
static size_t
gserialized2_is_empty_recurse(const uint8_t *p, int *isempty, uint32_t depth)
{
	uint32_t type = 0, num = 0;

	/* Short circuit if we found any non-empty component */
	if (!*isempty) return 0;

	memcpy(&type, p, 4);
	memcpy(&num, p+4, 4);

	if (lwtype_is_collection(type))
	{
		/* Recurse into collections */
		size_t lz = 8;
		if (lwgeom_check_gserialized_depth(depth) == LW_FAILURE)
		{
			*isempty = LW_TRUE;
			return 0;
		}
		for ( uint32_t i = 0; i < num; i++ )
		{
			size_t sub = gserialized2_is_empty_recurse(p + lz, isempty, depth + 1);
			if (!sub)
				return 0;
			lz += sub;
			if (!*isempty)
				return lz;
		}
		*isempty = LW_TRUE;
		return lz;
	}
	else
	{
		size_t lz = 8;
		/* Any non-collection with zero elements is empty */
		if ( num == 0 )
		{
			if ( type == NURBSCURVETYPE )
			{
				uint32_t nweights = 0, nknots = 0;
				memcpy(&nweights, p+12, 4);
				memcpy(&nknots, p+16, 4);
				lz = 24 + (sizeof(double) * ((size_t)nweights + nknots));
			}
			*isempty = LW_TRUE;
		}
		/*
		 * Special case to handle polygon with a non-zero
		 * set of empty rings
		 * https://trac.osgeo.org/postgis/ticket/6028
		 */
		else if ( num > 0 && type == POLYGONTYPE )
		{
			for ( uint32_t i = 0; i < num; i++ )
			{
				uint32_t lrnum;
				memcpy(&lrnum, p+lz, 4);
				lz += 4;
				if ( lrnum > 0 )
				{
					*isempty = LW_FALSE;
					return lz;
				}
			}
			*isempty = LW_TRUE;
		}
		/* Any other non-collection with more than zero elements is not empty */
		else
		{
			*isempty = LW_FALSE;
		}
		return lz;
	}
}

int gserialized2_is_empty(const GSERIALIZED *g)
{
	int isempty = LW_TRUE;
	uint8_t *p, *end;
	if (gserialized2_payload_bounds(g, &p, &end) == LW_FAILURE)
	{
		lwerror("%s: invalid GSERIALIZED header size", __func__);
		return LW_TRUE;
	}
	if (gserialized2_validate_geometry_buffer(p, end, gserialized2_get_lwflags(g), NULL) == LW_FAILURE)
		return LW_TRUE;
	gserialized2_is_empty_recurse(p, &isempty, 0);
	return isempty;
}


/* Prototype for lookup3.c */
/* key = the key to hash */
/* length = length of the key */
/* pc = IN: primary initval, OUT: primary hash */
/* pb = IN: secondary initval, OUT: secondary hash */
void hashlittle2(const void *key, size_t length, uint32_t *pc, uint32_t *pb);

int32_t
gserialized2_hash(const GSERIALIZED *g1)
{
	int32_t hval;
	int32_t pb = 0, pc = 0;
	/* Point to just the type/coordinate part of buffer */
	size_t hsz1 = gserialized2_header_size(g1);
	uint8_t *b1 = (uint8_t *)g1 + hsz1;
	/* Calculate size of type/coordinate buffer */
	size_t sz1 = LWSIZE_GET(g1->size);
	size_t bsz1 = sz1 - hsz1;
	/* Calculate size of srid/type/coordinate buffer */
	int32_t srid = gserialized2_get_srid(g1);
	size_t bsz2 = bsz1 + sizeof(int);
	uint8_t *b2 = lwalloc(bsz2);
	/* Copy srid into front of combined buffer */
	memcpy(b2, &srid, sizeof(int));
	/* Copy type/coordinates into rest of combined buffer */
	memcpy(b2+sizeof(int), b1, bsz1);
	/* Hash combined buffer */
	hashlittle2(b2, bsz2, (uint32_t *)&pb, (uint32_t *)&pc);
	lwfree(b2);
	hval = pb ^ pc;
	return hval;
}


const float * gserialized2_get_float_box_p(const GSERIALIZED *g, size_t *ndims)
{
	/* Cannot do anything if there's no box */
	if (!(g && gserialized_has_bbox(g)))
		return NULL;

	uint8_t *ptr = (uint8_t*)(g->data);
	size_t bndims = G2FLAGS_NDIMS_BOX(g->gflags);
	size_t box_offset = offsetof(GSERIALIZED, data);
	size_t box_size = gserialized2_box_size(g);

	if (ndims)
		*ndims = bndims;

	/* Advance past optional extended flags */
	if (gserialized2_has_extended(g))
	{
		ptr += 8;
		box_offset += 8;
	}

	if (gserialized2_buffer_size(g) < box_offset + box_size)
		return NULL;

	return (const float *)(ptr);
}

int gserialized2_read_gbox_p(const GSERIALIZED *g, GBOX *gbox)
{
	/* Null input! */
	if (!(g && gbox)) return LW_FAILURE;

	uint8_t gflags = g->gflags;

	/* Initialize the flags on the box */
	gbox->flags = gserialized2_get_lwflags(g);

	/* Has pre-calculated box */
	if (G2FLAGS_GET_BBOX(gflags))
	{
		int i = 0;
		const float *fbox = gserialized2_get_float_box_p(g, NULL);
		if (!fbox)
			return LW_FAILURE;
		gbox->xmin = fbox[i++];
		gbox->xmax = fbox[i++];
		gbox->ymin = fbox[i++];
		gbox->ymax = fbox[i++];

		/* Geodetic? Read next dimension (geocentric Z) and return */
		if (G2FLAGS_GET_GEODETIC(gflags))
		{
			gbox->zmin = fbox[i++];
			gbox->zmax = fbox[i++];
			return LW_SUCCESS;
		}
		/* Cartesian? Read extra dimensions (if there) and return */
		if (G2FLAGS_GET_Z(gflags))
		{
			gbox->zmin = fbox[i++];
			gbox->zmax = fbox[i++];
		}
		if (G2FLAGS_GET_M(gflags))
		{
			gbox->mmin = fbox[i++];
			gbox->mmax = fbox[i++];
		}
		return LW_SUCCESS;
	}
	return LW_FAILURE;
}

/*
* Populate a bounding box *without* allocating an LWGEOM. Useful
* for some performance purposes.
*/
int
gserialized2_peek_gbox_p(const GSERIALIZED *g, GBOX *gbox)
{
	uint32_t type;
	uint8_t *geometry_start = NULL;
	uint8_t *geometry_end = NULL;
	double *dptr = NULL;
	int32_t *iptr = NULL;

	if (gserialized2_payload_bounds(g, &geometry_start, &geometry_end) == LW_FAILURE)
		return LW_FAILURE;
	if (gserialized2_validate_geometry_buffer(geometry_start, geometry_end, gserialized2_get_lwflags(g), NULL) ==
	    LW_FAILURE)
		return LW_FAILURE;
	type = gserialized2_get_type(g);
	dptr = (double *)(geometry_start);
	iptr = (int32_t *)(geometry_start);

	/* Peeking doesn't help if you already have a box or are geodetic */
	if (G2FLAGS_GET_GEODETIC(g->gflags) || G2FLAGS_GET_BBOX(g->gflags))
	{
		return LW_FAILURE;
	}

	/* Boxes of points are easy peasy */
	if (type == POINTTYPE)
	{
		int i = 1; /* Start past <pointtype><padding> */

		/* Read the npoints flag */
		int isempty = (iptr[1] == 0);

		/* EMPTY point has no box */
		if (isempty) return LW_FAILURE;

		gbox->xmin = gbox->xmax = dptr[i++];
		gbox->ymin = gbox->ymax = dptr[i++];
		gbox->flags = gserialized2_get_lwflags(g);
		if (G2FLAGS_GET_Z(g->gflags))
		{
			gbox->zmin = gbox->zmax = dptr[i++];
		}
		if (G2FLAGS_GET_M(g->gflags))
		{
			gbox->mmin = gbox->mmax = dptr[i++];
		}
		gbox_float_round(gbox);
		return LW_SUCCESS;
	}
	/* We can calculate the box of a two-point cartesian line trivially */
	else if (type == LINETYPE)
	{
		int ndims = G2FLAGS_NDIMS(g->gflags);
		int i = 0; /* Start at <linetype><npoints> */
		int npoints = iptr[1]; /* Read the npoints */

		/* This only works with 2-point lines */
		if (npoints != 2)
			return LW_FAILURE;

		/* Advance to X */
		/* Past <linetype><npoints> */
		i++;
		gbox->xmin = FP_MIN(dptr[i], dptr[i+ndims]);
		gbox->xmax = FP_MAX(dptr[i], dptr[i+ndims]);

		/* Advance to Y */
		i++;
		gbox->ymin = FP_MIN(dptr[i], dptr[i+ndims]);
		gbox->ymax = FP_MAX(dptr[i], dptr[i+ndims]);

		gbox->flags = gserialized2_get_lwflags(g);
		if (G2FLAGS_GET_Z(g->gflags))
		{
			/* Advance to Z */
			i++;
			gbox->zmin = FP_MIN(dptr[i], dptr[i+ndims]);
			gbox->zmax = FP_MAX(dptr[i], dptr[i+ndims]);
		}
		if (G2FLAGS_GET_M(g->gflags))
		{
			/* Advance to M */
			i++;
			gbox->mmin = FP_MIN(dptr[i], dptr[i+ndims]);
			gbox->mmax = FP_MAX(dptr[i], dptr[i+ndims]);
		}
		gbox_float_round(gbox);
		return LW_SUCCESS;
	}
	/* We can also do single-entry multi-points */
	else if (type == MULTIPOINTTYPE)
	{
		int i = 0; /* Start at <multipointtype><ngeoms> */
		int ngeoms = iptr[1]; /* Read the ngeoms */
		int npoints;

		/* This only works with single-entry multipoints */
		if (ngeoms != 1)
			return LW_FAILURE;

		/* Npoints is at <multipointtype><ngeoms><pointtype><npoints> */
		npoints = iptr[3];

		/* The check below is necessary because we can have a MULTIPOINT
		 * that contains a single, empty POINT (ngeoms = 1, npoints = 0) */
		if (npoints != 1)
			return LW_FAILURE;

		/* Move forward two doubles (four ints) */
		/* Past <multipointtype><ngeoms> */
		/* Past <pointtype><npoints> */
		i += 2;

		/* Read the doubles from the one point */
		gbox->xmin = gbox->xmax = dptr[i++];
		gbox->ymin = gbox->ymax = dptr[i++];
		gbox->flags = gserialized2_get_lwflags(g);
		if (G2FLAGS_GET_Z(g->gflags))
		{
			gbox->zmin = gbox->zmax = dptr[i++];
		}
		if (G2FLAGS_GET_M(g->gflags))
		{
			gbox->mmin = gbox->mmax = dptr[i++];
		}
		gbox_float_round(gbox);
		return LW_SUCCESS;
	}
	/* And we can do single-entry multi-lines with two vertices (!!!) */
	else if (type == MULTILINETYPE)
	{
		int ndims = G2FLAGS_NDIMS(g->gflags);
		int i = 0; /* Start at <multilinetype><ngeoms> */
		int ngeoms = iptr[1]; /* Read the ngeoms */
		int npoints;

		/* This only works with 1-line multilines */
		if (ngeoms != 1)
			return LW_FAILURE;

		/* Npoints is at <multilinetype><ngeoms><linetype><npoints> */
		npoints = iptr[3];

		if (npoints != 2)
			return LW_FAILURE;

		/* Advance to X */
		/* Move forward two doubles (four ints) */
		/* Past <multilinetype><ngeoms> */
		/* Past <linetype><npoints> */
		i += 2;
		gbox->xmin = FP_MIN(dptr[i], dptr[i+ndims]);
		gbox->xmax = FP_MAX(dptr[i], dptr[i+ndims]);

		/* Advance to Y */
		i++;
		gbox->ymin = FP_MIN(dptr[i], dptr[i+ndims]);
		gbox->ymax = FP_MAX(dptr[i], dptr[i+ndims]);

		gbox->flags = gserialized2_get_lwflags(g);
		if (G2FLAGS_GET_Z(g->gflags))
		{
			/* Advance to Z */
			i++;
			gbox->zmin = FP_MIN(dptr[i], dptr[i+ndims]);
			gbox->zmax = FP_MAX(dptr[i], dptr[i+ndims]);
		}
		if (G2FLAGS_GET_M(g->gflags))
		{
			/* Advance to M */
			i++;
			gbox->mmin = FP_MIN(dptr[i], dptr[i+ndims]);
			gbox->mmax = FP_MAX(dptr[i], dptr[i+ndims]);
		}
		gbox_float_round(gbox);
		return LW_SUCCESS;
	}

	return LW_FAILURE;
}

static inline void
gserialized2_copy_point(double *dptr, lwflags_t flags, POINT4D *out_point)
{
	uint8_t dim = 0;
	out_point->x = dptr[dim++];
	out_point->y = dptr[dim++];

	if (G2FLAGS_GET_Z(flags))
	{
		out_point->z = dptr[dim++];
	}
	if (G2FLAGS_GET_M(flags))
	{
		out_point->m = dptr[dim];
	}
}

int
gserialized2_peek_first_point(const GSERIALIZED *g, POINT4D *out_point)
{
	uint8_t *geometry_start = NULL;
	uint8_t *geometry_end = NULL;

	if (gserialized2_payload_bounds(g, &geometry_start, &geometry_end) == LW_FAILURE)
		return LW_FAILURE;
	if (gserialized2_validate_geometry_buffer(geometry_start, geometry_end, gserialized2_get_lwflags(g), NULL) ==
	    LW_FAILURE)
		return LW_FAILURE;

	uint32_t isEmpty = (((uint32_t *)geometry_start)[1]) == 0;
	if (isEmpty)
	{
		return LW_FAILURE;
	}

	uint32_t type = (((uint32_t *)geometry_start)[0]);
	/* Setup double_array_start depending on the geometry type */
	double *double_array_start = NULL;
	switch (type)
	{
	case (POINTTYPE):
		/* For points we only need to jump over the type and npoints 32b ints */
		double_array_start = (double *)(geometry_start + 2 * sizeof(uint32_t));
		break;

	default:
		lwerror("%s is currently not implemented for type %d", __func__, type);
		return LW_FAILURE;
	}

	gserialized2_copy_point(double_array_start, g->gflags, out_point);
	return LW_SUCCESS;
}

/**
* Read the bounding box off a serialization and calculate one if
* it is not already there.
*/
int gserialized2_get_gbox_p(const GSERIALIZED *g, GBOX *box)
{
	/* Try to just read the serialized box. */
	if (gserialized2_read_gbox_p(g, box) == LW_SUCCESS)
	{
		return LW_SUCCESS;
	}
	/* No box? Try to peek into simpler geometries and */
	/* derive a box without creating an lwgeom */
	else if (gserialized2_peek_gbox_p(g, box) == LW_SUCCESS)
	{
		return LW_SUCCESS;
	}
	/* Damn! Nothing for it but to create an lwgeom... */
	/* See http://trac.osgeo.org/postgis/ticket/1023 */
	else
	{
		LWGEOM *lwgeom = lwgeom_from_gserialized(g);
		int ret = lwgeom_calculate_gbox(lwgeom, box);
		gbox_float_round(box);
		lwgeom_free(lwgeom);
		return ret;
	}
}

/**
* Read the bounding box off a serialization and fail if
* it is not already there.
*/
int gserialized2_fast_gbox_p(const GSERIALIZED *g, GBOX *box)
{
	/* Try to just read the serialized box. */
	if (gserialized2_read_gbox_p(g, box) == LW_SUCCESS)
	{
		return LW_SUCCESS;
	}
	/* No box? Try to peek into simpler geometries and */
	/* derive a box without creating an lwgeom */
	else if (gserialized2_peek_gbox_p(g, box) == LW_SUCCESS)
	{
		return LW_SUCCESS;
	}
	else
	{
		return LW_FAILURE;
	}
}




/***********************************************************************
* Calculate the GSERIALIZED size for an LWGEOM.
*/

/* Private functions */

static size_t gserialized2_from_any_size(const LWGEOM *geom); /* Local prototype */

static size_t gserialized2_from_lwpoint_size(const LWPOINT *point)
{
	size_t size = 4; /* Type number. */

	assert(point);

	size += 4; /* Number of points (one or zero (empty)). */
	size += sizeof(double) * point->point->npoints * FLAGS_NDIMS(point->flags);

	LWDEBUGF(3, "point size = %zu", size);

	return size;
}

static size_t gserialized2_from_lwline_size(const LWLINE *line)
{
	size_t size = 4; /* Type number. */

	assert(line);

	size += 4; /* Number of points (zero => empty). */
	size += sizeof(double) * line->points->npoints * FLAGS_NDIMS(line->flags);

	LWDEBUGF(3, "linestring size = %zu", size);

	return size;
}

static size_t gserialized2_from_lwtriangle_size(const LWTRIANGLE *triangle)
{
	size_t size = 4; /* Type number. */

	assert(triangle);

	size += 4; /* Number of points (zero => empty). */
	size += sizeof(double)* triangle->points->npoints * FLAGS_NDIMS(triangle->flags);

	LWDEBUGF(3, "triangle size = %zu", size);

	return size;
}

static size_t gserialized2_from_lwpoly_size(const LWPOLY *poly)
{
	size_t size = 4; /* Type number. */
	uint32_t i = 0;
	const size_t point_size = FLAGS_NDIMS(poly->flags) * sizeof(double);

	assert(poly);

	size += 4; /* Number of rings (zero => empty). */
	if (poly->nrings % 2)
		size += 4; /* Padding to double alignment. */

	for (i = 0; i < poly->nrings; i++)
	{
		size += 4; /* Number of points in ring. */
		size += poly->rings[i]->npoints * point_size;
	}

	LWDEBUGF(3, "polygon size = %zu", size);

	return size;
}

static size_t gserialized2_from_lwcircstring_size(const LWCIRCSTRING *curve)
{
	size_t size = 4; /* Type number. */

	assert(curve);

	size += 4; /* Number of points (zero => empty). */
	size += sizeof(double) * curve->points->npoints * FLAGS_NDIMS(curve->flags);

	LWDEBUGF(3, "circstring size = %zu", size);

	return size;
}

/**
 * Compute the number of bytes required to serialize an LWCOLLECTION into GSERIALIZED v2.
 *
 * The size includes the 4-byte type field, a 4-byte count of sub-geometries, and the
 * concatenated serialized sizes of each child geometry as returned by gserialized2_from_any_size().
 *
 * @param col Collection whose serialized size is being computed (must be non-NULL).
 * @return Total size in bytes required to store the collection payload (type + count + children).
 */
static size_t gserialized2_from_lwcollection_size(const LWCOLLECTION *col)
{
	size_t size = 4; /* Type number. */
	uint32_t i = 0;

	assert(col);

	size += 4; /* Number of sub-geometries (zero => empty). */

	for (i = 0; i < col->ngeoms; i++)
	{
		size_t subsize = gserialized2_from_any_size(col->geoms[i]);
		size += subsize;
		LWDEBUGF(3, "lwcollection subgeom(%d) size = %zu", i, subsize);
	}

	LWDEBUGF(3, "lwcollection size = %zu", size);

	return size;
}

/**
 * Compute the number of bytes required to serialize a NURBS curve (NURBSCURVETYPE)
 * into GSERIALIZED v2 format.
 *
 * The size includes:
 * - 4 bytes for the type field,
 * - 4 bytes each for degree, nweights, nknots, and the control-point count,
 * - optional weights array (nweights * sizeof(double)) if present,
 * - optional knots array (nknots * sizeof(double)) if present,
 * - control point coordinates (npoints * ndims * sizeof(double)), where ndims is
 *   derived from the curve's flags via FLAGS_NDIMS(curve->flags).
 *
 * @param curve NURBS curve to measure (must be non-NULL).
 * @return Number of bytes required to serialize the curve.
 */
static size_t gserialized2_from_lwnurbscurve_size(const LWNURBSCURVE *curve)
{
	size_t size = 4; /* Type number. */
	uint32_t npoints;

	assert(curve);
	npoints = curve->points ? curve->points->npoints : 0;

	/* Validate nweights and nknots consistency with their pointers */
	if (curve->nweights > 0 && curve->weights == NULL)
	{
		lwerror("NURBS curve has nweights > 0 but weights is NULL");
		return 0;
	}
	if (curve->nknots > 0 && curve->knots == NULL)
	{
		lwerror("NURBS curve has nknots > 0 but knots is NULL");
		return 0;
	}
	if (curve->weights != NULL && curve->nweights <= 0)
	{
		lwerror("NURBS curve has non-NULL weights but nweights <= 0");
		return 0;
	}
	if (curve->knots != NULL && curve->nknots <= 0)
	{
		lwerror("NURBS curve has non-NULL knots but nknots <= 0");
		return 0;
	}
	if (curve->nweights > 0 && curve->nweights != npoints)
	{
		lwerror("NURBS curve weights count (%d) does not match control points count (%d)",
		        curve->nweights, npoints);
		return 0;
	}
	if (curve->nknots > 0 && curve->nknots != npoints + curve->degree + 1)
	{
		lwerror("NURBS curve knots count (%d) does not match expected count (%d)",
		        curve->nknots, npoints + curve->degree + 1);
		return 0;
	}

	size += 4; /* degree */
	size += 4; /* nweights */
	size += 4; /* nknots */
	size += 4; /* Number of control points (zero => empty). */
	size += 4; /* padding to keep next doubles 8-byte aligned */

	if (curve->weights && curve->nweights > 0)
		size += sizeof(double) * curve->nweights;
	if (curve->knots && curve->nknots > 0)
		size += sizeof(double) * curve->nknots;
	if (curve->points)
		size += sizeof(double) * curve->points->npoints * FLAGS_NDIMS(curve->flags);

	LWDEBUGF(3, "nurbscurve size = %zu", size);
	return size;
}

/**
 * Compute the GSERIALIZED v2 payload size for a given LWGEOM.
 *
 * Dispatches to the appropriate per-geometry helper to determine how many bytes
 * the geometry's serialized data will occupy (the geometry payload written
 * after the GSERIALIZED header). Does not include the outer GSERIALIZED header
 * or any additional container overhead.
 *
 * @returns The number of bytes required to serialize the geometry payload, or
 *          0 if the geometry type is unknown or an error occurs.
 */
static size_t gserialized2_from_any_size(const LWGEOM *geom)
{
	LWDEBUGF(2, "Input type: %s", lwtype_name(geom->type));

	switch (geom->type)
	{
	case POINTTYPE:
		return gserialized2_from_lwpoint_size((LWPOINT *)geom);
	case LINETYPE:
		return gserialized2_from_lwline_size((LWLINE *)geom);
	case POLYGONTYPE:
		return gserialized2_from_lwpoly_size((LWPOLY *)geom);
	case TRIANGLETYPE:
		return gserialized2_from_lwtriangle_size((LWTRIANGLE *)geom);
	case CIRCSTRINGTYPE:
		return gserialized2_from_lwcircstring_size((LWCIRCSTRING *)geom);
	case CURVEPOLYTYPE:
	case COMPOUNDTYPE:
	case MULTIPOINTTYPE:
	case MULTILINETYPE:
	case MULTICURVETYPE:
	case MULTIPOLYGONTYPE:
	case MULTISURFACETYPE:
	case POLYHEDRALSURFACETYPE:
	case TINTYPE:
	case COLLECTIONTYPE:
		return gserialized2_from_lwcollection_size((LWCOLLECTION *)geom);
	case NURBSCURVETYPE:
		return gserialized2_from_lwnurbscurve_size((LWNURBSCURVE *)geom);
	default:
		lwerror("Unknown geometry type: %d - %s", geom->type, lwtype_name(geom->type));
		return 0;
	}
}

/* Public function */

size_t gserialized2_from_lwgeom_size(const LWGEOM *geom)
{
	size_t size = 8; /* Header overhead (varsize+flags+srid) */
	assert(geom);

	/* Reserve space for extended flags */
	if (lwflags_uses_extended_flags(geom->flags))
		size += 8;

	/* Reserve space for bounding box */
	if (geom->bbox)
		size += gbox_serialized_size(geom->flags);

	size += gserialized2_from_any_size(geom);
	LWDEBUGF(3, "%s size = %zu", __func__, size);

	return size;
}

/***********************************************************************
* Serialize an LWGEOM into GSERIALIZED.
*/

/* Private functions */

static size_t gserialized2_from_lwgeom_any(const LWGEOM *geom, uint8_t *buf);

static size_t gserialized2_from_lwpoint(const LWPOINT *point, uint8_t *buf)
{
	uint8_t *loc;
	int ptsize = ptarray_point_size(point->point);
	int type = POINTTYPE;

	assert(point);
	assert(buf);

	if (FLAGS_GET_ZM(point->flags) != FLAGS_GET_ZM(point->point->flags))
		lwerror("Dimensions mismatch in lwpoint");

	LWDEBUGF(2, "%s (%p, %p) called", __func__, point, buf);

	loc = buf;

	/* Write in the type. */
	memcpy(loc, &type, sizeof(uint32_t));
	loc += sizeof(uint32_t);
	/* Write in the number of points (0 => empty). */
	memcpy(loc, &(point->point->npoints), sizeof(uint32_t));
	loc += sizeof(uint32_t);

	/* Copy in the ordinates. */
	if (point->point->npoints > 0)
	{
		memcpy(loc, getPoint_internal(point->point, 0), ptsize);
		loc += ptsize;
	}

	return (size_t)(loc - buf);
}

static size_t gserialized2_from_lwline(const LWLINE *line, uint8_t *buf)
{
	uint8_t *loc;
	int ptsize;
	size_t size;
	int type = LINETYPE;

	assert(line);
	assert(buf);

	LWDEBUGF(2, "%s (%p, %p) called", __func__, line, buf);

	if (FLAGS_GET_Z(line->flags) != FLAGS_GET_Z(line->points->flags))
		lwerror("Dimensions mismatch in lwline");

	ptsize = ptarray_point_size(line->points);

	loc = buf;

	/* Write in the type. */
	memcpy(loc, &type, sizeof(uint32_t));
	loc += sizeof(uint32_t);

	/* Write in the npoints. */
	memcpy(loc, &(line->points->npoints), sizeof(uint32_t));
	loc += sizeof(uint32_t);

	LWDEBUGF(3, "%s added npoints (%d)", __func__, line->points->npoints);

	/* Copy in the ordinates. */
	if (line->points->npoints > 0)
	{
		size = (size_t)line->points->npoints * ptsize;
		memcpy(loc, getPoint_internal(line->points, 0), size);
		loc += size;
	}
	LWDEBUGF(3, "%s copied serialized_pointlist (%d bytes)", __func__, ptsize * line->points->npoints);

	return (size_t)(loc - buf);
}

static size_t gserialized2_from_lwpoly(const LWPOLY *poly, uint8_t *buf)
{
	uint32_t i;
	uint8_t *loc;
	int ptsize;
	int type = POLYGONTYPE;

	assert(poly);
	assert(buf);

	LWDEBUGF(2, "%s called", __func__);

	ptsize = sizeof(double) * FLAGS_NDIMS(poly->flags);
	loc = buf;

	/* Write in the type. */
	memcpy(loc, &type, sizeof(uint32_t));
	loc += sizeof(uint32_t);

	/* Write in the nrings. */
	memcpy(loc, &(poly->nrings), sizeof(uint32_t));
	loc += sizeof(uint32_t);

	/* Write in the npoints per ring. */
	for (i = 0; i < poly->nrings; i++)
	{
		memcpy(loc, &(poly->rings[i]->npoints), sizeof(uint32_t));
		loc += sizeof(uint32_t);
	}

	/* Add in padding if necessary to remain double aligned. */
	if (poly->nrings % 2)
	{
		memset(loc, 0, sizeof(uint32_t));
		loc += sizeof(uint32_t);
	}

	/* Copy in the ordinates. */
	for (i = 0; i < poly->nrings; i++)
	{
		POINTARRAY *pa = poly->rings[i];
		size_t pasize;

		if (FLAGS_GET_ZM(poly->flags) != FLAGS_GET_ZM(pa->flags))
			lwerror("Dimensions mismatch in lwpoly");

		pasize = (size_t)pa->npoints * ptsize;
		if ( pa->npoints > 0 )
			memcpy(loc, getPoint_internal(pa, 0), pasize);
		loc += pasize;
	}
	return (size_t)(loc - buf);
}

static size_t gserialized2_from_lwtriangle(const LWTRIANGLE *triangle, uint8_t *buf)
{
	uint8_t *loc;
	int ptsize;
	size_t size;
	int type = TRIANGLETYPE;

	assert(triangle);
	assert(buf);

	LWDEBUGF(2, "%s (%p, %p) called", __func__, triangle, buf);

	if (FLAGS_GET_ZM(triangle->flags) != FLAGS_GET_ZM(triangle->points->flags))
		lwerror("Dimensions mismatch in lwtriangle");

	ptsize = ptarray_point_size(triangle->points);

	loc = buf;

	/* Write in the type. */
	memcpy(loc, &type, sizeof(uint32_t));
	loc += sizeof(uint32_t);

	/* Write in the npoints. */
	memcpy(loc, &(triangle->points->npoints), sizeof(uint32_t));
	loc += sizeof(uint32_t);

	LWDEBUGF(3, "%s added npoints (%d)", __func__, triangle->points->npoints);

	/* Copy in the ordinates. */
	if (triangle->points->npoints > 0)
	{
		size = (size_t)triangle->points->npoints * ptsize;
		memcpy(loc, getPoint_internal(triangle->points, 0), size);
		loc += size;
	}
	LWDEBUGF(3, "%s copied serialized_pointlist (%d bytes)", __func__, ptsize * triangle->points->npoints);

	return (size_t)(loc - buf);
}

static size_t gserialized2_from_lwcircstring(const LWCIRCSTRING *curve, uint8_t *buf)
{
	uint8_t *loc;
	int ptsize;
	size_t size;
	int type = CIRCSTRINGTYPE;

	assert(curve);
	assert(buf);

	if (FLAGS_GET_ZM(curve->flags) != FLAGS_GET_ZM(curve->points->flags))
		lwerror("Dimensions mismatch in lwcircstring");


	ptsize = ptarray_point_size(curve->points);
	loc = buf;

	/* Write in the type. */
	memcpy(loc, &type, sizeof(uint32_t));
	loc += sizeof(uint32_t);

	/* Write in the npoints. */
	memcpy(loc, &curve->points->npoints, sizeof(uint32_t));
	loc += sizeof(uint32_t);

	/* Copy in the ordinates. */
	if (curve->points->npoints > 0)
	{
		size = (size_t)curve->points->npoints * ptsize;
		memcpy(loc, getPoint_internal(curve->points, 0), size);
		loc += size;
	}

	return (size_t)(loc - buf);
}

/**
 * Serialize an LWCOLLECTION into GSERIALIZED v2 format.
 *
 * Writes the collection header (type and number of sub-geometries) followed
 * by the serialized form of each contained geometry into the provided buffer.
 * The caller must ensure buf has at least the size returned by
 * gserialized2_from_lwcollection_size(coll).
 *
 * @param coll Collection to serialize.
 * @param buf  Destination buffer to write serialized bytes into.
 * @return Number of bytes written into buf.
 *
 * Note: If a sub-geometry's dimensionality (Z/M) differs from the collection's
 * flags, this function signals an error via lwerror but continues serialization.
 */
static size_t gserialized2_from_lwcollection(const LWCOLLECTION *coll, uint8_t *buf)
{
	size_t subsize = 0;
	uint8_t *loc;
	uint32_t i;
	int type;

	assert(coll);
	assert(buf);

	type = coll->type;
	loc = buf;

	/* Write in the type. */
	memcpy(loc, &type, sizeof(uint32_t));
	loc += sizeof(uint32_t);

	/* Write in the number of subgeoms. */
	memcpy(loc, &coll->ngeoms, sizeof(uint32_t));
	loc += sizeof(uint32_t);

	/* Serialize subgeoms. */
	for (i = 0; i < coll->ngeoms; i++)
	{
		if (FLAGS_GET_ZM(coll->flags) != FLAGS_GET_ZM(coll->geoms[i]->flags))
			lwerror("Dimensions mismatch in lwcollection");
		subsize = gserialized2_from_lwgeom_any(coll->geoms[i], loc);
		loc += subsize;
	}

	return (size_t)(loc - buf);
}

/**
 * Serialize a NURBS curve into a GSERIALIZED v2 geometry payload.
 *
 * Writes a NURBSCURVETYPE payload starting at buf and returns the number of
 * bytes written. The serialized layout places the number of control points
 * at bytes 4–7 (the "critical count") so that emptiness detection routines
 * (e.g. gserialized2_is_empty_recurse) can determine emptiness by reading
 * that position. The function writes, in order: type, npoints, degree,
 * nweights, nknots, optional weights (double[]), optional knots (double[]),
 * and the control point coordinates (native point-array layout).
 *
 * @param curve NURBS curve to serialize; must be non-NULL and its point array
 *              flags must be dimensionally consistent with curve->flags.
 * @param buf   Destination buffer; must be non-NULL and large enough to hold
 *              the serialized payload as computed by the corresponding
 *              size function.
 * @return The number of bytes written into buf.
 */
static size_t gserialized2_from_lwnurbscurve(const LWNURBSCURVE *curve, uint8_t *buf)
{
    uint8_t *loc;
    int ptsize;
    size_t size;
    int type = NURBSCURVETYPE;

    assert(curve);
    assert(buf);

    /* Validate dimensional consistency between curve flags and point array flags */
    if (curve->points && FLAGS_GET_ZM(curve->flags) != FLAGS_GET_ZM(curve->points->flags))
        lwerror("Dimensions mismatch in lwnurbscurve");

    /* Validate NURBS invariants before writing */
    uint32_t npoints = curve->points ? curve->points->npoints : 0;

    if (curve->nweights > 0)
    {
        if (curve->weights == NULL)
        {
            lwerror("NURBS curve has nweights > 0 but weights is NULL");
            return 0;
        }
        if (curve->nweights != npoints)
        {
            lwerror("NURBS curve weights count (%d) does not match control points count (%d)", curve->nweights, npoints);
            return 0;
        }
    }

    if (curve->nknots > 0)
    {
        if (curve->knots == NULL)
        {
            lwerror("NURBS curve has nknots > 0 but knots is NULL");
            return 0;
        }
        if (curve->nknots != (npoints + curve->degree + 1))
        {
            lwerror("NURBS curve knots count (%d) does not match expected count (%d = npoints + degree + 1)", curve->nknots, npoints + curve->degree + 1);
            return 0;
        }
    }

    if (npoints > 0)
    {
        if (curve->points == NULL)
        {
            lwerror("NURBS curve has npoints > 0 but points is NULL");
            return 0;
        }
        ptsize = ptarray_point_size(curve->points);
        if (ptsize <= 0)
        {
            lwerror("NURBS curve has invalid point size");
            return 0;
        }
        if (FLAGS_GET_ZM(curve->flags) != FLAGS_GET_ZM(curve->points->flags))
        {
            lwerror("NURBS curve flags mismatch between curve and points");
            return 0;
        }
    }
    else
    {
        ptsize = 0;
    }

    loc = buf;

    /*
     * BYTES 0-3: Write geometry type identifier
     * This tells PostGIS what kind of geometry we're dealing with
     */
    memcpy(loc, &type, sizeof(uint32_t));
    loc += sizeof(uint32_t);

    /*
     * BYTES 4-7: Write number of control points - THE CRITICAL COUNT
     *
     * This is the most important placement in the entire serialization!
     * The gserialized2_is_empty_recurse function reads exactly this position
     * to determine if the geometry is empty. For NURBS curves, the curve
     * is empty if and only if it has zero control points.
     *
     * This follows the same pattern as other PostGIS geometries:
     * - LINESTRING: number of points at position 4-7
     * - POLYGON: number of rings at position 4-7
     * - POINT: coordinate presence indicator at position 4-7
     */
    memcpy(loc, &npoints, sizeof(uint32_t));
    loc += sizeof(uint32_t);

    /*
     * BYTES 8-11: Write curve degree
     *
     * The degree defines the polynomial order of the NURBS curve.
     * While mathematically important, it's not used for emptiness detection,
     * so it can be placed after the critical count.
     */
    memcpy(loc, &(curve->degree), sizeof(uint32_t));
    loc += sizeof(uint32_t);

    /*
     * BYTES 12-15: Write number of weights
     *
     * Weights are used for rational NURBS curves. If nweights == 0,
     * the curve is non-rational (all weights implicitly equal to 1.0).
     * This count tells the deserializer how many weight values to expect.
     */
    memcpy(loc, &(curve->nweights), sizeof(uint32_t));
    loc += sizeof(uint32_t);

    /*
     * BYTES 16-19: Write number of knots
     *
     * Knots define the parameter space of the NURBS curve. If nknots == 0,
     * a uniform knot vector is assumed. This count tells the deserializer
     * how many knot values to expect.
     */
    memcpy(loc, &(curve->nknots), sizeof(uint32_t));
    loc += sizeof(uint32_t);

    /* Pad 4 bytes so subsequent double arrays are 8-byte aligned */
    {
        uint32_t pad = 0;
        memcpy(loc, &pad, sizeof(uint32_t));
        loc += sizeof(uint32_t);
    }

    /*
     * VARIABLE SECTION 1: Write weight values (if any)
     *
     * Each weight is a double-precision floating point number.
     * Weights must correspond 1:1 with control points for rational curves.
     */
    if (curve->weights && curve->nweights > 0) {
        memcpy(loc, curve->weights, sizeof(double) * curve->nweights);
        loc += sizeof(double) * curve->nweights;
    }

    /*
     * VARIABLE SECTION 2: Write knot values (if any)
     *
     * Each knot is a double-precision floating point number.
     * The knot vector must satisfy: nknots = npoints + degree + 1
     * for a proper NURBS curve definition.
     */
    if (curve->knots && curve->nknots > 0) {
        memcpy(loc, curve->knots, sizeof(double) * curve->nknots);
        loc += sizeof(double) * curve->nknots;
    }

    /*
     * VARIABLE SECTION 3: Write control point coordinates
     *
     * This uses PostGIS's standard point array serialization.
     * The coordinates are written in the native format (XY, XYZ, XYM, or XYZM)
     * as determined by the curve's dimensional flags.
     *
     * If npoints is 0 (empty curve), no coordinate data is written.
     */
    if (curve->points && curve->points->npoints > 0) {
        size = (size_t)curve->points->npoints * ptsize;
        memcpy(loc, getPoint_internal(curve->points, 0), size);
        loc += size;
    }

    /* Return total bytes written to buffer */
    return (size_t)(loc - buf);
}

/**
 * Serialize an LWGEOM into GSERIALIZED2 geometry payload bytes.
 *
 * Dispatches to the appropriate per-geometry serialization routine based on
 * geom->type and writes the geometry payload into the caller-provided buffer.
 * The function asserts that both `geom` and `buf` are non-NULL.
 *
 * @param geom Geometry to serialize (must be a valid LWGEOM pointer).
 * @param buf Destination buffer to receive the serialized geometry payload.
 *            Caller must ensure the buffer is large enough for the serialized data.
 * @return Number of bytes written into `buf`, or 0 if the geometry type is unknown
 *         or serialization failed.
 */
static size_t gserialized2_from_lwgeom_any(const LWGEOM *geom, uint8_t *buf)
{
	assert(geom);
	assert(buf);

	LWDEBUGF(2, "Input type (%d) %s, hasz: %d hasm: %d",
		geom->type, lwtype_name(geom->type),
		FLAGS_GET_Z(geom->flags), FLAGS_GET_M(geom->flags));
	LWDEBUGF(2, "LWGEOM(%p) uint8_t(%p)", geom, buf);

	switch (geom->type)
	{
	case POINTTYPE:
		return gserialized2_from_lwpoint((LWPOINT *)geom, buf);
	case LINETYPE:
		return gserialized2_from_lwline((LWLINE *)geom, buf);
	case POLYGONTYPE:
		return gserialized2_from_lwpoly((LWPOLY *)geom, buf);
	case TRIANGLETYPE:
		return gserialized2_from_lwtriangle((LWTRIANGLE *)geom, buf);
	case CIRCSTRINGTYPE:
		return gserialized2_from_lwcircstring((LWCIRCSTRING *)geom, buf);
	case CURVEPOLYTYPE:
	case COMPOUNDTYPE:
	case MULTIPOINTTYPE:
	case MULTILINETYPE:
	case MULTICURVETYPE:
	case MULTIPOLYGONTYPE:
	case MULTISURFACETYPE:
	case POLYHEDRALSURFACETYPE:
	case TINTYPE:
	case COLLECTIONTYPE:
		return gserialized2_from_lwcollection((LWCOLLECTION *)geom, buf);
	case NURBSCURVETYPE:
		return gserialized2_from_lwnurbscurve((LWNURBSCURVE *)geom, buf);
	default:
		lwerror("Unknown geometry type: %d - %s", geom->type, lwtype_name(geom->type));
		return 0;
	}
	return 0;
}

static size_t gserialized2_from_extended_flags(lwflags_t lwflags, uint8_t *buf)
{
	if (lwflags_uses_extended_flags(lwflags))
	{
		uint64_t xflags = 0;
		if (FLAGS_GET_SOLID(lwflags))
			xflags |= G2FLAG_X_SOLID;

		// G2FLAG_X_CHECKED_VALID
		// G2FLAG_X_IS_VALID
		// G2FLAG_X_HAS_HASH

		memcpy(buf, &xflags, sizeof(uint64_t));
		return sizeof(uint64_t);
	}
	return 0;
}

static size_t gserialized2_from_gbox(const GBOX *gbox, uint8_t *buf)
{
	uint8_t *loc = buf;
	float *f;
	uint8_t i = 0;
	size_t return_size;

	assert(buf);

	f = (float *)buf;
	f[i++] = next_float_down(gbox->xmin);
	f[i++] = next_float_up(gbox->xmax);
	f[i++] = next_float_down(gbox->ymin);
	f[i++] = next_float_up(gbox->ymax);
	loc += 4 * sizeof(float);

	if (FLAGS_GET_GEODETIC(gbox->flags))
	{
		f[i++] = next_float_down(gbox->zmin);
		f[i++] = next_float_up(gbox->zmax);
		loc += 2 * sizeof(float);

		return_size = (size_t)(loc - buf);
		LWDEBUGF(4, "returning size %zu", return_size);
		return return_size;
	}

	if (FLAGS_GET_Z(gbox->flags))
	{
		f[i++] = next_float_down(gbox->zmin);
		f[i++] = next_float_up(gbox->zmax);
		loc += 2 * sizeof(float);
	}

	if (FLAGS_GET_M(gbox->flags))
	{
		f[i++] = next_float_down(gbox->mmin);
		f[i++] = next_float_up(gbox->mmax);
		loc += 2 * sizeof(float);
	}
	return_size = (size_t)(loc - buf);
	LWDEBUGF(4, "returning size %zu", return_size);
	return return_size;
}

/* Public function */

GSERIALIZED* gserialized2_from_lwgeom(LWGEOM *geom, size_t *size)
{
	size_t expected_size = 0;
	size_t return_size = 0;
	uint8_t *ptr = NULL;
	GSERIALIZED *g = NULL;
	assert(geom);

	/*
	 * Serialization, and everything that later reads the result back, walks
	 * one stack frame per nesting level. Collections can also be built
	 * without going through lwcollection_add_lwgeom(), so catch over-deep
	 * nesting here rather than let a reader overflow its stack.
	 */
	if (lwgeom_check_serialize_depth(geom) == LW_FAILURE)
		return NULL;

	/*
	** See if we need a bounding box, add one if we don't have one.
	*/
	if ((!geom->bbox) && lwgeom_needs_bbox(geom) && (!lwgeom_is_empty(geom)))
	{
		lwgeom_add_bbox(geom);
	}

	/*
	** Harmonize the flags to the state of the lwgeom
	*/
	FLAGS_SET_BBOX(geom->flags, (geom->bbox ? 1 : 0));

	/* Set up the uint8_t buffer into which we are going to write the serialized geometry. */
	expected_size = gserialized2_from_lwgeom_size(geom);
	if (expected_size > LW_MAX_ALLOC_SIZE)
	{
		lwerror("geometry exceeds the maximum varlena size");
		return NULL;
	}
	ptr = lwalloc(expected_size);
	g = (GSERIALIZED*)(ptr);

	/* Set the SRID! */
	gserialized2_set_srid(g, geom->srid);
	/*
	** We are aping PgSQL code here, PostGIS code should use
	** VARSIZE to set this for real.
	*/
	LWSIZE_SET(g->size, expected_size);
	g->gflags = lwflags_get_g2flags(geom->flags);

	/* Move write head past size, srid and flags. */
	ptr += 8;

	/* Write in the extended flags if necessary */
	ptr += gserialized2_from_extended_flags(geom->flags, ptr);

	/* Write in the serialized form of the gbox, if necessary. */
	if (geom->bbox)
		ptr += gserialized2_from_gbox(geom->bbox, ptr);

	/* Write in the serialized form of the geometry. */
	ptr += gserialized2_from_lwgeom_any(geom, ptr);

	/* Calculate size as returned by data processing functions. */
	return_size = ptr - (uint8_t*)g;

	assert(expected_size == return_size);
	if (size) /* Return the output size to the caller if necessary. */
		*size = return_size;

	return g;
}

/***********************************************************************
* De-serialize GSERIALIZED into an LWGEOM.
*/

static LWGEOM *
lwgeom_from_gserialized2_buffer(uint8_t *data_ptr, lwflags_t lwflags, size_t *size, int32_t srid, uint32_t depth);

static LWPOINT *
lwpoint_from_gserialized2_buffer(uint8_t *data_ptr, lwflags_t lwflags, size_t *size, int32_t srid)
{
	uint8_t *start_ptr = data_ptr;
	LWPOINT *point;
	uint32_t npoints = 0;

	assert(data_ptr);

	point = (LWPOINT*)lwalloc(sizeof(LWPOINT));
	point->srid = srid;
	point->bbox = NULL;
	point->type = POINTTYPE;
	point->flags = lwflags;

	data_ptr += 4; /* Skip past the type. */
	npoints = gserialized2_get_uint32_t(data_ptr); /* Zero => empty geometry */
	data_ptr += 4; /* Skip past the npoints. */

	if (npoints > 0)
		point->point = ptarray_construct_reference_data(FLAGS_GET_Z(lwflags), FLAGS_GET_M(lwflags), 1, data_ptr);
	else
		point->point = ptarray_construct(FLAGS_GET_Z(lwflags), FLAGS_GET_M(lwflags), 0); /* Empty point */

	data_ptr += sizeof(double) * npoints * FLAGS_NDIMS(lwflags);

	if (size)
		*size = data_ptr - start_ptr;

	return point;
}

static LWLINE *
lwline_from_gserialized2_buffer(uint8_t *data_ptr, lwflags_t lwflags, size_t *size, int32_t srid)
{
	uint8_t *start_ptr = data_ptr;
	LWLINE *line;
	uint32_t npoints = 0;

	assert(data_ptr);

	line = (LWLINE*)lwalloc(sizeof(LWLINE));
	line->srid = srid;
	line->bbox = NULL;
	line->type = LINETYPE;
	line->flags = lwflags;

	data_ptr += 4; /* Skip past the type. */
	npoints = gserialized2_get_uint32_t(data_ptr); /* Zero => empty geometry */
	data_ptr += 4; /* Skip past the npoints. */

	if (npoints > 0)
		line->points = ptarray_construct_reference_data(FLAGS_GET_Z(lwflags), FLAGS_GET_M(lwflags), npoints, data_ptr);

	else
		line->points = ptarray_construct(FLAGS_GET_Z(lwflags), FLAGS_GET_M(lwflags), 0); /* Empty linestring */

	data_ptr += sizeof(double) * FLAGS_NDIMS(lwflags) * npoints;

	if (size)
		*size = data_ptr - start_ptr;

	return line;
}

static LWPOLY *
lwpoly_from_gserialized2_buffer(uint8_t *data_ptr, lwflags_t lwflags, size_t *size, int32_t srid)
{
	uint8_t *start_ptr = data_ptr;
	LWPOLY *poly;
	uint8_t *ordinate_ptr;
	uint32_t nrings = 0;
	uint32_t i = 0;

	assert(data_ptr);

	poly = (LWPOLY*)lwalloc(sizeof(LWPOLY));
	poly->srid = srid;
	poly->bbox = NULL;
	poly->type = POLYGONTYPE;
	poly->flags = lwflags;

	data_ptr += 4; /* Skip past the polygontype. */
	nrings = gserialized2_get_uint32_t(data_ptr); /* Zero => empty geometry */
	poly->nrings = nrings;
	LWDEBUGF(4, "nrings = %d", nrings);
	data_ptr += 4; /* Skip past the nrings. */

	ordinate_ptr = data_ptr; /* Start the ordinate pointer. */
	if (nrings > 0)
	{
		poly->rings = (POINTARRAY**)lwalloc( sizeof(POINTARRAY*) * nrings );
		poly->maxrings = nrings;
		ordinate_ptr += nrings * 4; /* Move past all the npoints values. */
		if (nrings % 2) /* If there is padding, move past that too. */
			ordinate_ptr += 4;
	}
	else /* Empty polygon */
	{
		poly->rings = NULL;
		poly->maxrings = 0;
	}

	for (i = 0; i < nrings; i++)
	{
		uint32_t npoints = 0;

		/* Read in the number of points. gserialized2_validate_geometry_buffer() has
		 * already bounds-checked every ring's declared point count against the
		 * remaining buffer and rejected overflowing byte sizes; a ring with fewer
		 * than four points is geometrically invalid but not a memory-safety
		 * problem, and PostGIS intentionally stores and reports such rings (see
		 * Trac #408, #4470). */
		npoints = gserialized2_get_uint32_t(data_ptr);
		data_ptr += 4;

		/* Make a point array for the ring, and move the ordinate pointer past the ring ordinates. */
		poly->rings[i] = ptarray_construct_reference_data(FLAGS_GET_Z(lwflags), FLAGS_GET_M(lwflags), npoints, ordinate_ptr);

		ordinate_ptr += sizeof(double) * FLAGS_NDIMS(lwflags) * npoints;
	}

	if (size)
		*size = ordinate_ptr - start_ptr;

	return poly;
}

static LWTRIANGLE *
lwtriangle_from_gserialized2_buffer(uint8_t *data_ptr, lwflags_t lwflags, size_t *size, int32_t srid)
{
	uint8_t *start_ptr = data_ptr;
	LWTRIANGLE *triangle;
	uint32_t npoints = 0;

	assert(data_ptr);

	triangle = (LWTRIANGLE*)lwalloc(sizeof(LWTRIANGLE));
	triangle->srid = srid; /* Default */
	triangle->bbox = NULL;
	triangle->type = TRIANGLETYPE;
	triangle->flags = lwflags;

	data_ptr += 4; /* Skip past the type. */
	npoints = gserialized2_get_uint32_t(data_ptr); /* Zero => empty geometry */
	data_ptr += 4; /* Skip past the npoints. */

	if (npoints > 0)
		triangle->points = ptarray_construct_reference_data(FLAGS_GET_Z(lwflags), FLAGS_GET_M(lwflags), npoints, data_ptr);
	else
		triangle->points = ptarray_construct(FLAGS_GET_Z(lwflags), FLAGS_GET_M(lwflags), 0); /* Empty triangle */

	data_ptr += sizeof(double) * FLAGS_NDIMS(lwflags) * npoints;

	if (size)
		*size = data_ptr - start_ptr;

	return triangle;
}

static LWCIRCSTRING *
lwcircstring_from_gserialized2_buffer(uint8_t *data_ptr, lwflags_t lwflags, size_t *size, int32_t srid)
{
	uint8_t *start_ptr = data_ptr;
	LWCIRCSTRING *circstring;
	uint32_t npoints = 0;

	assert(data_ptr);

	circstring = (LWCIRCSTRING*)lwalloc(sizeof(LWCIRCSTRING));
	circstring->srid = srid;
	circstring->bbox = NULL;
	circstring->type = CIRCSTRINGTYPE;
	circstring->flags = lwflags;

	data_ptr += 4; /* Skip past the circstringtype. */
	npoints = gserialized2_get_uint32_t(data_ptr); /* Zero => empty geometry */
	data_ptr += 4; /* Skip past the npoints. */

	if (npoints > 0)
		circstring->points = ptarray_construct_reference_data(FLAGS_GET_Z(lwflags), FLAGS_GET_M(lwflags), npoints, data_ptr);
	else
		circstring->points = ptarray_construct(FLAGS_GET_Z(lwflags), FLAGS_GET_M(lwflags), 0); /* Empty circularstring */

	data_ptr += sizeof(double) * FLAGS_NDIMS(lwflags) * npoints;

	if (size)
		*size = data_ptr - start_ptr;

	return circstring;
}

/**
 * Deserialize a GSERIALIZED v2 collection payload into an LWCOLLECTION.
 *
 * Reads a collection type and its contained sub-geometries from the buffer at
 * data_ptr, constructing and returning an allocated LWCOLLECTION whose
 * sub-geometries are deserialized in-place from the buffer. Sub-geometries are
 * deserialized without bounding boxes. The function validates that each
 * contained geometry's subtype is allowed for the collection type; on invalid
 * subtype an error is logged and NULL is returned.
 *
 * @param data_ptr Pointer to the start of the serialized collection payload
 *                 (points to the 32-bit type field).
 * @param lwflags  Flags to apply to the resulting LWGEOM/LWCOLLECTION (Z/M/GEODETIC/etc.).
 * @param size     Optional out parameter; set to the number of bytes consumed
 *                 from data_ptr during deserialization when non-NULL.
 * @param srid     SRID to assign to the created LWCOLLECTION and its sub-geometries.
 * @return Pointer to a newly allocated LWCOLLECTION on success (caller owns the memory),
 *         or NULL on error (e.g., invalid subtype).
 */
static LWCOLLECTION *
lwcollection_from_gserialized2_buffer(uint8_t *data_ptr, lwflags_t lwflags, size_t *size, int32_t srid, uint32_t depth)
{
	uint32_t type;
	uint8_t *start_ptr = data_ptr;
	LWCOLLECTION *collection;
	uint32_t ngeoms = 0;

	assert(data_ptr);

	if (lwgeom_check_gserialized_depth(depth) == LW_FAILURE)
		return NULL;

	type = gserialized2_get_uint32_t(data_ptr);
	data_ptr += 4; /* Skip past the type. */

	collection = (LWCOLLECTION*)lwalloc(sizeof(LWCOLLECTION));
	collection->srid = srid;
	collection->bbox = NULL;
	collection->type = type;
	collection->flags = lwflags;

	ngeoms = gserialized2_get_uint32_t(data_ptr);
	collection->ngeoms = ngeoms; /* Zero => empty geometry */
	data_ptr += 4; /* Skip past the ngeoms. */

	if (ngeoms > 0)
	{
		collection->geoms = lwalloc(sizeof(LWGEOM*) * ngeoms);
		collection->maxgeoms = ngeoms;
	}
	else
	{
		collection->geoms = NULL;
		collection->maxgeoms = 0;
	}

	/* Sub-geometries are never de-serialized with boxes (#1254) */
	FLAGS_SET_BBOX(lwflags, 0);

	for (uint32_t i = 0; i < ngeoms; i++)
	{
		uint32_t subtype = gserialized2_get_uint32_t(data_ptr);
		size_t subsize = 0;
		LWGEOM *subgeom = NULL;

		if (!lwcollection_allows_subtype(type, subtype))
			lwerror("Invalid subtype (%s) for collection type (%s)", lwtype_name(subtype), lwtype_name(type));
		else
			subgeom = lwgeom_from_gserialized2_buffer(data_ptr, lwflags, &subsize, srid, depth + 1);
		if (!subgeom)
		{
			collection->ngeoms = i;
			lwcollection_free(collection);
			return NULL;
		}
		collection->geoms[i] = subgeom;
		data_ptr += subsize;
	}

	if (size)
		*size = data_ptr - start_ptr;

	return collection;
}

/**
 * Deserialize a NURBS curve from a GSERIALIZED v2 buffer.
 *
 * Reads a NURBS payload written by gserialized2_from_lwnurbscurve. Expects the
 * byte layout:
 *   [Type:4][NPoints:4][Degree:4][NWeights:4][NKnots:4][Weights:var][Knots:var][Points:var]
 *
 * The function allocates and returns a newly allocated LWNURBSCURVE. It may
 * allocate additional arrays for weights and knots and constructs a POINTARRAY
 * for control points (by reference to the serialized coordinate data when
 * non-empty). The returned curve has SRID = SRID_UNKNOWN and bbox = NULL;
 * SRID and bbox are handled at higher levels.
 *
 * Note: gserialized2_is_empty_recurse depends on the NPoints field being at
 * bytes 4-7; this function reads that field first and treats npoints == 0 as
 * an empty curve.
 *
 * @param data_ptr Pointer to the start of the serialized geometry payload (type at bytes 0-3).
 * @param lwflags  Dimensional flags (Z/M/GEODETIC) describing point coordinate layout.
 * @param size     If non-NULL, set to the number of bytes consumed from data_ptr.
 * @return Pointer to a newly allocated LWNURBSCURVE on success; caller owns the memory.
 */
static LWNURBSCURVE *
lwnurbscurve_from_gserialized2_buffer(uint8_t *data_ptr, lwflags_t lwflags, size_t *size, int32_t srid)
{
    uint8_t *start_ptr = data_ptr;
    LWNURBSCURVE *curve;
    uint32_t npoints, degree, nweights, nknots;
    double *weights = NULL;
    double *knots = NULL;

    assert(data_ptr);

    /* Allocate and initialize the NURBS curve structure */
    curve = (LWNURBSCURVE*)lwalloc(sizeof(LWNURBSCURVE));
    curve->srid = srid;  /* Use the SRID passed from caller */
    curve->bbox = NULL;          /* Bounding box computed separately if needed */
    curve->type = NURBSCURVETYPE;
    curve->flags = lwflags;      /* Dimensional flags passed from caller */

    /*
     * Skip past the geometry type (bytes 0-3)
     * We already know this is a NURBS curve from the calling context
     */
    data_ptr += 4;

    /*
     * BYTES 4-7: Read number of control points - THE CRITICAL COUNT
     *
     * This is the same value that gserialized2_is_empty_recurse examines
     * for emptiness detection. If npoints == 0, the curve is empty.
     * This must be read first among the NURBS-specific parameters.
     */
    npoints = gserialized2_get_uint32_t(data_ptr);
    data_ptr += 4;

    /*
     * BYTES 8-11: Read curve degree
     *
     * The degree must be >= 1 and typically <= 10 for practical curves.
     * This parameter controls the polynomial order of the curve segments.
     */
    degree = gserialized2_get_uint32_t(data_ptr);
    curve->degree = degree;
    data_ptr += 4;

    /*
     * BYTES 12-15: Read number of weights
     *
     * If nweights == 0, this is a non-rational NURBS (polynomial curve).
     * If nweights > 0, it should equal npoints for a valid rational curve.
     */
    nweights = gserialized2_get_uint32_t(data_ptr);
    curve->nweights = nweights;
    data_ptr += 4;

    /*
     * BYTES 16-19: Read number of knots
     *
     * If nknots == 0, a uniform knot vector is implied.
     * If nknots > 0, it should equal (npoints + degree + 1) for a valid curve.
     */
    nknots = gserialized2_get_uint32_t(data_ptr);
    curve->nknots = nknots;
    data_ptr += 4;

    /* Skip 4-byte pad to align following doubles (weights/knots/coords) */
    data_ptr += sizeof(uint32_t);

    if (gserialized2_validate_nurbs(npoints,
				    degree,
				    nweights,
				    nknots,
				    (const double *)data_ptr,
				    (const double *)(data_ptr + sizeof(double) * nweights)) == LW_FAILURE)
    {
	    lwfree(curve);
	    return NULL;
    }

    /*
     * VARIABLE SECTION 1: Read weight values (if any)
     *
     * Weights are double-precision values that make the curve "rational".
     * Each weight corresponds to one control point. All weights must be > 0.
     */
    if (nweights > 0) {
        weights = lwalloc(sizeof(double) * nweights);
        memcpy(weights, data_ptr, sizeof(double) * nweights);
        data_ptr += sizeof(double) * nweights;
    }
    curve->weights = weights;

    /*
     * VARIABLE SECTION 2: Read knot values (if any)
     *
     * Knots define the parameter domain of the curve. They must be
     * non-decreasing: knot[i] <= knot[i+1] for all valid indices.
     */
    if (nknots > 0) {
        knots = lwalloc(sizeof(double) * nknots);
        memcpy(knots, data_ptr, sizeof(double) * nknots);
        data_ptr += sizeof(double) * nknots;
    }
    curve->knots = knots;

    /*
     * VARIABLE SECTION 3: Read control point coordinates
     *
     * This is the most complex part because we must handle empty curves
     * and dimensional variations (2D, 3D, 4D coordinates) correctly.
     *
     * For empty curves (npoints == 0), we create an empty point array
     * that maintains the correct dimensional flags but contains no actual points.
     */
    if (npoints > 0) {
        /*
         * Non-empty curve: construct point array with reference to serialized data
         *
         * ptarray_construct_reference_data creates a POINTARRAY that directly
         * references the serialized coordinate data without copying it.
         * This is efficient and maintains the exact coordinate values.
         */
        curve->points = ptarray_construct_reference_data(
            FLAGS_GET_Z(lwflags),    /* Has Z coordinate? */
            FLAGS_GET_M(lwflags),    /* Has M coordinate? */
            npoints,                 /* Number of points */
            data_ptr                 /* Raw coordinate data */
        );
    } else {
        /*
         * Empty curve: construct an empty point array with correct dimensions
         *
         * Even empty curves need a valid POINTARRAY structure to maintain
         * dimensional consistency and prevent null pointer access.
         */
        curve->points = ptarray_construct(
            FLAGS_GET_Z(lwflags),    /* Preserve Z dimension flag */
            FLAGS_GET_M(lwflags),    /* Preserve M dimension flag */
            0                        /* Zero points = empty */
        );
    }

    /*
     * Advance data pointer past coordinate data
     *
     * Each coordinate has a size determined by the dimensional flags:
     * - 2D: 16 bytes (2 * sizeof(double))
     * - 3D: 24 bytes (3 * sizeof(double))
     * - 4D: 32 bytes (4 * sizeof(double))
     */
    data_ptr += sizeof(double) * FLAGS_NDIMS(lwflags) * npoints;

    /*
     * Calculate and return total bytes consumed
     *
     * This is important for reading multiple geometries from a buffer
     * or for validation purposes in the calling code.
     */
    if (size)
        *size = data_ptr - start_ptr;

    return curve;
}
/**
 * Deserialize a geometry payload (GSERIALIZED v2 body) into an LWGEOM.
 *
 * Reads the geometry type from the provided data pointer and dispatches to the
 * appropriate per-type deserializer to construct an LWGEOM. The deserializers
 * consume bytes from the data pointer and may write the number of consumed
 * bytes into g_size.
 *
 * @param data_ptr Pointer to the start of the geometry payload (type field first).
 * @param lwflags Flags that describe dimensionality and other geometry attributes
 *                (used to guide deserialization).
 * @param g_size If non-NULL, receives the number of bytes consumed from data_ptr
 *               by the deserialized geometry payload.
 * @param srid SRID to assign to the resulting geometry (passed through to
 *             deserializers that set SRID).
 * @return Pointer to a newly allocated LWGEOM on success, or NULL if the type
 *         is unknown or deserialization fails.
 */
LWGEOM *
lwgeom_from_gserialized2_buffer(uint8_t *data_ptr, lwflags_t lwflags, size_t *g_size, int32_t srid, uint32_t depth)
{
	uint32_t type;

	assert(data_ptr);

	type = gserialized2_get_uint32_t(data_ptr);

	LWDEBUGF(2, "Got type %d (%s), hasz=%d hasm=%d geodetic=%d hasbox=%d", type, lwtype_name(type),
		FLAGS_GET_Z(lwflags), FLAGS_GET_M(lwflags), FLAGS_GET_GEODETIC(lwflags), FLAGS_GET_BBOX(lwflags));

	switch (type)
	{
	case POINTTYPE:
		return (LWGEOM *)lwpoint_from_gserialized2_buffer(data_ptr, lwflags, g_size, srid);
	case LINETYPE:
		return (LWGEOM *)lwline_from_gserialized2_buffer(data_ptr, lwflags, g_size, srid);
	case CIRCSTRINGTYPE:
		return (LWGEOM *)lwcircstring_from_gserialized2_buffer(data_ptr, lwflags, g_size, srid);
	case POLYGONTYPE:
		return (LWGEOM *)lwpoly_from_gserialized2_buffer(data_ptr, lwflags, g_size, srid);
	case TRIANGLETYPE:
		return (LWGEOM *)lwtriangle_from_gserialized2_buffer(data_ptr, lwflags, g_size, srid);
	case MULTIPOINTTYPE:
	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
	case COMPOUNDTYPE:
	case CURVEPOLYTYPE:
	case MULTICURVETYPE:
	case MULTISURFACETYPE:
	case POLYHEDRALSURFACETYPE:
	case TINTYPE:
	case COLLECTIONTYPE:
		return (LWGEOM *)lwcollection_from_gserialized2_buffer(data_ptr, lwflags, g_size, srid, depth);
	case NURBSCURVETYPE:
		return (LWGEOM *)lwnurbscurve_from_gserialized2_buffer(data_ptr, lwflags, g_size, srid);
	default:
		lwerror("Unknown geometry type: %d - %s", type, lwtype_name(type));
		return NULL;
	}
}

LWGEOM* lwgeom_from_gserialized2(const GSERIALIZED *g)
{
	lwflags_t lwflags = 0;
	int32_t srid = 0;
	uint32_t lwtype = 0;
	uint8_t *data_ptr = NULL;
	LWGEOM *lwgeom = NULL;
	GBOX bbox;
	size_t size = 0;

	assert(g);

	srid = gserialized2_get_srid(g);
	lwflags = gserialized2_get_lwflags(g);

	if (gserialized2_payload_bounds(g, &data_ptr, NULL) == LW_FAILURE)
	{
		lwerror("%s: invalid GSERIALIZED header size", __func__);
		return NULL;
	}
	if (gserialized2_validate_geometry_buffer(
		data_ptr, (uint8_t *)g + gserialized2_buffer_size(g), lwflags, NULL) == LW_FAILURE)
		return NULL;
	lwtype = gserialized2_get_type(g);

	LWDEBUGF(4, "Got type %d (%s), srid=%d", lwtype, lwtype_name(lwtype), srid);

	lwgeom = lwgeom_from_gserialized2_buffer(data_ptr, lwflags, &size, srid, 0);

	if (!lwgeom)
	{
		lwerror("%s: unable create geometry", __func__); /* Ooops! */
		return NULL;
	}

	lwgeom->type = lwtype;
	lwgeom->flags = lwflags;

	if (gserialized2_read_gbox_p(g, &bbox) == LW_SUCCESS)
	{
		lwgeom->bbox = gbox_copy(&bbox);
	}
	else if (lwgeom_needs_bbox(lwgeom) && (lwgeom_calculate_gbox(lwgeom, &bbox) == LW_SUCCESS))
	{
		lwgeom->bbox = gbox_copy(&bbox);
	}
	else
	{
		lwgeom->bbox = NULL;
	}

	return lwgeom;
}

/**
* Update the bounding box of a #GSERIALIZED, allocating a fresh one
* if there is not enough space to just write the new box in.
* <em>WARNING</em> if a new object needs to be created, the
* input pointer will have to be freed by the caller! Check
* to see if input == output. Returns null if there's a problem
* like mismatched dimensions.
*/
GSERIALIZED* gserialized2_set_gbox(GSERIALIZED *g, GBOX *gbox)
{

	int g_ndims = G2FLAGS_NDIMS_BOX(g->gflags);
	int box_ndims = FLAGS_NDIMS_BOX(gbox->flags);
	GSERIALIZED *g_out = NULL;
	size_t box_size = 2 * g_ndims * sizeof(float);
	float *fbox;
	int fbox_pos = 0;

	/* The dimensionality of the inputs has to match or we are SOL. */
	if (g_ndims != box_ndims)
	{
		return NULL;
	}

	/* Serialized already has room for a box. */
	if (G2FLAGS_GET_BBOX(g->gflags))
	{
		g_out = g;
	}
	/* Serialized has no box. We need to allocate enough space for the old
	   data plus the box, and leave a gap in the memory segment to write
	   the new values into.
	*/
	else
	{
		size_t varsize_in = LWSIZE_GET(g->size);
		size_t varsize_out;
		if (varsize_in > LW_MAX_ALLOC_SIZE - box_size)
		{
			lwerror("geometry exceeds the maximum varlena size");
			return NULL;
		}
		varsize_out = varsize_in + box_size;
		uint8_t *ptr_out, *ptr_in, *ptr;
		g_out = lwalloc(varsize_out);
		ptr_out = (uint8_t*)g_out;
		ptr = ptr_in = (uint8_t*)g;
		/* Copy the head of g into place */
		memcpy(ptr_out, ptr_in, 8); ptr_out += 8; ptr_in += 8;
		/* Optionally copy extended bit into place */
		if (G2FLAGS_GET_EXTENDED(g->gflags))
		{
			memcpy(ptr_out, ptr_in, 8); ptr_out += 8; ptr_in += 8;
		}
		/* Copy the body of g into place after leaving space for the box */
		ptr_out += box_size;
		memcpy(ptr_out, ptr_in, varsize_in - (ptr_in - ptr));
		G2FLAGS_SET_BBOX(g_out->gflags, 1);
		LWSIZE_SET(g_out->size, varsize_out);
	}

	/* Move bounds to nearest float values */
	gbox_float_round(gbox);
	/* Now write the float box values into the memory segment */
	fbox = (float *)(g_out->data + (G2FLAGS_GET_EXTENDED(g_out->gflags) ? 8 : 0));
	/* Copy in X/Y */
	fbox[fbox_pos++] = gbox->xmin;
	fbox[fbox_pos++] = gbox->xmax;
	fbox[fbox_pos++] = gbox->ymin;
	fbox[fbox_pos++] = gbox->ymax;
	/* Optionally copy in higher dims */
	if(gserialized2_has_z(g) || gserialized2_is_geodetic(g))
	{
		fbox[fbox_pos++] = gbox->zmin;
		fbox[fbox_pos++] = gbox->zmax;
	}
	if(gserialized2_has_m(g) && ! gserialized2_is_geodetic(g))
	{
		fbox[fbox_pos++] = gbox->mmin;
		fbox[fbox_pos++] = gbox->mmax;
	}

	return g_out;
}


/**
* Remove the bounding box from a #GSERIALIZED. Returns a freshly
* allocated #GSERIALIZED every time.
*/
GSERIALIZED* gserialized2_drop_gbox(GSERIALIZED *g)
{
	int g_ndims = G2FLAGS_NDIMS_BOX(g->gflags);
	size_t box_size = 2 * g_ndims * sizeof(float);
	size_t header_size = 8 + (G2FLAGS_GET_EXTENDED(g->gflags) ? 8 : 0);
	size_t g_in_size = LWSIZE_GET(g->size);
	size_t g_out_size;
	GSERIALIZED *g_out;

	if (!G2FLAGS_GET_BBOX(g->gflags))
	{
		g_out = lwalloc(g_in_size);
		memcpy(g_out, g, g_in_size);
		return g_out;
	}
	if (g_in_size < header_size + box_size)
	{
		lwerror("truncated GSERIALIZED input");
		return NULL;
	}

	g_out_size = g_in_size - box_size;
	g_out = lwalloc(g_out_size);
	memcpy(g_out, g, header_size);
	memcpy((uint8_t *)g_out + header_size, (const uint8_t *)g + header_size + box_size, g_out_size - header_size);
	G2FLAGS_SET_BBOX(g_out->gflags, 0);
	LWSIZE_SET(g_out->size, g_out_size);
	return g_out;
}
