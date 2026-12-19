use strict;
use warnings;
use Cwd qw(abs_path);
use File::Basename qw(dirname);
use File::Spec;
use File::Temp qw(tempdir);

our ($OPT_SCHEMA, $TEST);

my $fixtures = abs_path(dirname($TEST));
my $tmpdir = tempdir('pixel-types-XXXXXX',
    DIR => ($ENV{PGIS_REG_TMPDIR} || File::Spec->tmpdir()), CLEANUP => 1);
my $testraster = File::Spec->catfile($fixtures, 'testraster.tif');

my %pixel_bytes = (
    Byte    => 1,
    UInt16  => 2,
    Int16   => 2,
    UInt32  => 4,
    Int32   => 4,
    Float32 => 4,
    Float64 => 8,
);

sub write_vrt
{
    my ($name, $w, $h, $type, $fmt, $nodata, $gt, $srs, @vals) = @_;
    my $raw = File::Spec->catfile($tmpdir, "$name.raw");
    my $vrt = File::Spec->catfile($tmpdir, "$name.vrt");

    open(my $rfh, '>:raw', $raw) or die "Cannot write $raw: $!";
    print {$rfh} pack("${fmt}*", @vals);
    close($rfh) or die "Cannot close $raw: $!";

    my $b = $pixel_bytes{$type} or die "Unsupported type $type";
    my $line = $w * $b;
    my $nd = defined($nodata) ? "    <NoDataValue>$nodata</NoDataValue>\n" : '';
    my $srs_xml = defined($srs) ? "  <SRS>$srs</SRS>\n" : '';

    open(my $vfh, '>', $vrt) or die "Cannot write $vrt: $!";
    print {$vfh} <<"EOF";
<VRTDataset rasterXSize="$w" rasterYSize="$h">
$srs_xml  <GeoTransform>$gt</GeoTransform>
  <VRTRasterBand dataType="$type" band="1" subClass="VRTRawRasterBand">
$nd    <SourceFilename relativeToVRT="1">$name.raw</SourceFilename>
    <ImageOffset>0</ImageOffset>
    <PixelOffset>$b</PixelOffset>
    <LineOffset>$line</LineOffset>
    <ByteOrder>LSB</ByteOrder>
  </VRTRasterBand>
</VRTDataset>
EOF
    close($vfh) or die "Cannot close $vrt: $!";
    return $vrt;
}

# Verify invalid CLI arguments fail with exit status 1.
for my $bad (
    ['-B'],
    ['--pixel-type='],
    ['-B', 'NOPE', $testraster],
    ['-B', '8BUI', '-R', $testraster],
) {
    open(my $pipe, '-|', raster2pgsql(), @$bad, "$OPT_SCHEMA.pixel_type_bad")
        or die "Cannot launch raster2pgsql: $!";
    1 while <$pipe>;
    close($pipe);
    die "Expected exit status 1 for bad options (@$bad), got $?" unless $? == (1 << 8);
}

my $signed_nd = write_vrt('signed_nd', 4, 1, 'Int16', 's<', -9999, '0, 1, 0, 0, 0, -1', undef, -9999, -1, 0, 5);
my $u16_nd = write_vrt('u16_nd', 4, 1, 'UInt16', 'S<', 300, '0, 1, 0, 0, 0, -1', undef, 300, 400, 255, 10);
my $float_nd = write_vrt('float_nd', 2, 1, 'Float64', 'd<', 1e20, '0, 1, 0, 0, 0, -1', undef, 1e20, 1.00000001e20);
my $float_up = write_vrt('float_up', 2, 1, 'Float32', 'f<', -9999.900390625, '0, 1, 0, 0, 0, -1', undef, -9999.900390625, 1.5);
my $inf_nd = write_vrt('inf_nd', 2, 1, 'Float32', 'f<', 'inf', '0, 1, 0, 0, 0, -1', 'EPSG:4326', 9**9**9, 3.4028234663852886e38);
my $half_carry = write_vrt('half_carry', 4, 2, 'UInt16', 'S<', undef, '0, 1, 0, 0, 0, -1', undef,
    8190, 8191, 8192, 8193, 32766, 32767, 32768, 32769);
my $frac_nd = write_vrt('frac_nd', 4, 2, 'Float64', 'd<', -10.25, '0, 1, 0, 0, 0, -1', undef,
    -10.25, -9.99999999, -9.999999, -9.5, -10.25, -10.0, -10.00000001, -11.0);
