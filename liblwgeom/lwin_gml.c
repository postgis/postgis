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
 * Copyright 2009 - 2010 Oslandia
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

/**
 * @file GML input routines.
 * Ability to parse GML geometry fragment and to return an LWGEOM
 * or an error message.
 *
 * Implement ISO SQL/MM ST_GMLToSQL method
 * Cf: ISO 13249-3:2009 -> 5.1.50 (p 134)
 *
 * GML versions supported:
 *  - Triangle, Tin and TriangulatedSurface,
 *    and PolyhedralSurface elements
 *  - GML 3.2.1 Namespace
 *  - GML 3.1.1 Simple Features profile SF-2
 *    (with backward compatibility to GML 3.1.0 and 3.0.0)
 *  - GML 2.1.2
 * Cf: <http://www.opengeospatial.org/standards/gml>
 *
 * NOTA: this code doesn't (yet ?) support SQL/MM curves
 *
 * Written by Olivier Courtin - Oslandia
 *
 **********************************************************************/

#include "liblwgeom_internal.h"

#ifdef HAVE_LIBXML2

#include <ctype.h>
#include <limits.h>
#include <libxml/tree.h>
#include <libxml/parser.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>

#include "lwascii.h"

typedef struct {
	int32_t srid;
	bool reverse_axis;
} gmlSrs;

typedef struct {
	const LWGML_OPTIONS *options;
	int32_t root_srid;
	uint32_t depth;
	uint32_t xlink_expansions;
	bool hasz;
	const char *error;
	bool error_reported;
	xmlDocPtr doc;
	xmlChar *scratch;
	LWPROJ *projection;
	int32_t proj_in;
	int32_t proj_out;
	int32_t cached_srid;
	bool cached_auth_order;
	bool cached_reverse_axis;
	bool has_cached_srs;
} GMLParser;

#define XLINK_NS ((const xmlChar *)"http://www.w3.org/1999/xlink")
#define GML_NS "http://www.opengis.net/gml"
#define GML32_NS "http://www.opengis.net/gml/3.2"
#define MAX_GML_XLINK_EXPANSIONS 10000

static LWGEOM *parse_gml(GMLParser *p, xmlNodePtr xnode);
static bool gml_add_child_to_collection(GMLParser *p, LWGEOM **col, LWGEOM *member);

static void *
gml_error_null(GMLParser *p, const char *msg, int error_code)
{
	LWDEBUGF(3, "ST_GeomFromGML ERROR %i", error_code);
	if (!p->error)
		p->error = msg;
	return NULL;
}

static bool
gml_error_false(GMLParser *p, const char *msg, int error_code)
{
	LWDEBUGF(3, "ST_GeomFromGML ERROR %i", error_code);
	if (!p->error)
		p->error = msg;
	return false;
}

/*
 * Release only foreign libxml2/PROJ resources held by the parser.
 * Must be idempotent, allocation-free, and non-throwing because PostgreSQL
 * invokes it from a MemoryContext reset callback during elog(ERROR) unwind.
 */
static void
gml_release_foreign(void *arg)
{
	GMLParser *p = (GMLParser *)arg;

	if (p->projection)
	{
		if (p->projection->pj)
			proj_destroy(p->projection->pj);
		p->projection->pj = NULL;
		p->projection = NULL;
	}
	if (p->scratch)
	{
		xmlFree(p->scratch);
		p->scratch = NULL;
	}
	if (p->doc)
	{
		xmlFreeDoc(p->doc);
		p->doc = NULL;
	}
}

static void
gml_clear_scratch(GMLParser *p)
{
	if (p->scratch)
	{
		xmlFree(p->scratch);
		p->scratch = NULL;
	}
}

static PJ_CONTEXT *
gml_proj_context(GMLParser *p)
{
	if (p->options && p->options->proj_context)
		return p->options->proj_context(p->options->userdata);
	return PJ_DEFAULT_CTX;
}

static bool
gml_enter_recursion(GMLParser *p)
{
	if (p->options && p->options->check_stack)
	{
		p->options->check_stack();
		return true;
	}
	if (p->depth >= LW_PARSER_MAX_DEPTH)
		return gml_error_false(p, "invalid GML representation", 2);
	p->depth++;
	return true;
}

static void
gml_leave_recursion(GMLParser *p)
{
	if (!(p->options && p->options->check_stack) && p->depth > 0)
		p->depth--;
}

static inline bool
is_gml_element(xmlNodePtr xn, const char *gml_name)
{
	const char *colon_pos;
	const char *node_name;

	/* Not an element node, can't do anything */
	if (!xn || xn->type != XML_ELEMENT_NODE)
		return false;

	/* If there's a colon in the element name, */
	/* move past it before checking for equality with */
	/* the element name we are looking for */
	node_name = (const char *)xn->name;
	colon_pos = strchr(node_name, ':');
	if (colon_pos)
		node_name = colon_pos + 1;

	return strcmp(node_name, gml_name) == 0;
}

/* O(1) allocation-free namespace check on the element's resolved xmlNsPtr. */
static bool
is_gml_namespace(xmlNodePtr xnode, bool is_strict)
{
	if (!xnode || xnode->type != XML_ELEMENT_NODE)
		return !is_strict;
	if (xnode->ns && xnode->ns->prefix && xnode->ns->href)
		return !strcmp((const char *)xnode->ns->href, GML_NS) ||
		       !strcmp((const char *)xnode->ns->href, GML32_NS);
	return !is_strict;
}

static inline bool
is_gml_node(xmlNodePtr xnode)
{ return xnode && xnode->type == XML_ELEMENT_NODE && is_gml_namespace(xnode, false); }

static xmlNodePtr
gml_find_child(xmlNodePtr parent, const char *name1, const char *name2)
{
	for (xmlNodePtr xa = parent->children; xa; xa = xa->next)
	{
		if (!is_gml_node(xa))
			continue;
		if (is_gml_element(xa, name1) || (name2 && is_gml_element(xa, name2)))
			return xa;
	}
	return NULL;
}

/**
 * Retrieve a GML property from a node or NULL otherwise
 * Respect namespaces if present in the node element
 */
static xmlChar *
gmlGetProp(xmlNodePtr xnode, const char *charProp)
{
	xmlChar *value;
	const xmlChar *prop = (const xmlChar *)charProp;

	if (!is_gml_namespace(xnode, true))
		return xmlGetProp(xnode, prop);

	value = xmlGetNsProp(xnode, prop, (const xmlChar *)GML_NS);
	if (!value)
		value = xmlGetNsProp(xnode, prop, (const xmlChar *)GML32_NS);

	/* In last case try without explicit namespace */
	if (!value)
		value = xmlGetNoNsProp(xnode, prop);

	return value;
}

static bool
is_xlink(xmlNodePtr node)
{
	xmlChar *type = xmlGetNsProp(node, BAD_CAST "type", XLINK_NS);
	xmlChar *href =
	    type && !strcmp((const char *)type, "simple") ? xmlGetNsProp(node, BAD_CAST "href", XLINK_NS) : NULL;
	bool ok = href && href[0] == '#';

	xmlFree(type);
	xmlFree(href);
	return ok;
}

/**
 * Return an xmlNodePtr on a node referenced by an XLink or NULL otherwise
 */
