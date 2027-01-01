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
 * Copyright 2011 Sandro Santilli <strk@kbt.io>
 * Copyright 2010-2012 Oslandia
 * Copyright 2001-2003 Refractions Research Inc.
 *
 **********************************************************************/


/**
* @file GML output routines.
*
**********************************************************************/


#include <string.h>
#include "liblwgeom_internal.h"
#include "liblwgeom.h"

static size_t asgml2_point_size(const LWPOINT *point, const char *srs, int precision, const char *prefix);
static lwvarlena_t *asgml2_point(const LWPOINT *point, const char *srs, int precision, const char *prefix);
static size_t asgml2_line_size(const LWLINE *line, const char *srs, int precision, const char *prefix);
static lwvarlena_t *asgml2_line(const LWLINE *line, const char *srs, int precision, const char *prefix);
static size_t asgml2_poly_size(const LWPOLY *poly, const char *srs, int precision, const char *prefix);
static lwvarlena_t *asgml2_poly(const LWPOLY *poly, const char *srs, int precision, const char *prefix);
static size_t asgml2_multi_size(const LWCOLLECTION *col, const char *srs, int precision, const char *prefix);
static lwvarlena_t *asgml2_multi(const LWCOLLECTION *col, const char *srs, int precision, const char *prefix);
static size_t asgml2_collection_size(const LWCOLLECTION *col, const char *srs, int precision, const char *prefix);
static lwvarlena_t *asgml2_collection(const LWCOLLECTION *col, const char *srs, int precision, const char *prefix);
static size_t pointArray_toGML2(POINTARRAY *pa, char *buf, int precision);

static size_t asgml3_point_size(const LWPOINT *point, const char *srs, int precision, int opts, const char *prefix, const char *id);
static lwvarlena_t *
asgml3_point(const LWPOINT *point, const char *srs, int precision, int opts, const char *prefix, const char *id);
static size_t asgml3_line_size(const LWLINE *line, const char *srs, int precision, int opts, const char *prefix, const char *id);
static lwvarlena_t *
asgml3_line(const LWLINE *line, const char *srs, int precision, int opts, const char *prefix, const char *id);
static lwvarlena_t *asgml3_circstring(const LWCIRCSTRING *circ,
				      const char *srs,
				      int precision,
				      int opts,
				      const char *prefix,
				      const char *id);
static size_t asgml3_poly_size(const LWPOLY *poly, const char *srs, int precision, int opts, const char *prefix, const char *id);
static lwvarlena_t *asgml3_poly(const LWPOLY *poly,
				const char *srs,
				int precision,
				int opts,
				int is_patch,
				const char *prefix,
				const char *id);
static lwvarlena_t *
asgml3_curvepoly(const LWCURVEPOLY *poly, const char *srs, int precision, int opts, const char *prefix, const char *id);
static size_t asgml3_triangle_size(const LWTRIANGLE *triangle, const char *srs, int precision, int opts, const char *prefix, const char *id);
static lwvarlena_t *asgml3_triangle(const LWTRIANGLE *triangle,
				    const char *srs,
				    int precision,
				    int opts,
				    const char *prefix,
				    const char *id);
static size_t asgml3_multi_size(const LWCOLLECTION *col, const char *srs, int precision, int opts, const char *prefix, const char *id);
static lwvarlena_t *
asgml3_multi(const LWCOLLECTION *col, const char *srs, int precision, int opts, const char *prefix, const char *id);
static lwvarlena_t *
asgml3_psurface(const LWPSURFACE *psur, const char *srs, int precision, int opts, const char *prefix, const char *id);
static lwvarlena_t *
asgml3_tin(const LWTIN *tin, const char *srs, int precision, int opts, const char *prefix, const char *id);
static size_t asgml3_collection_size(const LWCOLLECTION *col, const char *srs, int precision, int opts, const char *prefix, const char *id);
static lwvarlena_t *asgml3_collection(const LWCOLLECTION *col,
				      const char *srs,
				      int precision,
				      int opts,
				      const char *prefix,
				      const char *id);
static lwvarlena_t *
asgml3_compound(const LWCOMPOUND *col, const char *srs, int precision, int opts, const char *prefix, const char *id);
static lwvarlena_t *
asgml3_multicurve(const LWMCURVE *cur, const char *srs, int precision, int opts, const char *prefix, const char *id);
static lwvarlena_t *asgml3_multisurface(const LWMSURFACE *sur,
					const char *srs,
					int precision,
					int opts,
					const char *prefix,
					const char *id);
static size_t pointArray_toGML3(POINTARRAY *pa, char *buf, int precision, int opts);


static size_t pointArray_GMLsize(POINTARRAY *pa, int precision);

static inline int
gml_clamp_precision(int precision)
{
	if (precision < 0)
		return 0;
	if (precision > OUT_MAX_DIGITS)
		return OUT_MAX_DIGITS;
	return precision;
}

static lwvarlena_t *
gbox_to_gml2(const GBOX *bbox, const char *srs, int precision, const char *prefix)
{
	size_t size;
	POINT4D pt;
	POINTARRAY *pa;
	char *ptr, *output;
	size_t prefixlen = strlen(prefix);
	precision = gml_clamp_precision(precision);

	if ( ! bbox )
	{
		size = lw_size_mul_sat(lw_size_add_sat(sizeof("<Box>/"), lw_size_mul_sat(prefixlen, 2)), 2);
		if (srs)
			size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));

		lwvarlena_t *v = lwvarlena_alloc(size);
		if (!v)
			return NULL;
		ptr = output = v->data;

		ptr += sprintf(ptr, "<%sBox", prefix);

		if ( srs ) ptr += sprintf(ptr, " srsName=\"%s\"", srs);

		ptr += sprintf(ptr, "/>");

		LWSIZE_SET(v->size, ptr - output + LWVARHDRSZ);

		return v;
	}

	pa = ptarray_construct_empty(FLAGS_GET_Z(bbox->flags), 0, 2);

	pt.x = bbox->xmin;
	pt.y = bbox->ymin;
	if (FLAGS_GET_Z(bbox->flags)) pt.z = bbox->zmin;
	ptarray_append_point(pa, &pt, LW_TRUE);

	pt.x = bbox->xmax;
	pt.y = bbox->ymax;
	if (FLAGS_GET_Z(bbox->flags)) pt.z = bbox->zmax;
	ptarray_append_point(pa, &pt, LW_TRUE);

	size = pointArray_GMLsize(pa, precision);
	size = lw_size_add_sat(
	    size, lw_size_mul_sat(lw_size_add_sat(sizeof("<Box><coordinates>/"), lw_size_mul_sat(prefixlen, 2)), 2));
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));

	lwvarlena_t *v = lwvarlena_alloc(size);
	if (!v)
	{
		ptarray_free(pa);
		return NULL;
	}
	ptr = output = v->data;

	if ( srs ) ptr += sprintf(ptr, "<%sBox srsName=\"%s\">", prefix, srs);
	else       ptr += sprintf(ptr, "<%sBox>", prefix);

	ptr += sprintf(ptr, "<%scoordinates>", prefix);
	ptr += pointArray_toGML2(pa, ptr, precision);
	ptr += sprintf(ptr, "</%scoordinates></%sBox>", prefix, prefix);

	ptarray_free(pa);
	LWSIZE_SET(v->size, ptr - output + LWVARHDRSZ);

	return v;
}

static lwvarlena_t *
gbox_to_gml3(const GBOX *bbox, const char *srs, int precision, int opts, const char *prefix)
{
	size_t size;
	POINT4D pt;
	POINTARRAY *pa;
	char *ptr, *output;
	size_t prefixlen = strlen(prefix);
	int dimension = 2;
	precision = gml_clamp_precision(precision);

	if ( ! bbox )
	{
		size = lw_size_mul_sat(lw_size_add_sat(sizeof("<Envelope>/"), lw_size_mul_sat(prefixlen, 2)), 2);
		if (srs)
			size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));

		lwvarlena_t *v = lwvarlena_alloc(size);
		if (!v)
			return NULL;
		ptr = output = v->data;

		ptr += sprintf(ptr, "<%sEnvelope", prefix);
		if ( srs ) ptr += sprintf(ptr, " srsName=\"%s\"", srs);

		ptr += sprintf(ptr, "/>");

		LWSIZE_SET(v->size, ptr - output + LWVARHDRSZ);
		return v;
	}

	if (FLAGS_GET_Z(bbox->flags)) dimension = 3;

	pa = ptarray_construct_empty(FLAGS_GET_Z(bbox->flags), 0, 1);

	pt.x = bbox->xmin;
	pt.y = bbox->ymin;
	if (FLAGS_GET_Z(bbox->flags)) pt.z = bbox->zmin;
	ptarray_append_point(pa, &pt, LW_TRUE);

	size = lw_size_mul_sat(pointArray_GMLsize(pa, precision), 2);
	size = lw_size_add_sat(
	    size,
	    lw_size_mul_sat(
		lw_size_add_sat(sizeof("<Envelope><lowerCorner><upperCorner>//"), lw_size_mul_sat(prefixlen, 3)), 2));
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (IS_DIMS(opts))
		size = lw_size_add_sat(size, sizeof(" srsDimension=. ."));

	lwvarlena_t *v = lwvarlena_alloc(size);
	if (!v)
	{
		ptarray_free(pa);
		return NULL;
	}
	ptr = output = v->data;

	ptr += sprintf(ptr, "<%sEnvelope", prefix);
	if ( srs ) ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	if ( IS_DIMS(opts) ) ptr += sprintf(ptr, " srsDimension=\"%d\"", dimension);
	ptr += sprintf(ptr, ">");

	ptr += sprintf(ptr, "<%slowerCorner>", prefix);
	ptr += pointArray_toGML3(pa, ptr, precision, opts);
	ptr += sprintf(ptr, "</%slowerCorner>", prefix);

	ptarray_remove_point(pa, 0);
	pt.x = bbox->xmax;
	pt.y = bbox->ymax;
	if (FLAGS_GET_Z(bbox->flags)) pt.z = bbox->zmax;
	ptarray_append_point(pa, &pt, LW_TRUE);

	ptr += sprintf(ptr, "<%supperCorner>", prefix);
	ptr += pointArray_toGML3(pa, ptr, precision, opts);
	ptr += sprintf(ptr, "</%supperCorner>", prefix);

	ptr += sprintf(ptr, "</%sEnvelope>", prefix);

	ptarray_free(pa);

	LWSIZE_SET(v->size, ptr - output + LWVARHDRSZ);
	return v;
}

