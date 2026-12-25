/*
 * PostGIS Raster - Unit tests for raster2pgsql video & Motion Photo helpers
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

#include <stdlib.h>
#include <string.h>
#include "CUnit/Basic.h"
#include "cu_tester.h"
#include "../../loader/rtloader_video.h"

static void
test_video_extensions(void)
{
	CU_ASSERT_TRUE(rtloader_video_is_video_ext("clip.mp4"));
	CU_ASSERT_TRUE(rtloader_video_is_video_ext("/tmp/dir/flight.MOV"));
	CU_ASSERT_TRUE(rtloader_video_is_video_ext("drone.mkv"));
	CU_ASSERT_TRUE(rtloader_video_is_video_ext("a.webm"));
	CU_ASSERT_TRUE(rtloader_video_is_video_ext("b.avi"));
	CU_ASSERT_TRUE(rtloader_video_is_video_ext("c.m4v"));
	CU_ASSERT_TRUE(rtloader_video_is_video_ext("d.ts"));
	CU_ASSERT_FALSE(rtloader_video_is_video_ext("photo.jpg"));
	CU_ASSERT_FALSE(rtloader_video_is_video_ext("table.mp4.bak"));
	CU_ASSERT_FALSE(rtloader_video_is_video_ext("dir.mp4/file"));
	CU_ASSERT_FALSE(rtloader_video_is_video_ext(NULL));

	CU_ASSERT_TRUE(rtloader_video_is_jpeg_ext("img.jpg"));
	CU_ASSERT_TRUE(rtloader_video_is_jpeg_ext("IMG.JPEG"));
	CU_ASSERT_FALSE(rtloader_video_is_jpeg_ext("img.heic"));

	CU_ASSERT_TRUE(rtloader_video_is_heif_ext("live.heic"));
	CU_ASSERT_TRUE(rtloader_video_is_heif_ext("LIVE.HEIF"));
	CU_ASSERT_FALSE(rtloader_video_is_heif_ext("live.mov"));
}

static void
test_mp4_box_validation(void)
{
	/* Valid 24-byte ftyp box with brand 'mp42' */
	static const uint8_t valid_ftyp[24] = {0, 0, 0, 24, 'f', 't', 'y', 'p', 'm', 'p', '4', '2',
					       0, 0, 0, 0,  'i', 's', 'o', 'm', 'm', 'p', '4', '2'};
	/* Valid 64-bit extended size ftyp box (size=1, ext=24) */
	static const uint8_t valid_ftyp64[24] = {0, 0, 0, 1,  'f', 't', 'y', 'p', 0, 0, 0, 0,
						 0, 0, 0, 24, 'i', 's', 'o', 'm', 0, 0, 0, 0};
	/* Bad size exceeding remaining file bytes */
	static const uint8_t bad_sz[16] = {0, 0, 1, 0, 'f', 't', 'y', 'p', 'm', 'p', '4', '2', 0, 0, 0, 0};
	/* Bad non-printable brand */
	static const uint8_t bad_brand[16] = {0, 0, 0, 16, 'f', 't', 'y', 'p', 0x01, 0x02, 0x03, 0x04, 0, 0, 0, 0};
	/* Wrong box type */
	static const uint8_t wrong_type[16] = {0, 0, 0, 16, 'm', 'd', 'a', 't', 'm', 'p', '4', '2', 0, 0, 0, 0};

	CU_ASSERT_TRUE(rtloader_video_validate_mp4_box(valid_ftyp, sizeof(valid_ftyp), 100));
	CU_ASSERT_TRUE(rtloader_video_validate_mp4_box(valid_ftyp64, sizeof(valid_ftyp64), 24));
	CU_ASSERT_FALSE(rtloader_video_validate_mp4_box(valid_ftyp, 8, 100));
	CU_ASSERT_FALSE(rtloader_video_validate_mp4_box(bad_sz, sizeof(bad_sz), 32));
	CU_ASSERT_FALSE(rtloader_video_validate_mp4_box(bad_brand, sizeof(bad_brand), 100));
	CU_ASSERT_FALSE(rtloader_video_validate_mp4_box(wrong_type, sizeof(wrong_type), 100));
}

