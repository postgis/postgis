SELECT 'dms_two_arg', ST_AsEWKT(ST_FromLatLonText('31°55''12.000"N', '98°58''48.000"W'));
SELECT 'dms_one_arg', ST_AsEWKT(ST_FromLatLonText('31°55''12.000"N 98°58''48.000"W'));
SELECT 'decimal_signed', ST_AsEWKT(ST_FromLatLonText('+32.30642, -122.61458'));
SELECT 'lon_lat_by_dir', ST_AsEWKT(ST_FromLatLonText('the coordinates were 122°36''52.5" W and 32°18''23.1" N'));
SELECT 'colon_prefix', round(ST_X(g)::numeric, 9), round(ST_Y(g)::numeric, 9)
FROM (SELECT ST_FromLatLonText('N40:26:46.302 W079:58:55.903') AS g) AS f;
SELECT 'negative_zero_pair', ST_AsEWKT(ST_FromLatLonText('0 0 -0 30'));
SELECT 'negative_zero_two_arg', ST_AsEWKT(ST_FromLatLonText('-0°30''', '-0°30'''));
SELECT 'mixed_prefix_suffix', ST_AsEWKT(ST_FromLatLonText('N40 79W'));
SELECT 'mixed_prefix_suffix_dms', round(ST_X(g)::numeric, 9), round(ST_Y(g)::numeric, 9)
FROM (SELECT ST_FromLatLonText('N40 26 46.302 079 58 55.903W') AS g) AS f;
SELECT 'roundtrip_default', ST_AsEWKT(ST_FromLatLonText(ST_AsLatLonText('SRID=4326;POINT(-3.2342342 -2.32498)'::geometry)));
SELECT 'compact_zero_padded', ST_FromLatLonText('0030N 0045W');
SELECT 'decimal_dms_mix', ST_FromLatLonText('32.5°30'' N 122.5°30'' W');
SELECT 'exponent_notation', ST_FromLatLonText('1e2 2e2');
SELECT 'ambiguous_numbers', ST_FromLatLonText('1.2 3.4 5.6 7.8');
SELECT 'mixed_components', ST_FromLatLonText('32°23.45'' N 122.61458° W');
SELECT 'too_many_directions', ST_FromLatLonText('32.30642° NE 122.61458° W');
SELECT 'exponent_dir_n', ST_FromLatLonText('1e2n');
SELECT 'exponent_plus_n', ST_FromLatLonText('1.5e+2n');
SELECT 'exponent_minus_s', ST_FromLatLonText('1e-2s');
SELECT 'exponent_two_arg', ST_FromLatLonText('30 15', '1e2');
SELECT 'dir_between_numbers_two_arg', ST_FromLatLonText('40 N 30', '79 W');
SELECT 'dir_between_numbers_two_arg_matched', ST_FromLatLonText('40 N 30', '79 15 W');
SELECT 'dir_between_numbers_one_arg', ST_FromLatLonText('40 N 30');
SELECT 'negative_zero_minutes', ST_FromLatLonText('30 -0 12 0');
SELECT 'negative_zero_seconds', ST_FromLatLonText('30°0''-0"N 12°0''0"E');
SELECT 'boundary_poles_antimeridian', ST_AsEWKT(ST_FromLatLonText('90°0''0"N 180°0''0"E'));
SELECT 'out_of_range_lat', ST_FromLatLonText('91 0');
SELECT 'out_of_range_lon', ST_FromLatLonText('0 181');
SELECT 'out_of_range_sub_ulps', ST_FromLatLonText('90°0''0.000000003"N 0°0''0"E');
SELECT 'out_of_range_minutes', ST_FromLatLonText('30°60'' 0°0''');
SELECT 'utf8_word_boundary_strasse_err', ST_FromLatLonText('Hauptstraße 12, 32 N');
SELECT 'utf8_word_boundary_sued_err', ST_FromLatLonText('Süd 32, 12 W');
SELECT 'utf8_word_boundary_strasse_ok', ST_AsEWKT(ST_FromLatLonText('32° N, 12° E (Straße)'));
SELECT 'utf8_word_boundary_sued_ok', ST_AsEWKT(ST_FromLatLonText('Süd 32° N, 12° W'));
SELECT 'utf8_unicode_primes', ST_AsEWKT(ST_FromLatLonText('32°15′10″N 12°30′0″E'));
SELECT 'utf8_combining_mark_ok', ST_AsEWKT(ST_FromLatLonText(E'N\u0303 32° N, 12° E'));
SELECT 'utf8_combining_mark_err', ST_FromLatLonText(E'N\u0303 32, 12 E');
SELECT 'null_input', ST_FromLatLonText(NULL::text), ST_FromLatLonText(NULL::text, '0');
SELECT 'empty_input', ST_FromLatLonText('');
SELECT 'compact_minutes', ST_AsText(ST_FromLatLonText('4812.2321 12043.1234', format => 'DDMM.MMMM'));
SELECT 'compact_seconds', ST_AsText(ST_FromLatLonText('481232.132 1202314.123', format => 'DDMMSS.SSS'));
SELECT 'compact_matches_delimited',
	ST_FromLatLonText('481232.132 1202314.123', format => 'DDMMSS.SSS') =
	ST_FromLatLonText('48 12 32.132', '120 23 14.123');
