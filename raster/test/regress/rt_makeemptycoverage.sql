-- make an empty coverage with equal tiles (all 5x5)
select '1', st_metadata(st_makeemptycoverage(5, 5, 10, 10, 0, 0, 1, -1, 0, 0, 0));
-- make an empty coverage with unequal coverage (4x4, 3x4, 4x3, 3x3)
select '2', st_metadata(st_makeemptycoverage(4, 4, 7, 7, 0, 0, 1, -1, 0, 0, 0));
-- make an empty coverage with equal coverage and scaled
select '3', st_metadata(st_makeemptycoverage(5, 5, 10, 10, 0, 0, 2, -2, 0, 0, 0));
-- make an empty coverage with unequal coverage and scaled
select '4', st_metadata(st_makeemptycoverage(6, 6, 10, 10, 0, 0, 3, -3, 0, 0, 0));
-- make an empty coverage with equal coverage and rotated
select '5', st_metadata(st_makeemptycoverage(5, 5, 10, 10, 0, 0, 0.707106781186548, -0.707106781186548, -0.707106781186548, -0.707106781186548, 0));
-- make an empty coverage with positive scaley and unequal coverage (4x4, 3x4, 4x3, 3x3; 49 px total)
select '6', st_metadata(st_makeemptycoverage(4, 4, 7, 7, 0, 0, 1, 1, 0, 0, 0));
-- make an empty coverage with negative scalex and unequal coverage
select '7', st_metadata(st_makeemptycoverage(4, 4, 7, 7, 0, 0, -1, -1, 0, 0, 0));
-- make an empty coverage with non-zero skew and unequal coverage
select '8', st_metadata(st_makeemptycoverage(4, 4, 7, 7, 37, 19, 1, -1, 0.125, -0.125, 4326));
-- verify edge tile sizes and origins across axis signs, skew, and dimensions
select '9', count(*),
	bool_and(
		st_upperleftx(tile) = 37 + ((ord - 1) % ((w + 3) / 4)) * 4 * sx + ((ord - 1) / ((w + 3) / 4)) * 4 * sk
		and st_upperlefty(tile) = 19 + ((ord - 1) / ((w + 3) / 4)) * 4 * sy - ((ord - 1) % ((w + 3) / 4)) * 4 * sk
		and st_width(tile) = least(4, w - ((ord - 1) % ((w + 3) / 4)) * 4)
		and st_height(tile) = least(4, h - ((ord - 1) / ((w + 3) / 4)) * 4)
		and st_srid(tile) = 4326
	)
from (values (1), (-1)) as a(sx)
cross join (values (1), (-1)) as b(sy)
cross join (values (0.::float8), (0.125::float8)) as c(sk)
cross join generate_series(1, 9) as d(w)
cross join generate_series(1, 9) as e(h)
cross join lateral st_makeemptycoverage(4, 4, w, h, 37, 19, sx, sy, sk, -sk, 4326) with ordinality as u(tile, ord);
