/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * Copyright (C) 2015 Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2009 Paul Ramsey <pramsey@cleverelephant.ca>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include "CUnit/Basic.h"

#include "liblwgeom_internal.h"
#include "cu_tester.h"
#include "measures.h"
#include "measures3d.h"
#include "lwtree.h"

static jmp_buf empty_compound_error_jmp;
static int expecting_empty_compound_error;

static void empty_compound_errorreporter(const char *fmt, va_list ap) __attribute__ ((format (printf, 1, 0)));

static void
empty_compound_errorreporter(const char *fmt, va_list ap)
{
	if (expecting_empty_compound_error)
		longjmp(empty_compound_error_jmp, 1);
	vsnprintf(cu_error_msg, MAX_CUNIT_ERROR_LENGTH, fmt, ap);
	cu_error_msg[MAX_CUNIT_ERROR_LENGTH] = '\0';
}

static void
test_calibration_segment_projection(void)
{
	const POINT4D a = {0, 0, 1, 0};
	const POINT4D b = {8, 0, 9, 16};
	const POINT4D anchor = {6, 2, 100, 30};
	POINT4D projected;
	double along;

	CU_ASSERT_EQUAL(lw_pt_seg_project_2d(&anchor, &a, &b, &projected, &along), 2);
	CU_ASSERT_EQUAL(along, 6);
	CU_ASSERT_EQUAL(projected.x, 6);
	CU_ASSERT_EQUAL(projected.y, 0);
	CU_ASSERT_EQUAL(projected.z, 7);
	CU_ASSERT_EQUAL(projected.m, 12);
	CU_ASSERT_EQUAL(lw_pt_seg_project_2d(&anchor, &b, &a, NULL, &along), 2);
	CU_ASSERT_EQUAL(along, 2);

	/* Oblique projection must be bit-identical under X/Y axis swap */
	{
		const POINT4D oa = {-4.0, 1e-14, 0, 0};
		const POINT4D ob = {3.5, -3.49999999999999, 0, 0};
		const POINT4D oq = {1.49999999999999, 1.5, 0, 0};
		const POINT4D oa_sw = {oa.y, oa.x, 0, 0};
		const POINT4D ob_sw = {ob.y, ob.x, 0, 0};
		const POINT4D oq_sw = {oq.y, oq.x, 0, 0};
		POINT4D p_xy, p_yx;
		double along_xy, along_yx, d_xy, d_yx;

		d_xy = lw_pt_seg_project_2d(&oq, &oa, &ob, &p_xy, &along_xy);
		d_yx = lw_pt_seg_project_2d(&oq_sw, &oa_sw, &ob_sw, &p_yx, &along_yx);
		CU_ASSERT_EQUAL(d_xy, d_yx);
		CU_ASSERT_EQUAL(along_xy, along_yx);
		CU_ASSERT_EQUAL(p_xy.x, p_yx.y);
		CU_ASSERT_EQUAL(p_xy.y, p_yx.x);
	}
}

static void
test_distance2d_sqr_pt_seg_collinear_fma(void)
{
	const POINT2D a = {7.0, 7.0};
	const POINT2D b = {1000000.0, 1000000.0};
	const POINT2D c = {999999.9999999997, 999999.9999999997};
	const POINT2D h0 = {-10.0, 0.75};
	const POINT2D h1 = {10.0, 0.75};
	const POINT2D hp = {-2.0, 0.0};
	const POINT2D oa = {1.0, 0.0};
	const POINT2D ob = {4.0, 1.0};
	const POINT2D oc = {2.0, 0.0};
	const POINT2D na = {2.2141336379662744e-52, -1.5150185813859174e-100};
	const POINT2D nb = {-6.0, -6.000000000000003};
	const POINT2D nc = {-6.0, -6.0};
	DISTPTS dl, dl_rev;

	CU_ASSERT_EQUAL(distance2d_sqr_pt_seg(&c, &a, &b), 0.0);
	CU_ASSERT_EQUAL(distance2d_sqr_pt_seg(&c, &b, &a), 0.0);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&c, &a, &b, &dl), LW_TRUE);
	CU_ASSERT_EQUAL(dl.distance, 0.0);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&hp, &h0, &h1, &dl), LW_TRUE);
	CU_ASSERT_EQUAL(dl.p1.x, -2.0);
	CU_ASSERT_EQUAL(dl.p1.y, 0.75);

	/*
	 * Verify oblique projection evaluates identically across FP contraction
	 * modes via explicit fma() from the nearer endpoint.
	 */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&oc, &oa, &ob, &dl), LW_TRUE);
	CU_ASSERT_EQUAL(dl.p1.x, fma(3.0 / 10.0, 3.0, 1.0));
	CU_ASSERT_EQUAL(dl.p1.y, fma(3.0 / 10.0, 1.0, 0.0));

	/* Near B (r > 0.5), projecting from B keeps tiny transverse offsets accurate. */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&nc, &na, &nb, &dl), LW_TRUE);
	CU_ASSERT(fabs(dl.p1.x - (-6.0)) <= 1e-14 && fabs(dl.p1.y - (-6.0)) <= 1e-14);
	lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&nc, &nb, &na, &dl_rev), LW_TRUE);
	CU_ASSERT(fabs(dl.p1.x - dl_rev.p1.x) <= 1e-14 && fabs(dl.p1.y - dl_rev.p1.y) <= 1e-14);
}

static void
test_distance2d_near_collinear_exact(void)
{
	/* Trac #5563: (0.2, 0.9) is 2.482534153247273e-17 off (2,0)-(0,1) in binary64. */
	const POINT2D a1 = {2.0, 0.0};
	const POINT2D b1 = {0.0, 1.0};
	const POINT2D c1 = {0.2, 0.9};
	const POINT2D d1 = {0.2, 2.0};
	/* GEOS #968: (0.9, 0.2) is 2.482534153247273e-17 off (1,0)-(0,2) in binary64. */
	const POINT2D a2 = {1.0, 0.0};
	const POINT2D b2 = {0.0, 2.0};
	const POINT2D c2 = {0.9, 0.2};
	/* TestOverlayPLPrec: exact det = -1, dist ~ 2.6243991974585954e-15. */
	const POINT2D a3 = {-123456789.0, -40.0};
	const POINT2D b3 = {381039468754763.0, 123456789.0};
	const POINT2D c3 = {0.0, 0.0};
	/* Extreme scales: no overflow, underflow, or false zero. */
	const POINT2D a4 = {0.0, 0.0};
	const POINT2D b4 = {1e200, 1e200};
	const POINT2D c4 = {1e200, 0.0};
	const POINT2D b5 = {1e-200, 1e-200};
	const POINT2D c5 = {1e-200, 0.0};
	/* >106-bit cancellation where 106-bit double-double fails by 2x and breaks symmetry. */
	const POINT2D a6 = {0x1p-120, 0x1p-120};
	const POINT2D b6 = {2.0, 2.0 + 0x1p-51};
	const POINT2D c6 = {1.0, 1.0 + 0x1p-52};
	/* 400-bit exponent gap where double-double rounds off 2^-400 to false zero. */
	const POINT2D a7 = {1.0, 1.0};
	const POINT2D b7 = {-0x1p-400, -0x1p-400};
	const POINT2D c7 = {0x1p-400, 3.0 * 0x1p-400};
	DISTPTS dl, dl_rev;

	double d2_fwd = distance2d_sqr_pt_seg(&c1, &a1, &b1);
	double d2_rev = distance2d_sqr_pt_seg(&c1, &b1, &a1);
	CU_ASSERT_TRUE(d2_fwd > 0.0);
	CU_ASSERT_EQUAL(d2_fwd, d2_rev);
	CU_ASSERT_DOUBLE_EQUAL(sqrt(d2_fwd), 2.482534153247273e-17, 1e-29);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&c1, &a1, &b1, &dl), LW_TRUE);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&c1, &b1, &a1, &dl_rev), LW_TRUE);
	CU_ASSERT_EQUAL(dl.distance, dl_rev.distance);
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 2.482534153247273e-17, 1e-29);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&c2, &a2, &b2, &dl), LW_TRUE);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&c2, &b2, &a2, &dl_rev), LW_TRUE);
	CU_ASSERT_EQUAL(dl.distance, dl_rev.distance);
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 2.482534153247273e-17, 1e-29);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&c3, &a3, &b3, &dl), LW_TRUE);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&c3, &b3, &a3, &dl_rev), LW_TRUE);
	CU_ASSERT_EQUAL(dl.distance, dl_rev.distance);
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 2.6243991974585954e-15, 1e-27);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
	CU_ASSERT_EQUAL(lw_dist2d_seg_seg(&a1, &b1, &c1, &d1, &dl), LW_TRUE);
	CU_ASSERT_EQUAL(lw_dist2d_seg_seg(&b1, &a1, &c1, &d1, &dl_rev), LW_TRUE);
	CU_ASSERT_EQUAL(dl.distance, dl_rev.distance);
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 2.482534153247273e-17, 1e-29);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	dl.distance = DBL_MAX;
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&c4, &a4, &b4, &dl), LW_TRUE);
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1e200 / sqrt(2.0), 1e186);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&c5, &a4, &b5, &dl), LW_TRUE);
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1e-200 / sqrt(2.0), 1e-213);

	{
		const POINT2D a5s = {0.0, 0.0};
		const POINT2D b5s = {1e-100, 1e-100};
		const POINT2D c5s = {1e-100, 0.0};
		CU_ASSERT_DOUBLE_EQUAL(distance2d_sqr_pt_seg(&c5s, &a5s, &b5s), 0.5e-200, 1e-213);
	}

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&c6, &a6, &b6, &dl), LW_TRUE);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&c6, &b6, &a6, &dl_rev), LW_TRUE);
	CU_ASSERT_EQUAL(dl.distance, dl_rev.distance);
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 5.9060314094446505e-53, 1e-65);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&c7, &a7, &b7, &dl), LW_TRUE);
	CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&c7, &b7, &a7, &dl_rev), LW_TRUE);
	CU_ASSERT_EQUAL(dl.distance, dl_rev.distance);
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 5.4766720075163e-121, 1e-133);

	/* Endpoint delegation at < 1e-154 and >= 1e150 without false underflow or overflow. */
	{
		const POINT2D p_u = {1e-200, 2e-200};
		const POINT2D a_u = {8.7e-313, 5.4e-315};
		const POINT2D b_u = {7.75e-304, 1.91e-307};
		const POINT2D p_o = {1e200, 0.0};
		const POINT2D a_o = {0.0, 0.0};
		const POINT2D b_o = {0.0, 1.0};

		lw_dist2d_distpts_init(&dl, DIST_MIN);
		CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&p_u, &a_u, &b_u, &dl), LW_TRUE);
		CU_ASSERT_DOUBLE_EQUAL(dl.distance, sqrt(5.0) * 1e-200, 1e-213);

		lw_dist2d_distpts_init(&dl, DIST_MIN);
		dl.distance = DBL_MAX;
		CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&p_o, &a_o, &b_o, &dl), LW_TRUE);
		CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1e200, 1e186);
	}

	/*
	 * ClusterFuzz 5522418737938432: fast-path s_top/r_top determinant cancellation across
	 * a 14-decade segment length ratio must fall back to exact bilinear signs and preserve symmetry.
	 */
	{
		const POINT2D cf_a = {-1e100, 0x1.020202020ffffp-509};
		const POINT2D cf_b = {0.0, -1e100};
		const POINT2D cf_c = {-0x1.b9c69cf540de2p+331, -0x1.1ede0f7aaf231p+330};
		const POINT2D cf_d = {-0x1.b9c69cf540e1fp+331, -0x1.1ede0f7aaf1b6p+330};
		DISTPTS dl0, dl1, dl2, dl3;

		lw_dist2d_distpts_init(&dl0, DIST_MIN);
		lw_dist2d_distpts_init(&dl1, DIST_MIN);
		lw_dist2d_distpts_init(&dl2, DIST_MIN);
		lw_dist2d_distpts_init(&dl3, DIST_MIN);
		CU_ASSERT_EQUAL(lw_dist2d_seg_seg(&cf_a, &cf_b, &cf_c, &cf_d, &dl0), LW_TRUE);
		CU_ASSERT_EQUAL(lw_dist2d_seg_seg(&cf_b, &cf_a, &cf_c, &cf_d, &dl1), LW_TRUE);
		CU_ASSERT_EQUAL(lw_dist2d_seg_seg(&cf_c, &cf_d, &cf_a, &cf_b, &dl2), LW_TRUE);
		CU_ASSERT_EQUAL(lw_dist2d_seg_seg(&cf_d, &cf_c, &cf_b, &cf_a, &dl3), LW_TRUE);
		CU_ASSERT_EQUAL(dl0.distance, dl1.distance);
		CU_ASSERT_EQUAL(dl0.distance, dl2.distance);
		CU_ASSERT_EQUAL(dl0.distance, dl3.distance);
		CU_ASSERT_DOUBLE_EQUAL(dl0.distance, 3.2099680188259887e-154, 1e-165);
	}

	/*
	 * Trac #5563 comment 10: disjoint collinear edges must not hit 0/0 false intersection.
	 */
	{
		const POINT2D ca = {2.0, 0.0};
		const POINT2D cb = {1.1, 0.6};
		const POINT2D cc = {0.5, 1.0};
		const POINT2D cd = {0.2, 1.2};
		lw_dist2d_distpts_init(&dl, DIST_MIN);
		CU_ASSERT_EQUAL(lw_dist2d_seg_seg(&ca, &cb, &cc, &cd, &dl), LW_TRUE);
		CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.7211102550927979, 1e-12);
	}

	/*
	 * Exact intersection witness point when rounded r_bot == 0.0.
	 */
	{
		const POINT2D ia = {-1.0, -1.0};
		const POINT2D ib = {1.0, 1.0};
		const POINT2D ic = {-0.35, -0.3499999999999999};
		const POINT2D id = {0.7, 0.6999999999999998};
		lw_dist2d_distpts_init(&dl, DIST_MIN);
		lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
		CU_ASSERT_EQUAL(lw_dist2d_seg_seg(&ia, &ib, &ic, &id, &dl), LW_TRUE);
		CU_ASSERT_EQUAL(lw_dist2d_seg_seg(&ib, &ia, &ic, &id, &dl_rev), LW_TRUE);
		CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.0, 0.0);
		CU_ASSERT_DOUBLE_EQUAL(dl_rev.distance, 0.0, 0.0);
		CU_ASSERT_DOUBLE_EQUAL(dl.p1.x, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl.p1.y, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl_rev.p1.x, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl_rev.p1.y, 0.0, 1e-12);
	}

	/*
	 * Crossing witness refinement prevents FMA amplification of rounded t/s1.
	 */
	{
		const POINT2D wa = {-64.0, 64.0};
		const POINT2D wb = {72057594037927872.0, -72057594037927872.0};
		const POINT2D wc = {-18014398509481984.0, -18014398509481984.0};
		const POINT2D wd = {36028797018963968.0, 36028797018963968.0};
		lw_dist2d_distpts_init(&dl, DIST_MIN);
		lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
		CU_ASSERT_EQUAL(lw_dist2d_seg_seg(&wa, &wb, &wc, &wd, &dl), LW_TRUE);
		CU_ASSERT_EQUAL(lw_dist2d_seg_seg(&wb, &wa, &wd, &wc, &dl_rev), LW_TRUE);
		CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.0, 0.0);
		CU_ASSERT_DOUBLE_EQUAL(dl_rev.distance, 0.0, 0.0);
		CU_ASSERT_DOUBLE_EQUAL(dl.p1.x, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl.p1.y, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl_rev.p1.x, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl_rev.p1.y, 0.0, 1e-12);
	}

	/*
	 * Reversal-invariant projection near B prevents t_near = 1.0 - r cancellation.
	 */
	{
		const POINT2D ra = {0.0, 0.0};
		const POINT2D rb = {11258999068426240.0, 11258999068426240.0};
		const POINT2D rc = {23648.0, 23645.0};
		lw_dist2d_distpts_init(&dl, DIST_MIN);
		lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
		CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&rc, &ra, &rb, &dl), LW_TRUE);
		CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&rc, &rb, &ra, &dl_rev), LW_TRUE);
		CU_ASSERT_EQUAL(dl.distance, dl_rev.distance);
		CU_ASSERT_EQUAL(dl.p1.x, dl_rev.p1.x);
		CU_ASSERT_EQUAL(dl.p1.y, dl_rev.p1.y);
		CU_ASSERT_DOUBLE_EQUAL(dl.p1.x, 23646.5, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(dl.p1.y, 23646.5, 1e-9);
	}

	/*
	 * Symmetric witness point projection on a large diagonal segment.
	 */
	{
		const POINT2D la = {-4503599627370496.0, -4503599627370496.0};
		const POINT2D lb = {9007199254740992.0, 9007199254740992.0};
		const POINT2D lc = {4.0, -4.0};
		lw_dist2d_distpts_init(&dl, DIST_MIN);
		lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
		CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&lc, &la, &lb, &dl), LW_TRUE);
		CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&lc, &lb, &la, &dl_rev), LW_TRUE);
		CU_ASSERT_EQUAL(dl.p1.x, dl_rev.p1.x);
		CU_ASSERT_EQUAL(dl.p1.y, dl_rev.p1.y);
		CU_ASSERT_DOUBLE_EQUAL(dl.p1.x, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl.p1.y, 0.0, 1e-12);
	}

	/*
	 * Translated large diagonal projections remain accurate and symmetric.
	 */
	{
		const POINT2D offsets[2] = {{0.0, 17592186044416.0}, {2e12, 2e12}};
		for (int i = 0; i < 2; i++)
		{
			const POINT2D la = {-4503599627370496.0 + offsets[i].x, -4503599627370496.0 + offsets[i].y};
			const POINT2D lb = {9007199254740992.0 + offsets[i].x, 9007199254740992.0 + offsets[i].y};
			const POINT2D lc = {4.0 + offsets[i].x, -4.0 + offsets[i].y};
			lw_dist2d_distpts_init(&dl, DIST_MIN);
			lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
			CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&lc, &la, &lb, &dl), LW_TRUE);
			CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&lc, &lb, &la, &dl_rev), LW_TRUE);
			CU_ASSERT_EQUAL(dl.p1.x, dl_rev.p1.x);
			CU_ASSERT_EQUAL(dl.p1.y, dl_rev.p1.y);
			CU_ASSERT_DOUBLE_EQUAL(dl.p1.x, offsets[i].x, 1e-9);
			CU_ASSERT_DOUBLE_EQUAL(dl.p1.y, offsets[i].y, 1e-9);
		}
	}

	/*
	 * Near-endpoint huge-distance projection stays interior (not clamped to A).
	 */
	{
		const POINT2D na = {-15.0, -16.0};
		const POINT2D nb = {ldexp(15.0, 69), ldexp(16.0, 69)};
		const POINT2D nc = {ldexp(464.0, 49), ldexp(-435.0, 49)};
		lw_dist2d_distpts_init(&dl, DIST_MIN);
		lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
		CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&nc, &na, &nb, &dl), LW_TRUE);
		CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&nc, &nb, &na, &dl_rev), LW_TRUE);
		CU_ASSERT_DOUBLE_EQUAL(dl.p1.x, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl.p1.y, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl_rev.p1.x, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl_rev.p1.y, 0.0, 1e-12);
	}

	/*
	 * Extreme-overflow segment projection stays finite and accurate.
	 */
	{
		const POINT2D oa = {-1.5e308, -1.5e308};
		const POINT2D ob = {1.5e308, 1.5e308};
		const POINT2D oc = {1.0, -1.0};
		lw_dist2d_distpts_init(&dl, DIST_MIN);
		lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
		CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&oc, &oa, &ob, &dl), LW_TRUE);
		CU_ASSERT_EQUAL(lw_dist2d_pt_seg(&oc, &ob, &oa, &dl_rev), LW_TRUE);
		CU_ASSERT_DOUBLE_EQUAL(dl.distance, sqrt(2.0), 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl_rev.distance, sqrt(2.0), 1e-12);
		CU_ASSERT_TRUE(isfinite(dl.p1.x) && isfinite(dl.p1.y));
		CU_ASSERT_TRUE(isfinite(dl_rev.p1.x) && isfinite(dl_rev.p1.y));
		CU_ASSERT_DOUBLE_EQUAL(dl.p1.x, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl.p1.y, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl_rev.p1.x, 0.0, 1e-12);
		CU_ASSERT_DOUBLE_EQUAL(dl_rev.p1.y, 0.0, 1e-12);
	}

	/*
	 * Cancelled nonzero-r_bot, huge-vs-short, and overflowing crossings.
	 */
	{
		const struct {
			POINT2D a, b, c, d, expect;
		} cases[] = {
		    {{-1.0, -1.0}, {1.0, 1.0}, {0.25, 0.24999999999999997}, {-0.25, -0.24999999999999997}, {0.0, 0.0}},
		    {{2.0, 2.0}, {0.0, 0.0}, {0.13, 0.13000000000000003}, {0.14, 0.13999999999999999}, {0.135, 0.135}},
		    {{-ldexp(1.0, 56), -ldexp(1.0, 56)},
		     {ldexp(1.0, 57), ldexp(1.0, 57)},
		     {-0.021, -0.020999999999999998},
		     {0.042, 0.041999999999999996},
		     {0.0, 0.0}},
		    {{-1e308, 0.0}, {1e308, 0.0}, {0.0, -1.0}, {0.0, 1.0}, {0.0, 0.0}},
		};
		for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
		{
			lw_dist2d_distpts_init(&dl, DIST_MIN);
			lw_dist2d_distpts_init(&dl_rev, DIST_MIN);
			CU_ASSERT_EQUAL(lw_dist2d_seg_seg(&cases[i].a, &cases[i].b, &cases[i].c, &cases[i].d, &dl),
					LW_TRUE);
			CU_ASSERT_EQUAL(lw_dist2d_seg_seg(&cases[i].b, &cases[i].a, &cases[i].d, &cases[i].c, &dl_rev),
					LW_TRUE);
			CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.0, 0.0);
			CU_ASSERT_DOUBLE_EQUAL(dl_rev.distance, 0.0, 0.0);
			CU_ASSERT_TRUE(isfinite(dl.p1.x) && isfinite(dl.p1.y));
			CU_ASSERT_TRUE(isfinite(dl_rev.p1.x) && isfinite(dl_rev.p1.y));
			CU_ASSERT_DOUBLE_EQUAL(dl.p1.x, cases[i].expect.x, 1e-12);
			CU_ASSERT_DOUBLE_EQUAL(dl.p1.y, cases[i].expect.y, 1e-12);
			CU_ASSERT_DOUBLE_EQUAL(dl_rev.p1.x, cases[i].expect.x, 1e-12);
			CU_ASSERT_DOUBLE_EQUAL(dl_rev.p1.y, cases[i].expect.y, 1e-12);
		}
	}
}

