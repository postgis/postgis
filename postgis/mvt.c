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
 * Copyright (C) 2016-2017 Björn Harrtell <bjorn@wololo.org>
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include <stdbool.h>
#include <string.h>
#include <float.h>
#include <math.h>

#include "postgres.h"
#include "miscadmin.h"
#include "mvt.h"
#include "lwgeom_geos.h"

#ifdef HAVE_LIBPROTOBUF
#include "mb/pg_wchar.h"
#include "utils/jsonb.h"

#include "lwgeom_wagyu.h"

#define uthash_fatal(msg) lwerror("uthash: fatal error (out of memory)")
#define uthash_malloc(sz) palloc(sz)
#define uthash_free(ptr, sz) pfree(ptr)
/* HASH_SAX avoids HASH_JEN's switch fallthrough warnings in macro expansions. */
#define UTHASH_FUNCTION HASH_SAX
#include "uthash.h"

#include "vector_tile.pb-c.h"

#define FEATURES_CAPACITY_INITIAL 50

enum mvt_cmd_id
{
	CMD_MOVE_TO = 1,
	CMD_LINE_TO = 2,
	CMD_CLOSE_PATH = 7
};

enum mvt_type
{
	MVT_POINT = 1,
	MVT_LINE = 2,
	MVT_RING = 3
};

struct mvt_kv_key {
	char *name;
	uint32_t id;
	UT_hash_handle hh;
};

struct mvt_kv_value {
	VectorTile__Tile__Value value[1];
	uint32_t id;
	UT_hash_handle hh;
};

/* Must be >= 2, otherwise an overflow will occur at the first grow, as tags come in pairs */
#define TAGS_INITIAL_CAPACITY 20

/* This structure keeps track of the capacity of
 * the tags array while the feature is being built.
 */
struct feature_builder {
	bool has_id;
	uint64_t id;

	/* A growable array of tags */
	size_t n_tags;
	size_t tags_capacity;
	uint32_t *tags;

	/* The geometry of the feature. */
	VectorTile__Tile__GeomType type;
	size_t n_geometry;
	uint32_t *geometry;
};

static void
feature_init(struct feature_builder *builder)
{
	builder->has_id = false;
	builder->id = 0;
	builder->n_tags = 0;
	builder->tags_capacity = TAGS_INITIAL_CAPACITY;
	builder->tags = palloc(TAGS_INITIAL_CAPACITY * sizeof(*builder->tags));
	builder->type = VECTOR_TILE__TILE__GEOM_TYPE__UNKNOWN;
	builder->n_geometry = 0;
	builder->geometry = NULL;
}

static VectorTile__Tile__Feature *
feature_build(struct feature_builder *builder)
{
	VectorTile__Tile__Feature *feature = palloc(sizeof(*feature));
	vector_tile__tile__feature__init(feature);

	feature->has_id = builder->has_id;
	feature->id = builder->id;
	feature->n_tags = builder->n_tags;
	feature->tags = builder->tags;
	feature->type = builder->type;
	feature->n_geometry = builder->n_geometry;
	feature->geometry = builder->geometry;
	return feature;
}

static void
feature_add_property(struct feature_builder *builder, uint32_t key_id, uint32_t value_id)
{
	size_t new_n_tags = builder->n_tags + 2;
	if (new_n_tags >= builder->tags_capacity)
	{
		size_t new_capacity = builder->tags_capacity * 2;
		builder->tags = repalloc(builder->tags, new_capacity * sizeof(*builder->tags));
		builder->tags_capacity = new_capacity;
	}

	builder->tags[builder->n_tags] = key_id;
	builder->tags[builder->n_tags + 1] = value_id;
	builder->n_tags = new_n_tags;
}

/* Packs a command id and count into an MVT command integer */
static inline uint32_t
c_int(enum mvt_cmd_id id, uint32_t count)
{
	return (id & 0x7) | (count << 3);
}

/* Zigzag-encodes a coordinate delta into an MVT parameter integer:
 * (value << 1) ^ (value >> 31) in the spec. The left shift is done on
 * uint32_t, since left-shifting a negative int32_t is undefined behavior in C.
 */
static inline uint32_t
p_int(int32_t value)
{ return ((uint32_t)value << 1) ^ (value < 0 ? UINT32_MAX : 0U); }

/* Encodes a point array into buffer as MVT commands and zigzag deltas from
 * the cursor at px, py, and leaves the cursor at the last point encoded.
 * A ring skips its closing point and ends with ClosePath. Returns the
 * number of integers written.
 */
static uint32_t
encode_ptarray(enum mvt_type type, POINTARRAY *pa, uint32_t *buffer, int64_t *px, int64_t *py)
{
	uint32_t offset = 0;
	uint32_t i, c = 0;
	int64_t dx, dy, x, y;
	const POINT2D *p;

	/* loop points and add to buffer */
	for (i = 0; i < pa->npoints; i++)
	{
		/* move offset for command */
		if (i == 0 || (i == 1 && type > MVT_POINT))
			offset++;
		/* skip closing point for rings */
		if (type == MVT_RING && i == pa->npoints - 1)
			break;
		p = getPoint2d_cp(pa, i);
		if (!(fabs(p->x) < 0x1p53 && fabs(p->y) < 0x1p53))
			elog(ERROR, "ST_AsMVT: coordinate exceeds exact integer range");
		/* Keep the truncation to integer tile coordinates. Only deltas are limited to 32 bits. */
		x = (int64_t)p->x;
		y = (int64_t)p->y;
		dx = x - *px;
		dy = y - *py;
		if (dx < -INT32_MAX || dx > INT32_MAX || dy < -INT32_MAX || dy > INT32_MAX)
			elog(ERROR, "ST_AsMVT: coordinate delta out of range");
		buffer[offset++] = p_int((int32_t)dx);
		buffer[offset++] = p_int((int32_t)dy);
		*px = x;
		*py = y;
		c++;
	}

	/* An empty line or ring has no vertices: emitting the MOVE_TO/LINE_TO
	 * headers here would write past the (zero-length) buffer and underflow
	 * the c - 1 line count. Contribute nothing instead. */
	if (type != MVT_POINT && c == 0)
		return 0;

	/* determine initial move and eventual line command */
	if (type == MVT_POINT)
	{
		/* point or multipoint, use actual number of point count */
		buffer[0] = c_int(CMD_MOVE_TO, c);
	}
	else
	{
		/* line or polygon, assume count 1 */
		buffer[0] = c_int(CMD_MOVE_TO, 1);
		/* line command with move point subtracted from count */
		buffer[3] = c_int(CMD_LINE_TO, c - 1);
	}

	/* add close command if ring */
	if (type == MVT_RING)
		buffer[offset++] = c_int(CMD_CLOSE_PATH, 1);

	return offset;
}

/* Encodes a point array with the cursor at the origin, where each feature starts */
static uint32_t
encode_ptarray_initial(enum mvt_type type, POINTARRAY *pa, uint32_t *buffer)
{
	int64_t px = 0, py = 0;
	return encode_ptarray(type, pa, buffer, &px, &py);
}

static void
encode_point(struct feature_builder *feature, LWPOINT *point)
{
	feature->type = VECTOR_TILE__TILE__GEOM_TYPE__POINT;
	feature->geometry = palloc(sizeof(*feature->geometry) * 3);
	feature->n_geometry = encode_ptarray_initial(MVT_POINT, point->point, feature->geometry);
}

static void
encode_mpoint(struct feature_builder *feature, LWMPOINT *mpoint)
{
	size_t c;
	// NOTE: inefficient shortcut LWMPOINT->LWLINE
	LWLINE *lwline = lwline_from_lwmpoint(mpoint->srid, mpoint);
	feature->type = VECTOR_TILE__TILE__GEOM_TYPE__POINT;
	c = 1 + lwline->points->npoints * 2;
	feature->geometry = palloc(sizeof(*feature->geometry) * c);
	feature->n_geometry = encode_ptarray_initial(MVT_POINT, lwline->points, feature->geometry);
}

static void
encode_line(struct feature_builder *feature, LWLINE *lwline)
{
	size_t c;
	feature->type = VECTOR_TILE__TILE__GEOM_TYPE__LINESTRING;
	c = 2 + lwline->points->npoints * 2;
	feature->geometry = palloc(sizeof(*feature->geometry) * c);
	feature->n_geometry = encode_ptarray_initial(MVT_LINE, lwline->points, feature->geometry);
}

static void
encode_mline(struct feature_builder *feature, LWMLINE *lwmline)
{
	uint32_t i;
	int64_t px = 0, py = 0;
	size_t c = 0, offset = 0;
	feature->type = VECTOR_TILE__TILE__GEOM_TYPE__LINESTRING;
	for (i = 0; i < lwmline->ngeoms; i++)
		c += 2 + lwmline->geoms[i]->points->npoints * 2;
	feature->geometry = palloc(sizeof(*feature->geometry) * c);
	for (i = 0; i < lwmline->ngeoms; i++)
		offset += encode_ptarray(MVT_LINE, lwmline->geoms[i]->points, feature->geometry + offset, &px, &py);
	feature->n_geometry = offset;
}

