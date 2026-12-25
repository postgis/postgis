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

#ifndef RTLOADER_VIDEO_H
#define RTLOADER_VIDEO_H

#include <stddef.h>
#include <stdint.h>

#ifndef RTLOADER_VIDEO_PURE_ONLY
#include "gdal.h"
#endif

typedef enum
{
	RTLOADER_VIDEO_PIX_YUV420P = 0,
	RTLOADER_VIDEO_PIX_YUVJ420P = 1,
	RTLOADER_VIDEO_PIX_YUV422P = 2,
	RTLOADER_VIDEO_PIX_NV12 = 3,
	RTLOADER_VIDEO_PIX_RGB24 = 4
} rtloader_video_pixfmt;

typedef enum
{
	RTLOADER_VIDEO_MATRIX_BT601 = 0,
	RTLOADER_VIDEO_MATRIX_BT709 = 1,
	RTLOADER_VIDEO_MATRIX_BT2020 = 2
} rtloader_video_matrix;

typedef struct rtloader_video_options {
	int max_frames; /* 0 = all frames, >= 1 = evenly spaced frames */
	double fps;     /* 0.0 = disabled, > 0.0 = PTS interval sampling */
} rtloader_video_options;

typedef struct rtloader_video_source {
	char path[4096];
	uint64_t offset;
	uint64_t length;
	int is_standalone;
} rtloader_video_source;

#ifndef RTLOADER_VIDEO_PURE_ONLY
/* Callback invoked for each decoded upright 3-band GDT_Byte MEM dataset.
 * frame_index is 1-based among emitted frames.
 * Return 1 to continue, 0 to abort with error. */
typedef int (*rtloader_video_frame_cb)(GDALDatasetH hds_mem, int frame_index, void *userdata);
#endif

/* Pure helpers (always compiled, also used by CUnit tests) */
int rtloader_video_is_video_ext(const char *path);
int rtloader_video_is_jpeg_ext(const char *path);
int rtloader_video_is_heif_ext(const char *path);
int rtloader_video_validate_mp4_box(const uint8_t *buf, size_t buf_len, uint64_t remaining_file_bytes);
int rtloader_video_is_known_box_type(const uint8_t type[4]);
int rtloader_video_parse_xmp_offset(const char *xmp, uint64_t file_size, uint64_t *mp4_offset_out);
int rtloader_video_find_samsung_offset(const uint8_t *data, size_t len, uint64_t *mp4_offset_out);
int rtloader_video_frame_indices(int64_t total_frames, int requested, int64_t **indices_out, size_t *count_out);
int rtloader_video_should_emit_pts(double pts_sec, double fps, double *next_pts_sec, int *initialized);
int rtloader_video_rotation_from_angle(double angle_ccw_deg);
int rtloader_video_transform_from_matrix(const int32_t matrix[9], int *rot_cw_deg, int *flip_h);
int rtloader_video_yuv_to_rgb(int pix_fmt_kind,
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
			      uint8_t *rgb_out);
int rtloader_video_transform_rgb(const uint8_t *src,
				 int src_w,
				 int src_h,
				 int rot_cw_deg,
				 int flip_h,
				 uint8_t *dst,
				 int *dst_w,
				 int *dst_h);
int rtloader_video_rotate_rgb(const uint8_t *src,
			      int src_w,
			      int src_h,
			      int rot_cw_deg,
			      uint8_t *dst,
			      int *dst_w,
			      int *dst_h);
int rtloader_video_format_frame_name(const char *base, int frame_index, char *out, size_t out_sz);
int rtloader_video_detect_motion_source(const char *path, const char *xmp, rtloader_video_source *src_out);

#ifndef RTLOADER_VIDEO_PURE_ONLY
/* Runtime FFmpeg helpers (stubbed cleanly when HAVE_FFMPEG is undefined) */
int rtloader_video_have_ffmpeg(void);
int rtloader_video_can_open(const char *path);
int rtloader_video_process_source(const rtloader_video_source *src,
				  const rtloader_video_options *opts,
				  rtloader_video_frame_cb cb,
				  void *userdata,
				  int *frames_emitted_out);
int rtloader_video_process_standalone(const char *path,
				      const rtloader_video_options *opts,
				      rtloader_video_frame_cb cb,
				      void *userdata,
				      int *frames_emitted_out);
#endif

#endif /* RTLOADER_VIDEO_H */
