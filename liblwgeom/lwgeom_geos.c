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
 * Copyright 2011-2020 Sandro Santilli <strk@kbt.io>
 * Copyright 2015-2018 Daniel Baston <dbaston@gmail.com>
 * Copyright 2017-2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "lwgeom_geos.h"
#include "liblwgeom.h"
#include "liblwgeom_internal.h"
#include "lwgeom_log.h"
#include "lwrandom.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

LWTIN *lwtin_from_geos(const GEOSGeometry *geom, uint8_t want3d);

#define AUTOFIX LW_TRUE
#define LWGEOM_GEOS_ERRMSG_MAXSIZE 256
_Thread_local char lwgeom_geos_errmsg[LWGEOM_GEOS_ERRMSG_MAXSIZE];

/* Prepared geometries can outlive a SQL call. Keep their GEOS context
 * for the lifetime of the backend, separate from other GEOS users. */
static _Thread_local GEOSContextHandle_t geos_context;

GEOSContextHandle_t
lwgeom_geos_context(void)
{
	if (!geos_context)
	{
		geos_context = GEOS_init_r();
		if (!geos_context)
		{
			lwerror("Could not initialize GEOS context");
			return NULL;
		}
		GEOSContext_setErrorHandler_r(geos_context, lwgeom_geos_error);
		GEOSContext_setNoticeHandler_r(geos_context, lwnotice);
	}
	return geos_context;
}

void
lwgeom_geos_init(GEOSMessageHandler notice)
{
	GEOSContextHandle_t ctx = lwgeom_geos_context();
	if (ctx)
		GEOSContext_setNoticeHandler_r(ctx, notice);
}

void
lwgeom_geos_finish(void)
{
	if (geos_context)
		GEOS_finish_r(geos_context);
	geos_context = NULL;
}

const char *
lwgeom_geos_compiled_version()
{
	static char ver[64];
	sprintf(ver,
		"%d.%d.%d",
		(POSTGIS_GEOS_VERSION / 10000),
		((POSTGIS_GEOS_VERSION % 10000) / 100),
		((POSTGIS_GEOS_VERSION) % 100));
	return ver;
}

extern void
lwgeom_geos_error(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);

	/* Call the supplied function */
	if (LWGEOM_GEOS_ERRMSG_MAXSIZE - 1 < vsnprintf(lwgeom_geos_errmsg, LWGEOM_GEOS_ERRMSG_MAXSIZE - 1, fmt, ap))
		lwgeom_geos_errmsg[LWGEOM_GEOS_ERRMSG_MAXSIZE - 1] = '\0';

	va_end(ap);
}

void
lwgeom_geos_error_minversion(const char *functionality, const char *minver)
{
	lwerror(
	    "%s requires a build against GEOS-%s or higher,"
	    " this version of PostGIS was built against version %s",
	    functionality,
	    minver,
	    lwgeom_geos_compiled_version());
}

static void
geos_destroy_array(size_t count, GEOSGeometry *const *geoms)
{
	size_t i;
	for (i = 0; i < count; i++)
	{
		if (geoms[i])
			GEOSGeom_destroy_r(lwgeom_geos_context(), geoms[i]);
	}
}

/* Pass the latest GEOS error to lwerror, then return NULL */
static void *
geos_fail(const char *func)
{
	lwerror_func(func, "GEOS Error: %s", lwgeom_geos_errmsg);
	return NULL;
}

/* Pass the latest GEOS error to lwdebug, then return NULL */
static void *
geos_fail_debug(const char *func)
{
	lwdebug(1, "%s: GEOS Error: %s", func, lwgeom_geos_errmsg);
	return NULL;
}

static void *
geos_free_and_fail(const char *func, size_t count, GEOSGeometry *const *geoms)
{
	geos_destroy_array(count, geoms);
	return geos_fail(func);
}

static void *
geos_free_and_fail_debug(const char *func, size_t count, GEOSGeometry *const *geoms)
{
	geos_destroy_array(count, geoms);
	return geos_fail_debug(func);
}

/* Destroy any non-null GEOSGeometry* pointers passed as arguments */
#define GEOS_FREE(...) \
	(geos_destroy_array(sizeof((GEOSGeometry *const[]){__VA_ARGS__}) / sizeof(GEOSGeometry *), \
			    (GEOSGeometry *const[]){__VA_ARGS__}))

#define GEOS_FAIL() geos_fail(__func__)
#define GEOS_FAIL_DEBUG() geos_fail_debug(__func__)
#define GEOS_FREE_AND_FAIL(...) \
	geos_free_and_fail(__func__, \
			   sizeof((GEOSGeometry *const[]){__VA_ARGS__}) / sizeof(GEOSGeometry *), \
			   (GEOSGeometry *const[]){__VA_ARGS__})
#define GEOS_FREE_AND_FAIL_DEBUG(...) \
	geos_free_and_fail_debug(__func__, \
				 sizeof((GEOSGeometry *const[]){__VA_ARGS__}) / sizeof(GEOSGeometry *), \
				 (GEOSGeometry *const[]){__VA_ARGS__})

/* Return the consistent SRID of all inputs, or call lwerror
 * in case of SRID mismatch. */
#define RESULT_SRID(...) \
	(get_result_srid((sizeof((const void *[]){__VA_ARGS__}) / sizeof(void *)), __func__, __VA_ARGS__))

/*
**  GEOS <==> PostGIS conversion functions
**
** Default conversion creates a GEOS point array, then iterates through the
** PostGIS points, setting each value in the GEOS array one at a time.
**
*/

/* Return a POINTARRAY from a GEOSCoordSeq */
POINTARRAY *
ptarray_from_GEOSCoordSeq(const GEOSCoordSequence *cs, uint8_t want3d)
{
	uint32_t dims = 2;
	POINTARRAY *pa;
	uint32_t size = 0;

	LWDEBUG(2, "ptarray_fromGEOSCoordSeq called");

	if (!GEOSCoordSeq_getSize_r(lwgeom_geos_context(), cs, &size))
		lwerror("Exception thrown");

	LWDEBUGF(4, " GEOSCoordSeq size: %d", size);

	if (want3d)
	{
		if (!GEOSCoordSeq_getDimensions_r(lwgeom_geos_context(), cs, &dims))
			lwerror("Exception thrown");

		LWDEBUGF(4, " GEOSCoordSeq dimensions: %d", dims);

		/* forget higher dimensions (if any) */
		if (dims > 3)
			dims = 3;
	}

	LWDEBUGF(4, " output dimensions: %d", dims);

	pa = ptarray_construct((dims == 3), 0, size);
	GEOSCoordSeq_copyToBuffer_r(lwgeom_geos_context(), cs, (double *)pa->serialized_pointlist, (dims == 3), 0);
	return pa;
}

/* Return an LWGEOM from a Geometry */
LWGEOM *
GEOS2LWGEOM(const GEOSGeometry *geom, uint8_t want3d)
{
	int type = GEOSGeomTypeId_r(lwgeom_geos_context(), geom);
	int SRID = GEOSGetSRID_r(lwgeom_geos_context(), geom);

	/* GEOS's 0 is equivalent to our unknown as for SRID values */
	if (SRID == 0)
		SRID = SRID_UNKNOWN;

	if (want3d && !GEOSHasZ_r(lwgeom_geos_context(), geom))
	{
		LWDEBUG(3, "Geometry has no Z, won't provide one");
		want3d = 0;
	}

	switch (type)
	{
		const GEOSCoordSequence *cs;
		POINTARRAY *pa, **ppaa;
		const GEOSGeometry *g;
		LWGEOM **geoms;
		uint32_t i, ngeoms;

	case GEOS_POINT:
		LWDEBUG(4, "lwgeom_from_geometry: it's a Point");
		cs = GEOSGeom_getCoordSeq_r(lwgeom_geos_context(), geom);
		if (GEOSisEmpty_r(lwgeom_geos_context(), geom))
			return (LWGEOM *)lwpoint_construct_empty(SRID, want3d, 0);
		pa = ptarray_from_GEOSCoordSeq(cs, want3d);
		return (LWGEOM *)lwpoint_construct(SRID, NULL, pa);

	case GEOS_LINESTRING:
	case GEOS_LINEARRING:
		LWDEBUG(4, "lwgeom_from_geometry: it's a LineString or LinearRing");
		if (GEOSisEmpty_r(lwgeom_geos_context(), geom))
			return (LWGEOM *)lwline_construct_empty(SRID, want3d, 0);

		cs = GEOSGeom_getCoordSeq_r(lwgeom_geos_context(), geom);
		pa = ptarray_from_GEOSCoordSeq(cs, want3d);
		return (LWGEOM *)lwline_construct(SRID, NULL, pa);

	case GEOS_POLYGON:
		LWDEBUG(4, "lwgeom_from_geometry: it's a Polygon");
		if (GEOSisEmpty_r(lwgeom_geos_context(), geom))
			return (LWGEOM *)lwpoly_construct_empty(SRID, want3d, 0);
		ngeoms = GEOSGetNumInteriorRings_r(lwgeom_geos_context(), geom);
		ppaa = lwalloc(sizeof(POINTARRAY *) * (ngeoms + 1));
		g = GEOSGetExteriorRing_r(lwgeom_geos_context(), geom);
		cs = GEOSGeom_getCoordSeq_r(lwgeom_geos_context(), g);
		ppaa[0] = ptarray_from_GEOSCoordSeq(cs, want3d);
		for (i = 0; i < ngeoms; i++)
		{
			g = GEOSGetInteriorRingN_r(lwgeom_geos_context(), geom, i);
			cs = GEOSGeom_getCoordSeq_r(lwgeom_geos_context(), g);
			ppaa[i + 1] = ptarray_from_GEOSCoordSeq(cs, want3d);
		}
		return (LWGEOM *)lwpoly_construct(SRID, NULL, ngeoms + 1, ppaa);

	case GEOS_MULTIPOINT:
	case GEOS_MULTILINESTRING:
	case GEOS_MULTIPOLYGON:
	case GEOS_GEOMETRYCOLLECTION:
		LWDEBUG(4, "lwgeom_from_geometry: it's a Collection or Multi");

		ngeoms = GEOSGetNumGeometries_r(lwgeom_geos_context(), geom);
		geoms = NULL;
		if (ngeoms)
		{
			geoms = lwalloc(sizeof(LWGEOM *) * ngeoms);
			for (i = 0; i < ngeoms; i++)
			{
				g = GEOSGetGeometryN_r(lwgeom_geos_context(), geom, i);
				geoms[i] = GEOS2LWGEOM(g, want3d);
			}
		}
		return (LWGEOM *)lwcollection_construct(type, SRID, NULL, ngeoms, geoms);

	default:
		lwerror("unknown geometry type: %d", type);
		return NULL;
	}
}

GEOSCoordSeq ptarray_to_GEOSCoordSeq(const POINTARRAY *, uint8_t fix_ring);

