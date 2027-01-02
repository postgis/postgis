/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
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

#ifndef _LWGEOM_PG_H
#define _LWGEOM_PG_H 1

#include <stdarg.h>

#include "postgres.h"
#include "fmgr.h"
#include "lib/stringinfo.h"
#include "access/htup.h"
#include "access/tupdesc.h"
#include "catalog/namespace.h" /* For TypenameGetTypid */
#include "catalog/pg_type_d.h" /* For TypenameGetTypid */
#include "utils/geo_decls.h"
#include "utils/lsyscache.h"
#include "utils/memutils.h"
#include "utils/syscache.h"
#include "utils/typcache.h"

#include "liblwgeom.h"

#if POSTGIS_PGSQL_VERSION > 150
#include "varatt.h"
#endif

/****************************************************************************************/

typedef enum
{
	GEOMETRYOID = 1,
	GEOGRAPHYOID,
	BOX3DOID,
	BOX2DFOID,
	GIDXOID,
	RASTEROID,
	POSTGISNSPOID
} postgisType;

typedef struct {
	Oid geometry_oid;
	Oid geography_oid;
	Oid box2df_oid;
	Oid box3d_oid;
	Oid gidx_oid;
	Oid raster_oid;
	Oid install_nsp_oid;
	char *install_nsp;
	char *spatial_ref_sys;
} postgisConstants;

/* Global to hold all the run-time constants */
extern postgisConstants *POSTGIS_CONSTANTS;

/* Infer the install location of postgis, and thus the namespace to use
 * when looking up the type name, and cache oids */
void postgis_initialize_cache(void);

/* Useful if postgis_initialize_cache() has been called before.
 * Otherwise it tries to do a bare lookup */
Oid postgis_oid(postgisType typ);

/* Returns the fully qualified, and properly quoted, identifier of spatial_ref_sys
 * Note that it's length can be up to strlen(schema) + "." + strlen("spatial_ref_sys") + NULL, i.e: 80 bytes
 * Only useful if postgis_initialize_cache has been called before. Otherwise returns "spatial_ref_sys"
 */
const char *postgis_spatial_ref_sys(void);

/* Validate a non-NULL, nonempty PostgreSQL text prefix and return its
 * server-encoded form with a trailing colon.  "what" names the argument in
 * the error message.
 */
char *postgis_prepare_xml_prefix(const text *prefix, const char *what);
char *postgis_xml_escape_attr_value(const char *value);

/****************************************************************************************/

/* Globals to hold GEOMETRYOID, GEOGRAPHYOID */
// extern Oid GEOMETRYOID;
// extern Oid GEOGRAPHYOID;
// Oid postgis_geometry_oid(void);
// Oid postgis_geography_oid(void);

/****************************************************************************************/

/* Install PostgreSQL handlers for liblwgeom use */
void pg_install_lwgeom_handlers(void);

/* Argument handling macros */
#define PG_GETARG_GSERIALIZED_P(varno) ((GSERIALIZED *)PG_DETOAST_DATUM(PG_GETARG_DATUM(varno)))

#define PG_GETARG_GSERIALIZED_P_COPY(varno) ((GSERIALIZED *)PG_DETOAST_DATUM_COPY(PG_GETARG_DATUM(varno)))

#define PG_GSERIALIZED_DATUM_NEEDS_DETOAST(datum) \
	(VARATT_IS_EXTENDED((datum)) || VARATT_IS_EXTERNAL((datum)) || VARATT_IS_COMPRESSED((datum)))

#if POSTGIS_PGSQL_VERSION >= 190
#define PG_GETARG_GSERIALIZED_HEADER(varno) \
	PG_GSERIALIZED_DATUM_NEEDS_DETOAST(DatumGetPointer(PG_GETARG_DATUM(varno))) \
	? ((GSERIALIZED *)PG_DETOAST_DATUM_SLICE(PG_GETARG_DATUM(varno), 0, gserialized_max_header_size())) \
	: ((GSERIALIZED *)(PG_GETARG_POINTER(varno)))
#else
#define PG_GETARG_GSERIALIZED_HEADER(varno) \
	PG_GSERIALIZED_DATUM_NEEDS_DETOAST(PG_GETARG_DATUM(varno)) \
	? ((GSERIALIZED *)PG_DETOAST_DATUM_SLICE(PG_GETARG_DATUM(varno), 0, gserialized_max_header_size())) \
	: ((GSERIALIZED *)(PG_GETARG_DATUM(varno)))
#endif

/* Debugging macros */
#if POSTGIS_DEBUG_LEVEL > 0

static inline int
postgis_debug_elevel(int level)
{ return (level < 1 || level > 5) ? DEBUG5 : (LOG - level); }

static inline bool
postgis_debug_start(int level)
{ return POSTGIS_DEBUG_LEVEL >= level && errstart(postgis_debug_elevel(level), TEXTDOMAIN); }

