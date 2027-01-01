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
 * Copyright (C) 2021 Björn Harrtell <bjorn@wololo.org>
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include <math.h>
#include "flatgeobuf.h"
#include "funcapi.h"
#include "parser/parse_type.h"
#include "pgtime.h"
#include "utils/timestamp.h"
#include "utils/lsyscache.h"
#include "miscadmin.h"
#include "utils/date.h"
#include "utils/datetime.h"
#include "utils/jsonb.h"

static uint16_t
flatgeobuf_le16(uint16_t v)
{
#if IS_BIG_ENDIAN
	return (uint16_t)((v << 8) | (v >> 8));
#else
	return v;
#endif
}

static uint32_t
flatgeobuf_le32(uint32_t v)
{
#if IS_BIG_ENDIAN
	return ((v & UINT32_C(0x000000ff)) << 24) | ((v & UINT32_C(0x0000ff00)) << 8) |
	       ((v & UINT32_C(0x00ff0000)) >> 8) | ((v & UINT32_C(0xff000000)) >> 24);
#else
	return v;
#endif
}

static uint64_t
flatgeobuf_le64(uint64_t v)
{
#if IS_BIG_ENDIAN
	return ((v & UINT64_C(0x00000000000000ff)) << 56) | ((v & UINT64_C(0x000000000000ff00)) << 40) |
	       ((v & UINT64_C(0x0000000000ff0000)) << 24) | ((v & UINT64_C(0x00000000ff000000)) << 8) |
	       ((v & UINT64_C(0x000000ff00000000)) >> 8) | ((v & UINT64_C(0x0000ff0000000000)) >> 24) |
	       ((v & UINT64_C(0x00ff000000000000)) >> 40) | ((v & UINT64_C(0xff00000000000000)) >> 56);
#else
	return v;
#endif
}

static void
flatgeobuf_write_le16(uint8_t *dst, uint16_t v)
{
	v = flatgeobuf_le16(v);
	memcpy(dst, &v, sizeof(v));
}

static void
flatgeobuf_write_le32(uint8_t *dst, uint32_t v)
{
	v = flatgeobuf_le32(v);
	memcpy(dst, &v, sizeof(v));
}

static void
flatgeobuf_write_le64(uint8_t *dst, uint64_t v)
{
	v = flatgeobuf_le64(v);
	memcpy(dst, &v, sizeof(v));
}

static uint16_t
flatgeobuf_read_le16(const uint8_t *src)
{
	uint16_t v;
	memcpy(&v, src, sizeof(v));
	return flatgeobuf_le16(v);
}

static uint32_t
flatgeobuf_read_le32(const uint8_t *src)
{
	uint32_t v;
	memcpy(&v, src, sizeof(v));
	return flatgeobuf_le32(v);
}

static uint64_t
flatgeobuf_read_le64(const uint8_t *src)
{
	uint64_t v;
	memcpy(&v, src, sizeof(v));
	return flatgeobuf_le64(v);
}

static float
flatgeobuf_read_float_le(const uint8_t *src)
{
	uint32_t bits = flatgeobuf_read_le32(src);
	float value;
	memcpy(&value, &bits, sizeof(value));
	return value;
}

static double
flatgeobuf_read_double_le(const uint8_t *src)
{
	uint64_t bits = flatgeobuf_read_le64(src);
	double value;
	memcpy(&value, &bits, sizeof(value));
	return value;
}

static void
flatgeobuf_write_float_le(uint8_t *dst, float value)
{
	uint32_t bits;
	memcpy(&bits, &value, sizeof(bits));
	flatgeobuf_write_le32(dst, bits);
}

static void
flatgeobuf_write_double_le(uint8_t *dst, double value)
{
	uint64_t bits;
	memcpy(&bits, &value, sizeof(bits));
	flatgeobuf_write_le64(dst, bits);
}

