/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Read Mapbox Vector Tile 2.x features in tile or map coordinates. */

#include <math.h>

#include "postgres.h"
#include "funcapi.h"
#include "miscadmin.h"
#include "mvt.h"

#ifdef HAVE_LIBPROTOBUF
#include "common/shortest_dec.h"
#include "mb/pg_wchar.h"
#include "utils/jsonb.h"
#include "utils/numeric.h"
#include "utils/memutils.h"
#include "mvt_decode.h"

typedef struct {
	VectorTile__Tile *tile;
	size_t layer;
	size_t feature;
	bool has_bounds;
	GBOX bounds;
	int32_t srid;
} MVTReader;

static void
mvt_pg_check_interrupt(void)
{ CHECK_FOR_INTERRUPTS(); }

static Numeric
mvt_number(const char *str)
{
	return DatumGetNumeric(
	    DirectFunctionCall3(numeric_in, CStringGetDatum(str), ObjectIdGetDatum(InvalidOid), Int32GetDatum(-1)));
}

static Numeric
mvt_unsigned(uint64_t n)
{ return n <= PG_INT64_MAX ? int64_to_numeric((int64)n) : mvt_number(psprintf(UINT64_FORMAT, (uint64)n)); }

static void
mvt_convert_string(ProtobufCBinaryData *field)
{
	char *str = (char *)field->data;
	char *converted;

	if (!field->len)
		return;
	if (GetDatabaseEncoding() == PG_SQL_ASCII)
	{
		pg_verify_mbstr(PG_UTF8, str, field->len, false);
		return;
	}
	/* PostgreSQL checks the full byte span, including embedded NULs. */
	converted = pg_any_to_server(str, field->len, PG_UTF8);
	if (converted != str)
	{
		pfree(str);
		field->data = (uint8_t *)converted;
		field->len = strlen(converted);
	}
}

/* Validate and convert each dictionary entry once before emitting any rows. */
static void
mvt_convert_strings(VectorTile__Tile *tile)
{
	for (size_t i = 0; i < tile->n_layers; i++)
	{
		VectorTile__Tile__Layer *layer = tile->layers[i];
		CHECK_FOR_INTERRUPTS();
		mvt_convert_string(&layer->name);
		for (size_t j = 0; j < layer->n_keys; j++)
		{
			if ((j & 4095) == 0)
				CHECK_FOR_INTERRUPTS();
			mvt_convert_string(&layer->keys[j]);
		}
		for (size_t j = 0; j < layer->n_values; j++)
		{
			VectorTile__Tile__Value *value = layer->values[j];
			if ((j & 4095) == 0)
				CHECK_FOR_INTERRUPTS();
			if (value->test_oneof_case == VECTOR_TILE__TILE__VALUE__TEST_ONEOF_STRING_VALUE)
				mvt_convert_string(&value->string_value);
		}
	}
}

static char *
mvt_string_data(ProtobufCBinaryData field)
{ return field.len ? (char *)field.data : ""; }

static Jsonb *
mvt_properties(const VectorTile__Tile__Layer *layer, const VectorTile__Tile__Feature *feature)
{
#if PG_VERSION_NUM >= 190000
	JsonbInState state = {0};
#else
	JsonbParseState *state = NULL;
#endif
	const char *err = NULL;

	if (!mvt_validate_feature_tags(layer, feature, mvt_pg_check_interrupt, &err))
		ereport(ERROR, (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("ST_FromMVT: %s", err)));

	pushJsonbValue(&state, WJB_BEGIN_OBJECT, NULL);
	for (size_t i = 0; i < feature->n_tags; i += 2)
	{
		uint32_t key = feature->tags[i], value = feature->tags[i + 1];
		VectorTile__Tile__Value *v;
		JsonbValue item;

		if ((i & 4095) == 0)
			CHECK_FOR_INTERRUPTS();
		item.type = jbvString;
		item.val.string.val = mvt_string_data(layer->keys[key]);
		item.val.string.len = layer->keys[key].len;
		pushJsonbValue(&state, WJB_KEY, &item);
		v = layer->values[value];
		item.type = jbvNumeric;
		switch (v->test_oneof_case)
		{
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_STRING_VALUE:
			item.type = jbvString;
			item.val.string.val = mvt_string_data(v->string_value);
			item.val.string.len = v->string_value.len;
			break;
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_BOOL_VALUE:
			item.type = jbvBool;
			item.val.boolean = v->bool_value;
			break;
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_INT_VALUE:
			item.val.numeric = int64_to_numeric(v->int_value);
			break;
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_SINT_VALUE:
			item.val.numeric = int64_to_numeric(v->sint_value);
			break;
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_UINT_VALUE:
			item.val.numeric = mvt_unsigned(v->uint_value);
			break;
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_FLOAT_VALUE:
			item.val.numeric = mvt_number(float_to_shortest_decimal(v->float_value));
			break;
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_DOUBLE_VALUE:
			item.val.numeric = mvt_number(double_to_shortest_decimal(v->double_value));
			break;
		default:
			elog(ERROR, "ST_FromMVT: missing property value");
		}
		pushJsonbValue(&state, WJB_VALUE, &item);
	}
#if PG_VERSION_NUM >= 190000
	pushJsonbValue(&state, WJB_END_OBJECT, NULL);
	return JsonbValueToJsonb(state.result);
#else
	return JsonbValueToJsonb(pushJsonbValue(&state, WJB_END_OBJECT, NULL));
#endif
}
#endif

