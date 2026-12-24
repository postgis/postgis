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
 * Copyright 2020 Paul Ramsey <pramsey@cleverelephant.ca>
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 **********************************************************************/

#include "postgres.h"
#include "fmgr.h"
#include "funcapi.h"
#include "access/htup_details.h"

#include "../postgis_config.h"
#include "lwgeom_pg.h"
#include "liblwgeom_internal.h"

#include <math.h>
#include <float.h>
#include <string.h>
#include <stdio.h>


Datum ST_Hexagon(PG_FUNCTION_ARGS);
Datum ST_Square(PG_FUNCTION_ARGS);
Datum ST_ShapeGrid(PG_FUNCTION_ARGS);

/* ********* ********* ********* ********* ********* ********* ********* ********* */

typedef enum
{
	SHAPE_SQUARE,
	SHAPE_HEXAGON,
	SHAPE_TRIANGLE
} GeometryShape;

typedef struct GeometryGridState
{
	GeometryShape cell_shape;
	bool done;
	int32_t srid;
	double size;
	int32_t i, j, column_max;
	/* Hexagons have staggered rows in odd columns. Squares use the same range for both. */
	int32_t row_min[2], row_max[2];
} GeometryGridState;

/* ********* ********* ********* ********* ********* ********* ********* ********* */

static inline double
pgis_grid_index(double coordinate, double step)
{
	double index = floor(coordinate / step);

	/* Division can round to an integer on either side of a constructed edge. */
	if (coordinate < step * index)
		return index - 1;
	if (coordinate >= step * (index + 1))
		return index + 1;
	return index;
}

static inline int32_t
pgis_grid_int32(double index, const char *name)
{
	if (!FLOAT8_FITS_IN_INT32(index))
		lwpgerror("%s: cell index out of range", name);
	return (int32_t)index;
}

#define HEX_COLUMN_WIDTH 1.5

/* Keep the original rounded cos(pi/6) so all callers share the same vertices. */
static inline double
pgis_hexagon_height(double size)
{ return size * (2 * 0.8660254037844387); }

/* Build origin hexagon centered around origin point */
static const double hex_x[] = {-1.0, -0.5,  0.5, 1.0, 0.5, -0.5, -1.0};
static const double hex_y[] = {0.0, -0.5, -0.5, 0.0, 0.5, 0.5, 0.0};

static inline double
pgis_hexagon_column(double size, double x)
{ return (x / size) / HEX_COLUMN_WIDTH; }

static inline double
pgis_hexagon_x(double size, double i, uint32_t vertex)
{ return size * (HEX_COLUMN_WIDTH * i + hex_x[vertex]); }

/* Even and odd columns have horizontal edges a half-row apart. */
static void
pgis_hexagon_rows(double size, double y, bool lower_on_tie, double rows[2])
{
	double height = pgis_hexagon_height(size);
	double row = pgis_grid_index(y, height);
	double edge = height * (row + 0.5);

	rows[0] = row + (lower_on_tie ? y > edge : y >= edge);
	rows[1] = row - (lower_on_tie && y == height * row);
}

static inline POINT2D
pgis_hexagon_vertex(double size, int64_t i, double j, uint32_t vertex)
{
	double height = pgis_hexagon_height(size);
	double row = j + (i % 2 ? 0.5 : 0.0) + hex_y[vertex];
	POINT2D p;
	p.x = pgis_hexagon_x(size, i, vertex);
	/* A half-row can still be finite when the full height overflows. */
	p.y = isfinite(height) ? height * row : pgis_hexagon_height(size * row);
	return p;
}

static LWGEOM *
hexagon(double origin_x, double origin_y, double size, int cell_i, int cell_j, int32_t srid)
{
	POINTARRAY **ppa = lwalloc(sizeof(POINTARRAY*));
	POINTARRAY *pa = ptarray_construct(0, 0, 7);

	for (uint32_t i = 0; i < 7; ++i)
	{
		POINT2D vertex = pgis_hexagon_vertex(size, cell_i, cell_j, i);
		POINT4D pt = {origin_x + vertex.x, origin_y + vertex.y, 0, 0};
		ptarray_set_point4d(pa, i, &pt);
	}

	ppa[0] = pa;
	return lwpoly_as_lwgeom(lwpoly_construct(srid, NULL, 1 /* nrings */, ppa));
}