static void
test_xmp_offset_parsing(void)
{
	const char *pixel_xmp =
	    "<x:xmpmeta><rdf:RDF><rdf:Description GCamera:MicroVideo=\"1\" "
	    "GCamera:MicroVideoOffset=\"4000\"/></rdf:RDF></x:xmpmeta>";
	const char *samsung_xmp =
	    "<x:xmpmeta><rdf:RDF><rdf:Description GCamera:MotionPhoto=\"1\">"
	    "<Container:Directory><rdf:Seq>"
	    "<rdf:li><Container:Item Item:Mime=\"image/jpeg\" Item:Semantic=\"Primary\" Item:Length=\"0\"/></rdf:li>"
	    "<rdf:li><Container:Item Item:Mime=\"video/mp4\" Item:Semantic=\"MotionPhoto\" "
	    "Item:Length=\"4049971\" Item:Padding=\"0\"/></rdf:li>"
	    "</rdf:Seq></Container:Directory></rdf:Description></rdf:RDF></x:xmpmeta>";
	const char *bad_xmp_oob = "<rdf:Description GCamera:MicroVideoOffset=\"5938293\"/>";
	const char *bad_xmp_alpha = "<rdf:Description GCamera:MicroVideoOffset=\"12ab\"/>";
	const char *bad_xmp_small = "<rdf:Description GCamera:MicroVideoOffset=\"8\"/>";
	const char *elem_xmp =
	    "<rdf:Description><GCamera:MicroVideoOffset>2048</GCamera:MicroVideoOffset></rdf:Description>";
	const char *both_xmp =
	    "<rdf:Description g:MotionPhoto = \"1\" g:MicroVideoOffset = \"999\">"
	    "<c:Item i:Mime = 'video/mp4' i:Length = '4000'/></rdf:Description>";
	const char *disabled_xmp =
	    "<rdf:Description GCamera:MotionPhoto=\"0\" GCamera:MicroVideoOffset=\"4000\">"
	    "<Container:Item Item:Mime=\"video/mp4\" Item:Length=\"4000\"/></rdf:Description>";
	const char *disabled_mv_xmp =
	    "<rdf:Description GCamera:MicroVideo=\" 0 \" GCamera:MicroVideoOffset=\"4000\"/>";
	uint64_t off = 0;

	CU_ASSERT_TRUE(rtloader_video_parse_xmp_offset(pixel_xmp, 10000, &off));
	CU_ASSERT_EQUAL(off, 6000);

	CU_ASSERT_TRUE(rtloader_video_parse_xmp_offset(samsung_xmp, 5938293, &off));
	CU_ASSERT_EQUAL(off, 1888322);

	CU_ASSERT_TRUE(rtloader_video_parse_xmp_offset(elem_xmp, 10000, &off));
	CU_ASSERT_EQUAL(off, 7952);

	/* Container:Directory takes precedence over legacy MicroVideoOffset; alternate prefixes and whitespace work */
	CU_ASSERT_TRUE(rtloader_video_parse_xmp_offset(both_xmp, 10000, &off));
	CU_ASSERT_EQUAL(off, 6000);

	/* Explicit MotionPhoto="0" and MicroVideo="0" must suppress detection */
	CU_ASSERT_FALSE(rtloader_video_parse_xmp_offset(disabled_xmp, 10000, &off));
	CU_ASSERT_FALSE(rtloader_video_parse_xmp_offset(disabled_mv_xmp, 10000, &off));

	/* Out-of-bounds, non-numeric, and too-small offsets must be rejected */
	CU_ASSERT_FALSE(rtloader_video_parse_xmp_offset(bad_xmp_oob, 5938293, &off));
	CU_ASSERT_FALSE(rtloader_video_parse_xmp_offset(bad_xmp_alpha, 10000, &off));
	CU_ASSERT_FALSE(rtloader_video_parse_xmp_offset(bad_xmp_small, 10000, &off));
	CU_ASSERT_FALSE(rtloader_video_parse_xmp_offset(NULL, 10000, &off));
}

