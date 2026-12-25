use strict;
use warnings;
use File::Copy qw(copy);
use File::Spec;
use File::Temp qw(tempdir);

our ($DB, $OPT_SCHEMA, $TOP_SOURCEDIR);

my $tmpdir = tempdir('metadata-multisource-XXXXXX',
	DIR => ($ENV{PGIS_REG_TMPDIR} || File::Spec->tmpdir()), CLEANUP => 1);
my $loader_dir = File::Spec->catdir($TOP_SOURCEDIR, 'raster', 'test', 'regress', 'loader');
my $src_raster = File::Spec->catfile($loader_dir, 'testraster.tif');
my $base_tif = File::Spec->catfile($tmpdir, 'base.tif');
copy($src_raster, $base_tif) or die "copy $src_raster to $base_tif failed: $!";

sub write_source_vrt
{
	my ($path, $source_name, $domain_tag) = @_;
	open(my $fh, '>', $path) or die "Could not write $path: $!";
	print {$fh} <<"XML";
<VRTDataset rasterXSize="90" rasterYSize="50">
  <Metadata>
    <MDI key="SOURCE">$source_name</MDI>
  </Metadata>
  <Metadata domain="CUSTOM_DOMAIN">
    <MDI key="DOMAIN_TAG">$domain_tag</MDI>
  </Metadata>
  <Metadata domain="XML:TEST" format="xml"><doc a="b">value</doc></Metadata>
  <Metadata domain="JSON:TEST" format="json">{"k":"a=b"}</Metadata>
  <GeoTransform>0, 1, 0, 0, 0, -1</GeoTransform>
  <VRTRasterBand dataType="Byte" band="1">
    <SimpleSource>
      <SourceFilename relativeToVRT="1">base.tif</SourceFilename>
      <SourceBand>1</SourceBand>
    </SimpleSource>
  </VRTRasterBand>
  <VRTRasterBand dataType="Byte" band="2">
    <SimpleSource>
      <SourceFilename relativeToVRT="1">base.tif</SourceFilename>
      <SourceBand>2</SourceBand>
    </SimpleSource>
  </VRTRasterBand>
  <VRTRasterBand dataType="Byte" band="3">
    <SimpleSource>
      <SourceFilename relativeToVRT="1">base.tif</SourceFilename>
      <SourceBand>3</SourceBand>
    </SimpleSource>
  </VRTRasterBand>
</VRTDataset>
XML
	close($fh) or die "Could not finish $path: $!";
}

my $vrt_a = File::Spec->catfile($tmpdir, 'source_a.vrt');
my $vrt_b = File::Spec->catfile($tmpdir, 'source_b.vrt');
write_source_vrt($vrt_a, 'alpha', 'tag-a');
write_source_vrt($vrt_b, 'beta', 'tag-b');

sub count_gist_indexes
{
	my ($schema, $tbl_expr) = @_;
	(my $escaped_schema = $schema) =~ s/'/''/g;
	my $sql = "SELECT count(*) FROM pg_index i "
		. "JOIN pg_class idx ON idx.oid = i.indexrelid "
		. "JOIN pg_am am ON am.oid = idx.relam "
		. "WHERE i.indrelid = to_regclass(quote_ident('$escaped_schema') || '.' || $tbl_expr) "
		. "AND am.amname = 'gist'";
	open(my $query, '-|', 'psql', '--no-psqlrc', '-Atq', '-d', $DB, '-c', $sql)
		or die "Could not query indexes: $!";
	my $count = <$query>;
	close($query) or die "Could not count indexes for $tbl_expr";
	return $count;
}

# A rejected command must fail before emitting SQL, including DROP with -d -e.
sub metadata_loader_sql
{
	my ($expected, @args) = @_;
	open(my $loader, '-|', raster2pgsql(), @args) or die "Could not start raster2pgsql: $!";
	my $sql = do { local $/; <$loader> };
	close($loader);
	my $status = $?;
	die "Expected raster2pgsql (@args) to exit $expected, got raw status $status"
		unless ($status & 127) == 0 && ($status >> 8) == $expected;
	die "Unexpected SQL for rejected command (@args): $sql" if $expected && length($sql);
	return $sql;
}

