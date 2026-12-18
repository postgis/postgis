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
 *
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include <float.h>
#include <gmp.h>

#include "liblwgeom_internal.h"

#define uthash_malloc(sz) lwalloc(sz)
#define uthash_free(ptr, sz) lwfree(ptr)
#define uthash_fatal(msg) lwerror("Out of memory indexing measure lengths")
#define UTHASH_FUNCTION HASH_SAX
#include "../deps/uthash/include/uthash.h"

#define MEASURE_BITS 2176

typedef struct {
	mpz_t square;
	mpz_t weight;
	uint64_t sig;
	uint32_t total;
	uint32_t prefix;
	bool grouped;
	bool sig_ready;
	UT_hash_handle hh;
} MeasureTerm;

typedef struct {
	mpq_t start;
	mpq_t span;
	mpq_t value;
	mpq_t fraction;
	mpq_t midpoint;
	mpq_t neighbor;
	mpq_t uncertainty;
	LWLINE **parts;
	uint32_t count;
	size_t cut;
	bool has_z;
	bool cancelled;
	bool precision_limit;
	MeasureTerm *terms;
} MeasureBounds;

/* The exact coordinate in units of the smallest binary64 subnormal. */
static void
measure_coordinate(mpz_t out, mpq_t temporary, double value)
{
	mpq_set_d(temporary, value);
	mpz_mul_2exp(out, mpq_numref(temporary), 1075 - mpz_sizeinbase(mpq_denref(temporary), 2));
}

static void
measure_segment_squared(mpz_t result, const POINT4D *a, const POINT4D *b, bool use_z)
{
	const double first[] = {a->x, a->y, a->z};
	const double second[] = {b->x, b->y, b->z};
	mpz_t x, y;
	mpq_t temporary;
	mpz_inits(x, y, NULL);
	mpq_init(temporary);
	for (uint32_t axis = 0; axis < (use_z ? 3U : 2U); axis++)
	{
		measure_coordinate(x, temporary, first[axis]);
		measure_coordinate(y, temporary, second[axis]);
		mpz_sub(x, x, y);
		mpz_addmul(result, x, x);
	}
	mpq_clear(temporary);
	mpz_clears(x, y, NULL);
}

/* Build the index only if the fixed-point interval straddles a rounding
 * boundary. Keep counts for both the whole route and the current prefix.
 * Later ambiguous cuts reuse the index, including repeated segment lengths. */
static void
measure_count(MeasureBounds *bounds, const mpz_t square, bool total, bool prefix)
{
	if (!mpz_sgn(square))
		return;
	MeasureTerm *term;
	uint32_t bytes = mpz_size(square) * sizeof(mp_limb_t);
	HASH_FIND(hh, bounds->terms, mpz_limbs_read(square), bytes, term);
	if (!term)
	{
		term = lwalloc0(sizeof(*term));
		mpz_init_set(term->square, square);
		mpz_init(term->weight);
		HASH_ADD_KEYPTR(hh, bounds->terms, mpz_limbs_read(term->square), bytes, term);
	}
	term->total += total;
	term->prefix += prefix;
}

static void
measure_index(MeasureBounds *bounds, mpz_t square)
{
	size_t cut = 0;
	for (uint32_t i = 0; i < bounds->count; i++)
	{
		LW_ON_INTERRUPT(bounds->cancelled = true; return);
		POINTARRAY *line = bounds->parts[i]->points;
		POINT4D a = {0}, p;
		if (line->npoints)
			getPoint4d_p(line, 0, &a);
		for (uint32_t j = 1; j < line->npoints; j++)
		{
			LW_ON_INTERRUPT(bounds->cancelled = true; return);
			getPoint4d_p(line, j, &p);
			mpz_set_ui(square, 0);
			measure_segment_squared(square, &a, &p, bounds->has_z);
			measure_count(bounds, square, true, ++cut <= bounds->cut);
			a = p;
		}
	}
}

