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

#include "../postgis_config.h"

#include <math.h>
#include <stdbool.h>
#include <stddef.h>

#include "liblwgeom_internal.h"
#include "lwgeodetic.h"

#define ASTRO_UNIX_EPOCH_JD 2440587.5
#define ASTRO_J2000_JD 2451545.0
#define ASTRO_AU_KM 149597870.7

static inline double
wrap_deg360(double deg)
{
	double r = fmod(deg, 360.0);
	if (r < 0.0)
		r += 360.0;
	if (r >= 360.0 || r == 0.0)
		r = 0.0;
	return r;
}

static double
astro_tt_minus_utc_sec(double jd_ut)
{
	/* IERS Bulletin C leap-second schedule (TT - UTC = 32.184 + (TAI - UTC)) */
	static const struct {
		double jd_start;
		double tt_minus_utc;
	} steps[] = {
	    {2457754.5, 69.184}, /* 2017-01-01 */
	    {2457204.5, 68.184}, /* 2015-07-01 */
	    {2456109.5, 67.184}, /* 2012-07-01 */
	    {2454832.5, 66.184}, /* 2009-01-01 */
	    {2453736.5, 65.184}, /* 2006-01-01 */
	    {2451179.5, 64.184}, /* 1999-01-01 */
	    {2450630.5, 63.184}, /* 1997-07-01 */
	    {2450083.5, 62.184}, /* 1996-01-01 */
	    {2449534.5, 61.184}, /* 1994-07-01 */
	    {2449169.5, 60.184}, /* 1993-07-01 */
	    {2448804.5, 59.184}, /* 1992-07-01 */
	    {2448257.5, 58.184}, /* 1991-01-01 */
	    {2447892.5, 57.184}, /* 1990-01-01 */
	    {2447161.5, 56.184}, /* 1988-01-01 */
	    {2446247.5, 55.184}, /* 1985-07-01 */
	    {2445516.5, 54.184}, /* 1983-07-01 */
	    {2445151.5, 53.184}, /* 1982-07-01 */
	    {2444786.5, 52.184}, /* 1981-07-01 */
	    {2444239.5, 51.184}, /* 1980-01-01 */
	    {2443874.5, 50.184}, /* 1979-01-01 */
	    {2443509.5, 49.184}, /* 1978-01-01 */
	    {2443144.5, 48.184}, /* 1977-01-01 */
	    {2442778.5, 47.184}, /* 1976-01-01 */
	    {2442413.5, 46.184}, /* 1975-01-01 */
	    {2442048.5, 45.184}, /* 1974-01-01 */
	    {2441683.5, 44.184}, /* 1973-01-01 */
	    {2441499.5, 43.184}, /* 1972-07-01 */
	    {2441317.5, 42.184}, /* 1972-01-01 */
	};
	double t;

	for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++)
	{
		if (jd_ut >= steps[i].jd_start)
			return steps[i].tt_minus_utc;
	}

	/* Pre-1972 NASA Mars24 polynomial approximation */
	t = (jd_ut - ASTRO_J2000_JD) / 36525.0;
	return 64.184 + 59.0 * t - 51.2 * t * t - 67.1 * t * t * t - 16.4 * t * t * t * t;
}

static double
noaa_refraction_deg(double el_deg)
{
	if (el_deg > 85.0)
		return 0.0;
	if (el_deg > 5.0)
	{
		double te = tan(deg2rad(el_deg));
		double te3 = te * te * te;
		double te5 = te3 * te * te;
		return (58.1 / te - 0.07 / te3 + 0.000086 / te5) / 3600.0;
	}
	if (el_deg > -0.575)
		return (1735.0 + el_deg * (-518.2 + el_deg * (103.4 + el_deg * (-12.79 + el_deg * 0.711)))) / 3600.0;
	/* Clamp away from -90 deg where tan() diverges. */
	return (-20.772 / tan(deg2rad(fmax(-89.999, el_deg)))) / 3600.0;
}

static bool
astro_validate_and_jd(double lon_deg,
		      double lat_deg,
		      double unix_time_sec,
		      double *lon_out,
		      double *jd_out,
		      double *t_out)
{
	if (!isfinite(lon_deg) || !isfinite(lat_deg) || !isfinite(unix_time_sec))
		return false;
	if (lat_deg < -90.0 || lat_deg > 90.0)
		return false;

	*lon_out = longitude_degrees_normalize(lon_deg);
	*jd_out = unix_time_sec / 86400.0 + ASTRO_UNIX_EPOCH_JD;
	*t_out = (*jd_out - ASTRO_J2000_JD) / 36525.0;
	return true;
}