GEOSCoordSeq
ptarray_to_GEOSCoordSeq(const POINTARRAY *pa, uint8_t fix_ring)
{
	uint32_t dims = 2;
	uint32_t i;
	int append_points = 0;
	const POINT3D *p3d = NULL;
	const POINT2D *p2d = NULL;
	GEOSCoordSeq sq;

	if (FLAGS_GET_Z(pa->flags))
		dims = 3;

	if (fix_ring)
	{
		if (pa->npoints < 1)
		{
			lwerror("Cannot fix a ring with zero vertices");
			return NULL;
		}
		else
		{
			if (pa->npoints < 4)
				append_points = 4 - pa->npoints;
			if (!ptarray_is_closed_2d(pa) && append_points == 0)
				append_points = 1;
		}
	}

	if (append_points == 0)
	{
		sq = GEOSCoordSeq_copyFromBuffer_r(lwgeom_geos_context(),
						   (const double *)pa->serialized_pointlist,
						   pa->npoints,
						   FLAGS_GET_Z(pa->flags),
						   FLAGS_GET_M(pa->flags));
		if (!sq)
		{
			return GEOS_FAIL();
		}
		return sq;
	}
	if (!(sq = GEOSCoordSeq_create_r(lwgeom_geos_context(), pa->npoints + append_points, dims)))
	{
		return GEOS_FAIL();
	}

	for (i = 0; i < pa->npoints; i++)
	{
		if (dims == 3)
		{
			p3d = getPoint3d_cp(pa, i);
			p2d = (const POINT2D *)p3d;
			LWDEBUGF(4, "Point: %g,%g,%g", p3d->x, p3d->y, p3d->z);
		}
		else
		{
			p2d = getPoint2d_cp(pa, i);
			LWDEBUGF(4, "Point: %g,%g", p2d->x, p2d->y);
		}

		if (dims == 3)
			GEOSCoordSeq_setXYZ_r(lwgeom_geos_context(), sq, i, p2d->x, p2d->y, p3d->z);
		else
			GEOSCoordSeq_setXY_r(lwgeom_geos_context(), sq, i, p2d->x, p2d->y);
	}

	if (append_points)
	{
		if (dims == 3)
		{
			p3d = getPoint3d_cp(pa, 0);
			p2d = (const POINT2D *)p3d;
		}
		else
			p2d = getPoint2d_cp(pa, 0);
		for (i = pa->npoints; i < pa->npoints + append_points; i++)
		{

			GEOSCoordSeq_setXY_r(lwgeom_geos_context(), sq, i, p2d->x, p2d->y);

			if (dims == 3)
				GEOSCoordSeq_setZ_r(lwgeom_geos_context(), sq, i, p3d->z);
		}
	}

	return sq;
}

static inline GEOSGeometry *
ptarray_to_GEOSLinearRing(const POINTARRAY *pa, uint8_t autofix)
{
	GEOSCoordSeq sq;
	GEOSGeom g;
	sq = ptarray_to_GEOSCoordSeq(pa, autofix);
	g = GEOSGeom_createLinearRing_r(lwgeom_geos_context(), sq);
	return g;
}

GEOSGeometry *
GBOX2GEOS(const GBOX *box)
{
	GEOSGeometry *envelope;
	GEOSGeometry *ring;
	GEOSCoordSequence *seq = GEOSCoordSeq_create_r(lwgeom_geos_context(), 5, 2);
	if (!seq)
		return NULL;

	GEOSCoordSeq_setXY_r(lwgeom_geos_context(), seq, 0, box->xmin, box->ymin);
	GEOSCoordSeq_setXY_r(lwgeom_geos_context(), seq, 1, box->xmax, box->ymin);
	GEOSCoordSeq_setXY_r(lwgeom_geos_context(), seq, 2, box->xmax, box->ymax);
	GEOSCoordSeq_setXY_r(lwgeom_geos_context(), seq, 3, box->xmin, box->ymax);
	GEOSCoordSeq_setXY_r(lwgeom_geos_context(), seq, 4, box->xmin, box->ymin);

	ring = GEOSGeom_createLinearRing_r(lwgeom_geos_context(), seq);
	if (!ring)
	{
		GEOSCoordSeq_destroy_r(lwgeom_geos_context(), seq);
		return NULL;
	}

	envelope = GEOSGeom_createPolygon_r(lwgeom_geos_context(), ring, NULL, 0);
	if (!envelope)
	{
		GEOSGeom_destroy_r(lwgeom_geos_context(), ring);
		return NULL;
	}

	return envelope;
}

static inline bool
lwgeom_geos_interrupt_pending(void)
{
	if (_lwgeom_interrupt_callback)
		(*_lwgeom_interrupt_callback)();
	return _lwgeom_interrupt_requested != 0;
}

static GEOSGeometry *
ptarray_to_GEOSLinearRing_nofail(GEOSContextHandle_t ctx, const POINTARRAY *pa)
{
	GEOSCoordSeq sq = GEOSCoordSeq_copyFromBuffer_r(
	    ctx, (const double *)pa->serialized_pointlist, pa->npoints, FLAGS_GET_Z(pa->flags), FLAGS_GET_M(pa->flags));
	if (!sq)
		return NULL;
	return GEOSGeom_createLinearRing_r(ctx, sq);
}

static void
lwmpoly_cleanup_geos(uint32_t npolys, GEOSGeometry **poly_geoms, GEOSGeometry **hole_geoms)
{
	geos_destroy_array(npolys, poly_geoms);
	if (hole_geoms)
		lwfree(hole_geoms);
	lwfree(poly_geoms);
}

/* Convert a flat collection of polygons without allocating or longjmping while
 * any native GEOS object is live. Scratch arrays are allocated once up front
 * with lwalloc(), before GEOS construction begins. */
GEOSGeometry *
lwmpoly_to_geos_checked(const LWCOLLECTION *polygons)
{
	GEOSContextHandle_t ctx;
	GEOSGeometry **poly_geoms;
	GEOSGeometry **hole_geoms = NULL;
	GEOSGeometry *result;
	uint32_t max_holes = 0;
	uint32_t i;

	if (!polygons)
	{
		lwgeom_geos_error("Expected Polygon collection");
		return NULL;
	}
	ctx = lwgeom_geos_context();
	if (!ctx)
		return NULL;
	if (polygons->ngeoms == 0)
	{
		result = GEOSGeom_createEmptyCollection_r(ctx, GEOS_MULTIPOLYGON);
		if (result)
			GEOSSetSRID_r(ctx, result, polygons->srid);
		return result;
	}

	/* Pass 1: validate member types and find max hole count before creating
	 * any native GEOS objects. */
	for (i = 0; i < polygons->ngeoms; i++)
	{
		const LWPOLY *poly;
		if (lwgeom_geos_interrupt_pending())
		{
			lwgeom_geos_error("Interrupted");
			return NULL;
		}
		poly = lwgeom_as_lwpoly(polygons->geoms[i]);
		if (!poly)
		{
			lwgeom_geos_error("Expected Polygon member");
			return NULL;
		}
		if (!lwpoly_is_empty(poly) && poly->nrings > 1)
		{
			uint32_t nholes = poly->nrings - 1;
			if (nholes > max_holes)
				max_holes = nholes;
		}
	}

	/* Allocate both scratch arrays up front while zero GEOS objects exist. */
	poly_geoms = lwalloc(sizeof(GEOSGeometry *) * polygons->ngeoms);
	if (!poly_geoms)
	{
		lwgeom_geos_error("Out of memory");
		return NULL;
	}
	if (max_holes > 0)
	{
		hole_geoms = lwalloc(sizeof(GEOSGeometry *) * max_holes);
		if (!hole_geoms)
		{
			lwfree(poly_geoms);
			lwgeom_geos_error("Out of memory");
			return NULL;
		}
	}

	/* Pass 2: build GEOS objects with zero lwalloc() or lwerror() calls. */
	for (i = 0; i < polygons->ngeoms; i++)
	{
		const LWPOLY *poly = lwgeom_as_lwpoly(polygons->geoms[i]);
		if (lwgeom_geos_interrupt_pending())
		{
			lwgeom_geos_error("Interrupted");
			lwmpoly_cleanup_geos(i, poly_geoms, hole_geoms);
			return NULL;
		}
		if (lwpoly_is_empty(poly))
		{
			poly_geoms[i] = GEOSGeom_createEmptyPolygon_r(ctx);
			if (!poly_geoms[i])
			{
				lwmpoly_cleanup_geos(i, poly_geoms, hole_geoms);
				return NULL;
			}
		}
		else
		{
			GEOSGeometry *shell;
			uint32_t nholes = poly->nrings - 1;
			uint32_t j;

			shell = ptarray_to_GEOSLinearRing_nofail(ctx, poly->rings[0]);
			if (!shell)
			{
				lwmpoly_cleanup_geos(i, poly_geoms, hole_geoms);
				return NULL;
			}
			if (nholes > 0)
			{
				if (!hole_geoms)
				{
					GEOSGeom_destroy_r(ctx, shell);
					lwmpoly_cleanup_geos(i, poly_geoms, hole_geoms);
					return NULL;
				}
				for (j = 0; j < nholes; j++)
				{
					if (lwgeom_geos_interrupt_pending())
					{
						lwgeom_geos_error("Interrupted");
						geos_destroy_array(j, hole_geoms);
						GEOSGeom_destroy_r(ctx, shell);
						lwmpoly_cleanup_geos(i, poly_geoms, hole_geoms);
						return NULL;
					}
					hole_geoms[j] = ptarray_to_GEOSLinearRing_nofail(ctx, poly->rings[j + 1]);
					if (!hole_geoms[j])
					{
						geos_destroy_array(j, hole_geoms);
						GEOSGeom_destroy_r(ctx, shell);
						lwmpoly_cleanup_geos(i, poly_geoms, hole_geoms);
						return NULL;
					}
				}
			}
			poly_geoms[i] = GEOSGeom_createPolygon_r(ctx, shell, nholes > 0 ? hole_geoms : NULL, nholes);
			if (!poly_geoms[i])
			{
				lwmpoly_cleanup_geos(i, poly_geoms, hole_geoms);
				return NULL;
			}
		}
	}

	result = GEOSGeom_createCollection_r(ctx, GEOS_MULTIPOLYGON, poly_geoms, polygons->ngeoms);
	if (hole_geoms)
		lwfree(hole_geoms);
	lwfree(poly_geoms);
	if (!result)
		return NULL;
	GEOSSetSRID_r(ctx, result, polygons->srid);
	return result;
}

