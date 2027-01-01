/*
 * PostGIS Raster - Raster Types for PostGIS
 *
 * Copyright (C) 2012 Regents of the University of California
 *   <bkpark@ucdavis.edu>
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

#include "../../loader/raster2pgsql_cache.h"
#include "CUnit/Basic.h"
#include "cu_tester.h"

static void
test_gdal_configured(void)
{
	CU_ASSERT(rt_util_gdal_configured());
}

static void
test_gdal_drivers(void)
{
	uint32_t i;
	uint32_t size;
	rt_gdaldriver drv = NULL;

	drv = (rt_gdaldriver)rt_raster_gdal_drivers(&size, 1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(drv);

	for (i = 0; i < size; i++)
	{
		CU_ASSERT(strlen(drv[i].short_name));
		rtdealloc(drv[i].short_name);
		rtdealloc(drv[i].long_name);
		rtdealloc(drv[i].create_options);
	}

	rtdealloc(drv);
}

static void
test_gdal_rasterize(void)
{
	rt_raster raster;
	char srs[] =
	    "PROJCS[\"unnamed\",GEOGCS[\"unnamed ellipse\",DATUM[\"unknown\",SPHEROID[\"unnamed\",6370997,0]],PRIMEM[\"Greenwich\",0],UNIT[\"degree\",0.0174532925199433]],PROJECTION[\"Lambert_Azimuthal_Equal_Area\"],PARAMETER[\"latitude_of_center\",45],PARAMETER[\"longitude_of_center\",-100],PARAMETER[\"false_easting\",0],PARAMETER[\"false_northing\",0],UNIT[\"Meter\",1],AUTHORITY[\"EPSG\",\"2163\"]]";
	const char wkb_hex[] =
	    "010300000001000000050000000000000080841ec100000000600122410000000080841ec100000000804f22410000000040e81dc100000000804f22410000000040e81dc100000000600122410000000080841ec10000000060012241";
	const char *pos = wkb_hex;
	unsigned char *wkb = NULL;
	int wkb_len = 0;
	int i;
	double scale_x = 100;
	double scale_y = -100;

	rt_pixtype pixtype[] = {PT_8BUI};
	double init[] = {0};
	double value[] = {1};
	double nodata[] = {0};
	uint8_t nodata_mask[] = {1};

	/* hex to byte */
	wkb_len = (int)ceil(((double)strlen(wkb_hex)) / 2);
	wkb = (unsigned char *)rtalloc(sizeof(unsigned char) * wkb_len);
	for (i = 0; i < wkb_len; i++)
	{
		unsigned int b = 0;
		sscanf(pos, "%2x", &b);
		wkb[i] = (unsigned char)b;
		pos += 2;
	}

	raster = rt_raster_gdal_rasterize(wkb,
					  wkb_len,
					  srs,
					  1,
					  pixtype,
					  init,
					  value,
					  nodata,
					  nodata_mask,
					  NULL,
					  NULL,
					  &scale_x,
					  &scale_y,
					  NULL,
					  NULL,
					  NULL,
					  NULL,
					  NULL,
					  NULL,
					  NULL);

	CU_ASSERT(raster != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_width(raster), 100);
	CU_ASSERT_EQUAL(rt_raster_get_height(raster), 100);
	CU_ASSERT_NOT_EQUAL(rt_raster_get_num_bands(raster), 0);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(raster), -500000, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(raster), 600000, DBL_EPSILON);

	rtdealloc(wkb);
	cu_free_raster(raster);
}

static rt_raster
fillRasterToPolygonize(int hasnodata, double nodataval)
{
	rt_band band = NULL;
	rt_pixtype pixtype = PT_32BF;

	/* Create raster */
	uint16_t width = 9;
	uint16_t height = 9;

	rt_raster raster = rt_raster_new(width, height);
	rt_raster_set_scale(raster, 1, 1);

	band = cu_add_band(raster, pixtype, hasnodata, nodataval);
	CU_ASSERT(band != NULL);

	{
		int x, y;
		for (x = 0; x < rt_band_get_width(band); ++x)
			for (y = 0; y < rt_band_get_height(band); ++y)
				rt_band_set_pixel(band, x, y, 0.0, NULL);
	}

	rt_band_set_pixel(band, 3, 1, 1.8, NULL);
	rt_band_set_pixel(band, 4, 1, 1.8, NULL);
	rt_band_set_pixel(band, 5, 1, 2.8, NULL);
	rt_band_set_pixel(band, 2, 2, 1.8, NULL);
	rt_band_set_pixel(band, 3, 2, 1.8, NULL);
	rt_band_set_pixel(band, 4, 2, 1.8, NULL);
	rt_band_set_pixel(band, 5, 2, 2.8, NULL);
	rt_band_set_pixel(band, 6, 2, 2.8, NULL);
	rt_band_set_pixel(band, 1, 3, 1.8, NULL);
	rt_band_set_pixel(band, 2, 3, 1.8, NULL);
	rt_band_set_pixel(band, 6, 3, 2.8, NULL);
	rt_band_set_pixel(band, 7, 3, 2.8, NULL);
	rt_band_set_pixel(band, 1, 4, 1.8, NULL);
	rt_band_set_pixel(band, 2, 4, 1.8, NULL);
	rt_band_set_pixel(band, 6, 4, 2.8, NULL);
	rt_band_set_pixel(band, 7, 4, 2.8, NULL);
	rt_band_set_pixel(band, 1, 5, 1.8, NULL);
	rt_band_set_pixel(band, 2, 5, 1.8, NULL);
	rt_band_set_pixel(band, 6, 5, 2.8, NULL);
	rt_band_set_pixel(band, 7, 5, 2.8, NULL);
	rt_band_set_pixel(band, 2, 6, 1.8, NULL);
	rt_band_set_pixel(band, 3, 6, 1.8, NULL);
	rt_band_set_pixel(band, 4, 6, 1.8, NULL);
	rt_band_set_pixel(band, 5, 6, 2.8, NULL);
	rt_band_set_pixel(band, 6, 6, 2.8, NULL);
	rt_band_set_pixel(band, 3, 7, 1.8, NULL);
	rt_band_set_pixel(band, 4, 7, 1.8, NULL);
	rt_band_set_pixel(band, 5, 7, 2.8, NULL);

	return raster;
}