static void
test_lwgeom_contains_point_error_is_not_boundary(void)
{
	POINT2D point = {1, 0};
	LWGEOM *line = lwgeom_from_text("LINESTRING(0 0,2 0,2 2,0 2,0 0)");

	CU_ASSERT_PTR_NOT_NULL_FATAL(line);
	CU_ASSERT_EQUAL(lwgeom_contains_point(line, &point), LW_BOUNDARY);
	lwgeom_free(line);

	LWGEOM *unsupported = lwgeom_from_text("POINT(1 0)");
	CU_ASSERT_PTR_NOT_NULL_FATAL(unsupported);
	cu_error_msg_reset();
	CU_ASSERT_EQUAL(lwgeom_contains_point(unsupported, &point), LW_OUTSIDE);
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "lwgeom_contains_point: Point containment failed");
	cu_error_msg_reset();
	lwgeom_free(unsupported);
}

#define DIST2DTEST(str1, str2, res, accepted_error) \
	do_test_mindistance_tolerance(str1, str2, res, __LINE__, lwgeom_mindistance2d_tolerance, accepted_error);\
	do_test_mindistance_tolerance(str2, str1, res, __LINE__, lwgeom_mindistance2d_tolerance, accepted_error)
#define DIST3DTEST(str1, str2, res, accepted_error) \
	do_test_mindistance_tolerance(str1, str2, res, __LINE__, lwgeom_mindistance3d_tolerance, accepted_error);\
	do_test_mindistance_tolerance(str2, str1, res, __LINE__, lwgeom_mindistance3d_tolerance, accepted_error)

static void
do_test_mindistance_tolerance(char *in1,
			      char *in2,
			      double expected_res,
			      int line,
			      double (*distancef)(const LWGEOM *, const LWGEOM *, double),
				  double accepted_error)
{
	LWGEOM *lw1;
	LWGEOM *lw2;
	double distance;
	char *msg1 = "test_mindistance2d_tolerance failed (got %g expected %g) at line %d\n";
	char *msg2 = "\n\ndo_test_mindistance2d_tolerance: NULL lwgeom generated from WKT\n  %s\n\n";

	lw1 = lwgeom_from_wkt(in1, LW_PARSER_CHECK_NONE);
	lw2 = lwgeom_from_wkt(in2, LW_PARSER_CHECK_NONE);

	if ( ! lw1 )
	{
		printf(msg2, in1);
		exit(1);
	}
	if ( ! lw2 )
	{
		printf(msg2, in2);
		exit(1);
	}

	FLAGS_SET_SOLID(lw1->flags, 1);
	FLAGS_SET_SOLID(lw2->flags, 1);

	distance = distancef(lw1, lw2, 0.0);
	lwgeom_free(lw1);
	lwgeom_free(lw2);
	if ( fabs(distance - expected_res) > accepted_error )
	{
		printf(msg1, distance, expected_res, line);
		CU_FAIL();
	}
	else
	{
		CU_PASS();
	}

}

static void test_mindistance2d_tolerance(void)
{
	double default_accepted_error = 0.00001;
	double zero_accepted_error = 0.0;


	/*
	* CurvePolygon and Point, #5989
	*/
	DIST2DTEST(
		"CURVEPOLYGON(COMPOUNDCURVE((129296 142584,94722 100435,91618 97138,57306 60686,26874 28357,13059 34228,14572 65506,14593 65948,14616 66389),CIRCULARSTRING(14616 66389,17955 101124,24417 135415,24655 136418,24895 137421),(24895 137421,25472 139809,19354 141285,0 0,148000 142000,129296 142584)))",
		"POINT(19925 112376)",
		199.655, 0.001);

	/*
	** Simple case.
	*/
	DIST2DTEST("POINT(0 0)", "MULTIPOINT(0 1.5,0 2,0 2.5)", 1.5, default_accepted_error);

	/*
	** Point vs Geometry Collection.
	*/
	DIST2DTEST("POINT(0 0)", "GEOMETRYCOLLECTION(POINT(3 4))", 5.0, default_accepted_error);

	/*
	** Point vs Geometry Collection Collection.
	*/
	DIST2DTEST("POINT(0 0)", "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(POINT(3 4)))", 5.0, default_accepted_error);

	/*
	** Point vs Geometry Collection Collection Collection.
	*/
	DIST2DTEST("POINT(0 0)", "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(POINT(3 4))))", 5.0, default_accepted_error);

	/*
	** Point vs Geometry Collection Collection Collection Multipoint.
	*/
	DIST2DTEST("POINT(0 0)", "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(MULTIPOINT(3 4))))", 5.0, default_accepted_error);

	/*
	** Geometry Collection vs Geometry Collection
	*/
	DIST2DTEST("GEOMETRYCOLLECTION(POINT(0 0))", "GEOMETRYCOLLECTION(POINT(3 4))", 5.0, default_accepted_error);

	/*
	** Geometry Collection Collection vs Geometry Collection Collection
	*/
	DIST2DTEST("GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(POINT(0 0)))", "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(POINT(3 4)))", 5.0, default_accepted_error);

	/*
	** Geometry Collection Collection Multipoint vs Geometry Collection Collection Multipoint
	*/
	DIST2DTEST("GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(MULTIPOINT(0 0)))", "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(MULTIPOINT(3 4)))", 5.0, default_accepted_error);

	/*
	** Linestring vs its start point
	*/
	DIST2DTEST("LINESTRING(-2 0, -0.2 0)", "POINT(-2 0)", 0, zero_accepted_error);

	/*
	** Linestring vs its end point
	*/
	DIST2DTEST("LINESTRING(-0.2 0, -2 0)", "POINT(-2 0)", 0, zero_accepted_error);

	/*
	** Linestring vs its start point (tricky number, see #1459)
	*/
	DIST2DTEST("LINESTRING(-1e-8 0, -0.2 0)", "POINT(-1e-8 0)", 0, zero_accepted_error);

	/*
	** Linestring vs its end point (tricky number, see #1459)
	*/
	DIST2DTEST("LINESTRING(-0.2 0, -1e-8 0)", "POINT(-1e-8 0)", 0, zero_accepted_error);

	/*
	* Circular string and point
	*/
	DIST2DTEST("CIRCULARSTRING(-1 0, 0 1, 1 0)", "POINT(0 0)", 1, default_accepted_error);
	DIST2DTEST("CIRCULARSTRING(-3 0, -2 0, -1 0, 0 1, 1 0)", "POINT(0 0)", 1, default_accepted_error);

	/*
	* Circular string and Circular string
	*/
	DIST2DTEST("CIRCULARSTRING(-1 0, 0 1, 1 0)", "CIRCULARSTRING(0 0, 1 -1, 2 0)", 1, default_accepted_error);

	/*
	* CurvePolygon and Point
	*/
	static char *cs1 = "CURVEPOLYGON(COMPOUNDCURVE(CIRCULARSTRING(1 6, 6 1, 9 7),(9 7, 3 13, 1 6)),COMPOUNDCURVE((3 6, 5 4, 7 4, 7 6),CIRCULARSTRING(7 6,5 8,3 6)))";
	DIST2DTEST(cs1, "POINT(3 14)", 1, default_accepted_error);
	DIST2DTEST(cs1, "POINT(3 8)", 0, default_accepted_error);
	DIST2DTEST(cs1, "POINT(6 5)", 1, default_accepted_error);
	DIST2DTEST(cs1, "POINT(6 4)", 0, default_accepted_error);

	/*
	* CurvePolygon and Linestring
	*/
	DIST2DTEST(cs1, "LINESTRING(0 0, 50 0)", 0.917484, default_accepted_error);
	DIST2DTEST(cs1, "LINESTRING(6 0, 10 7)", 0, default_accepted_error);
	DIST2DTEST(cs1, "LINESTRING(4 4, 4 8)", 0, default_accepted_error);
	DIST2DTEST(cs1, "LINESTRING(4 7, 5 6, 6 7)", 0.585786, default_accepted_error);
	DIST2DTEST(cs1, "LINESTRING(10 0, 10 2, 10 0)", 1.52913, default_accepted_error);

	/*
	* CurvePolygon and Polygon
	*/
	DIST2DTEST(cs1, "POLYGON((10 4, 10 8, 13 8, 13 4, 10 4))", 0.58415, default_accepted_error);
	DIST2DTEST(cs1, "POLYGON((9 4, 9 8, 12 8, 12 4, 9 4))", 0, default_accepted_error);
	DIST2DTEST(cs1, "POLYGON((1 4, 1 8, 4 8, 4 4, 1 4))", 0, default_accepted_error);

	/*
	* CurvePolygon and CurvePolygon
	*/
	DIST2DTEST(cs1, "CURVEPOLYGON(CIRCULARSTRING(-1 4, 0 5, 1 4, 0 3, -1 4))", 0.0475666, default_accepted_error);
	DIST2DTEST(cs1, "CURVEPOLYGON(CIRCULARSTRING(1 4, 2 5, 3 4, 2 3, 1 4))", 0.0, default_accepted_error);

	/*
	* MultiSurface and CurvePolygon
	*/
	static char *cs2 = "MULTISURFACE(POLYGON((0 0,0 4,4 4,4 0,0 0)),CURVEPOLYGON(CIRCULARSTRING(8 2,10 4,12 2,10 0,8 2)))";
	DIST2DTEST(cs2, "CURVEPOLYGON(CIRCULARSTRING(5 2,6 3,7 2,6 1,5 2))", 1, default_accepted_error);
	DIST2DTEST(cs2, "CURVEPOLYGON(CIRCULARSTRING(4 2,5 3,6 2,5 1,4 2))", 0, default_accepted_error);
	DIST2DTEST(cs2, "CURVEPOLYGON(CIRCULARSTRING(5 3,6 2,5 1,4 2,5 3))", 0, default_accepted_error);
	DIST2DTEST(cs2, "CURVEPOLYGON(CIRCULARSTRING(4.5 3,5.5 2,4.5 1,3.5 2,4.5 3))", 0, default_accepted_error);
	DIST2DTEST(cs2, "CURVEPOLYGON(CIRCULARSTRING(5.5 3,6.5 2,5.5 1,4.5 2,5.5 3))", 0.5, default_accepted_error);
	DIST2DTEST(cs2, "CURVEPOLYGON(CIRCULARSTRING(10 3,11 2,10 1,9 2,10 3))", 0, default_accepted_error);
	DIST2DTEST(cs2, "CURVEPOLYGON(CIRCULARSTRING(2 3,3 2,2 1,1 2,2 3))", 0, default_accepted_error);
	DIST2DTEST(cs2, "CURVEPOLYGON(CIRCULARSTRING(5 7,6 8,7 7,6 6,5 7))", 2.60555, default_accepted_error);

	/*
	* MultiCurve and Linestring
	*/
	DIST2DTEST("LINESTRING(0.5 1,0.5 3)", "MULTICURVE(CIRCULARSTRING(2 3,3 2,2 1,1 2,2 3),(0 0, 0 5))", 0.5, default_accepted_error);

	/*
	** "Fast path" case
	*/
	DIST2DTEST("LINESTRING(10 0,11 1,12 2,13 3,14 4,15 5,16 6)",
		"LINESTRING(1 1.5,2 3,3 4.5,4 6,5 7.5,6 9)",
		8.3205, default_accepted_error);

	/*
	** Ticket 4326
	*/
	DIST2DTEST(
		"CURVEPOLYGON(CIRCULARSTRING(7874821 8715927,8907663 8715927,8844683 7750316,7937800 7750316,7874821 8715927))",
		"POINT(5433865 8243495)", 2271704.2698450615, default_accepted_error);

	/* Ticket 5989 */
	DIST2DTEST(
		"CURVEPOLYGON(COMPOUNDCURVE(CIRCULARSTRING(0 0, -1 5, 0 10), (0 10, -10 10, -10 0, 0 0)))",
		"POINT(-0.5 5)", 0.5, default_accepted_error);

	/* Ticket 5989 reopened: multi-arc COMPOUNDCURVE with large Finnish coordinates */
	DIST2DTEST(
		"MULTISURFACE(CURVEPOLYGON(COMPOUNDCURVE(CIRCULARSTRING(25493681.3085 6678739.6419,25493637.8256 6678776.2541,25493599.9716 6678818.6604),(25493599.9716 6678818.6604,25493583.8816 6678839.494,25493590.9591 6678844.9594,25493566.9698 6678851.9051,25493526.5793 6678861.0985,25493487.3853 6678868.2546,25493447.392 6678871.7846,25493429.5033 6678876.6846,25493435.0147 6678857.4594,25493454.9254 6678821.6192,25493452.4867 6678816.1292,25493402.3226 6678828.2153,25493354.7526 6678837.8291,25493349.0217 6678838.9873,25493310.914 6678843.6926,25493306.3784 6678859.9295,25493294.1011 6678858.7864,25493169.9028 6678847.2212,25493127.549 6678843.2773,25493057.8888 6678834.6763,25493017.4547 6678826.7261,25492928.2395 6678821.5524,25492909.1067 6678795.0681,25492946.9544 6678794.8193,25492967.1292 6678794.6866,25493010.8878 6678795.9163,25493111.5564 6678804.3109,25493113.4069 6678799.5694,25493134.2375 6678806.0729),CIRCULARSTRING(25493134.2375 6678806.0729,25493223.038 6678812.0533,25493311.4919 6678802.1948,25493317.3589 6678800.9679,25493323.2107 6678799.6707),(25493323.2107 6678799.6707,25493362.6615 6678792.3924,25493364.6948 6678785.173,25493375.0512 6678781.6008,25493404.9736 6678771.2798),CIRCULARSTRING(25493404.9736 6678771.2798,25493486.8049 6678737.6728,25493566.8862 6678700.0859),(25493566.8862 6678700.0859,25493574.903 6678714.0761,25493600.2214 6678702.8803,25493654.1114 6678670.2493,25493669.7219 6678659.2147,25493677.0288 6678653.353,25493684.6468 6678648.4119,25493724.0447 6678623.7638,25493800.1925 6678583.5847,25493805.6261 6678586.1292,25493811.9258 6678582.3016,25493812.8413 6678583.0522,25493846.581 6678558.6541,25493884.2653 6678531.6272,25493900.9168 6678580.1258,25493830.7852 6678630.9518,25493789.0848 6678661.2736,25493746.1612 6678692.485,25493686.5413 6678735.8369,25493681.3085 6678739.6419))))",
		"POLYGON ((25492929.752797972 6678919.124091367,25493008.675235115 6678876.783133076,25493098.02917443 6678854.33589699,25493139.669701554 6678977.913508233,25493122.946292613 6679011.427315322,25493050.53388224 6679068.791126598,25493140.33593199 6679140.958135231,25492931.688606273 6679401.2946243705,25492799.289171 6679295.949040241,25492651.5177725 6679115.144800108,25492929.752797972 6678919.124091367))",
		14.5, 1.0);
}

