/*
 * PostGIS Raster - Ultra HDR / ISO 21496-1 gain-map CUnit tests
 *
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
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
 * Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 *
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "CUnit/Basic.h"
#include "cu_tester.h"
#include "cpl_vsi.h"
#include "gdal.h"
#include "../../loader/rtloader_hdr.h"
#include "../../loader/rtloader_jpeg_pocs.h"

static void
put_be16(unsigned char *p, uint16_t v)
{
	p[0] = (unsigned char)((v >> 8) & 0xFFu);
	p[1] = (unsigned char)(v & 0xFFu);
}

static void
put_be32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)((v >> 24) & 0xFFu);
	p[1] = (unsigned char)((v >> 16) & 0xFFu);
	p[2] = (unsigned char)((v >> 8) & 0xFFu);
	p[3] = (unsigned char)(v & 0xFFu);
}

static void
put_le16(unsigned char *p, uint16_t v)
{
	p[0] = (unsigned char)(v & 0xFFu);
	p[1] = (unsigned char)((v >> 8) & 0xFFu);
}

static void
put_le32(unsigned char *p, uint32_t v)
{
	p[0] = (unsigned char)(v & 0xFFu);
	p[1] = (unsigned char)((v >> 8) & 0xFFu);
	p[2] = (unsigned char)((v >> 16) & 0xFFu);
	p[3] = (unsigned char)((v >> 24) & 0xFFu);
}

static size_t
append_bytes(unsigned char *dst, size_t off, const void *src, size_t n)
{
	if (src && n > 0)
		memcpy(dst + off, src, n);
	return off + n;
}

static size_t
append_app_seg(unsigned char *dst,
	       size_t off,
	       unsigned char marker,
	       const void *sig,
	       size_t sig_len,
	       const void *body,
	       size_t body_len)
{
	uint16_t seg_len = (uint16_t)(2 + sig_len + body_len);
	dst[off++] = 0xFF;
	dst[off++] = marker;
	put_be16(dst + off, seg_len);
	off += 2;
	if (sig_len > 0)
		off = append_bytes(dst, off, sig, sig_len);
	if (body_len > 0)
		off = append_bytes(dst, off, body, body_len);
	return off;
}

static size_t
build_iso_payload(unsigned char *out,
		  int is_multi,
		  int use_base_cs,
		  uint32_t base_hr_n,
		  uint32_t base_hr_d,
		  uint32_t alt_hr_n,
		  uint32_t alt_hr_d,
		  const int32_t *gm_min_n,
		  const uint32_t *gm_min_d,
		  const int32_t *gm_max_n,
		  const uint32_t *gm_max_d,
		  const uint32_t *gamma_n,
		  const uint32_t *gamma_d,
		  const int32_t *base_off_n,
		  const uint32_t *base_off_d,
		  const int32_t *alt_off_n,
		  const uint32_t *alt_off_d)
{
	size_t off = 0;
	uint32_t ch = is_multi ? 3u : 1u;
	uint32_t i;

	put_be16(out + off, 0); /* min_version */
	off += 2;
	put_be16(out + off, 0); /* writer_version */
	off += 2;
	out[off++] = (unsigned char)((is_multi ? 0x80u : 0u) | (use_base_cs ? 0x40u : 0u));
	put_be32(out + off, base_hr_n);
	off += 4;
	put_be32(out + off, base_hr_d);
	off += 4;
	put_be32(out + off, alt_hr_n);
	off += 4;
	put_be32(out + off, alt_hr_d);
	off += 4;

	for (i = 0; i < ch; i++)
	{
		put_be32(out + off, (uint32_t)gm_min_n[i]);
		off += 4;
		put_be32(out + off, gm_min_d[i]);
		off += 4;
		put_be32(out + off, (uint32_t)gm_max_n[i]);
		off += 4;
		put_be32(out + off, gm_max_d[i]);
		off += 4;
		put_be32(out + off, gamma_n[i]);
		off += 4;
		put_be32(out + off, gamma_d[i]);
		off += 4;
		put_be32(out + off, (uint32_t)base_off_n[i]);
		off += 4;
		put_be32(out + off, base_off_d[i]);
		off += 4;
		put_be32(out + off, (uint32_t)alt_off_n[i]);
		off += 4;
		put_be32(out + off, alt_off_d[i]);
		off += 4;
	}
	return off;
}

static void
test_hdr_xmp_scalar_ns_and_validation(void)
{
	const char *stub =
	    "<rdf:Description xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" hdrgm:Version=\"1.0\"/>";
	const char *scalar =
	    "<!-- hdrgm:GainMapMax=\"6.0\" -->"
	    "<rdf:Description xmlns:gm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
	    "gm:Version=\"1.0\" "
	    "gm:GainMapMin=\"-0.5\" "
	    "gm:GainMapMax=\"2.3\" "
	    "gm:Gamma=\"1.2\" "
	    "gm:OffsetSDR=\"0.0\" "
	    "gm:OffsetHDR=\"0.015625\" "
	    "gm:HDRCapacityMin=\"0.0\" "
	    "gm:HDRCapacityMax=\"2.3\" "
	    "gm:BaseRenditionIsHDR=\"False\"/>";
	const char *wrong_uri =
	    "<rdf:Description xmlns:hdrgm=\"http://example.invalid/not-hdrgm/\" "
	    "hdrgm:GainMapMax=\"2.0\" hdrgm:HDRCapacityMax=\"2.0\"/>";
	const char *bad_ver =
	    "<rdf:Description xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
	    "hdrgm:Version=\"2.0\" hdrgm:GainMapMax=\"2.0\" hdrgm:HDRCapacityMax=\"2.0\"/>";
	const char *missing_cap =
	    "<rdf:Description xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
	    "hdrgm:GainMapMax=\"2.0\"/>";
	const char *inverted =
	    "<rdf:Description xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
	    "hdrgm:GainMapMin=\"3.0\" hdrgm:GainMapMax=\"2.0\" hdrgm:HDRCapacityMax=\"3.0\"/>";
	const char *bad_gamma =
	    "<rdf:Description xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
	    "hdrgm:GainMapMax=\"2.0\" hdrgm:Gamma=\"0.0\" hdrgm:HDRCapacityMax=\"2.0\"/>";
	const char *bad_bool =
	    "<rdf:Description xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
	    "hdrgm:Version=\"1.0\" hdrgm:GainMapMax=\"2.0\" hdrgm:HDRCapacityMax=\"2.0\" hdrgm:BaseRenditionIsHDR=\"maybe\"/>";
	const char *missing_ver =
	    "<rdf:Description xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
	    "hdrgm:GainMapMax=\"2.0\" hdrgm:HDRCapacityMax=\"2.0\"/>";
	const char *equal_cap =
	    "<rdf:Description xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
	    "hdrgm:Version=\"1.0\" hdrgm:GainMapMax=\"2.0\" hdrgm:HDRCapacityMin=\"2.0\" hdrgm:HDRCapacityMax=\"2.0\"/>";
	const char *neg_off =
	    "<rdf:Description xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
	    "hdrgm:Version=\"1.0\" hdrgm:GainMapMax=\"2.0\" hdrgm:HDRCapacityMax=\"2.0\" hdrgm:OffsetSDR=\"-0.1\"/>";
	rt_hdr_metadata meta;

	CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_hdrgm(stub, strlen(stub), &meta), 0);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_hdrgm(scalar, strlen(scalar), &meta), 1);
	CU_ASSERT_EQUAL(meta.has_gainmap, 1);
	CU_ASSERT_EQUAL(meta.is_iso_21496, 0);
	CU_ASSERT_EQUAL(meta.is_multichannel, 0);
	CU_ASSERT_EQUAL(meta.base_rendition_is_hdr, 0);
	CU_ASSERT_DOUBLE_EQUAL(meta.gain_map_min[0], -0.5, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.gain_map_max[2], 2.3, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.gamma[1], 1.2, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.offset_sdr[0], 0.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.offset_hdr[0], 0.015625, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.hdr_capacity_max, 2.3, 1e-12);

	CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_hdrgm(wrong_uri, strlen(wrong_uri), &meta), 0);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_hdrgm(bad_ver, strlen(bad_ver), &meta), -1);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_hdrgm(missing_cap, strlen(missing_cap), &meta), -1);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_hdrgm(inverted, strlen(inverted), &meta), -1);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_hdrgm(bad_gamma, strlen(bad_gamma), &meta), -1);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_hdrgm(bad_bool, strlen(bad_bool), &meta), -1);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_hdrgm(missing_ver, strlen(missing_ver), &meta), -1);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_hdrgm(equal_cap, strlen(equal_cap), &meta), -1);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_hdrgm(neg_off, strlen(neg_off), &meta), -1);
}

static void
test_hdr_xmp_multichannel_seq(void)
{
	const char *xmp =
	    "<rdf:Description xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\" "
	    "xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
	    "hdrgm:Version=\"1.0\" "
	    "hdrgm:BaseRenditionIsHDR=\"True\">"
	    "<hdrgm:GainMapMin><rdf:Seq><rdf:li>-1.0</rdf:li><rdf:li>-2.0</rdf:li><rdf:li>-1.5</rdf:li></rdf:Seq></hdrgm:GainMapMin>"
	    "<hdrgm:GainMapMax><rdf:Seq><rdf:li>0.0</rdf:li><rdf:li>0.5</rdf:li><rdf:li>0.25</rdf:li></rdf:Seq></hdrgm:GainMapMax>"
	    "<hdrgm:Gamma><rdf:Seq><rdf:li>1.0</rdf:li><rdf:li>1.1</rdf:li><rdf:li>1.2</rdf:li></rdf:Seq></hdrgm:Gamma>"
	    "<hdrgm:OffsetSDR>0.01</hdrgm:OffsetSDR>"
	    "<hdrgm:OffsetHDR>0.02</hdrgm:OffsetHDR>"
	    "<hdrgm:HDRCapacityMax>2.0</hdrgm:HDRCapacityMax>"
	    "</rdf:Description>";
	rt_hdr_metadata meta;

	CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_hdrgm(xmp, strlen(xmp), &meta), 1);
	CU_ASSERT_EQUAL(meta.is_multichannel, 1);
	CU_ASSERT_EQUAL(meta.base_rendition_is_hdr, 1);
	CU_ASSERT_DOUBLE_EQUAL(meta.gain_map_min[0], -1.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.gain_map_min[1], -2.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.gain_map_min[2], -1.5, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.gain_map_max[1], 0.5, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.gamma[2], 1.2, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.offset_sdr[0], 0.01, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.offset_hdr[0], 0.02, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.hdr_capacity_max, 2.0, 1e-12);
}

