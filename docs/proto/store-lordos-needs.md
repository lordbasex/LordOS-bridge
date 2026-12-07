# Android apps in the LordOS Store: what LordOS needs

Status: **proposal** from the `proto/store` prototype (2026-12-06). Nothing here is in the LordOS repository. Every
item that adds a native call, a program run by lord-server, a network path or a deny-list entry is a hook from
docs/ANDROID.md §6 and needs the maintainer's review before it is written (AGENTS.md).

The prototype that backs this proposal is `lordos-bridge-store` plus the sandboxed helper `lordos-bridge-fdroid`
(store/README.md). In LordOS the same C code moves into lord-server and a helper, the way Flathub's catalog works
today (`server/src/fpakas.c`, `lord-appstream`, `ui/js_flatpak.c`, `sdk/flathub.js`, `apps/store/flathubpages.js`).

## 1. How the pieces map

| Prototype (LordOS-bridge) | LordOS (proposed) | Precedent |
|---|---|---|
| `lordos-bridge-fdroid` helper (`store/fdroid/`) | the same helper, installed at `/usr/lib/lordos/bin/lordos-bridge-fdroid` by `lordos-bridge-android`, or moved to `server/src/droidstore/` as `lord-fdroid` | `lord-appstream` (E7) |
| `fdline_parse` (the trusted check) | `server/src/droidstore/fdline.c` in lord-server, on every line before JS sees it | `fpakas_line` |
| `refresh` (curl in the prototype) | lord-fetch request `FQ_FDROID` on a new connector `lordos-net-android` | `FQ_THEMES` (memfd + size/SHA-256 checked by lord-server) |
| `repos.tsv`, `state`, catalogs, APK and asset cache | `~/.local/share/lordos/android/store/` (owned by lord-server) | Flathub's catalog cache |
| `list` / `search` / `categories` / `show` | done in JS over `lord.android.store.catalog()` rows | `flathubmodel.filterCatalog` |
| `asset` | `lord.android.store.asset(repo, path)` | Flathub icons via `thumb:` |
| `install` / `remove` / `installed` with backends | `lord.android.install` / `remove` / `list` (hook X7), backend `waydroid` for the MVP, then `lord-droidd` | `lord.flatpak.start` closed list |
| `store/js/androidstoremodel.js` | `sdk/androidmodel.js` (+ node test) | `sdk/flathubmodel.js` |
| `docs/proto/store-android-section.jsx` | `apps/store/androidpages.js` | `apps/store/flathubpages.js` |

## 2. UI: the Store app (`apps/store/`)

1. **Sidebar** (`index.jsx`, the "Origin" section, today line ~580 and the skinned page list ~605): replace the
   disabled `SidebarItem` for `store.src.android` ("Soon") with a live item `src:android` shown when
   `android.supported()` (x86-64 PCs and the Raspberry Pi 5); the count is the catalog's app count after dedupe.
   Same change in `storeViewModel`'s page list (`soon: false`).