static xmlNodePtr
get_xlink_node(GMLParser *p, xmlNodePtr xnode)
{
	char *id;
	xmlNsPtr *ns;
	xmlXPathContext *ctx;
	xmlXPathObject *xpath;
	xmlNodePtr ret_node;
	xmlChar *href;
	const char *frag;

	/* Sibling XLinks can expand exponentially without being circular. */
	if (++p->xlink_expansions > MAX_GML_XLINK_EXPANSIONS)
		return gml_error_null(p, "invalid GML representation", 2);

	href = xmlGetNsProp(xnode, BAD_CAST "href", XLINK_NS);
	if (!href || href[0] != '#')
	{
		if (href)
			xmlFree(href);
		return NULL;
	}
	frag = (const char *)href + 1; /* ignore '#' first char */

	if (xnode->ns && xnode->ns->prefix)
	{
		size_t need = (size_t)xmlStrlen(xnode->ns->prefix) * 2 + (size_t)xmlStrlen(xnode->name) +
			      (size_t)xmlStrlen(href) + sizeof("//:[@:id='']") + 1;
		id = lwalloc(need);
		/* XPath pattern looks like: //gml:point[@gml:id='p1'] */
		snprintf(id,
			 need,
			 "//%s:%s[@%s:id='%s']",
			 (const char *)xnode->ns->prefix,
			 (const char *)xnode->name,
			 (const char *)xnode->ns->prefix,
			 frag);
	}
	else
	{
		size_t need = (size_t)xmlStrlen(xnode->name) + (size_t)xmlStrlen(href) + sizeof("//[@id='']") + 1;
		id = lwalloc(need);
		snprintf(id, need, "//%s[@id='%s']", (const char *)xnode->name, frag);
	}

	ctx = xmlXPathNewContext(xnode->doc);
	if (!ctx)
	{
		xmlFree(href);
		lwfree(id);
		return NULL;
	}

	/* Handle namespaces */
	ns = xmlGetNsList(xnode->doc, xnode);
	if (ns)
	{
		for (xmlNsPtr *n = ns; *n; n++)
			xmlXPathRegisterNs(ctx, (*n)->prefix, (*n)->href);
		xmlFree(ns);
	}

	/* Execute XPath expression */
	xpath = xmlXPathEvalExpression(BAD_CAST id, ctx);
	lwfree(id);
	if (!xpath || !xpath->nodesetval || xpath->nodesetval->nodeNr != 1)
	{
		xmlFree(href);
		if (xpath)
			xmlXPathFreeObject(xpath);
		xmlXPathFreeContext(ctx);
		return NULL;
	}
	ret_node = xpath->nodesetval->nodeTab[0];
	xmlXPathFreeObject(xpath);
	xmlXPathFreeContext(ctx);

	/* Protection against circular calls */
	for (xmlNodePtr node = xnode; node && node->type == XML_ELEMENT_NODE; node = node->parent)
	{
		xmlChar *node_id = gmlGetProp(node, "id");
		if (node_id)
		{
			bool circular = !xmlStrcmp(node_id, BAD_CAST frag);
			xmlFree(node_id);
			if (circular)
			{
				xmlFree(href);
				return gml_error_null(p, "invalid GML representation", 2);
			}
		}
	}

	xmlFree(href);
	return ret_node;
}

static xmlNodePtr
gml_resolve_xlink(GMLParser *p, xmlNodePtr xnode)
{
	if (!is_xlink(xnode))
		return xnode;
	xnode = get_xlink_node(p, xnode);
	if (!xnode)
		return gml_error_null(p, "invalid GML representation", 30);
	return xnode;
}

static void
gml_destroy_proj(GMLParser *p)
{
	LWPROJ *lwp = p->projection;
	if (!lwp)
		return;
	p->projection = NULL;
	p->proj_in = SRID_UNKNOWN;
	p->proj_out = SRID_UNKNOWN;
	if (lwp->pj)
		proj_destroy(lwp->pj);
	lwfree(lwp);
}

static LWPROJ *
gml_get_proj(GMLParser *p, int32_t epsg_in, int32_t epsg_out)
{
	char text_in[24];
	char text_out[24];
	LWPROJ *lwp;

	if (epsg_out == SRID_UNKNOWN)
		return gml_error_null(p, "invalid GML representation", 3);
	if (p->projection && p->proj_in == epsg_in && p->proj_out == epsg_out)
		return p->projection;

	gml_destroy_proj(p);
	snprintf(text_in, sizeof(text_in), "EPSG:%d", epsg_in);
	snprintf(text_out, sizeof(text_out), "EPSG:%d", epsg_out);

	lwp = lwproj_from_str_ctx(gml_proj_context(p), text_in, text_out);
	if (!lwp)
		return gml_error_null(p, "Could not create LWPROJ*", 57);

	p->projection = lwp;
	p->proj_in = epsg_in;
	p->proj_out = epsg_out;
	return lwp;
}

static bool
gml_reproject_pa(GMLParser *p, POINTARRAY *pa, int32_t epsg_in, int32_t epsg_out)
{
	LWPROJ *lwp;

	if (epsg_in == SRID_UNKNOWN)
		return true;

	lwp = gml_get_proj(p, epsg_in, epsg_out);
	if (!lwp)
		return false;
	if (ptarray_transform(pa, lwp) == LW_FAILURE)
	{
		p->error_reported = true;
		return false;
	}
	return true;
}

static bool
gml_reproject_lwgeom(GMLParser *p, LWGEOM *geom, int32_t epsg_in, int32_t epsg_out)
{
	LWPROJ *lwp;

	if (epsg_in == SRID_UNKNOWN)
		return true;

	lwp = gml_get_proj(p, epsg_in, epsg_out);
	if (!lwp)
		return false;
	if (lwgeom_transform(geom, lwp) == LW_FAILURE)
	{
		p->error_reported = true;
		return false;
	}
	return true;
}

static bool
gml_lookup_srs_default(GMLParser *p, int32_t srid, bool authority_order, bool *reverse_axis)
{
	PJ_CONTEXT *ctx = gml_proj_context(p);
	char code[24];
	PJ *crs;
	bool friendly = true;

	snprintf(code, sizeof(code), "%d", srid);
	crs = proj_create_from_database(ctx, "EPSG", code, PJ_CATEGORY_CRS, 0, NULL);
	if (!crs)
		return false;

	if (authority_order)
	{
		bool determined = lwproj_crs_axis_order_is_gis_friendly(ctx, crs, &friendly);
		*reverse_axis = determined ? !friendly : false;
	}
	else
	{
		*reverse_axis = false;
	}

	proj_destroy(crs);
	return true;
}

static bool
gml_lookup_srs(GMLParser *p, gmlSrs *srs, bool authority_order)
{
	bool found;

	if (p->has_cached_srs && p->cached_srid == srs->srid && p->cached_auth_order == authority_order)
	{
		srs->reverse_axis = p->cached_reverse_axis;
		return true;
	}

	if (p->options && p->options->lookup_srs)
		found = p->options->lookup_srs(p->options->userdata, srs->srid, authority_order, &srs->reverse_axis);
	else
		found = gml_lookup_srs_default(p, srs->srid, authority_order, &srs->reverse_axis);

	if (found)
	{
		p->has_cached_srs = true;
		p->cached_srid = srs->srid;
		p->cached_auth_order = authority_order;
		p->cached_reverse_axis = srs->reverse_axis;
	}
	return found;
}

/**
 * Parse gml srsName attribute
 */
static bool
parse_gml_srs(GMLParser *p, xmlNodePtr xnode, gmlSrs *srs)
{
	xmlChar *srsname = NULL;
	bool honours_authority_axis_order = false;
	char sep = ':';
	const char *cursor;
	int64_t val = 0;

	srs->srid = SRID_UNKNOWN;
	srs->reverse_axis = false;

	for (xmlNodePtr node = xnode; node && node->type == XML_ELEMENT_NODE; node = node->parent)
	{
		srsname = gmlGetProp(node, "srsName");
		if (srsname)
			break;
	}

	if (!srsname)
	{
		srs->srid = SRID_UNKNOWN;
		srs->reverse_axis = false;
		return true;
	}

	/*
	 * Several srsName formats are supported:
	 *  cf WFS 1.1.0 -> 9.2 (p36)
	 *  cf ISO 19142:2009 -> 7.9.2.4.4 (p34)
	 *  cf RFC 5165 <http://tools.ietf.org/html/rfc5165>
	 *  cf CITE WFS-1.1 (GetFeature-tc17.2)
	 */
	if (!strncmp((const char *)srsname, "EPSG:", 5))
	{
		sep = ':';
		honours_authority_axis_order = false;
	}
	else if (!strncmp((const char *)srsname, "urn:ogc:def:crs:EPSG:", 21) ||
		 !strncmp((const char *)srsname, "urn:x-ogc:def:crs:EPSG:", 23) ||
		 !strncmp((const char *)srsname, "urn:EPSG:geographicCRS:", 23))
	{
		sep = ':';
		honours_authority_axis_order = true;
	}
	else if (!strncmp((const char *)srsname, "http://www.opengis.net/gml/srs/epsg.xml#", 40))
	{
		sep = '#';
		honours_authority_axis_order = false;
	}
	else
	{
		xmlFree(srsname);
		return gml_error_false(p, "unknown spatial reference system", 4);
	}

	/* Retrieve the last ':' or '#' char */
	cursor = (const char *)srsname;
	while (*cursor)
		cursor++;
	for (--cursor; *cursor != sep; cursor--)
	{
		if (!lw_ascii_isdigit((unsigned char)*cursor))
		{
			xmlFree(srsname);
			return gml_error_false(p, "unknown spatial reference system", 5);
		}
	}

	cursor++;
	if (!*cursor)
	{
		xmlFree(srsname);
		return gml_error_false(p, "unknown spatial reference system", 6);
	}

	for (; *cursor; cursor++)
	{
		val = val * 10 + (*cursor - '0');
		if (val > INT32_MAX)
		{
			xmlFree(srsname);
			return gml_error_false(p, "unknown spatial reference system", 6);
		}
	}
	xmlFree(srsname);

	srs->srid = (int32_t)val;
	if (srs->srid == SRID_UNKNOWN || !gml_lookup_srs(p, srs, honours_authority_axis_order))
		return gml_error_false(p, "unknown spatial reference system", 6);

	return true;
}