static void
encode_poly(struct feature_builder *feature, LWPOLY *lwpoly)
{
	uint32_t i;
	int64_t px = 0, py = 0;
	size_t c = 0, offset = 0;
	feature->type = VECTOR_TILE__TILE__GEOM_TYPE__POLYGON;
	for (i = 0; i < lwpoly->nrings; i++)
		c += 3 + ((lwpoly->rings[i]->npoints ? lwpoly->rings[i]->npoints - 1 : 0) * 2);
	feature->geometry = palloc(sizeof(*feature->geometry) * c);
	for (i = 0; i < lwpoly->nrings; i++)
		offset += encode_ptarray(MVT_RING, lwpoly->rings[i], feature->geometry + offset, &px, &py);
	feature->n_geometry = offset;
}

static void
encode_mpoly(struct feature_builder *feature, LWMPOLY *lwmpoly)
{
	uint32_t i, j;
	int64_t px = 0, py = 0;
	size_t c = 0, offset = 0;
	LWPOLY *poly;
	feature->type = VECTOR_TILE__TILE__GEOM_TYPE__POLYGON;
	for (i = 0; i < lwmpoly->ngeoms; i++)
		for (j = 0; poly = lwmpoly->geoms[i], j < poly->nrings; j++)
			c += 3 + ((poly->rings[j]->npoints ? poly->rings[j]->npoints - 1 : 0) * 2);
	feature->geometry = palloc(sizeof(*feature->geometry) * c);
	for (i = 0; i < lwmpoly->ngeoms; i++)
		for (j = 0; poly = lwmpoly->geoms[i], j < poly->nrings; j++)
			offset += encode_ptarray(MVT_RING, poly->rings[j], feature->geometry + offset, &px, &py);
	feature->n_geometry = offset;
}

static void
encode_feature_geometry(struct feature_builder *feature, LWGEOM *lwgeom)
{
	int type = lwgeom->type;

	switch (type)
	{
	case POINTTYPE:
		return encode_point(feature, (LWPOINT *)lwgeom);
	case LINETYPE:
		return encode_line(feature, (LWLINE *)lwgeom);
	case POLYGONTYPE:
		return encode_poly(feature, (LWPOLY *)lwgeom);
	case MULTIPOINTTYPE:
		return encode_mpoint(feature, (LWMPOINT *)lwgeom);
	case MULTILINETYPE:
		return encode_mline(feature, (LWMLINE *)lwgeom);
	case MULTIPOLYGONTYPE:
		return encode_mpoly(feature, (LWMPOLY *)lwgeom);
	default:
		elog(ERROR, "encode_feature_geometry: '%s' geometry type not supported", lwtype_name(type));
	}
}

static TupleDesc
get_tuple_desc(mvt_agg_context *ctx)
{
	Oid tupType = HeapTupleHeaderGetTypeId(ctx->row);
	int32 tupTypmod = HeapTupleHeaderGetTypMod(ctx->row);
	TupleDesc tupdesc = lookup_rowtype_tupdesc(tupType, tupTypmod);
	ctx->column_cache.tuptype = tupType;
	ctx->column_cache.tuptypmod = tupTypmod;
	return tupdesc;
}

/*
 * The column layout is cached from the first row, but a record argument can
 * change shape between rows (UNION ALL of differently shaped ROW()s).
 * Deforming a later row with the first row's descriptor reinterprets its
 * datums, so refuse the mismatch instead.
 *
 * Rows whose row types differ only in a column's typmod or collation are the
 * same layout and are accepted: that is what a UNION ALL of a typed and an
 * untyped geometry column looks like, and it is the ordinary shape of a tile
 * query.
 */
static void
check_tuple_desc(mvt_agg_context *ctx)
{
	if (!pg_rowtype_layout_matches(ctx->column_cache.tuptype,
				       ctx->column_cache.tuptypmod,
				       HeapTupleHeaderGetTypeId(ctx->row),
				       HeapTupleHeaderGetTypMod(ctx->row)))
		elog(ERROR, "mvt_agg_transfn: all rows must share the same column layout");
}

static uint32_t
get_key_index_with_size(mvt_agg_context *ctx, const char *name, size_t size)
{
	struct mvt_kv_key *kv;
	HASH_FIND(hh, ctx->keys_hash, name, size, kv);
	if (!kv)
		return UINT32_MAX;
	return kv->id;
}

static uint32_t
add_key(mvt_agg_context *ctx, char *name)
{
	struct mvt_kv_key *kv;
	size_t size = strlen(name);
	kv = palloc(sizeof(*kv));
	kv->id = ctx->keys_hash_i++;
	kv->name = name;
	HASH_ADD_KEYPTR(hh, ctx->keys_hash, name, size, kv);
	return kv->id;
}

static void
parse_column_keys(mvt_agg_context *ctx)
{
	uint32_t i, natts;
	bool geom_found = false;

	POSTGIS_DEBUG(2, "parse_column_keys called");

	ctx->column_cache.tupdesc = get_tuple_desc(ctx);
	natts = ctx->column_cache.tupdesc->natts;

	ctx->column_cache.column_keys_index = palloc(sizeof(uint32_t) * natts);
	ctx->column_cache.column_oid = palloc(sizeof(uint32_t) * natts);
	ctx->column_cache.values = palloc(sizeof(Datum) * natts);
	ctx->column_cache.nulls = palloc(sizeof(bool) * natts);

	for (i = 0; i < natts; i++)
	{
		Oid typoid = getBaseType(TupleDescAttr(ctx->column_cache.tupdesc, i)->atttypid);
		char *tkey = TupleDescAttr(ctx->column_cache.tupdesc, i)->attname.data;

		ctx->column_cache.column_oid[i] = typoid;

		if (typoid == JSONBOID)
		{
			ctx->column_cache.column_keys_index[i] = UINT32_MAX;
			continue;
		}

		if (ctx->geom_name == NULL)
		{
			if (!geom_found && typoid == postgis_oid(GEOMETRYOID))
			{
				ctx->geom_index = i;
				geom_found = true;
				continue;
			}
		}
		else
		{
			if (!geom_found && strcmp(tkey, ctx->geom_name) == 0)
			{
				ctx->geom_index = i;
				geom_found = true;
				continue;
			}
		}

		if (ctx->id_name && (ctx->id_index == UINT32_MAX) && (strcmp(tkey, ctx->id_name) == 0) &&
		    (typoid == INT2OID || typoid == INT4OID || typoid == INT8OID))
		{
			ctx->id_index = i;
		}
		else
		{
			ctx->column_cache.column_keys_index[i] = add_key(ctx, pstrdup(tkey));
		}
	}

	if (!geom_found)
		elog(ERROR, "parse_column_keys: no geometry column found");

	if (ctx->id_name != NULL && ctx->id_index == UINT32_MAX)
		elog(ERROR, "mvt_agg_transfn: Could not find column '%s' of integer type", ctx->id_name);
}

static void
encode_keys(mvt_agg_context *ctx)
{
	struct mvt_kv_key *kv;
	size_t n_keys = ctx->keys_hash_i;
	ProtobufCBinaryData *keys = palloc(n_keys * sizeof(*keys));
	for (kv = ctx->keys_hash; kv != NULL; kv = kv->hh.next)
		keys[kv->id] = (ProtobufCBinaryData){kv->hh.keylen, (uint8_t *)kv->name};
	ctx->layer->n_keys = n_keys;
	ctx->layer->keys = keys;

	HASH_CLEAR(hh, ctx->keys_hash);
}

static inline void
mvt_create_values(struct mvt_kv_value *hash, VectorTile__Tile__Value **values)
{
	for (struct mvt_kv_value *kv = hash; kv != NULL; kv = kv->hh.next)
		values[kv->id] = kv->value;
}

static void
encode_values(mvt_agg_context *ctx)
{
	VectorTile__Tile__Value **values;
	POSTGIS_DEBUG(2, "encode_values called");

	values = palloc(ctx->values_hash_i * sizeof(*values));
	mvt_create_values(ctx->string_values_hash, values);
	mvt_create_values(ctx->float_values_hash, values);
	mvt_create_values(ctx->double_values_hash, values);
	mvt_create_values(ctx->uint_values_hash, values);
	mvt_create_values(ctx->sint_values_hash, values);
	mvt_create_values(ctx->bool_values_hash, values);

	POSTGIS_DEBUGF(3, "encode_values n_values: %d", ctx->values_hash_i);
	ctx->layer->n_values = ctx->values_hash_i;
	ctx->layer->values = values;

	/* Since the tupdesc is part of Postgresql cache, we need to ensure we release it when we
	 * are done with it */
	ReleaseTupleDesc(ctx->column_cache.tupdesc);
	memset(&ctx->column_cache, 0, sizeof(ctx->column_cache));
}

