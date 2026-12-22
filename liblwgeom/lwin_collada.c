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
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

/**
 * @file COLLADA 1.4.x / 1.5.x input routines.
 *
 **********************************************************************/

#include "liblwgeom_internal.h"

#ifdef HAVE_LIBXML2

#include <errno.h>
#include <libxml/parser.h>
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "lwascii.h"

#define COLLADA_NS_14 "http://www.collada.org/2005/11/COLLADASchema"
#define COLLADA_NS_15 "http://www.collada.org/2008/03/COLLADASchema"
#define MAX_COLLADA_DEPTH 64
#define MAX_COLLADA_INSTANCES 10000

typedef struct {
	double m[16];
	bool is_identity;
} ColladaMat4;

typedef struct {
	const char *id;
	double *values;
	size_t count;
} ColladaFloatArray;

typedef struct {
	const char *id;
	const double *floats;
	size_t nfloats;
	size_t offset;
	size_t stride;
	size_t count;
	size_t x_off;
	size_t y_off;
	size_t z_off;
	bool hasz;
} ColladaSource;

typedef struct {
	const char *id;
	size_t pos_source_idx;
} ColladaVertices;

typedef struct {
	ColladaFloatArray *arrays;
	size_t narrays;
	size_t maxarrays;
	ColladaSource *sources;
	size_t nsources;
	size_t maxsources;
	ColladaVertices *vertices;
	size_t nvertices;
	size_t maxvertices;
} ColladaMeshCtx;

typedef struct {
	xmlParserCtxtPtr parser;
	xmlDocPtr doc;
	xmlChar *value;
	xmlChar *scratch;
	const xmlChar *ns_href;
	const char *errdetail;
	bool rejected_dtd;
	uint32_t instances;
} ColladaReader;

typedef struct {
	LWGEOM **geoms;
	uint32_t count;
	uint32_t capacity;
} ColladaPartList;

static void
lw_collada_cleanup(void *arg)
{
	ColladaReader *reader = (ColladaReader *)arg;

	if (reader->value)
		xmlFree(reader->value);
	if (reader->scratch)
		xmlFree(reader->scratch);
	if (reader->parser)
		xmlFreeParserCtxt(reader->parser);
	if (reader->doc)
		xmlFreeDoc(reader->doc);
	reader->value = NULL;
	reader->scratch = NULL;
	reader->parser = NULL;
	reader->doc = NULL;
}

static void *
collada_error(ColladaReader *reader, const char *detail)
{
	if (!reader->errdetail)
		reader->errdetail = detail;
	return NULL;
}

static bool
collada_error_false(ColladaReader *reader, const char *detail)
{
	collada_error(reader, detail);
	return false;
}

static const char *
collada_attr(ColladaReader *reader, const xmlNode *node, const char *name)
{
	if (reader->value)
		xmlFree(reader->value);
	reader->value = xmlGetNoNsProp(node, BAD_CAST name);
	return reader->value ? (const char *)reader->value : NULL;
}

static const char *
collada_content(ColladaReader *reader, const xmlNode *node)
{
	if (reader->scratch)
		xmlFree(reader->scratch);
	reader->scratch = xmlNodeGetContent(node);
	return reader->scratch ? (const char *)reader->scratch : "";
}

static bool
collada_node_is(const ColladaReader *reader, const xmlNode *node, const char *name)
{
	if (!node || node->type != XML_ELEMENT_NODE || !xmlStrEqual(node->name, BAD_CAST name))
		return false;
	if (!reader->ns_href)
		return node->ns == NULL;
	return node->ns && xmlStrEqual(node->ns->href, reader->ns_href);
}

static const char *
collada_skip_space(const char *p)
{
	while (lw_ascii_isspace((unsigned char)*p))
		p++;
	return p;
}

static bool
collada_parse_u64(ColladaReader *reader, const char *str, uint64_t *out, const char *errmsg)
{
	char *end;
	unsigned long long val;
	const char *p = collada_skip_space(str);

	if (!*p || *p == '-')
		return collada_error_false(reader, errmsg);
	errno = 0;
	val = strtoull(p, &end, 10);
	if (end == p || errno == ERANGE)
		return collada_error_false(reader, errmsg);
	end = (char *)collada_skip_space(end);
	if (*end != '\0')
		return collada_error_false(reader, errmsg);
	*out = (uint64_t)val;
	return true;
}

static bool
collada_parse_double_list(ColladaReader *reader,
			  const char *cursor,
			  double **out_vals,
			  size_t *out_count,
			  bool exact_expected,
			  size_t expected_count)
{
	size_t cap = exact_expected && expected_count > 0 ? expected_count : 16;
	size_t count = 0;
	double *vals = NULL;

	if (exact_expected && expected_count > LW_MAX_ALLOC_SIZE / sizeof(double))
		return collada_error_false(reader, "COLLADA float array exceeds maximum allocation size.");

	vals = lwalloc(sizeof(double) * cap);
	for (cursor = collada_skip_space(cursor); *cursor;)
	{
		char *end;
		double v;

		LW_ON_INTERRUPT({
			lwfree(vals);
			return collada_error_false(reader, "Interrupted while reading COLLADA float list.");
		});

		errno = 0;
		v = strtod(cursor, &end);
		if (end == cursor || !isfinite(v) || (errno == ERANGE && v == 0.0) ||
		    (*end && !lw_ascii_isspace((unsigned char)*end)))
		{
			lwfree(vals);
			return collada_error_false(reader, "Expected finite floating-point numbers in COLLADA array.");
		}
		if (count == cap)
		{
			if (exact_expected)
			{
				lwfree(vals);
				return collada_error_false(reader, "COLLADA float array exceeds declared count.");
			}
			size_t next_cap = cap > SIZE_MAX / 2 ? count + 1 : cap * 2;
			size_t bytes;
			if (!lw_size_mul(next_cap, sizeof(double), &bytes) || bytes > LW_MAX_ALLOC_SIZE)
			{
				lwfree(vals);
				return collada_error_false(reader, "COLLADA float array exceeds maximum allocation size.");
			}
			vals = lwrealloc(vals, bytes);
			cap = next_cap;
		}
		vals[count++] = v;
		cursor = collada_skip_space(end);
	}

	if (exact_expected && count != expected_count)
	{
		lwfree(vals);
		return collada_error_false(reader, "COLLADA float array count does not match its elements.");
	}

	*out_vals = vals;
	*out_count = count;
	return true;
}

static bool
collada_parse_uint_list(ColladaReader *reader, const char *cursor, uint32_t **out_vals, size_t *out_count)
{
	size_t cap = 32;
	size_t count = 0;
	uint32_t *vals = lwalloc(sizeof(uint32_t) * cap);

	for (cursor = collada_skip_space(cursor); *cursor;)
	{
		char *end;
		unsigned long long v;

		LW_ON_INTERRUPT({
			lwfree(vals);
			return collada_error_false(reader, "Interrupted while reading COLLADA integer list.");
		});

		if (*cursor == '-')
		{
			lwfree(vals);
			return collada_error_false(reader, "Negative index or count in COLLADA primitive.");
		}
		errno = 0;
		v = strtoull(cursor, &end, 10);
		if (end == cursor || errno == ERANGE || v > UINT32_MAX ||
		    (*end && !lw_ascii_isspace((unsigned char)*end)))
		{
			lwfree(vals);
			return collada_error_false(reader, "Expected unsigned integer indices in COLLADA primitive.");
		}
		if (count == cap)
		{
			size_t next_cap = cap > SIZE_MAX / 2 ? count + 1 : cap * 2;
			size_t bytes;
			if (!lw_size_mul(next_cap, sizeof(uint32_t), &bytes) || bytes > LW_MAX_ALLOC_SIZE)
			{
				lwfree(vals);
				return collada_error_false(reader, "COLLADA index list exceeds maximum allocation size.");
			}
			vals = lwrealloc(vals, bytes);
			cap = next_cap;
		}
		vals[count++] = (uint32_t)v;
		cursor = collada_skip_space(end);
	}

	*out_vals = vals;
	*out_count = count;
	return true;
}

static const char *
collada_fragment_id(ColladaReader *reader, const char *uri, const char *errmsg)
{
	if (!uri || uri[0] != '#' || uri[1] == '\0')
		return collada_error(reader, errmsg);
	return uri + 1;
}

static void
collada_mat4_identity(ColladaMat4 *mat)
{
	memset(mat->m, 0, sizeof(mat->m));
	mat->m[0] = 1.0;
	mat->m[5] = 1.0;
	mat->m[10] = 1.0;
	mat->m[15] = 1.0;
	mat->is_identity = true;
}

static void
collada_mat4_mul(ColladaMat4 *out, const ColladaMat4 *a, const ColladaMat4 *b)
{
	ColladaMat4 r;
	if (a->is_identity)
	{
		*out = *b;
		return;
	}
	if (b->is_identity)
	{
		*out = *a;
		return;
	}
	for (int row = 0; row < 4; row++)
	{
		for (int col = 0; col < 4; col++)
		{
			double s = 0.0;
			for (int k = 0; k < 4; k++)
				s += a->m[row * 4 + k] * b->m[k * 4 + col];
			r.m[row * 4 + col] = s;
		}
	}
	r.is_identity = false;
	*out = r;
}

