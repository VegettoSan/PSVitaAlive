# Archive.org — respaldos automáticos por lotes con GitHub Actions

**Estado:** automatización probada con FMVita, VitaDB Downloader y Arx Libertatis. Ampliación a **todas las aplicaciones elegibles con ítem propio**; revisión periódica cada 3 horas y ejecución adicional tras una actualización verificada. No utiliza Cloudflare, R2 ni servidores propios.

## Funcionamiento

`apps/*.json` (enlaces VPK + icono/capturas) + `scripts/archive_upload_log.csv` → `scripts/archive_backup_batch.py` → propietario del ítem y VPK oficial → `Archive.org` → comprobación de metadatos + **descarga pública completa con SHA-256** → solo entonces `apps/<id>.json` → `validate.yml` → catálogo oficial.

El motor parte **siempre del JSON individual actual**:
- **CATALOG_BACKFILL**: `apps/<id>.json` ya tiene un único botón `Download/VPK` con URL de GitHub Releases y versión actual. Si el ítem propio de Archive.org aún no es ese destino, selecciona el archivo aunque **Orbit no lo haya descubierto en su último snapshot**.
- No intenta anticipar la siguiente versión por cuenta propia: el flujo de sincronización de versiones es independiente.
- Después de verificar la descarga pública, **solo modifica el URL del botón VPK**. Mantiene `version`, `version_date`, `title_id`, tamaño publicado y los enlaces de Game Files, iconos, mirrors y autoría. Una versión nueva debe llegar primero mediante el workflow normal del catálogo.

**Nunca** edita a mano los archivos `catalog.json`, `authors.json` o `categories.json`.

## Corrección de prioridad: el catálogo manda (2026-11-23)

**Motivo:** tras preservar los 24 VPK que coincidían con releases detectados por Orbit, el selector dejó de encontrar candidatos aunque el catálogo ya tuviera enlaces `Download/VPK` oficiales sin esa coincidencia exacta. Esto confundía revisiones del monitor con pendientes de preservación.

**Regla nueva:** `apps/*.json` es la única autoridad de la versión y URL VPK actualmente publicadas. El backup puede funcionar sin snapshot de Orbit. Si el VPK ya apunta al **mismo ítem propio** en Archive.org, no se sube ni cuenta como pendiente. Si apunta a un GitHub Releases VPK del repositorio registrado, con tamaño registrado, `title_id` único e ítem propio confirmado, puede entrar al lote y solo cambiar de hosting tras verificar checksum y descarga pública completa. Los ítems de otra cuenta, las versiones ambiguas y proveedores no soportados requieren revisión; ningún fallo del respaldo bloquea las actualizaciones habituales.

**No se reinterpretan los 74 avisos anteriores como 74 VPK faltantes.** Esos avisos procedían del validador del monitor. El nuevo `run.json` informa por separado los verdaderos bloqueos del respaldo en el catálogo actual.

## Detección de ítems por multimedia del catálogo (2026-11-23)

Antes, el lote exigía que `scripts/archive_upload_log.csv` contuviera una subida histórica exitosa para *cada* aplicación. Esta condición excluía actualizaciones cuyos íconos y capturas ya estaban guardados en ítems existentes de la cuenta, pero cuyo registro histórico no aparecía en ese CSV.

Ahora se identifica el ítem candidato mediante `icon` + **todas las** `screenshots` del JSON. Las direcciones deben ser imágenes directas HTTPS de Archive.org (`.png`, `.jpg`, `.jpeg`, `.webp`) y coincidir en un único identificador. Si falta una imagen o hay distintos identificadores, se requiere revisión. Los elementos `Game Files` y `Plugin` no participan, aunque apunten a otros ítems.

**Ejemplos revisados:** `dragon-ball-z-bt3` → `dragon-ball-z-budokai-tenkaichi-3-ps-vita`; `dragon-ball-z-bt4` → `dbz-bt4-ps-vita`; `spongebob-battle-for-bikini-bottom` → `battle-for-bikini-bottom-vita`.

