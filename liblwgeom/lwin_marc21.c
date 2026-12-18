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
 **********************************************************************/

/**********************************************************************
 * Ability to parse geographic data contained in MARC21/XML records
 * to return an LWGEOM or an error message. It returns NULL if the
 * MARC21/XML record is valid but does not contain any geographic
 * data (datafield:034).
 *
 * MARC21/XML version supported: 1.1
 * MARC21/XML Cartographic Mathematical Data Definition:
 *    https://www.loc.gov/marc/bibliographic/bd034.html
 *
 * Copyright (C) 2021 University of Münster (WWU), Germany
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 * Written by Jim Jones <jim.jones@uni-muenster.de>
 *
 **********************************************************************/

#include "liblwgeom_internal.h"

#ifdef HAVE_LIBXML2

#include <limits.h>
#include <libxml/tree.h>
#include <libxml/parser.h>
#include <math.h>
#include <string.h>

#include "lwascii.h"

typedef struct {
	xmlDocPtr doc;
	xmlChar *tag;
	xmlChar *code;
	xmlChar *coords[4]; /* subfields d, e, f, g */
	xmlChar *tmp_lit;
	char errbuf[512];
	bool has_error;
} MARC21Parser;

static void
marc21_clear_subfields(MARC21Parser *p)
{
	xmlChar **fixed[] = {&p->tag, &p->code, &p->tmp_lit};

	for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++)
	{
		xmlFree(*fixed[i]);
		*fixed[i] = NULL;
	}
	for (uint32_t i = 0; i < 4; i++)
	{
		xmlFree(p->coords[i]);
		p->coords[i] = NULL;
	}
}

static void
marc21_release_foreign(void *arg)
{
	MARC21Parser *p = (MARC21Parser *)arg;

	marc21_clear_subfields(p);
	if (p->doc)
	{
		xmlFreeDoc(p->doc);
		p->doc = NULL;
	}
}

static void
marc21_set_error(MARC21Parser *p, const char *fmt, ...)
{
	va_list ap;

	if (p->has_error)
		return;
	va_start(ap, fmt);
	vsnprintf(p->errbuf, sizeof(p->errbuf), fmt, ap);
	va_end(ap);
	p->has_error = true;
}

static inline bool
is_xml_element(xmlNodePtr xn, const char *xml_name)
{
	const char *colon_pos;
	const char *node_name;

	if (!xn || xn->type != XML_ELEMENT_NODE)
		return false;

	node_name = (const char *)xn->name;
	colon_pos = strchr(node_name, ':');
	if (colon_pos)
		node_name = colon_pos + 1;

	return strcmp(node_name, xml_name) == 0;
}

static bool
is_literal_valid(const char *literal)
{
	int num_dec_sep = 0;
	int coord_start = 0;
	size_t literal_length;

	if (!literal)
		return false;

	literal_length = strlen(literal);
	LWDEBUGF(2, "is_literal_valid called (%s)", literal);

	if (literal_length < 3)
		return false;

	/*
	 * Shortest allowed literal:
	 *   containing cardinal direction > cardinal direction + degree with 3 digits
	 *   no cardinal direction > degree with 3 digits
	 */
	if (literal[0] == 'N' || literal[0] == 'E' || literal[0] == 'S' || literal[0] == 'W' || literal[0] == '+' ||
	    literal[0] == '-')
	{
		if (literal_length < 4)
		{
			LWDEBUGF(3, "  invalid literal length (%zu): \"%s\"", literal_length, literal);
			return false;
		}
		coord_start = 1;
	}

	for (size_t j = (size_t)coord_start; j < literal_length; j++)
	{
		if (!lw_ascii_isdigit((unsigned char)literal[j]))
		{
			if (j < 3)
			{
				LWDEBUGF(
				    3, "  invalid character '%c' at the degrees section: \"%s\"", literal[j], literal);
				return false;
			}

			if (literal[j] == '.' || literal[j] == ',')
			{
				num_dec_sep++;
				if (num_dec_sep > 1)
					return false;
			}
			else
			{
				LWDEBUGF(3, "  invalid character '%c' in %zu: \"%s\"", literal[j], j, literal);
				return false;
			}
		}
	}

	LWDEBUGF(2, "=> is_literal_valid returns true for \"%s\"", literal);
	return true;
}

static inline unsigned
marc21_parse_uint(const char *s, size_t n)
{
	unsigned val = 0;
	for (size_t i = 0; i < n; i++)
		val = val * 10 + (unsigned)(s[i] - '0');
	return val;
}

