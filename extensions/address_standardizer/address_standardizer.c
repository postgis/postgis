#include "postgres.h"
#include "fmgr.h"
#include "funcapi.h"
#include "catalog/pg_type.h"
#include "utils/memutils.h"
#include "executor/spi.h"
#include "utils/builtins.h"
#include "utils/json.h"

#undef DEBUG
// #define DEBUG 1

#include "pagc_api.h"
#include "pagc_std_api.h"
#include "std_pg_hash.h"
#include "parseaddress-api.h"

#ifdef PG_MODULE_MAGIC
PG_MODULE_MAGIC;
#endif

Datum debug_standardize_address(PG_FUNCTION_ARGS);
Datum standardize_address(PG_FUNCTION_ARGS);
Datum standardize_address1(PG_FUNCTION_ARGS);

static void
append_json_string(StringInfo buf, const char *str)
{
	if (!str)
	{
		appendStringInfoString(buf, "null");
		return;
	}
	escape_json(buf, str);
}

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

static void
append_stdaddr_json_field(StringInfo result, const char *name, const char *value, bool *need_comma)
{
	if (*need_comma)
		appendStringInfoChar(result, ',');
	appendStringInfo(result, "\"%s\": ", name);
	append_json_string(result, value);
	*need_comma = true;
}

