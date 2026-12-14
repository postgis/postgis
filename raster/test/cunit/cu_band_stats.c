/*
 * PostGIS Raster - Raster Types for PostGIS
 *
 * Copyright (C) 2012 Regents of the University of California
 *   <bkpark@ucdavis.edu>
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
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

#include "CUnit/Basic.h"
#include "cu_tester.h"

static void test_band_stats(void) {
	rt_bandstats stats = NULL;
	rt_histogram histogram = NULL;
	double bin_width[] = {100};
	double quantiles[] = {0.1, 0.3, 0.5, 0.7, 0.9};
	double quantiles2[] = {0.66666667};
	rt_quantile quantile = NULL;
	uint32_t count = 0;

	rt_raster raster;
	rt_band band;
	uint32_t x;
	uint32_t xmax = 100;
	uint32_t y;
	uint32_t ymax = 100;
	uint32_t max_run;
	double nodata;

	uint32_t values[] = {0, 91, 55, 86, 76, 41, 36, 97, 25, 63, 68, 2, 78, 15, 82, 47};
	struct quantile_llist *qlls = NULL;
	uint32_t qlls_count;

	raster = rt_raster_new(xmax, ymax);
	CU_ASSERT(raster != NULL);
	band = cu_add_band(raster, PT_32BUI, 1, 0);
	CU_ASSERT(band != NULL);

	for (x = 0; x < xmax; x++) {
		for (y = 0; y < ymax; y++) {
			rt_band_set_pixel(band, x, y, x + y, NULL);
		}
	}

	rt_band_get_nodata(band, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0, DBL_EPSILON);

	stats = (rt_bandstats) rt_band_get_summary_stats(band, 1, 0, 1, NULL, NULL, NULL);
	CU_ASSERT(stats != NULL);
	CU_ASSERT_DOUBLE_EQUAL(stats->min, 1, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(stats->max, 198, DBL_EPSILON);

	quantile = (rt_quantile) rt_band_get_quantiles(stats, NULL, 0, &count);
	CU_ASSERT(quantile != NULL);
	rtdealloc(quantile);

	histogram = (rt_histogram) rt_band_get_histogram(stats, 0, NULL, 0, 0, 0, 0, &count);
	CU_ASSERT(histogram != NULL);
	rtdealloc(histogram);

	histogram = (rt_histogram) rt_band_get_histogram(stats, 0, NULL, 0, 1, 0, 0, &count);
	CU_ASSERT(histogram != NULL);
	rtdealloc(histogram);

	histogram = (rt_histogram) rt_band_get_histogram(stats, 0, bin_width, 1, 0, 0, 0, &count);
	CU_ASSERT(histogram != NULL);
	rtdealloc(histogram);

	rtdealloc(stats->values);
	rtdealloc(stats);

	stats = (rt_bandstats) rt_band_get_summary_stats(band, 1, 0.1, 1, NULL, NULL, NULL);
	CU_ASSERT(stats != NULL);

	quantile = (rt_quantile) rt_band_get_quantiles(stats, NULL, 0, &count);
	CU_ASSERT(quantile != NULL);
	rtdealloc(quantile);

	quantile = (rt_quantile) rt_band_get_quantiles(stats, quantiles, 5, &count);
	CU_ASSERT(quantile != NULL);
	CU_ASSERT_EQUAL(count, 5);
	rtdealloc(quantile);

	histogram = (rt_histogram) rt_band_get_histogram(stats, 0, NULL, 0, 0, 0, 0, &count);
	CU_ASSERT(histogram != NULL);
	rtdealloc(histogram);

	rtdealloc(stats->values);
	rtdealloc(stats);

	stats = (rt_bandstats) rt_band_get_summary_stats(band, 1, 0.15, 0, NULL, NULL, NULL);
	CU_ASSERT(stats != NULL);
	rtdealloc(stats);

	stats = (rt_bandstats) rt_band_get_summary_stats(band, 1, 0.2, 0, NULL, NULL, NULL);
	CU_ASSERT(stats != NULL);
	rtdealloc(stats);

	stats = (rt_bandstats) rt_band_get_summary_stats(band, 1, 0.25, 0, NULL, NULL, NULL);
	CU_ASSERT(stats != NULL);
	rtdealloc(stats);

	stats = (rt_bandstats) rt_band_get_summary_stats(band, 0, 0, 1, NULL, NULL, NULL);
	CU_ASSERT(stats != NULL);
	CU_ASSERT_DOUBLE_EQUAL(stats->min, 0, DBL_EPSILON);
	CU_ASSERT_DOUBLE_EQUAL(stats->max, 198, DBL_EPSILON);

	quantile = (rt_quantile) rt_band_get_quantiles(stats, NULL, 0, &count);
	CU_ASSERT(quantile != NULL);
	rtdealloc(quantile);

	rtdealloc(stats->values);
	rtdealloc(stats);

	stats = (rt_bandstats) rt_band_get_summary_stats(band, 0, 0.1, 1, NULL, NULL, NULL);
	CU_ASSERT(stats != NULL);

	quantile = (rt_quantile) rt_band_get_quantiles(stats, NULL, 0, &count);
	CU_ASSERT(quantile != NULL);
	rtdealloc(quantile);

	rtdealloc(stats->values);
	rtdealloc(stats);

	cu_free_raster(raster);

	xmax = 4;
	ymax = 4;
	raster = rt_raster_new(4, 4);
	CU_ASSERT(raster != NULL);
	band = cu_add_band(raster, PT_8BUI, 0, 0);
	CU_ASSERT(band != NULL);
	rt_band_set_nodata(band, 0, NULL);

	for (x = 0; x < xmax; x++) {
		for (y = 0; y < ymax; y++) {
			rt_band_set_pixel(band, x, y, values[(x * ymax) + y], NULL);
		}
	}

	rt_band_get_nodata(band, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0, DBL_EPSILON);

	quantile = (rt_quantile) rt_band_get_quantiles_stream(
		band, 1, 1, 15,
		&qlls, &qlls_count,
		quantiles2, 1,
		&count);
	CU_ASSERT(quantile != NULL);
	CU_ASSERT_NOT_EQUAL(count, 0);
	CU_ASSERT_NOT_EQUAL(qlls_count, 0);
	CU_ASSERT_DOUBLE_EQUAL(quantile[0].value, 78, DBL_EPSILON);
	rtdealloc(quantile);
	quantile_llist_destroy(&qlls, qlls_count);
	qlls = NULL;
	qlls_count = 0;

	cu_free_raster(raster);

	xmax = 100;
	ymax = 100;
	raster = rt_raster_new(xmax, ymax);
	CU_ASSERT(raster != NULL);
	band = cu_add_band(raster, PT_64BF, 0, 0);
	CU_ASSERT(band != NULL);
	rt_band_set_nodata(band, 0, NULL);

	for (x = 0; x < xmax; x++) {
		for (y = 0; y < ymax; y++) {
			rt_band_set_pixel(band, x, y, (((double) x * y) + (x + y) + (x + y * x)) / (x + y + 1), NULL);
		}
	}

	rt_band_get_nodata(band, &nodata);
	CU_ASSERT_DOUBLE_EQUAL(nodata, 0, DBL_EPSILON);

	max_run = 5;
	for (x = 0; x < max_run; x++) {
		quantile = (rt_quantile) rt_band_get_quantiles_stream(
			band, 1, 1, xmax * ymax * max_run,
			&qlls, &qlls_count,
			quantiles2, 1,
			&count);
		CU_ASSERT(quantile != NULL);
		CU_ASSERT_NOT_EQUAL(count, 0);
		CU_ASSERT_NOT_EQUAL(qlls_count, 0);
		rtdealloc(quantile);
	}

	quantile_llist_destroy(&qlls, qlls_count);
	qlls = NULL;
	qlls_count = 0;

	cu_free_raster(raster);
}

static void
test_histogram_bin_initialization_bounds(void)
{
	rt_bandstats stats = NULL;
	rt_histogram histogram = NULL;
	rt_raster raster = rt_raster_new(4, 1);
	rt_band band = cu_add_band(raster, PT_8BUI, 0, 0);
	double bin_width[] = {1, 2};
	uint32_t count = 0;

	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_pixel(band, 0, 0, 1, NULL);
	rt_band_set_pixel(band, 1, 0, 2, NULL);
	rt_band_set_pixel(band, 2, 0, 3, NULL);
	rt_band_set_pixel(band, 3, 0, 4, NULL);
	stats = rt_band_get_summary_stats(band, 1, 1, 1, NULL, NULL, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(stats);

	/* Three bins with a repeating two-width pattern leave a partial group. */
	histogram = rt_band_get_histogram(stats, 3, bin_width, 2, 0, 1, 4, &count);
	CU_ASSERT_PTR_NOT_NULL_FATAL(histogram);
	CU_ASSERT_EQUAL(count, 3);
	rtdealloc(histogram);
	rtdealloc(stats->values);
	rtdealloc(stats);
	cu_free_raster(raster);
}