static bool
collada_mat4_apply(ColladaReader *reader, const ColladaMat4 *mat, POINT4D *pt)
{
	double x = pt->x, y = pt->y, z = pt->z;
	double nx = mat->m[0] * x + mat->m[1] * y + mat->m[2] * z + mat->m[3];
	double ny = mat->m[4] * x + mat->m[5] * y + mat->m[6] * z + mat->m[7];
	double nz = mat->m[8] * x + mat->m[9] * y + mat->m[10] * z + mat->m[11];
	double w = mat->m[12] * x + mat->m[13] * y + mat->m[14] * z + mat->m[15];

	if (w == 0.0 || !isfinite(w))
		return collada_error_false(reader, "Singular node transformation matrix in COLLADA.");
	if (w != 1.0)
	{
		nx /= w;
		ny /= w;
		nz /= w;
	}
	if (!isfinite(nx) || !isfinite(ny) || !isfinite(nz))
		return collada_error_false(reader, "Non-finite coordinate produced by COLLADA node transform.");
	pt->x = nx;
	pt->y = ny;
	pt->z = nz;
	return true;
}

static bool
collada_part_list_push(ColladaPartList *list, LWGEOM *geom)
{
	if (!geom)
		return false;
	if (list->count == list->capacity)
	{
		uint32_t cap = list->capacity ? list->capacity * 2 : 8;
		list->geoms = list->geoms ? lwrealloc(list->geoms, sizeof(LWGEOM *) * cap)
					  : lwalloc(sizeof(LWGEOM *) * cap);
		list->capacity = cap;
	}
	list->geoms[list->count++] = geom;
	return true;
}

static void
collada_part_list_free(ColladaPartList *list)
{
	if (list->geoms)
	{
		for (uint32_t i = 0; i < list->count; i++)
			lwgeom_free(list->geoms[i]);
		lwfree(list->geoms);
	}
	memset(list, 0, sizeof(*list));
}

static void
collada_mesh_ctx_free(ColladaMeshCtx *ctx)
{
	if (ctx->arrays)
	{
		for (size_t i = 0; i < ctx->narrays; i++)
		{
			lwfree((void *)ctx->arrays[i].id);
			lwfree(ctx->arrays[i].values);
		}
		lwfree(ctx->arrays);
	}
	if (ctx->sources)
	{
		for (size_t i = 0; i < ctx->nsources; i++)
			lwfree((void *)ctx->sources[i].id);
		lwfree(ctx->sources);
	}
	if (ctx->vertices)
	{
		for (size_t i = 0; i < ctx->nvertices; i++)
			lwfree((void *)ctx->vertices[i].id);
		lwfree(ctx->vertices);
	}
	memset(ctx, 0, sizeof(*ctx));
}

static bool
collada_mesh_add_float_array(ColladaReader *reader, ColladaMeshCtx *ctx, const xmlNode *node)
{
	const char *id = collada_attr(reader, node, "id");
	char *id_copy;
	const char *count_str;
	uint64_t declared_count = 0;
	double *vals = NULL;
	size_t nvals = 0;

	if (!id || !*id)
		return true;

	id_copy = lwstrdup(id);
	count_str = collada_attr(reader, node, "count");
	if (!count_str || !collada_parse_u64(reader, count_str, &declared_count, "Invalid COLLADA float_array count."))
	{
		lwfree(id_copy);
		return false;
	}

	if (!collada_parse_double_list(reader, collada_content(reader, node), &vals, &nvals, true, (size_t)declared_count))
	{
		lwfree(id_copy);
		return false;
	}

	if (ctx->narrays == ctx->maxarrays)
	{
		size_t cap = ctx->maxarrays ? ctx->maxarrays * 2 : 8;
		ctx->arrays = ctx->arrays ? lwrealloc(ctx->arrays, sizeof(ColladaFloatArray) * cap)
					  : lwalloc(sizeof(ColladaFloatArray) * cap);
		ctx->maxarrays = cap;
	}
	ctx->arrays[ctx->narrays].id = id_copy;
	ctx->arrays[ctx->narrays].values = vals;
	ctx->arrays[ctx->narrays].count = nvals;
	ctx->narrays++;
	return true;
}

static bool
collada_mesh_parse_source(ColladaReader *reader, ColladaMeshCtx *ctx, const xmlNode *src_node)
{
	const char *src_id_attr = collada_attr(reader, src_node, "id");
	char *src_id;
	const xmlNode *tech = NULL;
	const xmlNode *acc = NULL;
	const char *acc_src_attr;
	const char *acc_src_id;
	const ColladaFloatArray *arr = NULL;
	const char *count_str;
	const char *stride_str;
	const char *offset_str;
	uint64_t count = 0;
	uint64_t stride = 1;
	uint64_t offset = 0;
	size_t x_off = SIZE_MAX, y_off = SIZE_MAX, z_off = SIZE_MAX;
	size_t param_idx = 0;
	bool named_param = false;
	size_t span, total;

	if (!src_id_attr || !*src_id_attr)
		return true;
	src_id = lwstrdup(src_id_attr);

	for (const xmlNode *c = src_node->children; c; c = c->next)
	{
		if (collada_node_is(reader, c, "technique_common"))
		{
			tech = c;
			break;
		}
	}
	if (!tech)
	{
		lwfree(src_id);
		return true;
	}

	for (const xmlNode *c = tech->children; c; c = c->next)
	{
		if (collada_node_is(reader, c, "accessor"))
		{
			acc = c;
			break;
		}
	}
	if (!acc)
	{
		lwfree(src_id);
		return true;
	}

	acc_src_attr = collada_attr(reader, acc, "source");
	acc_src_id = collada_fragment_id(reader, acc_src_attr, "Invalid COLLADA accessor source reference.");
	if (!acc_src_id)
	{
		lwfree(src_id);
		return false;
	}

	for (size_t i = 0; i < ctx->narrays; i++)
	{
		if (strcmp(ctx->arrays[i].id, acc_src_id) == 0)
		{
			arr = &ctx->arrays[i];
			break;
		}
	}
	if (!arr)
	{
		lwfree(src_id);
		return true; /* Non-float source (e.g. Name_array / IDREF_array) is not a vertex coordinate source. */
	}

	count_str = collada_attr(reader, acc, "count");
	if (!count_str || !collada_parse_u64(reader, count_str, &count, "Invalid COLLADA accessor count."))
	{
		lwfree(src_id);
		return false;
	}

	stride_str = collada_attr(reader, acc, "stride");
	if (stride_str)
	{
		if (!collada_parse_u64(reader, stride_str, &stride, "Invalid COLLADA accessor stride.") || stride == 0)
		{
			lwfree(src_id);
			return collada_error_false(reader, "Invalid COLLADA accessor stride.");
		}
	}

	offset_str = collada_attr(reader, acc, "offset");
	if (offset_str)
	{
		if (!collada_parse_u64(reader, offset_str, &offset, "Invalid COLLADA accessor offset."))
		{
			lwfree(src_id);
			return false;
		}
	}

	if (count > SIZE_MAX || stride > SIZE_MAX || offset > SIZE_MAX ||
	    !lw_size_mul((size_t)count, (size_t)stride, &span) ||
	    !lw_size_add((size_t)offset, span, &total) ||
	    total > arr->count)
	{
		lwfree(src_id);
		return collada_error_false(reader, "COLLADA accessor range exceeds float_array bounds.");
	}

	for (const xmlNode *c = acc->children; c; c = c->next)
	{
		if (!collada_node_is(reader, c, "param"))
			continue;
		const char *pname = collada_attr(reader, c, "name");
		if (pname && *pname)
		{
			named_param = true;
			if (strcmp(pname, "X") == 0)
				x_off = param_idx;
			else if (strcmp(pname, "Y") == 0)
				y_off = param_idx;
			else if (strcmp(pname, "Z") == 0)
				z_off = param_idx;
		}
		param_idx++;
	}

	if (!named_param && stride >= 2)
	{
		x_off = 0;
		y_off = 1;
		if (stride >= 3)
			z_off = 2;
	}

	if (ctx->nsources == ctx->maxsources)
	{
		size_t cap = ctx->maxsources ? ctx->maxsources * 2 : 8;
		ctx->sources = ctx->sources ? lwrealloc(ctx->sources, sizeof(ColladaSource) * cap)
					    : lwalloc(sizeof(ColladaSource) * cap);
		ctx->maxsources = cap;
	}

	ColladaSource *dst = &ctx->sources[ctx->nsources++];
	dst->id = src_id;
	dst->floats = arr->values;
	dst->nfloats = arr->count;
	dst->offset = (size_t)offset;
	dst->stride = (size_t)stride;
	dst->count = (size_t)count;
	dst->x_off = x_off;
	dst->y_off = y_off;
	dst->z_off = z_off;
	dst->hasz = (z_off < (size_t)stride);
	return true;
}