static inline void
mvt_parse_value(mvt_agg_context *ctx,
		struct feature_builder *feature,
		uint32_t k,
		struct mvt_kv_value **hash_head,
		const void *newvalue,
		size_t size,
		VectorTile__Tile__Value__TestOneofCase pftype)
{
	struct mvt_kv_value *kv;
	unsigned hashv;

	POSTGIS_DEBUG(2, "mvt_parse_value called");
	HASH_VALUE(newvalue, size, hashv);
	HASH_FIND_BYHASHVALUE(hh, *hash_head, newvalue, size, hashv, kv);
	if (!kv)
	{
		void *keyptr = NULL;
		POSTGIS_DEBUG(4, "mvt_parse_value value not found");
		kv = palloc(sizeof(*kv));
		POSTGIS_DEBUGF(4, "mvt_parse_value new hash key: %d", ctx->values_hash_i);
		kv->id = ctx->values_hash_i++;
		vector_tile__tile__value__init(kv->value);
		kv->value->test_oneof_case = pftype;
		switch (pftype)
		{
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_BOOL_VALUE:
			memcpy(&kv->value->bool_value, newvalue, sizeof(kv->value->bool_value));
			keyptr = &kv->value->bool_value;
			break;
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_FLOAT_VALUE:
			memcpy(&kv->value->float_value, newvalue, sizeof(kv->value->float_value));
			keyptr = &kv->value->float_value;
			break;
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_DOUBLE_VALUE:
			memcpy(&kv->value->double_value, newvalue, sizeof(kv->value->double_value));
			keyptr = &kv->value->double_value;
			break;
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_UINT_VALUE:
			memcpy(&kv->value->uint_value, newvalue, sizeof(kv->value->uint_value));
			keyptr = &kv->value->uint_value;
			break;
		case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_SINT_VALUE:
			memcpy(&kv->value->sint_value, newvalue, sizeof(kv->value->sint_value));
			keyptr = &kv->value->sint_value;
			break;
		default:
			elog(ERROR, "mvt_parse_value: unsupported value type %d", (int)pftype);
		}
		HASH_ADD_KEYPTR_BYHASHVALUE(hh, *hash_head, keyptr, size, hashv, kv);
	}
	feature_add_property(feature, k, kv->id);
}

static inline void
mvt_parse_int_value(mvt_agg_context *ctx, struct feature_builder *feature, uint32_t k, int64_t value)
{
	if (value >= 0)
	{
		uint64_t cvalue = (uint64_t)value;
		mvt_parse_value(ctx,
				feature,
				k,
				&ctx->uint_values_hash,
				&cvalue,
				sizeof(uint64_t),
				VECTOR_TILE__TILE__VALUE__TEST_ONEOF_UINT_VALUE);
	}
	else
	{
		int64_t cvalue = value;
		mvt_parse_value(ctx,
				feature,
				k,
				&ctx->sint_values_hash,
				&cvalue,
				sizeof(int64_t),
				VECTOR_TILE__TILE__VALUE__TEST_ONEOF_SINT_VALUE);
	}
}

static bool
add_value_as_string_with_size(mvt_agg_context *ctx,
			      struct feature_builder *feature,
			      char *value,
			      size_t size,
			      uint32_t k)
{
	bool kept = false;
	struct mvt_kv_value *kv;
	unsigned hashv;
	HASH_VALUE(value, size, hashv);
	POSTGIS_DEBUG(2, "add_value_as_string called");
	HASH_FIND_BYHASHVALUE(hh, ctx->string_values_hash, value, size, hashv, kv);
	if (!kv)
	{
		POSTGIS_DEBUG(4, "add_value_as_string value not found");
		kv = palloc(sizeof(*kv));
		POSTGIS_DEBUGF(4, "add_value_as_string new hash key: %d", ctx->values_hash_i);
		kv->id = ctx->values_hash_i++;
		vector_tile__tile__value__init(kv->value);
		kv->value->string_value = (ProtobufCBinaryData){size, (uint8_t *)value};
		kv->value->test_oneof_case = VECTOR_TILE__TILE__VALUE__TEST_ONEOF_STRING_VALUE;
		HASH_ADD_KEYPTR_BYHASHVALUE(hh, ctx->string_values_hash, value, size, hashv, kv);
		kept = true;
	}

	feature_add_property(feature, k, kv->id);
	return kept;
}

/* Adds a string to the stored values. Gets ownership of the string */
static void
add_value_as_string(mvt_agg_context *ctx, struct feature_builder *feature, char *value, uint32_t k)
{
	bool kept = add_value_as_string_with_size(ctx, feature, value, strlen(value), k);
	if (!kept)
		pfree(value);
}

/* Adds a Datum to the stored values as a string. */
static inline void
parse_datum_as_string(mvt_agg_context *ctx, struct feature_builder *feature, Oid typoid, Datum datum, uint32_t k)
{
	Oid foutoid;
	bool typisvarlena;
	char *value;
	POSTGIS_DEBUG(2, "parse_value_as_string called");
	getTypeOutputInfo(typoid, &foutoid, &typisvarlena);
	value = OidOutputFunctionCall(foutoid, datum);
	POSTGIS_DEBUGF(4, "parse_value_as_string value: %s", value);
	add_value_as_string(ctx, feature, value, k);
}

static void
parse_jsonb(mvt_agg_context *ctx, struct feature_builder *feature, Jsonb *jb)
{
	JsonbIterator *it;
	JsonbValue v;
	bool skipNested = false;
	JsonbIteratorToken r;
	uint32_t k;

	if (!JB_ROOT_IS_OBJECT(jb))
		return;

	it = JsonbIteratorInit(&jb->root);

	while ((r = JsonbIteratorNext(&it, &v, skipNested)) != WJB_DONE)
	{
		skipNested = true;

		if (r == WJB_KEY && v.type != jbvNull)
		{

			k = get_key_index_with_size(ctx, v.val.string.val, v.val.string.len);
			if (k == UINT32_MAX)
			{
				char *key = palloc(v.val.string.len + 1);
				memcpy(key, v.val.string.val, v.val.string.len);
				key[v.val.string.len] = '\0';
				k = add_key(ctx, key);
			}

			(void)JsonbIteratorNext(&it, &v, skipNested);

			if (v.type == jbvString)
			{
				char *value = palloc(v.val.string.len + 1);
				memcpy(value, v.val.string.val, v.val.string.len);
				value[v.val.string.len] = '\0';
				add_value_as_string(ctx, feature, value, k);
			}
			else if (v.type == jbvBool)
			{
				protobuf_c_boolean bval = v.val.boolean;
				mvt_parse_value(ctx,
						feature,
						k,
						&ctx->bool_values_hash,
						&bval,
						sizeof(protobuf_c_boolean),
						VECTOR_TILE__TILE__VALUE__TEST_ONEOF_BOOL_VALUE);
			}
			else if (v.type == jbvNumeric)
			{
				char *str;
				double d;
				long l;
				str = DatumGetCString(DirectFunctionCall1(numeric_out, PointerGetDatum(v.val.numeric)));
				d = strtod(str, NULL);
				l = strtol(str, NULL, 10);

				if (fabs(d - (double)l) > FLT_EPSILON)
				{
					mvt_parse_value(ctx,
							feature,
							k,
							&ctx->double_values_hash,
							&d,
							sizeof(double),
							VECTOR_TILE__TILE__VALUE__TEST_ONEOF_DOUBLE_VALUE);
				}
				else
				{
					mvt_parse_int_value(ctx, feature, k, l);
				}
			}
		}
	}
}

/**
 * Sets the feature id. Ignores Nulls and negative values
 */
static void
set_feature_id(mvt_agg_context *ctx, struct feature_builder *feature, Datum datum, bool isNull)
{
	Oid typoid = ctx->column_cache.column_oid[ctx->id_index];
	int64_t value = INT64_MIN;

	if (isNull)
	{
		POSTGIS_DEBUG(3, "set_feature_id: Ignored null value");
		return;
	}

	switch (typoid)
	{
	case INT2OID:
		value = DatumGetInt16(datum);
		break;
	case INT4OID:
		value = DatumGetInt32(datum);
		break;
	case INT8OID:
		value = DatumGetInt64(datum);
		break;
	default:
		elog(ERROR, "set_feature_id: Feature id type does not match");
	}

	if (value < 0)
	{
		POSTGIS_DEBUG(3, "set_feature_id: Ignored negative value");
		return;
	}

	feature->has_id = true;
	feature->id = (uint64_t)value;
}

