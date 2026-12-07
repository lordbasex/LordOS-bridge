#!/bin/sh
# GPU test only (docs/ANDROID.md §9.3). Downloads Debian's weston 14 and the libraries it needs that a LordOS
# computer does not have, and unpacks them into <dir> without installing anything (no root). gpu-test.sh runs
# that weston headless, on llvmpipe, in a user namespace where /dev/dri is an empty tmpfs: the test compositor
# never opens a GPU node, only the Android container does.
# Usage: fetch-weston.sh <dir>
set -eu
dir=${1:?usage: fetch-weston.sh <dir>}
mkdir -p "$dir/debs" "$dir/root"
cd "$dir/debs"
apt-get download weston libweston-14-0 libaml0t64 libdisplay-info2 libneatvnc0 libseat1 libxcb-composite0
for d in *.deb; do dpkg-deb -x "$d" "$dir/root"; done
L="$dir/root/usr/lib/x86_64-linux-gnu"
LD_LIBRARY_PATH="$L:$L/weston" ldd "$dir/root/usr/bin/weston" | grep 'not found' && exit 1
echo "weston unpacked in $dir/root"