/*
 * Cheap bucket key for grouping proportional squared segment lengths without
 * integer factorization.
 *
 * Two terms with squared lengths r and s belong to the same square class iff
 * r * s = square (for example 3 and 12 = 3 * 2^2 share sqrt(3)). Writing
 * square = p^power * m with gcd(m, p) = 1:
 *   - (power & 1) is the parity of p's exponent (unchanged by any k^2 factor);
 *   - Legendre(m | p) = +1 iff m is a square mod p (also invariant under k^2).
 * Packing these 2 bits for 32 small odd primes (3..137) into a 64-bit key
 * guarantees that any two terms in the same square class land in the same
 * bucket. Rare non-proportional collisions share a bucket safely because
 * measure_equal() still checks exact mpz_perfect_square_p() inside each bucket.
 */
static void
measure_signature(MeasureTerm *term)
{
	static const uint32_t primes[32] = {3,  5,  7,  11, 13, 17, 19, 23, 29,  31,  37,  41,  43,  47,  53,  59,
					    61, 67, 71, 73, 79, 83, 89, 97, 101, 103, 107, 109, 113, 127, 131, 137};
	mpz_t cofactor;
	bool has_cofactor = false;

	term->sig = 0;
	for (uint32_t i = 0; i < 32; i++)
	{
		uint32_t p = primes[i];
		int legendre = mpz_kronecker_ui(term->square, p);
		uint64_t prime_bits = 0;

		/* If p divides term->square, factor out p^power first to get cofactor m. */
		if (!legendre)
		{
			uint32_t power = 0;
			if (!has_cofactor)
			{
				mpz_init_set(cofactor, term->square);
				has_cofactor = true;
			}
			else
				mpz_set(cofactor, term->square);
			while (mpz_fdiv_ui(cofactor, p) == 0)
			{
				mpz_divexact_ui(cofactor, cofactor, p);
				power++;
			}
			legendre = mpz_kronecker_ui(cofactor, p);
			prime_bits = power & 1U;
		}
		/* bit 0 = odd power of p; bit 1 = cofactor is a quadratic residue mod p. */
		if (legendre > 0)
			prime_bits |= 2U;
		term->sig |= prime_bits << (2U * i);
	}
	if (has_cofactor)
		mpz_clear(cofactor);
	term->sig_ready = true;
}

static int
measure_term_sig_cmp(const void *first, const void *second)
{
	uint64_t a = (*(const MeasureTerm *const *)first)->sig;
	uint64_t b = (*(const MeasureTerm *const *)second)->sig;
	return (a > b) - (a < b);
}

/* Distinct square classes have linearly independent square roots over Q.
 * In the class of r, multiply by sqrt(r) so every weight multiplies an
 * integer sqrt(r*s). This detects exact ties without factoring radicands. */
static bool
measure_equal(MeasureBounds *bounds, mpz_t sum, mpz_t product)
{
	size_t count = 0, idx = 0;
	MeasureTerm **active;

	for (MeasureTerm *t = bounds->terms; t; t = t->hh.next)
		if (!t->grouped && mpz_sgn(t->weight))
			count++;
	if (!count)
		return true;

	active = lwalloc(count * sizeof(*active));
	for (MeasureTerm *t = bounds->terms; t; t = t->hh.next)
	{
		LW_ON_INTERRUPT(lwfree(active); bounds->cancelled = true; return false);
		if (t->grouped || !mpz_sgn(t->weight))
			continue;
		if (!t->sig_ready)
			measure_signature(t);
		active[idx++] = t;
	}
	/* Group terms with identical 64-bit bucket keys so exact mpz_perfect_square_p()
	 * only runs inside each bucket instead of across all active terms. */
	qsort(active, count, sizeof(*active), measure_term_sig_cmp);

	for (size_t lo = 0, hi; lo < count; lo = hi)
	{
		hi = lo + 1;
		while (hi < count && active[hi]->sig == active[lo]->sig)
			hi++;
		for (size_t i = lo; i < hi; i++)
		{
			MeasureTerm *r = active[i];
			if (r->grouped)
				continue;
			mpz_mul(sum, r->square, r->weight);
			for (size_t j = i + 1; j < hi; j++)
			{
				MeasureTerm *s = active[j];
				LW_ON_INTERRUPT(lwfree(active); bounds->cancelled = true; return false);
				if (s->grouped)
					continue;
				mpz_mul(product, r->square, s->square);
				if (mpz_perfect_square_p(product))
				{
					mpz_sqrt(product, product);
					mpz_addmul(sum, product, s->weight);
					s->grouped = true;
				}
			}
			if (mpz_sgn(sum))
			{
				lwfree(active);
				return false;
			}
		}
	}
	lwfree(active);
	return true;
}

