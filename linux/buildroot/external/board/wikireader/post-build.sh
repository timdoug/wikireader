#!/bin/sh
# Run by Buildroot on the target directory, $1, before the image is made.
set -eu

# fontconfig loads these rules from a directory compiled into the library,
# after /etc/fonts/fonts.conf, and every program with outline fonts parses
# all of them at start.
rm -rf "$1/usr/share/fontconfig/conf.avail" "$1/etc/fonts/conf.d"
# The browser uses the upright fonts.
rm -f "$1"/usr/share/fonts/dejavu/*Oblique.ttf \
	"$1"/usr/share/fonts/dejavu/*ExtraLight.ttf
# The interface designer of FLTK, the toolkit of Dillo.
rm -f "$1/usr/bin/fluid"
# OpenSSL finds a root certificate by the hash of the issuer in the
# directory. Dillo also reads the bundle where it exists, all of it at
# each start: 11 s of CPU time at 60 MHz.
rm -f "$1/etc/ssl/certs/ca-certificates.crt"
