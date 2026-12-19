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

#include "librtcore.h"
#include "librtcore_internal.h"

/* Match PostgreSQL float ordering, including NaN pixels. */
static int
compare_quantile_values(const void *a, const void *b)
{
	const double x = *(const double *)a;
	const double y = *(const double *)b;

	if (isnan(x))
		return isnan(y) ? 0 : 1;
	if (isnan(y))
		return -1;
	return (x > y) - (x < y);
}

/******************************************************************************
* rt_band_get_summary_stats()
******************************************************************************/

/* Limit statistics, moments, and frequency scans to the same half-open
 * window. Clip the signed origin before subtracting it in per-pixel lookup. */
static void
rt_stats_bounds(rt_band band,
		const rt_band_selection *mask,
		uint32_t *xmin,
		uint32_t *xmax,
		uint32_t *ymin,
		uint32_t *ymax)
{
	const int64_t right = (int64_t)mask->x + mask->band->width;
	const int64_t bottom = (int64_t)mask->y + mask->band->height;

	*xmin = mask->x > 0 ? mask->x : 0;
	*ymin = mask->y > 0 ? mask->y : 0;
	*xmax = right <= 0 ? 0 : (right < band->width ? right : band->width);
	*ymax = bottom <= 0 ? 0 : (bottom < band->height ? bottom : band->height);
}

static inline bool
rt_stats_mask_pixel(const rt_band_selection *mask, int x, int y, bool *outside)
{
	double unused;
	return rt_band_get_pixel(mask->band, x - mask->x, y - mask->y, &unused, outside);
}

static rt_bandstats
rt_band_summary_stats_impl(rt_band band,
			   int exclude_nodata_value,
			   double sample,
			   int inc_vals,
			   uint64_t *cK,
			   double *cM,
			   double *cQ,
			   const rt_band_selection *mask)
{
	uint32_t x = 0;
	uint32_t xmin = 0, ymin = 0, xmax;
	int64_t y = 0;
	uint32_t z = 0;
	uint32_t offset = 0;
	uint32_t diff = 0;
	bool success;
	int hasnodata = FALSE;
	double nodata = 0;
	double *values = NULL;
	double value;
	bool isnodata = false;
	rt_bandstats stats = NULL;

	uint32_t do_sample = 0;
	uint32_t sample_size = 0;
	uint32_t sample_per = 0;
	uint32_t sample_int = 0;
	uint32_t i = 0;
	double sum = 0;
	uint32_t k = 0;
	double M = 0;
	double Q = 0;

#if POSTGIS_DEBUG_LEVEL > 0
	clock_t start, stop;
	double elapsed = 0;
#endif

	RASTER_DEBUG(3, "starting");
#if POSTGIS_DEBUG_LEVEL > 0
	start = clock();
#endif

	assert(NULL != band);
	xmax = band->width;

	/* band is empty (width < 1 || height < 1) */
	if (band->width < 1 || band->height < 1) {
		stats = (rt_bandstats) rtalloc(sizeof(struct rt_bandstats_t));
		if (NULL == stats) {
			rterror("rt_band_get_summary_stats: Could not allocate memory for stats");
			return NULL;
		}

		rtwarn("Band is empty as width and/or height is 0");

		stats->sample = 1;
		stats->sorted = 0;
		stats->values = NULL;
		stats->count = 0;
		stats->min = stats->max = 0;
		stats->sum = 0;
		stats->mean = 0;
		stats->stddev = -1;

		return stats;
	}

	hasnodata = rt_band_get_hasnodata_flag(band);
	if (hasnodata != FALSE)
		rt_band_get_nodata(band, &nodata);
	else
		exclude_nodata_value = 0;

	RASTER_DEBUGF(3, "nodata = %f", nodata);
	RASTER_DEBUGF(3, "hasnodata = %d", hasnodata);
	RASTER_DEBUGF(3, "exclude_nodata_value = %d", exclude_nodata_value);

	/* Included NODATA pixels need normal sampling and coverage moments. */
	if (exclude_nodata_value && rt_band_get_isnodata_flag(band) != FALSE)
	{
		stats = (rt_bandstats) rtalloc(sizeof(struct rt_bandstats_t));
		if (NULL == stats) {
			rterror("rt_band_get_summary_stats: Could not allocate memory for stats");
			return NULL;
		}

		stats->sample = 1;
		stats->sorted = 0;
		stats->values = NULL;

		rtwarn("All pixels of band have the NODATA value");

		stats->count = 0;
		stats->min = stats->max = 0;
		stats->sum = 0;
		stats->mean = 0;
		stats->stddev = -1;

		return stats;
	}

	/* clamp percentage */
	if (
		(sample < 0 || FLT_EQ(sample, 0.0)) ||
		(sample > 1 || FLT_EQ(sample, 1.0))
	) {
		do_sample = 0;
		sample = 1;
	}
	else
		do_sample = 1;
	RASTER_DEBUGF(3, "do_sample = %d", do_sample);

	/* sample all pixels */
	if (!do_sample) {
		sample_size = (uint32_t)band->width * band->height;
		sample_per = band->height;
	}
	/*
	 randomly sample a percentage of available pixels
	 sampling method is known as
	 	"systematic random sample without replacement"
	*/
	else {
		sample_size = round(((uint32_t)band->width * band->height) * sample);
		sample_per = round(sample_size / band->width);
		if (sample_per < 1)
			sample_per = 1;
		sample_int = round(band->height / sample_per);
		srand(time(NULL));
	}

	RASTER_DEBUGF(3, "sampling %d of %d available pixels w/ %d per set"
		, sample_size, (band->width * band->height), sample_per);
	if (mask)
		rt_stats_bounds(band, mask, &xmin, &xmax, &ymin, &sample_per);

	if (inc_vals && xmin < xmax && ymin < sample_per)
	{
		/* Independent per-column sampling may exceed the rounded sample size. */
		size_t sample_capacity = (size_t)(xmax - xmin) * (sample_per - ymin);
		values = rtalloc(sizeof(double) * sample_capacity);
		if (!values)
		{
			rtwarn("Could not allocate memory for values");
			inc_vals = 0;
		}
	}

	/* initialize stats */
	stats = (rt_bandstats) rtalloc(sizeof(struct rt_bandstats_t));
	if (NULL == stats) {
		if (values)
			rtdealloc(values);
		rterror("rt_band_get_summary_stats: Could not allocate memory for stats");
		return NULL;
	}
	stats->sample = sample;
	stats->count = 0;
	stats->sum = 0;
	stats->mean = 0;
	stats->stddev = -1;
	stats->min = stats->max = 0;
	stats->values = NULL;
	stats->sorted = 0;

	for (x = xmin, k = 0; x < xmax; x++)
	{
		y = -1;
		diff = 0;

		for (i = ymin, z = 0; i < sample_per; i++)
		{
			if (!do_sample)
				y = i;
			else {
				offset = (rand() % sample_int) + 1;
				y += diff + offset;
				diff = sample_int - offset;
			}
			RASTER_DEBUGF(5, "(x, y, z) = (%u, %lld, %u)", x, y, z);
			if (y >= band->height || z > sample_per) break;

			if (mask)
			{
				if (!rt_stats_mask_pixel(mask, x, y, &isnodata))
				{
					if (values)
						rtdealloc(values);
					rtdealloc(stats);
					rterror("Cannot read statistics mask");
					return NULL;
				}
				if (isnodata)
					continue;
			}
			success = rt_band_get_pixel(band, x, y, &value, &isnodata);

			if ((success) && (!exclude_nodata_value || (exclude_nodata_value && !isnodata)))
			{

				/* inc_vals set, collect pixel values */
				if (inc_vals) values[k] = value;

				/* average */
				k++;
				sum += value;

				/*
					one-pass standard deviation
					http://www.eecs.berkeley.edu/~mhoemmen/cs194/Tutorials/variance.pdf
				*/
				if (k == 1) {
					Q = 0;
					M = value;
				}
				else {
					Q += (((k  - 1) * pow(value - M, 2)) / k);
					M += ((value - M ) / k);
				}

				/* coverage one-pass standard deviation */
				if (NULL != cK) {
					(*cK)++;
					if (*cK == 1) {
						*cQ = 0;
						*cM = value;
					}
					else {
						*cQ += (((*cK  - 1) * pow(value - *cM, 2)) / *cK);
						*cM += ((value - *cM ) / *cK);
					}
				}

				/* min/max */
				if (stats->count < 1) {
					stats->count = 1;
					stats->min = stats->max = value;
				}
				else {
					if (value < stats->min)
						stats->min = value;
					if (value > stats->max)
						stats->max = value;
				}
			}

			z++;
		}
	}

	RASTER_DEBUG(3, "sampling complete");

	stats->count = k;
	if (k > 0) {
		if (inc_vals) {
			/* free unused memory */
			values = rtrealloc(values, k * sizeof(double));
			stats->values = values;
		}

		stats->sum = sum;
		stats->mean = sum / k;

		/* standard deviation */
		if (!do_sample)
			stats->stddev = sqrt(Q / k);
		/* sample deviation */
		else {
			if (k < 2)
				stats->stddev = -1;
			else
				stats->stddev = sqrt(Q / (k - 1));
		}
	}
	/* inc_vals thus values allocated but not used */
	else if (values)
		rtdealloc(values);

	/* if do_sample is one */
	if (do_sample && k < 1)
		rtwarn("All sampled pixels of band have the NODATA value");

#if POSTGIS_DEBUG_LEVEL > 0
	stop = clock();
	elapsed = ((double) (stop - start)) / CLOCKS_PER_SEC;
	RASTER_DEBUGF(3, "(time, count, mean, stddev, min, max) = (%0.4f, %d, %f, %f, %f, %f)",
		elapsed, stats->count, stats->mean, stats->stddev, stats->min, stats->max);
#endif

	RASTER_DEBUG(3, "done");
	return stats;
}

