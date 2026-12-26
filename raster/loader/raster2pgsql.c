/*
 *
 * PostGIS raster loader
 *
 * Copyright 2001-2003 Refractions Research Inc.
 * Copyright 2009 Paul Ramsey <pramsey@cleverelephant.ca>
 * Copyright 2009 Mark Cave-Ayland <mark.cave-ayland@siriusit.co.uk>
 * Copyright (C) 2011 Regents of the University of California
 *   <bkpark@ucdavis.edu>
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 *
 */

#include "raster2pgsql.h"
#include "lwascii.h"
#include "rtloader_encoding.h"
#include "rtloader_json.h"
#include "rtloader_video.h"
#include "rtloader_jpeg_pocs.h"
#include "stringbuffer.h"
#include "raster2pgsql_cache.h"
#include "cpl_hash_set.h"
#include "cpl_string.h"
#include "cpl_vsi.h"
#include "gdal_vrt.h"
#include "gdal_utils.h"
#include "ogr_srs_api.h"
#include <assert.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdarg.h>

#define xstr(s) str(s)
#define str(s) #s

static void loader_rt_error_handler(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));

static void
loader_rt_error_handler(const char *fmt, va_list ap)
{
	static const char *label = "ERROR: ";
	char newfmt[1024] = {0};
	snprintf(newfmt, 1024, "%s%s\n", label, fmt);
	newfmt[1023] = '\0';
	vfprintf(stderr, newfmt, ap);
}

static void loader_rt_warning_handler(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));

static bool rastinfo_same_alignment(RASTERINFO *x, RASTERINFO *ref, bool *aligned);
static GDALRasterBandH get_matching_overview_band(GDALRasterBandH hbandSrc, const int dimOv[2]);

static void
loader_rt_warning_handler(const char *fmt, va_list ap)
{
	static const char *label = "WARNING: ";
	char newfmt[1024] = {0};
	snprintf(newfmt, 1024, "%s%s\n", label, fmt);
	newfmt[1023] = '\0';
	vfprintf(stderr, newfmt, ap);
}

static void loader_rt_info_handler(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));

static void
loader_rt_info_handler(const char *fmt, va_list ap)
{
	static const char *label = "INFO: ";
	char newfmt[1024] = {0};
	snprintf(newfmt, 1024, "%s%s\n", label, fmt);
	newfmt[1023] = '\0';
	vfprintf(stderr, newfmt, ap);
}

static void
rt_init_allocators(void)
{
	rt_set_handlers(default_rt_allocator,
			default_rt_reallocator,
			default_rt_deallocator,
			loader_rt_error_handler,
			loader_rt_info_handler,
			loader_rt_warning_handler);
}

static char *rtloader_alloc_sprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static char *
rtloader_alloc_sprintf(const char *fmt, ...)
{
	int len;
	char *result;
	size_t result_size = 1; /* trailing NUL */
	va_list ap;
	va_list ap2;

	va_start(ap, fmt);
	va_copy(ap2, ap);
	len = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	if (len < 0 || !rt_util_size_add(&result_size, rt_util_size_from_signed(len), SIZE_MAX))
	{
		va_end(ap2);
		return NULL;
	}

	result = rtalloc(result_size);
	if (!result)
	{
		va_end(ap2);
		return NULL;
	}

	vsnprintf(result, result_size, fmt, ap2);
	va_end(ap2);
	return result;
}

static void
raster_destroy(rt_raster raster)
{
	uint16_t i;
	uint16_t nbands = rt_raster_get_num_bands(raster);
	for (i = 0; i < nbands; i++)
	{
		rt_band band = rt_raster_get_band(raster, i);
		if (band == NULL)
			continue;

		if (!rt_band_is_offline(band) && !rt_band_get_ownsdata_flag(band))
		{
			void *mem = rt_band_get_data(band);
			if (mem)
				rtdealloc(mem);
		}
		rt_band_destroy(band);
	}
	rt_raster_destroy(raster);
}

/* Match -N against the precision of Float16/Float32 source samples when finite
 * and in range; out-of-range finite -N values cannot match any source pixel. */
static bool
normalize_source_nodata(rt_pixtype pixtype, double *nodata)
{
	const double value = *nodata;
	if (!isfinite(value))
		return true;

	if (pixtype == PT_16BF)
	{
		if (fabs(value) >= POSTGIS_RT_16F_MAX + 16.0)
			return false;
		*nodata = rt_util_float16_to_float(rt_util_float_to_float16((float)value));
	}
	else if (pixtype == PT_32BF)
	{
		const double overflow = (double)FLT_MAX + ldexp(0.5, FLT_MAX_EXP - FLT_MANT_DIG);
		if (fabs(value) >= overflow)
			return false;
		*nodata = (float)fmin(fmax(value, -FLT_MAX), FLT_MAX);
	}
	return true;
}

/* Shift a valid sample by one representable step if clamping to the output
 * type would make it collide with the output band's NoData sentinel. */
static double
avoid_nodata_collision(rt_pixtype type, double value, double nodata)
{
	double minimum, dir, next;
	bool up;

	if (type == PT_16BF)
		value = rt_util_float16_to_float(rt_util_float_to_float16(rt_util_clamp_to_16F(value)));
	if (!rt_pixtype_compare_clamped_values(type, value, nodata))
		return value;
	if (isnan(nodata))
		return 0.0;

	minimum = rt_pixtype_get_min_value(type);
	if (type != PT_16BF && type != PT_32BF && type != PT_64BF)
		return nodata == minimum ? minimum + 1 : nodata - 1;

	if (type == PT_32BF)
		value = rt_util_clamp_to_32F(value);
	up = value > nodata || (value == nodata && nodata <= minimum);
	if (type == PT_16BF)
	{
		uint16_t bits = rt_util_float_to_float16((float)value);
		do
		{
			if (!(bits & 0x7fff))
				bits = up ? 1 : 0x8001;
			else
				bits += (bits & 0x8000) ? (up ? -1 : 1) : (up ? 1 : -1);
			value = rt_util_float16_to_float(bits);
		} while (FLT_EQ(value, nodata));
		return value;
	}

	dir = up ? INFINITY : -INFINITY;
	next = type == PT_32BF ? nextafterf((float)value, (float)dir) : nextafter(value, dir);
	if (rt_pixtype_compare_clamped_values(type, next, nodata))
	{
		next = nodata + copysign(2 * FLT_EPSILON, dir);
		if (rt_pixtype_compare_clamped_values(type, next, nodata))
			next = type == PT_32BF ? nextafterf((float)next, (float)dir) : nextafter(next, dir);
	}
	return next;
}

static int
array_range(int min, int max, int step, int **range, uint32_t *len)
{
	int i = 0;
	int j = 0;

	step = abs(step);
	*len = (uint32_t)((abs(max - min) + 1 + (step / 2)) / step);
	*range = rtalloc(sizeof(int) * *len);

	if (!*range)
	{
		*len = 0;
		return 0;
	}

	if (min < max)
	{
		for (i = min, j = 0; i <= max; i += step, j++)
			(*range)[j] = i;
	}
	else if (max < min)
	{
		if (step > 0)
			step *= -1;
		for (i = min, j = 0; i >= max; i += step, j++)
			(*range)[j] = i;
	}
	else if (min == max)
	{
		(*range)[0] = min;
	}
	else
	{
		*len = 0;
		rtdealloc(*range);
		*range = NULL;
		return 0;
	}

	return 1;
}

static size_t
escape_char_len(unsigned char ch, size_t width, bool copy)
{
	if (copy)
		return (ch == '\\' || ch == '\t' || ch == '\n' || ch == '\r') ? 2 : width;
	return (ch == '\\' || ch == '\'') ? 2 : width;
}

/* Escape a value for COPY text format (copy=true) or E'...' SQL literals
 * (copy=false), preserving multibyte characters in the client encoding. */
static char *
escape_loader_text(const char *str, bool copy)
{
	int encoding;
	size_t len = 1;
	char *result, *ptr;

	if (!str)
		return NULL;

	encoding = rtloader_client_encoding();
	for (const char *src = str; *src;)
	{
		size_t width = rtloader_client_char_width(src, encoding);
		size_t add = escape_char_len((unsigned char)*src, width, copy);
		src += width;
		if (!rt_util_size_add(&len, add, SIZE_MAX))
		{
			rterror(_("Escaped field exceeds maximum size"));
			return NULL;
		}
	}

	result = rtalloc(len);
	if (!result)
	{
		rterror(_("Could not allocate escaped field"));
		return NULL;
	}

	ptr = result;
	for (const char *src = str; *src;)
	{
		size_t width = rtloader_client_char_width(src, encoding);
		unsigned char ch = (unsigned char)*src;
		if (copy && (ch == '\\' || ch == '\t' || ch == '\n' || ch == '\r'))
		{
			*ptr++ = '\\';
			*ptr++ = (ch == '\t') ? 't' : (ch == '\n') ? 'n' : (ch == '\r') ? 'r' : '\\';
		}
		else
		{
			if (!copy && (ch == '\\' || ch == '\''))
				*ptr++ = (char)ch;
			memcpy(ptr, src, width);
			ptr += width;
		}
		src += width;
	}
	*ptr = '\0';

	return result;
}

static char *
escape_sql_literal(const char *str)
{ return escape_loader_text(str, false); }

static char *
quote_pg_identifier(const char *identifier, const char *suffix)
{
	size_t suffix_len = (suffix ? strlen(suffix) : 0);
	size_t len = 3;
	const char *src;
	char *quoted = NULL;
	char *ptr = NULL;

	if (!rt_util_size_add(&len, suffix_len, SIZE_MAX))
		return NULL;
	for (src = identifier; *src; src++)
	{
		size_t add = (*src == '"') ? 2 : 1;
		if (!rt_util_size_add(&len, add, SIZE_MAX))
			return NULL;
	}

	quoted = rtalloc(len);
	if (!quoted)
		return NULL;

	ptr = quoted;
	*ptr++ = '"';
	for (src = identifier; *src; src++)
	{
		if (*src == '"')
			*ptr++ = '"';
		*ptr++ = *src;
	}
	*ptr++ = '"';
	if (suffix)
	{
		memcpy(ptr, suffix, suffix_len);
		ptr += suffix_len;
	}
	*ptr = '\0';

	return quoted;
}

static bool
quote_pg_identifier_inplace(char **identifier, const char *suffix, const char *errmsg)
{
	char *quoted = NULL;

	if (!*identifier)
		return true;

	quoted = quote_pg_identifier(*identifier, suffix);
	if (!quoted)
	{
		rterror("%s", errmsg);
		return false;
	}

	rtdealloc(*identifier);
	*identifier = quoted;
	return true;
}

/*
 * Undo quote_pg_identifier() for an index name or a constraint argument.
 * Strip only the outer pair: a doubled quote at either end belongs to the
 * name. In E'...' literals, escape backslashes only at character boundaries.
 */
static char *
identifier_value(const char *name, const char *end, bool literal)
{
	char *out, *dst;
	size_t length;
	size_t size = 1;
	int encoding = rtloader_client_encoding();

	if (end - name >= 2 && *name == '"' && end[-1] == '"')
	{
		name++;
		end--;
	}

	/* At most one extra byte per input byte for a quote or backslash. */
	length = rt_util_size_from_signed(end - name);
	if (!rt_util_size_add(&size, length, SIZE_MAX) || (literal && !rt_util_size_add(&size, length, SIZE_MAX)))
	{
		rterror(_("Identifier exceeds maximum size"));
		return NULL;
	}
	out = rtalloc(size);
	if (!out)
	{
		rterror(_("Not enough memory"));
		return NULL;
	}

	dst = out;
	while (name < end)
	{
		size_t width = rtloader_client_char_width(name, encoding);
		if (width > rt_util_size_from_signed(end - name))
			width = 1;
		if (*name == '"' && name + 1 < end && name[1] == '"')
			name++;
		else if (literal && (*name == '\'' || *name == '\\'))
			*dst++ = *name;
		memcpy(dst, name, width);
		dst += width;
		name += width;
	}
	*dst = '\0';
	return out;
}

static char *
unquote_pg_identifier(const char *name)
{ return identifier_value(name, name + strlen(name), false); }

/* Check the same folded and clipped names that CREATE TABLE will use,
 * before -d -e can emit a nontransactional DROP. */
static bool
valid_column_names(const RTLOADERCFG *config)
{
	static const char *const system_columns[] = {"tableoid", "cmax", "xmax", "cmin", "xmin", "ctid"};
	const struct {
		const char *option;
		const char *name;
	} columns[] = {
	    {"-f/--raster-column", config->raster_column},
	    {"-n/--filename-column", config->file_column ? config->file_column_name : NULL},
	    {"-m/--metadata-column", config->metadata_column_name},
	    {"--file-id", config->file_id_enabled ? "file_id" : NULL},
	};
	int encoding = rtloader_client_encoding();

	for (size_t i = 0; i < sizeof(columns) / sizeof(columns[0]); i++)
	{
		const char *name = columns[i].name;
		bool conflict;
		if (!name)
			continue;
		if (!*name)
		{
			rterror(_("%s requires a non-empty column name"), columns[i].option);
			return false;
		}
		for (size_t j = 0; j < sizeof(system_columns) / sizeof(system_columns[0]); j++)
		{
			if (!strcmp(name, system_columns[j]))
			{
				rterror(
				    _("%s conflicts with PostgreSQL system column named %s"), columns[i].option, name);
				return false;
			}
		}
		/* An append to a custom table need not have a serial key. */
		conflict = (config->plan.create_table != LOADER_CREATE_NONE || name == config->metadata_column_name) &&
			   !strcmp(name, "rid");
		for (size_t j = 0; j < i && !conflict; j++)
			conflict = columns[j].name && rtloader_identifiers_equal(name, columns[j].name, encoding);
		if (conflict)
		{
			rterror(_("%s conflicts with another column named %s"), columns[i].option, name);
			return false;
		}
		if (strlen(name) > MAXNAMELEN)
			rtwarn(
			    _("The column name \"%s\" may exceed the maximum string length permitted for PostgreSQL identifiers (%d)"),
			    name,
			    MAXNAMELEN);
	}
	return true;
}

static bool
read_metadata_domain(GDALDatasetH dataset, const char *domain, char ***items)
{
	CPLErrorReset();
	*items = GDALGetMetadata(dataset, domain);
	if (CPLGetLastErrorType() >= CE_Failure)
	{
		rterror(_("Could not read GDAL metadata domain \"%s\": %s"), domain, CPLGetLastErrorMsg());
		return false;
	}
	return true;
}

/* Serialize the source once, before warping, for all its tiles and overviews.
 * Some drivers omit the default domain from their domain list. */
static char *
gdal_metadata_field(GDALDatasetH dataset, bool copy)
{
	stringbuffer_t json;
	CPLHashSet *root_keys;
	char **items, **domains, **defaults;
	char **exif = NULL;
	char *field = NULL;
	bool has_exif = false;
	bool ok = true;

	if (!read_metadata_domain(dataset, "", &items))
		return NULL;
	/* GDAL owns the returned list and further reads may invalidate it. */
	defaults = CSLDuplicate(items);
	CPLErrorReset();
	domains = GDALGetMetadataDomainList(dataset);
	if (CPLGetLastErrorType() >= CE_Failure)
	{
		rterror(_("Could not list GDAL metadata domains: %s"), CPLGetLastErrorMsg());
		ok = false;
	}

	stringbuffer_init(&json);
	stringbuffer_append_char(&json, '{');
	root_keys = CPLHashSetNew(CPLHashSetHashStr, CPLHashSetEqualStr, CPLFree);
	/* Only names actually written at the root can prevent flattening. */
	for (char **domain = domains; ok && domain && *domain; domain++)
	{
		/* Both subdataset listings synthesize host or VSI paths. */
		if (!**domain || EQUAL(*domain, "DERIVED_SUBDATASETS") || EQUAL(*domain, "SUBDATASETS"))
			continue;
		if (!strcmp(*domain, "EXIF"))
		{
			has_exif = true;
			continue;
		}
		ok = read_metadata_domain(dataset, *domain, &items);
		if (ok && items && *items && CPLHashSetInsert(root_keys, CPLStrdup(*domain)))
			rtloader_json_domain(&json, *domain, items);
	}
	if (ok && has_exif)
		ok = read_metadata_domain(dataset, "EXIF", &exif);
	if (ok)
		rtloader_json_tags(&json, root_keys, defaults, exif);
	CPLHashSetDestroy(root_keys);
	CSLDestroy(domains);
	CSLDestroy(defaults);

	stringbuffer_append(&json, "}");
	if (ok && json.success)
		field = escape_loader_text(stringbuffer_getstring(&json), copy);
	stringbuffer_release(&json);
	if (!field)
		rterror(_("Could not serialize GDAL dataset metadata"));
	return field;
}

/* split a string based on a delimiter */
static char **
strsplit(const char *str, const char *delimiter, uint32_t *n)
{
	char *tmp = NULL;
	char **rtn = NULL;
	char *token = NULL;

	*n = 0;
	if (!str)
		return NULL;

	/* copy str to tmp as strtok will mangle the string */
	tmp = rtalloc(sizeof(char) * (strlen(str) + 1));
	if (NULL == tmp)
	{
		rterror(_("Not enough memory"));
		return NULL;
	}
	strcpy(tmp, str);

	if (!strlen(tmp) || !delimiter || !strlen(delimiter))
	{
		*n = 1;
		rtn = (char **)rtalloc(*n * sizeof(char *));
		if (NULL == rtn)
		{
			rterror(_("Not enough memory"));
			return NULL;
		}
		rtn[0] = (char *)rtalloc(sizeof(char) * (strlen(tmp) + 1));
		if (NULL == rtn[0])
		{
			rterror(_("Not enough memory"));
			return NULL;
		}
		strcpy(rtn[0], tmp);
		rtdealloc(tmp);
		return rtn;
	}

	token = strtok(tmp, delimiter);
	while (token != NULL)
	{
		if (*n < 1)
		{
			rtn = (char **)rtalloc(sizeof(char *));
		}
		else
		{
			rtn = (char **)rtrealloc(rtn, (*n + 1) * sizeof(char *));
		}
		if (NULL == rtn)
		{
			rterror(_("Not enough memory"));
			return NULL;
		}

		rtn[*n] = NULL;
		rtn[*n] = (char *)rtalloc(sizeof(char) * (strlen(token) + 1));
		if (NULL == rtn[*n])
		{
			rterror(_("Not enough memory"));
			return NULL;
		}

		strcpy(rtn[*n], token);
		*n = *n + 1;

		token = strtok(NULL, delimiter);
	}

	rtdealloc(tmp);
	return rtn;
}

static char *
trim(const char *input)
{
	char *rtn;
	const char *end;
	size_t len = 0;

	if (!input)
		return NULL;
	else if (!*input)
		return (char *)input;

	/* trim left */
	while (lw_ascii_isspace(*input))
		input++;

	/* trim right */
	end = input + strlen(input);
	while (end > input && lw_ascii_isspace(end[-1]))
		end--;

	len = end - input;
	rtn = rtalloc(sizeof(char) * (len + 1));
	if (NULL == rtn)
	{
		rterror(_("Not enough memory"));
		return NULL;
	}
	memcpy(rtn, input, len);
	rtn[len] = '\0';

	return rtn;
}

static int
option_matches(const char *arg, const char *shortopt, const char *longopt)
{
	size_t longopt_len;

	if (!arg || !longopt)
		return 0;

	if ((shortopt && CSEQUAL(arg, shortopt)) || CSEQUAL(arg, longopt))
		return 1;

	longopt_len = strlen(longopt);
	return strncmp(arg, longopt, longopt_len) == 0 && arg[longopt_len] == '=';
}

static char *
option_value(int argc, char **argv, int *argit, const char *longopt)
{
	const size_t longopt_len = strlen(longopt);
	char *arg = argv[*argit];

	if (strncmp(arg, longopt, longopt_len) == 0 && arg[longopt_len] == '=')
		return arg + longopt_len + 1;

	if (*argit < argc - 1)
		return argv[++(*argit)];

	return NULL;
}

