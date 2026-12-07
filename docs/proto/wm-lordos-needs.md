# Android windows on LordOS: what the prototype saw, and what LordOS must change

Agent "wm", 2026-12-06. Test VM only: PROXMOX_HOST VM 148 `lbr-droid` (shared with agent "droid"), LordOS 0.8.10~ws231,
headless lord-server 1280x800, Android from Waydroid's VANILLA lineage-20.0 images started by our `lord-droid`
(`--multiwin`), software rendering (SwiftShader, no render node in the VM). F-Droid apps only: F-Droid 2000053,
Markor 164 and Material Files 40, each checked against F-Droid's index-v2 SHA-256. Screenshots are in
`~/Pictures/LordOS QA/lordbridge-wm/` (the file names are given below). Nothing here edits the LordOS repository. The
only LordOS change is the patch in `docs/proto/patches/`, tested on the VM with a test binary.

## 1. What lord-server gets from Android's composer

Read from Waydroid's hwcomposer source (`android_hardware_waydroid`) and checked against lord-server's logs and
behaviour on the VM:

| Item | What happens |
|---|---|
| Client | one Wayland client for all of Android (the hwcomposer, `vendor.hwcomposer-2-1`) on lord-droid's `wp_security_context` socket (engine `lordos.android`, app id `android`) |
| Globals bound | `wl_compositor` ≤5, `wl_subcompositor`, **`xdg_wm_base` version 1**, `wl_seat`, `wl_shm`, `wl_output` ≤3, `wp_presentation`, `wp_viewporter`, `zwp_linux_dmabuf_v1` ≥3 (only with a GPU), `zwp_tablet_manager_v2`, `zwp_pointer_constraints_v1`, `zwp_relative_pointer_manager_v1`, `zwp_idle_inhibit_manager_v1`, `wp_fractional_scale_manager_v1`, `wl_data_device_manager` ≤3. **Not** bound: `zxdg_decoration_manager_v1`, `zwp_text_input_manager_v3`, `xdg_activation_v1`, `zxdg_output_manager_v1` |
| Mode switch | the property `waydroid.active_apps`: `none` = no window (closed mode), `Waydroid` = the full Android UI in one window, a package name = per-app windows if `persist.waydroid.multi_windows=true`. **Nothing is drawn until the host sets it.** Waydroid's host Python does this on `app launch`; our shim does it the same way (§3) |
| Windows | one `xdg_toplevel` per Android **task**, title = the app's label, app id **`waydroid.<package>`**. The soft keyboard is its own toplevel `waydroid.InputMethod` |
| Window shape | **every toplevel is the size of the whole Android display** (a 1×1 transparent `wl_shm` buffer scaled by `wp_viewporter`, window geometry `0,0,W,H`). The app's layers are subsurfaces placed at the task's position on Android's display, and the **input region** is set to the task's rectangle (+ a small margin) |
| Positions | owned by Android (freeform tasks): the window appears where Android cascades it, and dragging Android's own caption moves the task (`11-scroll-drag.png`) |
| Frame | no xdg-decoration request, so LordOS treats it as client-side and draws no frame. Android draws its own freeform caption (back, minimize, maximize, close): `05-multiwin.png`. There are no LordOS traffic lights |
| Resize | a configure from LordOS resizes **the whole Android display** (`do_hotplug`): the work area made it 1280x690 (`wm size`), and Tile Left did nothing visible (`13-tile-left.png`) |
| Close | `xdg_toplevel.close` → `IWaydroidTask.removeTask(task)` |
| Minimize | Android's caption button → `xdg_toplevel.set_minimized`. LordOS → Android: nothing, because with xdg_wm_base v1 the composer never sees `suspended` and has no other path |
| Focus | `wl_keyboard.enter` on a window → `IWaydroidTask.setFocusedTask(task)` (Android's focus and stacking follow LordOS's) |
| Clipboard | inside the composer (`wl_data_device`, the keyboard enter serial): no host service is needed |
| Keyboard | lord-server's xkb keymap; the layout name is turned into `waydroid.keyboard_layout` ("english"). Keys and pointer go to Android through FIFOs `/dev/input/wl_{keyboard,pointer,touch}_events` |
| Scale | one global `wp_fractional_scale` value for all windows (`waydroid.display_scale`); a different scale per display is not supported |
| GPU | SwiftShader here (no render node in the VM); `wl_shm` buffers. dmabuf with gbm/mesa when lord-droid passes the render node (`--gpu`, not tried on this VM) |

