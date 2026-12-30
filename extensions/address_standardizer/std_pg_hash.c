

/* PostgreSQL headers */
#include "postgres.h"
#include "fmgr.h"
#include "miscadmin.h"
#include "utils/memutils.h"
#include "executor/spi.h"
#include "access/hash.h"
#include "utils/hsearch.h"
#include "funcapi.h"
#include "catalog/namespace.h"
#include "catalog/pg_type.h"
#include "nodes/makefuncs.h"
#include "utils/builtins.h"
#include "utils/inval.h"
#include "utils/lsyscache.h"
#if PG_VERSION_NUM >= 100000
#include "utils/regproc.h"
#endif

/* standardizer headers */
#undef DEBUG
// #define DEBUG 1
#include "../../postgis_config.h"
#include "pagc_api.h"
#include "pagc_std_api.h"
#include "std_pg_hash.h"

/* C headers */
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <sys/time.h>
#include <string.h>
#include <stdio.h>

#ifdef DEBUG
#define SET_TIME(a) gettimeofday(&(a), NULL)
#define ELAPSED_T(a, b) \
	elapsed = (b.tv_sec - a.tv_sec) * 1000.0; \
	elapsed += (b.tv_usec - a.tv_usec) / 1000.0;
#else
#define SET_TIME(a) \
	do \
	{ \
		; \
	} while (0)
#define ELAPSED_T(a, b) \
	do \
	{ \
		; \
	} while (0)
#endif

#define MAX_RULE_LENGTH 128
#define TUPLIMIT 1000

#define STD_CACHE_ITEMS 4
#define STD_BACKEND_HASH_SIZE 16

static HTAB *StdHash = NULL;
static uint64 std_relcache_inval_gen = 0;
static bool std_relcache_cb_registered = false;

static void
StdRelcacheInvalCallback(Datum arg, Oid relid)
{
	(void)arg;
	(void)relid;
	std_relcache_inval_gen++;
}

typedef struct {
	char *lextab;
	char *gaztab;
	char *rultab;
	Oid lex_oid;
	Oid gaz_oid;
	Oid rul_oid;
	Oid role_oid;
	uint64 inval_gen;
	STANDARDIZER *std;
	MemoryContext std_mcxt;
} StdCacheItem;

typedef struct {
	StdCacheItem StdCache[STD_CACHE_ITEMS];
	int NextSlot;
	MemoryContext StdCacheContext;
} StdPortalCache;

typedef struct {
	MemoryContext context;
	STANDARDIZER *std;
} StdHashEntry;

typedef struct lex_columns {
	int seq;
	int word;
	int stdword;
	int token;
} lex_columns_t;

typedef struct rules_columns {
	int rule;
} rules_columns_t;

/* Memory context hash table function prototypes */
uint32 mcxt_ptr_hash_std(const void *key, Size keysize);
static void CreateStdHash(void);
static void AddStdHashEntry(MemoryContext mcxt, STANDARDIZER *std);
static StdHashEntry *GetStdHashEntry(MemoryContext mcxt);
static void DeleteStdHashEntry(MemoryContext mcxt);

static bool IsInStdPortalCache(StdPortalCache *STDCache, char *lextab, char *gaztab, char *rultab);
static STANDARDIZER *GetStdFromPortalCache(StdPortalCache *STDCache, char *lextab, char *gaztab, char *rultab);
static void AddToStdPortalCache(StdPortalCache *STDCache, char *lextab, char *gaztab, char *rultab);
static StdPortalCache *GetStdPortalCache(FunctionCallInfo fcinfo);

/* standardizer api functions */

static STANDARDIZER *CreateStd(char *lextab, char *gaztab, char *rultab);
static int parse_rule(char *buf, int *rule);
static int fetch_lex_columns(SPITupleTable *tuptable, lex_columns_t *lex_cols);
static int load_lex(LEXICON *lex, char *tabname);
static int fetch_rules_columns(SPITupleTable *tuptable, rules_columns_t *rules_cols);
static int64 parse_rule_id(const char *id_str);
static int load_rules(RULES *rules, char *tabname);

static void
StdCacheDelete(void *ptr)
{
	MemoryContext context = (MemoryContext)ptr;
	StdHashEntry *she;

	DBG("Enter: StdCacheDelete");
	/* lookup the hash entry in the global hash table
	   so we can free it */
	she = GetStdHashEntry(context);

	if (!she)
		ereport(ERROR,
			(errcode(ERRCODE_INTERNAL_ERROR),
			 errmsg("missing address standardizer cache entry for context %p", (void *)context)));

	DBG("deleting std object (%p) with MemoryContext key (%p)", she->std, context);

	if (she->std)
		std_free(she->std);

	DeleteStdHashEntry(context);
}

