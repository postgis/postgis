BEGIN;

CREATE ROLE proj_access_user;
CREATE ROLE proj_access_reader;
GRANT pg_read_server_files TO proj_access_reader;

CREATE TEMP TABLE proj_access_trusted_grid (should_check boolean, result geometry);
CREATE TEMP TABLE proj_access_packaged_grid_file (available boolean);
-- This is a vertical GTX grid. A 2D EPSG:4326 source silently ignores it;
-- use a 3D source CRS instead of treating this as a horizontal nadgrids file.
INSERT INTO spatial_ref_sys (srid, auth_name, auth_srid, srtext, proj4text)
SELECT 990001, 'LOCAL', 990001, '',
       '+proj=longlat +ellps=bessel +geoidgrids=@' || :'projaccess_vertical' ||
       ' +vunits=m +type=crs +no_defs'
-- Keep the SRID row even when PROJ cannot enforce file access: PostgreSQL can
-- plan the constant ST_Transform inside a CASE before evaluating its condition.
ON CONFLICT (srid) DO UPDATE SET srtext = EXCLUDED.srtext, proj4text = EXCLUDED.proj4text;

INSERT INTO proj_access_trusted_grid
SELECT strpos(postgis_proj_version(), ' FILE_ACCESS=SRID_ONLY') = 0,
       CASE WHEN strpos(postgis_proj_version(), ' FILE_ACCESS=SRID_ONLY') = 0
            THEN ST_Transform('SRID=4979;POINT Z(13 52 10)'::geometry, 990001)
            ELSE NULL END;

INSERT INTO proj_access_packaged_grid_file
SELECT pg_catalog.pg_stat_file(
         regexp_replace(substring(postgis_proj_version() FROM 'DATABASE_PATH=([^ ]+)'),
                        '/[^/]*$', '') || '/BETA2007.gsb', true) IS NOT NULL;
GRANT SELECT ON proj_access_packaged_grid_file TO proj_access_user, proj_access_reader;
GRANT SELECT ON proj_access_trusted_grid TO proj_access_user;
GRANT SELECT ON proj_access_trusted_grid TO proj_access_reader;

CREATE FUNCTION pg_temp.proj_access_pipeline(point geometry, operation text,
                                            result_srid integer)
RETURNS geometry
LANGUAGE plpgsql AS $$
BEGIN
  RETURN ST_TransformPipeline(point, operation, result_srid);
EXCEPTION WHEN insufficient_privilege THEN
  RETURN NULL;
END
$$;

CREATE FUNCTION pg_temp.proj_access_freeform(pipeline boolean)
RETURNS boolean
LANGUAGE plpgsql AS $$
DECLARE
  point geometry := ST_SetSRID(ST_MakePoint(12, 45), 4326);
BEGIN
  IF pipeline THEN
    RETURN ST_Equals(ST_TransformPipeline(point, '+proj=noop', 4326), point)
       AND ST_Equals(ST_InverseTransformPipeline(point, '+proj=noop', 4326), point);
  END IF;
  RETURN ST_Equals(
    ST_Transform(point, (SELECT srtext FROM postgis_srs('EPSG', '4326')),
                 'EPSG:3857'),
    ST_SetSRID(ST_Transform(point, 3857), 0));
EXCEPTION WHEN insufficient_privilege THEN
  RETURN false;
END
$$;

CREATE FUNCTION pg_temp.proj_access_policy_denial(error_state text, error_message text)
RETURNS boolean
LANGUAGE sql IMMUTABLE AS $$
  SELECT (error_state = 'XX000'
          AND error_message LIKE 'lwgeom_transform_pipeline_ctx: could not parse coordinate operation %')
      OR (error_state = '42501'
          AND error_message LIKE 'free-form CRS definitions need superuser or pg_read_server_files%')
$$;

CREATE FUNCTION pg_temp.proj_access_grid(grid text)
RETURNS text
LANGUAGE plpgsql AS $$
DECLARE
  point geometry := ST_SetSRID(ST_MakePoint(13, 52, 10), 4326);
  error_state text;
  error_message text;
BEGIN
  PERFORM ST_TransformPipeline(point,
    '+proj=pipeline +step +proj=vgridshift +grids=' || grid, 4326);
  RETURN 'allowed';
EXCEPTION WHEN OTHERS THEN
  GET STACKED DIAGNOSTICS
    error_state = RETURNED_SQLSTATE,
    error_message = MESSAGE_TEXT;
  -- A privileged positive control proves this grid parses; preserve every
  -- other error so bad fixtures cannot be mistaken for the access policy.
  IF pg_temp.proj_access_policy_denial(error_state, error_message)
     AND NOT pg_has_role(current_user, 'pg_read_server_files', 'member') THEN
    RETURN 'denied by PostGIS policy';
  END IF;
  RETURN error_state || ': ' || error_message;