/**
 * Parse a string supposed to be a double
 */
static bool
parse_gml_double(GMLParser *p, const char *d, bool space_before, bool space_after, double *out)
{
	const char *q;
	int st;
	enum states
	{
		INIT = 0,
		NEED_DIG = 1,
		DIG = 2,
		NEED_DIG_DEC = 3,
		DIG_DEC = 4,
		EXP = 5,
		NEED_DIG_EXP = 6,
		DIG_EXP = 7,
		END = 8
	};

	if (space_before)
		while (isspace((unsigned char)*d))
			d++;

	for (st = INIT, q = d; *q; q++)
	{
		unsigned char ch = (unsigned char)*q;
		if (isdigit(ch))
		{
			if (st == INIT || st == NEED_DIG)
				st = DIG;
			else if (st == NEED_DIG_DEC)
				st = DIG_DEC;
			else if (st == NEED_DIG_EXP || st == EXP)
				st = DIG_EXP;
			else if (st != DIG && st != DIG_DEC && st != DIG_EXP)
				return gml_error_false(p, "invalid GML representation", 7);
		}
		else if (ch == '.')
		{
			if (st == DIG)
				st = NEED_DIG_DEC;
			else
				return gml_error_false(p, "invalid GML representation", 8);
		}
		else if (ch == '-' || ch == '+')
		{
			if (st == INIT)
				st = NEED_DIG;
			else if (st == EXP)
				st = NEED_DIG_EXP;
			else
				return gml_error_false(p, "invalid GML representation", 9);
		}
		else if (ch == 'e' || ch == 'E')
		{
			if (st == DIG || st == DIG_DEC)
				st = EXP;
			else
				return gml_error_false(p, "invalid GML representation", 10);
		}
		else if (isspace(ch))
		{
			if (!space_after)
				return gml_error_false(p, "invalid GML representation", 11);
			if (st == DIG || st == DIG_DEC || st == DIG_EXP || st == NEED_DIG_DEC)
				st = END;
			else if (st != END)
				return gml_error_false(p, "invalid GML representation", 12);
		}
		else
		{
			return gml_error_false(p, "invalid GML representation", 13);
		}
	}

	if (st != DIG && st != NEED_DIG_DEC && st != DIG_DEC && st != DIG_EXP && st != END)
		return gml_error_false(p, "invalid GML representation", 14);

	*out = atof(d);
	return true;
}

static bool
gml_read_sep_prop(GMLParser *p, xmlNodePtr xnode, const char *name, char def, int err_code, char *out)
{
	xmlChar *prop = gmlGetProp(xnode, name);
	if (!prop)
	{
		*out = def;
		return true;
	}
	if (xmlStrlen(prop) > 1 || isdigit((unsigned char)prop[0]))
	{
		xmlFree(prop);
		return gml_error_false(p, "invalid GML representation", err_code);
	}
	*out = (char)prop[0];
	xmlFree(prop);
	return true;
}

static bool
parse_gml_coord_dim(GMLParser *p, const char *tok, int dim, bool space_before, POINT4D *pt)
{
	if (dim == 1)
		return parse_gml_double(p, tok, space_before, true, &pt->x);
	if (dim == 2)
		return parse_gml_double(p, tok, space_before, true, &pt->y);
	if (dim == 3)
		return parse_gml_double(p, tok, space_before, true, &pt->z);
	return true;
}

/**
 * Parse gml:coordinates
 */
static bool
parse_gml_coordinates(GMLParser *p, xmlNodePtr xnode, POINTARRAY *dpa, bool *hasz)
{
	char cs, ts, dec;
	int gml_dims;
	char *cur, *q;
	bool digit;
	bool ok = true;
	POINT4D pt = {0};

	if (!gml_read_sep_prop(p, xnode, "ts", ' ', 15, &ts) || !gml_read_sep_prop(p, xnode, "cs", ',', 16, &cs) ||
	    !gml_read_sep_prop(p, xnode, "decimal", '.', 17, &dec))
		return false;

	if (cs == ts || cs == dec || ts == dec)
		return gml_error_false(p, "invalid GML representation", 18);

	gml_clear_scratch(p);
	p->scratch = xmlNodeGetContent(xnode);
	if (!p->scratch)
		return gml_error_false(p, "invalid GML representation", 19);

	cur = (char *)p->scratch;
	while (isspace((unsigned char)*cur))
		cur++;
	for (q = cur, gml_dims = 0, digit = false; ok && *cur; cur++)
	{
		if (isdigit((unsigned char)*cur))
			digit = true;

		if (*cur == cs)
		{
			*cur = '\0';
			gml_dims++;

			if (*(cur + 1) == '\0')
			{
				gml_error_false(p, "invalid GML representation", 19);
				ok = false;
			}
			else if (gml_dims <= 2 && !parse_gml_coord_dim(p, q, gml_dims, false, &pt))
				ok = false;

			q = cur + 1;
		}
		else if (digit && (*cur == ts || *(cur + 1) == '\0'))
		{
			if (*cur == ts)
				*cur = '\0';
			gml_dims++;

			if (gml_dims < 2 || gml_dims > 3)
			{
				gml_error_false(p, "invalid GML representation", 20);
				ok = false;
			}
			else if (!parse_gml_coord_dim(p, q, gml_dims, false, &pt))
				ok = false;
			else
			{
				if (gml_dims == 2)
					*hasz = false;
				if (ptarray_append_point(dpa, &pt, LW_TRUE) == LW_FAILURE)
				{
					gml_error_false(p, "invalid GML representation", 20);
					ok = false;
				}
			}
			digit = false;
			q = cur + 1;
			gml_dims = 0;
		}
		else if (*cur == dec && dec != '.')
		{
			*cur = '.';
		}
	}

	gml_clear_scratch(p);
	return ok;
}

static bool
parse_gml_coord(GMLParser *p, xmlNodePtr xnode, POINTARRAY *dpa, bool *hasz)
{
	static const char *const axes[3] = {"X", "Y", "Z"};
	bool seen[3] = {false, false, false};
	double vals[3] = {0.0, 0.0, 0.0};
	POINT4D pt = {0};

	for (xmlNodePtr xyz = xnode->children; xyz; xyz = xyz->next)
	{
		if (!is_gml_node(xyz))
			continue;

		for (uint32_t i = 0; i < 3; i++)
		{
			xmlChar *c;
			bool ok;

			if (!is_gml_element(xyz, axes[i]))
				continue;
			if (seen[i])
				return gml_error_false(p, "invalid GML representation", (int)(21 + i));
			c = xmlNodeGetContent(xyz);
			ok = c && parse_gml_double(p, (const char *)c, true, true, &vals[i]);
			xmlFree(c);
			if (!ok)
				return false;
			seen[i] = true;
			break;
		}
	}

	if (!seen[0] || !seen[1])
		return gml_error_false(p, "invalid GML representation", 24);
	pt.x = vals[0];
	pt.y = vals[1];
	pt.z = vals[2];
	if (!seen[2])
		*hasz = false;

	if (ptarray_append_point(dpa, &pt, LW_FALSE) == LW_FAILURE)
		return gml_error_false(p, "invalid GML representation", 24);

	return true;
}

static bool
gml_read_srs_dimension(GMLParser *p, xmlNodePtr xnode, int err_code, int *dim_out)
{
	xmlChar *dimension = gmlGetProp(xnode, "srsDimension");
	int dim;

	if (!dimension) /* in GML 3.0.0 it was dimension */
		dimension = gmlGetProp(xnode, "dimension");
	if (!dimension)
	{
		*dim_out = 2; /* We assume that we are in 2D */
		return true;
	}
	dim = atoi((const char *)dimension);
	xmlFree(dimension);
	if (dim < 2 || dim > 3)
		return gml_error_false(p, "invalid GML representation", err_code);
	*dim_out = dim;
	return true;
}

