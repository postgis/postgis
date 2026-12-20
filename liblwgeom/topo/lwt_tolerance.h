/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#ifndef LWT_TOLERANCE_H
#define LWT_TOLERANCE_H

#include <gmp.h>
#include <string.h>
#include "liblwgeom_internal.h"

typedef struct {
	uint64_t pairs, boxes, intervals, refinement, steps;
	void *scratch;
} LWT_TOLERANCE_WORK;

/* LW_ON_INTERRUPT reports a notice, which can leave PostgreSQL via
 * longjmp. Only poll here, and report after releasing all storage. */
static inline bool
_lwt_tolerance_continue(LWT_TOLERANCE_WORK *work)
{
	if (work->steps++ % 4096 == 0 && !_lwgeom_interrupt_requested && _lwgeom_interrupt_callback)
		_lwgeom_interrupt_callback();
	return !_lwgeom_interrupt_requested;
}

/* A stable merge keeps equal keys independent of libc sorting choices.
 * Poll here so cancellation never changes the comparator's ordering. */
static inline bool
_lwt_tolerance_sort(void *base,
		    size_t count,
		    size_t size,
		    int (*compare)(const void *, const void *),
		    LWT_TOLERANCE_WORK *work)
{
	unsigned char *items = base, *merged = work->scratch;
	for (size_t width = 1; width < count; width *= 2)
	{
		for (size_t lo = 0; lo + width < count; lo += 2 * width)
		{
			size_t mid = lo + width, hi = FP_MIN(mid + width, count);
			size_t left = lo, right = mid, out = 0;
			while (left < mid && right < hi)
			{
				if (!_lwt_tolerance_continue(work))
					return false;
				size_t next =
				    compare(items + left * size, items + right * size) <= 0 ? left++ : right++;
				memcpy(merged + out++ * size, items + next * size, size);
			}
			/* Commit only complete merges. On cancellation each GMP
			 * allocation must still have exactly one owner in base. */
			if (left < mid)
				memcpy(merged + out * size, items + left * size, (mid - left) * size);
			else
				memcpy(merged + out * size, items + right * size, (hi - right) * size);
			memcpy(items + lo * size, merged, (hi - lo) * size);
		}
	}
	return true;
}

typedef struct {
	mpq_t ax, ay, ba_x, ba_y, ab_len_sqr;
	mpq_t ca_x, ca_y, dot, num;
} LWT_SEGMENT_MPQ;

double _lwt_interpolate_ordinate(double a, double b, const mpq_t t);
void _lwt_segment_mpq_init(LWT_SEGMENT_MPQ *ws);
void _lwt_segment_mpq_clear(LWT_SEGMENT_MPQ *ws);
void _lwt_segment_mpq_set(LWT_SEGMENT_MPQ *ws, const POINT2D *a, const POINT2D *b);
void _lwt_segment_mpq_dot(LWT_SEGMENT_MPQ *ws, const mpq_t x, const mpq_t y);
void _lwt_segment_mpq_distance2(LWT_SEGMENT_MPQ *ws, const mpq_t x, const mpq_t y, mpq_t out);

size_t _lwt_tolerance_segment_limit(uint64_t max_segment_pairs);

/* Unfiltered reference for checking the candidate search in CUnit. */
bool _lwt_linework_all_pairs(const LWGEOM *input, const LWGEOM *trial, double tolerance);

/**
 * True proves every point of each linework is within tolerance of the
 * other in XY, including segment interiors and equality at the bound.
 * Accept lines and nested multiline or geometry collections of lines
 * through depth 64. A singleton is a point. Ignore Z and M. Neither
 * input is modified. Segment order and orientation do not affect the result.
 *
 * False means not proved. Causes include gaps in sampled coverage,
 * unsupported input, non-finite XY or tolerance, negative tolerance,
 * interrupt, storage or work limits. For valid inputs absent interruption,
 * both empty pass with zero budget. Exactly one empty always fails.
 *
 * For n segments, storage and matching runs are linear. On a mismatch,
 * ordering the segments costs O(n log n). Both directions share a budget
 * of max_segment_pairs, one unit per candidate pair, crossing check or
 * refinement distance test.
 * Box visits and interval construction, sorting and refinement also
 * have O(n log n) limits. Dense overlap or a gap unresolved after 64
 * halvings and bounded contact probes can prevent certification even
 * when the bound holds.
 *
 * At zero tolerance with UINT64_MAX pairs, compare exact collinear
 * unions when the bounded search fails. Unmatched point components
 * require point-on-line tests, quadratic in the worst case.
 */
bool
_lwt_LineworkWithinTolerance(const LWGEOM *input, const LWGEOM *trial, double tolerance, uint64_t max_segment_pairs);

#endif