static void
test_gdal_polygonize(void)
{
	int i;
	rt_raster rt;
	int nPols = 0;
	double total_area = 0;
	double total_val = 0;
	rt_geomval gv = NULL;
	LWGEOM *gobserved;
	// char *wkt = NULL;

	rt = fillRasterToPolygonize(1, -1.0);
	CU_ASSERT(rt_raster_has_band(rt, 0));

	nPols = 0;
	gv = rt_raster_gdal_polygonize(rt, 0, TRUE, &nPols);
	CU_ASSERT_DOUBLE_EQUAL(nPols, 4, FLT_EPSILON);
	total_area = 0;
	total_val = 0;
	for (i = 0; i < nPols; i++)
	{
		total_val += gv[i].val;
		gobserved = (LWGEOM *)gv[i].geom;
		total_area += lwgeom_area(gobserved);
		lwgeom_free((LWGEOM *)gv[i].geom);
	}
	printf("total area, total val, nPols  = %f, %f, %i\n", total_area, total_val, nPols);
	CU_ASSERT_DOUBLE_EQUAL(total_val, 1.8 + 0.0 + 2.8 + 0, FLT_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(total_area, 81, FLT_EPSILON);

	rtdealloc(gv);
	cu_free_raster(rt);

	/* Second test: NODATA value = 1.8 */
	rt = fillRasterToPolygonize(1, 1.8);

	/* We can check rt_raster_has_band here too */
	CU_ASSERT(rt_raster_has_band(rt, 0));

	nPols = 0;
	gv = rt_raster_gdal_polygonize(rt, 0, TRUE, &nPols);
	/* nodata=1.8 pixels are excluded: only 0.0 (x2 regions) and 2.8 remain */
	CU_ASSERT_DOUBLE_EQUAL(nPols, 3, FLT_EPSILON);
	total_area = 0;
	total_val = 0;
	for (i = 0; i < nPols; i++)
	{
		total_val += gv[i].val;
		gobserved = (LWGEOM *)gv[i].geom;
		total_area += lwgeom_area(gobserved);
		lwgeom_free((LWGEOM *)gv[i].geom);
	}
	printf("total area, total_val, polys = %f, %f, %i\n", total_area, total_val, nPols);
	CU_ASSERT_DOUBLE_EQUAL(total_val, 2.8, FLT_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(total_area, 65, FLT_EPSILON);

	rtdealloc(gv);
	cu_free_raster(rt);

	/* Third test: NODATA value = 2.8 */
	rt = fillRasterToPolygonize(1, 2.8);

	/* We can check rt_raster_has_band here too */
	CU_ASSERT(rt_raster_has_band(rt, 0));

	nPols = 0;
	gv = rt_raster_gdal_polygonize(rt, 0, TRUE, &nPols);
	/* nodata=2.8 pixels are excluded: only 0.0 (x2 regions) and 1.8 remain */
	CU_ASSERT_DOUBLE_EQUAL(nPols, 3, FLT_EPSILON);
	total_area = 0;
	total_val = 0;
	for (i = 0; i < nPols; i++)
	{
		total_val += gv[i].val;
		gobserved = (LWGEOM *)gv[i].geom;
		total_area += lwgeom_area(gobserved);
		lwgeom_free((LWGEOM *)gv[i].geom);
	}

	printf("total area, total_val, polys = %f, %f, %i\n", total_area, total_val, nPols);
	CU_ASSERT_DOUBLE_EQUAL(total_val, 1.8, FLT_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(total_area, 69, FLT_EPSILON);

	rtdealloc(gv);
	cu_free_raster(rt);

	/* Fourth test: NODATA value = 0 */
	rt = fillRasterToPolygonize(1, 0.0);
	/* We can check rt_raster_has_band here too */
	CU_ASSERT(rt_raster_has_band(rt, 0));

	nPols = 0;
	gv = rt_raster_gdal_polygonize(rt, 0, TRUE, &nPols);

	CU_ASSERT_DOUBLE_EQUAL(nPols, 2, FLT_EPSILON);
	total_area = 0;
	total_val = 0;
	for (i = 0; i < nPols; i++)
	{
		total_val += gv[i].val;
		gobserved = (LWGEOM *)gv[i].geom;
		total_area += lwgeom_area(gobserved);
		lwgeom_free((LWGEOM *)gv[i].geom);
	}

	printf("total area, total_val, polys = %f, %f, %i\n", total_area, total_val, nPols);
	CU_ASSERT_DOUBLE_EQUAL(total_val, 4.6, FLT_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(total_area, 28, FLT_EPSILON);

	rtdealloc(gv);
	cu_free_raster(rt);

	/* Last test: There is no NODATA value (all values are valid) */
	rt = fillRasterToPolygonize(0, 0.0);
	/* We can check rt_raster_has_band here too */
	CU_ASSERT(rt_raster_has_band(rt, 0));

	nPols = 0;
	gv = rt_raster_gdal_polygonize(rt, 0, TRUE, &nPols);

	CU_ASSERT_DOUBLE_EQUAL(nPols, 4, FLT_EPSILON);
	total_area = 0;
	total_val = 0;
	for (i = 0; i < nPols; i++)
	{
		total_val += gv[i].val;
		gobserved = (LWGEOM *)gv[i].geom;
		total_area += lwgeom_area(gobserved);
		lwgeom_free((LWGEOM *)gv[i].geom);
	}

	printf("total area, total_val, polys = %f, %f, %i\n", total_area, total_val, nPols);
	CU_ASSERT_DOUBLE_EQUAL(total_val, 1.8 + 0.0 + 2.8 + 0.0, FLT_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(total_area, 81, FLT_EPSILON);
	rtdealloc(gv);
	cu_free_raster(rt);

	/* All-NODATA pixels with cached isnodata flag unset must return empty non-NULL set (nPols == 0). */
	rt = rt_raster_new(2, 2);
	rt_raster_set_scale(rt, 1, -1);
	{
		rt_band band = cu_add_band(rt, PT_8BUI, 1, 0.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(band);
		for (int x = 0; x < 2; x++)
			for (int y = 0; y < 2; y++)
				rt_band_set_pixel(band, x, y, 0.0, NULL);
		rt_band_set_isnodata_flag(band, 0);
	}
	nPols = -1;
	gv = rt_raster_gdal_polygonize(rt, 0, TRUE, &nPols);
	CU_ASSERT_PTR_NOT_NULL(gv);
	CU_ASSERT_EQUAL(nPols, 0);
	if (gv)
		rtdealloc(gv);
	cu_free_raster(rt);
}

static void
test_gdal_polygonize_interrupt(void)
{
	rt_raster rt;
	int nPols = 0;
	rt_geomval gv = NULL;

	rt = fillRasterToPolygonize(0, 0.0);
	CU_ASSERT(rt != NULL);

	/* Why: confirm that the GDAL callback honours liblwgeom interrupts (#4222). */
	lwgeom_request_interrupt();
	gv = rt_raster_gdal_polygonize(rt, 0, TRUE, &nPols);
	lwgeom_cancel_interrupt();

	CU_ASSERT_PTR_NULL(gv);
	CU_ASSERT_EQUAL(nPols, 0);

	if (gv)
		rtdealloc(gv);
	cu_free_raster(rt);
}

static void
test_raster_to_gdal(void)
{
	rt_pixtype pixtype = PT_64BF;
	rt_raster raster = NULL;
	rt_band band = NULL;
	uint32_t x;
	uint32_t width = 100;
	uint32_t y;
	uint32_t height = 100;
	char srs[] =
	    "PROJCS[\"unnamed\",GEOGCS[\"unnamed ellipse\",DATUM[\"unknown\",SPHEROID[\"unnamed\",6370997,0]],PRIMEM[\"Greenwich\",0],UNIT[\"degree\",0.0174532925199433]],PROJECTION[\"Lambert_Azimuthal_Equal_Area\"],PARAMETER[\"latitude_of_center\",45],PARAMETER[\"longitude_of_center\",-100],PARAMETER[\"false_easting\",0],PARAMETER[\"false_northing\",0],UNIT[\"Meter\",1],AUTHORITY[\"EPSG\",\"2163\"]]";

	uint64_t gdalSize;
	uint8_t *gdal = NULL;

	raster = rt_raster_new(width, height);
	CU_ASSERT(raster != NULL); /* or we're out of virtual memory */

	band = cu_add_band(raster, pixtype, 1, 0);
	CU_ASSERT(band != NULL);

	rt_raster_set_offsets(raster, -500000, 600000);
	rt_raster_set_scale(raster, 1000, -1000);

	for (x = 0; x < width; x++)
	{
		for (y = 0; y < height; y++)
		{
			rt_band_set_pixel(band, x, y, (((double)x * y) + (x + y) + (x + y * x)) / (x + y + 1), NULL);
		}
	}

	gdal = rt_raster_to_gdal(raster, srs, "GTiff", NULL, &gdalSize);
	/*printf("gdalSize: %d\n", (int) gdalSize);*/
	CU_ASSERT(gdalSize);

	/*
	FILE *fh = NULL;
	fh = fopen("/tmp/out.tif", "w");
	fwrite(gdal, sizeof(uint8_t), gdalSize, fh);
	fclose(fh);
	*/

	if (gdal)
		CPLFree(gdal);

	cu_free_raster(raster);

	raster = rt_raster_new(width, height);
	CU_ASSERT(raster != NULL); /* or we're out of virtual memory */

	band = cu_add_band(raster, pixtype, 1, 0);
	CU_ASSERT(band != NULL);

	rt_raster_set_offsets(raster, -500000, 600000);
	rt_raster_set_scale(raster, 1000, -1000);

	for (x = 0; x < width; x++)
	{
		for (y = 0; y < height; y++)
		{
			rt_band_set_pixel(band, x, y, x, NULL);
		}
	}

	/* add check that band isn't NODATA */
	CU_ASSERT_FALSE(rt_band_check_is_nodata(band));

	gdal = rt_raster_to_gdal(raster, srs, "PNG", NULL, &gdalSize);
	/*printf("gdalSize: %d\n", (int) gdalSize);*/
	CU_ASSERT(gdalSize);

	if (gdal)
		CPLFree(gdal);

	gdal = rt_raster_to_gdal(raster, srs, "VRT", NULL, &gdalSize);
	CU_ASSERT_PTR_NOT_NULL(gdal);
	CU_ASSERT(gdalSize > 0);
	if (gdal)
		CPLFree(gdal);

	gdal = rt_raster_to_gdal(raster, srs, "PCIDSK", NULL, &gdalSize);
	CU_ASSERT(gdal == NULL);

	cu_free_raster(raster);
}

/* #4009: test the validity mask that a GDAL reader actually sees. */
static void
test_gdal_clip_nodata(void)
{
	const rt_pixtype types[] = {PT_32BF, PT_64BF};
	const uint8_t selected[] = {1, 1, 1, 1, 1, 1, 0};

	for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++)
	{
		rt_raster rast = rt_raster_new(7, 1);
		rt_band band = cu_add_band(rast, types[i], 0, 0);
		double marker;
		double maximum = -rt_band_get_min_value(band);
		const double values[] = {-maximum, maximum, 2.0, 2.0 + 32 * FLT_EPSILON, -2.0 - 32 * FLT_EPSILON, NAN};
		for (uint16_t x = 0; x < 6; x++)
			CU_ASSERT_TRUE(rt_band_set_pixel(band, x, 0, values[x], NULL));
		CU_ASSERT_TRUE_FATAL(rt_band_find_masked_nodata(band, selected, &marker));
		CU_ASSERT_TRUE(rt_band_set_pixel(band, 6, 0, marker, NULL));
		CU_ASSERT_TRUE(rt_band_set_nodata(band, marker, NULL));

		GDALDriverH driver = NULL;
		int destroy = 0;
		GDALDatasetH ds = rt_raster_to_gdal_mem(rast, NULL, NULL, NULL, 0, &driver, &destroy);
		CU_ASSERT_PTR_NOT_NULL_FATAL(ds);
		GDALRasterBandH mask = GDALGetMaskBand(GDALGetRasterBand(ds, 1));
		uint8_t flags[7] = {0};
		CU_ASSERT_EQUAL(GDALRasterIO(mask, GF_Read, 0, 0, 7, 1, flags, 7, 1, GDT_Byte, 0, 0), CE_None);
		for (uint16_t x = 0; x < 7; x++)
			CU_ASSERT_EQUAL(flags[x], selected[x] ? 255 : 0);

		GDALClose(ds);
		if (destroy)
		{
			GDALDeregisterDriver(driver);
			GDALDestroyDriver(driver);
		}
		cu_free_raster(rast);
	}
}

static void
test_gdal_to_raster(void)
{
	rt_pixtype pixtype = PT_64BF;
	rt_band band = NULL;

	rt_raster raster;
	rt_raster rast;
	static uint32_t width = 100;
	static uint32_t height = 100;
	uint32_t x;
	uint32_t y;
	int v;
	double values[width][height];
	double value;

	GDALDriverH gddrv = NULL;
	int destroy = 0;
	GDALDatasetH gdds = NULL;

	raster = rt_raster_new(width, height);
	CU_ASSERT(raster != NULL); /* or we're out of virtual memory */

	band = cu_add_band(raster, pixtype, 1, 0);
	CU_ASSERT(band != NULL);

	for (x = 0; x < width; x++)
	{
		for (y = 0; y < height; y++)
		{
			values[x][y] = (((double)x * y) + (x + y) + (x + y * x)) / (x + y + 1);
			rt_band_set_pixel(band, x, y, values[x][y], NULL);
		}
	}

	gdds = rt_raster_to_gdal_mem(raster, NULL, NULL, NULL, 0, &gddrv, &destroy);
	CU_ASSERT(gddrv != NULL);
	CU_ASSERT(gdds != NULL);
	CU_ASSERT_EQUAL((uint32_t)GDALGetRasterXSize(gdds), width);
	CU_ASSERT_EQUAL((uint32_t)GDALGetRasterYSize(gdds), height);

	rast = rt_raster_from_gdal_dataset(gdds);
	CU_ASSERT(rast != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(rast), 1);

	band = rt_raster_get_band(rast, 0);
	CU_ASSERT(band != NULL);

	for (x = 0; x < width; x++)
	{
		for (y = 0; y < height; y++)
		{
			CU_ASSERT_TRUE(rt_band_get_pixel(band, x, y, &value, NULL));
			CU_ASSERT_DOUBLE_EQUAL(value, values[x][y], DBL_EPSILON);
		}
	}

	if (destroy && gddrv)
	{
		GDALDeregisterDriver(gddrv);
		GDALDestroyDriver(gddrv);
	}
	GDALClose(gdds);
	gdds = NULL;
	gddrv = NULL;

	cu_free_raster(rast);
	cu_free_raster(raster);

	raster = rt_raster_new(width, height);
	CU_ASSERT(raster != NULL); /* or we're out of virtual memory */

	pixtype = PT_8BSI;
	band = cu_add_band(raster, pixtype, 1, 0);
	CU_ASSERT(band != NULL);

	v = -127;
	for (x = 0; x < width; x++)
	{
		for (y = 0; y < height; y++)
		{
			values[x][y] = v++;
			rt_band_set_pixel(band, x, y, values[x][y], NULL);
			if (v == 128)
				v = -127;
		}
	}

	gdds = rt_raster_to_gdal_mem(raster, NULL, NULL, NULL, 0, &gddrv, &destroy);
	CU_ASSERT(gddrv != NULL);
	CU_ASSERT(gdds != NULL);
	CU_ASSERT_EQUAL((uint32_t)GDALGetRasterXSize(gdds), width);
	CU_ASSERT_EQUAL((uint32_t)GDALGetRasterYSize(gdds), height);

	rast = rt_raster_from_gdal_dataset(gdds);
	CU_ASSERT(rast != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_num_bands(rast), 1);

	band = rt_raster_get_band(rast, 0);
	CU_ASSERT(band != NULL);
#if POSTGIS_GDAL_VERSION < 30700
	CU_ASSERT_EQUAL(rt_band_get_pixtype(band), PT_16BSI);
#else
	CU_ASSERT_EQUAL(rt_band_get_pixtype(band), PT_8BSI);
#endif
	for (x = 0; x < width; x++)
	{
		for (y = 0; y < height; y++)
		{
			CU_ASSERT_TRUE(rt_band_get_pixel(band, x, y, &value, NULL));
#if POSTGIS_GDAL_VERSION < 30700
			CU_ASSERT_DOUBLE_EQUAL(value, values[x][y], 1.);
			CU_ASSERT_DOUBLE_EQUAL(value, values[x][y], DBL_EPSILON);
#else
			CU_ASSERT_DOUBLE_EQUAL(value, values[x][y], DBL_EPSILON);
#endif
		}
	}
	if (destroy && gddrv)
	{
		GDALDeregisterDriver(gddrv);
		GDALDestroyDriver(gddrv);
	}

	GDALClose(gdds);
	gdds = NULL;
	gddrv = NULL;

	cu_free_raster(rast);
	cu_free_raster(raster);
}

static void
test_gdal_warp(void)
{
	rt_pixtype pixtype = PT_64BF;
	rt_band band = NULL;

	rt_raster raster;
	rt_raster rast;
	uint32_t x;
	uint32_t width = 100;
	uint32_t y;
	uint32_t height = 100;
	double value = 0;

	char src_srs[] =
	    "PROJCS[\"unnamed\",GEOGCS[\"unnamed ellipse\",DATUM[\"unknown\",SPHEROID[\"unnamed\",6370997,0]],PRIMEM[\"Greenwich\",0],UNIT[\"degree\",0.0174532925199433]],PROJECTION[\"Lambert_Azimuthal_Equal_Area\"],PARAMETER[\"latitude_of_center\",45],PARAMETER[\"longitude_of_center\",-100],PARAMETER[\"false_easting\",0],PARAMETER[\"false_northing\",0],UNIT[\"Meter\",1],AUTHORITY[\"EPSG\",\"2163\"]]";

	char dst_srs[] =
	    "PROJCS[\"NAD83 / California Albers\",GEOGCS[\"NAD83\",DATUM[\"North_American_Datum_1983\",SPHEROID[\"GRS 1980\",6378137,298.257222101,AUTHORITY[\"EPSG\",\"7019\"]],AUTHORITY[\"EPSG\",\"6269\"]],PRIMEM[\"Greenwich\",0,AUTHORITY[\"EPSG\",\"8901\"]],UNIT[\"degree\",0.01745329251994328,AUTHORITY[\"EPSG\",\"9122\"]],AUTHORITY[\"EPSG\",\"4269\"]],UNIT[\"metre\",1,AUTHORITY[\"EPSG\",\"9001\"]],PROJECTION[\"Albers_Conic_Equal_Area\"],PARAMETER[\"standard_parallel_1\",34],PARAMETER[\"standard_parallel_2\",40.5],PARAMETER[\"latitude_of_center\",0],PARAMETER[\"longitude_of_center\",-120],PARAMETER[\"false_easting\",0],PARAMETER[\"false_northing\",-4000000],AUTHORITY[\"EPSG\",\"3310\"],AXIS[\"X\",EAST],AXIS[\"Y\",NORTH]]";

	raster = rt_raster_new(width, height);
	CU_ASSERT(raster != NULL); /* or we're out of virtual memory */

	band = cu_add_band(raster, pixtype, 1, 0);
	CU_ASSERT(band != NULL);

	rt_raster_set_offsets(raster, -500000, 600000);
	rt_raster_set_scale(raster, 1000, -1000);

	for (x = 0; x < width; x++)
	{
		for (y = 0; y < height; y++)
		{
			rt_band_set_pixel(band, x, y, (((double)x * y) + (x + y) + (x + y * x)) / (x + y + 1), NULL);
		}
	}

	rast = rt_raster_gdal_warp(raster,
				   src_srs,
				   dst_srs,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   GRA_NearestNeighbour,
				   -1);
	CU_ASSERT(rast != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_width(rast), 122);
	CU_ASSERT_EQUAL(rt_raster_get_height(rast), 116);
	CU_ASSERT_NOT_EQUAL(rt_raster_get_num_bands(rast), 0);

	band = rt_raster_get_band(rast, 0);
	CU_ASSERT(band != NULL);

	CU_ASSERT(rt_band_get_hasnodata_flag(band));
	rt_band_get_nodata(band, &value);
	CU_ASSERT_DOUBLE_EQUAL(value, 0., DBL_EPSILON);

	CU_ASSERT_TRUE(rt_band_get_pixel(band, 0, 0, &value, NULL));
	CU_ASSERT_DOUBLE_EQUAL(value, 0., DBL_EPSILON);

	cu_free_raster(rast);
	cu_free_raster(raster);
}

static void
test_gdal_warp_default_upperleft(void)
{
	rt_band band = NULL;
	rt_raster raster = NULL;
	rt_raster rast = NULL;
	int width = 10;
	int height = 10;
	double ul_x = 0;
	double ul_y = 0;
	double value = 0;
	bool converted = false;

	raster = rt_raster_new(width, height);
	CU_ASSERT_FATAL(raster != NULL);

	band = cu_add_band(raster, PT_8BUI, 1, 0);
	CU_ASSERT_FATAL(band != NULL);
	CU_ASSERT_TRUE(rt_band_set_pixel(band, 5, 5, 9, &converted));

	rast = rt_raster_gdal_warp(raster,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   &width,
				   &height,
				   &ul_x,
				   &ul_y,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   GRA_NearestNeighbour,
				   -1);
	CU_ASSERT_FATAL(rast != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_width(rast), 10);
	CU_ASSERT_EQUAL(rt_raster_get_height(rast), 10);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(rast), 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(rast), 0, DBL_EPSILON);
	band = rt_raster_get_band(rast, 0);
	CU_ASSERT_FATAL(band != NULL);
	CU_ASSERT_TRUE(rt_band_get_pixel(band, 5, 5, &value, NULL));
	CU_ASSERT_DOUBLE_EQUAL(value, 9, 0);

	cu_free_raster(rast);
	cu_free_raster(raster);
}

static void
test_gdal_warp_default_signed_scale_skew(void)
{
	rt_band band = NULL;
	rt_band outband = NULL;
	rt_raster raster = NULL;
	rt_raster rast = NULL;
	double scale_x = -1;
	double scale_y = -1;
	double skew_x = 1;
	double skew_y = 0;
	int valid_pixels = 0;
	int marker_pixels = 0;
	bool converted = false;

	raster = rt_raster_new(10, 10);
	CU_ASSERT_FATAL(raster != NULL);
	band = cu_add_band(raster, PT_8BUI, 1, 0);
	CU_ASSERT_FATAL(band != NULL);
	for (int y = 0; y < 10; y++)
		for (int x = 0; x < 10; x++)
			CU_ASSERT_TRUE(rt_band_set_pixel(band, x, y, 1, &converted));
	CU_ASSERT_TRUE(rt_band_set_pixel(band, 2, 3, 9, &converted));

	rast = rt_raster_gdal_warp(raster,
				   NULL,
				   NULL,
				   &scale_x,
				   &scale_y,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   &skew_x,
				   &skew_y,
				   GRA_NearestNeighbour,
				   -1);
	CU_ASSERT_FATAL(rast != NULL);
	outband = rt_raster_get_band(rast, 0);
	CU_ASSERT_FATAL(outband != NULL);
	for (int y = 0; y < rt_raster_get_height(rast); y++)
		for (int x = 0; x < rt_raster_get_width(rast); x++)
		{
			double value = 0;
			CU_ASSERT_TRUE(rt_band_get_pixel(outband, x, y, &value, NULL));
			if (value != 0)
				valid_pixels++;
			if (value == 9)
				marker_pixels++;
		}
	CU_ASSERT_EQUAL(valid_pixels, 100);
	CU_ASSERT_EQUAL(marker_pixels, 1);
	{
		double gt[6] = {0};
		rt_raster_get_geotransform_matrix(rast, gt);
		CU_ASSERT_DOUBLE_EQUAL(gt[1], -1, DBL_EPSILON);
		CU_ASSERT_DOUBLE_EQUAL(gt[2], 1, DBL_EPSILON);
	}

	cu_free_raster(rast);
	rast = NULL;
	valid_pixels = 0;
	marker_pixels = 0;
	scale_x = 1;
	scale_y = 1;
	rast = rt_raster_gdal_warp(raster,
				   NULL,
				   NULL,
				   &scale_x,
				   &scale_y,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   &skew_x,
				   &skew_y,
				   GRA_NearestNeighbour,
				   -1);
	CU_ASSERT_FATAL(rast != NULL);
	outband = rt_raster_get_band(rast, 0);
	CU_ASSERT_FATAL(outband != NULL);
	for (int y = 0; y < rt_raster_get_height(rast); y++)
		for (int x = 0; x < rt_raster_get_width(rast); x++)
		{
			double value = 0;
			CU_ASSERT_TRUE(rt_band_get_pixel(outband, x, y, &value, NULL));
			if (value != 0)
				valid_pixels++;
			if (value == 9)
				marker_pixels++;
		}
	CU_ASSERT_EQUAL(valid_pixels, 100);
	CU_ASSERT_EQUAL(marker_pixels, 1);
	{
		double gt[6] = {0};
		rt_raster_get_geotransform_matrix(rast, gt);
		CU_ASSERT_DOUBLE_EQUAL(gt[1], 1, DBL_EPSILON);
		CU_ASSERT_DOUBLE_EQUAL(gt[2], 1, DBL_EPSILON);
	}

	cu_free_raster(rast);
	cu_free_raster(raster);
}

static void
test_gdal_warp_default_signed_scale_explicit_upperleft(void)
{
	rt_band band = NULL;
	rt_band outband = NULL;
	rt_raster raster = NULL;
	rt_raster rast = NULL;
	double scale_x = -1;
	double scale_y = -1;
	double ul_x = 10;
	double ul_y = 0;
	double gt[6] = {0};
	double value = 0;
	bool converted = false;

	raster = rt_raster_new(10, 10);
	CU_ASSERT_FATAL(raster != NULL);
	band = cu_add_band(raster, PT_8BUI, 1, 0);
	CU_ASSERT_FATAL(band != NULL);
	CU_ASSERT_TRUE(rt_band_set_pixel(band, 2, 5, 9, &converted));

	rast = rt_raster_gdal_warp(raster,
				   NULL,
				   NULL,
				   &scale_x,
				   &scale_y,
				   NULL,
				   NULL,
				   &ul_x,
				   &ul_y,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   GRA_NearestNeighbour,
				   -1);
	CU_ASSERT_FATAL(rast != NULL);
	rt_raster_get_geotransform_matrix(rast, gt);
	CU_ASSERT_DOUBLE_EQUAL(gt[0], 10, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(gt[1], -1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(gt[3], 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(gt[5], -1, DBL_EPSILON);
	outband = rt_raster_get_band(rast, 0);
	CU_ASSERT_FATAL(outband != NULL);
	CU_ASSERT_TRUE(rt_band_get_pixel(outband, 7, 5, &value, NULL));
	CU_ASSERT_DOUBLE_EQUAL(value, 9, 0);

	cu_free_raster(rast);
	cu_free_raster(raster);
}

static void
test_gdal_warp_default_skewed_grid_covers_input(void)
{
	rt_raster raster = NULL;
	rt_raster rast = NULL;
	double scale_x = 1.51;
	double scale_y = -1;
	double grid_x = 0;
	double grid_y = 0.75;
	double skew_x = -2;
	double skew_y = 0;
	double corners[4][2] = {{0, 0}, {10, 0}, {10, -10}, {0, -10}};

	raster = rt_raster_new(10, 10);
	CU_ASSERT_FATAL(raster != NULL);
	cu_add_band(raster, PT_8BUI, 1, 0);

	rast = rt_raster_gdal_warp(raster,
				   NULL,
				   NULL,
				   &scale_x,
				   &scale_y,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   &grid_x,
				   &grid_y,
				   &skew_x,
				   &skew_y,
				   GRA_NearestNeighbour,
				   -1);
	CU_ASSERT_FATAL(rast != NULL);
	for (int i = 0; i < 4; i++)
	{
		double cell_x = 0;
		double cell_y = 0;
		CU_ASSERT_TRUE(
		    rt_raster_geopoint_to_rasterpoint(rast, corners[i][0], corners[i][1], &cell_x, &cell_y, NULL));
		CU_ASSERT(cell_x >= -DBL_EPSILON);
		CU_ASSERT(cell_y >= -DBL_EPSILON);
		CU_ASSERT(cell_x <= rt_raster_get_width(rast) + 32 * DBL_EPSILON);
		CU_ASSERT(cell_y <= rt_raster_get_height(rast) + 32 * DBL_EPSILON);
	}

	cu_free_raster(rast);
	rast = NULL;
	grid_x = 0.0000005;
	grid_y = 0;
	skew_x = 1;
	skew_y = 1;
	rast = rt_raster_gdal_warp(raster,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   &grid_x,
				   &grid_y,
				   &skew_x,
				   &skew_y,
				   GRA_NearestNeighbour,
				   -1);
	CU_ASSERT_FATAL(rast != NULL);
	for (int i = 0; i < 4; i++)
	{
		double cell_x = 0;
		double cell_y = 0;
		CU_ASSERT_TRUE(
		    rt_raster_geopoint_to_rasterpoint(rast, corners[i][0], corners[i][1], &cell_x, &cell_y, NULL));
		CU_ASSERT(cell_x >= -DBL_EPSILON);
		CU_ASSERT(cell_y >= -DBL_EPSILON);
		CU_ASSERT(cell_x <= rt_raster_get_width(rast) + DBL_EPSILON);
		CU_ASSERT(cell_y <= rt_raster_get_height(rast) + DBL_EPSILON);
	}

	cu_free_raster(rast);
	cu_free_raster(raster);
}

static void
test_gdal_warp_alignment_extent_precision(void)
{
	rt_band band = NULL;
	rt_raster raster = NULL;
	rt_raster rast = NULL;
	double scale_x = 0.2;
	double scale_y = -0.2;
	double grid_x = 0.2;
	double grid_y = 0.2;
	bool converted = false;

	/* Equivalent edge coordinates must not add an unnecessary pixel. */
	raster = rt_raster_new(10, 10);
	CU_ASSERT_FATAL(raster != NULL);
	rt_raster_set_offsets(raster, 0.6, 0.6);
	band = cu_add_band(raster, PT_8BUI, 1, 0);
	CU_ASSERT_FATAL(band != NULL);
	CU_ASSERT_TRUE(rt_band_set_pixel(band, 9, 9, 9, &converted));
	rast = rt_raster_gdal_warp(raster,
				   NULL,
				   NULL,
				   &scale_x,
				   &scale_y,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   &grid_x,
				   &grid_y,
				   NULL,
				   NULL,
				   GRA_NearestNeighbour,
				   -1);
	CU_ASSERT_FATAL(rast != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_width(rast), 50);
	CU_ASSERT_EQUAL(rt_raster_get_height(rast), 50);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_x_offset(rast), 0.6, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(rt_raster_get_y_offset(rast), 0.6, DBL_EPSILON);
	cu_free_raster(rast);
	cu_free_raster(raster);

	/* A genuine subpixel shift must expand the grid to cover the far edge. */
	raster = rt_raster_new(10, 10);
	CU_ASSERT_FATAL(raster != NULL);
	rt_raster_set_offsets(raster, 1000, 1000);
	rt_raster_set_scale(raster, 30, -30);
	band = cu_add_band(raster, PT_8BUI, 1, 0);
	CU_ASSERT_FATAL(band != NULL);
	CU_ASSERT_TRUE(rt_band_set_pixel(band, 9, 9, 9, &converted));
	scale_x = 30;
	scale_y = -30;
	grid_x = 999.999999;
	grid_y = 1000;
	rast = rt_raster_gdal_warp(raster,
				   NULL,
				   NULL,
				   &scale_x,
				   &scale_y,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   &grid_x,
				   &grid_y,
				   NULL,
				   NULL,
				   GRA_NearestNeighbour,
				   -1);
	CU_ASSERT_FATAL(rast != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_width(rast), 11);
	CU_ASSERT_EQUAL(rt_raster_get_height(rast), 10);
	{
		double corner_x = 0;
		double corner_y = 0;
		double cell_x = 0;
		double cell_y = 0;
		CU_ASSERT_TRUE(rt_raster_cell_to_geopoint(raster, 10, 10, &corner_x, &corner_y, NULL));
		CU_ASSERT_TRUE(rt_raster_geopoint_to_rasterpoint(rast, corner_x, corner_y, &cell_x, &cell_y, NULL));
		CU_ASSERT(cell_x <= rt_raster_get_width(rast) + 32 * DBL_EPSILON);
		CU_ASSERT(cell_y <= rt_raster_get_height(rast) + 32 * DBL_EPSILON);
	}
	cu_free_raster(rast);
	cu_free_raster(raster);

	/* Large projected origins with fine pixels must not grow both dimensions. */
	raster = rt_raster_new(4, 4);
	CU_ASSERT_FATAL(raster != NULL);
	rt_raster_set_offsets(raster, 10000000, 10000000);
	rt_raster_set_scale(raster, 0.003, -0.003);
	band = cu_add_band(raster, PT_8BUI, 1, 0);
	CU_ASSERT_FATAL(band != NULL);
	scale_x = 0.003;
	scale_y = -0.003;
	grid_x = 9999999.997;
	grid_y = 10000000;
	rast = rt_raster_gdal_warp(raster,
				   NULL,
				   NULL,
				   &scale_x,
				   &scale_y,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   &grid_x,
				   &grid_y,
				   NULL,
				   NULL,
				   GRA_NearestNeighbour,
				   -1);
	CU_ASSERT_FATAL(rast != NULL);
	CU_ASSERT_EQUAL(rt_raster_get_width(rast), 4);
	CU_ASSERT_EQUAL(rt_raster_get_height(rast), 4);
	cu_free_raster(rast);
	cu_free_raster(raster);

	/* Grid expansion beyond the raster's 16-bit dimension range must fail. */
	raster = rt_raster_new(65535, 1);
	CU_ASSERT_FATAL(raster != NULL);
	rt_raster_set_offsets(raster, 0.1, 0);
	band = cu_add_band(raster, PT_8BUI, 1, 0);
	CU_ASSERT_FATAL(band != NULL);
	scale_x = 1;
	scale_y = -1;
	grid_x = 0.5;
	grid_y = 0;
	rast = rt_raster_gdal_warp(raster,
				   NULL,
				   NULL,
				   &scale_x,
				   &scale_y,
				   NULL,
				   NULL,
				   NULL,
				   NULL,
				   &grid_x,
				   &grid_y,
				   NULL,
				   NULL,
				   GRA_NearestNeighbour,
				   -1);
	CU_ASSERT(rast == NULL);
	if (rast)
		cu_free_raster(rast);
	cu_free_raster(raster);
}

static void
test_gdal_warp_preserves_data(void)
{
	const char *filename = POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/Projected.tif";

	GDALDatasetH hDS_in = NULL;
	rt_raster rast_in = NULL;
	rt_raster rast_out = NULL;
	int band_count_in, band_count_out, i;

	// double scale_x = 0.0, scale_y = 0.0;
	// double dim_x = 0.0, dim_y = 0.0;
	// int width = 0, height = 0;
	// double grid_xw = 0.0, grid_yw = 0.0;
	// double skew_x = 0.0, skew_y = 0.0;

	double max_err = 0.125;
	GDALResampleAlg alg = GRA_NearestNeighbour;

	const char *src_srs = "EPSG:4326";
	const char *dst_srs = "EPSG:3857";

	/* Handle to TIFF */
	GDALAllRegister();
	hDS_in = GDALOpen(filename, GA_ReadOnly);
	CU_ASSERT(hDS_in != NULL);

	/* Read TIFF into memory as rt_raster */
	rast_in = rt_raster_from_gdal_dataset(hDS_in);
	CU_ASSERT(rast_in != NULL);

	/* Warp raster using default options */
	rast_out = rt_raster_gdal_warp(rast_in,
				       src_srs,
				       dst_srs,
				       NULL,
				       NULL, // &scale_x, &scale_y,
				       NULL,
				       NULL, // &dim_x, &dim_y,
				       NULL,
				       NULL, // &width, &height,
				       NULL,
				       NULL, // &grid_xw, &grid_yw,
				       NULL,
				       NULL, // &skew_x, &skew_y,
				       alg,
				       max_err);
	CU_ASSERT(rast_out != NULL);

	band_count_in = rt_raster_get_num_bands(rast_in);
	band_count_out = rt_raster_get_num_bands(rast_out);
	CU_ASSERT_EQUAL(band_count_in, band_count_out);

	for (i = 0; i < band_count_in; i++)
	{
		double tolerance = 0.1;
		rt_bandstats stats_in, stats_out;
		rt_band band_in = rt_raster_get_band(rast_in, i);
		rt_band band_out = rt_raster_get_band(rast_out, i);

		CU_ASSERT(band_in != NULL);
		CU_ASSERT(band_out != NULL);

		stats_in = rt_band_get_summary_stats(band_in, 1, 1, 0, NULL, NULL, NULL);
		stats_out = rt_band_get_summary_stats(band_out, 1, 1, 0, NULL, NULL, NULL);

		CU_ASSERT_DOUBLE_EQUAL(stats_in->min, stats_out->min, fabs(stats_in->min) * tolerance);
		CU_ASSERT_DOUBLE_EQUAL(stats_in->max, stats_out->max, fabs(stats_in->max) * tolerance);
		CU_ASSERT_DOUBLE_EQUAL(stats_in->mean, stats_out->mean, fabs(stats_in->mean) * tolerance);
		rtdealloc(stats_in);
		rtdealloc(stats_out);
	}

	cu_free_raster(rast_in);
	cu_free_raster(rast_out);
	GDALClose(hDS_in);
}

static int gdal_warp_interrupt_callback_count = 0;

static void
gdal_warp_request_interrupt(void)
{
	gdal_warp_interrupt_callback_count++;
	lwgeom_request_interrupt();
}

static void
test_gdal_warp_callback_interrupt(void)
{
	const char *filename = POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/Projected.tif";
	const char *src_srs = "EPSG:4326";
	const char *dst_srs = "EPSG:3857";
	GDALDatasetH hds = NULL;
	rt_raster rast_in = NULL;
	rt_raster rast_out = NULL;
	lwinterrupt_callback *previous_callback;

	GDALAllRegister();
	hds = GDALOpen(filename, GA_ReadOnly);
	CU_ASSERT_FATAL(hds != NULL);

	rast_in = rt_raster_from_gdal_dataset(hds);
	CU_ASSERT_FATAL(rast_in != NULL);

	/* Use the no-skew path so only GDAL progress can request cancellation. */
	gdal_warp_interrupt_callback_count = 0;
	previous_callback = lwgeom_register_interrupt_callback(gdal_warp_request_interrupt);
	rast_out = rt_raster_gdal_warp(rast_in,
				       src_srs,
				       dst_srs,
				       NULL,
				       NULL,
				       NULL,
				       NULL,
				       NULL,
				       NULL,
				       NULL,
				       NULL,
				       NULL,
				       NULL,
				       GRA_NearestNeighbour,
				       -1);
	lwgeom_register_interrupt_callback(previous_callback);
	lwgeom_cancel_interrupt();

	CU_ASSERT(gdal_warp_interrupt_callback_count > 0);
	CU_ASSERT_PTR_NULL(rast_out);

	if (rast_out)
		cu_free_raster(rast_out);
	cu_free_raster(rast_in);
	GDALClose(hds);
}

static int gdal_to_raster_interrupt_callback_count = 0;

static void
gdal_to_raster_request_interrupt_after_band(void)
{
	gdal_to_raster_interrupt_callback_count++;
	if (gdal_to_raster_interrupt_callback_count == 2)
		lwgeom_request_interrupt();
}

static void
test_gdal_to_raster_interrupt(void)
{
	const char *filename = POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/Projected.tif";
	GDALDatasetH hds = NULL;
	rt_raster rast = NULL;
	lwinterrupt_callback *previous_callback;

	GDALAllRegister();
	hds = GDALOpen(filename, GA_ReadOnly);
	CU_ASSERT_FATAL(hds != NULL);

	gdal_to_raster_interrupt_callback_count = 0;
	previous_callback = lwgeom_register_interrupt_callback(gdal_to_raster_request_interrupt_after_band);
	rast = rt_raster_from_gdal_dataset(hds);
	lwgeom_register_interrupt_callback(previous_callback);
	lwgeom_cancel_interrupt();

	CU_ASSERT_PTR_NULL(rast);
	CU_ASSERT_EQUAL(gdal_to_raster_interrupt_callback_count, 2);

	if (rast)
		rt_raster_destroy(rast);
	GDALClose(hds);
}

static void
test_loader_cache_size(void)
{
	const uint64_t mib = UINT64_C(1024) * 1024;
	const uint64_t budget = 1024 * mib;

	/* Trac #5176: one 300-row sweep of a one-row-strip raster. */
	CU_ASSERT(raster2pgsql_cache_band_size(637200, 2700, 300, 637200, 1, 1, true, budget) == UINT64_C(191236800));

	/* A partial column uses a full block. Compare aligned and shifted tile rows. */
	CU_ASSERT(raster2pgsql_cache_band_size(513, 512, 128, 256, 128, 2, true, budget) == 197376);
	CU_ASSERT(raster2pgsql_cache_band_size(513, 512, 128, 256, 128, 2, false, budget) == 394752);

	/* Selected bands can have different block grids and pixel sizes. */
	uint64_t first = raster2pgsql_cache_band_size(128, 256, 32, 128, 16, 4, true, budget);
	uint64_t second = raster2pgsql_cache_band_size(128, 256, 32, 64, 64, 16, false, budget - first);
	CU_ASSERT(first + second == 280064);
	CU_ASSERT(raster2pgsql_cache_band_size(128, 256, 32, 64, 64, 16, false, mib / 8) == mib / 8);

	/* The final partial row and overflow are bounded by source height and RAM. */
	CU_ASSERT(raster2pgsql_cache_band_size(256, 23, 32, 256, 16, 8, false, budget) == 66048);
	CU_ASSERT(raster2pgsql_cache_band_size(
		      UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX, 16, true, budget) == budget);
	CU_ASSERT(raster2pgsql_cache_limit(100 * mib, 4 * budget, false) == budget);
	CU_ASSERT(raster2pgsql_cache_limit(100 * mib, 4 * budget, true) == 100 * mib);
	CU_ASSERT(raster2pgsql_cache_limit(100 * mib, 0, false) == 100 * mib);
}

static void
test_gdal_resample_alg_names(void)
{
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("NEARESTNEIGHBOUR"), GRA_NearestNeighbour);
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("NEARESTNEIGHBOR"), GRA_NearestNeighbour);
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("BILINEAR"), GRA_Bilinear);
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("CUBIC"), GRA_Cubic);
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("CUBICSPLINE"), GRA_CubicSpline);
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("LANCZOS"), GRA_Lanczos);
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("AVERAGE"), GRA_Average);
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("MODE"), GRA_Mode);
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("MAX"), GRA_Max);
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("MIN"), GRA_Min);
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("MED"), GRA_Med);
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("Q1"), GRA_Q1);
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("Q3"), GRA_Q3);
#if POSTGIS_GDAL_VERSION >= 30100
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("SUM"), GRA_Sum);
#endif
#if POSTGIS_GDAL_VERSION >= 30300
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("RMS"), GRA_RMS);
#endif
	CU_ASSERT_EQUAL(rt_util_gdal_resample_alg("UNKNOWN"), GRA_NearestNeighbour);
}