static void
test_samsung_offset_scan(void)
{
	uint8_t buf[80];
	uint64_t off = 0;

	/* JPEG SOI + junk + EOI + MotionPhoto_Data + ftyp(24) + moov(16) */
	memset(buf, 0, sizeof(buf));
	buf[0] = 0xFF;
	buf[1] = 0xD8;
	buf[10] = 0xFF;
	buf[11] = 0xD9;
	memcpy(buf + 12, "MotionPhoto_Data", 16);
	buf[28] = 0;
	buf[29] = 0;
	buf[30] = 0;
	buf[31] = 24;
	memcpy(buf + 32, "ftypmp42", 8);
	buf[52] = 0;
	buf[53] = 0;
	buf[54] = 0;
	buf[55] = 16;
	memcpy(buf + 56, "moov", 4);

	CU_ASSERT_TRUE(rtloader_video_find_samsung_offset(buf, sizeof(buf), &off));
	CU_ASSERT_EQUAL(off, 28);

	/* Without MotionPhoto_Data marker, still finds ftyp after EOI when next box is moov */
	memset(buf + 12, 0xAA, 16);
	CU_ASSERT_TRUE(rtloader_video_find_samsung_offset(buf, sizeof(buf), &off));
	CU_ASSERT_EQUAL(off, 28);

	/* Truncated/malformed ftyp after EOI must be rejected */
	buf[31] = 99; /* exceeds buffer */
	CU_ASSERT_FALSE(rtloader_video_find_samsung_offset(buf, sizeof(buf), &off));

	/* Garbage next box type after ftyp must be rejected in EOI fallback */
	buf[31] = 24;
	memcpy(buf + 56, "XXXX", 4);
	CU_ASSERT_FALSE(rtloader_video_find_samsung_offset(buf, sizeof(buf), &off));
}

static void
test_detect_motion_source_file(void)
{
	const char *fixture = POSTGIS_TOP_SRC_DIR "/raster/test/regress/loader/BatumiMotionPhoto.jpg";
	const char *disabled_xmp = "<rdf:Description GCamera:MotionPhoto=\"0\"/>";
	rtloader_video_source src;

	/* Production file scanner must locate embedded MP4 in real Samsung fixture */
	CU_ASSERT_TRUE(rtloader_video_detect_motion_source(fixture, NULL, &src));
	CU_ASSERT_TRUE(src.offset > 0);
	CU_ASSERT_TRUE(src.length > 1000);
	CU_ASSERT_EQUAL(src.is_standalone, 0);

	/* Explicit MotionPhoto="0" must disable detection even when trailer exists */
	CU_ASSERT_FALSE(rtloader_video_detect_motion_source(fixture, disabled_xmp, &src));
}

