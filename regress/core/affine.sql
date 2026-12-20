-- Tests for affine transformations
-- Repeat all tests with the new function names.
-- ST_Translate
select 'ST_Translate', ST_asewkt(ST_Translate('POINT(0 0)'::geometry, 5, 12));
select 'ST_Translate', ST_asewkt(ST_Translate('POINT(0 0 0)'::geometry, -3, -7, 3));
select 'ST_TranslateM', ST_asewkt(ST_Translate(ST_GeomFromEWKT('POINTM(0 0 11)'), 5, 12));
select 'ST_TranslateZM', ST_asewkt(ST_Translate(ST_GeomFromEWKT('POINT(0 0 7 11)'), 5, 12, 3));

-- ST_Scale
select 'ST_Scale', ST_asewkt(ST_Scale('POINT(1 1)'::geometry, 5, 5));
select 'ST_Scale', ST_asewkt(ST_Scale('POINT(1 1)'::geometry, 3, 2));
select 'ST_Scale', ST_asewkt(ST_Scale('POINT(10 20 -5)'::geometry, 4, 2, -8));
SELECT 'ST_ScaleBOX', p && ST_Scale(p,ST_MakePoint(-10,1)) FROM (
  select 'POINT(1 1)'::geometry p ) foo;
select 'ST_ScaleM1', ST_asewkt(ST_Scale('POINT(10 20 -5 3)'::geometry, ST_MakePoint(4, 2, -8)));
select 'ST_ScaleM2', ST_asewkt(ST_Scale('POINT(-2 -1 3 2)'::geometry, ST_MakePointM(-2, 3, 4)));
select 'ST_ScaleM3', ST_asewkt(ST_Scale('POINT(10 20 -5 3)'::geometry, ST_MakePoint(-3, 2, -1, 3)));
select 'ST_ScaleOrigin', st_astext(st_scale('LINESTRING(1 1, 2 2)'::geometry, 'POINT(2 2)'::geometry, 'POINT(1 1)'::geometry));

-- ST_Rotate
select 'ST_Rotate', ST_asewkt(ST_SnapToGrid(ST_Rotate('POINT(1 1)'::geometry, pi()/2, 10.0, 20.0), 0.1));
select 'ST_Rotate', ST_asewkt(ST_SnapToGrid(ST_Rotate('POINT(1 1)'::geometry, -pi()/2, -1.0, 2.0), 0.1));
select 'ST_Rotate', ST_asewkt(ST_SnapToGrid(ST_Rotate('POINT(1 1)'::geometry, pi()/2, 'POINT(10 10)'::geometry), 0.1));
select 'ST_Rotate', ST_asewkt(ST_SnapToGrid(ST_Rotate('POINT(1 1)'::geometry, pi()/2, ST_Centroid('LINESTRING(0 0, 1 0)'::geometry)), 0.1));

-- ST_RotateZ
select 'ST_RotateZ', ST_asewkt(ST_SnapToGrid(ST_RotateZ('POINT(1 1)'::geometry, pi()), 0.1));
select 'ST_RotateZ', ST_asewkt(ST_SnapToGrid(ST_RotateZ('POINT(1 1)'::geometry, pi()/2), 0.1));
select 'ST_RotateZ', ST_asewkt(ST_SnapToGrid(ST_RotateZ('POINT(1 1)'::geometry, pi()+pi()/2), 0.1));
select 'ST_RotateZ', ST_asewkt(ST_SnapToGrid(ST_RotateZ('POINT(1 1)'::geometry, 2*pi()), 0.1));