static void
test_gdal_warp_rasterio_fastpath(void)
{
	static const rt_pixtype pts[] = {PT_1BB,
					 PT_2BUI,
					 PT_4BUI,
					 PT_8BSI,
					 PT_8BUI,
					 PT_16BSI,
					 PT_16BUI,
					 PT_32BSI,
					 PT_32BUI,
					 PT_16BF,
					 PT_32BF,
					 PT_64BF};
	int dw = 7, dh = 7;

	for (size_t p = 0; p < sizeof(pts) / sizeof(pts[0]); p++)
	{
		bool unsigned_narrow = (pts[p] == PT_1BB || pts[p] == PT_2BUI || pts[p] == PT_4BUI ||
					pts[p] == PT_8BUI || pts[p] == PT_16BUI || pts[p] == PT_32BUI);
		double nd = unsigned_narrow ? 0.0 : -99.0;
		rt_raster src = rt_raster_new(10, 10);
		rt_raster_set_offsets(src, 0.0, 10.0);
		rt_raster_set_scale(src, 1.0, -1.0);
		rt_band b = cu_add_band(src, pts[p], 1, nd);
		CU_ASSERT_FATAL(b != NULL);
		for (int y = 0; y < 10; y++)
			for (int x = 0; x < 10; x++)
			{
				double v =
				    (x == 0 && y == 0) ? nd : ((pts[p] == PT_1BB) ? 1.0 : (double)((x + y) % 3 + 1));
				CU_ASSERT_TRUE(rt_band_set_pixel(b, x, y, v, NULL));
			}

		rt_raster out = rt_raster_gdal_warp(src,
						    NULL,
						    NULL,
						    NULL,
						    NULL,
						    &dw,
						    &dh,
						    NULL,
						    NULL,
						    NULL,
						    NULL,
						    NULL,
						    NULL,
						    GRA_NearestNeighbour,
						    0.125);
		CU_ASSERT_FATAL(out != NULL);
		CU_ASSERT_EQUAL(rt_raster_get_width(out), 7);
		CU_ASSERT_EQUAL(rt_raster_get_height(out), 7);

		rt_band ob = rt_raster_get_band(out, 0);
		CU_ASSERT_FATAL(ob != NULL);
		double val = 0.0;
		bool isnd = false;
		CU_ASSERT_TRUE(rt_band_get_pixel(ob, 0, 0, &val, &isnd));
		CU_ASSERT_TRUE(isnd);
		CU_ASSERT_TRUE(rt_band_get_pixel(ob, 3, 3, &val, &isnd));
		CU_ASSERT_FALSE(isnd);
		CU_ASSERT_TRUE(val >= 1.0 && val <= 3.0);

		cu_free_raster(out);
		cu_free_raster(src);
	}

	/* Mixed nodata, flipped Y, and out-of-bounds rescale padding */
	{
		rt_raster src = rt_raster_new(4, 4);
		rt_raster_set_offsets(src, 0.0, 4.0);
		rt_raster_set_scale(src, 1.0, -1.0);
		rt_band b0 = cu_add_band(src, PT_32BF, 1, -999.0);
		rt_band b1 = cu_add_band(src, PT_64BF, 0, 0.0);
		rt_band b2 = cu_add_band(src, PT_8BSI, 1, -10.0);
		CU_ASSERT_FATAL(b0 && b1 && b2);

		for (int y = 0; y < 4; y++)
			for (int x = 0; x < 4; x++)
			{
				rt_band_set_pixel(b0, x, y, (x == 0 && y == 0) ? -999.0 : (10.0 + x + y * 4), NULL);
				rt_band_set_pixel(b1, x, y, (x == 1 && y == 1) ? NAN : (100.0 + x + y * 4), NULL);
				rt_band_set_pixel(b2, x, y, (x == 2 && y == 2) ? -10.0 : (x - y), NULL);
			}

		double sx = 1.7, sy = 1.7; /* 4/1.7 -> 3x3, flipped Y, OOB at index 2 */
		rt_raster out = rt_raster_gdal_warp(src,
						    NULL,
						    NULL,
						    &sx,
						    &sy,
						    NULL,
						    NULL,
						    NULL,
						    NULL,
						    NULL,
						    NULL,
						    NULL,
						    NULL,
						    GRA_NearestNeighbour,
						    0.125);
		CU_ASSERT_FATAL(out != NULL);
		CU_ASSERT_EQUAL(rt_raster_get_width(out), 3);
		CU_ASSERT_EQUAL(rt_raster_get_height(out), 3);

		/* Flipped Y puts out_y=-1.1, so row 0 (y=-0.25) and col 2 (x=4.25) are OOB; (0,1) hits src(0,2)=-2 */
		double v = 0.0;
		bool nd = false;
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 2, 0, &v, &nd));
		CU_ASSERT_TRUE(nd);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 1), 2, 0, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 0.0, DBL_EPSILON);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v, &nd));
		CU_ASSERT_TRUE(nd);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 2), 0, 1, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, -2.0, DBL_EPSILON);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 2), 1, 2, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 2.0, DBL_EPSILON);

		cu_free_raster(out);
		cu_free_raster(src);
	}

	/* PT_16BF border pixel copied manually when grid starts just before source extent */
	{
		rt_raster src = rt_raster_new(3, 3);
		rt_raster grid = rt_raster_new(3, 3);
		rt_band b;
		rt_raster out;
		double v = 0.0;
		bool nd = false;

		CU_ASSERT_FATAL(src != NULL && grid != NULL);
		rt_raster_set_offsets(src, 0.0, 3.0);
		rt_raster_set_scale(src, 1.0, -1.0);
		b = cu_add_band(src, PT_16BF, 1, -99.0);
		CU_ASSERT_FATAL(b != NULL);
		for (int y = 0; y < 3; y++)
			for (int x = 0; x < 3; x++)
				CU_ASSERT_TRUE(rt_band_set_pixel(b, x, y, 1.5 + x + y * 3, NULL));

		rt_raster_set_offsets(grid, -0.3, 3.0);
		rt_raster_set_scale(grid, 1.0, -1.0);

		out = rt_raster_gdal_warp_to_grid(src, grid, NULL, NULL, GRA_NearestNeighbour, 0.125);
		CU_ASSERT_FATAL(out != NULL);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 1.5, 1e-3);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 2, 2, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 9.5, 1e-3);

		cu_free_raster(out);
		rt_raster_destroy(grid);
		cu_free_raster(src);
	}

	/*
	 * PT_16BF extreme nodata markers (+INF, -INF, subnormal 2^-24) must stay exact
	 * across RasterIO fastpath (!full_cover) and skewed WarpedVRT readback on
	 * single-band and mixed-band (with no-nodata band) rasters.
	 */
	{
		const double markers[] = {INFINITY, -INFINITY, pow(2.0, -24)};
		rt_raster fast_grid = rt_raster_new(5, 5);
		rt_raster vrt_grid = rt_raster_new(5, 5);
		CU_ASSERT_FATAL(fast_grid != NULL && vrt_grid != NULL);
		rt_raster_set_offsets(fast_grid, -1.0, 4.0);
		rt_raster_set_scale(fast_grid, 1.0, -1.0);
		rt_raster_set_offsets(vrt_grid, -1.0, 4.0);
		rt_raster_set_scale(vrt_grid, 1.0, -1.0);
		rt_raster_set_skews(vrt_grid, 0.01, 0.0); /* skew forces WarpedVRT instead of RasterIO */

		for (int mixed = 0; mixed < 2; mixed++)
		{
			for (size_t m = 0; m < sizeof(markers) / sizeof(markers[0]); m++)
			{
				double nodata = markers[m];
				rt_raster src = rt_raster_new(3, 3);
				int bidx;
				rt_band sb;

				CU_ASSERT_FATAL(src != NULL);
				rt_raster_set_offsets(src, 0.0, 3.0);
				rt_raster_set_scale(src, 1.0, -1.0);
				bidx = rt_raster_generate_nodata_band(src, PT_16BF, nodata, 0);
				CU_ASSERT_FATAL(bidx == 0);
				sb = rt_raster_get_band(src, 0);
				CU_ASSERT_FATAL(sb != NULL);
				CU_ASSERT_TRUE(rt_band_set_pixel(sb, 1, 1, 1.5, NULL));

				if (mixed)
				{
					rt_band sb1 = cu_add_band(src, PT_16BF, 0, 0.0);
					CU_ASSERT_FATAL(sb1 != NULL);
					CU_ASSERT_TRUE(rt_band_set_pixel(sb1, 1, 1, 2.5, NULL));
				}

				for (int use_vrt = 0; use_vrt < 2; use_vrt++)
				{
					rt_raster grid = use_vrt ? vrt_grid : fast_grid;
					rt_raster out = rt_raster_gdal_warp_to_grid(
					    src, grid, NULL, NULL, GRA_NearestNeighbour, 0.125);
					rt_band ob;
					double got_nd = 0.0, v = 0.0;
					bool isnd = false;
					GDALDriverH drv = NULL;
					int destroy_drv = 0;
					GDALDatasetH ds;
					GDALRasterBandH gb, mb;
					uint8_t mask[25] = {0};

					CU_ASSERT_FATAL(out != NULL);
					ob = rt_raster_get_band(out, 0);
					CU_ASSERT_FATAL(ob != NULL);
					CU_ASSERT_TRUE(rt_band_get_hasnodata_flag(ob) != FALSE);
					CU_ASSERT_TRUE(rt_band_get_nodata(ob, &got_nd));
					if (isinf(nodata))
					{
						CU_ASSERT_TRUE(isinf(got_nd));
						CU_ASSERT_EQUAL(signbit(got_nd) ? 1 : 0, signbit(nodata) ? 1 : 0);
					}
					else
					{
						CU_ASSERT_DOUBLE_EQUAL(got_nd, nodata, 0.0);
					}

					CU_ASSERT_TRUE(rt_band_get_pixel(ob, 0, 0, &v, &isnd));
					CU_ASSERT_TRUE(isnd);
					CU_ASSERT_TRUE(rt_band_get_pixel(ob, 1, 1, &v, &isnd));
					CU_ASSERT_TRUE(isnd);
					CU_ASSERT_TRUE(rt_band_get_pixel(ob, 2, 2, &v, &isnd));
					CU_ASSERT_FALSE(isnd);
					CU_ASSERT_DOUBLE_EQUAL(v, 1.5, 1e-3);

					ds = rt_raster_to_gdal_mem(out, NULL, NULL, NULL, 0, &drv, &destroy_drv);
					CU_ASSERT_FATAL(ds != NULL);
					gb = GDALGetRasterBand(ds, 1);
					CU_ASSERT_FATAL(gb != NULL);
					mb = GDALGetMaskBand(gb);
					CU_ASSERT_FATAL(mb != NULL);
					CU_ASSERT_EQUAL(
					    GDALRasterIO(mb, GF_Read, 0, 0, 5, 5, mask, 5, 5, GDT_Byte, 0, 0), CE_None);
					CU_ASSERT_EQUAL(mask[0 * 5 + 0], 0);
					CU_ASSERT_EQUAL(mask[1 * 5 + 1], 0);
					CU_ASSERT_EQUAL(mask[2 * 5 + 2], 255);

					if (mixed)
					{
						rt_band ob1 = rt_raster_get_band(out, 1);
						CU_ASSERT_FATAL(ob1 != NULL);
						CU_ASSERT_FALSE(rt_band_get_hasnodata_flag(ob1) != FALSE);
						CU_ASSERT_TRUE(rt_band_get_pixel(ob1, 0, 0, &v, &isnd));
						CU_ASSERT_FALSE(isnd);
						CU_ASSERT_DOUBLE_EQUAL(v, 0.0, 1e-6);
						CU_ASSERT_TRUE(rt_band_get_pixel(ob1, 2, 2, &v, &isnd));
						CU_ASSERT_FALSE(isnd);
						CU_ASSERT_DOUBLE_EQUAL(v, 2.5, 1e-3);
					}

					GDALClose(ds);
					if (destroy_drv && drv)
						GDALDestroyDriver(drv);
					cu_free_raster(out);
				}

				cu_free_raster(src);
			}
		}

		rt_raster_destroy(fast_grid);
		rt_raster_destroy(vrt_grid);
	}

	/* Failing offline band reads inside rt_raster_to_gdal_mem must not publish MEM driver ownership. */
	{
		static const rt_pixtype off_pts[] = {PT_8BUI, PT_16BF};
		for (size_t i = 0; i < sizeof(off_pts) / sizeof(off_pts[0]); i++)
		{
			rt_raster r = rt_raster_new(2, 2);
			rt_band b = rt_band_new_offline(2, 2, off_pts[i], 0, 0.0, 0, "/nonexistent_cu_offline.tif");
			GDALDriverH drv = (GDALDriverH)(uintptr_t)0x1;
			int destroy_drv = 99;
			GDALDatasetH ds;

			CU_ASSERT_FATAL(r != NULL && b != NULL);
			CU_ASSERT_EQUAL(rt_raster_add_band(r, b, 0), 0);

			ds = rt_raster_to_gdal_mem(r, NULL, NULL, NULL, 0, &drv, &destroy_drv);
			CU_ASSERT_PTR_NULL(ds);
			CU_ASSERT_PTR_NULL(drv);
			CU_ASSERT_EQUAL(destroy_drv, 0);

			cu_free_raster(r);
		}
	}

	/* 64BF Average (and RMS on GDAL >= 3.3) with nodata and NaN */
	{
		rt_raster src = rt_raster_new(4, 4);
		rt_raster_set_offsets(src, 0.0, 4.0);
		rt_raster_set_scale(src, 1.0, -1.0);
		rt_band b = cu_add_band(src, PT_64BF, 1, -999.0);
		CU_ASSERT_FATAL(b != NULL);
		for (int y = 0; y < 4; y++)
			for (int x = 0; x < 4; x++)
				rt_band_set_pixel(b, x, y, (x < 2 && y < 2) ? -999.0 : 4.0, NULL);
		rt_band_set_pixel(b, 2, 0, 8.0, NULL);
		rt_band_set_pixel(b, 3, 0, 8.0, NULL);

		int w2 = 2, h2 = 2;
		rt_raster avg = rt_raster_gdal_warp(
		    src, NULL, NULL, NULL, NULL, &w2, &h2, NULL, NULL, NULL, NULL, NULL, NULL, GRA_Average, 0.0);
		CU_ASSERT_FATAL(avg != NULL);
		double v = 0.0;
		bool nd = false;
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(avg, 0), 0, 0, &v, &nd));
		CU_ASSERT_TRUE(nd);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(avg, 0), 1, 0, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 6.0, 1e-9);
		cu_free_raster(avg);

