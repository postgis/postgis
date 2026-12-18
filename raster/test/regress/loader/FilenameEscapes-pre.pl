use strict;
use warnings;
use File::Copy qw(copy);
use File::Path qw(make_path);
use File::Spec;
use File::Temp qw(tempdir);

our ($DB, $OPT_SCHEMA, $TOP_SOURCEDIR);

my $tmpdir = tempdir('filename-escapes-XXXXXX',
	DIR => ($ENV{PGIS_REG_TMPDIR} || File::Spec->tmpdir()), CLEANUP => 1);
my $src_raster = File::Spec->catfile($TOP_SOURCEDIR, 'raster', 'test', 'regress', 'loader', 'testraster.tif');
my $is_windows = $^O =~ /^(?:MSWin32|msys|cygwin)$/i;

my ($input_path, $expected_name);
if ($is_windows)
{
	my $subdir = File::Spec->catdir($tmpdir, 'bostonaerials2008');
	make_path($subdir);
	$expected_name = "tile'1.tif";
	my $dest = File::Spec->catfile($subdir, $expected_name);
	copy($src_raster, $dest) or die "copy $src_raster to $dest failed: $!";
	$input_path = "$subdir\\$expected_name";
}
else
{
	$expected_name = "bostonaerials2008\\tile'1.tif";
	$input_path = File::Spec->catfile($tmpdir, $expected_name);
	copy($src_raster, $input_path) or die "copy $src_raster to $input_path failed: $!";
}

system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c',
	"DROP TABLE IF EXISTS $OPT_SCHEMA.o_4_loadedrast, $OPT_SCHEMA.o_2_loadedrast, $OPT_SCHEMA.loadedrast CASCADE") == 0
	or die "Could not clear loadedrast tables";

# Load with COPY (-Y), filename (-F), overviews (-l 2,4), index (-I), constraints (-C), no-tx (-e).
my $copy_sql = File::Spec->catfile($tmpdir, 'copy.sql');
open(my $loader_copy, '-|', raster2pgsql(),
	'-I', '-C', '-e', '-Y', '-F', '-s', '26986', '-t', '45x25', '-l', '2,4',
	$input_path, "$OPT_SCHEMA.loadedrast")
	or die "Could not start raster2pgsql (COPY): $!";
open(my $copy_out, '>', $copy_sql) or die "Could not write $copy_sql: $!";
print {$copy_out} $_ while <$loader_copy>;
close($loader_copy) or die "raster2pgsql (COPY) failed";
close($copy_out) or die "Could not finish $copy_sql: $!";
load_sql_file($copy_sql, 1) or die "Could not load $copy_sql";

# Append via INSERT to verify E'...' escaping of backslashes and quotes.
my $insert_sql = File::Spec->catfile($tmpdir, 'insert.sql');
open(my $loader_ins, '-|', raster2pgsql(),
	'-a', '-F', '-s', '26986', '-t', '45x25',
	$input_path, "$OPT_SCHEMA.loadedrast")
	or die "Could not start raster2pgsql (INSERT): $!";
open(my $ins_out, '>', $insert_sql) or die "Could not write $insert_sql: $!";
print {$ins_out} $_ while <$loader_ins>;
close($loader_ins) or die "raster2pgsql (INSERT) failed";
close($ins_out) or die "Could not finish $insert_sql: $!";
load_sql_file($insert_sql, 1) or die "Could not load $insert_sql";

for my $tbl ('loadedrast', 'o_2_loadedrast', 'o_4_loadedrast')
{
	open(my $chk, '-|', 'psql', '--no-psqlrc', '--quiet', '--tuples-only', '--no-align',
		'-d', $DB, '-c', "SELECT DISTINCT filename FROM $OPT_SCHEMA.$tbl")
		or die "Could not query $tbl: $!";
	my @vals = map { s/\r?\n\z//; $_ } <$chk>;
	close($chk) or die "psql query on $tbl failed";
	die "Unexpected filenames in $tbl: [@vals] (expected [$expected_name])"
		unless @vals == 1 && $vals[0] eq $expected_name;
}

1;
