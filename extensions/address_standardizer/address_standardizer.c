#include "postgres.h"
#include "fmgr.h"
#include "funcapi.h"
#include "catalog/pg_type.h"
#include "utils/memutils.h"
#include "executor/spi.h"
#include "utils/builtins.h"

#undef DEBUG
// #define DEBUG 1

#include "pagc_api.h"
#include "pagc_std_api.h"
#include "std_pg_hash.h"
#include "parseaddress-api.h"

#ifdef PG_MODULE_MAGIC
PG_MODULE_MAGIC;
#endif

Datum standardize_address(PG_FUNCTION_ARGS);
Datum standardize_address1(PG_FUNCTION_ARGS);

/*
 * parseaddress() rewrites its input buffer, so hand it a private copy.
 */
static ADDRESS *
parse_address_input(const char *raw_address)
{
	char *parse_input = raw_address ? pstrdup(raw_address) : NULL;
	ADDRESS *parsed_address = parse_address_cstring(parse_input);

	if (parse_input)
		pfree(parse_input);
	return parsed_address;
}

static ADDRESS *
parse_single_address(const char *raw_address, char **micro_out, StringInfo macro_out)
{
	ADDRESS *paddr = parse_address_input(raw_address);

	if (paddr->street2)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("standardize_address cannot standardize an intersection")));
	if (!paddr->address1)
		ereport(ERROR,
			(errcode(ERRCODE_INVALID_PARAMETER_VALUE),
			 errmsg("standardize_address could not parse the address into components")));

	*micro_out = pstrdup(paddr->address1);
	if (macro_out)
	{
		if (paddr->city)
			appendStringInfo(macro_out, "%s,", paddr->city);
		if (paddr->st)
			appendStringInfo(macro_out, "%s,", paddr->st);
		if (paddr->zip)
			appendStringInfo(macro_out, "%s,", paddr->zip);
		if (paddr->cc)
			appendStringInfo(macro_out, "%s,", paddr->cc);
	}
	return paddr;
}

static Datum
build_stdaddr_datum(AttInMetadata *attinmeta, STDADDR *stdaddr)
{
	char **values = (char **)palloc0(16 * sizeof(char *));
	HeapTuple tuple;

	if (stdaddr)
	{
		values[0] = stdaddr->building ? pstrdup(stdaddr->building) : NULL;
		values[1] = stdaddr->house_num ? pstrdup(stdaddr->house_num) : NULL;
		values[2] = stdaddr->predir ? pstrdup(stdaddr->predir) : NULL;
		values[3] = stdaddr->qual ? pstrdup(stdaddr->qual) : NULL;
		values[4] = stdaddr->pretype ? pstrdup(stdaddr->pretype) : NULL;
		values[5] = stdaddr->name ? pstrdup(stdaddr->name) : NULL;
		values[6] = stdaddr->suftype ? pstrdup(stdaddr->suftype) : NULL;
		values[7] = stdaddr->sufdir ? pstrdup(stdaddr->sufdir) : NULL;
		values[8] = stdaddr->ruralroute ? pstrdup(stdaddr->ruralroute) : NULL;
		values[9] = stdaddr->extra ? pstrdup(stdaddr->extra) : NULL;
		values[10] = stdaddr->city ? pstrdup(stdaddr->city) : NULL;
		values[11] = stdaddr->state ? pstrdup(stdaddr->state) : NULL;
		values[12] = stdaddr->country ? pstrdup(stdaddr->country) : NULL;
		values[13] = stdaddr->postcode ? pstrdup(stdaddr->postcode) : NULL;
		values[14] = stdaddr->box ? pstrdup(stdaddr->box) : NULL;
		values[15] = stdaddr->unit ? pstrdup(stdaddr->unit) : NULL;
	}

	tuple = BuildTupleFromCStrings(attinmeta, values);
	stdaddr_free(stdaddr);
	return HeapTupleGetDatum(tuple);
}