static bool
parse_gml_pos_values(GMLParser *p, char *pos, POINT4D *pt, int *gml_dim)
{
	char *tok;
	bool digit;

	for (tok = pos, *gml_dim = 0, digit = false; *pos; pos++)
	{
		if (isdigit((unsigned char)*pos))
			digit = true;
		if (digit && (*pos == ' ' || *(pos + 1) == '\0'))
		{
			if (*pos == ' ')
				*pos = '\0';
			(*gml_dim)++;
			if (*gml_dim == 1 && !parse_gml_double(p, tok, true, true, &pt->x))
				return false;
			else if (*gml_dim == 2 && !parse_gml_double(p, tok, true, true, &pt->y))
				return false;
			else if (*gml_dim == 3 && !parse_gml_double(p, tok, true, true, &pt->z))
				return false;

			tok = pos + 1;
			digit = false;
		}
	}
	return true;
}

static bool
parse_gml_pos(GMLParser *p, xmlNodePtr xnode, POINTARRAY *dpa, bool *hasz)
{
	int dim;
	int gml_dim = 0;
	char *pos;
	bool ok;
	POINT4D pt = {0, 0, 0, 0};

	if (!gml_read_srs_dimension(p, xnode, 25, &dim))
		return false;
	if (dim == 2)
		*hasz = false;

	gml_clear_scratch(p);
	p->scratch = xmlNodeGetContent(xnode);
	if (!p->scratch)
		return gml_error_false(p, "invalid GML representation", 26);

	pos = (char *)p->scratch;
	while (isspace((unsigned char)*pos))
		pos++;

	ok = parse_gml_pos_values(p, pos, &pt, &gml_dim);
	gml_clear_scratch(p);
	if (!ok)
		return false;

	if (gml_dim == 2)
		*hasz = false;
	if (gml_dim < 2 || gml_dim > 3 || gml_dim != dim)
		return gml_error_false(p, "invalid GML representation", 26);

	if (ptarray_append_point(dpa, &pt, LW_FALSE) == LW_FAILURE)
		return gml_error_false(p, "invalid GML representation", 26);

	return true;
}

static bool
parse_gml_poslist(GMLParser *p, xmlNodePtr xnode, POINTARRAY *dpa, bool *hasz)
{
	char *poslist, *tok;
	int dim, gml_dim;
	POINT4D pt = {0, 0, 0, 0};
	bool digit;
	bool ok = true;

	if (!gml_read_srs_dimension(p, xnode, 27, &dim))
		return false;
	if (dim == 2)
		*hasz = false;

	gml_clear_scratch(p);
	p->scratch = xmlNodeGetContent(xnode);
	if (!p->scratch)
		return gml_error_false(p, "invalid GML representation", 28);

	poslist = (char *)p->scratch;
	while (isspace((unsigned char)*poslist))
		poslist++;
	for (tok = poslist, gml_dim = 0, digit = false; ok && *poslist; poslist++)
	{
		if (isdigit((unsigned char)*poslist))
			digit = true;
		if (digit && (*poslist == ' ' || *(poslist + 1) == '\0'))
		{
			if (*poslist == ' ')
				*poslist = '\0';

			gml_dim++;
			if (gml_dim <= 3 && !parse_gml_coord_dim(p, tok, gml_dim, true, &pt))
				ok = false;
			else if (gml_dim == dim)
			{
				if (ptarray_append_point(dpa, &pt, LW_TRUE) == LW_FAILURE)
				{
					gml_error_false(p, "invalid GML representation", 28);
					ok = false;
				}
				pt.x = pt.y = pt.z = pt.m = 0.0;
				gml_dim = 0;
			}
			else if (*(poslist + 1) == '\0')
			{
				gml_error_false(p, "invalid GML representation", 28);
				ok = false;
			}

			tok = poslist + 1;
			digit = false;
		}
	}

	gml_clear_scratch(p);
	return ok;
}

static POINTARRAY *parse_gml_data(GMLParser *p, xmlNodePtr xnode);

static bool
parse_gml_point_property(GMLParser *p, xmlNodePtr xa, POINTARRAY *pa)
{
	xmlNodePtr xb = gml_find_child(xa, "Point", NULL);
	gmlSrs srs;
	POINTARRAY *tmp_pa;
	POINT4D pt;

	if (!xb)
		return gml_error_false(p, "invalid GML representation", 29);

	xb = gml_resolve_xlink(p, xb);
	if (!xb || !xb->children)
		return gml_error_false(p, "invalid GML representation", 30);

	tmp_pa = parse_gml_data(p, xb->children);
	if (!tmp_pa)
		return false;
	if (tmp_pa->npoints != 1)
	{
		ptarray_free(tmp_pa);
		return gml_error_false(p, "invalid GML representation", 31);
	}
	if (!parse_gml_srs(p, xb, &srs))
	{
		ptarray_free(tmp_pa);
		return false;
	}
	if (srs.reverse_axis)
		tmp_pa = ptarray_flip_coordinates(tmp_pa);
	if (p->root_srid == SRID_UNKNOWN)
		p->root_srid = srs.srid;
	else if (srs.srid != p->root_srid && !gml_reproject_pa(p, tmp_pa, srs.srid, p->root_srid))
	{
		ptarray_free(tmp_pa);
		return false;
	}
	getPoint4d_p(tmp_pa, 0, &pt);
	ptarray_free(tmp_pa);
	if (ptarray_append_point(pa, &pt, LW_TRUE) == LW_FAILURE)
	{
		p->error_reported = true;
		return false;
	}
	return true;
}

static POINTARRAY *
parse_gml_data(GMLParser *p, xmlNodePtr xnode)
{
	POINTARRAY *pa = NULL;
	bool ok = true;

	/* XLink cycles can recurse through pointProperty without parse_gml(). */
	if (!gml_enter_recursion(p))
		return NULL;

	for (xmlNodePtr xa = xnode; ok && xa; xa = xa->next)
	{
		if (!is_gml_node(xa) || !xa->name)
			continue;

		if (is_gml_element(xa, "pos"))
		{
			if (!pa)
				pa = ptarray_construct_empty(1, 0, 4);
			ok = parse_gml_pos(p, xa, pa, &p->hasz);
		}
		else if (is_gml_element(xa, "posList"))
		{
			if (!pa)
				pa = ptarray_construct_empty(1, 0, 4);
			ok = parse_gml_poslist(p, xa, pa, &p->hasz);
		}
		else if (is_gml_element(xa, "coordinates"))
		{
			if (!pa)
				pa = ptarray_construct_empty(1, 0, 4);
			ok = parse_gml_coordinates(p, xa, pa, &p->hasz);
		}
		else if (is_gml_element(xa, "coord"))
		{
			if (!pa)
				pa = ptarray_construct_empty(1, 0, 4);
			ok = parse_gml_coord(p, xa, pa, &p->hasz);
		}
		else if (is_gml_element(xa, "pointRep") || is_gml_element(xa, "pointProperty"))
		{
			if (!pa)
				pa = ptarray_construct_empty(1, 0, 4);
			ok = parse_gml_point_property(p, xa, pa);
		}
	}

	gml_leave_recursion(p);

	if (!ok || !pa || !pa->npoints)
	{
		if (pa)
			ptarray_free(pa);
		if (ok)
			gml_error_null(p, "invalid GML representation", 32);
		return NULL;
	}

	return pa;
}

/**
 * Parse GML Point / LineString (2.1.2, 3.1.1)
 */
static LWGEOM *
parse_gml_point_or_line(GMLParser *p, xmlNodePtr xnode, bool is_point)
{
	gmlSrs srs;
	POINTARRAY *pa;

	xnode = gml_resolve_xlink(p, xnode);
	if (!xnode)
		return NULL;

	if (!xnode->children)
		return is_point ? lwpoint_as_lwgeom(lwpoint_construct_empty(p->root_srid, 0, 0))
				: lwline_as_lwgeom(lwline_construct_empty(p->root_srid, 0, 0));

	pa = parse_gml_data(p, xnode->children);
	if (!pa)
		return NULL;
	if (is_point ? (pa->npoints != 1) : (pa->npoints < 2))
	{
		ptarray_free(pa);
		return gml_error_null(p, "invalid GML representation", is_point ? 34 : 36);
	}

	if (!parse_gml_srs(p, xnode, &srs))
	{
		ptarray_free(pa);
		return NULL;
	}
	if (srs.reverse_axis)
		pa = ptarray_flip_coordinates(pa);
	if (!p->root_srid)
	{
		p->root_srid = srs.srid;
		return is_point ? (LWGEOM *)lwpoint_construct(p->root_srid, NULL, pa)
				: (LWGEOM *)lwline_construct(p->root_srid, NULL, pa);
	}
	if (srs.srid != p->root_srid && !gml_reproject_pa(p, pa, srs.srid, p->root_srid))
	{
		ptarray_free(pa);
		return NULL;
	}
	return is_point ? (LWGEOM *)lwpoint_construct(SRID_UNKNOWN, NULL, pa)
			: (LWGEOM *)lwline_construct(SRID_UNKNOWN, NULL, pa);
}

