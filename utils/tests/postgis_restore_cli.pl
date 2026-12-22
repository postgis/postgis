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

local $ENV{RESTORE_TEST_DIR} = $tmp;

if ($^O eq 'MSWin32') {
    # Native Windows Perl cannot execute extensionless #!/bin/sh scripts; add
    # .cmd wrappers (and .exe mocks when a compiler is available).
    write_file("$tmp/pg_dump.cmd", "\@echo off\r\necho pg_dump test\r\n");
    write_file("$tmp/pg_restore_mock.pl", <<'PL');
use strict;
use warnings;
my $dir = $ENV{RESTORE_TEST_DIR};
open my $log, '>>', "$dir/calls" or die "$dir/calls: $!";
print {$log} map { "<$_>" } @ARGV;
print {$log} "\n";
close $log;
for my $arg (@ARGV) {
    if ($arg eq '--version') {
        print "pg_restore test\n";
        exit 0;
    }
    if ($arg eq '-l') {
        open my $fh, '<', "$dir/toc" or die "$dir/toc: $!";
        print while <$fh>;
        exit($ENV{RESTORE_TEST_LIST_EXIT} // 0);
    }
    if ($arg eq '-L') {
        print "CREATE TABLE replayed (\n    id integer\n);\n";
        if (-f "$dir/replay") {
            open my $fh, '<', "$dir/replay" or die "$dir/replay: $!";
            print while <$fh>;
        }
        exit($ENV{RESTORE_TEST_REPLAY_EXIT} // 0);
    }
}
exit 2;
PL
    write_file("$tmp/pg_restore.cmd", "\@echo off\r\n\"$^X\" \"$tmp/pg_restore_mock.pl\" %*\r\n");
    write_file("$tmp/pg_dump.c", "#include <stdio.h>\nint main(void){puts(\"pg_dump test\");return 0;}\n");
    write_file("$tmp/pg_restore.c", <<'C');
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void dump_file(const char *path) {
    char buf[4096];
    size_t n;
    FILE *fp = fopen(path, "rb");
    if (!fp) return;
    while ((n = fread(buf, 1, sizeof(buf), fp)) > 0)
        fwrite(buf, 1, n, stdout);
    fclose(fp);
}
int main(int argc, char **argv) {
    const char *dir = getenv("RESTORE_TEST_DIR");
    char path[4096];
    FILE *calls;
    int i;
    if (!dir) return 2;
    snprintf(path, sizeof(path), "%s/calls", dir);
    calls = fopen(path, "ab");
    if (!calls) return 2;
    for (i = 1; i < argc; i++) fprintf(calls, "<%s>", argv[i]);
    fputc('\n', calls);
    fclose(calls);
    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--version") == 0) {
            puts("pg_restore test");
            return 0;
        }
        if (strcmp(argv[i], "-l") == 0) {
            const char *rc = getenv("RESTORE_TEST_LIST_EXIT");
            snprintf(path, sizeof(path), "%s/toc", dir);
            dump_file(path);
            return rc && *rc ? atoi(rc) : 0;
        }
        if (strcmp(argv[i], "-L") == 0) {
            const char *rc = getenv("RESTORE_TEST_REPLAY_EXIT");
            puts("CREATE TABLE replayed (\n    id integer\n);");
            snprintf(path, sizeof(path), "%s/replay", dir);
            dump_file(path);
            return rc && *rc ? atoi(rc) : 0;
        }
    }
    return 2;
}
C
    my $compiled = 0;
    my @tried;
    my $can_exec = sub {
        my ($bin) = @_;
        return ($bin =~ /[\\\/]/)
            ? (-x $bin || -x "$bin.exe")
            : scalar grep { -x "$_/$bin" || -x "$_/$bin.exe" } split /;/, ($ENV{PATH} // '');
    };
    for my $cc (grep { defined && length } $ENV{CC}, 'x86_64-w64-mingw32-gcc', 'i686-w64-mingw32-gcc', 'cc', 'gcc', 'clang') {
        my @cmd;
        if ($can_exec->($cc)) {
            @cmd = ($cc);
        } else {
            @cmd = split /\s+/, $cc;
            next unless @cmd && $can_exec->($cmd[0]);
        }
        push @tried, $cc;
        for my $exe ("$tmp/pg_dump.exe", "$tmp/pg_restore.exe") {
            unlink $exe if -e $exe;
            die "Failed to remove stale $exe: $!" if -e $exe;
        }
        my $ok1 = system(@cmd, '-O0', "$tmp/pg_dump.c", '-o', "$tmp/pg_dump.exe");
        my $ok2 = system(@cmd, '-O0', "$tmp/pg_restore.c", '-o', "$tmp/pg_restore.exe");
        if ($ok1 == 0 && $ok2 == 0
            && -s "$tmp/pg_dump.exe" && -s "$tmp/pg_restore.exe"
            && system("$tmp/pg_dump.exe", '--version') == 0
            && system("$tmp/pg_restore.exe", '--version') == 0) {
            $compiled = 1;
            last;
        }
    }
    die "Failed to compile Windows mock executables (tried: " . join(', ', @tried) . "; CC=" . ($ENV{CC} // '') . ")\n"
        unless $compiled;
}

# Convert Windows TMPDIR drive paths (e.g. E:/...) so colon-delimited POSIX PATH
# does not split on the drive colon under MSYS2 Perl.
my $mock_bin = $tmp;
if ($^O ne 'MSWin32' && $mock_bin =~ m{^[A-Za-z]:[\\/]}) {
    my $converted;
    if (open my $cp, '-|', 'cygpath', '-u', $mock_bin) {
        $converted = <$cp>;
        close $cp;
    }
    if (defined($converted) && $? == 0 && length($converted)) {
        chomp($converted);
        $mock_bin = $converted;
    } else {
        $mock_bin =~ s{^([A-Za-z]):[\\/]}{
            my $d = lc($1);
            (-d "/cygdrive/$d" ? "/cygdrive/$d/" : "/$d/");
        }e;
        $mock_bin =~ s{\\}{/}g;
    }
}

local $ENV{PATH} = ($^O eq 'MSWin32') ? "$tmp;$ENV{PATH}" : "$mock_bin:$ENV{PATH}";

my $dump_ver = `pg_dump --version 2>&1` // '';
ok($? == 0 && $dump_ver =~ /pg_dump test/, 'pg_dump on PATH resolves to the test mock')
    or BAIL_OUT("pg_dump resolved outside mock dir: $dump_ver");
my $restore_ver = `pg_restore --version 2>&1` // '';
ok($? == 0 && $restore_ver =~ /pg_restore test/, 'pg_restore on PATH resolves to the test mock')
    or BAIL_OUT("pg_restore resolved outside mock dir: $restore_ver");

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