/* Compare the interpolated measure directly with a dyadic boundary.
 * Both endpoint differences are integers in units of 2^-1075. Every
 * integer square root misses by less than one unit, so the sum of
 * absolute weights bounds the error in the weighted sum. */
static int
measure_compare_terms(MeasureBounds *bounds, mpz_t front, mpz_t back, mpz_t sum, mpz_t error, mpz_t root)
{
	if (!bounds->terms)
		measure_index(bounds, root);
	if (bounds->cancelled)
		return 0;
	mpq_sub(bounds->neighbor, bounds->start, bounds->midpoint);
	mpq_mul_2exp(bounds->fraction, bounds->neighbor, 1075);
	mpz_set(back, mpq_numref(bounds->fraction));
	mpq_add(bounds->neighbor, bounds->neighbor, bounds->span);
	mpq_mul_2exp(bounds->fraction, bounds->neighbor, 1075);
	mpz_set(front, mpq_numref(bounds->fraction));

	for (MeasureTerm *t = bounds->terms; t; t = t->hh.next)
	{
		LW_ON_INTERRUPT(bounds->cancelled = true; return 0);
		t->grouped = false;
		mpz_mul_ui(t->weight, front, t->prefix);
		mpz_addmul_ui(t->weight, back, t->total - t->prefix);
		mpz_abs(root, t->weight);
		mpz_add(error, error, root);
	}
	if (!mpz_sgn(error))
		return 0;

	/* Refine once before testing square classes. Once equality has
	 * been excluded, successive intervals must eventually separate. */
	for (mp_bitcnt_t bits = 2 * MEASURE_BITS;; bits *= 2)
	{
		mpz_set_ui(sum, 0);
		for (MeasureTerm *t = bounds->terms; t; t = t->hh.next)
		{
			LW_ON_INTERRUPT(bounds->cancelled = true; return 0);
			if (!mpz_sgn(t->weight))
				continue;
			mpz_mul_2exp(root, t->square, 2 * bits);
			mpz_sqrt(root, root);
			mpz_addmul(sum, root, t->weight);
		}
		if (mpz_cmpabs(sum, error) > 0)
			return mpz_sgn(sum);
		if (bits == 2 * MEASURE_BITS && (measure_equal(bounds, sum, root) || bounds->cancelled))
			return 0;
		if (bits > (mp_bitcnt_t)-1 / 4)
		{
			bounds->precision_limit = bounds->cancelled = true;
			return 0;
		}
	}
}

static int
measure_compare(MeasureBounds *bounds)
{
	mpz_t front, back, sum, error, root;
	mpz_inits(front, back, sum, error, root, NULL);
	int sign = measure_compare_terms(bounds, front, back, sum, error, root);
	mpz_clears(front, back, sum, error, root, NULL);
	return sign;
}

static void
measure_midpoint(MeasureBounds *bounds, double left, double right)
{
	mpq_set_d(bounds->midpoint, left);
	mpq_set_d(bounds->neighbor, right);
	mpq_add(bounds->midpoint, bounds->midpoint, bounds->neighbor);
	mpq_div_2exp(bounds->midpoint, bounds->midpoint, 1);
}

/* GMP converts toward zero. Use the exact midpoint to round to nearest,
 * with an even significand at a tie. */
static uint64_t
measure_bits(double value)
{
	uint64_t bits;
	memcpy(&bits, &value, sizeof(bits));
	return bits;
}