static void
test_hdr_iso21496_parse(void)
{
	unsigned char buf[256];
	size_t n;
	rt_hdr_metadata meta;
	const int32_t min1[1] = {0};
	const uint32_t den1[1] = {1};
	const int32_t max1[1] = {230};
	const uint32_t max1d[1] = {100};
	const uint32_t gam1[1] = {100};
	const int32_t off_s1[1] = {1};
	const uint32_t off_sd1[1] = {64};
	const int32_t off_h1[1] = {2};
	const uint32_t off_hd1[1] = {64};

	const int32_t min3[3] = {-5, 0, 5};
	const uint32_t den3[3] = {10, 10, 10};
	const int32_t max3[3] = {10, 20, 30};
	const uint32_t gam3[3] = {10, 15, 20};
	const int32_t bo3[3] = {1, 2, 3};
	const uint32_t bod3[3] = {64, 64, 64};
	const int32_t ao3[3] = {4, 5, 6};
	const uint32_t aod3[3] = {64, 64, 64};

	/* 1-channel SDR base */
	n = build_iso_payload(
	    buf, 0, 1, 0, 1, 23, 10, min1, den1, max1, max1d, gam1, max1d, off_s1, off_sd1, off_h1, off_hd1);
	CU_ASSERT_EQUAL(n, 61);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_iso21496(buf, n, &meta), 1);
	CU_ASSERT_EQUAL(meta.is_iso_21496, 1);
	CU_ASSERT_EQUAL(meta.is_multichannel, 0);
	CU_ASSERT_EQUAL(meta.base_rendition_is_hdr, 0);
	CU_ASSERT_DOUBLE_EQUAL(meta.gain_map_max[2], 2.3, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.offset_sdr[0], 1.0 / 64.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.offset_hdr[0], 2.0 / 64.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.hdr_capacity_max, 2.3, 1e-12);

	/* 3-channel HDR base (base_hr > alt_hr) */
	n = build_iso_payload(buf, 1, 0, 30, 10, 0, 10, min3, den3, max3, den3, gam3, den3, bo3, bod3, ao3, aod3);
	CU_ASSERT_EQUAL(n, 141);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_iso21496(buf, n, &meta), 1);
	CU_ASSERT_EQUAL(meta.is_multichannel, 1);
	CU_ASSERT_EQUAL(meta.use_base_color_space, 0);
	CU_ASSERT_EQUAL(meta.base_rendition_is_hdr, 1);
	CU_ASSERT_DOUBLE_EQUAL(meta.gain_map_min[0], -0.5, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.gain_map_max[2], 3.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.gamma[1], 1.5, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.offset_hdr[0], 1.0 / 64.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.offset_sdr[2], 6.0 / 64.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(meta.hdr_capacity_max, 3.0, 1e-12);

	/* Truncated / version stub / bad version / zero denom */
	CU_ASSERT_EQUAL(rtloader_hdr_parse_iso21496(buf, 4, &meta), 0);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_iso21496(buf, 50, &meta), 0);
	buf[1] = 1;
	CU_ASSERT_EQUAL(rtloader_hdr_parse_iso21496(buf, n, &meta), 0);
	buf[1] = 0;
	put_be32(buf + 9, 0);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_iso21496(buf, n, &meta), 0);
}

static void
test_hdr_mpf_and_container_skip_exif_thumb(void)
{
	unsigned char buf[4096];
	unsigned char exif_body[64];
	unsigned char mpf_body[72];
	unsigned char gm_buf[1024];
	size_t off = 0;
	size_t gm_off = 0;
	size_t gm_len = 0;
	size_t mpf_tiff_file_off = 0;
	const char *pri_xmp =
	    "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
	    "<rdf:Description xmlns:Container=\"http://ns.google.com/photos/1.0/container/\" "
	    "xmlns:Item=\"http://ns.google.com/photos/1.0/container/item/\" "
	    "xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" hdrgm:Version=\"1.0\">"
	    "<Container:Directory><rdf:Seq>"
	    "<rdf:li><Container:Item Item:Semantic=\"Primary\" Item:Mime=\"image/jpeg\"/></rdf:li>"
	    "<rdf:li><Container:Item Item:Semantic=\"GainMap\" Item:Mime=\"image/jpeg\" Item:Length=\"%zu\"/></rdf:li>"
	    "<rdf:li><Container:Item Item:Semantic=\"MotionPhoto\" Item:Mime=\"video/mp4\" Item:Length=\"32\"/></rdf:li>"
	    "</rdf:Seq></Container:Directory></rdf:Description></rdf:RDF></x:xmpmeta>";
	const char *gm_xmp =
	    "<rdf:Description xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
	    "hdrgm:Version=\"1.0\" hdrgm:GainMapMax=\"2.3\" hdrgm:HDRCapacityMax=\"2.3\" "
	    "hdrgm:OffsetSDR=\"0\" hdrgm:OffsetHDR=\"0\"/>";
	const char *xmp_sig = "http://ns.adobe.com/xap/1.0/";
	const char *mpf_sig = "MPF";
	char xmp_filled[768];
	static const unsigned char fake_mp4[] = "0123ftypmp4200000000000000000000";
	static const unsigned char sos_eoi[6] = {0xFF, 0xDA, 0x00, 0x02, 0xFF, 0xD9};
	rt_hdr_probe probe;

	gm_buf[gm_len++] = 0xFF;
	gm_buf[gm_len++] = 0xD8;
	gm_len = append_app_seg(gm_buf, gm_len, 0xE1, xmp_sig, 29, gm_xmp, strlen(gm_xmp));
	gm_len = append_bytes(gm_buf, gm_len, sos_eoi, sizeof(sos_eoi));

	buf[off++] = 0xFF;
	buf[off++] = 0xD8;

	/* EXIF APP1 containing embedded thumbnail SOI..EOI (must be skipped!) */
	static const uint8_t exif_hdr[6] = {'E', 'x', 'i', 'f', 0, 0};
	memset(exif_body, 0, sizeof(exif_body));
	memcpy(exif_body, exif_hdr, sizeof(exif_hdr));
	exif_body[10] = 0xFF;
	exif_body[11] = 0xD8;
	exif_body[12] = 0xFF;
	exif_body[13] = 0xE0;
	exif_body[20] = 0xFF;
	exif_body[21] = 0xD9;
	off = append_app_seg(buf, off, 0xE1, NULL, 0, exif_body, sizeof(exif_body));

	snprintf(xmp_filled, sizeof(xmp_filled), pri_xmp, gm_len);
	off = append_app_seg(buf, off, 0xE1, xmp_sig, 29, xmp_filled, strlen(xmp_filled));

	static const uint8_t le_tiff[2] = {'I', 'I'};
	mpf_tiff_file_off = off + 4 + 4;
	memset(mpf_body, 0, sizeof(mpf_body));
	memcpy(mpf_body, le_tiff, sizeof(le_tiff));
	put_le16(mpf_body + 2, 0x002Au);
	put_le32(mpf_body + 4, 8u);
	put_le16(mpf_body + 8, 2u);
	put_le16(mpf_body + 10, 0xB001u);
	put_le16(mpf_body + 12, 4u);
	put_le32(mpf_body + 14, 1u);
	put_le32(mpf_body + 18, 2u);
	put_le16(mpf_body + 22, 0xB002u);
	put_le16(mpf_body + 24, 7u);
	put_le32(mpf_body + 26, 32u);
	put_le32(mpf_body + 30, 38u);
	off = append_app_seg(buf, off, 0xE2, mpf_sig, 4, mpf_body, 70);

	off = append_bytes(buf, off, sos_eoi, sizeof(sos_eoi));
	gm_off = off;

	put_le32(buf + mpf_tiff_file_off + 38 + 4, (uint32_t)gm_off);
	put_le32(buf + mpf_tiff_file_off + 38 + 8, 0u);
	put_le32(buf + mpf_tiff_file_off + 38 + 16 + 4, (uint32_t)gm_len);
	put_le32(buf + mpf_tiff_file_off + 38 + 16 + 8, (uint32_t)(gm_off - mpf_tiff_file_off));

	off = append_bytes(buf, off, gm_buf, gm_len);
	off = append_bytes(buf, off, fake_mp4, sizeof(fake_mp4) - 1);

	CU_ASSERT_EQUAL(rtloader_hdr_probe_buffer(buf, off, &probe), 1);
	CU_ASSERT_EQUAL(probe.found_gainmap, 1);
	CU_ASSERT_EQUAL(probe.has_metadata, 1);
	CU_ASSERT_EQUAL(probe.gainmap_offset, gm_off);
	CU_ASSERT_EQUAL(probe.gainmap_length, gm_len);
	CU_ASSERT_EQUAL(probe.primary_len, gm_off);
	CU_ASSERT_EQUAL(probe.has_trailing_items, 1);
	CU_ASSERT_EQUAL(probe.trailing_bytes, 32u);
	CU_ASSERT_DOUBLE_EQUAL(probe.meta.gain_map_max[0], 2.3, 1e-12);
}

static void
test_hdr_container_padding_interscan_and_self_reject(void)
{
	unsigned char buf[4096];
	unsigned char gm_buf[512];
	unsigned char pad[17];
	size_t off = 0;
	size_t gm_off = 0;
	size_t gm_len = 0;
	const char *xmp_sig = "http://ns.adobe.com/xap/1.0/";
	const char *gm_xmp =
	    "<rdf:Description xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
	    "hdrgm:Version=\"1.0\" hdrgm:GainMapMax=\"1.5\" hdrgm:HDRCapacityMax=\"1.5\"/>";
	char pri_xmp[768];
	static const unsigned char fake_mp4[] = "0123ftypisom000000000000";
	static const unsigned char fake_seft[] = "SEFT_TRAILER_123";
	/* Progressive interscan COM containing literal FF D9 bytes must not end primary early. */
	static const unsigned char interscan_eoi[12] = {
	    0xFF, 0xDA, 0x00, 0x02, 0xFF, 0xFE, 0x00, 0x04, 0xFF, 0xD9, 0xFF, 0xD9};
	static const unsigned char sos_eoi[6] = {0xFF, 0xDA, 0x00, 0x02, 0xFF, 0xD9};
	rt_hdr_probe probe;

	gm_buf[gm_len++] = 0xFF;
	gm_buf[gm_len++] = 0xD8;
	gm_len = append_app_seg(gm_buf, gm_len, 0xE1, xmp_sig, 29, gm_xmp, strlen(gm_xmp));
	gm_len = append_bytes(gm_buf, gm_len, sos_eoi, sizeof(sos_eoi));

	snprintf(pri_xmp,
		 sizeof(pri_xmp),
		 "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
		 "<rdf:Description xmlns:Container=\"http://ns.google.com/photos/1.0/container/\" "
		 "xmlns:Item=\"http://ns.google.com/photos/1.0/container/item/\">"
		 "<Container:Directory><rdf:Seq>"
		 "<rdf:li><Container:Item Item:Semantic=\"Primary\" Item:Mime=\"image/jpeg\" Item:Padding=\"17\"/></rdf:li>"
		 "<rdf:li><Container:Item Item:Semantic=\"GainMap\" Item:Mime=\"image/jpeg\" Item:Length=\"%zu\"/></rdf:li>"
		 "<rdf:li><Container:Item Item:Semantic=\"MotionPhoto\" Item:Mime=\"video/mp4\" Item:Length=\"24\"/></rdf:li>"
		 "</rdf:Seq></Container:Directory></rdf:Description></rdf:RDF></x:xmpmeta>",
		 gm_len);

	memset(pad, 0, sizeof(pad));
	buf[off++] = 0xFF;
	buf[off++] = 0xD8;
	off = append_app_seg(buf, off, 0xE1, xmp_sig, 29, pri_xmp, strlen(pri_xmp));
	off = append_bytes(buf, off, interscan_eoi, sizeof(interscan_eoi));
	off = append_bytes(buf, off, pad, sizeof(pad));
	gm_off = off;
	off = append_bytes(buf, off, gm_buf, gm_len);
	off = append_bytes(buf, off, fake_mp4, sizeof(fake_mp4) - 1);
	off = append_bytes(buf, off, fake_seft, sizeof(fake_seft) - 1);

	CU_ASSERT_EQUAL(rtloader_hdr_probe_buffer(buf, off, &probe), 1);
	CU_ASSERT_EQUAL(probe.found_gainmap, 1);
	CU_ASSERT_EQUAL(probe.has_metadata, 1);
	CU_ASSERT_EQUAL(probe.primary_padding, 17u);
	CU_ASSERT_EQUAL(probe.gainmap_offset, gm_off);
	CU_ASSERT_EQUAL(probe.gainmap_length, gm_len);
	CU_ASSERT_DOUBLE_EQUAL(probe.meta.gain_map_max[0], 1.5, 1e-12);

	/* Single JPEG with self-sized Container:Directory must NOT select offset 0 as its own gainmap. */
	off = 0;
	buf[off++] = 0xFF;
	buf[off++] = 0xD8;
	{
		char self_xmp[768];
		size_t total_est;
		snprintf(self_xmp,
			 sizeof(self_xmp),
			 "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
			 "<rdf:Description xmlns:Container=\"http://ns.google.com/photos/1.0/container/\" "
			 "xmlns:Item=\"http://ns.google.com/photos/1.0/container/item/\" "
			 "xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
			 "hdrgm:GainMapMax=\"2.0\" hdrgm:HDRCapacityMax=\"2.0\">"
			 "<Container:Directory><rdf:Seq>"
			 "<rdf:li><Container:Item Item:Semantic=\"Primary\" Item:Mime=\"image/jpeg\"/></rdf:li>"
			 "<rdf:li><Container:Item Item:Semantic=\"GainMap\" Item:Mime=\"image/jpeg\" Item:Length=\"%04zu\"/></rdf:li>"
			 "</rdf:Seq></Container:Directory></rdf:Description></rdf:RDF></x:xmpmeta>",
			 (size_t)0);
		total_est = 2 + 4 + 29 + strlen(self_xmp) + sizeof(sos_eoi);
		snprintf(self_xmp,
			 sizeof(self_xmp),
			 "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
			 "<rdf:Description xmlns:Container=\"http://ns.google.com/photos/1.0/container/\" "
			 "xmlns:Item=\"http://ns.google.com/photos/1.0/container/item/\" "
			 "xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
			 "hdrgm:GainMapMax=\"2.0\" hdrgm:HDRCapacityMax=\"2.0\">"
			 "<Container:Directory><rdf:Seq>"
			 "<rdf:li><Container:Item Item:Semantic=\"Primary\" Item:Mime=\"image/jpeg\"/></rdf:li>"
			 "<rdf:li><Container:Item Item:Semantic=\"GainMap\" Item:Mime=\"image/jpeg\" Item:Length=\"%04zu\"/></rdf:li>"
			 "</rdf:Seq></Container:Directory></rdf:Description></rdf:RDF></x:xmpmeta>",
			 total_est);
		off = append_app_seg(buf, off, 0xE1, xmp_sig, 29, self_xmp, strlen(self_xmp));
		off = append_bytes(buf, off, sos_eoi, sizeof(sos_eoi));
		CU_ASSERT_EQUAL(rtloader_hdr_probe_buffer(buf, off, &probe), 1);
		CU_ASSERT_EQUAL(probe.found_gainmap, 0);
	}
}

