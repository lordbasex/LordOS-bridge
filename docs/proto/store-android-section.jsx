// store-android-section.jsx — MOCK of the LordOS Store's "Android apps" section (proposal only; nothing here is in
// the LordOS repository). In LordOS it would be apps/store/androidpages.js, written with h() like flathubpages.js,
// over sdk/android.js (state + jobs over lord.android.store.*) and sdk/androidmodel.js (store/js/androidstoremodel.js
// here). docs/proto/store-lordos-needs.md lists every change it needs. Shapes are lordos-bridge-store's answers.
import {
  View, Text, Image, Button, GroupBox, Toggle, LetterIcon, ScrollView, useTheme, useLocale, useStore, formatBytes, typeScale, spacing,
} from '@lordos/sdk';
import { android } from '@lordos/sdk';                     // proposed: sdk/android.js
import * as M from '@lordos/sdk/androidmodel';            // proposed: sdk/androidmodel.js (= store/js/androidstoremodel.js)
import { useEffect, useState } from 'react';

// An app's icon: the verified, cached file (lord.android.store.asset → a path in the store's cache), else its initial.
function AndroidIcon({ a, size }) {
  const [file, setFile] = useState(null);
  useEffect(() => { let live = true; if (a.icon) android.asset(a.repo, a.icon.path).then((f) => live && setFile(f)); return () => { live = false; }; }, [a.repo, a.icon && a.icon.path]);
  return file ? <Image src={`thumb:${Math.min(256, size * 2)}:${file}`} style={{ width: size, height: size, objectFit: 'contain' }} />
    : <LetterIcon name={a.name} size={size} />;
}

function CompatBadge({ compat }) {
  const { t: tr } = useLocale();
  const th = useTheme();
  const c = M.compatOf(compat);
  const color = c.tone === 'ok' ? th.success : c.tone === 'warn' ? th.warning : th.danger;
  return <Text style={{ fontSize: typeScale.caption, color, textAlign: 'start' }}>{tr(c.key)}</Text>;
}

function MainButton({ a }) {
  const { t: tr } = useLocale();
  const s = useStore(android.state);
  const act = M.actionOf(a, s.installed[a.id] || null, s.jobs[a.id] || null, s.on);
  const run = () => {
    if (act.id === 'turn-on') return android.turnOn();                       // Settings → Android's switch, same job
    if (act.id === 'install' || act.id === 'update') {
      if (M.needsConfirm(a)) return android.confirmKnownVuln(a);             // a sheet: "this version has a known vulnerability"
      return android.install(a.repo, a.id, a.versionCode);                   // lord-server re-checks everything in C
    }
    if (act.id === 'open') return android.launch(a.id);                      // lord.android.launch (hook X7)
    return null;
  };
  return <Button primary={act.id === 'install' || act.id === 'update'} disabled={act.id === 'busy' || act.id === 'unavailable'}
    onClick={run} title={tr(act.key)} progress={act.id === 'busy' ? act.pct : undefined} />;
}

function Card({ a, onOpen }) {
  const th = useTheme();
  return (
    <View onClick={() => onOpen(a)} style={{ flexDirection: 'row', gap: spacing.md, padding: spacing.md, borderRadius: 12, backgroundColor: th.cardBg }}>
      <AndroidIcon a={a} size={48} />
      <View style={{ flex: 1, minWidth: 0 }}>
        <Text style={{ fontWeight: 600, color: th.text, textAlign: 'start', whiteSpace: 'nowrap', overflow: 'hidden' }}>{a.name}</Text>
        <Text style={{ color: th.textSecondary, textAlign: 'start', whiteSpace: 'nowrap', overflow: 'hidden' }}>{a.summary}</Text>
        <CompatBadge compat={a.compat} />
      </View>
      <MainButton a={a} />
    </View>
  );
}

// Discover / a category / search results: one card per package (F-Droid first, "also in IzzyOnDroid")
export function AndroidResults({ query, category, onOpen }) {
  const s = useStore(android.state);
  const page = android.usePage({ query, category });                    // lord.android.store list/search, paged (endless.js)
  const apps = M.dedupe(page.apps, s.repoOrder);
  return <View style={{ gap: spacing.sm }}>{apps.map((a) => <Card key={`${a.repo}:${a.id}`} a={a} onOpen={onOpen} />)}</View>;
}

