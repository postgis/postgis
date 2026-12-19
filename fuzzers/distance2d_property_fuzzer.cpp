/******************************************************************************
 *
 * Project:  PostGIS
 * Purpose:  Fuzz 2D point-segment and segment-segment distance exactness and
 *           symmetry against a GMP exact rational oracle
 *
 ****************************************************************************
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 ****************************************************************************/

#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <gmp.h>

#include "liblwgeom_fuzzer.hpp"

extern "C" {
#include "measures.h"
}

namespace {

static const double kCoordLimit = 1e290;
static const double kGenLimit = 1e100;

struct ExactOracle
{
	mpq_t ax, ay, bx, by, cx, cy, dx, dy;
	mpq_t px, py;
	mpq_t ux, uy, vx, vy, dot, len2, t1, t2, num, q_out, lo_q, hi_q;
	mpq_t d2_pt_seg, d2_seg_seg;
	mpq_t min_dist_sq, max_dist_sq, min_sqr, max_sqr;

	ExactOracle()
	{
		mpq_inits(ax, ay, bx, by, cx, cy, dx, dy,
			  px, py,
			  ux, uy, vx, vy, dot, len2, t1, t2, num, q_out, lo_q, hi_q,
			  d2_pt_seg, d2_seg_seg,
			  min_dist_sq, max_dist_sq, min_sqr, max_sqr,
			  nullptr);
		mpq_set_d(min_sqr, DBL_MIN * 1024.0);
		mpq_set_d(max_sqr, 1e300);
		mpq_mul(min_dist_sq, min_sqr, min_sqr);
		mpq_mul(max_dist_sq, max_sqr, max_sqr);
	}

	~ExactOracle()
	{
		mpq_clears(ax, ay, bx, by, cx, cy, dx, dy,
			   px, py,
			   ux, uy, vx, vy, dot, len2, t1, t2, num, q_out, lo_q, hi_q,
			   d2_pt_seg, d2_seg_seg,
			   min_dist_sq, max_dist_sq, min_sqr, max_sqr,
			   nullptr);
	}

	void pt_seg_sqr(mpq_t out, const POINT2D &p, const POINT2D &a, const POINT2D &b)
	{
		mpq_set_d(px, p.x);
		mpq_set_d(py, p.y);
		mpq_set_d(ax, a.x);
		mpq_set_d(ay, a.y);
		mpq_set_d(bx, b.x);
		mpq_set_d(by, b.y);

		/* u = B - A, v = P - A */
		mpq_sub(ux, bx, ax);
		mpq_sub(uy, by, ay);
		mpq_sub(vx, px, ax);
		mpq_sub(vy, py, ay);

		mpq_mul(t1, ux, ux);
		mpq_mul(t2, uy, uy);
		mpq_add(len2, t1, t2);

		if (mpq_sgn(len2) == 0)
		{
			mpq_mul(t1, vx, vx);
			mpq_mul(t2, vy, vy);
			mpq_add(out, t1, t2);
			return;
		}

		mpq_mul(t1, vx, ux);
		mpq_mul(t2, vy, uy);
		mpq_add(dot, t1, t2);

		if (mpq_sgn(dot) <= 0)
		{
			mpq_mul(t1, vx, vx);
			mpq_mul(t2, vy, vy);
			mpq_add(out, t1, t2);
			return;
		}

		if (mpq_cmp(dot, len2) >= 0)
		{
			mpq_sub(vx, px, bx);
			mpq_sub(vy, py, by);
			mpq_mul(t1, vx, vx);
			mpq_mul(t2, vy, vy);
			mpq_add(out, t1, t2);
			return;
		}

		/* Project onto segment: cross^2 / len2 */
		mpq_mul(t1, vx, uy);
		mpq_mul(t2, vy, ux);
		mpq_sub(num, t1, t2);
		mpq_mul(out, num, num);
		mpq_div(out, out, len2);
	}

	int orient2d(const POINT2D &a, const POINT2D &b, const POINT2D &c)
	{
		mpq_set_d(ax, a.x);
		mpq_set_d(ay, a.y);
		mpq_set_d(bx, b.x);
		mpq_set_d(by, b.y);
		mpq_set_d(cx, c.x);
		mpq_set_d(cy, c.y);
		mpq_sub(ux, bx, ax);
		mpq_sub(uy, by, ay);
		mpq_sub(vx, cx, ax);
		mpq_sub(vy, cy, ay);
		mpq_mul(t1, ux, vy);
		mpq_mul(t2, uy, vx);
		mpq_sub(num, t1, t2);
		return mpq_sgn(num);
	}

