# LordBridge

Run programs from other systems on [LordOS](https://lordos.org): **Android apps** (through our own Android image),
**Windows programs** (Wine) and **Windows games** (Proton through umu-run). Each one runs in its own isolated place,
with its own window on the LordOS desktop, its own Dock entry and its own row in the LordOS firewall. Engine versions
sit side by side and switch like `nvm`. macOS is research only.

Status (2026-12-07): **Android in progress.** Our own Android image (`lordos-android`, LineageOS 23.2 / Android 16)
is built as TEST images and runs Android apps as LordOS windows; the LordOS hooks for the Android MVP were approved on
2026-12-07 and are being written ([docs/PHASES.md](docs/PHASES.md)). Windows stages have not started.

Phase 0 (the `lordos-bridge` command: `detect`, `doctor`, the runtime layout) exists, and
a prototype of `lordos-bridge android` (the opt-in switch, verified image downloads, the guided Google Play flow and the
ARM translation profiles, with the privileged steps as stubs for the future LordOS hooks). The
Android stage-0 prototype was run on a test virtual machine ([docs/ANDROID.md](docs/ANDROID.md), "Prototype"). LordOS's
stage A1 (Settings → Android) installs one package from here, `lordos-bridge-android` (the launcher `lord-droid` and
`lord-droid-wm`; [packaging/README.md](packaging/README.md)); nothing else in LordOS depends on LordBridge.

```sh
make && make test
./build/lordos-bridge doctor                 # what this computer has for each engine
./build/lordos-bridge detect app.apk setup.exe --json
./build/lordos-bridge runtime list
./build/lordos-bridge android status --json   # the Android switch's state (the JSON a LordOS Settings page reads)
./build/lordos-bridge android hooks           # the LordOS hooks the Android stubs stand for
```

Building needs libcurl (`libcurl4-openssl-dev`); `make test` also needs `python3` (a local fixture server).
`docs/proto/manager-ui.md` describes the Android commands, their JSON status and the Settings and Store texts.

**Renamed:** the command was `lordbridge` until 2026-12-06; it is now `lordos-bridge` (the maintainer's order), with
its folders `~/.config/lordos-bridge`, `~/.local/share/lordos-bridge` and `/var/lib/lordos-bridge`. The project is still
called LordBridge in prose.

LordBridge is not a new Wine, Proton or Android. It detects, prepares, isolates and launches; the engines are theirs.

## How it relates to LordOS

LordBridge is a separate project with its own repository, release cycle and packages. LordOS keeps its own security
rules (its `AGENTS.md`): the desktop runs no commands, root goes only through closed `admin.c` actions, untrusted data
is parsed only by sandboxed helpers. LordBridge does not bend those rules. Everything it needs from LordOS is a short
list of **hooks**, each a reviewed exception that the LordOS maintainer approves before it is written. The list per
stage is in [docs/PHASES.md](docs/PHASES.md). Until a hook is approved, that part of LordBridge runs only from a
terminal, like any other user program.

The LordOS side of the plan is `docs/LORDBRIDGE.md` in the LordOS repository.

## What it never does

- It never ships, hosts or mirrors Google's apps (Play Store, Play Services) or ARM translation libraries (libndk,
  libhoudini). When a person wants them, the person asks, the files come from their publisher's own location, and
  their hash is checked. See [docs/SECURITY.md](docs/SECURITY.md).
- It never runs a root daemon of its own and never makes a host device world-writable.
- It never claims an app or a device works without testing it on LordOS.

## Documents

- [docs/PHASES.md](docs/PHASES.md): every stage, Android first, with deliverables, LordOS hooks and effort.
- [docs/ANDROID.md](docs/ANDROID.md): the Android design and the prototype's findings.
- [docs/ANDROID-IMAGE.md](docs/ANDROID-IMAGE.md): `lordos-android`, our own Android image.
- [docs/SECURITY.md](docs/SECURITY.md): the trust model.
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): how the pieces fit LordOS.
- [docs/RUNTIMES.md](docs/RUNTIMES.md): engine versions side by side and per-app pins.
- [docs/RFC-0-original-es.md](docs/RFC-0-original-es.md): the first proposal, kept for history (Spanish).
- [CONTRIBUTING.md](CONTRIBUTING.md): how to contribute (Developer Certificate of Origin).

## Layout

```
src/         the lordos-bridge command (C11): detect, doctor, runtimes, android; later apps and launch
tests/       C unit tests (run under AddressSanitizer and UBSan) and the android CLI test with its fixture server
android/     Android: container launcher, host agent, image catalog (stage A1)
store/       app and engine sources: the F-Droid index reader, signed catalogs (stage A1 and later)
manager/     the LordBridge Manager, a LordOS app (after the lord.bridge hook is approved)
packaging/   Debian packaging (the lordos-bridge .deb)
prototype/   scripts used for prototypes on test virtual machines, never on a person's computer
docs/        design documents
```

## Licence

MIT, the same as LordOS. See [LICENSE](LICENSE). The engines LordBridge launches (Wine, Proton, Waydroid's Android
images, F-Droid and its apps) keep their own licences, and LordBridge does not include them.