## 2. What works (with screenshots)

| | Result | Screenshot |
|---|---|---|
| Each Android app its own LordOS window, the title in the menu bar | yes (F-Droid, Markor, Settings, at the same time) | `05-multiwin.png`, `06-click-allow.png` |
| Dock entry with the app's own icon, grouped by app id `waydroid.<package>` | yes, through the `.desktop` files from `lord-droid-wm sync` (desktop id = app id) | `07-dock-fdroid.png`, `15-markor.png` |
| Launcher entries with name and icon taken from Android (+ an "Android" entry), searchable | yes, 14 entries; the system apps are hidden like Waydroid hides them | `01-launcher.png`, `02-launcher-search.png` |
| Launch from the launcher (LordOS → `.desktop` → Android) | yes, once `waydroid.active_apps` is set (the shim does it) | `09-launch-from-launcher.png` |
| Raise from the Dock | yes | `07-dock-fdroid.png`, `33-raise-fdroid.png` |
| Mouse clicks and the network inside apps | yes, after `/dev/input` existed (see §4 N10) | `10-input-works.png` |
| Hardware keyboard typing | yes (Markor) | `27-markor-keyboard.png`, `28-markor-no-ime.png` |
| Clipboard Android → LordOS | yes (Markor Ctrl+C → LordOS Terminal paste) | `29-clipboard-android-to-lordos.png` |
| Clipboard LordOS → Android | **not verified**: the paste went to the task Android had focused, not to the one on screen (§4 N3) | `31-clipboard-lordos-to-android.png` |
| Clicking a LordOS window under an Android window | **broken in ws231, fixed by the patch (N1)** | `20-bug-click-under.png` → `23-fix-click-calc.png`, `24-fix-click-store.png`, `25-fix-android-still-clickable.png` |
| Close from LordOS (Alt+F4) | no reaction in my run, probably the same dead task link as N3 | `32-close-altf4.png` |
| LordOS's frame and traffic lights | no (Android's own caption) | `05-multiwin.png` |
| Scroll wheel | not seen to scroll F-Droid's list (one try) | `11-scroll-drag.png` |

## 3. Glue written in LordOS-bridge (branch `proto/wm`)

- `android/wm/droidwm.{c,h}`: pure, tested parsing and rendering:
  - Android's app list.
  - The package-name grammar: the only shape that reaches a file name, an `Exec=` line or an app id.
  - Label cleaning: control and bidi-override characters are dropped, and labels are cut on a UTF-8 boundary.
  - Desktop-entry rendering with key-file escaping.
  - A PNG gate for icons: signature, IHDR, at most 512 px, aspect ratio 4:1 at most, chunk walk, IEND.
  - Tests: `tests/droidwm_test.c` (unit tests plus a 200,000-case random fuzz checking that no extra key line can be
    injected), run under ASan/UBSan by `make test`.
- `android/wm/main.c`, the `lord-droid-wm` command:
  - `sync`: writes one `waydroid.<package>.desktop` per app, plus `lordos-android.desktop`. It copies checked icons
    to `~/.local/share/lordos/android/icons/`, writes atomically and removes only stale entries that carry its own
    marker.
  - `watch`: syncs again whenever the app list changes.
  - `launch PACKAGE`: fixed argv, no shell.
  - `props` / `settings`: the Android properties and settings LordOS wants: multi-window, and no on-screen keyboard
    when a hardware one is present.