static uint8_t
get_column_type(Oid typoid)
{
	switch (typoid)
	{
	case BOOLOID:
		return flatgeobuf_column_type_bool;
	case INT2OID:
		return flatgeobuf_column_type_short;
	case INT4OID:
		return flatgeobuf_column_type_int;
	case INT8OID:
		return flatgeobuf_column_type_long;
	case FLOAT4OID:
		return flatgeobuf_column_type_float;
	case FLOAT8OID:
		return flatgeobuf_column_type_double;
	case TEXTOID:
	case VARCHAROID:
	case DATEOID:
	case TIMEOID:
	case TIMESTAMPOID:
		return flatgeobuf_column_type_string;
	case TIMESTAMPTZOID:
		return flatgeobuf_column_type_datetime;
	}
	/*
	 * Only declare what encode_properties() can actually write.  Claiming a
	 * column type it has no case for used to emit the column index with no
	 * value after it, which shifts every following property in the feature.
	 */
	elog(ERROR, "flatgeobuf: column type not supported: '%s'", format_type_be(typoid));
}

static void
inspect_table(struct flatgeobuf_agg_ctx *ctx)
{
	flatgeobuf_column *c;
	flatgeobuf_column **columns;
	uint32_t columns_size = 0;
	TupleDesc tupdesc;
	int natts;
	bool geom_found = false;

	POSTGIS_DEBUG(2, "calling inspect_table");

	pg_rowtype_layout_init(&ctx->layout, ctx->row);
	tupdesc = ctx->layout.tupdesc;
	natts = tupdesc->natts;
	columns = palloc(sizeof(flatgeobuf_column *) * natts);

	// inspect columns
	// NOTE: last element will be unused if geom attr is found
	for (int i = 0; i < natts; i++)
	{
		Oid typoid = getBaseType(TupleDescAttr(tupdesc, i)->atttypid);
		const char *key = TupleDescAttr(tupdesc, i)->attname.data;
		POSTGIS_DEBUGF(2, "inspecting column definition for %s with oid %d", key, typoid);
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
			if (!geom_found && strcmp(key, ctx->geom_name) == 0)
			{
				/* Geography carries the same coordinates; keep rejecting other types. */
				if (typoid != postgis_oid(GEOMETRYOID) && typoid != postgis_oid(GEOGRAPHYOID))
					elog(ERROR, "%s: Column '%s' is not of geometry type", __func__, key);
				ctx->geom_index = i;
				geom_found = true;
				continue;
			}
		}
		POSTGIS_DEBUGF(2, "creating column definition for %s with oid %d", key, typoid);

		c = (flatgeobuf_column *)palloc0(sizeof(flatgeobuf_column));
		c->name = pstrdup(key);
		c->type = get_column_type(typoid);
		columns[columns_size] = c;
		columns_size++;
	}

	if (!geom_found)
		elog(ERROR, "no geom column found");

	if (columns_size > 0)
	{
		ctx->ctx->columns = columns;
		ctx->ctx->columns_size = columns_size;
	}
}

// ensure properties has room for at least size
static void
ensure_properties_size(struct flatgeobuf_agg_ctx *ctx, size_t size)
{
	if (ctx->ctx->properties_size == 0)
	{
		ctx->ctx->properties_size = 1024 * 4;
		POSTGIS_DEBUGF(2, "flatgeobuf: properties buffer to size %d", ctx->ctx->properties_size);
		ctx->ctx->properties = palloc(ctx->ctx->properties_size);
	}
	if (ctx->ctx->properties_size < size)
	{
		ctx->ctx->properties_size = ctx->ctx->properties_size * 2;
		POSTGIS_DEBUGF(2, "flatgeobuf: reallocating properties buffer to size %d", ctx->ctx->properties_size);
		ctx->ctx->properties = repalloc(ctx->ctx->properties, ctx->ctx->properties_size);
		ensure_properties_size(ctx, size);
	}
}

static size_t
flatgeobuf_write_string_property(struct flatgeobuf_agg_ctx *ctx, size_t offset, const char *value)
{
	size_t length = strlen(value);
	uint32_t encoded_length;

	if (length > UINT32_MAX - sizeof(encoded_length) || offset > UINT32_MAX - sizeof(encoded_length) - length)
		elog(ERROR, "flatgeobuf: property string exceeds the supported size");

	encoded_length = (uint32_t)length;
	ensure_properties_size(ctx, offset + sizeof(encoded_length) + length);
	flatgeobuf_write_le32(ctx->ctx->properties + offset, encoded_length);
	memcpy(ctx->ctx->properties + offset + sizeof(encoded_length), value, length);
	return offset + sizeof(encoded_length) + length;
}

