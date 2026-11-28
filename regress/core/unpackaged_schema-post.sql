DROP SCHEMA sec120_shadow CASCADE;
DELETE FROM public.spatial_ref_sys WHERE srid = 998888;