static void
test_hdr_reconstruct_math_noclip_and_alpha(void)
{
	/* 2x2 SDR RGBA, 1x1 gainmap, gamma=2.0, offset_sdr=0.02, offset_hdr=0.01 */
	unsigned char r[4] = {255, 254, 0, 255};
	unsigned char g[4] = {255, 128, 0, 128};
	unsigned char b[4] = {255, 128, 0, 0};
	unsigned char a[4] = {255, 128, 0, 64};
	unsigned char gm[1] = {255};
	const unsigned char *sdr_p[3];
	const unsigned char *gm_p[1];
	rt_hdr_metadata meta;
	float out_f[16];
	uint16_t out_u[16];
	double peak;

	CU_ASSERT_DOUBLE_EQUAL(rtloader_hdr_linear_to_srgb(rtloader_hdr_srgb_to_linear(0.02)), 0.02, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(rtloader_hdr_linear_to_srgb(rtloader_hdr_srgb_to_linear(0.5)), 0.5, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(rtloader_hdr_srgb_to_linear(0.04045), 0.04045 / 12.92, 1e-12);

	sdr_p[0] = r;
	sdr_p[1] = g;
	sdr_p[2] = b;
	gm_p[0] = gm;

	/* Exact offset-aware 16BUI ceiling: 254 and 255 must NOT collapse to 65535! */
	rtloader_hdr_metadata_init(&meta);
	meta.gain_map_min[0] = meta.gain_map_min[1] = meta.gain_map_min[2] = 0.0;
	meta.gain_map_max[0] = meta.gain_map_max[1] = meta.gain_map_max[2] = 2.0;
	meta.gamma[0] = meta.gamma[1] = meta.gamma[2] = 1.0;
	meta.offset_sdr[0] = meta.offset_sdr[1] = meta.offset_sdr[2] = 1.0 / 64.0;
	meta.offset_hdr[0] = meta.offset_hdr[1] = meta.offset_hdr[2] = 1.0 / 64.0;
	meta.hdr_capacity_max = 2.0;
	peak = (1.0 + 1.0 / 64.0) * 4.0 - 1.0 / 64.0;

	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct(sdr_p, a, 3, 2, 2, gm_p, 1, 1, 1, &meta, RT_HDR_32BF, out_f), 1);
	CU_ASSERT_DOUBLE_EQUAL(out_f[0], peak, 1e-5);
	CU_ASSERT_DOUBLE_EQUAL(out_f[12], 1.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(out_f[13], 128.0 / 255.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(out_f[14], 0.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(out_f[15], 64.0 / 255.0, 1e-6);

	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct(sdr_p, a, 3, 2, 2, gm_p, 1, 1, 1, &meta, RT_HDR_16BUI, out_u), 1);
	CU_ASSERT_EQUAL(out_u[0], 65535);
	CU_ASSERT_TRUE(out_u[1] < 65535);
	CU_ASSERT_EQUAL(out_u[12], 65535);
	CU_ASSERT_EQUAL(out_u[13], 128u * 257u);
	CU_ASSERT_EQUAL(out_u[14], 0);
	CU_ASSERT_EQUAL(out_u[15], 64u * 257u);

	/* BaseRenditionIsHDR = 1 preserves base linear light independent of hdr_capacity_max. */
	meta.base_rendition_is_hdr = 1;
	meta.hdr_capacity_max = 3.0;
	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct(sdr_p, NULL, 3, 2, 2, gm_p, 1, 1, 1, &meta, RT_HDR_32BF, out_f), 1);
	CU_ASSERT_DOUBLE_EQUAL(out_f[0], 1.0, 1e-5);
	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct(sdr_p, NULL, 3, 2, 2, gm_p, 1, 1, 1, &meta, RT_HDR_16BUI, out_u), 1);
	CU_ASSERT_EQUAL(out_u[0], 65535);

	/* Extreme gain metadata producing Inf/NaN must be rejected cleanly (zero UB). */
	meta.base_rendition_is_hdr = 0;
	meta.gain_map_max[0] = meta.gain_map_max[1] = meta.gain_map_max[2] = 200.0;
	meta.hdr_capacity_max = 200.0;
	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct(sdr_p, NULL, 3, 2, 2, gm_p, 1, 1, 1, &meta, RT_HDR_32BF, out_f), 0);
	meta.gain_map_max[0] = meta.gain_map_max[1] = meta.gain_map_max[2] = 1024.0;
	meta.hdr_capacity_max = 1024.0;
	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct(sdr_p, NULL, 3, 2, 2, gm_p, 1, 1, 1, &meta, RT_HDR_16BUI, out_u), 0);

	/* Constant 255 gain with extreme gamma=1e-16 must stay exact (no rounding collapse). */
	{
		unsigned char c255[4] = {255, 255, 255, 255};
		unsigned char c_gm[4] = {255, 255, 255, 255};
		const unsigned char *cp[3];
		const unsigned char *cg[1];
		cp[0] = cp[1] = cp[2] = c255;
		cg[0] = c_gm;
		rtloader_hdr_metadata_init(&meta);
		meta.is_iso_21496 = 1;
		meta.gain_map_min[0] = meta.gain_map_min[1] = meta.gain_map_min[2] = 0.0;
		meta.gain_map_max[0] = meta.gain_map_max[1] = meta.gain_map_max[2] = 2.0;
		meta.gamma[0] = meta.gamma[1] = meta.gamma[2] = 1e-16;
		meta.offset_sdr[0] = meta.offset_sdr[1] = meta.offset_sdr[2] = 0.0;
		meta.offset_hdr[0] = meta.offset_hdr[1] = meta.offset_hdr[2] = 0.0;
		meta.hdr_capacity_max = 2.0;
		CU_ASSERT_EQUAL(rtloader_hdr_reconstruct(cp, NULL, 3, 2, 2, cg, 1, 2, 2, &meta, RT_HDR_32BF, out_f), 1);
		CU_ASSERT_DOUBLE_EQUAL(out_f[0], 4.0, 1e-5);
		/* Signed ISO offsets -2/-5: corner peak is (1-2)*1 - (-5) = 4.0; distinct inputs stay distinct. */
		meta.gamma[0] = meta.gamma[1] = meta.gamma[2] = 1.0;
		meta.offset_sdr[0] = meta.offset_sdr[1] = meta.offset_sdr[2] = -2.0;
		meta.offset_hdr[0] = meta.offset_hdr[1] = meta.offset_hdr[2] = -5.0;
		{
			unsigned char g0[4] = {0, 255, 0, 255};
			cg[0] = g0;
			CU_ASSERT_EQUAL(rtloader_hdr_reconstruct(cp, NULL, 3, 2, 2, cg, 1, 2, 2, &meta, RT_HDR_16BUI, out_u), 1);
			CU_ASSERT_EQUAL(out_u[0], 65535);
			CU_ASSERT_TRUE(out_u[1] < 65535);
		}
	}
}

static void
test_hdr_edge_guided_upsampling(void)
{
	unsigned char r[64], g[64], b[64];
	unsigned char gm[4] = {255, 255, 0, 0};
	unsigned char flat_r[64], flat_g[64], flat_b[64];
	unsigned char grad_gm[4] = {64, 192, 64, 192};
	const unsigned char *sdr_p[3];
	const unsigned char *gm_p[1];
	rt_hdr_metadata meta;
	float out_f[192];
	uint32_t y, x;
	double roof_lin;
	double bilinear_halo;
	double actual_roof_edge;

	for (y = 0; y < 8; y++)
	{
		for (x = 0; x < 8; x++)
		{
			size_t i = (size_t)y * 8 + x;
			if (y < 4)
			{
				r[i] = 245;
				g[i] = 248;
				b[i] = 255;
			}
			else
			{
				r[i] = 45;
				g[i] = 42;
				b[i] = 40;
			}
			flat_r[i] = flat_g[i] = flat_b[i] = 128;
		}
	}

	rtloader_hdr_metadata_init(&meta);
	meta.gain_map_min[0] = meta.gain_map_min[1] = meta.gain_map_min[2] = 0.0;
	meta.gain_map_max[0] = meta.gain_map_max[1] = meta.gain_map_max[2] = 2.0;
	meta.gamma[0] = meta.gamma[1] = meta.gamma[2] = 1.0;
	meta.offset_sdr[0] = meta.offset_sdr[1] = meta.offset_sdr[2] = 0.0;
	meta.offset_hdr[0] = meta.offset_hdr[1] = meta.offset_hdr[2] = 0.0;
	meta.hdr_capacity_max = 2.0;

	sdr_p[0] = r;
	sdr_p[1] = g;
	sdr_p[2] = b;
	gm_p[0] = gm;
	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct(sdr_p, NULL, 3, 8, 8, gm_p, 1, 2, 2, &meta, RT_HDR_32BF, out_f), 1);

	roof_lin = rtloader_hdr_srgb_to_linear(45.0 / 255.0);
	bilinear_halo = roof_lin * exp2(0.375 * 2.0);
	actual_roof_edge = (double)out_f[4 * 8 + 3];
	CU_ASSERT_TRUE(actual_roof_edge >= roof_lin - 1e-6);
	CU_ASSERT_TRUE(actual_roof_edge < roof_lin * 1.01);
	CU_ASSERT_TRUE(actual_roof_edge < bilinear_halo * 0.65);
	CU_ASSERT_TRUE(out_f[3 * 8 + 3] > (float)(rtloader_hdr_srgb_to_linear(245.0 / 255.0) * 3.96));

	sdr_p[0] = flat_r;
	sdr_p[1] = flat_g;
	sdr_p[2] = flat_b;
	gm_p[0] = grad_gm;
	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct(sdr_p, NULL, 3, 8, 8, gm_p, 1, 2, 2, &meta, RT_HDR_32BF, out_f), 1);
	{
		double sdr_lin = rtloader_hdr_srgb_to_linear(128.0 / 255.0);
		double gm_l = (0.625 * 64.0 + 0.375 * 192.0) / 255.0;
		double gm_r = (0.375 * 64.0 + 0.625 * 192.0) / 255.0;
		CU_ASSERT_DOUBLE_EQUAL((double)out_f[4 * 8 + 3], sdr_lin * exp2(2.0 * gm_l), 1e-5);
		CU_ASSERT_DOUBLE_EQUAL((double)out_f[4 * 8 + 4], sdr_lin * exp2(2.0 * gm_r), 1e-5);
		for (y = 0; y < 64; y++)
		{
			double min_v = sdr_lin * exp2(2.0 * (64.0 / 255.0));
			double max_v = sdr_lin * exp2(2.0 * (192.0 / 255.0));
			CU_ASSERT_TRUE(out_f[y] >= (float)(min_v - 1e-5) && out_f[y] <= (float)(max_v + 1e-5));
		}
	}
}