/* Display a simple message at NOTICE level */
/* from PgSQL utils/elog.h, LOG is 15, and DEBUG5 is 10 and everything else is in between */
#define POSTGIS_DEBUG(level, msg) \
	(postgis_debug_start((level)) ? (errmsg_internal("[%s:%s:%d] %s", __FILE__, __func__, __LINE__, (msg)), \
					 errfinish(__FILE__, __LINE__, __func__)) \
				      : (void)0)

/* Display a formatted message at NOTICE level (like printf, with variadic arguments) */
#define POSTGIS_DEBUGF(level, msg, ...) \
	(postgis_debug_start((level)) \
	     ? (errmsg_internal("[%s:%s:%d] " msg, __FILE__, __func__, __LINE__, __VA_ARGS__), \
		errfinish(__FILE__, __LINE__, __func__)) \
	     : (void)0)

#else /* POSTGIS_DEBUG_LEVEL */

/* Empty prototype that can be optimised away by the compiler for non-debug builds */
#define POSTGIS_DEBUG(level, msg) ((void)0)

/* Empty prototype that can be optimised away by the compiler for non-debug builds */
#define POSTGIS_DEBUGF(level, msg, ...) ((void)0)

#endif /* POSTGIS_DEBUG_LEVEL */

/*
 * GUC name search functions stolen from PostgreSQL to
 * support searching for already-defined GUC variables
 */
int postgis_guc_name_compare(const char *namea, const char *nameb);
int postgis_guc_var_compare(const void *a, const void *b);
bool postgis_guc_find_option(const char *name);

/*
 * Standard macro for reporting parser errors to PostgreSQL
 */

extern void pg_parser_errhint(LWGEOM_PARSER_RESULT *lwg_parser_result);

#define PG_PARSER_ERROR(lwg_parser_result) pg_parser_errhint(&(lwg_parser_result))

/* TODO: only cancel the interrupt if inside an outer call ? */
#define LWGEOM_INIT() lwgeom_cancel_interrupt()

/*
 * Free a detoasted copy when it differs from the original Datum pointer.
 * Based on PG_FREE_IF_COPY, accepting an explicit pointer and Datum.
 */
static inline void
postgis_free_if_copy_p(void *ptrsrc, Datum ptrori)
{
	if ((Pointer)ptrsrc != DatumGetPointer(ptrori))
		pfree(ptrsrc);
}

/**
 * Compare an incoming row's descriptor against the copied TupleDesc saved
 * from the first row of an aggregate.
 *
 * A record Datum carries a (typeid, typmod) pair that identifies its row type,
 * but two different pairs can still describe the very same columns: the typmod
 * of a transient record type is assigned per RowExpr, and the equality behind
 * it also takes atttypmod and attcollation into account, neither of which says
 * anything about how the tuple is laid out or read.  Conversely, a named
 * composite type keeps its (typeid, typmod) across ALTER TYPE, so callers must
 * compare against the copied TupleDesc rather than re-looking up the first
 * row's (typeid, typmod).
 */

/**
 * Utility method to call the serialization and then set the
 * PgSQL varsize header appropriately with the serialized size.
 */
GSERIALIZED *geometry_serialize(LWGEOM *lwgeom);

/**
 * Utility method to call the serialization and then set the
 * PgSQL varsize header appropriately with the serialized size.
 */
GSERIALIZED *geography_serialize(LWGEOM *lwgeom);

/**
 * Compare SRIDs of two GSERIALIZEDs and print informative error message if they differ.
 */
void gserialized_error_if_srid_mismatch(const GSERIALIZED *g1, const GSERIALIZED *g2, const char *funcname);

/**
 * Compare SRIDs of GSERIALIZEDs to reference and print informative error message if they differ.
 */
void gserialized_error_if_srid_mismatch_reference(const GSERIALIZED *g1, const int32_t srid, const char *funcname);

/**
 * Pull out a gbox bounding box as fast as possible.
 * Tries to read cached box from front of serialized vardata.
 * If no cached box, calculates box from scratch.
 * Fails on empty.
 */
int gserialized_datum_get_gbox_p(Datum gsdatum, GBOX *gbox);
int gserialized_datum_get_internals_p(Datum gsdatum, GBOX *gbox, lwflags_t *flags, uint8_t *type, int32_t *srid);

/* PG-exposed */
Datum BOX2D_same(PG_FUNCTION_ARGS);
Datum BOX2D_overlap(PG_FUNCTION_ARGS);
Datum BOX2D_overleft(PG_FUNCTION_ARGS);
Datum BOX2D_left(PG_FUNCTION_ARGS);
Datum BOX2D_right(PG_FUNCTION_ARGS);
Datum BOX2D_overright(PG_FUNCTION_ARGS);
Datum BOX2D_overbelow(PG_FUNCTION_ARGS);
Datum BOX2D_below(PG_FUNCTION_ARGS);
Datum BOX2D_above(PG_FUNCTION_ARGS);
Datum BOX2D_overabove(PG_FUNCTION_ARGS);
Datum BOX2D_contained(PG_FUNCTION_ARGS);
Datum BOX2D_contain(PG_FUNCTION_ARGS);
Datum BOX2D_intersects(PG_FUNCTION_ARGS);
Datum BOX2D_union(PG_FUNCTION_ARGS);