extern lwvarlena_t *
lwgeom_extent_to_gml2(const LWGEOM *geom, const char *srs, int precision, const char *prefix)
{
	const GBOX* bbox = lwgeom_get_bbox(geom);
	return gbox_to_gml2(bbox, srs, gml_clamp_precision(precision), prefix);
}

extern lwvarlena_t *
lwgeom_extent_to_gml3(const LWGEOM *geom, const char *srs, int precision, int opts, const char *prefix)
{
	const GBOX* bbox = lwgeom_get_bbox(geom);
	return gbox_to_gml3(bbox, srs, gml_clamp_precision(precision), opts, prefix);
}


/**
 *  @brief VERSION GML 2
 *  	takes a GEOMETRY and returns a GML2 representation
 */
extern lwvarlena_t *
lwgeom_to_gml2(const LWGEOM *geom, const char *srs, int precision, const char *prefix)
{
	int type = geom->type;

	/* Return null for empty (#1377) */
	if ( lwgeom_is_empty(geom) )
		return NULL;

	precision = gml_clamp_precision(precision);

	switch (type)
	{
	case POINTTYPE:
		return asgml2_point((LWPOINT*)geom, srs, precision, prefix);

	case LINETYPE:
		return asgml2_line((LWLINE*)geom, srs, precision, prefix);

	case POLYGONTYPE:
		return asgml2_poly((LWPOLY*)geom, srs, precision, prefix);

	case MULTIPOINTTYPE:
	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
		return asgml2_multi((LWCOLLECTION*)geom, srs, precision, prefix);

	case COLLECTIONTYPE:
		return asgml2_collection((LWCOLLECTION*)geom, srs, precision, prefix);

	case TRIANGLETYPE:
	case POLYHEDRALSURFACETYPE:
	case TINTYPE:
		lwerror("Cannot convert %s to GML2. Try ST_AsGML(3, <geometry>) to generate GML3.", lwtype_name(type));
		return NULL;

	default:
		lwerror("lwgeom_to_gml2: '%s' geometry type not supported", lwtype_name(type));
		return NULL;
	}
}

static size_t
asgml2_point_size(const LWPOINT *point, const char *srs, int precision, const char* prefix)
{
	size_t size;
	size_t prefixlen = strlen(prefix);

	size = pointArray_GMLsize(point->point, precision);
	size = lw_size_add_sat(
	    size, lw_size_mul_sat(lw_size_add_sat(sizeof("<point><coordinates>/"), lw_size_mul_sat(prefixlen, 2)), 2));
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	return size;
}

static size_t
asgml2_point_buf(const LWPOINT *point, const char *srs, char *output, int precision, const char* prefix)
{
	char *ptr = output;

	ptr += sprintf(ptr, "<%sPoint", prefix);
	if ( srs ) ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	if ( lwpoint_is_empty(point) )
	{
		ptr += sprintf(ptr, "/>");
		return (ptr-output);
	}
	ptr += sprintf(ptr, ">");
	ptr += sprintf(ptr, "<%scoordinates>", prefix);
	ptr += pointArray_toGML2(point->point, ptr, precision);
	ptr += sprintf(ptr, "</%scoordinates></%sPoint>", prefix, prefix);

	return (ptr-output);
}

static lwvarlena_t *
asgml2_point(const LWPOINT *point, const char *srs, int precision, const char *prefix)
{
	size_t size = asgml2_point_size(point, srs, precision, prefix);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml2_point_buf(point, srs, output->data, precision, prefix);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}

static size_t
asgml2_line_size(const LWLINE *line, const char *srs, int precision, const char *prefix)
{
	size_t size;
	size_t prefixlen = strlen(prefix);

	size = pointArray_GMLsize(line->points, precision);
	size = lw_size_add_sat(
	    size,
	    lw_size_mul_sat(lw_size_add_sat(sizeof("<linestring><coordinates>/"), lw_size_mul_sat(prefixlen, 2)), 2));
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	return size;
}

static size_t
asgml2_line_buf(const LWLINE *line, const char *srs, char *output, int precision,
                const char *prefix)
{
	char *ptr=output;

	ptr += sprintf(ptr, "<%sLineString", prefix);
	if ( srs ) ptr += sprintf(ptr, " srsName=\"%s\"", srs);

	if ( lwline_is_empty(line) )
	{
		ptr += sprintf(ptr, "/>");
		return (ptr-output);
	}
	ptr += sprintf(ptr, ">");

	ptr += sprintf(ptr, "<%scoordinates>", prefix);
	ptr += pointArray_toGML2(line->points, ptr, precision);
	ptr += sprintf(ptr, "</%scoordinates></%sLineString>", prefix, prefix);

	return (ptr-output);
}

static lwvarlena_t *
asgml2_line(const LWLINE *line, const char *srs, int precision, const char *prefix)
{
	size_t size = asgml2_line_size(line, srs, precision, prefix);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml2_line_buf(line, srs, output->data, precision, prefix);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}

static size_t
asgml2_poly_size(const LWPOLY *poly, const char *srs, int precision, const char *prefix)
{
	size_t size;
	uint32_t i;
	size_t prefixlen = strlen(prefix);

	size = lw_size_add_sat(sizeof("<polygon></polygon>"), lw_size_mul_sat(prefixlen, 2));
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if ( lwpoly_is_empty(poly) )
		return size;
	size = lw_size_add_sat(size,
			       lw_size_mul_sat(lw_size_add_sat(sizeof("<outerboundaryis><linearring><coordinates>/"),
							       lw_size_mul_sat(prefixlen, 3)),
					       2));
	size = lw_size_add_sat(
	    size,
	    lw_size_mul_sat(lw_size_mul_sat(lw_size_add_sat(sizeof("<innerboundaryis><linearring><coordinates>/"),
							    lw_size_mul_sat(prefixlen, 3)),
					    2),
			    poly->nrings));

	for (i = 0; i < poly->nrings; i++)
		size = lw_size_add_sat(size, pointArray_GMLsize(poly->rings[i], precision));

	return size;
}

static size_t
asgml2_poly_buf(const LWPOLY *poly, const char *srs, char *output, int precision,
                const char *prefix)
{
	uint32_t i;
	char *ptr=output;

	ptr += sprintf(ptr, "<%sPolygon", prefix);
	if ( srs ) ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	if ( lwpoly_is_empty(poly) )
	{
		ptr += sprintf(ptr, "/>");
		return (ptr-output);
	}
	ptr += sprintf(ptr, ">");
	ptr += sprintf(ptr, "<%souterBoundaryIs><%sLinearRing><%scoordinates>",
	               prefix, prefix, prefix);
	ptr += pointArray_toGML2(poly->rings[0], ptr, precision);
	ptr += sprintf(ptr, "</%scoordinates></%sLinearRing></%souterBoundaryIs>", prefix, prefix, prefix);
	for (i=1; i<poly->nrings; i++)
	{
		ptr += sprintf(ptr, "<%sinnerBoundaryIs><%sLinearRing><%scoordinates>", prefix, prefix, prefix);
		ptr += pointArray_toGML2(poly->rings[i], ptr, precision);
		ptr += sprintf(ptr, "</%scoordinates></%sLinearRing></%sinnerBoundaryIs>", prefix, prefix, prefix);
	}
	ptr += sprintf(ptr, "</%sPolygon>", prefix);

	return (ptr-output);
}

static lwvarlena_t *
asgml2_poly(const LWPOLY *poly, const char *srs, int precision, const char *prefix)
{
	size_t size = asgml2_poly_size(poly, srs, precision, prefix);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml2_poly_buf(poly, srs, output->data, precision, prefix);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}

/*
 * Compute max size required for GML version of this
 * inspected geometry. Will recurse when needed.
 * Don't call this with single-geoms inspected.
 */