/*
 * The signature for standardize_address follows. The lextab, gaztab and
 * rultab should not change once the reference has been standardized and
 * the same tables must be used for a geocode request as were used on the
 * reference set or the matching will get degregated.
 *
 *   select * from standardize_address(
 *       lextab text,  -- name of table of view
 *       gaztab text,  -- name of table or view
 *       rultab text,  -- name of table or view
 *       micro text,   -- '123 main st'
 *       macro text);  -- 'boston ma 01002'
 *
 * If you want to standardize a whole table then call it like:
 *
 *   insert into stdaddr (...)
 *       select (std).* from (
 *           select standardize_address(
 *               'lextab', 'gaztab', 'rultab', micro, marco) as std
 *             from table_to_standardize) as foo;
 *
 * The structure of the lextab and gaztab tables of views must be:
 *
 *    seq int4
 *    word text
 *    stdword text
 *    token int4
 *
 * the rultab table or view must have columns:
 *
 *    rule text
 */
PG_FUNCTION_INFO_V1(standardize_address);

Datum
standardize_address(PG_FUNCTION_ARGS)
{
	TupleDesc tuple_desc;
	AttInMetadata *attinmeta;
	STANDARDIZER *std;
	char *lextab;
	char *gaztab;
	char *rultab;
	char *micro;
	char *macro;
	STDADDR *stdaddr;

	DBG("Start standardize_address");

	lextab = text_to_cstring(PG_GETARG_TEXT_P(0));
	gaztab = text_to_cstring(PG_GETARG_TEXT_P(1));
	rultab = text_to_cstring(PG_GETARG_TEXT_P(2));
	micro = text_to_cstring(PG_GETARG_TEXT_P(3));
	macro = text_to_cstring(PG_GETARG_TEXT_P(4));

	DBG("calling RelationNameGetTupleDesc");
	if (get_call_result_type(fcinfo, NULL, &tuple_desc) != TYPEFUNC_COMPOSITE)
		ereport(ERROR,
			(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			 errmsg("function returning record called in context that cannot accept type record")));
	BlessTupleDesc(tuple_desc);
	attinmeta = TupleDescGetAttInMetadata(tuple_desc);

	DBG("calling GetStdUsingFCInfo(fcinfo, '%s', '%s', '%s')", lextab, gaztab, rultab);
	std = GetStdUsingFCInfo(fcinfo, lextab, gaztab, rultab);
	if (!std)
		ereport(ERROR, (errcode(ERRCODE_INTERNAL_ERROR), errmsg("could not create address standardizer")));

	DBG("calling std_standardize_mm('%s', '%s')", micro, macro);
	stdaddr = std_standardize_mm(std, micro, macro, 0);

	DBG("returning standardized result");
	PG_RETURN_DATUM(build_stdaddr_datum(attinmeta, stdaddr));
}

PG_FUNCTION_INFO_V1(standardize_address1);

Datum
standardize_address1(PG_FUNCTION_ARGS)
{
	TupleDesc tuple_desc;
	AttInMetadata *attinmeta;
	STANDARDIZER *std;
	char *lextab;
	char *gaztab;
	char *rultab;
	char *addr;
	char *micro;
	StringInfo macro = makeStringInfo();
	STDADDR *stdaddr;
	ADDRESS *paddr;

	DBG("Start standardize_address");

	lextab = text_to_cstring(PG_GETARG_TEXT_P(0));
	gaztab = text_to_cstring(PG_GETARG_TEXT_P(1));
	rultab = text_to_cstring(PG_GETARG_TEXT_P(2));
	addr = text_to_cstring(PG_GETARG_TEXT_P(3));

	DBG("calling RelationNameGetTupleDesc");
	if (get_call_result_type(fcinfo, NULL, &tuple_desc) != TYPEFUNC_COMPOSITE)
		ereport(ERROR,
			(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			 errmsg("function returning record called in context that cannot accept type record")));
	BlessTupleDesc(tuple_desc);
	attinmeta = TupleDescGetAttInMetadata(tuple_desc);

	paddr = parse_single_address(addr, &micro, macro);
	(void)paddr;

	DBG("calling GetStdUsingFCInfo(fcinfo, '%s', '%s', '%s')", lextab, gaztab, rultab);
	std = GetStdUsingFCInfo(fcinfo, lextab, gaztab, rultab);
	if (!std)
		ereport(ERROR, (errcode(ERRCODE_INTERNAL_ERROR), errmsg("could not create address standardizer")));

	DBG("calling std_standardize_mm('%s', '%s')", micro, macro->data);
	stdaddr = std_standardize_mm(std, micro, macro->data, 0);

	DBG("returning standardized result");
	PG_RETURN_DATUM(build_stdaddr_datum(attinmeta, stdaddr));
}
