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

#include "postgres.h"
#include "miscadmin.h"
#include "nodes/pg_list.h"
#include "utils/builtins.h"
#include "mb/pg_wchar.h"

#include <libxml/parser.h>
#include <math.h>

#include "lwascii.h"
#include "lwgeom_pg.h"

Datum ST_GeomFromX3D(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_GeomFromX3D);

static void
pgis_x3d_error(const char *detail)
{
	ereport(ERROR,
		(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
		 errmsg("invalid X3D geometry fragment"),
		 errdetail_internal("%s", detail)));
}

/*
 * The document and xmlGetNoNsProp's current value belong to libxml2.
 * A parse error can interrupt either list reader. As in ST_GeomFromGML,
 * use a context callback so error cleanup works across the MSVC/MinGW
 * boundary on Windows (#6165).
 */
typedef struct {
	MemoryContextCallback cb;
	xmlDocPtr doc;
	xmlChar *value;
} x3d_reader;

static void
pgis_x3d_cleanup(void *arg)
{
	x3d_reader *reader = arg;

	if (reader->value)
		xmlFree(reader->value);
	if (reader->doc)
		xmlFreeDoc(reader->doc);
	reader->value = NULL;
	reader->doc = NULL;
}

/*
 * All coordinate, count and index fields used here are X3D multiple-value
 * fields with an empty list as their default. The buffer belongs to the
 * reader until the next attribute lookup.
 */
static const char *
pgis_x3d_attribute(x3d_reader *reader, const xmlNode *node, const char *name)
{
	if (reader->value)
		xmlFree(reader->value);
	reader->value = xmlGetNoNsProp(node, BAD_CAST name);
	return reader->value ? (const char *)reader->value : "";
}

static const xmlNode *
pgis_x3d_coordinate(const xmlNode *node, bool inline_points)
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
			pgis_x3d_error("Expected one Coordinate or CoordinateDouble child.");
		coord = child;
	}
	if (inline_points)
		return node;
	if (!coord)
		pgis_x3d_error("Expected one Coordinate or CoordinateDouble child.");

	for (const xmlNode *child = coord->children; child; child = child->next)
	{
		if (child->type != XML_COMMENT_NODE && !xmlIsBlankNode(child))
			pgis_x3d_error("Unexpected content in X3D coordinate node.");
	}
	return coord;
}

static const char *
pgis_x3d_skip_space(const char *cursor)
{
	while (lw_ascii_isspace(*cursor))
		cursor++;
	return cursor;
}

/* Commas separate complete tuples or integer list elements. */
static const char *
pgis_x3d_next_value(const char *cursor)
{
	cursor = pgis_x3d_skip_space(cursor);
	if (*cursor == ',')
		cursor = pgis_x3d_skip_space(cursor + 1);
	return cursor;
}

static POINTARRAY *
pgis_x3d_points(const char *cursor, bool hasz)
{
	POINTARRAY *points = ptarray_construct_empty(hasz, false, 8);
	uint8_t dims = hasz ? 3 : 2;

	cursor = pgis_x3d_skip_space(cursor);
	while (*cursor)
	{
		POINT4D point = {0};
		double *ordinates[] = {&point.x, &point.y, &point.z};

		CHECK_FOR_INTERRUPTS();
		for (uint8_t i = 0; i < dims; i++)
		{
			char *end;
			bool last = i == dims - 1;
			errno = 0;
			*ordinates[i] = strtod(cursor, &end);
			if (end == cursor || !isfinite(*ordinates[i]) || (errno == ERANGE && *ordinates[i] == 0.0) ||
			    (!lw_ascii_isspace(*end) && !(last && (*end == '\0' || *end == ','))))
				pgis_x3d_error("Expected complete tuples of finite X3D coordinates.");
			cursor = pgis_x3d_skip_space(end);
		}
		ptarray_append_point(points, &point, true);
		cursor = pgis_x3d_next_value(cursor);
	}
	return points;
}

static int32_t
pgis_x3d_index(const char **cursor)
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
	if (end == *cursor || errno == ERANGE || value < -1 || value > PG_INT32_MAX ||
	    (*end && *end != ',' && !lw_ascii_isspace(*end)))
		pgis_x3d_error("Expected X3D indices or counts in the signed 32-bit range.");

	*cursor = pgis_x3d_next_value(end);
	return (int32_t)value;
}