static void
parse_values(mvt_agg_context *ctx, struct feature_builder *feature)
{
	uint32_t i;
	mvt_column_cache cc = ctx->column_cache;
	uint32_t natts = (uint32_t)cc.tupdesc->natts;

	HeapTupleData tuple;

	POSTGIS_DEBUG(2, "parse_values called");

	/* Build a temporary HeapTuple control structure */
	tuple.t_len = HeapTupleHeaderGetDatumLength(ctx->row);
	ItemPointerSetInvalid(&(tuple.t_self));
	tuple.t_tableOid = InvalidOid;
	tuple.t_data = ctx->row;

	/* We use heap_deform_tuple as it costs only O(N) vs O(N^2) of GetAttributeByNum */
	heap_deform_tuple(&tuple, cc.tupdesc, cc.values, cc.nulls);

	POSTGIS_DEBUGF(3, "parse_values natts: %d", natts);

	for (i = 0; i < natts; i++)
	{
		char *key;
		Oid typoid;
		uint32_t k;
		Datum datum = cc.values[i];

		if (i == ctx->geom_index)
			continue;

		if (i == ctx->id_index)
		{
			set_feature_id(ctx, feature, datum, cc.nulls[i]);
			continue;
		}

		if (cc.nulls[i])
		{
			POSTGIS_DEBUG(3, "parse_values isnull detected");
			continue;
		}

		key = TupleDescAttr(cc.tupdesc, i)->attname.data;
		k = cc.column_keys_index[i];
		typoid = cc.column_oid[i];

		if (k == UINT32_MAX && typoid != JSONBOID)
			elog(ERROR, "parse_values: unexpectedly could not find parsed key name '%s'", key);
		if (typoid == JSONBOID)
		{
			parse_jsonb(ctx, feature, DatumGetJsonbP(datum));
			continue;
		}

		switch (typoid)
		{
		case BOOLOID: {
			protobuf_c_boolean val = DatumGetBool(datum);
			mvt_parse_value(ctx,
					feature,
					k,
					&ctx->bool_values_hash,
					&val,
					sizeof(protobuf_c_boolean),
					VECTOR_TILE__TILE__VALUE__TEST_ONEOF_BOOL_VALUE);
			break;
		}
		case INT2OID:
			mvt_parse_int_value(ctx, feature, k, DatumGetInt16(datum));
			break;
		case INT4OID:
			mvt_parse_int_value(ctx, feature, k, DatumGetInt32(datum));
			break;
		case INT8OID:
			mvt_parse_int_value(ctx, feature, k, DatumGetInt64(datum));
			break;
		case FLOAT4OID: {
			float val = DatumGetFloat4(datum);
			mvt_parse_value(ctx,
					feature,
					k,
					&ctx->float_values_hash,
					&val,
					sizeof(float),
					VECTOR_TILE__TILE__VALUE__TEST_ONEOF_FLOAT_VALUE);
			break;
		}
		case FLOAT8OID: {
			double val = DatumGetFloat8(datum);
			mvt_parse_value(ctx,
					feature,
					k,
					&ctx->double_values_hash,
					&val,
					sizeof(double),
					VECTOR_TILE__TILE__VALUE__TEST_ONEOF_DOUBLE_VALUE);
			break;
		}
		case TEXTOID:
			add_value_as_string(ctx, feature, text_to_cstring(DatumGetTextP(datum)), k);
			break;
		case CSTRINGOID:
			/* add_value_as_string takes ownership (stores or pfrees), so hand it a
			 * palloc'd copy rather than a pointer into the input tuple. */
			add_value_as_string(ctx, feature, pstrdup(DatumGetCString(datum)), k);
			break;
		default:
			parse_datum_as_string(ctx, feature, typoid, datum, k);
			break;
		}
	}
}

/* For a given geometry, look for the highest dimensional basic type, that is,
 * point, line or polygon */
static uint8_t
lwgeom_get_basic_type(LWGEOM *geom)
{
	switch (geom->type)
	{
	case POINTTYPE:
	case LINETYPE:
	case POLYGONTYPE:
		return geom->type;
	case TRIANGLETYPE:
		return POLYGONTYPE;
	case MULTIPOINTTYPE:
	case MULTILINETYPE:
	case MULTIPOLYGONTYPE:
		return geom->type - 3; /* Based on LWTYPE positions */
	case COLLECTIONTYPE:
	case TINTYPE: {
		uint32_t i;
		uint8_t type = 0;
		LWCOLLECTION *g = (LWCOLLECTION *)geom;
		for (i = 0; i < g->ngeoms; i++)
		{
			LWGEOM *sg = g->geoms[i];
			type = Max(type, lwgeom_get_basic_type(sg));
		}
		return type;
	}
	default:
		elog(ERROR, "%s: Invalid type (%d)", __func__, geom->type);
	}
}

/**
 * In place process a collection to find a concrete geometry
 * object and expose that as the actual object. Will some
 * geom be lost? Sure, but your MVT renderer couldn't
 * draw it anyways.
 */
static inline LWGEOM *
lwgeom_to_basic_type(LWGEOM *geom, uint8_t original_type)
{
	LWGEOM *geom_out = geom;
	if (lwgeom_get_type(geom) == COLLECTIONTYPE)
	{
		LWCOLLECTION *g = (LWCOLLECTION *)geom;
		geom_out = (LWGEOM *)lwcollection_extract(g, original_type);
	}

	/* If a collection only contains 1 geometry return than instead */
	if (lwgeom_is_collection(geom_out))
	{
		LWCOLLECTION *g = (LWCOLLECTION *)geom_out;
		if (g->ngeoms == 1)
		{
			geom_out = g->geoms[0];
		}
	}

	geom_out->srid = geom->srid;
	return geom_out;
}

/* Clips a geometry using lwgeom_clip_by_rect. Might return NULL */
static LWGEOM *
mvt_unsafe_clip_by_box(LWGEOM *lwg_in, GBOX *clip_box)
{
	LWGEOM *geom_clipped;
	GBOX geom_box;

	gbox_init(&geom_box);
	FLAGS_SET_GEODETIC(geom_box.flags, 0);
	lwgeom_calculate_gbox(lwg_in, &geom_box);

	if (!gbox_overlaps_2d(&geom_box, clip_box))
	{
		POSTGIS_DEBUG(3, "mvt_geom: geometry outside clip box");
		return NULL;
	}

	if (gbox_contains_2d(clip_box, &geom_box))
	{
		POSTGIS_DEBUG(3, "mvt_geom: geometry contained fully inside the box");
		return lwg_in;
	}

	geom_clipped = lwgeom_clip_by_rect(lwg_in, clip_box->xmin, clip_box->ymin, clip_box->xmax, clip_box->ymax);
	if (!geom_clipped || lwgeom_is_empty(geom_clipped))
		return NULL;
	return geom_clipped;
}

/* Clips a geometry for MVT using GEOS.
 * Does NOT work for polygons
 * Might return NULL
 */
static LWGEOM *
mvt_clip_and_validate_geos(LWGEOM *lwgeom, uint8_t basic_type, uint32_t extent, uint32_t buffer, bool clip_geom)
{
	LWGEOM *ng = lwgeom;
	assert(lwgeom->type != POLYGONTYPE);
	assert(lwgeom->type != MULTIPOLYGONTYPE);

	if (clip_geom)
	{
		gridspec grid = {0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0};
		GBOX bgbox;
		bgbox.xmax = bgbox.ymax = (double)extent + (double)buffer;
		bgbox.xmin = bgbox.ymin = -(double)buffer;
		bgbox.flags = 0;

		ng = mvt_unsafe_clip_by_box(ng, &bgbox);

		/* Make sure there is no pending float values (clipping can do that) */
		lwgeom_grid_in_place(ng, &grid);
	}

	return ng;
}

/*
 * Most polygons in a dense tile are single rings that lie inside the clip box
 * and are still simple once snapped to the tile grid. Wagyu returns those
 * unchanged apart from their orientation, their start vertex and any collinear
 * vertex, so they are written out directly and only the rest go through wagyu.
 * The tests below use exact integer arithmetic and send any doubt to wagyu.
 */

/** Most vertices a ring can have and still take the fast path */
#define MVT_SIMPLE_RING_MAX_POINTS 128
/** Coordinate limit that keeps every product in the fast path exact in int64 */
#define MVT_SIMPLE_RING_MAX_COORD (1 << 26)

/** Twice the signed area of triangle abc, zero when a, b and c are collinear */
static inline int64_t
mvt_orient(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t cx, int64_t cy)
{
	return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
}

/** Sign of v: -1, 0 or 1 */
static inline int
mvt_sign(int64_t v)
{
	return (v > 0) - (v < 0);
}

/** Whether q, collinear with segment pr, lies within its bounding box */
static inline bool
mvt_on_segment(int64_t px, int64_t py, int64_t qx, int64_t qy, int64_t rx, int64_t ry)
{
	return qx >= Min(px, rx) && qx <= Max(px, rx) && qy >= Min(py, ry) && qy <= Max(py, ry);
}

/** Whether closed segments ab and cd share at least one point */
static bool
mvt_segments_touch(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t cx, int64_t cy, int64_t dx, int64_t dy)
{
	int o1 = mvt_sign(mvt_orient(ax, ay, bx, by, cx, cy));
	int o2 = mvt_sign(mvt_orient(ax, ay, bx, by, dx, dy));
	int o3 = mvt_sign(mvt_orient(cx, cy, dx, dy, ax, ay));
	int o4 = mvt_sign(mvt_orient(cx, cy, dx, dy, bx, by));
	if (o1 != o2 && o3 != o4)
		return true;
	if (o1 == 0 && mvt_on_segment(ax, ay, cx, cy, bx, by))
		return true;
	if (o2 == 0 && mvt_on_segment(ax, ay, dx, dy, bx, by))
		return true;
	if (o3 == 0 && mvt_on_segment(cx, cy, ax, ay, dx, dy))
		return true;
	if (o4 == 0 && mvt_on_segment(cx, cy, bx, by, dx, dy))
		return true;
	return false;
}

