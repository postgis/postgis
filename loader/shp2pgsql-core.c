/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 *
 * Copyright (C) 2008 OpenGeo.org
 * Copyright (C) 2009 Mark Cave-Ayland <mark.cave-ayland@siriusit.co.uk>
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 * Maintainer: Paul Ramsey <pramsey@cleverelephant.ca>
 *
 **********************************************************************/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "../postgis_config.h"

#include <errno.h>
#include <math.h> /* for isnan */
#include <stdint.h>
#include <stdlib.h>
#include <strings.h>
#include <ctype.h>

#ifdef HAVE_SHP2PGSQL_ZIP
#include <cpl_string.h>
#include <cpl_vsi.h>
#endif

#include "shp2pgsql-core.h"
#include "../liblwgeom/liblwgeom.h"
#include "lwascii.h"
#include "../liblwgeom/lwgeom_log.h" /* for LWDEBUG macros */

/* Internal ring/point structures */
typedef struct struct_point {
	double x, y, z, m;
} Point;

typedef struct struct_ring {
	Point *list; /* list of points */
	struct struct_ring *next;
	int n;               /* number of points in list */
	unsigned int linked; /* number of "next" rings */
} Ring;

/*
 * Internal functions
 */

#define UTF8_GOOD_RESULT 0
#define UTF8_BAD_RESULT 1
#define UTF8_NO_RESULT 2

#define QUOTED_FIELD_NAME_SIZE (2 * (MAXFIELDNAMELEN - 1) + 3)

char *escape_copy_string(char *str);
char *escape_insert_string(char *str);

int GeneratePointGeometry(SHPLOADERSTATE *state, SHPObject *obj, char **geometry, int force_multi);
int PIP(Point P, Point *V, int n);
int FindPolygons(SHPObject *obj, Ring ***Out);
void ReleasePolygons(Ring **polys, int npolys);
static int shp_loader_is_zip_archive(const char *filename);

static int
shp_loader_is_zip_archive(const char *filename)
{
	const char *basename;
	const char *ext;

	if (!filename)
		return 0;

	basename = strrchr(filename, '/');
	if (!basename)
		basename = strrchr(filename, '\\');
	basename = basename ? basename + 1 : filename;

	ext = strrchr(basename, '.');
	return ext && strcasecmp(ext, ".zip") == 0;
}

#ifdef HAVE_SHP2PGSQL_ZIP
/* Shapelib keeps a copy of the hooks with each open handle. */
static SAFile
zip_open(const char *name, const char *access)
{ return (SAFile)VSIFOpenL(name, access); }

static SAOffset
zip_read(void *buf, SAOffset size, SAOffset count, SAFile file)
{ return VSIFReadL(buf, size, count, (VSILFILE *)file); }

static SAOffset
zip_seek(SAFile file, SAOffset offset, int whence)
{ return VSIFSeekL((VSILFILE *)file, offset, whence); }

static SAOffset
zip_tell(SAFile file)
{ return (SAOffset)VSIFTellL((VSILFILE *)file); }

static int
zip_close(SAFile file)
{ return VSIFCloseL((VSILFILE *)file); }

/* Select a single layer without unpacking any archive member to disk.
 * Let Shapelib resolve the sidecars relative to that layer as usual. */
static int
open_zip_layer(SHPLOADERSTATE *state)
{
	const char *filename = state->config->shp_file;
	const char *suffix = state->config->readshape ? ".shp" : ".dbf";
	const char *member = NULL;
	char **entries;
	char *root, *path;
	int matches = 0;
	SAHooks hooks;
	struct stat st;

	if (stat(filename, &st) != 0 || !S_ISREG(st.st_mode))
	{
		snprintf(state->message, SHPLOADERMSGLEN, _("%s: expected a local .zip archive."), filename);
		return SHPLOADERERR;
	}
	if (asprintf(&root, "/vsizip/{%s}", filename) < 0)
	{
		snprintf(state->message, SHPLOADERMSGLEN, _("Unable to allocate memory for archive path."));
		return SHPLOADERERR;
	}
	entries = VSIReadDirRecursive(root);
	for (int i = 0; entries && entries[i]; i++)
	{
		const char *ext = strrchr(entries[i], '.');
		if (!ext || strcasecmp(ext, suffix) != 0)
			continue;
		member = entries[i];
		matches++;
	}
	if (matches != 1)
	{
		snprintf(state->message,
			 SHPLOADERMSGLEN,
			 matches ? _("%s: multiple %s files in .zip archive. Unpack the desired layer first.")
				 : _("%s: no readable %s file in .zip archive."),
			 filename,
			 suffix);
		CSLDestroy(entries);
		free(root);
		return SHPLOADERERR;
	}
	if (asprintf(&path, "%s/%s", root, member) < 0)
		path = NULL;
	CSLDestroy(entries);
	free(root);
	if (!path)
	{
		snprintf(state->message, SHPLOADERMSGLEN, _("Unable to allocate memory for archive path."));
		return SHPLOADERERR;
	}

	SASetupDefaultHooks(&hooks);
	hooks.FOpen = zip_open;
	hooks.FRead = zip_read;
	hooks.FSeek = zip_seek;
	hooks.FTell = zip_tell;
	hooks.FClose = zip_close;
	if (state->config->readshape)
		state->hSHPHandle = SHPOpenLL(path, "rb", &hooks);
	state->hDBFHandle = DBFOpenLL(path, "rb", &hooks);
	free(path);

	if (state->config->readshape && !state->hSHPHandle)
	{
		snprintf(state->message,
			 SHPLOADERMSGLEN,
			 _("%s: could not open .shp and .shx files in .zip archive."),
			 filename);
		return SHPLOADERERR;
	}
	return SHPLOADEROK;
}
#endif

/* Return allocated string containing UTF8 string converted from encoding fromcode */
static int
utf8(const char *fromcode, char *inputbuf, char **outputbuf)
{
	iconv_t cd;
	char *outputptr;
	size_t outbytesleft;
	size_t inbytesleft;

	inbytesleft = strlen(inputbuf);

	cd = iconv_open("UTF-8", fromcode);
	if (cd == ((iconv_t)(-1)))
		return UTF8_NO_RESULT;

	outbytesleft = inbytesleft * 3 + 1; /* UTF8 string can be 3 times larger */
	/* then local string */
	*outputbuf = (char *)malloc(outbytesleft);
	if (!*outputbuf)
		return UTF8_NO_RESULT;

	memset(*outputbuf, 0, outbytesleft);
	outputptr = *outputbuf;

	/* Does this string convert cleanly? */
	if (iconv(cd, &inputbuf, &inbytesleft, &outputptr, &outbytesleft) == (size_t)-1)
	{
#ifdef HAVE_ICONVCTL
		int on = 1;
		/* No. Try to convert it while transliterating. */
		iconvctl(cd, ICONV_SET_TRANSLITERATE, &on);
		if (iconv(cd, &inputbuf, &inbytesleft, &outputptr, &outbytesleft) == -1)
		{
			/* No. Try to convert it while discarding errors. */
			iconvctl(cd, ICONV_SET_DISCARD_ILSEQ, &on);
			if (iconv(cd, &inputbuf, &inbytesleft, &outputptr, &outbytesleft) == -1)
			{
				/* Still no. Throw away the buffer and return. */
				free(*outputbuf);
				iconv_close(cd);
				return UTF8_NO_RESULT;
			}
		}
		iconv_close(cd);
		return UTF8_BAD_RESULT;
#else
		free(*outputbuf);
		iconv_close(cd);
		return UTF8_NO_RESULT;
#endif
	}
	/* Return a good result, converted string is in buffer. */
	iconv_close(cd);
	return UTF8_GOOD_RESULT;
}

/**
 * Escape input string suitable for COPY. If no characters require escaping, simply return
 * the input pointer. Otherwise return a new allocated string.
 */
char *
escape_copy_string(char *str)
{
	/*
	 * Escape the following characters by adding a preceding backslash
	 *      tab, backslash, cr, lf
	 *
	 * 1. find # of escaped characters
	 * 2. make new string
	 *
	 */

	char *result;
	char *ptr, *optr;
	int toescape = 0;
	size_t size;

	ptr = str;

	/* Count how many characters we need to escape so we know the size of the string we need to return */
	while (*ptr)
	{
		if (*ptr == '\t' || *ptr == '\\' || *ptr == '\n' || *ptr == '\r')
			toescape++;

		ptr++;
	}

	/* If we don't have to escape anything, simply return the input pointer */
	if (toescape == 0)
		return str;

	size = ptr - str + toescape + 1;
	result = calloc(1, size);
	if (!result)
		return NULL;
	optr = result;
	ptr = str;

	while (*ptr)
	{
		if (*ptr == '\t' || *ptr == '\\' || *ptr == '\n' || *ptr == '\r')
			*optr++ = '\\';

		*optr++ = *ptr++;
	}

	*optr = '\0';

	return result;
}

/**
 * Escape input string suitable for INSERT. If no characters require escaping, simply return
 * the input pointer. Otherwise return a new allocated string.
 */
char *
escape_insert_string(char *str)
{
	/*
	 * Escape single quotes by adding a preceding single quote
	 *
	 * 1. find # of characters
	 * 2. make new string
	 */

	char *result;
	char *ptr, *optr;
	int toescape = 0;
	size_t size;

	ptr = str;

	/* Count how many characters we need to escape so we know the size of the string we need to return */
	while (*ptr)
	{
		if (*ptr == '\'')
			toescape++;

		ptr++;
	}

	/* If we don't have to escape anything, simply return the input pointer */
	if (toescape == 0)
		return str;

	size = ptr - str + toescape + 1;
	result = calloc(1, size);
	if (!result)
		return NULL;
	optr = result;
	ptr = str;

	while (*ptr)
	{
		if (*ptr == '\'')
			*optr++ = '\'';

		*optr++ = *ptr++;
	}

	*optr = '\0';

	return result;
}

/**
 * @brief Generate an allocated geometry string for shapefile object obj using the state parameters
 * if "force_multi" is true, single points will instead be created as multipoints with a single vertice.
 */
