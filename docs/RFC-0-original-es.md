# LordBridge — Plataforma de compatibilidad de aplicaciones para LordOS

> **Documento de diseño técnico y hoja de ruta**  
> Estado: propuesta / RFC inicial · Fecha: 23 de octubre de 2026  
> Proyecto anfitrión: [LordOS](https://lordos.org) · Público: desarrolladores, colaboradores, testers y mantenedores

## 0. Resumen ejecutivo

**LordBridge** es una propuesta de herramienta **opcional** para LordOS que ofrece una experiencia unificada para detectar, configurar, ejecutar y administrar aplicaciones de distintos ecosistemas: Linux, Windows, juegos Windows, Android y —experimentalmente— macOS, incluyendo traducción de arquitecturas de CPU cuando sea necesaria.

LordBridge **no es** un nuevo Wine, Proton, Rosetta, Android ni un emulador universal. Es, en su primera etapa, un **orquestador modular** con un núcleo propio en C, adaptadores externos, controles de seguridad, integración nativa con el escritorio LordOS y una interfaz administrada con el motor HTML/JavaScript del proyecto.

**Propuesta de valor:** el usuario abre un archivo o instala una aplicación; LordBridge detecta qué clase de programa es, explica qué dependencias necesita, obtiene consentimiento, prepara el entorno aislado y presenta la aplicación de manera coherente en el escritorio.

**Principio estratégico:** demostrar primero compatibilidad real y mantenible, no prometer que cualquier `.exe`, `.app` o `.apk` funcionará. El proyecto puede atraer colaboradores por combinar ingeniería de sistemas, escritorio Wayland, runtimes y UX, pero su adopción dependerá de documentación, reproducibilidad y resultados verificables.

### Objetivos

1. Una experiencia integrada para programas ajenos al ecosistema Linux nativo.
2. Mantener el escritorio base de LordOS liviano: **ningún motor pesado por defecto**.
3. Reutilizar tecnología abierta donde resulte viable, sin cerrar la puerta a módulos propios.
4. Integrar aplicaciones al Dock, lanzador, gestor de archivos, notificaciones y permisos.
5. Funcionar en x86-64 y diseñar desde el comienzo la extensión a ARM64.
6. Atraer comunidad mediante un repositorio independiente, RFCs, pruebas y tareas concretas.

### No objetivos iniciales

- Ejecutar todas las aplicaciones macOS o Windows.
- Clonar Rosetta 2, Metal, AppKit, Win32 o Android Framework en el MVP.
- Evadir DRM, licencias, firmas, anticheat o medidas de protección.
- Garantizar que Landlock/cgroups por sí solos proporcionan aislamiento completo.
- Incluir imágenes o componentes propietarios sin derechos de redistribución.
- Prometer compatibilidad con juegos o aplicaciones concretas antes de probarlos.

---

## 1. Contexto de LordOS y restricciones

La integración debe respetar las características declaradas del proyecto:

- Base Debian 13; compositor/servidor gráfico Wayland propio escrito en C.
- UI engine y aplicaciones nativas basadas en HTML/JavaScript; evaluar también integración con QuickJS según la implementación real.
- Prioridad de sencillez, rendimiento, uso contenido de memoria y experiencia consistente.
- Aislamiento de aplicaciones donde corresponda mediante primitivas Linux como Landlock y cgroups.
- Soporte objetivo de hardware x86-64 y ARM64, incluido Raspberry Pi 5; no inferir que todos los motores estarán disponibles en ambos.

**Restricción clave:** LordBridge debe ser un **servicio y conjunto de herramientas opt-in**, no un cambio arquitectónico profundo del compositor. La compatibilidad gráfica debe funcionar usando protocolos cliente de Wayland y, cuando haga falta, Xwayland u otros puentes. No debe cargar módulos de Windows/Android/macOS al iniciar sesión.

### Definiciones para evitar confusión

| Capa | Qué resuelve | Qué NO resuelve |
|---|---|---|
| Formato ejecutable | ELF, PE/COFF, Mach-O, APK | APIs, permisos, CPU |
| Traducción ISA / DBT | x86-64 a ARM64, por ejemplo | Win32/Cocoa/Android APIs |
| Compatibilidad de API/ABI | Wine, Darwin/Fundation | Emulación completa de hardware |
| Contenedor | Espacio Android o prefix aislado | Traducción de APIs por sí mismo |
| Compositor Wayland | Ventanas, entrada, superficies | Frameworks privados del invitado |
| LordBridge Core | Detecta y coordina todo lo anterior | Sustituir a todos los motores |

---

## 2. Decisión arquitectónica principal

### Modelo recomendado: núcleo mínimo + proveedores externos

```text
Archivo / URL / paquete / Store / acceso directo
                  |
          LordBridge UI (LordOS)
                  |
       CLI / API local / Dispatcher
                  |
     LordBridge Core (C, proceso usuario)
       |       |         |        |
   Detector  Planner  Policy  Lifecycle
       |       |         |        |
       +------ Engine Registry --------+
              |       |       |        |
         Wine/PE   Steam    Android  Darwin/Mach-O
          adapter  adapter   adapter   (research)
              |       |       |        |
          CPU translator (opt-in if host/guest differ)
              |
       Desktop Integration Bridge
       Wayland / Xwayland / Dock / menu / clipboard
              |
          Linux kernel + drivers
```

### Separación de responsabilidades

- **Core (`liblordbridge`)**: detección, reglas, selección, metadata, ciclo de vida, estados, errores normalizados. Evitar dependencias de Qt/GTK/Android/Steam.
- **CLI (`lordbridge`)**: punto de entrada para diagnóstico, scripts y automatización.
- **Daemon opcional (`lordbridged`)**: coordinación por sesión de usuario mediante socket Unix; iniciar bajo demanda, sin demonio privilegiado persistente en MVP.
- **UI (`LordBridge Manager`)**: front-end LordOS HTML/JS; comunicarse con API local restringida, nunca ejecutar comandos shell arbitrarios desde HTML.
- **Engine adapters**: ejecutables auxiliares con contrato estable y permiso explícito de acceso a archivos/procesos.
- **Desktop bridge**: integración de ventanas, iconos, acciones del Dock, asociaciones MIME, notificaciones y menús.
- **Security / storage**: perfiles, logs, rutas, descargas verificadas, sandbox según engine.

### Decisiones recomendadas (ADRs)

| ID | Decisión recomendada | Alternativa descartada por ahora | Motivo |
|---|---|---|---|
| ADR-001 | Core en C11/C17 | Core enteramente en JS | superficie pequeña, coherencia con LordOS |
| ADR-002 | Motores externos mediante procesos | linkear todo en un único binario | independencia de licencias y fallos |
| ADR-003 | Comunicación local JSON-RPC versionada sobre Unix socket (provisional) | API de red TCP abierta | integración controlada; validar D-Bus como alternativa |
| ADR-004 | Prefijo/perfil por aplicación o grupo explícito | un Wine prefix global | reproducibilidad y aislamiento de configuraciones |
| ADR-005 | Wine antes de macOS GUI | reimplementar AppKit primero | alcanzar valor tangible antes |
| ADR-006 | Waydroid como proveedor Android inicial | crear Android framework desde cero | coste menor de I+D |
| ADR-007 | FEX en ARM64 solo si requisitos se cumplen | escribir JIT x86 propio inicialmente | menores riesgos y mayor velocidad de validación |
| ADR-008 | Soporte macOS en rama experimental | afirmar soporte Cocoa en 1.0 | compatibilidad GUI todavía incierta |
| ADR-009 | Descargas y engines opt-in | motores preinstalados por defecto | RAM, disco, seguridad y licencias |
| ADR-010 | Integración de menú global por fases | parchear todos los toolkits | APIs distintas y compatibilidad limitada |

---

## 3. Componentes concretos que hay que implementar

### 3.1 Detector de archivos y bundles (P0)

- Reconocer ELF, PE/COFF (`MZ` + cabecera PE), Mach-O 32/64/universal, APK (ZIP con manifiesto Android), `.desktop`, `.msi`, `.exe`, `.app` (directorio macOS, metadata `Info.plist`).
- Detectar **arquitectura real**, ABI, dependencias y plataforma probable; no confiar solo en la extensión.
- Validar tamaños, offsets, cabeceras y rutas: parser robusto contra archivos maliciosos, sin ejecución durante la inspección.
- Manejar bundles/paquetes corruptos, formatos ambiguos, ejecutables con varias arquitecturas.
- Entregar un `DetectionReport` legible por humanos y máquinas.
- Tests de fuzzing para parsers desde el comienzo.

### 3.2 Catálogo de motores y resolución de dependencias (P0)

- Registro de adaptadores instalados y disponibles.
- Capacidades: plataformas admitidas, ISA host/guest, gráficos, audio, requisitos kernel, dependencias GPU, limitaciones.
- Resolver conflictos de versiones, prioridad manual y autodetección con una justificación transparente.
- Chequeos previos: `wine --version`, Xwayland, Vulkan, namespaces, binderfs, RAM y almacenamiento disponibles.
- Diferenciar `supported`, `experimental`, `unsupported`, `missing_dependency` y `unknown`.
- Nunca instalar drivers del kernel ni habilitar servicios privilegiados sin diálogo explícito.

### 3.3 Engine Adapter API (P0)

Contrato propuesto, revisable antes de congelarlo:

```c
struct lb_engine_v1 {
    uint32_t abi_version;
    const char *id;
    int (*probe)(const char *target, void *result);
    int (*prepare)(const char *app_id, void *options);
    int (*launch)(const char *app_id, void *options, void *process);
    int (*stop)(const char *app_id, int mode);
    int (*get_status)(const char *app_id, void *status);
};
```

**Nota:** interfaz ilustrativa, no ABI final: definir serialización, ownership de buffers, cancelación, seguridad, errores, asincronía y compatibilidad de versiones antes de implementarla. Preferir protocolo IPC para engines de terceros en lugar de cargarlos directamente en memoria.

- Timeout de operaciones; cancelación y reintentos seguros.
- Registro estructurado de errores; sin secrets ni paths personales en telemetría pública.
- Versionado semántico del protocolo y tests de conformidad para plugins.

### 3.4 Procesos, sesiones y almacenamiento (P0)

- Estado de app: `discovered -> configured -> ready -> launching -> running -> stopped/failed`.
- Persistir metadatos y perfiles en rutas XDG por usuario.
- Proponer `~/.local/share/lordbridge/apps/`, `~/.config/lordbridge/`, `~/.cache/lordbridge/`; validar política de paths en Debian/LordOS.
- Instalar/desinstalar **perfiles gestionados** sin eliminar datos por defecto.
- Crear `.desktop` y acciones contextuales de modo seguro con escape correcto de argumentos.
- Locks para instalaciones concurrentes; recuperaciones tras crash; journaling de operaciones destructivas.
- Evitar `system()` y construcción de comandos con interpolación de entradas no confiables: `execve` / `posix_spawn` con argv fijo.

### 3.5 Puente gráfico e integración UX (P1)

- Wayland y Xwayland como rutas explícitas; validar compatibilidad real con el compositor LordOS.
- Detección de ventanas, asociación ventana ↔ app ↔ motor, iconos, foco, escalado HiDPI, multimonitor, fullscreen, minimizar, arrastrar/soltar.
- Portapapeles y selección primaria según soporte del compositor, con límites de confianza.
- Integración con Dock, app switcher, launcher, favoritos y notificaciones.
- Menú global **solo para aplicaciones que expongan una API compatible**; no prometer extracción universal de menús Win32/Cocoa/Android.
- File picker nativo mediado por permisos y rutas permitidas.
- Integración de audio y micrófono mediante backend host compatible; Gamepad y periféricos en iteraciones posteriores.
- Aislar puente de ventanas del compositor: fallos de LordBridge no deben derribar la sesión.

### 3.6 UI de LordBridge Manager (P1)

Pantallas sugeridas:

1. **Library**: aplicaciones instaladas y origen, búsqueda/filtros, estado.
2. **Open with LordBridge**: formato detectado, motor propuesto, advertencias y consentimiento.
3. **Runtime Center**: instalar/actualizar motores; tamaño en disco, licencia, origen y versión.
4. **App Settings**: versión de motor, prefijo, permisos, ruta de datos, variables de entorno permitidas, GPU, idioma, compatibilidad.
5. **Diagnostics**: logs redactados, compatibilidad, exportación de bundle para bug report.
6. **Storage**: tamaño por app/runtime, backup, reparación y desinstalación reversible.
7. **Compatibility Report**: funciona/no funciona/con fallos, hardware y fecha de prueba.

Accesibilidad, teclado, internacionalización ES/EN/PT, modo claro/oscuro; no replicar diseños propietarios de otras tiendas.

---

## 4. Soporte Windows: Wine primero (P0/P1)

**Implementar**:

- Adaptador Wine: descubrimiento, prefijos 32/64 bits según compatibilidad, ejecución `.exe`, y flujo MSI cuando el motor lo permita.
- Asociación de `.exe` y opción del menú contextual «Ejecutar con LordBridge».
- Gestión de prefijos separados; exportar/restaurar perfil, registro y ubicación de datos.
- Xwayland como fallback de compatibilidad si el backend Wine seleccionado lo necesita; evaluar backend Wayland según versión disponible.
- Detección de Vulkan/OpenGL, integración PulseAudio/PipeWire/ALSA según host y opciones del usuario.
- Modo diagnóstico para `WINEDEBUG`, logs por aplicación y prueba controlada con programas libres.

**No implementar inicialmente:** reescritura Win32, DRM, drivers de kernel Windows, kernel anti-cheat, ejecución con permisos de administrador host.

**Decisión abierta:** paquete Debian Wine mantenido vs runtime encapsulado/distribuido por LordBridge. Evaluar actualizaciones de seguridad, 32-bit/multiarch, soporte de librerías y mantenimiento.

## 5. Juegos Windows: Proton como módulo separado (P2)

Proton está diseñado alrededor de Steam y utiliza Wine y componentes gráficos adicionales; no tratarlo como sustituto universal de Wine para `.exe` arbitrarios.

- Primer objetivo: detectar Steam instalado, asociar juegos lanzados por Steam con la UI de LordOS y mostrar estado/logs permitidos.
- Integrar versiones Proton **a través de Steam** cuando sea posible; controlar licencias y límites de soporte.
- Probar DXVK / VKD3D-Proton, Vulkan ICD, drivers y GPU; no afirmar compatibilidad general con anticheat o DRM.
- Identificar cuándo la versión de Proton pertenece a Steam frente a motores alternativos administrados por terceros.
- Perfil de rendimiento: límites de FPS opcionales, fullscreen, gamepads, shader cache, uso de VRAM/RAM.

**Decisión:** en 1.0 el módulo puede gestionar lanzamientos de Steam en lugar de mantener su propio fork de Proton.

## 6. Android: Waydroid / AOSP (P2)

Android requiere un **sistema de usuario Android** dentro del contenedor, no simplemente abrir un APK como si fuera ELF.

**Implementar**:

- Probe de binder/binderfs y requisitos de kernel; requisitos de namespaces y contenedores.
- Instalación guiada de un proveedor Waydroid y de imágenes Android autorizadas, verificadas y con sus licencias.
- Controles de start/stop del contenedor, almacenamiento, acceso a red, audio, teclado, mouse, pantalla y ventanas.
- Instalación de APKs legales; resumen de permisos Android, además de permisos de contenedor host.
- Política de integridad de imágenes, backups de datos y eliminación explícita.
- Compatibilidad ARM APKs en host x86-64 o APKs x86 en ARM **no está garantizada**; evaluar bridges de ISA por separado.

**Decisiones difíciles:** binder disponible o integración kernel necesaria; GPU/drivers; uso en hosts Nvidia/AMD; ARM64; políticas de imágenes, integración con el compositor; dependencias de Google Play Services y contenido propietario. Sin promesa de Play Store por defecto.

## 7. macOS: investigación propia de Darwin/Cocoa (P3+)

La pila macOS es la parte **más experimental**. Hay que distinguir entre ejecutar Mach-O CLI y ejecutar aplicaciones Cocoa GUI. Darling implementa loader Mach-O, Darwin y frameworks; sus propios documentos señalan límites significativos en GUI, por lo que no tomar aplicaciones gráficas complejas como criterio inmediato.

### Plan de investigación

1. **Inspector Mach-O**: arquitectura, segmentos, load commands, firmas/códigos, bibliotecas, símbolos, fat binaries; sin ejecución.
2. **Ejecutable controlado**: crear test Mach-O compilado con toolchain adecuada y licencia válida, evitar depender de binarios privativos.
3. **Loader de laboratorio**: mapping, relocaciones, dyld-style linking y manejo de TLS según alcance de tests.
4. **Darwin ABI**: syscalls, Mach IPC, señales, procesos, memoria, rutas, servicios POSIX, aislamiento respecto a ABI Linux.
5. **Objective-C Runtime**: dispatch de mensajes, clases, selectores, ARC/autorelease; estudiar compatibilidad con runtimes abiertos.
6. **Frameworks básicos**: CoreFoundation/Foundation para programas CLI simples; `NSString`, colecciones, archivos, timers.
7. **AppKit básico**: ventanas simples, NSApplication, eventos, menús, renderizado, portapapeles y accesibilidad.
8. **Puente gráfico**: traducir superficie/eventos hacia clientes Wayland; sin acoplarlo al compositor.
9. **Swift y Metal**: posteriores, sujetos a recursos y cobertura de APIs.
10. **Pruebas con terceros**: solo software obtenido legalmente, con matriz reproducible de APIs faltantes.

### Clean-room e ingeniería inversa

- Priorizar documentación pública, especificaciones, pruebas de caja negra y ejemplos controlados.
- Separar observación/especificación de implementación cuando se analice código propietario.
- Mantener registro de procedencia de cada API/estructura; consultar especialistas legales para licencias, DRM y jurisdicciones.
- No incorporar frameworks Apple propietarios o SDK redistribuidos sin autorización.
- Comparar con Darling, GNUstep y Cocotron **sin asumir que el código puede copiarse**: revisar licencias de cada componente y compatibilidad con la licencia elegida para LordBridge.

**Go/no-go:** no anunciar «ejecuta apps macOS» como funcionalidad general hasta que exista un conjunto de aplicaciones reproducibles y correctamente etiquetadas por nivel de soporte.

## 8. Traducción de CPU «tipo Rosetta» (P3)

**Rosetta 2** es traducción de ISA x86-64→ARM64 en el ecosistema Apple; no equivale a Wine, no implementa APIs macOS en Linux y no debe presentarse como código reutilizable de Apple.

### Estrategia

- En x86-64 LordOS ejecutar software x86-64 mediante su runtime nativo/compatibilidad API, sin traducir instrucciones innecesariamente.
- En ARM64 evaluar FEX para aplicaciones **Linux x86/x86-64** con rootfs invitado adecuado; FEX también puede combinarse con Wine para ciertos casos.
- Usar QEMU user-mode como herramienta comparativa para binarios Linux de otras arquitecturas; no asumir soporte automático para PE o Mach-O.
- Mantener un `cpu-translator` adapter independiente del motor API.
- Medir compatibilidad, señales, TLS, futex, memoria, SIMD, resolución de símbolos, JIT y uso de bibliotecas host.
- No construir JIT propio hasta demostrar necesidad clara y capacidad de mantenimiento.

### Futuro DBT propio (investigación avanzada)

Decodificador x86/x86-64 → IR → optimizaciones → backend ARM64 → cache de código → manejo de excepciones/señales → coherencia de memoria y auto-modificación de código → debugger/perf. El trabajo no termina al traducir instrucciones: también hay que traducir ABI, llamadas al sistema y coordinar el runtime correspondiente.

**Decisión por hardware:** validar FEX en la Raspberry Pi 5 real; revisar soporte y requisitos, kernel, memoria, GPU y rendimiento antes de prometer disponibilidad.

---

## 9. Seguridad y modelo de amenazas

### Riesgos a mitigar

- Ejecutables no confiables, parsers maliciosos, archivos comprimidos con path traversal, dependencias adulteradas.
- Escape de contenedores/sandbox, permisos excesivos, intercepción de clipboard o credenciales.
- Ejecución accidental de scripts instaladores con privilegios elevados.
- Suministro de motores desde repositorios no autenticados.
- Datos privados filtrados en crash logs, telemetría, rutas personales y reportes públicos.
- Exposición del IPC o de la API HTML/JS a contenido externo.
- Motores externos con ciclos de actualizaciones distintos.

### Controles obligatorios

1. **Principio de mínimo privilegio**, procesos separados por usuario, nunca ejecutar binarios invitados como root.
2. **Sandbox por perfiles**: namespaces, seccomp, Landlock, cgroups v2 y mecanismos adecuados a cada engine; documentar límites y fallbacks; Waydroid puede requerir privilegios específicos.
3. **Filesystem**: acceso explícito a carpetas del usuario; aislamiento de Home por defecto cuando sea técnicamente viable; advertir si un engine no lo admite.
4. **Red**: modo sin red por opción/perfil; permisos y puertos documentados.
5. **Autenticidad**: paquetes firmados/verificados, checksums, TLS y pinning de origen confiable cuando aplique.
6. **Ejecución**: argv parametrizado sin shell; escapes correctos; límites de recursos y timeouts.
7. **IPC**: Unix socket privado, credenciales del proceso, autorización por operación, validación de mensajes, límites de tamaño.
8. **Supply chain**: SBOM, dependencias fijadas, escaneo de vulnerabilidades, proceso de actualización y rollback.
9. **Privacidad**: logs locales, consentimiento explícito para compartir reportes, redacción automática de paths y tokens.
10. **Auditoría**: revisión de superficie del parser y adaptadores, fuzzing, pruebas de escalada de privilegios.

**Regla de producto:** «sandbox activo» significa garantías concretas y verificables, no una etiqueta comercial genérica.

---

## 10. Empaquetado, distribución y actualizaciones

- `lordbridge-core` (CLI + librería), `lordbridge-manager` (UI), `lordbridge-wine`, `lordbridge-steam`, `lordbridge-android`, `lordbridge-darwin-experimental`, `lordbridge-fex` como paquetes separados o metapaquetes.
- Repositorio APT para Debian 13/LordOS, metadata firmada y builds reproducibles cuando sea posible.
- Instalación mínima sin dependencias enormes; los plugins descargan dependencias tras consentimiento.
- Versionar Core, protocolo adapter, UI y motores por separado.
- Soportar *pinning* de motor por app, actualización con snapshot y rollback donde sea viable.
- Matriz de soporte por Debian/kernel/arquitectura/GPU.
- Revisar obligaciones de GPL/LGPL/MIT/BSD y licencias de componentes redistribuidos; APIs con procesos externos ayudan a modularidad, pero **no garantizan** ausencia de obligaciones legales.
- No incluir assets de Apple/Google/Microsoft/Steam ni trademarks que impliquen afiliación.

---

## 11. API y modelo de datos preliminares

### CLI propuesta (no implementada)

```bash
lordbridge detect ./app.exe
lordbridge doctor
lordbridge engines list
lordbridge engines info wine
lordbridge app add ./app.exe --engine wine
lordbridge app run <app-id>
lordbridge app logs <app-id> --redact
lordbridge app stop <app-id>
lordbridge app backup <app-id>
lordbridge app remove <app-id> --keep-data
```

### Metadata JSON ilustrativa

```json
{
  "schema_version": 1,
  "app_id": "example.text-editor",
  "display_name": "Example Editor",
  "source_path": "/home/user/Downloads/example.exe",
  "format": "pe",
  "guest_arch": "x86_64",
  "engine": "wine",
  "engine_version_policy": "pinned",
  "compatibility": "untested",
  "permissions": {
    "network": "ask",
    "filesystem": ["documents:read-write"]
  }
}
```

`source_path` solo es un ejemplo. Para el almacenamiento real, evitar rutas globales persistentes sin consentimiento, IDs inseguros y metadatos controlados por el archivo de entrada.

### Eventos de la API local

- `engine.available`, `engine.missing_dependency`, `engine.updated`
- `app.discovered`, `app.launching`, `app.running`, `app.stopped`, `app.crashed`
- `permission.requested`, `permission.granted`, `permission.revoked`
- `download.progress`, `install.failed`, `runtime.health_changed`

Requerimientos: versionado, idempotencia, correlación request/evento, autorización, rate limiting, backpressure y tolerancia a desconexión de UI.

---

## 12. Roadmap con entregables y gates

**Las versiones son hitos lógicos, no fechas prometidas.** Prioridad: P0 esencial, P1 cercana, P2 opcional, P3 I+D.

| Hito | Alcance | Prueba de aceptación | Gate |
|---|---|---|---|
| 0.0 RFC | ADRs, amenazas, formatos, API | revisión pública, decisiones registradas | arquitectura aprobada |
| 0.1 Detector + CLI | ELF/PE/Mach-O/APK, engines probe | corpus benigno/malicioso, fuzz sin crash conocido | formato fiable |
| 0.2 Wine | launch, prefijos, logs, Xwayland | 3 apps de prueba abiertas con registro reproducible | utilidad real |
| 0.3 UX LordOS | Manager UI, asociaciones, Dock y logs | abrir desde Files, detener desde UI | flujo end-to-end |
| 0.4 Seguridad | permisos, aislamiento, updates | pruebas negativas y revisión de amenazas | beta apta para testers |
| 0.5 Android experimental | Waydroid y contenedor opt-in | app Android sencilla, UI y permisos | hardware soportado |
| 0.6 Steam/Proton | integración Steam opcional | juego de prueba y logs sin hacks ilegítimos | pruebas GPU |
| 0.7 ARM64 | FEX/QEMU adaptadores | apps Linux x86 en ARM con benchmark | matriz de rendimiento |
| 0.8 Darwin CLI lab | inspector + loader/proveedor experimental | Mach-O CLI controlado ejecuta | no prometer GUI |
| 0.9 Beta | SDK adaptadores, recuperaciones, docs | testers externos reproducen flujos | bugs bloqueantes resueltos |
| 1.0 Core estable | API y soporte Wine/UX definidos | mantenibilidad, actualizaciones, rollback | publicación responsable |
| I+D posterior | Cocoa GUI / DBT propio | demo con tests y código abierto | investigación separada |

### Qué medir en cada versión

- Compatibilidad: tasa de instalación, lanzamiento y tareas funcionales, no solo que aparezca una ventana.
- Latencia de lanzamiento frío/caliente, RAM incremental, CPU, disco, frame pacing.
- Fallos y recuperaciones, procesos zombis, integridad de prefijos tras crash.
- Estado de Xwayland/Wayland; GPU y drivers; kernel y arquitectura.
- Seguridad: permisos efectivamente aplicados y escapes conocidos.
- Calidad de UX: pasos para ejecutar una app, errores comprensibles, remoción sin residuos.

**Importante:** no extrapolar el consumo idle actual de LordOS a una sesión con Wine, Steam, Android o emulación. Publicar resultados diferenciados.

---

## 13. Matriz inicial de pruebas

| Eje | Casos mínimos |
|---|---|
| CPU | x86-64 host; ARM64 Raspberry Pi 5 |
| Kernel | Debian 13 oficial + kernel LordOS; binder/binderfs cuando corresponda |
| Gráficos | AMD Radeon RX 580, GPU ARM64/Raspberry Pi, Nvidia opcional; Xwayland y Wayland |
| Entradas | teclado ES/EN, mouse, clipboard, IME, gamepad (posterior) |
| Pantalla | 1 y 2 monitores, DPI mixto, fullscreen, ventanas múltiples |
| Archivos | rutas Unicode, espacios, enlaces simbólicos, bundles rotos, archivos grandes |
| Privacidad | permisos de home/red, logs sin datos personales, perfiles revocados |
| Runtime | engine faltante, actualización fallida, descarga interrumpida, incompatibilidad |
| Apps | utilidades Windows libres, app Android sencilla, Mach-O de prueba propio |

**Compatibilidad pública**: publicar `app/version/runtime/version/kernel/GPU/result/date/issues` con consentimiento; marcar reportes comunitarios como no verificados hasta reproducción.

---

## 14. Estructura propuesta del repositorio

```text
lordbridge/
├── README.md
├── LICENSE
├── SECURITY.md
├── CONTRIBUTING.md
├── CODE_OF_CONDUCT.md
├── ROADMAP.md
├── docs/
│   ├── architecture.md
│   ├── threat-model.md
│   ├── decisions/ADR-001-core-in-c.md
│   ├── adapter-protocol.md
│   └── compatibility-matrix.md
├── core/
│   ├── detect/
│   ├── engines/
│   ├── lifecycle/
│   ├── policy/
│   └── ipc/
├── cli/
├── manager/                 # interfaz LordOS HTML/JavaScript
├── adapters/
│   ├── wine/
│   ├── steam/
│   ├── android/
│   ├── fex/
│   └── darwin-experimental/
├── integration/
│   ├── desktop/
│   ├── wayland/
│   ├── dock/
│   └── file-associations/
├── packaging/debian/
├── tests/
│   ├── fixtures/
│   ├── fuzz/
│   ├── integration/
│   └── security/
└── .github/
    ├── ISSUE_TEMPLATE/
    └── workflows/
```

Recomendación de repos: comenzar con monorepo hasta estabilizar el protocolo de plugins; luego separar componentes pesados si hay motivos claros.

---

## 15. Decisiones pendientes que deben cerrarse ANTES de implementar

- [ ] ¿LordBridge es un producto exclusivo de LordOS inicialmente o soportará Debian genérico desde 0.1?
- [ ] ¿Nombre definitivo y disponibilidad de marca/repositorio `LordBridge`?
- [ ] ¿Licencia del Core y UI? Revisar compatibilidad con módulos GPL/LGPL y distribución.
- [ ] ¿Proceso por usuario únicamente o necesidad demostrada de un helper privilegiado?
- [ ] ¿JSON-RPC en Unix socket, D-Bus o ambos? Definir versionado y autenticación.
- [ ] ¿Wine del sistema o runtime gestionado? ¿Soporte multiarch?
- [ ] ¿Cómo se aplica aislamiento efectivo con Wine/Waydroid, incluyendo fallbacks?
- [ ] ¿Uso de Xwayland y compatibilidad con el compositor actual de LordOS?
- [ ] ¿Sistema de permisos y UX de consentimiento que el usuario pueda auditar?
- [ ] ¿Distribución legal de imágenes Android, binarios runtime y componentes de Steam?
- [ ] ¿Qué arquitecturas/hardware entran en la matriz soportada y cuál será experimental?
- [ ] ¿Qué APIs de integración serán públicas para plugins y colaboradores?
- [ ] ¿Quién mantiene actualización, seguridad y releases de cada adaptador?
- [ ] ¿Qué datos se recolectarán en compatibilidad comunitaria y cómo se anonimizarán?
- [ ] ¿Qué condiciones activan un no-go para el módulo macOS GUI?
- [ ] ¿Cuál es la definición medible de 1.0 que NO depende de lograr compatibilidad macOS?

## 16. Plan de trabajo inmediato — primeros 30 días de ingeniería (orientativo, no promesa)

**Bloque A: diseño y repositorio**
- Publicar README, alcance, ADR-001 a ADR-004, threat model preliminar, licencia por resolver.
- Documentar flujo real del compositor LordOS: launch, ventana, foco, surfaces, Xwayland, UI bridge.
- Seleccionar formatos de tests y establecer CI Debian 13 x86-64.

**Bloque B: detector fiable**
- Implementar CLI `detect`/`doctor`, reportes JSON y corpus de muestras benignas.
- Habilitar ASan/UBSan y fuzz sobre parsing PE/Mach-O/ELF/APK.

**Bloque C: primer adaptador Wine**
- Ejecutar herramienta Windows open source con Wine en Debian 13/LordOS.
- Crear perfil independiente, logs, estado y limpieza segura.
- Validar superficie gráfica a través de Xwayland/Wayland sobre el compositor real.

**Bloque D: integración**
- Primer panel LordBridge Manager en el motor HTML/JS de LordOS.
- Abrir app desde Files, mostrar dependencias, arrancar y cerrar desde la interfaz.
- Publicar demo, resultados reproducibles y limitaciones; abrir issues para colaboradores.

---

## 17. Comunidad, posicionamiento y contribuciones

### Mensaje público responsable

> **LordBridge** is an experimental compatibility platform for LordOS. Its goal is to integrate Linux, Windows, Android and —as research progresses— macOS applications through modular runtimes, with a lightweight core and a native LordOS experience. Individual engines and applications have different compatibility levels.

### Qué puede atraer desarrolladores

- Un problema claro y desafiante: interoperabilidad entre sistemas, sin disfrazarlo de emulación universal.
- Compositor Wayland, código C, motor HTML/JS y pruebas en ARM64 como diferenciadores técnicos.
- Issue tracker con etiquetas `good first issue`, `help wanted`, `runtime:wine`, `runtime:android`, `runtime:darwin`, `area:security`, `area:wayland`.
- RFCs abiertos, ADRs claros, builds reproducibles, diagnósticos y benchmarks públicos.
- Vídeos de demos auténticos, matriz de compatibilidad y casos de fallo documentados.
- Reconocimiento explícito a Wine, Proton, Waydroid, FEX, QEMU, Darling y autores de componentes reutilizados.

### Primeros issues ideales

1. Parser seguro de cabeceras PE con tests.
2. Detector de bundles `.app` y `Info.plist` sin ejecutar código.
3. `lordbridge doctor` para Wayland/Xwayland/Wine.
4. Fixture de prueba para perfiles Wine aislados.
5. Contrato `EngineAdapter` y ejemplo mock.
6. Exportador de logs redactados.
7. Integración de `.desktop` y asociación de ventanas con Dock.
8. Pruebas de hardware ARM64 de FEX/Waydroid.

### Publicaciones sugeridas

- Reddit `r/LordOS`: RFC «Would a modular compatibility manager be useful in LordOS?» con alcance real.
- LinkedIn: arquitectura y decisiones técnicas; no anunciar compatibilidad macOS antes de demostrarla.
- GitHub: roadmap público, issues con resultados esperados y documentación para compilar.
- Sitio LordOS: sección `Experimental` separada de funcionalidades estables.

---

## 18. Riesgos, mitigaciones y criterios de corte

| Riesgo | Impacto | Mitigación / decisión |
|---|---|---|
| Scope creep: cuatro plataformas a la vez | crítico | Core + Wine MVP; Android/ARM/macOS en fases |
| Bugs del compositor por integración | alto | proceso externo, protocolo cliente, tests de regresión |
| Fallos de seguridad en archivos importados | crítico | fuzzing, parsing defensivo, mínimo privilegio |
| Licencias incompatibles | alto | auditoría antes de integrar o redistribuir |
| Falta de soporte GPU/Wayland | alto | matriz real por GPU; fallback documentado |
| ARM64 sin dependencias suficientes | medio/alto | probe previo y soporte experimental |
| Expectativas irreales de usuarios | alto | etiquetas de compatibilidad y demos verificadas |
| Dependencias pesadas afectan LordOS | alto | módulos opcionales lazy-load, métricas |
| Módulo macOS sin avances GUI | alto | proyecto I+D con no-go y sin bloquear 1.0 |
| Mantenimiento de múltiples engines | alto | adapters externos, versionado independiente, CI |

**Criterio de corte macOS:** si tras el prototipo de CLI no hay camino mantenible hacia framework GUI y colaboradores suficientes, conservar inspector/CLI experimental sin integrarlo a la oferta principal.

---

## 19. Recomendación final

Construir **LordBridge Core + detector + CLI + adaptador Wine + UI nativa LordOS** como primer producto demostrable. Validar seguridad, empaquetado y experiencia real antes de ampliar.

Luego sumar **Waydroid**, **Steam/Proton** y **FEX** como módulos, condicionados al hardware y kernel. Mantener **Darwin/Mach-O/Cocoa** como línea de investigación independiente con pruebas propias y reporting honesto.

La característica que puede atraer a la comunidad no es la afirmación «todo corre en LordOS», sino la capacidad de ofrecer una plataforma modular, técnicamente transparente y bien integrada que mejora con cada colaboración.

---

## 20. Referencias y documentación técnica (consultadas el 23-10-2026)

- LordOS: https://lordos.org — https://lordos.org/gallery/ — https://lordos.org/apps/
- WineHQ — https://www.winehq.org/about ; documentación https://www.winehq.org/
- Valve Proton — https://github.com/ValveSoftware/Proton
- Waydroid — https://docs.waydro.id/ ; https://github.com/waydroid/docs
- FEX-Emu — https://github.com/FEX-Emu/FEX
- QEMU user-mode — https://www.qemu.org/docs/master/user/
- Darling — https://github.com/darlinghq/darling ; https://docs.darlinghq.org/
- GNUstep — https://www.gnustep.org/
- Linux kernel Landlock — https://docs.kernel.org/userspace-api/landlock.html
- Linux kernel cgroup v2 — https://docs.kernel.org/admin-guide/cgroup-v2.html
- Linux kernel seccomp — https://docs.kernel.org/userspace-api/seccomp_filter.html
- Wayland protocol — https://wayland.freedesktop.org/docs/html/

> Nota: los comportamientos, requisitos de instalación, versiones y licencias de herramientas externas deben volver a verificarse antes de cada release. Este documento es una propuesta técnica, no una constatación de que todas las capacidades ya estén disponibles en LordOS.