#if POSTGIS_GDAL_VERSION >= 30300
		rt_raster rms = rt_raster_gdal_warp(
		    src, NULL, NULL, NULL, NULL, &w2, &h2, NULL, NULL, NULL, NULL, NULL, NULL, GRA_RMS, 0.0);
		CU_ASSERT_FATAL(rms != NULL);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(rms, 0), 0, 0, &v, &nd));
		CU_ASSERT_TRUE(nd);
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(rms, 0), 1, 0, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, sqrt((64.0 + 64.0 + 16.0 + 16.0) / 4.0), 1e-9);
		cu_free_raster(rms);
#endif
		cu_free_raster(src);
	}

	/* Disjoint X with overlapping Y must not hang in border loop and must fill nodata */
	{
		rt_raster src = rt_raster_new(4, 4);
		rt_raster_set_offsets(src, 0.0, 4.0);
		rt_raster_set_scale(src, 1.0, -1.0);
		cu_add_band(src, PT_8BUI, 1, 255.0);

		rt_raster grid = rt_raster_new(2, 2);
		rt_raster_set_offsets(grid, 10.0, 3.0);
		rt_raster_set_scale(grid, 1.0, -1.0);

		rt_raster out = rt_raster_gdal_warp_to_grid(src, grid, NULL, NULL, GRA_NearestNeighbour, 0.125);
		CU_ASSERT_FATAL(out != NULL);
		double v = 0.0;
		bool nd = false;
		CU_ASSERT_TRUE(rt_band_get_pixel(rt_raster_get_band(out, 0), 0, 0, &v, &nd));
		CU_ASSERT_TRUE(nd);
		cu_free_raster(out);
		rt_raster_destroy(grid);
		cu_free_raster(src);
	}
}

