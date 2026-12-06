# android/

Stage A1 code (docs/PHASES.md, docs/ANDROID.md):

- `launcher/` — `lord-droid`, the container launcher. It is developed and tested here (plan tests on made-up roots,
  then on test VMs). It moves into LordOS (`server/src/droid/`) only after hooks X1–X6 are approved.
- `agent/` — `lord-droidd`, the person's sandboxed host agent: a small binder client in C (list, launch, install from an
  fd, notifications, GSF id).
- `images.json` — the format of the signed image catalog (name, slot, size, SHA-256, source URL).

Nothing here downloads Google's apps or ARM translation libraries.
