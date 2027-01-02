/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 *
 * http://postgis.net
 *
 * Copyright (C) 2011      Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2009-2011 Paul Ramsey <pramsey@cleverelephant.ca>
 * Copyright (C) 2008      Mark Cave-Ayland <mark.cave-ayland@siriusit.co.uk>
 * Copyright (C) 2004-2007 Refractions Research Inc.
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include <postgres.h>
#include <fmgr.h>
#include <miscadmin.h>
#include <access/heapam.h>
#include <access/htup.h>
#include <access/htup_details.h>
#include <access/skey.h>
#include <access/genam.h>
#include <access/sysattr.h>
#include <catalog/indexing.h>
#include <executor/spi.h>
#include <utils/builtins.h>
#include <utils/memutils.h>
#include <utils/guc.h>
#include <utils/guc_tables.h>
#include <utils/fmgroids.h>
#include <utils/typcache.h>
#include <libxml/tree.h>
#include <libxml/entities.h>
#include <mb/pg_wchar.h>
#include <catalog/namespace.h>
#include <catalog/pg_class.h>
#include <catalog/pg_extension.h>
#include <commands/extension.h>
#include <access/transam.h>
#include <access/xact.h>
#include <utils/catcache.h>
#include <utils/syscache.h>
#include <utils/inval.h>

#include "../postgis_config.h"

#include <utils/regproc.h>

#include "liblwgeom.h"
#include "lwgeom_pg.h"

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>

#define PGC_ERRMSG_MAXLEN 2048 // 256
#define PGC_ERRMSG_TRUNCATED " [truncated]"

/****************************************************************************************/
/* Global to hold all the run-time constants */

postgisConstants *POSTGIS_CONSTANTS = NULL;

/* Utility call to lookup type oid given name and nspoid */
static Oid
TypenameNspGetTypid(const char *typname, Oid nsp_oid)
{ return GetSysCacheOid2(TYPENAMENSP, Anum_pg_type_oid, PointerGetDatum(typname), ObjectIdGetDatum(nsp_oid)); }

/*
 * get_extension_schema - given an extension OID, fetch its extnamespace
 *
 * Returns InvalidOid if no such extension.
 */
static Oid
postgis_get_extension_schema(Oid ext_oid)
{
	Oid result;
	SysScanDesc scandesc;
	HeapTuple tuple;
	ScanKeyData entry[1];

	Relation rel = table_open(ExtensionRelationId, AccessShareLock);
	ScanKeyInit(&entry[0], Anum_pg_extension_oid, BTEqualStrategyNumber, F_OIDEQ, ObjectIdGetDatum(ext_oid));

	scandesc = systable_beginscan(rel, ExtensionOidIndexId, true, NULL, 1, entry);

	tuple = systable_getnext(scandesc);

	/* We assume that there can be at most one matching tuple */
	if (HeapTupleIsValid(tuple))
		result = ((Form_pg_extension)GETSTRUCT(tuple))->extnamespace;
	else
		result = InvalidOid;

	systable_endscan(scandesc);

	table_close(rel, AccessShareLock);

	return result;
}

/*
 * Locate an unpackaged install, which has no pg_extension row to ask.
 *
 * The anchor is the geometry type rather than the postgis_full_version()
 * function: CREATE TYPE in its base form is superuser only, so a base type
 * named 'geometry' with a C input function cannot be planted by an ordinary
 * user.  Matching on a bare proname could be: anyone holding CREATE on any
 * schema, including a schema of their own, only had to define
 * postgis_full_version() to make this lookup find two rows and fail hard, and
 * the hard failure hit every session of every user, not just their own.
 */
