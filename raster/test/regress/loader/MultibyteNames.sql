SELECT EXISTS (
  SELECT 1 FROM pg_attribute
  WHERE attrelid = 'loadedrast'::regclass
    AND attname = convert_from(decode('728341835c', 'hex'), 'SJIS')
    AND attnum > 0 AND NOT attisdropped
);
DROP TABLE loadedrast;