PG_FUNCTION_INFO_V1(ST_FromMVT);
Datum
ST_FromMVT(PG_FUNCTION_ARGS)
{
#ifndef HAVE_LIBPROTOBUF
	elog(ERROR, "ST_FromMVT: Compiled without protobuf-c support");
	PG_RETURN_NULL();
#else
	FuncCallContext *funcctx;
	MVTReader *reader;

	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext old;
		bytea *data;
		GBOX gbox = {0};
		int32_t srid = SRID_UNKNOWN;
		bool has_bounds = false;

		funcctx = SRF_FIRSTCALL_INIT();
		if (PG_ARGISNULL(0))
			SRF_RETURN_DONE(funcctx);

		if (PG_NARGS() > 1 && !PG_ARGISNULL(1))
		{
			GSERIALIZED *gs_bounds = PG_GETARG_GSERIALIZED_P(1);
			LWGEOM *lwbounds = lwgeom_from_gserialized(gs_bounds);
			double width, height;
			bool valid;

			PG_FREE_IF_COPY(gs_bounds, 1);
			valid = lwbounds && !lwgeom_is_empty(lwbounds) &&
				lwgeom_calculate_gbox(lwbounds, &gbox) == LW_SUCCESS;
			if (valid)
			{
				srid = lwbounds->srid;
				width = gbox.xmax - gbox.xmin;
				height = gbox.ymax - gbox.ymin;
				valid = isfinite(gbox.xmin) && isfinite(gbox.xmax) && isfinite(gbox.ymin) &&
					isfinite(gbox.ymax) && isfinite(width) && isfinite(height) && width > 0.0 &&
					height > 0.0;
			}
			if (lwbounds)
				lwgeom_free(lwbounds);
			if (!valid)
				ereport(
				    ERROR,
				    (errcode(ERRCODE_INVALID_PARAMETER_VALUE),
				     errmsg(
					 "ST_FromMVT: bounds must be a non-empty geometry with positive width and height")));
			has_bounds = true;
		}

		old = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);
		if (get_call_result_type(fcinfo, NULL, &funcctx->tuple_desc) != TYPEFUNC_COMPOSITE)
			elog(ERROR, "ST_FromMVT: expected a composite result");
		BlessTupleDesc(funcctx->tuple_desc);
		reader = palloc0(sizeof(*reader));
		reader->has_bounds = has_bounds;
		reader->bounds = gbox;
		reader->srid = srid;
		data = PG_GETARG_BYTEA_P(0);
		reader->tile = mvt_unpack(data);
		PG_FREE_IF_COPY(data, 0);
		if (!reader->tile)
			elog(ERROR, "ST_FromMVT: invalid vector tile");
		mvt_convert_strings(reader->tile);
		funcctx->user_fctx = reader;
		MemoryContextSwitchTo(old);
	}
	funcctx = SRF_PERCALL_SETUP();
	reader = funcctx->user_fctx;
	while (reader->layer < reader->tile->n_layers)
	{
		VectorTile__Tile__Layer *layer = reader->tile->layers[reader->layer];
		VectorTile__Tile__Feature *feature;
		Datum values[5] = {0};
		bool nulls[5] = {false};
		HeapTuple tuple;
		LWGEOM *geom;
		const char *err = NULL;

		CHECK_FOR_INTERRUPTS();
		if (layer->version != 2 || !layer->extent)
			elog(ERROR, "ST_FromMVT: expected a version 2 layer with positive extent");
		if (reader->feature == layer->n_features)
		{
			reader->feature = 0;
			reader->layer++;
			continue;
		}
		feature = layer->features[reader->feature++];
		values[0] = PointerGetDatum(cstring_to_text_with_len(mvt_string_data(layer->name), layer->name.len));
		values[1] = Int64GetDatum((int64)layer->extent);
		if (feature->has_id)
			values[2] = NumericGetDatum(mvt_unsigned(feature->id));
		else
			nulls[2] = true;
		geom = mvt_decode_geometry(feature, MaxAllocSize / sizeof(POINT2D), mvt_pg_check_interrupt, &err);
		if (!geom)
			ereport(ERROR, (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("ST_FromMVT: %s", err)));
		if (reader->has_bounds &&
		    !mvt_unproject_geometry(geom, &reader->bounds, layer->extent, reader->srid, &err))
		{
			lwgeom_free(geom);
			ereport(ERROR, (errcode(ERRCODE_INVALID_PARAMETER_VALUE), errmsg("ST_FromMVT: %s", err)));
		}
		values[3] = PointerGetDatum(geometry_serialize(geom));
		lwgeom_free(geom);
		values[4] = JsonbPGetDatum(mvt_properties(layer, feature));
		tuple = heap_form_tuple(funcctx->tuple_desc, values, nulls);
		SRF_RETURN_NEXT(funcctx, HeapTupleGetDatum(tuple));
	}
	SRF_RETURN_DONE(funcctx);
#endif
}
