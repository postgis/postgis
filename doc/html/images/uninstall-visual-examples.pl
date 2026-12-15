#!/usr/bin/env perl
use strict;
use warnings;

use Encode qw(encode_utf8);
use Errno qw(ENOENT ENOTEMPTY EEXIST);
use JSON::PP qw(decode_json);

my ($dir) = @ARGV;
die "usage: $0 INSTALLED_VISUAL_DIRECTORY\n" unless defined $dir;

# Use the installed manifest because the build cache may have changed or been cleaned.
die "Visual example directory is a symbolic link: $dir\n" if -l $dir;
my $manifest = "$dir/manifest.json";
exit 0 unless -f $manifest && !-l $manifest;
open my $input, '<:raw', $manifest or die "Cannot read $manifest: $!\n";
my $entries = decode_json(do { local $/; <$input> });
close $input;
die "Invalid figure list in $manifest\n"
	unless ref $entries eq "ARRAY" && !grep { ref $_ ne "HASH" } @$entries;

my @ids = map { $_->{id} } grep { exists $_->{id} } @$entries;
foreach my $id (@ids)
{
	die "Invalid figure ID in $manifest\n"
		unless defined $id && !ref $id && $id ne '' && $id !~ m{[/\\\0]};
}

foreach my $path ((map { "$dir/" . encode_utf8($_) . ".svg" } @ids), "$dir/manifest.xml", $manifest)
{
	next if unlink($path) || $! == ENOENT;
	die "Cannot remove $path: $!\n";
}

exit 0 if rmdir($dir) || $! == ENOENT || $! == ENOTEMPTY || $! == EEXIST;
die "Cannot remove $dir: $!\n";