static size_t
asgml2_multi_size(const LWCOLLECTION *col, const char *srs, int precision,
                  const char *prefix)
{
	uint32_t i;
	size_t size;
	size_t prefixlen = strlen(prefix);
	LWGEOM *subgeom;

	/* the longest possible multi version */
	size = lw_size_add_sat(sizeof("<MultiLineString></MultiLineString>"), lw_size_mul_sat(prefixlen, 2));

	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));

	for (i = 0; i < col->ngeoms; i++)
	{
		subgeom = col->geoms[i];
		if (subgeom->type == POINTTYPE)
		{
			size = lw_size_add_sat(
			    size, lw_size_mul_sat(lw_size_add_sat(sizeof("<pointMember>/"), prefixlen), 2));
			size = lw_size_add_sat(size, asgml2_point_size((LWPOINT *)subgeom, 0, precision, prefix));
		}
		else if (subgeom->type == LINETYPE)
		{
			size = lw_size_add_sat(
			    size, lw_size_mul_sat(lw_size_add_sat(sizeof("<lineStringMember>/"), prefixlen), 2));
			size = lw_size_add_sat(size, asgml2_line_size((LWLINE *)subgeom, 0, precision, prefix));
		}
		else if (subgeom->type == POLYGONTYPE)
		{
			size = lw_size_add_sat(
			    size, lw_size_mul_sat(lw_size_add_sat(sizeof("<polygonMember>/"), prefixlen), 2));
			size = lw_size_add_sat(size, asgml2_poly_size((LWPOLY *)subgeom, 0, precision, prefix));
		}
	}

	return size;
}

/*
 * Don't call this with single-geoms inspected!
 */
static size_t
asgml2_multi_buf(const LWCOLLECTION *col, const char *srs, char *output,
                 int precision, const char *prefix)
{
	int type = col->type;
	char *ptr, *gmltype;
	uint32_t i;
	LWGEOM *subgeom;

	ptr = output;
	gmltype="";

	if 	(type == MULTIPOINTTYPE)   gmltype = "MultiPoint";
	else if (type == MULTILINETYPE)	   gmltype = "MultiLineString";
	else if (type == MULTIPOLYGONTYPE) gmltype = "MultiPolygon";

	/* Open outmost tag */
	ptr += sprintf(ptr, "<%s%s", prefix, gmltype);
	if ( srs ) ptr += sprintf(ptr, " srsName=\"%s\"", srs);

	if (!col->ngeoms)
	{
		ptr += sprintf(ptr, "/>");
		return (ptr-output);
	}
	ptr += sprintf(ptr, ">");

	for (i=0; i<col->ngeoms; i++)
	{
		subgeom = col->geoms[i];
		if (subgeom->type == POINTTYPE)
		{
			ptr += sprintf(ptr, "<%spointMember>", prefix);
			ptr += asgml2_point_buf((LWPOINT*)subgeom, 0, ptr, precision, prefix);
			ptr += sprintf(ptr, "</%spointMember>", prefix);
		}
		else if (subgeom->type == LINETYPE)
		{
			ptr += sprintf(ptr, "<%slineStringMember>", prefix);
			ptr += asgml2_line_buf((LWLINE*)subgeom, 0, ptr, precision, prefix);
			ptr += sprintf(ptr, "</%slineStringMember>", prefix);
		}
		else if (subgeom->type == POLYGONTYPE)
		{
			ptr += sprintf(ptr, "<%spolygonMember>", prefix);
			ptr += asgml2_poly_buf((LWPOLY*)subgeom, 0, ptr, precision, prefix);
			ptr += sprintf(ptr, "</%spolygonMember>", prefix);
		}
	}

	/* Close outmost tag */
	ptr += sprintf(ptr, "</%s%s>", prefix, gmltype);

	return (ptr-output);
}

/*
 * Don't call this with single-geoms inspected!
 */
static lwvarlena_t *
asgml2_multi(const LWCOLLECTION *col, const char *srs, int precision, const char *prefix)
{
	size_t size = asgml2_multi_size(col, srs, precision, prefix);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml2_multi_buf(col, srs, output->data, precision, prefix);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}


/*
 * Don't call this with single-geoms!
 */
static size_t
asgml2_collection_size(const LWCOLLECTION *col, const char *srs, int precision,
                       const char *prefix)
{
	uint32_t i;
	size_t size;
	size_t prefixlen = strlen(prefix);
	LWGEOM *subgeom;

	size = lw_size_add_sat(sizeof("<MultiGeometry></MultiGeometry>"), lw_size_mul_sat(prefixlen, 2));

	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));

	for (i = 0; i < col->ngeoms; i++)
	{
		subgeom = col->geoms[i];

		size =
		    lw_size_add_sat(size, lw_size_mul_sat(lw_size_add_sat(sizeof("<geometryMember>/"), prefixlen), 2));
		if ( subgeom->type == POINTTYPE)
		{
			size = lw_size_add_sat(size, asgml2_point_size((LWPOINT *)subgeom, 0, precision, prefix));
		}
		else if ( subgeom->type == LINETYPE)
		{
			size = lw_size_add_sat(size, asgml2_line_size((LWLINE *)subgeom, 0, precision, prefix));
		}
		else if ( subgeom->type == POLYGONTYPE)
		{
			size = lw_size_add_sat(size, asgml2_poly_size((LWPOLY *)subgeom, 0, precision, prefix));
		}
		else if (subgeom->type == COLLECTIONTYPE)
		{
			size = lw_size_add_sat(size,
					       asgml2_collection_size((LWCOLLECTION *)subgeom, 0, precision, prefix));
		}
		else if (subgeom->type == MULTIPOINTTYPE || subgeom->type == MULTILINETYPE ||
			 subgeom->type == MULTIPOLYGONTYPE)
		{
			size = lw_size_add_sat(size, asgml2_multi_size((LWCOLLECTION *)subgeom, 0, precision, prefix));
		}
		else
			lwerror("asgml2_collection_size: Unable to process geometry type!");
	}


	return size;
}

/*
 * Don't call this with single-geoms inspected!
 */
static size_t
asgml2_collection_buf(const LWCOLLECTION *col, const char *srs, char *output, int precision, const char *prefix)
{
	char *ptr;
	uint32_t i;
	LWGEOM *subgeom;

	ptr = output;

	/* Open outmost tag */
	ptr += sprintf(ptr, "<%sMultiGeometry", prefix);
	if ( srs ) ptr += sprintf(ptr, " srsName=\"%s\"", srs);

	if (!col->ngeoms)
	{
		ptr += sprintf(ptr, "/>");
		return (ptr-output);
	}
	ptr += sprintf(ptr, ">");

	for (i=0; i<col->ngeoms; i++)
	{
		subgeom = col->geoms[i];

		ptr += sprintf(ptr, "<%sgeometryMember>", prefix);
		if (subgeom->type == POINTTYPE)
		{
			ptr += asgml2_point_buf((LWPOINT*)subgeom, 0, ptr, precision, prefix);
		}
		else if (subgeom->type == LINETYPE)
		{
			ptr += asgml2_line_buf((LWLINE*)subgeom, 0, ptr, precision, prefix);
		}
		else if (subgeom->type == POLYGONTYPE)
		{
			ptr += asgml2_poly_buf((LWPOLY*)subgeom, 0, ptr, precision, prefix);
		}
		else if (subgeom->type == COLLECTIONTYPE)
		{
			ptr += asgml2_collection_buf((LWCOLLECTION *)subgeom, 0, ptr, precision, prefix);
		}
		else if (subgeom->type == MULTIPOINTTYPE || subgeom->type == MULTILINETYPE ||
			 subgeom->type == MULTIPOLYGONTYPE)
		{
			ptr += asgml2_multi_buf((LWCOLLECTION *)subgeom, 0, ptr, precision, prefix);
		}
		else
			lwerror("asgml2_collection_buf: Unable to process geometry type!");
		ptr += sprintf(ptr, "</%sgeometryMember>", prefix);
	}

	/* Close outmost tag */
	ptr += sprintf(ptr, "</%sMultiGeometry>", prefix);

	return (ptr-output);
}

/*
 * Don't call this with single-geoms inspected!
 */
static lwvarlena_t *
asgml2_collection(const LWCOLLECTION *col, const char *srs, int precision, const char *prefix)
{
	size_t size = asgml2_collection_size(col, srs, precision, prefix);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml2_collection_buf(col, srs, output->data, precision, prefix);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}


static size_t
pointArray_toGML2(POINTARRAY *pa, char *output, int precision)
{
	uint32_t i;
	char *ptr;
	char x[OUT_DOUBLE_BUFFER_SIZE];
	char y[OUT_DOUBLE_BUFFER_SIZE];
	char z[OUT_DOUBLE_BUFFER_SIZE];

	ptr = output;

	if ( ! FLAGS_GET_Z(pa->flags) )
	{
		for (i=0; i<pa->npoints; i++)
		{
			const POINT2D *pt;
			pt = getPoint2d_cp(pa, i);

			lwprint_double(pt->x, precision, x);
			lwprint_double(pt->y, precision, y);

			if ( i ) ptr += sprintf(ptr, " ");
			ptr += sprintf(ptr, "%s,%s", x, y);
		}
	}
	else
	{
		for (i=0; i<pa->npoints; i++)
		{
			const POINT3D *pt = getPoint3d_cp(pa, i);
			lwprint_double(pt->x, precision, x);
			lwprint_double(pt->y, precision, y);
			lwprint_double(pt->z, precision, z);

			if ( i ) ptr += sprintf(ptr, " ");
			ptr += sprintf(ptr, "%s,%s,%s", x, y, z);
		}
	}

	return ptr-output;
}


/*
 * VERSION GML 3.1.1
 */