uint32
mcxt_ptr_hash_std(const void *key, Size keysize)
{
	uint32 hashval;
	hashval = DatumGetUInt32(hash_any(key, keysize));
	return hashval;
}

static void
CreateStdHash(void)
{
	HASHCTL ctl;

	ctl.keysize = sizeof(MemoryContext);
	ctl.entrysize = sizeof(StdHashEntry);
	ctl.hash = mcxt_ptr_hash_std;

	StdHash = hash_create("PAGC Address Standardizer Backend MemoryContext Hash",
			      STD_BACKEND_HASH_SIZE,
			      &ctl,
			      (HASH_ELEM | HASH_FUNCTION));
	DBG("CreateStdHash: created StdHash (%p)", StdHash);
}

static void
AddStdHashEntry(MemoryContext mcxt, STANDARDIZER *std)
{
	bool found;
	void **key;
	StdHashEntry *he;

	DBG("Enter: AddStdHashEntry(mcxt=%p, std=%p)", mcxt, std);
	/* The hash key is the MemoryContext pointer */
	key = (void *)&mcxt;

	he = (StdHashEntry *)hash_search(StdHash, key, HASH_ENTER, &found);
	DBG("AddStdHashEntry: he=%p, found=%d", he, found);
	if (!found)
	{
		DBG("&he->context=%p", &he->context);
		he->context = mcxt;
		DBG("&he->std=%p", &he->std);
		he->std = std;
		DBG("Leaving AddStdHashEntry");
	}
	else
	{
		ereport(ERROR,
			(errcode(ERRCODE_INTERNAL_ERROR),
			 errmsg("address standardizer memory context %p is already in use", (void *)mcxt)));
	}
}

static StdHashEntry *
GetStdHashEntry(MemoryContext mcxt)
{
	void **key;
	StdHashEntry *he;

	DBG("Enter: GetStdHashEntry");
	key = (void *)&mcxt;
	he = (StdHashEntry *)hash_search(StdHash, key, HASH_FIND, NULL);
	return he;
}

static void
DeleteStdHashEntry(MemoryContext mcxt)
{
	void **key;
	StdHashEntry *he;

	DBG("Enter: DeleteStdHashEntry");
	key = (void *)&mcxt;
	he = (StdHashEntry *)hash_search(StdHash, key, HASH_REMOVE, NULL);
	if (!he)
		ereport(ERROR,
			(errcode(ERRCODE_INTERNAL_ERROR),
			 errmsg("could not remove address standardizer entry for context %p", (void *)mcxt)));

	he->std = NULL;
}

static Oid
resolve_tabname_oid(const char *tabname)
{
	List *names;
	RangeVar *rv;

	if (!tabname || !*tabname)
		return InvalidOid;

#if PG_VERSION_NUM >= 160000
	names = stringToQualifiedNameList(tabname, NULL);
#else
	names = stringToQualifiedNameList(tabname);
#endif
	if (!names)
		return InvalidOid;

	rv = makeRangeVarFromNameList(names);
	return RangeVarGetRelid(rv, NoLock, true); /* missing_ok */
}

static bool
StdCacheItemMatches(const StdCacheItem *ci, Oid lex_oid, Oid gaz_oid, Oid rul_oid, Oid role_oid, uint64 inval_gen)
{
	return ci->std && OidIsValid(lex_oid) && OidIsValid(gaz_oid) && OidIsValid(rul_oid) && ci->lex_oid == lex_oid &&
	       ci->gaz_oid == gaz_oid && ci->rul_oid == rul_oid && ci->role_oid == role_oid &&
	       ci->inval_gen == inval_gen;
}

/* public api */
bool
IsInStdCache(StdCache STDCache, char *lextab, char *gaztab, char *rultab)
{ return IsInStdPortalCache((StdPortalCache *)STDCache, lextab, gaztab, rultab); }

static bool
IsInStdPortalCache(StdPortalCache *STDCache, char *lextab, char *gaztab, char *rultab)
{
	Oid lex_oid = resolve_tabname_oid(lextab);
	Oid gaz_oid = resolve_tabname_oid(gaztab);
	Oid rul_oid = resolve_tabname_oid(rultab);
	Oid role_oid = GetUserId();

	DBG("Enter: IsInStdPortalCache");
	for (int i = 0; i < STD_CACHE_ITEMS; i++)
	{
		if (StdCacheItemMatches(
			&STDCache->StdCache[i], lex_oid, gaz_oid, rul_oid, role_oid, std_relcache_inval_gen))
			return TRUE;
	}

	return FALSE;
}