GEOSGeometry *
LWGEOM2GEOS(const LWGEOM *lwgeom, uint8_t autofix)
{
	GEOSCoordSeq sq;
	GEOSGeom g, shell;
	GEOSGeom *geoms = NULL;
	uint32_t ngeoms, i;
#if LWDEBUG_LEVEL >= 4
	char *wkt;
#endif

	if (autofix)
	{
		/* cross fingers and try without autofix, maybe it'll work? */
		g = LWGEOM2GEOS(lwgeom, LW_FALSE);
		if (g)
			return g;
	}

	LWDEBUGF(4, "LWGEOM2GEOS got a %s", lwtype_name(lwgeom->type));

	if (lwgeom_type_arc(lwgeom))
	{
		LWGEOM *lwgeom_stroked = lwgeom_stroke(lwgeom, 32);
		GEOSGeometry *g = LWGEOM2GEOS(lwgeom_stroked, autofix);
		lwgeom_free(lwgeom_stroked);
		return g;
	}

	switch (lwgeom->type)
	{
	case POINTTYPE: {
		LWPOINT *lwp = (LWPOINT *)lwgeom;
		if (lwpoint_is_empty(lwp))
			g = GEOSGeom_createEmptyPoint_r(lwgeom_geos_context());
		else
		{
			if (lwgeom_has_z(lwgeom))
			{
				sq = ptarray_to_GEOSCoordSeq(lwp->point, 0);
				g = GEOSGeom_createPoint_r(lwgeom_geos_context(), sq);
			}
			else
			{
				const POINT2D *p = getPoint2d_cp(lwp->point, 0);
				g = GEOSGeom_createPointFromXY_r(lwgeom_geos_context(), p->x, p->y);
			}
		}
		if (!g)
			return NULL;
		break;
	}

	case LINETYPE: {
		LWLINE *lwl = (LWLINE *)lwgeom;
		if (lwline_is_empty(lwl))
			g = GEOSGeom_createEmptyLineString_r(lwgeom_geos_context());
		else
		{
			/* TODO: if (autofix) */
			if (lwl->points->npoints == 1)
			{
				/* Duplicate point, to make geos-friendly */
				lwl->points = ptarray_addPoint(lwl->points,
							       getPoint_internal(lwl->points, 0),
							       FLAGS_NDIMS(lwl->points->flags),
							       lwl->points->npoints);
			}
			sq = ptarray_to_GEOSCoordSeq(lwl->points, 0);
			g = GEOSGeom_createLineString_r(lwgeom_geos_context(), sq);
		}
		if (!g)
			return NULL;
		break;
	}

	case POLYGONTYPE: {
		LWPOLY *lwpoly = (LWPOLY *)lwgeom;
		if (lwpoly_is_empty(lwpoly))
			g = GEOSGeom_createEmptyPolygon_r(lwgeom_geos_context());
		else
		{
			shell = ptarray_to_GEOSLinearRing(lwpoly->rings[0], autofix);
			if (!shell)
				return NULL;
			ngeoms = lwpoly->nrings - 1;
			if (ngeoms > 0)
				geoms = lwalloc(sizeof(GEOSGeom) * ngeoms);

			for (i = 1; i < lwpoly->nrings; i++)
			{
				geoms[i - 1] = ptarray_to_GEOSLinearRing(lwpoly->rings[i], autofix);
				if (!geoms[i - 1])
				{
					uint32_t k;
					for (k = 0; k < i - 1; k++)
						GEOSGeom_destroy_r(lwgeom_geos_context(), geoms[k]);
					lwfree(geoms);
					GEOSGeom_destroy_r(lwgeom_geos_context(), shell);
					return NULL;
				}
			}
			g = GEOSGeom_createPolygon_r(lwgeom_geos_context(), shell, geoms, ngeoms);
			if (geoms)
				lwfree(geoms);
		}
		if (!g)
			return NULL;
		break;
	}

	case TRIANGLETYPE: {
		LWTRIANGLE *lwt = (LWTRIANGLE *)lwgeom;
		if (lwtriangle_is_empty(lwt))
			g = GEOSGeom_createEmptyPolygon_r(lwgeom_geos_context());
		else
		{
			shell = ptarray_to_GEOSLinearRing(lwt->points, autofix);
			if (!shell)
				return NULL;
			g = GEOSGeom_createPolygon_r(lwgeom_geos_context(), shell, NULL, 0);
		}
		if (!g)
			return NULL;
		break;
	}
	case MULTIPOINTTYPE:
	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
	case TINTYPE:
	case POLYHEDRALSURFACETYPE:
	case COLLECTIONTYPE: {
		int geostype;
		if (lwgeom->type == MULTIPOINTTYPE)
			geostype = GEOS_MULTIPOINT;
		else if (lwgeom->type == MULTILINETYPE)
			geostype = GEOS_MULTILINESTRING;
		else if (lwgeom->type == MULTIPOLYGONTYPE)
			geostype = GEOS_MULTIPOLYGON;
		else
			geostype = GEOS_GEOMETRYCOLLECTION;

		LWCOLLECTION *lwc = (LWCOLLECTION *)lwgeom;

		ngeoms = lwc->ngeoms;
		if (ngeoms > 0)
			geoms = lwalloc(sizeof(GEOSGeom) * ngeoms);

		for (i = 0; i < ngeoms; ++i)
		{
			GEOSGeometry *subg = LWGEOM2GEOS(lwc->geoms[i], 0);
			if (!subg)
			{
				for (uint32_t k = 0; k < i; k++)
					GEOSGeom_destroy_r(lwgeom_geos_context(), geoms[k]);
				lwfree(geoms);
				return NULL;
			}
			geoms[i] = subg;
		}
		g = GEOSGeom_createCollection_r(lwgeom_geos_context(), geostype, geoms, ngeoms);
		if (ngeoms > 0)
			lwfree(geoms);
		if (!g)
			return NULL;
		break;
	}

	default: {
		lwerror("Unknown geometry type: %d - %s", lwgeom->type, lwtype_name(lwgeom->type));
		return NULL;
	}
	}

	GEOSSetSRID_r(lwgeom_geos_context(), g, lwgeom->srid);

#if LWDEBUG_LEVEL >= 4
	wkt = GEOSGeomToWKT_r(lwgeom_geos_context(), g);
	LWDEBUGF(4, "LWGEOM2GEOS: GEOSGeom: %s", wkt);
	GEOSFree_r(lwgeom_geos_context(), wkt);
#endif

	return g;
}

GEOSGeometry *
make_geos_point(double x, double y)
{
	GEOSCoordSequence *seq = GEOSCoordSeq_create_r(lwgeom_geos_context(), 1, 2);
	GEOSGeometry *geom = NULL;

	if (!seq)
		return NULL;

	GEOSCoordSeq_setXY_r(lwgeom_geos_context(), seq, 0, x, y);

	geom = GEOSGeom_createPoint_r(lwgeom_geos_context(), seq);
	if (!geom)
		GEOSCoordSeq_destroy_r(lwgeom_geos_context(), seq);
	return geom;
}

GEOSGeometry *
make_geos_segment(double x1, double y1, double x2, double y2)
{
	GEOSCoordSequence *seq = GEOSCoordSeq_create_r(lwgeom_geos_context(), 2, 2);
	GEOSGeometry *geom = NULL;

	if (!seq)
		return NULL;

	GEOSCoordSeq_setXY_r(lwgeom_geos_context(), seq, 0, x1, y1);
	GEOSCoordSeq_setXY_r(lwgeom_geos_context(), seq, 1, x2, y2);

	geom = GEOSGeom_createLineString_r(lwgeom_geos_context(), seq);
	if (!geom)
		GEOSCoordSeq_destroy_r(lwgeom_geos_context(), seq);
	return geom;
}

const char *
lwgeom_geos_version()
{
#if POSTGIS_GEOS_VERSION >= 31600
	static char ver[256];
	snprintf(ver, 256, "%s %s", GEOSversion(), GEOSrevision());
	ver[255] = '\0';
#else
	const char *ver = GEOSversion();
#endif
	return ver;
}

/* Return the consistent SRID of all input.
 * Intended to be called from RESULT_SRID macro */
static int32_t
get_result_srid(size_t count, const char *funcname, ...)
{
	va_list ap;
	va_start(ap, funcname);
	int32_t srid = SRID_INVALID;
	size_t i;
	for (i = 0; i < count; i++)
	{
		LWGEOM *g = va_arg(ap, LWGEOM *);
		if (!g)
		{
			lwerror_func(funcname, "Geometry is null");
			va_end(ap);
			return SRID_INVALID;
		}
		if (i == 0)
		{
			srid = g->srid;
		}
		else
		{
			if (g->srid != srid)
			{
				lwerror_func(funcname, "Operation on mixed SRID geometries (%d != %d)", srid, g->srid);
				va_end(ap);
				return SRID_INVALID;
			}
		}
	}
	va_end(ap);
	return srid;
}

static int
lwgeom_geos_normalize_unsupported_type(uint8_t type)
{
	return type == POLYHEDRALSURFACETYPE || type == TINTYPE;
}

static int
lwgeom_geos_normalize_needs_lwgeom(const LWGEOM *geom)
{
	uint32_t i;
	LWCOLLECTION *col;

	if (lwgeom_geos_normalize_unsupported_type(geom->type))
		return LW_TRUE;

	if (!lwtype_is_collection(geom->type))
		return LW_FALSE;

	col = (LWCOLLECTION *)geom;
	for (i = 0; i < col->ngeoms; i++)
	{
		if (lwgeom_geos_normalize_needs_lwgeom(col->geoms[i]))
			return LW_TRUE;
	}

	return LW_FALSE;
}

static int
lwgeom_compare_by_xdr_ewkb(const void *a, const void *b)
{
	const LWGEOM *ga = *(const LWGEOM *const *)a;
	const LWGEOM *gb = *(const LWGEOM *const *)b;
	char *wa = lwgeom_to_hexwkb_buffer(ga, WKB_EXTENDED | WKB_XDR);
	char *wb = lwgeom_to_hexwkb_buffer(gb, WKB_EXTENDED | WKB_XDR);
	int cmp = strcmp(wa, wb);

	lwfree(wa);
	lwfree(wb);
	return cmp;
}

static LWGEOM *
lwgeom_normalized_triangle_or_clone(const LWGEOM *triangle_in, LWGEOM *normalized)
{
	LWPOLY *poly;
	LWTRIANGLE *triangle;
	POINTARRAY *points;

	if (normalized && normalized->type == TRIANGLETYPE)
		return normalized;

	if (!normalized || normalized->type != POLYGONTYPE)
	{
		lwgeom_free(normalized);
		return lwgeom_clone_deep(triangle_in);
	}

	poly = lwgeom_as_lwpoly(normalized);
	if (poly->nrings != 1 || !poly->rings[0])
	{
		lwgeom_free(normalized);
		return lwgeom_clone_deep(triangle_in);
	}

	points = ptarray_clone_deep(poly->rings[0]);
	triangle = lwtriangle_construct(poly->srid, NULL, points);
	lwgeom_free(normalized);
	return lwtriangle_as_lwgeom(triangle);
}

static LWGEOM *
lwgeom_normalize_lwgeom(const LWGEOM *geom)
{
	uint32_t i;
	LWCOLLECTION *col;

	if (!lwtype_is_collection(geom->type))
		return lwgeom_clone_deep(geom);

	col = lwcollection_clone_deep((LWCOLLECTION *)geom);
	for (i = 0; i < col->ngeoms; i++)
	{
		LWGEOM *normalized;

		normalized = lwgeom_normalize(col->geoms[i]);
		if (col->type == TINTYPE && col->geoms[i]->type == TRIANGLETYPE)
			normalized = lwgeom_normalized_triangle_or_clone(col->geoms[i], normalized);

		lwgeom_free(col->geoms[i]);
		col->geoms[i] = normalized;
	}

	if (col->ngeoms > 1)
		qsort(col->geoms, col->ngeoms, sizeof(LWGEOM *), lwgeom_compare_by_xdr_ewkb);

	lwgeom_drop_bbox((LWGEOM *)col);
	return (LWGEOM *)col;
}

LWGEOM *
lwgeom_normalize(const LWGEOM *geom)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	GEOSGeometry *g;

	if (srid == SRID_INVALID)
		return NULL;

	if (lwgeom_geos_normalize_needs_lwgeom(geom))
		return lwgeom_normalize_lwgeom(geom);

	lwgeom_geos_init(lwnotice);

	if (!(g = LWGEOM2GEOS(geom, AUTOFIX)))
		return GEOS_FAIL();

	if (GEOSNormalize_r(lwgeom_geos_context(), g) == -1)
		return GEOS_FREE_AND_FAIL(g);
	GEOSSetSRID_r(lwgeom_geos_context(), g, srid);

	if (!(result = GEOS2LWGEOM(g, is3d)))
		return GEOS_FREE_AND_FAIL(g);

	GEOSGeom_destroy_r(lwgeom_geos_context(), g);
	return result;
}

LWGEOM *
lwgeom_intersection(const LWGEOM *g1, const LWGEOM *g2)
{
	return lwgeom_intersection_prec(g1, g2, -1.0);
}

/**
 * Get the exact bounds of an axis-aligned, two-dimensional rectangle.
 */
static bool
lwpoly_get_rectangle_box(const LWPOLY *poly, GBOX *box)
{
	if (poly->nrings != 1 || FLAGS_GET_Z(poly->flags))
		return false;

	const POINTARRAY *ring = poly->rings[0];
	if (ring->npoints != 5 || !ptarray_is_closed_2d(ring))
		return false;

	const POINT2D *corners[4];
	for (uint32_t i = 0; i < 4; i++)
		corners[i] = getPoint2d_cp(ring, i);

	const POINT2D *first = corners[0];
	const POINT2D *opposite = corners[2];
	const uint32_t horizontal = first->x == corners[1]->x ? 3 : 1;
	const uint32_t vertical = 4 - horizontal;

	if (first->x == opposite->x || first->y == opposite->y || corners[horizontal]->x != opposite->x ||
	    corners[horizontal]->y != first->y || corners[vertical]->x != first->x ||
	    corners[vertical]->y != opposite->y || !isfinite(first->x) || !isfinite(first->y) ||
	    !isfinite(opposite->x) || !isfinite(opposite->y))
		return false;

	*box = (GBOX){0};
	box->xmin = FP_MIN(first->x, opposite->x);
	box->xmax = FP_MAX(first->x, opposite->x);
	box->ymin = FP_MIN(first->y, opposite->y);
	box->ymax = FP_MAX(first->y, opposite->y);
	return true;
}