static void
test_band_stats_small_sample_wide_raster(void)
{
	rt_raster raster = rt_raster_new(10, 1);
	rt_band band;
	rt_bandstats stats;
	uint32_t x;

	CU_ASSERT(raster != NULL);
	band = cu_add_band(raster, PT_8BUI, 0, 0);
	CU_ASSERT(band != NULL);
	for (x = 0; x < 10; x++)
		rt_band_set_pixel(band, x, 0, x + 1, NULL);

	stats = rt_band_get_summary_stats(band, 0, 0.1, 1, NULL, NULL, NULL);
	CU_ASSERT(stats != NULL);
	CU_ASSERT_EQUAL(stats->count, 10);
	CU_ASSERT_EQUAL(stats->values[9], 10);

	if (stats != NULL)
	{
		rtdealloc(stats->values);
		rtdealloc(stats);
	}
	cu_free_raster(raster);
}

static void test_band_value_count(void) {
	rt_valuecount vcnts = NULL;

	rt_raster raster;
	rt_band band;
	uint32_t x;
	uint32_t xmax = 100;
	uint32_t y;
	uint32_t ymax = 100;
	uint32_t rtn = 0;

	double count[] = {3, 4, 5};

	raster = rt_raster_new(xmax, ymax);
	CU_ASSERT(raster != NULL); /* or we're out of virtual memory */
	band = cu_add_band(raster, PT_64BF, 0, 0);
	CU_ASSERT(band != NULL);
	rt_band_set_nodata(band, 0, NULL);

	for (x = 0; x < xmax; x++) {
		for (y = 0; y < ymax; y++) {
			rt_band_set_pixel(band, x, y, (((double) x * y) + (x + y) + (x + y * x)) / (x + y + 1), NULL);
		}
	}
	vcnts = rt_band_get_value_count(band, 1, NULL, 0, 0, NULL, &rtn);
	CU_ASSERT(vcnts != NULL);
	CU_ASSERT_NOT_EQUAL(rtn, 0);
	rtdealloc(vcnts);

	vcnts = rt_band_get_value_count(band, 1, NULL, 0, 0.01, NULL, &rtn);
	CU_ASSERT(vcnts != NULL);
	CU_ASSERT_NOT_EQUAL(rtn, 0);
	rtdealloc(vcnts);

	vcnts = rt_band_get_value_count(band, 1, NULL, 0, 0.1, NULL, &rtn);
	CU_ASSERT(vcnts != NULL);
	CU_ASSERT_NOT_EQUAL(rtn, 0);
	rtdealloc(vcnts);

	vcnts = rt_band_get_value_count(band, 1, NULL, 0, 1, NULL, &rtn);
	CU_ASSERT(vcnts != NULL);
	CU_ASSERT_NOT_EQUAL(rtn, 0);
	rtdealloc(vcnts);

	vcnts = rt_band_get_value_count(band, 1, NULL, 0, 10, NULL, &rtn);
	CU_ASSERT(vcnts != NULL);
	CU_ASSERT_NOT_EQUAL(rtn, 0);
	rtdealloc(vcnts);

	vcnts = rt_band_get_value_count(band, 1, count, 3, 1, NULL, &rtn);
	CU_ASSERT(vcnts != NULL);
	CU_ASSERT_NOT_EQUAL(rtn, 0);
	rtdealloc(vcnts);

	cu_free_raster(raster);
}

