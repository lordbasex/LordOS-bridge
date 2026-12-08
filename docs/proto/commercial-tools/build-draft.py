#!/usr/bin/env python3
"""build-draft.py: writes docs/proto/commercial-list.draft.json from the hand-written entries below and the values
observed in docs/proto/commercial-evidence/ (2026-12-08). Run: python3 -I build-draft.py <evidence dir> <out.json>"""
import json, os, sys

EV, OUT = sys.argv[1], sys.argv[2]
G = 'github.com'

def gh_step(org, repo, regex):
    return {'host': G, 'path': '/%s/%s/releases/latest' % (org, repo), 'source': 'location', 'regex': regex, 'max': 65536}

def gh_assets(org, repo, regex):
    return {'host': G, 'path': '/%s/%s/releases/expanded_assets/{{1}}' % (org, repo), 'source': 'body', 'regex': regex,
            'max': 262144}

V3 = r'([0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,4})'

# id, evidence file, name, vendor, trademark owner (None: no trademark line), download, latest, gms, proof, notes
E = [
 ('signal', 'signal', 'Signal', 'Signal Messenger, LLC', 'Signal Technology Foundation',
  {'host': 'updates.signal.org', 'path': '/android/Signal-Android-website-prod-universal-release-{{1}}.apk'},
  [{'host': 'updates.signal.org', 'path': '/android/latest.json', 'source': 'body', 'max': 4096,
    'regex': r'"url": "https://updates\.signal\.org/android/Signal-Android-website-prod-universal-release-' + V3 + r'\.apk"'}],
  'none', 'signal.org/android/apk/ prints both certificate fingerprints (1024-bit original, 4096-bit current); signal.me assetlinks.json lists both',
  'latest.json also carries the APK SHA-256; it matched (20468c91…). Push: own WebSocket without Google services.'),
 ('whatsapp', 'whatsapp', 'WhatsApp', 'WhatsApp LLC', 'WhatsApp LLC',
  {'host': 'www.whatsapp.com', 'path': '/android/current/WhatsApp.apk'}, None,
  'none', 'www.whatsapp.com/.well-known/assetlinks.json lists both certificates for com.whatsapp',
  'Stable URL, no version in it. The download page (www.whatsapp.com/download/android) links an expiring scontent.whatsapp.net URL and showed an older version (2.26.32.84) than this file (2.26.48.75), so no page rule. Original key DSA-1024: the lineage link is a DSA signature.'),
 ('torbrowser', 'torbrowser', 'Tor Browser', 'The Tor Project, Inc.', 'The Tor Project, Inc.',
  {'host': 'dist.torproject.org', 'path': '/torbrowser/{{1}}/tor-browser-android-x86_64-{{1}}.apk'},
  [{'host': 'download.torproject.org', 'path': '/tor-browser-for-android/', 'source': 'body', 'max': 262144,
    'regex': r'href="https://dist\.torproject\.org/torbrowser/([0-9]{1,3}\.[0-9]{1,3}(?:\.[0-9]{1,3})?)/tor-browser-android-x86_64-\1\.apk"'}],
  'none', 'Tor publishes a PGP signature (.asc) only; signer is trust-on-first-use from the vendor host',
  'The page also lists an alpha (17.0a1); the regex takes only versions without letters. Firebase strings present but unused without Google services.'),
 ('protonvpn', 'protonvpn-direct', 'Proton VPN', 'Proton AG', 'Proton AG',
  {'host': 'protonvpn.com', 'path': '/download/ProtonVPN.apk'}, None,
  'none', 'proton.me and account.proton.me assetlinks.json: ch.protonvpn.android = dcc9439e…',
  "Proton's support page links github.com/ProtonVPN/android-app/releases; protonvpn.com/download/ProtonVPN.apk served the same bytes (SHA-256 5b33cf9b…) and avoids exception (b). Open question 6."),
 ('protondrive', 'protondrive', 'Proton Drive', 'Proton AG', 'Proton AG',
  {'host': 'proton.me', 'path': '/download/DriveAndroid/ProtonDrive-Android.apk'}, None,
  'none', 'proton.me assetlinks.json: me.proton.android.drive = dcc9439e…', 'Linked from proton.me/drive/download.'),
 ('protoncalendar', 'protoncalendar', 'Proton Calendar', 'Proton AG', 'Proton AG',
  {'host': 'protonmail.com', 'path': '/download/CalendarAndroid/ProtonCalendar-Android.apk'}, None,
  'none', 'proton.me assetlinks.json: me.proton.android.calendar = dcc9439e…',
  'Linked from proton.me/calendar/download (on the older protonmail.com host, answers 200 directly).'),
 ('protonmail', 'protonmail', 'Proton Mail', 'Proton AG', 'Proton AG',
  {'host': G, 'path': '/ProtonMail/android-mail/releases/download/{{1}}/{{2}}', 'redirect': 'github'},
  [gh_step('ProtonMail', 'android-mail', r'^https://github\.com/ProtonMail/android-mail/releases/tag/([0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,4}\([0-9]{1,8}\))$'),
   gh_assets('ProtonMail', 'android-mail', r'href="/ProtonMail/android-mail/releases/download/{{1}}/(ProtonMail-[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,4}_[0-9]{1,8}\.apk)"')],
  'push', 'proton.me assetlinks.json: ch.protonmail.android = dcc9439e…',
  'proton.me/mail/download links the GitHub releases. Needs the two-step rule (tag "7.12.4(19338)", asset "ProtonMail-7.12.4_19338.apk").'),
 ('tailscale', 'tailscale', 'Tailscale', 'Tailscale Inc.', 'Tailscale Inc.',
  {'host': 'pkgs.tailscale.com', 'path': '/stable/tailscale-android-universal-{{1}}.apk'},
  [{'host': 'pkgs.tailscale.com', 'path': '/stable/', 'source': 'body', 'max': 262144,
    'regex': r'href="tailscale-android-universal-([0-9]{1,3}\.[0-9]{1,4}\.[0-9]{1,4})\.apk"'}],
  'none', 'none published; trust-on-first-use from the vendor host (the certificate is a Google-generated Play App Signing key)',
  "pkgs.tailscale.com/stable/ is Tailscale's own package index; tailscale.com/download/android doesn't link the APK statically."),
 ('teamviewer', 'teamviewer', 'TeamViewer Remote Control', 'TeamViewer Germany GmbH', 'TeamViewer Germany GmbH',
  {'host': 'dl.teamviewer.com', 'path': '/mobile/TeamViewer.apk'}, None,
  'none', 'none published; trust-on-first-use from the vendor host',
  'The page links download.teamviewer.com, which answers 301 to this final URL (decision (c)). Package .market.mobile: not the Play build.'),
 ('teamviewerqs', 'teamviewerqs', 'TeamViewer QuickSupport', 'TeamViewer Germany GmbH', 'TeamViewer Germany GmbH',
  {'host': 'dl.teamviewer.com', 'path': '/mobile/TeamViewerQS.apk'}, None,
  'none', 'none published; same certificate as TeamViewer', 'As TeamViewer; package .market.'),
 ('wikipedia', 'wikipedia', 'Wikipedia', 'Wikimedia Foundation, Inc.', 'Wikimedia Foundation, Inc.',
  {'host': 'releases.wikimedia.org', 'path': '/mobile/android/wikipedia/stable/{{1}}'},
  [{'host': 'releases.wikimedia.org', 'path': '/mobile/android/wikipedia/stable/?C=M;O=D', 'source': 'body', 'max': 1048576,
    'regex': r'href="(wikipedia-[0-9]{5,6}-r-20[0-9]{2}-[0-9]{2}-[0-9]{2}\.apk)"'}],
  'none', 'en.wikipedia.org assetlinks.json lists f540e937… for org.wikipedia',
  'The folder index sorted newest first by its own ?C=M;O=D (Apache).'),
 ('briar', 'briar', 'Briar', 'Briar Project', None,
  {'host': 'briarproject.org', 'path': '/apk/briar.apk'}, None,
  'none', 'none published; trust-on-first-use', 'Linked from briarproject.org/installing-apps-via-direct-download/.'),
 ('mullvad', 'mullvad-cdn', 'Mullvad VPN', 'Mullvad VPN AB', 'Mullvad VPN AB',
  {'host': 'cdn.mullvad.net', 'path': '/app/android/releases/{{1}}/MullvadVPN-{{1}}.apk'},
  [{'host': 'mullvad.net', 'path': '/en/download/app/apk/latest', 'source': 'location', 'max': 65536,
    'regex': r'^https://cdn\.mullvad\.net/app/android/releases/([0-9]{4}\.[0-9]{1,2})/MullvadVPN-\1\.apk$'}],
  'none', 'none published as a fingerprint; Mullvad publishes PGP .asc',
  "The page now links the GitHub release; mullvad.net's /download/app/apk/latest answers 302 to cdn.mullvad.net, same bytes (0ad70b89…)."),
 ('vivaldi', 'vivaldi', 'Vivaldi', 'Vivaldi Technologies AS', 'Vivaldi Technologies AS',
  {'host': 'downloads.vivaldi.com', 'path': '/stable/Vivaldi.{{1}}_x86-64.apk'},
  [{'host': 'vivaldi.com', 'path': '/download/', 'source': 'body', 'max': 1048576,
    'regex': r'href="https://downloads\.vivaldi\.com/stable/Vivaldi\.([0-9]{1,4}\.[0-9]{1,4}\.[0-9]{1,6}\.[0-9]{1,6})_x86-64\.apk"'}],
  'none', 'none published; trust-on-first-use', 'An x86-64-only APK.'),
 ('wireguard', 'wireguard', 'WireGuard', 'WireGuard LLC', 'Jason A. Donenfeld',
  {'host': 'download.wireguard.com', 'path': '/android-client/{{1}}'},
  [{'host': 'download.wireguard.com', 'path': '/android-client/', 'source': 'body', 'max': 65536,
    'regex': r'href="(com\.wireguard\.android-1\.0\.[0-9]{8}\.apk)"'}],
  'none', 'none published; trust-on-first-use', 'Linked from wireguard.com/install/.'),
 ('surfshark', 'surfshark', 'Surfshark VPN', 'Surfshark B.V.', 'Surfshark B.V.',
  {'host': 'downloads.surfshark.com', 'path': '/android/Surfshark.apk'}, None,
  'none', 'surfshark.com assetlinks.json lists 4a0dc39f… for com.surfshark.vpnclient.android', ''),
 ('thunderbird', 'thunderbird', 'Thunderbird', 'MZLA Technologies Corporation', 'Mozilla Foundation',
  {'host': G, 'path': '/thunderbird/thunderbird-android/releases/download/{{1}}/{{2}}', 'redirect': 'github'},
  [gh_step('thunderbird', 'thunderbird-android', r'^https://github\.com/thunderbird/thunderbird-android/releases/tag/(THUNDERBIRD_[0-9]{1,3}_[0-9]{1,3}(?:_[0-9]{1,3})?)$'),
   gh_assets('thunderbird', 'thunderbird-android', r'href="/thunderbird/thunderbird-android/releases/download/{{1}}/(thunderbird-[0-9]{1,3}\.[0-9]{1,3}(?:\.[0-9]{1,3})?\.apk)"')],
  'none', 'none published; trust-on-first-use', 'thunderbird.net/download links the GitHub releases. Two-step rule (tag THUNDERBIRD_26_0, asset thunderbird-26.0.apk).'),
 ('session', 'session', 'Session', 'Session Technology Foundation', 'Session Technology Foundation',
  {'host': G, 'path': '/session-foundation/session-android/releases/download/{{1}}/session-{{1}}-x86_64-play-release.apk', 'redirect': 'github'},
  [gh_step('session-foundation', 'session-android', r'^https://github\.com/session-foundation/session-android/releases/tag/' + V3 + '$')],
  'push', 'the 2026-12-08 research matched the README fingerprint; not re-proven today',
  'getsession.org/download links releases/latest. The "play" flavour: Firebase push, slow polling without it.'),
 ('rustdesk', 'rustdesk', 'RustDesk', 'Purslane Ltd.', None,
  {'host': G, 'path': '/rustdesk/rustdesk/releases/download/{{1}}/rustdesk-{{1}}-x86_64-signed.apk', 'redirect': 'github'},
  [gh_step('rustdesk', 'rustdesk', r'^https://github\.com/rustdesk/rustdesk/releases/tag/' + V3 + '$')],
  'none', 'none published; trust-on-first-use', 'rustdesk.com links releases/latest. Vendor company name to confirm.'),
 ('newpipe', 'newpipe', 'NewPipe', 'Team NewPipe', None,
  {'host': G, 'path': '/TeamNewPipe/NewPipe/releases/download/v{{1}}/NewPipe_v{{1}}.apk', 'redirect': 'github'},
  [gh_step('TeamNewPipe', 'NewPipe', r'^https://github\.com/TeamNewPipe/NewPipe/releases/tag/v' + V3 + '$')],
  'none', 'the 2026-12-08 research matched the published fingerprint; not re-proven today', 'newpipe.net links the GitHub releases.'),
 ('joplin', 'joplin', 'Joplin', 'Laurent Cozic', None,
  {'host': G, 'path': '/laurent22/joplin-android/releases/download/android-v{{1}}/joplin-v{{1}}.apk', 'redirect': 'github'},
  [{'host': 'joplinapp.org', 'path': '/help/install/', 'source': 'body', 'max': 1048576,
    'regex': r'https://objects\.joplinusercontent\.com/v([0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,4})/joplin-v\1\.apk'}],
  'none', 'none published; trust-on-first-use',
  'joplinapp.org/help/install/ links objects.joplinusercontent.com, which answers 302 to this GitHub release asset (same bytes, f5cf596d…).'),
 ('kiwix', 'kiwix', 'Kiwix', 'Kiwix', None,
  {'host': 'master.download.kiwix.org', 'path': '/release/kiwix-android/org.kiwix.kiwixmobile.standalone-{{1}}.apk'},
  [{'host': 'master.download.kiwix.org', 'path': '/release/kiwix-android/kiwix.apk', 'source': 'location', 'max': 65536,
    'regex': r'^https://master\.download\.kiwix\.org/release/kiwix-android/org\.kiwix\.kiwixmobile\.standalone-([0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,4})\.apk$'}],
  'none', 'none published; trust-on-first-use',
  'download.kiwix.org is a mirror redirector; master.download.kiwix.org is the origin and answers directly (decision (c)). Package .standalone.'),
 ('wire', 'wire', 'Wire', 'Wire Swiss GmbH', 'Wire Swiss GmbH',
  {'host': G, 'path': '/wireapp/wire-android/releases/download/{{1}}/{{2}}', 'redirect': 'github'},
  [gh_step('wireapp', 'wire-android', r'^https://github\.com/wireapp/wire-android/releases/tag/(v[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,4})$'),
   gh_assets('wireapp', 'wire-android', r'href="/wireapp/wire-android/releases/download/{{1}}/(com\.wire\.android-v[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,4}-[0-9]{1,8}-prod-compatrelease\.apk)"')],
  'push', 'none published (wire.com has no assetlinks.json); lineage from the Zeta key to the Wire Swiss key verified',
  'wire.com/en/app-download links github.com/wireapp/wire-android-reloaded (now wire-android). Two-step rule. Websocket mode works without Google services.'),
 ('jellyfin', 'jellyfin-gh', 'Jellyfin', 'Jellyfin project', None,
  {'host': G, 'path': '/jellyfin/jellyfin-android/releases/download/v{{1}}/jellyfin-android-v{{1}}-libre-release.apk', 'redirect': 'github'},
  [gh_step('jellyfin', 'jellyfin-android', r'^https://github\.com/jellyfin/jellyfin-android/releases/tag/v' + V3 + '$')],
  'none', 'none published; trust-on-first-use',
  'jellyfin.org links the repository and repo.jellyfin.org; repo.jellyfin.org answers 302 to a geographic mirror (not allowed), the GitHub asset is the same bytes (f9f4b3ab…). The "libre" flavour (no Google Cast).'),
 ('firefox', 'firefox', 'Firefox', 'Mozilla Corporation', 'Mozilla Foundation',
  {'host': 'archive.mozilla.org', 'path': '/pub/fenix/releases/{{1}}/android/fenix-{{1}}-android-x86_64/fenix-{{1}}.multi.android-x86_64.apk'},
  [{'host': 'product-details.mozilla.org', 'path': '/1.0/mobile_versions.json', 'source': 'body', 'max': 65536,
    'regex': r'"version": "([0-9]{2,4}\.[0-9]{1,3}(?:\.[0-9]{1,3})?)"'}],
  'none', 'accounts.firefox.com/.well-known/assetlinks.json: org.mozilla.firefox = a78b62a5… (decision (f) proof)',
  'archive.mozilla.org is not linked from a product page; included on the published fingerprint. Open question 5.'),
 ('brave', 'brave', 'Brave', 'Brave Software, Inc.', 'Brave Software, Inc.',
  {'host': G, 'path': '/brave/brave-browser/releases/download/v{{1}}/BraveMonox64.apk', 'redirect': 'github'},
  [gh_step('brave', 'brave-browser', r'^https://github\.com/brave/brave-browser/releases/tag/v([0-9]{1,3}\.[0-9]{1,4}\.[0-9]{1,4})$')],
  'none', 'brave.com/.well-known/assetlinks.json: com.brave.browser = 9c2db705… (decision (f) proof)',
  'releases/latest is the stable "Release" (nightlies are pre-releases); the Atom feed would give a nightly. Not linked from brave.com. Open question 5.'),
 ('bitwarden', 'bitwarden', 'Bitwarden', 'Bitwarden Inc.', 'Bitwarden Inc.',
  {'host': G, 'path': '/bitwarden/android/releases/download/v{{1}}-bwpm/com.x8bit.bitwarden.apk', 'redirect': 'github'},
  [{'host': G, 'path': '/bitwarden/android/releases.atom', 'source': 'body', 'max': 1048576,
    'regex': r'releases/tag/v([0-9]{4}\.[0-9]{1,2}\.[0-9]{1,2})-bwpm"'}],
  'none', 'bitwarden.com/.well-known/assetlinks.json: com.x8bit.bitwarden = 24e06c04… (decision (f) proof)',
  'The repository also releases the Authenticator (-bwa), so releases/latest can name the wrong app: the Atom feed, first -bwpm tag. Not linked from bitwarden.com. Open question 5.'),
 ('elementx', 'elementx-2', 'Element X', 'New Vector Ltd', 'New Vector Ltd',
  {'host': G, 'path': '/element-hq/element-x-android/releases/download/{{1}}/{{2}}', 'redirect': 'github'},
  [gh_step('element-hq', 'element-x-android', r'^https://github\.com/element-hq/element-x-android/releases/tag/(v[0-9]{2}\.[0-9]{1,2}\.[0-9]{1,3})$'),
   gh_assets('element-hq', 'element-x-android', r'href="/element-hq/element-x-android/releases/download/{{1}}/([0-9]{9}\.apk)"')],
  'push', 'element.io assetlinks.json: io.element.android.x = c6db9b9c… (decision (f) proof); the release\'s "fdroid" APKs are signed with another key (6a2fdc31…) and are not used',
  'The universal Play-signed APK (the asset named by its versionCode). Two-step rule.'),
]