/** Overlay removes repeats and can snap edges when a ring's turn is unresolved. */
static bool
ptarray_has_unstable_edges(const POINTARRAY *points, double tolerance)
{
	for (uint32_t i = 1; i < points->npoints; i++)
	{
		const POINT2D *a = getPoint2d_cp(points, i - 1);
		const POINT2D *b = getPoint2d_cp(points, i);
		if (P2D_SAME_STRICT(a, b))
			return true;
		/* A turn can underflow even if only one ordinate changes by a tiny amount. */
		if (tolerance > 0 && ((a->x != b->x && fabs(a->x - b->x) <= tolerance) ||
				      (a->y != b->y && fabs(a->y - b->y) <= tolerance)))
			return true;
	}
	return false;
}

/**
 * A covered line can be copied only if overlay would preserve its vertices.
 */
static bool
lwline_keeps_vertices_in_rectangle(const LWLINE *line, const GBOX *line_box, const GBOX *rect_box)
{
	/* Overlay can split a line at a boundary vertex or reorder a closed line. */
	const POINTARRAY *points = line->points;
	if (points->npoints < 2 || line_box->xmin == rect_box->xmin || line_box->xmax == rect_box->xmax ||
	    line_box->ymin == rect_box->ymin || line_box->ymax == rect_box->ymax ||
	    P2D_SAME_STRICT(getPoint2d_cp(points, 0), getPoint2d_cp(points, points->npoints - 1)))
		return false;

	if (points->npoints == 2)
		return true;

	return !ptarray_has_unstable_edges(points, 0) && lwgeom_is_simple((const LWGEOM *)line);
}

/**
 * Skip overlay for covered points and lines whose coordinates it would keep.
 */
static LWGEOM *
lwgeom_intersection_rectangle_shortcut(const LWGEOM *geom, const LWGEOM *rect)
{
	if (geom->type == POLYGONTYPE)
	{
		const LWGEOM *swap = geom;
		geom = rect;
		rect = swap;
	}

	if (rect->type != POLYGONTYPE || (geom->type != POINTTYPE && geom->type != LINETYPE) ||
	    FLAGS_GET_GEODETIC(rect->flags) || FLAGS_GET_GEODETIC(geom->flags))
		return NULL;

	GBOX rect_box, geom_box;
	if (!lwpoly_get_rectangle_box(lwgeom_as_lwpoly(rect), &rect_box) ||
	    lwgeom_calculate_gbox_cartesian(geom, &geom_box) == LW_FAILURE || !gbox_contains_2d(&rect_box, &geom_box) ||
	    !lwgeom_isfinite(geom))
		return NULL;

	if (geom->type == LINETYPE && !lwline_keeps_vertices_in_rectangle(lwgeom_as_lwline(geom), &geom_box, &rect_box))
		return NULL;

	/* GEOS2LWGEOM drops M from overlay results. */
	return lwgeom_force_dims(geom, FLAGS_GET_Z(geom->flags), 0, 0, 0);
}

static bool
lwgeom_is_lower_dim_type(uint8_t type)
{ return type == POINTTYPE || type == MULTIPOINTTYPE || type == LINETYPE || type == MULTILINETYPE; }

static bool
ptarray_in_rectangle(const POINTARRAY *pa, const GBOX *rect_box, bool strict, bool *has_points)
{
	bool hasz = FLAGS_GET_Z(pa->flags);
	bool hasm = FLAGS_GET_M(pa->flags);
	for (uint32_t i = 0; i < pa->npoints; i++)
	{
		POINT4D p;
		getPoint4d_p(pa, i, &p);
		if (!isfinite(p.x) || !isfinite(p.y) || (hasz && !isfinite(p.z)) || (hasm && !isfinite(p.m)))
			return false;
		if (strict ? (p.x <= rect_box->xmin || p.x >= rect_box->xmax || p.y <= rect_box->ymin ||
			      p.y >= rect_box->ymax)
			   : (p.x < rect_box->xmin || p.x > rect_box->xmax || p.y < rect_box->ymin ||
			      p.y > rect_box->ymax))
			return false;
		*has_points = true;
	}
	return true;
}

static bool
lwgeom_in_rectangle_2d(const LWGEOM *geom, const LWGEOM *rect, bool strict)
{
	if (rect->type != POLYGONTYPE || !lwgeom_is_lower_dim_type(geom->type) || FLAGS_GET_GEODETIC(rect->flags) ||
	    FLAGS_GET_GEODETIC(geom->flags))
		return false;

	GBOX rect_box;
	if (!lwpoly_get_rectangle_box(lwgeom_as_lwpoly(rect), &rect_box))
		return false;

	if (geom->bbox && !gbox_overlaps_2d(&rect_box, geom->bbox))
		return false;

	bool has_points = false;
	switch (geom->type)
	{
	case POINTTYPE:
		return ptarray_in_rectangle(lwgeom_as_lwpoint(geom)->point, &rect_box, strict, &has_points) &&
		       has_points;
	case LINETYPE:
		return ptarray_in_rectangle(lwgeom_as_lwline(geom)->points, &rect_box, strict, &has_points) &&
		       has_points;
	case MULTIPOINTTYPE:
	case MULTILINETYPE: {
		const LWCOLLECTION *col = (const LWCOLLECTION *)geom;
		for (uint32_t i = 0; i < col->ngeoms; i++)
		{
			const LWGEOM *sub = col->geoms[i];
			const POINTARRAY *pa =
			    (sub->type == POINTTYPE) ? ((const LWPOINT *)sub)->point : ((const LWLINE *)sub)->points;
			if (!ptarray_in_rectangle(pa, &rect_box, strict, &has_points))
				return false;
		}
		return has_points;
	}
	default:
		return false;
	}
}

static LWGEOM *
lwgeom_difference_empty_in_rectangle_shortcut(const LWGEOM *geom, const LWGEOM *rect, int32_t srid)
{
	if (!lwgeom_in_rectangle_2d(geom, rect, false))
		return NULL;

	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	if (geom->type == POINTTYPE || geom->type == MULTIPOINTTYPE)
		return (LWGEOM *)lwpoint_construct_empty(srid, is3d, 0);

	return (LWGEOM *)lwline_construct_empty(srid, is3d, 0);
}

#if POSTGIS_GEOS_VERSION >= 31500
static POINTARRAY *
lwpoly_rectangle_ring_cw(const LWPOLY *rect)
{
	const POINTARRAY *ring = rect->rings[0];
	if (memcmp(getPoint2d_cp(ring, 0), getPoint2d_cp(ring, 4), sizeof(POINT2D)) != 0)
		return NULL;

	const POINT2D *p0 = getPoint2d_cp(ring, 0);
	const POINT2D *p1 = getPoint2d_cp(ring, 1);
	const POINT2D *p2 = getPoint2d_cp(ring, 2);
	/* Axis-aligned non-degenerate rectangle: horizontal 0->1 has p0->y == p1->y. */
	bool ccw = (p0->y == p1->y) ? ((p1->x > p0->x) == (p2->y > p1->y)) : ((p1->y > p0->y) != (p2->x > p1->x));

	static const uint32_t cw_idx[5] = {0, 1, 2, 3, 4};
	static const uint32_t ccw_idx[5] = {0, 3, 2, 1, 4};
	const uint32_t *idx = ccw ? ccw_idx : cw_idx;

	POINTARRAY *out = ptarray_construct(0, 0, 5);
	for (uint32_t i = 0; i < 5; i++)
	{
		const POINT2D *pt = getPoint2d_cp(ring, idx[i]);
		POINT4D p4 = {pt->x, pt->y, 0.0, 0.0};
		ptarray_set_point4d(out, i, &p4);
	}
	return out;
}

static LWGEOM *
lwpoly_rectangle_clone_cw(const LWPOLY *rect, int32_t srid)
{
	POINTARRAY *ring = lwpoly_rectangle_ring_cw(rect);
	if (!ring)
		return NULL;

	POINTARRAY **rings = lwalloc(sizeof(POINTARRAY *));
	rings[0] = ring;
	return (LWGEOM *)lwpoly_construct(srid, NULL, 1, rings);
}

static LWGEOM *
lwpoly_rectangle_with_hole(const LWPOLY *rect, GEOSGeometry *hole, int32_t srid)
{
	POINTARRAY *outer = lwpoly_rectangle_ring_cw(rect);
	if (!outer)
		return NULL;

	GEOSContextHandle_t ctx = lwgeom_geos_context();
	const GEOSGeometry *ext;
	const GEOSCoordSequence *cs;
	if (!ctx || GEOSOrientPolygons_r(ctx, hole, 0) || !(ext = GEOSGetExteriorRing_r(ctx, hole)) ||
	    !(cs = GEOSGeom_getCoordSeq_r(ctx, ext)))
	{
		ptarray_free(outer);
		return NULL;
	}

	POINTARRAY **rings = lwalloc(sizeof(POINTARRAY *) * 2);
	rings[0] = outer;
	rings[1] = ptarray_from_GEOSCoordSeq(cs, 0);
	return (LWGEOM *)lwpoly_construct(srid, NULL, 2, rings);
}

static LWGEOM *
lwgeom_rectangle_absorbs_lower_dim(const LWGEOM *geom, const LWGEOM *rect, int32_t srid)
{
	if (!lwgeom_in_rectangle_2d(geom, rect, true))
		return NULL;

	return lwpoly_rectangle_clone_cw(lwgeom_as_lwpoly(rect), srid);
}

static LWGEOM *
lwgeom_rectangle_absorbs_lower_dim_sym(const LWGEOM *geom1, const LWGEOM *geom2, int32_t srid)
{
	if (geom1->type == POLYGONTYPE && lwgeom_is_lower_dim_type(geom2->type))
		return lwgeom_rectangle_absorbs_lower_dim(geom2, geom1, srid);
	if (geom2->type == POLYGONTYPE && lwgeom_is_lower_dim_type(geom1->type))
		return lwgeom_rectangle_absorbs_lower_dim(geom1, geom2, srid);
	return NULL;
}

/** Can overlay leave a single-ring polygon intact apart from its orientation? */
static bool
lwpoly_inside_rectangle(const LWGEOM *geom, const LWGEOM *rect, const GEOSGeometry *geos)
{
	GBOX rect_box, box;
	if (rect->type != POLYGONTYPE || geom->type != POLYGONTYPE)
		return false;

	const LWPOLY *poly = lwgeom_as_lwpoly(geom);
	/* Multi-ring inputs can have touching rings that overlay nodes; validating
	 * and checking boundary simplicity can cost more than overlay itself. */
	if (poly->nrings != 1)
		return false;

	/* GEOS computed the envelope while building the input; reading it is O(1). */
	GEOSContextHandle_t ctx = lwgeom_geos_context();
	if (!ctx || !lwpoly_get_rectangle_box(lwgeom_as_lwpoly(rect), &rect_box) ||
	    !GEOSGeom_getExtent_r(ctx, geos, &box.xmin, &box.ymin, &box.xmax, &box.ymax) ||
	    !(rect_box.xmin < box.xmin && rect_box.xmax > box.xmax && rect_box.ymin < box.ymin &&
	      rect_box.ymax > box.ymax))
		return false;

	const POINTARRAY *ring = poly->rings[0];
	/* Keep coordinate differences away from rounding and underflow in turn
	 * and orientation predicates, and require exact closing coordinate match. */
	double scale = FP_MAX(FP_MAX(fabs(box.xmin), fabs(box.xmax)), FP_MAX(fabs(box.ymin), fabs(box.ymax)));
	double tolerance = FP_MAX(scale * FP_TOLERANCE, sqrt(DBL_MIN));
	if (ring->npoints < 4 ||
	    memcmp(getPoint2d_cp(ring, 0), getPoint2d_cp(ring, ring->npoints - 1), sizeof(POINT2D)) != 0 ||
	    ptarray_has_unstable_edges(ring, tolerance))
		return false;

	/* Overlay can rotate the start vertex when a ring's width is near
	 * coordinate resolution. Compare area/span to the coordinate scale. */
	double span = FP_MAX(box.xmax - box.xmin, box.ymax - box.ymin);
	double area;
	if (!isnormal((rect_box.xmax - rect_box.xmin) * (rect_box.ymax - rect_box.ymin)) ||
	    !GEOSArea_r(ctx, geos, &area) || !isnormal(area) || area <= span * scale * FP_TOLERANCE ||
	    GEOSisValidDetail_r(ctx, geos, 0, NULL, NULL) != 1)
		return false;

	return true;
}
#endif

