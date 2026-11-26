#!/bin/sh
# tools/arttest/build.sh OUT.nex HOST PORT [N [DIR [IP]]]: the art download experiment (N pictures, 24 by default; DIR the folder
# on the server, "/" by default, "/shelf-test/" say)
here=$(cd "$(dirname "$0")" && pwd)
z88dk=${Z88DK:-$here/../../../z88dk-2.4}
out=$1
tmp=$(mktemp -d)
cat > "$tmp/at_config.h" <<EOT
#define AT_HOST "$2"
#define AT_PORT $3
#define AT_N ${4:-24}
#define AT_DIR "${5:-/}"
EOT
[ -n "$6" ] && echo "#define AT_IP \"$6\"" >> "$tmp/at_config.h"
env ZCCCFG=$z88dk/lib/config PATH=$z88dk/bin:/usr/bin:/bin zcc +zxn -vn -SO2 -clib=sdcc_iy -startup=30 \
    -I"$tmp" -I"$here/../../lib/zxnet" "$here/arttest.c" "$here/../../lib/zxnet/zxnet.c" -o "${out%.nex}" -create-app -subtype=nex -m
rm -rf "$tmp"