static void
usage()
{
	printf(
	    _("RELEASE: %s GDAL_VERSION=%d (%s)\n"), POSTGIS_LIB_VERSION, POSTGIS_GDAL_VERSION, xstr(POSTGIS_REVISION));
	printf(
	    _("USAGE: raster2pgsql [<options>] <raster>[ <raster>[ ...]] [[<schema>.]<table>]\n"
	      "  Multiple rasters can also be specified using wildcards (*,?).\n"
	      "\n"
	      "OPTIONS:\n"
	      "  Long options with values also accept --option=value.\n"));
	printf(
	    _("  -s, --srid [<from>:]<srid> Assign an SRID. Omit it or use 0 to read metadata.\n"
	      "     FROM:TO reprojects each tile in PostGIS. Use --warp for GDAL instead.\n"));
	printf(
	    _("  --warp Reproject with GDAL before tiling. Requires -s FROM:TO (EPSG).\n"
	      "     FROM=0 reads the embedded CRS. Supports COPY and --append-band.\n"
	      "     Requires in-db storage and one pixel type per input.\n"));
	printf(
	    _("  --resolution <xres>,<yres> Set pixel size in target CRS units.\n"
	      "     Requires --warp and two positive values.\n"
	      "  --target-aligned-pixels Align pixel edges to multiples of --resolution.\n"));
	printf(
	    _("  -b, --band <band> Index (1-based) of band to extract from raster. For more\n"
	      "      than one band index, separate with comma (,). Ranges can be\n"
	      "      defined by separating with dash (-). If unspecified, all bands\n"
	      "      of raster will be extracted.\n"));
	printf(
	    _("  -B, --pixel-type <pixeltype> Pixel type to use for all output bands. If unspecified,\n"
	      "      raster2pgsql uses each source band's pixel type. One of: 1BB, 2BUI,\n"
	      "      4BUI, 8BSI, 8BUI, 16BSI, 16BUI, 16BF, 32BSI, 32BUI, 32BF, 64BF.\n"
	      "      Cannot be used with -R.\n"));
	printf(
	    _("  --hdr[=32BF|16BUI] Decode Ultra HDR, ISO 21496-1, Apple HDRGainMap JPEG,\n"
	      "      and (when built with libheif) iPhone HEIC HDR gain maps.\n"
	      "      Enabled automatically (32BF) for in-db imports when -B/-R/--no-hdr/--fast\n"
	      "      are not given; non-HDR files stay in native pixel type unless mixed with\n"
	      "      an HDR file. 16BUI outputs headroom-normalized 16-bit sRGB [0..65535].\n"
	      "      For HDR JPEGs built with libjpeg, decodes the base image with JPEG\n"
	      "      DCT-POCS (unless --no-jpeg-pocs or --hdr-raw is set) before\n"
	      "      linearization and gain-map reconstruction; falls back to GDAL +\n"
	      "      ST_Dequantize otherwise and for HEIC. Applies Display P3 to linear\n"
	      "      sRGB conversion by default. Explicit --hdr cannot be used with -R or -B.\n"));
	printf(
	    _("  --hdr-raw Disable ST_Dequantize and Display P3 conversion for --hdr (implies\n"
	      "      --hdr=32BF if --hdr was not given). Preserves bit-exact spec\n"
	      "      reconstruction from raw 8-bit values.\n"));
	printf(
	    _("  --no-hdr Disable automatic HDR gain-map detection and decoding.\n"));
	printf(
	    _("  -t, --tile-size <tile size> Cut raster into tiles to be inserted one per\n"
	      "      table row. <tile size> is expressed as WIDTHxHEIGHT.\n"
	      "      <tile size> can also be \"auto\" to allow the loader to compute\n"
	      "      an appropriate tile size using the first raster and applied to\n"
	      "      all rasters.\n"));
	printf(
	    _("  -P, --pad Pad right-most and bottom-most tiles to guarantee that all tiles\n"
	      "     have the same width and height.\n"));
	printf(
	    _("  -A, --tile-origin <x>x<y> Align the -t tile grid to the given map\n"
	      "      coordinate. The coordinate must fall on the raster pixel grid.\n"
	      "      Requires -t and is unavailable with -R. Use -N if padding is\n"
	      "      needed and any selected band has no NODATA value.\n"));
	printf(
	    _("  -R, --register Register the raster as an out-of-db (filesystem) raster. Provided\n"
	      "      raster should have absolute path to the file\n"));
	printf(
	    _(" (-d|a|c|p) These are mutually exclusive options:\n"
	      "     -d  Drops the table, then recreates it and populates\n"
	      "         it with current raster data.\n"
	      "     -a  Appends raster into current table, must be\n"
	      "         exactly the same table schema.\n"
	      "     -c  Creates a new table and populates it, this is the\n"
	      "         default if you do not specify any options.\n"
	      "     -p  Prepare mode, only creates the table.\n"));
	printf(
	    _("  --append-band Append input bands to exactly matching tiles in an existing table.\n"
	      "      Requires an explicit table name, matching tiling, and a transaction.\n"));
	printf(
	    _("  --if-not-exists  Use IF NOT EXISTS for table creation in -c and -p\n"
	      "     modes. With -I/--create-index, also use IF NOT EXISTS for index\n"
	      "     creation.\n"
	      "     Append mode requires an explicit creation action.\n"));
	printf(
	    _("  --drop-table  Drop the target table before other actions.\n"
	      "      With no mode specified, the default create/load actions still apply.\n"
	      "  --create-table  Create the target table.\n"
	      "  --load-data  Load raster data into the target table.\n"
	      "  --create-index  Create a GIST spatial index on the raster column\n"
	      "      at the end of this raster2pgsql run. With repeated -a append\n"
	      "      runs, create the index on the final run or after loading; add\n"
	      "      --if-not-exists to make reruns tolerate an existing index.\n"));
	printf(_("  -f, --raster-column <column> Specify the name of the raster column\n"));
	printf(_("  --file-id <integer> Add file_id, starting at this value for the first input.\n"));
	printf(_("  -F, --filename Add a column with the filename of the raster.\n"));
	printf(_("  -n, --filename-column <column> Specify the name of the filename column. Implies -F.\n"));
	printf(_("  -m, --metadata-column <column> Set the jsonb GDAL metadata column name\n"
		 "      (default: \"metadata\" when creating a table).\n"));
	printf(_("  --no-metadata Do not add the GDAL metadata jsonb column.\n"));
	printf(
	    _("  -l, --overview-factor <overview factor> Create overview of the raster. For more than\n"
	      "      one factor, separate with comma(,). Overview table name follows\n"
	      "      the pattern o_<overview factor>_<table>. Created overview is\n"
	      "      stored in the database and is not affected by -R.\n"));
	printf(
	    _("  --overview-resampling <algorithm> Resampling algorithm for\n"
	      "      overviews created with -l. Supported values: near (default),\n"
	      "      and (requiring GDAL >= 3.5.0) bilinear, cubic, cubicspline,\n"
	      "      lanczos, average, mode, min, max, med, q1, q3, sum, rms.\n"));
	printf(_("  -q, --quote Wrap PostgreSQL identifiers in quotes.\n"));
	printf(_("  -I  Alias for --create-index.\n"));
	printf(
	    _("  --add-constraints  Set the standard set of constraints on the\n"
	      "      raster column after the rasters are loaded. Some constraints may\n"
	      "      fail if one or more rasters violate the constraint.\n"
	      "  --vacuum  Run VACUUM on the table of the raster column.\n"
	      "  --analyze  Run ANALYZE on the table of the raster column.\n"
	      "  --no-transaction  Execute statements without a transaction.\n"));
	printf(
	    _("  -M  Run VACUUM ANALYZE on the table of the raster column. Most\n"
	      "      useful when appending raster to existing table with -a.\n"));
	printf(
	    _("  -C  Alias for --add-constraints.\n"
	      "  -x, --no-extent Disable setting the max extent constraint. Only applied if\n"
	      "      -C/--add-constraints is also used.\n"
	      "  -r, --regular-blocking Set the constraints (spatially unique and coverage tile) for\n"
	      "      regular blocking. Only applied if -C/--add-constraints is also used.\n"));
	printf(
	    _("  -T, --tablespace <tablespace> Specify the tablespace for the new table.\n"
	      "      Note that indices (including the primary key) will still use\n"
	      "      the default tablespace unless the -X flag is also used.\n"));
	printf(
	    _("  -X, --index-tablespace <tablespace> Specify the tablespace for the table's new index.\n"
	      "      This applies to the primary key and the spatial index if\n"
	      "      the -I flag is used.\n"));
	printf(_("  -N, --nodata <nodata> NODATA value to use on bands without a NODATA value.\n"));
	printf(
	    _("  -k, --skip-nodata-check Keep empty tiles by skipping NODATA value checks for each raster band. \n"));
	printf(
	    _("  -E, --endian <endian> Control endianness of generated binary output of\n"
	      "      raster. Use 0 for XDR and 1 for NDR (default). Only NDR\n"
	      "      is supported at this time.\n"));
	printf(
	    _("  -V, --wkb-version <version> Specify version of output WKB format. Default\n"
	      "      is 0. Only 0 is supported at this time.\n"));
	printf(_("  -e, --no-transaction Execute each statement individually, do not use a transaction.\n"));
	printf(
	    _("  -Y, --copy [<max_rows_per_copy>] Use COPY statements instead of INSERT statements. \n"
	      "    Optionally specify <max_rows_per_copy>; default 50 when not specified. \n"));

	printf(_("  -G, --gdal-formats Print the supported GDAL raster formats.\n"));
	printf(
	    _("  --motion-frames[=N] Extract embedded Motion Photo or sibling Live Photo video\n"
	      "      frames alongside the primary still. Optionally limit to N evenly-spaced\n"
	      "      frames (default: all frames). Requires in-db loading and FFmpeg.\n"));
	printf(
	    _("  --frames=N Sample up to N evenly-spaced frames from video or Motion Photo inputs.\n"
	      "      Cannot be combined with --fps.\n"));
	printf(
	    _("  --fps=<rate> Sample frames from video or Motion Photo inputs at the given rate\n"
	      "      in frames per second (positive number). Cannot be combined with --frames\n"
	      "      or --motion-frames=N.\n"));
	printf(
	    _("  --jpeg-pocs[=16BUI|32BF] Decode 8-bit YCbCr or grayscale JPEGs via exact\n"
	      "      DQT-constrained float DCT-POCS (default for in-db JPEGs when built\n"
	      "      with libjpeg: 16BUI). Explicit --jpeg-pocs promotes non-JPEG 8BUI\n"
	      "      inputs and cannot be used with -R or -B.\n"));
	printf(
	    _("  --no-jpeg-pocs Disable default DCT-POCS decoding for JPEG inputs and\n"
	      "      fall back to GDAL (8BUI, or ST_Dequantize for HDR JPEGs).\n"));
	printf(
	    _("  --fast Skip optional work and automatic enhancements for faster\n"
	      "      passthrough loading: disables automatic HDR gain-map detection,\n"
	      "      ST_Dequantize pre-pass, Display P3 to linear sRGB conversion,\n"
	      "      default JPEG DCT-POCS decoding, and the default metadata jsonb\n"
	      "      column (unless -m is given).\n"));
	printf(_("  -?, --help Display this help screen.\n"));
	printf(
	    _("\nFor in-db tiles that share wide source blocks, the loader may raise the GDAL\n"
	      "block cache. Set the GDAL_CACHEMAX environment variable to control it.\n"));
}

static void
calc_tile_size(uint32_t dimX, uint32_t dimY, int *tileX, int *tileY)
{
	uint32_t min_tile_size = 30;
	uint32_t max_tile_size = 300;

	for (uint8_t current_dimension = 0; current_dimension <= 1; current_dimension++)
	{
		uint32_t img_size = (current_dimension == 0) ? dimX : dimY;
		uint32_t best_gap = max_tile_size;
		uint32_t best_size = img_size;

		if (img_size > max_tile_size)
		{
			for (uint32_t tile_size = max_tile_size; tile_size >= min_tile_size; tile_size--)
			{
				uint32_t gap = img_size % tile_size;
				if (gap < best_gap)
				{
					best_gap = gap;
					best_size = tile_size;
				}
			}
		}

		if (current_dimension == 0)
			*tileX = best_size;
		else
			*tileY = best_size;
	}
}

static void
init_rastinfo(RASTERINFO *info)
{
	info->srid = SRID_UNKNOWN;
	info->srs = NULL;
	info->metadata = NULL;
	memset(info->dim, 0, sizeof(uint32_t) * 2);
	info->nband_count = 0;
	info->nband = NULL;
	info->gdalbandtype = NULL;
	info->bandtype = NULL;
	info->hasnodata = NULL;
	info->nodataval = NULL;
	memset(info->gt, 0, sizeof(double) * 6);
	memset(info->tile_size, 0, sizeof(int) * 2);
	memset(info->tile_origin_cell, 0, sizeof(info->tile_origin_cell));
}

static bool
rtloader_parse_coord(const char *s, double *out)
{
	const char *p = s;
	char *endptr = NULL;

	if (!s || *s == '\0' || lw_ascii_isspace(*s))
		return false;

	if (*p == '+' || *p == '-')
		p++;
	if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X'))
		return false;

	*out = strtod(s, &endptr);
	return endptr != s && *endptr == '\0' && isfinite(*out);
}

static bool
rtloader_parse_xy(const char *arg, const char *separators, double xy[2], const char *optname)
{
	const char *sep = strpbrk(arg, separators);
	char xbuf[128];
	size_t xlen = sep ? (size_t)(sep - arg) : 0;

	if (!sep || sep == arg || *(sep + 1) == '\0' || xlen >= sizeof(xbuf))
	{
		rterror(_("Could not process %s"), optname);
		return false;
	}

	/* Parse only the text before the separator, so "0x0" cannot be consumed as one hexadecimal number. */
	memcpy(xbuf, arg, xlen);
	xbuf[xlen] = '\0';
	if (!rtloader_parse_coord(xbuf, &xy[0]) || !rtloader_parse_coord(sep + 1, &xy[1]))
	{
		rterror(_("Could not process %s"), optname);
		return false;
	}

	return true;
}

static void
rtdealloc_rastinfo(RASTERINFO *info)
{
	if (info->srs != NULL)
		rtdealloc(info->srs);
	if (info->metadata)
		rtdealloc(info->metadata);
	if (info->nband_count > 0 && info->nband != NULL)
		rtdealloc(info->nband);
	if (info->gdalbandtype != NULL)
		rtdealloc(info->gdalbandtype);
	if (info->bandtype != NULL)
		rtdealloc(info->bandtype);
	if (info->hasnodata != NULL)
		rtdealloc(info->hasnodata);
	if (info->nodataval != NULL)
		rtdealloc(info->nodataval);
}

static void
diff_rastinfo(RASTERINFO *x, RASTERINFO *ref, bool aligned)
{
	static uint8_t msg[6] = {0};
	uint32_t i = 0;
	const uint32_t common_bands = x->nband_count < ref->nband_count ? x->nband_count : ref->nband_count;

	/* # of bands */
	if (!msg[0] && x->nband_count != ref->nband_count)
	{
		rtwarn(_("Different number of bands found in the set of rasters being converted to PostGIS raster"));
		msg[0]++;
	}

	/* pixel types */
	if (!msg[1])
	{
		for (i = 0; i < common_bands; i++)
		{
			if (x->bandtype[i] != ref->bandtype[i])
			{
				rtwarn(
				    _("Different pixel types found for band %d in the set of rasters being converted to PostGIS raster"),
				    ref->nband[i]);
				msg[1]++;
			}
		}
	}

	/* hasnodata */
	if (!msg[2])
	{
		for (i = 0; i < common_bands; i++)
		{
			if (x->hasnodata[i] != ref->hasnodata[i])
			{
				rtwarn(
				    _("Different hasnodata flags found for band %d in the set of rasters being converted to PostGIS raster"),
				    ref->nband[i]);
				msg[2]++;
			}
		}
	}

	/* nodataval */
	if (!msg[3])
	{
		for (i = 0; i < common_bands; i++)
		{
			if (!x->hasnodata[i] && !ref->hasnodata[i])
				continue;
			if (x->hasnodata[i] != ref->hasnodata[i])
			{
				rtwarn(
				    _("Different NODATA values found for band %d in the set of rasters being converted to PostGIS raster"),
				    ref->nband[i]);
				msg[3]++;
			}
		}
	}

	/* alignment */
	if (!msg[4] && !aligned)
	{
		rtwarn(
		    _("Raster with different alignment found in the set of rasters being converted to PostGIS raster"));
		msg[4]++;
	}

	/* tile size */
	if (!msg[5])
	{
		for (i = 0; i < 2; i++)
		{
			if (x->tile_size[i] != ref->tile_size[i])
			{
				rtwarn(_(
				    "Different tile sizes found in the set of rasters being converted to PostGIS raster"));
				msg[5]++;
				break;
			}
		}
	}
}

static bool
rastinfo_same_alignment(RASTERINFO *x, RASTERINFO *ref, bool *aligned)
{
	char *reason = NULL;
	rt_raster rx = rt_raster_new(1, 1);
	rt_raster rref = rx ? rt_raster_new(1, 1) : NULL;

	if (!rref)
	{
		rterror(_("Could not allocate memory for raster alignment test"));
		if (rx)
			rt_raster_destroy(rx);
		return false;
	}

	rt_raster_set_geotransform_matrix(rx, x->gt);
	rt_raster_set_geotransform_matrix(rref, ref->gt);
	rt_raster_set_srid(rx, x->srid);
	rt_raster_set_srid(rref, ref->srid);

	*aligned = rt_raster_same_alignment(rx, rref, &reason);
	rt_raster_destroy(rx);
	rt_raster_destroy(rref);

	/* A valid comparison supplies a reason even when the grids differ. */
	return *aligned || reason;
}

static bool
parse_overview_resampling(const char *name, GDALResampleAlg *algorithm, bool *requires_newer_gdal)
{
#if GDAL_VERSION_NUM >= 3050000
	static const struct {
		const char *name;
		GDALResampleAlg algorithm;
	} methods[] = {
	    {"near", GRA_NearestNeighbour},
	    {"bilinear", GRA_Bilinear},
	    {"cubic", GRA_Cubic},
	    {"cubicspline", GRA_CubicSpline},
	    {"lanczos", GRA_Lanczos},
	    {"average", GRA_Average},
	    {"mode", GRA_Mode},
	    {"min", GRA_Min},
	    {"max", GRA_Max},
	    {"med", GRA_Med},
	    {"q1", GRA_Q1},
	    {"q3", GRA_Q3},
	    {"sum", GRA_Sum},
	    {"rms", GRA_RMS},
	};

	*requires_newer_gdal = false;
	for (size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); i++)
	{
		if (CSEQUAL(name, methods[i].name))
		{
			*algorithm = methods[i].algorithm;
			return true;
		}
	}
	return false;
#else
	static const char *const non_nearest_methods[] = {
	    "bilinear",
	    "cubic",
	    "cubicspline",
	    "lanczos",
	    "average",
	    "mode",
	    "min",
	    "max",
	    "med",
	    "q1",
	    "q3",
	    "sum",
	    "rms",
	};

	*requires_newer_gdal = false;
	if (CSEQUAL(name, "near"))
	{
		*algorithm = GRA_NearestNeighbour;
		return true;
	}
	for (size_t i = 0; i < sizeof(non_nearest_methods) / sizeof(non_nearest_methods[0]); i++)
	{
		if (CSEQUAL(name, non_nearest_methods[i]))
		{
			*requires_newer_gdal = true;
			return false;
		}
	}
	return false;
#endif
}

#if GDAL_VERSION_NUM >= 3050000
static GDALDatasetH
free_warped_overview_error(GDALDatasetH hdsOv, GDALWarpOptions *warp_options, void *transformer_arg)
{
	if (transformer_arg)
		GDALDestroyGenImgProjTransformer(transformer_arg);
	if (warp_options)
		GDALDestroyWarpOptions(warp_options);
	if (hdsOv)
		GDALClose(hdsOv);
	return NULL;
}

static bool
init_warped_overview_bands(GDALDatasetH hdsOv,
			   GDALWarpOptions *warp_options,
			   const RASTERINFO *info,
			   bool has_nodata,
			   uint32_t band_count,
			   bool convert)
{
	uint32_t dst_idx = 0;

	warp_options->nBandCount = band_count;
	warp_options->panSrcBands = CPLCalloc(band_count, sizeof(int));
	warp_options->panDstBands = CPLCalloc(band_count, sizeof(int));
	if (!warp_options->panSrcBands || !warp_options->panDstBands)
	{
		rterror(_("Could not allocate GDAL warp band mapping"));
		return false;
	}

	if (has_nodata)
	{
		warp_options->padfSrcNoDataReal = CPLCalloc(band_count, sizeof(double));
		warp_options->padfDstNoDataReal = CPLCalloc(band_count, sizeof(double));
		if (!warp_options->padfSrcNoDataReal || !warp_options->padfDstNoDataReal)
		{
			rterror(_("Could not allocate GDAL warp NODATA arrays"));
			return false;
		}
	}

	for (uint32_t i = 0; i < info->nband_count; i++)
	{
		GDALRasterBandH hbandOv = NULL;

		if ((info->hasnodata[i] != 0) != has_nodata)
			continue;

		warp_options->panSrcBands[dst_idx] = (int)(i + 1);
		warp_options->panDstBands[dst_idx] = dst_idx + 1;
		if (GDALAddBand(hdsOv, convert ? GDT_Float64 : info->gdalbandtype[i], NULL) != CE_None)
		{
			rterror(_("Could not add band to temporary VRT"));
			return false;
		}
		hbandOv = GDALGetRasterBand(hdsOv, dst_idx + 1);
		if (!hbandOv)
		{
			rterror(_("Could not get temporary VRT band"));
			return false;
		}
		if (has_nodata)
		{
			double nodata = info->nodataval[i];
			if (convert)
			{
				rt_pixtype src_type = rt_util_gdal_datatype_to_pixtype(info->gdalbandtype[i]);
				if (src_type != PT_END)
					normalize_source_nodata(src_type, &nodata);
			}
			else if (!rt_util_clamp_nodata(info->bandtype[i], nodata, &nodata))
				return false;
			GDALSetRasterNoDataValue(hbandOv, nodata);
			warp_options->padfSrcNoDataReal[dst_idx] = nodata;
			warp_options->padfDstNoDataReal[dst_idx] = nodata;
		}
		dst_idx++;
	}

	/*
	 * Empty destination pixels must retain NODATA for NODATA bands and 0
	 * without triggering GDAL errors on non-NODATA bands.
	 */
	warp_options->papszWarpOptions =
	    CSLSetNameValue(warp_options->papszWarpOptions, "INIT_DEST", has_nodata ? "NO_DATA" : "0");
	return true;
}

static bool
overview_uses_pixel_centers(GDALResampleAlg algorithm)
{
	return algorithm == GRA_Bilinear || algorithm == GRA_Cubic || algorithm == GRA_CubicSpline ||
	       algorithm == GRA_Lanczos;
}

/*
 * Expose only the selected full-resolution data bands without GDAL mask bands
 * so non-nearest overviews match base-band pixels instead of filling masked
 * cells with INIT_DEST=0 when no NODATA sentinel is declared.
 */
static GDALDatasetH
open_plain_source_vrt(GDALDatasetH hdsSrc, const RASTERINFO *info)
{
	GDALDatasetH hdsPlain = VRTCreate(info->dim[0], info->dim[1]);
	double gt[6];

	if (!hdsPlain)
	{
		rterror(_("Could not create temporary source VRT"));
		return NULL;
	}
	memcpy(gt, info->gt, sizeof(gt));
	GDALSetProjection(hdsPlain, info->srs);
	GDALSetGeoTransform(hdsPlain, gt);

	for (uint32_t i = 0; i < info->nband_count; i++)
	{
		GDALRasterBandH hbandSrc = GDALGetRasterBand(hdsSrc, info->nband[i]);
		VRTSourcedRasterBandH hbandDst = NULL;

		if (!hbandSrc || GDALAddBand(hdsPlain, info->gdalbandtype[i], NULL) != CE_None)
		{
			rterror(_("Could not add band to temporary source VRT"));
			GDALClose(hdsPlain);
			return NULL;
		}
		hbandDst = (VRTSourcedRasterBandH)GDALGetRasterBand(hdsPlain, (int)(i + 1));
		if (!hbandDst || VRTAddSimpleSource(hbandDst,
						    hbandSrc,
						    0,
						    0,
						    info->dim[0],
						    info->dim[1],
						    0,
						    0,
						    info->dim[0],
						    info->dim[1],
						    "near",
						    VRT_NODATA_UNSET) != CE_None)
		{
			rterror(_("Could not bind source band in temporary VRT"));
			GDALClose(hdsPlain);
			return NULL;
		}
	}

	VRTFlushCache(hdsPlain);
	return hdsPlain;
}

/* RasterIO reserves reducer enum values, so use a Warped VRT for non-nearest methods. */
static GDALDatasetH
open_warped_overview(GDALDatasetH hdsSrc,
		     GDALResampleAlg algorithm,
		     const RASTERINFO *info,
		     double gt[6],
		     const double dst_pixels[6],
		     const int dim[2],
		     bool has_nodata,
		     uint32_t band_count,
		     bool convert)
{
	GDALDriverH vrt_driver = GDALGetDriverByName("VRT");
	char *dst_options[] = {"SUBCLASS=VRTWarpedDataset", NULL};
	GDALDatasetH hdsOv =
	    vrt_driver ? GDALCreate(vrt_driver, "", dim[0], dim[1], 0, GDT_Unknown, dst_options) : NULL;
	GDALWarpOptions *warp_options = NULL;
	const double src_pixels[6] = {0, 1, 0, 0, 0, 1};

	if (!hdsOv)
	{
		rterror(_("Could not create temporary VRT"));
		return NULL;
	}
	GDALSetProjection(hdsOv, info->srs);
	GDALSetGeoTransform(hdsOv, gt);

	warp_options = GDALCreateWarpOptions();
	if (!warp_options)
	{
		rterror(_("Could not create GDAL warp options"));
		return free_warped_overview_error(hdsOv, NULL, NULL);
	}
	warp_options->hSrcDS = hdsSrc;
	warp_options->hDstDS = hdsOv;
	warp_options->eResampleAlg = algorithm;

	if (!init_warped_overview_bands(hdsOv, warp_options, info, has_nodata, band_count, convert))
		return free_warped_overview_error(hdsOv, warp_options, NULL);

	/* Resample the input grid, even when --warp has reprojected it.
	 * Going through the world geotransforms can round a cell boundary
	 * across an adjacent source pixel. Keep the map transform as metadata. */
	warp_options->pfnTransformer = GDALGenImgProjTransform;
	warp_options->pTransformerArg = GDALCreateGenImgProjTransformer3(NULL, src_pixels, NULL, dst_pixels);
	if (!warp_options->pTransformerArg)
	{
		rterror(_("Could not create GDAL image transformer"));
		return free_warped_overview_error(hdsOv, warp_options, NULL);
	}
	if (GDALInitializeWarpedVRT(hdsOv, warp_options) != CE_None)
	{
		rterror(_("Could not initialize the overview warp"));
		return free_warped_overview_error(hdsOv, warp_options, warp_options->pTransformerArg);
	}
	GDALDestroyWarpOptions(warp_options);
	GDALFlushCache(hdsOv);
	return hdsOv;
}
#endif

