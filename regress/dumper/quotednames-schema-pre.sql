CREATE SCHEMA "sch'ema""quoted";
CREATE TABLE "sch'ema""quoted"."cat'log""quoted" (gid serial, "g""x" geometry);
INSERT INTO "sch'ema""quoted"."cat'log""quoted" VALUES (1, 'SRID=4326;POINT(1 2)');
CREATE TABLE "sch'ema""quoted"."cat'log""quoted" ("g""x" geometry);
INSERT INTO "sch'ema""quoted"."cat'log""quoted" VALUES ('SRID=4326;POINT(1 2)');
