/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
 * Copyright (C) 2011-2013 Regents of the University of California
 *   <bkpark@ucdavis.edu>
 * Copyright (C) 2010-2011 Jorge Arevalo <jorge.arevalo@deimos-space.com>
 * Copyright (C) 2010-2011 David Zwarg <dzwarg@azavea.com>
 * Copyright (C) 2009-2011 Pierre Racine <pierre.racine@sbf.ulaval.ca>
 * Copyright (C) 2009-2011 Mateusz Loskot <mateusz@loskot.net>
 * Copyright (C) 2008-2009 Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2025-2026 Darafei Praliaskouski <me@komzpa.net>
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

/* For VSIStatBufL on platforms using stat64. */
#define _LARGEFILE64_SOURCE 1

#include "librtcore.h"
#include "librtcore_internal.h"
#include "optionlist.h"
#include "cpl_vsi.h"

bool
rt_util_size_mul(size_t left, size_t right, size_t *result)
{
	if (left != 0 && right > SIZE_MAX / left)
		return false;
	*result = left * right;
	return true;
}

bool
rt_util_size_add(size_t *size, size_t add, size_t limit)
{
	if (*size > limit || add > limit - *size)
		return false;
	*size += add;
	return true;
}

bool
rt_band_data_size(const char *caller, uint16_t width, uint16_t height, int pixbytes, size_t limit, size_t *size)
{
	size_t bytes;

	/* The pixel type lookup has already reported this error. */
	if (pixbytes < 1)
		return false;
	if (!rt_util_size_mul(width, height, &bytes) ||
	    !rt_util_size_mul(bytes, rt_util_size_from_signed(pixbytes), &bytes) || bytes > limit)
	{
		rterror_func(caller, "Raster dimensions are too large for band data");
		return false;
	}
	*size = bytes;
	return true;
}

uint8_t
rt_util_clamp_to_1BB(double value)
{
	return (uint8_t)fmin(fmax((value), 0), POSTGIS_RT_1BBMAX);
}

uint8_t
rt_util_clamp_to_2BUI(double value)
{
	return (uint8_t)fmin(fmax((value), 0), POSTGIS_RT_2BUIMAX);
}

uint8_t
rt_util_clamp_to_4BUI(double value)
{
	return (uint8_t)fmin(fmax((value), 0), POSTGIS_RT_4BUIMAX);
}

int8_t
rt_util_clamp_to_8BSI(double value)
{
	return (int8_t)fmin(fmax((value), SCHAR_MIN), SCHAR_MAX);
}

uint8_t
rt_util_clamp_to_8BUI(double value)
{
	return (uint8_t)fmin(fmax((value), 0), UCHAR_MAX);
}

int16_t
rt_util_clamp_to_16BSI(double value)
{
	return (int16_t)fmin(fmax((value), SHRT_MIN), SHRT_MAX);
}

uint16_t
rt_util_clamp_to_16BUI(double value)
{
	return (uint16_t)fmin(fmax((value), 0), USHRT_MAX);
}

int32_t
rt_util_clamp_to_32BSI(double value)
{
	return (int32_t)fmin(fmax((value), INT_MIN), INT_MAX);
}

uint32_t
rt_util_clamp_to_32BUI(double value)
{
	return (uint32_t)fmin(fmax((value), 0), UINT_MAX);
}

float
rt_util_clamp_to_32F(double value)
{
	if (isnan(value))
		return value;
	if (value < -(double)FLT_MAX)
		return -FLT_MAX;
	if (value > (double)FLT_MAX)
		return FLT_MAX;
	return (float)value;
}

float
rt_util_clamp_to_16F(double value)
{
	/*
	 * GDAL exposes Float16 samples as raw 16-bit words, so we clamp to the
	 * representable range before packing them manually rather than
	 * depending on a runtime helper.
	 */
	if (isnan(value))
		return (float)value;
	if (value < -POSTGIS_RT_16F_MAX)
		return (float)-POSTGIS_RT_16F_MAX;
	if (value > POSTGIS_RT_16F_MAX)
		return (float)POSTGIS_RT_16F_MAX;
	return (float)value;
}

uint16_t
rt_util_float_to_float16(float value)
{
	/*
	 * Manual half-float conversion keeps raster I/O independent of GDAL's
	 * optional Float16 helpers while preserving IEEE semantics.
	 */
	union {
		float f;
		uint32_t u;
	} v;

	v.f = value;

	uint32_t sign = (v.u >> 16) & 0x8000U;
	uint32_t mantissa = v.u & 0x7fffffU;
	int32_t exponent = ((int32_t)((v.u >> 23) & 0xffU)) - 127 + 15;

	if (exponent <= 0)
	{
		if (exponent < -10)
			return (uint16_t)sign;

		mantissa = (mantissa | 0x800000U) >> (uint32_t)(1 - exponent);
		return (uint16_t)(sign | ((mantissa + 0x1000U) >> 13));
	}

	if (exponent >= 31)
		return (uint16_t)(sign | 0x7c00U | (mantissa ? 0x200U : 0));

	return (uint16_t)(sign | (((uint32_t)exponent << 10) + ((mantissa + 0x1000U) >> 13)));
}