END
$$;

CREATE FUNCTION pg_temp.proj_access_geoid(grid text)
RETURNS text
LANGUAGE plpgsql AS $$
DECLARE
  point geometry := ST_SetSRID(ST_MakePoint(12, 45, 10), 4326);
  error_state text;
  error_message text;
BEGIN
  PERFORM ST_TransformPipeline(point,
    '+proj=pipeline +step +proj=vgridshift +grids=' || grid, 4326);
  RETURN 'allowed';
EXCEPTION WHEN OTHERS THEN
  GET STACKED DIAGNOSTICS
    error_state = RETURNED_SQLSTATE,
    error_message = MESSAGE_TEXT;
  -- The valid geoid is checked for a privileged role below for the same reason.
  IF pg_temp.proj_access_policy_denial(error_state, error_message)
     AND NOT pg_has_role(current_user, 'pg_read_server_files', 'member') THEN
    RETURN 'denied by PostGIS policy';
  END IF;
  RETURN error_state || ': ' || error_message;
END
$$;

CREATE FUNCTION pg_temp.proj_access_packaged_grid()
RETURNS boolean
LANGUAGE plpgsql AS $$
DECLARE
  grid_available boolean;
  original geometry := ST_SetSRID(ST_MakePoint(13, 52), 4326);
  moved geometry;
BEGIN
  SELECT available INTO grid_available FROM proj_access_packaged_grid_file;
  -- Probe as superuser first: ordinary roles cannot call pg_stat_file.
  IF NOT grid_available THEN
    -- The pre-test hook reports this skip outside compared SQL output.
    RETURN true;
  END IF;
  moved := ST_TransformPipeline(
    original, '+proj=hgridshift +grids=BETA2007.gsb', 4326);
  RETURN ST_Distance(moved, original) > 0.00001
     AND ST_Distance(moved, original) < 0.01;
END
$$;

CREATE FUNCTION pg_temp.proj_access_operation(operation text)
RETURNS boolean
LANGUAGE plpgsql AS $$
BEGIN
  PERFORM ST_TransformPipeline(
    ST_SetSRID(ST_MakePoint(-100, 40), 4267), operation, 4326);
  RETURN true;
EXCEPTION WHEN OTHERS THEN
  RETURN false;
END
$$;

SELECT 'superuser', bool_and(pg_temp.proj_access_freeform(pipeline))
FROM (VALUES (false), (true)) AS modes(pipeline);
SELECT 'valid external grid allowed to superuser',
       pg_temp.proj_access_geoid(:'projaccess_vertical') = 'allowed';

SET LOCAL ROLE proj_access_user;
SELECT 'ordinary role',
       bool_and(pg_temp.proj_access_freeform(pipeline) =
         (strpos(postgis_proj_version(), ' FILE_ACCESS=SRID_ONLY') = 0))
FROM (VALUES (false), (true)) AS modes(pipeline);
SELECT 'ordinary role cannot reuse the privileged SRID grid cache',
       CASE WHEN should_check
            THEN ST_3DDistance(
              ST_Transform('SRID=4979;POINT Z(13 52 10)'::geometry, 990001), result) > 0
            ELSE true END
FROM proj_access_trusted_grid;
SELECT 'SRID transform',
       ST_SRID(ST_Transform(ST_SetSRID(ST_MakePoint(12, 45), 4326), 3857)) = 3857;
SELECT 'PROJ database lookup', EXISTS (SELECT 1 FROM postgis_srs('EPSG', '4326'));
SELECT 'geography measurement',
       ST_Distance('POINT(0 0)'::geography, 'POINT(1 1)'::geography) > 100000;
SELECT 'packaged grid remains available', pg_temp.proj_access_packaged_grid();
SELECT 'absolute external grid denied',
       pg_temp.proj_access_grid(:'projaccess_horizontal') = 'denied by PostGIS policy';
SELECT 'relative external grid denied',
       pg_temp.proj_access_grid(:'projaccess_horizontal_rel') = 'denied by PostGIS policy';
SELECT 'external geoid grid denied',
       pg_temp.proj_access_geoid(:'projaccess_vertical') = 'denied by PostGIS policy';
SELECT 'optional external grid remains optional',
       pg_temp.proj_access_grid('@' || :'projaccess_horizontal') =
       CASE WHEN strpos(postgis_proj_version(), ' FILE_ACCESS=SRID_ONLY') = 0
            THEN 'allowed' ELSE 'denied by PostGIS policy' END;