static void
test_gdal_warp_rasterio_interrupt(void)
{
	rt_raster rast_in = rt_raster_new(256, 256);
	rt_band b = cu_add_band(rast_in, PT_8BUI, 0, 0);
	CU_ASSERT_FATAL(rast_in != NULL && b != NULL);
	rt_raster_set_offsets(rast_in, 0.0, 256.0);
	rt_raster_set_scale(rast_in, 1.0, -1.0);

	int dw = 128, dh = 128;
	gdal_warp_interrupt_callback_count = 0;
	lwinterrupt_callback *previous_callback = lwgeom_register_interrupt_callback(gdal_warp_request_interrupt);
	rt_raster rast_out = rt_raster_gdal_warp(
	    rast_in, NULL, NULL, NULL, NULL, &dw, &dh, NULL, NULL, NULL, NULL, NULL, NULL, GRA_NearestNeighbour, 0.125);
	lwgeom_register_interrupt_callback(previous_callback);
	lwgeom_cancel_interrupt();

	CU_ASSERT(gdal_warp_interrupt_callback_count > 0);
	CU_ASSERT_PTR_NULL(rast_out);

	if (rast_out)
		cu_free_raster(rast_out);
	cu_free_raster(rast_in);
}

static void
test_gdal_warp_does_not_leak_vrt_driver(void)
{
	GDALDriverH saved_vrt = GDALGetDriverByName("VRT");
	rt_raster src = rt_raster_new(4, 4);
	int dw = 2, dh = 2;

	CU_ASSERT_FATAL(src && cu_add_band(src, PT_8BUI, 0, 0));
	rt_raster_set_offsets(src, 10.0, 20.0);
	rt_raster_set_scale(src, 1.0, -1.0);
	rt_raster_set_skews(src, 0.1, 0.1);
	if (saved_vrt)
		GDALDeregisterDriver(saved_vrt);
	CU_ASSERT_FALSE(rt_util_gdal_driver_registered("VRT"));

	rt_raster out = rt_raster_gdal_warp(
	    src, NULL, NULL, NULL, NULL, &dw, &dh, NULL, NULL, NULL, NULL, NULL, NULL, GRA_Bilinear, 0.125);
	CU_ASSERT_PTR_NOT_NULL(out);
	CU_ASSERT_FALSE(rt_util_gdal_driver_registered("VRT"));
	if (out)
		cu_free_raster(out);
	if (saved_vrt)
		GDALRegisterDriver(saved_vrt);
	cu_free_raster(src);
}