static const ColladaSource *
collada_find_source(const ColladaMeshCtx *ctx, const char *id)
{
	for (size_t i = 0; i < ctx->nsources; i++)
	{
		if (strcmp(ctx->sources[i].id, id) == 0)
			return &ctx->sources[i];
	}
	return NULL;
}

static bool
collada_mesh_parse_vertices(ColladaReader *reader, ColladaMeshCtx *ctx, const xmlNode *vnode)
{
	const char *vid_attr = collada_attr(reader, vnode, "id");
	char *vid;
	const char *pos_src = NULL;

	if (!vid_attr || !*vid_attr)
		return collada_error_false(reader, "COLLADA vertices element requires an id attribute.");
	vid = lwstrdup(vid_attr);

	for (const xmlNode *c = vnode->children; c; c = c->next)
	{
		if (!collada_node_is(reader, c, "input"))
			continue;
		const char *sem = collada_attr(reader, c, "semantic");
		if (sem && strcmp(sem, "POSITION") == 0)
		{
			pos_src = collada_fragment_id(reader,
						      collada_attr(reader, c, "source"),
						      "Invalid COLLADA POSITION input source.");
			if (!pos_src)
			{
				lwfree(vid);
				return false;
			}
			break;
		}
	}

	if (!pos_src)
	{
		lwfree(vid);
		return collada_error_false(reader, "COLLADA vertices element requires a POSITION input.");
	}

	size_t src_idx = SIZE_MAX;
	for (size_t i = 0; i < ctx->nsources; i++)
	{
		if (strcmp(ctx->sources[i].id, pos_src) == 0)
		{
			src_idx = i;
			break;
		}
	}
	if (src_idx == SIZE_MAX)
	{
		lwfree(vid);
		return collada_error_false(reader, "COLLADA POSITION source could not be resolved.");
	}

	if (ctx->nvertices == ctx->maxvertices)
	{
		size_t cap = ctx->maxvertices ? ctx->maxvertices * 2 : 4;
		ctx->vertices = ctx->vertices ? lwrealloc(ctx->vertices, sizeof(ColladaVertices) * cap)
					      : lwalloc(sizeof(ColladaVertices) * cap);
		ctx->maxvertices = cap;
	}
	ctx->vertices[ctx->nvertices].id = vid;
	ctx->vertices[ctx->nvertices].pos_source_idx = src_idx;
	ctx->nvertices++;
	return true;
}

static bool
collada_validate_pos_source(ColladaReader *reader, const ColladaSource *src)
{
	if (!src)
		return collada_error_false(reader, "COLLADA primitive vertex source not found.");
	if (src->x_off >= src->stride || src->y_off >= src->stride)
		return collada_error_false(reader, "COLLADA vertex source lacks valid X/Y accessor params.");
	return true;
}

static bool
collada_read_vertex_pt(ColladaReader *reader,
		       const ColladaSource *src,
		       uint32_t idx,
		       const ColladaMat4 *xform,
		       POINT4D *out)
{
	if ((size_t)idx >= src->count)
		return collada_error_false(reader, "COLLADA vertex index out of accessor bounds.");

	size_t base = src->offset + (size_t)idx * src->stride;
	out->x = src->floats[base + src->x_off];
	out->y = src->floats[base + src->y_off];
	out->z = src->hasz ? src->floats[base + src->z_off] : 0.0;
	out->m = 0.0;

	if (xform && !xform->is_identity)
		return collada_mat4_apply(reader, xform, out);
	return true;
}

static bool
collada_parse_prim_inputs(ColladaReader *reader,
			  const ColladaMeshCtx *ctx,
			  const xmlNode *prim,
			  const ColladaSource **out_src,
			  size_t *out_voffset,
			  size_t *out_stride)
{
	const ColladaSource *src = NULL;
	size_t voffset = 0;
	size_t max_offset = 0;
	bool found_vertex = false;
	bool has_any_input = false;

	for (const xmlNode *c = prim->children; c; c = c->next)
	{
		if (!collada_node_is(reader, c, "input"))
			continue;

		has_any_input = true;
		uint64_t off = 0;
		const char *off_str = collada_attr(reader, c, "offset");
		if (off_str)
		{
			if (!collada_parse_u64(reader, off_str, &off, "Invalid COLLADA input offset.") || off > 1024)
				return collada_error_false(reader, "Invalid COLLADA input offset.");
		}
		if ((size_t)off > max_offset)
			max_offset = (size_t)off;

		const char *sem = collada_attr(reader, c, "semantic");
		bool is_vertex = sem && strcmp(sem, "VERTEX") == 0;
		bool is_pos = sem && strcmp(sem, "POSITION") == 0;
		if (is_vertex || is_pos)
		{
			const char *ref_id = collada_fragment_id(reader,
								 collada_attr(reader, c, "source"),
								 "Invalid COLLADA input source reference.");
			if (!ref_id)
				return false;

			if (is_vertex)
			{
				for (size_t i = 0; i < ctx->nvertices; i++)
				{
					if (strcmp(ctx->vertices[i].id, ref_id) == 0)
					{
						src = &ctx->sources[ctx->vertices[i].pos_source_idx];
						break;
					}
				}
			}
			else
			{
				src = collada_find_source(ctx, ref_id);
			}
			if (!collada_validate_pos_source(reader, src))
				return false;
			voffset = (size_t)off;
			found_vertex = true;
		}
	}

	if (!found_vertex)
	{
		if (has_any_input)
			return collada_error_false(reader, "COLLADA primitive lacks VERTEX/POSITION input.");
		*out_src = NULL;
		*out_voffset = 0;
		*out_stride = 1;
		return true;
	}

	*out_src = src;
	*out_voffset = voffset;
	*out_stride = max_offset + 1;
	return true;
}

static bool
collada_xform_adds_z(const ColladaMat4 *xform)
{
	if (!xform || xform->is_identity)
		return false;
	return xform->m[8] != 0.0 || xform->m[9] != 0.0 || xform->m[10] != 1.0 || xform->m[11] != 0.0;
}

static LWGEOM *
collada_parse_triangles(ColladaReader *reader,
			const ColladaSource *src,
			size_t voffset,
			size_t stride,
			uint64_t prim_count,
			const xmlNode *prim,
			const ColladaMat4 *xform,
			int32_t srid)
{
	bool hasz = (src ? src->hasz : true) || collada_xform_adds_z(xform);
	LWCOLLECTION *tin = lwcollection_construct_empty(TINTYPE, srid, hasz, false);
	const xmlNode *pnode = NULL;
	uint32_t *indices = NULL;
	size_t nindices = 0;
	size_t expected;
	size_t tmp;

	if (prim_count == 0)
		return (LWGEOM *)tin;

	if (!src)
	{
		lwcollection_free(tin);
		return collada_error(reader, "COLLADA triangles missing VERTEX input.");
	}

	if (prim_count > SIZE_MAX / 3 ||
	    !lw_size_mul((size_t)prim_count, 3, &tmp) ||
	    !lw_size_mul(tmp, stride, &expected))
	{
		lwcollection_free(tin);
		return collada_error(reader, "COLLADA triangles count overflow.");
	}

	for (const xmlNode *c = prim->children; c; c = c->next)
	{
		if (collada_node_is(reader, c, "p"))
		{
			pnode = c;
			break;
		}
	}
	if (!pnode)
	{
		lwcollection_free(tin);
		return collada_error(reader, "COLLADA triangles missing <p> index list.");
	}

	if (!collada_parse_uint_list(reader, collada_content(reader, pnode), &indices, &nindices))
	{
		lwcollection_free(tin);
		return NULL;
	}
	if (nindices != expected)
	{
		lwfree(indices);
		lwcollection_free(tin);
		return collada_error(reader, "COLLADA triangles <p> length does not match count.");
	}

	for (size_t t = 0; t < (size_t)prim_count; t++)
	{
		POINTARRAY *pa = ptarray_construct(hasz, false, 4);
		POINT4D first = {0};

		LW_ON_INTERRUPT({
			ptarray_free(pa);
			lwfree(indices);
			lwcollection_free(tin);
			return collada_error(reader, "Interrupted while reading COLLADA triangles.");
		});

		for (size_t k = 0; k < 3; k++)
		{
			POINT4D pt;
			uint32_t vi = indices[(t * 3 + k) * stride + voffset];
			if (!collada_read_vertex_pt(reader, src, vi, xform, &pt))
			{
				ptarray_free(pa);
				lwfree(indices);
				lwcollection_free(tin);
				return NULL;
			}
			ptarray_set_point4d(pa, k, &pt);
			if (k == 0)
				first = pt;
		}
		ptarray_set_point4d(pa, 3, &first);
		LWCOLLECTION *next = lwcollection_add_lwgeom(tin, (LWGEOM *)lwtriangle_construct(srid, NULL, pa));
		if (!next)
		{
			ptarray_free(pa);
			lwfree(indices);
			lwcollection_free(tin);
			return NULL;
		}
		tin = next;
	}

	lwfree(indices);
	return (LWGEOM *)tin;
}

