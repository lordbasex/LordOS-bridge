#!/bin/sh
# Test VM only (lbr-droid, a Proxmox test VM). Downloads Waydroid's official VANILLA system image and MAINLINE vendor image
# (x86_64, LineageOS 20) from the URLs and SHA-256 published by Waydroid's OTA server, checks each hash, unzips the
# raw ext4 images. No GApps, no ARM translators.
# Usage: fetch-images.sh <dir>
set -eu
dir=${1:?usage: fetch-images.sh <dir>}
mkdir -p "$dir"; cd "$dir"
fetch() { # $1 = OTA json URL; takes the newest entry
	json=$(curl -fsS --proto '=https' "$1")
	name=$(printf '%s' "$json" | sed -n 's/.*"filename": "\([^"]*\)".*/\1/p' | head -1)
	sum=$(printf '%s' "$json" | sed -n 's/.*"id": "\([0-9a-f]\{64\}\)".*/\1/p' | head -1)
	url=$(printf '%s' "$json" | sed -n 's/.*"url": "\([^"]*\)".*/\1/p' | head -1)
	case "$url" in https://sourceforge.net/projects/waydroid/files/*) ;; *) echo "unexpected url $url" >&2; exit 1;; esac
	[ -f "$name" ] || curl -fL --proto '=https' --retry 3 -o "$name.part" "$url"
	[ -f "$name.part" ] && mv "$name.part" "$name"
	echo "$sum  $name" | sha256sum -c -
	echo "$sum  $name" >> SHA256SUMS
	unzip -o -q "$name"
}
fetch https://ota.waydro.id/system/lineage/waydroid_x86_64/VANILLA.json
fetch https://ota.waydro.id/vendor/waydroid_x86_64/MAINLINE.json
ls -l *.img