/* Included NODATA must use the same sampling and coverage moments as pixels. */
static void
test_band_stats_included_nodata(void)
{
	rt_raster raster = rt_raster_new(2, 2);
	rt_band nodata_band = cu_add_band(raster, PT_64BF, 1, 0);
	rt_band normal_band = cu_add_band(raster, PT_64BF, 1, 0);
	rt_bandstats stats;
	uint64_t count;
	double mean, q;
	int order, sampled, i;

	CU_ASSERT_PTR_NOT_NULL_FATAL(nodata_band);
	CU_ASSERT_PTR_NOT_NULL_FATAL(normal_band);
	rt_band_set_isnodata_flag(nodata_band, 1);
	rt_band_set_pixel(normal_band, 0, 0, 1, NULL);
	rt_band_set_pixel(normal_band, 0, 1, 1, NULL);
	rt_band_set_pixel(normal_band, 1, 0, 3, NULL);
	rt_band_set_pixel(normal_band, 1, 1, 3, NULL);
	CU_ASSERT(rt_band_get_isnodata_flag(nodata_band));

	for (sampled = 0; sampled < 2; sampled++)
	{
		for (order = 0; order < 2; order++)
		{
			count = 0;
			mean = q = 0;
			for (i = 0; i < 2; i++)
			{
				rt_band band = (i == order) ? nodata_band : normal_band;
				stats = rt_band_get_summary_stats(band, 0, sampled ? 0.5 : 1, 1, &count, &mean, &q);
				CU_ASSERT_PTR_NOT_NULL_FATAL(stats);
				CU_ASSERT_EQUAL(stats->count, sampled ? 2 : 4);
				CU_ASSERT_DOUBLE_EQUAL(stats->sample, sampled ? 0.5 : 1, DBL_EPSILON);
				CU_ASSERT_PTR_NOT_NULL(stats->values);
				if (stats->values)
					rtdealloc(stats->values);
				rtdealloc(stats);
			}
			/* Samples are [0,0,1,3], full data repeat every value twice. */
			CU_ASSERT_EQUAL(count, sampled ? 4 : 8);
			CU_ASSERT_DOUBLE_EQUAL(mean, 1, 1e-12);
			CU_ASSERT_DOUBLE_EQUAL(q, sampled ? 6 : 12, 1e-12);
		}
	}

	count = 0;
	mean = q = 0;
	stats = rt_band_get_summary_stats(nodata_band, 1, 0.5, 0, &count, &mean, &q);
	CU_ASSERT_PTR_NOT_NULL_FATAL(stats);
	CU_ASSERT_EQUAL(stats->count, 0);
	CU_ASSERT_EQUAL(count, 0);
	rtdealloc(stats);
	cu_free_raster(raster);
}