static Oid
postgis_get_type_schema()
{
	const char *query =
	    "SELECT t.typnamespace, pg_catalog.pg_type_is_visible(t.oid) "
	    " FROM pg_catalog.pg_type t "
	    " JOIN pg_catalog.pg_proc p ON p.oid = t.typinput "
	    " JOIN pg_catalog.pg_language l ON l.oid = p.prolang "
	    " WHERE t.typname = 'geometry' "
	    "   AND t.typtype = 'b' "
	    "   AND l.lanname = 'c' "
	    " ORDER BY 2 DESC, t.oid";
	int spi_result;
	uint64 nmatches;
	Oid typeNameSpaceOid = InvalidOid;
	bool visible = false;

	if (SPI_OK_CONNECT != SPI_connect())
	{
		elog(ERROR, "%s: could not connect to SPI manager", __func__);
		return InvalidOid;
	}

	/* Execute the query, noting the readonly status of this SQL */
	spi_result = SPI_execute(query, true, 0);

	if (spi_result != SPI_OK_SELECT || SPI_tuptable == NULL)
	{
		SPI_finish();
		elog(ERROR, "%s: error executing query %d", __func__, spi_result);
		return InvalidOid;
	}

	nmatches = SPI_processed;
	if (nmatches > 0)
	{
		TupleDesc tupdesc = SPI_tuptable->tupdesc;
		HeapTuple tuple = SPI_tuptable->vals[0];
		char *nsp = SPI_getvalue(tuple, tupdesc, 1);
		char *vis = SPI_getvalue(tuple, tupdesc, 2);

		/* Rows are ordered so that a type reachable through search_path comes first */
		visible = (vis && vis[0] == 't');
		if (nsp)
			typeNameSpaceOid = (Oid)strtoul(nsp, NULL, 10);
	}

	SPI_freetuptable(SPI_tuptable);
	SPI_finish();

	if (!nmatches)
		elog(ERROR, "Cannot determine install schema: no 'geometry' type found");

	/* Several installs and no way to tell which one the caller means */
	if (nmatches > 1 && !visible)
		elog(ERROR,
		     "Cannot determine install schema: the 'geometry' type exists in %lu schemas "
		     "and none of them is in search_path",
		     (unsigned long)nmatches);

	return typeNameSpaceOid;
}

/* Cache type lookups in per-session location */
static postgisConstants *
getPostgisConstants()
{
	Oid nsp_oid = InvalidOid;
	Oid ext_oid = get_extension_oid("postgis", true);
	if (ext_oid != InvalidOid)
	{
		nsp_oid = postgis_get_extension_schema(ext_oid);
	}
	else
	{
		nsp_oid = postgis_get_type_schema();
	}

	/* early exit if we cannot lookup nsp_name, cf #4067 */
	if (nsp_oid == InvalidOid)
		elog(ERROR, "Unable to determine 'postgis' install schema");

	/* Put constants cache in a child of the CacheContext */
	MemoryContext context =
	    AllocSetContextCreate(CacheMemoryContext, "PostGIS Constants Context", ALLOCSET_SMALL_SIZES);

	/* Allocate in the CacheContext so we don't lose this at the end of the statement */
	postgisConstants *constants = MemoryContextAlloc(context, sizeof(postgisConstants));

	/* Calculate fully qualified name of 'spatial_ref_sys' */
	char *nsp_name = get_namespace_name(nsp_oid);
	constants->install_nsp_oid = nsp_oid;
	constants->install_nsp = MemoryContextStrdup(CacheMemoryContext, nsp_name);

	char *spatial_ref_sys_fullpath = quote_qualified_identifier(nsp_name, "spatial_ref_sys");
	constants->spatial_ref_sys = MemoryContextStrdup(CacheMemoryContext, spatial_ref_sys_fullpath);
	elog(DEBUG4, "%s: Spatial ref sys qualified as %s", __func__, spatial_ref_sys_fullpath);
	pfree(nsp_name);
	pfree(spatial_ref_sys_fullpath);

	/* Lookup all the type names in the context of the install schema */
	constants->geometry_oid = TypenameNspGetTypid("geometry", nsp_oid);
	constants->geography_oid = TypenameNspGetTypid("geography", nsp_oid);
	constants->box2df_oid = TypenameNspGetTypid("box2df", nsp_oid);
	constants->box3d_oid = TypenameNspGetTypid("box3d", nsp_oid);
	constants->gidx_oid = TypenameNspGetTypid("gidx", nsp_oid);
	constants->raster_oid = TypenameNspGetTypid("raster", nsp_oid);

	/* Done */
	return constants;
}

Oid
postgis_oid(postgisType typ)
{
	/* Use a schema qualified, cached lookup if we can */
	postgisConstants *cnsts = POSTGIS_CONSTANTS;
	if (cnsts)
	{
		switch (typ)
		{
		case GEOMETRYOID:
			return cnsts->geometry_oid;
		case GEOGRAPHYOID:
			return cnsts->geography_oid;
		case BOX3DOID:
			return cnsts->box3d_oid;
		case BOX2DFOID:
			return cnsts->box2df_oid;
		case GIDXOID:
			return cnsts->gidx_oid;
		case RASTEROID:
			return cnsts->raster_oid;
		case POSTGISNSPOID:
			return cnsts->install_nsp_oid;
		default:
			return InvalidOid;
		}
	}
	/* Fall back to a bare lookup and hope the type in is */
	/* the search_path */
	else
	{
		switch (typ)
		{
		case GEOMETRYOID:
			return TypenameGetTypid("geometry");
		case GEOGRAPHYOID:
			return TypenameGetTypid("geography");
		case BOX3DOID:
			return TypenameGetTypid("box3d");
		case BOX2DFOID:
			return TypenameGetTypid("box2df");
		case GIDXOID:
			return TypenameGetTypid("gidx");
		case RASTEROID:
			return TypenameGetTypid("raster");
		default:
			return InvalidOid;
		}
	}
}

