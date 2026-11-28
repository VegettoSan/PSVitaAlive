# PSVitaAlive + Orbit — continuidad técnica de la automatización (2026-11-28)

**Estado:** implementado en main en ambos repositorios. Registro, notificación y preservación comprobados con siete altas; el nuevo encadenamiento descubrimiento → enriquecimiento → importación también se comprobó en un ciclo sin altas.
**Corte de evidencia:** 28 de noviembre de 2026, 17:12:38 UTC (12:12:38 Colombia), con el lote #229 todavía activo en la última consulta. Las cifras son una fotografía histórica, no métricas en vivo. **Comprobación posterior (17:14 UTC):** #229 y #3839 finalizaron correctamente; #3839 verificó y publicó los catálogos generados, commit [f2be6ff](https://github.com/VegettoSan/PSVitaAlive/commit/f2be6ff4ba6714d4dc3cdf35453425efb4d1f00b). El log de #229 confirmó explícitamente el VPK verificado y PUBLISHED_VERIFIED de Descent.
**Alcance:** infraestructura; no se modifica el cliente ni su esquema público. Complementa y actualiza el [informe del 27/11](AUTOMATIC_CATALOG_PUBLICATION_20261127.md). En caso de discrepancia sobre concurrencia Discord, filtro textual de contenido o transporte entre repositorios, prevalece esta revisión y el código vigente.

## 1. Arquitectura y garantías

