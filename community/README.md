# PSVitaAlive Community — fase inicial de desarrollo

> **Retomar trabajo:** [CONTINUITY.md](CONTINUITY.md) contiene el estado consolidado al 4 de diciembre de 2026 y la próxima tarea aprobada. Tiene prioridad sobre notas históricas de versiones y pasos pendientes de este README. No repetir migraciones ni habilitar escrituras públicas.

Referencia aprobada: [diseño V3 y plan técnico](../docs/COMMUNITY_SYSTEM_DESIGN_20261204.md).

## Infraestructura confirmada (2026-12-04)

- Dominio: vegettosandev.com, configurado por el mantenedor en Cloudflare.
- Worker: psvitaalive-community-api.
- Custom Domain en Production (entorno de despliegue del Worker, no producción de datos): https://api-psvitaalive.vegettosandev.com
- D1 de desarrollo: psvitaalive-community-dev; binding DB.
- /v1/health 0.0.1 devuelve online/connected, confirmado por captura del navegador del mantenedor.
- La consulta inicial a sqlite_master mostró únicamente _cf_KV (interna; no tocar).
- HTTPS validado en navegador según la prueba del mantenedor; TLS seguro en Vita sigue pendiente.
- src/worker.js versiona el Worker; la versión 0.0.1 fue desplegada manualmente, 0.0.2 pendiente de desplegar. No hay despliegue automático del Worker.

## Aplicar esquema inicial

La migración [0001_initial.sql](migrations/0001_initial.sql) crea las nueve tablas previstas e índices, sin datos iniciales ni DROP/DELETE. Ejecutar en D1 **dev**, no en una base productiva. Obtener antes un bookmark con /bookmark en la consola D1 y conservarlo localmente. Copiar el SQL del archivo y ejecutar; si la consola solo admite una sentencia a la vez, ejecutar cada sentencia completa terminada en punto y coma, en el orden del archivo. Si falla, detenerse y conservar el mensaje; no eliminar tablas. IF NOT EXISTS permite repetir una aplicación parcial de esta misma versión en la base nueva, pero no repara tablas existentes incompatibles. No tocar _cf_KV.

Después de 0001, aplicar [0002_comment_replies.sql](migrations/0002_comment_replies.sql) una sola vez. Añade una columna opcional, un índice y dos triggers; mantiene nueve tablas y conserva comentarios existentes como raíces. Si se aplica por consola, consultar primero `PRAGMA table_info(comments);`: si `parent_comment_id` ya existe, no repetir ALTER TABLE; verificar índice y triggers y completar solo lo faltante. Cada CREATE TRIGGER debe ejecutarse íntegro, incluyendo BEGIN/END y sus puntos y coma internos. No dividirlo por punto y coma. No aplicar sobre producción. Verificar con `SELECT name FROM sqlite_master WHERE type = 'trigger' AND name IN ('comments_reply_root_insert','comments_identity_immutable');` (dos filas), además de la columna.

Verificar:

```sql
SELECT name FROM sqlite_master
WHERE type = 'table' AND name IN (
 'apps','app_stats','users','sessions','comments','ratings',
 'download_events','reports','moderation_logs'
) ORDER BY name;
```

Deben aparecer nueve tablas. Verificar también:

```sql
PRAGMA foreign_key_check;
```

Sin filas significa que no se detectan violaciones referenciales. Confirmar estructura mediante PRAGMA table_info e índices si hay dudas. La consola manual no registra automáticamente la migración en el historial de Wrangler; documentar su aplicación al verificarla. Antes de adoptar wrangler d1 migrations apply, conciliar el estado existente con el historial de migraciones; 0001 es idempotente para esta base inicial. No editar 0001 después de su aplicación; futuras modificaciones mediante nuevos archivos numerados.

## Contrato y decisiones iniciales (pendientes de validación D1)