void
postgis_initialize_cache()
{
	/* Cache the info if we don't already have it */
	if (!POSTGIS_CONSTANTS)
		POSTGIS_CONSTANTS = getPostgisConstants();
}

const char *
postgis_spatial_ref_sys()
{
	if (!POSTGIS_CONSTANTS)
		return NULL;
	return POSTGIS_CONSTANTS->spatial_ref_sys;
}

char *
postgis_prepare_xml_prefix(const text *prefix, const char *what)
{
	char *server_prefix = text_to_cstring(prefix);
	unsigned char *original_prefix = (unsigned char *)server_prefix;
	unsigned char *utf8_prefix =
	    pg_do_encoding_conversion(original_prefix, strlen(server_prefix), GetDatabaseEncoding(), PG_UTF8);
	char *result;

	if (!utf8_prefix)
		ereport(ERROR, (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("Invalid encoding in %s", what)));
	if (xmlValidateNCName(utf8_prefix, 0) != 0)
		ereport(ERROR, (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("Invalid XML name for %s", what)));
	if (utf8_prefix != original_prefix)
		pfree(utf8_prefix);
	result = palloc(strlen(server_prefix) + 2);
	strcpy(result, server_prefix);
	strcat(result, ":");
	pfree(server_prefix);
	return result;
}

char *
postgis_xml_escape_attr_value(const char *value)
{
	xmlChar *encoded = xmlEncodeSpecialChars(NULL, (const xmlChar *)value);
	char *result;
	if (!encoded)
		ereport(ERROR, (errcode(ERRCODE_OUT_OF_MEMORY), errmsg("Could not escape XML attribute value")));
	/* No PG_TRY here: see lwgeom_from_gml for why MinGW modules avoid it. */
	result = palloc(strlen((const char *)encoded) + 1);
	strcpy(result, (const char *)encoded);
	xmlFree(encoded);
	return result;
}

/****************************************************************************************/

/*
 * Error message parsing functions
 *
 * Produces nicely formatted messages for parser/unparser errors with optional HINT
 */

void
pg_parser_errhint(LWGEOM_PARSER_RESULT *lwg_parser_result)
{
	char *hintbuffer;

	/* Only display the parser position if the location is > 0; this provides a nicer output when the first token
	   within the input stream cannot be matched */
	if (lwg_parser_result->errlocation > 0)
	{
		/* Return a short copy of the input string truncated at the error location */
		hintbuffer = lwmessage_truncate(lwg_parser_result->wkinput,     /* wkt */
						lwg_parser_result->errlocation, /* errpos */
						40);                            /* maxlen */

		ereport(ERROR,
			(errmsg("%s", lwg_parser_result->message),
			 errhint("\"%s\" <-- parse error at position %d within geometry",
				 hintbuffer,
				 lwg_parser_result->errlocation)));
	}
	else
	{
		ereport(
		    ERROR,
		    (errmsg("%s", lwg_parser_result->message),
		     errhint("You must specify a valid OGC WKT geometry type such as POINT, LINESTRING or POLYGON")));
	}
}

static void *
pg_alloc(size_t size)
{
	void *result;

	CHECK_FOR_INTERRUPTS(); /* give interrupter a chance */

	POSTGIS_DEBUGF(5, "  pg_alloc(%d) called", (int)size);

	result = palloc(size);

	POSTGIS_DEBUGF(5, "  pg_alloc(%d) returning %p", (int)size, result);

	return result;
}

static void *
pg_realloc(void *mem, size_t size)
{
	void *result;

	CHECK_FOR_INTERRUPTS(); /* give interrupter a chance */

	POSTGIS_DEBUGF(5, "  pg_realloc(%p, %d) called", mem, (int)size);

	result = repalloc(mem, size);

	POSTGIS_DEBUGF(5, "  pg_realloc(%p, %d) returning %p", mem, (int)size, result);

	return result;
}

