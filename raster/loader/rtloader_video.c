/*
 *
 * PostGIS raster loader - video, Motion Photo, and Live Photo import
 *
 * Copyright 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software Foundation,
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.
 *
 */

#include "../../postgis_config.h"
#include "rtloader_video.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifndef RTLOADER_VIDEO_PURE_ONLY
#include "librtcore.h"
#ifdef HAVE_FFMPEG
#include <libavcodec/avcodec.h>
#include <libavcodec/packet.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libavutil/error.h>
#include <libavutil/frame.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>
#endif
#endif

#define SAMSUNG_MOTION_MARKER "MotionPhoto_Data"
#define SAMSUNG_MOTION_MARKER_LEN 16
#define SCAN_CHUNK_BYTES 65536
#define SCAN_OVERLAP_BYTES 32
#define AVIO_BUF_BYTES 32768

static int
ascii_tolower_byte(int c)
{
	if (c >= 'A' && c <= 'Z')
		return c + ('a' - 'A');
	return c;
}

static int
ascii_strcasecmp_n(const char *a, const char *b, size_t n)
{
	size_t i;
	for (i = 0; i < n; i++)
	{
		int ca = ascii_tolower_byte((unsigned char)a[i]);
		int cb = ascii_tolower_byte((unsigned char)b[i]);
		if (ca != cb)
			return ca - cb;
		if (ca == '\0')
			return 0;
	}
	return 0;
}

static const char *
find_file_ext(const char *path)
{
	const char *slash;
	const char *dot;
	if (!path)
		return NULL;
	slash = strrchr(path, '/');
	dot = strrchr(path, '.');
	if (!dot)
		return NULL;
	if (slash && dot < slash)
		return NULL;
	return dot;
}

static int
ext_matches(const char *path, const char *const *exts, size_t n_exts)
{
	const char *dot;
	size_t dlen;
	size_t i;
	dot = find_file_ext(path);
	if (!dot)
		return 0;
	dlen = strlen(dot);
	for (i = 0; i < n_exts; i++)
	{
		if (dlen == strlen(exts[i]) && ascii_strcasecmp_n(dot, exts[i], dlen) == 0)
			return 1;
	}
	return 0;
}

int
rtloader_video_is_video_ext(const char *path)
{
	static const char *const exts[] = {".mp4", ".mov", ".m4v", ".mkv", ".webm", ".avi", ".ts", ".m2ts", ".mts"};
	return ext_matches(path, exts, sizeof(exts) / sizeof(exts[0]));
}

int
rtloader_video_is_jpeg_ext(const char *path)
{
	static const char *const exts[] = {".jpg", ".jpeg"};
	return ext_matches(path, exts, sizeof(exts) / sizeof(exts[0]));
}

int
rtloader_video_is_heif_ext(const char *path)
{
	static const char *const exts[] = {".heic", ".heif"};
	return ext_matches(path, exts, sizeof(exts) / sizeof(exts[0]));
}

static uint32_t
read_be32(const uint8_t *p)
{ return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3]; }

static uint64_t
read_be64(const uint8_t *p)
{ return ((uint64_t)read_be32(p) << 32) | (uint64_t)read_be32(p + 4); }

static int
is_printable_brand(const uint8_t p[4])
{
	int i;
	for (i = 0; i < 4; i++)
	{
		if (p[i] < 0x20 || p[i] > 0x7E)
			return 0;
	}
	return 1;
}

int
rtloader_video_is_known_box_type(const uint8_t type[4])
{
	static const char *const known[] = {"moov", "mdat", "free", "skip", "wide", "uuid", "meta", "pdin", "ftyp"};
	size_t i;
	for (i = 0; i < sizeof(known) / sizeof(known[0]); i++)
	{
		if (memcmp(type, known[i], 4) == 0)
			return 1;
	}
	return 0;
}

static int
parse_ftyp_box_size(const uint8_t *buf, size_t buf_len, uint64_t remaining_file_bytes, uint64_t *box_size_out)
{
	uint32_t sz32;
	uint64_t sz64;
	if (!buf || buf_len < 12 || remaining_file_bytes < 12)
		return 0;
	if (memcmp(buf + 4, "ftyp", 4) != 0)
		return 0;
	sz32 = read_be32(buf);
	if (sz32 == 1)
	{
		if (buf_len < 20 || remaining_file_bytes < 20)
			return 0;
		sz64 = read_be64(buf + 8);
		if (sz64 < 20 || sz64 > remaining_file_bytes)
			return 0;
		if (!is_printable_brand(buf + 16))
			return 0;
		if (box_size_out)
			*box_size_out = sz64;
		return 1;
	}
	if (sz32 == 0)
	{
		if (!is_printable_brand(buf + 8))
			return 0;
		if (box_size_out)
			*box_size_out = remaining_file_bytes;
		return 1;
	}
	if (sz32 < 12 || (uint64_t)sz32 > remaining_file_bytes)
		return 0;
	if (!is_printable_brand(buf + 8))
		return 0;
	if (box_size_out)
		*box_size_out = (uint64_t)sz32;
	return 1;
}

int
rtloader_video_validate_mp4_box(const uint8_t *buf, size_t buf_len, uint64_t remaining_file_bytes)
{ return parse_ftyp_box_size(buf, buf_len, remaining_file_bytes, NULL); }

static int
parse_u64_strict(const char *s, size_t len, uint64_t *out)
{
	uint64_t val = 0;
	size_t i;
	if (!s || len == 0 || !out)
		return 0;
	for (i = 0; i < len; i++)
	{
		unsigned char c = (unsigned char)s[i];
		uint64_t digit;
		if (c < '0' || c > '9')
			return 0;
		digit = (uint64_t)(c - '0');
		if (val > (UINT64_MAX - digit) / 10)
			return 0;
		val = val * 10 + digit;
	}
	*out = val;
	return 1;
}