- Solo Homebrew en fase inicial; apps contiene referencias oficiales id, Title ID y revisión de catálogo, nunca metadatos editables duplicados. Marcar retiro con active=0; no borrar historial ni reutilizar IDs. Sincronización inicial validada; política de bajas pendiente.
- Timestamps Unix UTC en segundos. IDs internos opacos, generados/validados en servidor. El servidor debe establecer timestamps, roles y estado, nunca aceptar esos campos del cliente.
- Ratings: clave compuesta usuario/app y puntuación entera 1–5. Promedio y total se derivan del histograma, sin promedio si no hay votos.
- app_stats es caché de agregados: no se actualiza automáticamente por el esquema. El backend debe crear filas al registrar apps y mantener agregados transaccionalmente con D1 batch, o reconciliar desde la fuente; probar concurrencia y evitar contar duplicados. app_completed/update_completed incrementan el contador de descargas de app, update_completed también su subconjunto. Web clicks, solicitudes, game/data, instalación y handoff separados. BGDL no cuenta como descarga completa sin evidencia.
- download_events.event_id único para idempotencia; mantener el mismo ID al reintentar. No almacenar identificadores físicos, IP ni URL privadas. Retención y mecanismo de deduplicación tras expirar eventos pendientes de diseño.
- users: identidad de proveedor + subject únicos. sessions: solo hash SHA-256 de token aleatorio (hex de 64 caracteres validado por servidor), no token en claro. No se almacenan contraseñas, emails ni tokens OAuth. Autorización, revocación, vinculación de dispositivo, política de eliminación/anonimización y permisos aún no implementados. No crear administradores con SQL de demostración.
- Respuestas directas: `comments.parent_comment_id` NULL para comentario principal, ID de raíz visible de la misma app para respuesta. No anidar, no mover relaciones. Los triggers protegen las inserciones y cambios de identidad; el backend también valida app, estado y permisos, usa INSERT explícito (no REPLACE) y consultas preparadas. Lectura paginada de raíces y respuestas bajo demanda. Ver reglas de visibilidad, contadores y UI en el diseño V3, §6.2.
- comments: 500 caracteres como límite inicial; texto plano. Reporte único por usuario/comentario. Moderación mantiene auditoría; backend valida privilegios, estado y transición. Sin borrados en cascada; eliminación/retención debe diseñarse explícitamente antes de abrir cuentas reales.
- Las tablas no son una API. No habilitar escrituras públicas hasta tener validación de IDs, autorización, rate limits, protección antispam, TLS seguro, política de privacidad y pruebas. El Worker 0.0.2 se prepara para lectura pública de estadísticas; el despliegue se valida manualmente.
- Las migraciones se aplicaron manualmente y la sincronización inicial por GitHub Actions; no repetir ALTER TABLE. No hay despliegue automático, configuración Wrangler con identificadores inventados, ni secretos. El esquema es una base propuesta, no un contrato final de autenticación.
- Prueba local reproducible (SQLite con foreign_keys=ON): python3 community/tests/test_schema.py. No sustituye prueba de D1 ni de hardware.

## Estado de migraciones y sincronización (2026-12-04)

El mantenedor confirmó aplicación manual de 0001/0002 en D1 dev: 9 tablas, 11 índices propios, 2 triggers y foreign_key_check sin errores. No repetir ALTER TABLE ni aplicar migraciones Wrangler sin conciliar historial. Remote-preview #47283719461 y apply #47283894269 completaron correctamente; se verificaron 1.476 referencias y estadísticas para todas las activas. El mantenedor confirmó la comprobación SQL y creación de COMMUNITY_SYNC_ENABLED=true; queda observar la primera ejecución disparada por publicación real (no se ha comprobado por API la variable).

### Sincronización de referencias del catálogo

