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
 * Copyright (C) 2013 Nathaneil Hunter Clay <clay.nathaniel@gmail.com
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

/**
 * @file librtcore.h
 *
 * This library is the generic raster handling section of PostGIS. The raster
 * objects, constructors, destructors, and a set of spatial processing functions
 * are implemented here.
 *
 * The library is designed for use in non-PostGIS applications if necessary. The
 * units tests at test/core (and the future loader/dumper programs) are examples
 * of non-PostGIS applications using rt_core.
 *
 * Programs using this library should set up the default memory managers and error
 * handlers by calling rt_set_handlers() function, or rt_install_default_allocators()
 * if you want no special handling for memory management and error reporting.
 *
 **/

/******************************************************************************
 * Some rules for *.(c|h) files in rt_core
 *
 * All functions in rt_core that receive a band index parameter
 *   must be 0-based
 *
 * Variables and functions internal for a public function should be prefixed
 *   with _rti_, e.g. _rti_iterator_arg.
 ******************************************************************************/

#ifndef LIBRTCORE_H_INCLUDED
#define LIBRTCORE_H_INCLUDED

/* define the systems */
#if defined(__linux__) /* (predefined) */
#if !defined(LINUX)
#define LINUX
#endif
#if !defined(UNIX)
#define UNIX /* make sure this is defined */
#endif
#endif

#if defined(__FreeBSD__) || defined(__FreeBSD_kernel__) || defined(__OpenBSD__) /* seems to work like Linux... */
#if !defined(LINUX)
#define LINUX
#endif
#if !defined(UNIX)
#define UNIX /* make sure this is defined */
#endif
#endif

#if defined(__GNU__) /* GNU/Hurd is also like Linux */
#if !defined(LINUX)
#define LINUX
#endif
#if !defined(UNIX)
#define UNIX /* make sure this is defined */
#endif
#endif

#if defined(__MSDOS__)
#if !defined(MSDOS)
#define MSDOS /* make sure this is defined */
#endif
#endif

#if defined(__WIN32__) || defined(__NT__) || defined(_WIN32)
#if !defined(WIN32)
#define WIN32
#endif
#if defined(__BORLANDC__) && defined(MSDOS) /* Borland always defines MSDOS */
#undef MSDOS
#endif
#endif

#if defined(__APPLE__)
#if !defined(UNIX)
#define UNIX
#endif
#endif

#if defined(sun) || defined(__sun)
#if !defined(UNIX)
#define UNIX
#endif
#endif

#include <stdio.h>  /* for printf, sprintf */
#include <stdlib.h> /* For size_t, srand and rand */
#include <stdint.h> /* For C99 int types */
#include <string.h> /* for memcpy, strlen, etc */
#include <float.h>  /* for FLT_EPSILON, DBL_EPSILON and float type limits */
#include <limits.h> /* for integer type limits */

#include "liblwgeom_internal.h"

/* Older GDAL headers contain legacy declarations rejected by PGXS -Werror. */
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstrict-prototypes"
#endif
#include "gdal.h"
#include "gdalgrid.h" /* for ParseAlgorithmAndOptions */
#include "gdal_frmts.h"
#include "gdalwarper.h"
#include "cpl_vsi.h"
#include "cpl_conv.h"
#include "cpl_string.h"
#include "cpl_minixml.h"
#include "ogr_api.h"
#include "ogr_srs_api.h"
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include "postgis_config.h"
#include "raster_config.h"

#ifndef __GNUC__
#define __attribute__ (x)
#endif

/**
 * Types definitions
 */
typedef struct rt_raster_t *rt_raster;
typedef struct rt_band_t *rt_band;
typedef struct rt_pixel_t *rt_pixel;
typedef struct rt_mask_t *rt_mask;
typedef struct rt_geomval_t *rt_geomval;
typedef struct rt_bandstats_t *rt_bandstats;
typedef struct rt_histogram_t *rt_histogram;
typedef struct rt_quantile_t *rt_quantile;
typedef struct rt_valuecount_t *rt_valuecount;
typedef struct rt_gdaldriver_t *rt_gdaldriver;
typedef struct rt_reclassexpr_t *rt_reclassexpr;
typedef struct rt_reclassmap_t *rt_reclassmap;

typedef struct rt_iterator_t *rt_iterator;
typedef struct rt_iterator_arg_t *rt_iterator_arg;

typedef struct rt_colormap_entry_t *rt_colormap_entry;
typedef struct rt_colormap_t *rt_colormap;

/* envelope information */
typedef struct {
	double MinX;
	double MaxX;
	double MinY;
	double MaxY;

	double UpperLeftX;
	double UpperLeftY;
} rt_envelope;

/**
 * Enum definitions
 */

/* Pixel types */
typedef enum
{
	PT_1BB = 0,   /* 1-bit boolean            */
	PT_2BUI = 1,  /* 2-bit unsigned integer   */
	PT_4BUI = 2,  /* 4-bit unsigned integer   */
	PT_8BSI = 3,  /* 8-bit signed integer     */
	PT_8BUI = 4,  /* 8-bit unsigned integer   */
	PT_16BSI = 5, /* 16-bit signed integer    */
	PT_16BUI = 6, /* 16-bit unsigned integer  */
	PT_32BSI = 7, /* 32-bit signed integer    */
	PT_32BUI = 8, /* 32-bit unsigned integer  */
	PT_16BF = 9,  /* 16-bit float             */
	PT_32BF = 10, /* 32-bit float             */
	PT_64BF = 11, /* 64-bit float             */
	PT_END = 13
} rt_pixtype;

typedef enum
{
	ET_INTERSECTION = 0,
	ET_UNION,
	ET_FIRST,
	ET_SECOND,
	ET_LAST,
	ET_CUSTOM
} rt_extenttype;

/**
 * GEOS spatial relationship tests available
 *
 * GEOS tests not available are:
 *   intersects
 *   crosses
 *   disjoint
 */
typedef enum
{
	GSR_OVERLAPS = 0,
	GSR_TOUCHES,
	GSR_CONTAINS,
	GSR_CONTAINSPROPERLY,
	GSR_COVERS,
	GSR_COVEREDBY
} rt_geos_spatial_test;

/**
 * Global functions for memory/logging handlers.
 */
typedef char *(*rt_options)(const char *varname);
typedef void *(*rt_allocator)(size_t size);
typedef void *(*rt_reallocator)(void *mem, size_t size);
typedef void (*rt_deallocator)(void *mem);
typedef void (*rt_message_handler)(const char *string, va_list ap) __attribute__((format(printf, 1, 0)));

/*******************************************************************
 * Functions that may be used by the raster core function's caller
 * (for example: rt_pg functions, test functions, future loader/exporter)
 *******************************************************************/
/**
 * Apply the default memory management (malloc() and free()) and error handlers.
 */
extern void rt_install_default_allocators(void);

/**
 * Wrappers used for managing memory. They simply call the functions defined by
 * the caller
 **/
extern void *rtalloc(size_t size);
extern void *rtrealloc(void *mem, size_t size);
extern void rtdealloc(void *mem);

/******************************************************************/

/**
 * Wrappers used for reporting errors and info.
 **/