- `prototype/android/waydroid-shim` (test VM only, never shipped): gives the `waydroid app list|launch|intent` verbs on
  top of `lord-droid shell … service call waydroidplatform` (it parses the Parcel) and copies Android's exported icons
  from `/data/icons`. In the product, lord-droidd's binder client does this (ANDROID.md X8).

## 4. What LordOS must change (proposals; each one needs the maintainer's review)

**N1 — the UI hit test must respect a window's input region. Done and tested as a patch:**
`docs/proto/patches/lordos-hit-input-region.patch` (applies to `d1e9e3c5b`, the ws231 line; `wl.c` differs on `main`).
- Problem: `ui/paint.c hit()` only looked at boxes. Android's display-sized transparent windows therefore took every
  click on the screen, and a LordOS window under one could not be focused.
- Fix: a hook `paint_surface_takes`, set by `wl.c`. A toplevel that set an input region takes the pointer only inside it
  or one of its subsurfaces; anywhere else the hit goes through it, and through its wrapper nodes no bigger than its box,
  to what lies below.
- Unchanged: surfaces with no region, surfaces not drawn yet, X11 windows, the fullscreen window and transformed nodes.
- Also fixes clicks on a GTK client-side shadow.
- Tests: built with no warnings, `engine-test` 10544 checks with 0 failures, checked on the VM.

**N2 — Android windows as LordOS windows ("adoption" of a display-sized toplevel).** For the engine `lordos.android`
only (identity checked on the security-context socket, never the app id a client sets), lord-server should:
- **(a)** Take the window's real rectangle from the union of its subsurfaces and input region, and give the theme
  that rectangle, not 1280x800. Then the theme's frame, traffic lights, shadow, snapping, Mission Control previews and
  the Dock's minimize animation use the app's real size.
- **(b)** Turn the person's frame drags and resizes into Android task moves and resizes, through lord-droidd
  (`IActivityTaskManager.resizeTask` / `moveRootTaskToDisplay`), never into a configure of the display-sized
  toplevel. Today a configure resizes Android's whole display.
- **(c)** Hide Android's freeform caption when LordOS draws the frame. The Android side needs a property or overlay
  in our image setup (DecorCaptionView off for freeform). This has to be checked in LineageOS 20.
- **(d)** Map the traffic lights:
  - close → `removeTask`
  - minimize → `moveTaskToBack` plus LordOS's own minimize
  - zoom → maximize the task to the work area

  The alternative to (a)–(d) is our own build of the hwcomposer that sizes each toplevel to its task and binds
  xdg-decoration and xdg_wm_base ≥ 6. That means building and signing our own vendor image (a standing cost, see
  ANDROID.md §7).

**N3 — focus and stacking sync, LordOS → Android.**
- Observed: after raising F-Droid from the Dock, Android kept Markor focused (`mCurrentFocus`). Clicks and keys went
  to the task on top *in Android's* stacking, not LordOS's: a click on F-Droid's visible part opened Markor's Settings
  (`34-fdroid-gotit.png`), and typed text went to Markor while F-Droid was raised (`28-markor-no-ime.png`).
- The composer's path (keyboard enter → `IWaydroidTask.setFocusedTask`) did not take effect in my run. The task HAL
  caches its `activity_task` binder, and I had restarted Android's framework by hand to work around N10, so this may be
  an artifact. **Must be re-checked on a clean boot.**
- If it still fails, lord-droidd should call `setFocusedTask` itself on lord-server's focus events: a closed
  `lord.android.focus(task)`, or lord-server telling lord-droidd directly.
- Either way LordOS should send `wl_keyboard.enter` (focus) to the Android client whenever an Android window is
  raised by any path (Dock, Mission Control, Alt+Tab, click), and not only on a click inside it.

**N4 — app identity and icons from the security context.** The Dock already matches `waydroid.<package>` to
`waydroid.<package>.desktop`.
- Problem: `set_app_id` takes the client's own app id first, so any client can call itself `waydroid.org.x` and get
  that app's icon and name.