- [Script](scripts/sync_catalog.py) lee únicamente el catalog.json oficial de main (lista compacta v2 o alias title_id), valida no vacío, IDs y Title IDs únicos sin distinción de mayúsculas para Title ID. En revisión inicial se comprobó un snapshot con 1.476 IDs y Title IDs únicos.
- Revisión SHA-256 del mapa ordenado id → Title ID; catalog_revision registra la revisión de identidad al registrar/reactivar la fila, no la versión de la aplicación. Cambios de versión no generan escrituras innecesarias. No almacenar descripción, iconos ni enlaces en D1.
- Preflight remoto comprueba nombre exacto de BD dev, esquema y FK. Inserta referencias nuevas, reactiva la misma identidad, crea estadísticas solo si faltan. Rechaza conflictos de Title ID incluso con IDs retirados; no reemplaza ni borra filas. IDs ausentes se informan, no se desactivan automáticamente durante piloto; decidir retiro explícito antes de habilitar política de bajas. El servidor debe comprobar actividad y catálogo oficial antes de abrir escrituras públicas.
- D1 REST API con parámetros, grupos de hasta 25 identidades/75 parámetros, HTTPS, sin redirects; pasos idempotentes, no transacción global. Si falla a mitad, revisar y repetir; no borrar datos. No reintentar escrituras ambiguas automáticamente. Tras aplicar, verifica identidades, stats y FK. No modifica usuarios, votos, comentarios ni descargas.
- [Workflow](../.github/workflows/community-catalog-sync.yml) ejecuta pruebas y preview local al cambiar community/ en main, o manualmente. El evento psvitaalive_catalog_ready existente se usa solo con variable COMMUNITY_SYNC_ENABLED=true. Checkout de main actual, concurrencia serial, sin modificar el publicador existente ni confiar en SHA proporcionada por el evento. No habilitar variable hasta validar primera aplicación. Solo lectura de GitHub y ningún secreto en preview local.
- Configurar tres GitHub Actions secrets: CLOUDFLARE_ACCOUNT_ID (ID de cuenta), CLOUDFLARE_D1_DATABASE_ID (UUID de psvitaalive-community-dev) y CLOUDFLARE_API_TOKEN (token limitado a Account > D1 > Edit y cuenta específica; alcance a D1 de la cuenta, no necesariamente solo esta BD). No Global API Key ni permisos Workers/DNS; no compartir token por chat, logs, repositorio o VPK. Revocar/rotar si se expone.
- Ejecutar workflow manual mode=preview, luego remote-preview (sin escritura) y comprobar destino/recuentos, luego apply; verificar SQL en consola. Solo tras aprobación añadir Actions variable COMMUNITY_SYNC_ENABLED=true para sincronizar posteriores publicaciones. No deploy del Worker ni acceso público nuevo. Referencia: https://developers.cloudflare.com/api/resources/d1/subresources/database/methods/query/ y https://developers.cloudflare.com/d1/platform/limits/.

Consultas de verificación tras apply:

```sql
SELECT COUNT(*) AS total, SUM(active) AS active FROM apps;
SELECT COUNT(*) AS stats_rows FROM app_stats;
SELECT COUNT(*) AS missing_stats FROM apps a LEFT JOIN app_stats s ON s.app_id=a.id WHERE a.active=1 AND s.app_id IS NULL;
PRAGMA foreign_key_check;
```

Esperar missing_stats=0 y FK sin filas; comparar active con snapshot (si existen ausentes pendientes de revisión puede ser superior). No introducir datos ficticios. Pruebas: python3 community/tests/test_schema.py; python3 community/tests/test_sync_catalog.py; python3 community/scripts/sync_catalog.py. Validar ejecución en CI antes del piloto remoto. Siguiente puerta: confirmar primera sincronización y política de bajas; después endpoints públicos de lectura. No tocar cliente, web, catálogos ni releases.

### Compatibilidad con identificadores históricos

La primera CI detectó dos Title IDs con espacios existentes en el catálogo oficial: `crow-country` (`Crow Country`) y `red-space-vita` (`REDVITASS `, espacio final). Se preserva exactamente el valor fuente (incluyendo mayúsculas y espacios) y se advierte en el preview; la unicidad y conflictos se comparan con ASCII NOCASE, sin recortar ni renombrar IDs. Se rechazan valores vacíos/solo espacios, controles y Title IDs no ASCII. Auditar el catálogo original por separado si procede; el sincronizador no cambia sus datos ni presupone que estos IDs sean válidos para instalar. Prueba de regresión específica incluida.

## API de estadísticas 0.0.2 (piloto de lectura)