El planificador mantiene la prioridad por fecha de versión reciente para el trabajo nuevo, pero **no vuelve a empezar desde cero en cada ejecución**. Las aplicaciones que no alcanzan a entrar por los límites de archivos, bytes o tiempo se guardan en una cola FIFO persistente dentro de `data/archive_backup_jobs.json` y se atienden antes de los candidatos nuevos. Si una tarea vuelve a aplazarse por un fallo transitorio, se mueve al final de la cola para que los demás pendientes también reciban su turno. Cuando una aplicación ya no es elegible o queda publicada y verificada, se retira de la cola. La previsualización aplica el mismo orden que la ejecución real.

 Sus VPK principales ya estaban registrados en el catálogo con URL de GitHub Releases, aunque ninguno tenía historial exitoso en el CSV de uploads. Los tres siguen sujetos al control `metadata.uploader`, comprobación de origen, tamaño, archivo remoto existente, checkpoint previo al PUT y verificación SHA-256 pública antes de cambiar el botón del catálogo.

Un ítem identificado por medios públicos **no se considera propio hasta superar el control privado**; si se trata de un archivo gestionado por otro usuario, no se escribirá en él. No se tocan capturas, íconos ni Game Files, ni se altera la arquitectura de generación de catálogos.

## Recuperación automática segura de subidas pendientes (2026-11-23)

Cuando Archive.org acepta una transferencia pero todavía no publica su archivo o sus metadatos, el motor conserva un checkpoint en `data/archive_backup_jobs.json` antes del PUT. La subida **no se repite** mientras exista ese checkpoint. Los checkpoints de transferencia ya intentados también tienen prioridad de conciliación: se comprueban primero hasta cuatro por tanda, usando la fecha de la última revisión para rotarlos. Esa comprobación es de solo lectura y nunca repite un PUT incierto.

En ejecuciones posteriores se comprueba primero el manifiesto del ítem verificado como propio. Si el archivo sigue sin aparecer, el caso queda en `VERIFYING` y se continúa con los demás Homebrew elegibles (sin descargar de nuevo el origen). Si ya aparece, el motor vuelve a descargar el VPK oficial, compara tamaño, MD5 de los metadatos, descarga pública completa y SHA-256; solo entonces actualiza el enlace `Download/VPK` de `apps/<id>.json` y elimina su checkpoint.

Los errores de nueva subida `UPLOAD_RESULT_UNCERTAIN` detienen preventivamente la tanda en que ocurren, para evitar generar muchos PUT inciertos durante una caída del servicio. En la tanda siguiente, esos mismos checkpoints pasan a revisión de solo lectura, sin bloquear respaldos independientes. No se borra un checkpoint simplemente por antigüedad, ni se sobrescribe un VPK existente.

## Configuración y seguridad