static void
pg_free(void *ptr)
{ pfree(ptr); }

static void pg_format_message(char *errmsg, size_t errmsg_size, const char *fmt, va_list ap)
    __attribute__((format(printf, 3, 0)));

static void
pg_format_message(char *errmsg, size_t errmsg_size, const char *fmt, va_list ap)
{
	int written = vsnprintf(errmsg, errmsg_size, fmt, ap);

	if (written < 0)
	{
		strlcpy(errmsg, "[error formatting PostGIS message]", errmsg_size);
		return;
	}

	if ((size_t)written >= errmsg_size)
	{
		const size_t suffix_size = strlen(PGC_ERRMSG_TRUNCATED);

		if (errmsg_size > suffix_size)
			memcpy(errmsg + errmsg_size - suffix_size - 1, PGC_ERRMSG_TRUNCATED, suffix_size + 1);
	}
}

static void pg_error(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));

static void
pg_error(const char *fmt, va_list ap)
{
	char errmsg[PGC_ERRMSG_MAXLEN + 1];

	/* liblwgeom can return NULL on cancellation. Let PostgreSQL report
	 * the interrupt before the caller reports the NULL as an error. */
	CHECK_FOR_INTERRUPTS();
	pg_format_message(errmsg, sizeof(errmsg), fmt, ap);
	ereport(ERROR, (errmsg_internal("%s", errmsg)));
}

static void pg_warning(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));

static void
pg_warning(const char *fmt, va_list ap)
{
	char errmsg[PGC_ERRMSG_MAXLEN + 1];

	pg_format_message(errmsg, sizeof(errmsg), fmt, ap);
	ereport(WARNING, (errmsg_internal("%s", errmsg)));
}

static void pg_notice(const char *fmt, va_list ap) __attribute__((format(printf, 1, 0)));

static void
pg_notice(const char *fmt, va_list ap)
{
	char errmsg[PGC_ERRMSG_MAXLEN + 1];

	pg_format_message(errmsg, sizeof(errmsg), fmt, ap);
	ereport(NOTICE, (errmsg_internal("%s", errmsg)));
}

static void pg_debug(int level, const char *fmt, va_list ap) __attribute__((format(printf, 2, 0)));

static void
pg_debug(int level, const char *fmt, va_list ap)
{
	char errmsg[PGC_ERRMSG_MAXLEN + 1];
	pg_format_message(errmsg, sizeof(errmsg), fmt, ap);
	int pglevel[6] = {NOTICE, DEBUG1, DEBUG2, DEBUG3, DEBUG4, DEBUG5};

	if (level >= 0 && level <= 5)
		ereport(pglevel[level], (errmsg_internal("%s", errmsg)));
	else
		ereport(DEBUG5, (errmsg_internal("%s", errmsg)));
}

void
pg_install_lwgeom_handlers(void)
{
	/* install PostgreSQL handlers */
	lwgeom_set_handlers(pg_alloc, pg_realloc, pg_free, pg_error, pg_notice);
	/*
	If you want to try with malloc:
	lwgeom_set_handlers(NULL, NULL, NULL, pg_error, pg_notice);
	*/
	lwgeom_set_debuglogger(pg_debug);
	lwgeom_register_stack_check_callback(check_stack_depth);
}

/**
 * Utility method to call the serialization and then set the
 * PgSQL varsize header appropriately with the serialized size.
 */
GSERIALIZED *
geography_serialize(LWGEOM *lwgeom)
{
	/** force to geodetic in case it's not **/
	lwgeom_set_geodetic(lwgeom, true);

	return geometry_serialize(lwgeom);
}

/**
 * Utility method to call the serialization and then set the
 * PgSQL varsize header appropriately with the serialized size.
 */
GSERIALIZED *
geometry_serialize(LWGEOM *lwgeom)
{
	size_t ret_size;
	GSERIALIZED *g;

	g = gserialized_from_lwgeom(lwgeom, &ret_size);
	SET_VARSIZE(g, ret_size);
	return g;
}

/*
 * Comparator for qsort.
 * We don't need to use the floating point macros in here, because this
 * is only going to be used in a place to affect the performance
 * of the index, not the correctness.
 */
int
pgis_compare_doubles(const void *a, const void *b)
{
	double x = *(const double *)a;
	double y = *(const double *)b;

	if (x == y)
		return 0;
	return (x > y) ? 1 : -1;
}