- GET /v1/health conserva el contrato previo; versión 0.0.2.
- GET /v1/apps/{id}/stats devuelve una referencia activa con estadísticas (id codificado como segmento URL).
- GET /v1/apps/stats?id=vitashell&id=vitaforge devuelve {apps:[...],missing_ids:[...]}; máximo 25 parámetros id, deduplicados, orden de solicitud, una consulta parametrizada. Sin listado ilimitado ni carga global.
- Campos: id, downloads_completed, web_download_clicks, download_requests, update_downloads, game_data_downloads, installations_completed, comments_count, ratings_count, average_rating (null sin votos, promedio ponderado redondeado a dos decimales), rating_histogram (índices 0..4 equivalen a 1..5 estrellas), updated_at (Unix UTC). Cero real no equivale a falta de datos. 400 inválido, 404 desconocido/no disponible, 405 método, 503 D1 indisponible, sin detalles internos. La consulta une apps activas y app_stats; no expone usuarios ni eventos individuales.
- Cache-Control público max-age=60 solo para estadísticas exitosas; cliente deberá aprovechar TTL y evitar consultas por tarjeta. No se presume caché de edge habilitada; evaluar métricas y protección de tasa antes de integración pública. CORS lectura para https://vegettosan.github.io únicamente, sin credenciales; no es autenticación ni limita clientes no navegador. No abrir otros orígenes sin revisión.
- D1 Free tiene límites diarios y Workers Free 100k peticiones/día (ver docs oficiales); cuota compartida y agotamiento provoca indisponibilidad. No activar plan de pago. El cliente debe funcionar sin comunidad.
- No se permite POST ni se ha habilitado telemetría. Pendiente siguiente fase: registro atómico e idempotente de eventos, pruebas contra abuso y cuotas, privacidad y TLS en Vita. No simular datos reales. Las referencias ausentes del catálogo siguen en revisión, no habilitar escritura hasta resolver política de retiro.
- Despliegue manual: abrir Worker existente, Edit code, reemplazar por el contenido completo de src/worker.js, Deploy, conservar binding DB y dominio. Verificar health, stats de vitashell y lote vitashell/vitaforge; si falla, revisar o restaurar versión anterior en Deployments. Sin migraciones nuevas ni cambios cliente/web.
- Prueba Node 22: node --test community/tests/test_worker.mjs. Usa D1 simulado; no reemplaza pruebas remotas. CI de sincronización ejecuta también estas pruebas antes de acceder a D1.

### Corrección 0.0.3 — parámetros de seguimiento en enlaces

El mantenedor confirmó que health 0.0.2 devuelve online/connected, pero las dos URLs de estadísticas devolvieron HTTP 400 Invalid app IDs. El código 0.0.2 rechaza cualquier query string en consulta individual y cualquier clave distinta de id en lote. Una causa probable (URL exacta del navegador no confirmada) es la adición de parámetros de seguimiento al abrir enlaces. La versión 0.0.3 ignora exclusivamente utm_source, utm_medium, utm_campaign, utm_content, utm_term y utm_id al validar las rutas de estadísticas. Conserva el límite de longitud, máximo de 25 IDs, rechazo de parámetros funcionales desconocidos, validación de IDs y consultas parametrizadas. No añade endpoints de escritura ni cambia SQL o esquema. Prueba de regresión en test_worker.mjs. Desplegar nuevamente src/worker.js completo y verificar health 0.0.3 y ambas URLs (incluida prueba con utm_source). Si sigue el 400, revisar URL exacta del navegador y código desplegado; no borrar registros ni repetir migraciones.

## Registro de descargas — fase 1: agregación atómica en SQL (2026-12-04)

El mantenedor confirmó health 0.0.3 y estadísticas individuales y agrupadas de VitaShell/VitaForge con datos iniciales correctos y missing_ids vacío. La API de lectura queda validada en navegador; no se presume TLS en Vita.

Migración [0003_download_event_aggregation.sql](migrations/0003_download_event_aggregation.sql): un trigger AFTER INSERT, sin tablas nuevas ni datos de prueba. Aplicar solo en dev, después de verificar que download_events está vacía y los seis contadores de descarga/instalación/solicitudes/clics son cero en todas las filas. Guardar bookmark previamente. Si hay actividad real, no aplicar sin reconciliación; no resetear agregados. Ejecutar el CREATE TRIGGER completo sin dividir sus puntos y coma internos. Verificar nombre en sqlite_master y foreign_key_check. No volver a aplicar 0001/0002. El trigger puede reinstalarse sin efecto si ya existe con la misma definición.