int
GeneratePointGeometry(SHPLOADERSTATE *state, SHPObject *obj, char **geometry, int force_multi)
{
	LWGEOM **lwmultipoints;
	LWGEOM *lwgeom = NULL;

	POINT4D point4d;

	int dims = 0;
	int u;

	char *mem;
	size_t mem_length;

	FLAGS_SET_Z(dims, state->has_z);
	FLAGS_SET_M(dims, state->has_m);

	/* POINT EMPTY encoded as POINT(NaN NaN) */
	if (obj->nVertices == 1 && isnan(obj->padfX[0]) && isnan(obj->padfY[0]))
	{
		lwgeom = lwpoint_as_lwgeom(lwpoint_construct_empty(state->from_srid, state->has_z, state->has_m));
	}
	/* Not empty */
	else
	{
		/* Allocate memory for our array of LWPOINTs and our dynptarrays */
		lwmultipoints = malloc(sizeof(LWPOINT *) * obj->nVertices);
		if (!lwmultipoints)
		{
			snprintf(state->message, SHPLOADERMSGLEN, "unable to allocate memory for point geometry");
			return SHPLOADERERR;
		}

		/* We need an array of pointers to each of our sub-geometries */
		for (u = 0; u < obj->nVertices; u++)
		{
			/* Create a ptarray containing a single point */
			POINTARRAY *pa = ptarray_construct_empty(state->has_z, state->has_m, 1);

			/* Generate the point */
			point4d.x = obj->padfX[u];
			point4d.y = obj->padfY[u];

			if (state->has_z)
				point4d.z = obj->padfZ[u];
			if (state->has_m)
				point4d.m = obj->padfM[u];

			/* Add in the point! */
			ptarray_append_point(pa, &point4d, LW_TRUE);

			/* Generate the LWPOINT */
			lwmultipoints[u] = lwpoint_as_lwgeom(lwpoint_construct(state->from_srid, NULL, pa));
		}

		/* If we have more than 1 vertex then we are working on a MULTIPOINT and so generate a MULTIPOINT
		rather than a POINT */
		if ((obj->nVertices > 1) || force_multi)
		{
			lwgeom = lwcollection_as_lwgeom(lwcollection_construct(
			    MULTIPOINTTYPE, state->from_srid, NULL, obj->nVertices, lwmultipoints));
		}
		else
		{
			lwgeom = lwmultipoints[0];
			lwfree(lwmultipoints);
		}
	}

	if (state->config->use_wkt)
	{
		mem = lwgeom_to_wkt(lwgeom, WKT_EXTENDED, WKT_PRECISION, &mem_length);
	}
	else
	{
		mem = lwgeom_to_hexwkb_buffer(lwgeom, WKB_EXTENDED);
	}

	if (!mem)
	{
		snprintf(state->message, SHPLOADERMSGLEN, "unable to write geometry");
		lwgeom_free(lwgeom);
		return SHPLOADERERR;
	}

	/* Free all of the allocated items */
	lwgeom_free(lwgeom);

	/* Return the string - everything ok */
	*geometry = mem;

	return SHPLOADEROK;
}

/**
 * @brief Generate an allocated geometry string for shapefile object obj using the state parameters
 */
int
GenerateLineStringGeometry(SHPLOADERSTATE *state, SHPObject *obj, char **geometry)
{

	LWGEOM **lwmultilinestrings;
	LWGEOM *lwgeom = NULL;
	POINT4D point4d;
	int dims = 0;
	int u, v, start_vertex, end_vertex;
	char *mem;
	size_t mem_length;

	FLAGS_SET_Z(dims, state->has_z);
	FLAGS_SET_M(dims, state->has_m);

	if (state->config->simple_geometries == 1 && obj->nParts != 1)
	{
		snprintf(state->message,
			 SHPLOADERMSGLEN,
			 _("Line has %d parts. The -S switch requires exactly one."),
			 obj->nParts);

		return SHPLOADERERR;
	}

	/* Allocate memory for our array of LWLINEs and our dynptarrays */
	lwmultilinestrings = malloc(sizeof(LWPOINT *) * obj->nParts);
	if (!lwmultilinestrings)
	{
		snprintf(state->message, SHPLOADERMSGLEN, "unable to allocate memory for linestring geometry");
		return SHPLOADERERR;
	}

	/* We need an array of pointers to each of our sub-geometries */
	for (u = 0; u < obj->nParts; u++)
	{
		/* Create a ptarray containing the line points */
		POINTARRAY *pa = ptarray_construct_empty(state->has_z, state->has_m, obj->nParts);

		/* Set the start/end vertices depending upon whether this is
		a MULTILINESTRING or not */
		if (u == obj->nParts - 1)
			end_vertex = obj->nVertices;
		else
			end_vertex = obj->panPartStart[u + 1];

		start_vertex = obj->panPartStart[u];

		for (v = start_vertex; v < end_vertex; v++)
		{
			/* Generate the point */
			point4d.x = obj->padfX[v];
			point4d.y = obj->padfY[v];

			if (state->has_z)
				point4d.z = obj->padfZ[v];
			if (state->has_m)
				point4d.m = obj->padfM[v];

			ptarray_append_point(pa, &point4d, LW_FALSE);
		}

		/* Generate the LWLINE */
		lwmultilinestrings[u] = lwline_as_lwgeom(lwline_construct(state->from_srid, NULL, pa));
	}

	/* If using MULTILINESTRINGs then generate the serialized collection, otherwise just a single LINESTRING */
	if (state->config->simple_geometries == 0)
	{
		lwgeom = lwcollection_as_lwgeom(
		    lwcollection_construct(MULTILINETYPE, state->from_srid, NULL, obj->nParts, lwmultilinestrings));
	}
	else
	{
		lwgeom = lwmultilinestrings[0];
		lwfree(lwmultilinestrings);
	}

	if (!state->config->use_wkt)
		mem = lwgeom_to_hexwkb_buffer(lwgeom, WKB_EXTENDED);
	else
		mem = lwgeom_to_wkt(lwgeom, WKT_EXTENDED, WKT_PRECISION, &mem_length);

	if (!mem)
	{
		snprintf(state->message, SHPLOADERMSGLEN, "unable to write geometry");
		return SHPLOADERERR;
	}

	/* Free all of the allocated items */
	lwgeom_free(lwgeom);

	/* Return the string - everything ok */
	*geometry = mem;

	return SHPLOADEROK;
}

/**
 * @brief PIP(): crossing number test for a point in a polygon
 *      input:   P = a point,
 *               V[] = vertex points of a polygon V[n+1] with V[n]=V[0]
 * @return   0 = outside, 1 = inside
 */
int
PIP(Point P, Point *V, int n)
{
	int cn = 0; /* the crossing number counter */
	int i;

	/* loop through all edges of the polygon */
	for (i = 0; i < n - 1; i++) /* edge from V[i] to V[i+1] */
	{
		if (((V[i].y <= P.y) && (V[i + 1].y > P.y))     /* an upward crossing */
		    || ((V[i].y > P.y) && (V[i + 1].y <= P.y))) /* a downward crossing */
		{
			double vt = (float)(P.y - V[i].y) / (V[i + 1].y - V[i].y);
			if (P.x < V[i].x + vt * (V[i + 1].x - V[i].x)) /* P.x < intersect */
				++cn;                                  /* a valid crossing of y=P.y right of P.x */
		}
	}

	return (cn & 1); /* 0 if even (out), and 1 if odd (in) */
}

static void
ShpLoaderFreeFieldMetadata(SHPLOADERSTATE *state)
{
	for (int j = 0; j < state->num_fields; j++)
	{
		if (state->field_names)
			free(state->field_names[j]);
		if (state->pgfieldtypes)
			free(state->pgfieldtypes[j]);
	}

	free(state->field_names);
	state->field_names = NULL;
	free(state->types);
	state->types = NULL;
	free(state->widths);
	state->widths = NULL;
	free(state->precisions);
	state->precisions = NULL;
	free(state->pgfieldtypes);
	state->pgfieldtypes = NULL;
	free(state->col_names);
	state->col_names = NULL;
	state->num_fields = 0;
}

static int
ShpLoaderOpenShapeFieldAllocFailure(SHPLOADERSTATE *state)
{
	ShpLoaderFreeFieldMetadata(state);
	snprintf(state->message, SHPLOADERMSGLEN, "unable to allocate memory for field information");
	return SHPLOADERERR;
}

int
FindPolygons(SHPObject *obj, Ring ***Out)
{
	Ring **Outer;      /* Pointers to Outer rings */
	int out_index = 0; /* Count of Outer rings */
	Ring **Inner;      /* Pointers to Inner rings */
	int in_index = 0;  /* Count of Inner rings */
	int pi;            /* part index */

#if POSTGIS_DEBUG_LEVEL > 0
	static int call = -1;
	call++;
#endif

	LWDEBUGF(4, "FindPolygons[%d]: allocated space for %d rings\n", call, obj->nParts);

	/* Allocate initial memory */
	Outer = (Ring **)malloc(sizeof(Ring *) * obj->nParts);
	Inner = (Ring **)malloc(sizeof(Ring *) * obj->nParts);
	if (!Outer || !Inner)
	{
		free(Outer);
		free(Inner);
		return -1;
	}

	/* Iterate over rings dividing in Outers and Inners */
	for (pi = 0; pi < obj->nParts; pi++)
	{
		int vi; /* vertex index */
		int vs; /* start index */
		int ve; /* end index */
		int nv; /* number of vertex */
		double area = 0.0;
		Ring *ring;

		/* Set start and end vertices */
		if (pi == obj->nParts - 1)
			ve = obj->nVertices;
		else
			ve = obj->panPartStart[pi + 1];

		vs = obj->panPartStart[pi];

		/* Compute number of vertices */
		nv = ve - vs;
		if (nv <= 0 || (size_t)nv > SIZE_MAX / sizeof(*ring->list))
		{
			for (pi = 0; pi < out_index; pi++)
			{
				free(Outer[pi]->list);
				free(Outer[pi]);
			}
			for (pi = 0; pi < in_index; pi++)
			{
				free(Inner[pi]->list);
				free(Inner[pi]);
			}
			free(Outer);
			free(Inner);
			return -1;
		}
		size_t ring_list_size = sizeof(*ring->list) * (size_t)nv;

		/* Allocate memory for a ring */
		ring = (Ring *)malloc(sizeof(Ring));
		if (!ring)
		{
			/* Free rings allocated so far (stored in Outer/Inner) */
			for (pi = 0; pi < out_index; pi++)
			{
				free(Outer[pi]->list);
				free(Outer[pi]);
			}
			for (pi = 0; pi < in_index; pi++)
			{
				free(Inner[pi]->list);
				free(Inner[pi]);
			}
			free(Outer);
			free(Inner);
			return -1;
		}
		ring->list = (Point *)malloc(ring_list_size);
		if (!ring->list)
		{
			free(ring);
			/* Free rings allocated so far (stored in Outer/Inner) */
			for (pi = 0; pi < out_index; pi++)
			{
				free(Outer[pi]->list);
				free(Outer[pi]);
			}
			for (pi = 0; pi < in_index; pi++)
			{
				free(Inner[pi]->list);
				free(Inner[pi]);
			}
			free(Outer);
			free(Inner);
			return -1;
		}
		ring->n = nv;
		ring->next = NULL;
		ring->linked = 0;

		/* Iterate over ring vertices */
		for (vi = vs; vi < ve; vi++)
		{
			int vn = vi + 1; /* next vertex for area */
			if (vn == ve)
				vn = vs;

			ring->list[vi - vs].x = obj->padfX[vi];
			ring->list[vi - vs].y = obj->padfY[vi];
			ring->list[vi - vs].z = obj->padfZ[vi];
			ring->list[vi - vs].m = obj->padfM[vi];

			area += (obj->padfX[vi] * obj->padfY[vn]) - (obj->padfY[vi] * obj->padfX[vn]);
		}

		/* Close the ring with first vertex  */
		/*ring->list[vi].x = obj->padfX[vs]; */
		/*ring->list[vi].y = obj->padfY[vs]; */
		/*ring->list[vi].z = obj->padfZ[vs]; */
		/*ring->list[vi].m = obj->padfM[vs]; */

		/* Clockwise (or single-part). It's an Outer Ring ! */
		if (area < 0.0 || obj->nParts == 1)
		{
			Outer[out_index] = ring;
			out_index++;
		}
		else
		{
			/* Counterclockwise. It's an Inner Ring ! */
			Inner[in_index] = ring;
			in_index++;
		}
	}

	LWDEBUGF(4, "FindPolygons[%d]: found %d Outer, %d Inners\n", call, out_index, in_index);

	/* Put the inner rings into the list of the outer rings */
	/* of which they are within */
	for (pi = 0; pi < in_index; pi++)
	{
		Ring *inner = Inner[pi], *outer = NULL;

		/*
		 * If we assume that the case of the "big polygon w/o hole
		 * containing little polygon w/ hold" is ordered so that the
		 * big polygon comes first, then checking the list in reverse
		 * will assign the little polygon's hole to the little polygon
		 * w/o a lot of extra fancy containment logic here
		 */
		for (int i = out_index - 1; i >= 0; i--)
		{
			Ring *candidate = Outer[i];

			if (PIP(inner->list[0], candidate->list, candidate->n) ||
			    (inner->n > 1 && PIP(inner->list[1], candidate->list, candidate->n)))
			{
				outer = candidate;
				break;
			}
		}

		if (outer)
		{
			outer->linked++;
			while (outer->next)
				outer = outer->next;

			outer->next = inner;
		}
		else
		{
			/* The ring wasn't within any outer rings, */
			/* assume it is a new outer ring. */
			LWDEBUGF(4, "FindPolygons[%d]: hole %d is orphan\n", call, pi);

			Outer[out_index] = inner;
			out_index++;
		}
	}

	*Out = Outer;
	/*
	 * Only free the containing Inner array, not the ring elements, because
	 * the rings are now owned by the linked lists in the Outer array elements.
	 */
	free(Inner);

	return out_index;
}