my $load = sub {
	my $sql = metadata_loader_sql(0, @_);
	my $path = File::Spec->catfile($tmpdir, 'metadata.sql');
	open(my $file, '>', $path) or die "Could not write $path: $!";
	print {$file} $sql;
	close($file) or die "Could not finish $path: $!";
	load_sql_file($path, 1) or die "Could not load SQL for (@_)";
	return $sql;
};

my @index_args = ('-I', '--if-not-exists', '-m', 'md');
my $load_indexed = sub {
	my ($target, @args) = @_;
	$load->(@args, @index_args, $vrt_a, $target);
};

# Reject metadata column collisions before emitting any SQL (even with -d -e).
my $prefix63 = 'a' x 63;
my @collision_cases = (
	['-d', '-e', '-F', '-f', 'filename', '-m', 'md'],
	['-d', '-e', '-n', 'rid', '-m', 'md'],
	['-d', '-e', '-f', 'ctid', '-m', 'md'],
	['-d', '-e', '-f', 'rid', '-m', 'md'],
	['-d', '-e', '-n', 'tableoid', '-m', 'md'],
	['-d', '-e', '-f', '', '-m', 'md'],
	['-d', '-e', '-n', '', '-m', 'md'],
	['-d', '-e', '-m', 'rast'],
	['-d', '-e', '-m', 'RAST'],
	['-d', '-e', '-m', 'rid'],
	['-d', '-e', '-m', 'RID'],
	['-d', '-e', '-F', '-m', 'filename'],
	['-d', '-e', '-F', '-m', 'FILENAME'],
	['-d', '-e', '-f', 'metadata'],
	['-d', '-e', '-F', '-n', 'metadata'],
	['-d', '-e', '-f', 'custom_r', '-m', 'custom_r'],
	['-d', '-e', '-n', 'custom_f', '-m', 'custom_f'],
	['-d', '-e', '-f', "${prefix63}_r", '-m', "${prefix63}_m"],
	['-d', '-e', '-n', "${prefix63}_f", '-m', "${prefix63}_m"],
	['-d', '-e', '-m', 'ctid'],
	['-d', '-e', '-m', 'CTID'],
	['-d', '-e', '-m', 'xmin'],
	['-d', '-e', '-m', 'xmax'],
	['-d', '-e', '-m', 'cmin'],
	['-d', '-e', '-m', 'cmax'],
	['-d', '-e', '-m', 'tableoid'],
	['-d', '-e', '--file-id', '1', '-m', 'file_id'],
	['-p', '-I', '--if-not-exists', '-l', '2,2', '-m', 'md'],
	['-p', '-I', '--if-not-exists', '-l', '2,4,2', '-m', 'md'],
);
for my $args (@collision_cases)
{
	metadata_loader_sql(1, @$args, $vrt_a, "$OPT_SCHEMA.loadedrast");
}
# A 63-byte prefix shared by the base and its overview would mix their tiles.
metadata_loader_sql(1, '-d', '-e', '-l', '2', '-m', 'md', $vrt_a, "$OPT_SCHEMA." . ('o_2_' x 16));