void rterror(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void rterror_func(const char *func, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#define rterror(...) rterror_func(__func__, __VA_ARGS__)
void rtinfo(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void rtwarn(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/**
 * Wrappers used for options
 */
char *rtoptions(const char *varname);
char *rtstrdup(const char *str);

/**
 * The default memory/logging handlers installed by lwgeom_install_default_allocators()
 */
void *default_rt_allocator(size_t size);
void *default_rt_reallocator(void *mem, size_t size);
void default_rt_deallocator(void *mem);
void default_rt_error_handler(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));
void default_rt_warning_handler(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));
void default_rt_info_handler(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));
char *default_rt_options(const char *varname);

/* Debugging macros */
#if POSTGIS_DEBUG_LEVEL > 0

/* Display a simple message at NOTICE level */
#define RASTER_DEBUG(level, msg) \
	((POSTGIS_DEBUG_LEVEL >= (level)) ? rtinfo("[%s:%s:%d] %s", __FILE__, __func__, __LINE__, (msg)) : (void)0)

/* Display a formatted message at NOTICE level (like printf, with variadic arguments) */
#define RASTER_DEBUGF(level, msg, ...) \
	((POSTGIS_DEBUG_LEVEL >= (level)) ? rtinfo("[%s:%s:%d] " msg, __FILE__, __func__, __LINE__, __VA_ARGS__) \
					  : (void)0)

#else

/* Empty prototype that can be optimised away by the compiler for non-debug builds */
#define RASTER_DEBUG(level, msg) ((void)0)

/* Empty prototype that can be optimised away by the compiler for non-debug builds */
#define RASTER_DEBUGF(level, msg, ...) ((void)0)

#endif

/*- memory context -------------------------------------------------------*/

void rt_set_handlers(rt_allocator allocator,
		     rt_reallocator reallocator,
		     rt_deallocator deallocator,
		     rt_message_handler error_handler,
		     rt_message_handler info_handler,
		     rt_message_handler warning_handler);

void rt_set_handlers_options(rt_allocator allocator,
			     rt_reallocator reallocator,
			     rt_deallocator deallocator,
			     rt_message_handler error_handler,
			     rt_message_handler info_handler,
			     rt_message_handler warning_handler,
			     rt_options options_handler);

/* Give hosts with nonlocal errors a way to own cleanup state. */
typedef void *(*rt_cleanup_registrar)(const void *state, size_t size, void (*cleanup)(void *));
void rt_set_cleanup_registrar(rt_cleanup_registrar registrar);

/*- rt_pixtype --------------------------------------------------------*/

/**
 * Return size in bytes of a value in the given pixtype
 *
 * @param pixtype : the pixel type to get byte size for
 *
 * @return the pixel type's byte size
 */
int rt_pixtype_size(rt_pixtype pixtype);
/* Report an invalid pixel type under the calling function's name. */
int rt_pixtype_size_for(const char *caller, rt_pixtype pixtype);

/**
 * Return alignment requirements for data in the given pixel type.
 * Fast access to pixel values of this type must be aligned to as
 * many bytes as returned by this function.
 *
 * @param pixtype : the pixel type to get alignment requirements for
 *
 * @return the alignment requirements
 */
int rt_pixtype_alignment(rt_pixtype pixtype);

/* Return human-readable name of pixel type */
const char *rt_pixtype_name(rt_pixtype pixtype);

/* Return pixel type index from human-readable name */
rt_pixtype rt_pixtype_index_from_name(const char *pixname);

/**
 * Return minimum value possible for pixel type
 *
 * @param pixtype : the pixel type to get minimum possible value for
 *
 * @return the minimum possible value for the pixel type.
 */
double rt_pixtype_get_min_value(rt_pixtype pixtype);

/**
 * Test to see if two values are equal when clamped
 *
 * @param pixtype : the pixel type to clamp the provided values
 * @param val : value to compare
 * @param refval : reference value
 *
 * @return true if the clamped values are equal, false otherwise
 */
bool rt_pixtype_compare_clamped_values(rt_pixtype pixtype, double val, double refval);

/*- rt_pixel ----------------------------------------------------------*/

/*
 * Convert an array of rt_pixel objects to two 2D arrays of value and NODATA.
 * The dimensions of the returned 2D array are [Y][X], going by row Y and
 * then column X.
 *
 * @param npixel : array of rt_pixel objects
 * @param count : number of elements in npixel
 * @param mask : mask to be respected when returning array
 * @param x : the column of the center pixel (0-based)
 * @param y : the line of the center pixel (0-based)
 * @param distancex : the number of pixels around the specified pixel
 * along the X axis
 * @param distancey : the number of pixels around the specified pixel
 * along the Y axis
 * @param value : pointer to pointer for 2D value array
 * @param nodata : pointer to pointer for 2D NODATA array
 * @param dimx : size of value and nodata along the X axis
 * @param dimy : size of value and nodata along the Y axis
 *
 * @return true on success, false on error
 */
bool rt_pixel_set_to_array(rt_pixel npixel,
			   uint32_t count,
			   rt_mask mask,
			   int x,
			   int y,
			   uint16_t distancex,
			   uint16_t distancey,
			   double ***value,
			   bool ***nodata,
			   int *dimx,
			   int *dimy);

/*- rt_band ----------------------------------------------------------*/

/**
 * Create an in-db rt_band with no data
 *
 * @param width     : number of pixel columns
 * @param height    : number of pixel rows
 * @param pixtype   : pixel type for the band
 * @param hasnodata : indicates if the band has nodata value
 * @param nodataval : the nodata value, will be appropriately
 *                    truncated to fit the pixtype size.
 * @param data      : pointer to actual band data, required to
 *                    be aligned accordingly to
 *                    rt_pixtype_aligment(pixtype) and big enough
 *                    to hold raster width*height values.
 *                    Data will NOT be copied, ownership is left
 *                    to caller which is responsible to keep it
 *                    allocated for the whole lifetime of the returned
 *                    rt_band.
 *
 * @return an rt_band or NULL on failure
 */
rt_band rt_band_new_inline(uint16_t width,
			   uint16_t height,
			   rt_pixtype pixtype,
			   uint32_t hasnodata,
			   double nodataval,
			   uint8_t *data);

/**
 * Fill in the cells of a band with a starting value
 * frequently used to init with nodata value
 *
 * @param band      : band to initialize
 * @param initval   : value to initialize with
 */
void rt_band_init_value(rt_band band, double initval);

/**
 * Create an out-db rt_band
 *
 * @param width     : number of pixel columns
 * @param height    : number of pixel rows
 * @param pixtype   : pixel type for the band
 * @param hasnodata : indicates if the band has nodata value
 * @param nodataval : the nodata value, will be appropriately
 *                    truncated to fit the pixtype size.
 * @param bandNum   : 0-based band number in the external file (0..255)
 *                    to associate this band with.
 * @param path      : NULL-terminated path string pointing to the file
 *                    containing band data. The string will NOT be
 *                    copied, ownership is left to caller which is
 *                    responsible to keep it allocated for the whole
 *                    lifetime of the returned rt_band.
 *
 * @return an rt_band or NULL on failure
 */
rt_band rt_band_new_offline(uint16_t width,
			    uint16_t height,
			    rt_pixtype pixtype,
			    uint32_t hasnodata,
			    double nodataval,
			    int32_t bandNum,
			    const char *path);

/**
 * Create an out-db rt_band from path
 *
 * @param width     : number of pixel columns
 * @param height    : number of pixel rows
 * @param hasnodata : indicates if the band has nodata value
 * @param nodataval : the nodata value, will be appropriately
 * @param bandNum   : 1-based band number in the external file (1..256)
 *                    to associate this band with.
 * @param path      : NULL-terminated path string pointing to the file
 *                    containing band data. The string will NOT be
 *                    copied, ownership is left to caller which is
 *                    responsible to keep it allocated for the whole
 *                    lifetime of the returned rt_band.
 * @param force     : if True, ignore all validation checks
 *
 * @return an rt_band, or 0 on failure
 */
rt_band rt_band_new_offline_from_path(uint16_t width,
				      uint16_t height,
				      int hasnodata,
				      double nodataval,
				      int32_t bandNum,
				      const char *path,
				      int force);

/**
 * Create a new band duplicated from source band.  Memory is allocated
 * for band path (if band is offline) or band data (if band is online).
 * The caller is responsible for freeing the memory when the returned
 * rt_band is destroyed.
 *
 * @param : the band to duplicate
 *
 * @return an rt_band or NULL on failure
 */
rt_band rt_band_duplicate(rt_band band);

/**
 * Return non-zero if the given band data is on
 * the filesystem.
 *
 * @param band : the band
 *
 * @return non-zero if the given band data is on
 *         the filesystem.
 */
int rt_band_is_offline(rt_band band);

/**
 * Return band's external path (only valid when rt_band_is_offline
 * returns non-zero).
 *
 * @param band : the band
 *
 * @return string or NULL if band is not offline
 */
const char *rt_band_get_ext_path(rt_band band);

/**
 * Return file size in bytes.
 *
 * Only for out-db rasters.
 *
 * @param band : the band
 * @return file size in bytes or 0 in case of error.
 */
uint64_t rt_band_get_file_size(rt_band band);

/**
 * Return file timestamp.
 *
 * Only for out-db rasters.
 *
 * @param band : the band
 * @return file timestamp (Unix time) or 0 in case of error.
 */
uint64_t rt_band_get_file_timestamp(rt_band band);

/**
 * Return bands' external band number (only valid when
 * rt_band_is_offline returns non-zero).
 *
 * @param band : the band
 * @param bandnum : external band number (0-based)
 *
 * @return true or false if band is NOT out-db
 */
bool rt_band_get_ext_band_num(rt_band band, uint8_t *bandnum);

/**
 * Return pixeltype of this band
 *
 * @param band : the band
 *
 * @return band's pixeltype
 */
rt_pixtype rt_band_get_pixtype(rt_band band);

/**
 * Return width of this band
 *
 * @param band : the band
 *
 * @return band's width
 */
uint16_t rt_band_get_width(rt_band band);

/**
 * Return height of this band
 *
 * @param band : the band
 *
 * @return band's height
 */
uint16_t rt_band_get_height(rt_band band);

/**
 * Return 0 (FALSE) or non-zero (TRUE) indicating if rt_band is responsible
 * for managing the memory for band data
 *
 * @param band : the band
 *
 * @return non-zero indicates that rt_band manages the memory
 * allocated for band data
 */
int rt_band_get_ownsdata_flag(rt_band band);

/* set ownsdata flag */
void rt_band_set_ownsdata_flag(rt_band band, int flag);

/**
 * Get pointer to raster band data
 *
 * @param band : the band who's data to get
 *
 * @return pointer to band data or NULL if error
 */
void *rt_band_get_data(rt_band band);

/**
 * Load offline band's data.  Loaded data is internally owned
 * and should not be released by the caller.  Data will be
 * released when band is destroyed with rt_band_destroy().
 *
 * @param band : the band who's data to get
 *
 * @return true if success, false if failure
 */
bool rt_band_load_offline_data(rt_band band);

/**
 * Destroy a raster band
 *
 * @param band : the band to destroy
 */
void rt_band_destroy(rt_band band);

/**
 * Get hasnodata flag value
 *
 * @param band : the band on which to check the hasnodata flag
 *
 * @return the hasnodata flag.
 */
bool rt_band_get_hasnodata_flag(rt_band band);

/**
 * Set hasnodata flag value
 * @param band : the band on which to set the hasnodata flag
 * @param flag : the new hasnodata flag value. Must be 1 or 0.
 */
void rt_band_set_hasnodata_flag(rt_band band, int flag);

/**
 * Set isnodata flag value
 *
 * @param band : the band on which to set the isnodata flag
 * @param flag : the new isnodata flag value. Must be 1 or 0
 *
 * @return true on success, false after a reported error
 */
bool rt_band_set_isnodata_flag(rt_band band, int flag);

/**
 * Get isnodata flag value
 *
 * @param band : the band on which to check the isnodata flag
 *
 * @return the isnodata flag.
 */
bool rt_band_get_isnodata_flag(rt_band band);

/**
 * Set nodata value
 *
 * @param band : the band to set nodata value to
 * @param val : the nodata value
 * @param converted : (optional) true if value was
 * truncated/clamped/converted
 *
 * @return true on success, false after a reported error
 */
bool rt_band_set_nodata(rt_band band, double val, bool *converted);

/**
 * Get NODATA value
 *
 * @param band: the band whose NODATA value will be returned
 * @param nodata: the band's NODATA value
 *
 * @return true on success, false after a reported error
 */
bool rt_band_get_nodata(rt_band band, double *nodata);

/**
 * Choose a NODATA value distinct from pixels selected by a partial mask.
 * The mask contains one byte per pixel in row order, nonzero for selected pixels.
 * Return false if no suitable marker is available or on error.
 */
bool rt_band_find_masked_nodata(rt_band band, const uint8_t *selected, double *nodata);

/**
 * Choose a NODATA value distinct from all pixels in the band.
 * Return false if no suitable marker is available, on interrupt, or on error.
 */
bool rt_band_find_unused_nodata(rt_band band, double *nodata);

/**
 * Set values of multiple pixels.  Unlike rt_band_set_pixel,
 * values in vals are expected to be of the band's pixel type
 * as this function uses memcpy.
 *
 * It is important to be careful when using this function as
 * the number of values being set may exceed a pixel "row".
 * Remember that the band values are stored in a stream (1-D array)
 * regardless of what the raster's width and height might be.
 * So, setting a number of values may cross multiple pixel "rows".
 *
 * @param band : the band to set value to
 * @param x : pixel column (0-based)
 * @param y : pixel row (0-based)
 * @param vals : the pixel values to apply
 * @param len : # of elements in vals
 *
 * @return true on success, false on error
 */
bool rt_band_set_pixel_line(rt_band band, int x, int y, void *vals, uint32_t len);

/**
 * Set single pixel's value
 *
 * @param band : the band to set value to
 * @param x : pixel column (0-based)
 * @param y : pixel row (0-based)
 * @param val : the pixel value
 * @param converted : (optional) true if value truncated/clamped/converted
 *
 * @return true on success, false after a reported error
 */
bool rt_band_set_pixel(rt_band band, int x, int y, double val, bool *converted);

/**
 * Get values of multiple pixels.  Unlike rt_band_get_pixel,
 * values in vals are of the band's pixel type so cannot be
 * assumed to be double.  Function uses memcpy.
 *
 * It is important to be careful when using this function as
 * the number of values being fetched may exceed a pixel "row".
 * Remember that the band values are stored in a stream (1-D array)
 * regardless of what the raster's width and height might be.
 * So, getting a number of values may cross multiple pixel "rows".
 *
 * @param band : the band to get pixel value from
 * @param x : pixel column (0-based)
 * @param y : pixel row (0-based)
 * @param len : the number of pixels to get
 * @param **vals : the pixel values
 * @param *nvals : the number of pixel values being returned
 *
 * @return true on success, false on error
 */
bool rt_band_get_pixel_line(rt_band band, int x, int y, uint16_t len, void **vals, uint16_t *nvals);

/**
 * Get pixel value. If band's isnodata flag is TRUE, value returned
 * will be the band's NODATA value
 *
 * @param band : the band to get pixel value from
 * @param x : pixel column (0-based)
 * @param y : pixel row (0-based)
 * @param *value : pixel value
 * @param *nodata : false if pixel is not NODATA
 *
 * @return true on success, false after a reported error
 */
bool rt_band_get_pixel(rt_band band, int x, int y, double *value, bool *nodata);

/**
 * Get nearest pixel(s) with value (not NODATA) to specified pixel
 *
 * @param band : the band to get nearest pixel(s) from
 * @param x : pixel column (0-based)
 * @param y : pixel row (0-based)
 * @param distancex : the number of pixels around the specified pixel
 * along the X axis
 * @param distancey : the number of pixels around the specified pixel
 * along the Y axis
 * @param exclude_nodata_value : if non-zero, ignore nodata values
 * to check for pixels with value
 * @param npixels : return set of rt_pixel object or NULL
 *
 * @return number of rt_pixel objects in npixels, or zero after an error
 */
uint32_t rt_band_get_nearest_pixel(rt_band band,
				   int x,
				   int y,
				   uint16_t distancex,
				   uint16_t distancey,
				   int exclude_nodata_value,
				   rt_pixel *npixels);

/**
 * Search band for pixel(s) with search values
 *
 * @param band : the band to query for minimum and maximum pixel values
 * @param exclude_nodata_value : if non-zero, ignore nodata values
 * @param searchset : array of values to count
 * @param searchcount : the number of search values
 * @param pixels : pixels with the search value
 *
 * @return number of pixels, or zero after an error
 */
uint32_t rt_band_get_pixel_of_value(rt_band band,
				    int exclude_nodata_value,
				    double *searchset,
				    int searchcount,
				    rt_pixel *pixels);

/**
 * Returns the minimal possible value for the band according to the pixel type.
 *
 * @param band : the band to get info from
 *
 * @return the minimal possible value for the band.
 */
double rt_band_get_min_value(rt_band band);

/**
 * Returns TRUE if the band is only nodata values
 *
 * @param band : the band to get info from
 *
 * @return TRUE if the band is only nodata values, FALSE otherwise
 */
bool rt_band_check_is_nodata(rt_band band);

/**
 * Compare clamped value to band's clamped NODATA value
 *
 * @param band : the band whose NODATA value will be used for comparison
 * @param val : the value to compare to the NODATA value
 *
 * @return 2 if unclamped value is unclamped NODATA
 *         1 if clamped value is clamped NODATA
 *         0 if clamped values is NOT clamped NODATA
 */
int rt_band_clamped_value_is_nodata(rt_band band, double val);

/**
 * Correct value when clamped value is equal to clamped NODATA value.
 * Correction does NOT occur if unclamped value is exactly unclamped
 * NODATA value.
 *
 * @param band : the band whose NODATA value will be used for comparison
 * @param val : the value to compare to the NODATA value and correct
 * @param *newval : pointer to corrected value
 * @param *corrected : (optional) true if val was corrected
 *
 * @return true on success, false after a reported error
 */
bool rt_band_corrected_clamped_value(rt_band band, double val, double *newval, bool *corrected);

/**
 * Compute summary statistics for a band
 *
 * @param band : the band to query for summary stats
 * @param exclude_nodata_value : if non-zero, ignore nodata values
 * @param sample : percentage of pixels to sample
 * @param inc_vals : flag to include values in return struct
 * @param cK : number of pixels counted thus far in coverage
 * @param cM : M component of 1-pass stddev for coverage
 * @param cQ : Q component of 1-pass stddev for coverage
 *
 * @return the summary statistics for a band or NULL
 */
rt_bandstats rt_band_get_summary_stats(rt_band band,
				       int exclude_nodata_value,
				       double sample,
				       int inc_vals,
				       uint64_t *cK,
				       double *cM,
				       double *cQ);

/* The mask's data cells select pixels of the source band. Its origin
 * (x,y) is in zero-based source pixels and may lie outside the source. */
typedef struct {
	rt_band band;
	int x, y;
} rt_band_selection;

/* Optional cK, cM, and cQ accumulate moments over a coverage. */
rt_bandstats rt_band_get_masked_summary_stats(rt_band band,
					      int exclude_nodata_value,
					      int inc_vals,
					      const rt_band_selection *mask,
					      uint64_t *cK,
					      double *cM,
					      double *cQ);

typedef struct {
	double value;
	double correction;
} rt_compensated_sum;

/* Signed base-2^30 digits. The first bit is worth 2^-1080 and the
 * last word has room for the sum of UINT64_MAX binary64 values. */
typedef struct {
	int64_t digits[73];
	int low;
	int high;
	double nonfinite;
} rt_pixel_sum;

/* Scale differences by a power of two. Compensate both the running
 * mean and the second moment to preserve small increments. */
typedef struct {
	uint64_t count;
	double unit;
	rt_compensated_sum mean;
	rt_compensated_sum m2;
	double min, max;
	rt_pixel_sum sum;
	/* Largest pixels squared in units of 2^1860, with room for a 64-bit count. */
	int64_t squares[9];
	bool sampled;
} rt_coverage_moments;

void rt_band_get_coverage_moments(rt_band band, bool exclude_nodata_value, double sample, rt_coverage_moments *moments);
void rt_band_get_masked_coverage_moments(rt_band band,
					 bool exclude_nodata_value,
					 const rt_band_selection *mask,
					 rt_coverage_moments *moments);
void rt_coverage_moments_merge(rt_coverage_moments *dst, const rt_coverage_moments *src);
double rt_coverage_sum(const rt_coverage_moments *coverage);
double rt_coverage_mean(const rt_coverage_moments *coverage);
double rt_coverage_stddev(const rt_coverage_moments *coverage, bool sampled);

/* Fractional rank digits are exact binary weights for interpolation. */
typedef struct {
	uint64_t index;
	uint32_t nparts;
	double parts[5];
} rt_quantile_rank;

rt_quantile_rank rt_coverage_quantile_rank(uint64_t last, double probability);
double rt_coverage_fraction(uint64_t count, uint64_t total);
uint32_t rt_histogram_bin_count(uint64_t count);

/**
 * Count the distribution of data
 *
 * @param stats : a populated stats struct for processing
 * @param bin_count : the number of bins to group the data by
 * @param bin_width : the width of each bin as an array
 * @param bin_width_count : number of values in bin_width
 * @param right : evaluate bins by (a,b] rather than default [a,b)
 * @param min : user-defined minimum value of the histogram
 *   a value less than the minimum value is not counted in any bins
 *   if min = max, min and max are not used
 * @param max : user-defined maximum value of the histogram
 *   a value greater than the max value is not counted in any bins
 *   if min = max, min and max are not used
 * @param rtn_count : set to the number of bins being returned
 *
 * @return the histogram of the data or NULL
 */
rt_histogram rt_band_get_histogram(rt_bandstats stats,
				   uint32_t bin_count,
				   double *bin_widths,
				   uint32_t bin_widths_count,
				   int right,
				   double min,
				   double max,
				   uint32_t *rtn_count);

/**
 * Compute the default set of or requested quantiles for a set of data
 * the quantile formula used is same as Excel and R default method
 *
 * @param stats : a populated stats struct for processing
 * @param quantiles : the quantiles to be computed
 * @param quantiles_count : the number of quantiles to be computed
 * @param rtn_count : the number of quantiles being returned
 *
 * @return the default set of or requested quantiles for a band or NULL
 */
rt_quantile rt_band_get_quantiles(rt_bandstats stats, double *quantiles, int quantiles_count, uint32_t *rtn_count);

struct quantile_llist;
int quantile_llist_destroy(struct quantile_llist **list, uint32_t list_count);

/**
 * Compute the default set of or requested quantiles for a coverage
 *
 * This function is based upon the algorithm described in:
 *
 * A One-Pass Space-Efficient Algorithm for Finding Quantiles (1995)
 *   by Rakesh Agrawal, Arun Swami
 *   in Proc. 7th Intl. Conf. Management of Data (COMAD-95)
 *
 * http://www.almaden.ibm.com/cs/projects/iis/hdb/Publications/papers/comad95.pdf
 *
 * In the future, it may be worth exploring algorithms that don't
 *   require the size of the coverage
 *
 * @param band : the band to include in the quantile search
 * @param exclude_nodata_value : if non-zero, ignore nodata values
 * @param sample : percentage of pixels to sample
 * @param cov_count : number of values in coverage
 * @param qlls : set of quantile_llist structures
 * @param qlls_count : the number of quantile_llist structures
 * @param quantiles : the quantiles to be computed
 *   if bot qlls and quantiles provided, qlls is used
 * @param quantiles_count : the number of quantiles to be computed
 * @param rtn_count : the number of quantiles being returned
 *
 * @return the default set of or requested quantiles for a band or NULL
 */
rt_quantile rt_band_get_quantiles_stream(rt_band band,
					 int exclude_nodata_value,
					 double sample,
					 uint64_t cov_count,
					 struct quantile_llist **qlls,
					 uint32_t *qlls_count,
					 double *quantiles,
					 uint32_t quantiles_count,
					 uint32_t *rtn_count);

/**
 * Count the number of times provided value(s) occur in
 * the band
 *
 * @param band : the band to query for minimum and maximum pixel values
 * @param exclude_nodata_value : if non-zero, ignore nodata values
 * @param search_values : array of values to count
 * @param search_values_count : the number of search values
 * @param roundto : the decimal place to round the values to
 * @param rtn_total : the number of pixels examined in the band
 * @param rtn_count : the number of value counts being returned
 *
 * @return the number of times the provide value(s) occur or NULL
 */
rt_valuecount rt_band_get_value_count(rt_band band,
				      int exclude_nodata_value,
				      double *search_values,
				      uint32_t search_values_count,
				      double roundto,
				      uint32_t *rtn_total,
				      uint32_t *rtn_count);

rt_valuecount rt_band_get_masked_value_count(rt_band band,
					     int exclude_nodata_value,
					     double *search_values,
					     uint32_t search_values_count,
					     double roundto,
					     uint32_t *rtn_total,
					     uint32_t *rtn_count,
					     const rt_band_selection *mask);

/**
 * Returns new band with values reclassified
 *
 * @param srcband : the band who's values will be reclassified
 * @param pixtype : pixel type of the new band
 * @param hasnodata : indicates if the band has a nodata value
 * @param nodataval : nodata value for the new band
 * @param exprset : array of rt_reclassexpr structs
 * @param exprcount : number of elements in expr
 *
 * @return a new rt_band or NULL on error
 */
rt_band rt_band_reclass(rt_band srcband,
			rt_pixtype pixtype,
			uint32_t hasnodata,
			double nodataval,
			rt_reclassexpr *exprset,
			int exprcount);

/* Scale a source band's valid range to 0-255 for grayscale conversion. */
rt_band rt_band_reclass_grayscale(rt_band srcband);

/**
 * Returns new band with values reclassified
 * @param srcband : the band who's values will be reclassified
 * @param map : the src and dst values to remapping
 * @param hasnodata : indicates if the band has a nodata value
 * @param nodataval : nodata value for the new band
 *
 * @return a new rt_band or NULL on error
 */
rt_band rt_band_reclass_exact(rt_band srcband, rt_reclassmap map, uint32_t hasnodata, double nodataval);

/*- rt_raster --------------------------------------------------------*/

/**
 * Construct a raster with given dimensions.
 *
 * Transform will be set to identity.
 * Will contain no bands.
 *
 * @param width : number of pixel columns
 * @param height : number of pixel rows
 *
 * @return an rt_raster or NULL if out of memory
 */
rt_raster rt_raster_new(uint32_t width, uint32_t height);

/**
 * Construct an empty (0-band) raster aligned to the oriented bounding rectangle
 * of a 2D geometry at the given positive pixel sizes.
 *
 * Uses the edges of a 4-vertex orthogonal polygon directly and falls back to
 * GEOSMinimumRotatedRectangle for general geometries. The column axis points
 * along the longer edge with right-side-up handedness (ux > 0, or ux == 0 and
 * uy >= 0), and the row axis is (uy, -ux). Dimensions are floored to stay inside
 * the oriented rectangle and centered symmetrically. Returns a 0x0 raster for
 * empty, degenerate, or sub-pixel geometries.
 *
 * @param geom : input geometry (2D coordinates are used)
 * @param px : positive finite column pixel size
 * @param py : positive finite row pixel size
 * @param srid : SRID for the returned raster
 *
 * @return an rt_raster or NULL on error
 */
rt_raster rt_raster_new_from_geom(const LWGEOM *geom, double px, double py, int32_t srid);

/**
 * Construct an rt_raster from a binary WKB representation
 *
 * @param wkb : an octet stream
 * @param wkbsize : size (in bytes) of the wkb octet stream
 *
 * @return an rt_raster or NULL on error (out of memory or
 *         malformed WKB).
 *
 */
rt_raster rt_raster_from_wkb(const uint8_t *wkb, uint32_t wkbsize);

/**
 * Construct an rt_raster from a binary WKB representation, rejecting invalid
 * endianness flags and trailing unparsed bytes.
 *
 * @param wkb : an octet stream
 * @param wkbsize : size (in bytes) of the wkb octet stream
 *
 * @return an rt_raster or NULL on error (out of memory or
 *         malformed WKB).
 *
 */
rt_raster rt_raster_from_wkb_strict(const uint8_t *wkb, uint32_t wkbsize);

/**
 * Construct an rt_raster from a text HEXWKB representation
 *
 * @param hexwkb : an hex-encoded stream
 * @param hexwkbsize : size (in bytes) of the hexwkb stream
 *
 * @return an rt_raster or NULL on error (out of memory or
 *         malformed WKB).
 *
 */
rt_raster rt_raster_from_hexwkb(const char *hexwkb, uint32_t hexwkbsize);

/**
 * Return this raster in WKB form
 *
 * @param raster : the raster
 * @param outasin : if TRUE, out-db bands are treated as in-db
 * @param wkbsize : will be set to the size of returned wkb form
 *
 * @return WKB of raster or NULL on error
 */
uint8_t *rt_raster_to_wkb(rt_raster raster, int outasin, uint32_t *wkbsize);

/**
 * Return this raster in HEXWKB form (null-terminated hex)
 *
 * @param raster : the raster
 * @param outasin : if TRUE, out-db bands are treated as in-db
 * @param hexwkbsize : will be set to the size of returned wkb form,
 *                     not including the null termination
 *
 * @return HEXWKB of raster or NULL on error
 */
char *rt_raster_to_hexwkb(rt_raster raster, int outasin, uint32_t *hexwkbsize);

/**
 * Release memory associated to a raster
 *
 * Note that this will not release data
 * associated to the band themselves (but only
 * the one associated with the pointers pointing
 * at them).
 *
 * @param raster : the raster to destroy
 */
void rt_raster_destroy(rt_raster raster);

/* Destroy a raster that owns its bands, such as a deserialized raster. */
void rt_raster_destroy_with_bands(rt_raster raster);

/* Get number of bands */
uint16_t rt_raster_get_num_bands(rt_raster raster);

/**
 * Return Nth band, or NULL if unavailable
 *
 * @param raster : the raster
 * @param bandNum : 0-based index of the band to return
 *
 * Return band at specified index or NULL if error
 */
rt_band rt_raster_get_band(rt_raster raster, int bandNum);

/* Get number of rows */
uint16_t rt_raster_get_width(rt_raster raster);

/* Get number of columns */
uint16_t rt_raster_get_height(rt_raster raster);

/**
 * Add band data to a raster.
 *
 * @param raster : the raster to add a band to
 * @param band : the band to add, ownership left to caller.
 *               Band dimensions are required to match with raster ones.
 * @param index : the position where to insert the new band (0 based)
 *
 * @return identifier (position) for the just-added raster, or -1 on error
 */
int rt_raster_add_band(rt_raster raster, rt_band band, int index);

/**
 * Generate a new inline band and add it to a raster.
 *
 * @param raster : the raster to add a band to
 * @param pixtype : the pixel type for the new band
 * @param initialvalue : initial value for pixels
 * @param hasnodata : indicates if the band has a nodata value
 * @param nodatavalue : nodata value for the new band
 * @param index : position to add the new band in the raster
 *
 * @return identifier (position) for the just-added raster, or -1 on error
 */
int rt_raster_generate_new_band(rt_raster raster,
				rt_pixtype pixtype,
				double initialvalue,
				uint32_t hasnodata,
				double nodatavalue,
				int index);

/** Add a band filled with its NODATA marker, returning its index or -1 on error. */
int rt_raster_generate_nodata_band(rt_raster raster, rt_pixtype pixtype, double nodata, int index);

/**
 * Set scale in projection units
 *
 * @param raster : the raster to set georeference of
 * @param scaleX : scale X in projection units
 * @param scaleY : scale Y height in projection units
 *
 * NOTE: doesn't recompute offsets
 */
void rt_raster_set_scale(rt_raster raster, double scaleX, double scaleY);

/**
 * Get scale X in projection units
 *
 * @param raster : the raster to get georeference of
 *
 * @return scale X in projection units
 */
double rt_raster_get_x_scale(rt_raster raster);

/**
 * Get scale Y in projection units
 *
 * @param raster : the raster to get georeference of
 *
 * @return scale Y in projection units
 */
double rt_raster_get_y_scale(rt_raster raster);

/**
 * Set insertion points in projection units
 *
 * @param raster : the raster to set georeference of
 * @param x : x ordinate of the upper-left corner of upper-left pixel,
 *            in projection units
 * @param y : y ordinate of the upper-left corner of upper-left pixel,
 *            in projection units
 */
void rt_raster_set_offsets(rt_raster raster, double x, double y);

/**
 * Get raster x offset, in projection units
 *
 * @param raster : the raster to get georeference of
 *
 * @return  x ordinate of the upper-left corner of upper-left pixel,
 *          in projection units
 */
double rt_raster_get_x_offset(rt_raster raster);

/**
 * Get raster y offset, in projection units
 *
 * @param raster : the raster to get georeference of
 *
 * @return  y ordinate of the upper-left corner of upper-left pixel,
 *          in projection units
 */
double rt_raster_get_y_offset(rt_raster raster);

/**
 * Set skews about the X and Y axis
 *
 * @param raster : the raster to set georeference of
 * @param skewX : skew about the x axis
 * @param skewY : skew about the y axis
 */
void rt_raster_set_skews(rt_raster raster, double skewX, double skewY);

/**
 * Get skew about the X axis
 *
 * @param raster : the raster to set georeference of
 * @return skew about the Y axis
 */
double rt_raster_get_x_skew(rt_raster raster);

/**
 * Get skew about the Y axis
 *
 * @param raster : the raster to set georeference of
 * @return skew about the Y axis
 */
double rt_raster_get_y_skew(rt_raster raster);

/**
 * Calculates and returns the physically significant descriptors embodied
 * in the geotransform attached to the provided raster.
 *
 * @param rast the raster containing the geotransform of interest
 * @param i_mag size of a pixel along the transformed i axis
 * @param j_mag size of a pixel along the transformed j axis
 * @param theta_i angle by which the raster is rotated (radians positive clockwise)
 * @param theta_ij angle from transformed i axis to transformed j axis
 * (radians positive counterclockwise)
 *
 */
void rt_raster_get_phys_params(rt_raster rast, double *i_mag, double *j_mag, double *theta_i, double *theta_ij);

/**
 * Calculates the geotransform coefficients and applies them to the
 * supplied raster. The coefficients will not be applied if there was an
 * error during the calculation.
 *
 * This method affects only the scale and skew coefficients. The offset
 * parameters are not changed.
 *
 * @param rast the raster in which the geotransform will be stored.
 * @param i_mag size of a pixel along the transformed i axis
 * @param j_mag size of a pixel along the transformed j axis
 * @param theta_i angle by which the raster is rotated (radians positive clockwise)
 * @param theta_ij angle from transformed i axis to transformed j axis
 * (radians positive counterclockwise)
 */
void rt_raster_set_phys_params(rt_raster rast, double i_mag, double j_mag, double theta_i, double theta_ij);

/**
 * Calculates the physically significant descriptors embodied in an
 * arbitrary geotransform. Always succeeds unless one or more of the
 * output pointers is set to NULL.
 *
 * @param xscale geotransform coefficient o_11
 * @param xskew geotransform coefficient o_12
 * @param yskew geotransform coefficient o_21
 * @param yscale geotransform coefficient o_22
 * @param i_mag size of a pixel along the transformed i axis
 * @param j_mag size of a pixel along the transformed j axis
 * @param theta_i angle by which the raster is rotated (radians positive clockwise)
 * @param theta_ij angle from transformed i axis to transformed j axis
 * (radians positive counterclockwise)
 */
void rt_raster_calc_phys_params(double xscale,
				double xskew,
				double yskew,
				double yscale,
				double *i_mag,
				double *j_mag,
				double *theta_i,
				double *theta_ij);

/**
 * Calculates the coefficients of a geotransform given the physically
 * significant parameters describing the transform. Will fail if any of the
 * result pointers is NULL, or if theta_ij has an illegal value (0 or PI).
 *
 * @param i_mag size of a pixel along the transformed i axis
 * @param j_mag size of a pixel along the transformed j axis
 * @param theta_i angle by which the raster is rotated (radians positive clockwise)
 * @param theta_ij angle from transformed i axis to transformed j axis
 * (radians positive counterclockwise)
 * @param xscale geotransform coefficient o_11
 * @param xskew geotransform coefficient o_12
 * @param yskew geotransform coefficient o_21
 * @param yscale geotransform coefficient o_22
 * @return 1 if the calculation succeeded, 0 if error.
 */
int rt_raster_calc_gt_coeff(double i_mag,
			    double j_mag,
			    double theta_i,
			    double theta_ij,
			    double *xscale,
			    double *xskew,
			    double *yskew,
			    double *yscale);

/**
 * Set raster's SRID
 *
 * @param raster : the raster to set SRID of
 * @param srid : the SRID to set for the raster
 */
void rt_raster_set_srid(rt_raster raster, int32_t srid);

/**
 * Get raster's SRID
 * @param raster : the raster to set SRID of
 *
 * @return the raster's SRID
 */
int32_t rt_raster_get_srid(rt_raster raster);

/**
 * Get 6-element array of raster inverse geotransform matrix
 *
 * @param raster : the raster to get matrix of
 * @param gt : optional input parameter, 6-element geotransform matrix
 * @param igt : output parameter, 6-element inverse geotransform matrix
 *
 * @return true if success, false if error
 */
bool rt_raster_get_inverse_geotransform_matrix(rt_raster raster, double *gt, double *igt);

/**
 * Get 6-element array of raster geotransform matrix
 *
 * @param raster : the raster to get matrix of
 * @param gt : output parameter, 6-element geotransform matrix
 */
void rt_raster_get_geotransform_matrix(rt_raster raster, double *gt);

/**
 * Set raster's geotransform using 6-element array
 *
 * @param raster : the raster to set matrix of
 * @param gt : input parameter, 6-element geotransform matrix
 *
 */
void rt_raster_set_geotransform_matrix(rt_raster raster, double *gt);

/**
 * Convert an xr, yr raster point to an xw, yw point on map
 *
 * @param raster : the raster to get info from
 * @param xr : the pixel's column
 * @param yr : the pixel's row
 * @param xw : output parameter, X ordinate of the geographical point
 * @param yw : output parameter, Y ordinate of the geographical point
 * @param gt : input/output parameter, 3x2 geotransform matrix
 *
 * @return true if success, false if error
 */
bool rt_raster_cell_to_geopoint(rt_raster raster, double xr, double yr, double *xw, double *yw, double *gt);

/**
 * Convert an xw, yw map point to a xr, yr raster point
 *
 * @param raster : the raster to get info from
 * @param xw : X ordinate of the geographical point
 * @param yw : Y ordinate of the geographical point
 * @param xr : output parameter, the pixel's column
 * @param yr : output parameter, the pixel's row
 * @param igt : input/output parameter, inverse geotransform matrix
 *
 * @return true if success, false if error
 */
bool rt_raster_geopoint_to_cell(rt_raster raster, double xw, double yw, double *xr, double *yr, double *igt);

/**
 * Convert an xw,yw map point to a xr,yr raster point
 *
 * @param raster : the raster to get info from
 * @param xw : X ordinate of the geographical point
 * @param yw : Y ordinate of the geographical point
 * @param xr : output parameter, the x ordinate in raster space
 * @param yr : output parameter, the y ordinate in raster space
 * @param igt : input/output parameter, inverse geotransform matrix
 *
 * @return true if success, false if error
 */
bool rt_raster_geopoint_to_rasterpoint(rt_raster raster, double xw, double yw, double *xr, double *yr, double *igt);

/** Return the integral source origin on the destination grid in the same CRS.
 * Saturate offsets outside the possible raster dimensions. */
bool rt_raster_copy_grid_offset(rt_raster dst, rt_raster src, int32_t cell[2]);

/** Tile grid in source pixel coordinates, with each start at or before zero. */
typedef struct {
	int start[2];
	int count[2];
	int size[2];
} rt_tile_grid;

/** Return the integral pixel coordinates of a world point, or false after an error. */
bool rt_tile_origin_cell(const double gt[6], const double origin[2], double cell[2]);

/** Partition dim into tiles at the requested cell phase, or false after an error. */
bool rt_tile_grid_init(rt_tile_grid *grid, const double cell[2], const int dim[2], const int size[2]);

/** Return whether a tile extends past any edge that is to be padded. */
bool rt_tile_grid_needs_padding(const rt_tile_grid *grid, const int dim[2], bool pad);

/** Compute the source intersection, its offset in the tile, and the tile dimensions. */
void rt_tile_grid_window(const rt_tile_grid *grid,
			 const int tile[2],
			 const int dim[2],
			 bool pad,
			 bool preserve_single_tile_size,
			 int origin[2],
			 int dst_offset[2],
			 int src_size[2],
			 int dst_size[2]);

/**
 * Get raster's convex hull.
 *
 * The convex hull is a 4 vertices (5 to be closed)
 * single ring polygon bearing the raster's rotation and using
 * projection coordinates.
 *
 * @param raster : the raster to get info from
 * @param **hull : pointer to convex hull
 *
 * @return true if success, false if error
 */
bool rt_raster_get_convex_hull(rt_raster raster, LWGEOM **hull);

/**
 * Get raster's envelope.
 *
 * The envelope is the minimum bounding rectangle of the raster
 *
 * @param raster : the raster to get envelope of
 * @param env : pointer to rt_envelope
 *
 * @return true if success, false if error
 */
bool rt_raster_get_envelope(rt_raster raster, rt_envelope *env);

/**
 * Get raster's envelope as a geometry
 *
 * @param raster : the raster to get info from
 * @param **env : pointer to envelope geom
 *
 * @return true if success, false if error
 */
bool rt_raster_get_envelope_geom(rt_raster raster, LWGEOM **env);

/**
 * Bounds in the pixel grid of the first tile. The limits are pixel edges,
 * so a tile at the origin spans (0, 0) to (width, height). Taking minima
 * and maxima here preserves the grid orientation and includes missing tiles.
 * Only the final corners need transforming back to world coordinates.
 */
typedef struct rt_raster_extent_state_t {
	int32_t srid;
	int32_t initialized;
	double gt[6];
	double igt[6];
	int64_t min_col;
	int64_t max_col;
	int64_t min_row;
	int64_t max_row;
} rt_raster_extent_state;

bool rt_raster_extent_add(rt_raster_extent_state *state, rt_raster rast, char *reason, size_t reason_len);

bool
rt_raster_extent_merge(rt_raster_extent_state *dst, const rt_raster_extent_state *src, char *reason, size_t reason_len);

bool rt_raster_extent_to_geom(const rt_raster_extent_state *state, LWGEOM **geom);

/**
 * Transform a geometry from continuous 1-based raster coordinates (column, row)
 * to world coordinates using the raster's geotransform.
 *
 * Input geometry must have SRID_UNKNOWN (0); output receives the raster's SRID.
 * Non-similarity geotransforms reject geometries containing circular arcs.
 *
 * @param raster : the raster providing geotransform and target SRID
 * @param geom_in : input geometry in 1-based raster coordinates (not mutated)
 * @param geom_out : output transformed geometry
 * @param reason : optional buffer for human-readable error message
 * @param reason_len : size of reason buffer
 *
 * @return true on success, false on error
 */
bool
rt_raster_raster_to_world(rt_raster raster, const LWGEOM *geom_in, LWGEOM **geom_out, char *reason, size_t reason_len);

/**
 * Transform a geometry from world coordinates to continuous 1-based raster
 * coordinates (column, row) using the inverse of the raster's geotransform.
 *
 * Input geometry SRID must match the raster's SRID; output has SRID_UNKNOWN (0).
 * Non-similarity geotransforms reject geometries containing circular arcs.
 *
 * @param raster : the raster providing geotransform and expected SRID
 * @param geom_in : input geometry in world coordinates (not mutated)
 * @param geom_out : output transformed geometry
 * @param reason : optional buffer for human-readable error message
 * @param reason_len : size of reason buffer
 *
 * @return true on success, false on error
 */
bool
rt_raster_world_to_raster(rt_raster raster, const LWGEOM *geom_in, LWGEOM **geom_out, char *reason, size_t reason_len);

/**
 * Retrieve a point value from the raster using a world coordinate
 * and bilinear interpolation.
 *
 * @param band : the band to read for values
 * @param xr : x unrounded raster coordinate
 * @param yr : y unrounded raster coordinate
 * @param r_value : return pointer for point value
 * @param r_nodata : return pointer for if this is a nodata
 *
 * @return false on error, otherwise true
 */
bool rt_band_get_pixel_bilinear(rt_band band, double xr, double yr, double *r_value, bool *r_nodata);

typedef enum
{
	RT_NEAREST,
	RT_NEAREST_UL,
	RT_NEAREST_UR,
	RT_NEAREST_LL,
	RT_NEAREST_LR,
	RT_BILINEAR
} rt_resample_type;

/**
 * Retrieve a point value from the raster using a world coordinate
 * and selected resampling method.
 *
 * @param band : the band to read for values
 * @param xr : x unrounded raster coordinate
 * @param yr : y unrounded raster coordinate
 * @param resample : algorithm for reading raster
 * @param r_value : return pointer for point value
 * @param r_nodata : return pointer for if this is a nodata
 *
 * @return false on error, otherwise true
 */
bool rt_band_get_pixel_resample(rt_band band,
				double xr,
				double yr,
				rt_resample_type resample,
				double *r_value,
				bool *r_nodata);

/**
 * Copy values from a raster to the points on a geometry
 * using the requested interpolation type.
 * and selected interpolation.
 *
 * @param raster : the raster to read for values
 * @param bandnum : the band number to read from
 * @param dim : the geometry dimension to copy values into 'Z' or 'M'
 * @param resample : algorithm for reading raster (nearest or bilinear)
 * @param lwgeom_in : the input geometry
 * @param lwgeom_out : pointer for the output geometry
 *
 * @return false on error, otherwise true
 */
bool rt_raster_copy_to_geometry(rt_raster raster,
				uint32_t bandnum,
				char dim, /* 'Z' or 'M' */
				rt_resample_type resample,
				const LWGEOM *lwgeom_in,
				LWGEOM **lwgeom_out);

/**
 * Get raster perimeter
 *
 * The perimeter is a 4 vertices (5 to be closed)
 * single ring polygon bearing the raster's rotation and using
 * projection coordinates.
 *
 * @param raster : the raster to get info from
 * @param nband : the band for the perimeter. 0-based
 * @param **perimeter : pointer to perimeter
 *
 * @return true if success, false if error
 */
bool rt_raster_get_perimeter(rt_raster raster, int nband, LWGEOM **perimeter);

/*
 * Compute skewed extent that covers unskewed extent.
 *
 * @param extent : unskewed extent of type rt_envelope
 * @param skew   : pointer to 2-element array {skew_x, skew_y}
 * @param scale  : pointer to 2-element array {fabs(scale_x), fabs(scale_y)}
 *
 * @return skewed raster whose extent covers unskewed extent, NULL on error
 */
rt_raster rt_raster_compute_skewed_raster(rt_envelope extent, double *skew, double *scale);

/**
 * Get a raster pixel as a polygon.
 *
 * The pixel shape is a 4 vertices (5 to be closed) single
 * ring polygon bearing the raster's rotation
 * and using projection coordinates
 *
 * @param raster : the raster to get pixel from
 * @param x : the column number
 * @param y : the row number
 *
 * @return the pixel polygon, or NULL on error.
 *
 */
LWPOLY *rt_raster_pixel_as_polygon(rt_raster raster, int x, int y);

/**
 * Get a raster pixel centroid point.
 *
 * @param raster : the raster to get pixel from
 * @param x : the column number
 * @param y : the row number
 *
 * @return the pixel centroid point, or NULL on error.
 */
LWPOINT *rt_raster_pixel_as_centroid_point(rt_raster rast, int x, int y);

/**
 * Get a raster as a surface (multipolygon).  If a band is specified,
 * those pixels with value (not NODATA) contribute to the area
 * of the output multipolygon.
 *
 * @param raster : the raster to convert to a multipolygon
 * @param nband : the 0-based band of raster rast to use
 *   if value is less than zero, bands are ignored.
 * @param **surface : raster as a surface (multipolygon).
 *   if all pixels are NODATA, NULL is set
 *
 * @return true on success, false on error
 */
bool rt_raster_surface(rt_raster raster, int nband, LWMPOLY **surface);

/**
 * Returns a set of "geomval" value, one for each group of pixel
 * sharing the same value for the provided band.
 *
 * A "geomval" value is a complex type composed of a geometry
 * in LWPOLY representation (one for each group of pixel sharing
 * the same value) and the value associated with this geometry.
 *
 * @param raster : the raster to get info from.
 * @param nband : the band to polygonize. 0-based
 * @param exclude_nodata_value : if non-zero, ignore nodata values
 * to check for pixels with value
 *
 * @return A set of "geomval" values, one for each group of pixels
 * sharing the same value for the provided band. The returned values are
 * LWPOLY geometries.
 */
rt_geomval rt_raster_gdal_polygonize(rt_raster raster, int nband, int exclude_nodata_value, int *pnElements);

/**
 * Return this raster in serialized form.
 * Memory (band data included) is copied from rt_raster.
 *
 * Serialized form is documented in doc/RFC1-SerializedFormat.
 */
void *rt_raster_serialize(rt_raster raster);

/**
 * Return a raster from a serialized form.
 *
 * Serialized form is documented in doc/RFC1-SerializedFormat.
 *
 * NOTE: the raster will contain pointer to the serialized
 * form (including band data), which must be kept alive.
 */
rt_raster rt_raster_deserialize(void *serialized, int header_only);

/**
 * Return a raster from a serialized form with an explicit input length.
 * Use this for data received from an untrusted boundary.
 */
rt_raster rt_raster_deserialize_with_size(const void *serialized, size_t serialized_size, int header_only);

/**
 * Return a raster from a PostgreSQL varlena datum with its authoritative
 * allocated length. The first datum word is PostgreSQL's length encoding,
 * not a plain serialized-raster size.
 */
rt_raster rt_raster_deserialize_pgraster(const void *serialized, size_t serialized_size, int header_only);

/* Return false on overflow and leave result untouched. */
bool rt_util_size_mul(size_t left, size_t right, size_t *result);
/* Accumulate up to limit, leaving size unchanged on failure. */
bool rt_util_size_add(size_t *size, size_t add, size_t limit);
/* Convert a size validated by the caller or a distance between ordered pointers. */
static inline size_t
rt_util_size_from_signed(intmax_t value)
{
	assert(value >= 0);
	return (size_t)value;
}
/* Check the inline band payload against limit. Pixel width comes from rt_pixtype_size_for. */
bool rt_band_data_size(const char *caller, uint16_t width, uint16_t height, int pixbytes, size_t limit, size_t *size);

/**
 * Return TRUE if the raster is empty. i.e. is NULL, width = 0 or height = 0
 *
 * @param raster : the raster to get info from
 *
 * @return TRUE if the raster is empty, FALSE otherwise
 */
int rt_raster_is_empty(rt_raster raster);

/**
 * Return TRUE if the raster has a band of this number.
 *
 * @param raster : the raster to get info from
 * @param nband : the band number. 0-based
 *
 * @return TRUE if the raster has a band of this number, FALSE otherwise
 */
int rt_raster_has_band(rt_raster raster, int nband);

/**
 * Copy one band from one raster to another.  Bands are duplicated from
 * fromrast to torast using rt_band_duplicate.  The caller will need
 * to ensure that the copied band's data or path remains allocated
 * for the lifetime of the copied bands.
 *
 * @param torast : raster to copy band to
 * @param fromrast : raster to copy band from
 * @param fromindex : index of band in source raster, 0-based
 * @param toindex : index of new band in destination raster, 0-based
 *
 * @return The band index of the second raster where the new band is copied.
 *   -1 if error
 */
int rt_raster_copy_band(rt_raster torast, rt_raster fromrast, int fromindex, int toindex);

/**
 * Construct a new rt_raster from an existing rt_raster and an array
 * of band numbers
 *
 * @param raster : the source raster
 * @param bandNums : array of band numbers to extract from source raster
 *                   and add to the new raster (0 based)
 * @param count : number of elements in bandNums
 *
 * @return a new rt_raster or NULL on error
 */
rt_raster rt_raster_from_band(rt_raster raster, uint32_t *bandNums, int count);

/**
 * Replace band at provided index with new band
 *
 * @param raster: raster of band to be replaced
 * @param band : new band to add to raster
 * @param index : index of band to replace (0-based)
 *
 * @return NULL on error or replaced band
 */
rt_band rt_raster_replace_band(rt_raster raster, rt_band band, int index);

/**
 * Clone an existing raster
 *
 * @param raster : raster to clone
 * @param deep : flag indicating if bands should be cloned
 *
 * @return a new rt_raster or NULL on error
 */
rt_raster rt_raster_clone(rt_raster raster, uint8_t deep);

/**
 * Return formatted GDAL raster from raster
 *
 * @param raster : the raster to convert
 * @param srs : the raster's coordinate system in OGC WKT
 * @param format : format to convert to. GDAL driver short name
 * @param options : list of format creation options. array of strings
 * @param gdalsize : will be set to the size of returned bytea
 *
 * @return formatted GDAL raster.  the calling function is responsible
 *   for freeing the returned data using CPLFree()
 */
uint8_t *rt_raster_to_gdal(rt_raster raster, const char *srs, char *format, char **options, uint64_t *gdalsize);

/**
 * Returns a set of available GDAL drivers
 *
 * @param drv_count : number of GDAL drivers available
 * @param cancc : if non-zero, filter drivers to only those
 *   with support for CreateCopy and VirtualIO
 *
 * @return set of "gdaldriver" values of available GDAL drivers
 */
rt_gdaldriver rt_raster_gdal_drivers(uint32_t *drv_count, uint8_t cancc);

/**
 * Return GDAL dataset using GDAL MEM driver from raster
 *
 * @param raster : raster to convert to GDAL MEM
 * @param srs : the raster's coordinate system in OGC WKT
 * @param bandNums : array of band numbers to extract from raster
 *   and include in the GDAL dataset (0 based)
 * @param excludeNodataValues : array of zero, nonzero where if non-zero,
 *   ignore nodata values for the band
 * to check for pixels with value
 * @param count : number of elements in bandNums and exclude_nodata_values
 * @param rtn_drv : is set to the GDAL driver object
 * @param destroy_rtn_drv : if non-zero, caller must destroy the MEM driver
 *
 * @return GDAL dataset using GDAL MEM driver
 */
GDALDatasetH rt_raster_to_gdal_mem(rt_raster raster,
				   const char *srs,
				   uint32_t *bandNums,
				   int *excludeNodataValues,
				   int count,
				   GDALDriverH *rtn_drv,
				   int *destroy_rtn_drv);

/*
 * Generate contour vectors from a raster input
 */
struct rt_contour_t {
	GSERIALIZED *geom;
	double elevation;
	int id;
};

/**
 * Return palloc'ed list of contours.
 * @param src_raster : raster to generate contour from
 * @param options : CSList of OPTION=VALUE strings for the
 *   contour routine, see
 * https://gdal.org/api/gdal_alg.html?highlight=contour#_CPPv419GDALContourGenerate15GDALRasterBandHddiPdidPvii16GDALProgressFuncPv
 * @param src_srs : Coordinate reference system string for raster
 * @param ncontours : Output parameter for length of contour list
 * @param contours : palloc'ed list of contours, caller to free
 */
int rt_raster_gdal_contour(
    /* input parameters */
    rt_raster src_raster,
    int src_band,
    int src_srid,
    const char *src_srs,
    double contour_interval,
    double contour_base,
    int fixed_level_count,
    double *fixed_levels,
    int polygonize,
    /* output parameters */
    size_t *ncontours,
    struct rt_contour_t **contours);

/**
 * Return a raster from a GDAL dataset
 *
 * @param ds : the GDAL dataset to convert to a raster
 *
 * @return raster or NULL
 */
rt_raster rt_raster_from_gdal_dataset(GDALDatasetH ds);

/**
 * Return a warped raster using GDAL Warp API
 *
 * @param raster : raster to transform
 * @param src_srs : the raster's coordinate system in OGC WKT
 * @param dst_srs : the warped raster's coordinate system in OGC WKT
 * @param scale_x : the x size of pixels of the warped raster's pixels in
 *   units of dst_srs
 * @param scale_y : the y size of pixels of the warped raster's pixels in
 *   units of dst_srs
 * @param width : the number of columns of the warped raster.  note that
 *   width/height CANNOT be used with scale_x/scale_y
 * @param height : the number of rows of the warped raster.  note that
 *   width/height CANNOT be used with scale_x/scale_y
 * @param ul_xw : the X value of upper-left corner of the warped raster in
 *   units of dst_srs
 * @param ul_yw : the Y value of upper-left corner of the warped raster in
 *   units of dst_srs
 * @param grid_xw : the X value of point on a grid to align warped raster
 *   to in units of dst_srs
 * @param grid_yw : the Y value of point on a grid to align warped raster
 *   to in units of dst_srs
 * @param skew_x : the X skew of the warped raster in units of dst_srs
 * @param skew_y : the Y skew of the warped raster in units of dst_srs
 * @param resample_alg : the resampling algorithm
 * @param max_err : maximum error measured in input pixels permitted
 *   (0.0 for exact calculations)
 *
 * @return the warped raster or NULL
 */
rt_raster rt_raster_gdal_warp(rt_raster raster,
			      const char *src_srs,
			      const char *dst_srs,
			      double *scale_x,
			      double *scale_y,
			      int *width,
			      int *height,
			      double *ul_xw,
			      double *ul_yw,
			      double *grid_xw,
			      double *grid_yw,
			      double *skew_x,
			      double *skew_y,
			      GDALResampleAlg resample_alg,
			      double max_err);

/* Warp to the reference raster's dimensions and affine transform. */
rt_raster rt_raster_gdal_warp_to_grid(rt_raster raster,
				      rt_raster grid,
				      const char *src_srs,
				      const char *dst_srs,
				      GDALResampleAlg resample_alg,
				      double max_err);

/**
 * Return a raster of the provided geometry
 *
 * @param wkb : WKB representation of the geometry to convert
 * @param wkb_len : length of the WKB representation of the geometry
 * @param srs : the geometry's coordinate system in OGC WKT
 * @param num_bands : number of bands in the output raster
 * @param pixtype : data type of each band
 * @param init : array of values to initialize each band with
 * @param value : array of values for pixels of geometry
 * @param nodata : array of nodata values for each band
 * @param hasnodata : array flagging the presence of nodata for each band
 * @param width : the number of columns of the raster
 * @param height : the number of rows of the raster
 * @param scale_x : the pixel width of the raster
 * @param scale_y : the pixel height of the raster
 * @param ul_xw : the X value of upper-left corner of the raster
 * @param ul_yw : the Y value of upper-left corner of the raster
 * @param grid_xw : the X value of point on grid to align raster to
 * @param grid_yw : the Y value of point on grid to align raster to
 * @param skew_x : the X skew of the raster
 * @param skew_y : the Y skew of the raster
 * @param options : array of options.  only option is "ALL_TOUCHED"
 *
 * @return the raster of the provided geometry or NULL
 */
rt_raster rt_raster_gdal_rasterize(const unsigned char *wkb,
				   uint32_t wkb_len,
				   const char *srs,
				   uint32_t num_bands,
				   rt_pixtype *pixtype,
				   double *init,
				   double *value,
				   double *nodata,
				   uint8_t *hasnodata,
				   int *width,
				   int *height,
				   double *scale_x,
				   double *scale_y,
				   double *ul_xw,
				   double *ul_yw,
				   double *grid_xw,
				   double *grid_yw,
				   double *skew_x,
				   double *skew_y,
				   char **options);

/**
 * Burn a WKB geometry across the first nvals bands of a raster in place.
 *
 * @param rast : target raster whose band data is modified in place
 * @param wkb : WKB representation of the geometry to burn
 * @param wkb_len : byte length of the WKB geometry
 * @param nvals : number of leading bands to update (1 .. numBands)
 * @param vals : array of nvals pixel values to write
 * @param val_is_null : array of nvals flags; true writes band NODATA (or skips if none)
 * @param keep_nodata : if true, skip pixels that are currently NODATA in that band
 * @param touched : if true, enable GDAL ALL_TOUCHED=TRUE rasterization
 *
 * @return true on success (including empty or non-overlapping geometry/raster),
 *   false after raising an error via rterror()
 */
bool rt_raster_burn_geom(rt_raster rast,
			 const unsigned char *wkb,
			 uint32_t wkb_len,
			 uint32_t nvals,
			 const double *vals,
			 const bool *val_is_null,
			 bool keep_nodata,
			 bool touched);

/* Blend modes for raster compositing */
typedef enum
{
	RT_BLEND_OVER = 0,
	RT_BLEND_MULTIPLY,
	RT_BLEND_SCREEN,
	RT_BLEND_OVERLAY,
	RT_BLEND_SOFT_LIGHT,
	RT_BLEND_ADD,
	RT_BLEND_MIN_BAND,
	RT_BLEND_MAX_BAND
} rt_blend_mode;

/**
 * Parse a blend mode name (case-insensitive) into an rt_blend_mode value.
 *
 * Supported names: 'over', 'multiply', 'screen', 'overlay', 'soft_light', 'add',
 * 'min_band', 'max_band'.
 *
 * @param str  : NUL-terminated blend mode name
 * @param mode : output parameter receiving parsed blend mode
 *
 * @return true on success, false if str or mode is NULL or name is unknown
 */
bool rt_blend_mode_from_string(const char *str, rt_blend_mode *mode);

/**
 * Allocate and initialize per-band validity masks (1 = valid pixel,
 * 0 = empty/NODATA) from rast so multi-layer compositing tracks validity
 * without mutating band pixel types or colliding with NODATA sentinels.
 *
 * @param rast            : source canvas raster
 * @param valid_masks_out : receives array of numBands masks (each w * h bytes)
 *
 * @return true on success, false after raising an error via rterror()
 */
bool rt_raster_composite_init_valid_masks(rt_raster rast, uint8_t ***valid_masks_out);

/**
 * Free an array of per-band validity masks returned by
 * rt_raster_composite_init_valid_masks() or
 * rt_raster_composite_expand_masked().
 *
 * @param valid_masks : mask array (may be NULL)
 * @param nbands      : number of bands
 */
void rt_raster_composite_free_valid_masks(uint8_t **valid_masks, uint16_t nbands);

/**
 * Expand dst raster to the union grid extent of dst and src if src extends
 * beyond dst. If src lies completely within dst or either raster is empty or
 * bandless, *out_rast is set to dst without allocating a new raster.
 *
 * @param dst      : current canvas raster
 * @param src      : incoming aligned layer raster
 * @param out_rast : receives either dst (unchanged) or a newly allocated raster
 *                   covering the union extent with dst pixels copied into place
 *
 * @return true on success, false after raising an error via rterror()
 */
bool rt_raster_composite_expand(rt_raster dst, rt_raster src, rt_raster *out_rast);

/**
 * Expand dst raster and its per-band validity masks to the union grid extent
 * of dst and src without promoting pixel types or synthesizing in-band NODATA
 * sentinels during accumulation.
 *
 * @param dst           : current canvas raster
 * @param src           : incoming aligned layer raster
 * @param valid_masks   : current per-band validity masks (length dst nbands)
 * @param out_rast      : receives dst (unchanged) or newly allocated union raster
 * @param new_valid_out : receives valid_masks (unchanged) or newly allocated
 *                        union validity masks
 *
 * @return true on success, false after raising an error via rterror()
 */
bool rt_raster_composite_expand_masked(rt_raster dst,
				       rt_raster src,
				       uint8_t *const *valid_masks,
				       rt_raster *out_rast,
				       uint8_t ***new_valid_out);

/**
 * Composite src raster onto aligned dst raster in place over their pixel
 * intersection using the specified blend mode, opacity, and edge feathering.
 *
 * @param dst     : target raster modified in place
 * @param src     : source layer raster (same alignment and SRID as dst)
 * @param mode    : Porter-Duff / W3C blend mode, or quality-guided seam mode
 *                  (RT_BLEND_MIN_BAND / RT_BLEND_MAX_BAND) using the last band
 *                  as a per-pixel score (requires at least 2 bands)
 * @param opacity : layer opacity in [0.0, 1.0]
 * @param feather : distance-transform edge/seam feather width in pixels (>= 0.0)
 *
 * @return true on success (including empty, 0-band, or disjoint rasters),
 *   false after raising an error via rterror()
 */
bool rt_raster_composite(rt_raster dst, rt_raster src, rt_blend_mode mode, double opacity, double feather);

/* Normalization methods for ST_RadiometricNormalize */
typedef enum
{
	RT_RADNORM_LINEAR = 0,
	RT_RADNORM_MEAN_STD = 1,
	RT_RADNORM_HISTOGRAM = 2
} rt_radnorm_method;

/**
 * Parse a radiometric normalization method name (case-insensitive).
 *
 * Supported names: 'linear', 'mean_std', 'histogram'.
 *
 * @param str    : NUL-terminated method name
 * @param method : output parameter receiving parsed method
 *
 * @return true on success, false if str or method is NULL or name is unknown
 */
bool rt_radnorm_method_from_string(const char *str, rt_radnorm_method *method);

/**
 * Check whether a pixel type is supported for selected bands in
 * rt_raster_radiometric_normalize().
 *
 * Supported types: 8BSI, 8BUI, 16BSI, 16BUI, 32BSI, 32BUI, 16BF, 32BF, 64BF.
 */
bool rt_radnorm_is_supported_pixtype(rt_pixtype pixtype);

/**
 * Validate finiteness and invert a 6-element GDAL geotransform without
 * emitting rterror().
 *
 * @param gt  : input 6-element geotransform
 * @param igt : optional output 6-element inverse geotransform
 *
 * @return true if finite and invertible, false otherwise
 */
bool rt_radnorm_invert_geotransform(const double gt[6], double igt[6]);

/**
 * Radiometrically normalize selected bands of rast against ref over their
 * spatial overlap.
 *
 * Unselected bands, geotransform, SRID, dimensions, pixel types, and NODATA
 * flags/values of rast are preserved verbatim. When no valid overlap pixels
 * exist for a band, that band is left unchanged.
 *
 * @param rast     : input raster to normalize (not modified)
 * @param ref      : reference raster providing target radiometry
 * @param method   : normalization method (linear, mean_std, histogram)
 * @param bands    : optional 1-based band indices (NULL = 1..min(nbands))
 * @param nbands   : number of entries in bands (ignored when bands is NULL)
 * @param out_rast : receives newly allocated normalized raster on success
 *
 * @return true on success, false on error or interrupt
 */
bool rt_raster_radiometric_normalize(rt_raster rast,
				     rt_raster ref,
				     rt_radnorm_method method,
				     const int32_t *bands,
				     uint32_t nbands,
				     rt_raster *out_rast);

/**
 * Remove atmospheric haze veil from a 3-band RGB or 4-band RGBA raster (8BUI or
 * 16BUI) in linear light.
 *
 * When range_rast is NULL, runs blind mode using an Angstrom-monotonic
 * per-channel dark channel prior smoothed with a luminance-guided box filter,
 * 8-bit 3x3 neighborhood anti-banding dequantization (when radius > 0),
 * highlight taper, and geometric-mean transmission recovery.
 *
 * When range_rast is non-NULL, requires an exact grid match (dimensions, SRID,
 * and signed affine geotransform) and fits a deterministic Beer-Lambert model
 * in linear light with hybrid range-envelope fallback when the scene does not
 * support a well-conditioned unconstrained fit.
 *
 * When a 4th band (alpha) is present it is copied verbatim. NODATA pixels in
 * any RGB band are preserved verbatim.
 *
 * @param src              : input raster (3-band RGB or 4-band RGBA, 8BUI/16BUI)
 * @param strength         : haze removal strength in [0.0, 1.0]
 * @param min_transmission : lower bound on transmission in [1e-6, 1.0]
 * @param radius           : dark-channel and smoothing filter radius (>= 0)
 * @param range_rast       : optional aligned range/distance raster, or NULL
 * @param range_band       : 0-based band index into range_rast (ignored when NULL)
 *
 * @return newly allocated rt_raster on success, or NULL after calling rterror()
 */
rt_raster rt_raster_dehaze(rt_raster src,
			   double strength,
			   double min_transmission,
			   int32_t radius,
			   rt_raster range_rast,
			   int32_t range_band);

/**
 * Composite src raster onto aligned dst raster in place using explicit
 * per-band destination validity masks so valid pixels never collide with
 * declared or synthesized NODATA values during accumulation.
 *
 * @param dst             : target raster modified in place
 * @param src             : source layer raster (same alignment and SRID as dst)
 * @param mode            : blend mode or quality-guided seam mode
 * @param opacity         : layer opacity in [0.0, 1.0]
 * @param feather         : distance-transform edge/seam feather width (>= 0.0)
 * @param dst_valid_masks : per-band validity masks (length dst nbands), updated
 *                          in place for written pixels
 *
 * @return true on success, false after raising an error via rterror()
 */
bool rt_raster_composite_masked(rt_raster dst,
				rt_raster src,
				rt_blend_mode mode,
				double opacity,
				double feather,
				uint8_t *const *dst_valid_masks);

/**
 * Materialize per-band NODATA sentinels onto rast from valid_masks without
 * destroying rast's validity invariants across repeated window-aggregate calls.
 * When any band requires metadata changes or promotion (only if gaps remain and
 * every representable value in the band's domain is occupied), returns a newly
 * allocated raster in *out_rast; otherwise fills gap cells in place and sets
 * *out_rast = rast.
 *
 * @param rast        : accumulated canvas raster
 * @param valid_masks : per-band validity masks (length rast nbands)
 * @param out_rast    : receives rast or a newly allocated finalized raster
 *
 * @return true on success, false after raising an error via rterror()
 */
bool rt_raster_composite_finalize_masked(rt_raster rast, uint8_t *const *valid_masks, rt_raster *out_rast);

/**
 * Burn and alpha-blend a WKB geometry across the first nvals bands of rast in place.
 *
 * When opacity == 1.0 and antialias is false, delegates directly to rt_raster_burn_geom().
 * Otherwise computes per-pixel coverage over the geometry's clipped pixel bounding box
 * (at 4x4 subpixel resolution when antialias is true) and blends valid destination pixels
 * using effective alpha = coverage * opacity.
 *
 * @param rast : destination raster modified in place
 * @param wkb : OGC WKB geometry buffer (2D)
 * @param wkb_len : byte length of the WKB geometry
 * @param nvals : number of leading bands to update (1 .. numBands)
 * @param vals : array of nvals pixel values to blend/write
 * @param val_is_null : array of nvals flags; true writes band NODATA when alpha >= 0.5
 * @param keep_nodata : if true, skip pixels that are currently NODATA in that band
 * @param touched : if true, enable GDAL ALL_TOUCHED=TRUE rasterization
 * @param opacity : finite blend factor in [0.0, 1.0]
 * @param antialias : if true, supersample 4x4 subpixels per destination pixel
 *
 * @return true on success (including empty or non-overlapping geometry/raster),
 *   false after raising an error via rterror()
 */
bool rt_raster_burn_geom_blend(rt_raster rast,
			       const unsigned char *wkb,
			       uint32_t wkb_len,
			       uint32_t nvals,
			       const double *vals,
			       const bool *val_is_null,
			       bool keep_nodata,
			       bool touched,
			       double opacity,
			       bool antialias);

/**
 * Return whether the rasters intersect. Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 * @return true if the rasters intersect; false otherwise or after a reported error
 */
bool rt_raster_intersects(rt_raster rast1, int nband1, rt_raster rast2, int nband2);

/**
 * Return whether the rasters overlap. Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 * @return true if the rasters overlap; false otherwise or after a reported error
 */
bool rt_raster_overlaps(rt_raster rast1, int nband1, rt_raster rast2, int nband2);

/**
 * Return whether rast1 contains rast2. Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 * @return true if rast1 contains rast2; false otherwise or after a reported error
 */
bool rt_raster_contains(rt_raster rast1, int nband1, rt_raster rast2, int nband2);

/**
 * Return whether rast1 properly contains rast2. Errors are raised with
 * rterror()
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 * @return true if rast1 properly contains rast2; false otherwise or after a reported error
 */
bool rt_raster_contains_properly(rt_raster rast1, int nband1, rt_raster rast2, int nband2);

/**
 * Return whether the rasters touch. Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 * @return true if the rasters touch; false otherwise or after a reported error
 */
bool rt_raster_touches(rt_raster rast1, int nband1, rt_raster rast2, int nband2);

/**
 * Return whether rast1 covers rast2. Errors are raised with rterror().
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 * @return true if rast1 covers rast2; false otherwise or after a reported error
 */
bool rt_raster_covers(rt_raster rast1, int nband1, rt_raster rast2, int nband2);

/**
 * Return whether rast1 is covered by rast2. Errors are raised with rterror();
 *
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 * @return true if rast1 is covered by rast2; false otherwise or after a reported error
 */
bool rt_raster_coveredby(rt_raster rast1, int nband1, rt_raster rast2, int nband2);

/**
 * Return whether rast1 is within the specified distance of rast2. Errors are
 * raised with rterror()
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 * @return true if within distance; false otherwise or after a reported error
 */
bool rt_raster_within_distance(rt_raster rast1, int nband1, rt_raster rast2, int nband2, double distance);

/**
 * Return whether rast1 is fully within the specified distance of rast2. Errors
 * are raised with rterror()
 *
 * @param rast1 : the first raster whose band will be tested
 * @param nband1 : the 0-based band of raster rast1 to use
 *   if value is less than zero, bands are ignored.
 *   if nband1 gte zero, nband2 must be gte zero
 * @param rast2 : the second raster whose band will be tested
 * @param nband2 : the 0-based band of raster rast2 to use
 *   if value is less than zero, bands are ignored
 *   if nband2 gte zero, nband1 must be gte zero
 * @return true if fully within distance; false otherwise or after a reported error
 */
bool rt_raster_fully_within_distance(rt_raster rast1, int nband1, rt_raster rast2, int nband2, double distance);

/*
 * Return whether the rasters are aligned. Errors are raised with rterror().
 *
 * @param rast1 : the first raster for alignment test
 * @param rast2 : the second raster for alignment test
 * @param reason : optional explanation of the result, set to NULL on error
 *
 * @return true if aligned; false otherwise or after a reported error
 */
bool rt_raster_same_alignment(rt_raster rast1, rt_raster rast2, char **reason);

/*
 * Return raster of computed extent specified extenttype applied
 * on two input rasters.  The raster returned should be freed by
 * the caller
 *
 * @param rast1 : the first raster
 * @param rast2 : the second raster
 * @param extenttype : type of extent for the output raster
 * @param *rtnraster : raster of computed extent
 * @param *offset : 4-element array indicating the X,Y offsets
 * for each raster. 0,1 for rast1 X,Y. 2,3 for rast2 X,Y.
 *
 * @return true if success, false if error
 */
bool rt_raster_from_two_rasters(rt_raster rast1,
				rt_raster rast2,
				rt_extenttype extenttype,
				rt_raster *rtnraster,
				double *offset);

/**
 * n-raster iterator.  Returns a raster with one band.
 * The raster returned should be freed by the caller
 *
 * @param itrset : set of rt_iterator objects.
 * @param itrcount : number of objects in itrset.
 * @param extenttype : type of extent for the output raster.
 * @param customextent : raster specifying custom extent.
 * is only used if extenttype is ET_CUSTOM.
 * @param pixtype : the desired pixel type of the output raster's band.
 * @param hasnodata : indicates if the band has nodata value
 * @param nodataval : the nodata value, will be appropriately
 * truncated to fit the pixtype size.
 * @param distancex : the number of pixels around the specified pixel
 * along the X axis
 * @param distancey : the number of pixels around the specified pixel
 * along the Y axis
 * @param *userarg : pointer to any argument that is passed as-is to callback.
 * @param *callback : callback function for actual processing of pixel values.
 * @param *rtnraster : return one band raster from iterator process
 *
 * The callback function _must_ have the following signature.
 *
 *    int FNAME(rt_iterator_arg arg, void *userarg, double *value, int *nodata)
 *
 * The callback function _must_ return zero (error) or non-zero (success)
 * indicating whether the function ran successfully.
 * The parameters passed to the callback function are as follows.
 *
 * - rt_iterator_arg arg : struct containing pixel values, NODATA flags and metadata
 * - void *userarg : NULL or calling function provides to rt_raster_iterator() for use by callback function
 * - double *value : value of pixel to be burned by rt_raster_iterator()
 * - int *nodata : 0 for a value, 1 for NODATA (falling back to minval when
 *   hasnodata is 0), or RT_ITERATOR_ENABLE_NODATA to request dynamic output
 *   NODATA with a collision-free representable sentinel selected after
 *   iteration. Mixing 1 and RT_ITERATOR_ENABLE_NODATA when hasnodata is 0
 *   is rejected.
 *
 * @return true on success, false on error
 */
bool rt_raster_iterator(rt_iterator itrset,
			uint16_t itrcount,
			rt_extenttype extenttype,
			rt_raster customextent,
			rt_pixtype pixtype,
			uint8_t hasnodata,
			double nodataval,
			uint16_t distancex,
			uint16_t distancey,
			rt_mask mask,
			void *userarg,
			int (*callback)(rt_iterator_arg arg, void *userarg, double *value, int *nodata),
			rt_raster *rtnraster);

typedef struct rt_raster_grid_t *rt_raster_grid;
struct rt_raster_grid_t {
	uint32_t count;
	uint16_t width;
	uint16_t height;
	rt_raster extent;
	rt_band *bands;
	int *band_width;
	int *band_height;
	bool *hasnodata;
	int64_t *offset_x;
	int64_t *offset_y;
};

/**
 * Validate alignment, compute output extent, and resolve band offsets for N rasters.
 * Sets *rtngrid to NULL when the resulting extent is empty or NULL.
 *
 * @return true on success, false on error
 */
bool rt_raster_grid_init(rt_iterator itrset,
			 uint16_t itrcount,
			 rt_extenttype extenttype,
			 rt_raster customextent,
			 const char *caller,
			 rt_raster_grid *rtngrid);

void rt_raster_grid_destroy(rt_raster_grid grid);

/** Return false to abort. Missing samples have value zero and a true NODATA flag. */
typedef bool (*rt_pixel_callback)(const double *vals,
				  const bool *nodata,
				  uint16_t count,
				  uint32_t x,
				  uint32_t y,
				  void *userarg,
				  double *out_val,
				  bool *out_nodata);

/**
 * Apply a callback in row order at zero-based output coordinates. If the callback
 * returns NODATA without a predefined marker, select one after writing all rows.
 * The caller owns the result. Return false and set *rtnraster to NULL on error.
 */
bool rt_raster_pixel_op(rt_iterator itrset,
			uint16_t itrcount,
			rt_extenttype extenttype,
			rt_raster customextent,
			rt_pixtype pixtype,
			uint8_t hasnodata,
			double nodataval,
			void *userarg,
			rt_pixel_callback callback,
			rt_raster *rtnraster);

/**
 * Returns a new raster with up to four 8BUI bands (RGBA) from
 * applying a colormap to the user-specified band of the
 * input raster.
 *
 * @param raster: input raster
 * @param nband: 0-based index of the band to process with colormap
 * @param colormap: rt_colormap object of colormap to apply to band
 *
 * @return new raster or NULL on error
 */
rt_raster rt_raster_colormap(rt_raster raster, int nband, rt_colormap colormap);

/**
 * Convolve a raster band with separable 1D kernels or a 2D kernel.
 *
 * @param src: source band
 * @param dst: destination band (must match src dimensions)
 * @param kx: horizontal 1D kernel (if separable) or row-major 2D kernel
 * @param ky: vertical 1D kernel (if separable, else NULL)
 * @param knull: optional row-major mask of skipped 2D kernel cells (NULL if none)
 * @param kwidth: kernel width (must be odd and > 0)
 * @param kheight: kernel height (must be odd and > 0)
 * @param separable: true to run separable 1D X/Y passes, false for 2D convolution
 * @param normalize: true to divide each pixel by total active weight
 *
 * @return true on success, false on error or interrupt
 */
bool rt_band_convolve(rt_band src,
		      rt_band dst,
		      const double *kx,
		      const double *ky,
		      const bool *knull,
		      uint16_t kwidth,
		      uint16_t kheight,
		      bool separable,
		      bool normalize);

/**
 * Convolve a band by accumulating weighted neighbor differences around each
 * pixel: out = (add_center ? center : 0) + scale * sum k(dy,dx) * (nbr - center),
 * substituting the center value for out-of-bounds or NODATA neighbors.
 *
 * @return true on success, false on overflow, NODATA exhaustion, error, or interrupt
 */
bool rt_band_convolve_centered(rt_band src,
			       rt_band dst,
			       const double *kernel,
			       uint16_t kwidth,
			       uint16_t kheight,
			       double scale,
			       bool add_center,
			       bool *overflowed,
			       bool *nodata_exhausted);

/**
 * Detect edges on a band using Sobel gradient magnitude or Canny hysteresis.
 *
 * @return true on success, false on overflow, 1BB+NODATA, error, or interrupt
 */
bool rt_band_edge_detect(rt_band src,
			 rt_band dst,
			 bool canny,
			 double low_threshold,
			 double high_threshold,
			 bool *overflowed,
			 bool *nodata_1bb);

typedef enum {
	RT_ELEV_SLOPE = 0,
	RT_ELEV_ASPECT,
	RT_ELEV_HILLSHADE,
	RT_ELEV_TPI,
	RT_ELEV_TRI,
	RT_ELEV_ROUGHNESS
} rt_elevation_op;

typedef enum {
	RT_ELEV_UNITS_DEGREES = 0,
	RT_ELEV_UNITS_RADIANS,
	RT_ELEV_UNITS_PERCENT
} rt_elevation_units;

typedef struct {
	rt_elevation_op op;
	rt_elevation_units units;
	double scale;
	double azimuth;
	double altitude;
	double max_bright;
	bool interpolate_nodata;
	bool multidirectional;
} rt_elevation_params;

/**
 * Compute a 3x3 DEM elevation derivative (slope, aspect, hillshade, TPI, TRI, or roughness).
 *
 * @return true on success, false on division by zero, 1BB+NODATA, error, or interrupt
 */
bool rt_band_elevation(rt_band src,
		       rt_band dst,
		       const double gt[6],
		       const rt_elevation_params *params,
		       bool *div_zero,
		       bool *nodata_1bb);

/**
 * Compute a 3x3 DEM elevation derivative onto a custom-extent destination band
 * mapped via dst(dx, dy) -> src(off_x + dx*step_xx + dy*step_yx, off_y + dx*step_xy + dy*step_yy).
 *
 * @return true on success, false on division by zero, 1BB+NODATA, error, or interrupt
 */
bool rt_band_elevation_extent(rt_band src,
			      rt_band dst,
			      const double gt[6],
			      int64_t off_x,
			      int64_t off_y,
			      int step_xx,
			      int step_xy,
			      int step_yx,
			      int step_yy,
			      const rt_elevation_params *params,
			      bool *div_zero,
			      bool *nodata_1bb);

/**
 * Reconstruct continuous sub-code values from a quantized integer raster using
 * deterministic fixed-point geodesic distance initialization and two projected
 * Jacobi passes while preserving exact original-code round-trip intervals and
 * pinning |delta q| >= 2 edges and optional nonzero protect mask cells.
 *
 * @param src : input raster (1 band 8BUI/16BSI/16BUI, or 3/4-band 8BUI/16BUI RGB/RGBA)
 * @param output_type : target pixel type (PT_32BF or PT_16BUI)
 * @param protect : optional single-band mask raster matching exact grid
 * @return new dequantized raster or NULL on error/interrupt
 */
rt_raster rt_raster_dequantize(rt_raster src, rt_pixtype output_type, rt_raster protect);

/**
 * Compute directional cast-shadow illumination on an elevation band by marching
 * rays along azimuth (degrees clockwise from North) up to max_distance (NULL
 * for full raster diagonal). Output values are in [0, max_bright], with
 * smoothstep transition over [horizon_deg - penumbra, horizon_deg + penumbra]
 * when penumbra > 0.
 *
 * @param src : source elevation band
 * @param dst : destination output band (same dimensions as src)
 * @param gt : 6-element geotransform matrix of src/dst raster
 * @param azimuth : sun azimuth in degrees clockwise from North
 * @param altitude : sun elevation angle in degrees [0, 90]
 * @param max_bright : illuminated output value (>= 0)
 * @param scale : horizontal-to-vertical unit scale (> 0)
 * @param penumbra : half-width of angular penumbra transition in degrees (>= 0)
 * @param max_distance : optional search distance in map units (NULL for full raster diagonal)
 * @param nodata_exhausted : optional output set true if dst pixel type lacks unused NODATA
 * @return true on success, false on invalid arguments, NODATA exhaustion, error, or interrupt
 */
bool rt_band_cast_shadow(rt_band src,
			 rt_band dst,
			 const double gt[6],
			 double azimuth,
			 double altitude,
			 double max_bright,
			 double scale,
			 double penumbra,
			 const double *max_distance,
			 bool *nodata_exhausted);

/**
 * Compute multi-direction Sky-View Factor (Zaksek et al. 2011:
 * 1 - mean(sin(horizon))) in [0, 1] on an elevation band by marching rays
 * across `directions` evenly spaced azimuths.
 *
 * @param src : source elevation band
 * @param dst : destination output band (same dimensions as src)
 * @param gt : 6-element geotransform matrix of src/dst raster
 * @param directions : number of azimuthal directions (>= 1)
 * @param max_distance : optional search distance in map units (NULL for full raster diagonal)
 * @param scale : horizontal-to-vertical unit scale (> 0)
 * @param nodata_exhausted : optional output set true if dst pixel type lacks unused NODATA
 * @return true on success, false on invalid arguments, NODATA exhaustion, error, or interrupt
 */
bool rt_band_sky_view_factor(rt_band src,
			     rt_band dst,
			     const double gt[6],
			     int32_t directions,
			     const double *max_distance,
			     double scale,
			     bool *nodata_exhausted);

typedef struct rt_ortho_camera_t {
	double cam_x;
	double cam_y;
	double cam_z;
	double yaw_deg;        /* clockwise from North (+Y) */
	double pitch_deg;      /* elevation from horizontal: -90 nadir, 0 horizon */
	double roll_deg;       /* clockwise around optical forward axis */
	double focal_px;       /* focal length in source pixels (> 0) */
	double max_pixel_size; /* max tangent-plane GSD per source pixel (0 = disable) */
	double out_pixel_size; /* output pixel size in DSM units (0 = DSM native grid) */
	rt_resample_type resample;
	bool check_occlusion;
	bool include_quality_bands; /* append PT_32BF gsd_perp_m, gsd_para_m, off_normal_deg, and slant_range
				       (NODATA=-1) */
	bool flip_x;                /* reflect the image horizontally after roll */
} rt_ortho_camera;

/**
 * Orthorectify a perspective camera raster onto a DSM using inverse projection,
 * optional terrain occlusion raymarching, and a ground-sampling-distance
 * threshold (max_pixel_size) that masks grazing/horizon pixels.
 */
rt_raster rt_raster_orthorectify(rt_raster src,
				 rt_raster dsm,
				 int dsm_band_idx,
				 const rt_ortho_camera *cam,
				 bool *failed,
				 char *err_msg,
				 size_t err_msg_sz);

typedef struct rt_correlate_result_t {
	double dx;
	double dy;
	double score;
	int64_t overlap_pixels;
	bool has_result;
} rt_correlate_result;

/**
 * Compute masked Normalized Cross-Correlation (NCC) between two raster bands
 * over integer pixel shifts in [-max_shift, +max_shift] in X and Y, with 2D
 * parabolic subpixel refinement around the best interior shift.
 *
 * Shift convention: positive (dx, dy) means features at (x, y) in rast1 appear
 * at (x + dx, y + dy) in rast2.
 *
 * @param rast1 : reference raster
 * @param rast2 : moving raster
 * @param max_shift : maximum absolute pixel shift (>= 0)
 * @param band1 : 0-based band index into rast1
 * @param band2 : 0-based band index into rast2
 * @param result : output correlation peak and overlap count
 * @return true on success (inspect result->has_result for valid peak), false
 *         on invalid arguments, OOM, or interrupt
 */
bool rt_raster_correlate(rt_raster rast1,
			 rt_raster rast2,
			 int32_t max_shift,
			 uint16_t band1,
			 uint16_t band2,
			 rt_correlate_result *result);

typedef struct rt_camera_pose_t
{
	double cam_x;
	double cam_y;
	double cam_z;
	double yaw_deg;
	double pitch_deg;
	double roll_deg;
	double focal_px;
	double k1;
	double rms_px;
} rt_camera_pose;

typedef struct rt_camera_gcp_t
{
	double u;
	double v;
	double x;
	double y;
	double z;
} rt_camera_gcp;

/**
 * Intersect a camera pixel ray with a DSM elevation band using O(1)-memory
 * direct 2D Amanatides-Woo DDA traversal, exact bilinear quad intersection,
 * and Newton refinement.
 *
 * Uses the upright pixel camera convention: yaw clockwise from North (+Y),
 * pitch elevation from horizontal (-90 nadir, 0 horizon), roll clockwise
 * around the optical forward axis, principal point at (width/2, height/2),
 * and Brown radial distortion k1.
 *
 * @param dsm : input DSM raster
 * @param dsm_band : 0-based elevation band index
 * @param cam : camera pose and intrinsics
 * @param u : horizontal pixel coordinate
 * @param v : vertical pixel coordinate
 * @param width : image width in pixels (> 0)
 * @param height : image height in pixels (> 0)
 * @param hit_out : set true if the ray hits valid terrain, false for sky/off-DSM/NODATA
 * @param x_out : world X coordinate of hit (when *hit_out is true)
 * @param y_out : world Y coordinate of hit (when *hit_out is true)
 * @param z_out : world Z coordinate of hit (when *hit_out is true)
 * @return true on success, false on invalid arguments, error, or interrupt
 */
bool rt_camera_ray(rt_raster dsm,
		   int32_t dsm_band,
		   const rt_camera_pose *cam,
		   double u,
		   double v,
		   uint32_t width,
		   uint32_t height,
		   bool *hit_out,
		   double *x_out,
		   double *y_out,
		   double *z_out);

/**
 * Solve camera resection (exterior orientation and optionally focal length and
 * radial distortion k1) from >= 4 matching 2D image / 3D world GCPs using
 * damped Levenberg-Marquardt with analytic Jacobians.
 *
 * @param gcps : array of GCP correspondences
 * @param ngcps : number of GCPs (>= 4)
 * @param width : image width in pixels (> 0)
 * @param height : image height in pixels (> 0)
 * @param has_initial_pos : true if initial->cam_{x,y,z} are supplied
 * @param has_initial_yaw : true if initial->yaw_deg is supplied
 * @param has_initial_pitch : true if initial->pitch_deg is supplied
 * @param has_initial_focal : true if initial->focal_px is supplied
 * @param solve_focal : true to refine focal_px
 * @param solve_distortion : true to refine k1
 * @param initial : initial values (roll_deg and k1 are always read)
 * @param pose_out : solved camera pose, intrinsics, and reprojection RMS (px)
 * @return true on success, false on invalid/degenerate inputs, failure, or interrupt
 */
bool rt_solve_camera(const rt_camera_gcp *gcps,
		     size_t ngcps,
		     uint32_t width,
		     uint32_t height,
		     bool has_initial_pos,
		     bool has_initial_yaw,
		     bool has_initial_pitch,
		     bool has_initial_focal,
		     bool solve_focal,
		     bool solve_distortion,
		     const rt_camera_pose *initial,
		     rt_camera_pose *pose_out);

#if POSTGIS_GEOS_VERSION >= 31400
/**
 * Calculates the fraction of each raster cell that is covered by a given geometry.
 *
 * This function serves as a wrapper around the GEOSGridIntersectionFractions C-API function.
 * It takes a PostGIS raster and a geometry, and returns a new single-band raster
 * where each pixel's value is a float between 0.0 and 1.0, representing the
 * fraction of that cell covered by the geometry.
 *
 * @param rast_in The input raster which defines the grid (dimensions and georeference).
 * @param geom The input geometry to compute intersections with.
 * @return A new single-band raster of pixel type PT_32BF on success, or NULL on failure.
 */
rt_raster rt_raster_intersection_fractions(const rt_raster rast_in, const LWGEOM *geom);
#endif

/*- utilities -------------------------------------------------------*/

/*
 * rt_core memory functions
 */
extern void *rtalloc(size_t size);
extern void *rtrealloc(void *mem, size_t size);
extern void rtdealloc(void *mem);

/*
 * GDAL driver flags
 */

#define GDAL_ENABLE_ALL "ENABLE_ALL"
#define GDAL_DISABLE_ALL "DISABLE_ALL"
#define GDAL_VSICURL "VSICURL"

/*
 * Set of functions to clamp double to int of different size
 */

#if !defined(POSTGIS_RASTER_WARN_ON_TRUNCATION)
#define POSTGIS_RASTER_WARN_ON_TRUNCATION 0
#endif

#define POSTGIS_RT_1BBMAX 1
#define POSTGIS_RT_2BUIMAX 3
#define POSTGIS_RT_4BUIMAX 15
#define POSTGIS_RT_16F_MAX 65504.0F

uint8_t rt_util_clamp_to_1BB(double value);

uint8_t rt_util_clamp_to_2BUI(double value);

uint8_t rt_util_clamp_to_4BUI(double value);

int8_t rt_util_clamp_to_8BSI(double value);

uint8_t rt_util_clamp_to_8BUI(double value);

int16_t rt_util_clamp_to_16BSI(double value);

uint16_t rt_util_clamp_to_16BUI(double value);

int32_t rt_util_clamp_to_32BSI(double value);

uint32_t rt_util_clamp_to_32BUI(double value);

float rt_util_clamp_to_32F(double value);

float rt_util_clamp_to_16F(double value);

uint16_t rt_util_float_to_float16(float value);

float rt_util_float16_to_float(uint16_t value);

bool rt_util_clamp_nodata(rt_pixtype pixtype, double val, double *out);

int rt_util_dbl_trunc_warning(double initialvalue,
			      int32_t checkvalint,
			      uint32_t checkvaluint,
			      float checkvalfloat,
			      double checkvaldouble,
			      rt_pixtype pixtype);

/**
 * Convert cstring name to GDAL Resample Algorithm
 *
 * @param algname : cstring name to convert
 *
 * @return valid GDAL resampling algorithm
 */
GDALResampleAlg rt_util_gdal_resample_alg(const char *algname);

/**
 * Convert rt_pixtype to GDALDataType
 *
 * @param pt : pixeltype to convert
 *
 * @return valid GDALDataType
 */
GDALDataType rt_util_pixtype_to_gdal_datatype(rt_pixtype pt);

/**
 * Convert GDALDataType to rt_pixtype
 *
 * @param gdt : GDAL datatype to convert
 *
 * @return valid rt_pixtype
 */
rt_pixtype rt_util_gdal_datatype_to_pixtype(GDALDataType gdt);

/*
	get GDAL runtime version information
*/
const char *rt_util_gdal_version(const char *request);

/*
	computed extent type from c string
*/
rt_extenttype rt_util_extent_type(const char *name);

/*
	convert the spatial reference string from a GDAL recognized format to either WKT or Proj4
*/
char *rt_util_gdal_convert_sr(const char *srs, int proj4);

/*
	is the spatial reference string supported by GDAL
*/
int rt_util_gdal_supported_sr(const char *srs);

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
bool rt_util_gdal_sr_auth_info(GDALDatasetH hds, char **authname, char **authcode);

/*
	is GDAL configured correctly?
*/
int rt_util_gdal_configured(void);

/*
	register all GDAL drivers
*/
int rt_util_gdal_register_all(int force_register_all);
void rt_util_gdal_destroy_driver_manager(void);

/*
	is the driver registered?
*/
int rt_util_gdal_driver_registered(const char *drv);

int rt_util_gdal_progress_func(double dfComplete, const char *pszMessage, void *pProgressArg);

/*
	wrapper for GDALOpen and GDALOpenShared
*/
GDALDatasetH rt_util_gdal_open(const char *fn, GDALAccess fn_access, int shared);
GDALDatasetH rt_util_gdal_open_outdb(const char *fn, GDALAccess fn_access, int shared);
GDALDatasetH rt_util_gdal_open_standalone(const char *fn, GDALAccess fn_access, int shared);

/*
	may the networked /vsi* handlers be used? set by the embedder
*/
void rt_util_gdal_set_vsi_enabled(bool enabled);

/*
	is fn reachable under the current /vsi* policy?
*/
bool rt_util_gdal_vsi_allowed(const char *fn);

/*
	does the local file an out-db dataset name points to exist?
	true for names that are not local files
*/
bool rt_util_gdal_local_path_exists(const char *fn);

void rt_util_from_ogr_envelope(OGREnvelope env, rt_envelope *ext);

void rt_util_to_ogr_envelope(rt_envelope ext, OGREnvelope *env);

LWPOLY *rt_util_envelope_to_lwpoly(rt_envelope ext);

int rt_util_same_geotransform_matrix(double *gt1, double *gt2);

/* coordinates in RGB and HSV are floating point values between 0 and 1 */
bool rt_util_rgb_to_hsv(double rgb[3], double hsv[3]);

/* coordinates in RGB and HSV are floating point values between 0 and 1 */
bool rt_util_hsv_to_rgb(double hsv[3], double rgb[3]);

/*
	helper macros for consistent floating point equality checks.
	NaN equals NaN for NODATA support.
*/
#define FLT_NEQ(x, y) (((x) != (y)) && !(isnan(x) && isnan(y)) && (fabs((x) - (y)) > FLT_EPSILON))
#define FLT_EQ(x, y) (((x) == (y)) || (isnan(x) && isnan(y)) || (fabs((x) - (y)) <= FLT_EPSILON))
#define DBL_NEQ(x, y) (((x) != (y)) && !(isnan(x) && isnan(y)) && (fabs((x) - (y)) > DBL_EPSILON))
#define DBL_EQ(x, y) (((x) == (y)) || (isnan(x) && isnan(y)) || (fabs((x) - (y)) <= DBL_EPSILON))

/*
	helper macro for symmetrical rounding
*/
#define ROUND(x, y) ((((x) > 0.0) ? floor(((x) * pow(10, y) + 0.5)) : ceil(((x) * pow(10, y) - 0.5))) / pow(10, y))

/**
 * Struct definitions
 *
 * These structs are defined here as they are needed elsewhere
 * including rt_pg/rt_pg.c and reduce duplicative declarations
 *
 */
struct rt_raster_serialized_t {
	/*---[ 8 byte boundary ]---{ */
	uint32_t size;     /* required by postgresql: 4 bytes */
	uint16_t version;  /* format version (this is version 0): 2 bytes */
	uint16_t numBands; /* Number of bands: 2 bytes */

	/* }---[ 8 byte boundary ]---{ */
	double scaleX; /* pixel width: 8 bytes */

	/* }---[ 8 byte boundary ]---{ */
	double scaleY; /* pixel height: 8 bytes */

	/* }---[ 8 byte boundary ]---{ */
	double ipX; /* insertion point X: 8 bytes */

	/* }---[ 8 byte boundary ]---{ */
	double ipY; /* insertion point Y: 8 bytes */

	/* }---[ 8 byte boundary ]---{ */
	double skewX; /* skew about the X axis: 8 bytes */

	/* }---[ 8 byte boundary ]---{ */
	double skewY; /* skew about the Y axis: 8 bytes */

	/* }---[ 8 byte boundary ]--- */
	int32_t srid;    /* Spatial reference id: 4 bytes */
	uint16_t width;  /* pixel columns: 2 bytes */
	uint16_t height; /* pixel rows: 2 bytes */
};

/* NOTE: the initial part of this structure matches the layout
 *       of data in the serialized form version 0, starting
 *       from the numBands element
 */
struct rt_raster_t {
	uint32_t size;
	uint16_t version;

	/* Number of bands, all share the same dimension
	 * and georeference */
	uint16_t numBands;

	/* Georeference (in projection units) */
	double scaleX; /* pixel width */
	double scaleY; /* pixel height */
	double ipX;    /* geo x ordinate of the corner of upper-left pixel */
	double ipY;    /* geo y ordinate of the corner of bottom-right pixel */
	double skewX;  /* skew about the X axis*/
	double skewY;  /* skew about the Y axis */

	int32_t srid;    /* spatial reference id */
	uint16_t width;  /* pixel columns - max 65535 */
	uint16_t height; /* pixel rows - max 65535 */
	rt_band *bands;  /* actual bands */
};

struct rt_extband_t {
	uint8_t bandNum; /* 0-based */
	char *path;      /* internally owned */
	void *mem;       /* loaded external band data, internally owned */
};

struct rt_band_t {
	rt_pixtype pixtype;
	int32_t offline;
	uint16_t width;
	uint16_t height;
	int32_t hasnodata; /* a flag indicating if this band contains nodata values */
	int32_t isnodata;  /* a flag indicating if this band is filled only with
			      nodata values. flag CANNOT be TRUE if hasnodata is FALSE */
	double nodataval;  /* int will be converted ... */
	int8_t ownsdata;   /* 0, externally owned. 1, internally owned. only applies to data.mem */

	rt_raster raster; /* reference to parent raster */

	union {
		void *mem; /* actual data, externally owned */
		struct rt_extband_t offline;
	} data;
};

struct rt_pixel_t {
	int x; /* column */
	int y; /* line */

	uint8_t nodata;
	double value;

	LWGEOM *geom;
};

struct rt_mask_t {
	uint16_t dimx;
	uint16_t dimy;
	double **values;
	bool **nodata;
	int weighted; /* 0 if not weighted values 1 if weighted values */
	bool has_origin;
	uint16_t origin_x, origin_y; /* zero-based mask column and row */
};

/* polygon as LWPOLY with associated value */
struct rt_geomval_t {
	LWPOLY *geom;
	double val;
};

/* summary stats of specified band */
struct rt_bandstats_t {
	double sample;
	uint32_t count;

	double min;
	double max;
	double sum;
	double mean;
	double stddev;

	double *values;
	int sorted; /* flag indicating that values is sorted ascending by value */
};

/* histogram bin(s) of specified band */
struct rt_histogram_t {
	uint32_t count;
	double percent;

	double min;
	double max;

	int inc_min;
	int inc_max;
};

/* quantile(s) of the specified band */
struct rt_quantile_t {
	double quantile;
	double value;
	uint32_t has_value;
};

/* listed-list structures for rt_band_get_quantiles_stream */
struct quantile_llist {
	uint8_t algeq; /* AL-GEQ (1) or AL-GT (0) */
	double quantile;
	uint64_t tau; /* position in sequence */

	struct quantile_llist_element *head; /* H index 0 */
	struct quantile_llist_element *tail; /* H index last */
	uint32_t count;                      /* # of elements in H */

	/* faster access to elements at specific intervals */
	struct quantile_llist_index *index;
	uint32_t index_max; /* max # of elements in index */

	uint64_t sum1; /* N1H */
	uint64_t sum2; /* N2H */
};

struct quantile_llist_element {
	double value;
	uint32_t count;

	struct quantile_llist_element *prev;
	struct quantile_llist_element *next;
};

struct quantile_llist_index {
	struct quantile_llist_element *element;
	uint32_t index;
};

/* number of times a value occurs */
struct rt_valuecount_t {
	double value;
	uint32_t count;
	double percent;
};

/* reclassification expression */
struct rt_reclassexpr_t {
	struct rt_reclassrange {
		double min;
		double max;
		int inc_min; /* include min */
		int inc_max; /* include max */
		int exc_min; /* exceed min */
		int exc_max; /* exceed max */
	} src, dst;
};

/* src/dst mapping for rt_classmap */
struct rt_classpair_t {
	double src;
	double dst;
};

/* exact reclassification expression */
struct rt_reclassmap_t {
	uint32_t count;
	rt_pixtype srctype;
	rt_pixtype dsttype;
	struct rt_classpair_t *pairs;
};

/* Request the iterator to select a collision-free output NODATA value. */
#define RT_ITERATOR_ENABLE_NODATA 2

/* raster iterator */
struct rt_iterator_t {
	rt_raster raster;
	uint16_t nband;   /* 0-based */
	uint8_t nbnodata; /* no band = treat as NODATA  */
};

/* callback argument from raster iterator */
struct rt_iterator_arg_t {
	/* # of rasters, Z-axis */
	uint16_t rasters;
	/* Some source lacks a pixel at the output location, before masking. */
	bool missing_source_pixel;
	/* # of rows, Y-axis */
	uint32_t rows;
	/* # of columns, X-axis */
	uint32_t columns;

	/* axis order: Z,X,Y */
	/* individual pixel values */
	double ***values;
	/* 0,1 value of nodata flag */
	bool ***nodata;

	/* X,Y of pixel from each input raster */
	int **src_pixel;

	/* X,Y of pixel from output raster */
	int dst_pixel[2];
};

/* gdal driver information */
struct rt_gdaldriver_t {
	int idx;
	char *short_name;
	char *long_name;
	char *create_options;
	uint8_t can_read;
	uint8_t can_write;
};

/* raster colormap entry */
struct rt_colormap_entry_t {
	bool isnodata;
	double value;
	uint8_t color[4]; /* RGBA */
};

struct rt_colormap_t {
	enum
	{
		CM_INTERPOLATE,
		CM_EXACT,
		CM_NEAREST
	} method;

	int ncolor;
	uint16_t nentry;
	rt_colormap_entry entry;
};

#endif /* LIBRTCORE_H_INCLUDED */