static void
test_hdr_non_hdr_promotion_nodata_and_errors(void)
{
	GDALDriverH mem_drv;
	GDALDriverH tif_drv;
	GDALDatasetH tmp_ds;
	GDALDatasetH tif_ds;
	GDALDatasetH out_ds;
	const char *vsi_tif = "/vsimem/cu_hdr_plain.tif";
	const char *vsi_cplx = "/vsimem/cu_hdr_cplx.tif";
	unsigned char px[4] = {0, 128, 255, 255};
	float out_f[4];
	uint16_t out_u[4];
	int has_nd = 0;
	double nd = 0.0;
	rt_hdr_probe probe;
	static const unsigned char trunc_jpeg[6] = {0xFF, 0xD8, 0xFF, 0xE1, 0x10, 0x00};

	CU_ASSERT_EQUAL(rtloader_hdr_probe_buffer(trunc_jpeg, sizeof(trunc_jpeg), &probe), 0);
	CU_ASSERT_EQUAL(rtloader_hdr_probe_buffer(NULL, 0, &probe), 0);
	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct(NULL, NULL, 3, 2, 2, NULL, 1, 1, 1, NULL, RT_HDR_32BF, out_f), 0);

	GDALAllRegister();
	mem_drv = GDALGetDriverByName("MEM");
	tif_drv = GDALGetDriverByName("GTiff");
	CU_ASSERT_PTR_NOT_NULL_FATAL(mem_drv);
	CU_ASSERT_PTR_NOT_NULL_FATAL(tif_drv);

	tmp_ds = GDALCreate(mem_drv, "", 2, 2, 3, GDT_Byte, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(tmp_ds);
	GDALSetRasterNoDataValue(GDALGetRasterBand(tmp_ds, 1), 255.0);
	CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(tmp_ds, 1), GF_Write, 0, 0, 2, 2, px, 2, 2, GDT_Byte, 0, 0),
			CE_None);
	tif_ds = GDALCreateCopy(tif_drv, vsi_tif, tmp_ds, FALSE, NULL, NULL, NULL);
	GDALClose(tmp_ds);
	CU_ASSERT_PTR_NOT_NULL_FATAL(tif_ds);
	GDALClose(tif_ds);

	/* Promote non-HDR 8-bit image to 32BF linear [0..1] while keeping NoData=255 intact. */
	out_ds = rtloader_hdr_open(vsi_tif, RT_HDR_32BF, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_ds);
	CU_ASSERT_EQUAL(GDALGetRasterDataType(GDALGetRasterBand(out_ds, 1)), GDT_Float32);
	nd = GDALGetRasterNoDataValue(GDALGetRasterBand(out_ds, 1), &has_nd);
	CU_ASSERT_EQUAL(has_nd, 1);
	CU_ASSERT_DOUBLE_EQUAL(nd, 255.0, 1e-6);
	CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(out_ds, 1), GF_Read, 0, 0, 2, 2, out_f, 2, 2, GDT_Float32, 0, 0),
			CE_None);
	CU_ASSERT_DOUBLE_EQUAL(out_f[0], 0.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(out_f[1], rtloader_hdr_srgb_to_linear(128.0 / 255.0), 1e-5);
	CU_ASSERT_DOUBLE_EQUAL(out_f[2], 255.0, 1e-6);
	GDALClose(out_ds);

	/* Promote non-HDR 8-bit image to 16BUI sRGB *257 with NoData scaled to 65535. */
	out_ds = rtloader_hdr_open(vsi_tif, RT_HDR_16BUI, 0);
	CU_ASSERT_PTR_NOT_NULL_FATAL(out_ds);
	CU_ASSERT_EQUAL(GDALGetRasterDataType(GDALGetRasterBand(out_ds, 1)), GDT_UInt16);
	nd = GDALGetRasterNoDataValue(GDALGetRasterBand(out_ds, 1), &has_nd);
	CU_ASSERT_EQUAL(has_nd, 1);
	CU_ASSERT_DOUBLE_EQUAL(nd, 65535.0, 1e-6);
	CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(out_ds, 1), GF_Read, 0, 0, 2, 2, out_u, 2, 2, GDT_UInt16, 0, 0),
			CE_None);
	CU_ASSERT_EQUAL(out_u[0], 0);
	CU_ASSERT_EQUAL(out_u[1], 128u * 257u);
	CU_ASSERT_EQUAL(out_u[2], 65535);
	GDALClose(out_ds);

	/* Complex pixel types must be rejected cleanly. */
	tmp_ds = GDALCreate(mem_drv, "", 2, 2, 1, GDT_CFloat32, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(tmp_ds);
	tif_ds = GDALCreateCopy(tif_drv, vsi_cplx, tmp_ds, FALSE, NULL, NULL, NULL);
	GDALClose(tmp_ds);
	CU_ASSERT_PTR_NOT_NULL_FATAL(tif_ds);
	GDALClose(tif_ds);
	CU_ASSERT_PTR_NULL(rtloader_hdr_open(vsi_cplx, RT_HDR_32BF, 0));

	/* Float64 alpha [0.5, 1.0] promotes to [32768, 65535] in 16BUI. */
	{
		const char *vsi_f64 = "/vsimem/cu_hdr_f64a.tif";
		const char *vsi_u32 = "/vsimem/cu_hdr_u32nd.tif";
		double fa[4] = {0.0, 0.5, 1.0, 0.25};
		uint32_t u32[4] = {16777216u, 16777217u, 16777216u, 16777217u};
		uint16_t u16_out[4];
		float f32_out[4];

		tmp_ds = GDALCreate(mem_drv, "", 2, 2, 1, GDT_Float64, NULL);
		GDALSetRasterColorInterpretation(GDALGetRasterBand(tmp_ds, 1), GCI_AlphaBand);
		CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(tmp_ds, 1), GF_Write, 0, 0, 2, 2, fa, 2, 2, GDT_Float64, 0, 0),
				CE_None);
		tif_ds = GDALCreateCopy(tif_drv, vsi_f64, tmp_ds, FALSE, NULL, NULL, NULL);
		GDALClose(tmp_ds);
		GDALClose(tif_ds);
		out_ds = rtloader_hdr_open(vsi_f64, RT_HDR_16BUI, 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out_ds);
		CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(out_ds, 1), GF_Read, 0, 0, 2, 2, u16_out, 2, 2, GDT_UInt16, 0, 0),
				CE_None);
		CU_ASSERT_EQUAL(u16_out[1], 32768u);
		CU_ASSERT_EQUAL(u16_out[2], 65535u);
		GDALClose(out_ds);
		VSIUnlink(vsi_f64);

		/* UInt32 NoData 16777216 must not collide with rounded valid 16777217 in 32BF. */
		tmp_ds = GDALCreate(mem_drv, "", 2, 2, 1, GDT_UInt32, NULL);
		GDALSetRasterNoDataValue(GDALGetRasterBand(tmp_ds, 1), 16777216.0);
		CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(tmp_ds, 1), GF_Write, 0, 0, 2, 2, u32, 2, 2, GDT_UInt32, 0, 0),
				CE_None);
		tif_ds = GDALCreateCopy(tif_drv, vsi_u32, tmp_ds, FALSE, NULL, NULL, NULL);
		GDALClose(tmp_ds);
		GDALClose(tif_ds);
		out_ds = rtloader_hdr_open(vsi_u32, RT_HDR_32BF, 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(out_ds);
		nd = GDALGetRasterNoDataValue(GDALGetRasterBand(out_ds, 1), &has_nd);
		CU_ASSERT_EQUAL(has_nd, 1);
		CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(out_ds, 1), GF_Read, 0, 0, 2, 2, f32_out, 2, 2, GDT_Float32, 0, 0),
				CE_None);
		CU_ASSERT_DOUBLE_EQUAL(f32_out[0], nd, 1e-6);
		CU_ASSERT_TRUE((double)f32_out[1] != nd);
		GDALClose(out_ds);
		VSIUnlink(vsi_u32);
	}

	VSIUnlink(vsi_cplx);
	VSIUnlink(vsi_tif);
}

