/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * Copyright (C) 2015-2026 Sandro Santilli <strk@kbt.io>
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "postgres.h"
#include "fmgr.h"
#include "miscadmin.h"      /* for CHECK_FOR_INTERRUPTS */
#include "c.h"              /* for UINT64_FORMAT and uint64 */
#include "common/shortest_dec.h"
#include "utils/acl.h"      /* for pg_class_aclcheck */
#include "utils/builtins.h" /* for cstring_to_text, pg_lltoa, pg_ulltoa_n */
#include "utils/elog.h"
#include "utils/lsyscache.h" /* for get_typlenbyvalalign */
#include "utils/memutils.h"  /* for transaction contexts */
#include "utils/hsearch.h"   /* for HTAB */
#include "utils/array.h"     /* for ArrayType */
#include "utils/acl.h"
#include "utils/fmgroids.h"
#include "utils/rls.h"
#include "utils/jsonb.h"
#include "utils/typcache.h"  /* for lookup_rowtype_tupdesc */
#include "catalog/namespace.h" /* for get_namespace_oid, LookupExplicitNamespace */
#include "catalog/pg_am_d.h"
#include "catalog/pg_authid.h"
#include "catalog/pg_class.h"
#include "catalog/pg_operator_d.h"
#include "catalog/pg_type.h"   /* for INT4OID, TEXTOID, REGCLASSOID */
#include "commands/extension.h" /* for creating_extension */
#include "lib/stringinfo.h"
#include "access/htup_details.h" /* for heap_form_tuple() */
#include "access/stratnum.h"     /* for RTOverlapStrategyNumber */
#include "access/xact.h"         /* for RegisterXactCallback */
#include "executor/executor.h"   /* for GetAttributeByName(), GetAttributeByNum */
#include "funcapi.h"             /* for FuncCallContext */
#include "executor/spi.h"        /* this is what you need to work with SPI */
#include "nodes/makefuncs.h"
#include "nodes/nodeFuncs.h"
#include "nodes/supportnodes.h"
#include "optimizer/clauses.h"
#include "optimizer/optimizer.h"
#include "parser/parsetree.h"
#include "parser/parse_func.h"
#include "utils/syscache.h"      /* for GetSysCacheOid2 */
#include "utils/guc.h"           /* for NewGUCNestLevel, set_config_option, AtEOXact_GUC */
#include "inttypes.h"            /* for PRId64 */
#include "../postgis_config.h"

#include "liblwgeom_internal.h" /* for gbox_clone */
#include "topo/liblwgeom_topo.h"
#include "topo/liblwgeom_topo_internal.h"
#include "topo/lwt_repair.h"
#include "topo/lwt_repair_patch.h"

/*#define POSTGIS_DEBUG_LEVEL 1*/
#include "lwgeom_log.h"
#include "lwgeom_pg.h"

#include <float.h>
#include <math.h>
#include <stdarg.h>

#ifndef __GNUC__
#define __attribute__ (x)
#endif

#define ABS(x) ((x) < 0 ? -(x) : (x))

#ifdef WIN32
#define LWTFMT_ELEMID "lld"
#else
#define LWTFMT_ELEMID PRId64
#endif

/*
 * This is required for builds against pgsql
 */
#ifdef PG_MODULE_MAGIC_EXT
PG_MODULE_MAGIC_EXT(.name = "postgis_topology", .version = POSTGIS_LIB_VERSION);
#else
PG_MODULE_MAGIC;
#endif

static LWT_BE_IFACE *be_iface;

/*
 * Private data we'll use for this backend
 */
typedef struct TOPOGEO_SPLIT_TRACKER {
	const LWT_BE_TOPOLOGY *target_topo;
	int target_topo_id;
	struct TOPOGEO_SPLIT_TRACKER *prev_tracker;
	LWT_EDGE_SPLIT_DETAIL *splits;
	uint32_t nsplits;
} TOPOGEO_SPLIT_TRACKER;

typedef struct TopoStateGuard {
	MemoryContextCallback cb;
	struct TopoStateGuard *prev;
	SubTransactionId subid;
	void (*restore)(struct TopoStateGuard *guard);
	bool active;
} TopoStateGuard;

#define MAXERRLEN 256
struct LWT_BE_DATA_T {
	char lastErrorMsg[MAXERRLEN];
	/*
	 * This flag will need to be set to false
	 * at top-level function enter and set true
	 * whenever an callback changes the data
	 * in the database.
	 * It will be used by SPI_execute calls to
	 * make sure to see any data change occurring
	 * during operations.
	 */
	bool data_changed;

	int topoLoadFailMessageFlavor; /* 0:sql, 1:AddPoint */
	TOPOGEO_SPLIT_TRACKER *split_tracker;
	TopoStateGuard *state_guards;
	const LWT_BE_TOPOLOGY *last_loaded_topo;
	bool batch_pivot_active;
	bool batch_pivot_inserted;
	const LWT_BE_TOPOLOGY *batch_pivot_topo;
	HTAB *batch_owned_edges;
	MemoryContext batch_owned_ctx;
};

static LWT_BE_DATA be_data;

struct LWT_BE_TOPOLOGY_T {
	LWT_BE_DATA *be_data;
	char *name;
	const char *quoted_name;
	char *base_quoted_name;
	char *table_prefix;
	int id;
	int32_t srid;
	double precision;
	int hasZ;
	bool usesLargeIDs;
	bool primitives_read_only;
	Oid geometryOID;
	char *postgis_schema;
};

static int cb_freeTopology(LWT_BE_TOPOLOGY *topo);

/* utility funx */

#define LWT_BE_INT64_BUFSIZE 32

static const char *
lwt_be_int64_to_str(int64 value, char *buf)
{
	pg_lltoa(value, buf);
	return buf;
}

static const char *
lwt_be_uint64_to_str(uint64 value, char *buf)
{
	int len = pg_ulltoa_n(value, buf);
	buf[len] = '\0';
	return buf;
}

static void
split_tracker_unlink(TOPOGEO_SPLIT_TRACKER *tracker)
{
	TOPOGEO_SPLIT_TRACKER **pp;

	if (!tracker)
		return;
	for (pp = &be_data.split_tracker; *pp; pp = &(*pp)->prev_tracker)
	{
		if (*pp == tracker)
		{
			*pp = tracker->prev_tracker;
			break;
		}
	}
	tracker->prev_tracker = NULL;
}

static void
split_tracker_destroy(TOPOGEO_SPLIT_TRACKER *tracker)
{
	if (!tracker)
		return;
	if (tracker->splits)
	{
		_lwt_FreeEdgeSplitDetails(tracker->splits, tracker->nsplits);
		tracker->splits = NULL;
	}
	tracker->nsplits = 0;
}

static void cberror(const LWT_BE_DATA *be, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void
cberror(const LWT_BE_DATA *be_in, const char *fmt, ...)
{
	LWT_BE_DATA *be = (LWT_BE_DATA *)be_in; /*const cast*/
	va_list ap;

	va_start(ap, fmt);

	vsnprintf(be->lastErrorMsg, MAXERRLEN, fmt, ap);
	be->lastErrorMsg[MAXERRLEN - 1] = '\0';

	va_end(ap);
}

static void
topology_primitives_required(void)
{ lwpgerror("Geometry cannot be represented using only existing topology primitives"); }

static bool
split_tracker_reject_reentrant(const LWT_BE_TOPOLOGY *topo)
{
	TOPOGEO_SPLIT_TRACKER *t;
	if (!topo || !topo->be_data)
		return false;
	for (t = topo->be_data->split_tracker; t; t = t->prev_tracker)
	{
		if (t->target_topo && t->target_topo_id == topo->id && t->target_topo != topo)
		{
			cberror(topo->be_data,
				"Re-entrant modification of topology \"%s\" during TopoGeo_AddLineStringDetails is not supported",
				topo->name);
			return true;
		}
	}
	return false;
}

/*
 * Resolve a component with the usual snapping code, but stop at the first
 * write when toTopoGeom may only reuse primitives. Reject the request for
 * a new edge ID here as well, since rolling back a write cannot undo nextval.
 * The split tracker reports a backend error to its caller as before.
 */
static bool
topology_write_rejected(const LWT_BE_TOPOLOGY *topo)
{
	if (topo->primitives_read_only)
		topology_primitives_required();
	return split_tracker_reject_reentrant(topo);
}

static void
_lwtype_upper_name(int type, char *buf, size_t buflen)
{
	char *ptr;
	snprintf(buf, buflen, "%s", lwtype_name(type));
	buf[buflen - 1] = '\0';
	ptr = buf;
	while (*ptr)
	{
		*ptr = pg_ascii_toupper(*ptr);
		++ptr;
	}
}

PG_FUNCTION_INFO_V1(AsTopoJSONRow);
Datum
AsTopoJSONRow(PG_FUNCTION_ARGS)
{
	Datum composite;
	HeapTupleHeader td;
	Oid tupType;
	int32 tupTypmod;
	TupleDesc tupdesc;
	HeapTupleData tmptup = {0};
	char *topogeom_column = NULL;
	Oid topo_nsp;
	Oid topogeom_oid;
	int topogeom_attnum = -1;
	bool wrong_type = false;
	Datum topogeom = 0;
	Datum values[2];
	Oid argtypes[2];
	char nulls[2] = {' ', ' '};
	bool isnull = true;
	int spi_result;
	text *result = NULL;
	MemoryContext oldcontext = CurrentMemoryContext;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	composite = PG_GETARG_DATUM(0);
	if (!PG_ARGISNULL(1))
	{
		topogeom_column = text_to_cstring(PG_GETARG_TEXT_PP(1));
		if (!topogeom_column[0])
		{
			pfree(topogeom_column);
			topogeom_column = NULL;
		}
	}

	topo_nsp = get_namespace_oid("topology", true);
	if (!OidIsValid(topo_nsp))
		ereport(ERROR, (errmsg("could not resolve topology schema")));

	topogeom_oid =
	    GetSysCacheOid2(TYPENAMENSP, Anum_pg_type_oid, CStringGetDatum("topogeometry"), ObjectIdGetDatum(topo_nsp));
	if (!OidIsValid(topogeom_oid))
		ereport(ERROR, (errmsg("could not resolve topology.TopoGeometry type")));

	td = DatumGetHeapTupleHeader(composite);
	tupType = HeapTupleHeaderGetTypeId(td);
	tupTypmod = HeapTupleHeaderGetTypMod(td);
	tupdesc = lookup_rowtype_tupdesc(tupType, tupTypmod);

	tmptup.t_len = HeapTupleHeaderGetDatumLength(td);
	ItemPointerSetInvalid(&tmptup.t_self);
	tmptup.t_tableOid = InvalidOid;
	tmptup.t_data = td;

	for (int i = 0; i < tupdesc->natts; i++)
	{
		Form_pg_attribute att = TupleDescAttr(tupdesc, i);

		if (att->attisdropped)
			continue;

		if (topogeom_column && strcmp(NameStr(att->attname), topogeom_column) != 0)
			continue;

		if (getBaseType(att->atttypid) == topogeom_oid)
		{
			topogeom_attnum = i + 1;
			topogeom = heap_getattr(&tmptup, topogeom_attnum, tupdesc, &isnull);
			break;
		}

		if (topogeom_column)
		{
			wrong_type = true;
			break;
		}
	}

	ReleaseTupleDesc(tupdesc);

	if (wrong_type)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("column \"%s\" is not of type topology.TopoGeometry", topogeom_column)));

	if (topogeom_attnum < 0)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 topogeom_column ? errmsg("topology.TopoGeometry column \"%s\" does not exist", topogeom_column)
					 : errmsg("record contains no topology.TopoGeometry column")));

	if (topogeom_column)
		pfree(topogeom_column);

	if (isnull)
		PG_RETURN_NULL();

	if (SPI_connect() != SPI_OK_CONNECT)
		elog(ERROR, "could not connect to SPI manager");

	values[0] = topogeom;
	argtypes[0] = topogeom_oid;
	argtypes[1] = REGCLASSOID;
	if (PG_ARGISNULL(2))
		nulls[1] = 'n';
	else
		values[1] = ObjectIdGetDatum(PG_GETARG_OID(2));

	spi_result = SPI_execute_with_args("SELECT topology.AsTopoJSON($1, $2)", 2, argtypes, values, nulls, false, 1);
	if (spi_result != SPI_OK_SELECT || SPI_processed != 1)
	{
		SPI_finish();
		elog(ERROR, "unexpected return (%d) from topology.AsTopoJSON", spi_result);
	}

	{
		Datum json_datum = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);

		if (!isnull)
		{
			MemoryContextSwitchTo(oldcontext);
			result = DatumGetTextPCopy(json_datum);
		}
	}

	SPI_finish();

	if (!result)
		PG_RETURN_NULL();

	PG_RETURN_TEXT_P(result);
}

/* Return an lwalloc'ed geometrical representation of the box */
static LWGEOM *
_box2d_to_lwgeom(const GBOX *bbox, int32_t srid)
{
	POINTARRAY *pa = ptarray_construct(0, 0, 2);
	POINT4D p;
	LWLINE *line;

	p.x = bbox->xmin;
	p.y = bbox->ymin;
	ptarray_set_point4d(pa, 0, &p);
	p.x = bbox->xmax;
	p.y = bbox->ymax;
	ptarray_set_point4d(pa, 1, &p);
	line = lwline_construct(srid, NULL, pa);
	return lwline_as_lwgeom(line);
}

/* Return lwalloc'ed hexwkb representation for a GBOX */
static char *
_box2d_to_hexwkb(const GBOX *bbox, int32_t srid)
{
	char *hex;
	LWGEOM *geom = _box2d_to_lwgeom(bbox, srid);
	hex = lwgeom_to_hexwkb_buffer(geom, WKT_EXTENDED);
	lwgeom_free(geom);
	return hex;
}

/* Backend callbacks */

static void
validate_topology_relations(const char *nspname)
{
	static const char *const relnames[] = {"edge_data", "node", "face", "relation"};
	Oid nspoid = get_namespace_oid(nspname, true);
	if (!OidIsValid(nspoid))
		return;
	for (size_t i = 0; i < lengthof(relnames); i++)
	{
		Oid relid = get_relname_relid(relnames[i], nspoid);
		char relkind;
		if (!OidIsValid(relid))
			continue;
		relkind = get_rel_relkind(relid);
		if (relkind != RELKIND_RELATION && relkind != RELKIND_PARTITIONED_TABLE)
			lwpgerror("Topology relation \"%s\".\"%s\" must be a table", nspname, relnames[i]);
	}
}

static char *
topology_postgis_schema_ident(void)
{
	Oid nsp_oid;
	char *schema;
	const char *ident;
	char *res;

	postgis_initialize_cache();
	nsp_oid = postgis_oid(POSTGISNSPOID);
	schema = OidIsValid(nsp_oid) ? get_namespace_name(nsp_oid) : NULL;
	if (!schema)
		lwpgerror("Cannot determine PostGIS schema");
	ident = quote_identifier(schema);
	res = pstrdup(ident);
	if (ident != schema)
		pfree(unconstify(char *, ident));
	pfree(schema);
	return res;
}

static void
topology_init_postgis_info(LWT_BE_TOPOLOGY *topo)
{
	validate_topology_relations(topo->name);
	topo->postgis_schema = topology_postgis_schema_ident();
	topo->geometryOID = postgis_oid(GEOMETRYOID);
	if (!OidIsValid(topo->geometryOID))
		lwpgerror("Cannot determine PostGIS geometry type OID");
}

static void
append_box2d_overlap(StringInfo sql, const LWT_BE_TOPOLOGY *topo, const char *col, const GBOX *box)
{
	char *hexbox = _box2d_to_hexwkb(box, topo->srid);
	appendStringInfo(
	    sql, "%s OPERATOR(%s.&&) '%s'::%s.geometry", col, topo->postgis_schema, hexbox, topo->postgis_schema);
	lwfree(hexbox);
}

static const char *
cb_lastErrorMessage(const LWT_BE_DATA *be)
{
	return be->lastErrorMsg;
}

static bool
prepare_kept_plan(SPIPlanPtr *plan, const char *sql, int nargs, Oid *argtypes, const LWT_BE_DATA *be)
{
	SPIPlanPtr prepared;

	if (*plan)
		return true;

	prepared = SPI_prepare(sql, nargs, argtypes);
	if (!prepared)
	{
		cberror(be, "unexpected return (%d) from query preparation: %s", SPI_result, sql);
		return false;
	}
	if (SPI_keepplan(prepared) != 0)
	{
		SPI_freeplan(prepared);
		cberror(be, "could not keep query plan: %s", sql);
		return false;
	}
	*plan = prepared;
	return true;
}

/* One bounded slot per fixed query. Check the live relation even after a
 * rollback, and the schema name too: a rename preserves the relation OID
 * but changes the SQL PostgreSQL will reparse on invalidation. */
typedef struct {
	const char *table;
	SPIPlanPtr plan;
	Oid relid;
	int topology_id;
	bool large_ids;
	bool busy;
	char name[NAMEDATALEN];
} TopologyPlan;

static int
execute_topology_plan(const LWT_BE_TOPOLOGY *topo,
		      TopologyPlan *slot,
		      const char *sql,
		      int nargs,
		      Oid *types,
		      Datum *values,
		      bool read_only,
		      long limit)
{
	MemoryContext context = CurrentMemoryContext;
	Oid relid;
	int result;

	/* A trigger must not evict a plan in use. Let the SQL parser truncate
	 * long schema identifiers, since topology metadata keeps the full name. */
	if (!slot || slot->busy || topo->table_prefix || strlen(topo->name) >= NAMEDATALEN)
	{
		result = SPI_execute_with_args(sql, nargs, types, values, NULL, read_only, limit);
		MemoryContextSwitchTo(context);
		return result;
	}

	/* Resolve pg_temp as the SQL parser does for a qualified table name. */
	relid = get_relname_relid(slot->table, LookupExplicitNamespace(topo->name, false));
	if (slot->plan && (!OidIsValid(relid) || slot->relid != relid || slot->topology_id != topo->id ||
			   slot->large_ids != topo->usesLargeIDs || strcmp(slot->name, topo->name) != 0))
	{
		SPI_freeplan(slot->plan);
		slot->plan = NULL;
	}
	slot->busy = true;
	PG_TRY();
	{
		if (!slot->plan)
		{
			if (!prepare_kept_plan(&slot->plan, sql, nargs, types, topo->be_data))
				lwpgerror("%s", cb_lastErrorMessage(topo->be_data));
			slot->relid = relid;
			slot->topology_id = topo->id;
			slot->large_ids = topo->usesLargeIDs;
			strlcpy(slot->name, topo->name, sizeof(slot->name));
		}
		result = SPI_execute_plan(slot->plan, values, NULL, read_only, limit);
	}
	PG_FINALLY();
	{
		slot->busy = false;
	}
	PG_END_TRY();
	MemoryContextSwitchTo(context);
	return result;
}

static int
execute_id_plan(const LWT_BE_TOPOLOGY *topo,
		TopologyPlan *slot,
		const char *sql,
		const LWT_ELEMID *ids,
		uint32_t nids,
		bool read_only,
		long limit)
{
	Oid types[3];
	Datum values[3];

	Assert(nids <= lengthof(values));
	for (uint32_t i = 0; i < nids; ++i)
	{
		/* Never truncate a bigint lookup to an unrelated int4 primitive. */
		bool wide = topo->usesLargeIDs || ids[i] < INT32_MIN || ids[i] > INT32_MAX;

		if (wide != topo->usesLargeIDs)
			slot = NULL;
		types[i] = wide ? INT8OID : INT4OID;
		values[i] = wide ? Int64GetDatum(ids[i]) : Int32GetDatum(ids[i]);
	}
	return execute_topology_plan(topo, slot, sql, nids, types, values, read_only, limit);
}

static int64
write_by_id(const LWT_BE_TOPOLOGY *topo,
	    TopologyPlan *slot,
	    const char *query,
	    const LWT_ELEMID *ids,
	    uint32_t nids,
	    int expected)
{
	char *sql = psprintf(query, topo->quoted_name, topo->id);
	int result = execute_id_plan(topo, slot, sql, ids, nids, false, 0);

	if (result != expected)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", result, sql);
		pfree(sql);
		return -1;
	}
	pfree(sql);
	if (SPI_processed)
		topo->be_data->data_changed = true;
	return SPI_processed;
}

static LWT_BE_TOPOLOGY *
cb_loadTopologyByName(const LWT_BE_DATA *be, const char *name)
{
	int spi_result;
	const char *sql;
	Datum dat;
	bool isnull;
	LWT_BE_TOPOLOGY *topo;
	MemoryContext oldcontext = CurrentMemoryContext;
	Datum values[1];
	Oid argtypes[1];
	static SPIPlanPtr plan = NULL;

	argtypes[0] = CSTRINGOID;
	sql =
	    "SELECT id,srid,precision,hasz,useslargeids "
	    "FROM topology.topology WHERE name = $1::varchar";
	if (!prepare_kept_plan(&plan, sql, 1, argtypes, be))
		return NULL;

	/* execute */
	values[0] = CStringGetDatum(name);
	spi_result = SPI_execute_plan(plan, values, NULL, !be->data_changed, 1);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(be, "unexpected return (%d) from query execution: %s", spi_result, sql);
		return NULL;
	}
	if (!SPI_processed)
	{
		if (be->topoLoadFailMessageFlavor == 1)
		{
			cberror(be, "No topology with name \"%s\" in topology.topology", name);
		}
		else
		{
			cberror(be, "SQL/MM Spatial exception - invalid topology name");
		}
		return NULL;
	}
	if (SPI_processed > 1)
	{
		cberror(be, "multiple topologies named '%s' were found", name);
		return NULL;
	}

	topo = palloc(sizeof(LWT_BE_TOPOLOGY));
	topo->be_data = (LWT_BE_DATA *)be; /* const cast.. */
	topo->name = pstrdup(name);
	topo->quoted_name = quote_identifier(topo->name);
	topo->base_quoted_name = NULL;
	topo->table_prefix = NULL;
	topo->hasZ = 0;
	topo->usesLargeIDs = false;
	topo->primitives_read_only = false;

	dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
	if (isnull)
	{
		cberror(be, "Topology '%s' has null identifier", name);
		SPI_freetuptable(SPI_tuptable);
		return NULL;
	}
	topo->id = DatumGetInt32(dat);

	dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 2, &isnull);
	if (isnull)
	{
		cberror(be, "Topology '%s' has null SRID", name);
		SPI_freetuptable(SPI_tuptable);
		return NULL;
	}
	topo->srid = DatumGetInt32(dat);
	if (topo->srid < 0)
	{
		lwnotice(
		    "Topology SRID value %d converted to "
		    "the officially unknown SRID value %d",
		    topo->srid,
		    SRID_UNKNOWN);
		topo->srid = SRID_UNKNOWN;
	}

	dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 3, &isnull);
	if (isnull)
	{
		lwnotice("Topology '%s' has null precision, taking as 0", name);
		topo->precision = 0; /* TODO: should this be -1 instead ? */
	}
	else
	{
		topo->precision = DatumGetFloat8(dat);
	}

	dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 4, &isnull);
	if (!isnull)
	{
		topo->hasZ = DatumGetBool(dat);
	}

	dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 5, &isnull);
	if (!isnull)
	{
		topo->usesLargeIDs = DatumGetBool(dat);
	}

	POSTGIS_DEBUGF(1,
		       "cb_loadTopologyByName: topo '%s' has "
		       "id %d, srid %d, precision %g",
		       name,
		       topo->id,
		       topo->srid,
		       topo->precision);

	SPI_freetuptable(SPI_tuptable);

	topology_init_postgis_info(topo);

	((LWT_BE_DATA *)be)->last_loaded_topo = topo;

	return topo;
}

static int32_t
lwt_RecordGetRequiredInt32(HeapTupleHeader rec, const char *col, LWT_BE_TOPOLOGY *be_topo, const char *label)
{
	bool isnull;
	Datum dat = GetAttributeByName(rec, col, &isnull);
	if (isnull)
	{
		char *toponame = pstrdup(be_topo->name);
		cb_freeTopology(be_topo);
		lwpgerror("Topology record \"%s\" has null %s", toponame, label);
	}
	return DatumGetInt32(dat);
}

static LWT_TOPOLOGY *
lwt_LoadTopologyByRecord(HeapTupleHeader rec)
{
	Datum dat;
	bool isnull;
	LWT_BE_TOPOLOGY *be_topo;
	LWT_TOPOLOGY *topo;

	be_topo = palloc0(sizeof(LWT_BE_TOPOLOGY));
	be_topo->be_data = &be_data;

	dat = GetAttributeByName(rec, "name", &isnull);
	if (isnull)
	{
		pfree(be_topo);
		lwpgerror("Topology record has null name");
		return NULL;
	}
	be_topo->name = TextDatumGetCString(dat);
	be_topo->quoted_name = quote_identifier(be_topo->name);
	if (be_topo->name[0] == '\0')
	{
		cb_freeTopology(be_topo);
		lwpgerror("Topology record has empty name");
		return NULL;
	}

	be_topo->id = lwt_RecordGetRequiredInt32(rec, "id", be_topo, "identifier");
	be_topo->srid = lwt_RecordGetRequiredInt32(rec, "srid", be_topo, "SRID");
	if (be_topo->srid < 0)
	{
		lwnotice(
		    "Topology SRID value %d converted to "
		    "the officially unknown SRID value %d",
		    be_topo->srid,
		    SRID_UNKNOWN);
		be_topo->srid = SRID_UNKNOWN;
	}

	dat = GetAttributeByName(rec, "precision", &isnull);
	if (isnull)
	{
		lwnotice("Topology record \"%s\" has null precision, taking as 0", be_topo->name);
		be_topo->precision = 0;
	}
	else
	{
		be_topo->precision = DatumGetFloat8(dat);
	}

	dat = GetAttributeByName(rec, "hasz", &isnull);
	if (!isnull)
	{
		be_topo->hasZ = DatumGetBool(dat);
	}

	dat = GetAttributeByName(rec, "useslargeids", &isnull);
	if (!isnull)
	{
		be_topo->usesLargeIDs = DatumGetBool(dat);
	}

	topology_init_postgis_info(be_topo);

	topo = lwalloc(sizeof(LWT_TOPOLOGY));
	topo->be_iface = be_iface;
	topo->be_topo = be_topo;
	topo->srid = be_topo->srid;
	topo->hasZ = be_topo->hasZ;
	topo->precision = be_topo->precision;

	POSTGIS_DEBUGF(1,
		       "lwt_LoadTopologyByRecord: topo '%s' has "
		       "id %d, srid %d, precision %g",
		       be_topo->name,
		       be_topo->id,
		       be_topo->srid,
		       be_topo->precision);

	be_data.last_loaded_topo = be_topo;

	return topo;
}

static void
acquire_topology_write_lock(const LWT_BE_TOPOLOGY *be_topo)
{
	StringInfoData sql;
	int spi_result;

	if (XactReadOnly)
		return;

	if (SPI_connect() != SPI_OK_CONNECT)
	{
		lwpgerror("acquire_topology_write_lock: Could not connect to SPI");
		return;
	}

	initStringInfo(&sql);
	appendStringInfo(&sql, "SELECT 1 FROM %s.face WHERE face_id = 0 FOR NO KEY UPDATE", be_topo->quoted_name);

	/* read_only = false so FOR NO KEY UPDATE takes a fresh post-lock snapshot. */
	spi_result = SPI_execute(sql.data, false, 1);
	pfree(sql.data);
	if (spi_result != SPI_OK_SELECT)
	{
		SPI_finish();
		lwpgerror(
		    "acquire_topology_write_lock: unexpected return (%d) locking %s.face", spi_result, be_topo->name);
		return;
	}
	if (SPI_processed != 1)
	{
		SPI_finish();
		lwpgerror("Topology \"%s\" is missing universal face 0", be_topo->name);
		return;
	}

	SPI_finish();
	be_topo->be_data->data_changed = true;
}

static LWT_TOPOLOGY *
lwt_LoadTopologyForWrite(LWT_BE_IFACE *iface, const char *toponame)
{
	LWT_TOPOLOGY *topo = lwt_LoadTopology(iface, toponame);

	if (!topo)
		return NULL;

	if (XactReadOnly)
		return topo;

	acquire_topology_write_lock(topo->be_topo);

	/*
	 * Reload metadata after acquiring the lock so READ COMMITTED callers
	 * observe concurrent DDL/SRID updates and subsequent SPI reads take
	 * a fresh post-lock snapshot.
	 */
	lwt_FreeTopology(topo);
	be_data.last_loaded_topo = NULL;
	return lwt_LoadTopology(iface, toponame);
}

static LWT_TOPOLOGY *
lwt_LoadTopologyArg(FunctionCallInfo fcinfo, bool topology_record)
{
	if (topology_record)
	{
		HeapTupleHeader rec = PG_GETARG_HEAPTUPLEHEADER(0);
		LWT_TOPOLOGY *topo = lwt_LoadTopologyByRecord(rec);
		PG_FREE_IF_COPY(rec, 0);
		return topo;
	}
	else
	{
		text *toponame_text = PG_GETARG_TEXT_P(0);
		char *toponame = text_to_cstring(toponame_text);
		LWT_TOPOLOGY *topo;
		PG_FREE_IF_COPY(toponame_text, 0);
		topo = lwt_LoadTopology(be_iface, toponame);
		pfree(toponame);
		return topo;
	}
}

static char *
read_topology_table_prefix(FunctionCallInfo fcinfo, int arg)
{
	text *value;
	const char *bytes;
	size_t len;
	char *prefix = NULL;

	if (PG_NARGS() <= arg || PG_ARGISNULL(arg))
		return NULL;

	value = PG_GETARG_TEXT_PP(arg);
	bytes = VARDATA_ANY(value);
	len = VARSIZE_ANY_EXHDR(value);

	if (len > 63)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("Topology table prefix exceeds 63 bytes")));

	for (size_t i = 0; i < len; i++)
	{
		char c = bytes[i];
		if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
			ereport(
			    ERROR,
			    (errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			     errmsg(
				 "Topology table prefix must contain only lowercase ASCII letters, digits and underscores")));
	}

	/* Prevent PostgreSQL from truncating the composed table name. */
	if (len > NAMEDATALEN - sizeof("edge_data"))
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("Topology table prefix leaves no room for the table name")));

	if (len)
		prefix = pnstrdup(bytes, len);
	PG_FREE_IF_COPY(value, arg);
	return prefix;
}

static void
topo_state_guard_unlink(TopoStateGuard *guard)
{
	TopoStateGuard **pp;

	for (pp = &be_data.state_guards; *pp; pp = &(*pp)->prev)
	{
		if (*pp == guard)
		{
			*pp = guard->prev;
			guard->prev = NULL;
			return;
		}
	}
}

static void
topo_state_guard_cancel(TopoStateGuard *guard)
{
	if (!guard->active)
		return;
	guard->active = false;
	topo_state_guard_unlink(guard);
}

static void
topo_state_guard_finish(TopoStateGuard *guard)
{
	if (!guard->active)
		return;
	guard->active = false;
	topo_state_guard_unlink(guard);
	guard->restore(guard);
}

static void
topo_state_guard_mem_cleanup(void *arg)
{ topo_state_guard_finish((TopoStateGuard *)arg); }

static void
topo_state_guard_push(TopoStateGuard *guard, MemoryContext ctx, void (*restore)(TopoStateGuard *))
{
	guard->cb.func = topo_state_guard_mem_cleanup;
	guard->cb.arg = guard;
	guard->prev = be_data.state_guards;
	guard->subid = GetCurrentSubTransactionId();
	guard->restore = restore;
	guard->active = true;
	be_data.state_guards = guard;
	MemoryContextRegisterResetCallback(ctx, &guard->cb);
}

typedef struct {
	TopoStateGuard base;
	const LWT_BE_TOPOLOGY *previous_topo;
	int previous_flavor;
} LoadTopologyArgGuard;

static void
load_topology_arg_restore(TopoStateGuard *base)
{
	LoadTopologyArgGuard *guard = (LoadTopologyArgGuard *)base;

	be_data.topoLoadFailMessageFlavor = guard->previous_flavor;
	be_data.last_loaded_topo = guard->previous_topo;
}

/* These read-only entry points do not publish a loaded topology to the split tracker. */
static LWT_TOPOLOGY *
load_read_topology_arg(FunctionCallInfo fcinfo, bool topology_record, int prefix_arg, int fail_flavor)
{
	char *prefix = topology_record ? read_topology_table_prefix(fcinfo, prefix_arg) : NULL;
	const LWT_BE_TOPOLOGY *previous_topo = be_data.last_loaded_topo;
	int previous_flavor = be_data.topoLoadFailMessageFlavor;
	LWT_TOPOLOGY *topo = NULL;
	LoadTopologyArgGuard *guard;

	guard = palloc(sizeof(*guard));
	guard->previous_topo = previous_topo;
	guard->previous_flavor = previous_flavor;
	topo_state_guard_push(&guard->base, CurrentMemoryContext, load_topology_arg_restore);

	if (!topology_record)
		be_data.topoLoadFailMessageFlavor = fail_flavor;
	topo = lwt_LoadTopologyArg(fcinfo, topology_record);

	topo_state_guard_finish(&guard->base);

	if (topo && prefix)
	{
		LWT_BE_TOPOLOGY *be_topo = topo->be_topo;

		/* The record names the live topology. Only the overlay is temporary. */
		be_topo->base_quoted_name = pstrdup(be_topo->quoted_name);
		if (be_topo->quoted_name != be_topo->name)
			pfree((char *)be_topo->quoted_name);
		be_topo->quoted_name = pstrdup("pg_temp");
		be_topo->table_prefix = prefix;
	}
	else if (prefix)
		pfree(prefix);
	return topo;
}

static const char *
topology_table_prefix(const LWT_BE_TOPOLOGY *topo)
{ return topo->table_prefix ? topo->table_prefix : ""; }

static LWT_TOPOLOGY *
lwt_LoadTopologyArgForWrite(FunctionCallInfo fcinfo, bool topology_record)
{
	if (topology_record)
	{
		HeapTupleHeader rec = PG_GETARG_HEAPTUPLEHEADER(0);
		LWT_TOPOLOGY *topo = lwt_LoadTopologyByRecord(rec);
		PG_FREE_IF_COPY(rec, 0);
		if (topo)
			acquire_topology_write_lock(topo->be_topo);
		return topo;
	}
	else
	{
		text *toponame_text = PG_GETARG_TEXT_P(0);
		char *toponame = text_to_cstring(toponame_text);
		LWT_TOPOLOGY *topo;
		PG_FREE_IF_COPY(toponame_text, 0);
		topo = lwt_LoadTopologyForWrite(be_iface, toponame);
		pfree(toponame);
		return topo;
	}
}

static int
cb_topoGetSRID(const LWT_BE_TOPOLOGY *topo)
{
	return topo->srid;
}

static int
cb_topoHasZ(const LWT_BE_TOPOLOGY *topo)
{
	return topo->hasZ;
}

static LWT_TOPOLOGY *
load_topology_for_geom_check(LWT_TOPOLOGY *topo, const GSERIALIZED *geom, LWGEOM *lwgeom)
{
	int32_t geom_srid;
	int32_t topo_srid;

	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		if (lwgeom)
			lwgeom_free(lwgeom);
		SPI_finish();
		return NULL;
	}

	geom_srid = gserialized_get_srid(geom);
	topo_srid = lwt_GetTopologySRID(topo);
	if (geom_srid != topo_srid)
	{
		if (lwgeom)
			lwgeom_free(lwgeom);
		lwt_FreeTopology(topo);
		SPI_finish();
		lwpgerror("Geometry SRID (%d) does not match topology SRID (%d)", geom_srid, topo_srid);
	}

	return topo;
}

static LWT_TOPOLOGY *
load_topology_for_geom_write(char *toponame, const GSERIALIZED *geom, LWGEOM *lwgeom, int fail_flavor)
{
	LWT_TOPOLOGY *topo;
	int pre = be_data.topoLoadFailMessageFlavor;

	be_data.topoLoadFailMessageFlavor = fail_flavor;
	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	be_data.topoLoadFailMessageFlavor = pre;
	pfree(toponame);

	return load_topology_for_geom_check(topo, geom, lwgeom);
}

static LWT_TOPOLOGY *
load_topology_arg_for_geom(FunctionCallInfo fcinfo,
			   bool topology_record,
			   const GSERIALIZED *geom,
			   LWGEOM *lwgeom,
			   int fail_flavor)
{
	LWT_TOPOLOGY *topo;
	int pre = be_data.topoLoadFailMessageFlavor;

	be_data.topoLoadFailMessageFlavor = fail_flavor;
	topo = lwt_LoadTopologyArg(fcinfo, topology_record);
	be_data.topoLoadFailMessageFlavor = pre;

	return load_topology_for_geom_check(topo, geom, lwgeom);
}

static LWT_TOPOLOGY *
load_topology_arg_for_geom_write(FunctionCallInfo fcinfo,
				 bool topology_record,
				 const GSERIALIZED *geom,
				 LWGEOM *lwgeom,
				 int fail_flavor)
{
	LWT_TOPOLOGY *topo;
	int pre = be_data.topoLoadFailMessageFlavor;

	be_data.topoLoadFailMessageFlavor = fail_flavor;
	topo = lwt_LoadTopologyArgForWrite(fcinfo, topology_record);
	be_data.topoLoadFailMessageFlavor = pre;

	return load_topology_for_geom_check(topo, geom, lwgeom);
}

static double
cb_topoGetPrecision(const LWT_BE_TOPOLOGY *topo)
{
	return topo->precision;
}

static int
cb_freeTopology(LWT_BE_TOPOLOGY *topo)
{
	if (topo->be_data && topo->be_data->last_loaded_topo == topo)
		topo->be_data->last_loaded_topo = NULL;
	if (topo->table_prefix)
		pfree(topo->table_prefix);
	if (topo->base_quoted_name)
		pfree(topo->base_quoted_name);
	if (topo->postgis_schema)
		pfree(topo->postgis_schema);
	if (topo->quoted_name != topo->name)
		pfree((char *)topo->quoted_name);
	pfree(topo->name);
	pfree(topo);
	return 1;
}

static void
addEdgeFields(StringInfo str, int fields, int fullEdgeData)
{
	const char *sep = "";

	if (fields & LWT_COL_EDGE_EDGE_ID)
	{
		appendStringInfoString(str, "edge_id");
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_START_NODE)
	{
		appendStringInfo(str, "%sstart_node", sep);
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_END_NODE)
	{
		appendStringInfo(str, "%send_node", sep);
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_FACE_LEFT)
	{
		appendStringInfo(str, "%sleft_face", sep);
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_FACE_RIGHT)
	{
		appendStringInfo(str, "%sright_face", sep);
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_NEXT_LEFT)
	{
		appendStringInfo(str, "%snext_left_edge", sep);
		if (fullEdgeData)
			appendStringInfoString(str, ", abs_next_left_edge");
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_NEXT_RIGHT)
	{
		appendStringInfo(str, "%snext_right_edge", sep);
		if (fullEdgeData)
			appendStringInfoString(str, ", abs_next_right_edge");
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_GEOM)
	{
		appendStringInfo(str, "%sgeom", sep);
	}
}

/* Add edge values in text form, include the parens */
static void
addEdgeValues(StringInfo str, const LWT_ISO_EDGE *edge, int fields, int fullEdgeData, const char *pg_schema)
{
	char *hexewkb;
	const char *sep = "";

	appendStringInfoChar(str, '(');
	if (fields & LWT_COL_EDGE_EDGE_ID)
	{
		if (edge->edge_id != -1)
			appendStringInfo(str, "%" LWTFMT_ELEMID, edge->edge_id);
		else
			appendStringInfoString(str, "DEFAULT");
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_START_NODE)
	{
		appendStringInfo(str, "%s%" LWTFMT_ELEMID, sep, edge->start_node);
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_END_NODE)
	{
		appendStringInfo(str, "%s%" LWTFMT_ELEMID, sep, edge->end_node);
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_FACE_LEFT)
	{
		appendStringInfo(str, "%s%" LWTFMT_ELEMID, sep, edge->face_left);
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_FACE_RIGHT)
	{
		appendStringInfo(str, "%s%" LWTFMT_ELEMID, sep, edge->face_right);
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_NEXT_LEFT)
	{
		appendStringInfo(str, "%s%" LWTFMT_ELEMID, sep, edge->next_left);
		if (fullEdgeData)
			appendStringInfo(str, ",%" LWTFMT_ELEMID, ABS(edge->next_left));
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_NEXT_RIGHT)
	{
		appendStringInfo(str, "%s%" LWTFMT_ELEMID, sep, edge->next_right);
		if (fullEdgeData)
			appendStringInfo(str, ",%" LWTFMT_ELEMID, ABS(edge->next_right));
		sep = ",";
	}
	if (fields & LWT_COL_EDGE_GEOM)
	{
		if (edge->geom)
		{
			hexewkb = lwgeom_to_hexwkb_buffer(lwline_as_lwgeom(edge->geom), WKB_EXTENDED);
			appendStringInfo(str, "%s'%s'::%s.geometry", sep, hexewkb, pg_schema);
			lwfree(hexewkb);
		}
		else
		{
			appendStringInfo(str, "%snull", sep);
		}
	}
	appendStringInfoChar(str, ')');
}

enum UpdateType
{
	updSet,
	updSel,
	updNot
};

static void
addEdgeUpdate(StringInfo str,
	      const LWT_ISO_EDGE *edge,
	      int fields,
	      int fullEdgeData,
	      enum UpdateType updType,
	      const char *pg_schema)
{
	const char *sep = "";
	const char *sep1;
	const char *op;
	char *hexewkb;

	switch (updType)
	{
	case updSet:
		op = "=";
		sep1 = ",";
		break;
	case updSel:
		op = "=";
		sep1 = " AND ";
		break;
	case updNot:
	default:
		op = "!=";
		sep1 = " AND ";
		break;
	}

	if (fields & LWT_COL_EDGE_EDGE_ID)
	{
		appendStringInfoString(str, "edge_id ");
		appendStringInfo(str, "%s %" LWTFMT_ELEMID, op, edge->edge_id);
		sep = sep1;
	}
	if (fields & LWT_COL_EDGE_START_NODE)
	{
		appendStringInfo(str, "%sstart_node ", sep);
		appendStringInfo(str, "%s %" LWTFMT_ELEMID, op, edge->start_node);
		sep = sep1;
	}
	if (fields & LWT_COL_EDGE_END_NODE)
	{
		appendStringInfo(str, "%send_node", sep);
		appendStringInfo(str, "%s %" LWTFMT_ELEMID, op, edge->end_node);
		sep = sep1;
	}
	if (fields & LWT_COL_EDGE_FACE_LEFT)
	{
		appendStringInfo(str, "%sleft_face", sep);
		appendStringInfo(str, "%s %" LWTFMT_ELEMID, op, edge->face_left);
		sep = sep1;
	}
	if (fields & LWT_COL_EDGE_FACE_RIGHT)
	{
		appendStringInfo(str, "%sright_face", sep);
		appendStringInfo(str, "%s %" LWTFMT_ELEMID, op, edge->face_right);
		sep = sep1;
	}
	if (fields & LWT_COL_EDGE_NEXT_LEFT)
	{
		appendStringInfo(str, "%snext_left_edge", sep);
		appendStringInfo(str, "%s %" LWTFMT_ELEMID, op, edge->next_left);
		sep = sep1;
		if (fullEdgeData)
		{
			appendStringInfo(str, "%s abs_next_left_edge", sep);
			appendStringInfo(str, "%s %" LWTFMT_ELEMID, op, ABS(edge->next_left));
		}
	}
	if (fields & LWT_COL_EDGE_NEXT_RIGHT)
	{
		appendStringInfo(str, "%snext_right_edge", sep);
		appendStringInfo(str, "%s %" LWTFMT_ELEMID, op, edge->next_right);
		sep = sep1;
		if (fullEdgeData)
		{
			appendStringInfo(str, "%s abs_next_right_edge", sep);
			appendStringInfo(str, "%s %" LWTFMT_ELEMID, op, ABS(edge->next_right));
		}
	}
	if (fields & LWT_COL_EDGE_GEOM)
	{
		appendStringInfo(str, "%sgeom", sep);
		hexewkb = lwgeom_to_hexwkb_buffer(lwline_as_lwgeom(edge->geom), WKB_EXTENDED);
		appendStringInfo(str, "%s'%s'::%s.geometry", op, hexewkb, pg_schema);
		lwfree(hexewkb);
	}
}

static void
addNodeUpdate(StringInfo str,
	      const LWT_ISO_NODE *node,
	      int fields,
	      int fullNodeData,
	      enum UpdateType updType,
	      const char *pg_schema)
{
	const char *sep = "";
	const char *sep1;
	const char *op;
	char *hexewkb;

	switch (updType)
	{
	case updSet:
		op = "=";
		sep1 = ",";
		break;
	case updSel:
		op = "=";
		sep1 = " AND ";
		break;
	case updNot:
	default:
		op = "!=";
		sep1 = " AND ";
		break;
	}

	if (fields & LWT_COL_NODE_NODE_ID)
	{
		appendStringInfoString(str, "node_id ");
		appendStringInfo(str, "%s %" LWTFMT_ELEMID, op, node->node_id);
		sep = sep1;
	}
	if (fields & LWT_COL_NODE_CONTAINING_FACE)
	{
		appendStringInfo(str, "%scontaining_face %s", sep, op);
		if (node->containing_face != -1)
		{
			appendStringInfo(str, "%" LWTFMT_ELEMID, node->containing_face);
		}
		else
		{
			appendStringInfoString(str, "null::int");
		}
		sep = sep1;
	}
	if (fields & LWT_COL_NODE_GEOM)
	{
		appendStringInfo(str, "%sgeom", sep);
		hexewkb = lwgeom_to_hexwkb_buffer(lwpoint_as_lwgeom(node->geom), WKB_EXTENDED);
		appendStringInfo(str, "%s'%s'::%s.geometry", op, hexewkb, pg_schema);
		lwfree(hexewkb);
	}
}

static void
addNodeFields(StringInfo str, int fields)
{
	const char *sep = "";

	if (fields & LWT_COL_NODE_NODE_ID)
	{
		appendStringInfoString(str, "node_id");
		sep = ",";
	}
	if (fields & LWT_COL_NODE_CONTAINING_FACE)
	{
		appendStringInfo(str, "%scontaining_face", sep);
		sep = ",";
	}
	if (fields & LWT_COL_NODE_GEOM)
	{
		appendStringInfo(str, "%sgeom", sep);
	}
}

static void
addFaceFields(StringInfo str, int fields)
{
	const char *sep = "";

	if (fields & LWT_COL_FACE_FACE_ID)
	{
		appendStringInfoString(str, "face_id");
		sep = ",";
	}
	if (fields & LWT_COL_FACE_MBR)
	{
		appendStringInfo(str, "%smbr", sep);
	}
}

/* Add node values for an insert, in text form */
static void
addNodeValues(StringInfo str, const LWT_ISO_NODE *node, int fields, const char *pg_schema)
{
	char *hexewkb;
	const char *sep = "";

	appendStringInfoChar(str, '(');

	if (fields & LWT_COL_NODE_NODE_ID)
	{
		if (node->node_id != -1)
			appendStringInfo(str, "%" LWTFMT_ELEMID, node->node_id);
		else
			appendStringInfoString(str, "DEFAULT");
		sep = ",";
	}

	if (fields & LWT_COL_NODE_CONTAINING_FACE)
	{
		if (node->containing_face != -1)
			appendStringInfo(str, "%s%" LWTFMT_ELEMID, sep, node->containing_face);
		else
			appendStringInfo(str, "%snull::int", sep);
	}

	if (fields & LWT_COL_NODE_GEOM)
	{
		if (node->geom)
		{
			hexewkb = lwgeom_to_hexwkb_buffer(lwpoint_as_lwgeom(node->geom), WKB_EXTENDED);
			appendStringInfo(str, "%s'%s'::%s.geometry", sep, hexewkb, pg_schema);
			lwfree(hexewkb);
		}
		else
		{
			appendStringInfo(str, "%snull::%s.geometry", sep, pg_schema);
		}
	}

	appendStringInfoChar(str, ')');
}

/* Add face values for an insert, in text form */
static void
addFaceValues(StringInfo str, LWT_ISO_FACE *face, int32_t srid, const char *pg_schema)
{
	if (face->face_id != -1)
		appendStringInfo(str, "(%" LWTFMT_ELEMID, face->face_id);
	else
		appendStringInfoString(str, "(DEFAULT");

	if (face->mbr)
	{
		char *hexbox = _box2d_to_hexwkb(face->mbr, srid);
		appendStringInfo(str, ",%s.ST_Envelope('%s'::%s.geometry))", pg_schema, hexbox, pg_schema);
		lwfree(hexbox);
	}
	else
	{
		appendStringInfo(str, ",null::%s.geometry)", pg_schema);
	}
}

static Oid
tuple_col_type(TupleDesc desc, int col)
{
	if (col < 1 || col > desc->natts)
		lwpgerror("Column index %d out of range (1..%d)", col, desc->natts);
	return TupleDescAttr(desc, col - 1)->atttypid;
}

static void
tuple_require_type(TupleDesc desc, int col, Oid expected_oid, const char *expected_name)
{
	Oid typid = tuple_col_type(desc, col);
	if (!OidIsValid(expected_oid))
		lwpgerror("Expected %s type OID is not initialized", expected_name);
	if (typid != expected_oid)
		lwpgerror("Unexpected type %u for column %d (expected %s)", typid, col, expected_name);
}

static GSERIALIZED *
tuple_detoast_geometry(TupleDesc desc, int col, Datum dat)
{
	postgis_initialize_cache();
	tuple_require_type(desc, col, postgis_oid(GEOMETRYOID), "geometry");
	return (GSERIALIZED *)PG_DETOAST_DATUM(dat);
}

static int64
tuple_get_int64(TupleDesc desc, int col, Datum dat)
{
	Oid typid = tuple_col_type(desc, col);

	/*
	 * Topology still defaults to INT4 primitive IDs unless usesLargeIDs is
	 * requested, so SPI tuple readers must honor the actual column type here.
	 */
	switch (typid)
	{
	case INT2OID:
		return DatumGetInt16(dat);
	case INT4OID:
		return DatumGetInt32(dat);
	case INT8OID:
		return DatumGetInt64(dat);
	case OIDOID:
		return DatumGetObjectId(dat);
	default:
		lwpgerror("Unexpected integer type %u for column %d", typid, col);
		return -1;
	}
}

static void
fillEdgeFields(LWT_ISO_EDGE *edge, HeapTuple row, TupleDesc rowdesc, int fields)
{
	bool isnull;
	Datum dat;
	LWT_ELEMID val;
	GSERIALIZED *geom;
	LWGEOM *lwg;
	int colno = 0;

	POSTGIS_DEBUGF(2, "fillEdgeFields: got %d atts and fields %x", rowdesc->natts, fields);

	if (fields & LWT_COL_EDGE_EDGE_ID)
	{
		dat = SPI_getbinval(row, rowdesc, ++colno, &isnull);
		if (isnull)
		{
			lwpgwarning("Found edge with NULL edge_id");
			edge->edge_id = -1;
		}
		else
		{
			val = tuple_get_int64(rowdesc, colno, dat);
			POSTGIS_DEBUGF(2,
				       "fillEdgeFields: colno%d (edge_id)"
				       " has int64 val of %" LWTFMT_ELEMID,
				       colno,
				       val);
			edge->edge_id = val;
		}
	}
	if (fields & LWT_COL_EDGE_START_NODE)
	{
		dat = SPI_getbinval(row, rowdesc, ++colno, &isnull);
		if (isnull)
		{
			lwpgwarning("Found edge with NULL start_node");
			edge->start_node = -1;
		}
		else
		{
			val = tuple_get_int64(rowdesc, colno, dat);
			POSTGIS_DEBUGF(2,
				       "fillEdgeFields: colno%d (start_node)"
				       " has int64 val of %" LWTFMT_ELEMID,
				       colno,
				       val);
			edge->start_node = val;
		}
	}
	if (fields & LWT_COL_EDGE_END_NODE)
	{
		dat = SPI_getbinval(row, rowdesc, ++colno, &isnull);
		if (isnull)
		{
			lwpgwarning("Found edge with NULL end_node");
			edge->end_node = -1;
		}
		else
		{
			val = tuple_get_int64(rowdesc, colno, dat);
			POSTGIS_DEBUGF(2,
				       "fillEdgeFields: colno%d (end_node)"
				       " has int64 val of %" LWTFMT_ELEMID,
				       colno,
				       val);
			edge->end_node = val;
		}
	}
	if (fields & LWT_COL_EDGE_FACE_LEFT)
	{
		dat = SPI_getbinval(row, rowdesc, ++colno, &isnull);
		if (isnull)
		{
			lwpgwarning("Found edge with NULL face_left");
			edge->face_left = -1;
		}
		else
		{
			val = tuple_get_int64(rowdesc, colno, dat);
			POSTGIS_DEBUGF(2,
				       "fillEdgeFields: colno%d (face_left)"
				       " has int64 val of %" LWTFMT_ELEMID,
				       colno,
				       val);
			edge->face_left = val;
		}
	}
	if (fields & LWT_COL_EDGE_FACE_RIGHT)
	{
		dat = SPI_getbinval(row, rowdesc, ++colno, &isnull);
		if (isnull)
		{
			lwpgwarning("Found edge with NULL face_right");
			edge->face_right = -1;
		}
		else
		{
			val = tuple_get_int64(rowdesc, colno, dat);
			POSTGIS_DEBUGF(2,
				       "fillEdgeFields: colno%d (face_right)"
				       " has int64 val of %" LWTFMT_ELEMID,
				       colno,
				       val);
			edge->face_right = val;
		}
	}
	if (fields & LWT_COL_EDGE_NEXT_LEFT)
	{
		dat = SPI_getbinval(row, rowdesc, ++colno, &isnull);
		if (isnull)
		{
			lwpgwarning("Found edge with NULL next_left");
			edge->next_left = -1;
		}
		else
		{
			val = tuple_get_int64(rowdesc, colno, dat);
			POSTGIS_DEBUGF(2,
				       "fillEdgeFields: colno%d (next_left)"
				       " has int64 val of %" LWTFMT_ELEMID,
				       colno,
				       val);
			edge->next_left = val;
		}
	}
	if (fields & LWT_COL_EDGE_NEXT_RIGHT)
	{
		dat = SPI_getbinval(row, rowdesc, ++colno, &isnull);
		if (isnull)
		{
			lwpgwarning("Found edge with NULL next_right");
			edge->next_right = -1;
		}
		else
		{
			val = tuple_get_int64(rowdesc, colno, dat);
			POSTGIS_DEBUGF(2,
				       "fillEdgeFields: colno%d (next_right)"
				       " has int64 val of %" LWTFMT_ELEMID,
				       colno,
				       val);
			edge->next_right = val;
		}
	}
	if (fields & LWT_COL_EDGE_GEOM)
	{
		dat = SPI_getbinval(row, rowdesc, ++colno, &isnull);
		if (!isnull)
		{
			{
				geom = tuple_detoast_geometry(rowdesc, colno, dat);
				lwg = lwgeom_from_gserialized(geom);
				edge->geom = lwgeom_as_lwline(lwgeom_clone_deep(lwg));
				lwgeom_free(lwg);
				if (DatumGetPointer(dat) != (Pointer)geom)
					pfree(geom); /* IF_COPY */
			}
		}
		else
		{
			lwpgwarning("Found edge with NULL geometry !");
			edge->geom = NULL;
		}
	}
}

static void
fillNodeFields(LWT_ISO_NODE *node, HeapTuple row, TupleDesc rowdesc, int fields)
{
	bool isnull;
	Datum dat;
	GSERIALIZED *geom;
	LWGEOM *lwg;
	int colno = 0;

	if (fields & LWT_COL_NODE_NODE_ID)
	{
		dat = SPI_getbinval(row, rowdesc, ++colno, &isnull);
		node->node_id = tuple_get_int64(rowdesc, colno, dat);
	}
	if (fields & LWT_COL_NODE_CONTAINING_FACE)
	{
		dat = SPI_getbinval(row, rowdesc, ++colno, &isnull);
		if (isnull)
			node->containing_face = -1;
		else
			node->containing_face = tuple_get_int64(rowdesc, colno, dat);
	}
	if (fields & LWT_COL_NODE_GEOM)
	{
		dat = SPI_getbinval(row, rowdesc, ++colno, &isnull);
		if (!isnull)
		{
			geom = tuple_detoast_geometry(rowdesc, colno, dat);
			lwg = lwgeom_from_gserialized(geom);
			node->geom = lwgeom_as_lwpoint(lwgeom_clone_deep(lwg));
			lwgeom_free(lwg);
			if (DatumGetPointer(dat) != (Pointer)geom)
				pfree(geom); /* IF_COPY */
		}
		else
		{
			lwpgnotice("Found node with NULL geometry !");
			node->geom = NULL;
		}
	}
}

static void
fillFaceFields(LWT_ISO_FACE *face, HeapTuple row, TupleDesc rowdesc, int fields)
{
	bool isnull;
	Datum dat;
	GSERIALIZED *geom;
	LWGEOM *g;
	const GBOX *box;
	int colno = 0;

	if (fields & LWT_COL_FACE_FACE_ID)
	{
		dat = SPI_getbinval(row, rowdesc, ++colno, &isnull);
		face->face_id = tuple_get_int64(rowdesc, colno, dat);
	}
	if (fields & LWT_COL_FACE_MBR)
	{
		dat = SPI_getbinval(row, rowdesc, ++colno, &isnull);
		if (!isnull)
		{
			/* NOTE: this is a geometry of which we want to take (and clone) the BBOX */
			geom = tuple_detoast_geometry(rowdesc, colno, dat);
			g = lwgeom_from_gserialized(geom);
			lwgeom_refresh_bbox(g); /* Ensure we use a fit mbr, see #4941 */
			box = lwgeom_get_bbox(g);
			if (box)
			{
				POSTGIS_DEBUGF(
				    1, "Face %" LWTFMT_ELEMID " bbox xmin is %.15g", face->face_id, box->xmin);
				face->mbr = gbox_clone(box);
			}
			else
			{
				lwpgnotice("Found face with EMPTY MBR !");
				face->mbr = NULL;
			}
			lwgeom_free(g);
			if (DatumGetPointer(dat) != (Pointer)geom)
				pfree(geom);
		}
		else
		{
			/* NOTE: perfectly fine for universe face */
			POSTGIS_DEBUG(1, "Found face with NULL MBR");
			face->mbr = NULL;
		}
	}
}

/* return 0 on failure (null) 1 otherwise */
static int
getNotNullInt32(HeapTuple row, TupleDesc desc, int col, int32 *val)
{
	bool isnull;
	Datum dat = SPI_getbinval(row, desc, col, &isnull);
	if (isnull)
		return 0;
	tuple_require_type(desc, col, INT4OID, "integer");
	*val = DatumGetInt32(dat);
	return 1;
}

/* return 0 on failure (null) 1 otherwise */
static int
getNotNullInt64(HeapTuple row, TupleDesc desc, int col, int64 *val)
{
	bool isnull;
	Datum dat = SPI_getbinval(row, desc, col, &isnull);
	if (isnull)
		return 0;
	*val = tuple_get_int64(desc, col, dat);
	return 1;
}

static void
append_id_list(StringInfo sql, const LWT_ELEMID *ids, uint64_t count, bool bind)
{
	if (bind)
	{
		Assert(count == 1 || count == 2);
		appendStringInfoString(sql, count == 1 ? "$1" : "$1,$2");
		return;
	}
	for (uint64_t i = 0; i < count; ++i)
		appendStringInfo(sql, "%s%" LWTFMT_ELEMID, i ? "," : "", ids[i]);
}

/* ----------------- Callbacks start here ------------------------ */

static LWT_ISO_EDGE *
cb_getEdgeById(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	LWT_ISO_EDGE *edges;
	int spi_result;
	MemoryContext oldcontext = CurrentMemoryContext;
	static TopologyPlan plan = {.table = "edge_data"};
	const bool cached = *numelems == 1 && fields == LWT_COL_EDGE_ALL;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	uint64_t i;

	initStringInfo(sql);
	appendStringInfoString(sql, "SELECT ");
	addEdgeFields(sql, fields, 0);
	appendStringInfo(sql, " FROM %s.\"%sedge_data\"", topo->quoted_name, topology_table_prefix(topo));
	appendStringInfoString(sql, " WHERE edge_id IN (");
	append_id_list(sql, ids, *numelems, cached);
	appendStringInfoString(sql, ")");
	POSTGIS_DEBUGF(1, "cb_getEdgeById query: %s", sql->data);

	spi_result =
	    cached ? execute_id_plan(topo, &plan, sql->data, ids, *numelems, !topo->be_data->data_changed, *numelems)
		   : SPI_execute(sql->data, !topo->be_data->data_changed, *numelems);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		*numelems = UINT64_MAX;
		return NULL;
	}
	pfree(sqldata.data);

	POSTGIS_DEBUGF(1, "cb_getEdgeById: edge query returned " UINT64_FORMAT " rows", SPI_processed);
	*numelems = SPI_processed;
	if (!SPI_processed)
	{
		SPI_freetuptable(SPI_tuptable);
		return NULL;
	}

	edges = palloc0(sizeof(LWT_ISO_EDGE) * *numelems);
	for (i = 0; i < *numelems; ++i)
	{
		HeapTuple row = SPI_tuptable->vals[i];
		fillEdgeFields(&edges[i], row, SPI_tuptable->tupdesc, fields);
	}

	SPI_freetuptable(SPI_tuptable);

	return edges;
}

static LWT_ISO_EDGE *
cb_getEdgeByNode(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	LWT_ISO_EDGE *edges;
	int spi_result;

	static TopologyPlan plans[] = {{.table = "edge_data"}, {.table = "edge_data"}};
	const int link_fields = LWT_COL_EDGE_EDGE_ID | LWT_COL_EDGE_START_NODE | LWT_COL_EDGE_END_NODE |
				LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_NEXT_RIGHT;
	const bool cached = (*numelems == 1 || *numelems == 2) && fields == link_fields;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	uint64_t i;
	MemoryContext oldcontext = CurrentMemoryContext;

	initStringInfo(sql);
	appendStringInfoString(sql, "SELECT ");
	addEdgeFields(sql, fields, 0);
	appendStringInfo(sql, " FROM %s.\"%sedge_data\"", topo->quoted_name, topology_table_prefix(topo));
	appendStringInfoString(sql, " WHERE start_node IN (");
	append_id_list(sql, ids, *numelems, cached);
	appendStringInfoString(sql, ") OR end_node IN (");
	append_id_list(sql, ids, *numelems, cached);
	appendStringInfoString(sql, ")");

	POSTGIS_DEBUGF(1, "cb_getEdgeByNode query: %s", sql->data);
	POSTGIS_DEBUGF(1, "data_changed is %d", topo->be_data->data_changed);

	spi_result = cached
			 ? execute_id_plan(
			       topo, &plans[*numelems - 1], sql->data, ids, *numelems, !topo->be_data->data_changed, 0)
			 : SPI_execute(sql->data, !topo->be_data->data_changed, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		*numelems = UINT64_MAX;
		return NULL;
	}
	pfree(sqldata.data);

	POSTGIS_DEBUGF(1, "cb_getEdgeByNode: edge query returned " UINT64_FORMAT " rows", SPI_processed);
	*numelems = SPI_processed;
	if (!SPI_processed)
	{
		SPI_freetuptable(SPI_tuptable);
		return NULL;
	}

	edges = palloc0(sizeof(LWT_ISO_EDGE) * *numelems);
	for (i = 0; i < *numelems; ++i)
	{
		HeapTuple row = SPI_tuptable->vals[i];
		fillEdgeFields(&edges[i], row, SPI_tuptable->tupdesc, fields);
	}

	SPI_freetuptable(SPI_tuptable);

	return edges;
}

static LWT_ISO_EDGE *
cb_getEdgeByFace(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields, const GBOX *box)
{
	LWT_ISO_EDGE *edges;
	int spi_result;
	MemoryContext oldcontext = CurrentMemoryContext;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	uint64_t i;
	ArrayType *array_ids;
	Datum *datum_ids;
	Datum values[2];
	Oid argtypes[2];
	Oid idtype;
	Oid idarraytype;
	int nargs = 1;
	GSERIALIZED *gser = NULL;
	int16 typlen;
	bool typbyval;
	char typalign;
	bool query_has_minus_one = false;

	/* Match the callback argument type to the topology schema's chosen ID width. */
	idtype = topo->usesLargeIDs ? INT8OID : INT4OID;
	idarraytype = topo->usesLargeIDs ? INT8ARRAYOID : INT4ARRAYOID;
	get_typlenbyvalalign(idtype, &typlen, &typbyval, &typalign);
	datum_ids = palloc(sizeof(Datum) * (*numelems));
	for (i = 0; i < *numelems; ++i)
	{
		if (ids[i] == -1)
			query_has_minus_one = true;
		datum_ids[i] = topo->usesLargeIDs ? Int64GetDatum(ids[i]) : Int32GetDatum(ids[i]);
	}
	array_ids = construct_array(datum_ids, *numelems, idtype, typlen, typbyval, typalign);
	pfree(datum_ids);

	initStringInfo(sql);
	appendStringInfoString(sql, "SELECT ");
	addEdgeFields(sql, fields, 0);
	appendStringInfo(sql,
			 " FROM %s.\"%sedge_data\""
			 " WHERE ( left_face = ANY($1) "
			 " OR right_face = ANY ($1) )",
			 topo->quoted_name,
			 topology_table_prefix(topo));

	values[0] = PointerGetDatum(array_ids);
	argtypes[0] = idarraytype;

	if (box)
	{
		LWGEOM *g = _box2d_to_lwgeom(box, topo->srid);
		gser = geometry_serialize(g);
		lwgeom_free(g);
		appendStringInfo(sql, " AND geom OPERATOR(%s.&&) $2", topo->postgis_schema);

		values[1] = PointerGetDatum(gser);
		argtypes[1] = topo->geometryOID;
		++nargs;
	}

	POSTGIS_DEBUGF(1, "cb_getEdgeByFace query: %s", sql->data);
	POSTGIS_DEBUGF(1, "data_changed is %d", topo->be_data->data_changed);

	spi_result = SPI_execute_with_args(sql->data, nargs, argtypes, values, NULL, !topo->be_data->data_changed, 0);
	pfree(array_ids); /* not needed anymore */
	if (gser)
		pfree(gser);               /* not needed anymore */
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		*numelems = UINT64_MAX;
		return NULL;
	}
	pfree(sqldata.data);

	POSTGIS_DEBUGF(1, "cb_getEdgeByFace: edge query returned " UINT64_FORMAT " rows", SPI_processed);
	*numelems = SPI_processed;
	if (!SPI_processed)
	{
		return NULL;
	}

	edges = palloc0(sizeof(LWT_ISO_EDGE) * *numelems);
	for (i = 0; i < *numelems; ++i)
	{
		HeapTuple row = SPI_tuptable->vals[i];
		fillEdgeFields(&edges[i], row, SPI_tuptable->tupdesc, fields);
	}

	SPI_freetuptable(SPI_tuptable);

	if (query_has_minus_one && topo->be_data->batch_pivot_active && topo->be_data->batch_pivot_topo == topo &&
	    *numelems > 0 && (fields & LWT_COL_EDGE_EDGE_ID))
	{
		/* Reject any unlabelled edge introduced by a trigger mid-batch rather
		 * than folding unrelated caller-owned edges into batch face resolution. */
		for (i = 0; i < *numelems; ++i)
		{
			bool found = false;
			if (!topo->be_data->batch_owned_edges ||
			    !hash_search(topo->be_data->batch_owned_edges, &edges[i].edge_id, HASH_FIND, &found))
			{
				LWT_ELEMID foreign_id = edges[i].edge_id;
				pfree(edges);
				*numelems = UINT64_MAX;
				cberror(topo->be_data,
					"Cannot use batch face resolution: unlabelled edge %" LWTFMT_ELEMID
					" was not created by this batch",
					foreign_id);
				return NULL;
			}
		}
	}

	return edges;
}

static LWT_ISO_FACE *
cb_getFacesById(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	LWT_ISO_FACE *faces;
	int spi_result;
	static TopologyPlan plan = {.table = "face"};
	const bool cached = *numelems == 2 && fields == LWT_COL_FACE_ALL;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	uint64_t i;
	MemoryContext oldcontext = CurrentMemoryContext;

	initStringInfo(sql);
	appendStringInfoString(sql, "SELECT ");
	addFaceFields(sql, fields);
	appendStringInfo(sql, " FROM %s.\"%sface\"", topo->quoted_name, topology_table_prefix(topo));
	appendStringInfoString(sql, " WHERE face_id IN (");
	append_id_list(sql, ids, *numelems, cached);
	appendStringInfoString(sql, ")");

	POSTGIS_DEBUGF(1, "cb_getFaceById query: %s", sql->data);
	POSTGIS_DEBUGF(1, "data_changed is %d", topo->be_data->data_changed);

	spi_result = cached ? execute_id_plan(topo, &plan, sql->data, ids, *numelems, !topo->be_data->data_changed, 0)
			    : SPI_execute(sql->data, !topo->be_data->data_changed, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		*numelems = UINT64_MAX;
		return NULL;
	}
	pfree(sqldata.data);

	POSTGIS_DEBUGF(1, "cb_getFaceById: face query returned " UINT64_FORMAT " rows", SPI_processed);
	*numelems = SPI_processed;
	if (!SPI_processed)
	{
		SPI_freetuptable(SPI_tuptable);
		return NULL;
	}

	faces = palloc0(sizeof(*faces) * *numelems);
	for (i = 0; i < *numelems; ++i)
	{
		HeapTuple row = SPI_tuptable->vals[i];
		fillFaceFields(&faces[i], row, SPI_tuptable->tupdesc, fields);
	}

	SPI_freetuptable(SPI_tuptable);

	return faces;
}

/**
 * Walk one directed ring, or both sides in lockstep for the shorter ring.
 * A recursive join to the overlay can scan the entire base table at
 * each step. Reuse a prepared lookup per hop so the edge ID reaches
 * the primary key indexes on both arms of the UNION ALL.
 */
typedef struct {
	HTAB *seen;
	LWT_ELEMID *ring;
	LWT_ELEMID seed;
	LWT_ELEMID next;
	LWT_ELEMID my_end;
	LWT_ELEMID opp_end;
} OverlayRingSide;

typedef struct {
	OverlayRingSide side[2];
	int sides;
	size_t capacity;
	LWT_ELEMID edge;
	bool pre_insert;
	int limit;
	bool shorter;
} OverlayRingState;

/* Traverse both candidate sides in lockstep; the first side that closes wins. */
static LWT_ELEMID *
get_overlay_ring_edges_loop(const LWT_BE_TOPOLOGY *topo,
			    MemoryContext context,
			    SPIPlanPtr plan,
			    OverlayRingState *st,
			    uint64_t *numelems,
			    LWT_ELEMID *out_sedge,
			    LWT_ELEMID **out_other_edges)
{
	bool closed[2] = {false, false};
	char idbuf[LWT_BE_INT64_BUFSIZE];

	for (size_t n = st->pre_insert ? 1 : 0;; n++)
	{
		if (st->limit > 0 && n == (size_t)st->limit)
		{
			cberror(topo->be_data, "Max traversing limit hit: %d", st->limit);
			return NULL;
		}
		if (n == st->capacity)
		{
			if (st->capacity > MaxAllocSize / sizeof(LWT_ELEMID) / 2)
				lwpgerror("Too many edges in topology ring");
			st->capacity = st->capacity ? st->capacity * 2 : 16;
			for (int i = 0; i < st->sides; i++)
				st->side[i].ring = st->side[i].ring
						       ? repalloc(st->side[i].ring, st->capacity * sizeof(LWT_ELEMID))
						       : palloc(st->capacity * sizeof(LWT_ELEMID));
		}
		for (int i = 0; i < st->sides; i++)
		{
			OverlayRingSide *s = &st->side[i];
			LWT_ELEMID h = s->next;
			int col = h > 0 ? 1 : 2;
			bool found, isnull;
			Datum key, dat;
			int status;

			CHECK_FOR_INTERRUPTS();
			hash_search(s->seen, &h, HASH_ENTER, &found);
			if (found || !h || h == INT64_MIN || (!topo->usesLargeIDs && ABS(h) > INT32_MAX))
			{
				cberror(topo->be_data,
					"Corrupted topology: ring of edge %s is topologically non-closed",
					lwt_be_int64_to_str(st->edge, idbuf));
				return NULL;
			}

			key = topo->usesLargeIDs ? Int64GetDatum(ABS(h)) : Int32GetDatum((int32_t)ABS(h));
			status = SPI_execute_plan(plan, &key, NULL, !topo->be_data->data_changed, 1);
			MemoryContextSwitchTo(context);
			if (status != SPI_OK_SELECT)
			{
				cberror(topo->be_data, "unexpected return (%d) from ring lookup", status);
				return NULL;
			}
			if (!SPI_processed)
			{
				if (SPI_tuptable)
					SPI_freetuptable(SPI_tuptable);
				if (n > (st->pre_insert ? 1u : 0u))
				{
					cberror(topo->be_data,
						"Corrupted topology: ring of edge %s is topologically non-closed",
						lwt_be_int64_to_str(st->edge, idbuf));
					return NULL;
				}
				cberror(topo->be_data,
					"No edge with id %s in Topology \"%s\"",
					lwt_be_int64_to_str(ABS(h), idbuf),
					topo->name);
				if (!st->shorter && !st->pre_insert)
					*numelems = 0;
				return NULL;
			}
			dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, col, &isnull);
			if (isnull)
			{
				SPI_freetuptable(SPI_tuptable);
				cberror(topo->be_data,
					"Edge %s has NULL next_%s_edge",
					lwt_be_int64_to_str(h, idbuf),
					h > 0 ? "left" : "right");
				return NULL;
			}
			s->ring[n] = h;
			s->next = tuple_get_int64(SPI_tuptable->tupdesc, col, dat);
			SPI_freetuptable(SPI_tuptable);

			if (st->pre_insert)
			{
				if (s->opp_end && h == s->opp_end)
				{
					*numelems = 0;
					return NULL;
				}
				if (h == s->my_end)
					closed[i] = true;
			}
			else
			{
				if (st->shorter && s->next == s->opp_end)
				{
					*numelems = 0;
					return NULL;
				}
				if (s->next == s->my_end)
					closed[i] = true;
			}
		}

		if (closed[0] || (st->sides > 1 && closed[1]))
		{
			int winner = closed[0] ? 0 : 1;
			LWT_ELEMID *result = st->side[winner].ring;

			*numelems = n + 1;
			st->side[winner].ring = NULL;
			if (out_sedge)
				*out_sedge = result[0];
			if (st->shorter && st->sides > 1 && out_other_edges && !winner && closed[1])
			{
				*out_other_edges = st->side[1].ring;
				st->side[1].ring = NULL;
			}
			return result;
		}
	}
}

static LWT_ELEMID *
get_overlay_ring_edges_impl(const LWT_BE_TOPOLOGY *topo,
			    LWT_ELEMID edge,
			    LWT_ELEMID pos_start,
			    LWT_ELEMID pos_end,
			    LWT_ELEMID neg_start,
			    LWT_ELEMID neg_end,
			    bool pre_insert,
			    uint64_t *numelems,
			    int limit,
			    bool shorter,
			    LWT_ELEMID *out_sedge,
			    LWT_ELEMID **out_other_edges)
{
	MemoryContext context = CurrentMemoryContext;
	Oid idtype = topo->usesLargeIDs ? INT8OID : INT4OID;
	char *sql = psprintf("SELECT next_left_edge, next_right_edge FROM pg_temp.\"%sedge_data\" WHERE edge_id = $1",
			     topo->table_prefix);
	SPIPlanPtr plan = SPI_prepare(sql, 1, &idtype);
	HASHCTL ctl = {0};
	OverlayRingState st = {.edge = edge, .pre_insert = pre_insert, .limit = limit, .shorter = shorter};
	LWT_ELEMID *result;

	*numelems = UINT64_MAX;
	if (!plan)
	{
		cberror(topo->be_data, "unexpected return (%d) from query preparation: %s", SPI_result, sql);
		pfree(sql);
		return NULL;
	}
	pfree(sql);

	if (pre_insert)
	{
		if (pos_start && neg_start)
		{
			st.sides = 2;
			st.side[0] =
			    (OverlayRingSide){.seed = edge, .next = pos_start, .my_end = pos_end, .opp_end = neg_end};
			st.side[1] =
			    (OverlayRingSide){.seed = -edge, .next = neg_start, .my_end = neg_end, .opp_end = pos_end};
		}
		else
		{
			st.sides = 1;
			st.side[0] = (OverlayRingSide){
			    .seed = pos_start ? edge : -edge,
			    .next = pos_start ? pos_start : neg_start,
			    .my_end = pos_start ? pos_end : neg_end,
			    .opp_end = pos_start ? neg_end : pos_end,
			};
		}
	}
	else
	{
		st.sides = shorter ? 2 : 1;
		st.side[0] = (OverlayRingSide){.seed = edge, .next = edge, .my_end = edge, .opp_end = -edge};
		if (shorter)
			st.side[1] = (OverlayRingSide){.seed = -edge, .next = -edge, .my_end = -edge, .opp_end = edge};
	}

	ctl.keysize = ctl.entrysize = sizeof(LWT_ELEMID);
	ctl.hcxt = context;
	for (int i = 0; i < st.sides; i++)
		st.side[i].seen = hash_create("Topology ring edges", 16, &ctl, HASH_ELEM | HASH_BLOBS | HASH_CONTEXT);

	if (pre_insert)
	{
		st.capacity = 16;
		for (int i = 0; i < st.sides; i++)
		{
			st.side[i].ring = palloc(st.capacity * sizeof(LWT_ELEMID));
			st.side[i].ring[0] = st.side[i].seed;
		}
	}

	result = get_overlay_ring_edges_loop(topo, context, plan, &st, numelems, out_sedge, out_other_edges);

	SPI_freeplan(plan);
	for (int i = 0; i < st.sides; i++)
	{
		if (st.side[i].seen)
			hash_destroy(st.side[i].seen);
		if (st.side[i].ring)
			pfree(st.side[i].ring);
	}
	return result;
}

static LWT_ELEMID *
get_overlay_ring_edges(const LWT_BE_TOPOLOGY *topo,
		       LWT_ELEMID edge,
		       uint64_t *numelems,
		       int limit,
		       bool shorter,
		       LWT_ELEMID *out_sedge,
		       LWT_ELEMID **out_other_edges)
{
	return get_overlay_ring_edges_impl(
	    topo, edge, 0, 0, 0, 0, false, numelems, limit, shorter, out_sedge, out_other_edges);
}

static LWT_ELEMID *
cb_getRingEdges(const LWT_BE_TOPOLOGY *topo, LWT_ELEMID edge, uint64_t *numelems, int limit)
{
	LWT_ELEMID *edges;
	int spi_result;
	TupleDesc rowdesc;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	uint64_t i;
	MemoryContext oldcontext = CurrentMemoryContext;

	if (topo->table_prefix)
		return get_overlay_ring_edges(topo, edge, numelems, limit, false, NULL, NULL);

	initStringInfo(sql);
	appendStringInfo(sql,
			 "WITH RECURSIVE edgering AS ( "
			 "SELECT %" LWTFMT_ELEMID
			 "::int8 as signed_edge_id, edge_id, next_left_edge, next_right_edge "
			 "FROM %s.\"edge_data\" WHERE edge_id = %" LWTFMT_ELEMID
			 "::int8 UNION "
			 "SELECT CASE WHEN "
			 "p.signed_edge_id < 0 THEN p.next_right_edge ELSE p.next_left_edge END, "
			 "e.edge_id, e.next_left_edge, e.next_right_edge "
			 "FROM %s.\"edge_data\" e, edgering p WHERE "
			 "e.edge_id = CASE WHEN p.signed_edge_id < 0 THEN "
			 "abs(p.next_right_edge) ELSE abs(p.next_left_edge) END ) "
			 "SELECT * FROM edgering",
			 edge,
			 topo->quoted_name,
			 ABS(edge),
			 topo->quoted_name);
	if (limit)
	{
		++limit; /* so we know if we hit it */
		appendStringInfo(sql, " LIMIT %d", limit);
	}

	POSTGIS_DEBUGF(1, "cb_getRingEdges query (limit %d): %s", limit, sql->data);
	spi_result = SPI_execute(sql->data, !topo->be_data->data_changed, limit);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		*numelems = UINT64_MAX;
		return NULL;
	}
	pfree(sqldata.data);

	POSTGIS_DEBUGF(1, "cb_getRingEdges: edge query returned " UINT64_FORMAT " rows", SPI_processed);
	*numelems = SPI_processed;
	if (!SPI_processed)
	{
		char edge_id[LWT_BE_INT64_BUFSIZE];
		cberror(topo->be_data,
			"No edge with id %s in Topology \"%s\"",
			lwt_be_int64_to_str(ABS(edge), edge_id),
			topo->name);
		return NULL;
	}
	if (limit && *numelems == (uint64_t)limit)
	{
		cberror(topo->be_data, "Max traversing limit hit: %d", limit - 1);
		*numelems = UINT64_MAX;
		return NULL;
	}

	edges = palloc(sizeof(LWT_ELEMID) * *numelems);
	rowdesc = SPI_tuptable->tupdesc;
	for (i = 0; i < *numelems; ++i)
	{
		HeapTuple row = SPI_tuptable->vals[i];
		bool isnull;
		Datum dat;
		int64 val;
		dat = SPI_getbinval(row, rowdesc, 1, &isnull);
		if (isnull)
		{
			lwfree(edges);
			cberror(topo->be_data, "Found edge with NULL edge_id");
			*numelems = UINT64_MAX;
			return NULL;
		}
		val = tuple_get_int64(rowdesc, 1, dat);
		edges[i] = val;
		POSTGIS_DEBUGF(1,
			       "Component " UINT64_FORMAT " in ring of edge %" LWTFMT_ELEMID " is edge " INT64_FORMAT,
			       i,
			       edge,
			       val);

		/* For the last entry, check that we returned back to start
		 * point, or complain about topology being corrupted */
		if (i == *numelems - 1)
		{
			int64 nextedge;
			int sidecol = val > 0 ? 3 : 4;
			const char *sidetext = val > 0 ? "left" : "right";

			dat = SPI_getbinval(row, rowdesc, sidecol, &isnull);
			if (isnull)
			{
				char edge_id[LWT_BE_INT64_BUFSIZE];
				lwfree(edges);
				cberror(topo->be_data,
					"Edge %s has NULL next_%s_edge",
					lwt_be_int64_to_str(val, edge_id),
					sidetext);
				*numelems = UINT64_MAX;
				return NULL;
			}
			nextedge = tuple_get_int64(rowdesc, sidecol, dat);
			POSTGIS_DEBUGF(1,
				       "Last component in ring of edge %" LWTFMT_ELEMID " (" INT64_FORMAT
				       ") has next_%s_edge " INT64_FORMAT,
				       edge,
				       val,
				       sidetext,
				       nextedge);
			if (nextedge != edge)
			{
				char edge_id[LWT_BE_INT64_BUFSIZE];
				lwfree(edges);
				cberror(topo->be_data,
					"Corrupted topology: ring of edge %s is topologically non-closed",
					lwt_be_int64_to_str(edge, edge_id));
				*numelems = UINT64_MAX;
				return NULL;
			}
		}
	}

	SPI_freetuptable(SPI_tuptable);

	return edges;
}

static LWT_ELEMID *
fetch_shorter_ring_cursor(const LWT_BE_TOPOLOGY *topo,
			  Portal portal,
			  LWT_ELEMID pos_seed,
			  LWT_ELEMID neg_seed,
			  LWT_ELEMID pos_end,
			  LWT_ELEMID neg_end,
			  bool pre_insert,
			  uint64_t *numelems,
			  LWT_ELEMID *out_sedge,
			  LWT_ELEMID **out_other_edges)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	LWT_ELEMID *pos_edges = NULL;
	LWT_ELEMID *neg_edges = NULL;
	uint64_t pos_count = 0, pos_cap = 0;
	uint64_t neg_count = 0, neg_cap = 0;
	bool pos_closed = false;
	bool neg_closed = false;
	bool no_split = false;
	bool saw_any_row = false;
	long batch_size = 2;

	if (pre_insert)
	{
		pos_cap = 16;
		neg_cap = 16;
		pos_edges = palloc(sizeof(LWT_ELEMID) * pos_cap);
		neg_edges = palloc(sizeof(LWT_ELEMID) * neg_cap);
		pos_edges[pos_count++] = pos_seed;
		neg_edges[neg_count++] = neg_seed;
	}

	while (!no_split)
	{
		uint64_t i;
		long fetch_n = batch_size;
		TupleDesc rowdesc;

		if (pos_closed && !neg_closed)
		{
			if (neg_count >= pos_count)
				break;
			fetch_n = 1;
		}
		else if (neg_closed && !pos_closed)
		{
			if (pos_count >= neg_count)
				break;
			fetch_n = 1;
		}

		SPI_cursor_fetch(portal, true, fetch_n);
		MemoryContextSwitchTo(oldcontext);

		if (SPI_processed == 0)
		{
			if (SPI_tuptable)
				SPI_freetuptable(SPI_tuptable);
			break;
		}

		saw_any_row = true;
		rowdesc = SPI_tuptable->tupdesc;

		for (i = 0; i < SPI_processed; ++i)
		{
			HeapTuple row = SPI_tuptable->vals[i];
			bool isnull;
			Datum dat;
			int32 side;
			int64 seid;
			int64 next_edge;

			dat = SPI_getbinval(row, rowdesc, 1, &isnull);
			if (isnull)
			{
				SPI_freetuptable(SPI_tuptable);
				SPI_cursor_close(portal);
				if (pos_edges)
					pfree(pos_edges);
				if (neg_edges)
					pfree(neg_edges);
				cberror(topo->be_data, "Found edge with NULL side");
				*numelems = UINT64_MAX;
				return NULL;
			}
			side = DatumGetInt32(dat);

			dat = SPI_getbinval(row, rowdesc, 2, &isnull);
			if (isnull)
			{
				SPI_freetuptable(SPI_tuptable);
				SPI_cursor_close(portal);
				if (pos_edges)
					pfree(pos_edges);
				if (neg_edges)
					pfree(neg_edges);
				cberror(topo->be_data, "Found edge with NULL edge_id");
				*numelems = UINT64_MAX;
				return NULL;
			}
			seid = tuple_get_int64(rowdesc, 2, dat);

			dat = SPI_getbinval(row, rowdesc, 3, &isnull);
			if (isnull)
			{
				char edge_id_buf[LWT_BE_INT64_BUFSIZE];
				const char *sidetext = seid > 0 ? "left" : "right";
				SPI_freetuptable(SPI_tuptable);
				SPI_cursor_close(portal);
				if (pos_edges)
					pfree(pos_edges);
				if (neg_edges)
					pfree(neg_edges);
				cberror(topo->be_data,
					"Edge %s has NULL next_%s_edge",
					lwt_be_int64_to_str(seid, edge_id_buf),
					sidetext);
				*numelems = UINT64_MAX;
				return NULL;
			}
			next_edge = tuple_get_int64(rowdesc, 3, dat);

			if (side > 0 && !pos_closed)
			{
				if (pos_count == pos_cap)
				{
					pos_cap = pos_cap ? pos_cap * 2 : 16;
					pos_edges = pos_edges ? repalloc(pos_edges, sizeof(LWT_ELEMID) * pos_cap)
							      : palloc(sizeof(LWT_ELEMID) * pos_cap);
				}
				pos_edges[pos_count++] = seid;
				if (pre_insert)
				{
					if (seid == neg_end)
					{
						no_split = true;
						break;
					}
					if (seid == pos_end)
						pos_closed = true;
				}
				else
				{
					if (next_edge == neg_seed)
					{
						no_split = true;
						break;
					}
					if (next_edge == pos_seed)
						pos_closed = true;
				}
			}
			else if (side < 0 && !neg_closed)
			{
				if (neg_count == neg_cap)
				{
					neg_cap = neg_cap ? neg_cap * 2 : 16;
					neg_edges = neg_edges ? repalloc(neg_edges, sizeof(LWT_ELEMID) * neg_cap)
							      : palloc(sizeof(LWT_ELEMID) * neg_cap);
				}
				neg_edges[neg_count++] = seid;
				if (pre_insert)
				{
					if (seid == pos_end)
					{
						no_split = true;
						break;
					}
					if (seid == neg_end)
						neg_closed = true;
				}
				else
				{
					if (next_edge == pos_seed)
					{
						no_split = true;
						break;
					}
					if (next_edge == neg_seed)
						neg_closed = true;
				}
			}

			if ((pos_closed && (neg_closed || neg_count >= pos_count)) ||
			    (neg_closed && (pos_closed || pos_count >= neg_count)))
			{
				break;
			}
		}

		SPI_freetuptable(SPI_tuptable);

		if ((pos_closed && (neg_closed || neg_count >= pos_count)) ||
		    (neg_closed && (pos_closed || pos_count >= neg_count)))
		{
			break;
		}

		if (batch_size < 64)
			batch_size *= 2;
	}

	SPI_cursor_close(portal);

	if (no_split)
	{
		if (pos_edges)
			pfree(pos_edges);
		if (neg_edges)
			pfree(neg_edges);
		*numelems = 0;
		return NULL;
	}

	if (!saw_any_row)
	{
		char edge_id_buf[LWT_BE_INT64_BUFSIZE];
		if (pos_edges)
			pfree(pos_edges);
		if (neg_edges)
			pfree(neg_edges);
		cberror(topo->be_data,
			"No edge with id %s in Topology \"%s\"",
			lwt_be_int64_to_str(pos_seed, edge_id_buf),
			topo->name);
		*numelems = UINT64_MAX;
		return NULL;
	}

	if (!pos_closed && !neg_closed)
	{
		char edge_id_buf[LWT_BE_INT64_BUFSIZE];
		if (pos_edges)
			pfree(pos_edges);
		if (neg_edges)
			pfree(neg_edges);
		cberror(topo->be_data,
			"Corrupted topology: ring of edge %s is topologically non-closed",
			lwt_be_int64_to_str(pos_seed, edge_id_buf));
		*numelems = UINT64_MAX;
		return NULL;
	}

	if (pos_closed && neg_closed && pos_count == neg_count)
	{
		*numelems = pos_count;
		if (out_sedge)
			*out_sedge = pos_seed;
		if (out_other_edges)
			*out_other_edges = neg_edges;
		else if (neg_edges)
			pfree(neg_edges);
		return pos_edges;
	}

	if (pos_closed && (!neg_closed || pos_count < neg_count))
	{
		if (neg_edges)
			pfree(neg_edges);
		*numelems = pos_count;
		if (out_sedge)
			*out_sedge = pos_seed;
		return pos_edges;
	}

	if (pos_edges)
		pfree(pos_edges);
	*numelems = neg_count;
	if (out_sedge)
		*out_sedge = neg_seed;
	return neg_edges;
}

static LWT_ELEMID *
cb_getShorterRingEdges(const LWT_BE_TOPOLOGY *topo,
		       LWT_ELEMID edge,
		       uint64_t *numelems,
		       LWT_ELEMID *out_sedge,
		       LWT_ELEMID **out_other_edges)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	Portal portal;
	Oid argtypes[3];
	Datum values[3];
	Oid idtype;
	LWT_ELEMID pos_seed = edge > 0 ? edge : -edge;
	LWT_ELEMID neg_seed = -pos_seed;

	if (out_other_edges)
		*out_other_edges = NULL;
	if (out_sedge)
		*out_sedge = pos_seed;

	if (edge <= 0)
	{
		cberror(topo->be_data, "cb_getShorterRingEdges expects positive edge id");
		*numelems = UINT64_MAX;
		return NULL;
	}

	if (topo->table_prefix)
		return get_overlay_ring_edges(topo, edge, numelems, 0, true, out_sedge, out_other_edges);

	idtype = topo->usesLargeIDs ? INT8OID : INT4OID;
	argtypes[0] = idtype;
	argtypes[1] = idtype;
	argtypes[2] = idtype;
	values[0] = topo->usesLargeIDs ? Int64GetDatum(pos_seed) : Int32GetDatum((int32)pos_seed);
	values[1] = topo->usesLargeIDs ? Int64GetDatum(neg_seed) : Int32GetDatum((int32)neg_seed);
	values[2] = topo->usesLargeIDs ? Int64GetDatum(pos_seed) : Int32GetDatum((int32)pos_seed);

	initStringInfo(sql);
	appendStringInfo(sql,
			 "WITH RECURSIVE edgering AS ( "
			 "SELECT s.side, s.sedge AS signed_edge_id, e.next_left_edge, e.next_right_edge "
			 "FROM (VALUES (1, $1), (-1, $2)) AS s(side, sedge) "
			 "JOIN %s.\"edge_data\" e ON e.edge_id = $3 "
			 "UNION "
			 "SELECT p.side, "
			 "CASE WHEN p.signed_edge_id < 0 THEN p.next_right_edge ELSE p.next_left_edge END, "
			 "e.next_left_edge, e.next_right_edge "
			 "FROM edgering p "
			 "JOIN %s.\"edge_data\" e ON e.edge_id = abs("
			 "CASE WHEN p.signed_edge_id < 0 THEN p.next_right_edge ELSE p.next_left_edge END) "
			 "WHERE CASE WHEN p.signed_edge_id < 0 THEN p.next_right_edge ELSE p.next_left_edge END "
			 "NOT IN ($1, $2) "
			 ") "
			 "SELECT side, signed_edge_id, "
			 "CASE WHEN signed_edge_id < 0 THEN next_right_edge ELSE next_left_edge END AS next_edge "
			 "FROM edgering",
			 topo->quoted_name,
			 topo->quoted_name);

	POSTGIS_DEBUGF(1, "cb_getShorterRingEdges query: %s", sql->data);

	portal = SPI_cursor_open_with_args(NULL, sql->data, 3, argtypes, values, NULL, !topo->be_data->data_changed, 0);
	pfree(sqldata.data);
	MemoryContextSwitchTo(oldcontext);
	if (!portal)
	{
		cberror(topo->be_data, "SPI_cursor_open_with_args failed for getShorterRingEdges");
		*numelems = UINT64_MAX;
		return NULL;
	}

	return fetch_shorter_ring_cursor(
	    topo, portal, pos_seed, neg_seed, pos_seed, neg_seed, false, numelems, out_sedge, out_other_edges);
}

static LWT_ELEMID *
cb_getShorterSplitRingEdges(const LWT_BE_TOPOLOGY *topo,
			    LWT_ELEMID new_edge_id,
			    LWT_ELEMID pos_start,
			    LWT_ELEMID pos_end,
			    LWT_ELEMID neg_start,
			    LWT_ELEMID neg_end,
			    uint64_t *numelems,
			    LWT_ELEMID *out_sedge,
			    LWT_ELEMID **out_other_edges)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	Oid idtype;

	if (out_other_edges)
		*out_other_edges = NULL;
	if (out_sedge)
		*out_sedge = pos_start ? new_edge_id : -new_edge_id;

	if (new_edge_id <= 0 || (!pos_start && !neg_start))
	{
		cberror(topo->be_data, "cb_getShorterSplitRingEdges called with invalid arguments");
		*numelems = UINT64_MAX;
		return NULL;
	}

	if (topo->table_prefix)
		return get_overlay_ring_edges_impl(topo,
						   new_edge_id,
						   pos_start,
						   pos_end,
						   neg_start,
						   neg_end,
						   true,
						   numelems,
						   0,
						   pos_start && neg_start,
						   out_sedge,
						   out_other_edges);

	idtype = topo->usesLargeIDs ? INT8OID : INT4OID;

	if (!pos_start || !neg_start)
	{
		LWT_ELEMID seed = pos_start ? new_edge_id : -new_edge_id;
		LWT_ELEMID start = pos_start ? pos_start : neg_start;
		LWT_ELEMID end_edge = pos_start ? pos_end : neg_end;
		LWT_ELEMID opp_end = pos_start ? neg_end : pos_end;
		Oid argtypes[3] = {idtype, idtype, idtype};
		Datum values[3];
		int spi_result;
		LWT_ELEMID *edges;
		TupleDesc rowdesc;
		uint64_t i;
		bool closed = false;
		bool no_split = false;

		values[0] = topo->usesLargeIDs ? Int64GetDatum(start) : Int32GetDatum((int32)start);
		values[1] = topo->usesLargeIDs ? Int64GetDatum(end_edge) : Int32GetDatum((int32)end_edge);
		values[2] = topo->usesLargeIDs ? Int64GetDatum(opp_end) : Int32GetDatum((int32)opp_end);

		initStringInfo(sql);
		appendStringInfo(
		    sql,
		    "WITH RECURSIVE edgering AS ( "
		    "SELECT $1 AS signed_edge_id, e.next_left_edge, e.next_right_edge "
		    "FROM %s.\"edge_data\" e WHERE e.edge_id = abs($1) "
		    "UNION "
		    "SELECT "
		    "CASE WHEN p.signed_edge_id < 0 THEN p.next_right_edge ELSE p.next_left_edge END, "
		    "e.next_left_edge, e.next_right_edge "
		    "FROM edgering p "
		    "JOIN %s.\"edge_data\" e ON e.edge_id = abs("
		    "CASE WHEN p.signed_edge_id < 0 THEN p.next_right_edge ELSE p.next_left_edge END) "
		    "WHERE p.signed_edge_id NOT IN ($2, $3) "
		    "AND CASE WHEN p.signed_edge_id < 0 THEN p.next_right_edge ELSE p.next_left_edge END <> $1 "
		    ") "
		    "SELECT signed_edge_id, "
		    "CASE WHEN signed_edge_id < 0 THEN next_right_edge ELSE next_left_edge END AS next_edge "
		    "FROM edgering",
		    topo->quoted_name,
		    topo->quoted_name);

		POSTGIS_DEBUGF(1, "cb_getShorterSplitRingEdges single query: %s", sql->data);
		spi_result =
		    SPI_execute_with_args(sql->data, 3, argtypes, values, NULL, !topo->be_data->data_changed, 0);
		pfree(sqldata.data);
		MemoryContextSwitchTo(oldcontext);
		if (spi_result != SPI_OK_SELECT)
		{
			cberror(topo->be_data, "SPI_execute_with_args failed for getShorterSplitRingEdges");
			*numelems = UINT64_MAX;
			return NULL;
		}
		if (!SPI_processed)
		{
			char edge_id_buf[LWT_BE_INT64_BUFSIZE];
			cberror(topo->be_data,
				"No edge with id %s in Topology \"%s\"",
				lwt_be_int64_to_str(ABS(start), edge_id_buf),
				topo->name);
			*numelems = UINT64_MAX;
			return NULL;
		}

		edges = palloc(sizeof(LWT_ELEMID) * (SPI_processed + 1));
		edges[0] = seed;
		rowdesc = SPI_tuptable->tupdesc;
		for (i = 0; i < SPI_processed; ++i)
		{
			HeapTuple row = SPI_tuptable->vals[i];
			bool isnull;
			Datum dat;
			int64 seid;

			dat = SPI_getbinval(row, rowdesc, 1, &isnull);
			if (isnull)
			{
				pfree(edges);
				SPI_freetuptable(SPI_tuptable);
				cberror(topo->be_data, "Found edge with NULL edge_id");
				*numelems = UINT64_MAX;
				return NULL;
			}
			seid = tuple_get_int64(rowdesc, 1, dat);

			(void)SPI_getbinval(row, rowdesc, 2, &isnull);
			if (isnull)
			{
				char edge_id_buf[LWT_BE_INT64_BUFSIZE];
				const char *sidetext = seid > 0 ? "left" : "right";
				pfree(edges);
				SPI_freetuptable(SPI_tuptable);
				cberror(topo->be_data,
					"Edge %s has NULL next_%s_edge",
					lwt_be_int64_to_str(seid, edge_id_buf),
					sidetext);
				*numelems = UINT64_MAX;
				return NULL;
			}

			edges[i + 1] = seid;
			if (opp_end && seid == opp_end)
			{
				no_split = true;
				break;
			}
			if (seid == end_edge)
			{
				closed = true;
				break;
			}
		}
		SPI_freetuptable(SPI_tuptable);

		if (no_split)
		{
			pfree(edges);
			*numelems = 0;
			return NULL;
		}
		if (!closed)
		{
			char edge_id_buf[LWT_BE_INT64_BUFSIZE];
			pfree(edges);
			cberror(topo->be_data,
				"Corrupted topology: ring of edge %s is topologically non-closed",
				lwt_be_int64_to_str(seed, edge_id_buf));
			*numelems = UINT64_MAX;
			return NULL;
		}

		*numelems = i + 2;
		if (out_sedge)
			*out_sedge = seed;
		return edges;
	}

	{
		Portal portal;
		Oid argtypes[4] = {idtype, idtype, idtype, idtype};
		Datum values[4];

		values[0] = topo->usesLargeIDs ? Int64GetDatum(pos_start) : Int32GetDatum((int32)pos_start);
		values[1] = topo->usesLargeIDs ? Int64GetDatum(neg_start) : Int32GetDatum((int32)neg_start);
		values[2] = topo->usesLargeIDs ? Int64GetDatum(pos_end) : Int32GetDatum((int32)pos_end);
		values[3] = topo->usesLargeIDs ? Int64GetDatum(neg_end) : Int32GetDatum((int32)neg_end);

		initStringInfo(sql);
		appendStringInfo(
		    sql,
		    "WITH RECURSIVE edgering AS ( "
		    "SELECT s.side, s.sedge AS signed_edge_id, e.next_left_edge, e.next_right_edge "
		    "FROM (VALUES (1, $1), (-1, $2)) AS s(side, sedge) "
		    "JOIN %s.\"edge_data\" e ON e.edge_id = abs(s.sedge) "
		    "UNION "
		    "SELECT p.side, "
		    "CASE WHEN p.signed_edge_id < 0 THEN p.next_right_edge ELSE p.next_left_edge END, "
		    "e.next_left_edge, e.next_right_edge "
		    "FROM edgering p "
		    "JOIN %s.\"edge_data\" e ON e.edge_id = abs("
		    "CASE WHEN p.signed_edge_id < 0 THEN p.next_right_edge ELSE p.next_left_edge END) "
		    "WHERE p.signed_edge_id NOT IN ($3, $4) "
		    "AND CASE WHEN p.signed_edge_id < 0 THEN p.next_right_edge ELSE p.next_left_edge END "
		    "NOT IN ($1, $2) "
		    ") "
		    "SELECT side, signed_edge_id, "
		    "CASE WHEN signed_edge_id < 0 THEN next_right_edge ELSE next_left_edge END AS next_edge "
		    "FROM edgering",
		    topo->quoted_name,
		    topo->quoted_name);

		POSTGIS_DEBUGF(1, "cb_getShorterSplitRingEdges dual query: %s", sql->data);
		portal = SPI_cursor_open_with_args(
		    NULL, sql->data, 4, argtypes, values, NULL, !topo->be_data->data_changed, 0);
		pfree(sqldata.data);
		MemoryContextSwitchTo(oldcontext);
		if (!portal)
		{
			cberror(topo->be_data, "SPI_cursor_open_with_args failed for getShorterSplitRingEdges");
			*numelems = UINT64_MAX;
			return NULL;
		}

		return fetch_shorter_ring_cursor(topo,
						 portal,
						 new_edge_id,
						 -new_edge_id,
						 pos_end,
						 neg_end,
						 true,
						 numelems,
						 out_sedge,
						 out_other_edges);
	}
}

static LWT_ISO_NODE *
cb_getNodeById(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields)
{
	LWT_ISO_NODE *nodes;
	int spi_result;

	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	uint64_t i;
	MemoryContext oldcontext = CurrentMemoryContext;

	initStringInfo(sql);
	appendStringInfoString(sql, "SELECT ");
	addNodeFields(sql, fields);
	appendStringInfo(sql, " FROM %s.\"%snode\"", topo->quoted_name, topology_table_prefix(topo));
	appendStringInfoString(sql, " WHERE node_id IN (");
	// add all identifiers here
	for (i = 0; i < *numelems; ++i)
	{
		appendStringInfo(sql, "%s%" LWTFMT_ELEMID, (i ? "," : ""), ids[i]);
	}
	appendStringInfoString(sql, ")");
	POSTGIS_DEBUGF(1, "cb_getNodeById query: %s", sql->data);
	spi_result = SPI_execute(sql->data, !topo->be_data->data_changed, *numelems);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		*numelems = -1;
		return NULL;
	}
	pfree(sqldata.data);

	POSTGIS_DEBUGF(1, "cb_getNodeById: edge query returned " UINT64_FORMAT " rows", SPI_processed);
	*numelems = SPI_processed;
	if (!SPI_processed)
	{
		return NULL;
	}

	nodes = palloc0(sizeof(LWT_ISO_NODE) * *numelems);
	for (i = 0; i < *numelems; ++i)
	{
		HeapTuple row = SPI_tuptable->vals[i];
		fillNodeFields(&nodes[i], row, SPI_tuptable->tupdesc, fields);
	}

	SPI_freetuptable(SPI_tuptable);

	return nodes;
}

static LWT_ISO_NODE *
cb_getNodeByFace(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t *numelems, int fields, const GBOX *box)
{
	LWT_ISO_NODE *nodes;
	int spi_result;
	MemoryContext oldcontext = CurrentMemoryContext;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	uint64_t i;

	initStringInfo(sql);
	appendStringInfoString(sql, "SELECT ");
	addNodeFields(sql, fields);
	appendStringInfo(sql, " FROM %s.\"%snode\"", topo->quoted_name, topology_table_prefix(topo));
	appendStringInfoString(sql, " WHERE containing_face IN (");
	// add all identifiers here
	for (i = 0; i < *numelems; ++i)
	{
		appendStringInfo(sql, "%s%" LWTFMT_ELEMID, (i ? "," : ""), ids[i]);
	}
	appendStringInfoString(sql, ")");
	if (box)
	{
		appendStringInfoString(sql, " AND ");
		append_box2d_overlap(sql, topo, "geom", box);
	}
	POSTGIS_DEBUGF(1, "cb_getNodeByFace query: %s", sql->data);
	POSTGIS_DEBUGF(1, "data_changed is %d", topo->be_data->data_changed);
	spi_result = SPI_execute(sql->data, !topo->be_data->data_changed, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		*numelems = UINT64_MAX;
		return NULL;
	}
	pfree(sqldata.data);

	POSTGIS_DEBUGF(1, "cb_getNodeByFace: edge query returned " UINT64_FORMAT " rows", SPI_processed);
	*numelems = SPI_processed;
	if (!SPI_processed)
	{
		return NULL;
	}

	nodes = palloc0(sizeof(LWT_ISO_NODE) * *numelems);
	for (i = 0; i < *numelems; ++i)
	{
		HeapTuple row = SPI_tuptable->vals[i];
		fillNodeFields(&nodes[i], row, SPI_tuptable->tupdesc, fields);
	}

	SPI_freetuptable(SPI_tuptable);

	return nodes;
}

/*
 * Execute a 2D point-distance SPI query using binary geometry and float8
 * parameters so tolerance values never round through %g text formatting.
 */
static bool
cb_execPointWithinDistance2D(const LWT_BE_TOPOLOGY *topo,
			     const char *fn_name,
			     StringInfo fldsdata,
			     const char *table_name,
			     bool point_first,
			     const char *zero_dist_pred,
			     const LWPOINT *pt,
			     double dist,
			     int64_t limit,
			     uint64_t *numelems,
			     bool *handled_exists)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	GSERIALIZED *pts;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	Datum values[2];
	Oid argtypes[2];
	int nargs = 1;
	int spi_result;

	*handled_exists = false;

	pts = geometry_serialize(lwpoint_as_lwgeom(pt));
	if (!pts)
	{
		pfree(fldsdata->data);
		cberror(topo->be_data, "%s: could not serialize query point", fn_name);
		*numelems = UINT64_MAX;
		return false;
	}

	initStringInfo(sql);
	if (limit == -1)
		appendStringInfoString(sql, "SELECT EXISTS ( SELECT 1");
	else
		appendStringInfo(sql, "SELECT %s", fldsdata->data);
	pfree(fldsdata->data);

	appendStringInfo(sql,
			 " FROM %s.\"%s%s\" WHERE %s.",
			 topo->quoted_name,
			 topology_table_prefix(topo),
			 table_name,
			 topo->postgis_schema);

	if (dist)
	{
		appendStringInfoString(sql, point_first ? "ST_DWithin($1, geom, $2)" : "ST_DWithin(geom, $1, $2)");
		values[1] = Float8GetDatum(dist);
		argtypes[1] = FLOAT8OID;
		nargs = 2;
	}
	else
	{
		appendStringInfoString(sql, zero_dist_pred);
	}

	if (limit == -1)
		appendStringInfoString(sql, ")");
	else if (limit > 0)
		appendStringInfo(sql, " LIMIT " INT64_FORMAT, limit);

	POSTGIS_DEBUGF(1, "%s: query is: %s", fn_name, sql->data);

	values[0] = PointerGetDatum(pts);
	argtypes[0] = topo->geometryOID;

	spi_result = SPI_execute_with_args(
	    sql->data, nargs, argtypes, values, NULL, !topo->be_data->data_changed, limit >= 0 ? limit : 0);
	MemoryContextSwitchTo(oldcontext);
	pfree(pts);
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		*numelems = UINT64_MAX;
		return false;
	}
	pfree(sqldata.data);

	POSTGIS_DEBUGF(1,
		       "%s: query (limited by " INT64_FORMAT ") returned " UINT64_FORMAT " rows",
		       fn_name,
		       limit,
		       SPI_processed);
	*numelems = SPI_processed;
	if (!SPI_processed)
		return true;

	if (limit == -1)
	{
		Datum dat;
		bool isnull = false;
		bool exists;

		dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
		exists = !isnull && DatumGetBool(dat);
		*numelems = exists ? 1 : 0;
		POSTGIS_DEBUGF(1, "%s: exists ? " UINT64_FORMAT, fn_name, *numelems);
		SPI_freetuptable(SPI_tuptable);
		*handled_exists = true;
	}

	return true;
}

static LWT_ISO_EDGE *
cb_getEdgeWithinDistance2D(const LWT_BE_TOPOLOGY *topo,
			   const LWPOINT *pt,
			   double dist,
			   uint64_t *numelems,
			   int fields,
			   int64_t limit)
{
	LWT_ISO_EDGE *edges;
	StringInfoData fldsdata;
	bool handled_exists = false;

	initStringInfo(&fldsdata);
	if (limit >= 0)
		addEdgeFields(&fldsdata, fields, 0);

	if (!cb_execPointWithinDistance2D(topo,
					  "cb_getEdgeWithinDistance2D",
					  &fldsdata,
					  "edge_data",
					  true,
					  "ST_Within($1, geom)",
					  pt,
					  dist,
					  limit,
					  numelems,
					  &handled_exists) ||
	    handled_exists || !*numelems)
		return NULL;

	edges = palloc0(sizeof(*edges) * *numelems);
	for (uint64_t i = 0; i < *numelems; ++i)
	{
		HeapTuple row = SPI_tuptable->vals[i];
		fillEdgeFields(&edges[i], row, SPI_tuptable->tupdesc, fields);
	}

	SPI_freetuptable(SPI_tuptable);

	return edges;
}

static LWT_ISO_NODE *
cb_getNodeWithinDistance2D(const LWT_BE_TOPOLOGY *topo,
			   const LWPOINT *pt,
			   double dist,
			   uint64_t *numelems,
			   int fields,
			   int64_t limit)
{
	LWT_ISO_NODE *nodes;
	StringInfoData fldsdata;
	bool handled_exists = false;

	initStringInfo(&fldsdata);
	if (limit >= 0)
	{
		if (fields)
			addNodeFields(&fldsdata, fields);
		else
		{
			char limit_str[LWT_BE_INT64_BUFSIZE];
			lwpgwarning(
			    "liblwgeom-topo invoked 'getNodeWithinDistance2D' "
			    "backend callback with limit=%s and no fields",
			    lwt_be_int64_to_str(limit, limit_str));
			appendStringInfoString(&fldsdata, "*");
		}
	}

	if (!cb_execPointWithinDistance2D(topo,
					  "cb_getNodeWithinDistance2D",
					  &fldsdata,
					  "node",
					  false,
					  "ST_Equals(geom, $1)",
					  pt,
					  dist,
					  limit,
					  numelems,
					  &handled_exists) ||
	    handled_exists || !*numelems)
		return NULL;

	nodes = palloc0(sizeof(*nodes) * *numelems);
	for (uint64_t i = 0; i < *numelems; ++i)
	{
		HeapTuple row = SPI_tuptable->vals[i];
		fillNodeFields(&nodes[i], row, SPI_tuptable->tupdesc, fields);
	}

	SPI_freetuptable(SPI_tuptable);

	return nodes;
}

static int
cb_insertNodes(const LWT_BE_TOPOLOGY *topo, LWT_ISO_NODE *nodes, uint64_t numelems)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	uint64_t i;

	if (topology_write_rejected(topo))
		return 0;

	initStringInfo(sql);
	appendStringInfo(sql, "INSERT INTO %s.node (", topo->quoted_name);
	addNodeFields(sql, LWT_COL_NODE_ALL);
	appendStringInfoString(sql, ") VALUES ");
	for (i = 0; i < numelems; ++i)
	{
		if (i)
			appendStringInfoString(sql, ",");
		// TODO: prepare and execute ?
		addNodeValues(sql, &nodes[i], LWT_COL_NODE_ALL, topo->postgis_schema);
	}
	appendStringInfoString(sql, " RETURNING node_id");

	POSTGIS_DEBUGF(1, "cb_insertNodes query: %s", sql->data);

	spi_result = SPI_execute(sql->data, false, numelems);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_INSERT_RETURNING)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return 0;
	}
	pfree(sqldata.data);

	if (SPI_processed)
		topo->be_data->data_changed = true;

	if (SPI_processed != numelems)
	{
		char processed_str[LWT_BE_INT64_BUFSIZE];
		char expected_str[LWT_BE_INT64_BUFSIZE];
		cberror(topo->be_data,
			"processed %s rows, expected %s",
			lwt_be_uint64_to_str((uint64)SPI_processed, processed_str),
			lwt_be_uint64_to_str((uint64)numelems, expected_str));
		return 0;
	}

	/* Set node_id (could skip this if none had it set to -1) */
	/* TODO: check for -1 values in the first loop */
	for (i = 0; i < numelems; ++i)
	{
		if (nodes[i].node_id != -1)
			continue;
		fillNodeFields(&nodes[i], SPI_tuptable->vals[i], SPI_tuptable->tupdesc, LWT_COL_NODE_NODE_ID);
	}

	SPI_freetuptable(SPI_tuptable);

	return 1;
}

typedef struct {
	TopoStateGuard base;
	bool previous_active;
	bool previous_inserted;
	const LWT_BE_TOPOLOGY *previous_topo;
	HTAB *previous_owned_edges;
	MemoryContext previous_owned_ctx;
} BatchPivotGuard;

static void
batch_pivot_restore(TopoStateGuard *base)
{
	BatchPivotGuard *guard = (BatchPivotGuard *)base;

	be_data.batch_pivot_active = guard->previous_active;
	be_data.batch_pivot_inserted = guard->previous_inserted;
	be_data.batch_pivot_topo = guard->previous_topo;
	be_data.batch_owned_edges = guard->previous_owned_edges;
	be_data.batch_owned_ctx = guard->previous_owned_ctx;
}

static void
_record_batch_owned_edge(LWT_BE_DATA *bd, LWT_ELEMID edge_id)
{
	if (!bd->batch_owned_ctx)
		return;
	if (!bd->batch_owned_edges)
	{
		HASHCTL ctl = {0};
		ctl.keysize = sizeof(LWT_ELEMID);
		ctl.entrysize = sizeof(LWT_ELEMID);
		ctl.hcxt = bd->batch_owned_ctx;
		bd->batch_owned_edges =
		    hash_create("Topology batch owned edges", 64, &ctl, HASH_ELEM | HASH_BLOBS | HASH_CONTEXT);
	}
	hash_search(bd->batch_owned_edges, &edge_id, HASH_ENTER, NULL);
}

static bool
_can_use_batch_pivot_face(const LWT_BE_TOPOLOGY *topo)
{
	Oid nsp_oid;
	Oid face_oid;
	Oid edge_oid;
	Oid userid;

	if (!topo || !topo->name)
		return false;
	nsp_oid = get_namespace_oid(topo->name, true);
	if (!OidIsValid(nsp_oid))
		return false;
	face_oid = get_relname_relid("face", nsp_oid);
	if (!OidIsValid(face_oid))
		return false;
	edge_oid = get_relname_relid("edge_data", nsp_oid);
	if (!OidIsValid(edge_oid))
		return false;
	userid = GetUserId();
	return pg_class_aclcheck(face_oid, userid, ACL_SELECT) == ACLCHECK_OK &&
	       pg_class_aclcheck(face_oid, userid, ACL_INSERT) == ACLCHECK_OK &&
	       pg_class_aclcheck(face_oid, userid, ACL_DELETE) == ACLCHECK_OK &&
	       pg_class_aclcheck(edge_oid, userid, ACL_SELECT) == ACLCHECK_OK &&
	       pg_class_aclcheck(edge_oid, userid, ACL_UPDATE) == ACLCHECK_OK;
}

static bool
_check_batch_pivot(const LWT_BE_TOPOLOGY *topo, bool read_only, bool *occupied)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	char *sql = psprintf(
	    "SELECT 1 FROM %s.face WHERE face_id = -1 "
	    "UNION ALL SELECT 1 FROM %s.edge_data WHERE left_face = -1 OR right_face = -1",
	    topo->quoted_name,
	    topo->quoted_name);
	int spi_result = SPI_execute(sql, read_only, 1);

	MemoryContextSwitchTo(oldcontext);
	pfree(sql);
	if (spi_result != SPI_OK_SELECT)
		return false;
	*occupied = SPI_processed > 0;
	SPI_freetuptable(SPI_tuptable);
	return true;
}

static bool
_has_preexisting_pivot_or_unlabelled(const LWT_BE_TOPOLOGY *topo)
{
	bool occupied;

	/* Fall back to incremental mode if preflight state cannot be read. */
	return !_check_batch_pivot(topo, !topo->be_data->data_changed, &occupied) || occupied;
}

static bool
_ensure_batch_pivot_face(const LWT_BE_TOPOLOGY *topo)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	StringInfoData sql;
	int spi_result;
	bool occupied;

	if (!topo->be_data->batch_pivot_active || topo->be_data->batch_pivot_topo != topo ||
	    topo->be_data->batch_pivot_inserted)
		return true;

	/* Use a fresh snapshot to see changes made by triggers since preflight. */
	if (!_check_batch_pivot(topo, false, &occupied))
	{
		cberror(topo->be_data, "Failed checking topology batch pivot state");
		return false;
	}
	if (occupied)
	{
		/* Preflight verified no -1 face or unlabelled edges existed. If a
		 * trigger introduced them mid-batch, reject rather than silently
		 * disabling the pivot guard and sweeping up unrelated edges. */
		cberror(topo->be_data,
			"Cannot use batch face resolution: face -1 or unlabelled edges appeared after preflight");
		return false;
	}

	initStringInfo(&sql);
	appendStringInfo(&sql, "INSERT INTO %s.face(face_id) VALUES (-1)", topo->quoted_name);
	spi_result = SPI_execute(sql.data, false, 0);
	MemoryContextSwitchTo(oldcontext);
	if (spi_result != SPI_OK_INSERT || SPI_processed != 1)
	{
		pfree(sql.data);
		cberror(topo->be_data, "Failed creating temporary batch pivot face");
		return false;
	}
	topo->be_data->data_changed = true;
	topo->be_data->batch_pivot_inserted = true;
	pfree(sql.data);
	return true;
}

static int
cb_insertEdges(const LWT_BE_TOPOLOGY *topo, LWT_ISO_EDGE *edges, uint64_t numelems)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	uint64_t i;
	int needsEdgeIdReturn = 0;

	if (topology_write_rejected(topo))
		return -1;

	if (topo->be_data->batch_pivot_active && topo->be_data->batch_pivot_topo == topo &&
	    !topo->be_data->batch_pivot_inserted)
	{
		for (i = 0; i < numelems; ++i)
		{
			if (edges[i].face_left == -1 || edges[i].face_right == -1)
			{
				if (!_ensure_batch_pivot_face(topo))
					return -1;
				break;
			}
		}
	}

	initStringInfo(sql);
	/* NOTE: we insert into "edge", on which an insert rule is defined */
	appendStringInfo(sql, "INSERT INTO %s.edge_data (", topo->quoted_name);
	addEdgeFields(sql, LWT_COL_EDGE_ALL, 1);
	appendStringInfoString(sql, ") VALUES ");
	for (i = 0; i < numelems; ++i)
	{
		if (i)
			appendStringInfoString(sql, ",");
		// TODO: prepare and execute ?
		addEdgeValues(sql, &edges[i], LWT_COL_EDGE_ALL, 1, topo->postgis_schema);
		if (edges[i].edge_id == -1)
			needsEdgeIdReturn = 1;
	}
	if (needsEdgeIdReturn)
		appendStringInfoString(sql, " RETURNING edge_id");

	POSTGIS_DEBUGF(1, "cb_insertEdges query (" UINT64_FORMAT " elems): %s", numelems, sql->data);
	spi_result = SPI_execute(sql->data, false, numelems);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != (needsEdgeIdReturn ? SPI_OK_INSERT_RETURNING : SPI_OK_INSERT))
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return -1;
	}
	pfree(sqldata.data);
	if (SPI_processed)
		topo->be_data->data_changed = true;
	POSTGIS_DEBUGF(1, "cb_insertEdges query processed " UINT64_FORMAT " rows", SPI_processed);
	if (SPI_processed != (uint64)numelems)
	{
		char processed_str[LWT_BE_INT64_BUFSIZE];
		char expected_str[LWT_BE_INT64_BUFSIZE];
		cberror(topo->be_data,
			"processed %s rows, expected %s",
			lwt_be_uint64_to_str((uint64)SPI_processed, processed_str),
			lwt_be_uint64_to_str((uint64)numelems, expected_str));
		return -1;
	}

	if (needsEdgeIdReturn)
	{
		/* Set node_id for items that need it */
		for (i = 0; i < SPI_processed; ++i)
		{
			if (edges[i].edge_id != -1)
				continue;
			fillEdgeFields(&edges[i], SPI_tuptable->vals[i], SPI_tuptable->tupdesc, LWT_COL_EDGE_EDGE_ID);
		}
	}

	if (topo->be_data->batch_pivot_active && topo->be_data->batch_pivot_topo == topo)
	{
		for (i = 0; i < numelems; ++i)
		{
			if (edges[i].face_left == -1 || edges[i].face_right == -1)
				_record_batch_owned_edge(topo->be_data, edges[i].edge_id);
		}
	}

	SPI_freetuptable(SPI_tuptable);

	return SPI_processed;
}

static int
cb_insertFaces(const LWT_BE_TOPOLOGY *topo, LWT_ISO_FACE *faces, uint64_t numelems)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	uint64_t i;
	int needsFaceIdReturn = 0;

	if (topology_write_rejected(topo))
		return -1;

	initStringInfo(sql);
	appendStringInfo(sql, "INSERT INTO %s.face (", topo->quoted_name);
	addFaceFields(sql, LWT_COL_FACE_ALL);
	appendStringInfoString(sql, ") VALUES ");
	for (i = 0; i < numelems; ++i)
	{
		if (i)
			appendStringInfoString(sql, ",");
		// TODO: prepare and execute ?
		addFaceValues(sql, &faces[i], topo->srid, topo->postgis_schema);
		if (faces[i].face_id == -1)
			needsFaceIdReturn = 1;
	}
	if (needsFaceIdReturn)
		appendStringInfoString(sql, " RETURNING face_id");

	POSTGIS_DEBUGF(1, "cb_insertFaces query (" UINT64_FORMAT " elems): %s", numelems, sql->data);
	spi_result = SPI_execute(sql->data, false, numelems);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != (needsFaceIdReturn ? SPI_OK_INSERT_RETURNING : SPI_OK_INSERT))
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return -1;
	}
	pfree(sqldata.data);
	if (SPI_processed)
		topo->be_data->data_changed = true;
	POSTGIS_DEBUGF(1, "cb_insertFaces query processed " UINT64_FORMAT " rows", SPI_processed);
	if (SPI_processed != numelems)
	{
		char processed_str[LWT_BE_INT64_BUFSIZE];
		char expected_str[LWT_BE_INT64_BUFSIZE];
		cberror(topo->be_data,
			"processed %s rows, expected %s",
			lwt_be_uint64_to_str((uint64)SPI_processed, processed_str),
			lwt_be_uint64_to_str((uint64)numelems, expected_str));
		return -1;
	}

	if (needsFaceIdReturn)
	{
		/* Set node_id for items that need it */
		for (i = 0; i < numelems; ++i)
		{
			if (faces[i].face_id != -1)
				continue;
			fillFaceFields(&faces[i], SPI_tuptable->vals[i], SPI_tuptable->tupdesc, LWT_COL_FACE_FACE_ID);
		}
	}

	SPI_freetuptable(SPI_tuptable);

	return SPI_processed;
}

static int
cb_updateEdges(const LWT_BE_TOPOLOGY *topo,
	       const LWT_ISO_EDGE *sel_edge,
	       int sel_fields,
	       const LWT_ISO_EDGE *upd_edge,
	       int upd_fields,
	       const LWT_ISO_EDGE *exc_edge,
	       int exc_fields)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;

	if (topology_write_rejected(topo))
		return -1;

	if (topo->be_data->batch_pivot_active && topo->be_data->batch_pivot_topo == topo &&
	    !topo->be_data->batch_pivot_inserted &&
	    (((upd_fields & LWT_COL_EDGE_FACE_LEFT) && upd_edge->face_left == -1) ||
	     ((upd_fields & LWT_COL_EDGE_FACE_RIGHT) && upd_edge->face_right == -1)))
	{
		if (!_ensure_batch_pivot_face(topo))
			return -1;
	}

	initStringInfo(sql);
	appendStringInfo(sql, "UPDATE %s.edge_data SET ", topo->quoted_name);
	addEdgeUpdate(sql, upd_edge, upd_fields, 1, updSet, topo->postgis_schema);
	if (exc_edge || sel_edge)
		appendStringInfoString(sql, " WHERE ");
	if (sel_edge)
	{
		addEdgeUpdate(sql, sel_edge, sel_fields, 1, updSel, topo->postgis_schema);
		if (exc_edge)
			appendStringInfoString(sql, " AND ");
	}
	if (exc_edge)
	{
		addEdgeUpdate(sql, exc_edge, exc_fields, 1, updNot, topo->postgis_schema);
	}

	POSTGIS_DEBUGF(1, "cb_updateEdges query: %s", sql->data);

	spi_result = SPI_execute(sql->data, false, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_UPDATE)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return -1;
	}
	pfree(sqldata.data);

	if (SPI_processed)
	{
		topo->be_data->data_changed = true;
		if (topo->be_data->batch_pivot_active && topo->be_data->batch_pivot_topo == topo && sel_edge &&
		    sel_fields == LWT_COL_EDGE_EDGE_ID &&
		    (((upd_fields & LWT_COL_EDGE_FACE_LEFT) && upd_edge->face_left == -1) ||
		     ((upd_fields & LWT_COL_EDGE_FACE_RIGHT) && upd_edge->face_right == -1)))
			_record_batch_owned_edge(topo->be_data, sel_edge->edge_id);
	}

	POSTGIS_DEBUGF(1, "cb_updateEdges: update query processed " UINT64_FORMAT " rows", SPI_processed);

	return SPI_processed;
}

/*
 * A dangling edge matches both predicates. Two separate UPDATEs would
 * rewrite its geometry index entry twice and briefly put different faces
 * on its two sides. Only change the sides that refer to the retired face.
 */
static bool
cb_updateMergedFaceEdges(const LWT_BE_TOPOLOGY *topo, LWT_ELEMID old_face, LWT_ELEMID new_face)
{
	static TopologyPlan plan = {.table = "edge_data"};
	const LWT_ELEMID ids[] = {old_face, new_face};
	const char *sql =
	    "UPDATE %s.edge_data SET "
	    "left_face = CASE WHEN left_face = $1 THEN $2 ELSE left_face END, "
	    "right_face = CASE WHEN right_face = $1 THEN $2 ELSE right_face END "
	    "WHERE left_face = $1 OR right_face = $1";

	if (split_tracker_reject_reentrant(topo))
		return false;

	return write_by_id(topo, &plan, sql, ids, lengthof(ids), SPI_OK_UPDATE) >= 0;
}

static int
cb_updateNodes(const LWT_BE_TOPOLOGY *topo,
	       const LWT_ISO_NODE *sel_node,
	       int sel_fields,
	       const LWT_ISO_NODE *upd_node,
	       int upd_fields,
	       const LWT_ISO_NODE *exc_node,
	       int exc_fields)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;

	if (topology_write_rejected(topo))
		return -1;

	if (sel_node && !exc_node && sel_fields == LWT_COL_NODE_CONTAINING_FACE &&
	    upd_fields == LWT_COL_NODE_CONTAINING_FACE && sel_node->containing_face != -1 &&
	    upd_node->containing_face != -1)
	{
		static TopologyPlan plan = {.table = "node"};
		const LWT_ELEMID ids[] = {sel_node->containing_face, upd_node->containing_face};
		const char *query = "UPDATE %s.node SET containing_face = $2 WHERE containing_face = $1";

		return write_by_id(topo, &plan, query, ids, lengthof(ids), SPI_OK_UPDATE);
	}

	initStringInfo(sql);
	appendStringInfo(sql, "UPDATE %s.node SET ", topo->quoted_name);
	addNodeUpdate(sql, upd_node, upd_fields, 1, updSet, topo->postgis_schema);
	if (exc_node || sel_node)
		appendStringInfoString(sql, " WHERE ");
	if (sel_node)
	{
		addNodeUpdate(sql, sel_node, sel_fields, 1, updSel, topo->postgis_schema);
		if (exc_node)
			appendStringInfoString(sql, " AND ");
	}
	if (exc_node)
	{
		addNodeUpdate(sql, exc_node, exc_fields, 1, updNot, topo->postgis_schema);
	}

	POSTGIS_DEBUGF(1, "cb_updateNodes: %s", sql->data);

	spi_result = SPI_execute(sql->data, false, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_UPDATE)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return -1;
	}
	pfree(sqldata.data);

	if (SPI_processed)
		topo->be_data->data_changed = true;

	POSTGIS_DEBUGF(1, "cb_updateNodes: update query processed " UINT64_FORMAT " rows", SPI_processed);

	return SPI_processed;
}

static int
cb_updateNodesById(const LWT_BE_TOPOLOGY *topo, const LWT_ISO_NODE *nodes, uint64_t numnodes, int fields)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	uint64_t i;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	const char *sep = "";
	const char *sep1 = ",";

	if (topology_write_rejected(topo))
		return -1;

	if (!fields)
	{
		cberror(topo->be_data, "updateNodesById callback called with no update fields!");
		return -1;
	}

	POSTGIS_DEBUGF(1,
		       "cb_updateNodesById got " UINT64_FORMAT
		       " nodes to update"
		       " (fields:%d)",
		       numnodes,
		       fields);

	initStringInfo(sql);
	appendStringInfoString(sql, "WITH newnodes(node_id,");
	addNodeFields(sql, fields);
	appendStringInfoString(sql, ") AS ( VALUES ");
	for (i = 0; i < numnodes; ++i)
	{
		const LWT_ISO_NODE *node = &(nodes[i]);
		if (i)
			appendStringInfoString(sql, ",");
		addNodeValues(sql, node, LWT_COL_NODE_NODE_ID | fields, topo->postgis_schema);
	}
	appendStringInfo(sql, " ) UPDATE %s.node n SET ", topo->quoted_name);

	/* TODO: turn the following into a function */
	if (fields & LWT_COL_NODE_NODE_ID)
	{
		appendStringInfo(sql, "%snode_id = o.node_id", sep);
		sep = sep1;
	}
	if (fields & LWT_COL_NODE_CONTAINING_FACE)
	{
		appendStringInfo(sql, "%scontaining_face = o.containing_face", sep);
		sep = sep1;
	}
	if (fields & LWT_COL_NODE_GEOM)
	{
		appendStringInfo(sql, "%sgeom = o.geom", sep);
	}

	appendStringInfo(sql, " FROM newnodes o WHERE n.node_id = o.node_id");

	POSTGIS_DEBUGF(1, "cb_updateNodesById query: %s", sql->data);

	spi_result = SPI_execute(sql->data, false, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_UPDATE)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return -1;
	}
	pfree(sqldata.data);

	if (SPI_processed)
		topo->be_data->data_changed = true;

	POSTGIS_DEBUGF(1, "cb_updateNodesById: update query processed " UINT64_FORMAT " rows", SPI_processed);

	return SPI_processed;
}

static uint64_t
cb_updateFacesById(const LWT_BE_TOPOLOGY *topo, const LWT_ISO_FACE *faces, uint64_t numfaces)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;

	if (topology_write_rejected(topo))
		return UINT64_MAX;

	initStringInfo(sql);
	if (numfaces == 1 && (topo->usesLargeIDs || (faces->face_id >= INT32_MIN && faces->face_id <= INT32_MAX)))
	{
		static TopologyPlan plan = {.table = "face"};
		LWGEOM *line = _box2d_to_lwgeom(faces->mbr, topo->srid);
		GSERIALIZED *geom = geometry_serialize(line);
		Oid types[] = {topo->usesLargeIDs ? INT8OID : INT4OID, topo->geometryOID};
		Datum values[] = {topo->usesLargeIDs ? Int64GetDatum(faces->face_id) : Int32GetDatum(faces->face_id),
				  PointerGetDatum(geom)};

		lwgeom_free(line);
		appendStringInfo(sql,
				 "UPDATE %s.face SET mbr = %s.ST_Envelope($2) WHERE face_id = $1",
				 topo->quoted_name,
				 topo->postgis_schema);
		spi_result = execute_topology_plan(topo, &plan, sql->data, lengthof(types), types, values, false, 0);
		pfree(geom);
	}
	else
	{
		appendStringInfoString(sql, "WITH newfaces(id,mbr) AS ( VALUES ");
		for (uint64_t i = 0; i < numfaces; ++i)
		{
			const LWT_ISO_FACE *face = &(faces[i]);
			char *hexbox = _box2d_to_hexwkb(face->mbr, topo->srid);

			if (i)
				appendStringInfoChar(sql, ',');

			appendStringInfo(sql,
					 "(%" LWTFMT_ELEMID ", %s.ST_Envelope('%s'::%s.geometry))",
					 face->face_id,
					 topo->postgis_schema,
					 hexbox,
					 topo->postgis_schema);
			lwfree(hexbox);
		}
		appendStringInfo(sql,
				 ") UPDATE %s.face o SET mbr = i.mbr "
				 "FROM newfaces i WHERE o.face_id = i.id",
				 topo->quoted_name);

		spi_result = SPI_execute(sql->data, false, 0);
	}
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_UPDATE)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return UINT64_MAX;
	}
	pfree(sqldata.data);

	if (SPI_processed)
		topo->be_data->data_changed = true;

	POSTGIS_DEBUGF(1, "cb_updateFacesById: update query processed " UINT64_FORMAT " rows", SPI_processed);

	return SPI_processed;
}

static int
cb_updateEdgesById(const LWT_BE_TOPOLOGY *topo, const LWT_ISO_EDGE *edges, uint64_t numedges, int fields)
{
	const int both_faces = LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT;
	MemoryContext oldcontext = CurrentMemoryContext;
	uint64_t i;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	const char *sep = "";
	const char *sep1 = ",";

	if (topology_write_rejected(topo))
		return -1;

	if (!fields)
	{
		cberror(topo->be_data, "updateEdgesById callback called with no update fields!");
		return -1;
	}

	if (!numedges)
		return 0;

	if (topo->be_data->batch_pivot_active && topo->be_data->batch_pivot_topo == topo &&
	    (fields & (LWT_COL_EDGE_FACE_LEFT | LWT_COL_EDGE_FACE_RIGHT)))
	{
		bool needs_pivot = false;
		for (i = 0; i < numedges; ++i)
		{
			if (((fields & LWT_COL_EDGE_FACE_LEFT) && edges[i].face_left == -1) ||
			    ((fields & LWT_COL_EDGE_FACE_RIGHT) && edges[i].face_right == -1))
			{
				needs_pivot = true;
				break;
			}
		}
		if (needs_pivot)
		{
			if (!topo->be_data->batch_pivot_inserted && !_ensure_batch_pivot_face(topo))
				return -1;
			for (i = 0; i < numedges; ++i)
			{
				if (((fields & LWT_COL_EDGE_FACE_LEFT) && edges[i].face_left == -1) ||
				    ((fields & LWT_COL_EDGE_FACE_RIGHT) && edges[i].face_right == -1))
					_record_batch_owned_edge(topo->be_data, edges[i].edge_id);
			}
		}
	}

	/* A removal normally rewires one predecessor per direction. */
	if (numedges == 1 && fields == LWT_COL_EDGE_NEXT_LEFT)
	{
		static TopologyPlan plan = {.table = "edge_data"};
		const LWT_ELEMID ids[] = {edges->edge_id, edges->next_left};
		const char *query =
		    "UPDATE %s.edge_data SET next_left_edge = $2, abs_next_left_edge = abs($2) WHERE edge_id = $1";

		return write_by_id(topo, &plan, query, ids, lengthof(ids), SPI_OK_UPDATE);
	}
	if (numedges == 1 && fields == LWT_COL_EDGE_NEXT_RIGHT)
	{
		static TopologyPlan plan = {.table = "edge_data"};
		const LWT_ELEMID ids[] = {edges->edge_id, edges->next_right};
		const char *query =
		    "UPDATE %s.edge_data SET next_right_edge = $2, abs_next_right_edge = abs($2) WHERE edge_id = $1";

		return write_by_id(topo, &plan, query, ids, lengthof(ids), SPI_OK_UPDATE);
	}
	if (numedges == 1 && fields == (LWT_COL_EDGE_NEXT_LEFT | LWT_COL_EDGE_NEXT_RIGHT))
	{
		static TopologyPlan plan = {.table = "edge_data"};
		const LWT_ELEMID ids[] = {edges->edge_id, edges->next_left, edges->next_right};
		const char *query =
		    "UPDATE %s.edge_data SET next_left_edge = $2, abs_next_left_edge = abs($2), "
		    "next_right_edge = $3, abs_next_right_edge = abs($3) WHERE edge_id = $1";

		return write_by_id(topo, &plan, query, ids, lengthof(ids), SPI_OK_UPDATE);
	}

	/* A split can give both sides of a dangling edge the same new face.
	 * Keep that batch on the array path as well as the one-sided ones. */
	if (fields == LWT_COL_EDGE_FACE_LEFT || fields == LWT_COL_EDGE_FACE_RIGHT || fields == both_faces)
	{
		LWT_ELEMID const_face = (fields & LWT_COL_EDGE_FACE_LEFT) ? edges[0].face_left : edges[0].face_right;
		bool all_same = true;
		for (i = 0; i < numedges; ++i)
		{
			if (((fields & LWT_COL_EDGE_FACE_LEFT) && edges[i].face_left != const_face) ||
			    ((fields & LWT_COL_EDGE_FACE_RIGHT) && edges[i].face_right != const_face))
			{
				all_same = false;
				break;
			}
		}
		if (all_same)
		{
			const char *assignment;
			Oid idtype = topo->usesLargeIDs ? INT8OID : INT4OID;
			Datum values[2];
			Oid argtypes[2];

			if (fields == both_faces)
				assignment = "left_face = $1, right_face = $1";
			else
				assignment = fields == LWT_COL_EDGE_FACE_LEFT ? "left_face = $1" : "right_face = $1";

			initStringInfo(sql);
			values[0] = topo->usesLargeIDs ? Int64GetDatum(const_face) : Int32GetDatum((int32)const_face);
			argtypes[0] = idtype;

			if (numedges == 1)
			{
				appendStringInfo(sql,
						 "UPDATE %s.edge_data SET %s WHERE edge_id = $2",
						 topo->quoted_name,
						 assignment);
				values[1] = topo->usesLargeIDs ? Int64GetDatum(edges[0].edge_id)
							       : Int32GetDatum((int32)edges[0].edge_id);
				argtypes[1] = idtype;
			}
			else
			{
				Oid idarraytype = topo->usesLargeIDs ? INT8ARRAYOID : INT4ARRAYOID;
				int16 typlen;
				bool typbyval;
				char typalign;
				Datum *datum_ids;
				ArrayType *array_ids;

				get_typlenbyvalalign(idtype, &typlen, &typbyval, &typalign);
				datum_ids = palloc(sizeof(Datum) * numedges);
				for (i = 0; i < numedges; ++i)
				{
					datum_ids[i] = topo->usesLargeIDs ? Int64GetDatum(edges[i].edge_id)
									  : Int32GetDatum((int32)edges[i].edge_id);
				}
				array_ids =
				    construct_array(datum_ids, (int)numedges, idtype, typlen, typbyval, typalign);
				pfree(datum_ids);

				appendStringInfo(sql,
						 "UPDATE %s.edge_data SET %s WHERE edge_id = ANY($2)",
						 topo->quoted_name,
						 assignment);
				values[1] = PointerGetDatum(array_ids);
				argtypes[1] = idarraytype;
			}

			POSTGIS_DEBUGF(1, "cb_updateEdgesById query: %s", sql->data);
			spi_result = SPI_execute_with_args(sql->data, 2, argtypes, values, NULL, false, 0);
			if (numedges > 1)
				pfree(DatumGetPointer(values[1]));
			MemoryContextSwitchTo(oldcontext);
			if (spi_result != SPI_OK_UPDATE)
			{
				cberror(topo->be_data,
					"unexpected return (%d) from query execution: %s",
					spi_result,
					sql->data);
				pfree(sqldata.data);
				return -1;
			}
			pfree(sqldata.data);

			if (SPI_processed)
				topo->be_data->data_changed = true;

			POSTGIS_DEBUGF(1,
				       "cb_updateEdgesById: update query processed " UINT64_FORMAT " rows",
				       SPI_processed);

			return SPI_processed;
		}
	}

	initStringInfo(sql);
	appendStringInfoString(sql, "WITH newedges(edge_id,");
	addEdgeFields(sql, fields, 0);
	appendStringInfoString(sql, ") AS ( VALUES ");
	for (i = 0; i < numedges; ++i)
	{
		const LWT_ISO_EDGE *edge = &(edges[i]);
		if (i)
			appendStringInfoString(sql, ",");
		addEdgeValues(sql, edge, fields | LWT_COL_EDGE_EDGE_ID, 0, topo->postgis_schema);
	}
	appendStringInfo(sql, ") UPDATE %s.edge_data e SET ", topo->quoted_name);

	/* TODO: turn the following into a function */
	if (fields & LWT_COL_EDGE_START_NODE)
	{
		appendStringInfo(sql, "%sstart_node = o.start_node", sep);
		sep = sep1;
	}
	if (fields & LWT_COL_EDGE_END_NODE)
	{
		appendStringInfo(sql, "%send_node = o.end_node", sep);
		sep = sep1;
	}
	if (fields & LWT_COL_EDGE_FACE_LEFT)
	{
		appendStringInfo(sql, "%sleft_face = o.left_face", sep);
		sep = sep1;
	}
	if (fields & LWT_COL_EDGE_FACE_RIGHT)
	{
		appendStringInfo(sql, "%sright_face = o.right_face", sep);
		sep = sep1;
	}
	if (fields & LWT_COL_EDGE_NEXT_LEFT)
	{
		appendStringInfo(sql,
				 "%snext_left_edge = o.next_left_edge, "
				 "abs_next_left_edge = abs(o.next_left_edge)",
				 sep);
		sep = sep1;
	}
	if (fields & LWT_COL_EDGE_NEXT_RIGHT)
	{
		appendStringInfo(sql,
				 "%snext_right_edge = o.next_right_edge, "
				 "abs_next_right_edge = abs(o.next_right_edge)",
				 sep);
		sep = sep1;
	}
	if (fields & LWT_COL_EDGE_GEOM)
	{
		appendStringInfo(sql, "%sgeom = o.geom", sep);
	}

	appendStringInfo(sql, " FROM newedges o WHERE e.edge_id = o.edge_id");

	POSTGIS_DEBUGF(1, "cb_updateEdgesById query: %s", sql->data);

	spi_result = SPI_execute(sql->data, false, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_UPDATE)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return -1;
	}
	pfree(sqldata.data);

	if (SPI_processed)
		topo->be_data->data_changed = true;

	POSTGIS_DEBUGF(1, "cb_updateEdgesById: update query processed " UINT64_FORMAT " rows", SPI_processed);

	return SPI_processed;
}

static int
cb_deleteEdges(const LWT_BE_TOPOLOGY *topo, const LWT_ISO_EDGE *sel_edge, int sel_fields)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;

	if (topology_write_rejected(topo))
		return -1;

	if (sel_fields == LWT_COL_EDGE_EDGE_ID)
	{
		static TopologyPlan plan = {.table = "edge_data"};
		const char *query = "DELETE FROM %s.edge_data WHERE edge_id = $1";

		return write_by_id(topo, &plan, query, &sel_edge->edge_id, 1, SPI_OK_DELETE);
	}

	initStringInfo(sql);
	appendStringInfo(sql, "DELETE FROM %s.edge_data WHERE ", topo->quoted_name);
	addEdgeUpdate(sql, sel_edge, sel_fields, 0, updSel, topo->postgis_schema);

	POSTGIS_DEBUGF(1, "cb_deleteEdges: %s", sql->data);

	spi_result = SPI_execute(sql->data, false, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_DELETE)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return -1;
	}
	pfree(sqldata.data);

	if (SPI_processed)
		topo->be_data->data_changed = true;

	POSTGIS_DEBUGF(1, "cb_deleteEdges: delete query processed " UINT64_FORMAT " rows", SPI_processed);

	return SPI_processed;
}

static char *
extract_late_bound_nextval_seq(const char *default_expr)
{
	static const char prefix[] = "nextval(('";
	static const char suffix[] = "'::text)::regclass)";
	size_t prefix_len = sizeof(prefix) - 1;
	size_t suffix_len = sizeof(suffix) - 1;
	size_t expr_len = strlen(default_expr);
	const char *inner_start;
	const char *inner_end;
	char *out;
	size_t out_idx = 0;

	if (expr_len < prefix_len + suffix_len)
		return NULL;
	if (strncmp(default_expr, prefix, prefix_len) != 0)
		return NULL;
	if (strcmp(default_expr + expr_len - suffix_len, suffix) != 0)
		return NULL;

	inner_start = default_expr + prefix_len;
	inner_end = default_expr + expr_len - suffix_len;
	out = palloc(inner_end - inner_start + 1);
	for (const char *p = inner_start; p < inner_end; ++p)
	{
		if (*p == '\'')
		{
			/* Reject unescaped single quotes inside the literal argument. */
			if (p + 1 >= inner_end || p[1] != '\'')
			{
				pfree(out);
				return NULL;
			}
			++p;
		}
		out[out_idx++] = *p;
	}
	out[out_idx] = '\0';
	return out;
}

static LWT_ELEMID
cb_getNextEdgeId(const LWT_BE_TOPOLOGY *topo)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	bool isnull;
	Datum dat;
	Datum values[1];
	Oid lookup_argtypes[1] = {TEXTOID};
	Oid oid_argtypes[1] = {REGCLASSOID};
	Oid seq_oid = InvalidOid;
	bool is_identity = false;
	int64 seq_count = 0;
	char *seq_name = NULL;
	LWT_ELEMID edge_id;
	static SPIPlanPtr lookup_plan = NULL;
	static SPIPlanPtr nextval_oid_plan = NULL;
	static SPIPlanPtr nextval_text_plan = NULL;
	static const char lookup_sql[] =
	    "SELECT "
	    "  a.attidentity <> '', "
	    "  CASE WHEN a.attidentity <> '' THEN count(DISTINCT si.oid) ELSE count(DISTINCT s.oid) END, "
	    "  CASE WHEN a.attidentity <> '' THEN min(si.oid) ELSE min(s.oid) END, "
	    "  pg_catalog.pg_get_expr(ad.adbin, ad.adrelid) "
	    "FROM pg_catalog.pg_namespace n "
	    "JOIN pg_catalog.pg_class c ON c.relnamespace = n.oid "
	    "JOIN pg_catalog.pg_attribute a ON a.attrelid = c.oid "
	    "LEFT JOIN pg_catalog.pg_depend di "
	    "  ON a.attidentity <> '' "
	    " AND di.classid = 'pg_catalog.pg_class'::regclass "
	    " AND di.refclassid = 'pg_catalog.pg_class'::regclass "
	    " AND di.refobjid = c.oid "
	    " AND di.refobjsubid = a.attnum "
	    " AND di.deptype = 'i' "
	    "LEFT JOIN pg_catalog.pg_class si ON si.oid = di.objid AND si.relkind = 'S' "
	    "LEFT JOIN pg_catalog.pg_attrdef ad "
	    "  ON a.attidentity = '' "
	    " AND ad.adrelid = c.oid "
	    " AND ad.adnum = a.attnum "
	    "LEFT JOIN pg_catalog.pg_depend d "
	    "  ON d.classid = 'pg_catalog.pg_attrdef'::regclass "
	    " AND d.objid = ad.oid "
	    " AND d.refclassid = 'pg_catalog.pg_class'::regclass "
	    "LEFT JOIN pg_catalog.pg_class s ON s.oid = d.refobjid AND s.relkind = 'S' "
	    "WHERE n.nspname::text = $1 "
	    "  AND c.relname = 'edge_data' "
	    "  AND a.attname = 'edge_id' "
	    "  AND NOT a.attisdropped "
	    "GROUP BY a.attidentity, ad.adbin, ad.adrelid";
	static const char nextval_oid_sql[] = "SELECT pg_catalog.nextval($1)";
	static const char nextval_text_sql[] = "SELECT pg_catalog.nextval($1::regclass)";

	if (topology_write_rejected(topo))
		return -1;

	if (!prepare_kept_plan(&lookup_plan, lookup_sql, 1, lookup_argtypes, topo->be_data))
		return -1;

	values[0] = CStringGetTextDatum(topo->name);
	spi_result = SPI_execute_plan(lookup_plan, values, NULL, !topo->be_data->data_changed, 1);
	pfree(DatumGetPointer(values[0]));
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, lookup_sql);
		return -1;
	}

	if (SPI_processed != 1)
	{
		char processed_str[LWT_BE_INT64_BUFSIZE];
		cberror(
		    topo->be_data, "processed %s rows, expected 1", lwt_be_uint64_to_str(SPI_processed, processed_str));
		SPI_freetuptable(SPI_tuptable);
		return -1;
	}

	dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
	is_identity = !isnull && DatumGetBool(dat);

	dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 2, &isnull);
	seq_count = isnull ? 0 : DatumGetInt64(dat);
	if (seq_count > 1)
	{
		SPI_freetuptable(SPI_tuptable);
		cberror(topo->be_data,
			"Column %s.edge_data.edge_id default depends on multiple sequences",
			topo->quoted_name);
		return -1;
	}

	if (seq_count == 1)
	{
		dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 3, &isnull);
		if (!isnull)
			seq_oid = DatumGetObjectId(dat);
	}
	else if (!is_identity)
	{
		char *default_expr = SPI_getvalue(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 4);
		if (default_expr)
		{
			seq_name = extract_late_bound_nextval_seq(default_expr);
			pfree(default_expr);
		}
	}

	SPI_freetuptable(SPI_tuptable);

	if (OidIsValid(seq_oid))
	{
		if (!prepare_kept_plan(&nextval_oid_plan, nextval_oid_sql, 1, oid_argtypes, topo->be_data))
			return -1;
		values[0] = ObjectIdGetDatum(seq_oid);
		spi_result = SPI_execute_plan(nextval_oid_plan, values, NULL, false, 1);
	}
	else if (seq_name)
	{
		if (!prepare_kept_plan(&nextval_text_plan, nextval_text_sql, 1, lookup_argtypes, topo->be_data))
		{
			pfree(seq_name);
			return -1;
		}
		values[0] = CStringGetTextDatum(seq_name);
		pfree(seq_name);
		spi_result = SPI_execute_plan(nextval_text_plan, values, NULL, false, 1);
		pfree(DatumGetPointer(values[0]));
	}
	else
	{
		cberror(
		    topo->be_data, "Could not find a sequence dependency for %s.edge_data.edge_id", topo->quoted_name);
		return -1;
	}

	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from nextval execution", spi_result);
		return -1;
	}

	if (SPI_processed)
		topo->be_data->data_changed = true;

	if (SPI_processed != 1)
	{
		char processed_str[LWT_BE_INT64_BUFSIZE];
		cberror(
		    topo->be_data, "processed %s rows, expected 1", lwt_be_uint64_to_str(SPI_processed, processed_str));
		SPI_freetuptable(SPI_tuptable);
		return -1;
	}

	dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
	if (isnull)
	{
		SPI_freetuptable(SPI_tuptable);
		cberror(topo->be_data, "nextval for edge_id returned null");
		return -1;
	}
	edge_id = DatumGetInt64(dat); /* sequences return 64bit integers */

	SPI_freetuptable(SPI_tuptable);

	return edge_id;
}

static int
updateTopoGeomEdgeRelations(const LWT_BE_TOPOLOGY *topo,
			    LWT_ELEMID split_edge,
			    LWT_ELEMID first,
			    LWT_ELEMID second,
			    bool reuse)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	int i, ntopogeoms;
	const char *proj = "r.element_id, r.topogeo_id, r.layer_id, r.element_type";

	if (topology_write_rejected(topo))
		return 0;

	initStringInfo(sql);
	if (!second)
	{
		appendStringInfo(sql, "SELECT %s", proj);
	}
	else
	{
		appendStringInfoString(sql, "DELETE");
	}
	appendStringInfo(sql,
			 " FROM %s.relation r %s topology.layer l WHERE "
			 "l.topology_id = %d AND l.level = 0 AND l.layer_id = r.layer_id "
			 "AND r.element_id IN ( %" LWTFMT_ELEMID ", -%" LWTFMT_ELEMID ") AND r.element_type = 2",
			 topo->quoted_name,
			 (second ? "USING" : ","),
			 topo->id,
			 split_edge,
			 split_edge);
	if (second)
	{
		appendStringInfo(sql, " RETURNING %s", proj);
	}

	POSTGIS_DEBUGF(1, "cb_updateTopoGeomEdgeSplit query: %s", sql->data);

	spi_result = SPI_execute(sql->data, !second && !topo->be_data->data_changed, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != (second ? SPI_OK_DELETE_RETURNING : SPI_OK_SELECT))
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return 0;
	}

	if (spi_result == SPI_OK_DELETE_RETURNING && SPI_processed)
	{
		POSTGIS_DEBUGF(1, "cb_updateTopoGeomEdgeSplit: deleted " UINT64_FORMAT " faces", SPI_processed);
		topo->be_data->data_changed = true;
	}

	ntopogeoms = SPI_processed;
	if (ntopogeoms)
	{
		resetStringInfo(sql);
		appendStringInfo(sql, "INSERT INTO %s.relation VALUES ", topo->quoted_name);
		for (i = 0; i < ntopogeoms; ++i)
		{
			HeapTuple row = SPI_tuptable->vals[i];
			TupleDesc tdesc = SPI_tuptable->tupdesc;
			int negate;
			int64 element_id;
			int64 topogeo_id;
			int layer_id;
			int element_type;

			if (!getNotNullInt64(row, tdesc, 1, &element_id))
			{
				cberror(topo->be_data, "unexpected null element_id in %s.relation", topo->name);
				return 0;
			}
			negate = (element_id < 0);

			if (!getNotNullInt64(row, tdesc, 2, &topogeo_id))
			{
				cberror(topo->be_data, "unexpected null topogeo_id in %s.relation", topo->name);
				return 0;
			}

			if (!getNotNullInt32(row, tdesc, 3, &layer_id))
			{
				cberror(topo->be_data, "unexpected null layer_id in %s.relation", topo->name);
				return 0;
			}

			if (!getNotNullInt32(row, tdesc, 4, &element_type))
			{
				cberror(topo->be_data, "unexpected null element_type in %s.relation", topo->name);
				return 0;
			}

			if (i)
				appendStringInfoChar(sql, ',');
			appendStringInfo(sql,
					 "(" INT64_FORMAT ",%d,%" LWTFMT_ELEMID ",%d)",
					 topogeo_id,
					 layer_id,
					 negate ? -first : first,
					 element_type);
			if (second)
			{
				/* append the second edge, do not throw the statement away */
				appendStringInfo(sql,
						 ",(" INT64_FORMAT ",%d,%" LWTFMT_ELEMID ",%d)",
						 topogeo_id,
						 layer_id,
						 negate ? -second : second,
						 element_type);
			}
		}

		/* A replacement half can already belong to the same TopoGeometry. */
		if (reuse)
			appendStringInfoString(sql, " ON CONFLICT DO NOTHING");
		SPI_freetuptable(SPI_tuptable);

		POSTGIS_DEBUGF(1, "cb_updateTopoGeomEdgeSplit query: %s", sql->data);
		spi_result = SPI_execute(sql->data, false, 0);
		MemoryContextSwitchTo(oldcontext); /* switch back */
		if (spi_result != SPI_OK_INSERT)
		{
			cberror(
			    topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
			pfree(sqldata.data);
			return 0;
		}
		if (SPI_processed)
			topo->be_data->data_changed = true;
	}

	POSTGIS_DEBUGF(1, "cb_updateTopoGeomEdgeSplit: updated %d topogeoms", ntopogeoms);

	pfree(sqldata.data);
	return 1;
}

static int
cb_updateTopoGeomEdgeSplit(const LWT_BE_TOPOLOGY *topo,
			   LWT_ELEMID split_edge,
			   LWT_ELEMID new_edge1,
			   LWT_ELEMID new_edge2)
{ return updateTopoGeomEdgeRelations(topo, split_edge, new_edge1, new_edge2 == -1 ? 0 : new_edge2, false); }

static int
cb_updateTopoGeomEdgeReuse(const LWT_BE_TOPOLOGY *topo, LWT_ELEMID old_edge, LWT_ELEMID first, LWT_ELEMID second)
{ return updateTopoGeomEdgeRelations(topo, old_edge, first, second, true); }

static int
cb_updateTopoGeomFaceSplit(const LWT_BE_TOPOLOGY *topo,
			   LWT_ELEMID split_face,
			   LWT_ELEMID new_face1,
			   LWT_ELEMID new_face2)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	int i, ntopogeoms;
	const char *proj = "r.element_id, r.topogeo_id, r.layer_id, r.element_type";

	if (topology_write_rejected(topo))
		return 0;

	POSTGIS_DEBUGF(1,
		       "cb_updateTopoGeomFaceSplit signalled "
		       "split of face %" LWTFMT_ELEMID " into %" LWTFMT_ELEMID " and %" LWTFMT_ELEMID,
		       split_face,
		       new_face1,
		       new_face2);

	initStringInfo(sql);
	if (new_face2 == -1)
	{
		appendStringInfo(sql, "SELECT %s", proj);
	}
	else
	{
		appendStringInfoString(sql, "DELETE");
	}
	appendStringInfo(sql,
			 " FROM %s.relation r %s topology.layer l WHERE "
			 "l.topology_id = %d AND l.level = 0 AND l.layer_id = r.layer_id "
			 "AND r.element_id = %" LWTFMT_ELEMID " AND r.element_type = 3",
			 topo->quoted_name,
			 (new_face2 == -1 ? "," : "USING"),
			 topo->id,
			 split_face);
	if (new_face2 != -1)
	{
		appendStringInfo(sql, " RETURNING %s", proj);
	}

	POSTGIS_DEBUGF(1, "cb_updateTopoGeomFaceSplit query: %s", sql->data);

	spi_result = SPI_execute(sql->data, new_face2 == -1 ? !topo->be_data->data_changed : false, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != (new_face2 == -1 ? SPI_OK_SELECT : SPI_OK_DELETE_RETURNING))
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return 0;
	}

	if (spi_result == SPI_OK_DELETE_RETURNING && SPI_processed)
	{
		topo->be_data->data_changed = true;
	}

	ntopogeoms = SPI_processed;
	if (ntopogeoms)
	{
		resetStringInfo(sql);
		appendStringInfo(sql, "INSERT INTO %s.relation VALUES ", topo->quoted_name);
		for (i = 0; i < ntopogeoms; ++i)
		{
			HeapTuple row = SPI_tuptable->vals[i];
			TupleDesc tdesc = SPI_tuptable->tupdesc;
			int negate;
			int64 element_id;
			int64 topogeo_id;
			int layer_id;
			int element_type;

			if (!getNotNullInt64(row, tdesc, 1, &element_id))
			{
				cberror(topo->be_data, "unexpected null element_id in %s.relation", topo->name);
				return 0;
			}
			negate = (element_id < 0);

			if (!getNotNullInt64(row, tdesc, 2, &topogeo_id))
			{
				cberror(topo->be_data, "unexpected null topogeo_id in %s.relation", topo->name);
				return 0;
			}

			if (!getNotNullInt32(row, tdesc, 3, &layer_id))
			{
				cberror(topo->be_data, "unexpected null layer_id in %s.relation", topo->name);
				return 0;
			}

			if (!getNotNullInt32(row, tdesc, 4, &element_type))
			{
				cberror(topo->be_data, "unexpected null element_type in %s.relation", topo->name);
				return 0;
			}

			if (i)
				appendStringInfoChar(sql, ',');
			appendStringInfo(sql,
					 "(" INT64_FORMAT ",%d,%" LWTFMT_ELEMID ",%d)",
					 topogeo_id,
					 layer_id,
					 negate ? -new_face1 : new_face1,
					 element_type);

			if (new_face2 != -1)
			{
				appendStringInfo(sql,
						 ",(" INT64_FORMAT ",%d,%" LWTFMT_ELEMID ",%d)",
						 topogeo_id,
						 layer_id,
						 negate ? -new_face2 : new_face2,
						 element_type);
			}
		}

		SPI_freetuptable(SPI_tuptable);

		POSTGIS_DEBUGF(1, "cb_updateTopoGeomFaceSplit query: %s", sql->data);
		spi_result = SPI_execute(sql->data, false, 0);
		MemoryContextSwitchTo(oldcontext); /* switch back */
		if (spi_result != SPI_OK_INSERT)
		{
			cberror(
			    topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
			pfree(sqldata.data);
			return 0;
		}

		if (SPI_processed)
			topo->be_data->data_changed = true;
	}

	POSTGIS_DEBUGF(1, "cb_updateTopoGeomFaceSplit: updated %d topogeoms", ntopogeoms);

	pfree(sqldata.data);
	return 1;
}

/* Cache only the lookup plan. Layer membership can change even between the
 * preflight and the heal (for example, in an edge trigger). */
static bool
topology_has_layer(const LWT_BE_TOPOLOGY *topo, int type)
{
	static SPIPlanPtr plan;
	MemoryContext oldcontext = CurrentMemoryContext;
	const char *sql =
	    "SELECT 1 FROM topology.layer WHERE topology_id = $1 AND level = 0 "
	    "AND feature_type IN ($2, 4)";
	Oid types[] = {INT4OID, INT4OID};
	Datum values[] = {Int32GetDatum(topo->id), Int32GetDatum(type)};
	int result;
	bool found;

	if (!prepare_kept_plan(&plan, sql, lengthof(types), types, topo->be_data))
		lwpgerror("%s", cb_lastErrorMessage(topo->be_data));
	result = SPI_execute_plan(plan, values, NULL, !topo->be_data->data_changed, 1);
	MemoryContextSwitchTo(oldcontext);
	if (result != SPI_OK_SELECT)
		lwpgerror("unexpected return (%d) from query execution: %s", result, sql);
	found = SPI_processed != 0;
	SPI_freetuptable(SPI_tuptable);
	return found;
}

/* Leave the first blocking feature in SPI_tuptable for the error message. */
static bool
remedge_reference(const LWT_BE_TOPOLOGY *topo,
		  TopologyPlan *slot,
		  const char *query,
		  const LWT_ELEMID *ids,
		  uint32_t nids)
{
	char *sql = psprintf(query, topo->quoted_name, topo->id);
	int result = execute_id_plan(topo, slot, sql, ids, nids, !topo->be_data->data_changed, 1);

	if (result != SPI_OK_SELECT)
		lwpgerror("unexpected return (%d) from query execution: %s", result, sql);
	pfree(sql);
	if (SPI_processed)
		return true;
	SPI_freetuptable(SPI_tuptable);
	return false;
}

static int
cb_checkTopoGeomRemEdge(const LWT_BE_TOPOLOGY *topo, LWT_ELEMID rem_edge, LWT_ELEMID face_left, LWT_ELEMID face_right)
{
	static TopologyPlan edges = {.table = "relation"};
	static TopologyPlan faces = {.table = "relation"};
	const LWT_ELEMID ids[] = {face_left, face_right};
	const char *edge_sql =
	    "SELECT r.topogeo_id, r.layer_id, l.schema_name, l.table_name, l.feature_column "
	    "FROM topology.layer l JOIN %s.relation r ON l.layer_id = r.layer_id "
	    "WHERE l.level = 0 AND l.feature_type IN (2,4) AND l.topology_id = %d "
	    "AND r.element_type = 2 AND r.element_id IN ($1, -$1)";
	/* Healing is possible only if a feature uses both faces or neither. */
	const char *face_sql =
	    "SELECT r.topogeo_id, r.layer_id, l.schema_name, l.table_name, l.feature_column "
	    "FROM topology.layer l JOIN %s.relation r ON l.layer_id = r.layer_id "
	    "WHERE l.level = 0 AND l.feature_type IN (3,4) AND l.topology_id = %d "
	    "AND r.element_type = 3 AND r.element_id IN ($1, $2) "
	    "GROUP BY r.topogeo_id, r.layer_id, l.schema_name, l.table_name, l.feature_column "
	    "HAVING min(r.element_id) = max(r.element_id)";
	HeapTuple row;
	TupleDesc desc;
	char *action;

	if (topology_has_layer(topo, 2) && remedge_reference(topo, &edges, edge_sql, &rem_edge, 1))
		action = psprintf("dropping edge %" LWTFMT_ELEMID, rem_edge);
	else if (face_left != face_right && topology_has_layer(topo, 3) &&
		 remedge_reference(topo, &faces, face_sql, ids, lengthof(ids)))
		action = psprintf("healing faces %" LWTFMT_ELEMID " and %" LWTFMT_ELEMID, face_right, face_left);
	else
		return 1;

	row = SPI_tuptable->vals[0];
	desc = SPI_tuptable->tupdesc;
	cberror(topo->be_data,
		"TopoGeom %s in layer %s (%s.%s.%s) cannot be represented %s",
		SPI_getvalue(row, desc, 1),
		SPI_getvalue(row, desc, 2),
		SPI_getvalue(row, desc, 3),
		SPI_getvalue(row, desc, 4),
		SPI_getvalue(row, desc, 5),
		action);
	pfree(action);
	SPI_freetuptable(SPI_tuptable);
	return 0;
}

static int
cb_checkTopoGeomRemIsoEdge(const LWT_BE_TOPOLOGY *topo, LWT_ELEMID rem_edge)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	const char *tg_id, *layer_id;
	const char *schema_name, *table_name, *col_name;
	HeapTuple row;
	TupleDesc tdesc;

	POSTGIS_DEBUG(1, "cb_checkTopoGeomRemIsoEdge enter ");

	initStringInfo(sql);
	appendStringInfo(sql,
			 "SELECT r.topogeo_id, r.layer_id, "
			 "l.schema_name, l.table_name, l.feature_column FROM "
			 "topology.layer l INNER JOIN %s.relation r "
			 "ON (l.layer_id = r.layer_id) WHERE l.level = 0 AND "
			 "l.feature_type IN ( 2, 4 ) AND l.topology_id = %d"
			 " AND r.element_type = 2 AND r.element_id IN (%" LWTFMT_ELEMID ", -%" LWTFMT_ELEMID ")",
			 topo->quoted_name,
			 topo->id,
			 rem_edge,
			 rem_edge);

	POSTGIS_DEBUGF(1, "cb_checkTopoGeomRemIsoEdge query 1: %s", sql->data);

	spi_result = SPI_execute(sql->data, !topo->be_data->data_changed, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return 0;
	}

	if (SPI_processed)
	{
		row = SPI_tuptable->vals[0];
		tdesc = SPI_tuptable->tupdesc;

		tg_id = SPI_getvalue(row, tdesc, 1);
		layer_id = SPI_getvalue(row, tdesc, 2);
		schema_name = SPI_getvalue(row, tdesc, 3);
		table_name = SPI_getvalue(row, tdesc, 4);
		col_name = SPI_getvalue(row, tdesc, 5);

		SPI_freetuptable(SPI_tuptable);

		{
			char edge_id[LWT_BE_INT64_BUFSIZE];

			cberror(topo->be_data,
				"TopoGeom %s in layer %s "
				"(%s.%s.%s) cannot be represented "
				"dropping edge %s",
				tg_id,
				layer_id,
				schema_name,
				table_name,
				col_name,
				lwt_be_int64_to_str(rem_edge, edge_id));
		}
		return 0;
	}

	return 1;
}

static int
cb_checkTopoGeomRemNode(const LWT_BE_TOPOLOGY *topo, LWT_ELEMID rem_node, LWT_ELEMID edge1, LWT_ELEMID edge2)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	const char *tg_id, *layer_id;
	const char *schema_name, *table_name, *col_name;
	HeapTuple row;
	TupleDesc tdesc;

	initStringInfo(sql);

	/* 1: check for lineal TopoGeometry objects being defined by
	 * only one of the edges to be merged */
	appendStringInfo(sql,
			 "SELECT t.* FROM ( SELECT r.topogeo_id::int8, "
			 "r.layer_id, l.schema_name, l.table_name, l.feature_column, "
			 "array_agg(abs(r.element_id::int8)) as elems FROM topology.layer l "
			 " INNER JOIN %s.relation r ON (l.layer_id = r.layer_id) "
			 "WHERE l.level = 0 and l.feature_type in ( 2, 4 ) "
			 "AND l.topology_id = %d"
			 " AND r.element_type = 2 AND r.element_id = ANY (ARRAY[%" LWTFMT_ELEMID
			 ", -%" LWTFMT_ELEMID ", %" LWTFMT_ELEMID ", -%" LWTFMT_ELEMID
			 "]::int8[]) group by r.topogeo_id, r.layer_id, l.schema_name, "
			 "l.table_name, l.feature_column ) t WHERE NOT t.elems @> ARRAY[%" LWTFMT_ELEMID
			 ",%" LWTFMT_ELEMID "]::int8[] LIMIT 1",
			 topo->quoted_name,
			 topo->id,
			 edge1,
			 edge1,
			 edge2,
			 edge2,
			 edge1,
			 edge2);

	POSTGIS_DEBUGF(1, "cb_checkTopoGeomRemNode query 1: %s", sql->data);

	spi_result = SPI_execute(sql->data, !topo->be_data->data_changed, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return 0;
	}

	if (SPI_processed)
	{
		row = SPI_tuptable->vals[0];
		tdesc = SPI_tuptable->tupdesc;

		tg_id = SPI_getvalue(row, tdesc, 1);
		layer_id = SPI_getvalue(row, tdesc, 2);
		schema_name = SPI_getvalue(row, tdesc, 3);
		table_name = SPI_getvalue(row, tdesc, 4);
		col_name = SPI_getvalue(row, tdesc, 5);

		SPI_freetuptable(SPI_tuptable);

		{
			char edge1_id[LWT_BE_INT64_BUFSIZE];
			char edge2_id[LWT_BE_INT64_BUFSIZE];

			cberror(topo->be_data,
				"TopoGeom %s in layer %s "
				"(%s.%s.%s) cannot be represented "
				"healing edges %s and %s",
				tg_id,
				layer_id,
				schema_name,
				table_name,
				col_name,
				lwt_be_int64_to_str(edge1, edge1_id),
				lwt_be_int64_to_str(edge2, edge2_id));
		}
		return 0;
	}

	/* 2: check for puntual TopoGeometry objects being defined by the common
	 * node, see https://trac.osgeo.org/postgis/ticket/3239 */
	resetStringInfo(sql);
	appendStringInfo(sql,
			 "SELECT t.* FROM ( SELECT r.topogeo_id, "
			 "r.layer_id, l.schema_name, l.table_name, l.feature_column, "
			 "array_agg(abs(r.element_id)) as elems FROM topology.layer l "
			 " INNER JOIN %s.relation r ON (l.layer_id = r.layer_id) "
			 "WHERE l.level = 0 and l.feature_type in ( 1, 4 ) "
			 "AND l.topology_id = %d"
			 " AND r.element_type = 1 AND r.element_id = %" LWTFMT_ELEMID
			 " group by r.topogeo_id, r.layer_id, l.schema_name, "
			 "l.table_name, l.feature_column ) t LIMIT 1",
			 topo->quoted_name,
			 topo->id,
			 rem_node);

	POSTGIS_DEBUGF(1, "cb_checkTopoGeomRemNode query 2: %s", sql->data);

	spi_result = SPI_execute(sql->data, !topo->be_data->data_changed, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return 0;
	}

	if (SPI_processed)
	{
		row = SPI_tuptable->vals[0];
		tdesc = SPI_tuptable->tupdesc;

		tg_id = SPI_getvalue(row, tdesc, 1);
		layer_id = SPI_getvalue(row, tdesc, 2);
		schema_name = SPI_getvalue(row, tdesc, 3);
		table_name = SPI_getvalue(row, tdesc, 4);
		col_name = SPI_getvalue(row, tdesc, 5);

		SPI_freetuptable(SPI_tuptable);

		{
			char node_id[LWT_BE_INT64_BUFSIZE];
			char edge1_id[LWT_BE_INT64_BUFSIZE];
			char edge2_id[LWT_BE_INT64_BUFSIZE];

			cberror(topo->be_data,
				"TopoGeom %s in layer %s "
				"(%s.%s.%s) cannot be represented "
				"removing node %s connecting edges %s and %s",
				tg_id,
				layer_id,
				schema_name,
				table_name,
				col_name,
				lwt_be_int64_to_str(rem_node, node_id),
				lwt_be_int64_to_str(edge1, edge1_id),
				lwt_be_int64_to_str(edge2, edge2_id));
		}
		return 0;
	}

	return 1;
}

static int
cb_checkTopoGeomRemIsoNode(const LWT_BE_TOPOLOGY *topo, LWT_ELEMID rem_node)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	const char *tg_id, *layer_id;
	const char *schema_name, *table_name, *col_name;
	HeapTuple row;
	TupleDesc tdesc;

	initStringInfo(sql);

	/* Check for puntual TopoGeometry objects being defined by the common
	 * node, see https://trac.osgeo.org/postgis/ticket/3231 */
	resetStringInfo(sql);
	appendStringInfo(sql,
			 "SELECT t.* FROM ( SELECT r.topogeo_id, "
			 "r.layer_id, l.schema_name, l.table_name, l.feature_column, "
			 "array_agg(abs(r.element_id)) as elems FROM topology.layer l "
			 " INNER JOIN %s.relation r ON (l.layer_id = r.layer_id) "
			 "WHERE l.level = 0 and l.feature_type in ( 1, 4 ) "
			 "AND l.topology_id = %d"
			 " AND r.element_type = 1 AND r.element_id = %" LWTFMT_ELEMID
			 " group by r.topogeo_id, r.layer_id, l.schema_name, "
			 "l.table_name, l.feature_column ) t LIMIT 1",
			 topo->quoted_name,
			 topo->id,
			 rem_node);

	POSTGIS_DEBUGF(1, "cb_checkTopoGeomRemIsoNode query 2: %s", sql->data);

	spi_result = SPI_execute(sql->data, !topo->be_data->data_changed, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return 0;
	}

	if (SPI_processed)
	{
		row = SPI_tuptable->vals[0];
		tdesc = SPI_tuptable->tupdesc;

		tg_id = SPI_getvalue(row, tdesc, 1);
		layer_id = SPI_getvalue(row, tdesc, 2);
		schema_name = SPI_getvalue(row, tdesc, 3);
		table_name = SPI_getvalue(row, tdesc, 4);
		col_name = SPI_getvalue(row, tdesc, 5);

		SPI_freetuptable(SPI_tuptable);

		{
			char node_id[LWT_BE_INT64_BUFSIZE];

			cberror(topo->be_data,
				"TopoGeom %s in layer %s "
				"(%s.%s.%s) cannot be represented "
				"removing node %s",
				tg_id,
				layer_id,
				schema_name,
				table_name,
				col_name,
				lwt_be_int64_to_str(rem_node, node_id));
		}
		return 0;
	}

	return 1;
}

static int
cb_updateTopoGeomFaceHeal(const LWT_BE_TOPOLOGY *topo, LWT_ELEMID face1, LWT_ELEMID face2, LWT_ELEMID newface)
{
	static TopologyPlan remove = {.table = "relation"};
	static TopologyPlan replace = {.table = "relation"};
	const LWT_ELEMID retired = newface == face1 ? face2 : face1;
	const char *sql;

	if (topology_write_rejected(topo))
		return 0;
	if (retired == newface || !topology_has_layer(topo, 3))
		return 1;

	/* Both old faces occur together. Keep the surviving reference, or
	 * replace the second face when a new face was created. */
	sql =
	    "DELETE FROM %s.relation r USING topology.layer l "
	    "WHERE l.level = 0 AND l.feature_type IN (3,4) AND l.topology_id = %d "
	    "AND l.layer_id = r.layer_id AND r.element_type = 3 AND r.element_id = $1";
	if (write_by_id(topo, &remove, sql, &retired, 1, SPI_OK_DELETE) < 0)
		return 0;
	if (newface != face1 && newface != face2)
	{
		const LWT_ELEMID ids[] = {face2, newface};
		sql =
		    "UPDATE %s.relation r SET element_id = $2 FROM topology.layer l "
		    "WHERE l.level = 0 AND l.feature_type IN (3,4) AND l.topology_id = %d "
		    "AND l.layer_id = r.layer_id AND r.element_type = 3 AND r.element_id = $1";
		if (write_by_id(topo, &replace, sql, ids, lengthof(ids), SPI_OK_UPDATE) < 0)
			return 0;
	}
	return 1;
}

static int
cb_updateTopoGeomEdgeHeal(const LWT_BE_TOPOLOGY *topo, LWT_ELEMID edge1, LWT_ELEMID edge2, LWT_ELEMID newedge)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;

	if (topology_write_rejected(topo))
		return 0;

	/* delete old edges (not equal to new edge) from the
	 * set of primitives defining the TopoGeometries found before */

	if (newedge == edge1 || newedge == edge2)
	{
		initStringInfo(sql);
		/* this query can be optimized */
		appendStringInfo(sql,
				 "DELETE FROM %s.relation r "
				 "USING topology.layer l WHERE l.level = 0"
				 " AND l.feature_type IN (2,4)"
				 " AND l.topology_id = %d AND l.layer_id = r.layer_id "
				 " AND r.element_type = 2"
				 " AND r.element_id IN ( %" LWTFMT_ELEMID ", -%" LWTFMT_ELEMID ", %" LWTFMT_ELEMID
				 ", -%" LWTFMT_ELEMID
				 ")"
				 " AND r.element_id NOT IN  ( %" LWTFMT_ELEMID ", -%" LWTFMT_ELEMID ")",
				 topo->quoted_name,
				 topo->id,
				 edge1,
				 edge1,
				 edge2,
				 edge2,
				 newedge,
				 newedge);
		POSTGIS_DEBUGF(1, "cb_updateTopoGeomEdgeHeal query: %s", sql->data);

		spi_result = SPI_execute(sql->data, false, 0);
		MemoryContextSwitchTo(oldcontext); /* switch back */
		if (spi_result != SPI_OK_DELETE)
		{
			cberror(
			    topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
			pfree(sqldata.data);
			return 0;
		}
		if (SPI_processed)
			topo->be_data->data_changed = true;
	}
	else
	{
		initStringInfo(sql);
		/* delete edge1 */
		appendStringInfo(sql,
				 "DELETE FROM %s.relation r "
				 "USING topology.layer l WHERE l.level = 0"
				 " AND l.feature_type IN ( 2, 4 )"
				 " AND l.topology_id = %d AND l.layer_id = r.layer_id "
				 " AND r.element_type = 2"
				 " AND r.element_id in (%" LWTFMT_ELEMID ", -%" LWTFMT_ELEMID ")",
				 topo->quoted_name,
				 topo->id,
				 edge2,
				 edge2);
		POSTGIS_DEBUGF(1, "cb_updateTopoGeomEdgeHeal query 1: %s", sql->data);

		spi_result = SPI_execute(sql->data, false, 0);
		MemoryContextSwitchTo(oldcontext); /* switch back */
		if (spi_result != SPI_OK_DELETE)
		{
			cberror(
			    topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
			pfree(sqldata.data);
			return 0;
		}
		if (SPI_processed)
			topo->be_data->data_changed = true;

		initStringInfo(sql);
		/* update edge2 to newedge */
		appendStringInfo(sql,
				 "UPDATE %s.relation r "
				 "SET element_id = %" LWTFMT_ELEMID " *(element_id/%" LWTFMT_ELEMID
				 ") FROM topology.layer l "
				 "WHERE l.level = 0 AND l.feature_type IN (2,4)"
				 " AND l.topology_id = %d AND l.layer_id = r.layer_id"
				 " AND r.element_type = 2"
				 " AND r.element_id IN ( %" LWTFMT_ELEMID ", -%" LWTFMT_ELEMID ")",
				 topo->quoted_name,
				 newedge,
				 edge1,
				 topo->id,
				 edge1,
				 edge1);
		POSTGIS_DEBUGF(1, "cb_updateTopoGeomEdgeHeal query 2: %s", sql->data);

		spi_result = SPI_execute(sql->data, false, 0);
		MemoryContextSwitchTo(oldcontext); /* switch back */
		if (spi_result != SPI_OK_UPDATE)
		{
			cberror(
			    topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
			pfree(sqldata.data);
			return 0;
		}
		if (SPI_processed)
			topo->be_data->data_changed = true;
	}

	return 1;
}

/* Return pointer to closest candidate edge(s) within float8 KNN tie tolerance.
 * NULL if no edges are in the topology (*numedges=0),
 * or there's an error (*numedges=UINT64_MAX).
 */
static LWT_ISO_EDGE *
get_closest_edge_batch(const LWT_BE_TOPOLOGY *topo, const LWPOINT *pt, uint64_t *numedges, int fields, int64_t limit)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	GSERIALIZED *pts;
	Datum values[2];
	Oid argtypes[2];
	int nargs = 1;
	Portal portal;
	int cursor_opts = 0;
	LWT_ISO_EDGE *edges = NULL;
	uint64_t count = 0;
	uint64_t cap = 0;
	double scale = 1.0;
	double d0 = 0.0;
	bool have_d0 = false;

	pts = geometry_serialize(lwpoint_as_lwgeom(pt));
	if (!pts)
	{
		cberror(topo->be_data, "%s:%d: could not serialize query point", __FILE__, __LINE__);
		*numedges = UINT64_MAX;
		return NULL;
	}

	if (pt->point && pt->point->npoints > 0)
	{
		const POINT2D *qp = getPoint2d_cp(pt->point, 0);
		scale = FP_MAX(scale, FP_MAX(fabs(qp->x), fabs(qp->y)));
	}

	initStringInfo(sql);
	appendStringInfoString(sql, "SELECT ");
	if (fields)
	{
		addEdgeFields(sql, fields, 0);
		appendStringInfoString(sql, ", ");
	}
	appendStringInfo(sql, "geom OPERATOR(%s.<->) $1 AS _knn_dist", topo->postgis_schema);
	if (topo->table_prefix)
	{
		char *projection = sql->data;

		/*
		 * Ordering the overlay view sorts all live edges. Give each GiST
		 * index its own bounded KNN search so Merge Append can stop after
		 * the nearest candidates from the base and delta tables.
		 * A scalar primary-key probe excludes both deleted and replaced
		 * base rows without turning the KNN scan into a hash anti-join.
		 */
		initStringInfo(sql);
		appendStringInfo(sql,
				 "(%s FROM %s.edge_data e WHERE "
				 "(SELECT d.edge_id FROM pg_temp.\"%sd_edge\" d WHERE d.edge_id = e.edge_id) IS NULL "
				 "ORDER BY geom OPERATOR(%s.<->) $1 LIMIT $2) UNION ALL "
				 "(%s FROM pg_temp.\"%sd_edge\" WHERE NOT deleted "
				 "ORDER BY geom OPERATOR(%s.<->) $1 LIMIT $2) ORDER BY _knn_dist LIMIT $2",
				 projection,
				 topo->base_quoted_name,
				 topo->table_prefix,
				 topo->postgis_schema,
				 projection,
				 topo->table_prefix,
				 topo->postgis_schema);
		pfree(projection);
		values[1] = Int64GetDatum(limit);
		argtypes[1] = INT8OID;
		nargs = 2;
	}
	else
		appendStringInfo(sql,
				 " FROM %s.\"edge_data\" ORDER BY geom OPERATOR(%s.<->) $1 ASC",
				 topo->quoted_name,
				 topo->postgis_schema);

	POSTGIS_DEBUGF(1, "cb_getClosestEdge query: %s", sql->data);

	values[0] = PointerGetDatum(pts);
	argtypes[0] = topo->geometryOID;

#ifdef CURSOR_OPT_NO_SCROLL
	cursor_opts |= CURSOR_OPT_NO_SCROLL;
#endif
#ifdef CURSOR_OPT_FAST_PLAN
	cursor_opts |= CURSOR_OPT_FAST_PLAN;
#endif

	portal = SPI_cursor_open_with_args(
	    NULL, sql->data, nargs, argtypes, values, NULL, !topo->be_data->data_changed, cursor_opts);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	pfree(pts);                        /* not needed anymore */
	if (!portal)
	{
		cberror(topo->be_data, "SPI_cursor_open_with_args failed for getClosestEdge: %s", sql->data);
		pfree(sqldata.data);
		*numedges = UINT64_MAX;
		return NULL;
	}
	pfree(sqldata.data);

	for (;;)
	{
		HeapTuple row;
		TupleDesc rowdesc;
		bool isnull;
		Datum dat;
		double row_dist;
		LWT_ISO_EDGE edge;

		CHECK_FOR_INTERRUPTS();
		SPI_cursor_fetch(portal, true, 1);
		MemoryContextSwitchTo(oldcontext);

		if (SPI_processed == 0)
		{
			if (SPI_tuptable)
				SPI_freetuptable(SPI_tuptable);
			break;
		}

		rowdesc = SPI_tuptable->tupdesc;
		row = SPI_tuptable->vals[0];
		dat = SPI_getbinval(row, rowdesc, rowdesc->natts, &isnull);
		if (isnull)
		{
			if (have_d0)
			{
				SPI_freetuptable(SPI_tuptable);
				break;
			}
			row_dist = INFINITY;
		}
		else
		{
			tuple_require_type(rowdesc, rowdesc->natts, FLOAT8OID, "double precision");
			row_dist = DatumGetFloat8(dat);
		}

		memset(&edge, 0, sizeof(edge));
		fillEdgeFields(&edge, row, rowdesc, fields);
		SPI_freetuptable(SPI_tuptable);

		if (edge.geom)
		{
			const GBOX *eb = lwgeom_get_bbox(lwline_as_lwgeom(edge.geom));
			if (eb)
			{
				scale = FP_MAX(scale, FP_MAX(fabs(eb->xmin), fabs(eb->xmax)));
				scale = FP_MAX(scale, FP_MAX(fabs(eb->ymin), fabs(eb->ymax)));
			}
		}

		if (!have_d0)
		{
			d0 = row_dist;
			have_d0 = true;
		}
		else
		{
			double d_cutoff = d0 + fmax(d0 * 1e-11, 65536.0 * DBL_EPSILON * scale);
			if (!(row_dist <= d_cutoff))
			{
				if (edge.geom)
					lwline_free(edge.geom);
				break;
			}
		}

		if (count == cap)
		{
			uint64_t new_cap = cap ? cap * 2 : 4;
			if (edges)
			{
				edges = repalloc(edges, sizeof(LWT_ISO_EDGE) * new_cap);
				memset(edges + cap, 0, sizeof(LWT_ISO_EDGE) * (new_cap - cap));
			}
			else
			{
				edges = palloc0(sizeof(LWT_ISO_EDGE) * new_cap);
			}
			cap = new_cap;
		}
		edges[count++] = edge;
		if (isnull)
			break;
	}

	SPI_cursor_close(portal);
	*numedges = count;
	return edges;
}

/**
 * The overlay query starts with two rows. A full batch of ties within
 * float8 tolerance may omit the true nearest edge. Double the limit until
 * liblwgeom has every candidate it needs to compare exact segment distances.
 * Ordinary topologies stream candidates through a single cursor.
 */
static LWT_ISO_EDGE *
cb_getClosestEdge(const LWT_BE_TOPOLOGY *topo, const LWPOINT *pt, uint64_t *numedges, int fields)
{
	int64_t limit = topo->table_prefix ? 2 : 0;

	for (;;)
	{
		LWT_ISO_EDGE *edges = get_closest_edge_batch(topo, pt, numedges, fields, limit);

		if (!edges || !limit || *numedges < (uint64_t)limit)
			return edges;

		for (uint64_t i = 0; i < *numedges; i++)
			if (edges[i].geom)
				lwline_free(edges[i].geom);
		pfree(edges);
		limit *= 2;
	}
}

static GBOX *
cb_computeFaceMBR(const LWT_BE_TOPOLOGY *topo, LWT_ELEMID face)
{
	// LWT_ELEMID *edges;
	int spi_result;
	HeapTuple row;
	// TupleDesc rowdesc;
	bool isnull;
	Datum dat;
	GSERIALIZED *geom;
	LWGEOM *lwg;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	const GBOX *box;
	GBOX *outbox;
	MemoryContext oldcontext = CurrentMemoryContext;

	initStringInfo(sql);
	appendStringInfo(sql,
			 "SELECT %s.ST_BoundingDiagonal(%s.ST_Collect("
			 "%s.ST_BoundingDiagonal(geom, true)"
			 "), true) FROM %s.\"%sedge_data\" "
			 "WHERE left_face != right_face AND "
			 "( left_face = %" LWTFMT_ELEMID " OR right_face = %" LWTFMT_ELEMID ")",
			 topo->postgis_schema,
			 topo->postgis_schema,
			 topo->postgis_schema,
			 topo->quoted_name,
			 topology_table_prefix(topo),
			 face,
			 face);

	POSTGIS_DEBUGF(1, "cb_computeFaceMBR query: %s", sql->data);
	spi_result = SPI_execute(sql->data, !topo->be_data->data_changed, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return NULL;
	}
	pfree(sqldata.data);

	if (!SPI_processed)
	{
		char face_id[LWT_BE_INT64_BUFSIZE];
		cberror(topo->be_data,
			"Face with id %s in topology \"%s\" has no edges",
			lwt_be_int64_to_str(face, face_id),
			topo->name);
		return NULL;
	}

	row = SPI_tuptable->vals[0];
	dat = SPI_getbinval(row, SPI_tuptable->tupdesc, 1, &isnull);

	if (isnull)
	{
		char face_id[LWT_BE_INT64_BUFSIZE];
		cberror(topo->be_data,
			"Face with id %s in topology \"%s\" has null edges ?",
			lwt_be_int64_to_str(face, face_id),
			topo->name);
		return NULL;
	}

	geom = tuple_detoast_geometry(SPI_tuptable->tupdesc, 1, dat);
	lwg = lwgeom_from_gserialized(geom);

	lwgeom_refresh_bbox(lwg); /* Ensure we use a fit mbr, see #4149 */
	box = lwgeom_get_bbox(lwg);
	if (box)
	{
		POSTGIS_DEBUGF(1, "Face %" LWTFMT_ELEMID " bbox xmin is %.15g", face, box->xmin);
		outbox = gbox_clone(box);
	}
	else
	{
		char face_id[LWT_BE_INT64_BUFSIZE];
		cberror(topo->be_data,
			"Face with id %s in topology \"%s\" has empty MBR ?",
			lwt_be_int64_to_str(face, face_id),
			topo->name);
		return NULL;
	}
	lwgeom_free(lwg);
	if (DatumGetPointer(dat) != (Pointer)geom)
		pfree(geom);

	SPI_freetuptable(SPI_tuptable);

	return outbox;
}

static int
cb_deleteFacesById(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t numelems)
{
	static TopologyPlan plans[] = {{.table = "face"}, {.table = "face"}};
	const bool cached = numelems == 1 || numelems == 2;
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;

	if (topology_write_rejected(topo))
		return -1;

	initStringInfo(sql);
	appendStringInfo(sql, "DELETE FROM %s.face WHERE face_id IN (", topo->quoted_name);
	append_id_list(sql, ids, numelems, cached);
	appendStringInfoString(sql, ")");

	POSTGIS_DEBUGF(1, "cb_deleteFacesById query: %s", sql->data);

	spi_result = cached ? execute_id_plan(topo, &plans[numelems - 1], sql->data, ids, numelems, false, 0)
			    : SPI_execute(sql->data, false, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_DELETE)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return -1;
	}
	pfree(sqldata.data);

	if (SPI_processed)
		topo->be_data->data_changed = true;

	POSTGIS_DEBUGF(1, "cb_deleteFacesById: delete query processed " UINT64_FORMAT " rows", SPI_processed);

	return SPI_processed;
}

static int
cb_deleteNodesById(const LWT_BE_TOPOLOGY *topo, const LWT_ELEMID *ids, uint64_t numelems)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;

	if (topology_write_rejected(topo))
		return -1;

	initStringInfo(sql);
	appendStringInfo(sql, "DELETE FROM %s.node WHERE node_id IN (", topo->quoted_name);
	for (uint64_t i = 0; i < numelems; ++i)
	{
		appendStringInfo(sql, "%s%" LWTFMT_ELEMID, (i ? "," : ""), ids[i]);
	}
	appendStringInfoString(sql, ")");

	POSTGIS_DEBUGF(1, "cb_deleteNodesById query: %s", sql->data);

	spi_result = SPI_execute(sql->data, false, 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_DELETE)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		return -1;
	}
	pfree(sqldata.data);

	if (SPI_processed)
		topo->be_data->data_changed = true;

	POSTGIS_DEBUGF(1, "cb_deleteNodesById: delete query processed " UINT64_FORMAT " rows", SPI_processed);

	return SPI_processed;
}

static LWT_ISO_NODE *
cb_getNodeWithinBox2D(const LWT_BE_TOPOLOGY *topo, const GBOX *box, uint64_t *numelems, int fields, int limit)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	uint64_t i;
	int elems_requested = limit;
	LWT_ISO_NODE *nodes;

	initStringInfo(sql);

	if (elems_requested == -1)
	{
		appendStringInfoString(sql, "SELECT EXISTS ( SELECT 1");
	}
	else
	{
		appendStringInfoString(sql, "SELECT ");
		addNodeFields(sql, fields);
	}
	appendStringInfo(sql, " FROM %s.\"%snode\" WHERE ", topo->quoted_name, topology_table_prefix(topo));
	append_box2d_overlap(sql, topo, "geom", box);
	if (elems_requested == -1)
	{
		appendStringInfoString(sql, ")");
	}
	else if (elems_requested > 0)
	{
		appendStringInfo(sql, " LIMIT %d", elems_requested);
	}
	POSTGIS_DEBUGF(1, "cb_getNodeWithinBox2D: query is: %s", sql->data);
	spi_result = SPI_execute(sql->data, !topo->be_data->data_changed, limit >= 0 ? limit : 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		*numelems = UINT64_MAX;
		return NULL;
	}
	pfree(sqldata.data);

	POSTGIS_DEBUGF(1,
		       "cb_getNodeWithinBox2D: edge query "
		       "(limited by %d) returned " UINT64_FORMAT " rows",
		       elems_requested,
		       SPI_processed);
	*numelems = SPI_processed;
	if (!SPI_processed)
	{
		return NULL;
	}

	if (elems_requested == -1)
	{
		/* This was an EXISTS query */
		{
			Datum dat;
			bool isnull, exists;
			dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
			exists = DatumGetBool(dat);
			SPI_freetuptable(SPI_tuptable);
			*numelems = exists ? 1 : 0;
			POSTGIS_DEBUGF(1, "cb_getNodeWithinBox2D: exists ? " UINT64_FORMAT, *numelems);
		}
		return NULL;
	}

	nodes = palloc0(sizeof(*nodes) * *numelems);
	for (i = 0; i < *numelems; ++i)
	{
		HeapTuple row = SPI_tuptable->vals[i];
		fillNodeFields(&nodes[i], row, SPI_tuptable->tupdesc, fields);
	}

	SPI_freetuptable(SPI_tuptable);

	return nodes;
}

static LWT_ISO_EDGE *
cb_getEdgeWithinBox2D(const LWT_BE_TOPOLOGY *topo, const GBOX *box, uint64_t *numelems, int fields, int limit)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	uint64_t i;
	int elems_requested = limit;
	LWT_ISO_EDGE *edges;

	initStringInfo(sql);

	if (elems_requested == -1)
	{
		appendStringInfoString(sql, "SELECT EXISTS ( SELECT 1");
	}
	else
	{
		appendStringInfoString(sql, "SELECT ");
		addEdgeFields(sql, fields, 0);
	}
	appendStringInfo(sql, " FROM %s.\"%sedge_data\"", topo->quoted_name, topology_table_prefix(topo));

	if (box)
	{
		appendStringInfoString(sql, " WHERE ");
		append_box2d_overlap(sql, topo, "geom", box);
	}

	if (elems_requested == -1)
	{
		appendStringInfoString(sql, ")");
	}
	else if (elems_requested > 0)
	{
		appendStringInfo(sql, " LIMIT %d", elems_requested);
	}
	POSTGIS_DEBUGF(1, "cb_getEdgeWithinBox2D: query is: %s", sql->data);
	spi_result = SPI_execute(sql->data, !topo->be_data->data_changed, limit >= 0 ? limit : 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		*numelems = UINT64_MAX;
		return NULL;
	}
	pfree(sqldata.data);

	POSTGIS_DEBUGF(1,
		       "cb_getEdgeWithinBox2D: edge query "
		       "(limited by %d) returned " UINT64_FORMAT " rows",
		       elems_requested,
		       SPI_processed);
	*numelems = SPI_processed;
	if (!SPI_processed)
	{
		SPI_freetuptable(SPI_tuptable);
		return NULL;
	}

	if (elems_requested == -1)
	{
		/* This was an EXISTS query */
		{
			Datum dat;
			bool isnull, exists;
			dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
			exists = DatumGetBool(dat);
			*numelems = exists ? 1 : 0;
			SPI_freetuptable(SPI_tuptable);
			POSTGIS_DEBUGF(1, "cb_getEdgeWithinBox2D: exists ? " UINT64_FORMAT, *numelems);
		}
		return NULL;
	}

	if (*numelems > MaxAllocSize / sizeof(*edges))
	{
		SPI_freetuptable(SPI_tuptable);
		cberror(topo->be_data, "Too many topology edges in working extent (" UINT64_FORMAT ")", *numelems);
		*numelems = UINT64_MAX;
		return NULL;
	}

	edges = palloc0(sizeof(LWT_ISO_EDGE) * *numelems);
	for (i = 0; i < *numelems; ++i)
	{
		HeapTuple row = SPI_tuptable->vals[i];
		fillEdgeFields(&edges[i], row, SPI_tuptable->tupdesc, fields);
	}

	SPI_freetuptable(SPI_tuptable);

	return edges;
}

static LWT_ISO_FACE *
cb_getFaceWithinBox2D(const LWT_BE_TOPOLOGY *topo, const GBOX *box, uint64_t *numelems, int fields, int limit)
{
	MemoryContext oldcontext = CurrentMemoryContext;
	int spi_result;
	StringInfoData sqldata;
	StringInfo sql = &sqldata;
	uint64_t i;
	int elems_requested = limit;
	LWT_ISO_FACE *faces;

	initStringInfo(sql);

	if (elems_requested == -1)
	{
		appendStringInfoString(sql, "SELECT EXISTS ( SELECT 1");
	}
	else
	{
		appendStringInfoString(sql, "SELECT ");
		addFaceFields(sql, fields);
	}
	appendStringInfo(sql, " FROM %s.\"%sface\" WHERE ", topo->quoted_name, topology_table_prefix(topo));
	append_box2d_overlap(sql, topo, "mbr", box);
	if (elems_requested == -1)
	{
		appendStringInfoString(sql, ")");
	}
	else if (elems_requested > 0)
	{
		appendStringInfo(sql, " LIMIT %d", elems_requested);
	}
	POSTGIS_DEBUGF(1, "cb_getFaceWithinBox2D: query is: %s", sql->data);
	spi_result = SPI_execute(sql->data, !topo->be_data->data_changed, limit >= 0 ? limit : 0);
	MemoryContextSwitchTo(oldcontext); /* switch back */
	if (spi_result != SPI_OK_SELECT)
	{
		cberror(topo->be_data, "unexpected return (%d) from query execution: %s", spi_result, sql->data);
		pfree(sqldata.data);
		*numelems = UINT64_MAX;
		return NULL;
	}
	pfree(sqldata.data);

	POSTGIS_DEBUGF(1,
		       "cb_getFaceWithinBox2D: face query "
		       "(limited by %d) returned " UINT64_FORMAT " rows",
		       elems_requested,
		       SPI_processed);
	*numelems = SPI_processed;
	if (!SPI_processed)
	{
		return NULL;
	}

	if (elems_requested == -1)
	{
		/* This was an EXISTS query */
		{
			Datum dat;
			bool isnull, exists;
			dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
			exists = DatumGetBool(dat);
			*numelems = exists ? 1 : 0;
			POSTGIS_DEBUGF(1, "cb_getFaceWithinBox2D: exists ? " UINT64_FORMAT, *numelems);
		}

		SPI_freetuptable(SPI_tuptable);

		return NULL;
	}

	faces = palloc0(sizeof(*faces) * *numelems);
	for (i = 0; i < *numelems; ++i)
	{
		HeapTuple row = SPI_tuptable->vals[i];
		fillFaceFields(&faces[i], row, SPI_tuptable->tupdesc, fields);
	}

	SPI_freetuptable(SPI_tuptable);

	return faces;
}

static LWT_BE_CALLBACKS be_callbacks = {cb_lastErrorMessage,
					NULL, /* createTopology */
					cb_loadTopologyByName,
					cb_freeTopology,
					cb_getNodeById,
					cb_getNodeWithinDistance2D,
					cb_insertNodes,
					cb_getEdgeById,
					cb_getEdgeWithinDistance2D,
					cb_getNextEdgeId,
					cb_insertEdges,
					cb_updateEdges,
					cb_getFacesById,
					cb_updateTopoGeomEdgeSplit,
					cb_deleteEdges,
					cb_getNodeWithinBox2D,
					cb_getEdgeWithinBox2D,
					cb_getEdgeByNode,
					cb_updateNodes,
					cb_updateTopoGeomFaceSplit,
					cb_insertFaces,
					cb_updateFacesById,
					cb_getRingEdges,
					cb_updateEdgesById,
					cb_getEdgeByFace,
					cb_getNodeByFace,
					cb_updateNodesById,
					cb_deleteFacesById,
					cb_topoGetSRID,
					cb_topoGetPrecision,
					cb_topoHasZ,
					cb_deleteNodesById,
					cb_checkTopoGeomRemEdge,
					cb_updateTopoGeomFaceHeal,
					cb_checkTopoGeomRemNode,
					cb_updateTopoGeomEdgeHeal,
					cb_getFaceWithinBox2D,
					cb_checkTopoGeomRemIsoNode,
					cb_checkTopoGeomRemIsoEdge,
					cb_getClosestEdge,
					cb_computeFaceMBR,
					cb_getShorterRingEdges,
					cb_updateMergedFaceEdges,
					cb_getShorterSplitRingEdges};

static void
xact_callback(XactEvent event, void *arg)
{
	LWT_BE_DATA *data = (LWT_BE_DATA *)arg;
	POSTGIS_DEBUGF(1, "xact_callback called with event %d", event);
	while (data->state_guards)
		topo_state_guard_finish(data->state_guards);
	data->data_changed = false;
	data->topoLoadFailMessageFlavor = 0;
	while (data->split_tracker)
	{
		TOPOGEO_SPLIT_TRACKER *tracker = data->split_tracker;
		split_tracker_unlink(tracker);
		split_tracker_destroy(tracker);
	}
	data->last_loaded_topo = NULL;
}

static void
subxact_callback(SubXactEvent event, SubTransactionId mySubid, SubTransactionId parentSubid, void *arg)
{
	LWT_BE_DATA *data = (LWT_BE_DATA *)arg;

	if (event == SUBXACT_EVENT_ABORT_SUB)
	{
		TopoStateGuard **pp = &data->state_guards;
		while (*pp)
		{
			if ((*pp)->subid == mySubid)
				topo_state_guard_finish(*pp);
			else
				pp = &(*pp)->prev;
		}
	}
	else if (event == SUBXACT_EVENT_COMMIT_SUB)
	{
		TopoStateGuard *g;
		for (g = data->state_guards; g; g = g->prev)
		{
			if (g->subid == mySubid)
				g->subid = parentSubid;
		}
	}
}

static lwinterrupt_callback *prev_topo_interrupt_callback = NULL;

static void
topology_interrupt_callback(void)
{
#ifdef WIN32
	if (UNBLOCKED_SIGNAL_QUEUE())
		pgwin32_dispatch_queued_signals();
#endif
	if (QueryCancelPending || ProcDiePending)
		lwgeom_request_interrupt();
	else
		lwgeom_cancel_interrupt();
}

/*
 * Module load callback
 */
void _PG_init(void);
void
_PG_init(void)
{
	MemoryContext old_context;

	/*
	 * install PostgreSQL handlers for liblwgeom
	 * NOTE: they may be already in place!
	 */
	pg_install_lwgeom_handlers();
	prev_topo_interrupt_callback = lwgeom_register_interrupt_callback(topology_interrupt_callback);

	/* Switch to the top memory context so that the backend interface
	 * is valid for the whole backend lifetime */
	old_context = MemoryContextSwitchTo(TopMemoryContext);

	/* initialize backend data */
	be_data.data_changed = false;
	be_data.topoLoadFailMessageFlavor = 0;
	be_data.split_tracker = NULL;
	be_data.state_guards = NULL;
	be_data.last_loaded_topo = NULL;

	/* hook on transaction end to reset data_changed */
	RegisterXactCallback(xact_callback, &be_data);
	RegisterSubXactCallback(subxact_callback, &be_data);

	/* register callbacks against liblwgeom-topo */
	be_iface = lwt_CreateBackendIface(&be_data);
	lwt_BackendIfaceRegisterCallbacks(be_iface, &be_callbacks);
	be_iface->updateTopoGeomEdgeReuse = cb_updateTopoGeomEdgeReuse;

	/* Switch back to whatever memory context was in place
	 * at time of _PG_init enter.
	 * See http://www.postgresql.org/message-id/20150623114125.GD5835@localhost
	 */
	MemoryContextSwitchTo(old_context);
}

/*
 * Module unload callback
 */
void _PG_fini(void);
void
_PG_fini(void)
{
	elog(NOTICE, "Goodbye from PostGIS Topology %s", POSTGIS_VERSION);

	UnregisterSubXactCallback(subxact_callback, &be_data);
	UnregisterXactCallback(xact_callback, &be_data);
	lwgeom_register_interrupt_callback(prev_topo_interrupt_callback);
	lwt_FreeBackendIface(be_iface);
}

/*  ST_ModEdgeSplit(atopology, anedge, apoint) */
Datum ST_ModEdgeSplit(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_ModEdgeSplit);
Datum
ST_ModEdgeSplit(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	LWT_ELEMID edge_id;
	LWT_ELEMID node_id;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWPOINT *pt;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	edge_id = PG_GETARG_INT64(1);

	geom = PG_GETARG_GSERIALIZED_P(2);
	lwgeom = lwgeom_from_gserialized(geom);
	pt = lwgeom_as_lwpoint(lwgeom);
	if (!pt)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 2);
		lwpgerror("ST_ModEdgeSplit third argument must be a point geometry");
		PG_RETURN_NULL();
	}

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_ModEdgeSplit");
	node_id = lwt_ModEdgeSplit(topo, edge_id, pt, 0);
	POSTGIS_DEBUG(1, "lwt_ModEdgeSplit returned");
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 2);
	lwt_FreeTopology(topo);

	if (node_id == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();
	PG_RETURN_INT64(node_id);
}

/*  ST_NewEdgesSplit(atopology, anedge, apoint) */
Datum ST_NewEdgesSplit(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_NewEdgesSplit);
Datum
ST_NewEdgesSplit(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	LWT_ELEMID edge_id;
	LWT_ELEMID node_id;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWPOINT *pt;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	edge_id = PG_GETARG_INT64(1);

	geom = PG_GETARG_GSERIALIZED_P(2);
	lwgeom = lwgeom_from_gserialized(geom);
	pt = lwgeom_as_lwpoint(lwgeom);
	if (!pt)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 2);
		lwpgerror("ST_NewEdgesSplit third argument must be a point geometry");
		PG_RETURN_NULL();
	}
	if (lwpoint_is_empty(pt))
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 2);
		lwpgerror("SQL/MM Spatial exception - empty point");
		PG_RETURN_NULL();
	}

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_NewEdgesSplit");
	node_id = lwt_NewEdgesSplit(topo, edge_id, pt, 0);
	POSTGIS_DEBUG(1, "lwt_NewEdgesSplit returned");
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 2);
	lwt_FreeTopology(topo);

	if (node_id == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();
	PG_RETURN_INT64(node_id);
}

/*  ST_AddIsoNode(atopology, aface, apoint) */
Datum ST_AddIsoNode(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_AddIsoNode);
Datum
ST_AddIsoNode(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	LWT_ELEMID containing_face;
	LWT_ELEMID node_id;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWPOINT *pt;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(2))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	if (PG_ARGISNULL(1))
		containing_face = -1;
	else
	{
		containing_face = PG_GETARG_INT64(1);
		if (containing_face < 0)
		{
			lwpgerror("SQL/MM Spatial exception - not within face");
			PG_RETURN_NULL();
		}
	}

	geom = PG_GETARG_GSERIALIZED_P(2);
	lwgeom = lwgeom_from_gserialized(geom);
	pt = lwgeom_as_lwpoint(lwgeom);
	if (!pt)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 2);
		lwpgerror("SQL/MM Spatial exception - invalid point");
		PG_RETURN_NULL();
	}
	if (lwpoint_is_empty(pt))
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 2);
		lwpgerror("SQL/MM Spatial exception - empty point");
		PG_RETURN_NULL();
	}

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_AddIsoNode");
	node_id = lwt_AddIsoNode(topo, containing_face, pt, 0);
	POSTGIS_DEBUG(1, "lwt_AddIsoNode returned");
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 2);
	lwt_FreeTopology(topo);

	if (node_id == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();
	PG_RETURN_INT64(node_id);
}

/*  ST_AddIsoEdge(atopology, anode, anothernode, acurve) */
Datum ST_AddIsoEdge(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_AddIsoEdge);
Datum
ST_AddIsoEdge(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	LWT_ELEMID edge_id;
	LWT_ELEMID start_node, end_node;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWLINE *curve;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2) || PG_ARGISNULL(3))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	start_node = PG_GETARG_INT64(1);
	end_node = PG_GETARG_INT64(2);

	if (start_node == end_node)
	{
		lwpgerror("Closed edges would not be isolated, try ST_AddEdgeNewFaces");
		PG_RETURN_NULL();
	}

	geom = PG_GETARG_GSERIALIZED_P(3);
	lwgeom = lwgeom_from_gserialized(geom);
	curve = lwgeom_as_lwline(lwgeom);
	if (!curve)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 3);
		lwpgerror("SQL/MM Spatial exception - invalid curve");
		PG_RETURN_NULL();
	}

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_AddIsoEdge");
	edge_id = lwt_AddIsoEdge(topo, start_node, end_node, curve);
	POSTGIS_DEBUG(1, "lwt_AddIsoNode returned");
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 3);
	lwt_FreeTopology(topo);

	if (edge_id == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();
	PG_RETURN_INT64(edge_id);
}

static Datum
_topology_add_edge_face_op(PG_FUNCTION_ARGS, bool mod_face)
{
	text *toponame_text;
	char *toponame;
	LWT_ELEMID startnode_id, endnode_id;
	LWT_ELEMID edge_id;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWLINE *line;
	LWT_TOPOLOGY *topo;
	const char *sql_name = mod_face ? "ST_AddEdgeModFace" : "ST_AddEdgeNewFaces";

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2) || PG_ARGISNULL(3))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	startnode_id = PG_GETARG_INT64(1);
	endnode_id = PG_GETARG_INT64(2);

	geom = PG_GETARG_GSERIALIZED_P(3);
	lwgeom = lwgeom_from_gserialized(geom);
	line = lwgeom_as_lwline(lwgeom);
	if (!line)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 3);
		pfree(toponame);
		lwpgerror("%s fourth argument must be a line geometry", sql_name);
		PG_RETURN_NULL();
	}

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 3);
		pfree(toponame);
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 3);
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUGF(1, "Calling %s", mod_face ? "lwt_AddEdgeModFace" : "lwt_AddEdgeNewFaces");
	edge_id = mod_face ? lwt_AddEdgeModFace(topo, startnode_id, endnode_id, line, 0)
			   : lwt_AddEdgeNewFaces(topo, startnode_id, endnode_id, line, 0);
	POSTGIS_DEBUGF(1, "%s returned", mod_face ? "lwt_AddEdgeModFace" : "lwt_AddEdgeNewFaces");
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 3);
	lwt_FreeTopology(topo);

	if (edge_id == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();
	PG_RETURN_INT64(edge_id);
}

/*  ST_AddEdgeModFace(atopology, snode, enode, line) */
Datum ST_AddEdgeModFace(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_AddEdgeModFace);
Datum
ST_AddEdgeModFace(PG_FUNCTION_ARGS)
{ return _topology_add_edge_face_op(fcinfo, true); }

/*  ST_AddEdgeNewFaces(atopology, snode, enode, line) */
Datum ST_AddEdgeNewFaces(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_AddEdgeNewFaces);
Datum
ST_AddEdgeNewFaces(PG_FUNCTION_ARGS)
{ return _topology_add_edge_face_op(fcinfo, false); }

static Datum
_topology_face_geom_op(PG_FUNCTION_ARGS, LWT_BE_IFACE *iface,
                       LWGEOM *(*op)(LWT_TOPOLOGY *, LWT_ELEMID), const char *op_name)
{
	text *toponame_text;
	char *toponame;
	LWT_ELEMID face_id;
	LWGEOM *lwgeom;
	LWT_TOPOLOGY *topo;
	GSERIALIZED *geom;
	MemoryContext old_context, spi_context;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	face_id = PG_GETARG_INT64(1);

	old_context = CurrentMemoryContext;
	if (SPI_OK_CONNECT != SPI_connect())
	{
		pfree(toponame);
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopology(iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUGF(1, "Calling %s", op_name);
	lwgeom = op(topo, face_id);
	POSTGIS_DEBUGF(1, "%s returned", op_name);
	lwt_FreeTopology(topo);

	if (!lwgeom)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	/* Serialize in upper memory context (outside of SPI) */
	spi_context = MemoryContextSwitchTo(old_context);
	geom = geometry_serialize(lwgeom);
	MemoryContextSwitchTo(spi_context);

	/* No need to free lwgeom here because they will go away with the SPI context */

	SPI_finish();

	PG_RETURN_POINTER(geom);
}

/* ST_GetFaceGeometry(atopology, aface) */
Datum ST_GetFaceGeometry(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_GetFaceGeometry);
Datum
ST_GetFaceGeometry(PG_FUNCTION_ARGS)
{ return _topology_face_geom_op(fcinfo, be_iface, lwt_GetFaceGeometry, "lwt_GetFaceGeometry"); }

/* Keep the snapshot that selected a face even if a previous write set
 * be_data.data_changed and would otherwise make SPI take new snapshots. */
static Datum
topo_read_face(PG_FUNCTION_ARGS, LWGEOM *(*op)(LWT_TOPOLOGY *, LWT_ELEMID), const char *op_name)
{
	LWT_BE_DATA data = {0};
	LWT_BE_IFACE reader = {.data = &data, .cb = &be_callbacks};

	return _topology_face_geom_op(fcinfo, &reader, op, op_name);
}

Datum ST_GetFaceGeometryReadOnly(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_GetFaceGeometryReadOnly);
Datum
ST_GetFaceGeometryReadOnly(PG_FUNCTION_ARGS)
{ return topo_read_face(fcinfo, lwt_GetFaceGeometry, "lwt_GetFaceGeometry"); }

/* GetFaceExteriorRing(atopology, aface) */
Datum GetFaceExteriorRing(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(GetFaceExteriorRing);
Datum
GetFaceExteriorRing(PG_FUNCTION_ARGS)
{ return _topology_face_geom_op(fcinfo, be_iface, lwt_GetFaceExteriorRing, "lwt_GetFaceExteriorRing"); }

/* PointOnFace(atopology, aface) */
Datum PointOnFace(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(PointOnFace);
Datum
PointOnFace(PG_FUNCTION_ARGS)
{ return _topology_face_geom_op(fcinfo, be_iface, lwt_GetFacePoint, "lwt_GetFacePoint"); }

/* Read the face in the snapshot that selected its membership. */
Datum PointOnFaceReadOnly(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(PointOnFaceReadOnly);
Datum
PointOnFaceReadOnly(PG_FUNCTION_ARGS)
{ return topo_read_face(fcinfo, lwt_GetFacePoint, "lwt_GetFacePoint"); }

typedef struct FACEEDGESSTATE {
	LWT_ELEMID *elems;
	int nelems;
	int curr;
} FACEEDGESSTATE;

/* ST_GetFaceEdges(atopology, aface) */
Datum ST_GetFaceEdges(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_GetFaceEdges);
Datum
ST_GetFaceEdges(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	LWT_ELEMID face_id;
	int nelems;
	LWT_ELEMID *elems;
	LWT_TOPOLOGY *topo;
	FuncCallContext *funcctx;
	MemoryContext oldcontext, newcontext;
	HeapTuple tuple;
	FACEEDGESSTATE *state;
	Datum result;
	Datum ret[2];
	bool isnull[2] = {0, 0};

	if (SRF_IS_FIRSTCALL())
	{

		POSTGIS_DEBUG(1, "ST_GetFaceEdges first call");
		funcctx = SRF_FIRSTCALL_INIT();
		newcontext = funcctx->multi_call_memory_ctx;

		if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
		{
			lwpgerror("SQL/MM Spatial exception - null argument");
			PG_RETURN_NULL();
		}

		toponame_text = PG_GETARG_TEXT_P(0);
		toponame = text_to_cstring(toponame_text);
		PG_FREE_IF_COPY(toponame_text, 0);

		face_id = PG_GETARG_INT64(1);

		if (SPI_OK_CONNECT != SPI_connect())
		{
			lwpgerror("Could not connect to SPI");
			PG_RETURN_NULL();
		}

		topo = lwt_LoadTopology(be_iface, toponame);
		oldcontext = MemoryContextSwitchTo(newcontext);
		pfree(toponame);
		if (!topo)
		{
			/* should never reach this point, as lwerror would raise an exception */
			SPI_finish();
			PG_RETURN_NULL();
		}

		POSTGIS_DEBUG(1, "Calling lwt_GetFaceEdges");
		nelems = lwt_GetFaceEdges(topo, face_id, &elems);
		POSTGIS_DEBUGF(1, "lwt_GetFaceEdges returned %d", nelems);
		lwt_FreeTopology(topo);

		if (nelems < 0)
		{
			/* should never reach this point, as lwerror would raise an exception */
			SPI_finish();
			PG_RETURN_NULL();
		}

		state = lwalloc(sizeof(FACEEDGESSTATE));
		state->elems = elems;
		state->nelems = nelems;
		state->curr = 0;
		funcctx->user_fctx = state;

		/*
		 * Get tuple description for return type
		 */
		if (get_call_result_type(fcinfo, 0, &funcctx->tuple_desc) != TYPEFUNC_COMPOSITE)
		{
			SPI_finish();
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("set-valued function called in context that cannot accept a set")));
		}
		BlessTupleDesc(funcctx->tuple_desc);

		POSTGIS_DEBUG(1, "lwt_GetFaceEdges calling SPI_finish");

		MemoryContextSwitchTo(oldcontext);

		SPI_finish();
	}

	/* stuff done on every call of the function */
	funcctx = SRF_PERCALL_SETUP();

	/* get state */
	state = funcctx->user_fctx;
	if (!state)
	{
		SRF_RETURN_DONE(funcctx);
	}

	if (state->curr == state->nelems)
	{
		if (state->nelems)
			lwfree(state->elems);
		lwfree(state);
		SRF_RETURN_DONE(funcctx);
	}

	POSTGIS_DEBUGF(1, "ST_GetFaceEdges: cur:%d, edge:%" LWTFMT_ELEMID, state->curr, state->elems[state->curr]);

	ret[0] = Int32GetDatum(state->curr + 1);
	ret[1] = Int64GetDatum(state->elems[state->curr]);
	tuple = heap_form_tuple(funcctx->tuple_desc, ret, isnull);
	result = HeapTupleGetDatum(tuple);
	state->curr++;

	SRF_RETURN_NEXT(funcctx, result);
}

/*  ST_ChangeEdgeGeom(atopology, anedge, acurve) */
Datum ST_ChangeEdgeGeom(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_ChangeEdgeGeom);
Datum
ST_ChangeEdgeGeom(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char buf[64];
	char *toponame;
	int ret;
	LWT_ELEMID edge_id;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWLINE *line;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	edge_id = PG_GETARG_INT64(1);

	geom = PG_GETARG_GSERIALIZED_P(2);
	lwgeom = lwgeom_from_gserialized(geom);
	line = lwgeom_as_lwline(lwgeom);
	if (!line)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 2);
		lwpgerror("ST_ChangeEdgeGeom third argument must be a line geometry");
		PG_RETURN_NULL();
	}

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_ChangeEdgeGeom");
	ret = lwt_ChangeEdgeGeom(topo, edge_id, line);
	POSTGIS_DEBUG(1, "lwt_ChangeEdgeGeom returned");
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 2);
	lwt_FreeTopology(topo);

	if (ret == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();

	if (snprintf(buf, 64, "Edge %" LWTFMT_ELEMID " changed", edge_id) >= 64)
	{
		buf[63] = '\0';
	}
	PG_RETURN_TEXT_P(cstring_to_text(buf));
}

/*  ST_RemoveIsoNode(atopology, anode) */
Datum ST_RemoveIsoNode(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_RemoveIsoNode);
Datum
ST_RemoveIsoNode(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char buf[64];
	char *toponame;
	int ret;
	LWT_ELEMID node_id;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	node_id = PG_GETARG_INT64(1);

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_RemoveIsoNode");
	ret = lwt_RemoveIsoNode(topo, node_id);
	POSTGIS_DEBUG(1, "lwt_RemoveIsoNode returned");
	lwt_FreeTopology(topo);

	if (ret == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();

	if (snprintf(buf, 64, "Isolated node %" LWTFMT_ELEMID " removed", node_id) >= 64)
	{
		buf[63] = '\0';
	}
	PG_RETURN_TEXT_P(cstring_to_text(buf));
}

/*  ST_RemIsoEdge(atopology, anedge) */
Datum ST_RemIsoEdge(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_RemIsoEdge);
Datum
ST_RemIsoEdge(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char buf[64];
	char *toponame;
	int ret;
	LWT_ELEMID node_id;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	node_id = PG_GETARG_INT64(1);

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_RemIsoEdge");
	ret = lwt_RemIsoEdge(topo, node_id);
	POSTGIS_DEBUG(1, "lwt_RemIsoEdge returned");
	lwt_FreeTopology(topo);

	if (ret == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();

	if (snprintf(buf, 64, "Isolated edge %" LWTFMT_ELEMID " removed", node_id) >= 64)
	{
		buf[63] = '\0';
	}
	PG_RETURN_TEXT_P(cstring_to_text(buf));
}

/*  ST_MoveIsoNode(atopology, anode, apoint) */
Datum ST_MoveIsoNode(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_MoveIsoNode);
Datum
ST_MoveIsoNode(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char buf[64];
	char *toponame;
	int ret;
	LWT_ELEMID node_id;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWPOINT *pt;
	LWT_TOPOLOGY *topo;
	POINT2D p;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	node_id = PG_GETARG_INT64(1);

	geom = PG_GETARG_GSERIALIZED_P(2);
	lwgeom = lwgeom_from_gserialized(geom);
	pt = lwgeom_as_lwpoint(lwgeom);
	if (!pt)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 2);
		lwpgerror("SQL/MM Spatial exception - invalid point");
		PG_RETURN_NULL();
	}

	if (!getPoint2d_p(pt->point, 0, &p))
	{
		/* Do not let empty points in, see
		 * https://trac.osgeo.org/postgis/ticket/3234
		 */
		lwpgerror("SQL/MM Spatial exception - empty point");
		PG_RETURN_NULL();
	}

	/* TODO: check point for NaN values ? */

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_MoveIsoNode");
	ret = lwt_MoveIsoNode(topo, node_id, pt);
	POSTGIS_DEBUG(1, "lwt_MoveIsoNode returned");
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 2);
	lwt_FreeTopology(topo);

	if (ret == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();

	if (snprintf(buf, 64, "Isolated Node %" LWTFMT_ELEMID " moved to location %g,%g", node_id, p.x, p.y) >= 64)
	{
		buf[63] = '\0';
	}
	PG_RETURN_TEXT_P(cstring_to_text(buf));
}

/*  ST_RemEdgeModFace(atopology, anedge) */
Datum ST_RemEdgeModFace(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_RemEdgeModFace);
Datum
ST_RemEdgeModFace(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	LWT_ELEMID ret;
	LWT_ELEMID node_id;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	node_id = PG_GETARG_INT64(1);

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_RemEdgeModFace");
	ret = lwt_RemEdgeModFace(topo, node_id);
	POSTGIS_DEBUG(1, "lwt_RemEdgeModFace returned");
	lwt_FreeTopology(topo);

	if (ret == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();

	PG_RETURN_INT64(ret);
}

/*  ST_RemEdgeNewFace(atopology, anedge) */
Datum ST_RemEdgeNewFace(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_RemEdgeNewFace);
Datum
ST_RemEdgeNewFace(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	LWT_ELEMID ret;
	LWT_ELEMID node_id;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	node_id = PG_GETARG_INT64(1);

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_RemEdgeNewFace");
	ret = lwt_RemEdgeNewFace(topo, node_id);
	POSTGIS_DEBUG(1, "lwt_RemEdgeNewFace returned");
	lwt_FreeTopology(topo);
	SPI_finish();

	if (ret <= 0)
	{
		/* error or no face created */
		PG_RETURN_NULL();
	}

	PG_RETURN_INT64(ret);
}

PG_FUNCTION_INFO_V1(EdgeMerge);
Datum
EdgeMerge(PG_FUNCTION_ARGS)
{
	LWT_ELEMID edge = PG_GETARG_INT64(1);
	LWT_TOPOLOGY *topo;
	int ok;

	if (SPI_connect() != SPI_OK_CONNECT)
		elog(ERROR, "Could not connect to SPI");
	topo = lwt_LoadTopologyArgForWrite(fcinfo, false);
	if (!topo)
		elog(ERROR, "Could not load topology");

	ok = lwt_EdgeMerge(topo, edge);
	lwt_FreeTopology(topo);
	SPI_finish();
	if (!ok)
		elog(ERROR, "Could not merge edge " INT64_FORMAT, edge);
	PG_RETURN_INT64(edge);
}

/*  ST_ModEdgeHeal(atopology, anedge, anotheredge) */
Datum ST_ModEdgeHeal(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_ModEdgeHeal);
Datum
ST_ModEdgeHeal(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	LWT_ELEMID ret;
	LWT_ELEMID eid1, eid2;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	eid1 = PG_GETARG_INT64(1);
	eid2 = PG_GETARG_INT64(2);

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_ModEdgeHeal");
	ret = lwt_ModEdgeHeal(topo, eid1, eid2);
	POSTGIS_DEBUG(1, "lwt_ModEdgeHeal returned");
	lwt_FreeTopology(topo);
	SPI_finish();

	if (ret <= 0)
	{
		/* error, should have sent message already */
		PG_RETURN_NULL();
	}

	PG_RETURN_INT64(ret);
}

/*  ST_NewEdgeHeal(atopology, anedge, anotheredge) */
Datum ST_NewEdgeHeal(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(ST_NewEdgeHeal);
Datum
ST_NewEdgeHeal(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	LWT_ELEMID ret;
	LWT_ELEMID eid1, eid2;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	eid1 = PG_GETARG_INT64(1);
	eid2 = PG_GETARG_INT64(2);

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopologyForWrite(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_NewEdgeHeal");
	ret = lwt_NewEdgeHeal(topo, eid1, eid2);
	POSTGIS_DEBUG(1, "lwt_NewEdgeHeal returned");
	lwt_FreeTopology(topo);
	SPI_finish();

	if (ret <= 0)
	{
		/* error, should have sent message already */
		PG_RETURN_NULL();
	}

	PG_RETURN_INT64(ret);
}

/*  GetNodeByPoint(atopology, point, tolerance) */
Datum GetNodeByPoint(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(GetNodeByPoint);
Datum
GetNodeByPoint(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	double tol;
	LWT_ELEMID node_id;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWPOINT *pt;
	LWT_TOPOLOGY *topo;

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	geom = PG_GETARG_GSERIALIZED_P(1);
	lwgeom = lwgeom_from_gserialized(geom);
	pt = lwgeom_as_lwpoint(lwgeom);
	if (!pt)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 1);
		lwpgerror("Node geometry must be a point");
		PG_RETURN_NULL();
	}

	tol = PG_GETARG_FLOAT8(2);
	if (tol < 0 && tol != -1)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 1);
		lwpgerror("Tolerance must be -1 or >=0");
		PG_RETURN_NULL();
	}

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopology(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_GetNodeByPoint");
	node_id = lwt_GetNodeByPoint(topo, pt, tol);
	POSTGIS_DEBUG(1, "lwt_GetNodeByPoint returned");
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 1);
	lwt_FreeTopology(topo);

	if (node_id == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();
	PG_RETURN_INT64(node_id);
}

/*  GetEdgeByPoint(atopology, point, tolerance) */
Datum GetEdgeByPoint(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(GetEdgeByPoint);
Datum
GetEdgeByPoint(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	double tol;
	LWT_ELEMID node_id;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWPOINT *pt;
	LWT_TOPOLOGY *topo;

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	geom = PG_GETARG_GSERIALIZED_P(1);
	lwgeom = lwgeom_from_gserialized(geom);
	pt = lwgeom_as_lwpoint(lwgeom);
	if (!pt)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 1);
		lwpgerror("Node geometry must be a point");
		PG_RETURN_NULL();
	}

	tol = PG_GETARG_FLOAT8(2);
	if (tol < 0 && tol != -1)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 1);
		lwpgerror("Tolerance must be -1 or >=0");
		PG_RETURN_NULL();
	}

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopology(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_GetEdgeByPoint");
	node_id = lwt_GetEdgeByPoint(topo, pt, tol);
	POSTGIS_DEBUG(1, "lwt_GetEdgeByPoint returned");
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 1);
	lwt_FreeTopology(topo);

	if (node_id == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();
	PG_RETURN_INT64(node_id);
}

/*  GetFaceByPoint(atopology, point, tolerance) */
Datum GetFaceByPoint(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(GetFaceByPoint);
Datum
GetFaceByPoint(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	double tol;
	LWT_ELEMID node_id;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWPOINT *pt;
	LWT_TOPOLOGY *topo;

	lwpgwarning("This function should not be hit, please upgrade your PostGIS install");

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	geom = PG_GETARG_GSERIALIZED_P(1);
	lwgeom = lwgeom_from_gserialized(geom);
	pt = lwgeom_as_lwpoint(lwgeom);
	if (!pt)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 1);
		lwpgerror("Node geometry must be a point");
		PG_RETURN_NULL();
	}

	tol = PG_GETARG_FLOAT8(2);
	if (tol < 0 && tol != -1)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 1);
		lwpgerror("Tolerance must be -1 or >=0");
		PG_RETURN_NULL();
	}

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = lwt_LoadTopology(be_iface, toponame);
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_GetFaceByPoint");
	node_id = lwt_GetFaceByPoint(topo, pt, tol);
	POSTGIS_DEBUG(1, "lwt_GetFaceByPoint returned");
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 1);
	lwt_FreeTopology(topo);

	if (node_id == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();
	PG_RETURN_INT64(node_id);
}

static Datum
TopoGeo_AddPoint_impl(FunctionCallInfo fcinfo, bool topology_record)
{
	double tol;
	LWT_ELEMID node_id;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWPOINT *pt;
	LWT_TOPOLOGY *topo;
	bool primitives_read_only;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	geom = PG_GETARG_GSERIALIZED_P(1);
	lwgeom = lwgeom_from_gserialized(geom);
	pt = lwgeom_as_lwpoint(lwgeom);
	if (!pt)
	{
		{
			char buf[32];
			_lwtype_upper_name(lwgeom_get_type(lwgeom), buf, 32);
			lwgeom_free(lwgeom);
			PG_FREE_IF_COPY(geom, 1);
			lwpgerror(
			    "Invalid geometry type (%s) passed to TopoGeo_AddPoint"
			    ", expected POINT",
			    buf);
			PG_RETURN_NULL();
		}
	}

	tol = PG_GETARG_FLOAT8(2);
	if (tol < 0 && tol != -1)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 1);
		lwpgerror("Tolerance must be -1 or >=0 ");
		PG_RETURN_NULL();
	}

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	primitives_read_only = (PG_NARGS() > 3 && !PG_GETARG_BOOL(3));
	topo = primitives_read_only ? load_topology_arg_for_geom(fcinfo, topology_record, geom, lwgeom, 1)
				    : load_topology_arg_for_geom_write(fcinfo, topology_record, geom, lwgeom, 1);
	if (!topo)
		PG_RETURN_NULL();

	topo->be_topo->primitives_read_only = primitives_read_only;

	POSTGIS_DEBUG(1, "Calling lwt_AddPoint");
	node_id = lwt_AddPoint(topo, pt, tol);
	POSTGIS_DEBUG(1, "lwt_AddPoint returned");
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 1);
	lwt_FreeTopology(topo);

	if (node_id == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();
	PG_RETURN_INT64(node_id);
}

/*  TopoGeo_AddPoint(atopology, point, tolerance) */
Datum TopoGeo_AddPoint(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeo_AddPoint);
Datum
TopoGeo_AddPoint(PG_FUNCTION_ARGS)
{ return TopoGeo_AddPoint_impl(fcinfo, false); }

Datum TopoGeo_AddPointTopology(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeo_AddPointTopology);
Datum
TopoGeo_AddPointTopology(PG_FUNCTION_ARGS)
{ return TopoGeo_AddPoint_impl(fcinfo, true); }

typedef struct {
	LWT_ELEMID *elems;
	int nelems;
	int elem_idx;
	LWT_EDGE_SPLIT_DETAIL *splits;
	uint32_t nsplits;
	uint32_t split_idx;
	uint32_t piece_idx;
	text *input_label;
	text *split_label;
} TOPOGEO_LINESTRING_DETAILS_STATE;

static int
cmp_elemid(const void *a, const void *b)
{
	const LWT_ELEMID *pa = a, *pb = b;
	if (*pa < *pb)
		return -1;
	if (*pa > *pb)
		return 1;
	return 0;
}

/*
 * Verify in the current SPI connection that every positive edge identifier
 * TopoGeo_AddLineStringDetails is about to emit still exists in edge_data.
 * Must be called in a scratch SPI memory context before returning any rows.
 */
static void
topogeo_check_edges_exist(const char *topo_name,
			  const LWT_ELEMID *elems,
			  int nelems,
			  const TOPOGEO_SPLIT_TRACKER *tracker)
{
	size_t max_ids = (nelems > 0 && elems) ? (size_t)nelems : 0;
	LWT_ELEMID *edge_ids;
	Datum *datums;
	size_t nids = 0;
	ArrayType *ids_arr;
	Oid argtypes[1] = { INT8ARRAYOID };
	Datum values[1];
	const char *qident;
	StringInfoData sql;
	int spi_result;

	if (!topo_name)
		return;

	for (uint32_t s = 0; s < tracker->nsplits; ++s)
		max_ids += tracker->splits[s].npieces;

	if (max_ids == 0)
		return;

	edge_ids = palloc(sizeof(LWT_ELEMID) * max_ids);
	if (elems)
	{
		for (int i = 0; i < nelems; ++i)
		{
			LWT_ELEMID id = elems[i] < 0 ? -elems[i] : elems[i];
			if (id > 0)
				edge_ids[nids++] = id;
		}
	}
	for (uint32_t s = 0; s < tracker->nsplits; ++s)
	{
		const LWT_EDGE_SPLIT_DETAIL *entry = &tracker->splits[s];
		for (uint32_t p = 0; p < entry->npieces; ++p)
		{
			LWT_ELEMID id = entry->pieces[p];
			if (id > 0)
				edge_ids[nids++] = id;
		}
	}

	if (nids == 0)
	{
		pfree(edge_ids);
		return;
	}

	if (nids > 1)
	{
		size_t unique_n = 1;
		qsort(edge_ids, nids, sizeof(LWT_ELEMID), cmp_elemid);
		for (size_t i = 1; i < nids; ++i)
		{
			if (edge_ids[i] != edge_ids[unique_n - 1])
				edge_ids[unique_n++] = edge_ids[i];
		}
		nids = unique_n;
	}

	datums = palloc(sizeof(Datum) * nids);
	for (size_t i = 0; i < nids; ++i)
		datums[i] = Int64GetDatum((int64)edge_ids[i]);
	pfree(edge_ids);

	ids_arr = construct_array(datums, (int)nids, INT8OID, sizeof(int64), FLOAT8PASSBYVAL, TYPALIGN_DOUBLE);
	pfree(datums);

	qident = quote_identifier(topo_name);
	initStringInfo(&sql);
	appendStringInfo(&sql,
			 "SELECT id "
			 "FROM pg_catalog.unnest($1::bigint[]) AS u(id) "
			 "WHERE NOT EXISTS ("
			 "  SELECT 1 FROM %s.edge_data e WHERE e.edge_id = u.id"
			 ") "
			 "ORDER BY id "
			 "LIMIT 1",
			 qident);
	if (qident != topo_name)
		pfree((char *)qident);

	values[0] = PointerGetDatum(ids_arr);
	spi_result = SPI_execute_with_args(sql.data, 1, argtypes, values, NULL, false, 1);
	pfree(sql.data);
	pfree(ids_arr);

	if (spi_result != SPI_OK_SELECT)
		lwpgerror("unexpected return (%d) from edge survival check query", spi_result);

	if (SPI_processed > 0)
	{
		bool isnull = false;
		Datum val = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
		LWT_ELEMID missing_id = isnull ? 0 : (LWT_ELEMID)DatumGetInt64(val);
		SPI_freetuptable(SPI_tuptable);
		lwpgerror("Topology \"%s\" edge %" LWTFMT_ELEMID " was removed during TopoGeo_AddLineStringDetails",
			  topo_name,
			  missing_id);
	}
	SPI_freetuptable(SPI_tuptable);
}

typedef struct {
	LWT_TOPOLOGY *topo;
	LWLINE *ln;
	double tol;
	int *nelems_out;
	int max_new_edges;
	bool automatic;
	bool snap_existing_edges;
	MemoryContext result_ctx;
	MemoryContext oldcontext;
	TOPOGEO_SPLIT_TRACKER *tracker;
	int pre_flavor;
	TOPOGEO_SPLIT_TRACKER *prev_tracker;
} TOPOGEO_ADDLINE_EXEC_CTX;

typedef struct TopogeoAddLineGuard TopogeoAddLineGuard;

typedef struct {
	MemoryContextCallback cb;
	TOPOGEO_SPLIT_TRACKER *tracker;
	TopogeoAddLineGuard *owner;
} TrackerCtxGuard;

struct TopogeoAddLineGuard {
	TopoStateGuard base;
	int pre_flavor;
	TOPOGEO_SPLIT_TRACKER *prev_tracker;
	TOPOGEO_SPLIT_TRACKER *tracker;
	TrackerCtxGuard *tguard;
};

static void
topogeo_tracker_ctx_cleanup(void *arg)
{
	TrackerCtxGuard *tguard = (TrackerCtxGuard *)arg;
	TOPOGEO_SPLIT_TRACKER *tracker = tguard->tracker;

	tguard->tracker = NULL;
	if (tguard->owner)
	{
		tguard->owner->tracker = NULL;
		tguard->owner->tguard = NULL;
		tguard->owner = NULL;
	}
	if (tracker)
	{
		split_tracker_unlink(tracker);
		split_tracker_destroy(tracker);
	}
}

static void
topogeo_addlinestring_restore(TopoStateGuard *base)
{
	TopogeoAddLineGuard *guard = (TopogeoAddLineGuard *)base;
	TOPOGEO_SPLIT_TRACKER *tracker = guard->tracker;

	be_data.topoLoadFailMessageFlavor = guard->pre_flavor;
	if (guard->tguard)
	{
		guard->tguard->tracker = NULL;
		guard->tguard->owner = NULL;
		guard->tguard = NULL;
	}
	if (tracker)
	{
		guard->tracker = NULL;
		split_tracker_unlink(tracker);
		split_tracker_destroy(tracker);
	}
}

static LWT_ELEMID *
topogeo_addlinestring_exec(const TOPOGEO_ADDLINE_EXEC_CTX *ctx)
{
	LWT_ELEMID *elems = NULL;
	char *topo_name = NULL;
	TOPOGEO_SPLIT_TRACKER *tracker = ctx->tracker;
	TopogeoAddLineGuard *guard;
	TrackerCtxGuard *tguard = NULL;

	guard = MemoryContextAlloc(ctx->oldcontext, sizeof(*guard));
	if (tracker)
		tguard = MemoryContextAlloc(ctx->result_ctx, sizeof(*tguard));

	guard->pre_flavor = ctx->pre_flavor;
	guard->prev_tracker = ctx->prev_tracker;
	guard->tracker = tracker;
	guard->tguard = tguard;
	topo_state_guard_push(&guard->base, ctx->oldcontext, topogeo_addlinestring_restore);

	if (tracker)
	{
		tguard->cb.func = topogeo_tracker_ctx_cleanup;
		tguard->cb.arg = tguard;
		tguard->tracker = tracker;
		tguard->owner = guard;
		MemoryContextRegisterResetCallback(ctx->result_ctx, &tguard->cb);
	}

	MemoryContextSwitchTo(ctx->result_ctx);
	if (tracker)
	{
		tracker->target_topo = be_data.last_loaded_topo;
		tracker->target_topo_id = be_data.last_loaded_topo ? be_data.last_loaded_topo->id : 0;
		if (tracker->target_topo && tracker->target_topo->name)
			topo_name = MemoryContextStrdup(ctx->oldcontext, tracker->target_topo->name);
		be_data.split_tracker = tracker;
	}
	POSTGIS_DEBUG(1, "Calling lwt_AddLine");
	elems = _lwt_AddLineSnapExistingWithSplits(ctx->topo,
						   ctx->ln,
						   ctx->tol,
						   ctx->nelems_out,
						   ctx->max_new_edges,
						   ctx->automatic,
						   ctx->snap_existing_edges,
						   tracker ? &tracker->splits : NULL,
						   tracker ? &tracker->nsplits : NULL);
	POSTGIS_DEBUG(1, "lwt_AddLine returned");
	if (tracker && *ctx->nelems_out >= 0)
	{
		MemoryContextSwitchTo(ctx->oldcontext);
		topogeo_check_edges_exist(topo_name, elems, *ctx->nelems_out, tracker);
	}
	if (topo_name)
		pfree(topo_name);

	if (tguard)
	{
		tguard->tracker = NULL;
		tguard->owner = NULL;
	}
	guard->tguard = NULL;
	topo_state_guard_cancel(&guard->base);
	be_data.topoLoadFailMessageFlavor = ctx->pre_flavor;
	if (tracker)
		split_tracker_unlink(tracker);
	MemoryContextSwitchTo(ctx->oldcontext);

	return elems;
}

static bool
topogeo_addlinestring_run(FunctionCallInfo fcinfo,
			  MemoryContext result_ctx,
			  TOPOGEO_SPLIT_TRACKER *tracker,
			  bool topology_record,
			  bool allow_snap_edges,
			  bool allow_automatic,
			  LWT_ELEMID **elems_out,
			  int *nelems_out)
{
	double tol;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWLINE *ln;
	int max_new_edges = -1; /* defaults to unlimited */
	int pre_flavor;
	TOPOGEO_SPLIT_TRACKER *prev_tracker;
	MemoryContext oldcontext;
	LWT_TOPOLOGY *topo = NULL;
	LWT_ELEMID *elems = NULL;
	bool automatic;
	bool snap_existing_edges;
	bool primitives_read_only;
	char errmsg_buf[128];
	const char *err = NULL;

	*elems_out = NULL;
	*nelems_out = -1;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		return false;
	}

	if (PG_NARGS() > 3 && !PG_ARGISNULL(3))
		max_new_edges = PG_GETARG_INT32(3);

	geom = PG_GETARG_GSERIALIZED_P(1);
	lwgeom = lwgeom_from_gserialized(geom);
	ln = lwgeom_as_lwline(lwgeom);
	tol = PG_GETARG_FLOAT8(2);

	if (!ln)
	{
		char typebuf[32];
		_lwtype_upper_name(lwgeom_get_type(lwgeom), typebuf, 32);
		snprintf(errmsg_buf,
			 sizeof(errmsg_buf),
			 "Invalid geometry type (%s) passed to TopoGeo_AddLinestring, expected LINESTRING",
			 typebuf);
		err = errmsg_buf;
	}
	else if (tol < 0 && tol != -1)
	{
		err = "Tolerance must be -1 or >=0 ";
	}
	else if (SPI_OK_CONNECT != SPI_connect())
	{
		err = "Could not connect to SPI";
	}

	if (err || !ln)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 1);
		if (err)
			lwpgerror("%s", err);
		return false;
	}

	pre_flavor = be_data.topoLoadFailMessageFlavor;
	prev_tracker = be_data.split_tracker;
	oldcontext = CurrentMemoryContext;
	automatic = tol == -1 || (allow_automatic && PG_NARGS() > 4 && !PG_ARGISNULL(4) && PG_GETARG_BOOL(4));
	snap_existing_edges = allow_snap_edges && PG_NARGS() > 4 && !PG_ARGISNULL(4) && PG_GETARG_BOOL(4);
	if (tracker)
	{
		tracker->prev_tracker = prev_tracker;
		tracker->target_topo = NULL;
		tracker->target_topo_id = 0;
		tracker->splits = NULL;
		tracker->nsplits = 0;
	}

	primitives_read_only = (allow_automatic && PG_NARGS() > 5 && !PG_GETARG_BOOL(5));
	be_data.last_loaded_topo = NULL;
	topo = primitives_read_only ? load_topology_arg_for_geom(fcinfo, topology_record, geom, lwgeom, 1)
				    : load_topology_arg_for_geom_write(fcinfo, topology_record, geom, lwgeom, 1);
	if (!topo)
	{
		PG_FREE_IF_COPY(geom, 1);
		return false;
	}

	topo->be_topo->primitives_read_only = primitives_read_only;

	/* Nothing to do if line is empty */
	if (lwline_is_empty(ln))
	{
		*nelems_out = 0;
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 1);
		lwt_FreeTopology(topo);
		be_data.last_loaded_topo = NULL;
		SPI_finish();
		return false;
	}

	{
		const TOPOGEO_ADDLINE_EXEC_CTX exec_ctx = {
			.topo = topo,
			.ln = ln,
			.tol = tol,
			.nelems_out = nelems_out,
			.max_new_edges = max_new_edges,
			.automatic = automatic,
			.snap_existing_edges = snap_existing_edges,
			.result_ctx = result_ctx,
			.oldcontext = oldcontext,
			.tracker = tracker,
			.pre_flavor = pre_flavor,
			.prev_tracker = prev_tracker,
		};
		elems = topogeo_addlinestring_exec(&exec_ctx);
	}

	if (topo->be_topo->primitives_read_only && *nelems_out == 0)
		topology_primitives_required();

	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 1);
	if (topo)
		lwt_FreeTopology(topo);
	be_data.last_loaded_topo = NULL;

	POSTGIS_DEBUG(1, "TopoGeo_AddLinestring calling SPI_finish");
	SPI_finish();

	if (!topo || *nelems_out < 0)
		return false;

	*elems_out = elems;
	return true;
}

/*  TopoGeo_AddLinestring(atopology, line, tolerance, max_edges, snap_edges) */
static Datum
TopoGeo_AddLinestring_common(PG_FUNCTION_ARGS, bool topology_record, bool allow_snap_edges, bool allow_automatic)
{
	FuncCallContext *funcctx;
	MemoryContext oldcontext, newcontext;
	FACEEDGESSTATE *state;
	Datum result;
	LWT_ELEMID id;

	if (SRF_IS_FIRSTCALL())
	{
		LWT_ELEMID *elems = NULL;
		int nelems = 0;

		POSTGIS_DEBUG(1, "TopoGeo_AddLinestring first call");
		funcctx = SRF_FIRSTCALL_INIT();
		newcontext = funcctx->multi_call_memory_ctx;

		if (!topogeo_addlinestring_run(
			fcinfo, newcontext, NULL, topology_record, allow_snap_edges, allow_automatic, &elems, &nelems))
		{
			/* Yield a single SQL NULL through the SRF protocol so sibling
			 * target-list SRFs cannot re-enter this call and emit extra NULL rows. */
			oldcontext = MemoryContextSwitchTo(newcontext);
			state = lwalloc(sizeof(FACEEDGESSTATE));
			state->elems = NULL;
			state->nelems = 1;
			state->curr = 0;
			funcctx->user_fctx = state;
			MemoryContextSwitchTo(oldcontext);
		}
		else
		{
			oldcontext = MemoryContextSwitchTo(newcontext);
			state = lwalloc(sizeof(FACEEDGESSTATE));
			state->elems = elems;
			state->nelems = nelems;
			state->curr = 0;
			funcctx->user_fctx = state;
			MemoryContextSwitchTo(oldcontext);
		}
	}

	POSTGIS_DEBUG(1, "Per-call invocation");

	/* stuff done on every call of the function */
	funcctx = SRF_PERCALL_SETUP();

	/* get state */
	state = funcctx->user_fctx;

	if (state->curr == state->nelems)
	{
		POSTGIS_DEBUG(1, "We're done, cleaning up all");

		if (state->elems)
			lwfree(state->elems);
		lwfree(state);
		SRF_RETURN_DONE(funcctx);
	}

	if (!state->elems)
	{
		state->curr++;
		SRF_RETURN_NEXT_NULL(funcctx);
	}

	id = state->elems[state->curr++];
	POSTGIS_DEBUGF(1, "TopoGeo_AddLinestring: cur:%d, val:%" LWTFMT_ELEMID, state->curr - 1, id);

	result = Int64GetDatum(id);

	SRF_RETURN_NEXT(funcctx, result);
}

/*  TopoGeo_AddLinestring(atopology, line, tolerance, max_edges, snap_edges) */
Datum TopoGeo_AddLinestring(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeo_AddLinestring);
Datum
TopoGeo_AddLinestring(PG_FUNCTION_ARGS)
{ return TopoGeo_AddLinestring_common(fcinfo, false, true, false); }

Datum TopoGeo_AddLinestringTopology(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeo_AddLinestringTopology);
Datum
TopoGeo_AddLinestringTopology(PG_FUNCTION_ARGS)
{ return TopoGeo_AddLinestring_common(fcinfo, true, true, false); }

Datum _TopoGeo_AddLineString(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(_TopoGeo_AddLineString);
Datum
_TopoGeo_AddLineString(PG_FUNCTION_ARGS)
{ return TopoGeo_AddLinestring_common(fcinfo, false, false, true); }

/*  TopoGeo_AddLineStringDetails(atopology, line, tolerance, max_edges, snap_edges) */
static Datum
TopoGeo_AddLineStringDetails_common(PG_FUNCTION_ARGS, bool topology_record, bool allow_snap_edges)
{
	FuncCallContext *funcctx;
	MemoryContext oldcontext, newcontext;
	TOPOGEO_LINESTRING_DETAILS_STATE *state;
	HeapTuple tuple;
	Datum values[4];
	bool isnull[4] = {false, false, false, false};

	if (SRF_IS_FIRSTCALL())
	{
		TOPOGEO_SPLIT_TRACKER *tracker;
		LWT_ELEMID *elems = NULL;
		int nelems = 0;
		bool ok;

		funcctx = SRF_FIRSTCALL_INIT();
		newcontext = funcctx->multi_call_memory_ctx;
		tracker = MemoryContextAllocZero(newcontext, sizeof(*tracker));

		oldcontext = MemoryContextSwitchTo(newcontext);
		if (get_call_result_type(fcinfo, NULL, &funcctx->tuple_desc) != TYPEFUNC_COMPOSITE)
		{
			MemoryContextSwitchTo(oldcontext);
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("function returning record called in context that cannot accept type record")));
		}
		funcctx->tuple_desc = BlessTupleDesc(funcctx->tuple_desc);
		MemoryContextSwitchTo(oldcontext);

		ok = topogeo_addlinestring_run(
		    fcinfo, newcontext, tracker, topology_record, allow_snap_edges, false, &elems, &nelems);

		oldcontext = MemoryContextSwitchTo(newcontext);
		state = palloc0(sizeof(TOPOGEO_LINESTRING_DETAILS_STATE));
		if (ok && (nelems > 0 || tracker->nsplits > 0))
		{
			state->elems = elems;
			state->nelems = nelems;
			state->splits = tracker->splits;
			state->nsplits = tracker->nsplits;
			state->input_label = cstring_to_text("input");
			state->split_label = cstring_to_text("split");
		}
		else
		{
			split_tracker_destroy(tracker);
			if (nelems > 0 && elems)
				lwfree(elems);
		}

		funcctx->user_fctx = state;
		MemoryContextSwitchTo(oldcontext);
	}

	funcctx = SRF_PERCALL_SETUP();
	state = funcctx->user_fctx;

	if (state->elem_idx < state->nelems)
	{
		LWT_ELEMID sid = state->elems[state->elem_idx++];
		values[0] = PointerGetDatum(state->input_label);
		isnull[1] = true;
		values[2] = Int64GetDatum(sid < 0 ? -sid : sid);
		values[3] = Int64GetDatum(sid);
		tuple = heap_form_tuple(funcctx->tuple_desc, values, isnull);
		SRF_RETURN_NEXT(funcctx, HeapTupleGetDatum(tuple));
	}

	while (state->split_idx < state->nsplits && state->piece_idx >= state->splits[state->split_idx].npieces)
	{
		state->split_idx++;
		state->piece_idx = 0;
	}

	if (state->split_idx < state->nsplits)
	{
		const LWT_EDGE_SPLIT_DETAIL *entry = &state->splits[state->split_idx];
		values[0] = PointerGetDatum(state->split_label);
		values[1] = Int64GetDatum(entry->old_edge);
		values[2] = Int64GetDatum(entry->pieces[state->piece_idx++]);
		isnull[3] = true;
		tuple = heap_form_tuple(funcctx->tuple_desc, values, isnull);
		SRF_RETURN_NEXT(funcctx, HeapTupleGetDatum(tuple));
	}

	if (state->splits)
		_lwt_FreeEdgeSplitDetails(state->splits, state->nsplits);
	if (state->input_label)
		pfree(state->input_label);
	if (state->split_label)
		pfree(state->split_label);
	if (state->nelems > 0)
		lwfree(state->elems);
	pfree(state);
	SRF_RETURN_DONE(funcctx);
}

Datum TopoGeo_AddLineStringDetails(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeo_AddLineStringDetails);
Datum
TopoGeo_AddLineStringDetails(PG_FUNCTION_ARGS)
{ return TopoGeo_AddLineStringDetails_common(fcinfo, false, false); }

Datum TopoGeo_AddLineStringDetailsTopology(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeo_AddLineStringDetailsTopology);
Datum
TopoGeo_AddLineStringDetailsTopology(PG_FUNCTION_ARGS)
{ return TopoGeo_AddLineStringDetails_common(fcinfo, true, true); }

/*  _TopoGeo_AddLinestringNoFace(atopology, point, tolerance) */
Datum TopoGeo_AddLinestringNoFace(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeo_AddLinestringNoFace);
Datum
TopoGeo_AddLinestringNoFace(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	double tol;
	int nelems;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWLINE *ln;
	LWT_TOPOLOGY *topo;

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	geom = PG_GETARG_GSERIALIZED_P(1);
	lwgeom = lwgeom_from_gserialized(geom);
	/* TODO: allow multilines too */
	ln = lwgeom_as_lwline(lwgeom);
	if (!ln)
	{
		{
			char buf[32];
			_lwtype_upper_name(lwgeom_get_type(lwgeom), buf, 32);
			lwgeom_free(lwgeom);
			PG_FREE_IF_COPY(geom, 1);
			lwpgerror(
			    "Invalid geometry type (%s) passed to "
			    "TopoGeo_AddLinestringNoFace, expected LINESTRING",
			    buf);
			PG_RETURN_NULL();
		}
	}

	tol = PG_GETARG_FLOAT8(2);
	if (tol < 0 && tol != -1)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 1);
		lwpgerror("Tolerance must be -1 or >=0 ");
		PG_RETURN_NULL();
	}

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = load_topology_for_geom_write(toponame, geom, lwgeom, 0);
	if (!topo)
		PG_RETURN_NULL();

	POSTGIS_DEBUG(1, "Calling lwt_AddLineNoFace");
	/* return discarded as we assume lwerror would raise an exception earlier
	 * in case of error
	 */
	lwt_AddLineNoFace(topo, ln, tol, &nelems);
	POSTGIS_DEBUG(1, "lwt_AddLineNoFace returned");
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 1);
	lwt_FreeTopology(topo);
	POSTGIS_DEBUG(1, "TopoGeo_AddLinestringNoFace calling SPI_finish");

	SPI_finish();

	PG_RETURN_VOID();
}

static Datum
TopoGeo_AddPolygon_impl(FunctionCallInfo fcinfo, bool topology_record)
{
	double tol;
	LWT_ELEMID *elems;
	int nelems;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWPOLY *pol;
	LWT_TOPOLOGY *topo;
	FuncCallContext *funcctx;
	MemoryContext oldcontext, newcontext;
	FACEEDGESSTATE *state;
	Datum result;
	LWT_ELEMID id;

	if (SRF_IS_FIRSTCALL())
	{
		bool automatic;
		bool primitives_read_only;

		POSTGIS_DEBUG(1, "TopoGeo_AddPolygon first call");
		funcctx = SRF_FIRSTCALL_INIT();
		newcontext = funcctx->multi_call_memory_ctx;

		if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2))
		{
			lwpgerror("SQL/MM Spatial exception - null argument");
			PG_RETURN_NULL();
		}

		geom = PG_GETARG_GSERIALIZED_P(1);
		lwgeom = lwgeom_from_gserialized(geom);
		pol = lwgeom_as_lwpoly(lwgeom);
		if (!pol)
		{
			{
				char buf[32];
				_lwtype_upper_name(lwgeom_get_type(lwgeom), buf, 32);
				lwgeom_free(lwgeom);
				PG_FREE_IF_COPY(geom, 1);
				lwpgerror(
				    "Invalid geometry type (%s) passed to "
				    "TopoGeo_AddPolygon, expected POLYGON",
				    buf);
				PG_RETURN_NULL();
			}
		}

		tol = PG_GETARG_FLOAT8(2);
		if (tol < 0 && tol != -1)
		{
			lwgeom_free(lwgeom);
			PG_FREE_IF_COPY(geom, 1);
			lwpgerror("Tolerance must be -1 or >=0 ");
			PG_RETURN_NULL();
		}

		if (SPI_OK_CONNECT != SPI_connect())
		{
			lwgeom_free(lwgeom);
			PG_FREE_IF_COPY(geom, 1);
			lwpgerror("Could not connect to SPI");
			PG_RETURN_NULL();
		}

		primitives_read_only = (PG_NARGS() > 4 && !PG_GETARG_BOOL(4));
		topo = primitives_read_only
			   ? load_topology_arg_for_geom(fcinfo, topology_record, geom, lwgeom, 1)
			   : load_topology_arg_for_geom_write(fcinfo, topology_record, geom, lwgeom, 1);
		if (!topo)
			PG_RETURN_NULL();
		oldcontext = MemoryContextSwitchTo(newcontext);

		topo->be_topo->primitives_read_only = primitives_read_only;

		POSTGIS_DEBUG(1, "Calling lwt_AddPolygon");
		automatic = tol == -1 || (PG_NARGS() > 3 && !PG_ARGISNULL(3) && PG_GETARG_BOOL(3));
		elems = lwt_AddPolygonWithSnap(topo, pol, tol, &nelems, automatic);
		POSTGIS_DEBUG(1, "lwt_AddPolygon returned");
		if (topo->be_topo->primitives_read_only && nelems == 0 && !lwpoly_is_empty(pol))
			topology_primitives_required();
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 1);
		lwt_FreeTopology(topo);

		if (nelems < 0)
		{
			/* should never reach this point, as lwerror would raise an exception */
			SPI_finish();
			PG_RETURN_NULL();
		}

		state = lwalloc(sizeof(FACEEDGESSTATE));
		state->elems = elems;
		state->nelems = nelems;
		state->curr = 0;
		funcctx->user_fctx = state;

		POSTGIS_DEBUG(1, "TopoGeo_AddPolygon calling SPI_finish");

		MemoryContextSwitchTo(oldcontext);

		SPI_finish();
	}

	POSTGIS_DEBUG(1, "Per-call invocation");

	/* stuff done on every call of the function */
	funcctx = SRF_PERCALL_SETUP();

	/* get state */
	state = funcctx->user_fctx;

	if (state->curr == state->nelems)
	{
		POSTGIS_DEBUG(1, "We're done, cleaning up all");
		if (state->nelems)
			lwfree(state->elems);
		lwfree(state);
		SRF_RETURN_DONE(funcctx);
	}

	id = state->elems[state->curr++];
	POSTGIS_DEBUGF(1, "TopoGeo_AddPolygon: cur:%d, val:%" LWTFMT_ELEMID, state->curr - 1, id);

	result = Int64GetDatum((int64)id);

	SRF_RETURN_NEXT(funcctx, result);
}

/*  TopoGeo_AddPolygon(atopology, poly, tolerance) */
Datum TopoGeo_AddPolygon(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeo_AddPolygon);
Datum
TopoGeo_AddPolygon(PG_FUNCTION_ARGS)
{ return TopoGeo_AddPolygon_impl(fcinfo, false); }

Datum TopoGeo_AddPolygonTopology(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeo_AddPolygonTopology);
Datum
TopoGeo_AddPolygonTopology(PG_FUNCTION_ARGS)
{ return TopoGeo_AddPolygon_impl(fcinfo, true); }

/*  GetRingEdges(atopology, anedge, maxedges default null) */
Datum GetRingEdges(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(GetRingEdges);
Datum
GetRingEdges(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	LWT_ELEMID edge_id;
	int maxedges = 0;
	uint64_t nelems;
	LWT_ELEMID *elems;
	LWT_BE_TOPOLOGY *topo;
	FuncCallContext *funcctx;
	MemoryContext oldcontext, newcontext;
	FACEEDGESSTATE *state;
	Datum result;
	HeapTuple tuple;
	Datum ret[2];
	bool isnull[2] = {0, 0}; /* needed to say neither value is null */

	if (SRF_IS_FIRSTCALL())
	{
		POSTGIS_DEBUG(1, "GetRingEdges first call");
		funcctx = SRF_FIRSTCALL_INIT();
		newcontext = funcctx->multi_call_memory_ctx;

		if (PG_ARGISNULL(0))
		{
			lwpgerror("GetRingEdges: topology name cannot be null");
			PG_RETURN_NULL();
		}
		toponame_text = PG_GETARG_TEXT_P(0);
		toponame = text_to_cstring(toponame_text);
		PG_FREE_IF_COPY(toponame_text, 0);

		if (PG_ARGISNULL(1))
		{
			lwpgerror("GetRingEdges: edge id cannot be null");
			PG_RETURN_NULL();
		}
		edge_id = PG_GETARG_INT64(1);

		if (!PG_ARGISNULL(2))
		{
			maxedges = PG_GETARG_INT32(2);
		}

		if (SPI_OK_CONNECT != SPI_connect())
		{
			lwpgerror("Could not connect to SPI");
			PG_RETURN_NULL();
		}

		{
			int pre = be_data.topoLoadFailMessageFlavor;
			be_data.topoLoadFailMessageFlavor = 1;
			topo = cb_loadTopologyByName(&be_data, toponame);
			be_data.topoLoadFailMessageFlavor = pre;
		}
		oldcontext = MemoryContextSwitchTo(newcontext);
		pfree(toponame);
		if (!topo)
		{
			SPI_finish();
			lwpgerror("%s", cb_lastErrorMessage(&be_data));
			PG_RETURN_NULL();
		}

		POSTGIS_DEBUG(1, "Calling cb_getRingEdges");
		elems = cb_getRingEdges(topo, edge_id, &nelems, maxedges);
		POSTGIS_DEBUG(1, "cb_getRingEdges returned");
		cb_freeTopology(topo);

		if (!elems)
		{
			SPI_finish();
			lwpgerror("%s", cb_lastErrorMessage(&be_data));
			PG_RETURN_NULL();
		}

		state = lwalloc(sizeof(FACEEDGESSTATE));
		state->elems = elems;
		state->nelems = nelems;
		state->curr = 0;
		funcctx->user_fctx = state;

		POSTGIS_DEBUG(1, "GetRingEdges calling SPI_finish");

		/*
		 * Get tuple description for return type
		 */
		if (get_call_result_type(fcinfo, 0, &funcctx->tuple_desc) != TYPEFUNC_COMPOSITE)
		{
			SPI_finish();
			ereport(ERROR,
				(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				 errmsg("set-valued function called in context that cannot accept a set")));
		}
		BlessTupleDesc(funcctx->tuple_desc);

		MemoryContextSwitchTo(oldcontext);

		SPI_finish();
	}

	POSTGIS_DEBUG(1, "Per-call invocation");

	/* stuff done on every call of the function */
	funcctx = SRF_PERCALL_SETUP();

	/* get state */
	state = funcctx->user_fctx;

	if (state->curr == state->nelems)
	{
		POSTGIS_DEBUG(1, "We're done, cleaning up all");
		if (state->nelems)
			lwfree(state->elems);
		lwfree(state);
		SRF_RETURN_DONE(funcctx);
	}

	edge_id = state->elems[state->curr++];
	POSTGIS_DEBUGF(1, "GetRingEdges: cur:%d, val:%" LWTFMT_ELEMID, state->curr - 1, edge_id);

	ret[0] = Int32GetDatum(state->curr);
	ret[1] = Int64GetDatum(edge_id);
	tuple = heap_form_tuple(funcctx->tuple_desc, ret, isnull);
	result = HeapTupleGetDatum(tuple);

	SRF_RETURN_NEXT(funcctx, result);
}

/* GetFaceContainingPoint(atopology, point) */
Datum GetFaceContainingPoint(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(GetFaceContainingPoint);
static Datum
GetFaceContainingPoint_impl(FunctionCallInfo fcinfo, bool topology_record)
{
	LWT_ELEMID face_id;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWPOINT *pt;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
	{
		/* should only happen when the SQL function is not declared STRICT */
		PG_RETURN_NULL();
	}

	geom = PG_GETARG_GSERIALIZED_P(1);
	lwgeom = lwgeom_from_gserialized(geom);
	pt = lwgeom_as_lwpoint(lwgeom);
	if (!pt)
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 1);
		lwpgerror("Second argument must be a point geometry");
		PG_RETURN_NULL();
	}

	if (lwpoint_is_empty(pt))
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 1);
		lwpgerror("Second argument needs be a non-empty point");
		PG_RETURN_NULL();
	}

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = load_read_topology_arg(fcinfo, topology_record, 2, be_data.topoLoadFailMessageFlavor);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_GetFaceContainingPoint");
	face_id = lwt_GetFaceContainingPoint(topo, pt);
	POSTGIS_DEBUG(1, "lwt_GetFaceContainingPoint returned");
	lwgeom_free(lwgeom);
	PG_FREE_IF_COPY(geom, 1);
	lwt_FreeTopology(topo);

	if (face_id == -1)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	SPI_finish();
	PG_RETURN_INT64(face_id);
}

Datum
GetFaceContainingPoint(PG_FUNCTION_ARGS)
{ return GetFaceContainingPoint_impl(fcinfo, false); }

Datum GetFaceContainingPointByRecord(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(GetFaceContainingPointByRecord);
Datum
GetFaceContainingPointByRecord(PG_FUNCTION_ARGS)
{ return GetFaceContainingPoint_impl(fcinfo, true); }

Datum RegisterMissingFaces(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(RegisterMissingFaces);

/**
 * Register all missing faces in the named topology.
 */
Datum
RegisterMissingFaces(PG_FUNCTION_ARGS)
{
	text *toponame_text;
	char *toponame;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0))
	{
		PG_RETURN_NULL();
	}

	toponame_text = PG_GETARG_TEXT_P(0);
	toponame = text_to_cstring(toponame_text);
	PG_FREE_IF_COPY(toponame_text, 0);

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	{
		int pre = be_data.topoLoadFailMessageFlavor;
		be_data.topoLoadFailMessageFlavor = 1;
		topo = lwt_LoadTopologyForWrite(be_iface, toponame);
		be_data.topoLoadFailMessageFlavor = pre;
	}
	pfree(toponame);
	if (!topo)
	{
		/* should never reach this point, as lwerror would raise an exception */
		SPI_finish();
		PG_RETURN_NULL();
	}

	POSTGIS_DEBUG(1, "Calling lwt_Polygonize");
	lwt_Polygonize(topo);
	POSTGIS_DEBUG(1, "lwt_Polygonize returned");
	lwt_FreeTopology(topo);

	SPI_finish();

	PG_RETURN_NULL();
}

static Datum
TopoGeo_LoadGeometry_impl(FunctionCallInfo fcinfo, bool topology_record)
{
	double tol;
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	LWT_TOPOLOGY *topo;

	if (PG_ARGISNULL(0) || PG_ARGISNULL(1) || PG_ARGISNULL(2))
	{
		lwpgerror("SQL/MM Spatial exception - null argument");
		PG_RETURN_NULL();
	}

	geom = PG_GETARG_GSERIALIZED_P(1);

	tol = PG_GETARG_FLOAT8(2);
	if (tol < 0 && tol != -1)
	{
		PG_FREE_IF_COPY(geom, 1);
		lwpgerror("Tolerance must be -1 or >=0 ");
		PG_RETURN_NULL();
	}

	if (SPI_OK_CONNECT != SPI_connect())
	{
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	topo = load_topology_arg_for_geom_write(fcinfo, topology_record, geom, NULL, 0);
	if (!topo)
		PG_RETURN_NULL();

	/* Nothing to do if the input is empty */
	if (gserialized_is_empty(geom) != LW_TRUE)
	{
		bool inserted_pivot = false;
		bool allow_batch = false;
		BatchPivotGuard *pivot_guard = NULL;
		lwgeom = lwgeom_from_gserialized(geom);

		/* Arm lazy pivot creation only when the caller holds the privileges
		 * needed for pivot face -1 and batch edge updates, and no caller-managed
		 * face -1 or unlabelled edges exist before the batch starts. Keeping
		 * the guard unarmed on fallback lets incremental loading split
		 * pre-existing unlabelled edges normally. */
		if (_lwt_CountLoadGeometryLinework(lwgeom, 2) >= 2 && _can_use_batch_pivot_face(topo->be_topo) &&
		    !_has_preexisting_pivot_or_unlabelled(topo->be_topo))
		{
			allow_batch = true;
			pivot_guard = palloc(sizeof(*pivot_guard));
			pivot_guard->previous_active = be_data.batch_pivot_active;
			pivot_guard->previous_inserted = be_data.batch_pivot_inserted;
			pivot_guard->previous_topo = be_data.batch_pivot_topo;
			pivot_guard->previous_owned_edges = be_data.batch_owned_edges;
			pivot_guard->previous_owned_ctx = be_data.batch_owned_ctx;
			topo_state_guard_push(&pivot_guard->base, CurrentMemoryContext, batch_pivot_restore);
			be_data.batch_pivot_active = true;
			be_data.batch_pivot_inserted = false;
			be_data.batch_pivot_topo = topo->be_topo;
			be_data.batch_owned_edges = NULL;
			be_data.batch_owned_ctx = CurrentMemoryContext;
		}

		POSTGIS_DEBUG(1, "Calling lwt_LoadGeometry");
		_lwt_LoadGeometryWithBatch(topo, lwgeom, tol, allow_batch);
		POSTGIS_DEBUG(1, "lwt_LoadGeometry returned");
		lwgeom_free(lwgeom);

		if (pivot_guard)
		{
			LWT_ELEMID minus_one = -1;
			uint64_t n = 1;
			LWT_ISO_EDGE *foreign;

			inserted_pivot = be_data.batch_pivot_inserted;
			/* Re-check unlabelled edge ownership and unexpected pivot face -1
			 * after trailing points (and reused-only lines) so a trigger
			 * injecting either late in the call cannot exit with
			 * inserted_pivot=false undetected. */
			foreign = cb_getEdgeByFace(topo->be_topo, &minus_one, &n, LWT_COL_EDGE_EDGE_ID, NULL);
			if (foreign)
				pfree(foreign);
			if (n == UINT64_MAX)
			{
				char errmsg[MAXERRLEN];
				strlcpy(errmsg, be_data.lastErrorMsg, sizeof(errmsg));
				topo_state_guard_finish(&pivot_guard->base);
				PG_FREE_IF_COPY(geom, 1);
				lwt_FreeTopology(topo);
				SPI_finish();
				lwpgerror("%s", errmsg);
				PG_RETURN_NULL();
			}
			if (!inserted_pivot && _has_preexisting_pivot_or_unlabelled(topo->be_topo))
			{
				topo_state_guard_finish(&pivot_guard->base);
				PG_FREE_IF_COPY(geom, 1);
				lwt_FreeTopology(topo);
				SPI_finish();
				lwpgerror(
				    "Cannot use batch face resolution: face -1 or unlabelled edges appeared "
				    "after preflight");
				PG_RETURN_NULL();
			}
			topo_state_guard_finish(&pivot_guard->base);
		}

		if (inserted_pivot)
		{
			StringInfoData sql;
			int spi_result;
			initStringInfo(&sql);
			appendStringInfo(&sql, "DELETE FROM %s.face WHERE face_id = -1", topo->be_topo->quoted_name);
			spi_result = SPI_execute(sql.data, false, 0);
			pfree(sql.data);
			if (spi_result != SPI_OK_DELETE || SPI_processed != 1)
			{
				PG_FREE_IF_COPY(geom, 1);
				lwt_FreeTopology(topo);
				SPI_finish();
				lwpgerror("Failed removing temporary batch pivot face");
				PG_RETURN_NULL();
			}
		}
	}

	PG_FREE_IF_COPY(geom, 1);
	lwt_FreeTopology(topo);

	POSTGIS_DEBUG(1, "TopoGeo_LoadGeometry calling SPI_finish");

	SPI_finish();

	PG_RETURN_VOID();
}

/*  TopoGeo_LoadGeometry(atopology, geom, tolerance) */
Datum TopoGeo_LoadGeometry(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeo_LoadGeometry);
Datum
TopoGeo_LoadGeometry(PG_FUNCTION_ARGS)
{ return TopoGeo_LoadGeometry_impl(fcinfo, false); }

Datum TopoGeo_LoadGeometryTopology(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeo_LoadGeometryTopology);
Datum
TopoGeo_LoadGeometryTopology(PG_FUNCTION_ARGS)
{ return TopoGeo_LoadGeometry_impl(fcinfo, true); }

/* TopoSnap(topology_name, geom, snap_tolerance, removal_tolerance, recursive) */
Datum TopoSnap(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoSnap);
Datum
TopoSnap(PG_FUNCTION_ARGS)
{
	/* A writer's data_changed flag would give this STABLE function a new snapshot. */
	LWT_BE_DATA data = {.topoLoadFailMessageFlavor = 1};
	LWT_BE_IFACE iface = {.data = &data, .cb = &be_callbacks};
	double snap = PG_GETARG_FLOAT8(2);
	double removal = PG_GETARG_FLOAT8(3);
	MemoryContext caller = CurrentMemoryContext;
	MemoryContext spicontext;
	LWT_TOPOLOGY *topo;
	GSERIALIZED *geom;
	LWGEOM *input, *snapped;
	char *name;

	if (!_lwt_IsValidTopoSnapTolerance(snap) || !_lwt_IsValidTopoSnapTolerance(removal))
		lwpgerror("Tolerance must be -1 or >=0");

	geom = PG_GETARG_GSERIALIZED_P(1);
	if (SPI_connect() != SPI_OK_CONNECT)
		lwpgerror("Could not connect to SPI");

	name = TextDatumGetCString(PG_GETARG_DATUM(0));
	topo = lwt_LoadTopology(&iface, name);
	pfree(name);
	if (!load_topology_for_geom_check(topo, geom, NULL))
	{
		PG_FREE_IF_COPY(geom, 1);
		PG_RETURN_NULL();
	}
	if (gserialized_is_empty(geom))
	{
		lwt_FreeTopology(topo);
		SPI_finish();
		PG_RETURN_POINTER(geom);
	}

	input = lwgeom_from_gserialized(geom);
	snapped = lwt_TopoSnap(topo, input, snap, removal, PG_GETARG_BOOL(4));
	lwgeom_free(input);
	PG_FREE_IF_COPY(geom, 1);
	lwt_FreeTopology(topo);
	if (!snapped)
	{
		SPI_finish();
		CHECK_FOR_INTERRUPTS();
		PG_RETURN_NULL();
	}

	spicontext = MemoryContextSwitchTo(caller);
	geom = geometry_serialize(snapped);
	MemoryContextSwitchTo(spicontext);
	lwgeom_free(snapped);
	SPI_finish();
	PG_RETURN_POINTER(geom);
}

/*  TopoRingIsCCW(areal geometry) */
Datum TopoRingIsCCW(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoRingIsCCW);
Datum
TopoRingIsCCW(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom;
	LWGEOM *lwgeom;
	int isCCW;
	const POINTARRAY *pa;

	geom = PG_GETARG_GSERIALIZED_P(0);
	lwgeom = lwgeom_from_gserialized(geom);

	if (lwgeom_is_empty(lwgeom))
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 0);
		PG_RETURN_BOOL(false);
	}

	if (lwgeom->type == POLYGONTYPE)
	{
		pa = ((const LWPOLY *)lwgeom)->rings[0];
	}
	else if (lwgeom->type == LINETYPE)
	{
		pa = ((const LWLINE *)lwgeom)->points;
	}
	else
	{
		lwgeom_free(lwgeom);
		PG_FREE_IF_COPY(geom, 0);
		lwpgerror("Unsupported geometry type passed to TopoRingIsCCW");
		PG_RETURN_NULL();
	}

	isCCW = lwt_IsTopoRingCCW(pa);
	lwgeom_free(lwgeom);

	PG_FREE_IF_COPY(geom, 0);

	PG_RETURN_BOOL(isCCW);
}

/*  TopoEdgesHaveInteriorIntersection(line1 geometry, line2 geometry) */
Datum TopoEdgesHaveInteriorIntersection(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoEdgesHaveInteriorIntersection);
Datum
TopoEdgesHaveInteriorIntersection(PG_FUNCTION_ARGS)
{
	GSERIALIZED *geom1, *geom2;
	LWGEOM *lwgeom1, *lwgeom2;
	int ret;

	geom1 = PG_GETARG_GSERIALIZED_P(0);
	lwgeom1 = lwgeom_from_gserialized(geom1);

	geom2 = PG_GETARG_GSERIALIZED_P(1);
	lwgeom2 = lwgeom_from_gserialized(geom2);

	if (lwgeom_is_empty(lwgeom1) || lwgeom_is_empty(lwgeom2))
	{
		lwgeom_free(lwgeom1);
		lwgeom_free(lwgeom2);
		PG_FREE_IF_COPY(geom1, 0);
		PG_FREE_IF_COPY(geom2, 1);
		PG_RETURN_BOOL(false);
	}

	if (lwgeom1->type != LINETYPE || lwgeom2->type != LINETYPE)
	{
		lwgeom_free(lwgeom1);
		lwgeom_free(lwgeom2);
		PG_FREE_IF_COPY(geom1, 0);
		PG_FREE_IF_COPY(geom2, 1);
		lwpgerror("Unsupported geometry type passed to TopoEdgesHaveInteriorIntersection");
		PG_RETURN_NULL();
	}

	ret = lwt_LineHaveNonBoundary2DIntersection(lwgeom_as_lwline(lwgeom1), lwgeom_as_lwline(lwgeom2));
	lwgeom_free(lwgeom1);
	lwgeom_free(lwgeom2);

	PG_FREE_IF_COPY(geom1, 0);
	PG_FREE_IF_COPY(geom2, 1);

	PG_RETURN_BOOL(ret);
}

/*
 * Extract the node endpoint and first distinct finite 2D vertex of an edge end
 * from its edge LINESTRING geometry Datum. Matches _lwt_FirstDistinctVertex2D.
 * Positive id uses the outgoing end (start -> forward), negative id uses the
 * incoming end (end -> backward). Returns 1 if a valid 2D direction was found,
 * 0 for NULL/empty/degenerate/non-finite cases.
 */
static int
topo_edge_end_extract(Datum geom_datum, int64 id, POINT2D *e, POINT2D *f, const char *fnname)
{
	GSERIALIZED *g = (GSERIALIZED *)PG_DETOAST_DATUM(geom_datum);
	int found = 0;

	if (gserialized_get_type(g) != LINETYPE)
	{
		if ((Pointer)g != DatumGetPointer(geom_datum))
			pfree(g);
		lwpgerror("%s needs LINESTRING geometries", fnname);
		return 0;
	}

	if (!gserialized_is_empty(g) && id != 0)
	{
		LWGEOM *lg = lwgeom_from_gserialized(g);
		const POINTARRAY *pa = lwgeom_as_lwline(lg)->points;
		if (pa && pa->npoints >= 2)
		{
			int64 start = id > 0 ? 0 : (int64)pa->npoints - 1;
			int64 step = id > 0 ? 1 : -1;
			int64 stop = id > 0 ? (int64)pa->npoints : -1;
			POINT2D p0;

			getPoint2d_p(pa, (uint32_t)start, &p0);
			if (isfinite(p0.x) && isfinite(p0.y))
			{
				for (int64 j = start + step; j != stop; j += step)
				{
					POINT2D pk;
					getPoint2d_p(pa, (uint32_t)j, &pk);
					if (pk.x == p0.x && pk.y == p0.y)
						continue;
					if (isfinite(pk.x) && isfinite(pk.y))
					{
						*e = p0;
						*f = pk;
						found = 1;
					}
					break;
				}
			}
		}
		lwgeom_free(lg);
	}

	if ((Pointer)g != DatumGetPointer(geom_datum))
		pfree(g);
	return found;
}

typedef struct {
	int64 id;
	int64 next;
	bool next_is_null;
	int dir; /* 0 if the edge end has no direction */
	POINT2D e;
	POINT2D f;
} TopoEdgeEndSortItem;

static int
topo_edge_end_sort_cmp(const void *va, const void *vb)
{
	const TopoEdgeEndSortItem *a = (const TopoEdgeEndSortItem *)va;
	const TopoEdgeEndSortItem *b = (const TopoEdgeEndSortItem *)vb;

	CHECK_FOR_INTERRUPTS();

	if (a->dir != b->dir)
		return b->dir - a->dir;
	if (a->dir)
	{
		int cmp = lwt_edgeEnd_compareDirections(&a->e, &a->f, &b->e, &b->f);
		if (cmp)
			return cmp;
	}
	return a->id < b->id ? -1 : a->id > b->id ? 1 : 0;
}

static Datum
repair_patch_array_next(ArrayIterator iterator)
{
	Datum value;
	bool isnull;

	if (!array_iterate(iterator, &value, &isnull) || isnull)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("_RepairPlanPatch arrays require non-null elements")));
	return value;
}

static LWGEOM *
repair_patch_input_geom(ArrayIterator iterator, uint8_t type)
{
	GSERIALIZED *geom = (GSERIALIZED *)PG_DETOAST_DATUM(repair_patch_array_next(iterator));

	if (gserialized_get_type(geom) != type)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("_RepairPlanPatch expected a %s", lwtype_name(type))));
	return lwgeom_from_gserialized(geom);
}

static char *
repair_patch_json(const LWT_REPAIR_PATCH *patch)
{
	StringInfo json = makeStringInfo();
	appendStringInfo(json,
			 "{\"status\":%d,\"id1\":%" PRId64 ",\"id2\":%" PRId64 ",\"node_map\":[",
			 patch->status,
			 patch->id1,
			 patch->id2);
	for (uint32_t i = 0; i < patch->nnode_map; i++)
	{
		const LWT_REPAIR_NODE *node = &patch->node_map[i];
		char *hex = lwgeom_to_hexwkb_buffer(lwpoint_as_lwgeom(node->geom), WKB_EXTENDED | WKB_NDR);
		appendStringInfo(json,
				 "%s{\"old_node\":%" PRId64 ",\"new_node\":%" PRId64 ",\"geom\":\"%s\"}",
				 i ? "," : "",
				 node->old_node,
				 node->new_node,
				 hex);
		lwfree(hex);
	}
	appendStringInfoString(json, "],\"edges\":[");
	for (uint32_t i = 0; i < patch->nedges; i++)
	{
		const LWT_ISO_EDGE *edge = &patch->edges[i];
		char *hex = lwgeom_to_hexwkb_buffer(lwline_as_lwgeom(edge->geom), WKB_EXTENDED | WKB_NDR);
		appendStringInfo(json,
				 "%s{\"edge_id\":%" PRId64 ",\"start_node\":%" PRId64 ",\"end_node\":%" PRId64
				 ",\"geom\":\"%s\"}",
				 i ? "," : "",
				 edge->edge_id,
				 edge->start_node,
				 edge->end_node,
				 hex);
		lwfree(hex);
	}
	appendStringInfoString(json, "],\"edge_map\":[");
	for (uint32_t i = 0; i < patch->nedge_map; i++)
	{
		const LWT_REPAIR_EDGE *map = &patch->edge_map[i];
		char start[DOUBLE_SHORTEST_DECIMAL_LEN], end[DOUBLE_SHORTEST_DECIMAL_LEN],
		    displacement[DOUBLE_SHORTEST_DECIMAL_LEN];

		/* Preserve round trips regardless of extra_float_digits. */
		double_to_shortest_decimal_buf(map->source_start, start);
		double_to_shortest_decimal_buf(map->source_end, end);
		double_to_shortest_decimal_buf(map->displacement, displacement);
		appendStringInfo(json,
				 "%s{\"old_edge\":%" PRId64 ",\"new_edge_slot\":%" PRId64
				 ",\"ordinal\":%u,\"direction\":%d,"
				 "\"source_start\":%s,\"source_end\":%s,\"displacement\":%s}",
				 i ? "," : "",
				 map->old_edge,
				 map->new_edge_slot,
				 map->ordinal,
				 map->direction,
				 start,
				 end,
				 displacement);
	}
	appendStringInfoString(json, "]}");
	return json->data;
}

static Datum
repair_patch_finish(LWT_REPAIR_PATCH *patch, MemoryContext caller, MemoryContext scratch)
{
	char *json = repair_patch_json(patch);
	Datum result;

	_lwt_FreeRepairPatch(patch);
	MemoryContextSwitchTo(caller);
	result = DirectFunctionCall1(jsonb_in, CStringGetDatum(json));
	MemoryContextDelete(scratch);
	return result;
}

/* Plan a complete geometric replacement using only the supplied arrays. */
Datum RepairPlanPatch(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(RepairPlanPatch);
Datum
RepairPlanPatch(PG_FUNCTION_ARGS)
{
	enum
	{
		NODE_ID,
		NODE_GEOM,
		NODE_REFERENCED,
		EDGE_ID,
		EDGE_START,
		EDGE_END,
		EDGE_GEOM,
		EDGE_FIXED,
		NUM_ARRAYS
	};
	ArrayIterator arrays[NUM_ARRAYS];
	uint32_t nnodes = 0, nedges = 0;
	LWT_ISO_NODE *nodes;
	LWT_ISO_EDGE *edges;
	bool *referenced, *fixed;
	double tolerance;
	LWT_REPAIR_INPUT input;
	LWT_REPAIR_PATCH patch;

	/* Keep detoasted inputs alive while their coordinates are borrowed. */
	MemoryContext scratch =
	    AllocSetContextCreate(CurrentMemoryContext, "topology repair patch", ALLOCSET_DEFAULT_SIZES);
	MemoryContext caller = MemoryContextSwitchTo(scratch);
	for (uint32_t i = 0; i < NUM_ARRAYS; i++)
	{
		ArrayType *array = PG_GETARG_ARRAYTYPE_P(i);
		uint32_t count = ArrayGetNItems(ARR_NDIM(array), ARR_DIMS(array));
		if (i == NODE_ID)
			nnodes = count;
		if (i == EDGE_ID)
			nedges = count;
		if (ARR_NDIM(array) > 1 || (i < EDGE_ID && count != nnodes) || (i >= EDGE_ID && count != nedges))
			ereport(
			    ERROR,
			    (errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			     errmsg(
				 "_RepairPlanPatch needs one-dimensional arrays of matching lengths for each primitive type")));
		if (count > LWT_REPAIR_DEFAULT_MAX_ELEMENTS)
		{
			patch = (LWT_REPAIR_PATCH){.status = LWT_REPAIR_LIMIT};
			return repair_patch_finish(&patch, caller, scratch);
		}
		arrays[i] = array_create_iterator(array, 0, NULL);
	}

	/* Counts are capped above, so these products cannot overflow. */
	nodes = palloc0(sizeof(*nodes) * nnodes);
	edges = palloc0(sizeof(*edges) * nedges);
	referenced = palloc(sizeof(*referenced) * nnodes);
	fixed = palloc(sizeof(*fixed) * nedges);
	for (uint32_t i = 0; i < nnodes; i++)
	{
		CHECK_FOR_INTERRUPTS();
		nodes[i].node_id = DatumGetInt64(repair_patch_array_next(arrays[NODE_ID]));
		nodes[i].geom = lwgeom_as_lwpoint(repair_patch_input_geom(arrays[NODE_GEOM], POINTTYPE));
		referenced[i] = DatumGetBool(repair_patch_array_next(arrays[NODE_REFERENCED]));
	}
	for (uint32_t i = 0; i < nedges; i++)
	{
		CHECK_FOR_INTERRUPTS();
		edges[i].edge_id = DatumGetInt64(repair_patch_array_next(arrays[EDGE_ID]));
		edges[i].start_node = DatumGetInt64(repair_patch_array_next(arrays[EDGE_START]));
		edges[i].end_node = DatumGetInt64(repair_patch_array_next(arrays[EDGE_END]));
		edges[i].geom = lwgeom_as_lwline(repair_patch_input_geom(arrays[EDGE_GEOM], LINETYPE));
		fixed[i] = DatumGetBool(repair_patch_array_next(arrays[EDGE_FIXED]));
	}

	tolerance = PG_GETARG_FLOAT8(9);
	input = (LWT_REPAIR_INPUT){.nodes = nodes,
				   .nnodes = nnodes,
				   .edges = edges,
				   .nedges = nedges,
				   .fixed = fixed,
				   .referenced = referenced,
				   .hasz = PG_GETARG_BOOL(8),
				   .snap_close = tolerance > 0};
	_lwt_PlanRepairPatch(&input, tolerance, NULL, &patch);
	return repair_patch_finish(&patch, caller, scratch);
}

/*
 * _SortEdgeEnds(ids bigint[], geoms geometry[])
 *
 * Return the signed ids of the edge ends incident to a node sorted
 * clockwise from north, the way liblwgeom links them: by the exact
 * direction of each edge end's first segment with distinct XY, then by
 * signed id. Edge ends without a direction (NULL, empty, non-finite, or
 * collapsed 2D edges) come last, like NULL azimuths used to.
 */
Datum _SortEdgeEnds(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(_SortEdgeEnds);
Datum
_SortEdgeEnds(PG_FUNCTION_ARGS)
{
	ArrayType *aids = PG_GETARG_ARRAYTYPE_P(0);
	ArrayType *ageoms = PG_GETARG_ARRAYTYPE_P(1);
	Datum *ids, *geoms;
	bool *id_nulls, *geom_nulls;
	int nids, ngeoms;
	int16 typlen;
	bool typbyval;
	char typalign;
	TopoEdgeEndSortItem *items;
	ArrayType *result;

	deconstruct_array(aids, INT8OID, 8, FLOAT8PASSBYVAL, 'd', &ids, &id_nulls, &nids);
	get_typlenbyvalalign(ARR_ELEMTYPE(ageoms), &typlen, &typbyval, &typalign);
	deconstruct_array(ageoms, ARR_ELEMTYPE(ageoms), typlen, typbyval, typalign, &geoms, &geom_nulls, &ngeoms);

	if (ngeoms != nids)
	{
		pfree(ids);
		pfree(id_nulls);
		pfree(geoms);
		pfree(geom_nulls);
		PG_FREE_IF_COPY(aids, 0);
		PG_FREE_IF_COPY(ageoms, 1);
		lwpgerror("_SortEdgeEnds needs one geometry per edge end");
		PG_RETURN_NULL();
	}

	items = palloc(sizeof(TopoEdgeEndSortItem) * (nids ? nids : 1));
	for (int i = 0; i < nids; ++i)
	{
		CHECK_FOR_INTERRUPTS();
		if (id_nulls[i])
		{
			pfree(items);
			pfree(ids);
			pfree(id_nulls);
			pfree(geoms);
			pfree(geom_nulls);
			PG_FREE_IF_COPY(aids, 0);
			PG_FREE_IF_COPY(ageoms, 1);
			lwpgerror("_SortEdgeEnds got a NULL id");
			PG_RETURN_NULL();
		}
		items[i].id = DatumGetInt64(ids[i]);
		items[i].next = 0;
		items[i].next_is_null = true;
		items[i].dir =
		    geom_nulls[i]
			? 0
			: topo_edge_end_extract(geoms[i], items[i].id, &items[i].e, &items[i].f, "_SortEdgeEnds");
	}

	if (nids > 1)
		pg_qsort(items, nids, sizeof(TopoEdgeEndSortItem), topo_edge_end_sort_cmp);

	for (int i = 0; i < nids; ++i)
		ids[i] = Int64GetDatum(items[i].id);

	result = construct_array(ids, nids, INT8OID, 8, FLOAT8PASSBYVAL, 'd');

	pfree(items);
	pfree(ids);
	pfree(id_nulls);
	pfree(geoms);
	pfree(geom_nulls);
	PG_FREE_IF_COPY(aids, 0);
	PG_FREE_IF_COPY(ageoms, 1);

	PG_RETURN_ARRAYTYPE_P(result);
}

/*
 * _EdgeEndAzimuth(id bigint, geom geometry)
 *
 * Return the clockwise-from-north azimuth (in radians) of the edge end's first
 * distinct finite 2D segment, or NULL for empty/degenerate/non-finite cases.
 */
Datum _EdgeEndAzimuth(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(_EdgeEndAzimuth);
Datum
_EdgeEndAzimuth(PG_FUNCTION_ARGS)
{
	int64 id = PG_GETARG_INT64(0);
	POINT2D e, f;
	double az;

	if (!topo_edge_end_extract(PG_GETARG_DATUM(1), id, &e, &f, "_EdgeEndAzimuth"))
		PG_RETURN_NULL();

	if (!isfinite(f.x - e.x) || !isfinite(f.y - e.y))
	{
		POINT2D a = {0.0, 0.0};
		POINT2D b = {0.5 * f.x - 0.5 * e.x, 0.5 * f.y - 0.5 * e.y};
		if (!azimuth_pt_pt(&a, &b, &az))
			PG_RETURN_NULL();
	}
	else if (!azimuth_pt_pt(&e, &f, &az))
	{
		PG_RETURN_NULL();
	}

	PG_RETURN_FLOAT8(az);
}

/*
 * _CheckNodeEdgeLinking(ids bigint[], nexts bigint[], geoms geometry[])
 *
 * Check edge-end linking around a single node in exact clockwise order from
 * north. Uses a zero-geometry fast path when degree is 1 or 2 and nexts form
 * a valid cycle. Returns NULL if all links are valid, or bigint[] pairs
 * [bad_signed_edge_id, expected_signed_edge_id, ...] in clockwise order.
 */
Datum _CheckNodeEdgeLinking(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(_CheckNodeEdgeLinking);
static ArrayType *
check_node_edge_linking_work(const Datum *ids, const Datum *nexts, const bool *next_nulls, int nids, ArrayType *ageoms)
{
	int16 typlen;
	bool typbyval;
	char typalign;
	Datum *geoms = NULL;
	bool *geom_nulls = NULL;
	int ngeoms = 0;
	TopoEdgeEndSortItem *items;
	Datum *err_datums;
	int nerr = 0;
	ArrayType *result = NULL;

	if (nids == 0)
		return NULL;

	if (nids == 1)
	{
		int64 id0 = DatumGetInt64(ids[0]);
		if (!next_nulls[0] && DatumGetInt64(nexts[0]) != id0)
		{
			Datum err[2] = {ids[0], ids[0]};
			return construct_array(err, 2, INT8OID, 8, FLOAT8PASSBYVAL, 'd');
		}
		return NULL;
	}

	if (nids == 2)
	{
		int64 id0 = DatumGetInt64(ids[0]);
		int64 id1 = DatumGetInt64(ids[1]);
		if ((next_nulls[0] || DatumGetInt64(nexts[0]) == id1) &&
		    (next_nulls[1] || DatumGetInt64(nexts[1]) == id0))
			return NULL;
	}

	get_typlenbyvalalign(ARR_ELEMTYPE(ageoms), &typlen, &typbyval, &typalign);
	deconstruct_array(ageoms, ARR_ELEMTYPE(ageoms), typlen, typbyval, typalign, &geoms, &geom_nulls, &ngeoms);

	items = palloc(sizeof(TopoEdgeEndSortItem) * nids);
	for (int i = 0; i < nids; ++i)
	{
		CHECK_FOR_INTERRUPTS();
		items[i].id = DatumGetInt64(ids[i]);
		items[i].next_is_null = next_nulls[i];
		items[i].next = next_nulls[i] ? 0 : DatumGetInt64(nexts[i]);
		items[i].dir = geom_nulls[i]
				   ? 0
				   : topo_edge_end_extract(
					 geoms[i], items[i].id, &items[i].e, &items[i].f, "_CheckNodeEdgeLinking");
	}

	pg_qsort(items, nids, sizeof(TopoEdgeEndSortItem), topo_edge_end_sort_cmp);

	err_datums = palloc(sizeof(Datum) * 2 * nids);
	for (int i = 0; i < nids; ++i)
	{
		int64 next_id = items[(i + 1) % nids].id;
		if (!items[i].next_is_null && items[i].next != next_id)
		{
			err_datums[nerr++] = Int64GetDatum(items[i].id);
			err_datums[nerr++] = Int64GetDatum(next_id);
		}
	}

	if (nerr > 0)
		result = construct_array(err_datums, nerr, INT8OID, 8, FLOAT8PASSBYVAL, 'd');

	pfree(err_datums);
	pfree(items);
	pfree(geoms);
	pfree(geom_nulls);
	return result;
}

Datum
_CheckNodeEdgeLinking(PG_FUNCTION_ARGS)
{
	ArrayType *aids = PG_GETARG_ARRAYTYPE_P(0);
	ArrayType *anexts = PG_GETARG_ARRAYTYPE_P(1);
	ArrayType *ageoms = PG_GETARG_ARRAYTYPE_P(2);
	Datum *ids = NULL, *nexts = NULL;
	bool *id_nulls = NULL, *next_nulls = NULL;
	int nids = 0, nnexts = 0;
	int geom_items;
	ArrayType *result = NULL;

	deconstruct_array(aids, INT8OID, 8, FLOAT8PASSBYVAL, 'd', &ids, &id_nulls, &nids);
	deconstruct_array(anexts, INT8OID, 8, FLOAT8PASSBYVAL, 'd', &nexts, &next_nulls, &nnexts);
	geom_items = ArrayGetNItems(ARR_NDIM(ageoms), ARR_DIMS(ageoms));

	if (nnexts != nids || geom_items != nids)
	{
		pfree(ids);
		pfree(id_nulls);
		pfree(nexts);
		pfree(next_nulls);
		PG_FREE_IF_COPY(aids, 0);
		PG_FREE_IF_COPY(anexts, 1);
		PG_FREE_IF_COPY(ageoms, 2);
		lwpgerror("_CheckNodeEdgeLinking needs matching ids, nexts, and geometries");
	}

	for (int i = 0; i < nids; ++i)
	{
		if (id_nulls[i])
		{
			pfree(ids);
			pfree(id_nulls);
			pfree(nexts);
			pfree(next_nulls);
			PG_FREE_IF_COPY(aids, 0);
			PG_FREE_IF_COPY(anexts, 1);
			PG_FREE_IF_COPY(ageoms, 2);
			lwpgerror("_CheckNodeEdgeLinking got a NULL id");
		}
	}

	result = check_node_edge_linking_work(ids, nexts, next_nulls, nids, ageoms);

	pfree(ids);
	pfree(id_nulls);
	pfree(nexts);
	pfree(next_nulls);
	PG_FREE_IF_COPY(aids, 0);
	PG_FREE_IF_COPY(anexts, 1);
	PG_FREE_IF_COPY(ageoms, 2);

	if (result)
		PG_RETURN_ARRAYTYPE_P(result);
	PG_RETURN_NULL();
}

/* ----------------- ST_Extent(TopoGeometry) start here ----------------- */

/*
 * Per-(topology_id, layer_id) bucket of distinct topogeo_id values collected
 * during ST_Extent(TopoGeometry) aggregation.
 *
 * Ids are kept in insertion order alongside an open-addressing hash set in
 * aggcontext so repeated TopoGeometry values (e.g. from joins) deduplicate in
 * O(1) without quadratic growth or post-aggregation sorting/mutation.
 */
typedef struct
{
	int32 topology_id;
	int32 layer_id;
	int64 *ids;
	int64 nids;
	int64 cap;
	int64 *ht_keys;
	uint8 *ht_used;
	size_t ht_cap;
} TopoExtentBucket;

/*
 * Aggregate transition state for ST_Extent(TopoGeometry).
 *
 * Lives in aggcontext and caches the input TopoGeometry TupleDesc across rows
 * plus the last accessed bucket to speed up the common single-layer case.
 */
typedef struct
{
	MemoryContext aggcontext;
	Oid tupType;
	int32 tupTypmod;
	TupleDesc tupdesc;
	TopoExtentBucket *buckets;
	int nbuckets;
	int cap_buckets;
	int last_bucket_idx;
} TopoExtentState;

static void topo_spi_error(const char *fmt, ...) __attribute__((noreturn, format(printf, 1, 2)));

/*
 * Finish SPI and raise a PostgreSQL ERROR with a formatted message.
 */
static void
topo_spi_error(const char *fmt, ...)
{
	char buf[512];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);

	SPI_finish();
	ereport(ERROR, (errmsg("%s", buf)));
}

static inline uint64
topo_extent_hash_id(int64 id)
{
	uint64 x = (uint64)id;
	x = (x ^ (x >> 30)) * UINT64CONST(0xbf58476d1ce4e5b9);
	x = (x ^ (x >> 27)) * UINT64CONST(0x94d049bb133111eb);
	x = x ^ (x >> 31);
	return x;
}

static void
topo_extent_ht_rehash(TopoExtentState *state, TopoExtentBucket *bucket, size_t new_cap)
{
	int64 *new_keys = (int64 *)MemoryContextAlloc(state->aggcontext, sizeof(int64) * new_cap);
	uint8 *new_used = (uint8 *)MemoryContextAllocZero(state->aggcontext, sizeof(uint8) * new_cap);
	size_t mask = new_cap - 1;

	if (bucket->ht_keys)
	{
		for (size_t i = 0; i < bucket->ht_cap; i++)
		{
			if (bucket->ht_used[i])
			{
				int64 key = bucket->ht_keys[i];
				size_t idx = (size_t)topo_extent_hash_id(key) & mask;
				while (new_used[idx])
					idx = (idx + 1) & mask;
				new_used[idx] = 1;
				new_keys[idx] = key;
			}
		}
		pfree(bucket->ht_keys);
		pfree(bucket->ht_used);
	}

	bucket->ht_keys = new_keys;
	bucket->ht_used = new_used;
	bucket->ht_cap = new_cap;
}

static TopoExtentBucket *
topo_extent_get_bucket(TopoExtentState *state, int32 topology_id, int32 layer_id)
{
	TopoExtentBucket *b;
	MemoryContext oldcontext;

	if (state->last_bucket_idx >= 0 && state->last_bucket_idx < state->nbuckets)
	{
		b = &state->buckets[state->last_bucket_idx];
		if (b->topology_id == topology_id && b->layer_id == layer_id)
			return b;
	}

	for (int i = 0; i < state->nbuckets; i++)
	{
		b = &state->buckets[i];
		if (b->topology_id == topology_id && b->layer_id == layer_id)
		{
			state->last_bucket_idx = i;
			return b;
		}
	}

	oldcontext = MemoryContextSwitchTo(state->aggcontext);
	if (state->nbuckets == state->cap_buckets)
	{
		int new_cap = state->cap_buckets ? state->cap_buckets * 2 : 4;
		if (state->buckets)
			state->buckets = repalloc(state->buckets, sizeof(TopoExtentBucket) * new_cap);
		else
			state->buckets = palloc(sizeof(TopoExtentBucket) * new_cap);
		state->cap_buckets = new_cap;
	}

	b = &state->buckets[state->nbuckets];
	b->topology_id = topology_id;
	b->layer_id = layer_id;
	b->ids = NULL;
	b->nids = 0;
	b->cap = 0;
	b->ht_keys = NULL;
	b->ht_used = NULL;
	b->ht_cap = 0;
	state->last_bucket_idx = state->nbuckets;
	state->nbuckets++;
	MemoryContextSwitchTo(oldcontext);

	return b;
}

static void
topo_extent_append_id(TopoExtentState *state, TopoExtentBucket *bucket, int64 id)
{
	size_t mask;
	size_t idx;

	if (bucket->nids > 0 && bucket->ids[bucket->nids - 1] == id)
		return;

	if (bucket->ht_cap == 0)
		topo_extent_ht_rehash(state, bucket, 32);

	mask = bucket->ht_cap - 1;
	idx = (size_t)topo_extent_hash_id(id) & mask;
	while (bucket->ht_used[idx])
	{
		if (bucket->ht_keys[idx] == id)
			return;
		idx = (idx + 1) & mask;
	}

	if ((size_t)(bucket->nids + 1) * 2 > bucket->ht_cap)
	{
		topo_extent_ht_rehash(state, bucket, bucket->ht_cap * 2);
		mask = bucket->ht_cap - 1;
		idx = (size_t)topo_extent_hash_id(id) & mask;
		while (bucket->ht_used[idx])
			idx = (idx + 1) & mask;
	}

	bucket->ht_used[idx] = 1;
	bucket->ht_keys[idx] = id;

	if (bucket->nids == bucket->cap)
	{
		int64 new_cap = bucket->cap ? bucket->cap * 2 : 16;
		MemoryContext oldcontext = MemoryContextSwitchTo(state->aggcontext);
		if (bucket->ids)
			bucket->ids = repalloc(bucket->ids, sizeof(int64) * new_cap);
		else
			bucket->ids = palloc(sizeof(int64) * new_cap);
		MemoryContextSwitchTo(oldcontext);
		bucket->cap = new_cap;
	}

	bucket->ids[bucket->nids++] = id;
}

/*
 * _ST_Extent_transfn(state internal, tg topology.TopoGeometry)
 *
 * Accumulate deduplicated topogeo_id values per (topology_id, layer_id)
 * bucket in aggcontext using an O(1) open-addressing hash set so repeated
 * rows from joins do not cause quadratic work.
 */
Datum _ST_Extent_transfn(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(_ST_Extent_transfn);
Datum
_ST_Extent_transfn(PG_FUNCTION_ARGS)
{
	MemoryContext aggcontext;
	TopoExtentState *state;
	HeapTupleHeader td;
	Oid tupType;
	int32 tupTypmod;
	HeapTupleData tuple;
	Datum stack_values[8];
	bool stack_nulls[8];
	Datum *values = stack_values;
	bool *nulls = stack_nulls;
	int natts;
	int32 topology_id;
	int32 layer_id;
	TopoExtentBucket *bucket;

	if (PG_ARGISNULL(1))
	{
		if (PG_ARGISNULL(0))
			PG_RETURN_NULL();
		PG_RETURN_POINTER(PG_GETARG_POINTER(0));
	}

	if (!AggCheckCallContext(fcinfo, &aggcontext))
		elog(ERROR, "%s called in non-aggregate context", __func__);

	if (PG_ARGISNULL(0))
	{
		state = (TopoExtentState *)MemoryContextAllocZero(aggcontext, sizeof(TopoExtentState));
		state->aggcontext = aggcontext;
		state->tupType = InvalidOid;
		state->tupTypmod = -1;
		state->last_bucket_idx = -1;
	}
	else
	{
		state = (TopoExtentState *)PG_GETARG_POINTER(0);
	}

	td = PG_GETARG_HEAPTUPLEHEADER(1);
	tupType = HeapTupleHeaderGetTypeId(td);
	tupTypmod = HeapTupleHeaderGetTypMod(td);

	if (!state->tupdesc || state->tupType != tupType || state->tupTypmod != tupTypmod)
	{
		TupleDesc td_orig = lookup_rowtype_tupdesc(tupType, tupTypmod);
		MemoryContext oldcontext;

		if (state->tupdesc)
			FreeTupleDesc(state->tupdesc);

		oldcontext = MemoryContextSwitchTo(aggcontext);
		state->tupdesc = CreateTupleDescCopy(td_orig);
		MemoryContextSwitchTo(oldcontext);
		ReleaseTupleDesc(td_orig);

		state->tupType = tupType;
		state->tupTypmod = tupTypmod;
	}

	natts = state->tupdesc->natts;
	if (natts < 3)
	{
		PG_FREE_IF_COPY(td, 1);
		elog(ERROR, "Invalid TopoGeometry tuple descriptor (expected >= 3 attributes, got %d)", natts);
	}

	if (natts > (int)lengthof(stack_values))
	{
		values = palloc(sizeof(Datum) * natts);
		nulls = palloc(sizeof(bool) * natts);
	}

	tuple.t_len = HeapTupleHeaderGetDatumLength(td);
	ItemPointerSetInvalid(&(tuple.t_self));
	tuple.t_tableOid = InvalidOid;
	tuple.t_data = td;
	heap_deform_tuple(&tuple, state->tupdesc, values, nulls);

	if (nulls[0] || nulls[1])
	{
		bool missing_topo = nulls[0];
		int32 bad_topo = missing_topo ? 0 : DatumGetInt32(values[0]);

		if (values != stack_values)
		{
			pfree(values);
			pfree(nulls);
		}
		PG_FREE_IF_COPY(td, 1);
		if (missing_topo)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("Invalid TopoGeometry (unexistent topology id <NULL>)")));
		else
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("Could not find TopoGeometry layer <NULL> in topology %d", bad_topo)));
	}

	topology_id = DatumGetInt32(values[0]);
	layer_id = DatumGetInt32(values[1]);

	bucket = topo_extent_get_bucket(state, topology_id, layer_id);
	if (!nulls[2])
		topo_extent_append_id(state, bucket, DatumGetInt64(values[2]));

	if (values != stack_values)
	{
		pfree(values);
		pfree(nulls);
	}
	PG_FREE_IF_COPY(td, 1);

	PG_RETURN_POINTER(state);
}

static char *
topo_extent_get_postgis_schema(Oid func_oid)
{
	Oid rettype = get_func_rettype(func_oid);
	HeapTuple tp;
	Oid nsp_oid;
	char *nsp_name;

	if (!OidIsValid(rettype))
		elog(ERROR, "Could not determine return type of _ST_Extent_finalfn");

	tp = SearchSysCache1(TYPEOID, ObjectIdGetDatum(rettype));
	if (!HeapTupleIsValid(tp))
		elog(ERROR, "Cache lookup failed for type %u", rettype);

	nsp_oid = ((Form_pg_type)GETSTRUCT(tp))->typnamespace;
	ReleaseSysCache(tp);

	nsp_name = get_namespace_name(nsp_oid);
	if (!nsp_name)
		elog(ERROR, "Could not determine PostGIS schema for namespace %u", nsp_oid);

	return nsp_name;
}

/*
 * Execute the cached topology/layer metadata lookup plan and validate that the
 * topology, layer, and (for hierarchical layers) child layer exist.
 */
static void
topo_extent_lookup_meta(SPIPlanPtr meta_plan,
                        int32 topology_id,
                        int32 layer_id,
                        char **toponame_out,
                        int32 *level_out,
                        int32 *feature_type_out)
{
	Datum meta_values[2];
	int spi_result;
	HeapTuple row;
	TupleDesc tupdesc;
	bool isnull;
	int32 level;
	int32 child_id;
	bool child_isnull;
	int32 feature_type;
	bool child_ok;
	Datum child_dat;

	meta_values[0] = Int32GetDatum(topology_id);
	meta_values[1] = Int32GetDatum(layer_id);

	spi_result = SPI_execute_plan(meta_plan, meta_values, NULL, false, 1);
	if (spi_result != SPI_OK_SELECT)
		topo_spi_error("Unexpected return (%d) executing topology metadata query", spi_result);

	if (SPI_processed == 0)
	{
		SPI_freetuptable(SPI_tuptable);
		SPI_finish();
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("Invalid TopoGeometry (unexistent topology id %d)", topology_id)));
	}

	row = SPI_tuptable->vals[0];
	tupdesc = SPI_tuptable->tupdesc;

	(void)SPI_getbinval(row, tupdesc, 2, &isnull);
	if (isnull)
	{
		SPI_freetuptable(SPI_tuptable);
		SPI_finish();
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("Could not find TopoGeometry layer %d in topology %d", layer_id, topology_id)));
	}

	level = DatumGetInt32(SPI_getbinval(row, tupdesc, 3, &isnull));
	child_dat = SPI_getbinval(row, tupdesc, 4, &child_isnull);
	child_id = child_isnull ? 0 : DatumGetInt32(child_dat);
	feature_type = DatumGetInt32(SPI_getbinval(row, tupdesc, 5, &isnull));
	child_ok = DatumGetBool(SPI_getbinval(row, tupdesc, 6, &isnull));

	if (level > 0 && (isnull || !child_ok))
	{
		SPI_freetuptable(SPI_tuptable);
		SPI_finish();
		if (child_isnull)
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("Invalid layer %d in topology %d (unexistent child layer <NULL>)",
					layer_id,
					topology_id)));
		else
			ereport(ERROR,
				(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				 errmsg("Invalid layer %d in topology %d (unexistent child layer %d)",
					layer_id,
					topology_id,
					child_id)));
	}

	*toponame_out = TextDatumGetCString(SPI_getbinval(row, tupdesc, 1, &isnull));
	*level_out = level;
	*feature_type_out = feature_type;

	SPI_freetuptable(SPI_tuptable);
}

/*
 * Append the shared UNION ALL primitive extent query over node, edge_data, and
 * face.mbr (falling back to face boundary edges when face.mbr is NULL), reading
 * (element_type, element_id) rows from the named CTE (leaf_rels or rels).
 */
static void
topo_extent_append_primitive_union_sql(StringInfo sql,
                                       const char *quoted_topo,
                                       const char *quoted_postgis,
                                       const char *rel_cte)
{
	appendStringInfo(
	    sql,
	    "SELECT %2$s.ST_Extent(geom) FROM ("
	    "  SELECT n.geom "
	    "  FROM %3$s rel "
	    "  JOIN %1$s.node n ON n.node_id = rel.element_id "
	    "  WHERE rel.element_type = 1 "
	    "  UNION ALL "
	    "  SELECT e.geom "
	    "  FROM %3$s rel "
	    "  JOIN %1$s.edge_data e ON e.edge_id = pg_catalog.abs(rel.element_id) "
	    "  WHERE rel.element_type = 2 "
	    "  UNION ALL "
	    "  SELECT f.mbr AS geom "
	    "  FROM %3$s rel "
	    "  JOIN %1$s.face f ON f.face_id = rel.element_id "
	    "  WHERE rel.element_type = 3 AND f.mbr IS NOT NULL "
	    "  UNION ALL "
	    "  SELECT e.geom "
	    "  FROM %3$s rel "
	    "  JOIN %1$s.face f ON f.face_id = rel.element_id "
	    "  JOIN %1$s.edge_data e ON (e.left_face = f.face_id OR e.right_face = f.face_id) "
	    "  WHERE rel.element_type = 3 AND f.mbr IS NULL"
	    ") AS sub",
	    quoted_topo,
	    quoted_postgis,
	    rel_cte);
}

/*
 * Build the per-bucket ST_Extent SPI query across hierarchical (level > 0) and
 * primitive (puntal, lineal, areal, collection) layers; returns the parameter
 * count expected by the generated SQL (3 for level > 0, 2 otherwise).
 */
static int
topo_extent_build_bucket_sql(StringInfo sql,
                             const char *quoted_topo,
                             const char *quoted_postgis,
                             int32 level,
                             int32 feature_type)
{
	if (level > 0)
	{
		appendStringInfo(
		    sql,
		    "WITH RECURSIVE members(layer_id, topogeo_id) AS ("
		    "  SELECT $1::integer, id "
		    "  FROM pg_catalog.unnest($2::bigint[]) AS id "
		    "  UNION "
		    "  SELECT r.element_type, r.element_id "
		    "  FROM members m "
		    "  JOIN topology.layer l "
		    "    ON l.topology_id = $3::integer "
		    "   AND l.layer_id = m.layer_id "
		    "   AND l.level > 0 "
		    "  JOIN %1$s.relation r "
		    "    ON r.topogeo_id = m.topogeo_id "
		    "   AND r.layer_id = m.layer_id"
		    "), "
		    "leaf_rels AS ("
		    "  SELECT DISTINCT r.element_type, r.element_id "
		    "  FROM members m "
		    "  JOIN topology.layer l "
		    "    ON l.topology_id = $3::integer "
		    "   AND l.layer_id = m.layer_id "
		    "   AND l.level = 0 "
		    "  JOIN %1$s.relation r "
		    "    ON r.topogeo_id = m.topogeo_id "
		    "   AND r.layer_id = m.layer_id"
		    ") ",
		    quoted_topo);
		topo_extent_append_primitive_union_sql(sql, quoted_topo, quoted_postgis, "leaf_rels");
		return 3;
	}

	switch (feature_type)
	{
		case 1:
			appendStringInfo(
			    sql,
			    "SELECT %2$s.ST_Extent(n.geom) "
			    "FROM %1$s.relation r "
			    "JOIN %1$s.node n ON n.node_id = r.element_id "
			    "WHERE r.layer_id = $1 AND r.topogeo_id = ANY($2) AND r.element_type = 1",
			    quoted_topo,
			    quoted_postgis);
			break;
		case 2:
			appendStringInfo(
			    sql,
			    "SELECT %2$s.ST_Extent(e.geom) "
			    "FROM %1$s.relation r "
			    "JOIN %1$s.edge_data e ON e.edge_id = pg_catalog.abs(r.element_id) "
			    "WHERE r.layer_id = $1 AND r.topogeo_id = ANY($2) AND r.element_type = 2",
			    quoted_topo,
			    quoted_postgis);
			break;
		case 3:
			appendStringInfo(
			    sql,
			    "WITH rel_faces AS ("
			    "  SELECT DISTINCT r.element_id AS face_id "
			    "  FROM %1$s.relation r "
			    "  WHERE r.layer_id = $1 AND r.topogeo_id = ANY($2) AND r.element_type = 3"
			    ") "
			    "SELECT %2$s.ST_Extent(geom) FROM ("
			    "  SELECT f.mbr AS geom "
			    "  FROM rel_faces rf "
			    "  JOIN %1$s.face f ON f.face_id = rf.face_id "
			    "  WHERE f.mbr IS NOT NULL "
			    "  UNION ALL "
			    "  SELECT e.geom "
			    "  FROM rel_faces rf "
			    "  JOIN %1$s.face f ON f.face_id = rf.face_id "
			    "  JOIN %1$s.edge_data e ON (e.left_face = f.face_id OR e.right_face = f.face_id) "
			    "  WHERE f.mbr IS NULL"
			    ") AS sub",
			    quoted_topo,
			    quoted_postgis);
			break;
		default:
			appendStringInfo(
			    sql,
			    "WITH rels AS ("
			    "  SELECT DISTINCT r.element_type, r.element_id "
			    "  FROM %1$s.relation r "
			    "  WHERE r.layer_id = $1 AND r.topogeo_id = ANY($2)"
			    ") ",
			    quoted_topo);
			topo_extent_append_primitive_union_sql(sql, quoted_topo, quoted_postgis, "rels");
			break;
	}

	return 2;
}

/*
 * Copy an unaligned 65-byte on-disk box2d Datum (2D float bounds without z/m,
 * matching postgis/lwgeom_box.c) into a full zero-padded GBOX and merge it
 * into total_box.
 */
static void
topo_extent_merge_box2d(Datum box_datum, GBOX *total_box, bool *has_box)
{
	GBOX box_aligned;

	memset(&box_aligned, 0, sizeof(box_aligned));
	memcpy(&box_aligned, DatumGetPointer(box_datum), offsetof(GBOX, zmin));

	if (!*has_box)
	{
		*total_box = box_aligned;
		*has_box = true;
		return;
	}

	if (box_aligned.xmin < total_box->xmin)
		total_box->xmin = box_aligned.xmin;
	if (box_aligned.ymin < total_box->ymin)
		total_box->ymin = box_aligned.ymin;
	if (box_aligned.xmax > total_box->xmax)
		total_box->xmax = box_aligned.xmax;
	if (box_aligned.ymax > total_box->ymax)
		total_box->ymax = box_aligned.ymax;
}

/*
 * _ST_Extent_finalfn(state internal)
 *
 * Declared VOLATILE in SQL and executed with SPI read_only = false so it sees
 * writes made earlier in the same statement (e.g. toTopoGeom). Never mutates
 * bucket->ids so window aggregates and GROUPING SETS can re-read state safely.
 */
Datum _ST_Extent_finalfn(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(_ST_Extent_finalfn);
Datum
_ST_Extent_finalfn(PG_FUNCTION_ARGS)
{
	TopoExtentState *state;
	char *postgis_schema;
	char *quoted_postgis;
	GBOX total_box;
	bool has_box = false;
	static SPIPlanPtr meta_plan = NULL;

	if (PG_ARGISNULL(0))
		PG_RETURN_NULL();

	state = (TopoExtentState *)PG_GETARG_POINTER(0);
	if (!state || state->nbuckets == 0)
		PG_RETURN_NULL();

	postgis_schema = topo_extent_get_postgis_schema(fcinfo->flinfo->fn_oid);
	quoted_postgis = pstrdup(quote_identifier(postgis_schema));
	pfree(postgis_schema);

	memset(&total_box, 0, sizeof(total_box));

	if (SPI_OK_CONNECT != SPI_connect())
	{
		pfree(quoted_postgis);
		lwpgerror("Could not connect to SPI");
		PG_RETURN_NULL();
	}

	if (!meta_plan)
	{
		Oid meta_argtypes[2] = {INT4OID, INT4OID};
		const char *meta_sql =
		    "SELECT t.name, l.layer_id, l.level, l.child_id, l.feature_type, "
		    "       (l.level = 0 OR EXISTS ("
		    "         SELECT 1 FROM topology.layer cl "
		    "         WHERE cl.topology_id = $1 AND cl.layer_id = l.child_id"
		    "       )) AS child_ok "
		    "FROM topology.topology t "
		    "LEFT JOIN topology.layer l "
		    "  ON l.topology_id = t.id AND l.layer_id = $2 "
		    "WHERE t.id = $1";
		meta_plan = SPI_prepare(meta_sql, 2, meta_argtypes);
		if (!meta_plan)
			topo_spi_error("Could not prepare topology metadata query (%d)", SPI_result);
		SPI_keepplan(meta_plan);
	}

	for (int i = 0; i < state->nbuckets; i++)
	{
		TopoExtentBucket *bucket = &state->buckets[i];
		char *toponame;
		char *quoted_topo;
		int32 level;
		int32 feature_type;
		Datum *id_datums;
		ArrayType *id_array;
		StringInfoData sql;
		Oid ext_argtypes[3] = {INT4OID, INT8ARRAYOID, INT4OID};
		Datum ext_values[3];
		int nargs;
		int spi_result;

		CHECK_FOR_INTERRUPTS();

		topo_extent_lookup_meta(
		    meta_plan, bucket->topology_id, bucket->layer_id, &toponame, &level, &feature_type);

		if (bucket->nids == 0)
		{
			pfree(toponame);
			continue;
		}

		quoted_topo = pstrdup(quote_identifier(toponame));
		pfree(toponame);

		/*
		 * bucket->ids is already deduplicated in aggcontext; only read it
		 * here so transition state stays intact for window / grouping queries.
		 */
		if (bucket->nids > INT_MAX)
		{
			pfree(quoted_topo);
			topo_spi_error("Too many distinct TopoGeometry IDs in ST_Extent");
		}

		id_datums = palloc(sizeof(Datum) * bucket->nids);
		for (int64 j = 0; j < bucket->nids; j++)
			id_datums[j] = Int64GetDatum(bucket->ids[j]);
		id_array = construct_array(id_datums, (int)bucket->nids, INT8OID, 8, FLOAT8PASSBYVAL, 'd');
		pfree(id_datums);

		initStringInfo(&sql);
		ext_values[0] = Int32GetDatum(bucket->layer_id);
		ext_values[1] = PointerGetDatum(id_array);
		ext_values[2] = Int32GetDatum(bucket->topology_id);
		nargs = topo_extent_build_bucket_sql(&sql, quoted_topo, quoted_postgis, level, feature_type);

		spi_result = SPI_execute_with_args(sql.data, nargs, ext_argtypes, ext_values, NULL, false, 1);
		pfree(sql.data);
		pfree(id_array);
		pfree(quoted_topo);

		if (spi_result != SPI_OK_SELECT)
			topo_spi_error("Unexpected return (%d) executing topology extent query", spi_result);

		if (SPI_processed > 0)
		{
			bool isnull;
			Datum box_datum = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
			if (!isnull)
			{
				Oid box2d_oid;
				postgis_initialize_cache();
				box2d_oid = GetSysCacheOid2(TYPENAMENSP,
							    Anum_pg_type_oid,
							    PointerGetDatum("box2d"),
							    ObjectIdGetDatum(postgis_oid(POSTGISNSPOID)));
				tuple_require_type(SPI_tuptable->tupdesc, 1, box2d_oid, "box2d");
				topo_extent_merge_box2d(box_datum, &total_box, &has_box);
			}
		}
		SPI_freetuptable(SPI_tuptable);
	}

	SPI_finish();
	pfree(quoted_postgis);

	if (!has_box)
		PG_RETURN_NULL();

	/* total_box has zeroed z/m bounds; gbox_copy allocates sizeof(GBOX) >= box2d. */
	PG_RETURN_POINTER(gbox_copy(&total_box));
}

typedef struct {
	int32 topology_id;
	int32 layer_id;
	int64 id;
	int32 type;
} TopoGeomInfo;

typedef struct {
	int32 layer_id;
	int32 level;
	bool valid;
} TopoBBoxLayerEntry;

typedef struct {
	int32 topology_id;
	bool valid;
	char *name;
	char *quoted_name;
	int32 srid;
	SPIPlanPtr level0_plans[4]; /* indexed by tg_type - 1 (0..3) */
	SPIPlanPtr face_edges_plan;
	SPIPlanPtr hier_plan;
	TopoBBoxLayerEntry *layers;
	uint32_t nlayers;
	uint32_t cap_layers;
} TopoBBoxTopoEntry;

typedef struct {
	MemoryContextCallback reset_cb;
	MemoryContext mcxt;
	TimestampTz xact_start;
	CommandId cid;
	bool have_stamp;
	SPIPlanPtr topo_plan;
	SPIPlanPtr layer_plan;
	TopoBBoxTopoEntry *topos;
	uint32_t ntopos;
	uint32_t cap_topos;
} TopoBBoxCache;

static void
topo_bbox_free_plan(SPIPlanPtr *plan)
{
	if (*plan)
	{
		SPI_freeplan(*plan);
		*plan = NULL;
	}
}

static void
topo_bbox_free_topo_plans(TopoBBoxTopoEntry *entry)
{
	for (uint32_t i = 0; i < 4; ++i)
		topo_bbox_free_plan(&entry->level0_plans[i]);
	topo_bbox_free_plan(&entry->face_edges_plan);
	topo_bbox_free_plan(&entry->hier_plan);
}

static void
topo_bbox_cache_cleanup(void *arg)
{
	TopoBBoxCache *cache = (TopoBBoxCache *)arg;

	topo_bbox_free_plan(&cache->topo_plan);
	topo_bbox_free_plan(&cache->layer_plan);
	for (uint32_t i = 0; i < cache->ntopos; ++i)
		topo_bbox_free_topo_plans(&cache->topos[i]);
}

static TopoBBoxCache *
topo_bbox_get_cache(FunctionCallInfo fcinfo)
{
	TopoBBoxCache *cache = NULL;
	TimestampTz xact_start = GetCurrentTransactionStartTimestamp();
	CommandId cid = GetCurrentCommandId(false);

	if (fcinfo->flinfo && fcinfo->flinfo->fn_extra)
		cache = (TopoBBoxCache *)fcinfo->flinfo->fn_extra;

	if (!cache)
	{
		MemoryContext mcxt = fcinfo->flinfo ? fcinfo->flinfo->fn_mcxt : CurrentMemoryContext;
		cache = (TopoBBoxCache *)MemoryContextAllocZero(mcxt, sizeof(TopoBBoxCache));
		cache->mcxt = mcxt;
		cache->reset_cb.func = topo_bbox_cache_cleanup;
		cache->reset_cb.arg = cache;
		MemoryContextRegisterResetCallback(mcxt, &cache->reset_cb);
		if (fcinfo->flinfo)
			fcinfo->flinfo->fn_extra = cache;
	}

	if (!cache->have_stamp || cache->xact_start != xact_start || cache->cid != cid)
	{
		for (uint32_t i = 0; i < cache->ntopos; ++i)
		{
			cache->topos[i].valid = false;
			for (uint32_t j = 0; j < cache->topos[i].nlayers; ++j)
				cache->topos[i].layers[j].valid = false;
		}
		cache->xact_start = xact_start;
		cache->cid = cid;
		cache->have_stamp = true;
	}

	return cache;
}

static SPIPlanPtr
topo_bbox_prepare_plan(const char *sql, int nargs, Oid *argtypes)
{
	SPIPlanPtr plan = SPI_prepare(sql, nargs, argtypes);
	if (!plan)
		topo_spi_error("Unexpected return (%d) preparing topology bbox query: %s", SPI_result, sql);
	if (SPI_keepplan(plan) != 0)
	{
		SPI_freeplan(plan);
		topo_spi_error("Failed to keep topology bbox query plan");
	}
	return plan;
}

static void
topo_bbox_exec_select(SPIPlanPtr plan, Datum *values, int limit, const char *err_ctx)
{
	int rc = SPI_execute_plan(plan, values, NULL, true, limit);
	if (rc != SPI_OK_SELECT)
		topo_spi_error("Unexpected return (%d) %s", rc, err_ctx);
}

static Datum
topo_geom_get_attr(HeapTupleHeader tg, AttrNumber attnum, const char *name)
{
	bool isnull;
	Datum val = GetAttributeByNum(tg, attnum, &isnull);
	if (isnull)
		topo_spi_error("Invalid TopoGeometry: %s is NULL", name);
	return val;
}

static void
topo_geom_extract_info(HeapTupleHeader tg, TopoGeomInfo *out)
{
	out->topology_id = DatumGetInt32(topo_geom_get_attr(tg, 1, "topology_id"));
	out->layer_id = DatumGetInt32(topo_geom_get_attr(tg, 2, "layer_id"));
	out->id = DatumGetInt64(topo_geom_get_attr(tg, 3, "id"));
	out->type = DatumGetInt32(topo_geom_get_attr(tg, 4, "type"));
}

/*
 * Resolve topology metadata and return its index in cache->topos.
 *
 * Invariant: cache->topos is dynamically grown via repalloc() when new
 * topologies are inserted, which can relocate the array and invalidate raw
 * TopoBBoxTopoEntry * pointers. Callers must retain the returned uint32_t
 * index across any further lookups and only resolve &cache->topos[idx] after
 * all topo_bbox_validate_meta() / topo_bbox_get_topo_idx() calls complete.
 */
static uint32_t
topo_bbox_get_topo_idx(TopoBBoxCache *cache, int32 topology_id)
{
	uint32_t idx = 0;
	bool found = false;
	TopoBBoxTopoEntry *entry = NULL;
	Datum values[1];
	Datum name_datum;
	Datum srid_datum;
	bool isnull;
	char *name;

	for (uint32_t i = 0; i < cache->ntopos; ++i)
	{
		if (cache->topos[i].topology_id == topology_id)
		{
			idx = i;
			found = true;
			break;
		}
	}

	if (found && cache->topos[idx].valid)
		return idx;

	if (!cache->topo_plan)
	{
		Oid argtypes[1] = {INT4OID};
		cache->topo_plan =
		    topo_bbox_prepare_plan("SELECT name, srid FROM topology.topology WHERE id = $1", 1, argtypes);
	}

	values[0] = Int32GetDatum(topology_id);
	topo_bbox_exec_select(cache->topo_plan, values, 1, "looking up topology");
	if (SPI_processed == 0)
	{
		SPI_freetuptable(SPI_tuptable);
		topo_spi_error("No topology with id \"%d\" in topology.topology", topology_id);
	}

	name_datum = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
	name = isnull ? NULL : TextDatumGetCString(name_datum);
	srid_datum = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 2, &isnull);
	if (!name || isnull)
	{
		if (name)
			pfree(name);
		SPI_freetuptable(SPI_tuptable);
		topo_spi_error("Invalid metadata for topology %d in topology.topology", topology_id);
	}

	{
		MemoryContext oldcontext = MemoryContextSwitchTo(cache->mcxt);
		if (!found)
		{
			if (cache->ntopos == cache->cap_topos)
			{
				uint32_t new_cap = cache->cap_topos ? cache->cap_topos * 2 : 4;
				cache->topos = cache->topos
						   ? repalloc(cache->topos, sizeof(TopoBBoxTopoEntry) * new_cap)
						   : palloc(sizeof(TopoBBoxTopoEntry) * new_cap);
				cache->cap_topos = new_cap;
			}
			idx = cache->ntopos++;
			entry = &cache->topos[idx];
			memset(entry, 0, sizeof(TopoBBoxTopoEntry));
			entry->topology_id = topology_id;
		}
		else
		{
			entry = &cache->topos[idx];
			if (strcmp(entry->name, name) != 0)
			{
				topo_bbox_free_topo_plans(entry);
				pfree(entry->name);
				pfree(entry->quoted_name);
				entry->name = NULL;
				entry->quoted_name = NULL;
			}
		}
		if (!entry->name)
		{
			entry->name = pstrdup(name);
			entry->quoted_name = pstrdup(quote_identifier(name));
		}
		MemoryContextSwitchTo(oldcontext);
	}

	entry->srid = Max(DatumGetInt32(srid_datum), SRID_UNKNOWN);
	entry->valid = true;

	pfree(name);
	SPI_freetuptable(SPI_tuptable);
	return idx;
}

static bool
topo_bbox_fetch_layer_row(TopoBBoxCache *cache,
			  int32 topology_id,
			  int32 layer_id,
			  int32 *level_out,
			  int32 *child_id_out)
{
	Datum values[2];
	Datum dat;
	bool isnull;

	if (!cache->layer_plan)
	{
		Oid argtypes[2] = {INT4OID, INT4OID};
		cache->layer_plan = topo_bbox_prepare_plan(
		    "SELECT level, child_id FROM topology.layer WHERE topology_id = $1 AND layer_id = $2", 2, argtypes);
	}

	values[0] = Int32GetDatum(topology_id);
	values[1] = Int32GetDatum(layer_id);
	topo_bbox_exec_select(cache->layer_plan, values, 1, "looking up topology layer");
	if (SPI_processed == 0)
	{
		SPI_freetuptable(SPI_tuptable);
		return false;
	}

	dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
	*level_out = isnull ? 0 : DatumGetInt32(dat);
	dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 2, &isnull);
	*child_id_out = isnull ? -1 : DatumGetInt32(dat);
	SPI_freetuptable(SPI_tuptable);
	return true;
}

static int32
topo_bbox_validate_layer(TopoBBoxCache *cache, uint32_t topo_idx, int32 layer_id)
{
	TopoBBoxTopoEntry *topo = &cache->topos[topo_idx];
	TopoBBoxLayerEntry *lentry = NULL;
	int32 level = 0;
	int32 child_id = -1;
	int32 cur_layer;
	int32 cur_level;
	int32 cur_child;
	int depth = 0;

	for (uint32_t i = 0; i < topo->nlayers; ++i)
	{
		if (topo->layers[i].layer_id == layer_id)
		{
			lentry = &topo->layers[i];
			break;
		}
	}

	if (lentry && lentry->valid)
		return lentry->level;

	if (!topo_bbox_fetch_layer_row(cache, topo->topology_id, layer_id, &level, &child_id))
		topo_spi_error("Could not find TopoGeometry layer %d in topology %d", layer_id, topo->topology_id);

	cur_layer = layer_id;
	cur_level = level;
	cur_child = child_id;
	while (cur_level > 0)
	{
		int32 next_level = 0;
		int32 next_child = -1;

		if (++depth > 1024)
			topo_spi_error("Hierarchical layer cycle detected in topology %d at layer %d",
				       topo->topology_id,
				       cur_layer);
		if (cur_child < 0 ||
		    !topo_bbox_fetch_layer_row(cache, topo->topology_id, cur_child, &next_level, &next_child))
			topo_spi_error("Invalid layer %d in topology %d (unexistent child layer %d)",
				       cur_layer,
				       topo->topology_id,
				       cur_child);
		cur_layer = cur_child;
		cur_level = next_level;
		cur_child = next_child;
	}

	if (!lentry)
	{
		MemoryContext oldcontext = MemoryContextSwitchTo(cache->mcxt);
		if (topo->nlayers == topo->cap_layers)
		{
			uint32_t new_cap = topo->cap_layers ? topo->cap_layers * 2 : 4;
			topo->layers = topo->layers ? repalloc(topo->layers, sizeof(TopoBBoxLayerEntry) * new_cap)
						    : palloc(sizeof(TopoBBoxLayerEntry) * new_cap);
			topo->cap_layers = new_cap;
		}
		lentry = &topo->layers[topo->nlayers++];
		lentry->layer_id = layer_id;
		MemoryContextSwitchTo(oldcontext);
	}

	lentry->level = level;
	lentry->valid = true;
	return level;
}

static bool
topo_bbox_merge_geom_datum(TupleDesc tupdesc, int col, Datum geom_datum, GBOX *acc, bool *has_box, bool exact)
{
	GSERIALIZED *gpart;
	GBOX elem_box;
	int rc;

	postgis_initialize_cache();
	tuple_require_type(tupdesc, col, postgis_oid(GEOMETRYOID), "geometry");

	if (exact)
	{
		LWGEOM *lwg;

		gpart = (GSERIALIZED *)PG_DETOAST_DATUM(geom_datum);
		lwg = lwgeom_from_gserialized(gpart);
		rc = lwgeom_calculate_gbox(lwg, &elem_box);
		lwgeom_free(lwg);
		if ((Pointer)gpart != DatumGetPointer(geom_datum))
			pfree(gpart);
	}
	else
	{
		int need_detoast = PG_GSERIALIZED_DATUM_NEEDS_DETOAST((struct varlena *)geom_datum);

		if (need_detoast)
			gpart = (GSERIALIZED *)PG_DETOAST_DATUM_SLICE(geom_datum, 0, gserialized_max_header_size());
		else
			gpart = (GSERIALIZED *)DatumGetPointer(geom_datum);

		if (!gserialized_has_bbox(gpart) && need_detoast &&
		    LWSIZE_GET(gpart->size) >= gserialized_max_header_size())
		{
			pfree(gpart);
			gpart = (GSERIALIZED *)PG_DETOAST_DATUM(geom_datum);
		}

		rc = gserialized_get_gbox_p(gpart, &elem_box);
		if ((Pointer)gpart != DatumGetPointer(geom_datum))
			pfree(gpart);
	}

	if (rc != LW_SUCCESS)
		return false;

	if (!*has_box)
	{
		acc->xmin = elem_box.xmin;
		acc->xmax = elem_box.xmax;
		acc->ymin = elem_box.ymin;
		acc->ymax = elem_box.ymax;
		acc->flags = 0;
		*has_box = true;
	}
	else
	{
		acc->xmin = FP_MIN(acc->xmin, elem_box.xmin);
		acc->xmax = FP_MAX(acc->xmax, elem_box.xmax);
		acc->ymin = FP_MIN(acc->ymin, elem_box.ymin);
		acc->ymax = FP_MAX(acc->ymax, elem_box.ymax);
	}
	return true;
}

static void
topo_bbox_accumulate_face_edges(TopoBBoxTopoEntry *topo,
				int64 face_id,
				GBOX *acc,
				bool *has_box,
				bool exact)
{
	Datum values[1];
	SPITupleTable *tuptable;
	uint64 nrows;

	if (!topo->face_edges_plan)
	{
		StringInfoData sql;
		Oid argtypes[1] = {INT8OID};

		initStringInfo(&sql);
		appendStringInfo(&sql,
				 "SELECT e.geom FROM %1$s.edge_data e WHERE e.left_face = $1 OR e.right_face = $1",
				 topo->quoted_name);
		topo->face_edges_plan = topo_bbox_prepare_plan(sql.data, 1, argtypes);
		pfree(sql.data);
	}

	values[0] = Int64GetDatum(face_id);
	topo_bbox_exec_select(topo->face_edges_plan, values, 0, "executing face edge fallback query");

	tuptable = SPI_tuptable;
	nrows = SPI_processed;
	for (uint64 i = 0; i < nrows; ++i)
	{
		bool isnull;
		Datum geom_datum = SPI_getbinval(tuptable->vals[i], tuptable->tupdesc, 1, &isnull);
		if (!isnull)
			topo_bbox_merge_geom_datum(tuptable->tupdesc, 1, geom_datum, acc, has_box, exact);
	}
	SPI_freetuptable(tuptable);
}

static SPIPlanPtr
topo_bbox_get_query_plan(TopoBBoxTopoEntry *topo, int32 level, int32 tg_type)
{
	static const char *const level0_sql_fmts[4] = {
	    "SELECT n.geom "
	    "FROM %1$s.relation r "
	    "JOIN %1$s.node n ON n.node_id = r.element_id "
	    "WHERE r.layer_id = $2 AND r.topogeo_id = $1 AND r.element_type = 1",

	    "SELECT e.geom "
	    "FROM %1$s.relation r "
	    "JOIN %1$s.edge_data e ON e.edge_id = pg_catalog.abs(r.element_id) "
	    "WHERE r.layer_id = $2 AND r.topogeo_id = $1 AND r.element_type = 2",

	    "SELECT f.face_id, f.mbr "
	    "FROM %1$s.relation r "
	    "JOIN %1$s.face f ON f.face_id = r.element_id "
	    "WHERE r.layer_id = $2 AND r.topogeo_id = $1 AND r.element_type = 3",

	    "SELECT r.element_type, r.element_id,"
	    "  CASE"
	    "    WHEN r.element_type = 1 THEN n.geom"
	    "    WHEN r.element_type = 2 THEN e.geom"
	    "    WHEN r.element_type = 3 THEN f.mbr"
	    "  END AS geom "
	    "FROM %1$s.relation r "
	    "LEFT JOIN %1$s.node n ON r.element_type = 1 AND n.node_id = r.element_id "
	    "LEFT JOIN %1$s.edge_data e ON r.element_type = 2 AND e.edge_id = pg_catalog.abs(r.element_id) "
	    "LEFT JOIN %1$s.face f ON r.element_type = 3 AND f.face_id = r.element_id "
	    "WHERE r.layer_id = $2 AND r.topogeo_id = $1"};
	StringInfoData sql;

	if (level > 0)
	{
		if (!topo->hier_plan)
		{
			Oid argtypes3[3] = {INT8OID, INT4OID, INT4OID};
			initStringInfo(&sql);
			appendStringInfo(&sql,
					 "WITH RECURSIVE members AS ("
					 "  SELECT $1::bigint AS topogeo_id, $2::integer AS layer_id"
					 "  UNION"
					 "  SELECT r.element_id AS topogeo_id, r.element_type AS layer_id"
					 "  FROM members m"
					 "  JOIN topology.layer l"
					 "    ON l.topology_id = $3 AND l.layer_id = m.layer_id AND l.level > 0"
					 "  JOIN %1$s.relation r"
					 "    ON r.layer_id = m.layer_id AND r.topogeo_id = m.topogeo_id"
					 "), "
					 "leaf_rels AS ("
					 "  SELECT DISTINCT r.element_type, r.element_id"
					 "  FROM members m"
					 "  JOIN topology.layer l"
					 "    ON l.topology_id = $3 AND l.layer_id = m.layer_id AND l.level = 0"
					 "  JOIN %1$s.relation r"
					 "    ON r.layer_id = m.layer_id AND r.topogeo_id = m.topogeo_id"
					 ") "
					 "SELECT rel.element_type, rel.element_id,"
					 "  CASE"
					 "    WHEN rel.element_type = 1 THEN n.geom"
					 "    WHEN rel.element_type = 2 THEN e.geom"
					 "    WHEN rel.element_type = 3 THEN f.mbr"
					 "  END AS geom "
					 "FROM leaf_rels rel "
					 "LEFT JOIN %1$s.node n ON rel.element_type = 1 AND n.node_id = rel.element_id "
					 "LEFT JOIN %1$s.edge_data e ON rel.element_type = 2 AND e.edge_id = "
					 "pg_catalog.abs(rel.element_id) "
					 "LEFT JOIN %1$s.face f ON rel.element_type = 3 AND f.face_id = rel.element_id",
					 topo->quoted_name);
			topo->hier_plan = topo_bbox_prepare_plan(sql.data, 3, argtypes3);
			pfree(sql.data);
		}
		return topo->hier_plan;
	}

	if (!topo->level0_plans[tg_type - 1])
	{
		Oid argtypes2[2] = {INT8OID, INT4OID};
		initStringInfo(&sql);
		appendStringInfo(&sql, level0_sql_fmts[tg_type - 1], topo->quoted_name);
		topo->level0_plans[tg_type - 1] = topo_bbox_prepare_plan(sql.data, 2, argtypes2);
		pfree(sql.data);
	}
	return topo->level0_plans[tg_type - 1];
}

/*
 * Validate topology/layer metadata and output the stable cache->topos index.
 * Callers must only dereference &cache->topos[*topo_idx_out] after all
 * topo_bbox_validate_meta() calls for the invocation have completed, since
 * subsequent lookups may repalloc(cache->topos).
 */
static void
topo_bbox_validate_meta(TopoBBoxCache *cache, const TopoGeomInfo *info, uint32_t *topo_idx_out, int32 *level_out)
{
	uint32_t topo_idx = topo_bbox_get_topo_idx(cache, info->topology_id);
	int32 level = topo_bbox_validate_layer(cache, topo_idx, info->layer_id);

	if (info->type < 1 || info->type > 4)
		topo_spi_error("Invalid TopoGeometries (unknown type %d)", info->type);

	*topo_idx_out = topo_idx;
	*level_out = level;
}

static bool
topo_bbox_compute_from_meta(TopoBBoxCache *cache,
			    uint32_t topo_idx,
			    int32 level,
			    const TopoGeomInfo *info,
			    GBOX *box_out,
			    bool exact)
{
	TopoBBoxTopoEntry *topo = &cache->topos[topo_idx];
	Datum values[3] = {Int64GetDatum(info->id), Int32GetDatum(info->layer_id), Int32GetDatum(info->topology_id)};
	SPIPlanPtr plan = topo_bbox_get_query_plan(topo, level, info->type);
	SPITupleTable *tuptable;
	uint64 nrows;
	bool has_box = false;

	topo_bbox_exec_select(plan, values, 0, "executing topology bbox query");

	tuptable = SPI_tuptable;
	nrows = SPI_processed;

	if (level == 0 && (info->type == 1 || info->type == 2))
	{
		for (uint64 i = 0; i < nrows; ++i)
		{
			bool isnull;
			Datum geom_datum = SPI_getbinval(tuptable->vals[i], tuptable->tupdesc, 1, &isnull);
			if (!isnull)
				topo_bbox_merge_geom_datum(tuptable->tupdesc, 1, geom_datum, box_out, &has_box, exact);
		}
	}
	else if (level == 0 && info->type == 3)
	{
		for (uint64 i = 0; i < nrows; ++i)
		{
			bool face_isnull;
			bool mbr_isnull;
			Datum face_datum = SPI_getbinval(tuptable->vals[i], tuptable->tupdesc, 1, &face_isnull);
			Datum mbr_datum = SPI_getbinval(tuptable->vals[i], tuptable->tupdesc, 2, &mbr_isnull);
			if (!mbr_isnull)
				topo_bbox_merge_geom_datum(tuptable->tupdesc, 2, mbr_datum, box_out, &has_box, exact);
			else if (!face_isnull)
				topo_bbox_accumulate_face_edges(
				    topo, tuple_get_int64(tuptable->tupdesc, 1, face_datum), box_out, &has_box, exact);
		}
	}
	else
	{
		for (uint64 i = 0; i < nrows; ++i)
		{
			bool type_isnull;
			bool id_isnull;
			bool geom_isnull;
			Datum type_datum = SPI_getbinval(tuptable->vals[i], tuptable->tupdesc, 1, &type_isnull);
			Datum id_datum = SPI_getbinval(tuptable->vals[i], tuptable->tupdesc, 2, &id_isnull);
			Datum geom_datum = SPI_getbinval(tuptable->vals[i], tuptable->tupdesc, 3, &geom_isnull);

			if (!geom_isnull)
				topo_bbox_merge_geom_datum(tuptable->tupdesc, 3, geom_datum, box_out, &has_box, exact);
			else if (!type_isnull && !id_isnull && tuple_get_int64(tuptable->tupdesc, 1, type_datum) == 3)
				topo_bbox_accumulate_face_edges(
				    topo, tuple_get_int64(tuptable->tupdesc, 2, id_datum), box_out, &has_box, exact);
		}
	}

	SPI_freetuptable(tuptable);
	return has_box;
}

static LWGEOM *
topo_bbox_to_lwgeom(const GBOX *box, int32_t srid)
{
	if (box->xmin == box->xmax && box->ymin == box->ymax)
		return lwpoint_as_lwgeom(lwpoint_make2d(srid, box->xmin, box->ymin));

	if (box->xmin == box->xmax || box->ymin == box->ymax)
	{
		const double coords[2][2] = {{box->xmin, box->ymin}, {box->xmax, box->ymax}};
		POINTARRAY *pa = ptarray_construct_empty(0, 0, 2);
		for (uint32_t i = 0; i < 2; ++i)
		{
			POINT4D pt = {.x = coords[i][0], .y = coords[i][1]};
			ptarray_append_point(pa, &pt, LW_TRUE);
		}
		return lwline_as_lwgeom(lwline_construct(srid, NULL, pa));
	}

	{
		const double coords[5][2] = {{box->xmin, box->ymin},
					     {box->xmin, box->ymax},
					     {box->xmax, box->ymax},
					     {box->xmax, box->ymin},
					     {box->xmin, box->ymin}};
		POINTARRAY *pa = ptarray_construct_empty(0, 0, 5);
		POINTARRAY **rings;

		for (uint32_t i = 0; i < 5; ++i)
		{
			POINT4D pt = {.x = coords[i][0], .y = coords[i][1]};
			ptarray_append_point(pa, &pt, LW_TRUE);
		}

		rings = lwalloc(sizeof(POINTARRAY *));
		rings[0] = pa;
		return lwpoly_as_lwgeom(lwpoly_construct(srid, NULL, 1, rings));
	}
}

/* A row policy can depend on search_path or change between the index
 * probe and the predicate. Require unrestricted reads on both sides. */
static bool
topo_index_readable(Oid relid)
{
	return OidIsValid(relid) && pg_class_aclcheck(relid, GetUserId(), ACL_SELECT) == ACLCHECK_OK &&
	       check_enable_rls(relid, InvalidOid, true) == RLS_NONE;
}

static bool
topo_index_sources(PlannerInfo *root, const char *toponame)
{
	const char *catalogs[] = {"topology", "layer", NULL};
	const char *primitives[] = {"node", "edge_data", "face", "relation", NULL};
	const char **tables = toponame ? primitives : catalogs;
	Oid schema;

	if (toponame && strlen(toponame) >= NAMEDATALEN)
		return false;
	schema = get_namespace_oid(toponame ? toponame : "topology", true);
	if (!OidIsValid(schema) || !DatumGetBool(DirectFunctionCall3(has_schema_privilege_id_id,
								     ObjectIdGetDatum(GetUserId()),
								     ObjectIdGetDatum(schema),
								     CStringGetTextDatum("USAGE"))))
		return false;
	for (; *tables; tables++)
	{
		Oid table = get_relname_relid(*tables, schema);
		if (!topo_index_readable(table))
			return false;
		if (root)
			root->glob->relationOids = list_append_unique_oid(root->glob->relationOids, table);
	}
	return true;
}

static const GBOX topo_index_world = {.xmin = -FLT_MAX, .ymin = -FLT_MAX, .xmax = FLT_MAX, .ymax = FLT_MAX};

typedef enum
{
	TOPO_BBOX_STATS,
	TOPO_BBOX_PREDICATE,
	TOPO_BBOX_INDEX,
	TOPO_BBOX_ENVELOPE
} TopoBBoxUse;

/*
 * Read all primitives on the caller's snapshot. Statistics need NULL for
 * empty features, while predicates need their SRID even for an empty box.
 */
static Datum
topo_bbox_geometry(FunctionCallInfo fcinfo, TopoBBoxUse use)
{
	const bool exact = use == TOPO_BBOX_ENVELOPE;
	const bool null_on_empty = use == TOPO_BBOX_STATS;
	HeapTupleHeader tg = PG_GETARG_HEAPTUPLEHEADER(0);
	MemoryContext oldcontext = CurrentMemoryContext;
	TopoBBoxCache *cache;
	TopoGeomInfo info;
	uint32_t topo_idx = 0;
	int32 level = 0;
	GBOX box;
	bool has_box;
	GSERIALIZED *result;
	LWGEOM *lwgeom;
	MemoryContext spicontext;

	/*
	 * Older pgtopo_import versions assigned topology_id even to SQL NULL,
	 * leaving the other three fields null. Ignore this legacy placeholder
	 * when ANALYZE evaluates the bounding box on an upgraded layer.
	 */
	if (null_on_empty && (tg->t_infomask & HEAP_HASNULL) && !att_isnull(0, tg->t_bits) &&
	    att_isnull(1, tg->t_bits) && att_isnull(2, tg->t_bits) && att_isnull(3, tg->t_bits))
	{
		bool isnull;
		if (DatumGetInt32(GetAttributeByNum(tg, 1, &isnull)) > 0)
			PG_RETURN_NULL();
	}

	if (SPI_connect() != SPI_OK_CONNECT)
	{
		lwpgerror("Could not connect to SPI manager");
		PG_RETURN_NULL();
	}

	topo_geom_extract_info(tg, &info);
	cache = topo_bbox_get_cache(fcinfo);
	topo_bbox_validate_meta(cache, &info, &topo_idx, &level);
	if (use == TOPO_BBOX_INDEX && !topo_index_sources(NULL, cache->topos[topo_idx].name))
	{
		box = topo_index_world;
		has_box = true;
	}
	else
		has_box = topo_bbox_compute_from_meta(cache, topo_idx, level, &info, &box, exact);

	if (!has_box && null_on_empty)
	{
		SPI_finish();
		PG_RETURN_NULL();
	}

	if (has_box)
	{
		if (!exact)
			gbox_float_round(&box);
		lwgeom = topo_bbox_to_lwgeom(&box, cache->topos[topo_idx].srid);
	}
	else
		lwgeom = lwcollection_as_lwgeom(
		    lwcollection_construct_empty(COLLECTIONTYPE, cache->topos[topo_idx].srid, 0, 0));

	spicontext = MemoryContextSwitchTo(oldcontext);
	result = geometry_serialize(lwgeom);
	MemoryContextSwitchTo(spicontext);
	lwgeom_free(lwgeom);

	SPI_finish();
	PG_RETURN_POINTER(result);
}

/* Conservative float bounds for statistics. */
Datum TopoGeometry_bbox(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeometry_bbox);
Datum
TopoGeometry_bbox(PG_FUNCTION_ARGS)
{ return topo_bbox_geometry(fcinfo, TOPO_BBOX_STATS); }

Datum TopoGeometry_predicate_bbox(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeometry_predicate_bbox);
Datum
TopoGeometry_predicate_bbox(PG_FUNCTION_ARGS)
{ return topo_bbox_geometry(fcinfo, TOPO_BBOX_PREDICATE); }

/* A fixed scan key needs a read-only transaction snapshot. A cursor
 * can outlive a read-only savepoint in a writable transaction. */
static bool
topo_index_snapshot_safe(void)
{ return XactReadOnly && IsolationUsesXactSnapshot() && !IsSubTransaction(); }

Datum TopoGeometry_index_bbox(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeometry_index_bbox);
Datum
TopoGeometry_index_bbox(PG_FUNCTION_ARGS)
{
	LWGEOM *geom;
	GSERIALIZED *result;

	if (topo_index_snapshot_safe() && topo_index_sources(NULL, NULL))
		return topo_bbox_geometry(fcinfo, TOPO_BBOX_INDEX);

	/* A prepared plan can outlive the transaction that built it.
	 * Recheck the entire index if the snapshot guarantee is gone. */
	geom = topo_bbox_to_lwgeom(&topo_index_world, SRID_UNKNOWN);
	result = geometry_serialize(geom);
	lwgeom_free(geom);
	PG_RETURN_POINTER(result);
}

Datum TopoGeometry_envelope(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeometry_envelope);
Datum
TopoGeometry_envelope(PG_FUNCTION_ARGS)
{ return topo_bbox_geometry(fcinfo, TOPO_BBOX_ENVELOPE); }

/* Result columns: kind, edge_id, old_face, new_face, left_face, right_face, role, reason, mbr */
#define RP_NCOLS 9
/* Row sections: faces, retired faces, edges, lineage, refusals */
#define RP_NSECTIONS 5
static const char *const repair_kinds[RP_NSECTIONS] = {"face", "retire", "edge", "lineage", "refusal"};
static const char *const repair_roles[] = {"", "keep", "split", "merge", "orphan", "create", "evidence"};
static const char *const repair_reasons[] =
    {"", "bad_ring", "edge_limit", "ambiguous", "open_boundary", "orphan_referenced"};
typedef struct REPAIRPLANSTATE {
	LWT_REPAIR_PLAN *plan;
	int32_t srid;
	uint64_t counts[RP_NSECTIONS];
	int section;
	uint64_t curr;
} REPAIRPLANSTATE;

/* Copy bigint identifiers into the current context. Signed edge IDs must have an absolute value. */
static LWT_ELEMID *
repair_ids(FunctionCallInfo fcinfo, int arg, uint64_t *count)
{
	ArrayType *array = PG_GETARG_ARRAYTYPE_P(arg);
	ArrayIterator iterator;
	int n = ArrayGetNItems(ARR_NDIM(array), ARR_DIMS(array));
	LWT_ELEMID *ids;

	if ((size_t)n > MaxAllocSize / sizeof(*ids))
		ereport(ERROR, (errcode(ERRCODE_PROGRAM_LIMIT_EXCEEDED), errmsg("Too many edge or face IDs")));
	ids = palloc(sizeof(*ids) * n);
	iterator = array_create_iterator(array, 0, NULL);
	for (int i = 0; i < n; ++i)
	{
		Datum value;
		bool isnull;

		if (!array_iterate(iterator, &value, &isnull) || isnull || DatumGetInt64(value) == PG_INT64_MIN)
			lwpgerror("edge and face id arrays cannot contain NULL elements or " INT64_FORMAT,
				  PG_INT64_MIN);
		ids[i] = DatumGetInt64(value);
	}
	array_free_iterator(iterator);
	PG_FREE_IF_COPY(array, arg);
	*count = n;
	return ids;
}

static void *
repair_copy_rows(const void *rows, size_t row_size, uint64_t count)
{
	size_t bytes;

	if (!count)
		return NULL;

	/* The planner already allocated at least count * row_size bytes. */
	bytes = count * row_size;
	return memcpy(palloc(bytes), rows, bytes);
}

#define REPAIR_SET(col, datum) (values[col] = (datum), nulls[col] = false)

/* Fill the row at the cursor of the state */
static void
repair_row(const REPAIRPLANSTATE *state, Datum *values, bool *nulls)
{
	const LWT_REPAIR_PLAN *plan = state->plan;
	uint64_t i = state->curr;
	memset(nulls, true, RP_NCOLS * sizeof(bool));
	REPAIR_SET(0, CStringGetTextDatum(repair_kinds[state->section]));
	switch (state->section)
	{
	case 0:
		REPAIR_SET(3, Int64GetDatum(plan->faces[i].face_id));
		REPAIR_SET(6, CStringGetTextDatum(plan->faces[i].insert ? "create" : "update"));
		REPAIR_SET(8,
			   PointerGetDatum(geometry_serialize(topo_bbox_to_lwgeom(&plan->faces[i].mbr, state->srid))));
		break;
	case 1:
		REPAIR_SET(2, Int64GetDatum(plan->retired[i]));
		break;
	case 2:
		REPAIR_SET(1, Int64GetDatum(plan->edges[i].edge_id));
		REPAIR_SET(4, Int64GetDatum(plan->edges[i].face_left));
		REPAIR_SET(5, Int64GetDatum(plan->edges[i].face_right));
		break;
	case 3:
		REPAIR_SET(2, Int64GetDatum(plan->lineage[i].old_face));
		REPAIR_SET(3, Int64GetDatum(plan->lineage[i].new_face));
		REPAIR_SET(6, CStringGetTextDatum(repair_roles[plan->lineage[i].role]));
		break;
	default:
		if (plan->refusals[i].face_id)
			REPAIR_SET(2, Int64GetDatum(plan->refusals[i].face_id));
		if (plan->refusals[i].edge_id)
			REPAIR_SET(1, Int64GetDatum(plan->refusals[i].edge_id));
		REPAIR_SET(7, CStringGetTextDatum(repair_reasons[plan->refusals[i].reason]));
	}
}

/* _RepairPlanFaces(atopology, seed_edge_ids, unreferenced_face_ids, max_edges) */
Datum _RepairPlanFaces(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(_RepairPlanFaces);
static Datum
RepairPlanFaces_impl(FunctionCallInfo fcinfo, bool topology_record)
{
	FuncCallContext *funcctx;
	REPAIRPLANSTATE *state;
	Datum values[RP_NCOLS];
	bool nulls[RP_NCOLS];

	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext oldcontext;
		LWT_TOPOLOGY *topo;
		LWT_REPAIR_PLAN *plan;
		LWT_ELEMID *seeds, *unreferenced = NULL;
		uint64_t nseeds, nunreferenced = 0;
		int64_t max_edges = 0;
		int32_t srid;
		if (PG_ARGISNULL(0) || PG_ARGISNULL(1))
			lwpgerror("topology name and seed edges cannot be null");
		if (!PG_ARGISNULL(3))
			max_edges = PG_GETARG_INT64(3);
		if (max_edges < 0)
			lwpgerror("max_edges cannot be negative");
		funcctx = SRF_FIRSTCALL_INIT();
		if (SPI_connect() != SPI_OK_CONNECT)
			lwpgerror("Could not connect to SPI");
		seeds = repair_ids(fcinfo, 1, &nseeds);
		if (!PG_ARGISNULL(2))
			unreferenced = repair_ids(fcinfo, 2, &nunreferenced);
		topo = load_read_topology_arg(fcinfo, topology_record, 4, 1);
		if (!topo)
			lwpgerror("%s", cb_lastErrorMessage(&be_data));
		srid = lwt_GetTopologySRID(topo);
		plan = _lwt_RepairPlanFaces(topo, seeds, nseeds, unreferenced, nunreferenced, max_edges);
		lwt_FreeTopology(topo);
		pfree(seeds);
		if (unreferenced)
			pfree(unreferenced);
		if (!plan)
			lwpgerror("%s", cb_lastErrorMessage(&be_data));

		/* The input and planner working memory belong to the SPI context. */
		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);
		state = palloc0(sizeof(REPAIRPLANSTATE));
		state->srid = srid;
		state->plan = palloc(sizeof(LWT_REPAIR_PLAN));
		*state->plan = *plan;
		state->plan->faces = repair_copy_rows(plan->faces, sizeof(*plan->faces), plan->num_faces);
		state->plan->retired = repair_copy_rows(plan->retired, sizeof(*plan->retired), plan->num_retired);
		state->plan->edges = repair_copy_rows(plan->edges, sizeof(*plan->edges), plan->num_edges);
		state->plan->lineage = repair_copy_rows(plan->lineage, sizeof(*plan->lineage), plan->num_lineage);
		state->plan->refusals = repair_copy_rows(plan->refusals, sizeof(*plan->refusals), plan->num_refusals);
		state->counts[0] = plan->num_faces;
		state->counts[1] = plan->num_retired;
		state->counts[2] = plan->num_edges;
		state->counts[3] = plan->num_lineage;
		state->counts[4] = plan->num_refusals;
		funcctx->user_fctx = state;

		get_call_result_type(fcinfo, NULL, &funcctx->tuple_desc);
		BlessTupleDesc(funcctx->tuple_desc);
		MemoryContextSwitchTo(oldcontext);
		_lwt_RepairPlanFree(plan);
		SPI_finish();
	}

	funcctx = SRF_PERCALL_SETUP();
	state = funcctx->user_fctx;
	while (state->section < RP_NSECTIONS && state->curr >= state->counts[state->section])
	{
		state->section++;
		state->curr = 0;
	}
	if (state->section == RP_NSECTIONS)
	{
		_lwt_RepairPlanFree(state->plan);
		SRF_RETURN_DONE(funcctx);
	}
	repair_row(state, values, nulls);
	state->curr++;
	SRF_RETURN_NEXT(funcctx, HeapTupleGetDatum(heap_form_tuple(funcctx->tuple_desc, values, nulls)));
}

Datum
_RepairPlanFaces(PG_FUNCTION_ARGS)
{ return RepairPlanFaces_impl(fcinfo, false); }

Datum _RepairPlanFacesByRecord(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(_RepairPlanFacesByRecord);
Datum
_RepairPlanFacesByRecord(PG_FUNCTION_ARGS)
{ return RepairPlanFaces_impl(fcinfo, true); }

Datum TopoGeometry_overlaps(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeometry_overlaps);
Datum
TopoGeometry_overlaps(PG_FUNCTION_ARGS)
{
	HeapTupleHeader tg1 = PG_GETARG_HEAPTUPLEHEADER(0);
	HeapTupleHeader tg2 = PG_GETARG_HEAPTUPLEHEADER(1);
	TopoBBoxCache *cache;
	TopoGeomInfo info1;
	TopoGeomInfo info2;
	uint32_t topo1_idx = 0;
	uint32_t topo2_idx = 0;
	int32 level1 = 0;
	int32 level2 = 0;
	GBOX box1;
	GBOX box2;
	bool has_box1;
	bool has_box2;
	bool same_tg;

	if (SPI_connect() != SPI_OK_CONNECT)
	{
		lwpgerror("Could not connect to SPI manager");
		PG_RETURN_NULL();
	}

	topo_geom_extract_info(tg1, &info1);
	topo_geom_extract_info(tg2, &info2);
	cache = topo_bbox_get_cache(fcinfo);

	topo_bbox_validate_meta(cache, &info1, &topo1_idx, &level1);
	same_tg = (info1.topology_id == info2.topology_id && info1.layer_id == info2.layer_id && info1.id == info2.id &&
		   info1.type == info2.type);
	if (same_tg)
	{
		topo2_idx = topo1_idx;
		level2 = level1;
	}
	else
	{
		topo_bbox_validate_meta(cache, &info2, &topo2_idx, &level2);
	}

	has_box1 = topo_bbox_compute_from_meta(cache, topo1_idx, level1, &info1, &box1, false);
	if (!has_box1)
	{
		SPI_finish();
		PG_RETURN_BOOL(false);
	}

	if (same_tg)
	{
		SPI_finish();
		PG_RETURN_BOOL(true);
	}

	has_box2 = topo_bbox_compute_from_meta(cache, topo2_idx, level2, &info2, &box2, false);
	SPI_finish();

	if (!has_box2)
		PG_RETURN_BOOL(false);

	gbox_float_round(&box1);
	gbox_float_round(&box2);
	PG_RETURN_BOOL(gbox_overlaps_2d(&box1, &box2) == LW_TRUE);
}

/*
 * Look up candidates at scan time, never at index build time. A feature's
 * box can span a gap between primitives. Check multipart extents too, and
 * keep parents with multiple children even when none hits individually.
 */
Datum TopoGeometry_index_topogeoms(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeometry_index_topogeoms);
Datum
TopoGeometry_index_topogeoms(PG_FUNCTION_ARGS)
{
	int32_t topology_id = PG_GETARG_INT32(0);
	int32_t layer_id = PG_GETARG_INT32(1);
	GSERIALIZED *box = PG_GETARG_GSERIALIZED_P(2);
	Oid types[] = {INT4OID, INT4OID, get_fn_expr_argtype(fcinfo->flinfo, 2)};
	Datum values[] = {Int32GetDatum(topology_id), Int32GetDatum(layer_id), PointerGetDatum(box)};
	TopoBBoxCache *cache;
	TopoBBoxTopoEntry *topo;
	uint32_t idx;
	char *query;
	Datum result;
	bool isnull;

	if (SPI_connect() != SPI_OK_CONNECT)
		elog(ERROR, "Could not connect to SPI");
	cache = topo_bbox_get_cache(fcinfo);
	idx = topo_bbox_get_topo_idx(cache, topology_id);
	topo_bbox_validate_layer(cache, idx, layer_id);
	topo = &cache->topos[idx];
	if (strlen(topo->name) >= NAMEDATALEN)
		topo_spi_error("Invalid metadata for topology %d in topology.topology", topology_id);

	if (!topo_index_snapshot_safe() || topo->srid != gserialized_get_srid(box) ||
	    !topo_index_sources(NULL, topo->name))
	{
		/* A prepared plan can outlive its snapshot. Recheck every key,
		 * including empty features with no relation rows. This also leaves
		 * SRID checks to ST_Intersects (&& ignores the SRID). */
		const char *lookup =
		    "SELECT format('SELECT ARRAY(SELECT DISTINCT %I FROM %I.%I)',"
		    " feature_column, schema_name, table_name) FROM topology.layer"
		    " WHERE topology_id = $1 AND layer_id = $2"
		    " AND greatest(octet_length(schema_name), octet_length(table_name),"
		    " octet_length(feature_column)) <= current_setting('max_identifier_length')::integer";
		if (SPI_execute_with_args(lookup, 2, types, values, NULL, true, 1) != SPI_OK_SELECT || !SPI_processed)
			topo_spi_error("Invalid layer %d in topology %d", layer_id, topology_id);
		query = SPI_getvalue(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1);
	}
	else if (gserialized_is_empty(box))
	{
		SPI_finish();
		PG_FREE_IF_COPY(box, 2);
		PG_RETURN_ARRAYTYPE_P(
		    construct_empty_array(get_element_type(get_func_rettype(fcinfo->flinfo->fn_oid))));
	}
	else
	{
		/* Inline primitives so GiST can satisfy both && and IS NULL.
		 * A NULL face box falls back to its boundary in the recheck.
		 * Expand both edge signs to keep relation.element_id indexable.
		 * Count members in layer key order before fetching multipart boxes. */
		char *pg_schema = topology_postgis_schema_ident();
		query = psprintf(
		    "WITH RECURSIVE layers AS ("
		    " SELECT layer_id, child_id, level, feature_type FROM topology.layer"
		    " WHERE topology_id = $1 AND layer_id = $2"
		    " UNION"
		    " SELECT l.layer_id, l.child_id, l.level, l.feature_type"
		    " FROM layers p JOIN topology.layer l ON l.layer_id = p.child_id"
		    " WHERE l.topology_id = $1 AND p.level > 0"
		    "), primitives(kind, id, geom) AS NOT MATERIALIZED ("
		    " SELECT 1, node_id, geom FROM %1$s.node"
		    " WHERE (SELECT feature_type FROM layers WHERE level = 0) IN (1, 4)"
		    " UNION ALL"
		    " SELECT 2, e.id, geom FROM %1$s.edge_data"
		    " CROSS JOIN LATERAL (VALUES (edge_id), (-edge_id)) e(id)"
		    " WHERE (SELECT feature_type FROM layers WHERE level = 0) IN (2, 4)"
		    " UNION ALL"
		    " SELECT 3, face_id, mbr FROM %1$s.face WHERE face_id <> 0"
		    " AND (SELECT feature_type FROM layers WHERE level = 0) IN (3, 4)"
		    "), multipart AS ("
		    " SELECT l.layer_id, l.level, m.* FROM layers l"
		    " CROSS JOIN LATERAL ("
		    "  SELECT topogeo_id, element_type, element_id, count(*) OVER (PARTITION BY topogeo_id) AS n"
		    "  FROM %1$s.relation WHERE layer_id = l.layer_id"
		    " ) m"
		    "), hits(layer_id, topogeo_id) AS ("
		    " SELECT r.layer_id, r.topogeo_id FROM primitives p"
		    " JOIN %1$s.relation r ON r.element_id = p.id AND r.element_type = p.kind"
		    " JOIN layers l ON l.layer_id = r.layer_id AND l.level = 0"
		    " WHERE p.geom OPERATOR(%2$s.&&) $3 OR p.geom IS NULL"
		    " UNION"
		    " SELECT m.layer_id, m.topogeo_id FROM multipart m"
		    " LEFT JOIN primitives p ON p.kind = m.element_type AND p.id = m.element_id AND m.level = 0"
		    " WHERE m.n > 1"
		    " GROUP BY m.layer_id, m.topogeo_id, m.level"
		    " HAVING m.level > 0 OR %2$s.ST_Extent(p.geom, false)::%2$s.geometry OPERATOR(%2$s.&&) $3"
		    " UNION"
		    " SELECT r.layer_id, r.topogeo_id FROM hits h"
		    " JOIN layers l ON l.level > 0 AND l.child_id = h.layer_id"
		    " JOIN %1$s.relation r ON r.layer_id = l.layer_id AND r.element_id = h.topogeo_id AND r.element_type = h.layer_id"
		    ") SELECT ARRAY(SELECT ROW($1, $2, topogeo_id, feature_type)::topology.TopoGeometry"
		    " FROM hits JOIN layers USING (layer_id) WHERE layer_id = $2)",
		    topo->quoted_name,
		    pg_schema);
		pfree(pg_schema);
	}

	if (SPI_execute_with_args(query, 3, types, values, NULL, true, 1) != SPI_OK_SELECT || SPI_processed != 1 ||
	    SPI_gettypeid(SPI_tuptable->tupdesc, 1) != get_func_rettype(fcinfo->flinfo->fn_oid))
		topo_spi_error("Could not read candidates for layer %d in topology %d", layer_id, topology_id);
	result = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
	result = SPI_datumTransfer(result, false, -1);
	SPI_finish();
	PG_FREE_IF_COPY(box, 2);
	PG_RETURN_DATUM(result);
}

/* A registration can outlive a dropped table. Require the validated
 * AddTopoGeometryColumn check on the actual indexed column as well. */
static bool
topo_index_check(const char *definition, const Var *key, Datum *fields)
{
	const AttrNumber numbers[] = {1, 2, 4};
	List *clauses = make_ands_implicit(stringToNode(definition));
	if (list_length(clauses) != lengthof(numbers))
		return false;
	for (uint32_t i = 0; i < lengthof(numbers); i++)
	{
		FieldSelect *field = makeNode(FieldSelect);
		Const *value = makeConst(INT4OID, -1, InvalidOid, sizeof(int32_t), fields[i], false, true);
		field->arg = (Expr *)makeVar(1, key->varattno, key->vartype, -1, InvalidOid, 0);
		field->fieldnum = numbers[i];
		field->resulttype = INT4OID;
		field->resulttypmod = -1;
		if (!equal(
			list_nth(clauses, i),
			make_opclause(
			    Int4EqualOperator, BOOLOID, false, (Expr *)field, (Expr *)value, InvalidOid, InvalidOid)))
			return false;
	}
	return true;
}

/* Resolve a partition's own layer or a registration inherited from its
 * partitioned parent. A cached lookup by layer ID relies on the trigger
 * that prevents a registration from being reassigned to another table. */
static bool
topo_index_layer(SupportRequestIndexCondition *req, Var *key, Datum *fields)
{
	Oid relid = planner_rt_fetch(req->index->rel->relid, req->root)->relid;
	Oid types[] = {REGCLASSOID, INT2OID};
	Datum args[] = {ObjectIdGetDatum(relid), Int16GetDatum(key->varattno)};
	char schema[NAMEDATALEN];
	const char *sql =
	    "SELECT l.topology_id, l.layer_id, l.feature_type, t.name, c.oid, k.conbin"
	    " FROM topology.layer l JOIN topology.topology t ON t.id = l.topology_id"
	    " JOIN pg_namespace n ON n.nspname::text = l.schema_name COLLATE \"C\""
	    " JOIN pg_class c ON c.relnamespace = n.oid AND c.relname::text = l.table_name COLLATE \"C\""
	    " JOIN pg_attribute a ON a.attrelid = $1 AND a.attnum = $2"
	    " JOIN pg_constraint k ON k.conrelid = $1 AND k.contype = 'c' AND k.convalidated AND k.conkey = ARRAY[$2]"
	    " WHERE l.feature_column = a.attname::text COLLATE \"C\" AND t.srid IS NOT NULL"
	    " AND has_schema_privilege(c.relnamespace, 'USAGE')"
	    " AND EXISTS (SELECT FROM pg_trigger WHERE tgrelid = 'topology.layer'::regclass"
	    " AND tgname = 'layer_integrity_checks' AND tgenabled IN ('O', 'A'))"
	    " AND (c.oid = $1 OR c.oid IN (SELECT pg_partition_ancestors($1)))";
	bool found = false;

	if (!topo_index_readable(relid) || !topo_index_sources(req->root, NULL))
		return false;
	if (SPI_connect() != SPI_OK_CONNECT)
		return false;
	if (SPI_execute_with_args(sql, 2, types, args, NULL, true, 0) == SPI_OK_SELECT)
	{
		TupleDesc desc = SPI_tuptable->tupdesc;
		for (uint64_t i = 0; i < SPI_processed && !found; i++)
		{
			HeapTuple row = SPI_tuptable->vals[i];
			char *name = SPI_getvalue(row, desc, 4);
			bool isnull;
			for (uint32_t j = 0; j < 3; j++)
				fields[j] = SPI_getbinval(row, desc, j + 1, &isnull);
			if (!name || strlen(name) >= NAMEDATALEN ||
			    !topo_index_check(SPI_getvalue(row, desc, 6), key, fields))
				continue;
			strlcpy(schema, name, sizeof(schema));
			found = topo_index_readable(DatumGetObjectId(SPI_getbinval(row, desc, 5, &isnull)));
		}
	}
	SPI_finish();
	if (!found)
		return false;

	/* Replan when the snapshot horizon advances or permissions change.
	 * The scan still checks its own snapshot in _index_topogeoms. */
	req->root->glob->transientPlan = true;
	req->root->glob->dependsOnRole = true;
	return topo_index_sources(req->root, schema);
}

static Expr *
topo_index_condition(SupportRequestIndexCondition *req, Node *key, Expr *box)
{
	Oid types[] = {INT4OID, INT4OID, exprType((Node *)box)};
	Oid arraytype = get_array_type(exprType(key));
	Oid fn;
	Datum fields[3];
	List *args = NIL;
	Expr *candidates;
	RowExpr *legacy;
	ScalarArrayOpExpr *any;

	if (req->index->relam != BTREE_AM_OID || !IsA(key, Var) ||
	    ((Var *)key)->varattno != req->index->indexkeys[req->indexcol] ||
	    get_opfamily_member(req->opfamily, RECORDOID, RECORDOID, BTEqualStrategyNumber) != RECORD_EQ_OP)
		return NULL;
	fn = LookupFuncName(list_make2(makeString("topology"), makeString("_index_topogeoms")), 3, types, true);
	if (!OidIsValid(fn) || get_func_rettype(fn) != arraytype || !topo_index_layer(req, (Var *)key, fields))
		return NULL;

	for (uint32_t i = 0; i < 2; i++)
		args = lappend(args, makeConst(INT4OID, -1, InvalidOid, sizeof(int32_t), fields[i], false, true));
	candidates =
	    (Expr *)makeFuncExpr(fn, arraytype, lappend(args, box), InvalidOid, InvalidOid, COERCE_EXPLICIT_CALL);

	/* Old pgtopo_import placeholders pass the CHECK but have no relation
	 * rows. Probe their key so the original predicate still diagnoses them. */
	legacy = makeNode(RowExpr);
	legacy->row_typeid = exprType(key);
	legacy->row_format = COERCE_EXPLICIT_CAST;
	legacy->args = list_make4(linitial(args),
				  makeNullConst(INT4OID, -1, InvalidOid),
				  makeNullConst(INT8OID, -1, InvalidOid),
				  makeNullConst(INT4OID, -1, InvalidOid));
	legacy->location = -1;
	candidates = (Expr *)makeFuncExpr(
	    F_ARRAY_APPEND, arraytype, list_make2(candidates, legacy), InvalidOid, InvalidOid, COERCE_EXPLICIT_CALL);
	any = makeNode(ScalarArrayOpExpr);
	any->opno = RECORD_EQ_OP;
	any->opfuncid = get_opcode(any->opno);
	any->useOr = true;
	any->args = list_make2(key, candidates);
	any->location = -1;
	return (Expr *)any;
}

/* Derive a spatial index condition on geometry or a B-tree probe on
 * TopoGeometry, in either argument order, for both && and ST_Intersects. */
Datum TopoGeometry_index_supportfn(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeometry_index_supportfn);
Datum
TopoGeometry_index_supportfn(PG_FUNCTION_ARGS)
{
	SupportRequestIndexCondition *req = (SupportRequestIndexCondition *)PG_GETARG_POINTER(0);
	List *args;
	Node *key, *other;
	Oid geomtype, othertype;
	Expr *box, *condition;

	if (!IsA(req, SupportRequestIndexCondition) || !topo_index_snapshot_safe())
		PG_RETURN_POINTER(NULL);

	if (is_funcclause(req->node))
		args = ((FuncExpr *)req->node)->args;
	else if (is_opclause(req->node))
		args = ((OpExpr *)req->node)->args;
	else
		PG_RETURN_POINTER(NULL);
	if (list_length(args) != 2 || req->indexarg < 0 || req->indexarg > 1)
		PG_RETURN_POINTER(NULL);

	key = list_nth(args, req->indexarg);
	other = list_nth(args, 1 - req->indexarg);
	/* The recheck repeats the argument. A correlated SubPlan can hide a
	 * volatile expression from is_pseudo_constant_for_index(). */
	if (contain_subplans(other) || !is_pseudo_constant_for_index(req->root, other, req->index))
		PG_RETURN_POINTER(NULL);

	postgis_initialize_cache();
	geomtype = postgis_oid(GEOMETRYOID);
	othertype = exprType(other);
	box = (Expr *)other;
	if (othertype != geomtype)
	{
		Oid bboxfn =
		    LookupFuncName(list_make2(makeString("topology"), makeString("_index_bbox")), 1, &othertype, true);
		if (!OidIsValid(bboxfn) || get_func_rettype(bboxfn) != geomtype)
			PG_RETURN_POINTER(NULL);
		box = (Expr *)makeFuncExpr(
		    bboxfn, geomtype, list_make1(other), InvalidOid, InvalidOid, COERCE_EXPLICIT_CALL);
	}

	if (exprType(key) == geomtype)
	{
		/* Require the actual 2D geometry operator, not just a strategy number. */
		Oid overlap = get_opfamily_member(req->opfamily, geomtype, geomtype, RTOverlapStrategyNumber);
		if (!OidIsValid(overlap) ||
		    overlap != OpernameGetOprid(list_make2(makeString(get_namespace_name(postgis_oid(POSTGISNSPOID))),
							   makeString("&&")),
						geomtype,
						geomtype))
			PG_RETURN_POINTER(NULL);
		condition = make_opclause(overlap, BOOLOID, false, (Expr *)key, box, InvalidOid, InvalidOid);
	}
	else
	{
		condition = topo_index_condition(req, key, box);
		if (!condition)
			PG_RETURN_POINTER(NULL);
	}

	req->lossy = true;
	PG_RETURN_POINTER(list_make1(condition));
}

#if POSTGIS_GEOS_VERSION >= 31500
typedef struct {
	int32 topology_id;
	bool topology_isnull;
	int32 layer_id;
	int64 id;
	int32 type;
} TopoIIGeomInfo;

typedef struct {
	int32 layer_id;
	int32 level;
	bool valid;
} TopoIILayerEntry;

typedef struct {
	int32 topology_id;
	bool valid;
	char *name;
	char *quoted_name;
	SPIPlanPtr puntal_plan;
	SPIPlanPtr areal_plan;
	SPIPlanPtr lineal_plan;
	TopoIILayerEntry *layers;
	uint32_t nlayers;
	uint32_t cap_layers;
} TopoIITopoEntry;

typedef struct {
	MemoryContextCallback reset_cb;
	MemoryContext mcxt;
	TimestampTz xact_start;
	CommandId cid;
	bool have_stamp;
	char *postgis_schema_quoted;
	char *safe_search_path;
	SPIPlanPtr topo_plan;
	SPIPlanPtr layer_plan;
	SPIPlanPtr relate_plan;
	Oid relate_tg_oid;
	TopoIITopoEntry *topos;
	uint32_t ntopos;
	uint32_t cap_topos;
} TopoIICache;

static void
topo_ii_free_plan(SPIPlanPtr *plan)
{
	if (*plan)
	{
		SPI_freeplan(*plan);
		*plan = NULL;
	}
}

static void
topo_ii_free_topo_plans(TopoIITopoEntry *entry)
{
	topo_ii_free_plan(&entry->puntal_plan);
	topo_ii_free_plan(&entry->areal_plan);
	topo_ii_free_plan(&entry->lineal_plan);
}

static void
topo_ii_cache_cleanup(void *arg)
{
	TopoIICache *cache = (TopoIICache *)arg;

	topo_ii_free_plan(&cache->topo_plan);
	topo_ii_free_plan(&cache->layer_plan);
	topo_ii_free_plan(&cache->relate_plan);
	for (uint32_t i = 0; i < cache->ntopos; ++i)
		topo_ii_free_topo_plans(&cache->topos[i]);
}

static TopoIICache *
topo_ii_get_cache(FunctionCallInfo fcinfo)
{
	TopoIICache *cache = NULL;
	TimestampTz xact_start = GetCurrentTransactionStartTimestamp();
	CommandId cid = GetCurrentCommandId(false);

	if (fcinfo->flinfo && fcinfo->flinfo->fn_extra)
		cache = (TopoIICache *)fcinfo->flinfo->fn_extra;

	if (!cache)
	{
		MemoryContext mcxt = fcinfo->flinfo ? fcinfo->flinfo->fn_mcxt : CurrentMemoryContext;
		cache = (TopoIICache *)MemoryContextAllocZero(mcxt, sizeof(TopoIICache));
		cache->mcxt = mcxt;
		cache->reset_cb.func = topo_ii_cache_cleanup;
		cache->reset_cb.arg = cache;
		MemoryContextRegisterResetCallback(mcxt, &cache->reset_cb);
		if (fcinfo->flinfo)
			fcinfo->flinfo->fn_extra = cache;
	}

	if (!cache->have_stamp || cache->xact_start != xact_start || cache->cid != cid)
	{
		for (uint32_t i = 0; i < cache->ntopos; ++i)
		{
			cache->topos[i].valid = false;
			for (uint32_t j = 0; j < cache->topos[i].nlayers; ++j)
				cache->topos[i].layers[j].valid = false;
		}
		cache->xact_start = xact_start;
		cache->cid = cid;
		cache->have_stamp = true;
	}

	return cache;
}

static SPIPlanPtr
topo_ii_prepare_plan(const char *sql, int nargs, Oid *argtypes)
{
	SPIPlanPtr plan = SPI_prepare(sql, nargs, argtypes);
	if (!plan)
		topo_spi_error("Unexpected return (%d) preparing InteriorsIntersect query: %s", SPI_result, sql);
	if (SPI_keepplan(plan) != 0)
	{
		SPI_freeplan(plan);
		topo_spi_error("Failed to keep InteriorsIntersect query plan");
	}
	return plan;
}

static void
topo_ii_exec_select(SPIPlanPtr plan, Datum *values, int limit, const char *err_ctx)
{
	int rc = SPI_execute_plan(plan, values, NULL, false, limit);
	if (rc != SPI_OK_SELECT)
		topo_spi_error("Unexpected return (%d) %s", rc, err_ctx);
}

static void
topo_ii_extract_info(HeapTupleHeader tg, TopoIIGeomInfo *out)
{
	bool isnull;
	Datum val;

	val = GetAttributeByNum(tg, 1, &isnull);
	out->topology_isnull = isnull;
	out->topology_id = isnull ? 0 : DatumGetInt32(val);

	val = GetAttributeByNum(tg, 2, &isnull);
	if (isnull)
		topo_spi_error("Invalid TopoGeometry: layer_id is NULL");
	out->layer_id = DatumGetInt32(val);

	val = GetAttributeByNum(tg, 3, &isnull);
	if (isnull)
		topo_spi_error("Invalid TopoGeometry: id is NULL");
	out->id = DatumGetInt64(val);

	val = GetAttributeByNum(tg, 4, &isnull);
	if (isnull)
		topo_spi_error("Invalid TopoGeometry: type is NULL");
	out->type = DatumGetInt32(val);
}

static TopoIITopoEntry *
topo_ii_get_topo_entry(TopoIICache *cache, int32 topology_id)
{
	TopoIITopoEntry *entry = NULL;
	Datum values[1];
	Datum name_datum;
	bool isnull;
	char *name;

	for (uint32_t i = 0; i < cache->ntopos; ++i)
	{
		if (cache->topos[i].topology_id == topology_id)
		{
			entry = &cache->topos[i];
			break;
		}
	}

	if (entry && entry->valid)
		return entry;

	if (!cache->topo_plan)
	{
		Oid argtypes[1] = {INT4OID};
		cache->topo_plan =
		    topo_ii_prepare_plan("SELECT name FROM topology.topology WHERE id = $1", 1, argtypes);
	}

	values[0] = Int32GetDatum(topology_id);
	topo_ii_exec_select(cache->topo_plan, values, 1, "looking up topology");
	if (SPI_processed == 0)
	{
		SPI_freetuptable(SPI_tuptable);
		topo_spi_error("Invalid TopoGeometry (unexistent topology id %d)", topology_id);
	}

	name_datum = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
	name = isnull ? NULL : TextDatumGetCString(name_datum);
	if (!name)
	{
		SPI_freetuptable(SPI_tuptable);
		topo_spi_error("Invalid metadata for topology %d in topology.topology", topology_id);
	}

	{
		MemoryContext oldcontext = MemoryContextSwitchTo(cache->mcxt);
		if (!entry)
		{
			if (cache->ntopos == cache->cap_topos)
			{
				uint32_t new_cap = cache->cap_topos ? cache->cap_topos * 2 : 4;
				cache->topos = cache->topos ? repalloc(cache->topos, sizeof(TopoIITopoEntry) * new_cap)
							    : palloc(sizeof(TopoIITopoEntry) * new_cap);
				cache->cap_topos = new_cap;
			}
			entry = &cache->topos[cache->ntopos++];
			memset(entry, 0, sizeof(TopoIITopoEntry));
			entry->topology_id = topology_id;
		}
		else if (strcmp(entry->name, name) != 0)
		{
			topo_ii_free_topo_plans(entry);
			pfree(entry->name);
			pfree(entry->quoted_name);
			entry->name = NULL;
		}
		if (!entry->name)
		{
			entry->name = pstrdup(name);
			entry->quoted_name = pstrdup(quote_identifier(name));
		}
		MemoryContextSwitchTo(oldcontext);
	}

	entry->valid = true;
	pfree(name);
	SPI_freetuptable(SPI_tuptable);
	return entry;
}

static int32
topo_ii_get_layer_level(TopoIICache *cache, TopoIITopoEntry *topo, int32 layer_id)
{
	TopoIILayerEntry *lentry = NULL;
	Datum values[2];
	Datum dat;
	bool isnull;
	int32 level;

	for (uint32_t i = 0; i < topo->nlayers; ++i)
	{
		if (topo->layers[i].layer_id == layer_id)
		{
			lentry = &topo->layers[i];
			break;
		}
	}

	if (lentry && lentry->valid)
		return lentry->level;

	if (!cache->layer_plan)
	{
		Oid argtypes[2] = {INT4OID, INT4OID};
		cache->layer_plan = topo_ii_prepare_plan(
		    "SELECT level FROM topology.layer WHERE topology_id = $1 AND layer_id = $2", 2, argtypes);
	}

	values[0] = Int32GetDatum(topo->topology_id);
	values[1] = Int32GetDatum(layer_id);
	topo_ii_exec_select(cache->layer_plan, values, 1, "looking up topology layer");
	if (SPI_processed == 0)
	{
		SPI_freetuptable(SPI_tuptable);
		topo_spi_error("Could not find TopoGeometry layer %d in topology %d", layer_id, topo->topology_id);
	}

	dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
	level = isnull ? 0 : DatumGetInt32(dat);
	SPI_freetuptable(SPI_tuptable);

	if (!lentry)
	{
		MemoryContext oldcontext = MemoryContextSwitchTo(cache->mcxt);
		if (topo->nlayers == topo->cap_layers)
		{
			uint32_t new_cap = topo->cap_layers ? topo->cap_layers * 2 : 4;
			topo->layers = topo->layers ? repalloc(topo->layers, sizeof(TopoIILayerEntry) * new_cap)
						    : palloc(sizeof(TopoIILayerEntry) * new_cap);
			topo->cap_layers = new_cap;
		}
		lentry = &topo->layers[topo->nlayers++];
		lentry->layer_id = layer_id;
		MemoryContextSwitchTo(oldcontext);
	}

	lentry->level = level;
	lentry->valid = true;
	return level;
}

static bool
topo_ii_run_shared_elem_fast(TopoIITopoEntry *topo, const TopoIIGeomInfo *info1, const TopoIIGeomInfo *info2)
{
	SPIPlanPtr *plan_slot = (info1->type == 1) ? &topo->puntal_plan : &topo->areal_plan;
	Datum values[4] = {Int32GetDatum(info1->layer_id),
			   Int64GetDatum(info1->id),
			   Int32GetDatum(info2->layer_id),
			   Int64GetDatum(info2->id)};
	bool intersects;

	if (!*plan_slot)
	{
		Oid argtypes[4] = {INT4OID, INT8OID, INT4OID, INT8OID};
		StringInfoData sql;

		initStringInfo(&sql);
		appendStringInfo(&sql,
				 "SELECT 1 "
				 "FROM %1$s.relation r1 "
				 "JOIN %1$s.relation r2 ON r2.element_id = r1.element_id "
				 "WHERE r1.layer_id = $1 AND r1.topogeo_id = $2 AND r1.element_type = %2$d "
				 "  AND r2.layer_id = $3 AND r2.topogeo_id = $4 AND r2.element_type = %2$d "
				 "LIMIT 1",
				 topo->quoted_name,
				 info1->type);
		*plan_slot = topo_ii_prepare_plan(sql.data, 4, argtypes);
		pfree(sql.data);
	}

	topo_ii_exec_select(*plan_slot, values, 1, "checking shared topology element");
	intersects = SPI_processed > 0;
	SPI_freetuptable(SPI_tuptable);
	return intersects;
}

/*
 * Return 1 if the two level-0 lineal TopoGeometries share any edge (guaranteed
 * interior intersection), 0 if they share neither edges nor endpoint nodes
 * (guaranteed disjoint), or 2 if they share at least one endpoint node without
 * sharing an edge (caller must fall back to ST_Relate for crossing/T-junction/
 * closed-loop semantics).
 */
static int32
topo_ii_check_lineal_fast(TopoIITopoEntry *topo, const TopoIIGeomInfo *info1, const TopoIIGeomInfo *info2)
{
	Datum values[4] = {Int32GetDatum(info1->layer_id),
			   Int64GetDatum(info1->id),
			   Int32GetDatum(info2->layer_id),
			   Int64GetDatum(info2->id)};
	Datum dat;
	bool isnull;
	int32 status;

	if (!topo->lineal_plan)
	{
		Oid argtypes[4] = {INT4OID, INT8OID, INT4OID, INT8OID};
		StringInfoData sql;

		initStringInfo(&sql);
		appendStringInfo(&sql,
				 "WITH r1 AS ("
				 "  SELECT pg_catalog.abs(r.element_id) AS edge_id "
				 "  FROM %1$s.relation r "
				 "  WHERE r.layer_id = $1 AND r.topogeo_id = $2 AND r.element_type = 2"
				 "), "
				 "r2 AS ("
				 "  SELECT pg_catalog.abs(r.element_id) AS edge_id "
				 "  FROM %1$s.relation r "
				 "  WHERE r.layer_id = $3 AND r.topogeo_id = $4 AND r.element_type = 2"
				 "), "
				 "n1 AS ("
				 "  SELECT e.start_node AS node_id FROM r1 JOIN %1$s.edge_data e ON e.edge_id = "
				 "r1.edge_id "
				 "  UNION ALL "
				 "  SELECT e.end_node AS node_id FROM r1 JOIN %1$s.edge_data e ON e.edge_id = "
				 "r1.edge_id"
				 "), "
				 "n2 AS ("
				 "  SELECT e.start_node AS node_id FROM r2 JOIN %1$s.edge_data e ON e.edge_id = "
				 "r2.edge_id "
				 "  UNION ALL "
				 "  SELECT e.end_node AS node_id FROM r2 JOIN %1$s.edge_data e ON e.edge_id = "
				 "r2.edge_id"
				 ") "
				 "SELECT CASE "
				 "  WHEN EXISTS (SELECT 1 FROM r1 JOIN r2 ON r1.edge_id = r2.edge_id) THEN 1 "
				 "  WHEN EXISTS (SELECT 1 FROM n1 JOIN n2 ON n1.node_id = n2.node_id) THEN 2 "
				 "  ELSE 0 "
				 "END",
				 topo->quoted_name);
		topo->lineal_plan = topo_ii_prepare_plan(sql.data, 4, argtypes);
		pfree(sql.data);
	}

	topo_ii_exec_select(topo->lineal_plan, values, 1, "checking lineal topology relations");
	if (SPI_processed == 0)
	{
		SPI_freetuptable(SPI_tuptable);
		return 0;
	}

	dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
	status = isnull ? 0 : DatumGetInt32(dat);
	SPI_freetuptable(SPI_tuptable);
	return status;
}

static void
topo_ii_ensure_postgis_schema(TopoIICache *cache)
{
	int rc;
	Datum dat;
	bool isnull;
	char *schema_quoted;
	MemoryContext oldcontext;
	StringInfoData sp;

	if (cache->postgis_schema_quoted)
		return;

	rc = SPI_execute(
	    "SELECT pg_catalog.quote_ident(n.nspname) "
	    "FROM pg_catalog.pg_proc p "
	    "JOIN pg_catalog.pg_type t ON t.oid = p.prorettype "
	    "JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace "
	    "WHERE p.oid = 'topology.geometry(topology.topogeometry)'::pg_catalog.regprocedure",
	    true,
	    1);
	if (rc != SPI_OK_SELECT || SPI_processed == 0)
		topo_spi_error("Could not determine PostGIS schema for topology.Geometry");

	dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
	schema_quoted = isnull ? NULL : TextDatumGetCString(dat);
	SPI_freetuptable(SPI_tuptable);
	if (!schema_quoted)
		topo_spi_error("Could not determine PostGIS schema for topology.Geometry");

	oldcontext = MemoryContextSwitchTo(cache->mcxt);
	cache->postgis_schema_quoted = pstrdup(schema_quoted);
	initStringInfo(&sp);
	appendStringInfo(&sp, "pg_catalog, %s, topology, pg_temp", cache->postgis_schema_quoted);
	cache->safe_search_path = sp.data;
	MemoryContextSwitchTo(oldcontext);

	pfree(schema_quoted);
}

static bool
topo_ii_relate_fallback(TopoIICache *cache, Datum tg1_datum, Datum tg2_datum, Oid tg_oid)
{
	Datum values[2] = {tg1_datum, tg2_datum};
	int save_nestlevel;
	Datum dat;
	bool isnull;
	bool ret;

	topo_ii_ensure_postgis_schema(cache);

	if (!cache->relate_plan || cache->relate_tg_oid != tg_oid)
	{
		Oid argtypes[2] = {tg_oid, tg_oid};
		StringInfoData sql;

		topo_ii_free_plan(&cache->relate_plan);
		initStringInfo(&sql);
		appendStringInfo(&sql,
				 "SELECT %s.ST_Relate(topology.Geometry($1), topology.Geometry($2), 'T********')",
				 cache->postgis_schema_quoted);
		cache->relate_plan = topo_ii_prepare_plan(sql.data, 2, argtypes);
		cache->relate_tg_oid = tg_oid;
		pfree(sql.data);
	}

	save_nestlevel = NewGUCNestLevel();
	set_config_option(
	    "search_path", cache->safe_search_path, PGC_USERSET, PGC_S_SESSION, GUC_ACTION_SAVE, true, 0, false);

	topo_ii_exec_select(cache->relate_plan, values, 1, "evaluating ST_Relate fallback");
	ret = false;
	if (SPI_processed > 0)
	{
		dat = SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);
		ret = !isnull && DatumGetBool(dat);
	}
	SPI_freetuptable(SPI_tuptable);

	AtEOXact_GUC(true, save_nestlevel);
	return ret;
}

#endif /* POSTGIS_GEOS_VERSION >= 31500 */

Datum TopoGeometry_interiors_intersect(PG_FUNCTION_ARGS);
PG_FUNCTION_INFO_V1(TopoGeometry_interiors_intersect);
Datum
TopoGeometry_interiors_intersect(PG_FUNCTION_ARGS)
{
#if POSTGIS_GEOS_VERSION < 31500
	lwpgerror(
	    "The GEOS version this PostGIS binary "
	    "was compiled against (%d) doesn't support "
	    "'topology.InteriorsIntersect' function (3.15.0+ required)",
	    POSTGIS_GEOS_VERSION);
	PG_RETURN_NULL();
#else /* POSTGIS_GEOS_VERSION >= 31500 */
	Datum tg1_datum = PG_GETARG_DATUM(0);
	Datum tg2_datum = PG_GETARG_DATUM(1);
	HeapTupleHeader tg1 = DatumGetHeapTupleHeader(tg1_datum);
	HeapTupleHeader tg2 = DatumGetHeapTupleHeader(tg2_datum);
	TopoIICache *cache;
	TopoIIGeomInfo info1;
	TopoIIGeomInfo info2;
	TopoIITopoEntry *topo;
	int32 level1;
	int32 level2;
	bool result;

	if (SPI_connect() != SPI_OK_CONNECT)
	{
		lwpgerror("Could not connect to SPI manager");
		PG_RETURN_NULL();
	}

	topo_ii_extract_info(tg1, &info1);
	topo_ii_extract_info(tg2, &info2);

	if (info1.topology_isnull != info2.topology_isnull ||
	    (!info1.topology_isnull && info1.topology_id != info2.topology_id))
		topo_spi_error("Cannot compare TopoGeometries from different topologies");
	if (info1.topology_isnull)
		topo_spi_error("Invalid TopoGeometry: topology_id is NULL");

	cache = topo_ii_get_cache(fcinfo);
	topo = topo_ii_get_topo_entry(cache, info1.topology_id);
	level1 = topo_ii_get_layer_level(cache, topo, info1.layer_id);
	level2 = (info2.layer_id == info1.layer_id) ? level1 : topo_ii_get_layer_level(cache, topo, info2.layer_id);

	if (info1.type < 1 || info1.type > 4)
		topo_spi_error("Invalid TopoGeometries (unknown type %d)", info1.type);
	if (info2.type < 1 || info2.type > 4)
		topo_spi_error("Invalid TopoGeometries (unknown type %d)", info2.type);

	if (level1 == 0 && level2 == 0 && info1.type == info2.type && (info1.type == 1 || info1.type == 3))
	{
		result = topo_ii_run_shared_elem_fast(topo, &info1, &info2);
	}
	else if (level1 == 0 && level2 == 0 && info1.type == 2 && info2.type == 2)
	{
		int32 lineal_status = topo_ii_check_lineal_fast(topo, &info1, &info2);
		if (lineal_status == 1)
			result = true;
		else if (lineal_status == 0)
			result = false;
		else
			result = topo_ii_relate_fallback(cache, tg1_datum, tg2_datum, HeapTupleHeaderGetTypeId(tg1));
	}
	else
	{
		result = topo_ii_relate_fallback(cache, tg1_datum, tg2_datum, HeapTupleHeaderGetTypeId(tg1));
	}

	SPI_finish();
	PG_RETURN_BOOL(result);
#endif
}

/*
 * Execute a single SQL command as target_userid under
 * SECURITY_RESTRICTED_OPERATION and an isolated GUC nest level so
 * user-supplied CHECK constraints, generated column expressions, and index
 * expressions run with the object owner's privileges and cannot RESET ROLE
 * or leak session GUC changes.
 *
 * Extension elevators such as pgextwlist invoke extension scripts as a
 * superuser with SECURITY_RESTRICTED_OPERATION already set. Allow entering
 * from that state only while creating_extension && superuser_arg(save_userid),
 * and reject nested calls outright.
 */
static bool in_topology_upgrade_exec_as = false;

PG_FUNCTION_INFO_V1(_postgis_topology_upgrade_exec_as);
Datum _postgis_topology_upgrade_exec_as(PG_FUNCTION_ARGS);
Datum
_postgis_topology_upgrade_exec_as(PG_FUNCTION_ARGS)
{
	Oid target_userid = PG_GETARG_OID(0);
	char *sql = text_to_cstring(PG_GETARG_TEXT_PP(1));
	Oid save_userid;
	int save_sec_context;
	int save_nestlevel;

	if (in_topology_upgrade_exec_as)
		ereport(ERROR,
			(errcode(ERRCODE_INSUFFICIENT_PRIVILEGE),
			 errmsg("cannot nest _postgis_topology_upgrade_exec_as calls")));

	GetUserIdAndSecContext(&save_userid, &save_sec_context);
	if ((save_sec_context & SECURITY_RESTRICTED_OPERATION) && !(creating_extension && superuser_arg(save_userid)))
		ereport(ERROR,
			(errcode(ERRCODE_INSUFFICIENT_PRIVILEGE),
			 errmsg("cannot switch security context within a restricted operation")));

	if (target_userid != save_userid)
	{
		if (!OidIsValid(target_userid) || !SearchSysCacheExists1(AUTHOID, ObjectIdGetDatum(target_userid)))
			ereport(ERROR,
				(errcode(ERRCODE_UNDEFINED_OBJECT),
				 errmsg("role with OID %u does not exist", target_userid)));
		if (!has_privs_of_role(save_userid, target_userid))
			ereport(ERROR,
				(errcode(ERRCODE_INSUFFICIENT_PRIVILEGE),
				 errmsg("permission denied to execute as role %u", target_userid)));
	}

	if (SPI_connect() != SPI_OK_CONNECT)
		elog(ERROR, "_postgis_topology_upgrade_exec_as: could not connect to SPI manager");

	save_nestlevel = NewGUCNestLevel();
	if (target_userid != save_userid)
		SetUserIdAndSecContext(target_userid, save_sec_context | SECURITY_RESTRICTED_OPERATION);

	PG_TRY();
	{
		int rc;
		in_topology_upgrade_exec_as = true;
		rc = SPI_execute(sql, false, 0);
		if (rc < 0)
			elog(ERROR, "_postgis_topology_upgrade_exec_as: SPI_execute failed (%d)", rc);
	}
	PG_FINALLY();
	{
		in_topology_upgrade_exec_as = false;
		AtEOXact_GUC(false, save_nestlevel);
		if (target_userid != save_userid)
			SetUserIdAndSecContext(save_userid, save_sec_context);
	}
	PG_END_TRY();

	SPI_finish();
	pfree(sql);
	PG_RETURN_VOID();
}