static LWGEOM *
collada_parse_tri_fans_or_strips(ColladaReader *reader,
				 const ColladaSource *src,
				 size_t voffset,
				 size_t stride,
				 uint64_t prim_count,
				 const xmlNode *prim,
				 bool is_strip,
				 const ColladaMat4 *xform,
				 int32_t srid)
{
	bool hasz = (src ? src->hasz : true) || collada_xform_adds_z(xform);
	LWCOLLECTION *tin = lwcollection_construct_empty(TINTYPE, srid, hasz, false);
	uint64_t seen = 0;

	if (prim_count == 0)
		return (LWGEOM *)tin;
	if (!src)
	{
		lwcollection_free(tin);
		return collada_error(reader, "COLLADA triangle primitive missing VERTEX input.");
	}

	for (const xmlNode *c = prim->children; c; c = c->next)
	{
		if (!collada_node_is(reader, c, "p"))
			continue;

		uint32_t *indices = NULL;
		size_t nindices = 0;
		if (!collada_parse_uint_list(reader, collada_content(reader, c), &indices, &nindices))
		{
			lwcollection_free(tin);
			return NULL;
		}
		if (nindices % stride != 0 || nindices / stride < 3)
		{
			lwfree(indices);
			lwcollection_free(tin);
			return collada_error(reader, "COLLADA triangle fan/strip <p> requires at least 3 vertices.");
		}

		size_t nverts = nindices / stride;
		POINT4D v0, prev;
		if (!collada_read_vertex_pt(reader, src, indices[voffset], xform, &v0) ||
		    !collada_read_vertex_pt(reader, src, indices[stride + voffset], xform, &prev))
		{
			lwfree(indices);
			lwcollection_free(tin);
			return NULL;
		}

		for (size_t i = 2; i < nverts; i++)
		{
			POINT4D cur;
			if (!collada_read_vertex_pt(reader, src, indices[i * stride + voffset], xform, &cur))
			{
				lwfree(indices);
				lwcollection_free(tin);
				return NULL;
			}

			bool reverse = is_strip && (i % 2 == 1);
			const POINT4D *a = reverse ? &prev : &v0;
			const POINT4D *b = reverse ? &v0 : &prev;
			POINTARRAY *pa = ptarray_construct(hasz, false, 4);
			ptarray_set_point4d(pa, 0, a);
			ptarray_set_point4d(pa, 1, b);
			ptarray_set_point4d(pa, 2, &cur);
			ptarray_set_point4d(pa, 3, a);

			LWCOLLECTION *next = lwcollection_add_lwgeom(tin, (LWGEOM *)lwtriangle_construct(srid, NULL, pa));
			if (!next)
			{
				ptarray_free(pa);
				lwfree(indices);
				lwcollection_free(tin);
				return NULL;
			}
			tin = next;
			if (is_strip)
				v0 = prev;
			prev = cur;
		}
		lwfree(indices);
		seen++;
	}

	if (seen != prim_count)
	{
		lwcollection_free(tin);
		return collada_error(reader, "COLLADA triangle fan/strip <p> count mismatch.");
	}
	return (LWGEOM *)tin;
}

static POINTARRAY *
collada_build_ring(ColladaReader *reader,
		   const ColladaSource *src,
		   const uint32_t *indices,
		   size_t offset_elems,
		   size_t nverts,
		   size_t voffset,
		   size_t stride,
		   bool hasz,
		   const ColladaMat4 *xform)
{
	POINTARRAY *pa;
	POINT4D first = {0};

	if (nverts < 3)
		return collada_error(reader, "COLLADA polygon ring requires at least 3 vertices.");

	pa = ptarray_construct(hasz, false, (uint32_t)(nverts + 1));
	for (size_t i = 0; i < nverts; i++)
	{
		POINT4D pt;
		uint32_t vi = indices[(offset_elems + i) * stride + voffset];
		if (!collada_read_vertex_pt(reader, src, vi, xform, &pt))
		{
			ptarray_free(pa);
			return NULL;
		}
		ptarray_set_point4d(pa, (uint32_t)i, &pt);
		if (i == 0)
			first = pt;
	}
	ptarray_set_point4d(pa, (uint32_t)nverts, &first);
	return pa;
}

static LWGEOM *
collada_finish_faces(LWCOLLECTION *psur, bool unwrap_single)
{
	if (unwrap_single && psur->ngeoms == 1)
	{
		LWGEOM *poly = psur->geoms[0];
		psur->ngeoms = 0;
		lwcollection_free(psur);
		return poly;
	}
	return (LWGEOM *)psur;
}

static LWGEOM *
collada_parse_polylist(ColladaReader *reader,
		       const ColladaSource *src,
		       size_t voffset,
		       size_t stride,
		       uint64_t prim_count,
		       const xmlNode *prim,
		       const ColladaMat4 *xform,
		       int32_t srid)
{
	bool hasz = (src ? src->hasz : true) || collada_xform_adds_z(xform);
	LWCOLLECTION *psur = lwcollection_construct_empty(POLYHEDRALSURFACETYPE, srid, hasz, false);
	const xmlNode *vcnode = NULL;
	const xmlNode *pnode = NULL;
	uint32_t *vcounts = NULL;
	size_t nvcounts = 0;
	uint32_t *indices = NULL;
	size_t nindices = 0;
	size_t total_verts = 0;
	size_t expected_indices;

	if (prim_count == 0)
		return (LWGEOM *)psur;
	if (!src)
	{
		lwcollection_free(psur);
		return collada_error(reader, "COLLADA polylist missing VERTEX input.");
	}

	for (const xmlNode *c = prim->children; c; c = c->next)
	{
		if (collada_node_is(reader, c, "vcount"))
			vcnode = c;
		else if (collada_node_is(reader, c, "p"))
			pnode = c;
	}
	if (!vcnode || !pnode)
	{
		lwcollection_free(psur);
		return collada_error(reader, "COLLADA polylist requires <vcount> and <p>.");
	}

	if (!collada_parse_uint_list(reader, collada_content(reader, vcnode), &vcounts, &nvcounts))
	{
		lwcollection_free(psur);
		return NULL;
	}
	if (nvcounts != prim_count)
	{
		lwfree(vcounts);
		lwcollection_free(psur);
		return collada_error(reader, "COLLADA polylist <vcount> length does not match count.");
	}
	for (size_t i = 0; i < nvcounts; i++)
	{
		if (vcounts[i] < 3 || vcounts[i] > SIZE_MAX - total_verts)
		{
			lwfree(vcounts);
			lwcollection_free(psur);
			return collada_error(reader, "COLLADA polylist face requires at least 3 vertices.");
		}
		total_verts += vcounts[i];
	}

	if (!lw_size_mul(total_verts, stride, &expected_indices))
	{
		lwfree(vcounts);
		lwcollection_free(psur);
		return collada_error(reader, "COLLADA polylist index count overflow.");
	}

	if (!collada_parse_uint_list(reader, collada_content(reader, pnode), &indices, &nindices))
	{
		lwfree(vcounts);
		lwcollection_free(psur);
		return NULL;
	}
	if (nindices != expected_indices)
	{
		lwfree(indices);
		lwfree(vcounts);
		lwcollection_free(psur);
		return collada_error(reader, "COLLADA polylist <p> length does not match vcount sum.");
	}

	size_t cursor = 0;
	for (size_t f = 0; f < nvcounts; f++)
	{
		POINTARRAY **rings;
		POINTARRAY *outer;

		LW_ON_INTERRUPT({
			lwfree(indices);
			lwfree(vcounts);
			lwcollection_free(psur);
			return collada_error(reader, "Interrupted while reading COLLADA polylist.");
		});

		outer = collada_build_ring(reader, src, indices, cursor, vcounts[f], voffset, stride, hasz, xform);
		if (!outer)
		{
			lwfree(indices);
			lwfree(vcounts);
			lwcollection_free(psur);
			return NULL;
		}
		rings = lwalloc(sizeof(POINTARRAY *));
		rings[0] = outer;
		LWPOLY *poly = lwpoly_construct(srid, NULL, 1, rings);
		LWCOLLECTION *next = lwcollection_add_lwgeom(psur, (LWGEOM *)poly);
		if (!next)
		{
			lwpoly_free(poly);
			lwfree(indices);
			lwfree(vcounts);
			lwcollection_free(psur);
			return NULL;
		}
		psur = next;
		cursor += vcounts[f];
	}

	lwfree(indices);
	lwfree(vcounts);
	return collada_finish_faces(psur, true);
}

