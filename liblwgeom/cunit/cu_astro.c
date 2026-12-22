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
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include <math.h>
#include "../postgis_config.h"
#include "CUnit/Basic.h"
#include "cu_tester.h"
#include "liblwgeom.h"

static void
test_solar_noaa_positions(void)
{
	double az = 0.0, alt = 0.0;

	/* Vernal equinox 2024-03-20T12:00:00Z at (0E, 0N) */
	CU_ASSERT_EQUAL(lw_sun_position(0.0, 0.0, 1710936000.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 85.387342, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(alt, 88.171406, 1e-4);

	/* June solstice 2024-06-21T12:00:00Z at (0E, 0N) */
	CU_ASSERT_EQUAL(lw_sun_position(0.0, 0.0, 1718971200.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 1.109890, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(alt, 66.565097, 1e-4);

	/* December solstice 2024-12-21T12:00:00Z at (0E, 0N) */
	CU_ASSERT_EQUAL(lw_sun_position(0.0, 0.0, 1734782400.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 180.967534, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(alt, 66.564904, 1e-4);

	/* Minsk 53.92N 27.56E on 2024-06-21T10:00:00Z */
	CU_ASSERT_EQUAL(lw_sun_position(27.56, 53.92, 1718964000.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 174.731823, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(alt, 59.448137, 1e-4);

	/* Keda 41.575N 41.85E on 2025-01-30 15:48+04 (11:48Z) */
	CU_ASSERT_EQUAL(lw_sun_position(41.85, 41.575, 1738237680.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 216.814488, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(alt, 22.433189, 1e-4);

	/* Sydney -33.87S 151.21E on 2024-12-21T02:00:00Z */
	CU_ASSERT_EQUAL(lw_sun_position(151.21, -33.87, 1734746400.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 351.534302, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(alt, 79.467991, 1e-4);

	/* Midnight negative altitude: Minsk 2024-01-15T22:00:00Z */
	CU_ASSERT_EQUAL(lw_sun_position(27.56, 53.92, 1705356000.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_TRUE(alt < -50.0);
	CU_ASSERT_DOUBLE_EQUAL(az, 351.793213, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(alt, -56.961211, 1e-4);
}

static void
test_solar_edge_cases(void)
{
	double az = 0.0, alt = 0.0;
	double az2 = 0.0, alt2 = 0.0;

	/* Geographic poles */
	CU_ASSERT_EQUAL(lw_sun_position(0.0, 90.0, 1718971200.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_TRUE(isfinite(az) && az >= 0.0 && az < 360.0);
	CU_ASSERT_DOUBLE_EQUAL(alt, 23.474229, 1e-4);

	CU_ASSERT_EQUAL(lw_sun_position(0.0, -90.0, 1734782400.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_TRUE(isfinite(az) && az >= 0.0 && az < 360.0);
	CU_ASSERT_DOUBLE_EQUAL(alt, 23.475539, 1e-4);

	/* Exact zenith -> azimuth must be well-defined 0.0, altitude 90.0 */
	CU_ASSERT_EQUAL(lw_sun_position(0.48121487323825274, 23.437237957038786, 1718971200.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 0.0, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(alt, 90.0, 1e-6);

	/* Exact nadir -> well-defined 0.0 azimuth and bounded refraction */
	CU_ASSERT_EQUAL(lw_sun_position(0.48121487323825274 - 180.0, -23.437237957038786, 1718971200.0, &az, &alt),
			LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 0.0, 1e-9);
	CU_ASSERT_TRUE(isfinite(alt) && alt <= -89.999);

	/* Longitude wrapping invariance */
	CU_ASSERT_EQUAL(lw_sun_position(27.56, 53.92, 1718964000.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_EQUAL(lw_sun_position(387.56, 53.92, 1718964000.0, &az2, &alt2), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, az2, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(alt, alt2, 1e-9);

	CU_ASSERT_EQUAL(lw_sun_position(-332.44, 53.92, 1718964000.0, &az2, &alt2), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, az2, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(alt, alt2, 1e-9);

	/* Pre-1970 negative unix timestamp */
	CU_ASSERT_EQUAL(lw_sun_position(0.0, 0.0, -86400.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_TRUE(isfinite(az) && az >= 0.0 && az < 360.0 && isfinite(alt));
}

static void
test_lunar_positions(void)
{
	double az = 0.0, alt = 0.0, illum = 0.0;
	double az2 = 0.0, alt2 = 0.0, illum2 = 0.0;

	/* Wolf Full Moon at Keda (41.85E, 41.575N) on 2025-01-13 19:30+04 */
	CU_ASSERT_EQUAL(lw_moon_position(41.85, 41.575, 1736782200.0, &az, &alt, &illum), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 72.485523, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(alt, 20.124344, 1e-4);
	CU_ASSERT_TRUE(illum > 0.99 && illum <= 1.0);

	/* Wolf Full Moon near transit at Keda on 2025-01-14 01:00+04 */
	CU_ASSERT_EQUAL(lw_moon_position(41.85, 41.575, 1736802000.0, &az, &alt, &illum), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 162.260792, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(alt, 73.527482, 1e-4);
	CU_ASSERT_TRUE(illum > 0.99 && illum <= 1.0);

	/* New Moon 2025-01-29 12:36Z */
	CU_ASSERT_EQUAL(lw_moon_position(0.0, 0.0, 1738154160.0, &az, &alt, &illum), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 191.579291, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(alt, 67.691076, 1e-4);
	CU_ASSERT_TRUE(illum >= 0.0 && illum < 0.01);

	/* First Quarter 2025-01-06 23:56Z */
	CU_ASSERT_EQUAL(lw_moon_position(0.0, 0.0, 1736207760.0, &az, &alt, &illum), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 277.979567, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(alt, -1.570947, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(illum, 0.501134, 1e-3);

	/* Southern hemisphere (Sydney 2025-01-13 22:00Z, below horizon) */
	CU_ASSERT_EQUAL(lw_moon_position(151.21, -33.87, 1736805600.0, &az, &alt, &illum), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 278.915765, 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(alt, -37.489801, 1e-4);
	CU_ASSERT_TRUE(illum > 0.99 && illum <= 1.0);

	/* Geographic poles (finite, az in [0, 360)) */
	CU_ASSERT_EQUAL(lw_moon_position(0.0, 90.0, 1736782200.0, &az, &alt, &illum), LW_SUCCESS);
	CU_ASSERT_TRUE(isfinite(az) && az >= 0.0 && az < 360.0 && isfinite(alt));
	CU_ASSERT_DOUBLE_EQUAL(alt, 25.773582, 1e-4);

	CU_ASSERT_EQUAL(lw_moon_position(0.0, -90.0, 1736782200.0, &az, &alt, &illum), LW_SUCCESS);
	CU_ASSERT_TRUE(isfinite(az) && az >= 0.0 && az < 360.0 && isfinite(alt));

	/* Longitude wrapping invariance */
	CU_ASSERT_EQUAL(lw_moon_position(41.85, 41.575, 1736782200.0, &az, &alt, &illum), LW_SUCCESS);
	CU_ASSERT_EQUAL(lw_moon_position(401.85, 41.575, 1736782200.0, &az2, &alt2, &illum2), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, az2, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(alt, alt2, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(illum, illum2, 1e-12);
}

static void
test_astro_invalid_inputs(void)
{
	double az = 0.0, alt = 0.0, illum = 0.0;

	CU_ASSERT_EQUAL(lw_sun_position(0.0, 0.0, 1718971200.0, NULL, &alt), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position(0.0, 0.0, 1718971200.0, &az, NULL), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position(NAN, 0.0, 1718971200.0, &az, &alt), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position(0.0, NAN, 1718971200.0, &az, &alt), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position(0.0, 0.0, NAN, &az, &alt), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position(INFINITY, 0.0, 1718971200.0, &az, &alt), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position(0.0, -INFINITY, 1718971200.0, &az, &alt), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position(0.0, 0.0, INFINITY, &az, &alt), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position(0.0, 90.001, 1718971200.0, &az, &alt), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position(0.0, -90.001, 1718971200.0, &az, &alt), LW_FAILURE);

	CU_ASSERT_EQUAL(lw_moon_position(0.0, 0.0, 1736782200.0, NULL, &alt, &illum), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_moon_position(0.0, 0.0, 1736782200.0, &az, NULL, &illum), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_moon_position(0.0, 0.0, 1736782200.0, &az, &alt, NULL), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_moon_position(NAN, 0.0, 1736782200.0, &az, &alt, &illum), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_moon_position(0.0, NAN, 1736782200.0, &az, &alt, &illum), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_moon_position(0.0, 0.0, NAN, &az, &alt, &illum), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_moon_position(INFINITY, 0.0, 1736782200.0, &az, &alt, &illum), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_moon_position(0.0, 90.001, 1736782200.0, &az, &alt, &illum), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_moon_position(0.0, -90.001, 1736782200.0, &az, &alt, &illum), LW_FAILURE);

	CU_ASSERT_EQUAL(lw_sun_position_mars(0.0, 0.0, 947116800.0, NULL, &alt), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position_mars(0.0, 0.0, 947116800.0, &az, NULL), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position_mars(NAN, 0.0, 947116800.0, &az, &alt), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position_mars(0.0, 90.001, 947116800.0, &az, &alt), LW_FAILURE);

	CU_ASSERT_EQUAL(lw_sun_position_moon(0.0, 0.0, 1736812800.0, NULL, &alt), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position_moon(0.0, 0.0, 1736812800.0, &az, NULL), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position_moon(0.0, INFINITY, 1736812800.0, &az, &alt), LW_FAILURE);
	CU_ASSERT_EQUAL(lw_sun_position_moon(0.0, -90.001, 1736812800.0, &az, &alt), LW_FAILURE);
}

static void
test_solar_mars_positions(void)
{
	double az = 0.0, alt = 0.0;
	double az2 = 0.0, alt2 = 0.0;

	/* NASA GISS Mars24 Ex1: 0E, 0N, 2000-01-06T00:00:00Z */
	CU_ASSERT_EQUAL(lw_sun_position_mars(0.0, 0.0, 947116800.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 191.039, 1e-2);
	CU_ASSERT_DOUBLE_EQUAL(alt, -64.262, 1e-2);

	/* NASA GISS Mars24 Ex2: 175.298E, -14.640N, 2004-01-03T13:46:31Z */
	CU_ASSERT_EQUAL(lw_sun_position_mars(175.298, -14.640, 1073137591.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 179.994, 1e-2);
	CU_ASSERT_DOUBLE_EQUAL(alt, -61.940, 1e-2);

	/* Morning vs afternoon at Mars (0E, 0N) on 2000-01-06 */
	CU_ASSERT_EQUAL(lw_sun_position_mars(0.0, 0.0, 947152800.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_TRUE(az > 90.0 && az < 180.0 && alt > 40.0);

	CU_ASSERT_EQUAL(lw_sun_position_mars(0.0, 0.0, 947167200.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_TRUE(az > 180.0 && az < 270.0 && alt > 50.0);

	/* Mars poles & longitude wrapping invariance */
	CU_ASSERT_EQUAL(lw_sun_position_mars(0.0, 90.0, 947116800.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_TRUE(isfinite(az) && az >= 0.0 && az < 360.0 && isfinite(alt));

	CU_ASSERT_EQUAL(lw_sun_position_mars(175.298, -14.640, 1073137591.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_EQUAL(lw_sun_position_mars(535.298, -14.640, 1073137591.0, &az2, &alt2), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, az2, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(alt, alt2, 1e-9);
}

static void
test_solar_moon_positions(void)
{
	double az = 0.0, alt = 0.0;
	double az2 = 0.0, alt2 = 0.0;

	/* Apollo 11 Tranquility Base (23.4731E, 0.6741N) on 1969-07-20T20:17:00Z */
	CU_ASSERT_EQUAL(lw_sun_position_moon(23.4731, 0.6741, -14182980.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 88.82, 0.1);
	CU_ASSERT_DOUBLE_EQUAL(alt, 10.69, 0.1);

	/* Shackleton Crater South Pole rim (0E, -89.5N) on 2025-01-14T00:00:00Z */
	CU_ASSERT_EQUAL(lw_sun_position_moon(0.0, -89.5, 1736812800.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 4.20, 0.1);
	CU_ASSERT_DOUBLE_EQUAL(alt, 1.87, 0.1);

	/* Tycho Crater (-11.22E, -43.31N) on 2025-01-14T00:00:00Z */
	CU_ASSERT_EQUAL(lw_sun_position_moon(-11.22, -43.31, 1736812800.0, &az, &alt), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, 22.44, 0.1);
	CU_ASSERT_DOUBLE_EQUAL(alt, 45.86, 0.1);

	/* Longitude wrapping invariance */
	CU_ASSERT_EQUAL(lw_sun_position_moon(348.78, -43.31, 1736812800.0, &az2, &alt2), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(az, az2, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(alt, alt2, 1e-9);
}

static void
test_lwproj_celestial_body(void)
{
	LWPROJ *pj;

#if POSTGIS_PROJ_VERSION >= 80100
	pj = lwproj_from_str("EPSG:4326", "EPSG:4326");
	CU_ASSERT_PTR_NOT_NULL_FATAL(pj);
	CU_ASSERT_EQUAL(pj->source_celestial_body, LW_CELESTIAL_EARTH);
	CU_ASSERT_STRING_EQUAL(pj->source_celestial_body_name, "Earth");
	proj_destroy(pj->pj);
	lwfree(pj);

	pj = lwproj_from_str("EPSG:3857", "EPSG:3857");
	CU_ASSERT_PTR_NOT_NULL_FATAL(pj);
	CU_ASSERT_EQUAL(pj->source_celestial_body, LW_CELESTIAL_EARTH);
	CU_ASSERT_STRING_EQUAL(pj->source_celestial_body_name, "Earth");
	proj_destroy(pj->pj);
	lwfree(pj);

#if POSTGIS_PROJ_VERSION >= 90200
	/* PROJ 9.2+ resolves celestial bodies from ellipsoid parameters in PROJ strings. */
	pj = lwproj_from_str("+proj=longlat +a=3396190 +b=3376200 +no_defs",
			     "+proj=longlat +a=3396190 +b=3376200 +no_defs");
	CU_ASSERT_PTR_NOT_NULL_FATAL(pj);
	CU_ASSERT_EQUAL(pj->source_celestial_body, LW_CELESTIAL_MARS);
	CU_ASSERT_STRING_EQUAL(pj->source_celestial_body_name, "Mars");
	proj_destroy(pj->pj);
	lwfree(pj);

	pj = lwproj_from_str("+proj=longlat +R=1737400 +no_defs", "+proj=longlat +R=1737400 +no_defs");
	CU_ASSERT_PTR_NOT_NULL_FATAL(pj);
	CU_ASSERT_EQUAL(pj->source_celestial_body, LW_CELESTIAL_MOON);
	CU_ASSERT_STRING_EQUAL(pj->source_celestial_body_name, "Moon");
	proj_destroy(pj->pj);
	lwfree(pj);

	pj = lwproj_from_str("+proj=longlat +a=71492000 +rf=15.4144027598103 +no_defs",
			     "+proj=longlat +a=71492000 +rf=15.4144027598103 +no_defs");
	CU_ASSERT_PTR_NOT_NULL_FATAL(pj);
	CU_ASSERT_EQUAL(pj->source_celestial_body, LW_CELESTIAL_OTHER);
	CU_ASSERT_STRING_EQUAL(pj->source_celestial_body_name, "Jupiter");
	proj_destroy(pj->pj);
	lwfree(pj);
#endif
#else
	pj = lwproj_from_str("EPSG:4326", "EPSG:4326");
	CU_ASSERT_PTR_NOT_NULL_FATAL(pj);
	CU_ASSERT_EQUAL(pj->source_celestial_body, LW_CELESTIAL_UNKNOWN);
	CU_ASSERT_STRING_EQUAL(pj->source_celestial_body_name, "unknown");
	proj_destroy(pj->pj);
	lwfree(pj);
#endif

	/* Non-null transform leaves celestial body unknown */
	pj = lwproj_from_str("EPSG:4326", "EPSG:3857");
	CU_ASSERT_PTR_NOT_NULL_FATAL(pj);
	CU_ASSERT_EQUAL(pj->source_celestial_body, LW_CELESTIAL_UNKNOWN);
	CU_ASSERT_STRING_EQUAL(pj->source_celestial_body_name, "unknown");
	proj_destroy(pj->pj);
	lwfree(pj);
}

void astro_suite_setup(void);
void
astro_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("astro", NULL, NULL);
	PG_ADD_TEST(suite, test_solar_noaa_positions);
	PG_ADD_TEST(suite, test_solar_edge_cases);
	PG_ADD_TEST(suite, test_lunar_positions);
	PG_ADD_TEST(suite, test_astro_invalid_inputs);
	PG_ADD_TEST(suite, test_solar_mars_positions);
	PG_ADD_TEST(suite, test_solar_moon_positions);
	PG_ADD_TEST(suite, test_lwproj_celestial_body);
}