static double
measure_round(MeasureBounds *bounds, const mpq_t value)
{
	int sign = mpq_sgn(value);
	/* A tiny negative value rounds to -0, but an exact zero is +0. */
	mpq_abs(bounds->neighbor, value);
	if (mpq_cmp(bounds->neighbor, bounds->uncertainty) <= 0)
	{
		if (!mpq_sgn(bounds->uncertainty))
			return 0.0;
		mpq_set_ui(bounds->midpoint, 0, 1);
		return copysign(0.0, measure_compare(bounds));
	}
	double nearer = copysign(mpq_get_d(value), sign);
	double farther = nextafter(nearer, sign > 0 ? INFINITY : -INFINITY);
	if (!isfinite(farther))
		return nearer;
	measure_midpoint(bounds, nearer, farther);
	mpq_sub(bounds->neighbor, value, bounds->midpoint);
	int cmp = mpq_sgn(bounds->neighbor) * sign;
	mpq_abs(bounds->neighbor, bounds->neighbor);
	if (mpq_sgn(bounds->uncertainty) && mpq_cmp(bounds->neighbor, bounds->uncertainty) <= 0)
		cmp = measure_compare(bounds) * sign;
	return cmp > 0 || (cmp == 0 && (measure_bits(nearer) & 1)) ? farther : nearer;
}

static double
measure_at_fraction(MeasureBounds *bounds, const mpz_t numerator, const mpz_t denominator)
{
	mpq_set_num(bounds->fraction, numerator);
	mpq_set_den(bounds->fraction, denominator);
	mpq_canonicalize(bounds->fraction);
	mpq_mul(bounds->value, bounds->span, bounds->fraction);
	mpq_add(bounds->value, bounds->value, bounds->start);
	return measure_round(bounds, bounds->value);
}

/* Convert small integer weights without relying on the width of GMP's
 * unsigned long, which is 32 bits on Windows. */
static void
measure_weight(mpz_t result, uint64_t weight)
{ mpz_import(result, 1, 1, sizeof(weight), 0, 0, &weight); }

static bool
measure_assign_degenerate(LWLINE **parts, uint32_t count, double start, double end, MeasureBounds *bounds)
{
	uint32_t nonempty = 0;
	for (uint32_t i = 0; i < count; i++)
		nonempty += parts[i]->points->npoints != 0;

	mpz_t numerator, denominator;
	mpz_inits(numerator, denominator, NULL);
	bool cancelled = false;
	uint32_t part = 0;
	for (uint32_t i = 0; i < count && !cancelled; i++)
	{
		POINTARRAY *line = parts[i]->points;
		if (!line->npoints)
			continue;
		uint64_t intervals = line->npoints > 1 ? line->npoints - 1 : 1;
		measure_weight(denominator, nonempty * intervals);
		for (uint32_t j = 0; j < line->npoints; j++)
		{
			LW_ON_INTERRUPT(cancelled = true; break);
			POINT4D p;
			getPoint4d_p(line, j, &p);
			uint64_t distance = part * intervals + j;
			if (!distance)
				p.m = start;
			else if (distance == nonempty * intervals)
				p.m = end;
			else if (start == end)
				p.m = start;
			else if (!isfinite(start) || !isfinite(end))
				p.m = start + end;
			else
			{
				measure_weight(numerator, distance);
				p.m = measure_at_fraction(bounds, numerator, denominator);
			}
			ptarray_set_point4d(line, j, &p);
		}
		part++;
	}
	mpz_clears(numerator, denominator, NULL);
	return !cancelled;
}

typedef struct {
	size_t first;
	size_t last;
} MeasureWindow;

/*
 * Relative error in a length is a poor bound on the error in a measure
 * when the two endpoint contributions cancel. Use a fixed absolute
 * length unit for this case. Even the shortest nonzero segment is at
 * least one coordinate unit (2^-1074). Keeping another 2176 bits below
 * it bounds the accumulated truncation for 2^32 segments by 2^-2144
 * of the total. Multiplying by the widest measure span (<2^1025)
 * leaves less than 2^-1118 error, below the smallest binary64 value.
 * Only a single rounding boundary can remain in the interval.
 * Resolve it with the original squared lengths when needed.
 */