rt_bandstats
rt_band_get_summary_stats(rt_band band,
			  int exclude_nodata_value,
			  double sample,
			  int inc_vals,
			  uint64_t *cK,
			  double *cM,
			  double *cQ)
{ return rt_band_summary_stats_impl(band, exclude_nodata_value, sample, inc_vals, cK, cM, cQ, NULL); }

rt_bandstats
rt_band_get_masked_summary_stats(rt_band band,
				 int exclude_nodata_value,
				 int inc_vals,
				 const rt_band_selection *mask,
				 uint64_t *cK,
				 double *cM,
				 double *cQ)
{ return rt_band_summary_stats_impl(band, exclude_nodata_value, 1, inc_vals, cK, cM, cQ, mask); }

/* Coverage moments for ST_SummaryStatsAgg. */

/* Neumaier summation retains small contributions after cancellation. */
static inline void
rt_coverage_add(rt_compensated_sum *s, double value)
{
	double sum = s->value + value;

	if (!isfinite(sum))
		s->correction = 0;
	else if (fabs(s->value) >= fabs(value))
		s->correction += (s->value - sum) + value;
	else
		s->correction += (value - sum) + s->value;
	s->value = sum;
}

static inline void
rt_coverage_merge_sum(rt_compensated_sum *dst, const rt_compensated_sum *src)
{
	rt_coverage_add(dst, src->value);
	rt_coverage_add(dst, src->correction);
}

/* Accumulate the significand exactly, including across worker merges.
 * One band has fewer than 2^32 pixels, so its signed 30-bit pieces
 * fit in int64_t without propagating carries in the pixel loop. */
#define RT_SUM_BITS 30
#define RT_SUM_BASE (INT64_C(1) << RT_SUM_BITS)
#define RT_SUM_ONES 36

/* Digit 67 starts at 2^930. All the bits of a binary64 value of
 * magnitude at least 2^982 fit in this digit and the next three. */
#define RT_SQUARE_FIRST 67

/* Add a multiple of normalized signed digits, propagating the carry.
 * A product of two 30-bit digits and both additions fit in int64_t. */
static void
rt_add_product(int64_t *dst, const int64_t *src, int n, int64_t factor)
{
	int64_t carry = 0;

	for (int i = 0; i < n || carry; i++)
	{
		int64_t value = dst[i] + carry;
		if (i < n)
			value += src[i] * factor;
		dst[i] = value % RT_SUM_BASE;
		carry = value / RT_SUM_BASE;
	}
}

/* Split a finite double into signed accumulator digits. For the midpoint
 * to the next larger magnitude, append a one below its last bit. */
static inline int
rt_pixel_digits(uint64_t bits, bool midpoint, int64_t pieces[3])
{
	uint64_t significand = bits & ((UINT64_C(1) << 52) - 1);
	int exponent = (bits >> 52) & 0x7ff;
	uint64_t shifted;
	int shift;

	if (exponent)
	{
		significand |= UINT64_C(1) << 52;
		exponent--;
	}
	if (midpoint)
	{
		significand = (significand << 1) + 1;
		exponent--;
	}

	/* The least subnormal is 2^-1074, six bits into digit zero. */
	shift = (exponent + 6) % RT_SUM_BITS;
	shifted = significand << shift;
	pieces[0] = shifted & (RT_SUM_BASE - 1);
	pieces[1] = (shifted >> RT_SUM_BITS) & (RT_SUM_BASE - 1);
	pieces[2] = significand >> (2 * RT_SUM_BITS - shift);
	return (exponent + 6) / RT_SUM_BITS;
}

static inline void
rt_pixel_sum_add(rt_coverage_moments *m, double value)
{
	rt_pixel_sum *s = &m->sum;
	int64_t pieces[3];
	uint64_t bits;
	int sign, index;

	if (!value)
		return;
	if (!isfinite(value))
	{
		s->nonfinite += value;
		return;
	}
	memcpy(&bits, &value, sizeof(bits));
	sign = bits >> 63 ? -1 : 1;
	index = rt_pixel_digits(bits, false, pieces);
	s->digits[index] += sign * pieces[0];
	s->digits[index + 1] += sign * pieces[1];
	s->digits[index + 2] += sign * pieces[2];

	/* If even one pixel is smaller, the sample variance cannot reach
	 * the overflow midpoint (see rt_coverage_large_stddev). */
	if (index >= RT_SQUARE_FIRST)
	{
		int start = 2 * (index - RT_SQUARE_FIRST);
		for (int i = 0; i < 3; i++)
			rt_add_product(m->squares + start + i, pieces, 3, pieces[i]);
	}
	if (index < s->low)
		s->low = index;
	if (index + 2 > s->high)
		s->high = index + 2;
}

/* Carry after each band or merge, before reading any leading digits. */
static void
rt_pixel_sum_carry(rt_pixel_sum *s)
{
	int64_t carry = 0;
	int i;

	for (i = s->low; i <= s->high || carry; i++)
	{
		int64_t v = s->digits[i] + carry;
		s->digits[i] = v % RT_SUM_BASE;
		carry = v / RT_SUM_BASE;
	}
	s->high = i - 1;
	while (s->low < s->high && !s->digits[s->high])
		s->high--;
	while (s->low < s->high && !s->digits[s->low])
		s->low++;
}

/* Read the leading digits after cancellation. Keep guard digits for
 * dividing by the count before restoring the original exponent. */
static rt_compensated_sum
rt_pixel_sum_leading(const rt_pixel_sum *s, int *exponent)
{
	rt_compensated_sum result = {s->nonfinite, 0};
	int i;

	/* The last 30-bit digit brings the total to at most 104 bits.
	 * Leave room in the two doubles for the sign of the discarded tail. */
	for (i = s->high; i >= s->low && fabs(result.value) < 0x1p74; i--)
	{
		result.value *= RT_SUM_BASE;
		result.correction *= RT_SUM_BASE;
		rt_coverage_add(&result, s->digits[i]);
	}
	*exponent = (i + 1 - RT_SUM_ONES) * RT_SUM_BITS;
	while (i >= s->low && !s->digits[i])
		i--;
	if (i >= s->low)
		result.correction += s->digits[i] > 0 ? 0.5 : -0.5;
	return result;
}

/* A 64-bit count times a squared difference must fit, even when rounding
 * pushes the unscaled moment beyond DBL_MAX. Keep ordinary values unchanged.
 * A power-of-two shift of 640 maps both binary64 tails into [-448,448]
 * in exponent. All-zero inputs can take any unit when a nonzero value arrives. */
static inline double
rt_coverage_unit(double value)
{
	double magnitude = fabs(value);

	if (!magnitude)
		return 0;
	if (magnitude > 0x1p448)
		return 0x1p640;
	if (magnitude < 0x1p-448)
		return 0x1p-640;
	return 1;
}

static void
rt_coverage_rescale(rt_coverage_moments *m, double unit)
{
	if (m->unit)
	{
		int shift = ilogb(m->unit) - ilogb(unit);
		m->mean.value = ldexp(m->mean.value, shift);
		m->mean.correction = ldexp(m->mean.correction, shift);
		m->m2.value = ldexp(m->m2.value, 2 * shift);
		m->m2.correction = ldexp(m->m2.correction, 2 * shift);
	}
	m->unit = unit;
}

/* Kahan summation keeps small positive increments to the moment and
 * prevents the mean from stalling on long runs of similar pixels. */
static inline void
rt_coverage_increment(rt_compensated_sum *s, double value)
{
	double increment = value + s->correction;
	double next = s->value + increment;

	s->correction = increment - (next - s->value);
	s->value = next;
}

static inline void
rt_coverage_add_pixel(rt_coverage_moments *m, double value)
{
	double x = value;

	if (m->unit != 1 || fabs(value) > 0x1p448)
	{
		double unit = rt_coverage_unit(value);
		if (unit > m->unit)
			rt_coverage_rescale(m, unit);
		if (m->unit)
			x /= m->unit;
	}

	if (++m->count == 1)
		m->mean.value = x;
	else
	{
		double delta = (x - m->mean.value) - m->mean.correction;
		double step;

		if (!delta)
			return;
		step = delta / m->count;
		rt_coverage_increment(&m->m2, delta * (delta - step));
		rt_coverage_increment(&m->mean, step);
	}
}

/* A NaN contributes to the count and moments, but cannot hide an
 * ordered extremum. Keep the first value on ties, including signed zero. */
static inline void
rt_coverage_extrema(rt_coverage_moments *m, double min, double max)
{
	if (!m->count || isnan(m->min))
	{
		m->min = min;
		m->max = max;
		return;
	}
	if (min < m->min)
		m->min = min;
	if (max > m->max)
		m->max = max;
}