static void
assert_line_endpoints(LWGEOM *line, double x1, double y1, double x2, double y2)
{
	LWLINE *lwline;
	POINT2D p1, p2;

	CU_ASSERT_PTR_NOT_NULL_FATAL(line);
	CU_ASSERT_EQUAL_FATAL(line->type, LINETYPE);
	lwline = lwgeom_as_lwline(line);
	CU_ASSERT_EQUAL_FATAL(lwline->points->npoints, 2);
	getPoint2d_p(lwline->points, 0, &p1);
	getPoint2d_p(lwline->points, 1, &p2);
	CU_ASSERT_DOUBLE_EQUAL(p1.x, x1, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(p1.y, y1, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(p2.x, x2, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(p2.y, y2, 1e-12);
	lwgeom_free(line);
}

static void
test_lw_dist2d_tri_poly(void)
{
	LWGEOM *tri = lwgeom_from_text("TRIANGLE((0 0,10 0,0 10,0 0))");
	LWGEOM *sq = lwgeom_from_text("POLYGON((8 8,9 8,9 9,8 9,8 8))");
	LWGEOM *tri_hole = lwgeom_from_text("TRIANGLE((3 2,5 3,4 5,3 2))");
	LWGEOM *poly_hole = lwgeom_from_text("POLYGON((-5 -5,15 -5,15 15,-5 15,-5 -5),(0 0,10 0,10 10,0 10,0 0))");
	LWGEOM *inner_sq = lwgeom_from_text("POLYGON((1 1,2 1,2 2,1 2,1 1))");
	LWGEOM *inner_tri = lwgeom_from_text("TRIANGLE((1 1,2 1,1 2,1 1))");
	LWGEOM *outer_sq = lwgeom_from_text("POLYGON((0 0,10 0,10 10,0 10,0 0))");
	LWGEOM *curvepoly = lwgeom_from_text("CURVEPOLYGON((1 1,2 1,2 2,1 2,1 1))");
	DISTPTS dl;
	double expected = 3.0 * sqrt(2.0);

	CU_ASSERT_PTR_NOT_NULL_FATAL(tri);
	CU_ASSERT_PTR_NOT_NULL_FATAL(sq);
	CU_ASSERT_PTR_NOT_NULL_FATAL(tri_hole);
	CU_ASSERT_PTR_NOT_NULL_FATAL(poly_hole);
	CU_ASSERT_PTR_NOT_NULL_FATAL(inner_sq);
	CU_ASSERT_PTR_NOT_NULL_FATAL(inner_tri);
	CU_ASSERT_PTR_NOT_NULL_FATAL(outer_sq);
	CU_ASSERT_PTR_NOT_NULL_FATAL(curvepoly);

	/* Disjoint triangle and square: both orders and endpoint direction */
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d_tolerance(tri, sq, 0.0), expected, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d_tolerance(sq, tri, 0.0), expected, 1e-12);
	assert_line_endpoints(lwgeom_closest_line(tri, sq), 5.0, 5.0, 8.0, 8.0);
	assert_line_endpoints(lwgeom_closest_line(sq, tri), 8.0, 8.0, 5.0, 5.0);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_maxdistance2d(tri, sq), hypot(9.0, 9.0), 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_maxdistance2d(sq, tri), hypot(9.0, 9.0), 1e-12);

	/* Direct C entry point preserves dl->twisted and does not free borrowed ring */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	dl.twisted = 1;
	CU_ASSERT_EQUAL(lw_dist2d_tri_poly(lwgeom_as_lwtriangle(tri), lwgeom_as_lwpoly(sq), &dl), LW_TRUE);
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, expected, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(dl.p1.x, 5.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(dl.p1.y, 5.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(dl.p2.x, 8.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(dl.p2.y, 8.0, 1e-12);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	dl.twisted = -1;
	CU_ASSERT_EQUAL(lw_dist2d_tri_poly(lwgeom_as_lwtriangle(tri), lwgeom_as_lwpoly(sq), &dl), LW_TRUE);
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, expected, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(dl.p1.x, 8.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(dl.p1.y, 8.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(dl.p2.x, 5.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(dl.p2.y, 5.0, 1e-12);

	/* Triangle inside a polygon hole */
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d_tolerance(tri_hole, poly_hole, 0.0), 2.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d_tolerance(poly_hole, tri_hole, 0.0), 2.0, 1e-12);
	assert_line_endpoints(lwgeom_closest_line(tri_hole, poly_hole), 3.0, 2.0, 3.0, 0.0);
	assert_line_endpoints(lwgeom_closest_line(poly_hole, tri_hole), 3.0, 0.0, 3.0, 2.0);

	/* Contained polygon, triangle, and linear curve polygon */
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d_tolerance(tri, inner_sq, 0.0), 0.0, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d_tolerance(inner_sq, tri, 0.0), 0.0, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d_tolerance(inner_tri, outer_sq, 0.0), 0.0, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d_tolerance(outer_sq, inner_tri, 0.0), 0.0, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d_tolerance(tri, curvepoly, 0.0), 0.0, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d_tolerance(curvepoly, tri, 0.0), 0.0, 0.0);

	lwgeom_free(tri);
	lwgeom_free(sq);
	lwgeom_free(tri_hole);
	lwgeom_free(poly_hole);
	lwgeom_free(inner_sq);
	lwgeom_free(inner_tri);
	lwgeom_free(outer_sq);
	lwgeom_free(curvepoly);
}

static void
test_empty_compound_curvepoly_outer_ring(void)
{
	LWGEOM *line1 = lwgeom_from_wkt("LINESTRING(2 2, 3 2, 3 3, 2 2)", LW_PARSER_CHECK_NONE);
	LWGEOM *line2 = lwgeom_from_wkt("LINESTRING(4 4, 5 4, 5 5, 4 4)", LW_PARSER_CHECK_NONE);
	LWCURVEPOLY *cp1 = lwcurvepoly_construct_empty(SRID_UNKNOWN, 0, 0);
	LWCURVEPOLY *cp2 = lwcurvepoly_construct_empty(SRID_UNKNOWN, 0, 0);
	DISTPTS dl;
	lwcurvepoly_add_ring(cp1, lwcompound_as_lwgeom(lwcompound_construct_empty(SRID_UNKNOWN, 0, 0)));
	lwcurvepoly_add_ring(cp1, line1);
	lwcurvepoly_add_ring(cp2, lwcompound_as_lwgeom(lwcompound_construct_empty(SRID_UNKNOWN, 0, 0)));
	lwcurvepoly_add_ring(cp2, line2);
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	lwgeom_set_handlers(NULL, NULL, NULL, empty_compound_errorreporter, NULL);
	if (setjmp(empty_compound_error_jmp) == 0)
	{
		expecting_empty_compound_error = 1;
		(void)lw_dist2d_curvepoly_curvepoly(cp1, cp2, &dl);
		expecting_empty_compound_error = 0;
		cu_test_restore_error_handlers();
		lwgeom_free(lwcurvepoly_as_lwgeom(cp1));
		lwgeom_free(lwcurvepoly_as_lwgeom(cp2));
		CU_FAIL("Expected lwerror for empty compound curve ring");
		return;
	}
	expecting_empty_compound_error = 0;
	cu_test_restore_error_handlers();
	lwgeom_free(lwcurvepoly_as_lwgeom(cp1));
	lwgeom_free(lwcurvepoly_as_lwgeom(cp2));
	CU_PASS();
}

static void
test_mindistance3d_tolerance(void)
{
	double default_accepted_error = 0.00001;
	double zero_accepted_error = 0.0;
	/* 2D [Z=0] should work just the same */
	DIST3DTEST("POINT(0 0 0)", "MULTIPOINT(0 1.5 0, 0 2 0, 0 2.5 0)", 1.5, default_accepted_error);
	DIST3DTEST("POINT(0 0 0)", "MULTIPOINT(0 1.5 0, 0 2 0, 0 2.5 0)", 1.5, default_accepted_error);
	DIST3DTEST("POINT(0 0 0)", "GEOMETRYCOLLECTION(POINT(3 4 0))", 5.0, default_accepted_error);
	DIST3DTEST("POINT(0 0 0)", "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(POINT(3 4 0)))", 5.0, default_accepted_error);
	DIST3DTEST("POINT(0 0 0)", "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(POINT(3 4 0))))", 5.0, default_accepted_error);
	DIST3DTEST("POINT(0 0)", "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(MULTIPOINT(3 4))))", 5.0, default_accepted_error);
	DIST3DTEST("GEOMETRYCOLLECTION(POINT(0 0 0))", "GEOMETRYCOLLECTION(POINT(3 4 0))", 5.0, default_accepted_error);
	DIST3DTEST("GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(POINT(0 0 0)))",
		   "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(POINT(3 4 0)))",
		   5.0, default_accepted_error);
	DIST3DTEST("GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(MULTIPOINT(0 0 0)))",
		   "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(MULTIPOINT(3 4 0)))",
		   5.0, default_accepted_error);
	DIST3DTEST("LINESTRING(-2 0 0, -0.2 0 0)", "POINT(-2 0 0)", 0, zero_accepted_error);
	DIST3DTEST("LINESTRING(-0.2 0 0, -2 0 0)", "POINT(-2 0 0)", 0, zero_accepted_error);
	DIST3DTEST("LINESTRING(-1e-8 0 0, -0.2 0 0)", "POINT(-1e-8 0 0)", 0, zero_accepted_error);
	DIST3DTEST("LINESTRING(-0.2 0 0, -1e-8 0 0)", "POINT(-1e-8 0 0)", 0, zero_accepted_error);

	/* Tests around intersections */
	DIST3DTEST("LINESTRING(1 0 0 , 2 0 0)", "POLYGON((1 1 0, 2 1 0, 2 2 0, 1 2 0, 1 1 0))", 1.0, default_accepted_error);
	DIST3DTEST("LINESTRING(1 1 1 , 2 1 0)", "POLYGON((1 1 0, 2 1 0, 2 2 0, 1 2 0, 1 1 0))", 0.0, zero_accepted_error);
	DIST3DTEST("LINESTRING(1 1 1 , 2 1 1)", "POLYGON((1 1 0, 2 1 0, 2 2 0, 1 2 0, 1 1 0))", 1.0, default_accepted_error);

	/* Same but triangles */
	DIST3DTEST("LINESTRING(1 0 0 , 2 0 0)", "TRIANGLE((1 1 0, 2 1 0, 1 2 0, 1 1 0))", 1.0, default_accepted_error);
	DIST3DTEST("LINESTRING(1 1 1 , 2 1 0)", "TRIANGLE((1 1 0, 2 1 0, 1 2 0, 1 1 0))", 0.0, zero_accepted_error);
	DIST3DTEST("LINESTRING(1 1 1 , 2 1 1)", "TRIANGLE((1 1 0, 2 1 0, 1 2 0, 1 1 0))", 1.0, default_accepted_error);

	/* Triangle to triangle*/
	DIST3DTEST("TRIANGLE((-1 1 0, -2 1 0, -1 2 0, -1 1 0))", "TRIANGLE((1 1 0, 2 1 0, 1 2 0, 1 1 0))", 2.0, default_accepted_error);

	/* Line in polygon */
	DIST3DTEST("LINESTRING(1 1 1 , 2 2 2)", "POLYGON((0 0 0, 2 2 2, 3 3 1, 0 0 0))", 0.0, zero_accepted_error);

	/* Line has a point in the same plane as the polygon but isn't the closest*/
	DIST3DTEST("LINESTRING(-10000 -10000 0, 0 0 1)", "POLYGON((0 0 0, 1 0 0, 1 1 0, 0 1 0, 0 0 0))", 1, default_accepted_error);

	/* This is an invalid polygon since it defines just a line */
	DIST3DTEST("LINESTRING(1 1 1, 2 2 2)", "POLYGON((0 0 0, 2 2 2, 3 3 3, 0 0 0))", 0, zero_accepted_error);
	DIST3DTEST("TRIANGLE((1 1 1, 2 2 2, 3 3 3, 1 1 1))", "POLYGON((0 0 0, 2 2 2, 3 3 3, 0 0 0))", 0, zero_accepted_error);
	DIST3DTEST("POLYGON((0 0 0, 2 2 2, 3 3 3, 0 0 0))", "TRIANGLE((1 1 1, 2 2 2, 3 3 3, 1 1 1))", 0, zero_accepted_error);
	DIST3DTEST("TRIANGLE((0 0 0, 2 2 2, 3 3 3, 0 0 0))", "LINESTRING(1 1 1, 2 2 2)", 0, zero_accepted_error);

	/* A box in a box: two solids, one inside another */
	DIST3DTEST(
	    "POLYHEDRALSURFACE Z (((0 0 0,0 1 0,1 1 0,1 0 0,0 0 0)),((0 0 1,1 0 1,1 1 1,0 1 1,0 0 1)),((0 0 0,0 0 1,0 1 1,0 1 0,0 0 0)),((1 0 0,1 1 0,1 1 1,1 0 1,1 0 0)),((0 0 0,1 0 0,1 0 1,0 0 1,0 0 0)),((0 1 0,0 1 1,1 1 1,1 1 0,0 1 0)))",
	    "POLYHEDRALSURFACE Z (((-1 -1 -1,-1 2 -1,2 2 -1,2 -1 -1,-1 -1 -1)),((-1 -1 2,2 -1 2,2 2 2,-1 2 2,-1 -1 2)),((-1 -1 -1,-1 -1 2,-1 2 2,-1 2 -1,-1 -1 -1)),((2 -1 -1,2 2 -1,2 2 2,2 -1 2,2 -1 -1)),((-1 -1 -1,2 -1 -1,2 -1 2,-1 -1 2,-1 -1 -1)),((-1 2 -1,-1 2 2,2 2 2,2 2 -1,-1 2 -1)))",
	    0, zero_accepted_error);

	/* A box in a box with a hat: two solids, one inside another, Z ray up is hitting hat */
	DIST3DTEST(
	    "POLYHEDRALSURFACE Z (((0 0 0,0 1 0,1 1 0,1 0 0,0 0 0)),((0 0 1,1 0 1,1 1 1,0 1 1,0 0 1)),((0 0 0,0 0 1,0 1 1,0 1 0,0 0 0)),((1 0 0,1 1 0,1 1 1,1 0 1,1 0 0)),((0 0 0,1 0 0,1 0 1,0 0 1,0 0 0)),((0 1 0,0 1 1,1 1 1,1 1 0,0 1 0)))",
	    "POLYHEDRALSURFACE Z (((0 0 2,0 1 2,-1 2 2,0 0 2)),((0 1 2,0 0 2,0 1 4,0 1 2)),((-1 2 2,0 1 2,1 1 2,-1 2 2)),((0 0 2,-1 2 2,-1 -1 2,0 0 2)),((0 1 4,0 0 2,0 0 4,0 1 4)),((0 1 2,0 1 4,1 1 4,0 1 2)),((1 1 2,0 1 2,1 1 4,1 1 2)),((-1 2 2,1 1 2,2 2 2,-1 2 2)),((-1 -1 2,-1 2 2,-1 -1 -1,-1 -1 2)),((0 0 2,-1 -1 2,1 0 2,0 0 2)),((0 0 4,0 0 2,1 0 2,0 0 4)),((0 1 4,0 0 4,1 0 4,0 1 4)),((1 1 4,0 1 4,1 0 4,1 1 4)),((1 1 2,1 1 4,1 0 4,1 1 2)),((2 2 2,1 1 2,2 -1 2,2 2 2)),((-1 2 2,2 2 2,-1 2 -1,-1 2 2)),((-1 -1 -1,-1 2 2,-1 2 -1,-1 -1 -1)),((-1 -1 2,-1 -1 -1,2 -1 -1,-1 -1 2)),((1 0 2,-1 -1 2,2 -1 2,1 0 2)),((0 0 4,1 0 2,1 0 4,0 0 4)),((1 1 2,1 0 4,1 0 2,1 1 2)),((2 -1 2,1 1 2,1 0 2,2 -1 2)),((2 2 2,2 -1 2,2 2 -1,2 2 2)),((-1 2 -1,2 2 2,2 2 -1,-1 2 -1)),((-1 -1 -1,-1 2 -1,2 2 -1,-1 -1 -1)),((2 -1 -1,-1 -1 -1,2 2 -1,2 -1 -1)),((-1 -1 2,2 -1 -1,2 -1 2,-1 -1 2)),((2 2 -1,2 -1 2,2 -1 -1,2 2 -1)))",
	    0, zero_accepted_error);

	/* Same but as TIN */
	DIST3DTEST(
	    "TIN Z (((0 0 2,0 1 2,-1 2 2,0 0 2)),((0 1 2,0 0 2,0 1 4,0 1 2)),((-1 2 2,0 1 2,1 1 2,-1 2 2)),((0 0 2,-1 2 2,-1 -1 2,0 0 2)),((0 1 4,0 0 2,0 0 4,0 1 4)),((0 1 2,0 1 4,1 1 4,0 1 2)),((1 1 2,0 1 2,1 1 4,1 1 2)),((-1 2 2,1 1 2,2 2 2,-1 2 2)),((-1 -1 2,-1 2 2,-1 -1 -1,-1 -1 2)),((0 0 2,-1 -1 2,1 0 2,0 0 2)),((0 0 4,0 0 2,1 0 2,0 0 4)),((0 1 4,0 0 4,1 0 4,0 1 4)),((1 1 4,0 1 4,1 0 4,1 1 4)),((1 1 2,1 1 4,1 0 4,1 1 2)),((2 2 2,1 1 2,2 -1 2,2 2 2)),((-1 2 2,2 2 2,-1 2 -1,-1 2 2)),((-1 -1 -1,-1 2 2,-1 2 -1,-1 -1 -1)),((-1 -1 2,-1 -1 -1,2 -1 -1,-1 -1 2)),((1 0 2,-1 -1 2,2 -1 2,1 0 2)),((0 0 4,1 0 2,1 0 4,0 0 4)),((1 1 2,1 0 4,1 0 2,1 1 2)),((2 -1 2,1 1 2,1 0 2,2 -1 2)),((2 2 2,2 -1 2,2 2 -1,2 2 2)),((-1 2 -1,2 2 2,2 2 -1,-1 2 -1)),((-1 -1 -1,-1 2 -1,2 2 -1,-1 -1 -1)),((2 -1 -1,-1 -1 -1,2 2 -1,2 -1 -1)),((-1 -1 2,2 -1 -1,2 -1 2,-1 -1 2)),((2 2 -1,2 -1 2,2 -1 -1,2 2 -1)))",
	    "POLYHEDRALSURFACE Z (((0 0 0,0 1 0,1 1 0,1 0 0,0 0 0)),((0 0 1,1 0 1,1 1 1,0 1 1,0 0 1)),((0 0 0,0 0 1,0 1 1,0 1 0,0 0 0)),((1 0 0,1 1 0,1 1 1,1 0 1,1 0 0)),((0 0 0,1 0 0,1 0 1,0 0 1,0 0 0)),((0 1 0,0 1 1,1 1 1,1 1 0,0 1 0)))",
	    0, zero_accepted_error);

	/* Same but both are TIN */
	DIST3DTEST(
	    "TIN Z (((0 0 2,0 1 2,-1 2 2,0 0 2)),((0 1 2,0 0 2,0 1 4,0 1 2)),((-1 2 2,0 1 2,1 1 2,-1 2 2)),((0 0 2,-1 2 2,-1 -1 2,0 0 2)),((0 1 4,0 0 2,0 0 4,0 1 4)),((0 1 2,0 1 4,1 1 4,0 1 2)),((1 1 2,0 1 2,1 1 4,1 1 2)),((-1 2 2,1 1 2,2 2 2,-1 2 2)),((-1 -1 2,-1 2 2,-1 -1 -1,-1 -1 2)),((0 0 2,-1 -1 2,1 0 2,0 0 2)),((0 0 4,0 0 2,1 0 2,0 0 4)),((0 1 4,0 0 4,1 0 4,0 1 4)),((1 1 4,0 1 4,1 0 4,1 1 4)),((1 1 2,1 1 4,1 0 4,1 1 2)),((2 2 2,1 1 2,2 -1 2,2 2 2)),((-1 2 2,2 2 2,-1 2 -1,-1 2 2)),((-1 -1 -1,-1 2 2,-1 2 -1,-1 -1 -1)),((-1 -1 2,-1 -1 -1,2 -1 -1,-1 -1 2)),((1 0 2,-1 -1 2,2 -1 2,1 0 2)),((0 0 4,1 0 2,1 0 4,0 0 4)),((1 1 2,1 0 4,1 0 2,1 1 2)),((2 -1 2,1 1 2,1 0 2,2 -1 2)),((2 2 2,2 -1 2,2 2 -1,2 2 2)),((-1 2 -1,2 2 2,2 2 -1,-1 2 -1)),((-1 -1 -1,-1 2 -1,2 2 -1,-1 -1 -1)),((2 -1 -1,-1 -1 -1,2 2 -1,2 -1 -1)),((-1 -1 2,2 -1 -1,2 -1 2,-1 -1 2)),((2 2 -1,2 -1 2,2 -1 -1,2 2 -1)))",
	    "TIN Z (((0 0 0,0 1 0,1 1 0,0 0 0)),((1 0 0,0 0 0,1 1 0,1 0 0)),((0 1 1,1 0 1,1 1 1,0 1 1)),((0 1 1,0 0 1,1 0 1,0 1 1)),((0 0 0,0 0 1,0 1 1,0 0 0)),((0 1 0,0 0 0,0 1 1,0 1 0)),((1 0 1,1 1 0,1 1 1,1 0 1)),((1 0 1,1 0 0,1 1 0,1 0 1)),((0 0 1,1 0 0,1 0 1,0 0 1)),((0 0 1,0 0 0,1 0 0,0 0 1)),((0 1 0,0 1 1,1 1 1,0 1 0)),((1 1 0,0 1 0,1 1 1,1 1 0)))",
	    0, zero_accepted_error);

	/* Point inside TIN */
	DIST3DTEST(
	    "TIN Z (((0 0 2,0 1 2,-1 2 2,0 0 2)),((0 1 2,0 0 2,0 1 4,0 1 2)),((-1 2 2,0 1 2,1 1 2,-1 2 2)),((0 0 2,-1 2 2,-1 -1 2,0 0 2)),((0 1 4,0 0 2,0 0 4,0 1 4)),((0 1 2,0 1 4,1 1 4,0 1 2)),((1 1 2,0 1 2,1 1 4,1 1 2)),((-1 2 2,1 1 2,2 2 2,-1 2 2)),((-1 -1 2,-1 2 2,-1 -1 -1,-1 -1 2)),((0 0 2,-1 -1 2,1 0 2,0 0 2)),((0 0 4,0 0 2,1 0 2,0 0 4)),((0 1 4,0 0 4,1 0 4,0 1 4)),((1 1 4,0 1 4,1 0 4,1 1 4)),((1 1 2,1 1 4,1 0 4,1 1 2)),((2 2 2,1 1 2,2 -1 2,2 2 2)),((-1 2 2,2 2 2,-1 2 -1,-1 2 2)),((-1 -1 -1,-1 2 2,-1 2 -1,-1 -1 -1)),((-1 -1 2,-1 -1 -1,2 -1 -1,-1 -1 2)),((1 0 2,-1 -1 2,2 -1 2,1 0 2)),((0 0 4,1 0 2,1 0 4,0 0 4)),((1 1 2,1 0 4,1 0 2,1 1 2)),((2 -1 2,1 1 2,1 0 2,2 -1 2)),((2 2 2,2 -1 2,2 2 -1,2 2 2)),((-1 2 -1,2 2 2,2 2 -1,-1 2 -1)),((-1 -1 -1,-1 2 -1,2 2 -1,-1 -1 -1)),((2 -1 -1,-1 -1 -1,2 2 -1,2 -1 -1)),((-1 -1 2,2 -1 -1,2 -1 2,-1 -1 2)),((2 2 -1,2 -1 2,2 -1 -1,2 2 -1)))",
	    "POINT(0 0 0)",
	    0, zero_accepted_error);

	/* A point hits vertical Z edge */
	DIST3DTEST(
	    "POLYHEDRALSURFACE Z (((0 -1 1,-1 -1 1,-1 -1 -1,0 -1 -1,1 -1 -1,0 -1 2,0 -1 1)),((0 1 1,0 1 2,1 1 -1,0 1 -1,-1 1 -1,-1 1 1,0 1 1)),((0 -1 1,0 1 1,-1 1 1,-1 -1 1,0 -1 1)),((-1 -1 1,-1 1 1,-1 1 -1,-1 -1 -1,-1 -1 1)),((-1 -1 -1,-1 1 -1,0 1 -1,0 -1 -1,-1 -1 -1)),((0 -1 -1,0 1 -1,1 1 -1,1 -1 -1,0 -1 -1)),((1 -1 -1,1 1 -1,0 1 2,0 -1 2,1 -1 -1)),((0 -1 2,0 1 2,0 1 1,0 -1 1,0 -1 2)))",
	    "POINT(0 0 0)",
	    0, zero_accepted_error);

	/* A point in the middle of a hole of extruded polygon */
	DIST3DTEST(
	    "POLYHEDRALSURFACE Z (((-3 -3 0,-3 3 0,3 3 0,3 -3 0,-3 -3 0),(-1 -1 0,1 -1 0,1 1 0,-1 1 0,-1 -1 0)),((-3 -3 3,3 -3 3,3 3 3,-3 3 3,-3 -3 3),(-1 -1 3,-1 1 3,1 1 3,1 -1 3,-1 -1 3)),((-3 -3 0,-3 -3 3,-3 3 3,-3 3 0,-3 -3 0)),((-3 3 0,-3 3 3,3 3 3,3 3 0,-3 3 0)),((3 3 0,3 3 3,3 -3 3,3 -3 0,3 3 0)),((3 -3 0,3 -3 3,-3 -3 3,-3 -3 0,3 -3 0)),((-1 -1 0,-1 -1 3,1 -1 3,1 -1 0,-1 -1 0)),((1 -1 0,1 -1 3,1 1 3,1 1 0,1 -1 0)),((1 1 0,1 1 3,-1 1 3,-1 1 0,1 1 0)),((-1 1 0,-1 1 3,-1 -1 3,-1 -1 0,-1 1 0)))",
	    "POINT(0 0 1)",
	    1, zero_accepted_error);

	/* A point at the face of a hole of extruded polygon */
	DIST3DTEST(
	    "POLYHEDRALSURFACE Z (((-3 -3 0,-3 3 0,3 3 0,3 -3 0,-3 -3 0),(-1 -1 0,1 -1 0,1 1 0,-1 1 0,-1 -1 0)),((-3 -3 3,3 -3 3,3 3 3,-3 3 3,-3 -3 3),(-1 -1 3,-1 1 3,1 1 3,1 -1 3,-1 -1 3)),((-3 -3 0,-3 -3 3,-3 3 3,-3 3 0,-3 -3 0)),((-3 3 0,-3 3 3,3 3 3,3 3 0,-3 3 0)),((3 3 0,3 3 3,3 -3 3,3 -3 0,3 3 0)),((3 -3 0,3 -3 3,-3 -3 3,-3 -3 0,3 -3 0)),((-1 -1 0,-1 -1 3,1 -1 3,1 -1 0,-1 -1 0)),((1 -1 0,1 -1 3,1 1 3,1 1 0,1 -1 0)),((1 1 0,1 1 3,-1 1 3,-1 1 0,1 1 0)),((-1 1 0,-1 1 3,-1 -1 3,-1 -1 0,-1 1 0)))",
	    "POINT(1 1 2)",
	    0, zero_accepted_error);

	/* A point at the face of a hole of extruded polygon */
	DIST3DTEST(
	    "LINESTRING Z (-27974.1264 -110211.5032 148.9768,-27975.4229 -110210.9441 149.0093)",
	    "LINESTRING Z (-27995.4183 -110201.8041 149.3354,-27975.4229 -110210.9441 149.0093)",
	    0, zero_accepted_error);
}

static int tree_pt(RECT_NODE *tree, double x, double y)
{
	POINT2D pt;
	pt.x = x; pt.y = y;
	return rect_tree_contains_point(tree, &pt);
}

static void
test_rect_tree_curved_containment(void)
{
	LWGEOM *geom = lwgeom_from_wkt("CURVEPOLYGON(CIRCULARSTRING(5 0,-5 0,0 5,3 4,5 0))", LW_PARSER_CHECK_ALL);
	RECT_NODE *tree = rect_tree_from_lwgeom(geom);
	CU_ASSERT_EQUAL(tree_pt(tree, 0, 0), 1);
	CU_ASSERT_EQUAL(tree_pt(tree, 0, 5), 1);
	CU_ASSERT_EQUAL(tree_pt(tree, -4, -4), 0);
	rect_tree_free(tree);
	lwgeom_free(geom);

	geom = lwgeom_from_wkt("CURVEPOLYGON(CIRCULARSTRING(0 0,5 5,10 0,5 -5,0 0))", LW_PARSER_CHECK_ALL);
	tree = rect_tree_from_lwgeom(geom);
	CU_ASSERT_EQUAL(tree_pt(tree, 8, 4), 1);
	CU_ASSERT_EQUAL(tree_pt(tree, 8.0000000000001, 4), 0);
	rect_tree_free(tree);
	lwgeom_free(geom);

	/* Small-arc bounds must not collapse to the chord. */
	geom = lwgeom_from_wkt("CURVEPOLYGON(CIRCULARSTRING(0 0,0.00001 0.00001,0.00002 0,0.00001 -0.00001,0 0))",
			       LW_PARSER_CHECK_ALL);
	tree = rect_tree_from_lwgeom(geom);
	CU_ASSERT_EQUAL(tree_pt(tree, 0.0000175, 0.000006), 1);
	CU_ASSERT_EQUAL(tree_pt(tree, 0.000019, 0.000008), 0);
	rect_tree_free(tree);
	lwgeom_free(geom);
}

static void
test_lw_arc_calculate_gbox_cartesian_2d(void)
{
	const POINT2D a1 = {0.0, 0.0};
	const POINT2D a2 = {0.00001, 0.00001};
	const POINT2D a3 = {0.00002, 0.0};
	const POINT2D c1 = {0.0, 0.0};
	const POINT2D c2 = {10.0, 0.0};
	const POINT2D c3 = {4.0, 0.0};
	GBOX gbox;

	gbox_init(&gbox);
	CU_ASSERT_EQUAL(lw_arc_calculate_gbox_cartesian_2d(&a1, &a2, &a3, &gbox), LW_SUCCESS);
	CU_ASSERT_TRUE(gbox.xmin <= 0.0);
	CU_ASSERT_TRUE(gbox.xmax >= 0.00002);
	CU_ASSERT_TRUE(gbox.ymin <= 0.0);
	CU_ASSERT_TRUE(gbox.ymax >= 0.00001);

	gbox_init(&gbox);
	CU_ASSERT_EQUAL(lw_arc_calculate_gbox_cartesian_2d(&c1, &c2, &c3, &gbox), LW_SUCCESS);
	CU_ASSERT_DOUBLE_EQUAL(gbox.xmin, 0.0, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(gbox.xmax, 10.0, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(gbox.ymin, 0.0, 0.0);
	CU_ASSERT_DOUBLE_EQUAL(gbox.ymax, 0.0, 0.0);
}

static void test_rect_tree_contains_point(void)
{
	LWGEOM *poly;
	RECT_NODE* tree;

	/**********************************************************************
	* curvepolygon
	*/
	poly = lwgeom_from_wkt("CURVEPOLYGON(COMPOUNDCURVE(CIRCULARSTRING(0 0,1 5,0 10),(0 10,10 10,10 0, 0 0)),COMPOUNDCURVE(CIRCULARSTRING(3 7,5 8,7 7),(7 7,7 3,3 3, 3 7)))", LW_PARSER_CHECK_NONE);
	tree = rect_tree_from_lwgeom(poly);
	// char *wkt = rect_tree_to_wkt(tree);
	// printf("%s\n", wkt);
	// lwfree(wkt);
	// return;

	/* in hole, within arc stroke */
	CU_ASSERT_EQUAL(tree_pt(tree, 5, 7.5), 0);
	/* inside */
	CU_ASSERT_EQUAL(tree_pt(tree, 8, 9), 1);
	/* outside */
	CU_ASSERT_EQUAL(tree_pt(tree, -1, 5), 0);
	/* outside */
	CU_ASSERT_EQUAL(tree_pt(tree, -1, 7.5), 0);
	/* outside, within arc stroke */
	CU_ASSERT_EQUAL(tree_pt(tree, 0.2, 7.5), 0);
	/* inside, within arc stroke */
	CU_ASSERT_EQUAL(tree_pt(tree, 0.5, 0.5), 1);
	/* inside, crossing arc stroke */
	CU_ASSERT_EQUAL(tree_pt(tree, 2, 7.5), 1);
	/* touching hole corner */
	CU_ASSERT_EQUAL(tree_pt(tree, 7, 7), 1);

	rect_tree_free(tree);
	lwgeom_free(poly);


	/**********************************************************************
	* polygon with hole and concavities
	*/
	poly = lwgeom_from_wkt("POLYGON((0 0,0 10,10 10,10 0,9 0,9 9,8 6,8 0,2 0,2 9,1 6,1 0,0 0),(4 4,4 6,6 6,6 4,4 4))", LW_PARSER_CHECK_NONE);
	tree = rect_tree_from_lwgeom(poly);

	/* inside, many grazings */
	CU_ASSERT_EQUAL(tree_pt(tree, 3, 6), 1);
	/* inside */
	CU_ASSERT_EQUAL(tree_pt(tree, 3, 5.5), 1);
	/* outside */
	CU_ASSERT_EQUAL(tree_pt(tree, -3, 5.5), 0);
	/* touching interior ring */
	CU_ASSERT_EQUAL(tree_pt(tree, 4, 4), 1);
	CU_ASSERT_EQUAL(tree_pt(tree, 6, 6), 1);
	/* touching interior ring */
	CU_ASSERT_EQUAL(tree_pt(tree, 4.5, 4), 1);
	/* touching exterior ring */
	CU_ASSERT_EQUAL(tree_pt(tree, 8, 0), 1);
	CU_ASSERT_EQUAL(tree_pt(tree, 9, 0), 1);
	CU_ASSERT_EQUAL(tree_pt(tree, 10, 1), 1);
	CU_ASSERT_EQUAL(tree_pt(tree, 9.5, 1), 1);
	CU_ASSERT_EQUAL(tree_pt(tree, 0, 10), 1);
	/* touching grazing spike */
	CU_ASSERT_EQUAL(tree_pt(tree, 1, 6), 1);
	/* outide, many grazings */
	CU_ASSERT_EQUAL(tree_pt(tree, -1, 6), 0);
	/* within hole */
	CU_ASSERT_EQUAL(tree_pt(tree, 5, 5), 0);
	/* within */
	CU_ASSERT_EQUAL(tree_pt(tree, 0.5, 4), 1);
	CU_ASSERT_EQUAL(tree_pt(tree, 0.5, 6), 1);
	CU_ASSERT_EQUAL(tree_pt(tree, 0.5, 9), 1);

	rect_tree_free(tree);
	lwgeom_free(poly);

	/**********************************************************************
	* square
	*/
	poly = lwgeom_from_wkt("POLYGON((0 0, 0 1, 1 1, 1 0, 0 0))", LW_PARSER_CHECK_NONE);
	tree = rect_tree_from_lwgeom(poly);

	/* inside square */
	CU_ASSERT_EQUAL(tree_pt(tree, 0.5, 0.5), 1);
	/* outside square */
	CU_ASSERT_EQUAL(tree_pt(tree, 1.5, 0.5), 0);
	/* outside square grazing some edges */
	CU_ASSERT_EQUAL(tree_pt(tree, -1, 1), 0);
	/* inside square on corner */
	CU_ASSERT_EQUAL(tree_pt(tree, 1, 1), 1);
	/* inside square on top edge */
	CU_ASSERT_EQUAL(tree_pt(tree, 0.5, 1), 1);
	/* inside square on side edge */
	CU_ASSERT_EQUAL(tree_pt(tree, 1, 0.5), 1);

	rect_tree_free(tree);
	lwgeom_free(poly);

	/* ziggy zaggy horizontal saw tooth polygon */
	poly = lwgeom_from_wkt("POLYGON((0 0, 1 3, 2 0, 3 3, 4 0, 4 5, 0 5, 0 0))", LW_PARSER_CHECK_NONE);
	tree = rect_tree_from_lwgeom(poly);

	/* not in, left side */
	CU_ASSERT_EQUAL(tree_pt(tree, -0.5, 0.5), 0);
	/* not in, right side */
	CU_ASSERT_EQUAL(tree_pt(tree, 3, 1), 0);
	/* inside */
	CU_ASSERT_EQUAL(tree_pt(tree, 2, 1), 1);
	/* on left border */
	CU_ASSERT_EQUAL(tree_pt(tree, 0, 1), 1);
	/* on left border, grazing */
	CU_ASSERT_EQUAL(tree_pt(tree, 0, 3), 1);
	/* on right border */
	CU_ASSERT_EQUAL(tree_pt(tree, 4, 0), 1);
	/* on tooth concave */
	CU_ASSERT_EQUAL(tree_pt(tree, 3, 3), 1);
	/* on tooth convex */
	CU_ASSERT_EQUAL(tree_pt(tree, 2, 0), 1);

	rect_tree_free(tree);
	lwgeom_free(poly);

	/**********************************************************************
	* ziggy zaggy vertical saw tooth polygon
	*/
	poly = lwgeom_from_wkt("POLYGON((0 0, 3 1, 0 2, 3 3, 0 4, 3 5, 0 6, 5 6, 5 0, 0 0))", LW_PARSER_CHECK_NONE);
	tree = rect_tree_from_lwgeom(poly);

	/* not in, left side */
	CU_ASSERT_EQUAL(tree_pt(tree, -0.5, 3.5), 0);
	/* not in, right side */
	CU_ASSERT_EQUAL(tree_pt(tree, 6.0, 2.2), 0);
	/* inside */
	CU_ASSERT_EQUAL(tree_pt(tree, 3, 2), 1);
	/* on bottom border */
	CU_ASSERT_EQUAL(tree_pt(tree, 1, 0), 1);
	/* on top border */
	CU_ASSERT_EQUAL(tree_pt(tree, 3, 6), 1);
	/* on tooth concave */
	CU_ASSERT_EQUAL(tree_pt(tree, 3, 1), 1);
	/* on tooth convex */
	CU_ASSERT_EQUAL(tree_pt(tree, 0, 2), 1);
	/* on tooth convex */
	CU_ASSERT_EQUAL(tree_pt(tree, 0, 6), 1);

	rect_tree_free(tree);
	lwgeom_free(poly);

}

static int tree_inter(const char *wkt1, const char *wkt2)
{
	LWGEOM *g1 = lwgeom_from_wkt(wkt1, LW_PARSER_CHECK_NONE);
	LWGEOM *g2 = lwgeom_from_wkt(wkt2, LW_PARSER_CHECK_NONE);
	RECT_NODE *t1 = rect_tree_from_lwgeom(g1);
	RECT_NODE *t2 = rect_tree_from_lwgeom(g2);
	int result = rect_tree_intersects_tree(t1, t2);
	rect_tree_free(t1);
	rect_tree_free(t2);
	lwgeom_free(g1);
	lwgeom_free(g2);
	return result;
}

static void test_rect_tree_intersects_tree(void)
{
	/* total overlap, A == B */
	CU_ASSERT_EQUAL(tree_inter(
		"POLYGON((0 0, 3 1, 0 2, 3 3, 0 4, 3 5, 0 6, 5 6, 5 0, 0 0))",
		"POLYGON((0 0, 3 1, 0 2, 3 3, 0 4, 3 5, 0 6, 5 6, 5 0, 0 0))"),
		LW_TRUE
		);

	/* hiding between the tines of the comb */
	CU_ASSERT_EQUAL(tree_inter(
		"POLYGON((0 0, 3 1, 0 2, 3 3, 0 4, 3 5, 0 6, 5 6, 5 0, 0 0))",
		"POLYGON((0.3 0.7, 0.3 0.8, 0.4 0.8, 0.4 0.7, 0.3 0.7))"),
		LW_FALSE
		);

	/* between the tines, but with a corner overlapping */
	CU_ASSERT_EQUAL(tree_inter(
		"POLYGON((0 0, 3 1, 0 2, 3 3, 0 4, 3 5, 0 6, 5 6, 5 0, 0 0))",
		"POLYGON((0.3 0.7, 0.3 0.8, 0.4 0.8, 1.3 0.3, 0.3 0.7))"),
		LW_TRUE
		);

	/* Just touching the top left corner of the comb */
	CU_ASSERT_EQUAL(tree_inter(
		"POLYGON((0 0, 3 1, 0 2, 3 3, 0 4, 3 5, 0 6, 5 6, 5 0, 0 0))",
		"POLYGON((-1 5, 0 5, 0 7, -1 7, -1 5))"),
		LW_TRUE
		);

	/* Contained, complex */
	CU_ASSERT_EQUAL(tree_inter(
		"POLYGON((0 0, 3 1, 0 2, 3 3, 0 4, 3 5, 0 6, 5 6, 5 0, 0 0))",
		"GEOMETRYCOLLECTION(MULTILINESTRING((1 2, 3 2)),POINT(1 2))"),
		LW_TRUE
		);

	/* Touching, complex */
	CU_ASSERT_EQUAL(tree_inter(
		"POLYGON((0 0, 3 1, 0 2, 3 3, 0 4, 3 5, 0 6, 5 6, 5 0, 0 0))",
		"GEOMETRYCOLLECTION(MULTILINESTRING((6 3, 8 4)),POINT(5 3))"),
		LW_TRUE
		);

	/* Not Touching, complex */
	CU_ASSERT_EQUAL(tree_inter(
		"POLYGON((0 0, 3 1, 0 2, 3 3, 0 4, 3 5, 0 6, 5 6, 5 0, 0 0))",
		"GEOMETRYCOLLECTION(MULTILINESTRING((6 3, 8 4)),POINT(1 3.5))"),
		LW_FALSE
		);

	/* Crossing, complex */
	CU_ASSERT_EQUAL(tree_inter(
		"POLYGON((0 0, 3 1, 0 2, 3 3, 0 4, 3 5, 0 6, 5 6, 5 0, 0 0))",
		"GEOMETRYCOLLECTION(MULTILINESTRING((1.5 4.1, 1.6 2)),POINT(1 3.5))"),
		LW_TRUE
		);
}


static double
test_rect_tree_distance_tree_case(const char *wkt1, const char *wkt2)
{
	LWGEOM *lw1 = lwgeom_from_wkt(wkt1, LW_PARSER_CHECK_NONE);
	LWGEOM *lw2 = lwgeom_from_wkt(wkt2, LW_PARSER_CHECK_NONE);
	RECT_NODE *n1 = rect_tree_from_lwgeom(lw1);
	RECT_NODE *n2 = rect_tree_from_lwgeom(lw2);

	// rect_tree_printf(n1, 0);
	// rect_tree_printf(n2, 0);
	//
	// printf("%s\n", rect_tree_to_wkt(n1));
	// printf("%s\n", rect_tree_to_wkt(n2));

	double dist = rect_tree_distance_tree(n1, n2, 0.0);
	// printf("%g\n", dist);
	rect_tree_free(n1);
	rect_tree_free(n2);
	lwgeom_free(lw1);
	lwgeom_free(lw2);
	return dist;
}

#define TDT(w1, w2, d) CU_ASSERT_DOUBLE_EQUAL(test_rect_tree_distance_tree_case(w1, w2), d, 0.00001);

static void
test_rect_tree_distance_tree(void)
{
	const char *wkt;

	wkt = "MULTIPOLYGON(((-123.35702791281 48.4232302445918,-123.35689654493 48.4237265810249,-123.354053908057 48.4234039978588,-123.35417179975 48.4229151379279,-123.354369811539 48.4220987102936,-123.355779071731 48.4222571534228,-123.357238860904 48.4224209369449,-123.35702791281 48.4232302445918)))";
	TDT(wkt, "MULTIPOLYGON(((-123.353452578038 48.4259519079838,-123.35072012771 48.4256699150083,-123.347337809991 48.4254740864963,-123.347469111645 48.4245757659326,-123.349409235923 48.4246224093429,-123.349966167324 48.4246562342604,-123.353650661317 48.4250703224683,-123.353452578038 48.4259519079838)))", 0.0017144228293396);

	wkt = "POINT(0 0)";
	TDT(wkt, "MULTIPOINT(0 1.5,0 2,0 2.5)", 1.5);
	TDT(wkt, "GEOMETRYCOLLECTION(POINT(3 4))", 5.0);
	TDT(wkt, "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(POINT(3 4)))", 5.0);
	TDT(wkt, "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(POINT(3 4))))", 5.0);
	TDT(wkt, "GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(GEOMETRYCOLLECTION(MULTIPOINT(3 4))))", 5.0);

	TDT("LINESTRING(-2 0, -0.2 0)", "POINT(-2 0)", 0);
	TDT("LINESTRING(-0.2 0, -2 0)", "POINT(-2 0)", 0);
	TDT("LINESTRING(-1e-8 0, -0.2 0)", "POINT(-1e-8 0)", 0);
	TDT("LINESTRING(-0.2 0, -1e-8 0)", "POINT(-1e-8 0)", 0);

	wkt = "CURVEPOLYGON(COMPOUNDCURVE(CIRCULARSTRING(1 6, 6 1, 9 7),(9 7, 3 13, 1 6)),COMPOUNDCURVE((3 6, 5 4, 7 4, 7 6),CIRCULARSTRING(7 6,5 8,3 6)))";
	TDT(wkt, "POINT(3 14)", 1);
	TDT(wkt, "POINT(3 8)", 0);
	TDT(wkt, "POINT(6 5)", 1);
	TDT(wkt, "POINT(6 4)", 0);

	wkt = "MULTISURFACE(POLYGON((0 0,0 4,4 4,4 0,0 0)),CURVEPOLYGON(CIRCULARSTRING(8 2,10 4,12 2,10 0,8 2)))";
	TDT(wkt, "CURVEPOLYGON(CIRCULARSTRING(5 7,6 8,7 7,6 6,5 7))", 2.60555);
	TDT(wkt, "CURVEPOLYGON(CIRCULARSTRING(5 2,6 3,7 2,6 1,5 2))", 1);
	TDT(wkt, "CURVEPOLYGON(CIRCULARSTRING(4 2,5 3,6 2,5 1,4 2))", 0);
	TDT(wkt, "CURVEPOLYGON(CIRCULARSTRING(5 3,6 2,5 1,4 2,5 3))", 0);
	TDT(wkt, "CURVEPOLYGON(CIRCULARSTRING(4.5 3,5.5 2,4.5 1,3.5 2,4.5 3))", 0);
	TDT(wkt, "CURVEPOLYGON(CIRCULARSTRING(5.5 3,6.5 2,5.5 1,4.5 2,5.5 3))", 0.5);
	TDT(wkt, "CURVEPOLYGON(CIRCULARSTRING(10 3,11 2,10 1,9 2,10 3))", 0);
	TDT(wkt, "CURVEPOLYGON(CIRCULARSTRING(2 3,3 2,2 1,1 2,2 3))", 0);

	wkt = "CURVEPOLYGON(COMPOUNDCURVE(CIRCULARSTRING(0 0,5 0,0 0)))";
	TDT(wkt, "POINT(3 0)", 0.0);
	TDT(wkt, "POINT(5 0)", 0.0);
	TDT(wkt, "POINT(7 0)", 2.0);
	TDT(wkt, "POINT(2.5 3.5)", 1.0);

	wkt = "POINT(0 0)";
	TDT(wkt, "POINT(0 1)", 1.0);
	TDT(wkt, "POINT(1 0)", 1.0);

	wkt = "LINESTRING(0 0,1 0)";
	TDT(wkt, "LINESTRING(1 0,1 1)", 0.0);
	TDT(wkt, "LINESTRING(0 1,1 1)", 1.0);

	wkt = "POLYGON((0 0,0 1,1 1,1 0,0 0))";
	TDT(wkt, "POINT(2 2)", sqrt(2));
	TDT(wkt, "POINT(0.5 0.5)", 0);
	TDT(wkt, "POINT(1 1)", 0);

	wkt = "POLYGON((0 0,0 10,10 10,10 0,0 0), (4 4,4 6,6 6,6 4,4 4))";
	TDT(wkt, "POINT(5 5)", 1);
	TDT(wkt, "POLYGON((5 5,5 5.5,5.5 5.5,5.5 5, 5 5))", 0.5);
}


static void
test_lwgeom_segmentize2d(void)
{
	LWGEOM *linein = lwgeom_from_wkt("LINESTRING(0 0,10 0)", LW_PARSER_CHECK_NONE);
	LWGEOM *lineout = lwgeom_segmentize2d(linein, 5);
	char *strout = lwgeom_to_ewkt(lineout);
	ASSERT_STRING_EQUAL(strout, "LINESTRING(0 0,5 0,10 0)");
	lwfree(strout);
	lwgeom_free(linein);
	lwgeom_free(lineout);

	/* test that segmentize is proportional - request every 6, get every 5 */
	linein = lwgeom_from_wkt("LINESTRING(0 0, 20 0)", LW_PARSER_CHECK_NONE);
	lineout = lwgeom_segmentize2d(linein, 6);
	strout = lwgeom_to_ewkt(lineout);
	ASSERT_STRING_EQUAL(strout, "LINESTRING(0 0,5 0,10 0,15 0,20 0)");
	lwfree(strout);
	lwgeom_free(linein);
	lwgeom_free(lineout);

	/* test too many segments */
	linein = lwgeom_from_wkt("LINESTRING(0 0,10 0)", LW_PARSER_CHECK_NONE);
	lineout = lwgeom_segmentize2d(linein, 1e-100);
	CU_ASSERT_EQUAL(lineout, NULL);
	lwgeom_free(linein);

	/* test interruption */

	linein = lwgeom_from_wkt("LINESTRING(0 0,10 0)", LW_PARSER_CHECK_NONE);
	lwgeom_request_interrupt();
	lineout = lwgeom_segmentize2d(linein, INT32_MAX);
	CU_ASSERT_EQUAL(lineout, NULL);
	lwgeom_free(linein);

	linein = lwgeom_from_wkt("MULTILINESTRING((0 0,10 0),(20 0, 30 0))", LW_PARSER_CHECK_NONE);
	lwgeom_request_interrupt();
	lineout = lwgeom_segmentize2d(linein, INT32_MAX);
	CU_ASSERT_EQUAL(lineout, NULL);
	lwgeom_free(linein);

	linein = lwgeom_from_wkt(
	  "MULTIPOLYGON(((0 0,20 0,20 20,0 20,0 0),(2 2,2 4,4 4,4 2,2 2),(6 6,6 8,8 8,8 6,6 6)),((40 0,40 20,60 20,60 0,40 0),(42 2,42 4,44 4,44 2,42 2)))"
	  , LW_PARSER_CHECK_NONE);
	lwgeom_request_interrupt();
	lineout = lwgeom_segmentize2d(linein, INT32_MAX);
	CU_ASSERT_EQUAL(lineout, NULL);
	lwgeom_free(linein);

	linein = lwgeom_from_wkt(
	  "GEOMETRYCOLLECTION(MULTIPOLYGON(((0 0,20 0,20 20,0 20,0 0),(2 2,2 4,4 4,4 2,2 2),(6 6,6 8,8 8,8 6,6 6)),((40 0,40 20,60 20,60 0,40 0),(42 2,42 4,44 4,44 2,42 2))),MULTILINESTRING((0 0,10 0),(20 0, 30 0)),MULTIPOINT(0 0, 3 4))"
	  , LW_PARSER_CHECK_NONE);
	CU_ASSERT_FATAL(linein != NULL);
	lwgeom_request_interrupt();
	lineout = lwgeom_segmentize2d(linein, INT32_MAX);
	CU_ASSERT_EQUAL(lineout, NULL);
	lwgeom_free(linein);

	linein = lwgeom_from_wkt("LINESTRING(20 0, 30 0)", LW_PARSER_CHECK_NONE);
	CU_ASSERT_FATAL(linein != NULL);
	/* NOT INTERRUPTED */
	lineout = lwgeom_segmentize2d(linein, 5);
	CU_ASSERT_NOT_EQUAL_FATAL(lineout, NULL);
	strout = lwgeom_to_ewkt(lineout);
	ASSERT_STRING_EQUAL(strout, "LINESTRING(20 0,25 0,30 0)");
	lwfree(strout);
	lwgeom_free(linein);
	lwgeom_free(lineout);
}

static void
test_lwgeom_locate_along(void)
{
	LWGEOM *geom = NULL;
	LWGEOM *out = NULL;
	double measure = 105.0;
	char *str;

	/* ST_Locatealong(ST_GeomFromText('MULTILINESTRING M ((1 2 3, 5 4 5), (50 50 1, 60 60 200))'), 105) */
	geom = lwgeom_from_wkt("MULTILINESTRING M ((1 2 3, 5 4 5), (50 50 1, 60 60 200))", LW_PARSER_CHECK_NONE);
	out = lwgeom_locate_along(geom, measure, 0.0);
	str = lwgeom_to_wkt(out, WKT_ISO, 6, NULL);
	lwgeom_free(geom);
	lwgeom_free(out);
	ASSERT_STRING_EQUAL(str, "MULTIPOINT M ((55.226131 55.226131 105))");
	lwfree(str);

	/* ST_Locatealong(ST_GeomFromText('MULTILINESTRING M ((1 2 3, 5 4 5), (50 50 1, 60 60 200))'), 105) */
	geom = lwgeom_from_wkt("MULTILINESTRING M ((1 2 3, 3 4 2, 9 4 3), (1 2 3, 5 4 5), (50 50 1, 60 60 200))", LW_PARSER_CHECK_NONE);
	out = lwgeom_locate_along(geom, measure, 0.0);
	str = lwgeom_to_wkt(out, WKT_ISO, 6, NULL);
	lwgeom_free(geom);
	lwgeom_free(out);
	ASSERT_STRING_EQUAL(str, "MULTIPOINT M ((55.226131 55.226131 105))");
	lwfree(str);

	/* An empty multilinestring gives an empty multipoint, like an empty linestring */
	geom = lwgeom_from_wkt("MULTILINESTRING M EMPTY", LW_PARSER_CHECK_NONE);
	out = lwgeom_locate_along(geom, measure, 0.0);
	CU_ASSERT_PTR_NOT_NULL(out);
	str = lwgeom_to_wkt(out, WKT_ISO, 6, NULL);
	lwgeom_free(geom);
	lwgeom_free(out);
	ASSERT_STRING_EQUAL(str, "MULTIPOINT M EMPTY");
	lwfree(str);

	geom = lwgeom_from_wkt("LINESTRING M EMPTY", LW_PARSER_CHECK_NONE);
	out = lwgeom_locate_along(geom, measure, 0.0);
	CU_ASSERT_PTR_NOT_NULL(out);
	str = lwgeom_to_wkt(out, WKT_ISO, 6, NULL);
	lwgeom_free(geom);
	lwgeom_free(out);
	ASSERT_STRING_EQUAL(str, "MULTIPOINT M EMPTY");
	lwfree(str);
}

static void
test_lw_dist2d_pt_arc(void)
{
	/* int lw_dist2d_pt_arc(const POINT2D* P, const POINT2D* A1, const POINT2D* A2, const POINT2D* A3, DISTPTS* dl) */
	DISTPTS dl;
	POINT2D P, A1, A2, A3;
	int rv;


	/* Point within unit semicircle, 0.5 units from arc */
	A1.x = -1; A1.y = 0;
	A2.x = 0 ; A2.y = 1;
	A3.x = 1 ; A3.y = 0;
	P.x  = 0 ; P.y  = 0.5;

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_arc(&P, &A1, &A2, &A3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.5, 0.000001);

	/* Point outside unit semicircle, 0.5 units from arc */
	P.x  = 0 ; P.y  = 1.5;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_arc(&P, &A1, &A2, &A3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.5, 0.000001);

	/* Point outside unit semicircle, sqrt(2) units from arc end point*/
	P.x  = 0 ; P.y  = -1;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_arc(&P, &A1, &A2, &A3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, sqrt(2.0), 0.000001);

	/* Point outside unit semicircle, sqrt(2)-1 units from arc end point*/
	P.x  = 1 ; P.y  = 1;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_arc(&P, &A1, &A2, &A3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, sqrt(2.0)-1, 0.000001);

	/* Point on unit semicircle midpoint */
	P.x  = 0 ; P.y  = 1;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_arc(&P, &A1, &A2, &A3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0, 0.000001);

	/* Point on unit semicircle endpoint */
	P.x  = 1 ; P.y  = 0;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_arc(&P, &A1, &A2, &A3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0, 0.000001);

	/* Point on semicircle center */
	P.x  = 0 ; P.y  = 0;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_arc(&P, &A1, &A2, &A3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1, 0.000001);

	/* Point inside closed circle */
	P.x  = 0 ; P.y  = 0.5;
	A2.x = 1; A2.y = 0;
	A3 = A1;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_arc(&P, &A1, &A2, &A3, &dl);
	//printf("distance %g\n", dl.distance);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.5, 0.000001);
}

static void
test_lw_dist2d_seg_arc(void)
{
	/* int lw_dist2d_seg_arc(const POINT2D *A1, const POINT2D *A2, const POINT2D *B1, const POINT2D *B2, const POINT2D *B3, DISTPTS *dl) */

	DISTPTS dl;
	POINT2D A1, A2, B1, B2, B3;
	int rv;

	/* Unit semicircle */
	B1.x = -1; B1.y = 0;
	B2.x = 0 ; B2.y = 1;
	B3.x = 1 ; B3.y = 0;

	/* Edge above the unit semicircle */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -2; A1.y = 2;
	A2.x = 2 ; A2.y = 2;
	rv = lw_dist2d_seg_arc(&A1, &A2, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1, 0.000001);

	/* Edge to the right of the unit semicircle */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = 2; A1.y = -2;
	A2.x = 2; A2.y = 2;
	rv = lw_dist2d_seg_arc(&A1, &A2, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1, 0.000001);

	/* Edge to the left of the unit semicircle */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -2; A1.y = -2;
	A2.x = -2; A2.y = 2;
	rv = lw_dist2d_seg_arc(&A1, &A2, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1, 0.000001);

	/* Edge within the unit semicircle */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = 0; A1.y = 0;
	A2.x = 0; A2.y = 0.5;
	rv = lw_dist2d_seg_arc(&A1, &A2, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.5, 0.000001);

	/* Edge grazing the unit semicircle */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -2; A1.y = 1;
	A2.x =  2; A2.y = 1;
	rv = lw_dist2d_seg_arc(&A1, &A2, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0., 0.000001);

	/* Line grazing the unit semicircle, but edge not */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = 1; A1.y = 1;
	A2.x = 2; A2.y = 1;
	rv = lw_dist2d_seg_arc(&A1, &A2, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, sqrt(2.0)-1, 0.000001);

	/* Edge intersecting the unit semicircle */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = 0; A1.y = 0;
	A2.x = 2; A2.y = 2;
	rv = lw_dist2d_seg_arc(&A1, &A2, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0, 0.000001);

	/* Line intersecting the unit semicircle, but edge not */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -1; A1.y = 1;
	A2.x = -2; A2.y = 2;
	rv = lw_dist2d_seg_arc(&A1, &A2, &B1, &B2, &B3, &dl);
	//printf("distance %g\n", dl.distance);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, sqrt(2.0)-1, 0.000001);
}

static void
test_lw_dist2d_arc_arc(void)
{
	/* lw_dist2d_arc_arc(const POINT2D *A1, const POINT2D *A2, const POINT2D *A3,
	                     const POINT2D *B1, const POINT2D *B2, const POINT2D *B3,
	                     DISTPTS *dl) */
	DISTPTS dl;
	POINT2D A1, A2, A3, B1, B2, B3;
	int rv;

	/* Ticket #4326 */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -1.0; A1.y =  4.0;
	A2.x =  0.0; A2.y =  5.0;
	A3.x =  1.0; A3.y =  4.0;
	B1.x =  1.0; B1.y =  6.0;
	B2.x =  6.0; B2.y =  1.0;
	B3.x =  9.0; B3.y =  7.0;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.0475666, 0.000001);

	/* Unit semicircle at 0,0 */
	B1.x = -1; B1.y = 0;
	B2.x = 0 ; B2.y = 1;
	B3.x = 1 ; B3.y = 0;

	/* Arc inside the semicircle */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x =  0;   A1.y = .5;
	A2.x = -0.3; A2.y = .5;
	A3.x =  0;   A3.y = .6;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	printf("%g\n", dl.distance);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.271798, 0.000001);

	/* Arc inside the semicircle */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -0.5; A1.y = .5;
	A2.x = -0.4; A2.y = .2;
	A3.x =  0;   A3.y = 0;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.292893, 0.000001);

	/* Arc above the unit semicircle */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -1; A1.y = 3;
	A2.x = 0 ; A2.y = 2;
	A3.x = 1 ; A3.y = 3;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1, 0.000001);

	/* Arc grazes the unit semicircle */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -1; A1.y = 2;
	A2.x = 0 ; A2.y = 1;
	A3.x = 1 ; A3.y = 2;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0, 0.000001);

	/* Circles intersect, but arcs do not */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -1; A1.y =  1;
	A2.x =  0; A2.y =  2;
	A3.x =  1; A3.y =  1;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, sqrt(2)-1, 0.000001);

	/* Circles and arcs intersect */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -1; A1.y =  1;
	A2.x =  0; A2.y =  0;
	A3.x =  1; A3.y =  1;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0, 0.000001);

	/* Closed circle */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -2.0; A1.y = -0.1;
	A2.x =  1.5; A2.y = -0.1;
	A3.x =  -2.0; A3.y = -0.1;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.480742, 0.0001);

	/* Concentric: and fully parallel */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -2.0; A1.y = 0.0;
	A2.x =  0.0; A2.y = 2.0;
	A3.x =  2.0; A3.y = 0.0;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1.0, 0.000001);

	/* Concentric: with A fully included in B's range */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -0.5 / sqrt(2.0); A1.y =  0.5 / sqrt(2.0);
	A2.x =  0.0;             A2.y =  0.5;
	A3.x =  0.5 / sqrt(2.0); A3.y =  0.5 / sqrt(2.0);
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.5, 0.000001);

	/* Concentric: with A partially included in B's range */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -0.5 / sqrt(2.0); A1.y = -0.5 / sqrt(2.0);
	A2.x = -0.5;             A2.y =  0.0;
	A3.x = -0.5 / sqrt(2.0); A3.y = 0.5 / sqrt(2.0);
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.5, 0.000001);

	/* Concentric: with A and B without parallel segments */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -0.5 / sqrt(2.0); A1.y = -0.5 / sqrt(2.0);
	A2.x =  0.0;             A2.y = -0.5;
	A3.x =  0.5 / sqrt(2.0); A3.y = -0.5 / sqrt(2.0);
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.736813, 0.000001);

	/* Concentric: Arcs are the same */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -1.0; A1.y =  0.0;
	A2.x =  0.0; A2.y =  1.0;
	A3.x =  1.0; A3.y =  0.0;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.0, 0.000001);

	/* Check different orientations */
	B1.x = -10.0;  B1.y =  0.0;
	B2.x =   0.0 ; B2.y = 10.0;
	B3.x =  10.0 ; B3.y =  0.0;

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -22.0; A1.y =   0.0;
	A2.x = -17.0; A2.y =  -5.0;
	A3.x = -12.0; A3.y =   0.0;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 2.0, 0.000001);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -19.0; A1.y =   0.0;
	A2.x = -14.0; A2.y =  -5.0;
	A3.x = - 9.0; A3.y =   0.0;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1.0, 0.000001);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -9.0;  A1.y =   0.0;
	A2.x = -4.0;  A2.y =  -5.0;
	A3.x =  1.0;  A3.y =   0.0;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1.0, 0.000001);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -1.0;  A1.y =   0.0;
	A2.x =  4.0;  A2.y =  -5.0;
	A3.x =  9.0;  A3.y =   0.0;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1.0, 0.000001);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x =  1.0;  A1.y =   0.0;
	A2.x =  6.0;  A2.y =  -5.0;
	A3.x = 11.0;  A3.y =   0.0;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1.0, 0.000001);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = 11.0;  A1.y =   0.0;
	A2.x = 16.0;  A2.y =  -5.0;
	A3.x = 21.0;  A3.y =   0.0;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1.0, 0.000001);


	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -15.0; A1.y =  -6.0;
	A2.x = -10.0; A2.y =  -1.0;
	A3.x = - 5.0; A3.y =  -6.0;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1.0, 0.000001);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -5.0; A1.y =  0.0;
	A2.x =  0.0; A2.y =  5.0;
	A3.x =  5.0; A3.y =  0.0;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 5.0, 0.000001);

	lw_dist2d_distpts_init(&dl, DIST_MIN);
	A1.x = -5.0; A1.y =  0.0;
	A2.x =  0.0; A2.y = -5.0;
	A3.x =  5.0; A3.y =  0.0;
	rv = lw_dist2d_arc_arc(&A1, &A2, &A3, &B1, &B2, &B3, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 5.0, 0.000001);

}

