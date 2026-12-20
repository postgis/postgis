use strict;
use warnings;
use File::Temp qw(tempdir);
use Test::More;

my ($restore) = @ARGV;
my $tmp = tempdir(CLEANUP => 1, TMPDIR => 1);
my $dump = "$tmp/dump with spaces";
my $toc = "$tmp/toc";
my $entry = "1; 123 456 TABLE DATA public spatial_ref_sys owner\n"
    . "2; 123 789 SCHEMA - topology owner\n";

sub write_file {
    my ($path, $content) = @_;
    open my $fh, '>', $path or die "$path: $!";
    print {$fh} $content;
    close $fh or die "$path: $!";
}

sub read_file {
    my ($path) = @_;
    open my $fh, '<', $path or die "$path: $!";
    local $/;
    return <$fh> // '';
}

write_file($dump, '');
write_file($toc, $entry);
write_file("$tmp/pg_dump", "#!/bin/sh\necho 'pg_dump test'\n");
write_file("$tmp/pg_restore", <<'SH');
#!/bin/sh
set -eu
printf '<%s>' "$@" >> "$RESTORE_TEST_DIR/calls"
printf '\n' >> "$RESTORE_TEST_DIR/calls"
for arg do
    case "$arg" in
        --version)
            echo 'pg_restore test'
            exit 0 ;;
        -l)
            cat "$RESTORE_TEST_DIR/toc"
            exit "${RESTORE_TEST_LIST_EXIT:-0}" ;;
        -L)
            printf '%s\n' 'CREATE TABLE replayed (' '    id integer' ');'
            if test -f "$RESTORE_TEST_DIR/replay"; then
                cat "$RESTORE_TEST_DIR/replay"
            fi
            exit "${RESTORE_TEST_REPLAY_EXIT:-0}" ;;
    esac
done
exit 2
SH
chmod 0755, "$tmp/pg_dump", "$tmp/pg_restore" or die "chmod: $!";

local $ENV{PATH} = "$tmp:$ENV{PATH}";
local $ENV{RESTORE_TEST_DIR} = $tmp;

sub run_restore {
    my (@args) = @_;
    write_file("$tmp/calls", '');
    my $pid = fork();
    die "fork: $!" unless defined $pid;
    if ($pid == 0) {
        open STDOUT, '>', "$tmp/stdout" or die "stdout: $!";
        open STDERR, '>', "$tmp/stderr" or die "stderr: $!";
        exec {$^X} $^X, $restore, @args or die "exec: $!";
    }
    waitpid($pid, 0);
    my $status = $?;
    my $calls = read_file("$tmp/calls");
    $calls =~ s{(?<=<-L><)[^>]*postgis-restore-[^>]+}{MANIFEST}g;
    return ($status, $calls, read_file("$tmp/stdout"), read_file("$tmp/stderr"));
}

my ($status, $calls, $sql, $err) =
    run_restore('-d', $dump, '--', '--verbose', '--schema-only', '--table', 'two words');
my $options = '<--verbose><--schema-only>';
my $discovery = "<-l><-f><-><--><$dump>\n";
my $list = "<-l><--schema-only><--table><two words><-f><-><--><$dump>\n";
my $replay = "$options<-f><-><-L><MANIFEST><--><$dump>\n";
is($status, 0, '-d and the argument tail succeed');
is($calls, "<--version>\n$discovery$list$replay", 'discovery is unfiltered, selection is quiet, and replay uses the selected manifest');
unlike($sql, qr/ALTER TABLE (?:.*\.)?spatial_ref_sys/, 'schema-only replay leaves SRS constraints alone');
unlike($sql, qr/ALTER TABLE topology\.layer/, 'schema-only replay leaves topology triggers alone');

($status, $calls) = run_restore($dump, '--', '--schema-only');
is($status, 0, 'positional dump accepts an argument tail');
like($calls, qr/^<--schema-only><-f><-><-L>/m, 'positional tail reaches replay');

($status, $calls) = run_restore('--', $dump);
is($status, 0, 'legacy delimiter before the dump still works');
like($calls, qr/^<-l><-f><->/m, 'legacy delimiter is consumed by the wrapper');