/* register tests */
static void test_gdal_local_path_exists(void) {
	/* Database connection strings name no file and go to GDAL */
	CU_ASSERT(rt_util_gdal_local_path_exists("PG:host=/nonexistent dbname=x table=y"));
	CU_ASSERT(rt_util_gdal_local_path_exists("pg:dbname=x"));
	CU_ASSERT(rt_util_gdal_local_path_exists("GEORASTER:user/pass@db,t,c"));
	/* Missing files are refused, also behind a file driver prefix */
	CU_ASSERT(!rt_util_gdal_local_path_exists("/nonexistent/x.tif"));
	CU_ASSERT(!rt_util_gdal_local_path_exists("HDF5:/nonexistent/x.h5:x"));
	CU_ASSERT(!rt_util_gdal_local_path_exists("HDF5:%s0: "));
	CU_ASSERT(!rt_util_gdal_local_path_exists("PGX:host=x"));
}

static lwvarlena_t *
cu_wkt_to_wkb(const char *wkt)
{
	LWGEOM *geom = lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE);
	lwvarlena_t *wkb;

	CU_ASSERT_PTR_NOT_NULL_FATAL(geom);
	wkb = lwgeom_to_wkb_varlena(geom, WKB_SFSQL);
	lwgeom_free(geom);
	CU_ASSERT_PTR_NOT_NULL_FATAL(wkb);
	return wkb;
}