static void
astro_ha_dec_to_horiz(double ha_rad,
		      double dec_rad,
		      double lat_rad,
		      bool with_refraction,
		      double *azimuth_deg,
		      double *altitude_deg)
{
	double sin_lat = sin(lat_rad);
	double cos_lat = cos(lat_rad);
	double sin_dec = sin(dec_rad);
	double cos_dec = cos(dec_rad);
	double cos_zen = fmin(1.0, fmax(-1.0, sin_lat * sin_dec + cos_lat * cos_dec * cos(ha_rad)));
	double zen_rad = acos(cos_zen);
	double el_deg = 90.0 - rad2deg(zen_rad);

	*altitude_deg = with_refraction ? el_deg + noaa_refraction_deg(el_deg) : el_deg;

	/*
	 * Use horizontal (east, north) components via atan2 instead of
	 * acos((sin_lat * cos_zen - sin_dec) / (cos_lat * sin_zen)) to avoid
	 * division by cos(lat) at geographic poles and loss of precision near N/S.
	 */
	if (sin(zen_rad) < 1e-12)
	{
		*azimuth_deg = 0.0;
		return;
	}
	*azimuth_deg =
	    wrap_deg360(rad2deg(atan2(-cos_dec * sin(ha_rad), cos_lat * sin_dec - sin_lat * cos_dec * cos(ha_rad))));
}

static double
astro_gmst_deg(double jd)
{
	double jd0 = jd - ASTRO_J2000_JD;
	double t = jd0 / 36525.0;
	return wrap_deg360(280.46061837 + 360.98564736629 * jd0 + 0.000387933 * t * t - (t * t * t) / 38710000.0);
}

static void
astro_sun_ecliptic(double t,
		   double *app_lon_deg,
		   double *obliq_corr_deg,
		   double *eqtime_min,
		   double *decl_rad,
		   double *dist_km)
{
	double l0 = wrap_deg360(280.46646 + t * (36000.76983 + t * 0.0003032));
	double l0_rad = deg2rad(l0);
	double m = 357.52911 + t * (35999.05029 - 0.0001537 * t);
	double m_rad = deg2rad(m);
	double e = 0.016708634 - t * (0.000042037 + 0.0000001267 * t);
	double c = sin(m_rad) * (1.914602 - t * (0.004817 + 0.000014 * t)) +
		   sin(2.0 * m_rad) * (0.019993 - 0.000101 * t) + sin(3.0 * m_rad) * 0.000289;
	double omega = 125.04 - 1934.136 * t;
	double lambda = l0 + c - 0.00569 - 0.00478 * sin(deg2rad(omega));
	double seconds = 21.448 - t * (46.8150 + t * (0.00059 - t * 0.001813));
	double obliq_corr = 23.0 + (26.0 + seconds / 60.0) / 60.0 + 0.00256 * cos(deg2rad(omega));
	double obliq_corr_rad = deg2rad(obliq_corr);

	if (app_lon_deg)
		*app_lon_deg = wrap_deg360(lambda);
	if (obliq_corr_deg)
		*obliq_corr_deg = obliq_corr;
	if (decl_rad)
		*decl_rad = asin(fmin(1.0, fmax(-1.0, sin(obliq_corr_rad) * sin(deg2rad(lambda)))));
	if (eqtime_min)
	{
		double var_y = tan(obliq_corr_rad * 0.5);
		var_y *= var_y;
		*eqtime_min = 4.0 * rad2deg(var_y * sin(2.0 * l0_rad) - 2.0 * e * sin(m_rad) +
					    4.0 * e * var_y * sin(m_rad) * cos(2.0 * l0_rad) -
					    0.5 * var_y * var_y * sin(4.0 * l0_rad) - 1.25 * e * e * sin(2.0 * m_rad));
	}
	if (dist_km)
	{
		double r_au = (1.000001018 * (1.0 - e * e)) / (1.0 + e * cos(m_rad + deg2rad(c)));
		*dist_km = r_au * ASTRO_AU_KM;
	}
}

