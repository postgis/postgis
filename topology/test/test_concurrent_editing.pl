#!/usr/bin/env perl
#
# PostGIS - Spatial Types for PostgreSQL
# http://postgis.net
#
# Copyright (C) 2026 Darafei Praliaskouski <me@komzpa.net>
#
# This is free software; you can redistribute it and/or modify it under
# the terms of the GNU General Public Licence. See the COPYING file.
#

use strict;
use warnings;
use IO::Handle;
use IPC::Open2;
use POSIX qw(:sys_wait_h);
use Time::HiRes qw(sleep time);

my $mode = '';
my $staged_dir = '';

while (@ARGV) {
    my $arg = shift @ARGV;
    if ($arg eq '--extension') {
        $mode = 'extension';
    } elsif ($arg eq '--staged') {
        $mode = 'staged';
        $staged_dir = shift @ARGV // die "--staged requires a directory\n";
    } else {
        die "Usage: $0 (--extension | --staged <share/contrib/postgis>)\n";
    }
}

$mode ne '' or die "Usage: $0 (--extension | --staged <share/contrib/postgis>)\n";

my $db = "postgis_topo_concurrent_$$";
my $unpriv_role = '';
my @child_pids;

sub run_cmd {
    my (@cmd) = @_;
    my $rc = system(@cmd);
    return $rc >> 8;
}

sub psql_scalar {
    my ($sql) = @_;
    open(my $fh, '-|', 'psql', '-d', $db, '-XAt', '-v', 'ON_ERROR_STOP=1', '-c', $sql)
        or die "Cannot run psql: $!\n";
    local $/;
    my $out = <$fh>;
    close($fh);
    die "psql query failed: $sql\n" if $? != 0;
    $out =~ s/\r?\n$//;
    return $out;
}

sub psql_exec {
    my ($sql) = @_;
    my $pid = open2(my $out, my $in, 'psql', '-d', $db, '-XAt', '-v', 'ON_ERROR_STOP=1');
    print {$in} $sql;
    close($in);
    local $/;
    my $res = <$out>;
    close($out);
    waitpid($pid, 0);
    die "psql failed (rc=" . ($? >> 8) . "): $res\nSQL:\n$sql\n" if $? != 0;
    return $res;
}

sub open_session {
    my ($err_to_out) = @_;
    my ($out, $in, $pid);
    if ($err_to_out) {
        $pid = open2($out, $in, 'sh', '-c', 'exec psql -d "$1" -XAt 2>&1', 'sh', $db);
    } else {
        $pid = open2($out, $in, 'psql', '-d', $db, '-XAt', '-v', 'ON_ERROR_STOP=1');
    }
    push @child_pids, $pid;
    $in->autoflush(1);
    $out->autoflush(1);
    return ($pid, $out, $in);
}

sub read_until {
    my ($fh, $marker, $timeout_s) = @_;
    $timeout_s //= 15;
    my $deadline = time() + $timeout_s;
    my @lines;
    while (time() < $deadline) {
        my $line = <$fh>;
        last unless defined $line;
        $line =~ s/\r?\n$//;
        push @lines, $line;
        return \@lines if $line eq $marker;
    }
    die "Timed out waiting for marker '$marker' (got: " . join(' | ', @lines) . ")\n";
}

sub wait_for_face_lock_wait {
    my ($blocked_pid, $timeout_s) = @_;
    $timeout_s //= 10;
    my $deadline = time() + $timeout_s;
    while (time() < $deadline) {
        my $waiting = psql_scalar(
            "SELECT count(*) FROM pg_catalog.pg_locks " .
            "WHERE pid = $blocked_pid AND locktype IN ('transactionid', 'tuple') AND NOT granted;"
        );
        if ($waiting ne '0') {
            my $advisory = psql_scalar(
                "SELECT count(*) FROM pg_catalog.pg_locks WHERE locktype = 'advisory';"
            );
            die "Unexpected advisory lock found while waiting ($advisory)\n" if $advisory ne '0';
            return;
        }
        sleep(0.02);
    }
    die "Session pid $blocked_pid did not block on universal face row lock within ${timeout_s}s\n";
}