	static bool on_box(const POINT2D &p, const POINT2D &a, const POINT2D &b)
	{
		return p.x >= fmin(a.x, b.x) && p.x <= fmax(a.x, b.x) &&
		       p.y >= fmin(a.y, b.y) && p.y <= fmax(a.y, b.y);
	}

	bool segs_intersect(const POINT2D &a, const POINT2D &b, const POINT2D &c, const POINT2D &d)
	{
		if (fmax(a.x, b.x) < fmin(c.x, d.x) || fmax(c.x, d.x) < fmin(a.x, b.x) ||
		    fmax(a.y, b.y) < fmin(c.y, d.y) || fmax(c.y, d.y) < fmin(a.y, b.y))
			return false;

		int o1 = orient2d(a, b, c);
		int o2 = orient2d(a, b, d);
		int o3 = orient2d(c, d, a);
		int o4 = orient2d(c, d, b);

		if (o1 * o2 < 0 && o3 * o4 < 0)
			return true;
		if (o1 == 0 && on_box(c, a, b))
			return true;
		if (o2 == 0 && on_box(d, a, b))
			return true;
		if (o3 == 0 && on_box(a, c, d))
			return true;
		if (o4 == 0 && on_box(b, c, d))
			return true;
		return false;
	}

	void seg_seg_sqr(mpq_t out, const POINT2D &a, const POINT2D &b, const POINT2D &c, const POINT2D &d)
	{
		if (segs_intersect(a, b, c, d))
		{
			mpq_set_ui(out, 0, 1);
			return;
		}
		pt_seg_sqr(out, a, c, d);
		pt_seg_sqr(q_out, b, c, d);
		if (mpq_cmp(q_out, out) < 0)
			mpq_set(out, q_out);
		pt_seg_sqr(q_out, c, a, b);
		if (mpq_cmp(q_out, out) < 0)
			mpq_set(out, q_out);
		pt_seg_sqr(q_out, d, a, b);
		if (mpq_cmp(q_out, out) < 0)
			mpq_set(out, q_out);
	}

	void assert_dist_matches(const char *label, double got, const mpq_t exact_sqr)
	{
		if (std::isnan(got) || got < 0.0)
		{
			fprintf(stderr, "%s returned invalid distance %g\n", label, got);
			abort();
		}
		int sgn = mpq_sgn(exact_sqr);
		if (sgn == 0)
		{
			if (got != 0.0)
			{
				fprintf(stderr, "%s returned %g when exact distance is 0\n", label, got);
				abort();
			}
			return;
		}
		if (mpq_cmp(exact_sqr, min_dist_sq) < 0 || mpq_cmp(exact_sqr, max_dist_sq) > 0)
			return;

		if (!std::isfinite(got) || got <= 0.0)
		{
			fprintf(stderr, "%s returned %g (underflow/overflow!) when exact distance in range\n", label, got);
			abort();
		}

		double lo = got * (1.0 - 32.0 * DBL_EPSILON);
		double hi = got * (1.0 + 32.0 * DBL_EPSILON);
		if (lo < 0.0)
			lo = 0.0;
		mpq_set_d(lo_q, lo);
		mpq_mul(lo_q, lo_q, lo_q);
		if (std::isfinite(hi))
		{
			mpq_set_d(hi_q, hi);
			mpq_mul(hi_q, hi_q, hi_q);
		}
		if (mpq_cmp(exact_sqr, lo_q) < 0 || (std::isfinite(hi) && mpq_cmp(exact_sqr, hi_q) > 0))
		{
			fprintf(stderr, "%s accuracy violation: got=%.17g\n", label, got);
			abort();
		}
	}

