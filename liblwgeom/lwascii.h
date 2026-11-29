/**********************************************************************
 *
 * PostGIS - Spatial Types for PostgreSQL
 * http://postgis.net
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#ifndef LWASCII_H
#define LWASCII_H 1

#include <stdbool.h>

/* ASCII syntax, independent of LC_CTYPE and the signedness of char. */
static inline bool
lw_ascii_isspace(unsigned char ch)
{ return ch == ' ' || (ch >= '\t' && ch <= '\r'); }

static inline bool
lw_ascii_isdigit(unsigned char ch)
{ return ch >= '0' && ch <= '9'; }

/* Like pg_ascii_tolower and pg_ascii_toupper, leave high bytes intact. */
static inline unsigned char
lw_ascii_tolower(unsigned char ch)
{ return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch; }

static inline unsigned char
lw_ascii_toupper(unsigned char ch)
{ return ch >= 'a' && ch <= 'z' ? ch + ('A' - 'a') : ch; }

/* Fold ASCII in place without changing the length or touching UTF-8 bytes. */
static inline void
lw_ascii_strtolower(char *str)
{
	for (unsigned char *p = (unsigned char *)str; *p; p++)
		*p = lw_ascii_tolower(*p);
}

#endif /* LWASCII_H */