export function AndroidDetail({ a }) {
  const { t: tr } = useLocale();
  const th = useTheme();
  const full = android.useDetail(a.repo, a.id);                         // show <package>
  if (!full) return null;
  const perms = M.permissionGroups((full.versions.find((v) => v.versionCode === full.versionCode) || {}).permissions);
  return (
    <View style={{ gap: spacing.lg }}>
      <View style={{ flexDirection: 'row', gap: spacing.lg, alignItems: 'center' }}>
        <AndroidIcon a={full} size={96} />
        <View style={{ flex: 1, minWidth: 0 }}>
          <Text style={{ fontSize: typeScale.title, fontWeight: 700, color: th.text, textAlign: 'start' }}>{full.name}</Text>
          <Text style={{ color: th.textSecondary, textAlign: 'start' }}>{[full.author, full.license, tr('android.from', { repo: full.repo })].filter(Boolean).join(' · ')}</Text>
          <CompatBadge compat={full.compat} />
        </View>
        <MainButton a={full} />
      </View>
      {M.noteKey(full.note) ? <GroupBox><Text style={{ textAlign: 'start' }}>{tr(M.noteKey(full.note))}</Text></GroupBox> : null}
      {M.antiFeatureRows(full.antiFeatures).map((r) => (
        <Text key={r.id} style={{ color: r.danger ? th.danger : th.warning, textAlign: 'start' }}>⚠ {tr(r.key)}</Text>
      ))}
      <ScrollView horizontal style={{ height: 320 }}>
        <View style={{ flexDirection: 'row', gap: spacing.md }}>
          {full.screenshots.map((sh) => <android.Shot key={sh.path} repo={full.repo} file={sh} height={320} />)}
        </View>
      </ScrollView>
      {M.descriptionBlocks(full.description).map((b, i) => (b.kind === 'list'
        ? <View key={i}>{b.items.map((x, k) => <Text key={k} style={{ textAlign: 'start' }}>• {x}</Text>)}</View>
        : <Text key={i} style={{ textAlign: 'start' }}>{b.text}</Text>))}
      <GroupBox title={tr('android.detail.info')}>
        <Text style={{ textAlign: 'start' }}>{tr('android.detail.version', { name: full.version, size: formatBytes(full.size) })}</Text>
        <Text style={{ textAlign: 'start' }}>{perms.groups.map((g) => tr(g.key)).join(', ')}{perms.other ? ` ${tr('android.perm.more', { n: perms.other })}` : ''}</Text>
      </GroupBox>
    </View>
  );
}

// Settings → Android → Stores (also reachable from the section's toolbar)
export function AndroidStores() {
  const { t: tr } = useLocale();
  const s = useStore(android.state);
  const rows = M.storeRows(s.stores, { gapps: s.gapps });
  return (
    <GroupBox title={tr('android.stores.title')}>
      {rows.map((r) => (
        <View key={r.id} style={{ flexDirection: 'row', alignItems: 'center', gap: spacing.md, opacity: r.soon ? 0.45 : 1 }}>
          <View style={{ flex: 1 }}>
            <Text style={{ textAlign: 'start' }}>{r.name}</Text>
            {r.note ? <Text style={{ fontSize: typeScale.caption, textAlign: 'start' }}>{tr(r.note)}</Text> : null}
          </View>
          {r.kind === 'repo' && r.toggle ? <Toggle value={r.on} onChange={(on) => android.setRepo(r.id, on)} /> : null}
          {r.kind === 'window' ? <Button title={tr(r.action)} onClick={() => (s.gapps ? android.launch('com.android.vending') : android.addGooglePlay())} /> : null}
          {r.kind === 'app' ? <Button title={tr('android.store.viewApp')} onClick={() => android.openApp('fdroid', r.package)} /> : null}
        </View>
      ))}
      <Button title={tr('android.repo.add')} onClick={android.addRepoSheet} />
    </GroupBox>
  );
}