void
ReleasePolygons(Ring **polys, int npolys)
{
	int pi;

	/* Release all memory */
	for (pi = 0; pi < npolys; pi++)
	{
		Ring *Poly, *temp;
		Poly = polys[pi];
		while (Poly != NULL)
		{
			temp = Poly;
			Poly = Poly->next;
			free(temp->list);
			free(temp);
		}
	}

	free(polys);
}

/**
 * @brief Generate an allocated geometry string for shapefile object obj using the state parameters
 *
 * This function basically deals with the polygon case. It sorts the polys in order of outer,
 * inner,inner, so that inners always come after outers they are within.
 *
 */
int
GeneratePolygonGeometry(SHPLOADERSTATE *state, SHPObject *obj, char **geometry)
{
	Ring **Outer;
	int polygon_total, ring_total;
	int pi, vi; /* part index and vertex index */

	LWGEOM **lwpolygons;
	LWGEOM *lwgeom;

	POINT4D point4d;

	int dims = 0;

	char *mem;
	size_t mem_length;

	FLAGS_SET_Z(dims, state->has_z);
	FLAGS_SET_M(dims, state->has_m);

	polygon_total = FindPolygons(obj, &Outer);

	if (polygon_total < 0)
	{
		snprintf(state->message, SHPLOADERMSGLEN, "unable to allocate memory for polygon rings");
		return SHPLOADERERR;
	}

	if (state->config->simple_geometries == 1 &&
	    polygon_total != 1) /* We write Non-MULTI geometries, but have several parts: */
	{
		snprintf(state->message,
			 SHPLOADERMSGLEN,
			 _("We have a Multipolygon with %d parts, can't use -S switch!"),
			 polygon_total);

		return SHPLOADERERR;
	}

	/* Allocate memory for our array of LWPOLYs */
	lwpolygons = malloc(sizeof(LWPOLY *) * polygon_total);
	if (!lwpolygons)
	{
		ReleasePolygons(Outer, polygon_total);
		snprintf(state->message, SHPLOADERMSGLEN, "unable to allocate memory for polygon geometry");
		return SHPLOADERERR;
	}

	/* Cycle through each individual polygon */
	for (pi = 0; pi < polygon_total; pi++)
	{
		LWPOLY *lwpoly = lwpoly_construct_empty(state->from_srid, state->has_z, state->has_m);

		Ring *polyring;
		int ring_index = 0;

		/* Firstly count through the total number of rings in this polygon */
		ring_total = 0;
		polyring = Outer[pi];
		while (polyring)
		{
			ring_total = ring_total + 1;
			polyring = polyring->next;
		}

		/* Cycle through each ring within the polygon, starting with the outer */
		polyring = Outer[pi];

		while (polyring)
		{
			/* Create a POINTARRAY containing the points making up the ring */
			POINTARRAY *pa = ptarray_construct_empty(state->has_z, state->has_m, polyring->n);

			for (vi = 0; vi < polyring->n; vi++)
			{
				/* Build up a point array of all the points in this ring */
				point4d.x = polyring->list[vi].x;
				point4d.y = polyring->list[vi].y;

				if (state->has_z)
					point4d.z = polyring->list[vi].z;
				if (state->has_m)
					point4d.m = polyring->list[vi].m;

				ptarray_append_point(pa, &point4d, LW_TRUE);
			}

			/* Copy the POINTARRAY pointer so we can use the LWPOLY constructor */
			lwpoly_add_ring(lwpoly, pa);

			polyring = polyring->next;
			ring_index = ring_index + 1;
		}

		/* Generate the LWGEOM */
		lwpolygons[pi] = lwpoly_as_lwgeom(lwpoly);
	}

	/* If using MULTIPOLYGONS then generate the serialized collection, otherwise just a single POLYGON */
	if (state->config->simple_geometries == 0)
	{
		lwgeom = lwcollection_as_lwgeom(
		    lwcollection_construct(MULTIPOLYGONTYPE, state->from_srid, NULL, polygon_total, lwpolygons));
	}
	else
	{
		lwgeom = lwpolygons[0];
		lwfree(lwpolygons);
	}

	if (!state->config->use_wkt)
		mem = lwgeom_to_hexwkb_buffer(lwgeom, WKB_EXTENDED);
	else
		mem = lwgeom_to_wkt(lwgeom, WKT_EXTENDED, WKT_PRECISION, &mem_length);

	if (!mem)
	{
		/* Free the linked list of rings */
		ReleasePolygons(Outer, polygon_total);

		snprintf(state->message, SHPLOADERMSGLEN, "unable to write geometry");
		return SHPLOADERERR;
	}

	/* Free all of the allocated items */
	lwgeom_free(lwgeom);

	/* Free the linked list of rings */
	ReleasePolygons(Outer, polygon_total);

	/* Return the string - everything ok */
	*geometry = mem;

	return SHPLOADEROK;
}

/*
 * External functions (defined in shp2pgsql-core.h)
 */

static const char *
ShpLoaderFIDColumn(const SHPLOADERSTATE *state)
{
	return state->config->fid_col ? state->config->fid_col : FID_DEFAULT;
}

static int
ShpLoaderNameMatchesAny(const char *name, const char *const *names, size_t num_names, int case_sensitive)
{
	size_t i;

	for (i = 0; i < num_names; i++)
	{
		if (case_sensitive ? !strcmp(name, names[i]) : !strcasecmp(name, names[i]))
			return LW_TRUE;
	}

	return LW_FALSE;
}

static int
ShpLoaderFIDColumnIsSystemColumn(const char *name)
{
	static const char *const names[] = {"tableoid", "cmin", "cmax", "xmin", "xmax", "oid", "ctid"};

	return ShpLoaderNameMatchesAny(name, names, sizeof(names) / sizeof(names[0]), LW_FALSE);
}

static int
ShpLoaderFIDColumnIsValid(const char *name)
{
	size_t i;

	if (!name || !name[0] || ShpLoaderFIDColumnIsSystemColumn(name))
		return LW_FALSE;

	if (!isalpha((unsigned char)name[0]) && name[0] != '_')
		return LW_FALSE;

	for (i = 1; name[i]; i++)
	{
		if (!isalnum((unsigned char)name[i]) && name[i] != '_')
			return LW_FALSE;
	}

	return LW_TRUE;
}

static int
ShpLoaderValidateFIDColumn(SHPLOADERSTATE *state)
{
	const char *fid_col = ShpLoaderFIDColumn(state);

	if (ShpLoaderFIDColumnIsValid(fid_col))
		return SHPLOADEROK;

	snprintf(state->message, SHPLOADERMSGLEN, _("Invalid feature id column name \"%s\""), fid_col ? fid_col : "");
	return SHPLOADERERR;
}

static int
ShpLoaderFieldNameNeedsEscape(const SHPLOADERSTATE *state, const char *name)
{
	static const char *const reserved_names[] = {
	    FID_DEFAULT, "tableoid", "cmin", "cmax", "xmin", "xmax", "primary", "oid", "ctid"};
	const char *fid_col = ShpLoaderFIDColumn(state);

	return name[0] == '_' || !strcmp(name, fid_col) ||
	       ShpLoaderNameMatchesAny(
		   name, reserved_names, sizeof(reserved_names) / sizeof(reserved_names[0]), LW_TRUE);
}

static void
pgtype_typmod_name(const SHPLOADERSTATE *state, char *buf, size_t len)
{
	const char *suffix = "";
	size_t base_len = strlen(state->pgtype);

	if (state->pgdims == 4 && state->has_z && state->has_m)
		suffix = "ZM";
	else if (state->pgdims == 3 && state->has_z)
		suffix = "Z";
	else if (state->pgdims == 3 && state->has_m)
		suffix = "M";

	if (base_len > 0 && state->pgtype[base_len - 1] == 'M')
		base_len--;

	snprintf(buf, len, "%.*s%s", (int)base_len, state->pgtype, suffix);
}

static void
append_qualified_table(stringbuffer_t *sb, const char *schema, const char *table)
{
	if (schema)
		stringbuffer_aprintf(sb, "\"%s\".", schema);
	stringbuffer_aprintf(sb, "\"%s\"", table);
}