static LWGEOM *
pgis_x3d_collection(List *parts, uint8_t type, bool hasz, bool unwrap, int32_t srid)
{
	LWGEOM **geoms;
	ListCell *cell;
	uint32_t count = list_length(parts), i = 0;

	if (!count)
		return (LWGEOM *)lwcollection_construct_empty(type, srid, hasz, false);
	if (unwrap && count == 1)
	{
		LWGEOM *geom = linitial(parts);
		list_free(parts);
		geom->srid = srid;
		return geom;
	}

	geoms = palloc((size_t)count * sizeof(*geoms));
	foreach (cell, parts)
		geoms[i++] = lfirst(cell);
	list_free(parts);
	return (LWGEOM *)lwcollection_construct(type, srid, NULL, count, geoms);
}

static LWGEOM *
pgis_x3d_lines(const POINTARRAY *coords, const char *cursor, int32_t srid)
{
	List *lines = NIL;
	uint32_t offset = 0;

	for (cursor = pgis_x3d_skip_space(cursor); *cursor;)
	{
		int32_t count = pgis_x3d_index(&cursor);
		POINTARRAY *points;

		CHECK_FOR_INTERRUPTS();
		if (count < 2 || (uint32_t)count > coords->npoints - offset)
			pgis_x3d_error("LineSet vertexCount does not match its coordinates.");

		points = ptarray_construct_copy_data(
		    true, false, count, coords->serialized_pointlist + (size_t)offset * sizeof(POINT3D));
		lines = lappend(lines, lwline_construct(SRID_UNKNOWN, NULL, points));
		offset += count;
	}
	/* Only the vertices selected by vertexCount belong to the lines. */
	return pgis_x3d_collection(lines, MULTILINETYPE, true, true, srid);
}

static LWGEOM *
pgis_x3d_part(uint8_t type, POINTARRAY *points)
{
	POINT4D first;
	POINTARRAY **rings;

	if (type == MULTILINETYPE)
	{
		if (points->npoints < 2)
			pgis_x3d_error("IndexedLineSet requires at least two vertices per line.");
		return (LWGEOM *)lwline_construct(SRID_UNKNOWN, NULL, points);
	}

	if (points->npoints < 3)
		pgis_x3d_error("An indexed face requires at least three vertices.");

	/* Each indexed face is a separate exterior ring. X3D has no hole marker. */
	if (!ptarray_is_closed(points))
	{
		getPoint4d_p(points, 0, &first);
		ptarray_append_point(points, &first, true);
	}
	if (points->npoints < 4)
		pgis_x3d_error("An indexed face requires at least three vertices.");

	rings = palloc(sizeof(*rings));
	rings[0] = points;
	return (LWGEOM *)lwpoly_construct(SRID_UNKNOWN, NULL, 1, rings);
}

