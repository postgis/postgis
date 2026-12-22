SELECT ST_Area(ST_Letters('10'));
SELECT ST_Equals(ST_Letters('10'), ST_Letters('10', NULL, false)),
       ST_Equals(ST_Letters('Yo'), ST_Letters('Yo', monospace => false));

SELECT
  count(DISTINCT round(ST_XMax(ST_Letters(s || '0', monospace => true))::numeric, 6)) = 1 AS equal_advance,
  count(DISTINCT round(((ST_XMin(ST_Letters(s, monospace => true)) + ST_XMax(ST_Letters(s, monospace => true))) / 2.0)::numeric, 6)) = 1 AS equal_center,
  ST_XMax(ST_Letters('11:11', monospace => false)) < ST_XMax(ST_Letters('88:88', monospace => false)) AS proportional_differs
FROM (VALUES ('00:00'), ('11:11'), ('88:88'), ('99:99')) AS t(s);

SELECT
  ST_XMin(ST_Letters('1', monospace => true)) > ST_XMin(ST_Letters('0', monospace => true)) AS one_centered_left,
  ST_XMax(ST_Letters('1', monospace => true)) < ST_XMax(ST_Letters('0', monospace => true)) AS one_centered_right,
  round(((ST_XMin(ST_Letters('1', monospace => true)) + ST_XMax(ST_Letters('1', monospace => true))) / 2.0)::numeric, 6) =
  round(((ST_XMin(ST_Letters('0', monospace => true)) + ST_XMax(ST_Letters('0', monospace => true))) / 2.0)::numeric, 6) AS one_zero_same_center,
  round(ST_XMax(ST_Letters('09:30 SE0', monospace => true))::numeric, 6) =
  round(ST_XMax(ST_Letters('16:45 NW0', monospace => true))::numeric, 6) AS hud_equal_advance;

-- Custom font missing '0' falls back cleanly to m_width * 0.7
SELECT round(ST_XMax(ST_Letters('mi', json_build_object(
  'm', 'BgABAZoBfoIJigFbDAwMCg4KDggOCA4IDgYQBhAGEAQQBBAEEAISAhACEgAmASQDJAciCyANHhEcFRwXDg4QDBAKEAwQCBAKEggSBhIGEgYSBBQEEgIUAhICFAAUABQBEgEUARIDEgMSAxIFEgUQBxAHEAcQBw4JDgkOCw4LDAsMDQoNCg8KDwgPCBEIEQYRBBMEEwQTAhMCFQAVAP0FEhHlAgASEgCCBgAIAQgBBgEGAwYFBgUEBQQHBAUEBwIHAgcCBwIJAAcABwAJAAcBBwEHAQUBBwMFAwUDBQMDBQMFAwUBBQEHAQcAgQYSEeUCABISAIIGAAgBCAEGAQYDBgUGBQQFBAcEBQQHAgcCBwIHAgkABwAHAAkABwEHAQcBBQEHAwUDBQMFAwMFAwUDBQEFAQcBBwCBBhIR5QIAEhIA8AgYAA==',
  'i', 'BgACAQlQABISALoIERLqAgAREQC5CBIR6QIAAWELyAoADgIOAgwEDgIKBgwGCgYKCAoGCAgICggIBggGCgYKBAoECgQMBAoCDAIMAgwCDAAMAAwADAEMAQoBDAMKAwoDCgUKBQgFCgUIBwgHCAcICQgJBgkECwQJBA0CCwANAA0ADQELAQ0BCwMJBQsFCQUJBwkFBwcHBwcJBQcFCQUJBQkDCQMLAwkBCwELAQsACwALAAsCCwILAgkCCwIJBAkECQQJBgcGCQYHCAcIBwgHCgUKBQwFCgMMAQwBDgEMAA4='
), true))::numeric, 3) AS custom_fallback_xmax;