void
lwpgnotice(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);

	pg_notice(fmt, ap);

	va_end(ap);
}

void
lwpgwarning(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);

	pg_warning(fmt, ap);

	va_end(ap);
}

void
lwpgerror(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);

	pg_error(fmt, ap);

	va_end(ap);
	pg_unreachable();
}

/*
 * the bare comparison function for GUC names
 */
int
postgis_guc_name_compare(const char *namea, const char *nameb)
{
	/*
	 * The temptation to use strcasecmp() here must be resisted, because the
	 * array ordering has to remain stable across setlocale() calls. So, build
	 * our own with a simple ASCII-only downcasing.
	 */
	while (*namea && *nameb)
	{
		char cha = *namea++;
		char chb = *nameb++;

		if (cha >= 'A' && cha <= 'Z')
			cha += 'a' - 'A';
		if (chb >= 'A' && chb <= 'Z')
			chb += 'a' - 'A';
		if (cha != chb)
			return cha - chb;
	}
	if (*namea)
		return 1; /* a is longer */
	if (*nameb)
		return -1; /* b is longer */
	return 0;
}

/*
 * comparator for qsorting and bsearching guc_variables array
 */
int
postgis_guc_var_compare(const void *a, const void *b)
{
	const struct config_generic *confa = *(struct config_generic *const *)a;
	const struct config_generic *confb = *(struct config_generic *const *)b;

	return postgis_guc_name_compare(confa->name, confb->name);
}

/*
 * This is copied from the top half of the find_option function
 * in postgresql's guc.c. We search the guc_variables for our option.
 * Then we make sure it's not a placeholder. Only then are we sure
 * we have a potential conflict, of the sort experienced during an
 * extension upgrade.
 */
bool
postgis_guc_find_option(const char *name)
{
	struct config_generic *res;

#if POSTGIS_PGSQL_VERSION >= 160
	/* PG16 changed find_option() to take the name, not its address. */
	res = find_option(name, false, true, ERROR);
#else
	{
		const char **key = &name;
		struct config_generic **res_ptr = (struct config_generic **)bsearch((void *)&key,
										    (void *)get_guc_variables(),
										    GetNumConfigOptions(),
										    sizeof(struct config_generic *),
										    postgis_guc_var_compare);
		res = res_ptr ? *res_ptr : NULL;
	}
#endif

	/* Found nothing? Good */
	if (!res)
		return false;

	/* Hm, you found something, but maybe it's just a placeholder? */
	/* We'll consider a placehold a "not found" */
	if (res->flags & GUC_CUSTOM_PLACEHOLDER)
		return false;

	return true;
}

/*
 * Do two record types describe the same column layout?
 *
 * The cheap test is the (typeid, typmod) pair, and for the overwhelmingly
 * common case of one row type throughout a set that is all that runs.  It is
 * however stricter than it looks: a transient record type gets a typmod of
 * its own per RowExpr, and the comparison that hands them out also looks at
 * atttypmod and attcollation.  A UNION ALL whose branches differ only in a
 * column's typmod therefore produces two record typmods for rows that are
 * physically and semantically identical.
 *
 * So on a mismatch compare what actually matters to a caller that deforms a
 * tuple through a cached descriptor: the number of attributes and, per
 * attribute, its name, its type and its physical placement.
 */
static int
pg_rowtype_attr_id_cmp(const void *a, const void *b)
{
	const PostGISRowTypeAttrId *aa = (const PostGISRowTypeAttrId *)a;
	const PostGISRowTypeAttrId *bb = (const PostGISRowTypeAttrId *)b;
	return (aa->attnum > bb->attnum) - (aa->attnum < bb->attnum);
}

/*
 * Tracks aborted subtransactions in this backend so a rolled-back DDL
 * subtransaction that restores pg_attribute tuple identities cannot
 * refresh a cached PostGISRowTypeLayout against a surviving PL/pgSQL row.
 */
#define PG_ROWTYPE_SUBXACT_MAX_DEPTH 64
static uint64 pg_rowtype_attnum_inval_count = 0;
static uint64 pg_rowtype_ddl_subxact_abort_count = 0;
static uint64 pg_rowtype_subxact_attnum_start[PG_ROWTYPE_SUBXACT_MAX_DEPTH];
static int pg_rowtype_subxact_depth = 0;
static bool pg_rowtype_cb_registered = false;