static bool
measure_precise(LWLINE **parts, uint32_t count, bool has_z, double start, double end, MeasureWindow window)
{
	MeasureBounds bounds = {.parts = parts, .count = count, .has_z = has_z};
	mpq_inits(bounds.start,
		  bounds.span,
		  bounds.value,
		  bounds.fraction,
		  bounds.midpoint,
		  bounds.neighbor,
		  bounds.uncertainty,
		  NULL);
	if (isfinite(start) && isfinite(end))
	{
		mpq_set_d(bounds.start, start);
		mpq_set_d(bounds.span, end);
		mpq_sub(bounds.span, bounds.span, bounds.start);
	}
	mpz_t total, prefix, length, remainder;
	uint32_t inexact = 0;
	mpz_inits(total, prefix, length, remainder, NULL);
	/* Accumulate the route and the prefix preceding the uncertain
	 * interval together. Only that interval needs a second pass. */
	for (uint32_t pass = 0; pass < 2 && !bounds.cancelled; pass++)
	{
		size_t cut = 0;
		double measure = start;
		for (uint32_t i = 0; i < count && !bounds.cancelled; i++)
		{
			POINTARRAY *line = parts[i]->points;
			POINT4D a = {0};
			for (uint32_t j = 0; j < line->npoints; j++)
			{
				LW_ON_INTERRUPT(bounds.cancelled = true; break);
				POINT4D p;
				getPoint4d_p(line, j, &p);
				cut += j != 0;
				if (pass && (cut < window.first || cut > window.last))
				{
					a = p;
					continue;
				}
				if (j)
				{
					mpz_set_ui(length, 0);
					measure_segment_squared(length, &a, &p, has_z);
					if (bounds.terms)
						measure_count(&bounds, length, false, true);
					mpz_mul_2exp(length, length, 2 * MEASURE_BITS);
					mpz_sqrtrem(length, remainder, length);
					if (!pass)
					{
						inexact += mpz_sgn(remainder) != 0;
						mpz_add(total, total, length);
						if (cut + 1 == window.first)
							mpz_set(prefix, total);
					}
					else
					{
						mpz_add(prefix, prefix, length);
						if (!mpz_sgn(prefix))
							measure = start;
						else if (mpz_cmp(prefix, total) == 0)
							measure = end;
						else if (!isfinite(start) || !isfinite(end))
							measure = start + end;
						else
						{
							bounds.cut = cut;
							measure = measure_at_fraction(&bounds, prefix, total);
							if (bounds.cancelled)
								break;
						}
					}
				}
				a = p;
				if (pass)
				{
					p.m = measure;
					ptarray_set_point4d(line, j, &p);
				}
			}
		}
		if (!bounds.cancelled && !mpz_sgn(total))
		{
			bounds.cancelled = !measure_assign_degenerate(parts, count, start, end, &bounds);
			break;
		}
		if (!pass && !bounds.cancelled && inexact)
		{
			/* Each truncated square root loses less than one length unit.
			 * For a prefix P and total T, the change in P/T is at most
			 * the number of inexact roots divided by T. */
			mpq_set_ui(bounds.uncertainty, inexact, 1);
			mpq_set_den(bounds.uncertainty, total);
			mpq_canonicalize(bounds.uncertainty);
			mpq_mul(bounds.uncertainty, bounds.uncertainty, bounds.span);
			mpq_abs(bounds.uncertainty, bounds.uncertainty);
		}
	}
	MeasureTerm *t, *next;
	HASH_ITER(hh, bounds.terms, t, next)
	{
		HASH_DEL(bounds.terms, t);
		mpz_clears(t->square, t->weight, NULL);
		lwfree(t);
	}
	mpz_clears(total, prefix, length, remainder, NULL);
	mpq_clears(bounds.start,
		   bounds.span,
		   bounds.value,
		   bounds.fraction,
		   bounds.midpoint,
		   bounds.neighbor,
		   bounds.uncertainty,
		   NULL);
	if (bounds.precision_limit)
		lwerror("Measure comparison exceeds the available precision");
	return !bounds.cancelled;
}