-- ST_RotateY
select 'ST_RotateY', ST_asewkt(ST_SnapToGrid(ST_RotateY('POINT(1 1 1)'::geometry, pi()), 0.1));
select 'ST_RotateY', ST_asewkt(ST_SnapToGrid(ST_RotateY('POINT(1 1 1)'::geometry, pi()/2), 0.1));
select 'ST_RotateY', ST_asewkt(ST_SnapToGrid(ST_RotateY('POINT(1 1 1)'::geometry, pi()+pi()/2), 0.1));
select 'ST_RotateY', ST_asewkt(ST_SnapToGrid(ST_RotateY('POINT(1 1 1)'::geometry, 2*pi()), 0.1));
select 'ST_RotateYOrigin', ST_asewkt(ST_SnapToGrid(ST_RotateY('POINT(1 2 3)'::geometry, pi()/2, 'POINT(1 1 1)'::geometry), 0.1));
select 'ST_RotateYOrigin2D', ST_asewkt(ST_SnapToGrid(ST_RotateY('POINT(1 1)'::geometry, pi()/2, 'POINT(1 1 1)'::geometry), 0.1));
select 'ST_RotateYOrigin2DPoint', ST_asewkt(ST_SnapToGrid(ST_RotateY('POINT(2 1 2)'::geometry, pi()/2, 'POINT(1 1)'::geometry), 0.1));
select 'ST_RotateYOriginCos', ST_asewkt(ST_SnapToGrid(ST_RotateY('POINT(3 2 1)'::geometry, pi()/3, 'POINT(1 1 1)'::geometry), 'POINT(0 0 0)'::geometry, 0.01, 0.01, 0.01, 0.01));

-- ST_RotateX
select 'ST_RotateX', ST_asewkt(ST_SnapToGrid(ST_RotateX('POINT(1 1 1)'::geometry, pi()), 0.1));
select 'ST_RotateX', ST_asewkt(ST_SnapToGrid(ST_RotateX('POINT(1 1 1)'::geometry, pi()/2), 0.1));
select 'ST_RotateX', ST_asewkt(ST_SnapToGrid(ST_RotateX('POINT(1 1 1)'::geometry, pi()+pi()/2), 0.1));
select 'ST_RotateX', ST_asewkt(ST_SnapToGrid(ST_RotateX('POINT(1 1 1)'::geometry, 2*pi()), 0.1));
select 'ST_RotateXOrigin', ST_asewkt(ST_SnapToGrid(ST_RotateX('POINT(1 2 3)'::geometry, pi()/2, 'POINT(1 1 1)'::geometry), 0.1));
select 'ST_RotateXOrigin2D', ST_asewkt(ST_SnapToGrid(ST_RotateX('POINT(1 1)'::geometry, pi()/2, 'POINT(1 1 1)'::geometry), 0.1));
select 'ST_RotateXOrigin2DPoint', ST_asewkt(ST_SnapToGrid(ST_RotateX('POINT(1 2 2)'::geometry, pi()/2, 'POINT(1 1)'::geometry), 0.1));
select 'ST_RotateXOriginCos', ST_asewkt(ST_SnapToGrid(ST_RotateX('POINT(1 3 1)'::geometry, pi()/3, 'POINT(1 1 1)'::geometry), 'POINT(0 0 0)'::geometry, 0.01, 0.01, 0.01, 0.01));