float
rt_util_float16_to_float(uint16_t value)
{
	union {
		uint32_t u;
		float f;
	} v;

	uint32_t sign = (uint32_t)(value & 0x8000U) << 16;
	uint32_t exponent = (value >> 10) & 0x1fU;
	uint32_t mantissa = value & 0x3ffU;

	if (exponent == 0)
	{
		if (mantissa == 0)
		{
			v.u = sign;
		}
		else
		{
			exponent = 1;
			while ((mantissa & 0x400U) == 0)
			{
				mantissa <<= 1;
				exponent--;
			}
			mantissa &= 0x3ffU;
			v.u = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
		}
	}
	else if (exponent == 31)
	{
		v.u = sign | 0x7f800000U | (mantissa << 13);
	}
	else
	{
		v.u = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
	}

	return v.f;
}

bool
rt_util_clamp_nodata(rt_pixtype pixtype, double val, double *out)
{
	uint64_t bits;

	if (!out)
		return false;

	/* Preserve IEEE 754 negative-zero bits even under -fno-signed-zeros. */
	memcpy(&bits, &val, sizeof(bits));
	if (bits == UINT64_C(0x8000000000000000) && (pixtype == PT_16BF || pixtype == PT_32BF || pixtype == PT_64BF))
	{
		memcpy(out, &bits, sizeof(bits));
		return true;
	}

	switch (pixtype)
	{
	case PT_1BB:
		*out = rt_util_clamp_to_1BB(val);
		return true;
	case PT_2BUI:
		*out = rt_util_clamp_to_2BUI(val);
		return true;
	case PT_4BUI:
		*out = rt_util_clamp_to_4BUI(val);
		return true;
	case PT_8BSI:
		*out = rt_util_clamp_to_8BSI(val);
		return true;
	case PT_8BUI:
		*out = rt_util_clamp_to_8BUI(val);
		return true;
	case PT_16BSI:
		*out = rt_util_clamp_to_16BSI(val);
		return true;
	case PT_16BUI:
		*out = rt_util_clamp_to_16BUI(val);
		return true;
	case PT_32BSI:
		*out = rt_util_clamp_to_32BSI(val);
		return true;
	case PT_32BUI:
		*out = rt_util_clamp_to_32BUI(val);
		return true;
	case PT_16BF: {
		float half = rt_util_clamp_to_16F(val);
		/* Persist the exact half-float encoding so nodata comparisons stay bitwise-stable. */
		*out = rt_util_float16_to_float(rt_util_float_to_float16(half));
		return true;
	}
	case PT_32BF:
		*out = rt_util_clamp_to_32F(val);
		return true;
	case PT_64BF:
		*out = val;
		return true;
	default:
		rterror("Unknown pixeltype %d", pixtype);
		return false;
	}
}

/**
 * Convert cstring name to GDAL Resample Algorithm
 *
 * @param algname : cstring name to convert
 *
 * @return valid GDAL resampling algorithm
 */
GDALResampleAlg
rt_util_gdal_resample_alg(const char *algname)
{
	assert(algname != NULL && strlen(algname) > 0);

	if (strcmp(algname, "NEARESTNEIGHBOUR") == 0)
		return GRA_NearestNeighbour;
	else if (strcmp(algname, "NEARESTNEIGHBOR") == 0)
		return GRA_NearestNeighbour;
	else if (strcmp(algname, "BILINEAR") == 0)
		return GRA_Bilinear;
	else if (strcmp(algname, "CUBICSPLINE") == 0)
		return GRA_CubicSpline;
	else if (strcmp(algname, "CUBIC") == 0)
		return GRA_Cubic;
	else if (strcmp(algname, "LANCZOS") == 0)
		return GRA_Lanczos;
	else if (strcmp(algname, "AVERAGE") == 0)
		return GRA_Average;
	else if (strcmp(algname, "MODE") == 0)
		return GRA_Mode;
	else if (strcmp(algname, "MAX") == 0)
		return GRA_Max;
	else if (strcmp(algname, "MIN") == 0)
		return GRA_Min;
	else if (strcmp(algname, "MED") == 0)
		return GRA_Med;
	else if (strcmp(algname, "Q1") == 0)
		return GRA_Q1;
	else if (strcmp(algname, "Q3") == 0)
		return GRA_Q3;
#if POSTGIS_GDAL_VERSION >= 30100
	else if (strcmp(algname, "SUM") == 0)
		return GRA_Sum;
#endif
#if POSTGIS_GDAL_VERSION >= 30300
	else if (strcmp(algname, "RMS") == 0)
		return GRA_RMS;
#endif
	return GRA_NearestNeighbour;
}