static LWGEOM *
pgis_x3d_indexed(const POINTARRAY *coords, const char *cursor, uint8_t type, int32_t srid)
{
	List *parts = NIL;
	POINTARRAY *points = NULL;

	for (cursor = pgis_x3d_skip_space(cursor); *cursor;)
	{
		int32_t index = pgis_x3d_index(&cursor);
		POINT4D point;

		CHECK_FOR_INTERRUPTS();
		if (index == -1)
		{
			if (!points)
				pgis_x3d_error("Unexpected -1 in X3D index list.");
			parts = lappend(parts, pgis_x3d_part(type, points));
			points = NULL;
			continue;
		}
		if ((uint32_t)index >= coords->npoints)
			pgis_x3d_error("X3D coordinate index is out of range.");
		if (!points)
			points = ptarray_construct_empty(true, false, 4);
		getPoint4d_p(coords, index, &point);
		ptarray_append_point(points, &point, true);
	}
	/* Lines and faces may omit the final -1 separator. */
	if (points)
		parts = lappend(parts, pgis_x3d_part(type, points));
	return pgis_x3d_collection(parts, type, true, type == POLYHEDRALSURFACETYPE, srid);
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
static void
pgis_x3d_check_attributes(x3d_reader *reader, const xmlNode *node, const x3d_geometry *spec)
{
	const char *field = spec ? (spec->xy_field ? spec->xy_field : spec->parts) : "point";
	bool surface = spec && (spec->primitive == X3D_FACES || spec->primitive == X3D_TRIANGLES ||
				spec->primitive == X3D_FAN || spec->primitive == X3D_STRIP);

	for (const xmlAttr *attr = node->properties; attr; attr = attr->next)
	{
		const char *name = (const char *)attr->name;

		if (attr->ns)
			pgis_x3d_error("Unexpected namespace on X3D attribute.");
		if ((field && !strcmp(name, field)) || !strcmp(name, "DEF") || !strcmp(name, "class"))
			continue;
		if (!strcmp(name, "containerField"))
		{
			const char *container = pgis_x3d_attribute(reader, node, name);
			if (strcmp(container, spec ? "geometry" : "coord"))
				pgis_x3d_error("Unexpected container field for X3D geometry or coordinates.");
			continue;
		}
		if (surface && (!strcmp(name, "ccw") || !strcmp(name, "solid") || !strcmp(name, "normalPerVertex")))
			continue;
		if ((surface || (spec && spec->indexed)) && !strcmp(name, "colorPerVertex"))
			continue;
		if (spec && spec->primitive == X3D_FACES && (!strcmp(name, "convex") || !strcmp(name, "creaseAngle")))
			continue;
		pgis_x3d_error("Unsupported X3D attribute.");
	}
}

static const x3d_geometry *
pgis_x3d_node(const xmlNode *node)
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
		pgis_x3d_error("Expected an unqualified X3D geometry node.");
	for (uint32_t i = 0; i < lengthof(geometries); i++)
		if (xmlStrEqual(node->name, BAD_CAST geometries[i].name))
			return &geometries[i];

	pgis_x3d_error("Unsupported X3D geometry node.");
	return NULL;
}

/*
 * The previous two vertices are sufficient to expand any X3D triangle
 * primitive. Fan triangles share the centre. Strips share the last edge
 * and traverse it in opposite directions on consecutive triangles.
 */
static LWGEOM *
pgis_x3d_triangles(const x3d_geometry *spec, const POINTARRAY *coords, const char *cursor, int32_t srid)
{
	List *faces = NIL;
	uint32_t offset = 0;
	bool hasz = FLAGS_GET_Z(coords->flags);
	bool triples = spec->primitive == X3D_TRIANGLES;

	if (cursor)
		cursor = pgis_x3d_skip_space(cursor);

	while (!cursor || *cursor)
	{
		POINT4D first = {0}, previous = {0};
		uint32_t count = 0;
		uint32_t end = coords->npoints;

		if (cursor && !spec->indexed)
		{
			int32_t size = pgis_x3d_index(&cursor);
			if (size < 3 || (uint32_t)size > end - offset)
				pgis_x3d_error("Invalid X3D fan or strip vertex count.");
			end = offset + size;
		}

		for (;;)
		{
			POINT4D vertex;

			if (spec->indexed)
			{
				int32_t index;
				if (!*cursor)
					break;
				index = pgis_x3d_index(&cursor);
				if (index == -1 && !triples)
					break;
				if (index < 0 || (uint32_t)index >= coords->npoints)
					pgis_x3d_error("Invalid X3D triangle index.");
				getPoint4d_p(coords, index, &vertex);
			}
			else
			{
				if (offset == end)
					break;
				getPoint4d_p(coords, offset++, &vertex);
			}

			CHECK_FOR_INTERRUPTS();
			if (!count)
				first = vertex;
			else if (count >= 2)
			{
				bool reverse = spec->primitive == X3D_STRIP && count % 2;
				const POINT4D *a = reverse ? &previous : &first;
				const POINT4D *b = reverse ? &first : &previous;
				POINTARRAY *ring = ptarray_construct_empty(hasz, false, 4);

				ptarray_append_point(ring, a, true);
				ptarray_append_point(ring, b, true);
				ptarray_append_point(ring, &vertex, true);
				ptarray_append_point(ring, a, true);
				faces = lappend(faces, lwtriangle_construct(SRID_UNKNOWN, NULL, ring));
				if (spec->primitive == X3D_STRIP)
					first = previous;
			}
			previous = vertex;
			count++;
			/* A trailing incomplete triple is ignored (X3D 3.3, 11.4.7 and 11.4.13). */
			if (triples && count == 3)
				count = 0;
		}
		if (!triples && count < 3)
			pgis_x3d_error("An X3D fan or strip requires at least three vertices.");
		if (!cursor)
			break;
	}
	return pgis_x3d_collection(faces, TINTYPE, hasz, false, srid);
}