// ensure items have room for at least ctx->ctx->features_count + 1
static void
ensure_items_len(struct flatgeobuf_agg_ctx *ctx)
{
	if (ctx->ctx->features_count == 0)
	{
		ctx->ctx->items_len = 32;
		ctx->ctx->items = palloc(sizeof(flatgeobuf_item *) * ctx->ctx->items_len);
	}
	if (ctx->ctx->items_len < (ctx->ctx->features_count + 1))
	{
		ctx->ctx->items_len = ctx->ctx->items_len * 2;
		POSTGIS_DEBUGF(2, "flatgeobuf: reallocating items to len %lld", ctx->ctx->items_len);
		ctx->ctx->items = repalloc(ctx->ctx->items, sizeof(flatgeobuf_item *) * ctx->ctx->items_len);
		ensure_items_len(ctx);
	}
}

static void
encode_properties(flatgeobuf_agg_ctx *ctx)
{
	uint16_t ci = 0;
	size_t offset = 0;
	Datum datum;
	bool isnull;
	Oid typoid;
	uint32_t i;

	uint8_t byte_value;
	int16_t short_value;
	int32_t int_value;
	int64_t long_value;
	float float_value;
	double double_value;
	char *string_value;

	// Jsonb *jb;

	for (i = 0; i < (uint32_t)ctx->layout.tupdesc->natts; i++)
	{
		if (ctx->geom_index == i)
			continue;
		datum = GetAttributeByNum(ctx->row, i + 1, &isnull);
		if (isnull)
		{
			/* a NULL still occupies a column index, only the value is absent */
			ci++;
			continue;
		}
		typoid = getBaseType(TupleDescAttr(ctx->layout.tupdesc, i)->atttypid);
		ensure_properties_size(ctx, offset + sizeof(ci));
		flatgeobuf_write_le16(ctx->ctx->properties + offset, ci);
		offset += sizeof(ci);
		switch (typoid)
		{
		case BOOLOID:
			byte_value = DatumGetBool(datum) ? 1 : 0;
			ensure_properties_size(ctx, offset + sizeof(byte_value));
			memcpy(ctx->ctx->properties + offset, &byte_value, sizeof(byte_value));
			offset += sizeof(byte_value);
			break;
		case INT2OID:
			short_value = DatumGetInt16(datum);
			ensure_properties_size(ctx, offset + sizeof(short_value));
			flatgeobuf_write_le16(ctx->ctx->properties + offset, (uint16_t)short_value);
			offset += sizeof(short_value);
			break;
		case INT4OID:
			int_value = DatumGetInt32(datum);
			ensure_properties_size(ctx, offset + sizeof(int_value));
			flatgeobuf_write_le32(ctx->ctx->properties + offset, (uint32_t)int_value);
			offset += sizeof(int_value);
			break;
		case INT8OID:
			long_value = DatumGetInt64(datum);
			ensure_properties_size(ctx, offset + sizeof(long_value));
			flatgeobuf_write_le64(ctx->ctx->properties + offset, (uint64_t)long_value);
			offset += sizeof(long_value);
			break;
		case FLOAT4OID:
			float_value = DatumGetFloat4(datum);
			ensure_properties_size(ctx, offset + sizeof(float_value));
			flatgeobuf_write_float_le(ctx->ctx->properties + offset, float_value);
			offset += sizeof(float_value);
			break;
		case FLOAT8OID:
			double_value = DatumGetFloat8(datum);
			ensure_properties_size(ctx, offset + sizeof(double_value));
			flatgeobuf_write_double_le(ctx->ctx->properties + offset, double_value);
			offset += sizeof(double_value);
			break;
		case TEXTOID:
		case VARCHAROID:
			string_value = text_to_cstring(DatumGetTextP(datum));
			offset = flatgeobuf_write_string_property(ctx, offset, string_value);
			break;
		case DATEOID: {
			DateADT date = DatumGetDateADT(datum);
			struct pg_tm tm = {0};

			if (DATE_NOT_FINITE(date))
				ereport(ERROR,
					(errcode(ERRCODE_DATETIME_VALUE_OUT_OF_RANGE),
					 errmsg("ST_AsFlatGeobuf: cannot write infinite date")));
			/* Keep temporal values as strings; FlatGeobuf has no date-only type. */
			j2date(date + POSTGRES_EPOCH_JDATE, &tm.tm_year, &tm.tm_mon, &tm.tm_mday);
			string_value = palloc(MAXDATELEN + 1);
			EncodeDateOnly(&tm, USE_ISO_DATES, string_value);
			offset = flatgeobuf_write_string_property(ctx, offset, string_value);
			break;
		}
		case TIMEOID: {
			struct pg_tm tm = {0};
			fsec_t fsec;

			dt2time((Timestamp)DatumGetTimeADT(datum), &tm.tm_hour, &tm.tm_min, &tm.tm_sec, &fsec);
			string_value = palloc(MAXDATELEN + 1);
			EncodeTimeOnly(&tm, fsec, false, 0, USE_ISO_DATES, string_value);
			offset = flatgeobuf_write_string_property(ctx, offset, string_value);
			break;
		}
		case TIMESTAMPOID: {
			Timestamp timestamp = DatumGetTimestamp(datum);
			struct pg_tm tm;
			fsec_t fsec;

			if (TIMESTAMP_NOT_FINITE(timestamp) ||
			    timestamp2tm(timestamp, NULL, &tm, &fsec, NULL, NULL) != 0)
				ereport(ERROR,
					(errcode(ERRCODE_DATETIME_VALUE_OUT_OF_RANGE),
					 errmsg("ST_AsFlatGeobuf: cannot write infinite or out-of-range timestamp")));
			string_value = palloc(MAXDATELEN + 1);
			EncodeDateTime(&tm, fsec, false, 0, NULL, USE_ISO_DATES, string_value);
			offset = flatgeobuf_write_string_property(ctx, offset, string_value);
			break;
		}
		case TIMESTAMPTZOID: {
			struct pg_tm tm;
			fsec_t fsec;
			int tz;
			const char *tzn = NULL;
			TimestampTz timestamp;
			timestamp = DatumGetTimestampTz(datum);
			if (TIMESTAMP_NOT_FINITE(timestamp) ||
			    timestamp2tm(timestamp, &tz, &tm, &fsec, &tzn, NULL) != 0)
				ereport(ERROR,
					(errcode(ERRCODE_DATETIME_VALUE_OUT_OF_RANGE),
					 errmsg("ST_AsFlatGeobuf: cannot write infinite or out-of-range timestamp")));
			string_value = palloc(MAXDATELEN + 1);
			EncodeDateTime(&tm, fsec, true, tz, tzn, USE_ISO_DATES, string_value);
			offset = flatgeobuf_write_string_property(ctx, offset, string_value);
			break;
		}
		}
		ci++;
	}

	ctx->ctx->properties_len = offset;
	if (offset > 0)
		POSTGIS_DEBUGF(3, "offset %ld", offset);
}