SELECT 'split_format', ST_AsText(ST_FromLatLonText('4812.2321', '12043.1234', 'DDMM.MMMM'));
SELECT 'template_roundtrip', ST_AsLatLonText(ST_FromLatLonText(ST_AsLatLonText('SRID=4326;POINT(-3.2342342 -2.32498)'::geometry, 'D°M''S.SSS"C'), format => 'D°M''S.SSS"C'), 'D°M''S.SSS"C');
SELECT 'template_ambiguous', ST_FromLatLonText('10123.456 000.000', format => 'DMSS.SSS');
SELECT 'template_bad', ST_FromLatLonText('9960.000 12043.123', format => 'DDMM.MMM');
SELECT 'null_pair', ST_AsText(ST_FromLatLonText('1 2', NULL));
SELECT 'null_first', ST_FromLatLonText(NULL, '1', 'D');
SELECT 'rounding_carry', ST_AsText(ST_FromLatLonText('12°60.000N 25°60.000E', format => 'D°M.MMMC'));
SELECT 'format_order', ST_AsText(ST_FromLatLonText('N 12 20 44 E 45 27 16', format => 'C DD MM SS'));
SELECT 'loose_two', ST_AsEWKT(ST_FromLatLonText('31°55''12.000"N', '98°58''48.000"W'));
SELECT 'precision_roundtrip', ST_AsLatLonText(ST_FromLatLonText(ST_AsLatLonText('SRID=4326;POINT(-171.42857142857142 -85.71428571428571)'::geometry, 'D.DDDDDDDDDDDDDDDC'), format => 'D.DDDDDDDDDDDDDDDC'), 'D.DDDDDDDDDDDDDDDC') = ST_AsLatLonText('SRID=4326;POINT(-171.42857142857142 -85.71428571428571)'::geometry, 'D.DDDDDDDDDDDDDDDC');
SELECT 'rounded_negative_zero', ST_AsText(ST_FromLatLonText('0.00S 0.00W', format => 'D.DDC'));
-- Parse precise seconds literally, independently of the output formatter's carry.
SELECT 'high_precision_point',
	ST_FromLatLonText('31-7-30.00000000-N 40-7-30.00000000-E', format => 'D-M-S.SSSSSSSS-C') =
	ST_Point(40.125, 31.125, 4326);
-- #2564: a colon joins fields, even where an equal split would put the axis boundary.
SELECT 'mixed_axes', ST_FromLatLonText('N32:23:45 12W');
SELECT 'bearing_pair', ST_FromLatLonText('32.30642° NE 122.61458° SW');
SELECT 'non_ascii_sign', ST_FromLatLonText('−32.5 −12.5');
WITH sample AS (SELECT ST_Point(40.125, 0.0632, 4326) AS pt, 'D°M.MMMMMMMMMMMMMMM''C' AS fmt)
SELECT 'precise_minutes', ST_FromLatLonText(ST_AsLatLonText(pt, fmt), format => fmt) = pt
FROM sample;
SELECT 'attached_units', ST_AsText(ST_FromLatLonText('40dS 79dW')),
	ST_AsText(ST_FromLatLonText('40dS', '79dW')), ST_AsText(ST_FromLatLonText('40dW 79dS'));
