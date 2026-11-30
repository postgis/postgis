use strict;
use warnings;
use File::Spec;
use File::Temp qw(tempdir);
use IPC::Open3;
use Symbol qw(gensym);

our ($DB, $OPT_SCHEMA);
local $ENV{PGCLIENTENCODING} = 'UTF8';
my $windows = $^O =~ /^(?:MSWin32|msys|cygwin)$/i;
my $dir = tempdir('multibyte-names-XXXXXX',
    DIR => ($ENV{PGIS_REG_TMPDIR} || File::Spec->tmpdir()), CLEANUP => 1);
my $shape = File::Spec->catfile($dir, 'data');
my $table = 'multibyte_names_' . $$;
my $create_sql = File::Spec->catfile($dir, 'create.sql');
open(my $create, '>', $create_sql) or die "Could not write $create_sql: $!";
print {$create} qq{CREATE TABLE "$table" AS
SELECT 7 AS "1234567_01", 8 AS "12345678", 9 AS "12345678列",
    ${OPT_SCHEMA}.ST_Point(1, 2) AS geom;\n};
close($create) or die "Could not finish writing $create_sql: $!";
load_sql_file($create_sql, 1) or die "Could not create $table";

system(pgsql2shp(), '-f', $shape, $DB, "$OPT_SCHEMA.$table") == 0
    or die "Could not dump multibyte names";

open(my $dbf, '<:raw', "$shape.dbf") or die "Could not read $shape.dbf: $!";
read($dbf, my $header, 32) == 32 or die "Short DBF header";
my $record_count = unpack('V', substr($header, 4, 4));
my $header_length = unpack('v', substr($header, 8, 2));
my $record_length = unpack('v', substr($header, 10, 2));
my @fields;
for (my $offset = 32; $offset < $header_length - 1; $offset += 32)
{
    seek($dbf, $offset, 0) or die "Could not seek DBF field descriptor";
    read($dbf, my $descriptor, 32) == 32 or die "Short DBF field descriptor";
    my $name = substr($descriptor, 0, 11);
    $name =~ s/\0.*//s;
    push @fields, [$name, unpack('C', substr($descriptor, 16, 1))];
}
die "Unexpected DBF names: " . join(',', map { $_->[0] } @fields)
    unless join(',', map { $_->[0] } @fields) eq '1234567_01,12345678,1234567_02';
die "Expected one DBF record" unless $record_count == 1;
seek($dbf, $header_length, 0) or die "Could not seek DBF record";
read($dbf, my $record, $record_length) == $record_length or die "Short DBF record";
my $value_offset = 1;
for my $index (0 .. 2)
{
    my $width = $fields[$index][1];
    my $expected = 7 + $index;
    my $value = substr($record, $value_offset, $width);
    $value =~ s/^\s+|\s+$//g;
    die "Unexpected DBF value $value (expected $expected)" unless $value eq $expected;
    $value_offset += $width;
}
close($dbf);
system('psql', '--no-psqlrc', '--quiet', '-d', $DB, '-c', "DROP TABLE $OPT_SCHEMA.\"$table\"") == 0
    or die "Could not drop $table";

my $collision_query = 'SELECT ' . join(', ', map { "$_ AS \"abcdefghij_$_\"" } 1 .. 102);
my $stderr = gensym;
my $pid = open3(undef, my $stdout, $stderr, pgsql2shp(), '-f',
    File::Spec->catfile($dir, 'collision'), $DB, $collision_query);
local $/;
my $output = <$stdout> // '';
my $errors = <$stderr> // '';
waitpid($pid, 0);
die "Expected DBF name exhaustion to fail" if $? == 0;
die "Missing unique-name error: $output$errors"
    unless "$output$errors" =~ /Unable to generate a unique DBF field name/;

my $sql = File::Spec->catfile($dir, 'import.sql');
foreach my $mode ([$windows ? 'folded_import' : 'Foldßİ列'],
                  [$windows ? 'literal_import' : 'Literalßİ列', '-k'])
{
    my ($table, @opts) = @$mode;
    open(my $loader, '-|', shp2pgsql(), '-W', 'UTF-8', @opts, "$shape.shp",
        "$OPT_SCHEMA.$table") or die "Could not start shp2pgsql: $!";
    open(my $out, '>', $sql) or die "Could not write $sql: $!";
    print {$out} $_ while <$loader>;
    close($loader) or die "Could not import $shape";
    close($out) or die "Could not finish writing $sql: $!";
    load_sql_file($sql, 1) or die "Could not load $sql";
}

if ($windows)
{
    # Windows argv uses the system code page, so rename through UTF-8 SQL instead.
    print "SKIP: shp2pgsql multibyte table-name argv case; SQL names remain covered\n";
    open(my $rename, '>', $sql) or die "Could not write $sql: $!";
    print {$rename} qq{ALTER TABLE $OPT_SCHEMA.folded_import RENAME TO "foldßİ列";\n};
    print {$rename} qq{ALTER TABLE $OPT_SCHEMA.literal_import RENAME TO "Literalßİ列";\n};
    close($rename) or die "Could not finish writing $sql: $!";
    load_sql_file($sql, 1) or die "Could not rename imported tables";
}

1;