/* Open a lazily evaluated warp of the whole dataset so every tile and
 * overview of this input is read from the same destination grid. */
static GDALDatasetH
open_input_raster(const RTLOADERCFG *config, int idx, char **metadata)
{
	GDALDatasetH source;
	int bands;
	GDALDataType type;
	char source_srs[32], target_srs[32];
	const char *embedded_srs;
	char *common[] = {"-of", "VRT", "-r", "near", "-et", "0", "-nosrcalpha", "-t_srs", target_srs, NULL};
	char **args;
	GDALWarpAppOptions *options;
	GDALDatasetH warped;

	if (config->hdr_mode != RT_HDR_NONE)
	{
		int use_pocs =
		    (config->hdr_dequantize && !config->jpeg_pocs_disabled && rtloader_jpeg_pocs_have_libjpeg());
		source = rtloader_hdr_open_ex(
		    config->rt_file[idx], config->hdr_mode, config->hdr_dequantize, config->hdr_p3_convert, use_pocs);
	}
	else if (config->jpeg_pocs != RT_JPEG_POCS_NONE)
	{
		if (config->jpeg_pocs_explicit)
			source = rtloader_jpeg_pocs_open(config->rt_file[idx], config->jpeg_pocs);
		else
			source = rtloader_jpeg_pocs_open_auto(config->rt_file[idx], config->jpeg_pocs);
	}
	else
		source = GDALOpenShared(config->rt_file[idx], GA_ReadOnly);

	if (!source)
		return NULL;

	/* The warped VRT omits source metadata domains such as EXIF and XMP.
	 * Overview reads reuse the base tiles' document. */
	if (metadata && config->metadata_column_name)
	{
		*metadata = gdal_metadata_field(source, config->copy_statements);
		if (!*metadata)
		{
			GDALClose(source);
			return NULL;
		}
	}

	if (!config->warp)
		return source;

	/* GDALWarp creates all destination bands with the first band's type. */
	bands = GDALGetRasterCount(source);
	if (bands == 0)
	{
		rterror(_("No bands found in raster: %s"), config->rt_file[idx]);
		GDALClose(source);
		return NULL;
	}
	type = GDALGetRasterDataType(GDALGetRasterBand(source, 1));
	for (int band = 2; band <= bands; band++)
	{
		if (GDALGetRasterDataType(GDALGetRasterBand(source, band)) != type)
		{
			rterror(_("--warp requires all bands to have the same pixel type: %s"), config->rt_file[idx]);
			GDALClose(source);
			return NULL;
		}
	}

	embedded_srs = GDALGetProjectionRef(source);
	if (config->srid == SRID_UNKNOWN && (!embedded_srs || !*embedded_srs))
	{
		rterror(_("No embedded source CRS in raster: %s"), config->rt_file[idx]);
		GDALClose(source);
		return NULL;
	}

	snprintf(target_srs, sizeof(target_srs), "EPSG:%d", config->out_srid);
	snprintf(source_srs, sizeof(source_srs), "EPSG:%d", config->srid);
	args = CSLDuplicate(common);
	if (config->srid != SRID_UNKNOWN)
	{
		args = CSLAddString(args, "-s_srs");
		args = CSLAddString(args, source_srs);
	}
	if (config->warp_resolution[0] > 0)
	{
		char xres[32], yres[32];
		CPLsnprintf(xres, sizeof(xres), "%.17g", config->warp_resolution[0]);
		CPLsnprintf(yres, sizeof(yres), "%.17g", config->warp_resolution[1]);
		args = CSLAddString(args, "-tr");
		args = CSLAddString(args, xres);
		args = CSLAddString(args, yres);
	}
	if (config->target_aligned_pixels)
		args = CSLAddString(args, "-tap");
	if (config->pixtype != PT_END)
	{
		args = CSLAddString(args, "-ot");
		args = CSLAddString(args, "Float64");
	}
	if (config->hasnodata)
	{
		stringbuffer_t values;
		stringbuffer_init(&values);
		for (int band = 1; band <= bands; band++)
		{
			int has_nodata;
			GDALRasterBandH hband = GDALGetRasterBand(source, band);
			double nodata = GDALGetRasterNoDataValue(hband, &has_nodata);
			double effective = has_nodata ? nodata : config->nodataval;
			rt_pixtype pixtype = rt_util_gdal_datatype_to_pixtype(GDALGetRasterDataType(hband));
			char number[32];

			if (config->pixtype != PT_END)
			{
				if (!has_nodata && pixtype != PT_END)
					normalize_source_nodata(pixtype, &effective);
			}
			else if (pixtype != PT_END)
				rt_util_clamp_nodata(pixtype, effective, &effective);
			CPLsnprintf(number, sizeof(number), "%.17g", effective);
			stringbuffer_aprintf(&values, "%s%s", band == 1 ? "" : " ", number);
		}
		if (config->pixtype != PT_END)
		{
			args = CSLAddString(args, "-srcnodata");
			args = CSLAddString(args, stringbuffer_getstring(&values));
		}
		args = CSLAddString(args, "-dstnodata");
		args = CSLAddString(args, stringbuffer_getstring(&values));
		stringbuffer_release(&values);
	}

	options = GDALWarpAppOptionsNew(args, NULL);
	CSLDestroy(args);
	warped = options ? GDALWarp("", NULL, 1, &source, options, NULL) : NULL;
	if (options)
		GDALWarpAppOptionsFree(options);

	/* The warped VRT retains its own reference to the source. */
	GDALReleaseDataset(source);
	return warped;
}

static GDALDatasetH
open_overview_vrt(GDALDatasetH hdsSrc,
		  RASTERINFO *info,
		  double gt[6],
		  const int dim[2],
		  const double dst_offset[2],
		  const double dst_size[2],
		  bool use_source_overview,
		  bool convert)
{
	GDALDatasetH hdsOv = VRTCreate(dim[0], dim[1]);
	if (!hdsOv)
	{
		rterror(_("Could not create temporary VRT"));
		return NULL;
	}
	GDALSetProjection(hdsOv, info->srs);
	GDALSetGeoTransform(hdsOv, gt);

	for (uint32_t i = 0; i < info->nband_count; i++)
	{
		GDALRasterBandH hbandSrc = GDALGetRasterBand(hdsSrc, info->nband[i]);
		VRTSourcedRasterBandH hbandOv = NULL;
		int source_dim[2] = {info->dim[0], info->dim[1]};

		if (!hbandSrc)
		{
			rterror(_("Could not get source raster band"));
			GDALClose(hdsOv);
			return NULL;
		}

		if (use_source_overview)
		{
			hbandSrc = get_matching_overview_band(hbandSrc, dim);
			if (!hbandSrc)
			{
				rterror(_("Could not get source overview band"));
				GDALClose(hdsOv);
				return NULL;
			}
			source_dim[0] = dim[0];
			source_dim[1] = dim[1];
		}

		GDALAddBand(hdsOv, convert ? GDT_Float64 : info->gdalbandtype[i], NULL);
		hbandOv = (VRTSourcedRasterBandH)GDALGetRasterBand(hdsOv, i + 1);

		if (info->hasnodata[i])
			GDALSetRasterNoDataValue(hbandOv, info->nodataval[i]);

		VRTAddSimpleSource(hbandOv,
				   hbandSrc,
				   0,
				   0,
				   source_dim[0],
				   source_dim[1],
				   dst_offset[0],
				   dst_offset[1],
				   dst_size[0],
				   dst_size[1],
				   "near",
				   VRT_NODATA_UNSET);
	}

	VRTFlushCache(hdsOv);
	return hdsOv;
}

static void
init_config(RTLOADERCFG *config)
{
	config->rt_file_count = 0;
	config->rt_file = NULL;
	config->rt_filename = NULL;
	config->schema = NULL;
	config->table = NULL;
	config->raster_column = NULL;
	config->file_column = 0;
	config->file_id_enabled = false;
	config->file_id_start = 0;
	config->file_column_name = NULL;
	config->metadata_column_name = NULL;
	config->no_metadata = false;
	config->fast = false;
	config->overview_count = 0;
	config->overview = NULL;
	config->overview_table = NULL;
	config->overview_resampling = GRA_NearestNeighbour;
	config->quoteident = 0;
	config->srid = config->out_srid = SRID_UNKNOWN;
	config->warp = false;
	config->target_aligned_pixels = false;
	memset(config->warp_resolution, 0, sizeof(config->warp_resolution));
	config->nband = NULL;
	config->nband_count = 0;
	config->pixtype = PT_END;
	config->hdr_mode = RT_HDR_NONE;
	config->hdr_auto = 0;
	config->hdr_explicit = 0;
	config->hdr_disabled = 0;
	config->hdr_dequantize = 1;
	config->hdr_p3_convert = 1;
	memset(config->tile_size, 0, sizeof(int) * 2);
	config->tile_origin_set = false;
	memset(config->tile_origin, 0, sizeof(double) * 2);
	config->pad_tile = 0;
	config->outdb = 0;
	config->append_band = false;
	memset(&config->actions, 0, sizeof(config->actions));
	config->actions.mode = 'c';
	config->actions.create_table = LOADER_CREATE_ALWAYS;
	config->actions.load_data = 1;
	memset(&config->plan, 0, sizeof(config->plan));
	config->max_extent = 1;
	config->regular_blocking = 0;
	config->tablespace = NULL;
	config->idx_tablespace = NULL;
	config->hasnodata = 0;
	config->nodataval = 0;
	config->skip_nodataval_check = 0;
	config->transaction = 1;
	config->copy_statements = 0;
	config->max_tiles_per_copy = 50;
	config->motion_frames = 0;
	config->motion_frame_limit = 0;
	config->standalone_frame_limit = 0;
	config->frames_set = 0;
	config->motion_limit_set = 0;
	config->video_fps = 0.0;
	config->jpeg_pocs = RT_JPEG_POCS_NONE;
	config->jpeg_pocs_explicit = 0;
	config->jpeg_pocs_disabled = 0;
}

static void rtdealloc_config(RTLOADERCFG *config);

static _Noreturn void
exit_config_error(RTLOADERCFG *config)
{
	rtdealloc_config(config);
	exit(1);
}

static int
apply_action_presets(RTLOADERCFG *config)
{
	LoaderActionOptions *actions = &config->actions;

	memset(&config->plan, 0, sizeof(config->plan));

	switch (actions->mode)
	{
	case 'd':
		config->plan.drop_table = 1;
		config->plan.create_table = LOADER_CREATE_ALWAYS;
		config->plan.load_data = 1;
		break;
	case 'a':
		config->plan.load_data = 1;
		break;
	case 'c':
		config->plan.create_table = LOADER_CREATE_ALWAYS;
		config->plan.load_data = 1;
		break;
	case 'p':
		config->plan.create_table = LOADER_CREATE_ALWAYS;
		break;
	default:
		rterror(_("Unknown loader operation: -%c"), actions->mode);
		return 0;
	}

	if (actions->drop_table)
		config->plan.drop_table = 1;
	if (actions->create_table_set)
		config->plan.create_table = actions->create_table;
	if (actions->load_data_set)
		config->plan.load_data = actions->load_data;
	if (actions->create_index_set)
		config->plan.create_index = actions->create_index;
	if (actions->add_constraints)
		config->plan.add_constraints = 1;
	config->plan.vacuum = actions->vacuum;
	config->plan.analyze = actions->analyze;

	if (config->plan.drop_table && config->plan.load_data && config->plan.create_table == LOADER_CREATE_NONE)
	{
		rterror(_("--drop-table with load data requires a table creation action"));
		return 0;
	}

	if (actions->if_not_exists)
	{
		if (config->plan.create_table == LOADER_CREATE_NONE && config->plan.create_index == LOADER_CREATE_NONE)
		{
			rterror(_("--if-not-exists requires a table or index creation action"));
			return 0;
		}

		if (config->plan.create_table == LOADER_CREATE_ALWAYS)
			config->plan.create_table = LOADER_CREATE_IF_NOT_EXISTS;
		if (config->plan.create_index == LOADER_CREATE_ALWAYS)
			config->plan.create_index = LOADER_CREATE_IF_NOT_EXISTS;
	}

	return 1;
}

static void
rtdealloc_config(RTLOADERCFG *config)
{
	int i = 0;
	if (config->rt_file_count)
	{
		for (i = config->rt_file_count - 1; i >= 0; i--)
		{
			rtdealloc(config->rt_file[i]);
			if (config->rt_filename && config->rt_filename[i])
				rtdealloc(config->rt_filename[i]);
		}
		rtdealloc(config->rt_file);
		if (config->rt_filename)
			rtdealloc(config->rt_filename);
	}
	if (config->schema != NULL)
		rtdealloc(config->schema);
	if (config->table != NULL)
		rtdealloc(config->table);
	if (config->raster_column != NULL)
		rtdealloc(config->raster_column);
	if (config->file_column_name != NULL)
		rtdealloc(config->file_column_name);
	if (config->metadata_column_name)
		rtdealloc(config->metadata_column_name);
	if (config->overview_count > 0)
	{
		if (config->overview != NULL)
			rtdealloc(config->overview);
		if (config->overview_table != NULL)
		{
			for (i = config->overview_count - 1; i >= 0; i--)
				rtdealloc(config->overview_table[i]);
			rtdealloc(config->overview_table);
		}
	}
	if (config->nband_count > 0 && config->nband != NULL)
		rtdealloc(config->nband);
	if (config->tablespace != NULL)
		rtdealloc(config->tablespace);
	if (config->idx_tablespace != NULL)
		rtdealloc(config->idx_tablespace);

	rtdealloc(config);
}

static void
init_stringbuffer(STRINGBUFFER *buffer)
{
	buffer->line = NULL;
	buffer->length = 0;
}

static void
rtdealloc_stringbuffer(STRINGBUFFER *buffer, int freebuffer)
{
	if (buffer->length)
	{
		uint32_t i = 0;
		for (i = 0; i < buffer->length; i++)
		{
			if (buffer->line[i] != NULL)
				rtdealloc(buffer->line[i]);
		}
		rtdealloc(buffer->line);
	}
	buffer->line = NULL;
	buffer->length = 0;

	if (freebuffer)
		rtdealloc(buffer);
}

static void
dump_stringbuffer(STRINGBUFFER *buffer)
{
	uint32_t i = 0;

	for (i = 0; i < buffer->length; i++)
	{
		if (printf("%s\n", buffer->line[i]) < 0)
		{
			rterror(_("Could not write SQL output"));
			exit(1);
		}
	}
}

static void
flush_stringbuffer(STRINGBUFFER *buffer)
{
	dump_stringbuffer(buffer);
	rtdealloc_stringbuffer(buffer, 0);
}

/* Takes ownership of the passed string on success */
static int
append_stringbuffer(STRINGBUFFER *buffer, const char *str)
{
	char **lines;
	size_t n = buffer->length;
	size_t alloc_bytes;

	if (buffer->length == UINT32_MAX || !rt_util_size_mul(n + 1, sizeof(char *), &alloc_bytes))
	{
		rterror(_("Could not allocate memory for appending string to buffer"));
		return 0;
	}

	lines = rtrealloc(buffer->line, alloc_bytes);
	if (!lines)
	{
		rterror(_("Could not allocate memory for appending string to buffer"));
		return 0;
	}

	buffer->line = lines;
	buffer->line[buffer->length++] = (char *)str;

	return 1;
}

static int
append_sql_to_buffer(STRINGBUFFER *buffer, const char *str)
{
	if (buffer->length > 9)
		flush_stringbuffer(buffer);

	return append_stringbuffer(buffer, str);
}

static int
append_band_records(const RTLOADERCFG *config, const STRINGBUFFER *tileset, STRINGBUFFER *buffer)
{
	const char *schema = config->schema ? config->schema : "";
	for (uint32_t tile = 0; tile < tileset->length; tile++)
	{
		char tag[32];
		uint32_t suffix = 0;
		char *sql;
		char *body = rtloader_alloc_sprintf(
		    "<<band_append>>\n"
		    "DECLARE\n"
		    "  incoming raster := '%s';\n"
		    "  target_table oid;\n"
		    "  target_row tid;\n"
		    "  combined raster;\n"
		    "  expected_bands integer;\n"
		    "  actual_bands integer;\n"
		    "BEGIN\n"
		    "  BEGIN\n"
		    "    SELECT t.tableoid, t.ctid, t.%s INTO STRICT target_table, target_row, combined\n"
		    "    FROM %s%s AS t, ST_MetaData(t.%s) AS dst, ST_MetaData(band_append.incoming) AS src\n"
		    "    WHERE ST_ConvexHull(t.%s) && ST_ConvexHull(band_append.incoming)\n"
		    "      AND (dst.upperleftx, dst.upperlefty, dst.width, dst.height,\n"
		    "           dst.scalex, dst.scaley, dst.skewx, dst.skewy, dst.srid)\n"
		    "        = (src.upperleftx, src.upperlefty, src.width, src.height,\n"
		    "           src.scalex, src.scaley, src.skewx, src.skewy, src.srid);\n"
		    "  EXCEPTION\n"
		    "    WHEN no_data_found THEN\n"
		    "      RAISE EXCEPTION 'No matching target tile at (%%, %%)', ST_UpperLeftX(incoming), ST_UpperLeftY(incoming);\n"
		    "    WHEN too_many_rows THEN\n"
		    "      RAISE EXCEPTION 'Multiple matching target tiles at (%%, %%)', ST_UpperLeftX(incoming), ST_UpperLeftY(incoming);\n"
		    "  END;\n"
		    "  expected_bands := ST_NumBands(combined) + ST_NumBands(incoming);\n"
		    "  IF expected_bands > 65535 THEN\n"
		    "    RAISE EXCEPTION 'Band append would exceed 65535 bands';\n"
		    "  END IF;\n"
		    "  FOR band IN 1..ST_NumBands(incoming) LOOP\n"
		    "    combined := ST_AddBand(combined, incoming, band);\n"
		    "  END LOOP;\n"
		    "  UPDATE %s%s AS t SET %s = band_append.combined\n"
		    "  WHERE t.tableoid = band_append.target_table AND t.ctid = band_append.target_row\n"
		    "  RETURNING ST_NumBands(t.%s) INTO STRICT actual_bands;\n"
		    "  IF actual_bands IS DISTINCT FROM expected_bands THEN\n"
		    "    RAISE EXCEPTION 'Band append did not preserve the resulting band count';\n"
		    "  END IF;\n"
		    "END;",
		    tileset->line[tile],
		    config->raster_column,
		    schema,
		    config->table,
		    config->raster_column,
		    config->raster_column,
		    schema,
		    config->table,
		    config->raster_column,
		    config->raster_column);
		if (!body)
			return 0;

		/* Pick a dollar-quote delimiter that cannot appear in the body. */
		do
		{
			snprintf(tag, sizeof(tag), "$raster2pgsql%u$", suffix++);
		} while (strstr(body, tag));
		sql = rtloader_alloc_sprintf("DO %s\n%s\n%s;", tag, body, tag);
		rtdealloc(body);
		if (!sql || !append_sql_to_buffer(buffer, sql))
		{
			if (sql)
				rtdealloc(sql);
			return 0;
		}
	}
	return 1;
}

/* Warped tiles already carry the target SRID, including overview tiles. */
static int
sql_transform_srid(const RTLOADERCFG *config)
{ return config->warp ? SRID_UNKNOWN : config->out_srid; }

static bool
write_copy_rows(const char *schema,
		const char *table,
		const char *columns,
		const char *values,
		STRINGBUFFER *tileset,
		STRINGBUFFER *buffer,
		const char **error)
{
	char *sql = rtloader_alloc_sprintf("COPY %s%s (%s) FROM stdin;", schema, table, columns);
	bool success = true;

	if (!sql || !append_sql_to_buffer(buffer, sql))
	{
		if (sql)
			rtdealloc(sql);
		return false;
	}

	/* Write the COPY header first, then stream each tile and its metadata
	 * without allocating a second copy of the encoded tile. */
	flush_stringbuffer(buffer);
	for (uint32_t x = 0; x < tileset->length && success; x++)
	{
		const char *tile = tileset->line[x];
		int written = values[0] ? printf("%s%s\n", tile, values) : puts(tile);
		success = written >= 0;
	}
	success = success && puts("\\.") != EOF;
	if (!success)
		*error = _("Could not write COPY data");
	return success;
}

/* SQL ST_Transform uses GDAL MEM, which widens sub-byte and (on older GDAL) 8BSI bands. */
static const char *
reprojection_identity_range(rt_pixtype pixtype)
{
	switch (pixtype)
	{
	case PT_1BB:
	case PT_2BUI:
	case PT_4BUI:
		return "0-255:0-255";
	case PT_8BSI:
		return "[-128-127]:[-128-127]";
	default:
		return NULL;
	}
}

static bool
write_insert_rows(const char *schema,
		  const char *table,
		  const char *columns,
		  const char *values,
		  int out_srid,
		  rt_pixtype pixtype,
		  STRINGBUFFER *tileset,
		  STRINGBUFFER *buffer)
{
	const char *identity_range = out_srid == SRID_UNKNOWN ? NULL : reprojection_identity_range(pixtype);

	for (uint32_t x = 0; x < tileset->length; x++)
	{
		const char *tile = tileset->line[x];
		char *sql;
		if (identity_range)
			sql = rtloader_alloc_sprintf(
			    "INSERT INTO %s%s (%s) VALUES ((SELECT ST_Reclass(rast, VARIADIC ARRAY("
			    "SELECT ROW(bandnum, '%s', '%s', nodatavalue)::reclassarg "
			    "FROM ST_BandMetaData(rast, ARRAY[]::integer[]) ORDER BY bandnum)) "
			    "FROM (SELECT ST_Transform('%s'::raster, %d) AS rast) AS warped)%s);",
			    schema,
			    table,
			    columns,
			    identity_range,
			    rt_pixtype_name(pixtype),
			    tile,
			    out_srid,
			    values);
		else if (out_srid != SRID_UNKNOWN)
			sql = rtloader_alloc_sprintf("INSERT INTO %s%s (%s) VALUES (ST_Transform('%s'::raster, %d)%s);",
						     schema,
						     table,
						     columns,
						     tile,
						     out_srid,
						     values);
		else
			sql = rtloader_alloc_sprintf(
			    "INSERT INTO %s%s (%s) VALUES ('%s'::raster%s);", schema, table, columns, tile, values);

		if (!sql || !append_sql_to_buffer(buffer, sql))
		{
			if (sql)
				rtdealloc(sql);
			return false;
		}
	}
	return true;
}