LWGEOM *
lwgeom_intersection_prec(const LWGEOM *geom1, const LWGEOM *geom2, double prec)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom1, geom2);
	uint8_t is3d = (FLAGS_GET_Z(geom1->flags) || FLAGS_GET_Z(geom2->flags));
	GEOSGeometry *g1;
	GEOSGeometry *g2;
	GEOSGeometry *g3;

	if (srid == SRID_INVALID)
		return NULL;

	/* A.Intersection(Empty) == Empty */
	if (lwgeom_is_empty(geom2))
		return lwgeom_clone_deep(geom2); /* match empty type? */

	/* Empty.Intersection(A) == Empty */
	if (lwgeom_is_empty(geom1))
		return lwgeom_clone_deep(geom1); /* match empty type? */

	if (prec < 0)
	{
		result = lwgeom_intersection_rectangle_shortcut(geom1, geom2);
		if (result)
			return result;
	}

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom1, AUTOFIX)))
		return GEOS_FAIL();
	if (!(g2 = LWGEOM2GEOS(geom2, AUTOFIX)))
		return GEOS_FREE_AND_FAIL(g1);

#if POSTGIS_GEOS_VERSION >= 31500
	/* Reuse the converted inputs for validity checking and fallback. */
	if (prec < 0 && !is3d && !FLAGS_GET_GEODETIC(geom1->flags) && !FLAGS_GET_GEODETIC(geom2->flags))
	{
		GEOSGeometry *covered = NULL;
		if (lwpoly_inside_rectangle(geom1, geom2, g1))
			covered = g1;
		else if (lwpoly_inside_rectangle(geom2, geom1, g2))
			covered = g2;

		if (covered)
		{
			GEOSContextHandle_t ctx = lwgeom_geos_context();
			/* Match overlay's clockwise winding without moving the start vertex. */
			if (!ctx || GEOSOrientPolygons_r(ctx, covered, 1) || !(result = GEOS2LWGEOM(covered, 0)))
				return GEOS_FREE_AND_FAIL(g1, g2);
			GEOS_FREE(g1, g2);
			return result;
		}
	}
#endif

	if (prec >= 0)
	{
		g3 = GEOSIntersectionPrec_r(lwgeom_geos_context(), g1, g2, prec);
	}
	else
	{
		g3 = GEOSIntersection_r(lwgeom_geos_context(), g1, g2);
	}

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1, g2);
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g2, g3);

	GEOS_FREE(g1, g2, g3);
	return result;
}

LWGEOM *
lwgeom_linemerge(const LWGEOM *geom)
{
	return lwgeom_linemerge_directed(geom, LW_FALSE);
}

LWGEOM *
lwgeom_linemerge_directed(const LWGEOM *geom, int directed)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	GEOSGeometry *g1;
	GEOSGeometry *g3;

	if (srid == SRID_INVALID)
		return NULL;

	/* Empty.Linemerge() == Empty */
	if (lwgeom_is_empty(geom))
		return lwgeom_clone_deep(geom); /* match empty type to linestring? */

#if POSTGIS_GEOS_VERSION < 31100
	if (directed)
	{
		lwgeom_geos_error_minversion("Directed line merging", "3.11");
		return NULL;
	}
#endif

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom, AUTOFIX)))
		return GEOS_FAIL();

	if (directed)
	{
#if POSTGIS_GEOS_VERSION >= 31100
		g3 = GEOSLineMergeDirected_r(lwgeom_geos_context(), g1);
#endif
	}
	else
	{
		g3 = GEOSLineMerge_r(lwgeom_geos_context(), g1);
	}

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1);
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g3);

	GEOS_FREE(g1, g3);

	return result;
}

LWGEOM *
lwgeom_unaryunion(const LWGEOM *geom)
{
	return lwgeom_unaryunion_prec(geom, -1.0);
}

LWGEOM *
lwgeom_unaryunion_prec(const LWGEOM *geom, double prec)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	GEOSGeometry *g1;
	GEOSGeometry *g3;

	if (srid == SRID_INVALID)
		return NULL;

	/* Empty.UnaryUnion() == Empty */
	if (lwgeom_is_empty(geom))
		return lwgeom_clone_deep(geom);

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom, AUTOFIX)))
		return GEOS_FAIL();

	if (prec >= 0)
	{
		g3 = GEOSUnaryUnionPrec_r(lwgeom_geos_context(), g1, prec);
	}
	else
	{
		g3 = GEOSUnaryUnion_r(lwgeom_geos_context(), g1);
	}

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1);
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g3);

	GEOS_FREE(g1, g3);

	return result;
}

LWGEOM *
lwgeom_difference(const LWGEOM *geom1, const LWGEOM *geom2)
{
	return lwgeom_difference_prec(geom1, geom2, -1.0);
}

LWGEOM *
lwgeom_difference_prec(const LWGEOM *geom1, const LWGEOM *geom2, double prec)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom1, geom2);
	uint8_t is3d = (FLAGS_GET_Z(geom1->flags) || FLAGS_GET_Z(geom2->flags));
	GEOSGeometry *g1, *g2, *g3;

	if (srid == SRID_INVALID)
		return NULL;

	/* A.Intersection(Empty) == Empty */
	if (lwgeom_is_empty(geom2))
		return lwgeom_clone_deep(geom1); /* match empty type? */

	/* Empty.Intersection(A) == Empty */
	if (lwgeom_is_empty(geom1))
		return lwgeom_clone_deep(geom1); /* match empty type? */

	if (prec < 0)
	{
		result = lwgeom_difference_empty_in_rectangle_shortcut(geom1, geom2, srid);
		if (result)
			return result;
#if POSTGIS_GEOS_VERSION >= 31500
		if (!is3d)
		{
			result = lwgeom_rectangle_absorbs_lower_dim(geom2, geom1, srid);
			if (result)
				return result;
		}
#endif
	}

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom1, AUTOFIX)))
		return GEOS_FAIL();
	if (!(g2 = LWGEOM2GEOS(geom2, AUTOFIX)))
		return GEOS_FREE_AND_FAIL(g1);

#if POSTGIS_GEOS_VERSION >= 31500
	if (prec < 0 && !is3d && !FLAGS_GET_GEODETIC(geom1->flags) && !FLAGS_GET_GEODETIC(geom2->flags))
	{
		if (lwpoly_inside_rectangle(geom1, geom2, g1))
		{
			GEOS_FREE(g1, g2);
			return (LWGEOM *)lwpoly_construct_empty(srid, 0, 0);
		}
		if (lwpoly_inside_rectangle(geom2, geom1, g2) &&
		    (result = lwpoly_rectangle_with_hole(lwgeom_as_lwpoly(geom1), g2, srid)))
		{
			GEOS_FREE(g1, g2);
			return result;
		}
	}
#endif

	if (prec >= 0)
	{
		g3 = GEOSDifferencePrec_r(lwgeom_geos_context(), g1, g2, prec);
	}
	else
	{
		g3 = GEOSDifference_r(lwgeom_geos_context(), g1, g2);
	}

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1, g2);
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g2, g3);

	GEOS_FREE(g1, g2, g3);
	return result;
}

LWGEOM *
lwgeom_symdifference(const LWGEOM *geom1, const LWGEOM *geom2)
{
	return lwgeom_symdifference_prec(geom1, geom2, -1.0);
}

LWGEOM *
lwgeom_symdifference_prec(const LWGEOM *geom1, const LWGEOM *geom2, double prec)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom1, geom2);
	uint8_t is3d = (FLAGS_GET_Z(geom1->flags) || FLAGS_GET_Z(geom2->flags));
	GEOSGeometry *g1, *g2, *g3;

	if (srid == SRID_INVALID)
		return NULL;

	/* A.SymDifference(Empty) == A */
	if (lwgeom_is_empty(geom2))
		return lwgeom_clone_deep(geom1);

	/* Empty.DymDifference(B) == B */
	if (lwgeom_is_empty(geom1))
		return lwgeom_clone_deep(geom2);

#if POSTGIS_GEOS_VERSION >= 31500
	if (prec < 0 && !is3d)
	{
		result = lwgeom_rectangle_absorbs_lower_dim_sym(geom1, geom2, srid);
		if (result)
			return result;
	}
#endif

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom1, AUTOFIX)))
		return GEOS_FAIL();
	if (!(g2 = LWGEOM2GEOS(geom2, AUTOFIX)))
		return GEOS_FREE_AND_FAIL(g1);

#if POSTGIS_GEOS_VERSION >= 31500
	if (prec < 0 && !is3d && !FLAGS_GET_GEODETIC(geom1->flags) && !FLAGS_GET_GEODETIC(geom2->flags))
	{
		const LWGEOM *rect = NULL;
		GEOSGeometry *hole = NULL;
		if (lwpoly_inside_rectangle(geom1, geom2, g1))
		{
			rect = geom2;
			hole = g1;
		}
		else if (lwpoly_inside_rectangle(geom2, geom1, g2))
		{
			rect = geom1;
			hole = g2;
		}
		if (rect && (result = lwpoly_rectangle_with_hole(lwgeom_as_lwpoly(rect), hole, srid)))
		{
			GEOS_FREE(g1, g2);
			return result;
		}
	}
#endif

	if (prec >= 0)
	{
		g3 = GEOSSymDifferencePrec_r(lwgeom_geos_context(), g1, g2, prec);
	}
	else
	{
		g3 = GEOSSymDifference_r(lwgeom_geos_context(), g1, g2);
	}

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1, g2);
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g2, g3);

	GEOS_FREE(g1, g2, g3);
	return result;
}

LWGEOM *
lwgeom_centroid(const LWGEOM *geom)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	GEOSGeometry *g1, *g3;

	if (srid == SRID_INVALID)
		return NULL;

	if (lwgeom_is_empty(geom))
	{
		LWPOINT *lwp = lwpoint_construct_empty(srid, is3d, lwgeom_has_m(geom));
		return lwpoint_as_lwgeom(lwp);
	}

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom, AUTOFIX)))
		return GEOS_FAIL();

	g3 = GEOSGetCentroid_r(lwgeom_geos_context(), g1);

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1);
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g3);

	GEOS_FREE(g1, g3);

	return result;
}

LWGEOM *
lwgeom_reduceprecision(const LWGEOM *geom, double gridSize)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	GEOSGeometry *g1, *g3;

	if (srid == SRID_INVALID)
		return NULL;

	if (lwgeom_is_empty(geom))
		return lwgeom_clone_deep(geom);

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom, AUTOFIX)))
		return GEOS_FAIL();

	g3 = GEOSGeom_setPrecision_r(lwgeom_geos_context(), g1, gridSize, 0);

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1);
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g3);

	GEOS_FREE(g1, g3);

	return result;
}

LWGEOM *
lwgeom_pointonsurface(const LWGEOM *geom)
{
	LWGEOM *result;
	LWGEOM *geos_input = NULL;
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	GEOSGeometry *g1, *g3;

	if (srid == SRID_INVALID)
		return NULL;

	if (lwgeom_is_empty(geom))
	{
		LWPOINT *lwp = lwpoint_construct_empty(srid, is3d, lwgeom_has_m(geom));
		return lwpoint_as_lwgeom(lwp);
	}

	lwgeom_geos_init(lwnotice);

	if (lwgeom_is_collection(geom))
	{
		const LWCOLLECTION *col = (const LWCOLLECTION *)geom;
		LWCOLLECTION *clean = lwcollection_construct_empty(geom->type, geom->srid, is3d, lwgeom_has_m(geom));
		for (uint32_t i = 0; i < col->ngeoms; i++)
		{
			if (!lwgeom_is_empty(col->geoms[i]))
				lwcollection_add_lwgeom(clean, lwgeom_clone_deep(col->geoms[i]));
		}
		geos_input = lwcollection_as_lwgeom(clean);
	}

	if (!(g1 = LWGEOM2GEOS(geos_input ? geos_input : geom, AUTOFIX)))
	{
		lwgeom_free(geos_input);
		return GEOS_FAIL();
	}

	g3 = GEOSPointOnSurface_r(lwgeom_geos_context(), g1);

	if (!g3)
	{
		lwgeom_free(geos_input);
		return GEOS_FREE_AND_FAIL(g1);
	}
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
	{
		lwgeom_free(geos_input);
		return GEOS_FREE_AND_FAIL(g1, g3);
	}

	GEOS_FREE(g1, g3);
	lwgeom_free(geos_input);

	return result;
}