my $ov_a = write_vrt('ov_a', 5, 5, 'Byte', 'C', undef, '0, 1, 0, 0, 0, -1', undef, (255) x 25);
my $ov_b = write_vrt('ov_b', 5, 5, 'Byte', 'C', undef, '5, 1, 0, 0, 0, -1', undef, (255) x 25);
my $avg_ov = write_vrt('avg_ov', 4, 2, 'Int16', 's<', -9999, '0, 1, 0, 0, 0, -1', undef,
    -9999, 0, 2, 4, -9999, 0, 6, 8);
my $warp_nd = write_vrt('warp_nd', 4, 2, 'Byte', 'C', undef, '0, 0.01, 0, 0.02, 0, -0.01', 'EPSG:4326',
    0, 1, 254, 255, 255, 254, 1, 0);
my $warp_byte = write_vrt('warp_byte', 4, 2, 'Byte', 'C', undef, '0, 0.01, 0, 0.02, 0, -0.01', 'EPSG:4326',
    0, 1, 254, 255, 0, 1, 254, 255);
my $warp_f32 = write_vrt('warp_f32', 4, 2, 'Float32', 'f<', undef, '0, 0.01, 0, 0.02, 0, -0.01', 'EPSG:4326',
    -9999.900390625, -9999.5, -9999.5, 55.0,
    -9999.900390625, -9999.5, -9999.5, 55.0);

my @cases = (
    # Direct
    ['clamp', qw(-B 4BUI -C), [$testraster]],
    ['band_subset', ('-b', '1,3', '-B', '16BUI', '-C'), [$testraster]],
    ['narrow_nodata', qw(-B 1BB -N 255 -C), [$testraster]],
    ['signed_clamp', qw(-B 16BUI -C), [$signed_nd]],
    ['u16_to_u8', qw(-B 8BUI), [$u16_nd]],
    ['float_narrow', qw(-B 32BF), [$float_nd]],
    ['float_upcast', qw(-B 64BF), [$float_up]],
    ['infinite_nodata', qw(-B 64BF), [$inf_nd]],
    ['padded_tiles', qw(-B 16BUI -N 999 -t 50x50 -P -C), [$testraster]],
    ['aligned_overview', qw(-B 16BUI -N 999 -l 3 -C), [$ov_a, $ov_b]],
    ['avg_overview', qw(-B 16BUI -l 2 --overview-resampling average -C), [$avg_ov]],
    ['tile_origin', qw(--pixel-type=16BUI -N 999 -t 10x10 -A 2x-2 -l 2 -C), [$testraster]],
    ['half_carry', qw(-B 16BF -N 8191), [$half_carry]],
    ['fractional_nodata', qw(-B 16BSI), [$frac_nd]],
    # SQL reprojection
    ['projected_subbyte', qw(-B 1BB -s 4326:3857 -F --file-id 41), [$inf_nd]],
    ['projected_u8', qw(-B 8BUI -s 4326:3857), [$u16_nd]],
    # Client warp and COPY
    ['warp_nodata', qw(-B 16BUI -N 999 -s 4326:3857 --warp -Y), [$warp_nd]],
    ['warp_byte_nodata', qw(-B 16BUI -N 255 -s 4326:3857 --warp -Y), [$warp_byte]],
    ['warp_float_fallback', qw(-B 32BF -N -9999.9 -s 4326:3857 --warp -Y), [$warp_f32]],
    # Append band into existing table created by u16_to_u8
    ['u16_to_u8', qw(-B 16BUI --append-band), [$u16_nd]],
);

for my $case (@cases)
{
    my ($name, @options) = @$case;
    my $sources = pop @options;
    my $sql = File::Spec->catfile($tmpdir, "$name.sql");
    my $table = "$OPT_SCHEMA.pixel_type_$name";
    open(my $loader, '-|', raster2pgsql(), @options, @$sources, $table)
        or die "$name: could not start raster2pgsql: $!";
    open(my $out, '>', $sql) or die "$name: could not write $sql: $!";
    print {$out} $_ while <$loader>;
    close($loader) or die "$name: raster2pgsql failed";
    close($out) or die "$name: could not finish writing $sql: $!";
    load_sql_file($sql, 1) or die "$name: could not load raster2pgsql output";
}

1;
