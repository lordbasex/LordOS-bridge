# LordBridge

Run programs from other systems on [LordOS](https://lordos.org): **Android apps** (through Waydroid's Android images),
**Windows programs** (Wine) and **Windows games** (Proton through umu-run). Each one runs in its own isolated place,
with its own window on the LordOS desktop, its own Dock entry and its own row in the LordOS firewall. Engine versions
sit side by side and switch like `nvm`. macOS is research only.

Status: **early development.** Phase 0 (the `lordbridge` command: `detect`, `doctor`, the runtime layout) exists. The
Android stage-0 prototype was run on a test virtual machine ([docs/ANDROID.md](docs/ANDROID.md), "Prototype"). Nothing
in LordOS depends on LordBridge yet, and LordOS does not install it.

```sh
make && make test
./build/lordbridge doctor                 # what this computer has for each engine
./build/lordbridge detect app.apk setup.exe --json
./build/lordbridge runtime list
```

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
- [docs/SECURITY.md](docs/SECURITY.md): the trust model.
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): how the pieces fit LordOS.
- [docs/RUNTIMES.md](docs/RUNTIMES.md): engine versions side by side and per-app pins.
- [docs/RFC-0-original-es.md](docs/RFC-0-original-es.md): the first proposal, kept for history (Spanish).
- [CONTRIBUTING.md](CONTRIBUTING.md): how to contribute (Developer Certificate of Origin).

## Layout

```
src/         the lordbridge command (C11): detect, doctor, runtimes; later apps and launch
tests/       C unit tests (run under AddressSanitizer and UBSan)
android/     Android: container launcher, host agent, image catalog (stage A1)
store/       app and engine sources: the F-Droid index reader, signed catalogs (stage A1 and later)
manager/     the LordBridge Manager, a LordOS app (after the lord.bridge hook is approved)
packaging/   Debian packaging (the lordbridge .deb)
prototype/   scripts used for prototypes on test virtual machines, never on a person's computer
docs/        design documents
```

## Licence

MIT, the same as LordOS. See [LICENSE](LICENSE). The engines LordBridge launches (Wine, Proton, Waydroid's Android
images, F-Droid and its apps) keep their own licences, and LordBridge does not include them.