# needs_gms became a three-value field: none / push / required. The reason = what the manifest declares + our judgement.
WHY = {
 'signal': 'falls back to its own WebSocket for messages and notifications',
 'whatsapp': 'keeps its own connection for messages; Google Drive backup and SMS auto-fill need Google services',
 'torbrowser': 'the Firefox base declares FCM, Tor Browser does not use it',
 'protonvpn': 'no Google components declared', 'protondrive': 'no push declared; uses Google services only for optional features',
 'protoncalendar': 'no FCM declared (reminders are local); Google sign-in is optional',
 'protonmail': 'new-mail notifications come by Google push (FCM); reading and sending work without it',
 'tailscale': 'no push declared', 'teamviewer': 'remote control works without Google services; FCM only for optional notifications', 'teamviewerqs': 'no push declared',
 'wikipedia': 'notifications are optional; nothing else depends on Google services',
 'briar': 'peer-to-peer over Tor, no Google components', 'mullvad': 'no Google components declared',
 'vivaldi': 'Chromium-based; sync and browsing work without Google services', 'wireguard': 'no Google components declared',
 'surfshark': 'no push needed for the VPN', 'thunderbird': 'polls/IMAP IDLE itself',
 'session': 'the "play" flavour uses FCM; without it Session falls back to slow background polling',
 'rustdesk': 'no Google components declared', 'newpipe': 'no Google components declared',
 'joplin': 'sync is its own; no push', 'kiwix': 'offline reader, no Google components',
 'wire': 'notifications by FCM; its "keep connection to websocket" setting works without Google services',
 'jellyfin': 'the libre flavour has no Google components', 'firefox': 'declares FCM for Mozilla push (web push, Send Tab); browsing does not depend on it',
 'brave': 'Chromium-based; browsing does not depend on Google services', 'bitwarden': 'vault sync is its own; push only speeds up sync',
 'elementx': 'the Play build gets notifications by FCM; the app works without it, notifications only while open',
}

