# Android in LordOS Settings and the Store: texts, status API and hooks (prototype)

Draft for the LordOS side of Android (docs/ANDROID.md §2, §4.1, §5.1). The `lordos-bridge android` command in this
repository implements the same flow from a terminal; the Settings page and the Store card would call it (or its future
`lord.android.*` equivalents, hook X7) and read the JSON status below. Nothing here is in LordOS yet: every privileged
step is a reviewed hook.

The texts follow LordOS's rules: en and es together (pt is added when it goes into `assets/locales/`), keys under one
namespace (`android.*`), `{placeholders}` for values, Spanish with voseo like the rest of LordOS.

## 1. The command

```sh
lordos-bridge android enable [--backend lord-droid|waydroid] [--translator none|general|games] [--yes]
lordos-bridge android disable [--remove] [--yes]
lordos-bridge android status [--json]
lordos-bridge android image fetch|verify [system-vanilla|vendor]
lordos-bridge android play setup|registered|remove [--yes]
lordos-bridge android translator set games|general|none [--yes]
lordos-bridge android hooks            # the future LordOS hooks the stubs stand for
```

Anything that downloads a third party's file (the Android image, Google Play's image, a translator) asks first; with
no terminal and no `--yes` it refuses and downloads nothing.

Backends:

- `lord-droid` (default, the product): privileged steps are stubs mapped 1:1 to the hooks in §4.
- `waydroid` (test VMs only): drives stock Waydroid with fixed argv through `sudo` so the maintainer can try the flow
  before the hooks exist. It runs only with `LORDOS_BRIDGE_TEST_VM=1`; `LORDOS_BRIDGE_DRYRUN=1` prints the commands.
  Waydroid downloads its own images (`waydroid init -s VANILLA|GAPPS`, checked against its OTA's SHA-256), so our
  fetcher is not used. It has no translator support (that would need `waydroid_script`'s unpinned mirrors).

## 2. Status API (`lordos-bridge android status --json`)

One JSON object, `schema: 1`. Fields a Settings page needs:

| Field | Meaning |
|---|---|
| `state` | `off`, `enabling`, `on`, `disabling`, `removing` |
| `step` | while `enabling`: `package`, `binder`, `images`, `install`, `translator`, `boot` (`done` when on) |
| `backend` | `lord-droid` or `waydroid` |
| `state_file_ok` | `false` if the state file was damaged and ignored (show "Reset") |
| `error` | the last failure, English, for the log line; the UI shows its own text by `step` |
| `host_arch` | `x86_64` or `arm64` |
| `translator` | `{needed, profile, installed, offered:{general, games}}`; `needed` is false on arm64 |
| `play` | `{state, gsf_id, register_url}`; `state` is `none`, `consented`, `fetched`, `installed`, `registering`, `registered` |
| `images[]` | `{id, file, size, sha256, offered, downloaded, partial_bytes, publisher, note}` per catalog entry |
| `actions[]` | the buttons that make sense now: `enable`, `disable`, `remove`, `play-setup`, `play-registered`, `play-remove`, `translator-set` |

`downloaded` means the file is present at its pinned size; its hash was checked when it was promoted from `.part` and is
checked again right before every install. `partial_bytes` > 0 means a download can resume.

Example (Android on, waiting for the person to register with Google):

```json
{"schema":1,"state":"on","step":"done","backend":"lord-droid","state_file_ok":true,"error":"","host_arch":"x86_64",
 "translator":{"needed":true,"profile":"general","installed":true,"offered":{"general":false,"games":false}},
 "play":{"state":"registering","gsf_id":"3987654321234567890","register_url":"https://www.google.com/android/uncertified"},
 "images":[{"id":"system-vanilla","file":"lineage-20.0-20260927-VANILLA-waydroid_x86_64-system.zip","size":847449341,
            "sha256":"053552725bf4ae25e2d3f7e6f1947203294aa9d73dc17fe1f3abe646e5d3bd8a","offered":true,"downloaded":true,
            "partial_bytes":0,"publisher":"Waydroid project (LineageOS 20, Android 13)","note":"…"}],
 "actions":["disable","remove","play-registered","play-setup","play-remove","translator-set"]}
```

## 3. Texts

### 3.1 Settings → Android

| Key | English | Español |
|---|---|---|
| `android.title` | Android | Android |
| `android.switch` | Turn on Android apps | Activar apps de Android |
| `android.switchHint` | Runs Android apps in their own windows. Nothing Android is installed or running until you turn it on. | Ejecuta apps de Android en sus propias ventanas. Nada de Android se instala ni corre hasta que lo activás. |
| `android.confirmTitle` | Turn on Android apps? | ¿Activar las apps de Android? |
| `android.confirmBody` | LordOS will install the Android support package and download Android 13 (LineageOS 20, from the Waydroid project, about {size}). The download is checked against a pinned fingerprint. Nothing from Google is downloaded. F-Droid is the default store. | LordOS va a instalar el paquete de soporte de Android y descargar Android 13 (LineageOS 20, del proyecto Waydroid, unos {size}). La descarga se comprueba contra una huella fijada. No se descarga nada de Google. F-Droid es la tienda predeterminada. |
| `android.confirmOk` | Turn on | Activar |
| `android.notNow` | Not now | Ahora no |
| `android.step.package` | Installing Android support… | Instalando el soporte de Android… |
| `android.step.binder` | Preparing the system… | Preparando el sistema… |
| `android.step.images` | Downloading Android… {percent} % | Descargando Android… {percent} % |
| `android.step.install` | Checking and installing Android… | Comprobando e instalando Android… |
| `android.step.translator` | Setting up ARM translation… | Configurando la traducción ARM… |
| `android.step.boot` | Starting Android for the first time… | Iniciando Android por primera vez… |
| `android.on` | Android is on | Android está activado |
| `android.off` | Android is off. Its apps and data are kept. | Android está desactivado. Sus apps y datos se conservan. |
| `android.failed` | Android could not be turned on: {step}. Try again to continue where it stopped. | No se pudo activar Android: {step}. Probá de nuevo para seguir donde se detuvo. |
| `android.retry` | Try again | Probar de nuevo |
| `android.resume` | Resume download | Seguir la descarga |
| `android.damaged` | Android's settings were damaged and were not used. Reset them to start again. | La configuración de Android estaba dañada y no se usó. Restablecela para empezar de nuevo. |
| `android.reset` | Reset | Restablecer |
| `android.remove` | Remove Android completely | Quitar Android por completo |
| `android.removeTitle` | Remove Android completely? | ¿Quitar Android por completo? |
| `android.removeBody` | Android's data goes to the Trash first. Then the Android images, the ARM translator and Google Play (if you added it) are deleted. | Los datos de Android van primero a la Papelera. Después se borran las imágenes de Android, el traductor ARM y Google Play (si lo agregaste). |
| `android.removeOk` | Remove | Quitar |
| `android.removed` | Android was removed. Its data is in the Trash. | Se quitó Android. Sus datos están en la Papelera. |
| `android.sharedFolder` | Shared folder: {path} | Carpeta compartida: {path} |
| `android.storage` | Android uses {size} | Android ocupa {size} |

### 3.2 ARM translation profiles

| Key | English | Español |
|---|---|---|
| `android.translator.title` | ARM translation | Traducción ARM |
| `android.translator.hint` | Many Android apps and most games are built only for phone (ARM) processors. A translator lets them run on this computer. You can change this later. | Muchas apps de Android y la mayoría de los juegos están hechos solo para procesadores de teléfono (ARM). Un traductor permite que corran en esta computadora. Podés cambiarlo después. |
| `android.translator.none` | None | Ninguno |
| `android.translator.noneHint` | Smallest. Only apps built for this computer's processor run. | El más liviano. Solo corren las apps hechas para el procesador de esta computadora. |
| `android.translator.general` | General apps | Apps en general |
| `android.translator.generalHint` | Google's libndk_translation. Good for most apps; reported faster on AMD processors. | libndk_translation de Google. Bien para la mayoría de las apps; dicen que es más rápido en procesadores AMD. |
| `android.translator.games` | Games | Juegos |
| `android.translator.gamesHint` | Intel's libhoudini. Broader game compatibility, according to other people's reports. | libhoudini de Intel. Más compatibilidad con juegos, según lo que informan otras personas. |
| `android.translator.notOffered` | Not available yet | Todavía no está disponible |
| `android.translator.notNeeded` | Not needed: this computer runs ARM apps natively. | No hace falta: esta computadora corre apps ARM de forma nativa. |
| `android.translator.confirmTitle` | Download {name}? | ¿Descargar {name}? |
| `android.translator.confirmBody` | {name} belongs to {publisher} and is not part of LordOS. It is downloaded from {publisher}'s own servers at your request and checked against a pinned fingerprint; LordOS never ships or hosts it. Some apps fail anyway (anti-cheat, some Vulkan games). | {name} pertenece a {publisher} y no es parte de LordOS. Se descarga de los servidores de {publisher} porque lo pedís, y se comprueba contra una huella fijada; LordOS nunca lo incluye ni lo aloja. Algunas apps fallan igual (anti-trampas, algunos juegos Vulkan). |
| `android.translator.download` | Download | Descargar |
| `android.translator.restart` | Android restarts to use the new profile. | Android se reinicia para usar el perfil nuevo. |

### 3.3 Store → Android apps → Add Google Play

| Key | English | Español |
|---|---|---|
| `android.play.card` | Add Google Play | Agregar Google Play |
| `android.play.cardHint` | Install apps from the Play Store with your Google account. | Instalá apps desde Play Store con tu cuenta de Google. |
| `android.play.title` | Add Google Play? | ¿Agregar Google Play? |
| `android.play.owner` | Google's apps (Play Store, Play Services) belong to Google and are not part of LordOS. They come from the Waydroid project's image (about {size}), checked against a pinned fingerprint. | Las apps de Google (Play Store, Play Services) son de Google y no son parte de LordOS. Vienen de la imagen del proyecto Waydroid (unos {size}), comprobada contra una huella fijada. |
| `android.play.limits` | This computer is not Play Protect certified. Apps that need it will not work: banking, Google Wallet, Netflix and other protected video, many games with anti-cheat. | Esta computadora no tiene la certificación Play Protect. Las apps que la necesitan no van a funcionar: bancos, Google Wallet, Netflix y otros videos protegidos, muchos juegos con anti-trampas. |
| `android.play.account` | You register this computer with your own Google account on Google's page. LordOS never sees your password. | Registrás esta computadora con tu propia cuenta de Google en la página de Google. LordOS nunca ve tu contraseña. |
| `android.play.fresh` | Android's data starts fresh: apps already installed in Android are removed, and their data goes to the Trash. | Los datos de Android empiezan de cero: se quitan las apps ya instaladas en Android y sus datos van a la Papelera. |
| `android.play.ok` | Add Google Play | Agregar Google Play |
| `android.play.downloading` | Downloading Google Play… {percent} % | Descargando Google Play… {percent} % |
| `android.play.registerTitle` | Register this computer with Google | Registrá esta computadora en Google |
| `android.play.registerBody` | 1. Open Google's page and sign in with your Google account. 2. Paste this Android ID and press Register. 3. Wait a few minutes, then press "I registered it". | 1. Abrí la página de Google e iniciá sesión con tu cuenta de Google. 2. Pegá este ID de Android y tocá Register. 3. Esperá unos minutos y tocá "Ya lo registré". |
| `android.play.id` | Android ID: {id} | ID de Android: {id} |
| `android.play.copy` | Copy | Copiar |
| `android.play.openPage` | Open Google's page | Abrir la página de Google |
| `android.play.registered` | I registered it | Ya lo registré |
| `android.play.idNotReady` | Android is still starting. Try again in a minute. | Android todavía está iniciando. Probá de nuevo en un minuto. |
| `android.play.ready` | Google Play is ready. Open the Play Store and sign in. | Google Play está listo. Abrí Play Store e iniciá sesión. |
| `android.play.open` | Open Google Play | Abrir Google Play |
| `android.play.remove` | Remove Google Play | Quitar Google Play |
| `android.play.removeBody` | Android's data goes to the Trash and Android starts again without Google's apps. | Los datos de Android van a la Papelera y Android vuelve a iniciar sin las apps de Google. |

### 3.4 Errors shown to the person (by downloader result)

| Key | English | Español |
|---|---|---|
| `android.err.notPinned` | Not available yet. | Todavía no está disponible. |
| `android.err.network` | No connection to the download server. Try again later. | No hay conexión con el servidor de descarga. Probá más tarde. |
| `android.err.truncated` | The download stopped. Try again to resume it. | La descarga se cortó. Probá de nuevo para seguirla. |
| `android.err.mismatch` | The downloaded file is not the expected one, so it was deleted. Nothing was installed. | El archivo descargado no es el esperado, así que se borró. No se instaló nada. |
| `android.err.redirect` | The server sent the download to a place LordOS doesn't trust. Nothing was installed. | El servidor mandó la descarga a un lugar en el que LordOS no confía. No se instaló nada. |
| `android.err.disk` | Not enough space, or the download folder can't be used. | No hay espacio suficiente, o no se puede usar la carpeta de descargas. |

## 4. Hooks the stubs stand for (LordOS, each reviewed first)

| Stub (in `src/backend.c`) | LordOS hook | Notes |
|---|---|---|
| `pkg-install` | Store's existing `pkg-install` job for `lordos-bridge-android` | not new |
| `X1:android-binder` | admin.c `android-binder` | `modprobe binder_linux devices=binder,hwbinder,vndbinder`, fixed path and args |
| `X2:android-image-install <slot>` | admin.c `android-image-install` | file by fd; size + SHA-256 rechecked as root; slots `system-vanilla`, `system-gapps`, `vendor`, `translator-general`, `translator-games`, `translator-none` (clear) into `/var/lib/lordos-bridge/android/images/` |
| `X3:android-start`, `X3:android-stop` | admin.c `android-start` / `android-stop` | `/usr/lib/lordos/bin/lord-droid`, uid from the session |
| `X4:android-binder-fds` | admin.c `android-binder-fds` | binder fds to the person's `lord-droidd` |
| `X5:android-remove data\|all` | admin.c `android-remove` | **needs a `data` variant** (Google Play add/remove wipes data but keeps images); data to the Trash first |
| `X8:lord-droidd:gsf-id` | `lord-droidd` closed query | reply treated as untrusted: 1–20 digits or refused |
| `lord-droidx:extract` | new sandboxed helper | translator files out of the publisher's image, fds in, files out, each hashed against the signed list |
| our fetcher (`src/fetch.c`) | X11 fixed-host fetcher | hosts per entry: `sourceforge.net`, `downloads.sourceforge.net`, `*.dl.sourceforge.net` (Waydroid's OTA files), `dl.google.com` (translator) |
| `open-url` | LordOS's open-in-default-browser | only `https://www.google.com/android/uncertified` |
| UI (§3) | X7 `lord.android.*` + X14 product/legal decision | the Settings page and Store card |