static void
append_sql_literal(stringbuffer_t *sb, const char *str)
{
	const char *ptr = str;

	stringbuffer_append(sb, "'");
	while (*ptr)
	{
		if (*ptr == '\'')
			stringbuffer_append(sb, "''");
		else
			stringbuffer_append_len(sb, ptr, 1);
		ptr++;
	}
	stringbuffer_append(sb, "'");
}

static void
append_quoted_identifier_component(stringbuffer_t *sb, const char *identifier)
{
	const char *ptr = identifier;
	stringbuffer_append(sb, "\"");
	while (*ptr)
	{
		if (*ptr == '"')
			stringbuffer_append(sb, "\"\"");
		else
			stringbuffer_append_len(sb, ptr, 1);
		ptr++;
	}
	stringbuffer_append(sb, "\"");
}

static void
append_table_identifier_literal(stringbuffer_t *sb, SHPLOADERSTATE *state)
{
	stringbuffer_t *identifier = stringbuffer_create();
	if (state->config->schema)
	{
		append_quoted_identifier_component(identifier, state->config->schema);
		stringbuffer_append(identifier, ".");
	}
	append_quoted_identifier_component(identifier, state->config->table);
	append_sql_literal(sb, stringbuffer_getstring(identifier));
	stringbuffer_destroy(identifier);
}

static void
append_table_regclass(stringbuffer_t *sb, SHPLOADERSTATE *state)
{
	append_table_identifier_literal(sb, state);
	stringbuffer_aprintf(sb, "::regclass");
}

static void
append_topology_layer_id(stringbuffer_t *sb)
{ stringbuffer_append(sb, "current_setting('shp2pgsql.topogeometry_layer_id')::integer"); }

static void
append_do_block(stringbuffer_t *sb, stringbuffer_t *body)
{
	stringbuffer_append(sb, "DO ");
	append_sql_literal(sb, stringbuffer_getstring(body));
	stringbuffer_append(sb, ";\n");
}

static void
append_add_topogeometry_column_call(stringbuffer_t *sb, SHPLOADERSTATE *state)
{
	stringbuffer_aprintf(sb, "topology.AddTopoGeometryColumn(");
	append_sql_literal(sb, state->config->topology);
	stringbuffer_aprintf(sb, ", ");
	append_table_regclass(sb, state);
	stringbuffer_aprintf(sb, ", ");
	append_sql_literal(sb, state->geo_col);
	stringbuffer_aprintf(sb, ", NULL, ");
	append_sql_literal(sb, state->pgtype);
	stringbuffer_aprintf(sb, ")");
}

static void
append_validate_topology_layer(stringbuffer_t *sb, SHPLOADERSTATE *state)
{
	stringbuffer_t *do_body = stringbuffer_create();
	if (!do_body)
		return;

	stringbuffer_aprintf(do_body,
			     "DECLARE\n"
			     "  toponame name := ");
	append_sql_literal(do_body, state->config->topology);
	stringbuffer_aprintf(do_body,
			     ";\n"
			     "  tab regclass := ");
	append_table_regclass(do_body, state);
	stringbuffer_aprintf(do_body,
			     ";\n"
			     "  col name := ");
	append_sql_literal(do_body, state->geo_col);
	stringbuffer_aprintf(do_body,
			     ";\n"
			     "  lyr topology.layer;\n"
			     "  topoid integer;\n"
			     "BEGIN\n"
			     "  PERFORM set_config('shp2pgsql.topogeometry_layer_id', '', false);\n"
			     "  topoid := topology.GetTopologyID(toponame::varchar);\n"
			     "  lyr := topology.FindLayer(tab, col);\n"
			     "  IF lyr IS NULL THEN\n"
			     "    RAISE EXCEPTION ");
	append_sql_literal(do_body, "TopoGeometry column %.% is not registered in topology.layer");
	stringbuffer_aprintf(do_body,
			     ", tab::text, col;\n"
			     "  END IF;\n"
			     "  IF lyr.topology_id != topoid THEN\n"
			     "    RAISE EXCEPTION ");
	append_sql_literal(do_body, "TopoGeometry column %.% belongs to topology id %, not topology \"%\"");
	stringbuffer_aprintf(do_body,
			     ", tab::text, col, lyr.topology_id, toponame;\n"
			     "  END IF;\n"
			     "  PERFORM set_config('shp2pgsql.topogeometry_layer_id', lyr.layer_id::text, false);\n"
			     "END");
	append_do_block(sb, do_body);
	stringbuffer_destroy(do_body);
}

static void
append_drop_topogeometry_column(stringbuffer_t *sb, SHPLOADERSTATE *state)
{
	stringbuffer_t *do_body = stringbuffer_create();
	if (!do_body)
		return;

	stringbuffer_aprintf(do_body,
			     "DECLARE\n"
			     "  lyr record;\n"
			     "  target_table regclass := to_regclass(");
	append_table_identifier_literal(do_body, state);
	stringbuffer_aprintf(do_body,
			     ");\n"
			     "  target_schema name;\n"
			     "  target_name name;\n"
			     "BEGIN\n"
			     "  IF target_table IS NULL THEN\n"
			     "    RETURN;\n"
			     "  END IF;\n"
			     "  SELECT n.nspname, c.relname INTO target_schema, target_name\n"
			     "    FROM pg_class c JOIN pg_namespace n ON n.oid = c.relnamespace\n"
			     "    WHERE c.oid = target_table;\n"
			     "  FOR lyr IN SELECT feature_column FROM topology.layer\n"
			     "    WHERE schema_name = target_schema AND table_name = target_name"
			     " LOOP\n"
			     "    PERFORM topology.DropTopoGeometryColumn(");
	stringbuffer_aprintf(do_body,
			     "target_schema::varchar, target_name::varchar, lyr.feature_column);\n"
			     "  END LOOP;\n"
			     "END");
	append_do_block(sb, do_body);
	stringbuffer_destroy(do_body);
}

static void
append_primary_key_ddl(const SHPLOADERSTATE *state, stringbuffer_t *sb)
{
	const char *fid_col = ShpLoaderFIDColumn(state);

	stringbuffer_aprintf(sb, "ALTER TABLE ");
	append_qualified_table(sb, state->config->schema, state->config->table);
	stringbuffer_aprintf(sb, " ADD PRIMARY KEY (\"%s\");\n", fid_col);

	if (state->config->idxtablespace != NULL)
	{
		stringbuffer_aprintf(sb, "ALTER INDEX ");
		if (state->config->schema)
			stringbuffer_aprintf(sb, "\"%s\".", state->config->schema);
		stringbuffer_aprintf(
		    sb, "\"%s_pkey\" SET TABLESPACE \"%s\";\n", state->config->table, state->config->idxtablespace);
	}
}

static int
plan_has_transactional_work(const LoaderPlan *plan)
{
	return plan->create_table != LOADER_CREATE_NONE || plan->load_data || plan->create_index != LOADER_CREATE_NONE;
}

/* Default configuration settings */
void
set_loader_config_defaults(SHPLOADERCONFIG *config)
{
	config->opt = 'c';
	config->table = NULL;
	config->schema = NULL;
	config->geo_col = NULL;
	config->fid_col = NULL;
	config->shp_file = NULL;
	config->dump_format = 0;
	config->simple_geometries = 0;
	config->geography = 0;
	config->topology = NULL;
	config->quoteidentifiers = 0;
	config->forceint4 = 0;
	config->createindex = LOADER_CREATE_NONE;
	config->unlogged = 0;
	memset(&config->actions, 0, sizeof(config->actions));
	config->actions.mode = 'c';
	config->actions.create_table = LOADER_CREATE_ALWAYS;
	config->actions.load_data = 1;
	memset(&config->plan, 0, sizeof(config->plan));
	config->analyze = 1;
	config->readshape = 1;
	config->force_output = FORCE_OUTPUT_DISABLE;
	config->encoding = strdup(ENCODING_DEFAULT);
	config->null_policy = POLICY_NULL_INSERT;
	config->sr_id = SRID_UNKNOWN;
	config->shp_sr_id = SRID_UNKNOWN;
	config->use_wkt = 0;
	config->tablespace = NULL;
	config->idxtablespace = NULL;
	config->usetransaction = 1;
	config->column_map_filename = NULL;
}

static void
set_loader_config_actions(SHPLOADERCONFIG *config)
{
	LoaderActionOptions *actions = &config->actions;

	memset(&config->plan, 0, sizeof(config->plan));
	config->plan.transaction = config->usetransaction ? LOADER_TRANSACTION_ON : LOADER_TRANSACTION_OFF;

	switch (actions->mode)
	{
	case 'd':
		config->plan.drop_table = 1;
		config->plan.create_table = LOADER_CREATE_ALWAYS;
		config->plan.load_data = 1;
		break;
	case 'a':
		config->plan.load_data = 1;
		break;
	case 'p':
		config->plan.create_table = LOADER_CREATE_ALWAYS;
		break;
	case 'c':
	default:
		config->plan.create_table = LOADER_CREATE_ALWAYS;
		config->plan.load_data = 1;
		break;
	}

	if (actions->drop_table)
		config->plan.drop_table = 1;
	if (actions->create_table_set)
		config->plan.create_table = actions->create_table;
	if (actions->load_data_set)
		config->plan.load_data = actions->load_data;

	config->plan.create_index = config->createindex;
	if (actions->create_index_set)
		config->plan.create_index = actions->create_index;

	if (actions->if_not_exists)
	{
		if (config->plan.create_table == LOADER_CREATE_ALWAYS)
			config->plan.create_table = LOADER_CREATE_IF_NOT_EXISTS;
		if (config->plan.create_index == LOADER_CREATE_ALWAYS)
			config->plan.create_index = LOADER_CREATE_IF_NOT_EXISTS;
	}

	if (actions->analyze)
		config->plan.analyze = 1;
	else if (config->analyze && (config->plan.create_table != LOADER_CREATE_NONE || config->plan.load_data ||
				     config->plan.create_index != LOADER_CREATE_NONE))
	{
		config->plan.analyze = 1;
	}
}

