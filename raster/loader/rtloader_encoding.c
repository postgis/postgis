/**********************************************************************
 *
 * PostGIS Raster loader
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "raster2pgsql.h"
#include "lwascii.h"
#include "cpl_conv.h"
#include "cpl_error.h"
#include "cpl_string.h"
#include <string.h>
#ifdef POSTGIS_PGSQL_VERSION
#include <libpq-fe.h>
#endif

/* On Unix a backslash is part of the filename. Windows accepts either
 * separator, including paths with a mixture of both. */
const char *
rtloader_basename(const char *path)
{
	const char *slash = strrchr(path, '/');
	const char *name = slash ? slash + 1 : path;
#ifdef _WIN32
	slash = strrchr(name, '\\');
	if (slash)
		name = slash + 1;
#endif
	return name;
}

/* SQL uses the client's encoding for filenames and identifiers. A trail
 * byte can look like a backslash without being a separate character. */
int
rtloader_client_encoding(void)
{
#ifdef POSTGIS_PGSQL_VERSION
	return PQenv2encoding();
#else
	return 0;
#endif
}

size_t
rtloader_client_char_width(const char *str, int encoding)
{
#ifdef POSTGIS_PGSQL_VERSION
	if ((unsigned char)*str >= 0x80)
	{
		int width = PQmblenBounded(str, encoding);
		return width > 1 ? rt_util_size_from_signed(width) : 1;
	}
#else
	(void)str;
	(void)encoding;
#endif
	return 1;
}

static size_t
rtloader_client_char_utf8_max_bytes(const char *str, int encoding)
{
	if ((unsigned char)*str < 0x80)
		return 1;

#ifdef POSTGIS_PGSQL_VERSION
	{
		const char *name = pg_encoding_to_char(encoding);

		if (name && strcmp(name, "LATIN1") == 0)
			return 2;
		/* A JIS X 0213 character may map to two Unicode code points. */
		if (name && (strcmp(name, "SHIFT_JIS_2004") == 0 || strcmp(name, "EUC_JIS_2004") == 0))
			return 6;
		if (name && (strcmp(name, "GB18030") == 0 || strcmp(name, "EUC_TW") == 0))
			return 4;
		return 3;
	}
#else
	(void)encoding;
	return 3;
#endif
}

/* Use a conservative bound when GDAL cannot recode the client encoding. */
static size_t
identifier_prefix(const char *name, int encoding, bool bound_utf8)
{
	size_t len = 0;
	size_t bytes = 0;
	while (name[len])
	{
		size_t width = rtloader_client_char_width(name + len, encoding);
		size_t add = bound_utf8 ? rtloader_client_char_utf8_max_bytes(name + len, encoding) : width;
		if (add > MAXNAMELEN - bytes)
			break;
		bytes += add;
		len += width;
	}
	return len;
}

static bool
same_prefix(const char *a, const char *b, int encoding, bool bound_utf8)
{
	size_t a_len = identifier_prefix(a, encoding, bound_utf8);
	size_t b_len = identifier_prefix(b, encoding, bound_utf8);
	return a_len == b_len && !memcmp(a, b, a_len);
}