def tags(gs):
    t = []
    if any('MESSAGING_EVENT' in g or 'c2dm' in g for g in gs): t.append('FCM push')
    if any('auth.api.signin' in g for g in gs): t.append('Google sign-in')
    if any('API_KEY' in g or '.maps' in g for g in gs): t.append('Google Maps')
    if any('wallet' in g for g in gs): t.append('Google Pay')
    if any('play.core' in g for g in gs): t.append('Play Core')
    return t

def mib_cap(n):
    c = 1 << 20
    while c < 2 * n: c <<= 1
    return min(c, 2 << 30)

entries = []
for (id_, ev, name, vendor, tm, dl, steps, gms, proof, notes) in E:
    j = json.load(open(os.path.join(EV, ev + '.json')))
    hops = [l.split()[1] for l in open(os.path.join(EV, ev + '.hops')) if l[:3].isdigit()]
    s36 = j['sdk36_signer']
    lin = s36.get('lineage') or []
    m = j['manifest']
    e = {
        'id': id_, 'name': name, 'vendor': vendor,
        'trademark_owner': tm,
        'package': m['package'],
        'signer': {'current': [s36['sha256']], 'original': lin[0] if lin else s36['sha256'],
                   'lineage': lin if lin else None},
        'download': dict({'redirect': None}, **dl),
        'latest': {'kind': 'fixed'} if steps is None else {'kind': 'rule', 'steps': steps},
        'version_code_floor': m['versionCode'],
        'max_size': mib_cap(j['size']),
        'gms': gms,
        'gms_reason': 'manifest declares: %s; %s' % (', '.join(tags(j['gms_strings'])) or 'no Google services component', WHY[id_]),
        'observed': {'date': '2026-12-08', 'version_name': m.get('versionName'), 'version_code': m['versionCode'],
                     'min_sdk': m.get('minSdk'), 'abis': j['abis'], 'size': j['size'], 'sha256': j['sha256'],
                     'scheme': s36['scheme'], 'hops': [h.split('/')[2] for h in hops]},
        'proof': proof, 'notes': notes,
    }
    assert 'x86_64' in j['abis'] or not j['abis']
    assert int(m.get('minSdk', 1)) <= 36
    entries.append(e)