static void
append_debug_stdaddr_json(StringInfo result, const STDADDR *stdaddr)
{
	bool need_comma = false;

	appendStringInfoString(result, ",\"stdaddr\": {");
	if (stdaddr)
	{
		append_stdaddr_json_field(result, "building", stdaddr->building, &need_comma);
		append_stdaddr_json_field(result, "house_num", stdaddr->house_num, &need_comma);
		append_stdaddr_json_field(result, "predir", stdaddr->predir, &need_comma);
		append_stdaddr_json_field(result, "qual", stdaddr->qual, &need_comma);
		append_stdaddr_json_field(result, "pretype", stdaddr->pretype, &need_comma);
		append_stdaddr_json_field(result, "name", stdaddr->name, &need_comma);
		append_stdaddr_json_field(result, "suftype", stdaddr->suftype, &need_comma);
		append_stdaddr_json_field(result, "sufdir", stdaddr->sufdir, &need_comma);
		append_stdaddr_json_field(result, "ruralroute", stdaddr->ruralroute, &need_comma);
		append_stdaddr_json_field(result, "extra", stdaddr->extra, &need_comma);
		append_stdaddr_json_field(result, "city", stdaddr->city, &need_comma);
		append_stdaddr_json_field(result, "state", stdaddr->state, &need_comma);
		append_stdaddr_json_field(result, "country", stdaddr->country, &need_comma);
		append_stdaddr_json_field(result, "postcode", stdaddr->postcode, &need_comma);
		append_stdaddr_json_field(result, "box", stdaddr->box, &need_comma);
		append_stdaddr_json_field(result, "unit", stdaddr->unit, &need_comma);
	}
	appendStringInfoChar(result, '}');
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
 *       rultab text,  -- name of table of view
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
PG_FUNCTION_INFO_V1(debug_standardize_address);

Datum
debug_standardize_address(PG_FUNCTION_ARGS)
{
	STANDARDIZER *std;
	char *lextab;
	char *gaztab;
	char *rultab;
	char *micro;
	StringInfo macro = makeStringInfo();
	STDADDR *stdaddr;
	STAND_PARAM *ms;
	StringInfo result = makeStringInfo();

	elog(DEBUG2, "Start %s", __func__);
	appendStringInfoChar(result, '{');

	lextab = text_to_cstring(PG_GETARG_TEXT_P(0));
	gaztab = text_to_cstring(PG_GETARG_TEXT_P(1));
	rultab = text_to_cstring(PG_GETARG_TEXT_P(2));
	micro = text_to_cstring(PG_GETARG_TEXT_P(3));

	if ((PG_NARGS() > 4) && (!PG_ARGISNULL(4)))
		appendStringInfoString(macro, text_to_cstring(PG_GETARG_TEXT_P(4)));
	else
		(void)parse_single_address(micro, &micro, macro);

	appendStringInfoString(result, "\"micro\":");
	append_json_string(result, micro);
	appendStringInfoString(result, ",\"macro\":");
	append_json_string(result, macro->data);
	appendStringInfoChar(result, ',');

	std = GetStdUsingFCInfo(fcinfo, lextab, gaztab, rultab);
	if (!std)
		ereport(ERROR, (errcode(ERRCODE_INTERNAL_ERROR), errmsg("could not create address standardizer")));

	elog(DEBUG2, "%s: calling std_standardize_mm('%s', '%s')", __func__, micro, macro->data);
	stdaddr = std_standardize_mm(std, micro, macro->data, 0);

	ms = std->misc_stand;
	elog(DEBUG2, "%s back from fetch_stdaddr", __func__);

	elog(DEBUG2, "Input tokenization candidates:\n");
	appendStringInfoString(result, "\"input_tokens\":[");
	if (ms)
	{
		int started = 0;

		for (int lex_pos = FIRST_LEX_POS; lex_pos < ms->LexNum; lex_pos++)
		{
			for (DEF *def = ms->lex_vector[lex_pos].DefList; def != NULL; def = def->Next)
			{
				const char *stdword = def->Protect ? ms->lex_vector[lex_pos].Text : def->Standard;
				const char *in_tok = in_symb_name(def->Type);

				if (started > 0)
					appendStringInfoChar(result, ',');
				appendStringInfo(result, "{\"pos\": %u,\"word\":", lex_pos);
				append_json_string(result, ms->lex_vector[lex_pos].Text);
				appendStringInfoString(result, ",\"stdword\":");
				append_json_string(result, stdword);
				appendStringInfoString(result, ",\"token\":");
				append_json_string(result, in_tok);
				appendStringInfo(result, ",\"token-code\": %u}", def->Type);
				elog(DEBUG2,
				     "\t(%d) stdword: %s, tok: %d (%s)\n",
				     lex_pos,
				     stdword ? stdword : "",
				     def->Type,
				     in_tok ? in_tok : "UNKNOWN");
				started++;
			}
		}
	}
	appendStringInfoChar(result, ']');

	appendStringInfoString(result, ", \"rules\":[");
	if (ms && stdaddr && ms->stz_info && ms->stz_info->stz_list_size > 0)
	{
		STZ_PARAM *stz_info = ms->stz_info;
		int n = stz_info->stz_list_size;
		STZ **stz_list = stz_info->stz_array;
		StringInfoData rule_in;
		StringInfoData rule_out;
		StringInfoData rule_stub;
		StringInfo sql;
		SPIPlanPtr plan;
		Oid argtypes[1] = {CSTRINGOID};
		char *safe_rultab;

		initStringInfo(&rule_in);
		initStringInfo(&rule_out);
		initStringInfo(&rule_stub);
		sql = makeStringInfo();
		safe_rultab = resolve_and_quote_tabname(rultab);
		if (!safe_rultab)
			ereport(
			    ERROR,
			    (errcode(ERRCODE_UNDEFINED_TABLE), errmsg("rules table \"%s\" does not exist", rultab)));
		appendStringInfo(
		    sql, "SELECT id::bigint, rule FROM %s WHERE rule LIKE $1::varchar ORDER BY id", safe_rultab);

		if (SPI_connect() != SPI_OK_CONNECT)
			ereport(ERROR, (errcode(ERRCODE_INTERNAL_ERROR), errmsg("could not connect to SPI manager")));

		plan = SPI_prepare(sql->data, 1, argtypes);
		if (!plan)
		{
			SPI_finish();
			ereport(ERROR,
				(errcode(ERRCODE_INTERNAL_ERROR),
				 errmsg("could not prepare rules lookup query (SPI error %d)", SPI_result)));
		}

		for (int stz_no = 0; stz_no < n; stz_no++)
		{
			STZ *cur_stz = stz_list[stz_no];
			int started = 0;
			bool sparse = false;
			Datum values[1];
			int spi_result;

			if (stz_no > 0)
				appendStringInfoChar(result, ',');
			resetStringInfo(&rule_in);
			resetStringInfo(&rule_out);

			elog(DEBUG2, "Raw standardization %d with score %f:\n", stz_no, cur_stz->score);
			appendStringInfo(result,
					 "{\"score\": %f,\"raw_score\": %f,\"no\": %d,\"rule_tokens\":[",
					 cur_stz->score,
					 cur_stz->raw_score,
					 stz_no);

			for (int lex_pos = FIRST_LEX_POS; lex_pos < ms->LexNum; lex_pos++)
			{
				DEF *def = cur_stz->definitions[lex_pos];
				SYMB k2 = cur_stz->output[lex_pos];
				const char *in_tok;
				const char *out_tok;
				const char *mapped_word;

				if (!def)
				{
					sparse = true;
					if (k2 == FAIL)
						break;
					continue;
				}
				if (k2 == FAIL)
					sparse = true;

				in_tok = in_symb_name(def->Type);
				out_tok = (k2 == FAIL) ? "NONE" : out_symb_name(k2);
				mapped_word = def->Protect ? ms->lex_vector[lex_pos].Text : def->Standard;

				if (started > 0)
				{
					appendStringInfoChar(result, ',');
					appendStringInfoChar(&rule_out, ' ');
					appendStringInfoChar(&rule_in, ' ');
				}
				appendStringInfo(&rule_in, "%d", def->Type);
				appendStringInfo(&rule_out, "%d", k2);

				appendStringInfo(result,
						 "{\"pos\": %u,\"input-token-code\": %d,\"input-token\": ",
						 lex_pos,
						 def->Type);
				append_json_string(result, in_tok);
				appendStringInfoString(result, ",\"input-word\": ");
				append_json_string(result, ms->lex_vector[lex_pos].Text);
				appendStringInfoString(result, ",\"mapped-word\": ");
				append_json_string(result, mapped_word);
				appendStringInfo(result, ",\"output-token-code\": %d,\"output-token\": ", k2);
				append_json_string(result, out_tok);
				appendStringInfoChar(result, '}');
				elog(DEBUG2,
				     "\t(%d) Input %d (%s) text %s mapped to output %d (%s)\n",
				     lex_pos,
				     def->Type,
				     in_tok ? in_tok : "UNKNOWN",
				     mapped_word ? mapped_word : "",
				     k2,
				     out_tok ? out_tok : "UNKNOWN");
				started++;
				if (k2 == FAIL)
					break;
			}

			appendStringInfoChar(result, ']');
			if (sparse)
			{
				appendStringInfoString(
				    result, ", \"rule_stub_string\": null, \"rule_id\": null, \"rule_string\": null");
			}
			else
			{
				resetStringInfo(&rule_stub);
				appendStringInfo(&rule_stub, "%s -1 %s -1 %%", rule_in.data, rule_out.data);
				appendStringInfoString(result, ", \"rule_stub_string\": ");
				append_json_string(result, rule_stub.data);

				values[0] = CStringGetDatum(rule_stub.data);
				spi_result = SPI_execute_plan(plan, values, NULL, true, 1);
				if (spi_result != SPI_OK_SELECT)
					ereport(ERROR,
						(errcode(ERRCODE_INTERNAL_ERROR),
						 errmsg("unexpected SPI return code %d while querying rules table",
							spi_result)));

				elog(DEBUG2,
				     "%s: query success, sql: %s, parameter: %s",
				     __func__,
				     sql->data,
				     rule_stub.data);

				if (SPI_processed > 0 && SPI_tuptable != NULL)
				{
					bool isnull;
					Datum datrul =
					    SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 1, &isnull);

					if (isnull)
					{
						SPI_freetuptable(SPI_tuptable);
						ereport(ERROR,
							(errcode(ERRCODE_NULL_VALUE_NOT_ALLOWED),
							 errmsg("rules table lookup returned NULL id")));
					}
					appendStringInfo(result, ", \"rule_id\": " INT64_FORMAT, DatumGetInt64(datrul));
					datrul =
					    SPI_getbinval(SPI_tuptable->vals[0], SPI_tuptable->tupdesc, 2, &isnull);
					appendStringInfoString(result, ", \"rule_string\": ");
					if (isnull)
						appendStringInfoString(result, "null");
					else
					{
						char *matched = TextDatumGetCString(datrul);

						append_json_string(result, matched);
						pfree(matched);
					}
					SPI_freetuptable(SPI_tuptable);
				}
				else
				{
					elog(DEBUG2,
					     "%s: no match found for, sql: %s, parameter: %s",
					     __func__,
					     sql->data,
					     rule_stub.data);
					appendStringInfoString(result, ", \"rule_id\": -1");
				}
			}

			appendStringInfoChar(result, '}');
		}
		SPI_finish();
	}
	appendStringInfoChar(result, ']');
	elog(DEBUG2, "%s: setup values json", __func__);
	append_debug_stdaddr_json(result, stdaddr);
	stdaddr_free(stdaddr);
	appendStringInfoChar(result, '}');
	PG_RETURN_TEXT_P(cstring_to_text_with_len(result->data, result->len));
}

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