Contrato futuro de escritura: INSERT INTO download_events(event_id,app_id,event_type,source) VALUES (?,?,?,?) ON CONFLICT(event_id) DO NOTHING. No REPLACE, UPDATE ni DELETE de eventos como parte de la ingestión normal. El trigger valida app activa y stats existente y aplica incremento solo al insertar realmente. La inserción y el agregado se confirman juntos o se revierten juntos; no incrementar en JavaScript además del trigger. Si el mismo event_id llega con app/type/source distintos, API deberá comparar registro original y rechazar 409; reintento idéntico se reconoce sin incremento. Event ID por evento lógico persistente, no por intento HTTP. Retención y reconciliación no definidas todavía: no purgar eventos ni reutilizar IDs hasta tener política.

- app_completed: +1 downloads_completed.
- update_completed: +1 downloads_completed y +1 update_downloads.
- game_data_completed, installation_completed, download_requested, web_click: solo su propio contador.
- bgdl_handoff: evento sin incremento de descargas ni otros agregados.
- No modificar estrellas/comentarios desde el trigger.

Pruebas con SQLite (datos ficticios exclusivamente en memoria o archivo temporal de CI): python3 community/tests/test_download_events.py. Cubren repetición/concurrencia, separación de métricas, rechazo app inactiva/desconocida/sin stats, fuente incorrecta, colisión y rollback. No equivalen a prueba real en D1. No hay POST público, ni telemetría de cliente, ni modificación de Worker 0.0.3. Pendiente piloto controlado en D1, revisión de identidad retirada, deduplicación persistente por transferencia, TLS seguro, rate limiting, protección de cuotas, privacidad, retención y definición de confianza de eventos. No afirmar que una notificación anónima demuestra una descarga genuina. D1 Free contabiliza escrituras también de índices y agregados, y puede agotar cuota; medir rows_written antes de habilitar ingestión. Referencia: https://developers.cloudflare.com/d1/reference/faq/ y https://developers.cloudflare.com/d1/sql-api/sql-statements/.

## API 0.0.4: piloto de escritura privado y temporal

El mantenedor confirmó la migración 0003. Se prepara una prueba real de D1 sin alterar estadísticas de aplicaciones del catálogo: POST /v1/internal/download-pilot, desactivada (404) si no existe COMMUNITY_PILOT_TOKEN de 64 caracteres hexadecimales minúsculos. Solo operador; Authorization: Bearer <token>, sin query ni body, no acepta IDs ni tipos externos. Usar un secreto aleatorio independiente de los tokens Cloudflare/GitHub y no incluirlo en cliente, web, repositorio o logs. No es autenticación de usuario ni endpoint de ingestión público.

Una sola llamada D1 batch transaccional inserta una referencia sintética aleatoria y sus stats, ejecuta siete eventos únicos y dos repeticiones (incluida colisión de tipo), consulta agregados, elimina únicamente las filas de ese fixture y verifica que no queden. INSERT normal en apps protege contra colisión de referencia; no se actualizan apps existentes. Una sentencia fallida revierte toda la transacción. No repetir masivamente: usa cuota D1. Si falta trigger, la prueba devuelve 503 con fixture eliminado; no intenta repararlo. Resultados esperados: 2 descargas, 1 actualización, 1 game/data, 1 instalación, 1 solicitud, 1 clic web, 7 eventos únicos, 0 filas del fixture; BGDL no suma. Son valores sintéticos de prueba, nunca métricas reales. Referencia D1 batch: https://developers.cloudflare.com/d1/worker-api/d1-database/.