static GeometryGridState *
hexagon_grid_state(double size, const GBOX *gbox, int32_t srid)
{
	GeometryGridState *state = palloc0(sizeof(GeometryGridState));
	const char *name = "ST_HexagonGrid";
	double first = floor(pgis_hexagon_column(size, gbox->xmin));
	double last = ceil(pgis_hexagon_column(size, gbox->xmax));
	double low[2], high[2];

	state->cell_shape = SHAPE_HEXAGON;
	state->size = size;
	state->srid = srid;

	/* Compare the actual tips, since subtracting a rounded center can miss a column. */
	if (gbox->xmin > pgis_hexagon_x(size, first, 3))
		first++;
	if (gbox->xmax < pgis_hexagon_x(size, last, 0))
		last--;
	state->i = pgis_grid_int32(first, name);
	state->column_max = pgis_grid_int32(last, name);

	/* Preserve the grid's upper-row convention for bounds on a horizontal edge. */
	pgis_hexagon_rows(size, gbox->ymin, false, low);
	pgis_hexagon_rows(size, gbox->ymax, false, high);
	/* A single column may fit even when a row in the other parity would not. */
	for (uint32_t parity = 0; parity < 2; parity++)
	{
		if (first == last && parity != (state->i % 2 != 0))
			continue;
		state->row_min[parity] = pgis_grid_int32(low[parity], name);
		state->row_max[parity] = pgis_grid_int32(high[parity], name);
	}
	state->j = state->row_min[state->i % 2 != 0];
	return state;
}

/* ********* ********* ********* ********* ********* ********* ********* ********* */

static LWGEOM *
square(double origin_x, double origin_y, double size, int cell_i, int cell_j, int32_t srid)
{
	double ll_x = origin_x + (size * cell_i);
	double ll_y = origin_y + (size * cell_j);
	double ur_x = origin_x + (size * (cell_i + 1.0));
	double ur_y = origin_y + (size * (cell_j + 1.0));
	return (LWGEOM*)lwpoly_construct_envelope(srid, ll_x, ll_y, ur_x, ur_y);
}

static GeometryGridState *
square_grid_state(double size, const GBOX *gbox, int32_t srid)
{
	GeometryGridState *state = palloc0(sizeof(GeometryGridState));
	const char *name = "ST_SquareGrid";

	state->cell_shape = SHAPE_SQUARE;
	state->size = size;
	state->srid = srid;
	state->i = pgis_grid_int32(pgis_grid_index(gbox->xmin, size), name);
	state->column_max = pgis_grid_int32(pgis_grid_index(gbox->xmax, size), name);
	state->row_min[0] = state->row_min[1] = pgis_grid_int32(pgis_grid_index(gbox->ymin, size), name);
	state->row_max[0] = state->row_max[1] = pgis_grid_int32(pgis_grid_index(gbox->ymax, size), name);
	state->j = state->row_min[0];
	return state;
}

static void
pgis_grid_state_next(GeometryGridState *state)
{
	/* Test before incrementing, since either limit can be INT32_MAX. */
	if (state->j < state->row_max[state->i % 2 != 0])
		state->j++;
	else if (state->i < state->column_max)
	{
		state->i++;
		state->j = state->row_min[state->i % 2 != 0];
	}
	else
		state->done = true;
}

/**
 * Between adjacent column centers, only the nearest row of each column
 * can contain the point. Test the edge as constructed, since comparing
 * rounded center distances can put a point on the wrong side of it.
 */
static void
pgis_hexagon_cell(double size, POINT2D p, double *i, double *j)
{
	double column, rows[2];
	int64_t left;
	bool odd, upper;
	POINT2D tip, corner;
	const POINT2D *bottom, *top;

	/* Leave room for the two candidate vertices beyond the input point. */
	if (size > DBL_MAX / (2.0 * (INT32_MAX + 2.0)))
	{
		size *= 0.25;
		p.x *= 0.25;
		/* Preserve the side of the zero row even for subnormal Y. */
		if (fabs(p.y) >= DBL_MIN)
			p.y *= 0.25;
	}
	column = ceil(pgis_hexagon_column(size, p.x)) - 1;
	pgis_hexagon_rows(size, p.y, true, rows);

	/* Only fail here if both candidates are outside the index range. */
	if (column < INT32_MIN - 1.0 || column > INT32_MAX || rows[0] < INT32_MIN || rows[1] > INT32_MAX)
		lwpgerror("ST_HexagonCell: cell index out of range");
	left = (int64_t)column;
	odd = left % 2 != 0;

	tip = pgis_hexagon_vertex(size, left, rows[odd], 3);
	upper = p.y > tip.y;
	corner = pgis_hexagon_vertex(size, left, rows[odd], upper ? 4 : 2);

	/* Test the edge from bottom to top. A tie belongs to the left column. */
	bottom = upper ? &tip : &corner;
	top = upper ? &corner : &tip;
	if (lw_cross_sign_exact(bottom, top, &p) < 0)
	{
		column++;
		odd = !odd;
	}
	*i = column;
	*j = rows[odd];
}

