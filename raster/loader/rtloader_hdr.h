/**********************************************************************
 *
 * PostGIS Raster loader - Ultra HDR / ISO 21496-1 gain-map decoder
 * Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
 *
 * This is free software; you can redistribute and/or modify it under
 * the terms of the GNU General Public Licence. See the COPYING file.
 *
 **********************************************************************/

#ifndef RTLOADER_HDR_H
#define RTLOADER_HDR_H

#include <stddef.h>
#include <stdint.h>

#include "gdal.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	RT_HDR_NONE = 0,
	RT_HDR_32BF = 1,
	RT_HDR_16BUI = 2
} rt_hdr_mode;

typedef struct {
	int has_gainmap;
	int is_iso_21496;
	int is_apple_hdr;
	int is_multichannel;
	int base_rendition_is_hdr;
	int use_base_color_space;
	double apple_headroom;
	double gain_map_min[3];
	double gain_map_max[3];
	double gamma[3];
	double offset_sdr[3];
	double offset_hdr[3];
	double hdr_capacity_min;
	double hdr_capacity_max;
} rt_hdr_metadata;

typedef struct {
	size_t primary_len;
	size_t gainmap_offset;
	size_t gainmap_length;
	int has_container_length;
	size_t container_gm_len;
	size_t primary_padding;
	size_t preceding_bytes;
	int has_trailing_items;
	size_t trailing_bytes;
	int found_gainmap;
	int has_metadata;
	int has_icc;
	int is_display_p3;
	rt_hdr_metadata meta;
} rt_hdr_probe;

void rtloader_hdr_metadata_init(rt_hdr_metadata *meta);

int rtloader_hdr_parse_xmp_hdrgm(const char *xml, size_t len, rt_hdr_metadata *meta);

int rtloader_hdr_parse_xmp_apple_hdrgm(const char *xml, size_t len, rt_hdr_metadata *meta, int *has_headroom);

int rtloader_hdr_parse_apple_makernote_exif(const unsigned char *exif_tiff,
					    size_t tiff_len,
					    double *maker33_out,
					    double *maker48_out);

double rtloader_hdr_apple_headroom_from_makernote(double maker33, double maker48);

int rtloader_hdr_parse_xmp_container(const char *xml,
				     size_t len,
				     size_t *primary_padding,
				     size_t *preceding_bytes,
				     size_t *gm_length,
				     size_t *trailing_bytes,
				     int *has_trailing);

int rtloader_hdr_parse_iso21496(const unsigned char *data, size_t len, rt_hdr_metadata *meta);

int rtloader_hdr_probe_buffer(const unsigned char *buf, size_t len, rt_hdr_probe *probe);

int rtloader_hdr_icc_is_display_p3(const unsigned char *icc, size_t icc_len);

void rtloader_hdr_display_p3_to_srgb(double r, double g, double b,
				     double *out_r, double *out_g, double *out_b);

int rtloader_hdr_file_has_hdr(const char *path);

int rtloader_hdr_rotate_plane_u8(const unsigned char *src,
				 uint32_t sw,
				 uint32_t sh,
				 int angle_ccw,
				 unsigned char **dst_out,
				 uint32_t *dw_out,
				 uint32_t *dh_out);

double rtloader_hdr_srgb_to_linear(double c);
double rtloader_hdr_linear_to_srgb(double c);
double rtloader_hdr_rec709_to_linear(double v);

int rtloader_hdr_reconstruct(const unsigned char *const *sdr_planes,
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
			     void *out_buf);

int rtloader_hdr_reconstruct_ex(const unsigned char *const *sdr_planes,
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
				void *out_buf);

int rtloader_hdr_reconstruct_opts(const unsigned char *const *sdr_planes,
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
				  void *out_buf);

int rtloader_hdr_reconstruct_f32(const float *const *sdr_f32,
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
				 void *out_buf);

GDALDatasetH rtloader_hdr_open(const char *path, rt_hdr_mode mode, int dequantize);

GDALDatasetH rtloader_hdr_open_opts(const char *path, rt_hdr_mode mode, int dequantize, int p3_to_srgb);

GDALDatasetH
rtloader_hdr_open_ex(const char *path, rt_hdr_mode mode, int dequantize, int p3_to_srgb, int use_jpeg_pocs);

#ifdef __cplusplus
}
#endif

#endif /* RTLOADER_HDR_H */
