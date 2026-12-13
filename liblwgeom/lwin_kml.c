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
 * Copyright 2009 Oslandia
 *
 **********************************************************************/

/**
 * @file KML input routines.
 * Ability to parse KML geometry fragment and to return an LWGEOM
 * or an error message.
 *
 * KML version supported: 2.2.0
 * Cf: <http://www.opengeospatial.org/standards/kml>
 *
 * Known limitations related to 3D:
 *  - Not support kml:Model geometries
 *  - Don't handle kml:extrude attribute
 *
 * Written by Olivier Courtin - Oslandia
 *
 **********************************************************************/
#include "liblwgeom_internal.h"

#ifdef HAVE_LIBXML2
#include <errno.h>
#include <libxml/parser.h>
#include <limits.h>
#include "lwascii.h"

static LWGEOM *parse_kml(xmlNodePtr node, bool *hasz, const char **error);

#define KML_NS "http://www.opengis.net/kml/2.2"

static inline bool
is_kml_element(xmlNodePtr xn, const char *kml_name)
{
	const char *colon_pos;
	const char *node_name;

	/* Not an element node, can't do anything */
	if (!xn || xn->type != XML_ELEMENT_NODE)
		return false;

	/* Treat the libxml name as a byte string and skip an unbound prefix. */
	node_name = (const char *)xn->name;
	colon_pos = strchr(node_name, ':');
	if (colon_pos)
		node_name = colon_pos + 1;

	return strcmp(node_name, kml_name) == 0;
}

/*
 * Geometry fragments can omit a namespace. Preserve the existing check
 * for elements associated with an explicit prefix.
 */
static bool
is_kml_namespace(xmlNodePtr node)
{
	bool matches = true;
	xmlNsPtr *namespaces = xmlGetNsList(node->doc, node);
	if (!namespaces)
		return true;

	for (xmlNsPtr *ns = namespaces; *ns; ns++)
	{
		if ((*ns)->href && (*ns)->prefix && node->ns && node->ns->prefix &&
		    xmlStrEqual(node->ns->prefix, (*ns)->prefix))
		{
			matches = xmlStrEqual((*ns)->href, BAD_CAST KML_NS);
			break;
		}
	}

	xmlFree(namespaces);
	return matches;
}

/* Match the whitespace accepted by the SQL parser before extraction. */
static inline bool
is_kml_space(unsigned char ch)
{ return lw_ascii_isspace(ch) && ch != '\v'; }

static bool
append_kml_coordinates(const char *coordinates, POINTARRAY *pa, bool *hasz, const char **error)
{
	int dims = 0;
	int seen_dims = 0;
	POINT4D pt = {0};

	for (const char *p = coordinates; *p;)
	{
		char *end;

		if (lw_ascii_isdigit(*p) || *p == '+' || *p == '-' || *p == '.')
		{
			errno = 0;
			double d = strtod(p, &end);
			if (errno || end == p || (*end && !is_kml_space(*end) && *end != ','))
				return false;

			switch (++dims)
			{
			case 1:
				pt.x = d;
				break;
			case 2:
				pt.y = d;
				break;
			case 3:
				pt.z = d;
				break;
			default:
				return false;
			}

			while (is_kml_space(*end))
				++end;

			if (!*end || lw_ascii_isdigit(*end) || *end == '+' || *end == '-' || *end == '.')
			{
				if (dims < 2)
					return false;
				if (seen_dims && seen_dims != dims)
				{
					*error = "invalid KML representation: mixed coordinates dimension";
					return false;
				}
				if (dims < 3)
					*hasz = false;
				seen_dims = dims;
				if (ptarray_append_point(pa, &pt, LW_TRUE) != LW_SUCCESS)
					return false;
				dims = 0;
			}
			p = end;
		}
		else if (*p == ',' || is_kml_space(*p))
			++p;
		else
			return false;
	}

	return true;
}

/**
 * Parse kml:coordinates
 */
static POINTARRAY *
parse_kml_coordinates(xmlNodePtr xnode, bool *hasz, const char **error)
{
	for (; xnode; xnode = xnode->next)
		if (is_kml_element(xnode, "coordinates") && is_kml_namespace(xnode))
			break;
	if (!xnode)
		return NULL;

	xmlChar *coordinates = xmlNodeGetContent(xnode);
	if (!coordinates)
		return NULL;

	POINTARRAY *pa = ptarray_construct_empty(1, 0, 1);
	/* The tokenizer and strtod read the libxml buffer as a byte string. */
	bool parsed = append_kml_coordinates((const char *)coordinates, pa, hasz, error);
	xmlFree(coordinates);
	if (!parsed)
	{
		ptarray_free(pa);
		return NULL;
	}
	return pa;
}

/**
 * Parse KML point
 */
static LWGEOM *
parse_kml_point(xmlNodePtr xnode, bool *hasz, const char **error)
{
	POINTARRAY *pa = parse_kml_coordinates(xnode->children, hasz, error);
	if (!pa)
		return NULL;
	if (pa->npoints != 1)
	{
		ptarray_free(pa);
		return NULL;
	}
	return lwpoint_as_lwgeom(lwpoint_construct(4326, NULL, pa));
}

/**
 * Parse KML lineString
 */