	void assert_sqr_matches(const char *label, double got_sqr, const mpq_t exact_sqr)
	{
		if (std::isnan(got_sqr) || got_sqr < 0.0)
		{
			fprintf(stderr, "%s returned invalid squared distance %g\n", label, got_sqr);
			abort();
		}
		int sgn = mpq_sgn(exact_sqr);
		if (sgn == 0)
		{
			if (got_sqr != 0.0)
			{
				fprintf(stderr, "%s returned %g when exact sqr is 0\n", label, got_sqr);
				abort();
			}
			return;
		}
		if (mpq_cmp(exact_sqr, min_sqr) < 0 || mpq_cmp(exact_sqr, max_sqr) > 0)
			return;

		if (!std::isfinite(got_sqr) || got_sqr <= 0.0)
		{
			fprintf(stderr, "%s returned %g (underflow/overflow!) when exact sqr in range\n", label, got_sqr);
			abort();
		}

		double lo = got_sqr * (1.0 - 64.0 * DBL_EPSILON);
		double hi = got_sqr * (1.0 + 64.0 * DBL_EPSILON);
		if (lo < 0.0)
			lo = 0.0;
		mpq_set_d(lo_q, lo);
		if (mpq_cmp(exact_sqr, lo_q) < 0)
		{
			fprintf(stderr, "%s sqr upper accuracy violation: got=%.17g\n", label, got_sqr);
			abort();
		}
		if (std::isfinite(hi))
		{
			mpq_set_d(hi_q, hi);
			if (mpq_cmp(exact_sqr, hi_q) > 0)
			{
				fprintf(stderr, "%s sqr lower accuracy violation: got=%.17g\n", label, got_sqr);
				abort();
			}
		}
	}
};

static double
read_u01(const uint8_t *p)
{
	uint64_t u = 0;
	memcpy(&u, p, sizeof(u));
	/* 53-bit uniform mantissa in [0, 1) */
	return static_cast<double>(u >> 11) * (1.0 / 9007199254740992.0);
}

static bool
valid_point(const POINT2D &p)
{
	return std::isfinite(p.x) && std::isfinite(p.y) &&
	       std::fabs(p.x) <= kCoordLimit && std::fabs(p.y) <= kCoordLimit;
}

static double
clamp_gen(double v)
{
	if (!std::isfinite(v))
		return 0.0;
	if (std::fabs(v) > kGenLimit)
		return std::copysign(kGenLimit, v);
	return v;
}

static double
call_pt_seg(const POINT2D &p, const POINT2D &a, const POINT2D &b)
{
	DISTPTS dl;
	memset(&dl, 0, sizeof(dl));
	dl.distance = DBL_MAX;
	dl.mode = DIST_MIN;
	if (!lw_dist2d_pt_seg(&p, &a, &b, &dl))
	{
		fprintf(stderr, "lw_dist2d_pt_seg failed\n");
		abort();
	}
	return dl.distance;
}

static double
call_seg_seg(const POINT2D &a, const POINT2D &b, const POINT2D &c, const POINT2D &d)
{
	DISTPTS dl;
	memset(&dl, 0, sizeof(dl));
	dl.distance = DBL_MAX;
	dl.mode = DIST_MIN;
	if (!lw_dist2d_seg_seg(&a, &b, &c, &d, &dl))
	{
		fprintf(stderr, "lw_dist2d_seg_seg failed\n");
		abort();
	}
	return dl.distance;
}

} /* namespace */

extern "C" int
LLVMFuzzerInitialize(int * /*argc*/, char *** /*argv*/)
{
	postgis_lwgeom_fuzzer_initialize();
	return 0;
}

