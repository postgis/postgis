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
 **********************************************************************/

#include "liblwgeom_internal.h"
#include "stringbuffer.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MARC21_NS "http://www.loc.gov/MARC21/slim"

/**********************************************************************
 * Ability to serialise MARC21/XML Records from geometries. Coordinates
 * are returned in decimal degrees.
 *
 * MARC21/XML version supported: 1.1
 * MARC21/XML Cartographic Mathematical Data Definition:
 *    https://www.loc.gov/marc/bibliographic/bd034.html
 *
 * Copyright (C) 2021 University of Münster (WWU), Germany
 * Written by Jim Jones <jim.jones@uni-muenster.de>
 *
 **********************************************************************/

static bool
is_format_valid(const char *format)
{
	const char *dec_part;

	if (!format)
		return false;

	dec_part = strchr(format, '.');
	if (!dec_part)
		dec_part = strchr(format, ',');

	if (!dec_part)
	{
		if (strcmp(format, "hdddmmss") != 0 && strcmp(format, "dddmmss") != 0)
			return false;
	}
	else
	{
		char int_part[16];
		const size_t dec_part_len = strlen(dec_part);
		const size_t int_part_len = (size_t)(dec_part - format);

		if (int_part_len == 0 || int_part_len > 8 || dec_part_len < 2)
			return false;

		memcpy(int_part, format, int_part_len);
		int_part[int_part_len] = '\0';

		if (strcmp(int_part, "hddd") != 0 && strcmp(int_part, "ddd") != 0 && strcmp(int_part, "hdddmm") != 0 &&
		    strcmp(int_part, "dddmm") != 0 && strcmp(int_part, "hdddmmss") != 0 &&
		    strcmp(int_part, "dddmmss") != 0)
			return false;

		for (size_t i = 1; i < dec_part_len; i++)
		{
			if (dec_part[i] != int_part[int_part_len - 1])
				return false;
		}
	}

	return true;
}

static int
corner_to_subfield_sb(stringbuffer_t *sb, double decimal_degrees, const char *format, char subfield)
{
	char cardinal_direction = '\0';
	char decimal_separator = '.';
	int degrees;
	double minutes;
	double seconds;
	int has_cardinal_direction = 0;
	int num_decimals = 0;
	size_t format_len;
	char stack_buf[64];
	size_t alloc_size;
	char *res;
	size_t buffer_size;
	const char *sep;
	size_t sep_off = 0;
	int printed;

	if (!isfinite(decimal_degrees) || fabs(decimal_degrees) > 360.0)
	{
		lwerror("MARC21 coordinate out of range: %g", decimal_degrees);
		return LW_FAILURE;
	}

	degrees = (int)decimal_degrees;
	minutes = fabs((decimal_degrees - degrees) * 60.0);
	seconds = fabs((minutes - (int)minutes) * 60.0);
	format_len = strlen(format);
	alloc_size = format_len + 2;
	res = alloc_size <= sizeof(stack_buf) ? stack_buf : lwalloc(alloc_size);
	buffer_size = format_len + 1;
	sep = strpbrk(format, ".,");

	if (degrees < 0)
		buffer_size++;

	LWDEBUGF(2, "corner_to_subfield_sb called with coordinates: %f and format: %s", decimal_degrees, format);

	if ((int)(seconds + 0.5) >= 60)
	{
		seconds -= 60.0;
		minutes += 1.0;
	}

	if (sep)
	{
		num_decimals = (int)strlen(sep + 1);
		decimal_separator = *sep;
	}

	if (format[0] == 'h')
	{
		has_cardinal_direction = 1;
		if (subfield == 'd' || subfield == 'e')
			cardinal_direction = decimal_degrees > 0 ? 'E' : 'W';
		else if (subfield == 'f' || subfield == 'g')
			cardinal_direction = decimal_degrees > 0 ? 'N' : 'S';

		if (decimal_degrees <= 0)
		{
			degrees = abs(degrees);
			decimal_degrees = fabs(decimal_degrees);
		}
	}

	if (sep)
		sep_off = (size_t)(sep - format) - (size_t)has_cardinal_direction;

	if (sep && sep_off == 3)
	{
		/* decimal degrees */
		int pad_degrees = (int)format_len;

		if (decimal_degrees < 0 && decimal_degrees > -100)
			pad_degrees = (int)format_len + 1;
		if (has_cardinal_direction)
			pad_degrees--;

		snprintf(res, buffer_size, "%0*.*f", pad_degrees, num_decimals, decimal_degrees);
	}
	else if (sep && sep_off == 5)
	{
		/* decimal minutes */
		int pad_minutes = 0;

		if (minutes < 10)
			pad_minutes = (int)format_len - has_cardinal_direction - 3;

		snprintf(res, buffer_size, "%.3d%0*.*f", degrees, pad_minutes, num_decimals, fabs(minutes));
	}
	else if (sep && sep_off == 7)
	{
		/* decimal seconds */
		int pad_seconds = 0;

		if (seconds < 10)
			pad_seconds = (int)format_len - has_cardinal_direction - 5;

		snprintf(res,
			 buffer_size,
			 "%.3d%.2d%0*.*f",
			 degrees,
			 (int)minutes,
			 pad_seconds,
			 num_decimals,
			 fabs(seconds));
	}
	else
	{
		/* degrees/minutes/seconds (dddmmss) */
		snprintf(res, buffer_size, "%.3d%.2d%.2d", degrees, (int)minutes, (int)(seconds + 0.5));
	}

	if (decimal_separator == ',')
	{
		char *dot = strchr(res, '.');
		if (dot)
			*dot = ',';
	}

	if (has_cardinal_direction)
		printed = stringbuffer_aprintf(
		    sb, "<subfield code=\"%c\">%c%s</subfield>", subfield, cardinal_direction, res);
	else
		printed = stringbuffer_aprintf(sb, "<subfield code=\"%c\">%s</subfield>", subfield, res);

	if (res != stack_buf)
		lwfree(res);
	return printed < 0 ? LW_FAILURE : LW_SUCCESS;
}