static bool
gml_check_interpolation(GMLParser *p, xmlNodePtr xnode, const char *expected, int err_code)
{
	xmlChar *interpolation = gmlGetProp(xnode, "interpolation");
	if (interpolation)
	{
		bool mismatch = strcmp((const char *)interpolation, expected) != 0;
		xmlFree(interpolation);
		if (mismatch)
			return gml_error_false(p, "invalid GML representation", err_code);
	}
	return true;
}

/**
 * Parse GML Curve segment (3.1.1)
 */
static LWGEOM *
parse_gml_curve_segment(GMLParser *p, xmlNodePtr xnode, bool *matched)
{
	POINTARRAY *pa;

	*matched = false;

	if (is_gml_element(xnode, "LineStringSegment"))
	{
		*matched = true;
		if (!gml_check_interpolation(p, xnode, "linear", 38))
			return NULL;

		pa = parse_gml_data(p, xnode->children);
		if (!pa)
			return NULL;
		if (pa->npoints < 2)
		{
			ptarray_free(pa);
			return gml_error_null(p, "invalid GML representation", 39);
		}
		return lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, pa));
	}

	if (is_gml_element(xnode, "ArcString"))
	{
		*matched = true;
		if (!gml_check_interpolation(p, xnode, "circularArc3Points", 38))
			return NULL;

		pa = parse_gml_data(p, xnode->children);
		if (!pa)
			return NULL;
		if (pa->npoints < 3 || pa->npoints % 2 == 0)
		{
			ptarray_free(pa);
			return gml_error_null(p, "invalid GML representation", 39);
		}
		return lwcircstring_as_lwgeom(lwcircstring_construct(SRID_UNKNOWN, NULL, pa));
	}

	return NULL;
}

static int
gml_curve_endpoint(const LWGEOM *geom, POINT4D *pt)
{
	if (!geom || lwgeom_is_empty(geom))
		return LW_FAILURE;

	if (geom->type == COMPOUNDTYPE)
	{
		const LWCOMPOUND *compound = (const LWCOMPOUND *)geom;
		return gml_curve_endpoint(compound->geoms[compound->ngeoms - 1], pt);
	}

	if (geom->type == LINETYPE || geom->type == CIRCSTRINGTYPE)
	{
		const LWLINE *line = (const LWLINE *)geom;
		if (!line->points || line->points->npoints < 1)
			return LW_FAILURE;
		return getPoint4d_p(line->points, line->points->npoints - 1, pt) ? LW_SUCCESS : LW_FAILURE;
	}

	return LW_FAILURE;
}

static bool
gml_curve_points_equal(const POINT4D *a, const POINT4D *b, bool hasz)
{
	if (a->x != b->x || a->y != b->y)
		return false;

	if (hasz && a->z != b->z)
		return false;

	return true;
}

static bool
gml_compound_add_curve_component(GMLParser *p, LWCOMPOUND *compound, LWGEOM *segment)
{
	if (segment->type == COMPOUNDTYPE)
	{
		LWCOMPOUND *nested = (LWCOMPOUND *)segment;

		for (uint32_t i = 0; i < nested->ngeoms; i++)
		{
			LWGEOM *child = nested->geoms[i];
			nested->geoms[i] = NULL;
			if (!gml_compound_add_curve_component(p, compound, child))
			{
				for (uint32_t j = i + 1; j < nested->ngeoms; j++)
				{
					lwgeom_free(nested->geoms[j]);
					nested->geoms[j] = NULL;
				}
				nested->ngeoms = 0;
				lwgeom_free(segment);
				return false;
			}
		}

		nested->ngeoms = 0;
		lwgeom_free(segment);
		return true;
	}

	if (compound->ngeoms > 0)
	{
		POINT4D first, last;
		bool hasz = lwgeom_has_z(lwcompound_as_lwgeom(compound));

		if (lwgeom_startpoint(segment, &first) == LW_FAILURE ||
		    gml_curve_endpoint(compound->geoms[compound->ngeoms - 1], &last) == LW_FAILURE ||
		    !gml_curve_points_equal(&first, &last, hasz))
		{
			lwgeom_free(segment);
			return gml_error_false(p, "invalid GML representation", 41);
		}
	}

	if (lwcompound_add_lwgeom(compound, segment) == LW_FAILURE)
	{
		lwgeom_free(segment);
		return gml_error_false(p, "invalid GML representation", 41);
	}
	return true;
}

/* Consumes segments on both success and failure. */
static LWGEOM *
gml_curve_segments_to_lwgeom(GMLParser *p, LWCOLLECTION *segments)
{
	bool has_curve = false;

	if (!segments->ngeoms)
	{
		lwcollection_free(segments);
		return gml_error_null(p, "invalid GML representation", 40);
	}

	for (uint32_t i = 0; i < segments->ngeoms; i++)
	{
		/* an empty segment has no endpoint to join to its neighbours */
		if (lwgeom_is_empty(segments->geoms[i]))
		{
			lwcollection_free(segments);
			return gml_error_null(p, "invalid GML representation", 41);
		}
		if (segments->geoms[i]->type != LINETYPE)
			has_curve = true;
	}

	if (segments->ngeoms == 1)
	{
		LWGEOM *only = segments->geoms[0];
		segments->ngeoms = 0;
		lwcollection_free(segments);
		return only;
	}

	if (!has_curve)
	{
		LWLINE *line = (LWLINE *)segments->geoms[0];
		POINTARRAY *pa = line->points;
		size_t point_size = p->hasz ? sizeof(POINT3D) : sizeof(POINT2D);
		line->points = NULL;

		for (uint32_t i = 1; i < segments->ngeoms; i++)
		{
			LWLINE *next = (LWLINE *)segments->geoms[i];
			if (memcmp(getPoint_internal(pa, pa->npoints - 1),
				   getPoint_internal(next->points, 0),
				   point_size) != 0 ||
			    ptarray_append_ptarray(pa, next->points, 0.0) == LW_FAILURE)
			{
				ptarray_free(pa);
				lwcollection_free(segments);
				return gml_error_null(p, "invalid GML representation", 41);
			}
		}
		lwcollection_free(segments);
		return lwline_as_lwgeom(lwline_construct(p->root_srid, NULL, pa));
	}
	else
	{
		LWCOMPOUND *compound = lwcompound_construct_empty(p->root_srid, p->hasz, 0);
		for (uint32_t i = 0; i < segments->ngeoms; i++)
		{
			LWGEOM *seg = segments->geoms[i];
			segments->geoms[i] = NULL;
			if (!gml_compound_add_curve_component(p, compound, seg))
			{
				lwgeom_free(lwcompound_as_lwgeom(compound));
				for (uint32_t j = i + 1; j < segments->ngeoms; j++)
					lwgeom_free(segments->geoms[j]);
				segments->ngeoms = 0;
				lwcollection_free(segments);
				return NULL;
			}
		}
		segments->ngeoms = 0;
		lwcollection_free(segments);
		return lwcompound_as_lwgeom(compound);
	}
}

static bool
gml_apply_srs_geom(GMLParser *p, xmlNodePtr xnode, LWGEOM *geom)
{
	gmlSrs srs;

	if (!parse_gml_srs(p, xnode, &srs))
	{
		lwgeom_free(geom);
		return false;
	}
	if (srs.reverse_axis)
		lwgeom_swap_ordinates(geom, LWORD_X, LWORD_Y);
	if (srs.srid != p->root_srid && p->root_srid != SRID_UNKNOWN &&
	    !gml_reproject_lwgeom(p, geom, srs.srid, p->root_srid))
	{
		lwgeom_free(geom);
		return false;
	}
	geom->srid = p->root_srid;
	return true;
}