static void
test_raster_burn_geom(void)
{
	/* 1. Multi-band burn + NULL element (nodata vs no-nodata) + keep_nodata */
	{
		rt_raster rast = rt_raster_new(4, 4);
		rt_band b0, b1, b2;
		lwvarlena_t *wkb;
		double vals[3] = {100.0, 0.0, 200.0};
		bool isnull[3] = {false, true, false};
		double v = 0.0;
		bool nd = false;

		CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
		rt_raster_set_offsets(rast, 0.0, 0.0);
		rt_raster_set_scale(rast, 1.0, -1.0);
		b0 = cu_add_band(rast, PT_8BUI, 1, 0.0);
		b1 = cu_add_band(rast, PT_8BUI, 1, 255.0);
		b2 = cu_add_band(rast, PT_8BUI, 0, 0.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b1);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b2);

		/* Pre-fill b0 with 10, b1 with 20, b2 with 30, except (1,1) in b0 is NODATA (0). */
		for (int y = 0; y < 4; y++)
		{
			for (int x = 0; x < 4; x++)
			{
				CU_ASSERT_TRUE(rt_band_set_pixel(b0, x, y, (x == 1 && y == 1) ? 0.0 : 10.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b1, x, y, 20.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b2, x, y, 30.0, NULL));
			}
		}

		/* Burn first 2 bands with keep_nodata=true over [1..3] x [-3..-1] (pixels 1..2, 1..2) */
		wkb = cu_wkt_to_wkb("POLYGON((1 -1, 3 -1, 3 -3, 1 -3, 1 -1))");
		CU_ASSERT_TRUE(rt_raster_burn_geom(rast,
						   (const unsigned char *)wkb->data,
						   LWSIZE_GET(wkb->size) - LWVARHDRSZ,
						   2,
						   vals,
						   isnull,
						   true,
						   false));
		lwfree(wkb);

		/* (1,1) in b0 was NODATA so keep_nodata kept it; (2,1) became 100 */
		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 1, 1, &v, &nd));
		CU_ASSERT_TRUE(nd);
		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 2, 1, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 100.0, 1e-9);

		/* b1 received NULL -> band NODATA (255) at (1,1) and (2,1) */
		CU_ASSERT_TRUE(rt_band_get_pixel(b1, 1, 1, &v, &nd));
		CU_ASSERT_TRUE(nd);
		CU_ASSERT_TRUE(rt_band_get_pixel(b1, 0, 0, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 20.0, 1e-9);

		/* b2 was untouched since nvals == 2 */
		CU_ASSERT_TRUE(rt_band_get_pixel(b2, 1, 1, &v, &nd));
		CU_ASSERT_DOUBLE_EQUAL(v, 30.0, 1e-9);

		/* NULL on band 2 (no nodata defined) skips band 2 without failing */
		{
			double vals3[3] = {50.0, 60.0, 0.0};
			bool isnull3[3] = {false, false, true};
			wkb = cu_wkt_to_wkb("POLYGON((0 0, 1 0, 1 -1, 0 -1, 0 0))");
			CU_ASSERT_TRUE(rt_raster_burn_geom(rast,
							   (const unsigned char *)wkb->data,
							   LWSIZE_GET(wkb->size) - LWVARHDRSZ,
							   3,
							   vals3,
							   isnull3,
							   false,
							   false));
			lwfree(wkb);
			CU_ASSERT_TRUE(rt_band_get_pixel(b0, 0, 0, &v, &nd));
			CU_ASSERT_DOUBLE_EQUAL(v, 50.0, 1e-9);
			CU_ASSERT_TRUE(rt_band_get_pixel(b2, 0, 0, &v, &nd));
			CU_ASSERT_DOUBLE_EQUAL(v, 30.0, 1e-9);
		}

		/* Error on nvals > numBands */
		cu_error_msg_reset();
		{
			double vals4[4] = {1, 2, 3, 4};
			bool isnull4[4] = {false, false, false, false};
			wkb = cu_wkt_to_wkb("POINT(0.5 -0.5)");
			CU_ASSERT_FALSE(rt_raster_burn_geom(rast,
							    (const unsigned char *)wkb->data,
							    LWSIZE_GET(wkb->size) - LWVARHDRSZ,
							    4,
							    vals4,
							    isnull4,
							    false,
							    false));
			lwfree(wkb);
		}

		cu_free_raster(rast);
	}

	/* 2. Out-of-extent clipping & disjoint & empty geom */
	{
		rt_raster rast = rt_raster_new(3, 3);
		rt_band b0;
		lwvarlena_t *wkb;
		double vals[1] = {77.0};
		bool isnull[1] = {false};
		double v = 0.0;

		CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
		rt_raster_set_offsets(rast, 0.0, 0.0);
		rt_raster_set_scale(rast, 1.0, -1.0);
		b0 = cu_add_band(rast, PT_8BUI, 1, 0.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b0);
		for (int y = 0; y < 3; y++)
			for (int x = 0; x < 3; x++)
				CU_ASSERT_TRUE(rt_band_set_pixel(b0, x, y, 5.0, NULL));

		/* Partially overlapping extending far outside (-5..1.5, -1.5..5) -> only (0,0) and (1,0), (0,1), (1,1)
		 */
		wkb = cu_wkt_to_wkb("POLYGON((-5 5, 2 5, 2 -2, -5 -2, -5 5))");
		CU_ASSERT_TRUE(rt_raster_burn_geom(rast,
						   (const unsigned char *)wkb->data,
						   LWSIZE_GET(wkb->size) - LWVARHDRSZ,
						   1,
						   vals,
						   isnull,
						   false,
						   false));
		lwfree(wkb);

		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 0, 0, &v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(v, 77.0, 1e-9);
		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 2, 2, &v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(v, 5.0, 1e-9);

		/* Far outside geometry -> no-op */
		wkb = cu_wkt_to_wkb("POINT(1000000000 1000000000)");
		CU_ASSERT_TRUE(rt_raster_burn_geom(rast,
						   (const unsigned char *)wkb->data,
						   LWSIZE_GET(wkb->size) - LWVARHDRSZ,
						   1,
						   vals,
						   isnull,
						   false,
						   false));
		lwfree(wkb);

		/* Empty geometry -> no-op */
		wkb = cu_wkt_to_wkb("POLYGON EMPTY");
		CU_ASSERT_TRUE(rt_raster_burn_geom(rast,
						   (const unsigned char *)wkb->data,
						   LWSIZE_GET(wkb->size) - LWVARHDRSZ,
						   1,
						   vals,
						   isnull,
						   false,
						   false));
		lwfree(wkb);

		cu_free_raster(rast);
	}

	/* 3. touched=false vs touched=true on a thin polygon sliver */
	{
		rt_raster rast = rt_raster_new(3, 3);
		rt_band b0;
		lwvarlena_t *wkb;
		double vals[1] = {42.0};
		bool isnull[1] = {false};
		double v = 0.0;

		CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
		rt_raster_set_offsets(rast, 0.0, 0.0);
		rt_raster_set_scale(rast, 1.0, -1.0);
		b0 = cu_add_band(rast, PT_8BUI, 1, 0.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b0);
		for (int y = 0; y < 3; y++)
			for (int x = 0; x < 3; x++)
				CU_ASSERT_TRUE(rt_band_set_pixel(b0, x, y, 1.0, NULL));

		/* Thin box inside corner of (0,0) not covering pixel center (0.5, -0.5) */
		wkb = cu_wkt_to_wkb("POLYGON((0.05 -0.05, 0.25 -0.05, 0.25 -0.25, 0.05 -0.25, 0.05 -0.05))");
		CU_ASSERT_TRUE(rt_raster_burn_geom(rast,
						   (const unsigned char *)wkb->data,
						   LWSIZE_GET(wkb->size) - LWVARHDRSZ,
						   1,
						   vals,
						   isnull,
						   false,
						   false));
		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 0, 0, &v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(v, 1.0, 1e-9);

		CU_ASSERT_TRUE(rt_raster_burn_geom(rast,
						   (const unsigned char *)wkb->data,
						   LWSIZE_GET(wkb->size) - LWVARHDRSZ,
						   1,
						   vals,
						   isnull,
						   false,
						   true));
		lwfree(wkb);
		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 0, 0, &v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(v, 42.0, 1e-9);

		cu_free_raster(rast);
	}

	/* 4. Rotated/skewed raster */
	{
		rt_raster rast = rt_raster_new(4, 4);
		rt_band b0;
		lwvarlena_t *wkb;
		double vals[1] = {88.0};
		bool isnull[1] = {false};
		double xw = 0.0, yw = 0.0, v = 0.0;

		CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
		rt_raster_set_offsets(rast, 10.0, 20.0);
		rt_raster_set_scale(rast, 0.8, -0.8);
		rt_raster_set_skews(rast, 0.6, 0.6);
		b0 = cu_add_band(rast, PT_8BUI, 1, 0.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b0);
		for (int y = 0; y < 4; y++)
			for (int x = 0; x < 4; x++)
				CU_ASSERT_TRUE(rt_band_set_pixel(b0, x, y, 1.0, NULL));

		/* Point at center of cell (2, 1) */
		CU_ASSERT_TRUE(rt_raster_cell_to_geopoint(rast, 2.5, 1.5, &xw, &yw, NULL));
		char wkt[128];
		snprintf(wkt, sizeof(wkt), "POINT(%.12f %.12f)", xw, yw);
		wkb = cu_wkt_to_wkb(wkt);
		CU_ASSERT_TRUE(rt_raster_burn_geom(rast,
						   (const unsigned char *)wkb->data,
						   LWSIZE_GET(wkb->size) - LWVARHDRSZ,
						   1,
						   vals,
						   isnull,
						   false,
						   false));
		lwfree(wkb);

		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 2, 1, &v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(v, 88.0, 1e-9);
		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 0, 0, &v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(v, 1.0, 1e-9);

		cu_free_raster(rast);
	}
}

