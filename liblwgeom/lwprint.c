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
 * Copyright (C) 2010-2015 Paul Ramsey <pramsey@cleverelephant.ca>
 * Copyright (C) 2011 Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "liblwgeom_internal.h"
#include "lwascii.h"

#include <assert.h>
#include <float.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "ryu/ryu.h"

#define LATLON_SRID 4326
#define LATLON_MAX_COMPONENTS 3
#define LATLON_MAX_AXIS_TOKENS (LATLON_MAX_COMPONENTS + 1)

typedef enum
{
	LATLON_AXIS_NONE,
	LATLON_AXIS_LAT,
	LATLON_AXIS_LON
} LATLON_AXIS;

typedef struct {
	double value;
	double whole;
	uint32_t integer_digits;
	bool has_decimal;
	bool has_fraction;
	uint8_t unit; /* 1 for degrees, 2 for minutes, 3 for seconds, 0 if unspecified. */
	char sign;
} LATLON_NUMBER;

typedef enum
{
	LATLON_ADJACENT,
	LATLON_SPACE,
	LATLON_COLON,
	LATLON_COMMA,
	LATLON_LABEL,
	LATLON_BOUNDARY
} LATLON_SEPARATOR;

typedef struct {
	LATLON_NUMBER number;
	char dir; /* Zero for a numeric token. */
	LATLON_SEPARATOR after;
	LATLON_AXIS label;
} LATLON_TOKEN;

static uint32_t
lwlatlon_decode_utf8(const char *s, size_t *step)
{
	const unsigned char *u = (const unsigned char *)s;
	uint32_t c0 = u[0];

	if (c0 < 0x80)
	{
		*step = (c0 == '\0') ? 0 : 1;
		return c0;
	}
	if ((c0 & 0xE0) == 0xC0 && c0 >= 0xC2 && (u[1] & 0xC0) == 0x80)
	{
		*step = 2;
		return ((c0 & 0x1F) << 6) | (u[1] & 0x3F);
	}
	if ((c0 & 0xF0) == 0xE0 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80)
	{
		uint32_t cp = ((c0 & 0x0F) << 12) | ((u[1] & 0x3F) << 6) | (u[2] & 0x3F);
		if (cp >= 0x800 && !(cp >= 0xD800 && cp <= 0xDFFF))
		{
			*step = 3;
			return cp;
		}
	}
	if ((c0 & 0xF8) == 0xF0 && c0 <= 0xF4 && (u[1] & 0xC0) == 0x80 && (u[2] & 0xC0) == 0x80 &&
	    (u[3] & 0xC0) == 0x80)
	{
		uint32_t cp = ((c0 & 0x07) << 18) | ((u[1] & 0x3F) << 12) | ((u[2] & 0x3F) << 6) | (u[3] & 0x3F);
		if (cp >= 0x10000 && cp <= 0x10FFFF)
		{
			*step = 4;
			return cp;
		}
	}

	*step = 1;
	return 0xFFFD;
}