Datum LWGEOM_same(PG_FUNCTION_ARGS);

/** needed for SP-GiST support **/
Datum BOX3D_construct(PG_FUNCTION_ARGS);

Datum LWGEOM_to_BOX2DF(PG_FUNCTION_ARGS);
Datum LWGEOM_to_BOX3D(PG_FUNCTION_ARGS);
Datum BOX3D_contains(PG_FUNCTION_ARGS);
Datum BOX3D_contained(PG_FUNCTION_ARGS);
Datum BOX3D_overlaps(PG_FUNCTION_ARGS);
Datum BOX3D_same(PG_FUNCTION_ARGS);
Datum BOX3D_left(PG_FUNCTION_ARGS);
Datum BOX3D_overleft(PG_FUNCTION_ARGS);
Datum BOX3D_right(PG_FUNCTION_ARGS);
Datum BOX3D_overright(PG_FUNCTION_ARGS);
Datum BOX3D_below(PG_FUNCTION_ARGS);
Datum BOX3D_overbelow(PG_FUNCTION_ARGS);
Datum BOX3D_above(PG_FUNCTION_ARGS);
Datum BOX3D_overabove(PG_FUNCTION_ARGS);
Datum BOX3D_front(PG_FUNCTION_ARGS);
Datum BOX3D_overfront(PG_FUNCTION_ARGS);
Datum BOX3D_back(PG_FUNCTION_ARGS);
Datum BOX3D_overback(PG_FUNCTION_ARGS);
Datum BOX3D_distance(PG_FUNCTION_ARGS);

#define DatumGetBox3DP(X) ((BOX3D *)DatumGetPointer(X))
#define Box3DPGetDatum(X) PointerGetDatum(X)
#define PG_GETARG_BOX3D_P(n) DatumGetBox3DP(PG_GETARG_DATUM(n))
#define PG_RETURN_BOX3D_P(x) return Box3DPGetDatum(x)

Datum LWGEOM_force_2d(PG_FUNCTION_ARGS);
Datum LWGEOM_force_3dm(PG_FUNCTION_ARGS);
Datum LWGEOM_force_3dz(PG_FUNCTION_ARGS);
Datum LWGEOM_force_4d(PG_FUNCTION_ARGS);
Datum LWGEOM_force_collection(PG_FUNCTION_ARGS);
Datum LWGEOM_force_multi(PG_FUNCTION_ARGS);
Datum LWGEOM_force_curve(PG_FUNCTION_ARGS);

Datum LWGEOMFromEWKB(PG_FUNCTION_ARGS);
Datum LWGEOMFromTWKB(PG_FUNCTION_ARGS);

Datum LWGEOM_getBBOX(PG_FUNCTION_ARGS);
Datum LWGEOM_addBBOX(PG_FUNCTION_ARGS);
Datum LWGEOM_dropBBOX(PG_FUNCTION_ARGS);

void lwpgerror(const char *fmt, ...) __attribute__((format(printf, 1, 2))) __attribute__((noreturn));
void lwpgnotice(const char *fmt, ...) __attribute((format(printf, 1, 2)));
void lwpgwarning(const char *fmt, ...) __attribute((format(printf, 1, 2)));

int pgis_compare_doubles(const void *a, const void *b);

typedef struct PostGISRowTypeAttrId {
	int16 attnum;
	ItemPointerData ctid;
	TransactionId raw_xmin;
	CommandId raw_cmin;
	bool has_cmin;
} PostGISRowTypeAttrId;

typedef struct PostGISRowTypeLayout
{
	TupleDesc tupdesc;
	Oid typeid;
	Oid typrelid;
	Oid relfilenode;
	int32 typmod;
	uint64 tupdesc_id;
	uint64 ddl_subxact_abort_count;
	int nattr_ids;
	PostGISRowTypeAttrId *attr_ids;
} PostGISRowTypeLayout;

void pg_rowtype_layout_init(PostGISRowTypeLayout *layout, HeapTupleHeader row);
bool pg_rowtype_layout_matches(PostGISRowTypeLayout *expected, HeapTupleHeader row);

Datum CallerFInfoFunctionCall3(PGFunction func, FmgrInfo *flinfo, Oid collation, Datum arg1, Datum arg2, Datum arg3);

typedef struct {
	MemoryContextCallback cb;
	MemoryContext caller_ctx;
	MemoryContext parse_ctx;
	void (*release)(void *);
	void *arg;
} pgis_xml_parse_ctx;

pgis_xml_parse_ctx *pgis_xml_parse_begin(void);
void pgis_xml_parse_set_cleanup(void *userdata, void (*release)(void *), void *arg);
GSERIALIZED *pgis_xml_parse_finish(pgis_xml_parse_ctx *ctx, LWGEOM *geom);

#endif /* !defined _LWGEOM_PG_H */