- Credenciales en GitHub Actions Secrets: `IA_ACCESS_KEY`, `IA_SECRET_KEY`, `IA_EXPECTED_UPLOADER`; no se publican sus valores.
- Detecta el **ítem destino existente** por dos vías: (1) un identificador único en el registro histórico de subidas propias marcadas `ok`; o (2) si falta ese registro, **el ícono Y todas las capturas del JSON deben señalar exactamente el mismo ítem de Archive.org**. Una URL pública es solo una pista: ambas vías exigen `metadata.uploader` idéntico al secreto `IA_EXPECTED_UPLOADER` **antes de descargar o subir el VPK**. En caso contrario queda `PENDING_MANUAL`. Game Files y plugins nunca determinan el destino. No se crean ítems nuevos.
- Las aplicaciones elegibles se descubren automáticamente: no hace falta habilitar una por una. **La versión ni la actualización del catálogo se bloquean por el tipo de licencia o por ausencia de SPDX.** `config/archive_backup_approved_apps.json` define únicamente `default_enabled: true` y `excluded_apps` para detener una redistribución cuando corresponda.
- El sistema automático exige un VPK del repositorio oficial, tamaño comprobable, un ítem Archive.org existente inferido sin ambigüedad, y la verificación real de su propietario mediante `metadata.uploader`. **Tener ícono y capturas en Archive.org no demuestra propiedad**; solo permite encontrar el ítem candidato que se verificará antes de cualquier transferencia. Game Files de otros repositorios o ítems nunca se copian.
- **Preservación y redistribución no son lo mismo:** la ausencia de SPDX no debe bloquear la detección de actualizaciones, pero un binario publicado en GitHub tampoco implica autorización universal para rehosting. Ante restricciones de redistribución o solicitudes de retirada, añadir el `app_id` a `excluded_apps`, manteniendo la información y el enlace original del catálogo.
- Nombre remoto determinista: `<app-id> v<version>.vpk`. Rechaza cualquier colisión de nombre, incluso diferencias de mayúsculas; no borra ni sobrescribe nada.
- Para las transferencias automáticas actuales admite fuentes HTTPS de **GitHub Releases expresamente registradas en el botón `Download/VPK` del catálogo**, con repositorio de origen comprobable, tamaño registrado y verificable, redirecciones restringidas, cabecera ZIP/VPK y SHA-256. No necesita coincidencia con el último snapshot de Orbit. Si el tamaño registrado difiere del VPK descargado, el caso queda pendiente para revisar la metadata, en lugar de subir archivos ambiguos. Otros proveedores (GitLab, MediaFire, servidores propios) quedan identificados como `SOURCE_ADAPTER_PENDING` hasta implementar un adaptador seguro; no se declara que no exista la actualización.
- Se ejecuta solo en `main` del repositorio oficial; sin subidas desde PR. Usa el mismo bloqueo de concurrencia que la publicación del catálogo.

## Protección contra cortes

`data/archive_backup_jobs.json` es un **checkpoint interno**, no un catálogo de la web o Vita. Se confirma en GitHub **ANTES** de comenzar el PUT de IA-S3. Si el runner se cierra, Archive.org cae o la respuesta es incierta, una ejecución posterior **no vuelve a subir**: primero comprueba **solo** el nombre del VPK de esa versión. Si coincide tamaño y MD5 con el original y la descarga pública coincide por SHA-256, finaliza el JSON; si no está, deja `UPLOAD_RESULT_UNCERTAIN` para revisión segura.

Las consultas de metadatos no revisan todo el historial de versiones anteriores. Solo se consulta el ítem destino y el nuevo nombre.

El motor **no reintenta a ciegas** escrituras que podrían haber terminado correctamente. Ante 429/503/preflight temporal queda `WAITING_ARCHIVE` para la siguiente ejecución. Si el servicio está inestable, detiene el resto de la tanda. **Si los metadatos ya confirman el VPK pero su descarga pública aún devuelve 404, marca solo ese archivo `VERIFYING`, conserva el checkpoint y continúa con las otras aplicaciones aprobadas**; una ejecución posterior reconciliará el archivo sin repetir el PUT.

## Límites iniciales

| Variable | Por defecto | Máximo del motor |
|---|---:|---:|
| VPK por ejecución | 12 | 12 |
| Tamaño individual | 200 MiB | 200 MiB |
| Tamaño del lote | 800 MiB | 800 MiB |
| Tiempo de procesamiento | 38 minutos | 38 minutos |