/**
 * Convert rt_pixtype to GDALDataType
 *
 * @param pt : pixeltype to convert
 *
 * @return valid GDALDataType
 */
GDALDataType
rt_util_pixtype_to_gdal_datatype(rt_pixtype pt)
{
	switch (pt)
	{
	case PT_1BB:
	case PT_2BUI:
	case PT_4BUI:
	case PT_8BUI:
		return GDT_Byte;
	case PT_8BSI:
#if POSTGIS_GDAL_VERSION >= 30700
		return GDT_Int8;
#endif
	case PT_16BSI:
		return GDT_Int16;
	case PT_16BUI:
		return GDT_UInt16;
	case PT_32BSI:
		return GDT_Int32;
	case PT_32BUI:
		return GDT_UInt32;
#if POSTGIS_GDAL_VERSION >= 31100
	case PT_16BF:
		return GDT_Float16;
#endif
	case PT_32BF:
		return GDT_Float32;
	case PT_64BF:
		return GDT_Float64;
	default:
		return GDT_Unknown;
	}

	return GDT_Unknown;
}

/**
 * Convert GDALDataType to rt_pixtype
 *
 * @param gdt : GDAL datatype to convert
 *
 * @return valid rt_pixtype
 */
rt_pixtype
rt_util_gdal_datatype_to_pixtype(GDALDataType gdt)
{
	switch (gdt)
	{
	case GDT_Byte:
		return PT_8BUI;
#if POSTGIS_GDAL_VERSION >= 30700
	case GDT_Int8:
		return PT_8BSI;
#endif
	case GDT_UInt16:
		return PT_16BUI;
	case GDT_Int16:
		return PT_16BSI;
	case GDT_UInt32:
		return PT_32BUI;
	case GDT_Int32:
		return PT_32BSI;
	case GDT_Float32:
		return PT_32BF;
	case GDT_Float64:
		return PT_64BF;
#if POSTGIS_GDAL_VERSION >= 31100
	case GDT_Float16:
		return PT_16BF;
#endif
	default:
		return PT_END;
	}

	return PT_END;
}

/*
	get GDAL runtime version information
*/
const char *
rt_util_gdal_version(const char *request)
{
	if (NULL == request || !strlen(request))
		return GDALVersionInfo("RELEASE_NAME");
	else
		return GDALVersionInfo(request);
}

/*
	computed extent type
*/
rt_extenttype
rt_util_extent_type(const char *name)
{
	assert(name != NULL && strlen(name) > 0);

	if (strcmp(name, "UNION") == 0)
		return ET_UNION;
	else if (strcmp(name, "FIRST") == 0)
		return ET_FIRST;
	else if (strcmp(name, "SECOND") == 0)
		return ET_SECOND;
	else if (strcmp(name, "LAST") == 0)
		return ET_LAST;
	else if (strcmp(name, "CUSTOM") == 0)
		return ET_CUSTOM;
	else
		return ET_INTERSECTION;
}

/*
	convert the spatial reference string from a GDAL recognized format to either WKT or Proj4
*/
char *
rt_util_gdal_convert_sr(const char *srs, int proj4)
{
	OGRSpatialReferenceH hsrs;
	char *rtn = NULL;

	assert(srs != NULL);

	hsrs = OSRNewSpatialReference(NULL);
	if (OSRSetFromUserInput(hsrs, srs) == OGRERR_NONE)
	{
		if (proj4)
			OSRExportToProj4(hsrs, &rtn);
		else
			OSRExportToWkt(hsrs, &rtn);
	}
	else
	{
		rterror("Could not process the provided srs: %s", srs);
		return NULL;
	}

	OSRDestroySpatialReference(hsrs);
	if (rtn == NULL)
	{
		rterror("Could not process the provided srs: %s", srs);
		return NULL;
	}

	return rtn;
}

/*
	is the spatial reference string supported by GDAL
*/
int
rt_util_gdal_supported_sr(const char *srs)
{
	OGRSpatialReferenceH hsrs;
	OGRErr rtn = OGRERR_NONE;

	assert(srs != NULL);

	hsrs = OSRNewSpatialReference(NULL);
	rtn = OSRSetFromUserInput(hsrs, srs);
	OSRDestroySpatialReference(hsrs);

	if (rtn == OGRERR_NONE)
		return 1;
	else
		return 0;
}

/**
 * Get auth name and code
 *
 * @param authname: authority organization of code. calling function
 * is expected to free the memory allocated for value
 * @param authcode: code assigned by authority organization. calling function
 * is expected to free the memory allocated for value
 *
 * @return true on success, false on error
 */