/* takes a GEOMETRY and returns a GML representation */
extern lwvarlena_t *
lwgeom_to_gml3(const LWGEOM *geom, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	int type = geom->type;

	/* Return null for empty (#1377) */
	if ( lwgeom_is_empty(geom) )
		return NULL;

	precision = gml_clamp_precision(precision);

	switch (type)
	{
	case POINTTYPE:
		return asgml3_point((LWPOINT*)geom, srs, precision, opts, prefix, id);

	case LINETYPE:
		return asgml3_line((LWLINE*)geom, srs, precision, opts, prefix, id);

	case CIRCSTRINGTYPE:
		return asgml3_circstring((LWCIRCSTRING*)geom, srs, precision, opts, prefix, id );

	case POLYGONTYPE:
		return asgml3_poly((LWPOLY*)geom, srs, precision, opts, 0, prefix, id);

	case CURVEPOLYTYPE:
		return asgml3_curvepoly((LWCURVEPOLY*)geom, srs, precision, opts, prefix, id);

	case TRIANGLETYPE:
		return asgml3_triangle((LWTRIANGLE*)geom, srs, precision, opts, prefix, id);

	case MULTIPOINTTYPE:
	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
		return asgml3_multi((LWCOLLECTION*)geom, srs, precision, opts, prefix, id);

	case POLYHEDRALSURFACETYPE:
		return asgml3_psurface((LWPSURFACE*)geom, srs, precision, opts, prefix, id);

	case TINTYPE:
		return asgml3_tin((LWTIN*)geom, srs, precision, opts, prefix, id);

	case COLLECTIONTYPE:
		return asgml3_collection((LWCOLLECTION*)geom, srs, precision, opts, prefix, id);

	case COMPOUNDTYPE:
		return asgml3_compound( (LWCOMPOUND*)geom, srs, precision, opts, prefix, id );

	case MULTICURVETYPE:
		return asgml3_multicurve( (LWMCURVE*)geom, srs, precision, opts, prefix, id );

	case MULTISURFACETYPE:
		return asgml3_multisurface( (LWMSURFACE*)geom, srs, precision, opts, prefix, id );

	default:
		lwerror("lwgeom_to_gml3: '%s' geometry type not supported", lwtype_name(type));
		return NULL;
	}
}

static size_t
asgml3_point_size(const LWPOINT *point, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size;
	size_t prefixlen = strlen(prefix);

	size = pointArray_GMLsize(point->point, precision);
	size = lw_size_add_sat(
	    size, lw_size_mul_sat(lw_size_add_sat(sizeof("<point><pos>/"), lw_size_mul_sat(prefixlen, 2)), 2));
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (id)
		size = lw_size_add_sat(size, lw_size_add_sat(lw_size_add_sat(strlen(id), prefixlen), sizeof(" id=..")));
	if (IS_DIMS(opts))
		size = lw_size_add_sat(size, sizeof(" srsDimension='x'"));
	return size;
}

static size_t
asgml3_point_buf(const LWPOINT *point, const char *srs, char *output, int precision, int opts, const char *prefix, const char *id)
{
	char *ptr = output;
	int dimension=2;

	if (FLAGS_GET_Z(point->flags)) dimension = 3;

	ptr += sprintf(ptr, "<%sPoint", prefix);
	if ( srs ) ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	if ( id )  ptr += sprintf(ptr, " %sid=\"%s\"", prefix, id);
	if ( lwpoint_is_empty(point) )
	{
		ptr += sprintf(ptr, "/>");
		return (ptr-output);
	}

	ptr += sprintf(ptr, ">");
	if (IS_DIMS(opts)) ptr += sprintf(ptr, "<%spos srsDimension=\"%d\">", prefix, dimension);
	else         ptr += sprintf(ptr, "<%spos>", prefix);
	ptr += pointArray_toGML3(point->point, ptr, precision, opts);
	ptr += sprintf(ptr, "</%spos></%sPoint>", prefix, prefix);

	return (ptr-output);
}

static lwvarlena_t *
asgml3_point(const LWPOINT *point, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size = asgml3_point_size(point, srs, precision, opts, prefix, id);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml3_point_buf(point, srs, output->data, precision, opts, prefix, id);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}


static size_t
asgml3_line_size(const LWLINE *line, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size;
	size_t prefixlen = strlen(prefix);

	size = pointArray_GMLsize(line->points, precision);
	if ( opts & LW_GML_SHORTLINE )
	{
		size = lw_size_add_sat(
		    size,
		    lw_size_mul_sat(lw_size_add_sat(sizeof("<LineString><posList>/"), lw_size_mul_sat(prefixlen, 2)),
				    2));
	}
	else
	{
		size = lw_size_add_sat(
		    size,
		    lw_size_mul_sat(lw_size_add_sat(sizeof("<Curve><segments><LineStringSegment><posList>/"),
						    lw_size_mul_sat(prefixlen, 4)),
				    2));
	}
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (id)
		size = lw_size_add_sat(size, lw_size_add_sat(lw_size_add_sat(strlen(id), prefixlen), sizeof(" id=..")));
	if (IS_DIMS(opts))
		size = lw_size_add_sat(size, sizeof(" srsDimension='x'"));
	return size;
}

static size_t
asgml3_line_buf(const LWLINE *line, const char *srs, char *output, int precision, int opts, const char *prefix, const char *id)
{
	char *ptr=output;
	int dimension=2;
	int shortline = ( opts & LW_GML_SHORTLINE );

	if (FLAGS_GET_Z(line->flags)) dimension = 3;

	if ( shortline )
	{
		ptr += sprintf(ptr, "<%sLineString", prefix);
	}
	else
	{
		ptr += sprintf(ptr, "<%sCurve", prefix);
	}

	if (srs) ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	if (id)  ptr += sprintf(ptr, " %sid=\"%s\"", prefix, id);

	if ( lwline_is_empty(line) )
	{
		ptr += sprintf(ptr, "/>");
		return (ptr-output);
	}
	ptr += sprintf(ptr, ">");

	if ( ! shortline )
	{
		ptr += sprintf(ptr, "<%ssegments>", prefix);
		ptr += sprintf(ptr, "<%sLineStringSegment>", prefix);
	}

	if (IS_DIMS(opts))
	{
		ptr += sprintf(ptr, "<%sposList srsDimension=\"%d\">",
		               prefix, dimension);
	}
	else
	{
		ptr += sprintf(ptr, "<%sposList>", prefix);
	}

	ptr += pointArray_toGML3(line->points, ptr, precision, opts);

	ptr += sprintf(ptr, "</%sposList>", prefix);

	if ( shortline )
	{
		ptr += sprintf(ptr, "</%sLineString>", prefix);
	}
	else
	{
		ptr += sprintf(ptr, "</%sLineStringSegment>", prefix);
		ptr += sprintf(ptr, "</%ssegments>", prefix);
		ptr += sprintf(ptr, "</%sCurve>", prefix);
	}

	return (ptr-output);
}

static lwvarlena_t *
asgml3_line(const LWLINE *line, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size = asgml3_line_size(line, srs, precision, opts, prefix, id);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml3_line_buf(line, srs, output->data, precision, opts, prefix, id);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}


static size_t
asgml3_circstring_size(const LWCIRCSTRING *circ, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size = pointArray_GMLsize(circ->points, precision);
	size_t prefixlen = strlen(prefix);
	size = lw_size_add_sat(
	    size, lw_size_mul_sat(lw_size_add_sat(sizeof("<Curve><segments>/"), lw_size_mul_sat(prefixlen, 2)), 2));
	size = lw_size_add_sat(
	    size, lw_size_mul_sat(lw_size_add_sat(sizeof("<ArcString><posList>/"), lw_size_mul_sat(prefixlen, 2)), 2));
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (id)
		size = lw_size_add_sat(size, lw_size_add_sat(lw_size_add_sat(strlen(id), prefixlen), sizeof(" id=..")));
	if (IS_DIMS(opts))
		size = lw_size_add_sat(size, sizeof(" srsDimension='x'"));
	return size;
}

static size_t
asgml3_circstring_buf(const LWCIRCSTRING *circ, const char *srs, char *output, int precision, int opts, const char *prefix, const char *id)
{
	char* ptr = output;
	int dimension=2;

	if (FLAGS_GET_Z(circ->flags))
	{
		dimension = 3;
	}

	ptr += sprintf(ptr, "<%sCurve", prefix);
	if (srs)
	{
		ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	}
	if (id)
	{
		ptr += sprintf(ptr, " %sid=\"%s\"", prefix, id);
	}
	ptr += sprintf(ptr, ">");
	ptr += sprintf(ptr, "<%ssegments>", prefix);
	ptr += sprintf(ptr, "<%sArcString>", prefix);
	ptr += sprintf(ptr, "<%sposList", prefix);

	if (IS_DIMS(opts))
	{
		ptr += sprintf(ptr, " srsDimension=\"%d\"", dimension);
	}
	ptr += sprintf(ptr, ">");

	ptr += pointArray_toGML3(circ->points, ptr, precision, opts);
	ptr += sprintf(ptr, "</%sposList>", prefix);
	ptr += sprintf(ptr, "</%sArcString>", prefix);
	ptr += sprintf(ptr, "</%ssegments>", prefix);
	ptr += sprintf(ptr, "</%sCurve>", prefix);
	return (ptr-output);
}

static lwvarlena_t *
asgml3_circstring(const LWCIRCSTRING *circ,
		  const char *srs,
		  int precision,
		  int opts,
		  const char *prefix,
		  const char *id)
{
	size_t size = asgml3_circstring_size(circ, srs, precision, opts, prefix, id);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml3_circstring_buf(circ, srs, output->data, precision, opts, prefix, id);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}