static void
test_frame_sampling_and_pts(void)
{
	int64_t *idx = NULL;
	size_t n = 0;
	double next_pts = 0.0;
	int init = 0;

	/* 75 frames, sample 5 -> 0, 18, 37, 55, 74 */
	CU_ASSERT_TRUE(rtloader_video_frame_indices(75, 5, &idx, &n));
	CU_ASSERT_EQUAL(n, 5);
	CU_ASSERT_EQUAL(idx[0], 0);
	CU_ASSERT_EQUAL(idx[1], 18);
	CU_ASSERT_EQUAL(idx[2], 37);
	CU_ASSERT_EQUAL(idx[3], 55);
	CU_ASSERT_EQUAL(idx[4], 74);
	free(idx);

	/* Requesting more frames than available yields all without duplicates */
	CU_ASSERT_TRUE(rtloader_video_frame_indices(3, 10, &idx, &n));
	CU_ASSERT_EQUAL(n, 3);
	CU_ASSERT_EQUAL(idx[0], 0);
	CU_ASSERT_EQUAL(idx[1], 1);
	CU_ASSERT_EQUAL(idx[2], 2);
	free(idx);

	/* Requesting 1 frame picks middle */
	CU_ASSERT_TRUE(rtloader_video_frame_indices(5, 1, &idx, &n));
	CU_ASSERT_EQUAL(n, 1);
	CU_ASSERT_EQUAL(idx[0], 2);
	free(idx);

	/* PTS interval sampling at 1 fps */
	CU_ASSERT_TRUE(rtloader_video_should_emit_pts(0.0, 1.0, &next_pts, &init));
	CU_ASSERT_FALSE(rtloader_video_should_emit_pts(0.5, 1.0, &next_pts, &init));
	CU_ASSERT_FALSE(rtloader_video_should_emit_pts(0.99, 1.0, &next_pts, &init));
	CU_ASSERT_TRUE(rtloader_video_should_emit_pts(1.0, 1.0, &next_pts, &init));
	CU_ASSERT_FALSE(rtloader_video_should_emit_pts(1.5, 1.0, &next_pts, &init));
	/* Large jump emits once and snaps grid */
	CU_ASSERT_TRUE(rtloader_video_should_emit_pts(10.0, 1.0, &next_pts, &init));
	CU_ASSERT_FALSE(rtloader_video_should_emit_pts(10.5, 1.0, &next_pts, &init));
	CU_ASSERT_TRUE(rtloader_video_should_emit_pts(11.0, 1.0, &next_pts, &init));

	CU_ASSERT_FALSE(rtloader_video_should_emit_pts(0.0, 0.0, &next_pts, &init));
}