unless ($^O =~ /^(?:MSWin32|msys|cygwin)$/i)
{
	# 62 ASCII bytes + 'e-acute' (64 UTF-8 bytes) and + CJK char (65 UTF-8 bytes)
	# both truncate to the same 62-byte identifier on a UTF-8 server, whether
	# PGCLIENTENCODING is UTF8, explicitly SQL_ASCII, or unset.
	my $prefix62 = 'b' x 62;
	my $prefix61 = 'c' x 61;
	my @utf8_cases = (
		['-d', '-e', '-f', "${prefix62}\xc3\xa9", '-m', "${prefix62}\xe4\xb8\xad"],
		['-d', '-e', '-f', "${prefix61}\xe4\xb8\xad", '-m', $prefix61],
	);
	for my $enc ('UTF8', 'SQL_ASCII', undef)
	{
		local $ENV{PGCLIENTENCODING};
		if (defined $enc)
		{
			$ENV{PGCLIENTENCODING} = $enc;
		}
		else
		{
			delete $ENV{PGCLIENTENCODING};
		}
		for my $args (@utf8_cases)
		{
			metadata_loader_sql(1, @$args, $vrt_a, "$OPT_SCHEMA.loadedrast");
		}
	}

	# Two SJIS spellings of U+2160 collide on a UTF-8 server without clipping.
	{
		local $ENV{PGCLIENTENCODING} = 'SJIS';
		metadata_loader_sql(1, '-d', '-e', '-f', "\x87\x54", '-m', "\xfa\x4a", $vrt_a, "$OPT_SCHEMA.loadedrast");
		metadata_loader_sql(0, '-p', '-f', "\x87\x54", '-m', "\x87\x55", $vrt_a, "$OPT_SCHEMA.loadedrast");
	}

	# A JIS X 0213 character can expand to four bytes (U+2000B).
	# The distinct suffixes here both fall beyond the server's 63-byte limit.
	for my $test (['SHIFT_JIS_2004', "\x87\xa0", "\x83\x41"],
	              ['EUC_JIS_2004', "\xae\xa2", "\xa5\xa2"])
	{
		my ($encoding, $char, $short) = @$test;
		local $ENV{PGCLIENTENCODING} = $encoding;
		my $prefix = ($char x 15) . 'abc';
		metadata_loader_sql(1, '-d', '-e', '-f', $prefix . 'x', '-m', $prefix . 'y',
			$vrt_a, "$OPT_SCHEMA.loadedrast");
		my $sql = metadata_loader_sql(0, '-d', '-e', @index_args, $vrt_a, "$OPT_SCHEMA.$short");
		die "No index for short $encoding table" unless $sql =~ /CREATE INDEX/;
	}

	# 21 WIN1251 Cyrillic letters (42 UTF-8 bytes) + distinct ASCII suffixes
	# are valid 44-byte UTF-8 identifiers and must not be rejected as colliding.
	{
		my $win1251_21 = "\xc0" x 21;
		local $ENV{PGCLIENTENCODING} = 'WIN1251';
		my $sql = metadata_loader_sql(0, '-c', '-f', "${win1251_21}_a", '-m', "${win1251_21}_b",
			$vrt_a, "$OPT_SCHEMA.loadedrast");
		die "Missing CREATE TABLE for distinct WIN1251 names" unless $sql =~ /CREATE TABLE/;
	}

	# 31 LATIN1 'e-acute' bytes (62 UTF-8 bytes) + 'a' reach PostgreSQL's
	# 63-byte identifier limit in a UTF-8 server database.
	my $latin1_prefix = "\xe9" x 31;
	my @latin1_args = ('-d', '-e', '-f', "${latin1_prefix}ab", '-m', "${latin1_prefix}ac");
	local $ENV{PGCLIENTENCODING} = 'LATIN1';
	metadata_loader_sql(1, @latin1_args, $vrt_a, "$OPT_SCHEMA.loadedrast");
}

system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
	"DROP TABLE IF EXISTS $OPT_SCHEMA.o_2_loadedrast, $OPT_SCHEMA.loadedrast CASCADE") == 0
	or die "Could not clear loadedrast tables";

# Two 90x50 sources, 15x15 tiles (24 base tiles, 6 overview tiles per source),
# COPY batch size 5 (4 full + 1 partial base batch; 1 full + 1 partial overview batch).
$load->('-c', '-F', '-m', 'md', '--file-id', '10', '-t', '15x15', '--copy=5',
	'-l', '2', $vrt_a, $vrt_b, "$OPT_SCHEMA.loadedrast");