static LWGEOM *
collada_parse_polygons(ColladaReader *reader,
		       const ColladaSource *src,
		       size_t voffset,
		       size_t stride,
		       uint64_t prim_count,
		       const xmlNode *prim,
		       const ColladaMat4 *xform,
		       int32_t srid)
{
	bool hasz = (src ? src->hasz : true) || collada_xform_adds_z(xform);
	LWCOLLECTION *psur = lwcollection_construct_empty(POLYHEDRALSURFACETYPE, srid, hasz, false);
	uint64_t seen = 0;

	if (prim_count == 0)
		return (LWGEOM *)psur;
	if (!src)
	{
		lwcollection_free(psur);
		return collada_error(reader, "COLLADA polygons missing VERTEX input.");
	}

	for (const xmlNode *c = prim->children; c; c = c->next)
	{
		if (collada_node_is(reader, c, "p"))
		{
			uint32_t *indices = NULL;
			size_t nindices = 0;
			POINTARRAY *outer;
			POINTARRAY **rings;

			if (!collada_parse_uint_list(reader, collada_content(reader, c), &indices, &nindices))
			{
				lwcollection_free(psur);
				return NULL;
			}
			if (nindices % stride != 0)
			{
				lwfree(indices);
				lwcollection_free(psur);
				return collada_error(reader, "COLLADA polygons <p> length not divisible by input stride.");
			}
			outer = collada_build_ring(
			    reader, src, indices, 0, nindices / stride, voffset, stride, hasz, xform);
			lwfree(indices);
			if (!outer)
			{
				lwcollection_free(psur);
				return NULL;
			}
			rings = lwalloc(sizeof(POINTARRAY *));
			rings[0] = outer;
			LWPOLY *poly = lwpoly_construct(srid, NULL, 1, rings);
			LWCOLLECTION *next = lwcollection_add_lwgeom(psur, (LWGEOM *)poly);
			if (!next)
			{
				lwpoly_free(poly);
				lwcollection_free(psur);
				return NULL;
			}
			psur = next;
			seen++;
		}
		else if (collada_node_is(reader, c, "ph"))
		{
			uint32_t nholes = 0;
			const xmlNode *outer_p = NULL;
			for (const xmlNode *hc = c->children; hc; hc = hc->next)
			{
				if (collada_node_is(reader, hc, "p"))
				{
					if (outer_p)
					{
						lwcollection_free(psur);
						return collada_error(reader, "COLLADA <ph> may contain only one <p>.");
					}
					outer_p = hc;
				}
				else if (collada_node_is(reader, hc, "h"))
					nholes++;
			}
			if (!outer_p)
			{
				lwcollection_free(psur);
				return collada_error(reader, "COLLADA <ph> requires an outer <p> ring.");
			}

			uint32_t nrings = 1 + nholes;
			POINTARRAY **rings = lwalloc0(sizeof(POINTARRAY *) * nrings);
			uint32_t ridx = 1;

			uint32_t *indices = NULL;
			size_t nindices = 0;
			if (!collada_parse_uint_list(reader, collada_content(reader, outer_p), &indices, &nindices))
			{
				lwfree(rings);
				lwcollection_free(psur);
				return NULL;
			}
			if (nindices % stride != 0)
			{
				lwfree(indices);
				lwfree(rings);
				lwcollection_free(psur);
				return collada_error(reader, "COLLADA <ph><p> length not divisible by input stride.");
			}
			rings[0] = collada_build_ring(
			    reader, src, indices, 0, nindices / stride, voffset, stride, hasz, xform);
			lwfree(indices);
			indices = NULL;
			nindices = 0;
			if (!rings[0])
			{
				lwfree(rings);
				lwcollection_free(psur);
				return NULL;
			}

			for (const xmlNode *hc = c->children; hc; hc = hc->next)
			{
				if (!collada_node_is(reader, hc, "h"))
					continue;
				if (!collada_parse_uint_list(reader, collada_content(reader, hc), &indices, &nindices))
				{
					for (uint32_t k = 0; k < ridx; k++)
						ptarray_free(rings[k]);
					lwfree(rings);
					lwcollection_free(psur);
					return NULL;
				}
				if (nindices % stride != 0)
				{
					collada_error(reader, "COLLADA <ph><h> length not divisible by input stride.");
					lwfree(indices);
					for (uint32_t k = 0; k < ridx; k++)
						ptarray_free(rings[k]);
					lwfree(rings);
					lwcollection_free(psur);
					return NULL;
				}
				rings[ridx] = collada_build_ring(
				    reader, src, indices, 0, nindices / stride, voffset, stride, hasz, xform);
				lwfree(indices);
				indices = NULL;
				nindices = 0;
				if (!rings[ridx])
				{
					for (uint32_t k = 0; k < ridx; k++)
						ptarray_free(rings[k]);
					lwfree(rings);
					lwcollection_free(psur);
					return NULL;
				}
				ridx++;
			}

			LWPOLY *poly = lwpoly_construct(srid, NULL, nrings, rings);
			LWCOLLECTION *next = lwcollection_add_lwgeom(psur, (LWGEOM *)poly);
			if (!next)
			{
				lwpoly_free(poly);
				lwcollection_free(psur);
				return NULL;
			}
			psur = next;
			seen++;
		}
	}

	if (seen != prim_count)
	{
		lwcollection_free(psur);
		return collada_error(reader, "COLLADA polygons child count does not match count.");
	}
	return collada_finish_faces(psur, true);
}

static LWGEOM *
collada_finish_lines(LWCOLLECTION *mline)
{
	if (mline->ngeoms == 1)
	{
		LWGEOM *line = mline->geoms[0];
		mline->ngeoms = 0;
		lwcollection_free(mline);
		return line;
	}
	return (LWGEOM *)mline;
}

static LWGEOM *
collada_parse_lines(ColladaReader *reader,
		    const ColladaSource *src,
		    size_t voffset,
		    size_t stride,
		    uint64_t prim_count,
		    const xmlNode *prim,
		    const ColladaMat4 *xform,
		    int32_t srid)
{
	bool hasz = (src ? src->hasz : true) || collada_xform_adds_z(xform);
	LWCOLLECTION *mline = lwcollection_construct_empty(MULTILINETYPE, srid, hasz, false);
	const xmlNode *pnode = NULL;
	uint32_t *indices = NULL;
	size_t nindices = 0;
	size_t expected, tmp;

	if (prim_count == 0)
		return (LWGEOM *)mline;
	if (!src)
	{
		lwcollection_free(mline);
		return collada_error(reader, "COLLADA lines missing VERTEX input.");
	}

	if (prim_count > SIZE_MAX / 2 ||
	    !lw_size_mul((size_t)prim_count, 2, &tmp) ||
	    !lw_size_mul(tmp, stride, &expected))
	{
		lwcollection_free(mline);
		return collada_error(reader, "COLLADA lines count overflow.");
	}

	for (const xmlNode *c = prim->children; c; c = c->next)
	{
		if (collada_node_is(reader, c, "p"))
		{
			pnode = c;
			break;
		}
	}
	if (!pnode)
	{
		lwcollection_free(mline);
		return collada_error(reader, "COLLADA lines missing <p> index list.");
	}

	if (!collada_parse_uint_list(reader, collada_content(reader, pnode), &indices, &nindices))
	{
		lwcollection_free(mline);
		return NULL;
	}
	if (nindices != expected)
	{
		lwfree(indices);
		lwcollection_free(mline);
		return collada_error(reader, "COLLADA lines <p> length does not match count.");
	}

	POINTARRAY *cur_pa = NULL;
	uint32_t prev_end_idx = 0;

	for (size_t s = 0; s < (size_t)prim_count; s++)
	{
		uint32_t ia = indices[(s * 2) * stride + voffset];
		uint32_t ib = indices[(s * 2 + 1) * stride + voffset];
		POINT4D pa_pt, pb_pt;

		LW_ON_INTERRUPT({
			if (cur_pa)
				ptarray_free(cur_pa);
			lwfree(indices);
			lwcollection_free(mline);
			return collada_error(reader, "Interrupted while reading COLLADA lines.");
		});

		if (!collada_read_vertex_pt(reader, src, ia, xform, &pa_pt) ||
		    !collada_read_vertex_pt(reader, src, ib, xform, &pb_pt))
		{
			if (cur_pa)
				ptarray_free(cur_pa);
			lwfree(indices);
			lwcollection_free(mline);
			return NULL;
		}

		if (cur_pa && ia == prev_end_idx)
		{
			if (ptarray_append_point(cur_pa, &pb_pt, true) == LW_FAILURE)
			{
				ptarray_free(cur_pa);
				lwfree(indices);
				lwcollection_free(mline);
				return NULL;
			}
		}
		else
		{
			if (cur_pa)
			{
				LWCOLLECTION *next =
				    lwcollection_add_lwgeom(mline, (LWGEOM *)lwline_construct(srid, NULL, cur_pa));
				if (!next)
				{
					ptarray_free(cur_pa);
					lwfree(indices);
					lwcollection_free(mline);
					return NULL;
				}
				mline = next;
			}
			cur_pa = ptarray_construct_empty(hasz, false, 4);
			if (ptarray_append_point(cur_pa, &pa_pt, true) == LW_FAILURE ||
			    ptarray_append_point(cur_pa, &pb_pt, true) == LW_FAILURE)
			{
				ptarray_free(cur_pa);
				lwfree(indices);
				lwcollection_free(mline);
				return NULL;
			}
		}
		prev_end_idx = ib;
	}

	if (cur_pa)
	{
		LWCOLLECTION *next = lwcollection_add_lwgeom(mline, (LWGEOM *)lwline_construct(srid, NULL, cur_pa));
		if (!next)
		{
			ptarray_free(cur_pa);
			lwfree(indices);
			lwcollection_free(mline);
			return NULL;
		}
		mline = next;
	}

	lwfree(indices);
	return collada_finish_lines(mline);
}

