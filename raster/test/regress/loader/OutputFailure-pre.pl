use strict;
use warnings;
use File::Spec;
use POSIX ();

our $TOP_SOURCEDIR;
my $raster = File::Spec->catfile($TOP_SOURCEDIR, 'raster', 'test', 'regress', 'loader', 'testraster.tif');
my $loader = raster2pgsql();

# /dev/full fails writes, including the last buffered write on close.
# Under MSYS2/Cygwin Perl sees /dev/full, while native raster2pgsql.exe maps it to \Device\Null.
if (-c '/dev/full' && $^O !~ /^(?:MSWin32|msys|cygwin)$/i)
{
    for my $args (
        ['-p', $raster, 'output_failure'],
        ['-Y', '-F', '-t', '5x5', $raster, 'output_failure'],
        ['-F', '-t', '5x5', $raster, 'output_failure'],
    )
    {
        my $pid = fork();
        defined $pid or die "fork failed: $!";
        if (!$pid)
        {
            if (!open(STDOUT, '>', '/dev/full'))
            {
                warn "open /dev/full: $!\n";
                POSIX::_exit(127);
            }
            if (!open(STDERR, '>', File::Spec->devnull()))
            {
                warn "open devnull: $!\n";
                POSIX::_exit(127);
            }
            exec $loader, @{$args};
            warn "exec $loader: $!\n";
            POSIX::_exit(127);
        }
        waitpid($pid, 0);
        die "raster2pgsql (@{$args}) returned unexpected status $? on failed output write" if $? != 256;
    }
}
1;
