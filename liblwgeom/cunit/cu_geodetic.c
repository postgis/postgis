/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 * Copyright 2009 Paul Ramsey <pramsey@cleverelephant.ca>
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 * Note: Geodesic measurements have been independently verified using
 * GeographicLib v 1.37 with MPFR C++ using utilities GeodSolve and
 * Planimeter, with -E "exact" flag with the following env vars:
 *     export GEOGRAPHICLIB_DIGITS=1000
 *     export WGS84_ELIPSOID="6378137 298.257223563"
 *     export WGS84_SPHERE="6371008.7714150598325213222 0"
 **********************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "CUnit/Basic.h"

#include "liblwgeom_internal.h"
#include "lwgeodetic.h"
#include "lwgeodetic_tree.h"
#include "cu_tester.h"

#define RANDOM_TEST 0

/**
 * Convert an edge from degrees to radians.
 */
static void
edge_deg2rad(GEOGRAPHIC_EDGE *e)
{
	(e->start).lat = deg2rad((e->start).lat);
	(e->end).lat = deg2rad((e->end).lat);
	(e->start).lon = deg2rad((e->start).lon);
	(e->end).lon = deg2rad((e->end).lon);
}

/**
* Convert an edge from radians to degrees.
static void edge_rad2deg(GEOGRAPHIC_EDGE *e)
{
	(e->start).lat = rad2deg((e->start).lat);
	(e->end).lat = rad2deg((e->end).lat);
	(e->start).lon = rad2deg((e->start).lon);
	(e->end).lon = rad2deg((e->end).lon);
}
*/

/**
 * Convert a point from degrees to radians.
 */
static void
point_deg2rad(GEOGRAPHIC_POINT *p)
{
	p->lat = latitude_radians_normalize(deg2rad(p->lat));
	p->lon = longitude_radians_normalize(deg2rad(p->lon));
}

/**
 * Convert a point from radians to degrees.
 */
static void
point_rad2deg(GEOGRAPHIC_POINT *p)
{
	p->lat = rad2deg(p->lat);
	p->lon = rad2deg(p->lon);
}

