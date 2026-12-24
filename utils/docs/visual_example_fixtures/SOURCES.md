# Visual Example Raster Fixtures

Shared public-domain / CC0 GeoTIFF fixtures for manual visual examples (total: 8,343.9 KiB / 8.15 MiB across the ten GeoTIFF rasters).

| File | Dimensions | Bands & Type | Units & Compression | Size (KiB) | SRID | Source & Provenance | License |
|---|---:|---|---|---:|---:|---|---|
| `batumi_gebco.tif` | 1500×1000 | 1× `Int16` (`NoData=-32768`) | Elevation (m), `DEFLATE PREDICTOR=2` | 1368.2 | `EPSG:32637` | Copernicus DEM GLO-30 (30 m COG land) merged with GEBCO 2023 bathymetry (Batumi & eastern Black Sea) | Public Domain / Copernicus License |
| `maui_topobathy.tif` | 1500×1000 | 1× `Int16` (`NoData=-32768`) | Elevation (m), `DEFLATE PREDICTOR=2` | 961.3 | `EPSG:32604` | NOAA NCEI CUDEM 1/9 and 1/3 arc-second bathymetric-topographic DEM merged with GEBCO 2023 offshore bathymetry (Maui Nui) | Public Domain |
| `keda_drone_ortho.tif` | 1334×1003 | 4× `Byte` RGBA | 8-bit sRGB + binary alpha drone orthophoto, `WEBP Q=80` | 277.6 | `EPSG:32637` | Keda vineyard drone orthophoto by Darafei Praliaskouski | CC0 / Public Domain |
| `keda_drone_dsm.tif` | 1334×1003 | 1× `Int16` (`NoData=-32768`) | Elevation (m), 6.0 m/px aligned 1:1 with `keda_drone_ortho.tif` (71–1012 m, includes 167-pixel interior NODATA hole), `DEFLATE PREDICTOR=2` | 394.4 | `EPSG:32637` | Calibrated Keda vineyard UAV DSM by Darafei Praliaskouski | CC0 / Public Domain |
| `batumi_sentinel2_rgb.tif` | 2250×1500 | 3× `Byte` RGB (`NoData=0`) | 8-bit sRGB satellite imagery, `WEBP` lossless (`TILED=YES`) | 2652.2 | `EPSG:32637` | Copernicus Sentinel-2 L2A TCI (`2024-10-28`, S2A 37TFF/TFG/TGF/TGG, 38TKL/TKM) over Batumi & Adjara | Public Domain / Copernicus License |
| `keda_srtm_dem.tif` | 433×325 | 1× `Int16` (`NoData=-32768`) | Elevation (m), 30 m/px over 13.0×9.75 km Adjara mountain gorge ridges (61–1689 m), `DEFLATE PREDICTOR=2` | 118.1 | `EPSG:32637` | SRTM 1-arc-second DEM of Keda Gorge reprojected to `EPSG:32637` | Public Domain (NASA SRTM) |
| `urban_dsm.tif` | 1500×1000 | 1× `Int16` (`NoData=-32768`) | Height above ground (m), 24 cm/px aligned 1:1 with `urban_ortho.tif`, `DEFLATE PREDICTOR=2` | 220.8 | `EPSG:32635` | 24 cm DSM (resampled from 6.5 cm Pix4D UAV survey) of Minsk (Komarovka) contributed by Darafei Praliaskouski | CC0 / Public Domain |
| `urban_ortho.tif` | 1500×1000 | 3× `Byte` RGB | 8-bit sRGB orthoimagery, 24 cm/px, `YCbCr JPEG Q=75` | 279.4 | `EPSG:32635` | 24 cm RGB orthophoto (resampled from 6.5 cm Pix4D UAV survey) of Minsk (Komarovka) contributed by Darafei Praliaskouski | CC0 / Public Domain |
| `batumi_window_photo.tif` | 1125×1500 | 3× `Byte` RGB | Oblique airplane-window photo (Samsung SM-N975F, `2023-10-31 09:36:55`), `WEBP` lossless | 1680.4 | — | Tbilisi–Batumi descent airplane photo by Darafei Praliaskouski | CC0 / Public Domain |
| `batumi_coast_s2.tif` | 1600×2700 | 3× `Byte` RGB | 10 m/px native sRGB satellite imagery, `WEBP Q=90` (`TILED=YES`) | 693.5 | `EPSG:32637` | Copernicus Sentinel-2 L2A TCI (`2024-10-28`, S2A 37TGG) over Batumi coast | Public Domain / Copernicus License |