static void
test_hdr_dequantize_vs_raw(void)
{
	const uint32_t w = 64, h = 16;
	unsigned char sdr[64 * 16];
	unsigned char gm[64 * 16];
	const unsigned char *sdr_p[1] = {sdr};
	const unsigned char *gm_p[1] = {gm};
	float out_raw[64 * 16];
	float out_dq[64 * 16];
	rt_hdr_metadata meta;
	uint32_t x, y;
	int raw_distinct = 0, dq_distinct = 0;

	/* Gentle quantized ramp: steps of 1 LSB every 8 pixels (100..107). */
	for (y = 0; y < h; y++)
	{
		for (x = 0; x < w; x++)
		{
			sdr[y * w + x] = (unsigned char)(100u + x / 8u);
			gm[y * w + x] = 0u;
		}
	}
	rtloader_hdr_metadata_init(&meta);
	meta.has_gainmap = 1;
	meta.gain_map_min[0] = meta.gain_map_min[1] = meta.gain_map_min[2] = 0.0;
	meta.gain_map_max[0] = meta.gain_map_max[1] = meta.gain_map_max[2] = 2.0;
	meta.offset_sdr[0] = meta.offset_sdr[1] = meta.offset_sdr[2] = 0.0;
	meta.offset_hdr[0] = meta.offset_hdr[1] = meta.offset_hdr[2] = 0.0;
	meta.hdr_capacity_min = 0.0;
	meta.hdr_capacity_max = 2.0;

	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct_ex(sdr_p, NULL, 1, w, h, gm_p, 1, w, h, &meta, RT_HDR_32BF, 0, out_raw), 1);
	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct_ex(sdr_p, NULL, 1, w, h, gm_p, 1, w, h, &meta, RT_HDR_32BF, 1, out_dq), 1);

	/* Count distinct values along middle row: dequantize must fill sub-codes. */
	for (x = 1; x < w; x++)
	{
		if (fabsf(out_raw[8 * w + x] - out_raw[8 * w + x - 1]) > 1e-7f)
			raw_distinct++;
		if (fabsf(out_dq[8 * w + x] - out_dq[8 * w + x - 1]) > 1e-7f)
			dq_distinct++;
	}
	CU_ASSERT_EQUAL(raw_distinct, 7);
	CU_ASSERT_TRUE(dq_distinct > 20);

	/* Also verify non-HDR 8-bit promotion applies dequantize when enabled. */
	{
		const char *vsi_ramp = "/vsimem/cu_hdr_dq_ramp.tif";
		GDALDriverH mem_drv = GDALGetDriverByName("MEM");
		GDALDriverH tif_drv = GDALGetDriverByName("GTiff");
		GDALDatasetH tmp_ds, tif_ds, ds_raw, ds_dq;
		uint16_t u_raw[64 * 16], u_dq[64 * 16];
		int u_raw_steps = 0, u_dq_steps = 0;

		CU_ASSERT_PTR_NOT_NULL_FATAL(mem_drv);
		CU_ASSERT_PTR_NOT_NULL_FATAL(tif_drv);
		tmp_ds = GDALCreate(mem_drv, "", (int)w, (int)h, 1, GDT_Byte, NULL);
		CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(tmp_ds, 1),
					     GF_Write,
					     0,
					     0,
					     (int)w,
					     (int)h,
					     sdr,
					     (int)w,
					     (int)h,
					     GDT_Byte,
					     0,
					     0),
				CE_None);
		tif_ds = GDALCreateCopy(tif_drv, vsi_ramp, tmp_ds, FALSE, NULL, NULL, NULL);
		GDALClose(tmp_ds);
		GDALClose(tif_ds);

		ds_raw = rtloader_hdr_open(vsi_ramp, RT_HDR_16BUI, 0);
		ds_dq = rtloader_hdr_open(vsi_ramp, RT_HDR_16BUI, 1);
		CU_ASSERT_PTR_NOT_NULL_FATAL(ds_raw);
		CU_ASSERT_PTR_NOT_NULL_FATAL(ds_dq);
		CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(ds_raw, 1),
					     GF_Read,
					     0,
					     0,
					     (int)w,
					     (int)h,
					     u_raw,
					     (int)w,
					     (int)h,
					     GDT_UInt16,
					     0,
					     0),
				CE_None);
		CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(ds_dq, 1),
					     GF_Read,
					     0,
					     0,
					     (int)w,
					     (int)h,
					     u_dq,
					     (int)w,
					     (int)h,
					     GDT_UInt16,
					     0,
					     0),
				CE_None);
		for (x = 1; x < w; x++)
		{
			if (u_raw[8 * w + x] != u_raw[8 * w + x - 1])
				u_raw_steps++;
			if (u_dq[8 * w + x] != u_dq[8 * w + x - 1])
				u_dq_steps++;
		}
		CU_ASSERT_EQUAL(u_raw_steps, 7);
		CU_ASSERT_EQUAL(u_raw[8 * w], (uint16_t)(100u * 257u));
		CU_ASSERT_TRUE(u_dq_steps > 20);
		GDALClose(ds_raw);
		GDALClose(ds_dq);
		VSIUnlink(vsi_ramp);
	}
}

static size_t
build_apple_exif_tiff(unsigned char *out,
		      uint16_t t33_type,
		      int32_t t33_num,
		      int32_t t33_den,
		      uint16_t t48_type,
		      int32_t t48_num,
		      int32_t t48_den,
		      uint32_t t48_float_bits)
{
	/* Little-endian TIFF with IFD0 -> ExifIFD -> Apple iOS big-endian MakerNote (tags 33 & 48). */
	const size_t ifd0_off = 8;
	const size_t exif_off = ifd0_off + 2 + 12 + 4;
	const size_t mn_off = exif_off + 2 + 12 + 4;
	const size_t mn_hdr_len = 14;
	const size_t mn_val_off = mn_hdr_len + 2 + 2 * 12 + 4; /* relative to mn_off */
	const size_t mn_len = mn_val_off + 16;

	memset(out, 0, mn_off + mn_len);
	out[0] = 'I';
	out[1] = 'I';
	put_le16(out + 2, 0x002Au);
	put_le32(out + 4, (uint32_t)ifd0_off);

	put_le16(out + ifd0_off, 1u);
	put_le16(out + ifd0_off + 2, 0x8769u);
	put_le16(out + ifd0_off + 4, 4u);
	put_le32(out + ifd0_off + 6, 1u);
	put_le32(out + ifd0_off + 10, (uint32_t)exif_off);

	put_le16(out + exif_off, 1u);
	put_le16(out + exif_off + 2, 0x927Cu);
	put_le16(out + exif_off + 4, 7u);
	put_le32(out + exif_off + 6, (uint32_t)mn_len);
	put_le32(out + exif_off + 10, (uint32_t)mn_off);

	static const uint8_t apple_hdr[14] = {'A', 'p', 'p', 'l', 'e', ' ', 'i', 'O', 'S', 0, 0, 1, 'M', 'M'};
	memcpy(out + mn_off, apple_hdr, sizeof(apple_hdr));
	put_be16(out + mn_off + mn_hdr_len, 2u);

	/* Tag 33 */
	put_be16(out + mn_off + mn_hdr_len + 2, 33u);
	put_be16(out + mn_off + mn_hdr_len + 4, t33_type);
	put_be32(out + mn_off + mn_hdr_len + 6, 1u);
	put_be32(out + mn_off + mn_hdr_len + 10, (uint32_t)mn_val_off);
	put_be32(out + mn_off + mn_val_off, (uint32_t)t33_num);
	put_be32(out + mn_off + mn_val_off + 4, (uint32_t)t33_den);

	/* Tag 48 */
	put_be16(out + mn_off + mn_hdr_len + 14, 48u);
	put_be16(out + mn_off + mn_hdr_len + 16, t48_type);
	put_be32(out + mn_off + mn_hdr_len + 18, 1u);
	if (t48_type == 11u)
	{
		put_be32(out + mn_off + mn_hdr_len + 22, t48_float_bits);
	}
	else
	{
		put_be32(out + mn_off + mn_hdr_len + 22, (uint32_t)(mn_val_off + 8));
		put_be32(out + mn_off + mn_val_off + 8, (uint32_t)t48_num);
		put_be32(out + mn_off + mn_val_off + 12, (uint32_t)t48_den);
	}

	return mn_off + mn_len;
}

