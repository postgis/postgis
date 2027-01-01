-- Verify every postgis_sfcgal C function binds all PostGIS base type
-- arguments, OUT/TABLE parameters, array element types, and return types
-- to PostGIS's canonical C base types (not a shadow domain or type).
WITH geom AS (
	SELECT n.oid AS postgis_nsp_oid,
	       pg_catalog.regexp_replace(p.probin, '-[^-]+$', '-') AS geom_prefix
	FROM pg_catalog.pg_type t
	JOIN pg_catalog.pg_proc p ON p.oid = t.typinput
	JOIN pg_catalog.pg_language l ON l.oid = p.prolang
	JOIN pg_catalog.pg_namespace n ON n.oid = t.typnamespace
	WHERE t.typname = 'geometry'
	  AND t.typtype = 'b'
	  AND l.lanname = 'c'
	  AND p.prosrc = 'LWGEOM_in'
	ORDER BY pg_catalog.pg_type_is_visible(t.oid) DESC, t.oid
	LIMIT 1
),
canonical_types AS (
	SELECT ct.oid, ct.typname
	FROM pg_catalog.pg_type ct
	JOIN pg_catalog.pg_proc cp ON cp.oid = ct.typinput
	JOIN pg_catalog.pg_language cl ON cl.oid = cp.prolang
	CROSS JOIN geom
	WHERE ct.typtype = 'b'
	  AND cl.lanname = 'c'
	  AND ct.typnamespace = geom.postgis_nsp_oid
	  AND pg_catalog.strpos(cp.probin, geom.geom_prefix) = 1
)
SELECT COUNT(*)
FROM pg_catalog.pg_proc p
JOIN pg_catalog.pg_language l ON l.oid = p.prolang
WHERE l.lanname = 'c'
  AND pg_catalog.strpos(p.probin, 'postgis_sfcgal-') > 0
  AND EXISTS (
	SELECT 1
	FROM pg_catalog.unnest(
		COALESCE(p.proallargtypes, p.proargtypes::pg_catalog.oid[]) || p.prorettype
	) AS sig(typid)
	JOIN pg_catalog.pg_type st ON st.oid = sig.typid
	JOIN pg_catalog.pg_type t
	  ON t.oid = CASE WHEN st.typelem <> 0::pg_catalog.oid THEN st.typelem ELSE st.oid END
	JOIN canonical_types ct ON ct.typname = t.typname
	WHERE t.oid <> ct.oid OR t.typtype <> 'b'
  );