# The second source has fewer bands and a different set of domains.
my $domains = File::Spec->catfile($loader_dir, 'MetadataDomains.vrt');
$load->('-c', '-k', '--metadata-column', 'md', $base_tif, $domains, "$OPT_SCHEMA.metadata_mixed");

# Load the same UTF-8 metadata through INSERT and COPY under each client encoding.
my $mode = '-c';
for my $encoding ('UTF8', 'LATIN1', 'SQL_ASCII')
{
	local $ENV{PGCLIENTENCODING} = $encoding;
	for my $method ([], ['-Y'])
	{
		my $sql = $load->($mode, @$method, '-k', '-m', 'gdal_metadata', $domains, "$OPT_SCHEMA.metadata_domains");
		die "Non-ASCII metadata SQL for $encoding" if $sql =~ /[^\x00-\x7f]/;
		# jsonb would hide a duplicate key even if the loader emitted both values.
		my $date_keys = () = $sql =~ /"EXIF_DateTimeOriginal"\s*:/g;
		die "Expected one EXIF_DateTimeOriginal key for $encoding, got $date_keys" unless $date_keys == 1;
		$mode = '-a';
	}
}

my @layouts = map { File::Spec->catfile($loader_dir, $_) }
	qw(Metadata.tif MetadataJPEG.jpg MetadataCollisionDefault.vrt MetadataCollisionExif.vrt MetadataRawFlattenable.vrt);
$load->('-c', '-k', '-F', '-m', 'gdal_metadata', @layouts, "$OPT_SCHEMA.metadata_layouts");

# Verify 63-byte table names still create GiST indexes under -I --if-not-exists.
my $long_tbl = 't' x 63;
my $gist_tbl = ('u' x 53) . '_rast_gist';
for my $tbl ($long_tbl, $gist_tbl)
{
	system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
		"DROP TABLE IF EXISTS $OPT_SCHEMA.$tbl CASCADE") == 0
		or die "Could not clear $tbl";
	$load_indexed->("$OPT_SCHEMA.$tbl", '-c');
}
# Check the initial 63-byte table before the truncation/append test drops it.
my $long_tbl_count = count_gist_indexes($OPT_SCHEMA, "quote_ident(repeat('t', 63))");
die "Expected 1 GiST index on initial 63-byte table, got: $long_tbl_count"
	unless defined $long_tbl_count && $long_tbl_count =~ /^1\s*$/;

# Verify base and overview tables sharing a long prefix both receive GiST indexes.
my $ov_base = 'o_2_' x 14;
my $ov_child = "o_2_$ov_base";
system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
	"DROP TABLE IF EXISTS $OPT_SCHEMA.$ov_child, $OPT_SCHEMA.$ov_base CASCADE") == 0
	or die "Could not clear $ov_base tables";
$load_indexed->("$OPT_SCHEMA.$ov_base", '-c', '-l', '2');

# Verify 54-char ASCII table with a pre-existing legacy truncated index
# (<tbl>_rast_gis) does not gain a duplicate GiST index under -I --if-not-exists.
my $legacy_tbl = 't' x 54;
my $legacy_idx = "${legacy_tbl}_rast_gis";
system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
	"DROP TABLE IF EXISTS $OPT_SCHEMA.$legacy_tbl CASCADE; " .
	"CREATE TABLE $OPT_SCHEMA.$legacy_tbl (rid serial PRIMARY KEY, rast raster, md jsonb); " .
	"CREATE INDEX $legacy_idx ON $OPT_SCHEMA.$legacy_tbl USING gist (st_convexhull(rast));") == 0
	or die "Could not prepare $legacy_tbl with legacy index";
$load_indexed->("$OPT_SCHEMA.$legacy_tbl", '-a');