void
rt_coverage_moments_merge(rt_coverage_moments *dst, const rt_coverage_moments *src)
{
	rt_coverage_moments scaled;
	uint64_t count;
	double delta, weight;

	if (!src->count)
		return;
	if (!dst->count)
	{
		*dst = *src;
		return;
	}

	if (src->unit > dst->unit)
		rt_coverage_rescale(dst, src->unit);
	else if (src->unit < dst->unit)
	{
		scaled = *src;
		rt_coverage_rescale(&scaled, dst->unit);
		src = &scaled;
	}

	count = dst->count + src->count;
	weight = (double)dst->count * src->count / count;
	delta = (src->mean.value - dst->mean.value) + (src->mean.correction - dst->mean.correction);
	rt_coverage_merge_sum(&dst->m2, &src->m2);
	rt_coverage_add(&dst->m2, delta * (delta * weight));
	/* Shift from the larger group so a disproportionate merge cannot
	 * erase the smaller group's contribution by rounding its weight. */
	if (src->count > dst->count)
	{
		dst->mean = src->mean;
		rt_coverage_increment(&dst->mean, -delta * ((double)dst->count / count));
	}
	else
		rt_coverage_increment(&dst->mean, delta * ((double)src->count / count));
	rt_coverage_extrema(dst, src->min, src->max);
	dst->count = count;
	dst->sampled |= src->sampled;
	if (src->unit > 1)
		rt_add_product(dst->squares, src->squares, 9, 1);

	dst->sum.nonfinite += src->sum.nonfinite;
	for (int i = src->sum.low; i <= src->sum.high; i++)
		dst->sum.digits[i] += src->sum.digits[i];
	if (src->sum.low < dst->sum.low)
		dst->sum.low = src->sum.low;
	if (src->sum.high > dst->sum.high)
		dst->sum.high = src->sum.high;
	rt_pixel_sum_carry(&dst->sum);
}

double
rt_coverage_sum(const rt_coverage_moments *m)
{
	int exponent;
	rt_compensated_sum sum = rt_pixel_sum_leading(&m->sum, &exponent);

	return ldexp(sum.value + sum.correction, exponent);
}

/* Compare the exact magnitude of the sum to count times the midpoint
 * between two adjacent doubles. At equality, prefer the even significand. */
static bool
rt_mean_rounds_up(const rt_coverage_moments *m, uint64_t bits, int sign)
{
	rt_pixel_sum diff = m->sum;
	int64_t pieces[3];
	uint64_t n = m->count;
	int index = rt_pixel_digits(bits, true, pieces);

	for (int i = 0; n; i++, n >>= RT_SUM_BITS)
		rt_add_product(diff.digits + index + i, pieces, 3, -sign * (int64_t)(n % RT_SUM_BASE));
	if (diff.low > index)
		diff.low = index;
	/* The 54-bit midpoint times count takes at most five digits
	 * including the shift within the first digit. */
	if (diff.high < index + 4)
		diff.high = index + 4;
	rt_pixel_sum_carry(&diff);
	return diff.digits[diff.high] ? sign * diff.digits[diff.high] > 0 : (bits & 1);
}

double
rt_coverage_mean(const rt_coverage_moments *m)
{
	int exponent;
	rt_compensated_sum sum = rt_pixel_sum_leading(&m->sum, &exponent);
	double mean = ldexp(sum.value / m->count, exponent);
	int sign = sum.value < 0 ? -1 : 1;
	uint64_t bits;

	if (!isfinite(sum.value) || !sum.value || !m->count)
		return mean;

#if FLT_EVAL_METHOD == 0 || FLT_EVAL_METHOD == 1
	/* Exact operands and a normal result need only one binary64 division. */
	if (!sum.correction && m->count <= (UINT64_C(1) << 53) && fabs(mean) >= DBL_MIN)
		return mean;
#endif

	/* The estimate can miss by a few spacings if both the sum and
	 * count rounded or division was evaluated at excess precision.
	 * Check adjacent midpoints using the integer count. */
	mean = fmin(fabs(mean), DBL_MAX);
	memcpy(&bits, &mean, sizeof(bits));
	while (rt_mean_rounds_up(m, bits, sign))
		bits++;
	while (bits && !rt_mean_rounds_up(m, bits - 1, sign))
		bits--;
	memcpy(&mean, &bits, sizeof(mean));
	return sign * mean;
}

/**
 * Split the exact zero-based position into an index and fractional weights.
 * Rounding the product to double can move a rank across a value boundary.
 * The 53-bit significand times a 64-bit index, including up to 29 alignment
 * bits, fits in five base-2^30 digits.
 */
rt_quantile_rank
rt_coverage_quantile_rank(uint64_t last, double probability)
{
	rt_quantile_rank rank = {0};
	int64_t pieces[3], product[5] = {0};
	uint64_t bits;
	int offset;

	assert(probability >= 0 && probability <= 1);
	memcpy(&bits, &probability, sizeof(bits));
	offset = rt_pixel_digits(bits, false, pieces) - RT_SUM_ONES;
	for (uint32_t i = 0; last; i++, last >>= RT_SUM_BITS)
		rt_add_product(product + i, pieces, 3, last % RT_SUM_BASE);

	for (uint32_t i = 0; i < sizeof(product) / sizeof(product[0]); i++)
	{
		int exponent = (offset + (int)i) * RT_SUM_BITS;

		if (!product[i])
			continue;
		if (exponent >= 0)
			rank.index |= (uint64_t)product[i] << exponent;
		else
			rank.parts[rank.nparts++] = ldexp(product[i], exponent);
	}
	return rank;
}

/**
 * Round the ratio once. If operands or intermediates need rounding,
 * use the exact midpoint comparison for the mean of zeros and ones.
 */
double
rt_coverage_fraction(uint64_t count, uint64_t total)
{
	if (!count)
		return 0;
#if FLT_EVAL_METHOD == 0 || FLT_EVAL_METHOD == 1
	if (total <= (UINT64_C(1) << 53))
		return (double)count / total;
#endif

	rt_coverage_moments m = {.count = total};
	m.sum.low = RT_SUM_ONES;
	m.sum.high = RT_SUM_ONES - 1;
	for (; count; count >>= RT_SUM_BITS)
		m.sum.digits[++m.sum.high] = count % RT_SUM_BASE;
	return rt_coverage_mean(&m);
}

/**
 * Sturges' rule uses the bit length of count - 1. A floating logarithm
 * can round down to an integer just above a large power of two.
 */
uint32_t
rt_histogram_bin_count(uint64_t count)
{
	uint32_t bins = 1;

	if (count < 30)
		return (uint32_t)ceil(sqrt(count));
	for (uint64_t n = count - 1; n; n >>= 1)
		bins++;
	return bins;
}

/* Let T = 2^1024 - 2^970 be the round-to-nearest overflow midpoint.
 * Compare n * (sum(x^2) - divisor * T^2) - sum(x)^2 with zero before
 * rounding. T^2 - DBL_MAX^2 exceeds 2^1994. If any |x| < 2^982, even
 * the uncentered sum of squares is below (n - 1) * T^2. Omitting those
 * squares cannot change this decision and costs less than 2^-80 in
 * relative precision here. All larger pixels are retained exactly.
 *
 * In units of 2^1860, T^2 = 2^188 - 2^135 + 2^80. Nine base-2^30
 * digits hold a sum of squares and twelve hold its product with n. */
static double
rt_coverage_large_stddev(const rt_coverage_moments *m, uint64_t divisor)
{
	const int64_t midpoint[7] = {[2] = 1 << 20, [4] = -(1 << 15), [6] = 1 << 8};
	const int64_t *sum = m->sum.digits + RT_SQUARE_FIRST;
	int64_t diff[9], numerator[12] = {0};
	uint64_t d = divisor, n = m->count;
	double excess = 0;
	double deviation;

	memcpy(diff, m->squares, sizeof(diff));
	for (int i = 0; d; i++, d >>= RT_SUM_BITS)
		rt_add_product(diff + i, midpoint, 7, -(int64_t)(d % RT_SUM_BASE));
	for (int i = 0; n; i++, n >>= RT_SUM_BITS)
		rt_add_product(numerator + i, diff, 9, n % RT_SUM_BASE);
	for (int i = 0; i < 6; i++)
		rt_add_product(numerator + i, sum, 6, -sum[i]);

	for (int i = 11; i >= 0; i--)
		excess = excess * RT_SUM_BASE + numerator[i];
	if (excess >= 0)
		return INFINITY;

	/* Express the finite variance relative to 2^2048. */
	excess = ldexp(excess, -188) / m->count / divisor - 0x1p-53;
	deviation = sqrt(1 + excess);
	deviation += (fma(-deviation, deviation, 1) + excess) / (2 * deviation);
	return deviation >= 1 ? DBL_MAX : ldexp(deviation, 1024);
}

double
rt_coverage_stddev(const rt_coverage_moments *m, bool sampled)
{
	uint64_t divisor;
	double m2, deviation;

	if (!m->count || (sampled && m->count == 1))
		return -1;
	/* A nonfinite pixel makes the variance undefined for multiple
	 * observations. A finite sum overflowing double is a different case. */
	if (m->count > 1 && !isfinite(m->sum.nonfinite))
		return NAN;
	divisor = sampled ? m->count - 1 : m->count;
	m2 = m->m2.value + m->m2.correction;
	/* A subnormal variance can lose precision even when its root is normal. */
	if (m2 > 0 && m2 < DBL_MIN * divisor)
		return (sqrt(m2) / sqrt(divisor)) * m->unit;
	deviation = sqrt(m2 / divisor);
	if (m->unit > 1 && deviation >= 0x1p383 && isfinite(deviation))
		return rt_coverage_large_stddev(m, divisor);
	return deviation * m->unit;
}

/* Scan a single band for ST_SummaryStatsAgg. The immutable scalar functions
 * above must retain their arithmetic for indexes and generated columns. */