Desplegar src/worker.js completo (0.0.4), conservar DB. Añadir secret COMMUNITY_PILOT_TOKEN en Settings > Variables and Secrets temporalmente. Generar con CSPRNG local, conservar en variable de shell, no imprimir. POST con cabecera Authorization desde cliente HTTPS del operador. Tras éxito, eliminar el secret y desplegar, verificar ruta 404 y que health y stats siguen disponibles. No usar URL con token ni probar desde Vita. Si falla, detenerse, verificar trigger y logs sin secretos. Pruebas en Node 22 con adaptador SQLite real y D1 simulado; falta validación remota. Sin migración nueva. Pendientes para ingestión real: TLS seguro, cola persistente, identidad de app retirada, protección de abuso, cuotas y política de retención.

### Corrección 0.0.5 — POST vacío en PowerShell 5.1

El mantenedor recibió HTTP 400 "Pilot accepts no parameters or body" al ejecutar el POST autorizado, sin query ni datos explícitos. La validación de 0.0.4 exigía request.body === null; un cuerpo de cero bytes también puede representarse como ReadableStream no nulo. La corrección acepta null o stream efectivamente vacío, rechaza Content-Length distinto de cero y cualquier chunk no vacío sin acumular el cuerpo, limita chunks vacíos y falla cerrado ante error de lectura. Conserva autorización, prohibición de query y transacción sintética. Pruebas de regresión con cuerpo vacío no nulo y rechazo de streams con bytes. Desplegar 0.0.5 completo conservando COMMUNITY_PILOT_TOKEN y DB; repetir el mismo comando PowerShell, sin regenerar la clave. No se cambian migraciones ni estadísticas. La causa exacta del stream recibido no se ha inspeccionado en Cloudflare; la confirmación final es el piloto remoto. Retirar el secreto al terminar.

## Protección de cuota de eventos — migración 0004 (2026-12-04)

El mantenedor confirmó el piloto remoto 0.0.5 (passed; 7 eventos únicos; 2 descargas, 1 de cada métrica adicional, 0 filas temporales) y posteriormente la retirada del secreto COMMUNITY_PILOT_TOKEN. La retirada se confirma por declaración del mantenedor, no por acceso a la configuración Cloudflare. CI 47287966073 exitosa. No reutilizar el secreto.

[0004_download_event_daily_budget.sql](migrations/0004_download_event_daily_budget.sql) añade una tabla de presupuesto por fecha UTC y un trigger AFTER INSERT. Límite inicial propuesto: 2.000 eventos nuevos aceptados por día UTC, compartidos por fuentes/tipos; no equivale a 2.000 descargas de app ni a una cuota de Cloudflare. Cada evento aceptado consume una plaza, incluido BGDL y solicitudes; duplicados con ON CONFLICT DO NOTHING no consumen plazas. Al alcanzar el límite, RAISE(ABORT) revierte inserción, agregación y presupuesto dentro de la misma sentencia. Si falla otro trigger, también se revierte el presupuesto. El reloj es del servidor, no del cliente. No se reembolsan plazas al borrar eventos. El límite conserva margen para otras funciones, pero no garantiza evitar agotamiento de cuotas (índices, lecturas, intentos fallidos y otros servicios consumen recursos). Medir meta.rows_written/rows_read y tráfico antes de ajustar. No se guarda IP ni ID de hardware en la tabla. Un registro por día; no purgar el historial de eventos automáticamente.

Antes de aplicar en dev, verificar que download_events sigue vacía y no hay agregados de descargas distintos de cero (el piloto anterior limpió sus datos). Guardar /bookmark. Ejecutar primero CREATE TABLE y luego CREATE TRIGGER completo; validar 10 tablas propias, 11 índices explícitos y 4 triggers, foreign_key_check sin filas. No repetir migraciones antiguas. No cambiar el límite directamente en la consola: modificar mediante futura migración y pruebas. No sembrar eventos reales para probar. El piloto anterior, si se reactiva intencionadamente, consumiría 7 plazas de cuota aunque elimine su fixture; mantenerlo deshabilitado.

