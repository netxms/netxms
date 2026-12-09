#!/usr/bin/env perl
#
# Pack the images of one Windows build, their PDBs and the SDK DLLs the
# installers ship into a flat zip for minidump analysis.
#
# Usage: debugbundle.pl <bin dir> <SDK staging dir> <build tag properties>
#                       <platform> <build type> <output dir>
#

use strict;
use warnings;
use File::Basename;
use File::Temp qw(tempfile);
use IO::Compress::Zip qw($ZipError);

die "Usage: debugbundle.pl <bin dir> <SDK staging dir> <properties file> <platform> <build type> <output dir>\n"
   unless @ARGV == 6;
my ($binDir, $sdkDir, $propertiesFile, $platform, $buildType, $outDir) = @ARGV;

open(my $props, '<', $propertiesFile) or die "ERROR: cannot read $propertiesFile: $!\n";
my $version;
while (<$props>)
{
   $version = $1 if /^NETXMS_VERSION=(\S+)/;
}
close($props);
die "ERROR: NETXMS_VERSION not found in $propertiesFile\n" unless defined $version;

die "ERROR: SDK staging folder $sdkDir not found\n" unless -d $sdkDir;

sub ListFiles
{
   my ($dir, $pattern) = @_;
   opendir(my $dh, $dir) or die "ERROR: cannot read $dir: $!\n";
   my @files = sort grep { /$pattern/ && -f "$dir/$_" } readdir($dh);
   closedir($dh);
   return map { "$dir/$_" } @files;
}

my @images = ListFiles($binDir, qr/\.(dll|exe|nsm|ddr|ncd|nxm|ndd|pdsd)$/i);
die "ERROR: no images in $binDir\n" unless @images;
my @missing = grep { !-f "$_.pdb" } @images;
die "ERROR: images without PDB (build from a clean output tree):\n" . join('', map { "   $_\n" } @missing) if @missing;

my @sdkFiles = ListFiles($sdkDir, qr/\.(dll|exe)$/i);
push(@sdkFiles, ListFiles("$sdkDir/CRT", qr/\.(dll|exe)$/i)) if -d "$sdkDir/CRT";

my %sources;
foreach my $path (map({ ($_, "$_.pdb") } @images), @sdkFiles)
{
   my $key = lc(basename($path));
   die "ERROR: name collision: $sources{$key} and $path\n" if exists $sources{$key};
   $sources{$key} = $path;
}

my $output = "$outDir/netxms-$version-$platform-$buildType-debug-bundle.zip";
my ($tempHandle, $tempOutput) = tempfile("$output.XXXXXX", UNLINK => 0);
binmode($tempHandle);
my @members = sort { lc(basename($a)) cmp lc(basename($b)) } values(%sources);
my $zipped = IO::Compress::Zip::zip(\@members => $tempHandle, FilterName => sub { $_ = basename($_) }, Zip64 => 1, BinModeIn => 1);
my $closed = close($tempHandle);
my $closeError = $!;
if (!$zipped || !$closed)
{
   unlink($tempOutput);
   die "ERROR: cannot write $tempOutput: " . ($zipped ? $closeError : $ZipError) . "\n";
}
if (!rename($tempOutput, $output))
{
   my $error = $!;
   unlink($tempOutput);
   die "ERROR: cannot rename $tempOutput to $output: $error\n";
}
printf("Debug bundle: %s (%d images, %d SDK files)\n", $output, scalar(@images), scalar(@sdkFiles));
