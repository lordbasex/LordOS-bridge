// androidstoremodel.js — the plain logic of the LordOS Store's "Android apps" section (proposal; it would live in
// LordOS as sdk/androidmodel.js, docs/proto/store-lordos-needs.md §2). No lord.* calls, no React: it turns the
// answers of lordos-bridge-store (or of lord.android.store.* in LordOS, the same shapes) into what the pages show,
// and every visible text is a t() key (assets/locales/{en,es,pt}/android.json in LordOS).

// Android's package-name grammar (the backend checks it again; this keeps junk out of the UI)
const PKG_RE = /^[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z][A-Za-z0-9_]*)+$/;
export const packageOk = (s) => typeof s === 'string' && s.length <= 255 && PKG_RE.test(s);

// One answer of the backend: {ok:true,…} or {ok:false,error,detail}; anything else is a "bad-answer" failure.
export function parseAnswer(text) {
  let j;
  try { j = typeof text === 'string' ? JSON.parse(text) : text; } catch (e) { return { ok: false, error: 'bad-answer', detail: '' }; }
  if (!j || typeof j !== 'object' || Array.isArray(j) || typeof j.ok !== 'boolean') return { ok: false, error: 'bad-answer', detail: '' };
  if (!j.ok) return { ok: false, error: typeof j.error === 'string' ? j.error : 'failed', detail: typeof j.detail === 'string' ? j.detail.slice(0, 300) : '' };
  return j;
}

// compat → the badge: its t() key, its tone, and whether Install is offered
const COMPAT = {
  native: { key: 'android.compat.native', tone: 'ok', installable: true },
  translation: { key: 'android.compat.translation', tone: 'warn', installable: true },
  'needs-translation': { key: 'android.compat.needsTranslation', tone: 'warn', installable: false },
  'wont-run': { key: 'android.compat.wontRun', tone: 'bad', installable: false },
  'too-new': { key: 'android.compat.tooNew', tone: 'bad', installable: false },
  'too-big': { key: 'android.compat.tooBig', tone: 'bad', installable: false },
};
export const compatOf = (c) => COMPAT[c] || COMPAT['wont-run'];

// F-Droid's anti-features → warning rows; KnownVuln is a danger and asks again before installing
const ANTI = ['Ads', 'Tracking', 'NonFreeNet', 'NonFreeAdd', 'NonFreeDep', 'NonFreeAssets', 'NSFW', 'UpstreamNonFree',
  'KnownVuln', 'DisabledAlgorithm', 'NoSourceSince', 'TetheredNet', 'ApplicationDebuggable'];
export function antiFeatureRows(list) {
  const seen = new Set();
  const rows = [];
  for (const a of Array.isArray(list) ? list : []) {
    if (typeof a !== 'string' || seen.has(a)) continue;
    seen.add(a);
    rows.push({ id: a, key: ANTI.includes(a) ? `android.anti.${a}` : 'android.anti.other', danger: a === 'KnownVuln' });
  }
  return rows;
}
export const needsConfirm = (app) => antiFeatureRows(app && app.antiFeatures).some((r) => r.danger);

// notes on a card (docs/ANDROID.md §4)
const NOTES = { 'aurora-tos': 'android.note.aurora', 'google-play': 'android.note.googlePlay', later: 'android.note.later' };
export const noteKey = (n) => (typeof n === 'string' && Object.prototype.hasOwnProperty.call(NOTES, n) ? NOTES[n] : null);

// The main button of an app: what it does and its t() key.
//   installed: { versionCode } or null; job: the running job for this app or null; androidOn: the switch
export function actionOf(app, installed, job, androidOn) {
  if (!androidOn) return { id: 'turn-on', key: 'android.action.turnOn' };
  if (job) return { id: 'busy', key: job.kind === 'remove' ? 'android.action.removing' : 'android.action.installing', pct: job.pct || 0 };
  const c = compatOf(app && app.compat);
  if (installed) {
    if (app && typeof installed.versionCode === 'number' && app.versionCode > installed.versionCode && c.installable) {
      return { id: 'update', key: 'android.action.update' };
    }
    return { id: 'open', key: 'android.action.open' };
  }
  if (!c.installable) return { id: 'unavailable', key: c.key };
  return { id: 'install', key: 'android.action.install' };
}