static LWGEOM *
parse_gml_curve(GMLParser *p, xmlNodePtr xnode)
{
	xmlNodePtr xa;
	LWCOLLECTION *segments;
	LWGEOM *geom;

	xnode = gml_resolve_xlink(p, xnode);
	if (!xnode)
		return NULL;

	xa = gml_find_child(xnode, "segments", NULL);
	if (!xa)
		return gml_error_null(p, "invalid GML representation", 37);

	segments = lwcollection_construct_empty(COLLECTIONTYPE, p->root_srid, 1, 0);
	for (xa = xa->children; xa; xa = xa->next)
	{
		bool matched = false;
		LWGEOM *segment;

		if (!is_gml_node(xa))
			continue;

		segment = parse_gml_curve_segment(p, xa, &matched);
		if (!segment)
		{
			if (matched)
			{
				lwcollection_free(segments);
				return NULL;
			}
			continue;
		}
		if (!gml_add_child_to_collection(p, (LWGEOM **)&segments, segment))
			return NULL;
	}

	geom = gml_curve_segments_to_lwgeom(p, segments);
	if (!geom || !gml_apply_srs_geom(p, xnode, geom))
		return NULL;
	return geom;
}

/**
 * Parse GML LinearRing (3.1.1)
 */
static LWGEOM *
parse_gml_linearring(GMLParser *p, xmlNodePtr xnode)
{
	gmlSrs srs;
	POINTARRAY **ppa;

	xnode = gml_resolve_xlink(p, xnode);
	if (!xnode)
		return NULL;
	if (!parse_gml_srs(p, xnode, &srs))
		return NULL;

	ppa = lwalloc(sizeof(POINTARRAY *));
	ppa[0] = parse_gml_data(p, xnode->children);
	if (!ppa[0])
	{
		lwfree(ppa);
		return NULL;
	}

	if (ppa[0]->npoints < 4 || (!p->hasz && !ptarray_is_closed_2d(ppa[0])) ||
	    (p->hasz && !ptarray_is_closed_3d(ppa[0])))
	{
		ptarray_free(ppa[0]);
		lwfree(ppa);
		return gml_error_null(p, "invalid GML representation", 42);
	}

	if (srs.reverse_axis)
		ppa[0] = ptarray_flip_coordinates(ppa[0]);

	if (srs.srid != p->root_srid && p->root_srid != SRID_UNKNOWN &&
	    !gml_reproject_pa(p, ppa[0], srs.srid, p->root_srid))
	{
		ptarray_free(ppa[0]);
		lwfree(ppa);
		return NULL;
	}

	return (LWGEOM *)lwpoly_construct(p->root_srid, NULL, 1, ppa);
}

/**
 * Parse GML Polygon (2.1.2, 3.1.1)
 */
static bool
gml_validate_ring_geom(GMLParser *p, LWGEOM *ring, bool hasz, int error_code)
{
	POINT4D first, last;
	uint32_t vertices_needed = ring->type == LINETYPE ? 4 : 3;

	if (lwgeom_count_vertices(ring) < vertices_needed || lwgeom_startpoint(ring, &first) == LW_FAILURE ||
	    gml_curve_endpoint(ring, &last) == LW_FAILURE || !gml_curve_points_equal(&first, &last, hasz))
		return gml_error_false(p, "invalid GML representation", error_code);
	return true;
}

static LWGEOM *
parse_gml_linearring_as_lwgeom(GMLParser *p, xmlNodePtr xnode)
{
	POINTARRAY *pa = parse_gml_data(p, xnode->children);
	LWGEOM *ring;

	if (!pa)
		return NULL;
	ring = lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, pa));
	if (!gml_apply_srs_geom(p, xnode, ring))
		return NULL;
	if (!gml_validate_ring_geom(p, ring, p->hasz, 43))
	{
		lwgeom_free(ring);
		return NULL;
	}
	return ring;
}

static bool
gml_append_curved_member(GMLParser *p, xmlNodePtr node, uint8_t linear_type, LWCOLLECTION **col, bool *has_curve)
{
	LWGEOM *member = parse_gml(p, node);
	if (has_curve && member && member->type != linear_type)
		*has_curve = true;
	return gml_add_child_to_collection(p, (LWGEOM **)col, member);
}

static bool
gml_collect_curved_members(GMLParser *p,
			   xmlNodePtr xnode,
			   const char *members_tag,
			   const char *member_tag,
			   const char *direct1,
			   const char *direct2,
			   uint8_t linear_type,
			   LWCOLLECTION **col,
			   bool *has_curve)
{
	for (xmlNodePtr xa = xnode->children; xa; xa = xa->next)
	{
		if (!is_gml_node(xa))
			continue;
		if (is_gml_element(xa, members_tag))
		{
			for (xmlNodePtr xb = xa->children; xb; xb = xb->next)
			{
				if (is_gml_node(xb) && !gml_append_curved_member(p, xb, linear_type, col, has_curve))
					return false;
			}
		}
		else if ((is_gml_element(xa, member_tag) && xa->children) ||
			 (direct1 && (is_gml_element(xa, direct1) || is_gml_element(xa, direct2))))
		{
			xmlNodePtr target = is_gml_element(xa, member_tag) ? xa->children : xa;
			if (!gml_append_curved_member(p, target, linear_type, col, has_curve))
				return false;
		}
	}
	return true;
}

static LWGEOM *
parse_gml_ring(GMLParser *p, xmlNodePtr xnode)
{
	LWCOLLECTION *segments;
	LWGEOM *ring;

	xnode = gml_resolve_xlink(p, xnode);
	if (!xnode)
		return NULL;

	segments = lwcollection_construct_empty(COLLECTIONTYPE, p->root_srid, 1, 0);
	if (!gml_collect_curved_members(p, xnode, "curveMembers", "curveMember", NULL, NULL, LINETYPE, &segments, NULL))
		return NULL;

	if (!segments->ngeoms)
	{
		lwcollection_free(segments);
		return gml_error_null(p, "invalid GML representation", 43);
	}

	ring = gml_curve_segments_to_lwgeom(p, segments);
	if (!ring)
		return NULL;

	if (!gml_validate_ring_geom(p, ring, p->hasz, 43))
	{
		lwgeom_free(ring);
		return NULL;
	}

	return ring;
}

static bool
gml_collect_polygon_rings(GMLParser *p,
			  xmlNodePtr xnode,
			  const char *tag1,
			  const char *tag2,
			  bool is_exterior,
			  LWCOLLECTION **rings,
			  bool *has_curve_ring)
{
	for (xmlNodePtr xa = xnode->children; xa; xa = xa->next)
	{
		if (!is_gml_node(xa) || !(is_gml_element(xa, tag1) || is_gml_element(xa, tag2)))
			continue;

		for (xmlNodePtr xb = xa->children; xb; xb = xb->next)
		{
			LWGEOM *ring;
			if (!is_gml_node(xb) || !(is_gml_element(xb, "LinearRing") || is_gml_element(xb, "Ring")))
				continue;

			ring =
			    is_gml_element(xb, "Ring") ? parse_gml_ring(p, xb) : parse_gml_linearring_as_lwgeom(p, xb);
			if (!ring)
			{
				lwcollection_free(*rings);
				*rings = NULL;
				return false;
			}
			if (is_exterior && (*rings)->ngeoms > 0)
			{
				lwgeom_free((*rings)->geoms[0]);
				(*rings)->geoms[0] = ring;
			}
			else if (!gml_add_child_to_collection(p, (LWGEOM **)rings, ring))
				return false;

			if (is_exterior || ring->type != LINETYPE)
				*has_curve_ring = (ring->type != LINETYPE);
		}
	}
	return true;
}