/* Unicode White_Space, independent of the database locale. */
static bool
lwlatlon_is_space(uint32_t cp)
{
	if (cp < 0x80)
		return lw_ascii_isspace(cp);
	return cp == 0x85 || cp == 0xA0 || cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 ||
	       cp == 0x2029 || cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

static const char *
lwlatlon_skip_space(const char *s)
{
	size_t step;
	while (lwlatlon_is_space(lwlatlon_decode_utf8(s, &step)))
		s += step;
	return s;
}

/* The loose grammar has a closed alphabet. Treating whole script blocks as
 * words can swallow digits (including digits separated from a decimal point
 * by whitespace). Keep the supported annotations independent of LC_CTYPE. */
static bool
lwlatlon_word_char(uint32_t cp)
{
	if (cp < 0x80)
		return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z');
	/* Keep separated DMS and axis annotations (度 分 秒, 纬 经, 緯 經 経)
	 * in words so a compass letter glued to one is not read on its own. */
	if (cp == 0x5EA6 || cp == 0x5206 || cp == 0x79D2 || cp == 0x7EAC || cp == 0x7ECF || cp == 0x7DEF ||
	    cp == 0x7D93 || cp == 0x7D4C)
		return true;
	/* Latin and phonetic letters, combining accents, Greek and Cyrillic. */
	return (cp >= 0x00C0 && cp <= 0x00D6) || (cp >= 0x00D8 && cp <= 0x00F6) || (cp >= 0x00F8 && cp <= 0x02AF) ||
	       (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x0388 && cp <= 0x0481) || (cp >= 0x0483 && cp <= 0x052F) ||
	       (cp >= 0x1D00 && cp <= 0x1EFF);
}

static bool
lwlatlon_is_degree(uint32_t cp)
{ return cp == 0x00B0 || cp == 0x00BA || cp == 0x02DA || cp == 0x5EA6; }

/* Only known punctuation may separate coordinates. In particular, never
 * skip an unrecognized sign, fraction or digit at either edge of a field. */
static bool
lwlatlon_is_separator(uint32_t cp)
{
	if (lwlatlon_is_space(cp))
		return true;
	if (cp < 0x80)
		return cp >= '!' && cp <= '~' && cp != '+' && cp != '-';
	/* Middle dots, bullets, arrows and localized commas and semicolons. */
	return cp == 0x00B7 || cp == 0x2022 || cp == 0x2027 || cp == 0x203A || cp == 0x2192 || cp == 0x060C ||
	       cp == 0x061B || cp == 0x3001 || cp == 0x3002 || cp == 0xFF0C || cp == 0xFF1B;
}

static LATLON_AXIS
lwlatlon_dir_axis(char dir)
{
	switch (dir)
	{
	case 'N':
	case 'S':
		return LATLON_AXIS_LAT;
	case 'E':
	case 'W':
		return LATLON_AXIS_LON;
	default:
		return LATLON_AXIS_NONE;
	}
}

/* Match a whole word, folding ASCII case only. Some units accept a hemisphere suffix. */
static const char *
lwlatlon_word(const char *p, const char *word, bool unit)
{
	while (*word)
		if (lw_ascii_tolower(*p++) != (unsigned char)*word++)
			return NULL;
	const char *end = p;
	if (unit)
		while (*p && lwlatlon_dir_axis(lw_ascii_toupper(*p)))
			p++;
	size_t step;
	return lwlatlon_word_char(lwlatlon_decode_utf8(p, &step)) ? NULL : end;
}

static LATLON_AXIS
lwlatlon_axis_label(const char *word)
{
	if (lwlatlon_word(word, "lat", false) || lwlatlon_word(word, "latitude", false) ||
	    lwlatlon_word(word, "纬", false) || lwlatlon_word(word, "緯", false))
		return LATLON_AXIS_LAT;
	if (lwlatlon_word(word, "lon", false) || lwlatlon_word(word, "long", false) ||
	    lwlatlon_word(word, "longitude", false) || lwlatlon_word(word, "经", false) ||
	    lwlatlon_word(word, "經", false) || lwlatlon_word(word, "経", false))
		return LATLON_AXIS_LON;
	return LATLON_AXIS_NONE;
}

/* A hemisphere word or a compound compass bearing cannot be ignored as prose. */
static bool
lwlatlon_direction_word(const char *p)
{
	const char *end = p;
	while (*end && lwlatlon_dir_axis(lw_ascii_toupper(*end)))
		end++;
	size_t step;
	return (end - p > 1 && !lwlatlon_word_char(lwlatlon_decode_utf8(end, &step))) ||
	       lwlatlon_word(p, "north", false) || lwlatlon_word(p, "south", false) ||
	       lwlatlon_word(p, "east", false) || lwlatlon_word(p, "west", false);
}

/* Consume a unit, leaving any attached hemisphere for the direction scanner.
 * Longer words come first so the s in "degrees" remains part of the unit. */
static uint8_t
lwlatlon_unit(const char **cursor)
{
	static const struct {
		const char *text;
		uint8_t unit;
	} units[] = {{"degrees", 1},    {"degree", 1},    {"degs", 1},    {"deg", 1},     {"d", 1},
		     {"arcminutes", 2}, {"arcminute", 2}, {"arcmins", 2}, {"arcmin", 2},  {"minutes", 2},
		     {"minute", 2},     {"mins", 2},      {"min", 2},     {"m", 2},       {"arcseconds", 3},
		     {"arcsecond", 3},  {"arcsecs", 3},   {"arcsec", 3},  {"seconds", 3}, {"second", 3},
		     {"secs", 3},       {"sec", 3}};
	const char *p = *cursor;
	size_t step;
	uint32_t cp = lwlatlon_decode_utf8(p, &step);
	/* These written units must be separated from a following direction. */
	if (cp == 0x1D52 || cp == 0x5206 || cp == 0x79D2)
	{
		size_t next;
		if (lwlatlon_word_char(lwlatlon_decode_utf8(p + step, &next)))
			return 0;
		*cursor += step;
		return cp == 0x1D52 ? 1 : cp == 0x5206 ? 2 : 3;
	}
	if (lwlatlon_is_degree(cp))
	{
		*cursor += step;
		return 1;
	}
	if (cp == 0x2033 || cp == 0x02BA || cp == 0x201C || cp == 0x201D || cp == '"' || (cp == '\'' && p[1] == '\''))
	{
		*cursor += cp == '\'' ? 2 : step;
		return 3;
	}
	if (cp == 0x2032 || cp == 0x02B9 || cp == 0x2018 || cp == 0x2019 || cp == '\'')
	{
		*cursor += step;
		return 2;
	}
	for (size_t i = 0; i < sizeof(units) / sizeof(units[0]); i++)
	{
		const char *end = lwlatlon_word(p, units[i].text, true);
		if (!end)
			continue;
		/* Distinguish a formatted singular with an attached capital S
		 * (degreeS) from a plural unit (degrees or DEGREES). */
		if (end - p > 1 && end[-1] == 'S' && end[-2] >= 'a' && end[-2] <= 'z')
			end--;
		*cursor = end;
		return units[i].unit;
	}
	return 0;
}

static bool
lwlatlon_starts_number(const char *p)
{
	if (*p == '+' || *p == '-')
		p++;
	return lw_ascii_isdigit(*p) || (*p == '.' && lw_ascii_isdigit(p[1]));
}

/* Read the entire word before deciding whether it is a direction or prose.
 * Recognized units have already been consumed with the preceding number.
 * Only a single compass letter can touch either side of a numeric field. */
static bool
lwlatlon_parse_word(const char **cursor, const char *field_end, char *direction, LATLON_AXIS *axis)
{
	const char *word = *cursor;
	const char *p = word;
	uint32_t last = 0;
	bool non_ascii = false;
	size_t step;
	uint32_t cp;

	while (lwlatlon_word_char(cp = lwlatlon_decode_utf8(p, &step)))
	{
		non_ascii |= cp >= 0x80;
		last = cp;
		p += step;
	}
	*cursor = p;
	char first = lw_ascii_toupper(*word);
	if (p - word == 1 && lwlatlon_dir_axis(first))
	{
		*direction = first;
		return true;
	}
	if (word == field_end || lwlatlon_starts_number(p) || lwlatlon_direction_word(word))
		return false;

	*axis = lwlatlon_axis_label(word);
	if (*axis)
		return true;

	/* A compass letter attached to a unit or axis label is ambiguous
	 * even if another hemisphere appears elsewhere. */
	if (lwlatlon_dir_axis(first))
	{
		const char *unit = word + 1;
		if (lwlatlon_axis_label(unit) || lwlatlon_unit(&unit))
			return false;
		if (field_end && (non_ascii || *word == first))
			return false;
	}
	if (field_end && last < 0x80 && lwlatlon_dir_axis(lw_ascii_toupper(last)) &&
	    (non_ascii || last == lw_ascii_toupper(last)))
		return false;
	return true;
}

/* In "30 seconds to the S", the words link an explicit unit to a
 * single compass letter. They do not supply another unit. */
static bool
lwlatlon_direction_link(const char **cursor)
{
	const char *p = lwlatlon_word(*cursor, "to", false);
	if (!p || !(p = lwlatlon_word(lwlatlon_skip_space(p), "the", false)))
		return false;
	p = lwlatlon_skip_space(p);
	if (!lwlatlon_dir_axis(lw_ascii_toupper(*p)))
		return false;
	*cursor = p;
	return true;
}

/* Parse only ASCII decimal notation, independently of LC_NUMERIC. */
static bool
lwlatlon_parse_number(const char **cursor, LATLON_NUMBER *number)
{
	const char *s = *cursor;
	bool saw_digit = false;
	double numerator = 0.0;
	double denominator = 1.0;

	*number = (LATLON_NUMBER){0};
	if (*s == '+' || *s == '-')
	{
		number->sign = *s++;
	}
	while (lw_ascii_isdigit(*s))
	{
		number->whole = number->whole * 10.0 + (*s - '0');
		if (!isfinite(number->whole))
			return false;
		number->integer_digits++;
		s++;
	}
	saw_digit = number->integer_digits > 0;
	if (*s == '.')
	{
		number->has_decimal = true;
		s++;
		while (lw_ascii_isdigit(*s))
		{
			numerator = numerator * 10.0 + (*s - '0');
			denominator *= 10.0;
			if (!isfinite(denominator))
				return false;
			saw_digit = true;
			s++;
		}
	}
	if (!saw_digit || *s == '.' || *s == '+' || *s == '-')
		return false;
	if (*s == 'e' || *s == 'E')
	{
		const char *exp = s + 1;
		if (*exp == '+' || *exp == '-')
			exp++;
		if (lw_ascii_isdigit(*exp) || (*exp == '.' && lw_ascii_isdigit(exp[1])))
			return false;
	}

	number->has_fraction = numerator > 0.0;
	number->value = number->whole + numerator / denominator;

	/* A mixed DMS and degrees pair has four numbers too. Preserve explicit
	 * units so splitting it in half cannot turn it into two DM coordinates. */
	const char *unit = lwlatlon_skip_space(s);
	const char *suffix = unit;
	number->unit = lwlatlon_unit(&suffix);
	if (number->unit)
	{
		s = suffix;
		/* A period immediately after a written unit can abbreviate it
		 * or start a fraction. Require a format to resolve "deg.30". */
		if (*s == '.' && (unsigned char)*unit < 0x80 && lwlatlon_word_char(*unit))
		{
			if (lw_ascii_isdigit(s[1]))
				return false;
			s++;
		}
	}
	*cursor = s;
	return true;
}

/* Accumulate the whole gap between two tokens. Only recognized joins
 * belong inside an axis. Other punctuation separates coordinates, even
 * when it follows a colon or another potential join. */
static void
lwlatlon_separator(LATLON_TOKEN *token, uint32_t cp)
{
	LATLON_SEPARATOR gap = token->after;
	if (lwlatlon_is_space(cp))
	{
		if (gap == LATLON_ADJACENT)
			token->after = LATLON_SPACE;
		return;
	}
	if (gap == LATLON_ADJACENT || gap == LATLON_SPACE || gap == LATLON_LABEL)
	{
		if (lwlatlon_word_char(cp) || (cp == ':' && gap == LATLON_LABEL) ||
		    (cp == '.' && (gap == LATLON_LABEL || (token->dir && gap == LATLON_ADJACENT))))
		{
			token->after = LATLON_LABEL;
			return;
		}
		if (gap != LATLON_LABEL && (cp == ':' || cp == ','))
		{
			token->after = cp == ':' ? LATLON_COLON : LATLON_COMMA;
			return;
		}
	}
	token->after = LATLON_BOUNDARY;
}

static bool
lwlatlon_parse_tokens(const char *p, LATLON_TOKEN *tokens, uint32_t capacity, uint32_t *ntokens)
{
	const char *field_end = NULL;
	LATLON_AXIS label = LATLON_AXIS_NONE;
	bool has_prose = false;
	bool has_direction = false;
	*ntokens = 0;

	while (*p)
	{
		if (lwlatlon_starts_number(p))
		{
			if (*ntokens == capacity || !lwlatlon_parse_number(&p, &tokens[*ntokens].number))
				return false;
			tokens[*ntokens].after = LATLON_ADJACENT;
			tokens[*ntokens].label = label;
			label = LATLON_AXIS_NONE;
			tokens[(*ntokens)++].dir = '\0';
			field_end = p;
			continue;
		}
		size_t step;
		uint32_t cp = lwlatlon_decode_utf8(p, &step);

		if (lwlatlon_word_char(cp))
		{
			const char *word = p;
			char dir = '\0';
			LATLON_AXIS axis = LATLON_AXIS_NONE;
			LATLON_TOKEN *previous = *ntokens ? &tokens[*ntokens - 1] : NULL;
			if (previous && !previous->dir && previous->number.unit && previous->after == LATLON_SPACE &&
			    lwlatlon_direction_link(&p))
				word = p;
			if (!lwlatlon_parse_word(&p, field_end, &dir, &axis))
				return false;
			if (dir)
			{
				if (*ntokens == capacity)
					return false;
				tokens[(*ntokens)++] = (LATLON_TOKEN){.dir = dir, .label = label};
				label = LATLON_AXIS_NONE;
				has_direction = true;
			}
			else if (lwlatlon_word(word, "and", false))
			{
				if (!*ntokens || label)
					return false;
				tokens[*ntokens - 1].after = LATLON_BOUNDARY;
			}
			else
			{
				/* Bind a label to an immediately preceding direction
				 * ("S Lat") or to the first field it introduces. */
				if (!axis)
				{
					/* Only the number scanner may consume a unit. Do not
					 * discard unknown labels after a number as prose. */
					const char *unit = word;
					if ((previous && !previous->dir) || lwlatlon_unit(&unit))
						return false;
					has_prose = true;
					if (previous)
						previous->after = LATLON_BOUNDARY;
				}
				else if (!previous || lwlatlon_dir_axis(previous->dir) != axis ||
					 previous->after == LATLON_BOUNDARY || previous->after == LATLON_COMMA)
				{
					if (label)
						return false;
					label = axis;
				}
				if (previous)
					lwlatlon_separator(previous, cp);
			}
			field_end = NULL;
			continue;
		}
		/* A degree sign can also follow a suffix direction, as in 40S°. */
		if (!lwlatlon_is_separator(cp) && !(*ntokens && tokens[*ntokens - 1].dir && lwlatlon_is_degree(cp)))
			return false;
		if (*ntokens)
			lwlatlon_separator(&tokens[*ntokens - 1], cp);
		p += step;
	}

	/* Only explicit compass letters make surrounding prose safe to skip.
	 * Pair validation requires a letter on both axes if either has one.
	 * Separate arguments are checked independently. */
	return *ntokens > 0 && !label && (!has_prose || has_direction);
}

/* Undo the formatter's two multiplications in reverse order. */
static double
lwlatlon_degrees(double degrees, double minutes, double seconds)
{ return degrees + (minutes + seconds / 60) / 60; }

/* Decode one axis, with the optional hemisphere at either end. */
static bool
lwlatlon_parse_axis(const LATLON_TOKEN *tokens, uint32_t ntokens, LATLON_AXIS axis, double *result)
{
	if (!ntokens || (tokens[0].label && tokens[0].label != axis))
		return false;

	/* Validate every join before removing a prefix or suffix direction. */
	for (uint32_t i = 1; i < ntokens; i++)
	{
		const LATLON_TOKEN *left = &tokens[i - 1];
		const LATLON_TOKEN *right = &tokens[i];
		bool direction = left->dir || right->dir;
		if (right->label || left->after == LATLON_BOUNDARY || (left->after == LATLON_COLON && direction) ||
		    (left->after == LATLON_LABEL && !direction) ||
		    (left->after == LATLON_COMMA && !(left->number.unit && right->number.unit)))
			return false;
	}
	if (tokens[ntokens - 1].after == LATLON_COLON)
		return false;

	char dir = tokens[0].dir;
	if (dir)
	{
		tokens++;
		ntokens--;
	}
	else if ((dir = tokens[ntokens - 1].dir))
		ntokens--;

	if (!ntokens || ntokens > LATLON_MAX_COMPONENTS || (dir && lwlatlon_dir_axis(dir) != axis))
		return false;

	const LATLON_NUMBER *degrees = &tokens[0].number;
	const uint32_t max_degrees = axis == LATLON_AXIS_LAT ? 90 : 180;
	const bool negative_dir = dir == 'S' || dir == 'W';
	const bool negative = degrees->sign == '-';

	if (tokens[ntokens - 1].dir)
		return false;

	/* The default formatter writes a negative zero as -0°-0'-0.000"N
	 * or E. Only accept signed subfields in that exact DMS pattern. */
	if (negative && ntokens == 3 && dir && !negative_dir)
	{
		bool all_negative_zero = true;
		for (uint32_t i = 0; i < ntokens; i++)
		{
			const LATLON_NUMBER *field = &tokens[i].number;
			if (tokens[i].dir || field->unit != i + 1 || field->sign != '-' || field->whole ||
			    field->has_fraction || (i < 2 && tokens[i].after != LATLON_ADJACENT))
				all_negative_zero = false;
		}
		if (all_negative_zero)
		{
			*result = 0;
			return true;
		}
	}

	/* An unlabelled field wider than its normal range can contain two
	 * compact components, even when other components have separators.
	 * A unit identifies the field and permits additional leading zeros. */
	if (tokens[0].dir || degrees->unit > 1 || (dir && degrees->sign && negative != negative_dir) ||
	    (!degrees->unit && degrees->integer_digits > (axis == LATLON_AXIS_LAT ? 2 : 3)) ||
	    degrees->whole > max_degrees || (degrees->whole == max_degrees && degrees->has_fraction))
		return false;

	for (uint32_t i = 1; i < ntokens; i++)
	{
		const LATLON_NUMBER *part = &tokens[i].number;
		const LATLON_NUMBER *previous = &tokens[i - 1].number;
		if (tokens[i].dir || (part->unit ? part->unit != i + 1 : part->integer_digits > 2) ||
		    previous->has_decimal || part->sign || part->whole >= 60 ||
		    (degrees->whole == max_degrees && (part->whole > 0 || part->has_fraction)))
			return false;
	}

	double value = lwlatlon_degrees(
	    degrees->value, ntokens > 1 ? tokens[1].number.value : 0, ntokens > 2 ? tokens[2].number.value : 0);
	*result = value > 0 && (negative_dir || negative) ? -value : value;
	return true;
}

static uint32_t
lwlatlon_count_dirs(const LATLON_TOKEN *tokens, uint32_t ntokens)
{
	uint32_t ndirs = 0;
	for (uint32_t i = 0; i < ntokens; i++)
		ndirs += tokens[i].dir != '\0';
	return ndirs;
}

LWPOINT *
lwpoint_from_latlon_parts(const char *lat, const char *lon)
{
	LATLON_TOKEN lat_tokens[LATLON_MAX_AXIS_TOKENS];
	LATLON_TOKEN lon_tokens[LATLON_MAX_AXIS_TOKENS];
	uint32_t nlat;
	uint32_t nlon;
	double y;
	double x;

	if (lat && lon && lwlatlon_parse_tokens(lat, lat_tokens, LATLON_MAX_AXIS_TOKENS, &nlat) &&
	    lwlatlon_parse_tokens(lon, lon_tokens, LATLON_MAX_AXIS_TOKENS, &nlon) &&
	    lwlatlon_parse_axis(lat_tokens, nlat, LATLON_AXIS_LAT, &y) &&
	    lwlatlon_parse_axis(lon_tokens, nlon, LATLON_AXIS_LON, &x) &&
	    nlat - lwlatlon_count_dirs(lat_tokens, nlat) == nlon - lwlatlon_count_dirs(lon_tokens, nlon))
		return lwpoint_make2d(LATLON_SRID, x, y);

	lwerror("Invalid latitude/longitude text");
	return NULL;
}

static bool
lwlatlon_parse_pair(const LATLON_TOKEN *tokens, uint32_t ntokens, double *lat, double *lon)
{
	if (!ntokens || ntokens % 2)
		return false;

	/* Both halves contain the same number of components and either have
	 * one direction each or neither has a direction. */
	uint32_t half = ntokens / 2;
	/* Adjacent numeric components joined by a unit belong to one axis. */
	if (tokens[half - 1].after == LATLON_ADJACENT && !tokens[half - 1].dir && !tokens[half].dir &&
	    !tokens[half].number.sign)
		return false;
	uint32_t ndirs = lwlatlon_count_dirs(tokens, ntokens);
	if (ndirs)
	{
		if (ndirs != 2 || lwlatlon_count_dirs(tokens, half) != 1)
			return false;

		char dir = tokens[0].dir ? tokens[0].dir : tokens[half - 1].dir;
		if (lwlatlon_dir_axis(dir) == LATLON_AXIS_LON)
			return lwlatlon_parse_axis(tokens, half, LATLON_AXIS_LON, lon) &&
			       lwlatlon_parse_axis(tokens + half, half, LATLON_AXIS_LAT, lat);
	}
	return lwlatlon_parse_axis(tokens, half, LATLON_AXIS_LAT, lat) &&
	       lwlatlon_parse_axis(tokens + half, half, LATLON_AXIS_LON, lon);
}

LWPOINT *
lwpoint_from_latlon(const char *input)
{
	LATLON_TOKEN tokens[2 * LATLON_MAX_AXIS_TOKENS];
	uint32_t ntokens;
	double lat;
	double lon;

	if (input && lwlatlon_parse_tokens(input, tokens, 2 * LATLON_MAX_AXIS_TOKENS, &ntokens) &&
	    lwlatlon_parse_pair(tokens, ntokens, &lat, &lon))
		return lwpoint_make2d(LATLON_SRID, lon, lat);

	lwerror("Invalid latitude/longitude text");
	return NULL;
}

/* Ensures the given lat and lon are in the "normal" range:
 * -90 to +90 for lat, -180 to +180 for lon. */
static void
lwprint_normalize_latlon(double *lat, double *lon)
{
	/* First remove all the truly excessive trips around the world via up or down.
	 * fmod reduces in O(1); a plain subtraction loop never terminates for
	 * magnitudes where the ULP exceeds 360 (above ~4.6e18). */
	*lat = fmod(*lat, 360.0);
	if (*lat > 270)
		*lat -= 360;
	else if (*lat < -270)
		*lat += 360;

	/* Now see if latitude is past the top or bottom of the world.
	 * Past 90  or -90 puts us on the other side of the earth,
	 * so wrap latitude and add 180 to longitude to reflect that. */
	if (*lat > 90)
	{
		*lat = 180 - *lat;
		*lon += 180;
	}
	if (*lat < -90)
	{
		*lat = -180 - *lat;
		*lon += 180;
	}
	/* Now make sure lon is in the normal range.  Wrapping longitude
	 * has no effect on latitude. */
	*lon = fmod(*lon, 360.0);
	if (*lon > 180)
		*lon -= 360;
	else if (*lon < -180)
		*lon += 360;
}

#define WORK_SIZE 1024

/*
 * Write high-precision seconds by rounding the original coordinate once.
 * A binary64 fraction times 3600 is still dyadic: multiplying the 53-bit
 * significand by 225 fits in 64 bits, and the remaining factor is 2^4.
 */
static void
lwlatlon_precise_seconds(double fraction, double *degrees, double *minutes, int width, int precision, char *output)
{
	int exponent;
	uint64_t numerator = (uint64_t)ldexp(frexp(fraction, &exponent), DBL_MANT_DIG) * 225;
	unsigned shift = DBL_MANT_DIG - exponent - 4;
	unsigned whole = shift < 64 ? numerator >> shift : 0;
	unsigned seconds = whole % 60;
	char digits[WORK_SIZE] = {0};
	const char *point = localeconv()->decimal_point;
	size_t point_length = strlen(point);
	int length;

	/* Store the remainder aligned to the high end of the last limb.
	 * Each multiplication by 10 shifts out exactly one decimal digit. */
	uint32_t rem[(2 * DBL_MANT_DIG - DBL_MIN_EXP + 31) / 32] = {0};
	unsigned limbs = (shift + 31) / 32;
	unsigned pad = limbs * 32 - shift;
	if (shift < 64)
		numerator -= (uint64_t)whole << shift;
	rem[0] = (uint32_t)(numerator << pad);
	rem[1] = (uint32_t)(numerator >> (32 - pad));
	if (pad)
		rem[2] = (uint32_t)(numerator >> (64 - pad));
	for (int i = 0; i < precision; i++)
	{
		uint64_t digit = 0;
		for (unsigned j = 0; j < limbs; j++)
		{
			digit += (uint64_t)rem[j] * 10;
			rem[j] = (uint32_t)digit;
			digit >>= 32;
		}
		digits[i] = '0' + digit;
	}

	/* A half rounds to even, as in the usual nearest printf rounding. */
	if (rem[limbs - 1] >= UINT32_C(0x80000000))
	{
		uint32_t tail = rem[limbs - 1] & UINT32_C(0x7fffffff);
		int i = precision - 1;

		for (unsigned j = 0; j + 1 < limbs && !tail; j++)
			tail = rem[j];
		if (tail || (i >= 0 ? ((digits[i] - '0') & 1) : (seconds & 1)))
		{
			for (; i >= 0 && digits[i] == '9'; i--)
				digits[i] = '0';
			if (i >= 0)
				digits[i]++;
			else
				seconds++;
		}
	}

	unsigned mins = whole / 60;
	*minutes = mins;
	if (seconds == 60)
	{
		seconds = 0;
		if (++*minutes == 60)
		{
			*degrees += 1;
			*minutes = 0;
		}
	}

	/* printf's field width covers the decimal point and fractional digits. */
	width -= precision + (int)point_length;
	length = snprintf(output, WORK_SIZE, "%*u%s", width > 0 ? width : 0, seconds, point);
	if (length < 0 || length + precision >= WORK_SIZE)
	{
		lwerror("Bad format, seconds (SS.SSS) number of digits was greater than our working limit.");
		return;
	}
	if (precision > 0)
		memcpy(output + length, digits, precision);
	output[length + precision] = '\0';
}

static void
lwlatlon_format_neg_zero(char *piece, size_t piece_size, int width, int dec_digits)
{
	char tmp[WORK_SIZE + 2];
	int len;
	size_t pad = 0;

	if (piece_size == 0)
		return;
	len = snprintf(tmp, sizeof(tmp), "-%.*f", dec_digits, 0.0);
	if (len < 0)
	{
		piece[0] = '\0';
		return;
	}
	if ((size_t)len >= piece_size)
		len = (int)(piece_size - 1);
	if (width > len)
	{
		pad = (size_t)(width - len);
		if (pad >= piece_size)
			pad = piece_size - 1;
		memset(piece, ' ', pad);
		if ((size_t)len >= piece_size - pad)
			len = (int)(piece_size - 1 - pad);
	}
	memcpy(piece + pad, tmp, (size_t)len);
	piece[pad + (size_t)len] = '\0';
}

/* Converts a single double to DMS given the specified DMS format string.
 * Symbols are specified since N/S or E/W are the only differences when printing
 * lat vs. lon.  They are only used if the "C" (compass dir) token appears in the
 * format string.
 * NOTE: Format string and symbols are required to be in UTF-8. */
static char *
lwdouble_to_dms(double val,
		const char *pos_dir_symbol,
		const char *neg_dir_symbol,
		const char *format,
		const double *template_parts)
{
	/* 3 numbers, 1 sign or compass dir, and 5 possible strings (degree signs, spaces, misc text, etc) between or
	 * around them.*/
#define NUM_PIECES 9
	char pieces[NUM_PIECES][WORK_SIZE];
	int current_piece = 0;
	int is_negative = 0;
	bool is_neg_zero = false;

	double degrees = 0.0;
	double minutes = 0.0;
	double seconds = 0.0;
	bool precise_seconds = false;

	int compass_dir_piece = -1;

	int reading_deg = 0;
	int deg_digits = 0;
	int deg_has_decpoint = 0;
	int deg_dec_digits = 0;
	int deg_piece = -1;

	int reading_min = 0;
	int min_digits = 0;
	int min_has_decpoint = 0;
	int min_dec_digits = 0;
	int min_piece = -1;

	int reading_sec = 0;
	int sec_digits = 0;
	int sec_has_decpoint = 0;
	int sec_dec_digits = 0;
	int sec_piece = -1;

	int format_length = ((NULL == format) ? 0 : strlen(format));

	char *result;

	int index, following_byte_index;
	int multibyte_char_width = 1;

	/* Initialize the working strs to blank.  We may not populate all of them, and
	 * this allows us to concat them all at the end without worrying about how many
	 * we actually needed. */
	for (index = 0; index < NUM_PIECES; index++)
	{
		pieces[index][0] = '\0';
	}

	/* If no format is provided, use a default. */
	if (0 == format_length)
	{
		/* C2B0 is UTF-8 for the degree symbol. */
		format =
		    "D\xC2\xB0"
		    "M'S.SSS\"C";
		format_length = strlen(format);
	}
	else if (format_length > WORK_SIZE)
	{
		/* Sanity check, we don't want to overwrite an entire piece of work and no one should need a 1K-sized
		 * format string anyway. */
		lwerror("Bad format, exceeds maximum length (%d).", WORK_SIZE);
	}

	for (index = 0; index < format_length; index++)
	{
		char next_char = format[index];
		switch (next_char)
		{
		case 'D':
			if (reading_deg)
			{
				/* If we're reading degrees, add another digit. */
				deg_has_decpoint ? deg_dec_digits++ : deg_digits++;
			}
			else
			{
				/* If we're not reading degrees, we are now. */
				current_piece++;
				deg_piece = current_piece;
				if (deg_digits > 0)
				{
					lwerror("Bad format, cannot include degrees (DD.DDD) more than once.");
				}
				reading_deg = 1;
				reading_min = 0;
				reading_sec = 0;
				deg_digits++;
			}
			break;
		case 'M':
			if (reading_min)
			{
				/* If we're reading minutes, add another digit. */
				min_has_decpoint ? min_dec_digits++ : min_digits++;
			}
			else
			{
				/* If we're not reading minutes, we are now. */
				current_piece++;
				min_piece = current_piece;
				if (min_digits > 0)
				{
					lwerror("Bad format, cannot include minutes (MM.MMM) more than once.");
				}
				reading_deg = 0;
				reading_min = 1;
				reading_sec = 0;
				min_digits++;
			}
			break;
		case 'S':
			if (reading_sec)
			{
				/* If we're reading seconds, add another digit. */
				sec_has_decpoint ? sec_dec_digits++ : sec_digits++;
			}
			else
			{
				/* If we're not reading seconds, we are now. */
				current_piece++;
				sec_piece = current_piece;
				if (sec_digits > 0)
				{
					lwerror("Bad format, cannot include seconds (SS.SSS) more than once.");
				}
				reading_deg = 0;
				reading_min = 0;
				reading_sec = 1;
				sec_digits++;
			}
			break;
		case 'C':
			/* We're done reading anything else we might have been reading. */
			if (reading_deg || reading_min || reading_sec)
			{
				/* We were reading something, that means this is the next piece. */
				reading_deg = 0;
				reading_min = 0;
				reading_sec = 0;
			}
			current_piece++;

			if (compass_dir_piece >= 0)
			{
				lwerror("Bad format, cannot include compass dir (C) more than once.");
			}
			/* The compass dir is a piece all by itself.  */
			compass_dir_piece = current_piece;
			current_piece++;
			break;
		case '.':
			/* If we're reading deg, min, or sec, we want a decimal point for it. */
			if (reading_deg)
			{
				deg_has_decpoint = 1;
			}
			else if (reading_min)
			{
				min_has_decpoint = 1;
			}
			else if (reading_sec)
			{
				sec_has_decpoint = 1;
			}
			else
			{
				/* Not reading anything, just pass through the '.' */
				strncat(pieces[current_piece], &next_char, 1);
			}
			break;
		default:
			/* Any other char is just passed through unchanged.  But it does mean we are done reading D, M,
			 * or S.*/
			if (reading_deg || reading_min || reading_sec)
			{
				/* We were reading something, that means this is the next piece. */
				current_piece++;
				reading_deg = 0;
				reading_min = 0;
				reading_sec = 0;
			}

			/* Check if this is a multi-byte UTF-8 character.  If so go ahead and read the rest of the bytes
			 * as well. */
			multibyte_char_width = 1;
			if (next_char & 0x80)
			{
				if ((next_char & 0xF8) == 0xF0)
				{
					multibyte_char_width += 3;
				}
				else if ((next_char & 0xF0) == 0xE0)
				{
					multibyte_char_width += 2;
				}
				else if ((next_char & 0xE0) == 0xC0)
				{
					multibyte_char_width += 1;
				}
				else
				{
					lwerror(
					    "Bad format, invalid high-order byte found first, format string may not be UTF-8.");
				}
			}
			if (multibyte_char_width > 1)
			{
				if (index + multibyte_char_width > format_length ||
				    (!template_parts && index + multibyte_char_width == format_length))
				{
					lwerror(
					    "Bad format, UTF-8 character first byte found with insufficient following bytes, format string may not be UTF-8.");
				}
				for (following_byte_index = (index + 1);
				     following_byte_index < (index + multibyte_char_width);
				     following_byte_index++)
				{
					if ((format[following_byte_index] & 0xC0) != 0x80)
					{
						lwerror(
						    "Bad format, invalid byte found following leading byte of multibyte character, format string may not be UTF-8.");
					}
				}
			}
			/* Copy all the character's bytes into the current piece. */
			strncat(pieces[current_piece], &(format[index]), multibyte_char_width);
			/* Now increment index past the rest of those bytes. */
			index += multibyte_char_width - 1;
			break;
		}
		if (current_piece >= NUM_PIECES)
		{
			lwerror("Internal error, somehow needed more pieces than it should.");
		}
	}
	if (deg_piece < 0)
	{
		lwerror("Bad format, degrees (DD.DDD) must be included.");
	}

	/* Divvy the number up into D, DM, or DMS */
	uint64_t val_bits;
	memcpy(&val_bits, &val, sizeof(val_bits));
	if (val < 0)
	{
		val *= -1;
		is_negative = 1;
	}
	double fraction = 0;
	degrees = val;
	if (min_digits > 0)
	{
		/* Break degrees to integer and use fraction for minutes */
		fraction = modf(val, &degrees);
		minutes = fraction * 60;
	}
	if (sec_digits > 0)
	{
		if (0 == min_digits)
		{
			lwerror("Bad format, cannot include seconds (SS.SSS) without including minutes (MM.MMM).");
		}
		if (sec_digits + sec_dec_digits + 2 > WORK_SIZE)
			lwerror("Bad format, seconds (SS.SSS) number of digits was greater than our working limit.");
		seconds = modf(minutes, &minutes) * 60;
		/* At high precision a whole minute may not survive conversion
		 * to decimal degrees and back. Preserve explicit zero seconds
		 * when validating the supplied template fields. */
		if (template_parts && val != 0 && template_parts[2] == 0 && template_parts[1] < 60 &&
		    template_parts[1] == floor(template_parts[1]) && template_parts[0] == floor(template_parts[0]))
		{
			degrees = template_parts[0];
			minutes = template_parts[1];
			seconds = 0;
		}
		else if (sec_dec_digits >= 8 && val > 0 && isfinite(val))
		{
			lwlatlon_precise_seconds(
			    fraction, &degrees, &minutes, sec_digits, sec_dec_digits, pieces[sec_piece]);
			precise_seconds = true;
		}
		else if (sec_dec_digits < 8 && (!template_parts || template_parts[2] == 60))
		{
			/* Preserve legacy rounding at the lower precisions. */
			double scale = pow(10.0, sec_dec_digits);
			if (round(seconds * scale) >= 60 * scale)
			{
				seconds = 0;
				if (++minutes >= 60)
				{
					degrees += 1;
					minutes = 0;
				}
			}
		}
	}

	/* Handle the compass direction.  If not using compass dir, display degrees as a positive/negative number. */
	if (compass_dir_piece >= 0)
	{
		strcpy(pieces[compass_dir_piece], is_negative ? neg_dir_symbol : pos_dir_symbol);
	}
	else if (is_negative)
	{
		degrees *= -1;
	}

	/* MSVCRT modf(-0.0, &iptr) returns +0.0 for the fractional part instead
	 * of -0.0, and -fno-signed-zeros lets compilers fold -0.0 to +0.0 before
	 * snprintf(). Track the IEEE 754 negative-zero bit pattern explicitly
	 * and format "-0" strings directly. */
	is_neg_zero = (val_bits == (UINT64_C(1) << 63));

	/* Format the degrees into their string piece. */
	if (deg_digits + deg_dec_digits + 2 > WORK_SIZE)
	{
		lwerror("Bad format, degrees (DD.DDD) number of digits was greater than our working limit.");
	}
	if (deg_piece >= 0)
	{
		if (is_neg_zero)
			lwlatlon_format_neg_zero(pieces[deg_piece], WORK_SIZE, deg_digits, deg_dec_digits);
		else
			snprintf(pieces[deg_piece], WORK_SIZE, "%*.*f", deg_digits, deg_dec_digits, degrees);
	}

	if (min_piece >= 0)
	{
		/* Format the minutes into their string piece. */
		if (min_digits + min_dec_digits + 2 > WORK_SIZE)
		{
			lwerror("Bad format, minutes (MM.MMM) number of digits was greater than our working limit.");
		}
		if (is_neg_zero)
			lwlatlon_format_neg_zero(pieces[min_piece], WORK_SIZE, min_digits, min_dec_digits);
		else
			snprintf(pieces[min_piece], WORK_SIZE, "%*.*f", min_digits, min_dec_digits, minutes);
	}
	if (sec_piece >= 0 && !precise_seconds)
	{
		if (is_neg_zero)
			lwlatlon_format_neg_zero(pieces[sec_piece], WORK_SIZE, sec_digits, sec_dec_digits);
		else
			snprintf(pieces[sec_piece], WORK_SIZE, "%*.*f", sec_digits, sec_dec_digits, seconds);
	}

	/* Allocate space for the result.  Leave plenty of room for excess digits, negative sign, etc.*/
	result = (char *)lwalloc(format_length + WORK_SIZE);
	memset(result, 0, format_length + WORK_SIZE);

	/* Append all the pieces together. There may be less than 9, but in that case the rest will be blank. */
	strcpy(result, pieces[0]);
	for (index = 1; index < NUM_PIECES; index++)
	{
		strcat(result, pieces[index]);
	}

	return result;
}

/* A template can concatenate variable-width fields.  Enumerate the possible
 * field boundaries and reject multiple distinct results rather than guessing. */
typedef struct {
	const char *format;
	const char *input;
	size_t input_len;
	LATLON_AXIS axis;
	double parts[3];
	size_t seconds_decimals;
	bool negative;
	char dir;
	bool found;
	bool ambiguous;
	double result;
} LATLON_TEMPLATE;

static bool
lwlatlon_template_render_matches(const LATLON_TEMPLATE *state, double value)
{
	char *rendered = lwdouble_to_dms(value,
					 state->axis == LATLON_AXIS_LAT ? "N" : "E",
					 state->axis == LATLON_AXIS_LAT ? "S" : "W",
					 state->format,
					 state->parts);
	bool matches = strlen(rendered) == state->input_len && !memcmp(rendered, state->input, state->input_len);
	lwfree(rendered);
	return matches;
}

static void
lwlatlon_template_match(LATLON_TEMPLATE *state, const char *format, const char *input)
{
	if (state->ambiguous)
		return;
	if (!*format)
	{
		if (*input)
			return;
		double d = state->parts[0], m = state->parts[1], s = state->parts[2];
		double limit = state->axis == LATLON_AXIS_LAT ? 90 : 180;
		double value = lwlatlon_degrees(d, m, s);
		/* For a high-precision whole minute, round the complete
		 * coordinate once, as the intermediate division can move the
		 * result past the formatter's zero-seconds interval. */
		if (state->seconds_decimals >= 8 && s == 0 && m < 60 && m == floor(m) && d == floor(d))
			value = (60 * d + m) / 60;
		if (m > 60 || (m == 60 && s != 0) || s > 60 || value > limit)
			return;
		if (value > 0 && (state->negative || state->dir == 'S' || state->dir == 'W'))
			value = -value;
		bool matches = lwlatlon_template_render_matches(state, value);
		/* Inverting each sexagesimal division can lose a rounding step.
		 * Only accept a neighbor that reproduces the entire axis. */
		if (!matches && (s > 0 || (m > 0 && m < 60)))
		{
			double lower = value, upper = value;
			for (int i = 0; i < (s > 0 ? 2 : 1) && !matches; i++)
			{
				lower = nextafter(lower, -limit);
				upper = nextafter(upper, limit);
				if (lwlatlon_template_render_matches(state, lower))
				{
					value = lower;
					matches = true;
				}
				else if (lwlatlon_template_render_matches(state, upper))
				{
					value = upper;
					matches = true;
				}
			}
		}
		/* ST_AsLatLonText can round decimal minutes to 60 without carrying. */
		if (!matches && m == 60 && s == 0)
		{
			double below = nextafter(fabs(value), 0.0);
			if (value < 0)
				below = -below;
			matches = lwlatlon_template_render_matches(state, below);
		}
		/* Negative zero prints a minus on every field and N or E.
		 * With -fno-signed-zeros the compiler can turn a literal -0.0
		 * into +0.0. Read the sign at run time for the format check. */
		if (!matches && value == 0 && state->negative)
			matches = lwlatlon_template_render_matches(state, strtod("-0", NULL));
		/* Rounded negative values can be printed as zero with a negative sign or hemisphere. */
		if (!matches && value == 0 && (state->negative || state->dir == 'S' || state->dir == 'W'))
			matches = lwlatlon_template_render_matches(state, -nextafter(0.0, 1.0));
		if (matches)
		{
			if (state->found && state->result != value)
				state->ambiguous = true;
			state->found = true;
			/* A rounded zero has no hemisphere to preserve. */
			state->result = value;
		}
		return;
	}
	if (*format == 'C')
	{
		char dir = *input;
		if ((state->axis == LATLON_AXIS_LAT && (dir == 'N' || dir == 'S')) ||
		    (state->axis == LATLON_AXIS_LON && (dir == 'E' || dir == 'W')))
		{
			state->dir = dir;
			lwlatlon_template_match(state, format + 1, input + 1);
			state->dir = 0;
		}
		return;
	}
	if (*format == 'D' || *format == 'M' || *format == 'S')
	{
		char kind = *format;
		int part = kind == 'D' ? 0 : kind == 'M' ? 1 : 2;
		size_t decimals = 0;
		bool dot = false;
		while (*format == kind || *format == '.')
		{
			if (*format == '.')
				dot = true;
			else if (dot)
				decimals++;
			format++;
		}
		if (part == 2)
			state->seconds_decimals = decimals;
		while (*input == ' ')
			input++;
		bool negative = false;
		if (*input == '-')
		{
			negative = true;
			input++;
		}
		bool previous_negative = state->negative;
		const char *number_start = input;
		double whole = 0;
		/* No valid axis field has more than three significant integer digits. */
		for (size_t n = 0; n < 3 && lw_ascii_isdigit(*input); n++)
		{
			whole = whole * 10 + (*input++ - '0');
			const char *end = input;
			double value = whole;
			if (decimals)
			{
				const char *decimal = localeconv()->decimal_point;
				size_t decimal_len = strlen(decimal);
				if (!decimal_len || strncmp(end, decimal, decimal_len) != 0)
					continue;
				end += decimal_len;
				bool valid = true;
				for (size_t i = 0; i < decimals; i++)
				{
					if (!lw_ascii_isdigit(*end++))
					{
						valid = false;
						break;
					}
				}
				if (!valid)
					continue;
				/* strtod rounds the decimal on platforms where long double is only double. */
				char number[2049];
				size_t length = end - number_start;
				if (length >= sizeof(number))
					continue;
				memcpy(number, number_start, length);
				number[length] = 0;
				value = strtod(number, NULL);
			}
			/* A minus on a subfield is possible only for a formatted
			 * negative zero. Full rendering below verifies all signs. */
			if (negative && part != 0 && value != 0)
				continue;
			state->parts[part] = value;
			if (kind == 'D')
				state->negative = negative;
			lwlatlon_template_match(state, format, end);
			state->negative = previous_negative;
		}
		return;
	}
	if (*input == *format && *input)
		lwlatlon_template_match(state, format + 1, input + 1);
}

static bool
lwlatlon_template_axis(const char *input,
		       size_t length,
		       LATLON_AXIS axis,
		       const char *format,
		       double *result,
		       bool *ambiguous)
{
	if (length > 2048)
		return false;
	char *copy = lwalloc(length + 1);
	memcpy(copy, input, length);
	copy[length] = 0;
	LATLON_TEMPLATE state = {.format = format, .input = copy, .input_len = length, .axis = axis};
	lwlatlon_template_match(&state, format, copy);
	lwfree(copy);
	if (state.ambiguous)
		*ambiguous = true;
	if (!state.found)
		return false;
	*result = state.result;
	return true;
}

LWPOINT *
lwpoint_from_latlon_template(const char *first, const char *second, const char *format)
{
	if (!format || !*format)
		return second ? lwpoint_from_latlon_parts(first, second) : lwpoint_from_latlon(first);
	/* Each formatter output is bounded by its format and work buffer sizes. */
	if (!first || strlen(first) > 4097 || (second && strlen(second) > 2048))
	{
		lwerror("Invalid or ambiguous latitude/longitude text for format");
		return NULL;
	}
	/* Use the formatter as the format validator as well as the output oracle. */
	const double zero[3] = {0};
	char *sample = lwdouble_to_dms(0, "N", "S", format, zero);
	lwfree(sample);
	double lat = 0, lon = 0;
	bool found = false, ambiguous = false;
	if (second)
		found = lwlatlon_template_axis(first, strlen(first), LATLON_AXIS_LAT, format, &lat, &ambiguous) &&
			lwlatlon_template_axis(second, strlen(second), LATLON_AXIS_LON, format, &lon, &ambiguous);
	else
	{
		for (const char *p = first; *p; p++)
		{
			if (*p != ' ')
				continue;
			double y, x;
			bool axis_ambiguous = false;
			if (lwlatlon_template_axis(first, p - first, LATLON_AXIS_LAT, format, &y, &axis_ambiguous) &&
			    lwlatlon_template_axis(p + 1, strlen(p + 1), LATLON_AXIS_LON, format, &x, &axis_ambiguous))
			{
				if (axis_ambiguous || (found && (lat != y || lon != x)))
					ambiguous = true;
				lat = y;
				lon = x;
				found = true;
			}
		}
	}
	if (!found || ambiguous)
	{
		lwerror("Invalid or ambiguous latitude/longitude text for format");
		return NULL;
	}
	return lwpoint_make2d(LATLON_SRID, lon, lat);
}

/* Print two doubles (lat and lon) in DMS form using the specified format.
 * First normalizes them so they will display as -90 to 90 and -180 to 180.
 * Format string may be null or 0-length, in which case a default format will be used.
 * NOTE: Format string is required to be in UTF-8.
 * NOTE2: returned string is lwalloc'ed, caller is responsible to lwfree it up
 */
static char *
lwdoubles_to_latlon(double lat, double lon, const char *format)
{
	char *lat_text;
	char *lon_text;
	char *result;
	size_t sz;

	/* Normalize lat/lon to the normal (-90 to 90, -180 to 180) range. */
	lwprint_normalize_latlon(&lat, &lon);
	/* This is somewhat inefficient as the format is parsed twice. */
	lat_text = lwdouble_to_dms(lat, "N", "S", format, NULL);
	lon_text = lwdouble_to_dms(lon, "E", "W", format, NULL);

	/* lat + lon + a space between + the null terminator. */
	sz = strlen(lat_text) + strlen(lon_text) + 2;
	result = (char *)lwalloc(sz);
	snprintf(result, sz, "%s %s", lat_text, lon_text);
	lwfree(lat_text);
	lwfree(lon_text);
	return result;
}

/* Print the X (lon) and Y (lat) of the given point in DMS form using
 * the specified format.
 * First normalizes the values so they will display as -90 to 90 and -180 to 180.
 * Format string may be null or 0-length, in which case a default format will be used.
 * NOTE: Format string is required to be in UTF-8.
 * NOTE2: returned string is lwalloc'ed, caller is responsible to lwfree it up
 */
char *
lwpoint_to_latlon(const LWPOINT *pt, const char *format)
{
	const POINT2D *p;
	if (NULL == pt)
	{
		lwerror("Cannot convert a null point into formatted text.");
		return NULL;
	}
	if (lwgeom_is_empty((LWGEOM *)pt))
	{
		lwerror("Cannot convert an empty point into formatted text.");
		return NULL;
	}
	p = getPoint2d_cp(pt->point, 0);
	return lwdoubles_to_latlon(p->y, p->x, format);
}

/*
 * Print an ordinate value using at most **maxdd** number of decimal digits
 * The actual number of printed decimal digits may be less than the
 * requested ones if out of significant digits.
 *
 * The function will write at most OUT_DOUBLE_BUFFER_SIZE bytes, including the
 * terminating NULL.
 * It returns the number of bytes written (excluding the final NULL)
 *
 */
int
lwprint_double(double d, int maxdd, char *buf)
{
	int length;
	double ad = fabs(d);
	int precision = FP_MAX(0, maxdd);

	if (ad <= OUT_MIN_DOUBLE || ad >= OUT_MAX_DOUBLE)
	{
		length = d2sexp_buffered_n(d, precision, buf);
	}
	else
	{
		length = d2sfixed_buffered_n(d, precision, buf);
	}
	buf[length] = '\0';

	return length;
}
