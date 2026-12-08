# packaging/

Debian packaging (Debian 13 "trixie", amd64 and arm64). Two packages, kept apart:

- **`lordos-bridge`** (not packaged yet): the command, at `/usr/lib/lordos/bin/lordos-bridge`, and its documents.
- **`lordos-bridge-android`** ([lordos-bridge-android/](lordos-bridge-android/)): the Android launcher that LordOS's
  stage A1 runs. Settings → Android installs it by name (`pkg-install lordos-bridge-android`, LordOS
  `sdk/androidsys.js`) from the LordOS APT repository.

## lordos-bridge-android

What it installs, and who runs it:

| Path | Mode | Run by |
|---|---|---|
| `/usr/lib/lordos/bin/lord-droid` | `0755 root:root` | LordOS `admin.c`'s closed `android-*` actions, as root (`DROIDA_PROG`, `server/src/droid/droid_admin.h`) |
| `/usr/lib/lordos/bin/lord-droid-wm` | `0755 root:root` | lord-server, as the person (`DSH_PROG`, `server/src/droid/droidshare.h`) |
| `/usr/share/doc/lordos-bridge-android/{copyright,changelog.gz}` | `0644` | |

LordOS refuses to run either program unless it is a regular file (not a link) owned by root, writable by nobody else,
and executable; `build.sh` checks the same in the built `.deb`.

What it does **not** contain, on purpose:

- **No maintainer scripts.** Installing it loads no kernel module and starts nothing. Every root step stays in LordOS's
  `admin.c`: `android-binder` (modprobe), `android-image-get`/`-install` (the images), `android-start`/`-stop`/`-freeze`,
  `android-remove`.
- **No systemd unit files.** `lord-droid start <uid>` creates `lordos-android-<uid>.service` itself with
  `systemd-run --collect` (a transient unit that goes away when it stops).
- **No folders under `/var` or `/run`.** `/var/lib/lordos/android/` (with `images/` and `<uid>/`) is made and checked by
  admin.c and lord-droid (root's, mode 0755, never writable by others); `/run/lordos-android/<uid>/state` by
  lord-droid at start. Removing the package therefore leaves the images and each person's Android data: they go only
  through Settings → Android → Remove (`android-remove data|all`).
- **Not `droidhal`** (the sensors and location prototype, stage A3) nor the `lordos-bridge` command.

Depends: libc6 (from `dpkg-shlibdeps`), `passt` (`/usr/bin/pasta`), `iproute2` (`/usr/sbin/ip`), `util-linux`
(`/usr/bin/nsenter`), `systemd` (`systemd-run`, `systemctl`, `journalctl`): the fixed programs lord-droid runs. And
`lordos (>= 0.8.10.1+ws233)`, the first LordOS test build with stage A1; the final lower bound is decided at release
(`--lordos-min`).

Known gap (narrowed 2026-12-08): `lord-droid-wm` no longer runs Waydroid anywhere. `launch`, `info`, `share` and
`share-targets` run `/usr/lib/lordos/bin/lord-droid app <the caller's uid> …` (fixed argv, no shell), and `sync`/`watch`
read Android's own export at `/var/lib/lordos/android/<uid>/data/lordos/icons` (no link followed); each entry's Exec is
`/usr/lib/lordos/bin/lord-droid-wm launch <package>`, and the next sync rewrites entries an older version wrote with
`/usr/bin/waydroid` (and removes its `lordos-android.desktop`). What is still missing is the step between the person and
root: lord-server runs `lord-droid-wm` as the person, while `lord-droid app …` needs root to enter Android's namespaces,
and `/var/lib/lordos/android/<uid>` is root's 0700. No approved path covers that yet (`admin.c` has no app action; the
supervisor has no socket), so on LordOS these verbs answer "needs root" until the maintainer chooses one (the options are
in the report of 2026-12-08: closed `admin.c` actions, or a per-person socket of `lord-droid run`, or lord-droidd).

### Building

```sh
packaging/lordos-bridge-android/build.sh <output folder>                       # release: 0.0.2
packaging/lordos-bridge-android/build.sh --suffix +ws233 <output folder>       # test build: 0.0.2+ws233
#   --lordos-min VERSION   Depends: lordos (>= VERSION)     --commit REV   another commit than HEAD
#   --debug-dir DIR        where lord-droid.debug and lord-droid-wm.debug go
#                          (default <output>/lordos-bridge-android_<version>_<arch>.debug)
```

- The version is `LB_VERSION` in `src/main.c`, plus `--suffix +wsNNN` for a test build. `0.0.2+ws233` sorts after
  `0.0.2`: bump `LB_VERSION` for a release that has to replace a test build.
- It builds from `git archive` of the commit, never from the working tree, so uncommitted changes are not in the
  package and the same commit gives the same `.deb`, byte for byte (`SOURCE_DATE_EPOCH` is the commit's time; the
  compiler maps the build folder to `.`; owner, modes and times are fixed; xz with one thread).
- Compiler flags: `dpkg-buildflags` with `hardening=+all` (PIE, full RELRO, bind now, stack protector, fortify).
- The binaries are stripped; the debug info goes to separate `.debug` files, linked with `.gnu_debuglink` and matched
  by build id.
- The machine's own architecture only: build the arm64 package on arm64.
- Lintian runs (errors and warnings fail the build) when it is installed.
- Needs `make`, a C compiler, `dpkg-dev`, `binutils` and `git`.

The package is published in the LordOS APT repository with LordOS's release (`tools/release/apt-repo.sh` in LordOS).