static bool
parse_geo_literal(MARC21Parser *p, char *literal, double *out)
{
	size_t literal_length = strlen(literal);
	char start_character = literal[0];
	size_t start_literal = !lw_ascii_isdigit((unsigned char)start_character) ? 1 : 0;
	char *sep = strpbrk(literal, ".,");
	double result = 0.0;

	const size_t numdigits_degrees = 3;
	const size_t numdigits_minutes = 2;
	const size_t numdigits_seconds = 2;

	LWDEBUGF(2, "parse_geo_literal called (%s)", literal);

	if (!sep)
	{
		/* degrees/minutes/seconds: hdddmmss */
		size_t dgr_len = literal_length > start_literal ? literal_length - start_literal : 0;
		if (dgr_len > numdigits_degrees)
			dgr_len = numdigits_degrees;
		result = (double)marc21_parse_uint(&literal[start_literal], dgr_len);

		if (literal_length > start_literal + numdigits_degrees)
		{
			size_t min_len = literal_length - (start_literal + numdigits_degrees);
			if (min_len > numdigits_minutes)
				min_len = numdigits_minutes;
			result +=
			    (double)marc21_parse_uint(&literal[start_literal + numdigits_degrees], min_len) / 60.0;

			if (literal_length > start_literal + numdigits_degrees + numdigits_minutes)
			{
				size_t sec_len =
				    literal_length - (start_literal + numdigits_degrees + numdigits_minutes);
				if (sec_len > numdigits_seconds)
					sec_len = numdigits_seconds;
				result +=
				    (double)marc21_parse_uint(
					&literal[start_literal + numdigits_degrees + numdigits_minutes], sec_len) /
				    3600.0;
			}
		}
	}
	else
	{
		size_t sep_off = (size_t)(sep - literal);
		if (*sep == ',')
			*sep = '.';

		if (sep_off == start_literal + numdigits_degrees)
		{
			result = atof(&literal[start_literal]);
		}
		else if (sep_off == start_literal + numdigits_degrees + numdigits_minutes)
		{
			result = (double)marc21_parse_uint(&literal[start_literal], numdigits_degrees) +
				 (atof(&literal[start_literal + numdigits_degrees]) / 60.0);
		}
		else if (sep_off == start_literal + numdigits_degrees + numdigits_minutes + numdigits_seconds)
		{
			result =
			    (double)marc21_parse_uint(&literal[start_literal], numdigits_degrees) +
			    ((double)marc21_parse_uint(&literal[start_literal + numdigits_degrees], numdigits_minutes) /
			     60.0) +
			    (atof(&literal[start_literal + numdigits_degrees + numdigits_minutes]) / 3600.0);
		}
		else
		{
			/* Do not return the zero-initialized angle for an unparsed separator. */
			marc21_set_error(p, "parse error - invalid literal: \"%s\"", literal);
			return false;
		}
	}

	if (start_character == 'S' || start_character == 'W' || start_character == '-')
		result = -result;

	*out = result;
	return true;
}