Pruebas de regresión test_download_events.py: presupuesto, duplicados al límite, reversión, día anterior, concurrencia al límite. CI ya ejecuta este archivo. No se añade ruta de escritura pública ni se modifica Worker 0.0.5. Antes de habilitar ingestión: definir política de bajas y comprobación de catálogo activo, interruptor fail-closed, validación de payload acotado, deduplicación persistente por transferencia, HTTPS verificado en Vita, rate limit de borde y manejo de 429/503 con espera y caducidad. Posible regla WAF Free por host/ruta (comprobar que hay regla disponible y que workers.dev/preview están desactivados), sin CAPTCHA para Vita. La alternativa de binding Rate Limiting requiere configuración Wrangler; sus contadores son locales y aproximados, no sustituyen el presupuesto global. La prevención de fraude no puede demostrar la autenticidad de un evento anónimo. Mantener descargas independientes. Referencias: https://developers.cloudflare.com/d1/platform/pricing/ ; https://developers.cloudflare.com/waf/rate-limiting-rules/ ; https://developers.cloudflare.com/workers/runtime-apis/bindings/rate-limit/.

## API 0.0.6 — contrato de ingestión cerrado por defecto

El mantenedor confirmó despliegue de la regla WAF de rate limiting (ruta /v1/psvitaalive/download-events, 20 peticiones/10 s por IP, Block 10 s según configuración propuesta; no se ha inspeccionado la regla ni medido su aplicación). La API mantiene cerrado el registro mientras COMMUNITY_DOWNLOAD_EVENTS_ENABLED no sea exactamente true. **No crear ni activar esa variable aún.** Solo aceptar HTTPS en api-psvitaalive.vegettosandev.com, no workers.dev ni preview; revisar también que dichos dominios siguen deshabilitados. WAF Free es por IP y aproximado, no certifica identidad ni protege contra todo ataque distribuido.

POST /v1/psvitaalive/download-events: JSON UTF-8 máximo 1024 bytes, un evento, claves exactas event_id (UUIDv4 minúsculo persistente por evento lógico), app_id (ID oficial), event_type (enumeración de 0001), source (vita salvo web_click=web). No query ni secretos compartidos. Web solo Origin https://vegettosan.github.io, CORS preflight POST Content-Type; Vita sin Origin. Origin es una defensa de navegador, no prueba de autenticidad. No IP ni ID de hardware en D1. 201 accepted, 200 duplicate, 409 conflicto de payload mismo UUID, 404 app no disponible, 400/413/415 inválido, 403 origen/fuente, 429 presupuesto con Retry-After hasta próximo UTC, 503 deshabilitado/fallo con Retry-After. Reintentos conservan el UUID; no generar otro por respuesta ambigua. No cachear mutaciones. Presupuesto 2000 debe concordar con 0004.

Una transacción D1 batch usa INSERT SELECT condicionado a existencia de ambos triggers, app activa con stats y presupuesto, ON CONFLICT DO NOTHING RETURNING event_id, SELECT del evento original y estado de cuota/esquema. Los triggers siguen siendo la autoridad de incremento y presupuesto. Duplicados se reconocen aun al límite; colisiones no modifican agregados. Si falta tabla/trigger, se falla cerrado. Las pruebas ejecutan SQL real SQLite con adaptador D1 simulado; validar posteriormente en D1 real. No ejecutar eventos sobre apps reales durante piloto.

Pendiente obligatorio antes de habilitar: política de bajas (la sincronización hoy informa ausentes pero no desactiva), verificar WAF real y presupuesto, privacidad y retención de eventos, cola persistente con backoff y caducidad, identificar finalización real del descargador y TLS verificado en Vita. Los eventos anónimos no demuestran transferencias genuinas. Considerar limitar tipos recolectados en el cliente para no gastar presupuesto en telemetría secundaria. No modificar cliente/web en este commit. Desplegar 0.0.6 manualmente; probar health y POST vacío cerrado (503 sin secret ni escritura), piloto anterior debe devolver 404 sin secret. No aplicar SQL nuevo ni activar la variable.

## Validación de WAF y siguiente puerta TLS

El mantenedor confirmó 20 respuestas HTTP 503 (ingestión cerrada) y HTTP 429 en la petición 21, con la regla desplegada. CI 47291324009 exitosa. Véase [plan de HTTPS verificado y prueba física](TLS_VITA_VALIDATION.md). Mantener el registro desactivado. No se ha cambiado el cliente ni publicado VPK.