static void
astro_moon_ecliptic(double t,
		    double *lon_m_deg,
		    double *lat_m_deg,
		    double *dist_km_out,
		    double *omega_deg_out,
		    double *f_deg_out,
		    double *mpr_rad_out,
		    double *fr_rad_out,
		    double *dr_rad_out,
		    double *mr_rad_out)
{
	/* Meeus Ch. 47 lunar fundamental arguments */
	double lp = wrap_deg360(218.3164477 + 481267.88123421 * t - 0.0015786 * t * t + (t * t * t) / 538841.0);
	double d = wrap_deg360(297.8501921 + 445267.1114034 * t - 0.0018819 * t * t + (t * t * t) / 545868.0);
	double m = wrap_deg360(357.5291092 + 35999.0502909 * t - 0.0001536 * t * t);
	double mp = wrap_deg360(134.9633964 + 477198.8675055 * t + 0.0087414 * t * t + (t * t * t) / 69699.0);
	double f = wrap_deg360(93.2720950 + 483202.0175233 * t - 0.0036539 * t * t);
	double e = 1.0 - 0.002516 * t - 0.0000074 * t * t;
	double lp_rad = deg2rad(lp);
	double dr = deg2rad(d);
	double mr = deg2rad(m);
	double mpr = deg2rad(mp);
	double fr = deg2rad(f);
	double a1 = deg2rad(119.75 + 131.849 * t);
	double a3 = deg2rad(313.45 + 481266.484 * t);

	/* Periodic terms for longitude (1e-6 deg), distance (0.001 km), and latitude (1e-6 deg) */
	double sum_l = 6288774.0 * sin(mpr) + 1274027.0 * sin(2.0 * dr - mpr) + 658314.0 * sin(2.0 * dr) +
		       213618.0 * sin(2.0 * mpr) - 185116.0 * e * sin(mr) - 114332.0 * sin(2.0 * fr) +
		       58793.0 * sin(2.0 * dr - 2.0 * mpr) + 57066.0 * e * sin(2.0 * dr - mr - mpr) +
		       53322.0 * sin(2.0 * dr + mpr) + 45758.0 * e * sin(2.0 * dr - mr) - 40923.0 * e * sin(mr - mpr) -
		       34720.0 * sin(dr) - 30383.0 * e * sin(mr + mpr) + 15327.0 * sin(2.0 * dr - 2.0 * fr) -
		       12528.0 * sin(mpr + 2.0 * fr) + 10980.0 * sin(mpr - 2.0 * fr) + 10675.0 * sin(4.0 * dr - mpr) +
		       10034.0 * sin(3.0 * mpr) + 8548.0 * sin(4.0 * dr - 2.0 * mpr) -
		       7888.0 * e * sin(2.0 * dr + mr - mpr) - 6766.0 * e * sin(2.0 * dr + mr) -
		       5163.0 * sin(dr - mpr) + 4987.0 * e * sin(dr + mr) + 4036.0 * e * sin(2.0 * dr - mr + mpr) +
		       3958.0 * sin(a1);

	double sum_r = -20905355.0 * cos(mpr) - 3699111.0 * cos(2.0 * dr - mpr) - 2955968.0 * cos(2.0 * dr) -
		       569925.0 * cos(2.0 * mpr) + 246158.0 * cos(2.0 * dr - 2.0 * mpr) -
		       152138.0 * e * cos(2.0 * dr - mr) - 170733.0 * cos(2.0 * dr + mpr) -
		       204586.0 * e * cos(2.0 * dr - mr - mpr) - 129620.0 * e * cos(mr - mpr) + 108743.0 * cos(dr) +
		       104755.0 * e * cos(mr + mpr);

	double sum_b =
	    5128122.0 * sin(fr) + 280602.0 * sin(mpr + fr) + 277693.0 * sin(mpr - fr) + 173237.0 * sin(2.0 * dr - fr) +
	    55413.0 * sin(2.0 * dr - mpr + fr) + 46271.0 * sin(2.0 * dr - mpr - fr) + 32573.0 * sin(2.0 * dr + fr) +
	    17198.0 * sin(2.0 * mpr + fr) + 9266.0 * sin(2.0 * dr + mpr - fr) + 8822.0 * sin(2.0 * mpr - fr) +
	    8216.0 * e * sin(2.0 * dr - mr - fr) + 4324.0 * sin(2.0 * dr - 2.0 * mpr - fr) - 2235.0 * sin(lp_rad) +
	    382.0 * sin(a3) + 175.0 * sin(a1 - fr) + 175.0 * sin(a1 + fr) + 127.0 * sin(lp_rad - mpr) -
	    115.0 * sin(lp_rad + mpr);

	if (lon_m_deg)
		*lon_m_deg = wrap_deg360(lp + sum_l / 1e6);
	if (lat_m_deg)
		*lat_m_deg = sum_b / 1e6;
	if (dist_km_out)
		*dist_km_out = 385000.56 + sum_r / 1000.0;
	if (omega_deg_out)
		*omega_deg_out = wrap_deg360(125.0445479 - 1934.1362891 * t + 0.0020754 * t * t +
					     (t * t * t) / 467441.0 - (t * t * t * t) / 60616000.0);
	if (f_deg_out)
		*f_deg_out = f;
	if (mpr_rad_out)
		*mpr_rad_out = mpr;
	if (fr_rad_out)
		*fr_rad_out = fr;
	if (dr_rad_out)
		*dr_rad_out = dr;
	if (mr_rad_out)
		*mr_rad_out = mr;
}