void
flatgeobuf_check_magicbytes(struct flatgeobuf_decode_ctx *ctx)
{
	uint8_t *buf;
	uint32_t i;

	if (ctx->ctx->offset > ctx->ctx->size || FLATGEOBUF_MAGICBYTES_SIZE > ctx->ctx->size - ctx->ctx->offset)
		elog(ERROR, "Data is not FlatGeobuf");

	buf = ctx->ctx->buf + ctx->ctx->offset;
	for (i = 0; i < FLATGEOBUF_MAGICBYTES_SIZE / 2; i++)
		if (buf[i] != flatgeobuf_magicbytes[i])
			elog(ERROR, "Data is not FlatGeobuf");
	ctx->ctx->offset += FLATGEOBUF_MAGICBYTES_SIZE;
}

void
flatgeobuf_check_sizeprefix(flatgeobuf_ctx *ctx)
{
	uint64_t remaining;
	uint32_t size;

	if (ctx->offset > ctx->size)
		elog(ERROR, "flatgeobuf: read past end of input");

	remaining = ctx->size - ctx->offset;
	if (remaining < sizeof(uint32_t))
		elog(ERROR, "flatgeobuf: truncated size prefix");

	size = flatgeobuf_read_le32(ctx->buf + ctx->offset);
	if ((uint64_t)size > remaining - sizeof(uint32_t))
		elog(ERROR, "flatgeobuf: size prefix exceeds remaining input");
}