static size_t
asgml3_poly_size(const LWPOLY *poly, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size;
	size_t prefixlen = strlen(prefix);
	uint32_t i;

	size = lw_size_add_sat(sizeof("<PolygonPatch></PolygonPatch>"), lw_size_mul_sat(prefixlen, 2));
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (id)
		size = lw_size_add_sat(size, lw_size_add_sat(lw_size_add_sat(strlen(id), prefixlen), sizeof(" id=..")));
	if (lwpoly_is_empty(poly))
		return size;

	size = lw_size_add_sat(
	    size,
	    lw_size_mul_sat(lw_size_add_sat(sizeof("<exterior><LinearRing>//"), lw_size_mul_sat(prefixlen, 2)), 2));
	size = lw_size_add_sat(
	    size,
	    lw_size_mul_sat(
		lw_size_mul_sat(lw_size_add_sat(sizeof("<interior><LinearRing>//"), lw_size_mul_sat(prefixlen, 2)), 2),
		poly->nrings - 1));
	size = lw_size_add_sat(
	    size,
	    lw_size_mul_sat(lw_size_add_sat(sizeof("<posList></posList>"), lw_size_mul_sat(prefixlen, 2)),
			    poly->nrings));
	if (IS_DIMS(opts))
		size = lw_size_add_sat(size, lw_size_mul_sat(sizeof(" srsDimension='x'"), poly->nrings));

	for (i = 0; i < poly->nrings; i++)
		size = lw_size_add_sat(size, pointArray_GMLsize(poly->rings[i], precision));

	return size;
}

static size_t
asgml3_poly_buf(const LWPOLY *poly, const char *srs, char *output, int precision, int opts, int is_patch, const char *prefix, const char *id)
{
	uint32_t i;
	char *ptr=output;
	int dimension=2;

	if (FLAGS_GET_Z(poly->flags)) dimension = 3;
	if (is_patch)
	{
		ptr += sprintf(ptr, "<%sPolygonPatch", prefix);

	}
	else
	{
		ptr += sprintf(ptr, "<%sPolygon", prefix);
	}

	if (srs) ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	if (id)  ptr += sprintf(ptr, " %sid=\"%s\"", prefix, id);

	if ( lwpoly_is_empty(poly) )
	{
		ptr += sprintf(ptr, "/>");
		return (ptr-output);
	}
	ptr += sprintf(ptr, ">");

	ptr += sprintf(ptr, "<%sexterior><%sLinearRing>", prefix, prefix);
	if (IS_DIMS(opts)) ptr += sprintf(ptr, "<%sposList srsDimension=\"%d\">", prefix, dimension);
	else         ptr += sprintf(ptr, "<%sposList>", prefix);

	ptr += pointArray_toGML3(poly->rings[0], ptr, precision, opts);
	ptr += sprintf(ptr, "</%sposList></%sLinearRing></%sexterior>",
	               prefix, prefix, prefix);
	for (i=1; i<poly->nrings; i++)
	{
		ptr += sprintf(ptr, "<%sinterior><%sLinearRing>", prefix, prefix);
		if (IS_DIMS(opts)) ptr += sprintf(ptr, "<%sposList srsDimension=\"%d\">", prefix, dimension);
		else         ptr += sprintf(ptr, "<%sposList>", prefix);
		ptr += pointArray_toGML3(poly->rings[i], ptr, precision, opts);
		ptr += sprintf(ptr, "</%sposList></%sLinearRing></%sinterior>",
		               prefix, prefix, prefix);
	}
	if (is_patch) ptr += sprintf(ptr, "</%sPolygonPatch>", prefix);
	else ptr += sprintf(ptr, "</%sPolygon>", prefix);

	return (ptr-output);
}

static lwvarlena_t *
asgml3_poly(const LWPOLY *poly,
	    const char *srs,
	    int precision,
	    int opts,
	    int is_patch,
	    const char *prefix,
	    const char *id)
{
	size_t size = asgml3_poly_size(poly, srs, precision, opts, prefix, id);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml3_poly_buf(poly, srs, output->data, precision, opts, is_patch, prefix, id);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}

static size_t
asgml3_compound_size(const LWCOMPOUND *col, const char *srs, int precision, int opts, const char *prefix, const char *id )
{
	uint32_t i;
	size_t size;
	LWGEOM *subgeom;
	size_t prefixlen = strlen(prefix);

	size = lw_size_add_sat(sizeof("<Curve></Curve>"), lw_size_mul_sat(prefixlen, 2));

	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (id)
		size = lw_size_add_sat(size, lw_size_add_sat(lw_size_add_sat(strlen(id), prefixlen), sizeof(" id=..")));

	size = lw_size_add_sat(size, lw_size_add_sat(sizeof("<segments></segments>"), lw_size_mul_sat(prefixlen, 2)));

	for (i = 0; i < col->ngeoms; ++i)
	{
		subgeom = col->geoms[i];
		if ( subgeom->type == LINETYPE )
		{
			size = lw_size_add_sat(size,
					       lw_size_add_sat(sizeof("<LineStringSegment></LineStringSegment"),
							       lw_size_mul_sat(prefixlen, 2)));
			size = lw_size_add_sat(
			    size, lw_size_add_sat(sizeof("<posList></posList"), lw_size_mul_sat(prefixlen, 2)));
			size = lw_size_add_sat(size, pointArray_GMLsize(((LWLINE *)subgeom)->points, precision));
		}
		else if( subgeom->type == CIRCSTRINGTYPE )
		{
			size = lw_size_add_sat(size,
					       lw_size_add_sat(sizeof("<ArcString><posList></ArcString></posList>"),
							       lw_size_mul_sat(prefixlen, 4)));
			size = lw_size_add_sat(size, pointArray_GMLsize(((LWCIRCSTRING *)subgeom)->points, precision));
		}
		else
		{
			continue;
		}
		if (IS_DIMS(opts))
		{
			size = lw_size_add_sat(size, sizeof(" srsDimension='x'"));
		}
	}
	return size;
}

static size_t
asgml3_compound_buf(const LWCOMPOUND *col, const char *srs, char *output, int precision, int opts, const char *prefix, const char *id)
{
	LWGEOM *subgeom;
	uint32_t i;
	char* ptr = output;
	int dimension=2;

	if (FLAGS_GET_Z(col->flags))
	{
		dimension = 3;
	}

	ptr += sprintf( ptr, "<%sCurve", prefix );
	if (srs)
	{
		ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	}
	if (id)
	{
		ptr += sprintf(ptr, " %sid=\"%s\"", prefix, id );
	}
	ptr += sprintf( ptr, ">" );
	ptr += sprintf( ptr, "<%ssegments>", prefix );

	for( i = 0; i < col->ngeoms; ++i )
	{
		subgeom = col->geoms[i];
		if( subgeom->type != LINETYPE && subgeom->type != CIRCSTRINGTYPE )
		{
			continue;
		}

		if ( subgeom->type == LINETYPE )
		{
			ptr += sprintf( ptr, "<%sLineStringSegment><%sposList", prefix, prefix );
			if (IS_DIMS(opts))
			{
				ptr += sprintf(ptr, " srsDimension=\"%d\"", dimension);
			}
			ptr += sprintf(ptr, ">");
			ptr += pointArray_toGML3(((LWCIRCSTRING*)subgeom)->points, ptr, precision, opts);
			ptr += sprintf( ptr, "</%sposList></%sLineStringSegment>", prefix, prefix );
		}
		else if( subgeom->type == CIRCSTRINGTYPE )
		{
			ptr += sprintf( ptr, "<%sArcString><%sposList" , prefix, prefix );
			if (IS_DIMS(opts))
			{
				ptr += sprintf(ptr, " srsDimension=\"%d\"", dimension);
			}
			ptr += sprintf(ptr, ">");
			ptr += pointArray_toGML3(((LWLINE*)subgeom)->points, ptr, precision, opts);
			ptr += sprintf( ptr, "</%sposList></%sArcString>", prefix, prefix );
		}
	}

	ptr += sprintf( ptr, "</%ssegments>", prefix );
	ptr += sprintf( ptr, "</%sCurve>", prefix );
	return ( ptr - output );
}

static lwvarlena_t *
asgml3_compound(const LWCOMPOUND *col, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size = asgml3_compound_size(col, srs, precision, opts, prefix, id);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml3_compound_buf(col, srs, output->data, precision, opts, prefix, id);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}