static int
insert_records(int idx,
	       const char *filename_override,
	       const RTLOADERCFG *config,
	       const char *table,
	       const char *metadata,
	       STRINGBUFFER *tileset,
	       STRINGBUFFER *buffer)
{
	const char *schema = config->schema ? config->schema : "";
	const char *filename =
	    config->file_column ? (filename_override ? filename_override : config->rt_filename[idx]) : NULL;
	const int copy = config->copy_statements;
	const int out_srid = sql_transform_srid(config);
	char id[16] = "";
	char *escaped = NULL;
	char *columns = NULL;
	char *fields = NULL;
	const char *error = NULL;
	bool success = false;

	/* Use the input position, not a tile counter. All COPY batches, base
	 * tiles and overviews share the same ID for a given input. */
	if (config->file_id_enabled)
		snprintf(id, sizeof(id), "%c%d", copy ? '\t' : ',', config->file_id_start + idx);

	/* Build the column list and corresponding values together, once per
	 * batch. Neither depends on the individual tile or its reprojection. */
	columns = rtloader_alloc_sprintf("%s%s%s%s%s%s",
					 config->raster_column,
					 filename ? "," : "",
					 filename ? config->file_column_name : "",
					 metadata ? "," : "",
					 metadata ? config->metadata_column_name : "",
					 config->file_id_enabled ? ",\"file_id\"" : "");

	if (columns && filename)
	{
		escaped = escape_loader_text(filename, copy);
		if (!escaped)
			error = "";
	}
	if (columns && (!filename || escaped) && (filename || metadata))
	{
		const char *prefix = copy ? "\t" : ",E'";
		const char *suffix = copy ? "" : "'";
		fields = rtloader_alloc_sprintf("%s%s%s%s%s%s%s",
						filename ? prefix : "",
						filename ? escaped : "",
						filename ? suffix : "",
						metadata ? prefix : "",
						metadata ? metadata : "",
						metadata ? suffix : "",
						id);
	}

	if (columns && (!filename || escaped) && (!(filename || metadata) || fields))
	{
		const char *values = fields ? fields : id;
		success =
		    copy
			? write_copy_rows(schema, table, columns, values, tileset, buffer, &error)
			: write_insert_rows(schema, table, columns, values, out_srid, config->pixtype, tileset, buffer);
	}

	if (!success && (!error || error[0]))
		rterror("%s", error ? error : _("Could not allocate memory for raster rows"));

	if (fields)
		rtdealloc(fields);
	if (escaped)
		rtdealloc(escaped);
	if (columns)
		rtdealloc(columns);
	return success;
}

static int
write_base_tiles(int idx,
		 const char *filename_override,
		 const RTLOADERCFG *config,
		 const char *metadata,
		 STRINGBUFFER *tileset,
		 STRINGBUFFER *buffer)
{
	if (config->append_band)
		return append_band_records(config, tileset, buffer);

	return insert_records(idx, filename_override, config, config->table, metadata, tileset, buffer);
}

static int
drop_table(const char *schema, const char *table, STRINGBUFFER *buffer)
{
	char *sql = NULL;

	sql = rtloader_alloc_sprintf("DROP TABLE IF EXISTS %s%s;", (schema != NULL ? schema : ""), table);
	if (sql == NULL)
	{
		rterror(_("Could not allocate memory for DROP TABLE statement"));
		return 0;
	}

	if (!append_sql_to_buffer(buffer, sql))
	{
		rtdealloc(sql);
		return 0;
	}

	return 1;
}

static bool
create_table(const RTLOADERCFG *config, const char *table, STRINGBUFFER *buffer)
{
	const char *filename = config->file_column ? config->file_column_name : NULL;
	const char *metadata = config->metadata_column_name;
	char *sql =
	    rtloader_alloc_sprintf("CREATE TABLE %s%s%s (\"rid\" serial PRIMARY KEY%s%s,%s raster%s%s%s%s%s%s%s)%s%s;",
				   config->plan.create_table == LOADER_CREATE_IF_NOT_EXISTS ? "IF NOT EXISTS " : "",
				   config->schema ? config->schema : "",
				   table,
				   config->idx_tablespace ? " USING INDEX TABLESPACE " : "",
				   config->idx_tablespace ? config->idx_tablespace : "",
				   config->raster_column,
				   filename ? "," : "",
				   filename ? filename : "",
				   filename ? " text" : "",
				   metadata ? "," : "",
				   metadata ? metadata : "",
				   metadata ? " jsonb" : "",
				   config->file_id_enabled ? ",\"file_id\" integer NOT NULL" : "",
				   config->tablespace ? " TABLESPACE " : "",
				   config->tablespace ? config->tablespace : "");
	if (!sql)
	{
		rterror(_("Could not allocate memory for CREATE TABLE statement"));
		return false;
	}

	if (!append_sql_to_buffer(buffer, sql))
	{
		rtdealloc(sql);
		return false;
	}

	return true;
}

static int
analyze_table(const char *schema, const char *table, STRINGBUFFER *buffer)
{
	char *sql = NULL;

	assert(table != NULL);

	sql = rtloader_alloc_sprintf("ANALYZE %s%s;", (schema ? schema : ""), table);
	if (sql == NULL)
	{
		rterror(_("Could not allocate memory for ANALYZE TABLE statement"));
		return 0;
	}

	if (!append_sql_to_buffer(buffer, sql))
	{
		rtdealloc(sql);
		return 0;
	}

	return 1;
}

static int
vacuum_table(const char *schema, const char *table, int analyze, STRINGBUFFER *buffer)
{
	char *sql = NULL;

	assert(table != NULL);

	sql = rtloader_alloc_sprintf("VACUUM%s %s%s;", (analyze ? " ANALYZE" : ""), (schema ? schema : ""), table);
	if (sql == NULL)
	{
		rterror(_("Could not allocate memory for VACUUM statement"));
		return 0;
	}

	if (!append_sql_to_buffer(buffer, sql))
	{
		rtdealloc(sql);
		return 0;
	}

	return 1;
}

/* Both raster and overview constraints take names as SQL literals.
 * Strip schema dots before removing the identifier quotes. */
static char *
overview_name(const char *name, bool schema)
{
	const char *end;

	if (!name)
		return NULL;
	end = name + strlen(name);
	if (schema)
	{
		while (name < end && *name == '.')
			name++;
		while (end > name && end[-1] == '.')
			end--;
	}
	return identifier_value(name, end, true);
}

/* Quote a complete PL/pgSQL body, taking ownership of the input. */
static char *
do_block(char *body)
{
	char *quoted;
	char *sql;

	quoted = escape_sql_literal(body);
	rtdealloc(body);
	if (!quoted)
		return NULL;
	sql = rtloader_alloc_sprintf("DO E'%s';", quoted);
	rtdealloc(quoted);
	return sql;
}

/* An append or CREATE IF NOT EXISTS can leave an existing table populated
 * even when this run emitted no tiles. Test it in a separate statement:
 * a WHERE EXISTS on the constraint call itself keeps the table open and
 * prevents ALTER TABLE. Takes ownership of the command, returns NULL on error. */
static char *
constraint_block(char *command, const char *schema, const char *check_table)
{
	char *body;

	if (check_table)
		body =
		    rtloader_alloc_sprintf("BEGIN\n  IF NOT EXISTS (SELECT FROM %s%s) THEN RETURN; END IF;\n  %s\nEND",
					   schema ? schema : "",
					   check_table,
					   command);
	else
		body = rtloader_alloc_sprintf("BEGIN\n  %s\nEND", command);
	rtdealloc(command);
	if (!body)
		return NULL;
	return do_block(body);
}

/*
 * A long legacy index name can be clipped onto a table, a primary key,
 * or an overview's index. Only the server knows its encoding, identifier
 * limit and existing relations. Start with the stored table and column
 * names so an append using their clipped spellings reuses the index.
 * Check the target's indexes before looking for a free name: an earlier
 * collision may have disappeared since the index was created.
 */
static char *
guarded_index_statement(const RTLOADERCFG *config, const char *table, const char *legacy_sql)
{
	char *target = rtloader_alloc_sprintf("%s%s", config->schema ? config->schema : "", table);
	char *relation = target ? escape_sql_literal(target) : NULL;
	char *column = overview_name(config->raster_column, false);
	char *tablespace = config->idx_tablespace ? escape_sql_literal(config->idx_tablespace) : NULL;
	char *command = NULL;

	if (target)
		rtdealloc(target);
	if (relation && column && (!config->idx_tablespace || tablespace))
	{
		command = rtloader_alloc_sprintf(
		    "DECLARE\n"
		    "  target constant pg_catalog.regclass := E'%s';\n"
		    "  col constant pg_catalog.name := E'%s';\n"
		    "  ns pg_catalog.oid;\n"
		    "  base text;\n"
		    "  candidate pg_catalog.name;\n"
		    "  attempt integer := 0;\n"
		    "BEGIN\n"
		    "  SELECT relnamespace, relname::text || '_' || col::text || '_gist'\n"
		    "    INTO STRICT ns, base FROM pg_catalog.pg_class WHERE oid = target;\n"
		    "  IF EXISTS (\n"
		    "    SELECT FROM pg_catalog.pg_index i\n"
		    "    JOIN pg_catalog.pg_opclass op ON op.oid = i.indclass[0]\n"
		    "    JOIN pg_catalog.pg_am am ON am.oid = op.opcmethod\n"
		    "    WHERE i.indrelid = target AND am.amname = 'gist' AND op.opcdefault AND i.indisvalid\n"
		    "      AND i.indpred IS NULL AND i.indnkeyatts = 1\n"
		    "      AND pg_catalog.pg_get_expr(i.indexprs, i.indrelid) =\n"
		    "          pg_catalog.format('%%I(%%I)', 'st_convexhull', col)\n"
		    "  ) THEN RETURN; END IF;\n"
		    "  candidate := base;\n"
		    "  WHILE EXISTS (SELECT FROM pg_catalog.pg_class WHERE relnamespace = ns AND relname = candidate) LOOP\n"
		    "    attempt := attempt + 1;\n"
		    "    candidate := 'gist_' || attempt || '_' || base;\n"
		    "  END LOOP;\n"
		    "%s%s%s"
		    "  EXECUTE pg_catalog.format('CREATE INDEX IF NOT EXISTS %%I ON %%s USING gist (st_convexhull(%%I))%%s',\n"
		    "    candidate, target, col, E'%s%s');\n"
		    "END;",
		    relation,
		    column,
		    legacy_sql ? "  IF candidate::text = base THEN\n    " : "",
		    legacy_sql ? legacy_sql : "",
		    legacy_sql ? "\n    RETURN;\n  END IF;\n" : "",
		    tablespace ? " TABLESPACE " : "",
		    tablespace ? tablespace : "");
	}
	if (relation)
		rtdealloc(relation);
	if (column)
		rtdealloc(column);
	if (tablespace)
		rtdealloc(tablespace);
	return command ? do_block(command) : NULL;
}

static char *
index_statement(const RTLOADERCFG *config, const char *table)
{
	const char *schema = config->schema ? config->schema : "";
	const char *column = config->raster_column;
	const char *space = config->idx_tablespace ? " TABLESPACE " : "";
	const char *tablespace = config->idx_tablespace ? config->idx_tablespace : "";
	char *raw_table, *raw_column, *name, *guarded;
	char *sql = NULL;

	if (config->plan.create_index != LOADER_CREATE_IF_NOT_EXISTS)
		return rtloader_alloc_sprintf("CREATE INDEX ON %s%s USING gist (st_convexhull(%s))%s%s;",
					      schema,
					      table,
					      column,
					      space,
					      tablespace);

	raw_table = unquote_pg_identifier(table);
	raw_column = unquote_pg_identifier(column);
	name = raw_table && raw_column ? rtloader_alloc_sprintf("%s_%s_gist", raw_table, raw_column) : NULL;
	if (raw_table)
		rtdealloc(raw_table);
	if (raw_column)
		rtdealloc(raw_column);
	if (!name)
		return NULL;

	/* Use the legacy spelling when it fits. Even a short name can
	 * belong to another relation, including after DROP TABLE. */
	if (strlen(name) <= MAXNAMELEN)
	{
		char *quoted = quote_pg_identifier(name, NULL);
		if (quoted)
		{
			sql = rtloader_alloc_sprintf(
			    "CREATE INDEX IF NOT EXISTS %s ON %s%s USING gist (st_convexhull(%s))%s%s;",
			    quoted,
			    schema,
			    table,
			    column,
			    space,
			    tablespace);
			rtdealloc(quoted);
		}
	}
	rtdealloc(name);
	guarded = guarded_index_statement(config, table, sql);
	if (sql)
		rtdealloc(sql);
	return guarded;
}

static bool
create_indexes(const RTLOADERCFG *config, STRINGBUFFER *buffer)
{
	for (uint32_t i = 0; i <= config->overview_count; i++)
	{
		const char *table = i ? config->overview_table[i - 1] : config->table;
		char *sql = index_statement(config, table);
		if (!sql)
		{
			rterror(_("Could not allocate memory for CREATE INDEX statement"));
			return false;
		}
		if (!append_sql_to_buffer(buffer, sql))
		{
			rtdealloc(sql);
			return false;
		}
		if (config->plan.load_data && !analyze_table(config->schema, table, buffer))
			return false;
	}
	return true;
}

static int
add_raster_constraints(const char *schema,
		       const char *table,
		       const char *column,
		       int regular_blocking,
		       int max_extent,
		       bool commit_between_constraints,
		       bool check_table,
		       STRINGBUFFER *buffer)
{
	char *sql = NULL;
	char *args = NULL;

	char *_schema = NULL;
	char *_table = NULL;
	char *_column = NULL;

	assert(table != NULL);
	assert(column != NULL);

	_schema = overview_name(schema, true);
	_table = overview_name(table, false);
	_column = overview_name(column, false);

	if ((!schema || _schema) && _table && _column)
		args = rtloader_alloc_sprintf(
		    "E'%s'::name,E'%s'::name,E'%s'::name,TRUE,TRUE,TRUE,TRUE,TRUE,TRUE,%s,TRUE,TRUE,TRUE,TRUE,%s",
		    (_schema ? _schema : ""),
		    _table,
		    _column,
		    (regular_blocking ? "TRUE" : "FALSE"),
		    (max_extent ? "TRUE" : "FALSE"));
	if (_schema)
		rtdealloc(_schema);
	if (_table)
		rtdealloc(_table);
	if (_column)
		rtdealloc(_column);

	if (args && commit_between_constraints)
	{
		/* The loader emits SQL offline. Detect the procedure on the target
		 * server, and leave CALL in a non-atomic context so it can commit. */
		sql = rtloader_alloc_sprintf(
		    "IF EXISTS (SELECT FROM pg_catalog.pg_proc WHERE prokind = 'p' AND oid = "
		    "pg_catalog.to_regprocedure('addrasterconstraintsinsteps(name,name,name,"
		    "boolean,boolean,boolean,boolean,boolean,boolean,boolean,boolean,boolean,boolean,boolean,boolean,boolean)')) THEN\n"
		    "    CALL AddRasterConstraintsInSteps(%s,TRUE);\n"
		    "  ELSE\n"
		    "    PERFORM AddRasterConstraints(%s);\n"
		    "  END IF;",
		    args,
		    args);
	}
	else if (args)
		sql = rtloader_alloc_sprintf("%s AddRasterConstraints(%s);", check_table ? "PERFORM" : "SELECT", args);

	if (sql && (check_table || commit_between_constraints))
		sql = constraint_block(sql, schema, check_table ? table : NULL);

	if (args)
		rtdealloc(args);
	if (!sql)
	{
		rterror(_("Could not allocate memory for AddRasterConstraints statement"));
		return 0;
	}

	if (!append_sql_to_buffer(buffer, sql))
	{
		rtdealloc(sql);
		return 0;
	}

	return 1;
}

static int
add_overview_constraints(const char *ovschema,
			 const char *ovtable,
			 const char *ovcolumn,
			 const char *schema,
			 const char *table,
			 const char *column,
			 const int factor,
			 bool check_table,
			 STRINGBUFFER *buffer)
{
	char *sql = NULL;

	char *_ovschema = NULL;
	char *_ovtable = NULL;
	char *_ovcolumn = NULL;

	char *_schema = NULL;
	char *_table = NULL;
	char *_column = NULL;

	assert(ovtable != NULL);
	assert(ovcolumn != NULL);
	assert(table != NULL);
	assert(column != NULL);
	assert(factor >= MINOVFACTOR && factor <= MAXOVFACTOR);

	_ovschema = overview_name(ovschema, true);
	_ovtable = overview_name(ovtable, false);
	_ovcolumn = overview_name(ovcolumn, false);
	_schema = overview_name(schema, true);
	_table = overview_name(table, false);
	_column = overview_name(column, false);

	if ((!ovschema || _ovschema) && _ovtable && _ovcolumn && (!schema || _schema) && _table && _column)
		sql = rtloader_alloc_sprintf("%s AddOverviewConstraints(E'%s',E'%s',E'%s',E'%s',E'%s',E'%s',%d);",
					     check_table ? "PERFORM" : "SELECT",
					     _ovschema ? _ovschema : "",
					     _ovtable,
					     _ovcolumn,
					     _schema ? _schema : "",
					     _table,
					     _column,
					     factor);
	if (sql && check_table)
		sql = constraint_block(sql, ovschema, ovtable);

	if (_ovschema)
		rtdealloc(_ovschema);
	if (_ovtable)
		rtdealloc(_ovtable);
	if (_ovcolumn)
		rtdealloc(_ovcolumn);

	if (_schema)
		rtdealloc(_schema);
	if (_table)
		rtdealloc(_table);
	if (_column)
		rtdealloc(_column);

	if (!sql)
	{
		rterror(_("Could not allocate memory for AddOverviewConstraints statement"));
		return 0;
	}

	if (!append_sql_to_buffer(buffer, sql))
	{
		rtdealloc(sql);
		return 0;
	}

	return 1;
}

static GDALRasterBandH
get_matching_overview_band(GDALRasterBandH hbandSrc, const int dimOv[2])
{
	int ovcount = GDALGetOverviewCount(hbandSrc);
	int i = 0;

	for (i = 0; i < ovcount; i++)
	{
		GDALRasterBandH hbandOv = GDALGetOverview(hbandSrc, i);

		if (hbandOv != NULL && GDALGetRasterBandXSize(hbandOv) == dimOv[0] &&
		    GDALGetRasterBandYSize(hbandOv) == dimOv[1])
		{
			return hbandOv;
		}
	}

	return NULL;
}

static int
source_has_matching_overviews(GDALDatasetH hdsSrc, RASTERINFO *info, const int dimOv[2])
{
	/*
	 * Reuse source overviews only when every selected band has an overview
	 * with the exact dimensions raster2pgsql will load. Mixed source/generated
	 * bands would make a single output overview depend on two resampling paths.
	 */
	for (uint32_t j = 0; j < info->nband_count; j++)
	{
		GDALRasterBandH hbandSrc = GDALGetRasterBand(hdsSrc, info->nband[j]);

		if (hbandSrc == NULL || get_matching_overview_band(hbandSrc, dimOv) == NULL)
			return LW_FALSE;
	}

	return LW_TRUE;
}

/* Sum the natural block footprints of the bands GDAL reads. */
static void
raise_block_cache(GDALDatasetH source, const RASTERINFO *info, GIntBig tile_width, GIntBig tile_height)
{
	GIntBig current = GDALGetCacheMax64();
	GIntBig usable_ram = CPLGetUsablePhysicalRAM();
	bool user_configured = CPLGetConfigOption("GDAL_CACHEMAX", NULL);
	GIntBig limit = raster2pgsql_cache_limit(current, usable_ram > 0 ? usable_ram : 0, user_configured);
	GIntBig required = 0;
	const char *interleave;
	bool interleaved;
	int raster_bands;
	uint32_t bands;

	if (limit == current)
		return;

	/* Pixel-interleaved drivers can cache the other bands during a read. */
	interleave = GDALGetMetadataItem(source, "INTERLEAVE", "IMAGE_STRUCTURE");
	interleaved = interleave && EQUAL(interleave, "PIXEL");
	raster_bands = GDALGetRasterCount(source);
	bands = info->nband_count;
	if (interleaved && raster_bands > 0)
		bands = (uint32_t)raster_bands;

	for (uint32_t i = 0; i < bands && required < limit; i++)
	{
		int band_number = interleaved ? (int)i + 1 : info->nband[i];
		GDALRasterBandH band = GDALGetRasterBand(source, band_number);
		int block_width, block_height;
		bool aligned;

		if (!band)
			continue;

		GDALGetBlockSize(band, &block_width, &block_height);
		if (block_width < 1 || block_height < 1)
			continue;
		/* Only retain blocks across tiles when a source block spans tile columns. */
		if (block_width <= tile_width)
			continue;

		aligned = tile_height % block_height == 0;
		required += raster2pgsql_cache_band_size(GDALGetRasterBandXSize(band),
							 GDALGetRasterBandYSize(band),
							 tile_height,
							 block_width,
							 block_height,
							 GDALGetDataTypeSizeBytes(GDALGetRasterDataType(band)),
							 aligned,
							 limit - required);
	}

	if (required > current)
	{
		CPLDebug("raster2pgsql", "Raising GDAL block cache to " CPL_FRMT_GIB " bytes", required);
		GDALSetCacheMax64(required);
	}
}

static bool
check_tile_padding_nodata(const RTLOADERCFG *config, const RASTERINFO *info, const rt_tile_grid *grid, const int dim[2])
{
	if (!config->tile_origin_set || !rt_tile_grid_needs_padding(grid, dim, true))
		return true;
	for (uint32_t band = 0; band < info->nband_count; band++)
	{
		if (!info->hasnodata[band])
		{
			rterror(
			    _("Tile origin alignment requires a NODATA value for padded band %d. Use -N to supply one."),
			    info->nband[band]);
			return false;
		}
	}
	return true;
}