/* Search for XML attribute [prefix:]local_name = "value" or 'value' within [start, end). */
static int
find_xml_attr(const char *start, const char *end, const char *local_name, const char **val_out, size_t *len_out)
{
	size_t nlen;
	const char *p;
	if (!start || !end || end <= start || !local_name)
		return 0;
	nlen = strlen(local_name);
	p = start;
	while ((size_t)(end - p) > nlen + 2)
	{
		const char *hit = strstr(p, local_name);
		const char *q;
		const char *vstart;
		char quote;
		if (!hit || hit >= end)
			return 0;
		/* Accept start-of-name delimiter or namespace ':'. */
		if (hit > start)
		{
			unsigned char prev = (unsigned char)hit[-1];
			if ((prev >= 'a' && prev <= 'z') || (prev >= 'A' && prev <= 'Z') ||
			    (prev >= '0' && prev <= '9') || prev == '_' || prev == '-')
			{
				p = hit + 1;
				continue;
			}
		}
		q = hit + nlen;
		while (q < end && (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n'))
			q++;
		if (q >= end || *q != '=')
		{
			p = hit + 1;
			continue;
		}
		q++;
		while (q < end && (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n'))
			q++;
		if (q >= end || (*q != '"' && *q != '\''))
		{
			p = hit + 1;
			continue;
		}
		quote = *q++;
		vstart = q;
		while (q < end && *q != quote)
			q++;
		if (q >= end)
			return 0;
		*val_out = vstart;
		*len_out = (size_t)(q - vstart);
		return 1;
	}
	return 0;
}

/* Search for <[prefix:]local_name>value</[prefix:]local_name> within xmp. */
static int
find_xml_elem_text(const char *xmp, const char *local_name, const char **val_out, size_t *len_out)
{
	const char *p = xmp;
	size_t nlen = strlen(local_name);
	while ((p = strstr(p, local_name)) != NULL)
	{
		const char *open_end;
		const char *start;
		const char *close_hit;
		const char *end;
		if (p > xmp)
		{
			unsigned char prev = (unsigned char)p[-1];
			if (prev != '<' && prev != ':')
			{
				p += 1;
				continue;
			}
		}
		open_end = p + nlen;
		if (*open_end != '>')
		{
			p += 1;
			continue;
		}
		start = open_end + 1;
		while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n')
			start++;
		close_hit = strchr(start, '<');
		if (!close_hit || close_hit[1] != '/')
		{
			p = start;
			continue;
		}
		end = close_hit;
		while (end > start && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n'))
			end--;
		if (end <= start)
			return 0;
		*val_out = start;
		*len_out = (size_t)(end - start);
		return 1;
	}
	return 0;
}

static int
is_video_mime(const char *val, size_t len)
{ return (len >= 6 && ascii_strcasecmp_n(val, "video/", 6) == 0); }

static int
xmp_value_is_zero(const char *val, size_t vlen)
{
	while (vlen > 0 && (*val == ' ' || *val == '\t' || *val == '\r' || *val == '\n'))
	{
		val++;
		vlen--;
	}
	while (vlen > 0 && (val[vlen - 1] == ' ' || val[vlen - 1] == '\t' || val[vlen - 1] == '\r' || val[vlen - 1] == '\n'))
		vlen--;
	return vlen == 1 && val[0] == '0';
}

static int
xmp_declares_motion_photo_disabled(const char *xmp)
{
	const char *xmp_end;
	const char *val = NULL;
	size_t vlen = 0;
	int has_mp;
	int has_mv;

	if (!xmp)
		return 0;
	xmp_end = xmp + strlen(xmp);
	has_mp = find_xml_attr(xmp, xmp_end, "MotionPhoto", &val, &vlen) ||
		 find_xml_elem_text(xmp, "MotionPhoto", &val, &vlen);
	if (has_mp && xmp_value_is_zero(val, vlen))
		return 1;
	/* Legacy Google MicroVideo="0" also explicitly opts out when MotionPhoto is not enabled. */
	if (!has_mp)
	{
		has_mv = find_xml_attr(xmp, xmp_end, "MicroVideo", &val, &vlen) ||
			 find_xml_elem_text(xmp, "MicroVideo", &val, &vlen);
		if (has_mv && xmp_value_is_zero(val, vlen))
			return 1;
	}
	return 0;
}

static const char *
find_next_container_item(const char *start, const char *from)
{
	const char *p = from;
	while ((p = strstr(p, "Item")) != NULL)
	{
		if (p > start)
		{
			unsigned char prev = (unsigned char)p[-1];
			unsigned char next = (unsigned char)p[4];
			if ((prev == '<' || prev == ':') &&
			    (next == ' ' || next == '\t' || next == '\r' || next == '\n' || next == '/' || next == '>'))
			{
				return p + 4;
			}
		}
		p += 4;
	}
	return NULL;
}

int
rtloader_video_parse_xmp_offset(const char *xmp, uint64_t file_size, uint64_t *mp4_offset_out)
{
	const char *xmp_end;
	const char *val = NULL;
	size_t vlen = 0;
	uint64_t tail_bytes = 0;
	const char *p;
	int found_video = 0;

	if (!xmp || file_size < 16 || !mp4_offset_out)
		return 0;
	if (xmp_declares_motion_photo_disabled(xmp))
		return 0;
	xmp_end = xmp + strlen(xmp);

	/* 1. Android/Google/Samsung Container:Directory (preferred over legacy MicroVideoOffset) */
	p = find_next_container_item(xmp, xmp);
	while (p)
	{
		const char *item_end;
		const char *mime_val = NULL;
		size_t mime_len = 0;
		const char *sem_val = NULL;
		size_t sem_len = 0;
		const char *len_val = NULL;
		size_t len_len = 0;
		uint64_t item_len = 0;

		item_end = strchr(p, '>');
		if (!item_end)
			break;
		if (item_end > p && item_end[-1] == '/')
			item_end--;

		if (find_xml_attr(p, item_end, "Length", &len_val, &len_len))
		{
			if (!parse_u64_strict(len_val, len_len, &item_len))
				return 0;
		}

		if (!found_video)
		{
			int mime_ok = find_xml_attr(p, item_end, "Mime", &mime_val, &mime_len) &&
				      is_video_mime(mime_val, mime_len);
			int sem_ok = find_xml_attr(p, item_end, "Semantic", &sem_val, &sem_len) && sem_len == 11 &&
				     ascii_strcasecmp_n(sem_val, "MotionPhoto", 11) == 0;
			if (mime_ok || sem_ok)
			{
				if (item_len < 16 || item_len >= file_size)
					return 0;
				found_video = 1;
				tail_bytes = item_len;
			}
		}
		else if (item_len > 0)
		{
			if (tail_bytes > UINT64_MAX - item_len)
				return 0;
			tail_bytes += item_len;
		}

		p = find_next_container_item(xmp, item_end + 1);
	}

	if (found_video && tail_bytes >= 16 && tail_bytes < file_size)
	{
		*mp4_offset_out = file_size - tail_bytes;
		return 1;
	}

	/* 2. Legacy Google GCamera:MicroVideoOffset (attribute or element text) */
	if (find_xml_attr(xmp, xmp_end, "MicroVideoOffset", &val, &vlen) ||
	    find_xml_elem_text(xmp, "MicroVideoOffset", &val, &vlen))
	{
		if (parse_u64_strict(val, vlen, &tail_bytes) && tail_bytes >= 16 && tail_bytes < file_size)
		{
			*mp4_offset_out = file_size - tail_bytes;
			return 1;
		}
	}

	return 0;
}

static int
validate_ftyp_and_next_box_mem(const uint8_t *data, size_t len, size_t cand)
{
	uint64_t box_sz = 0;
	if (cand >= len)
		return 0;
	if (!parse_ftyp_box_size(data + cand, len - cand, (uint64_t)(len - cand), &box_sz))
		return 0;
	if (box_sz < (uint64_t)(len - cand) && (uint64_t)(len - cand) - box_sz >= 8)
	{
		if (!rtloader_video_is_known_box_type(data + cand + (size_t)box_sz + 4))
			return 0;
	}
	return 1;
}

int
rtloader_video_find_samsung_offset(const uint8_t *data, size_t len, uint64_t *mp4_offset_out)
{
	size_t i;
	size_t first_eoi = len;

	if (!data || len < 24 || !mp4_offset_out)
		return 0;

	/* Pass 1: explicit Samsung MotionPhoto_Data marker followed immediately by ftyp box. */
	for (i = 0; i + SAMSUNG_MOTION_MARKER_LEN + 12 <= len; i++)
	{
		if (data[i] == 'M' && memcmp(data + i, SAMSUNG_MOTION_MARKER, SAMSUNG_MOTION_MARKER_LEN) == 0)
		{
			size_t cand = i + SAMSUNG_MOTION_MARKER_LEN;
			if (rtloader_video_validate_mp4_box(data + cand, len - cand, (uint64_t)(len - cand)))
			{
				*mp4_offset_out = (uint64_t)cand;
				return 1;
			}
		}
	}

	/* Pass 2: trailing ISO-BMFF ftyp box after JPEG EOI (0xFF 0xD9). */
	for (i = 2; i + 1 < len; i++)
	{
		if (data[i] == 0xFF && data[i + 1] == 0xD9)
		{
			first_eoi = i + 2;
			break;
		}
	}
	if (first_eoi < len)
	{
		for (i = first_eoi + 4; i + 8 <= len; i++)
		{
			if (data[i] == 'f' && memcmp(data + i, "ftyp", 4) == 0)
			{
				size_t cand = i - 4;
				if (validate_ftyp_and_next_box_mem(data, len, cand))
				{
					*mp4_offset_out = (uint64_t)cand;
					return 1;
				}
			}
		}
	}

	return 0;
}

static int
file_seek_u64(FILE *fp, uint64_t offset)
{
	if (offset > (uint64_t)LONG_MAX)
	{
#ifdef HAVE_FSEEKO
		if (offset > (uint64_t)INT64_MAX)
			return 0;
		return fseeko(fp, (off_t)offset, SEEK_SET) == 0;
#else
		return 0;
#endif
	}
#ifdef HAVE_FSEEKO
	return fseeko(fp, (off_t)offset, SEEK_SET) == 0;
#else
	return fseek(fp, (long)offset, SEEK_SET) == 0;
#endif
}

static int
verify_mp4_at_file_offset(FILE *fp, uint64_t file_size, uint64_t offset, int check_next_box)
{
	uint8_t hdr[24];
	size_t n;
	uint64_t rem;
	uint64_t box_sz = 0;

	if (offset >= file_size)
		return 0;
	rem = file_size - offset;
	if (rem < 12)
		return 0;
	if (!file_seek_u64(fp, offset))
		return 0;
	n = fread(hdr, 1, sizeof(hdr), fp);
	if (!parse_ftyp_box_size(hdr, n, rem, &box_sz))
		return 0;
	if (check_next_box && box_sz < rem && rem - box_sz >= 8)
	{
		uint8_t next_hdr[8];
		if (!file_seek_u64(fp, offset + box_sz))
			return 0;
		if (fread(next_hdr, 1, sizeof(next_hdr), fp) != sizeof(next_hdr))
			return 0;
		if (!rtloader_video_is_known_box_type(next_hdr + 4))
			return 0;
	}
	return 1;
}

static int
find_samsung_offset_in_file(FILE *fp, uint64_t file_size, uint64_t *mp4_offset_out)
{
	uint8_t buf[SCAN_CHUNK_BYTES + SCAN_OVERLAP_BYTES];
	uint64_t pos;
	uint64_t eoi_end = UINT64_MAX;
	size_t carry;
	size_t i;

	if (!fp || file_size < 24 || !mp4_offset_out)
		return 0;

	/* Pass 1: chunked scan for MotionPhoto_Data marker. */
	pos = 0;
	carry = 0;
	while (pos < file_size)
	{
		size_t to_read = SCAN_CHUNK_BYTES;
		size_t n;
		size_t total;
		uint64_t chunk_start = pos - carry;
		if ((uint64_t)to_read > file_size - pos)
			to_read = (size_t)(file_size - pos);
		if (!file_seek_u64(fp, pos))
			return 0;
		n = fread(buf + carry, 1, to_read, fp);
		if (n == 0)
			break;
		total = carry + n;
		for (i = 0; i + SAMSUNG_MOTION_MARKER_LEN <= total; i++)
		{
			if (buf[i] == 'M' && memcmp(buf + i, SAMSUNG_MOTION_MARKER, SAMSUNG_MOTION_MARKER_LEN) == 0)
			{
				uint64_t cand = chunk_start + i + SAMSUNG_MOTION_MARKER_LEN;
				if (verify_mp4_at_file_offset(fp, file_size, cand, 0))
				{
					*mp4_offset_out = cand;
					return 1;
				}
			}
		}
		pos += n;
		carry = total < SCAN_OVERLAP_BYTES ? total : SCAN_OVERLAP_BYTES;
		memmove(buf, buf + total - carry, carry);
	}

	/* Pass 2: locate first JPEG EOI (0xFF 0xD9) after SOI and scan for valid ftyp + next box. */
	pos = 0;
	carry = 0;
	while (pos < file_size)
	{
		size_t to_read = SCAN_CHUNK_BYTES;
		size_t n;
		size_t total;
		uint64_t chunk_start = pos - carry;
		if ((uint64_t)to_read > file_size - pos)
			to_read = (size_t)(file_size - pos);
		if (!file_seek_u64(fp, pos))
			return 0;
		n = fread(buf + carry, 1, to_read, fp);
		if (n == 0)
			break;
		total = carry + n;
		if (eoi_end == UINT64_MAX)
		{
			for (i = (chunk_start == 0 ? 2 : 0); i + 1 < total; i++)
			{
				if (buf[i] == 0xFF && buf[i + 1] == 0xD9)
				{
					eoi_end = chunk_start + i + 2;
					break;
				}
			}
		}
		if (eoi_end != UINT64_MAX)
		{
			size_t start_idx = 4;
			if (chunk_start + 4 < eoi_end + 4)
			{
				uint64_t delta = eoi_end + 4 - chunk_start;
				start_idx = delta > (uint64_t)total ? total : (size_t)delta;
			}
			for (i = start_idx; i + 4 <= total; i++)
			{
				if (buf[i] == 'f' && memcmp(buf + i, "ftyp", 4) == 0)
				{
					uint64_t cand = chunk_start + i - 4;
					if (cand >= eoi_end && verify_mp4_at_file_offset(fp, file_size, cand, 1))
					{
						*mp4_offset_out = cand;
						return 1;
					}
				}
			}
		}
		pos += n;
		carry = total < SCAN_OVERLAP_BYTES ? total : SCAN_OVERLAP_BYTES;
		memmove(buf, buf + total - carry, carry);
	}

	return 0;
}

static int
stat_regular_file_size(const char *path, uint64_t *size_out)
{
	struct stat st;
	if (!path || stat(path, &st) != 0)
		return 0;
	if (!S_ISREG(st.st_mode) || st.st_size <= 0)
		return 0;
	if (size_out)
		*size_out = (uint64_t)st.st_size;
	return 1;
}

static int
find_sibling_live_photo(const char *path, rtloader_video_source *src_out)
{
	static const char *const mov_exts[] = {".mov", ".MOV"};
	const char *dot;
	size_t stem_len;
	size_t i;

	if (!rtloader_video_is_jpeg_ext(path) && !rtloader_video_is_heif_ext(path))
		return 0;
	dot = find_file_ext(path);
	if (!dot)
		return 0;
	stem_len = (size_t)(dot - path);
	if (stem_len + 5 > sizeof(src_out->path))
		return 0;

	for (i = 0; i < sizeof(mov_exts) / sizeof(mov_exts[0]); i++)
	{
		uint64_t sz = 0;
		memcpy(src_out->path, path, stem_len);
		memcpy(src_out->path + stem_len, mov_exts[i], 5);
		if (stat_regular_file_size(src_out->path, &sz))
		{
			src_out->offset = 0;
			src_out->length = sz;
			src_out->is_standalone = 0;
			return 1;
		}
	}
	return 0;
}

int
rtloader_video_detect_motion_source(const char *path, const char *xmp, rtloader_video_source *src_out)
{
	uint64_t file_size = 0;
	FILE *fp;
	uint64_t mp4_offset = 0;
	size_t plen;

	if (!path || !src_out)
		return 0;
	memset(src_out, 0, sizeof(*src_out));
	plen = strlen(path);
	if (plen + 1 > sizeof(src_out->path))
		return 0;
	if (!stat_regular_file_size(path, &file_size))
		return 0;

	/* Honor explicit MotionPhoto="0" opt-out before scanning embedded trailers. */
	if (xmp_declares_motion_photo_disabled(xmp))
		return 0;

	fp = fopen(path, "rb");
	if (fp)
	{
		/* 1. XMP metadata (Google Pixel / Android / Samsung Container:Directory) */
		if (xmp && rtloader_video_parse_xmp_offset(xmp, file_size, &mp4_offset) &&
		    verify_mp4_at_file_offset(fp, file_size, mp4_offset, 0))
		{
			fclose(fp);
			memcpy(src_out->path, path, plen + 1);
			src_out->offset = mp4_offset;
			src_out->length = file_size - mp4_offset;
			src_out->is_standalone = 0;
			return 1;
		}

		/* 2. Samsung MotionPhoto_Data marker or trailing ftyp after JPEG EOI */
		if (rtloader_video_is_jpeg_ext(path) && find_samsung_offset_in_file(fp, file_size, &mp4_offset))
		{
			fclose(fp);
			memcpy(src_out->path, path, plen + 1);
			src_out->offset = mp4_offset;
			src_out->length = file_size - mp4_offset;
			src_out->is_standalone = 0;
			return 1;
		}
		fclose(fp);
	}

	/* 3. Apple Live Photo sibling .mov / .MOV */
	if (find_sibling_live_photo(path, src_out))
		return 1;

	return 0;
}

int
rtloader_video_frame_indices(int64_t total_frames, int requested, int64_t **indices_out, size_t *count_out)
{
	int64_t *arr;
	size_t n;
	size_t i;

	if (!indices_out || !count_out)
		return 0;
	*indices_out = NULL;
	*count_out = 0;
	if (total_frames <= 0)
		return 0;

	if (requested <= 0 || (int64_t)requested >= total_frames)
		n = (size_t)total_frames;
	else
		n = (size_t)requested;

	if (n > SIZE_MAX / sizeof(int64_t))
		return 0;
	arr = malloc(n * sizeof(int64_t));
	if (!arr)
		return 0;

	if (n == (size_t)total_frames)
	{
		for (i = 0; i < n; i++)
			arr[i] = (int64_t)i;
	}
	else if (n == 1)
	{
		arr[0] = total_frames / 2;
	}
	else
	{
		for (i = 0; i < n; i++)
			arr[i] = ((int64_t)i * (total_frames - 1)) / ((int64_t)n - 1);
	}

	*indices_out = arr;
	*count_out = n;
	return 1;
}

int
rtloader_video_should_emit_pts(double pts_sec, double fps, double *next_pts_sec, int *initialized)
{
	double step;
	double diff;
	double k;

	if (!next_pts_sec || !initialized || !isfinite(pts_sec) || !isfinite(fps) || fps <= 0.0)
		return 0;
	step = 1.0 / fps;
	if (!*initialized)
	{
		*initialized = 1;
		*next_pts_sec = pts_sec + step;
		return 1;
	}
	diff = pts_sec + 1e-6 - *next_pts_sec;
	if (diff >= 0.0)
	{
		k = floor(diff / step) + 1.0;
		*next_pts_sec += k * step;
		return 1;
	}
	return 0;
}

int
rtloader_video_rotation_from_angle(double angle_ccw_deg)
{
	long cw;
	if (!isfinite(angle_ccw_deg))
		return 0;
	cw = (long)floor(-angle_ccw_deg + 0.5);
	cw %= 360;
	if (cw < 0)
		cw += 360;
	if (cw >= 45 && cw < 135)
		return 90;
	if (cw >= 135 && cw < 225)
		return 180;
	if (cw >= 225 && cw < 315)
		return 270;
	return 0;
}

int
rtloader_video_transform_from_matrix(const int32_t matrix[9], int *rot_cw_deg, int *flip_h)
{
	double a;
	double b;
	double c;
	double d;
	double det;
	double angle_ccw;

	if (!matrix || !rot_cw_deg || !flip_h)
		return 0;
	a = (double)matrix[0];
	b = (double)matrix[1];
	c = (double)matrix[3];
	d = (double)matrix[4];
	det = a * d - b * c;
	if (!isfinite(det) || fabs(det) < 1e-6)
	{
		*rot_cw_deg = 0;
		*flip_h = 0;
		return 0;
	}
	if (det < 0.0)
	{
		/* Mirror first column so remaining 2x2 is a pure rotation (matches FFmpeg display math). */
		*flip_h = 1;
		a = -a;
		b = -b;
	}
	else
	{
		*flip_h = 0;
	}
	angle_ccw = -atan2(b, a) * (180.0 / 3.14159265358979323846);
	*rot_cw_deg = rtloader_video_rotation_from_angle(angle_ccw);
	return 1;
}

static uint8_t
clamp_u8(int v)
{
	if (v < 0)
		return 0;
	if (v > 255)
		return 255;
	return (uint8_t)v;
}

static void
convert_yuv_pixel(int y_raw, int u_raw, int v_raw, int matrix, int full_range, uint8_t *dst)
{
	int u = u_raw - 128;
	int v = v_raw - 128;
	int r;
	int g;
	int b;

	if (full_range)
	{
		if (matrix == RTLOADER_VIDEO_MATRIX_BT2020)
		{
			r = y_raw + ((378 * v + 128) >> 8);
			g = y_raw - ((42 * u + 146 * v + 128) >> 8);
			b = y_raw + ((482 * u + 128) >> 8);
		}
		else if (matrix == RTLOADER_VIDEO_MATRIX_BT709)
		{
			r = y_raw + ((403 * v + 128) >> 8);
			g = y_raw - ((48 * u + 120 * v + 128) >> 8);
			b = y_raw + ((475 * u + 128) >> 8);
		}
		else
		{
			r = y_raw + ((359 * v + 128) >> 8);
			g = y_raw - ((88 * u + 183 * v + 128) >> 8);
			b = y_raw + ((454 * u + 128) >> 8);
		}
	}
	else
	{
		int c = (y_raw - 16) * 298;
		if (matrix == RTLOADER_VIDEO_MATRIX_BT2020)
		{
			r = (c + 430 * v + 128) >> 8;
			g = (c - 48 * u - 167 * v + 128) >> 8;
			b = (c + 548 * u + 128) >> 8;
		}
		else if (matrix == RTLOADER_VIDEO_MATRIX_BT709)
		{
			r = (c + 459 * v + 128) >> 8;
			g = (c - 55 * u - 136 * v + 128) >> 8;
			b = (c + 541 * u + 128) >> 8;
		}
		else
		{
			r = (c + 409 * v + 128) >> 8;
			g = (c - 100 * u - 208 * v + 128) >> 8;
			b = (c + 516 * u + 128) >> 8;
		}
	}

	dst[0] = clamp_u8(r);
	dst[1] = clamp_u8(g);
	dst[2] = clamp_u8(b);
}

static int64_t
abs_stride(int stride)
{
	int64_t s = (int64_t)stride;
	return s < 0 ? -s : s;
}

int
rtloader_video_yuv_to_rgb(int pix_fmt_kind,
			  int width,
			  int height,
			  const uint8_t *plane0,
			  int stride0,
			  const uint8_t *plane1,
			  int stride1,
			  const uint8_t *plane2,
			  int stride2,
			  int matrix,
			  int full_range,
			  uint8_t *rgb_out)
{
	int x;
	int y;
	int chroma_w;

	if (width <= 0 || height <= 0 || !plane0 || !rgb_out)
		return 0;
	if (abs_stride(stride0) < (int64_t)width)
		return 0;

	if (pix_fmt_kind == RTLOADER_VIDEO_PIX_RGB24)
	{
		if (width > INT_MAX / 3 || abs_stride(stride0) < (int64_t)width * 3)
			return 0;
		for (y = 0; y < height; y++)
			memcpy(rgb_out + (size_t)y * (size_t)width * 3,
			       plane0 + (ptrdiff_t)y * (ptrdiff_t)stride0,
			       (size_t)width * 3);
		return 1;
	}

	if (!plane1)
		return 0;
	chroma_w = (width + 1) / 2;

	if (pix_fmt_kind == RTLOADER_VIDEO_PIX_YUV420P || pix_fmt_kind == RTLOADER_VIDEO_PIX_YUVJ420P)
	{
		int eff_full = (pix_fmt_kind == RTLOADER_VIDEO_PIX_YUVJ420P) ? 1 : full_range;
		if (!plane2 || abs_stride(stride1) < (int64_t)chroma_w || abs_stride(stride2) < (int64_t)chroma_w)
			return 0;
		for (y = 0; y < height; y++)
		{
			const uint8_t *py = plane0 + (ptrdiff_t)y * (ptrdiff_t)stride0;
			const uint8_t *pu = plane1 + (ptrdiff_t)(y >> 1) * (ptrdiff_t)stride1;
			const uint8_t *pv = plane2 + (ptrdiff_t)(y >> 1) * (ptrdiff_t)stride2;
			uint8_t *dst = rgb_out + (size_t)y * (size_t)width * 3;
			for (x = 0; x < width; x++)
			{
				int cx = x >> 1;
				convert_yuv_pixel(py[x], pu[cx], pv[cx], matrix, eff_full, dst + (size_t)x * 3);
			}
		}
		return 1;
	}

	if (pix_fmt_kind == RTLOADER_VIDEO_PIX_YUV422P)
	{
		if (!plane2 || abs_stride(stride1) < (int64_t)chroma_w || abs_stride(stride2) < (int64_t)chroma_w)
			return 0;
		for (y = 0; y < height; y++)
		{
			const uint8_t *py = plane0 + (ptrdiff_t)y * (ptrdiff_t)stride0;
			const uint8_t *pu = plane1 + (ptrdiff_t)y * (ptrdiff_t)stride1;
			const uint8_t *pv = plane2 + (ptrdiff_t)y * (ptrdiff_t)stride2;
			uint8_t *dst = rgb_out + (size_t)y * (size_t)width * 3;
			for (x = 0; x < width; x++)
			{
				int cx = x >> 1;
				convert_yuv_pixel(py[x], pu[cx], pv[cx], matrix, full_range, dst + (size_t)x * 3);
			}
		}
		return 1;
	}

	if (pix_fmt_kind == RTLOADER_VIDEO_PIX_NV12)
	{
		if (chroma_w > INT_MAX / 2 || abs_stride(stride1) < (int64_t)chroma_w * 2)
			return 0;
		for (y = 0; y < height; y++)
		{
			const uint8_t *py = plane0 + (ptrdiff_t)y * (ptrdiff_t)stride0;
			const uint8_t *puv = plane1 + (ptrdiff_t)(y >> 1) * (ptrdiff_t)stride1;
			uint8_t *dst = rgb_out + (size_t)y * (size_t)width * 3;
			for (x = 0; x < width; x++)
			{
				int uv_idx = (x >> 1) * 2;
				convert_yuv_pixel(
				    py[x], puv[uv_idx], puv[uv_idx + 1], matrix, full_range, dst + (size_t)x * 3);
			}
		}
		return 1;
	}

	return 0;
}

int
rtloader_video_transform_rgb(const uint8_t *src,
			     int src_w,
			     int src_h,
			     int rot_cw_deg,
			     int flip_h,
			     uint8_t *dst,
			     int *dst_w,
			     int *dst_h)
{
	int x;
	int y;
	int out_w;
	int out_h;

	if (!src || !dst || !dst_w || !dst_h || src_w <= 0 || src_h <= 0)
		return 0;
	if (rot_cw_deg != 0 && rot_cw_deg != 90 && rot_cw_deg != 180 && rot_cw_deg != 270)
		return 0;

	if (rot_cw_deg == 0 && !flip_h)
	{
		*dst_w = src_w;
		*dst_h = src_h;
		if (dst != src)
			memcpy(dst, src, (size_t)src_w * (size_t)src_h * 3);
		return 1;
	}
	if (dst == src)
		return 0;

	out_w = (rot_cw_deg == 90 || rot_cw_deg == 270) ? src_h : src_w;
	out_h = (rot_cw_deg == 90 || rot_cw_deg == 270) ? src_w : src_h;
	*dst_w = out_w;
	*dst_h = out_h;

	for (y = 0; y < src_h; y++)
	{
		for (x = 0; x < src_w; x++)
		{
			int sx = flip_h ? (src_w - 1 - x) : x;
			int dx;
			int dy;
			const uint8_t *sp = src + ((size_t)y * (size_t)src_w + (size_t)x) * 3;
			uint8_t *dp;

			if (rot_cw_deg == 0)
			{
				dx = sx;
				dy = y;
			}
			else if (rot_cw_deg == 90)
			{
				dx = src_h - 1 - y;
				dy = sx;
			}
			else if (rot_cw_deg == 180)
			{
				dx = src_w - 1 - sx;
				dy = src_h - 1 - y;
			}
			else
			{
				dx = y;
				dy = src_w - 1 - sx;
			}
			dp = dst + ((size_t)dy * (size_t)out_w + (size_t)dx) * 3;
			dp[0] = sp[0];
			dp[1] = sp[1];
			dp[2] = sp[2];
		}
	}
	return 1;
}

int
rtloader_video_rotate_rgb(const uint8_t *src,
			  int src_w,
			  int src_h,
			  int rot_cw_deg,
			  uint8_t *dst,
			  int *dst_w,
			  int *dst_h)
{ return rtloader_video_transform_rgb(src, src_w, src_h, rot_cw_deg, 0, dst, dst_w, dst_h); }

int
rtloader_video_format_frame_name(const char *base, int frame_index, char *out, size_t out_sz)
{
	int n;
	if (!base || frame_index < 1 || !out || out_sz == 0)
		return 0;
	n = snprintf(out, out_sz, "%s#frame=%d", base, frame_index);
	return n > 0 && (size_t)n < out_sz;
}

#ifndef RTLOADER_VIDEO_PURE_ONLY

int
rtloader_video_have_ffmpeg(void)
{
#ifdef HAVE_FFMPEG
	return 1;
#else
	return 0;
#endif
}

#ifdef HAVE_FFMPEG

typedef struct video_avio_ctx {
	FILE *fp;
	uint64_t base_offset;
	uint64_t size;
	uint64_t pos;
} video_avio_ctx;

static int
video_avio_read(void *opaque, uint8_t *buf, int buf_size)
{
	video_avio_ctx *ctx = (video_avio_ctx *)opaque;
	uint64_t rem;
	size_t to_read;
	size_t n;

	if (!ctx || !buf || buf_size <= 0)
		return AVERROR(EINVAL);
	if (ctx->pos >= ctx->size)
		return AVERROR_EOF;
	rem = ctx->size - ctx->pos;
	to_read = (uint64_t)buf_size < rem ? (size_t)buf_size : (size_t)rem;
	n = fread(buf, 1, to_read, ctx->fp);
	if (n == 0)
		return ferror(ctx->fp) ? AVERROR(EIO) : AVERROR_EOF;
	ctx->pos += (uint64_t)n;
	return (int)n;
}

static int64_t
video_avio_seek(void *opaque, int64_t offset, int whence)
{
	video_avio_ctx *ctx = (video_avio_ctx *)opaque;
	int mode = whence & ~AVSEEK_FORCE;
	int64_t target = 0;

	if (!ctx)
		return AVERROR(EINVAL);
	if (mode == AVSEEK_SIZE)
	{
		if (ctx->size > (uint64_t)INT64_MAX)
			return AVERROR(EOVERFLOW);
		return (int64_t)ctx->size;
	}
	if (ctx->size > (uint64_t)INT64_MAX)
		return AVERROR(EOVERFLOW);

	if (mode == SEEK_SET)
	{
		target = offset;
	}
	else if (mode == SEEK_CUR)
	{
		if ((offset > 0 && (int64_t)ctx->pos > INT64_MAX - offset) ||
		    (offset < 0 && (int64_t)ctx->pos < INT64_MIN - offset))
			return AVERROR(EINVAL);
		target = (int64_t)ctx->pos + offset;
	}
	else if (mode == SEEK_END)
	{
		if ((offset > 0 && (int64_t)ctx->size > INT64_MAX - offset) ||
		    (offset < 0 && (int64_t)ctx->size < INT64_MIN - offset))
			return AVERROR(EINVAL);
		target = (int64_t)ctx->size + offset;
	}
	else
	{
		return AVERROR(EINVAL);
	}

	if (target < 0 || (uint64_t)target > ctx->size)
		return AVERROR(EINVAL);
	if (ctx->base_offset > UINT64_MAX - (uint64_t)target)
		return AVERROR(EINVAL);
	if (!file_seek_u64(ctx->fp, ctx->base_offset + (uint64_t)target))
		return AVERROR(EIO);
	ctx->pos = (uint64_t)target;
	return target;
}

static int
is_still_image_format(const char *fmt_name)
{
	static const char *const skip[] = {
	    "image2", "tty", "bin", "rawvideo", "srt", "ass", "webvtt", "subviewer", "ico", "gif"};
	size_t i;
	if (!fmt_name)
		return 1;
	if (strstr(fmt_name, "_pipe") != NULL)
		return 1;
	for (i = 0; i < sizeof(skip) / sizeof(skip[0]); i++)
	{
		if (strcmp(fmt_name, skip[i]) == 0)
			return 1;
	}
	return 0;
}

int
rtloader_video_can_open(const char *path)
{
	uint64_t file_size = 0;
	AVFormatContext *fmt_ctx = NULL;
	int video_idx;
	int ok = 0;

	if (!path || !stat_regular_file_size(path, &file_size))
		return 0;
	if (avformat_open_input(&fmt_ctx, path, NULL, NULL) != 0)
		return 0;
	if (fmt_ctx->iformat && !is_still_image_format(fmt_ctx->iformat->name))
	{
		if (avformat_find_stream_info(fmt_ctx, NULL) >= 0)
		{
			video_idx = av_find_best_stream(fmt_ctx, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
			if (video_idx >= 0)
				ok = 1;
		}
	}
	avformat_close_input(&fmt_ctx);
	return ok;
}

static int
map_av_pix_fmt(enum AVPixelFormat fmt)
{
	switch (fmt)
	{
	case AV_PIX_FMT_YUV420P:
		return RTLOADER_VIDEO_PIX_YUV420P;
	case AV_PIX_FMT_YUVJ420P:
		return RTLOADER_VIDEO_PIX_YUVJ420P;
	case AV_PIX_FMT_YUV422P:
		return RTLOADER_VIDEO_PIX_YUV422P;
	case AV_PIX_FMT_NV12:
		return RTLOADER_VIDEO_PIX_NV12;
	case AV_PIX_FMT_RGB24:
		return RTLOADER_VIDEO_PIX_RGB24;
	default:
		return -1;
	}
}

static void
stream_transform(const AVStream *st, int *rot_cw_out, int *flip_h_out)
{
	const AVPacketSideData *sd;

	*rot_cw_out = 0;
	*flip_h_out = 0;
	if (!st || !st->codecpar || !st->codecpar->coded_side_data)
		return;
	sd = av_packet_side_data_get(
	    st->codecpar->coded_side_data, st->codecpar->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
	if (!sd || sd->size < (size_t)(9 * sizeof(int32_t)))
		return;
	rtloader_video_transform_from_matrix((const int32_t *)sd->data, rot_cw_out, flip_h_out);
}

static void
frame_transform(const AVFrame *frame, int fallback_rot, int fallback_flip, int *rot_cw_out, int *flip_h_out)
{
	const AVFrameSideData *sd;
	*rot_cw_out = fallback_rot;
	*flip_h_out = fallback_flip;
	if (!frame)
		return;
	sd = av_frame_side_data_get(frame->side_data, frame->nb_side_data, AV_FRAME_DATA_DISPLAYMATRIX);
	if (!sd || sd->size < (size_t)(9 * sizeof(int32_t)))
		return;
	rtloader_video_transform_from_matrix((const int32_t *)sd->data, rot_cw_out, flip_h_out);
}

static int
emit_frame_as_mem_dataset(const AVFrame *frame,
			  int base_rot_cw,
			  int base_flip_h,
			  int emitted_index,
			  rtloader_video_frame_cb cb,
			  void *userdata)
{
	int pix_kind;
	int w;
	int h;
	size_t rgb_bytes;
	uint8_t *rgb = NULL;
	uint8_t *rot_buf = NULL;
	const uint8_t *final_buf;
	int out_w;
	int out_h;
	int rot_cw;
	int flip_h;
	int matrix;
	int full_range;
	GDALDriverH mem_drv;
	GDALDatasetH hds_mem;
	int band_map[3] = {1, 2, 3};
	int ok = 0;

	w = frame->width;
	h = frame->height;
	if (w <= 0 || h <= 0)
	{
		rterror("Invalid decoded video frame dimensions: %dx%d", w, h);
		return 0;
	}
	if ((size_t)w > SIZE_MAX / 3 / (size_t)h || w > INT_MAX / 3)
	{
		rterror("Decoded video frame dimensions overflow buffer size: %dx%d", w, h);
		return 0;
	}
	pix_kind = map_av_pix_fmt((enum AVPixelFormat)frame->format);
	if (pix_kind < 0)
	{
		const char *pname = av_get_pix_fmt_name((enum AVPixelFormat)frame->format);
		rterror("Unsupported video pixel format: %s", pname ? pname : "unknown");
		return 0;
	}

	rgb_bytes = (size_t)w * (size_t)h * 3;
	rgb = malloc(rgb_bytes);
	if (!rgb)
	{
		rterror("Could not allocate RGB buffer for decoded video frame");
		return 0;
	}

	if (frame->colorspace == AVCOL_SPC_BT2020_CL)
	{
		rterror("Unsupported video colorspace: BT.2020 constant luminance");
		free(rgb);
		return 0;
	}
	if (frame->colorspace == AVCOL_SPC_BT2020_NCL)
		matrix = RTLOADER_VIDEO_MATRIX_BT2020;
	else if (frame->colorspace == AVCOL_SPC_BT709)
		matrix = RTLOADER_VIDEO_MATRIX_BT709;
	else if (frame->colorspace == AVCOL_SPC_BT470BG || frame->colorspace == AVCOL_SPC_SMPTE170M)
		matrix = RTLOADER_VIDEO_MATRIX_BT601;
	else
		matrix = (w >= 1280 || h >= 720) ? RTLOADER_VIDEO_MATRIX_BT709 : RTLOADER_VIDEO_MATRIX_BT601;
	full_range = (frame->color_range == AVCOL_RANGE_JPEG || pix_kind == RTLOADER_VIDEO_PIX_YUVJ420P) ? 1 : 0;

	if (!rtloader_video_yuv_to_rgb(pix_kind,
				       w,
				       h,
				       frame->data[0],
				       frame->linesize[0],
				       frame->data[1],
				       frame->linesize[1],
				       frame->data[2],
				       frame->linesize[2],
				       matrix,
				       full_range,
				       rgb))
	{
		rterror("Failed to convert video frame pixels to RGB");
		free(rgb);
		return 0;
	}

	frame_transform(frame, base_rot_cw, base_flip_h, &rot_cw, &flip_h);
	final_buf = rgb;
	out_w = w;
	out_h = h;
	if (rot_cw != 0 || flip_h != 0)
	{
		rot_buf = malloc(rgb_bytes);
		if (!rot_buf)
		{
			rterror("Could not allocate rotation buffer for decoded video frame");
			free(rgb);
			return 0;
		}
		if (!rtloader_video_transform_rgb(rgb, w, h, rot_cw, flip_h, rot_buf, &out_w, &out_h))
		{
			rterror("Failed to transform decoded video frame (rot=%d, flip=%d)", rot_cw, flip_h);
			free(rot_buf);
			free(rgb);
			return 0;
		}
		final_buf = rot_buf;
	}

	mem_drv = GDALGetDriverByName("MEM");
	if (!mem_drv)
	{
		rterror("GDAL MEM driver is unavailable");
		free(rot_buf);
		free(rgb);
		return 0;
	}
	hds_mem = GDALCreate(mem_drv, "", out_w, out_h, 3, GDT_Byte, NULL);
	if (!hds_mem)
	{
		rterror("Could not create GDAL MEM dataset for video frame %d", emitted_index);
		free(rot_buf);
		free(rgb);
		return 0;
	}
	if (GDALDatasetRasterIO(hds_mem,
				GF_Write,
				0,
				0,
				out_w,
				out_h,
				(void *)final_buf,
				out_w,
				out_h,
				GDT_Byte,
				3,
				band_map,
				3,
				(GSpacing)out_w * 3,
				1) != CE_None)
	{
		rterror("Could not write decoded video frame %d into GDAL MEM dataset", emitted_index);
		GDALClose(hds_mem);
		free(rot_buf);
		free(rgb);
		return 0;
	}

	ok = cb(hds_mem, emitted_index, userdata);
	GDALClose(hds_mem);
	free(rot_buf);
	free(rgb);
	return ok;
}

static double
frame_pts_seconds(const AVFrame *frame, const AVStream *st, int64_t decoded_idx)
{
	int64_t ts = frame->best_effort_timestamp;
	if (ts != AV_NOPTS_VALUE && st->time_base.den > 0)
		return (double)ts * av_q2d(st->time_base);
	if (frame->pts != AV_NOPTS_VALUE && st->time_base.den > 0)
		return (double)frame->pts * av_q2d(st->time_base);
	if (st->avg_frame_rate.num > 0 && st->avg_frame_rate.den > 0)
		return (double)decoded_idx / av_q2d(st->avg_frame_rate);
	if (st->r_frame_rate.num > 0 && st->r_frame_rate.den > 0)
		return (double)decoded_idx / av_q2d(st->r_frame_rate);
	return (double)decoded_idx;
}

static int64_t
count_decodable_frames(AVFormatContext *fmt_ctx, int video_idx, AVCodecContext *dec_ctx, AVPacket *pkt, AVFrame *frame)
{
	int64_t count = 0;
	int eof_sent = 0;
	int done = 0;
	int ret;

	while (!done)
	{
		if (!eof_sent)
		{
			ret = av_read_frame(fmt_ctx, pkt);
			if (ret >= 0)
			{
				if (pkt->stream_index != video_idx)
				{
					av_packet_unref(pkt);
					continue;
				}
				ret = avcodec_send_packet(dec_ctx, pkt);
				av_packet_unref(pkt);
				if (ret < 0 && ret != AVERROR(EAGAIN))
					return -1;
			}
			else if (ret == AVERROR_EOF)
			{
				eof_sent = 1;
				ret = avcodec_send_packet(dec_ctx, NULL);
				if (ret < 0 && ret != AVERROR_EOF)
					return -1;
			}
			else
			{
				return -1;
			}
		}

		while (!done)
		{
			ret = avcodec_receive_frame(dec_ctx, frame);
			if (ret == AVERROR(EAGAIN))
			{
				if (eof_sent)
					done = 1;
				break;
			}
			if (ret == AVERROR_EOF)
			{
				done = 1;
				break;
			}
			if (ret < 0)
				return -1;
#ifdef AV_FRAME_FLAG_DISCARD
			if (!(frame->flags & AV_FRAME_FLAG_DISCARD))
				count++;
#else
			count++;
#endif
			av_frame_unref(frame);
		}
	}
	return count;
}

static void
cleanup_ffmpeg_state(FILE *fp,
		     AVFormatContext *fmt_ctx,
		     AVIOContext *avio_ctx,
		     AVCodecContext *dec_ctx,
		     AVPacket *pkt,
		     AVFrame *frame,
		     int64_t *indices)
{
	free(indices);
	if (frame)
		av_frame_free(&frame);
	if (pkt)
		av_packet_free(&pkt);
	if (dec_ctx)
		avcodec_free_context(&dec_ctx);
	if (fmt_ctx)
		avformat_close_input(&fmt_ctx);
	if (avio_ctx)
	{
		av_freep(&avio_ctx->buffer);
		avio_context_free(&avio_ctx);
	}
	if (fp)
		fclose(fp);
}

int
rtloader_video_process_source(const rtloader_video_source *src,
			      const rtloader_video_options *opts,
			      rtloader_video_frame_cb cb,
			      void *userdata,
			      int *frames_emitted_out)
{
	FILE *fp = NULL;
	video_avio_ctx bio;
	unsigned char *avio_buf = NULL;
	AVIOContext *avio_ctx = NULL;
	AVFormatContext *fmt_ctx = NULL;
	AVCodecContext *dec_ctx = NULL;
	const AVCodec *codec = NULL;
	AVStream *st = NULL;
	AVPacket *pkt = NULL;
	AVFrame *frame = NULL;
	int64_t *indices = NULL;
	size_t n_indices = 0;
	size_t next_sel = 0;
	int use_indices = 0;
	int use_fps = 0;
	double target_fps = 0.0;
	double next_pts = 0.0;
	int pts_init = 0;
	int video_idx = -1;
	int base_rot_cw = 0;
	int base_flip_h = 0;
	int64_t decoded_idx = 0;
	int emitted = 0;
	int ret;
	int eof_sent = 0;
	int ok = 0;
	int aborted = 0;

	if (frames_emitted_out)
		*frames_emitted_out = 0;
	if (!src || !cb || src->length == 0)
		return 0;

	fp = fopen(src->path, "rb");
	if (!fp)
	{
		rterror("Could not open video source: %s", src->path);
		return 0;
	}
	if (!file_seek_u64(fp, src->offset))
	{
		rterror("Could not seek to video offset in: %s", src->path);
		fclose(fp);
		return 0;
	}

	bio.fp = fp;
	bio.base_offset = src->offset;
	bio.size = src->length;
	bio.pos = 0;

	avio_buf = av_malloc(AVIO_BUF_BYTES);
	if (!avio_buf)
	{
		rterror("Could not allocate AVIO buffer");
		fclose(fp);
		return 0;
	}
	avio_ctx = avio_alloc_context(avio_buf, AVIO_BUF_BYTES, 0, &bio, video_avio_read, NULL, video_avio_seek);
	if (!avio_ctx)
	{
		av_free(avio_buf);
		rterror("Could not allocate AVIO context");
		fclose(fp);
		return 0;
	}

	fmt_ctx = avformat_alloc_context();
	if (!fmt_ctx)
	{
		rterror("Could not allocate AVFormatContext");
		cleanup_ffmpeg_state(fp, NULL, avio_ctx, NULL, NULL, NULL, NULL);
		return 0;
	}
	fmt_ctx->pb = avio_ctx;
	fmt_ctx->flags |= AVFMT_FLAG_CUSTOM_IO;

	ret = avformat_open_input(&fmt_ctx, NULL, NULL, NULL);
	if (ret < 0)
	{
		rterror("Could not open video container: %s", src->path);
		cleanup_ffmpeg_state(fp, NULL, avio_ctx, NULL, NULL, NULL, NULL);
		return 0;
	}
	if (avformat_find_stream_info(fmt_ctx, NULL) < 0)
	{
		rterror("Could not inspect video streams: %s", src->path);
		cleanup_ffmpeg_state(fp, fmt_ctx, avio_ctx, NULL, NULL, NULL, NULL);
		return 0;
	}

	video_idx = av_find_best_stream(fmt_ctx, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
	if (video_idx < 0 || !codec)
	{
		rterror("No decodable video stream found in: %s", src->path);
		cleanup_ffmpeg_state(fp, fmt_ctx, avio_ctx, NULL, NULL, NULL, NULL);
		return 0;
	}

	st = fmt_ctx->streams[video_idx];
	stream_transform(st, &base_rot_cw, &base_flip_h);

	pkt = av_packet_alloc();
	frame = av_frame_alloc();
	if (!pkt || !frame)
	{
		rterror("Could not allocate AVPacket/AVFrame");
		cleanup_ffmpeg_state(fp, fmt_ctx, avio_ctx, NULL, pkt, frame, NULL);
		return 0;
	}

	dec_ctx = avcodec_alloc_context3(codec);
	if (!dec_ctx)
	{
		rterror("Could not allocate AVCodecContext");
		cleanup_ffmpeg_state(fp, fmt_ctx, avio_ctx, NULL, pkt, frame, NULL);
		return 0;
	}
	if (avcodec_parameters_to_context(dec_ctx, st->codecpar) < 0)
	{
		rterror("Could not copy video codec parameters");
		cleanup_ffmpeg_state(fp, fmt_ctx, avio_ctx, dec_ctx, pkt, frame, NULL);
		return 0;
	}
	if (avcodec_open2(dec_ctx, codec, NULL) < 0)
	{
		rterror("Could not open video decoder");
		cleanup_ffmpeg_state(fp, fmt_ctx, avio_ctx, dec_ctx, pkt, frame, NULL);
		return 0;
	}

	if (opts && opts->fps > 0.0)
	{
		use_fps = 1;
		target_fps = opts->fps;
	}
	else if (opts && opts->max_frames > 0)
	{
		/* Count actual non-discarded decoded frames so edit-list pre-roll and
		 * container nb_frames mismatches never skew evenly-spaced sampling. */
		int64_t total_frames = count_decodable_frames(fmt_ctx, video_idx, dec_ctx, pkt, frame);
		if (total_frames <= 0)
		{
			rterror("No video frames found in: %s", src->path);
			cleanup_ffmpeg_state(fp, fmt_ctx, avio_ctx, dec_ctx, pkt, frame, NULL);
			return 0;
		}
		{
			int64_t seek_ts = (st->start_time != AV_NOPTS_VALUE) ? st->start_time : 0;
			if (av_seek_frame(fmt_ctx, video_idx, seek_ts, AVSEEK_FLAG_BACKWARD) < 0 &&
			    (seek_ts == 0 || av_seek_frame(fmt_ctx, video_idx, 0, AVSEEK_FLAG_BACKWARD) < 0))
			{
				rterror("Could not rewind video stream after counting frames: %s", src->path);
				cleanup_ffmpeg_state(fp, fmt_ctx, avio_ctx, dec_ctx, pkt, frame, NULL);
				return 0;
			}
		}
		avcodec_flush_buffers(dec_ctx);
		if (!rtloader_video_frame_indices(total_frames, opts->max_frames, &indices, &n_indices))
		{
			rterror("Could not compute sampled frame indices for: %s", src->path);
			cleanup_ffmpeg_state(fp, fmt_ctx, avio_ctx, dec_ctx, pkt, frame, NULL);
			return 0;
		}
		use_indices = 1;
	}

	while (!aborted)
	{
		if (!eof_sent)
		{
			ret = av_read_frame(fmt_ctx, pkt);
			if (ret >= 0)
			{
				if (pkt->stream_index != video_idx)
				{
					av_packet_unref(pkt);
					continue;
				}
				ret = avcodec_send_packet(dec_ctx, pkt);
				av_packet_unref(pkt);
				if (ret < 0 && ret != AVERROR(EAGAIN))
				{
					rterror("Failed to send packet to video decoder");
					aborted = 1;
					break;
				}
			}
			else if (ret == AVERROR_EOF)
			{
				eof_sent = 1;
				ret = avcodec_send_packet(dec_ctx, NULL);
				if (ret < 0 && ret != AVERROR_EOF)
				{
					rterror("Failed to flush video decoder");
					aborted = 1;
					break;
				}
			}
			else
			{
				rterror("Failed to read packet from video stream");
				aborted = 1;
				break;
			}
		}

		while (!aborted)
		{
			ret = avcodec_receive_frame(dec_ctx, frame);
			if (ret == AVERROR(EAGAIN))
			{
				if (eof_sent)
					aborted = 2; /* done */
				break;
			}
			if (ret == AVERROR_EOF)
			{
				aborted = 2; /* done */
				break;
			}
			if (ret < 0)
			{
				rterror("Failed to decode video frame");
				aborted = 1;
				break;
			}

#ifdef AV_FRAME_FLAG_DISCARD
			if (frame->flags & AV_FRAME_FLAG_DISCARD)
			{
				av_frame_unref(frame);
				continue;
			}
#endif
			{
				int emit = 1;
				if (use_indices)
				{
					emit = 0;
					if (next_sel < n_indices && decoded_idx == indices[next_sel])
					{
						emit = 1;
						next_sel++;
					}
				}
				else if (use_fps)
				{
					double pts_sec = frame_pts_seconds(frame, st, decoded_idx);
					emit =
					    rtloader_video_should_emit_pts(pts_sec, target_fps, &next_pts, &pts_init);
				}

				decoded_idx++;
				if (emit)
				{
					emitted++;
					if (!emit_frame_as_mem_dataset(
						frame, base_rot_cw, base_flip_h, emitted, cb, userdata))
					{
						av_frame_unref(frame);
						aborted = 1;
						break;
					}
				}
			}
			av_frame_unref(frame);

			if (use_indices && next_sel >= n_indices)
			{
				aborted = 2; /* all requested frames emitted */
				break;
			}
		}
	}

	ok = (aborted != 1 && emitted > 0);
	if (aborted != 1 && emitted == 0)
		rterror("No frames decoded from video source: %s", src->path);
	if (frames_emitted_out)
		*frames_emitted_out = emitted;

	cleanup_ffmpeg_state(fp, fmt_ctx, avio_ctx, dec_ctx, pkt, frame, indices);
	return ok;
}

int
rtloader_video_process_standalone(const char *path,
				  const rtloader_video_options *opts,
				  rtloader_video_frame_cb cb,
				  void *userdata,
				  int *frames_emitted_out)
{
	rtloader_video_source src;
	uint64_t sz = 0;
	size_t plen;

	if (!path || !stat_regular_file_size(path, &sz))
	{
		rterror("Could not open video file: %s", path ? path : "(null)");
		return 0;
	}
	plen = strlen(path);
	if (plen + 1 > sizeof(src.path))
	{
		rterror("Video path exceeds maximum length: %s", path);
		return 0;
	}
	memset(&src, 0, sizeof(src));
	memcpy(src.path, path, plen + 1);
	src.offset = 0;
	src.length = sz;
	src.is_standalone = 1;
	return rtloader_video_process_source(&src, opts, cb, userdata, frames_emitted_out);
}

#else /* !HAVE_FFMPEG */

int
rtloader_video_can_open(const char *path)
{
	(void)path;
	return 0;
}

int
rtloader_video_process_source(const rtloader_video_source *src,
			      const rtloader_video_options *opts,
			      rtloader_video_frame_cb cb,
			      void *userdata,
			      int *frames_emitted_out)
{
	(void)src;
	(void)opts;
	(void)cb;
	(void)userdata;
	if (frames_emitted_out)
		*frames_emitted_out = 0;
	rterror("Video and --motion-frames support requires FFmpeg (rebuild with --with-ffmpeg)");
	return 0;
}

int
rtloader_video_process_standalone(const char *path,
				  const rtloader_video_options *opts,
				  rtloader_video_frame_cb cb,
				  void *userdata,
				  int *frames_emitted_out)
{
	(void)path;
	(void)opts;
	(void)cb;
	(void)userdata;
	if (frames_emitted_out)
		*frames_emitted_out = 0;
	rterror("Video and --motion-frames support requires FFmpeg (rebuild with --with-ffmpeg)");
	return 0;
}

#endif /* HAVE_FFMPEG */
#endif /* RTLOADER_VIDEO_PURE_ONLY */