static size_t asgml3_curvepoly_size(const LWCURVEPOLY* poly, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t prefixlen = strlen(prefix);
	LWGEOM* subgeom;
	size_t size = lw_size_add_sat(sizeof("<Polygon></Polygon"), lw_size_mul_sat(prefixlen, 2));
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (id)
		size = lw_size_add_sat(size, lw_size_add_sat(lw_size_add_sat(strlen(id), prefixlen), sizeof(" id=..")));
	uint32_t i;

	for( i = 0; i < poly->nrings; ++i )
	{
		if( i == 0 )
		{
			size = lw_size_add_sat(
			    size, lw_size_add_sat(sizeof("<exterior></exterior>"), lw_size_mul_sat(prefixlen, 2)));
		}
		else
		{
			size = lw_size_add_sat(
			    size, lw_size_add_sat(sizeof("<interior></interior>"), lw_size_mul_sat(prefixlen, 2)));
		}
		subgeom = poly->rings[i];

		if ( subgeom->type == LINETYPE )
		{
			size = lw_size_add_sat(
			    size, lw_size_add_sat(sizeof("<LinearRing></LinearRing>"), lw_size_mul_sat(prefixlen, 2)));
			size = lw_size_add_sat(
			    size, lw_size_add_sat(sizeof("<posList></posList"), lw_size_mul_sat(prefixlen, 2)));
			if (IS_DIMS(opts))
			{
				size = lw_size_add_sat(size, sizeof(" srsDimension='x'"));
			}
			size = lw_size_add_sat(size, pointArray_GMLsize(((LWLINE *)subgeom)->points, precision));
		}
		else if( subgeom->type == CIRCSTRINGTYPE )
		{
			size = lw_size_add_sat(size,
					       lw_size_add_sat(sizeof("<Ring></Ring>"), lw_size_mul_sat(prefixlen, 2)));
			size = lw_size_add_sat(
			    size,
			    lw_size_add_sat(sizeof("<CurveMember></CurveMember>"), lw_size_mul_sat(prefixlen, 2)));
			size = lw_size_add_sat(
			    size, asgml3_circstring_size((LWCIRCSTRING *)subgeom, srs, precision, opts, prefix, id));
		}
		else if( subgeom->type == COMPOUNDTYPE )
		{
			size = lw_size_add_sat(size,
					       lw_size_add_sat(sizeof("<Ring></Ring>"), lw_size_mul_sat(prefixlen, 2)));
			size = lw_size_add_sat(
			    size,
			    lw_size_add_sat(sizeof("<curveMember></curveMember>"), lw_size_mul_sat(prefixlen, 2)));
			size = lw_size_add_sat(
			    size, asgml3_compound_size((LWCOMPOUND *)subgeom, srs, precision, opts, prefix, id));
		}
	}
	return size;
}

static size_t asgml3_curvepoly_buf(const LWCURVEPOLY* poly, const char *srs, char *output, int precision, int opts, const char *prefix, const char *id)
{
	uint32_t i;
	LWGEOM* subgeom;
	char *ptr=output;
	int dimension=2;

	if (FLAGS_GET_Z(poly->flags))
	{
		dimension = 3;
	}

	ptr += sprintf( ptr, "<%sPolygon", prefix );
	if (srs)
	{
		ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	}
	if (id)
	{
		ptr += sprintf(ptr, " %sid=\"%s\"", prefix, id );
	}
	ptr += sprintf(ptr, ">");

	for( i = 0; i < poly->nrings; ++i )
	{
		if( i == 0 )
		{
			ptr += sprintf( ptr, "<%sexterior>", prefix);
		}
		else
		{
			ptr += sprintf( ptr, "<%sinterior>", prefix);
		}

		subgeom = poly->rings[i];
		if ( subgeom->type == LINETYPE )
		{
			ptr += sprintf( ptr, "<%sLinearRing>", prefix );
			ptr += sprintf( ptr, "<%sposList", prefix );
			if (IS_DIMS(opts))
			{
				ptr += sprintf(ptr, " srsDimension=\"%d\"", dimension);
			}
			ptr += sprintf( ptr, ">" );
			ptr += pointArray_toGML3(((LWLINE*)subgeom)->points, ptr, precision, opts);
			ptr += sprintf( ptr, "</%sposList>", prefix );
			ptr += sprintf( ptr, "</%sLinearRing>", prefix );
		}
		else if( subgeom->type == CIRCSTRINGTYPE )
		{
			ptr += sprintf( ptr, "<%sRing>", prefix );
			ptr += sprintf( ptr, "<%scurveMember>", prefix );
			ptr += asgml3_circstring_buf( (LWCIRCSTRING*)subgeom, srs, ptr, precision, opts, prefix, id );
			ptr += sprintf( ptr, "</%scurveMember>", prefix );
			ptr += sprintf( ptr, "</%sRing>", prefix );
		}
		else if( subgeom->type == COMPOUNDTYPE )
		{
			ptr += sprintf( ptr, "<%sRing>", prefix );
			ptr += sprintf( ptr, "<%scurveMember>", prefix );
			ptr += asgml3_compound_buf( (LWCOMPOUND*)subgeom, srs, ptr, precision, opts, prefix, id );
			ptr += sprintf( ptr, "</%scurveMember>", prefix );
			ptr += sprintf( ptr, "</%sRing>", prefix );
		}

		if( i == 0 )
		{
			ptr += sprintf( ptr, "</%sexterior>", prefix);
		}
		else
		{
			ptr += sprintf( ptr, "</%sinterior>", prefix);
		}
	}

	ptr += sprintf( ptr, "</%sPolygon>", prefix );
	return (ptr - output);
}

static lwvarlena_t *
asgml3_curvepoly(const LWCURVEPOLY *poly, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size = asgml3_curvepoly_size(poly, srs, precision, opts, prefix, id);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml3_curvepoly_buf(poly, srs, output->data, precision, opts, prefix, id);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}


static size_t
asgml3_triangle_size(const LWTRIANGLE *triangle, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size;
	size_t prefixlen = strlen(prefix);

	size = lw_size_mul_sat(
	    lw_size_add_sat(sizeof("<Triangle><exterior><LinearRing>///"), lw_size_mul_sat(prefixlen, 3)), 2);
	size = lw_size_add_sat(size, lw_size_add_sat(sizeof("<posList></posList>"), lw_size_mul_sat(prefixlen, 2)));
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (id)
		size = lw_size_add_sat(size, lw_size_add_sat(lw_size_add_sat(prefixlen, strlen(id)), sizeof(" id=..")));
	if (IS_DIMS(opts))
		size = lw_size_add_sat(size, sizeof(" srsDimension='x'"));

	size = lw_size_add_sat(size, pointArray_GMLsize(triangle->points, precision));

	return size;
}

static size_t
asgml3_triangle_buf(const LWTRIANGLE *triangle, const char *srs, char *output, int precision, int opts, const char *prefix, const char *id)
{
	char *ptr=output;
	int dimension=2;

	if (FLAGS_GET_Z(triangle->flags)) dimension = 3;
	ptr += sprintf(ptr, "<%sTriangle", prefix);
	if (srs) ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	if (id)  ptr += sprintf(ptr, " %sid=\"%s\"", prefix, id);
	ptr += sprintf(ptr, ">");

	ptr += sprintf(ptr, "<%sexterior><%sLinearRing>", prefix, prefix);
	if (IS_DIMS(opts)) ptr += sprintf(ptr, "<%sposList srsDimension=\"%d\">", prefix, dimension);
	else         ptr += sprintf(ptr, "<%sposList>", prefix);

	ptr += pointArray_toGML3(triangle->points, ptr, precision, opts);
	ptr += sprintf(ptr, "</%sposList></%sLinearRing></%sexterior>",
	               prefix, prefix, prefix);

	ptr += sprintf(ptr, "</%sTriangle>", prefix);

	return (ptr-output);
}

static lwvarlena_t *
asgml3_triangle(const LWTRIANGLE *triangle,
		const char *srs,
		int precision,
		int opts,
		const char *prefix,
		const char *id)
{
	size_t size = asgml3_triangle_size(triangle, srs, precision, opts, prefix, id);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml3_triangle_buf(triangle, srs, output->data, precision, opts, prefix, id);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}


/*
 * Compute max size required for GML version of this
 * inspected geometry. Will recurse when needed.
 * Don't call this with single-geoms inspected.
 */
static size_t
asgml3_multi_size(const LWCOLLECTION *col, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	uint32_t i;
	size_t size;
	size_t prefixlen = strlen(prefix);
	LWGEOM *subgeom;

	/* the longest possible multi version */
	size = lw_size_add_sat(sizeof("<MultiLineString></MultiLineString>"), lw_size_mul_sat(prefixlen, 2));

	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (id)
		size = lw_size_add_sat(size, lw_size_add_sat(lw_size_add_sat(strlen(id), prefixlen), sizeof(" id=..")));

	for (i = 0; i < col->ngeoms; i++)
	{
		subgeom = col->geoms[i];
		if (subgeom->type == POINTTYPE)
		{
			size = lw_size_add_sat(
			    size, lw_size_mul_sat(lw_size_add_sat(sizeof("<pointMember>/"), prefixlen), 2));
			size = lw_size_add_sat(size,
					       asgml3_point_size((LWPOINT *)subgeom, 0, precision, opts, prefix, id));
		}
		else if (subgeom->type == LINETYPE)
		{
			size = lw_size_add_sat(
			    size, lw_size_mul_sat(lw_size_add_sat(sizeof("<curveMember>/"), prefixlen), 2));
			size =
			    lw_size_add_sat(size, asgml3_line_size((LWLINE *)subgeom, 0, precision, opts, prefix, id));
		}
		else if (subgeom->type == POLYGONTYPE)
		{
			size = lw_size_add_sat(
			    size, lw_size_mul_sat(lw_size_add_sat(sizeof("<surfaceMember>/"), prefixlen), 2));
			size =
			    lw_size_add_sat(size, asgml3_poly_size((LWPOLY *)subgeom, 0, precision, opts, prefix, id));
		}
	}

	return size;
}

/*
 * Don't call this with single-geoms inspected!
 */
