-- WKT2 definitions for custom CRS are not limited to 2048 characters.
INSERT INTO spatial_ref_sys (srid, srtext) VALUES
(998998, 'GEOGCRS["WGS 84",DATUM["World Geodetic System 1984",ELLIPSOID["WGS 84",6378137,298.257223563,LENGTHUNIT["metre",1]]],PRIMEM["Greenwich",0,ANGLEUNIT["degree",0.0174532925199433]],CS[ellipsoidal,2],AXIS["geodetic latitude (Lat)",north,ORDER[1],ANGLEUNIT["degree",0.0174532925199433]],AXIS["geodetic longitude (Lon)",east,ORDER[2],ANGLEUNIT["degree",0.0174532925199433]],ID["POSTGIS",998998],REMARK["' || repeat('x', 2049) || '"]]');
SELECT 'WKT2 storage', length(srtext) > 2048, pg_typeof(srtext) FROM spatial_ref_sys WHERE srid = 998998;
SELECT 'WKT2 transform', ST_SRID(ST_Transform(ST_SetSRID(ST_Point(-3, 40), 998998), 3857));
DELETE FROM spatial_ref_sys WHERE srid = 998998;