static void
test_sphere_direction(void)
{
	GEOGRAPHIC_POINT s, e;
	double dir, dist;

	geographic_point_init(0, 0, &s);
	geographic_point_init(1, 0, &e);
	dist = sphere_distance(&s, &e);
	dir = sphere_direction(&s, &e, dist);
	/* GeodSolve -i -E -p 16 -e 1 0 --input-string "0 0 0 1" */
	CU_ASSERT_DOUBLE_EQUAL(dir, M_PI_2, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(dist, 0.0174532925199433, 1e-14);

	geographic_point_init(0, 0, &s);
	geographic_point_init(0, 1, &e);
	dist = sphere_distance(&s, &e);
	dir = sphere_direction(&s, &e, dist);
	/* GeodSolve -i -E -p 16 -e 1 0 --input-string "0 0 1 0" */
	CU_ASSERT_DOUBLE_EQUAL(dir, 0.0, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(dist, 0.0174532925199433, 1e-14);
	/* Two points on one meridian, where the cosine of the heading rounds
	 * outside [-1, 1] */
	geographic_point_init(0, -79.269, &s);
	geographic_point_init(0, -79.239, &e);
	dist = sphere_distance(&s, &e);
	dir = sphere_direction(&s, &e, dist);
	CU_ASSERT_DOUBLE_EQUAL(dir, 0.0, 1e-14);
	dir = sphere_direction(&e, &s, dist);
	CU_ASSERT_DOUBLE_EQUAL(dir, M_PI, 1e-14);
}

static void
test_sphere_project(void)
{
	GEOGRAPHIC_POINT s, e;
	double dir1, dist1, dir2, dist2;

	dir1 = M_PI_2;
	dist1 = 0.1;

	geographic_point_init(0, 0, &s);
	sphere_project(&s, dist1, dir1, &e);

	CU_ASSERT_DOUBLE_EQUAL(e.lon, 0.1, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(e.lat, 0.0, 1e-14);

	/* Direct and inverse solutions agree */
	dist2 = sphere_distance(&s, &e);
	dir2 = sphere_direction(&s, &e, dist1);

	CU_ASSERT_DOUBLE_EQUAL(dist1, dist2, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(dir1, dir2, 1e-14);

	dist1 = sphere_distance(&e, &s);
	dir1 = sphere_direction(&e, &s, dist1);
	sphere_project(&e, dist1, dir1, &s);

	CU_ASSERT_DOUBLE_EQUAL(s.lon, 0.0, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(s.lat, 0.0, 1e-14);

	geographic_point_init(0, 0.2, &e);
	geographic_point_init(0, 0.4, &s);
	dist1 = sphere_distance(&s, &e);
	dir1 = sphere_direction(&e, &s, dist1);
	/* GeodSolve -i -E -p 16 -e 1 0 --input-string "0.2 0 0.4 0" */
	CU_ASSERT_DOUBLE_EQUAL(dir1, 0.0, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(dist1, 0.0034906585039887, 1e-14);

	geographic_point_init(0, 1, &s); /* same start point for remainder of tests */
	geographic_point_init(0, 2, &e);
	dist2 = sphere_distance(&s, &e);
	dir2 = sphere_direction(&s, &e, dist2);
	/* GeodSolve -i -E -p 16 -e 1 0 --input-string "1 0 2 0" */
	CU_ASSERT_DOUBLE_EQUAL(dir2, 0.0, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(dist2, 0.0174532925199433, 1e-14);

	geographic_point_init(1, 1, &e);
	dist2 = sphere_distance(&s, &e);
	dir2 = sphere_direction(&s, &e, dist2);
	/* GeodSolve -i -E -p 16 -e 1 0 --input-string "1 0 1 1" */
	CU_ASSERT_DOUBLE_EQUAL(dir2, 89.991273575329292895136 * M_PI / 180.0, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(dist2, 0.0174506342314906, 1e-14);

	geographic_point_init(0, 0, &e);
	dist2 = sphere_distance(&s, &e);
	dir2 = sphere_direction(&s, &e, dist2);
	/* GeodSolve -i -E -p 16 -e 1 0 --input-string "1 0 0 0" */
	CU_ASSERT_DOUBLE_EQUAL(dir2, M_PI, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(dist2, 0.0174532925199433, 1e-14);

	geographic_point_init(-1, 1, &e);
	dist2 = sphere_distance(&s, &e);
	dir2 = sphere_direction(&s, &e, dist2);
	/* GeodSolve -i -E -p 16 -e 1 0 --input-string "1 0 1 -1" */
	CU_ASSERT_DOUBLE_EQUAL(dir2, -89.991273575329292895136 * M_PI / 180.0, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(dist2, 0.0174506342314906, 1e-14);

	geographic_point_init(1, 2, &e);
	dist2 = sphere_distance(&s, &e);
	dir2 = sphere_direction(&s, &e, dist2);
	/* GeodSolve -i -E -p 16 -e 1 0 --input-string "1 0 2 1" */
	CU_ASSERT_DOUBLE_EQUAL(dir2, 44.978182941465044354783 * M_PI / 180.0, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(dist2, 0.0246782972905467, 1e-14);

	geographic_point_init(-1, 0, &e);
	dist2 = sphere_distance(&s, &e);
	dir2 = sphere_direction(&s, &e, dist2);
	/* GeodSolve -i -E -p 16 -e 1 0 --input-string "1 0 0 -1" */
	CU_ASSERT_DOUBLE_EQUAL(dir2, -134.995636455344851488216 * M_PI / 180.0, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(dist2, 0.0246820563917664, 1e-14);

	/* Due north from 88N over the pole: 3 degrees along the meridian lands
	 * at 89N on the opposite meridian */
	geographic_point_init(0, 88, &s);
	sphere_project(&s, 3.0 * M_PI / 180.0, 0.0, &e);
	CU_ASSERT_DOUBLE_EQUAL(fabs(e.lon), M_PI, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(e.lat, 89.0 * M_PI / 180.0, 1e-14);

	/* Keep a small offset from the pole when projecting due south. */
	geographic_point_init(0, -88, &s);
	sphere_project(&s, 2.00000001 * M_PI / 180.0, -M_PI, &e);
	CU_ASSERT_DOUBLE_EQUAL(fabs(e.lon), M_PI, 1e-14);
	CU_ASSERT_DOUBLE_EQUAL(e.lat, -89.99999999 * M_PI / 180.0, 1e-14);
}

#if 0
/**
* Tests the relative numerical stability of the "robust" and
* naive cross product calculation methods.
*/
static void cross_product_stability(void)
{
	POINT2D p1, p2;
	int i;
	GEOGRAPHIC_POINT g1, g2;
	POINT3D A1, A2;
	POINT3D Nr, Nc;
	POINT3D Or, Oc;

	p1.x = 10.0;
	p1.y = 45.0;
	p2.x = 10.0;
	p2.y = 50.0;

	geographic_point_init(p1.x, p1.y, &g1);
	ll2cart(&p1, &A1);

	for ( i = 0; i < 40; i++ )
	{
		geographic_point_init(p2.x, p2.y, &g2);
		ll2cart(&p2, &A2);

		/* Skea */
		robust_cross_product(&g1, &g2, &Nr);
		normalize(&Nr);

		/* Ramsey */
		unit_normal(&A1, &A2, &Nc);

		if ( i > 0 )
		{
			printf("\n- %d -------------------- %.24g ------------------------\n", i, p2.y);
			printf("Skea:         %.24g,%.24g,%.24g\n", Nr.x, Nr.y, Nr.z);
			printf("Skea Diff:    %.24g,%.24g,%.24g\n", Or.x-Nr.x, Or.y-Nr.y, Or.z-Nr.z);
			printf("Ramsey:       %.24g,%.24g,%.24g\n", Nc.x, Nc.y, Nc.z);
			printf("Ramsey Diff:  %.24g,%.24g,%.24g\n", Oc.x-Nc.x, Oc.y-Nc.y, Oc.z-Nc.z);
			printf("Diff:         %.24g,%.24g,%.24g\n", Nr.x-Nc.x, Nr.y-Nc.y, Nr.z-Nc.z);
		}

		Or = Nr;
		Oc = Nc;

		p2.y += (p1.y - p2.y)/2.0;
	}
}
#endif

static void
test_gbox_from_spherical_coordinates(void)
{
#if RANDOM_TEST
	const double gtolerance = 0.000001;
	const int loops = RANDOM_TEST;
	int i;
	double ll[64];
	GBOX gbox;
	GBOX gbox_slow;
	int rndlat;
	int rndlon;

	POINTARRAY *pa;
	LWGEOM *lwline;

	ll[0] = -3.083333333333333333333333333333333;
	ll[1] = 9.83333333333333333333333333333333;
	ll[2] = 15.5;
	ll[3] = -5.25;

	pa = ptarray_construct_reference_data(0, 0, 2, (uint8_t *)ll);

	lwline = lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, 0, pa));
	FLAGS_SET_GEODETIC(lwline->flags, 1);

	srandomdev();

	for (i = 0; i < loops; i++)
	{
		rndlat = (int)(90.0 - 180.0 * (double)random() / pow(2.0, 31.0));
		rndlon = (int)(180.0 - 360.0 * (double)random() / pow(2.0, 31.0));
		ll[0] = (double)rndlon;
		ll[1] = (double)rndlat;

		rndlat = (int)(90.0 - 180.0 * (double)random() / pow(2.0, 31.0));
		rndlon = (int)(180.0 - 360.0 * (double)random() / pow(2.0, 31.0));
		ll[2] = (double)rndlon;
		ll[3] = (double)rndlat;

		gbox_geocentric_slow = LW_FALSE;
		lwgeom_calculate_gbox_geodetic(lwline, &gbox);
		gbox_geocentric_slow = LW_TRUE;
		lwgeom_calculate_gbox_geodetic(lwline, &gbox_slow);
		gbox_geocentric_slow = LW_FALSE;

		if ((fabs(gbox.xmin - gbox_slow.xmin) > gtolerance) ||
		    (fabs(gbox.xmax - gbox_slow.xmax) > gtolerance) ||
		    (fabs(gbox.ymin - gbox_slow.ymin) > gtolerance) ||
		    (fabs(gbox.ymax - gbox_slow.ymax) > gtolerance) ||
		    (fabs(gbox.zmin - gbox_slow.zmin) > gtolerance) || (fabs(gbox.zmax - gbox_slow.zmax) > gtolerance))
		{
			printf("\n-------\n");
			printf("If you are seeing this, cut and paste it, it is a randomly generated test case!\n");
			printf("LOOP: %d\n", i);
			printf("SEGMENT (Lon Lat): (%.9g %.9g) (%.9g %.9g)\n", ll[0], ll[1], ll[2], ll[3]);
			printf("CALC: %s\n", gbox_to_string(&gbox));
			printf("SLOW: %s\n", gbox_to_string(&gbox_slow));
			printf("-------\n\n");
			CU_FAIL_FATAL(Slow(GOOD) and fast(CALC) box calculations returned different values !!);
		}
	}

	lwgeom_free(lwline);
#endif /* RANDOM_TEST */
}

#include "cu_geodetic_data.h"

static void
test_gserialized_get_gbox_geocentric(void)
{
	LWGEOM *lwg;
	GBOX gbox, gbox_slow;
	int i;

	for (i = 0; i < gbox_data_length; i++)
	{
#if 0
//		if ( i != 0 ) continue; /* skip our bad case */
		printf("\n\n------------\n");
		printf("%s\n", gbox_data[i]);
#endif
		lwg = lwgeom_from_wkt(gbox_data[i], LW_PARSER_CHECK_NONE);
		FLAGS_SET_GEODETIC(lwg->flags, 1);
		gbox_geocentric_slow = LW_FALSE;
		lwgeom_calculate_gbox(lwg, &gbox);
		gbox_geocentric_slow = LW_TRUE;
		lwgeom_calculate_gbox(lwg, &gbox_slow);
		gbox_geocentric_slow = LW_FALSE;
		lwgeom_free(lwg);
#if 0
		printf("\nCALC: %s\n", gbox_to_string(&gbox));
		printf("GOOD: %s\n", gbox_to_string(&gbox_slow));
		printf("line %d: diff %.9g\n", i, fabs(gbox.xmin - gbox_slow.xmin)+fabs(gbox.ymin - gbox_slow.ymin)+fabs(gbox.zmin - gbox_slow.zmin));
		printf("------------\n");
#endif
		CU_ASSERT_DOUBLE_EQUAL(gbox.xmin, gbox_slow.xmin, 0.00000001);
		CU_ASSERT_DOUBLE_EQUAL(gbox.ymin, gbox_slow.ymin, 0.00000001);
		CU_ASSERT_DOUBLE_EQUAL(gbox.zmin, gbox_slow.zmin, 0.00000001);
		CU_ASSERT_DOUBLE_EQUAL(gbox.xmax, gbox_slow.xmax, 0.00000001);
		CU_ASSERT_DOUBLE_EQUAL(gbox.ymax, gbox_slow.ymax, 0.00000001);
		CU_ASSERT_DOUBLE_EQUAL(gbox.zmax, gbox_slow.zmax, 0.00000001);
	}
}

/*
* Build LWGEOM on top of *aligned* structure so we can use the read-only
* point access methods on them.
static LWGEOM* lwgeom_over_gserialized(char *wkt)
{
	LWGEOM *lwg;
	GSERIALIZED *g;

	lwg = lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE);
	g = gserialized_from_lwgeom(lwg, 0);
	lwgeom_free(lwg);
	return lwgeom_from_gserialized(g);
}
*/

static void
edge_set(double lon1, double lat1, double lon2, double lat2, GEOGRAPHIC_EDGE *e)
{
	e->start.lon = lon1;
	e->start.lat = lat1;
	e->end.lon = lon2;
	e->end.lat = lat2;
	edge_deg2rad(e);
}

static void
point_set(double lon, double lat, GEOGRAPHIC_POINT *p)
{
	p->lon = lon;
	p->lat = lat;
	point_deg2rad(p);
}

static void
test_clairaut(void)
{

	GEOGRAPHIC_POINT gs, ge;
	POINT3D vs, ve;
	GEOGRAPHIC_POINT g_out_top, g_out_bottom, v_out_top, v_out_bottom;

	point_set(-45.0, 60.0, &gs);
	point_set(135.0, 60.0, &ge);

	geog2cart(&gs, &vs);
	geog2cart(&ge, &ve);

	clairaut_cartesian(&vs, &ve, &v_out_top, &v_out_bottom);
	clairaut_geographic(&gs, &ge, &g_out_top, &g_out_bottom);

	CU_ASSERT_DOUBLE_EQUAL(v_out_top.lat, g_out_top.lat, 0.000001);
	CU_ASSERT_DOUBLE_EQUAL(v_out_top.lon, g_out_top.lon, 0.000001);
	CU_ASSERT_DOUBLE_EQUAL(v_out_bottom.lat, g_out_bottom.lat, 0.000001);
	CU_ASSERT_DOUBLE_EQUAL(v_out_bottom.lon, g_out_bottom.lon, 0.000001);

	gs.lat = 1.3021240033804449;
	ge.lat = 1.3021240033804449;
	gs.lon = -1.3387392931438733;
	ge.lon = 1.80285336044592;

	geog2cart(&gs, &vs);
	geog2cart(&ge, &ve);

	clairaut_cartesian(&vs, &ve, &v_out_top, &v_out_bottom);
	clairaut_geographic(&gs, &ge, &g_out_top, &g_out_bottom);

	CU_ASSERT_DOUBLE_EQUAL(v_out_top.lat, g_out_top.lat, 0.000001);
	CU_ASSERT_DOUBLE_EQUAL(v_out_top.lon, g_out_top.lon, 0.000001);
	CU_ASSERT_DOUBLE_EQUAL(v_out_bottom.lat, g_out_bottom.lat, 0.000001);
	CU_ASSERT_DOUBLE_EQUAL(v_out_bottom.lon, g_out_bottom.lon, 0.000001);
}

static void
test_edge_intersection(void)
{
	GEOGRAPHIC_EDGE e1, e2;
	GEOGRAPHIC_POINT g;
	int rv;

	/* Covers case, end-to-end intersection */
	edge_set(50, -10.999999999999998224, -10.0, 50.0, &e1);
	edge_set(-10.0, 50.0, -10.272779983831613393, -16.937003313332997578, &e2);
	rv = edge_intersection(&e1, &e2, &g);
	CU_ASSERT_EQUAL(rv, LW_TRUE);

	/* Medford case, very short segment vs very long one */
	e1.start.lat = 0.74123572595649878103;
	e1.start.lon = -2.1496353191142714145;
	e1.end.lat = 0.74123631950116664058;
	e1.end.lon = -2.1496353248304860273;
	e2.start.lat = 0.73856343764436815924;
	e2.start.lon = -2.1461493501950630325;
	e2.end.lat = 0.70971354024834598651;
	e2.end.lon = 2.1082194552519770703;
	rv = edge_intersection(&e1, &e2, &g);
	CU_ASSERT_EQUAL(rv, LW_FALSE);

	/* Again, this time with a less exact input edge. */
	edge_set(-123.165031277506, 42.4696787216231, -123.165031605021, 42.4697127292275, &e1);
	rv = edge_intersection(&e1, &e2, &g);
	CU_ASSERT_EQUAL(rv, LW_FALSE);

	/* Second Medford case, very short segment vs very long one
	e1.start.lat = 0.73826546728290887156;
	e1.start.lon = -2.14426380171833042;
	e1.end.lat = 0.73826545883786642843;
	e1.end.lon = -2.1442638997530165668;
	e2.start.lat = 0.73775469118192538165;
	e2.start.lon = -2.1436035534281718817;
	e2.end.lat = 0.71021099548296817705;
	e2.end.lon = 2.1065275171200439353;
	rv = edge_intersection(e1, e2, &g);
	CU_ASSERT_EQUAL(rv, LW_FALSE);
	*/

	/* Intersection at (0 0) */
	edge_set(-1.0, 0.0, 1.0, 0.0, &e1);
	edge_set(0.0, -1.0, 0.0, 1.0, &e2);
	rv = edge_intersection(&e1, &e2, &g);
	point_rad2deg(&g);
	CU_ASSERT_DOUBLE_EQUAL(g.lat, 0.0, 0.00001);
	CU_ASSERT_DOUBLE_EQUAL(g.lon, 0.0, 0.00001);
	CU_ASSERT_EQUAL(rv, LW_TRUE);

	/*  No intersection at (0 0) */
	edge_set(-1.0, 0.0, 1.0, 0.0, &e1);
	edge_set(0.0, -1.0, 0.0, -2.0, &e2);
	rv = edge_intersection(&e1, &e2, &g);
	CU_ASSERT_EQUAL(rv, LW_FALSE);

	/*  End touches middle of segment at (0 0) */
	edge_set(-1.0, 0.0, 1.0, 0.0, &e1);
	edge_set(0.0, -1.0, 0.0, 0.0, &e2);
	rv = edge_intersection(&e1, &e2, &g);
	point_rad2deg(&g);
#if 0
	printf("\n");
	printf("LINESTRING(%.15g %.15g, %.15g %.15g)\n", e1.start.lon,  e1.start.lat, e1.end.lon,  e1.end.lat);
	printf("LINESTRING(%.15g %.15g, %.15g %.15g)\n", e2.start.lon,  e2.start.lat, e2.end.lon,  e2.end.lat);
	printf("g = (%.15g %.15g)\n", g.lon, g.lat);
	printf("rv = %d\n", rv);
#endif
	CU_ASSERT_DOUBLE_EQUAL(g.lon, 0.0, 0.00001);
	CU_ASSERT_EQUAL(rv, LW_TRUE);

	/*  End touches end of segment at (0 0) */
	edge_set(0.0, 0.0, 1.0, 0.0, &e1);
	edge_set(0.0, -1.0, 0.0, 0.0, &e2);
	rv = edge_intersection(&e1, &e2, &g);
	point_rad2deg(&g);
#if 0
	printf("\n");
	printf("LINESTRING(%.15g %.15g, %.15g %.15g)\n", e1.start.lon,  e1.start.lat, e1.end.lon,  e1.end.lat);
	printf("LINESTRING(%.15g %.15g, %.15g %.15g)\n", e2.start.lon,  e2.start.lat, e2.end.lon,  e2.end.lat);
	printf("g = (%.15g %.15g)\n", g.lon, g.lat);
	printf("rv = %d\n", rv);
#endif
	CU_ASSERT_DOUBLE_EQUAL(g.lat, 0.0, 0.00001);
	CU_ASSERT_DOUBLE_EQUAL(g.lon, 0.0, 0.00001);
	CU_ASSERT_EQUAL(rv, LW_TRUE);

	/* Intersection at (180 0) */
	edge_set(-179.0, -1.0, 179.0, 1.0, &e1);
	edge_set(-179.0, 1.0, 179.0, -1.0, &e2);
	rv = edge_intersection(&e1, &e2, &g);
	point_rad2deg(&g);
	CU_ASSERT_DOUBLE_EQUAL(g.lat, 0.0, 0.00001);
	CU_ASSERT_DOUBLE_EQUAL(fabs(g.lon), 180.0, 0.00001);
	CU_ASSERT_EQUAL(rv, LW_TRUE);

	/* Intersection at (180 0) */
	edge_set(-170.0, 0.0, 170.0, 0.0, &e1);
	edge_set(180.0, -10.0, 180.0, 10.0, &e2);
	rv = edge_intersection(&e1, &e2, &g);
	point_rad2deg(&g);
	CU_ASSERT_DOUBLE_EQUAL(g.lat, 0.0, 0.00001);
	CU_ASSERT_DOUBLE_EQUAL(fabs(g.lon), 180.0, 0.00001);
	CU_ASSERT_EQUAL(rv, LW_TRUE);

	/* Intersection at north pole */
	edge_set(-180.0, 80.0, 0.0, 80.0, &e1);
	edge_set(90.0, 80.0, -90.0, 80.0, &e2);
	rv = edge_intersection(&e1, &e2, &g);
	point_rad2deg(&g);
	CU_ASSERT_DOUBLE_EQUAL(g.lat, 90.0, 0.00001);
	CU_ASSERT_EQUAL(rv, LW_TRUE);

	/* #6130: an overlapping meridian must return a point on the short arc. */
	edge_set(-180, -10, 0, 10.0000000005, &e1);
	edge_set(0, 10.000000001, 0, 10.1, &e2);
	CU_ASSERT_EQUAL(edge_intersection(&e2, &e1, &g), 2);
	CU_ASSERT(edge_contains_point(&e2, &g));
	CU_ASSERT(edge_contains_point(&e1, &g));

	/* #6130: interior meridian overlap near a semicircle preserves collinearity. */
	edge_set(-180, 0, 0, 0.000001, &e1);
	edge_set(0, 1, 0, 2, &e2);
	CU_ASSERT_EQUAL(edge_intersection(&e1, &e2, &g), 2);
	CU_ASSERT(edge_contains_point(&e1, &g));
	CU_ASSERT(edge_contains_point(&e2, &g));
	CU_ASSERT_EQUAL(edge_intersection(&e2, &e1, &g), 2);
	CU_ASSERT(edge_contains_point(&e1, &g));
	CU_ASSERT(edge_contains_point(&e2, &g));

	edge_set(-157, 0, 23, 5e-10, &e1);
	edge_set(23, 1, 23, 2, &e2);
	CU_ASSERT_EQUAL(edge_intersection(&e1, &e2, &g), 2);
	CU_ASSERT(edge_contains_point(&e1, &g));
	CU_ASSERT(edge_contains_point(&e2, &g));
	/* A point noticeably off the meridian is still rejected. */
	edge_set(23.01, 45, 23.01, 46, &e2);
	CU_ASSERT_FALSE(edge_contains_point(&e1, &e2.start));

	/* Lateral off-line points at midpoint of near-semicircles are rejected. */
	edge_set(-90, 0, 89.99999943, 0, &e1);
	edge_set(0, 0, 0, 0.000005, &e2);
	CU_ASSERT_TRUE(edge_contains_point(&e1, &e2.start));
	CU_ASSERT_FALSE(edge_contains_point(&e1, &e2.end));
	edge_set(-90, 0, 89.9999999943, 0, &e1);
	edge_set(0, 0, 0, 0.0005, &e2);
	CU_ASSERT_FALSE(edge_contains_point(&e1, &e2.end));

	/* Equal edges return true */
	edge_set(45.0, 10.0, 50.0, 20.0, &e1);
	edge_set(45.0, 10.0, 50.0, 20.0, &e2);
	rv = edge_intersection(&e1, &e2, &g);
	point_rad2deg(&g);
	CU_ASSERT_EQUAL(rv, LW_TRUE);

	/* Parallel edges (same great circle, different end points) return true  */
	edge_set(40.0, 0.0, 70.0, 0.0, &e1);
	edge_set(60.0, 0.0, 50.0, 0.0, &e2);
	rv = edge_intersection(&e1, &e2, &g);
	point_rad2deg(&g);
	CU_ASSERT_EQUAL(rv, 2); /* Hack, returning 2 as the 'co-linear' value */

	/* A collinear overlap with a shared endpoint returns that endpoint. */
	edge_set(40.0, 0.0, 70.0, 0.0, &e1);
	edge_set(60.0, 0.0, 70.0, 0.0, &e2);
	CU_ASSERT_EQUAL(edge_intersection(&e1, &e2, &g), LW_TRUE);
	CU_ASSERT_EQUAL(g.lon, e1.end.lon);
	CU_ASSERT_EQUAL(g.lat, e1.end.lat);

	/* End touches arc at north pole */
	edge_set(-180.0, 80.0, 0.0, 80.0, &e1);
	edge_set(90.0, 80.0, -90.0, 90.0, &e2);
	rv = edge_intersection(&e1, &e2, &g);
	point_rad2deg(&g);
#if 0
	printf("\n");
	printf("LINESTRING(%.15g %.15g, %.15g %.15g)\n", e1.start.lon,  e1.start.lat, e1.end.lon,  e1.end.lat);
	printf("LINESTRING(%.15g %.15g, %.15g %.15g)\n", e2.start.lon,  e2.start.lat, e2.end.lon,  e2.end.lat);
	printf("g = (%.15g %.15g)\n", g.lon, g.lat);
	printf("rv = %d\n", rv);
#endif
	CU_ASSERT_DOUBLE_EQUAL(g.lat, 90.0, 0.00001);
	CU_ASSERT_EQUAL(rv, LW_TRUE);

	/* End touches end at north pole */
	edge_set(-180.0, 80.0, 0.0, 90.0, &e1);
	edge_set(90.0, 80.0, -90.0, 90.0, &e2);
	rv = edge_intersection(&e1, &e2, &g);
	point_rad2deg(&g);
#if 0
	printf("\n");
	printf("LINESTRING(%.15g %.15g, %.15g %.15g)\n", e1.start.lon,  e1.start.lat, e1.end.lon,  e1.end.lat);
	printf("LINESTRING(%.15g %.15g, %.15g %.15g)\n", e2.start.lon,  e2.start.lat, e2.end.lon,  e2.end.lat);
	printf("g = (%.15g %.15g)\n", g.lon, g.lat);
	printf("rv = %d\n", rv);
#endif
	CU_ASSERT_DOUBLE_EQUAL(g.lat, 90.0, 0.00001);
	CU_ASSERT_EQUAL(rv, LW_TRUE);
}

static void
line2pts(const char *wkt, POINT3D *A1, POINT3D *A2)
{
	LWLINE *l = (LWLINE *)lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE);
	POINTARRAY *pa;
	POINT2D p1, p2;
	GEOGRAPHIC_POINT g1, g2;
	if (!l)
	{
		printf("BAD WKT FOUND in test_edge_intersects:\n  %s\n\n", wkt);
		exit(0);
	}
	pa = l->points;
	getPoint2d_p(pa, 0, &p1);
	getPoint2d_p(pa, 1, &p2);
	geographic_point_init(p1.x, p1.y, &g1);
	geographic_point_init(p2.x, p2.y, &g2);
	geog2cart(&g1, A1);
	geog2cart(&g2, A2);
	lwline_free(l);
	return;
}

static void
test_edge_intersects(void)
{
	POINT3D A1, A2, B1, B2;
	GEOGRAPHIC_POINT g;
	uint32_t rv;

	/* 5m close case */
	line2pts("LINESTRING(58.5112113206308 0, 58.511211320077201 0.00090193752520337797)", &A1, &A2);
	line2pts("LINESTRING(58.511166525601702 0.00027058124084120699, 58.511166525562899 0.00036077498778824899)",
		 &B1,
		 &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == 0);

	/* Covers case, end-to-end intersection */
	line2pts("LINESTRING(50 -10.999999999999998224, -10.0 50.0)", &A1, &A2);
	line2pts("LINESTRING(-10.0 50.0, -10.272779983831613393 -16.937003313332997578)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv & PIR_INTERSECTS);

	/* Medford case, very short segment vs very long one */
	g.lat = 0.74123572595649878103;
	g.lon = -2.1496353191142714145;
	geog2cart(&g, &A1);
	g.lat = 0.74123631950116664058;
	g.lon = -2.1496353248304860273;
	geog2cart(&g, &A2);
	g.lat = 0.73856343764436815924;
	g.lon = -2.1461493501950630325;
	geog2cart(&g, &B1);
	g.lat = 0.70971354024834598651;
	g.lon = 2.1082194552519770703;
	geog2cart(&g, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == 0);

	/* Second Medford case, very short segment vs very long one */
	g.lat = 0.73826546728290887156;
	g.lon = -2.14426380171833042;
	geog2cart(&g, &A1);
	g.lat = 0.73826545883786642843;
	g.lon = -2.1442638997530165668;
	geog2cart(&g, &A2);
	g.lat = 0.73775469118192538165;
	g.lon = -2.1436035534281718817;
	geog2cart(&g, &B1);
	g.lat = 0.71021099548296817705;
	g.lon = 2.1065275171200439353;
	geog2cart(&g, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == PIR_INTERSECTS);

	/* Again, this time with a less exact input edge. */
	line2pts("LINESTRING(-123.165031277506 42.4696787216231, -123.165031605021 42.4697127292275)", &A1, &A2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == 0);

	/* Intersection at (0 0) */
	line2pts("LINESTRING(-1.0 0.0, 1.0 0.0)", &A1, &A2);
	line2pts("LINESTRING(0.0 -1.0, 0.0 1.0)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == PIR_INTERSECTS);

	/*  No intersection at (0 0) */
	line2pts("LINESTRING(-1.0 0.0, 1.0 0.0)", &A1, &A2);
	line2pts("LINESTRING(0.0 -1.0, 0.0 -2.0)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == 0);

	/*  End touches middle of segment at (0 0) */
	line2pts("LINESTRING(-1.0 0.0, 1.0 0.0)", &A1, &A2);
	line2pts("LINESTRING(0.0 -1.0, 0.0 0.0)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == (PIR_INTERSECTS | PIR_B_TOUCH_RIGHT));

	/*  End touches end of segment at (0 0) */
	line2pts("LINESTRING(0.0 0.0, 1.0 0.0)", &A1, &A2);
	line2pts("LINESTRING(0.0 -1.0, 0.0 0.0)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == (PIR_INTERSECTS | PIR_B_TOUCH_RIGHT | PIR_A_TOUCH_RIGHT));

	/* #5095: a strict crossing near the endpoint of a 300 m arc. */
	line2pts("LINESTRING(0 0, 0.003 0)", &A1, &A2);
	line2pts("LINESTRING(0.0000000001 -0.01, 0.0000000001 0.01)", &B1, &B2);
	CU_ASSERT_EQUAL(edge_intersects(&A1, &A2, &B1, &B2), PIR_INTERSECTS);
	line2pts("LINESTRING(-0.0000000001 -0.01, -0.0000000001 0.01)", &B1, &B2);
	CU_ASSERT_EQUAL(edge_intersects(&A1, &A2, &B1, &B2), PIR_NO_INTERACT);

	/* The crossing remains inside a nearly semicircular arc. */
	line2pts("LINESTRING(0 0, 179.99999999 0)", &A1, &A2);
	line2pts("LINESTRING(0.0000001 -1, 0.0000001 1)", &B1, &B2);
	CU_ASSERT_EQUAL(edge_intersects(&A1, &A2, &B1, &B2), PIR_INTERSECTS);
	CU_ASSERT_EQUAL(edge_intersects(&B2, &B1, &A2, &A1), PIR_INTERSECTS);
	line2pts("LINESTRING(-0.0000001 -1, -0.0000001 1)", &B1, &B2);
	CU_ASSERT_EQUAL(edge_intersects(&A1, &A2, &B1, &B2), PIR_NO_INTERACT);

	/* Intersection at (180 0) */
	line2pts("LINESTRING(-179.0 -1.0, 179.0 1.0)", &A1, &A2);
	line2pts("LINESTRING(-179.0 1.0, 179.0 -1.0)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == PIR_INTERSECTS);

	/* Intersection at (180 0) */
	line2pts("LINESTRING(-170.0 0.0, 170.0 0.0)", &A1, &A2);
	line2pts("LINESTRING(180.0 -10.0, 180.0 10.0)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == PIR_INTERSECTS);

	/* Intersection at north pole */
	line2pts("LINESTRING(-180.0 80.0, 0.0 80.0)", &A1, &A2);
	line2pts("LINESTRING(90.0 80.0, -90.0 80.0)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == PIR_INTERSECTS);

	/* Equal edges return true */
	line2pts("LINESTRING(45.0 10.0, 50.0 20.0)", &A1, &A2);
	line2pts("LINESTRING(45.0 10.0, 50.0 20.0)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv & PIR_INTERSECTS);

	/* Parallel edges (same great circle, different end points) return true  */
	line2pts("LINESTRING(40.0 0.0, 70.0 0.0)", &A1, &A2);
	line2pts("LINESTRING(60.0 0.0, 50.0 0.0)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == (PIR_INTERSECTS | PIR_COLINEAR));

	/* End touches arc at north pole */
	line2pts("LINESTRING(-180.0 80.0, 0.0 80.0)", &A1, &A2);
	line2pts("LINESTRING(90.0 80.0, -90.0 90.0)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == (PIR_INTERSECTS | PIR_B_TOUCH_LEFT));

	/* End touches end at north pole */
	line2pts("LINESTRING(-180.0 80.0, 0.0 90.0)", &A1, &A2);
	line2pts("LINESTRING(90.0 80.0, -90.0 90.0)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == (PIR_INTERSECTS | PIR_B_TOUCH_LEFT | PIR_A_TOUCH_RIGHT));

	/* Antipodal straddles. Great circles cross but at opposite */
	/* sides of the globe */
	/* #2534 */
	/* http://www.gcmap.com/mapui?P=60N+90E-20S+90E%0D%0A0N+0E-90.04868865037885W+57.44011727050777S%0D%0A&MS=wls&DU=mi
	 */
	line2pts("LINESTRING(90.0 60.0, 90.0 -20.0)", &A1, &A2);
	line2pts("LINESTRING(0.0 0.0, -90.04868865037885 -57.44011727050777)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == 0);

	line2pts("LINESTRING(-5 0, 5 0)", &A1, &A2);
	line2pts("LINESTRING(179 -5, 179 5)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == 0);

	line2pts("LINESTRING(175 -85, 175 85)", &A1, &A2);
	line2pts("LINESTRING(65 0, -105 0)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == 0);

	line2pts("LINESTRING(175 -85, 175 85)", &A1, &A2);
	line2pts("LINESTRING(45 0, -125 0)", &B1, &B2);
	rv = edge_intersects(&A1, &A2, &B1, &B2);
	CU_ASSERT(rv == 0);
}

static void
test_edge_distance_to_point(void)
{
	GEOGRAPHIC_EDGE e;
	GEOGRAPHIC_POINT g;
	GEOGRAPHIC_POINT closest;
	double d;

	/* closest point at origin, one degree away */
	edge_set(-50.0, 0.0, 50.0, 0.0, &e);
	point_set(0.0, 1.0, &g);
	d = edge_distance_to_point(&e, &g, 0);
	CU_ASSERT_DOUBLE_EQUAL(d, M_PI / 180.0, 0.00001);

	/* closest point at origin, one degree away */
	edge_set(-50.0, 0.0, 50.0, 0.0, &e);
	point_set(0.0, 2.0, &g);
	d = edge_distance_to_point(&e, &g, &closest);
#if 0
	printf("LINESTRING(%.8g %.8g, %.8g %.8g)\n", e.start.lon,  e.start.lat, e.end.lon,  e.end.lat);
	printf("POINT(%.9g %.9g)\n", g.lon, g.lat);
	printf("\nDISTANCE == %.8g\n", d);
#endif
	CU_ASSERT_DOUBLE_EQUAL(d, M_PI / 90.0, 0.00001);
	CU_ASSERT_DOUBLE_EQUAL(closest.lat, 0.0, 0.00001);
	CU_ASSERT_DOUBLE_EQUAL(closest.lon, 0.0, 0.00001);

	/* Ticket #2351 */
	edge_set(149.386990599235, -26.3567415843982, 149.386990599247, -26.3567415843965, &e);
	point_set(149.386990599235, -26.3567415843982, &g);
	d = edge_distance_to_point(&e, &g, &closest);
	CU_ASSERT_DOUBLE_EQUAL(d, 0.0, 0.00001);
	// printf("CLOSE POINT(%g %g)\n", closest.lon,  closest.lat);
	// printf(" ORIG POINT(%g %g)\n", g.lon, g.lat);
	CU_ASSERT_DOUBLE_EQUAL(g.lat, closest.lat, 0.00001);
	CU_ASSERT_DOUBLE_EQUAL(g.lon, closest.lon, 0.00001);

	/* gp at a pole of the edge's great circle (arc >= 120 deg): must snap to an endpoint, not (0,0) */
	edge_set(10.0, 0.0, 180.0, 0.0, &e);
	point_set(0.0, 90.0, &g);
	d = edge_distance_to_point(&e, &g, &closest);
	CU_ASSERT_DOUBLE_EQUAL(d, M_PI_2, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(closest.lat, 0.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(closest.lon, deg2rad(10.0), 1e-12);

	edge_set(30.0, -50.0, 30.0, 80.0, &e);
	point_set(-60.0, 0.0, &g);
	d = edge_distance_to_point(&e, &g, &closest);
	CU_ASSERT_DOUBLE_EQUAL(d, M_PI_2, 1e-12);
}

/* #6130: a projection on the great circle can fall outside a short arc. */
static void
test_short_arc_projection(void)
{
	GEOGRAPHIC_EDGE edge;
	GEOGRAPHIC_POINT point, closest;
	const double gaps[] = {1e-7, 5e-10};

	for (uint32_t i = 0; i < 2; i++)
	{
		point_set(7.0 - gaps[i], 0, &point);
		for (uint32_t reverse = 0; reverse < 2; reverse++)
		{
			edge_set(reverse ? 7.000001 : 7.0, 0, reverse ? 7.0 : 7.000001, 0, &edge);
			CU_ASSERT_FALSE(edge_point_in_cone(&edge, &point));
			double d = edge_distance_to_point(&edge, &point, &closest);
			CU_ASSERT_DOUBLE_EQUAL(d, gaps[i] * M_PI / 180, 1e-16);
			CU_ASSERT_DOUBLE_EQUAL(closest.lon, 7.0 * M_PI / 180, 1e-16);
		}
	}

	point_set(7.0, 0, &point);
	CU_ASSERT_TRUE(edge_point_in_cone(&edge, &point));
	point_set(7.0000005, 0, &point);
	CU_ASSERT_TRUE(edge_point_in_cone(&edge, &point));

	/* Near-semicircle endpoint gap in both directions must snap to (6.9999999, 0). */
	point_set(7.0, 0.0, &point);
	for (uint32_t reverse = 0; reverse < 2; reverse++)
	{
		edge_set(reverse ? 6.9999999 : -173.0, 0.0, reverse ? -173.0 : 6.9999999, 0.0, &edge);
		CU_ASSERT_FALSE(edge_point_in_cone(&edge, &point));
		double d = edge_distance_to_point(&edge, &point, &closest);
		CU_ASSERT(d > 0.0);
		CU_ASSERT_DOUBLE_EQUAL(d, deg2rad(1e-7), 1e-15);
		CU_ASSERT_DOUBLE_EQUAL(closest.lat, 0.0, 1e-15);
		CU_ASSERT_DOUBLE_EQUAL(closest.lon, deg2rad(6.9999999), 1e-15);
	}
}

static void
test_edge_distance_to_edge(void)
{
	GEOGRAPHIC_EDGE e1, e2;
	GEOGRAPHIC_POINT c1, c2;
	double d;

	/* closest point at origin, one degree away */
	edge_set(-50.0, 0.0, 50.0, 0.0, &e1);
	edge_set(-5.0, 20.0, 0.0, 1.0, &e2);
	d = edge_distance_to_edge(&e1, &e2, &c1, &c2);
#if 0
	printf("LINESTRING(%.8g %.8g, %.8g %.8g)\n", e1.start.lon,  e1.start.lat, e1.end.lon,  e1.end.lat);
	printf("LINESTRING(%.8g %.8g, %.8g %.8g)\n", e2.start.lon,  e2.start.lat, e2.end.lon,  e2.end.lat);
	printf("\nDISTANCE == %.8g\n", d);
#endif
	CU_ASSERT_DOUBLE_EQUAL(d, M_PI / 180.0, 0.00001);
	CU_ASSERT_DOUBLE_EQUAL(c1.lat, 0.0, 0.00001);
	CU_ASSERT_DOUBLE_EQUAL(c2.lat, M_PI / 180.0, 0.00001);
	CU_ASSERT_DOUBLE_EQUAL(c1.lon, 0.0, 0.00001);
	CU_ASSERT_DOUBLE_EQUAL(c2.lon, 0.0, 0.00001);
}

/*
 * Build LWGEOM on top of *aligned* structure so we can use the read-only
 * point access methods on them.
 */
static LWGEOM *
lwgeom_over_gserialized(char *wkt, GSERIALIZED **g)
{
	LWGEOM *lwg;

	lwg = lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE);
	FLAGS_SET_GEODETIC(lwg->flags, 1);
	*g = gserialized_from_lwgeom(lwg, 0);
	lwgeom_free(lwg);
	return lwgeom_from_gserialized(*g);
}

static void
test_lwgeom_check_geodetic(void)
{
	LWGEOM *geom;
	int i = 0;

	char ewkt[][512] = {
	    "POINT(0 0.2)",
	    "LINESTRING(-1 -1,-1 2.5,2 2,2 -1)",
	    "SRID=1;MULTILINESTRING((-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1))",
	    "POLYGON((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0))",
	    "SRID=4326;MULTIPOLYGON(((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5)),((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5)))",
	    "SRID=4326;GEOMETRYCOLLECTION(POINT(0 1),POLYGON((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0)),MULTIPOLYGON(((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5))))",
	    "POINT(0 220.2)",
	    "LINESTRING(-1 -1,-1231 2.5,2 2,2 -1)",
	    "SRID=1;MULTILINESTRING((-1 -131,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1))",
	    "POLYGON((-1 -1,-1 2.5,2 2,2 -133,-1 -1),(0 0,0 1,1 1,1 0,0 0))",
	    "SRID=4326;MULTIPOLYGON(((-1 -1,-1 2.5,211 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5)),((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5)))",
	    "SRID=4326;GEOMETRYCOLLECTION(POINT(0 1),POLYGON((-1 -1,-1111 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0)),MULTIPOLYGON(((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5))))",
	};

	for (i = 0; i < 6; i++)
	{
		GSERIALIZED *g;
		geom = lwgeom_over_gserialized(ewkt[i], &g);
		CU_ASSERT_EQUAL(lwgeom_check_geodetic(geom), LW_TRUE);
		lwgeom_free(geom);
		lwfree(g);
	}

	for (i = 6; i < 12; i++)
	{
		GSERIALIZED *g;
		// char *out_ewkt;
		geom = lwgeom_over_gserialized(ewkt[i], &g);
		CU_ASSERT_EQUAL(lwgeom_check_geodetic(geom), LW_FALSE);
		// out_ewkt = lwgeom_to_ewkt(geom);
		// printf("%s\n", out_ewkt);
		lwgeom_free(geom);
		lwfree(g);
	}
}

/*
static void test_gbox_calculation(void)
{

	LWGEOM *geom;
	int i = 0;
	GBOX *gbox = gbox_new(lwflags(0,0,0));
	BOX3D *box3d;

	char ewkt[][512] =
	{
		"POINT(0 0.2)",
		"LINESTRING(-1 -1,-1 2.5,2 2,2 -1)",
		"SRID=1;MULTILINESTRING((-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1),(-1
-1,-1 2.5,2 2,2 -1))", "POLYGON((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0))", "SRID=4326;MULTIPOLYGON(((-1
-1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5)),((-1 -1,-1 2.5,2
2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5)))",
		"SRID=4326;GEOMETRYCOLLECTION(POINT(0 1),POLYGON((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0
0)),MULTIPOLYGON(((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5
-0.5))))", "POINT(0 220.2)", "LINESTRING(-1 -1,-1231 2.5,2 2,2 -1)", "SRID=1;MULTILINESTRING((-1 -131,-1 2.5,2 2,2
-1),(-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1),(-1 -1,-1 2.5,2 2,2 -1))", "POLYGON((-1 -1,-1 2.5,2 2,2 -133,-1
-1),(0 0,0 1,1 1,1 0,0 0))", "SRID=4326;MULTIPOLYGON(((-1 -1,-1 2.5,211 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5
-0.5,-0.5 -0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5)),((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5
-0.4,-0.4 -0.4,-0.4 -0.5,-0.5 -0.5)))", "SRID=4326;GEOMETRYCOLLECTION(POINT(0 1),POLYGON((-1 -1,-1111 2.5,2 2,2 -1,-1
-1),(0 0,0 1,1 1,1 0,0 0)),MULTIPOLYGON(((-1 -1,-1 2.5,2 2,2 -1,-1 -1),(0 0,0 1,1 1,1 0,0 0),(-0.5 -0.5,-0.5 -0.4,-0.4
-0.4,-0.4 -0.5,-0.5 -0.5))))",
	};

	for ( i = 0; i < 6; i++ )
	{
		GSERIALIZED *g;
		geom = lwgeom_over_gserialized(ewkt[i], &g);
		lwgeom_calculate_gbox_cartesian(geom, gbox);
		box3d = lwgeom_compute_box3d(geom);
		//printf("%g %g\n", gbox->xmin, box3d->xmin);
		CU_ASSERT_EQUAL(gbox->xmin, box3d->xmin);
		CU_ASSERT_EQUAL(gbox->xmax, box3d->xmax);
		CU_ASSERT_EQUAL(gbox->ymin, box3d->ymin);
		CU_ASSERT_EQUAL(gbox->ymax, box3d->ymax);
		lwgeom_free(geom);
		lwfree(box3d);
		lwfree(g);
	}
	lwfree(gbox);
}
*/

static void
test_gserialized_from_lwgeom(void)
{
	LWGEOM *geom;
	GSERIALIZED *g;
	uint32_t type;
	double *inspect; /* To poke right into the blob. */

	geom = lwgeom_from_wkt("POINT(0 0.2)", LW_PARSER_CHECK_NONE);
	FLAGS_SET_GEODETIC(geom->flags, 1);
	g = gserialized_from_lwgeom(geom, 0);
	type = gserialized_get_type(g);
	CU_ASSERT_EQUAL(type, POINTTYPE);
	inspect = (double *)g;
	CU_ASSERT_EQUAL(inspect[3], 0.2);
	lwgeom_free(geom);
	lwfree(g);

	geom = lwgeom_from_wkt("POLYGON((-1 -1, -1 2.5, 2 2, 2 -1, -1 -1), (0 0, 0 1, 1 1, 1 0, 0 0))",
			       LW_PARSER_CHECK_NONE);
	FLAGS_SET_GEODETIC(geom->flags, 1);
	g = gserialized_from_lwgeom(geom, 0);
	type = gserialized_get_type(g);
	CU_ASSERT_EQUAL(type, POLYGONTYPE);
	inspect = (double *)g;
	CU_ASSERT_EQUAL(inspect[9], 2.5);
	lwgeom_free(geom);
	lwfree(g);

	geom = lwgeom_from_wkt("MULTILINESTRING((0 0, 1 1),(0 0.1, 1 1))", LW_PARSER_CHECK_NONE);
	FLAGS_SET_GEODETIC(geom->flags, 1);
	g = gserialized_from_lwgeom(geom, 0);
	type = gserialized_get_type(g);
	CU_ASSERT_EQUAL(type, MULTILINETYPE);
	inspect = (double *)g;
	CU_ASSERT_EQUAL(inspect[12], 0.1);
	lwgeom_free(geom);
	lwfree(g);
}

static void
test_ptarray_contains_point_sphere(void)
{
	LWGEOM *lwg;
	LWPOLY *poly;
	POINT2D pt_to_test;
	POINT2D pt_outside;
	int result;

	/* Small polygon and huge distance between outside point and close-but-not-quite-inside point. Should return
	 * LW_FALSE. Pretty degenerate case. */
	lwg = lwgeom_from_hexwkb(
	    "0103000020E61000000100000025000000ACAD6F91DDB65EC03F84A86D57264540CCABC279DDB65EC0FCE6926B57264540B6DEAA62DDB65EC0A79F6B63572645402E0BE84CDDB65EC065677155572645405D0B1D39DDB65EC0316310425726454082B5DB27DDB65EC060A4E12957264540798BB619DDB65EC0C393A10D57264540D4BC160FDDB65EC0BD0320EE56264540D7AC4E08DDB65EC096C862CC56264540AFD29205DDB65EC02A1F68A956264540363AFA06DDB65EC0722E418656264540B63A780CDDB65EC06E9B0064562645409614E215DDB65EC0E09DA84356264540FF71EF22DDB65EC0B48145265626454036033F33DDB65EC081B8A60C5626454066FB4546DDB65EC08A47A6F7552645409061785BDDB65EC0F05AE0E755264540D4B63772DDB65EC05C86CEDD55264540D2E4C689DDB65EC09B6EBFD95526454082E573A1DDB65EC0C90BD5DB552645401ABE85B8DDB65EC06692FCE35526454039844ECEDDB65EC04D8AF6F155264540928319E2DDB65EC0AD8D570556264540D31055F3DDB65EC02D618F1D56264540343B7A01DEB65EC0EB70CF3956264540920A1A0CDEB65EC03B00515956264540911BE212DEB65EC0E43A0E7B56264540E3F69D15DEB65EC017E4089E562645408D903614DEB65EC0F0D42FC1562645402191B80EDEB65EC0586870E35626454012B84E05DEB65EC09166C80357264540215B41F8DDB65EC08F832B21572645408392F7E7DDB65EC01138C13A57264540F999F0D4DDB65EC0E4A9C14F57264540AC3FB8BFDDB65EC0EED6875F57264540D3DCFEA8DDB65EC04F6C996957264540ACAD6F91DDB65EC03F84A86D57264540",
	    LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = -122.819436560680316;
	pt_to_test.y = 42.2702301207017328;
	pt_outside.x = 120.695136159150778;
	pt_outside.y = 40.6920926049588516;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_FALSE);
	lwgeom_free(lwg);

	/* Point on ring between vertices case */
	lwg = lwgeom_from_wkt("POLYGON((1.0 1.0, 1.0 1.1, 1.1 1.1, 1.1 1.0, 1.0 1.0))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 1.1;
	pt_to_test.y = 1.05;
	pt_outside.x = 1.2;
	pt_outside.y = 1.05;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_TRUE);
	lwgeom_free(lwg);

	/* Simple containment case */
	lwg = lwgeom_from_wkt("POLYGON((1.0 1.0, 1.0 1.1, 1.1 1.1, 1.1 1.0, 1.0 1.0))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 1.05;
	pt_to_test.y = 1.05;
	pt_outside.x = 1.2;
	pt_outside.y = 1.15;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_TRUE);
	lwgeom_free(lwg);

	/* Less Simple containment case. */
	/* Interior point quite close to boundary and stab line going through bottom edge vertex */
	/* This breaks the "extend-it" trick of handling vertex crossings */
	/* It should also break the "lowest end" trick. */
	lwg =
	    lwgeom_from_wkt("POLYGON((1.0 1.0, 1.0 1.1, 1.1 1.1, 1.1 1.0, 1.05 0.95, 1.0 1.0))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 1.05;
	pt_to_test.y = 1.00;
	pt_outside.x = 1.05;
	pt_outside.y = 0.5;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_TRUE);
	lwgeom_free(lwg);

	/* Simple noncontainment case */
	lwg = lwgeom_from_wkt("POLYGON((1.0 1.0, 1.0 1.1, 1.1 1.1, 1.1 1.0, 1.0 1.0))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 1.05;
	pt_to_test.y = 1.15;
	pt_outside.x = 1.2;
	pt_outside.y = 1.2;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_FALSE);
	lwgeom_free(lwg);

	/* Harder noncontainment case */
	lwg = lwgeom_from_wkt("POLYGON((1.0 1.0, 1.0 1.1, 1.1 1.1, 1.1 1.0, 1.0 1.0))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 1.05;
	pt_to_test.y = 0.9;
	pt_outside.x = 1.2;
	pt_outside.y = 1.05;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_FALSE);
	lwgeom_free(lwg);

	/* Harder containment case */
	lwg =
	    lwgeom_from_wkt("POLYGON((0 0, 0 2, 1 2, 0 3, 2 3, 0 4, 3 5, 0 6, 6 10, 6 1, 0 0))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 1.0;
	pt_to_test.y = 1.0;
	pt_outside.x = 1.0;
	pt_outside.y = 10.0;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_TRUE);
	lwgeom_free(lwg);

	/* Point on ring at first vertex case */
	lwg = lwgeom_from_wkt("POLYGON((1.0 1.0, 1.0 1.1, 1.1 1.1, 1.1 1.0, 1.0 1.0))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 1.0;
	pt_to_test.y = 1.0;
	pt_outside.x = 1.2;
	pt_outside.y = 1.05;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_TRUE);
	lwgeom_free(lwg);

	/* Point on ring at vertex case */
	lwg = lwgeom_from_wkt("POLYGON((1.0 1.0, 1.0 1.1, 1.1 1.1, 1.1 1.0, 1.0 1.0))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 1.0;
	pt_to_test.y = 1.1;
	pt_outside.x = 1.2;
	pt_outside.y = 1.05;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_TRUE);
	lwgeom_free(lwg);

	/* Co-linear crossing case for point-in-polygon test, should return LW_TRUE */
	lwg = lwgeom_from_wkt("POLYGON((1.0 1.0, 1.0 1.1, 1.1 1.1, 1.1 1.2, 1.2 1.2, 1.2 1.0, 1.0 1.0))",
			      LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 1.1;
	pt_to_test.y = 1.05;
	pt_outside.x = 1.1;
	pt_outside.y = 1.3;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_TRUE);
	lwgeom_free(lwg);

	/* Co-linear grazing case for point-in-polygon test, should return LW_FALSE */
	lwg = lwgeom_from_wkt("POLYGON((1.0 1.0, 1.0 1.1, 1.1 1.1, 1.1 1.2, 1.2 1.2, 1.2 1.0, 1.0 1.0))",
			      LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 1.0;
	pt_to_test.y = 0.0;
	pt_outside.x = 1.0;
	pt_outside.y = 2.0;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_FALSE);
	lwgeom_free(lwg);

	/* Grazing case for point-in-polygon test, should return LW_FALSE */
	lwg = lwgeom_from_wkt("POLYGON((1.0 1.0, 1.0 2.0, 1.5 1.5, 1.0 1.0))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 1.5;
	pt_to_test.y = 1.0;
	pt_outside.x = 1.5;
	pt_outside.y = 2.0;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_FALSE);
	lwgeom_free(lwg);

	/* Grazing case at first point for point-in-polygon test, should return LW_FALSE */
	lwg = lwgeom_from_wkt("POLYGON((1.0 1.0, 2.0 3.0, 2.0 0.0, 1.0 1.0))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 1.0;
	pt_to_test.y = 0.0;
	pt_outside.x = 1.0;
	pt_outside.y = 2.0;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_FALSE);
	lwgeom_free(lwg);

	/* Outside multi-crossing case for point-in-polygon test, should return LW_FALSE */
	lwg = lwgeom_from_wkt("POLYGON((1.0 1.0, 1.0 1.1, 1.1 1.1, 1.1 1.2, 1.2 1.2, 1.2 1.0, 1.0 1.0))",
			      LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 0.99;
	pt_to_test.y = 0.99;
	pt_outside.x = 1.21;
	pt_outside.y = 1.21;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_FALSE);
	lwgeom_free(lwg);

	/* Inside multi-crossing case for point-in-polygon test, should return LW_TRUE */
	lwg = lwgeom_from_wkt("POLYGON((1.0 1.0, 1.0 1.1, 1.1 1.1, 1.1 1.2, 1.2 1.2, 1.2 1.0, 1.0 1.0))",
			      LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 1.11;
	pt_to_test.y = 1.11;
	pt_outside.x = 1.21;
	pt_outside.y = 1.21;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_TRUE);
	lwgeom_free(lwg);

	/* Point on vertex of ring */
	lwg = lwgeom_from_wkt("POLYGON((-9 50,51 -11,-10 50,-9 50))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = -10.0;
	pt_to_test.y = 50.0;
	pt_outside.x = -10.2727799838316134;
	pt_outside.y = -16.9370033133329976;
	result = ptarray_contains_point_sphere(poly->rings[0], &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_TRUE);
	lwgeom_free(lwg);
}

static void
test_lwpoly_covers_point2d(void)
{
	LWPOLY *poly;
	LWGEOM *lwg;
	POINT2D pt_to_test;
	int result;

	lwg = lwgeom_from_wkt("POLYGON((-9 50,51 -11,-10 50,-9 50))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = -10.0;
	pt_to_test.y = 50.0;
	result = lwpoly_covers_point2d(poly, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_TRUE);
	lwgeom_free(lwg);

	/* Great big ring */
	lwg = lwgeom_from_wkt("POLYGON((-40.0 52.0, -67.0 -29.0, 102.0 -6.0, -40.0 52.0))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = 4.0;
	pt_to_test.y = 11.0;
	result = lwpoly_covers_point2d(poly, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_TRUE);
	lwgeom_free(lwg);

	/* Triangle over the antimeridian */
	lwg = lwgeom_from_wkt("POLYGON((140 52, 152.0 -6.0, -120.0 -29.0, 140 52))", LW_PARSER_CHECK_NONE);
	poly = (LWPOLY *)lwg;
	pt_to_test.x = -172.0;
	pt_to_test.y = -13.0;
	result = lwpoly_covers_point2d(poly, &pt_to_test);
	CU_ASSERT_EQUAL(result, LW_TRUE);
	lwgeom_free(lwg);
}

static void
test_ptarray_contains_point_sphere_iowa(void)
{
	LWGEOM *lwg = lwgeom_from_wkt(iowa_data, LW_PARSER_CHECK_NONE);
	LWPOLY *poly = (LWPOLY *)lwg;
	POINTARRAY *pa = poly->rings[0];
	POINT2D pt_outside, pt_to_test;
	int rv;

	pt_to_test.x = -95.900000000000006;
	pt_to_test.y = 42.899999999999999;
	pt_outside.x = -96.381873780830645;
	pt_outside.y = 40.185394449416371;

	rv = ptarray_contains_point_sphere(pa, &pt_outside, &pt_to_test);
	CU_ASSERT_EQUAL(rv, LW_TRUE);

	lwgeom_free(lwg);
}

static void
test_lwgeom_distance_sphere(void)
{
	LWGEOM *lwg1, *lwg2;
	double d;
	SPHEROID s;

	/* Init and force spherical */
	spheroid_init(&s, 6378137.0, 6356752.314245179498);
	s.a = s.b = s.radius;

	/* https://trac.osgeo.org/postgis/ticket/4835 */
	lwg1 = lwgeom_from_wkt("POINT(45 90)", LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_from_wkt("LINESTRING(15.55 78.216667, -164.58 68.875)", LW_PARSER_CHECK_NONE);
	d = lwgeom_distance_spheroid(lwg1, lwg2, &s, 0.0);
	// printf("%12.8g\n", d);
	CU_ASSERT_DOUBLE_EQUAL(d, 1958.2179, 0.1);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);

	/* https://trac.osgeo.org/postgis/ticket/4835 */
	lwg1 = lwgeom_from_wkt("POINT(0 90)", LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_from_wkt("LINESTRING(-166.11 68.875,15.55 78.216667)", LW_PARSER_CHECK_NONE);
	d = lwgeom_distance_spheroid(lwg1, lwg2, &s, 0.0);
	// printf("%12.8g\n", d);
	CU_ASSERT_DOUBLE_EQUAL(d, 25003.707, 0.1);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);

	/* Line/line distance, 1 degree apart */
	lwg1 = lwgeom_from_wkt("LINESTRING(-30 10, -20 5, -10 3, 0 1)", LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_from_wkt("LINESTRING(-10 -5, -5 0, 5 0, 10 -5)", LW_PARSER_CHECK_NONE);
	d = lwgeom_distance_spheroid(lwg1, lwg2, &s, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(d, s.radius * M_PI / 180.0, 0.00001);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);

	/* Line/line distance, crossing, 0.0 apart */
	lwg1 = lwgeom_from_wkt("LINESTRING(-30 10, -20 5, -10 3, 0 1)", LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_from_wkt("LINESTRING(-10 -5, -5 20, 5 0, 10 -5)", LW_PARSER_CHECK_NONE);
	d = lwgeom_distance_spheroid(lwg1, lwg2, &s, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(d, 0.0, 0.00001);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);

	/* Line/point distance, 1 degree apart */
	lwg1 = lwgeom_from_wkt("POINT(-4 1)", LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_from_wkt("LINESTRING(-10 -5, -5 0, 5 0, 10 -5)", LW_PARSER_CHECK_NONE);
	d = lwgeom_distance_spheroid(lwg1, lwg2, &s, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(d, s.radius * M_PI / 180.0, 0.00001);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);

	lwg1 = lwgeom_from_wkt("POINT(-4 1)", LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_from_wkt("POINT(-4 -1)", LW_PARSER_CHECK_NONE);
	d = lwgeom_distance_spheroid(lwg1, lwg2, &s, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(d, s.radius * M_PI / 90.0, 0.00001);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);

	/* Poly/point distance, point inside polygon, 0.0 apart */
	lwg1 = lwgeom_from_wkt("POLYGON((-4 1, -3 5, 1 2, 1.5 -5, -4 1))", LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_from_wkt("POINT(-1 -1)", LW_PARSER_CHECK_NONE);
	d = lwgeom_distance_spheroid(lwg1, lwg2, &s, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(d, 0.0, 0.00001);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);

	/* Poly/point distance, point inside polygon hole, 1 degree apart */
	lwg1 = lwgeom_from_wkt("POLYGON((-4 -4, -4 4, 4 4, 4 -4, -4 -4), (-2 -2, -2 2, 2 2, 2 -2, -2 -2))",
			       LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_from_wkt("POINT(-1 -1)", LW_PARSER_CHECK_NONE);
	d = lwgeom_distance_spheroid(lwg1, lwg2, &s, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(d, 111178.142466, 0.1);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);

	/* Poly/point distance, point on hole boundary, 0.0 apart */
	lwg1 = lwgeom_from_wkt("POLYGON((-4 -4, -4 4, 4 4, 4 -4, -4 -4), (-2 -2, -2 2, 2 2, 2 -2, -2 -2))",
			       LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_from_wkt("POINT(2 2)", LW_PARSER_CHECK_NONE);
	d = lwgeom_distance_spheroid(lwg1, lwg2, &s, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(d, 0.0, 0.00001);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);

	/* Medford test case #1 */
	lwg1 = lwgeom_from_hexwkb(
	    "0105000020E610000001000000010200000002000000EF7B8779C7BD5EC0FD20D94B852845400E539C62B9BD5EC0F0A5BE767C284540",
	    LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_from_hexwkb(
	    "0106000020E61000000100000001030000000100000007000000280EC3FB8CCA5EC0A5CDC747233C45402787C8F58CCA5EC0659EA2761E3C45400CED58DF8FCA5EC0C37FAE6E1E3C4540AE97B8E08FCA5EC00346F58B1F3C4540250359FD8ECA5EC05460628E1F3C45403738F4018FCA5EC05DC84042233C4540280EC3FB8CCA5EC0A5CDC747233C4540",
	    LW_PARSER_CHECK_NONE);
	d = lwgeom_distance_spheroid(lwg1, lwg2, &s, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(d, 23630.8003, 0.1);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);

	/* Ticket #2351 */
	lwg1 = lwgeom_from_wkt("LINESTRING(149.386990599235 -26.3567415843982,149.386990599247 -26.3567415843965)",
			       LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_from_wkt("POINT(149.386990599235 -26.3567415843982)", LW_PARSER_CHECK_NONE);
	d = lwgeom_distance_spheroid(lwg1, lwg2, &s, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(d, 0.0, 0.00001);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);

	/* Ticket #2638, no "M" */
	lwg1 = lwgeom_from_wkt("LINESTRING (-41.0821 50.3036,50 -41)", LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_from_wkt("POLYGON((0 0,10 0,10 10,0 10,0 0),(5 5,7 5,7 7,5 7,5 5))", LW_PARSER_CHECK_NONE);
	d = lwgeom_distance_spheroid(lwg1, lwg2, &s, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(d, 0.0, 0.00001);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);

	/* Ticket #2638, with "M" */
	lwg1 = lwgeom_from_wkt("LINESTRING M (-41.0821 50.3036 1,50 -41 1)", LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_from_wkt("POLYGON M ((0 0 2,10 0 1,10 10 -2,0 10 -5,0 0 -5),(5 5 6,7 5 6,7 7 6,5 7 10,5 5 -2))",
			       LW_PARSER_CHECK_NONE);
	d = lwgeom_distance_spheroid(lwg1, lwg2, &s, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(d, 0.0, 0.00001);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);
}

static void
test_spheroid_distance(void)
{
	GEOGRAPHIC_POINT g1, g2;
	double d;
	const double epsilon = 1e-8; /* at least 10 nm precision */
	SPHEROID s;

	/* Init to WGS84 */
	spheroid_init(&s, 6378137.0, 6356752.314245179498);

	/* One vertical degree
	$ GeodSolve -E -i -p 16 --input-string "0 0 1 0" */
	point_set(0.0, 0.0, &g1);
	point_set(0.0, 1.0, &g2);
	d = spheroid_distance(&g1, &g2, &s);
	CU_ASSERT_DOUBLE_EQUAL(d, 110574.3885577987957342, epsilon);

	/* Ten horizontal degrees
	$ GeodSolve -E -i -p 16 --input-string "0 -10 0 0" */
	point_set(-10.0, 0.0, &g1);
	point_set(0.0, 0.0, &g2);
	d = spheroid_distance(&g1, &g2, &s);
	CU_ASSERT_DOUBLE_EQUAL(d, 1113194.9079327357264771, epsilon);

	/* One horizontal degree
	$ GeodSolve -E -i -p 16 --input-string "0 -1 0 0" */
	point_set(-1.0, 0.0, &g1);
	point_set(0.0, 0.0, &g2);
	d = spheroid_distance(&g1, &g2, &s);
	CU_ASSERT_DOUBLE_EQUAL(d, 111319.4907932735726477, epsilon);

	/* Around world w/ slight bend
	$ GeodSolve -E -i -p 16 --input-string "0 -180 1 0" */
	point_set(-180.0, 0.0, &g1);
	point_set(0.0, 1.0, &g2);
	d = spheroid_distance(&g1, &g2, &s);
	CU_ASSERT_DOUBLE_EQUAL(d, 19893357.0700676468277450, epsilon);

	/* Up to pole
	$ GeodSolve -E -i -p 16 --input-string "0 -180 90 0" */
	point_set(-180.0, 0.0, &g1);
	point_set(0.0, 90.0, &g2);
	d = spheroid_distance(&g1, &g2, &s);
	CU_ASSERT_DOUBLE_EQUAL(d, 10001965.7293127228117396, epsilon);
}

static void
test_spheroid_area(void)
{
	LWGEOM *lwg;
	GBOX gbox;
	double a1, a2;
	SPHEROID s;

	/* Init to WGS84 */
	spheroid_init(&s, WGS84_MAJOR_AXIS, WGS84_MINOR_AXIS);

	gbox.flags = lwflags(0, 0, 1);

	/* Medford lot test polygon */
	lwg = lwgeom_from_wkt(
	    "POLYGON((-122.848227067007 42.5007249610493,-122.848309475585 42.5007179884263,-122.848327688675 42.500835880696,-122.848245279942 42.5008428533324,-122.848227067007 42.5007249610493))",
	    LW_PARSER_CHECK_NONE);
	lwgeom_calculate_gbox_geodetic(lwg, &gbox);
	/* sphere: Planimeter -E -p 20 -e $WGS84_SPHERE -r --input-string \
	"42.5007249610493 -122.848227067007;42.5007179884263 -122.848309475585;"\
	"42.500835880696 -122.848327688675;42.5008428533324 -122.848245279942" */
	a1 = lwgeom_area_sphere(lwg, &s);
	CU_ASSERT_DOUBLE_EQUAL(a1, 89.721147136698008, 0.1);
	/* spheroid: Planimeter -E -p 20 -r --input-string \
	"42.5007249610493 -122.848227067007;42.5007179884263 -122.848309475585;"\
	"42.500835880696 -122.848327688675;42.5008428533324 -122.848245279942" */
	a2 = lwgeom_area_spheroid(lwg, &s);
	CU_ASSERT_DOUBLE_EQUAL(a2, 89.868413479309585, 0.1);
	lwgeom_free(lwg);

	/* Big-ass polygon */
	lwg = lwgeom_from_wkt("POLYGON((-2 3, -2 4, -1 4, -1 3, -2 3))", LW_PARSER_CHECK_NONE);
	lwgeom_calculate_gbox_geodetic(lwg, &gbox);
	/* sphere: Planimeter -E -p 20 -e $WGS84_SPHERE -r --input-string "3 -2;4 -2;4 -1;3 -1" */
	a1 = lwgeom_area_sphere(lwg, &s);
	CU_ASSERT_DOUBLE_EQUAL(a1, 12341436880.106982993974659, 0.1);
	/* spheroid: Planimeter -E -p 20 -r --input-string "3 -2;4 -2;4 -1;3 -1" */
	a2 = lwgeom_area_spheroid(lwg, &s);
	CU_ASSERT_DOUBLE_EQUAL(a2, 12286884908.946891319597874, 0.1);
	lwgeom_free(lwg);

	/* One-degree square */
	lwg = lwgeom_from_wkt("POLYGON((8.5 2,8.5 1,9.5 1,9.5 2,8.5 2))", LW_PARSER_CHECK_NONE);
	lwgeom_calculate_gbox_geodetic(lwg, &gbox);
	/* sphere: Planimeter -E -p 20 -e $WGS84_SPHERE --input-string "2 8.5;1 8.5;1 9.5;2 9.5" */
	a1 = lwgeom_area_sphere(lwg, &s);
	CU_ASSERT_DOUBLE_EQUAL(a1, 12360265021.368023059138681, 0.1);
	/* spheroid: Planimeter -E -p 20 --input-string "2 8.5;1 8.5;1 9.5;2 9.5" */
	a2 = lwgeom_area_spheroid(lwg, &s);
	CU_ASSERT_DOUBLE_EQUAL(a2, 12305128751.042900673161556, 0.1);
	lwgeom_free(lwg);

	/* One-degree square *near* the antimeridian */
	lwg = lwgeom_from_wkt("POLYGON((179.5 2,179.5 1,178.5 1,178.5 2,179.5 2))", LW_PARSER_CHECK_NONE);
	lwgeom_calculate_gbox_geodetic(lwg, &gbox);
	/* sphere: Planimeter -E -p 20 -e $WGS84_SPHERE -r --input-string "2 179.5;1 179.5;1 178.5;2 178.5" */
	a1 = lwgeom_area_sphere(lwg, &s);
	CU_ASSERT_DOUBLE_EQUAL(a1, 12360265021.368023059138681, 0.1);
	/* spheroid: Planimeter -E -p 20 -r --input-string "2 179.5;1 179.5;1 178.5;2 178.5" */
	a2 = lwgeom_area_spheroid(lwg, &s);
	CU_ASSERT_DOUBLE_EQUAL(a2, 12305128751.042900673161556, 0.1);
	lwgeom_free(lwg);

	/* One-degree square *across* the antimeridian */
	lwg = lwgeom_from_wkt("POLYGON((179.5 2,179.5 1,-179.5 1,-179.5 2,179.5 2))", LW_PARSER_CHECK_NONE);
	lwgeom_calculate_gbox_geodetic(lwg, &gbox);
	/* sphere: Planimeter -E -p 20 -e $WGS84_SPHERE --input-string "2 179.5;1 179.5;1 -179.5;2 -179.5" */
	a1 = lwgeom_area_sphere(lwg, &s);
	CU_ASSERT_DOUBLE_EQUAL(a1, 12360265021.368023059138681, 0.1);
	/* spheroid: Planimeter -E -p 20 --input-string "2 179.5;1 179.5;1 -179.5;2 -179.5" */
	a2 = lwgeom_area_spheroid(lwg, &s);
	CU_ASSERT_DOUBLE_EQUAL(a2, 12305128751.042900673161556, 0.1);
	lwgeom_free(lwg);
}

static void
test_gbox_utils(void)
{
	LWGEOM *lwg;
	GBOX gbox;
	double a1, a2;
	SPHEROID s;
	POINT2D pt;

	/* Init to WGS84 */
	spheroid_init(&s, WGS84_MAJOR_AXIS, WGS84_MINOR_AXIS);

	gbox.flags = lwflags(0, 0, 1);

	/* One-degree square by equator */
	lwg = lwgeom_from_wkt("POLYGON((1 20,1 21,2 21,2 20,1 20))", LW_PARSER_CHECK_NONE);
	lwgeom_calculate_gbox_geodetic(lwg, &gbox);
	a1 = gbox_angular_width(&gbox);
	a2 = gbox_angular_height(&gbox);
	CU_ASSERT_DOUBLE_EQUAL(a1, 0.0177951, 0.0000001);
	CU_ASSERT_DOUBLE_EQUAL(a2, 0.017764, 0.0000001);
	lwgeom_free(lwg);

	/* One-degree square *across* antimeridian */
	lwg = lwgeom_from_wkt("POLYGON((179.5 2,179.5 1,-179.5 1,-179.5 2,179.5 2))", LW_PARSER_CHECK_NONE);
	lwgeom_calculate_gbox_geodetic(lwg, &gbox);
	a1 = gbox_angular_width(&gbox);
	a2 = gbox_angular_height(&gbox);
	// printf("a1=%g a2=%g\n", a1, a2);
	CU_ASSERT_DOUBLE_EQUAL(a1, 0.0174613, 0.0000001);
	CU_ASSERT_DOUBLE_EQUAL(a2, 0.0174553, 0.0000001);
	lwgeom_free(lwg);

	/* One-degree square *across* antimeridian */
	lwg = lwgeom_from_wkt("POLYGON((178.5 2,178.5 1,-179.5 1,-179.5 2,178.5 2))", LW_PARSER_CHECK_NONE);
	lwgeom_calculate_gbox_geodetic(lwg, &gbox);
	gbox_centroid(&gbox, &pt);
	// printf("POINT(%g %g)\n", pt.x, pt.y);
	CU_ASSERT_DOUBLE_EQUAL(pt.x, 179.5, 0.0001);
	CU_ASSERT_DOUBLE_EQUAL(pt.y, 1.50024, 0.0001);
	lwgeom_free(lwg);

	/* Polar point and full-XY geocentric box must not produce NaN width */
	lwg = lwgeom_from_wkt("POINT(0 90)", LW_PARSER_CHECK_NONE);
	lwgeom_calculate_gbox_geodetic(lwg, &gbox);
	CU_ASSERT_DOUBLE_EQUAL(gbox_angular_width(&gbox), 0.0, 1e-12);
	lwgeom_free(lwg);

	gbox = (GBOX){
	    .flags = lwflags(0, 0, 1), .xmin = -1.0, .xmax = 1.0, .ymin = -1.0, .ymax = 1.0, .zmin = -0.3, .zmax = 0.3};
	a1 = gbox_angular_width(&gbox);
	CU_ASSERT(!isnan(a1));
}

static void
test_vector_angle(void)
{
	POINT3D p1, p2;
	double angle;

	memset(&p1, 0, sizeof(POINT3D));
	memset(&p2, 0, sizeof(POINT3D));

	p1.x = 1.0;
	p2.y = 1.0;
	angle = vector_angle(&p1, &p2);
	CU_ASSERT_DOUBLE_EQUAL(angle, M_PI_2, 0.00001);

	p1.x = p2.y = 0.0;
	p1.y = 1.0;
	p2.x = 1.0;
	angle = vector_angle(&p1, &p2);
	CU_ASSERT_DOUBLE_EQUAL(angle, M_PI_2, 0.00001);

	p2.y = p2.x = 1.0;
	normalize(&p2);
	angle = vector_angle(&p1, &p2);
	CU_ASSERT_DOUBLE_EQUAL(angle, M_PI_4, 0.00001);

	p2.x = p2.y = p2.z = 1.0;
	normalize(&p2);
	angle = vector_angle(&p1, &p2);
	CU_ASSERT_DOUBLE_EQUAL(angle, 0.955317, 0.00001);
	// printf ("angle = %g\n\n", angle);
}

static void
test_vector_rotate(void)
{
	POINT3D p1, p2, n;
	double angle;

	memset(&p1, 0, sizeof(POINT3D));
	memset(&p2, 0, sizeof(POINT3D));
	memset(&n, 0, sizeof(POINT3D));

	p1.x = 1.0;
	p2.y = 1.0;
	angle = M_PI_4;
	vector_rotate(&p1, &p2, angle, &n);
	// printf("%g %g %g\n\n", n.x, n.y, n.z);
	CU_ASSERT_DOUBLE_EQUAL(n.x, 0.707107, 0.00001);

	angle = 2 * M_PI / 400000000;
	vector_rotate(&p1, &p2, angle, &n);
	// printf("%.21g %.21g %.21g\n\n", n.x, n.y, n.z);
	CU_ASSERT_DOUBLE_EQUAL(n.x, 0.999999999999999888978, 0.0000000000000001);
	CU_ASSERT_DOUBLE_EQUAL(n.y, 1.57079632679489654446e-08, 0.0000000000000001);

	angle = 0;
	vector_rotate(&p1, &p2, angle, &n);
	// printf("%.16g %.16g %.16g\n\n", n.x, n.y, n.z);
	CU_ASSERT_DOUBLE_EQUAL(n.x, 1.0, 0.00000001);
}

static void
test_lwgeom_segmentize_sphere(void)
{
	LWGEOM *lwg1, *lwg2;
	LWLINE *lwl;
	double max = 100000.0 / WGS84_RADIUS;
	// char *wkt;

	/* Simple case */
	lwg1 = lwgeom_from_wkt("LINESTRING(0 20, 5 20)", LW_PARSER_CHECK_NONE);
	lwg2 = lwgeom_segmentize_sphere(lwg1, max);
	lwl = (LWLINE *)lwg2;
	// printf("%s\n", lwgeom_to_ewkt(lwg2));
	CU_ASSERT_EQUAL(lwl->points->npoints, 9);
	lwgeom_free(lwg1);
	lwgeom_free(lwg2);
	// lwfree(wkt);

	/* Nonpositive max_seg_length must return NULL cleanly without dereferencing NULL */
	{
		static const char *const wkts[] = {
		    "LINESTRING(0 20, 5 20)",
		    "POLYGON((0 0, 1 0, 1 1, 0 1, 0 0))",
		    "MULTILINESTRING((0 0, 1 1), (2 2, 3 3))",
		    "MULTIPOLYGON(((0 0, 1 0, 1 1, 0 1, 0 0)))",
		    "GEOMETRYCOLLECTION(POINT(0 0), LINESTRING(0 0, 1 1))",
		};
		static const double bad_lengths[] = {0.0, -1.0};
		for (size_t i = 0; i < sizeof(wkts) / sizeof(wkts[0]); i++)
		{
			lwg1 = lwgeom_from_wkt(wkts[i], LW_PARSER_CHECK_NONE);
			CU_ASSERT_PTR_NOT_NULL_FATAL(lwg1);
			for (size_t j = 0; j < sizeof(bad_lengths) / sizeof(bad_lengths[0]); j++)
			{
				cu_error_msg_reset();
				lwg2 = lwgeom_segmentize_sphere(lwg1, bad_lengths[j]);
				CU_ASSERT_PTR_NULL(lwg2);
				CU_ASSERT_STRING_NOT_EQUAL(cu_error_msg, "");
			}
			lwgeom_free(lwg1);
		}
	}

	return;
}

static void
test_lwgeom_area_sphere(void)
{
	LWGEOM *lwg;
	double area;
	SPHEROID s;

	/* Init to Sphere */
	spheroid_init(&s, WGS84_RADIUS, WGS84_RADIUS);
	s.a = s.b = s.radius;

	/* Simple case */
	lwg = lwgeom_from_wkt("POLYGON((1 1, 1 2, 2 2, 2 1, 1 1))", LW_PARSER_CHECK_NONE);
	area = lwgeom_area_sphere(lwg, &s);

	CU_ASSERT_DOUBLE_EQUAL(area, 12360265021.3561, 1.0);
	lwgeom_free(lwg);

	/* Robustness tests, from ticket #3393 */
	lwg = lwgeom_from_wkt(
	    "POLYGON((0 78.703946026663,0 0,179.999997913235 0,179.999997913235 -33.0888306884702,0 78.703946026663))",
	    LW_PARSER_CHECK_NONE);
	area = lwgeom_area_sphere(lwg, &s);
	CU_ASSERT_DOUBLE_EQUAL(area, 127516466960671, 1.0);
	lwgeom_free(lwg);

	lwg = lwgeom_from_wkt(
	    "POLYGON((0 78.703946026662,0 0,179.999997913235 0,179.999997913235 -33.0888306884702,0 78.703946026662))",
	    LW_PARSER_CHECK_NONE);
	area = lwgeom_area_sphere(lwg, &s);
	CU_ASSERT_DOUBLE_EQUAL(area, 127516466960671, 1.0);
	lwgeom_free(lwg);

	lwg = lwgeom_from_wkt(
	    "POLYGON((0 78.703946026664,0 0,179.999997913235 0,179.999997913235 -33.0888306884702,0 78.703946026664))",
	    LW_PARSER_CHECK_NONE);
	area = lwgeom_area_sphere(lwg, &s);
	CU_ASSERT_DOUBLE_EQUAL(area, 127516466960671, 1.0);
	lwgeom_free(lwg);
	/* end #3393 */
}

static void
test_geography_substring(void)
{
	LWGEOM *lwg;
	LWGEOM *result;
	double length;
	SPHEROID s;

	/* Init to Sphere */
	spheroid_init(&s, WGS84_RADIUS, WGS84_RADIUS);
	s.a = s.b = s.radius;

	/*
	 * geography_substring(
	 *   const LWLINE *lwline,
	 *   const SPHEROID *s,
	 *   double from, double to, double tolerance
	 */

	lwg = lwgeom_from_wkt("LINESTRING(2 48, 2 49, 2 50)", LW_PARSER_CHECK_NONE);
	length = lwgeom_length(lwg);
	CU_ASSERT_DOUBLE_EQUAL(length, 2.0, 0.001);
	result = geography_substring((LWLINE *)lwg, &s, 0.0, 1.0, 0.01);
	length = lwgeom_length(result);
	CU_ASSERT_DOUBLE_EQUAL(length, 2.0, 0.001);
	lwgeom_free(lwg);
	lwgeom_free(result);

	lwg = lwgeom_from_wkt("LINESTRING(2 48, 2 49)", LW_PARSER_CHECK_NONE);
	length = lwgeom_length(lwg);
	CU_ASSERT_DOUBLE_EQUAL(length, 1.0, 0.001);
	result = geography_substring((LWLINE *)lwg, &s, 0.0, 1.0, 0.01);
	length = lwgeom_length(result);
	CU_ASSERT_DOUBLE_EQUAL(length, 1.0, 0.001);
	lwgeom_free(lwg);
	lwgeom_free(result);

	lwg = lwgeom_from_wkt("LINESTRING(2 48)", LW_PARSER_CHECK_NONE);
	length = lwgeom_length(lwg);
	CU_ASSERT_DOUBLE_EQUAL(length, 0.0, 0.001);
	result = geography_substring((LWLINE *)lwg, &s, 0.0, 1.0, 0.01);
	length = lwgeom_length(result);
	CU_ASSERT_DOUBLE_EQUAL(length, 0.0, 0.001);
	lwgeom_free(lwg);
	lwgeom_free(result);
}

static void
test_gbox_to_string_truncated(void)
{
	GBOX g = {
	    .flags = 0,
	    .xmin = -DBL_MAX,
	    .xmax = -DBL_MAX,
	    .ymin = -DBL_MAX,
	    .ymax = -DBL_MAX,
	    .zmin = -DBL_MAX,
	    .zmax = -DBL_MAX,
	    .mmin = -DBL_MAX,
	    .mmax = -DBL_MAX,
	};
	FLAGS_SET_Z(g.flags, 1);
	FLAGS_SET_M(g.flags, 1);
	char *c = gbox_to_string(&g);

	ASSERT_STRING_EQUAL(
	    c,
	    "GBOX((-1.7976931e+308,-1.7976931e+308,-1.7976931e+308,-1.7976931e+308),(-1.7976931e+308,-1.7976931e+308,-1.7976931e+308,-1.7976931e+308))");

	lwfree(c);
}

static void
BOX3D_BOXLL_TEST(double xmin, double ymin, double xmax, double ymax)
{
	LWGEOM *lwg;
	GBOX gbox_gc;
	GBOX gbox_ll;
	char wkt[256];
	snprintf(wkt, 256, "LINESTRING(%f %f,%f %f)", xmin, ymin, xmax, ymax);
	lwg = lwgeom_from_wkt(wkt, LW_PARSER_CHECK_NONE);

	lwgeom_calculate_gbox_geodetic(lwg, &gbox_gc);
	lwgeom_free(lwg);
	// printf("\n%s",wkt);

	gbox_geocentric_get_gbox_cartesian(&gbox_gc, &gbox_ll);

	// printf("\nBOX(%g %g, %g %g)\n",
	// 	gbox_ll.xmin, gbox_ll.ymin,
	// 	gbox_ll.xmax, gbox_ll.ymax);

	CU_ASSERT(gbox_ll.xmin <= xmin);
	CU_ASSERT(gbox_ll.ymin <= ymin);
	CU_ASSERT(gbox_ll.xmax >= xmax);
	CU_ASSERT(gbox_ll.ymax >= ymax);
}

void
test_gbox_geocentric_get_gbox_cartesian(void)
{
	GBOX gbox_gc, gbox_ll;

	BOX3D_BOXLL_TEST(-90, 80, 90, 80);
	BOX3D_BOXLL_TEST(1, 1, 2, 2);
	BOX3D_BOXLL_TEST(10, 10, 20, 20);
	BOX3D_BOXLL_TEST(100, 10, 120, 10);
	BOX3D_BOXLL_TEST(-100, 10, 120, 10);

	/* Symmetric globe-spanning box must span all longitudes instead of collapsing to (0,0) */
	gbox_gc = (GBOX){
	    .flags = lwflags(0, 0, 1), .xmin = -1.0, .xmax = 1.0, .ymin = -1.0, .ymax = 1.0, .zmin = -0.5, .zmax = 0.5};
	gbox_geocentric_get_gbox_cartesian(&gbox_gc, &gbox_ll);
	CU_ASSERT_DOUBLE_EQUAL(gbox_ll.xmin, -180.0, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(gbox_ll.xmax, 180.0, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(gbox_ll.ymin, -30.0, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(gbox_ll.ymax, 30.0, 1e-9);

	/* Cap larger than a hemisphere (> 90 deg radius) must span all longitudes */
	gbox_gc = (GBOX){
	    .flags = lwflags(0, 0, 1), .xmin = -0.3, .xmax = 1.0, .ymin = -1.0, .ymax = 1.0, .zmin = -0.9, .zmax = 0.9};
	gbox_geocentric_get_gbox_cartesian(&gbox_gc, &gbox_ll);
	CU_ASSERT_DOUBLE_EQUAL(gbox_ll.xmin, -180.0, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(gbox_ll.xmax, 180.0, 1e-9);

	/* Antimeridian-crossing cap must keep xmin <= xmax */
	gbox_gc = (GBOX){.flags = lwflags(0, 0, 1),
			 .xmin = -1.0,
			 .xmax = -0.8,
			 .ymin = -0.3,
			 .ymax = 0.3,
			 .zmin = -0.3,
			 .zmax = 0.3};
	gbox_geocentric_get_gbox_cartesian(&gbox_gc, &gbox_ll);
	CU_ASSERT(gbox_ll.xmin <= gbox_ll.xmax);
	CU_ASSERT_DOUBLE_EQUAL(gbox_ll.xmin, -180.0, 1e-9);
	CU_ASSERT_DOUBLE_EQUAL(gbox_ll.xmax, 180.0, 1e-9);
}

/* #6130 */
static void
test_edge_intersects_antipodal_endpoints(void)
{
	POINT3D a1, a2, b1, b2;
	line2pts("LINESTRING(-90 0,0 0)", &a1, &a2);
	line2pts("LINESTRING(90 0,0 60)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_NO_INTERACT);
	CU_ASSERT_EQUAL(edge_intersects(&b2, &b1, &a2, &a1), PIR_NO_INTERACT);
	line2pts("LINESTRING(-90 0,0 60)", &b1, &b2);
	CU_ASSERT(edge_intersects(&a1, &a2, &b1, &b2) & PIR_INTERSECTS);

	line2pts("LINESTRING(1 3,-178.9999999 -3)", &a1, &a2);
	line2pts("LINESTRING(1 3,-179 -2.9999999)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_INTERSECTS | PIR_A_TOUCH_LEFT | PIR_B_TOUCH_RIGHT);
}

/* #6130: an almost semicircular arc ends just short of its start's antipode. */
static void
test_edge_intersects_near_semicircle(void)
{
	POINT3D a1, a2, b1, b2;
	line2pts("LINESTRING(-173 0,6.9999999 0)", &a1, &a2);
	line2pts("LINESTRING(7 0,7 10)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_NO_INTERACT);
	line2pts("LINESTRING(7 0,8 0)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_NO_INTERACT);
	CU_ASSERT_EQUAL(edge_intersects(&a2, &a1, &b1, &b2), PIR_NO_INTERACT);

	/* Both ends are within the plane tolerance of this shallow arc. */
	line2pts("LINESTRING(7 0,17 0.00001)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_NO_INTERACT);
	line2pts("LINESTRING(6.9999998 0,17 0.00001)", &b1, &b2);
	CU_ASSERT(edge_intersects(&a1, &a2, &b1, &b2) & PIR_INTERSECTS);

	/* Shortening the far end leaves the same gap. */
	line2pts("LINESTRING(-172.9999 0,6.9999999 0)", &a1, &a2);
	line2pts("LINESTRING(7 0,17 0.00001)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_NO_INTERACT);
	CU_ASSERT_EQUAL(edge_intersects(&a2, &a1, &b2, &b1), PIR_NO_INTERACT);

	/* Just one endpoint of each arc is within the other's plane tolerance. */
	line2pts("LINESTRING(-173 0,6.999999 0)", &a1, &a2);
	line2pts("LINESTRING(6.9999991 0,17 0.00001)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_NO_INTERACT);

	/* A true touch near the start survives reversal of the arc. */
	line2pts("LINESTRING(-177 0,2.9999999 0)", &a1, &a2);
	line2pts("LINESTRING(-176.9999999 0,-176.9999999 10)", &b1, &b2);
	CU_ASSERT(edge_intersects(&a1, &a2, &b1, &b2) & PIR_INTERSECTS);
	CU_ASSERT(edge_intersects(&a2, &a1, &b1, &b2) & PIR_INTERSECTS);

	/* A touch just inside a short arc survives reversal too. */
	line2pts("LINESTRING(142 0,142.002 0)", &a1, &a2);
	line2pts("LINESTRING(142.000000001 0,142.000000001 10)", &b1, &b2);
	CU_ASSERT(edge_intersects(&a1, &a2, &b1, &b2) & PIR_INTERSECTS);
	CU_ASSERT(edge_intersects(&a2, &a1, &b1, &b2) & PIR_INTERSECTS);

	/* The short arc projects inside the long one but lies north of its plane. */
	line2pts("LINESTRING(-178 0,1.9999999 0)", &a1, &a2);
	line2pts("LINESTRING(1.9999999 0.0000001,1.9999998 0.0000001)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_NO_INTERACT);
	CU_ASSERT_EQUAL(edge_intersects(&b2, &b1, &a2, &a1), PIR_NO_INTERACT);

	/* The crossing is just inside the arc. */
	line2pts("LINESTRING(-179 0,0.9999999 0)", &a1, &a2);
	line2pts("LINESTRING(0.9999998 -10,0.9999998 10)", &b1, &b2);
	CU_ASSERT(edge_intersects(&a1, &a2, &b1, &b2) & PIR_INTERSECTS);
	CU_ASSERT(edge_intersects(&a2, &a1, &b1, &b2) & PIR_INTERSECTS);

	/* Near-semicircle meridian interior overlap and displaced controls. */
	line2pts("LINESTRING(-180 0,0 0.000001)", &a1, &a2);
	line2pts("LINESTRING(0 1,0 2)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_INTERSECTS | PIR_COLINEAR);
	CU_ASSERT_EQUAL(edge_intersects(&a2, &a1, &b2, &b1), PIR_INTERSECTS | PIR_COLINEAR);
	CU_ASSERT_EQUAL(edge_intersects(&b1, &b2, &a1, &a2), PIR_INTERSECTS | PIR_COLINEAR);

	line2pts("LINESTRING(-157 0,23 0.0000000005)", &a1, &a2);
	line2pts("LINESTRING(23 1,23 2)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_INTERSECTS | PIR_COLINEAR);
	line2pts("LINESTRING(22.99999 1,22.99999 2)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_NO_INTERACT);
	line2pts("LINESTRING(23.00001 1,23.00001 2)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_NO_INTERACT);

	/* Lateral midpoint-displaced arcs on planes through near-semicircle endpoints remain disjoint. */
	line2pts("LINESTRING(-90 0,89.99999943 0)", &a1, &a2);
	line2pts("LINESTRING(-10 0.0000169,10 0.0000169)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_NO_INTERACT);
	CU_ASSERT_EQUAL(edge_intersects(&b1, &b2, &a1, &a2), PIR_NO_INTERACT);

	line2pts("LINESTRING(-90 0,89.9999999943 0)", &a1, &a2);
	line2pts("LINESTRING(-10 0.0017,10 0.0017)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_NO_INTERACT);
	CU_ASSERT_EQUAL(edge_intersects(&b1, &b2, &a1, &a2), PIR_NO_INTERACT);
}

/* #6128 */
static void
test_edge_intersects_antimeridian_stabline(void)
{
	POINT3D a1, a2, b1, b2;
	line2pts("LINESTRING(0 25,179.982736583 -30.9837014313)", &a1, &a2);
	line2pts("LINESTRING(180 -15.1725999559,180 -35.4101725284)", &b1, &b2);
	CU_ASSERT_EQUAL(edge_intersects(&a1, &a2, &b1, &b2), PIR_NO_INTERACT);
}

static void
test_lwgeom_covers_sphere_empty_collection(void)
{
	LWGEOM *covering = lwgeom_from_wkt("POINT(1 1)", LW_PARSER_CHECK_NONE);
	LWGEOM *empty = lwgeom_from_wkt("GEOMETRYCOLLECTION(POINT EMPTY)", LW_PARSER_CHECK_NONE);
	LWGEOM *covered = lwgeom_from_wkt("GEOMETRYCOLLECTION(POINT(1 1))", LW_PARSER_CHECK_NONE);

	CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(covering, empty), LW_FALSE);
	CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(covering, covered), LW_TRUE);

	lwgeom_free(covering);
	lwgeom_free(empty);
	lwgeom_free(covered);
}

/* #3377: ordinary tolerance=0, antipodal shortcut, and pole/dateline endpoint equality. */
static void
test_simplify_geodetic_basic(void)
{
	LWLINE *eq = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0,1 0,2 0)", LW_PARSER_CHECK_NONE));
	LWLINE *bent = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0,1 0.01,2 0)", LW_PARSER_CHECK_NONE));
	LWLINE *antipodal = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0,90 0,180 0)", LW_PARSER_CHECK_NONE));
	LWLINE *dateline = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(-180 0,0 0,180 0)", LW_PARSER_CHECK_NONE));
	LWLINE *npole = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(10 90,10 89,20 90)", LW_PARSER_CHECK_NONE));
	LWLINE *spole = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(10 -90,10 -89,20 -90)", LW_PARSER_CHECK_NONE));
	LWLINE *poles = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(10 90,0 0,10 -90)", LW_PARSER_CHECK_NONE));
	LWLINE *short_ext =
	    lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0,0.00004001 0,0.00004 0)", LW_PARSER_CHECK_NONE));

	CU_ASSERT_EQUAL(ptarray_geodetic_findsplit(eq->points, 0, 2, 0.0), 0);
	CU_ASSERT_EQUAL(ptarray_geodetic_findsplit(bent->points, 0, 2, 0.0), 1);
	CU_ASSERT_EQUAL(ptarray_geodetic_findsplit(antipodal->points, 0, 2, 1.0), 1);
	CU_ASSERT_EQUAL(ptarray_geodetic_findsplit(short_ext->points, 0, 2, 0.0001 / 6371008.8), 1);
	CU_ASSERT_TRUE(ptarray_geodetic_endpoints_equal(dateline->points));
	CU_ASSERT_TRUE(ptarray_geodetic_endpoints_equal(npole->points));
	CU_ASSERT_TRUE(ptarray_geodetic_endpoints_equal(spole->points));
	CU_ASSERT_FALSE(ptarray_geodetic_endpoints_equal(poles->points));

	lwline_free(eq);
	lwline_free(bent);
	lwline_free(antipodal);
	lwline_free(dateline);
	lwline_free(npole);
	lwline_free(spole);
	lwline_free(poles);
	lwline_free(short_ext);
}

/* #3377: cancellation must not be mistaken for permission to remove a bend. */
static void
test_simplify_geodetic_interrupt(void)
{
	LWLINE *line = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0,1 1,2 0)", LW_PARSER_CHECK_NONE));
	POINTARRAY *pa = line->points;

	lwgeom_request_interrupt();
	CU_ASSERT_EQUAL(ptarray_geodetic_findsplit(pa, 0, 2, 0), 2);
	lwgeom_cancel_interrupt();
	CU_ASSERT_EQUAL(ptarray_geodetic_findsplit(pa, 0, 2, 0), 1);

	lwgeom_request_interrupt();
	ptarray_simplify_geodetic_in_place(pa, 1, 2);
	lwgeom_cancel_interrupt();
	CU_ASSERT_EQUAL(pa->npoints, 3);
	ptarray_simplify_geodetic_in_place(pa, 1, 2);
	CU_ASSERT_EQUAL(pa->npoints, 2);
	lwline_free(line);
}

static void
test_polar_meridian_edge_distance(void)
{
	GEOGRAPHIC_EDGE e;
	GEOGRAPHIC_POINT g, cg, closest;
	POINT3D p;
	double d;

	/* #6174: cart2geog stays finite and accurate even if |z| slightly exceeds 1.0 near poles. */
	p.x = 0.0;
	p.y = 0.0;
	p.z = nextafter(1.0, 2.0);
	cart2geog(&p, &cg);
	CU_ASSERT(isfinite(cg.lat));
	CU_ASSERT_DOUBLE_EQUAL(cg.lat, M_PI_2, 1e-15);

	/* North pole meridian edge with point directly on meridian at 89.99 deg */
	edge_set(-120.0, 85.0, -120.0, 89.9999, &e);
	point_set(-120.0, 89.99, &g);
	CU_ASSERT_TRUE(edge_point_in_cone(&e, &g));
	d = edge_distance_to_point(&e, &g, &closest);
	CU_ASSERT_EQUAL(d, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(closest.lat, g.lat, 1e-15);
	CU_ASSERT_DOUBLE_EQUAL(closest.lon, g.lon, 1e-15);

	/* South pole meridian edge symmetry */
	edge_set(-120.0, -85.0, -120.0, -89.9999, &e);
	point_set(-120.0, -89.99, &g);
	d = edge_distance_to_point(&e, &g, &closest);
	CU_ASSERT_EQUAL(d, 0.0);

	/* Off-meridian point remains strictly positive */
	point_set(-119.0, 89.99, &g);
	d = edge_distance_to_point(&e, &g, NULL);
	CU_ASSERT(d > 1e-7);

	/*
	 * Both endpoints at the pole: the edge normal is degenerate, so only
	 * endpoint distances (pi/2) are used.
	 */
	edge_set(0.0, 90.0, 90.0, 90.0, &e);
	point_set(0.0, 0.0, &g);
	d = edge_distance_to_point(&e, &g, NULL);
	CU_ASSERT_DOUBLE_EQUAL(d, M_PI_2, 1e-15);
}

static void
test_antipodal_edge_errors(void)
{
	const char *expected = "edge_error_if_antipodal: Antipodal (180 degrees long) edge detected!";
	GEOGRAPHIC_EDGE e;
	GEOGRAPHIC_POINT g, closest;
	POINT3D a1, a2, b1, b2;
	LWLINE *line;
	SPHEROID s, sphere;
	CIRC_NODE *tree;
	double d;

	spheroid_init(&s, WGS84_MAJOR_AXIS, WGS84_MINOR_AXIS);
	spheroid_init(&sphere, WGS84_RADIUS, WGS84_RADIUS);

	/* edge_distance_to_point rejects antipodal edge */
	cu_error_msg_reset();
	edge_set(0.0, 0.0, 180.0, 0.0, &e);
	point_set(90.0, 45.0, &g);
	edge_distance_to_point(&e, &g, &closest);
	ASSERT_STRING_EQUAL(cu_error_msg, expected);

	/* edge_intersects rejects antipodal edge */
	cu_error_msg_reset();
	line2pts("LINESTRING(0 0, 180 0)", &a1, &a2);
	line2pts("LINESTRING(90 -10, 90 10)", &b1, &b2);
	edge_intersects(&a1, &a2, &b1, &b2);
	ASSERT_STRING_EQUAL(cu_error_msg, expected);

	/* ptarray_length_spheroid & circ_tree_new reject antipodal edge */
	line = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0, 180 0)", LW_PARSER_CHECK_NONE));
	cu_error_msg_reset();
	ptarray_length_spheroid(line->points, &s);
	ASSERT_STRING_EQUAL(cu_error_msg, expected);

	cu_error_msg_reset();
	ptarray_length_spheroid(line->points, &sphere);
	ASSERT_STRING_EQUAL(cu_error_msg, expected);

	cu_error_msg_reset();
	tree = circ_tree_new(line->points);
	ASSERT_STRING_EQUAL(cu_error_msg, expected);
	if (tree)
		circ_tree_free(tree);
	lwline_free(line);

	/* Splitting with an intermediate vertex succeeds */
	line = lwgeom_as_lwline(lwgeom_from_wkt("LINESTRING(0 0, 90 0, 180 0)", LW_PARSER_CHECK_NONE));
	cu_error_msg_reset();
	d = ptarray_length_spheroid(line->points, &sphere);
	ASSERT_STRING_EQUAL(cu_error_msg, "");
	CU_ASSERT_DOUBLE_EQUAL(d, M_PI * WGS84_RADIUS, 1.0);
	tree = circ_tree_new(line->points);
	CU_ASSERT_PTR_NOT_NULL(tree);
	ASSERT_STRING_EQUAL(cu_error_msg, "");
	circ_tree_free(tree);
	lwline_free(line);

	/* Antipodal point-to-point distance keeps working */
	cu_error_msg_reset();
	point_set(0.0, 0.0, &g);
	point_set(180.0, 0.0, &closest);
	d = spheroid_distance(&g, &closest, &s);
	ASSERT_STRING_EQUAL(cu_error_msg, "");
	CU_ASSERT_DOUBLE_EQUAL(d, 20003931.46, 0.1);
	cu_error_msg_reset();
}

static void
test_interpolate_ordinate_spheroid(void)
{
	CU_ASSERT_EQUAL(interpolate_ordinate_spheroid(0.1, 0.3, 0.0), 0.1);
	CU_ASSERT_EQUAL(interpolate_ordinate_spheroid(1000.0, 0.1, 1.0), 0.1);
	CU_ASSERT_DOUBLE_EQUAL(interpolate_ordinate_spheroid(0.0, 1e305, 0.5), 5e304, 1e290);
	CU_ASSERT_EQUAL(interpolate_ordinate_spheroid(-1e308, 1e308, 0.0), -1e308);
	CU_ASSERT_EQUAL(interpolate_ordinate_spheroid(-1e308, 1e308, 1.0), 1e308);
	CU_ASSERT_DOUBLE_EQUAL(interpolate_ordinate_spheroid(-1e308, 1e308, 0.5), 0.0, 1e292);
	CU_ASSERT_DOUBLE_EQUAL(interpolate_ordinate_spheroid(-1e308, 1e308, 0.25), -0.5e308, 1e292);
}

static void
test_gbox_geodetic_antimeridian_pole(void)
{
	struct {
		const char *pt_wkt;
		const char *poly_wkt;
		int expected_overlap;
	} cases[] = {
		{"POINT(-180 0)", "POLYGON((140 -10,180 -10,180 10,140 10,140 -10))", LW_TRUE},
		{"POINT(0 90)", "POLYGON((90 80,90 90,100 80,90 80))", LW_TRUE},
		{"POINT(0 -90)", "POLYGON((90 -80,90 -90,100 -80,90 -80))", LW_TRUE},
		{"POINT(10 0)", "POLYGON((140 -10,180 -10,180 10,140 10,140 -10))", LW_FALSE},
		{"POINT(0 -90)", "POLYGON((90 80,90 90,100 80,90 80))", LW_FALSE},
		{"POINT(0 90)", "POLYGON((90 -80,90 -90,100 -80,90 -80))", LW_FALSE},
	};
	size_t i;
	POINT2D ll;
	POINT3D p1, p2;

	/* Verify exact ll2cart at antimeridian (+-180) and poles (+-90) and NaN preservation */
	ll = (POINT2D){-180.0, 0.0};
	ll2cart(&ll, &p1);
	ll = (POINT2D){180.0, 0.0};
	ll2cart(&ll, &p2);
	CU_ASSERT_EQUAL(p1.x, p2.x);
	CU_ASSERT_EQUAL(p1.y, p2.y);
	CU_ASSERT_EQUAL(p1.z, p2.z);
	CU_ASSERT_EQUAL(p1.x, -1.0);
	CU_ASSERT_EQUAL(p1.y, 0.0);
	CU_ASSERT_EQUAL(p1.z, 0.0);

	ll = (POINT2D){0.0, 90.0};
	ll2cart(&ll, &p1);
	ll = (POINT2D){-123.45, 90.0};
	ll2cart(&ll, &p2);
	CU_ASSERT_EQUAL(p1.x, p2.x);
	CU_ASSERT_EQUAL(p1.y, p2.y);
	CU_ASSERT_EQUAL(p1.z, p2.z);
	CU_ASSERT_EQUAL(p1.x, 0.0);
	CU_ASSERT_EQUAL(p1.y, 0.0);
	CU_ASSERT_EQUAL(p1.z, 1.0);

	ll = (POINT2D){0.0, -90.0};
	ll2cart(&ll, &p1);
	ll = (POINT2D){180.0, -90.0};
	ll2cart(&ll, &p2);
	CU_ASSERT_EQUAL(p1.x, p2.x);
	CU_ASSERT_EQUAL(p1.y, p2.y);
	CU_ASSERT_EQUAL(p1.z, p2.z);
	CU_ASSERT_EQUAL(p1.x, 0.0);
	CU_ASSERT_EQUAL(p1.y, 0.0);
	CU_ASSERT_EQUAL(p1.z, -1.0);

	ll = (POINT2D){NAN, 0.0};
	ll2cart(&ll, &p1);
	CU_ASSERT_TRUE(isnan(p1.x) && isnan(p1.y));
	ll = (POINT2D){0.0, NAN};
	ll2cart(&ll, &p1);
	CU_ASSERT_TRUE(isnan(p1.x) && isnan(p1.z));

	/* NaN geography preserves non-finite gbox instead of clamping to [-1, 1] */
	{
		LWGEOM *nan_pt = lwgeom_from_wkt("POINT(NaN 0)", LW_PARSER_CHECK_NONE);
		GBOX nan_box;
		FLAGS_SET_GEODETIC(nan_pt->flags, 1);
		CU_ASSERT_EQUAL(lwgeom_calculate_gbox_geodetic(nan_pt, &nan_box), LW_SUCCESS);
		CU_ASSERT_FALSE(isfinite(nan_box.xmin) && isfinite(nan_box.xmax) &&
		                isfinite(nan_box.ymin) && isfinite(nan_box.ymax));
		lwgeom_free(nan_pt);
	}

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		LWGEOM *pt = lwgeom_from_wkt(cases[i].pt_wkt, LW_PARSER_CHECK_NONE);
		LWGEOM *poly = lwgeom_from_wkt(cases[i].poly_wkt, LW_PARSER_CHECK_NONE);
		GBOX pt_box, poly_box;

		CU_ASSERT_EQUAL(lwgeom_calculate_gbox_geodetic(pt, &pt_box), LW_SUCCESS);
		CU_ASSERT_EQUAL(lwgeom_calculate_gbox_geodetic(poly, &poly_box), LW_SUCCESS);
		CU_ASSERT_EQUAL(gbox_overlaps(&pt_box, &poly_box), cases[i].expected_overlap);

		gbox_float_round(&pt_box);
		gbox_float_round(&poly_box);
		CU_ASSERT_EQUAL(gbox_overlaps(&pt_box, &poly_box), cases[i].expected_overlap);

		lwgeom_free(pt);
		lwgeom_free(poly);
	}

	/* Verify lwgeom_covers_lwgeom_sphere consistency at antimeridian and poles */
	{
		struct {
			const char *poly_wkt;
			const char *pt_wkt;
			int expected_covers;
		} cov_cases[] = {
			{"POLYGON((140 -10,180 -10,180 10,140 10,140 -10))", "POINT(-180 0)", LW_TRUE},
			{"POLYGON((-180 -10,-140 -10,-140 10,-180 10,-180 -10))", "POINT(180 0)", LW_TRUE},
			{"POLYGON((90 80,90 90,100 80,90 80))", "POINT(0 90)", LW_TRUE},
			{"POLYGON((90 -80,90 -90,100 -80,90 -80))", "POINT(0 -90)", LW_TRUE},
			{"POLYGON((90 80,90 90,100 80,90 80))", "POINT(0 -90)", LW_FALSE},
		};
		for (i = 0; i < sizeof(cov_cases) / sizeof(cov_cases[0]); i++)
		{
			LWGEOM *poly = lwgeom_from_wkt(cov_cases[i].poly_wkt, LW_PARSER_CHECK_NONE);
			LWGEOM *pt = lwgeom_from_wkt(cov_cases[i].pt_wkt, LW_PARSER_CHECK_NONE);
			FLAGS_SET_GEODETIC(poly->flags, 1);
			FLAGS_SET_GEODETIC(pt->flags, 1);
			lwgeom_add_bbox(poly);
			lwgeom_add_bbox(pt);
			CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(poly, pt), cov_cases[i].expected_covers);
			lwgeom_free(poly);
			lwgeom_free(pt);
		}
	}

	/* Verify 2D geodetic gbox_float_round rounds zmin/zmax outward to float */
	{
		LWGEOM *pt = lwgeom_from_wkt("POINT(0 45)", LW_PARSER_CHECK_NONE);
		GBOX gbox;
		double orig_zmin, orig_zmax;

		CU_ASSERT_EQUAL(lwgeom_calculate_gbox_geodetic(pt, &gbox), LW_SUCCESS);
		CU_ASSERT_FALSE(FLAGS_GET_Z(gbox.flags));
		CU_ASSERT_TRUE(FLAGS_GET_GEODETIC(gbox.flags));
		orig_zmin = gbox.zmin;
		orig_zmax = gbox.zmax;
		gbox_float_round(&gbox);
		CU_ASSERT_TRUE(gbox.zmin <= orig_zmin);
		CU_ASSERT_TRUE(gbox.zmax >= orig_zmax);
		CU_ASSERT_EQUAL((double)(float)gbox.zmin, gbox.zmin);
		CU_ASSERT_EQUAL((double)(float)gbox.zmax, gbox.zmax);
		lwgeom_free(pt);
	}
}

/* G3: boxless polygon covers_lwgeom_sphere with polar, empty, multi-vertex, and antipodal controls */
static void
test_lwgeom_covers_sphere_boxless_controls(void)
{
	struct {
		const char *poly_wkt;
		const char *target_wkt;
		int expected;
	} cases[] = {
	    {"POLYGON((0 0,10 0,10 10,0 10,0 0))", "POINT(4 4)", LW_TRUE},
	    {"POLYGON((0 0,10 0,10 10,0 10,0 0))", "POINT(50 4)", LW_FALSE},
	    {"POLYGON((0 0,10 0,10 10,0 10,0 0))", "LINESTRING(1 1,2 2,3 3,4 4,5 5)", LW_TRUE},
	    {"POLYGON((0 0,10 0,10 10,0 10,0 0))", "LINESTRING(1 1,2 2,50 4)", LW_FALSE},
	    {"POLYGON((0 0,10 0,10 10,0 10,0 0))", "POLYGON((2 2,4 2,4 4,2 4,2 2))", LW_TRUE},
	    {"POLYGON((0 0,10 0,10 10,0 10,0 0))", "MULTIPOINT((1 1),(2 2),(5 5))", LW_TRUE},
	    /* Polar polygon */
	    {"POLYGON((0 80,120 80,-120 80,0 80))", "POINT(0 90)", LW_TRUE},
	    {"POLYGON((0 80,120 80,-120 80,0 80))", "POINT(0 -90)", LW_FALSE},
	    /* Empty controls */
	    {"POLYGON EMPTY", "POINT(0 0)", LW_FALSE},
	    {"POLYGON((0 0,10 0,10 10,0 10,0 0))", "GEOMETRYCOLLECTION(POINT EMPTY)", LW_FALSE},
	    {"POLYGON((0 0,10 0,10 10,0 10,0 0))", "MULTIPOINT EMPTY", LW_FALSE},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		LWGEOM *poly = lwgeom_from_wkt(cases[i].poly_wkt, LW_PARSER_CHECK_NONE);
		LWGEOM *target = lwgeom_from_wkt(cases[i].target_wkt, LW_PARSER_CHECK_NONE);

		CU_ASSERT_PTR_NOT_NULL_FATAL(poly);
		CU_ASSERT_PTR_NOT_NULL_FATAL(target);
		lwgeom_set_geodetic(poly, LW_TRUE);
		lwgeom_set_geodetic(target, LW_TRUE);
		lwgeom_drop_bbox(poly);
		lwgeom_drop_bbox(target);

		CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(poly, target), cases[i].expected);
		CU_ASSERT_PTR_NULL(poly->bbox);

		lwgeom_add_bbox(poly);
		lwgeom_add_bbox(target);
		CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(poly, target), cases[i].expected);

		lwgeom_free(poly);
		lwgeom_free(target);
	}

	/* Globe-spanning polygon (<= 1 hemisphere, CCW) exercises lwpoly_pt_outside_hack */
	{
		LWGEOM *poly = lwgeom_from_wkt("POLYGON((-120 -30,0 -30,120 -30,120 30,0 30,-120 30,-120 -30))",
		                               LW_PARSER_CHECK_NONE);
		LWGEOM *inside = lwgeom_from_wkt("POINT(0 0)", LW_PARSER_CHECK_NONE);
		LWGEOM *outside = lwgeom_from_wkt("POINT(180 0)", LW_PARSER_CHECK_NONE);
		CU_ASSERT_PTR_NOT_NULL_FATAL(poly);
		CU_ASSERT_PTR_NOT_NULL_FATAL(inside);
		CU_ASSERT_PTR_NOT_NULL_FATAL(outside);
		lwgeom_set_geodetic(poly, LW_TRUE);
		lwgeom_set_geodetic(inside, LW_TRUE);
		lwgeom_set_geodetic(outside, LW_TRUE);
		lwgeom_drop_bbox(poly);
		lwgeom_drop_bbox(inside);
		lwgeom_drop_bbox(outside);
		CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(poly, inside), LW_TRUE);
		CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(poly, outside), LW_FALSE);
		lwgeom_free(poly);
		lwgeom_free(inside);
		lwgeom_free(outside);
	}

	/* Antipodal edge check is preserved on boxless polygon and target */
	{
		LWGEOM *antipodal_poly = lwgeom_from_wkt("POLYGON((0 0,180 0,0 45,0 0))", LW_PARSER_CHECK_NONE);
		LWGEOM *pt = lwgeom_from_wkt("POINT(10 10)", LW_PARSER_CHECK_NONE);
		CU_ASSERT_PTR_NOT_NULL_FATAL(antipodal_poly);
		CU_ASSERT_PTR_NOT_NULL_FATAL(pt);
		lwgeom_set_geodetic(antipodal_poly, LW_TRUE);
		lwgeom_set_geodetic(pt, LW_TRUE);
		lwgeom_drop_bbox(antipodal_poly);
		lwgeom_drop_bbox(pt);

		cu_error_msg_reset();
		lwgeom_covers_lwgeom_sphere(antipodal_poly, pt);
		ASSERT_STRING_EQUAL(cu_error_msg, "edge_error_if_antipodal: Antipodal (180 degrees long) edge detected!");
		cu_error_msg_reset();

		lwgeom_free(antipodal_poly);
		lwgeom_free(pt);
	}
}

/* Brute-force sampling oracle preserved from pre-cleanup lwgeodetic.c for edge_calculate_gbox verification. */
static int
edge_calculate_gbox_slow(const GEOGRAPHIC_EDGE *e, GBOX *gbox)
{
	const int steps = 20000;
	double dx, dy, dz;
	double distance = sphere_distance(&(e->start), &(e->end));
	POINT3D pn, p, start, end;

	/* Edge is zero length, just return the naive box */
	if (FP_IS_ZERO(distance))
	{
		geog2cart(&(e->start), &start);
		geog2cart(&(e->end), &end);
		gbox_init_point3d(&start, gbox);
		gbox_merge_point3d(&end, gbox);
		return LW_SUCCESS;
	}

	/* Edge is antipodal (one point on each side of the globe),
	   set the box to contain the whole world and return */
	if (FP_EQUALS(distance, M_PI))
	{
		gbox->xmin = gbox->ymin = gbox->zmin = -1.0;
		gbox->xmax = gbox->ymax = gbox->zmax = 1.0;
		return LW_SUCCESS;
	}

	/* Walk along the chord between start and end incrementally,
	   normalizing at each step. */
	geog2cart(&(e->start), &start);
	geog2cart(&(e->end), &end);
	dx = (end.x - start.x) / steps;
	dy = (end.y - start.y) / steps;
	dz = (end.z - start.z) / steps;
	p = start;
	gbox->xmin = gbox->xmax = p.x;
	gbox->ymin = gbox->ymax = p.y;
	gbox->zmin = gbox->zmax = p.z;
	for (int i = 0; i < steps; i++)
	{
		p.x += dx;
		p.y += dy;
		p.z += dz;
		pn = p;
		normalize(&pn);
		gbox_merge_point3d(&pn, gbox);
	}
	return LW_SUCCESS;
}

static void
test_edge_calculate_gbox_oracle(void)
{
	struct {
		double lon1, lat1, lon2, lat2;
	} cases[] = {
	    /* Zero-length and short arcs */
	    {45.0, -30.0, 45.0, -30.0},
	    {10.0, 20.0, 10.001, 20.001},
	    {-122.4194, 37.7749, -122.4184, 37.7759},
	    /* Equator arcs */
	    {-40.0, 0.0, 50.0, 0.0},
	    {-60.0, 0.0, 60.0, 0.0},
	    {170.0, 0.0, -170.0, 0.0},
	    /* Antimeridian crossings */
	    {170.0, 25.0, -170.0, 35.0},
	    {175.0, -40.0, -172.0, -25.0},
	    /* Polar vertex and near-pole arcs */
	    {0.0, 80.0, 0.0, 90.0},
	    {-90.0, 80.0, 85.0, 80.0},
	    {-120.0, -75.0, 55.0, -75.0},
	    {15.0, -82.0, 15.0, -90.0},
	    /* Meridional and oblique cross-equator arcs */
	    {120.0, -50.0, 120.0, 70.0},
	    {-122.4, 37.8, 2.35, 48.86},
	    {-70.0, -35.0, 40.0, 55.0},
	    {-85.0, 10.0, 85.0, 20.0},
	};
	const double enclose_tol = 1e-12;
	const double tight_tol = 1e-6;

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		GEOGRAPHIC_EDGE e;
		POINT3D a1, a2;
		GBOX gbox_fast = {0};
		GBOX gbox_slow = {0};

		gbox_fast.flags = lwflags(0, 0, 1);
		gbox_slow.flags = lwflags(0, 0, 1);

		point_set(cases[i].lon1, cases[i].lat1, &(e.start));
		point_set(cases[i].lon2, cases[i].lat2, &(e.end));
		geog2cart(&(e.start), &a1);
		geog2cart(&(e.end), &a2);

		CU_ASSERT_EQUAL(edge_calculate_gbox(&a1, &a2, &gbox_fast), LW_SUCCESS);
		CU_ASSERT_EQUAL(edge_calculate_gbox_slow(&e, &gbox_slow), LW_SUCCESS);

		/* Analytical box must enclose every sampled arc point and remain tight to the oracle. */
		CU_ASSERT_TRUE(gbox_fast.xmin <= gbox_slow.xmin + enclose_tol);
		CU_ASSERT_TRUE(gbox_fast.xmax >= gbox_slow.xmax - enclose_tol);
		CU_ASSERT_TRUE(gbox_fast.ymin <= gbox_slow.ymin + enclose_tol);
		CU_ASSERT_TRUE(gbox_fast.ymax >= gbox_slow.ymax - enclose_tol);
		CU_ASSERT_TRUE(gbox_fast.zmin <= gbox_slow.zmin + enclose_tol);
		CU_ASSERT_TRUE(gbox_fast.zmax >= gbox_slow.zmax - enclose_tol);

		CU_ASSERT_DOUBLE_EQUAL(gbox_fast.xmin, gbox_slow.xmin, tight_tol);
		CU_ASSERT_DOUBLE_EQUAL(gbox_fast.xmax, gbox_slow.xmax, tight_tol);
		CU_ASSERT_DOUBLE_EQUAL(gbox_fast.ymin, gbox_slow.ymin, tight_tol);
		CU_ASSERT_DOUBLE_EQUAL(gbox_fast.ymax, gbox_slow.ymax, tight_tol);
		CU_ASSERT_DOUBLE_EQUAL(gbox_fast.zmin, gbox_slow.zmin, tight_tol);
		CU_ASSERT_DOUBLE_EQUAL(gbox_fast.zmax, gbox_slow.zmax, tight_tol);
	}
}

static void
test_lwgeom_remove_holes_spheroid(void)
{
	SPHEROID ellip, sph;
	LWGEOM *poly, *mp, *out, *exp;
	double hole_ellip, hole_sph, mid_thresh;

	spheroid_init(&ellip, WGS84_MAJOR_AXIS, WGS84_MINOR_AXIS);
	sph = ellip;
	sph.a = sph.b = sph.radius;
	sph.f = sph.e_sq = 0.0;

	/* Equatorial 1x1 deg hole: ellipsoidal area is ~1.2308e10 m^2, spherical ~1.2364e10 m^2 */
	poly = lwgeom_from_wkt("POLYGON((0 0,10 0,10 10,0 10,0 0),(2 2,3 2,3 3,2 3,2 2))", LW_PARSER_CHECK_NONE);
	LWGEOM *hole_only = lwgeom_from_wkt("POLYGON((2 2,3 2,3 3,2 3,2 2))", LW_PARSER_CHECK_NONE);
	hole_ellip = lwgeom_area_spheroid(hole_only, &ellip);
	hole_sph = lwgeom_area_spheroid(hole_only, &sph);
	lwgeom_free(hole_only);
	CU_ASSERT(hole_ellip < hole_sph);

	/* Threshold strictly between ellipsoidal and spherical hole areas */
	mid_thresh = 0.5 * (hole_ellip + hole_sph);
	out = lwgeom_remove_holes_spheroid(poly, mid_thresh, &ellip);
	exp = lwgeom_from_wkt("POLYGON((0 0,10 0,10 10,0 10,0 0))", LW_PARSER_CHECK_NONE);
	ASSERT_LWGEOM_EQUAL(out, exp);
	lwgeom_free(out);

	out = lwgeom_remove_holes_spheroid(poly, mid_thresh, &sph);
	ASSERT_LWGEOM_EQUAL(out, poly);
	lwgeom_free(out);
	lwgeom_free(exp);
	lwgeom_free(poly);

	/* Occupied-hole island in geodetic MultiPolygon removed when enclosing hole is removed */
	mp = lwgeom_from_wkt(
	    "MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0),(2 2,4 2,4 4,2 4,2 2)),((2.5 2.5,3.5 2.5,3.5 3.5,2.5 3.5,2.5 2.5)),((20 0,22 0,22 2,20 2,20 0)))",
	    LW_PARSER_CHECK_NONE);
	out = lwgeom_remove_holes_spheroid(mp, 1e11, &ellip);
	exp = lwgeom_from_wkt("MULTIPOLYGON(((0 0,10 0,10 10,0 10,0 0)),((20 0,22 0,22 2,20 2,20 0)))",
			      LW_PARSER_CHECK_NONE);
	ASSERT_LWGEOM_EQUAL(out, exp);
	lwgeom_free(out);
	lwgeom_free(exp);

	/* Threshold smaller than the hole retains both hole and island */
	out = lwgeom_remove_holes_spheroid(mp, 1e9, &ellip);
	ASSERT_LWGEOM_EQUAL(out, mp);
	lwgeom_free(out);

	/* NaN threshold error */
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwgeom_remove_holes_spheroid(mp, NAN, &ellip));
	ASSERT_STRING_EQUAL(cu_error_msg, "ST_RemoveHoles: area threshold must be finite or positive infinity");
	cu_error_msg_reset();

	lwgeom_free(mp);
}

static void
test_geography_wide_features(void)
{
	/* Wide 300-deg equatorial band (<= 1 hemisphere) in both CCW and CW order */
	const char *wide_eq[] = {
	    "POLYGON((-150 -5,0 -5,150 -5,150 5,0 5,-150 5,-150 -5))",
	    "POLYGON((-150 -5,-150 5,0 5,150 5,150 -5,0 -5,-150 -5))",
	};
	LWGEOM *pt_in = lwgeom_from_wkt("POINT(0 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *pt_pole = lwgeom_from_wkt("POINT(0 80)", LW_PARSER_CHECK_NONE);
	lwgeom_set_geodetic(pt_in, LW_TRUE);
	lwgeom_set_geodetic(pt_pole, LW_TRUE);

	for (size_t i = 0; i < sizeof(wide_eq) / sizeof(wide_eq[0]); i++)
	{
		LWGEOM *poly = lwgeom_from_wkt(wide_eq[i], LW_PARSER_CHECK_NONE);
		GBOX gbox = {0};
		POINT2D pt_out = {0};

		CU_ASSERT_PTR_NOT_NULL_FATAL(poly);
		lwgeom_set_geodetic(poly, LW_TRUE);
		CU_ASSERT_EQUAL(lwgeom_calculate_gbox_geodetic(poly, &gbox), LW_SUCCESS);
		CU_ASSERT(gbox.zmin > -0.5 && gbox.zmax < 0.5);
		CU_ASSERT_EQUAL(gbox_pt_outside(&gbox, &pt_out), LW_SUCCESS);

		CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(poly, pt_in), LW_TRUE);
		CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(poly, pt_pole), LW_FALSE);
		lwgeom_free(poly);
	}

	/* Wide 300-deg northern band does not falsely enclose the North Pole */
	{
		LWGEOM *north_band =
		    lwgeom_from_wkt("POLYGON((-150 10,0 10,150 10,150 20,0 20,-150 20,-150 10))", LW_PARSER_CHECK_NONE);
		LWGEOM *np = lwgeom_from_wkt("POINT(0 90)", LW_PARSER_CHECK_NONE);
		GBOX gbox = {0};
		lwgeom_set_geodetic(north_band, LW_TRUE);
		lwgeom_set_geodetic(np, LW_TRUE);
		CU_ASSERT_EQUAL(lwgeom_calculate_gbox_geodetic(north_band, &gbox), LW_SUCCESS);
		CU_ASSERT(gbox.zmin > 0.0 && gbox.zmax < 1.0);
		CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(north_band, np), LW_FALSE);
		lwgeom_free(north_band);
		lwgeom_free(np);
	}

	/* Duplicate leading vertex in globe-spanning polygon falls back to first real edge */
	{
		LWGEOM *poly = lwgeom_from_wkt(
		    "POLYGON((-120 -30,-120 -30,0 -30,120 -30,120 30,0 30,-120 30,-120 -30))", LW_PARSER_CHECK_NONE);
		POINT2D pt_out = {0};
		lwgeom_set_geodetic(poly, LW_TRUE);
		CU_ASSERT_EQUAL(lwpoly_pt_outside((LWPOLY *)poly, &pt_out), LW_SUCCESS);
		CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(poly, pt_in), LW_TRUE);
		lwgeom_free(poly);
	}



	/* Point on hole boundary is covered by polygon */
	{
		LWGEOM *donut = lwgeom_from_wkt(
		    "POLYGON((-10 -10,10 -10,10 10,-10 10,-10 -10),(-2 -2,2 -2,2 2,-2 2,-2 -2))",
		    LW_PARSER_CHECK_NONE);
		LWGEOM *pt_hole_edge = lwgeom_from_wkt("POINT(2 0)", LW_PARSER_CHECK_NONE);
		lwgeom_set_geodetic(donut, LW_TRUE);
		lwgeom_set_geodetic(pt_hole_edge, LW_TRUE);
		CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(donut, pt_hole_edge), LW_TRUE);
		lwgeom_free(donut);
		lwgeom_free(pt_hole_edge);
	}

	/* Exact antipodal stab line in ptarray_contains_point_sphere must not error */
	{
		LWGEOM *sq = lwgeom_from_wkt("POLYGON((-10 -10,10 -10,10 10,-10 10,-10 -10))", LW_PARSER_CHECK_NONE);
		POINT2D p_in = {0.0, 0.0};
		POINT2D p_anti = {180.0, 0.0};
		cu_error_msg_reset();
		CU_ASSERT_EQUAL(ptarray_contains_point_sphere(((LWPOLY *)sq)->rings[0], &p_anti, &p_in), LW_TRUE);
		ASSERT_STRING_EQUAL(cu_error_msg, "");
		lwgeom_free(sq);
	}

	/* Near-globe box missing x=-1 finds outside axis pole instead of failing on normalized corners */
	{
		GBOX near_globe = {.flags = lwflags(0, 0, 1),
				   .xmin = -0.99,
				   .xmax = 1.0,
				   .ymin = -1.0,
				   .ymax = 1.0,
				   .zmin = -1.0,
				   .zmax = 1.0};
		POINT2D pt_out = {0};
		POINT3D pt_3d;
		CU_ASSERT_EQUAL(gbox_pt_outside(&near_globe, &pt_out), LW_SUCCESS);
		ll2cart(&pt_out, &pt_3d);
		CU_ASSERT_EQUAL(gbox_contains_point3d(&near_globe, &pt_3d), LW_FALSE);
	}

	/* > half-hemisphere band (320x44 deg, ~0.78 hemispheres) in both CCW and CW order */
	{
		const char *wide_big[] = {
		    "POLYGON((-160 -22,-80 -22,0 -22,80 -22,160 -22,160 22,80 22,0 22,-80 22,-160 22,-160 -22))",
		    "POLYGON((-160 -22,-160 22,-80 22,0 22,80 22,160 22,160 -22,80 -22,0 -22,-80 -22,-160 -22))",
		};
		for (size_t i = 0; i < sizeof(wide_big) / sizeof(wide_big[0]); i++)
		{
			LWGEOM *poly = lwgeom_from_wkt(wide_big[i], LW_PARSER_CHECK_NONE);
			POINT2D pt_out = {0};
			lwgeom_set_geodetic(poly, LW_TRUE);
			CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(poly, pt_in), LW_TRUE);
			CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(poly, pt_pole), LW_FALSE);
			CU_ASSERT_EQUAL(lwgeom_pt_outside(poly, &pt_out), LW_SUCCESS);
			{
				LWPOINT *lwp = lwpoint_make2d(SRID_UNKNOWN, pt_out.x, pt_out.y);
				lwgeom_set_geodetic((LWGEOM *)lwp, LW_TRUE);
				CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(poly, (LWGEOM *)lwp), LW_FALSE);
				lwpoint_free(lwp);
			}
			lwgeom_free(poly);
		}
	}

	/* Valid disjoint 9-part MultiPolygon (full XYZ box) covers distributed MultiPoint; GC fallback */
	{
		LWGEOM *mp9 = lwgeom_from_wkt("MULTIPOLYGON("
					      "((-5 -5,5 -5,5 5,-5 5,-5 -5)),"
					      "((85 -5,95 -5,95 5,85 5,85 -5)),"
					      "((-95 -5,-85 -5,-85 5,-95 5,-95 -5)),"
					      "((175 -5,180 -5,180 5,175 5,175 -5)),"
					      "((-5 82,5 82,0 90,-5 82)),"
					      "((-5 -82,0 -90,5 -82,-5 -82)),"
					      "((40 -5,50 -5,50 5,40 5,40 -5)),"
					      "((-50 -5,-40 -5,-40 5,-50 5,-50 -5)),"
					      "((130 -5,140 -5,140 5,130 5,130 -5)))",
					      LW_PARSER_CHECK_NONE);
		LWGEOM *pts_all = lwgeom_from_wkt(
		    "MULTIPOINT((0 0),(90 0),(-90 0),(178 0),(0 85),(0 -85),(45 0),(-45 0),(135 0))",
		    LW_PARSER_CHECK_NONE);
		LWGEOM *pts_out = lwgeom_from_wkt("MULTIPOINT((0 0),(45 35))", LW_PARSER_CHECK_NONE);
		LWGEOM *gc_world = lwgeom_from_wkt("GEOMETRYCOLLECTION("
						   "POLYGON((-180 0,-90 0,0 0,0 90,-180 0)),"
						   "POLYGON((0 0,90 0,180 0,0 90,0 0)),"
						   "POLYGON((-180 0,0 -90,0 0,-90 0,-180 0)),"
						   "POLYGON((0 0,0 -90,180 0,90 0,0 0)))",
						   LW_PARSER_CHECK_NONE);
		POINT2D pt_out = {0};

		lwgeom_set_geodetic(mp9, LW_TRUE);
		lwgeom_set_geodetic(pts_all, LW_TRUE);
		lwgeom_set_geodetic(pts_out, LW_TRUE);
		lwgeom_set_geodetic(gc_world, LW_TRUE);

		CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(mp9, pts_all), LW_TRUE);
		CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(mp9, pts_out), LW_FALSE);
		CU_ASSERT_EQUAL(lwgeom_pt_outside(mp9, &pt_out), LW_SUCCESS);
		{
			LWPOINT *lwp = lwpoint_make2d(SRID_UNKNOWN, pt_out.x, pt_out.y);
			lwgeom_set_geodetic((LWGEOM *)lwp, LW_TRUE);
			CU_ASSERT_EQUAL(lwgeom_covers_lwgeom_sphere(mp9, (LWGEOM *)lwp), LW_FALSE);
			lwpoint_free(lwp);
		}
		CU_ASSERT_EQUAL(lwgeom_pt_outside(gc_world, &pt_out), LW_FAILURE);

		lwgeom_free(mp9);
		lwgeom_free(pts_all);
		lwgeom_free(pts_out);
		lwgeom_free(gc_world);
	}

	lwgeom_free(pt_in);
	lwgeom_free(pt_pole);
}

/*
** Used by test harness to register the tests in this file.
*/
void geodetic_suite_setup(void);
void
geodetic_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("geodetic", NULL, NULL);
	PG_ADD_TEST(suite, test_sphere_direction);
	PG_ADD_TEST(suite, test_sphere_project);
	PG_ADD_TEST(suite, test_lwgeom_area_sphere);
	PG_ADD_TEST(suite, test_gbox_from_spherical_coordinates);
	PG_ADD_TEST(suite, test_gserialized_get_gbox_geocentric);
	PG_ADD_TEST(suite, test_clairaut);
	PG_ADD_TEST(suite, test_edge_intersection);
	PG_ADD_TEST(suite, test_edge_intersects);
	PG_ADD_TEST(suite, test_edge_distance_to_point);
	PG_ADD_TEST(suite, test_short_arc_projection);
	PG_ADD_TEST(suite, test_edge_distance_to_edge);
	PG_ADD_TEST(suite, test_lwgeom_distance_sphere);
	PG_ADD_TEST(suite, test_lwgeom_check_geodetic);
	PG_ADD_TEST(suite, test_gserialized_from_lwgeom);
	PG_ADD_TEST(suite, test_spheroid_distance);
	PG_ADD_TEST(suite, test_spheroid_area);
	PG_ADD_TEST(suite, test_lwpoly_covers_point2d);
	PG_ADD_TEST(suite, test_gbox_utils);
	PG_ADD_TEST(suite, test_vector_angle);
	PG_ADD_TEST(suite, test_vector_rotate);
	PG_ADD_TEST(suite, test_lwgeom_segmentize_sphere);
	PG_ADD_TEST(suite, test_ptarray_contains_point_sphere);
	PG_ADD_TEST(suite, test_ptarray_contains_point_sphere_iowa);
	PG_ADD_TEST(suite, test_gbox_to_string_truncated);
	PG_ADD_TEST(suite, test_gbox_geocentric_get_gbox_cartesian);
	PG_ADD_TEST(suite, test_geography_substring);
	PG_ADD_TEST(suite, test_edge_intersects_antipodal_endpoints);
	PG_ADD_TEST(suite, test_edge_intersects_near_semicircle);
	PG_ADD_TEST(suite, test_edge_intersects_antimeridian_stabline);
	PG_ADD_TEST(suite, test_lwgeom_covers_sphere_empty_collection);
	PG_ADD_TEST(suite, test_simplify_geodetic_basic);
	PG_ADD_TEST(suite, test_simplify_geodetic_interrupt);
	PG_ADD_TEST(suite, test_antipodal_edge_errors);
	PG_ADD_TEST(suite, test_interpolate_ordinate_spheroid);
	PG_ADD_TEST(suite, test_gbox_geodetic_antimeridian_pole);
	PG_ADD_TEST(suite, test_polar_meridian_edge_distance);
	PG_ADD_TEST(suite, test_lwgeom_covers_sphere_boxless_controls);
	PG_ADD_TEST(suite, test_edge_calculate_gbox_oracle);
	PG_ADD_TEST(suite, test_lwgeom_remove_holes_spheroid);
	PG_ADD_TEST(suite, test_geography_wide_features);
}
