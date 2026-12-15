-- TODO: move all ST_AsGML tests here

-- #5384
SELECT '#5384.geom', ST_AsGML('POINT(0 0)'::geometry, 15, 0, '', '1');
SELECT '#5384.geog', ST_AsGML('POINT(0 0)'::geography, 15, 0, '', '1');

-- Reject XML markup delimiters in caller supplied XML names.
SELECT '#xmlnames.gml.good', ST_AsGML(3, 'POINT(0 0)'::geometry, 15, 0, 'p', 'id') LIKE '<p:Point%p:id="id"%';
SELECT '#xmlnames.gml.bad-prefix', ST_AsGML(3, 'POINT(0 0)'::geometry, 15, 0, 'p"><evil x="', 'id');
SELECT '#xmlnames.gml.escaped-id', ST_AsGML(3, 'POINT(0 0)'::geometry, 15, 0, 'p', 'id" x="y') LIKE '%p:id="id&quot; x=&quot;y"%';
SELECT '#xmlnames.geog.bad-prefix', ST_AsGML(3, 'POINT(0 0)'::geography, 15, 0, 'p"><evil x="', 'id');
SELECT '#xmlnames.kml.bad-prefix', ST_AsKML('SRID=4326;POINT(0 0)'::geometry, 15, 'p"><evil x="');
SELECT '#xmlnames.geog.good-id', ST_AsGML(3, 'POINT(0 0)'::geography, 15, 0, 'p', 'id') LIKE '%p:id="id"%';
SELECT '#xmlnames.geog.escaped-id', ST_AsGML(3, 'POINT(0 0)'::geography, 15, 0, 'p', 'id" x="y') LIKE '%p:id="id&quot; x=&quot;y"%';
SELECT '#xmlnames.geog.kml.bad-prefix', ST_AsKML('SRID=4326;POINT(0 0)'::geography, 15, 'p"><evil x="');
SELECT '#xmlnames.x3d.bad-defid', _ST_AsX3D(3, 'POINT(0 0)'::geometry, 15, 0, 'bad"><evil x="');

-- #1990: long EPSG identifiers imply authority order in both GML versions.
WITH cases(label, g, ordinates) AS (VALUES
  ('geographic', 'SRID=4326;POINT(15 50)'::geometry, '50 15'),
  ('projected-en', 'SRID=3857;POINT(15 50)'::geometry, '15 50'),
  ('projected-ne', 'SRID=2393;POINT(15 50)'::geometry, '50 15'),
  ('geographic-z', 'SRID=4979;POINT Z(15 50 100)'::geometry, '50 15 100')
)
SELECT '#1990.' || label || '.gml' || version,
       doc LIKE '%srsName="urn:ogc:def:crs:EPSG::' || ST_SRID(g) || '"%',
       doc LIKE '%>' || replace(ordinates, ' ', separator) || '</gml:' || tag || '>%'
FROM cases CROSS JOIN (VALUES (2, ',', 'coordinates'), (3, ' ', 'pos')) AS v(version, separator, tag)
CROSS JOIN LATERAL (SELECT ST_AsGML(version, g, 15, 1) AS doc) AS output
ORDER BY label, version;

SELECT '#1990.geometry-overload', ST_AsGML('SRID=4326;POINT(15 50)'::geometry, 15, 1);
SELECT '#1990.geography-overload', ST_AsGML('SRID=4269;POINT(15 50)'::geography, 15, 1);
SELECT '#1990.geography-short', ST_AsGML(3, 'SRID=4269;POINT(15 50)'::geography, 15, 0);
SELECT '#1990.manual-precedence', ST_AsGML(3, 'SRID=3857;POINT(15 50)'::geometry, 15, 17);
SELECT '#1990.manual-gml2', ST_AsGML(2, 'SRID=4326;POINT(15 50)'::geometry, 15, 17);
SELECT '#1990.manual-gml3', ST_AsGML(3, 'SRID=4326;POINT(15 50)'::geometry, 15, 17);
SELECT '#1990.short-unchanged', ST_AsGML(3, 'SRID=4326;POINT(15 50)'::geometry, 15, 0);
SELECT '#1990.no-srid', ST_AsGML(3, 'POINT(15 50)'::geometry, 15, 1);

