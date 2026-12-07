# Android devices and privacy (stage A3 prototype)

Agent "droid-devices", 2026-12-06. Test VM only: Proxmox VM **151 `lbr-devices`** (a full clone of 148
`lbr-droid`, 4 GB, e.g. 192.168.0.43, `ssh lbr-devices`). Nothing here runs on a person's computer, and nothing here is
written in LordOS yet: every LordOS hook below is a proposal for the maintainer's review.

The rule for all three devices: **Android gets nothing by default.** Each device is lent by the person's decision,
with LordOS's own prompt and capture indicator, and can be taken back at any time. Android's own per-app permission
question still applies on top; it is never the only gate.

## 1. Camera

### Design

Android never sees a real camera, a host `/dev/video*` node, or a permission change on one.

```
real camera ──(lord-server: camera permission for "Android", capgate_video_open)──▶ lord-media job
   "android camera" (sandboxed, fds only) ── MJPEG ──▶ v4l2loopback device, card "LordOS Android"
                                                         │
          admin.c android-camera lend: a NEW device node in Android's private /dev ("video0",
          cameraserver:camera 0660) + the cgroup device filter for that one major:minor
                                                         ▼
          Waydroid's external camera HAL (camera.provider@2.7-external) sees it by inotify ─▶ cameraserver ─▶ apps
```