# Verify creating a 64-byte table and appending via its stored 63-byte name
# reuse the exact same fallback GiST index name (count=1).
my $trunc_tbl_64 = ('t' x 63) . 'a';
my $trunc_tbl_63 = 't' x 63;
system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
	"DROP TABLE IF EXISTS $OPT_SCHEMA.$trunc_tbl_63 CASCADE") == 0
	or die "Could not clear $trunc_tbl_63";
$load_indexed->("$OPT_SCHEMA.$trunc_tbl_64", '-c');
$load_indexed->("$OPT_SCHEMA.$trunc_tbl_63", '-a');

# Verify a base index name that would truncate onto an overview table created
# in the same invocation still gets a distinct GiST index on both tables.
my $ov_collide_base = ('o_2_' x 14) . 'o_2';
my $ov_collide_child = "o_2_$ov_collide_base";
system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
	"DROP TABLE IF EXISTS $OPT_SCHEMA.$ov_collide_child, $OPT_SCHEMA.$ov_collide_base CASCADE") == 0
	or die "Could not clear $ov_collide_base tables";
$load_indexed->("$OPT_SCHEMA.$ov_collide_base", '-c', '-f', 'o_2', '-l', '2');

# Verify base and overview generated GiST index names that would truncate to
# the same 63 bytes still produce distinct GiST indexes on both tables.
# Use a fresh test-owned schema so the earlier ov_collide table (which shares
# the exact same 63-byte name) cannot shadow the base legacy index name, and
# never drop any pre-existing schema when running under --nocreate.
my $ov_idx_schema = sprintf('postgis_ov_idx_collide_%d_%08x', $$, int(rand(0xFFFFFFFF)));
my $ov_idx_collide_base = ('o_2_' x 13) . 'o_2';
my $ov_idx_collide_child = "o_2_$ov_idx_collide_base";
system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
	"CREATE SCHEMA $ov_idx_schema;") == 0
	or die "Could not create $ov_idx_schema";