/* public api */
STANDARDIZER *
GetStdFromStdCache(StdCache STDCache, char *lextab, char *gaztab, char *rultab)
{ return GetStdFromPortalCache((StdPortalCache *)STDCache, lextab, gaztab, rultab); }

static STANDARDIZER *
GetStdFromPortalCache(StdPortalCache *STDCache, char *lextab, char *gaztab, char *rultab)
{
	Oid lex_oid = resolve_tabname_oid(lextab);
	Oid gaz_oid = resolve_tabname_oid(gaztab);
	Oid rul_oid = resolve_tabname_oid(rultab);
	Oid role_oid = GetUserId();

	DBG("Enter: GetStdFromPortalCache");
	for (int i = 0; i < STD_CACHE_ITEMS; i++)
	{
		if (StdCacheItemMatches(
			&STDCache->StdCache[i], lex_oid, gaz_oid, rul_oid, role_oid, std_relcache_inval_gen))
			return STDCache->StdCache[i].std;
	}

	return NULL;
}

static void
DeleteNextSlotFromStdCache(StdPortalCache *STDCache)
{
	MemoryContext old_context;

	DBG("Enter: DeleteNextSlotFromStdCache");
	if (STDCache->StdCache[STDCache->NextSlot].std != NULL)
	{
		StdCacheItem *ce = &STDCache->StdCache[STDCache->NextSlot];
		DBG("Removing STD cache entry ('%s', '%s', '%s') index %d",
		    ce->lextab,
		    ce->gaztab,
		    ce->rultab,
		    STDCache->NextSlot);

		/* zero out the entries and free the memory context
		   We will get a callback to free the std object.
		*/
		old_context = MemoryContextSwitchTo(STDCache->StdCacheContext);
		MemoryContextDelete(ce->std_mcxt);
		pfree(ce->lextab);
		ce->lextab = NULL;
		pfree(ce->gaztab);
		ce->gaztab = NULL;
		pfree(ce->rultab);
		ce->rultab = NULL;
		ce->lex_oid = InvalidOid;
		ce->gaz_oid = InvalidOid;
		ce->rul_oid = InvalidOid;
		ce->role_oid = InvalidOid;
		ce->inval_gen = 0;
		ce->std = NULL;
		MemoryContextSwitchTo(old_context);
	}
}

/* public api */
void
AddToStdCache(StdCache cache, char *lextab, char *gaztab, char *rultab)
{ AddToStdPortalCache((StdPortalCache *)cache, lextab, gaztab, rultab); }

static void
AddToStdPortalCache(StdPortalCache *STDCache, char *lextab, char *gaztab, char *rultab)
{
	MemoryContext STDMemoryContext;
	MemoryContext old_context;
	STANDARDIZER *std = NULL;
	MemoryContextCallback *callback;
	Oid lex_oid = resolve_tabname_oid(lextab);
	Oid gaz_oid = resolve_tabname_oid(gaztab);
	Oid rul_oid = resolve_tabname_oid(rultab);
	Oid role_oid = GetUserId();
	uint64 inval_gen = std_relcache_inval_gen;

	DBG("Enter: AddToStdPortalCache");
	std = CreateStd(lextab, gaztab, rultab);
	if (!std)
		ereport(
		    ERROR,
		    (errcode(ERRCODE_INTERNAL_ERROR),
		     errmsg(
			 "could not create address standardizer for \"%s\", \"%s\", \"%s\"", lextab, gaztab, rultab)));

	/* if the NextSlot in the cache is used, then delete it */
	if (STDCache->StdCache[STDCache->NextSlot].std != NULL)
		DeleteNextSlotFromStdCache(STDCache);

	DBG("Adding item to STD cache ('%s', '%s', '%s') index %d", lextab, gaztab, rultab, STDCache->NextSlot);

	STDMemoryContext =
	    AllocSetContextCreate(STDCache->StdCacheContext, "PAGC STD Memory Context", ALLOCSET_SMALL_SIZES);

	/* PgSQL comments suggest allocating callback in the context */
	/* being managed, so that the callback object gets cleaned along with */
	/* the context */
	callback = MemoryContextAlloc(STDMemoryContext, sizeof(MemoryContextCallback));
	callback->arg = (void *)(STDMemoryContext);
	callback->func = StdCacheDelete;
	MemoryContextRegisterResetCallback(STDMemoryContext, callback);

	/* Create the backend hash if it doesn't already exist */
	DBG("Check if StdHash exists (%p)", StdHash);
	if (!StdHash)
		CreateStdHash();

	DBG("Adding standardizer obj (%p) to hash table with MemoryContext key (%p)", std, STDMemoryContext);

	AddStdHashEntry(STDMemoryContext, std);

	old_context = MemoryContextSwitchTo(STDCache->StdCacheContext);
	STDCache->StdCache[STDCache->NextSlot].lextab = pstrdup(lextab);
	STDCache->StdCache[STDCache->NextSlot].gaztab = pstrdup(gaztab);
	STDCache->StdCache[STDCache->NextSlot].rultab = pstrdup(rultab);
	MemoryContextSwitchTo(old_context);

	STDCache->StdCache[STDCache->NextSlot].lex_oid = lex_oid;
	STDCache->StdCache[STDCache->NextSlot].gaz_oid = gaz_oid;
	STDCache->StdCache[STDCache->NextSlot].rul_oid = rul_oid;
	STDCache->StdCache[STDCache->NextSlot].role_oid = role_oid;
	STDCache->StdCache[STDCache->NextSlot].inval_gen = inval_gen;
	STDCache->StdCache[STDCache->NextSlot].std = std;
	STDCache->StdCache[STDCache->NextSlot].std_mcxt = STDMemoryContext;
	STDCache->NextSlot = (STDCache->NextSlot + 1) % STD_CACHE_ITEMS;
	DBG("STDCache->NextSlot=%d", STDCache->NextSlot);
}