/* Read base tiles directly so GDAL can reuse source blocks across tile columns. */
static rt_raster
read_raster_tile(GDALDatasetH source,
		 GDALDatasetH data_source,
		 const RASTERINFO *info,
		 const int size[2],
		 const int origin[2],
		 const int dst_offset[2],
		 const int src_size[2],
		 const int *band_map,
		 bool convert,
		 double gt[6])
{
	rt_raster rast = rt_raster_new(size[0], size[1]);
	int nodata_band = 1;
	int data_band = 1;
	double *row_buf = NULL;
	if (!rast)
		return NULL;

	rt_raster_set_geotransform_matrix(rast, gt);
	rt_raster_set_srid(rast, info->srid);

	if (convert && src_size[0] > 0 && src_size[1] > 0)
	{
		row_buf = rtalloc(rt_util_size_from_signed(src_size[0]) * sizeof(*row_buf));
		if (!row_buf)
		{
			raster_destroy(rast);
			return NULL;
		}
	}

	for (uint32_t i = 0; i < info->nband_count; i++)
	{
		GDALDataType type = info->gdalbandtype[i];
		double nodata = info->nodataval[i];
		bool hasnodata = info->hasnodata[i];
		rt_band band;
		GDALDatasetH band_source;
		GDALRasterBandH gdal_band;
		int band_number;
		int index;

		if (convert)
			index = hasnodata ? rt_raster_generate_nodata_band(rast, info->bandtype[i], nodata, i)
					  : rt_raster_generate_new_band(rast, info->bandtype[i], 0, false, 0, i);
		else
			index = rt_raster_generate_new_band(rast, info->bandtype[i], 0, hasnodata, nodata, i);
		if (index < 0)
		{
			if (row_buf)
				rtdealloc(row_buf);
			raster_destroy(rast);
			return NULL;
		}
		band = rt_raster_get_band(rast, index);

		band_source = source;
		band_number = band_map ? band_map[i] : (int)i + 1;
		/* Mixed overview bands are warped in two independent NODATA groups. */
		if (data_source)
		{
			if (hasnodata)
				band_number = nodata_band++;
			else
			{
				band_source = data_source;
				band_number = data_band++;
			}
		}
		gdal_band = GDALGetRasterBand(band_source, band_number);

		if (convert)
		{
			rt_pixtype src_type = rt_util_gdal_datatype_to_pixtype(type);
			double src_nodata = nodata;
			double dst_nodata = 0.0;
			bool match_nodata;

			if (src_type == PT_END)
			{
				rterror(_("Unsupported source pixel type in band %u"), i + 1);
				rtdealloc(row_buf);
				raster_destroy(rast);
				return NULL;
			}
			match_nodata = hasnodata && normalize_source_nodata(src_type, &src_nodata);
			if (hasnodata && !rt_band_get_nodata(band, &dst_nodata))
			{
				rtdealloc(row_buf);
				raster_destroy(rast);
				return NULL;
			}
			for (int y = 0; y < src_size[1] && row_buf; y++)
			{
				if (GDALRasterIO(gdal_band,
						 GF_Read,
						 origin[0] + dst_offset[0],
						 origin[1] + dst_offset[1] + y,
						 src_size[0],
						 1,
						 row_buf,
						 src_size[0],
						 1,
						 GDT_Float64,
						 0,
						 0) != CE_None)
				{
					rtdealloc(row_buf);
					raster_destroy(rast);
					return NULL;
				}
				for (int x = 0; x < src_size[0]; x++)
				{
					double val = row_buf[x];
					if (match_nodata && (val == src_nodata || (isnan(val) && isnan(src_nodata))))
						continue;
					if (hasnodata)
						val = avoid_nodata_collision(info->bandtype[i], val, dst_nodata);
					if (!rt_band_set_pixel(band, dst_offset[0] + x, dst_offset[1] + y, val, NULL))
					{
						rtdealloc(row_buf);
						raster_destroy(rast);
						return NULL;
					}
				}
			}
		}
		else
		{
			uint8_t *data = rt_band_get_data(band);
			int pixel_bytes = GDALGetDataTypeSizeBytes(type);
			int line_bytes = size[0] * pixel_bytes;

			/* Fill in the target type to preserve small nonzero Float64 nodata values.
			 * RasterIO below overwrites only the intersection with the source. */
			if (hasnodata && (src_size[0] != size[0] || src_size[1] != size[1]))
			{
				for (uint32_t row = 0; row < (uint32_t)size[1]; row++)
					GDALCopyWords(&nodata,
						      GDT_Float64,
						      0,
						      data + (size_t)row * line_bytes,
						      type,
						      pixel_bytes,
						      size[0]);
			}

			if (GDALRasterIO(gdal_band,
					 GF_Read,
					 origin[0] + dst_offset[0],
					 origin[1] + dst_offset[1],
					 src_size[0],
					 src_size[1],
					 data + (size_t)dst_offset[1] * line_bytes + dst_offset[0] * pixel_bytes,
					 src_size[0],
					 src_size[1],
					 type,
					 pixel_bytes,
					 line_bytes) != CE_None)
			{
				raster_destroy(rast);
				return NULL;
			}
		}

		/* The initial fill value says nothing about the pixels just read. */
		if (hasnodata)
			rt_band_set_isnodata_flag(band, 0);
	}
	if (row_buf)
		rtdealloc(row_buf);
	return rast;
}

#if GDAL_VERSION_NUM >= 3050000
static GDALDatasetH
open_overview_source(const RTLOADERCFG *config, int idx, bool nearest)
{
	if (!nearest && !config->warp && config->hdr_mode == RT_HDR_NONE &&
	    (config->jpeg_pocs == RT_JPEG_POCS_NONE ||
	     (!config->jpeg_pocs_explicit && !rtloader_jpeg_pocs_is_jpeg(config->rt_file[idx]))))
	{
		const char *const open_options[] = {"OVERVIEW_LEVEL=NONE", NULL};
		return GDALOpenEx(config->rt_file[idx], GA_ReadOnly | GDAL_OF_RASTER, NULL, open_options, NULL);
	}
	return open_input_raster(config, idx, NULL);
}
#endif

static bool
should_reuse_decoded_source(const RTLOADERCFG *config, int idx)
{
	if (!config->overview_count)
		return false;
	if (config->hdr_mode != RT_HDR_NONE)
		return true;
	return config->jpeg_pocs != RT_JPEG_POCS_NONE &&
	       (config->jpeg_pocs_explicit || rtloader_jpeg_pocs_is_jpeg(config->rt_file[idx]));
}

static int
close_overview_datasets(
    GDALDatasetH hdsSrc, bool owns_src, GDALDatasetH hdsPlainSrc, GDALDatasetH hdsOv, GDALDatasetH hdsDataOv)
{
	if (hdsDataOv)
		GDALClose(hdsDataOv);
	if (hdsOv)
		GDALClose(hdsOv);
	if (hdsPlainSrc)
		GDALClose(hdsPlainSrc);
	if (owns_src && hdsSrc)
		GDALClose(hdsSrc);
	return 0;
}

static int
build_overview(int idx,
	       RTLOADERCFG *config,
	       RASTERINFO *info,
	       RASTERINFO *refinfo,
	       bool align_to_ref,
	       uint32_t ovx,
	       GDALDatasetH shared_src,
	       bool *has_tiles,
	       STRINGBUFFER *tileset,
	       STRINGBUFFER *buffer)
{
	static const double alignment_epsilon = 1e-12;
	const bool convert = config->pixtype != PT_END;
	const bool owns_src = (shared_src == NULL);
#if GDAL_VERSION_NUM >= 3050000
	const bool nearest = config->overview_resampling == GRA_NearestNeighbour;
	const bool use_centers = overview_uses_pixel_centers(config->overview_resampling);
#else
	bool use_source_overview;
#endif
	GDALDatasetH hdsSrc;
	GDALDatasetH hdsPlainSrc = NULL;
	GDALDatasetH hdsOv = NULL;
	GDALDatasetH hdsDataOv = NULL;
	double gtOv[6] = {0.};
	int dimOv[2] = {0};
	double dst_offset[2] = {0};
	double dst_size[2];

	int factor;
	const char *ovtable = NULL;

	int tile_size[2] = {0};
	int _tile_size[2] = {0};
	int ntiles[2] = {1, 1};
	int src_offset[2] = {0};
	int src_size[2] = {0};
	int tile_origin[2] = {0};
	rt_tile_grid grid;
	double overview_origin_cell[2] = {0};
	double overview_origin_offset[2] = {0};
	int xtile = 0;
	int ytile = 0;
	double gt[6] = {0.};

	rt_raster rast = NULL;
	char *hex;
	uint32_t hexlen = 0;

	if (shared_src != NULL)
	{
		hdsSrc = shared_src;
	}
	else
	{
#if GDAL_VERSION_NUM >= 3050000
		hdsSrc = open_overview_source(config, idx, nearest);
#else
		hdsSrc = open_input_raster(config, idx, NULL);
#endif
		if (!hdsSrc)
		{
			rterror(_("Could not open raster: %s"), config->rt_file[idx]);
			return 0;
		}
	}

	/* working copy of geotransform matrix */
	memcpy(gtOv, info->gt, sizeof(double) * 6);

	if (ovx >= config->overview_count)
	{
		rterror(_("Invalid overview index: %d"), ovx);
		return close_overview_datasets(hdsSrc, owns_src, NULL, NULL, NULL);
	}
	factor = config->overview[ovx];
	ovtable = (const char *)config->overview_table[ovx];

	/* factor must be within valid range */
	if (factor < MINOVFACTOR || factor > MAXOVFACTOR)
	{
		rterror(_("Overview factor %d is not between %d and %d"), factor, MINOVFACTOR, MAXOVFACTOR);
		return close_overview_datasets(hdsSrc, owns_src, NULL, NULL, NULL);
	}

	/* adjust scale */
	gtOv[1] *= factor;
	gtOv[2] *= factor;
	gtOv[4] *= factor;
	gtOv[5] *= factor;

#if GDAL_VERSION_NUM >= 3050000
	if (align_to_ref && !nearest)
	{
		double source_basis[6] = {0, info->gt[1], info->gt[2], 0, info->gt[4], info->gt[5]};
		double inverse[6];
		double ref_cell[2];

		if (!GDALInvGeoTransform(source_basis, inverse))
		{
			rterror(_("Could not invert source raster geotransform"));
			return close_overview_datasets(hdsSrc, owns_src, NULL, NULL, NULL);
		}

		/* Subtract origins before inverting to avoid losing small offsets
		 * at large map coordinates. Work in source pixels because an
		 * aligned source can run in the opposite direction to the reference. */
		GDALApplyGeoTransform(
		    inverse, refinfo->gt[0] - info->gt[0], refinfo->gt[3] - info->gt[3], &ref_cell[0], &ref_cell[1]);
		for (uint32_t axis = 0; axis < 2; axis++)
		{
			double phase;

			/* The origins are aligned on the base grid. Snap to a coarse
			 * cell corner at or before the start of the source. */
			ref_cell[axis] = round(ref_cell[axis]);
			phase = fmod(ref_cell[axis], factor);
			overview_origin_offset[axis] = phase > 0 ? phase - factor : phase;
		}

		/* Anchor the snapped corner at the reference origin so nearly
		 * identical input origins produce the same world grid. */
		source_basis[0] = refinfo->gt[0];
		source_basis[3] = refinfo->gt[3];
		GDALApplyGeoTransform(source_basis,
				      overview_origin_offset[0] - ref_cell[0],
				      overview_origin_offset[1] - ref_cell[1],
				      &gtOv[0],
				      &gtOv[3]);
	}
	else if (align_to_ref)
#else
	if (align_to_ref)
#endif
	{
		double invgt[6] = {0.};
		double snapped[2];
		double origin[2];

		if (config->tile_origin_set)
		{
			const double source_origin[2] = {info->gt[0], info->gt[3]};
			if (!rt_tile_origin_cell(refinfo->gt, source_origin, origin))
				return close_overview_datasets(hdsSrc, owns_src, NULL, NULL, NULL);
		}
		else
		{
			if (!GDALInvGeoTransform(refinfo->gt, invgt))
			{
				rterror(_("Could not invert reference raster geotransform"));
				return close_overview_datasets(hdsSrc, owns_src, NULL, NULL, NULL);
			}
			GDALApplyGeoTransform(invgt, info->gt[0], info->gt[3], origin, origin + 1);
		}

		/* Keep per-input overviews on the same factor grid as the first
		 * aligned source raster. Without this, aligned inputs with offsets
		 * not divisible by the overview factor produce misaligned overviews. */
		for (uint32_t axis = 0; axis < 2; axis++)
		{
			snapped[axis] = floor((origin[axis] / factor) + alignment_epsilon) * factor;
			overview_origin_offset[axis] = snapped[axis] - origin[axis];
		}
		GDALApplyGeoTransform(refinfo->gt, snapped[0], snapped[1], &gtOv[0], &gtOv[3]);
	}

	for (uint32_t axis = 0; axis < 2; axis++)
	{
		double offset;

#if GDAL_VERSION_NUM >= 3050000
		if (!nearest)
		{
			/* Reducers can use the part of a cell that overlaps the source.
			 * Interpolation requires a center inside it. Otherwise GDAL
			 * fills the entire cell, even in bands without NODATA. */
			const double half = factor / 2.0;
			double extent;

			if (use_centers && overview_origin_offset[axis] + half < 0)
			{
				overview_origin_offset[axis] += factor;
				gtOv[0] += gtOv[axis + 1];
				gtOv[3] += gtOv[axis + 4];
			}
			extent = info->dim[axis] - overview_origin_offset[axis];
			dimOv[axis] = (int)ceil((extent - (use_centers ? half : 0)) / factor);
			if (dimOv[axis] <= 0)
			{
				rtwarn(
				    _("Skipping overview factor %d for %s: no overview pixel center falls inside the source"),
				    factor,
				    config->rt_file[idx]);
				close_overview_datasets(hdsSrc, owns_src, NULL, NULL, NULL);
				return 1;
			}
			continue;
		}
#endif

		offset = -overview_origin_offset[axis] / factor;
		/* The nearest VRT maps the full source onto an integer window. */
		dimOv[axis] = (int)(info->dim[axis] + (factor / 2)) / factor;
		if (offset > alignment_epsilon)
		{
			dimOv[axis] = (int)floor(offset + info->dim[axis] / (double)factor + 0.5 - alignment_epsilon);
			dst_offset[axis] = floor(offset + 0.5);
		}
		dst_size[axis] = dimOv[axis] - dst_offset[axis];
	}

#if GDAL_VERSION_NUM >= 3050000
	if (nearest)
	{
		/* Reuse a matching source overview only if its grid was not shifted. */
		bool use_source_overview =
		    dst_offset[0] == 0 && dst_offset[1] == 0 && source_has_matching_overviews(hdsSrc, info, dimOv);
		hdsOv =
		    open_overview_vrt(hdsSrc, info, gtOv, dimOv, dst_offset, dst_size, use_source_overview, convert);
	}
	else
	{
		uint32_t nodata_count = 0;
		uint32_t first_count;
		const double dst_pixels[6] = {
		    overview_origin_offset[0], factor, 0, overview_origin_offset[1], 0, factor};

		hdsPlainSrc = open_plain_source_vrt(hdsSrc, info);
		if (!hdsPlainSrc)
			return close_overview_datasets(hdsSrc, owns_src, NULL, NULL, NULL);

		for (uint32_t j = 0; j < info->nband_count; j++)
			if (info->hasnodata[j])
				nodata_count++;

		/* Warp bands without NODATA separately so their NaNs remain data. */
		first_count = nodata_count ? nodata_count : info->nband_count;
		hdsOv = open_warped_overview(hdsPlainSrc,
					     config->overview_resampling,
					     info,
					     gtOv,
					     dst_pixels,
					     dimOv,
					     nodata_count > 0,
					     first_count,
					     convert);
		if (hdsOv && first_count < info->nband_count)
		{
			hdsDataOv = open_warped_overview(hdsPlainSrc,
							 config->overview_resampling,
							 info,
							 gtOv,
							 dst_pixels,
							 dimOv,
							 false,
							 info->nband_count - first_count,
							 convert);
			if (!hdsDataOv)
				return close_overview_datasets(hdsSrc, owns_src, hdsPlainSrc, hdsOv, NULL);
		}
	}
#else
	/* Reuse a matching source overview only if its grid was not shifted. */
	use_source_overview =
	    dst_offset[0] == 0 && dst_offset[1] == 0 && source_has_matching_overviews(hdsSrc, info, dimOv);
	hdsOv = open_overview_vrt(hdsSrc, info, gtOv, dimOv, dst_offset, dst_size, use_source_overview, convert);
#endif
	if (!hdsOv)
		return close_overview_datasets(hdsSrc, owns_src, hdsPlainSrc, NULL, NULL);

	/* decide on tile size */
	if (!config->tile_size[0])
		tile_size[0] = dimOv[0];
	else
		tile_size[0] = config->tile_size[0];
	if (!config->tile_size[1])
		tile_size[1] = dimOv[1];
	else
		tile_size[1] = config->tile_size[1];

	if (config->tile_origin_set)
	{
		/* Overview pixels are coarser. Keep the source grid phase by using
		 * the overview pixel corner at or before the requested origin. */
		for (uint32_t axis = 0; axis < 2; axis++)
			overview_origin_cell[axis] =
			    floor((info->tile_origin_cell[axis] - overview_origin_offset[axis]) / factor);
	}
	if (!rt_tile_grid_init(&grid, overview_origin_cell, dimOv, tile_size) ||
	    !check_tile_padding_nodata(config, info, &grid, dimOv))
		return close_overview_datasets(hdsSrc, owns_src, hdsPlainSrc, hdsOv, hdsDataOv);

	ntiles[0] = grid.count[0];
	ntiles[1] = grid.count[1];

	/* working copy of geotransform matrix */
	memcpy(gt, gtOv, sizeof(double) * 6);

	/* tile overview */
	for (ytile = 0; ytile < ntiles[1]; ytile++)
	{

		for (xtile = 0; xtile < ntiles[0]; xtile++)
		{
			rt_tile_grid_window(&grid,
					    (int[2]){xtile, ytile},
					    dimOv,
					    config->pad_tile || config->tile_origin_set,
					    false,
					    tile_origin,
					    src_offset,
					    src_size,
					    _tile_size);

			/* compute tile's upper-left corner */
			GDALApplyGeoTransform(gtOv, tile_origin[0], tile_origin[1], &(gt[0]), &(gt[3]));

			rast = read_raster_tile(
			    hdsOv, hdsDataOv, info, _tile_size, tile_origin, src_offset, src_size, NULL, convert, gt);
			if (rast == NULL)
			{
				rterror(_("Could not read overview tile"));
				return close_overview_datasets(hdsSrc, owns_src, hdsPlainSrc, hdsOv, hdsDataOv);
			}

			/* convert rt_raster to hexwkb */
			hex = rt_raster_to_hexwkb(rast, FALSE, &hexlen);
			raster_destroy(rast);

			if (hex == NULL)
			{
				rterror(_("Could not convert PostGIS raster to hex WKB"));
				return close_overview_datasets(hdsSrc, owns_src, hdsPlainSrc, hdsOv, hdsDataOv);
			}

			/* add hexwkb to tileset */
			if (!append_stringbuffer(tileset, hex))
			{
				rtdealloc(hex);
				return close_overview_datasets(hdsSrc, owns_src, hdsPlainSrc, hdsOv, hdsDataOv);
			}
			*has_tiles = true;

			/* flush if tileset gets too big */
			if (tileset->length >= config->max_tiles_per_copy)
			{
				if (!insert_records(idx, NULL, config, ovtable, info->metadata, tileset, buffer))
				{
					rterror(_("Could not convert raster tiles into INSERT or COPY statements"));
					return close_overview_datasets(hdsSrc, owns_src, hdsPlainSrc, hdsOv, hdsDataOv);
				}

				rtdealloc_stringbuffer(tileset, 0);
			}
		}
	}

	close_overview_datasets(hdsSrc, owns_src, hdsPlainSrc, hdsOv, hdsDataOv);
	return !tileset->length || insert_records(idx, NULL, config, ovtable, info->metadata, tileset, buffer);
}

