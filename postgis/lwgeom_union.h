#ifndef _LWGEOM_UNION_H
#define _LWGEOM_UNION_H 1

#include "postgres.h"
#include "liblwgeom.h"
#include "lwgeom_pg.h"

typedef struct UnionState
{
	float8 gridSize; /* gridSize argument */
	List *list; /* list of GSERIALIZED* */
	int32 size; /* total size of GSERIAZLIZED values in list in bytes */
} UnionState;

/* Resolve the sole known SRID of the union inputs seen so far. */
static inline int32_t
pgis_union_srid(int32_t srid, int32_t input_srid)
{
	if (srid == SRID_UNKNOWN)
		return input_srid;
	if (input_srid == SRID_UNKNOWN || input_srid == srid)
		return srid;
	return SRID_INVALID;
}

static inline int32_t
pgis_union_add_srid(int32_t srid, const GSERIALIZED *input, const char *funcname)
{
	int32_t input_srid = gserialized_get_srid(input);
	int32_t resolved = pgis_union_srid(srid, input_srid);
	if (resolved == SRID_INVALID)
		lwpgerror("%s: Operation on mixed SRID geometries %s %d != %d",
			  funcname,
			  lwtype_name(gserialized_get_type(input)),
			  input_srid,
			  srid);
	return resolved;
}

#endif /* _LWGEOM_UNION_H */