/* A certified binary64 rounding interval needs guard bits on long paths.
 * Use a wider accumulator where available. A Newton step after sqrtl
 * recovers full precision without requiring a separate math library. */
#if defined(__SIZEOF_FLOAT128__) && LDBL_MANT_DIG < 113 && LDBL_MAX_EXP >= 2200
typedef __float128 MeasureReal;
#define MEASURE_EPSILON 0x1p-112L
#define MEASURE_MANT_DIG 113
#else
typedef long double MeasureReal;
#define MEASURE_EPSILON LDBL_EPSILON
#define MEASURE_MANT_DIG LDBL_MANT_DIG
#endif

/*
 * C11 <math.h> classification macros do not accept __float128 under Clang's
 * _Generic implementations (FreeBSD) and emit ud2 traps on mingw-w64 GCC/Clang.
 * When MeasureReal is __float128, LDBL_MAX_EXP >= 2200 guarantees an 80-bit
 * long double covering the same exponent range as __float128.
 */
static bool
measure_isfinite(MeasureReal v)
{ return isfinite((long double)v); }

static bool
measure_isnormal(MeasureReal v)
{ return isnormal((long double)v); }

typedef struct {
	MeasureReal sum;
	MeasureReal correction;
} MeasureLength;

/* Each end is accumulated in its own traversal order. A short suffix
 * can disappear completely if obtained by subtracting the prefix. */
static bool
measure_accumulate(MeasureLength *length, const POINT4D *a, const POINT4D *b, bool has_z)
{
	MeasureReal x = (MeasureReal)b->x - a->x;
	MeasureReal y = (MeasureReal)b->y - a->y;
	MeasureReal z = has_z ? (MeasureReal)b->z - a->z : 0;
	if (!x && !y && !z)
		return true;
	MeasureReal squared = x * x + y * y + z * z;
	if (!measure_isnormal(squared))
		return false;
	MeasureReal root = sqrtl(squared);
#if MEASURE_MANT_DIG > LDBL_MANT_DIG
	root = (root + squared / root) / 2;
#endif
	MeasureReal add = root - length->correction;
	MeasureReal sum = length->sum + add;
	length->correction = (sum - length->sum) - add;
	length->sum = sum;
	return measure_isfinite(sum);
}

static bool
measure_fast(LWLINE **parts,
	     uint32_t count,
	     bool has_z,
	     double start,
	     double end,
	     uint8_t *suffix,
	     size_t nsegments,
	     MeasureWindow *window,
	     bool *cancelled)
{
	MeasureLength back = {0}, front = {0};
	/* PostgreSQL allocations need not have MeasureReal alignment. */
	memcpy(suffix + nsegments * sizeof(back.sum), &back.sum, sizeof(back.sum));
	for (uint32_t i = count; i > 0; i--)
	{
		POINTARRAY *line = parts[i - 1]->points;
		POINT4D next = {0};
		for (uint32_t j = line->npoints; j > 0; j--)
		{
			LW_ON_INTERRUPT(*cancelled = true; return false);
			POINT4D p;
			getPoint4d_p(line, j - 1, &p);
			if (j < line->npoints)
			{
				if (!measure_accumulate(&back, &p, &next, has_z))
					return false;
				memcpy(suffix + (--nsegments) * sizeof(back.sum), &back.sum, sizeof(back.sum));
			}
			next = p;
		}
	}
	if (!back.sum)
		return false;

	size_t cut = 0;
	double measure = start;
	for (uint32_t i = 0; i < count; i++)
	{
		POINTARRAY *line = parts[i]->points;
		POINT4D prev = {0};
		for (uint32_t j = 0; j < line->npoints; j++)
		{
			LW_ON_INTERRUPT(*cancelled = true; return false);
			POINT4D p;
			getPoint4d_p(line, j, &p);
			if (j)
			{
				if (!measure_accumulate(&front, &prev, &p, has_z))
					return false;
				MeasureReal remaining;
				memcpy(&remaining, suffix + (++cut) * sizeof(remaining), sizeof(remaining));
				if (start == end && remaining)
					measure = start;
				else if (!remaining)
					measure = end;
				else if (front.sum)
				{
					MeasureReal a = start * remaining, b = end * front.sum;
					MeasureReal total = front.sum + remaining;
					MeasureReal value = (a + b) / total;
					measure = value;
					if (!measure_isfinite(total) || !isfinite(measure) ||
					    (start && !measure_isnormal(a)) || (end && !measure_isnormal(b)))
						return false;
					/* Bound the errors in the norm, compensated sums, products
					 * and division. Even like-signed terms can put neighboring
					 * cuts on the wrong sides of a binary64 rounding boundary. */
					MeasureReal error =
					    32 * MEASURE_EPSILON * ((a < 0 ? -a : a) + (b < 0 ? -b : b)) / total;
					if ((double)(value - error) != measure || (double)(value + error) != measure ||
					    (value < 0 ? -value : value) <= error)
					{
						if (window->first > cut)
							window->first = cut;
						window->last = cut;
					}
				}
			}
			prev = p;
			p.m = measure;
			ptarray_set_point4d(line, j, &p);
		}
	}
	return true;
}