Dos repositorios públicos: [Orbit](https://github.com/VegettoSan/PsVita-Homebrews-New-Releases) descubre y prepara evidencia; [PSVitaAlive](https://github.com/VegettoSan/PSVitaAlive) decide y publica. No se introduce servidor propio. GitHub Actions y Pages gestionan el flujo; Archive.org es el destino externo existente de preservación, Discord el canal de anuncios.

```mermaid
flowchart TD
    D[Orbit: descubrimiento] --> E[Enriquecimiento / cola persistente]
    E --> S[Checkpoint inmutable y dispatch]
    S --> I[PSVitaAlive: selección y validación independiente]
    I --> C[apps/ + authors/ + categories/]
    C --> G[validate.yml: generación oficial]
    G --> P[catalog.json + authors.json + categories.json]
    P --> U[Cliente PS Vita + web]
    G --> N[Discord: estado y anuncios]
    G --> A[Preservación Archive.org: checkpoints]
    A --> V[Verificación pública]
    V --> C
    G --> M[Orbit: monitor de releases]
    M --> R[Sincronización de versiones elegibles]
    R --> C
```

Solo las fuentes canónicas se editan por los procesos autorizados; nunca editar manualmente los catálogos generados. El consumidor usa V2 compacto con conversión por `scripts/catalog_schema_v2.py`. Un candidato externo no tiene autoridad para sobrescribir una ficha, cambiar el Title ID o declarar Verified. El registro inicial permite Archive (reciente) o Legacy (al menos 365 días), no Verified automático. La sincronización de versiones de apps existentes tiene su propia política (Verified/Legacy; Archive excluido); ver [actualizaciones](AUTOMATIC_RELEASE_CATALOG_SYNC.md). Preservación y notificación son posteriores a publicar; el enlace oficial sigue disponible si la copia aún no se verifica.

## 2. Componentes y eventos

| Ubicación | Responsabilidad |
| --- | --- |
| Orbit `discover_homebrew.py`, `discover_homebrew.yml` | Descubrimiento incremental, máximo 150 repositorios y 520 peticiones por ronda; cron UTC 13 1-23/3 * * * |
| Orbit `discovery_enrichment.py`, `discovery_requirements.py`, `discovery_enrichment_queue.py`, `preview_discovery_enrichment.py` | Clasificación por propósito, requisitos, evidencia de identidad/VPK y cola persistente |
| Orbit `data/discovery/state.json`, `candidates.json`, `enrichment_state.json` | Estado de búsqueda, inventario y evidencia; no son catálogos públicos oficiales |
| Orbit `discovery-enrichment-queue.yml` | Dos rondas de hasta diez candidatos, presupuesto compartido de 600 peticiones, cron UTC 37 2-23/3 * * *; también tras descubrimiento exitoso |
| PSVitaAlive [importador](../scripts/import_orbit_discoveries.py), [selección](../scripts/orbit_auto_selection.py) | Selección, prueba fresca, verificación independiente del VPK y escritura de fuentes canónicas |
| [Política](../config/orbit_publication_approved.json), `data/orbit_import_cursor.json`, `data/orbit_imports/<id>.json` | Límites de cinco altas / veinte comprobaciones, feedback, recibos de identidad y SHA-256 |
| [validate.yml](../.github/workflows/validate.yml) | Importar, validar, generar y confirmar cambios; después emitir eventos |
| [discord-notifications.yml](../.github/workflows/discord-notifications.yml), [notificador](../scripts/discord_notifications.py) | Comparar Title ID y versión con estado persistente; emitir anuncios |
| [archive-backup-batch.yml](../.github/workflows/archive-backup-batch.yml) | Preservar VPK y medios en ítems propios; restaurar checkpoints y verificar antes de publicar enlaces |
| [sync_homebrew_releases.yml](../.github/workflows/sync_homebrew_releases.yml) | Actualizar versiones que cumplan la política, sin sustituir fuentes válidas por una misma versión |

Eventos: `orbit_enrichment_ready` (Orbit → PSVitaAlive), `psvitaalive_catalog_ready` (Discord), `orbit_catalog_preserve_ready` (preservación de altas), `psvitaalive_catalog_published` (PSVitaAlive → monitor Orbit), `release_monitor_synced` (monitor → sincronizador). Los eventos explícitos evitan depender de un push de bot que no necesariamente inicia otro workflow. Los cron existentes son respaldo. El descubrimiento y enriquecimiento comparten el grupo `psvita-release-tracker-v2` para publicar checkpoints sin competir.

## 3. Mejoras de Orbit: descubrimiento, prioridad y clasificación

### 3.1 Encadenamiento

Antes, descubrimiento y enriquecimiento tenían cron independientes. Ahora el segundo escucha `workflow_run` de **Discover New PS Vita Homebrew**, limitado a main, conclusión success y mismo repositorio. Al iniciar, sincroniza main y restaura el último checkpoint. El cron sigue atendiendo el backlog y reintentos. No cancelar ejecuciones: `cancel-in-progress: false`, `queue: max`.

### 3.2 Prioridad temporal del operador

`data/discovery/operator_priority.json` admite `schema_version: 1`, hasta cinco claves numéricas GitHub de la forma `gh:<id>` y `expires_at` en UTC. Reserva como máximo un espacio por ronda para un candidato prometedor de primer intento, sin saltar duplicados, feedback ni validación. También permite reevaluar de forma acotada una categoría faltante con VPK verificado y revisión de clasificador obsoleta. La configuración utilizada para PSVitaHub (`gh:1475355096`) expira el 30/11/2026 a las 00:00 UTC; no es una whitelist permanente. Un cambio solo en este JSON no dispara automáticamente el workflow.

### 3.3 Clasificación y requisitos

La tienda/navegador de homebrew se clasifica por propósito principal (p. ej. "Homebrew & Store Client") en `utilities/other` si la taxonomía lo permite, no por plugins mencionados en la descripción. Se conserva la revisión de plataforma/proyecto. El extractor distingue secciones de novedades/features de requisitos reales; evita convertir el detector de dependencias de un producto en una lista de requisitos de instalación del propio producto. Conserva advertencias explícitas como el reinicio requerido por el autor de PSVitaHub v1.0.0.

`classifier_revision = 2` permite reevaluar un caso pendiente sin repetir indefinidamente todos los candidatos. Una prueba inicial falló porque su fixture omitía la evidencia de fuente y activaba una ruta anterior de migración; se corrigió la fixture para aislar el comportamiento, no se relajó la política.

## 4. Contrato de transporte inmutable entre repositorios

Problema observado: Orbit señalaba seis READY_TO_PUBLISH mientras el importador reportaba cero elegibles. Dos lecturas de raw/main podían obtener contenido de revisiones distintas o atrasadas; no se demostró que el caché fuera la causa exclusiva. Para eliminar esa incertidumbre:

1. Orbit confirma ambos JSON en Git, obtiene HEAD, lee sus bytes con `git show SHA:data/discovery/...`, calcula SHA-256 y emite:
```json
{
  "event_type": "orbit_enrichment_ready",
  "client_payload": {
    "orbit_sha": "<SHA Git de 40 hex>",
    "candidates_sha256": "<SHA-256 de los bytes de candidates.json>",
    "state_sha256": "<SHA-256 de los bytes de enrichment_state.json>",
    "ready_count": 6
  }
}
```
Los valores del ejemplo son marcadores; ready_count es informativo, no una autorización ni un requisito de igualdad.
2. El importador resuelve una sola revisión (SHA del evento; sin evento, consulta la ref main una vez). Descarga ambos archivos por SHA, no por main, con rutas y hosts permitidos, límites y comprobación de los hashes cuando se proporcionan. Una discrepancia rechaza la entrada; no se degrada a datos mutables.
3. Registra SHA, hashes, tamaño, claves READY_TO_PUBLISH y razones de aplazamiento. El importador verifica independientemente la evidencia y el VPK: fingerprint del candidato, prueba actual de hasta 24 horas, asset ID, tag, URL, tamaño, digest, identidad, Title ID único, ZIP/CRC, eboot y medios nativos, taxonomía, autor y requisitos. Máximo 64 MiB en esta selección. El SHA fija los datos recibidos; no es una firma ni prueba por sí solo de la ascendencia del commit o de los derechos de distribución.
4. Si no hay candidatos válidos, no publica nada. La generación habitual sigue protegida y los registros de feedback evitan repetir fallos sin cambios.

## 5. Política de contenido: registro no equivale a redistribución

El filtro heurístico de frases de contenido comercial producía falsos positivos: por ejemplo, "does NOT contain original game code" y "does not include the original game data". Se eliminó **por completo** ese bloqueo textual en la selección del catálogo (commit 7481737), no se reemplazó por una lista de excepciones de juegos. Se conserva el registro mediante enlaces originales, las exclusiones explícitas por repositorio y las comprobaciones de integridad y elegibilidad.

Esta decisión no certifica el contenido ni otorga permiso de redistribución; la ausencia de licencia tampoco es una licencia. Mantener revisión de derechos, atribución, políticas y exclusiones de preservación. No preservar datos comerciales, ROMs, BIOS, DLC, Game Files/Data Files u otros materiales de terceros sin autorización. Las pruebas cubren frases positivas y negativas para asegurar que el texto no es un gate, y que la ausencia de un VPK válido sigue bloqueando. No ejecutar binarios desconocidos durante CI.

## 6. Discord independiente, sin duplicados

Problema: Discord compartía `vitahub-catalog-publisher` con preservación, cuyo timeout es de 160 minutos. El catálogo se había publicado, pero #1443 y #1444 permanecían pendientes mientras #223 ocupaba el bloqueo. Las tres altas previas sí se habían anunciado. Cuando #1443 obtuvo turno, los logs reales indicaron `Sent new notification batch (4 apps).` y `Catalog notifications completed: 4 new, 0 updated.`; el usuario confirmó recepción.

Solución: commit 85a2f4c, nuevo grupo `psvitaalive-discord-notifier` con cola y no cancelación. Los trabajos de catálogo y releases de Discord se serializan entre ejecuciones; comparten `.github/discord/state.json`. Los eventos workflow_run deben proceder de main del mismo repositorio. El notificador compara Title ID y versión; cambios de medios, URL o descripción no generan anuncios de versión. Los envíos se realizan en lotes de hasta diez embeds; se guarda estado al completar y se conserva el rebase/push con reintentos. Los workflows de catálogo y preservación pueden recuperar cambios independientes del estado Discord. No se debe reiniciar el registro para recuperar mensajes.

Limitaciones: ejecuciones antiguas conservan su bloqueo original. Si Discord acepta mensajes y el proceso muere antes de guardar/push del estado, podría haber reenvíos; no es una garantía de entrega exactamente una vez. No confundir mensajes de pruebas unitarias en los logs con envíos reales. Consultar el paso Announce confirmed catalog changes, el estado persistente y el canal. Se confirmó ejecución independiente y deduplicación; el ciclo #56/2 no produjo nuevas altas con las que medir latencia real de un nuevo anuncio.

## 7. Preservación: distinguir nombres similares

### 7.1 Incidente y evidencia

| Aplicación | ID interno | Title ID | Identificador remoto |
| --- | --- | --- | --- |
| Descent | descent-vita | DSCT00001 | psvitaalive-descent-vita |
| Amnesia: The Dark Descent | amnesia-the-dark-descent | AMNE00001 | amnesia-the-dark-descent_202608 |

En #227 la búsqueda por título devolvió el ítem de Amnesia de la misma cuenta; los cuatro identificadores propuestos para Descent estaban libres, pero `select_destination` bloqueaba cualquier coincidencia propia. La ficha de Amnesia tiene un Download/VPK diferente. No es un duplicado.

### 7.2 Algoritmo y límites

Commit e636600: `catalog_search_exclusions(root, app)` en [archive_item_creation.py](../scripts/archive_item_creation.py) construye un índice a partir de los Download/VPK de las fichas canónicas. Solo descarta una coincidencia de búsqueda amplia cuando existe exactamente una referencia canónica a otro VPK, la otra ficha tiene ID/Title ID distinto y no comparte repositorio conocido con la actual, el nombre VPK canónico existe en los archivos remotos y todos los VPK remotos pertenecen a la misma familia de nombre (quitando únicamente sufijos numéricos de versión). Si título, metadatos explícitos Title ID, fuente o nombre del archivo sugieren el objetivo, o los archivos faltan/son múltiples familias o la referencia se comparte, no descarta la coincidencia. Es evidencia de desambiguación, no lectura SFO de los archivos históricos remotos.

Los cuatro identificadores exactos, el propietario, las reservas de checkpoints, los históricos y los fallos de red siguen protegidos. El resultado ajeno no se reutiliza ni modifica. Se aplica también a la creación desde ZIP ([archive_zip_publication.py](../scripts/archive_zip_publication.py)); el piloto antiguo conserva su comportamiento conservador. Las pruebas nuevas simulan un falso positivo, varias ambigüedades y una colisión exacta. Los casos sin evidencia suficiente permanecen en revisión.

### 7.3 Resultado real

- [#228](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46168654407): pruebas offline correctas (incluidas 22 de creación y las dos nuevas); el log real indicó "belongs to a different canonical VPK; ignoring search hit", seleccionó psvitaalive-descent-vita, transfirió el VPK y dejó VERIFYING al esperar disponibilidad pública.
- [#229](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46169212772): recuperó el checkpoint. El registro `data/archive_new_item_jobs/descent-vita.json` quedó PUBLISHED_VERIFIED a las 17:12:37 UTC, y el [commit 1dd8c59](https://github.com/VegettoSan/PSVitaAlive/commit/1dd8c59b42305a31209060a16d898a1184d5b4a8) publicó el enlace canónico. El lote global seguía activo al corte; el caso individual ya estaba confirmado.
- [Ítem público](https://archive.org/details/psvitaalive-descent-vita), [ficha canónica](../apps/descent-vita.json): VPK v1.0.3, icon0.png, shot_01.png, shot_02.png, SOURCES.txt. No se alteró Amnesia. El catálogo generado se actualiza mediante el flujo habitual; el cambio canónico no equivale por sí solo a comprobar la distribución efectiva en cada consola.

## 8. Evidencia de publicación y pruebas de extremo a extremo

| Aplicación | Title ID | Resultado |
| --- | --- | --- |
| PS Vita Hub | PSVITAHUB | Alta #3827, Archive |
| Five Nights at Freddy's 2 | FNAF20002 | Alta #3827, Archive |
| ElectroBench | ELEB00002 | Alta #3828, Archive |
| Descent | DSCT00001 | Alta #3829, Archive |
| Ferrari GT Evolution | PSVFGT001 | Alta #3829, Archive |
| Zenonia 5 | PSVZ5I001 | Alta #3829, Archive |
| The Sims 3 Ambitions | PSVSIMS3A | Alta #3829, Archive |

Las siete se anunciaron (recepción confirmada por el mantenedor), las seis primeras copias observadas antes de resolver Descent tenían enlace de Archive.org; Descent completó el séptimo caso al corte. Las pruebas CI validan integridad e identidad, no ejecución física ni licencias de terceros.

| Ejecución | Evidencia |
| --- | --- |
| [Orbit #43](https://github.com/VegettoSan/PsVita-Homebrews-New-Releases/actions/runs/46163367616) / [seguridad #192](https://github.com/VegettoSan/PsVita-Homebrews-New-Releases/actions/runs/46163367584) | Clasificación PSVitaHub y requisito de reinicio corregidos; 242 pruebas en seguridad |
| [#3827](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46163961290) | Seis ready recibidos, dos altas, cuatro bloqueadas por la antigua heurística |
| [#3828](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46164055192) | ElectroBench, transporte con SHA/hashes del evento |
| [#3829](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46164674975) | Siete ready, tres existentes, cuatro altas. 14 pruebas de selección correctas; 1296 apps, 731 autores |
| [Discord #1443](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46165052600) | Cuatro nuevos, cero actualizados; estado persistido |
| [Discord #1447](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46165805864) | Primera ejecución independiente, modo release; éxito, sin probar todavía un alta nueva |
| [Descubrimiento #56 intento 2](https://github.com/VegettoSan/PsVita-Homebrews-New-Releases/actions/runs/46161857772/attempts/2) | 77 repositorios, un candidato (vita-turbo-storage), 12 ya catalogados retirados; HTTP 500 en hexflow-covers diferido sin interrumpir |
| [Enriquecimiento #45](https://github.com/VegettoSan/PsVita-Homebrews-New-Releases/actions/runs/46166317415) | Activado por workflow_run, 20 candidatos distintos, 255 inventario, cero ready |
| [#3835](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46166384293) / [Discord #1456](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46166431470) | Recibió exactamente c6de656f5ab96d7f2b779148e0882fffd90b5299, cero altas, cero anuncios reales |
| [Monitor #686](https://github.com/VegettoSan/PsVita-Homebrews-New-Releases/actions/runs/46166431840) / [sync #281](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46166467021) | Cero nuevas versiones elegibles; 38 omitidas por el sincronizador |
| [Pages #2276](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46165805860), [#2277](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46168654422), [build #988](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46168654385) | Éxito; #2276 recuperó el fallo de artefacto Pages #2275 |
| [Preservación #228](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46168654407), [validación #3837](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46168654441) | Éxito; Descent pasó de bloqueo falso a VERIFYING, luego confirmado en #229 |

El ciclo sin altas no es un fallo: el último inventario observado contenía 101 PROMISING, 54 PREPARING, 45 NEEDS_REVIEW, 37 WAITING_RELEASE, 9 RETRY_LATER, 7 DUPLICATE y 2 DISCOVERED. No todos los 255 serán publicables.

## 9. Registro de cambios

### Orbit
- [8902388](https://github.com/VegettoSan/PsVita-Homebrews-New-Releases/commit/89023887f6f2bdb366c05b813955ad25a98b27ea): incorporar PSVitaHub a la cola normal de búsqueda.
- [3c498ba](https://github.com/VegettoSan/PsVita-Homebrews-New-Releases/commit/3c498baac6299a419e3598742ae84524350bace0): encadenar descubrimiento exitoso con enriquecimiento.
- [795c4c7](https://github.com/VegettoSan/PsVita-Homebrews-New-Releases/commit/795c4c7888d8c8643e223db3ffa8b33aa4ebac1b): prioridad temporal acotada.
- [5793ed5](https://github.com/VegettoSan/PsVita-Homebrews-New-Releases/commit/5793ed57f9abc159bc2fb388a61697339114fc3b): clasificación de tiendas, requisitos, revisión de categoría.
- [714a513](https://github.com/VegettoSan/PsVita-Homebrews-New-Releases/commit/714a513f98a97a0636262595b82c2ae944866dd3): fixture de evidencia fresca y rutas de CI.
- [257d564](https://github.com/VegettoSan/PsVita-Homebrews-New-Releases/commit/257d564b8710b9e21b6fe7f160d251dab55962c5): payload inmutable y hashes.

### PSVitaAlive
- [bab5c4e](https://github.com/VegettoSan/PSVitaAlive/commit/bab5c4e35cd650e97f788e5e18ed6162a68c3ef8): receptor por SHA, verificación de hashes y diagnóstico de aplazamientos.
- [7481737](https://github.com/VegettoSan/PSVitaAlive/commit/748173735cc51f396e541a924883947e3ff71b6b): eliminar gate heurístico de contenido para registro, conservar exclusiones.
- [85a2f4c](https://github.com/VegettoSan/PSVitaAlive/commit/85a2f4cbf5fc6bf96c1eb16cd6da5846a6e95f8e): concurrencia Discord independiente y guardia de origen.
- [e636600](https://github.com/VegettoSan/PSVitaAlive/commit/e63660079e53a97b1d2fe275915ba9a2295e819d): desambiguación de ítems Archive.org para VPK normal y ZIP.

## 10. Guía para reproducir o adaptar en otro proyecto

Usar repositorios de prueba propios y datos ficticios antes de conectar servicios de producción. Revisar la licencia de cada repositorio y de los artefactos; este documento no concede permisos adicionales. No copiar secretos, checkpoints ni IDs de producción.

1. Crear esquema canónico por aplicación/autor/categoría y generador determinista. Separar descubrimiento y publicación con una política explícita. Usar Python y dependencias fijadas por los workflows actuales (Orbit 3.12; notificador 3.11); adaptar nombres de repositorios, hosts, guardias, rutas, taxonomía y validación VPK a tu proyecto.
2. Configurar GitHub Actions: permisos mínimos por job, Pages si corresponde, cola sin cancelación y cron de respaldo. Para comunicación entre repositorios, secrets de alcance mínimo sobre el repositorio destino: `PSVA_AUTOUPDATE_DISPATCH_TOKEN` en Orbit, `PSVA_TRACKER_DISPATCH_TOKEN` en PSVitaAlive (Contents read/write para repository_dispatch). Para Discord: `DISCORD_NEW_HOMEBREW_WEBHOOK_URL`, `DISCORD_HOMEBREW_UPDATES_WEBHOOK_URL`, `DISCORD_RELEASE_WEBHOOK_URL`. Para Archive.org: `IA_ACCESS_KEY`, `IA_SECRET_KEY`, `IA_EXPECTED_UPLOADER`. Usar cuentas propias y material autorizado. Sin credenciales, probar offline; no inventar valores reales.
3. Comprobar la revisión de código, después ejecutar las pruebas desde la raíz de cada repositorio, en entorno aislado con las dependencias indicadas en sus workflows:

Orbit:
```sh
python -m unittest discover -s tests -p 'test_discover_homebrew.py' -v
python -m unittest discover -s tests -p 'test_discovery_*.py' -v
```

PSVitaAlive:
```sh
python -m unittest discover -s tests -p 'test_import_orbit_discoveries.py' -v
python -m unittest discover -s tests -p 'test_orbit_auto_selection.py' -v
python -m unittest discover -s tests -p 'test_discord_notifications.py' -v
python -m unittest discover -s tests -p 'test_archive*.py' -v
python -m unittest discover -s tests -p 'test_sync_release_updates.py' -v
```

4. Revisar inventario sin transferencias: `python -m scripts.archive_backup_batch_preview` y `python -m scripts.archive_new_items_batch --automatic` **sin --execute**; comprobar la ayuda de la revisión instalada. El importador con --stage escribe localmente: usar copia desechable, no tratarlo como simulación sin escrituras.
5. En Actions de Orbit, iniciar Discover New PS Vita Homebrew en main con Run workflow. Alternativamente, iniciar Discovery persistent queue pilot para procesar pendientes. Comprobar sucesivamente logs de descubrimiento, checkpoints, SHA/hashes y claves ready, resultado real de selección, commit de fuentes canónicas, generación de catálogos, estado Discord y preservación. Un ciclo con cero altas debe terminar sin anuncios ni mutaciones de aplicaciones. Con una alta de prueba legítima, verificar un solo anuncio y que repetir el mismo snapshot no cree duplicados. No usar TEST webhooks en canales públicos sin permiso.
6. Antes de cualquier subida, confirmar permiso, propiedad, política y VPK. El motor escribe checkpoint antes de cada PUT, no sobrescribe históricos, no repite transferencias inciertas y solo cambia enlaces después de verificar disponibilidad pública e integridad. Mantener los archivos existentes y el registro histórico.

### Diagnóstico rápido

| Síntoma | Acción |
| --- | --- |
| READY_TO_PUBLISH en Orbit pero no en consumidor | Comparar SHA y hashes de ambos JSON, ready_count informativo, logs de ready deferrals, fingerprint y frescura; no forzar importación |
| #383x verde pero cero altas | Leer paso real de importación: puede aplazar candidatos o continuar tras advertencia; los mensajes de tests no son altas reales |
| Notificación pendiente | Consultar grupo de concurrencia, paso real de envío y state.json; no borrar el estado |
| PENDING_MANUAL: Existing own candidate | Comparar referencia canónica, Title ID, repositorio y archivos; no adoptar el ítem por similitud de nombre |
| VERIFYING | Conservar identificador y checkpoint; esperar reanudación, no repetir PUT |
| CATALOG_PUSH_BLOCKED | Revisar rutas concurrentes, reanudar tras el cambio; nunca force push |
| Fallo Pages por artefacto | Revisar el nombre run_id/run_attempt y la subida de artefacto; reintentar despliegue sin tocar el catálogo |

## 11. Pendientes y mantenimiento

- Confirmar nuevos anuncios reales con el bloqueo independiente en futuras altas; no confundir un ciclo sin cambios con una prueba de entrega.
- Los estados ambiguos de Archive.org sin evidencia suficiente requieren revisión humana. La heurística de desambiguación no sustituye una auditoría SFO/permiso de todos los ítems.
- No relajar las protecciones solo para aumentar el número de altas. Mantener límites y feedback, revisar candidatos no elegibles individualmente.
- El lote #229 y la validación posterior #3839 terminaron correctamente en la comprobación posterior al corte. Consultar el HEAD y la última generación antes de afirmar disponibilidad del nuevo enlace en cliente/web; el éxito CI no demuestra por sí solo que cada consola haya refrescado su caché.
- Mantener los documentos históricos como tales. Para cambios en main durante preservación, comprobar primero el bloqueo: incluso una modificación documental se considera relevante por el guardia actual de Git (solo permite rebase automático del estado Discord). Evitar interrumpir un lote por documentación.
- No se realizaron pruebas físicas del cliente ni auditoría legal de cada paquete. La propuesta de PR Verified continúa separada.

Documentos relacionados: [plan de preservación](AUTOMATIC_ARCHIVE_ORG_PRESERVATION_PLAN.md), [creación inicial](ARCHIVE_NEW_ITEMS_BATCH.md), [respaldo por lotes](ARCHIVE_BACKUP_BATCH.md), [medios](ARCHIVE_MEDIA_BACKUP.md), [continuidad del 26/11](PSVitaAlive_Continuidad_Preservacion.md), [informe del 27/11](AUTOMATIC_CATALOG_PUBLICATION_20261127.md), [sincronización](AUTOMATIC_RELEASE_CATALOG_SYNC.md).