## API 0.0.7 candidata — piloto aislado de comentarios y valoraciones
Rama feature/community-client-preview, no desplegada. Ruta POST /v1/internal/review-pilot, solo operador por HTTPS con host exacto y un secreto independiente COMMUNITY_REVIEW_PILOT_TOKEN (64 hex minúsculos). Sin secreto responde 404. No usar COMMUNITY_PILOT_TOKEN anterior. No enviar token a Vita, ni incluirlo en VPK, repositorio, logs o URL. No acepta Origin, query ni body. No se habilita ingestión pública, no hay cambios de migraciones ni de catálogo.
En un único DB.batch transaccional se crea una app sintética inactiva y dos usuarios sintéticos, un comentario raíz, una respuesta directa y un comentario oculto; se insertan dos votos y se edita uno de 2 a 4. Se derivan agregados solo del fixture, se leen raíz y respuesta con límite 10, y se eliminan exclusivamente las filas sintéticas antes de confirmar. Resultado esperado: 1 raíz, 1 respuesta, 2 comentarios visibles (incluye reply), 2 votos, promedio 4.5, histograma [0,0,0,1,1], 0 filas restantes. Esos valores no son datos públicos ni estadísticas reales. Los eventos de descarga y su presupuesto no intervienen.
CI ejecuta pruebas de autorización y SQLite real con adaptador D1 simulado, incluyendo conservación de registros existentes y rollback ante fallo. Antes de prueba remota: esperar CI, validar el VPK de navegación, conservar 0.0.6, confirmar DB de desarrollo y guardar bookmark. Desplegar manualmente worker.js completo desde rama solo tras aprobación; crear secreto temporal aleatorio desde PC y ejecutar POST vacío mediante HTTPS verificado, sin imprimir token. Tras resultado, retirar secreto, verificar 404 y lectura pública, conservar ingestión cerrada. No usar esta ruta desde Vita: TLS no autentica al servidor. No introducir nuevos endpoints públicos hasta validar y definir autenticación, cuotas y moderación.

## API 0.0.8 candidata: comentarios de solo lectura

La rama de desarrollo añade dos rutas GET anónimas, sin desplegar aún:

| Ruta | Alcance y orden |
|---|---|
| `/v1/apps/{app_id}/comments` | Raíces visibles de una app activa: fecha descendente y, en empate, ID descendente. Incluye `reply_count` visible por raíz. |
| `/v1/comments/{root_id}/replies` | Respuestas directas a una raíz visible de una app activa: fecha ascendente y, en empate, ID ascendente. No devuelve raíces ni hilos anidados. |

Ambas aceptan `limit` de 1 a 10 (10 por defecto) y `cursor`. El cursor no es un token de acceso; enviar el valor de `next_cursor` sin interpretarlo, en la misma ruta, hasta que devuelva `null`. Respuesta `{app_id|root_id, items, next_cursor}`. Cada elemento expone `id`, `author` (apodo), `body` (texto plano; no interpretar como HTML) y `created_at` (Unix UTC). Las raíces también exponen `reply_count`. No se devuelven IDs internos de usuario, datos del proveedor, sesiones ni estados de moderación. Los mensajes de cuentas no activas, el contenido oculto/borrado y las respuestas a una raíz no visible no se muestran.

Un ámbito válido sin publicaciones da 200 con lista vacía; app ausente/inactiva o raíz no disponible, 404; parámetros inválidos, 400; método distinto de GET, 405; D1 indisponible, 503. Sin caché compartida, máximo 48 KiB por página, y una consulta parametrizada por página que reutiliza el índice de 0002. El conteo y los elementos observan la misma consulta. No se modifica el contador histórico ni se toca D1 desde las pruebas: se usan fixtures en memoria con SQLite. Vita debe cargar respuestas solo al expandir, cancelar al cambiar de ficha y mantener todo en RAM; esa integración y las pruebas en hardware todavía están pendientes. No se envían sesiones por el transporte Vita no autenticado. No hay nuevas escrituras, migraciones o flags públicos.
