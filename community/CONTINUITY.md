# PSVitaAlive Community — continuidad
Fecha: 2026-12-04 (Colombia). Revisión de referencia: 2e6dcd99a09320d31ffe37ba745a94e8d7d2ed8f.
**Próxima tarea aprobada: preparar rama de diagnóstico, módulo HTTPS seguro para Vita y VPK de prueba. No implementado ni compilado todavía.**

## Documentos principales
- [Diseño visual V3 aprobado](../docs/COMMUNITY_SYSTEM_DESIGN_20261204.md): conservar geometría y navegación, cabecera 152 px e icono 88 px propuestos, métricas a derecha, comunidad fullscreen Comments/Ratings, teclado propio y respuestas directas sin anidamiento.
- [README técnico e historial](README.md): migraciones, despliegue, contratos y pruebas por versión. Sus notas antiguas no representan el estado actual.
- [Plan TLS y criterios de aceptación](TLS_VITA_VALIDATION.md): siguiente fase exacta.
- [TLS del descargador existente](../docs/NETWORK_TLS.md).

## Estado consolidado
Arquitectura oficial apps/ + authors/ + categories/ → Actions → catalog.json + authors.json + categories.json → cliente y web. No editar generados ni sustituir catálogo por D1. Infraestructura gratuita; GitHub Pages continúa alojando la web, Cloudflare Worker/D1 para funciones dinámicas, sin proxy de archivos ni servidor propio. Descargas y lectura anónimas; cuentas para publicar/votar/reportar, una valoración editable por usuario/app. Vinculación de Vita mediante código en PC/teléfono; GitHub primero como propuesta, Google/Discord después. No introducir secretos en VPK. No avanzar de fase sin validación.

## Infraestructura ya configurada
| Recurso | Estado |
|---|---|
| Dominio | vegettosandev.com, Spaceship, DNS Cloudflare |
| Worker | psvitaalive-community-api |
| Custom Domain | https://api-psvitaalive.vegettosandev.com |
| Entorno | Production del Worker, datos de desarrollo |
| D1 | psvitaalive-community-dev; binding DB |
| Worker desplegado | 0.0.6; código community/src/worker.js; despliegue manual |
| Escrituras públicas | COMMUNITY_DOWNLOAD_EVENTS_ENABLED ausente o distinto de true; **no activar** |
| Piloto | COMMUNITY_PILOT_TOKEN retirado según mantenedor; no recrear |
| WAF | ruta /v1/psvitaalive/download-events; propuesta aplicada 20 peticiones/10 s por IP, Block 10 s; bloqueo real en petición 21 |
| Actions | COMMUNITY_SYNC_ENABLED=true según mantenedor; secrets CLOUDFLARE_API_TOKEN, CLOUDFLARE_ACCOUNT_ID, CLOUDFLARE_D1_DATABASE_ID |
El token de Actions se limita a Account > D1 > Edit de cuenta seleccionada, no Global API Key. No exponer valores ni reutilizar en cliente. No se dispone de acceso directo al dashboard Cloudflare; configuración confirmada por mantenedor, no inspección directa. Revisar workers.dev/preview deshabilitados antes de apertura. No contratar servicios de pago.

## D1: migraciones completadas
- 0001_initial.sql: apps, app_stats, users, sessions, comments, ratings, download_events, reports, moderation_logs.
- 0002_comment_replies.sql: parent_comment_id, índice, dos triggers; solo respuestas a raíz visible de misma app, identidad inmutable.
- 0003_download_event_aggregation.sql: agregación atómica AFTER INSERT, duplicados no incrementan.
- 0004_download_event_daily_budget.sql: tabla de presupuesto y trigger, máximo 2000 eventos nuevos por día UTC (19:00 Colombia); no equivale a 2000 descargas ni a garantía de cuota Cloudflare.
Última verificación confirmada por mantenedor: 10 tablas propias, 11 índices explícitos, 4 triggers, PRAGMA foreign_key_check sin filas. No repetir migraciones/ALTER TABLE; no borrar datos. Antes de nuevas migraciones, /bookmark. D1 consola aplana comentarios --; pegar sentencias sin comentario inicial, triggers completos BEGIN/END. Conciliar historial manual antes de Wrangler.