/* Create a new shapefile state object */
SHPLOADERSTATE *
ShpLoaderCreate(SHPLOADERCONFIG *config)
{
	SHPLOADERSTATE *state;

	set_loader_config_actions(config);

	/* Create a new state object and assign the config to it */
	state = malloc(sizeof(SHPLOADERSTATE));
	if (!state)
		return NULL;
	state->config = config;

	/* Set any state defaults */
	state->hSHPHandle = NULL;
	state->hDBFHandle = NULL;
	state->has_z = 0;
	state->has_m = 0;
	state->types = NULL;
	state->widths = NULL;
	state->precisions = NULL;
	state->col_names = NULL;
	state->field_names = NULL;
	state->num_fields = 0;
	state->pgfieldtypes = NULL;

	state->from_srid = config->shp_sr_id;
	state->to_srid = config->sr_id;

	/* If only one has a valid SRID, use it for both. */
	if (state->to_srid == SRID_UNKNOWN)
	{
		if (config->geography)
		{
			state->to_srid = 4326;
		}
		else
		{
			state->to_srid = state->from_srid;
		}
	}

	if (state->from_srid == SRID_UNKNOWN)
	{
		state->from_srid = state->to_srid;
	}

	/* If the geo col name is not set, use one of the defaults. */
	state->geo_col = config->geo_col;

	if (!state->geo_col)
	{
		if (config->topology)
			state->geo_col = TOPOGEOMETRY_DEFAULT;
		else
			state->geo_col = config->geography ? GEOGRAPHY_DEFAULT : GEOMETRY_DEFAULT;
	}

	colmap_init(&state->column_map);

	return state;
}

/* Open the shapefile and extract the relevant field information */
int
ShpLoaderOpenShape(SHPLOADERSTATE *state)
{
	SHPObject *obj = NULL;
	int ret = SHPLOADEROK;
	char name[MAXFIELDNAMELEN];
	char quoted[QUOTED_FIELD_NAME_SIZE];
	DBFFieldType type = FTInvalid;
	char *utf8str;

	if (ShpLoaderValidateFIDColumn(state) != SHPLOADEROK)
		return SHPLOADERERR;

	if (state->config->topology && (!state->geo_col || state->geo_col[0] == '\0'))
	{
		snprintf(state->message,
			 SHPLOADERMSGLEN,
			 _("Topology loading requires a non-empty TopoGeometry column name."));
		return SHPLOADERERR;
	}

	if (shp_loader_is_zip_archive(state->config->shp_file))
	{
#ifdef HAVE_SHP2PGSQL_ZIP
		if (open_zip_layer(state) != SHPLOADEROK)
			return SHPLOADERERR;
#else
		snprintf(state->message,
			 SHPLOADERMSGLEN,
			 _("%s: shp2pgsql does not read .zip archives; unpack the .shp, .shx, and .dbf files first."),
			 state->config->shp_file);
		return SHPLOADERERR;
#endif
	}
	else
	{
		if (state->config->readshape == 1)
		{
			state->hSHPHandle = SHPOpen(state->config->shp_file, "rb");

			if (!state->hSHPHandle)
			{
				if (state->config->topology)
				{
					snprintf(
					    state->message,
					    SHPLOADERMSGLEN,
					    _("%s: topology loading requires readable shape (.shp) and index files (.shx)."),
					    state->config->shp_file);
					return SHPLOADERERR;
				}

				snprintf(
				    state->message,
				    SHPLOADERMSGLEN,
				    _("%s: shape (.shp) or index files (.shx) can not be opened, will just import attribute data."),
				    state->config->shp_file);
				state->config->readshape = 0;

				ret = SHPLOADERWARN;
			}
		}

		/* Open the DBF (attributes) file */
		state->hDBFHandle = DBFOpen(state->config->shp_file, "rb");
	}
	if ((state->hSHPHandle == NULL && state->config->readshape == 1) || state->hDBFHandle == NULL)
	{
		snprintf(state->message,
			 SHPLOADERMSGLEN,
			 _("%s: dbf file (.dbf) can not be opened."),
			 state->config->shp_file);

		return SHPLOADERERR;
	}

	/* Open the column map if one was specified */
	if (state->config->column_map_filename)
	{
		ret = colmap_read(
		    state->config->column_map_filename, &state->column_map, state->message, SHPLOADERMSGLEN);
		if (!ret)
			return SHPLOADERERR;
	}

	/* User hasn't altered the default encoding preference... */
	if (strcmp(state->config->encoding, ENCODING_DEFAULT) == 0)
	{
		/* But the file has a code page entry... */
		if (state->hDBFHandle->pszCodePage)
		{
			/* And we figured out what iconv encoding it maps to, so use it! */
			char *newencoding = NULL;
			if ((newencoding = codepage2encoding(state->hDBFHandle->pszCodePage)))
			{
				lwfree(state->config->encoding);
				state->config->encoding = newencoding;
			}
		}
	}

	/* If reading the whole shapefile (not just attributes)... */
	if (state->config->readshape == 1)
	{
		SHPGetInfo(state->hSHPHandle, &state->num_entities, &state->shpfiletype, NULL, NULL);

		/* If null_policy is set to abort, check for NULLs */
		if (state->config->null_policy == POLICY_NULL_ABORT)
		{
			/* If we abort on null items, scan the entire file for NULLs */
			for (int j = 0; j < state->num_entities; j++)
			{
				obj = SHPReadObject(state->hSHPHandle, j);

				if (!obj)
				{
					snprintf(
					    state->message, SHPLOADERMSGLEN, _("Error reading shape object %d"), j);
					return SHPLOADERERR;
				}

				if (obj->nVertices == 0)
				{
					snprintf(
					    state->message, SHPLOADERMSGLEN, _("Empty geometries found, aborted.)"));
					return SHPLOADERERR;
				}

				SHPDestroyObject(obj);
			}
		}

		/* Check the shapefile type */
		int geomtype = 0;
		switch (state->shpfiletype)
		{
		case SHPT_POINT:
			/* Point */
			state->pgtype = "POINT";
			geomtype = POINTTYPE;
			state->pgdims = 2;
			break;

		case SHPT_ARC:
			/* PolyLine */
			state->pgtype = "MULTILINESTRING";
			geomtype = MULTILINETYPE;
			state->pgdims = 2;
			break;

		case SHPT_POLYGON:
			/* Polygon */
			state->pgtype = "MULTIPOLYGON";
			geomtype = MULTIPOLYGONTYPE;
			state->pgdims = 2;
			break;

		case SHPT_MULTIPOINT:
			/* MultiPoint */
			state->pgtype = "MULTIPOINT";
			geomtype = MULTIPOINTTYPE;
			state->pgdims = 2;
			break;

		case SHPT_POINTM:
			/* PointM */
			geomtype = POINTTYPE;
			state->has_m = 1;
			state->pgtype = "POINTM";
			state->pgdims = 3;
			break;

		case SHPT_ARCM:
			/* PolyLineM */
			geomtype = MULTILINETYPE;
			state->has_m = 1;
			state->pgtype = "MULTILINESTRINGM";
			state->pgdims = 3;
			break;

		case SHPT_POLYGONM:
			/* PolygonM */
			geomtype = MULTIPOLYGONTYPE;
			state->has_m = 1;
			state->pgtype = "MULTIPOLYGONM";
			state->pgdims = 3;
			break;

		case SHPT_MULTIPOINTM:
			/* MultiPointM */
			geomtype = MULTIPOINTTYPE;
			state->has_m = 1;
			state->pgtype = "MULTIPOINTM";
			state->pgdims = 3;
			break;

		case SHPT_POINTZ:
			/* PointZ */
			geomtype = POINTTYPE;
			state->has_m = 1;
			state->has_z = 1;
			state->pgtype = "POINT";
			state->pgdims = 4;
			break;

		case SHPT_ARCZ:
			/* PolyLineZ */
			state->pgtype = "MULTILINESTRING";
			geomtype = MULTILINETYPE;
			state->has_z = 1;
			state->has_m = 1;
			state->pgdims = 4;
			break;

		case SHPT_POLYGONZ:
			/* MultiPolygonZ */
			state->pgtype = "MULTIPOLYGON";
			geomtype = MULTIPOLYGONTYPE;
			state->has_z = 1;
			state->has_m = 1;
			state->pgdims = 4;
			break;

		case SHPT_MULTIPOINTZ:
			/* MultiPointZ */
			state->pgtype = "MULTIPOINT";
			geomtype = MULTIPOINTTYPE;
			state->has_z = 1;
			state->has_m = 1;
			state->pgdims = 4;
			break;

		default:
			state->pgtype = "GEOMETRY";
			geomtype = COLLECTIONTYPE;
			state->has_z = 1;
			state->has_m = 1;
			state->pgdims = 4;

			snprintf(state->message, SHPLOADERMSGLEN, _("Unknown geometry type: %d\n"), state->shpfiletype);
			return SHPLOADERERR;

			break;
		}

		/* Force Z/M-handling if configured to do so */
		switch (state->config->force_output)
		{
		case FORCE_OUTPUT_2D:
			state->has_z = 0;
			state->has_m = 0;
			state->pgdims = 2;
			break;

		case FORCE_OUTPUT_3DZ:
			state->has_z = 1;
			state->has_m = 0;
			state->pgdims = 3;
			break;

		case FORCE_OUTPUT_3DM:
			state->has_z = 0;
			state->has_m = 1;
			state->pgdims = 3;
			break;

		case FORCE_OUTPUT_4D:
			state->has_z = 1;
			state->has_m = 1;
			state->pgdims = 4;
			break;
		default:
			/* Simply use the auto-detected values above */
			break;
		}

		if (state->config->topology)
		{
			if (state->has_m)
			{
				snprintf(
				    state->message,
				    SHPLOADERMSGLEN,
				    _("Topology loading does not support M dimension; use -t 2D or -t 3DZ to drop the measure dimension."));
				return SHPLOADERERR;
			}

			switch (geomtype)
			{
			case POINTTYPE:
				state->pgtype = "POINT";
				break;
			case MULTIPOINTTYPE:
				state->pgtype = "MULTIPOINT";
				break;
			case MULTILINETYPE:
				state->pgtype = "MULTILINE";
				break;
			case MULTIPOLYGONTYPE:
				state->pgtype = "MULTIPOLYGON";
				break;
			default:
				state->pgtype = "GEOMETRY";
				break;
			}
		}

		/* If in simple geometry mode, alter names for CREATE TABLE by skipping MULTI */
		if (state->config->simple_geometries)
		{
			if ((geomtype == MULTIPOLYGONTYPE) || (geomtype == MULTILINETYPE) ||
			    (geomtype == MULTIPOINTTYPE))
			{
				/* Chop off the "MULTI" from the string. */
				state->pgtype += 5;
			}
		}
	}
	else
	{
		/* Otherwise just count the number of records in the DBF */
		state->num_entities = DBFGetRecordCount(state->hDBFHandle);
	}

	/* Get the field information from the DBF */
	state->num_fields = DBFGetFieldCount(state->hDBFHandle);

	state->num_records = DBFGetRecordCount(state->hDBFHandle);

	/* Allocate storage for field information.
	 * field_names and pgfieldtypes hold per-field strings that are freed
	 * individually; use calloc so any slot never assigned stays NULL and
	 * free(NULL) is safe on the allocation-failure cleanup path. */
	state->field_names = calloc(state->num_fields, sizeof(char *));
	state->types = (DBFFieldType *)malloc(state->num_fields * sizeof(int));
	state->widths = malloc(state->num_fields * sizeof(int));
	state->precisions = malloc(state->num_fields * sizeof(int));
	state->pgfieldtypes = calloc(state->num_fields, sizeof(char *));
	/* Each quoted name's terminating byte also allows room for a comma. */
	{
		size_t geo_col_space = 0;
		if (state->config->readshape)
		{
			geo_col_space =
			    state->config->topology ? 2 * strlen(state->geo_col) + 2 : strlen(state->geo_col);
		}
		state->col_names = calloc(state->num_fields * sizeof(quoted) + geo_col_space + 1, sizeof(char));
	}
	int fields_allocated = !state->num_fields || (state->field_names && state->types && state->widths &&
						      state->precisions && state->pgfieldtypes);
	if (!state->col_names || !fields_allocated)
	{
		return ShpLoaderOpenShapeFieldAllocFailure(state);
	}

	/* Generate a string of comma separated column names of the form "col1, col2 ... colN" for the SQL
	   insertion string */

	for (int j = 0; j < state->num_fields; j++)
	{
		int field_precision = 0, field_width = 0;
		type = DBFGetFieldInfo(state->hDBFHandle, j, name, &field_width, &field_precision);

		state->types[j] = type;
		state->widths[j] = field_width;
		state->precisions[j] = field_precision;
		/*		fprintf(stderr, "XXX %s width:%d prec:%d\n", name, field_width, field_precision); */

		if (state->config->encoding)
		{
			char *encoding_msg = _(
			    "Try \"LATIN1\" (Western European), or one of the values described at http://www.gnu.org/software/libiconv/.");

			int rv = utf8(state->config->encoding, name, &utf8str);

			if (rv != UTF8_GOOD_RESULT)
			{
				if (rv == UTF8_BAD_RESULT)
					snprintf(
					    state->message,
					    SHPLOADERMSGLEN,
					    _("Unable to convert field name \"%s\" to UTF-8 (iconv reports \"%s\"). Current encoding is \"%s\". %s"),
					    utf8str,
					    strerror(errno),
					    state->config->encoding,
					    encoding_msg);
				else if (rv == UTF8_NO_RESULT)
					snprintf(
					    state->message,
					    SHPLOADERMSGLEN,
					    _("Unable to convert field name to UTF-8 (iconv reports \"%s\"). Current encoding is \"%s\". %s"),
					    strerror(errno),
					    state->config->encoding,
					    encoding_msg);
				else
					snprintf(
					    state->message, SHPLOADERMSGLEN, _("Unexpected return value from utf8()"));

				if (rv == UTF8_BAD_RESULT)
					free(utf8str);

				return SHPLOADERERR;
			}

			strncpy(name, utf8str, MAXFIELDNAMELEN);
			name[MAXFIELDNAMELEN - 1] = '\0';
			free(utf8str);
		}

		/* If a column map file has been passed in, use this to create the postgresql field name from
		   the dbf column name */
		{
			const char *mapped = colmap_pg_by_dbf(&state->column_map, name);
			if (mapped)
			{
				strncpy(name, mapped, MAXFIELDNAMELEN);
				name[MAXFIELDNAMELEN - 1] = '\0';
			}
		}

		/*
		 * Make field names lowercase unless asked to
		 * keep identifiers case.
		 */
		if (!state->config->quoteidentifiers)
			lw_ascii_strtolower(name);

		/*
		 * Keep generated loader columns and PostgreSQL system columns out of
		 * the DBF attribute namespace.  Always escape source "gid" columns too:
		 * pgsql2shp treats gid as a loader id by default, so preserving the old
		 * "__gid" mapping keeps default round trips lossless even with -f.
		 */
		if (ShpLoaderFieldNameNeedsEscape(state, name))
		{
			char tmp[MAXFIELDNAMELEN] = "__";
			memcpy(tmp + 2, name, MAXFIELDNAMELEN - 2);
			tmp[MAXFIELDNAMELEN - 1] = '\0';
			strncpy(name, tmp, MAXFIELDNAMELEN);
		}

		/* Avoid duplicating field names */
		for (int z = 0; z < j; z++)
		{
			if (strcmp(state->field_names[z], name) == 0)
			{
				char suffix[MAXFIELDNAMELEN];
				snprintf(suffix, sizeof(suffix), "__%i", j);
				const size_t suffix_length = strlen(suffix);
				const size_t prefix_limit = sizeof(name) - suffix_length - 1;
				size_t prefix_length = strlen(name);
				if (prefix_length > prefix_limit)
				{
					prefix_length = prefix_limit;
					/* Drop the whole UTF-8 character if the cut falls inside it. */
					while (prefix_length > 0 && (name[prefix_length] & 0xc0) == 0x80)
						prefix_length--;
				}
				memcpy(name + prefix_length, suffix, suffix_length + 1);
				break;
			}
		}

		state->field_names[j] = strdup(name);
		if (!state->field_names[j])
			return ShpLoaderOpenShapeFieldAllocFailure(state);

		/* Now generate the PostgreSQL type name string and width based upon the shapefile type */
		switch (state->types[j])
		{
		case FTString:
			state->pgfieldtypes[j] = strdup("varchar");
			break;

		case FTDate:
			state->pgfieldtypes[j] = strdup("date");
			break;

		case FTInteger:
			/* Determine exact type based upon field width */
			if (state->config->forceint4 || (state->widths[j] >= 5 && state->widths[j] < 10))
			{
				state->pgfieldtypes[j] = strdup("int4");
			}
			else if (state->widths[j] >= 10 && state->widths[j] < 19)
			{
				state->pgfieldtypes[j] = strdup("int8");
			}
			else if (state->widths[j] < 5)
			{
				state->pgfieldtypes[j] = strdup("int2");
			}
			else
			{
				state->pgfieldtypes[j] = strdup("numeric");
			}
			break;

		case FTDouble:
			/* Determine exact type based upon field width */
			fprintf(stderr,
				"Field %s is an FTDouble with width %d and precision %d\n",
				state->field_names[j],
				state->widths[j],
				state->precisions[j]);
			if (state->widths[j] > 18)
			{
				state->pgfieldtypes[j] = strdup("numeric");
			}
			else
			{
				state->pgfieldtypes[j] = strdup("float8");
			}
			break;

		case FTLogical:
			state->pgfieldtypes[j] = strdup("boolean");
			break;

		default:
			snprintf(state->message, SHPLOADERMSGLEN, _("Invalid type %x in DBF file"), state->types[j]);
			return SHPLOADERERR;
		}

		if (!state->pgfieldtypes[j])
			return ShpLoaderOpenShapeFieldAllocFailure(state);

		quote_identifier_buf(name, quoted);
		strcat(state->col_names, quoted);
		if (state->config->readshape == 1 || j + 1 < state->num_fields)
			strcat(state->col_names, ",");
	}

	/* Append the geometry column if required */
	if (state->config->readshape == 1)
	{
		if (state->config->topology)
		{
			stringbuffer_t *geo_sb = stringbuffer_create();
			append_quoted_identifier_component(geo_sb, state->geo_col);
			strcat(state->col_names, stringbuffer_getstring(geo_sb));
			stringbuffer_destroy(geo_sb);
		}
		else
		{
			strcat(state->col_names, state->geo_col);
		}
	}

	/* Return status */
	return ret;
}