/* An intermediate square overflows but the variance is representable. */
static void
test_band_stats_coverage_moment(void)
{
	rt_raster raster = rt_raster_new(2, 1);
	rt_band band = cu_add_band(raster, PT_64BF, 0, 0);
	rt_coverage_moments m;

	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_pixel(band, 1, 0, 1.5e154, NULL);
	rt_band_get_coverage_moments(band, false, 1, &m);
	CU_ASSERT_EQUAL(m.count, 2);
	CU_ASSERT_DOUBLE_EQUAL(rt_coverage_mean(&m) / 1e154, 0.75, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(rt_coverage_stddev(&m, false) / 1e154, 0.75, 1e-12);
	cu_free_raster(raster);
}

static void
test_band_stats_shifted_moments(void)
{
	const double x = ldexp(1, 564);
	const double d = ldexp(1, 512);
	rt_raster raster = rt_raster_new(3, 1);
	rt_band band = cu_add_band(raster, PT_64BF, 0, 0);
	rt_coverage_moments coverage = {0};

	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_pixel(band, 0, 0, x, NULL);
	rt_band_set_pixel(band, 1, 0, x + d, NULL);
	rt_band_set_pixel(band, 2, 0, x + d, NULL);
	rt_band_get_coverage_moments(band, false, 1, &coverage);
	CU_ASSERT_EQUAL(coverage.count, 3);
	CU_ASSERT_EQUAL(rt_coverage_mean(&coverage), x + d);
	CU_ASSERT_DOUBLE_EQUAL(rt_coverage_stddev(&coverage, false) / d, sqrt(2.0) / 3, 1e-12);
	cu_free_raster(raster);
}

/* Merging one outlier with 2^59 ones rounds the weight of the larger
 * group to 1. Its small mean shift still matters in the next merge. */
static void
test_band_stats_unequal_means(void)
{
	const double values[] = {-0x1p30, 1, 3};
	rt_raster raster = rt_raster_new(1, 1);
	rt_band band = cu_add_band(raster, PT_64BF, 0, 0);

	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	for (int reverse = 0; reverse < 2; reverse++)
	{
		rt_coverage_moments m = {0};

		for (int i = 0; i < 3; i++)
		{
			int j = reverse ? 2 - i : i;
			rt_coverage_moments block = {0};

			rt_band_set_pixel(band, 0, 0, values[j], NULL);
			rt_band_get_coverage_moments(band, false, 1, &block);
			for (int k = 0; j && k < 59; k++)
			{
				rt_coverage_moments copy = block;
				rt_coverage_moments_merge(&block, &copy);
			}
			rt_coverage_moments_merge(&m, &block);
		}
		/* The mean square rounds to 6 and the mean to 2 - 2^-30. */
		CU_ASSERT_DOUBLE_EQUAL(rt_coverage_stddev(&m, false), sqrt(2 + 0x1p-28), 1e-14);
	}
	cu_free_raster(raster);
}

/* One pixel differs from the other n - 1 by 2^-501. Translating the
 * pixels by -2^-448 changes the internal scale but not the deviation. */
static void
test_band_stats_subnormal_variance(void)
{
	const uint64_t n = UINT64_C(3) << 61;
	const double d = 0x1p-501;
	rt_raster raster = rt_raster_new(1, 1);
	rt_band band = cu_add_band(raster, PT_64BF, 0, 0);

	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	for (int i = 0; i < 2; i++)
	{
		double x = i ? 0 : 0x1p-448;
		rt_coverage_moments m = {0}, block = {0};

		rt_band_set_pixel(band, 0, 0, x, NULL);
		rt_band_get_coverage_moments(band, false, 1, &m);
		rt_band_set_pixel(band, 0, 0, x - d, NULL);
		rt_band_get_coverage_moments(band, false, 1, &block);
		for (uint64_t k = n - 1; k; k >>= 1)
		{
			rt_coverage_moments copy = block;
			if (k & 1)
				rt_coverage_moments_merge(&m, &block);
			rt_coverage_moments_merge(&block, &copy);
		}
		CU_ASSERT_EQUAL(m.count, n);
		/* At this count sqrt((n - 1) / n) rounds to one. */
		CU_ASSERT_DOUBLE_EQUAL(rt_coverage_stddev(&m, false) / (d / sqrt(n)), 1, 1e-14);
		CU_ASSERT_DOUBLE_EQUAL(rt_coverage_stddev(&m, true) / (d / sqrt(n)), 1, 1e-14);
	}
	cu_free_raster(raster);
}

/* A population of equal numbers of -DBL_MAX and DBL_MAX has the
 * largest representable deviation, even when each group sum overflows. */
static void
test_band_stats_finite_limits(void)
{
	rt_raster raster = rt_raster_new(1, 1);
	rt_band band = cu_add_band(raster, PT_64BF, 0, 0);
	rt_coverage_moments minus = {0};
	rt_coverage_moments plus = {0};

	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_pixel(band, 0, 0, DBL_MAX, NULL);
	rt_band_get_coverage_moments(band, false, 1, &plus);
	rt_band_set_pixel(band, 0, 0, -DBL_MAX, NULL);
	rt_band_get_coverage_moments(band, false, 1, &minus);

	for (int n = 1; n <= 100; n++)
	{
		rt_coverage_moments m = {0};

		for (int i = 0; i < n; i++)
			rt_coverage_moments_merge(&m, &minus);
		CU_ASSERT_EQUAL(rt_coverage_mean(&m), -DBL_MAX);
		for (int i = 0; i < n; i++)
			rt_coverage_moments_merge(&m, &plus);
		CU_ASSERT_EQUAL(rt_coverage_sum(&m), 0);
		CU_ASSERT_DOUBLE_EQUAL(rt_coverage_stddev(&m, false) / DBL_MAX, 1, 1e-14);
	}

	/* The rounded double count drops the last pixel in 2^53 + 1.
	 * The population deviation of a balanced pair of such groups
	 * is exactly DBL_MAX, even with a count that is not a power of two. */
	{
		rt_coverage_moments pos = plus, neg = minus, lower = {0}, adjacent;
		double prev = nextafter(DBL_MAX, 0);

		rt_band_set_pixel(band, 0, 0, prev, NULL);
		rt_band_get_coverage_moments(band, false, 1, &lower);
		adjacent = lower;
		for (int i = 0; i < 53; i++)
		{
			rt_coverage_moments copy = pos;
			rt_coverage_moments_merge(&pos, &copy);
			copy = neg;
			rt_coverage_moments_merge(&neg, &copy);
			copy = adjacent;
			rt_coverage_moments_merge(&adjacent, &copy);
		}
		rt_coverage_moments_merge(&pos, &plus);
		rt_coverage_moments_merge(&neg, &minus);
		CU_ASSERT_EQUAL(rt_coverage_mean(&pos), DBL_MAX);
		CU_ASSERT_EQUAL(rt_coverage_mean(&neg), -DBL_MAX);
		rt_coverage_moments_merge(&adjacent, &lower);
		rt_coverage_moments_merge(&adjacent, &pos);
		CU_ASSERT_EQUAL(rt_coverage_mean(&adjacent), prev); /* midpoint ties to even */
		rt_coverage_moments_merge(&pos, &neg);
		CU_ASSERT_EQUAL(rt_coverage_stddev(&pos, false), DBL_MAX);
	}

	/* Exercise carries up to the highest digit without allocating a
	 * large raster. The two opposite totals cancel before rounding. */
	for (int n = 0; n < 61; n++)
	{
		rt_coverage_moments copy = plus;
		rt_coverage_moments_merge(&plus, &copy);
		copy = minus;
		rt_coverage_moments_merge(&minus, &copy);
	}
	CU_ASSERT_EQUAL(rt_coverage_mean(&plus), DBL_MAX);
	CU_ASSERT_EQUAL(rt_coverage_mean(&minus), -DBL_MAX);
	rt_coverage_moments_merge(&plus, &minus);
	CU_ASSERT_EQUAL(rt_coverage_sum(&plus), 0);
	CU_ASSERT_EQUAL(rt_coverage_stddev(&plus, false), DBL_MAX);
	cu_free_raster(raster);
}

static void
test_band_selection(void)
{
	rt_raster raster = rt_raster_new(3, 2);
	rt_raster mask = rt_raster_new(4, 1);
	rt_band band = cu_add_band(raster, PT_8BUI, 1, 0);
	rt_band_selection selection = {cu_add_band(mask, PT_1BB, 1, 0), -1, 1};
	double search[] = {42, 0};
	uint32_t total, n;
	rt_valuecount counts;
	rt_bandstats stats;
	rt_coverage_moments moments;

	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	CU_ASSERT_PTR_NOT_NULL_FATAL(selection.band);
	/* The first mask cell is left of the source. Within the bottom row,
	 * select the two ends and skip the middle cell. */
	rt_band_set_pixel(selection.band, 0, 0, 1, NULL);
	rt_band_set_pixel(selection.band, 1, 0, 1, NULL);
	rt_band_set_pixel(selection.band, 3, 0, 1, NULL);
	rt_band_set_isnodata_flag(band, 1);
	counts = rt_band_get_masked_value_count(band, 0, search, 2, 0, &total, &n, &selection);
	CU_ASSERT_PTR_NOT_NULL_FATAL(counts);
	CU_ASSERT_EQUAL(n, 2);
	CU_ASSERT_EQUAL(total, 2);
	CU_ASSERT_EQUAL(counts[0].count, 0);
	CU_ASSERT_EQUAL(counts[1].count, 2);
	CU_ASSERT_DOUBLE_EQUAL(counts[1].percent, 1, DBL_EPSILON);
	rtdealloc(counts);

	counts = rt_band_get_masked_value_count(band, 1, search, 2, 0, &total, &n, &selection);
	CU_ASSERT_PTR_NULL(counts);
	CU_ASSERT_EQUAL(n, 0);
	CU_ASSERT_EQUAL(total, 0);

	rt_band_set_pixel(band, 0, 1, 42, NULL);
	rt_band_set_pixel(band, 1, 1, 100, NULL);
	stats = rt_band_get_masked_summary_stats(band, 0, 0, &selection, NULL, NULL, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(stats);
	CU_ASSERT_EQUAL(stats->count, 2);
	CU_ASSERT_EQUAL(stats->sum, 42);
	rtdealloc(stats);

	rt_band_get_masked_coverage_moments(band, false, &selection, &moments);
	CU_ASSERT_EQUAL(moments.count, 2);
	CU_ASSERT_EQUAL(rt_coverage_sum(&moments), 42);
	CU_ASSERT_EQUAL(rt_coverage_mean(&moments), 21);

	/* A requested subset changes the output rows, never the denominator. */
	counts = rt_band_get_masked_value_count(band, 0, search, 1, 0, &total, &n, &selection);
	CU_ASSERT_PTR_NOT_NULL_FATAL(counts);
	CU_ASSERT_EQUAL(n, 1);
	CU_ASSERT_EQUAL(counts[0].count, 1);
	CU_ASSERT_DOUBLE_EQUAL(counts[0].percent, 0.5, DBL_EPSILON);
	rtdealloc(counts);
	cu_free_raster(mask);
	cu_free_raster(raster);
}

static void
test_quantile_input_bounds(void)
{
	const struct {
		double quantile;
		int accepted;
		double value;
	} cases[] = {{NAN, 0, 0}, {0.0, 1, 2}, {1.0, 1, 4}};
	rt_raster raster = rt_raster_new(2, 1);
	rt_band band = cu_add_band(raster, PT_8BUI, 0, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(band);
	rt_band_set_pixel(band, 0, 0, 2, NULL);
	rt_band_set_pixel(band, 1, 0, 4, NULL);
	rt_bandstats stats = rt_band_get_summary_stats(band, 0, 1, 1, NULL, NULL, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(stats);

	for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
	{
		double quantile = cases[i].quantile;
		struct quantile_llist *qlls = NULL;
		uint32_t qlls_count = 0;
		uint32_t counts[2] = {0};
		rt_quantile results[2];
		results[0] = rt_band_get_quantiles(stats, &quantile, 1, &counts[0]);
		results[1] = rt_band_get_quantiles_stream(band, 0, 1, 2, &qlls, &qlls_count, &quantile, 1, &counts[1]);

		for (uint32_t j = 0; j < sizeof(results) / sizeof(results[0]); j++)
		{
			CU_ASSERT_EQUAL(!!results[j], cases[i].accepted);
			if (results[j])
			{
				CU_ASSERT_EQUAL(counts[j], 1);
				if (counts[j])
					CU_ASSERT_DOUBLE_EQUAL(results[j][0].value, cases[i].value, DBL_EPSILON);
				rtdealloc(results[j]);
			}
		}
		quantile_llist_destroy(&qlls, qlls_count);
	}
	rtdealloc(stats->values);
	rtdealloc(stats);
	cu_free_raster(raster);
}

/* #1048, #2566: exercise bigint populations without allocating the tiles. */
static void
test_distribution_counts(void)
{
	const uint64_t quarter = UINT64_C(12384898975268867);
	const uint64_t boundary = 3 * quarter - 1;
	const uint64_t last = 4 * quarter - 1;
	rt_quantile_rank rank = rt_coverage_quantile_rank(last, 0.75);

	CU_ASSERT_EQUAL(rank.index, boundary);
	CU_ASSERT_EQUAL_FATAL(rank.nparts, 1);
	CU_ASSERT_EQUAL(rank.parts[0], 0.25);
	CU_ASSERT_EQUAL(rt_coverage_quantile_rank(last, nextafter(0.75, 0)).index, boundary - 6);
	CU_ASSERT_EQUAL(rt_coverage_quantile_rank(last, nextafter(0.75, 1)).index, boundary + 5);
	CU_ASSERT_EQUAL(rt_coverage_quantile_rank(INT64_MAX - 1, 1).index, INT64_MAX - 1);
	CU_ASSERT_EQUAL(rt_coverage_fraction(3 * quarter, 4 * quarter), 0.75);
	CU_ASSERT_EQUAL(rt_coverage_fraction(quarter, 4 * quarter), 0.25);
	CU_ASSERT_EQUAL(rt_coverage_fraction(0, 0), 0);
	CU_ASSERT_EQUAL(rt_coverage_fraction(262142, 262143), 0x1.ffff7fffdffffp-1);

	CU_ASSERT_EQUAL(rt_histogram_bin_count(25), 5);
	CU_ASSERT_EQUAL(rt_histogram_bin_count(30), 6);
	for (uint32_t i = 5; i <= 62; i++)
	{
		uint64_t n = UINT64_C(1) << i;
		CU_ASSERT_EQUAL(rt_histogram_bin_count(n - 1), i + 1);
		CU_ASSERT_EQUAL(rt_histogram_bin_count(n), i + 1);
		CU_ASSERT_EQUAL(rt_histogram_bin_count(n + 1), i + 2);
	}
}

/* register tests */
void band_stats_suite_setup(void);
void band_stats_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("band_stats", NULL, NULL);
	PG_ADD_TEST(suite, test_band_stats);
	PG_ADD_TEST(suite, test_distribution_counts);
	PG_ADD_TEST(suite, test_quantile_input_bounds);
	PG_ADD_TEST(suite, test_histogram_bin_initialization_bounds);
	PG_ADD_TEST(suite, test_band_stats_small_sample_wide_raster);
	PG_ADD_TEST(suite, test_band_stats_included_nodata);
	PG_ADD_TEST(suite, test_band_stats_coverage_moment);
	PG_ADD_TEST(suite, test_band_stats_shifted_moments);
	PG_ADD_TEST(suite, test_band_stats_unequal_means);
	PG_ADD_TEST(suite, test_band_stats_subnormal_variance);
	PG_ADD_TEST(suite, test_band_stats_finite_limits);
	PG_ADD_TEST(suite, test_band_value_count);
	PG_ADD_TEST(suite, test_band_selection);
}

