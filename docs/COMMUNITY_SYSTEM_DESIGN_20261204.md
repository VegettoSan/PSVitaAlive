# PSVitaAlive — Sistema comunitario: arquitectura e interfaz V3

**Fecha:** 2026-12-04  
**Estado:** diseño visual V3 aprobado por el mantenedor; arquitectura inicial aceptada como plan de trabajo. No implementado ni probado en PS Vita física.  
**Destino:** documentación directamente en `main`, sin ramas ni PR, por indicación expresa del mantenedor. Este documento no autoriza por sí solo cambios funcionales ni despliegues.  
**Línea base de código:** [main, b911f374](https://github.com/VegettoSan/PSVitaAlive/tree/b911f374ba8416b0967739c8aae682cf707e0bdd).  
**Prioridad:** cerrar y validar la interfaz antes de implementar el backend, integrar el cliente o publicar una versión.

## 1. Objetivo y decisiones de producto

Crear un sistema comunitario propio, compartido entre web y cliente nativo, con:
- Contador por aplicación de descargas completadas reportadas por el cliente; solicitudes web diferenciadas.
- Calificación de 1 a 5 estrellas, promedio, número de votos y distribución por estrella.
- Comentarios por aplicación, autor, fecha, orden, publicación y edición propia, reportes y moderación.
- Cuenta opcional, lectura pública; autenticación para escribir, votar y reportar. No obligar a iniciar sesión para descargar, instalar o actualizar.
- Futuras vistas de popularidad y estadísticas; no alterar el orden actual por defecto.

La propuesta inicial de una barra inferior pequeña y modal de 820 × 496 quedó descartada. V2 aprobó la información en la zona superior derecha y la comunidad de pantalla completa. V3 incorpora expresamente **Pedir datos** y todos los estados contextuales; es la referencia visual aprobada. Los prototipos HTML/CSS/JS fueron simulaciones, no capturas de vita2d. Los metadatos e iconos de ejemplo proceden del catálogo; usuarios, votos, descargas, estados locales y envíos fueron ficticios. No presentar los números de la demo como métricas de producción.

## 2. Fuentes de verdad y límites

```text
apps/ + authors/ + categories/ -> GitHub Actions
    -> catalog.json + authors.json + categories.json -> web y cliente
                         |
                         | identificadores válidos (sin editar catálogo)
                         v
Cloudflare Worker (API versionada) <-> Cloudflare D1 (datos comunitarios)
                         ^
                         | HTTPS / JSON
                  web + cliente Vita
```

GitHub Pages conserva la web y los JSON oficiales generados; no editar catálogos generados ni introducir contadores, votos o comentarios en los JSON de cada app. El esquema compacto v2 vigente usa, entre otros, id/tid/n/aids/cid/v/vd/ic/ss/l; se conserva su normalización actual. La API usa el id estable del Homebrew y valida su Title ID contra la referencia oficial; una actualización de versión no borra el historial comunitario. Respetar IDs retirados/no reutilizables, cambios de identificador explícitos y deduplicación. La tabla de aplicaciones en D1 es solo una referencia validada del catálogo, no fuente editable de metadatos. No mezclar IDs de distintos catálogos: iniciar con Homebrew; extensión a PS Vita Games, PSP Games y PS1 Games requiere definir un espacio de nombres y revisar alcance antes de activarla.

Cloudflare es una ampliación acordada del principio de infraestructura gratuita sin servidores propios: solo aloja la capa dinámica. Los archivos VPK, ZIP, Game/Data Files y enlaces siguen descargándose directamente desde sus proveedores; no redirigir sus bytes por Cloudflare. GitHub Actions puede sincronizar identificadores por revisión del catálogo y realizar backups/despliegues; no ejecutar workflows por cada voto o descarga. Si el servicio cae o alcanza cuota, el catálogo, cola, instalaciones y actualizaciones siguen funcionando.

## 3. Infraestructura propuesta (pendiente de configuración)

- Dominio comprado en Spaceship; cuenta Cloudflare existente. Nombre exacto y estado de DNS/nameservers aún no confirmados.
- Cloudflare DNS, HTTPS, Workers para REST, D1 (SQL compatible con SQLite) para persistencia y Turnstile para protección de formularios web. Sin VPS ni alojamiento adicional. El dominio permanece en el registrador si se delegan sus nameservers; antes de cambiar DNS, preservar registros existentes (correo, verificación, GitHub Pages, etc.).
- Ejemplos no definitivos: `psvitaalive.com` web, `api.psvitaalive.com` API, `/link` vinculación, `/admin` administración protegida. No asumir que ese sea el dominio adquirido.
- Objetivo USD 0 adicionales al mes, excluida la renovación del dominio. Cuotas de referencia discutidas: Workers 100 000 peticiones/día; D1 5 millones de filas leídas/día, 100 000 escritas/día, 5 GB totales y 500 MB por BD. Son cifras de planificación que deben confirmarse en la documentación vigente antes de aprovisionar; una operación puede consumir varias filas, índices y escrituras. No habilitar plan de pago sin aprobación.
- Referencias oficiales para verificar en fase de infraestructura: [Workers limits](https://developers.cloudflare.com/workers/platform/limits/), [D1 pricing](https://developers.cloudflare.com/d1/platform/pricing/), [D1 limits](https://developers.cloudflare.com/d1/platform/limits/), [Turnstile](https://developers.cloudflare.com/turnstile/). Configuración de secretos en bindings/secret store, no en VPK, JSON ni repositorio público. Separar entornos, migraciones versionadas y acceso administrativo.

## 4. Interfaz nativa: línea base vigente

Consultar [rediseño aceptado 25/75](EXPANDED_APP_DETAIL_DESIGN_20261130.md), en particular su sección vigente, y no confundir sus bocetos históricos con el código actual.

| Elemento | Valor actual |
|---|---:|
| Pantalla | 960 × 544 |
| Header global / tabs / footer | 52 / 36 / 54 px |
| Zona central | y=88 a y=490, 402 px |
| Catálogo compacto a la izquierda | 240 px |
| Detalle a la derecha | 720 px |
| Tarjeta compacta / icono | 64 / 44 px |
| Cabecera fija de detalle | 124 px |
| Icono detalle | 88 × 88 px |
| Acción contextual | 210 × 42 px |
| Galería central / bloque | 384 × 216 / 250 px |
| Visor de capturas (sin cambiar) | 820 × 496 px |

Tema predeterminado real: BG #0A0A0A, PANEL #0E0E10, SURFACE #1A1A1A, SURFACE2 #121214, BORDER #2A2A2E, ACCENT #3BFF00. Reutilizar variables dinámicas del tema y atlas de skins/controladores; no fijar los colores por todos los temas. Ámbar de solicitud/actualización #FFB020, advertencia de Game Files #FFC155, desinstalación #F0A0A0 según el código. No sustituir iconos reales por emojis.

### 4.1 Referencia tipográfica: gestor de descargas

Reutilizar `drawQueueScreen()`, `UiFont`, `uiDrawText`, `uiTextWidth`, `skin::surface`, `skin::focus`, `skin::hint` y sprites de control. La comunidad debe leerse como otra pantalla del gestor, no como una web miniaturizada.

| Uso | Escala nativa de referencia | FreeType aproximado al 100% |
|---|---:|---:|
| Título pantalla | 1.28 | 26 px |
| Nombre aplicación | 1.30 (o 1.22 en filas) | 26 / 24 px |
| Número de contador | 1.24 | 24 px |
| Cuerpo / nombre de usuario | 1.00 | 22 px |
| Texto secundario | 0.92 | 20 px |
| Botones | 0.88–0.90 | 20 px |
| Etiqueta compacta de métrica (gestor) | 0.78 | 18 px |

La conversión del código `scaleToPx` redondea 8 + 13 × escala y luego a entero par (12–36 antes de ajuste a par). Es una aproximación para FreeType, no equivalencia exacta a PGF ni garantía de métricas CSS. En comunidad priorizar cuerpo y botones legibles; respetar tipografía y tamaño elegidos en ajustes. Medir texto y recalcular altura de tarjetas, hitboxes y scroll para fuentes grandes, nombres largos e idiomas. No resolver solapamientos encogiendo texto hasta hacerlo ilegible. Localizar etiquetas nuevas y conservar fallback inglés.

## 5. Cabecera V3 aprobada

Aumentar de 124 a **152 px** (+28). La ficha conserva 720 px de ancho y el catálogo izquierdo 240 px. La cabecera permanece fija; el cuerpo mantiene scroll independiente y acciones de descarga primero. Altura restante central nominal 250 px antes de márgenes. No añadir una franja diminuta inferior de métricas ni un tercer panel. Conservar el carrusel apilado, visor de capturas, QR y enlaces existentes.

```text
              Cabecera ficha 720 × 152
┌──────────────────────────────────────┬─────────────────────────────┐
│ [icono 88] Nombre                    │   ↓ 1,248     ★ 4.5        │
│            Autor                     │   Downloads   2 ratings    │
│            Versión / fecha           ├─────────────────────────────┤
│                                      │ Comments              2 ›  │
│ [Estado local] [□ Pedir datos / △ Desinstalar]                     │
└──────────────────────────────────────┴─────────────────────────────┘
    Acciones / enlaces / contenido desplazable debajo
```

División lógica: izquierda identidad, estado y acción contextual; derecha dos tarjetas superiores (descargas y promedio/número de votos) y botón ancho de comentarios debajo. Pulsar calificación abre pestaña Ratings; pulsar Comments abre pestaña Comments. Descargas es información, no botón de descarga. La tarjeta completa es objetivo táctil de la pestaña correspondiente.

Geometría de referencia en coordenadas locales al panel derecho (x global +240, y global +88). Los rectángulos son propuesta de implementación a ajustar al medir fuente real, no constantes ya integradas. Se preserva la altura total 152 y acción de 42 px; se corrigen los pequeños desajustes del boceto HTML/SVG anterior con el margen inferior.

| Elemento | x | y | ancho | alto |
|---|---:|---:|---:|---:|
| Icono | 12 | 12 | 88 | 88 |
| Identidad (nombre, autor, versión/fecha) | 112 | 8 | 276 | 96 |
| Estado local | 12 | 104 | 158 | 42 |
| Acción contextual | 178 | 104 | 210 | 42 |
| Descargas | 399 | 12 | 150 | 64 |
| Calificación | 556 | 12 | 152 | 64 |
| Comentarios | 399 | 83 | 309 | 51 |

Si el estado requiere más ancho, usar ajuste a varias líneas o presentación equivalente, no recortar información crítica. No ocupar la zona contextual con estadísticas cuando esté vacía: el layout no debe saltar entre apps. Para idiomas/fuentes que no entren en 152 px, validar solución adaptativa explícita con el mantenedor (sin reducir fuente arbitrariamente ni modificar el 25/75). La versión local instalada, los badges de cola, actualización, estado desconocido y advertencias deben conservarse; prever presentación de versión local cuando exista, sin pisar los botones. La demo simplificaba estos casos: son pruebas obligatorias.

### 5.1 Pedir datos: reglas reales, no nuevas

`itemEligibleForDataRequest(item)`: solo Homebrew, sin enlaces de tipo Game Files o Data Files (incluidas variantes singulares reconocidas por el código), categoría Games o Ports. Aunque un comentario antiguo del código menciona emuladores, la función efectiva `categoryWantsDataFiles` solo acepta Games/Ports. No ampliar a Emulators por este cambio.

`drawDetailPanel()` calcula `canUninstall = Homebrew && titleId != "PSVAS1178" && installed`, y `request = !canUninstall && itemEligibleForDataRequest(it)`. `installed` procede de `isInstallBadgeState(queryLocalInstall(it))`, no de estadísticas. La desinstalación tiene prioridad y las acciones contextuales no se dibujan durante `linkNavigation`. Mantener exactamente estas condiciones, el Title ID excluido, confirmaciones, guards de envío, datos de nombre/Title ID/versión/fecha y flujo de reportes existente. La regla de dibujo no es simplemente «no instalada»; conservar excepción y predicados reales.

| Caso | Estado/aviso | Acción contextual |
|---|---|---|
| Games/Ports elegible, no instalada | Not installed | □ Request Data (ámbar) |
| Homebrew no elegible | Not installed | Ninguna |
| Homebrew instalado elegible para borrar | Installed + versión local cuando exista | △ Uninstall |
| Actualización de VPK/datos | Update available (prioridad) | △ Uninstall si procede |
| Game Files faltantes, sin estado de mayor prioridad | Game Files missing | △ Uninstall si procede |
| Instalado desconocido | Estado local desconocido | Según predicado existente |
| Trabajo en cola | Etiqueta de cola, prioridad actual | Según predicado y modo actual |
| Cliente propio PSVAS1178 | Estado existente | Nunca habilitar su desinstalación por esta mejora |
| Navegación de enlaces | Estado existente | Ocultar acción contextual como hoy |

Conservar precedencia: trabajo en cola > actualización > aviso de datos faltantes > instalado/desconocido > no instalado. El botón cuadrado mantiene su atajo existente, triángulo conserva desinstalación cuando corresponda y búsqueda en catálogo, y la solicitud usa `openDataRequestConfirm()` (no se confunde con reportar comentario). El botón de datos no debe desaparecer cuando llegan métricas ni cuando falla la API. No tocar la lógica de detección, cola, instalador o desinstalación. En la futura implementación, cambiar simultáneamente rectángulos de dibujo y toque y comprobar precedencia de filtros/atajos en el input existente.

### 5.2 Casos reales de prueba usados en V3

| App | Autor | Versión | Fecha | Categoría / enlaces | Resultado |
|---|---|---|---|---|---|
| [DooM Vita](../apps/doom-vita.json) (DOOM12345) | gambikules | v.1.0.1 | 2019-10-17 | Games; VPK, sin Game/Data Files | Pedir datos cuando corresponde |
| [VitaShell](../apps/vitashell.json) (VITASHELL) | TheFloW | v.2.02 | 2020-01-19 | Utilities; VPK y sitios/repositorio | No pedir datos |
| [vitaQuake](../apps/vitaquake.json) | Rinnegatamante | v.4.2 | 2025-01-22 | Ports; VPK y Game Files (LibreQuake freepak) | No pedir datos; probar aviso faltante local |

Son registros Legacy en la línea base. La demo alternaba no instalada, instalada, actualización y faltante de datos; no prueba detección real. Sus acciones principales simuladas no reemplazan `primaryActionFor()` (Install All/Update/Update Data/Update All/Open/QueueStatus/None según estado y enlaces reales).

## 6. Comunidad a pantalla completa (aprobada)

Nueva pantalla nativa de **960 × 544**, no modal de 820 × 496, ni panel sobre la mitad de la ficha. Reutiliza el lenguaje visual del gestor:
- Cabecera de 936 × 56 en (12,10), título Community, cuenta/estado y acción volver.
- Tarjeta de identidad de app con icono, nombre, autor y versión; métricas grandes de descargas, promedio/votos y comentarios. No mostrar métricas de otra app durante carga.
- Pestañas Comments y Ratings, botones de 44 px de alto; navegación por foco/tacto, tabs claramente seleccionadas.
- Tarjetas de comentarios de 920 px de ancho (x=20 como gestor), avatar opcional/inicial con fallback, autor, fecha, texto multilínea legible, acción Report. Altura variable con medición; scroll vertical y scrollbar con límites reales.
- Footer de controles, acción Write comment en Comments; Ratings tiene su propio guardar/actualizar voto. Mostrar estado de sesión. Orden reciente por defecto y opción antiguo primero (propuesta V2 conservada).
- Ratings: resumen y distribución 5→1 con recuentos, promedio real, total de votos, selección grande de cinco estrellas, voto personal editable y confirmación explícita. No otorgar cinco estrellas por defecto. Sin votos no mostrar un promedio de cero como calificación.
- Escribir mediante el teclado QWERTY/táctil existente de PSVitaAlive; vista de composición con texto, contador (500 caracteres como límite inicial de diseño, también validado en servidor), cancelar/publicar. No crear otro teclado ni depender de IME nativo. Edición propia y reporte requerirán confirmación/feedback conforme a flujo.
- Vinculación de cuenta en pantalla dedicada con código temporal y opción cancelar; jamás pedir contraseña de proveedor en Vita. El prototipo V3 permitía votar/comentar localmente para inspeccionar la UI, no constituye autorización para omitir autenticación en producción.

```text
┌──────────────────────────────────────────────────────────────────┐
│ Community                                    Guest / Sign in  ○ │
├──────────────────────────────────────────────────────────────────┤
│ [Icono] App / autor / versión  [Downloads] [Ratings] [Comments] │
├──────────────────────────────────────────────────────────────────┤
│ [Comments] [Ratings]                           Most recent  ▼   │
│ [Avatar] Usuario                                      Fecha      │
│          Comentario completo, con ajuste de línea.                │
│                                                          Report │
│ [Avatar] Usuario ...                                             │
│                                                        ↕ Scroll │
├──────────────────────────────────────────────────────────────────┤
│ X Select   O Back   ↑↓ Navigate                + Write comment  │
└──────────────────────────────────────────────────────────────────┘
```

### 6.1 Navegación y rendimiento

Definir zonas de foco explícitas (cabecera de ficha, acciones/enlaces, tabs, lista de comentarios, pie). Entrada a comunidad con toque o X sobre foco de tarjeta, no reutilizar Square/Triangle/START/SELECT ocupados. El detalle debe recuperar selección, foco, scroll y galería al volver. Círculo cierra un único nivel (composición/confirmación, comunidad, ficha). Cruceta/stick conserva repetición direccional, acciones únicas según [política de flancos globales](CONTROLLER_INPUT_POLICY_20261126.md); no crear historiales locales ni permitir que la pulsación que abre una pantalla confirme otra. Mantener teclado, cola y modales existentes con propiedad exclusiva de input.

Recalcular de forma común `DetailExpandedLayout`, `detailContentHeight`, scroll máximo, `detailScreenshotContentOffset`, visibilidad/residencia de texturas, clipping/fades, navegación de enlaces, transiciones y touch hitboxes. No duplicar constantes. Revisar las rutas que dependen de DETAIL_HEADER_H en dibujo, interacción, scroll y cálculo de memoria. Mantener protecciones y límites de texturas de la [caché de imágenes](IMAGE_CACHE.md); sin avatars obligatorios ni nuevas cargas masivas. Evitar red/IO, SQL, espera o parseo grande en render/input; peticiones asíncronas acotadas, cancelables y con caché, paginación, debounce, timeout y límites de memoria. Respuestas tardías de otra app no cambian selección actual. Priorizar las descargas activas; la telemetría y comunidad no deben robar ancho de banda ni producir tirones. No cargar comentarios en arranque ni por cada tarjeta.

### 6.2 Respuestas directas a comentarios (ampliación solicitada 2026-12-04)

El mantenedor solicitó permitir que otros usuarios contesten al comentario base, sin hilos anidados. Se incorpora al diseño antes de aplicar el esquema. No cambia la cabecera V3 ni la pantalla completa.

- Cada comentario principal muestra Responder y, si corresponde, el número de respuestas y Ver respuestas/Ocultar respuestas. Por defecto colapsadas para ahorrar espacio y peticiones en Vita. Al expandir, mostrar una lista plana bajo el comentario base, con sangría moderada, autor, fecha, texto y Report; conservar tipografía del gestor, áreas táctiles y altura adaptativa. Sin flechas ni indentación progresiva.
- Solo un nivel. La acción de responder apunta siempre al comentario principal. No se crea un hijo de una respuesta. Si en el futuro se ofrece responder desde una respuesta, su destino sigue siendo la raíz; una mención visual opcional no modifica la relación. Por ahora botón Responder en la raíz.
- Composición con el teclado existente, contexto de la raíz, 500 caracteres, sesión requerida, validación, confirmación, reintento y borrador. No abrir conversación anidada ni agregar un nuevo atajo global. Mantener foco y scroll al expandir/colapsar, al volver y al publicar. Misma funcionalidad en web.
- Orden de raíces por selección reciente/antiguo; respuestas por fecha ascendente y desempate ID. Paginar raíces y respuestas independientemente con cursor estable y límite acotado. No solicitar respuestas hasta expandir; devolver reply_count por raíz sin N+1 peticiones. En Vita cachear solo un conjunto acotado de páginas.
- Modelo: misma tabla comments, parent_comment_id NULL para raíz o ID de raíz para respuesta. Clave foránea, índice compuesto y triggers de inserción/identidad en [0002_comment_replies.sql](../community/migrations/0002_comment_replies.sql), aplicada después de 0001. Rechazar padre inexistente, oculto/borrado, de otra app, autorreferencia o respuesta como padre. No modificar id, app_id ni parent_comment_id después de publicar; usar INSERT explícito, nunca REPLACE. El backend también verifica permisos, visibilidad y estado.
- Propuesta de semántica (validar con mantenedor): comments_count de la ficha incluye publicaciones visibles (raíces + respuestas de raíces visibles); la lista principal pagina solo raíces. Cada raíz tiene su reply_count visible; no sumar dos veces. Ocultar/borrar lógicamente raíz oculta sus respuestas sin destruirlas; restaurar raíz restaura visibilidad de las respuestas que sigan visibles por sí mismas. Ocultar una respuesta no afecta las demás. No permitir nuevas respuestas a raíces ocultas/borradas. Reconciliar agregados de forma transaccional y conservar auditoría. Reportar y editar contenido propio también aplica a respuestas. No mostrar contenido eliminado como público.
- API preliminar: GET /v1/apps/{id}/comments devuelve raíces con reply_count; GET /v1/comments/{root_id}/replies lista respuestas paginadas; POST /v1/apps/{id}/comments acepta parent_comment_id opcional. Validar la raíz en escritura y lectura, no confiar en conteo o estado del cliente. Las rutas de reporte/edición usan el ID de cada publicación.
- Pruebas: dos o más respuestas hermanas, rechazo de anidamiento/cruce de app/padre inexistente/autorreferencia, edición sin cambio de padre, raíz oculta y respuesta oculta, integridad/contadores, paginación, autenticación, navegación y scroll. Las pruebas SQLite no sustituyen D1 ni Vita física.

## 7. Integración web

Mantener estructura de `web/app.html`, `web/css/app.css`, `web/js/app-page.js` y normalizador v2. Hero con icono, estado, nombre, versión, autor y categoría. Añadir métricas legibles en el hero; pulsar comentarios/calificación desplaza a la sección Community debajo de Links. Conservar banner del cliente, descripción, información, capturas y enlaces. Web usa paleta vigente #000000/#373737/#6E6E6E/#3BFF00, radio 12 px, responsive y accesibilidad de teclado; no copiar literalmente la UI de consola. Sección con resumen de estrellas, lista de comentarios, orden, composición, reportes y cuenta; mismos datos e identidad del backend.

Tarjetas grandes: línea de métricas (estrella/promedio, descargas abreviadas, comentarios) como propuesta opcional posterior, no condición de la primera integración. No saturar tarjetas compactas de 240 px; conservar su contenido. En web móvil ajustar grupos de métricas y listas sin scroll horizontal. No añadir dependencias de comentarios de terceros ni exigir GitHub Issues para cada mensaje.

### 7.1 Estados de UI compartidos

| Estado | Presentación |
|---|---|
| Cargando | Indicador contextual, no bloqueo de la ficha |
| Disponible | Contadores y promedio reales |
| Sin actividad | 0 descargas/0 comentarios; Sin votos, sin promedio |
| Caché antigua | Mostrar último dato disponible identificado como tal |
| Offline, fallo TLS o API | — / no disponible, reintento explícito; nunca inventar 0 |
| Publicación en curso | Deshabilitar confirmación duplicada, preservar texto |
| Error / límite de peticiones | Mensaje localizado, preservar borrador, permitir reintentar |
| Sin cuenta | Lectura pública; solicitar vinculación solo al escribir/votar/reportar |

## 8. Backend, API y modelo de datos (plan)

D1: `apps` (referencia id/tid/catálogo), `users`, `sessions`, `comments`, `ratings`, `download_events`, `app_stats`, `reports`, `moderation_logs`. Añadir relación única usuario+app en ratings, puntuación 1..5, marcas UTC, índices por aplicación/fecha y estado de moderación, paginación acotada, constraints y consultas parametrizadas. Promedio, histograma y contador derivados de datos válidos; actualizar agregados atómicamente, o recalcular con procedimiento idempotente y reconciliación. No contar comentarios ocultos como visibles. Conservar historial de moderación y políticas de retención/privacidad antes de producción.

Contrato preliminar (no implementado):
```text
GET  /v1/health
GET  /v1/apps/stats                 # lectura por lote acotado
GET  /v1/apps/{id}/stats
GET  /v1/apps/{id}/comments         # cursor, limit, orden
POST /v1/apps/{id}/comments
POST /v1/apps/{id}/downloads
PUT  /v1/apps/{id}/rating
POST /v1/comments/{id}/report
POST /v1/auth/device
```
Faltan rutas finales de edición/borrado, sesión, autorización/polling de dispositivo, logout/revocación y administración; definir contrato, validación de esquema, versionado, errores, caché/ETag, CORS con orígenes autorizados y límites antes de codificar. Evitar un fetch por app; lectura agrupada/caché TTL, comentarios bajo demanda y páginas pequeñas. No almacenar un catálogo duplicado editable. Validar en servidor la identidad de app, eventos y permisos, no confiar en campos proporcionados por el cliente.

## 9. Contador de descargas: semántica

- `downloads_completed`: transferencias de aplicación completadas reportadas por el cliente, desde cualquier proveedor. No equivale a descargas globales del proveedor ni a instalaciones exitosas. Es el contador principal propuesto para la ficha.
- `download_requests`: solicitudes de descarga; `web_download_clicks`: clics hacia proveedor externo (web no conoce finalización). Mostrar por separado o etiquetar explícitamente; no sumarlos al total completado como si fueran equivalentes.
- `installations_completed`, `update_downloads`, `game_data_downloads`: eventos separados; actualizaciones pueden ser subconjunto del total de transferencias de app, no sumarlos doble. Game/Data Files, plugins, DLC y otros componentes no aumentan el contador de aplicación indiscriminadamente. Definir el contrato final por componente antes de implementar.
- Usar el punto de finalización real del flujo de transferencia validada; un lanzamiento de app, inicio, fallo, cancelación, reintento, Range/segmento, reanudación, extracción, reuso de ZIP o reintento de instalación no equivale a una nueva descarga completa. Install All y cola necesitan identificador persistente por transferencia lógica (no por request HTTP) y deduplicación transaccional en D1; actualizaciones de versión no resetean contador.
- BGDL/LiveArea: si solo se conoce el traspaso al sistema y no su finalización, no afirmar que se completó; usar solicitud/handoff separado o esperar evidencia verificable. No bloquear al usuario si falla el envío del evento.
- Reintento de eventos con backoff, límite de cola local, expiración/retención y el mismo ID ante respuesta ambigua; no hacer crecer la cola sin límite. Validar idempotencia, control de frecuencia y abuso; no enviar URL privada, números de serie, MAC ni identificadores físicos.
- Sin proxy de archivos ni consultas a cada proveedor. Las cifras son aproximaciones basadas en eventos reportados por un cliente abierto, manipulables; mitigación, no garantía de exactitud. Definir etiquetado y transparencia de métricas. No inventar histórico ni importar cifras incompatibles.

## 10. Cuentas, seguridad y moderación

Lectura y descargas sin cuenta. Autenticar para comentarios, votos, reportes y edición de contenido propio. Una calificación por usuario/app, modificable; no crear voto adicional por edición. Propuesta de primer proveedor GitHub, Google/Discord posteriores si se valida. Web moderna para OAuth; Vita usa vinculación temporal de dispositivo a través de PC/teléfono, código de un solo uso, expiración, polling limitado, autorización explícita y sesiones revocables. Proteger contra adivinación de códigos, CSRF, replay y secuestro de sesión. No incluir tokens de proveedor en VPK ni exponerlos a otro usuario. Cuenta de administración separada, permisos por rol comprobados por servidor; no confiar en flags del frontend.

**Bloqueante TLS real:** [NETWORK_TLS.md](NETWORK_TLS.md) documenta que las rutas existentes del cliente usan verify peer/host desactivados en dispositivo. No reutilizar esos defaults para la API autenticada. Preparar ruta HTTPS con validación de certificado y hostname, CA confiable compatible con Vita, reloj/renovación de certificados y redirects restringidos; probar VitaSDK/OpenSSL real y fallar de forma segura. No enviar tokens ni comentarios por HTTP o conexión no autenticada. No alterar la política de descargas heredada en esta fase. Revisar almacenamiento de sesiones y revocación en dispositivo; no afirmar que Vita tiene almacén seguro hasta comprobarlo.

Turnstile web (validar token servidor); Vita no debe intentar resolver CAPTCHA web en el cliente. Rate limits por identidad/origen y acciones, límites de tamaño, consultas preparadas, escape de texto, no HTML ejecutable, sin spam ni falsos usuarios. Moderación: reportar, revisar, ocultar/eliminar, bloquear, auditar cambios; no publicar datos sensibles ni IP en perfiles. Definir política de uso, privacidad, borrado de cuenta/comentarios y retención mínima de registros/eventos, backups exportables y recuperación probada. Nunca publicar secretos en logs; ningún secreto global embebido en cliente puede demostrar que un evento es genuino. Protección ante cuotas agotadas y ataques de amplificación.

## 11. Fases y criterios de aceptación

Cada fase se valida antes de pasar a la siguiente. Orden acordado: primero diseño visual (aprobado en V3 de manera conceptual), después infraestructura.

1. Documentación y contrato visual: esta referencia; pruebas de layout y todos los estados antes del cambio nativo.
2. Infraestructura: confirmar dominio y DNS, Worker/D1 gratuitos, entorno de pruebas, HTTPS validado en hardware, /health, secretos y cuotas.
3. Backend: migraciones, referencia de catálogo, contrato API, pruebas de autorización, límites y recuperación.
4. Contador: eventos idempotentes por transferencia, pruebas cola/Install All/Range/reintentos/BGDL y clic web.
5. Autenticación: OAuth y vinculación segura, sesión/expiración/revocación/privacidad.
6. Calificaciones: voto único editable, promedio/histograma, sin votos, concurrencia.
7. Comentarios y respuestas directas de un nivel: paginación independiente, composición, edición, reportes, moderación.
8. Web: hero, Community, estados, móvil, accesibilidad.
9. Cliente: cabecera V3, comunidad fullscreen, fuentes, controles y rendimiento. No impedir catálogo si API falla.
10. Administración y publicación: panel protegido, backups, documentación, pruebas de seguridad y hardware, release solo tras aceptación. No modificar código ni crear ramas durante la fase documental actual; estrategia de integración futura se decidirá con el mantenedor.

### Matriz mínima de pruebas de cliente

| Área | Validación |
|---|---|
| Cabecera | DooM Vita no instalada muestra Pedir datos; instalada cambia a desinstalar; VitaShell nunca ofrece pedir datos; vitaQuake con Game Files no ofrece pedir datos |
| Estados | Cola, actualización VPK/datos, Game Files faltantes, versión local, instalado desconocido, cliente propio, navegación enlaces |
| Layout | 960×544, 240/720, cabecera 152, texto medido, fuentes/temas/todas las traducciones, números largos y nombres largos; ningún solapamiento ni recorte; hitbox = dibujo |
| Navegación | D-pad, stick, toque, X/círculo, atajos Square/Triangle existentes, botón mantenido, retorno al mismo detalle/scroll |
| Comunidad | Pantalla completa, tabs, comentarios multilínea, paginación, foco/scroll, voto, teclado, cancelar/publicar, sesión y reportes |
| Regresión | Carrusel/visor, QR, filtros, favoritos, enlaces, Install All, descarga, cola, actualización, recuperación, almacenamiento, pedir datos y desinstalación |
| Rendimiento | Arranque sin red comunitaria obligatoria, scroll fluido, RAM/texturas acotadas, descarga activa prioritaria, respuesta tardía, navegación rápida y cierre |
| Fallo | Offline, TLS inválido, 429, 5xx, caché antigua, 0 real vs dato ausente, token expirado; ninguna interferencia con instalación |
| Validación | Pruebas C++ de layout/estado/navegación + API/SQL/web, CI VitaSDK, Vita3K y prueba física; documentar resultados, no suponerlos |

## 12. Referencias técnicas y continuidad

- [ui_types.hpp](../Client%20PSVitaAlive/include/ui/ui_types.hpp): geometría global y tipos.
- [detail_expanded_layout.hpp](../Client%20PSVitaAlive/include/ui/detail_expanded_layout.hpp): layout de detalle, acción, galería y confirmaciones.
- [full_catalog_screen.cpp](../Client%20PSVitaAlive/source/ui/full_catalog_screen.cpp): en la línea base, `itemEligibleForDataRequest` ~2594; `drawCompactCatalogCard` ~9894; `drawDetailLinks` ~10232; `drawDetailContent` ~10391; `drawDetailPanel` ~10539; `drawSplitDetail` ~13103; `drawQueueScreen` ~13913; métricas de cola ~14215. Consultar símbolos si cambian líneas.
- [ui_font.cpp](../Client%20PSVitaAlive/source/ui/ui_font.cpp): escala configurable, PGF y FreeType.
- [Gestor de descargas](DOWNLOAD_QUEUE_INTEGRATION_20261126.md), [cola y rendimiento](DOWNLOAD_QUEUE_CATALOG_PRIORITY_20261125.md), [protección de input](CONTROLLER_INPUT_POLICY_20261126.md), [teclado propio](KEYBOARD_NATIVE_IME_REPLACEMENT_20261020.md), [localización](MULTILANGUAGE.md), [esquema v2](CATALOG_SCHEMA_V2_MIGRATION.md).
- [web/app.html](../web/app.html), [web/css/app.css](../web/css/app.css), [web/css/main.css](../web/css/main.css), [web/js/app-page.js](../web/js/app-page.js).
- [GitHub OAuth device flow](https://docs.github.com/en/apps/oauth-apps/building-oauth-apps/authorizing-oauth-apps#device-flow) como referencia a verificar, no implementación adoptada automáticamente.

**Pendientes explícitos:** nombre de dominio y DNS, verificación de límites actuales de Cloudflare, contrato final de API y retención, reglas de autenticación y moderación, TLS seguro Vita, medir textos y coordenadas en render nativo, alcance para catálogos no Homebrew, definición final de eventos por componente y BGDL. No hay datos comunitarios reales, infraestructura aprovisionada, build ni pruebas físicas de esta mejora. No se modifica código funcional ni se publican releases con este documento.