LWGEOM *
lwgeom_union(const LWGEOM *g1, const LWGEOM *g2)
{
	return lwgeom_union_prec(g1, g2, -1.0);
}

LWGEOM *
lwgeom_union_prec(const LWGEOM *geom1, const LWGEOM *geom2, double gridSize)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom1, geom2);
	uint8_t is3d = (FLAGS_GET_Z(geom1->flags) || FLAGS_GET_Z(geom2->flags));
	GEOSGeometry *g1, *g2, *g3;

	if (srid == SRID_INVALID)
		return NULL;

	/* A.Union(empty) == A */
	if (lwgeom_is_empty(geom1))
		return lwgeom_clone_deep(geom2);

	/* B.Union(empty) == B */
	if (lwgeom_is_empty(geom2))
		return lwgeom_clone_deep(geom1);

#if POSTGIS_GEOS_VERSION >= 31500
	if (gridSize < 0 && !is3d)
	{
		result = lwgeom_rectangle_absorbs_lower_dim_sym(geom1, geom2, srid);
		if (result)
			return result;
	}
#endif

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom1, AUTOFIX)))
		return GEOS_FAIL();
	if (!(g2 = LWGEOM2GEOS(geom2, AUTOFIX)))
		return GEOS_FREE_AND_FAIL(g1);

#if POSTGIS_GEOS_VERSION >= 31500
	if (gridSize < 0 && !is3d && !FLAGS_GET_GEODETIC(geom1->flags) && !FLAGS_GET_GEODETIC(geom2->flags))
	{
		const LWGEOM *rect = NULL;
		if (lwpoly_inside_rectangle(geom1, geom2, g1))
			rect = geom2;
		else if (lwpoly_inside_rectangle(geom2, geom1, g2))
			rect = geom1;
		if (rect && (result = lwpoly_rectangle_clone_cw(lwgeom_as_lwpoly(rect), srid)))
		{
			GEOS_FREE(g1, g2);
			return result;
		}
	}
#endif

	if (gridSize >= 0)
	{
		g3 = GEOSUnionPrec_r(lwgeom_geos_context(), g1, g2, gridSize);
	}
	else
	{
		g3 = GEOSUnion_r(lwgeom_geos_context(), g1, g2);
	}

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1, g2);
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g2, g3);

	GEOS_FREE(g1, g2, g3);
	return result;
}

LWGEOM *
lwgeom_clip_by_rect(const LWGEOM *geom1, double x0, double y0, double x1, double y1)
{
	LWGEOM *result;
	GEOSGeometry *g1, *g3;
	int is3d;

	/* A.Intersection(Empty) == Empty */
	if (lwgeom_is_empty(geom1))
		return lwgeom_clone_deep(geom1);

	is3d = FLAGS_GET_Z(geom1->flags);

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom1, AUTOFIX)))
		return GEOS_FAIL_DEBUG();

	if (!(g3 = GEOSClipByRect_r(lwgeom_geos_context(), g1, x0, y0, x1, y1)))
		return GEOS_FREE_AND_FAIL_DEBUG(g1);

	GEOS_FREE(g1);
	result = GEOS2LWGEOM(g3, is3d);
	GEOS_FREE(g3);

	if (!result)
		return GEOS_FAIL_DEBUG();

	result->srid = geom1->srid;

	return result;
}

/* ------------ BuildArea stuff ---------------------------------------------------------------------{ */
LWGEOM *
lwgeom_buildarea(const LWGEOM *geom)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	GEOSGeometry *g1, *g3;

	if (srid == SRID_INVALID)
		return NULL;

	/* Can't build an area from an empty! */
	if (lwgeom_is_empty(geom))
		return (LWGEOM *)lwpoly_construct_empty(srid, is3d, 0);

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom, AUTOFIX)))
		return GEOS_FAIL();

	g3 = GEOSBuildArea_r(lwgeom_geos_context(), g1);

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1);
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	/* If no geometries are in result collection, return NULL */
	if (GEOSGetNumGeometries_r(lwgeom_geos_context(), g3) == 0)
	{
		GEOS_FREE(g1, g3);
		return NULL;
	}

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g3);

	GEOS_FREE(g1, g3);

	return result;
}

/* ------------ end of BuildArea stuff ---------------------------------------------------------------------} */

bool
lwgeom_is_simple(const LWGEOM *geom)
{
	GEOSGeometry *g;
	int simple;

	/* Empty is always simple */
	if (lwgeom_is_empty(geom))
		return true;

	lwgeom_geos_init(lwnotice);

	if (!(g = LWGEOM2GEOS(geom, AUTOFIX)))
	{
		lwerror("Geometry could not be converted to GEOS: %s", lwgeom_geos_errmsg);
		return false;
	}

	simple = GEOSisSimple_r(lwgeom_geos_context(), g);
	GEOSGeom_destroy_r(lwgeom_geos_context(), g);

	if (simple == 2) /* exception thrown */
	{
		lwerror("%s", lwgeom_geos_errmsg);
		return false;
	}

	return simple != 0;
}

LWGEOM *
lwgeom_geos_noop(const LWGEOM *geom)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	GEOSGeometry *g;

	if (srid == SRID_INVALID)
		return NULL;

	lwgeom_geos_init(lwnotice);

	if (!(g = LWGEOM2GEOS(geom, AUTOFIX)))
		return GEOS_FAIL();

	if (!g)
		return GEOS_FREE_AND_FAIL(g);
	GEOSSetSRID_r(lwgeom_geos_context(), g, srid);

	if (!(result = GEOS2LWGEOM(g, is3d)))
		return GEOS_FREE_AND_FAIL(g);

	GEOS_FREE(g);

	return result;
}

LWGEOM *
lwgeom_snap(const LWGEOM *geom1, const LWGEOM *geom2, double tolerance)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom1, geom2);
	uint8_t is3d = (FLAGS_GET_Z(geom1->flags) || FLAGS_GET_Z(geom2->flags));
	GEOSGeometry *g1, *g2, *g3;

	if (srid == SRID_INVALID)
		return NULL;

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom1, AUTOFIX)))
		return GEOS_FAIL();
	if (!(g2 = LWGEOM2GEOS(geom2, AUTOFIX)))
		return GEOS_FREE_AND_FAIL(g1);

	g3 = GEOSSnap_r(lwgeom_geos_context(), g1, g2, tolerance);

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1, g2);
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g2, g3);

	GEOS_FREE(g1, g2, g3);
	return result;
}

LWGEOM *
lwgeom_sharedpaths(const LWGEOM *geom1, const LWGEOM *geom2)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom1, geom2);
	uint8_t is3d = (FLAGS_GET_Z(geom1->flags) || FLAGS_GET_Z(geom2->flags));
	GEOSGeometry *g1, *g2, *g3;

	if (srid == SRID_INVALID)
		return NULL;

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom1, AUTOFIX)))
		return GEOS_FAIL();
	if (!(g2 = LWGEOM2GEOS(geom2, AUTOFIX)))
		return GEOS_FREE_AND_FAIL(g1);

	g3 = GEOSSharedPaths_r(lwgeom_geos_context(), g1, g2);

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1, g2);
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g2, g3);

	GEOS_FREE(g1, g2, g3);
	return result;
}

static LWGEOM *
lwline_offsetcurve(const LWLINE *lwline, double size, int quadsegs, int joinStyle, double mitreLimit)
{
	LWGEOM *result;
	LWGEOM *geom = lwline_as_lwgeom(lwline);
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	GEOSGeometry *g1, *g3;

	if (srid == SRID_INVALID)
		return NULL;

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom, AUTOFIX)))
		return GEOS_FAIL();

	g3 = GEOSOffsetCurve_r(lwgeom_geos_context(), g1, size, quadsegs, joinStyle, mitreLimit);

	if (!g3)
	{
		GEOS_FREE(g1);
		return NULL;
	}

	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g3);

	GEOS_FREE(g1, g3);
	return result;
}

static LWGEOM *
lwcollection_offsetcurve(const LWCOLLECTION *col, double size, int quadsegs, int joinStyle, double mitreLimit)
{
	const LWGEOM *geom = lwcollection_as_lwgeom(col);
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(col->flags);
	LWCOLLECTION *result;
	LWGEOM *tmp;
	uint32_t i;
	if (srid == SRID_INVALID)
		return NULL;

	result = lwcollection_construct_empty(MULTILINETYPE, srid, is3d, LW_FALSE);

	for (i = 0; i < col->ngeoms; i++)
	{
		tmp = lwgeom_offsetcurve(col->geoms[i], size, quadsegs, joinStyle, mitreLimit);

		if (!tmp)
		{
			lwcollection_free(result);
			return NULL;
		}

		if (!lwgeom_is_empty(tmp))
		{
			if (lwgeom_is_collection(tmp))
				result = lwcollection_concat_in_place(result, lwgeom_as_lwcollection(tmp));
			else
				result = lwcollection_add_lwgeom(result, tmp);

			if (!result)
			{
				lwgeom_free(tmp);
				return NULL;
			}
		}
	}

	if (result->ngeoms == 1)
	{
		tmp = result->geoms[0];
		lwcollection_release(result);
		return tmp;
	}
	else
		return lwcollection_as_lwgeom(result);
}

LWGEOM *
lwgeom_offsetcurve(const LWGEOM *geom, double size, int quadsegs, int joinStyle, double mitreLimit)
{
	int32_t srid = RESULT_SRID(geom);
	LWGEOM *result = NULL;
	LWGEOM *noded = NULL;
	if (srid == SRID_INVALID)
		return NULL;

	if (lwgeom_dimension(geom) != 1)
	{
		lwerror("input is not linear (type %s)", lwtype_name(geom->type));
		return NULL;
	}

	while (!result)
	{
		switch (geom->type)
		{
		case LINETYPE:
			result = lwline_offsetcurve(lwgeom_as_lwline(geom), size, quadsegs, joinStyle, mitreLimit);
			break;
		case COLLECTIONTYPE:
		case MULTILINETYPE:
			result = lwcollection_offsetcurve(
			    lwgeom_as_lwcollection(geom), size, quadsegs, joinStyle, mitreLimit);
			break;
		default:
			lwerror("unsupported geometry type: %s", lwtype_name(geom->type));
			return NULL;
		}

		if (result)
		{
			if (noded)
				lwgeom_free(noded);
			return result;
		}
		else if (!noded)
		{
			noded = lwgeom_node(geom);
			if (!noded)
			{
				lwerror("cannot node input");
				return NULL;
			}
			geom = noded;
		}
		else
		{
			lwgeom_free(noded);
			lwerror("noded geometry cannot be offset");
			return NULL;
		}
	}

	return result;
}

static GEOSGeometry *
lwpoly_to_points_make_cell(double xmin, double ymin, double cell_size)
{
	GEOSCoordSequence *cs = GEOSCoordSeq_create_r(lwgeom_geos_context(), 5, 2);
	GEOSCoordSeq_setXY_r(lwgeom_geos_context(), cs, 0, xmin, ymin);
	GEOSCoordSeq_setXY_r(lwgeom_geos_context(), cs, 1, xmin + cell_size, ymin);
	GEOSCoordSeq_setXY_r(lwgeom_geos_context(), cs, 2, xmin + cell_size, ymin + cell_size);
	GEOSCoordSeq_setXY_r(lwgeom_geos_context(), cs, 3, xmin, ymin + cell_size);
	GEOSCoordSeq_setXY_r(lwgeom_geos_context(), cs, 4, xmin, ymin);
	return GEOSGeom_createPolygon_r(
	    lwgeom_geos_context(), GEOSGeom_createLinearRing_r(lwgeom_geos_context(), cs), NULL, 0);
}

