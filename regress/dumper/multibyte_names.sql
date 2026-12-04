-- Default import folds ASCII only. Literal import exposes the DBF names.
-- The longer field is clipped at a complete character before export.
SELECT "1234567_01", "12345678", "1234567_02", ST_AsText(geom) FROM "foldßİ列";
SELECT "1234567_01", "12345678", "1234567_02", ST_AsText(geom) FROM "Literalßİ列";
DROP TABLE "foldßİ列", "Literalßİ列";