static void
test_lw_arc_length(void)
{
/* double lw_arc_length(const POINT2D *A1, const POINT2D *A2, const POINT2D *A3) */

	POINT2D A1, A2, A3;
	double d;

	/* Unit semicircle at 0,0 */
	A1.x = -1; A1.y = 0;
	A2.x = 0 ; A2.y = 1;
	A3.x = 1 ; A3.y = 0;

	/* Arc above the unit semicircle */
	d = lw_arc_length(&A1, &A2, &A3);
	CU_ASSERT_DOUBLE_EQUAL(d, M_PI, 0.000001);
	d = lw_arc_length(&A3, &A2, &A1);
	CU_ASSERT_DOUBLE_EQUAL(d, M_PI, 0.000001);

	/* Unit semicircle at 0,0 */
	A1.x = 0; A1.y = 1;
	A2.x = 1; A2.y = 0;
	A3.x = 0; A3.y = -1;

	/* Arc to right of the unit semicircle */
	d = lw_arc_length(&A1, &A2, &A3);
	CU_ASSERT_DOUBLE_EQUAL(d, M_PI, 0.000001);
	d = lw_arc_length(&A3, &A2, &A1);
	CU_ASSERT_DOUBLE_EQUAL(d, M_PI, 0.000001);

	/* Unit 3/4 circle at 0,0 */
	A1.x = -1; A1.y = 0;
	A2.x = 1; A2.y = 0;
	A3.x = 0; A3.y = -1;

	/* Arc to right of the unit semicircle */
	d = lw_arc_length(&A1, &A2, &A3);
	CU_ASSERT_DOUBLE_EQUAL(d, 3*M_PI_2, 0.000001);
	d = lw_arc_length(&A3, &A2, &A1);
	CU_ASSERT_DOUBLE_EQUAL(d, 3*M_PI_2, 0.000001);
}

