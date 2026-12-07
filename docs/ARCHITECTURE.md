# LordBridge architecture (as it fits LordOS)

The first proposal (RFC-0) was written without LordOS's code. These are the facts it has to live with, and what they
change.

## LordOS facts that decide the design

1. **The desktop runs no commands.** lord-server never gives JavaScript a way to run a program; the exceptions are
   closed and listed in LordOS's AGENTS.md (the terminal, launching installed apps, `--app <id>`). So the LordBridge
   Manager (a LordOS app, React on QuickJS — not "HTML") cannot run `lordos-bridge` itself. It needs **one new, closed
   exception**: a `lord.bridge` family in lord-server that runs `/usr/lib/lordos/bin/lordos-bridge` with fixed verbs
   (`detect <fd>`, `run <app-id>`, `stop <app-id>`, `runtime list`…), arguments checked in C, never a shell. Needs the
   maintainer's review, like every exception.
2. **Root goes only through admin.c**, closed actions. Wine and Proton need no root. Android does (Waydroid's container
   and the binder module): each of those is a new admin.c action to review.
3. **Packages** are installed by LordOS's own engine (the Store), never apt. Debian's `wine` comes that way. Engine
   versions per user (phase 2) are downloads into the home folder: they need a signed catalog and a sandboxed
   downloader, like LordOS's blocklists — another reviewed network path.
4. **Windows programs draw through Xwayland**, which LordOS already starts on demand for X11 apps (xwm, scale, Dock
   matching by WM_CLASS). Wine's Wayland driver can come later.
5. **Isolation LordOS already has, per app:** a cgroup scope, Landlock, and the firewall's per-app rows (lord-netperm
   reads the scope). A Windows program launched in its own scope `lordos-bridge-<app>.scope` gets **its own firewall row**
   (allow, ask, block the network per Windows app) — something no other Linux launcher offers.
6. **Flatpak is supported on LordOS since 0.8.9** (approved 2026-11-19, with its own reviewed exceptions). Its
   pattern (an app source installed from the Store, a launch path built in C, a root-owned scope as the app's
   identity, a catalog parsed by a sandboxed helper) is the precedent LordBridge's Android hooks follow. Bottles stays
   out: LordBridge is its native counterpart with per-app firewall rows.
7. **Android uses Waydroid's images, not Waydroid's root side** (direction approved 2026-12-06): LordOS's own
   `lord-droid` launcher builds an unprivileged user-namespace container; see docs/ANDROID.md.

## Pieces

```
LordBridge Manager (LordOS app)         Files: "Open with LordBridge"     Dock / Search
            │  lord.bridge.* (closed exception, lord-server checks every argument)
            ▼
lordos-bridge (C, user process): detect · doctor · runtimes · apps · launch
            │  posix_spawn, fixed argv, its own scope, Landlock, firewall row
            ▼
engines: wine (system or a version) · umu-run + Proton · Android images (lord-droid via admin.c) · fex (ARM64)
```

- `src/detect.c` — what a file is, from its bytes only (ELF, PE with GUI/.NET/DLL, MSI, Mach-O, APK with its ABIs).
- `src/runtimes.c` — versions side by side and the default per engine (RUNTIMES.md).
- `src/doctor.c` — what this computer has for each engine.
- Later: `src/apps.c` (an app = prefix + engine + version + permissions), `src/launch.c` (spawn in its scope),
  `src/peicon.c` (the .exe's icon for the Dock), the Manager in LordOS's `apps/`.

## What we drop from RFC-0

- A daemon (`lordos-bridged`) and a JSON-RPC socket: lord-server is already the broker; one closed `lord.bridge` family is
  smaller and reviewed in one place.
- PlayOnLinux as an engine: PlayOnLinux 4 is unmaintained (Python 2) and its successor was abandoned. Its good idea —
  install recipes — comes back as LordBridge's own recipes (JSON, winetricks verbs).
- macOS apps as a product goal: Darling runs command-line Mach-O, not real GUI apps. It stays research with a no-go.
