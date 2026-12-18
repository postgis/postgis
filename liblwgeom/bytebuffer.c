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
 * Copyright 2015 Nicklas Avén <nicklas.aven@jordogskog.no>
 *
 **********************************************************************/



#include "liblwgeom_internal.h"
#include "bytebuffer.h"


/**
* Allocate just the internal buffer of an existing bytebuffer_t
* struct. Useful for allocating short-lived bytebuffers off the stack.
*/
void
bytebuffer_init_with_size(bytebuffer_t *s, size_t size)
{
	s->success = true;
	s->capacity = BYTEBUFFER_STATICSIZE;
	s->buf_start = s->buf_static;
	s->writecursor = s->buf_static;
	if (size > LW_MAX_ALLOC_SIZE)
	{
		lwerror("buffer exceeds the maximum allocation size");
		s->success = false;
		return;
	}
	if (size >= BYTEBUFFER_STATICSIZE)
	{
		s->buf_start = lwalloc(size);
		s->capacity = size;
	}
	s->writecursor = s->buf_start;
	memset(s->buf_start, 0, s->capacity);
}

/**
* Free the bytebuffer_t and all memory managed within it.
*/
void
bytebuffer_destroy_buffer(bytebuffer_t *s)
{
	if ( s->buf_start != s->buf_static )
	{
		lwfree(s->buf_start);
		s->buf_start = NULL;
	}

	return;
}

/**
* If necessary, expand the bytebuffer_t internal buffer to accommodate the
* specified additional size.
*/
static inline bool
bytebuffer_makeroom(bytebuffer_t *s, size_t size_to_add)
{
	LWDEBUGF(2,"Entered bytebuffer_makeroom with space need of %zu", size_to_add);
	if (!s->success)
		return false;
	size_t current_write_size = (s->writecursor - s->buf_start);
	size_t capacity = s->capacity;
	size_t required_size;
	if (!lw_size_add(current_write_size, size_to_add, &required_size) || required_size > LW_MAX_ALLOC_SIZE)
	{
		lwerror("buffer exceeds the maximum allocation size");
		s->success = false;
		return false;
	}

	LWDEBUGF(2,"capacity = %zu and required size = %zu", capacity, required_size);
	while (capacity < required_size)
	{
		if (capacity > LW_MAX_ALLOC_SIZE / 2)
			capacity = required_size;
		else
			capacity *= 2;
	}

	if ( capacity > s->capacity )
	{
		LWDEBUGF(4,"We need to realloc more memory. New capacity is %zu", capacity);
		if ( s->buf_start == s->buf_static )
		{
			s->buf_start = lwalloc(capacity);
			memcpy(s->buf_start, s->buf_static, s->capacity);
		}
		else
		{
			s->buf_start = lwrealloc(s->buf_start, capacity);
		}
		s->capacity = capacity;
		s->writecursor = s->buf_start + current_write_size;
	}
	return true;
}

/** Returns a copy of the internal buffer */
lwvarlena_t *
bytebuffer_get_buffer_varlena(const bytebuffer_t *s)
{
	size_t bufsz = bytebuffer_getlength(s);
	if (!s->success || bufsz > LW_MAX_ALLOC_SIZE - LWVARHDRSZ)
	{
		lwerror("buffer exceeds the maximum varlena size");
		return NULL;
	}
	lwvarlena_t *v = lwalloc(bufsz + LWVARHDRSZ);
	memcpy(v->data, s->buf_start, bufsz);
	LWSIZE_SET(v->size, bufsz + LWVARHDRSZ);
	return v;
}

/**
* Writes a uint8_t value to the buffer
*/
void
bytebuffer_append_byte(bytebuffer_t *s, const uint8_t val)
{
	LWDEBUGF(2,"Entered bytebuffer_append_byte with value %d", val);
	if (!bytebuffer_makeroom(s, 1))
		return;
	*(s->writecursor)=val;
	s->writecursor += 1;
	return;
}

/**
* Writes a uint8_t value to the buffer
*/
void
bytebuffer_append_bytebuffer(bytebuffer_t *write_to,bytebuffer_t *write_from )
{
	LWDEBUG(2,"bytebuffer_append_bytebuffer");
	if (!write_from->success)
	{
		write_to->success = false;
		return;
	}
	size_t size = bytebuffer_getlength(write_from);
	if (!bytebuffer_makeroom(write_to, size))
		return;
	memcpy(write_to->writecursor, write_from->buf_start, size);
	write_to->writecursor += size;
	return;
}

/**
* Writes a signed varInt to the buffer
*/
void
bytebuffer_append_varint(bytebuffer_t *b, const int64_t val)
{
	if (!bytebuffer_makeroom(b, 16))
		return;
	b->writecursor += varint_s64_encode_buf(val, b->writecursor);
	return;
}

/**
* Writes a unsigned varInt to the buffer
*/
void
bytebuffer_append_uvarint(bytebuffer_t *b, const uint64_t val)
{
	if (!bytebuffer_makeroom(b, 16))
		return;
	b->writecursor += varint_u64_encode_buf(val, b->writecursor);
	return;
}

/**
 * Returns the length of the current buffer
 */
size_t
bytebuffer_getlength(const bytebuffer_t *s)
{
	if (!s->success)
		return 0;
	return (size_t)(s->writecursor - s->buf_start);
}
