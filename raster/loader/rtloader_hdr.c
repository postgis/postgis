/**********************************************************************
 *
 * PostGIS Raster loader - Ultra HDR / ISO 21496-1 gain-map decoder
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#include "rtloader_hdr.h"
#include "rtloader_jpeg_pocs.h"

#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cpl_conv.h"
#include "cpl_minixml.h"
#include "cpl_string.h"
#include "cpl_vsi.h"
#include "librtcore.h"

#ifdef HAVE_LIBHEIF
#include <libheif/heif.h>
#endif

#ifdef ENABLE_NLS
#include <libintl.h>
#define _(String) gettext(String)
#else
#define _(String) String
#endif

#ifndef RT_MAX_ALLOC_SIZE
#define RT_MAX_ALLOC_SIZE 0x3fffffffUL
#endif

#define HDR_XMP_SIG "http://ns.adobe.com/xap/1.0/"
#define HDR_XMP_SIG_LEN 29 /* includes trailing NUL */
#define HDR_EXIF_SIG "Exif\0"
#define HDR_EXIF_SIG_LEN 6 /* includes two trailing NULs */
#define HDR_APPLE_MN_SIG "Apple iOS\0\0\1MM"
#define HDR_APPLE_MN_SIG_LEN 14
#define HDR_APPLE_AUX_TYPE "urn:com:apple:photo:2020:aux:hdrgainmap"
#define HDR_MPF_SIG "MPF"
#define HDR_MPF_SIG_LEN 4 /* includes trailing NUL */
#define HDR_ISO_SIG "urn:iso:std:iso:ts:21496:-1"
#define HDR_ISO_SIG_LEN 28 /* includes trailing NUL */
#define HDR_ICC_SIG "ICC_PROFILE"
#define HDR_ICC_SIG_LEN 12 /* includes trailing NUL */

#define HDR_URI_HDRGM "http://ns.adobe.com/hdr-gain-map/1.0/"
#define HDR_URI_APPLE_HDRGM "http://ns.apple.com/HDRGainMap/1.0/"
#define HDR_URI_CONTAINER "http://ns.google.com/photos/1.0/container/"
#define HDR_URI_ITEM "http://ns.google.com/photos/1.0/container/item/"
#define HDR_URI_RDF "http://www.w3.org/1999/02/22-rdf-syntax-ns#"

#define HDR_EDGE_GUIDE_SIGMA 0.08
#define HDR_EDGE_WEIGHT_EPS 1e-12
#define HDR_MAX_LOG_GAIN 64.0
#define HDR_MAX_NS_BINDINGS 32

typedef struct {
	char prefix[64];
	char uri[160];
} hdr_ns_binding;

typedef struct {
	hdr_ns_binding items[HDR_MAX_NS_BINDINGS];
	int count;
} hdr_ns_scope;

typedef struct {
	int has_mpf;
	const unsigned char *mpf_tiff;
	size_t mpf_tiff_len;
	size_t mpf_tiff_file_offset;
	int has_exif;
	const unsigned char *exif_tiff;
	size_t exif_tiff_len;
	int has_container;
	size_t primary_padding;
	size_t preceding_bytes;
	size_t container_gm_len;
	int has_trailing_items;
	size_t trailing_bytes;
	int has_xmp_meta;
	rt_hdr_metadata xmp_meta;
	int has_apple_meta;
	int apple_has_headroom;
	rt_hdr_metadata apple_meta;
	int has_iso_meta;
	int iso_min_version_unsupported;
	rt_hdr_metadata iso_meta;
	int has_icc;
	int icc_is_display_p3;
	size_t eoi_end; /* byte offset right after EOI FF D9, or 0 if not found */
} hdr_jpeg_scan;

