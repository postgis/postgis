use strict;
use warnings;
use File::Spec;
use File::Temp qw(tempdir);

our ($DB, $OPT_SCHEMA, $TOP_SOURCEDIR);

my $tmpdir = tempdir('multibyte-names-XXXXXX',
	DIR => ($ENV{PGIS_REG_TMPDIR} || File::Spec->tmpdir()), CLEANUP => 1);
my $sql = File::Spec->catfile($tmpdir, 'multibyte-names.sql');
my $raster = File::Spec->catfile($TOP_SOURCEDIR, 'raster', 'test', 'regress', 'loader', 'testraster.tif');
my $identifier = "R\x83A\x83\x5c";
system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c', 'DROP TABLE IF EXISTS loadedrast') == 0
	or die "Could not clear loadedrast";

if ($^O =~ /^(?:MSWin32|msys|cygwin)$/i)
{
	# Windows process arguments use the system code page, not PGCLIENTENCODING.
	# Test these SJIS bytes in the CUnit helper instead of mis-testing argv conversion.
	print "SKIP: raster2pgsql SJIS identifier argv case; covered by raster CUnit\n";
	open(my $out, '>', $sql) or die "Could not write $sql: $!";
	print {$out} "CREATE TABLE loadedrast (\"r\x83A\x83\x5c\" integer);\n";
	close($out) or die "Could not finish writing $sql: $!";
	local $ENV{PGCLIENTENCODING} = 'SJIS';
	load_sql_file($sql, 1) or die "Could not create loadedrast";
	return 1;
}

my $loader;
{
	local $ENV{PGCLIENTENCODING} = 'SJIS';
	open($loader, '-|', raster2pgsql(), '-C', '-f', $identifier, $raster,
		"$OPT_SCHEMA.loadedrast") or die "Could not start raster2pgsql: $!";
}
open(my $out, '>', $sql) or die "Could not write $sql: $!";
print {$out} $_ while <$loader>;
close($loader) or die "raster2pgsql failed";
close($out) or die "Could not finish writing $sql: $!";
{
	local $ENV{PGCLIENTENCODING} = 'SJIS';
	load_sql_file($sql, 1) or die "Could not load $sql";
}

1;