/** Whether closed segment ab reaches the closed unit square centered on v, the pixel wagyu snaps to v */
static bool
mvt_segment_hits_pixel(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t vx, int64_t vy)
{
	/* Doubled coordinates keep the half-pixel square in integers */
	const int64_t x0 = 2 * vx - 1, x1 = 2 * vx + 1, y0 = 2 * vy - 1, y1 = 2 * vy + 1;
	const int64_t sax = 2 * ax, say = 2 * ay, sbx = 2 * bx, sby = 2 * by;
	int s1, s2, s3, s4;
	if (Max(sax, sbx) < x0 || Min(sax, sbx) > x1 || Max(say, sby) < y0 || Min(say, sby) > y1)
		return false;
	s1 = mvt_sign(mvt_orient(sax, say, sbx, sby, x0, y0));
	s2 = mvt_sign(mvt_orient(sax, say, sbx, sby, x1, y0));
	s3 = mvt_sign(mvt_orient(sax, say, sbx, sby, x1, y1));
	s4 = mvt_sign(mvt_orient(sax, say, sbx, sby, x0, y1));
	if (s1 > 0 && s2 > 0 && s3 > 0 && s4 > 0)
		return false;
	if (s1 < 0 && s2 < 0 && s3 < 0 && s4 < 0)
		return false;
	return true;
}

/**
 * Checks whether wagyu would return the polygon as it is, apart from its
 * orientation, its start vertex and its collinear vertices.
 * If so, fills x and y with the ring in wagyu's orientation, without the
 * closing point, sets start to wagyu's first vertex and returns the vertex
 * count. Otherwise returns 0, and the polygon has to go through wagyu.
 */
static uint32_t
mvt_simple_ring(const LWGEOM *lwgeom, const GBOX *clip_box, int64_t *x, int64_t *y, uint32_t *start)
{
	const POINTARRAY *pa;
	int64_t rx[MVT_SIMPLE_RING_MAX_POINTS], ry[MVT_SIMPLE_RING_MAX_POINTS];
	int64_t ex0[MVT_SIMPLE_RING_MAX_POINTS], ex1[MVT_SIMPLE_RING_MAX_POINTS];
	int64_t ey0[MVT_SIMPLE_RING_MAX_POINTS], ey1[MVT_SIMPLE_RING_MAX_POINTS];
	int64_t keys[MVT_SIMPLE_RING_MAX_POINTS];
	uint32_t n, m, i, i1, j, j1, k, a, b;
	int64_t area2 = 0;
	bool found = false;
	uint32_t left = 0;

	if (lwgeom->type != POLYGONTYPE || ((const LWPOLY *)lwgeom)->nrings != 1)
		return 0;
	if (FLAGS_GET_Z(lwgeom->flags) || FLAGS_GET_M(lwgeom->flags))
		return 0;
	pa = ((const LWPOLY *)lwgeom)->rings[0];
	n = pa->npoints;
	if (n < 4 || n - 1 > MVT_SIMPLE_RING_MAX_POINTS)
		return 0;

	/* Integer vertices inside the clip box, the closing point dropped */
	for (i = 0; i < n; i++)
	{
		const POINT2D *p = getPoint2d_cp(pa, i);
		if (p->x < clip_box->xmin || p->x > clip_box->xmax || p->y < clip_box->ymin || p->y > clip_box->ymax)
			return 0;
		if (p->x != floor(p->x) || p->y != floor(p->y) || fabs(p->x) > MVT_SIMPLE_RING_MAX_COORD ||
		    fabs(p->y) > MVT_SIMPLE_RING_MAX_COORD)
			return 0;
		if (i < n - 1)
		{
			rx[i] = (int64_t)p->x;
			ry[i] = (int64_t)p->y;
		}
		else if ((int64_t)p->x != rx[0] || (int64_t)p->y != ry[0])
			return 0;
	}
	m = n - 1;

	/* Drop straight-through collinear vertices as wagyu does, leave spikes to wagyu */
	k = 0;
	for (i = 0; i < m; i++)
	{
		const uint32_t prev = (i + m - 1) % m, next = (i + 1) % m;
		if (rx[i] == rx[next] && ry[i] == ry[next])
			return 0;
		if (mvt_orient(rx[prev], ry[prev], rx[i], ry[i], rx[next], ry[next]) == 0)
		{
			if ((rx[i] - rx[prev]) * (rx[next] - rx[i]) + (ry[i] - ry[prev]) * (ry[next] - ry[i]) <= 0)
				return 0;
			continue;
		}
		x[k] = rx[i];
		y[k] = ry[i];
		k++;
	}
	m = k;
	if (m < 3)
		return 0;

	for (i = 0; i < m; i++)
		area2 += x[i] * y[(i + 1) % m] - x[(i + 1) % m] * y[i];
	if (area2 == 0)
		return 0;

	/*
	 * Sweep the edges in order of their smallest x and test only the pairs
	 * whose bounding boxes overlap: two edges can only touch, and a vertex's
	 * pixel can only reach an edge, inside both boxes. Every vertex starts an
	 * edge, so these pairs cover every vertex an edge could snap to.
	 */
	for (i = 0; i < m; i++)
	{
		i1 = (i + 1) % m;
		ex0[i] = Min(x[i], x[i1]);
		ex1[i] = Max(x[i], x[i1]);
		ey0[i] = Min(y[i], y[i1]);
		ey1[i] = Max(y[i], y[i1]);
		keys[i] = (ex0[i] + MVT_SIMPLE_RING_MAX_COORD) * MVT_SIMPLE_RING_MAX_POINTS + i;
	}
	for (a = 1; a < m; a++)
	{
		const int64_t key = keys[a];
		for (b = a; b > 0 && keys[b - 1] > key; b--)
			keys[b] = keys[b - 1];
		keys[b] = key;
	}
	for (a = 0; a < m; a++)
	{
		i = keys[a] % MVT_SIMPLE_RING_MAX_POINTS;
		i1 = (i + 1) % m;
		for (b = a + 1; b < m; b++)
		{
			j = keys[b] % MVT_SIMPLE_RING_MAX_POINTS;
			j1 = (j + 1) % m;
			if (ex0[j] > ex1[i])
				break;
			if (ey1[i] < ey0[j] || ey1[j] < ey0[i])
				continue;
			/* No edge may reach the pixel of a vertex it does not end at, or wagyu would snap it there */
			if (j != i1 && mvt_segment_hits_pixel(x[i], y[i], x[i1], y[i1], x[j], y[j]))
				return 0;
			if (i != j1 && mvt_segment_hits_pixel(x[j], y[j], x[j1], y[j1], x[i], y[i]))
				return 0;
			/* No two edges that are not neighbors may touch */
			if (j != i1 && i != j1 &&
			    mvt_segments_touch(x[i], y[i], x[i1], y[i1], x[j], y[j], x[j1], y[j1]))
				return 0;
		}
	}

	/* Wagyu returns a positive area in tile coordinates */
	if (area2 < 0)
	{
		for (i = 0, j = m - 1; i < j; i++, j--)
		{
			int64_t t = x[i];
			x[i] = x[j];
			x[j] = t;
			t = y[i];
			y[i] = y[j];
			y[j] = t;
		}
	}

	/*
	 * Wagyu sweeps towards smaller y and starts the ring where the sweep closes
	 * it: at the vertex with the smallest y, the one with the largest x on a tie.
	 * If that y has horizontal edges, it starts at the vertex that follows the
	 * left end of the rightmost one in the input direction, so in the output
	 * direction that edge runs left to right.
	 */
	k = 0;
	for (i = 1; i < m; i++)
		if (y[i] < y[k] || (y[i] == y[k] && x[i] > x[k]))
			k = i;
	for (i = 0; i < m; i++)
	{
		i1 = (i + 1) % m;
		if (y[i] == y[k] && y[i1] == y[k] && (!found || x[i1] > x[(left + 1) % m]))
		{
			found = true;
			left = i;
		}
	}
	if (found)
		k = area2 > 0 ? (left + 1) % m : (left + m - 1) % m;
	*start = k;
	return m;
}

/** Overwrites the polygon's ring with x and y, starting at start, and closes it */
static LWGEOM *
mvt_write_ring(LWGEOM *lwgeom, const int64_t *x, const int64_t *y, uint32_t m, uint32_t start)
{
	POINTARRAY *pa = ((LWPOLY *)lwgeom)->rings[0];
	uint32_t i;
	for (i = 0; i <= m; i++)
	{
		const uint32_t v = (start + i) % m;
		POINT2D *p = (POINT2D *)getPoint_internal(pa, i);
		p->x = (double)x[v];
		p->y = (double)y[v];
	}
	pa->npoints = m + 1;
	lwgeom_drop_bbox(lwgeom);
	return lwgeom;
}