static Datum
pgis_grid_cell(FunctionCallInfo fcinfo, GeometryShape shape, const char *name)
{
	FuncCallContext *funcctx = SRF_IS_FIRSTCALL() ? SRF_FIRSTCALL_INIT() : SRF_PERCALL_SETUP();
	double size = PG_GETARG_FLOAT8(0);
	GSERIALIZED *geom;
	POINT4D pt;
	double i, j;
	TupleDesc desc;
	Datum values[2];
	bool nulls[2] = {false, false};
	bool has_point;

	if (funcctx->call_cntr)
		SRF_RETURN_DONE(funcctx);
	if (!isfinite(size) || size <= 0)
		lwpgerror("%s: size must be finite and positive", name);

	geom = PG_GETARG_GSERIALIZED_P(1);
	if (gserialized_get_type(geom) != POINTTYPE)
		lwpgerror("%s: geometry must be a point", name);
	has_point = gserialized_peek_first_point(geom, &pt);
	PG_FREE_IF_COPY(geom, 1);
	if (!has_point)
		SRF_RETURN_DONE(funcctx);
	if (!isfinite(pt.x) || !isfinite(pt.y))
		lwpgerror("%s: point coordinates must be finite", name);

	if (shape == SHAPE_HEXAGON)
		pgis_hexagon_cell(size, (POINT2D){pt.x, pt.y}, &i, &j);
	else
	{
		i = pgis_grid_index(pt.x, size);
		j = pgis_grid_index(pt.y, size);
	}

	if (get_call_result_type(fcinfo, NULL, &desc) != TYPEFUNC_COMPOSITE)
		lwpgerror("%s: return type must be a row type", name);
	values[0] = Int32GetDatum(pgis_grid_int32(i, name));
	values[1] = Int32GetDatum(pgis_grid_int32(j, name));
	SRF_RETURN_NEXT(funcctx, HeapTupleGetDatum(heap_form_tuple(BlessTupleDesc(desc), values, nulls)));
}

PG_FUNCTION_INFO_V1(ST_HexagonCell);
Datum
ST_HexagonCell(PG_FUNCTION_ARGS)
{ return pgis_grid_cell(fcinfo, SHAPE_HEXAGON, __func__); }

PG_FUNCTION_INFO_V1(ST_SquareCell);
Datum
ST_SquareCell(PG_FUNCTION_ARGS)
{ return pgis_grid_cell(fcinfo, SHAPE_SQUARE, __func__); }

/**
* ST_HexagonGrid(size float8, bounds geometry)
* ST_SquareGrid(size float8, bounds geometry)
*/
PG_FUNCTION_INFO_V1(ST_ShapeGrid);
Datum ST_ShapeGrid(PG_FUNCTION_ARGS)
{
	FuncCallContext *funcctx;

	GSERIALIZED *gbounds;
	GeometryGridState *state = NULL;

	LWGEOM *lwgeom;
	bool isnull[3] = {0,0,0}; /* needed to say no value is null */
	Datum tuple_arr[3]; /* used to construct the composite return value */
	HeapTuple tuple;
	Datum result; /* the actual composite return value */

	if (SRF_IS_FIRSTCALL())
	{
		MemoryContext oldcontext;
		const char *func_name;
		char gbounds_is_empty;
		GBOX bounds;
		double size;
		funcctx = SRF_FIRSTCALL_INIT();

		/* Get a local copy of the bounds we are going to fill with shapes */
		gbounds = PG_GETARG_GSERIALIZED_P(1);
		size = PG_GETARG_FLOAT8(0);

		gbounds_is_empty = (gserialized_get_gbox_p(gbounds, &bounds) == LW_FAILURE);

		/* quick opt-out if we get nonsensical inputs  */
		if (size <= 0.0 || gbounds_is_empty)
		{
			funcctx = SRF_PERCALL_SETUP();
			SRF_RETURN_DONE(funcctx);
		}

		oldcontext = MemoryContextSwitchTo(funcctx->multi_call_memory_ctx);

		/*
		* Support both hexagon and square grids with one function,
		* by checking the calling signature up front.
		*/
		func_name = get_func_name(fcinfo->flinfo->fn_oid);
		if (strcmp(func_name, "st_hexagongrid") == 0)
		{
			state = hexagon_grid_state(size, &bounds, gserialized_get_srid(gbounds));
		}
		else if (strcmp(func_name, "st_squaregrid") == 0)
		{
			state = square_grid_state(size, &bounds, gserialized_get_srid(gbounds));
		}
		else
		{
			ereport(ERROR, (errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				errmsg("%s called from unsupported functional context '%s'", __func__, func_name)));
		}

		funcctx->user_fctx = state;

		/* get tuple description for return type */
		if (get_call_result_type(fcinfo, 0, &funcctx->tuple_desc) != TYPEFUNC_COMPOSITE)
		{
			ereport(ERROR, (errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				errmsg("set-valued function called in context that cannot accept a set")));
		}

		BlessTupleDesc(funcctx->tuple_desc);
		MemoryContextSwitchTo(oldcontext);
	}

	/* stuff done on every call of the function */
	funcctx = SRF_PERCALL_SETUP();

	/* get state */
	state = funcctx->user_fctx;

	/* Stop when we've used up all the grid squares */
	if (state->done)
	{
		SRF_RETURN_DONE(funcctx);
	}

	/* Store grid cell coordinates */
	tuple_arr[1] = Int32GetDatum(state->i);
	tuple_arr[2] = Int32GetDatum(state->j);

	/* Generate geometry */
	switch (state->cell_shape)
	{
		case SHAPE_HEXAGON:
			lwgeom = hexagon(0.0, 0.0, state->size, state->i, state->j, state->srid);
			break;
		case SHAPE_SQUARE:
			lwgeom = square(0.0, 0.0, state->size, state->i, state->j, state->srid);
			break;
		default:
			ereport(ERROR, (errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
				errmsg("%s called from with unsupported shape '%d'", __func__, state->cell_shape)));
	}

	pgis_grid_state_next(state);
	tuple_arr[0] = PointerGetDatum(geometry_serialize(lwgeom));
	lwfree(lwgeom);

	/* Form tuple and return */
	tuple = heap_form_tuple(funcctx->tuple_desc, tuple_arr, isnull);
	result = HeapTupleGetDatum(tuple);
	SRF_RETURN_NEXT(funcctx, result);
}

