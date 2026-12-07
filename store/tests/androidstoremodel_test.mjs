// androidstoremodel_test.mjs — node store/tests/androidstoremodel_test.mjs (plain node, like LordOS's sdk model tests)
import assert from 'node:assert/strict';
import * as M from '../js/androidstoremodel.js';

let n = 0;
const t = (name, fn) => { fn(); n++; };

t('packageOk', () => {
  assert.ok(M.packageOk('org.fdroid.fdroid'));
  assert.ok(M.packageOk('InfinityLoop1309.NewPipeEnhanced'));
  for (const bad of ['fdroid', '.a.b', 'a..b', 'a.1b', 'a.b;rm', '', null, 'a.b '.repeat(80)]) assert.ok(!M.packageOk(bad), String(bad));
});

t('parseAnswer', () => {
  assert.deepEqual(M.parseAnswer('{"ok":false,"error":"download","detail":"x"}'), { ok: false, error: 'download', detail: 'x' });
  assert.equal(M.parseAnswer('not json').error, 'bad-answer');
  assert.equal(M.parseAnswer('[1]').error, 'bad-answer');
  assert.equal(M.parseAnswer('{"ok":true,"apps":[]}').ok, true);
});

t('compat and actions', () => {
  const app = { id: 'a.b', compat: 'native', versionCode: 5 };
  assert.equal(M.actionOf(app, null, null, false).id, 'turn-on');
  assert.equal(M.actionOf(app, null, null, true).id, 'install');
  assert.equal(M.actionOf(app, { versionCode: 4 }, null, true).id, 'update');
  assert.equal(M.actionOf(app, { versionCode: 5 }, null, true).id, 'open');
  assert.equal(M.actionOf(app, { versionCode: null }, null, true).id, 'open');
  assert.equal(M.actionOf(app, null, { kind: 'install', pct: 40 }, true).pct, 40);
  const arm = { id: 'a.c', compat: 'needs-translation', versionCode: 1 };
  assert.deepEqual(M.actionOf(arm, null, null, true), { id: 'unavailable', key: 'android.compat.needsTranslation' });
  assert.equal(M.actionOf({ ...arm, compat: 'translation' }, null, null, true).id, 'install');
  assert.equal(M.compatOf('???').tone, 'bad');
  assert.deepEqual(M.actionOf({ id: 'a.d', compat: 'too-big', versionCode: 1 }, null, null, true), { id: 'unavailable', key: 'android.compat.tooBig' });
  assert.equal(M.actionOf({ ...arm, compat: 'too-new' }, { versionCode: 0 }, null, true).id, 'open');
});

t('anti-features', () => {
  const rows = M.antiFeatureRows(['Ads', 'KnownVuln', 'Ads', 'Weird', 3]);
  assert.deepEqual(rows.map((r) => r.key), ['android.anti.Ads', 'android.anti.KnownVuln', 'android.anti.other']);
  assert.ok(M.needsConfirm({ antiFeatures: ['KnownVuln'] }));
  assert.ok(!M.needsConfirm({ antiFeatures: ['Ads'] }));
});

t('dedupe across repositories', () => {
  const apps = [
    { id: 'org.schabi.newpipe', repo: 'izzyondroid', name: 'NewPipe' },
    { id: 'org.schabi.newpipe', repo: 'fdroid', name: 'NewPipe' },
    { id: 'x.y', repo: 'izzyondroid' },
    { id: 'bad', repo: 'fdroid' },
  ];
  const d = M.dedupe(apps, ['fdroid', 'izzyondroid']);
  assert.equal(d.length, 2);
  assert.equal(d[0].repo, 'fdroid');
  assert.deepEqual(d[0].alsoIn, ['izzyondroid']);
});

t('store rows', () => {
  const stores = [
    { id: 'fdroid', kind: 'fdroid-repo', name: 'F-Droid', enabled: true },
    { id: 'izzyondroid', kind: 'fdroid-repo', name: 'IzzyOnDroid', enabled: false },
    { id: 'google-play', kind: 'window', name: 'Google Play', note: 'google-play' },
    { id: 'aurora', kind: 'app', name: 'Aurora Store', package: 'com.aurora.store', note: 'aurora-tos' },
    { id: 'lordos', kind: 'fdroid-repo', name: 'LordOS', available: false, note: 'later' },
  ];
  const r = M.storeRows(stores, { gapps: false });
  assert.deepEqual(r.map((x) => [x.id, x.on]), [['fdroid', true], ['izzyondroid', false], ['google-play', false], ['aurora', false], ['lordos', false]]);
  assert.equal(r[2].action, 'android.store.addPlay');
  assert.equal(r[3].note, 'android.note.aurora');
  assert.equal(r[3].featured, false);
  assert.ok(r[4].soon && !r[4].toggle);
  assert.equal(M.storeRows(stores, { gapps: true })[2].action, 'android.store.openPlay');
});

t('repo form', () => {
  const ok = M.repoForm('https://apt.izzysoft.de/fdroid/repo/', '3B:F0:D6:AB:FE:AE:2F:40:17:07:B6:D9:66:BE:74:3B:F0:EE:E4:9C:25:61:B9:BA:39:07:37:11:F6:28:93:7A');
  assert.deepEqual(ok, { ok: true, address: 'https://apt.izzysoft.de/fdroid/repo', fingerprint: '3bf0d6abfeae2f401707b6d966be743bf0eee49c2561b9ba39073711f628937a' });
  assert.equal(M.repoForm('http://x.org/repo', 'a'.repeat(64)).key, 'android.repo.badAddress');
  assert.equal(M.repoForm('https://x.org/../repo', 'a'.repeat(64)).key, 'android.repo.badAddress');
  assert.equal(M.repoForm('https://user@x.org/repo', 'a'.repeat(64)).key, 'android.repo.badAddress');
  assert.equal(M.repoForm('https://x.org/repo', 'abc').key, 'android.repo.badFingerprint');
});

t('description blocks', () => {
  assert.deepEqual(M.descriptionBlocks('Hola mundo & amigos.\n\n• Uno\n• Dos'), [
    { kind: 'text', text: 'Hola mundo & amigos.' }, { kind: 'list', items: ['Uno', 'Dos'] },
  ]);
  assert.deepEqual(M.descriptionBlocks(''), []);
});

t('permission groups', () => {
  const g = M.permissionGroups(['android.permission.INTERNET', 'android.permission.CAMERA', 'android.permission.WAKE_LOCK', 'android.permission.ACCESS_FINE_LOCATION']);
  assert.deepEqual(g.groups.map((x) => x.id), ['camera', 'location', 'network']);
  assert.equal(g.other, 1);
});

console.log(`androidstoremodel-test: ${n} ok`);