static LWGEOM *
parse_marc21(MARC21Parser *p, xmlNodePtr xnode)
{
	LWCOLLECTION *col;
	uint8_t geometry_type;
	uint8_t result_type = 0;

	LWDEBUGF(2, "parse_marc21 called: root '<%s>'", xnode->name);

	if (!is_xml_element(xnode, "record"))
	{
		marc21_set_error(p,
				 "invalid MARC21/XML document. Root element <record> expected but <%s> found.",
				 (const char *)xnode->name);
		return NULL;
	}

	col = lwcollection_construct_empty(COLLECTIONTYPE, SRID_UNKNOWN, 0, 0);

	for (xmlNodePtr datafield = xnode->children; datafield; datafield = datafield->next)
	{
		bool is_034;
		uint32_t have = 0;

		if (!is_xml_element(datafield, "datafield"))
			continue;

		p->tag = xmlGetProp(datafield, BAD_CAST "tag");
		is_034 = p->tag && xmlStrEqual(p->tag, BAD_CAST "034");
		xmlFree(p->tag);
		p->tag = NULL;
		if (!is_034)
			continue;

		LWDEBUG(3, "  datafield found");

		for (xmlNodePtr subfield = datafield->children; subfield; subfield = subfield->next)
		{
			const char *code;
			xmlChar **slot = NULL;

			if (!is_xml_element(subfield, "subfield"))
				continue;

			p->code = xmlGetProp(subfield, BAD_CAST "code");
			if (!p->code)
				continue;
			code = (const char *)p->code;

			if (code[0] >= 'd' && code[0] <= 'g' && !code[1])
				slot = &p->coords[code[0] - 'd'];

			if (!slot)
			{
				xmlFree(p->code);
				p->code = NULL;
				continue;
			}

			p->tmp_lit = xmlNodeGetContent(subfield);
			LWDEBUGF(3, "    subfield code '%s': %s", code, p->tmp_lit ? (char *)p->tmp_lit : "");

			if (is_literal_valid((const char *)p->tmp_lit))
			{
				xmlFree(*slot);
				*slot = p->tmp_lit;
				p->tmp_lit = NULL;
				xmlFree(p->code);
				p->code = NULL;
			}
			else
			{
				marc21_set_error(p,
						 "parse error - invalid literal at 034$%s: \"%s\"",
						 code,
						 p->tmp_lit ? (const char *)p->tmp_lit : "");
				marc21_clear_subfields(p);
				lwcollection_free(col);
				return NULL;
			}
		}

		for (uint32_t i = 0; i < 4; i++)
			if (p->coords[i])
				have++;

		if (have == 4)
		{
			double v[4];
			LWGEOM *item;
			LWCOLLECTION *next;

			for (uint32_t i = 0; i < 4; i++)
			{
				if (!parse_geo_literal(p, (char *)p->coords[i], &v[i]))
				{
					marc21_clear_subfields(p);
					lwcollection_free(col);
					return NULL;
				}
			}
			marc21_clear_subfields(p);

			if (fabs(v[0] - v[1]) < 0.0000001f && fabs(v[2] - v[3]) < 0.0000001f)
			{
				item = (LWGEOM *)lwpoint_make2d(SRID_UNKNOWN, v[0], v[3]);
				geometry_type = MULTIPOINTTYPE;
			}
			else
			{
				item = (LWGEOM *)lwpoly_construct_envelope(SRID_UNKNOWN, v[0], v[2], v[1], v[3]);
				geometry_type = MULTIPOLYGONTYPE;
			}

			lwgeom_force_clockwise(item);
			next = lwcollection_add_lwgeom(col, item);
			if (!next)
			{
				lwgeom_free(item);
				lwcollection_free(col);
				return NULL;
			}
			col = next;
			result_type =
			    (col->ngeoms > 1 && result_type != geometry_type) ? COLLECTIONTYPE : geometry_type;
		}
		else if (have > 0)
		{
			marc21_clear_subfields(p);
			marc21_set_error(
			    p,
			    "parse error - the Coded Cartographic Mathematical Data (datafield:034) in the given MARC21/XML is incomplete. Coordinates for subfields \"$d\",\"$e\",\"$f\" and \"$g\" are expected.");
			lwcollection_free(col);
			return NULL;
		}
	}

	if (!col->ngeoms)
	{
		lwcollection_free(col);
		LWDEBUG(2, "=> parse_marc21 returns NULL");
		return NULL;
	}
	if (col->ngeoms == 1)
	{
		LWGEOM *single = col->geoms[0];
		col->ngeoms = 0;
		lwcollection_free(col);
		return single;
	}

	col->type = result_type;
	return (LWGEOM *)col;
}

#endif /* HAVE_LIBXML2 */

LWGEOM *
lwgeom_from_marc21_internal(const char *marc21, size_t size, lw_xml_set_cleanup_cb set_cleanup, void *userdata)
{
#ifdef HAVE_LIBXML2
	MARC21Parser *parser;
	xmlNodePtr xmlroot = NULL;
	LWGEOM *lwgeom = NULL;
	bool has_error;
	char errbuf[sizeof(parser->errbuf)];

	if (!marc21 || size > INT_MAX)
	{
		lwerror("invalid MARC21/XML document.");
		return NULL;
	}

	/* Keep cleanup state on the heap so ERROR/interrupt unwinds leave a valid target. */
	parser = lwalloc0(sizeof(*parser));
	if (set_cleanup)
		set_cleanup(userdata, marc21_release_foreign, parser);

	xmlInitParser();
	parser->doc = xmlReadMemory(marc21, (int)size, NULL, NULL, 0);
	if (!parser->doc || !(xmlroot = xmlDocGetRootElement(parser->doc)))
		marc21_set_error(parser, "invalid MARC21/XML document.");
	else
		lwgeom = parse_marc21(parser, xmlroot);

	if (set_cleanup)
		set_cleanup(userdata, NULL, NULL);

	marc21_release_foreign(parser);
	has_error = parser->has_error;
	if (has_error)
		memcpy(errbuf, parser->errbuf, sizeof(errbuf));
	lwfree(parser);

	if (has_error)
	{
		if (lwgeom)
			lwgeom_free(lwgeom);
		lwerror("%s", errbuf);
		return NULL;
	}

	return lwgeom;
#else
	(void)marc21;
	(void)size;
	(void)set_cleanup;
	(void)userdata;
	lwerror("MARC21 input requires libxml2");
	return NULL;
#endif
}

LWGEOM *
lwgeom_from_marc21(const char *marc21, size_t size)
{ return lwgeom_from_marc21_internal(marc21, size, NULL, NULL); }