static void
test_lw_dist2d_pt_ptarrayarc(void)
{
	/* lw_dist2d_pt_ptarrayarc(const POINT2D *p, const POINTARRAY *pa, DISTPTS *dl) */
	DISTPTS dl;
	int rv;
	LWLINE *lwline;
	POINT2D P;

	/* Unit semi-circle above X axis */
	lwline = lwgeom_as_lwline(lwgeom_from_text("LINESTRING(-1 0, 0 1, 1 0)"));

	/* Point at origin */
	P.x = P.y = 0;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_ptarrayarc(&P, lwline->points, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1, 0.000001);

	/* Point above arc on Y axis */
	P.y = 2;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_ptarrayarc(&P, lwline->points, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1, 0.000001);

	/* Point 45 degrees off arc, 2 radii from center */
	P.y = P.x = 2 * cos(M_PI_4);
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_ptarrayarc(&P, lwline->points, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1, 0.000001);

	/* Four unit semi-circles surrounding the 2x2 box around origin */
	lwline_free(lwline);
	lwline = lwgeom_as_lwline(lwgeom_from_text("LINESTRING(-1 -1, -2 0, -1 1, 0 2, 1 1, 2 0, 1 -1, 0 -2, -1 -1)"));

	/* Point at origin */
	P.x = P.y = 0;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_ptarrayarc(&P, lwline->points, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, sqrt(2.0), 0.000001);

	/* Point on box edge */
	P.x = -1; P.y = 0;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_ptarrayarc(&P, lwline->points, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1, 0.000001);

	/* Point within a semicircle lobe */
	P.x = -1.5; P.y = 0;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_ptarrayarc(&P, lwline->points, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.5, 0.000001);

	/* Point outside a semicircle lobe */
	P.x = -2.5; P.y = 0;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_ptarrayarc(&P, lwline->points, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.5, 0.000001);

	/* Point outside a semicircle lobe */
	P.y = -2.5; P.x = 0;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_ptarrayarc(&P, lwline->points, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.5, 0.000001);

	/* Point outside a semicircle lobe */
	P.y = 2; P.x = 1;
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_pt_ptarrayarc(&P, lwline->points, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, sqrt(2.0)-1.0, 0.000001);

	/* Clean up */
	lwline_free(lwline);
}