static uint16_t
read_be16(const unsigned char *p)
{
	return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint16_t
read_u16(const unsigned char *p, int little_endian)
{
	if (little_endian)
		return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
	return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t
read_u32(const unsigned char *p, int little_endian)
{
	if (little_endian)
		return ((uint32_t)p[0]) | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | ((uint32_t)p[3]);
}

static int32_t
read_be_i32(const unsigned char *p)
{
	uint32_t u = read_u32(p, 0);
	int32_t s;
	memcpy(&s, &u, sizeof(s));
	return s;
}

/* Decode big-endian IEEE 754 binary32 via ldexp() without float bit-casting. */
static int
read_be_f32(const unsigned char *p, double *out)
{
	uint32_t u = read_u32(p, 0);
	int sign = (u & 0x80000000u) ? -1 : 1;
	int exp = (int)((u >> 23) & 0xFFu);
	uint32_t frac = u & 0x7FFFFFu;
	if (exp == 0xFF)
		return 0;
	if (exp == 0)
		*out = (double)sign * ldexp((double)frac, -149);
	else
		*out = (double)sign * ldexp((double)(frac | 0x800000u), exp - 150);
	return isfinite(*out);
}

static int
ascii_ieq_n(const char *a, const char *b, size_t n)
{
	size_t i;
	for (i = 0; i < n; i++)
	{
		if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
			return 0;
	}
	return 1;
}

static int
ascii_contains_ci(const char *haystack, size_t hlen, const char *needle)
{
	size_t nlen = strlen(needle);
	size_t i;
	if (nlen == 0 || hlen < nlen)
		return 0;
	for (i = 0; i <= hlen - nlen; i++)
	{
		if (ascii_ieq_n(haystack + i, needle, nlen))
			return 1;
	}
	return 0;
}

static int
icc_desc_matches_p3(const char *txt, size_t len)
{
	return ascii_contains_ci(txt, len, "Display P3") || ascii_contains_ci(txt, len, "DCI-P3 D65") ||
	       ascii_contains_ci(txt, len, "EG 432-1");
}

int
rtloader_hdr_icc_is_display_p3(const unsigned char *icc, size_t icc_len)
{
	uint32_t tag_count, i;
	int desc_p3 = 0;
	int have_r = 0, have_g = 0, have_b = 0;
	double rxyz[3] = {0.0, 0.0, 0.0};
	double gxyz[3] = {0.0, 0.0, 0.0};
	double bxyz[3] = {0.0, 0.0, 0.0};
	static const double p3_r[3] = {0.51512, 0.24120, -0.00105};
	static const double p3_g[3] = {0.29198, 0.69225, 0.04189};
	static const double p3_b[3] = {0.15710, 0.06657, 0.78407};
	static const double tol = 0.005;

	if (!icc || icc_len < 132u)
		return 0;
	if (memcmp(icc + 36, "acsp", 4) != 0)
		return 0;
	if (memcmp(icc + 16, "RGB ", 4) != 0)
		return 0;

	tag_count = read_u32(icc + 128, 0);
	if (tag_count > (uint32_t)((icc_len - 132u) / 12u))
		tag_count = (uint32_t)((icc_len - 132u) / 12u);
	if (tag_count > 256u)
		tag_count = 256u;

	for (i = 0; i < tag_count; i++)
	{
		const unsigned char *ent = icc + 132u + (size_t)i * 12u;
		uint32_t toff = read_u32(ent + 4, 0);
		uint32_t tlen = read_u32(ent + 8, 0);
		const unsigned char *td;
		if ((size_t)toff > icc_len || (size_t)tlen > icc_len - (size_t)toff || tlen < 8u)
			continue;
		td = icc + toff;

		if (!desc_p3 && memcmp(ent, "desc", 4) == 0)
		{
			if (memcmp(td, "desc", 4) == 0 && tlen >= 12u)
			{
				uint32_t alen = read_u32(td + 8, 0);
				if (alen > tlen - 12u)
					alen = tlen - 12u;
				if (icc_desc_matches_p3((const char *)(td + 12), (size_t)alen))
					desc_p3 = 1;
			}
			else if (memcmp(td, "mluc", 4) == 0 && tlen >= 16u)
			{
				uint32_t nrec = read_u32(td + 8, 0);
				uint32_t rsize = read_u32(td + 12, 0);
				uint32_t r;
				if (rsize >= 12u)
				{
					if (nrec > 16u)
						nrec = 16u;
					for (r = 0; r < nrec && !desc_p3; r++)
					{
						size_t ro = 16u + (size_t)r * (size_t)rsize;
						uint32_t slen, soff;
						char ascii[256];
						size_t pairs, k;
						if (ro > tlen || tlen - ro < 12u)
							break;
						slen = read_u32(td + ro + 4, 0);
						soff = read_u32(td + ro + 8, 0);
						if ((size_t)soff > tlen || (size_t)slen > tlen - (size_t)soff)
							continue;
						pairs = (size_t)slen / 2u;
						if (pairs > sizeof(ascii))
							pairs = sizeof(ascii);
						for (k = 0; k < pairs; k++)
						{
							unsigned char hi = td[soff + k * 2u];
							unsigned char lo = td[soff + k * 2u + 1u];
							ascii[k] = (hi == 0u && lo >= 0x20u && lo < 0x7Fu) ? (char)lo : ' ';
						}
						if (icc_desc_matches_p3(ascii, pairs))
							desc_p3 = 1;
					}
				}
			}
		}
		else if (memcmp(td, "XYZ ", 4) == 0 && tlen >= 20u)
		{
			double xyz[3];
			int j;
			for (j = 0; j < 3; j++)
				xyz[j] = (double)read_be_i32(td + 8u + (size_t)j * 4u) / 65536.0;
			if (memcmp(ent, "rXYZ", 4) == 0)
			{
				memcpy(rxyz, xyz, sizeof(rxyz));
				have_r = 1;
			}
			else if (memcmp(ent, "gXYZ", 4) == 0)
			{
				memcpy(gxyz, xyz, sizeof(gxyz));
				have_g = 1;
			}
			else if (memcmp(ent, "bXYZ", 4) == 0)
			{
				memcpy(bxyz, xyz, sizeof(bxyz));
				have_b = 1;
			}
		}
	}

	if (desc_p3)
		return 1;
	if (have_r && have_g && have_b)
	{
		int j;
		for (j = 0; j < 3; j++)
		{
			if (fabs(rxyz[j] - p3_r[j]) > tol || fabs(gxyz[j] - p3_g[j]) > tol ||
			    fabs(bxyz[j] - p3_b[j]) > tol)
				return 0;
		}
		return 1;
	}
	return 0;
}

void
rtloader_hdr_display_p3_to_srgb(double r, double g, double b,
				double *out_r, double *out_g, double *out_b)
{
	*out_r = 1.2249401 * r - 0.2249402 * g;
	*out_g = -0.0420569 * r + 1.0420571 * g;
	*out_b = -0.0196376 * r - 0.0786361 * g + 1.0982736 * b;
}

static int
parse_double_str(const char *s, double *out)
{
	const char *start = s;
	const char *end;
	char buf[128];
	char *endp;
	size_t n;
	double val;

	if (!s)
		return 0;
	while (*start && isspace((unsigned char)*start))
		start++;
	end = start + strlen(start);
	while (end > start && isspace((unsigned char)end[-1]))
		end--;
	n = (size_t)(end - start);
	if (n == 0 || n >= sizeof(buf))
		return 0;
	memcpy(buf, start, n);
	buf[n] = '\0';

	errno = 0;
	val = strtod(buf, &endp);
	if (endp != buf + n || errno == ERANGE || !isfinite(val))
		return 0;
	*out = val;
	return 1;
}

static int
parse_size_str(const char *s, size_t *out)
{
	const char *start = s;
	const char *end;
	char buf[64];
	char *endp;
	size_t n;
	unsigned long long val;

	if (!s)
		return 0;
	while (*start && isspace((unsigned char)*start))
		start++;
	end = start + strlen(start);
	while (end > start && isspace((unsigned char)end[-1]))
		end--;
	n = (size_t)(end - start);
	if (n == 0 || n >= sizeof(buf))
		return 0;
	if (start[0] == '-' || start[0] == '+')
		return 0;
	memcpy(buf, start, n);
	buf[n] = '\0';

	errno = 0;
	val = strtoull(buf, &endp, 10);
	if (endp != buf + n || errno == ERANGE || val > (unsigned long long)SIZE_MAX)
		return 0;
	*out = (size_t)val;
	return 1;
}

static int
validate_metadata(const rt_hdr_metadata *meta, int is_xmp)
{
	int c;
	if (!meta)
		return 0;
	if (meta->is_apple_hdr)
	{
		if (!isfinite(meta->apple_headroom) || meta->apple_headroom < 1.0 ||
		    meta->apple_headroom > exp2(HDR_MAX_LOG_GAIN))
			return 0;
		return 1;
	}
	if (!isfinite(meta->hdr_capacity_min) || !isfinite(meta->hdr_capacity_max))
		return 0;
	if (meta->hdr_capacity_min >= meta->hdr_capacity_max)
		return 0;
	if (fabs(meta->hdr_capacity_min) > HDR_MAX_LOG_GAIN || fabs(meta->hdr_capacity_max) > HDR_MAX_LOG_GAIN)
		return 0;
	for (c = 0; c < 3; c++)
	{
		if (!isfinite(meta->gamma[c]) || meta->gamma[c] <= 0.0)
			return 0;
		if (!isfinite(meta->gain_map_min[c]) || !isfinite(meta->gain_map_max[c]))
			return 0;
		if (meta->gain_map_min[c] > meta->gain_map_max[c])
			return 0;
		if (fabs(meta->gain_map_min[c]) > HDR_MAX_LOG_GAIN || fabs(meta->gain_map_max[c]) > HDR_MAX_LOG_GAIN)
			return 0;
		if (!isfinite(meta->offset_sdr[c]) || !isfinite(meta->offset_hdr[c]))
			return 0;
		if (is_xmp && (meta->offset_sdr[c] < 0.0 || meta->offset_hdr[c] < 0.0))
			return 0;
	}
	return 1;
}

/* XML namespace-scope helpers built on GDAL's CPLParseXMLString (handles
 * comments, CDATA, entity decoding, and well-formedness with zero new deps). */
static void
ns_push_from_node(hdr_ns_scope *dst, const hdr_ns_scope *parent, const CPLXMLNode *node)
{
	const CPLXMLNode *child;
	*dst = *parent;
	for (child = node->psChild; child; child = child->psNext)
	{
		const char *prefix;
		size_t plen;
		size_t ulen;
		int i;
		if (child->eType != CXT_Attribute || !child->pszValue || !child->psChild ||
		    child->psChild->eType != CXT_Text || !child->psChild->pszValue)
			continue;
		if (strncmp(child->pszValue, "xmlns:", 6) != 0)
			continue;
		prefix = child->pszValue + 6;
		plen = strlen(prefix);
		ulen = strlen(child->psChild->pszValue);
		if (plen == 0 || plen >= sizeof(dst->items[0].prefix) || ulen >= sizeof(dst->items[0].uri))
			continue;
		for (i = 0; i < dst->count; i++)
		{
			if (strcmp(dst->items[i].prefix, prefix) == 0)
			{
				memcpy(dst->items[i].uri, child->psChild->pszValue, ulen + 1);
				break;
			}
		}
		if (i == dst->count && dst->count < HDR_MAX_NS_BINDINGS)
		{
			memcpy(dst->items[dst->count].prefix, prefix, plen + 1);
			memcpy(dst->items[dst->count].uri, child->psChild->pszValue, ulen + 1);
			dst->count++;
		}
	}
}

static int
ns_name_matches(const hdr_ns_scope *ns, const char *qname, const char *uri, const char *local)
{
	const char *colon;
	size_t plen;
	int i;
	if (!qname)
		return 0;
	colon = strchr(qname, ':');
	if (!colon)
		return 0;
	if (strcmp(colon + 1, local) != 0)
		return 0;
	plen = (size_t)(colon - qname);
	for (i = 0; i < ns->count; i++)
	{
		if (strlen(ns->items[i].prefix) == plen && memcmp(ns->items[i].prefix, qname, plen) == 0)
			return strcmp(ns->items[i].uri, uri) == 0;
	}
	return 0;
}

static const char *
xml_node_text(const CPLXMLNode *node)
{
	const CPLXMLNode *child;
	if (!node)
		return NULL;
	for (child = node->psChild; child; child = child->psNext)
	{
		if (child->eType == CXT_Text && child->pszValue)
			return child->pszValue;
	}
	return NULL;
}

static CPLXMLNode *
parse_xmp_xml(const char *xml, size_t len)
{
	char *copy;
	CPLXMLNode *root;
	size_t n;

	if (!xml || len == 0 || len > RT_MAX_ALLOC_SIZE)
		return NULL;
	/* Stop at first NUL byte if XMP packet is padded. */
	n = 0;
	while (n < len && xml[n] != '\0')
		n++;
	if (n == 0)
		return NULL;
	copy = (char *)rtalloc(n + 1);
	if (!copy)
		return NULL;
	memcpy(copy, xml, n);
	copy[n] = '\0';
	root = CPLParseXMLString(copy);
	rtdealloc(copy);
	return root;
}

static int
parse_rdf_seq_doubles(const CPLXMLNode *elem, const hdr_ns_scope *parent_ns, double vals[3], int *is_multi)
{
	hdr_ns_scope ns;
	const CPLXMLNode *child;
	const char *txt;
	double v;

	ns_push_from_node(&ns, parent_ns, elem);
	for (child = elem->psChild; child; child = child->psNext)
	{
		if (child->eType == CXT_Element && ns_name_matches(&ns, child->pszValue, HDR_URI_RDF, "Seq"))
		{
			hdr_ns_scope seq_ns;
			const CPLXMLNode *li;
			int count = 0;
			ns_push_from_node(&seq_ns, &ns, child);
			for (li = child->psChild; li; li = li->psNext)
			{
				if (li->eType != CXT_Element || !ns_name_matches(&seq_ns, li->pszValue, HDR_URI_RDF, "li"))
					continue;
				if (count < 3)
				{
					txt = xml_node_text(li);
					if (!parse_double_str(txt, &vals[count]))
						return -1;
				}
				count++;
			}
			if (count == 1)
			{
				vals[1] = vals[2] = vals[0];
				return 1;
			}
			if (count == 3)
			{
				if (is_multi)
					*is_multi = 1;
				return 1;
			}
			return -1;
		}
	}

	txt = xml_node_text(elem);
	if (!parse_double_str(txt, &v))
		return -1;
	vals[0] = vals[1] = vals[2] = v;
	return 1;
}

typedef struct {
	rt_hdr_metadata parsed;
	int found_version;
	int bad_version;
	int has_max;
	int has_cap_max;
	int error;
} hdrgm_walk_state;

static void
walk_hdrgm_node(const CPLXMLNode *node, const hdr_ns_scope *parent_ns, hdrgm_walk_state *st)
{
	hdr_ns_scope ns;
	const CPLXMLNode *child;

	if (!node || node->eType != CXT_Element || st->error)
		return;
	ns_push_from_node(&ns, parent_ns, node);

	for (child = node->psChild; child; child = child->psNext)
	{
		const char *val;
		if (child->eType == CXT_Attribute && child->pszValue)
		{
			val = (child->psChild && child->psChild->eType == CXT_Text) ? child->psChild->pszValue : NULL;
			if (ns_name_matches(&ns, child->pszValue, HDR_URI_HDRGM, "Version"))
			{
				st->found_version = 1;
				if (!val || strcmp(val, "1.0") != 0)
					st->bad_version = 1;
			}
			else if (ns_name_matches(&ns, child->pszValue, HDR_URI_HDRGM, "GainMapMax"))
			{
				double v;
				if (!parse_double_str(val, &v))
					st->error = 1;
				else
				{
					st->parsed.gain_map_max[0] = st->parsed.gain_map_max[1] =
					    st->parsed.gain_map_max[2] = v;
					st->has_max = 1;
				}
			}
			else if (ns_name_matches(&ns, child->pszValue, HDR_URI_HDRGM, "GainMapMin"))
			{
				double v;
				if (!parse_double_str(val, &v))
					st->error = 1;
				else
					st->parsed.gain_map_min[0] = st->parsed.gain_map_min[1] =
					    st->parsed.gain_map_min[2] = v;
			}
			else if (ns_name_matches(&ns, child->pszValue, HDR_URI_HDRGM, "Gamma"))
			{
				double v;
				if (!parse_double_str(val, &v) || v <= 0.0)
					st->error = 1;
				else
					st->parsed.gamma[0] = st->parsed.gamma[1] = st->parsed.gamma[2] = v;
			}
			else if (ns_name_matches(&ns, child->pszValue, HDR_URI_HDRGM, "OffsetSDR"))
			{
				double v;
				if (!parse_double_str(val, &v))
					st->error = 1;
				else
					st->parsed.offset_sdr[0] = st->parsed.offset_sdr[1] = st->parsed.offset_sdr[2] = v;
			}
			else if (ns_name_matches(&ns, child->pszValue, HDR_URI_HDRGM, "OffsetHDR"))
			{
				double v;
				if (!parse_double_str(val, &v))
					st->error = 1;
				else
					st->parsed.offset_hdr[0] = st->parsed.offset_hdr[1] = st->parsed.offset_hdr[2] = v;
			}
			else if (ns_name_matches(&ns, child->pszValue, HDR_URI_HDRGM, "HDRCapacityMin"))
			{
				double v;
				if (!parse_double_str(val, &v))
					st->error = 1;
				else
					st->parsed.hdr_capacity_min = v;
			}
			else if (ns_name_matches(&ns, child->pszValue, HDR_URI_HDRGM, "HDRCapacityMax"))
			{
				double v;
				if (!parse_double_str(val, &v))
					st->error = 1;
				else
				{
					st->parsed.hdr_capacity_max = v;
					st->has_cap_max = 1;
				}
			}
			else if (ns_name_matches(&ns, child->pszValue, HDR_URI_HDRGM, "BaseRenditionIsHDR"))
			{
				size_t blen = val ? strlen(val) : 0;
				while (val && *val && isspace((unsigned char)*val))
				{
					val++;
					blen--;
				}
				while (blen > 0 && isspace((unsigned char)val[blen - 1]))
					blen--;
				if (blen == 4 && ascii_ieq_n(val, "true", 4))
					st->parsed.base_rendition_is_hdr = 1;
				else if (blen == 1 && val[0] == '1')
					st->parsed.base_rendition_is_hdr = 1;
				else if (blen == 5 && ascii_ieq_n(val, "false", 5))
					st->parsed.base_rendition_is_hdr = 0;
				else if (blen == 1 && val[0] == '0')
					st->parsed.base_rendition_is_hdr = 0;
				else
					st->error = 1;
			}
		}
		else if (child->eType == CXT_Element && child->pszValue)
		{
			hdr_ns_scope child_ns;
			ns_push_from_node(&child_ns, &ns, child);
			if (ns_name_matches(&child_ns, child->pszValue, HDR_URI_HDRGM, "Version"))
			{
				val = xml_node_text(child);
				st->found_version = 1;
				if (!val || strcmp(val, "1.0") != 0)
					st->bad_version = 1;
			}
			else if (ns_name_matches(&child_ns, child->pszValue, HDR_URI_HDRGM, "GainMapMax"))
			{
				if (parse_rdf_seq_doubles(child, &child_ns, st->parsed.gain_map_max, &st->parsed.is_multichannel) != 1)
					st->error = 1;
				else
					st->has_max = 1;
			}
			else if (ns_name_matches(&child_ns, child->pszValue, HDR_URI_HDRGM, "GainMapMin"))
			{
				if (parse_rdf_seq_doubles(child, &child_ns, st->parsed.gain_map_min, &st->parsed.is_multichannel) != 1)
					st->error = 1;
			}
			else if (ns_name_matches(&child_ns, child->pszValue, HDR_URI_HDRGM, "Gamma"))
			{
				if (parse_rdf_seq_doubles(child, &child_ns, st->parsed.gamma, &st->parsed.is_multichannel) != 1)
					st->error = 1;
			}
			else if (ns_name_matches(&child_ns, child->pszValue, HDR_URI_HDRGM, "OffsetSDR"))
			{
				if (parse_rdf_seq_doubles(child, &child_ns, st->parsed.offset_sdr, &st->parsed.is_multichannel) != 1)
					st->error = 1;
			}
			else if (ns_name_matches(&child_ns, child->pszValue, HDR_URI_HDRGM, "OffsetHDR"))
			{
				if (parse_rdf_seq_doubles(child, &child_ns, st->parsed.offset_hdr, &st->parsed.is_multichannel) != 1)
					st->error = 1;
			}
			else if (ns_name_matches(&child_ns, child->pszValue, HDR_URI_HDRGM, "HDRCapacityMin"))
			{
				double tmp[3];
				if (parse_rdf_seq_doubles(child, &child_ns, tmp, NULL) != 1)
					st->error = 1;
				else
					st->parsed.hdr_capacity_min = tmp[0];
			}
			else if (ns_name_matches(&child_ns, child->pszValue, HDR_URI_HDRGM, "HDRCapacityMax"))
			{
				double tmp[3];
				if (parse_rdf_seq_doubles(child, &child_ns, tmp, NULL) != 1)
					st->error = 1;
				else
				{
					st->parsed.hdr_capacity_max = tmp[0];
					st->has_cap_max = 1;
				}
			}
			else if (ns_name_matches(&child_ns, child->pszValue, HDR_URI_HDRGM, "BaseRenditionIsHDR"))
			{
				size_t blen;
				val = xml_node_text(child);
				blen = val ? strlen(val) : 0;
				while (val && *val && isspace((unsigned char)*val))
				{
					val++;
					blen--;
				}
				while (blen > 0 && isspace((unsigned char)val[blen - 1]))
					blen--;
				if (blen == 4 && ascii_ieq_n(val, "true", 4))
					st->parsed.base_rendition_is_hdr = 1;
				else if (blen == 1 && val[0] == '1')
					st->parsed.base_rendition_is_hdr = 1;
				else if (blen == 5 && ascii_ieq_n(val, "false", 5))
					st->parsed.base_rendition_is_hdr = 0;
				else if (blen == 1 && val[0] == '0')
					st->parsed.base_rendition_is_hdr = 0;
				else
					st->error = 1;
			}
			else
			{
				walk_hdrgm_node(child, &ns, st);
			}
		}
		if (st->error)
			return;
	}
}

void
rtloader_hdr_metadata_init(rt_hdr_metadata *meta)
{
	int c;
	memset(meta, 0, sizeof(*meta));
	meta->use_base_color_space = 1;
	meta->apple_headroom = 1.0;
	for (c = 0; c < 3; c++)
	{
		meta->gain_map_min[c] = 0.0;
		meta->gain_map_max[c] = 0.0;
		meta->gamma[c] = 1.0;
		meta->offset_sdr[c] = 1.0 / 64.0;
		meta->offset_hdr[c] = 1.0 / 64.0;
	}
	meta->hdr_capacity_min = 0.0;
	meta->hdr_capacity_max = 0.0;
}

typedef struct {
	int found_version;
	int has_headroom;
	double headroom;
	int error;
} apple_hdrgm_walk_state;

static void
walk_apple_hdrgm_node(const CPLXMLNode *node, const hdr_ns_scope *parent_ns, apple_hdrgm_walk_state *st)
{
	hdr_ns_scope ns;
	const CPLXMLNode *child;

	if (!node || node->eType != CXT_Element || st->error)
		return;
	ns_push_from_node(&ns, parent_ns, node);

	for (child = node->psChild; child; child = child->psNext)
	{
		const char *val;
		if (child->eType == CXT_Attribute && child->pszValue)
		{
			val = (child->psChild && child->psChild->eType == CXT_Text) ? child->psChild->pszValue : NULL;
			if (ns_name_matches(&ns, child->pszValue, HDR_URI_APPLE_HDRGM, "HDRGainMapVersion"))
			{
				if (val && val[0] != '\0')
					st->found_version = 1;
			}
			else if (ns_name_matches(&ns, child->pszValue, HDR_URI_APPLE_HDRGM, "HDRGainMapHeadroom"))
			{
				double v;
				if (!parse_double_str(val, &v) || v <= 0.0)
					st->error = 1;
				else
				{
					st->has_headroom = 1;
					st->headroom = (v < 1.0) ? 1.0 : v;
				}
			}
		}
		else if (child->eType == CXT_Element && child->pszValue)
		{
			hdr_ns_scope child_ns;
			ns_push_from_node(&child_ns, &ns, child);
			if (ns_name_matches(&child_ns, child->pszValue, HDR_URI_APPLE_HDRGM, "HDRGainMapVersion"))
			{
				val = xml_node_text(child);
				if (val && val[0] != '\0')
					st->found_version = 1;
			}
			else if (ns_name_matches(&child_ns, child->pszValue, HDR_URI_APPLE_HDRGM, "HDRGainMapHeadroom"))
			{
				double v;
				val = xml_node_text(child);
				if (!parse_double_str(val, &v) || v <= 0.0)
					st->error = 1;
				else
				{
					st->has_headroom = 1;
					st->headroom = (v < 1.0) ? 1.0 : v;
				}
			}
			else
			{
				walk_apple_hdrgm_node(child, &ns, st);
			}
		}
		if (st->error)
			return;
	}
}

int
rtloader_hdr_parse_xmp_apple_hdrgm(const char *xml, size_t len, rt_hdr_metadata *meta, int *has_headroom)
{
	CPLXMLNode *root;
	CPLXMLNode *cur;
	hdr_ns_scope empty_ns;
	apple_hdrgm_walk_state st;

	if (has_headroom)
		*has_headroom = 0;
	if (!xml || !meta || len == 0)
		return 0;

	root = parse_xmp_xml(xml, len);
	if (!root)
		return 0;

	memset(&empty_ns, 0, sizeof(empty_ns));
	memset(&st, 0, sizeof(st));

	for (cur = root; cur; cur = cur->psNext)
		walk_apple_hdrgm_node(cur, &empty_ns, &st);
	CPLDestroyXMLNode(root);

	if (st.error || (!st.found_version && !st.has_headroom))
		return 0;

	rtloader_hdr_metadata_init(meta);
	meta->has_gainmap = 1;
	meta->is_apple_hdr = 1;
	meta->apple_headroom = st.has_headroom ? st.headroom : 1.0;
	meta->hdr_capacity_min = 0.0;
	meta->hdr_capacity_max = log2(meta->apple_headroom);
	if (has_headroom)
		*has_headroom = st.has_headroom;
	return 1;
}

double
rtloader_hdr_apple_headroom_from_makernote(double maker33, double maker48)
{
	double stops;
	if (!isfinite(maker33) || !isfinite(maker48))
		return 1.0;
	if (maker33 < 1.0)
		stops = (maker48 <= 0.01) ? (-20.0 * maker48 + 1.8) : (-0.101 * maker48 + 1.601);
	else
		stops = (maker48 <= 0.01) ? (-70.0 * maker48 + 3.0) : (-0.303 * maker48 + 2.303);
	return (stops > 0.0) ? exp2(stops) : 1.0;
}

static int
read_apple_mn_scalar(const unsigned char *mn,
		     size_t mn_len,
		     const unsigned char *ent,
		     uint16_t type,
		     uint32_t count,
		     double *out)
{
	uint32_t val_or_off;
	if (count != 1)
		return 0;
	val_or_off = read_u32(ent + 8, 0);
	if (type == 10u) /* SRATIONAL */
	{
		int32_t num;
		int32_t den;
		if ((size_t)val_or_off > mn_len || mn_len - (size_t)val_or_off < 8u)
			return 0;
		num = read_be_i32(mn + val_or_off);
		den = read_be_i32(mn + val_or_off + 4);
		if (den == 0)
			return 0;
		*out = (double)num / (double)den;
		return isfinite(*out);
	}
	if (type == 5u) /* RATIONAL */
	{
		uint32_t num;
		uint32_t den;
		if ((size_t)val_or_off > mn_len || mn_len - (size_t)val_or_off < 8u)
			return 0;
		num = read_u32(mn + val_or_off, 0);
		den = read_u32(mn + val_or_off + 4, 0);
		if (den == 0)
			return 0;
		*out = (double)num / (double)den;
		return isfinite(*out);
	}
	if (type == 11u) /* FLOAT */
		return read_be_f32(ent + 8, out);
	return 0;
}

int
rtloader_hdr_parse_apple_makernote_exif(const unsigned char *exif_tiff,
					size_t tiff_len,
					double *maker33_out,
					double *maker48_out)
{
	int le;
	uint32_t ifd0_off, exif_ifd_off = 0;
	uint32_t mn_off = 0, mn_len = 0;
	uint16_t count, i;
	const unsigned char *mn;
	uint16_t mn_count;
	int have_33 = 0, have_48 = 0;
	double m33 = 0.0, m48 = 0.0;

	if (!exif_tiff || tiff_len < 8 || !maker33_out || !maker48_out)
		return 0;
	if (exif_tiff[0] == 'I' && exif_tiff[1] == 'I')
		le = 1;
	else if (exif_tiff[0] == 'M' && exif_tiff[1] == 'M')
		le = 0;
	else
		return 0;
	if (read_u16(exif_tiff + 2, le) != 0x002Au)
		return 0;

	ifd0_off = read_u32(exif_tiff + 4, le);
	if ((size_t)ifd0_off > tiff_len || tiff_len - (size_t)ifd0_off < 2u)
		return 0;
	count = read_u16(exif_tiff + ifd0_off, le);
	if ((size_t)count > (tiff_len - (size_t)ifd0_off - 2u) / 12u)
		return 0;

	for (i = 0; i < count; i++)
	{
		const unsigned char *ent = exif_tiff + ifd0_off + 2u + (size_t)i * 12u;
		uint16_t tag = read_u16(ent, le);
		uint16_t type = read_u16(ent + 2, le);
		uint32_t cnt = read_u32(ent + 4, le);
		if (tag == 0x8769u && type == 4u && cnt == 1u)
		{
			exif_ifd_off = read_u32(ent + 8, le);
			break;
		}
	}
	if (exif_ifd_off == 0 || (size_t)exif_ifd_off > tiff_len || tiff_len - (size_t)exif_ifd_off < 2u)
		return 0;

	count = read_u16(exif_tiff + exif_ifd_off, le);
	if ((size_t)count > (tiff_len - (size_t)exif_ifd_off - 2u) / 12u)
		return 0;
	for (i = 0; i < count; i++)
	{
		const unsigned char *ent = exif_tiff + exif_ifd_off + 2u + (size_t)i * 12u;
		uint16_t tag = read_u16(ent, le);
		uint16_t type = read_u16(ent + 2, le);
		uint32_t cnt = read_u32(ent + 4, le);
		if (tag == 0x927Cu && (type == 7u || type == 1u))
		{
			mn_len = cnt;
			mn_off = read_u32(ent + 8, le);
			break;
		}
	}
	if (mn_len < HDR_APPLE_MN_SIG_LEN + 2u || (size_t)mn_off > tiff_len ||
	    tiff_len - (size_t)mn_off < (size_t)mn_len)
		return 0;

	mn = exif_tiff + mn_off;
	if (memcmp(mn, HDR_APPLE_MN_SIG, HDR_APPLE_MN_SIG_LEN) != 0)
		return 0;

	mn_count = read_u16(mn + HDR_APPLE_MN_SIG_LEN, 0);
	if ((size_t)mn_count > ((size_t)mn_len - HDR_APPLE_MN_SIG_LEN - 2u) / 12u)
		return 0;
	for (i = 0; i < mn_count; i++)
	{
		const unsigned char *ent = mn + HDR_APPLE_MN_SIG_LEN + 2u + (size_t)i * 12u;
		uint16_t tag = read_u16(ent, 0);
		uint16_t type = read_u16(ent + 2, 0);
		uint32_t cnt = read_u32(ent + 4, 0);
		if (tag == 33u && read_apple_mn_scalar(mn, (size_t)mn_len, ent, type, cnt, &m33))
			have_33 = 1;
		else if (tag == 48u && read_apple_mn_scalar(mn, (size_t)mn_len, ent, type, cnt, &m48))
			have_48 = 1;
	}
	if (!have_33 || !have_48)
		return 0;

	*maker33_out = m33;
	*maker48_out = m48;
	return 1;
}

int
rtloader_hdr_parse_xmp_hdrgm(const char *xml, size_t len, rt_hdr_metadata *meta)
{
	CPLXMLNode *root;
	CPLXMLNode *cur;
	hdr_ns_scope empty_ns;
	hdrgm_walk_state st;

	if (!xml || !meta || len == 0)
		return 0;

	root = parse_xmp_xml(xml, len);
	if (!root)
		return -1;

	memset(&empty_ns, 0, sizeof(empty_ns));
	memset(&st, 0, sizeof(st));
	rtloader_hdr_metadata_init(&st.parsed);

	for (cur = root; cur; cur = cur->psNext)
		walk_hdrgm_node(cur, &empty_ns, &st);
	CPLDestroyXMLNode(root);

	if (st.error || st.bad_version)
		return -1;
	if (!st.has_max)
		return 0; /* Stub XMP (e.g. primary image carrying only hdrgm:Version) */
	if (!st.found_version || !st.has_cap_max)
		return -1; /* Version="1.0" and HDRCapacityMax are required in Ultra HDR XMP */
	if (!validate_metadata(&st.parsed, 1))
		return -1;

	st.parsed.has_gainmap = 1;
	st.parsed.is_iso_21496 = 0;
	*meta = st.parsed;
	return 1;
}

typedef struct {
	int found_dir;
	int found_gm;
	int seen_primary;
	int error;
	size_t primary_padding;
	size_t preceding_bytes;
	size_t gm_length;
	size_t trailing_bytes;
	int has_trailing;
} container_walk_state;

static void
read_container_item_attrs(const CPLXMLNode *node,
			  const hdr_ns_scope *ns,
			  const char **sem,
			  size_t *item_len,
			  size_t *item_pad,
			  int *error)
{
	const CPLXMLNode *ch;
	for (ch = node->psChild; ch; ch = ch->psNext)
	{
		if (ch->eType == CXT_Attribute && ch->pszValue)
		{
			const char *val = (ch->psChild && ch->psChild->eType == CXT_Text) ? ch->psChild->pszValue : NULL;
			if (ns_name_matches(ns, ch->pszValue, HDR_URI_ITEM, "Semantic"))
				*sem = val;
			else if (ns_name_matches(ns, ch->pszValue, HDR_URI_ITEM, "Length"))
			{
				if (!parse_size_str(val, item_len))
					*error = 1;
			}
			else if (ns_name_matches(ns, ch->pszValue, HDR_URI_ITEM, "Padding"))
			{
				if (!parse_size_str(val, item_pad))
					*error = 1;
			}
		}
		else if (ch->eType == CXT_Element && ns_name_matches(ns, ch->pszValue, HDR_URI_CONTAINER, "Item"))
		{
			hdr_ns_scope item_ns;
			ns_push_from_node(&item_ns, ns, ch);
			read_container_item_attrs(ch, &item_ns, sem, item_len, item_pad, error);
		}
	}
}

static void
walk_container_dir(const CPLXMLNode *node, const hdr_ns_scope *parent_ns, container_walk_state *st)
{
	hdr_ns_scope ns;
	const CPLXMLNode *child;

	if (!node || node->eType != CXT_Element || st->error || st->found_dir)
		return;
	ns_push_from_node(&ns, parent_ns, node);

	if (ns_name_matches(&ns, node->pszValue, HDR_URI_CONTAINER, "Directory"))
	{
		st->found_dir = 1;
		for (child = node->psChild; child; child = child->psNext)
		{
			if (child->eType == CXT_Element && ns_name_matches(&ns, child->pszValue, HDR_URI_RDF, "Seq"))
			{
				hdr_ns_scope seq_ns;
				const CPLXMLNode *li;
				ns_push_from_node(&seq_ns, &ns, child);
				for (li = child->psChild; li; li = li->psNext)
				{
					hdr_ns_scope li_ns;
					const char *sem = NULL;
					size_t item_len = 0;
					size_t item_pad = 0;
					if (li->eType != CXT_Element ||
					    !ns_name_matches(&seq_ns, li->pszValue, HDR_URI_RDF, "li"))
						continue;
					ns_push_from_node(&li_ns, &seq_ns, li);
					read_container_item_attrs(li, &li_ns, &sem, &item_len, &item_pad, &st->error);
					if (st->error)
						return;

					if (st->found_gm)
					{
						st->has_trailing = 1;
						if (!rt_util_size_add(&st->trailing_bytes, item_len, SIZE_MAX) ||
						    !rt_util_size_add(&st->trailing_bytes, item_pad, SIZE_MAX))
						{
							st->error = 1;
							return;
						}
					}
					else if (!st->seen_primary && sem && strcmp(sem, "Primary") == 0)
					{
						st->seen_primary = 1;
						st->primary_padding = item_pad;
					}
					else if (sem && strcmp(sem, "GainMap") == 0)
					{
						if (item_len == 0)
						{
							st->error = 1;
							return;
						}
						st->found_gm = 1;
						st->gm_length = item_len;
					}
					else
					{
						/* Secondary item appearing before GainMap. */
						if (!rt_util_size_add(&st->preceding_bytes, item_len, SIZE_MAX) ||
						    !rt_util_size_add(&st->preceding_bytes, item_pad, SIZE_MAX))
						{
							st->error = 1;
							return;
						}
					}
				}
			}
		}
		return;
	}

	for (child = node->psChild; child; child = child->psNext)
	{
		if (child->eType == CXT_Element)
			walk_container_dir(child, &ns, st);
	}
}

int
rtloader_hdr_parse_xmp_container(const char *xml,
				 size_t len,
				 size_t *primary_padding,
				 size_t *preceding_bytes,
				 size_t *gm_length,
				 size_t *trailing_bytes,
				 int *has_trailing)
{
	CPLXMLNode *root;
	CPLXMLNode *cur;
	hdr_ns_scope empty_ns;
	container_walk_state st;

	if (!xml || len == 0 || !gm_length)
		return 0;

	root = parse_xmp_xml(xml, len);
	if (!root)
		return 0;

	memset(&empty_ns, 0, sizeof(empty_ns));
	memset(&st, 0, sizeof(st));

	for (cur = root; cur; cur = cur->psNext)
		walk_container_dir(cur, &empty_ns, &st);
	CPLDestroyXMLNode(root);

	if (st.error || !st.found_gm)
		return 0;

	*gm_length = st.gm_length;
	if (primary_padding)
		*primary_padding = st.primary_padding;
	if (preceding_bytes)
		*preceding_bytes = st.preceding_bytes;
	if (trailing_bytes)
		*trailing_bytes = st.trailing_bytes;
	if (has_trailing)
		*has_trailing = st.has_trailing;
	return 1;
}

int
rtloader_hdr_parse_iso21496(const unsigned char *data, size_t len, rt_hdr_metadata *meta)
{
	uint16_t min_version;
	uint8_t flags;
	int is_multi;
	int use_base_cs;
	uint32_t channels;
	size_t need;
	uint32_t base_hr_n, base_hr_d;
	uint32_t alt_hr_n, alt_hr_d;
	double base_hr, alt_hr;
	size_t off;
	uint32_t c;
	rt_hdr_metadata parsed;

	if (!data || !meta || len < 5)
		return 0;

	min_version = read_be16(data);
	if (min_version != 0)
		return 0;

	flags = data[4];
	is_multi = (flags & 0x80u) != 0;
	use_base_cs = (flags & 0x40u) != 0;
	channels = is_multi ? 3u : 1u;

	/* Header (5) + 2 headrooms (16) + channels * 5 rationals (40 each). */
	need = 5u + 16u + (size_t)channels * 40u;
	if (len < need)
		return 0;

	rtloader_hdr_metadata_init(&parsed);
	parsed.is_iso_21496 = 1;
	parsed.is_multichannel = is_multi;
	parsed.use_base_color_space = use_base_cs;

	off = 5;
	base_hr_n = read_u32(data + off, 0);
	base_hr_d = read_u32(data + off + 4, 0);
	alt_hr_n = read_u32(data + off + 8, 0);
	alt_hr_d = read_u32(data + off + 12, 0);
	off += 16;

	if (base_hr_d == 0 || alt_hr_d == 0)
		return 0;
	base_hr = (double)base_hr_n / (double)base_hr_d;
	alt_hr = (double)alt_hr_n / (double)alt_hr_d;
	if (!isfinite(base_hr) || !isfinite(alt_hr))
		return 0;

	if (base_hr > alt_hr)
	{
		parsed.base_rendition_is_hdr = 1;
		parsed.hdr_capacity_min = alt_hr;
		parsed.hdr_capacity_max = base_hr;
	}
	else
	{
		parsed.base_rendition_is_hdr = 0;
		parsed.hdr_capacity_min = base_hr;
		parsed.hdr_capacity_max = alt_hr;
	}

	for (c = 0; c < channels; c++)
	{
		int32_t gm_min_n = read_be_i32(data + off);
		uint32_t gm_min_d = read_u32(data + off + 4, 0);
		int32_t gm_max_n = read_be_i32(data + off + 8);
		uint32_t gm_max_d = read_u32(data + off + 12, 0);
		uint32_t gamma_n = read_u32(data + off + 16, 0);
		uint32_t gamma_d = read_u32(data + off + 20, 0);
		int32_t base_off_n = read_be_i32(data + off + 24);
		uint32_t base_off_d = read_u32(data + off + 28, 0);
		int32_t alt_off_n = read_be_i32(data + off + 32);
		uint32_t alt_off_d = read_u32(data + off + 36, 0);
		double gm_min, gm_max, gm_gamma, base_off, alt_off;

		off += 40;
		if (gm_min_d == 0 || gm_max_d == 0 || gamma_d == 0 || gamma_n == 0 || base_off_d == 0 || alt_off_d == 0)
			return 0;

		gm_min = (double)gm_min_n / (double)gm_min_d;
		gm_max = (double)gm_max_n / (double)gm_max_d;
		gm_gamma = (double)gamma_n / (double)gamma_d;
		base_off = (double)base_off_n / (double)base_off_d;
		alt_off = (double)alt_off_n / (double)alt_off_d;
		if (!isfinite(gm_min) || !isfinite(gm_max) || !isfinite(gm_gamma) || gm_gamma <= 0.0 ||
		    !isfinite(base_off) || !isfinite(alt_off))
			return 0;

		parsed.gain_map_min[c] = gm_min;
		parsed.gain_map_max[c] = gm_max;
		parsed.gamma[c] = gm_gamma;
		if (parsed.base_rendition_is_hdr)
		{
			parsed.offset_hdr[c] = base_off;
			parsed.offset_sdr[c] = alt_off;
		}
		else
		{
			parsed.offset_sdr[c] = base_off;
			parsed.offset_hdr[c] = alt_off;
		}
	}

	if (!is_multi)
	{
		for (c = 1; c < 3; c++)
		{
			parsed.gain_map_min[c] = parsed.gain_map_min[0];
			parsed.gain_map_max[c] = parsed.gain_map_max[0];
			parsed.gamma[c] = parsed.gamma[0];
			parsed.offset_sdr[c] = parsed.offset_sdr[0];
			parsed.offset_hdr[c] = parsed.offset_hdr[0];
		}
	}

	if (!validate_metadata(&parsed, 0))
		return 0;

	parsed.has_gainmap = 1;
	*meta = parsed;
	return 1;
}

static int
is_valid_jpeg_slice(const unsigned char *buf, size_t total_len, size_t off, size_t slice_len, size_t min_off)
{
	if (off < min_off || off == 0 || slice_len < 4 || off >= total_len || slice_len > total_len - off)
		return 0;
	return buf[off] == 0xFF && buf[off + 1] == 0xD8 && buf[off + slice_len - 2] == 0xFF &&
	       buf[off + slice_len - 1] == 0xD9;
}

/* Scan a JPEG image's APP1/APP2 segments up to EOI, properly resuming marker
 * parsing between progressive interscan SOS segments. */
static int
scan_jpeg_headers(const unsigned char *buf, size_t len, int find_eoi, hdr_jpeg_scan *scan)
{
	size_t pos;
	const unsigned char *icc_chunks[32];
	size_t icc_lens[32];
	unsigned char icc_total = 0;
	size_t icc_seen = 0;
	size_t icc_sum = 0;
	int icc_multi_bad = 0;

	memset(scan, 0, sizeof(*scan));
	memset(icc_chunks, 0, sizeof(icc_chunks));
	memset(icc_lens, 0, sizeof(icc_lens));
	if (!buf || len < 4 || buf[0] != 0xFF || buf[1] != 0xD8)
		return 0;

	pos = 2;
	while (pos < len)
	{
		unsigned char marker;
		uint16_t seg_len;
		const unsigned char *payload;
		size_t payload_len;

		if (buf[pos] != 0xFF)
			return 0;
		while (pos < len && buf[pos] == 0xFF)
			pos++;
		if (pos >= len)
			return 0;
		marker = buf[pos++];

		if (marker == 0xD9) /* EOI */
		{
			scan->eoi_end = pos;
			return 1;
		}
		if (marker == 0x00 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7))
			continue;

		if (pos + 2 > len)
			return 0;
		seg_len = read_be16(buf + pos);
		if (seg_len < 2 || len - pos < (size_t)seg_len)
			return 0;

		if (marker == 0xDA) /* SOS: skip header, then scan entropy until next non-RST marker */
		{
			pos += (size_t)seg_len;
			if (!find_eoi)
				return 1;
			while (pos + 1 < len)
			{
				if (buf[pos] == 0xFF)
				{
					unsigned char next = buf[pos + 1];
					if (next == 0x00 || (next >= 0xD0 && next <= 0xD7))
					{
						pos += 2;
						continue;
					}
					if (next == 0xFF)
					{
						pos++;
						continue;
					}
					/* Resume marker loop (handles EOI and progressive interscan COM/DHT/DQT/SOS). */
					break;
				}
				pos++;
			}
			continue;
		}

		payload = buf + pos + 2;
		payload_len = (size_t)seg_len - 2;

		if (marker == 0xE1 && payload_len > HDR_EXIF_SIG_LEN + 8 &&
		    memcmp(payload, HDR_EXIF_SIG, HDR_EXIF_SIG_LEN) == 0)
		{
			if (!scan->has_exif)
			{
				scan->has_exif = 1;
				scan->exif_tiff = payload + HDR_EXIF_SIG_LEN;
				scan->exif_tiff_len = payload_len - HDR_EXIF_SIG_LEN;
			}
		}
		else if (marker == 0xE1 && payload_len > HDR_XMP_SIG_LEN &&
			 memcmp(payload, HDR_XMP_SIG, HDR_XMP_SIG_LEN) == 0)
		{
			const char *xml = (const char *)(payload + HDR_XMP_SIG_LEN);
			size_t xml_len = payload_len - HDR_XMP_SIG_LEN;
			size_t pri_pad = 0, prec = 0, gm_len = 0, trail = 0;
			int has_trail = 0;
			rt_hdr_metadata xm;
			int apple_has_hr = 0;

			if (!scan->has_container &&
			    rtloader_hdr_parse_xmp_container(xml, xml_len, &pri_pad, &prec, &gm_len, &trail, &has_trail))
			{
				scan->has_container = 1;
				scan->primary_padding = pri_pad;
				scan->preceding_bytes = prec;
				scan->container_gm_len = gm_len;
				scan->trailing_bytes = trail;
				scan->has_trailing_items = has_trail;
			}
			if (!scan->has_xmp_meta && rtloader_hdr_parse_xmp_hdrgm(xml, xml_len, &xm) == 1)
			{
				scan->has_xmp_meta = 1;
				scan->xmp_meta = xm;
			}
			if (!scan->has_apple_meta &&
			    rtloader_hdr_parse_xmp_apple_hdrgm(xml, xml_len, &xm, &apple_has_hr))
			{
				scan->has_apple_meta = 1;
				scan->apple_has_headroom = apple_has_hr;
				scan->apple_meta = xm;
			}
		}
		else if (marker == 0xE2 && payload_len > HDR_MPF_SIG_LEN &&
			 memcmp(payload, HDR_MPF_SIG, HDR_MPF_SIG_LEN) == 0)
		{
			if (!scan->has_mpf)
			{
				scan->has_mpf = 1;
				scan->mpf_tiff = payload + HDR_MPF_SIG_LEN;
				scan->mpf_tiff_len = payload_len - HDR_MPF_SIG_LEN;
				scan->mpf_tiff_file_offset = pos + 2 + HDR_MPF_SIG_LEN;
			}
		}
		else if (marker == 0xE2 && payload_len >= HDR_ISO_SIG_LEN + 4 &&
			 memcmp(payload, HDR_ISO_SIG, HDR_ISO_SIG_LEN) == 0)
		{
			const unsigned char *iso = payload + HDR_ISO_SIG_LEN;
			size_t iso_len = payload_len - HDR_ISO_SIG_LEN;
			if (read_be16(iso) != 0)
			{
				scan->iso_min_version_unsupported = 1;
			}
			else if (!scan->has_iso_meta && iso_len >= 5)
			{
				rt_hdr_metadata im;
				if (rtloader_hdr_parse_iso21496(iso, iso_len, &im))
				{
					scan->has_iso_meta = 1;
					scan->iso_meta = im;
				}
			}
		}
		else if (marker == 0xE2 && payload_len > HDR_ICC_SIG_LEN + 2 &&
			 memcmp(payload, HDR_ICC_SIG, HDR_ICC_SIG_LEN) == 0)
		{
			unsigned char seq = payload[HDR_ICC_SIG_LEN];
			unsigned char total = payload[HDR_ICC_SIG_LEN + 1];
			const unsigned char *chunk = payload + HDR_ICC_SIG_LEN + 2;
			size_t chunk_len = payload_len - (HDR_ICC_SIG_LEN + 2);
			scan->has_icc = 1;
			if (total == 1u && seq == 1u)
			{
				if (rtloader_hdr_icc_is_display_p3(chunk, chunk_len))
					scan->icc_is_display_p3 = 1;
			}
			else if (total >= 2u && total <= 32u && seq >= 1u && seq <= total && !icc_multi_bad)
			{
				if (icc_total == 0u)
					icc_total = total;
				if (icc_total != total || icc_chunks[seq - 1u] != NULL ||
				    chunk_len > 1048576u - icc_sum)
				{
					icc_multi_bad = 1;
				}
				else
				{
					icc_chunks[seq - 1u] = chunk;
					icc_lens[seq - 1u] = chunk_len;
					icc_sum += chunk_len;
					icc_seen++;
				}
			}
		}

		pos += (size_t)seg_len;
	}
	if (!scan->icc_is_display_p3 && !icc_multi_bad && icc_total >= 2u && icc_seen == (size_t)icc_total &&
	    icc_sum > 0u)
	{
		unsigned char *icc_buf = (unsigned char *)rtalloc(icc_sum);
		if (icc_buf)
		{
			size_t off = 0;
			unsigned char k;
			for (k = 0; k < icc_total; k++)
			{
				memcpy(icc_buf + off, icc_chunks[k], icc_lens[k]);
				off += icc_lens[k];
			}
			if (rtloader_hdr_icc_is_display_p3(icc_buf, icc_sum))
				scan->icc_is_display_p3 = 1;
			rtdealloc(icc_buf);
		}
	}
	return 1;
}

static void
select_best_mpf_entry(const unsigned char *buf,
		      size_t len,
		      const hdr_jpeg_scan *primary,
		      int *best_score,
		      size_t *best_off,
		      size_t *best_len,
		      hdr_jpeg_scan *best_scan)
{
	const unsigned char *tiff = primary->mpf_tiff;
	size_t tiff_len = primary->mpf_tiff_len;
	int le;
	uint32_t ifd_off;
	uint16_t count, i;
	uint32_t num_images = 0, mp_entry_off = 0, mp_entry_bytes = 0;
	int have_num = 0, have_entries = 0;
	uint32_t idx;

	if (!primary->has_mpf || !tiff || tiff_len < 8)
		return;
	if (tiff[0] == 'I' && tiff[1] == 'I')
		le = 1;
	else if (tiff[0] == 'M' && tiff[1] == 'M')
		le = 0;
	else
		return;
	if (read_u16(tiff + 2, le) != 0x002Au)
		return;
	ifd_off = read_u32(tiff + 4, le);
	if ((size_t)ifd_off > tiff_len || tiff_len - (size_t)ifd_off < 2)
		return;
	count = read_u16(tiff + ifd_off, le);
	if ((size_t)count > (tiff_len - (size_t)ifd_off - 2) / 12u)
		return;

	for (i = 0; i < count; i++)
	{
		const unsigned char *ent = tiff + ifd_off + 2 + (size_t)i * 12u;
		uint16_t tag = read_u16(ent, le);
		uint16_t type = read_u16(ent + 2, le);
		uint32_t val_count = read_u32(ent + 4, le);
		uint32_t val_or_off = read_u32(ent + 8, le);
		if (tag == 0xB001u && type == 4u && val_count == 1u)
		{
			num_images = val_or_off;
			have_num = 1;
		}
		else if (tag == 0xB002u && type == 7u)
		{
			mp_entry_off = val_or_off;
			mp_entry_bytes = val_count;
			have_entries = 1;
		}
	}

	if (!have_num || !have_entries || num_images < 2)
		return;
	if ((size_t)mp_entry_off > tiff_len || tiff_len - (size_t)mp_entry_off < 32u)
		return;
	if ((size_t)mp_entry_bytes > tiff_len - (size_t)mp_entry_off)
		return;
	if ((size_t)num_images > (size_t)mp_entry_bytes / 16u)
		return;

	for (idx = 1; idx < num_images; idx++)
	{
		const unsigned char *me = tiff + mp_entry_off + (size_t)idx * 16u;
		uint32_t img_size = read_u32(me + 4, le);
		uint32_t img_off = read_u32(me + 8, le);
		size_t file_off = 0;
		hdr_jpeg_scan gm_scan;
		int score = 0;

		if (img_size < 4 || img_off == 0)
			continue;
		if (!rt_util_size_add(&file_off, primary->mpf_tiff_file_offset, SIZE_MAX) ||
		    !rt_util_size_add(&file_off, (size_t)img_off, SIZE_MAX))
			continue;
		if (!is_valid_jpeg_slice(buf, len, file_off, (size_t)img_size, primary->eoi_end))
			continue;
		if (!scan_jpeg_headers(buf + file_off, (size_t)img_size, 0, &gm_scan))
			continue;
		if (gm_scan.iso_min_version_unsupported)
			continue;
		if (gm_scan.has_iso_meta || gm_scan.has_xmp_meta)
			score += 5;
		else if (gm_scan.has_apple_meta)
			score += 4;
		if (score > 0 && primary->has_container && (size_t)img_size == primary->container_gm_len)
			score += 2;

		/* Require actual gain-map metadata so unrelated MPF images never suppress container fallback. */
		if (score > *best_score)
		{
			*best_score = score;
			*best_off = file_off;
			*best_len = (size_t)img_size;
			*best_scan = gm_scan;
		}
	}
}

int
rtloader_hdr_probe_buffer(const unsigned char *buf, size_t len, rt_hdr_probe *probe)
{
	hdr_jpeg_scan primary;
	hdr_jpeg_scan gm_scan;
	int best_score = 0;
	size_t best_off = 0;
	size_t best_len = 0;
	hdr_jpeg_scan best_scan;

	memset(probe, 0, sizeof(*probe));
	memset(&best_scan, 0, sizeof(best_scan));
	rtloader_hdr_metadata_init(&probe->meta);

	if (!buf || len < 4 || buf[0] != 0xFF || buf[1] != 0xD8)
		return 0;

	if (!scan_jpeg_headers(buf, len, 1, &primary))
		return 0;

	/* Primary JPEG must reach an explicit EOI; reject truncated/unterminated streams. */
	if (primary.eoi_end == 0)
		return 0;

	/* Reject unsupported ISO 21496-1 primary version stubs before touching secondary. */
	if (primary.iso_min_version_unsupported)
		return 1;

	probe->primary_len = primary.eoi_end;
	probe->has_container_length = primary.has_container;
	probe->container_gm_len = primary.container_gm_len;
	probe->primary_padding = primary.primary_padding;
	probe->preceding_bytes = primary.preceding_bytes;
	probe->has_trailing_items = primary.has_trailing_items;
	probe->trailing_bytes = primary.trailing_bytes;

	/* 1. Try MPF secondary entries first (immune to trailing SEFT / Motion Photo MP4). */
	select_best_mpf_entry(buf, len, &primary, &best_score, &best_off, &best_len, &best_scan);

	/* 2. Fallback to XMP Container:Directory offset calculation (forward first, then EOF-relative). */
	if (best_score == 0 && primary.has_container && primary.container_gm_len >= 4)
	{
		size_t cands[3];
		int ncand = 0;
		int k;

		if (primary.eoi_end > 0)
		{
			size_t after_primary = 0;
			if (rt_util_size_add(&after_primary, primary.eoi_end, len) &&
			    rt_util_size_add(&after_primary, primary.primary_padding, len) &&
			    rt_util_size_add(&after_primary, primary.preceding_bytes, len))
				cands[ncand++] = after_primary;
		}
		if (primary.has_trailing_items && primary.trailing_bytes <= len &&
		    primary.container_gm_len <= len - primary.trailing_bytes)
			cands[ncand++] = len - primary.trailing_bytes - primary.container_gm_len;
		if (primary.container_gm_len <= len)
			cands[ncand++] = len - primary.container_gm_len;

		for (k = 0; k < ncand; k++)
		{
			size_t off = cands[k];
			if (!is_valid_jpeg_slice(buf, len, off, primary.container_gm_len, primary.eoi_end))
				continue;
			if (!scan_jpeg_headers(buf + off, primary.container_gm_len, 0, &gm_scan))
				continue;
			if (gm_scan.iso_min_version_unsupported)
				continue;
			best_score = 1;
			best_off = off;
			best_len = primary.container_gm_len;
			best_scan = gm_scan;
			break;
		}
	}

	if (best_score > 0)
	{
		probe->found_gainmap = 1;
		probe->gainmap_offset = best_off;
		probe->gainmap_length = best_len;
		if (probe->primary_len == 0 || probe->primary_len > best_off)
			probe->primary_len = best_off;

		/* Prefer ISO/TS 21496-1 over XMP hdrgm over Apple HDRGainMap. */
		if (best_scan.has_iso_meta)
		{
			probe->has_metadata = 1;
			probe->meta = best_scan.iso_meta;
		}
		else if (primary.has_iso_meta)
		{
			probe->has_metadata = 1;
			probe->meta = primary.iso_meta;
		}
		else if (best_scan.has_xmp_meta)
		{
			probe->has_metadata = 1;
			probe->meta = best_scan.xmp_meta;
		}
		else if (primary.has_xmp_meta)
		{
			probe->has_metadata = 1;
			probe->meta = primary.xmp_meta;
		}
		else if (best_scan.has_apple_meta || primary.has_apple_meta)
		{
			rt_hdr_metadata am = best_scan.has_apple_meta ? best_scan.apple_meta : primary.apple_meta;
			int have_hr = best_scan.has_apple_meta ? best_scan.apple_has_headroom : primary.apple_has_headroom;
			if (!have_hr && primary.has_exif)
			{
				double m33 = 0.0, m48 = 0.0;
				if (rtloader_hdr_parse_apple_makernote_exif(
					primary.exif_tiff, primary.exif_tiff_len, &m33, &m48))
				{
					am.apple_headroom = rtloader_hdr_apple_headroom_from_makernote(m33, m48);
					am.hdr_capacity_min = 0.0;
					am.hdr_capacity_max = log2(am.apple_headroom);
					have_hr = 1;
				}
			}
			if (have_hr && validate_metadata(&am, 1))
			{
				probe->has_metadata = 1;
				probe->meta = am;
			}
		}
		if (probe->has_metadata)
		{
			probe->has_icc = (primary.has_icc || best_scan.has_icc);
			probe->is_display_p3 = primary.icc_is_display_p3;
		}
	}

	return 1;
}

double
rtloader_hdr_srgb_to_linear(double c)
{
	if (c <= 0.0)
		return 0.0;
	if (c <= 0.04045)
		return c / 12.92;
	return pow((c + 0.055) / 1.055, 2.4);
}

double
rtloader_hdr_linear_to_srgb(double c)
{
	if (c <= 0.0)
		return 0.0;
	if (c >= 1.0)
		return 1.0;
	if (c <= 0.0031308)
		return c * 12.92;
	return 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

double
rtloader_hdr_rec709_to_linear(double v)
{
	if (v <= 0.0)
		return 0.0;
	if (v >= 1.0)
		return 1.0;
	if (v <= 0.081)
		return v / 4.5;
	return pow((v + 0.099) / 1.099, 1.0 / 0.45);
}

int
rtloader_hdr_rotate_plane_u8(const unsigned char *src,
			     uint32_t sw,
			     uint32_t sh,
			     int angle_ccw,
			     unsigned char **dst_out,
			     uint32_t *dw_out,
			     uint32_t *dh_out)
{
	size_t n = 0;
	unsigned char *dst;
	uint32_t x, y, dw, dh;
	int norm = ((angle_ccw % 360) + 360) % 360;

	if (!src || !dst_out || !dw_out || !dh_out || sw == 0 || sh == 0)
		return 0;
	if (norm != 0 && norm != 90 && norm != 180 && norm != 270)
		return 0;
	if (!rt_util_size_mul((size_t)sw, (size_t)sh, &n) || n > RT_MAX_ALLOC_SIZE)
		return 0;
	dst = (unsigned char *)rtalloc(n);
	if (!dst)
		return 0;

	if (norm == 0)
	{
		dw = sw;
		dh = sh;
		memcpy(dst, src, n);
	}
	else if (norm == 90)
	{
		dw = sh;
		dh = sw;
		for (y = 0; y < sh; y++)
			for (x = 0; x < sw; x++)
				dst[(size_t)(sw - 1u - x) * dw + y] = src[(size_t)y * sw + x];
	}
	else if (norm == 180)
	{
		dw = sw;
		dh = sh;
		for (y = 0; y < sh; y++)
			for (x = 0; x < sw; x++)
				dst[(size_t)(sh - 1u - y) * dw + (sw - 1u - x)] = src[(size_t)y * sw + x];
	}
	else /* 270 */
	{
		dw = sh;
		dh = sw;
		for (y = 0; y < sh; y++)
			for (x = 0; x < sw; x++)
				dst[(size_t)x * dw + (sh - 1u - y)] = src[(size_t)y * sw + x];
	}

	*dst_out = dst;
	*dw_out = dw;
	*dh_out = dh;
	return 1;
}

static rt_raster
dequantize_u8_planes(const unsigned char *const *planes,
		     uint32_t nbands,
		     uint32_t width,
		     uint32_t height,
		     const int *has_nd,
		     const double *nd_vals)
{
	rt_raster tmp = NULL;
	rt_raster dq = NULL;
	uint32_t c;

	if ((nbands != 1 && nbands != 3 && nbands != 4) || width == 0 || height == 0 || width > UINT16_MAX ||
	    height > UINT16_MAX)
		return NULL;

	tmp = rt_raster_new((uint16_t)width, (uint16_t)height);
	if (!tmp)
		return NULL;

	for (c = 0; c < nbands; c++)
	{
		uint32_t hnd = (has_nd && has_nd[c]) ? 1u : 0u;
		double nd = (has_nd && has_nd[c] && nd_vals) ? nd_vals[c] : 0.0;
		rt_band b = rt_band_new_inline(
		    (uint16_t)width, (uint16_t)height, PT_8BUI, hnd, nd, (uint8_t *)planes[c]);
		if (!b || rt_raster_add_band(tmp, b, (int)c) < 0)
		{
			if (b)
				rt_band_destroy(b);
			rt_raster_destroy_with_bands(tmp);
			return NULL;
		}
	}

	dq = rt_raster_dequantize(tmp, PT_16BUI, NULL);
	rt_raster_destroy_with_bands(tmp);
	return dq;
}

static double
sample_linear_channel(const unsigned char *const *sdr_planes,
		      const uint16_t *const *sdr_u16,
		      const float *const *sdr_f32,
		      uint32_t c,
		      size_t pix,
		      const double srgb_lut[256],
		      const double *srgb_lut16)
{
	if (sdr_f32)
	{
		double v = (double)sdr_f32[c][pix];
		if (!isfinite(v) || v < 0.0)
			v = 0.0;
		else if (v > 1.0)
			v = 1.0;
		return rtloader_hdr_srgb_to_linear(v);
	}
	if (sdr_u16 && srgb_lut16)
		return srgb_lut16[sdr_u16[c][pix]];
	return srgb_lut[sdr_planes[c][pix]];
}

static double
pixel_linear_luma(const unsigned char *const *sdr_planes,
		  const uint16_t *const *sdr_u16,
		  const float *const *sdr_f32,
		  uint32_t color_bands,
		  size_t pix,
		  const double srgb_lut[256],
		  const double *srgb_lut16,
		  int p3_to_srgb)
{
	if (color_bands == 3)
	{
		double r = sample_linear_channel(sdr_planes, sdr_u16, sdr_f32, 0, pix, srgb_lut, srgb_lut16);
		double g = sample_linear_channel(sdr_planes, sdr_u16, sdr_f32, 1, pix, srgb_lut, srgb_lut16);
		double b = sample_linear_channel(sdr_planes, sdr_u16, sdr_f32, 2, pix, srgb_lut, srgb_lut16);
		if (p3_to_srgb)
			rtloader_hdr_display_p3_to_srgb(r, g, b, &r, &g, &b);
		return 0.2126 * r + 0.7152 * g + 0.0722 * b;
	}
	return sample_linear_channel(sdr_planes, sdr_u16, sdr_f32, 0, pix, srgb_lut, srgb_lut16);
}

/* Build a symmetric area-weighted linear-light luminance guide on the gain-map grid,
 * mapped through sRGB transfer to [0, 1] for perceptually uniform edge weights. */
static double *
build_luma_guide(const unsigned char *const *sdr_planes,
		 const uint16_t *const *sdr_u16,
		 const float *const *sdr_f32,
		 uint32_t color_bands,
		 uint32_t width,
		 uint32_t height,
		 uint32_t gm_width,
		 uint32_t gm_height,
		 const double srgb_lut[256],
		 const double *srgb_lut16,
		 int p3_to_srgb)
{
	size_t gm_pixels = 0;
	size_t guide_bytes = 0;
	size_t weight_bytes = 0;
	double *guide = NULL;
	double *weights = NULL;
	double sx_scale = (double)gm_width / (double)width;
	double sy_scale = (double)gm_height / (double)height;
	uint32_t x, y;

	if (!rt_util_size_mul((size_t)gm_width, (size_t)gm_height, &gm_pixels) ||
	    !rt_util_size_mul(gm_pixels, sizeof(double), &guide_bytes) || guide_bytes > RT_MAX_ALLOC_SIZE ||
	    !rt_util_size_mul(gm_pixels, sizeof(double), &weight_bytes) || weight_bytes > RT_MAX_ALLOC_SIZE)
		return NULL;

	guide = (double *)rtalloc(guide_bytes);
	weights = (double *)rtalloc(weight_bytes);
	if (!guide || !weights)
	{
		if (guide)
			rtdealloc(guide);
		if (weights)
			rtdealloc(weights);
		return NULL;
	}
	memset(guide, 0, guide_bytes);
	memset(weights, 0, weight_bytes);

	for (y = 0; y < height; y++)
	{
		double gy0_f = (double)y * sy_scale;
		double gy1_f = (double)(y + 1) * sy_scale;
		uint32_t gy0 = (uint32_t)gy0_f;
		uint32_t gy1 = (uint32_t)gy1_f;
		size_t row_off = (size_t)y * width;
		uint32_t gy;
		if (gy1 >= gm_height)
			gy1 = gm_height - 1;

		for (x = 0; x < width; x++)
		{
			double l_lin = pixel_linear_luma(
			    sdr_planes, sdr_u16, sdr_f32, color_bands, row_off + x, srgb_lut, srgb_lut16, p3_to_srgb);
			double gx0_f = (double)x * sx_scale;
			double gx1_f = (double)(x + 1) * sx_scale;
			uint32_t gx0 = (uint32_t)gx0_f;
			uint32_t gx1 = (uint32_t)gx1_f;
			uint32_t gx;
			if (gx1 >= gm_width)
				gx1 = gm_width - 1;

			for (gy = gy0; gy <= gy1; gy++)
			{
				double oy0 = ((double)gy > gy0_f) ? (double)gy : gy0_f;
				double oy1 = ((double)(gy + 1) < gy1_f) ? (double)(gy + 1) : gy1_f;
				double wy = oy1 - oy0;
				size_t gm_row = (size_t)gy * gm_width;
				if (wy <= 0.0)
					continue;
				for (gx = gx0; gx <= gx1; gx++)
				{
					double ox0 = ((double)gx > gx0_f) ? (double)gx : gx0_f;
					double ox1 = ((double)(gx + 1) < gx1_f) ? (double)(gx + 1) : gx1_f;
					double wx = ox1 - ox0;
					double w = wx * wy;
					if (w > 0.0)
					{
						size_t gidx = gm_row + gx;
						guide[gidx] += l_lin * w;
						weights[gidx] += w;
					}
				}
			}
		}
	}

	for (y = 0; y < gm_height; y++)
	{
		size_t gm_row = (size_t)y * gm_width;
		for (x = 0; x < gm_width; x++)
		{
			size_t gidx = gm_row + x;
			if (weights[gidx] > 0.0)
			{
				guide[gidx] = rtloader_hdr_linear_to_srgb(guide[gidx] / weights[gidx]);
			}
			else
			{
				uint32_t sx = (uint32_t)((((double)x + 0.5) * (double)width) / (double)gm_width);
				uint32_t sy = (uint32_t)((((double)y + 0.5) * (double)height) / (double)gm_height);
				if (sx >= width)
					sx = width - 1;
				if (sy >= height)
					sy = height - 1;
				guide[gidx] = rtloader_hdr_linear_to_srgb(pixel_linear_luma(sdr_planes,
											    sdr_u16,
											    sdr_f32,
											    color_bands,
											    (size_t)sy * width + sx,
											    srgb_lut,
											    srgb_lut16,
											    p3_to_srgb));
			}
		}
	}

	rtdealloc(weights);
	return guide;
}

static int
hdr_reconstruct_impl(const unsigned char *const *sdr_planes,
		     const float *const *sdr_f32,
		     const unsigned char *alpha_plane,
		     uint32_t color_bands,
		     uint32_t width,
		     uint32_t height,
		     const unsigned char *const *gm_planes,
		     uint32_t gm_bands,
		     uint32_t gm_width,
		     uint32_t gm_height,
		     const rt_hdr_metadata *meta,
		     rt_hdr_mode mode,
		     int dequantize,
		     int p3_to_srgb,
		     void *out_buf)
{
	double srgb_lut[256];
	double *srgb_lut16 = NULL;
	rt_raster dq_rast = NULL;
	const uint16_t *sdr_u16[3] = {NULL, NULL, NULL};
	double inv_gamma[3];
	double max_headroom = 1.0;
	double inv_max_headroom = 1.0;
	double inv_2sigma2 = 1.0 / (2.0 * HDR_EDGE_GUIDE_SIGMA * HDR_EDGE_GUIDE_SIGMA);
	double *luma_guide = NULL;
	int use_edge_guide = 0;
	uint32_t *x0_tbl = NULL;
	uint32_t *x1_tbl = NULL;
	double *fx_tbl = NULL;
	size_t plane_pixels = 0;
	uint32_t c, x, y;
	float *out_f = (float *)out_buf;
	uint16_t *out_u16 = (uint16_t *)out_buf;
	int ok = 0;

	if ((!sdr_planes && !sdr_f32) || (sdr_planes && sdr_f32) || !gm_planes || !meta || !out_buf)
		return 0;
	if (mode != RT_HDR_32BF && mode != RT_HDR_16BUI)
		return 0;
	if (color_bands != 1 && color_bands != 3)
		return 0;
	if (gm_bands != 1 && gm_bands != 3)
		return 0;
	if (width == 0 || height == 0 || gm_width == 0 || gm_height == 0)
		return 0;
	if (!rt_util_size_mul((size_t)width, (size_t)height, &plane_pixels) || plane_pixels > RT_MAX_ALLOC_SIZE)
		return 0;
	for (c = 0; c < color_bands; c++)
	{
		if (sdr_f32 ? !sdr_f32[c] : !sdr_planes[c])
			return 0;
	}
	for (c = 0; c < gm_bands; c++)
	{
		if (!gm_planes[c])
			return 0;
	}
	if (!validate_metadata(meta, !meta->is_iso_21496))
		return 0;

	if (meta->is_apple_hdr)
	{
		max_headroom = meta->apple_headroom;
		for (c = 0; c < 3; c++)
			inv_gamma[c] = 1.0;
	}
	else
	{
		for (c = 0; c < 3; c++)
			inv_gamma[c] = 1.0 / meta->gamma[c];

		/* Compute exact normalization ceiling over all 4 corners of
		 * (sdr_lin in {0, 1}) x (log_boost in {min, max}) so both positive and
		 * signed ISO offsets never clip highlights in 16BUI mode. */
		if (meta->base_rendition_is_hdr)
		{
			max_headroom = 1.0;
		}
		else
		{
			max_headroom = 1.0;
			for (c = 0; c < 3; c++)
			{
				double boosts[2];
				int bi, si;
				boosts[0] = exp2(meta->gain_map_min[c]);
				boosts[1] = exp2(meta->gain_map_max[c]);
				for (bi = 0; bi < 2; bi++)
				{
					if (!isfinite(boosts[bi]))
						return 0;
					for (si = 0; si < 2; si++)
					{
						double peak =
						    ((double)si + meta->offset_sdr[c]) * boosts[bi] - meta->offset_hdr[c];
						if (!isfinite(peak) || fabs(peak) > (double)FLT_MAX)
							return 0;
						if (peak > max_headroom)
							max_headroom = peak;
					}
				}
			}
		}
	}
	inv_max_headroom = 1.0 / max_headroom;
	if (!isfinite(inv_max_headroom) || inv_max_headroom <= 0.0)
		return 0;

	for (x = 0; x < 256; x++)
		srgb_lut[x] = rtloader_hdr_srgb_to_linear((double)x / 255.0);

	do
	{
		if (!sdr_f32 && dequantize && width <= UINT16_MAX && height <= UINT16_MAX)
		{
			dq_rast = dequantize_u8_planes(sdr_planes, color_bands, width, height, NULL, NULL);
			if (!dq_rast)
				break;
			srgb_lut16 = (double *)rtalloc(65536u * sizeof(double));
			if (!srgb_lut16)
				break;
			for (x = 0; x < 65536u; x++)
				srgb_lut16[x] = rtloader_hdr_srgb_to_linear((double)x / 65535.0);
			for (c = 0; c < color_bands; c++)
			{
				rt_band b = rt_raster_get_band(dq_rast, (int)c);
				sdr_u16[c] = b ? (const uint16_t *)rt_band_get_data(b) : NULL;
				if (!sdr_u16[c])
					break;
			}
			if (c < color_bands)
				break;
		}

		if (!meta->base_rendition_is_hdr && (gm_width != width || gm_height != height))
		{
			luma_guide = build_luma_guide(sdr_planes,
						      dq_rast ? sdr_u16 : NULL,
						      sdr_f32,
						      color_bands,
						      width,
						      height,
						      gm_width,
						      gm_height,
						      srgb_lut,
						      srgb_lut16,
						      p3_to_srgb);
			if (!luma_guide)
				break;
			use_edge_guide = 1;
		}

		x0_tbl = (uint32_t *)rtalloc(sizeof(uint32_t) * width);
		x1_tbl = (uint32_t *)rtalloc(sizeof(uint32_t) * width);
		fx_tbl = (double *)rtalloc(sizeof(double) * width);
		if (!x0_tbl || !x1_tbl || !fx_tbl)
			break;

		for (x = 0; x < width; x++)
		{
			double sx = (((double)x + 0.5) * (double)gm_width) / (double)width - 0.5;
			uint32_t x0;
			if (sx < 0.0)
				sx = 0.0;
			else if (sx > (double)(gm_width - 1))
				sx = (double)(gm_width - 1);
			x0 = (uint32_t)sx;
			x0_tbl[x] = x0;
			x1_tbl[x] = (x0 + 1 < gm_width) ? x0 + 1 : x0;
			fx_tbl[x] = sx - (double)x0;
		}

		ok = 1;
		for (y = 0; ok && y < height; y++)
		{
			double sy = (((double)y + 0.5) * (double)gm_height) / (double)height - 0.5;
			uint32_t y0, y1;
			double fy;
			size_t row_off = (size_t)y * width;
			size_t gm_row0, gm_row1;

			if (sy < 0.0)
				sy = 0.0;
			else if (sy > (double)(gm_height - 1))
				sy = (double)(gm_height - 1);
			y0 = (uint32_t)sy;
			y1 = (y0 + 1 < gm_height) ? y0 + 1 : y0;
			fy = sy - (double)y0;
			gm_row0 = (size_t)y0 * gm_width;
			gm_row1 = (size_t)y1 * gm_width;

			for (x = 0; x < width; x++)
			{
				uint32_t x0 = x0_tbl[x];
				uint32_t x1 = x1_tbl[x];
				double fx = fx_tbl[x];
				size_t pix = row_off + x;
				size_t i00 = gm_row0 + x0;
				size_t i10 = gm_row0 + x1;
				size_t i01 = gm_row1 + x0;
				size_t i11 = gm_row1 + x1;
				double sw00 = (1.0 - fx) * (1.0 - fy);
				double sw10 = fx * (1.0 - fy);
				double sw01 = (1.0 - fx) * fy;
				double sw11 = fx * fy;
				double sdr_lin[3];
				double gm_interp[3] = {0.0, 0.0, 0.0};

				for (c = 0; c < color_bands; c++)
					sdr_lin[c] = sample_linear_channel(sdr_planes,
									   dq_rast ? sdr_u16 : NULL,
									   sdr_f32,
									   c,
									   pix,
									   srgb_lut,
									   srgb_lut16);

				if (!meta->base_rendition_is_hdr)
				{
					double l_lin = 0.0;
					if (use_edge_guide)
					{
						if (color_bands == 3)
						{
							double lr = sdr_lin[0], lg = sdr_lin[1], lb = sdr_lin[2];
							if (p3_to_srgb)
								rtloader_hdr_display_p3_to_srgb(
								    lr, lg, lb, &lr, &lg, &lb);
							l_lin = 0.2126 * lr + 0.7152 * lg + 0.0722 * lb;
						}
						else
						{
							l_lin = sdr_lin[0];
						}
						double l_xy = rtloader_hdr_linear_to_srgb(l_lin);
						double d00 = l_xy - luma_guide[i00];
						double d10 = l_xy - luma_guide[i10];
						double d01 = l_xy - luma_guide[i01];
						double d11 = l_xy - luma_guide[i11];
						double w00 = sw00 * exp(-(d00 * d00) * inv_2sigma2);
						double w10 = sw10 * exp(-(d10 * d10) * inv_2sigma2);
						double w01 = sw01 * exp(-(d01 * d01) * inv_2sigma2);
						double w11 = sw11 * exp(-(d11 * d11) * inv_2sigma2);
						double wsum = w00 + w10 + w01 + w11;

						for (c = 0; c < gm_bands; c++)
						{
							const unsigned char *gp = gm_planes[c];
							unsigned char u00 = gp[i00];
							unsigned char u10 = gp[i10];
							unsigned char u01 = gp[i01];
							unsigned char u11 = gp[i11];
							if (u00 == u10 && u00 == u01 && u00 == u11)
							{
								/* Exact constant shortcut guarantees zero rounding drift. */
								gm_interp[c] = (double)u00 / 255.0;
							}
							else
							{
								unsigned char umin = u00;
								unsigned char umax = u00;
								double v00 = (double)u00;
								double v10 = (double)u10;
								double v01 = (double)u01;
								double v11 = (double)u11;
								double gmin, gmax, gval;
								if (u10 < umin)
									umin = u10;
								if (u01 < umin)
									umin = u01;
								if (u11 < umin)
									umin = u11;
								if (u10 > umax)
									umax = u10;
								if (u01 > umax)
									umax = u01;
								if (u11 > umax)
									umax = u11;
								gmin = (double)umin / 255.0;
								gmax = (double)umax / 255.0;
								if (wsum < HDR_EDGE_WEIGHT_EPS)
									gval = (sw00 * v00 + sw10 * v10 + sw01 * v01 +
										sw11 * v11) /
									       255.0;
								else
									gval = (w00 * v00 + w10 * v10 + w01 * v01 +
										w11 * v11) /
									       (wsum * 255.0);
								if (gval < gmin)
									gval = gmin;
								else if (gval > gmax)
									gval = gmax;
								gm_interp[c] = gval;
							}
						}
					}
					else
					{
						/* Exact 1:1 gain-map dimensions need no interpolation. */
						for (c = 0; c < gm_bands; c++)
							gm_interp[c] = (double)gm_planes[c][i00] / 255.0;
					}
				}

				{
					double hdr_lin[3] = {0.0, 0.0, 0.0};
					for (c = 0; c < color_bands; c++)
					{
						if (meta->base_rendition_is_hdr)
						{
							hdr_lin[c] = sdr_lin[c];
						}
						else if (meta->is_apple_hdr)
						{
							double g_lin =
							    rtloader_hdr_rec709_to_linear(gm_interp[(gm_bands == 3) ? c : 0]);
							hdr_lin[c] = sdr_lin[c] * (1.0 + (meta->apple_headroom - 1.0) * g_lin);
							if (!isfinite(hdr_lin[c]) || fabs(hdr_lin[c]) > (double)FLT_MAX)
							{
								ok = 0;
								break;
							}
							if (hdr_lin[c] < 0.0)
								hdr_lin[c] = 0.0;
						}
						else
						{
							double gm_val = gm_interp[(gm_bands == 3) ? c : 0];
							double g;
							double log_boost;
							double scale;

							if (gm_val <= 0.0)
								g = 0.0;
							else if (gm_val >= 1.0)
								g = 1.0;
							else
								g = pow(gm_val, inv_gamma[c]);

							log_boost =
							    meta->gain_map_min[c] * (1.0 - g) + meta->gain_map_max[c] * g;
							scale = exp2(log_boost);
							if (!isfinite(scale))
							{
								ok = 0;
								break;
							}
							hdr_lin[c] =
							    (sdr_lin[c] + meta->offset_sdr[c]) * scale - meta->offset_hdr[c];
							if (!isfinite(hdr_lin[c]) || fabs(hdr_lin[c]) > (double)FLT_MAX)
							{
								ok = 0;
								break;
							}
							if (hdr_lin[c] < 0.0)
								hdr_lin[c] = 0.0;
						}
					}
					if (!ok)
						break;

					/* Convert Display P3 linear values to linear Rec.709/sRGB.
					 * Signed out-of-gamut values are preserved in 32BF (scRGB) and
					 * clamped to [0..1] when encoding unsigned 16BUI. */
					if (color_bands == 3 && p3_to_srgb)
						rtloader_hdr_display_p3_to_srgb(
						    hdr_lin[0], hdr_lin[1], hdr_lin[2], &hdr_lin[0], &hdr_lin[1], &hdr_lin[2]);

					for (c = 0; c < color_bands; c++)
					{
						if (mode == RT_HDR_32BF)
						{
							out_f[(size_t)c * plane_pixels + pix] = (float)hdr_lin[c];
						}
						else
						{
							double norm = hdr_lin[c] * inv_max_headroom;
							double srgb_norm;
							double q;
							if (!isfinite(norm))
								norm = 1.0;
							if (norm < 0.0)
								norm = 0.0;
							else if (norm > 1.0)
								norm = 1.0;
							srgb_norm = rtloader_hdr_linear_to_srgb(norm);
							if (!isfinite(srgb_norm))
								srgb_norm = 0.0;
							q = floor(srgb_norm * 65535.0 + 0.5);
							if (q < 0.0)
								q = 0.0;
							else if (q > 65535.0)
								q = 65535.0;
							out_u16[(size_t)c * plane_pixels + pix] = (uint16_t)q;
						}
					}
				}

				if (alpha_plane)
				{
					if (mode == RT_HDR_32BF)
						out_f[(size_t)color_bands * plane_pixels + pix] =
						    (float)((double)alpha_plane[pix] / 255.0);
					else
						out_u16[(size_t)color_bands * plane_pixels + pix] =
						    (uint16_t)((uint32_t)alpha_plane[pix] * 257u);
				}
			}
		}
	} while (0);

	if (dq_rast)
		rt_raster_destroy_with_bands(dq_rast);
	if (srgb_lut16)
		rtdealloc(srgb_lut16);
	if (luma_guide)
		rtdealloc(luma_guide);
	if (x0_tbl)
		rtdealloc(x0_tbl);
	if (x1_tbl)
		rtdealloc(x1_tbl);
	if (fx_tbl)
		rtdealloc(fx_tbl);
	return ok;
}

int
rtloader_hdr_reconstruct_opts(const unsigned char *const *sdr_planes,
			      const unsigned char *alpha_plane,
			      uint32_t color_bands,
			      uint32_t width,
			      uint32_t height,
			      const unsigned char *const *gm_planes,
			      uint32_t gm_bands,
			      uint32_t gm_width,
			      uint32_t gm_height,
			      const rt_hdr_metadata *meta,
			      rt_hdr_mode mode,
			      int dequantize,
			      int p3_to_srgb,
			      void *out_buf)
{
	return hdr_reconstruct_impl(sdr_planes,
				    NULL,
				    alpha_plane,
				    color_bands,
				    width,
				    height,
				    gm_planes,
				    gm_bands,
				    gm_width,
				    gm_height,
				    meta,
				    mode,
				    dequantize,
				    p3_to_srgb,
				    out_buf);
}

int
rtloader_hdr_reconstruct_f32(const float *const *sdr_f32,
			     const unsigned char *alpha_plane,
			     uint32_t color_bands,
			     uint32_t width,
			     uint32_t height,
			     const unsigned char *const *gm_planes,
			     uint32_t gm_bands,
			     uint32_t gm_width,
			     uint32_t gm_height,
			     const rt_hdr_metadata *meta,
			     rt_hdr_mode mode,
			     int p3_to_srgb,
			     void *out_buf)
{
	return hdr_reconstruct_impl(NULL,
				    sdr_f32,
				    alpha_plane,
				    color_bands,
				    width,
				    height,
				    gm_planes,
				    gm_bands,
				    gm_width,
				    gm_height,
				    meta,
				    mode,
				    0,
				    p3_to_srgb,
				    out_buf);
}

int
rtloader_hdr_reconstruct_ex(const unsigned char *const *sdr_planes,
			    const unsigned char *alpha_plane,
			    uint32_t color_bands,
			    uint32_t width,
			    uint32_t height,
			    const unsigned char *const *gm_planes,
			    uint32_t gm_bands,
			    uint32_t gm_width,
			    uint32_t gm_height,
			    const rt_hdr_metadata *meta,
			    rt_hdr_mode mode,
			    int dequantize,
			    void *out_buf)
{
	return rtloader_hdr_reconstruct_opts(sdr_planes,
					     alpha_plane,
					     color_bands,
					     width,
					     height,
					     gm_planes,
					     gm_bands,
					     gm_width,
					     gm_height,
					     meta,
					     mode,
					     dequantize,
					     0,
					     out_buf);
}

int
rtloader_hdr_reconstruct(const unsigned char *const *sdr_planes,
			 const unsigned char *alpha_plane,
			 uint32_t color_bands,
			 uint32_t width,
			 uint32_t height,
			 const unsigned char *const *gm_planes,
			 uint32_t gm_bands,
			 uint32_t gm_width,
			 uint32_t gm_height,
			 const rt_hdr_metadata *meta,
			 rt_hdr_mode mode,
			 void *out_buf)
{
	return rtloader_hdr_reconstruct_ex(
	    sdr_planes, alpha_plane, color_bands, width, height, gm_planes, gm_bands, gm_width, gm_height, meta, mode, 0, out_buf);
}

static void
copy_dataset_metadata(GDALDatasetH src, GDALDatasetH dst, int copy_nodata)
{
	double gt[6];
	const char *proj;
	char **domains;
	int gcp_count;
	int nbands;
	int i;

	if (GDALGetGeoTransform(src, gt) == CE_None)
		GDALSetGeoTransform(dst, gt);

	proj = GDALGetProjectionRef(src);
	if (proj && proj[0] != '\0')
		GDALSetProjection(dst, proj);

	gcp_count = GDALGetGCPCount(src);
	if (gcp_count > 0)
	{
		const GDAL_GCP *gcps = GDALGetGCPs(src);
		const char *gcp_proj = GDALGetGCPProjection(src);
		if (gcps)
			GDALSetGCPs(dst, gcp_count, gcps, gcp_proj ? gcp_proj : "");
	}

	/* GDAL < 3.10 JPEG drivers omit the default domain from GetMetadataDomainList()
	 * until GetMetadata(NULL) triggers lazy EXIF loading. */
	{
		char **def_md = GDALGetMetadata(src, NULL);
		if (def_md)
			GDALSetMetadata(dst, def_md, NULL);
	}

	domains = GDALGetMetadataDomainList(src);
	if (domains)
	{
		for (i = 0; domains[i]; i++)
		{
			char **md;
			if (domains[i][0] == '\0' || strcmp(domains[i], "IMAGE_STRUCTURE") == 0)
				continue;
			md = GDALGetMetadata(src, domains[i]);
			if (md)
				GDALSetMetadata(dst, md, domains[i]);
		}
		CSLDestroy(domains);
	}

	nbands = GDALGetRasterCount(src);
	if (nbands > GDALGetRasterCount(dst))
		nbands = GDALGetRasterCount(dst);
	for (i = 1; i <= nbands; i++)
	{
		GDALRasterBandH sb = GDALGetRasterBand(src, i);
		GDALRasterBandH db = GDALGetRasterBand(dst, i);
		char **bdomains;
		const char *desc;
		const char *units;
		int has_val = 0;
		double val;
		if (!sb || !db)
			continue;
		GDALSetRasterColorInterpretation(db, GDALGetRasterColorInterpretation(sb));
		desc = GDALGetDescription(sb);
		if (desc && desc[0] != '\0')
			GDALSetDescription(db, desc);
		units = GDALGetRasterUnitType(sb);
		if (units && units[0] != '\0')
			GDALSetRasterUnitType(db, units);
		val = GDALGetRasterScale(sb, &has_val);
		if (has_val)
			GDALSetRasterScale(db, val);
		has_val = 0;
		val = GDALGetRasterOffset(sb, &has_val);
		if (has_val)
			GDALSetRasterOffset(db, val);
		if (copy_nodata)
		{
			has_val = 0;
			val = GDALGetRasterNoDataValue(sb, &has_val);
			if (has_val)
				GDALSetRasterNoDataValue(db, val);
		}
		bdomains = GDALGetMetadataDomainList(sb);
		if (bdomains)
		{
			int j;
			for (j = 0; bdomains[j]; j++)
			{
				char **bmd;
				if (strcmp(bdomains[j], "IMAGE_STRUCTURE") == 0)
					continue;
				bmd = GDALGetMetadata(sb, bdomains[j]);
				if (bmd)
					GDALSetMetadata(db, bmd, bdomains[j]);
			}
			CSLDestroy(bdomains);
		}
	}
}

static int
check_output_size(int w, int h, int bands, rt_hdr_mode mode, size_t *plane_pixels_out, size_t *total_bytes_out)
{
	size_t elem_size = (mode == RT_HDR_32BF) ? sizeof(float) : sizeof(uint16_t);
	size_t plane_pixels = 0;
	size_t total_bytes = 0;

	if (w <= 0 || h <= 0 || bands <= 0)
		return 0;
	if (!rt_util_size_mul((size_t)w, (size_t)h, &plane_pixels))
		return 0;
	if (!rt_util_size_mul(plane_pixels, (size_t)bands, &total_bytes))
		return 0;
	if (!rt_util_size_mul(total_bytes, elem_size, &total_bytes))
		return 0;
	if (total_bytes > RT_MAX_ALLOC_SIZE)
		return 0;
	if (plane_pixels_out)
		*plane_pixels_out = plane_pixels;
	if (total_bytes_out)
		*total_bytes_out = total_bytes;
	return 1;
}

static int
read_plane_u8(GDALDatasetH ds, int band_idx, uint32_t w, uint32_t h, unsigned char **out_plane)
{
	size_t n = 0;
	unsigned char *buf;
	GDALRasterBandH b;

	if (!rt_util_size_mul((size_t)w, (size_t)h, &n) || n > RT_MAX_ALLOC_SIZE)
		return 0;
	buf = (unsigned char *)rtalloc(n);
	if (!buf)
		return 0;
	b = GDALGetRasterBand(ds, band_idx);
	if (!b || GDALRasterIO(b, GF_Read, 0, 0, (int)w, (int)h, buf, (int)w, (int)h, GDT_Byte, 0, 0) != CE_None)
	{
		rtdealloc(buf);
		return 0;
	}
	*out_plane = buf;
	return 1;
}

static void
free_planes(unsigned char **planes, uint32_t count)
{
	uint32_t i;
	for (i = 0; i < count; i++)
	{
		if (planes[i])
		{
			rtdealloc(planes[i]);
			planes[i] = NULL;
		}
	}
}

static GDALDatasetH
create_mem_from_buffer(uint32_t width, uint32_t height, uint32_t bands, rt_hdr_mode mode, void *buf, GDALDatasetH meta_src)
{
	GDALDriverH drv = GDALGetDriverByName("MEM");
	GDALDataType dt = (mode == RT_HDR_32BF) ? GDT_Float32 : GDT_UInt16;
	size_t elem_size = (mode == RT_HDR_32BF) ? sizeof(float) : sizeof(uint16_t);
	size_t plane_pixels = 0;
	GDALDatasetH ds;
	uint32_t i;

	if (!drv || width > (uint32_t)INT_MAX || height > (uint32_t)INT_MAX || bands > (uint32_t)INT_MAX)
		return NULL;
	if (!check_output_size((int)width, (int)height, (int)bands, mode, &plane_pixels, NULL))
		return NULL;
	ds = GDALCreate(drv, "", (int)width, (int)height, (int)bands, dt, NULL);
	if (!ds)
		return NULL;

	for (i = 0; i < bands; i++)
	{
		GDALRasterBandH b = GDALGetRasterBand(ds, (int)(i + 1));
		void *src_ptr = (unsigned char *)buf + (size_t)i * plane_pixels * elem_size;
		if (!b ||
		    GDALRasterIO(b, GF_Write, 0, 0, (int)width, (int)height, src_ptr, (int)width, (int)height, dt, 0, 0) !=
			CE_None)
		{
			GDALClose(ds);
			return NULL;
		}
	}

	if (meta_src)
		copy_dataset_metadata(meta_src, ds, 1);
	return ds;
}

static int
promote_band(GDALRasterBandH sb, GDALRasterBandH db, uint32_t w, uint32_t h, size_t pixels, rt_hdr_mode mode)
{
	GDALDataType bt = GDALGetRasterDataType(sb);
	int is_alpha = (GDALGetRasterColorInterpretation(sb) == GCI_AlphaBand);
	int has_nd = 0;
	double nd = GDALGetRasterNoDataValue(sb, &has_nd);
	double srgb_lut[256];
	size_t p;

	if (bt == GDT_Byte)
	{
		unsigned char *in_buf = (unsigned char *)rtalloc(pixels);
		if (!in_buf ||
		    GDALRasterIO(sb, GF_Read, 0, 0, (int)w, (int)h, in_buf, (int)w, (int)h, GDT_Byte, 0, 0) != CE_None)
		{
			if (in_buf)
				rtdealloc(in_buf);
			return 0;
		}
		if (mode == RT_HDR_32BF)
		{
			float *out_f = (float *)rtalloc(pixels * sizeof(float));
			int use_sentinel = 0;
			int nd_byte = -1;
			double out_nd = nd;
			if (!out_f)
			{
				rtdealloc(in_buf);
				return 0;
			}
			for (p = 0; p < 256; p++)
				srgb_lut[p] = rtloader_hdr_srgb_to_linear((double)p / 255.0);
			if (has_nd)
			{
				if (nd >= 0.0 && nd <= 255.0 && floor(nd) == nd)
				{
					use_sentinel = 1;
					nd_byte = (int)nd;
					/* Choose collision-free NoData outside valid [0..1] linear range. */
					out_nd = (nd > 1.0) ? nd : -1.0;
				}
				GDALSetRasterNoDataValue(db, out_nd);
			}
			for (p = 0; p < pixels; p++)
			{
				if (use_sentinel && (int)in_buf[p] == nd_byte)
					out_f[p] = (float)out_nd;
				else
					out_f[p] = is_alpha ? (float)((double)in_buf[p] / 255.0)
							    : (float)srgb_lut[in_buf[p]];
			}
			if (GDALRasterIO(db, GF_Write, 0, 0, (int)w, (int)h, out_f, (int)w, (int)h, GDT_Float32, 0, 0) !=
			    CE_None)
			{
				rtdealloc(out_f);
				rtdealloc(in_buf);
				return 0;
			}
			rtdealloc(out_f);
		}
		else
		{
			uint16_t *out_u = (uint16_t *)rtalloc(pixels * sizeof(uint16_t));
			if (!out_u)
			{
				rtdealloc(in_buf);
				return 0;
			}
			if (has_nd)
			{
				if (nd >= 0.0 && nd <= 255.0 && floor(nd) == nd)
					GDALSetRasterNoDataValue(db, (double)((uint32_t)nd * 257u));
				else
					GDALSetRasterNoDataValue(db, nd);
			}
			for (p = 0; p < pixels; p++)
				out_u[p] = (uint16_t)((uint32_t)in_buf[p] * 257u);
			if (GDALRasterIO(db, GF_Write, 0, 0, (int)w, (int)h, out_u, (int)w, (int)h, GDT_UInt16, 0, 0) !=
			    CE_None)
			{
				rtdealloc(out_u);
				rtdealloc(in_buf);
				return 0;
			}
			rtdealloc(out_u);
		}
		rtdealloc(in_buf);
		return 1;
	}

	if (bt == GDT_UInt16 && mode == RT_HDR_32BF)
	{
		uint16_t *in_u = (uint16_t *)rtalloc(pixels * sizeof(uint16_t));
		float *out_f = (float *)rtalloc(pixels * sizeof(float));
		if (!in_u || !out_f ||
		    GDALRasterIO(sb, GF_Read, 0, 0, (int)w, (int)h, in_u, (int)w, (int)h, GDT_UInt16, 0, 0) != CE_None)
		{
			if (in_u)
				rtdealloc(in_u);
			if (out_f)
				rtdealloc(out_f);
			return 0;
		}
		if (has_nd)
			GDALSetRasterNoDataValue(db, (nd >= 0.0 && nd <= 1.0) ? -1.0 : nd);
		for (p = 0; p < pixels; p++)
		{
			if (has_nd && (double)in_u[p] == nd)
				out_f[p] = (float)((nd >= 0.0 && nd <= 1.0) ? -1.0 : nd);
			else
			{
				double norm = (double)in_u[p] / 65535.0;
				out_f[p] = is_alpha ? (float)norm : (float)rtloader_hdr_srgb_to_linear(norm);
			}
		}
		if (GDALRasterIO(db, GF_Write, 0, 0, (int)w, (int)h, out_f, (int)w, (int)h, GDT_Float32, 0, 0) !=
		    CE_None)
		{
			rtdealloc(in_u);
			rtdealloc(out_f);
			return 0;
		}
		rtdealloc(in_u);
		rtdealloc(out_f);
		return 1;
	}

	if ((bt == GDT_Float32 || bt == GDT_Float64) && mode == RT_HDR_16BUI)
	{
		double *in_d = (double *)rtalloc(pixels * sizeof(double));
		uint16_t *out_u = (uint16_t *)rtalloc(pixels * sizeof(uint16_t));
		uint16_t out_nd_u16 = 0;
		if (!in_d || !out_u ||
		    GDALRasterIO(sb, GF_Read, 0, 0, (int)w, (int)h, in_d, (int)w, (int)h, GDT_Float64, 0, 0) != CE_None)
		{
			if (in_d)
				rtdealloc(in_d);
			if (out_u)
				rtdealloc(out_u);
			return 0;
		}
		if (has_nd)
		{
			if (nd == 1.0)
				out_nd_u16 = 65535u;
			else if (nd >= 0.0 && nd <= 65535.0 && floor(nd) == nd)
				out_nd_u16 = (uint16_t)nd;
			else
				out_nd_u16 = 0u;
			GDALSetRasterNoDataValue(db, (double)out_nd_u16);
		}
		for (p = 0; p < pixels; p++)
		{
			double v = in_d[p];
			if (has_nd && (v == nd || (isnan(nd) && isnan(v))))
			{
				out_u[p] = out_nd_u16;
			}
			else
			{
				double mapped;
				double q;
				if (!isfinite(v) || v <= 0.0)
					mapped = 0.0;
				else if (v >= 1.0)
					mapped = 1.0;
				else
					mapped = is_alpha ? v : rtloader_hdr_linear_to_srgb(v);
				q = floor(mapped * 65535.0 + 0.5);
				out_u[p] = (uint16_t)(q < 0.0 ? 0.0 : (q > 65535.0 ? 65535.0 : q));
				if (has_nd && out_u[p] == out_nd_u16)
					out_u[p] = (out_nd_u16 == 65535u) ? 65534u : (uint16_t)(out_nd_u16 + 1u);
			}
		}
		if (GDALRasterIO(db, GF_Write, 0, 0, (int)w, (int)h, out_u, (int)w, (int)h, GDT_UInt16, 0, 0) !=
		    CE_None)
		{
			rtdealloc(in_d);
			rtdealloc(out_u);
			return 0;
		}
		rtdealloc(in_d);
		rtdealloc(out_u);
		return 1;
	}

	/* Fallback for already-matching or other non-complex numeric types. */
	if (mode == RT_HDR_32BF)
	{
		double *in_d = (double *)rtalloc(pixels * sizeof(double));
		float *out_f = (float *)rtalloc(pixels * sizeof(float));
		double out_nd = nd;
		if (!in_d || !out_f ||
		    GDALRasterIO(sb, GF_Read, 0, 0, (int)w, (int)h, in_d, (int)w, (int)h, GDT_Float64, 0, 0) != CE_None)
		{
			if (in_d)
				rtdealloc(in_d);
			if (out_f)
				rtdealloc(out_f);
			return 0;
		}
		if (has_nd)
		{
			/* For unsigned inputs, pick a negative sentinel so Float32 rounding cannot collide. */
			if ((bt == GDT_UInt32 || bt == GDT_UInt64) && nd >= 0.0)
				out_nd = -1.0;
			GDALSetRasterNoDataValue(db, out_nd);
		}
		for (p = 0; p < pixels; p++)
		{
			double v = in_d[p];
			if (has_nd && (v == nd || (isnan(nd) && isnan(v))))
				out_f[p] = (float)out_nd;
			else
				out_f[p] = (float)v;
		}
		if (GDALRasterIO(db, GF_Write, 0, 0, (int)w, (int)h, out_f, (int)w, (int)h, GDT_Float32, 0, 0) !=
		    CE_None)
		{
			rtdealloc(in_d);
			rtdealloc(out_f);
			return 0;
		}
		rtdealloc(in_d);
		rtdealloc(out_f);
		return 1;
	}

	{
		double *in_d = (double *)rtalloc(pixels * sizeof(double));
		uint16_t *out_u = (uint16_t *)rtalloc(pixels * sizeof(uint16_t));
		uint16_t out_nd_u16 = 0u;
		if (!in_d || !out_u ||
		    GDALRasterIO(sb, GF_Read, 0, 0, (int)w, (int)h, in_d, (int)w, (int)h, GDT_Float64, 0, 0) != CE_None)
		{
			if (in_d)
				rtdealloc(in_d);
			if (out_u)
				rtdealloc(out_u);
			return 0;
		}
		if (has_nd)
		{
			out_nd_u16 = (nd >= 0.0 && nd <= 65535.0 && floor(nd) == nd) ? (uint16_t)nd : 0u;
			GDALSetRasterNoDataValue(db, (double)out_nd_u16);
		}
		for (p = 0; p < pixels; p++)
		{
			double v = in_d[p];
			if (has_nd && (v == nd || (isnan(nd) && isnan(v))))
				out_u[p] = out_nd_u16;
			else if (!isfinite(v) || v <= 0.0)
				out_u[p] = 0u;
			else if (v >= 65535.0)
				out_u[p] = 65535u;
			else
				out_u[p] = (uint16_t)floor(v + 0.5);
		}
		if (GDALRasterIO(db, GF_Write, 0, 0, (int)w, (int)h, out_u, (int)w, (int)h, GDT_UInt16, 0, 0) !=
		    CE_None)
		{
			rtdealloc(in_d);
			rtdealloc(out_u);
			return 0;
		}
		rtdealloc(in_d);
		rtdealloc(out_u);
		return 1;
	}
}

static int
promote_u8_band_from_u16(GDALRasterBandH sb,
			 GDALRasterBandH db,
			 const unsigned char *raw_u8,
			 const uint16_t *dq_u16,
			 uint32_t w,
			 uint32_t h,
			 size_t pixels,
			 rt_hdr_mode mode)
{
	int is_alpha = (GDALGetRasterColorInterpretation(sb) == GCI_AlphaBand);
	int has_nd = 0;
	double nd = GDALGetRasterNoDataValue(sb, &has_nd);
	size_t p;

	if (mode == RT_HDR_32BF)
	{
		float *out_f = (float *)rtalloc(pixels * sizeof(float));
		double *lut16 = NULL;
		int use_sentinel = 0;
		int nd_byte = -1;
		double out_nd = nd;
		if (!out_f)
			return 0;
		if (!is_alpha)
		{
			lut16 = (double *)rtalloc(65536u * sizeof(double));
			if (!lut16)
			{
				rtdealloc(out_f);
				return 0;
			}
			for (p = 0; p < 65536u; p++)
				lut16[p] = rtloader_hdr_srgb_to_linear((double)p / 65535.0);
		}
		if (has_nd)
		{
			if (nd >= 0.0 && nd <= 255.0 && floor(nd) == nd)
			{
				use_sentinel = 1;
				nd_byte = (int)nd;
				out_nd = (nd > 1.0) ? nd : -1.0;
			}
			GDALSetRasterNoDataValue(db, out_nd);
		}
		for (p = 0; p < pixels; p++)
		{
			if (use_sentinel && (int)raw_u8[p] == nd_byte)
				out_f[p] = (float)out_nd;
			else if (is_alpha)
				out_f[p] = (float)((double)raw_u8[p] / 255.0);
			else
				out_f[p] = (float)lut16[dq_u16[p]];
		}
		if (lut16)
			rtdealloc(lut16);
		if (GDALRasterIO(db, GF_Write, 0, 0, (int)w, (int)h, out_f, (int)w, (int)h, GDT_Float32, 0, 0) != CE_None)
		{
			rtdealloc(out_f);
			return 0;
		}
		rtdealloc(out_f);
		return 1;
	}
	else
	{
		uint16_t *out_u = (uint16_t *)rtalloc(pixels * sizeof(uint16_t));
		if (!out_u)
			return 0;
		if (has_nd)
		{
			if (nd >= 0.0 && nd <= 255.0 && floor(nd) == nd)
				GDALSetRasterNoDataValue(db, (double)((uint32_t)nd * 257u));
			else
				GDALSetRasterNoDataValue(db, nd);
		}
		for (p = 0; p < pixels; p++)
			out_u[p] = is_alpha ? (uint16_t)((uint32_t)raw_u8[p] * 257u) : dq_u16[p];
		if (GDALRasterIO(db, GF_Write, 0, 0, (int)w, (int)h, out_u, (int)w, (int)h, GDT_UInt16, 0, 0) != CE_None)
		{
			rtdealloc(out_u);
			return 0;
		}
		rtdealloc(out_u);
		return 1;
	}
}

static GDALDatasetH
promote_non_hdr_dataset(GDALDatasetH src, rt_hdr_mode mode, int dequantize, const char *path)
{
	int nbands = GDALGetRasterCount(src);
	int w = GDALGetRasterXSize(src);
	int h = GDALGetRasterYSize(src);
	GDALDataType target_dt = (mode == RT_HDR_32BF) ? GDT_Float32 : GDT_UInt16;
	int all_match = 1;
	int all_u8 = 1;
	int i;
	size_t pixels = 0;
	GDALDriverH drv;
	GDALDatasetH dst;

	if (nbands <= 0 || w <= 0 || h <= 0)
		return src;

	for (i = 1; i <= nbands; i++)
	{
		GDALDataType bt = GDALGetRasterDataType(GDALGetRasterBand(src, i));
		if (GDALDataTypeIsComplex(bt))
		{
			rterror(_("Complex pixel type in band %d is not supported with --hdr: %s"), i, path);
			GDALClose(src);
			return NULL;
		}
		if (bt != target_dt)
			all_match = 0;
		if (bt != GDT_Byte)
			all_u8 = 0;
	}
	if (all_match)
		return src;

	/* Preflight complete output buffer size BEFORE calling GDALCreate(). */
	if (!check_output_size(w, h, nbands, mode, &pixels, NULL))
	{
		rterror(_("Output buffer exceeds maximum allocation size for %s"), path);
		GDALClose(src);
		return NULL;
	}

	drv = GDALGetDriverByName("MEM");
	if (!drv)
	{
		rterror(_("GDAL MEM driver is unavailable"));
		GDALClose(src);
		return NULL;
	}
	dst = GDALCreate(drv, "", w, h, nbands, target_dt, NULL);
	if (!dst)
	{
		rterror(_("Failed to create GDAL MEM dataset for %s"), path);
		GDALClose(src);
		return NULL;
	}

	/* Apply joint ST_Dequantize to 8-bit 1/3/4-band non-HDR images when enabled. */
	if (dequantize && all_u8 && (nbands == 1 || nbands == 3 || nbands == 4) && w <= UINT16_MAX && h <= UINT16_MAX)
	{
		unsigned char *raw[4] = {NULL, NULL, NULL, NULL};
		int has_nd[4] = {0, 0, 0, 0};
		double nd_vals[4] = {0.0, 0.0, 0.0, 0.0};
		rt_raster dq_rast = NULL;
		int ok = 1;

		for (i = 0; i < nbands; i++)
		{
			GDALRasterBandH sb = GDALGetRasterBand(src, i + 1);
			if (!read_plane_u8(src, i + 1, (uint32_t)w, (uint32_t)h, &raw[i]))
			{
				ok = 0;
				break;
			}
			nd_vals[i] = GDALGetRasterNoDataValue(sb, &has_nd[i]);
		}
		if (ok)
			dq_rast = dequantize_u8_planes(
			    (const unsigned char *const *)raw, (uint32_t)nbands, (uint32_t)w, (uint32_t)h, has_nd, nd_vals);
		if (!dq_rast)
			ok = 0;
		for (i = 0; ok && i < nbands; i++)
		{
			rt_band b = rt_raster_get_band(dq_rast, i);
			const uint16_t *dq_u16 = b ? (const uint16_t *)rt_band_get_data(b) : NULL;
			if (!dq_u16 || !promote_u8_band_from_u16(GDALGetRasterBand(src, i + 1),
								  GDALGetRasterBand(dst, i + 1),
								  raw[i],
								  dq_u16,
								  (uint32_t)w,
								  (uint32_t)h,
								  pixels,
								  mode))
				ok = 0;
		}
		if (dq_rast)
			rt_raster_destroy_with_bands(dq_rast);
		free_planes(raw, 4);
		if (!ok)
		{
			rterror(_("Failed to dequantize/promote non-HDR image %s"), path);
			GDALClose(dst);
			GDALClose(src);
			return NULL;
		}
		copy_dataset_metadata(src, dst, 0);
		GDALClose(src);
		return dst;
	}

	for (i = 1; i <= nbands; i++)
	{
		if (!promote_band(GDALGetRasterBand(src, i), GDALGetRasterBand(dst, i), (uint32_t)w, (uint32_t)h, pixels, mode))
		{
			rterror(_("Failed to promote band %d for %s"), i, path);
			GDALClose(dst);
			GDALClose(src);
			return NULL;
		}
	}

	copy_dataset_metadata(src, dst, 0);
	GDALClose(src);
	return dst;
}

#ifdef HAVE_LIBHEIF
static int
is_heif_brand(const unsigned char *b)
{
	return memcmp(b, "heic", 4) == 0 || memcmp(b, "heix", 4) == 0 || memcmp(b, "hevc", 4) == 0 ||
	       memcmp(b, "hevx", 4) == 0 || memcmp(b, "mif1", 4) == 0 || memcmp(b, "msf1", 4) == 0 ||
	       memcmp(b, "miaf", 4) == 0 || memcmp(b, "tmap", 4) == 0;
}

/* Returns: 1 read HEIF into *out_buf and *out_len, 0 non-HEIF (or missing), -1 fatal I/O/size error. */
static int
read_file_if_heif(const char *path, unsigned char **out_buf, size_t *out_len)
{
	VSILFILE *fp;
	unsigned char hdr[64];
	size_t nread;
	uint32_t box_size;
	size_t scan_end;
	size_t off;
	int matched = 0;
	vsi_l_offset file_size;
	unsigned char *buf;

	*out_buf = NULL;
	*out_len = 0;
	fp = VSIFOpenL(path, "rb");
	if (!fp)
		return 0;
	nread = VSIFReadL(hdr, 1, sizeof(hdr), fp);
	if (nread < 12 || memcmp(hdr + 4, "ftyp", 4) != 0)
	{
		VSIFCloseL(fp);
		return 0;
	}
	box_size = read_u32(hdr, 0);
	if (is_heif_brand(hdr + 8))
		matched = 1;
	scan_end = nread;
	if (box_size >= 16u && (size_t)box_size < scan_end)
		scan_end = (size_t)box_size;
	for (off = 16; !matched && off + 4 <= scan_end; off += 4)
	{
		if (is_heif_brand(hdr + off))
			matched = 1;
	}
	if (!matched)
	{
		VSIFCloseL(fp);
		return 0;
	}
	if (VSIFSeekL(fp, 0, SEEK_END) != 0)
	{
		VSIFCloseL(fp);
		return -1;
	}
	file_size = VSIFTellL(fp);
	if (file_size < 16 || file_size > (vsi_l_offset)RT_MAX_ALLOC_SIZE)
	{
		VSIFCloseL(fp);
		return -1;
	}
	if (VSIFSeekL(fp, 0, SEEK_SET) != 0)
	{
		VSIFCloseL(fp);
		return -1;
	}
	buf = (unsigned char *)rtalloc((size_t)file_size);
	if (!buf)
	{
		VSIFCloseL(fp);
		return -1;
	}
	if (VSIFReadL(buf, 1, (size_t)file_size, fp) != (size_t)file_size)
	{
		rtdealloc(buf);
		VSIFCloseL(fp);
		return -1;
	}
	if (VSIFCloseL(fp) != 0)
	{
		rtdealloc(buf);
		return -1;
	}
	*out_buf = buf;
	*out_len = (size_t)file_size;
	return 1;
}

static int
extract_heif_apple_metadata(struct heif_image_handle *pri, struct heif_image_handle *aux, rt_hdr_metadata *meta_out)
{
	int found_xmp = 0;
	int has_hr = 0;
	rt_hdr_metadata meta;
	int n_meta;
	heif_item_id *mids = NULL;
	int i;

	rtloader_hdr_metadata_init(&meta);
	n_meta = heif_image_handle_get_number_of_metadata_blocks(aux, "mime");
	if (n_meta > 0)
	{
		mids = (heif_item_id *)rtalloc((size_t)n_meta * sizeof(heif_item_id));
		if (mids)
		{
			int got = heif_image_handle_get_list_of_metadata_block_IDs(aux, "mime", mids, n_meta);
			for (i = 0; i < got && !has_hr; i++)
			{
				const char *ct = heif_image_handle_get_metadata_content_type(aux, mids[i]);
				size_t sz = heif_image_handle_get_metadata_size(aux, mids[i]);
				unsigned char *mbuf;
				struct heif_error err;
				if (sz == 0 || sz > RT_MAX_ALLOC_SIZE)
					continue;
				if (ct && ct[0] != '\0' && strstr(ct, "rdf+xml") == NULL && strstr(ct, "xml") == NULL)
					continue;
				mbuf = (unsigned char *)rtalloc(sz + 1);
				if (!mbuf)
					continue;
				err = heif_image_handle_get_metadata(aux, mids[i], mbuf);
				if (err.code == heif_error_Ok)
				{
					rt_hdr_metadata cand;
					int cand_hr = 0;
					mbuf[sz] = '\0';
					if (rtloader_hdr_parse_xmp_apple_hdrgm(
						(const char *)mbuf, sz, &cand, &cand_hr))
					{
						found_xmp = 1;
						meta = cand;
						has_hr = cand_hr;
					}
				}
				rtdealloc(mbuf);
			}
			rtdealloc(mids);
		}
	}

	if (!has_hr)
	{
		int n_exif = heif_image_handle_get_number_of_metadata_blocks(pri, "Exif");
		if (n_exif > 0)
		{
			mids = (heif_item_id *)rtalloc((size_t)n_exif * sizeof(heif_item_id));
			if (mids)
			{
				int got = heif_image_handle_get_list_of_metadata_block_IDs(pri, "Exif", mids, n_exif);
				for (i = 0; i < got && !has_hr; i++)
				{
					size_t sz = heif_image_handle_get_metadata_size(pri, mids[i]);
					unsigned char *ebuf;
					struct heif_error err;
					if (sz < 12 || sz > RT_MAX_ALLOC_SIZE)
						continue;
					ebuf = (unsigned char *)rtalloc(sz);
					if (!ebuf)
						continue;
					err = heif_image_handle_get_metadata(pri, mids[i], ebuf);
					if (err.code == heif_error_Ok)
					{
						uint32_t tiff_off = read_u32(ebuf, 0);
						double m33 = 0.0, m48 = 0.0;
						if ((size_t)tiff_off <= sz - 4u &&
						    rtloader_hdr_parse_apple_makernote_exif(
							ebuf + 4u + tiff_off, sz - 4u - tiff_off, &m33, &m48))
						{
							rtloader_hdr_metadata_init(&meta);
							meta.has_gainmap = 1;
							meta.is_apple_hdr = 1;
							meta.apple_headroom =
							    rtloader_hdr_apple_headroom_from_makernote(m33, m48);
							meta.hdr_capacity_min = 0.0;
							meta.hdr_capacity_max = log2(meta.apple_headroom);
							has_hr = 1;
							found_xmp = 1;
						}
					}
					rtdealloc(ebuf);
				}
				rtdealloc(mids);
			}
		}
	}

	if (!found_xmp || !has_hr || !validate_metadata(&meta, 1))
		return 0;
	*meta_out = meta;
	return 1;
}

static int
heif_handle_is_display_p3(struct heif_image_handle *pri, int *has_icc_out)
{
	struct heif_color_profile_nclx *nclx = NULL;
	struct heif_error err;
	int is_p3 = 0;
	size_t icc_sz;

	if (has_icc_out)
		*has_icc_out = 0;

	err = heif_image_handle_get_nclx_color_profile(pri, &nclx);
	if (err.code == heif_error_Ok && nclx)
	{
		if (nclx->color_primaries == heif_color_primaries_SMPTE_EG_432_1)
			is_p3 = 1;
		heif_nclx_color_profile_free(nclx);
	}

	icc_sz = heif_image_handle_get_raw_color_profile_size(pri);
	if (icc_sz > 0u)
	{
		if (has_icc_out)
			*has_icc_out = 1;
		if (!is_p3 && icc_sz <= 1048576u)
		{
			unsigned char *icc_buf = (unsigned char *)rtalloc(icc_sz);
			if (icc_buf)
			{
				err = heif_image_handle_get_raw_color_profile(pri, icc_buf);
				if (err.code == heif_error_Ok && rtloader_hdr_icc_is_display_p3(icc_buf, icc_sz))
					is_p3 = 1;
				rtdealloc(icc_buf);
			}
		}
	}
	return is_p3;
}

static int
heif_file_has_hdr(const char *path)
{
	unsigned char *file_buf = NULL;
	size_t file_len = 0;
	struct heif_context *ctx = NULL;
	struct heif_image_handle *pri = NULL;
	struct heif_image_handle *aux = NULL;
	heif_item_id *aids = NULL;
	struct heif_error err;
	rt_hdr_metadata meta;
	int filter = LIBHEIF_AUX_IMAGE_FILTER_OMIT_ALPHA | LIBHEIF_AUX_IMAGE_FILTER_OMIT_DEPTH;
	int n_aux, i;
	int found = 0;

	if (read_file_if_heif(path, &file_buf, &file_len) <= 0)
		return 0;
	do
	{
		ctx = heif_context_alloc();
		if (!ctx)
			break;
		err = heif_context_read_from_memory_without_copy(ctx, file_buf, file_len, NULL);
		if (err.code != heif_error_Ok)
			break;
		err = heif_context_get_primary_image_handle(ctx, &pri);
		if (err.code != heif_error_Ok)
			break;
		n_aux = heif_image_handle_get_number_of_auxiliary_images(pri, filter);
		if (n_aux <= 0)
			break;
		aids = (heif_item_id *)rtalloc((size_t)n_aux * sizeof(heif_item_id));
		if (!aids)
			break;
		n_aux = heif_image_handle_get_list_of_auxiliary_image_IDs(pri, filter, aids, n_aux);
		for (i = 0; i < n_aux; i++)
		{
			struct heif_image_handle *cand = NULL;
			const char *aux_type = NULL;
			err = heif_image_handle_get_auxiliary_image_handle(pri, aids[i], &cand);
			if (err.code != heif_error_Ok || !cand)
				continue;
			err = heif_image_handle_get_auxiliary_type(cand, &aux_type);
			if (err.code == heif_error_Ok && aux_type && strcmp(aux_type, HDR_APPLE_AUX_TYPE) == 0)
			{
				heif_image_handle_release_auxiliary_type(cand, &aux_type);
				aux = cand;
				break;
			}
			if (aux_type)
				heif_image_handle_release_auxiliary_type(cand, &aux_type);
			heif_image_handle_release(cand);
		}
		if (aux && extract_heif_apple_metadata(pri, aux, &meta))
			found = 1;
	} while (0);

	if (aux)
		heif_image_handle_release(aux);
	if (aids)
		rtdealloc(aids);
	if (pri)
		heif_image_handle_release(pri);
	if (ctx)
		heif_context_free(ctx);
	if (file_buf)
		rtdealloc(file_buf);
	return found;
}

/* Returns: 1 decoded HDR HEIC dataset in *out_ds, 0 not an HDR HEIC (fall back to GDAL), -1 fatal error. */
static int
open_heic_hdr(const char *path, rt_hdr_mode mode, int dequantize, int p3_to_srgb, GDALDatasetH *out_ds)
{
	unsigned char *file_buf = NULL;
	size_t file_len = 0;
	int read_rc;
	struct heif_context *ctx = NULL;
	struct heif_image_handle *pri = NULL;
	struct heif_image_handle *aux = NULL;
	struct heif_image *pri_img = NULL;
	struct heif_image *aux_img = NULL;
	struct heif_error err;
	heif_item_id *aids = NULL;
	int n_aux;
	int i;
	rt_hdr_metadata meta;
	uint32_t w = 0, h = 0, gw = 0, gh = 0;
	unsigned char *sdr_planes[3] = {NULL, NULL, NULL};
	unsigned char *gm_planes[3] = {NULL, NULL, NULL};
	size_t plane_pixels = 0, total_bytes = 0;
	void *out_buf = NULL;
	GDALDatasetH meta_ds = NULL;
	int rc = 0;
	int filter = LIBHEIF_AUX_IMAGE_FILTER_OMIT_ALPHA | LIBHEIF_AUX_IMAGE_FILTER_OMIT_DEPTH;

	*out_ds = NULL;
	read_rc = read_file_if_heif(path, &file_buf, &file_len);
	if (read_rc < 0)
	{
		rterror(_("Failed to read HEIF input for --hdr decoding: %s"), path);
		return -1;
	}
	if (read_rc == 0)
		return 0;

	do
	{
		const uint8_t *pri_data;
		int pri_stride = 0;
		const uint8_t *gm_data;
		int gm_stride = 0;
		uint32_t x, y;

		ctx = heif_context_alloc();
		if (!ctx)
		{
			rc = -1;
			break;
		}
		err = heif_context_read_from_memory_without_copy(ctx, file_buf, file_len, NULL);
		if (err.code != heif_error_Ok)
		{
			rc = 0; /* Let GDAL handle invalid/non-standard containers */
			break;
		}
		err = heif_context_get_primary_image_handle(ctx, &pri);
		if (err.code != heif_error_Ok)
		{
			rc = 0;
			break;
		}
		n_aux = heif_image_handle_get_number_of_auxiliary_images(pri, filter);
		if (n_aux <= 0)
		{
			rc = 0;
			break;
		}
		aids = (heif_item_id *)rtalloc((size_t)n_aux * sizeof(heif_item_id));
		if (!aids)
		{
			rc = -1;
			break;
		}
		n_aux = heif_image_handle_get_list_of_auxiliary_image_IDs(pri, filter, aids, n_aux);
		for (i = 0; i < n_aux; i++)
		{
			struct heif_image_handle *cand = NULL;
			const char *aux_type = NULL;
			err = heif_image_handle_get_auxiliary_image_handle(pri, aids[i], &cand);
			if (err.code != heif_error_Ok || !cand)
				continue;
			err = heif_image_handle_get_auxiliary_type(cand, &aux_type);
			if (err.code == heif_error_Ok && aux_type && strcmp(aux_type, HDR_APPLE_AUX_TYPE) == 0)
			{
				heif_image_handle_release_auxiliary_type(cand, &aux_type);
				aux = cand;
				break;
			}
			if (aux_type)
				heif_image_handle_release_auxiliary_type(cand, &aux_type);
			heif_image_handle_release(cand);
		}
		if (!aux)
		{
			rc = 0;
			break;
		}
		if (!extract_heif_apple_metadata(pri, aux, &meta))
		{
			rc = 0;
			break;
		}

		err = heif_decode_image(pri, &pri_img, heif_colorspace_RGB, heif_chroma_interleaved_RGB, NULL);
		if (err.code != heif_error_Ok || !pri_img)
		{
			rterror(_("Failed to decode HEIC primary image in %s: %s"), path, err.message ? err.message : "");
			rc = -1;
			break;
		}
		if (heif_image_get_bits_per_pixel_range(pri_img, heif_channel_interleaved) != 8)
		{
			rtwarn(_("Non-8-bit HEIC primary image in %s; falling back to non-HDR decode"), path);
			rc = 0;
			break;
		}
		err = heif_decode_image(aux, &aux_img, heif_colorspace_monochrome, heif_chroma_monochrome, NULL);
		if (err.code != heif_error_Ok || !aux_img)
		{
			rterror(_("Failed to decode HEIC HDR gain map in %s: %s"), path, err.message ? err.message : "");
			rc = -1;
			break;
		}

		w = (uint32_t)heif_image_get_width(pri_img, heif_channel_interleaved);
		h = (uint32_t)heif_image_get_height(pri_img, heif_channel_interleaved);
		gw = (uint32_t)heif_image_get_width(aux_img, heif_channel_Y);
		gh = (uint32_t)heif_image_get_height(aux_img, heif_channel_Y);
		if (w == 0 || h == 0 || gw == 0 || gh == 0 || w > (uint32_t)INT_MAX || h > (uint32_t)INT_MAX ||
		    !check_output_size((int)w, (int)h, 3, mode, &plane_pixels, &total_bytes))
		{
			rterror(_("HEIC HDR output buffer exceeds maximum allocation size for %s"), path);
			rc = -1;
			break;
		}

		pri_data = heif_image_get_plane_readonly(pri_img, heif_channel_interleaved, &pri_stride);
		gm_data = heif_image_get_plane_readonly(aux_img, heif_channel_Y, &gm_stride);
		if (!pri_data || !gm_data || pri_stride < (int)w * 3 || gm_stride < (int)gw)
		{
			rterror(_("Invalid HEIC plane layout in %s"), path);
			rc = -1;
			break;
		}

		for (i = 0; i < 3; i++)
		{
			sdr_planes[i] = (unsigned char *)rtalloc(plane_pixels);
			if (!sdr_planes[i])
				break;
		}
		if (i < 3)
		{
			rc = -1;
			break;
		}
		for (y = 0; y < h; y++)
		{
			const uint8_t *row = pri_data + (size_t)y * (size_t)pri_stride;
			size_t dst_off = (size_t)y * w;
			for (x = 0; x < w; x++)
			{
				sdr_planes[0][dst_off + x] = row[x * 3 + 0];
				sdr_planes[1][dst_off + x] = row[x * 3 + 1];
				sdr_planes[2][dst_off + x] = row[x * 3 + 2];
			}
		}

		gm_planes[0] = (unsigned char *)rtalloc((size_t)gw * gh);
		if (!gm_planes[0])
		{
			rc = -1;
			break;
		}
		for (y = 0; y < gh; y++)
			memcpy(gm_planes[0] + (size_t)y * gw, gm_data + (size_t)y * (size_t)gm_stride, gw);

		/* Guard against an unrotated auxiliary gain map paired with a rotated primary. */
		if ((w > h && gw < gh) || (w < h && gw > gh))
		{
			unsigned char *rot = NULL;
			uint32_t rw = 0, rh = 0;
			rtwarn(_("HEIC gain map %ux%u orientation differs from primary %ux%u in %s; rotating 270 deg CCW"),
			       gw,
			       gh,
			       w,
			       h,
			       path);
			if (!rtloader_hdr_rotate_plane_u8(gm_planes[0], gw, gh, 270, &rot, &rw, &rh))
			{
				rc = -1;
				break;
			}
			rtdealloc(gm_planes[0]);
			gm_planes[0] = rot;
			gw = rw;
			gh = rh;
		}

		int has_icc = 0;
		int is_p3 = heif_handle_is_display_p3(pri, &has_icc);
		int apply_p3 = (p3_to_srgb && is_p3) ? 1 : 0;
		if (has_icc && !apply_p3)
			rtwarn(_("Embedded ICC profile is not color-managed during --hdr decoding; using sRGB transfer"));

		out_buf = rtalloc(total_bytes);
		if (!out_buf)
		{
			rc = -1;
			break;
		}
		if (!rtloader_hdr_reconstruct_opts((const unsigned char *const *)sdr_planes,
						   NULL,
						   3,
						   w,
						   h,
						   (const unsigned char *const *)gm_planes,
						   1,
						   gw,
						   gh,
						   &meta,
						   mode,
						   dequantize,
						   apply_p3,
						   out_buf))
		{
			rterror(_("HEIC HDR gain-map reconstruction failed for %s"), path);
			rc = -1;
			break;
		}

		meta_ds = GDALOpenShared(path, GA_ReadOnly);
		if (meta_ds && (GDALGetRasterXSize(meta_ds) != (int)w || GDALGetRasterYSize(meta_ds) != (int)h))
		{
			GDALClose(meta_ds);
			meta_ds = NULL;
		}
		*out_ds = create_mem_from_buffer(w, h, 3, mode, out_buf, meta_ds);
		if (!*out_ds)
		{
			rterror(_("Failed to create GDAL MEM dataset for %s"), path);
			rc = -1;
			break;
		}
		rc = 1;
	} while (0);

	if (meta_ds)
		GDALClose(meta_ds);
	if (out_buf)
		rtdealloc(out_buf);
	free_planes(gm_planes, 3);
	free_planes(sdr_planes, 3);
	if (aux_img)
		heif_image_release(aux_img);
	if (pri_img)
		heif_image_release(pri_img);
	if (aux)
		heif_image_handle_release(aux);
	if (aids)
		rtdealloc(aids);
	if (pri)
		heif_image_handle_release(pri);
	if (ctx)
		heif_context_free(ctx);
	if (file_buf)
		rtdealloc(file_buf);
	return rc;
}
#endif /* HAVE_LIBHEIF */

/* Returns: 1 read JPEG into *out_buf and *out_len, 0 non-JPEG (or missing), -1 fatal I/O or size error. */
static int
read_file_if_jpeg(const char *path, unsigned char **out_buf, size_t *out_len)
{
	VSILFILE *fp;
	unsigned char magic[2];
	vsi_l_offset file_size;
	unsigned char *buf;

	*out_buf = NULL;
	*out_len = 0;
	fp = VSIFOpenL(path, "rb");
	if (!fp)
		return 0;
	if (VSIFReadL(magic, 1, 2, fp) != 2 || magic[0] != 0xFF || magic[1] != 0xD8)
	{
		if (VSIFCloseL(fp) != 0)
			return -1;
		return 0;
	}
	if (VSIFSeekL(fp, 0, SEEK_END) != 0)
	{
		VSIFCloseL(fp);
		return -1;
	}
	file_size = VSIFTellL(fp);
	if (file_size < 4 || file_size > (vsi_l_offset)RT_MAX_ALLOC_SIZE)
	{
		VSIFCloseL(fp);
		return -1;
	}
	if (VSIFSeekL(fp, 0, SEEK_SET) != 0)
	{
		VSIFCloseL(fp);
		return -1;
	}
	buf = (unsigned char *)rtalloc((size_t)file_size);
	if (!buf)
	{
		VSIFCloseL(fp);
		return -1;
	}
	if (VSIFReadL(buf, 1, (size_t)file_size, fp) != (size_t)file_size)
	{
		rtdealloc(buf);
		VSIFCloseL(fp);
		return -1;
	}
	if (VSIFCloseL(fp) != 0)
	{
		rtdealloc(buf);
		return -1;
	}
	*out_buf = buf;
	*out_len = (size_t)file_size;
	return 1;
}

static int
jpeg_stream_maybe_hdr(VSILFILE *fp)
{
	unsigned char buf[2];
	if (VSIFSeekL(fp, 2, SEEK_SET) != 0)
		return 0;
	for (;;)
	{
		unsigned char marker;
		uint16_t seg_len;
		size_t payload_len;
		if (VSIFReadL(buf, 1, 1, fp) != 1 || buf[0] != 0xFF)
			return 0;
		do
		{
			if (VSIFReadL(&marker, 1, 1, fp) != 1)
				return 0;
		} while (marker == 0xFF);
		if (marker == 0xD9 || marker == 0xDA)
			return 0;
		if (marker == 0x00 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7))
			continue;
		if (VSIFReadL(buf, 1, 2, fp) != 2)
			return 0;
		seg_len = read_be16(buf);
		if (seg_len < 2)
			return 0;
		payload_len = (size_t)seg_len - 2u;
		if (marker == 0xE2 && payload_len >= HDR_MPF_SIG_LEN)
		{
			unsigned char sig[32];
			size_t want = payload_len < sizeof(sig) ? payload_len : sizeof(sig);
			if (VSIFReadL(sig, 1, want, fp) != want)
				return 0;
			if (want >= HDR_MPF_SIG_LEN && memcmp(sig, HDR_MPF_SIG, HDR_MPF_SIG_LEN) == 0)
				return 1;
			if (want >= HDR_ISO_SIG_LEN && memcmp(sig, HDR_ISO_SIG, HDR_ISO_SIG_LEN) == 0)
				return 1;
			if (payload_len > want && VSIFSeekL(fp, (vsi_l_offset)(payload_len - want), SEEK_CUR) != 0)
				return 0;
		}
		else if (marker == 0xE1 && payload_len > HDR_XMP_SIG_LEN && payload_len <= 65536u)
		{
			unsigned char *seg = (unsigned char *)rtalloc(payload_len);
			int hit = 0;
			if (!seg)
				return 0;
			if (VSIFReadL(seg, 1, payload_len, fp) != payload_len)
			{
				rtdealloc(seg);
				return 0;
			}
			if (memcmp(seg, HDR_XMP_SIG, HDR_XMP_SIG_LEN) == 0)
			{
				const char *xmp = (const char *)(seg + HDR_XMP_SIG_LEN);
				size_t xlen = payload_len - HDR_XMP_SIG_LEN;
				if (ascii_contains_ci(xmp, xlen, "hdrgm") ||
				    ascii_contains_ci(xmp, xlen, "HDRGainMap") ||
				    ascii_contains_ci(xmp, xlen, "Container:Directory") ||
				    ascii_contains_ci(xmp, xlen, "GainMap"))
					hit = 1;
			}
			rtdealloc(seg);
			if (hit)
				return 1;
		}
		else
		{
			if (VSIFSeekL(fp, (vsi_l_offset)payload_len, SEEK_CUR) != 0)
				return 0;
		}
	}
}

int
rtloader_hdr_file_has_hdr(const char *path)
{
	VSILFILE *fp;
	unsigned char hdr[64];
	size_t nread;

	if (!path)
		return 0;
	fp = VSIFOpenL(path, "rb");
	if (!fp)
		return 0;
	nread = VSIFReadL(hdr, 1, sizeof(hdr), fp);
	if (nread >= 12 && memcmp(hdr + 4, "ftyp", 4) == 0)
	{
		VSIFCloseL(fp);
#ifdef HAVE_LIBHEIF
		return heif_file_has_hdr(path);
#else
		return 0;
#endif
	}
	if (nread >= 4 && hdr[0] == 0xFF && hdr[1] == 0xD8)
	{
		int maybe = jpeg_stream_maybe_hdr(fp);
		VSIFCloseL(fp);
		if (maybe)
		{
			unsigned char *file_buf = NULL;
			size_t file_len = 0;
			rt_hdr_probe probe;
			int is_hdr = 0;
			if (read_file_if_jpeg(path, &file_buf, &file_len) > 0)
			{
				if (rtloader_hdr_probe_buffer(file_buf, file_len, &probe) && probe.found_gainmap &&
				    probe.has_metadata)
					is_hdr = 1;
				rtdealloc(file_buf);
			}
			return is_hdr;
		}
		return 0;
	}
	VSIFCloseL(fp);
	return 0;
}

GDALDatasetH
rtloader_hdr_open(const char *path, rt_hdr_mode mode, int dequantize)
{
	return rtloader_hdr_open_opts(path, mode, dequantize, 1);
}

GDALDatasetH
rtloader_hdr_open_opts(const char *path, rt_hdr_mode mode, int dequantize, int p3_to_srgb)
{ return rtloader_hdr_open_ex(path, mode, dequantize, p3_to_srgb, 0); }

GDALDatasetH
rtloader_hdr_open_ex(const char *path, rt_hdr_mode mode, int dequantize, int p3_to_srgb, int use_jpeg_pocs)
{
	static unsigned long seq_id = 0;
	unsigned char *file_buf = NULL;
	size_t file_len = 0;
	int read_rc;
	rt_hdr_probe probe;
	rt_jpeg_pocs_result pocs_res;
	int pocs_ran = 0;
	GDALDatasetH meta_ds = NULL;
	GDALDatasetH pri_ds = NULL;
	GDALDatasetH gm_ds = NULL;
	GDALDatasetH out_ds = NULL;
	VSILFILE *pri_fp = NULL;
	VSILFILE *gm_fp = NULL;
	char pri_vsi[96];
	char gm_vsi[96];
	int pri_linked = 0;
	int gm_linked = 0;
	unsigned char *sdr_planes[3] = {NULL, NULL, NULL};
	unsigned char *alpha_plane = NULL;
	unsigned char *gm_planes[3] = {NULL, NULL, NULL};
	int pri_bands = 0, gm_bands_raw;
	uint32_t color_bands = 0, gm_bands = 0;
	uint32_t w = 0, h = 0, gw, gh;
	uint32_t i;
	size_t total_bytes = 0;
	void *out_buf = NULL;
	const char *const jpeg_drivers[] = {"JPEG", NULL};

	memset(&pocs_res, 0, sizeof(pocs_res));

	if (!path)
		return NULL;
	if (mode == RT_HDR_NONE)
		return GDALOpenShared(path, GA_ReadOnly);

#ifdef HAVE_LIBHEIF
	{
		GDALDatasetH heic_ds = NULL;
		int hrc = open_heic_hdr(path, mode, dequantize, p3_to_srgb, &heic_ds);
		if (hrc > 0)
			return heic_ds;
		if (hrc < 0)
			return NULL;
	}
#endif

	read_rc = read_file_if_jpeg(path, &file_buf, &file_len);
	if (read_rc < 0)
	{
		rterror(_("Failed to read JPEG input for --hdr decoding: %s"), path);
		return NULL;
	}
	if (read_rc == 0 || !rtloader_hdr_probe_buffer(file_buf, file_len, &probe) || !probe.found_gainmap ||
	    !probe.has_metadata)
	{
		if (file_buf)
			rtdealloc(file_buf);
		meta_ds = GDALOpenShared(path, GA_ReadOnly);
		if (!meta_ds)
			return NULL;
		return promote_non_hdr_dataset(meta_ds, mode, dequantize, path);
	}

	seq_id++;
	snprintf(pri_vsi, sizeof(pri_vsi), "/vsimem/postgis_hdr_pri_%lu.jpg", seq_id);
	snprintf(gm_vsi, sizeof(gm_vsi), "/vsimem/postgis_hdr_gm_%lu.jpg", seq_id);

	do
	{
		size_t pri_len = probe.primary_len > 0 ? probe.primary_len : file_len;

		/* Open original path as authoritative source for .jgw / .aux.xml sidecar metadata. */
		meta_ds = GDALOpenShared(path, GA_ReadOnly);

		/* When enabled with libjpeg, decode the base JPEG via exact DQT-constrained
		 * float DCT-POCS before linearization and gain-map reconstruction, skipping
		 * the redundant ST_Dequantize pre-pass. Unsupported encodings (e.g. CMYK,
		 * 12-bit, or builds without libjpeg) fall back cleanly to GDAL + ST_Dequantize. */
		if (use_jpeg_pocs && dequantize)
		{
			int unsupported = 0;
			if (rtloader_jpeg_pocs_decode_buffer_ex(
				file_buf, pri_len, RT_JPEG_POCS_32BF, 0, &pocs_res, &unsupported) &&
			    (pocs_res.num_bands == 1 || pocs_res.num_bands == 3))
			{
				pocs_ran = 1;
				w = (uint32_t)pocs_res.width;
				h = (uint32_t)pocs_res.height;
				color_bands = (uint32_t)pocs_res.num_bands;
				pri_bands = pocs_res.num_bands;
			}
			else if (!unsupported)
			{
				rt_jpeg_pocs_result_free(&pocs_res);
				rterror(_("Failed to decode Ultra HDR primary JPEG with DCT-POCS in %s"), path);
				break;
			}
		}

		if (!pocs_ran)
		{
			pri_fp = VSIFileFromMemBuffer(pri_vsi, file_buf, (vsi_l_offset)pri_len, FALSE);
			if (!pri_fp)
			{
				rterror(_("Failed to create virtual primary JPEG buffer for %s"), path);
				break;
			}
			pri_linked = 1;
			VSIFCloseL(pri_fp);
			pri_fp = NULL;

			pri_ds = GDALOpenEx(pri_vsi, GA_ReadOnly | GDAL_OF_RASTER, jpeg_drivers, NULL, NULL);
			if (!pri_ds)
			{
				rterror(_("Failed to decode Ultra HDR primary JPEG in %s"), path);
				break;
			}
			pri_bands = GDALGetRasterCount(pri_ds);
			w = (uint32_t)GDALGetRasterXSize(pri_ds);
			h = (uint32_t)GDALGetRasterYSize(pri_ds);
		}

		gm_fp = VSIFileFromMemBuffer(
		    gm_vsi, file_buf + probe.gainmap_offset, (vsi_l_offset)probe.gainmap_length, FALSE);
		if (!gm_fp)
		{
			rterror(_("Failed to create virtual gain-map JPEG buffer for %s"), path);
			break;
		}
		gm_linked = 1;
		VSIFCloseL(gm_fp);
		gm_fp = NULL;

		gm_ds = GDALOpenEx(gm_vsi, GA_ReadOnly | GDAL_OF_RASTER, jpeg_drivers, NULL, NULL);
		if (!gm_ds)
		{
			rterror(_("Failed to decode Ultra HDR gain-map JPEG in %s"), path);
			break;
		}

		gm_bands_raw = GDALGetRasterCount(gm_ds);
		if (!check_output_size((int)w, (int)h, pri_bands, mode, NULL, &total_bytes))
		{
			rterror(_("HDR output buffer exceeds maximum allocation size for %s"), path);
			break;
		}
		gw = (uint32_t)GDALGetRasterXSize(gm_ds);
		gh = (uint32_t)GDALGetRasterYSize(gm_ds);

		if (!pocs_ran)
		{
			if (pri_bands == 1)
				color_bands = 1;
			else if (pri_bands == 3)
				color_bands = 3;
			else if (pri_bands == 4 &&
				 GDALGetRasterColorInterpretation(GDALGetRasterBand(pri_ds, 4)) == GCI_AlphaBand)
				color_bands = 3;
			else
			{
				rterror(_("Unsupported primary band count %d in Ultra HDR file %s"), pri_bands, path);
				break;
			}
		}

		if (gm_bands_raw == 1)
			gm_bands = 1;
		else if (gm_bands_raw >= 3)
			gm_bands = 3;
		else
		{
			rterror(_("Unsupported gain-map band count %d in Ultra HDR file %s"), gm_bands_raw, path);
			break;
		}

		if (!pocs_ran)
		{
			for (i = 0; i < color_bands; i++)
			{
				if (!read_plane_u8(pri_ds, (int)(i + 1), w, h, &sdr_planes[i]))
				{
					rterror(_("Failed reading primary band %u in %s"), i + 1, path);
					break;
				}
			}
			if (i < color_bands)
				break;

			if (pri_bands == 4)
			{
				if (!read_plane_u8(pri_ds, 4, w, h, &alpha_plane))
				{
					rterror(_("Failed reading alpha band in %s"), path);
					break;
				}
			}
		}

		for (i = 0; i < gm_bands; i++)
		{
			if (!read_plane_u8(gm_ds, (int)(i + 1), gw, gh, &gm_planes[i]))
			{
				rterror(_("Failed reading gain-map band %u in %s"), i + 1, path);
				break;
			}
		}
		if (i < gm_bands)
			break;

		int apply_p3 = (p3_to_srgb && probe.is_display_p3) ? 1 : 0;
		if (probe.has_icc && !apply_p3 && !probe.meta.use_base_color_space)
			rtwarn(_("ISO 21496-1 alternate color space with ICC profile is not converted; using sRGB transfer"));
		else if (probe.has_icc && !apply_p3)
			rtwarn(_("Embedded ICC profile is not color-managed during --hdr decoding; using sRGB transfer"));

		out_buf = rtalloc(total_bytes);
		if (!out_buf)
		{
			rterror(_("Out of memory allocating HDR buffer for %s"), path);
			break;
		}

		int recon_ok;
		if (pocs_ran)
		{
			recon_ok = rtloader_hdr_reconstruct_f32((const float *const *)pocs_res.f32_bands,
								NULL,
								color_bands,
								w,
								h,
								(const unsigned char *const *)gm_planes,
								gm_bands,
								gw,
								gh,
								&probe.meta,
								mode,
								apply_p3,
								out_buf);
		}
		else
		{
			recon_ok = rtloader_hdr_reconstruct_opts((const unsigned char *const *)sdr_planes,
								 alpha_plane,
								 color_bands,
								 w,
								 h,
								 (const unsigned char *const *)gm_planes,
								 gm_bands,
								 gw,
								 gh,
								 &probe.meta,
								 mode,
								 dequantize,
								 apply_p3,
								 out_buf);
		}
		if (!recon_ok)
		{
			rterror(_("HDR gain-map reconstruction failed for %s"), path);
			break;
		}

		out_ds = create_mem_from_buffer(w, h, (uint32_t)pri_bands, mode, out_buf, meta_ds ? meta_ds : pri_ds);
		if (!out_ds)
			rterror(_("Failed to create GDAL MEM dataset for %s"), path);
	} while (0);

	rt_jpeg_pocs_result_free(&pocs_res);
	if (out_buf)
		rtdealloc(out_buf);
	free_planes(sdr_planes, 3);
	if (alpha_plane)
		rtdealloc(alpha_plane);
	free_planes(gm_planes, 3);
	if (gm_ds)
		GDALClose(gm_ds);
	if (pri_ds)
		GDALClose(pri_ds);
	if (meta_ds)
		GDALClose(meta_ds);
	if (gm_fp)
		VSIFCloseL(gm_fp);
	if (pri_fp)
		VSIFCloseL(pri_fp);
	if (gm_linked)
		VSIUnlink(gm_vsi);
	if (pri_linked)
		VSIUnlink(pri_vsi);
	if (file_buf)
		rtdealloc(file_buf);
	return out_ds;
}
