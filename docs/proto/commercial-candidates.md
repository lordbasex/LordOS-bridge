# "Comerciales": official vendor APKs for the Store (research, 2026-12-08)

Status: research summary, **re-verified 2026-12-08 (second pass, below)**. The first pass's evidence was lost in a
reboot; the second pass's evidence is kept in `commercial-evidence/` and the result is
[commercial-list.draft.json](commercial-list.draft.json); the design is [store-commercial-design.md](store-commercial-design.md). Rules (maintainer, 2026-12-08): a LordOS-curated list signed
like our other catalogs; download only from the vendor's own HTTPS host named in the entry, no redirect to another
host, LordOS never hosts the APK; each entry pins package name and signer certificate SHA-256; install only after
`lord-fdroid --apk` (or a sibling check) confirms package, signer pin and the APK's SHA-256 recorded at fetch; the
version comes from the APK; the page says "needs Google services" where true, with the vendor and trademark line.
No Google Play / Aurora-style source, no APKMirror, APKPure, Aptoide, Uptodown or other mirror.

## Decisions on the open points (coordinator for the maintainer, 2026-12-08)

- (a) Key rotation: pin the signer lineage. Accept the current signer only if the APK's v3 proof-of-rotation chain
  contains the pinned original certificate (or the pinned current one); never an unrelated certificate. (Tightened on
  2026-12-13 after the security review, M1: a rotation must extend the pinned lineage from a current certificate,
  never fork from the retired original; store-commercial-design.md §4.3.)
- (b) GitHub releases: only for the vendor's own official org/repo pinned in the entry
  (`github.com/<org>/<repo>/releases/download/…`), with the single redirect to `release-assets.githubusercontent.com`
  / `objects.githubusercontent.com` allowed for those entries only.
- (c) Other redirects: pin the final URL where it answers directly (Mullvad, TeamViewer). Telegram is left out
  unless telegram.org offers a stable direct URL (tokened CDN redirects are not allowed).
- (d) ARM-only apps: left out on amd64 (the list is per architecture).
- (e) Latest version: a closed per-entry rule in the signed list (fixed page + fixed regex), parsed in the sandboxed
  fetch path, never code.
- (f) Unverified entries (Firefox, Firefox Focus, VLC, Brave, Bitwarden, Element X) stay out until a signer is proven
  from the vendor's own published fingerprint.

## Research result (39 candidates; every APK downloaded, v2/v3 signatures verified by our own parser)

27 passed the rules as they stood; 12 hit one specific question each.

**Direct, the vendor page links a vendor host:** Signal, WhatsApp, Tor Browser, Proton Drive, Proton Calendar,
Tailscale, Psiphon, TeamViewer, TeamViewer QuickSupport, Wikipedia, Briar, Mullvad, Vivaldi, WireGuard, WeChat,
Surfshark. Mullvad (mullvad.net → cdn.mullvad.net) and TeamViewer (download. → dl.teamviewer.com) redirect to another
host, but their final URLs answer directly (decision (c)). WhatsApp's page links an expiring signed URL on
scontent.whatsapp.net; the stable `www.whatsapp.com/android/current/WhatsApp.apk` also works.

**Vendor host with a rule question:** Telegram (telegram.org → cdn4.telesco.pe with a one-time token; package
`org.telegram.messenger.web`; out by (c)); Kiwix (a mirror redirector, every host seen kiwix.org).

**Not verified (out by (f) or no linked file):** Firefox and Focus (archive.mozilla.org, not linked from a product
page; Mozilla's published Fenix fingerprint is from a stale doc and did not match), VLC (the page links third-party
HTTP mirrors; download.videolan.org serves the same file but isn't linked), AnyDesk (page 403), OsmAnd (folder not
linked), Orbot (own-host file not linked; a release candidate).

**GitHub releases of the vendor's own org, linked from the vendor's page (allowed by (b)):** Proton VPN (also
protonvpn.com/download/ProtonVPN.apk, same SHA-256), Proton Mail, Thunderbird, Session, RustDesk, NewPipe, SimpleX,
Joplin, Ente Photos. No vendor page link found: Bitwarden, Brave, Element X, Jellyfin, Zulip (link filled by
JavaScript), Wire.

**For the design:**
1. Key rotation: Signal, WhatsApp, AnyDesk (Android 13+) and Wire (Android 9+) show a newer certificate on newer
   Android than the original one (decision (a)).
2. ARM-only (out on amd64, (d)): Psiphon, WeChat, Ente Photos, SimpleX.
3. Package or key differs from the Play build, so it won't update a Play install: Telegram (`.web`), TeamViewer
   (`.market.mobile`), QuickSupport (`.market`), Ente (`.independent`), Kiwix (`.standalone`), Element X.
4. Published fingerprints matched for 15: from the vendor's page or README Signal (both certificates), Proton VPN,
   Session, NewPipe; from `/.well-known/assetlinks.json` WhatsApp, Telegram, Proton Drive, Calendar and Mail,
   Wikipedia, OsmAnd, Ente, SimpleX, Brave, Surfshark. Mismatches: Firefox, Element X. Tor publishes only a PGP
   signature.