extern "C" int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static const size_t kMinBytes = 1 + 6 * sizeof(double);
	static const size_t kFullBytes = 1 + 8 * sizeof(double);

	if (size < kMinBytes || size > 256)
		return 0;

	double vals[8] = {0};
	size_t nvals = (size - 1) / sizeof(double);
	if (nvals > 8)
		nvals = 8;
	memcpy(vals, data + 1, nvals * sizeof(double));

	uint8_t mode = data[0] & 3;
	POINT2D p, a, b, d;
	bool has_seg_seg = (size >= kFullBytes);

	if (mode == 0)
	{
		p = {vals[0], vals[1]};
		a = {vals[2], vals[3]};
		b = {vals[4], vals[5]};
		d = {vals[6], vals[7]};
	}
	else
	{
		int shift = static_cast<int>(data[size - 1] % 520) - 460;
		double t = read_u01(data + 1 + 4 * sizeof(double)) * 2.0 - 0.5;
		double eps = (nvals >= 6 ? read_u01(data + 1 + 5 * sizeof(double)) : 0.5) * 4.0 - 2.0;

		a = {clamp_gen(vals[0]), clamp_gen(vals[1])};
		b = {clamp_gen(vals[2]), clamp_gen(vals[3])};
		double vx = b.x - a.x;
		double vy = b.y - a.y;

		if (mode == 1)
		{
			/* Adversarial near-collinear point along AB with ldexp(eps, shift) normal offset */
			p.x = a.x + t * vx - std::ldexp(eps * vy, shift);
			p.y = a.y + t * vy + std::ldexp(eps * vx, shift);
			d = {clamp_gen(vals[6]), clamp_gen(vals[7])};
		}
		else if (mode == 2)
		{
			/* Adversarial near-collinear / near-parallel segment pair (AB, PD) */
			double t2 = has_seg_seg ? read_u01(data + 1 + 6 * sizeof(double)) * 2.0 - 0.5 : t + 0.25;
			double eps2 = has_seg_seg ? read_u01(data + 1 + 7 * sizeof(double)) * 4.0 - 2.0 : eps;
			p.x = a.x + t * vx - std::ldexp(eps * vy, shift);
			p.y = a.y + t * vy + std::ldexp(eps * vx, shift);
			d.x = a.x + t2 * vx - std::ldexp(eps2 * vy, shift);
			d.y = a.y + t2 * vy + std::ldexp(eps2 * vx, shift);
			has_seg_seg = true;
		}
		else
		{
			/* Small-delta cancellation cluster around anchor A */
			int bshift = static_cast<int>((data[0] >> 2) % 80) - 60;
			double dx1 = (read_u01(data + 1 + 2 * sizeof(double)) * 2.0 - 1.0);
			double dy1 = (read_u01(data + 1 + 3 * sizeof(double)) * 2.0 - 1.0);
			b = {a.x + std::ldexp(dx1, bshift), a.y + std::ldexp(dy1, bshift)};
			vx = b.x - a.x;
			vy = b.y - a.y;
			p = {a.x + t * vx - std::ldexp(eps * vy, shift),
			     a.y + t * vy + std::ldexp(eps * vx, shift)};
			d = {a.x + (t + 0.5) * vx + std::ldexp(eps * vy, shift),
			     a.y + (t + 0.5) * vy - std::ldexp(eps * vx, shift)};
		}
	}

	if (!valid_point(p) || !valid_point(a) || !valid_point(b))
		return 0;

	ExactOracle oracle;
	oracle.pt_seg_sqr(oracle.d2_pt_seg, p, a, b);

	double d_ab = call_pt_seg(p, a, b);
	double d_ba = call_pt_seg(p, b, a);
	if (d_ab != d_ba)
	{
		fprintf(stderr, "lw_dist2d_pt_seg endpoint swap asymmetry: %.17g vs %.17g\n", d_ab, d_ba);
		abort();
	}
	oracle.assert_dist_matches("lw_dist2d_pt_seg", d_ab, oracle.d2_pt_seg);

	double sq_ab = distance2d_sqr_pt_seg(&p, &a, &b);
	double sq_ba = distance2d_sqr_pt_seg(&p, &b, &a);
	if (sq_ab != sq_ba)
	{
		fprintf(stderr, "distance2d_sqr_pt_seg endpoint swap asymmetry: %.17g vs %.17g\n", sq_ab, sq_ba);
		abort();
	}
	oracle.assert_sqr_matches("distance2d_sqr_pt_seg", sq_ab, oracle.d2_pt_seg);

	if (has_seg_seg && valid_point(d))
	{
		oracle.seg_seg_sqr(oracle.d2_seg_seg, a, b, p, d);
		double ss = call_seg_seg(a, b, p, d);
		double ss_sym1 = call_seg_seg(b, a, p, d);
		double ss_sym2 = call_seg_seg(p, d, a, b);
		double ss_sym3 = call_seg_seg(d, p, b, a);
		if (ss != ss_sym1 || ss != ss_sym2 || ss != ss_sym3)
		{
			fprintf(stderr,
				"lw_dist2d_seg_seg symmetry violation: %.17g %.17g %.17g %.17g\n",
				ss, ss_sym1, ss_sym2, ss_sym3);
			abort();
		}
		oracle.assert_dist_matches("lw_dist2d_seg_seg", ss, oracle.d2_seg_seg);
	}

	return 0;
}
