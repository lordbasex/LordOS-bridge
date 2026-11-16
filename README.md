# LordBridge

Run programs from other systems on [LordOS](https://lordos.org) — Windows (Wine), Windows games (Proton), Android
(Waydroid) and, as research only, macOS — each in its own isolated place, with engine versions side by side and
switchable like `nvm`:

```sh
lordbridge runtime install wine 10.0      # phase 2
lordbridge runtime use wine 9.0           # the default version
lordbridge app add ~/Downloads/setup.exe  # phase 1: its own prefix, its own firewall row
lordbridge app pin notepad++ wine 10.0    # one app on another version
```

Status: **phase 0** — the command inspects and plans; it runs nothing yet.

```sh
make && make test
./build/lordbridge doctor                 # what this computer has for each engine
./build/lordbridge detect file.exe app.apk --json
./build/lordbridge runtime list
```

- [docs/PHASES.md](docs/PHASES.md) — the plan, phase by phase, with what each one needs from LordOS.
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — how it fits LordOS (its security rules come first).
- [docs/RUNTIMES.md](docs/RUNTIMES.md) — versions side by side, per-app pins and prefixes.
- [docs/RFC-0-original-es.md](docs/RFC-0-original-es.md) — the first proposal (written without LordOS's code at hand;
  ARCHITECTURE.md says what changed and why).

LordBridge is not a new Wine, Proton or Android. It detects, prepares, isolates and launches; the engines are theirs.