static void
test_raster_burn_geom_blend(void)
{
	/* 1. Opacity blending on 8BUI and 64BF + keep_nodata / NODATA overwrite */
	{
		rt_raster rast = rt_raster_new(3, 3);
		rt_band b0, b1;
		lwvarlena_t *wkb;
		double vals[2] = {200.0, 100.0};
		bool isnull[2] = {false, false};
		double v = 0.0;
		bool nd = false;

		CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
		rt_raster_set_offsets(rast, 0.0, 0.0);
		rt_raster_set_scale(rast, 1.0, -1.0);
		b0 = cu_add_band(rast, PT_8BUI, 1, 0.0);
		b1 = cu_add_band(rast, PT_64BF, 1, -9999.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b0 && b1);

		for (int y = 0; y < 3; y++)
		{
			for (int x = 0; x < 3; x++)
			{
				CU_ASSERT_TRUE(rt_band_set_pixel(b0, x, y, (x == 1 && y == 1) ? 0.0 : 20.0, NULL));
				CU_ASSERT_TRUE(rt_band_set_pixel(b1, x, y, (x == 2 && y == 1) ? -9999.0 : 10.0, NULL));
			}
		}

		/* Burn [1,3] x [-2,-1] (pixels (1,1) and (2,1)) with opacity=0.25, keep_nodata=false */
		wkb = cu_wkt_to_wkb("POLYGON((1 -1, 3 -1, 3 -2, 1 -2, 1 -1))");
		CU_ASSERT_TRUE(rt_raster_burn_geom_blend(rast,
							 (const unsigned char *)wkb->data,
							 LWSIZE_GET(wkb->size) - LWVARHDRSZ,
							 2,
							 vals,
							 isnull,
							 false,
							 false,
							 0.25,
							 false));
		lwfree(wkb);

		/* (1,1) on b0 was NODATA -> overwritten directly with 200 (not blended with 0) */
		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 1, 1, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 200.0, 1e-9);
		/* (2,1) on b0 was 20 -> 20*0.75 + 200*0.25 = 65 */
		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 2, 1, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 65.0, 1e-9);
		/* (1,1) on b1 was 10 -> 10*0.75 + 100*0.25 = 32.5 */
		CU_ASSERT_TRUE(rt_band_get_pixel(b1, 1, 1, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 32.5, 1e-9);
		/* (2,1) on b1 was NODATA (-9999) -> overwritten directly with 100 */
		CU_ASSERT_TRUE(rt_band_get_pixel(b1, 2, 1, &v, &nd));
		CU_ASSERT_FALSE(nd);
		CU_ASSERT_DOUBLE_EQUAL(v, 100.0, 1e-9);

		/* keep_nodata=true preserves NODATA on (0,0) when reset to NODATA */
		CU_ASSERT_TRUE(rt_band_set_pixel(b0, 0, 0, 0.0, NULL));
		wkb = cu_wkt_to_wkb("POLYGON((0 0, 1 0, 1 -1, 0 -1, 0 0))");
		CU_ASSERT_TRUE(rt_raster_burn_geom_blend(rast,
							 (const unsigned char *)wkb->data,
							 LWSIZE_GET(wkb->size) - LWVARHDRSZ,
							 1,
							 vals,
							 isnull,
							 true,
							 false,
							 0.5,
							 false));
		lwfree(wkb);
		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 0, 0, &v, &nd));
		CU_ASSERT_TRUE(nd);

		cu_free_raster(rast);
	}

	/* 2. Antialias 4x4 subpixel coverage (0.25 and 0.5 coverage) */
	{
		rt_raster rast = rt_raster_new(2, 2);
		rt_band b0;
		lwvarlena_t *wkb;
		double vals[1] = {200.0};
		bool isnull[1] = {false};
		double v = 0.0;

		CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
		rt_raster_set_offsets(rast, 0.0, 0.0);
		rt_raster_set_scale(rast, 1.0, -1.0);
		b0 = cu_add_band(rast, PT_8BUI, 1, 0.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b0);
		for (int y = 0; y < 2; y++)
			for (int x = 0; x < 2; x++)
				CU_ASSERT_TRUE(rt_band_set_pixel(b0, x, y, 40.0, NULL));

		/* Left half of (0,0) [0..0.5, -1..0] -> 8/16 = 0.5 coverage -> 40*0.5 + 200*0.5 = 120 */
		wkb = cu_wkt_to_wkb("POLYGON((0 0, 0.5 0, 0.5 -1, 0 -1, 0 0))");
		CU_ASSERT_TRUE(rt_raster_burn_geom_blend(rast,
							 (const unsigned char *)wkb->data,
							 LWSIZE_GET(wkb->size) - LWVARHDRSZ,
							 1,
							 vals,
							 isnull,
							 false,
							 false,
							 1.0,
							 true));
		lwfree(wkb);
		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 0, 0, &v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(v, 120.0, 1e-9);
		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 1, 0, &v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(v, 40.0, 1e-9);

		/* Top-left quarter of (1,0) [1..1.5, -0.5..0] -> 4/16 = 0.25 coverage -> 40*0.75 + 200*0.25 = 80 */
		wkb = cu_wkt_to_wkb("POLYGON((1 0, 1.5 0, 1.5 -0.5, 1 -0.5, 1 0))");
		CU_ASSERT_TRUE(rt_raster_burn_geom_blend(rast,
							 (const unsigned char *)wkb->data,
							 LWSIZE_GET(wkb->size) - LWVARHDRSZ,
							 1,
							 vals,
							 isnull,
							 false,
							 false,
							 1.0,
							 true));
		lwfree(wkb);
		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 1, 0, &v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(v, 80.0, 1e-9);

		cu_free_raster(rast);
	}

	/* 3. Disjoint geometry, zero opacity, and invalid opacity errors */
	{
		rt_raster rast = rt_raster_new(2, 2);
		rt_band b0;
		lwvarlena_t *wkb;
		double vals[1] = {99.0};
		bool isnull[1] = {false};
		double v = 0.0;

		CU_ASSERT_PTR_NOT_NULL_FATAL(rast);
		rt_raster_set_offsets(rast, 0.0, 0.0);
		rt_raster_set_scale(rast, 1.0, -1.0);
		b0 = cu_add_band(rast, PT_8BUI, 1, 0.0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(b0);
		for (int y = 0; y < 2; y++)
			for (int x = 0; x < 2; x++)
				CU_ASSERT_TRUE(rt_band_set_pixel(b0, x, y, 10.0, NULL));

		wkb = cu_wkt_to_wkb("POINT(1000000000 1000000000)");
		CU_ASSERT_TRUE(rt_raster_burn_geom_blend(rast,
							 (const unsigned char *)wkb->data,
							 LWSIZE_GET(wkb->size) - LWVARHDRSZ,
							 1,
							 vals,
							 isnull,
							 false,
							 false,
							 0.5,
							 true));
		lwfree(wkb);

		wkb = cu_wkt_to_wkb("POLYGON((0 0, 2 0, 2 -2, 0 -2, 0 0))");
		CU_ASSERT_TRUE(rt_raster_burn_geom_blend(rast,
							 (const unsigned char *)wkb->data,
							 LWSIZE_GET(wkb->size) - LWVARHDRSZ,
							 1,
							 vals,
							 isnull,
							 false,
							 false,
							 0.0,
							 true));
		CU_ASSERT_TRUE(rt_band_get_pixel(b0, 0, 0, &v, NULL));
		CU_ASSERT_DOUBLE_EQUAL(v, 10.0, 1e-9);

		cu_error_msg_reset();
		CU_ASSERT_FALSE(rt_raster_burn_geom_blend(rast,
							  (const unsigned char *)wkb->data,
							  LWSIZE_GET(wkb->size) - LWVARHDRSZ,
							  1,
							  vals,
							  isnull,
							  false,
							  false,
							  -0.1,
							  false));
		cu_error_msg_reset();
		CU_ASSERT_FALSE(rt_raster_burn_geom_blend(rast,
							  (const unsigned char *)wkb->data,
							  LWSIZE_GET(wkb->size) - LWVARHDRSZ,
							  1,
							  vals,
							  isnull,
							  false,
							  false,
							  1.5,
							  false));
		cu_error_msg_reset();
		CU_ASSERT_FALSE(rt_raster_burn_geom_blend(rast,
							  (const unsigned char *)wkb->data,
							  LWSIZE_GET(wkb->size) - LWVARHDRSZ,
							  1,
							  vals,
							  isnull,
							  false,
							  false,
							  NAN,
							  false));
		lwfree(wkb);
		cu_free_raster(rast);
	}
}

void gdal_suite_setup(void);
void
gdal_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("gdal", NULL, NULL);
	PG_ADD_TEST(suite, test_gdal_configured);
	PG_ADD_TEST(suite, test_gdal_local_path_exists);
	PG_ADD_TEST(suite, test_loader_cache_size);
	PG_ADD_TEST(suite, test_gdal_drivers);
	PG_ADD_TEST(suite, test_gdal_rasterize);
	PG_ADD_TEST(suite, test_gdal_polygonize);
	PG_ADD_TEST(suite, test_gdal_polygonize_interrupt);
	PG_ADD_TEST(suite, test_raster_to_gdal);
	PG_ADD_TEST(suite, test_gdal_clip_nodata);
	PG_ADD_TEST(suite, test_gdal_to_raster);
	PG_ADD_TEST(suite, test_gdal_warp);
	PG_ADD_TEST(suite, test_gdal_warp_default_upperleft);
	PG_ADD_TEST(suite, test_gdal_warp_default_signed_scale_skew);
	PG_ADD_TEST(suite, test_gdal_warp_default_signed_scale_explicit_upperleft);
	PG_ADD_TEST(suite, test_gdal_warp_default_skewed_grid_covers_input);
	PG_ADD_TEST(suite, test_gdal_warp_alignment_extent_precision);
	PG_ADD_TEST(suite, test_gdal_warp_preserves_data);
	PG_ADD_TEST(suite, test_gdal_warp_callback_interrupt);
	PG_ADD_TEST(suite, test_gdal_to_raster_interrupt);
	PG_ADD_TEST(suite, test_gdal_resample_alg_names);
	PG_ADD_TEST(suite, test_gdal_warp_rasterio_fastpath);
	PG_ADD_TEST(suite, test_gdal_warp_rasterio_interrupt);
	PG_ADD_TEST(suite, test_gdal_warp_does_not_leak_vrt_driver);
	PG_ADD_TEST(suite, test_raster_burn_geom);
	PG_ADD_TEST(suite, test_raster_burn_geom_blend);
}
