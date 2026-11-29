# PSVitaAlive — Investigación de descargas residentes y notificaciones nativas

**Fecha:** 2026-11-28  
**Estado:** INVESTIGACIÓN ARCHIVADA / IMPLEMENTACIÓN APLAZADA.  
**Decisión del mantenedor:** preservar la investigación para retomarla si conviene, sin introducir ahora plugins residentes ni cambios funcionales. La estabilidad de PSVitaAlive y de la consola tiene prioridad sobre la incorporación de funciones nuevas.

> Este documento no autoriza desarrollar, instalar ni distribuir un plugin. No es un plan aprobado de implementación ni una lista de incompatibilidades confirmadas. No modificar el cliente, taiHEN, catálogos, workflows, APP_VER o releases por esta investigación. Cualquier reactivación requiere nueva aprobación del mantenedor y validación por fases.

## 1. Motivación y alcance

El mantenedor observó en PSVitaHub que las descargas aparecen en las notificaciones nativas de PS Vita. Sin su plugin, la transferencia funciona mientras la tienda permanece activa, pero se interrumpe al minimizarla o cerrarla; con el plugin puede continuar fuera del cliente. Esta observación motiva estudiar la descarga verdaderamente residente, no replicar a toda costa el diseño de otra tienda.

PSVitaAlive ya funciona como tienda autónoma, con un sistema de descarga, instalación y recuperación propio. No se justifica comprometer esa estabilidad introduciendo un componente que pueda afectar al proceso de sistema SceShell, al arranque, a otros homebrew o al almacenamiento. No hay constancia en esta investigación de daños físicos causados por los plugins analizados. Los riesgos a evaluar incluyen bloqueos del shell, fallos de arranque, corrupción de archivos o instalaciones incompletas, pérdida de datos, competencia de recursos y regresiones de compatibilidad.

**Separar cuatro escenarios:** aplicación abierta con worker asíncrono; aplicación minimizada/suspendida; aplicación cerrada con consola activa; consola en suspensión profunda o apagada. El último escenario no implica que una tarea residente pueda seguir transfiriendo. La política de energía y disponibilidad Wi-Fi debe comprobarse físicamente.

## 2. Fuentes y reproducibilidad

Revisión estática de repositorios públicos el 28/11/2026. Se fijan los commits observados al cerrar esta investigación para evitar depender de ramas cambiantes:

