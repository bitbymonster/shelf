#!/bin/sh
# tools/cardbench/build.sh OUT.nex: the card-reading experiment (cardbench.c)
here=$(cd "$(dirname "$0")" && pwd)
z88dk=${Z88DK:-$here/../../../z88dk}
out=$1
env ZCCCFG=$z88dk/lib/config PATH=$z88dk/bin:/usr/bin:/bin zcc +zxn -vn -SO2 -clib=sdcc_iy -startup=30 \
    "$here/cardbench.c" -o "${out%.nex}" -create-app -subtype=nex