- Proposal: for engine `lordos.android`, accept only `waydroid.<package>` (package grammar checked in C, plus
  `waydroid.InputMethod`). For every other client, refuse the `waydroid.` prefix.
- The `.desktop` files and icons should be written by lord-server from lord-droidd's data (the applications folder is
  protected; `fsops_protected` already covers it), with the PNG re-encoded rather than only checked (`dw_png_check`
  is a gate, not a decoder).

**N5 — hidden entries still match windows.** The system apps' entries are `NoDisplay=true` (like Waydroid). A window of
one (Android Settings) shows an "S" letter tile in the Dock instead of its icon (`05-multiwin.png`): the Dock's lookup
should also use hidden entries for icons and names.

**N6 — launcher: an "Android" category.** The entries carry `Categories=X-LordOS-Android;`. The launcher shows them
mixed into "Todas" with no Android tab (`01-launcher.png`). Proposal: a tab or group "Android" with the main "Android"
entry, translated in every language.

**N7 — the on-screen keyboard window.**
- With `show_ime_with_hard_keyboard=1` (the image's default) Android's soft keyboard maps as its own toplevel
  `waydroid.InputMethod`. It takes the focus and a Dock entry, covers the bottom of the screen (`18-markor-typing.png`)
  and keeps a black strip after it closes (`27-markor-keyboard.png`).
- What I did: setting it to 0 and disabling LatinIME made it go away, and hardware typing still worked
  (`28-markor-no-ime.png`).
- Proposal: lord-droidd applies `lord-droid-wm settings` at first boot. LordOS should still treat
  `waydroid.InputMethod` as a non-activating, Dock-less panel, for tablets and for anyone who turns the on-screen
  keyboard on.

**N8 — LordOS input methods (CJK, accents, compose) do not reach Android.** The composer binds no
`zwp_text_input_v3`, so LordOS's IME (`ime.attach`) cannot commit text into Android. Options: lord-droidd carries an
IME commit channel to a tiny Android IME service, or we build our own composer with text-input-v3. Until then: only
direct keys, and the Store says so.

**N9 — keyboard layout name.** The composer turns the xkb layout name into an Android layout by taking its first word,
lower-cased: "English (US)" → "english". Spanish (Latin American) becomes "spanish", which is Spain's layout. lord-droidd
should set `persist.sys.keyboard_layout` itself from LordOS's layout setting (a closed map from xkb layout plus variant
to Android's KeyCharacterMap name).

**N10 — `/dev/input` in the container (this belongs to lord-droid, agent droid).** In the first run there was no
`/dev/input`: the composer logged "Failed to open pipe to InputFlinger" and Android got no input at all.
- Workaround I used: create the directory and the FIFOs (system 0660), then restart the framework.
- On the later boot `/dev/input` existed.
- lord-droid must create `/dev/input` (system:system 0775) before Android starts, so the composer's `mkfifo` works.
  Restarting the framework by hand leaves the task HAL holding a dead `activity_task` binder (N3).

**N11 — minimize, LordOS → Android.** With xdg_wm_base v1 the composer never sees `suspended`. Proposal: on minimize,
lord-server tells lord-droidd, which moves the task to the back (`moveTaskToBack`), so the activity pauses. On restore,
`setFocusedTask` brings it back. Frame pacing for covered windows must take into account that all Android windows
share **one** client and one composition loop: throttling one display-sized surface may hold back every Android app.
I saw stalls but did not prove the cause; to be measured.

**N12 — one scale for all of Android.** `wp_fractional_scale` gives one value. On mixed-DPI setups lord-server should
pick the scale of the display the Android windows are on and say so in Settings (per-display features rule:
per-connector setting in the SDK).

## 5. Not covered here

Audio and notifications (droid's and later stages), GPU dmabuf on a real render node, scroll-wheel mapping
(one try, no visible scroll), touch and tablet input, popups (Android draws its own menus inside the task's layers,
so no `xdg_popup`; none were seen), drag and drop.
