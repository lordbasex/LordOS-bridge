# LordBridge phases

Each phase ends with something a person can use and check. Effort is rough, for one developer with Claude.

| Phase | What | Needs from LordOS | Feasibility | Effort |
|---|---|---|---|---|
| **0** | repo, `detect`, `doctor`, runtime layout, docs | nothing | done | — |
| **1 · Wine** | `app add/run/stop`, a prefix per app, Debian's wine from the Store, Xwayland, the .exe's icon in the Dock, "Open with LordBridge" in Files, Manager app | the `lord.bridge` exception (review) | **high** | 2–3 weeks |
| **2 · Versions** | `runtime install/use/remove`, per-app pins, winetricks verbs, recipes | signed catalog + sandboxed downloader (review) | **high** | 2 weeks |
| **3 · Proton / games** | umu-run + GE-Proton outside Steam, Steam's own games listed, DXVK/VKD3D, gamepads, per-game FPS cap | Vulkan (there), gamepad input in Xwayland (check) | **medium-high** | 2–4 weeks |
| **4 · Android** | Waydroid: binder module, container start/stop, APK install, one window per app | 2–3 root actions in admin.c (review), Waydroid's Wayland windows on lord-server (test) | **medium-low** | 4–8 weeks |
| **5 · ARM64** | FEX / Box64 on the Raspberry Pi 5 for x86 Linux and Wine | FEX packages, Pi 5 testing | medium | 3+ weeks |
| **6 · macOS** | Mach-O inspector; Darling for command-line tools | none | **low** (GUI apps: no-go) | research |

## Phase 1 in detail (the first useful one)

1. `lordbridge app add <file.exe>` → an app id, a prefix in `prefixes/<id>`, the engine and version chosen, the icon
   taken from the PE's resources (parsed like `detect`, in a sandbox).
2. `lordbridge app run <id>` → `posix_spawn` of wine with a fixed argv, `WINEPREFIX` set, in scope
   `lordbridge-<id>.scope` (its firewall row), Landlock: its prefix and the folders the person allowed.
3. LordOS: `lord.bridge.run(id)` etc. in lord-server (closed, checked), the Manager app (library, add, settings,
   logs), a `.desktop` per app so the Dock, Search and the session restore treat it as any Linux app.
4. Checks: Notepad++, 7-Zip, a .NET program, an MSI installer; logs redacted; uninstall leaves nothing.
