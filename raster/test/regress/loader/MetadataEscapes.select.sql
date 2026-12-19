-- Reconstruct bytes from JSON strings in one pass. Escaped underscores can
-- reconstruct literal tokens and must not be scanned again.
SELECT item.name, string_agg(
    CASE WHEN token.matches[1] IS NOT NULL THEN lower(token.matches[1])
         ELSE encode(convert_to(token.matches[2], 'UTF8'), 'hex')
    END, '' ORDER BY token.ord)
FROM loadedrast
CROSS JOIN LATERAL jsonb_each_text(md) AS item(name, value)
CROSS JOIN LATERAL regexp_matches(item.value, '_x00([0-9A-F]{2})_|(.)', 'g')
  WITH ORDINALITY AS token(matches, ord)
GROUP BY item.name
ORDER BY item.name;