static void
test_lw_dist2d_ptarray_ptarrayarc(void)
{
	/* int lw_dist2d_ptarray_ptarrayarc(const POINTARRAY *pa, const POINTARRAY *pb, DISTPTS *dl) */
	DISTPTS dl;
	int rv;
	LWLINE *lwline1;
	LWLINE *lwline2;

	/* Unit semi-circle above X axis */
	lwline1 = lwgeom_as_lwline(lwgeom_from_text("LINESTRING(-1 0, 0 1, 1 0)"));

	/* Line above top of semi-circle */
	lwline2 = lwgeom_as_lwline(lwgeom_from_text("LINESTRING(-2 2, -1 2, 1 2, 2 2)"));
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_ptarray_ptarrayarc(lwline2->points, lwline1->points, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1, 0.000001);

	/* Reversed arguments, should fail */
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	cu_error_msg_reset();
	rv = lw_dist2d_ptarray_ptarrayarc(lwline1->points, lwline2->points, &dl);
	//printf("%s\n", cu_error_msg);
	CU_ASSERT_EQUAL( rv, LW_FAILURE );
	ASSERT_STRING_EQUAL(cu_error_msg, "lw_dist2d_ptarray_ptarrayarc: Non-arc input");

	lwline_free(lwline2);

	/* Line along side of semi-circle */
	lwline2 = lwgeom_as_lwline(lwgeom_from_text("LINESTRING(-2 -3, -2 -2, -2 2, -2 3)"));
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	rv = lw_dist2d_ptarray_ptarrayarc(lwline2->points, lwline1->points, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 1, 0.000001);

	/* Four unit semi-circles surrounding the 2x2 box around origin */
	lwline_free(lwline1);
	lwline_free(lwline2);
	lwline1 = lwgeom_as_lwline(lwgeom_from_text("LINESTRING(-1 -1, -2 0, -1 1, 0 2, 1 1, 2 0, 1 -1, 0 -2, -1 -1)"));
	lwline2 = lwgeom_as_lwline(lwgeom_from_text("LINESTRING(-2.5 -3, -2.5 -2, -2.5 2, -2.5 3)"));
	rv = lw_dist2d_ptarray_ptarrayarc(lwline2->points, lwline1->points, &dl);
	CU_ASSERT_EQUAL( rv, LW_SUCCESS );
	CU_ASSERT_DOUBLE_EQUAL(dl.distance, 0.5, 0.000001);

	lwline_free(lwline2);
	lwline_free(lwline1);
}