-- Exercise successive lookups with different options and SRIDs at one call site.
BEGIN;
INSERT INTO spatial_ref_sys (srid, auth_name, auth_srid, srtext)
SELECT 910001, 'EPSG', 4326, srtext FROM spatial_ref_sys WHERE srid = 3857;
INSERT INTO spatial_ref_sys (srid, auth_name, auth_srid, srtext) VALUES
  (910002, 'EPSG', 910003, 'GEOGCS["Unregistered EPSG CRS"]'),
  (910004, 'EPSG', 910004, ''),
  (910005, 'CUSTOM', 910005, 'LOCAL_CS["Custom CRS"]'),
  (910006, 'EPSG', 910007, 'LOCAL_CS["Alias"]'),
  (910007, 'CUSTOM', 910007, 'LOCAL_CS["Not EPSG"]'),
  (910008, NULL, NULL, 'LOCAL_CS["No authority"]');
CREATE TEMP TABLE spatial_ref_sys (srid integer);

SELECT '#1990.cache.' || id,
       doc LIKE '%srsName="' || label || '"%',
       doc LIKE '%>' || ordinates || '</gml:' || tag || '>%'
FROM (VALUES
  (1, 3, 910001, 0, 'EPSG:4326', '15 50', 'pos'),
  (2, 2, 910001, 1, 'urn:ogc:def:crs:EPSG::4326', '50,15', 'coordinates'),
  (3, 3, 3857, 1, 'urn:ogc:def:crs:EPSG::3857', '15 50', 'pos'),
  (4, 3, 910001, 1, 'urn:ogc:def:crs:EPSG::4326', '50 15', 'pos'),
  (5, 2, 910001, 0, 'EPSG:4326', '15,50', 'coordinates'),
  (6, 3, 910005, 1, 'urn:ogc:def:crs:CUSTOM::910005', '15 50', 'pos'),
  (7, 3, 910002, 1, 'urn:ogc:def:crs:EPSG::910003', '15 50', 'pos'),
  (8, 3, 910004, 1, 'urn:ogc:def:crs:EPSG::910004', '15 50', 'pos'),
  (9, 3, 910006, 1, 'urn:ogc:def:crs:EPSG::910007', '15 50', 'pos')
) AS config(id, version, srid, options, label, ordinates, tag)
CROSS JOIN LATERAL (SELECT ST_AsGML(version, ST_SetSRID(ST_MakePoint(15, 50), srid), 15, options) AS doc) AS output
ORDER BY id;
-- A geometry without a CRS label is still written in X/Y order.
SELECT '#1990.no-entry', ST_AsGML(3, 'SRID=910003;POINT(15 50)'::geometry, 15, 1);
SELECT '#1990.null-authority', ST_AsGML(3, 'SRID=910008;POINT(15 50)'::geometry, 15, 1);
ROLLBACK;

SELECT '#1990.geography.gml' || version,
       ST_AsEWKT(ST_GeomFromGML(ST_AsGML(version, g, 15, 1))) = ST_AsEWKT(g::geometry)
FROM generate_series(2, 3) AS version
CROSS JOIN (VALUES ('SRID=4269;POINT(15 50)'::geography)) AS input(g);

SELECT '#1990.extent.gml' || version,
       ST_AsGML(version, 'SRID=4326;LINESTRING Z(15 50 3,20 45 7)'::geometry, 15, 33)
FROM generate_series(2, 3) AS version;