/*
 * Convert geocentric equatorial coordinates to topocentric horizontal
 * (azimuth clockwise from North, apparent altitude with parallax + refraction).
 */
static void
astro_equatorial_to_horiz(double ra_deg,
			  double dec_deg,
			  double dist_km,
			  double lon_deg,
			  double lat_deg,
			  double jd,
			  double *azimuth_deg,
			  double *altitude_deg)
{
	double lst_deg = wrap_deg360(astro_gmst_deg(jd) + lon_deg);
	double ha_rad = deg2rad(lst_deg - ra_deg);
	double lat_rad = deg2rad(lat_deg);
	double dec_rad = deg2rad(dec_deg);
	double ra_rad = deg2rad(ra_deg);

	/* Topocentric equatorial adjustment for horizontal parallax (WGS84 ellipsoid) */
	double sin_pi = (WGS84_MAJOR_AXIS / 1000.0) / dist_km;
	double rho_sin_phi = (WGS84_MINOR_AXIS / WGS84_MAJOR_AXIS) * sin(lat_rad);
	double rho_cos_phi = cos(lat_rad);
	double denom = cos(dec_rad) - rho_cos_phi * sin_pi * cos(ha_rad);
	double d_ra = atan2(-rho_cos_phi * sin_pi * sin(ha_rad), denom);
	double dec_top = atan2((sin(dec_rad) - rho_sin_phi * sin_pi) * cos(d_ra), denom);
	double ha_top = deg2rad(lst_deg) - (ra_rad + d_ra);

	astro_ha_dec_to_horiz(ha_top, dec_top, lat_rad, true, azimuth_deg, altitude_deg);
}

int
lw_sun_position(double lon_deg, double lat_deg, double unix_time_sec, double *azimuth_deg, double *altitude_deg)
{
	double lon, jd, t, decl_rad, eqtime, day_sec, tst;

	if (!azimuth_deg || !altitude_deg || !astro_validate_and_jd(lon_deg, lat_deg, unix_time_sec, &lon, &jd, &t))
		return LW_FAILURE;

	astro_sun_ecliptic(t, NULL, NULL, &eqtime, &decl_rad, NULL);

	day_sec = fmod(unix_time_sec, 86400.0);
	if (day_sec < 0.0)
		day_sec += 86400.0;
	tst = fmod(day_sec / 60.0 + eqtime + 4.0 * lon, 1440.0);
	if (tst < 0.0)
		tst += 1440.0;

	astro_ha_dec_to_horiz(deg2rad(tst / 4.0 - 180.0), decl_rad, deg2rad(lat_deg), true, azimuth_deg, altitude_deg);
	return LW_SUCCESS;
}

