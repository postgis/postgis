-- SFCGAL 2.0.0
SELECT 'CG_Rotate', ST_AsText(ST_ReducePrecision(CG_Rotate('LINESTRING (1 0, 0 1)', pi()/2), 0.1));
SELECT 'CG_2DRotate', ST_AsText(CG_2DRotate('POINT(1 0)', pi()/2, 1, 1), 0);
SELECT 'CG_3DRotate', ST_AsText(ST_ReducePrecision(CG_3DRotate('POINT(1 0 0)', pi()/2, 0, 0, 1), 0.1));
SELECT 'CG_RotateX', ST_AsText(ST_ReducePrecision(CG_RotateX('POINT(0 1 0)', pi()/2), 0.1));
SELECT 'CG_RotateY', ST_AsText(ST_ReducePrecision(CG_RotateY('POINT(1 0 0)', pi()/2), 0.1));
SELECT 'CG_RotateZ', ST_AsText(ST_ReducePrecision(CG_RotateZ('POINT(1 0 0)', pi()/2), 0.1));
SELECT 'CG_Scale', ST_AsText(CG_Scale('LINESTRING(1 1, 2 2)', 2), 0);
SELECT 'CG_3DScale', ST_AsText(CG_3DScale('POINT(1 1 1)', 2, 3, 4), 0);
SELECT 'CG_3DScaleAroundCenter', ST_AsText(ST_ReducePrecision(CG_3DScaleAroundCenter('POINT(2 2 2)', 0.5, 0.5, 0.5, 1, 1, 1), 0.1));
SELECT 'CG_Translate', ST_AsText(CG_Translate('LINESTRING(1 1, 2 2)', 1, -1), 0);
SELECT 'CG_3DTranslate', ST_AsText(CG_3DTranslate('POINT(1 1 1)', 1, -1, 2), 0);
SELECT 'CG_StraightSkeletonPartition', ST_AsText(ST_Collect(dmp.geom), 2) FROM ST_Dump(CG_StraightSkeletonPartition('POLYGON((0 0, 4 0, 2 2, 0 0))', true)) as dmp;
SELECT 'CG_3DBuffer', ST_GeometryType(CG_3DBuffer('POINT(0 0 0)', 1, 8, 0));
SELECT 'CG_Rotate', ST_AsText(ST_ReducePrecision(CG_Rotate('LINESTRING  EMPTY', pi()/2), 0.1));
SELECT 'CG_2DRotate', ST_AsText(CG_2DRotate('POINT EMPTY', pi()/2, 1, 1), 0);
SELECT 'CG_3DRotate', ST_AsText(ST_ReducePrecision(CG_3DRotate('POINT EMPTY', pi()/2, 0, 0, 1), 0.1));
SELECT 'CG_RotateX', ST_AsText(ST_ReducePrecision(CG_RotateX('POINT EMPTY', pi()/2), 0.1));
SELECT 'CG_RotateY', ST_AsText(ST_ReducePrecision(CG_RotateY('POINT EMPTY', pi()/2), 0.1));
SELECT 'CG_RotateZ', ST_AsText(ST_ReducePrecision(CG_RotateZ('POINT EMPTY', pi()/2), 0.1));
SELECT 'CG_Scale', ST_AsText(CG_Scale('LINESTRING EMPTY', 2), 0);
SELECT 'CG_3DScale', ST_AsText(CG_3DScale('POINT EMPTY', 2, 3, 4), 0);
SELECT 'CG_3DScaleAroundCenter', ST_AsText(ST_ReducePrecision(CG_3DScaleAroundCenter('POINT EMPTY', 0.5, 0.5, 0.5, 1, 1, 1), 0.1));
SELECT 'CG_Translate', ST_AsText(CG_Translate('LINESTRING EMPTY', 1, -1), 0);
SELECT 'CG_3DTranslate', ST_AsText(CG_3DTranslate('POINT EMPTY', 1, -1, 2), 0);
SELECT 'CG_StraightSkeletonPartition', replace(ST_AsText(CG_StraightSkeletonPartition('POLYGON EMPTY', true), 2), 'MULTIPOLYGON', 'POLYHEDRALSURFACE');
SELECT 'CG_3DBuffer', ST_AsText(CG_3DBuffer('POINT EMPTY', 1, 8, 0), 2);

CREATE TEMP TABLE sfcgal_toasted (g2d geometry, g3d geometry);
ALTER TABLE sfcgal_toasted ALTER COLUMN g2d SET STORAGE EXTERNAL;
ALTER TABLE sfcgal_toasted ALTER COLUMN g3d SET STORAGE EXTERNAL;
INSERT INTO sfcgal_toasted
SELECT
  ST_SetSRID(ST_MakeLine(ST_MakePoint(i, i * 0.5) ORDER BY i), 4326),
  ST_SetSRID(ST_MakeLine(ST_MakePoint(i, i * 0.5, i * 0.25) ORDER BY i), 3857)
FROM generate_series(1, 300) i;

SELECT 'CG_Translate toasted',
  ST_SRID(t2), ST_NPoints(t2), ST_NDims(t2),
  ST_AsEWKT(ST_StartPoint(t2)), ST_AsEWKT(ST_EndPoint(t2)),
  ST_SRID(t3), ST_NPoints(t3), ST_NDims(t3),
  ST_AsEWKT(ST_StartPoint(t3)), ST_AsEWKT(ST_EndPoint(t3))
FROM (
  SELECT CG_Translate(g2d, 10, -5) AS t2,
         CG_3DTranslate(g3d, 10, -5, 2) AS t3
  FROM sfcgal_toasted
) q;

DROP TABLE sfcgal_toasted;
