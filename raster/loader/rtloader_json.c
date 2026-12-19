/**********************************************************************
 *
 * PostGIS Raster loader
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "rtloader_json.h"
#include "lwascii.h"
#include "cpl_conv.h"
#include "cpl_string.h"

static bool
hex_quad(const char *s, uint32_t *value)
{
	uint32_t code = 0;
	for (size_t i = 0; i < 4; i++)
	{
		uint8_t ch = lw_ascii_tolower(s[i]);
		if (lw_ascii_isdigit(ch))
			code = code * 16 + (ch - '0');
		else if (ch >= 'a' && ch <= 'f')
			code = code * 16 + (ch - 'a' + 10);
		else
			return false;
	}
	*value = code;
	return true;
}

/* GDAL accepts UTF-8 encodings of UTF-16 surrogates. PostgreSQL does not. */
static size_t
utf8_width(const char *s, size_t left)
{
	uint8_t ch = *s;
	uint8_t width = ch < 0xE0 ? 2 : ch < 0xF0 ? 3 : 4;
	if (ch < 0xC2 || ch > 0xF4 || left < width || !CPLIsUTF8(s, width))
		return 0;
	if (ch == 0xED && (uint8_t)s[1] >= 0xA0)
		return 0;
	return width;
}

/* Use only ASCII in the SQL stream, even for a non-UTF8 client. */
static void
append_unicode(stringbuffer_t *json, const char *s, size_t width)
{
	uint32_t code = s[0] & (0x7F >> width);
	for (size_t i = 1; i < width; i++)
		code = (code << 6) | (s[i] & 0x3F);
	if (code > 0xFFFF)
	{
		code -= 0x10000;
		stringbuffer_aprintf(json, "\\u%04X", 0xD800 + (code >> 10));
		code = 0xDC00 + (code & 0x3FF);
	}
	stringbuffer_aprintf(json, "\\u%04X", code);
}

/* A JSON key or value can spell any part of _xHHHH as a Unicode
 * escape. Raw strings use the same test without interpreting backslashes. */
static bool
byte_token_prefix(const char *s, bool document)
{
	static const uint8_t prefix[] = "_x";
	for (size_t i = 0; i < 6; i++)
	{
		uint32_t ch = *s++;
		if (document && ch == '\\' && *s == 'u')
		{
			if (!hex_quad(s + 1, &ch))
				return false;
			s += 5;
		}
		if (i < 2)
		{
			if (ch != prefix[i])
				return false;
		}
		else if (!ch || ch > 127 || !strchr("0123456789abcdefABCDEF", ch))
			return false;
	}
	return true;
}

/**
 * Append a quoted JSON string. Escape the leading underscore of _xHHHH
 * even if the trailing underscore would come from the next byte's escape.
 */
void
rtloader_json_escape(stringbuffer_t *json, const char *str, size_t length)
{
	static const char escapes[] = "\"\\\b\f\n\r\t";
	static const char codes[] = "\"\\bfnrt";
	stringbuffer_append_char(json, '"');
	for (size_t i = 0; i < length;)
	{
		const char *s = str + i;
		uint8_t ch = *s;
		size_t width = ch < 0x80 ? 1 : utf8_width(s, length - i);
		if (!ch || !width || (ch == '_' && length - i >= 6 && byte_token_prefix(s, false)))
		{
			stringbuffer_aprintf(json, "_x00%02X_", ch);
			width = 1;
		}
		else if (width > 1)
			append_unicode(json, s, width);
		else if (ch < 0x20 || ch == '"' || ch == '\\')
		{
			const char *escape = strchr(escapes, ch);
			if (escape)
			{
				stringbuffer_append_char(json, '\\');
				stringbuffer_append_char(json, codes[escape - escapes]);
			}
			else
				stringbuffer_aprintf(json, "\\u%04X", ch);
		}
		else
			stringbuffer_append_char(json, ch);
		i += width;
	}
	stringbuffer_append(json, "\"");
}

/* Check the JSON grammar without converting numbers to doubles or accepting
 * extensions such as comments, trailing commas and NaN. json-c is optional.
 * Each scanner returns the next byte, or NULL on invalid input. */