int
lw_sun_position_mars(double lon_deg, double lat_deg, double unix_time_sec, double *azimuth_deg, double *altitude_deg)
{
	/* NASA GISS Mars24 / Allison & McEwen (2000) planetary orbital perturbers */
	static const struct {
		double amp;
		double tau;
		double phi;
	} pert[] = {
	    {0.0071, 2.2353, 49.409},
	    {0.0057, 2.7543, 168.173},
	    {0.0039, 1.1177, 191.837},
	    {0.0037, 15.7866, 21.736},
	    {0.0021, 2.1354, 15.704},
	    {0.0020, 2.4694, 95.528},
	    {0.0018, 32.8493, 49.095},
	};
	double lon, jd_ut, t_ut, jd_tt, dt;
	double m_deg, m_rad, alpha_fms, pbs = 0.0, v_minus_m, ls_deg, ls_rad;
	double eot, mst_deg, lam_s_west, ha_rad, dec_rad;

	if (!azimuth_deg || !altitude_deg ||
	    !astro_validate_and_jd(lon_deg, lat_deg, unix_time_sec, &lon, &jd_ut, &t_ut))
		return LW_FAILURE;

	jd_tt = jd_ut + astro_tt_minus_utc_sec(jd_ut) / 86400.0;
	dt = jd_tt - ASTRO_J2000_JD;

	m_deg = 19.3871 + 0.52402073 * dt;
	m_rad = deg2rad(m_deg);
	alpha_fms = 270.3871 + 0.524038496 * dt;

	for (size_t i = 0; i < sizeof(pert) / sizeof(pert[0]); i++)
		pbs += pert[i].amp * cos(deg2rad(0.985626 * dt / pert[i].tau + pert[i].phi));

	v_minus_m = (10.691 + 3.0e-7 * dt) * sin(m_rad) + 0.623 * sin(2.0 * m_rad) + 0.050 * sin(3.0 * m_rad) +
		    0.005 * sin(4.0 * m_rad) + 0.0005 * sin(5.0 * m_rad) + pbs;
	ls_deg = alpha_fms + v_minus_m;
	ls_rad = deg2rad(ls_deg);

	eot = 2.861 * sin(2.0 * ls_rad) - 0.071 * sin(4.0 * ls_rad) + 0.002 * sin(6.0 * ls_rad) - v_minus_m;
	mst_deg = wrap_deg360(360.0 * (((jd_tt - 2451549.5) / 1.0274912517) + 44796.0 - 0.0009626));
	lam_s_west = wrap_deg360(mst_deg + eot + 180.0);

	ha_rad = deg2rad(longitude_degrees_normalize(lon + lam_s_west));
	dec_rad = asin(fmin(1.0, fmax(-1.0, 0.42565 * sin(ls_rad)))) + deg2rad(0.25) * sin(ls_rad);

	astro_ha_dec_to_horiz(ha_rad, dec_rad, deg2rad(lat_deg), false, azimuth_deg, altitude_deg);
	return LW_SUCCESS;
}

