#!/bin/sh
# Generates lordos-android's own signing keys ON THE BUILD VM ONLY. They never enter the repository
# (.gitignore), the maintainer's machine or any other host. Losing them means a new key set: Android
# then refuses to update apps signed with the old platform/shared/media keys, so /data must be wiped.
#   make-keys.sh <aosp tree> <key dir, e.g. /srv/lordos-android/keys>
set -eu
TOP=${1:?aosp tree}; KEYS=${2:?key dir}
umask 077
mkdir -p "$KEYS"
SUBJECT='/C=AR/O=LordOS/OU=lordos-android/CN=lordos-android'
for k in releasekey platform shared media networkstack sdk_sandbox bluetooth nfc; do
    [ -f "$KEYS/$k.pk8" ] && continue
    # make_key asks for a password; an empty one keeps CI-free unattended builds possible on the VM.
    # The VM disk is the protection; see docs/ANDROID-IMAGE.md §6.
    echo | "$TOP/development/tools/make_key" "$KEYS/$k" "$SUBJECT" || true
    test -f "$KEYS/$k.pk8"
done
# APEX keys: one per updatable module we ship, created on first build by build.sh (avbtool).
sha256sum "$KEYS"/*.x509.pem
