/*
 *
 * WKTRaster - Raster Types for PostGIS
 *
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

#include <postgres.h>
#include <fmgr.h>
#include <miscadmin.h>
#include <utils/builtins.h>

#include "../../postgis_config.h"
#include "lwgeom_pg.h"

#include "rtpostgis.h"
#include "rtpg_internal.h"

Datum RASTER_dequantize(PG_FUNCTION_ARGS);

static bool
_rtpg_has_offline_band(rt_raster rast)
{
	uint16_t nbands;
	uint16_t b;

	if (!rast)
		return false;
	nbands = rt_raster_get_num_bands(rast);
	for (b = 0; b < nbands; b++)
	{
		rt_band band = rt_raster_get_band(rast, (int)b);
		if (band && rt_band_is_offline(band))
			return true;
	}
	return false;
}

PG_FUNCTION_INFO_V1(RASTER_dequantize);
Datum
RASTER_dequantize(PG_FUNCTION_ARGS)
{
	char *pt_str = NULL;
	rt_pixtype pixtype;
	rt_pgraster *pgsrc = NULL;
	rt_pgraster *pgprot = NULL;
	rt_raster src = NULL;
	rt_raster prot = NULL;
	rt_raster out = NULL;
	const char *offline_role = NULL;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
		PG_RETURN_NULL();

	pt_str = text_to_cstring(PG_GETARG_TEXT_PP(1));
	rtpg_strtoupper(pt_str);
	pixtype = rt_pixtype_index_from_name(pt_str);
	pfree(pt_str);
	if (pixtype != PT_32BF && pixtype != PT_16BUI)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("ST_Dequantize: pixeltype must be '32BF' or '16BUI'")));

	pgsrc = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(0));
	src = rt_raster_deserialize(pgsrc, FALSE);
	if (!src)
	{
		PG_FREE_IF_COPY(pgsrc, 0);
		ereport(ERROR,
			(errcode(ERRCODE_INTERNAL_ERROR), errmsg("ST_Dequantize: Could not deserialize input raster")));
	}

	if (PG_NARGS() >= 3 && !PG_ARGISNULL(2))
	{
		pgprot = (rt_pgraster *)PG_DETOAST_DATUM(PG_GETARG_DATUM(2));
		prot = rt_raster_deserialize(pgprot, FALSE);
		if (!prot)
		{
			rt_raster_destroy_with_bands(src);
			PG_FREE_IF_COPY(pgsrc, 0);
			PG_FREE_IF_COPY(pgprot, 2);
			ereport(ERROR,
				(errcode(ERRCODE_INTERNAL_ERROR),
				 errmsg("ST_Dequantize: Could not deserialize protect raster")));
		}
	}

	if (_rtpg_has_offline_band(src))
		offline_role = "input";
	else if (_rtpg_has_offline_band(prot))
		offline_role = "protect";

	if (offline_role)
	{
		if (prot)
		{
			rt_raster_destroy_with_bands(prot);
			PG_FREE_IF_COPY(pgprot, 2);
		}
		rt_raster_destroy_with_bands(src);
		PG_FREE_IF_COPY(pgsrc, 0);
		ereport(ERROR,
			(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			 errmsg("ST_Dequantize: Out-db %s bands are not supported", offline_role)));
	}

	out = rt_raster_dequantize(src, pixtype, prot);
	if (prot)
	{
		rt_raster_destroy_with_bands(prot);
		PG_FREE_IF_COPY(pgprot, 2);
	}
	rt_raster_destroy_with_bands(src);
	PG_FREE_IF_COPY(pgsrc, 0);

	if (!out)
	{
		CHECK_FOR_INTERRUPTS();
		ereport(
		    ERROR,
		    (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("ST_Dequantize: Could not dequantize raster")));
	}

	return rtpg_finish_raster(fcinfo, out);
}