eval {
	$load_indexed->("$ov_idx_schema.$ov_idx_collide_base", '-c', '-f', 'o_2_o_2', '-l', '2');
	for my $pair (['base', $ov_idx_collide_base], ['overview', $ov_idx_collide_child])
	{
		my ($kind, $tbl) = @$pair;
		my $cnt = count_gist_indexes($ov_idx_schema, "quote_ident('$tbl')");
		die "Expected 1 GiST index on $kind $tbl, got: $cnt"
			unless defined $cnt && $cnt =~ /^1\s*$/;
	}

	# The legacy name clips onto the table. Neither a partial index nor
	# a different GiST expression at a fallback name can serve the loader.
	my $target = "$ov_idx_schema.$long_tbl";
	my $partial = 'gist_1_' . ('t' x 56);
	my $other = 'gist_2_' . ('t' x 56);
	system('psql', '-Xq', '-v', 'ON_ERROR_STOP=1', '-d', $DB, '-c',
		"CREATE TABLE $target (rid serial PRIMARY KEY, rast raster, md jsonb);
		 CREATE INDEX $partial ON $target USING gist (st_convexhull(rast)) WHERE false;
		 CREATE INDEX $other ON $target USING gist (st_envelope(rast));") == 0
		or die "Could not set up the conflicting GiST indexes";
	$load_indexed->($target, '-a') for 1..2;
	system('psql', '-Xq', '-d', $DB, '-c',
		"DROP INDEX $ov_idx_schema.$partial, $ov_idx_schema.$other") == 0
		or die "Could not remove the conflicting GiST indexes";
	my $remaining = count_gist_indexes($ov_idx_schema, "quote_ident('$long_tbl')");
	die "Expected one usable GiST after two appends, got: $remaining"
		unless defined $remaining && $remaining =~ /^1\s*$/;

	# Releasing earlier fallback names must not create a duplicate on append.
	$load_indexed->($target, '-a');
	$remaining = count_gist_indexes($ov_idx_schema, "quote_ident('$long_tbl')");
	die "Expected one usable GiST after releasing conflicting names, got: $remaining"
		unless defined $remaining && $remaining =~ /^1\s*$/;

	# Neither a partial index nor the ND operator class covers a 2D lookup.
	my $photo = "$ov_idx_schema.photo";
	system('psql', '-Xq', '-v', 'ON_ERROR_STOP=1', '-d', $DB, '-c',
		"CREATE TABLE $photo (rid serial PRIMARY KEY, rast raster, md jsonb);
		 CREATE INDEX photo_rast_gist ON $photo USING gist (st_convexhull(rast)) WHERE false;
		 CREATE INDEX photo_nd ON $photo USING gist (st_convexhull(rast) gist_geometry_ops_nd);") == 0
		or die "Could not create the conflicting GiST indexes";
	$load_indexed->($photo, '-a') for 1..2;
	system('psql', '-Xq', '-d', $DB, '-c',
		"DROP INDEX $ov_idx_schema.photo_rast_gist, $ov_idx_schema.photo_nd") == 0
		or die "Could not remove the conflicting GiST indexes";
	my $usable = count_gist_indexes($ov_idx_schema, "quote_ident('photo')");
	die "Expected one usable GiST after two appends to photo, got: $usable"
		unless defined $usable && $usable =~ /^1\s*$/;

	# Replacing photo leaves an unrelated relation with the preferred name.
	system('psql', '-Xq', '-v', 'ON_ERROR_STOP=1', '-d', $DB, '-c',
		"CREATE TABLE $ov_idx_schema.photo_rast_gist (other int)") == 0
		or die "Could not occupy the preferred index name";
	$load_indexed->($photo, '-d');
	$usable = count_gist_indexes($ov_idx_schema, "quote_ident('photo')");
	die "Expected a GiST after replacing photo, got: $usable"
		unless defined $usable && $usable =~ /^1\s*$/;
	1;
};
my $ov_idx_err = $@;
my $ov_idx_drop_rc = system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
	"DROP SCHEMA IF EXISTS $ov_idx_schema CASCADE;");
die $ov_idx_err if $ov_idx_err;
die "Could not drop $ov_idx_schema" unless $ov_idx_drop_rc == 0;

# Verify 58-char ASCII table with -f pkey still creates a GiST index distinct
# from PostgreSQL's auto-generated <table>_pkey index.
my $pkey_tbl = 'p' x 58;
system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
	"DROP TABLE IF EXISTS $OPT_SCHEMA.$pkey_tbl CASCADE") == 0
	or die "Could not clear $pkey_tbl";
$load_indexed->("$OPT_SCHEMA.$pkey_tbl", '-c', '-f', 'pkey');

