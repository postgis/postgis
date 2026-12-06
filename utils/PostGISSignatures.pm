package PostGISSignatures;

use strict;
use warnings;
use Exporter 'import';

our @EXPORT_OK = qw(strip_default read_signature_definition);

sub strip_default {
	my $line = shift;
	my @arguments = ();
	my $argument = '';
	my $depth = 0;
	my $quote = '';
	my $skip_default = 0;

	for (my $i = 0; $i < length($line); $i++) {
		my $character = substr($line, $i, 1);

		if ($quote ne '') {
			$argument .= $character unless $skip_default;
			if ($quote eq "'" && $character eq "\\" && $i + 1 < length($line)) {
				$argument .= substr($line, ++$i, 1) unless $skip_default;
			} elsif ($character eq $quote) {
				if ($i + 1 < length($line) && substr($line, $i + 1, 1) eq $quote) {
					$argument .= substr($line, ++$i, 1) unless $skip_default;
				} else {
					$quote = '';
				}
			}
		} elsif ($character eq "'" || $character eq '"') {
			$quote = $character;
			$argument .= $character unless $skip_default;
		} elsif ($depth == 0 && ($i == 0 || substr($line, $i - 1, 1) !~ /\w/) && substr($line, $i) =~ /^DEFAULT\b/i) {
			$skip_default = 1;
			$i += length('DEFAULT') - 1;
		} elsif ($character eq '(' || $character eq '[') {
			$depth++;
			$argument .= $character unless $skip_default;
		} elsif ($character eq ')' || $character eq ']') {
			$depth--;
			$argument .= $character unless $skip_default;
		} elsif ($character eq ',' && $depth == 0) {
			push(@arguments, $argument);
			$argument = '';
			$skip_default = 0;
		} else {
			$argument .= $character unless $skip_default;
		}
	}
	push(@arguments, $argument);

	return join(',', @arguments);
}

sub read_signature_definition {
	my ($defn, $input) = @_;
	my $pos = 0;
	my $depth = 0;
	my $quote = '';
	my $in_comment = 0;

	while (1) {
		for (; $pos < length($defn); $pos++) {
			my $character = substr($defn, $pos, 1);

			if ($in_comment) {
				$in_comment = 0 if $character eq "\n";
			} elsif ($quote ne '') {
				if ($quote eq "'" && $character eq "\\" && $pos + 1 < length($defn)) {
					$pos++;
				} elsif ($character eq $quote) {
					if ($pos + 1 < length($defn) && substr($defn, $pos + 1, 1) eq $quote) {
						$pos++;
					} else {
						$quote = '';
					}
				}
			} elsif ($character eq '-' && substr($defn, $pos, 2) eq '--') {
				$in_comment = 1;
				$pos++;
			} elsif ($character eq "'" || $character eq '"') {
				$quote = $character;
			} elsif ($character eq '(') {
				$depth++;
			} elsif ($character eq ')' && $depth > 0) {
				$depth--;
				return substr($defn, 0, $pos + 1) if $depth == 0;
			}
		}

		my $next_line = <$input>;
		die "Unexpected end of input while reading function/procedure signature\n"
			unless defined $next_line;
		$defn .= $next_line;
	}
}

1;