SELECT 'WKT PARAMETERFILE denied',
       NOT pg_temp.proj_access_operation($wkt$
COORDINATEOPERATION["NAD27 to WGS 84 (33)",
    SOURCECRS[
        GEOGCRS["NAD27",
            DATUM["North American Datum 1927",
                ELLIPSOID["Clarke 1866",6378206.4,294.978698213898,
                    LENGTHUNIT["metre",1]]],
            PRIMEM["Greenwich",0,
                ANGLEUNIT["degree",0.0174532925199433]],
            CS[ellipsoidal,2],
                AXIS["geodetic latitude (Lat)",north,
                    ORDER[1],
                    ANGLEUNIT["degree",0.0174532925199433]],
                AXIS["geodetic longitude (Lon)",east,
                    ORDER[2],
                    ANGLEUNIT["degree",0.0174532925199433]],
            ID["EPSG",4267]]],
    TARGETCRS[
        GEOGCRS["WGS 84",
            ENSEMBLE["World Geodetic System 1984 ensemble",
                MEMBER["World Geodetic System 1984 (Transit)"],
                MEMBER["World Geodetic System 1984 (G730)"],
                MEMBER["World Geodetic System 1984 (G873)"],
                MEMBER["World Geodetic System 1984 (G1150)"],
                MEMBER["World Geodetic System 1984 (G1674)"],
                MEMBER["World Geodetic System 1984 (G1762)"],
                MEMBER["World Geodetic System 1984 (G2139)"],
                MEMBER["World Geodetic System 1984 (G2296)"],
                ELLIPSOID["WGS 84",6378137,298.257223563,
                    LENGTHUNIT["metre",1]],
                ENSEMBLEACCURACY[2.0]],
            PRIMEM["Greenwich",0,
                ANGLEUNIT["degree",0.0174532925199433]],
            CS[ellipsoidal,2],
                AXIS["geodetic latitude (Lat)",north,
                    ORDER[1],
                    ANGLEUNIT["degree",0.0174532925199433]],
                AXIS["geodetic longitude (Lon)",east,
                    ORDER[2],
                    ANGLEUNIT["degree",0.0174532925199433]],
            ID["EPSG",4326]]],
    METHOD["HORIZONTAL_SHIFT_GTIFF"],
    PARAMETERFILE["Latitude and longitude difference file","/etc/passwd"],
    OPERATIONACCURACY[2.0],
    USAGE[
        SCOPE["(null/copy) Approximation for medium and low accuracy applications assuming equality between plate-fixed static and earth-fixed dynamic CRSs, ignoring static/dynamic CRS differences."],
        AREA["Canada - onshore - Alberta; British Columbia; Manitoba; New Brunswick; Newfoundland and Labrador; Northwest Territories; Nova Scotia; Nunavut; Ontario; Prince Edward Island; Quebec; Saskatchewan; Yukon; offshore east coast west of 44°W and north of 40°N."],
        BBOX[40,-141.01,83.17,-44]],
    ID["DERIVED_FROM(EPSG)",1693],
    REMARK["Parameter file is from NAD27 to NAD83 (4) (code 1313) assuming that NAD83 is equivalent to WGS 84 within the accuracy of the transformation."]]
$wkt$);
SELECT 'PROJJSON external grid denied',
       NOT pg_temp.proj_access_operation($json$
{
  "$schema": "https://proj.org/schemas/v0.7/projjson.schema.json",
  "type": "Transformation",
  "name": "NAD27 to WGS 84 (33)",
  "source_crs": {
    "type": "GeographicCRS",
    "name": "NAD27",
    "datum": {
      "type": "GeodeticReferenceFrame",
      "name": "North American Datum 1927",
      "ellipsoid": {
        "name": "Clarke 1866",
        "semi_major_axis": 6378206.4,
        "semi_minor_axis": 6356583.8
      }
    },
    "coordinate_system": {
      "subtype": "ellipsoidal",
      "axis": [
        {
          "name": "Geodetic latitude",
          "abbreviation": "Lat",
          "direction": "north",
          "unit": "degree"
        },
        {
          "name": "Geodetic longitude",
          "abbreviation": "Lon",
          "direction": "east",
          "unit": "degree"
        }
      ]
    },
    "id": {
      "authority": "EPSG",
      "code": 4267
    },
    "remarks": "Note: this CRS includes longitudes which are POSITIVE EAST. Replaced by NAD27(76) (code 4608) in Ontario, CGQ77 (code 4609) in Quebec, Mexican Datum of 1993 (code 4483) in Mexico, NAD83 (code 4269) in Canada (excl. Ontario & Quebec) & USA."
  },
  "target_crs": {
    "type": "GeographicCRS",
    "name": "WGS 84",
    "datum_ensemble": {
      "name": "World Geodetic System 1984 ensemble",
      "members": [
        {
          "name": "World Geodetic System 1984 (Transit)",
          "id": {
            "authority": "EPSG",
            "code": 1166
          }
        },
        {
          "name": "World Geodetic System 1984 (G730)",
          "id": {
            "authority": "EPSG",
            "code": 1152
          }
        },
        {
          "name": "World Geodetic System 1984 (G873)",
          "id": {
            "authority": "EPSG",
            "code": 1153
          }
        },
        {
          "name": "World Geodetic System 1984 (G1150)",
          "id": {
            "authority": "EPSG",
            "code": 1154
          }
        },
        {
          "name": "World Geodetic System 1984 (G1674)",
          "id": {
            "authority": "EPSG",
            "code": 1155
          }
        },
        {
          "name": "World Geodetic System 1984 (G1762)",
          "id": {
            "authority": "EPSG",
            "code": 1156
          }
        },
        {
          "name": "World Geodetic System 1984 (G2139)",
          "id": {
            "authority": "EPSG",
            "code": 1309
          }
        },
        {
          "name": "World Geodetic System 1984 (G2296)",
          "id": {
            "authority": "EPSG",
            "code": 1383
          }
        }
      ],
      "ellipsoid": {
        "name": "WGS 84",
        "semi_major_axis": 6378137,
        "inverse_flattening": 298.257223563
      },
      "accuracy": "2.0",
      "id": {
        "authority": "EPSG",
        "code": 6326
      }
    },
    "coordinate_system": {
      "subtype": "ellipsoidal",
      "axis": [
        {
          "name": "Geodetic latitude",
          "abbreviation": "Lat",
          "direction": "north",
          "unit": "degree"
        },
        {
          "name": "Geodetic longitude",
          "abbreviation": "Lon",
          "direction": "east",
          "unit": "degree"
        }
      ]
    },
    "id": {
      "authority": "EPSG",
      "code": 4326
    }
  },
  "method": {
    "name": "HORIZONTAL_SHIFT_GTIFF"
  },
  "parameters": [
    {
      "name": "Latitude and longitude difference file",
      "value": "/etc/passwd",
      "id": {
        "authority": "EPSG",
        "code": 8656
      }
    }
  ],
  "accuracy": "2.0",
  "scope": "(null/copy) Approximation for medium and low accuracy applications assuming equality between plate-fixed static and earth-fixed dynamic CRSs, ignoring static/dynamic CRS differences.",
  "area": "Canada - onshore - Alberta; British Columbia; Manitoba; New Brunswick; Newfoundland and Labrador; Northwest Territories; Nova Scotia; Nunavut; Ontario; Prince Edward Island; Quebec; Saskatchewan; Yukon; offshore east coast west of 44°W and north of 40°N.",
  "bbox": {
    "south_latitude": 40,
    "west_longitude": -141.01,
    "north_latitude": 83.17,
    "east_longitude": -44
  },
  "id": {
    "authority": "DERIVED_FROM(EPSG)",
    "code": 1693
  },
  "remarks": "Parameter file is from NAD27 to NAD83 (4) (code 1313) assuming that NAD83 is equivalent to WGS 84 within the accuracy of the transformation."
}
$json$);
WITH example AS (
  SELECT ST_SetSRID(ST_MakePoint(12, 45), 4326) AS point
)
SELECT 'optional grid fallback',
       COALESCE(ST_DWithin(point, pg_temp.proj_access_pipeline(
         point, '+proj=hgridshift +grids=@null', 4326), 1e-10), false) =
       (strpos(postgis_proj_version(), ' FILE_ACCESS=SRID_ONLY') = 0)
