# "Add Google Play" — notice shown before the person installs it

Status: DRAFT for legal review. Not shown to anyone yet. The "Add Google Play" card stays off until a lawyer has reviewed this text and the flow (docs/ANDROID.md, X14).

How the flow works (facts the notice relies on):
- LordOS and LordOS-bridge never include, host or mirror Google software. Nothing from Google is in the ISO, the APT repository or any GitHub repository.
- Only when the person presses the button, `lordos-bridge android play setup` downloads the Android image that includes Google apps from the Waydroid project's own servers, verifies it against the checksum Waydroid publishes, and installs it unmodified.
- The person then registers the device with Google on Google's own page for uncertified devices. LordOS shows the device ID and opens that page; the person submits it.
- LordOS does not bypass or fake any Google check (no Play Integrity workaround, no impersonation of a certified device).
- The person can remove it at any time (`play remove`), which returns to the image without Google.

---

## Español

**Agregar Google Play**

Google Play y las apps de Google (Play Store, Google Play Services y otras) son software de **Google LLC**. **LordOS no las incluye ni las distribuye**, y no tiene ninguna relación con Google: LordOS no está afiliado, patrocinado, certificado ni aprobado por Google.

Si continuás:

1. LordOS va a descargar, **por pedido tuyo**, una imagen de Android con las apps de Google publicada por el proyecto **Waydroid**, desde sus propios servidores. LordOS solo comprueba que el archivo sea el original y lo instala sin modificarlo.
2. Vas a tener que **registrar este equipo en Google** como equipo no certificado, desde la página oficial de Google. LordOS te muestra el número del equipo y abre esa página; el registro lo hacés vos.
3. El uso de Google Play y de las apps de Google se rige por los **Términos del Servicio y la Política de Privacidad de Google**, que aceptás directamente con Google. Google va a recibir información de este equipo y de tu cuenta según sus propias políticas.

**Tené en cuenta:**
- Este equipo **no está certificado por Google**. Las apps que verifican la integridad del equipo (por ejemplo, bancos, billeteras de pago o algunos servicios de video y juegos) **pueden no funcionar**, y LordOS no intenta saltear esa verificación.
- Las apps de Google pueden dejar de funcionar si Google o Waydroid cambian algo. LordOS no puede garantizar su funcionamiento.
- Podés quitar Google Play cuando quieras desde Configuración → Android. Al hacerlo se borran los datos de Android.

Al tocar **"Descargar e instalar"** confirmás que decidís instalar este software de terceros por tu cuenta y que aceptás los términos de Google.

[Cancelar] [Descargar e instalar]

---

## English

**Add Google Play**

Google Play and Google's apps (Play Store, Google Play Services and others) are software by **Google LLC**. **LordOS does not include or distribute them**, and has no relationship with Google: LordOS is not affiliated with, sponsored, certified or endorsed by Google.

If you continue:

1. LordOS will download, **at your request**, an Android image with Google's apps published by the **Waydroid** project, from Waydroid's own servers. LordOS only checks that the file is the original one and installs it unmodified.
2. You will need to **register this device with Google** as an uncertified device, on Google's official page. LordOS shows you the device ID and opens that page; you complete the registration yourself.
3. Your use of Google Play and Google's apps is governed by **Google's Terms of Service and Privacy Policy**, which you accept directly with Google. Google will receive information about this device and your account under its own policies.

**Please note:**
- This device is **not certified by Google**. Apps that check device integrity (for example banking apps, payment wallets, and some video and game services) **may not work**, and LordOS does not try to get around that check.
- Google's apps may stop working if Google or Waydroid change something. LordOS cannot guarantee they will work.
- You can remove Google Play at any time in Settings → Android. Doing so erases Android's data.

By pressing **"Download and install"** you confirm that you are choosing to install this third-party software yourself and that you accept Google's terms.

[Cancel] [Download and install]

---

## Português

**Adicionar o Google Play**

O Google Play e os apps do Google (Play Store, Google Play Services e outros) são software da **Google LLC**. **O LordOS não os inclui nem os distribui**, e não tem nenhuma relação com o Google: o LordOS não é afiliado, patrocinado, certificado nem aprovado pelo Google.

Se você continuar:

1. O LordOS vai baixar, **a seu pedido**, uma imagem do Android com os apps do Google publicada pelo projeto **Waydroid**, dos próprios servidores do Waydroid. O LordOS só confere se o arquivo é o original e o instala sem modificá-lo.
2. Você vai precisar **registrar este dispositivo no Google** como dispositivo não certificado, na página oficial do Google. O LordOS mostra o número do dispositivo e abre essa página; o registro é feito por você.
3. O uso do Google Play e dos apps do Google é regido pelos **Termos de Serviço e pela Política de Privacidade do Google**, que você aceita diretamente com o Google. O Google vai receber informações deste dispositivo e da sua conta conforme as próprias políticas.

**Atenção:**
- Este dispositivo **não é certificado pelo Google**. Apps que verificam a integridade do dispositivo (por exemplo, bancos, carteiras de pagamento e alguns serviços de vídeo e jogos) **podem não funcionar**, e o LordOS não tenta contornar essa verificação.
- Os apps do Google podem parar de funcionar se o Google ou o Waydroid mudarem algo. O LordOS não pode garantir o funcionamento deles.
- Você pode remover o Google Play quando quiser em Configurações → Android. Isso apaga os dados do Android.

Ao tocar em **"Baixar e instalar"**, você confirma que está escolhendo instalar este software de terceiros por conta própria e que aceita os termos do Google.

[Cancelar] [Baixar e instalar]

---

## Questions for the lawyer

1. Is a person-initiated download, from the third party's own servers and unmodified, of an image containing Google's apps acceptable for LordOS as a project (no hosting, no mirroring, no bundling)?
2. Is naming "Google Play" in this descriptive way (no logos) acceptable nominative use of the trademark?
3. Is the waiver/acknowledgement wording sufficient, and does it need country-specific additions (Argentina, EU, US)?
4. Does anything change if LordOS is distributed commercially or with paid support?
5. Any obligation regarding the Waydroid image's own licence terms or Google's terms for uncertified-device registration?