static LWGEOM *
pgis_x3d_geometry(x3d_reader *reader, int32_t srid)
{
	const xmlNode *node = xmlDocGetRootElement(reader->doc);
	const x3d_geometry *spec = pgis_x3d_node(node);
	bool direct = !!spec->xy_field;
	const xmlNode *coord = pgis_x3d_coordinate(node, direct);
	const char *field = direct ? spec->xy_field : "point";
	POINTARRAY *points;
	const char *parts;
	LWGEOM *geom;

	pgis_x3d_check_attributes(reader, node, spec);
	if (!direct)
		pgis_x3d_check_attributes(reader, coord, NULL);
	points = pgis_x3d_points(pgis_x3d_attribute(reader, coord, field), !direct);
	parts = spec->parts ? pgis_x3d_attribute(reader, node, spec->parts) : NULL;

	switch (spec->primitive)
	{
	case X3D_POINTS:
		geom = (LWGEOM *)lwmpoint_construct(srid, points);
		break;
	case X3D_POLYLINE:
		if (points->npoints == 1)
			pgis_x3d_error("Polyline2D requires at least two vertices.");
		return (LWGEOM *)lwline_construct(srid, NULL, points);
	case X3D_LINES:
		geom = spec->indexed ? pgis_x3d_indexed(points, parts, MULTILINETYPE, srid)
				     : pgis_x3d_lines(points, parts, srid);
		break;
	case X3D_FACES:
		geom = pgis_x3d_indexed(points, parts, POLYHEDRALSURFACETYPE, srid);
		break;
	default:
		geom = pgis_x3d_triangles(spec, points, parts, srid);
		break;
	}
	ptarray_free(points);
	return geom;
}

/* Stop before parsing any declarations or entity references in a DTD. */
static void
pgis_x3d_reject_dtd(void *arg, const xmlChar *name, const xmlChar *external_id, const xmlChar *system_id)
{
	xmlParserCtxtPtr parser = arg;
	bool *rejected_dtd = parser->_private;

	*rejected_dtd = true;
	xmlStopParser(parser);
}

Datum
ST_GeomFromX3D(PG_FUNCTION_ARGS)
{
	text *input = PG_GETARG_TEXT_PP(0);
	int32_t srid = clamp_srid(PG_GETARG_INT32(1));
	int len = VARSIZE_ANY_EXHDR(input);
	unsigned char *bytes = (unsigned char *)VARDATA_ANY(input);
	unsigned char *utf8;
	xmlParserCtxtPtr parser;
	x3d_reader *reader;
	LWGEOM *geom;
	GSERIALIZED *result;
	bool rejected_dtd = false;
	int options = XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING | XML_PARSE_IGNORE_ENC;

#if LIBXML_VERSION >= 21300
	options |= XML_PARSE_NO_XXE;
#endif

	utf8 = pg_do_encoding_conversion(bytes, len, GetDatabaseEncoding(), PG_UTF8);
	if (utf8 != bytes)
		len = strlen((const char *)utf8);

	reader = palloc0(sizeof(*reader));
	reader->cb.func = pgis_x3d_cleanup;
	reader->cb.arg = reader;
	MemoryContextRegisterResetCallback(CurrentMemoryContext, &reader->cb);

	parser = xmlNewParserCtxt();
	if (!parser)
		ereport(ERROR, (errcode(ERRCODE_OUT_OF_MEMORY), errmsg("could not allocate XML parser")));
	parser->_private = &rejected_dtd;
	parser->sax->internalSubset = pgis_x3d_reject_dtd;
	reader->doc = xmlCtxtReadMemory(parser, (const char *)utf8, len, NULL, "UTF-8", options);
	xmlFreeParserCtxt(parser);
	if (utf8 != bytes)
		pfree(utf8);
	/* Some libxml2 versions return an unfinished document after xmlStopParser. */
	if (!reader->doc || rejected_dtd)
		pgis_x3d_error("Expected a well-formed XML geometry element without a document type declaration.");

	geom = pgis_x3d_geometry(reader, srid);
	pgis_x3d_cleanup(reader);

	result = geometry_serialize(geom);
	lwgeom_free(geom);
	PG_FREE_IF_COPY(input, 0);
	PG_RETURN_POINTER(result);
}