static void
test_lw_dist2d_ptarrayarc_ptarrayarc_rejects_even_point_count(void)
{
	DISTPTS dl;
	int rv;
	LWLINE *valid;
	LWLINE *invalid;

	valid = lwgeom_as_lwline(lwgeom_from_text("LINESTRING(-1 0, 0 1, 1 0)"));
	invalid = lwgeom_as_lwline(lwgeom_from_text("LINESTRING(-2 2, -1 2, 1 2, 2 2)"));
	lw_dist2d_distpts_init(&dl, DIST_MIN);
	cu_error_msg_reset();
	rv = lw_dist2d_ptarrayarc_ptarrayarc(valid->points, invalid->points, &dl);
	CU_ASSERT_EQUAL(rv, LW_FAILURE);
	ASSERT_STRING_EQUAL(cu_error_msg, "lw_dist2d_ptarrayarc_ptarrayarc: Non-arc input");

	lwgeom_free((LWGEOM *)invalid);
	lwgeom_free((LWGEOM *)valid);
}

static void
test_lwgeom_tcpa(void)
{
	LWGEOM *g1, *g2;
	double m, dist;

	/* Invalid input, lack of dimensions */

	g1 = lwgeom_from_wkt("LINESTRING M(0 0 1, 0 0 1)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING (0 0 2, 0 0 5)", LW_PARSER_CHECK_NONE);
	m = lwgeom_tcpa(g1, g2, NULL);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, -1.0);
	ASSERT_STRING_EQUAL(cu_error_msg, "lwgeom_cpa_lines: Both input geometries must have a measure dimension");

	/* Invalid input, not linestrings */

	g1 = lwgeom_from_wkt("LINESTRING M(0 0 1, 0 0 1)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("POINT M (0 0 2)", LW_PARSER_CHECK_NONE);
	m = lwgeom_tcpa(g1, g2, NULL);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, -1.0);
	ASSERT_STRING_EQUAL(cu_error_msg, "lwgeom_cpa_lines: Both input geometries must be linestrings");

	/* Invalid input, too short linestring */

	g1 = lwgeom_from_wkt("LINESTRING M(0 0 1, 10 0 10)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(2 0 1)", LW_PARSER_CHECK_NONE);
	dist = -77;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(dist, -77.0); /* not touched */
	ASSERT_DOUBLE_EQUAL(m, -1.0);
	ASSERT_STRING_EQUAL(cu_error_msg,
			    "lwgeom_cpa_lines: Both input lines must have at least 2 points" /* should be accepted
									      ? */

	);

	/* Invalid input, empty linestring */

	g1 = lwgeom_from_wkt("LINESTRING M(0 0 1, 10 0 10)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M EMPTY", LW_PARSER_CHECK_NONE);
	m = lwgeom_tcpa(g1, g2, NULL);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, -1.0);
	ASSERT_STRING_EQUAL(cu_error_msg, "lwgeom_cpa_lines: Both input lines must have at least 2 points"

	);

	/* Timeranges do not overlap */

	g1 = lwgeom_from_wkt("LINESTRING M(0 0 1, 0 0 1)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(0 0 2, 0 0 5)", LW_PARSER_CHECK_NONE);
	m = lwgeom_tcpa(g1, g2, NULL);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, -2.0); /* means timeranges do not overlap */

	/* One of the tracks is still, the other passes to that point */

	g1 = lwgeom_from_wkt("LINESTRING M(0 0 1, 0 0 1)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(0 0 1, 0 0 5)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	ASSERT_DOUBLE_EQUAL(m, 1.0);
	ASSERT_DOUBLE_EQUAL(dist, 0.0);
	CU_ASSERT( lwgeom_cpa_within(g1, g2, 0.0) == LW_TRUE );
	lwgeom_free(g1);
	lwgeom_free(g2);

	/* One of the tracks is still, the other passes at 10 meters from point */

	g1 = lwgeom_from_wkt("LINESTRING M(0 0 1, 0 0 5)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(-10 10 1, 10 10 5)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	ASSERT_DOUBLE_EQUAL(m, 3.0);
	ASSERT_DOUBLE_EQUAL(dist, 10.0);
	CU_ASSERT( lwgeom_cpa_within(g1, g2, 11.0) == LW_TRUE );
	CU_ASSERT( lwgeom_cpa_within(g1, g2, 10.0) == LW_TRUE );
	CU_ASSERT( lwgeom_cpa_within(g1, g2, 9.0) == LW_FALSE );
	lwgeom_free(g1);
	lwgeom_free(g2);

	/* Equal tracks, 2d */

	g1 = lwgeom_from_wkt("LINESTRING M(0 0 10, 10 0 20)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(0 0 10, 10 0 20)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, 10.0);
	ASSERT_DOUBLE_EQUAL(dist, 0.0);

	/* Reversed tracks, 2d */

	g1 = lwgeom_from_wkt("LINESTRING M(0 0 10, 10 0 20)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(10 0 10, 0 0 20)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, 15.0);
	ASSERT_DOUBLE_EQUAL(dist, 0.0);

	/*  Parallel tracks, same speed, 2d */

	g1 = lwgeom_from_wkt("LINESTRING M(2 0 10, 12 0 20)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(13 0 10, 23 0 20)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, 10.0);
	ASSERT_DOUBLE_EQUAL(dist, 11.0);

	/*  Parallel tracks, different speed (g2 gets closer as time passes), 2d */

	g1 = lwgeom_from_wkt("LINESTRING M(4 0 10, 10 0 20)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(2 0 10,  9 0 20)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, 20.0);
	ASSERT_DOUBLE_EQUAL(dist, 1.0);

	/*  Parallel tracks, different speed (g2 left behind as time passes), 2d */

	g1 = lwgeom_from_wkt("LINESTRING M(4 0 10, 10 0 20)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(2 0 10,  6 0 20)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, 10.0);
	ASSERT_DOUBLE_EQUAL(dist, 2.0);

	/* Tracks, colliding, 2d */

	g1 = lwgeom_from_wkt("LINESTRING M(0 0 0, 10 0 10)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(5 -8 0,  5 8 10)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, 5.0);
	ASSERT_DOUBLE_EQUAL(dist, 0.0);

	/* Tracks crossing, NOT colliding, 2d */

	g1 = lwgeom_from_wkt("LINESTRING M(0 0 0, 10 0 10)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(8 -5 0,  8 5 10)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, 6.5);
	ASSERT_DOUBLE_EQUAL(rint(dist*100), 212.0);

	/*  Same origin, different direction, 2d */

	g1 = lwgeom_from_wkt("LINESTRING M(0 0 1, 10 0 10)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(0 0 1, -100 0 10)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, 1.0);
	ASSERT_DOUBLE_EQUAL(dist, 0.0);

	/*  Same ending, different direction, 2d */

	g1 = lwgeom_from_wkt("LINESTRING M(10 0 1, 0 0 10)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(0 -100 1, 0 0 10)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, 10.0);
	ASSERT_DOUBLE_EQUAL(dist, 0.0);

	/* Converging tracks, 3d */

	g1 = lwgeom_from_wkt("LINESTRING ZM(0 0 0 10, 10 0 0 20)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING ZM(0 0 8 10, 10 0 5 20)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, 20.0);
	ASSERT_DOUBLE_EQUAL(dist, 5.0);

	/* G1 stops at t=1 until t=4 to let G2 pass by, then continues */
	/* G2 passes at 1 meter from G1 t=3 */

	g1 = lwgeom_from_wkt("LINESTRING M(0 0 0, 0 1 1, 0 1 4, 0 10 13)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M(-10 2 0, 0 2 3, 12 2 13)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, 3.0);
	ASSERT_DOUBLE_EQUAL(dist, 1.0);

	/* Test for https://trac.osgeo.org/postgis/ticket/3136 */

	g1 = lwgeom_from_wkt("LINESTRING M (0 0 1432291464,2 0 1432291536) ", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRING M (0 0 1432291464,1 0 1432291466.25,2 0 1432291500)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, 1432291464.0);
	ASSERT_DOUBLE_EQUAL(dist, 0.0);

	/* Tracks share a single point in time */

	g1 = lwgeom_from_wkt("LINESTRINGM(0 0 0, 1 0 2)", LW_PARSER_CHECK_NONE);
	g2 = lwgeom_from_wkt("LINESTRINGM(0 0 2, 1 0 3)", LW_PARSER_CHECK_NONE);
	dist = -1;
	m = lwgeom_tcpa(g1, g2, &dist);
	lwgeom_free(g1);
	lwgeom_free(g2);
	ASSERT_DOUBLE_EQUAL(m, 2.0);
	ASSERT_DOUBLE_EQUAL(dist, 1.0);

}

static void
test_lwgeom_is_trajectory(void)
{
	LWGEOM *g;
	int ret;

	g = lwgeom_from_wkt("POINT M(0 0 1)", LW_PARSER_CHECK_NONE);
	ret = lwgeom_is_trajectory(g);
	lwgeom_free(g);
	ASSERT_INT_EQUAL(ret, LW_FALSE); /* not a linestring */

	g = lwgeom_from_wkt("LINESTRING Z(0 0 1, 0 0 1)", LW_PARSER_CHECK_NONE);
	ret = lwgeom_is_trajectory(g);
	lwgeom_free(g);
	ASSERT_INT_EQUAL(ret, LW_FALSE); /* no measure */

	g = lwgeom_from_wkt("LINESTRING M(0 0 1, 0 0 1)", LW_PARSER_CHECK_NONE);
	ret = lwgeom_is_trajectory(g);
	lwgeom_free(g);
	ASSERT_INT_EQUAL(ret, LW_FALSE); /* same measure in two points */

	g = lwgeom_from_wkt("LINESTRING M(0 0 1, 0 0 0)", LW_PARSER_CHECK_NONE);
	ret = lwgeom_is_trajectory(g);
	lwgeom_free(g);
	ASSERT_INT_EQUAL(ret, LW_FALSE); /* backward measure */

	g = lwgeom_from_wkt("LINESTRING M(0 0 1, 1 0 3, 2 2 2)", LW_PARSER_CHECK_NONE);
	ret = lwgeom_is_trajectory(g);
	lwgeom_free(g);
	ASSERT_INT_EQUAL(ret, LW_FALSE); /* backward measure */

	g = lwgeom_from_wkt("LINESTRING M(0 0 1, 0 0 2)", LW_PARSER_CHECK_NONE);
	ret = lwgeom_is_trajectory(g);
	lwgeom_free(g);
	ASSERT_INT_EQUAL(ret, LW_TRUE); /* ok (still) */

	g = lwgeom_from_wkt("LINESTRING M EMPTY", LW_PARSER_CHECK_NONE);
	ret = lwgeom_is_trajectory(g);
	lwgeom_free(g);
	ASSERT_INT_EQUAL(ret, LW_TRUE); /* ok (empty) */

	g = lwgeom_from_wkt("LINESTRING M (0 0 1)", LW_PARSER_CHECK_NONE);
	ret = lwgeom_is_trajectory(g);
	lwgeom_free(g);
	ASSERT_INT_EQUAL(ret, LW_TRUE); /* ok (corner case) */
}

/* G2: polygon and curvepolygon containment/hole/boundary/NURBS/DIST_MAX distance */
static void
test_poly_curvepoly_containment_distance(void)
{
	struct {
		const char *wkt1;
		const char *wkt2;
		int mode;
		double expected_dist;
		double expected_x;
		double expected_y;
		int check_point;
	} cases[] = {
	    /* Poly1 first vertex inside Poly2 outer ring */
	    {"POLYGON((2 2,4 2,4 4,2 4,2 2))", "POLYGON((0 0,10 0,10 10,0 10,0 0))", DIST_MIN, 0.0, 2.0, 2.0, 1},
	    /* Reverse order: Poly2 first vertex inside Poly1 outer ring */
	    {"POLYGON((0 0,10 0,10 10,0 10,0 0))", "POLYGON((2 2,4 2,4 4,2 4,2 2))", DIST_MIN, 0.0, 2.0, 2.0, 1},
	    /* Boundary contact at first vertex (LW_BOUNDARY) */
	    {"POLYGON((0 5,2 5,2 7,0 7,0 5))", "POLYGON((0 0,10 0,10 10,0 10,0 0))", DIST_MIN, 0.0, 0.0, 5.0, 1},
	    /* Poly2 inside a hole of Poly1 */
	    {"POLYGON((0 0,10 0,10 10,0 10,0 0),(2 2,2 8,8 8,8 2,2 2))",
	     "POLYGON((4 4,5 4,5 5,4 5,4 4))",
	     DIST_MIN,
	     2.0,
	     0.0,
	     0.0,
	     0},
	    /* Reverse order: Poly1 inside a hole of Poly2 */
	    {"POLYGON((4 4,5 4,5 5,4 5,4 4))",
	     "POLYGON((0 0,10 0,10 10,0 10,0 0),(2 2,2 8,8 8,8 2,2 2))",
	     DIST_MIN,
	     2.0,
	     0.0,
	     0.0,
	     0},
	    /* DIST_MAX ignores containment and uses outer rings */
	    {"POLYGON((2 2,4 2,4 4,2 4,2 2))",
	     "POLYGON((0 0,10 0,10 10,0 10,0 0))",
	     DIST_MAX,
	     hypot(8.0, 8.0),
	     0.0,
	     0.0,
	     0},
	    /* CurvePolygon containing CurvePolygon (circular + compound) */
	    {"CURVEPOLYGON(CIRCULARSTRING(0 0,5 5,10 0,5 -5,0 0))",
	     "CURVEPOLYGON((4 1,6 1,6 2,4 2,4 1))",
	     DIST_MIN,
	     0.0,
	     4.0,
	     1.0,
	     1},
	    {"CURVEPOLYGON((4 1,6 1,6 2,4 2,4 1))",
	     "CURVEPOLYGON(COMPOUNDCURVE(CIRCULARSTRING(0 0,5 5,10 0),(10 0,0 0)))",
	     DIST_MIN,
	     0.0,
	     4.0,
	     1.0,
	     1},
	    /* CurvePolygon with NURBS ring containing inner CurvePolygon */
	    {"CURVEPOLYGON(NURBSCURVE(2,(0 0,5 10,10 0,5 -10,0 0)))",
	     "CURVEPOLYGON((4 1,6 1,6 2,4 2,4 1))",
	     DIST_MIN,
	     0.0,
	     4.0,
	     1.0,
	     1},
	    /* CurvePolygon with hole */
	    {"CURVEPOLYGON((0 0,10 0,10 10,0 10,0 0),(2 2,2 8,8 8,8 2,2 2))",
	     "CURVEPOLYGON((4 4,5 4,5 5,4 5,4 4))",
	     DIST_MIN,
	     2.0,
	     0.0,
	     0.0,
	     0},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		LWGEOM *g1 = lwgeom_from_wkt(cases[i].wkt1, LW_PARSER_CHECK_NONE);
		LWGEOM *g2 = lwgeom_from_wkt(cases[i].wkt2, LW_PARSER_CHECK_NONE);
		DISTPTS dl;
		int rv;

		CU_ASSERT_PTR_NOT_NULL_FATAL(g1);
		CU_ASSERT_PTR_NOT_NULL_FATAL(g2);
		lw_dist2d_distpts_init(&dl, cases[i].mode);
		if (g1->type == POLYGONTYPE)
			rv = lw_dist2d_poly_poly((LWPOLY *)g1, (LWPOLY *)g2, &dl);
		else
			rv = lw_dist2d_curvepoly_curvepoly((LWCURVEPOLY *)g1, (LWCURVEPOLY *)g2, &dl);

		CU_ASSERT_EQUAL(rv, LW_TRUE);
		CU_ASSERT_DOUBLE_EQUAL(dl.distance, cases[i].expected_dist, 1e-9);
		if (cases[i].check_point)
		{
			CU_ASSERT_DOUBLE_EQUAL(dl.p1.x, cases[i].expected_x, 1e-9);
			CU_ASSERT_DOUBLE_EQUAL(dl.p1.y, cases[i].expected_y, 1e-9);
			CU_ASSERT_DOUBLE_EQUAL(dl.p2.x, cases[i].expected_x, 1e-9);
			CU_ASSERT_DOUBLE_EQUAL(dl.p2.y, cases[i].expected_y, 1e-9);
		}
		lwgeom_free(g1);
		lwgeom_free(g2);
	}
}

/* G4: 2D and 3D collection distance with empty first, middle, and last members */
static void
test_dist_collection_empty_positions(void)
{
	const char *empty_positions[] = {
	    "GEOMETRYCOLLECTION Z(POINT Z EMPTY, POINT Z(2 0 1), POINT Z(10 0 1))",
	    "GEOMETRYCOLLECTION Z(POINT Z(2 0 1), POINT Z EMPTY, POINT Z(10 0 1))",
	    "GEOMETRYCOLLECTION Z(POINT Z(2 0 1), POINT Z(10 0 1), POINT Z EMPTY)",
	    "GEOMETRYCOLLECTION Z(POINT Z EMPTY, POINT Z(2 0 1), POINT Z EMPTY, POINT Z(10 0 1), POINT Z EMPTY)",
	};
	const char *other = "GEOMETRYCOLLECTION Z(POINT Z EMPTY, POINT Z(5 0 1), POINT Z EMPTY)";
	const char *all_empty = "GEOMETRYCOLLECTION Z(POINT Z EMPTY, LINESTRING Z EMPTY)";

	for (size_t i = 0; i < sizeof(empty_positions) / sizeof(empty_positions[0]); i++)
	{
		LWGEOM *g_coll = lwgeom_from_wkt(empty_positions[i], LW_PARSER_CHECK_NONE);
		LWGEOM *g_other = lwgeom_from_wkt(other, LW_PARSER_CHECK_NONE);
		LWGEOM *g_scalar = lwgeom_from_wkt("POINT Z(5 0 1)", LW_PARSER_CHECK_NONE);
		LWGEOM *cp;
		const POINT2D *p2d;

		CU_ASSERT_PTR_NOT_NULL_FATAL(g_coll);
		CU_ASSERT_PTR_NOT_NULL_FATAL(g_other);
		CU_ASSERT_PTR_NOT_NULL_FATAL(g_scalar);

		/* Both orders against collection */
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d(g_coll, g_other), 3.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d(g_other, g_coll), 3.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance3d(g_coll, g_other), 3.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance3d(g_other, g_coll), 3.0, 1e-9);

		/* Both orders against scalar */
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d(g_coll, g_scalar), 3.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d(g_scalar, g_coll), 3.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance3d(g_coll, g_scalar), 3.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance3d(g_scalar, g_coll), 3.0, 1e-9);

		/* Closest point returns (2,0) on g_coll and (5,0) on g_other */
		cp = lwgeom_closest_point(g_coll, g_other);
		CU_ASSERT_PTR_NOT_NULL_FATAL(cp);
		p2d = getPoint2d_cp(lwgeom_as_lwpoint(cp)->point, 0);
		CU_ASSERT_DOUBLE_EQUAL(p2d->x, 2.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(p2d->y, 0.0, 1e-9);
		lwgeom_free(cp);

		cp = lwgeom_closest_point(g_other, g_coll);
		CU_ASSERT_PTR_NOT_NULL_FATAL(cp);
		p2d = getPoint2d_cp(lwgeom_as_lwpoint(cp)->point, 0);
		CU_ASSERT_DOUBLE_EQUAL(p2d->x, 5.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(p2d->y, 0.0, 1e-9);
		lwgeom_free(cp);

		cp = lwgeom_closest_point_3d(g_coll, g_other);
		CU_ASSERT_PTR_NOT_NULL_FATAL(cp);
		CU_ASSERT_DOUBLE_EQUAL(getPoint3dz(lwgeom_as_lwpoint(cp)->point, 0).x, 2.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(getPoint3dz(lwgeom_as_lwpoint(cp)->point, 0).z, 1.0, 1e-9);
		lwgeom_free(cp);

		cp = lwgeom_closest_point_3d(g_other, g_coll);
		CU_ASSERT_PTR_NOT_NULL_FATAL(cp);
		CU_ASSERT_DOUBLE_EQUAL(getPoint3dz(lwgeom_as_lwpoint(cp)->point, 0).x, 5.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(getPoint3dz(lwgeom_as_lwpoint(cp)->point, 0).z, 1.0, 1e-9);
		lwgeom_free(cp);

		lwgeom_free(g_coll);
		lwgeom_free(g_other);
		lwgeom_free(g_scalar);
	}

	/* CurvePolygon exception in 2D distance plus all-empty handling */
	{
		LWGEOM *cp_poly = lwgeom_from_wkt("CURVEPOLYGON((0 0,2 0,2 2,0 2,0 0))", LW_PARSER_CHECK_NONE);
		LWGEOM *cp_empty = lwgeom_from_wkt("CURVEPOLYGON EMPTY", LW_PARSER_CHECK_NONE);
		LWGEOM *pt = lwgeom_from_wkt("POINT(5 0)", LW_PARSER_CHECK_NONE);
		LWGEOM *empty_coll = lwgeom_from_wkt(all_empty, LW_PARSER_CHECK_NONE);

		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d(cp_poly, pt), 3.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d(pt, cp_poly), 3.0, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d(cp_empty, pt), FLT_MAX, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d(pt, cp_empty), FLT_MAX, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d(empty_coll, pt), FLT_MAX, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance2d(pt, empty_coll), FLT_MAX, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance3d(empty_coll, pt), FLT_MAX, 1e-9);
		CU_ASSERT_DOUBLE_EQUAL(lwgeom_mindistance3d(pt, empty_coll), FLT_MAX, 1e-9);

		lwgeom_free(cp_poly);
		lwgeom_free(cp_empty);
		lwgeom_free(pt);
		lwgeom_free(empty_coll);
	}
}

static void
test_lwline_calibrate_duplicates_and_tree(void)
{
	const uint32_t nv = 200;
	POINTARRAY *pa = ptarray_construct_empty(LW_FALSE, LW_FALSE, nv);
	for (uint32_t i = 0; i < nv; i++)
	{
		/* Duplicate vertex at i=50 exercises zero-length segment handling alongside tree search. */
		uint32_t k = (i == 50) ? 49 : i;
		POINT4D p = {k * 3.0, (k % 7) * 2.0 - 6.0, 0.0, 0.0};
		ptarray_append_point(pa, &p, LW_TRUE);
	}
	LWLINE *line = lwline_construct(SRID_UNKNOWN, NULL, pa);
	double start_m = 0.0, end_m = 1000.0;

	/* Distinct XY points plus duplicates trigger the rect_tree_from_ptarray path (>4 groups, >16 vertices). */
	LWGEOM *mp = lwgeom_from_wkt(
	    "MULTIPOINT M((3 -4 10),(15 4 20),(30 0 30),(90 -2 40),(180 2 50),(300 -2 60),(15 4 20),(15 4 20))",
	    LW_PARSER_CHECK_NONE);
	LWLINE *cal = lwline_calibrate(line, mp, 1.0, &start_m, &end_m);
	CU_ASSERT_PTR_NOT_NULL_FATAL(cal);
	CU_ASSERT_EQUAL(cal->points->npoints, nv);
	const uint32_t check_idx[] = {1, 5, 10, 30, 60, 100};
	for (uint32_t j = 0; j < sizeof(check_idx) / sizeof(*check_idx); j++)
	{
		POINT4D pt;
		getPoint4d_p(cal->points, check_idx[j], &pt);
		CU_ASSERT_DOUBLE_EQUAL(pt.m, 10.0 * (j + 1U), 0.0);
	}
	lwline_free(cal);
	lwgeom_free(mp);

	/* Error-order preservation and duplicate-XY measure conflict. */
	LWGEOM *bad_m = lwgeom_from_wkt("MULTIPOINT M((3 -4 1),(3 -4 2))", LW_PARSER_CHECK_NONE);
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwline_calibrate(line, bad_m, 10.0, &start_m, &end_m));
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "lwline_calibrate: Calibration anchors at the same location have different measures");
	lwgeom_free(bad_m);

	LWGEOM *bad1 = lwgeom_from_wkt("GEOMETRYCOLLECTION M(POINT M(5 100 1),POINT M EMPTY)", LW_PARSER_CHECK_NONE);
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwline_calibrate(line, bad1, 1.0, &start_m, &end_m));
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "calibration_locate: Calibration point is outside the snapping tolerance");
	lwgeom_free(bad1);

	LWGEOM *bad2 = lwgeom_from_wkt("GEOMETRYCOLLECTION M(POINT M EMPTY,POINT M(5 100 1))", LW_PARSER_CHECK_NONE);
	cu_error_msg_reset();
	CU_ASSERT_PTR_NULL(lwline_calibrate(line, bad2, 1.0, &start_m, &end_m));
	CU_ASSERT_STRING_EQUAL(cu_error_msg, "lwline_calibrate: Calibration anchors must be non-empty points with an M ordinate");
	lwgeom_free(bad2);

	/* Scale test: 10,000 duplicates on a 10,000-vertex line. */
	lwline_free(line);
	pa = ptarray_construct_empty(LW_FALSE, LW_FALSE, 10000);
	for (uint32_t i = 0; i < 10000; i++)
	{
		POINT4D p = {i, (i % 2) ? 1.0 : 0.0, 0.0, 0.0};
		ptarray_append_point(pa, &p, LW_TRUE);
	}
	line = lwline_construct(SRID_UNKNOWN, NULL, pa);
	LWGEOM **dups = lwalloc(10000 * sizeof(*dups));
	for (uint32_t i = 0; i < 10000; i++)
		dups[i] = lwpoint_as_lwgeom(lwpoint_make3dm(SRID_UNKNOWN, 500.5, 0.5, 42.0));
	mp = lwcollection_as_lwgeom(lwcollection_construct(MULTIPOINTTYPE, SRID_UNKNOWN, NULL, 10000, dups));
	cal = lwline_calibrate(line, mp, 2.0, &start_m, &end_m);
	CU_ASSERT_PTR_NOT_NULL_FATAL(cal);
	lwline_free(cal);
	lwgeom_free(mp);
	lwline_free(line);
}

static void
test_lwgeom_add_measure_3d_exact_tie(void)
{
	/* 500 pairwise-independent classes p_i = dx^2 + 1 plus prime-divisibility terms (3, 9, 12, 36). */
	const uint32_t nclasses = 500, npts = 3 * nclasses + 7;
	POINTARRAY *pa = ptarray_construct_empty(LW_TRUE, LW_FALSE, npts);
	double x = 0.0, y = 0.0, z = 0.0;
	POINT4D p = {0, 0, 0, 0};

	ptarray_append_point(pa, &p, LW_TRUE);
	for (uint32_t i = 0; i < nclasses; i++)
	{
		double dx = 2.0 * (i + 1U);
		x += dx;
		p = (POINT4D){x, 1.0, 0.0, 0.0};
		ptarray_append_point(pa, &p, LW_TRUE);
		x += dx;
		p = (POINT4D){x, 0.0, 0.0, 0.0};
		ptarray_append_point(pa, &p, LW_TRUE);
	}
	for (uint32_t k = 0; k < 2; k++)
	{
		x += 1.0;
		y += 1.0;
		z += 1.0;
		p = (POINT4D){x, y, z, 0.0};
		ptarray_append_point(pa, &p, LW_TRUE); /* sqrt(3) */
	}
	for (uint32_t k = 0; k < 2; k++)
	{
		x += 1.0;
		y += 2.0;
		z += 2.0;
		p = (POINT4D){x, y, z, 0.0};
		ptarray_append_point(pa, &p, LW_TRUE); /* sqrt(9) */
	}
	uint32_t mid_idx = pa->npoints - 1;
	x += 2.0;
	y += 2.0;
	z += 2.0;
	p = (POINT4D){x, y, z, 0.0};
	ptarray_append_point(pa, &p, LW_TRUE); /* sqrt(12) = 2*sqrt(3) */
	x += 2.0;
	y += 4.0;
	z += 4.0;
	p = (POINT4D){x, y, z, 0.0};
	ptarray_append_point(pa, &p, LW_TRUE); /* sqrt(36) = 2*sqrt(9) */
	for (uint32_t i = 0; i < nclasses; i++)
	{
		double dx = 4.0 * (i + 1U);
		x += dx;
		y += (i % 2) ? -2.0 : 2.0;
		p = (POINT4D){x, y, z, 0.0}; /* sqrt(4*(dx/2)^2 + 4) = 2*sqrt((2*(i+1))^2 + 1) */
		ptarray_append_point(pa, &p, LW_TRUE);
	}

	LWGEOM *line = lwline_as_lwgeom(lwline_construct(SRID_UNKNOWN, NULL, pa));
	LWGEOM *measured = lwgeom_add_measure_3d(line, -1.0, 1.0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(measured);
	POINT4D mp;
	getPoint4d_p(lwgeom_as_lwline(measured)->points, mid_idx, &mp);
	CU_ASSERT_DOUBLE_EQUAL(mp.m, 0.0, 0.0);
	CU_ASSERT_FALSE(signbit(mp.m));
	lwgeom_free(measured);

	/* Perturbing suffix breaks the tie away from 0.0. */
	p.x += 1.0;
	ptarray_set_point4d(pa, pa->npoints - 1, &p);
	measured = lwgeom_add_measure_3d(line, -1.0, 1.0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(measured);
	getPoint4d_p(lwgeom_as_lwline(measured)->points, mid_idx, &mp);
	CU_ASSERT_TRUE(mp.m < 0.0);
	lwgeom_free(measured);
	lwgeom_free(line);
}

static void
test_lwgeom_furthest_point_extreme(void)
{
	const char *rhs_cases[] = {"POINT(2 2)", "POINT(1e39 2)"};
	LWGEOM *g1 = lwgeom_from_wkt("POINT(1 2)", LW_PARSER_CHECK_NONE);
	for (size_t i = 0; i < sizeof(rhs_cases) / sizeof(rhs_cases[0]); i++)
	{
		LWGEOM *g2 = lwgeom_from_wkt(rhs_cases[i], LW_PARSER_CHECK_NONE);
		LWGEOM *out = lwgeom_furthest_point(g1, g2);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out);
		CU_ASSERT_FALSE(lwgeom_is_empty(out));
		CU_ASSERT_EQUAL(lwgeom_get_type(out), POINTTYPE);
		CU_ASSERT_DOUBLE_EQUAL(lwpoint_get_x(lwgeom_as_lwpoint(out)), 1.0, 0.0);
		CU_ASSERT_DOUBLE_EQUAL(lwpoint_get_y(lwgeom_as_lwpoint(out)), 2.0, 0.0);
		lwgeom_free(out);
		lwgeom_free(g2);
	}
	lwgeom_free(g1);
}

/*
** Used by test harness to register the tests in this file.
*/
void measures_suite_setup(void);
void measures_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("measures", NULL, NULL);
	PG_ADD_TEST(suite, test_lwgeom_contains_point_error_is_not_boundary);
	PG_ADD_TEST(suite, test_calibration_segment_projection);
	PG_ADD_TEST(suite, test_distance2d_sqr_pt_seg_collinear_fma);
	PG_ADD_TEST(suite, test_distance2d_near_collinear_exact);
	PG_ADD_TEST(suite, test_mindistance2d_tolerance);
	PG_ADD_TEST(suite, test_lw_dist2d_tri_poly);
	PG_ADD_TEST(suite, test_empty_compound_curvepoly_outer_ring);
	PG_ADD_TEST(suite, test_mindistance3d_tolerance);
	PG_ADD_TEST(suite, test_rect_tree_contains_point);
	PG_ADD_TEST(suite, test_rect_tree_curved_containment);
	PG_ADD_TEST(suite, test_lw_arc_calculate_gbox_cartesian_2d);
	PG_ADD_TEST(suite, test_rect_tree_intersects_tree);
	PG_ADD_TEST(suite, test_lwgeom_segmentize2d);
	PG_ADD_TEST(suite, test_lwgeom_locate_along);
	PG_ADD_TEST(suite, test_lw_dist2d_pt_arc);
	PG_ADD_TEST(suite, test_lw_dist2d_seg_arc);
	PG_ADD_TEST(suite, test_lw_dist2d_arc_arc);
	PG_ADD_TEST(suite, test_lw_arc_length);
	PG_ADD_TEST(suite, test_lw_dist2d_pt_ptarrayarc);
	PG_ADD_TEST(suite, test_lw_dist2d_ptarray_ptarrayarc);
	PG_ADD_TEST(suite, test_lw_dist2d_ptarrayarc_ptarrayarc_rejects_even_point_count);
	PG_ADD_TEST(suite, test_lwgeom_tcpa);
	PG_ADD_TEST(suite, test_lwgeom_furthest_point_extreme);
	PG_ADD_TEST(suite, test_lwgeom_is_trajectory);
	PG_ADD_TEST(suite, test_rect_tree_distance_tree);
	PG_ADD_TEST(suite, test_poly_curvepoly_containment_distance);
	PG_ADD_TEST(suite, test_dist_collection_empty_positions);
	PG_ADD_TEST(suite, test_lwline_calibrate_duplicates_and_tree);
	PG_ADD_TEST(suite, test_lwgeom_add_measure_3d_exact_tie);
}