2. **New file `apps/store/androidpages.js`** (the mock is `docs/proto/store-android-section.jsx`), exporting:
   - `AndroidPage` — when Android is off: one card "Turn on Android apps" (the same job as Settings → Android, X1/X2
     admin actions, person-only), the F-Droid explanation and the "Add Google Play" card (off by default,
     docs/ANDROID.md §4.1). When on: Discover (recently updated, categories) over the catalog.
   - `AndroidResults` (search + category, paged with `endless.js`), cards deduped per package (`M.dedupe`, F-Droid
     first, "also in IzzyOnDroid").
   - `AndroidDetail` — icon, name, author · licence · repository, the compat badge, notes (Aurora's ToS note),
     anti-feature warnings (KnownVuln asks again), screenshots (verified files via `thumb:`), the description blocks,
     version, size, permission groups, source code link (opened with the default browser, https only).
   - `AndroidInstalled` and `AndroidUpdates` — rows from `lord.android.list()` joined with the catalog; "Update all".
   - `AndroidSettings` — the stores list (`M.storeRows`): F-Droid (on), IzzyOnDroid (off), "Add a repository"
     (address + fingerprint, `M.repoForm`), Google Play (a window, only with the GAPPS image), Aurora (an app, never
     featured, with its note), "LordOS (later)" greyed.
3. **Installed / Updates pages of the Store** (`installedmodel.js`, `origincol.js`): Android apps appear with the
   origin chip "Android" and their repository; updates counted in the sidebar badge.
4. **`resetKey`** in `index.jsx`: add `app.android ? 'android'` to the ScrollView reset key list.
5. **Hands**: every Android page sits inside the Store's existing `handsDeny` view; nothing new.
6. **Settings → Android** (new pane, `apps/settings/`): the on/off switch, the translation profile (none / General /
   Games, docs/ANDROID.md §5.1), the same stores list (shared component from the SDK, per the
   "per-display features in every theme" rule the stores UI goes in the SDK, not in a theme).

## 3. SDK

1. **`sdk/androidmodel.js`** = `store/js/androidstoremodel.js` (pure logic, node test
   `store/tests/androidstoremodel_test.mjs` → `server/tests/android_model_test.mjs`).
2. **`sdk/android.js`** (state and jobs, like `sdk/flathub.js`): `state` store
   `{ on, gapps, stores, repoOrder, catalog, loaded, installed: {pkg: {versionCode}}, jobs: {pkg: {kind, pct}}, msg }`;
   `supported()`, `available()`, `turnOn()`, `loadCatalog({fetch})` (fetch again when older than a day, like
   `APPSTREAM_EVERY`), `asset(repo, path)` → a promise of a local file, `install(repo, pkg, versionCode)`,
   `remove(pkg)`, `launch(pkg)`, `setRepo(id, on)`, `addRepo(address, fingerprint, name)`, `removeRepo(id)`; the job
   pump over `lord.android.take()` as in `flathub.js`.
3. **`sdk/index.js`**: export `android` and the model.
4. **Locales** (`assets/locales/{en,es,pt}/android.json`, all three together; business rule "all languages complete"):

| key | en | es | pt |
|---|---|---|---|
| `android.compat.native` | Runs on this computer | Funciona en esta computadora | Funciona neste computador |
| `android.compat.translation` | Runs with ARM translation | Funciona con traducción ARM | Funciona com tradução ARM |
| `android.compat.needsTranslation` | Needs ARM translation (Settings → Android) | Necesita traducción ARM (Configuración → Android) | Precisa de tradução ARM (Configurações → Android) |
| `android.compat.wontRun` | Won't run on this computer | No funciona en esta computadora | Não funciona neste computador |
| `android.compat.tooNew` | Needs a newer Android | Necesita un Android más nuevo | Precisa de um Android mais novo |
| `android.compat.tooBig` | Too big to download (over 2 GB) | Demasiado grande para descargar (más de 2 GB) | Grande demais para baixar (mais de 2 GB) |
| `android.action.turnOn` | Turn on Android apps | Activar apps de Android | Ativar apps Android |
| `android.action.install` | Install | Instalar | Instalar |
| `android.action.update` | Update | Actualizar | Atualizar |
| `android.action.open` | Open | Abrir | Abrir |
| `android.action.installing` | Installing… | Instalando… | Instalando… |
| `android.action.removing` | Removing… | Quitando… | Removendo… |
| `android.anti.Ads` | Shows ads | Muestra publicidad | Mostra anúncios |
| `android.anti.Tracking` | Tracks you | Te rastrea | Rastreia você |
| `android.anti.NonFreeNet` | Uses a non-free network service | Usa un servicio de red no libre | Usa um serviço de rede não livre |
| `android.anti.NonFreeAdd` | Promotes non-free add-ons | Promueve complementos no libres | Promove complementos não livres |
| `android.anti.NonFreeDep` | Needs non-free software | Necesita software no libre | Precisa de software não livre |
| `android.anti.NonFreeAssets` | Contains non-free assets | Contiene recursos no libres | Contém recursos não livres |
| `android.anti.NSFW` | Content not for all ages | Contenido no apto para todo público | Conteúdo não adequado para todas as idades |
| `android.anti.UpstreamNonFree` | Its upstream source is not free | Su código de origen no es libre | O código de origem não é livre |
| `android.anti.KnownVuln` | This version has a known vulnerability | Esta versión tiene una vulnerabilidad conocida | Esta versão tem uma vulnerabilidade conhecida |
| `android.anti.DisabledAlgorithm` | Signed with a weak algorithm | Firmada con un algoritmo débil | Assinada com um algoritmo fraco |
| `android.anti.NoSourceSince` | Its source code is no longer available | Su código fuente ya no está disponible | O código-fonte não está mais disponível |
| `android.anti.TetheredNet` | Depends on one network service | Depende de un único servicio de red | Depende de um único serviço de rede |
| `android.anti.ApplicationDebuggable` | Built for debugging | Compilada para depuración | Compilada para depuração |
| `android.anti.other` | Has a warning from its repository | Tiene un aviso de su repositorio | Tem um aviso do seu repositório |
| `android.note.aurora` | Aurora Store signs in to Google Play with shared accounts, against Google's terms; it can stop working at any time. | Aurora Store entra a Google Play con cuentas compartidas, en contra de los términos de Google; puede dejar de funcionar en cualquier momento. | A Aurora Store entra no Google Play com contas compartilhadas, contra os termos do Google; pode parar de funcionar a qualquer momento. |
| `android.note.googlePlay` | Google's apps belong to Google; they come from Waydroid's GAPPS image. Banking apps, Google Wallet and DRM video won't work. | Las apps de Google son de Google; vienen de la imagen GAPPS de Waydroid. Las apps de bancos, Google Wallet y el video con DRM no funcionan. | Os apps do Google são do Google; vêm da imagem GAPPS do Waydroid. Apps de bancos, Google Wallet e vídeo com DRM não funcionam. |
| `android.note.later` | Coming later | Más adelante | Mais adiante |
| `android.store.openPlay` | Open Google Play | Abrir Google Play | Abrir o Google Play |
| `android.store.addPlay` | Add Google Play… | Agregar Google Play… | Adicionar Google Play… |
| `android.store.viewApp` | View in F-Droid | Ver en F-Droid | Ver no F-Droid |
| `android.stores.title` | Stores | Tiendas | Lojas |
| `android.repo.add` | Add a repository… | Agregar un repositorio… | Adicionar um repositório… |
| `android.repo.badAddress` | The address must start with https:// | La dirección tiene que empezar con https:// | O endereço deve começar com https:// |
| `android.repo.badFingerprint` | The fingerprint is 64 hexadecimal characters (the repository shows it) | La huella son 64 caracteres hexadecimales (la muestra el repositorio) | A impressão digital tem 64 caracteres hexadecimais (o repositório a mostra) |
| `android.from` | from {repo} | de {repo} | de {repo} |
| `android.detail.info` | Information | Información | Informações |
| `android.detail.version` | Version {name} · {size} | Versión {name} · {size} | Versão {name} · {size} |
| `android.perm.camera` / `microphone` / `location` / `contacts` / `storage` / `network` / `phone` / `bluetooth` / `install` | Camera / Microphone / Location / Contacts / Files / Internet / Phone and SMS / Bluetooth / Installs apps | Cámara / Micrófono / Ubicación / Contactos / Archivos / Internet / Teléfono y SMS / Bluetooth / Instala apps | Câmera / Microfone / Localização / Contatos / Arquivos / Internet / Telefone e SMS / Bluetooth / Instala apps |
| `android.perm.more` | and {n} more | y {n} más | e mais {n} |
| `android.err.download` | The download doesn't match the signed catalog; nothing was installed. | La descarga no coincide con el catálogo firmado; no se instaló nada. | O download não corresponde ao catálogo assinado; nada foi instalado. |
| `android.err.replay` | The repository sent an older catalog than the one we have; it was refused. | El repositorio mandó un catálogo más viejo que el que ya tenemos; se rechazó. | O repositório enviou um catálogo mais antigo do que o que já temos; foi recusado. |
| `android.err.key` | The repository isn't signed with the key you added; it was refused. | El repositorio no está firmado con la clave que agregaste; se rechazó. | O repositório não está assinado com a chave que você adicionou; foi recusado. |

Category names come translated from the index itself (F-Droid's `repo.categories`), so they need no keys.

## 4. lord-server (C) — hooks X7, X10, X11, X16

1. **`lord.android.store.*`** (new `server/src/ui/js_android.c`, theme and Store realm only; refused to `.lpk` apps,
   to community themes and while Hands is injecting):
   - `catalog()` → rows `{ repo, id, name, summary, icon:{path,sha256,size}|null, categories:[], license, author,
     added, updated, versions:[…] }` from the checked line index, plus `categories()` (id → translated name).
     Language from the session locale, never from JS.
   - `description(repo, id)` and `screenshots(repo, id)` (lazy, like `lord.flatpak.description`).
   - `stores()`, `repos()`; `setRepo(id, on)`; `addRepo(address, fingerprint, name)` and `removeRepo(id)` —
     **person-only** (a security decision: the pinned key), refused while Hands is injecting; address checked by the
     same grammar as `address_ok` (https, no user info/query/fragment/`..`), fingerprint 64 hex.
   - `refresh()` → job id; `asset(repo, path)` → job id, the answer a path inside the store's cache; `take()` → job
     events. JS never passes a URL, a hash or a file path: lord-server looks the path up in its own checked catalog
     and takes the size and SHA-256 from there.
2. **The helper**: run as `lord-appstream` is, the files opened by lord-server, `sandbox_apply_helper()` instead of
   the prototype's own seccomp filter (`store/fdroid/fdhelper.c` keeps the same contract: stdin entry.jar, fd 3
   index-v2.json, stdout the lines, the `--entry` mode). It links only libc; the RSA check is our own
   (`pkg/crypto.c`'s `rsa_verify`, which the prototype copies unchanged), so OpenSSL stays out (X10 answered with
   "own RSA-PKCS#1 verify").
3. **Anti-rollback**: lord-server keeps the last accepted entry timestamp per repository and refuses an older signed
   entry (the prototype's `state` file). F-Droid's own client does the same.
4. **Network (X11)**: `lord-fetch` gains `FQ_FDROID {"repo":i,"what":"entry|index|file","path":…,"max":N}` + a
   socket from the new connector **`lordos-net-android`** (its own scope and firewall row "Android store"). The host
   is the configured repository's host only (no redirect to another host; F-Droid mirrors listed in the index are
   **not** followed in the MVP). Caps: entry.jar 1 MiB, index-v2 512 MiB, icon/screenshot 8 MiB, APK 2 GiB (a signed index naming a bigger APK gets it
   listed as "too-big": never offered, never fetched).
   The answer is a sealed memfd; lord-server checks size + SHA-256 before anything reads it (`FR_THEMES` precedent).
5. **Install (X7)**: `lord.android.install(repo, pkg, versionCode)` — lord-server finds that version in its catalog,
   refuses it unless its compat is native/translation and its minSdk fits the image, downloads it (above), checks
   size + SHA-256, then hands it to Android:
   - **MVP backend `waydroid`** (stock Waydroid, what the lead is wiring): lord-server runs
     `/usr/bin/waydroid app install <path in lord-server's own cache>` with a fixed argv, no shell, a clean
     environment. Waydroid exits 0 even when Android refuses an APK (an older version already installed stays, a
     downgrade or another signer is refused silently), so success means `waydroid shell -- dumpsys package <pkg>`
     now shows exactly the requested versionCode; anything else is a failure and nothing is recorded. `waydroid
     shell` needs root on stock Waydroid, so lord-server (not the person) must run that query, or the install
     can't be confirmed and is refused (fail closed); lord-droidd answers this from PackageManager directly. `remove` = `waydroid app remove <package>` (package by
     grammar). **This is a new "lord-server runs a program" exception**, of the same closed-list kind as the
     Flatpak E1 commands, and needs its own approval.
   - **Product backend `lord-droid`**: lord-server sends `{"op":"install","package":…,"versionCode":…,"sha256":…}` + the
     APK as an fd to the person's `lord-droidd` over its socket (doc/wire.h framing); `lord-droidd` installs it through
     PackageManager's session API on binder and answers `{"ok":true}` or `{"error":"…"}`. No path crosses.