static LWGEOM *
parse_gml_polygon(GMLParser *p, xmlNodePtr xnode)
{
	gmlSrs srs;
	LWGEOM *geom;
	LWCOLLECTION *rings;
	bool has_curve_ring = false;

	xnode = gml_resolve_xlink(p, xnode);
	if (!xnode)
		return NULL;

	if (!xnode->children)
		return lwpoly_as_lwgeom(lwpoly_construct_empty(p->root_srid, 0, 0));

	if (!parse_gml_srs(p, xnode, &srs))
		return NULL;

	rings = lwcollection_construct_empty(COLLECTIONTYPE, p->root_srid, 1, 0);

	/* Polygon exterior: GML 2.1.2 outerBoundaryIs / GML 3.1.1 exterior */
	if (!gml_collect_polygon_rings(p, xnode, "outerBoundaryIs", "exterior", true, &rings, &has_curve_ring))
		return NULL;
	if (!rings->ngeoms || !rings->geoms[0])
	{
		lwcollection_free(rings);
		return gml_error_null(p, "invalid GML representation", 43);
	}

	/* Polygon interior: GML 2.1.2 innerBoundaryIs / GML 3.1.1 interior */
	if (!gml_collect_polygon_rings(p, xnode, "innerBoundaryIs", "interior", false, &rings, &has_curve_ring))
		return NULL;

	if (has_curve_ring)
	{
		LWCURVEPOLY *curvepoly = lwcurvepoly_construct_empty(
		    p->root_srid, FLAGS_GET_Z(rings->geoms[0]->flags), FLAGS_GET_M(rings->geoms[0]->flags));

		for (uint32_t i = 0; i < rings->ngeoms; i++)
		{
			LWGEOM *r = rings->geoms[i];
			rings->geoms[i] = NULL;
			if (lwcurvepoly_add_ring(curvepoly, r) == LW_FAILURE)
			{
				lwgeom_free(r);
				lwgeom_free(lwcurvepoly_as_lwgeom(curvepoly));
				for (uint32_t j = i + 1; j < rings->ngeoms; j++)
					lwgeom_free(rings->geoms[j]);
				rings->ngeoms = 0;
				lwcollection_free(rings);
				return gml_error_null(p, "invalid GML representation", 43);
			}
		}
		rings->ngeoms = 0;
		lwcollection_free(rings);
		geom = lwcurvepoly_as_lwgeom(curvepoly);
	}
	else
	{
		uint32_t nrings = rings->ngeoms;
		POINTARRAY **ppa = lwalloc(sizeof(POINTARRAY *) * nrings);

		for (uint32_t i = 0; i < nrings; i++)
		{
			LWLINE *line = (LWLINE *)rings->geoms[i];
			ppa[i] = line->points;
			line->points = NULL;
		}
		lwcollection_free(rings);
		geom = (LWGEOM *)lwpoly_construct(p->root_srid, NULL, nrings, ppa);
	}

	return geom;
}

/**
 * Parse GML Triangle (3.1.1)
 */
static LWGEOM *
parse_gml_triangle(GMLParser *p, xmlNodePtr xnode)
{
	gmlSrs srs;
	POINTARRAY *pa = NULL;

	xnode = gml_resolve_xlink(p, xnode);
	if (!xnode)
		return NULL;

	if (!xnode->children)
		return lwtriangle_as_lwgeom(lwtriangle_construct_empty(p->root_srid, 0, 0));

	/* GML SF is restricted to planar interpolation */
	if (!gml_check_interpolation(p, xnode, "planar", 45))
		return NULL;

	if (!parse_gml_srs(p, xnode, &srs))
		return NULL;

	for (xmlNodePtr xa = xnode->children; xa; xa = xa->next)
	{
		if (!is_gml_node(xa) || !is_gml_element(xa, "exterior"))
			continue;

		for (xmlNodePtr xb = xa->children; xb; xb = xb->next)
		{
			POINTARRAY *cand;
			if (!is_gml_node(xb) || !is_gml_element(xb, "LinearRing"))
				continue;

			cand = parse_gml_data(p, xb->children);
			if (!cand)
			{
				if (pa)
					ptarray_free(pa);
				return NULL;
			}

			if (cand->npoints != 4 || (!p->hasz && !ptarray_is_closed_2d(cand)) ||
			    (p->hasz && !ptarray_is_closed_3d(cand)))
			{
				ptarray_free(cand);
				if (pa)
					ptarray_free(pa);
				return gml_error_null(p, "invalid GML representation", 46);
			}

			if (srs.reverse_axis)
				cand = ptarray_flip_coordinates(cand);
			if (pa)
				ptarray_free(pa);
			pa = cand;
		}
	}

	/* Exterior Ring is mandatory */
	if (!pa)
		return gml_error_null(p, "invalid GML representation", 47);

	if (srs.srid != p->root_srid && p->root_srid != SRID_UNKNOWN &&
	    !gml_reproject_pa(p, pa, srs.srid, p->root_srid))
	{
		ptarray_free(pa);
		return NULL;
	}

	return (LWGEOM *)lwtriangle_construct(p->root_srid, NULL, pa);
}

/**
 * Parse GML PolygonPatch (3.1.1)
 */
static LWGEOM *
parse_gml_patch(GMLParser *p, xmlNodePtr xnode)
{
	LWGEOM *geom;

	/* PolygonPatch */
	if (!is_gml_element(xnode, "PolygonPatch"))
		return gml_error_null(p, "invalid GML representation", 48);

	/* GML SF is restricted to planar interpolation */
	if (!gml_check_interpolation(p, xnode, "planar", 48))
		return NULL;

	geom = parse_gml_polygon(p, xnode);
	if (!geom)
		return NULL;
	if (lwgeom_is_empty(geom))
	{
		lwgeom_free(geom);
		return gml_error_null(p, "invalid GML representation", 50);
	}

	return geom;
}

/**
 * Parse GML Surface (3.1.1)
 */
static LWGEOM *
parse_gml_surface(GMLParser *p, xmlNodePtr xnode)
{
	xmlNodePtr xa;
	int patch = 0;
	LWGEOM *geom = NULL;

	xnode = gml_resolve_xlink(p, xnode);
	if (!xnode)
		return NULL;

	xa = gml_find_child(xnode, "patches", NULL);
	if (!xa)
		return gml_error_null(p, "invalid GML representation", 51);

	/* SQL/MM defines ST_CurvePolygon as a single patch only (ISO 13249-3:2009 4.2.9). */
	for (xa = xa->children; xa; xa = xa->next)
	{
		if (!is_gml_node(xa) || !is_gml_element(xa, "PolygonPatch"))
			continue;
		if (++patch > 1)
		{
			if (geom)
				lwgeom_free(geom);
			return gml_error_null(p, "invalid GML representation", 52);
		}
		geom = parse_gml_patch(p, xa);
		if (!geom)
			return NULL;
	}

	if (!patch)
		return gml_error_null(p, "invalid GML representation", 53);

	return geom;
}

static bool
gml_parse_header_srs(GMLParser *p, xmlNodePtr *xnode)
{
	gmlSrs srs;

	*xnode = gml_resolve_xlink(p, *xnode);
	if (!*xnode)
		return false;

	if (!parse_gml_srs(p, *xnode, &srs))
		return false;
	if (p->root_srid == SRID_UNKNOWN && srs.srid != SRID_UNKNOWN)
		p->root_srid = srs.srid;
	return true;
}

static bool
gml_add_child_to_collection(GMLParser *p, LWGEOM **col, LWGEOM *member)
{
	LWGEOM *next;

	if (!member)
	{
		lwgeom_free(*col);
		*col = NULL;
		return false;
	}
	next = (LWGEOM *)lwcollection_add_lwgeom((LWCOLLECTION *)*col, member);
	if (!next)
	{
		p->error_reported = true;
		lwgeom_free(member);
		lwgeom_free(*col);
		*col = NULL;
		return false;
	}
	*col = next;
	return true;
}

static LWGEOM *
parse_gml_patched_surface(GMLParser *p,
			  xmlNodePtr xnode,
			  uint8_t type,
			  const char *container1,
			  const char *container2,
			  const char *item_tag,
			  bool is_tin)
{
	xmlNodePtr xa;
	LWGEOM *geom;

	if (!gml_parse_header_srs(p, &xnode))
		return NULL;

	geom = (LWGEOM *)lwcollection_construct_empty(type, p->root_srid, 1, 0);
	if (!xnode->children)
		return geom;

	xa = gml_find_child(xnode, container1, container2);
	if (!xa)
		return geom;

	for (xa = xa->children; xa; xa = xa->next)
	{
		LWGEOM *item;
		if (!is_gml_node(xa) || !is_gml_element(xa, item_tag))
			continue;
		if (is_tin && !xa->children)
			continue;
		item = is_tin ? parse_gml_triangle(p, xa) : parse_gml_patch(p, xa);
		if (!gml_add_child_to_collection(p, &geom, item))
			return NULL;
	}

	return geom;
}