-- The same point uses opposite coordinate orders in these two projected CRSs.
-- Use lower-case axis keywords and a space before the bracket for EPSG:3857.
BEGIN;
UPDATE spatial_ref_sys SET srtext = $wkt$PROJCRS["ETRS89-extended / LAEA Europe",
    BASEGEODCRS["ETRS89",
        DATUM["European Terrestrial Reference System 1989",
            ELLIPSOID["GRS 1980",6378137,298.257222101]],
        UNIT["degree",0.0174532925199433]],
    CONVERSION["Europe Equal Area 2001",
        METHOD["Lambert Azimuthal Equal Area"],
        PARAMETER["Latitude of natural origin",52],
        PARAMETER["Longitude of natural origin",10],
        PARAMETER["False easting",4321000],
        PARAMETER["False northing",3210000]],
    CS[Cartesian,2],
        AXIS["northing (Y)",north],
        AXIS["easting (X)",east],
        UNIT["metre",1]]$wkt$ WHERE srid = 3035;
UPDATE spatial_ref_sys SET srtext = $wkt$PROJCRS["WGS 84 / Pseudo-Mercator",
    BASEGEODCRS["WGS 84",
        DATUM["World Geodetic System 1984",
            ELLIPSOID["WGS 84",6378137,298.257223563]],
        UNIT["degree",0.0174532925199433]],
    CONVERSION["Popular Visualisation Pseudo-Mercator",
        METHOD["Popular Visualisation Pseudo Mercator"],
        PARAMETER["Latitude of natural origin",0],
        PARAMETER["Longitude of natural origin",0],
        PARAMETER["False easting",0],
        PARAMETER["False northing",0]],
    CS[Cartesian,2],
        axis ["easting (X)",east],
        axis ["northing (Y)",north],
        UNIT["metre",1]]$wkt$ WHERE srid = 3857;
SELECT '#1990.wkt2-ne-gml3', ST_AsGML(3, 'SRID=3035;POINT(10 20)'::geometry, 15, 1);
SELECT '#1990.wkt2-ne-gml2', ST_AsGML(2, 'SRID=3035;POINT(10 20)'::geometry, 15, 1);
SELECT '#1990.wkt2-ne-read', ST_AsText(ST_GeomFromGML('<gml:Point xmlns:gml="http://www.opengis.net/gml" srsName="urn:ogc:def:crs:EPSG::3035"><gml:pos>20 10</gml:pos></gml:Point>'));
SELECT '#1990.wkt2-en-control', ST_AsGML(3, 'SRID=3857;POINT(10 20)'::geometry, 15, 1);
SELECT '#1990.wkt2-short', ST_AsGML(3, 'SRID=3035;POINT(10 20)'::geometry, 15, 0);
ROLLBACK;

-- WKT1 has no explicit axis order. A quoted CRS name must not change it.
BEGIN;
UPDATE spatial_ref_sys SET srtext =
 'GEOGCS["WGS 84",DATUM["WGS_1984",SPHEROID["WGS 84",6378137,298.257223563]],PRIMEM["Greenwich",0],UNIT["degree",0.0174532925199433]]'
WHERE srid = 4326;
SELECT '#1990.no-axis', ST_AsGML(3, 'SRID=4326;POINT(15 50)'::geometry, 15, 1);
UPDATE spatial_ref_sys SET srtext = replace(srtext, 'GEOGCS["WGS 84"', 'GEOGCS["AXIS[WGS 84]"')
WHERE srid = 4326;
SELECT '#1990.quoted-axis', ST_AsGML(3, 'SRID=4326;POINT(15 50)'::geometry, 15, 1);
ROLLBACK;