bool
rt_util_gdal_sr_auth_info(GDALDatasetH hds, char **authname, char **authcode)
{
	const char *srs = NULL;

	assert(authname != NULL);
	assert(authcode != NULL);

	*authname = NULL;
	*authcode = NULL;

	srs = GDALGetProjectionRef(hds);
	if (srs != NULL && srs[0] != '\0')
	{
		OGRSpatialReferenceH hSRS = OSRNewSpatialReference(NULL);

		if (OSRSetFromUserInput(hSRS, srs) == OGRERR_NONE)
		{
			const char *pszAuthorityName = OSRGetAuthorityName(hSRS, NULL);
			const char *pszAuthorityCode = OSRGetAuthorityCode(hSRS, NULL);

			if (pszAuthorityName != NULL && pszAuthorityCode != NULL)
			{
				size_t authorityName_len = strlen(pszAuthorityName) + 1;
				size_t authorityCode_len = strlen(pszAuthorityCode) + 1;
				*authname = rtalloc(sizeof(char) * authorityName_len);
				*authcode = rtalloc(sizeof(char) * authorityCode_len);

				if (*authname == NULL || *authcode == NULL)
				{
					rterror("Could not allocate memory for auth name and code");
					if (*authname != NULL)
						rtdealloc(*authname);
					if (*authcode != NULL)
						rtdealloc(*authcode);
					OSRDestroySpatialReference(hSRS);
					return false;
				}

				strncpy(*authname, pszAuthorityName, authorityName_len);
				strncpy(*authcode, pszAuthorityCode, authorityCode_len);
			}
		}

		OSRDestroySpatialReference(hSRS);
	}

	return true;
}

/*
	is GDAL configured correctly?
*/
int
rt_util_gdal_configured(void)
{

	/* set of EPSG codes */
	if (!rt_util_gdal_supported_sr("EPSG:4326"))
		return 0;
	if (!rt_util_gdal_supported_sr("EPSG:4269"))
		return 0;
	if (!rt_util_gdal_supported_sr("EPSG:4267"))
		return 0;
	if (!rt_util_gdal_supported_sr("EPSG:3310"))
		return 0;

	return 1;
}

/*
	register all GDAL drivers
*/
static rt_gdal_cleanup_node *gdal_open_cleanups = NULL;

void
rt_util_gdal_register_open_cleanup(rt_gdal_cleanup_node *node, void (*cleanup)(void *), void *arg)
{
	if (!node || node->registered)
		return;
	node->cleanup = cleanup;
	node->arg = arg;
	node->prev = NULL;
	node->next = gdal_open_cleanups;
	if (gdal_open_cleanups)
		gdal_open_cleanups->prev = node;
	gdal_open_cleanups = node;
	node->registered = true;
}

void
rt_util_gdal_unregister_open_cleanup(rt_gdal_cleanup_node *node)
{
	if (!node || !node->registered)
		return;
	if (node->prev)
		node->prev->next = node->next;
	else
		gdal_open_cleanups = node->next;
	if (node->next)
		node->next->prev = node->prev;
	node->prev = NULL;
	node->next = NULL;
	node->registered = false;
}

void
rt_util_gdal_destroy_driver_manager(void)
{
	/* Close tracked VRT/MEM handles before GDALDestroyDriverManager() tears down their sources. */
	while (gdal_open_cleanups)
	{
		rt_gdal_cleanup_node *node = gdal_open_cleanups;
		void (*cleanup)(void *) = node->cleanup;
		void *arg = node->arg;

		rt_util_gdal_unregister_open_cleanup(node);
		if (cleanup)
			cleanup(arg);
	}
	GDALDestroyDriverManager();
}

int
rt_util_gdal_register_all(int force_register_all)
{
	static int registered = 0;

	if (registered && !force_register_all)
	{
		RASTER_DEBUG(3, "Already called once... not calling GDALAllRegister");
		return 0;
	}

	RASTER_DEBUG(3, "Calling GDALAllRegister");
	GDALAllRegister();
	registered = 1;

	return 1;
}

/*
	is the driver registered?
*/
int
rt_util_gdal_driver_registered(const char *drv)
{
	int count = GDALGetDriverCount();
	int i = 0;
	GDALDriverH hdrv = NULL;

	if (drv == NULL || !strlen(drv) || count < 1)
		return 0;

	for (i = 0; i < count; i++)
	{
		hdrv = GDALGetDriver(i);
		if (hdrv == NULL)
			continue;

		if (strcmp(drv, GDALGetDriverShortName(hdrv)) == 0)
			return 1;
	}

	return 0;
}

/* variable for PostgreSQL GUC: postgis.gdal_enabled_drivers */
char *gdal_enabled_drivers = NULL;

/*
 * May the networked /vsi* handlers be used?
 *
 * The embedder decides: the PostgreSQL module sets this from
 * postgis.gdal_enabled_drivers.  Standalone users of rt_core, such as
 * raster2pgsql, keep the previous behaviour of allowing them.
 */
static bool gdal_vsi_enabled = true;

void
rt_util_gdal_set_vsi_enabled(bool enabled)
{ gdal_vsi_enabled = enabled; }