6. **Deny list (X12)**: `fsops_protected` gains `~/.local/share/lordos/android/store/` (it holds the pinned
   repository keys and the verified caches: writing there from `lord.fs` would let a page swap a key or an APK).
7. **Code bundles**: none new (the pages are in the Store's bundle); `tools/code-manifest.mjs` unchanged.

## 5. The install interface (both backends)

```
install(apk, package, versionCode, sha256) → ok | {error}
remove(package) → ok | {error}
list() → [{package, versionCode | null}]
```

The prototype's `store/src/droid.h` implements it four ways: `stub` (tests), `waydroid` (MVP), `adb` (test VMs),
`lord-droid` (answers "unavailable" until lord-droidd exists). The caller has always checked the APK against the
signed index first. What is still open: checking that the APK's own package name and signer match the index
(`manifest.signer.sha256`) before handing it over; Android's PackageManager already refuses an update signed by
another key, and the SHA-256 pins the exact file, so this is defence in depth for `lord-droidd` (needs a small APK
signing-block reader, the same sandbox as the index reader).

## 6. Every change also updates (CLAUDE.md)

When this lands: CHANGELOG `[Unreleased]`, the paper (en/es/pt) with the new capability, `web/content/features/`,
the FAQ ("Can I install Android apps?"), AGENTS.md entries for each approved hook, a migration only if a settings
key is renamed (new keys need none), and `docs/VM-SETUP.md` for Waydroid on the test VM.