SELECT 'attached_sign', ST_FromLatLonText('+40degS 79degW');
SELECT 'mixed_quotes', ST_FromLatLonText('N32°23’45”, 12W');
SELECT 'quoted_dms', ST_FromLatLonText('N32°23’45”, 12°30’0”W') = ST_FromLatLonText('N32°23′45″, 12°30′0″W');
SELECT 'mixed_after_unit', ST_FromLatLonText('32 degrees, 12 23 45');
-- Unicode White_Space must preserve units, signs, and axis boundaries.
WITH sample AS (SELECT ST_Point(-79,-40,4326) AS pt), formats AS (
	SELECT 'D' || chr(cp) || 'degC' AS fmt
	FROM unnest(ARRAY[9,10,11,12,13,32,133,160,5760,8192,8193,8194,8195,8196,8197,
		8198,8199,8200,8201,8202,8232,8233,8239,8287,12288]) AS s(cp)
)
SELECT 'spaced_units', count(*) FROM sample, formats
WHERE ST_FromLatLonText(ST_AsLatLonText(pt,fmt)) = pt
AND ST_FromLatLonText(ST_AsLatLonText(pt,fmt),format=>fmt) = pt;
SELECT 'nbsp_pair', ST_AsText(ST_FromLatLonText('40'||chr(160)||'dS', '79'||chr(8239)||'dW'));
SELECT 'nbsp_mixed', ST_FromLatLonText('N32 23 45'||chr(160)||', 12W');
SELECT 'narrow_mixed', ST_FromLatLonText('32°'||chr(8239)||', 12 23 45');
-- Rounded southern coordinates must stay parseable at zero.
SELECT 'zero_roundtrip', ST_AsText(ST_FromLatLonText(ST_AsLatLonText(ST_FromLatLonText('0S 30E')))),
	ST_AsText(ST_FromLatLonText(ST_AsLatLonText(ST_Point(30, '-0'::float8, 4326))));
WITH samples(fmt) AS (VALUES ('D-M-S'), ('D°M.MMC'), ('C DD MM SS'), ('D°M''S.SSS"C'))
SELECT 'signed_zero', count(*) FROM samples
WHERE ST_FromLatLonText(ST_AsLatLonText(ST_Point(30, '-0'::float8, 4326), fmt), format=>fmt) =
	ST_Point(30, 0, 4326);
SELECT 'mixed_prose', ST_FromLatLonText('N32°23′45 and 12W');
SELECT 'matched_prose', ST_FromLatLonText('N32°23′45 and 12°30′00W') =
	ST_FromLatLonText('N32°23′45″, 12°30′00″W');
-- The exact original doubles are two representable steps from the decimal conversion.
WITH samples(lat,fmt) AS (VALUES
	(0.027253423321591173::float8, 'DD°MM''SS.SSSSSSSSSSSSSS"C'),
	(0.00013669306088963317::float8, 'DD°MM''SS.SSSSSSSSSSSSSSSS"C'))
