use strict;
use warnings;
use File::Spec;
use File::Temp qw(tempdir);

our $DB;
my $work = tempdir('restore-filters-XXXXXX',
    DIR => ($ENV{PGIS_REG_TMPDIR} || File::Spec->tmpdir()), CLEANUP => 1);
my $archive = File::Spec->catfile($work, 'source archive.dump');
my $inserts = File::Spec->catfile($work, 'INSERT archive.dump');
my $list = File::Spec->catfile($work, 'selected entries.list');
my $script = File::Spec->catfile($work, 'replay.sql');
my $postgis_restore = postgis_restore();
my $message = <<'TEXT';
start; quote's and a backslash \
-- A line of text
SET search_path = xyz;
-- Data for Name: spatial_ref_sys; Type: TABLE DATA; Schema: Map Tools; Owner: ignored
end
TEXT

# An application table with the same name must retain its own CHECK.
# Discover the real installation even when the selection excludes it.
system('psql', '-Xq', '-v', 'ON_ERROR_STOP=1', '-d', $DB, '-c', q{
    CREATE SCHEMA "Map data";
    CREATE TABLE "Map data".spatial_ref_sys (srid int PRIMARY KEY CHECK (srid > 5));
    INSERT INTO "Map data".spatial_ref_sys VALUES (87);
}) == 0 or die 'Could not prepare the application table';
system('pg_dump', '-Fc', '-f', $archive, $DB) == 0 or die 'Could not dump the installation';
system('psql', '-Xq', '-v', 'ON_ERROR_STOP=1', '-d', $DB, '-c',
    'TRUNCATE "Map data".spatial_ref_sys') == 0 or die 'Could not prepare the application target';
generate_restore_sql($archive, '--', '-a1', '-n', 'Map data');
load_sql_file($script, 1) or die 'Could not restore application data';

# Model a hard upgrade in a separate schema. The old and new catalogs
# overlap at SRID 1. Only the source contains the custom SRID 2.
system('psql', '-Xq', '-v', 'ON_ERROR_STOP=1', '-d', $DB, '-c', q{
    CREATE SCHEMA "Map Tools";
    CREATE TABLE "Map Tools".spatial_ref_sys (
        srid int PRIMARY KEY CHECK (srid > 0),
        auth_name text, auth_srid int, srtext text, proj4text text
    );
    INSERT INTO "Map Tools".spatial_ref_sys VALUES (1, 'old'), (2, 'custom');
    CREATE TABLE "Map Tools".roads (name text);
    INSERT INTO "Map Tools".roads VALUES ('SET search_path = xyz;'), ('-- comment');
    CREATE TABLE "Map Tools".omitted (id int);
    INSERT INTO "Map Tools".omitted VALUES (7);
}) == 0 or die 'Could not prepare the source tables';
system('psql', '-Xq', '-v', 'ON_ERROR_STOP=1', '-d', $DB, '-c', qq{
    CREATE TABLE "Map Tools".messages (value text);
    INSERT INTO "Map Tools".messages VALUES (\$msg\$$message\$msg\$);
    CREATE TABLE "Map Tools".expected_messages AS TABLE "Map Tools".messages;
}) == 0 or die 'Could not prepare the INSERT fixture';

system('pg_dump', '-Fc', '-n', '"Map Tools"', '-f', $archive, $DB) == 0
    or die 'Could not dump the source tables';
system('pg_dump', '-Fc', '--column-inserts', '-t', '"Map Tools".messages', '-f', $inserts, $DB) == 0
    or die 'Could not dump the INSERT fixture';
system('psql', '-Xq', '-v', 'ON_ERROR_STOP=1', '-d', $DB, '-c', q{
    TRUNCATE "Map Tools".spatial_ref_sys, "Map Tools".roads, "Map Tools".omitted, "Map Tools".messages;
    INSERT INTO "Map Tools".spatial_ref_sys VALUES (1, 'new'), (3, 'local');
}) == 0 or die 'Could not prepare the target tables';