LWMPOINT *
lwpoly_to_points(const LWPOLY *lwpoly, uint32_t npoints, int32_t seed)
{

	typedef struct CellCorner {
		double x;
		double y;
	} CellCorner;

	CellCorner *cells;
	uint32_t num_cells = 0;

	double area, bbox_area, bbox_width, bbox_height, area_ratio;
	GBOX bbox;
	const LWGEOM *lwgeom = (LWGEOM *)lwpoly;
	uint32_t sample_npoints, sample_sqrt, sample_width, sample_height;
	double sample_cell_size;
	uint32_t i, j, n;
	uint32_t iterations = 0;
	uint32_t npoints_generated = 0;
	uint32_t npoints_tested = 0;
	GEOSGeometry *g;
	const GEOSPreparedGeometry *gprep;
	LWMPOINT *mpt;
	int32_t srid = lwgeom_get_srid(lwgeom);
	int done = 0;

	if (lwgeom_get_type(lwgeom) != POLYGONTYPE)
	{
		lwerror("only polygons supported");
		return NULL;
	}

	if (npoints == 0 || lwgeom_is_empty(lwgeom))
		return NULL;

	if (!lwpoly->bbox)
		lwgeom_calculate_gbox(lwgeom, &bbox);
	else
		bbox = *(lwpoly->bbox);

	area = lwpoly_area(lwpoly);
	bbox_width = bbox.xmax - bbox.xmin;
	bbox_height = bbox.ymax - bbox.ymin;
	bbox_area = bbox_width * bbox_height;

	if (area == 0.0 || bbox_area == 0.0)
	{
		lwerror("zero area input polygon, TBD");
		return NULL;
	}

	/* Gross up our test set a bit to increase odds of getting coverage
	 * in one pass. For narrow inputs, it is possible we will get
	 * no hits at all. A fall-back approach might use a random stab-line
	 * to find pairs of edges that bound interior area, and generate a point
	 * between those edges, in the case that this gridding system
	 * does not generate the desired number of points */
	area_ratio = FP_MIN(bbox_area / area, 10000.0);
	sample_npoints = npoints * area_ratio;

	/* We're going to generate points using a sample grid as described
	 * http://lin-ear-th-inking.blogspot.ca/2010/05/more-random-points-in-jts.html
	 * to try and get a more uniform "random" set of points. So we have to figure
	 *  out how to stick a grid into our box */
	sample_sqrt = ceil(sqrt(sample_npoints));

	/* Calculate the grids we're going to randomize within */
	if (bbox_width > bbox_height)
	{
		sample_width = sample_sqrt;
		sample_height = ceil((double)sample_npoints / (double)sample_width);
		sample_cell_size = bbox_width / sample_width;
	}
	else
	{
		sample_height = sample_sqrt;
		sample_width = ceil((double)sample_npoints / (double)sample_height);
		sample_cell_size = bbox_height / sample_height;
	}

	/* Prepare the polygon for fast true/false testing */
	lwgeom_geos_init(lwnotice);
	g = (GEOSGeometry *)LWGEOM2GEOS(lwgeom, 0);
	if (!g)
	{
		lwerror("Geometry could not be converted to GEOS: %s", lwgeom_geos_errmsg);
		return NULL;
	}
	gprep = GEOSPrepare_r(lwgeom_geos_context(), g);

	/* START_PROFILING(); */

	/* Now we fill in an array of cells, only using cells that actually
	 * intersect the geometry of interest, and finally weshuffle that array,
	 * so we can visit the cells in random order to avoid visual ugliness
	 * caused by visiting them sequentially */
	cells = lwalloc(sizeof(CellCorner) * sample_height * sample_width);

	for (i = 0; i < sample_width; i++)
	{
		for (j = 0; j < sample_height; j++)
		{
			int intersects = 0;
			double xmin = bbox.xmin + i * sample_cell_size;
			double ymin = bbox.ymin + j * sample_cell_size;
			GEOSGeometry *gcell = lwpoly_to_points_make_cell(xmin, ymin, sample_cell_size);
			intersects = GEOSPreparedIntersects_r(lwgeom_geos_context(), gprep, gcell);
			GEOSGeom_destroy_r(lwgeom_geos_context(), gcell);
			if (intersects == 2)
			{
				GEOSPreparedGeom_destroy_r(lwgeom_geos_context(), gprep);
				GEOSGeom_destroy_r(lwgeom_geos_context(), g);
				lwerror("GEOS exception on GEOSPreparedIntersects: %s", lwgeom_geos_errmsg);
				return NULL;
			}
			if (intersects == 1)
			{
				cells[num_cells].x = xmin;
				cells[num_cells].y = ymin;
				num_cells++;
			}
		}
	}

	/* STOP_PROFILING(CellGeneration); */

	/* Initiate random number generator.
	 * Repeatable numbers are generated with seed values >= 1.
	 * When seed is zero and has not previously been set, it is based on
	 * Unix time (seconds) and process ID. */
	lwrandom_set_seed(seed);

	/* Fisher-Yates shuffle */
	n = num_cells;
	if (n > 1)
	{
		for (i = n - 1; i > 0; i--)
		{
			CellCorner tmp;
			j = (uint32_t)(lwrandom_uniform() * (i + 1));
			memcpy(&tmp, cells + j, sizeof(CellCorner));
			memcpy(cells + j, cells + i, sizeof(CellCorner));
			memcpy(cells + i, &tmp, sizeof(CellCorner));
		}
	}

	/* Get an empty array of points ready to return */
	mpt = lwmpoint_construct_empty(srid, 0, 0);

	/* Start testing points */
	while (npoints_generated < npoints)
	{
		iterations++;
		for (i = 0; i < num_cells; i++)
		{
			int contains = 0;
			double y = cells[i].y;
			double x = cells[i].x;
			x += lwrandom_uniform() * sample_cell_size;
			y += lwrandom_uniform() * sample_cell_size;
			if (x >= bbox.xmax || y >= bbox.ymax)
				continue;

#if POSTGIS_GEOS_VERSION >= 31200
			contains = GEOSPreparedIntersectsXY_r(lwgeom_geos_context(), gprep, x, y);
#else
			{
				GEOSGeometry *gpt;
				GEOSCoordSequence *gseq = GEOSCoordSeq_create_r(lwgeom_geos_context(), 1, 2);
				;
				GEOSCoordSeq_setXY_r(lwgeom_geos_context(), gseq, 0, x, y);
				gpt = GEOSGeom_createPoint_r(lwgeom_geos_context(), gseq);
				contains = GEOSPreparedIntersects_r(lwgeom_geos_context(), gprep, gpt);
				GEOSGeom_destroy_r(lwgeom_geos_context(), gpt);
			}
#endif
			if (contains == 2)
			{
				GEOSPreparedGeom_destroy_r(lwgeom_geos_context(), gprep);
				GEOSGeom_destroy_r(lwgeom_geos_context(), g);
				lwerror("GEOS exception on GEOSPreparedIntersects: %s", lwgeom_geos_errmsg);
				return NULL;
			}
			if (contains == 1)
			{
				mpt = lwmpoint_add_lwpoint(mpt, lwpoint_make2d(srid, x, y));
				npoints_generated++;
				if (npoints_generated == npoints)
				{
					done = 1;
					break;
				}
			}

			/* Short-circuit check for ctrl-c occasionally */
			npoints_tested++;
			if (npoints_tested % 10000 == 0)
				LW_ON_INTERRUPT(GEOSPreparedGeom_destroy_r(lwgeom_geos_context(), gprep);
						GEOSGeom_destroy_r(lwgeom_geos_context(), g);
						return NULL);

			if (done)
				break;
		}
		if (done || iterations > 100)
			break;
	}

	GEOSPreparedGeom_destroy_r(lwgeom_geos_context(), gprep);
	GEOSGeom_destroy_r(lwgeom_geos_context(), g);
	lwfree(cells);

	return mpt;
}

typedef struct {
	double remainder;
	uint32_t index;
} LWPOINT_REMAINDER;

static int
compare_point_remainders(const void *a, const void *b)
{
	const LWPOINT_REMAINDER *ra = a;
	const LWPOINT_REMAINDER *rb = b;
	if (ra->remainder > rb->remainder)
		return -1;
	if (ra->remainder < rb->remainder)
		return 1;
	if (ra->index < rb->index)
		return -1;
	if (ra->index > rb->index)
		return 1;
	return 0;
}

/* Allocate points to sub-geometries by area, then call lwpoly_to_points and bundle up final result in a single
 * multipoint. */
LWMPOINT *
lwmpoly_to_points(const LWMPOLY *lwmpoly, uint32_t npoints, int32_t seed)
{
	const LWGEOM *lwgeom = (LWGEOM *)lwmpoly;
	double area;
	uint32_t eligible = 0;
	uint32_t allocated = 0;
	int valid = 1;
	uint32_t *sub_npoints;
	LWPOINT_REMAINDER *remainders;
	LWMPOINT *mpt = NULL;

	if (lwgeom_get_type(lwgeom) != MULTIPOLYGONTYPE)
	{
		lwerror("only multipolygons supported");
		return NULL;
	}
	if (npoints == 0 || lwgeom_is_empty(lwgeom))
		return NULL;

	area = lwgeom_area(lwgeom);
	if (!isfinite(area) || area <= 0.0)
		return NULL;
	sub_npoints = lwalloc(sizeof(uint32_t) * lwmpoly->ngeoms);
	remainders = lwalloc(sizeof(LWPOINT_REMAINDER) * lwmpoly->ngeoms);

	for (uint32_t i = 0; i < lwmpoly->ngeoms; i++)
	{
		double sub_area = lwpoly_area(lwmpoly->geoms[i]);
		double ratio;
		double share;
		double whole_share;
		ratio = sub_area / area;
		share = ratio * npoints;
		whole_share = floor(share);
		valid = isfinite(sub_area) && sub_area >= 0.0 && isfinite(share) && share >= 0.0 && share <= npoints &&
			whole_share <= npoints - allocated;
		if (!valid)
			break;
		sub_npoints[i] = whole_share;
		allocated += sub_npoints[i];
		if (sub_area > 0.0)
		{
			remainders[eligible].remainder = share - whole_share;
			remainders[eligible].index = i;
			eligible++;
		}
	}

	/* Independent rounding can lose or add points. Allocate the remainder to the
	 * parts with the largest fractional shares so the requested total is exact. */
	if (!valid || npoints - allocated > eligible)
	{
		lwfree(sub_npoints);
		lwfree(remainders);
		return NULL;
	}
	qsort(remainders, eligible, sizeof(LWPOINT_REMAINDER), compare_point_remainders);
	for (uint32_t i = 0; i < npoints - allocated; i++)
		sub_npoints[remainders[i].index]++;

	for (uint32_t i = 0; i < lwmpoly->ngeoms; i++)
	{
		if (sub_npoints[i] > 0)
		{
			LWMPOINT *sub_mpt = lwpoly_to_points(lwmpoly->geoms[i], sub_npoints[i], seed);
			if (!mpt)
				mpt = sub_mpt;
			else
			{
				uint32_t j;
				for (j = 0; j < sub_mpt->ngeoms; j++)
					mpt = lwmpoint_add_lwpoint(mpt, sub_mpt->geoms[j]);
				/* Just free the shell, leave the underlying lwpoints alone, as they are now owned by
				 * the returning multipoint */
				lwfree(sub_mpt->geoms);
				lwgeom_release((LWGEOM *)sub_mpt);
			}
		}
	}
	lwfree(sub_npoints);
	lwfree(remainders);
	return mpt;
}

LWMPOINT *
lwgeom_to_points(const LWGEOM *lwgeom, uint32_t npoints, int32_t seed)
{
	switch (lwgeom_get_type(lwgeom))
	{
	case MULTIPOLYGONTYPE:
		return lwmpoly_to_points((LWMPOLY *)lwgeom, npoints, seed);
	case POLYGONTYPE:
		return lwpoly_to_points((LWPOLY *)lwgeom, npoints, seed);
	default:
		lwerror("unsupported geometry type '%s'", lwtype_name(lwgeom_get_type(lwgeom)));
		return NULL;
	}
}

