SELECT
	md->>'PAGE_TEST' = 'subdataset_fixture',
	md->'IMAGE_STRUCTURE'->>'INTERLEAVE' = 'BAND',
	NOT md ? 'SUBDATASETS',
	NOT md ? 'DERIVED_SUBDATASETS'
FROM loadedrast;