static int
convert_raster_dataset(int idx,
		       const char *filename_override,
		       GDALDatasetH hdsSrc,
		       bool owns_source,
		       bool allow_outdb,
		       RTLOADERCFG *config,
		       RASTERINFO *info,
		       RASTERINFO *refinfo,
		       bool *align_to_ref,
		       bool *has_tiles,
		       STRINGBUFFER *tileset,
		       STRINGBUFFER *buffer,
		       char **xmp_out)
{
	const char *display_name = filename_override ? filename_override : config->rt_file[idx];
	GDALRasterBandH hbandSrc;
	int nband = 0;
	uint32_t i = 0;
	int ntiles[2] = {1, 1};
	int _tile_size[2] = {0, 0};
	int src_offset[2] = {0, 0};
	int src_size[2] = {0, 0};
	int tile_origin[2] = {0, 0};
	int dim[2] = {0, 0};
	rt_tile_grid grid;
	int xtile = 0;
	int ytile = 0;
	int naturalx = 1;
	int naturaly = 1;
	double gt[6] = {0.};
	const char *pszProjectionRef = NULL;
	size_t tilesize = 0;

	rt_raster rast = NULL;
	uint32_t numbands = 0;
	rt_band band = NULL;
	char *hex;
	uint32_t hexlen = 0;

	if (xmp_out)
		*xmp_out = NULL;

	if (hdsSrc == NULL)
	{
		rterror(_("Could not open raster: %s"), display_name);
		return 0;
	}

	nband = GDALGetRasterCount(hdsSrc);
	if (!nband)
	{
		rterror(_("No bands found in raster: %s"), display_name);
		if (owns_source)
			GDALClose(hdsSrc);
		return 0;
	}

	/* check that bands specified are available */
	for (i = 0; i < config->nband_count; i++)
	{
		if (config->nband[i] > nband)
		{
			rterror(_("Band %d not found in raster: %s"), config->nband[i], display_name);
			if (owns_source)
				GDALClose(hdsSrc);
			return 0;
		}
	}

	if (xmp_out)
	{
		char **xmp_md = GDALGetMetadata(hdsSrc, "xml:XMP");
		if (xmp_md && xmp_md[0] && xmp_md[0][0] != '\0')
			*xmp_out = strdup(xmp_md[0]);
	}

	/* record srs */
	pszProjectionRef = GDALGetProjectionRef(hdsSrc);
	if (pszProjectionRef != NULL && pszProjectionRef[0] != '\0')
	{
		info->srs = rtalloc(sizeof(char) * (strlen(pszProjectionRef) + 1));
		if (info->srs == NULL)
		{
			rterror(_("Could not allocate memory for storing SRS"));
			if (owns_source)
				GDALClose(hdsSrc);
			return 0;
		}
		strcpy(info->srs, pszProjectionRef);

		if (info->srid == SRID_UNKNOWN)
		{
			OGRSpatialReferenceH hSRS = OSRNewSpatialReference(NULL);
			if (OSRSetFromUserInput(hSRS, pszProjectionRef) == OGRERR_NONE)
			{
				const char *pszAuthorityName = OSRGetAuthorityName(hSRS, NULL);
				const char *pszAuthorityCode = OSRGetAuthorityCode(hSRS, NULL);
				if (pszAuthorityName != NULL && strcmp(pszAuthorityName, "EPSG") == 0 &&
				    pszAuthorityCode != NULL)
				{
					info->srid = atoi(pszAuthorityCode);
				}
			}
			OSRDestroySpatialReference(hSRS);
		}
	}

	if (info->srid == SRID_UNKNOWN && config->out_srid != SRID_UNKNOWN)
	{
		rterror(_("could not determine source srid, cannot transform to target srid %d"), config->out_srid);
		if (owns_source)
			GDALClose(hdsSrc);
		return 0;
	}

	/* record geotransform matrix */
	if (GDALGetGeoTransform(hdsSrc, info->gt) != CE_None)
	{
		rtinfo(_("Using default geotransform matrix (0, 1, 0, 0, 0, -1) for raster: %s"), display_name);
		info->gt[0] = 0;
		info->gt[1] = 1;
		info->gt[2] = 0;
		info->gt[3] = 0;
		info->gt[4] = 0;
		info->gt[5] = -1;
	}
	/* Check alignment before tiles can be streamed to stdout. */
	if (refinfo && !rastinfo_same_alignment(info, refinfo, align_to_ref))
	{
		if (owns_source)
			GDALClose(hdsSrc);
		return 0;
	}
	memcpy(gt, info->gt, sizeof(double) * 6);

	/* record # of bands */
	/* user-specified bands */
	if (config->nband_count > 0)
	{
		info->nband_count = config->nband_count;
		info->nband = rtalloc(sizeof(int) * info->nband_count);
		if (info->nband == NULL)
		{
			rterror(_("Could not allocate memory for storing band indices"));
			if (owns_source)
				GDALClose(hdsSrc);
			return 0;
		}
		memcpy(info->nband, config->nband, sizeof(int) * info->nband_count);
	}
	/* all bands */
	else
	{
		info->nband_count = nband;
		info->nband = rtalloc(sizeof(int) * info->nband_count);
		if (info->nband == NULL)
		{
			rterror(_("Could not allocate memory for storing band indices"));
			if (owns_source)
				GDALClose(hdsSrc);
			return 0;
		}
		for (i = 0; i < info->nband_count; i++)
			info->nband[i] = i + 1;
	}

	/* initialize parameters dependent on nband */
	info->gdalbandtype = rtalloc(sizeof(GDALDataType) * info->nband_count);
	if (info->gdalbandtype == NULL)
	{
		rterror(_("Could not allocate memory for storing GDAL data type"));
		if (owns_source)
			GDALClose(hdsSrc);
		return 0;
	}
	info->bandtype = rtalloc(sizeof(rt_pixtype) * info->nband_count);
	if (info->bandtype == NULL)
	{
		rterror(_("Could not allocate memory for storing pixel type"));
		if (owns_source)
			GDALClose(hdsSrc);
		return 0;
	}
	info->hasnodata = rtalloc(sizeof(*info->hasnodata) * info->nband_count);
	if (info->hasnodata == NULL)
	{
		rterror(_("Could not allocate memory for storing hasnodata flag"));
		if (owns_source)
			GDALClose(hdsSrc);
		return 0;
	}
	info->nodataval = rtalloc(sizeof(double) * info->nband_count);
	if (info->nodataval == NULL)
	{
		rterror(_("Could not allocate memory for storing nodata value"));
		if (owns_source)
			GDALClose(hdsSrc);
		return 0;
	}
	memset(info->gdalbandtype, GDT_Unknown, sizeof(GDALDataType) * info->nband_count);
	memset(info->bandtype, PT_END, sizeof(rt_pixtype) * info->nband_count);
	memset(info->hasnodata, 0, sizeof(*info->hasnodata) * info->nband_count);
	memset(info->nodataval, 0, sizeof(double) * info->nband_count);

	/* dimensions of raster */
	info->dim[0] = GDALGetRasterXSize(hdsSrc);
	info->dim[1] = GDALGetRasterYSize(hdsSrc);

	tilesize = 0;

	/* go through bands for attributes */
	for (i = 0; i < info->nband_count; i++)
	{
		int hasnodata;

		hbandSrc = GDALGetRasterBand(hdsSrc, info->nband[i]);

		/* datatype */
		info->gdalbandtype[i] = GDALGetRasterDataType(hbandSrc);

		/* complex data type? */
		if (GDALDataTypeIsComplex(info->gdalbandtype[i]))
		{
			rterror(
			    _("The pixel type of band %d is a complex data type.  PostGIS raster does not support complex data types"),
			    i + 1);
			if (owns_source)
				GDALClose(hdsSrc);
			return 0;
		}
		GDALGetBlockSize(hbandSrc, &naturalx, &naturaly);

		/* convert data type to that of postgis raster */
		info->bandtype[i] = config->pixtype == PT_END ? rt_util_gdal_datatype_to_pixtype(info->gdalbandtype[i])
							      : config->pixtype;

		/* hasnodata and nodataval */
		info->nodataval[i] = GDALGetRasterNoDataValue(hbandSrc, &hasnodata);
		info->hasnodata[i] = hasnodata != 0;
		if (!info->hasnodata[i])
		{
			/* does NOT have nodata value, but user-specified */
			if (config->hasnodata)
			{
				info->hasnodata[i] = true;
				info->nodataval[i] = config->nodataval;
			}
			else
				info->nodataval[i] = 0;
		}

		/* update estimated byte size of 1 pixel */
		{
			int pixbytes = rt_pixtype_size_for(__func__, info->bandtype[i]);
			if (pixbytes < 1)
			{
				if (owns_source)
					GDALClose(hdsSrc);
				return 0;
			}
			if (!rt_util_size_add(&tilesize, rt_util_size_from_signed(pixbytes), SIZE_MAX))
			{
				rterror(_("Combined pixel size is too large"));
				if (owns_source)
					GDALClose(hdsSrc);
				return 0;
			}
		}
	}

	/* tile size is "auto" */
	if (config->tile_size[0] == -1 && config->tile_size[1] == -1)
	{
		calc_tile_size((naturalx > 1) ? (uint32_t)naturalx : info->dim[0],
			       (naturaly > 1) ? (uint32_t)naturaly : info->dim[1],
			       &(config->tile_size[0]),
			       &(config->tile_size[1]));

		rtinfo(_("Using computed tile size: %dx%d"), config->tile_size[0], config->tile_size[1]);
	}

	/* decide on tile size */
	if (!config->tile_size[0])
		info->tile_size[0] = info->dim[0];
	else
		info->tile_size[0] = config->tile_size[0];
	if (!config->tile_size[1])
		info->tile_size[1] = info->dim[1];
	else
		info->tile_size[1] = config->tile_size[1];
	if (info->tile_size[0] < 1 || info->tile_size[1] < 1)
	{
		rterror(_("Invalid tile size: %dx%d"), info->tile_size[0], info->tile_size[1]);
		if (owns_source)
			GDALClose(hdsSrc);
		return 0;
	}

	dim[0] = (int)info->dim[0];
	dim[1] = (int)info->dim[1];
	if ((config->tile_origin_set && !rt_tile_origin_cell(info->gt, config->tile_origin, info->tile_origin_cell)) ||
	    !rt_tile_grid_init(&grid, info->tile_origin_cell, dim, info->tile_size) ||
	    !check_tile_padding_nodata(config, info, &grid, dim))
	{
		if (owns_source)
			GDALClose(hdsSrc);
		return 0;
	}
	ntiles[0] = grid.count[0];
	ntiles[1] = grid.count[1];

	/* estimate size of 1 tile */
	/* Reserve 10% for tile overhead. Divide the limit in a wider type. */
	if (!rt_util_size_mul(tilesize, rt_util_size_from_signed(info->tile_size[0]), &tilesize) ||
	    !rt_util_size_mul(tilesize, rt_util_size_from_signed(info->tile_size[1]), &tilesize) ||
	    tilesize > (UINT64_C(10) * MAXTILESIZE) / 11)
		rtwarn(_("The size of each output tile may exceed 1 GB. Use -t to specify a reasonable tile size"));

	/* out-db raster */
	if (allow_outdb && config->outdb)
	{
		if (owns_source)
			GDALClose(hdsSrc);

		/* each tile is a raster */
		for (ytile = 0; ytile < ntiles[1]; ytile++)
		{
			for (xtile = 0; xtile < ntiles[0]; xtile++)
			{
				int tile_is_nodata = !config->skip_nodataval_check;

				rt_tile_grid_window(&grid,
						    (int[2]){xtile, ytile},
						    dim,
						    config->pad_tile,
						    true,
						    tile_origin,
						    src_offset,
						    src_size,
						    _tile_size);

				/* compute tile's upper-left corner */
				GDALApplyGeoTransform(info->gt, tile_origin[0], tile_origin[1], &(gt[0]), &(gt[3]));

				/* create raster object */
				rast = rt_raster_new(_tile_size[0], _tile_size[1]);
				if (rast == NULL)
				{
					rterror(_("Could not create raster"));
					return 0;
				}

				/* set raster attributes */
				rt_raster_set_srid(rast, info->srid);
				rt_raster_set_geotransform_matrix(rast, gt);

				/* add bands */
				for (i = 0; i < info->nband_count; i++)
				{
					band = rt_band_new_offline(_tile_size[0],
								   _tile_size[1],
								   info->bandtype[i],
								   info->hasnodata[i],
								   info->nodataval[i],
								   info->nband[i] - 1,
								   config->rt_file[idx]);
					if (band == NULL)
					{
						rterror(_("Could not create offline band"));
						raster_destroy(rast);
						return 0;
					}

					/* add band to raster */
					if (rt_raster_add_band(rast, band, rt_raster_get_num_bands(rast)) == -1)
					{
						rterror(_("Could not add offlineband to raster"));
						rt_band_destroy(band);
						raster_destroy(rast);
						return 0;
					}

					/* inspect each band of raster where band is NODATA */
					if (!config->skip_nodataval_check)
						tile_is_nodata = tile_is_nodata && rt_band_check_is_nodata(band);
				}

				/* convert rt_raster to hexwkb */
				hex = tile_is_nodata ? NULL : rt_raster_to_hexwkb(rast, FALSE, &hexlen);
				raster_destroy(rast);

				if (!hex && !tile_is_nodata)
				{
					rterror(_("Could not convert PostGIS raster to hex WKB"));
					return 0;
				}

				/* add hexwkb to tileset */
				if (hex)
				{
					if (!append_stringbuffer(tileset, hex))
					{
						rtdealloc(hex);
						return 0;
					}
					*has_tiles = true;
				}

				/* flush if tileset gets too big */
				if (tileset->length >= config->max_tiles_per_copy)
				{
					if (!write_base_tiles(idx, filename_override, config, info->metadata, tileset, buffer))
					{
						rterror(_("Could not write raster tile statements"));
						return 0;
					}

					rtdealloc_stringbuffer(tileset, 0);
				}
			}
		}
	}
	/* in-db raster */
	else
	{
		if (ntiles[0] > 1)
			raise_block_cache(hdsSrc, info, info->tile_size[0], info->tile_size[1]);

		for (ytile = 0; ytile < ntiles[1]; ytile++)
		{

			for (xtile = 0; xtile < ntiles[0]; xtile++)
			{
				int tile_is_nodata = !config->skip_nodataval_check;

				rt_tile_grid_window(&grid,
						    (int[2]){xtile, ytile},
						    dim,
						    config->pad_tile || config->tile_origin_set,
						    true,
						    tile_origin,
						    src_offset,
						    src_size,
						    _tile_size);

				/* compute tile's upper-left corner */
				GDALApplyGeoTransform(info->gt, tile_origin[0], tile_origin[1], &(gt[0]), &(gt[3]));

				rast = read_raster_tile(hdsSrc,
							NULL,
							info,
							_tile_size,
							tile_origin,
							src_offset,
							src_size,
							info->nband,
							config->pixtype != PT_END,
							gt);

				if (!rast)
				{
					rterror(_("Could not read raster tile"));
					if (owns_source)
						GDALClose(hdsSrc);
					return 0;
				}

				/* inspect each band of raster where band is NODATA */
				numbands = rt_raster_get_num_bands(rast);
				for (i = 0; i < numbands; i++)
				{
					band = rt_raster_get_band(rast, i);
					if (band != NULL && !config->skip_nodataval_check)
						tile_is_nodata = tile_is_nodata && rt_band_check_is_nodata(band);
				}

				/* convert rt_raster to hexwkb */
				hex = tile_is_nodata ? NULL : rt_raster_to_hexwkb(rast, FALSE, &hexlen);
				raster_destroy(rast);

				if (!hex && !tile_is_nodata)
				{
					rterror(_("Could not convert PostGIS raster to hex WKB"));
					if (owns_source)
						GDALClose(hdsSrc);
					return 0;
				}

				/* add hexwkb to tileset */
				if (hex)
				{
					if (!append_stringbuffer(tileset, hex))
					{
						rtdealloc(hex);
						if (owns_source)
							GDALClose(hdsSrc);
						return 0;
					}
					*has_tiles = true;
				}

				/* flush if tileset gets too big */
				if (tileset->length >= config->max_tiles_per_copy)
				{
					if (!write_base_tiles(idx, filename_override, config, info->metadata, tileset, buffer))
					{
						rterror(_("Could not write raster tile statements"));
						if (owns_source)
							GDALClose(hdsSrc);
						return 0;
					}

					rtdealloc_stringbuffer(tileset, 0);
				}
			}
		}

		if (owns_source)
			GDALClose(hdsSrc);
	}

	return !tileset->length || write_base_tiles(idx, filename_override, config, info->metadata, tileset, buffer);
}

static int
convert_raster(int idx,
	       RTLOADERCFG *config,
	       RASTERINFO *info,
	       RASTERINFO *refinfo,
	       bool *align_to_ref,
	       bool *has_tiles,
	       STRINGBUFFER *tileset,
	       STRINGBUFFER *buffer,
	       char **xmp_out)
{
	GDALDatasetH hdsSrc;
	info->srid = config->warp ? config->out_srid : config->srid;
	hdsSrc = open_input_raster(config, idx, &info->metadata);
	if (hdsSrc == NULL)
	{
		rterror(_("Could not open raster: %s"), config->rt_file[idx]);
		return 0;
	}
	return convert_raster_dataset(
	    idx, NULL, hdsSrc, true, true, config, info, refinfo, align_to_ref, has_tiles, tileset, buffer, xmp_out);
}

typedef struct video_frame_cb_ctx {
	int idx;
	RTLOADERCFG *config;
	RASTERINFO *refinfo;
	bool *have_ref;
	bool *base_has_tiles;
	STRINGBUFFER *buffer;
} video_frame_cb_ctx;

static int
emit_video_frame_cb(GDALDatasetH hds_mem, int frame_index, void *userdata)
{
	video_frame_cb_ctx *ctx = (video_frame_cb_ctx *)userdata;
	char frame_name[4128];
	RASTERINFO frame_info;
	STRINGBUFFER tileset;
	bool align_to_ref = false;

	if (!rtloader_video_format_frame_name(
		ctx->config->rt_filename[ctx->idx], frame_index, frame_name, sizeof(frame_name)))
	{
		rterror(_("Frame filename exceeds maximum length for: %s"), ctx->config->rt_filename[ctx->idx]);
		return 0;
	}

	init_rastinfo(&frame_info);
	frame_info.srid = ctx->config->srid;
	init_stringbuffer(&tileset);

	if (ctx->config->metadata_column_name)
	{
		frame_info.metadata = gdal_metadata_field(hds_mem, ctx->config->copy_statements);
		if (!frame_info.metadata)
			return 0;
	}

	/* convert_raster_dataset flushes the final partial batch with frame_info.metadata. */
	if (!convert_raster_dataset(ctx->idx,
				    frame_name,
				    hds_mem,
				    false,
				    false,
				    ctx->config,
				    &frame_info,
				    *ctx->have_ref ? ctx->refinfo : NULL,
				    &align_to_ref,
				    ctx->base_has_tiles,
				    &tileset,
				    ctx->buffer,
				    NULL))
	{
		rtdealloc_rastinfo(&frame_info);
		rtdealloc_stringbuffer(&tileset, 0);
		return 0;
	}

	rtdealloc_stringbuffer(&tileset, 0);
	flush_stringbuffer(ctx->buffer);

	if (!*ctx->have_ref)
	{
		/* Transfer the reference grid and bands. Frame metadata is no longer needed. */
		*ctx->refinfo = frame_info;
		if (ctx->refinfo->metadata)
		{
			rtdealloc(ctx->refinfo->metadata);
			ctx->refinfo->metadata = NULL;
		}
		init_rastinfo(&frame_info);
		*ctx->have_ref = true;
	}
	else
	{
		diff_rastinfo(&frame_info, ctx->refinfo, align_to_ref);
	}

	rtdealloc_rastinfo(&frame_info);
	return 1;
}

static int
process_rasters(RTLOADERCFG *config, STRINGBUFFER *buffer)
{
	uint32_t i = 0;
	/* Remember tiles across files and COPY batches. A file can contribute
	 * to only some levels, and NODATA checks can omit every base tile. */
	bool base_has_tiles = false;
	bool overview_has_tiles[MAXOVFACTOR + 1] = {false};
	bool new_tables;

	assert(config != NULL);
	assert(config->table != NULL);
	assert(config->raster_column != NULL);

	if (config->transaction)
	{
		char *sql = strdup("BEGIN;");
		if (!sql || !append_sql_to_buffer(buffer, sql))
		{
			free(sql);
			rterror(_("Could not add BEGIN statement to string buffer"));
			return 0;
		}
	}

	if (config->append_band)
	{
		/* Keep matches unique through the transaction, including concurrent inserts. */
		char *sql = rtloader_alloc_sprintf("LOCK TABLE %s%s IN SHARE ROW EXCLUSIVE MODE;",
						   config->schema ? config->schema : "",
						   config->table);
		if (!sql || !append_sql_to_buffer(buffer, sql))
		{
			if (sql)
				rtdealloc(sql);
			return 0;
		}
		/* Row security must not silently hide a potential match. */
		sql = strdup("SET LOCAL row_security = off;");
		if (!sql || !append_sql_to_buffer(buffer, sql))
		{
			free(sql);
			return 0;
		}
	}

	/* drop table */
	if (config->plan.drop_table)
	{
		if (!drop_table(config->schema, config->table, buffer))
		{
			rterror(_("Could not add DROP TABLE statement to string buffer"));
			return 0;
		}

		if (config->overview_count)
		{
			for (i = 0; i < config->overview_count; i++)
			{
				if (!drop_table(config->schema, config->overview_table[i], buffer))
				{
					rterror(_("Could not add an overview's DROP TABLE statement to string buffer"));
					return 0;
				}
			}
		}
	}

	if (config->plan.create_table != LOADER_CREATE_NONE)
	{
		for (i = 0; i <= config->overview_count; i++)
		{
			const char *table = i ? config->overview_table[i - 1] : config->table;
			if (!create_table(config, table, buffer))
			{
				rterror(_("Could not create table %s"), table);
				return 0;
			}
		}
	}

	if (config->plan.load_data)
	{
		RASTERINFO refinfo;
		bool have_ref = false;
		rtloader_video_options motion_opts;
		rtloader_video_options standalone_opts;
		init_rastinfo(&refinfo);

		motion_opts.max_frames = config->motion_frame_limit;
		motion_opts.fps = config->video_fps;
		standalone_opts.max_frames = config->standalone_frame_limit;
		standalone_opts.fps = config->video_fps;

		/* process each raster or video input */
		for (i = 0; i < config->rt_file_count; i++)
		{
			GDALDriverH drv = GDALIdentifyDriver(config->rt_file[i], NULL);
			video_frame_cb_ctx cb_ctx;

			fprintf(stderr, _("Processing %u/%u: %s\n"), i + 1, config->rt_file_count, config->rt_file[i]);

			cb_ctx.idx = (int)i;
			cb_ctx.config = config;
			cb_ctx.refinfo = &refinfo;
			cb_ctx.have_ref = &have_ref;
			cb_ctx.base_has_tiles = &base_has_tiles;
			cb_ctx.buffer = buffer;

			if (drv != NULL)
			{
				RASTERINFO rastinfo;
				STRINGBUFFER tileset;
				bool align_to_ref = false;
				char *xmp = NULL;
				GDALDatasetH shared_src = NULL;
				int converted = 0;

				init_rastinfo(&rastinfo);
				init_stringbuffer(&tileset);

				/* Reuse the decoded MEM dataset across overviews so POCS/HDR
				 * decoding runs once per input instead of once per overview. */
				if (should_reuse_decoded_source(config, i))
				{
					rastinfo.srid = config->warp ? config->out_srid : config->srid;
					shared_src = open_input_raster(config, i, &rastinfo.metadata);
					if (shared_src != NULL)
						converted = convert_raster_dataset(i,
										   NULL,
										   shared_src,
										   false,
										   true,
										   config,
										   &rastinfo,
										   have_ref ? &refinfo : NULL,
										   &align_to_ref,
										   &base_has_tiles,
										   &tileset,
										   buffer,
										   config->motion_frames ? &xmp : NULL);
					else
						rterror(_("Could not open raster: %s"), config->rt_file[i]);
				}
				else
				{
					converted = convert_raster(i,
								   config,
								   &rastinfo,
								   have_ref ? &refinfo : NULL,
								   &align_to_ref,
								   &base_has_tiles,
								   &tileset,
								   buffer,
								   config->motion_frames ? &xmp : NULL);
				}

				/* convert raster (flushes final partial batch with this source's metadata) */
				if (!converted)
				{
					rterror(_("Could not process raster: %s"), config->rt_file[i]);
					if (shared_src)
						GDALClose(shared_src);
					free(xmp);
					rtdealloc_rastinfo(&refinfo);
					rtdealloc_rastinfo(&rastinfo);
					rtdealloc_stringbuffer(&tileset, 0);
					return 0;
				}

				rtdealloc_stringbuffer(&tileset, 0);

				/* flush buffer after every raster */
				flush_stringbuffer(buffer);

				/* overviews (reuse base tiles' metadata) */
				if (config->overview_count)
				{
					for (uint32_t j = 0; j < config->overview_count; j++)
					{
						if (!build_overview(i,
								    config,
								    &rastinfo,
								    &refinfo,
								    align_to_ref,
								    j,
								    shared_src,
								    &overview_has_tiles[config->overview[j]],
								    &tileset,
								    buffer))
						{
							rterror(
							    _("Could not create overview of factor %d for raster %s"),
							    config->overview[j],
							    config->rt_file[i]);
							if (shared_src)
								GDALClose(shared_src);
							free(xmp);
							rtdealloc_rastinfo(&refinfo);
							rtdealloc_rastinfo(&rastinfo);
							rtdealloc_stringbuffer(&tileset, 0);
							return 0;
						}

						rtdealloc_stringbuffer(&tileset, 0);

						/* flush buffer after every raster */
						flush_stringbuffer(buffer);
					}
				}

				if (shared_src)
					GDALClose(shared_src);

				if (!have_ref)
				{
					if (config->rt_file_count > 1 || config->motion_frames)
					{
						/* Transfer the reference grid and bands. The source's JSON
						 * can be large and is no longer needed after its last tile. */
						refinfo = rastinfo;
						if (refinfo.metadata)
						{
							rtdealloc(refinfo.metadata);
							refinfo.metadata = NULL;
						}
						init_rastinfo(&rastinfo);
						have_ref = true;
					}
				}
				else
				{
					diff_rastinfo(&rastinfo, &refinfo, align_to_ref);
				}

				rtdealloc_rastinfo(&rastinfo);

				if (config->motion_frames)
				{
					rtloader_video_source vsrc;
					int found = rtloader_video_detect_motion_source(config->rt_file[i], xmp, &vsrc);
					free(xmp);
					if (found)
					{
						int emitted = 0;
						if (config->overview_count)
							rtwarn(
							    _("Skipping overview generation for Motion Photo frames: %s"),
							    config->rt_file[i]);
						if (!rtloader_video_process_source(
							&vsrc, &motion_opts, emit_video_frame_cb, &cb_ctx, &emitted))
						{
							rterror(_("Could not extract motion frames from: %s"),
								config->rt_file[i]);
							rtdealloc_rastinfo(&refinfo);
							return 0;
						}
					}
					else
					{
						rtwarn(
						    _("No embedded Motion Photo or sibling Live Photo video found for: %s"),
						    config->rt_file[i]);
					}
				}
			}
			else
			{
				int emitted = 0;
				if (config->overview_count)
					rtwarn(_("Skipping overview generation for video input: %s"),
					       config->rt_file[i]);
				if (!rtloader_video_process_standalone(
					config->rt_file[i], &standalone_opts, emit_video_frame_cb, &cb_ctx, &emitted))
				{
					rterror(_("Could not process video: %s"), config->rt_file[i]);
					rtdealloc_rastinfo(&refinfo);
					return 0;
				}
			}
		}
		rtdealloc_rastinfo(&refinfo);
	}

	if (config->plan.create_index != LOADER_CREATE_NONE && !create_indexes(config, buffer))
		return 0;

	new_tables = config->plan.create_table == LOADER_CREATE_ALWAYS;
	if (config->plan.add_constraints)
	{
		/* Without -l, retain the usual base-table constraint SQL. */
		const bool check_base = config->overview_count && !base_has_tiles;
		if ((!check_base || !new_tables) && !add_raster_constraints(config->schema,
									    config->table,
									    config->raster_column,
									    config->regular_blocking,
									    config->max_extent,
									    !config->transaction,
									    check_base,
									    buffer))
		{
			rterror(_("Could not add AddRasterConstraints statement to string buffer"));
			return 0;
		}

		if (config->overview_count)
		{
			for (i = 0; i < config->overview_count; i++)
			{
				const bool check_table = !overview_has_tiles[config->overview[i]];
				if (check_table && new_tables)
					continue;
				if (!add_raster_constraints(config->schema,
							    config->overview_table[i],
							    config->raster_column,
							    config->regular_blocking,
							    config->max_extent,
							    !config->transaction,
							    check_table,
							    buffer))
				{
					rterror(_(
					    "Could not add an overview's AddRasterConstraints statement to string buffer"));
					return 0;
				}
			}
		}
	}

	/* overview constraint is automatically added */
	if (config->overview_count)
	{
		for (i = 0; i < config->overview_count; i++)
		{
			const bool check_table = !overview_has_tiles[config->overview[i]];
			if (check_table && new_tables)
				continue;
			if (!add_overview_constraints(config->schema,
						      config->overview_table[i],
						      config->raster_column,
						      config->schema,
						      config->table,
						      config->raster_column,
						      config->overview[i],
						      check_table,
						      buffer))
			{
				rterror(
				    _("Could not add an overview's AddOverviewConstraints statement to string buffer"));
				return 0;
			}
		}
	}

	if (config->transaction)
	{
		char *sql = strdup("END;");
		if (!sql || !append_sql_to_buffer(buffer, sql))
		{
			free(sql);
			rterror(_("Could not add END statement to string buffer"));
			return 0;
		}
	}

	/* maintenance */
	if (config->plan.vacuum)
	{
		if (!vacuum_table(config->schema, config->table, config->plan.analyze, buffer))
		{
			rterror(_("Could not add VACUUM statement to string buffer"));
			return 0;
		}

		if (config->overview_count)
		{
			for (i = 0; i < config->overview_count; i++)
			{
				if (!vacuum_table(
					config->schema, config->overview_table[i], config->plan.analyze, buffer))
				{
					rterror(_("Could not add an overview's VACUUM statement to string buffer"));
					return 0;
				}
			}
		}
	}
	else if (config->plan.analyze)
	{
		if (!analyze_table(config->schema, config->table, buffer))
		{
			rterror(_("Could not add ANALYZE statement to string buffer"));
			return 0;
		}

		if (config->overview_count)
		{
			for (i = 0; i < config->overview_count; i++)
			{
				if (!analyze_table(config->schema, config->overview_table[i], buffer))
				{
					rterror(_("Could not add an overview's ANALYZE statement to string buffer"));
					return 0;
				}
			}
		}
	}

	return 1;
}