static LWGEOM *
collada_parse_linestrips(ColladaReader *reader,
			 const ColladaSource *src,
			 size_t voffset,
			 size_t stride,
			 uint64_t prim_count,
			 const xmlNode *prim,
			 const ColladaMat4 *xform,
			 int32_t srid)
{
	bool hasz = (src ? src->hasz : true) || collada_xform_adds_z(xform);
	LWCOLLECTION *mline = lwcollection_construct_empty(MULTILINETYPE, srid, hasz, false);
	uint64_t seen = 0;

	if (prim_count == 0)
		return (LWGEOM *)mline;
	if (!src)
	{
		lwcollection_free(mline);
		return collada_error(reader, "COLLADA linestrips missing VERTEX input.");
	}

	for (const xmlNode *c = prim->children; c; c = c->next)
	{
		if (!collada_node_is(reader, c, "p"))
			continue;

		uint32_t *indices = NULL;
		size_t nindices = 0;
		if (!collada_parse_uint_list(reader, collada_content(reader, c), &indices, &nindices))
		{
			lwcollection_free(mline);
			return NULL;
		}
		if (nindices % stride != 0 || nindices / stride < 2)
		{
			lwfree(indices);
			lwcollection_free(mline);
			return collada_error(reader, "COLLADA linestrips <p> requires at least 2 vertices.");
		}

		size_t nverts = nindices / stride;
		POINTARRAY *pa = ptarray_construct(hasz, false, (uint32_t)nverts);
		for (size_t i = 0; i < nverts; i++)
		{
			POINT4D pt;
			if (!collada_read_vertex_pt(reader, src, indices[i * stride + voffset], xform, &pt))
			{
				ptarray_free(pa);
				lwfree(indices);
				lwcollection_free(mline);
				return NULL;
			}
			ptarray_set_point4d(pa, (uint32_t)i, &pt);
		}
		lwfree(indices);
		LWCOLLECTION *next = lwcollection_add_lwgeom(mline, (LWGEOM *)lwline_construct(srid, NULL, pa));
		if (!next)
		{
			ptarray_free(pa);
			lwcollection_free(mline);
			return NULL;
		}
		mline = next;
		seen++;
	}

	if (seen != prim_count)
	{
		lwcollection_free(mline);
		return collada_error(reader, "COLLADA linestrips <p> count mismatch.");
	}
	return collada_finish_lines(mline);
}

static LWGEOM *
collada_combine_parts(ColladaPartList *parts, int32_t srid, bool allow_homogeneous_merge)
{
	if (parts->count == 0)
		return (LWGEOM *)lwcollection_construct_empty(COLLECTIONTYPE, srid, false, false);

	if (parts->count == 1)
	{
		LWGEOM *g = parts->geoms[0];
		parts->count = 0;
		return g;
	}

	bool any_hasz = false;
	bool all_tin = allow_homogeneous_merge;
	bool all_surface = allow_homogeneous_merge;
	bool all_line = allow_homogeneous_merge;

	for (uint32_t i = 0; i < parts->count; i++)
	{
		uint8_t t = parts->geoms[i]->type;
		if (FLAGS_GET_Z(parts->geoms[i]->flags))
			any_hasz = true;
		if (t != TINTYPE)
			all_tin = false;
		if (t != POLYGONTYPE && t != POLYHEDRALSURFACETYPE)
			all_surface = false;
		if (t != LINETYPE && t != MULTILINETYPE)
			all_line = false;
	}

	if (any_hasz)
	{
		for (uint32_t i = 0; i < parts->count; i++)
		{
			if (!FLAGS_GET_Z(parts->geoms[i]->flags))
			{
				LWGEOM *promoted = lwgeom_force_3dz(parts->geoms[i], 0.0);
				lwgeom_free(parts->geoms[i]);
				parts->geoms[i] = promoted;
			}
		}
	}

	if (all_tin)
	{
		LWCOLLECTION *tin = lwcollection_construct_empty(TINTYPE, srid, any_hasz, false);
		for (uint32_t i = 0; i < parts->count; i++)
		{
			LWCOLLECTION *sub = (LWCOLLECTION *)parts->geoms[i];
			for (uint32_t j = 0; j < sub->ngeoms; j++)
			{
				LWCOLLECTION *next = lwcollection_add_lwgeom(tin, sub->geoms[j]);
				if (!next)
				{
					lwcollection_free(tin);
					return NULL;
				}
				tin = next;
			}
			sub->ngeoms = 0;
			lwcollection_free(sub);
		}
		parts->count = 0;
		return (LWGEOM *)tin;
	}

	if (all_surface)
	{
		LWCOLLECTION *psur = lwcollection_construct_empty(POLYHEDRALSURFACETYPE, srid, any_hasz, false);
		for (uint32_t i = 0; i < parts->count; i++)
		{
			if (parts->geoms[i]->type == POLYGONTYPE)
			{
				LWCOLLECTION *next = lwcollection_add_lwgeom(psur, parts->geoms[i]);
				if (!next)
				{
					lwcollection_free(psur);
					return NULL;
				}
				psur = next;
			}
			else
			{
				LWCOLLECTION *sub = (LWCOLLECTION *)parts->geoms[i];
				for (uint32_t j = 0; j < sub->ngeoms; j++)
				{
					LWCOLLECTION *next = lwcollection_add_lwgeom(psur, sub->geoms[j]);
					if (!next)
					{
						lwcollection_free(psur);
						return NULL;
					}
					psur = next;
				}
				sub->ngeoms = 0;
				lwcollection_free(sub);
			}
		}
		parts->count = 0;
		return (LWGEOM *)psur;
	}

	if (all_line)
	{
		LWCOLLECTION *mline = lwcollection_construct_empty(MULTILINETYPE, srid, any_hasz, false);
		for (uint32_t i = 0; i < parts->count; i++)
		{
			if (parts->geoms[i]->type == LINETYPE)
			{
				LWCOLLECTION *next = lwcollection_add_lwgeom(mline, parts->geoms[i]);
				if (!next)
				{
					lwcollection_free(mline);
					return NULL;
				}
				mline = next;
			}
			else
			{
				LWCOLLECTION *sub = (LWCOLLECTION *)parts->geoms[i];
				for (uint32_t j = 0; j < sub->ngeoms; j++)
				{
					LWCOLLECTION *next = lwcollection_add_lwgeom(mline, sub->geoms[j]);
					if (!next)
					{
						lwcollection_free(mline);
						return NULL;
					}
					mline = next;
				}
				sub->ngeoms = 0;
				lwcollection_free(sub);
			}
		}
		parts->count = 0;
		return (LWGEOM *)mline;
	}

	LWCOLLECTION *col = lwcollection_construct_empty(COLLECTIONTYPE, srid, any_hasz, false);
	for (uint32_t i = 0; i < parts->count; i++)
	{
		LWCOLLECTION *next = lwcollection_add_lwgeom(col, parts->geoms[i]);
		if (!next)
		{
			lwcollection_free(col);
			return NULL;
		}
		col = next;
	}
	parts->count = 0;
	return (LWGEOM *)col;
}