static void
test_hdr_apple_makernote_and_xmp(void)
{
	unsigned char exif[256];
	size_t exif_len;
	double m33 = 0.0, m48 = 0.0;
	rt_hdr_metadata meta;
	int has_hr = 0;

	/* Verify piecewise formula against real iPhone EXIF values:
	 * iPhone 14 Pro Max (IMG_20260530_211503_111.JPG): m33=0.8966, m48=0 -> 1.8 stops = 3.4822x
	 * iPhone 13 (IMG_8252.JPG): m33=0.7345, m48=0.05789 -> 1.5952 stops = 3.0213x
	 * iPhone 14 Pro (IMG_7621.JPG): m33=0.6430, m48=0.006055 -> 1.6789 stops = 3.2018x
	 * iPhone 15 / 15 Pro Max HEIC: m33=1.01, m48=0.003041 -> 2.7871 stops = 6.9025x */
	CU_ASSERT_DOUBLE_EQUAL(rtloader_hdr_apple_headroom_from_makernote(0.8965992923, 0.0), exp2(1.8), 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(
	    rtloader_hdr_apple_headroom_from_makernote(0.7345259787, 0.05788602677), exp2(1.595153511), 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(
	    rtloader_hdr_apple_headroom_from_makernote(0.643020093, 0.006055407693), exp2(1.678891846), 1e-4);
	CU_ASSERT_DOUBLE_EQUAL(rtloader_hdr_apple_headroom_from_makernote(1.01, 0.003041189164), 6.902454, 1e-3);
	CU_ASSERT_DOUBLE_EQUAL(rtloader_hdr_apple_headroom_from_makernote(1.5, 0.2), exp2(-0.303 * 0.2 + 2.303), 1e-5);
	CU_ASSERT_DOUBLE_EQUAL(rtloader_hdr_apple_headroom_from_makernote(1.5, 20.0), 1.0, 1e-6);

	/* SRATIONAL / SRATIONAL */
	exif_len = build_apple_exif_tiff(exif, 10u, 14949, 16673, 10u, 0, 1, 0u);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_apple_makernote_exif(exif, exif_len, &m33, &m48), 1);
	CU_ASSERT_DOUBLE_EQUAL(m33, 14949.0 / 16673.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(m48, 0.0, 1e-6);

	/* RATIONAL / IEEE-754 FLOAT (0.5 = 0x3F000000) */
	exif_len = build_apple_exif_tiff(exif, 5u, 3, 2, 11u, 0, 1, 0x3F000000u);
	CU_ASSERT_EQUAL(rtloader_hdr_parse_apple_makernote_exif(exif, exif_len, &m33, &m48), 1);
	CU_ASSERT_DOUBLE_EQUAL(m33, 1.5, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(m48, 0.5, 1e-6);

	/* Apple XMP with and without HDRGainMapHeadroom */
	{
		const char *xmp_no_hr =
		    "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF "
		    "xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
		    "<rdf:Description xmlns:HDRGainMap=\"http://ns.apple.com/HDRGainMap/1.0/\">"
		    "<HDRGainMap:HDRGainMapVersion>65536</HDRGainMap:HDRGainMapVersion>"
		    "</rdf:Description></rdf:RDF></x:xmpmeta>";
		const char *xmp_with_hr =
		    "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF "
		    "xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
		    "<rdf:Description xmlns:HDRGainMap=\"http://ns.apple.com/HDRGainMap/1.0/\">"
		    "<HDRGainMap:HDRGainMapVersion>131072</HDRGainMap:HDRGainMapVersion>"
		    "<HDRGainMap:HDRGainMapHeadroom>6.902454</HDRGainMap:HDRGainMapHeadroom>"
		    "</rdf:Description></rdf:RDF></x:xmpmeta>";
		CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_apple_hdrgm(xmp_no_hr, strlen(xmp_no_hr), &meta, &has_hr), 1);
		CU_ASSERT_EQUAL(meta.is_apple_hdr, 1);
		CU_ASSERT_EQUAL(has_hr, 0);
		CU_ASSERT_EQUAL(rtloader_hdr_parse_xmp_apple_hdrgm(xmp_with_hr, strlen(xmp_with_hr), &meta, &has_hr), 1);
		CU_ASSERT_EQUAL(has_hr, 1);
		CU_ASSERT_DOUBLE_EQUAL(meta.apple_headroom, 6.902454, 1e-6);
	}
}

static void
test_hdr_apple_probe_and_reconstruct(void)
{
	unsigned char buf[2048];
	unsigned char exif[256];
	unsigned char mpf[64];
	unsigned char sec[512];
	size_t exif_len, off = 0, sec_off = 0, mpf_tiff_pos;
	const char *apple_xmp =
	    "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF "
	    "xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
	    "<rdf:Description xmlns:HDRGainMap=\"http://ns.apple.com/HDRGainMap/1.0/\">"
	    "<HDRGainMap:HDRGainMapVersion>65536</HDRGainMap:HDRGainMapVersion>"
	    "</rdf:Description></rdf:RDF></x:xmpmeta>";
	rt_hdr_probe probe;

	/* Build synthetic secondary Apple gain-map JPEG */
	sec[sec_off++] = 0xFF;
	sec[sec_off++] = 0xD8;
	sec_off = append_app_seg(
	    sec, sec_off, 0xE1, "http://ns.adobe.com/xap/1.0/\0", 29, apple_xmp, strlen(apple_xmp));
	sec[sec_off++] = 0xFF;
	sec[sec_off++] = 0xD9;

	/* Build primary EXIF with MakerNote tags 33=14949/16673, 48=0/1 */
	exif_len = build_apple_exif_tiff(exif, 10u, 14949, 16673, 10u, 0, 1, 0u);

	/* Primary JPEG with EXIF + MPF pointing at secondary */
	buf[off++] = 0xFF;
	buf[off++] = 0xD8;
	off = append_app_seg(buf, off, 0xE1, "Exif\0\0", 6, exif, exif_len);
	static const uint8_t le_tiff[2] = {'I', 'I'};
	mpf_tiff_pos = off + 2 + 2 + 4;
	memset(mpf, 0, sizeof(mpf));
	memcpy(mpf, le_tiff, sizeof(le_tiff));
	put_le16(mpf + 2, 0x002Au);
	put_le32(mpf + 4, 8u);
	put_le16(mpf + 8, 2u);
	put_le16(mpf + 10, 0xB001u);
	put_le16(mpf + 12, 4u);
	put_le32(mpf + 14, 1u);
	put_le32(mpf + 18, 2u);
	put_le16(mpf + 22, 0xB002u);
	put_le16(mpf + 24, 7u);
	put_le32(mpf + 26, 32u);
	put_le32(mpf + 30, 32u);
	off = append_app_seg(buf, off, 0xE2, "MPF\0", 4, mpf, 64);
	buf[off++] = 0xFF;
	buf[off++] = 0xD9;
	/* Patch MPImage2 size & offset relative to MPF TIFF start */
	put_le32(buf + mpf_tiff_pos + 32 + 16 + 4, (uint32_t)sec_off);
	put_le32(buf + mpf_tiff_pos + 32 + 16 + 8, (uint32_t)(off - mpf_tiff_pos));
	off = append_bytes(buf, off, sec, sec_off);

	CU_ASSERT_EQUAL(rtloader_hdr_probe_buffer(buf, off, &probe), 1);
	CU_ASSERT_EQUAL(probe.found_gainmap, 1);
	CU_ASSERT_EQUAL(probe.has_metadata, 1);
	CU_ASSERT_EQUAL(probe.meta.is_apple_hdr, 1);
	CU_ASSERT_DOUBLE_EQUAL(probe.meta.apple_headroom, exp2(1.8), 1e-4);

	/* Verify inverse Rec.709 EOTF and Apple reconstruction math */
	CU_ASSERT_DOUBLE_EQUAL(rtloader_hdr_rec709_to_linear(0.0), 0.0, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(rtloader_hdr_rec709_to_linear(0.045), 0.01, 1e-12);
	CU_ASSERT_DOUBLE_EQUAL(rtloader_hdr_rec709_to_linear(1.0), 1.0, 1e-12);
	{
		unsigned char sdr[2] = {255u, 128u};
		unsigned char gm[2] = {255u, 0u};
		const unsigned char *sp[1] = {sdr};
		const unsigned char *gp[1] = {gm};
		float out_f[2];
		uint16_t out_u[2];
		rt_hdr_metadata am;

		rtloader_hdr_metadata_init(&am);
		am.has_gainmap = 1;
		am.is_apple_hdr = 1;
		am.apple_headroom = 4.0;
		CU_ASSERT_EQUAL(rtloader_hdr_reconstruct_ex(sp, NULL, 1, 2, 1, gp, 1, 2, 1, &am, RT_HDR_32BF, 0, out_f), 1);
		CU_ASSERT_DOUBLE_EQUAL(out_f[0], 4.0, 1e-5);
		CU_ASSERT_DOUBLE_EQUAL(out_f[1], rtloader_hdr_srgb_to_linear(128.0 / 255.0), 1e-5);

		CU_ASSERT_EQUAL(rtloader_hdr_reconstruct_ex(sp, NULL, 1, 2, 1, gp, 1, 2, 1, &am, RT_HDR_16BUI, 0, out_u), 1);
		CU_ASSERT_EQUAL(out_u[0], 65535u);
		CU_ASSERT_TRUE(out_u[1] > 10000u && out_u[1] < 40000u);
	}
}

static void
test_hdr_rotate_plane_u8(void)
{
	/* 3x2: [1, 2, 3; 4, 5, 6] */
	const unsigned char src[6] = {1, 2, 3, 4, 5, 6};
	unsigned char *dst = NULL;
	uint32_t dw = 0, dh = 0;

	CU_ASSERT_EQUAL(rtloader_hdr_rotate_plane_u8(src, 3, 2, 90, &dst, &dw, &dh), 1);
	CU_ASSERT_EQUAL(dw, 2u);
	CU_ASSERT_EQUAL(dh, 3u);
	CU_ASSERT_EQUAL(dst[0], 3);
	CU_ASSERT_EQUAL(dst[1], 6);
	CU_ASSERT_EQUAL(dst[4], 1);
	CU_ASSERT_EQUAL(dst[5], 4);
	rtdealloc(dst);

	CU_ASSERT_EQUAL(rtloader_hdr_rotate_plane_u8(src, 3, 2, 270, &dst, &dw, &dh), 1);
	CU_ASSERT_EQUAL(dw, 2u);
	CU_ASSERT_EQUAL(dh, 3u);
	CU_ASSERT_EQUAL(dst[0], 4);
	CU_ASSERT_EQUAL(dst[1], 1);
	CU_ASSERT_EQUAL(dst[4], 6);
	CU_ASSERT_EQUAL(dst[5], 3);
	rtdealloc(dst);

	CU_ASSERT_EQUAL(rtloader_hdr_rotate_plane_u8(src, 3, 2, 180, &dst, &dw, &dh), 1);
	CU_ASSERT_EQUAL(dw, 3u);
	CU_ASSERT_EQUAL(dh, 2u);
	CU_ASSERT_EQUAL(dst[0], 6);
	CU_ASSERT_EQUAL(dst[5], 1);
	rtdealloc(dst);

	CU_ASSERT_EQUAL(rtloader_hdr_rotate_plane_u8(src, 3, 2, 45, &dst, &dw, &dh), 0);
}

static size_t
build_test_icc_v2_desc(unsigned char *buf, const char *desc)
{
	size_t dlen = strlen(desc) + 1u;
	size_t tag_off = 144u;
	size_t tag_len = 12u + dlen;
	memset(buf, 0, tag_off + tag_len);
	put_be32(buf + 0, (uint32_t)(tag_off + tag_len));
	memcpy(buf + 16, "RGB ", 4);
	memcpy(buf + 36, "acsp", 4);
	put_be32(buf + 128, 1u);
	memcpy(buf + 132, "desc", 4);
	put_be32(buf + 136, (uint32_t)tag_off);
	put_be32(buf + 140, (uint32_t)tag_len);
	memcpy(buf + tag_off, "desc", 4);
	put_be32(buf + tag_off + 8, (uint32_t)dlen);
	memcpy(buf + tag_off + 12, desc, dlen);
	return tag_off + tag_len;
}

static size_t
build_test_icc_v4_mluc(unsigned char *buf, const char *desc)
{
	size_t n = strlen(desc);
	size_t tag_off = 144u;
	size_t rec_off = 28u;
	size_t tag_len = rec_off + n * 2u;
	size_t i;
	memset(buf, 0, tag_off + tag_len);
	put_be32(buf + 0, (uint32_t)(tag_off + tag_len));
	memcpy(buf + 16, "RGB ", 4);
	memcpy(buf + 36, "acsp", 4);
	put_be32(buf + 128, 1u);
	memcpy(buf + 132, "desc", 4);
	put_be32(buf + 136, (uint32_t)tag_off);
	put_be32(buf + 140, (uint32_t)tag_len);
	memcpy(buf + tag_off, "mluc", 4);
	put_be32(buf + tag_off + 8, 1u);
	put_be32(buf + tag_off + 12, 12u);
	memcpy(buf + tag_off + 16, "enUS", 4);
	put_be32(buf + tag_off + 20, (uint32_t)(n * 2u));
	put_be32(buf + tag_off + 24, (uint32_t)rec_off);
	for (i = 0; i < n; i++)
	{
		buf[tag_off + rec_off + i * 2u] = 0u;
		buf[tag_off + rec_off + i * 2u + 1u] = (unsigned char)desc[i];
	}
	return tag_off + tag_len;
}

static size_t
build_test_icc_xyz(unsigned char *buf, const int32_t r[3], const int32_t g[3], const int32_t b[3])
{
	size_t off = 132u + 3u * 12u;
	size_t i;
	const char *names[3] = {"rXYZ", "gXYZ", "bXYZ"};
	const int32_t *vals[3] = {r, g, b};
	memset(buf, 0, off + 3u * 20u);
	put_be32(buf + 0, (uint32_t)(off + 3u * 20u));
	memcpy(buf + 16, "RGB ", 4);
	memcpy(buf + 36, "acsp", 4);
	put_be32(buf + 128, 3u);
	for (i = 0; i < 3u; i++)
	{
		size_t toff = off + i * 20u;
		memcpy(buf + 132u + i * 12u, names[i], 4);
		put_be32(buf + 132u + i * 12u + 4u, (uint32_t)toff);
		put_be32(buf + 132u + i * 12u + 8u, 20u);
		memcpy(buf + toff, "XYZ ", 4);
		put_be32(buf + toff + 8u, (uint32_t)vals[i][0]);
		put_be32(buf + toff + 12u, (uint32_t)vals[i][1]);
		put_be32(buf + toff + 16u, (uint32_t)vals[i][2]);
	}
	return off + 3u * 20u;
}

static void
test_hdr_display_p3_icc_and_matrix(void)
{
	unsigned char icc[512];
	size_t icc_len;
	double r, g, b;
	const int32_t p3_r[3] = {33759, 15807, -69};
	const int32_t p3_g[3] = {19135, 45367, 2745};
	const int32_t p3_b[3] = {10296, 4363, 51385};
	const int32_t srgb_r[3] = {28578, 14582, 913};
	const int32_t srgb_g[3] = {25235, 46981, 6364};
	const int32_t srgb_b[3] = {9376, 3973, 46804};

	/* ICC v2 ASCII desc */
	icc_len = build_test_icc_v2_desc(icc, "Display P3");
	CU_ASSERT_EQUAL(rtloader_hdr_icc_is_display_p3(icc, icc_len), 1);

	icc_len = build_test_icc_v2_desc(icc, "sRGB IEC61966-2.1");
	CU_ASSERT_EQUAL(rtloader_hdr_icc_is_display_p3(icc, icc_len), 0);

	/* ICC v4 UTF-16BE mluc (matches Apple HEIC and Samsung Ultra HDR JPEGs) */
	icc_len = build_test_icc_v4_mluc(icc, "Display P3");
	CU_ASSERT_EQUAL(rtloader_hdr_icc_is_display_p3(icc, icc_len), 1);

	icc_len = build_test_icc_v4_mluc(icc, "DCI-P3 D65 Gamut with sRGB Transfer");
	CU_ASSERT_EQUAL(rtloader_hdr_icc_is_display_p3(icc, icc_len), 1);

	/* D50-adapted XYZ chromaticities */
	icc_len = build_test_icc_xyz(icc, p3_r, p3_g, p3_b);
	CU_ASSERT_EQUAL(rtloader_hdr_icc_is_display_p3(icc, icc_len), 1);

	icc_len = build_test_icc_xyz(icc, srgb_r, srgb_g, srgb_b);
	CU_ASSERT_EQUAL(rtloader_hdr_icc_is_display_p3(icc, icc_len), 0);

	/* Exact 3x3 Display P3 -> linear Rec.709/sRGB matrix */
	rtloader_hdr_display_p3_to_srgb(1.0, 0.0, 0.0, &r, &g, &b);
	CU_ASSERT_DOUBLE_EQUAL(r, 1.2249401, 1e-7);
	CU_ASSERT_DOUBLE_EQUAL(g, -0.0420569, 1e-7);
	CU_ASSERT_DOUBLE_EQUAL(b, -0.0196376, 1e-7);

	rtloader_hdr_display_p3_to_srgb(0.0, 1.0, 0.0, &r, &g, &b);
	CU_ASSERT_DOUBLE_EQUAL(r, -0.2249402, 1e-7);
	CU_ASSERT_DOUBLE_EQUAL(g, 1.0420571, 1e-7);
	CU_ASSERT_DOUBLE_EQUAL(b, -0.0786361, 1e-7);

	rtloader_hdr_display_p3_to_srgb(0.0, 0.0, 1.0, &r, &g, &b);
	CU_ASSERT_DOUBLE_EQUAL(r, 0.0, 1e-7);
	CU_ASSERT_DOUBLE_EQUAL(g, 0.0, 1e-7);
	CU_ASSERT_DOUBLE_EQUAL(b, 1.0982736, 1e-7);

	/* Neutral white stays neutral */
	rtloader_hdr_display_p3_to_srgb(1.0, 1.0, 1.0, &r, &g, &b);
	CU_ASSERT_DOUBLE_EQUAL(r, 1.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(g, 1.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(b, 1.0, 1e-6);

	/* Reconstruct: 32BF preserves signed out-of-gamut P3 red; 16BUI clamps negatives to 0 */
	{
		unsigned char sdr_r[1] = {255u};
		unsigned char sdr_g[1] = {0u};
		unsigned char sdr_b[1] = {0u};
		unsigned char gm[1] = {0u};
		const unsigned char *sp[3] = {sdr_r, sdr_g, sdr_b};
		const unsigned char *gp[1] = {gm};
		rt_hdr_metadata am;
		float out_f[3];
		uint16_t out_u[3];

		rtloader_hdr_metadata_init(&am);
		am.has_gainmap = 1;
		am.is_apple_hdr = 1;
		am.apple_headroom = 2.0;

		/* p3_to_srgb = 1 */
		CU_ASSERT_EQUAL(
		    rtloader_hdr_reconstruct_opts(sp, NULL, 3, 1, 1, gp, 1, 1, 1, &am, RT_HDR_32BF, 0, 1, out_f), 1);
		CU_ASSERT_DOUBLE_EQUAL(out_f[0], 1.2249401, 1e-5);
		CU_ASSERT_DOUBLE_EQUAL(out_f[1], -0.0420569, 1e-5);
		CU_ASSERT_DOUBLE_EQUAL(out_f[2], -0.0196376, 1e-5);

		/* p3_to_srgb = 0 (raw / --hdr-raw / --fast) leaves P3 primaries unconverted */
		CU_ASSERT_EQUAL(
		    rtloader_hdr_reconstruct_opts(sp, NULL, 3, 1, 1, gp, 1, 1, 1, &am, RT_HDR_32BF, 0, 0, out_f), 1);
		CU_ASSERT_DOUBLE_EQUAL(out_f[0], 1.0, 1e-5);
		CU_ASSERT_DOUBLE_EQUAL(out_f[1], 0.0, 1e-5);
		CU_ASSERT_DOUBLE_EQUAL(out_f[2], 0.0, 1e-5);

		/* 16BUI clamps negatives to 0 */
		CU_ASSERT_EQUAL(
		    rtloader_hdr_reconstruct_opts(sp, NULL, 3, 1, 1, gp, 1, 1, 1, &am, RT_HDR_16BUI, 0, 1, out_u), 1);
		CU_ASSERT_TRUE(out_u[0] > 40000u);
		CU_ASSERT_EQUAL(out_u[1], 0u);
		CU_ASSERT_EQUAL(out_u[2], 0u);
	}
}

static void
test_hdr_auto_detect_and_non_hdr_passthrough(void)
{
	GDALDriverH tif_drv;
	GDALDatasetH ds;
	const char *tif_path = "/vsimem/cu_hdr_non_hdr_8bui.tif";
	const char *plain_jpg_path = "/vsimem/cu_hdr_plain.jpg";
	const char *hdr_jpg_path = POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/hdr_synthetic.jpg";
	unsigned char plain_jpg[8] = {0xFF, 0xD8, 0xFF, 0xDA, 0x00, 0x02, 0xFF, 0xD9};
	unsigned char px[4] = {10, 20, 30, 40};
	VSILFILE *fp;

	GDALAllRegister();

	/* Non-HDR 8BUI GeoTIFF: auto-HDR probe returns 0 and native 8BUI stays untouched */
	tif_drv = GDALGetDriverByName("GTiff");
	CU_ASSERT_PTR_NOT_NULL_FATAL(tif_drv);
	ds = GDALCreate(tif_drv, tif_path, 2, 2, 1, GDT_Byte, NULL);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ds);
	CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(ds, 1), GF_Write, 0, 0, 2, 2, px, 2, 2, GDT_Byte, 0, 0),
			CE_None);
	GDALClose(ds);

	CU_ASSERT_EQUAL(rtloader_hdr_file_has_hdr(tif_path), 0);
	ds = GDALOpenShared(tif_path, GA_ReadOnly);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ds);
	CU_ASSERT_EQUAL(GDALGetRasterDataType(GDALGetRasterBand(ds, 1)), GDT_Byte);
	GDALClose(ds);
	VSIUnlink(tif_path);

	/* Plain JPEG without gain map: auto-HDR probe returns 0 */
	fp = VSIFileFromMemBuffer(plain_jpg_path, plain_jpg, sizeof(plain_jpg), FALSE);
	CU_ASSERT_PTR_NOT_NULL_FATAL(fp);
	VSIFCloseL(fp);
	CU_ASSERT_EQUAL(rtloader_hdr_file_has_hdr(plain_jpg_path), 0);
	VSIUnlink(plain_jpg_path);

	/* Synthetic Ultra HDR JPEG: auto-HDR probe returns 1 */
	CU_ASSERT_EQUAL(rtloader_hdr_file_has_hdr(hdr_jpg_path), 1);

	/* Probe synthetic JPEG with Display P3 ICC profile sets is_display_p3 = 1 */
	{
		unsigned char icc[512];
		unsigned char buf[2048];
		unsigned char sec[512];
		unsigned char mpf[64];
		unsigned char icc_hdr[14];
		size_t icc_len, off = 0, sec_off = 0, mpf_tiff_pos;
		const char *xmp =
		    "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF "
		    "xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
		    "<rdf:Description xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\">"
		    "<hdrgm:Version>1.0</hdrgm:Version>"
		    "<hdrgm:GainMapMax>2.0</hdrgm:GainMapMax>"
		    "<hdrgm:HDRCapacityMax>2.0</hdrgm:HDRCapacityMax>"
		    "</rdf:Description></rdf:RDF></x:xmpmeta>";
		rt_hdr_probe probe;

		static const uint8_t icc_sig[12] = {'I', 'C', 'C', '_', 'P', 'R', 'O', 'F', 'I', 'L', 'E', 0};
		icc_len = build_test_icc_v4_mluc(icc, "Display P3");
		memcpy(icc_hdr, icc_sig, sizeof(icc_sig));
		icc_hdr[12] = 1u;
		icc_hdr[13] = 1u;

		sec[sec_off++] = 0xFF;
		sec[sec_off++] = 0xD8;
		sec_off = append_app_seg(
		    sec, sec_off, 0xE1, "http://ns.adobe.com/xap/1.0/\0", 29, xmp, strlen(xmp));
		sec[sec_off++] = 0xFF;
		sec[sec_off++] = 0xD9;

		buf[off++] = 0xFF;
		buf[off++] = 0xD8;
		off = append_app_seg(buf, off, 0xE2, icc_hdr, 14, icc, icc_len);
		static const uint8_t le_tiff[2] = {'I', 'I'};
		mpf_tiff_pos = off + 2 + 2 + 4;
		memset(mpf, 0, sizeof(mpf));
		memcpy(mpf, le_tiff, sizeof(le_tiff));
		put_le16(mpf + 2, 0x002Au);
		put_le32(mpf + 4, 8u);
		put_le16(mpf + 8, 2u);
		put_le16(mpf + 10, 0xB001u);
		put_le16(mpf + 12, 4u);
		put_le32(mpf + 14, 1u);
		put_le32(mpf + 18, 2u);
		put_le16(mpf + 22, 0xB002u);
		put_le16(mpf + 24, 7u);
		put_le32(mpf + 26, 32u);
		put_le32(mpf + 30, 32u);
		off = append_app_seg(buf, off, 0xE2, "MPF\0", 4, mpf, 64);
		buf[off++] = 0xFF;
		buf[off++] = 0xD9;
		put_le32(buf + mpf_tiff_pos + 32 + 16 + 4, (uint32_t)sec_off);
		put_le32(buf + mpf_tiff_pos + 32 + 16 + 8, (uint32_t)(off - mpf_tiff_pos));
		off = append_bytes(buf, off, sec, sec_off);

		CU_ASSERT_EQUAL(rtloader_hdr_probe_buffer(buf, off, &probe), 1);
		CU_ASSERT_EQUAL(probe.found_gainmap, 1);
		CU_ASSERT_EQUAL(probe.has_metadata, 1);
		CU_ASSERT_EQUAL(probe.has_icc, 1);
		CU_ASSERT_EQUAL(probe.is_display_p3, 1);
	}
}

static void
test_hdr_jpeg_pocs_reconstruct(void)
{
	/* Verify continuous float32 base reconstruction and HDR+POCS integration. */
	float r[4] = {0.0f, 0.5f, 1.0f, 1.0f};
	float g[4] = {0.0f, 0.5f, 0.0f, 1.0f};
	float b[4] = {0.0f, 0.5f, 0.0f, 1.0f};
	unsigned char alpha[4] = {255u, 128u, 255u, 0u};
	unsigned char gm[4] = {0u, 255u, 0u, 255u};
	const float *fp[3] = {r, g, b};
	const unsigned char *gp[1] = {gm};
	unsigned char dummy_u8[4] = {0u, 0u, 0u, 0u};
	const unsigned char *up[3] = {dummy_u8, dummy_u8, dummy_u8};
	rt_hdr_metadata meta;
	float out_f[16];
	uint16_t out_u[12];
	const char *hdr_jpg_path = POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/hdr_synthetic.jpg";
	GDALDatasetH ds_pocs, ds_dq, ds_raw_pocs, ds_raw_gdal;

	rtloader_hdr_metadata_init(&meta);
	meta.has_gainmap = 1;
	meta.gain_map_min[0] = meta.gain_map_min[1] = meta.gain_map_min[2] = 0.0;
	meta.gain_map_max[0] = meta.gain_map_max[1] = meta.gain_map_max[2] = 2.0;
	meta.gamma[0] = meta.gamma[1] = meta.gamma[2] = 1.0;
	meta.offset_sdr[0] = meta.offset_sdr[1] = meta.offset_sdr[2] = 0.0;
	meta.offset_hdr[0] = meta.offset_hdr[1] = meta.offset_hdr[2] = 0.0;
	meta.hdr_capacity_max = 2.0;

	/* Reject NULL / ambiguous dual-source inputs cleanly. */
	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct_f32(NULL, NULL, 3, 2, 2, gp, 1, 2, 2, &meta, RT_HDR_32BF, 0, out_f),
			0);
	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct_opts(up, NULL, 3, 2, 2, gp, 1, 2, 2, &meta, RT_HDR_32BF, 0, 0, NULL),
			0);

	/* Continuous float32 base with Display P3 matrix + alpha + headroom > 1.0. */
	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct_f32(fp, alpha, 3, 2, 2, gp, 1, 2, 2, &meta, RT_HDR_32BF, 1, out_f), 1);
	CU_ASSERT_DOUBLE_EQUAL(out_f[0], 0.0, 1e-6);
	CU_ASSERT_DOUBLE_EQUAL(out_f[1], rtloader_hdr_srgb_to_linear(0.5) * 4.0, 1e-5);
	CU_ASSERT_DOUBLE_EQUAL(out_f[2], 1.2249401, 1e-5);
	CU_ASSERT_DOUBLE_EQUAL(out_f[6], -0.0420569, 1e-5);
	CU_ASSERT_DOUBLE_EQUAL(out_f[10], -0.0196376, 1e-5);
	CU_ASSERT_DOUBLE_EQUAL(out_f[3], 4.0, 1e-5);
	CU_ASSERT_DOUBLE_EQUAL(out_f[13], 128.0 / 255.0, 1e-6);

	/* 16BUI headroom-normalized output clamps negative out-of-gamut P3 values. */
	CU_ASSERT_EQUAL(rtloader_hdr_reconstruct_f32(fp, NULL, 3, 2, 2, gp, 1, 2, 2, &meta, RT_HDR_16BUI, 1, out_u), 1);
	CU_ASSERT_EQUAL(out_u[3], 65535u);
	CU_ASSERT_EQUAL(out_u[6], 0u);
	CU_ASSERT_EQUAL(out_u[10], 0u);

	/* End-to-end HDR JPEG open: wrap lossy JpegPocsSample.jpg with gain-map XMP
	 * in /vsimem/ to verify POCS+HDR diverges from GDAL+ST_Dequantize while
	 * --hdr-raw stays bit-exact, and verify hdr_synthetic.jpg headroom. */
	GDALAllRegister();
	{
		const char *vsi_lossy = "/vsimem/cu_hdr_pocs_lossy.jpg";
		const char *xmp_sig = "http://ns.adobe.com/xap/1.0/";
		const char *gm_xmp =
		    "<rdf:Description xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" "
		    "hdrgm:Version=\"1.0\" hdrgm:GainMapMax=\"2.0\" hdrgm:HDRCapacityMax=\"2.0\" "
		    "hdrgm:OffsetSDR=\"0\" hdrgm:OffsetHDR=\"0\"/>";
		unsigned char *pri_buf = NULL;
		unsigned char *combo = NULL;
		size_t pri_len = 0, gm_total = 0, tot_len = 0, pos = 0;
		FILE *fp_in;
		VSILFILE *vfp;
		char pri_xmp[768];
		long fsz;

		fp_in = fopen(POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/JpegPocsSample.jpg", "rb");
		CU_ASSERT_PTR_NOT_NULL_FATAL(fp_in);
		CU_ASSERT_EQUAL(fseek(fp_in, 0, SEEK_END), 0);
		fsz = ftell(fp_in);
		CU_ASSERT_TRUE(fsz > 2);
		CU_ASSERT_EQUAL(fseek(fp_in, 0, SEEK_SET), 0);
		pri_buf = (unsigned char *)malloc((size_t)fsz);
		CU_ASSERT_PTR_NOT_NULL_FATAL(pri_buf);
		CU_ASSERT_EQUAL(fread(pri_buf, 1, (size_t)fsz, fp_in), (size_t)fsz);
		fclose(fp_in);
		pri_len = (size_t)fsz;

		gm_total = 2u + 4u + 29u + strlen(gm_xmp) + (pri_len - 2u);
		snprintf(pri_xmp,
			 sizeof(pri_xmp),
			 "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF "
			 "xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
			 "<rdf:Description xmlns:Container=\"http://ns.google.com/photos/1.0/container/\" "
			 "xmlns:Item=\"http://ns.google.com/photos/1.0/container/item/\" "
			 "xmlns:hdrgm=\"http://ns.adobe.com/hdr-gain-map/1.0/\" hdrgm:Version=\"1.0\">"
			 "<Container:Directory><rdf:Seq>"
			 "<rdf:li><Container:Item Item:Semantic=\"Primary\" Item:Mime=\"image/jpeg\"/></rdf:li>"
			 "<rdf:li><Container:Item Item:Semantic=\"GainMap\" Item:Mime=\"image/jpeg\" "
			 "Item:Length=\"%zu\"/></rdf:li>"
			 "</rdf:Seq></Container:Directory></rdf:Description></rdf:RDF></x:xmpmeta>",
			 gm_total);

		tot_len = pri_len + 4u + 29u + strlen(pri_xmp) + gm_total;
		combo = (unsigned char *)malloc(tot_len);
		CU_ASSERT_PTR_NOT_NULL_FATAL(combo);

		combo[pos++] = 0xFF;
		combo[pos++] = 0xD8;
		pos = append_app_seg(combo, pos, 0xE1, xmp_sig, 29, pri_xmp, strlen(pri_xmp));
		pos = append_bytes(combo, pos, pri_buf + 2, pri_len - 2);
		combo[pos++] = 0xFF;
		combo[pos++] = 0xD8;
		pos = append_app_seg(combo, pos, 0xE1, xmp_sig, 29, gm_xmp, strlen(gm_xmp));
		pos = append_bytes(combo, pos, pri_buf + 2, pri_len - 2);
		CU_ASSERT_EQUAL(pos, tot_len);
		free(pri_buf);

		vfp = VSIFileFromMemBuffer(vsi_lossy, combo, tot_len, FALSE);
		CU_ASSERT_PTR_NOT_NULL_FATAL(vfp);
		VSIFCloseL(vfp);

		ds_pocs = rtloader_hdr_open_ex(vsi_lossy, RT_HDR_32BF, 1, 1, 1);
		ds_dq = rtloader_hdr_open_ex(vsi_lossy, RT_HDR_32BF, 1, 1, 0);
		ds_raw_pocs = rtloader_hdr_open_ex(vsi_lossy, RT_HDR_32BF, 0, 0, 1);
		ds_raw_gdal = rtloader_hdr_open_ex(vsi_lossy, RT_HDR_32BF, 0, 0, 0);
		CU_ASSERT_PTR_NOT_NULL_FATAL(ds_pocs);
		CU_ASSERT_PTR_NOT_NULL_FATAL(ds_dq);
		CU_ASSERT_PTR_NOT_NULL_FATAL(ds_raw_pocs);
		CU_ASSERT_PTR_NOT_NULL_FATAL(ds_raw_gdal);

		{
			int w = GDALGetRasterXSize(ds_pocs);
			int h = GDALGetRasterYSize(ds_pocs);
			size_t n = (size_t)w * (size_t)h;
			float *buf_pocs = (float *)malloc(n * sizeof(float));
			float *buf_dq = (float *)malloc(n * sizeof(float));
			float *buf_rp = (float *)malloc(n * sizeof(float));
			float *buf_rg = (float *)malloc(n * sizeof(float));
			float max_pocs = 0.0f;
			int diffs_pocs_vs_dq = 0;
			int diffs_raw = 0;

			CU_ASSERT_PTR_NOT_NULL_FATAL(buf_pocs);
			CU_ASSERT_PTR_NOT_NULL_FATAL(buf_dq);
			CU_ASSERT_PTR_NOT_NULL_FATAL(buf_rp);
			CU_ASSERT_PTR_NOT_NULL_FATAL(buf_rg);

			CU_ASSERT_EQUAL(
			    GDALRasterIO(
				GDALGetRasterBand(ds_pocs, 1), GF_Read, 0, 0, w, h, buf_pocs, w, h, GDT_Float32, 0, 0),
			    CE_None);
			CU_ASSERT_EQUAL(
			    GDALRasterIO(
				GDALGetRasterBand(ds_dq, 1), GF_Read, 0, 0, w, h, buf_dq, w, h, GDT_Float32, 0, 0),
			    CE_None);
			CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(ds_raw_pocs, 1),
						     GF_Read,
						     0,
						     0,
						     w,
						     h,
						     buf_rp,
						     w,
						     h,
						     GDT_Float32,
						     0,
						     0),
					CE_None);
			CU_ASSERT_EQUAL(GDALRasterIO(GDALGetRasterBand(ds_raw_gdal, 1),
						     GF_Read,
						     0,
						     0,
						     w,
						     h,
						     buf_rg,
						     w,
						     h,
						     GDT_Float32,
						     0,
						     0),
					CE_None);

			for (size_t i = 0; i < n; i++)
			{
				if (buf_pocs[i] > max_pocs)
					max_pocs = buf_pocs[i];
				if (fabsf(buf_pocs[i] - buf_dq[i]) > 1e-6f)
					diffs_pocs_vs_dq++;
				if (buf_rp[i] != buf_rg[i])
					diffs_raw++;
			}
			CU_ASSERT_TRUE(max_pocs > 1.0f);
			/* --hdr-raw (dequantize=0) must ignore use_jpeg_pocs and stay bit-exact. */
			CU_ASSERT_EQUAL(diffs_raw, 0);
			if (rtloader_jpeg_pocs_have_libjpeg())
			{
				CU_ASSERT_TRUE(diffs_pocs_vs_dq > 0);
			}
			else
			{
				CU_ASSERT_EQUAL(diffs_pocs_vs_dq, 0);
			}

			free(buf_pocs);
			free(buf_dq);
			free(buf_rp);
			free(buf_rg);
		}

		GDALClose(ds_pocs);
		GDALClose(ds_dq);
		GDALClose(ds_raw_pocs);
		GDALClose(ds_raw_gdal);

		/* 16BUI HDR JPEG via POCS also succeeds cleanly. */
		ds_pocs = rtloader_hdr_open_ex(vsi_lossy, RT_HDR_16BUI, 1, 1, 1);
		CU_ASSERT_PTR_NOT_NULL_FATAL(ds_pocs);
		CU_ASSERT_EQUAL(GDALGetRasterDataType(GDALGetRasterBand(ds_pocs, 1)), GDT_UInt16);
		GDALClose(ds_pocs);

		VSIUnlink(vsi_lossy);
		free(combo);
	}

	/* Also confirm synthetic HDR JPEG fixture preserves headroom > 3.5. */
	ds_pocs = rtloader_hdr_open_ex(hdr_jpg_path, RT_HDR_32BF, 1, 1, 1);
	CU_ASSERT_PTR_NOT_NULL_FATAL(ds_pocs);
	{
		int w = GDALGetRasterXSize(ds_pocs);
		int h = GDALGetRasterYSize(ds_pocs);
		float *buf = (float *)malloc((size_t)w * (size_t)h * sizeof(float));
		float max_v = 0.0f;
		CU_ASSERT_PTR_NOT_NULL_FATAL(buf);
		CU_ASSERT_EQUAL(
		    GDALRasterIO(GDALGetRasterBand(ds_pocs, 1), GF_Read, 0, 0, w, h, buf, w, h, GDT_Float32, 0, 0),
		    CE_None);
		for (size_t i = 0; i < (size_t)w * (size_t)h; i++)
		{
			if (buf[i] > max_v)
				max_v = buf[i];
		}
		CU_ASSERT_TRUE(max_v > 3.5f);
		free(buf);
	}
	GDALClose(ds_pocs);
}