static LWGEOM *
parse_gml_simple_multi(GMLParser *p, xmlNodePtr xnode, uint8_t type, const char *member_tag)
{
	LWGEOM *geom;

	if (!gml_parse_header_srs(p, &xnode))
		return NULL;

	geom = (LWGEOM *)lwcollection_construct_empty(type, p->root_srid, 1, 0);
	if (!xnode->children)
		return geom;

	for (xmlNodePtr xa = xnode->children; xa; xa = xa->next)
	{
		if (!is_gml_node(xa))
			continue;
		if (type == MULTIPOINTTYPE && is_gml_element(xa, "pointMembers"))
		{
			for (xmlNodePtr xb = xa->children; xb; xb = xb->next)
			{
				if (!gml_add_child_to_collection(p, &geom, parse_gml(p, xb)))
					return NULL;
			}
		}
		else if (type == COLLECTIONTYPE &&
			 (is_gml_element(xa, "pointMember") || is_gml_element(xa, "lineStringMember") ||
			  is_gml_element(xa, "polygonMember") || is_gml_element(xa, "geometryMember")))
		{
			if (!xa->children)
				break;
			if (!gml_add_child_to_collection(p, &geom, parse_gml(p, xa->children)))
				return NULL;
		}
		else if (member_tag && is_gml_element(xa, member_tag) && xa->children &&
			 !gml_add_child_to_collection(p, &geom, parse_gml(p, xa->children)))
			return NULL;
	}

	return geom;
}

static LWGEOM *
parse_gml_curved_multi(GMLParser *p,
		       xmlNodePtr xnode,
		       uint8_t linear_type,
		       uint8_t curve_type,
		       uint8_t linear_member_type,
		       const char *members_tag,
		       const char *member_tag,
		       const char *direct1,
		       const char *direct2)
{
	LWCOLLECTION *col;
	bool has_curve = false;

	if (!gml_parse_header_srs(p, &xnode))
		return NULL;
	if (!xnode->children)
		return (LWGEOM *)lwcollection_construct_empty(linear_type, p->root_srid, 1, 0);
	col = lwcollection_construct_empty(curve_type, p->root_srid, 1, 0);
	if (!gml_collect_curved_members(
		p, xnode, members_tag, member_tag, direct1, direct2, linear_member_type, &col, &has_curve))
		return NULL;

	if (!col->ngeoms || !has_curve)
		col->type = linear_type;
	if (col->ngeoms)
	{
		FLAGS_SET_Z(col->flags, FLAGS_GET_Z(col->geoms[0]->flags));
		FLAGS_SET_M(col->flags, FLAGS_GET_M(col->geoms[0]->flags));
	}
	return (LWGEOM *)col;
}

static LWGEOM *
parse_gml(GMLParser *p, xmlNodePtr xnode)
{
	xmlNodePtr xa = xnode;
	gmlSrs srs;
	LWGEOM *geom = NULL;

	/*
	 * An xlink:href may point at a sibling subtree rather than an ancestor,
	 * which get_xlink_node() does not treat as a circular reference, so two
	 * subtrees referencing each other recurse until the stack is exhausted.
	 */
	if (!gml_enter_recursion(p))
		return NULL;

	/* Scroll forward to the root node */
	while (xa && (xa->type != XML_ELEMENT_NODE || !is_gml_namespace(xa, false)))
		xa = xa->next;

	if (!xa)
	{
		gml_leave_recursion(p);
		return gml_error_null(p, "invalid GML representation", 55);
	}

	if (!parse_gml_srs(p, xa, &srs))
	{
		gml_leave_recursion(p);
		return NULL;
	}
	if (p->root_srid == SRID_UNKNOWN && srs.srid != SRID_UNKNOWN)
		p->root_srid = srs.srid;

	if (is_gml_element(xa, "Point"))
		geom = parse_gml_point_or_line(p, xa, true);
	else if (is_gml_element(xa, "LineString"))
		geom = parse_gml_point_or_line(p, xa, false);
	else if (is_gml_element(xa, "Curve"))
		geom = parse_gml_curve(p, xa);
	else if (is_gml_element(xa, "LinearRing"))
		geom = parse_gml_linearring(p, xa);
	else if (is_gml_element(xa, "Polygon") || is_gml_element(xa, "CurvePolygon"))
		geom = parse_gml_polygon(p, xa);
	else if (is_gml_element(xa, "Triangle"))
		geom = parse_gml_triangle(p, xa);
	else if (is_gml_element(xa, "Surface"))
		geom = parse_gml_surface(p, xa);
	else if (is_gml_element(xa, "MultiPoint"))
		geom = parse_gml_simple_multi(p, xa, MULTIPOINTTYPE, "pointMember");
	else if (is_gml_element(xa, "MultiLineString"))
		geom = parse_gml_simple_multi(p, xa, MULTILINETYPE, "lineStringMember");
	else if (is_gml_element(xa, "MultiCurve"))
		geom = parse_gml_curved_multi(
		    p, xa, MULTILINETYPE, MULTICURVETYPE, LINETYPE, "curveMembers", "curveMember", NULL, NULL);
	else if (is_gml_element(xa, "MultiPolygon"))
		geom = parse_gml_simple_multi(p, xa, MULTIPOLYGONTYPE, "polygonMember");
	else if (is_gml_element(xa, "MultiSurface"))
		geom = parse_gml_curved_multi(p,
					      xa,
					      MULTIPOLYGONTYPE,
					      MULTISURFACETYPE,
					      POLYGONTYPE,
					      "surfaceMembers",
					      "surfaceMember",
					      "Polygon",
					      "CurvePolygon");
	else if (is_gml_element(xa, "PolyhedralSurface"))
		geom = parse_gml_patched_surface(
		    p, xa, POLYHEDRALSURFACETYPE, "polygonPatches", NULL, "PolygonPatch", false);
	else if (is_gml_element(xa, "Tin") || is_gml_element(xa, "TriangulatedSurface"))
		geom = parse_gml_patched_surface(p, xa, TINTYPE, "patches", "trianglePatches", "Triangle", true);
	else if (is_gml_element(xa, "MultiGeometry"))
		geom = parse_gml_simple_multi(p, xa, COLLECTIONTYPE, NULL);
	else
		geom = gml_error_null(p, "invalid GML representation", 56);

	gml_leave_recursion(p);
	return geom;
}

#endif /* HAVE_LIBXML2 */

LWGEOM *
lwgeom_from_gml(const char *gml, size_t size)
{ return lwgeom_from_gml_opts(gml, size, NULL); }

LWGEOM *
lwgeom_from_gml_opts(const char *gml, size_t size, const LWGML_OPTIONS *options)
{
#ifdef HAVE_LIBXML2
	GMLParser *parser;
	xmlNodePtr xmlroot;
	LWGEOM *lwgeom = NULL;
	const char *error = NULL;
	bool error_reported = false;
	bool hasz;
	int32_t root_srid;

	if (!gml || size > INT_MAX)
	{
		lwerror("invalid GML representation");
		return NULL;
	}

	parser = lwalloc0(sizeof(*parser));
	parser->options = options;
	parser->hasz = true;
	parser->root_srid = SRID_UNKNOWN;

	if (options && options->set_cleanup)
		options->set_cleanup(options->userdata, gml_release_foreign, parser);

	/* libxml2 global parser state is shared for the lifetime of this process. */
	xmlInitParser();

	parser->doc = xmlReadMemory(gml, (int)size, NULL, NULL, 0);
	if (!parser->doc)
		gml_error_null(parser, "invalid GML representation", 1);
	else
	{
		xmlroot = xmlDocGetRootElement(parser->doc);
		if (!xmlroot)
			gml_error_null(parser, "invalid GML representation", 1);
		else
			lwgeom = parse_gml(parser, xmlroot);
	}

	if (options && options->set_cleanup)
		options->set_cleanup(options->userdata, NULL, NULL);

	gml_destroy_proj(parser);
	gml_release_foreign(parser);

	error = parser->error;
	error_reported = parser->error_reported;
	hasz = parser->hasz;
	root_srid = parser->root_srid;
	lwfree(parser);

	if (!lwgeom)
	{
		if (!error_reported)
			lwerror("%s", error ? error : "invalid GML representation");
		return NULL;
	}

	if (root_srid != SRID_UNKNOWN)
		lwgeom->srid = root_srid;

	/*
	 * GML geometries can be either 2D or 3D and can be nested mixed.
	 * Missing Z dimension is tolerated inside some GML coords, so we allocate
	 * 3D structures and clear hasz if any coordinate lacks Z, then force 2D.
	 */
	if (!hasz)
	{
		LWGEOM *tmp = lwgeom_force_2d(lwgeom);
		lwgeom_free(lwgeom);
		lwgeom = tmp;
	}

	return lwgeom;
#else
	(void)gml;
	(void)size;
	(void)options;
	lwerror("GML input requires libxml2");
	return NULL;
#endif
}
