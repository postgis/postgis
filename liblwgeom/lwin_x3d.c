/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * https://postgis.net
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "liblwgeom_internal.h"

#ifdef HAVE_LIBXML2

#include <errno.h>
#include <libxml/parser.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "lwascii.h"

#define X3D_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/*
 * The document, parser context, and xmlGetNoNsProp's current value belong to
 * libxml2. A parse error or host interrupt can unwind the parser via longjmp.
 */
typedef struct {
	xmlParserCtxtPtr parser;
	xmlDocPtr doc;
	xmlChar *value;
	const char *errdetail;
	bool rejected_dtd;
} x3d_reader;

static void
lw_x3d_cleanup(void *arg)
{
	x3d_reader *reader = (x3d_reader *)arg;

	xmlFree(reader->value);
	if (reader->parser)
		xmlFreeParserCtxt(reader->parser);
	if (reader->doc)
		xmlFreeDoc(reader->doc);
	reader->value = NULL;
	reader->parser = NULL;
	reader->doc = NULL;
}

static void *
lw_x3d_error(x3d_reader *reader, const char *detail)
{
	if (!reader->errdetail)
		reader->errdetail = detail;
	return NULL;
}

static bool
lw_x3d_error_false(x3d_reader *reader, const char *detail)
{
	lw_x3d_error(reader, detail);
	return false;
}

static bool
lw_x3d_add_part(LWCOLLECTION **col, LWGEOM *part)
{
	LWCOLLECTION *next;

	if (!part)
		return false;
	next = lwcollection_add_lwgeom(*col, part);
	if (!next)
	{
		lwgeom_free(part);
		return false;
	}
	*col = next;
	return true;
}

/*
 * All coordinate, count and index fields used here are X3D multiple-value
 * fields with an empty list as their default. The buffer belongs to the
 * reader until the next attribute lookup.
 */
static const char *
lw_x3d_attribute(x3d_reader *reader, const xmlNode *node, const char *name)
{
	if (reader->value)
		xmlFree(reader->value);
	reader->value = xmlGetNoNsProp(node, BAD_CAST name);
	return reader->value ? (const char *)reader->value : "";
}

static const xmlNode *
lw_x3d_coordinate(x3d_reader *reader, const xmlNode *node, bool inline_points)
{
	/* Both Cartesian coordinate nodes carry XYZ triples. Read them
	 * directly as doubles so adjacent large coordinates stay distinct. */
	const xmlNode *coord = NULL;

	for (const xmlNode *child = node->children; child; child = child->next)
	{
		if (child->type == XML_COMMENT_NODE || xmlIsBlankNode(child))
			continue;
		if (inline_points || coord || child->type != XML_ELEMENT_NODE || child->ns ||
		    (!xmlStrEqual(child->name, BAD_CAST "Coordinate") &&
		     !xmlStrEqual(child->name, BAD_CAST "CoordinateDouble")))
			return lw_x3d_error(reader, "Expected one Coordinate or CoordinateDouble child.");
		coord = child;
	}
	if (inline_points)
		return node;
	if (!coord)
		return lw_x3d_error(reader, "Expected one Coordinate or CoordinateDouble child.");

	for (const xmlNode *child = coord->children; child; child = child->next)
	{
		if (child->type != XML_COMMENT_NODE && !xmlIsBlankNode(child))
			return lw_x3d_error(reader, "Unexpected content in X3D coordinate node.");
	}
	return coord;
}

static const char *
lw_x3d_skip_space(const char *cursor)
{
	while (lw_ascii_isspace((unsigned char)*cursor))
		cursor++;
	return cursor;
}

/* Commas separate complete tuples or integer list elements. */
static const char *
lw_x3d_next_value(const char *cursor)
{
	cursor = lw_x3d_skip_space(cursor);
	if (*cursor == ',')
		cursor = lw_x3d_skip_space(cursor + 1);
	return cursor;
}