/* Clips a geometry in tile coordinates to the extent plus buffer, unless
 * clip_geom is false, and makes polygons valid. Polygons mvt_simple_ring
 * accepts are rewritten in place, other polygons go through wagyu and
 * other types through GEOS. Might return NULL
 */
static LWGEOM *
mvt_clip_and_validate(LWGEOM *lwgeom, uint8_t basic_type, uint32_t extent, uint32_t buffer, bool clip_geom)
{
	GBOX clip_box = {0};
	LWGEOM *clipped_lwgeom;

	/* Wagyu only supports polygons. Default to geos for other types */
	lwgeom = lwgeom_to_basic_type(lwgeom, POLYGONTYPE);
	if (lwgeom->type != POLYGONTYPE && lwgeom->type != MULTIPOLYGONTYPE)
	{
		return mvt_clip_and_validate_geos(lwgeom, basic_type, extent, buffer, clip_geom);
	}

	if (!clip_geom)
	{
		/* With clipping disabled, we request a clip with the geometry bbox to force validation */
		lwgeom_calculate_gbox(lwgeom, &clip_box);
	}
	else
	{
		clip_box.xmax = clip_box.ymax = (double)extent + (double)buffer;
		clip_box.xmin = clip_box.ymin = -(double)buffer;
	}

	{
		int64_t x[MVT_SIMPLE_RING_MAX_POINTS], y[MVT_SIMPLE_RING_MAX_POINTS];
		uint32_t start = 0;
		const uint32_t m = mvt_simple_ring(lwgeom, &clip_box, x, y, &start);
		if (m)
			return mvt_write_ring(lwgeom, x, y, m, start);
	}

	clipped_lwgeom = lwgeom_wagyu_clip_by_box(lwgeom, &clip_box);
	/* Wagyu reports an interrupt by returning NULL after unwinding its C++ stack. */
	CHECK_FOR_INTERRUPTS();

	return clipped_lwgeom;
}

/**
 * Transform a geometry into vector tile coordinate space.
 *
 * Makes best effort to keep validity. Might collapse geometry into lower
 * dimension.
 *
 * NOTE: modifies in place if possible (not currently possible for polygons)
 */
LWGEOM *
mvt_geom(LWGEOM *lwgeom, const GBOX *gbox, uint32_t extent, uint32_t buffer, bool clip_geom)
{
	AFFINE affine = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
	gridspec grid = {0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0};
	double width = gbox->xmax - gbox->xmin;
	double height = gbox->ymax - gbox->ymin;
	double fx, fy;
	const uint8_t basic_type = lwgeom_get_basic_type(lwgeom);
	int preserve_collapsed = LW_FALSE;
	POSTGIS_DEBUG(2, "mvt_geom called");

	/* Simplify it as soon as possible */
	lwgeom = lwgeom_to_basic_type(lwgeom, basic_type);

	/* Short circuit out on EMPTY */
	if (lwgeom_is_empty(lwgeom))
		return NULL;

	fx = extent / width;
	fy = -(extent / height);

	/* If geometry has disappeared, you're done */
	if (lwgeom_is_empty(lwgeom))
		return NULL;

	/* transform to tile coordinate space */
	affine.afac = fx;
	affine.efac = fy;
	affine.ifac = 1;
	affine.xoff = -gbox->xmin * fx;
	affine.yoff = -gbox->ymax * fy;
	/* Snapping invalidates the box, so skip the intermediate affine refresh. */
	lwgeom_drop_bbox(lwgeom);
	lwgeom_affine(lwgeom, &affine);

	/* Snap to integer precision, removing duplicate points */
	lwgeom_grid_in_place(lwgeom, &grid);

	/* Remove points on straight lines */
	lwgeom_simplify_in_place(lwgeom, 0, preserve_collapsed);

	/* Remove duplicates in multipoints */
	if (lwgeom->type == MULTIPOINTTYPE)
		lwgeom_remove_repeated_points_in_place(lwgeom, 0);

	if (!lwgeom || lwgeom_is_empty(lwgeom))
		return NULL;

	lwgeom = mvt_clip_and_validate(lwgeom, basic_type, extent, buffer, clip_geom);
	if (!lwgeom || lwgeom_is_empty(lwgeom))
		return NULL;

	return lwgeom;
}

/**
 * Initialize aggregation context.
 */
void
mvt_agg_init_context(mvt_agg_context *ctx)
{
	VectorTile__Tile__Layer *layer;

	POSTGIS_DEBUG(2, "mvt_agg_init_context called");

	if (ctx->extent == 0)
		elog(ERROR, "mvt_agg_init_context: extent cannot be 0");

	ctx->tile = NULL;
	ctx->features_capacity = FEATURES_CAPACITY_INITIAL;
	ctx->keys_hash = NULL;
	ctx->string_values_hash = NULL;
	ctx->float_values_hash = NULL;
	ctx->double_values_hash = NULL;
	ctx->uint_values_hash = NULL;
	ctx->sint_values_hash = NULL;
	ctx->bool_values_hash = NULL;
	ctx->values_hash_i = 0;
	ctx->keys_hash_i = 0;
	ctx->id_index = UINT32_MAX;
	ctx->geom_index = UINT32_MAX;

	memset(&ctx->column_cache, 0, sizeof(ctx->column_cache));

	layer = palloc(sizeof(*layer));
	vector_tile__tile__layer__init(layer);
	layer->version = 2;
	layer->name = (ProtobufCBinaryData){strlen(ctx->name), (uint8_t *)ctx->name};
	layer->extent = ctx->extent;
	layer->features = palloc(ctx->features_capacity * sizeof(*layer->features));

	ctx->layer = layer;
}

/**
 * Aggregation step. Parse a row, turn it into a feature, and add it to the layer.
 *
 * Expands features array if needed by a factor of 2.
 * Allocates a new feature, increment feature counter and
 * encode geometry and properties into it.
 */
void
mvt_agg_transfn(mvt_agg_context *ctx)
{
	bool isnull = false;
	Datum datum;
	GSERIALIZED *gs;
	LWGEOM *lwgeom;
	struct feature_builder feature_builder;
	VectorTile__Tile__Layer *layer = ctx->layer;
	POSTGIS_DEBUG(2, "mvt_agg_transfn called");

	/* geom_index is the cached index of the geometry. if missing, it needs to be initialized */
	if (ctx->geom_index == UINT32_MAX)
		parse_column_keys(ctx);
	else
		check_tuple_desc(ctx);

	/* Get the geometry column */
	datum = GetAttributeByNum(ctx->row, ctx->geom_index + 1, &isnull);
	if (isnull) /* Skip rows that have null geometry */
		return;

	if (ctx->column_cache.column_oid[ctx->geom_index] != postgis_oid(GEOMETRYOID))
		elog(ERROR,
		     "%s: Column '%s' is not of geometry type",
		     __func__,
		     TupleDescAttr(ctx->column_cache.tupdesc, ctx->geom_index)->attname.data);

	/* Allocate a new feature object */
	feature_init(&feature_builder);

	/* Deserialize the geometry */
	gs = (GSERIALIZED *)PG_DETOAST_DATUM(datum);
	lwgeom = lwgeom_from_gserialized(gs);

	/* Set the geometry of the feature */
	encode_feature_geometry(&feature_builder, lwgeom);
	lwgeom_free(lwgeom);
	// TODO: free detoasted datum?

	/* Parse properties */
	parse_values(ctx, &feature_builder);

	/* Grow the features array of the layer */
	POSTGIS_DEBUGF(3, "mvt_agg_transfn encoded feature count: %zd", layer->n_features);
	if (layer->n_features >= ctx->features_capacity)
	{
		size_t new_capacity = ctx->features_capacity * 2;
		layer->features = repalloc(layer->features, new_capacity * sizeof(*layer->features));
		ctx->features_capacity = new_capacity;
		POSTGIS_DEBUGF(3, "mvt_agg_transfn new_capacity: %zd", new_capacity);
	}

	/* Build and add the feature to the layer */
	layer->features[layer->n_features++] = feature_build(&feature_builder);
}

static void
mvt_string_to_utf8(ProtobufCBinaryData *field, int encoding)
{
	uint8_t *converted;

	if (!field->len)
		return;
	if (encoding == PG_SQL_ASCII)
	{
		/* SQL_ASCII gives no source encoding. Only accept valid UTF-8. */
		pg_verify_mbstr(PG_UTF8, (const char *)field->data, field->len, false);
		return;
	}
	converted = pg_do_encoding_conversion(field->data, field->len, encoding, PG_UTF8);
	if (converted != field->data)
	{
		field->data = converted;
		field->len = strlen((const char *)converted);
	}
}

