# android/

Stage A1 code (docs/PHASES.md, docs/ANDROID.md):

- `launcher/` — `lord-droid`, the container launcher. It is developed and tested here (plan tests on made-up roots,
  then on test VMs). It moves into LordOS (`server/src/droid/`) only after hooks X1–X6 are approved.
- `agent/` — `lord-droidd`, the person's sandboxed host agent: a small binder client in C (list, launch, install from an
  fd, notifications, GSF id).
- `images.json` — the format of the signed image catalog (name, slot, size, SHA-256, source URL).

Nothing here downloads Google's apps or ARM translation libraries.

Prototype status (2026-12-06): `launcher/` holds a working `lord-droid` (start, stop, status, logs, shell) that boots
Waydroid's VANILLA images to the home screen in an unprivileged container on a test VM. See docs/ANDROID.md §8.2 and
docs/proto/droid-howto.md. Build: `make build/lord-droid`; tests: `make test`.

A1 (2026-12-06, docs/ANDROID.md §9.4): Android's sound through a filtering PulseAudio proxy (`pulse.h`,
`pulsefilter.c`, `pulseproxy.c`; one client "Android", microphone off until `lord-droid mic-on`), the hwcomposer's
input FIFOs in `/dev/input`, and the clipboard both ways over the standard Wayland data device.