def pending_anydesk():
    j = json.load(open(os.path.join(EV, 'anydesk.json')))
    s36, m = j['sdk36_signer'], j['manifest']
    return {'id': 'anydesk', 'name': 'AnyDesk', 'vendor': 'AnyDesk Software GmbH', 'trademark_owner': 'AnyDesk Software GmbH',
            'package': m['package'], 'signer': {'current': [s36['sha256']], 'original': s36['lineage'][0], 'lineage': s36['lineage']},
            'download': {'host': 'download.anydesk.com', 'path': '/anydesk.apk', 'redirect': None}, 'latest': {'kind': 'fixed'},
            'version_code_floor': m['versionCode'], 'max_size': mib_cap(j['size']), 'gms': 'none',
            'gms_reason': 'manifest declares: %s; remote control works without Google services' % (', '.join(tags(j['gms_strings'])) or 'no Google services component'),
            'observed': {'date': '2026-12-08', 'version_name': m.get('versionName'), 'version_code': m['versionCode'], 'min_sdk': m.get('minSdk'),
                         'abis': j['abis'], 'size': j['size'], 'sha256': j['sha256'], 'scheme': s36['scheme'], 'hops': ['download.anydesk.com']},
            'reason': 'the APK checks out (v3.1 signer, lineage link RSA PKCS#1 SHA-512 verified) but anydesk.com answers 403 to automated fetches, so the vendor page link could not be confirmed; a person can confirm it in a browser'}

doc = {
    'format': 1, 'kind': 'lordos-android-commercial', 'arch': 'amd64', 'sdk': 36, 'sequence': 0,
    'updated': '2026-12-08T00:00:00Z', 'expires': '2027-03-08T00:00:00Z',
    'status': 'DRAFT, not signed: observed/proof/notes are review fields the list tool drops before signing',
    'entries': entries,
    'pending': [pending_anydesk()],
}
json.dump(doc, open(OUT, 'w'), indent=1, ensure_ascii=False)
open(OUT, 'a').write('\n')
print(len(entries), 'entries')
