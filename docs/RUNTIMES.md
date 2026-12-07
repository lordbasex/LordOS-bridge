# Versions side by side (like nvm)

```
~/.local/share/lordos-bridge/
  runtimes/wine/10.0/          a Wine build (bin/wine, lib/…), verified before it is used
  runtimes/wine/9.0/
  runtimes/proton/GE-Proton10-4/
  prefixes/<app>/              one Windows "C:" per app (or per group the person makes)
~/.config/lordos-bridge/
  defaults.json                { "wine": "10.0", "proton": "GE-Proton10-4" }   ← lordos-bridge runtime use
  apps/<app>.json              { "engine": "wine", "version": "9.0", … }       ← lordos-bridge app pin
```

Which version an app runs: its pin, else the engine's default, else the newest installed, else `system` (Debian's
wine, Steam's Proton). Names are checked before they become paths (`lb_name_ok`).

`runtime install` (phase 2) downloads only what a **signed LordOS catalog** lists (name, version, URL, size, SHA-256),
through a sandboxed downloader, and unpacks with path checks (no `..`, no links out). Sources: Wine builds and
GE-Proton releases. Nothing is installed without the person's OK; `runtime remove` refuses a version an app pins.