/* Return a pointer to an allocated string containing the header for the specified loader state */
int
ShpLoaderGetSQLHeader(SHPLOADERSTATE *state, char **strheader)
{
	stringbuffer_t *sb;
	char *ret;
	const char *fid_col;
	const int use_transaction = state->config->plan.transaction == LOADER_TRANSACTION_ON &&
				    plan_has_transactional_work(&state->config->plan);

	if (ShpLoaderValidateFIDColumn(state) != SHPLOADEROK)
		return SHPLOADERERR;

	if (state->config->topology && (!state->geo_col || state->geo_col[0] == '\0'))
	{
		snprintf(state->message,
			 SHPLOADERMSGLEN,
			 _("Topology loading requires a non-empty TopoGeometry column name."));
		return SHPLOADERERR;
	}

	fid_col = ShpLoaderFIDColumn(state);

	/* Create the stringbuffer containing the header; we use this API as it's easier
	   for handling string resizing during append */
	sb = stringbuffer_create();
	stringbuffer_clear(sb);

	/* Set the client encoding if required */
	if (state->config->encoding)
	{
		stringbuffer_aprintf(sb, "SET CLIENT_ENCODING TO UTF8;\n");
	}

	/* Use SQL-standard string escaping rather than PostgreSQL standard */
	stringbuffer_aprintf(sb, "SET STANDARD_CONFORMING_STRINGS TO ON;\n");

	/* Drop table if requested */
	if (state->config->plan.drop_table)
	{
		if (state->config->readshape == 1 && state->config->topology)
			append_drop_topogeometry_column(sb, state);

		if (state->config->schema)
		{
			stringbuffer_aprintf(
			    sb, "DROP TABLE IF EXISTS \"%s\".\"%s\";\n", state->config->schema, state->config->table);
		}
		else
		{
			stringbuffer_aprintf(sb, "DROP TABLE IF EXISTS \"%s\";\n", state->config->table);
		}
	}

	/* Start of transaction if we are using one */
	if (use_transaction)
	{
		stringbuffer_aprintf(sb, "BEGIN;\n");
	}

	/* Create the spatial table when requested by the selected actions. */
	if (state->config->plan.create_table != LOADER_CREATE_NONE)
	{
		const int if_not_exists = state->config->plan.create_table == LOADER_CREATE_IF_NOT_EXISTS;

		/*
		 * Create a table for inserting the shapes into with appropriate
		 * columns and types
		 */
		stringbuffer_aprintf(sb,
				     "CREATE %sTABLE %s",
				     state->config->unlogged ? "UNLOGGED " : "",
				     if_not_exists ? "IF NOT EXISTS " : "");
		append_qualified_table(sb, state->config->schema, state->config->table);
		stringbuffer_aprintf(sb, " (\"%s\" serial%s", fid_col, if_not_exists ? " PRIMARY KEY" : "");

		if (if_not_exists && state->config->idxtablespace != NULL)
		{
			stringbuffer_aprintf(sb, " USING INDEX TABLESPACE \"%s\"", state->config->idxtablespace);
		}

		/* Generate the field types based upon the shapefile information */
		for (int j = 0; j < state->num_fields; j++)
		{
			char quoted[QUOTED_FIELD_NAME_SIZE];
			quote_identifier_buf(state->field_names[j], quoted);
			stringbuffer_aprintf(sb, ",\n%s %s", quoted, state->pgfieldtypes[j]);

			/* Some types do have typmods */
			/* Apply width typmod for varchar if there is positive width **/
			if (!strcmp("varchar", state->pgfieldtypes[j]) && state->widths[j] > 0)
				stringbuffer_aprintf(sb, "(%d)", state->widths[j]);

			if (!strcmp("numeric", state->pgfieldtypes[j]))
			{
				/* Doubles we just allow PostgreSQL to auto-detect the size */
				if (state->types[j] != FTDouble)
					stringbuffer_aprintf(sb, "(%d,0)", state->widths[j]);
			}
		}

		/*
		 * geometry_columns is a view in current PostGIS, so typmod column
		 * DDL is equivalent to the default AddGeometryColumn path.
		 */
		if (state->config->readshape == 1 && !state->config->topology)
		{
			const char *coltype = state->config->geography ? "geography" : "geometry";
			char typmod_type[64];
			if (state->config->geography && state->to_srid == SRID_UNKNOWN)
			{
				state->to_srid = 4326;
			}

			pgtype_typmod_name(state, typmod_type, sizeof(typmod_type));
			stringbuffer_aprintf(
			    sb, ",\n\"%s\" %s(%s,%d)", state->geo_col, coltype, typmod_type, state->to_srid);
		}
		stringbuffer_aprintf(sb, ")");

		/* Tablespace is optional. */
		if (state->config->tablespace != NULL)
		{
			stringbuffer_aprintf(sb, " TABLESPACE \"%s\"", state->config->tablespace);
		}
		stringbuffer_aprintf(sb, ";\n");

		if (!if_not_exists)
			append_primary_key_ddl(state, sb);

		if (state->config->readshape == 1 && state->config->topology)
		{
			if (if_not_exists)
			{
				stringbuffer_t *do_body = stringbuffer_create();
				if (!do_body)
				{
					stringbuffer_destroy(sb);
					snprintf(state->message,
						 SHPLOADERMSGLEN,
						 _("Unable to allocate memory for SQL header."));
					return SHPLOADERERR;
				}
				stringbuffer_aprintf(do_body, "BEGIN\n  IF topology.FindLayer(");
				append_table_regclass(do_body, state);
				stringbuffer_aprintf(do_body, ", ");
				append_sql_literal(do_body, state->geo_col);
				stringbuffer_aprintf(do_body, "::name) IS NULL THEN\n    PERFORM ");
				append_add_topogeometry_column_call(do_body, state);
				stringbuffer_aprintf(do_body, ";\n  END IF;\nEND");
				append_do_block(sb, do_body);
				stringbuffer_destroy(do_body);
			}
			else
			{
				stringbuffer_aprintf(sb, "SELECT ");
				append_add_topogeometry_column_call(sb, state);
				stringbuffer_aprintf(sb, ";\n");
			}
		}
	}

	if (state->config->plan.load_data && state->config->readshape == 1 && state->config->topology)
	{
		append_validate_topology_layer(sb, state);
	}

	/**If we are in dump mode and a transform was asked for need to create a temp table to store original data
	 You may ask, why don't we go straight into the main table and then do an alter table alter column afterwards
	 Main reason is so we don't incur the penalty of WAL logging when we change the typmod in final run. **/
	if (state->config->dump_format && state->to_srid != state->from_srid)
	{
		/** create a temp table with same structure as main except for no restriction on geometry type */
		stringbuffer_aprintf(sb, "CREATE TEMP TABLE \"pgis_tmp_%s\" AS SELECT * FROM ", state->config->table);
		/* Schema is optional, include if present. */
		if (state->config->schema)
		{
			stringbuffer_aprintf(sb, "\"%s\".", state->config->schema);
		}
		stringbuffer_aprintf(sb, "\"%s\" WHERE false;\n", state->config->table);
		/**out input data is going to be in different srid from target, so need to remove type constraint **/
		stringbuffer_aprintf(
		    sb,
		    "ALTER TABLE \"pgis_tmp_%s\" ALTER COLUMN \"%s\" TYPE geometry USING ( (\"%s\"::geometry) ); \n",
		    state->config->table,
		    state->geo_col,
		    state->geo_col);
	}

	/* Copy the string buffer into a new string, destroying the string buffer */
	ret = strdup(stringbuffer_getstring(sb));
	stringbuffer_destroy(sb);

	*strheader = ret;

	return SHPLOADEROK;
}