sub generate_restore_sql {
    my (@args) = @_;
    open my $sql, '>', $script or die "$script: $!";
    open my $restore, '-|', $^X, $postgis_restore, @args
        or die "Could not run postgis_restore: $!";
    while (<$restore>) {
        print {$sql} $_ or die "$script: $!";
    }
    close $restore or die 'postgis_restore failed';
    close $sql or die "$script: $!";
}

sub replay_selected_archive {
    my ($dump, @args) = @_;
    generate_restore_sql('-s', 'Map Tools', '-d', $dump, '--', @args);
    load_sql_file($script, 1) or die 'Could not restore the selected tables';
}

open my $toc, '-|', 'pg_restore', '--list', $archive or die "Could not list archive: $!";
open my $selection, '>', $list or die "$list: $!";
while (<$toc>) {
    print {$selection} $_ if /^\d+; .* TABLE DATA Map Tools roads /;
}
close $toc or die 'Could not list archive';
close $selection or die "$list: $!";

replay_selected_archive($archive, '--data-only', '--verbose', '--use-list', $list);
system('psql', '-Xq', '-v', 'ON_ERROR_STOP=1', '-d', $DB, '-c', q{
    CREATE TABLE "Map Tools".filtered_counts AS
    SELECT (SELECT count(*) FROM "Map Tools".roads) AS kept,
           (SELECT count(*) FROM "Map Tools".omitted) AS omitted,
           (SELECT array_agg(srid ORDER BY srid) FROM "Map Tools".spatial_ref_sys) AS srids;
    TRUNCATE "Map Tools".roads;
}) == 0 or die 'Could not inspect the filtered restore';

replay_selected_archive($inserts, '--data-only', '--table', 'messages');

# The full data selection also tests catalog maintenance with pg_restore's
# empty search path and overlap between source and target SRIDs.
my @selection = ('-d', $archive, '--', '--single-transaction', '--data-only', '--table', 'roads');
if (`pg_restore --help` =~ /--filter=/) {
    # Both selectors must survive even though stdin can be read only once.
    my $filter = File::Spec->catfile($work, 'include.filter');
    open my $out, '>', $filter or die "$filter: $!";
    print {$out} "include table spatial_ref_sys\n";
    close $out or die "$filter: $!";
    open my $saved, '<&', \*STDIN or die "Cannot save stdin: $!";
    open STDIN, '<', $filter or die "$filter: $!";
    generate_restore_sql(@selection, '--filter=-');
    open STDIN, '<&', $saved or die "Cannot restore stdin: $!";
} else {
    generate_restore_sql(@selection, '--table', 'spatial_ref_sys');
}
load_sql_file($script, 1) or die 'Could not restore the selected tables';
replay_selected_archive($archive, '--schema-only', '--table', 'spatial_ref_sys');

# Fail during the SRS merge, after the archive rows have been loaded.
# The rows and both constraints must roll back with the archive data.
system('psql', '-Xq', '-v', 'ON_ERROR_STOP=1', '-d', $DB, '-c', q{
    CREATE FUNCTION "Map Tools".reject_srs_update() RETURNS trigger LANGUAGE plpgsql AS $$
        BEGIN
            RAISE EXCEPTION 'intentional SRS merge failure';
        END;
    $$;
    CREATE TRIGGER reject_srs_update BEFORE UPDATE ON "Map Tools".spatial_ref_sys
        FOR EACH STATEMENT EXECUTE FUNCTION "Map Tools".reject_srs_update();
}) == 0 or die 'Could not install the rollback probe';
generate_restore_sql('-d', $archive, '--', '-a1', '-t', 'spatial_ref_sys');
system('psql', '-XqAt', '-v', 'ON_ERROR_STOP=1', '-d', $DB, '-f', $script) == (3 << 8)
    or die 'Expected the SRS merge to fail';
1;