static size_t
asgml3_multi_buf(const LWCOLLECTION *col, const char *srs, char *output, int precision, int opts, const char *prefix, const char *id)
{
	int type = col->type;
	char *ptr, *gmltype;
	uint32_t i;
	LWGEOM *subgeom;

	ptr = output;
	gmltype="";

	if 	(type == MULTIPOINTTYPE)   gmltype = "MultiPoint";
	else if (type == MULTILINETYPE)    gmltype = "MultiCurve";
	else if (type == MULTIPOLYGONTYPE) gmltype = "MultiSurface";

	/* Open outmost tag */
	ptr += sprintf(ptr, "<%s%s", prefix, gmltype);
	if (srs) ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	if (id)  ptr += sprintf(ptr, " %sid=\"%s\"", prefix, id);

	if (!col->ngeoms)
	{
		ptr += sprintf(ptr, "/>");
		return (ptr-output);
	}
	ptr += sprintf(ptr, ">");

	for (i=0; i<col->ngeoms; i++)
	{
		subgeom = col->geoms[i];
		if (subgeom->type == POINTTYPE)
		{
			ptr += sprintf(ptr, "<%spointMember>", prefix);
			ptr += asgml3_point_buf((LWPOINT*)subgeom, 0, ptr, precision, opts, prefix, id);
			ptr += sprintf(ptr, "</%spointMember>", prefix);
		}
		else if (subgeom->type == LINETYPE)
		{
			ptr += sprintf(ptr, "<%scurveMember>", prefix);
			ptr += asgml3_line_buf((LWLINE*)subgeom, 0, ptr, precision, opts, prefix, id);
			ptr += sprintf(ptr, "</%scurveMember>", prefix);
		}
		else if (subgeom->type == POLYGONTYPE)
		{
			ptr += sprintf(ptr, "<%ssurfaceMember>", prefix);
			ptr += asgml3_poly_buf((LWPOLY*)subgeom, 0, ptr, precision, opts, 0, prefix, id);
			ptr += sprintf(ptr, "</%ssurfaceMember>", prefix);
		}
	}

	/* Close outmost tag */
	ptr += sprintf(ptr, "</%s%s>", prefix, gmltype);

	return (ptr-output);
}

/*
 * Don't call this with single-geoms inspected!
 */
static lwvarlena_t *
asgml3_multi(const LWCOLLECTION *col, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size = asgml3_multi_size(col, srs, precision, opts, prefix, id);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml3_multi_buf(col, srs, output->data, precision, opts, prefix, id);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}


static size_t
asgml3_psurface_size(const LWPSURFACE *psur, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	uint32_t i;
	size_t size;
	size_t prefixlen = strlen(prefix);

	size = lw_size_mul_sat(
	    lw_size_add_sat(sizeof("<PolyhedralSurface><polygonPatches>/"), lw_size_mul_sat(prefixlen, 2)), 2);
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (id)
		size = lw_size_add_sat(size, lw_size_add_sat(lw_size_add_sat(strlen(id), prefixlen), sizeof(" id=..")));

	for (i = 0; i < psur->ngeoms; i++)
	{
		size = lw_size_add_sat(size, asgml3_poly_size(psur->geoms[i], 0, precision, opts, prefix, id));
	}

	return size;
}


/*
 * Don't call this with single-geoms inspected!
 */
static size_t
asgml3_psurface_buf(const LWPSURFACE *psur, const char *srs, char *output, int precision, int opts, const char *prefix, const char *id)
{
	char *ptr;
	uint32_t i;

	ptr = output;

	/* Open outmost tag */
	ptr += sprintf(ptr, "<%sPolyhedralSurface", prefix);
	if (srs) ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	if (id)  ptr += sprintf(ptr, " %sid=\"%s\"", prefix, id);
	ptr += sprintf(ptr, "><%spolygonPatches>", prefix);

	for (i=0; i<psur->ngeoms; i++)
	{
		ptr += asgml3_poly_buf(psur->geoms[i], 0, ptr, precision, opts, 1, prefix, id);
	}

	/* Close outmost tag */
	ptr += sprintf(ptr, "</%spolygonPatches></%sPolyhedralSurface>",
	               prefix, prefix);

	return (ptr-output);
}

/*
 * Don't call this with single-geoms inspected!
 */
static lwvarlena_t *
asgml3_psurface(const LWPSURFACE *psur, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size = asgml3_psurface_size(psur, srs, precision, opts, prefix, id);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml3_psurface_buf(psur, srs, output->data, precision, opts, prefix, id);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}


static size_t
asgml3_tin_size(const LWTIN *tin, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	uint32_t i;
	size_t size;
	size_t prefixlen = strlen(prefix);

	size = lw_size_mul_sat(lw_size_add_sat(sizeof("<Tin><trianglePatches>/"), lw_size_mul_sat(prefixlen, 2)), 2);
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (id)
		size = lw_size_add_sat(size, lw_size_add_sat(lw_size_add_sat(strlen(id), prefixlen), sizeof(" id=..")));

	for (i = 0; i < tin->ngeoms; i++)
	{
		size = lw_size_add_sat(size, asgml3_triangle_size(tin->geoms[i], 0, precision, opts, prefix, id));
	}

	return size;
}


/*
 * Don't call this with single-geoms inspected!
 */
static size_t
asgml3_tin_buf(const LWTIN *tin, const char *srs, char *output, int precision, int opts, const char *prefix, const char *id)
{
	char *ptr;
	uint32_t i;

	ptr = output;

	/* Open outmost tag */
	ptr += sprintf(ptr, "<%sTin", prefix);
	if (srs) ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	if (id)  ptr += sprintf(ptr, " %sid=\"%s\"", prefix, id);
	else	 ptr += sprintf(ptr, "><%strianglePatches>", prefix);

	for (i=0; i<tin->ngeoms; i++)
	{
		ptr += asgml3_triangle_buf(tin->geoms[i], 0, ptr, precision,
		                           opts, prefix, id);
	}

	/* Close outmost tag */
	ptr += sprintf(ptr, "</%strianglePatches></%sTin>", prefix, prefix);

	return (ptr-output);
}

/*
 * Don't call this with single-geoms inspected!
 */
static lwvarlena_t *
asgml3_tin(const LWTIN *tin, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size = asgml3_tin_size(tin, srs, precision, opts, prefix, id);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml3_tin_buf(tin, srs, output->data, precision, opts, prefix, id);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}

static size_t
asgml3_collection_size(const LWCOLLECTION *col, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	uint32_t i;
	size_t size;
	size_t prefixlen = strlen(prefix);
	LWGEOM *subgeom;

	size = lw_size_add_sat(sizeof("<MultiGeometry></MultiGeometry>"), lw_size_mul_sat(prefixlen, 2));

	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (id)
		size = lw_size_add_sat(size, lw_size_add_sat(lw_size_add_sat(strlen(id), prefixlen), sizeof(" id=..")));

	for (i = 0; i < col->ngeoms; i++)
	{
		subgeom = col->geoms[i];
		size =
		    lw_size_add_sat(size, lw_size_mul_sat(lw_size_add_sat(sizeof("<geometryMember>/"), prefixlen), 2));
		if ( subgeom->type == POINTTYPE )
		{
			size = lw_size_add_sat(size,
					       asgml3_point_size((LWPOINT *)subgeom, 0, precision, opts, prefix, id));
		}
		else if ( subgeom->type == LINETYPE )
		{
			size =
			    lw_size_add_sat(size, asgml3_line_size((LWLINE *)subgeom, 0, precision, opts, prefix, id));
		}
		else if ( subgeom->type == POLYGONTYPE )
		{
			size =
			    lw_size_add_sat(size, asgml3_poly_size((LWPOLY *)subgeom, 0, precision, opts, prefix, id));
		}
		else if (subgeom->type == COLLECTIONTYPE)
		{
			size = lw_size_add_sat(
			    size, asgml3_collection_size((LWCOLLECTION *)subgeom, 0, precision, opts, prefix, id));
		}
		else if (subgeom->type == MULTIPOINTTYPE || subgeom->type == MULTILINETYPE ||
			 subgeom->type == MULTIPOLYGONTYPE)
		{
			size = lw_size_add_sat(
			    size, asgml3_multi_size((LWCOLLECTION *)subgeom, 0, precision, opts, prefix, id));
		}
		else
			lwerror("asgml3_collection_size: unknown geometry type");
	}

	return size;
}

static size_t
asgml3_collection_buf(const LWCOLLECTION *col, const char *srs, char *output, int precision, int opts, const char *prefix, const char *id)
{
	char *ptr;
	uint32_t i;
	LWGEOM *subgeom;

	ptr = output;

	/* Open outmost tag */
	ptr += sprintf(ptr, "<%sMultiGeometry", prefix);
	if (srs) ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	if (id)  ptr += sprintf(ptr, " %sid=\"%s\"", prefix, id);

	if (!col->ngeoms)
	{
		ptr += sprintf(ptr, "/>");
		return (ptr-output);
	}
	ptr += sprintf(ptr, ">");

	for (i=0; i<col->ngeoms; i++)
	{
		subgeom = col->geoms[i];
		ptr += sprintf(ptr, "<%sgeometryMember>", prefix);
		if ( subgeom->type == POINTTYPE )
		{
			ptr += asgml3_point_buf((LWPOINT*)subgeom, 0, ptr, precision, opts, prefix, id);
		}
		else if ( subgeom->type == LINETYPE )
		{
			ptr += asgml3_line_buf((LWLINE*)subgeom, 0, ptr, precision, opts, prefix, id);
		}
		else if ( subgeom->type == POLYGONTYPE )
		{
			ptr += asgml3_poly_buf((LWPOLY*)subgeom, 0, ptr, precision, opts, 0, prefix, id);
		}
		else if (subgeom->type == COLLECTIONTYPE)
		{
			ptr += asgml3_collection_buf((LWCOLLECTION *)subgeom, 0, ptr, precision, opts, prefix, id);
		}
		else if (subgeom->type == MULTIPOINTTYPE || subgeom->type == MULTILINETYPE ||
			 subgeom->type == MULTIPOLYGONTYPE)
		{
			ptr += asgml3_multi_buf((LWCOLLECTION *)subgeom, 0, ptr, precision, opts, prefix, id);
		}
		else
			lwerror("asgml3_collection_buf: unknown geometry type");

		ptr += sprintf(ptr, "</%sgeometryMember>", prefix);
	}

	/* Close outmost tag */
	ptr += sprintf(ptr, "</%sMultiGeometry>", prefix);

	return (ptr-output);
}