-- ST_RotateXYZ
select 'ST_RotateXYZ', ST_asewkt(ST_SnapToGrid(ST_RotateXYZ('POINT(1 0 0)'::geometry, 0, pi()/2, pi()/2), 0.1));
select 'ST_RotateXYZ2D', ST_asewkt(ST_SnapToGrid(ST_RotateXYZ('POINT(0 1)'::geometry, pi()/2, pi()/2, 0), 0.1));
select 'ST_RotateXYZOrigin', ST_asewkt(ST_SnapToGrid(ST_RotateXYZ('POINT(1 2 3)'::geometry, pi()/2, 0, 0, 'POINT(1 1 1)'::geometry), 0.1));
select 'ST_RotateXYZOrigin2D', ST_asewkt(ST_SnapToGrid(ST_RotateXYZ('POINT(1 1)'::geometry, pi()/2, 0, 0, 'POINT(1 1 1)'::geometry), 0.1));
select 'ST_RotateXYZOrigin2DPoint', ST_asewkt(ST_SnapToGrid(ST_RotateXYZ('POINT(2 2 2)'::geometry, pi()/2, 0, 0, 'POINT(1 1)'::geometry), 0.1));
select 'ST_RotateXYZOriginAllAxes', ST_asewkt(ST_SnapToGrid(ST_RotateXYZ('POINT(2 4 5)'::geometry, pi()/2, pi()/3, pi()/4, 'POINT(1 2 3)'::geometry), 'POINT(0 0 0)'::geometry, 0.01, 0.01, 0.01, 0.01));
select 'ST_RotateXYZZeroOrigin', ST_RotateXYZ('POINT(0 1)', pi()/2, pi()/2, 0) =
	ST_RotateXYZ('POINT(0 1)', pi()/2, pi()/2, 0, 'POINT(0 0 0)');
select 'ST_RotateXYZM', ST_AsEWKT(ST_SnapToGrid(
	ST_RotateXYZ('SRID=4326;POINT M(0 1 7)', pi()/2, pi()/2, 0, 'SRID=3857;POINT(0 0)'), 0.1));
select 'ST_RotateEmptyOrigin',
	ST_RotateX('POINT(0 0)', 0, 'POINT EMPTY') IS NULL,
	ST_RotateY('POINT(0 0)', 0, 'POINT EMPTY') IS NULL,
	ST_RotateXYZ('POINT(0 0)', 0, 0, 0, 'POINT EMPTY') IS NULL;
BEGIN;
SET search_path TO pg_catalog;
select 'ST_RotateXYZSchemaOrigin', :schema ST_asewkt(:schema ST_RotateXYZ('POINT(1 0)':: :schema geometry, 0, 0, 0));
select 'ST_RotateSchemaPivot',
	:schema ST_AsEWKT(:schema ST_RotateX(geomA => 'POINT(0 0)', rotRadians => 0, pointOrigin => 'POINT(1 1)')),
	:schema ST_AsEWKT(:schema ST_RotateY(geomA => 'POINT(0 0)', rotRadians => 0, pointOrigin => 'POINT(1 1)')),
	:schema ST_AsEWKT(:schema ST_RotateXYZ(geomA => 'POINT(0 0)', rotRadiansX => 0, rotRadiansY => 0,
		rotRadiansZ => 0, pointOrigin => 'POINT(1 1)'));
ROLLBACK;

-- ST_TransScale
select 'ST_TransScale', ST_asewkt(ST_snapToGrid(ST_TransScale('POINT(1 1)'::geometry,1, 1, 1, 1), 0.1));
select 'ST_TransScale', ST_asewkt(ST_snapToGrid(ST_TransScale('POINT(2 2)'::geometry,1, 1, 1, 1), 0.1));
select 'ST_TransScale', ST_asewkt(ST_snapToGrid(ST_TransScale('POINT(1 1)'::geometry,-1, -1, -1, -1), 0.1));
select 'ST_TransScale', ST_asewkt(ST_snapToGrid(ST_TransScale('POINT(1 1)'::geometry,0, 1, 1, 1), 0.1));
select 'ST_TransScale', ST_asewkt(ST_snapToGrid(ST_TransScale('POINT(1 1)'::geometry,1, 0, 1, 1), 0.1));
select 'ST_TransScale', ST_asewkt(ST_snapToGrid(ST_TransScale('POINT(1 1)'::geometry,1, 1, 0, 1), 0.1));
select 'ST_TransScale', ST_asewkt(ST_snapToGrid(ST_TransScale('POINT(1 1)'::geometry,1, 1, 1, 0), 0.1));
select 'ST_TransScale', ST_asewkt(ST_snapToGrid(ST_TransScale('POINT(1 1)'::geometry,2, 1, 1, 1), 0.1));
select 'ST_TransScale', ST_asewkt(ST_snapToGrid(ST_TransScale('POINT(1 1)'::geometry,1, 2, 1, 1), 0.1));
select 'ST_TransScale', ST_asewkt(ST_snapToGrid(ST_TransScale('POINT(1 1)'::geometry,1, 1, 2, 1), 0.1));
select 'ST_TransScale', ST_asewkt(ST_snapToGrid(ST_TransScale('POINT(1 1)'::geometry,1, 1, 1, 2), 0.1));
select 'ST_TransScale', ST_asewkt(ST_snapToGrid(ST_TransScale('POINT(1 1)'::geometry,2, 3, 5, 7), 0.1));
select 'ST_TransScale', ST_asewkt(ST_snapToGrid(ST_TransScale('POINT(1 1 1)'::geometry,2, 3, 5, 7), 0.1));