static void
test_yuv_to_rgb_and_rotation(void)
{
	/* 2x2 image: YUV420P white (TV range: Y=235, U=128, V=128), black (Y=16), gray (Y=126) */
	uint8_t y420[4] = {235, 16, 126, 235};
	uint8_t u420[1] = {128};
	uint8_t v420[1] = {128};
	uint8_t nv12_uv[2] = {128, 128};
	uint8_t rgb[12];
	uint8_t rot[12];
	int dw = 0;
	int dh = 0;
	char name[64];

	/* YUV420P TV BT.709 */
	CU_ASSERT_TRUE(
	    rtloader_video_yuv_to_rgb(RTLOADER_VIDEO_PIX_YUV420P, 2, 2, y420, 2, u420, 1, v420, 1, 1, 0, rgb));
	CU_ASSERT_EQUAL(rgb[0], 255);
	CU_ASSERT_EQUAL(rgb[1], 255);
	CU_ASSERT_EQUAL(rgb[2], 255);
	CU_ASSERT_EQUAL(rgb[3], 0);
	CU_ASSERT_EQUAL(rgb[4], 0);
	CU_ASSERT_EQUAL(rgb[5], 0);
	CU_ASSERT_TRUE(rgb[6] >= 127 && rgb[6] <= 129);

	/* BT.2020 TV chroma check (distinct from BT.709) */
	{
		uint8_t u_r[1] = {100};
		uint8_t v_r[1] = {200};
		uint8_t y_mid[4] = {128, 128, 128, 128};
		uint8_t rgb709[12];
		uint8_t rgb2020[12];
		CU_ASSERT_TRUE(rtloader_video_yuv_to_rgb(RTLOADER_VIDEO_PIX_YUV420P,
							 2,
							 2,
							 y_mid,
							 2,
							 u_r,
							 1,
							 v_r,
							 1,
							 RTLOADER_VIDEO_MATRIX_BT709,
							 0,
							 rgb709));
		CU_ASSERT_TRUE(rtloader_video_yuv_to_rgb(RTLOADER_VIDEO_PIX_YUV420P,
							 2,
							 2,
							 y_mid,
							 2,
							 u_r,
							 1,
							 v_r,
							 1,
							 RTLOADER_VIDEO_MATRIX_BT2020,
							 0,
							 rgb2020));
		CU_ASSERT_NOT_EQUAL(rgb709[0], rgb2020[0]);
	}

	/* Negative stride (bottom-up RGB24) */
	{
		uint8_t rows[12] = {10, 20, 30, 40, 50, 60, 100, 110, 120, 130, 140, 150};
		CU_ASSERT_TRUE(rtloader_video_yuv_to_rgb(
		    RTLOADER_VIDEO_PIX_RGB24, 2, 2, rows + 6, -6, NULL, 0, NULL, 0, 0, 0, rgb));
		CU_ASSERT_EQUAL(rgb[0], 100);
		CU_ASSERT_EQUAL(rgb[6], 10);
	}

	/* Display-matrix reflection: horizontal flip & vertical flip */
	{
		int32_t hflip_m[9] = {-65536, 0, 0, 0, 65536, 0, 0, 0, 1073741824};
		int32_t vflip_m[9] = {65536, 0, 0, 0, -65536, 0, 0, 0, 1073741824};
		int mrot = 0;
		int mflip = 0;
		CU_ASSERT_TRUE(rtloader_video_transform_from_matrix(hflip_m, &mrot, &mflip));
		CU_ASSERT_EQUAL(mrot, 0);
		CU_ASSERT_EQUAL(mflip, 1);
		CU_ASSERT_TRUE(rtloader_video_transform_from_matrix(vflip_m, &mrot, &mflip));
		CU_ASSERT_EQUAL(mrot, 180);
		CU_ASSERT_EQUAL(mflip, 1);
	}

	/* NV12 TV BT.601 produces matching neutral luma */
	CU_ASSERT_TRUE(
	    rtloader_video_yuv_to_rgb(RTLOADER_VIDEO_PIX_NV12, 2, 2, y420, 2, nv12_uv, 2, NULL, 0, 0, 0, rgb));
	CU_ASSERT_EQUAL(rgb[0], 255);
	CU_ASSERT_EQUAL(rgb[3], 0);

	/* YUVJ420P forces full range (Y=200 neutral -> R=G=B=200) */
	y420[0] = 200;
	CU_ASSERT_TRUE(
	    rtloader_video_yuv_to_rgb(RTLOADER_VIDEO_PIX_YUVJ420P, 2, 2, y420, 2, u420, 1, v420, 1, 0, 0, rgb));
	CU_ASSERT_EQUAL(rgb[0], 200);
	CU_ASSERT_EQUAL(rgb[1], 200);
	CU_ASSERT_EQUAL(rgb[2], 200);

	/* Rotation angle mapping */
	CU_ASSERT_EQUAL(rtloader_video_rotation_from_angle(0.0), 0);
	CU_ASSERT_EQUAL(rtloader_video_rotation_from_angle(-90.0), 90);
	CU_ASSERT_EQUAL(rtloader_video_rotation_from_angle(180.0), 180);
	CU_ASSERT_EQUAL(rtloader_video_rotation_from_angle(-180.0), 180);
	CU_ASSERT_EQUAL(rtloader_video_rotation_from_angle(90.0), 270);

	/* Rotate 2x2 distinct pixels:
	 * [0:R, 1:G]
	 * [2:B, 3:W]
	 */
	rgb[0] = 255;
	rgb[1] = 0;
	rgb[2] = 0;
	rgb[3] = 0;
	rgb[4] = 255;
	rgb[5] = 0;
	rgb[6] = 0;
	rgb[7] = 0;
	rgb[8] = 255;
	rgb[9] = 255;
	rgb[10] = 255;
	rgb[11] = 255;

	/* 90 CW: [B, R; W, G] */
	CU_ASSERT_TRUE(rtloader_video_rotate_rgb(rgb, 2, 2, 90, rot, &dw, &dh));
	CU_ASSERT_EQUAL(dw, 2);
	CU_ASSERT_EQUAL(dh, 2);
	CU_ASSERT_EQUAL(rot[2], 255);  /* (0,0) = B */
	CU_ASSERT_EQUAL(rot[3], 255);  /* (1,0) = R */
	CU_ASSERT_EQUAL(rot[6], 255);  /* (0,1) = W */
	CU_ASSERT_EQUAL(rot[10], 255); /* (1,1) = G */

	/* 180 CW: [W, B; G, R] */
	CU_ASSERT_TRUE(rtloader_video_rotate_rgb(rgb, 2, 2, 180, rot, &dw, &dh));
	CU_ASSERT_EQUAL(rot[0], 255);
	CU_ASSERT_EQUAL(rot[1], 255);
	CU_ASSERT_EQUAL(rot[2], 255); /* (0,0) = W */
	CU_ASSERT_EQUAL(rot[9], 255);
	CU_ASSERT_EQUAL(rot[10], 0); /* (1,1) = R */

	/* 270 CW: [G, W; R, B] */
	CU_ASSERT_TRUE(rtloader_video_rotate_rgb(rgb, 2, 2, 270, rot, &dw, &dh));
	CU_ASSERT_EQUAL(rot[1], 255); /* (0,0) = G */
	CU_ASSERT_EQUAL(rot[3], 255);
	CU_ASSERT_EQUAL(rot[4], 255);
	CU_ASSERT_EQUAL(rot[5], 255); /* (1,0) = W */
	CU_ASSERT_EQUAL(rot[6], 255);
	CU_ASSERT_EQUAL(rot[7], 0);    /* (0,1) = R */
	CU_ASSERT_EQUAL(rot[11], 255); /* (1,1) = B */

	/* Horizontal flip: [G, R; W, B] */
	CU_ASSERT_TRUE(rtloader_video_transform_rgb(rgb, 2, 2, 0, 1, rot, &dw, &dh));
	CU_ASSERT_EQUAL(rot[1], 255);  /* (0,0) = G */
	CU_ASSERT_EQUAL(rot[3], 255);  /* (1,0) = R */
	CU_ASSERT_EQUAL(rot[6], 255);  /* (0,1) = W */
	CU_ASSERT_EQUAL(rot[11], 255); /* (1,1) = B */

	/* Vertical flip (rot=180, flip_h=1): [B, W; R, G] */
	CU_ASSERT_TRUE(rtloader_video_transform_rgb(rgb, 2, 2, 180, 1, rot, &dw, &dh));
	CU_ASSERT_EQUAL(rot[2], 255); /* (0,0) = B */
	CU_ASSERT_EQUAL(rot[3], 255);
	CU_ASSERT_EQUAL(rot[4], 255);
	CU_ASSERT_EQUAL(rot[5], 255); /* (1,0) = W */
	CU_ASSERT_EQUAL(rot[6], 255);
	CU_ASSERT_EQUAL(rot[7], 0);    /* (0,1) = R */
	CU_ASSERT_EQUAL(rot[10], 255); /* (1,1) = G */

	/* Frame name formatting */
	CU_ASSERT_TRUE(rtloader_video_format_frame_name("photo.jpg", 3, name, sizeof(name)));
	CU_ASSERT_STRING_EQUAL(name, "photo.jpg#frame=3");
	CU_ASSERT_FALSE(rtloader_video_format_frame_name("photo.jpg", 0, name, sizeof(name)));
}

void video_suite_setup(void);
void
video_suite_setup(void)
{
	CU_pSuite suite = CU_add_suite("video", NULL, NULL);
	PG_ADD_TEST(suite, test_video_extensions);
	PG_ADD_TEST(suite, test_mp4_box_validation);
	PG_ADD_TEST(suite, test_xmp_offset_parsing);
	PG_ADD_TEST(suite, test_samsung_offset_scan);
	PG_ADD_TEST(suite, test_detect_motion_source_file);
	PG_ADD_TEST(suite, test_frame_sampling_and_pts);
	PG_ADD_TEST(suite, test_yuv_to_rgb_and_rotation);
}