static void
#if POSTGIS_PGSQL_VERSION >= 190
pg_rowtype_attnum_inval_callback(Datum arg, SysCacheIdentifier cacheid, uint32 hashvalue)
#else
pg_rowtype_attnum_inval_callback(Datum arg, int cacheid, uint32 hashvalue)
#endif
{
	(void)arg;
	(void)cacheid;
	(void)hashvalue;
	pg_rowtype_attnum_inval_count++;
}

static void
pg_rowtype_xact_callback(XactEvent event, void *arg)
{
	(void)arg;
	if (event == XACT_EVENT_COMMIT || event == XACT_EVENT_ABORT || event == XACT_EVENT_PARALLEL_COMMIT ||
	    event == XACT_EVENT_PARALLEL_ABORT)
		pg_rowtype_subxact_depth = 0;
}

static void
pg_rowtype_subxact_callback(SubXactEvent event, SubTransactionId mySubid, SubTransactionId parentSubid, void *arg)
{
	(void)mySubid;
	(void)parentSubid;
	(void)arg;
	if (event == SUBXACT_EVENT_START_SUB)
	{
		if (pg_rowtype_subxact_depth < PG_ROWTYPE_SUBXACT_MAX_DEPTH)
			pg_rowtype_subxact_attnum_start[pg_rowtype_subxact_depth] = pg_rowtype_attnum_inval_count;
		pg_rowtype_subxact_depth++;
	}
	else if (event == SUBXACT_EVENT_COMMIT_SUB)
	{
		if (pg_rowtype_subxact_depth > 0)
			pg_rowtype_subxact_depth--;
	}
	else if (event == SUBXACT_EVENT_ABORT_SUB)
	{
		if (pg_rowtype_subxact_depth == 0)
		{
			/* Started before callback registration: fail closed. */
			pg_rowtype_ddl_subxact_abort_count++;
		}
		else
		{
			pg_rowtype_subxact_depth--;
			if (pg_rowtype_subxact_depth >= PG_ROWTYPE_SUBXACT_MAX_DEPTH ||
			    pg_rowtype_attnum_inval_count != pg_rowtype_subxact_attnum_start[pg_rowtype_subxact_depth])
				pg_rowtype_ddl_subxact_abort_count++;
		}
	}
}

static PostGISRowTypeAttrId *
pg_rowtype_capture_attr_ids(Oid relid, int *out_count)
{
	CatCList *catlist;
	PostGISRowTypeAttrId *ids;
	int count = 0;

	*out_count = 0;
	if (!OidIsValid(relid))
		return NULL;

	catlist = SearchSysCacheList1(ATTNUM, ObjectIdGetDatum(relid));
	ids = palloc(sizeof(PostGISRowTypeAttrId) * catlist->n_members);
	for (int i = 0; i < catlist->n_members; i++)
	{
		HeapTuple tup = &catlist->members[i]->tuple;
		Form_pg_attribute att = (Form_pg_attribute)GETSTRUCT(tup);
		if (att->attnum <= 0)
			continue;
		ids[count].attnum = att->attnum;
		ids[count].ctid = tup->t_self;
		ids[count].raw_xmin = HeapTupleHeaderGetRawXmin(tup->t_data);
		ids[count].has_cmin = TransactionIdIsCurrentTransactionId(ids[count].raw_xmin);
		ids[count].raw_cmin =
		    ids[count].has_cmin ? HeapTupleHeaderGetRawCommandId(tup->t_data) : InvalidCommandId;
		count++;
	}
	ReleaseSysCacheList(catlist);

	if (count > 1)
		qsort(ids, count, sizeof(PostGISRowTypeAttrId), pg_rowtype_attr_id_cmp);
	*out_count = count;
	return ids;
}

static bool
pg_rowtype_attr_ids_match(const PostGISRowTypeLayout *expected)
{
	int count = 0;
	PostGISRowTypeAttrId *actual;
	bool ok = true;

	if (!OidIsValid(expected->typrelid) || expected->nattr_ids < 0)
		return false;

	actual = pg_rowtype_capture_attr_ids(expected->typrelid, &count);
	if (count != expected->nattr_ids)
		ok = false;
	for (int i = 0; ok && i < count; i++)
	{
		/* PG < 19 declares ItemPointerEquals() with non-const parameters. */
		PostGISRowTypeAttrId *e = &expected->attr_ids[i];
		PostGISRowTypeAttrId *a = &actual[i];
		if (e->attnum != a->attnum || !ItemPointerEquals(&e->ctid, &a->ctid) ||
		    !TransactionIdEquals(e->raw_xmin, a->raw_xmin))
			ok = false;
		else if (e->has_cmin != a->has_cmin || (e->has_cmin && e->raw_cmin != a->raw_cmin))
			ok = false;
	}
	if (actual)
		pfree(actual);
	return ok;
}

