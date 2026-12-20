#!/usr/bin/env perl
use strict;
use warnings;

use File::Path qw(make_path);
use MIME::Base64 qw(decode_base64);

my ($source, $target, $asset_dir) = @ARGV;
die "usage: $0 SOURCE TARGET ASSET_DIR\n" unless defined $asset_dir;

open my $in, '<:raw', $source or die "Cannot read $source: $!\n";
my $svg = do { local $/; <$in> };
close $in;

make_path($asset_dir);

sub run_quiet {
	open my $old_out, '>&', \*STDOUT or return system(@_);
	open my $old_err, '>&', \*STDERR or return system(@_);
	open STDOUT, '>', '/dev/null';
	open STDERR, '>', '/dev/null';
	my $rc = system(@_);
	open STDOUT, '>&', $old_out;
	open STDERR, '>&', $old_err;
	close $old_out;
	close $old_err;
	return $rc;
}

sub webp_to_png {
	my ($webp_path, $png_path, $frame_path) = @_;
	for my $tool ('magick', 'convert') {
		if (run_quiet($tool, "${webp_path}[0]", $png_path) == 0 && -s $png_path) {
			return 1;
		}
		unlink $png_path;
	}
	if (run_quiet('webpmux', '-get', 'frame', '1', $webp_path, '-o', $frame_path) == 0 && -s $frame_path) {
		my $ok = run_quiet('dwebp', $frame_path, '-o', $png_path) == 0 && -s $png_path;
		unlink $frame_path;
		return 1 if $ok;
		unlink $png_path;
	}
	unlink $frame_path;
	if (run_quiet('dwebp', $webp_path, '-o', $png_path) == 0 && -s $png_path) {
		return 1;
	}
	unlink $png_path;
	return 0;
}

my $index = 0;
$svg =~ s{((?:xlink:)?href)=(['"])data:image/(png|gif|jpe?g|webp);base64,([^'"]+)\2}{
	my ($attribute, $quote, $extension, $encoded) = ($1, $2, $3, $4);
	$extension = 'jpg' if $extension eq 'jpeg';
	++$index;
	my $path;
	if ($extension eq 'webp') {
		my $webp_path = sprintf('%s/embedded-image-%03d.webp', $asset_dir, $index);
		my $frame_path = sprintf('%s/embedded-image-%03d-frame1.webp', $asset_dir, $index);
		$path = sprintf('%s/embedded-image-%03d.png', $asset_dir, $index);
		open my $out, '>:raw', $webp_path or die "Cannot write $webp_path: $!\n";
		print {$out} decode_base64($encoded);
		close $out;
		webp_to_png($webp_path, $path, $frame_path)
			or die "Cannot convert embedded WebP $webp_path to PNG\n";
		unlink $webp_path;
	} else {
		$path = sprintf('%s/embedded-image-%03d.%s', $asset_dir, $index, $extension);
		open my $out, '>:raw', $path or die "Cannot write $path: $!\n";
		print {$out} decode_base64($encoded);
		close $out;
	}
	qq{$attribute=$quote$path$quote};
}gex;

open my $out, '>:raw', $target or die "Cannot write $target: $!\n";
print {$out} $svg;
close $out;