($status, $calls) = run_restore('-L', $toc, $dump, '--', '--schema-only');
is($status, 0, 'explicit TOC works with an argument tail');
is($calls, "<--version>\n$discovery<-l><--schema-only><-L><$toc><-f><-><--><$dump>\n<--schema-only><-f><-><-L><MANIFEST><--><$dump>\n",
    'discovery ignores the explicit TOC, selection uses it');

($status, $calls, $sql) = run_restore('-L', $toc, '-s', 'public', $dump, '--', '-av1');
is($status, 0, 'single-transaction works with an explicit TOC and bundled flags');
like($calls, qr/^<-l><-a1><-L><\Q$toc\E><-f><->/m,
    'the native list pass validates the single-transaction option');
like($calls, qr/^<-av><-f><-><-L><MANIFEST>/m,
    'replay retains the other flags and does not emit a native transaction');
like($sql, qr/\ABEGIN;
.*COMMIT;
\z/s, 'the wrapper encloses the SQL in one transaction');

($status, $calls) = run_restore($dump, '--', '-avL', '--verbose');
is($status, 0, 'a use-list operand can look like a verbose flag');
like($calls, qr/^<-l><-aL><--verbose><-f><->/m, 'the selection strips just the bundled verbosity flag');
like($calls, qr/^<-av><-f><-><-L><MANIFEST>/m, 'replay uses the filtered manifest and the remaining flags');

($status, $calls) = run_restore($dump, '--', '-va1tordinary', '--filter=-', '--filter', 'names');
is($status, 0, 'mixed stdin and named filters succeed with a bundled table selector');
like($calls, qr/^<-l><-a1tordinary><--filter=-><--filter><names><-f><->/m,
    'all selectors reach the same pg_restore invocation');
like($calls, qr/^<-va><-f><-><-L><MANIFEST>/m,
    'replay does not select again after stdin is exhausted');

($status, $calls, $sql, $err) = run_restore($dump, '--', '--dbname=destination');
cmp_ok($status, '!=', 0, 'a native database destination is incompatible with SQL output');
is($calls . $sql, '', 'an incompatible destination emits no SQL and never invokes pg_restore');

($status, $calls, $sql, $err) = run_restore('-L', $toc, $dump, '--', '--use-list', $toc);
cmp_ok($status, '!=', 0, 'two TOC selection files are rejected');
is($calls . $sql, '', 'conflicting TOC selection emits no SQL and never invokes pg_restore');

($status, $calls, undef, $err) = run_restore('-d', '--', '--schema-only');
cmp_ok($status, '!=', 0, 'missing dump value is rejected');
like($err, qr/Usage:/, 'missing dump value shows usage');
is($calls, '', 'invalid arguments are rejected before pg_restore');

my $function = <<'SQL';
CREATE FUNCTION app.example() RETURNS text LANGUAGE sql AS $_$
SELECT $msg$literal
-- Data for Name: spatial_ref_sys; Type: TABLE DATA; Schema: public; Owner: owner
SET search_path = xyz;
$msg$;
$_$;
SQL
write_file("$tmp/replay", $function);
($status, undef, $sql) = run_restore($dump, '--', '--schema-only');
is($status, 0, 'function replay succeeds');
like($sql, qr/\Q$function\E/, 'quoted function body is unchanged');
unlike($sql, qr/_pgis_restore_spatial_ref_sys/, 'no maintenance for a header in a function body');

write_file("$tmp/replay", <<'SQL');
-- Data for Name: spatial_ref_sys; Type: TABLE DATA; Schema: app; Owner: owner
COPY app.spatial_ref_sys (srid) FROM stdin;
23
\.
-- Data for Name: layer; Type: TABLE DATA; Schema: app; Owner: owner
COPY app.layer (id) FROM stdin;
29
\.
SQL
($status, undef, $sql) = run_restore($dump, '--', '--data-only');
is($status, 0, 'application data replay succeeds');
unlike($sql, qr/_pgis_restore_spatial_ref_sys|DISABLE TRIGGER/, 'application names do not trigger maintenance');
like($sql, qr/^COPY app\.spatial_ref_sys /m, 'application SRS data is emitted');