static void
decode_properties(struct flatgeobuf_decode_ctx *ctx, Datum *values, bool *isnull)
{
	uint16_t i, ci;
	flatgeobuf_column *column;
	uint8_t type;
	uint32_t offset = 0;
	uint8_t *data = ctx->ctx->properties;
	uint32_t size = ctx->ctx->properties_len;

	POSTGIS_DEBUGF(3, "flatgeobuf: decode_properties from byte array with length %d at offset %d", size, offset);

	if (size > 0 && size < (sizeof(uint16_t) + sizeof(uint8_t)))
		elog(ERROR, "flatgeobuf: decode_properties: Unexpected properties data size %d", size);
	while (offset + 1 < size)
	{
		if (offset + sizeof(uint16_t) > size)
			elog(ERROR, "flatgeobuf: decode_properties: Unexpected offset %d", offset);
		i = flatgeobuf_read_le16(data + offset);
		ci = i + 2;
		offset += sizeof(uint16_t);
		if (i >= ctx->ctx->columns_size)
			elog(ERROR, "flatgeobuf: decode_properties: Column index %hu out of range", i);
		column = ctx->ctx->columns[i];
		type = column->type;
		isnull[ci] = false;
		switch (type)
		{
		case flatgeobuf_column_type_bool: {
			uint8_t value;
			if (offset + sizeof(uint8_t) > size)
				elog(ERROR, "flatgeobuf: decode_properties: Invalid size for bool value");
			memcpy(&value, data + offset, sizeof(uint8_t));
			values[ci] = BoolGetDatum(value);
			offset += sizeof(uint8_t);
			break;
		}
		case flatgeobuf_column_type_byte: {
			char value;
			if (offset + sizeof(char) > size)
				elog(ERROR, "flatgeobuf: decode_properties: Invalid size for byte value");
			memcpy(&value, data + offset, sizeof(char));
			values[ci] = CharGetDatum(value);
			offset += sizeof(char);
			break;
		}
		case flatgeobuf_column_type_ubyte: {
			uint8_t value;
			if (offset + sizeof(uint8_t) > size)
				elog(ERROR, "flatgeobuf: decode_properties: Invalid size for ubyte value");
			memcpy(&value, data + offset, sizeof(uint8_t));
			values[ci] = UInt8GetDatum(value);
			offset += sizeof(uint8_t);
			break;
		}
		case flatgeobuf_column_type_short: {
			int16_t value;
			if (offset + sizeof(int16_t) > size)
				elog(ERROR, "flatgeobuf: decode_properties: Invalid size for short value");
			value = (int16_t)flatgeobuf_read_le16(data + offset);
			values[ci] = Int16GetDatum(value);
			offset += sizeof(int16_t);
			break;
		}
		case flatgeobuf_column_type_ushort: {
			uint16_t value;
			if (offset + sizeof(uint16_t) > size)
				elog(ERROR, "flatgeobuf: decode_properties: Invalid size for ushort value");
			value = flatgeobuf_read_le16(data + offset);
			values[ci] = UInt16GetDatum(value);
			offset += sizeof(uint16_t);
			break;
		}
		case flatgeobuf_column_type_int: {
			int32_t value;
			if (offset + sizeof(int32_t) > size)
				elog(ERROR, "flatgeobuf: decode_properties: Invalid size for int value");
			value = (int32_t)flatgeobuf_read_le32(data + offset);
			values[ci] = Int32GetDatum(value);
			offset += sizeof(int32_t);
			break;
		}
		case flatgeobuf_column_type_uint: {
			uint32_t value;
			if (offset + sizeof(uint32_t) > size)
				elog(ERROR, "flatgeobuf: decode_properties: Invalid size for uint value");
			value = flatgeobuf_read_le32(data + offset);
			values[ci] = Int64GetDatum((int64_t)(uint64_t)value);
			offset += sizeof(uint32_t);
			break;
		}
		case flatgeobuf_column_type_long: {
			int64_t value;
			if (offset + sizeof(int64_t) > size)
				elog(ERROR, "flatgeobuf: decode_properties: Invalid size for long value");
			value = (int64_t)flatgeobuf_read_le64(data + offset);
			values[ci] = Int64GetDatum(value);
			offset += sizeof(int64_t);
			break;
		}
		case flatgeobuf_column_type_ulong: {
			uint64_t value;
			if (offset + sizeof(uint64_t) > size)
				elog(ERROR, "flatgeobuf: decode_properties: Invalid size for ulong value");
			value = flatgeobuf_read_le64(data + offset);
			values[ci] = UInt64GetDatum(value);
			offset += sizeof(uint64_t);
			break;
		}
		case flatgeobuf_column_type_float: {
			float value;
			if (offset + sizeof(float) > size)
				elog(ERROR, "flatgeobuf: decode_properties: Invalid size for float value");
			value = flatgeobuf_read_float_le(data + offset);
			values[ci] = Float4GetDatum(value);
			offset += sizeof(float);
			break;
		}
		case flatgeobuf_column_type_double: {
			double value;
			if (offset + sizeof(double) > size)
				elog(ERROR, "flatgeobuf: decode_properties: Invalid size for double value");
			value = flatgeobuf_read_double_le(data + offset);
			values[ci] = Float8GetDatum(value);
			offset += sizeof(double);
			break;
		}
		case flatgeobuf_column_type_string: {
			uint32_t len;
			Oid pgtype;
			if (offset + sizeof(len) > size)
				elog(ERROR, "flatgeobuf: decode_properties: Invalid size for string value");
			len = flatgeobuf_read_le32(data + offset);
			offset += sizeof(len);
			if (len > size - offset)
				elog(ERROR, "flatgeobuf: decode_properties: string length exceeds buffer");
			pgtype = getBaseType(TupleDescAttr(ctx->tupdesc, ci)->atttypid);
			if (pgtype == DATEOID || pgtype == TIMEOID || pgtype == TIMESTAMPOID)
			{
				Oid input_func;
				Oid input_param;
				char *input = pnstrdup((const char *)data + offset, len);

				getTypeInputInfo(pgtype, &input_func, &input_param);
				values[ci] = OidInputFunctionCall(input_func, input, input_param, -1);
			}
			else
				values[ci] =
				    PointerGetDatum(cstring_to_text_with_len((const char *)data + offset, len));
			offset += len;
			break;
		}
		case flatgeobuf_column_type_datetime: {
			uint32_t len;
			char *buf;
			char workbuf[MAXDATELEN + MAXDATEFIELDS];
			char *field[MAXDATEFIELDS];
			int ftype[MAXDATEFIELDS];
			int dtype;
			int nf;
			int rc;
			struct pg_tm tt, *tm = &tt;
			fsec_t fsec;
			int tzp;
			TimestampTz dttz;
#if POSTGIS_PGSQL_VERSION >= 160
			DateTimeErrorExtra extra;
#endif
			if (offset + sizeof(len) > size)
				elog(ERROR, "flatgeobuf: decode_properties: Invalid size for datetime value");
			len = flatgeobuf_read_le32(data + offset);
			offset += sizeof(len);
			if (len > size - offset)
				elog(ERROR, "flatgeobuf: decode_properties: datetime length exceeds buffer");
			buf = palloc0((Size)len + 1);
			memcpy(buf, (const char *)data + offset, len);
			offset += len;
			while (len > 0 && buf[len - 1] == ' ')
				buf[--len] = '\0';
			if (ParseDateTime(
				(const char *)buf, workbuf, sizeof(workbuf), field, ftype, MAXDATEFIELDS, &nf) != 0)
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_DATETIME_FORMAT),
					 errmsg("ST_FromFlatGeobuf: invalid datetime value \"%s\"", buf)));

#if POSTGIS_PGSQL_VERSION >= 160
			rc = DecodeDateTime(field, ftype, nf, &dtype, tm, &fsec, &tzp, &extra);
#else
			rc = DecodeDateTime(field, ftype, nf, &dtype, tm, &fsec, &tzp);
#endif
			if (rc != 0 || dtype != DTK_DATE || tm2timestamp(tm, fsec, &tzp, &dttz) != 0)
				ereport(ERROR,
					(errcode(ERRCODE_INVALID_DATETIME_FORMAT),
					 errmsg("ST_FromFlatGeobuf: invalid datetime value \"%s\"", buf)));
			/* The wire value is timestamptz; convert to the requested Datum representation. */
			switch (getBaseType(TupleDescAttr(ctx->tupdesc, ci)->atttypid))
			{
			case DATEOID:
				values[ci] = DirectFunctionCall1(timestamptz_date, TimestampTzGetDatum(dttz));
				break;
			case TIMEOID:
				values[ci] = DirectFunctionCall1(timestamptz_time, TimestampTzGetDatum(dttz));
				break;
			case TIMESTAMPOID:
				values[ci] = DirectFunctionCall1(timestamptz_timestamp, TimestampTzGetDatum(dttz));
				break;
			default:
				values[ci] = TimestampTzGetDatum(dttz);
				break;
			}
			break;
		}
		// TODO: find out how to handle string to jsonb Datum
		// case FlatGeobuf_ColumnType_Json:
		// 	if (offset + sizeof(len) > size)
		// 		elog(ERROR, "flatgeobuf: decode_properties: Invalid size for json value");
		// 	len = *((uint32_t *)(data + offset));
		// 	offset += sizeof(len);
		// 	values[ci] = jsonb_from_cstring((const char *) data + offset, len);
		// 	offset += len;
		// 	break;
		default:
			elog(ERROR, "flatgeobuf: decode_properties: Unknown type %d", type);
		}
	}
}