static void
rt_band_coverage_moments_impl(rt_band band,
			      bool exclude_nodata_value,
			      double sample,
			      const rt_band_selection *mask,
			      rt_coverage_moments *m)
{
	const uint8_t *pixels = NULL;
	uint32_t xmin = 0, xmax = band->width, ymin = 0, per_column = band->height;
	uint32_t interval = 0;

	memset(m, 0, sizeof(*m));
	if (!band->width || !band->height)
	{
		rtwarn("Band is empty as width and/or height is 0");
		return;
	}
	exclude_nodata_value = exclude_nodata_value && rt_band_get_hasnodata_flag(band);
	if (exclude_nodata_value && rt_band_get_isnodata_flag(band))
	{
		rtwarn("All pixels of band have the NODATA value");
		return;
	}

	/* Match rt_band_get_summary_stats: one random row per interval in
	 * each column. Rounding can move the last interval past the band. */
	m->sampled = !FLT_EQ(sample, 0.0) && !FLT_EQ(sample, 1.0);
	if (m->sampled)
	{
		uint32_t size = round((double)band->width * band->height * sample);
		per_column = size / band->width;
		if (!per_column)
			per_column = 1;
		interval = band->height / per_column;
		srand(time(NULL));
	}

	if (mask)
		rt_stats_bounds(band, mask, &xmin, &xmax, &ymin, &per_column);

	if (!band->offline && !band->isnodata && (band->pixtype == PT_8BUI || band->pixtype == PT_64BF))
		pixels = rt_band_get_data(band);

	m->sum.low = m->sum.high = RT_SUM_ONES;
	for (uint32_t x = xmin; x < xmax; x++)
	{
		for (uint32_t i = ymin; i < per_column; i++)
		{
			uint32_t y = interval ? i * interval + rand() % interval : i;
			double value;
			bool isnodata;

			if (y >= band->height)
				break;
			if (mask)
			{
				if (!rt_stats_mask_pixel(mask, x, y, &isnodata))
				{
					memset(m, 0, sizeof(*m));
					rterror("Cannot read statistics mask");
					return;
				}
				if (isnodata)
					continue;
			}
			if (pixels)
			{
				size_t index = (size_t)y * band->width + x;
				if (band->pixtype == PT_8BUI)
					value = pixels[index];
				else
					memcpy(&value, pixels + index * sizeof(value), sizeof(value));
				if (exclude_nodata_value && rt_band_clamped_value_is_nodata(band, value))
					continue;
			}
			else if (!rt_band_get_pixel(band, x, y, &value, &isnodata) ||
				 (exclude_nodata_value && isnodata))
				continue;

			rt_coverage_extrema(m, value, value);
			if (band->pixtype <= PT_16BUI)
				m->sum.digits[RT_SUM_ONES] += (int64_t)value;
			else
				rt_pixel_sum_add(m, value);
			rt_coverage_add_pixel(m, value);
		}
	}
	rt_pixel_sum_carry(&m->sum);
	if (m->sampled && !m->count)
		rtwarn("All sampled pixels of band have the NODATA value");
}

void
rt_band_get_coverage_moments(rt_band band, bool exclude_nodata_value, double sample, rt_coverage_moments *m)
{ rt_band_coverage_moments_impl(band, exclude_nodata_value, sample, NULL, m); }

void
rt_band_get_masked_coverage_moments(rt_band band,
				    bool exclude_nodata_value,
				    const rt_band_selection *mask,
				    rt_coverage_moments *m)
{ rt_band_coverage_moments_impl(band, exclude_nodata_value, 1, mask, m); }

/******************************************************************************
* rt_band_get_histogram()
******************************************************************************/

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
rt_histogram
rt_band_get_histogram(
	rt_bandstats stats,
	uint32_t bin_count, double *bin_width, uint32_t bin_width_count,
	int right, double min, double max,
	uint32_t *rtn_count
) {
	rt_histogram bins = NULL;
	int init_width = 0;
	uint32_t i;
	uint32_t j;
	double tmp;
	double value;
	int sum = 0;
	double qmin;
	double qmax;

#if POSTGIS_DEBUG_LEVEL > 0
	clock_t start, stop;
	double elapsed = 0;
#endif

	RASTER_DEBUG(3, "starting");
#if POSTGIS_DEBUG_LEVEL > 0
	start = clock();
#endif

	assert(NULL != stats);
	assert(NULL != rtn_count);

	if (stats->count < 1 || NULL == stats->values) {
		rterror("rt_util_get_histogram: rt_bandstats object has no value");
		return NULL;
	}

	/* bin width must be positive numbers and not zero */
	if (NULL != bin_width && bin_width_count > 0) {
		for (i = 0; i < bin_width_count; i++) {
			if (bin_width[i] < 0 || FLT_EQ(bin_width[i], 0.0)) {
				rterror("rt_util_get_histogram: bin_width element is less than or equal to zero");
				return NULL;
			}
		}
	}

	/* ignore min and max parameters */
	if (FLT_EQ(max, min)) {
		qmin = stats->min;
		qmax = stats->max;
	}
	else {
		qmin = min;
		qmax = max;
		if (qmin > qmax) {
			qmin = max;
			qmax = min;
		}
	}

	/* # of bins not provided */
	if (bin_count <= 0) {
		bin_count = rt_histogram_bin_count(stats->count);

		/* bin_width_count provided and bin_width has value */
		if (bin_width_count > 0 && NULL != bin_width) {
			/* user has defined something specific */
			if (bin_width_count > bin_count)
				bin_count = bin_width_count;
			else if (bin_width_count > 1) {
				tmp = 0;
				for (i = 0; i < bin_width_count; i++) tmp += bin_width[i];
				bin_count = ceil((qmax - qmin) / tmp) * bin_width_count;
			}
			else
				bin_count = ceil((qmax - qmin) / bin_width[0]);
		}
		/* set bin width count to zero so that one can be calculated */
		else {
			bin_width_count = 0;
		}
	}

	/* min and max the same */
	if (FLT_EQ(qmax, qmin)) bin_count = 1;

	RASTER_DEBUGF(3, "bin_count = %d", bin_count);

	/* bin count = 1, all values are in one bin */
	if (bin_count < 2) {
		bins = rtalloc(sizeof(struct rt_histogram_t));
		if (NULL == bins) {
			rterror("rt_util_get_histogram: Could not allocate memory for histogram");
			return NULL;
		}

		bins->count = stats->count;
		bins->percent = 1.0;
		bins->min = qmin;
		bins->max = qmax;
		bins->inc_min = bins->inc_max = 1;

		*rtn_count = bin_count;
		return bins;
	}

	/* establish bin width */
	if (bin_width_count == 0) {
		bin_width_count = 1;

		/* bin_width unallocated */
		if (NULL == bin_width) {
			bin_width = rtalloc(sizeof(double));
			if (NULL == bin_width) {
				rterror("rt_util_get_histogram: Could not allocate memory for bin widths");
				return NULL;
			}
			init_width = 1;
		}

		bin_width[0] = (qmax - qmin) / bin_count;
	}

	/* initialize bins */
	bins = rtalloc(bin_count * sizeof(struct rt_histogram_t));
	if (NULL == bins) {
		rterror("rt_util_get_histogram: Could not allocate memory for histogram");
		if (init_width) rtdealloc(bin_width);
		return NULL;
	}
	if (!right)
		tmp = qmin;
	else
		tmp = qmax;
	for (i = 0; i < bin_count;) {
		for (j = 0; j < bin_width_count && i < bin_count; j++)
		{
			bins[i].count = 0;
			bins->percent = -1;

			if (!right) {
				bins[i].min = tmp;
				tmp += bin_width[j];
				bins[i].max = tmp;

				bins[i].inc_min = 1;
				bins[i].inc_max = 0;
			}
			else {
				bins[i].max = tmp;
				tmp -= bin_width[j];
				bins[i].min = tmp;

				bins[i].inc_min = 0;
				bins[i].inc_max = 1;
			}

			i++;
		}
	}
	if (!right) {
		bins[bin_count - 1].inc_max = 1;

		/* align last bin to the max value */
		if (bins[bin_count - 1].max < qmax)
			bins[bin_count - 1].max = qmax;
	}
	else {
		bins[bin_count - 1].inc_min = 1;

		/* align first bin to the min value */
		if (bins[bin_count - 1].min > qmin)
			bins[bin_count - 1].min = qmin;
	}

	/* process the values */
	for (i = 0; i < stats->count; i++) {
		value = stats->values[i];

		/* default, [a, b) */
		if (!right) {
			for (j = 0; j < bin_count; j++) {
				if (
					(!bins[j].inc_max && value < bins[j].max) || (
						bins[j].inc_max && (
							(value < bins[j].max) ||
							FLT_EQ(value, bins[j].max)
						)
					)
				) {
					bins[j].count++;
					sum++;
					break;
				}
			}
		}
		/* (a, b] */
		else {
			for (j = 0; j < bin_count; j++) {
				if (
					(!bins[j].inc_min && value > bins[j].min) || (
						bins[j].inc_min && (
							(value > bins[j].min) ||
							FLT_EQ(value, bins[j].min)
						)
					)
				) {
					bins[j].count++;
					sum++;
					break;
				}
			}
		}
	}

	for (i = 0; i < bin_count; i++) {
		bins[i].percent = ((double) bins[i].count) / sum;
	}

#if POSTGIS_DEBUG_LEVEL > 0
	stop = clock();
	elapsed = ((double) (stop - start)) / CLOCKS_PER_SEC;
	RASTER_DEBUGF(3, "elapsed time = %0.4f", elapsed);

	for (j = 0; j < bin_count; j++) {
		RASTER_DEBUGF(5, "(min, max, inc_min, inc_max, count, sum, percent) = (%f, %f, %d, %d, %d, %d, %f)",
			bins[j].min, bins[j].max, bins[j].inc_min, bins[j].inc_max, bins[j].count, sum, bins[j].percent);
	}
#endif

	if (init_width) rtdealloc(bin_width);
	*rtn_count = bin_count;
	RASTER_DEBUG(3, "done");
	return bins;
}

/******************************************************************************
* rt_band_get_quantiles()
******************************************************************************/

static int
quantiles_are_valid(const double *quantiles, uint32_t count)
{
	/* An inclusive range check also rejects NaN. */
	for (uint32_t i = 0; i < count; i++)
	{
		if (!(quantiles[i] >= 0.0 && quantiles[i] <= 1.0))
		{
			rterror("Quantile value not between 0 and 1");
			return 0;
		}
	}
	return 1;
}