La sincronización de Orbit revisa releases cada **3 horas**. La preservación también realiza un barrido independiente cada 3 horas (minuto 47 del bloque), para encontrar pendientes del catálogo existente aunque Orbit no haya publicado nada nuevo. Además, cuando `Sync Verified Homebrew Releases` publica realmente cambios en `apps/`, envía el evento `orbit_catalog_preserve_ready` y esta tanda se inicia para atender las novedades sin esperar al siguiente barrido. Una sincronización sin modificaciones no inicia una preservación adicional. Los cambios del motor, sus pruebas o el propio workflow que se envíen a `main` también disparan una ejecución: primero se ejecutan las pruebas de seguridad offline y solo si pasan comienzan las transferencias. **No se sube simultáneamente con la sincronización**: el mismo `concurrency.group` serializa las escrituras para evitar conflictos. Si una ejecución coincide con otra, los pendientes se recalculan en la siguiente tanda.

Se puede iniciar manualmente en `Actions → Archive.org owned VPK backups (BATCH) → Run workflow`. En ejecución manual, `execute=false` permite previsualizar sin subir; marcar `execute=true` para usar los Secrets y transferir.

Los VPK que exceden el límite siguen **`TOO_LARGE_PENDING`**, los identificadores que no sean de ítems propios pasan a revisión manual y los casos ambiguos nunca se suben. La disponibilidad del enlace original del catálogo se conserva durante las caídas del servicio. Para los demás casos el catálogo sigue actualizándose según su flujo habitual, aun si el respaldo sigue pendiente.

## Publicación y seguimiento

Después de confirmar que la descarga pública de Archive.org devuelve el mismo VPK, Actions valida los JSON canónicos y publica **solo los JSON individuales**. **Al completarse el lote**, el evento GitHub Actions `workflow_run` lanza el workflow oficial `validate.yml` (únicamente para la ejecución exitosa del repositorio oficial y rama `main`). Así se regenera el catálogo con **todos** los respaldos que haya publicado esa tanda y se evita saturar o cancelar validadores en la misma cola de concurrencia. Los commits hechos con `GITHUB_TOKEN` no activan por sí solos los workflows normales de tipo `push`.

La página de cada ejecución muestra una tabla de `PUBLISHED_VERIFIED`, `DEFERRED`, `WAITING_ARCHIVE`, `UPLOAD_RESULT_UNCERTAIN`, `PENDING_MANUAL`, `TOO_LARGE_PENDING`, etc. El archivo `archive-backup-batch-report` se conserva durante 14 días y su `run.json` separa el listado de candidatos de los registros de revisión por aplicación y motivo (`SOURCE_ADAPTER_PENDING`, falta de ítem propio, falta de tamaño, URL ambigua, etc.). **Ya no mezcla avisos de nuevas versiones de Orbit con respaldos pendientes.** No contiene secretos.

**No borrar ni editar manualmente un checkpoint `TRANSFER_PREPARED` sin comprobar primero el archivo objetivo en Archive.org.** Las claves IA-S3 se configuran directamente en GitHub, nunca se deben copiar a commits ni a este documento.

## Fases de activación

1. Revisar el PR y superar las pruebas offline, sin subir VPK.
2. Primera ejecución con **tres aplicaciones aprobadas**, máximo 3 VPK. Revisar el reporte de Actions, la descarga pública y los cambios exactos de JSON.
3. Solo tras comprobar esa ejecución, ampliar `enabled: true` a nuevos Homebrew con derechos y origen revisados.
4. Mantener la preservación activada por cambios reales y el barrido periódico cada 3 horas; incorporar más apps gradualmente, sin revisar todos los VPK históricos.

Documentos relacionados: [selector de lotes](ARCHIVE_BACKUP_ACTIONS_BATCH_PILOT.md), [primer piloto exitoso](ARCHIVE_UPLOAD_FIRST_VPK_PILOT.md) y [plan general](AUTOMATIC_ARCHIVE_ORG_PRESERVATION_PLAN.md).

## Primer lote y ajuste de publicación tardía