SELECT 'precise_seconds', count(*) FROM samples
WHERE ST_FromLatLonText(ST_AsLatLonText(ST_Point(lat,lat,4326),fmt),format=>fmt) = ST_Point(lat,lat,4326);
-- Parsing 60 seconds requires an exact match with the formatter's carry rule.
WITH t AS (SELECT ST_Point(30.125,61::float8/60,4326) AS pt, $$D°M'S.SSSSSSSSSS"C$$ AS fmt),
a AS (SELECT *, ST_AsLatLonText(pt,fmt) AS str FROM t)
SELECT 'minute_boundary', ST_FromLatLonText(str,format=>fmt) = pt,
	ST_FromLatLonText(split_part(str,' ',1),split_part(str,' ',2),fmt) = pt,
	ST_AsLatLonText(ST_FromLatLonText(str,format=>fmt),fmt) = str FROM a;
-- A whole minute can round differently when the degree field is added last.
WITH inputs AS (
	SELECT ST_Point(-n::float8/60, n::float8/60, 4326) AS pt, 'D:M:S.SSSSSSSSSSSSC' AS fmt
	FROM (VALUES (95), (96), (100), (110), (115)) AS cases(n)
), rendered AS (
	SELECT *, ST_AsLatLonText(pt,fmt) AS s FROM inputs
)
SELECT 'whole_minute_roundtrip',
	bool_and(ST_AsLatLonText(ST_FromLatLonText(s,format=>fmt),fmt) = s),
	bool_and(ST_FromLatLonText(split_part(s,' ',1),split_part(s,' ',2),fmt) = pt)
FROM rendered;
-- Each boundary case is on the opposite side from its intermediate binary64 seconds.
SELECT 'seconds_carry_once',
	ST_AsLatLonText(ST_Point(-lat,lat,4326),fmt) = expected
FROM (VALUES
	(1, 0.049999999998611114::float8, 'D:M:S.SSSSSSSSC', '0:3:0.00000000N 0:3:0.00000000W'),
	(2, 0.1499999999998611::float8, 'D:M:S.SSSSSSSSSC', '0:8:59.999999999N 0:8:59.999999999W')
) AS samples(id,lat,fmt,expected)
ORDER BY id;
SELECT 'seconds_above_60', ST_FromLatLonText($$1°0'60.0000000001"N 30°7'30.0000000000"E$$,format=>$$D°M'S.SSSSSSSSSS"C$$);
SELECT 'seconds_carried', ST_FromLatLonText($$1°0'60.000"N 30°7'30.000"E$$,format=>$$D°M'S.SSS"C$$);
SELECT 'loose_60', ST_FromLatLonText('1°0′60″N 30°7′30″E');
-- Unsupported signs and compass letters must not disappear as prose.
SELECT ST_FromLatLonText('﹣40.5 ﹣79.5');
SELECT ST_FromLatLonText('﹣40.5', '﹣79.5');
SELECT ST_FromLatLonText('40.5°Ｓ 79.5°Ｗ');
SELECT ST_FromLatLonText('40 oS 79 oW');
SELECT ST_FromLatLonText('40 oS', '79 oW');
SELECT 'unit_literal', ST_AsText(ST_FromLatLonText(ST_AsLatLonText(ST_Point(-79,-40,4326),'D oC'),format=>'D oC'));
SELECT 'minute_plural', ST_Y(ST_FromLatLonText('40° 30 mins','79° 10 minutes')),
	ST_Y(ST_FromLatLonText('40° 30 minS','79° 10 minutes'));
SELECT ST_FromLatLonText('N32°23′45 ... 12W');
SELECT ST_FromLatLonText('N32°23′45 . and 12W');
SELECT ST_FromLatLonText('N32°23′45 12W');
SELECT 'fractional_seconds', ST_FromLatLonText('N32°23′.45 12°30′.25W') = ST_FromLatLonText('N32°23′0.45 12°30′0.25W');
-- Unrecognized unit words cannot hide an attached hemisphere.
SELECT ST_FromLatLonText('40 ᵒS 79 ᵒW');
SELECT ST_FromLatLonText('40 ᵒS','79 ᵒW');
SELECT ST_FromLatLonText('+40 ᵒS +79 ᵒW');
SELECT ST_FromLatLonText('40 ᵒW 79 ᵒS');
SELECT ST_FromLatLonText('40 degréS 79 degréW');
SELECT ST_FromLatLonText('40度30 分S','79度10 分W');
SELECT 'word_literal', ST_AsText(ST_FromLatLonText('40 ᵒS 79 ᵒW', format=>'D ᵒC')),
	ST_AsText(ST_FromLatLonText('40 ᵒ S 79 ᵒ W'));
SELECT 'map_prose', ST_AsText(ST_FromLatLonText('shown on the map at 40°S and 79°W')),
	ST_AsText(ST_FromLatLonText('40°S and 79°W on the map'));
-- A compass letter followed by a word is not a standalone direction.
SELECT ST_FromLatLonText('40Sdeg 79Wdeg');
SELECT ST_FromLatLonText('40Sdeg', '79Wdeg');
SELECT ST_FromLatLonText('+40Sdeg +79Wdeg');
SELECT ST_FromLatLonText('40Wdeg 79Sdeg');
SELECT ST_FromLatLonText('40°S纬 79°W经');
SELECT ST_FromLatLonText('Sdeg40 Wdeg79');
WITH t AS (SELECT ST_Point(-79,-40,4326) AS pt, 'DCdeg' AS fmt)
SELECT 'direction_unit', ST_AsLatLonText(pt,fmt),
	ST_FromLatLonText(ST_AsLatLonText(pt,fmt),format=>fmt) = pt,
	ST_FromLatLonText('40Sdeg','79Wdeg',fmt) = pt,
	ST_FromLatLonText('S40deg W79deg') = pt,
	ST_FromLatLonText('40°S Lat 79°W Lon') = pt FROM t;
-- A coordinate separator cannot move a direction to the other axis.
SELECT ST_FromLatLonText('S40°W, 79°');
SELECT ST_FromLatLonText('40°, W79°S');
SELECT ST_FromLatLonText('S40°30′W, 79°10′');
SELECT ST_FromLatLonText('40:30, S79:10W');
SELECT 'axis_boundary', ST_AsText(ST_FromLatLonText('S40°, W79°')),
	ST_AsText(ST_FromLatLonText('40°W, 79°S')),
	ST_AsText(ST_FromLatLonText('40 degrees, 30 minutes S, 79 degrees, 15 minutes W'));
SELECT ST_FromLatLonText('Sdeg. 40','Wdeg. 79');
SELECT ST_FromLatLonText('Sdeg: +40','Wdeg: +79');
SELECT ST_FromLatLonText('SLat: 40° and WLon: 79°');
SELECT 'axis_label', ST_AsText(ST_FromLatLonText('S Lat: 40° and W Lon: 79°')),
	ST_AsText(ST_FromLatLonText('Sdeg. 40','Wdeg. 79','Cdeg. D'));
-- Check the entire separator between tokens, including non-ASCII punctuation.
SELECT ST_FromLatLonText('S40°W & 79°');
SELECT ST_FromLatLonText('40° & W79°S');
SELECT ST_FromLatLonText('S40°W，79°');
SELECT ST_FromLatLonText('40°，W79°S');
SELECT 'axis_punctuation', ST_AsText(ST_FromLatLonText('S40° & W79°')),
	ST_AsText(ST_FromLatLonText('40°W，79°S'));
SELECT ST_FromLatLonText('N32 23 45:, 12W');
SELECT ST_FromLatLonText('N32 23 45: , 12W');
SELECT ST_FromLatLonText('32 23 45:, 12');
SELECT ST_FromLatLonText('40deg.30minS 79deg.15minW');
SELECT 'unit_period', ST_AsText(ST_FromLatLonText('40deg. 30minS 79deg. 15minW')),
	ST_AsText(ST_FromLatLonText('40deg.30minS 79deg.15minW',format=>'Ddeg.MminC'));
-- Free text must not silently supply two positive coordinates.
SELECT ST_FromLatLonText('southern latitude 40° and western longitude 79°');
SELECT ST_FromLatLonText('southern latitude 40°', 'western longitude 79°');
SELECT ST_FromLatLonText('S40°', 'occidental 79°');
SELECT ST_FromLatLonText('longitude 40° and latitude 79°');
SELECT 'axis_words', ST_AsText(ST_FromLatLonText('latitude 40° and longitude 79°')),
	ST_AsText(ST_FromLatLonText('S latitude 40° and W longitude 79°')),
	ST_AsText(ST_FromLatLonText('Lat: 40°S', 'Lon: 79°W'));
-- Unsupported digits, signs and fractions must not disappear at token boundaries.
SELECT ST_FromLatLonText('˗40.5 ˗79.25');
SELECT ST_FromLatLonText('˗40°30′','˗79°15′');
SELECT ST_FromLatLonText('˗40.5N, ˗79.25E');
SELECT ST_FromLatLonText('˖40.5S','˖79.25W');
SELECT ST_FromLatLonText('-40½° -79¼°');
SELECT ST_FromLatLonText('４０.5S, ７９.25W');
SELECT ST_FromLatLonText('４０.5S','７９.25W');
SELECT ST_FromLatLonText('๔๐ .5S','๗๙ .25W');
SELECT 'numeric_controls', ST_AsText(ST_FromLatLonText('-40.5 -79.25')),
	ST_AsText(ST_FromLatLonText('40˚30′S','79度15′W')),
	ST_AsText(ST_FromLatLonText('40º30′S，79°15′W')),
	ST_AsText(ST_FromLatLonText('40°30′S 纬 79°15′W 经'));
-- Labels specify fields, even with a compass letter and surrounding prose.
SELECT ST_FromLatLonText('40 degrees 30 arcseconds S, 79 degrees 15 arcseconds W');
SELECT ST_FromLatLonText('40°30 秒 S','79°15 秒 W');
SELECT ST_FromLatLonText('79°15 arcsec W, 40°30 arcsec S');
SELECT ST_FromLatLonText('30 arcseconds S, 15 arcseconds W');
SELECT ST_FromLatLonText('40°30′15 分 S, 79°15′30 分 W');
SELECT ST_FromLatLonText('40°30 segundos S, 79°15 segundos W');
SELECT ST_FromLatLonText('S40°30 unknown', 'W79°15 unknown');
SELECT ST_FromLatLonText('40°30′15″S 经, 79°15′30″W 纬');
WITH t AS (SELECT ST_Point(-79-15::float8/3600, -40-30::float8/3600, 4326) AS pt)
SELECT 'arc_units', ST_AsText(ST_FromLatLonText('40°30 arcminutes S, 79°15 arcminutes W')),
	ST_FromLatLonText('40°0′30 arcseconds S, 79°0′15 arcseconds W') = pt,
	ST_FromLatLonText('40°0 分 30 秒 S','79°0 分 15 秒 W') = pt,
	ST_FromLatLonText('79°0′15 秒 W, 40°0′30 秒 S') = pt FROM t;
WITH t AS (SELECT ST_Point(-79-15::float8/3600, -40-30::float8/3600, 4326) AS pt,
	'D°M′S segundos C' AS fmt)
SELECT 'literal_units', ST_FromLatLonText(ST_AsLatLonText(pt,fmt),format=>fmt) = pt
FROM t;
-- Separating one pair of fields does not disambiguate the other pair.
SELECT ST_FromLatLonText('030:0S 045:0W');
SELECT ST_FromLatLonText('30:0S','0045:0W');
SELECT ST_FromLatLonText('40°030.000S 79°015.000W');
SELECT ST_FromLatLonText('40°030.000S','79°015.000W');
SELECT ST_FromLatLonText('79°015.000W, 40°030.000S');
SELECT ST_FromLatLonText('40°0′030S 79°0′015W');
WITH samples(fmt,pt) AS (VALUES
	('DMM:SC', ST_Point(-0.75,-0.5,4326)),
	('D°MSS.SSSC', ST_Point(-79-15::float8/3600,-40-30::float8/3600,4326))),
rendered AS (SELECT fmt,pt,ST_AsLatLonText(pt,fmt) AS s FROM samples)
SELECT 'partial_compact',s,ST_FromLatLonText(s,format=>fmt) = pt,
	ST_FromLatLonText(split_part(s,' ',1),split_part(s,' ',2),fmt) = pt
FROM rendered ORDER BY fmt COLLATE "C";
SELECT 'labelled_padding', ST_AsText(ST_FromLatLonText('040°030′S 0079°015′W')),
	ST_AsText(ST_FromLatLonText('04:03S 005:06W'));

-- Check the actual seconds fields, independently of a parser round trip.
WITH t AS (SELECT ST_Point(40.125,31.125,4326) AS pt)
SELECT 'seconds_precision',
	ST_AsLatLonText(pt,'D-M-S.SSSSSSSS-C'),
	ST_AsLatLonText(pt,'D-M-S.SSSSSSSSSSSS-C'),
	ST_AsLatLonText(pt,NULL) IS NULL,
	ST_FromLatLonText(NULL,format=>'D-M-S.SSSSSSSSSS-C') IS NULL
FROM t;