LWGEOM *
lwgeom_add_measure_3d(const LWGEOM *geom, double start, double end)
{
	if (geom->type != LINETYPE && geom->type != MULTILINETYPE)
	{
		lwerror("Only LINESTRING and MULTILINESTRING are supported");
		return NULL;
	}

	const bool has_z = lwgeom_has_z(geom);
	LWGEOM *out = lwgeom_force_dims(geom, has_z, true, 0, 0);
	LWLINE *single = lwgeom_as_lwline(out);
	LWMLINE *multi = lwgeom_as_lwmline(out);
	LWLINE **parts = multi ? multi->geoms : &single;
	uint32_t count = multi ? multi->ngeoms : 1;
	size_t nsegments = 0;
	bool finite = true;
	for (uint32_t i = 0; i < count; i++)
	{
		const POINTARRAY *line = parts[i]->points;
		if (line->npoints < 2)
			continue;
		if (nsegments > UINT32_MAX - (line->npoints - 1) ||
		    nsegments + (line->npoints - 1) >= SIZE_MAX / sizeof(MeasureReal))
		{
			lwgeom_free(out);
			lwerror("Too many segments to measure");
			return NULL;
		}
		nsegments += line->npoints - 1;
		for (uint32_t j = 0; j < line->npoints; j++)
		{
			POINT4D p;
			getPoint4d_p(line, j, &p);
			finite &= isfinite(p.x) && isfinite(p.y) && (!has_z || isfinite(p.z));
		}
	}
	/* A non-finite segment makes the total length undefined. Isolated
	 * vertices never participate in a segment calculation. */
	if (!finite)
	{
		for (uint32_t i = 0; i < count; i++)
		{
			POINTARRAY *line = parts[i]->points;
			for (uint32_t j = 0; j < line->npoints; j++)
			{
				POINT4D p;
				getPoint4d_p(line, j, &p);
				p.m = NAN;
				ptarray_set_point4d(line, j, &p);
			}
		}
		return out;
	}

	bool cancelled = false;
	uint8_t *suffix = lwalloc((nsegments + 1) * sizeof(MeasureReal));
	MeasureWindow window = {SIZE_MAX, 0};
	/* Some platforms give MeasureReal no extra precision. */
	if (MEASURE_MANT_DIG < DBL_MANT_DIG + 6 ||
	    !measure_fast(parts, count, has_z, start, end, suffix, nsegments, &window, &cancelled))
		window = (MeasureWindow){0, nsegments};
	lwfree(suffix);
	if (cancelled || ((window.first <= window.last) && !measure_precise(parts, count, has_z, start, end, window)))
	{
		lwgeom_free(out);
		return NULL;
	}
	return out;
}
