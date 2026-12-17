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
 * Copyright (C) 2011  OpenGeo.org
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "postgres.h"
#include "fmgr.h"
#include "miscadmin.h"
#include "utils/elog.h"
#include "utils/guc.h"
#include "libpq/pqsignal.h"

#include "../postgis_config.h"

#include "lwgeom_log.h"
#include "lwgeom_pg.h"
#include "geos_c.h"

#ifdef HAVE_LIBPROTOBUF
#include "lwgeom_wagyu.h"
#endif

/*
 * This is required for builds against pgsql
 */
#ifdef PG_MODULE_MAGIC_EXT
PG_MODULE_MAGIC_EXT(
	.name = "postgis",
	.version = POSTGIS_LIB_VERSION
	);
#else
PG_MODULE_MAGIC;
#endif

static GEOSInterruptCallback *prev_geos_interrupt_callback = NULL;
static bool pg_geos_interrupt_requested = false;
static bool in_prev_geos_interrupt_callback = false;

static void
call_prev_geos_interrupt_callback(void)
{
	if (prev_geos_interrupt_callback && !in_prev_geos_interrupt_callback)
	{
		in_prev_geos_interrupt_callback = true;
		prev_geos_interrupt_callback();
		in_prev_geos_interrupt_callback = false;
	}
}

static void interrupt_geos_callback(void)
{
#ifdef WIN32
	if (UNBLOCKED_SIGNAL_QUEUE())
	{
		pgwin32_dispatch_queued_signals();
	}
#endif
	/*
	 * If PgSQL global flags show interrupt,
	 * flip the pending flag in GEOS
	 * to end current query.
	 */
	if (QueryCancelPending || ProcDiePending)
	{
		/*
		 * Run any chained callback first so PostgreSQL's cancel request
		 * still takes effect if the previous callback clears its own flag.
		 */
		call_prev_geos_interrupt_callback();
		pg_geos_interrupt_requested = true;
		GEOS_interruptRequest();
	}
	else
	{
		/*
		 * Only cancel an interrupt request that PostGIS itself raised so
		 * another extension's active GEOS_interruptRequest() stays armed.
		 */
		if (pg_geos_interrupt_requested)
		{
			pg_geos_interrupt_requested = false;
			GEOS_interruptCancel();
		}
		call_prev_geos_interrupt_callback();
	}
}

static void interrupt_liblwgeom_callback(void)
{
#ifdef WIN32
	if (UNBLOCKED_SIGNAL_QUEUE())
	{
		pgwin32_dispatch_queued_signals();
	}
#endif
	/*
	 * If PgSQL global flags show interrupt,
	 * flip the pending flag in liblwgeom
	 * to end current query.
	 */
	if (QueryCancelPending || ProcDiePending)
	{
		lwgeom_request_interrupt();
	}
	else
	{
		lwgeom_cancel_interrupt();
	}
}

/*
 * Wagyu cannot be interrupted from outside: the backend is single threaded and
 * sits inside the clip until it is done, so nothing gets to raise the flag.
 * Wagyu therefore calls this at each of its own interruption points, and we
 * answer from the PgSQL interrupt state. Without it a crafted polygon fed to
 * ST_AsMVTGeom() pins a backend that neither pg_cancel_backend() nor
 * pg_terminate_backend() can get back.
 *
 * deps/wagyu is only built and linked when protobuf is present, which is also
 * the only configuration in which anything calls into it, so the callback is
 * guarded the same way as the header above.
 */
#ifdef HAVE_LIBPROTOBUF
static void
interrupt_wagyu_callback(void)
{
#ifdef WIN32
	if (UNBLOCKED_SIGNAL_QUEUE())
	{
		pgwin32_dispatch_queued_signals();
	}
#endif
	if (QueryCancelPending || ProcDiePending)
	{
		lwgeom_wagyu_interruptRequest();
	}
}
#endif

/*
* Pass proj error message out via the PostgreSQL logging
* system instead of letting them default into the
* stderr.
*/
#if POSTGIS_PROJ_VERSION > 60000
#include "proj.h"

static void
pjLogFunction(void* data, int logLevel, const char* message)
{
	elog(DEBUG1, "libproj threw an exception (%d): %s", logLevel, message);
}
#endif

/*
 * Module load callback
 */
void _PG_init(void);
void
_PG_init(void)
{
	/*
	 * Check PostgreSQL's interrupt flags using the backend-wide hook,
	 * chaining any previously installed callback.
	 * In GEOS 3.14 and 3.15 a nested call with its own interrupt callback
	 * clears the caller's thread callback on return. This can happen when
	 * another extension calls PostGIS via SPI from a GEOS progress hook.
	 */
	GEOSInterruptCallback *prev = GEOS_interruptRegisterCallback(interrupt_geos_callback);
	if (prev != interrupt_geos_callback)
		prev_geos_interrupt_callback = prev;
	lwgeom_register_interrupt_callback(interrupt_liblwgeom_callback);
#ifdef HAVE_LIBPROTOBUF
	lwgeom_wagyu_interruptRegisterCallback(interrupt_wagyu_callback);
#endif

	/* Install PostgreSQL error/memory handlers */
	pg_install_lwgeom_handlers();

#if POSTGIS_PROJ_VERSION > 60000
	/* Pass proj messages through the pgsql error handler */
	proj_log_func(NULL, NULL, pjLogFunction);
#endif

}

/*
 * Module unload callback
 */
void _PG_fini(void);
void
_PG_fini(void)
{
	GEOSInterruptCallback *current = GEOS_interruptRegisterCallback(NULL);
	if (current == interrupt_geos_callback)
		GEOS_interruptRegisterCallback(prev_geos_interrupt_callback);
	else
		GEOS_interruptRegisterCallback(current);
	prev_geos_interrupt_callback = NULL;
	pg_geos_interrupt_requested = false;
	in_prev_geos_interrupt_callback = false;
	elog(NOTICE, "Goodbye from PostGIS %s", POSTGIS_VERSION);
}