static POINTARRAY *
lw_x3d_points(x3d_reader *reader, const char *cursor, bool hasz)
{
	POINTARRAY *points = ptarray_construct_empty(hasz, false, 8);
	uint8_t dims = hasz ? 3 : 2;
	bool ok = true;

	for (cursor = lw_x3d_skip_space(cursor); ok && *cursor;)
	{
		POINT4D point = {0};
		double *ordinates[] = {&point.x, &point.y, &point.z};

		LW_ON_INTERRUPT({
			ok = lw_x3d_error_false(reader, "Interrupted while reading X3D coordinates.");
			break;
		});
		for (uint8_t i = 0; i < dims; i++)
		{
			char *end;
			bool last = i == dims - 1;
			errno = 0;
			*ordinates[i] = strtod(cursor, &end);
			if (end == cursor || !isfinite(*ordinates[i]) || (errno == ERANGE && *ordinates[i] == 0.0) ||
			    (!lw_ascii_isspace((unsigned char)*end) && !(last && (*end == '\0' || *end == ','))))
			{
				ok = lw_x3d_error_false(reader, "Expected complete tuples of finite X3D coordinates.");
				break;
			}
			cursor = lw_x3d_skip_space(end);
		}
		if (ok && ptarray_append_point(points, &point, true) == LW_FAILURE)
			ok = lw_x3d_error_false(reader, "Expected complete tuples of finite X3D coordinates.");
		if (ok)
			cursor = lw_x3d_next_value(cursor);
	}
	if (!ok)
	{
		ptarray_free(points);
		return NULL;
	}
	return points;
}