FROM example;
SELECT 'packaged init dictionary',
       COALESCE(ST_SRID(pg_temp.proj_access_pipeline(
         ST_SetSRID(ST_MakePoint(-85, 32), 4326), '+init=nad27:101',
         26729)) = 26729, false) =
       (strpos(postgis_proj_version(), ' FILE_ACCESS=SRID_ONLY') = 0);
SELECT 'legacy warning',
       (strpos(postgis_full_version(), 'WARNING: PROJ cannot restrict file access') > 0) =
       (strpos(postgis_proj_version(), ' FILE_ACCESS=SRID_ONLY') > 0);

SET LOCAL ROLE proj_access_reader;
SELECT 'server file reader', bool_and(pg_temp.proj_access_freeform(pipeline))
FROM (VALUES (false), (true)) AS modes(pipeline);
SELECT 'privileged SRID grid cache remains available',
       CASE WHEN should_check
            THEN ST_3DDistance(
              ST_Transform('SRID=4979;POINT Z(13 52 10)'::geometry, 990001), result) = 0
            ELSE true END
FROM proj_access_trusted_grid;

SET LOCAL ROLE proj_access_user;
SELECT 'ordinary role after switch',
       bool_and(pg_temp.proj_access_freeform(pipeline) =
         (strpos(postgis_proj_version(), ' FILE_ACCESS=SRID_ONLY') = 0))
FROM (VALUES (false), (true)) AS modes(pipeline);

ROLLBACK;
