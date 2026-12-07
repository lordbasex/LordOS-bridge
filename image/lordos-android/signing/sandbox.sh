# sandbox.sh — the bubblewrap sandboxes sign.sh runs the trusted otatools in (sourced; tests/test_signing.py runs
# them alone). Needs SIGNHOME (hidden in every sandbox), WORK (the only writable place of a no-key step) and TOOLS
# (the extracted otatools: read-only everywhere, outside WORK, so a step that is compromised by crafted build
# content can't plant a program the next step or the signing shell would run). The signing shell's own PATH stays
# /usr/bin:/bin; the otatools PATH exists only inside these sandboxes.

# A trusted otatools step without the keys: the signing home is hidden except WORK (read-write) and TOOLS
# (read-only), /dev/shm (the passphrase dir) is empty, no network, clean environment.
#   sandboxed [--ro PATH]... [--] cmd...      (--ro: one more path visible read-only, e.g. the verified tree)
sandboxed() {
    local ro=()
    while [ $# -gt 0 ]; do
        case $1 in
            --ro) ro+=(--ro-bind "$2" "$2"); shift 2 ;;
            --) shift; break ;;
            *) break ;;
        esac
    done
    bwrap --ro-bind / / --tmpfs /tmp --tmpfs /dev/shm --tmpfs "$SIGNHOME" --bind "$WORK" "$WORK" \
        --ro-bind "$TOOLS" "$TOOLS" "${ro[@]}" \
        --dev /dev --proc /proc --unshare-all --die-with-parent --new-session --clearenv \
        --setenv PATH "$TOOLS/bin:/usr/bin:/bin" --setenv HOME "$WORK" --setenv TMPDIR "$WORK/tmp" \
        --chdir "$WORK" -- "$@"
}

# Signing: the keys and the passphrase dir read-only, WORK read-write (the signed zip), TOOLS read-only.
#   signing_sandbox <keys dir> <passphrase dir> cmd...
signing_sandbox() {
    local keys=$1 pw=$2
    shift 2
    bwrap --ro-bind / / --tmpfs /tmp --tmpfs /dev/shm --tmpfs "$SIGNHOME" --bind "$WORK" "$WORK" \
        --ro-bind "$TOOLS" "$TOOLS" --ro-bind "$keys" "$keys" --ro-bind "$pw" "$pw" \
        --dev /dev --proc /proc --unshare-all --die-with-parent --new-session --clearenv \
        --setenv PATH "$TOOLS/bin:/usr/bin:/bin" --setenv HOME "$WORK" --setenv TMPDIR "$WORK/tmp" \
        --setenv ANDROID_PW_FILE "$pw/pw" --chdir "$WORK" -- "$@"
}

# avbtool extract_public_key for one APEX payload key: that key file read-only, only the output directory writable
# (not WORK), TOOLS read-only, nothing else of the signing home.
#   pubkey_sandbox <private key file> <output dir> <output name>
pubkey_sandbox() {
    bwrap --ro-bind / / --tmpfs /tmp --tmpfs /dev/shm --tmpfs "$SIGNHOME" --ro-bind "$TOOLS" "$TOOLS" \
        --ro-bind "$1" "$1" --bind "$2" "$2" \
        --dev /dev --proc /proc --unshare-all --die-with-parent --new-session --clearenv \
        --setenv PATH "$TOOLS/bin:/usr/bin:/bin" --setenv HOME /tmp --setenv TMPDIR /tmp \
        --chdir /tmp -- avbtool extract_public_key --key "$1" --output "$2/$3"
}
