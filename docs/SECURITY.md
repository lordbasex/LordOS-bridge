# LordBridge security model

LordBridge runs other systems' programs (Android apps, Windows programs and games) on a LordOS computer. Those
programs are untrusted. LordOS's rules (its `AGENTS.md`) come first; this document says how LordBridge stays inside
them.

## 1. What we never ship

- **Google's apps** (Play Store, Google Play Services, Google Services Framework) are licensed by Google only to device
  makers with a GMS agreement. LordBridge never includes, hosts, mirrors, re-signs or repackages them, in this
  repository, its releases, its packages, its catalogs' payloads or its test data.
- **ARM translation libraries** (Google's libndk_translation, Intel's libhoudini) are proprietary and have no licence
  to redistribute. Same rule.
- **Microsoft's Windows Subsystem for Android** images and community repackages of them (WSABuilds and similar): not
  used at all, not even as a download target (Microsoft's licence binds them to Windows, and they are unmaintained
  since 2025-03-05).

## 2. Downloads that the person starts

When a person wants one of those components, the flow is always:

1. The person asks for it, in a card that says what it is, who publishes it, its licence, and what it will not do
   (for example: "the device is not Play Protect certified; banking apps, Google Wallet and DRM video will not work").
   Off by default.
2. The file comes from its publisher's own location (for Google Play: the Waydroid project's GAPPS image, the same file
   `waydroid init -s GAPPS` downloads on any distribution; for ARM translation: Google's own ChromeOS or emulator
   image). Never from a third-party mirror without a pinned hash.
3. LordBridge's **signed catalog** pins its name, size and SHA-256. A file that does not match is refused. Downloads
   run in a sandboxed fetcher with fixed hosts, no redirects to other hosts, and a size cap.
4. Removing it is one button, and the person's data goes to the Trash first.

Google account registration (the "uncertified device" page) is done by the person, with their own account, in their
own browser. LordBridge shows the device id with a Copy button and opens Google's fixed URL; it never handles the
person's Google credentials.

## 3. Root

- LordBridge has **no root daemon** and no setuid program. Root steps (loading `binder_linux` with its devices,
  installing a verified image, starting and stopping the Android container) go only through **closed LordOS `admin.c`
  actions**: fixed program paths, arguments checked on the root side, the caller's uid taken from the session, never
  from an argument. Each action is a reviewed exception in LordOS's `AGENTS.md` before it is written.
- Waydroid's own root side (`waydroid-container.service`, a Python daemon on the system bus, a privileged LXC
  container, `chmod 777` on `/dev/dri/renderD*`, `/dev/video*` and other host nodes, a bridge with NAT and dnsmasq)
  is **not used** in the product. The prototype used it on a test virtual machine only, to see what Android needs
  (docs/ANDROID.md, "Prototype").

## 4. Containers and isolation

- **Android** runs in a user-namespace container started by LordOS's `lord-droid` launcher: root inside is an
  unprivileged uid outside (a dedicated subuid range per person); a root-owned scope `lordos-android-<uid>.scope` with
  memory and pids limits; seccomp; a bounded capability set (never `sys_module`, `sys_rawio`, `sys_boot`); device
  access only through new inodes in the container's private `/dev` plus a cgroup device filter (the three binder
  nodes and, with GPU acceleration, one DRM render node the person can open themselves: `renderD*` only, never
  `card*`, checked by device number and sysfs on the root side; docs/ANDROID.md §9.3). No cameras, no
  uinput, no uevents, never a permission change on a host node. Network through `pasta`, so the LordOS firewall sees
  one row "Android" with Allow / Ask / Block; outgoing only, and the gateway is never mapped to the host's loopback
  (`--no-map-gw`, `--map-host-loopback none`), so Android apps can't reach services listening on the host's
  127.0.0.1; DNS reaches a loopback resolver only through one forwarded address (docs/ANDROID.md). Where AppArmor is on, pasta runs under
  Debian's own profile for it, enforced and unchanged. One shared
  folder (`~/Android`), nothing else of the home folder. Every mount of the container is private (no propagation in
  either direction; checked before Android starts, fail closed), so nothing Android mounts appears in the host's
  mount namespace (docs/ANDROID.md §9.2).
- **Windows programs** run as the person, in their own scope `lordos-bridge-<app>.scope` (their own firewall row), with
  Landlock limited to their prefix and the folders the person allowed.
- Android's windows reach lord-server through a dedicated `wp_security_context` socket, so lord-server knows they are
  sandboxed and hides trusted-only protocols from them.
- Android's sound never gets the person's PulseAudio socket: a filtering proxy in `lord-droid`, running as the person
  under seccomp, passes only playback, the microphone (off until the person allows it, always the default source)
  and the stream's own controls, names the client "Android", and refuses modules, other apps' streams, volumes and
  shared memory (docs/ANDROID.md §9.4).

- The sensors and location bridge (`droidhal`) answers the IGnss and ISensors methods only for Android's `system`
  uid (system_server): `/dev/hwbinder` is open to every app in the container, which runs without SELinux. The GNSS
  callback has a single owner until its binder dies, so no other process can take the lent place or stop the
  framework's feed, and a sensors `poll` never holds more than one binder thread nor waits forever.

## 5. Untrusted data

APK and PE headers, the F-Droid index, Android's binder transactions and replies and engine catalogs are untrusted.
They are parsed in C with bounds checks, in sandboxed helpers that receive file descriptors (never paths), and each
parser has unit tests and a fuzz target. The F-Droid index is accepted only with a valid signature from the key
pinned for that repository; what was read under one key (entry, index, catalog) is kept per id and key, removed
with the repository, and a cached catalog is used only when it names the key pinned now. The anti-replay floor of
each id under each key (`floors/<id>.<fp>`) outlives the repository, so removing and re-adding it under the same key
doesn't reset it; the flat state of earlier versions is carried over when its cached entry still verifies under the
pinned key, and starts over only under another key. File names that
`lordos-bridge detect` prints are escaped (control bytes, bidi overrides and invalid UTF-8 as `\xNN`), so a hostile
name can't send escape sequences to the terminal or forge a verdict line.

## 6. The desktop runs no commands

The LordBridge Manager and the Store are LordOS apps. They cannot run programs. They call a closed family of native
calls (`lord.bridge.*`, `lord.android.*`) whose arguments lord-server checks in C (app ids, package names by grammar,
no paths from the caller, no shell). That family is itself a reviewed exception.

## 7. Known limits we state, not hide

- Android 13 (LineageOS 20) images get security patches later than phones do.
- Binder is a kernel driver reachable from Android apps; a binder bug is a kernel bug.
- Apps that need Play Integrity's device verdict (banking, Wallet, DRM video, many games with anti-cheat) do not work
  on any Linux container or virtual machine.

## Reporting a vulnerability

Write to the LordOS maintainer privately (see the LordOS repository's `SECURITY.md`); do not open a public issue.