unless ($^O =~ /^(?:MSWin32|msys|cygwin)$/i)
{
	# 31 LATIN1 'e-acute' bytes + 'a' occupy 32 client bytes and 63 UTF-8
	# server bytes. Verify creating under LATIN1 and appending under UTF-8
	# both emit the exact same canonical fallback GiST index name (count=1).
	my $latin1_tbl = ("\xe9" x 31) . 'a';
	my $latin1_utf8 = ("\xc3\xa9" x 31) . 'a';
	system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
		"DROP TABLE IF EXISTS $OPT_SCHEMA.\"$latin1_utf8\" CASCADE") == 0
		or die "Could not clear LATIN1 table";
	{
		local $ENV{PGCLIENTENCODING} = 'LATIN1';
		$load_indexed->("$OPT_SCHEMA.$latin1_tbl", '-c');
	}
	{
		local $ENV{PGCLIENTENCODING} = 'UTF8';
		$load_indexed->("$OPT_SCHEMA.$latin1_utf8", '-a');
	}
	my $l1_count = count_gist_indexes($OPT_SCHEMA, "quote_ident(repeat(chr(233), 31) || 'a')");
	die "Expected 1 GiST index on LATIN1+UTF8 63-UTF8-byte table, got: $l1_count"
		unless defined $l1_count && $l1_count =~ /^1\s*$/;
	system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
		"DROP TABLE IF EXISTS $OPT_SCHEMA.\"$latin1_utf8\" CASCADE") == 0
		or die "Could not drop LATIN1 table";

	# LATIN1 base and its truncated overview must retain separate indexes,
	# including when appended through the UTF-8 spelling of the same base.
	my $ov_latin1 = "\xe9" x 30;
	my $ov_utf8 = "\xc3\xa9" x 30;
	my $ov_stored = "o_2_" . ("\xc3\xa9" x 29);
	system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
		"DROP TABLE IF EXISTS $OPT_SCHEMA.\"$ov_stored\", $OPT_SCHEMA.\"$ov_utf8\" CASCADE") == 0
		or die "Could not clear LATIN1 overview tables";
	for my $phase (['LATIN1', '-c', $ov_latin1], ['UTF8', '-a', $ov_utf8])
	{
		my ($encoding, $mode, $table) = @$phase;
		local $ENV{PGCLIENTENCODING} = $encoding;
		$load_indexed->("$OPT_SCHEMA.$table", $mode, '-l', '2');
		for my $expr ("quote_ident(repeat(chr(233), 30))",
			"quote_ident('o_2_' || repeat(chr(233), 29))")
		{
			my $count = count_gist_indexes($OPT_SCHEMA, $expr);
			die "Expected one GiST after $encoding for $expr, got: $count"
				unless defined $count && $count =~ /^1\s*$/;
		}
	}
	system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
		"DROP TABLE IF EXISTS $OPT_SCHEMA.\"$ov_stored\", $OPT_SCHEMA.\"$ov_utf8\" CASCADE") == 0
		or die "Could not drop LATIN1 overview tables";

	# Non-UTF-8 identifiers that exceed 63 bytes only after UTF-8 expansion
	# must preserve legacy <table>_rast_gist names so existing LATIN1 indexes
	# are reused on append and distinct 33-byte names stay distinct.
	{
		local $ENV{PGCLIENTENCODING} = 'LATIN1';
		for my $suffix ('', 'a', 'b')
		{
			my $table = ("\xe9" x 32) . $suffix;
			my $sql = metadata_loader_sql(0, $suffix ? '-p' : '-a', @index_args,
				$vrt_a, "$OPT_SCHEMA.$table");
			die "Missing legacy GiST name for LATIN1 table with suffix '$suffix'"
				unless $sql =~ /CREATE INDEX IF NOT EXISTS "([^"]+)"/ && $1 eq "${table}_rast_gist";
		}

		# Test 58 bytes in either encoding. Check the index actually created
		# by PostgreSQL, since the loader cannot tell which name will clip.
		for my $n (56, 57)
		{
			my $tbl = ('p' x $n) . "\xe9";
			my $drop = "DROP TABLE IF EXISTS $OPT_SCHEMA.\"$tbl\" CASCADE";
			system('psql', '-Xq', '-d', $DB, '-c', $drop) == 0 or die "Could not clear $tbl";
			$load_indexed->("$OPT_SCHEMA.$tbl", '-c', '-f', 'pkey');
			my $cnt = count_gist_indexes($OPT_SCHEMA, "quote_ident(repeat('p', $n) || chr(233))");
			die "Expected one GiST for LATIN1 table $tbl" unless defined $cnt && $cnt =~ /^1\s*$/;
			system('psql', '-Xq', '-d', $DB, '-c', $drop) == 0 or die "Could not drop $tbl";
		}
	}

	# 32 UTF-8 'e-acute' chars (64 bytes) truncate to 31 chars (62 bytes).
	# Verify creating with 32 chars and appending via the stored 31-char name
	# both select the same GiST index name (count=1).
	my $utf8_32 = "\xc3\xa9" x 32;
	my $utf8_31 = "\xc3\xa9" x 31;
	system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
		"DROP TABLE IF EXISTS $OPT_SCHEMA.\"$utf8_31\" CASCADE") == 0
		or die "Could not clear UTF-8 31-char table";
	{
		local $ENV{PGCLIENTENCODING} = 'UTF8';
		$load_indexed->("$OPT_SCHEMA.$utf8_32", '-c');
		$load_indexed->("$OPT_SCHEMA.$utf8_31", '-a');
	}
	my $u31_count = count_gist_indexes($OPT_SCHEMA, "quote_ident(repeat(chr(233), 31))");
	die "Expected 1 GiST index on UTF-8 32->31 'e-acute' table, got: $u31_count"
		unless defined $u31_count && $u31_count =~ /^1\s*$/;
	system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
		"DROP TABLE IF EXISTS $OPT_SCHEMA.\"$utf8_31\" CASCADE") == 0
		or die "Could not drop UTF-8 31-char table";
}