void
flatgeobuf_decode_row(struct flatgeobuf_decode_ctx *ctx)
{
	HeapTuple heapTuple;
	uint32_t natts = ctx->tupdesc->natts;

	Datum *values = palloc0(natts * sizeof(Datum));
	bool *isnull = palloc(natts * sizeof(bool));
	for (uint32_t j = 0; j < natts; j++)
		isnull[j] = true;
	isnull[0] = false;

	/* Preserve the target Datum width: heap_form_tuple trusts the declared
	 * column type, so an int4 Datum cannot be reused for int2 or int8. */
	switch (getBaseType(TupleDescAttr(ctx->tupdesc, 0)->atttypid))
	{
	case INT2OID:
		if (ctx->fid > PG_INT16_MAX)
			ereport(ERROR,
				(errcode(ERRCODE_NUMERIC_VALUE_OUT_OF_RANGE),
				 errmsg("FlatGeobuf feature ID exceeds smallint range")));
		values[0] = Int16GetDatum(ctx->fid);
		break;
	case INT8OID:
		values[0] = Int64GetDatum(ctx->fid);
		break;
	default:
		values[0] = Int32GetDatum(ctx->fid);
		break;
	}

	flatgeobuf_check_sizeprefix(ctx->ctx);
	if (flatgeobuf_decode_feature(ctx->ctx))
		elog(ERROR, "flatgeobuf_decode_feature: unsuccessful");

	if (ctx->ctx->lwgeom != NULL)
	{
		values[1] = PointerGetDatum(geometry_serialize(ctx->ctx->lwgeom));
		isnull[1] = false;
	}
	else
	{
		POSTGIS_DEBUG(3, "geometry is null");
		isnull[1] = true;
	}

	if (natts > 2 && ctx->ctx->properties_len > 0)
		decode_properties(ctx, values, isnull);

	heapTuple = heap_form_tuple(ctx->tupdesc, values, isnull);
	ctx->result = HeapTupleGetDatum(heapTuple);
	ctx->fid++;

	POSTGIS_DEBUGF(3, "fid now %d", ctx->fid);

	if (ctx->ctx->offset > ctx->ctx->size)
		elog(ERROR, "flatgeobuf_decode_row: read past end of input");

	if (ctx->ctx->offset == ctx->ctx->size)
	{
		POSTGIS_DEBUGF(3, "reached end at %lld", ctx->ctx->offset);
		ctx->done = true;
	}
}