// One card per package for Discover and search: the first enabled repository wins (F-Droid before the others), the
// others are named in alsoIn. order: repo ids in the person's order.
export function dedupe(apps, order) {
  const rank = new Map((order || []).map((id, i) => [id, i]));
  const best = new Map();
  for (const a of Array.isArray(apps) ? apps : []) {
    if (!a || !packageOk(a.id)) continue;
    const cur = best.get(a.id);
    if (!cur) { best.set(a.id, { ...a, alsoIn: [] }); continue; }
    const ra = rank.has(a.repo) ? rank.get(a.repo) : 99, rc = rank.has(cur.repo) ? rank.get(cur.repo) : 99;
    if (ra < rc) best.set(a.id, { ...a, alsoIn: [cur.repo, ...cur.alsoIn] });
    else cur.alsoIn.push(a.repo);
  }
  return [...best.values()];
}

// Settings → Android → Stores and the Store's store chooser: rows with the toggle state and the note.
//   gapps: the GAPPS image is in use (Google Play can open)
export function storeRows(stores, { gapps = false } = {}) {
  const rows = [];
  for (const s of Array.isArray(stores) ? stores : []) {
    if (!s || typeof s.id !== 'string') continue;
    if (s.kind === 'fdroid-repo') {
      rows.push({ id: s.id, name: s.name, kind: 'repo', on: !!s.enabled, toggle: s.available !== false, note: noteKey(s.note), soon: s.available === false });
    } else if (s.kind === 'window') {
      rows.push({ id: s.id, name: s.name, kind: 'window', on: !!gapps, toggle: false, note: noteKey(s.note), action: gapps ? 'android.store.openPlay' : 'android.store.addPlay' });
    } else if (s.kind === 'app') {
      rows.push({ id: s.id, name: s.name, kind: 'app', on: false, toggle: false, note: noteKey(s.note), package: s.package, featured: false });
    }
  }
  return rows;
}

// The "add a repository" form: an https address and the SHA-256 fingerprint of its signing certificate (F-Droid
// writes it with colons or spaces; any case). → { ok, address, fingerprint } or { ok:false, key }
export function repoForm(address, fingerprint) {
  const a = String(address || '').trim().replace(/\/+$/, '');
  if (!/^https:\/\/[A-Za-z0-9.-]+(:\d{1,5})?(\/[A-Za-z0-9._~%+-]+)*$/.test(a) || a.length > 200 || a.includes('..')) return { ok: false, key: 'android.repo.badAddress' };
  const f = String(fingerprint || '').replace(/[\s:]/g, '').toLowerCase();
  if (!/^[0-9a-f]{64}$/.test(f)) return { ok: false, key: 'android.repo.badFingerprint' };
  return { ok: true, address: a, fingerprint: f };
}

// A description from the backend (plain text, paragraphs apart by an empty line, list items after "• ") → blocks.
export function descriptionBlocks(text) {
  const out = [];
  for (const para of String(text || '').split(/\n{2,}/)) {
    const lines = para.split('\n').map((l) => l.trim()).filter(Boolean);
    if (!lines.length) continue;
    if (lines.every((l) => l.startsWith('• '))) out.push({ kind: 'list', items: lines.map((l) => l.slice(2)) });
    else out.push({ kind: 'text', text: lines.join('\n') });
  }
  return out;
}

// Permissions → the few groups a person understands; the rest is counted.
const PERM_GROUPS = [
  ['camera', /\.CAMERA$/], ['microphone', /\.RECORD_AUDIO$/], ['location', /LOCATION/], ['contacts', /CONTACTS/],
  ['storage', /(EXTERNAL_STORAGE|MEDIA_|MANAGE_EXTERNAL)/], ['network', /\.INTERNET$/], ['phone', /(CALL_PHONE|READ_PHONE|SMS)/],
  ['bluetooth', /BLUETOOTH/], ['install', /REQUEST_INSTALL_PACKAGES/],
];
export function permissionGroups(perms) {
  const got = new Set();
  let other = 0;
  for (const p of Array.isArray(perms) ? perms : []) {
    const g = PERM_GROUPS.find(([, re]) => re.test(p));
    if (g) got.add(g[0]); else other++;
  }
  return { groups: PERM_GROUPS.map(([id]) => id).filter((id) => got.has(id)).map((id) => ({ id, key: `android.perm.${id}` })), other };
}