- PSVitaHub: [eddcc4a](https://github.com/gt5juanpiquer-star/PSVitaHub/commit/eddcc4a3100e723c4663b0baf08ae9350844a0ed). El mensaje de este commit describe la retirada de hooks de exportación inseguros sobre thunks de SceDriverUser para prevenir bloqueos de instalación; es evidencia de una corrección declarada por el autor, no una reproducción independiente.
- [PSVitaHub — daemon_main.c](https://github.com/gt5juanpiquer-star/PSVitaHub/blob/eddcc4a3100e723c4663b0baf08ae9350844a0ed/src/daemon/daemon_main.c), 2.209 líneas en la revisión inicial.
- [PSVitaHub — daemon_tls_http.c](https://github.com/gt5juanpiquer-star/PSVitaHub/blob/eddcc4a3100e723c4663b0baf08ae9350844a0ed/src/daemon/daemon_tls_http.c), 528 líneas.
- [PSVitaHub — bgdl_manager.cpp](https://github.com/gt5juanpiquer-star/PSVitaHub/blob/eddcc4a3100e723c4663b0baf08ae9350844a0ed/src/system/bgdl_manager.cpp), 3.659 líneas.
- [PSVitaHub — build del daemon](https://github.com/gt5juanpiquer-star/PSVitaHub/blob/eddcc4a3100e723c4663b0baf08ae9350844a0ed/src/daemon/CMakeLists.txt).
- [VitaDB Downloader — daemon](https://github.com/Rinnegatamante/VitaDB-Downloader/blob/5027e5dab3d737e26b69f9c4865f5ce2499d9de0/daemon/main.c).
- [VitaForge — BGDL](https://github.com/josephinoo/vitaForge/blob/cad784ed95539dacace1400149966acf0c72ccbf/src/install/bgdl.rs) y [notificaciones](https://github.com/josephinoo/vitaForge/blob/cad784ed95539dacace1400149966acf0c72ccbf/src/install/notify.rs): archivos identificados; comparación detallada pendiente.
- [HomebrewUpdate](https://github.com/BMK-Studio/HomeBrewUpdate/tree/4e3eff58e1563856bb5556db360622147f6e3e98): árbol público con README, sin código de hooks disponible en esa revisión.
- Referencias para próxima auditoría: [PKGj](https://github.com/blastrock/pkgj), [Download Enabler](https://github.com/TheOfficialFloW/VitaTweaks), [Vita Shell Companion](https://github.com/Breezyslasher/vita-shell-companion), [taiHEN](https://github.com/henkaku/taiHEN), [VitaSDK headers](https://github.com/vitasdk/vita-headers).
- Contexto de colaboración: [issue #1 de PSVitaHub](https://github.com/gt5juanpiquer-star/PSVitaHub/issues/1) sobre atribución del catálogo. No condicionar esta investigación a una respuesta del autor ni confundir el asunto de créditos con la evaluación técnica.

En el metadato del repositorio PSVitaHub no se detectó una licencia general en esta revisión. No copiar código, assets o implementación de terceros sin comprobar licencias y permisos; estudiar conceptos y realizar diseño propio. Revisar también las licencias de dependencias si se reutilizan legalmente.

## 3. Arquitectura observada en PSVitaHub

La solución es híbrida: utiliza el gestor nativo de Sony (BGDL/SceDownload) y un proxy HTTP de loopback que obtiene el contenido de Internet. El proceso del cliente registra tareas; BGDL presenta las notificaciones y gestiona la transferencia; el daemon residente dentro de SceShell mantiene el proxy y puede finalizar tareas sin que la tienda esté abierta.

```text
PSVitaHub (cliente)
  -> registros de tareas y solicitud SceDownload
  -> BGDL / notificaciones LiveArea
      -> proxy HTTP local 127.0.0.1:19850
         -> servidor remoto (HTTP/HTTPS, Range)
      -> archivo descargado / registros BGDL
  -> daemon en SceShell -> entrega, extracción, instalación y estado
```

- Daemon: `psvitahub_daemon.suprx`, cargado en SceShell mediante taiHEN (sección *main); ruta documentada `ur0:tai/psvitahub_daemon.suprx`. La carga al arranque requiere reinicio según la documentación revisada.
- Directorios propios: `ux0:data/PSVitaHub/queue`, `ready`, `daemon_alive.txt`, `daemon_audit.log`, `debug.log`; staging VPK `ux0:data/psvitahub_vpk`.
- BGDL utiliza `ux0:bgdl/t/<id>/`, incluidos `d0.pdb` y `d1.pdb`. Los VPK/ZIP se presentan al gestor como archivos multimedia (foto, vídeo, audio); los PKG pueden usar una ruta nativa cuando corresponde.
- El daemon intercepta ExportFile, recupera archivos pertenecientes a su cola, actualiza registros BGDL e intenta redirigir la apertura de notificaciones al homebrew correspondiente. La extracción usa minizip/ZIP64 y la instalación VPK pasa por ScePromoterUtil. Existen además rutas PKG y una ruta de desinstalación en el watcher; no trasladar estas funciones al MVP de PSVitaAlive.
- En `BgdlManager::init` (803–875), el cliente intenta iniciar BGDL y detectar el proxy permanente. Si no está disponible, crea el proxy temporal de la aplicación con libcurl. El handshake `/ping` (711–741) comprueba una respuesta identificada por el daemon. Esto explica que las tareas que dependen del proxy temporal puedan dejar de avanzar al suspender/cerrar el cliente. No generalizar a todos los PKG directos.
- El proxy residente usa C, BearSSL 0.6/TLS 1.2 y sockets SceNet, evitando C++/libcurl/OpenSSL dentro de SceShell. Arranca el watcher, espera unos 15 s, instala hooks y abre el servidor; después inspecciona su cola aproximadamente cada 3 s, salvo tiempo de procesamiento. El listener intenta volver a enlazar el socket tras errores de accept. No equivale a garantía de funcionamiento en suspensión profunda.
- Las notificaciones son en gran medida las del propio BGDL; no es simplemente una API pública universal de notificaciones para cualquier descarga.

## 4. Presupuesto de recursos observado, no benchmark

| Asignación en PSVitaHub | Tamaño/configuración | Alcance |
|---|---:|---|
| Stack watcher principal | 32 KiB (0x8000) | `module_start`, líneas 2148–2167; comentario inicial del archivo indica 16 KiB pero el valor real de creación es 32 KiB |
| Stack listener residente | 16 KiB | líneas 2044–2053 |
| Stack por conexión | 32 KiB | líneas 1768–1776 |
| Memoria propia SceNet | 64 KiB | asignación condicional, líneas 1713–1724 |
| Buffer proxy de transferencia | 16 KiB | línea 1655 |
| Buffer de extracción | 32 KiB | DAEMON_BUF_SIZE y rutas de descompresión |
| BearSSL y buffers HTTP/TLS | Variable | contexto por conexión, BR_SSL_BUFSIZE_BIDI, prebuffer de 4 KiB, contextos temporales |
| Proxy temporal en cliente | 128 KiB stack | no es RAM residente de SceShell |
| Worker del cliente | 160 KiB stack | no es RAM residente de SceShell |

No sumar indiscriminadamente estas cifras como consumo total: no incluyen todas las asignaciones simultáneas, código, memoria de módulos, sockets, heap/fragmentación, zlib, estructuras del kernel o almacenamiento en caché. No se ha medido RSS, memoria libre, FPS, potencia ni throughput en hardware para este informe. La RAM principal de PS Vita (512 MB nominales) y VRAM (128 MB nominales) no representan el presupuesto disponible para SceShell.

La escucha local crea un hilo por conexión; no se identificó un tope explícito de workers en el bucle revisado. El backlog de listen no es un límite de workers activos. La descarga, TLS, escritura SD, múltiples conexiones, escaneo y descompresión compiten con juegos y plugins. La extracción de muchos archivos pequeños puede ser especialmente costosa.

## 5. Hallazgos y riesgos para auditar

| Hallazgo estático | Riesgo hipotético | Regla para PSVitaAlive |
|---|---|---|
| Hook de ExportFile por offset/NID de firmware y tres hooks de importación para lanzamiento (daemon_main.c 1970–2029) | Incompatibilidad de firmware, encadenamiento de hooks, fallos del shell | Evitar hooks inicialmente; si son imprescindibles, demostrar necesidad, compatibilidad exacta y fallo seguro |
| Identificación de carpeta BGDL mediante primera carpeta nueva (bgdl_manager.cpp 2074–2100) | Atribuir una descarga de otra app en una carrera | Identidad inequívoca devuelta por el sistema y correlación verificada; nunca elegir por proximidad temporal |
| Redirección por coincidencia de subcadena y fallback a nota reciente (daemon_main.c 422–463, 1882–1940) | Abrir/suprimir notificaciones ajenas | Coincidencia exacta y propiedad demostrada; si no hay identidad, no intervenir |
| NoVerifyX509 (daemon_tls_http.c 81–83, 323–367) | TLS sin autenticación suficiente del origen; modificación de software en tránsito | Validación de cadena y hostname, CA confiables, entropía del sistema; no desactivar verificación como fallback |
| Entropía derivada de tiempo, hilo, punteros y contador en TLS (347–364) | Semilla insuficientemente impredecible, contador compartido | CSPRNG del sistema, validar errores; ninguna semilla improvisada |
| Watcher escribe heartbeat y procesa tareas en mismo hilo (2064–2143); isDaemonWatcherAlive comprueba existencia/tamaño (798–801) | Archivo antiguo o heartbeat demorado por instalación; confundir disponibilidad con salud | Handshake vivo con versión, generación de arranque y caducidad; distinguir servicio, worker y progreso |
| Extracción e instalación dentro de SceShell (1271–1348) | Latencia, memoria, almacenamiento y concurrencia de Promoter | Mantener operaciones críticas dentro del instalador existente al inicio |
| Hook modifica PDB y puede indicar éxito al mover un payload antes de instalación | Confundir descarga completada con instalación correcta | Estados separados; confirmar integridad y resultado real antes de notificar instalación |
| Archivos de cola escritos por cliente y daemon; polling/logs frecuentes | Carreras, estado obsoleto, I/O excesivo, crecimiento de logs | Un único escritor por registro/generación, journal atómico, locks acotados, logs limitados |
| Puerto loopback compartido y proxy local | Colisión o acceso por otros procesos; loopback no equivale a autenticación | IPC local versionado y validado; puerto propio si realmente necesario; nunca proxy abierto |
| Watcher ejecuta varias clases de operaciones, incluso desinstalación | Mayor alcance y superficie de errores | MVP sin borrado, promoción, extracción, actualizaciones o instalación de plugins |

No se ha demostrado que estos riesgos se materialicen en consolas de usuarios. El análisis no atribuye fallos a otras tiendas ni recomienda desinstalar sus plugins. Tampoco debe difundirse como auditoría de seguridad exhaustiva.

## 6. Compatibilidad: matriz de hipótesis, no lista negra

| Proyecto/plugin | Superficie compartida o punto a investigar | Evidencia disponible / prioridad |
|---|---|---|
| PSVitaHub | SceShell, BGDL, proxy, hooks, Promoter, almacenamiento | Código revisado; alta prioridad |
| VitaDB Downloader (vdb_daemon.suprx) | SceShell, memoria, red, actualización/notificación | Daemon público; inicializa SceNet/SceHttp/SceSsl y un hilo de stack 0x40000; medir coexistencia y propiedad de módulos |
| HomebrewUpdate (BMK-Studio) | Actualizaciones, BGDL, LiveArea, instalaciones | README público, no hooks internos inspeccionables; alta prioridad de caja negra |
| VitaForge | BGDL/notificaciones; eventual daemon nuevo | Archivos BGDL y notify identificados; no afirmar que su futuro plugin esté disponible o sea incompatible |
| PKGj | Cola BGDL y archivos de tareas | Comparar IDs y handoffs; nunca borrar/cancelar tareas de terceros |
| Download Enabler | Exportación multimedia y hooks de sistema | Comparar versión, NIDs, offsets y cadena real antes de inferir conflicto |
| QuickMenuReborn | Interfaz y hooks de SceShell | Probar coexistencia |
| PSVShell / PSVShellPlus | CPU, memoria, interfaz | Probar carga normal y juegos |
| VitaGrafix | Rendimiento de juegos | Probar competencia de recursos |
| YAMT / StorageMgr | Montajes, SD2Vita, ux0/uma0 | Validar montajes y cambios durante operación |
| rePatch | Archivos de aplicaciones y rutas de datos | No modificar archivos activos |
| NoSleep / plugins de Wi-Fi | Energía, suspensión, conectividad | Probar políticas, no sobreescribir preferencias |
| NeoVitaDB / otros daemons | Posibles procesos residentes | Identificar versiones y funciones reales antes de clasificar |
| Vita Shell Companion | Posible infraestructura compartida | Estudiar madurez, licencia, aislamiento y pruebas reales; no adoptar por defecto |

Método: una consola de prueba con respaldo, configuración registrada y plugin individual, después pares y combinaciones representativas; versiones exactas, orden taiHEN, firmware y montaje. No exigir al usuario eliminar otros plugins para utilizar el cliente ordinario. No instalar ni cambiar automáticamente entradas de terceros. Sin prueba reproducible, la etiqueta es "no validado", no "incompatible".

## 7. Punto de partida real de PSVitaAlive

- [Integración de la cola (26/11)](DOWNLOAD_QUEUE_INTEGRATION_20261126.md).
- [Smart Download Queue (28/11)](SMART_DOWNLOAD_QUEUE_PENDING_20261128.md), candidato #1017, commit de código [09d497f](https://github.com/VegettoSan/PSVitaAlive/commit/09d497f1a6a28cb3eed0017a2346d9af308e7e95), APP_VER 02.19 en documentación. Compilación exitosa, validación física y ajustes pendientes al redactar este informe. No confundir build de prueba con Release.
- [Preparación BGDL](BGDL_PREPARATION_FRAME.md), [resiliencia de descargas](DOWNLOAD_RESILIENCE.md), [pausa y conectividad](DESCARGAS_PAUSA_REANUDACION_Y_CONECTIVIDAD.md), [conflictos de plugins](CATALOG_PLUGIN_CONFLICTS_20261027.md), [TLS](NETWORK_TLS.md).

Arquitectura existente: FullCatalogScreen → main.cpp → QueueCoordinator/Session → InstallController → DownloadManager/HTTP y dispatcher ZIP/VPK/BGDL; HistoryStore y RecoveryStore conservan identidades. Hay una única operación nativa dueña de token, barreras de catálogo, reserva de espacio por mount, pausas cooperativas, rotación y reintentos, recuperación de conexión y parciales, historial y checkpoints alternados. El historial PSQH3 conserva 40 registros terminales, hasta 32 KiB por snapshot. La recuperación actual exige confirmación explícita y no garantiza resume byte a byte tras muerte del proceso. No serializa URLs, zRIF, directivas de plugins ni rutas arbitrarias.

Rutas del cliente: `Client PSVitaAlive/include/installer/{download_queue,queue_coordinator,queue_recovery,queue_history}.hpp`, `source/installer/install_controller.cpp`, `source/network/{download_manager,http_client}.cpp`, `source/main.cpp`. No duplicar el coordinador, el motor de instalación, la contabilidad ni la fuente de verdad. BGDL entregado no equivale a instalación verificada. Mantener Install All y sus dependencias, el extractor probado, el sistema de recibos, límites de cola, protección OLED, idioma y comportamiento sin plugin.

Los microparones reportados en el candidato más reciente y la validación física de las mejoras de cola son prioritarios frente a cualquier nuevo servicio residente. No hay diagnóstico confirmado de esos bloqueos dentro de este informe.

## 8. Alternativas a valorar si se reactiva el estudio

| Alternativa | Ventaja | Coste/riesgo | Decisión actual |
|---|---|---|---|
| A. BGDL + proxy + hooks + instalación dentro de SceShell, similar al diseño analizado | Experiencia nativa completa | Superficie de hooks, mantenimiento por firmware, extracción/Promoter en proceso crítico | No replicar directamente |
| B. Daemon propio mínimo que solo transfiere archivos | Separación de responsabilidades, preserva instalador y cola | Servicio residente, IPC, TLS, recuperación y recursos compartidos; viabilidad por probar | Primera hipótesis a evaluar si se autoriza |
| C. Daemon compartido/interoperable | Menos servicios residentes si se coordina la comunidad | Dependencia, gobernanza, seguridad, protocolo y madurez | Investigar sin compromiso |
| D. Solo cliente actual y BGDL ya soportado | Sin nuevo riesgo residente | VPK/ZIP dependen del cliente abierto | Mantener por ahora; opción vigente |

La alternativa B no garantiza notificaciones nativas de progreso: requieren investigar mecanismos soportados/seguros independientemente del transporte. Si la única vía fiable exige hooks globales invasivos o hay regresiones, descartar esa funcionalidad y mantener el modo actual. Puede estudiarse un mecanismo nativo sin nuevo plugin antes de decidir cualquier residente.

## 9. Diseño provisional, no implementado

Nombre de trabajo: `psvitaalive_bg.suprx`. Complemento estrictamente opcional, desactivado por defecto si algún día se distribuye, no dependencia obligatoria. Sin catálogo, renderizado, imágenes, fuentes, traducciones, telemetría remota ni instalador dentro del daemon. No requiere servidores propios ni cambios en GitHub Pages.

```text
PSVitaAlive / QueueCoordinator (solicitudes y estado)
  -> selector de transporte
     -> interno: DownloadManager existente (por defecto)
     -> residente: un worker, transferencia HTTP(S) únicamente
  -> staging propio, registro persistente y reconciliación
  -> InstallController existente (cuando el cliente está activo)
```

Requisitos de diseño:
- Un solo propietario efectivo de cada payload y una sola transferencia propia activa al inicio; no permitir dos motores ni dos generaciones escribiendo simultáneamente. Handoff con confirmación de worker detenido, fsync/checkpoint donde aplique, epoch/token, versión de protocolo y reconciliación tras reinicio. Fallo del daemon no permite fallback automático hasta comprobar propiedad y estado.
- Definir límites de trabajos, campos, buffers, sockets, hilos, reintentos, escrituras y logs. Una cola lógica conservada; no añadir otra independiente que pueda desordenar Install All. Los trabajos dependientes esperan validación/instalación del anterior cuando sea necesaria.
- Protocolo mínimo con ID/Title ID, tipo permitido, versión, tamaño, destino opaco validado, estado, progreso, identidad HTTP (ETag/Last-Modified y rango) y acuse. El transporte puede necesitar URL: diseñar un descriptor mínimo y aislado con permisos/validaciones, nunca extender sin revisión el checkpoint existente ni persistir credenciales, zRIF, URLs sensibles, instrucciones de plugins o rutas arbitrarias. Protegerlo frente a manipulación local; revalidar esquema, destinos y origen. No aceptar comandos de shell ni operaciones de terceros.
- Descarga HTTPS autenticada, RNG confiable, límites de redirección/timeout, HTTP Range con Content-Range coherente, control de cambios del recurso, tamaños de 64 bits, validación de longitud e integridad disponible. Un hash solo sirve si su origen es confiable; no confundir CRC con autenticidad. Rechazar payloads incompletos y rutas fuera de staging.
- Reserva de espacio por mount y comprobación de espacio real a lo largo de la transferencia; no anticipar liberaciones ni borrar temporales de terceros. Pausa/reinicio seguros ante pérdida de montaje, energía o red. No reanudar por encima de datos físicamente verificados.
- Separar Waiting, Downloading, Paused, WaitingNetwork, WaitingSpace, Downloaded/ReadyToInstall, Installing, Installed, Failed/Cancelled. Downloaded nunca implica Installed. Una fase futura de instalación residente exige otra aprobación y demostración de que es segura; queda fuera del MVP.
- Evitar hooks sobre ExportFile/LaunchApp y PDB de terceros. Si se estudian notificaciones, usar un mecanismo con identidad exacta y comprobar que los mensajes no abren apps ajenas. Sin API segura, limitarse inicialmente al estado visible al volver a la tienda.
- Energía: permitir pausa por batería baja, opción solo cargando y no mantener despierta la consola sin consentimiento explícito. Descargar durante juegos desactivado por defecto; extracción e instalación durante juegos no permitidas en MVP. No prometer actividad con consola apagada o suspensión profunda.
- Sin privilegios innecesarios. Investigar carga bajo demanda si el sistema lo permite; en reposo bloquear/esperar eventos, no hacer busy-loop. Fallar de forma segura ante firmware no admitido o servicio ausente.
- Instalación/desinstalación del propio plugin, solo tras consentimiento, con respaldo de configuración taiHEN, comprobación de ruta/config activa y rollback probado. Eliminar exclusivamente nuestra entrada y archivos; no sobrescribir configuración completa ni tocar plugins de terceros. Documentar acceso a recuperación del arranque antes de cualquier distribución.

Presupuestos **aspiracionales, no medidos**: RAM adicional en reposo ≤256 KiB; activa ≤1 MiB incluyendo dependencias atribuibles; 1 transferencia simultánea; sin GPU. Medir fragmentación, módulos cargados y picos de TLS. Si no se cumplen, reevaluar diseño en vez de ampliar límites sin justificar. Objetivo fundamental: no degradar la estabilidad de SceShell o juegos.

Concepto de ajustes del cliente: activar descargas con tienda cerrada, notificaciones nativas si son seguras, permitir durante juegos (opt-in), pausar con batería baja y solo mientras carga. Instalación al volver a PSVitaAlive; instalación automática futura deshabilitada/no ofrecida hasta validación. Mensajes diferenciados: descargando, esperando conexión, descarga lista para instalar, error, instalado. Respetar interfaz existente, idiomas y navegación; no existe UI nueva ni se ha aprobado su implementación.

## 10. Fases de reactivación (todas pendientes, no iniciar ahora)

Rama hipotética: `research/background-download-daemon`; no se ha creado.

0. Estabilizar cliente y cola actual, cerrar regresiones y obtener autorización explícita del mantenedor.
1. Reauditar fuentes actualizadas, licencias, mecanismos nativos, NIDs, firmware y alternativas sin plugin. Comparar VitaDB, VitaForge, HomebrewUpdate, PSVitaHub, Download Enabler, PKGj y servicios compartidos; registrar evidencias.
2. Preparar consola de laboratorio con backup y recuperación comprobada; plugin mínimo sin red, hooks, notificaciones o extracción; medir arranque, memoria en reposo y suspensión. No distribuir.
3. Probar IPC, versión, heartbeat, ownership, fallo/recuperación y límites con pruebas host y hardware.
4. Transferir un único archivo de prueba libre/no instalable, comprobar integridad con app abierta/minimizada/cerrada, medir consumo y rendimiento. No usar instalación automática.
5. Probar rangos, caída WAN/Wi-Fi, reinicio, batería, mounts, tamaño desconocido, reintentos, disco lleno, cancelación y recovery. Asegurar que no hay dos escritores.
6. Evaluar notificaciones nativas de forma independiente; abandonar si requieren comprometer aislamiento o estabilidad.
7. Integrar opcionalmente con coordinador existente preservando todas sus invariantes; extracción/instalación solo en cliente. Tests host, sanitizers, build VitaSDK y pruebas físicas.
8. Validar combinaciones de plugins y dispositivos, documentar límites y rollback; revisión del mantenedor antes de considerar PR a main. Release separada únicamente con aprobación.

**Puerta de salida en cada fase:** resultado reproducible y documentado, métricas frente a línea base, ausencia de regresiones graves y autorización para continuar. No aprobar por un build exitoso. Cualquier fallo de arranque, crash de SceShell, pérdida/corrupción de datos, modificación de tareas ajenas o instalación no autorizada es motivo de detener inmediatamente y revisar/descartar la solución. No usar consolas de usuarios como laboratorio.

## 11. Matriz mínima de validación física (sin resultados todavía)

| Escenario | Evidencia esperada |
|---|---|
| Plugin ausente/desactivado | Cliente idéntico a baseline; ninguna dependencia ni cambios de taiHEN |
| Arranque con y sin SD2Vita; reposo 24h, 3.60/3.65, OLED/Slim/PSTV | Sin bloqueo de arranque, crecimiento de memoria o actividad innecesaria |
| Descargar con app abierta, minimizar, cerrar, reabrir | Un dueño, progreso correcto, integridad y reconciliación |
| Suspensión manual/automática, reanudación y apagado/reinicio | Comportamiento registrado; sin prometer transferir dormida; recuperación segura |
| Archivo libre de 4 GiB o mayor y 21 trabajos nocturnos | Contadores 64 bits, hash correcto, límites de RAM, persistencia de cola |
| HTTP 206, recurso cambia, Wi-Fi cae, WAN cae, host falla, timeout, TLS inválido | Resume validado, backoff, sin corrupción ni fallback TLS inseguro |
| Juego exigente sin/con descarga, mismo tramo y condiciones | FPS/frametimes, I/O, velocidad, RAM, batería; comparar repetidamente |
| Batería baja, desconectar cargador, carga prolongada | Respeto a política, pausa segura, no forzar configuración global |
| ux0/uma0 sin espacio, montaje desaparece, almacenamiento lento | Detención segura, reserva correcta, archivos ajenos intactos |
| Dos tiendas solicitan BGDL simultáneamente | Nunca confundir IDs, registros, archivos, iconos, cancelaciones o notificaciones |
| VitaDB, HomebrewUpdate, PSVitaHub, VitaForge, PKGj, Download Enabler y plugins de shell/almacenamiento | Combinaciones y versiones identificadas; logs de conflictos, sin regresiones |
| Crash/fallo de daemon, reinicio durante escritura, checkpoint dañado, cierre de cliente | Recuperación sin doble escritura ni falso éxito |
| Instalar, desactivar, desinstalar, rollback del plugin | Solo archivos/entrada propios; restauración y arranque verificados |
| Cliente normal: ZIP/VPK, Install All, recuperación, BGDL, historial, pausas, OLED | Sin regresiones respecto de versión estable |

Instrumentación a definir: memoria adicional/pico y tendencia por proceso, número de hilos/sockets, tiempo de arranque y de respuesta de LiveArea, CPU cuando disponible, throughput, latencia de I/O, FPS/frametimes, energía, errores de red, integridad de payload y estados. Baseline sin plugin, con plugin inactivo y activo; mismos paquetes y hardware, múltiples repeticiones. No fijar un porcentaje de degradación aceptable sin baseline y acuerdo del mantenedor.

## 12. Decisión final y punto de continuidad

**Aplazado sin fecha.** Mantener la tienda y su cola actuales, sin introducir un plugin ni riesgo adicional en producción. La función tiene valor potencial, pero aún no existe evidencia suficiente de estabilidad, compatibilidad o beneficio neto para justificarla. El coste de un fallo dentro de SceShell es mayor que el de un fallo aislado del cliente.

Cuando el mantenedor decida retomar: leer este documento, comparar los commits aquí fijados con las versiones actuales, revisar la evolución de los demás proyectos, confirmar el estado estable del cliente y comenzar únicamente por la fase 0/1. No tratar propuestas, presupuestos ni hipótesis como funcionalidades implementadas o pruebas superadas.

Esta investigación no altera la arquitectura oficial: apps/ + authors/ + categories/ → GitHub Actions → catálogos generados → web/cliente. Ningún cambio en código, catálogos, firmware, plugins, configuración taiHEN o releases forma parte de este registro.