static bool
lw_x3d_index(x3d_reader *reader, const char **cursor, int32_t *out)
{
	const char *digits = *cursor;
	char *end;
	int64_t value;
	int base = 10;

	if (*digits == '-' || *digits == '+')
		digits++;
	if (digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X'))
		base = 16;
	errno = 0;
	value = strtoll(*cursor, &end, base);
	if (end == *cursor || errno == ERANGE || value < -1 || value > INT32_MAX ||
	    (*end && *end != ',' && !lw_ascii_isspace((unsigned char)*end)))
		return lw_x3d_error_false(reader, "Expected X3D indices or counts in the signed 32-bit range.");

	*cursor = lw_x3d_next_value(end);
	*out = (int32_t)value;
	return true;
}

static LWGEOM *
lw_x3d_finish_collection(LWCOLLECTION *col, bool ok, bool unwrap)
{
	if (!ok)
	{
		lwcollection_free(col);
		return NULL;
	}
	if (unwrap && col->ngeoms == 1)
	{
		LWGEOM *geom = col->geoms[0];
		col->ngeoms = 0;
		lwcollection_free(col);
		return geom;
	}
	return (LWGEOM *)col;
}

static LWGEOM *
lw_x3d_lines(x3d_reader *reader, const POINTARRAY *coords, const char *cursor, int32_t srid)
{
	LWCOLLECTION *lines = lwcollection_construct_empty(MULTILINETYPE, srid, true, false);
	bool ok = true;
	uint32_t offset = 0;

	for (cursor = lw_x3d_skip_space(cursor); ok && *cursor;)
	{
		int32_t count;
		POINTARRAY *points;

		LW_ON_INTERRUPT({
			ok = lw_x3d_error_false(reader, "Interrupted while reading X3D lines.");
			break;
		});
		if (!lw_x3d_index(reader, &cursor, &count))
			ok = false;
		else if (count < 2 || (uint32_t)count > coords->npoints - offset)
			ok = lw_x3d_error_false(reader, "LineSet vertexCount does not match its coordinates.");
		else
		{
			points = ptarray_construct_copy_data(true,
							     false,
							     (uint32_t)count,
							     coords->serialized_pointlist +
								 (size_t)offset * sizeof(POINT3D));
			ok = lw_x3d_add_part(&lines, (LWGEOM *)lwline_construct(srid, NULL, points));
			offset += (uint32_t)count;
		}
	}
	/* Only the vertices selected by vertexCount belong to the lines. */
	return lw_x3d_finish_collection(lines, ok, true);
}

static LWGEOM *
lw_x3d_part(x3d_reader *reader, uint8_t type, POINTARRAY *points, int32_t srid)
{
	POINT4D first;
	POINTARRAY **rings;

	if (type == MULTILINETYPE)
	{
		if (points->npoints < 2)
		{
			ptarray_free(points);
			return lw_x3d_error(reader, "IndexedLineSet requires at least two vertices per line.");
		}
		return (LWGEOM *)lwline_construct(srid, NULL, points);
	}

	/* Each indexed face is a separate exterior ring. X3D has no hole marker. */
	if (points->npoints >= 3 && !ptarray_is_closed(points))
	{
		getPoint4d_p(points, 0, &first);
		if (ptarray_append_point(points, &first, true) == LW_FAILURE)
		{
			ptarray_free(points);
			return lw_x3d_error(reader, "An indexed face requires at least three vertices.");
		}
	}
	if (points->npoints < 4)
	{
		ptarray_free(points);
		return lw_x3d_error(reader, "An indexed face requires at least three vertices.");
	}

	rings = lwalloc(sizeof(*rings));
	rings[0] = points;
	return (LWGEOM *)lwpoly_construct(srid, NULL, 1, rings);
}

static LWGEOM *
lw_x3d_indexed(x3d_reader *reader, const POINTARRAY *coords, const char *cursor, uint8_t type, int32_t srid)
{
	LWCOLLECTION *parts = lwcollection_construct_empty(type, srid, true, false);
	POINTARRAY *points = NULL;
	bool ok = true;

	for (cursor = lw_x3d_skip_space(cursor); ok && *cursor;)
	{
		int32_t index;
		POINT4D point;

		LW_ON_INTERRUPT({
			ok = lw_x3d_error_false(reader, "Interrupted while reading X3D indexed geometry.");
			break;
		});
		if (!lw_x3d_index(reader, &cursor, &index))
			ok = false;
		else if (index == -1)
		{
			if (!points)
				ok = lw_x3d_error_false(reader, "Unexpected -1 in X3D index list.");
			else
			{
				LWGEOM *part = lw_x3d_part(reader, type, points, srid);
				points = NULL;
				ok = lw_x3d_add_part(&parts, part);
			}
		}
		else if ((uint32_t)index >= coords->npoints)
			ok = lw_x3d_error_false(reader, "X3D coordinate index is out of range.");
		else
		{
			if (!points)
				points = ptarray_construct_empty(true, false, 4);
			getPoint4d_p(coords, (uint32_t)index, &point);
			if (ptarray_append_point(points, &point, true) == LW_FAILURE)
				ok = lw_x3d_error_false(reader, "X3D coordinate index is out of range.");
		}
	}
	/* Lines and faces may omit the final -1 separator. */
	if (ok && points)
	{
		ok = lw_x3d_add_part(&parts, lw_x3d_part(reader, type, points, srid));
		points = NULL;
	}
	if (points)
		ptarray_free(points);
	return lw_x3d_finish_collection(parts, ok, type == POLYHEDRALSURFACETYPE);
}

typedef enum
{
	X3D_POINTS,
	X3D_POLYLINE,
	X3D_LINES,
	X3D_FACES,
	X3D_TRIANGLES,
	X3D_FAN,
	X3D_STRIP
} x3d_primitive;

typedef struct {
	const char *name;
	x3d_primitive primitive;
	const char *xy_field; /* NULL for XYZ tuples in a Coordinate child. */
	const char *parts;    /* An index list or a list of vertex counts. */
	bool indexed;
} x3d_geometry;

/*
 * An explicit containerField has the same meaning as the default only
 * when the coordinate node supplies this geometry's coord field. Rendering
 * flags, on the other hand, never change the vertex sequence we import.
 */
static bool
lw_x3d_check_attributes(x3d_reader *reader, const xmlNode *node, const x3d_geometry *spec)
{
	const char *field = spec ? (spec->xy_field ? spec->xy_field : spec->parts) : "point";
	bool surface = spec && (spec->primitive == X3D_FACES || spec->primitive == X3D_TRIANGLES ||
				spec->primitive == X3D_FAN || spec->primitive == X3D_STRIP);

	for (const xmlAttr *attr = node->properties; attr; attr = attr->next)
	{
		const char *name = (const char *)attr->name;

		if (attr->ns)
			return lw_x3d_error_false(reader, "Unexpected namespace on X3D attribute.");
		if ((field && !strcmp(name, field)) || !strcmp(name, "DEF") || !strcmp(name, "class"))
			continue;
		if (!strcmp(name, "containerField"))
		{
			if (strcmp(lw_x3d_attribute(reader, node, name), spec ? "geometry" : "coord") != 0)
				return lw_x3d_error_false(
				    reader, "Unexpected container field for X3D geometry or coordinates.");
			continue;
		}
		if (surface && (!strcmp(name, "ccw") || !strcmp(name, "solid") || !strcmp(name, "normalPerVertex")))
			continue;
		if ((surface || (spec && spec->indexed)) && !strcmp(name, "colorPerVertex"))
			continue;
		if (spec && spec->primitive == X3D_FACES && (!strcmp(name, "convex") || !strcmp(name, "creaseAngle")))
			continue;
		return lw_x3d_error_false(reader, "Unsupported X3D attribute.");
	}
	return true;
}

static const x3d_geometry *
lw_x3d_node(x3d_reader *reader, const xmlNode *node)
{
	static const x3d_geometry geometries[] = {
	    {"Polypoint2D", X3D_POINTS, "point", NULL, false},
	    {"PointSet", X3D_POINTS, NULL, NULL, false},
	    {"Polyline2D", X3D_POLYLINE, "lineSegments", NULL, false},
	    {"LineSet", X3D_LINES, NULL, "vertexCount", false},
	    {"IndexedLineSet", X3D_LINES, NULL, "coordIndex", true},
	    {"IndexedFaceSet", X3D_FACES, NULL, "coordIndex", true},
	    {"TriangleSet2D", X3D_TRIANGLES, "vertices", NULL, false},
	    {"TriangleSet", X3D_TRIANGLES, NULL, NULL, false},
	    {"IndexedTriangleSet", X3D_TRIANGLES, NULL, "index", true},
	    {"TriangleFanSet", X3D_FAN, NULL, "fanCount", false},
	    {"IndexedTriangleFanSet", X3D_FAN, NULL, "index", true},
	    {"TriangleStripSet", X3D_STRIP, NULL, "stripCount", false},
	    {"IndexedTriangleStripSet", X3D_STRIP, NULL, "index", true},
	};

	if (!node || node->ns)
		return lw_x3d_error(reader, "Expected an unqualified X3D geometry node.");
	for (uint32_t i = 0; i < X3D_ARRAY_LEN(geometries); i++)
		if (xmlStrEqual(node->name, BAD_CAST geometries[i].name))
			return &geometries[i];

	return lw_x3d_error(reader, "Unsupported X3D geometry node.");
}

/*
 * The previous two vertices are sufficient to expand any X3D triangle
 * primitive. Fan triangles share the centre. Strips share the last edge
 * and traverse it in opposite directions on consecutive triangles.
 */
static LWGEOM *
lw_x3d_triangles(x3d_reader *reader,
		 const x3d_geometry *spec,
		 const POINTARRAY *coords,
		 const char *cursor,
		 int32_t srid)
{
	bool hasz = FLAGS_GET_Z(coords->flags);
	bool triples = spec->primitive == X3D_TRIANGLES;
	LWCOLLECTION *faces = lwcollection_construct_empty(TINTYPE, srid, hasz, false);
	bool ok = true;
	uint32_t offset = 0;

	if (cursor)
		cursor = lw_x3d_skip_space(cursor);

	while (ok && (cursor ? *cursor != '\0' : !spec->indexed))
	{
		POINT4D first = {0}, previous = {0};
		uint32_t count = 0;
		uint32_t end = coords->npoints;

		if (cursor && !spec->indexed)
		{
			int32_t size;
			if (!lw_x3d_index(reader, &cursor, &size))
				ok = false;
			else if (size < 3 || (uint32_t)size > end - offset)
				ok = lw_x3d_error_false(reader, "Invalid X3D fan or strip vertex count.");
			else
				end = offset + (uint32_t)size;
		}

		while (ok)
		{
			POINT4D vertex;

			if (spec->indexed)
			{
				int32_t index;
				if (!*cursor)
					break;
				if (!lw_x3d_index(reader, &cursor, &index))
				{
					ok = false;
					break;
				}
				if (index == -1 && !triples)
					break;
				if (index < 0 || (uint32_t)index >= coords->npoints)
				{
					ok = lw_x3d_error_false(reader, "Invalid X3D triangle index.");
					break;
				}
				getPoint4d_p(coords, (uint32_t)index, &vertex);
			}
			else
			{
				if (offset == end)
					break;
				getPoint4d_p(coords, offset++, &vertex);
			}

			LW_ON_INTERRUPT({
				ok = lw_x3d_error_false(reader, "Interrupted while expanding X3D triangles.");
				break;
			});
			if (!count)
				first = vertex;
			else if (count >= 2)
			{
				bool reverse = spec->primitive == X3D_STRIP && count % 2;
				const POINT4D *a = reverse ? &previous : &first;
				const POINT4D *b = reverse ? &first : &previous;
				POINTARRAY *ring = ptarray_construct(hasz, false, 4);

				ptarray_set_point4d(ring, 0, a);
				ptarray_set_point4d(ring, 1, b);
				ptarray_set_point4d(ring, 2, &vertex);
				ptarray_set_point4d(ring, 3, a);
				ok = lw_x3d_add_part(&faces, (LWGEOM *)lwtriangle_construct(srid, NULL, ring));
				if (spec->primitive == X3D_STRIP)
					first = previous;
			}
			previous = vertex;
			count++;
			/* A trailing incomplete triple is ignored (X3D 3.3, 11.4.7 and 11.4.13). */
			if (triples && count == 3)
				count = 0;
		}
		if (ok && !triples && count < 3)
			ok = lw_x3d_error_false(reader, "An X3D fan or strip requires at least three vertices.");
		if (!cursor)
			break;
	}
	return lw_x3d_finish_collection(faces, ok, false);
}

static LWGEOM *
lw_x3d_geometry(x3d_reader *reader, int32_t srid)
{
	const xmlNode *node = xmlDocGetRootElement(reader->doc);
	const x3d_geometry *spec = lw_x3d_node(reader, node);
	bool direct;
	const xmlNode *coord;
	const char *field;
	POINTARRAY *points;
	const char *parts;
	LWGEOM *geom;

	if (!spec)
		return NULL;
	direct = !!spec->xy_field;
	coord = lw_x3d_coordinate(reader, node, direct);
	if (!coord)
		return NULL;
	field = direct ? spec->xy_field : "point";

	if (!lw_x3d_check_attributes(reader, node, spec))
		return NULL;
	if (!direct && !lw_x3d_check_attributes(reader, coord, NULL))
		return NULL;
	points = lw_x3d_points(reader, lw_x3d_attribute(reader, coord, field), !direct);
	if (!points)
		return NULL;
	parts = spec->parts ? lw_x3d_attribute(reader, node, spec->parts) : NULL;

	switch (spec->primitive)
	{
	case X3D_POINTS:
		geom = (LWGEOM *)lwmpoint_construct(srid, points);
		break;
	case X3D_POLYLINE:
		if (points->npoints == 1)
		{
			ptarray_free(points);
			return lw_x3d_error(reader, "Polyline2D requires at least two vertices.");
		}
		return (LWGEOM *)lwline_construct(srid, NULL, points);
	case X3D_LINES:
		geom = spec->indexed ? lw_x3d_indexed(reader, points, parts, MULTILINETYPE, srid)
				     : lw_x3d_lines(reader, points, parts, srid);
		break;
	case X3D_FACES:
		geom = lw_x3d_indexed(reader, points, parts, POLYHEDRALSURFACETYPE, srid);
		break;
	default:
		geom = lw_x3d_triangles(reader, spec, points, parts, srid);
		break;
	}
	ptarray_free(points);
	return geom;
}

/* Stop before parsing any declarations or entity references in a DTD. */
static void
lw_x3d_reject_dtd(void *arg, const xmlChar *name, const xmlChar *external_id, const xmlChar *system_id)
{
	xmlParserCtxtPtr parser = (xmlParserCtxtPtr)arg;
	bool *rejected_dtd = (bool *)parser->_private;

	(void)name;
	(void)external_id;
	(void)system_id;
	*rejected_dtd = true;
	xmlStopParser(parser);
}

#endif /* HAVE_LIBXML2 */

static LWGEOM *
lw_x3d_fail(const char **errdetail, const char *detail, bool wrap_prefix)
{
	if (errdetail)
		*errdetail = detail;
	else if (wrap_prefix)
		lwerror("invalid X3D geometry fragment: %s", detail);
	else
		lwerror("%s", detail);
	return NULL;
}

LWGEOM *
lwgeom_from_x3d_internal(const char *x3d,
			 size_t size,
			 int32_t srid,
			 const char **errdetail,
			 lw_xml_set_cleanup_cb set_cleanup,
			 void *userdata)
{
#ifdef HAVE_LIBXML2
	x3d_reader *reader;
	LWGEOM *geom = NULL;
	const char *detail;
	int options = XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING | XML_PARSE_IGNORE_ENC;
	const char *fallback = "Expected a well-formed XML geometry element without a document type declaration.";

#if LIBXML_VERSION >= 21300
	options |= XML_PARSE_NO_XXE;
#endif

	if (!x3d || size > INT_MAX)
		return lw_x3d_fail(errdetail, fallback, true);

	/* Keep cleanup state on the heap so ERROR/interrupt unwinds leave a valid target. */
	reader = lwalloc0(sizeof(*reader));
	if (set_cleanup)
		set_cleanup(userdata, lw_x3d_cleanup, reader);

	xmlInitParser();
	reader->parser = xmlNewParserCtxt();
	if (!reader->parser)
	{
		if (set_cleanup)
			set_cleanup(userdata, NULL, NULL);
		lwfree(reader);
		return lw_x3d_fail(errdetail, "could not allocate XML parser", false);
	}

	reader->parser->_private = &reader->rejected_dtd;
	reader->parser->sax->internalSubset = lw_x3d_reject_dtd;
	reader->doc = xmlCtxtReadMemory(reader->parser, x3d, (int)size, NULL, "UTF-8", options);
	xmlFreeParserCtxt(reader->parser);
	reader->parser = NULL;

	/* Some libxml2 versions return an unfinished document after xmlStopParser. */
	if (!reader->doc || reader->rejected_dtd)
		lw_x3d_error(reader, fallback);
	else
		geom = lw_x3d_geometry(reader, clamp_srid(srid));

	if (set_cleanup)
		set_cleanup(userdata, NULL, NULL);

	lw_x3d_cleanup(reader);
	detail = reader->errdetail;
	lwfree(reader);

	if (!geom)
		return lw_x3d_fail(errdetail, detail ? detail : fallback, true);

	return geom;
#else
	(void)x3d;
	(void)size;
	(void)srid;
	(void)set_cleanup;
	(void)userdata;
	return lw_x3d_fail(errdetail, "X3D input requires libxml2", false);
#endif
}

LWGEOM *
lwgeom_from_x3d(const char *x3d, size_t size, int32_t srid)
{ return lwgeom_from_x3d_internal(x3d, size, srid, NULL, NULL, NULL); }