int
lw_sun_position_moon(double lon_deg, double lat_deg, double unix_time_sec, double *azimuth_deg, double *altitude_deg)
{
	double lon, jd_ut, t_ut, jd_tt, t_tt;
	double lam_sun, sun_dist_km, lam_m, beta_m, dist_km, omega, f_deg, mpr, fr, dr, mr_s;
	double ratio, lam_h, beta_h, incl, w_rad, bhr, b0_deg, a_deg, l0_deg;
	double e_ecc, rho, sigma, tau, ha_rad, dec_rad;

	if (!azimuth_deg || !altitude_deg ||
	    !astro_validate_and_jd(lon_deg, lat_deg, unix_time_sec, &lon, &jd_ut, &t_ut))
		return LW_FAILURE;

	jd_tt = jd_ut + astro_tt_minus_utc_sec(jd_ut) / 86400.0;
	t_tt = (jd_tt - ASTRO_J2000_JD) / 36525.0;

	astro_sun_ecliptic(t_tt, &lam_sun, NULL, NULL, NULL, &sun_dist_km);
	astro_moon_ecliptic(t_tt, &lam_m, &beta_m, &dist_km, &omega, &f_deg, &mpr, &fr, &dr, &mr_s);

	/* Moon-centered ecliptic coordinates of the Sun (Meeus Ch. 53) */
	ratio = dist_km / sun_dist_km;
	lam_h = lam_sun + 180.0 - rad2deg(ratio) * cos(deg2rad(beta_m)) * sin(deg2rad(lam_m - lam_sun));
	beta_h = -ratio * beta_m;

	incl = deg2rad(1.54242);
	w_rad = deg2rad(lam_h - omega);
	bhr = deg2rad(beta_h);

	b0_deg = rad2deg(asin(fmin(1.0, fmax(-1.0, -sin(bhr) * cos(incl) - cos(bhr) * sin(incl) * sin(w_rad)))));
	a_deg = rad2deg(atan2(sin(w_rad) * cos(bhr) * cos(incl) - sin(bhr) * sin(incl), cos(w_rad) * cos(bhr)));
	l0_deg = longitude_degrees_normalize(a_deg - f_deg);

	/* Physical lunar libration corrections */
	e_ecc = 1.0 - 0.002516 * t_tt - 0.0000074 * t_tt * t_tt;
	rho = -0.02752 * cos(mpr) - 0.02245 * sin(fr) + 0.00684 * cos(mpr - 2.0 * fr) - 0.00293 * cos(2.0 * fr) -
	      0.00085 * cos(2.0 * fr - 2.0 * dr);
	sigma = -0.02816 * sin(mpr) + 0.02244 * cos(fr) - 0.00682 * sin(mpr - 2.0 * fr) - 0.00279 * sin(2.0 * fr) -
		0.00083 * sin(2.0 * fr - 2.0 * dr);
	tau = 0.02520 * e_ecc * sin(mr_s) + 0.00473 * sin(2.0 * mpr - 2.0 * fr) - 0.00467 * sin(mpr) +
	      0.00396 * sin(deg2rad(119.75 + 131.849 * t_tt)) + 0.00276 * sin(2.0 * mpr - 2.0 * dr);

	l0_deg = longitude_degrees_normalize(
	    l0_deg - tau + (rho * cos(deg2rad(a_deg)) + sigma * sin(deg2rad(a_deg))) * tan(deg2rad(b0_deg)));
	b0_deg = b0_deg + sigma * cos(deg2rad(a_deg)) - rho * sin(deg2rad(a_deg));

	ha_rad = deg2rad(longitude_degrees_normalize(lon - l0_deg));
	dec_rad = deg2rad(b0_deg);

	astro_ha_dec_to_horiz(ha_rad, dec_rad, deg2rad(lat_deg), false, azimuth_deg, altitude_deg);
	return LW_SUCCESS;
}

int
lw_moon_position(double lon_deg,
		 double lat_deg,
		 double unix_time_sec,
		 double *azimuth_deg,
		 double *altitude_deg,
		 double *illumination)
{
	double lon, jd, t;
	double lon_m, lat_m, dist_km;
	double sun_lon_deg, obliq_corr_deg, sun_dist_km;
	double eps_rad, lm_rad, bm_rad, ra_deg, dec_deg, psi, i_phase;

	if (!azimuth_deg || !altitude_deg || !illumination ||
	    !astro_validate_and_jd(lon_deg, lat_deg, unix_time_sec, &lon, &jd, &t))
		return LW_FAILURE;

	astro_moon_ecliptic(t, &lon_m, &lat_m, &dist_km, NULL, NULL, NULL, NULL, NULL, NULL);
	astro_sun_ecliptic(t, &sun_lon_deg, &obliq_corr_deg, NULL, NULL, &sun_dist_km);

	eps_rad = deg2rad(obliq_corr_deg);
	lm_rad = deg2rad(lon_m);
	bm_rad = deg2rad(lat_m);

	ra_deg = wrap_deg360(rad2deg(atan2(sin(lm_rad) * cos(eps_rad) - tan(bm_rad) * sin(eps_rad), cos(lm_rad))));
	dec_deg =
	    rad2deg(asin(fmin(1.0, fmax(-1.0, sin(bm_rad) * cos(eps_rad) + cos(bm_rad) * sin(eps_rad) * sin(lm_rad)))));

	astro_equatorial_to_horiz(ra_deg, dec_deg, dist_km, lon, lat_deg, jd, azimuth_deg, altitude_deg);

	/* Illuminated fraction from Sun-Moon elongation psi (Meeus Ch. 48) */
	psi = acos(fmin(1.0, fmax(-1.0, cos(bm_rad) * cos(deg2rad(lon_m - sun_lon_deg)))));
	i_phase = atan2(sun_dist_km * sin(psi), dist_km - sun_dist_km * cos(psi));
	*illumination = fmin(1.0, fmax(0.0, 0.5 * (1.0 + cos(i_phase))));

	return LW_SUCCESS;
}