int
main(int argc, char **argv)
{
	RTLOADERCFG *config = NULL;
	bool overview_resampling_set = false;
	int frames_limit = 0;
	int motion_limit = 0;
	STRINGBUFFER *buffer = NULL;
	uint32_t i = 0;
	uint32_t j = 0;
	char **elements = NULL;
	uint32_t n = 0;
	GDALDriverH drv = NULL;
	int argit = 0;

	rt_init_allocators();

#ifdef USE_NLS
	setlocale(LC_ALL, "");
	bindtextdomain(PACKAGE, LOCALEDIR);
	textdomain(PACKAGE);
#endif

	/* no args, show usage */
	if (argc == 1)
	{
		usage();
		exit(0);
	}

	/* initialize config */
	config = rtalloc(sizeof(RTLOADERCFG));
	if (config == NULL)
	{
		rterror(_("Could not allocate memory for loader configuration"));
		exit(1);
	}
	init_config(config);

	/****************************************************************************
	 * parse arguments
	 ****************************************************************************/

	for (argit = 1; argit < argc; argit++)
	{
		char *optarg;
		if (!argv[argit])
			continue;
		/* srid */

		if (option_matches(argv[argit], "-s", "--srid") &&
		    (optarg = option_value(argc, argv, &argit, "--srid")) != NULL)
		{
			char *end;
			long source;
			long target = SRID_UNKNOWN;
			bool valid;

			errno = 0;
			source = strtol(optarg, &end, 10);
			valid = errno != ERANGE && end != optarg && (*end == '\0' || *end == ':') &&
				source >= INT32_MIN && source <= INT32_MAX;
			if (valid && *end == ':')
			{
				const char *target_arg = end + 1;
				target = strtol(target_arg, &end, 10);
				valid = errno != ERANGE && end != target_arg && *end == '\0' && target >= INT_MIN &&
					target <= INT_MAX;
			}
			if (!valid)
			{
				rterror(_("Invalid SRID: %s"), optarg);
				exit_config_error(config);
			}
			config->srid = (int32_t)source;
			config->out_srid = (int)target;
		}
		else if (CSEQUAL(argv[argit], "--warp"))
		{
			config->warp = true;
		}
		else if (CSEQUAL(argv[argit], "--target-aligned-pixels"))
		{
			config->target_aligned_pixels = true;
		}
		else if (option_matches(argv[argit], NULL, "--resolution"))
		{
			optarg = option_value(argc, argv, &argit, "--resolution");
			if (!optarg)
			{
				rterror(_("--resolution requires xres,yres"));
				exit_config_error(config);
			}
			if (!rtloader_parse_xy(optarg, ",", config->warp_resolution, "--resolution"))
				exit_config_error(config);
			if (config->warp_resolution[0] <= 0 || config->warp_resolution[1] <= 0)
			{
				rterror(_("--resolution requires two positive resolutions"));
				exit_config_error(config);
			}
		}
		/* band index */
		else if (option_matches(argv[argit], "-b", "--band") &&
			 (optarg = option_value(argc, argv, &argit, "--band")) != NULL)
		{
			elements = strsplit(optarg, ",", &n);
			if (n < 1)
			{
				rterror(_("Could not process -b"));
				exit_config_error(config);
			}

			config->nband_count = 0;
			for (j = 0; j < n; j++)
			{
				char *t = trim(elements[j]);
				char **minmax = NULL;
				int *range = NULL;
				uint32_t p = 0;
				uint32_t l = 0;
				int m = 0;
				uint32_t o = 0;

				/* is t a range? */
				minmax = strsplit(t, "-", &o);
				if (o == 2)
				{
					if (!array_range(atoi(minmax[0]), atoi(minmax[1]), 1, &range, &p))
					{
						rterror(_("Could not allocate memory for storing band indices"));
						for (l = 0; l < o; l++)
							rtdealloc(minmax[l]);
						rtdealloc(minmax);
						for (j = 0; j < n; j++)
							rtdealloc(elements[j]);
						rtdealloc(elements);
						rtdealloc(t);
						exit_config_error(config);
					}
				}
				else
				{
					p = 1;
					range = rtalloc(sizeof(int));
					if (range == NULL)
					{
						rterror(_("Could not allocate memory for storing band indices"));
						for (l = 0; l < o; l++)
							rtdealloc(minmax[l]);
						rtdealloc(minmax);
						for (j = 0; j < n; j++)
							rtdealloc(elements[j]);
						rtdealloc(elements);
						rtdealloc(t);
						exit_config_error(config);
					}
					*range = atoi(t);
				}

				m = config->nband_count;
				config->nband_count += p;
				config->nband = rtrealloc(config->nband, sizeof(int) * config->nband_count);
				if (config->nband == NULL)
				{
					rterror(_("Could not allocate memory for storing band indices"));
					rtdealloc(range);
					for (l = 0; l < o; l++)
						rtdealloc(minmax[l]);
					rtdealloc(minmax);
					for (j = 0; j < n; j++)
						rtdealloc(elements[j]);
					rtdealloc(elements);
					rtdealloc(t);
					exit_config_error(config);
				}

				for (l = 0; l < p; l++, m++)
					config->nband[m] = range[l];

				rtdealloc(range);

				for (l = 0; l < o; l++)
					rtdealloc(minmax[l]);
				rtdealloc(minmax);

				rtdealloc(t);
				rtdealloc(elements[j]);
			}
			rtdealloc(elements);
			elements = NULL;
			n = 0;

			for (j = 0; j < config->nband_count; j++)
			{
				if (config->nband[j] < 1)
				{
					rterror(_("Band index %d must be greater than 0"), config->nband[j]);
					exit_config_error(config);
				}
			}
		}
		/* output pixel type */
		else if (option_matches(argv[argit], "-B", "--pixel-type"))
		{
			optarg = option_value(argc, argv, &argit, "--pixel-type");
			if (!optarg || !*optarg)
			{
				rterror(_("-B/--pixel-type requires a value"));
				exit_config_error(config);
			}
			config->pixtype = rt_pixtype_index_from_name(optarg);
			if (config->pixtype == PT_END)
			{
				rterror(_("Invalid pixel type: %s"), optarg);
				exit_config_error(config);
			}
		}
		/* tile size */
		else if (option_matches(argv[argit], "-t", "--tile-size") &&
			 (optarg = option_value(argc, argv, &argit, "--tile-size")) != NULL)
		{
			if (CSEQUAL(optarg, "auto"))
			{
				config->tile_size[0] = -1;
				config->tile_size[1] = -1;
			}
			else
			{
				elements = strsplit(optarg, "x", &n);
				if (n != 2)
				{
					rterror(_("Could not process -t"));
					exit_config_error(config);
				}

				for (j = 0; j < n; j++)
				{
					char *t = trim(elements[j]);
					config->tile_size[j] = atoi(t);
					rtdealloc(t);
					rtdealloc(elements[j]);
				}
				rtdealloc(elements);
				elements = NULL;
				n = 0;

				for (j = 0; j < 2; j++)
				{
					if (config->tile_size[j] < 1)
					{
						rterror(_("Tile size must be greater than 0x0"));
						exit_config_error(config);
					}
				}
			}
		}
		/* pad tiles */
		else if (CSEQUAL(argv[argit], "-P") || CSEQUAL(argv[argit], "--pad"))
		{
			config->pad_tile = 1;
		}
		/* tile origin */
		else if (option_matches(argv[argit], "-A", "--tile-origin"))
		{
			optarg = option_value(argc, argv, &argit, "--tile-origin");
			if (!optarg)
			{
				rterror(_("-A/--tile-origin requires a value"));
				exit_config_error(config);
			}
			if (!rtloader_parse_xy(optarg, "xX", config->tile_origin, "-A/--tile-origin"))
			{
				exit_config_error(config);
			}
			config->tile_origin_set = true;
		}
		/* out-of-db raster */
		else if (CSEQUAL(argv[argit], "-R") || CSEQUAL(argv[argit], "--register"))
		{
			config->outdb = 1;
		}
		/* drop table and recreate */
		else if (CSEQUAL(argv[argit], "-d"))
		{
			config->actions.mode = 'd';
			config->actions.mode_set = 1;
		}
		/* append to table */
		else if (CSEQUAL(argv[argit], "-a"))
		{
			config->actions.mode = 'a';
			config->actions.mode_set = 1;
		}
		else if (CSEQUAL(argv[argit], "--append-band"))
		{
			config->append_band = true;
		}
		/* create new table */
		else if (CSEQUAL(argv[argit], "-c"))
		{
			config->actions.mode = 'c';
			config->actions.mode_set = 1;
		}
		/* prepare only */
		else if (CSEQUAL(argv[argit], "-p"))
		{
			config->actions.mode = 'p';
			config->actions.mode_set = 1;
		}
		/* make creation statements idempotent */
		else if (CSEQUAL(argv[argit], "--if-not-exists"))
		{
			config->actions.if_not_exists = 1;
		}
		else if (CSEQUAL(argv[argit], "--drop-table"))
		{
			config->actions.drop_table = 1;
		}
		else if (CSEQUAL(argv[argit], "--create-table"))
		{
			if (!loader_action_set_create_mode(
				&config->actions.create_table, &config->actions.create_table_set, LOADER_CREATE_ALWAYS))
			{
				rterror(_("--create-table was specified with conflicting creation semantics"));
				exit_config_error(config);
			}
		}
		else if (CSEQUAL(argv[argit], "--load-data"))
		{
			config->actions.load_data = 1;
			config->actions.load_data_set = 1;
		}
		/* raster column name */
		else if (option_matches(argv[argit], "-f", "--raster-column") &&
			 (optarg = option_value(argc, argv, &argit, "--raster-column")) != NULL)
		{
			const size_t len = (strlen(optarg) + 1);
			config->raster_column = rtalloc(sizeof(char) * len);
			if (config->raster_column == NULL)
			{
				rterror(_("Could not allocate memory for storing raster column name"));
				exit_config_error(config);
			}
			strncpy(config->raster_column, optarg, len);
		}
		else if (option_matches(argv[argit], NULL, "--file-id"))
		{
			char *end;
			long id;

			optarg = option_value(argc, argv, &argit, "--file-id");
			errno = 0;
			id = optarg ? strtol(optarg, &end, 10) : 0;
			if (!optarg || end == optarg || *end || errno == ERANGE || id < INT32_MIN || id > INT32_MAX ||
			    config->file_id_enabled)
			{
				rterror(_("--file-id requires one 32-bit integer"));
				exit_config_error(config);
			}
			config->file_id_enabled = true;
			config->file_id_start = (int32_t)id;
		}
		/* filename column */
		else if (CSEQUAL(argv[argit], "-F") || CSEQUAL(argv[argit], "--filename"))
		{
			config->file_column = 1;
		}
		/* filename column name */
		else if (option_matches(argv[argit], "-n", "--filename-column") &&
			 (optarg = option_value(argc, argv, &argit, "--filename-column")) != NULL)
		{
			const size_t len = (strlen(optarg) + 1);
			config->file_column_name = rtalloc(sizeof(char) * len);
			if (config->file_column_name == NULL)
			{
				rterror(_("Could not allocate memory for storing filename column name"));
				exit_config_error(config);
			}
			strncpy(config->file_column_name, optarg, len);
			config->file_column = 1;
		}
		/* metadata column name */
		else if (option_matches(argv[argit], "-m", "--metadata-column"))
		{
			size_t len;
			char *name;

			optarg = option_value(argc, argv, &argit, "--metadata-column");
			if (!optarg || !*optarg)
			{
				rterror(_("-m/--metadata-column requires a non-empty column name"));
				exit_config_error(config);
			}
			len = strlen(optarg) + 1;
			name = rtalloc(len);
			if (!name)
			{
				rterror(_("Could not allocate memory for storing metadata column name"));
				exit_config_error(config);
			}
			memcpy(name, optarg, len);
			if (config->metadata_column_name)
				rtdealloc(config->metadata_column_name);
			config->metadata_column_name = name;
			config->no_metadata = false;
		}
		/* disable metadata column */
		else if (CSEQUAL(argv[argit], "--no-metadata"))
		{
			if (config->metadata_column_name)
			{
				rtdealloc(config->metadata_column_name);
				config->metadata_column_name = NULL;
			}
			config->no_metadata = true;
		}
		/* overview factors */
		else if (option_matches(argv[argit], "-l", "--overview-factor") &&
			 (optarg = option_value(argc, argv, &argit, "--overview-factor")) != NULL)
		{
			elements = strsplit(optarg, ",", &n);
			if (n < 1)
			{
				rterror(_("Could not process -l"));
				exit_config_error(config);
			}

			config->overview_count = n;
			config->overview = rtalloc(sizeof(int) * n);
			if (config->overview == NULL)
			{
				rterror(_("Could not allocate memory for storing overview factors"));
				exit_config_error(config);
			}
			for (j = 0; j < n; j++)
			{
				char *t = trim(elements[j]);
				config->overview[j] = atoi(t);
				rtdealloc(t);
				rtdealloc(elements[j]);
			}
			rtdealloc(elements);
			elements = NULL;
			n = 0;

			for (j = 0; j < (uint32_t)config->overview_count; j++)
			{
				if (config->overview[j] < MINOVFACTOR || config->overview[j] > MAXOVFACTOR)
				{
					rterror(_("Overview factor %d is not between %d and %d"),
						config->overview[j],
						MINOVFACTOR,
						MAXOVFACTOR);
					exit_config_error(config);
				}
				for (uint32_t k = 0; k < j; k++)
				{
					if (config->overview[k] == config->overview[j])
					{
						rterror(_("Duplicate overview factor %d"), config->overview[j]);
						exit_config_error(config);
					}
				}
			}
		}
		/* overview resampling algorithm */
		else if (option_matches(argv[argit], NULL, "--overview-resampling"))
		{
			bool requires_newer_gdal = false;

			optarg = option_value(argc, argv, &argit, "--overview-resampling");
			if (!optarg || !*optarg)
			{
				rterror(_("--overview-resampling requires an algorithm"));
				exit_config_error(config);
			}
			if (!parse_overview_resampling(optarg, &config->overview_resampling, &requires_newer_gdal))
			{
				if (requires_newer_gdal)
					rterror(
					    _("Overview resampling algorithm '%s' requires GDAL >= 3.5.0 (built against GDAL %s)"),
					    optarg,
					    GDAL_RELEASE_NAME);
				else
					rterror(_("Unsupported overview resampling algorithm: %s"), optarg);
				exit_config_error(config);
			}

			overview_resampling_set = true;
		}
		/* quote identifiers */
		else if (CSEQUAL(argv[argit], "-q") || CSEQUAL(argv[argit], "--quote"))
		{
			config->quoteident = 1;
		}
		/* create index */
		else if (CSEQUAL(argv[argit], "-I") || CSEQUAL(argv[argit], "--create-index"))
		{
			if (!loader_action_set_create_mode(
				&config->actions.create_index, &config->actions.create_index_set, LOADER_CREATE_ALWAYS))
			{
				rterror(_("--create-index was specified with conflicting creation semantics"));
				exit_config_error(config);
			}
		}
		/* maintenance */
		else if (CSEQUAL(argv[argit], "-M"))
		{
			config->actions.vacuum = 1;
			config->actions.analyze = 1;
		}
		else if (CSEQUAL(argv[argit], "--vacuum"))
		{
			config->actions.vacuum = 1;
		}
		else if (CSEQUAL(argv[argit], "--analyze"))
		{
			config->actions.analyze = 1;
		}
		/* set constraints */
		else if (CSEQUAL(argv[argit], "-C") || CSEQUAL(argv[argit], "--add-constraints"))
		{
			config->actions.add_constraints = 1;
		}
		/* disable extent constraint */
		else if (CSEQUAL(argv[argit], "-x") || CSEQUAL(argv[argit], "--no-extent"))
		{
			config->max_extent = 0;
		}
		/* enable regular_blocking */
		else if (CSEQUAL(argv[argit], "-r") || CSEQUAL(argv[argit], "--regular-blocking"))
		{
			config->regular_blocking = 1;
		}
		/* tablespace of new table */
		else if (option_matches(argv[argit], "-T", "--tablespace") &&
			 (optarg = option_value(argc, argv, &argit, "--tablespace")) != NULL)
		{
			const size_t len = (strlen(optarg) + 1);
			config->tablespace = rtalloc(len);
			if (config->tablespace == NULL)
			{
				rterror(_("Could not allocate memory for storing tablespace of new table"));
				exit_config_error(config);
			}
			strncpy(config->tablespace, optarg, len);
		}
		/* tablespace of new index */
		else if (option_matches(argv[argit], "-X", "--index-tablespace") &&
			 (optarg = option_value(argc, argv, &argit, "--index-tablespace")) != NULL)
		{
			const size_t len = (strlen(optarg) + 1);
			config->idx_tablespace = rtalloc(len);
			if (config->idx_tablespace == NULL)
			{
				rterror(_("Could not allocate memory for storing tablespace of new indices"));
				exit_config_error(config);
			}
			strncpy(config->idx_tablespace, optarg, len);
		}
		/* nodata value */
		else if (option_matches(argv[argit], "-N", "--nodata") &&
			 (optarg = option_value(argc, argv, &argit, "--nodata")) != NULL)
		{
			config->hasnodata = 1;
			config->nodataval = atof(optarg);
		}
		/* skip NODATA value check for bands */
		else if (CSEQUAL(argv[argit], "-k") || CSEQUAL(argv[argit], "--skip-nodata-check"))
		{
			config->skip_nodataval_check = 1;
		}
		/* endianness */
		else if (option_matches(argv[argit], "-E", "--endian") &&
			 (optarg = option_value(argc, argv, &argit, "--endian")) != NULL)
		{
			char *endptr = NULL;
			const long endian = strtol(optarg, &endptr, 10);
			if (*optarg == '\0' || *endptr != '\0' || (endian != 0 && endian != 1))
			{
				rterror(_(
				    "Endian value must be 0 (XDR) or 1 (NDR); only NDR output is supported at this time"));
				exit_config_error(config);
			}
		}
		/* version */
		else if (option_matches(argv[argit], "-V", "--wkb-version") &&
			 (optarg = option_value(argc, argv, &argit, "--wkb-version")) != NULL)
		{
			char *endptr = NULL;
			const long version = strtol(optarg, &endptr, 10);
			if (*optarg == '\0' || *endptr != '\0' || version != 0)
			{
				rterror(_("Only WKB version 0 is supported at this time"));
				exit_config_error(config);
			}
		}
		/* transaction */
		else if (CSEQUAL(argv[argit], "-e") || CSEQUAL(argv[argit], "--no-transaction"))
		{
			config->transaction = 0;
		}
		else if (CSEQUAL(argv[argit], "--transaction"))
		{
			rterror(_("--transaction is the default; omit -e/--no-transaction instead"));
			exit_config_error(config);
		}
		/* Ultra HDR / ISO 21496-1 / Apple HDR gain-map decoding */
		else if (CSEQUAL(argv[argit], "--hdr"))
		{
			config->hdr_mode = RT_HDR_32BF;
			config->hdr_explicit = 1;
			config->hdr_disabled = 0;
		}
		else if (CSEQUAL(argv[argit], "--hdr-raw"))
		{
			config->hdr_dequantize = 0;
			config->hdr_p3_convert = 0;
			if (!config->hdr_explicit)
			{
				config->hdr_mode = RT_HDR_32BF;
				config->hdr_explicit = 1;
				config->hdr_disabled = 0;
			}
		}
		else if (CSEQUAL(argv[argit], "--no-hdr"))
		{
			config->hdr_disabled = 1;
			config->hdr_explicit = 0;
			config->hdr_mode = RT_HDR_NONE;
		}
		else if (argv[argit] && strncmp(argv[argit], "--hdr=", strlen("--hdr=")) == 0)
		{
			const char *hdr_val = argv[argit] + strlen("--hdr=");
			if (CSEQUAL(hdr_val, "32BF"))
				config->hdr_mode = RT_HDR_32BF;
			else if (CSEQUAL(hdr_val, "16BUI"))
				config->hdr_mode = RT_HDR_16BUI;
			else
			{
				rterror(_("Invalid --hdr mode: %s (expected 32BF or 16BUI)"), hdr_val);
				exit_config_error(config);
			}
			config->hdr_explicit = 1;
			config->hdr_disabled = 0;
		}

		/* COPY statements */
		else if (option_matches(argv[argit], "-Y", "--copy"))
		{
			config->copy_statements = 1;
			if (strncmp(argv[argit], "--copy=", strlen("--copy=")) == 0)
			{
				char *endptr = NULL;
				const long max_tiles_per_copy = strtol(argv[argit] + strlen("--copy="), &endptr, 10);
				optarg = argv[argit] + strlen("--copy=");
				if (*optarg == '\0' || *endptr != '\0' || max_tiles_per_copy < 1)
				{
					rterror(_("--copy row limit must be greater than 0"));
					exit_config_error(config);
				}
				config->max_tiles_per_copy = (int)max_tiles_per_copy;
			}
			/* max tiles per copy */
			else if (argit < argc - 1)
			{
				optarg = argv[argit + 1];
				if (atoi(optarg) > 0)
				{
					config->max_tiles_per_copy = atoi(optarg);
					++argit;
				}
			}
		}

		/* Motion Photo / Live Photo frame extraction */
		else if (CSEQUAL(argv[argit], "--motion-frames"))
		{
			config->motion_frames = 1;
		}
		else if (argv[argit] && strncmp(argv[argit], "--motion-frames=", strlen("--motion-frames=")) == 0)
		{
			char *endptr = NULL;
			long val;
			optarg = argv[argit] + strlen("--motion-frames=");
			errno = 0;
			if (*optarg == '\0' || lw_ascii_isspace(*optarg))
			{
				rterror(_("--motion-frames requires a positive integer frame count"));
				exit_config_error(config);
			}
			val = strtol(optarg, &endptr, 10);
			if (endptr == optarg || *endptr != '\0' || errno == ERANGE || val < 1 || val > INT_MAX)
			{
				rterror(_("--motion-frames requires a positive integer frame count"));
				exit_config_error(config);
			}
			config->motion_frames = 1;
			config->motion_limit_set = 1;
			motion_limit = (int)val;
		}
		/* General frame count sampling for video and Motion Photos */
		else if (option_matches(argv[argit], NULL, "--frames"))
		{
			char *endptr = NULL;
			long val;
			optarg = option_value(argc, argv, &argit, "--frames");
			if (!optarg || *optarg == '\0' || lw_ascii_isspace(*optarg))
			{
				rterror(_("--frames requires a positive integer frame count"));
				exit_config_error(config);
			}
			errno = 0;
			val = strtol(optarg, &endptr, 10);
			if (endptr == optarg || *endptr != '\0' || errno == ERANGE || val < 1 || val > INT_MAX)
			{
				rterror(_("--frames requires a positive integer frame count"));
				exit_config_error(config);
			}
			config->frames_set = 1;
			frames_limit = (int)val;
		}
		/* Timestamp-interval sampling rate for video and Motion Photos */
		else if (option_matches(argv[argit], NULL, "--fps"))
		{
			double rate = 0.0;
			optarg = option_value(argc, argv, &argit, "--fps");
			if (!optarg || !rtloader_parse_coord(optarg, &rate) || rate <= 0.0)
			{
				rterror(_("--fps requires a positive finite frame rate"));
				exit_config_error(config);
			}
			config->video_fps = rate;
		}
		/* Optional DQT-constrained float DCT-POCS JPEG decode (default ON for in-db JPEGs) */
		else if (CSEQUAL(argv[argit], "--jpeg-pocs"))
		{
			config->jpeg_pocs = RT_JPEG_POCS_16BUI;
			config->jpeg_pocs_explicit = 1;
			config->jpeg_pocs_disabled = 0;
		}
		else if (argv[argit] && strncmp(argv[argit], "--jpeg-pocs=", strlen("--jpeg-pocs=")) == 0)
		{
			optarg = argv[argit] + strlen("--jpeg-pocs=");
			if (CSEQUAL(optarg, "16BUI"))
				config->jpeg_pocs = RT_JPEG_POCS_16BUI;
			else if (CSEQUAL(optarg, "32BF"))
				config->jpeg_pocs = RT_JPEG_POCS_32BF;
			else
			{
				rterror(_("--jpeg-pocs requires 16BUI or 32BF"));
				exit_config_error(config);
			}
			config->jpeg_pocs_explicit = 1;
			config->jpeg_pocs_disabled = 0;
		}
		else if (CSEQUAL(argv[argit], "--no-jpeg-pocs"))
		{
			config->jpeg_pocs = RT_JPEG_POCS_NONE;
			config->jpeg_pocs_explicit = 0;
			config->jpeg_pocs_disabled = 1;
		}
		/* fast loading preset */
		else if (CSEQUAL(argv[argit], "--fast"))
		{
			config->fast = true;
			config->hdr_disabled = 1;
			config->hdr_explicit = 0;
			config->hdr_mode = RT_HDR_NONE;
			config->hdr_dequantize = 0;
			config->hdr_p3_convert = 0;
			config->jpeg_pocs = RT_JPEG_POCS_NONE;
			config->jpeg_pocs_explicit = 0;
			config->jpeg_pocs_disabled = 1;
		}
		/* GDAL formats */
		else if (CSEQUAL(argv[argit], "-G") || CSEQUAL(argv[argit], "--gdal-formats"))
		{
			uint32_t drv_count = 0;
			rt_gdaldriver drv_set = rt_raster_gdal_drivers(&drv_count, 0);
			if (drv_set == NULL || !drv_count)
			{
				rterror(_("Could not get list of available GDAL raster formats"));
			}
			else
			{
				printf(_("Supported GDAL raster formats:\n"));
				for (j = 0; j < drv_count; j++)
				{
					printf(_("  %s\n"), drv_set[j].long_name);

					rtdealloc(drv_set[j].short_name);
					rtdealloc(drv_set[j].long_name);
					rtdealloc(drv_set[j].create_options);
				}
				rtdealloc(drv_set);
			}

			rtdealloc_config(config);
			exit(0);
		}
		/* help */
		else if (CSEQUAL(argv[argit], "-?") || CSEQUAL(argv[argit], "--help"))
		{
			usage();
			rtdealloc_config(config);
			exit(0);
		}
		else if (argv[argit])
		{
			size_t len;
			config->rt_file_count++;
			config->rt_file = (char **)rtrealloc(config->rt_file, sizeof(char *) * config->rt_file_count);
			if (config->rt_file == NULL)
			{
				config->rt_file_count = 0;
				rterror(_("Could not allocate memory for storing raster files"));
				exit_config_error(config);
			}

			len = strlen(argv[argit]) + 1;
			config->rt_file[config->rt_file_count - 1] = rtalloc(sizeof(char) * len);
			if (config->rt_file[config->rt_file_count - 1] == NULL)
			{
				rterror(_("Could not allocate memory for storing raster filename"));
				exit_config_error(config);
			}
			strncpy(config->rt_file[config->rt_file_count - 1], argv[argit], len);
		}
	}

	if (overview_resampling_set && config->overview_count == 0)
		rtwarn(_("--overview-resampling has no effect without -l/--overview-factor"));

	if (config->video_fps > 0.0 && (config->frames_set || config->motion_limit_set))
	{
		rterror(_("Invalid argument combination - cannot use --fps with --frames or --motion-frames=N"));
		exit_config_error(config);
	}
	if (config->frames_set && config->motion_limit_set && frames_limit != motion_limit)
	{
		rterror(_("Conflicting frame counts specified by --frames and --motion-frames"));
		exit_config_error(config);
	}
	if (config->frames_set)
	{
		config->motion_frame_limit = frames_limit;
		config->standalone_frame_limit = frames_limit;
	}
	else if (config->motion_limit_set)
	{
		config->motion_frame_limit = motion_limit;
	}

	if (!rtloader_video_have_ffmpeg() && (config->motion_frames || config->frames_set || config->video_fps > 0.0))
	{
		rterror(_("Video and --motion-frames support requires FFmpeg (rebuild with --with-ffmpeg)"));
		exit_config_error(config);
	}
	if (config->outdb && (config->motion_frames || config->frames_set || config->video_fps > 0.0))
	{
		rterror(_("Invalid argument combination - cannot use -R with video or --motion-frames"));
		exit_config_error(config);
	}
	if (config->warp && (config->motion_frames || config->frames_set || config->video_fps > 0.0))
	{
		rterror(_("Invalid argument combination - cannot use --warp with video or --motion-frames"));
		exit_config_error(config);
	}

	if (config->target_aligned_pixels && config->warp_resolution[0] == 0)
	{
		rterror(_("--target-aligned-pixels requires --resolution"));
		exit_config_error(config);
	}
	if (config->warp_resolution[0] > 0 && !config->warp)
	{
		rterror(_("--resolution requires --warp"));
		exit_config_error(config);
	}
	if (config->warp)
	{
		if (config->srid < 0 || config->out_srid <= 0)
		{
			rterror(_("--warp requires -s FROM:TO with a positive target EPSG code"));
			exit_config_error(config);
		}
		if (config->outdb)
		{
			rterror(_("--warp cannot be used with -R"));
			exit_config_error(config);
		}
	}
	else if (config->srid != config->out_srid && config->out_srid != SRID_UNKNOWN)
	{
		if (config->copy_statements)
		{
			rterror(_("Invalid argument combination - cannot use -Y with -s FROM_SRID:TO_SRID"));
			exit(1);
		}
	}
	if (config->tile_origin_set)
	{
		if (config->outdb)
		{
			rterror(_("Invalid argument combination - cannot use -A with -R"));
			exit_config_error(config);
		}
		if (!config->tile_size[0] && !config->tile_size[1])
		{
			rterror(_("Invalid argument combination - cannot use -A without -t"));
			exit_config_error(config);
		}
	}

	if (config->append_band && !config->actions.mode_set)
		config->actions.mode = 'a';

	if (!apply_action_presets(config))
	{
		exit_config_error(config);
	}

	if (config->outdb && config->pixtype != PT_END)
	{
		rterror(_("Invalid argument combination - cannot use -B with -R"));
		exit_config_error(config);
	}
	if (config->jpeg_pocs_explicit)
	{
		if (!rtloader_jpeg_pocs_have_libjpeg())
		{
			rterror(_("--jpeg-pocs requires raster2pgsql built with --with-libjpeg"));
			exit_config_error(config);
		}
		if (config->outdb)
		{
			rterror(_("Invalid argument combination - cannot use --jpeg-pocs with -R"));
			exit_config_error(config);
		}
		if (config->pixtype != PT_END)
		{
			rterror(_("Invalid argument combination - cannot use --jpeg-pocs with -B"));
			exit_config_error(config);
		}
	}
	else if (!config->jpeg_pocs_disabled && rtloader_jpeg_pocs_have_libjpeg() && !config->outdb &&
		 config->pixtype == PT_END)
	{
		config->jpeg_pocs = RT_JPEG_POCS_16BUI;
	}
	else
	{
		config->jpeg_pocs = RT_JPEG_POCS_NONE;
	}

	if (config->hdr_explicit)
	{
		if (config->outdb)
		{
			rterror(_("Invalid argument combination - cannot use --hdr with -R"));
			exit_config_error(config);
		}
		if (config->pixtype != PT_END)
		{
			rterror(_("Invalid argument combination - cannot use --hdr with -B"));
			exit_config_error(config);
		}
	}
	else if (!config->outdb && config->pixtype == PT_END && !config->hdr_disabled)
	{
		config->hdr_auto = 1;
	}

	if (config->append_band)
	{
		/* Match incoming tiles on their final grid. Only --warp reprojects before the lookup. */
		if (!config->transaction || config->outdb || sql_transform_srid(config) != SRID_UNKNOWN ||
		    config->file_column || config->metadata_column_name || config->file_id_enabled ||
		    config->overview_count || config->copy_statements || config->plan.drop_table ||
		    config->plan.create_table || !config->plan.load_data || config->plan.create_index ||
		    config->plan.add_constraints || config->plan.vacuum || config->plan.analyze)
		{
			rterror(_(
			    "--append-band requires transactional in-db loading into an existing table, without SQL reprojection, filename, metadata, or file ID columns, overviews, COPY, or table maintenance"));
			exit_config_error(config);
		}
		/* A NODATA-only tile still needs its band appended. */
		config->skip_nodataval_check = 1;
	}

	/* register GDAL drivers */
	GDALAllRegister();

	/* no files provided */
	if (!config->rt_file_count)
	{
		rterror(_("No raster provided"));
		exit_config_error(config);
	}
	/*
		at least two files, see if last is table
		last isn't recognized by GDAL
	*/
	else if (config->rt_file_count > 1)
	{
		drv = GDALIdentifyDriver(config->rt_file[config->rt_file_count - 1], NULL);

		if (drv == NULL && !rtloader_video_can_open(config->rt_file[config->rt_file_count - 1]))
		{
			char *ptr;
			ptr = strchr(config->rt_file[config->rt_file_count - 1], '.');

			/* schema.table */
			if (ptr)
			{
				config->schema =
				    rtalloc(sizeof(char) * (ptr - config->rt_file[config->rt_file_count - 1] + 1));
				if (config->schema == NULL)
				{
					rterror(_("Could not allocate memory for storing schema name"));
					exit_config_error(config);
				}
				snprintf(config->schema,
					 ptr - config->rt_file[config->rt_file_count - 1] + 1,
					 "%s",
					 config->rt_file[config->rt_file_count - 1]);
				config->schema[ptr - config->rt_file[config->rt_file_count - 1]] = '\0';

				config->table =
				    rtalloc(sizeof(char) * (strlen(config->rt_file[config->rt_file_count - 1]) -
							    strlen(config->schema) + 1));
				if (config->table == NULL)
				{
					rterror(_("Could not allocate memory for storing table name"));
					exit_config_error(config);
				}
				snprintf(config->table,
					 strlen(config->rt_file[config->rt_file_count - 1]) - strlen(config->schema),
					 "%s",
					 ptr + 1);
				config->table[strlen(config->rt_file[config->rt_file_count - 1]) -
					      strlen(config->schema)] = '\0';
			}
			/* table */
			else
			{
				const size_t len = strlen(config->rt_file[config->rt_file_count - 1]) + 1;
				config->table = rtalloc(sizeof(char) * len);
				if (config->table == NULL)
				{
					rterror(_("Could not allocate memory for storing table name"));
					exit_config_error(config);
				}
				strncpy(config->table, config->rt_file[config->rt_file_count - 1], len);
			}

			rtdealloc(config->rt_file[--(config->rt_file_count)]);
			config->rt_file = (char **)rtrealloc(config->rt_file, sizeof(char *) * config->rt_file_count);
			if (config->rt_file == NULL)
			{
				config->rt_file_count = 0;
				rterror(_("Could not reallocate the memory holding raster names"));
				exit_config_error(config);
			}
		}
	}

	/****************************************************************************
	 * validate raster files
	 ****************************************************************************/

	if (config->file_id_enabled && (int64_t)config->file_id_start + config->rt_file_count - 1 > INT32_MAX)
	{
		rterror(_("--file-id range exceeds integer capacity"));
		exit_config_error(config);
	}

	/* check that GDAL (or FFmpeg for standalone video) recognizes all files */
	for (i = 0; i < config->rt_file_count; i++)
	{
		drv = GDALIdentifyDriver(config->rt_file[i], NULL);

		if (drv == NULL)
		{
			if (rtloader_video_can_open(config->rt_file[i]))
			{
				if (config->outdb)
				{
					rterror(_("Invalid argument combination - cannot use -R with video input: %s"),
						config->rt_file[i]);
					exit_config_error(config);
				}
				if (config->warp)
				{
					rterror(_("Invalid argument combination - cannot use --warp with video input: %s"),
						config->rt_file[i]);
					exit_config_error(config);
				}
			}
			else if (!rtloader_video_have_ffmpeg() && rtloader_video_is_video_ext(config->rt_file[i]))
			{
				rterror(
				    _("Unable to read video file (rebuild with --with-ffmpeg for video support): %s"),
				    config->rt_file[i]);
				exit_config_error(config);
			}
			else
			{
				rterror(_("Unable to read raster file: %s"), config->rt_file[i]);
				exit_config_error(config);
			}
		}
	}

	/* Auto-HDR probe: keep native pixel types unless any input carries an HDR gain map. */
	if (config->hdr_auto)
	{
		for (i = 0; i < config->rt_file_count; i++)
		{
			if (rtloader_hdr_file_has_hdr(config->rt_file[i]))
			{
				config->hdr_mode = RT_HDR_32BF;
				break;
			}
		}
	}

	/* process each file for just the filename */
	config->rt_filename = rtalloc(sizeof(*config->rt_filename) * config->rt_file_count);
	if (!config->rt_filename)
	{
		rterror(_("Could not allocate memory for cleaned raster filenames"));
		exit_config_error(config);
	}
	memset(config->rt_filename, 0, sizeof(*config->rt_filename) * config->rt_file_count);
	for (uint32_t j = 0; j < config->rt_file_count; j++)
	{
		const char *base = rtloader_basename(config->rt_file[j]);
		size_t len = strlen(base) + 1;

		config->rt_filename[j] = rtalloc(len);
		if (!config->rt_filename[j])
		{
			rterror(_("Could not allocate memory for cleaned raster filename"));
			exit_config_error(config);
		}
		memcpy(config->rt_filename[j], base, len);
	}

	/****************************************************************************
	 * defaults for table and column names
	 ****************************************************************************/

	/* first file as proxy table name */
	if (config->table == NULL)
	{
		char *file;
		char *ptr;

		if (config->append_band)
		{
			rterror(_("--append-band requires an explicit target table"));
			exit_config_error(config);
		}
		file = rtalloc(sizeof(char) * (strlen(config->rt_filename[0]) + 1));
		if (file == NULL)
		{
			rterror(_("Could not allocate memory for proxy table name"));
			exit_config_error(config);
		}
		strcpy(file, config->rt_filename[0]);

		for (ptr = file + strlen(file); ptr > file; ptr--)
		{
			if (*ptr == '.')
			{
				*ptr = '\0';
				break;
			}
		}

		config->table = rtalloc(sizeof(char) * (strlen(file) + 1));
		if (config->table == NULL)
		{
			rterror(_("Could not allocate memory for proxy table name"));
			exit_config_error(config);
		}
		strcpy(config->table, file);
		rtdealloc(file);
	}

	/* raster_column not specified, default to "rast" */
	if (config->raster_column == NULL)
	{
		config->raster_column = rtalloc(sizeof(char) * (strlen("rast") + 1));
		if (config->raster_column == NULL)
		{
			rterror(_("Could not allocate memory for default raster column name"));
			exit_config_error(config);
		}
		strcpy(config->raster_column, "rast");
	}

	/* file_column_name not specified, default to "filename" */
	if (config->file_column_name == NULL)
	{
		config->file_column_name = rtalloc(sizeof(char) * (strlen("filename") + 1));
		if (config->file_column_name == NULL)
		{
			rterror(_("Could not allocate memory for default filename column name"));
			exit_config_error(config);
		}
		strcpy(config->file_column_name, "filename");
	}

	/* metadata_column_name defaults to "metadata" when creating a table,
	 * unless disabled by --no-metadata or --fast. */
	if (config->metadata_column_name == NULL && !config->no_metadata && !config->fast &&
	    config->plan.create_table != LOADER_CREATE_NONE)
	{
		static const char default_metadata_column[] = "metadata";
		config->metadata_column_name = rtalloc(sizeof(default_metadata_column));
		if (config->metadata_column_name == NULL)
		{
			rterror(_("Could not allocate memory for default metadata column name"));
			exit_config_error(config);
		}
		memcpy(config->metadata_column_name, default_metadata_column, sizeof(default_metadata_column));
	}

	/****************************************************************************
	 * literal PostgreSQL identifiers disabled
	 ****************************************************************************/

	/* no quotes, lower case everything */
	if (!config->quoteident)
	{
		if (config->schema != NULL)
			rtloader_ascii_strtolower(config->schema);
		if (config->table != NULL)
			rtloader_ascii_strtolower(config->table);
		if (config->raster_column != NULL)
			rtloader_ascii_strtolower(config->raster_column);
		if (config->file_column_name != NULL)
			rtloader_ascii_strtolower(config->file_column_name);
		if (config->metadata_column_name)
			rtloader_ascii_strtolower(config->metadata_column_name);
		if (config->tablespace != NULL)
			rtloader_ascii_strtolower(config->tablespace);
		if (config->idx_tablespace != NULL)
			rtloader_ascii_strtolower(config->idx_tablespace);
	}

	if (!valid_column_names(config))
		exit_config_error(config);

	/****************************************************************************
	 * overview table names
	 ****************************************************************************/

	if (config->overview_count)
	{
		config->overview_table = rtalloc(sizeof(char *) * config->overview_count);
		if (config->overview_table == NULL)
		{
			rterror(_("Could not allocate memory for overview table names"));
			exit_config_error(config);
		}

		memset(config->overview_table, 0, sizeof(char *) * config->overview_count);
		for (i = 0; i < config->overview_count; i++)
		{
			config->overview_table[i] =
			    rtloader_alloc_sprintf("o_%d_%s", config->overview[i], config->table);
			if (!config->overview_table[i])
			{
				rterror(_("Could not allocate memory for overview table name"));
				exit_config_error(config);
			}
			if (rtloader_identifiers_equal(
				config->table, config->overview_table[i], rtloader_client_encoding()))
			{
				rterror(_("Overview table name conflicts with the base table after truncation"));
				exit_config_error(config);
			}
		}
	}

	/****************************************************************************
	 * check that identifiers won't get truncated
	 ****************************************************************************/

	if (config->schema != NULL && strlen(config->schema) > MAXNAMELEN)
	{
		rtwarn(
		    _("The schema name \"%s\" may exceed the maximum string length permitted for PostgreSQL identifiers (%d)"),
		    config->schema,
		    MAXNAMELEN);
	}
	if (config->table != NULL && strlen(config->table) > MAXNAMELEN)
	{
		rtwarn(
		    _("The table name \"%s\" may exceed the maximum string length permitted for PostgreSQL identifiers (%d)"),
		    config->table,
		    MAXNAMELEN);
	}
	if (config->tablespace != NULL && strlen(config->tablespace) > MAXNAMELEN)
	{
		rtwarn(
		    _("The tablespace name \"%s\" may exceed the maximum string length permitted for PostgreSQL identifiers (%d)"),
		    config->tablespace,
		    MAXNAMELEN);
	}
	if (config->idx_tablespace != NULL && strlen(config->idx_tablespace) > MAXNAMELEN)
	{
		rtwarn(
		    _("The index tablespace name \"%s\" may exceed the maximum string length permitted for PostgreSQL identifiers (%d)"),
		    config->idx_tablespace,
		    MAXNAMELEN);
	}
	if (config->overview_count)
	{
		for (i = 0; i < config->overview_count; i++)
		{
			if (strlen(config->overview_table[i]) > MAXNAMELEN)
			{
				rtwarn(
				    _("The overview table name \"%s\" may exceed the maximum string length permitted for PostgreSQL identifiers (%d)"),
				    config->overview_table[i],
				    MAXNAMELEN);
			}
		}
	}

	/****************************************************************************
	 * double quote identifiers
	 ****************************************************************************/

	{
		const struct {
			char **field;
			const char *suffix;
			const char *errmsg;
		} quoted_fields[] = {
		    {&config->schema, ".", _("Could not allocate memory for quoting schema name")},
		    {&config->table, NULL, _("Could not allocate memory for quoting table name")},
		    {&config->raster_column, NULL, _("Could not allocate memory for quoting raster column name")},
		    {&config->file_column_name, NULL, _("Could not allocate memory for quoting filename column name")},
		    {&config->metadata_column_name,
		     NULL,
		     _("Could not allocate memory for quoting metadata column name")},
		    {&config->tablespace, NULL, _("Could not allocate memory for quoting tablespace name")},
		    {&config->idx_tablespace, NULL, _("Could not allocate memory for quoting index tablespace name")},
		};

		for (i = 0; i < sizeof(quoted_fields) / sizeof(quoted_fields[0]); i++)
		{
			if (!quote_pg_identifier_inplace(
				quoted_fields[i].field, quoted_fields[i].suffix, quoted_fields[i].errmsg))
			{
				exit_config_error(config);
			}
		}
	}
	for (i = 0; i < config->overview_count; i++)
	{
		if (!quote_pg_identifier_inplace(&config->overview_table[i],
						 NULL,
						 _("Could not allocate memory for quoting overview table name")))
		{
			exit_config_error(config);
		}
	}

	/****************************************************************************
	 * processing of rasters
	 ****************************************************************************/

	/* initialize string buffer */
	buffer = rtalloc(sizeof(STRINGBUFFER));
	if (buffer == NULL)
	{
		rterror(_("Could not allocate memory for output string buffer"));
		exit_config_error(config);
	}
	init_stringbuffer(buffer);

	/* pass off to processing function */
	if (!process_rasters(config, buffer))
	{
		rterror(_("Unable to process rasters"));
		rtdealloc_stringbuffer(buffer, 1);
		exit_config_error(config);
	}

	flush_stringbuffer(buffer);

	if (fflush(stdout) == EOF || ferror(stdout))
	{
		rterror(_("Could not flush SQL output"));
		rtdealloc_stringbuffer(buffer, 1);
		rtdealloc_config(config);
		return 1;
	}

	rtdealloc_stringbuffer(buffer, 1);
	rtdealloc_config(config);

	return 0;
}