5. "Needs Google services" was judged from each manifest's push components and known behaviour, not tested.
6. Most download URLs carry the version, so each entry needs a latest-version rule (e); on GitHub take Brave's
   "Release …" (its newest release is Nightly).

**Rejected:** Nextcloud (official folder only has 3.2.1), DuckDuckGo (page redirects to Google Play), Tuta (tuta.com
doesn't link the APKs), Proton Pass (no APK), Mattermost (unsigned APK), Organic Maps and Home Assistant (repo links
only), Threema and ExpressVPN (no APK link on the static page), NordVPN (403), Opera, Viber, Zoom, Windscribe, IVPN (no
APK link), MEGA (404), Tor VPN (no APK link), Microsoft (not checked), the F-Droid client (an app store, left out on
purpose).

## Re-verification, 2026-12-08 (second pass)

Every APK downloaded again from the vendor's own URL into a fresh directory, no redirect followed automatically (each
hop recorded), then read by the bridge's `lordos-bridge-fdroid --apk` and by our own parser
(`commercial-tools/apkinfo.py`: v2/v3/v3.1 signatures and content digests verified, proof-of-rotation links verified,
binary manifest, ABIs); APKs deleted after. Every latest-version rule run with `commercial-tools/rule.sh` (closed regex
dialect). Evidence per app: `commercial-evidence/<id>.{hops,bridge,json}`.

**Included for amd64 (28):** Signal, WhatsApp, Tor Browser, Proton VPN, Proton Drive, Proton Calendar, Proton Mail,
Tailscale, TeamViewer, TeamViewer QuickSupport, Wikipedia, Briar, Mullvad VPN, Vivaldi, WireGuard, Surfshark,
Thunderbird, Session, RustDesk, NewPipe, Joplin, Kiwix, Wire, Jellyfin, and by decision (f)'s proof Firefox, Brave,
Bitwarden, Element X. All have x86_64 code (or none) and minSdk ≤ 29.

**Pending (1):** AnyDesk: `download.anydesk.com/anydesk.apk` checks out (v3.1 `c4f5781d…`, lineage from `74dc8452…`
verified) but anydesk.com answers 403 to automated fetches, so the page link can't be confirmed here.

**Excluded:** Telegram (c): `telegram.org/dl/android/apk` still answers 302 to `cdn4.telesco.pe` with a one-time
token, no stable direct URL. Orbot: the vendor's `orbot-latest.apk` is a release candidate (17.9.5-RC-4). OsmAnd: signer
proven (`osmand.net` assetlinks `d192f4ff…`) but the folder isn't linked and has no usable latest rule (an unsorted
index). Firefox Focus and VLC (f): no vendor-published fingerprint found. Zulip: link filled by JavaScript, not checked.
Psiphon, WeChat, Ente Photos, SimpleX: ARM-only (d), not re-downloaded. The first pass's "Rejected" list stands.

**Changes from the first pass:**
- Mullvad: the page now links its GitHub release; `mullvad.net/en/download/app/apk/latest` → 302 →
  `cdn.mullvad.net/app/android/releases/<v>/MullvadVPN-<v>.apk` (same bytes) is used: the Location gives the version.
- Proton VPN: `protonvpn.com/download/ProtonVPN.apk` is byte-identical to the linked GitHub asset; used instead.
- Jellyfin: `repo.jellyfin.org` redirects to a geographic mirror (not allowed); the official GitHub release (linked
  from jellyfin.org, same bytes) is used. Joplin: `objects.joplinusercontent.com` redirects to its GitHub release.
- Wire: now found, `wireapp/wire-android` releases (the repo wire.com links); rotated inside v3 (Zeta RSA-2048 →
  Wire Swiss RSA-4096, link verified).
- Element X: the release's `fdroid` APKs are signed `6a2fdc31…` (not published); the universal Play-signed asset
  (`<versionCode>.apk`) is signed `c6db9b9c…`, which element.io's assetlinks.json publishes: included.
- Firefox `a78b62a5…` = `accounts.firefox.com` assetlinks; Brave `9c2db705…` = `brave.com`; Bitwarden `24e06c04…` =
  `bitwarden.com` (decision (f) proofs).
- WhatsApp's download page shows an older version (2.26.32.84) than `/android/current/WhatsApp.apk` (2.26.48.75): no page
  rule, a "fixed" entry.

**Finding for the bridge's reader:** Signal, WhatsApp and AnyDesk sign with a v3.1 block for SDK 33+; Android 16 binds
that (rotated) certificate, but `store/fdroid/apk.c` reads only v3/v2 and prints the original one. Details and the
proposed `--apk-verify` mode: store-commercial-design.md §4. WhatsApp's lineage link is DSA-SHA256 (original key
DSA-1024); every SDK-36 signer of the list uses RSA PKCS#1 v1.5 SHA-256/512.