static const char *
json_string_end(const char *s, const char *end)
{
	while (*s != '"')
	{
		uint8_t ch = *s;
		uint32_t code;
		if (ch < 0x20)
			return NULL;
		if (ch >= 0x80)
		{
			size_t width = utf8_width(s, end - s);
			if (!width)
				return NULL;
			s += width;
			continue;
		}
		s++;
		if (ch != '\\')
			continue;
		if (*s && strchr("\"\\/bfnrt", *s))
		{
			s++;
			continue;
		}
		if (*s != 'u' || !hex_quad(s + 1, &code) || !code || (code >= 0xDC00 && code <= 0xDFFF))
			return NULL;
		s += 5;
		if (code >= 0xD800 && code <= 0xDBFF)
		{
			if (strncmp(s, "\\u", 2) != 0 || !hex_quad(s + 2, &code) || code < 0xDC00 || code > 0xDFFF)
				return NULL;
			s += 6;
		}
	}
	return s + 1;
}

static const char *
json_number_end(const char *s)
{
	const char *first;
	int64_t digits;
	int64_t scale = 0;
	int64_t exponent = 0;
	bool zero;
	if (*s == '-')
		s++;
	if (!lw_ascii_isdigit(*s))
		return NULL;
	first = s;
	s += *s == '0' ? 1 : strspn(s, "0123456789");
	digits = s - first;
	if (*s == '.')
	{
		s++;
		if (!lw_ascii_isdigit(*s))
			return NULL;
		scale = strspn(s, "0123456789");
		s += scale;
	}
	/* jsonb stores numbers as numeric. Count from the first nonzero
	 * digit, but retain the scale even for zero and trailing zeroes. */
	while (first < s && (*first == '0' || *first == '.'))
	{
		if (*first == '0')
			digits--;
		first++;
	}
	zero = first == s;
	if (*s == 'e' || *s == 'E')
	{
		bool negative;
		s++;
		negative = *s == '-';
		if (*s == '+' || negative)
			s++;
		if (!lw_ascii_isdigit(*s))
			return NULL;
		do
		{
			exponent = 10 * exponent + (*s++ - '0');
			/* PostgreSQL 14 and 15 reject this boundary even for zero. */
			if (exponent >= INT32_MAX / 2)
				return NULL;
		} while (lw_ascii_isdigit(*s));
		if (negative)
			exponent = -exponent;
	}
	if (scale - exponent > 16383 || (!zero && digits + exponent > 131072))
		return NULL;
	return s;
}

static const char *
skip_json_space(const char *s)
{ return s + strspn(s, " \n\r\t"); }

/* Track the expected closing delimiters without recursing on input.
 * Beyond this depth even a valid document can exhaust the backend's
 * default stack during jsonb input. Preserve such documents as text. */
static bool
json_document_valid(const char *s, const char *end)
{
	char close[12288];
	size_t depth = 0;

	s = skip_json_space(s);
	for (;;)
	{
		if (depth && close[depth - 1] == '}')
		{
			if (*s != '"' || !(s = json_string_end(s + 1, end)))
				return false;
			s = skip_json_space(s);
			if (*s != ':')
				return false;
			s = skip_json_space(s + 1);
		}

		if (*s == '{' || *s == '[')
		{
			if (depth == sizeof(close))
				return false;
			close[depth++] = *s == '{' ? '}' : ']';
			s = skip_json_space(s + 1);
			if (*s != close[depth - 1])
				continue;
		}
		else if (*s == '"')
			s = json_string_end(s + 1, end);
		else if (!strncmp(s, "true", 4) || !strncmp(s, "null", 4))
			s += 4;
		else if (!strncmp(s, "false", 5))
			s += 5;
		else
			s = json_number_end(s);
		if (!s)
			return false;

		s = skip_json_space(s);
		while (depth && *s == close[depth - 1])
		{
			depth--;
			s = skip_json_space(s + 1);
		}
		if (!depth)
			return s == end;
		if (*s != ',')
			return false;
		s = skip_json_space(s + 1);
	}
}

/** Append a validated json:* document or quote the original bytes as text. */
void
rtloader_json_document(stringbuffer_t *json, const char *str)
{
	size_t length = strlen(str);
	const char *end = str + length;
	const char *start;
	if (!json_document_valid(str, end))
	{
		rtloader_json_escape(json, str, length);
		return;
	}

	start = str;
	for (const char *s = str; s < end;)
	{
		uint8_t ch = *s;
		if (ch >= 0x80)
		{
			size_t width;
			stringbuffer_append_len(json, start, s - start);
			width = utf8_width(s, end - s);
			append_unicode(json, s, width);
			s += width;
		}
		else if ((ch == '_' || ch == '\\') && byte_token_prefix(s, true))
		{
			stringbuffer_append_len(json, start, s - start);
			stringbuffer_append(json, "_x005F_");
			s += ch == '_' ? 1 : 6;
		}
		else
		{
			/* Skip both bytes of an escaped backslash before looking for \u. */
			s += ch == '\\' ? 2 : 1;
			continue;
		}
		start = s;
	}
	stringbuffer_append(json, start);
}