/**
 * Compute the default set of or requested quantiles for a set of data
 * the quantile formula used is same as Excel and R default method
 *
 * @param stats : a populated stats struct for processing
 * @param quantiles : the quantiles to be computed
 * @param quantiles_count : the number of quantiles to be computed
 * @param rtn_count : set to the number of quantiles being returned
 *
 * @return the default set of or requested quantiles for a band or NULL
 */
rt_quantile
rt_band_get_quantiles(
	rt_bandstats stats,
	double *quantiles, int quantiles_count,
	uint32_t *rtn_count
) {
	rt_quantile rtn;
	int init_quantiles = 0;
	int i = 0;
	double h;
	int hl;

#if POSTGIS_DEBUG_LEVEL > 0
	clock_t start, stop;
	double elapsed = 0;
#endif

	RASTER_DEBUG(3, "starting");
#if POSTGIS_DEBUG_LEVEL > 0
	start = clock();
#endif

	assert(NULL != stats);
	assert(NULL != rtn_count);

	if (stats->count < 1 || NULL == stats->values) {
		rterror("rt_band_get_quantiles: rt_bandstats object has no value");
		return NULL;
	}

	/* quantiles not provided */
	if (NULL == quantiles) {
		/* quantile count not specified, default to quartiles */
		if (quantiles_count < 2)
			quantiles_count = 5;

		quantiles = rtalloc(sizeof(double) * quantiles_count);
		init_quantiles = 1;
		if (NULL == quantiles) {
			rterror("rt_band_get_quantiles: Could not allocate memory for quantile input");
			return NULL;
		}

		quantiles_count--;
		for (i = 0; i <= quantiles_count; i++)
			quantiles[i] = ((double) i) / quantiles_count;
		quantiles_count++;
	}
	else if (quantiles_count > 0 && !quantiles_are_valid(quantiles, quantiles_count))
		return NULL;

	qsort(quantiles, quantiles_count, sizeof(*quantiles), compare_quantile_values);

	/* initialize rt_quantile */
	rtn = rtalloc(sizeof(struct rt_quantile_t) * quantiles_count);
	if (NULL == rtn) {
		rterror("rt_band_get_quantiles: Could not allocate memory for quantile output");
		if (init_quantiles) rtdealloc(quantiles);
		return NULL;
	}

	/* sort values */
	if (!stats->sorted) {
		qsort(stats->values, stats->count, sizeof(*stats->values), compare_quantile_values);
		stats->sorted = 1;
	}

	/*
		make quantiles

		formula is that used in R (method 7) and Excel from
			http://en.wikipedia.org/wiki/Quantile
	*/
	for (i = 0; i < quantiles_count; i++) {
		rtn[i].quantile = quantiles[i];

		h = ((stats->count - 1.) * quantiles[i]) + 1.;
		hl = floor(h);

		/* h greater than hl, do full equation */
		if (h > hl)
			rtn[i].value = stats->values[hl - 1] + ((h - hl) * (stats->values[hl] - stats->values[hl - 1]));
		/* shortcut as second part of equation is zero */
		else
			rtn[i].value = stats->values[hl - 1];
	}

#if POSTGIS_DEBUG_LEVEL > 0
	stop = clock();
	elapsed = ((double) (stop - start)) / CLOCKS_PER_SEC;
	RASTER_DEBUGF(3, "elapsed time = %0.4f", elapsed);
#endif

	*rtn_count = quantiles_count;
	if (init_quantiles) rtdealloc(quantiles);
	RASTER_DEBUG(3, "done");
	return rtn;
}

/******************************************************************************
* rt_band_get_quantiles_stream()
******************************************************************************/

static struct quantile_llist_element *quantile_llist_search(
	struct quantile_llist_element *element,
	double needle
) {
	if (NULL == element)
		return NULL;
	else if (FLT_NEQ(needle, element->value)) {
		if (NULL != element->next)
			return quantile_llist_search(element->next, needle);
		else
			return NULL;
	}
	else
		return element;
}

static struct quantile_llist_element *quantile_llist_insert(
	struct quantile_llist_element *element,
	double value,
	uint32_t *idx
) {
	struct quantile_llist_element *qle = NULL;

	if (NULL == element) {
		qle = rtalloc(sizeof(struct quantile_llist_element));
		RASTER_DEBUGF(4, "qle @ %p is only element in list", qle);
		if (NULL == qle) return NULL;

		qle->value = value;
		qle->count = 1;

		qle->prev = NULL;
		qle->next = NULL;

		if (NULL != idx) *idx = 0;
		return qle;
	}
	else if (value > element->value) {
		if (NULL != idx) *idx += 1;
		if (NULL != element->next)
			return quantile_llist_insert(element->next, value, idx);
		/* insert as last element in list */
		else {
			qle = rtalloc(sizeof(struct quantile_llist_element));
			RASTER_DEBUGF(4, "insert qle @ %p as last element", qle);
			if (NULL == qle) return NULL;

			qle->value = value;
			qle->count = 1;

			qle->prev = element;
			qle->next = NULL;
			element->next = qle;

			return qle;
		}
	}
	/* insert before current element */
	else {
		qle = rtalloc(sizeof(struct quantile_llist_element));
		RASTER_DEBUGF(4, "insert qle @ %p before current element", qle);
		if (NULL == qle) return NULL;

		qle->value = value;
		qle->count = 1;

		if (NULL != element->prev) element->prev->next = qle;
		qle->next = element;
		qle->prev = element->prev;
		element->prev = qle;

		return qle;
	}
}

static int quantile_llist_delete(struct quantile_llist_element *element) {
	if (NULL == element) return 0;

	/* beginning of list */
	if (NULL == element->prev && NULL != element->next) {
		element->next->prev = NULL;
	}
	/* end of list */
	else if (NULL != element->prev && NULL == element->next) {
		element->prev->next = NULL;
	}
	/* within list */
	else if (NULL != element->prev && NULL != element->next) {
		element->prev->next = element->next;
		element->next->prev = element->prev;
	}

	RASTER_DEBUGF(4, "qle @ %p destroyed", element);
	rtdealloc(element);

	return 1;
}

int quantile_llist_destroy(struct quantile_llist **list, uint32_t list_count) {
	struct quantile_llist_element *element = NULL;
	uint32_t i;

	if (NULL == *list) return 0;

	for (i = 0; i < list_count; i++) {
		element = (*list)[i].head;
		while (NULL != element->next) {
			quantile_llist_delete(element->next);
		}
		quantile_llist_delete(element);

		rtdealloc((*list)[i].index);
	}

	rtdealloc(*list);
	return 1;
}

static void quantile_llist_index_update(struct quantile_llist *qll, struct quantile_llist_element *qle, uint32_t idx) {
	uint32_t anchor = (uint32_t) floor(idx / 100);

	if (qll->tail == qle) return;

	if (
		(anchor != 0) && (
			NULL == qll->index[anchor].element ||
			idx <= qll->index[anchor].index
		)
	) {
		qll->index[anchor].index = idx;
		qll->index[anchor].element = qle;
	}

	if (anchor != 0 && NULL == qll->index[0].element) {
		qll->index[0].index = 0;
		qll->index[0].element = qll->head;
	}
}

static void quantile_llist_index_delete(struct quantile_llist *qll, struct quantile_llist_element *qle) {
	uint32_t i = 0;

	for (i = 0; i < qll->index_max; i++) {
		if (
			NULL == qll->index[i].element ||
			(qll->index[i].element) != qle
		) {
			continue;
		}

		RASTER_DEBUGF(5, "deleting index: %d => %f", i, qle->value);
		qll->index[i].index = UINT32_MAX;
		qll->index[i].element = NULL;
	}
}

static struct quantile_llist_element *quantile_llist_index_search(
	struct quantile_llist *qll,
	double value,
	uint32_t *index
) {
	uint32_t i = 0, j = 0;
	RASTER_DEBUGF(5, "searching index for value %f", value);

	for (i = 0; i < qll->index_max; i++) {
		if (NULL == qll->index[i].element) {
			if (i < 1) break;
			continue;
		}
		if (value > (qll->index[i]).element->value) continue;

		if (FLT_EQ(value, qll->index[i].element->value)) {
			RASTER_DEBUGF(5, "using index value at %d = %f", i, qll->index[i].element->value);
			*index = i * 100;
			return qll->index[i].element;
		}
		else if (i > 0) {
			for (j = 1; j < i; j++) {
				if (NULL != qll->index[i - j].element) {
					RASTER_DEBUGF(5, "using index value at %d = %f", i - j, qll->index[i - j].element->value);
					*index = (i - j) * 100;
					return qll->index[i - j].element;
				}
			}
		}
	}

	*index = 0;
	return qll->head;
}