/* pubilc api */
StdCache
GetStdCache(FunctionCallInfo fcinfo)
{ return (StdCache)GetStdPortalCache(fcinfo); }

static StdPortalCache *
GetStdPortalCache(FunctionCallInfo fcinfo)
{
	StdPortalCache *STDCache;

	DBG("Enter: GetStdPortalCache");
	if (!std_relcache_cb_registered)
	{
		CacheRegisterRelcacheCallback(StdRelcacheInvalCallback, (Datum)0);
		std_relcache_cb_registered = true;
	}
	/* create it if we don't already have one for this portal */
	if (fcinfo->flinfo->fn_extra == NULL)
	{
		MemoryContext old_context;

		old_context = MemoryContextSwitchTo(fcinfo->flinfo->fn_mcxt);
		STDCache = palloc(sizeof(StdPortalCache));
		MemoryContextSwitchTo(old_context);

		if (STDCache)
		{
			DBG("Allocating STDCache for portal with STD MemoryContext (%p)", fcinfo->flinfo->fn_mcxt);
			for (int i = 0; i < STD_CACHE_ITEMS; i++)
			{
				STDCache->StdCache[i].lextab = NULL;
				STDCache->StdCache[i].gaztab = NULL;
				STDCache->StdCache[i].rultab = NULL;
				STDCache->StdCache[i].lex_oid = InvalidOid;
				STDCache->StdCache[i].gaz_oid = InvalidOid;
				STDCache->StdCache[i].rul_oid = InvalidOid;
				STDCache->StdCache[i].role_oid = InvalidOid;
				STDCache->StdCache[i].inval_gen = 0;
				STDCache->StdCache[i].std = NULL;
				STDCache->StdCache[i].std_mcxt = NULL;
			}
			STDCache->NextSlot = 0;
			STDCache->StdCacheContext = fcinfo->flinfo->fn_mcxt;

			fcinfo->flinfo->fn_extra = STDCache;
		}
	}
	else
	{
		STDCache = fcinfo->flinfo->fn_extra;
	}

	return STDCache;
}

/* public api */
STANDARDIZER *
GetStdUsingFCInfo(FunctionCallInfo fcinfo, char *lextab, char *gaztab, char *rultab)
{
	STANDARDIZER *std;
	StdCache *std_cache = NULL;

	DBG("GetStdUsingFCInfo: calling GetStdCache(fcinfo)");
	std_cache = GetStdCache(fcinfo);
	if (!std_cache)
		return NULL;

	DBG("GetStdUsingFCInfo: calling IsInStdCache(std_cache, lextab, gaztab, rultab)");
	if (!IsInStdCache(std_cache, lextab, gaztab, rultab))
	{
		DBG("GetStdUsingFCInfo: calling AddToStdCache(std_cache, lextab, gaztab, rultab)");
		AddToStdCache(std_cache, lextab, gaztab, rultab);
	}

	DBG("GetStdUsingFCInfo: GetStdFromStdCache(std_cache, lextab, gaztab, rultab)");
	std = GetStdFromStdCache(std_cache, lextab, gaztab, rultab);

	return std;
}