/* Convert each string once, before packing a final or partial tile. */
static void
mvt_layer_to_utf8(VectorTile__Tile__Layer *layer)
{
	int encoding = GetDatabaseEncoding();

	if (encoding == PG_UTF8)
		return;
	mvt_string_to_utf8(&layer->name, encoding);
	for (size_t i = 0; i < layer->n_keys; i++)
	{
		if ((i & 4095) == 0)
			CHECK_FOR_INTERRUPTS();
		mvt_string_to_utf8(&layer->keys[i], encoding);
	}
	for (size_t i = 0; i < layer->n_values; i++)
	{
		VectorTile__Tile__Value *value = layer->values[i];
		if ((i & 4095) == 0)
			CHECK_FOR_INTERRUPTS();
		if (value->test_oneof_case == VECTOR_TILE__TILE__VALUE__TEST_ONEOF_STRING_VALUE)
			mvt_string_to_utf8(&value->string_value, encoding);
	}
}

static VectorTile__Tile *
mvt_ctx_to_tile(mvt_agg_context *ctx)
{
	int n_layers = 1;
	VectorTile__Tile *tile;
	encode_keys(ctx);
	encode_values(ctx);
	mvt_layer_to_utf8(ctx->layer);

	tile = palloc(sizeof(VectorTile__Tile));
	vector_tile__tile__init(tile);
	tile->layers = palloc(sizeof(VectorTile__Tile__Layer *) * n_layers);
	tile->layers[0] = ctx->layer;
	tile->n_layers = n_layers;
	return tile;
}

/*
 * The tile is written directly, in the bytes vector_tile__tile__pack writes:
 * fields in number order, packed repeated fields and minimal varints.
 * protobuf-c gets there by walking its field descriptors for every feature
 * and every value, twice. A tile with unknown fields, which only an unpacked
 * foreign tile could carry, is still packed by protobuf-c.
 */
typedef struct {
	size_t size;
	size_t tags_size;
	size_t geometry_size;
} mvt_feature_size;

typedef struct {
	size_t size;
	mvt_feature_size *features;
	size_t *values;
} mvt_layer_size;

static inline size_t
mvt_varint_size(uint64_t v)
{
	size_t n = 1;
	while (v >= 0x80)
	{
		v >>= 7;
		n++;
	}
	return n;
}

static inline uint8_t *
mvt_put_varint(uint8_t *p, uint64_t v)
{
	while (v >= 0x80)
	{
		*p++ = (uint8_t)(v | 0x80);
		v >>= 7;
	}
	*p++ = (uint8_t)v;
	return p;
}

static inline uint8_t *
mvt_put_fixed(uint8_t *p, uint64_t v, int bytes)
{
	int i;
	for (i = 0; i < bytes; i++)
		*p++ = (uint8_t)(v >> (8 * i));
	return p;
}

static inline uint64_t
mvt_zigzag64(int64_t v)
{ return v >= 0 ? ((uint64_t)v) << 1 : ((((uint64_t)(-1 - v)) << 1) | 0x01); }

/* Size of a length-delimited field with a one-byte tag */
static inline size_t
mvt_field_size(size_t len)
{ return 1 + mvt_varint_size(len) + len; }

static inline size_t
mvt_packed_size(const uint32_t *v, size_t n)
{
	size_t s = 0, i;
	for (i = 0; i < n; i++)
		s += mvt_varint_size(v[i]);
	return s;
}

static inline uint8_t *
mvt_put_bytes(uint8_t *p, uint8_t tag, ProtobufCBinaryData value)
{
	*p++ = tag;
	p = mvt_put_varint(p, value.len);
	if (value.len)
		memcpy(p, value.data, value.len);
	return p + value.len;
}

static size_t
mvt_value_size(const VectorTile__Tile__Value *v)
{
	switch (v->test_oneof_case)
	{
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_STRING_VALUE:
		return mvt_field_size(v->string_value.len);
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_FLOAT_VALUE:
		return 1 + 4;
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_DOUBLE_VALUE:
		return 1 + 8;
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_INT_VALUE:
		return 1 + mvt_varint_size((uint64_t)v->int_value);
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_UINT_VALUE:
		return 1 + mvt_varint_size(v->uint_value);
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_SINT_VALUE:
		return 1 + mvt_varint_size(mvt_zigzag64(v->sint_value));
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_BOOL_VALUE:
		return 1 + 1;
	default:
		return 0;
	}
}

static uint8_t *
mvt_put_value(uint8_t *p, const VectorTile__Tile__Value *v)
{
	union {
		float f;
		uint32_t u;
	} f32;
	union {
		double d;
		uint64_t u;
	} f64;

	switch (v->test_oneof_case)
	{
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_STRING_VALUE:
		return mvt_put_bytes(p, (1 << 3) | 2, v->string_value);
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_FLOAT_VALUE:
		*p++ = (2 << 3) | 5;
		f32.f = v->float_value;
		return mvt_put_fixed(p, f32.u, 4);
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_DOUBLE_VALUE:
		*p++ = (3 << 3) | 1;
		f64.d = v->double_value;
		return mvt_put_fixed(p, f64.u, 8);
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_INT_VALUE:
		*p++ = (4 << 3);
		return mvt_put_varint(p, (uint64_t)v->int_value);
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_UINT_VALUE:
		*p++ = (5 << 3);
		return mvt_put_varint(p, v->uint_value);
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_SINT_VALUE:
		*p++ = (6 << 3);
		return mvt_put_varint(p, mvt_zigzag64(v->sint_value));
	case VECTOR_TILE__TILE__VALUE__TEST_ONEOF_BOOL_VALUE:
		*p++ = (7 << 3);
		*p++ = v->bool_value ? 1 : 0;
		return p;
	default:
		return p;
	}
}

static size_t
mvt_feature_size_of(const VectorTile__Tile__Feature *f, mvt_feature_size *fs)
{
	size_t s = 0;
	if (f->has_id)
		s += 1 + mvt_varint_size(f->id);
	fs->tags_size = mvt_packed_size(f->tags, f->n_tags);
	if (f->n_tags)
		s += mvt_field_size(fs->tags_size);
	s += 1 + mvt_varint_size((uint64_t)(int64_t)(int32_t)f->type);
	fs->geometry_size = mvt_packed_size(f->geometry, f->n_geometry);
	if (f->n_geometry)
		s += mvt_field_size(fs->geometry_size);
	fs->size = s;
	return s;
}

static uint8_t *
mvt_put_feature(uint8_t *p, const VectorTile__Tile__Feature *f, const mvt_feature_size *fs)
{
	size_t i;
	if (f->has_id)
	{
		*p++ = (1 << 3);
		p = mvt_put_varint(p, f->id);
	}
	if (f->n_tags)
	{
		*p++ = (2 << 3) | 2;
		p = mvt_put_varint(p, fs->tags_size);
		for (i = 0; i < f->n_tags; i++)
			p = mvt_put_varint(p, f->tags[i]);
	}
	*p++ = (3 << 3);
	p = mvt_put_varint(p, (uint64_t)(int64_t)(int32_t)f->type);
	if (f->n_geometry)
	{
		*p++ = (4 << 3) | 2;
		p = mvt_put_varint(p, fs->geometry_size);
		for (i = 0; i < f->n_geometry; i++)
			p = mvt_put_varint(p, f->geometry[i]);
	}
	return p;
}

/* Sizes the layer, or returns false when a message in it has unknown fields */
static bool
mvt_layer_size_of(const VectorTile__Tile__Layer *l, mvt_layer_size *ls)
{
	size_t s = mvt_field_size(l->name.len), i;

	if (l->base.n_unknown_fields)
		return false;
	ls->features = palloc(sizeof(mvt_feature_size) * (l->n_features ? l->n_features : 1));
	ls->values = palloc(sizeof(size_t) * (l->n_values ? l->n_values : 1));
	for (i = 0; i < l->n_features; i++)
	{
		if (l->features[i]->base.n_unknown_fields)
			return false;
		s += mvt_field_size(mvt_feature_size_of(l->features[i], &ls->features[i]));
	}
	for (i = 0; i < l->n_keys; i++)
		s += mvt_field_size(l->keys[i].len);
	for (i = 0; i < l->n_values; i++)
	{
		if (l->values[i]->base.n_unknown_fields)
			return false;
		ls->values[i] = mvt_value_size(l->values[i]);
		s += mvt_field_size(ls->values[i]);
	}
	s += 1 + mvt_varint_size(l->extent);
	s += 1 + mvt_varint_size(l->version);
	ls->size = s;
	return true;
}

