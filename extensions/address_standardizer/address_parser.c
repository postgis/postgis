#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "postgres.h"
#include "fmgr.h"
#include "funcapi.h"
#include "catalog/pg_type.h"
#include "utils/builtins.h"

#include "parseaddress-api.h"
#include <string.h>

#undef DEBUG
// #define DEBUG 1

#ifdef DEBUG
#define DBG(format, arg...) elog(NOTICE, format, ##arg)
#else
#define DBG(format, arg...) \
	do \
	{ \
		; \
	} while (0)
#endif

Datum parse_address(PG_FUNCTION_ARGS);

PG_FUNCTION_INFO_V1(parse_address);

Datum
parse_address(PG_FUNCTION_ARGS)
{
	TupleDesc tupdesc;
	AttInMetadata *attinmeta;
	ADDRESS *paddr;
	char *str;
	char **values;
	HeapTuple tuple;

	DBG("Start standardize_address");

	str = text_to_cstring(PG_GETARG_TEXT_P(0));

	DBG("str='%s'", str);

	if (get_call_result_type(fcinfo, NULL, &tupdesc) != TYPEFUNC_COMPOSITE)
		ereport(ERROR,
			(errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
			 errmsg("function returning record called in context that cannot accept type record")));
	BlessTupleDesc(tupdesc);
	attinmeta = TupleDescGetAttInMetadata(tupdesc);

	paddr = parse_address_cstring(str);

	DBG("setup values array for natts=%d", tupdesc->natts);
	values = (char **)palloc(9 * sizeof(char *));
	values[0] = paddr->num;
	values[1] = paddr->street;
	values[2] = paddr->street2;
	values[3] = paddr->address1;
	values[4] = paddr->city;
	values[5] = paddr->st;
	values[6] = paddr->zip;
	values[7] = paddr->zipplus;
	values[8] = paddr->cc;

	DBG("calling heap_form_tuple");
	tuple = BuildTupleFromCStrings(attinmeta, values);

	DBG("returning parsed address result");
	PG_RETURN_DATUM(HeapTupleGetDatum(tuple));
}
