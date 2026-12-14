use strict;
use warnings;
use File::Spec;
use IPC::Open3;
use Symbol qw(gensym);

our $TOP_SOURCEDIR;

my $raster = File::Spec->catfile(
	$TOP_SOURCEDIR,
	'raster', 'test', 'regress', 'loader', 'OutDBBandIndex257.tif'
);
sub expect_band_index_rejection
{
	my ($description, @args) = @_;
	my $stdout;
	my $stderr = gensym();
	my $pid = open3(undef, $stdout, $stderr, raster2pgsql(), @args);
	local $/;
	my $stdout_output = <$stdout> // '';
	my $stderr_output = <$stderr> // '';
	waitpid($pid, 0);
	my $status = $?;

	die "raster2pgsql accepted unsupported out-db band 257 ($description)"
		if $status == -1 || ($status & 127) || ($status >> 8) != 1;
	die "raster2pgsql failed for an unexpected reason ($description): $stderr_output $stdout_output"
		unless $stderr_output =~ /Out-db band index 256 is outside the supported range 0\.\.255/;
}

expect_band_index_rejection('explicit selection', '-R', '-b', '257', $raster, 'loadedrast');
expect_band_index_rejection('default all-bands selection', '-R', $raster, 'loadedrast');

1;