-- https://trac.osgeo.org/postgis/ticket/3159
select '#3159', st_summary(st_affine(st_makepoint(1,1),1,0,0,1,0,0));

-- postgis-users/2006-May/012119.html
select 'transl_bbox', box2d(ST_Translate('LINESTRING(0 0, 1 1)'::geometry, 1, 0, 0));
select 'ST_Scale_bbox', box2d(ST_Scale('LINESTRING(1 0, 2 1)'::geometry, 2, 0));
select 'ST_Scale_bbox', box2d(ST_TransScale('LINESTRING(1 0, 2 1)'::geometry, 2, 1, 1, 1));

select 'ST_RotZ_bbox', box2d(ST_SnapToGrid(ST_RotateZ('LINESTRING(0 0, 1 0)'::geometry, pi()), 0.1));
select 'ST_RotY_bbox', box2d(ST_SnapToGrid(ST_RotateY('LINESTRING(0 0, 1 0)'::geometry, pi()), 0.1));

-- NaN Z must not affect XY coordinates that do not depend on Z.
select 'ST_Translate_nan_z', lower(ST_AsEWKT(ST_Translate(ST_MakePoint(100, 200, 'NaN'), 10, -20)));
select 'ST_Affine_nan_z', lower(ST_AsEWKT(ST_Affine(ST_MakePoint(100, 200, 'NaN'), 1, 0, 0, 1, 10, -20)));
select 'ST_Rotate_nan_z', abs(ST_X(g) + 200) < 1e-9 AND abs(ST_Y(g) - 100) < 1e-9 AND ST_Z(g) = 'NaN'::float8
  FROM (SELECT ST_Rotate(ST_MakePoint(100, 200, 'NaN'), pi()/2) AS g) s;
select 'ST_Translate_nan_zm', lower(ST_AsEWKT(ST_Translate(
  ST_SetSRID(ST_MakeLine(ST_MakePoint(100, 200, 'NaN', 7), ST_MakePoint(120, 240, 450, 8)), 2056),
  10, -20)));

-- A nonzero Z coefficient must still propagate NaN to the dependent coordinate.
select 'ST_Affine_nan_z_x', lower(ST_AsEWKT(ST_Affine(ST_MakePoint(100, 200, 'NaN'),
  1, 0, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0)));
select 'ST_Affine_nan_z_y', lower(ST_AsEWKT(ST_Affine(ST_MakePoint(100, 200, 'NaN'),
  1, 0, 0, 0, 1, 1, 0, 0, 1, 0, 0, 0)));

-- Empty point scale factor / origin must not read uninitialized stack memory
select 'ST_Scale_empty_factor', ST_AsEWKT(ST_Scale('POINT ZM (1 1 1 1)'::geometry, 'POINT ZM EMPTY'::geometry));
select 'ST_Scale_empty_origin', ST_AsEWKT(ST_Scale('POINT Z (1 2 3)'::geometry, 'POINT Z (2 3 4)'::geometry, 'POINT Z EMPTY'::geometry));