/* GDAL splits at the first '='. Keep whitespace and all subsequent '=' bytes. */
static char *
metadata_key(const char *item, const char *equals)
{
	size_t length = equals - item;
	char *key = CPLMalloc(length + 1);
	memcpy(key, item, length);
	key[length] = '\0';
	return key;
}

/* A repeated or missing key requires an ordered array of the original strings.
 * A domain-name collision still allows an object, but only under its own name. */
static bool
metadata_is_object(char **items, CPLHashSet *root_keys, bool *flatten)
{
	CPLHashSet *keys;
	bool unique = true;

	if (!items || !*items)
		return false;
	keys = CPLHashSetNew(CPLHashSetHashStr, CPLHashSetEqualStr, CPLFree);
	for (char **item = items; unique && *item; item++)
	{
		const char *equals = strchr(*item, '=');
		char *key;

		if (!equals || equals == *item)
		{
			unique = false;
			break;
		}
		key = metadata_key(*item, equals);
		if (root_keys && CPLHashSetLookup(root_keys, key))
			*flatten = false;
		unique = CPLHashSetInsert(keys, key);
	}
	CPLHashSetDestroy(keys);
	return unique;
}

static void
append_metadata(stringbuffer_t *json, const char *domain, char **items, bool object, CPLHashSet *flat_keys)
{
	bool document = STARTS_WITH_CI(domain, "json:");
	bool raw = document || STARTS_WITH_CI(domain, "xml:");
	bool array = !object && (!raw || items[1]);
	bool comma = flat_keys && stringbuffer_getlength(json) > 1;

	if (!flat_keys)
	{
		if (stringbuffer_getlength(json) > 1)
			stringbuffer_append_char(json, ',');
		rtloader_json_escape(json, domain, strlen(domain));
		stringbuffer_append_char(json, ':');
		if (object || array)
			stringbuffer_append_char(json, object ? '{' : '[');
	}

	for (char **item = items; *item; item++)
	{
		const char *value = *item;
		const char *equals = object ? strchr(value, '=') : NULL;

		if (flat_keys && !CPLHashSetInsert(flat_keys, metadata_key(value, equals)))
			continue;
		if (comma)
			stringbuffer_append_char(json, ',');
		comma = true;
		if (object)
		{
			rtloader_json_escape(json, value, equals - value);
			stringbuffer_append_char(json, ':');
			value = equals + 1;
		}
		if (document)
			rtloader_json_document(json, value);
		else
			rtloader_json_escape(json, value, strlen(value));
	}
	if (!flat_keys && (object || array))
		stringbuffer_append_char(json, object ? '}' : ']');
}

/** Append a nonempty named domain, preserving XML and JSON documents intact. */
void
rtloader_json_domain(stringbuffer_t *json, const char *domain, char **items)
{
	bool raw = STARTS_WITH_CI(domain, "json:") || STARTS_WITH_CI(domain, "xml:");
	bool object = !raw && metadata_is_object(items, NULL, NULL);
	append_metadata(json, domain, items, object, NULL);
}

/** Append the default and EXIF tags after all other nonempty domains. */
void
rtloader_json_tags(stringbuffer_t *json, CPLHashSet *root_keys, char **defaults, char **exif)
{
	bool flat_exif = true;
	bool flat_default = true;
	bool exif_object = metadata_is_object(exif, root_keys, &flat_exif);

	/* A nested EXIF domain reserves "EXIF" before testing the default
	 * tags. The reverse cannot happen: an empty key already forces an array. */
	if (exif && *exif && (!exif_object || !flat_exif))
	{
		CPLHashSetInsert(root_keys, CPLStrdup("EXIF"));
		append_metadata(json, "EXIF", exif, exif_object, NULL);
	}
	if (defaults && *defaults)
	{
		bool object = metadata_is_object(defaults, root_keys, &flat_default);
		append_metadata(json, "", defaults, object, object && flat_default ? root_keys : NULL);
	}
	/* Emit flat defaults first so an overlapping EXIF tag is skipped. */
	if (exif_object && flat_exif)
		append_metadata(json, "EXIF", exif, true, root_keys);
}