typedef struct {
	MemoryContextCallback cb;
	STANDARDIZER *std;
	LEXICON *lex;
	LEXICON *gaz;
	RULES *rules;
} CreateStdCleanup;

static void
create_std_cleanup_cb(void *arg)
{
	CreateStdCleanup *cleanup = (CreateStdCleanup *)arg;

	if (cleanup->rules)
	{
		rules_free(cleanup->rules);
		cleanup->rules = NULL;
	}
	if (cleanup->gaz)
	{
		lex_free(cleanup->gaz);
		cleanup->gaz = NULL;
	}
	if (cleanup->lex)
	{
		lex_free(cleanup->lex);
		cleanup->lex = NULL;
	}
	if (cleanup->std)
	{
		std_free(cleanup->std);
		cleanup->std = NULL;
	}
}

static STANDARDIZER *
CreateStd(char *lextab, char *gaztab, char *rultab)
{
	CreateStdCleanup *cleanup;
	STANDARDIZER *result;
	LEXICON *lex_owned;
	LEXICON *gaz_owned;
	int err;
	int SPIcode;

	DBG("Enter: CreateStd");

	/* Free partially constructed PAGC objects via a reset callback rather
	 * than a catch frame so MinGW builds running under MSVC PostgreSQL do
	 * not longjmp through module-local stack state. */
	cleanup = (CreateStdCleanup *)palloc0(sizeof(*cleanup));
	cleanup->cb.func = create_std_cleanup_cb;
	cleanup->cb.arg = cleanup;
	MemoryContextRegisterResetCallback(CurrentMemoryContext, &cleanup->cb);

	SPIcode = SPI_connect();
	if (SPIcode != SPI_OK_CONNECT)
		ereport(ERROR, (errcode(ERRCODE_INTERNAL_ERROR), errmsg("could not connect to SPI manager")));

	cleanup->std = std_init();
	if (!cleanup->std)
		ereport(ERROR, (errcode(ERRCODE_OUT_OF_MEMORY), errmsg("out of memory")));

	cleanup->lex = lex_init(cleanup->std->err_p);
	if (!cleanup->lex)
		ereport(ERROR, (errcode(ERRCODE_OUT_OF_MEMORY), errmsg("out of memory")));

	err = load_lex(cleanup->lex, lextab);
	if (err == -1)
		ereport(ERROR,
			(errcode(ERRCODE_DATA_EXCEPTION), errmsg("could not load lexicon table \"%s\"", lextab)));

	cleanup->gaz = lex_init(cleanup->std->err_p);
	if (!cleanup->gaz)
		ereport(ERROR, (errcode(ERRCODE_OUT_OF_MEMORY), errmsg("out of memory")));

	err = load_lex(cleanup->gaz, gaztab);
	if (err == -1)
		ereport(ERROR,
			(errcode(ERRCODE_DATA_EXCEPTION), errmsg("could not load gazetteer table \"%s\"", gaztab)));

	cleanup->rules = rules_init(cleanup->std->err_p);
	if (!cleanup->rules)
		ereport(ERROR, (errcode(ERRCODE_OUT_OF_MEMORY), errmsg("out of memory")));

	err = load_rules(cleanup->rules, rultab);
	if (err == -1)
		ereport(ERROR, (errcode(ERRCODE_DATA_EXCEPTION), errmsg("could not load rules table \"%s\"", rultab)));

	/* std_use_* frees its argument unconditionally, so clear cleanup pointers first. */
	lex_owned = cleanup->lex;
	cleanup->lex = NULL;
	if (!std_use_lex(cleanup->std, lex_owned))
		ereport(ERROR,
			(errcode(ERRCODE_DATA_EXCEPTION), errmsg("could not install lexicon table \"%s\"", lextab)));

	gaz_owned = cleanup->gaz;
	cleanup->gaz = NULL;
	if (std_use_gaz(cleanup->std, gaz_owned) != 0)
		ereport(ERROR,
			(errcode(ERRCODE_DATA_EXCEPTION), errmsg("could not install gazetteer table \"%s\"", gaztab)));

	/* std_use_rules() only frees rules on success, so keep cleanup->rules until it returns 0. */
	if (std_use_rules(cleanup->std, cleanup->rules) != 0)
		ereport(ERROR,
			(errcode(ERRCODE_DATA_EXCEPTION), errmsg("could not install rules table \"%s\"", rultab)));
	cleanup->rules = NULL;

	if (std_ready_standardizer(cleanup->std) != 0)
		ereport(ERROR, (errcode(ERRCODE_INTERNAL_ERROR), errmsg("could not initialize address standardizer")));

	SPI_finish();

	result = cleanup->std;
	cleanup->std = NULL;
	return result;
}