static uint8_t *
mvt_put_layer(uint8_t *p, const VectorTile__Tile__Layer *l, const mvt_layer_size *ls)
{
	size_t i;
	p = mvt_put_bytes(p, (1 << 3) | 2, l->name);
	for (i = 0; i < l->n_features; i++)
	{
		*p++ = (2 << 3) | 2;
		p = mvt_put_varint(p, ls->features[i].size);
		p = mvt_put_feature(p, l->features[i], &ls->features[i]);
	}
	for (i = 0; i < l->n_keys; i++)
		p = mvt_put_bytes(p, (3 << 3) | 2, l->keys[i]);
	for (i = 0; i < l->n_values; i++)
	{
		*p++ = (4 << 3) | 2;
		p = mvt_put_varint(p, ls->values[i]);
		p = mvt_put_value(p, l->values[i]);
	}
	*p++ = (5 << 3);
	p = mvt_put_varint(p, l->extent);
	*p++ = (15 << 3);
	p = mvt_put_varint(p, l->version);
	return p;
}

static bytea *
mvt_tile_pack(const VectorTile__Tile *tile)
{
	mvt_layer_size *ls = palloc(sizeof(mvt_layer_size) * (tile->n_layers ? tile->n_layers : 1));
	size_t len = 0, i;
	uint8_t *p;
	bytea *ba;

	for (i = 0; i < tile->n_layers && !tile->base.n_unknown_fields; i++)
	{
		if (!mvt_layer_size_of(tile->layers[i], &ls[i]))
			break;
		len += mvt_field_size(ls[i].size);
	}
	if (tile->base.n_unknown_fields || i < tile->n_layers)
	{
		len = vector_tile__tile__get_packed_size(tile);
		ba = palloc(VARHDRSZ + len);
		vector_tile__tile__pack(tile, (uint8_t *)VARDATA(ba));
		SET_VARSIZE(ba, VARHDRSZ + len);
		return ba;
	}

	ba = palloc(VARHDRSZ + len);
	SET_VARSIZE(ba, VARHDRSZ + len);
	p = (uint8_t *)VARDATA(ba);
	for (i = 0; i < tile->n_layers; i++)
	{
		*p++ = (3 << 3) | 2;
		p = mvt_put_varint(p, ls[i].size);
		p = mvt_put_layer(p, tile->layers[i], &ls[i]);
	}
	return ba;
}

static bytea *
mvt_ctx_to_bytea(mvt_agg_context *ctx)
{
	/* Fill out the tile slot, if it's not already filled. */
	/* We should only have a filled slot when all the work of building */
	/* out the data is complete, so after a serialize/deserialize cycle */
	/* or after a context combine */
	bytea *ba;

	if (!ctx)
	{
		ba = palloc(VARHDRSZ);
		SET_VARSIZE(ba, VARHDRSZ);
		return ba;
	}
	if (!ctx->tile)
	{
		ctx->tile = mvt_ctx_to_tile(ctx);
	}

	/* Zero features => empty bytea output */
	if (ctx->layer && ctx->layer->n_features == 0)
	{
		ba = palloc(VARHDRSZ);
		SET_VARSIZE(ba, VARHDRSZ);
		return ba;
	}

	/* Serialize the Tile */
	return mvt_tile_pack(ctx->tile);
}

bytea *
mvt_ctx_serialize(mvt_agg_context *ctx)
{
	return mvt_ctx_to_bytea(ctx);
}

static void *
mvt_allocator(__attribute__((__unused__)) void *data, size_t size)
{
	return palloc(size);
}

static void
mvt_deallocator(__attribute__((__unused__)) void *data, void *ptr)
{
	return pfree(ptr);
}

VectorTile__Tile *
mvt_unpack(const bytea *ba)
{
	ProtobufCAllocator allocator = {mvt_allocator, mvt_deallocator, NULL};
	return vector_tile__tile__unpack(&allocator, VARSIZE_ANY_EXHDR(ba), (const uint8_t *)VARDATA_ANY(ba));
}

mvt_agg_context *
mvt_ctx_deserialize(const bytea *ba)
{
	VectorTile__Tile *tile = mvt_unpack(ba);
	mvt_agg_context *ctx = palloc(sizeof(mvt_agg_context));
	memset(ctx, 0, sizeof(mvt_agg_context));
	ctx->tile = tile;
	return ctx;
}

/**
 * Combine 2 layers. This is going to push everything from layer2 into layer1
 * We can do this because both sources and the result live in the same aggregation context
 * so we are good as long as we don't free anything from the sources
 *
 * TODO: Apply hash to remove duplicates (https://trac.osgeo.org/postgis/ticket/4310)
 */
static VectorTile__Tile__Layer *
vectortile_layer_combine(VectorTile__Tile__Layer *layer, VectorTile__Tile__Layer *layer2)
{
	const uint32_t key_offset = layer->n_keys;
	const uint32_t value_offset = layer->n_values;
	const uint32_t feature_offset = layer->n_features;

	if (!layer->n_keys)
	{
		layer->keys = layer2->keys;
		layer->n_keys = layer2->n_keys;
	}
	else if (layer2->n_keys)
	{
		layer->keys = repalloc(layer->keys, sizeof(*layer->keys) * (layer->n_keys + layer2->n_keys));
		memcpy(&layer->keys[key_offset], layer2->keys, sizeof(*layer->keys) * layer2->n_keys);
		layer->n_keys += layer2->n_keys;
	}

	if (!layer->n_values)
	{
		layer->values = layer2->values;
		layer->n_values = layer2->n_values;
	}
	else if (layer2->n_values)
	{
		layer->values =
		    repalloc(layer->values, sizeof(VectorTile__Tile__Value *) * (layer->n_values + layer2->n_values));
		memcpy(
		    &layer->values[value_offset], layer2->values, sizeof(VectorTile__Tile__Value *) * layer2->n_values);
		layer->n_values += layer2->n_values;
	}

	if (!layer->n_features)
	{
		layer->features = layer2->features;
		layer->n_features = layer2->n_features;
	}
	else if (layer2->n_features)
	{
		layer->features = repalloc(
		    layer->features, sizeof(VectorTile__Tile__Feature *) * (layer->n_features + layer2->n_features));
		memcpy(&layer->features[feature_offset], layer2->features, sizeof(char *) * layer2->n_features);
		layer->n_features += layer2->n_features;
		/* We need to adapt the indexes of the copied features */
		for (uint32_t i = feature_offset; i < layer->n_features; i++)
		{
			for (uint32_t t = 0; t < layer->features[i]->n_tags; t += 2)
			{
				layer->features[i]->tags[t] += key_offset;
				layer->features[i]->tags[t + 1] += value_offset;
			}
		}
	}

	return layer;
}

static VectorTile__Tile *
vectortile_tile_combine(VectorTile__Tile *tile1, VectorTile__Tile *tile2)
{
	uint32_t i, j;
	VectorTile__Tile *tile;

	/* Hopelessly messing up memory ownership here */
	if (tile1->n_layers == 0 && tile2->n_layers == 0)
		return tile1;
	else if (tile1->n_layers == 0)
		return tile2;
	else if (tile2->n_layers == 0)
		return tile1;

	tile = palloc(sizeof(VectorTile__Tile));
	vector_tile__tile__init(tile);
	tile->layers = palloc(sizeof(void *));
	tile->n_layers = 0;

	/* Merge all matching layers in the files (basically always only one) */
	for (i = 0; i < tile1->n_layers; i++)
	{
		for (j = 0; j < tile2->n_layers; j++)
		{
			VectorTile__Tile__Layer *l1 = tile1->layers[i];
			VectorTile__Tile__Layer *l2 = tile2->layers[j];
			if (l1->name.len == l2->name.len &&
			    (!l1->name.len || memcmp(l1->name.data, l2->name.data, l1->name.len) == 0))
			{
				VectorTile__Tile__Layer *layer = vectortile_layer_combine(l1, l2);
				if (!layer)
					continue;
				tile->layers[tile->n_layers++] = layer;
				/* Add a spare slot at the end of the array */
				tile->layers = repalloc(tile->layers, (tile->n_layers + 1) * sizeof(void *));
			}
		}
	}
	return tile;
}

mvt_agg_context *
mvt_ctx_combine(mvt_agg_context *ctx1, mvt_agg_context *ctx2)
{
	if (ctx1 || ctx2)
	{
		if (ctx1 && !ctx2)
			return ctx1;
		if (ctx2 && !ctx1)
			return ctx2;
		if (ctx1 && ctx2 && ctx1->tile && ctx2->tile)
		{
			mvt_agg_context *ctxnew = palloc(sizeof(mvt_agg_context));
			memset(ctxnew, 0, sizeof(mvt_agg_context));
			ctxnew->tile = vectortile_tile_combine(ctx1->tile, ctx2->tile);
			return ctxnew;
		}
		else
		{
			elog(DEBUG2, "ctx1->tile = %p", ctx1->tile);
			elog(DEBUG2, "ctx2->tile = %p", ctx2->tile);
			elog(ERROR, "%s: unable to combine contexts where tile attribute is null", __func__);
			return NULL;
		}
	}
	else
	{
		return NULL;
	}
}

/**
 * Finalize aggregation.
 *
 * Encode keys and values and put the aggregated Layer message into
 * a Tile message and returns it packed as a bytea.
 */
bytea *
mvt_agg_finalfn(mvt_agg_context *ctx)
{
	return mvt_ctx_to_bytea(ctx);
}

#endif