/**
 * Initialize aggregation context.
 */
struct flatgeobuf_agg_ctx *
flatgeobuf_agg_ctx_init(const char *geom_name, const bool create_index)
{
	struct flatgeobuf_agg_ctx *ctx;
	size_t size = VARHDRSZ + FLATGEOBUF_MAGICBYTES_SIZE;
	ctx = palloc0(sizeof(*ctx));
	ctx->ctx = palloc0(sizeof(flatgeobuf_ctx));
	ctx->ctx->buf = lwalloc(size);
	memcpy(ctx->ctx->buf + VARHDRSZ, flatgeobuf_magicbytes, FLATGEOBUF_MAGICBYTES_SIZE);
	ctx->geom_name = geom_name;
	ctx->geom_index = 0;
	ctx->ctx->features_count = 0;
	ctx->ctx->offset = size;
	ctx->layout.tupdesc = NULL;
	ctx->ctx->create_index = create_index;
	return ctx;
}

/**
 * Aggregation step.
 *
 * Expands features array if needed by a factor of 2.
 * Allocates a new feature, increment feature counter and
 * encode properties into it.
 */
void
flatgeobuf_agg_transfn(struct flatgeobuf_agg_ctx *ctx)
{
	LWGEOM *lwgeom = NULL;
	bool isnull = false;
	Datum datum;
	GSERIALIZED *gs;

	if (!ctx->layout.tupdesc)
		inspect_table(ctx);
	/*
	 * The column layout is cached from the first row, but a record argument
	 * can change shape between rows (UNION ALL of differently shaped
	 * ROW()s, or ALTER TYPE on a named composite type); reading a later row
	 * through it reinterprets its datums.  Row types that differ only in a
	 * column's typmod or collation describe the same layout and are accepted.
	 */
	else if (!pg_rowtype_layout_matches(&ctx->layout, ctx->row))
		elog(ERROR, "flatgeobuf_agg_transfn: all rows must share the same column layout");

	datum = GetAttributeByNum(ctx->row, ctx->geom_index + 1, &isnull);
	if (!isnull)
	{
		gs = (GSERIALIZED *)PG_DETOAST_DATUM_COPY(datum);
		lwgeom = lwgeom_from_gserialized(gs);
	}
	ctx->ctx->lwgeom = lwgeom;

	if (ctx->ctx->features_count == 0)
		flatgeobuf_encode_header(ctx->ctx);

	encode_properties(ctx);
	if (ctx->ctx->create_index)
		ensure_items_len(ctx);
	flatgeobuf_encode_feature(ctx->ctx);
}