static int
parse_rule(char *buf, int *rule)
{
	int nr = 0;
	char *p = buf;

	for (;;)
	{
		char *q;
		long value;

		while (isspace((unsigned char)*p))
			p++;
		if (*p == '\0')
			return nr;

		errno = 0;
		value = strtol(p, &q, 10);
		if (p == q || errno == ERANGE || value < INT_MIN || value > INT_MAX)
			return -2;
		if (*q != '\0' && !isspace((unsigned char)*q))
			return -2;
		if (nr >= MAX_RULE_LENGTH)
			return -1;
		rule[nr++] = (int)value;
		p = q;
		if (nr == 1 && rule[0] == FAIL)
		{
			while (isspace((unsigned char)*p))
				p++;
			return *p == '\0' ? nr : -2;
		}
	}
}

#define FETCH_COL(TRGT, NAME, NAME2) \
	TRGT->NAME = SPI_fnumber(SPI_tuptable->tupdesc, NAME2); \
	if (TRGT->NAME == SPI_ERROR_NOATTRIBUTE) \
		err++;

#define CHECK_TYP(TRGT, NAME, TYPE) \
	if (SPI_gettypeid(SPI_tuptable->tupdesc, TRGT->NAME) != TYPE) \
	{ \
		DBG("CHECK_TYP: expecting %d, got: %d", TYPE, SPI_gettypeid(SPI_tuptable->tupdesc, TRGT->NAME)); \
		err++; \
	}

static bool
get_tuple_int32(HeapTuple tuple, TupleDesc tupdesc, int attnum, const char *null_msg, int *out)
{
	bool isnull;
	Datum binval = SPI_getbinval(tuple, tupdesc, attnum, &isnull);

	if (isnull)
	{
		ereport(NOTICE, (errmsg("%s", null_msg)));
		return false;
	}
	*out = DatumGetInt32(binval);
	return true;
}

static int
fetch_lex_columns(SPITupleTable *tuptable, lex_columns_t *lex_cols)
{
	int err = 0;
	(void)tuptable;
	FETCH_COL(lex_cols, seq, "seq");
	FETCH_COL(lex_cols, word, "word");
	FETCH_COL(lex_cols, stdword, "stdword");
	FETCH_COL(lex_cols, token, "token");
	if (err)
	{
		ereport(NOTICE,
			(errmsg("lexicon queries must return columns \"seq\", \"word\", \"stdword\", and \"token\"")));
		return -1;
	}
	CHECK_TYP(lex_cols, seq, INT4OID);
	CHECK_TYP(lex_cols, word, TEXTOID);
	CHECK_TYP(lex_cols, stdword, TEXTOID);
	CHECK_TYP(lex_cols, token, INT4OID);
	if (err)
	{
		ereport(
		    NOTICE,
		    (errmsg(
			"lexicon column types must be: \"seq\" int4, \"word\" text, \"stdword\" text, and \"token\" int4")));
		return -1;
	}
	return 0;
}

/*
 * Resolve a user-supplied table name through PostgreSQL's catalog (respecting
 * search_path, quoting rules, etc.) and return a schema-qualified, properly
 * quoted identifier safe for embedding in SQL strings.  Returns NULL if the
 * relation does not exist or the name cannot be parsed.
 */
char *
resolve_and_quote_tabname(const char *tabname)
{
	List *names;
	RangeVar *rv;
	Oid relid;
	char *relname;
	char *nspname;

#if PG_VERSION_NUM >= 160000
	names = stringToQualifiedNameList(tabname, NULL);
#else
	names = stringToQualifiedNameList(tabname);
#endif
	if (!names)
		return NULL;

	rv = makeRangeVarFromNameList(names);
	relid = RangeVarGetRelid(rv, NoLock, true); /* missing_ok */

	if (!OidIsValid(relid))
		return NULL;

	relname = get_rel_name(relid);
	nspname = get_namespace_name(get_rel_namespace(relid));

	if (!relname || !nspname)
		return NULL;

	return psprintf("%s.%s", quote_identifier(nspname), quote_identifier(relname));
}