sub close_session {
    my ($pid, $out, $in) = @_;
    close($in) if $in;
    local $/;
    my $rest = $out ? <$out> : '';
    close($out) if $out;
    waitpid($pid, 0);
    my $rc = $? >> 8;
    @child_pids = grep { $_ != $pid } @child_pids;
    return ($rc, $rest // '');
}

sub cleanup {
    for my $pid (@child_pids) {
        kill('TERM', $pid);
        waitpid($pid, WNOHANG);
    }
    if ($unpriv_role ne '') {
        system('psql', '-d', $db, '-XAt', '-c',
            "DROP OWNED BY \"$unpriv_role\" CASCADE; DROP ROLE IF EXISTS \"$unpriv_role\";") if $db ne '';
    }
    system('dropdb', '--if-exists', $db);
}
$SIG{INT} = sub { cleanup(); exit 1; };
$SIG{TERM} = sub { cleanup(); exit 1; };
END { my $rc = $?; cleanup(); $? = $rc; }

run_cmd('createdb', $db) == 0 or die "createdb $db failed\n";

if ($mode eq 'extension') {
    psql_exec("CREATE EXTENSION postgis;\nCREATE EXTENSION postgis_topology;\n");
} else {
    -f "$staged_dir/postgis.sql" or die "Missing $staged_dir/postgis.sql\n";
    -f "$staged_dir/topology.sql" or die "Missing $staged_dir/topology.sql\n";
    run_cmd('psql', '-X', '-d', $db, '-q', '-v', 'ON_ERROR_STOP=1', '-f', "$staged_dir/postgis.sql") == 0
        or die "Failed to load postgis.sql\n";
    run_cmd('psql', '-X', '-d', $db, '-q', '-v', 'ON_ERROR_STOP=1', '-f', "$staged_dir/topology.sql") == 0
        or die "Failed to load topology.sql\n";
}

# 1a. #4684: concurrent READ COMMITTED point + enclosing ring
psql_exec("SELECT topology.CreateTopology('topo_a');\n");
{
    my ($pa, $a_out, $a_in) = open_session(0);
    print {$a_in} "BEGIN ISOLATION LEVEL READ COMMITTED;\n"
        . "SELECT topology.TopoGeo_AddPoint('topo_a', 'POINT(5 5)');\n"
        . "SELECT 'A_READY';\n";
    read_until($a_out, 'A_READY');

    my ($pb, $b_out, $b_in) = open_session(0);
    print {$b_in} "BEGIN ISOLATION LEVEL READ COMMITTED;\n"
        . "SELECT pg_backend_pid();\n"
        . "SELECT topology.TopoGeo_AddLineString('topo_a', 'LINESTRING(0 0,0 10,10 10,10 0,0 0)');\n"
        . "COMMIT;\n"
        . "SELECT 'B_DONE';\n";
    my $b_init = read_until($b_out, 'BEGIN');
    my $b_pgpid = <$b_out>;
    defined $b_pgpid or die "Failed to read B backend pid\n";
    $b_pgpid =~ s/\r?\n$//;
    wait_for_face_lock_wait($b_pgpid);

    print {$a_in} "COMMIT;\nSELECT 'A_DONE';\n";
    read_until($a_out, 'A_DONE');
    read_until($b_out, 'B_DONE');
    my ($rca, $ra) = close_session($pa, $a_out, $a_in);
    my ($rcb, $rb) = close_session($pb, $b_out, $b_in);
    die "Case 1a failed: rca=$rca rcb=$rcb\n" if $rca != 0 || $rcb != 0;

    my $errs = psql_scalar("SELECT count(*) FROM topology.ValidateTopology('topo_a');");
    die "Case 1a ValidateTopology errors=$errs\n" if $errs ne '0';
    my $cf = psql_scalar("SELECT containing_face FROM topo_a.node WHERE node_id = 1;");
    die "Case 1a node 1 containing_face='$cf', expected 1\n" if $cf ne '1';
}

# 1b. Concurrent overlapping TopoGeo_AddLineString + PL/pgSQL AddNode
{
    my ($pa, $a_out, $a_in) = open_session(0);
    print {$a_in} "BEGIN ISOLATION LEVEL READ COMMITTED;\n"
        . "SELECT topology.TopoGeo_AddLineString('topo_a', 'LINESTRING(20 0,30 0,30 10,20 10,20 0)');\n"
        . "SELECT 'A_READY';\n";
    read_until($a_out, 'A_READY');

    my ($pb, $b_out, $b_in) = open_session(0);
    print {$b_in} "BEGIN ISOLATION LEVEL READ COMMITTED;\n"
        . "SELECT pg_backend_pid();\n"
        . "SELECT topology.TopoGeo_AddLineString('topo_a', 'LINESTRING(19 5,31 5)');\n"
        . "COMMIT;\n"
        . "SELECT 'B_DONE';\n";
    read_until($b_out, 'BEGIN');
    my $b_pgpid = <$b_out>;
    $b_pgpid =~ s/\r?\n$//;
    wait_for_face_lock_wait($b_pgpid);

    print {$a_in} "COMMIT;\nSELECT 'A_DONE';\n";
    read_until($a_out, 'A_DONE');
    read_until($b_out, 'B_DONE');
    my ($rca) = close_session($pa, $a_out, $a_in);
    my ($rcb) = close_session($pb, $b_out, $b_in);
    die "Case 1b failed: rca=$rca rcb=$rcb\n" if $rca != 0 || $rcb != 0;

    my $errs = psql_scalar("SELECT count(*) FROM topology.ValidateTopology('topo_a');");
    die "Case 1b ValidateTopology errors=$errs\n" if $errs ne '0';
}

# 1c. PL/pgSQL mutators (AddNode, toTopoGeom) also serialize and see fresh snapshot
psql_exec(
    "CREATE TABLE public.concurrent_feat (id int);\n"
    . "SELECT topology.AddTopoGeometryColumn('topo_a', 'public', 'concurrent_feat', 'tg', 'POLYGON');\n"
);
{
    my ($pa, $a_out, $a_in) = open_session(0);
    print {$a_in} "BEGIN ISOLATION LEVEL READ COMMITTED;\n"
        . "SELECT topology.AddNode('topo_a', 'POINT(45 5)', false, true);\n"
        . "SELECT 'A_READY';\n";
    read_until($a_out, 'A_READY');

    my ($pb, $b_out, $b_in) = open_session(0);
    print {$b_in} "BEGIN ISOLATION LEVEL READ COMMITTED;\n"
        . "SELECT pg_backend_pid();\n"
        . "INSERT INTO public.concurrent_feat VALUES (1, topology.toTopoGeom('POLYGON((40 0,50 0,50 10,40 10,40 0))', 'topo_a', 1));\n"
        . "COMMIT;\n"
        . "SELECT 'B_DONE';\n";
    read_until($b_out, 'BEGIN');
    my $b_pgpid = <$b_out>;
    $b_pgpid =~ s/\r?\n$//;
    wait_for_face_lock_wait($b_pgpid);

    print {$a_in} "COMMIT;\nSELECT 'A_DONE';\n";
    read_until($a_out, 'A_DONE');
    read_until($b_out, 'B_DONE');
    my ($rca) = close_session($pa, $a_out, $a_in);
    my ($rcb) = close_session($pb, $b_out, $b_in);
    die "Case 1c failed: rca=$rca rcb=$rcb\n" if $rca != 0 || $rcb != 0;

    my $errs = psql_scalar("SELECT count(*) FROM topology.ValidateTopology('topo_a');");
    die "Case 1c ValidateTopology errors=$errs\n" if $errs ne '0';
}

# 2. Non-owner unprivileged role (without UPDATE on topology.topology)
my $can_create_roles = psql_scalar(
    "SELECT rolsuper OR rolcreaterole FROM pg_catalog.pg_roles WHERE rolname = current_user;"
);
if ($can_create_roles eq 't') {
    $unpriv_role = "topo_unpriv_$$";
    psql_exec(
        "CREATE ROLE \"$unpriv_role\" NOSUPERUSER NOCREATEDB NOCREATEROLE;\n"
        . "SELECT topology.CreateTopology('topo_unpriv');\n"
        . "GRANT USAGE ON SCHEMA topology TO \"$unpriv_role\";\n"
        . "GRANT SELECT ON topology.topology, topology.layer TO \"$unpriv_role\";\n"
        . "GRANT USAGE, SELECT ON ALL SEQUENCES IN SCHEMA topology TO \"$unpriv_role\";\n"
        . "GRANT USAGE ON SCHEMA topo_unpriv TO \"$unpriv_role\";\n"
        . "GRANT SELECT, INSERT, UPDATE, DELETE ON ALL TABLES IN SCHEMA topo_unpriv TO \"$unpriv_role\";\n"
        . "GRANT USAGE, SELECT, UPDATE ON ALL SEQUENCES IN SCHEMA topo_unpriv TO \"$unpriv_role\";\n"
    );

    my ($pa, $a_out, $a_in) = open_session(0);
    print {$a_in} "SET ROLE \"$unpriv_role\";\n"
        . "BEGIN ISOLATION LEVEL READ COMMITTED;\n"
        . "SELECT topology.TopoGeo_AddPoint('topo_unpriv', 'POINT(5 5)');\n"
        . "SELECT 'A_READY';\n";
    read_until($a_out, 'A_READY');

    my ($pb, $b_out, $b_in) = open_session(0);
    print {$b_in} "SET ROLE \"$unpriv_role\";\n"
        . "BEGIN ISOLATION LEVEL READ COMMITTED;\n"
        . "SELECT pg_backend_pid();\n"
        . "SELECT topology.TopoGeo_AddLineString('topo_unpriv', 'LINESTRING(0 0,0 10,10 10,10 0,0 0)');\n"
        . "COMMIT;\n"
        . "SELECT 'B_DONE';\n";
    read_until($b_out, 'BEGIN');
    my $b_pgpid = <$b_out>;
    $b_pgpid =~ s/\r?\n$//;
    wait_for_face_lock_wait($b_pgpid);

    print {$a_in} "COMMIT;\nSELECT 'A_DONE';\n";
    read_until($a_out, 'A_DONE');
    read_until($b_out, 'B_DONE');
    my ($rca) = close_session($pa, $a_out, $a_in);
    my ($rcb) = close_session($pb, $b_out, $b_in);
    die "Case 2 unprivileged failed: rca=$rca rcb=$rcb\n" if $rca != 0 || $rcb != 0;

    my $errs = psql_scalar("SELECT count(*) FROM topology.ValidateTopology('topo_unpriv');");
    die "Case 2 ValidateTopology errors=$errs\n" if $errs ne '0';
}

# 3. Concurrent read-only ValidateTopology / ST_GetFaceGeometry / ST_GetFaceEdges do not block
# 4. Concurrent mutations on a DIFFERENT topology do not block
psql_exec("SELECT topology.CreateTopology('topo_b');\n");
{
    my ($pa, $a_out, $a_in) = open_session(0);
    print {$a_in} "BEGIN ISOLATION LEVEL READ COMMITTED;\n"
        . "SELECT topology.TopoGeo_AddPoint('topo_a', 'POINT(50 50)');\n"
        . "SELECT 'A_READY';\n";
    read_until($a_out, 'A_READY');

    psql_exec(
        "SET lock_timeout = '500ms';\n"
        . "SELECT count(*) = 0 FROM topology.ValidateTopology('topo_a');\n"
        . "SELECT ST_Area(topology.ST_GetFaceGeometry('topo_a', 1)) > 0;\n"
        . "SELECT count(*) > 0 FROM topology.ST_GetFaceEdges('topo_a', 1);\n"
        . "ANALYZE topo_a.face;\n"
        . "BEGIN;\n"
        . "SELECT topology.TopoGeo_AddLineString('topo_b', 'LINESTRING(0 0,10 0,10 10,0 10,0 0)');\n"
        . "COMMIT;\n"
    );

    print {$a_in} "COMMIT;\nSELECT 'A_DONE';\n";
    read_until($a_out, 'A_DONE');
    my ($rca) = close_session($pa, $a_out, $a_in);
    die "Case 3/4 failed: rca=$rca\n" if $rca != 0;
}

# 5. SERIALIZABLE conflict fails cleanly (40001) without hang/deadlock or corruption
psql_exec("SELECT topology.CreateTopology('topo_ser');\n");
{
    my ($pa, $a_out, $a_in) = open_session(0);
    print {$a_in} "BEGIN ISOLATION LEVEL SERIALIZABLE;\n"
        . "SELECT topology.TopoGeo_AddPoint('topo_ser', 'POINT(5 5)');\n"
        . "SELECT 'A_READY';\n";
    read_until($a_out, 'A_READY');

    my ($pb, $b_out, $b_in) = open_session(1);
    print {$b_in} "\\set VERBOSITY verbose\n"
        . "BEGIN ISOLATION LEVEL SERIALIZABLE;\n"
        . "SELECT pg_backend_pid();\n"
        . "SELECT topology.TopoGeo_AddLineString('topo_ser', 'LINESTRING(0 0,0 10,10 10,10 0,0 0)');\n"
        . "COMMIT;\n";
    read_until($b_out, 'BEGIN');
    my $b_pgpid = <$b_out>;
    $b_pgpid =~ s/\r?\n$//;
    wait_for_face_lock_wait($b_pgpid);

    print {$a_in} "COMMIT;\nSELECT 'A_DONE';\n";
    read_until($a_out, 'A_DONE');
    my ($rca) = close_session($pa, $a_out, $a_in);
    my ($rcb, $rb) = close_session($pb, $b_out, $b_in);
    die "Case 5 Session A failed unexpectedly: rca=$rca\n" if $rca != 0;
    die "Case 5 expected 40001 serialization failure in Session B, got:\n$rb\n"
        unless $rb =~ /40001|could not serialize access/;

    my $errs = psql_scalar("SELECT count(*) FROM topology.ValidateTopology('topo_ser');");
    die "Case 5 ValidateTopology errors=$errs\n" if $errs ne '0';
}

# 6. READ ONLY transaction lookup on existing node skips FOR NO KEY UPDATE cleanly
{
    my $ro_out = psql_exec(
        "BEGIN TRANSACTION READ ONLY;\n"
        . "SELECT topology.TopoGeo_AddPoint('topo_a', 'POINT(5 5)', 0);\n"
        . "COMMIT;\n"
    );
    die "Case 6 READ ONLY lookup expected node 1, got:\n$ro_out\n" unless $ro_out =~ /^1$/m;
}

# 7. Read-only-primitive role (SELECT on primitives, INSERT on relation, NO UPDATE on face)
if ($can_create_roles eq 't') {
    my $ro_role = "topo_ro_prim_$$";
    psql_exec(
        "CREATE ROLE \"$ro_role\" NOSUPERUSER NOCREATEDB NOCREATEROLE;\n"
        . "GRANT USAGE ON SCHEMA topology TO \"$ro_role\";\n"
        . "GRANT SELECT ON topology.topology, topology.layer TO \"$ro_role\";\n"
        . "GRANT USAGE, SELECT ON ALL SEQUENCES IN SCHEMA topology TO \"$ro_role\";\n"
        . "GRANT USAGE ON SCHEMA topo_a TO \"$ro_role\";\n"
        . "GRANT SELECT ON topo_a.node, topo_a.edge_data, topo_a.edge, topo_a.face TO \"$ro_role\";\n"
        . "GRANT SELECT, INSERT ON topo_a.relation TO \"$ro_role\";\n"
        . "GRANT USAGE, SELECT, UPDATE ON SEQUENCE topo_a.topogeo_s_1 TO \"$ro_role\";\n"
        . "GRANT INSERT ON public.concurrent_feat TO \"$ro_role\";\n"
    );
    my $ro_ok = eval {
        psql_exec(
            "SET ROLE \"$ro_role\";\n"
            . "INSERT INTO public.concurrent_feat VALUES (2, topology.toTopoGeom('POLYGON((0 0,0 10,10 10,10 0,0 0))', 'topo_a', 1, 0, false));\n"
            . "INSERT INTO public.concurrent_feat VALUES (3, topology.CreateTopoGeom('topo_a', 3, 1, '{{1,3}}'));\n"
            . "SELECT topology._TopoGeo_AddPoint('topo_a', 'POINT(5 5)', 0, false);\n"
            . "RESET ROLE;\n"
        );
        1;
    };
    my $ro_err = $@;
    psql_exec("DROP OWNED BY \"$ro_role\" CASCADE; DROP ROLE \"$ro_role\";");
    die "Case 7 read-only-primitive role failed: $ro_err\n" unless $ro_ok;
}

# 8a. No 40P01 deadlock when Session A reads face before TopoGeo_AddPoint while UpdateTopologySRID runs
psql_exec(
    "SELECT topology.CreateTopology('topo_ddl_srid', 0);\n"
    . "SELECT topology.TopoGeo_AddPoint('topo_ddl_srid', 'POINT(1 1)');\n"
);
{
    my ($pa, $a_out, $a_in) = open_session(0);
    print {$a_in} "BEGIN ISOLATION LEVEL READ COMMITTED;\n"
        . "SELECT count(*) FROM topo_ddl_srid.face;\n"
        . "SELECT 'A_READY';\n";
    read_until($a_out, 'A_READY');

    my ($pb, $b_out, $b_in) = open_session(0);
    print {$b_in} "BEGIN ISOLATION LEVEL READ COMMITTED;\n"
        . "SELECT pg_backend_pid();\n"
        . "SELECT topology.UpdateTopologySRID('topo_ddl_srid', -1);\n"
        . "COMMIT;\n"
        . "SELECT 'B_DONE';\n";
    read_until($b_out, 'BEGIN');
    my $b_pgpid = <$b_out>;
    $b_pgpid =~ s/\r?\n$//;
    sleep(0.15);

    print {$a_in} "SELECT topology.TopoGeo_AddPoint('topo_ddl_srid', 'POINT(2 2)');\n"
        . "COMMIT;\n"
        . "SELECT 'A_DONE';\n";
    read_until($a_out, 'A_DONE');
    read_until($b_out, 'B_DONE');
    my ($rca) = close_session($pa, $a_out, $a_in);
    my ($rcb) = close_session($pb, $b_out, $b_in);
    die "Case 8a UpdateTopologySRID failed: rca=$rca rcb=$rcb\n" if $rca != 0 || $rcb != 0;
}

# 8b. No 40P01 deadlock when Session A reads face before TopoGeo_AddPoint while DropTopology runs on a topology with a layer
psql_exec(
    "SELECT topology.CreateTopology('topo_ddl_drop');\n"
    . "CREATE TABLE public.ddl_drop_feat (id int);\n"
    . "SELECT topology.AddTopoGeometryColumn('topo_ddl_drop', 'public', 'ddl_drop_feat', 'tg', 'POINT');\n"
    . "SELECT topology.TopoGeo_AddPoint('topo_ddl_drop', 'POINT(1 1)');\n"
);
{
    my ($pa, $a_out, $a_in) = open_session(0);
    print {$a_in} "BEGIN ISOLATION LEVEL READ COMMITTED;\n"
        . "SELECT count(*) FROM topo_ddl_drop.face;\n"
        . "SELECT 'A_READY';\n";
    read_until($a_out, 'A_READY');

    my ($pb, $b_out, $b_in) = open_session(0);
    print {$b_in} "BEGIN ISOLATION LEVEL READ COMMITTED;\n"
        . "SELECT pg_backend_pid();\n"
        . "SELECT topology.DropTopology('topo_ddl_drop');\n"
        . "COMMIT;\n"
        . "SELECT 'B_DONE';\n";
    read_until($b_out, 'BEGIN');
    my $b_pgpid = <$b_out>;
    $b_pgpid =~ s/\r?\n$//;
    sleep(0.15);

    print {$a_in} "SELECT topology.TopoGeo_AddPoint('topo_ddl_drop', 'POINT(2 2)');\n"
        . "COMMIT;\n"
        . "SELECT 'A_DONE';\n";
    read_until($a_out, 'A_DONE');
    read_until($b_out, 'B_DONE');
    my ($rca) = close_session($pa, $a_out, $a_in);
    my ($rcb) = close_session($pb, $b_out, $b_in);
    die "Case 8b DropTopology failed: rca=$rca rcb=$rcb\n" if $rca != 0 || $rcb != 0;
}

# 9. Read the topology after a waiting TopoGeometry argument reuses a
# point committed by the other session.
psql_exec(<<'SQL');
SELECT topology.CreateTopology('topo_snap');
CREATE TABLE public.snap_feat (id int);
SELECT topology.AddTopoGeometryColumn('topo_snap', 'public', 'snap_feat', 'tg', 'POINT');
SQL
{
    my ($pa, $a_out, $a_in) = open_session(0);
    print {$a_in} <<'SQL';
BEGIN ISOLATION LEVEL READ COMMITTED;
SELECT topology.TopoGeo_AddPoint('topo_snap', 'POINT(77 77)');
SELECT 'A_READY';
SQL
    read_until($a_out, 'A_READY');

    my ($pb, $b_out, $b_in) = open_session(0);
    print {$b_in} <<'SQL';
BEGIN ISOLATION LEVEL READ COMMITTED;
SELECT pg_backend_pid();
WITH made AS MATERIALIZED (
    SELECT topology.toTopoGeom('POINT(77 77)', 'topo_snap', 1) AS tg
)
SELECT topology.ST_Intersects(tg, 'POINT(77 77)'::geometry),
       tg OPERATOR(topology.&&) 'POINT(77 77)'::geometry
FROM made;
COMMIT;
SELECT 'B_DONE';
SQL
    read_until($b_out, 'BEGIN');
    my $b_pgpid = <$b_out>;
    die "Case 9 missing B backend pid\n" unless defined $b_pgpid;
    $b_pgpid =~ s/\r?\n$//;
    wait_for_face_lock_wait($b_pgpid);

    print {$a_in} "COMMIT;\nSELECT 'A_DONE';\n";
    read_until($a_out, 'A_DONE');
    my $result = read_until($b_out, 'B_DONE');
    die "Case 9 predicates missed the committed point: " . join(' | ', @$result) . "\n"
        unless grep { $_ eq 't|t' } @$result;

    my ($rca) = close_session($pa, $a_out, $a_in);
    my ($rcb) = close_session($pb, $b_out, $b_in);
    die "Case 9 sessions failed: rca=$rca rcb=$rcb\n" if $rca != 0 || $rcb != 0;
}

# The predicate error must roll back the point created by its argument.
psql_exec(<<'SQL');
DO $$
BEGIN
    BEGIN
        PERFORM topology.ST_Intersects(
            topology.toTopoGeom('POINT(78 78)', 'topo_snap', 1),
            'SRID=3857;POINT(78 78)'::geometry
        );
    EXCEPTION WHEN raise_exception THEN
        IF SQLERRM <> 'ST_Intersects: Operation on mixed SRID geometries (0 != 3857)' THEN
            RAISE;
        END IF;
        RETURN;
    END;
    RAISE EXCEPTION 'expected mixed SRID error from ST_Intersects';
END
$$;
SQL

my $nodes = psql_scalar("SELECT count(*) = 1 AND bool_and(ST_X(geom) = 77 AND ST_Y(geom) = 77)
                        FROM topo_snap.node;");
die "Case 9 expected one point at (77 77)\n" if $nodes ne 't';
my $errs = psql_scalar("SELECT count(*) FROM topology.ValidateTopology('topo_snap');");
die "Case 9 ValidateTopology errors=$errs\n" if $errs ne '0';


# 10. REPEATABLE READ must detect a concurrent survivor face change even
# when the survivor MBR initially covers the removed face's MBR.
for my $case ('10a', '10b') {
    psql_exec(<<'SQL');
SELECT topology.CreateTopology('topo_remedge');
SELECT topology.TopoGeo_AddLineString('topo_remedge',
  'LINESTRING(6 4,4 5,3 7,2 5,2 0,4 0,0 -2,10 -2,10 5)');
SELECT topology.TopoGeo_AddLineString('topo_remedge', 'LINESTRING(10 5,8 8,6 4)');
SELECT topology.TopoGeo_AddLineString('topo_remedge', 'LINESTRING(4 0,4 5)');
SQL
    my $divider = psql_scalar(<<'SQL');
SELECT e.edge_id, r.face_id FROM topo_remedge.edge_data e
JOIN topo_remedge.face l ON l.face_id = e.left_face
JOIN topo_remedge.face r ON r.face_id = e.right_face
WHERE e.geom = 'LINESTRING(4 0,4 5)'::geometry AND ST_Covers(r.mbr, l.mbr);
SQL
    die "Case $case expected the right face MBR to cover the left face MBR\n"
        unless $divider =~ /^\d+\|\d+$/;
    my ($edge, $face) = split /\|/, $divider;

    # Shrink the right face by editing an edge away from the divider.
    my $shrink = <<'SQL';
SELECT topology.ST_ChangeEdgeGeom('topo_remedge', edge_id, 'LINESTRING(10 5,8 4,6 4)')
FROM topo_remedge.edge_data WHERE geom = 'LINESTRING(10 5,8 8,6 4)'::geometry;
SQL
    my $merge = "SELECT topology.ST_RemEdgeModFace('topo_remedge', $edge);";
    # In 10a the merge sees an old MBR. In 10b the shrink sees old face membership.
    my ($first_edit, $stale_edit) = $case eq '9a' ? ($shrink, $merge) : ($merge, $shrink);
    my $read_ymax = "SELECT ST_YMax(mbr) FROM topo_remedge.face WHERE face_id = $face;";

    my ($pa, $a_out, $a_in) = open_session(1);
    print {$a_in} "BEGIN ISOLATION LEVEL REPEATABLE READ;\n"
        . "SELECT count(*) FROM topo_remedge.face;\nSELECT 'A_READY';\n";
    read_until($a_out, 'A_READY');

    psql_exec("$first_edit\n");
    print {$a_in} "$stale_edit\n\\echo SQLSTATE :SQLSTATE\nCOMMIT;\n";
    my ($rca, $ra) = close_session($pa, $a_out, $a_in);
    die "Case $case expected SQLSTATE 40001 and rollback (rc=$rca, ymax="
        . psql_scalar($read_ymax) . "):\n$ra\n"
        unless $rca == 0 && $ra =~ /^SQLSTATE 40001\r?\nROLLBACK\r?$/m;

    psql_exec("$stale_edit\n");
    my $ymax = psql_scalar($read_ymax);
    die "Case $case merged face ymax='$ymax', expected 7\n" if $ymax ne '7';
    psql_exec("SELECT topology.DropTopology('topo_remedge');\n");
}

print "concurrent topology editing tests passed\n";
exit 0;
