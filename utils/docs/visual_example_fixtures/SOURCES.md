# Visual Example Raster Fixtures

Shared public-domain / CC0 GeoTIFF fixtures for manual visual examples (total: 790.1 KiB across the three GeoTIFF rasters).

| File | Dimensions | Bands & Type | Units & Compression | Size (KiB) | SRID | Source & Provenance | License |
|---|---:|---|---|---:|---:|---|---|
| `keda_drone_ortho.tif` | 1334×1003 | 4× `Byte` RGBA | 8-bit sRGB + binary alpha drone orthophoto, `WEBP Q=80` | 277.6 | `EPSG:32637` | Keda vineyard drone orthophoto by Darafei Praliaskouski | CC0 / Public Domain |
| `keda_drone_dsm.tif` | 1334×1003 | 1× `Int16` (`NoData=-32768`) | Elevation (m), 6.0 m/px aligned 1:1 with `keda_drone_ortho.tif` (71–1012 m, includes 167-pixel interior NODATA hole), `DEFLATE PREDICTOR=2` | 394.4 | `EPSG:32637` | Calibrated Keda vineyard UAV DSM by Darafei Praliaskouski | CC0 / Public Domain |
| `keda_srtm_dem.tif` | 433×325 | 1× `Int16` (`NoData=-32768`) | Elevation (m), 30 m/px over 13.0×9.75 km Adjara mountain gorge ridges (61–1689 m), `DEFLATE PREDICTOR=2` | 118.1 | `EPSG:32637` | SRTM 1-arc-second DEM of Keda Gorge reprojected to `EPSG:32637` | Public Domain (NASA SRTM) |