void
hdr_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("hdr", NULL, NULL);
	PG_ADD_TEST(suite, test_hdr_xmp_scalar_ns_and_validation);
	PG_ADD_TEST(suite, test_hdr_xmp_multichannel_seq);
	PG_ADD_TEST(suite, test_hdr_iso21496_parse);
	PG_ADD_TEST(suite, test_hdr_mpf_and_container_skip_exif_thumb);
	PG_ADD_TEST(suite, test_hdr_container_padding_interscan_and_self_reject);
	PG_ADD_TEST(suite, test_hdr_reconstruct_math_noclip_and_alpha);
	PG_ADD_TEST(suite, test_hdr_edge_guided_upsampling);
	PG_ADD_TEST(suite, test_hdr_non_hdr_promotion_nodata_and_errors);
	PG_ADD_TEST(suite, test_hdr_dequantize_vs_raw);
	PG_ADD_TEST(suite, test_hdr_apple_makernote_and_xmp);
	PG_ADD_TEST(suite, test_hdr_apple_probe_and_reconstruct);
	PG_ADD_TEST(suite, test_hdr_rotate_plane_u8);
	PG_ADD_TEST(suite, test_hdr_display_p3_icc_and_matrix);
	PG_ADD_TEST(suite, test_hdr_auto_detect_and_non_hdr_passthrough);
	PG_ADD_TEST(suite, test_hdr_jpeg_pocs_reconstruct);
}