- The loopback is LordOS's own device (like LordOS Studio's `/dev/video50`): only lord-media writes it, and only while
  the camera is lent and an Android reader holds it (v4l2loopback's client usage, as `mstudio` already does).
- **Lend** = `lord-droid camera <uid> lend`:
  - finds the person's loopback by QUERYCAP: driver `v4l2 loopback`, major 81, card exactly `LordOS Android <uid>`
    (one device per person, so one person's frames can't reach another person's Android) or the shared
    `LordOS Android`, which is refused as soon as the computer has more than one person. Never another camera.
  - runs under an exclusive `flock` of `/run/lordos-android/camera.lock` (root 0600) for the whole check → filter →
    node sequence, and the same for a return.
  - who holds a loopback is decided by a **root-owned lease**, `/run/lordos-android/camera-<major>-<minor>.lease`
    (`uid=<n>`, 0600, outside every container), never by what a container's `/dev` says. Lending is refused while
    another person holds the lease and their Android runs; an unreadable or malformed lease counts as held; a lease
    whose holder's Android no longer runs is stale (its `/dev` died with it) and is taken over. The lease is released
    only after a return that reset the filter and left no node. The other authority is the other units' cgroup filter:
    a unit whose `DeviceAllow` names the device holds it (a container can't open a device its filter doesn't allow,
    whatever its `/dev` contains). Another container's `/dev` belongs to that person, so it is never allowed to deny
    someone their **own** loopback: it is scanned only for the shared `LordOS Android` device, where a filter that
    can't be read or a scan that is inconclusive (its depth or entry caps, a directory it can't open) counts as held.
    Tested: another uid's container with 5000 entries and nesting past the cap in its `/dev` does not block lending
    `LordOS Android <uid>`, and does block the shared device (`prototype/android/camera-dos-test.sh`).
  - sets the unit's device filter to its baseline plus that one node (`systemctl set-property --runtime`, the list
    emptied first with `DeviceAllow=`).
  - creates the node **inside the container's mount namespace** (a child `setns`es into it, so every path and every
    symlink resolves inside the container; Android's root owns that `/dev` and could swap names). The node is made
    with its final mode in one `mknodat` (umask 0, `0660`) under a staging name the HAL ignores, then handled only
    through an `O_PATH|O_NOFOLLOW` fd whose inode was checked (character device, exactly the loopback's rdev, on the
    container's `/dev` tmpfs, one link): ownership with `fchownat(fd, "", AT_EMPTY_PATH)` to cameraserver:camera, the
    final name `video0` with `linkat(fd, "", AT_EMPTY_PATH)`. That link is the `IN_CREATE` the HAL opens on; a node
    chowned after it appears is refused by the HAL (measured), and a chown or chmod by name could have been
    redirected by the container (security review of 03c459c: fixed).
- **Return** = the device filter goes back to its baseline first (no new open can succeed), then every character
  device with the loopback's rdev anywhere in the container's `/dev` tmpfs is unlinked (the container can hard-link
  the node inside its `/dev`, never out of it). The HAL drops the camera and cameraserver **evicts the app using it**
  (measured: `Client for camera ID 100 evicted due to device status change from HAL`). lord-media stops writing.
- **Fds already open are not revoked**: v4l2loopback has no way to revoke an open fd, and LordOS keeps
  `/dev/v4l2loopback` unused (no deleting and re-adding the device). What closes the gap: the HAL closes its own fd
  when the node goes (the eviction above), Android apps can't open the node themselves (cameraserver:camera 0660), and
  LordOS stops writing, so a reader that kept an fd gets no new frame. Recreating the device is a module reload when
  nobody uses it (the Studio package's rule), not done here.
- Test: `prototype/android/camera-test.sh` (root, on the test VM): node owner and mode, the filter while lent and
  after return (baseline kept), extra hard links removed on return, ten lend/return rounds while Android's root
  keeps replacing `/dev/.lord-camera` and `/dev/video0` with symlinks to a host path (the host file is unchanged),
  then Android lists and drops the camera; the lease (root 0600, released after return), another person's live
  lease refusing the lend with no node made, an unreadable lease refusing it, a stale lease taken over, and the shared
  device refused once a second person exists (a temporary user on the VM). All pass on VM 151. Not covered: two
  people's containers really running at once (binder is global, so one Android per computer today).

### What ran on VM 151

| Step | Result |
|---|---|
| v4l2loopback 0.15 (Debian DKMS) `devices=1 video_nr=48 card_label="LordOS Android" exclusive_caps=1 max_buffers=4` | loaded |
| frames | `prototype/android/camfeed.py` (stands in for lord-media): MJPEG 1280x720 written with `write()` |
| lend | Android lists the camera: `dumpsys media.camera` "Number of camera devices: 1" |
| open from an app | LineageOS's Aperture opens it (Active Camera Clients: `org.lineageos.aperture`), the HAL configures the stream |
| preview | black: Android's software gralloc (`ro.hardware.gralloc=default`, this VM has no render node) can't allocate the camera's YV12 buffers (`GraphicBufferAllocator: Failed to allocate (1280 x 720) format 842094169 usage 20930`). Expected to work with `--gpu` (gbm gralloc); **not tested** (needs a VM with a render node, e.g. VM 116 `lordos-gpu`). |
| return while in use | camera removed, the app's client evicted at once |

Two findings that shape the LordOS side:

1. **Android 13's external camera HAL takes MJPEG only.** YUYV fails (`initOutputCharsKeys: Init supported format list
   failed`). lord-media must encode MJPEG for this job (it already links FFmpeg's encoders) — LordOS Studio's loopback
   writer is YUYV and can't be reused as is.
2. **v4l2loopback 0.15 reports MJPEG `sizeimage` = width × height × 4**, and the HAL refuses any buffer over
   width × height × 2 (`V4L2 buffer size: 3686400 looks invalid. Expected maximum size: 1843200`). On the test VM only,
   the DKMS source was patched (MJPEG `depth` 32 → 16, `v4l2loopback_formats.h`) and the module rebuilt. LordOS needs a
   decision: carry that one-line patch (x86 would need our own DKMS package; the Pi kernel already builds v4l2loopback
   from source), send it upstream, or patch the HAL in our own image builds (A5).

## 2. Sensors (accelerometer, light; orientation follows)

### Design

Waydroid's vendor image declares `android.hardware.sensors@1.0::ISensors/default` and ships a HAL that only serves a
stub when `waydroid.stub_sensors_hal=1`; with `0` it steps aside so a host process can register the real one (that is
how Waydroid's own GPL `waydroid-sensors` works, through libgbinder and sensorfw). LordOS's version:

- **`lord-droidhal`** (here `android/hal/droidhal.c`, MIT, written from the HIDL interface, no Android library and no
  libgbinder, which Debian doesn't package): registers `ISensors/default` with Android's hwservicemanager over the
  hwbinder fd and answers sensorservice. Only `BINDER_WRITE_READ`, `BINDER_VERSION`, `BINDER_SET_MAX_THREADS`; every
  incoming parcel is read with bounds checks (`tests/droidhal_test.c`, fuzz target `tests/droidhal_fuzz.c`).
- Callers: `/dev/hwbinder` is 0666 in the container and Android runs without SELinux, so any app could call the
  HAL. The ISensors and IGnss methods answer only Android's `system` uid (`--system-uid`, the euid the kernel
  reports in droidhal's own user namespace); everyone else gets `EX_SECURITY`. The HIDL base methods
  (`interfaceChain`, `ping`, ...) answer anyone, since hwservicemanager calls them while registering. The GNSS
  callback has one owner, the process that set it, until its binder dies (a death notification frees it for the
  restarted system_server); `setCallback`, `start` and `stop` from another process are refused. `poll` never holds
  more than one looper thread and returns empty after a second when no sensor is active. Re-run on the test VM with
  the gate (`--system-uid 1073742824`, 2026-12-07): both HALs registered, sensorservice activated the accelerometer
  and `dumpsys sensorservice` lists it, system_server set the GNSS callback (and replaced it, same owner), no caller
  refused.
- Readings come **from lord-server**, never from sysfs or a device opened by the helper: lord-server already reads the
  IIO accelerometer for automatic rotation (`server/src/hw/accel.c`, mount matrix applied, the screen's frame); the
  ambient light sensor would be one more sysfs read there (`in_illuminance_raw`/`_input`). They are sent only while the
  person lends "motion and light sensors" to Android; when not lent the sensors stay listed in Android but report
  nothing.
- Orientation: Android derives device orientation and auto-rotate from the accelerometer itself; a gyroscope or
  magnetometer would be one more entry each when LordOS reads one.

### What ran on VM 151 (no IIO device in the VM: synthetic tilt)

- `lord-droid start --sensors 1000` writes `waydroid.stub_sensors_hal=0`; `droidhal` started from the host registers:
  `hwservicemanager add(android.hardware.sensors@1.0::ISensors/default): status 0, registered`. **A host process
  serves a HAL to the unprivileged container across the user namespace** (Android sees pid 0 and the overflow uid;
  hwservicemanager accepts it, SELinux being off in the container).
- sensorservice connects (`poll(0)` liveness poke, `getSensorsList`, `activate`, `batch`), and
  `dumpsys sensorservice` lists `LordOS accelerometer` and `LordOS light` with live events
  (`-5.49, 8.13, 0.40` … the synthetic tilt), activated by Android's window manager for rotation. Boot completes
  normally.
- The first try hung system_server: sensorservice's `poll(0)` must return at once (fixed), and extra binder threads
  must use `BC_ENTER_LOOPER`, not `BC_REGISTER_LOOPER` (fixed).

## 3. Location

### Design

LordOS has **no location service** today: the weather widget uses a city the person chose from the offline GeoNames
list (`server/src/fetch/geocities.h` `geo_lookup` gives its latitude and longitude). So the privacy-first source is
exactly that: **"Lend my approximate location to Android: <city>"**, off by default; Android gets the city centre
with an accuracy of ~5 km, never a GPS fix, Wi-Fi scan or IP lookup of the host. A precise source (a GPS receiver
through gpsd, GeoClue) would be a separate decision and a new dependency; not proposed.

- Android needs a GNSS HAL. Waydroid's vendor image declares none, and Android's HIDL clients look up only declared
  HALs. `lord-droid --location` binds an edited copy of `/vendor/etc/vintf/manifest.xml` with one more `<hal>`
  (`android.hardware.gnss@1.0::IGnss/default`) — the same mechanism and review as the two init files of X17.
- The same `lord-droidhal` registers `IGnss/default` and, while Android has GNSS started **and** a place is lent,
  calls the framework's `IGnssCallback.gnssLocationCb` once a second (lat/lon + horizontal accuracy, UTC time).
  Taking the place back stops the fixes at once. Every `getExtension*` answers "none".
- The capture indicator gets a "location" row while Android's GNSS is started with a place lent (droidhal tells
  lord-server on start/stop).

### What ran on VM 151

- Booted with `--sensors --location`: Android's framework found the declared HAL, called the ten `getExtension*`
  methods (all null), `setCallback` (a callback handle received and held with `BC_INCREFS`/`BC_ACQUIRE`), and
  `injectTime`; `dumpsys location` shows the `gps` provider enabled, backed by `GnssService`, boot normal.
- **Not verified: a fix reaching an app.** Nothing built into LineageOS asks the `gps` provider (Aperture's location
  tagging was not triggered), and installing a GPS test app (GPSTest from F-Droid, `com.android.gpstest.osmdroid`
  3.11.0) into the test VM's Android **was refused by the permission system**, so that step stopped there. Next step:
  install it through the reviewed path (F-Droid index check) or with the maintainer's OK, then check
  `dumpsys location` "last location" and the app's fix.

## 4. LordOS hooks and AGENTS.md exceptions this needs (proposals)

| # | Hook | Kind |
|---|---|---|
| X19 | admin.c `android-camera lend\|return` (uid from the session): runs `lord-droid camera <uid> lend\|return` with argv built in C; lend checks the loopback by QUERYCAP (driver + card "LordOS Android <uid>" or the single shared "LordOS Android" + major 81), refuses one held by another person's container, `DeviceAllow` for that node only; the node is created from inside the container's mount namespace and handled only through a checked `O_PATH` fd; return resets the filter to the baseline and removes every node with that rdev from the container's `/dev`; never a host node bound, never a permission change on a host node | root action |
| X20 | v4l2loopback devices **"LordOS Android <uid>"**, one per person (or one "LordOS Android" on a single-person computer), e.g. from `lordos-studio-camera`'s conffile or its own Store item; LordOS opens them only after checking driver, card and major like `loopback_open` | package / module config |
| X21 | v4l2loopback's MJPEG `sizeimage` (w×h×4 → w×h×2): carry a one-line patch (own DKMS build on x86, the Pi build already from source) or upstream it, or patch the HAL in our own images (A5) | kernel module patch |
| X22 | lord-media job "android camera": the real camera's fd from lord-server (after the `camera` permission for app `android`, the "no camera" restriction, `capgate_video_open`), the loopback's fd, MJPEG out with `write()`; ioctls V4L2 class only; writes only while v4l2loopback reports a reader (Studio's hub pattern) | helper job (existing helper, new job) |
| X23 | Android as a **capture app**: the camera, sensors and location lend switches in Settings → Android are person-only and `'never'` for Hands (`CAPTURE_APPS` rules, `hands_capture_on_refused` for each switch, refused while an agent drives input); `--hands-qa` desktops never lend (capgate) | Hands / capture rules |
| X24 | capture indicator: a camera row when Android's cameraserver holds the loopback (`camera_scan_holders` already names readers by cgroup: `lordos-android-<uid>` → "Android"), a location row while Android's GNSS runs with a place lent, a "Turn off" on both that returns the device | indicator |
| X25 | **`lord-droidhal`**, a new sandboxed helper: hwbinder fd from admin.c (X4 extended to `hwbinder`), a socket to lord-server; seccomp allows only `BINDER_WRITE_READ`, `BINDER_VERSION`, `BINDER_SET_MAX_THREADS` (X8's filter), no paths, no network; parcels parsed as untrusted (parser tests + fuzz) | new helper |
| X26 | lord-server sends readings to `lord-droidhal` only while lent: accelerometer from `hw/accel.c`, ambient light from a new sysfs read (`in_illuminance_*` of an IIO light sensor, same rules as accel.c: sysfs only, no library), the lent place from `geo_lookup` of the chosen city (coarse, never a GPS or network lookup) | lord-server feature |
| X17+ | `lord-droid --location` binds an edited copy of `/vendor/etc/vintf/manifest.xml` (one GNSS `<hal>` added) | image modification (joins X17) |
| X6+ | `lord-droid --sensors`: `waydroid.stub_sensors_hal=0` (Android's stub steps aside) | container option |
| — | Android per-app permissions (camera, location) stay Android's own second question; mirror them in Settings → Privacy later (A3 list) | UI |

## 5. Files

- `android/launcher/devices.c`: camera lend/return; `droid_cam_caps_ok` and the baseline device filter `droid_device_allow` in `plan.c` (tested in `tests/droid_test.c`); `prototype/android/camera-test.sh` on the VM.
- `android/launcher/main.c`: `camera <uid> lend|return`, `--sensors`, `--location`; `container.c`: the manifest edit.
- `android/hal/droidhal.c`: ISensors@1.0 + IGnss@1.0 over raw hwbinder (`build/droidhal`).
- `prototype/android/camfeed.py`: the test pattern writer (MJPEG) for the loopback.

## 6. Run it (VM 151)

```sh
sudo modprobe v4l2loopback devices=1 video_nr=48 card_label="LordOS Android" exclusive_caps=1 max_buffers=4   # patched DKMS (§1)
sudo lord-droid start --multiwin --sensors --location 1000
sudo touch /run/lbr-hal.in
# --system-uid: Android's system (AID 1000) as droidhal sees it; from the host, the container's base + 1000
# (base_uid in `lord-droid status 1000`: 1073741824 for uid 1000, so 1073742824)
sleep 12; sudo systemd-run --unit=lbr-droidhal --collect sh -c 'tail -n +1 -f /run/lbr-hal.in | droidhal --gnss --system-uid 1073742824'
mkdir -p /tmp/camframes && gst-launch-1.0 -q videotestsrc pattern=ball num-buffers=60 ! video/x-raw,width=1280,height=720 ! timeoverlay ! jpegenc ! multifilesink location=/tmp/camframes/f%05d.jpg
sudo systemd-run --unit=lbr-camfeed --collect python3 ~/lbr/prototype/android/camfeed.py /dev/video48 /tmp/camframes 15
sudo lord-droid camera 1000 lend          # ... return
echo "place -34.6037 -58.3816 5000" | sudo tee -a /run/lbr-hal.in      # "noplace" takes it back
sudo lord-droid shell 1000 dumpsys sensorservice | head -30
```

Options go **before** the uid (`start --sensors 1000`); after it they are ignored.