- Primera ejecución: [GitHub Actions #45225329131](https://github.com/VegettoSan/PSVitaAlive/actions/runs/45225329131). FMVita v0.6.2 alcanzó verificación de tamaño y MD5 en Archive.org, pero la descarga pública todavía no respondió; quedó `VERIFYING`, sin actualizar el catálogo, con checkpoint en `data/archive_backup_jobs.json`.
- Ajuste: cuando solo falte que Archive.org exponga la URL pública de un archivo ya subido, procesar el resto de las aplicaciones habilitadas. Mantener la detención ante cortes del servicio o un resultado de subida incierto. No eliminar el checkpoint ni hacer una segunda subida de FMVita por un 404 temporal.

## Resultado validado de las tres aplicaciones iniciales

- [Primera ejecución #45225329131](https://github.com/VegettoSan/PSVitaAlive/actions/runs/45225329131): FMVita v0.6.2 quedó inicialmente `VERIFYING` por disponibilidad pública tardía.
- [Segunda ejecución #45226443852](https://github.com/VegettoSan/PSVitaAlive/actions/runs/45226443852): FMVita `PUBLISHED_VERIFIED`, Arx Libertatis v2.0 `PUBLISHED_VERIFIED`, VitaDB Downloader v2.8 `VERIFYING`.
- [Reconciliación #45227721334](https://github.com/VegettoSan/PSVitaAlive/actions/runs/45227721334): VitaDB Downloader `PUBLISHED_VERIFIED` sin resubirlo. El archivo de checkpoints quedó con `inflight: {}`.
- Hallazgo operativo: una validación solicitada mediante `workflow_dispatch` durante el lote podía quedar cancelada por el bloqueo de concurrencia. Corregido usando `workflow_run` **después** de la finalización del lote, con pruebas de CI antes de promover la corrección.

## Ampliación a todos los candidatos elegibles (2026-11-23)

El motor ya no usa una lista positiva de tres proyectos ni comprueba `license.spdx_id`. La prueba de aceptación incluye un proyecto sin campo SPDX, varios proyectos elegibles no nombrados en la configuración y una exclusión explícita que sí se respeta. Se mantienen los bloqueos de seguridad y coherencia: origen verificable, propiedad en Archive.org, no sobrescribir ningún nombre, comprobación de tamaño/hash y checkpoint durable antes de subir. **Los límites son 12 VPK, 200 MiB por VPK, 800 MiB por tanda y 38 minutos de procesamiento.** El resto queda para la siguiente ejecución programada o activada por una nueva actualización. Los proyectos fuera del alcance actual de detección segura (por ejemplo enlaces de terceros sin ítem propio, releases sin asset VPK único o alojamientos que no sean GitHub Releases) seguirán pendientes para revisión, no se publicarán como respaldados.


## Cola FIFO persistente de trabajos aplazados (15/12/2026)

El estado `data/archive_backup_jobs.json` ahora guarda también `deferred`, una cola independiente de los checkpoints de transferencia. Cada registro conserva `app_id`, versión, URL de origen, fecha de entrada y último estado. Las tareas aplazadas por el límite de 12 VPK, el presupuesto de 800 MiB o el tiempo disponible se procesan en el siguiente barrido antes de cualquier aplicación nueva. Si un intento vuelve a fallar por una espera transitoria, la aplicación se mueve al final de la cola conservando su antigüedad original. Las tareas publicadas y verificadas, excluidas o que requieren revisión manual salen del reintento automático.

La cola se valida contra las aplicaciones elegibles actuales: no conserva tareas eliminadas, excluidas o que ya no tienen un VPK candidato válido. El preview y la ejecución real comparten el mismo selector de prioridad.

Los checkpoints de archivos cuyo PUT ya pudo haberse aceptado siguen protegidos por separado. Se concilian en modo de solo lectura, con un máximo de cuatro por ejecución y rotación basada en `last_checked_at` / `created_at`. Nunca se repite una subida incierta ni se elimina un checkpoint por antigüedad. El reporte de Actions incluye `deferred_queue_next_run` y el número de aplicaciones pendientes para la tanda siguiente.