LWTIN *
lwtin_from_geos(const GEOSGeometry *geom, uint8_t want3d)
{
	int type = GEOSGeomTypeId_r(lwgeom_geos_context(), geom);
	int SRID = GEOSGetSRID_r(lwgeom_geos_context(), geom);

	/* GEOS's 0 is equivalent to our unknown as for SRID values */
	if (SRID == 0)
		SRID = SRID_UNKNOWN;

	if (want3d && !GEOSHasZ_r(lwgeom_geos_context(), geom))
	{
		LWDEBUG(3, "Geometry has no Z, won't provide one");
		want3d = 0;
	}

	switch (type)
	{
		LWTRIANGLE **geoms;
		uint32_t i, ngeoms;
	case GEOS_GEOMETRYCOLLECTION:
		LWDEBUG(4, "lwgeom_from_geometry: it's a Collection or Multi");

		ngeoms = GEOSGetNumGeometries_r(lwgeom_geos_context(), geom);
		geoms = NULL;
		if (ngeoms)
		{
			geoms = lwalloc(ngeoms * sizeof *geoms);
			if (!geoms)
			{
				lwerror("can't allocate geoms");
				return NULL;
			}
			for (i = 0; i < ngeoms; i++)
			{
				const GEOSGeometry *poly, *ring;
				const GEOSCoordSequence *cs;
				POINTARRAY *pa;

				poly = GEOSGetGeometryN_r(lwgeom_geos_context(), geom, i);
				ring = GEOSGetExteriorRing_r(lwgeom_geos_context(), poly);
				cs = GEOSGeom_getCoordSeq_r(lwgeom_geos_context(), ring);
				pa = ptarray_from_GEOSCoordSeq(cs, want3d);

				geoms[i] = lwtriangle_construct(SRID, NULL, pa);
			}
		}
		return (LWTIN *)lwcollection_construct(TINTYPE, SRID, NULL, ngeoms, (LWGEOM **)geoms);
	case GEOS_POLYGON:
	case GEOS_MULTIPOINT:
	case GEOS_MULTILINESTRING:
	case GEOS_MULTIPOLYGON:
	case GEOS_LINESTRING:
	case GEOS_LINEARRING:
	case GEOS_POINT:
		lwerror("invalid geometry type for tin: %d", type);
		break;

	default:
		lwerror("unknown geometry type: %d", type);
		return NULL;
	}

	/* shouldn't get here */
	return NULL;
}
/*
 * output = 1 for edges, 2 for TIN, 0 for polygons
 */
LWGEOM *
lwgeom_delaunay_triangulation(const LWGEOM *geom, double tolerance, int32_t output)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	GEOSGeometry *g1, *g3;

	if (output < 0 || output > 2)
	{
		lwerror("invalid output type specified %d", output);
		return NULL;
	}

	if (srid == SRID_INVALID)
		return NULL;

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom, AUTOFIX)))
		return GEOS_FAIL();

	/* if output != 1 we want polys */
	g3 = GEOSDelaunayTriangulation_r(lwgeom_geos_context(), g1, tolerance, output == 1);

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1);
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (output == 2)
	{
		result = (LWGEOM *)lwtin_from_geos(g3, is3d);
		if (!result)
		{
			GEOS_FREE(g1, g3);
			lwerror("cannot convert output geometry");
			return NULL;
		}
		lwgeom_set_srid(result, srid);
	}
	else if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g3);

	GEOS_FREE(g1, g3);
	return result;
}

static GEOSCoordSequence *
lwgeom_get_geos_coordseq_2d(const LWGEOM *g, uint32_t num_points)
{
	uint32_t i = 0;
	uint8_t num_dims = 2;
	LWPOINTITERATOR *it;
	GEOSCoordSequence *coords;
	POINT4D tmp;

	coords = GEOSCoordSeq_create_r(lwgeom_geos_context(), num_points, num_dims);
	if (!coords)
		return NULL;

	it = lwpointiterator_create(g);
	while (lwpointiterator_next(it, &tmp))
	{
		if (i >= num_points)
		{
			lwerror("Incorrect num_points");
			GEOSCoordSeq_destroy_r(lwgeom_geos_context(), coords);
			lwpointiterator_destroy(it);
			return NULL;
		}

		if (!GEOSCoordSeq_setXY_r(lwgeom_geos_context(), coords, i, tmp.x, tmp.y))
		{
			GEOSCoordSeq_destroy_r(lwgeom_geos_context(), coords);
			lwpointiterator_destroy(it);
			return NULL;
		}
		i++;
	}
	lwpointiterator_destroy(it);

	return coords;
}

LWGEOM *
lwgeom_voronoi_diagram(const LWGEOM *g, const GBOX *env, double tolerance, int flags)
{
	uint32_t num_points = lwgeom_count_vertices(g);
	LWGEOM *lwgeom_result;
	uint8_t is_3d = LW_FALSE;
	int32_t srid = lwgeom_get_srid(g);
	GEOSCoordSequence *coords;
	GEOSGeometry *geos_geom;
	GEOSGeometry *geos_env = NULL;
	GEOSGeometry *geos_result;

#if POSTGIS_GEOS_VERSION >= 31500
	_Static_assert(LW_VORONOI_ONLY_EDGES == GEOS_VORONOI_ONLY_EDGES,
		       "LW_VORONOI_ONLY_EDGES must match GEOS_VORONOI_ONLY_EDGES");
	_Static_assert(LW_VORONOI_PRESERVE_ORDER == GEOS_VORONOI_PRESERVE_ORDER,
		       "LW_VORONOI_PRESERVE_ORDER must match GEOS_VORONOI_PRESERVE_ORDER");
#endif

	if (num_points < 2)
	{
		LWCOLLECTION *empty = lwcollection_construct_empty(COLLECTIONTYPE, lwgeom_get_srid(g), 0, 0);
		return lwcollection_as_lwgeom(empty);
	}

	lwgeom_geos_init(lwnotice);

	/* Instead of using the standard LWGEOM2GEOS transformer, we read the vertices of the LWGEOM directly and put
	 * them into a single GEOS CoordinateSeq that can be used to define a LineString.  This allows us to process
	 * geometry types that may not be supported by GEOS, and reduces the memory requirements in cases of many
	 * geometries with few points (such as LWMPOINT).*/
	coords = lwgeom_get_geos_coordseq_2d(g, num_points);
	if (!coords)
		return NULL;

	geos_geom = GEOSGeom_createLineString_r(lwgeom_geos_context(), coords);
	if (!geos_geom)
	{
		GEOSCoordSeq_destroy_r(lwgeom_geos_context(), coords);
		return NULL;
	}

	if (env)
	{
		geos_env = GBOX2GEOS(env);
		if (!geos_env)
		{
			GEOSGeom_destroy_r(lwgeom_geos_context(), geos_geom);
			lwerror("Could not convert extent to GEOS: %s", lwgeom_geos_errmsg);
			return NULL;
		}
	}

	geos_result = GEOSVoronoiDiagram_r(lwgeom_geos_context(), geos_geom, geos_env, tolerance, flags);

	GEOSGeom_destroy_r(lwgeom_geos_context(), geos_geom);
	if (geos_env)
		GEOSGeom_destroy_r(lwgeom_geos_context(), geos_env);

	if (!geos_result)
	{
		lwerror("GEOSVoronoiDiagram failed: %s", lwgeom_geos_errmsg);
		return NULL;
	}

	lwgeom_result = GEOS2LWGEOM(geos_result, is_3d);
	GEOSGeom_destroy_r(lwgeom_geos_context(), geos_result);

	if (!lwgeom_result)
		return NULL;

	lwgeom_set_srid(lwgeom_result, srid);

	return lwgeom_result;
}

#if POSTGIS_GEOS_VERSION >= 31100
static int
lwgeom_is_polygonal_only(const LWGEOM *geom)
{
	const LWCOLLECTION *col;
	uint32_t i;

	if (!geom)
		return LW_FALSE;

	if (geom->type == POLYGONTYPE || geom->type == MULTIPOLYGONTYPE)
		return LW_TRUE;

	if (geom->type != COLLECTIONTYPE)
		return LW_FALSE;

	col = lwgeom_as_lwcollection(geom);
	if (!col || col->ngeoms == 0)
		return LW_FALSE;

	for (i = 0; i < col->ngeoms; i++)
	{
		if (!lwgeom_is_polygonal_only(col->geoms[i]))
			return LW_FALSE;
	}
	return LW_TRUE;
}

LWGEOM *
lwgeom_concavehull(const LWGEOM *geom, double ratio, uint32_t allow_holes)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	GEOSContextHandle_t ctx;
	GEOSGeometry *g1, *g3;
	int geosGeomType;
	int normalized_collection = LW_FALSE;

	lwgeom_geos_init(lwnotice);
	ctx = lwgeom_geos_context();

	if (!(g1 = LWGEOM2GEOS(geom, AUTOFIX)))
		return GEOS_FAIL();

	geosGeomType = GEOSGeomTypeId_r(ctx, g1);
	if (ratio == 1.0 && geom->type == COLLECTIONTYPE && lwgeom_is_polygonal_only(geom) && !lwgeom_is_empty(geom))
	{
		/* GEOSConcaveHullOfPolygons at ratio=1 can return a non-convex hull
		 * for disjoint polygons; match the documented convex-hull guarantee. */
		g3 = GEOSConvexHull_r(ctx, g1);
	}
	else
	{
		if (geom->type == COLLECTIONTYPE && lwgeom_is_polygonal_only(geom))
		{
			/* ST_Collect returns a GeometryCollection for Polygon inputs.
			 * Union polygon-only collections so overlapping or adjacent
			 * members remain valid input to GEOSConcaveHullOfPolygons.
			 * Classify on LWGEOM so TIN/PolyhedralSurface are untouched. */
			GEOSGeometry *poly_input = GEOSUnaryUnion_r(ctx, g1);
			if (!poly_input)
				return GEOS_FREE_AND_FAIL(g1);
			GEOSGeom_destroy_r(ctx, g1);
			g1 = poly_input;
			geosGeomType = GEOSGeomTypeId_r(ctx, g1);
			normalized_collection = LW_TRUE;
		}

		if (geosGeomType == GEOS_POLYGON || geosGeomType == GEOS_MULTIPOLYGON)
		{
			int is_tight = LW_FALSE;
			g3 = GEOSConcaveHullOfPolygons_r(ctx, g1, ratio, is_tight, allow_holes);
		}
		else
		{
			g3 = GEOSConcaveHull_r(ctx, g1, ratio, allow_holes);
		}
	}

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1);

	GEOSSetSRID_r(ctx, g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g3);

	/* Unary union can create interior rings that survive allow_holes=false. */
	if (normalized_collection && !allow_holes)
		lwgeom_remove_holes_in_place(result, INFINITY, NULL);

	GEOS_FREE(g1, g3);
	return result;
}

LWGEOM *
lwgeom_simplify_polygonal(const LWGEOM *geom, double vertex_fraction, uint32_t is_outer)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	GEOSGeometry *g1, *g3;

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom, AUTOFIX)))
		return GEOS_FAIL();

	g3 = GEOSPolygonHullSimplify_r(lwgeom_geos_context(), g1, is_outer, vertex_fraction);

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1);

	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g3);

	GEOS_FREE(g1, g3);
	return result;
}

LWGEOM *
lwgeom_triangulate_polygon(const LWGEOM *geom)
{
	LWGEOM *result;
	int32_t srid = RESULT_SRID(geom);
	uint8_t is3d = FLAGS_GET_Z(geom->flags);
	GEOSGeometry *g1, *g3;

	if (srid == SRID_INVALID)
		return NULL;

	lwgeom_geos_init(lwnotice);

	if (!(g1 = LWGEOM2GEOS(geom, AUTOFIX)))
		return GEOS_FAIL();

	/* if output != 1 we want polys */
	g3 = GEOSConstrainedDelaunayTriangulation_r(lwgeom_geos_context(), g1);

	if (!g3)
		return GEOS_FREE_AND_FAIL(g1);
	GEOSSetSRID_r(lwgeom_geos_context(), g3, srid);

	if (!(result = GEOS2LWGEOM(g3, is3d)))
		return GEOS_FREE_AND_FAIL(g1, g3);

	GEOS_FREE(g1, g3);
	return result;
}

#endif