write_file("$tmp/replay", <<'SQL');
-- Data for Name: layer; Type: TABLE DATA; Schema: topology; Owner: owner
COPY topology.layer (layer_id) FROM stdin;
17
\.
SQL
($status, undef, $sql) = run_restore($dump, '--', '--data-only');
is($status, 0, 'topology layer data replay succeeds');
like($sql, qr/DISABLE TRIGGER ALL;.*COPY topology\.layer .*ENABLE TRIGGER ALL;/s,
    'the layer replay is bracketed by trigger maintenance');
unlike($sql, qr/UPDATE topology\.topology/, 'the layer selection leaves the topology table alone');
unlink "$tmp/replay" or die "unlink replay: $!";

{
    local $ENV{RESTORE_TEST_LIST_EXIT} = 1;
    ($status, undef, $sql, $err) = run_restore('-s', 'public', $dump);
    cmp_ok($status, '!=', 0, 'listing failure is reported to the caller');
    is($sql, '', 'listing failure emits no SQL');
    like($err, qr/pg_restore returned an error/, 'listing failure shows a diagnostic');
}
{
    write_file("$tmp/replay", <<'SQL');
-- Data for Name: spatial_ref_sys; Type: TABLE DATA; Schema: public; Owner: owner
COPY public.spatial_ref_sys (srid) FROM stdin;
17
\.
SQL
    local $ENV{RESTORE_TEST_REPLAY_EXIT} = 1;
    ($status, undef, $sql, $err) = run_restore($dump);
    cmp_ok($status, '!=', 0, 'replay failure is reported to the caller');
    like($sql, qr/CREATE TABLE replayed/, 'replay emitted some SQL before failing');
    like($sql, qr/CREATE TEMP TABLE _pgis_restore_spatial_ref_sys/, 'SRS data was encountered before the failure');
    unlike($sql, qr/DROP TABLE _pgis_restore_spatial_ref_sys/, 'replay failure stops before cleanup SQL');

    ($status, undef, $sql, $err) = run_restore($dump, '--', '--single-transaction');
    cmp_ok($status, '!=', 0, 'replay failure aborts single-transaction output');
    unlike($sql, qr/^COMMIT;/m, 'a failed SQL producer never emits the commit');
    like($err, qr/pg_restore returned an error/, 'replay failure shows a diagnostic');
}

{
    my $crlf_toc = $entry . "3; 123 999 TABLE public pts owner\n";
    $crlf_toc =~ s/\n/\r\n/g;
    my $crlf_replay = join("\r\n",
        'CREATE TABLE public.pts (',
        '    id integer,',
        '    geom public.geometry,',
        '    CONSTRAINT enforce_dims_geom CHECK ((public.st_ndims(geom) = 2)),',
        '    CONSTRAINT enforce_geotype_geom CHECK (((public.geometrytype(geom) = \'POINT\'::text) OR (geom IS NULL))),',
        '    CONSTRAINT enforce_srid_geom CHECK ((public.st_srid(geom) = 4326))',
        ');',
        'COPY public.pts (id) FROM stdin;',
        '1',
        '\.',
        '-- Data for Name: spatial_ref_sys; Type: TABLE DATA; Schema: public; Owner: owner',
        'COPY public.spatial_ref_sys (srid) FROM stdin;',
        '2000',
        '\.',
        ''
    );
    write_file("$tmp/toc", $crlf_toc);
    write_file("$tmp/replay", $crlf_replay);
    ($status, undef, $sql, $err) = run_restore('--convert-to-typmod', $dump);
    is($status, 0, 'CRLF pg_restore output succeeds with --convert-to-typmod');
    like($sql, qr/CREATE TEMP TABLE _pgis_restore_spatial_ref_sys/,
        'CRLF replay prepares spatial_ref_sys before COPY');
    like($sql, qr/DROP TABLE _pgis_restore_spatial_ref_sys/,
        'CRLF replay finishes spatial_ref_sys after COPY');
    like($sql, qr/geom public\.geometry\(POINT,4326\)/,
        'CRLF CREATE TABLE constraints are rewritten to typmod');
    unlike($sql, qr/\r/, 'CRLF line endings are normalized in output SQL');
    write_file("$tmp/toc", $entry);
    unlink "$tmp/replay" or die "unlink replay: $!";
}

done_testing();