-- UPS North has both axes pointing south along different meridians.
-- WKT2 explicitly supplies the N/E abbreviations. PROJ versions infer
-- different abbreviations from the WKT1 Northing and Easting axis names.
-- Keep the easting-first axis keywords lowercase to catch the legacy fallback.
BEGIN;
UPDATE spatial_ref_sys AS s
SET srtext = format($wkt$PROJCRS["WGS 84 / UPS North",
    BASEGEODCRS["WGS 84",
        DATUM["World Geodetic System 1984",
            ELLIPSOID["WGS 84",6378137,298.257223563,LENGTHUNIT["metre",1]]],
        PRIMEM["Greenwich",0,ANGLEUNIT["degree",0.0174532925199433]]],
    CONVERSION["Universal Polar Stereographic North",
        METHOD["Polar Stereographic (variant A)"],
        PARAMETER["Latitude of natural origin",90,ANGLEUNIT["degree",0.0174532925199433]],
        PARAMETER["Longitude of natural origin",0,ANGLEUNIT["degree",0.0174532925199433]],
        PARAMETER["Scale factor at natural origin",0.994,SCALEUNIT["unity",1]],
        PARAMETER["False easting",2000000,LENGTHUNIT["metre",1]],
        PARAMETER["False northing",2000000,LENGTHUNIT["metre",1]]],
    CS[Cartesian,2],
        %1$s["%2$s",south,MERIDIAN[%3$s,ANGLEUNIT["degree",0.0174532925199433]],
            ORDER[1],LENGTHUNIT["metre",1]],
        %1$s["%4$s",south,MERIDIAN[%5$s,ANGLEUNIT["degree",0.0174532925199433]],
            ORDER[2],LENGTHUNIT["metre",1]],
    ID["EPSG",%6$s]]$wkt$, axis_keyword, first_axis, first_meridian, second_axis, second_meridian, s.srid)
FROM (VALUES
    (32661, 'AXIS', 'northing (N)', 180, 'easting (E)', 90),
    ( 5041, 'axis', 'easting (E)', 90, 'northing (N)', 180)
) AS ups(srid, axis_keyword, first_axis, first_meridian, second_axis, second_meridian)
WHERE s.srid = ups.srid;
SELECT '#1990.ups-northing-first', ST_AsGML(3, 'SRID=32661;POINT(2050000 2100000)'::geometry, 15, 1);
SELECT '#1990.ups-easting-first', ST_AsGML(3, 'SRID=5041;POINT(2050000 2100000)'::geometry, 15, 1);
SELECT '#1990.ups-read', ST_AsEWKT(ST_GeomFromGML('<gml:Point xmlns:gml="http://www.opengis.net/gml" srsName="urn:ogc:def:crs:EPSG::32661"><gml:pos>2100000 2050000</gml:pos></gml:Point>'));
ROLLBACK;

-- Geocentric X/Y/Z order is independent of WKT keyword case.
BEGIN;
SELECT '#1990.geocentric', ST_AsGML(3, 'SRID=4978;POINT Z(10 20 30)'::geometry, 15, 1);
UPDATE spatial_ref_sys SET srtext = lower(srtext) WHERE srid = 4978;
SELECT '#1990.geocentric-lower', ST_AsGML(3, 'SRID=4978;POINT Z(10 20 30)'::geometry, 15, 1);
SELECT '#1990.geocentric-read', ST_AsEWKT(ST_GeomFromGML('<gml:Point xmlns:gml="http://www.opengis.net/gml" srsName="urn:ogc:def:crs:EPSG::4978"><gml:pos srsDimension="3">10 20 30</gml:pos></gml:Point>'));
ROLLBACK;

-- Swap both segments once, preserving the junction and Z values.
SELECT '#1990.compound',
       gml LIKE '%<gml:LineStringSegment><gml:posList>50 15 1 52 16 2</gml:posList></gml:LineStringSegment>%',
       gml LIKE '%<gml:ArcString><gml:posList>52 16 2 53 17 3 52 18 4</gml:posList></gml:ArcString>%'
FROM ST_AsGML(3, 'SRID=4326;COMPOUNDCURVE Z((15 50 1,16 52 2),CIRCULARSTRING(16 52 2,17 53 3,18 52 4))'::geometry,
              15, 1 | 2) AS gml;