static int
load_lex(LEXICON *lex, char *tab)
{
	SPIPlanPtr SPIplan;
	Portal SPIportal;
	bool moredata = TRUE;
#ifdef DEBUG
	struct timeval t1, t2;
	double elapsed;
#endif
	char *sql;
	int ntuples;
	int total_tuples = 0;
	lex_columns_t lex_columns = {.seq = -1, .word = -1, .stdword = -1, .token = -1};
	int status = 0;

	DBG("start load_lex\n");
	SET_TIME(t1);

	if (!tab || !strlen(tab))
	{
		ereport(NOTICE, (errmsg("lexicon table name is empty")));
		return -1;
	}
	{
		char *safe_tab = resolve_and_quote_tabname(tab);
		if (!safe_tab)
		{
			ereport(NOTICE, (errmsg("lexicon table \"%s\" does not exist", tab)));
			return -1;
		}
		/*
		 * The parser treats lexicon definition load order as priority, so the
		 * order this query returns is semantic, not cosmetic.  Ordering by id
		 * made that priority depend on physical row order, which differs
		 * between extension install paths and platforms: with E/SINGLE ahead
		 * of E/DIRECT, "ONE E PIMA" standardizes to house number "1 E" instead
		 * of house number "1" with predirection EAST.  Order by the documented
		 * lexicon columns instead, which are the same everywhere.
		 */
		sql = psprintf("select seq, word, stdword, token from %s order by word, seq, token, stdword", safe_tab);
	}

	SPIplan = SPI_prepare(sql, 0, NULL);
	if (!SPIplan)
	{
		ereport(NOTICE, (errmsg("could not prepare lexicon query: %s", sql)));
		return -1;
	}

	SPIportal = SPI_cursor_open(NULL, SPIplan, NULL, NULL, true);
	if (!SPIportal)
	{
		ereport(NOTICE, (errmsg("could not open lexicon cursor: %s", sql)));
		return -1;
	}

	while (moredata == TRUE && status == 0)
	{
		SPITupleTable *tuptable;

		SPI_cursor_fetch(SPIportal, TRUE, TUPLIMIT);
		tuptable = SPI_tuptable;
		if (!tuptable)
		{
			ereport(NOTICE, (errmsg("lexicon cursor returned no tuple table")));
			status = -1;
			break;
		}

		if (lex_columns.seq == -1)
			status = fetch_lex_columns(tuptable, &lex_columns);

		ntuples = SPI_processed;
		total_tuples += ntuples;

		if (status == 0 && ntuples > 0)
		{
			TupleDesc tupdesc = tuptable->tupdesc;

			for (int t = 0; t < ntuples; t++)
			{
				HeapTuple tuple = tuptable->vals[t];
				int seq;
				int token;
				char *word;
				char *stdword;

				if (!get_tuple_int32(
					tuple, tupdesc, lex_columns.seq, "lexicon column \"seq\" contains NULL", &seq))
				{
					status = -1;
					break;
				}
				word = SPI_getvalue(tuple, tupdesc, lex_columns.word);
				if (!word)
				{
					ereport(NOTICE, (errmsg("lexicon column \"word\" contains NULL")));
					status = -1;
					break;
				}
				stdword = SPI_getvalue(tuple, tupdesc, lex_columns.stdword);
				if (!stdword)
				{
					ereport(NOTICE, (errmsg("lexicon column \"stdword\" contains NULL")));
					status = -1;
					break;
				}
				if (!get_tuple_int32(tuple,
						     tupdesc,
						     lex_columns.token,
						     "lexicon column \"token\" contains NULL",
						     &token))
				{
					status = -1;
					break;
				}
				if (lex_add_entry(lex, seq, word, stdword, token) != TRUE)
				{
					ereport(NOTICE,
						(errmsg("could not add lexicon entry \"%s\" (token %d)", word, token)));
					status = -1;
					break;
				}
			}
		}
		else if (status == 0)
		{
			moredata = FALSE;
		}

		SPI_freetuptable(tuptable);
	}

	SPI_cursor_close(SPIportal);
	if (status != 0)
		return status;

	SET_TIME(t2);
	ELAPSED_T(t1, t2);
	DBG("Time to read %i lexicon records: %.1f ms.", total_tuples, elapsed);

	(void)total_tuples;
	return 0;
}

static int
fetch_rules_columns(SPITupleTable *tuptable, rules_columns_t *rules_cols)
{
	int err = 0;
	(void)tuptable;
	FETCH_COL(rules_cols, rule, "rule");
	if (err)
	{
		ereport(NOTICE, (errmsg("rules queries must return column \"rule\"")));
		return -1;
	}
	CHECK_TYP(rules_cols, rule, TEXTOID);
	if (err)
	{
		ereport(NOTICE, (errmsg("rules column type must be: \"rule\" text")));
		return -1;
	}
	return 0;
}