static int
gbox_to_marc21_sb(const GBOX box, const char *format, stringbuffer_t *sb)
{
	LWDEBUG(2, "gbox_to_marc21_sb called");

	if (stringbuffer_aprintf(sb, "<datafield tag=\"034\" ind1=\"1\" ind2=\" \">") < 0)
		return LW_FAILURE;
	if (stringbuffer_aprintf(sb, "<subfield code=\"a\">a</subfield>") < 0)
		return LW_FAILURE;
	if (!corner_to_subfield_sb(sb, box.xmin, format, 'd'))
		return LW_FAILURE;
	if (!corner_to_subfield_sb(sb, box.xmax, format, 'e'))
		return LW_FAILURE;
	if (!corner_to_subfield_sb(sb, box.ymax, format, 'f'))
		return LW_FAILURE;
	if (!corner_to_subfield_sb(sb, box.ymin, format, 'g'))
		return LW_FAILURE;
	if (stringbuffer_aprintf(sb, "</datafield>") < 0)
		return LW_FAILURE;

	LWDEBUG(2, "=> gbox_to_marc21_sb returns LW_SUCCESS");
	return LW_SUCCESS;
}

lwvarlena_t *
lwgeom_to_marc21(const LWGEOM *geom, const char *format)
{
	stringbuffer_t *sb;
	GBOX box;
	lwvarlena_t *v;
	LWGEOM *const *items;
	LWGEOM *single_geom[1];
	uint32_t count;

	LWDEBUGF(2, "lwgeom_to_marc21 called: %s with format %s ", lwtype_name(lwgeom_get_type(geom)), format);

	if (lwgeom_is_empty(geom))
		return NULL;
	if (!is_format_valid(format))
	{
		lwerror("invalid output format: \"%s\"", format ? format : "");
		return NULL;
	}

	sb = stringbuffer_create();
	if (stringbuffer_aprintf(sb, "<record xmlns=\"%s\">", MARC21_NS) < 0)
	{
		stringbuffer_destroy(sb);
		return NULL;
	}

	if (lwgeom_is_collection(geom))
	{
		const LWCOLLECTION *coll = (const LWCOLLECTION *)geom;
		items = coll->geoms;
		count = coll->ngeoms;
	}
	else
	{
		single_geom[0] = (LWGEOM *)geom;
		items = single_geom;
		count = 1;
	}

	for (uint32_t i = 0; i < count; i++)
	{
		if (lwgeom_calculate_gbox(items[i], &box) == LW_FAILURE)
		{
			const char *tname = lwtype_name(lwgeom_get_type(items[i]));
			stringbuffer_destroy(sb);
			lwerror("failed to calculate bbox for %s", tname);
			return NULL;
		}
		if (gbox_to_marc21_sb(box, format, sb) == LW_FAILURE)
		{
			stringbuffer_destroy(sb);
			return NULL;
		}
	}

	if (stringbuffer_aprintf(sb, "</record>") < 0)
	{
		stringbuffer_destroy(sb);
		return NULL;
	}

	v = stringbuffer_getvarlenacopy(sb);
	stringbuffer_destroy(sb);

	return v;
}
