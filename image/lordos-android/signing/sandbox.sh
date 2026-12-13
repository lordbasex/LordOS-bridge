# sandbox.sh — the bubblewrap sandboxes sign.sh runs the trusted otatools in, and the file handling around them
# (sourced; tests/test_signing.py runs them alone). Needs SIGNHOME (hidden in every sandbox), SCR (a directory the
# signing shell made for scratch dirs; never bound itself) and TOOLS (the extracted otatools: read-only everywhere).
#
# Mount order: /dev and /proc first. A later --dev /dev would hide the /dev/shm binds made before it (the
# passphrase file sits in /dev/shm), and the releasetools then prompt for every key instead.
#
# Rules: a no-key step writes only into its own fresh scratch dir (new_scratch), made by the shell just before and
# used by no other step and no trusted file. The shell reads a step's output only through take_file (a regular file,
# not a link) and writes only into paths that do not exist yet (put_file). The trusted lists (our certificate
# digests), the verified signed copy and the otatools live in directories no no-key sandbox can write. The shell's
# own PATH stays the system dirs (/usr/bin:/bin:/usr/sbin:/sbin); the otatools PATH exists only inside these
# sandboxes. Steps run one at a time and each sandbox has its own pid namespace, so nothing a step starts outlives it.

# a fresh scratch dir for one sandboxed step (with tmp/ for TMPDIR); prints its path
new_scratch() {
    local d
    d=$(mktemp -d "$SCR/s.XXXXXX") || return 1
    mkdir "$d/tmp" || return 1
    printf '%s\n' "$d"
}

# succeeds when $1 is a regular file and not a link (a sandbox's output, before the shell uses it)
take_file() {
    [ -f "$1" ] && [ ! -L "$1" ] || { echo "sign.sh: $1 is not a regular file (a link or missing)" >&2; return 1; }
}

# copies $1 to $2, which must not exist (not even as a dangling link); mode $3 (default 0600)
put_file() {
    if [ -e "$2" ] || [ -L "$2" ]; then echo "sign.sh: $2 already exists" >&2; return 1; fi
    install -m "${3:-0600}" -T -- "$1" "$2"
}

# A trusted otatools step without the keys: the signing home is hidden except its scratch dir (read-write) and TOOLS
# (read-only), /dev/shm (the passphrase dir) is empty, no network, clean environment.
#   sandboxed <scratch dir> [--ro PATH]... [--] cmd...   (--ro: one more path visible read-only)
sandboxed() {
    local scratch=$1 ro=()
    shift
    case $scratch in "$SCR"/s.*) ;; *) echo "sign.sh: sandboxed needs a scratch dir from new_scratch" >&2; return 2 ;; esac
    while [ $# -gt 0 ]; do
        case $1 in
            --ro) ro+=(--ro-bind "$2" "$2"); shift 2 ;;
            --) shift; break ;;
            *) break ;;
        esac
    done
    bwrap --ro-bind / / --dev /dev --proc /proc --tmpfs /tmp --tmpfs /dev/shm --tmpfs "$SIGNHOME" --bind "$scratch" "$scratch" \
        --ro-bind "$TOOLS" "$TOOLS" "${ro[@]}" \
        --unshare-all --die-with-parent --new-session --clearenv \
        --setenv PATH "$TOOLS/bin:/usr/bin:/bin:/usr/sbin:/sbin" --setenv HOME "$scratch" --setenv TMPDIR "$scratch/tmp" \
        --chdir "$scratch" -- "$@"
}

# Signing: a RAM copy of the keys read-write (the releasetools chmod every file they zip, the OTA certificate
# included, then restore it; the real key dir is never bound), the passphrase dir read-only, WORK read-write (the
# signed zip), TOOLS read-only. It runs before any no-key step, on the sanitized input only. Whatever the step does
# to the copy is thrown away; the certificates sign.sh accepts are read from the real key dir afterwards.
#   signing_sandbox <keys dir> <passphrase dir> cmd...
signing_sandbox() {
    local keys=$1 pw=$2
    shift 2
    bwrap --ro-bind / / --dev /dev --proc /proc --tmpfs /tmp --tmpfs /dev/shm --tmpfs "$SIGNHOME" --bind "$WORK" "$WORK" \
        --ro-bind "$TOOLS" "$TOOLS" --bind "$keys" "$keys" --ro-bind "$pw" "$pw" \
        --unshare-all --die-with-parent --new-session --clearenv \
        --setenv PATH "$TOOLS/bin:/usr/bin:/bin:/usr/sbin:/sbin" --setenv HOME "$WORK" --setenv TMPDIR "$WORK/tmp" \
        --setenv ANDROID_PW_FILE "$pw/pw" --chdir "$WORK" -- "$@"
}

# avbtool extract_public_key for one APEX payload key: that key file read-only, only a fresh scratch dir writable,
# TOOLS read-only, nothing else of the signing home. The public key is <scratch>/pubkey.
#   pubkey_sandbox <private key file> <scratch dir>
pubkey_sandbox() {
    case $2 in "$SCR"/s.*) ;; *) echo "sign.sh: pubkey_sandbox needs a scratch dir from new_scratch" >&2; return 2 ;; esac
    bwrap --ro-bind / / --dev /dev --proc /proc --tmpfs /tmp --tmpfs /dev/shm --tmpfs "$SIGNHOME" --ro-bind "$TOOLS" "$TOOLS" \
        --ro-bind "$1" "$1" --bind "$2" "$2" \
        --unshare-all --die-with-parent --new-session --clearenv \
        --setenv PATH "$TOOLS/bin:/usr/bin:/bin:/usr/sbin:/sbin" --setenv HOME "$2" --setenv TMPDIR "$2/tmp" \
        --chdir "$2" -- avbtool extract_public_key --key "$1" --output "$2/pubkey"
}