static int64
parse_rule_id(const char *id_str)
{
	char *end;
	long long val;

	if (!id_str)
		return -1;

	while (isspace((unsigned char)*id_str))
		id_str++;
	if (*id_str == '\0')
		return -1;

	errno = 0;
	val = strtoll(id_str, &end, 10);
	if (errno == ERANGE || end == id_str)
		return -1;
	if (*end == '.')
	{
		end++;
		if (*end != '0')
			return -1;
		while (*end == '0')
			end++;
	}
	while (isspace((unsigned char)*end))
		end++;
	if (*end != '\0')
		return -1;

	return (int64)val;
}

static int
load_rules(RULES *rules, char *tab)
{
	int ret;
	SPIPlanPtr SPIplan;
	Portal SPIportal;
	bool moredata = TRUE;
#ifdef DEBUG
	struct timeval t1, t2;
	double elapsed;
#endif
	char *sql;
	int rule_arr[MAX_RULE_LENGTH];
	int ntuples;
	int total_tuples = 0;
	rules_columns_t rules_columns = {.rule = -1};
	int status = 0;

	DBG("start load_rules\n");
	SET_TIME(t1);

	if (!tab || !strlen(tab))
	{
		ereport(NOTICE, (errmsg("rules table name is empty")));
		return -1;
	}
	{
		char *safe_tab = resolve_and_quote_tabname(tab);
		if (!safe_tab)
		{
			ereport(NOTICE, (errmsg("rules table \"%s\" does not exist", tab)));
			return -1;
		}
		sql = psprintf("SELECT r.id::text AS rule_id, r.rule FROM %s AS r ORDER BY r.id", safe_tab);
	}

	SPIplan = SPI_prepare(sql, 0, NULL);
	if (!SPIplan)
	{
		ereport(NOTICE, (errmsg("could not prepare rules query: %s", sql)));
		return -1;
	}

	SPIportal = SPI_cursor_open(NULL, SPIplan, NULL, NULL, true);
	if (!SPIportal)
	{
		ereport(NOTICE, (errmsg("could not open rules cursor: %s", sql)));
		return -1;
	}

	while (moredata == TRUE && status == 0)
	{
		SPITupleTable *tuptable;

		SPI_cursor_fetch(SPIportal, TRUE, TUPLIMIT);
		tuptable = SPI_tuptable;
		if (!tuptable)
		{
			ereport(NOTICE, (errmsg("rules cursor returned no tuple table")));
			status = -1;
			break;
		}

		if (rules_columns.rule == -1)
			status = fetch_rules_columns(tuptable, &rules_columns);

		ntuples = SPI_processed;

		if (status == 0 && ntuples > 0)
		{
			TupleDesc tupdesc = tuptable->tupdesc;

			for (int t = 0; t < ntuples; t++)
			{
				int nr;
				int prev_count;
				HeapTuple tuple = tuptable->vals[t];
				char *id_str = SPI_getvalue(tuple, tupdesc, 1);
				int64 rule_id = parse_rule_id(id_str);
				char *rule;

				if (id_str)
					pfree(id_str);
				rule = SPI_getvalue(tuple, tupdesc, rules_columns.rule);

				if (!rule)
				{
					ereport(NOTICE, (errmsg("rules table \"%s\" contains a NULL rule", tab)));
					status = -1;
					break;
				}
				nr = parse_rule(rule, rule_arr);
				if (nr == -1)
				{
					ereport(NOTICE, (errmsg("rule exceeds %d terms", MAX_RULE_LENGTH)));
					status = -1;
					break;
				}
				if (nr == -2)
				{
					ereport(NOTICE,
						(errmsg("invalid integer token in rule %d: %s",
							total_tuples + t + 1,
							rule)));
					status = -1;
					break;
				}
				prev_count = rules->rule_number;
				ret = rules_add_rule(rules, nr, rule_arr);
				if (ret != 0)
				{
					ereport(
					    NOTICE,
					    (errmsg(
						"invalid rule %d (error %d): %s", total_tuples + t + 1, ret, rule)));
					status = -1;
					break;
				}
				if (rules->rule_number > prev_count)
					rules_set_last_rule_id(rules, rule_id);
			}
		}
		else if (status == 0)
		{
			moredata = FALSE;
		}

		SPI_freetuptable(tuptable);
		total_tuples += ntuples;
	}

	SPI_cursor_close(SPIportal);
	if (status != 0)
		return status;

	ret = rules_ready(rules);
	if (ret != 0)
	{
		ereport(NOTICE, (errmsg("could not finalize rules table (error %d)", ret)));
		return -1;
	}

	SET_TIME(t2);
	ELAPSED_T(t1, t2);
	DBG("Time to read %i rule records: %.1f ms.", total_tuples, elapsed);

	(void)total_tuples;
	return 0;
}