/* Return an allocated string containing the copy statement for this state */
int
ShpLoaderGetSQLCopyStatement(SHPLOADERSTATE *state, char **strheader)
{
	// char *copystr;
	stringbuffer_t *sb;
	char *ret;
	sb = stringbuffer_create();
	stringbuffer_clear(sb);

	/* Allocate the string for the COPY statement */
	if (state->config->dump_format)
	{
		stringbuffer_aprintf(sb, "COPY ");

		if (state->to_srid != state->from_srid)
		{
			/** if we need to transform we copy into temp table instead of main table first */
			stringbuffer_aprintf(
			    sb, " \"pgis_tmp_%s\" (%s) FROM stdin;\n", state->config->table, state->col_names);
		}
		else
		{
			if (state->config->schema)
			{
				stringbuffer_aprintf(sb, " \"%s\".", state->config->schema);
			}

			stringbuffer_aprintf(sb, "\"%s\" (%s) FROM stdin;\n", state->config->table, state->col_names);
		}

		/* Copy the string buffer into a new string, destroying the string buffer */
		ret = strdup(stringbuffer_getstring(sb));
		stringbuffer_destroy(sb);

		*strheader = ret;
		return SHPLOADEROK;
	}
	else
	{
		/* Flag an error as something has gone horribly wrong */
		snprintf(
		    state->message,
		    SHPLOADERMSGLEN,
		    _("Internal error: attempt to generate a COPY statement for data that hasn't been requested in COPY format"));

		return SHPLOADERERR;
	}
}

/* Return a count of the number of entities in this shapefile */
int
ShpLoaderGetRecordCount(SHPLOADERSTATE *state)
{
	return state->num_entities;
}