static LWGEOM *
parse_kml_line(xmlNodePtr xnode, bool *hasz, const char **error)
{
	POINTARRAY *pa = parse_kml_coordinates(xnode->children, hasz, error);
	if (!pa)
		return NULL;
	if (pa->npoints < 2)
	{
		ptarray_free(pa);
		return NULL;
	}
	return lwline_as_lwgeom(lwline_construct(4326, NULL, pa));
}

static bool
close_kml_ring(POINTARRAY *pa, bool hasz)
{
	if (pa->npoints < 4)
		return false;
	if ((hasz && ptarray_is_closed_3d(pa)) || (!hasz && ptarray_is_closed_2d(pa)))
		return true;

	POINT4D pt;
	getPoint4d_p(pa, 0, &pt);
	if (ptarray_append_point(pa, &pt, LW_TRUE) != LW_SUCCESS)
		return false;
	lwnotice("forced closure on an un-closed KML polygon");
	return true;
}

static bool
append_kml_rings(LWPOLY *poly, xmlNodePtr node, const char *boundary, bool *hasz, const char **error)
{
	for (xmlNodePtr a = node->children; a; a = a->next)
	{
		if (!is_kml_element(a, boundary) || !is_kml_namespace(a))
			continue;
		for (xmlNodePtr b = a->children; b; b = b->next)
		{
			if (!is_kml_element(b, "LinearRing") || !is_kml_namespace(b))
				continue;
			POINTARRAY *pa = parse_kml_coordinates(b->children, hasz, error);
			if (!pa)
				return false;
			if (!close_kml_ring(pa, *hasz) || lwpoly_add_ring(poly, pa) != LW_SUCCESS)
			{
				ptarray_free(pa);
				return false;
			}
		}
	}
	return true;
}

/**
 * Parse KML Polygon
 */
static LWGEOM *
parse_kml_polygon(xmlNodePtr xnode, bool *hasz, const char **error)
{
	LWPOLY *poly = lwpoly_construct_empty(4326, 1, 0);

	/* Add the exterior first, regardless of the document order. */
	if (!append_kml_rings(poly, xnode, "outerBoundaryIs", hasz, error) || poly->nrings != 1 ||
	    !append_kml_rings(poly, xnode, "innerBoundaryIs", hasz, error))
	{
		lwpoly_free(poly);
		return NULL;
	}
	return lwpoly_as_lwgeom(poly);
}

/**
 * Parse KML MultiGeometry
 */
static LWGEOM *
parse_kml_multi(xmlNodePtr xnode, bool *hasz, const char **error)
{
	LWCOLLECTION *geom = lwcollection_construct_empty(COLLECTIONTYPE, 4326, 1, 0);

	for (xmlNodePtr xa = xnode->children; xa; xa = xa->next)
	{
		if (xa->type != XML_ELEMENT_NODE)
			continue;
		if (!is_kml_namespace(xa))
			continue;

		if (is_kml_element(xa, "Point") || is_kml_element(xa, "LineString") || is_kml_element(xa, "Polygon") ||
		    is_kml_element(xa, "MultiGeometry"))
		{
			/* Preserve ST_GeomFromKML's stop at the first empty supported child. */
			if (!xa->children)
				break;
			LWGEOM *child = parse_kml(xa, hasz, error);
			if (!child)
			{
				lwcollection_free(geom);
				return NULL;
			}
			if (!lwcollection_add_lwgeom(geom, child))
			{
				lwgeom_free(child);
				lwcollection_free(geom);
				return NULL;
			}
		}
	}

	return lwcollection_as_lwgeom(geom);
}

/**
 * Parse KML
 */
static LWGEOM *
parse_kml(xmlNodePtr xnode, bool *hasz, const char **error)
{
	xmlNodePtr xa = xnode;

	while (xa && (xa->type != XML_ELEMENT_NODE || !is_kml_namespace(xa)))
		xa = xa->next;

	if (!xa)
		return NULL;

	if (is_kml_element(xa, "Point"))
		return parse_kml_point(xa, hasz, error);

	if (is_kml_element(xa, "LineString"))
		return parse_kml_line(xa, hasz, error);

	if (is_kml_element(xa, "Polygon"))
		return parse_kml_polygon(xa, hasz, error);

	if (is_kml_element(xa, "MultiGeometry"))
		return parse_kml_multi(xa, hasz, error);

	return NULL;
}
#endif

LWGEOM *
lwgeom_from_kml(const char *kml, size_t size)
{
#ifdef HAVE_LIBXML2
	const char *error = "invalid KML representation";
	bool hasz = true;
	LWGEOM *geom = NULL;

	/* libxml2 takes the buffer length as an int. */
	if (kml && size <= INT_MAX)
	{
		xmlInitParser();
		xmlDocPtr doc = xmlReadMemory(kml, (int)size, NULL, NULL, 0);
		if (doc)
		{
			geom = parse_kml(xmlDocGetRootElement(doc), &hasz, &error);
			xmlFreeDoc(doc);
		}
	}

	if (!geom)
	{
		lwerror("%s", error);
		return NULL;
	}

	if (geom->type == COLLECTIONTYPE)
	{
		LWGEOM *homogeneous = lwgeom_homogenize(geom);
		lwgeom_free(geom);
		geom = homogeneous;
	}
	if (!hasz)
	{
		LWGEOM *flat = lwgeom_force_2d(geom);
		lwgeom_free(geom);
		geom = flat;
	}
	return geom;
#else
	(void)kml;
	(void)size;
	lwerror("KML input requires libxml2");
	return NULL;
#endif
}
