use strict;
use warnings;
use File::Path qw(remove_tree);

our $TOP_BUILDDIR;

remove_tree("$TOP_BUILDDIR/.tmp/proj_access");
delete $ENV{POSTGIS_PROJ_ACCESS_HORIZONTAL};
delete $ENV{POSTGIS_PROJ_ACCESS_VERTICAL};
delete $ENV{POSTGIS_PROJ_ACCESS_HORIZONTAL_REL};
delete $ENV{POSTGIS_PROJ_ACCESS_VERTICAL_REL};
