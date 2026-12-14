#!/bin/bash
# lordos-android signing keys. Run ONLY as the signing user (never the build user, docs/ANDROID-IMAGE.md §6),
# on the signing host, into a 0700 directory; the keys never enter the repository, the maintainer's machine or
# another host. Uses only openssl (no code from the Android source tree).
#   make-keys.sh base <keydir>                          APK keys, private keys encrypted with one passphrase
#   make-keys.sh apex <keydir> <signed-or-unsigned target-files.zip>
#                                                       one container key + one payload key per APEX listed in
#                                                       META/apexkeys.txt (only the missing ones)
# Losing the platform key forces a /data wipe for everyone: back the key directory up (encrypted, offline).
set -euo pipefail
umask 077
SUBJECT='/C=AR/O=LordOS/OU=lordos-android/CN=lordos-android'
BASE_KEYS="releasekey platform shared media networkstack sdk_sandbox bluetooth nfc"
mode=${1:?usage}; KEYS=${2:?key dir}
mkdir -p "$KEYS" "$KEYS/apex"
chmod 700 "$KEYS" "$KEYS/apex"
[ "$(stat -c %U "$KEYS")" = "$(id -un)" ] || { echo "key dir must belong to the signing user" >&2; exit 1; }

passphrase() {
    if [ -z "${PASS:-}" ]; then
        read -rsp "lordos-android key passphrase: " PASS; echo
        [ ${#PASS} -ge 16 ] || { echo "passphrase too short (16+)" >&2; exit 1; }
    fi
}

# <name>: RSA-4096 private key as encrypted PKCS#8 DER (.pk8) + self-signed certificate (.x509.pem).
apk_key() {
    local k=$1
    [ -f "$k.pk8" ] && [ -f "$k.x509.pem" ] && return 0
    local tmp; tmp=$(mktemp -d /dev/shm/lak.XXXXXX); trap 'rm -rf "$tmp"' RETURN
    openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:4096 -out "$tmp/key.pem"
    openssl req -new -x509 -sha256 -key "$tmp/key.pem" -out "$k.x509.pem" -days 10000 -subj "$SUBJECT"
    PASS=$PASS openssl pkcs8 -topk8 -inform PEM -outform DER -in "$tmp/key.pem" -out "$k.pk8" \
        -v2 aes-256-cbc -passout env:PASS
}

case $mode in
    base)
        passphrase
        for k in $BASE_KEYS; do apk_key "$KEYS/$k"; done
        ;;
    apex)
        TF=${3:?target-files.zip}
        passphrase
        unzip -p "$TF" META/apexkeys.txt | sed -n 's/^name="\([^"]*\)".*/\1/p' | while read -r apex; do
            n=${apex%.apex}; n=${n%.capex}
            case $n in *[!A-Za-z0-9._-]*) echo "odd APEX name: $n" >&2; exit 1 ;; esac
            apk_key "$KEYS/apex/$n"
            # Payload (AVB) key: avbtool needs it unencrypted; it lives only in this 0700 directory, which
            # should sit on an encrypted volume mounted only while signing (§6).
            [ -f "$KEYS/apex/$n.pem" ] || openssl genrsa -out "$KEYS/apex/$n.pem" 4096
        done
        # Mainline modules' own APKs (inside their APEXes, e.g. AdServicesApk) are signed with a certificate of
        # their module (packages/modules/<m>/.../<name>.x509.pem in META/apkcerts.txt), not with one of the
        # base keys: one key each, named after that certificate (sign.sh maps every APK that uses it).
        mkdir -p "$KEYS/apk" && chmod 700 "$KEYS/apk"
        unzip -p "$TF" META/apkcerts.txt | sed -n 's/.*certificate="\(packages\/modules\/[^"]*\)\.x509\.pem".*/\1/p' \
            | grep -v '/tests\?/' | sort -u | while read -r c; do
            n=${c##*/}
            case $n in *[!A-Za-z0-9._-]*) echo "odd certificate name: $n" >&2; exit 1 ;; esac
            apk_key "$KEYS/apk/$n"
        done
        ;;
    *) echo "usage: make-keys.sh base|apex <keydir> [target-files.zip]" >&2; exit 2 ;;
esac
for c in "$KEYS"/*.x509.pem "$KEYS"/apex/*.x509.pem "$KEYS"/apk/*.x509.pem; do
    [ -f "$c" ] && echo "$(openssl x509 -in "$c" -noout -fingerprint -sha256 | cut -d= -f2)  ${c#$KEYS/}"
done