/* Return an allocated string representation of a specified record item */
int
ShpLoaderGenerateSQLRowStatement(SHPLOADERSTATE *state, int item, char **strrecord)
{
	SHPObject *obj = NULL;
	stringbuffer_t *sb;
	stringbuffer_t *sbwarn;
	char val[MAXVALUELEN];
	char *escval;
	char *geometry = NULL, *ret;
	char *utf8str;
	int res, i;
	int rv;

	/* Clear the stringbuffers */
	sbwarn = stringbuffer_create();
	stringbuffer_clear(sbwarn);
	sb = stringbuffer_create();
	stringbuffer_clear(sb);

	/* Skip deleted records */
	if (state->hDBFHandle && DBFIsRecordDeleted(state->hDBFHandle, item))
	{
		*strrecord = NULL;
		return SHPLOADERRECDELETED;
	}

	/* If we are reading the shapefile, open the specified record */
	if (state->config->readshape == 1)
	{
		obj = SHPReadObject(state->hSHPHandle, item);
		if (!obj)
		{
			snprintf(state->message, SHPLOADERMSGLEN, _("Error reading shape object %d"), item);
			return SHPLOADERERR;
		}

		/* If we are set to skip NULLs, return a NULL record status */
		if (state->config->null_policy == POLICY_NULL_SKIP && obj->nVertices == 0)
		{
			SHPDestroyObject(obj);

			*strrecord = NULL;
			return SHPLOADERRECISNULL;
		}
	}

	/* If not in dump format, generate the INSERT string */
	if (!state->config->dump_format)
	{
		if (state->config->schema)
		{
			stringbuffer_aprintf(sb,
					     "INSERT INTO \"%s\".\"%s\" (%s) VALUES (",
					     state->config->schema,
					     state->config->table,
					     state->col_names);
		}
		else
		{
			stringbuffer_aprintf(
			    sb, "INSERT INTO \"%s\" (%s) VALUES (", state->config->table, state->col_names);
		}
	}

	/* Read all of the attributes from the DBF file for this item */
	for (i = 0; i < DBFGetFieldCount(state->hDBFHandle); i++)
	{
		/* Special case for NULL attributes */
		if (DBFIsAttributeNULL(state->hDBFHandle, item, i))
		{
			if (state->config->dump_format)
				stringbuffer_aprintf(sb, "\\N");
			else
				stringbuffer_aprintf(sb, "NULL");
		}
		else
		{
			/* Attribute NOT NULL */
			switch (state->types[i])
			{
			case FTInteger:
			case FTDouble:
				rv = snprintf(
				    val, MAXVALUELEN, "%s", DBFReadStringAttribute(state->hDBFHandle, item, i));
				if (rv >= MAXVALUELEN || rv == -1)
				{
					stringbuffer_aprintf(sbwarn, "Warning: field %d name truncated\n", i);
					val[MAXVALUELEN - 1] = '\0';
				}

				/* If the value is an empty string, change to 0 */
				if (val[0] == '\0')
				{
					val[0] = '0';
					val[1] = '\0';
				}

				/* If the value ends with just ".", remove the dot */
				if (val[strlen(val) - 1] == '.')
					val[strlen(val) - 1] = '\0';
				break;

			case FTString:
			case FTLogical:
				rv = snprintf(
				    val, MAXVALUELEN, "%s", DBFReadStringAttribute(state->hDBFHandle, item, i));
				if (rv >= MAXVALUELEN || rv == -1)
				{
					stringbuffer_aprintf(sbwarn, "Warning: field %d name truncated\n", i);
					val[MAXVALUELEN - 1] = '\0';
				}
				break;

			case FTDate:
				rv = snprintf(
				    val, MAXVALUELEN, "%s", DBFReadStringAttribute(state->hDBFHandle, item, i));
				if (rv >= MAXVALUELEN || rv == -1)
				{
					stringbuffer_aprintf(sbwarn, "Warning: field %d name truncated\n", i);
					val[MAXVALUELEN - 1] = '\0';
				}
				if (strlen(val) == 0)
				{
					if (state->config->dump_format)
						stringbuffer_aprintf(sb, "\\N");
					else
						stringbuffer_aprintf(sb, "NULL");
					goto done_cell;
				}
				break;

			default:
				snprintf(state->message,
					 SHPLOADERMSGLEN,
					 _("Error: field %d has invalid or unknown field type (%d)"),
					 i,
					 state->types[i]);

				/* clean up and return err */
				SHPDestroyObject(obj);
				stringbuffer_destroy(sbwarn);
				stringbuffer_destroy(sb);
				return SHPLOADERERR;
			}

			if (state->config->encoding)
			{
				char *encoding_msg = _(
				    "Try \"LATIN1\" (Western European), or one of the values described at http://www.postgresql.org/docs/current/static/multibyte.html.");

				rv = utf8(state->config->encoding, val, &utf8str);

				if (rv != UTF8_GOOD_RESULT)
				{
					if (rv == UTF8_BAD_RESULT)
						snprintf(
						    state->message,
						    SHPLOADERMSGLEN,
						    _("Unable to convert data value \"%s\" to UTF-8 (iconv reports \"%s\"). Current encoding is \"%s\". %s"),
						    utf8str,
						    strerror(errno),
						    state->config->encoding,
						    encoding_msg);
					else if (rv == UTF8_NO_RESULT)
						snprintf(
						    state->message,
						    SHPLOADERMSGLEN,
						    _("Unable to convert data value to UTF-8 (iconv reports \"%s\"). Current encoding is \"%s\". %s"),
						    strerror(errno),
						    state->config->encoding,
						    encoding_msg);
					else
						snprintf(state->message,
							 SHPLOADERMSGLEN,
							 _("Unexpected return value from utf8()"));

					if (rv == UTF8_BAD_RESULT)
						free(utf8str);

					/* clean up and return err */
					SHPDestroyObject(obj);
					stringbuffer_destroy(sbwarn);
					stringbuffer_destroy(sb);
					return SHPLOADERERR;
				}
				strncpy(val, utf8str, MAXVALUELEN);
				val[MAXVALUELEN - 1] = '\0';
				free(utf8str);
			}

			/* Escape attribute correctly according to dump format */
			if (state->config->dump_format)
			{
				escval = escape_copy_string(val);
			}
			else
			{
				escval = escape_insert_string(val);
			}

			if (!escval)
			{
				snprintf(state->message,
					 SHPLOADERMSGLEN,
					 "unable to allocate memory for escaped attribute value");
				SHPDestroyObject(obj);
				stringbuffer_destroy(sbwarn);
				stringbuffer_destroy(sb);
				return SHPLOADERERR;
			}

			if (state->config->dump_format)
				stringbuffer_aprintf(sb, "%s", escval);
			else
				stringbuffer_aprintf(sb, "'%s'", escval);

			/* Free the escaped version if required */
			if (val != escval)
				free(escval);
		}

	done_cell:

		/* Only put in delimiter if not last field or a shape will follow */
		if (state->config->readshape == 1 || i < DBFGetFieldCount(state->hDBFHandle) - 1)
		{
			if (state->config->dump_format)
				stringbuffer_aprintf(sb, "\t");
			else
				stringbuffer_aprintf(sb, ",");
		}

		/* End of DBF attribute loop */
	}

	/* Add the shape attribute if we are reading it */
	if (state->config->readshape == 1)
	{
		/* Force the locale to C */
		char *oldlocale = setlocale(LC_NUMERIC, "C");

		/* Handle the case of a NULL shape */
		if (obj->nVertices == 0)
		{
			if (state->config->dump_format)
				stringbuffer_aprintf(sb, "\\N");
			else
				stringbuffer_aprintf(sb, "NULL");
		}
		else
		{
			/* Handle all other shape attributes */
			switch (obj->nSHPType)
			{
			case SHPT_POLYGON:
			case SHPT_POLYGONM:
			case SHPT_POLYGONZ:
				res = GeneratePolygonGeometry(state, obj, &geometry);
				break;

			case SHPT_POINT:
			case SHPT_POINTM:
			case SHPT_POINTZ:
				res = GeneratePointGeometry(state, obj, &geometry, 0);
				break;

			case SHPT_MULTIPOINT:
			case SHPT_MULTIPOINTM:
			case SHPT_MULTIPOINTZ:
				/* Force it to multi unless using -S */
				res = GeneratePointGeometry(
				    state, obj, &geometry, state->config->simple_geometries ? 0 : 1);
				break;

			case SHPT_ARC:
			case SHPT_ARCM:
			case SHPT_ARCZ:
				res = GenerateLineStringGeometry(state, obj, &geometry);
				break;

			default:
				snprintf(state->message,
					 SHPLOADERMSGLEN,
					 _("Shape type is not supported, type id = %d"),
					 obj->nSHPType);
				SHPDestroyObject(obj);
				stringbuffer_destroy(sbwarn);
				stringbuffer_destroy(sb);

				return SHPLOADERERR;
			}
			/* The default returns out of the function, so res will always have been set. */
			if (res != SHPLOADEROK)
			{
				/* Error message has already been set */
				SHPDestroyObject(obj);
				stringbuffer_destroy(sbwarn);
				stringbuffer_destroy(sb);

				return SHPLOADERERR;
			}

			/* Now generate the geometry string according to the current configuration */
			if (!state->config->dump_format)
			{
				if (state->config->topology)
				{
					stringbuffer_aprintf(sb, "topology.toTopoGeom(");
				}
				if (state->to_srid != state->from_srid)
				{
					stringbuffer_aprintf(sb, "ST_Transform(");
				}
				stringbuffer_aprintf(sb, "'");
			}

			stringbuffer_aprintf(sb, "%s", geometry);

			if (!state->config->dump_format)
			{
				stringbuffer_aprintf(sb, "'");

				/* Close the ST_Transform if reprojecting. */
				if (state->to_srid != state->from_srid)
				{
					/* We need to add an explicit cast to geography/geometry to ensure that
					   PostgreSQL doesn't get confused with the ST_Transform() raster
					   function. */
					if (state->config->geography)
						stringbuffer_aprintf(sb, "::geometry, %d)::geography", state->to_srid);
					else
						stringbuffer_aprintf(sb, "::geometry, %d)", state->to_srid);
				}
				else if (state->config->topology)
				{
					stringbuffer_aprintf(sb, "::geometry");
				}

				if (state->config->topology)
				{
					stringbuffer_aprintf(sb, ", ");
					append_sql_literal(sb, state->config->topology);
					stringbuffer_aprintf(sb, ", ");
					append_topology_layer_id(sb);
					stringbuffer_aprintf(sb, ")");
				}
			}

			lwfree(geometry);
		}

		/* Tidy up everything */
		SHPDestroyObject(obj);

		setlocale(LC_NUMERIC, oldlocale);
	}

	/* Close the line correctly for dump/insert format */
	if (!state->config->dump_format)
		stringbuffer_aprintf(sb, ");");

	/* Copy the string buffer into a new string, destroying the string buffer */
	ret = strdup(stringbuffer_getstring(sb));
	stringbuffer_destroy(sb);

	*strrecord = ret;

	/* If any warnings occurred, set the returned message string and warning status */
	if (stringbuffer_getlength(sbwarn) > 0)
	{
		snprintf(state->message, SHPLOADERMSGLEN, "%s", stringbuffer_getstring(sbwarn));
		stringbuffer_destroy(sbwarn);

		return SHPLOADERWARN;
	}
	else
	{
		/* Everything went okay */
		stringbuffer_destroy(sbwarn);

		return SHPLOADEROK;
	}
}

/* Return a pointer to an allocated string containing the header for the specified loader state */
int
ShpLoaderGetSQLFooter(SHPLOADERSTATE *state, char **strfooter)
{
	stringbuffer_t *sb;
	char *ret;
	const int use_transaction = state->config->plan.transaction == LOADER_TRANSACTION_ON &&
				    plan_has_transactional_work(&state->config->plan);

	/* Create the stringbuffer containing the header; we use this API as it's easier
	   for handling string resizing during append */
	sb = stringbuffer_create();
	stringbuffer_clear(sb);

	if (state->config->dump_format && state->to_srid != state->from_srid)
	{
		/** We need to copy from the temp table to the real table, transforming to to_srid **/
		stringbuffer_aprintf(
		    sb, "ALTER TABLE  \"pgis_tmp_%s\" ALTER COLUMN \"%s\" TYPE ", state->config->table, state->geo_col);
		if (state->config->geography)
		{
			stringbuffer_aprintf(sb,
					     "geography USING (ST_Transform(\"%s\", %d)::geography );\n",
					     state->geo_col,
					     state->to_srid);
		}
		else
		{
			stringbuffer_aprintf(sb,
					     "geometry USING (ST_Transform(\"%s\", %d)::geometry );\n",
					     state->geo_col,
					     state->to_srid);
		}
		stringbuffer_aprintf(sb, "INSERT INTO ");
		// /* Schema is optional, include if present. */
		if (state->config->schema)
		{
			stringbuffer_aprintf(sb, "\"%s\".", state->config->schema);
		}
		stringbuffer_aprintf(sb, "\"%s\" (%s) ", state->config->table, state->col_names);
		stringbuffer_aprintf(sb, "SELECT %s FROM \"pgis_tmp_%s\";\n", state->col_names, state->config->table);
	}

	/* Create gist index if specified and not in "prepare" mode */
	if (state->config->readshape && !state->config->topology &&
	    state->config->plan.create_index != LOADER_CREATE_NONE)
	{
		stringbuffer_aprintf(sb, "CREATE INDEX ");
		if (state->config->plan.create_index == LOADER_CREATE_IF_NOT_EXISTS)
		{
			stringbuffer_aprintf(sb, "IF NOT EXISTS \"%s_%s_gist\" ", state->config->table, state->geo_col);
		}
		stringbuffer_aprintf(sb, "ON ");
		/* Schema is optional, include if present. */
		if (state->config->schema)
		{
			stringbuffer_aprintf(sb, "\"%s\".", state->config->schema);
		}
		stringbuffer_aprintf(sb, "\"%s\" USING GIST (\"%s\")", state->config->table, state->geo_col);
		/* Tablespace is also optional. */
		if (state->config->idxtablespace != NULL)
		{
			stringbuffer_aprintf(sb, " TABLESPACE \"%s\"", state->config->idxtablespace);
		}
		stringbuffer_aprintf(sb, ";\n");
	}

	/* End the transaction if there is one. */
	if (use_transaction)
	{
		stringbuffer_aprintf(sb, "COMMIT;\n");
	}

	if (state->config->plan.analyze)
	{
		/* Always ANALYZE the resulting table, for better stats */
		stringbuffer_aprintf(sb, "ANALYZE ");
		if (state->config->schema)
		{
			stringbuffer_aprintf(sb, "\"%s\".", state->config->schema);
		}
		stringbuffer_aprintf(sb, "\"%s\";\n", state->config->table);
	}

	/* Copy the string buffer into a new string, destroying the string buffer */
	ret = strdup(stringbuffer_getstring(sb));
	stringbuffer_destroy(sb);

	*strfooter = ret;

	return SHPLOADEROK;
}

void
ShpLoaderDestroy(SHPLOADERSTATE *state)
{
	/* Destroy a state object created with ShpLoaderOpenShape */
	if (state != NULL)
	{
		if (state->hSHPHandle)
			SHPClose(state->hSHPHandle);
		if (state->hDBFHandle)
			DBFClose(state->hDBFHandle);
		ShpLoaderFreeFieldMetadata(state);

		/* Free any column map fieldnames if specified */
		colmap_clean(&state->column_map);

		/* Free the state itself */
		free(state);
	}
}