# Verify default metadata column behavior on table creation vs opt-outs and append.
for my $tbl (qw(metadata_default_c metadata_no_md metadata_fast metadata_legacy_no_md))
{
	system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
		"DROP TABLE IF EXISTS $OPT_SCHEMA.$tbl CASCADE") == 0
		or die "Could not clear $tbl";
}
# Default -c creates metadata jsonb and populates it.
$load->('-c', $vrt_a, "$OPT_SCHEMA.metadata_default_c");
# -a without -m omits metadata column (leaves NULL on table with metadata).
$load->('-a', $vrt_b, "$OPT_SCHEMA.metadata_default_c");
# -a without -m also works on a legacy table lacking a metadata column.
system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
	"CREATE TABLE $OPT_SCHEMA.metadata_legacy_no_md (rid serial PRIMARY KEY, rast raster)") == 0
	or die "Could not create metadata_legacy_no_md";
$load->('-a', $vrt_a, "$OPT_SCHEMA.metadata_legacy_no_md");
# --no-metadata omits metadata column on -c (and overrides an earlier -m).
$load->('-c', '-m', 'custom_md', '--no-metadata', $vrt_a, "$OPT_SCHEMA.metadata_no_md");
# --fast omits default metadata column on -c.
$load->('-c', '--fast', $vrt_a, "$OPT_SCHEMA.metadata_fast");
# Check SQL for -d, -p, --no-metadata, --fast, and explicit -m with --fast or -a.
my $def_d_sql = metadata_loader_sql(0, '-d', $vrt_a, "$OPT_SCHEMA.t_def");
die "Expected default metadata column for -d" unless $def_d_sql =~ /"metadata" jsonb/;
my $def_p_sql = metadata_loader_sql(0, '-p', $vrt_a, "$OPT_SCHEMA.t_def");
die "Expected default metadata column for -p" unless $def_p_sql =~ /"metadata" jsonb/;
my $no_md_d_sql = metadata_loader_sql(0, '-d', '--no-metadata', $vrt_a, "$OPT_SCHEMA.t_def");
die "Unexpected metadata column for -d --no-metadata" if $no_md_d_sql =~ /jsonb/;
my $fast_p_sql = metadata_loader_sql(0, '-p', '--fast', $vrt_a, "$OPT_SCHEMA.t_def");
die "Unexpected metadata column for -p --fast" if $fast_p_sql =~ /jsonb/;
my $fast_m_sql = metadata_loader_sql(0, '-c', '--fast', '-m', 'custom_md', $vrt_a, "$OPT_SCHEMA.t_def");
die "Expected custom_md column for -c --fast -m custom_md" unless $fast_m_sql =~ /"custom_md" jsonb/;
my $append_m_sql = metadata_loader_sql(0, '-a', '-m', 'custom_md', $vrt_a, "$OPT_SCHEMA.t_def");
die "Expected custom_md column for -a -m custom_md" unless $append_m_sql =~ /"custom_md"/;

1;