static void quantile_llist_index_reset(struct quantile_llist *qll) {
	uint32_t i = 0;

	RASTER_DEBUG(5, "resetting index");
	for (i = 0; i < qll->index_max; i++) {
		qll->index[i].index = UINT32_MAX;
		qll->index[i].element = NULL;
	}
}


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
rt_quantile
rt_band_get_quantiles_stream(
	rt_band band,
	int exclude_nodata_value, double sample,
	uint64_t cov_count,
	struct quantile_llist **qlls, uint32_t *qlls_count,
	double *quantiles, uint32_t quantiles_count,
	uint32_t *rtn_count
) {
	rt_quantile rtn = NULL;
	int init_quantiles = 0;

	struct quantile_llist *qll = NULL;
	struct quantile_llist_element *qle = NULL;
	struct quantile_llist_element *qls = NULL;
	const uint32_t MAX_VALUES = 750;

	uint8_t *data = NULL;
	double value;
	bool isnodata = false;

	uint32_t a = 0;
	uint32_t i = 0;
	uint32_t j = 0;
	uint32_t k = 0;
	uint32_t x = 0;
	int64_t y = 0;
	uint32_t z = 0;
	uint32_t idx = 0;
	uint32_t offset = 0;
	uint32_t diff = 0;
	uint8_t exists = 0;

	uint32_t do_sample = 0;
	uint32_t sample_size = 0;
	uint32_t sample_per = 0;
	uint32_t sample_int = 0;
	bool success;

	RASTER_DEBUG(3, "starting");

	assert(NULL != band);
	assert(cov_count > 1);
	assert(NULL != rtn_count);
	RASTER_DEBUGF(3, "cov_count = %llu", cov_count);

	data = rt_band_get_data(band);
	if (data == NULL) {
		rterror("rt_band_get_summary_stats: Cannot get band data");
		return NULL;
	}

	if (!rt_band_get_hasnodata_flag(band))
		exclude_nodata_value = 0;
	RASTER_DEBUGF(3, "exclude_nodata_value = %d", exclude_nodata_value);

	/* quantile_llist not provided */
	if (NULL == *qlls) {
		/* quantiles not provided */
		if (NULL == quantiles) {
			/* quantile count not specified, default to quartiles */
			if (quantiles_count < 2)
				quantiles_count = 5;

			quantiles = rtalloc(sizeof(double) * quantiles_count);
			init_quantiles = 1;
			if (NULL == quantiles) {
				rterror("rt_band_get_quantiles_stream: Could not allocate memory for quantile input");
				return NULL;
			}

			quantiles_count--;
			for (i = 0; i <= quantiles_count; i++)
				quantiles[i] = ((double) i) / quantiles_count;
			quantiles_count++;
		}
		else if (!quantiles_are_valid(quantiles, quantiles_count))
			return NULL;

		qsort(quantiles, quantiles_count, sizeof(*quantiles), compare_quantile_values);

		/* initialize linked-list set */
		*qlls_count = quantiles_count * 2;
		RASTER_DEBUGF(4, "qlls_count = %d", *qlls_count);
		*qlls = rtalloc(sizeof(struct quantile_llist) * *qlls_count);
		if (NULL == *qlls) {
			rterror("rt_band_get_quantiles_stream: Could not allocate memory for quantile output");
			if (init_quantiles) rtdealloc(quantiles);
			return NULL;
		}

		j = (uint32_t) floor(MAX_VALUES / 100.) + 1;
		for (i = 0; i < *qlls_count; i++) {
			qll = &((*qlls)[i]);
			qll->quantile = quantiles[(i * quantiles_count) / *qlls_count];
			qll->count = 0;
			qll->sum1 = 0;
			qll->sum2 = 0;
			qll->head = NULL;
			qll->tail = NULL;

			/* initialize index */
			qll->index = rtalloc(sizeof(struct quantile_llist_index) * j);
			if (NULL == qll->index) {
				rterror("rt_band_get_quantiles_stream: Could not allocate memory for quantile output");
				if (init_quantiles) rtdealloc(quantiles);
				return NULL;
			}
			qll->index_max = j;
			quantile_llist_index_reset(qll);

			/* AL-GEQ */
			if (!(i % 2)) {
				qll->algeq = 1;
				qll->tau = (uint64_t) ROUND(cov_count - (cov_count * qll->quantile), 0);
				if (qll->tau < 1) qll->tau = 1;
			}
			/* AL-GT */
			else {
				qll->algeq = 0;
				qll->tau = cov_count - (*qlls)[i - 1].tau + 1;
			}

			RASTER_DEBUGF(4, "qll init: (algeq, quantile, count, tau, sum1, sum2) = (%d, %f, %d, %llu, %llu, %llu)",
				qll->algeq, qll->quantile, qll->count, qll->tau, qll->sum1, qll->sum2);
			RASTER_DEBUGF(4, "qll init: (head, tail) = (%p, %p)", qll->head, qll->tail);
		}

		if (init_quantiles) rtdealloc(quantiles);
	}

	/* clamp percentage */
	if (
		(sample < 0 || FLT_EQ(sample, 0.0)) ||
		(sample > 1 || FLT_EQ(sample, 1.0))
	) {
		do_sample = 0;
		sample = 1;
	}
	else
		do_sample = 1;
	RASTER_DEBUGF(3, "do_sample = %d", do_sample);

	/* sample all pixels */
	if (!do_sample) {
		sample_size = band->width * band->height;
		sample_per = band->height;
	}
	/*
	 randomly sample a percentage of available pixels
	 sampling method is known as
	 	"systematic random sample without replacement"
	*/
	else {
		sample_size = round((band->width * band->height) * sample);
		sample_per = round(sample_size / band->width);
		sample_int = round(band->height / sample_per);
		srand(time(NULL));
	}
	RASTER_DEBUGF(3, "sampling %d of %d available pixels w/ %d per set"
		, sample_size, (band->width * band->height), sample_per);

	for (x = 0, j = 0, k = 0; x < band->width; x++) {
		y = -1;
		diff = 0;

		/* exclude_nodata_value = TRUE and band is NODATA */
		if (exclude_nodata_value && rt_band_get_isnodata_flag(band)) {
			RASTER_DEBUG(3, "Skipping quantile calculation as band is NODATA");
			break;
		}

		for (i = 0, z = 0; i < sample_per; i++) {
			if (do_sample != 1)
				y = i;
			else {
				offset = (rand() % sample_int) + 1;
				y += diff + offset;
				diff = sample_int - offset;
			}
			RASTER_DEBUGF(5, "(x, y, z) = (%u, %lld, %u)", x, y, z);
			if (y >= band->height || z > sample_per) break;

			success = rt_band_get_pixel(band, x, y, &value, &isnodata);

			j++;
			if ((success) && (!exclude_nodata_value || (exclude_nodata_value && !isnodata)))
			{

				/* process each quantile */
				for (a = 0; a < *qlls_count; a++) {
					qll = &((*qlls)[a]);
					qls = NULL;
					RASTER_DEBUGF(4, "%d of %d (%f)", a + 1, *qlls_count, qll->quantile);
					RASTER_DEBUGF(5, "qll before: (algeq, quantile, count, tau, sum1, sum2) = (%d, %f, %d, %lld, %lld, %lld)",
						qll->algeq, qll->quantile, qll->count, qll->tau, qll->sum1, qll->sum2);
					RASTER_DEBUGF(5, "qll before: (head, tail) = (%p, %p)", qll->head, qll->tail);

					/* OPTIMIZATION: shortcuts for quantiles of zero or one */
					if (FLT_EQ(qll->quantile, 0.)) {
						if (NULL != qll->head) {
							if (value < qll->head->value)
								qll->head->value = value;
						}
						else {
							qle = quantile_llist_insert(qll->head, value, NULL);
							qll->head = qle;
							qll->tail = qle;
							qll->count = 1;
						}

						RASTER_DEBUGF(4, "quantile shortcut for %f\n\n", qll->quantile);
						continue;
					}
					else if (FLT_EQ(qll->quantile, 1.)) {
						if (NULL != qll->head) {
							if (value > qll->head->value)
								qll->head->value = value;
						}
						else {
							qle = quantile_llist_insert(qll->head, value, NULL);
							qll->head = qle;
							qll->tail = qle;
							qll->count = 1;
						}

						RASTER_DEBUGF(4, "quantile shortcut for %f\n\n", qll->quantile);
						continue;
					}

					/* value exists in list */
					/* OPTIMIZATION: check to see if value exceeds last value */
					if (NULL != qll->tail && value > qll->tail->value)
						qle = NULL;
					/* OPTIMIZATION: check to see if value equals last value */
					else if (NULL != qll->tail && FLT_EQ(value, qll->tail->value))
						qle = qll->tail;
					/* OPTIMIZATION: use index if possible */
					else {
						qls = quantile_llist_index_search(qll, value, &idx);
						qle = quantile_llist_search(qls, value);
					}

					/* value found */
					if (NULL != qle) {
						RASTER_DEBUGF(4, "%f found in list", value);
						RASTER_DEBUGF(5, "qle before: (value, count) = (%f, %d)", qle->value, qle->count);

						qle->count++;
						qll->sum1++;

						if (qll->algeq)
							qll->sum2 = qll->sum1 - qll->head->count;
						else
							qll->sum2 = qll->sum1 - qll->tail->count;

						RASTER_DEBUGF(4, "qle after: (value, count) = (%f, %d)", qle->value, qle->count);
					}
					/* can still add element */
					else if (qll->count < MAX_VALUES) {
						RASTER_DEBUGF(4, "Adding %f to list", value);

						/* insert */
						/* OPTIMIZATION: check to see if value exceeds last value */
						if (NULL != qll->tail && (value > qll->tail->value || FLT_EQ(value, qll->tail->value))) {
							idx = qll->count;
							qle = quantile_llist_insert(qll->tail, value, &idx);
						}
						/* OPTIMIZATION: use index if possible */
						else
							qle = quantile_llist_insert(qls, value, &idx);
						if (NULL == qle) return NULL;
						RASTER_DEBUGF(5, "value added at index: %d => %f", idx, value);
						qll->count++;
						qll->sum1++;

						/* first element */
						if (NULL == qle->prev)
							qll->head = qle;
						/* last element */
						if (NULL == qle->next)
							qll->tail = qle;

						if (qll->algeq)
							qll->sum2 = qll->sum1 - qll->head->count;
						else
							qll->sum2 = qll->sum1 - qll->tail->count;

						/* index is only needed if there are at least 100 values */
						quantile_llist_index_update(qll, qle, idx);

						RASTER_DEBUGF(5, "qle, prev, next, head, tail = %p, %p, %p, %p, %p", qle, qle->prev, qle->next, qll->head, qll->tail);
					}
					/* AL-GEQ */
					else if (qll->algeq) {
						RASTER_DEBUGF(4, "value, head->value = %f, %f", value, qll->head->value);

						if (value < qll->head->value) {
							/* ignore value if test isn't true */
							if (qll->sum1 >= qll->tau) {
								RASTER_DEBUGF(4, "skipping %f", value);
							}
							else {

								/* delete last element */
								RASTER_DEBUGF(4, "deleting %f from list", qll->tail->value);
								qle = qll->tail->prev;
								RASTER_DEBUGF(5, "to-be tail is %f with count %d", qle->value, qle->count);
								qle->count += qll->tail->count;
								quantile_llist_index_delete(qll, qll->tail);
								quantile_llist_delete(qll->tail);
								qll->tail = qle;
								qll->count--;
								RASTER_DEBUGF(5, "tail is %f with count %d", qll->tail->value, qll->tail->count);

								/* insert value */
								RASTER_DEBUGF(4, "adding %f to list", value);
								/* OPTIMIZATION: check to see if value exceeds last value */
								if (NULL != qll->tail && (value > qll->tail->value || FLT_EQ(value, qll->tail->value))) {
									idx = qll->count;
									qle = quantile_llist_insert(qll->tail, value, &idx);
								}
								/* OPTIMIZATION: use index if possible */
								else {
									qls = quantile_llist_index_search(qll, value, &idx);
									qle = quantile_llist_insert(qls, value, &idx);
								}
								if (NULL == qle) return NULL;
								RASTER_DEBUGF(5, "value added at index: %d => %f", idx, value);
								qll->count++;
								qll->sum1++;

								/* first element */
								if (NULL == qle->prev)
									qll->head = qle;
								/* last element */
								if (NULL == qle->next)
									qll->tail = qle;

								qll->sum2 = qll->sum1 - qll->head->count;

								quantile_llist_index_update(qll, qle, idx);

								RASTER_DEBUGF(5, "qle, head, tail = %p, %p, %p", qle, qll->head, qll->tail);

							}
						}
						else {
							qle = qll->tail;
							while (NULL != qle) {
								if (qle->value < value) {
									qle->count++;
									qll->sum1++;
									qll->sum2 = qll->sum1 - qll->head->count;
									RASTER_DEBUGF(4, "incremented count of %f by 1 to %d", qle->value, qle->count);
									break;
								}

								qle = qle->prev;
							}
						}
					}
					/* AL-GT */
					else {
						RASTER_DEBUGF(4, "value, tail->value = %f, %f", value, qll->tail->value);

						if (value > qll->tail->value) {
							/* ignore value if test isn't true */
							if (qll->sum1 >= qll->tau) {
								RASTER_DEBUGF(4, "skipping %f", value);
							}
							else {

								/* delete last element */
								RASTER_DEBUGF(4, "deleting %f from list", qll->head->value);
								qle = qll->head->next;
								RASTER_DEBUGF(5, "to-be tail is %f with count %d", qle->value, qle->count);
								qle->count += qll->head->count;
								quantile_llist_index_delete(qll, qll->head);
								quantile_llist_delete(qll->head);
								qll->head = qle;
								qll->count--;
								quantile_llist_index_update(qll, NULL, 0);
								RASTER_DEBUGF(5, "tail is %f with count %d", qll->head->value, qll->head->count);

								/* insert value */
								RASTER_DEBUGF(4, "adding %f to list", value);
								/* OPTIMIZATION: check to see if value exceeds last value */
								if (NULL != qll->tail && (value > qll->tail->value || FLT_EQ(value, qll->tail->value))) {
									idx = qll->count;
									qle = quantile_llist_insert(qll->tail, value, &idx);
								}
								/* OPTIMIZATION: use index if possible */
								else {
									qls = quantile_llist_index_search(qll, value, &idx);
									qle = quantile_llist_insert(qls, value, &idx);
								}
								if (NULL == qle) return NULL;
								RASTER_DEBUGF(5, "value added at index: %d => %f", idx, value);
								qll->count++;
								qll->sum1++;

								/* first element */
								if (NULL == qle->prev)
									qll->head = qle;
								/* last element */
								if (NULL == qle->next)
									qll->tail = qle;

								qll->sum2 = qll->sum1 - qll->tail->count;

								quantile_llist_index_update(qll, qle, idx);

								RASTER_DEBUGF(5, "qle, head, tail = %p, %p, %p", qle, qll->head, qll->tail);

							}
						}
						else {
							qle = qll->head;
							while (NULL != qle) {
								if (qle->value > value) {
									qle->count++;
									qll->sum1++;
									qll->sum2 = qll->sum1 - qll->tail->count;
									RASTER_DEBUGF(4, "incremented count of %f by 1 to %d", qle->value, qle->count);
									break;
								}

								qle = qle->next;
							}
						}
					}

					RASTER_DEBUGF(5, "sum2, tau = %lld, %lld", qll->sum2, qll->tau);
					if (qll->sum2 >= qll->tau) {
						/* AL-GEQ */
						if (qll->algeq) {
							RASTER_DEBUGF(4, "deleting first element %f from list", qll->head->value);

							if (NULL != qll->head->next) {
								qle = qll->head->next;
								qll->sum1 -= qll->head->count;
								qll->sum2 = qll->sum1 - qle->count;
								quantile_llist_index_delete(qll, qll->head);
								quantile_llist_delete(qll->head);
								qll->head = qle;
								qll->count--;

								quantile_llist_index_update(qll, NULL, 0);
							}
							else {
								quantile_llist_delete(qll->head);
								qll->head = NULL;
								qll->tail = NULL;
								qll->sum1 = 0;
								qll->sum2 = 0;
								qll->count = 0;

								quantile_llist_index_reset(qll);
							}
						}
						/* AL-GT */
						else {
							RASTER_DEBUGF(4, "deleting first element %f from list", qll->tail->value);

							if (NULL != qll->tail->prev) {
								qle = qll->tail->prev;
								qll->sum1 -= qll->tail->count;
								qll->sum2 = qll->sum1 - qle->count;
								quantile_llist_index_delete(qll, qll->tail);
								quantile_llist_delete(qll->tail);
								qll->tail = qle;
								qll->count--;
							}
							else {
								quantile_llist_delete(qll->tail);
								qll->head = NULL;
								qll->tail = NULL;
								qll->sum1 = 0;
								qll->sum2 = 0;
								qll->count = 0;

								quantile_llist_index_reset(qll);
							}
						}
					}

					RASTER_DEBUGF(5, "qll after: (algeq, quantile, count, tau, sum1, sum2) = (%d, %f, %d, %lld, %lld, %lld)",
						qll->algeq, qll->quantile, qll->count, qll->tau, qll->sum1, qll->sum2);
					RASTER_DEBUGF(5, "qll after: (head, tail) = (%p, %p)\n\n", qll->head, qll->tail);
				}
			}
			else {
				RASTER_DEBUGF(5, "skipping value at (x, y) = (%u, %lld)", x, y);
			}

			z++;
		}
	}

	/* process quantiles */
	*rtn_count = *qlls_count / 2;
	rtn = rtalloc(sizeof(struct rt_quantile_t) * *rtn_count);
	if (NULL == rtn) return NULL;

	RASTER_DEBUGF(3, "returning %d quantiles", *rtn_count);
	for (i = 0, k = 0; i < *qlls_count; i++) {
		qll = &((*qlls)[i]);

		exists = 0;
		for (x = 0; x < k; x++) {
			if (FLT_EQ(qll->quantile, rtn[x].quantile)) {
				exists = 1;
				break;
			}
		}
		if (exists) continue;

		RASTER_DEBUGF(5, "qll: (algeq, quantile, count, tau, sum1, sum2) = (%d, %f, %d, %lld, %lld, %lld)",
			qll->algeq, qll->quantile, qll->count, qll->tau, qll->sum1, qll->sum2);
		RASTER_DEBUGF(5, "qll: (head, tail) = (%p, %p)", qll->head, qll->tail);

		rtn[k].quantile = qll->quantile;
		rtn[k].has_value = 0;

		/* check that qll->head and qll->tail have value */
		if (qll->head == NULL || qll->tail == NULL)
			continue;

		/* AL-GEQ */
		if (qll->algeq)
			qle = qll->head;
		/* AM-GT */
		else
			qle = qll->tail;

		exists = 0;
		for (j = i + 1; j < *qlls_count; j++) {
			if (FLT_EQ((*qlls)[j].quantile, qll->quantile)) {

				RASTER_DEBUGF(5, "qlls[%d]: (algeq, quantile, count, tau, sum1, sum2) = (%d, %f, %d, %lld, %lld, %lld)",
					j, (*qlls)[j].algeq, (*qlls)[j].quantile, (*qlls)[j].count, (*qlls)[j].tau, (*qlls)[j].sum1, (*qlls)[j].sum2);
				RASTER_DEBUGF(5, "qlls[%d]: (head, tail) = (%p, %p)", j, (*qlls)[j].head, (*qlls)[j].tail);

				exists = 1;
				break;
			}
		}

		/* weighted average for quantile */
		if (exists) {
			if ((*qlls)[j].algeq) {
				rtn[k].value = ((qle->value * qle->count) + ((*qlls)[j].head->value * (*qlls)[j].head->count)) / (qle->count + (*qlls)[j].head->count);
				RASTER_DEBUGF(5, "qlls[%d].head: (value, count) = (%f, %d)", j, (*qlls)[j].head->value, (*qlls)[j].head->count);
			}
			else {
				rtn[k].value = ((qle->value * qle->count) + ((*qlls)[j].tail->value * (*qlls)[j].tail->count)) / (qle->count + (*qlls)[j].tail->count);
				RASTER_DEBUGF(5, "qlls[%d].tail: (value, count) = (%f, %d)", j, (*qlls)[j].tail->value, (*qlls)[j].tail->count);
			}
		}
		/* straight value for quantile */
		else {
			rtn[k].value = qle->value;
		}
		rtn[k].has_value = 1;
		RASTER_DEBUGF(3, "(quantile, value) = (%f, %f)\n\n", rtn[k].quantile, rtn[k].value);

		k++;
	}

	RASTER_DEBUG(3, "done");
	return rtn;
}