/*
 * Does fn use a network URL rather than a local file or VSI handler?
 * GDAL's HTTP driver accepts URLs directly, outside the VSI namespace.
 */
static bool
rt_util_path_is_network_url(const char *fn)
{
	/* VSIIsLocal() checks the outer handler; nested URLs need the same gate. */
	return strstr(fn, "http://") || strstr(fn, "https://") || strstr(fn, "ftp://");
}

/*
 * Is this path reachable under the current network access policy?
 *
 * What: one answer for every place the raster core touches a band's path:
 * opening it (rt_util_gdal_open) and asking for its size or timestamp
 * (rt_band_get_file_size, rt_band_get_file_timestamp, ST_BandMetaData).
 * Why: a stat on /vsicurl/ or a cloud handler is a network request made with
 * the server's identity, so it needs the same permission as an open.
 * How: a URL anywhere in the path is network access. Otherwise GDAL 3.6+ is
 * asked with VSIIsLocal(); it answers for the outer handler only, so a path
 * that names a second /vsi handler is treated as network access too; local
 * archives stay allowed unless a member name contains /vsi. Older GDAL cannot
 * tell: every /vsi path other than /vsimem needs the permission.
 * Opening stays stricter in PostgreSQL: rt_util_gdal_open() first applies
 * postgis.gdal_enabled_drivers, which refuses every /vsi path but /vsimem
 * without VSICURL, exactly as before this predicate existed.
 */
bool
rt_util_gdal_vsi_allowed(const char *fn)
{
	if (!fn)
		return false;

	if (rt_util_path_is_network_url(fn))
		return gdal_vsi_enabled;

#if POSTGIS_GDAL_VERSION >= 30600
	/* GDAL knows whether paths resolve to local files. */
	/* Any second /vsi needs network permission; do not list handlers or boundary
	 * characters. GDAL composes /vsizip//vsicurl/, /vsizip/{/vsicurl/...},
	 * /vsisubfile/...,/vsicurl/... and /vsicached?file=/vsicurl/... forms, so
	 * lists miss forms; archive members containing /vsi also need VSICURL. */
	if (fn[0] != '\0' && VSIIsLocal(fn) && !strstr(fn + 1, "/vsi"))
		return true;
#else
	/* Older GDAL: preserve the original rule for VSI paths. */
	if (strncmp(fn, "/vsi", 4) != 0 || (strncmp(fn, "/vsimem", 7) == 0 && (fn[7] == '\0' || fn[7] == '/')))
		return true;
#endif

	return gdal_vsi_enabled;
}