static bool
pg_rowtype_has_virtual_attr(TupleDesc td)
{
#ifdef ATTRIBUTE_GENERATED_VIRTUAL
	for (int i = 0; i < td->natts; i++)
	{
		if (TupleDescAttr(td, i)->attgenerated == ATTRIBUTE_GENERATED_VIRTUAL)
			return true;
	}
#else
	(void)td;
#endif
	return false;
}

/* Storage of a table; InvalidOid for composite types, views and partitioned tables. */
static Oid
pg_rowtype_relfilenode(Oid relid)
{
	Oid relfilenode = InvalidOid;
	HeapTuple tup = SearchSysCache1(RELOID, ObjectIdGetDatum(relid));
	if (HeapTupleIsValid(tup))
	{
		relfilenode = ((Form_pg_class)GETSTRUCT(tup))->relfilenode;
		ReleaseSysCache(tup);
	}
	return relfilenode;
}

void
pg_rowtype_layout_init(PostGISRowTypeLayout *layout, HeapTupleHeader row)
{
	Oid typeid = HeapTupleHeaderGetTypeId(row);
	int32 typmod = HeapTupleHeaderGetTypMod(row);
	TupleDesc td = lookup_rowtype_tupdesc(typeid, typmod);

	if (!pg_rowtype_cb_registered)
	{
		RegisterXactCallback(pg_rowtype_xact_callback, NULL);
		RegisterSubXactCallback(pg_rowtype_subxact_callback, NULL);
		CacheRegisterSyscacheCallback(ATTNUM, pg_rowtype_attnum_inval_callback, (Datum)0);
		pg_rowtype_cb_registered = true;
	}

	layout->typeid = typeid;
	layout->typrelid = InvalidOid;
	layout->relfilenode = InvalidOid;
	layout->typmod = typmod;
	layout->tupdesc_id = 0;
	layout->ddl_subxact_abort_count = pg_rowtype_ddl_subxact_abort_count;
	layout->nattr_ids = 0;
	layout->attr_ids = NULL;
	if (typeid != RECORDOID)
	{
		TypeCacheEntry *tc = lookup_type_cache(typeid, TYPECACHE_TUPDESC);
		layout->tupdesc_id = tc->tupDesc_identifier;
		layout->typrelid = tc->typrelid;
		layout->relfilenode =
		    pg_rowtype_has_virtual_attr(td) ? InvalidOid : pg_rowtype_relfilenode(tc->typrelid);
		layout->attr_ids = pg_rowtype_capture_attr_ids(tc->typrelid, &layout->nattr_ids);
	}
	/* Copy with constraints/defaults so atthasmissing stays intact with zero pins. */
	layout->tupdesc = CreateTupleDescCopyConstr(td);
	ReleaseTupleDesc(td);
}