#ifdef POSTGIS_PGSQL_VERSION
static const char *
pg_encoding_to_recode_name(const char *name)
{
	static const struct {
		const char *pg;
		const char *iconv;
	} encodings[] = {
	    {"UTF8", CPL_ENC_UTF8},
	    {"LATIN1", "ISO-8859-1"},
	    {"LATIN2", "ISO-8859-2"},
	    {"LATIN3", "ISO-8859-3"},
	    {"LATIN4", "ISO-8859-4"},
	    {"ISO_8859_5", "ISO-8859-5"},
	    {"ISO_8859_6", "ISO-8859-6"},
	    {"ISO_8859_7", "ISO-8859-7"},
	    {"ISO_8859_8", "ISO-8859-8"},
	    {"LATIN5", "ISO-8859-9"},
	    {"LATIN6", "ISO-8859-10"},
	    {"LATIN7", "ISO-8859-13"},
	    {"LATIN8", "ISO-8859-14"},
	    {"LATIN9", "ISO-8859-15"},
	    {"LATIN10", "ISO-8859-16"},
	    {"WIN866", "CP866"},
	    {"WIN874", "CP874"},
	    {"WIN1250", "CP1250"},
	    {"WIN1251", "CP1251"},
	    {"WIN1252", "CP1252"},
	    {"WIN1253", "CP1253"},
	    {"WIN1254", "CP1254"},
	    {"WIN1255", "CP1255"},
	    {"WIN1256", "CP1256"},
	    {"WIN1257", "CP1257"},
	    {"WIN1258", "CP1258"},
	    {"KOI8R", "KOI8-R"},
	    {"KOI8U", "KOI8-U"},
	    {"EUC_JP", "EUC-JP"},
	    {"EUC_CN", "EUC-CN"},
	    {"EUC_KR", "EUC-KR"},
	    {"EUC_TW", "EUC-TW"},
	    {"SJIS", "CP932"},
	    {"SHIFT_JIS_2004", "SHIFT_JISX0213"},
	    {"EUC_JIS_2004", "EUC-JISX0213"},
	    {"BIG5", "BIG5"},
	    {"GBK", "GBK"},
	    {"GB18030", "GB18030"},
	    {"UHC", "CP949"},
	    {"JOHAB", "JOHAB"},
	};
	if (!name)
		return NULL;
	for (size_t i = 0; i < sizeof(encodings) / sizeof(encodings[0]); i++)
	{
		if (strcmp(name, encodings[i].pg) == 0)
			return encodings[i].iconv;
	}
	return NULL;
}

/* Check the forward conversion only. A reverse conversion can select
 * another spelling of the same character, e.g. SJIS 8754 and FA4A.
 * CPLRecode may return a copy of the input on an unsupported conversion. */
static char *
identifier_to_utf8(const char *src, const char *encoding)
{
	char *converted;
	bool valid;

	CPLPushErrorHandler(CPLQuietErrorHandler);
	CPLErrorReset();
	converted = CPLRecode(src, encoding, CPL_ENC_UTF8);
	valid = converted && CPLGetLastErrorType() < CE_Warning && CPLIsUTF8(converted, -1);
	CPLPopErrorHandler();
	if (!valid)
	{
		CPLFree(converted);
		return NULL;
	}
	return converted;
}
#endif

/* Offline, check both client and UTF-8 truncation before a nontransactional
 * DROP. An unset PGCLIENTENCODING is reported as SQL_ASCII by libpq. */
bool
rtloader_identifiers_equal(const char *a, const char *b, int encoding)
{
#ifdef POSTGIS_PGSQL_VERSION
	int utf8;
	const char *recode_name;
#endif
	if (same_prefix(a, b, encoding, false))
		return true;
#ifdef POSTGIS_PGSQL_VERSION
	utf8 = pg_char_to_encoding("UTF8");
	if (encoding == utf8)
		return false;
	if (encoding == pg_char_to_encoding("SQL_ASCII"))
		return same_prefix(a, b, utf8, false);
	/* Even short names can become equal under many-to-one conversion. */
	recode_name = pg_encoding_to_recode_name(pg_encoding_to_char(encoding));
	if (recode_name)
	{
		char *a_utf8 = identifier_to_utf8(a, recode_name);
		char *b_utf8 = identifier_to_utf8(b, recode_name);
		bool converted = a_utf8 && b_utf8;
		bool equal = converted && same_prefix(a_utf8, b_utf8, utf8, false);
		CPLFree(a_utf8);
		CPLFree(b_utf8);
		if (converted)
			return equal;
	}
#endif
	return same_prefix(a, b, encoding, true);
}

#ifdef POSTGIS_PGSQL_VERSION
void
rtloader_ascii_strtolower_encoding(char *str, int encoding)
{
	while (*str)
	{
		int width = PQmblenBounded(str, encoding);
		if (width == 1)
			*str = lw_ascii_tolower(*str);
		str += width;
	}
}
#endif

void
rtloader_ascii_strtolower(char *str)
{
#ifdef POSTGIS_PGSQL_VERSION
	rtloader_ascii_strtolower_encoding(str, rtloader_client_encoding());
#else
	/* Without PostgreSQL support, preserve non-ASCII bytes unchanged. */
	while (*str)
	{
		if ((unsigned char)*str < 0x80)
			*str = lw_ascii_tolower(*str);
		str++;
	}
#endif
}
