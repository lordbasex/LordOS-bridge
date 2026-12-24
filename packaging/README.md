# packaging/

Debian packaging (Debian 13 "trixie", amd64 and arm64). Three packages, kept apart:

- **`lordos-bridge`** (not packaged yet): the command, at `/usr/lib/lordos/bin/lordos-bridge`, and its documents.
- **`lordos-bridge-android`** ([lordos-bridge-android/](lordos-bridge-android/)): the Android launcher that LordOS's
  stage A1 runs. Settings → Android installs it by name (`pkg-install lordos-bridge-android`, LordOS
  `sdk/androidsys.js`) from the LordOS APT repository.
- **`lordos-android-image`** ([lordos-android-image/](lordos-android-image/)): the Android images that
  `lordos-bridge-android` depends on, amd64 only. Settings → Android installs both in one `pkg-install`.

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
  `admin.c`: `android-binder` (modprobe), `android-start`/`-stop`/`-freeze`, `android-remove`. The images come in
  `lordos-android-image` (below).
- **No systemd unit files.** `lord-droid start <uid>` creates `lordos-android-<uid>.service` itself with
  `systemd-run --collect` (a transient unit that goes away when it stops).
- **No folders under `/var` or `/run`.** `/var/lib/lordos/android/` (with `images/` and `<uid>/`) is made and checked by
  admin.c and lord-droid (root's, mode 0755, never writable by others); `/run/lordos-android/<uid>/state` by
  lord-droid at start. Removing the package therefore leaves each person's Android data: it goes only through
  Settings → Android → Remove (`android-remove data|all`). The two image files belong to `lordos-android-image`
  and go when that package is removed.
- **Not `droidhal`** (the sensors and location prototype, stage A3) nor the `lordos-bridge` command.

Depends: libc6 (from `dpkg-shlibdeps`), `passt` (`/usr/bin/pasta`), `iproute2` (`/usr/sbin/ip`), `util-linux`
(`/usr/bin/nsenter`), `systemd` (`systemd-run`, `systemctl`, `journalctl`): the fixed programs lord-droid runs. And
`lordos (>= 0.8.10.3)`, the first LordOS whose Settings → Android → Remove Android Completely leaves the images to the
package engine (an older one's `android-remove all` deletes `/var/lib/lordos/android/images`, the files of
`lordos-android-image`, behind dpkg); a test build against an earlier LordOS test build passes its own `--lordos-min`. And `lordos-android-image (>= 17.0~b25b), lordos-android-image (<< 18~)`: the image series this
`lord-droid` was tested with. dpkg enforces a version range only for Depends, so the bridge and an image of another
Android series never land together; the next series is a new bridge with a new range.

The person-to-root step (decision B, approved by the maintainer on 2026-12-08): `lord-droid run`, the root supervisor
of a running Android, listens on `/run/lordos-android/<uid>/ctl.sock` (the person's, mode 0600, SO_PEERCRED checked) and
serves only closed verbs: `list`, `icon`, `launch`, `info`, `share`, `share-targets`, `settings`, `resize`
(`android/launcher/ctlproto.h`), each argument checked again on the root side (package grammar and Android's own
installed list, drop ids, MIME types, the settings' values, sizes). `lord-droid-wm` is its client: no Waydroid command
anywhere, and `sync` reads Android's list and icons through `list` and `icon` (no change to the modes of
`/var/lib/lordos/android/<uid>`). Each entry's Exec is `/usr/lib/lordos/bin/lord-droid-wm launch <package>`; the next
sync rewrites entries an older version wrote with `/usr/bin/waydroid` and removes its `lordos-android.desktop`.

### Building

```sh
packaging/lordos-bridge-android/build.sh <output folder>                       # release: 0.0.3
packaging/lordos-bridge-android/build.sh --suffix +ws233 <output folder>       # test build: 0.0.3+ws233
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

## lordos-android-image

What it installs (amd64 only; the images are x86_64):

| Path | Mode | Read by |
|---|---|---|
| `/var/lib/lordos/android/images/system.img` | `0644 root:root` | `lord-droid`, which mounts it read-only for each person's container (`DROID_IMAGES`, `android/launcher/droid.h`) |
| `/var/lib/lordos/android/images/vendor.img` | `0644 root:root` | the same |
| `/usr/share/doc/lordos-android-image/{copyright,changelog.gz}` | `0644` | |

Data only: no maintainer scripts, no Depends. `lord-droid` still writes its `.image-info` record in that folder; dpkg
doesn't own it, so it stays after a removal and shows nothing once the images are gone. Files in that folder that
belong to no package (images copied by hand on a test machine) are replaced by dpkg when the package is installed.

Version: `<android>.0~b<build>` for a test build of the image (`17.0~b25b`, the b25b image QA rounds 14 and 15 ran),
`<android>.0+b<build>` for a signed release (`17.0+b26`). `~` sorts before the plain version and `+` after it, so
`17.0~b25b << 17.0+b26 << 17.0+b27 << 18~`: every release replaces every test build and stays in the bridge's range, and
a test build made later (`17.0~b27`) never replaces a release. The build number is the one LordOS's Settings shows
(`ro.lordos.image.build`). A new image does not need a new bridge as long as it stays
in the bridge's range.

### Building

```sh
packaging/lordos-android-image/build.sh <sign.sh's output folder> <output folder>          # a release: 17.0+b26
packaging/lordos-android-image/build.sh --test-keys <image folder> <output folder>         # a test build: 17.0~b26
#   <image folder>  what build-host.sh collect or sign.sh leaves in dist/: lordos-android[-TEST]-{system,vendor}.img
#                   and SHA256SUMS listing both
#   --version V     needed only for images without a build number (before b26); one that disagrees with the image is refused
#   --test-keys     required for images signed with the AOSP test keys (ro.build.tags=test-keys), refused otherwise;
#                   without it the image must be a user build with ro.build.tags=release-keys
#   --commit REV    the commit whose control.in, copyright and time are used (HEAD by default)
```

- Each image is checked against `SHA256SUMS` while it is copied into the package, and again after it is unpacked
  from the built `.deb`. The Android major of `--version` must match `ro.build.version.release` in the system image
  (read with `debugfs`, no mount and no root).
- The `.deb` must stay under 4 GiB (LordOS's package engine keeps a `.deb`'s size in 32 bits); a bigger one is refused.
- Reproducible: `SOURCE_DATE_EPOCH` is the commit's time, owner, modes and times are fixed, and xz runs with preset 9
  and more than one thread, so the same images and commit give the same `.deb`.
- The images are large: the staging folder is made under `$TMPDIR`, which must have room for them (not a small
  tmpfs). xz -9 on a 2.7 GB image takes several minutes.
- Lintian runs (errors and warnings fail the build) when it is installed.
- Needs `dpkg-dev`, `e2fsprogs` (`debugfs`) and `git`.

The package is published in the LordOS APT repository only when the image changes (`tools/release/apt-repo.sh` in
LordOS), and an image of a new Android series only together with the bridge whose range accepts it.