/* Check local dataset files before GDAL parses driver-specific filenames. */
bool
rt_util_gdal_local_path_exists(const char *fn)
{
	VSIStatBufL statbuf;
	const char *path = fn;
	char *subdataset_path = NULL;
	bool exists;

	if (!fn || rt_util_path_is_network_url(fn) || strstr(fn, "/vsi"))
		return true;

	/*
	 * Database drivers take a connection string, not a file, so there is
	 * nothing to stat; postgis.gdal_enabled_drivers still decides whether
	 * they open. Only these prefixes pass: a general rule such as "no slash
	 * after the prefix" would also pass names like HDF5:%s0:, which reach
	 * file drivers that parse them.
	 */
	if (STARTS_WITH_CI(fn, "PG:") || STARTS_WITH_CI(fn, "GEORASTER:"))
		return true;

#if GDAL_VERSION_NUM >= 3080000
	GDALSubdatasetInfoH info = GDALGetSubdatasetInfo(fn);
	if (info)
	{
		subdataset_path = GDALSubdatasetInfoGetPathComponent(info);
		GDALDestroySubdatasetInfo(info);
		if (subdataset_path)
			path = subdataset_path;
	}
#else
	/*
	 * Without GDALGetSubdatasetInfo a driver-prefixed subdataset name, such
	 * as NETCDF:"/path/file.nc":var, GTIFF_DIR:1:/path/file.tif or
	 * HDF4_SDS:UNKNOWN:"/path/file.hdf":0, cannot be split by GDAL, and stat
	 * on the whole name fails even when the file exists. Unless the whole
	 * name is a file, look for the file where these names put it: inside
	 * the quotes when there are any, otherwise right after the driver
	 * prefix, or after one more field made only of capitals, digits and
	 * underscores. The file must be a regular file. A one-letter prefix is
	 * a Windows drive, not a driver.
	 */
	{
		const char *colon = strchr(fn, ':');
		if (colon && colon - fn > 1 && !memchr(fn, '/', colon - fn) && !memchr(fn, '\\', colon - fn) &&
		    VSIStatL(fn, &statbuf) != 0)
		{
			char *rest = CPLStrdup(colon + 1);
			char *open_quote = strchr(rest, '"');
			char *starts[2] = {rest, NULL};
			bool found = false;

			if (open_quote)
			{
				char *close_quote = strchr(open_quote + 1, '"');
				if (close_quote)
				{
					*close_quote = '\0';
					found = VSIStatL(open_quote + 1, &statbuf) == 0 && VSI_ISREG(statbuf.st_mode);
				}
				CPLFree(rest);
				return found;
			}

			/* A short field such as a directory index or UNKNOWN may precede the path */
			{
				char *field_end = strchr(rest, ':');
				if (field_end && field_end > rest && strspn(rest, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") == (size_t)(field_end - rest))
					starts[1] = field_end + 1;
			}

			for (int i = 0; i < 2 && !found; i++)
			{
				char *b = starts[i];
				if (!b)
					continue;
				/* The path runs from b up to one of the following colons or to the end */
				for (char *e = strchr(b, ':'); !found; e = strchr(e + 1, ':'))
				{
					char save = 0;
					if (e)
					{
						save = *e;
						*e = '\0';
					}
					found = *b && VSIStatL(b, &statbuf) == 0 && VSI_ISREG(statbuf.st_mode);
					if (!e)
						break;
					*e = save;
				}
			}
			CPLFree(rest);
			return found;
		}
	}
#endif

	exists = VSIStatL(path, &statbuf) == 0;
	CPLFree(subdataset_path);
	return exists;
}

/*
	GDAL drivers that can open other datasets or files named by the input.
	User-provided bytea must not reach these drivers while out-db access is off.
	The list follows GDAL's security guidance and includes MRF, whose file list
	does not expose every data file it opens.
*/
static const char *const gdal_external_reference_drivers[] = {
    "VRT", "GTI",   "MBTiles", "KMLSUPEROVERLAY", "RasterLite", "PCIDSK", "PDF",  "RPFTOC", "RS2",      "WMS", "WCS",
    "WFS", "OAPIF", "OGCAPI",  "STACIT",          "STACTA",     "HTTP",   "WMTS", "DAAS",   "PLMOSAIC", "MRF", NULL};

static int
rt_util_gdal_is_external_reference_driver(const char *driver_name)
{
	for (uint32_t i = 0; gdal_external_reference_drivers[i]; i++)
		if (strcmp(driver_name, gdal_external_reference_drivers[i]) == 0)
			return 1;

	return 0;
}

static GDALDatasetH
rt_util_gdal_open_impl(const char *fn, GDALAccess fn_access, int shared, int standalone, int outdb)
{
	char *vsi_options_str = rtoptions("gdal_vsi_options");

	/* Parse vsi options string */
	if (vsi_options_str && strlen(vsi_options_str) > 0)
	{
		size_t sz;
		char *olist[OPTION_LIST_SIZE];
		rtinfo("postgis.gdal_vsi_options is set");
		memset(olist, 0, sizeof(olist));
		option_list_parse(vsi_options_str, olist);
		sz = option_list_length(olist);
		if (sz % 2 == 0)
		{
			size_t i;
			for (i = 0; i < sz; i += 2)
			{
				char *key = olist[i];
				char *val = olist[i + 1];
				/* GDAL_SKIP is where the disallowed drivers are set */
				/* We cannot allow user-level over-ride of that config option */
				if (strcmp(key, "gdal_skip") == 0)
				{
					rtwarn("Unable to set GDAL_SKIP config option");
					continue;
				}
				rtinfo("CPLSetConfigOption(%s)", key);
				CPLSetConfigOption(key, val);
			}
		}
	}

	unsigned int open_flags;
	assert(NULL != fn);

	if (gdal_enabled_drivers != NULL)
	{
		if (strstr(gdal_enabled_drivers, GDAL_DISABLE_ALL) != NULL)
		{
			rterror_func("rt_util_gdal_open", "Cannot open file. All GDAL drivers disabled");
			return NULL;
		}
		else if (strstr(gdal_enabled_drivers, GDAL_ENABLE_ALL) != NULL)
		{
			/* do nothing */
		}
		else if ((strstr(fn, "/vsi") != NULL) && (strstr(fn, "/vsimem") == NULL) &&
			 (strstr(gdal_enabled_drivers, GDAL_VSICURL) == NULL))
		{
			rterror_func(
			    "rt_util_gdal_open", "Cannot open %s file. %s disabled", GDAL_VSICURL, GDAL_VSICURL);
			return NULL;
		}
	}

	/*
	 * The test above only looks for "/vsi" in the path. This predicate,
	 * shared with the stat calls in rt_band.c, also refuses URLs that
	 * GDAL's HTTP driver would fetch.
	 */
	if (!rt_util_gdal_vsi_allowed(fn))
	{
		rterror_func("rt_util_gdal_open", "Cannot open %s file. %s disabled", GDAL_VSICURL, GDAL_VSICURL);
		return NULL;
	}
	if (outdb && !rt_util_gdal_local_path_exists(fn))
		return NULL;

	open_flags = GDAL_OF_RASTER | GDAL_OF_VERBOSE_ERROR | (fn_access == GA_Update ? GDAL_OF_UPDATE : 0) |
		     (shared ? GDAL_OF_SHARED : 0);

	const char **allowed_drivers = NULL;
	if (standalone)
	{
		int driver_count = GDALGetDriverCount();
		allowed_drivers = rtalloc(sizeof(*allowed_drivers) * (driver_count + 1));
		int allowed_count = 0;

		for (int i = 0; i < driver_count; i++)
		{
			GDALDriverH driver = GDALGetDriver(i);
			const char *driver_name;

			if (!driver)
				continue;
			driver_name = GDALGetDriverShortName(driver);
			if (rt_util_gdal_is_external_reference_driver(driver_name))
				continue;
			allowed_drivers[allowed_count++] = driver_name;
		}
		allowed_drivers[allowed_count] = NULL;
	}
	GDALDatasetH dataset = GDALOpenEx(fn, open_flags, allowed_drivers, NULL, NULL);
	if (allowed_drivers)
		rtdealloc(allowed_drivers);
	return dataset;
}

GDALDatasetH
rt_util_gdal_open(const char *fn, GDALAccess fn_access, int shared)
{ return rt_util_gdal_open_impl(fn, fn_access, shared, 0, 0); }

GDALDatasetH
rt_util_gdal_open_outdb(const char *fn, GDALAccess fn_access, int shared)
{ return rt_util_gdal_open_impl(fn, fn_access, shared, 0, 1); }

GDALDatasetH
rt_util_gdal_open_standalone(const char *fn, GDALAccess fn_access, int shared)
{ return rt_util_gdal_open_impl(fn, fn_access, shared, 1, 0); }

void
rt_util_from_ogr_envelope(OGREnvelope env, rt_envelope *ext)
{
	assert(ext != NULL);

	ext->MinX = env.MinX;
	ext->MaxX = env.MaxX;
	ext->MinY = env.MinY;
	ext->MaxY = env.MaxY;

	ext->UpperLeftX = env.MinX;
	ext->UpperLeftY = env.MaxY;
}

void
rt_util_to_ogr_envelope(rt_envelope ext, OGREnvelope *env)
{
	assert(env != NULL);

	env->MinX = ext.MinX;
	env->MaxX = ext.MaxX;
	env->MinY = ext.MinY;
	env->MaxY = ext.MaxY;
}

LWPOLY *
rt_util_envelope_to_lwpoly(rt_envelope env)
{
	LWPOLY *npoly = NULL;
	POINTARRAY **rings = NULL;
	POINTARRAY *pts = NULL;
	POINT4D p4d;

	rings = (POINTARRAY **)rtalloc(sizeof(POINTARRAY *));
	if (!rings)
	{
		rterror("Out of memory building envelope's geometry");
		return NULL;
	}
	rings[0] = ptarray_construct(0, 0, 5);
	if (!rings[0])
	{
		rterror("Out of memory building envelope's geometry ring");
		return NULL;
	}

	pts = rings[0];

	/* Upper-left corner (first and last points) */
	p4d.x = env.MinX;
	p4d.y = env.MaxY;
	ptarray_set_point4d(pts, 0, &p4d);
	ptarray_set_point4d(pts, 4, &p4d);

	/* Upper-right corner (we go clockwise) */
	p4d.x = env.MaxX;
	p4d.y = env.MaxY;
	ptarray_set_point4d(pts, 1, &p4d);

	/* Lower-right corner */
	p4d.x = env.MaxX;
	p4d.y = env.MinY;
	ptarray_set_point4d(pts, 2, &p4d);

	/* Lower-left corner */
	p4d.x = env.MinX;
	p4d.y = env.MinY;
	ptarray_set_point4d(pts, 3, &p4d);

	npoly = lwpoly_construct(SRID_UNKNOWN, 0, 1, rings);
	if (npoly == NULL)
	{
		rterror("Could not build envelope's geometry");
		return NULL;
	}

	return npoly;
}

int
rt_util_same_geotransform_matrix(double *gt1, double *gt2)
{
	int k = 0;

	if (gt1 == NULL || gt2 == NULL)
		return FALSE;

	for (k = 0; k < 6; k++)
	{
		if (FLT_NEQ(gt1[k], gt2[k]))
			return FALSE;
	}

	return TRUE;
}

/* coordinates in RGB and HSV are floating point values between 0 and 1 */
bool
rt_util_rgb_to_hsv(double rgb[3], double hsv[3])
{
	int i;

	double minc;
	double maxc;

	double h = 0.;
	double s = 0.;
	double v = 0.;

	minc = rgb[0];
	maxc = rgb[0];

	/* get min and max values from RGB */
	for (i = 1; i < 3; i++)
	{
		if (rgb[i] > maxc)
			maxc = rgb[i];
		if (rgb[i] < minc)
			minc = rgb[i];
	}
	v = maxc;

	if (maxc != minc)
	{
		double diff = 0.;
		double rc = 0.;
		double gc = 0.;
		double bc = 0.;
		double junk = 0.;

		diff = maxc - minc;
		s = diff / maxc;
		rc = (maxc - rgb[0]) / diff;
		gc = (maxc - rgb[1]) / diff;
		bc = (maxc - rgb[2]) / diff;

		if (DBL_EQ(rgb[0], maxc))
			h = bc - gc;
		else if (DBL_EQ(rgb[1], maxc))
			h = 2.0 + rc - bc;
		else
			h = 4.0 + gc - rc;

		h = modf((h / 6.0), &junk);
	}

	hsv[0] = h;
	hsv[1] = s;
	hsv[2] = v;

	return true;
}

/* coordinates in RGB and HSV are floating point values between 0 and 1 */
bool
rt_util_hsv_to_rgb(double hsv[3], double rgb[3])
{
	double r = 0;
	double g = 0;
	double b = 0;
	double v = hsv[2];

	if (DBL_EQ(hsv[1], 0.))
		r = g = b = v;
	else
	{
		double i;
		double f;
		double p;
		double q;
		double t;

		int a;

		i = floor(hsv[0] * 6.);
		f = (hsv[0] * 6.0) - i;
		p = v * (1. - hsv[1]);
		q = v * (1. - hsv[1] * f);
		t = v * (1. - hsv[1] * (1. - f));

		a = (int)i;
		switch (a)
		{
		case 1:
			r = q;
			g = v;
			b = p;
			break;
		case 2:
			r = p;
			g = v;
			b = t;
			break;
		case 3:
			r = p;
			g = q;
			b = v;
			break;
		case 4:
			r = t;
			g = p;
			b = v;
			break;
		case 5:
			r = v;
			g = p;
			b = q;
			break;
		case 0:
		case 6:
		default:
			r = v;
			g = t;
			b = p;
			break;
		}
	}

	rgb[0] = r;
	rgb[1] = g;
	rgb[2] = b;

	return true;
}

int
rt_util_dbl_trunc_warning(double initialvalue,
			  int32_t checkvalint,
			  uint32_t checkvaluint,
			  float checkvalfloat,
			  double checkvaldouble,
			  rt_pixtype pixtype)
{
	int result = 0;

	switch (pixtype)
	{
	case PT_1BB:
	case PT_2BUI:
	case PT_4BUI:
	case PT_8BSI:
	case PT_8BUI:
	case PT_16BSI:
	case PT_16BUI:
	case PT_32BSI: {
		if (fabs(checkvalint - initialvalue) >= 1)
		{
#if POSTGIS_RASTER_WARN_ON_TRUNCATION > 0
			rtwarn("Value set for %s band got clamped from %f to %d",
			       rt_pixtype_name(pixtype),
			       initialvalue,
			       checkvalint);
#endif
			result = 1;
		}
		else if (checkvalint != initialvalue)
		{
#if POSTGIS_RASTER_WARN_ON_TRUNCATION > 0
			rtwarn("Value set for %s band got truncated from %f to %d",
			       rt_pixtype_name(pixtype),
			       initialvalue,
			       checkvalint);
#endif
			result = 1;
		}
		break;
	}
	case PT_32BUI: {
		if (fabs(checkvaluint - initialvalue) >= 1)
		{
#if POSTGIS_RASTER_WARN_ON_TRUNCATION > 0
			rtwarn("Value set for %s band got clamped from %f to %u",
			       rt_pixtype_name(pixtype),
			       initialvalue,
			       checkvaluint);
#endif
			result = 1;
		}
		else if (checkvaluint != initialvalue)
		{
#if POSTGIS_RASTER_WARN_ON_TRUNCATION > 0
			rtwarn("Value set for %s band got truncated from %f to %u",
			       rt_pixtype_name(pixtype),
			       initialvalue,
			       checkvaluint);
#endif
			result = 1;
		}
		break;
	}
	case PT_16BF:
	case PT_32BF: {
		/*
			For float, because the initial value is a double,
			there is very often a difference between the desired value and the obtained one
		*/
		if (FLT_NEQ(checkvalfloat, initialvalue))
		{
#if POSTGIS_RASTER_WARN_ON_TRUNCATION > 0
			rtwarn("Value set for %s band got converted from %f to %f",
			       rt_pixtype_name(pixtype),
			       initialvalue,
			       checkvalfloat);
#endif
			result = 1;
		}
		break;
	}
	case PT_64BF: {
		if (FLT_NEQ(checkvaldouble, initialvalue))
		{
#if POSTGIS_RASTER_WARN_ON_TRUNCATION > 0
			rtwarn("Value set for %s band got converted from %f to %f",
			       rt_pixtype_name(pixtype),
			       initialvalue,
			       checkvaldouble);
#endif
			result = 1;
		}
		break;
	}
	case PT_END:
		break;
	}

	return result;
}