/******************************************************************************
* rt_band_get_value_count()
******************************************************************************/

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
rt_valuecount
rt_band_get_value_count(rt_band band,
			int exclude_nodata_value,
			double *search_values,
			uint32_t search_values_count,
			double roundto,
			uint32_t *rtn_total,
			uint32_t *rtn_count)
{
	return rt_band_get_masked_value_count(
	    band, exclude_nodata_value, search_values, search_values_count, roundto, rtn_total, rtn_count, NULL);
}

rt_valuecount
rt_band_get_masked_value_count(rt_band band,
			       int exclude_nodata_value,
			       double *search_values,
			       uint32_t search_values_count,
			       double roundto,
			       uint32_t *rtn_total,
			       uint32_t *rtn_count,
			       const rt_band_selection *mask)
{
	uint32_t xmin = 0, ymin = 0, xmax, ymax;
	rt_valuecount vcnts = NULL;
	rt_pixtype pixtype = PT_END;
	uint8_t *data = NULL;
	double nodata = 0;

	int scale = 0;
	int doround = 0;
	double tmpd = 0;
	uint32_t i = 0;

	bool success;
	double pxlval;
	bool isnodata = false;
	double rpxlval;
	uint32_t total = 0;
	uint32_t vcnts_count = 0;
	uint32_t new_valuecount = 0;

#if POSTGIS_DEBUG_LEVEL > 0
	clock_t start, stop;
	double elapsed = 0;
#endif

	RASTER_DEBUG(3, "starting");
#if POSTGIS_DEBUG_LEVEL > 0
	start = clock();
#endif

	assert(NULL != band);
	assert(NULL != rtn_count);

	xmax = band->width;
	ymax = band->height;
	data = rt_band_get_data(band);
	if (data == NULL) {
		rterror("rt_band_get_summary_stats: Cannot get band data");
		return NULL;
	}

	pixtype = band->pixtype;

	if (rt_band_get_hasnodata_flag(band)) {
		rt_band_get_nodata(band, &nodata);
		RASTER_DEBUGF(3, "hasnodata, nodataval = 1, %f", nodata);
	}
	else {
		exclude_nodata_value = 0;
		RASTER_DEBUG(3, "hasnodata, nodataval = 0, 0");
	}

	RASTER_DEBUGF(3, "exclude_nodata_value = %d", exclude_nodata_value);

	/* process roundto */
	if (roundto < 0 || FLT_EQ(roundto, 0.0)) {
		roundto = 0;
		scale = 0;
	}
	/* tenths, hundredths, thousandths, etc */
	else if (roundto < 1) {
	switch (pixtype) {
			/* integer band types don't have digits after the decimal place */
			case PT_1BB:
			case PT_2BUI:
			case PT_4BUI:
			case PT_8BSI:
			case PT_8BUI:
			case PT_16BSI:
			case PT_16BUI:
			case PT_32BSI:
			case PT_32BUI:
				roundto = 0;
				break;
			/* floating points, check the rounding */
			case PT_16BF:
			case PT_32BF:
			case PT_64BF:
				for (scale = 0; scale <= 20; scale++)
				{
					tmpd = roundto * pow(10, scale);
					if (FLT_EQ((tmpd - ((int)tmpd)), 0.0))
						break;
				}
				break;
			case PT_END:
				break;
		}
	}
	/* ones, tens, hundreds, etc */
	else {
		for (scale = 0; scale >= -20; scale--) {
			tmpd = roundto * pow(10, scale);
			if (tmpd < 1 || FLT_EQ(tmpd, 1.0)) {
				if (scale == 0) doround = 1;
				break;
			}
		}
	}

	if (scale != 0 || doround)
		doround = 1;
	else
		doround = 0;
	RASTER_DEBUGF(3, "scale = %d", scale);
	RASTER_DEBUGF(3, "doround = %d", doround);

	/* process search_values */
	if (search_values_count > 0 && NULL != search_values) {
		vcnts = (rt_valuecount) rtalloc(sizeof(struct rt_valuecount_t) * search_values_count);
		if (NULL == vcnts) {
			rterror("rt_band_get_count_of_values: Could not allocate memory for value counts");
			*rtn_count = 0;
			return NULL;
		}

		for (i = 0; i < search_values_count; i++) {
			vcnts[i].count = 0;
			vcnts[i].percent = 0;
			if (!doround)
				vcnts[i].value = search_values[i];
			else
				vcnts[i].value = ROUND(search_values[i], scale);
		}
		vcnts_count = i;
	}
	else
		search_values_count = 0;
	RASTER_DEBUGF(3, "search_values_count = %d", search_values_count);

	/* A partial mask can select any number of pixels, even when every
	 * source value is NoData. Only the unmasked case knows its area. */
	if (!mask && rt_band_get_isnodata_flag(band) != FALSE)
	{
		if (exclude_nodata_value) {
			rtwarn("All pixels of band have the NODATA value");
			return NULL;
		}
		else {
			if (search_values_count > 0) {
				/* check for nodata match */
				for (i = 0; i < search_values_count; i++) {
					if (!doround)
						tmpd = nodata;
					else
						tmpd = ROUND(nodata, scale);

					if (FLT_NEQ(tmpd, vcnts[i].value))
						continue;

					vcnts[i].count = band->width * band->height;
					if (NULL != rtn_total) *rtn_total = vcnts[i].count;
					vcnts->percent = 1.0;
				}

				*rtn_count = vcnts_count;
			}
			/* no defined search values */
			else {
				vcnts = (rt_valuecount) rtalloc(sizeof(struct rt_valuecount_t));
				if (NULL == vcnts) {
					rterror("rt_band_get_count_of_values: Could not allocate memory for value counts");
					*rtn_count = 0;
					return NULL;
				}

				vcnts->value = nodata;
				vcnts->count = band->width * band->height;
				if (NULL != rtn_total) *rtn_total = vcnts[i].count;
				vcnts->percent = 1.0;

				*rtn_count = 1;
			}

			return vcnts;
		}
	}

	if (mask)
		rt_stats_bounds(band, mask, &xmin, &xmax, &ymin, &ymax);
	for (uint32_t x = xmin; x < xmax; x++)
	{
		for (uint32_t y = ymin; y < ymax; y++)
		{
			if (mask)
			{
				if (!rt_stats_mask_pixel(mask, x, y, &isnodata))
				{
					if (vcnts)
						rtdealloc(vcnts);
					*rtn_count = 0;
					rterror("Cannot read statistics mask");
					return NULL;
				}
				if (isnodata)
					continue;
			}
			success = rt_band_get_pixel(band, x, y, &pxlval, &isnodata);

			/* error getting value, continue */
			if (!success)
				continue;

			if (!exclude_nodata_value || (exclude_nodata_value && !isnodata)) {
				total++;
				if (doround) {
					rpxlval = ROUND(pxlval, scale);
				}
				else
					rpxlval = pxlval;
				RASTER_DEBUGF(5, "(pxlval, rpxlval) => (%0.6f, %0.6f)", pxlval, rpxlval);

				new_valuecount = 1;
				/* search for match in existing valuecounts */
				for (i = 0; i < vcnts_count; i++) {
					/* match found */
					if (FLT_EQ(vcnts[i].value, rpxlval)) {
						vcnts[i].count++;
						new_valuecount = 0;
						RASTER_DEBUGF(5, "(value, count) => (%0.6f, %d)", vcnts[i].value, vcnts[i].count);
						break;
					}
				}

				/*
					don't add new valuecount either because
						- no need for new one
						- user-defined search values
				*/
				if (!new_valuecount || search_values_count > 0) continue;

				/* add new valuecount */
				vcnts = rtrealloc(vcnts, sizeof(struct rt_valuecount_t) * (vcnts_count + 1));
				if (NULL == vcnts) {
					rterror("rt_band_get_count_of_values: Could not allocate memory for value counts");
					*rtn_count = 0;
					return NULL;
				}

				vcnts[vcnts_count].value = rpxlval;
				vcnts[vcnts_count].count = 1;
				vcnts[vcnts_count].percent = 0;
				RASTER_DEBUGF(5, "(value, count) => (%0.6f, %d)", vcnts[vcnts_count].value, vcnts[vcnts_count].count);
				vcnts_count++;
			}
		}
	}

#if POSTGIS_DEBUG_LEVEL > 0
	stop = clock();
	elapsed = ((double) (stop - start)) / CLOCKS_PER_SEC;
	RASTER_DEBUGF(3, "elapsed time = %0.4f", elapsed);
#endif

	/* No requested value has a defined fraction of an empty selection. */
	if (mask && !total)
	{
		if (vcnts)
			rtdealloc(vcnts);
		if (rtn_total)
			*rtn_total = 0;
		*rtn_count = 0;
		return NULL;
	}

	for (i = 0; i < vcnts_count; i++) {
		vcnts[i].percent = (double) vcnts[i].count / total;
		RASTER_DEBUGF(5, "(value, count) => (%0.6f, %d)", vcnts[i].value, vcnts[i].count);
	}

	RASTER_DEBUG(3, "done");
	if (NULL != rtn_total) *rtn_total = total;
	*rtn_count = vcnts_count;
	return vcnts;
}