/*
 * Don't call this with single-geoms inspected!
 */
static lwvarlena_t *
asgml3_collection(const LWCOLLECTION *col, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size = asgml3_collection_size(col, srs, precision, opts, prefix, id);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml3_collection_buf(col, srs, output->data, precision, opts, prefix, id);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}

static size_t asgml3_multicurve_size( const LWMCURVE* cur, const char *srs, int precision, int opts, const char *prefix, const char *id )
{
	size_t prefixlen = strlen(prefix);
	size_t size = lw_size_add_sat(sizeof("<MultiCurve></MultiCurve>"), lw_size_mul_sat(prefixlen, 2));
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (id)
		size = lw_size_add_sat(size, lw_size_add_sat(lw_size_add_sat(strlen(id), prefixlen), sizeof(" id=..")));
	LWGEOM* subgeom;
	uint32_t i;

	for( i = 0; i < cur->ngeoms; ++i )
	{
		size = lw_size_add_sat(
		    size, lw_size_add_sat(sizeof("<curveMember></curveMember>"), lw_size_mul_sat(prefixlen, 2)));
		subgeom = cur->geoms[i];
		if ( subgeom->type == LINETYPE )
		{
			size = lw_size_add_sat(size,
					       asgml3_line_size((LWLINE *)subgeom, srs, precision, opts, prefix, id));
		}
		else if( subgeom->type == CIRCSTRINGTYPE )
		{
			size = lw_size_add_sat(
			    size, asgml3_circstring_size((LWCIRCSTRING *)subgeom, srs, precision, opts, prefix, id));
		}
		else if( subgeom->type == COMPOUNDTYPE )
		{
			size = lw_size_add_sat(
			    size, asgml3_compound_size((LWCOMPOUND *)subgeom, srs, precision, opts, prefix, id));
		}
	}
	return size;
}

static size_t asgml3_multicurve_buf( const LWMCURVE* cur, const char *srs, char *output, int precision, int opts, const char *prefix, const char *id )
{
	char* ptr = output;
	LWGEOM* subgeom;
	uint32_t i;

	ptr += sprintf(ptr, "<%sMultiCurve", prefix );
	if (srs)
	{
		ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	}
	if (id)
	{
		ptr += sprintf(ptr, " %sid=\"%s\"", prefix, id );
	}
	ptr += sprintf( ptr, ">");

	for( i = 0; i < cur->ngeoms; ++i )
	{
		ptr += sprintf(ptr, "<%scurveMember>", prefix );
		subgeom = cur->geoms[i];
		if ( subgeom->type == LINETYPE )
		{
			ptr += asgml3_line_buf( (LWLINE*)subgeom, srs, ptr, precision, opts, prefix, id );
		}
		else if( subgeom->type == CIRCSTRINGTYPE )
		{
			ptr += asgml3_circstring_buf( (LWCIRCSTRING*)subgeom, srs, ptr, precision, opts, prefix, id );
		}
		else if( subgeom->type == COMPOUNDTYPE )
		{
			ptr += asgml3_compound_buf( (LWCOMPOUND*)subgeom, srs, ptr, precision, opts, prefix, id );
		}
		ptr += sprintf(ptr, "</%scurveMember>", prefix );
	}
	ptr += sprintf(ptr, "</%sMultiCurve>", prefix );
	return (ptr - output);
}

static lwvarlena_t *
asgml3_multicurve(const LWMCURVE *cur, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size = asgml3_multicurve_size(cur, srs, precision, opts, prefix, id);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml3_multicurve_buf(cur, srs, output->data, precision, opts, prefix, id);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}

static size_t asgml3_multisurface_size(const LWMSURFACE *sur, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t prefixlen = strlen(prefix);
	size_t size = lw_size_add_sat(sizeof("<MultiSurface></MultiSurface>"), lw_size_mul_sat(prefixlen, 2));
	if (srs)
		size = lw_size_add_sat(size, lw_size_add_sat(strlen(srs), sizeof(" srsName=..")));
	if (id)
		size = lw_size_add_sat(size, lw_size_add_sat(lw_size_add_sat(strlen(id), prefixlen), sizeof(" id=..")));
	LWGEOM* subgeom;
	uint32_t i;

	for( i = 0; i < sur->ngeoms; ++i )
	{
		subgeom = sur->geoms[i];
		if( subgeom->type == POLYGONTYPE )
		{
			size = lw_size_add_sat(
			    size, asgml3_poly_size((LWPOLY *)sur->geoms[i], srs, precision, opts, prefix, id));
		}
		else if( subgeom->type == CURVEPOLYTYPE )
		{
			size = lw_size_add_sat(
			    size,
			    asgml3_curvepoly_size((LWCURVEPOLY *)sur->geoms[i], srs, precision, opts, prefix, id));
		}
	}
	return size;
}

static size_t asgml3_multisurface_buf(const LWMSURFACE *sur, const char *srs, char *output, int precision, int opts, const char *prefix, const char *id)
{
	char* ptr = output;
	uint32_t i;
	LWGEOM* subgeom;

	ptr += sprintf( ptr, "<%sMultiSurface", prefix );
	if (srs)
	{
		ptr += sprintf(ptr, " srsName=\"%s\"", srs);
	}
	if (id)
	{
		ptr += sprintf(ptr, " %sid=\"%s\"", prefix, id );
	}
	ptr += sprintf( ptr, ">" );

	for( i = 0; i < sur->ngeoms; ++i )
	{
		subgeom = sur->geoms[i];
		if( subgeom->type == POLYGONTYPE )
		{
			ptr += asgml3_poly_buf( (LWPOLY*)sur->geoms[i], srs, ptr, precision, opts, 0, prefix, id );
		}
		else if( subgeom->type == CURVEPOLYTYPE )
		{
			ptr += asgml3_curvepoly_buf( (LWCURVEPOLY*)sur->geoms[i], srs, ptr, precision, opts, prefix, id );
		}
	}
	ptr += sprintf( ptr, "</%sMultiSurface>", prefix );
	return ptr - output;
}

static lwvarlena_t *
asgml3_multisurface(const LWMSURFACE *sur, const char *srs, int precision, int opts, const char *prefix, const char *id)
{
	size_t size = asgml3_multisurface_size(sur, srs, precision, opts, prefix, id);
	lwvarlena_t *output = lwvarlena_alloc(size);
	if (!output)
		return NULL;
	size = asgml3_multisurface_buf(sur, srs, output->data, precision, opts, prefix, id);
	LWSIZE_SET(output->size, size + LWVARHDRSZ);
	return output;
}


/* In GML3, inside <posList> or <pos>, coordinates are separated by a space separator
 * In GML3 also, lat/lon are reversed for geocentric data
 */
static size_t
pointArray_toGML3(POINTARRAY *pa, char *output, int precision, int opts)
{
	uint32_t i;
	char *ptr;
	char x[OUT_DOUBLE_BUFFER_SIZE];
	char y[OUT_DOUBLE_BUFFER_SIZE];
	char z[OUT_DOUBLE_BUFFER_SIZE];

	ptr = output;

	if ( ! FLAGS_GET_Z(pa->flags) )
	{
		for (i=0; i<pa->npoints; i++)
		{
			const POINT2D *pt;
			pt = getPoint2d_cp(pa, i);
			lwprint_double(pt->x, precision, x);
			lwprint_double(pt->y, precision, y);

			if ( i ) ptr += sprintf(ptr, " ");
			if (IS_DEGREE(opts))
				ptr += sprintf(ptr, "%s %s", y, x);
			else
				ptr += sprintf(ptr, "%s %s", x, y);
		}
	}
	else
	{
		for (i=0; i<pa->npoints; i++)
		{
			const POINT3D *pt = getPoint3d_cp(pa, i);

			lwprint_double(pt->x, precision, x);
			lwprint_double(pt->y, precision, y);
			lwprint_double(pt->z, precision, z);

			if ( i ) ptr += sprintf(ptr, " ");
			if (IS_DEGREE(opts))
				ptr += sprintf(ptr, "%s %s %s", y, x, z);
			else
				ptr += sprintf(ptr, "%s %s %s", x, y, z);
		}
	}

	return ptr-output;
}



/*
 * Returns maximum size of rendered pointarray in bytes.
 */
static size_t
pointArray_GMLsize(POINTARRAY *pa, int precision)
{
	size_t coord_size =
	    lw_size_add_sat(OUT_MAX_BYTES_DOUBLE + sizeof(", "), (size_t)gml_clamp_precision(precision));
	if (FLAGS_NDIMS(pa->flags) == 2)
		return lw_size_mul_sat(lw_size_mul_sat(coord_size, 2), pa->npoints);

	return lw_size_mul_sat(lw_size_mul_sat(coord_size, 3), pa->npoints);
}