static LWGEOM *
collada_parse_mesh_work(ColladaReader *reader,
			const xmlNode *mesh_node,
			const ColladaMat4 *xform,
			int32_t srid,
			ColladaMeshCtx *ctx,
			ColladaPartList *prim_parts)
{
	bool saw_vertices = false;

	/* First pass: collect float_arrays across all sources in the mesh. */
	for (const xmlNode *c = mesh_node->children; c; c = c->next)
	{
		if (!collada_node_is(reader, c, "source"))
			continue;
		for (const xmlNode *sc = c->children; sc; sc = sc->next)
		{
			if (collada_node_is(reader, sc, "float_array"))
			{
				if (!collada_mesh_add_float_array(reader, ctx, sc))
					return NULL;
			}
		}
	}

	/* Second pass: resolve source accessors. */
	for (const xmlNode *c = mesh_node->children; c; c = c->next)
	{
		if (collada_node_is(reader, c, "source"))
		{
			if (!collada_mesh_parse_source(reader, ctx, c))
				return NULL;
		}
	}

	/* Third pass: resolve <vertices>. */
	for (const xmlNode *c = mesh_node->children; c; c = c->next)
	{
		if (collada_node_is(reader, c, "vertices"))
		{
			saw_vertices = true;
			if (!collada_mesh_parse_vertices(reader, ctx, c))
				return NULL;
		}
	}
	if (!saw_vertices)
		return collada_error(reader, "COLLADA mesh requires a <vertices> element.");

	/* Fourth pass: parse primitive elements. */
	for (const xmlNode *c = mesh_node->children; c; c = c->next)
	{
		bool is_triangles = collada_node_is(reader, c, "triangles");
		bool is_trifans = collada_node_is(reader, c, "trifans");
		bool is_tristrips = collada_node_is(reader, c, "tristrips");
		bool is_polylist = collada_node_is(reader, c, "polylist");
		bool is_polygons = collada_node_is(reader, c, "polygons");
		bool is_lines = collada_node_is(reader, c, "lines");
		bool is_linestrips = collada_node_is(reader, c, "linestrips");

		if (!is_triangles && !is_trifans && !is_tristrips && !is_polylist && !is_polygons &&
		    !is_lines && !is_linestrips)
			continue;

		const char *count_str = collada_attr(reader, c, "count");
		uint64_t prim_count = 0;
		if (!count_str || !collada_parse_u64(reader, count_str, &prim_count, "Invalid COLLADA primitive count."))
			return NULL;

		const ColladaSource *src = NULL;
		size_t voffset = 0;
		size_t stride = 1;
		if (!collada_parse_prim_inputs(reader, ctx, c, &src, &voffset, &stride))
			return NULL;

		LWGEOM *part = NULL;
		if (is_triangles)
			part = collada_parse_triangles(reader, src, voffset, stride, prim_count, c, xform, srid);
		else if (is_trifans)
			part = collada_parse_tri_fans_or_strips(
			    reader, src, voffset, stride, prim_count, c, false, xform, srid);
		else if (is_tristrips)
			part = collada_parse_tri_fans_or_strips(
			    reader, src, voffset, stride, prim_count, c, true, xform, srid);
		else if (is_polylist)
			part = collada_parse_polylist(reader, src, voffset, stride, prim_count, c, xform, srid);
		else if (is_polygons)
			part = collada_parse_polygons(reader, src, voffset, stride, prim_count, c, xform, srid);
		else if (is_lines)
			part = collada_parse_lines(reader, src, voffset, stride, prim_count, c, xform, srid);
		else
			part = collada_parse_linestrips(reader, src, voffset, stride, prim_count, c, xform, srid);

		if (!part || !collada_part_list_push(prim_parts, part))
		{
			if (part)
				lwgeom_free(part);
			return NULL;
		}
	}

	/* A mesh without primitives represents points from its <vertices> POSITION source. */
	if (prim_parts->count == 0 && ctx->nvertices > 0)
	{
		const ColladaSource *src = &ctx->sources[ctx->vertices[0].pos_source_idx];
		if (!collada_validate_pos_source(reader, src))
			return NULL;
		bool hasz = src->hasz || collada_xform_adds_z(xform);

		if (src->count > UINT32_MAX)
			return collada_error(reader, "COLLADA vertex count exceeds maximum geometry size.");
		if (src->count == 0)
			return (LWGEOM *)lwcollection_construct_empty(MULTIPOINTTYPE, srid, hasz, false);
		if (src->count == 1)
		{
			POINT4D pt;
			if (!collada_read_vertex_pt(reader, src, 0, xform, &pt))
				return NULL;
			POINTARRAY *pa = ptarray_construct(hasz, false, 1);
			ptarray_set_point4d(pa, 0, &pt);
			return (LWGEOM *)lwpoint_construct(srid, NULL, pa);
		}
		LWCOLLECTION *mpt = lwcollection_construct_empty(MULTIPOINTTYPE, srid, hasz, false);
		for (size_t i = 0; i < src->count; i++)
		{
			POINT4D pt;
			if (!collada_read_vertex_pt(reader, src, (uint32_t)i, xform, &pt))
			{
				lwcollection_free(mpt);
				return NULL;
			}
			POINTARRAY *pa = ptarray_construct(hasz, false, 1);
			ptarray_set_point4d(pa, 0, &pt);
			LWCOLLECTION *next = lwcollection_add_lwgeom(mpt, (LWGEOM *)lwpoint_construct(srid, NULL, pa));
			if (!next)
			{
				ptarray_free(pa);
				lwcollection_free(mpt);
				return NULL;
			}
			mpt = next;
		}
		return (LWGEOM *)mpt;
	}

	return collada_combine_parts(prim_parts, srid, true);
}

static LWGEOM *
collada_parse_mesh(ColladaReader *reader, const xmlNode *mesh_node, const ColladaMat4 *xform, int32_t srid)
{
	ColladaMeshCtx ctx = {0};
	ColladaPartList prim_parts = {0};
	LWGEOM *result = collada_parse_mesh_work(reader, mesh_node, xform, srid, &ctx, &prim_parts);

	collada_part_list_free(&prim_parts);
	collada_mesh_ctx_free(&ctx);
	return result;
}

static bool
collada_node_has_id(const xmlNode *node, const char *id)
{
	xmlChar *cid = xmlGetNoNsProp(node, BAD_CAST "id");
	bool match = cid && strcmp((const char *)cid, id) == 0;
	xmlFree(cid);
	return match;
}

static const xmlNode *
collada_find_by_id_in_library(const ColladaReader *reader,
			      const xmlNode *root,
			      const char *lib_name,
			      const char *elem_name,
			      const char *id)
{
	for (const xmlNode *lib = root->children; lib; lib = lib->next)
	{
		if (!collada_node_is(reader, lib, lib_name))
			continue;
		for (const xmlNode *c = lib->children; c; c = c->next)
		{
			if (collada_node_is(reader, c, elem_name) && collada_node_has_id(c, id))
				return c;
		}
	}
	return NULL;
}

static const xmlNode *
collada_find_node_recursive(const ColladaReader *reader, const xmlNode *parent, const char *id, uint32_t depth)
{
	if (depth > MAX_COLLADA_DEPTH)
		return NULL;
	for (const xmlNode *c = parent->children; c; c = c->next)
	{
		if (c->type != XML_ELEMENT_NODE)
			continue;
		if (collada_node_is(reader, c, "node") && collada_node_has_id(c, id))
			return c;
		const xmlNode *found = collada_find_node_recursive(reader, c, id, depth + 1);
		if (found)
			return found;
	}
	return NULL;
}

static bool
collada_apply_node_transform(ColladaReader *reader, const xmlNode *node, ColladaMat4 *mat)
{
	double *vals = NULL;
	size_t nvals = 0;
	ColladaMat4 t;

	if (collada_node_is(reader, node, "matrix"))
	{
		if (!collada_parse_double_list(reader, collada_content(reader, node), &vals, &nvals, true, 16))
			return false;
		memcpy(t.m, vals, sizeof(double) * 16);
		t.is_identity = false;
		lwfree(vals);
		collada_mat4_mul(mat, mat, &t);
		return true;
	}
	if (collada_node_is(reader, node, "translate"))
	{
		if (!collada_parse_double_list(reader, collada_content(reader, node), &vals, &nvals, true, 3))
			return false;
		collada_mat4_identity(&t);
		t.m[3] = vals[0];
		t.m[7] = vals[1];
		t.m[11] = vals[2];
		t.is_identity = (vals[0] == 0.0 && vals[1] == 0.0 && vals[2] == 0.0);
		lwfree(vals);
		collada_mat4_mul(mat, mat, &t);
		return true;
	}
	if (collada_node_is(reader, node, "scale"))
	{
		if (!collada_parse_double_list(reader, collada_content(reader, node), &vals, &nvals, true, 3))
			return false;
		collada_mat4_identity(&t);
		t.m[0] = vals[0];
		t.m[5] = vals[1];
		t.m[10] = vals[2];
		t.is_identity = (vals[0] == 1.0 && vals[1] == 1.0 && vals[2] == 1.0);
		lwfree(vals);
		collada_mat4_mul(mat, mat, &t);
		return true;
	}
	if (collada_node_is(reader, node, "rotate"))
	{
		if (!collada_parse_double_list(reader, collada_content(reader, node), &vals, &nvals, true, 4))
			return false;
		double ax = vals[0], ay = vals[1], az = vals[2], deg = vals[3];
		lwfree(vals);
		double len = sqrt(ax * ax + ay * ay + az * az);
		if (len > 0.0 && deg != 0.0)
		{
			ax /= len;
			ay /= len;
			az /= len;
			double rad = deg * (M_PI / 180.0);
			double c = cos(rad);
			double s = sin(rad);
			double omc = 1.0 - c;
			collada_mat4_identity(&t);
			t.m[0] = ax * ax * omc + c;
			t.m[1] = ax * ay * omc - az * s;
			t.m[2] = ax * az * omc + ay * s;
			t.m[4] = ay * ax * omc + az * s;
			t.m[5] = ay * ay * omc + c;
			t.m[6] = ay * az * omc - ax * s;
			t.m[8] = az * ax * omc - ay * s;
			t.m[9] = az * ay * omc + ax * s;
			t.m[10] = az * az * omc + c;
			t.is_identity = false;
			collada_mat4_mul(mat, mat, &t);
		}
		return true;
	}
	return true;
}