bool
pg_rowtype_layout_matches(PostGISRowTypeLayout *expected, HeapTupleHeader row)
{
	Oid typeid = HeapTupleHeaderGetTypeId(row);
	int32 typmod = HeapTupleHeaderGetTypMod(row);
	TupleDesc actual;
	TypeCacheEntry *tc = NULL;
	bool matches = true;

	/*
	 * A named composite type (including table rowtypes) keeps its (typeid, typmod)
	 * across ALTER TYPE / ALTER TABLE. tupDesc_identifier also changes on benign
	 * relcache invalidations (ANALYZE, autovacuum, GRANT, CREATE INDEX CONCURRENTLY),
	 * so on an identifier change verify that the underlying pg_attribute tuple
	 * identities (ctid, raw_xmin, and same-tx raw_cmin) have not been rewritten,
	 * or for tables with physical storage and no virtual generated columns that
	 * relfilenode is unchanged, before comparing descriptors.
	 */
	if (typeid != RECORDOID && typeid == expected->typeid && typmod == expected->typmod)
	{
		tc = lookup_type_cache(typeid, TYPECACHE_TUPDESC);
		if (tc->tupDesc_identifier == expected->tupdesc_id)
			return true;
		if (pg_rowtype_ddl_subxact_abort_count != expected->ddl_subxact_abort_count ||
		    !OidIsValid(expected->typrelid) || tc->typrelid != expected->typrelid)
			return false;
		/*
		 * GRANT on a column and ALTER COLUMN ... SET STATISTICS rewrite the
		 * pg_attribute tuple too, and do not wait for readers of the table. They
		 * keep table storage, which a physical type change replaces; tables with
		 * virtual generated columns keep strict tuple-identity checking.
		 */
		if (!pg_rowtype_attr_ids_match(expected) &&
		    (!OidIsValid(expected->relfilenode) ||
		     pg_rowtype_relfilenode(expected->typrelid) != expected->relfilenode))
			return false;
	}
	else if (typeid != RECORDOID)
	{
		/* A different named rowtype may also have had its DDL rolled back. */
		if (pg_rowtype_ddl_subxact_abort_count != expected->ddl_subxact_abort_count)
			return false;
	}
	else if (typeid == expected->typeid && typmod == expected->typmod)
		return true;

	actual = lookup_rowtype_tupdesc(typeid, typmod);
	if (actual->natts != expected->tupdesc->natts)
		matches = false;

	for (int i = 0; matches && i < expected->tupdesc->natts; i++)
	{
		Form_pg_attribute att1 = TupleDescAttr(expected->tupdesc, i);
		Form_pg_attribute att2 = TupleDescAttr(actual, i);

		/* atttypmod and attcollation are deliberately not compared */
		if (att1->atttypid != att2->atttypid || att1->attisdropped != att2->attisdropped ||
		    att1->attlen != att2->attlen || att1->attbyval != att2->attbyval ||
		    att1->attalign != att2->attalign ||
		    strncmp(NameStr(att1->attname), NameStr(att2->attname), NAMEDATALEN) != 0)
			matches = false;
	}

	ReleaseTupleDesc(actual);

	if (matches && tc)
		expected->tupdesc_id = tc->tupDesc_identifier;

	return matches;
}

/* PgSQL 12+ still lacks 3-argument version of these functions */
Datum
CallerFInfoFunctionCall3(PGFunction func, FmgrInfo *flinfo, Oid collation, Datum arg1, Datum arg2, Datum arg3)
{
	LOCAL_FCINFO(fcinfo, 3);
	Datum result;

	InitFunctionCallInfoData(*fcinfo, flinfo, 3, collation, NULL, NULL);

	fcinfo->args[0].value = arg1;
	fcinfo->args[0].isnull = false;
	fcinfo->args[1].value = arg2;
	fcinfo->args[1].isnull = false;
	fcinfo->args[2].value = arg3;
	fcinfo->args[2].isnull = false;

	result = (*func)(fcinfo);

	/* Check for null result, since caller is clearly not expecting one */
	if (fcinfo->isnull)
		elog(ERROR, "function returned NULL");

	return result;
}

static void
pgis_xml_parse_cleanup_cb(void *arg)
{
	pgis_xml_parse_ctx *ctx = (pgis_xml_parse_ctx *)arg;

	if (ctx->release)
	{
		void (*release)(void *) = ctx->release;
		void *release_arg = ctx->arg;
		ctx->release = NULL;
		ctx->arg = NULL;
		release(release_arg);
	}
}

pgis_xml_parse_ctx *
pgis_xml_parse_begin(void)
{
	MemoryContext parse_ctx =
	    AllocSetContextCreate(CurrentMemoryContext, "XML parse context", ALLOCSET_DEFAULT_SIZES);
	pgis_xml_parse_ctx *ctx = MemoryContextAllocZero(parse_ctx, sizeof(*ctx));

	ctx->cb.func = pgis_xml_parse_cleanup_cb;
	ctx->cb.arg = ctx;
	ctx->parse_ctx = parse_ctx;
	ctx->caller_ctx = MemoryContextSwitchTo(parse_ctx);
	MemoryContextRegisterResetCallback(parse_ctx, &ctx->cb);
	return ctx;
}

void
pgis_xml_parse_set_cleanup(void *userdata, void (*release)(void *), void *arg)
{
	pgis_xml_parse_ctx *ctx = (pgis_xml_parse_ctx *)userdata;

	ctx->release = release;
	ctx->arg = arg;
}

GSERIALIZED *
pgis_xml_parse_finish(pgis_xml_parse_ctx *ctx, LWGEOM *geom)
{
	GSERIALIZED *result = NULL;

	MemoryContextSwitchTo(ctx->caller_ctx);
	if (geom)
		result = geometry_serialize(geom);
	MemoryContextDelete(ctx->parse_ctx);
	return result;
}