/**
 * Finalize aggregation.
 *
 * Encode into Data message and return it packed as a bytea.
 */
uint8_t *
flatgeobuf_agg_finalfn(struct flatgeobuf_agg_ctx *ctx)
{
	if (ctx == NULL)
		ctx = flatgeobuf_agg_ctx_init(NULL, false);
	POSTGIS_DEBUGF(3, "called at offset %lld", ctx->ctx->offset);
	// header only result
	if (ctx->ctx->features_count == 0)
	{
		flatgeobuf_ctx final_ctx = *ctx->ctx;
		final_ctx.buf = palloc(ctx->ctx->offset);
		memcpy(final_ctx.buf, ctx->ctx->buf, ctx->ctx->offset);
		flatgeobuf_encode_header(&final_ctx);
		SET_VARSIZE(final_ctx.buf, final_ctx.offset);
		return final_ctx.buf;
	}
	else if (ctx->ctx->create_index)
	{
		/* Finalize on a scratch copy so cumulative window frames stay intact. */
		flatgeobuf_ctx final_ctx = *ctx->ctx;
		final_ctx.buf = palloc(ctx->ctx->offset);
		memcpy(final_ctx.buf, ctx->ctx->buf, ctx->ctx->offset);
		final_ctx.index_node_size = 16;
		flatgeobuf_create_index(&final_ctx);
		SET_VARSIZE(final_ctx.buf, final_ctx.offset);
		return final_ctx.buf;
	}
	SET_VARSIZE(ctx->ctx->buf, ctx->ctx->offset);
	return ctx->ctx->buf;
}
