CREATE SCHEMA "Map data";

CREATE TABLE "Map data"."Survey ""points""" (
    id integer,
    note text
) WITH (fillfactor=70);
SELECT AddGeometryColumn('"Map data"."Survey ""points"""'::regclass,
    repeat('G', 63)::varchar, 4326, 'POINT', 2, false);
SELECT AddGeometryColumn('"Map data"."Survey ""points"""'::regclass,
    'path', 4326, 'LINESTRING', 2, false);
SELECT AddGeometryColumn('"Map data"."Survey ""points"""'::regclass,
    'area', 3857, 'POLYGON', 2, false);
SELECT AddGeometryColumn('"Map data"."Survey ""points"""'::regclass,
    'point_z', 4326, 'POINT', 3, false);
SELECT AddGeometryColumn('"Map data"."Survey ""points"""'::regclass,
    'point_m', 4326, 'POINTM', 3, false);
SELECT AddGeometryColumn('"Map data"."Survey ""points"""'::regclass,
    'multi', 4326, 'MULTIPOINT', 2, false);
SELECT AddGeometryColumn('"Map data"."Survey ""points"""'::regclass,
    'collection', 4326, 'GEOMETRYCOLLECTION', 2, false);
SELECT AddGeometryColumn('"Map data"."Survey ""points"""'::regclass,
    'unknown', 0, 'POINT', 2, false);
ALTER TABLE "Map data"."Survey ""points"""
    ADD COLUMN geog geography(POINT,4326),
    ADD COLUMN geoms geometry[],
    ADD COLUMN existing geometry(POINT,4326);

INSERT INTO "Map data"."Survey ""points""" VALUES
    (1, 'CREATE TABLE example (g geometry);', ST_Point(1, 2, 4326),
     'SRID=4326;LINESTRING EMPTY', 'SRID=3857;POLYGON EMPTY',
     ST_PointZ(1, 2, 3, 4326), ST_PointM(1, 2, 3, 4326),
     'SRID=4326;MULTIPOINT(1 2)', 'SRID=4326;GEOMETRYCOLLECTION(POINT(1 2))',
     ST_Point(1, 2), NULL, NULL, NULL),
    (2, 'SET search_path = public;', NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
CREATE TABLE survey_child (extra integer) INHERITS ("Map data"."Survey ""points""");
SELECT AddGeometryColumn('"Map data"."Survey ""points"""'::regclass,
    'point_zm', 4326, 'POINT', 4, false);
UPDATE "Map data"."Survey ""points""" SET point_zm = ST_PointZM(1, 2, 3, 4, 4326) WHERE id = 1;
INSERT INTO "Map data"."Survey ""points""" (id, path)
    VALUES (5, 'SRID=4326;LINESTRING(1 1,1 1)');
SELECT format('CREATE TABLE survey_grandchild (%I geometry) INHERITS (survey_child)', repeat('G', 63))
\gexec

CREATE TABLE table_options (id integer) WITH (fillfactor=70);
SELECT AddGeometryColumn('table_options'::regclass, 'g', 4326, 'POINT', 2, false);

-- A typmod cannot carry the original comment on an individual CHECK.
CREATE TABLE "Map data"."Annotated points" (id int);
SELECT AddGeometryColumn('"Map data"."Annotated points"'::regclass, 'g', 4326, 'POINT', 2, false);
COMMENT ON CONSTRAINT enforce_srid_g ON "Map data"."Annotated points" IS 'Municipal points use EPSG 4326';

CREATE TABLE multi_a (id int);
SELECT AddGeometryColumn('multi_a'::regclass, 'g', 4326, 'POINT', 2, false);
CREATE TABLE multi_b (g geometry);
CREATE TABLE multi_child () INHERITS (multi_a, multi_b);
INSERT INTO multi_child VALUES (1, ST_Point(1, 2, 4326));

CREATE TABLE partitioned (id int, g geometry,
    CONSTRAINT enforce_dims_g CHECK (ST_NDims(g) = 2),
    CONSTRAINT enforce_geotype_g CHECK (GeometryType(g) = 'POINT' OR g IS NULL),
    CONSTRAINT enforce_srid_g CHECK (ST_SRID(g) = 4326)
) PARTITION BY RANGE (id);
CREATE TABLE "Map data"."Part ""one""" PARTITION OF partitioned FOR VALUES FROM (0) TO (10);
INSERT INTO partitioned VALUES (1, ST_Point(1, 2, 4326));

CREATE TABLE guarded (id int, g geometry,
    CONSTRAINT enforce_dims_g CHECK (ST_NDims(g) = 2 AND id > 0),
    CONSTRAINT enforce_geotype_g CHECK (GeometryType(g) = 'POINT' OR g IS NULL),
    CONSTRAINT enforce_srid_g CHECK (ST_SRID(g) = 4326)
);
CREATE TABLE duplicate (g geometry);
SELECT AddGeometryColumn('duplicate'::regclass, 'checked', 4326, 'POINT', 2, false);
ALTER TABLE duplicate ADD CONSTRAINT enforce_dims_checked_also CHECK (ST_NDims(checked) = 2);

CREATE FUNCTION ndims(geometry) RETURNS integer LANGUAGE sql IMMUTABLE
    AS 'SELECT public.st_ndims($1)';
CREATE FUNCTION srid(geometry) RETURNS integer LANGUAGE sql IMMUTABLE
    AS 'SELECT public.st_srid($1)';
CREATE TABLE legacy (g geometry,
    CONSTRAINT enforce_dims_g CHECK (ndims(g) = 2),
    CONSTRAINT enforce_geotype_g CHECK (GeometryType(g) = 'POINT' OR g IS NULL),
    CONSTRAINT enforce_srid_g CHECK (srid(g) = 4326)
);
CREATE TABLE legacy_late (g geometry);
ALTER TABLE legacy_late ADD CONSTRAINT enforce_srid_g CHECK (srid(g) = 4326) NOT VALID;

-- An application table with the same name does not contain PostGIS SRIDs.
CREATE TABLE "Map data".spatial_ref_sys (id integer, label text);
INSERT INTO "Map data".spatial_ref_sys VALUES (9999999, 'application data');

CREATE VIEW "Map data".survey_view AS
    SELECT id, area, path FROM "Map data"."Survey ""points""";
