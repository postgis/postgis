use strict;
use warnings;
use File::Path qw(make_path);
use File::Spec;

our $TOP_BUILDDIR;

# Build a tiny valid GTX grid locally: four big-endian doubles, two
# big-endian int32 dimensions, then big-endian float32 shifts.
my $test_dir = "$TOP_BUILDDIR/.tmp/proj_access";
make_path($test_dir);
my $target = "$test_dir/external.gtx";
open my $grid, '>:raw', $target or die "could not create PROJ fixture $target: $!";
print {$grid} pack('d>d>d>d>NN', -90, -180, 60, 120, 4, 4);
print {$grid} pack('f>', 1) for 1..16;
close $grid or die "could not finish PROJ fixture $target: $!";

for my $kind (qw(horizontal vertical))
{
	$ENV{"POSTGIS_PROJ_ACCESS_" . uc($kind)} = $target;
	$ENV{"POSTGIS_PROJ_ACCESS_" . uc($kind) . "_REL"} =
		File::Spec->abs2rel($target, "$TOP_BUILDDIR/regress/core");
}

1;