static bool
collada_instantiate_geometry(ColladaReader *reader,
			     const xmlNode *geom_node,
			     const ColladaMat4 *xform,
			     int32_t srid,
			     ColladaPartList *out)
{
	const xmlNode *mesh_node = NULL;

	if (++reader->instances > MAX_COLLADA_INSTANCES)
		return collada_error_false(reader, "COLLADA geometry instance limit exceeded.");

	for (const xmlNode *c = geom_node->children; c; c = c->next)
	{
		if (collada_node_is(reader, c, "mesh"))
		{
			mesh_node = c;
			break;
		}
	}
	if (!mesh_node)
		return collada_error_false(reader, "COLLADA geometry element must contain a <mesh>.");

	LWGEOM *g = collada_parse_mesh(reader, mesh_node, xform, srid);
	if (!g)
		return false;
	if (!collada_part_list_push(out, g))
	{
		lwgeom_free(g);
		return false;
	}
	return true;
}

static bool
collada_traverse_node(ColladaReader *reader,
		      const xmlNode *root,
		      const xmlNode *node,
		      const ColladaMat4 *parent_xform,
		      int32_t srid,
		      uint32_t depth,
		      ColladaPartList *out)
{
	ColladaMat4 local = *parent_xform;

	if (depth > MAX_COLLADA_DEPTH)
		return collada_error_false(reader, "COLLADA node hierarchy exceeds maximum depth.");

	for (const xmlNode *c = node->children; c; c = c->next)
	{
		if (!collada_apply_node_transform(reader, c, &local))
			return false;
	}

	for (const xmlNode *c = node->children; c; c = c->next)
	{
		if (collada_node_is(reader, c, "instance_geometry"))
		{
			const char *gid = collada_fragment_id(reader,
							      collada_attr(reader, c, "url"),
							      "Invalid COLLADA instance_geometry url.");
			if (!gid)
				return false;
			const xmlNode *gnode = collada_find_by_id_in_library(
			    reader, root, "library_geometries", "geometry", gid);
			if (!gnode)
				return collada_error_false(reader, "COLLADA instance_geometry target not found.");
			if (!collada_instantiate_geometry(reader, gnode, &local, srid, out))
				return false;
		}
		else if (collada_node_is(reader, c, "instance_node"))
		{
			const char *nid = collada_fragment_id(reader,
							      collada_attr(reader, c, "url"),
							      "Invalid COLLADA instance_node url.");
			if (!nid)
				return false;
			const xmlNode *target = collada_find_node_recursive(reader, root, nid, 0);
			if (!target)
				return collada_error_false(reader, "COLLADA instance_node target not found.");
			if (!collada_traverse_node(reader, root, target, &local, srid, depth + 1, out))
				return false;
		}
		else if (collada_node_is(reader, c, "node"))
		{
			if (!collada_traverse_node(reader, root, c, &local, srid, depth + 1, out))
				return false;
		}
	}
	return true;
}

static LWGEOM *
lw_collada_geometry_work(ColladaReader *reader, int32_t srid, ColladaPartList *parts)
{
	const xmlNode *root = xmlDocGetRootElement(reader->doc);
	const char *version;
	const xmlNode *scene_node = NULL;
	const xmlNode *inst_vs = NULL;
	ColladaMat4 ident;

	if (!root || root->type != XML_ELEMENT_NODE || !xmlStrEqual(root->name, BAD_CAST "COLLADA"))
		return collada_error(reader, "Expected a <COLLADA> root element.");

	if (root->ns)
	{
		if (!root->ns->href ||
		    (!xmlStrEqual(root->ns->href, BAD_CAST COLLADA_NS_14) &&
		     !xmlStrEqual(root->ns->href, BAD_CAST COLLADA_NS_15)))
			return collada_error(reader, "Unsupported COLLADA XML namespace.");
		reader->ns_href = root->ns->href;
	}
	else
	{
		reader->ns_href = NULL;
	}

	version = collada_attr(reader, root, "version");
	if (version && strncmp(version, "1.4.", 4) != 0 && strncmp(version, "1.5.", 4) != 0)
		return collada_error(reader, "Unsupported COLLADA version (expected 1.4.x or 1.5.x).");

	collada_mat4_identity(&ident);

	for (const xmlNode *c = root->children; c; c = c->next)
	{
		if (collada_node_is(reader, c, "scene"))
		{
			scene_node = c;
			break;
		}
	}
	if (scene_node)
	{
		for (const xmlNode *c = scene_node->children; c; c = c->next)
		{
			if (collada_node_is(reader, c, "instance_visual_scene"))
			{
				inst_vs = c;
				break;
			}
		}
	}

	if (inst_vs)
	{
		const char *vsid = collada_fragment_id(reader,
						       collada_attr(reader, inst_vs, "url"),
						       "Invalid COLLADA instance_visual_scene url.");
		if (!vsid)
			return NULL;
		const xmlNode *vs =
		    collada_find_by_id_in_library(reader, root, "library_visual_scenes", "visual_scene", vsid);
		if (!vs)
			return collada_error(reader, "COLLADA visual_scene target not found.");

		for (const xmlNode *c = vs->children; c; c = c->next)
		{
			if (collada_node_is(reader, c, "node"))
			{
				if (!collada_traverse_node(reader, root, c, &ident, srid, 0, parts))
					return NULL;
			}
		}
	}
	else
	{
		/* No active visual scene: extract all geometries directly from library_geometries. */
		for (const xmlNode *lib = root->children; lib; lib = lib->next)
		{
			if (!collada_node_is(reader, lib, "library_geometries"))
				continue;
			for (const xmlNode *g = lib->children; g; g = g->next)
			{
				if (collada_node_is(reader, g, "geometry"))
				{
					if (!collada_instantiate_geometry(reader, g, &ident, srid, parts))
						return NULL;
				}
			}
		}
	}

	return collada_combine_parts(parts, srid, false);
}

static LWGEOM *
lw_collada_geometry(ColladaReader *reader, int32_t srid)
{
	ColladaPartList parts = {0};
	LWGEOM *result = lw_collada_geometry_work(reader, srid, &parts);

	collada_part_list_free(&parts);
	return result;
}

static void
lw_collada_reject_dtd(void *arg, const xmlChar *name, const xmlChar *external_id, const xmlChar *system_id)
{
	xmlParserCtxtPtr parser = (xmlParserCtxtPtr)arg;
	bool *rejected_dtd = (bool *)parser->_private;

	(void)name;
	(void)external_id;
	(void)system_id;
	*rejected_dtd = true;
	xmlStopParser(parser);
}

#endif /* HAVE_LIBXML2 */

static LWGEOM *
lw_collada_fail(const char **errdetail, const char *detail, bool wrap_prefix)
{
	if (errdetail)
		*errdetail = detail;
	else if (wrap_prefix)
		lwerror("invalid COLLADA document: %s", detail);
	else
		lwerror("%s", detail);
	return NULL;
}

LWGEOM *
lwgeom_from_collada_internal(const char *collada,
			     size_t size,
			     int32_t srid,
			     const char **errdetail,
			     lw_xml_set_cleanup_cb set_cleanup,
			     void *userdata)
{
#ifdef HAVE_LIBXML2
	ColladaReader *reader;
	LWGEOM *geom = NULL;
	const char *detail;
	int options = XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING | XML_PARSE_IGNORE_ENC;
	const char *fallback = "Expected a well-formed COLLADA XML document without a document type declaration.";

#if LIBXML_VERSION >= 21300
	options |= XML_PARSE_NO_XXE;
#endif

	if (!collada || size == 0 || size > INT_MAX)
		return lw_collada_fail(errdetail, fallback, true);

	reader = lwalloc0(sizeof(*reader));
	if (set_cleanup)
		set_cleanup(userdata, lw_collada_cleanup, reader);

	xmlInitParser();
	reader->parser = xmlNewParserCtxt();
	if (!reader->parser)
	{
		if (set_cleanup)
			set_cleanup(userdata, NULL, NULL);
		lwfree(reader);
		return lw_collada_fail(errdetail, "could not allocate XML parser", false);
	}

	reader->parser->_private = &reader->rejected_dtd;
	reader->parser->sax->internalSubset = lw_collada_reject_dtd;
	reader->doc = xmlCtxtReadMemory(reader->parser, collada, (int)size, NULL, "UTF-8", options);
	xmlFreeParserCtxt(reader->parser);
	reader->parser = NULL;

	if (!reader->doc || reader->rejected_dtd)
		collada_error(reader, fallback);
	else
		geom = lw_collada_geometry(reader, clamp_srid(srid));

	if (set_cleanup)
		set_cleanup(userdata, NULL, NULL);

	lw_collada_cleanup(reader);
	detail = reader->errdetail;
	lwfree(reader);

	if (!geom)
		return lw_collada_fail(errdetail, detail ? detail : fallback, true);

	return geom;
#else
	(void)collada;
	(void)size;
	(void)srid;
	(void)set_cleanup;
	(void)userdata;
	return lw_collada_fail(errdetail, "COLLADA input requires libxml2", false);
#endif
}

LWGEOM *
lwgeom_from_collada(const char *collada, size_t size, int32_t srid)
{
	return lwgeom_from_collada_internal(collada, size, srid, NULL, NULL, NULL);
}