/**
* ST_Hexagon(size double, cell_i integer default 0, cell_j integer default 0, origin geometry default 'POINT(0 0)')
*/
PG_FUNCTION_INFO_V1(ST_Hexagon);
Datum ST_Hexagon(PG_FUNCTION_ARGS)
{
	LWPOINT *lwpt;
	double size = PG_GETARG_FLOAT8(0);
	GSERIALIZED *ghex;
	int cell_i = PG_GETARG_INT32(1);
	int cell_j = PG_GETARG_INT32(2);
	GSERIALIZED *gorigin = PG_GETARG_GSERIALIZED_P(3);
	LWGEOM *lwhex;
	LWGEOM *lworigin = lwgeom_from_gserialized(gorigin);

	if (lwgeom_is_empty(lworigin))
	{
		elog(ERROR, "%s: origin point is empty", __func__);
		PG_RETURN_NULL();
	}

	lwpt = lwgeom_as_lwpoint(lworigin);
	if (!lwpt)
	{
		elog(ERROR, "%s: origin argument is not a point", __func__);
		PG_RETURN_NULL();
	}

	lwhex = hexagon(lwpoint_get_x(lwpt), lwpoint_get_y(lwpt),
	                size, cell_i, cell_j,
		            lwgeom_get_srid(lworigin));

	ghex = geometry_serialize(lwhex);
	PG_FREE_IF_COPY(gorigin, 3);
	PG_RETURN_POINTER(ghex);
}


/**
* ST_Square(size double, cell_i integer, cell_j integer, origin geometry default 'POINT(0 0)')
*/
PG_FUNCTION_INFO_V1(ST_Square);
Datum ST_Square(PG_FUNCTION_ARGS)
{
	LWPOINT *lwpt;
	double size = PG_GETARG_FLOAT8(0);
	GSERIALIZED *gsqr;
	int cell_i = PG_GETARG_INT32(1);
	int cell_j = PG_GETARG_INT32(2);
	GSERIALIZED *gorigin = PG_GETARG_GSERIALIZED_P(3);
	LWGEOM *lwsqr;
	LWGEOM *lworigin = lwgeom_from_gserialized(gorigin);

	if (lwgeom_is_empty(lworigin))
	{
		elog(ERROR, "%s: origin point is empty", __func__);
		PG_RETURN_NULL();
	}

	lwpt = lwgeom_as_lwpoint(lworigin);
	if (!lwpt)
	{
		elog(ERROR, "%s: origin argument is not a point", __func__);
		PG_RETURN_NULL();
	}

	lwsqr = square(lwpoint_get_x(lwpt), lwpoint_get_y(lwpt),
	               size, cell_i, cell_j,
		           lwgeom_get_srid(lworigin));

	gsqr = geometry_serialize(lwsqr);
	PG_FREE_IF_COPY(gorigin, 3);
	PG_RETURN_POINTER(gsqr);
}