[Sincronizador](scripts/sync_catalog.py): lee solo catalog.json oficial compacto v2, referencia id + title_id, conserva stats e historial, rechaza conflictos, lotes de 25. Title IDs históricos con espacios se preservan exactamente (crow-country y red-space-vita). Primera sincronización verificó 1476 referencias activas (snapshot, no recuento actual). Remote-preview [47283719461](https://github.com/VegettoSan/PSVitaAlive/actions/runs/47283719461) y apply [47283894269](https://github.com/VegettoSan/PSVitaAlive/actions/runs/47283894269) exitosos. [Workflow](../.github/workflows/community-catalog-sync.yml) recibe psvitaalive_catalog_ready; primera ejecución automática tras publicación real todavía no constatada en esta sesión. Ausentes se informan, no desactivan: política de bajas pendiente. No borrar historial ni reutilizar ID.

## API y pruebas
GET /v1/health; GET /v1/apps/{id}/stats; GET /v1/apps/stats?id=vitashell&id=vitaforge (máximo 25, deduplicados). Cero real, average_rating null sin votos; cache max-age=60 en éxito (no implica caché edge efectiva). CORS lectura https://vegettosan.github.io. 0.0.3 corrige parámetros UTM conocidos.

POST /v1/internal/download-pilot: privado, cerrado sin secreto. 0.0.4 rechazaba POST vacío PowerShell 5.1, 0.0.5 acepta stream cero bytes. Prueba real del mantenedor exitosa: status passed, synthetic_test true, 7 eventos únicos, 2 descargas, 1 actualización, 1 game/data, 1 instalación, 1 solicitud, 1 clic web, comentarios/estrellas cero, 0 filas de fixture restantes. No reactivar piloto; desde 0004 consumiría presupuesto aunque limpie fixture.

POST /v1/psvitaalive/download-events: ruta vigente desde 0.0.6 (no la ruta preliminar del diseño V3). Cerrada por defecto. JSON UTF-8 máximo 1024 bytes, event_id UUIDv4 minúsculo persistente, app_id oficial, event_type, source. Solo host HTTPS exacto; Vita sin Origin, web_click con origen web permitido. 201 accepted, 200 duplicate, 409 conflicto, 404 app no disponible, 400/413/415 inválido, 403 origen/fuente, 429 cuota, 503 desactivado/fallo; respetar Retry-After. D1 batch condicionado a triggers, app activa con stats y presupuesto. No incrementar también desde JS, no REPLACE. Mismo UUID ante respuesta ambigua. No IP ni ID hardware en D1. Origin y UUID no prueban descargas genuinas.

app_completed/update_completed incrementan total de descargas (update es subconjunto); game_data_completed, installation_completed, download_requested y web_click separados; bgdl_handoff no prueba finalización. No contar segmentos, reintentos, extracción, instalación de archivo previamente descargado, inicio ni cancelación como nueva descarga completa. Definir qué eventos enviar para ahorrar cuota.

**Validaciones reales del 4 de diciembre:**
- POST 0.0.6 cerrado desde PowerShell: {"error":"Download event collection disabled"}.
- WAF: peticiones 1–20 HTTP 503; petición 21 HTTP 429; prueba detenida. No se habilitó escritura. Resultado de una ruta/IP, no garantía contra ataques distribuidos.
- [CI 47291324009](https://github.com/VegettoSan/PSVitaAlive/actions/runs/47291324009): 13 pruebas API, 9 eventos SQL, 4 sincronización y smoke schema exitosos. SQLite con adaptador D1 simulado no sustituye prueba remota de ingestión habilitada.
No repetir pruebas ni migraciones salvo necesidad. No sembrar eventos ficticios en apps reales.

Verificación no destructiva si se necesita:
```sql
SELECT type, COUNT(*) AS total FROM sqlite_master WHERE name NOT LIKE 'sqlite_%' AND name NOT LIKE '_cf_%' GROUP BY type;
PRAGMA foreign_key_check;
SELECT COUNT(*) AS events FROM download_events;
SELECT COUNT(*) AS active FROM apps WHERE active=1;
SELECT COUNT(*) AS missing_stats FROM apps a LEFT JOIN app_stats s ON s.app_id=a.id WHERE a.active=1 AND s.app_id IS NULL;
```
Events esperado cero mientras no se abra escritura ni se reactive piloto. Si cambia, investigar, nunca resetear. Recuento de apps puede crecer.

## Próxima fase exacta
Usuario aprobó preparar rama y VPK de diagnóstico y pidió documentar continuidad. No se ha creado rama aún. Revisar HEAD de main (catálogo cambia mientras trabajamos), rama sugerida feature/community-tls-diagnostic. No publicar release ni integrar cliente funcional en main antes de validar.
1. Leer TLS_VITA_VALIDATION.md. Revisar http_client.cpp/.hpp, curl_lifecycle.cpp, proxy de curl.h, CMakeLists.txt, inicialización de red y patrón de hilos del cliente. Actual applyVitaSslDefaults desactiva VERIFYHOST/VERIFYPEER; no reutilizar para comunidad ni cambiar descargador heredado.
2. CommunityHttpClient independiente: easy handle propio, host HTTPS fijo, VERIFYHOST=2, VERIFYPEER=1, CAINFO local de solo lectura, TLS >=1.2, HTTPS exclusivo, FOLLOWLOCATION=0, NOSIGNAL, verificar resultados setopt y abortar si falla. IPv4/HTTP1.1 inicial. Compartir ciclo global curl; nunca cleanup mientras otros workers activos.
3. Bundle Mozilla/curl oficial versionado, verificar SHA-256 y licencia; empaquetar mediante CMake; ruta propuesta app0:community/ca-bundle.pem. No seleccionado aún. No pin único de hoja ni raíz descargada inseguramente.
4. Primera sonda explícita GET /v1/health fuera del render/arranque, máximo 4096 bytes, conexión 5s/total 10s iniciales, cancelable, sin auth ni eventos. Validar JSON. Logs curl/backend, código, HTTP, verify result y tiempo; sin secretos.
5. Pruebas positivas y negativas (CA incorrecta, hostname, expiración/reloj, offline, lentitud, cancelación, sin fallback inseguro), regresión de descargador. Build VitaSDK de diagnóstico; client-build.yml tiene ramas específicas, verificar disparador/PR/manual, no asumir push en cualquier rama compila. Vita3K complementario; requerir Vita física y logs. No publicar versión estable. No afirmar build hasta CI exitosa.
6. Después de aprobación física: caché de lectura acotada, política de bajas, privacidad/retención y cuotas, cola persistente por transferencia con UUID, backoff, expiración y tolerancia al cierre. Probar ingestión en D1 aislada/controlada antes de abrir. Mantener descargas funcionales sin comunidad.

## Fases posteriores
Autenticación revocable de dispositivo/web; ratings; comentarios y respuestas planas de un nivel, paginación, moderación, reportes, privacidad y backups; integración UI V3 web y Vita, traducciones y regresiones; publicación solo tras aceptación. No cargar comunidad masivamente por tarjeta ni al inicio. No bloquear render ni descargas. Dato ausente no equivale a cero. No se han implementado cuentas, votos, comentarios ni UI.

## Commits de referencia
- Diseño V3 8ade1590; esquema 7d8c9455; respuestas 8f1d9327.
- Sincronización c9f263d6 / 119b43b1; lectura 6e36128d / 4c1c05ba.
- Agregación 7638b010; piloto 2af45540 / cad4458a.
- Presupuesto 1b4bb6bd; ingestión 78920f1e; validación WAF/TLS 8d19ba4b.
- CI presupuesto 47288644370; piloto 47287966073; API 0.0.6 47291324009.

## Texto para retomar en otro chat
Lee community/CONTINUITY.md, community/TLS_VITA_VALIDATION.md y docs/COMMUNITY_SYSTEM_DESIGN_20261204.md de VegettoSan/PSVitaAlive. Continúa desde la fase de HTTPS verificado en Vita: rama de diagnóstico y VPK de prueba. Worker 0.0.6 y D1 dev migraciones 0001–0004 ya desplegados, WAF validado, ingestión cerrada. No repitas configuraciones, no actives escritura, no publiques releases. Revisa HEAD actual y actualiza este archivo tras cada hito. No se ha generado todavía VPK ni validado TLS en hardware.

Snapshot de continuidad, no sustituye revisión de estado actual. No contiene valores de secretos.


## Actualización: rama TLS iniciada (2026-12-04)

Rama [feature/community-tls-diagnostic](https://github.com/VegettoSan/PSVitaAlive/tree/feature/community-tls-diagnostic), commit inicial d22f68f240c9f2eda92e79f7d174bfd6e5186822, basada en cffa5128e84137a8d96c5e6a0ee358dc2c0e0ef2. El módulo CommunityHttpClient y el VPK separado de diagnóstico PSVACTLS1 (01.00) están implementados en esa rama, no en main. Se eligió app independiente para no sustituir PSVAS1178 ni tocar sus datos. Workflow community-tls-diagnostic.yml exclusivo de rama prepara bundle Mozilla/curl 2026-12-03, verifica checksum publicado, ejecuta prueba de parser y compila con VitaSDK 2026.08. Ver [instrucciones de diagnóstico](https://github.com/VegettoSan/PSVitaAlive/blob/feature/community-tls-diagnostic/community/TLS_DIAGNOSTIC_BRANCH.md). El digest oficial debe confirmarse en logs de build; no se fijó literalmente todavía. X prueba GET health verificado; triángulo prueba CA ausente, círculo cancelar/salir. Log ux0:data/psva_tls_diag/result.log. Estado: código subido; falta confirmar CI, obtener VPK y prueba física; pruebas hostname/expiración y regresiones en cliente real pendientes. No activar ingestión ni publicar release. Retomar consultando primero HEAD de esta rama y sus workflows, no crear otra rama ni repetir configuración. Esta actualización sustituye las notas previas de rama aún no creada.

### Corrección de build TLS y ruta de logs (2026-12-04)
El mantenedor decidió conservar el archivo independiente `ux0:data/psva_tls_diag/result.log`. Primer CI 47295369360 falló al enlazar (SceAppMgr_stub y dependencias estáticas zstd/z de curl); fuentes y checksum pasaron. Corrección en rama de diagnóstico `708191fbd123536d893ef3d05d76186706b86c71`; nuevo CI [47334371783](https://github.com/VegettoSan/PSVitaAlive/actions/runs/47334371783). No cambiar main funcional ni mover logs. Verificar nuevo build/artifact y probar en hardware antes de integrar.

La CI 47334371783 corrigió el enlace y generó SELF, pero falló al empaquetar debido a expansión de rutas con espacios en vita_create_vpk. Corrección `ce4e872839e057950e87137637db374b26f15c43`: empaquetado explícito con recursos relativos y VERBATIM, nuevo CI [47334517010](https://github.com/VegettoSan/PSVitaAlive/actions/runs/47334517010). Usar esta revisión o la posterior validada, no los builds fallidos. Ruta de logs original sin cambios.

## Prueba física TLS 01.00 y corrección 01.01 (2026-12-04)
Build 47334517010 exitoso, artifact 15841266934. Log físico: load/init/ctl=0, libcurl 8.17.0/OpenSSL 1.1.1t; normal curl=77 HTTP=0 verify=1 2897 ms, missing-ca curl=77 HTTP=0 verify=1 74 ms. HTTPS aún no validado. Error de carga de CA; hipótesis de acceso app0: mediante OpenSSL, no causa demostrada. Corrección en rama de diagnóstico 31ecdb12c571db5a799b89c0da5a0d4979b8df55: sceIo lectura nativa acotada a 512 KiB, SHA256 fijado al digest oficial previamente verificado, CAINFO_BLOB en memoria sin copia, CAINFO/CAPATH null, peer/host estrictos, no fallback. VPK 01.01 mismo PSVACTLS1, log original, triángulo ahora prueba PEM inválido con bundle real previamente verificado. Registrar ca_bytes/ca_sha256_ok. Verificar CI y prueba física X + triángulo, luego offline. No abrir ingestión ni integrar cliente todavía. Ver TLS_DIAGNOSTIC_BRANCH.md de rama.

## 01.02: comparación sin verificación solicitada (2026-12-04)
El mantenedor observó que PS Vita Hub (Juanpimou, commit 6107ccecc1cfb95815d78eb605e3f597d9c1ead0, src/net/reviews_manager.cpp) desactiva peer/host para reseñas y pidió probar el mismo enfoque. Se añadió control de compatibilidad en VPK independiente, commit a389d1d8db6075bdd32a7643e6af920cd4a97747 de feature/community-tls-diagnostic. Cuadrado ejecuta solo GET público fijo /v1/health sin CA/hostname, sin credenciales, cookies, escrituras ni redirects, sin fallback automático. X sigue verificando CA mediante blob y triángulo prueba PEM inválido. Log mode=unverified-public-health significa conectividad, no autenticación de servidor. 01.01 CI 47343172513 exitosa, aún sin prueba física. No se ha cambiado CommunityHttpClient estricto ni cliente main ni Worker. No enviar sesiones o tokens sin TLS verificado; no abrir ingestión. Verificar CI 01.02 y comparar los tres modos en Vita antes de decidir política definitiva para lectura pública. Mantener ruta de log original.

## Decisión vigente: compatibilidad Vita sin certificados CA (2026-12-04)
El mantenedor reiteró que no desea gestionar certificados CA ni verificar certificados/hostname en el cliente Vita, incluso para la comunidad, por compatibilidad y porque solo prevé perfiles con apodo/nombre, sin información financiera. Esta decisión sustituye los objetivos anteriores de diagnóstico estricto para la fase actual; no modifica HTTPS del navegador, Cloudflare ni descargador. 01.02 CI 47344069213 exitosa pero no probada físicamente. Se simplificó el VPK independiente a 01.03 en feature/community-tls-diagnostic, commit 13e59fa4118260f3156d61f16e3a0fcfb452864a: solo X prueba GET público fijo /v1/health con peer=0, host=0; círculo cancela/sale. Sin bundle CA, checksum de CA, ni modos de certificados; HTTPS exclusivo, sin redirects, sin fallback HTTP, límite respuesta 4096 y timeouts conservados. No cookies, tokens ni POST. PASS solo indica conectividad; no certifica identidad del servidor. Log ux0:data/psva_tls_diag/result.log, modo unverified-public-health. Pendiente CI y prueba física, después integrar lectura pública por fases. Riesgo explícito: aun sin información bancaria, un intermediario podría alterar comentarios/votos y capturar una sesión o suplantar al usuario. Autenticación aún no implementada; antes de cuentas resolver si las acciones autenticadas se limitan a web o si se adopta autenticación de servidor sin bundle (por ejemplo pin de clave pública con rotación). No transmitir credenciales reutilizables por canal no autenticado sin resolverlo; no abrir ingestión todavía. No modificar cliente funcional de main ni releases. Código estricto recuperable en historial 31ecdb12/a389d1d8; no repetir pruebas CA por defecto. Consultar HEAD de rama y workflow de 01.03 para VPK y pruebas.

## Validación física 01.03: conectividad confirmada (2026-12-04)

CI [47344564381](https://github.com/VegettoSan/PSVitaAlive/actions/runs/47344564381) exitosa en commit 13e59fa4118260f3156d61f16e3a0fcfb452864a; artifact 15845098555, VPK 01.03. El mantenedor instaló y entregó result.log de Vita física:

```text
diagnostic=01.03 network load=0 init=0 ctl=0
mode=unverified-public-health pass=1 curl=0 HTTP=200 verify=off verify_result=20 ms=743 backend=8.17.0 / OpenSSL/1.1.1t detail=Connectivity only; server NOT verified
```

Resultado: GET público /v1/health compatible con Vita y respuesta aceptada por el parser, 743 ms para esta prueba individual. Error 77 anterior ya no impide conectar con configuración sin verificación. verify_result=20 no equivale a certificado válido: identidad del servidor no autenticada. No se ha probado modo offline/cancelación en este log, ni transferencia autenticada ni escritura. No afirmar seguridad TLS. Siguiente fase propuesta: validar lectura de estadísticas individuales y agrupadas, manejo de errores/offline y caché acotada en rama de desarrollo, sin cuentas ni escrituras ni cambios funcionales en main. Mantener COMMUNITY_DOWNLOAD_EVENTS_ENABLED cerrado y resolver política de bajas, protección de cuotas y autenticación antes de habilitar funciones correspondientes. No repetir diagnóstico CA por defecto. Actualizar documento tras cada validación. La decisión de compatibilidad sin CA continúa vigente.

## Fase de cliente V3: primera vista previa (2026-12-04)
El mantenedor solicitó pasar al cliente real, integrar diseño V3 y comenzar pruebas de recepción/envío, evitando caché comunitaria en disco. Rama [feature/community-client-preview](https://github.com/VegettoSan/PSVitaAlive/tree/feature/community-client-preview) basada en fa2f6434ac7ca382e2450a91e62ae8f731033dce, **no** fusionar ni publicar release antes de validar. Commits 6767b665 (transporte/parseo), 91fe4494 (cabecera y comunidad), aa0ac167 (build y traducción en/es), 74a187ef (tests de geometría/parseo), 5ddb1f216f5ea4abb53d65f655fddca35b4e3363 (guard de estado V3). CI inicial 47356963305 / 47357147726 detectó expectativas de geometría antigua; se actualizó prueba preservando invariantes de estado Game Files/cola/actualización. CI vigente [47357371160](https://github.com/VegettoSan/PSVitaAlive/actions/runs/47357371160); verificar resultado antes de distribuir.
- Cabecera 152px, 240/720, icono 88, acción contextual izquierda, métricas derecha. Homebrew solamente para datos comunitarios; pantalla completa Comments/Ratings, histograma real, teclado existente y borrador local, selector de valoración local. En/es inicial, otros idiomas a validar. Navegación: ficha enfocada y scroll arriba -> Up para métricas, izquierda/derecha elige pestaña, X abre; tocar tarjetas también. Círculo cierra. No cambiar shortcuts globales. Render físico y otros catálogos pendientes.
- Una sola instantánea de estadísticas en RAM para la app seleccionada; sin caché comunitaria en disco, GET individual real, límite de respuesta 4096 bytes, debounce 650ms, timeouts 5/10s, cancelación al cambiar selección/cola, sin retry automático. Datos faltantes muestran guion, no 0 ficticio. Borrador se descarta al salir. Política propuesta para fase de comentarios: máximo 10 por página, respuestas bajo demanda, descartar listas al cerrar; no está implementada aún.
- POST de prueba fijo {"test":true} contra ruta GET-only stats, se espera 405, no mutación D1, no transmite borrador/identidad. **No es un envío exitoso de comentario**; endpoint de comentarios, replies, auth, pruebas de publicación exitosa y registro de descargas quedan pendientes. Backend 0.0.6 sin cambios, ingestión cerrada. No enviar tokens por canal no autenticado.
- VPK de tienda con Title ID PSVAS1178 y versión actual (no diagnóstico separado); sustituye instalación estable si se instala. Conservar VPK estable/copia de datos. Próximas pruebas: ficha de VitaShell, DooM Vita, navegación, táctil, teclado, GET real y POST 405, offline y descargas/cola; enviar session.log (entradas [Community]). Revisar visual/uso de memoria y no afirmar validación física antes de resultados. Documentación detallada en community/CLIENT_PREVIEW.md de la rama.

## Primera prueba física del cliente V3 (2026-12-04)
CI 47357371160 finalizó correctamente, commit 5ddb1f216f5ea4abb53d65f655fddca35b4e3363 de feature/community-client-preview; artifact 15851704184. El mantenedor instaló el cliente completo y mostró fotografía de la pantalla Comunidad de VitaShell: contadores Descargas=0 y Comentarios=0, pestañas visibles, foco sobre Enviar POST de prueba y estado literal "POST test: 405 expected (no write)". Confirma renderizado de pantalla de comentarios y recepción GET de estadísticas, así como respuesta HTTP 405 esperada al POST fijo. No confirma escritura D1, publicación, histograma, teclado, liberación de memoria, comportamiento offline ni regresiones de cola. No se recibió session.log todavía. Observación visual: Back y estado de POST todavía en inglés con idioma español; localizar en próxima iteración. Siguiente fase propuesta: endpoint de ensayo aislado para envío y lectura real, sin contaminar estadísticas públicas, después paginación de comentarios (10 por página), respuestas bajo demanda y liberación al cerrar. Mantener ingestión pública desactivada, sin sesiones reutilizables por canal no autenticado, sin merge/release. Solicitar log y foto de ficha y valoraciones para completar validación visual.

### Fotografías adicionales de V3 en hardware
El mantenedor aportó tres fotografías adicionales: ficha VitaShell instalado, estado y versión local visibles, acción Desinstalar; ficha Galaxy on Fire no instalado con Pedir datos; pantalla completa Valoraciones de Galaxy on Fire con histograma de cinco niveles en cero, promedio sin votos y estado Live statistics. Las fotos verifican distribución y presencia de controles en esos dos casos, no su ejecución ni la ausencia de regresiones. Sugerencias visuales pendientes de aprobación/implementación: iconos de descarga y estrella, etiqueta compacta de votos, estrellas interactivas en lugar de números 1–5, localizar Back y estados de red/POST, indicar acceso por mando en footer. No se han cambiado fuentes, API ni rama en esta revisión. Aún falta session.log y pruebas de teclado, navegación, offline/cancelación, RAM y cola. Próximo hito: ensayo de escritura y lectura aislado en D1, sin alterar datos públicos; después comentarios paginados bajo demanda y valoraciones.

## V3 segunda iteración visual y revisión session.log (2026-12-04)
Mantenedor aprobó reutilizar assets físicos, nuevos pictogramas y mostrar icono de app en ventanas comunitarias. Rama feature/community-client-preview commit 08095312dd1e7ce00420d7f94c1a4a1f9dba84cf, CI [47364082671](https://github.com/VegettoSan/PSVitaAlive/actions/runs/47364082671), pendiente validar. Se mantienen atlas UI 512² e Icons/Controls 256², siete pictogramas nuevos en celdas libres Controls (estrella llena/contorno, comentario, reply, send, edit, chevron); se generan por build_skin_assets.py, coordenadas checked-in, prepare_skin.py verifica y empaqueta. No aumenta tamaño de texturas ni se crea caché comunitaria. Comunidad muestra icono 60x60 de app compartido con ImageCache, placeholder package, deja de solicitar screenshots detrás de ventana. Header tarjetas con iconos, estrellas interactivas, footer con controles reales, X foco, O atrás, □ POST de prueba, △ refrescar; en ficha Homebrew scroll 0 indica ↑ Comunidad. Arrastre no activa tap. Localización 25 claves en los ocho idiomas existentes. Reply es asset preparado, no funcionalidad implementada. Otros modales no comunitarios se conservan. Revisar fotos/legibilidad física, especialmente fuentes grandes y traducciones largas.
Log físico session.log (134 líneas): vitashell GET curl=0 HTTP=200 parsed=1; gofvita GET curl=0 HTTP=200 parsed=1; gofvita POST curl=0 HTTP=405 dos veces, entre ellas curl=35 HTTP=0; último éxito. Fallo TLS puntual de conexión, causa no demostrada, sin cambio de política SSL ni retry automático; se localiza mensaje y corrige log: expected405 para POST, parsed para GET actual, no snapshot anterior. Cancelación curl42 de screenshot Archive.org no es fallo API; coincide con pausa de ImageCache. No hay cierre inesperado registrado; no se demuestran métricas RAM ni pruebas de cola/descargas. El POST sigue siendo prueba 405 sin escritura; no activar ingestión, no integrar main funcional ni publicar release. Siguiente: verificar workflow, descargar VPK del artifact, probar iconos, botones, estrellas, controles, teclado, offline, luego ensayo real aislado D1. Ver community/CLIENT_PREVIEW.md de rama.


## Comunidad V3: navegación y piloto de escritura aislado (2026-12-04)

El mantenedor confirmó visualmente el nuevo diseño de Galaxy on Fire y pidió L/R entre pestañas y navegación vertical entre comentarios y valoraciones en la ficha. Commit `107cbf2604d754e64def61646a5bc3c21ca81bdd`: L comentarios, R valoraciones; preserva borrador y estrellas; en ficha arriba/abajo cambia el foco entre elementos apilados, con pulsaciones nuevas y sin saltos por repetición. Actualizados ocho idiomas y sprites existentes. [CI cliente 47368373954](https://github.com/VegettoSan/PSVitaAlive/actions/runs/47368373954): pruebas previas, incluidos assets/localización y parser de estadísticas, exitosas; compilación VitaSDK en curso al documentar. Pendiente validar físicamente.

Commit `63ff61cf57a3823bd13434825b0b8708cd6908b8`: candidato Worker 0.0.7 con piloto privado POST /v1/internal/review-pilot, cerrado por defecto y autorizado únicamente mediante secreto temporal independiente desde PC con HTTPS verificado. Transacción sintética: app inactiva, dos usuarios, comentario, respuesta, comentario oculto, dos votos y edición de uno, lectura de agregados y limpieza. Resultado esperado: 2 comentarios visibles, 2 votos, media 4.5, histograma [0,0,0,1,1], 0 filas de prueba restantes. [CI piloto 47368627509](https://github.com/VegettoSan/PSVitaAlive/actions/runs/47368627509) exitosa (Node y Python); no prueba D1 remota todavía. Worker desplegado sigue en 0.0.6; no se habilitó ingestión, no se modificó main ni releases ni datos públicos. Siguiente paso: validar VPK, luego desplegar piloto bajo control del mantenedor y probar desde PC según README; no enviar secretos a Vita. No avanzar a escrituras públicas antes de resolver autenticación e identidad del servidor.

## Preflight del piloto remoto (2026-12-04)

Desde el ordenador en la nube, `/v1/health` respondió HTTP 200, versión 0.0.6, `online` y `connected`, con HTTPS verificado. Candidato exacto `63ff61cf57a3823bd13434825b0b8708cd6908b8`: 15 pruebas Node, 13 Python y verificación de esquema locales exitosas; [CI del piloto 47368627509](https://github.com/VegettoSan/PSVitaAlive/actions/runs/47368627509) y [CI cliente 47368373954](https://github.com/VegettoSan/PSVitaAlive/actions/runs/47368373954) en verde. Aún falta validar L/R y navegación vertical en Vita física.

En el panel se confirmó el Worker `psvitaalive-community-api`, la base `psvitaalive-community-dev` vinculada y el despliegue activo `1a42e3e4` al 100 %. Se obtuvo un marcador Time Travel privado; generar otro inmediatamente antes del despliegue si se retoma más tarde. No se restauró ni cambió la base. El acceso de terminal quedó pendiente de autorización limitada a Workers y D1; no se desplegó 0.0.7, no se creó el secreto y no se ejecutó el POST. Mantener ingestión pública desactivada, no repetir migraciones y no avanzar de fase hasta verificar el ensayo y la retirada del secreto.
