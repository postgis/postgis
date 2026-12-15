use strict;
use warnings;
use File::Basename qw(dirname);
use File::Spec;

our $OPT_SCHEMA;

my $loader = raster2pgsql();
my $singular_source = File::Spec->catfile(dirname(__FILE__), 'LoaderStopsOnSingularAlignment.vrt');
die "Missing singular raster fixture: $singular_source" unless -r $singular_source;

for my $options ([], ['-l', '2'])
{
	open(my $pipe, '-|', $loader, @$options, $singular_source, $singular_source,
		"$OPT_SCHEMA.singular_alignment") or die "Could not start raster2pgsql: $!";
	my ($loaded, $committed);
	while (<$pipe>) {
		$loaded = 1 if /^INSERT INTO /;
		$committed = 1 if /^END;\s*$/;
	}
	close($pipe);
	die "raster2pgsql did not produce rows from the first raster" unless $loaded;
	die "raster2pgsql should exit with status 1 on singular alignment" unless $? == (1 << 8);
	die "raster2pgsql committed a load after an alignment error" if $committed;
}

# Each raster contains six 30x25 tiles. COPY with a row limit of one
# streams them before conversion completes, even without a transaction.
open(my $pipe, '-|', $loader, '--no-transaction', '--copy=1', '-t', '30x25',
	$singular_source, $singular_source, "$OPT_SCHEMA.singular_alignment")
	or die "Could not start raster2pgsql: $!";
my $batch_count = 0;
while (<$pipe>) {
	$batch_count++ if m{^\\\.\s*$};
}
close($pipe);
die "raster2pgsql should exit with status 1 on singular alignment" unless $? == (1 << 8);
die "raster2pgsql emitted $batch_count COPY batches; expected one raster's six batches"
	unless $batch_count == 6;

1;
