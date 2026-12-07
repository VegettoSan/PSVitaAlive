# PSVitaAlive — Avisos de espacio insuficiente (2026-12-01)

**Estado:** integrado en main; CI aprobado; validación física específica pendiente.  
**Implementación:** [55c33b90](https://github.com/VegettoSan/PSVitaAlive/commit/55c33b90a58d45e6798b20688ebc0605263c08a6).  
**Texto de cola:** [7db8ed2](https://github.com/VegettoSan/PSVitaAlive/commit/7db8ed2a3ccf43ccf8d69f72bea229bc1e224bfd), definitivo en [ecc67c5](https://github.com/VegettoSan/PSVitaAlive/commit/ecc67c5e6b689d15fa462f4fbb7c51987116fac9).

## Objetivo y alcance

Explicar por qué disponer del tamaño anunciado de una descarga no garantiza espacio suficiente para instalar. La extracción y los temporales pueden necesitar una capacidad adicional cercana al doble del tamaño de descarga, además del margen de seguridad. El aviso no cambia los presupuestos existentes: un ZIP comprimido puede expandirse más; plugins, ZIP guardados, PKG y rutas multidestino tienen reglas propias. No se garantiza una liberación concreta ni el éxito de un reintento.

## Caso 1 — primera descarga rechazada por capacidad

La ventana usa el tema existente, 900 × 508 px centrados en la pantalla 960 × 544. El primer rechazo de admisión sin sesión protegida puede mostrar nombre, archivo, título rojo y las siguientes cadenas localizadas (español):

> Espacio insuficiente  
> Se necesita aproximadamente el doble del tamaño de la descarga para extraer e instalar correctamente.  
> El espacio adicional solo se necesita durante la instalación.

Ejemplo ilustrativo, no resultado de medición física:

| Campo | Ejemplo |
|---|---:|
| Espacio necesario | 4.56 GB |
| Espacio disponible (ux0:) | 3.00 GB |
| Debes liberar | 1.56 GB |
| Espacio final estimado | ~2.00 GB |

La cifra necesaria y la libre proceden de la misma comprobación rechazada; la diferencia se obtiene sin un segundo probe. En rutas múltiples se presenta la primera unidad insuficiente. La ocupación final es una aproximación basada en el tamaño declarado de payloads conocidos, no el tamaño descomprimido medido. Se omite cuando no hay estimación disponible. No interpretar el margen temporal como espacio garantizado que quedará libre. La explicación de extracción se aplica según el tipo de operación; no mostrar el doble como regla universal.

### Controles y presentación

- **X / Administrar espacio:** solo cuando la operación y la sesión lo permiten; cierra primero el aviso, abre el administrador habitual del catálogo activo, y al salir vuelve a la navegación normal. No inicia ni repite descargas automáticamente.
- **Triángulo / Descargar desde la web:** si existe una ficha web identificada, abre el modal QR existente (QR, URL y guía de instalación), sin cerrar ni reconocer el aviso. Al cerrar el QR por mando o toque se regresa al aviso original, con sus cifras intactas. No inicia una descarga ni altera reservas. Se oculta si no se puede identificar la ficha o la sesión está protegida.
- **Círculo / Cerrar:** descarta el aviso. En las rutas de resultado del instalador conserva el reconocimiento del resultado; en Install All cierra el wizard rechazado.
- Pantalla táctil: mismas coordenadas que el render, consumo de la pulsación y liberación para no activar controles subyacentes.
- Se reutilizan `skin::surface`, `skin::focus` y `skin::action` con sprites clásicos Cross/Circle. Nombre 0.98f, título 1.28f (admisión), cuerpo inicial 1.05f con ajuste por ancho y altura y escala de usuario, acciones 1.02f. Las acciones miden 54 px de alto. Tres acciones se distribuyen en una fila con separación de 12 px; dos mantienen 22 px y una queda centrada. Se reutilizan Cross, Triangle y Circle y la misma geometría para render y toque.
- El wizard legado de Install All mantiene su panel de 820 × 460 y reutiliza el cuerpo. Si no puede leerse el espacio, no mostrar cifras ficticias; preservar el error y las barreras. Los errores de ejecución sin cantidades estructuradas conservan mensaje genérico. La recuperación ZIP no se reemplaza por este aviso.

## Caso 2 — descarga nueva rechazada con descargas pendientes

El catálogo permanece visible. Se conserva el toast existente, con el texto definitivo:

> Falta espacio para extraer e instalar. Las descargas pendientes tienen espacio reservado. Espera a que finalicen o cancela alguna e inténtalo de nuevo.

- Clave `QUEUE_NO_SPACE`, también utilizada por reintentos explícitos de capacidad.
- Duración 5600 ms, escala 0.98f, máximo cuatro líneas, altura de línea 30 px, márgenes internos horizontal 18 / vertical 14 px y ancho máximo 928 px. Centrado horizontalmente, 12 px por encima del footer; fondo oscuro y borde del tema, entrada/salida animadas.
- No abre un modal, no incluye acciones ni el nuevo botón de Storage, ni muestra el espacio físico como si fuera capacidad disponible para un nuevo trabajo. La cola sigue su política normal y el trabajo nuevo rechazado no se admite.
- Esperar o cancelar puede permitir recuperar capacidad, pero no garantiza que quepa el nuevo contenido. Revalidar al solicitarlo de nuevo. No cancelar trabajos ni liberar reservas por el solo hecho de mostrar el aviso.
- El mantenimiento restringido que ya existía para sesiones bloqueadas por capacidad sigue disponible conforme a sus propias barreras; no equivale a permitir borrado de aplicaciones con una cola protegida.

## Arquitectura e invariantes

| Archivo (relativo a Client PSVitaAlive/) | Responsabilidad |
|---|---|
| `include/installer/queue_coordinator.hpp` | `SubmitResult.required/free` copia el snapshot del primer rechazo NoSpace; no se altera la decisión de admisión. |
| `source/main.cpp` | Selecciona unidad insuficiente, estima payload conocido, llama a `showAdmissionSpaceWarning` o conserva toast cuando no se puede abrir modal; reintentos usan `QUEUE_NO_SPACE`. |
| `include/installer/install_controller.hpp`, `source/installer/install_controller.cpp` | Metadatos de preflight en `InstallStatus`; valores solo para el resultado de espacio correspondiente. |
| `include/ui/full_catalog_screen.hpp`, `source/ui/full_catalog_screen.cpp` | `spaceWarningMode`, `spaceWarningStorageAvailable`, `closeSpaceWarning`, `drawSpaceWarningBody`, `drawAdmissionSpaceWarning`, `drawToast`; reutilización del administrador y entrada táctil/mando. |
| `assets/lang/*.lang` | Ocho idiomas (en, es, fr, de, it, pt-PT, pt-BR, ru). Claves SPACE_WARN_* y QUEUE_NO_SPACE. |
| `tests/test_queue_coordinator.cpp` (raíz del repo) | Regresión de primer rechazo y rechazo posterior: cifras del snapshot solo en el primero, ningún trabajo rechazado añadido, protección conservada cuando existen pendientes. |

No se modifican las políticas de capacidad, extracción, transferencia, persistencia, borrado, propiedad de tokens ni esquema de catálogo. No se introducen nuevos workers ni una segunda consulta de disco para generar las cifras del primer rechazo. No modificar archivos JSON generados. La fuente de verdad sigue siendo el código; este documento complementa la [reserva previa](PREDOWNLOAD_SPACE_RESERVATION_20261122.md) y la [integración de cola](DOWNLOAD_QUEUE_INTEGRATION_20261126.md).

## Evidencia y validación

| Verificación | Resultado |
|---|---|
| [Host de cola #84](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46776475917), 55c33b90 | Aprobado: sesión, coordinador, ASan/UBSan, historial y checkpoint. |
| [Build #1045](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46776475934), 55c33b90 | Aprobado. |
| [Build #1046](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46777506903), 7db8ed2 | Aprobado. |
| [Build #1047](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46778616336), ecc67c5 | 51 pasos aprobados, incluidos preflight, clasificación de errores, traducciones, VitaSDK y artefacto VPK. |
| Validación física de estos avisos | Pendiente; no confundir con la aceptación anterior del build #1043. |

### Matriz de regresión física pendiente

1. Rechazo inicial VPK/ZIP: comprobar cifras y unidad, diferencia, explicación, estimación opcional; ningún trabajo nuevo ni transferencia.
2. Install All, tamaño desconocido, plugin, consulta fallida, ZIP guardado y extracción que falla después de descargar: verificar sus guardas y rutas existentes; no asumir estimación final exacta.
3. X y toque en Administrar espacio: cerrar aviso, abrir administrador normal, comprobar confirmación de borrado, regresar al catálogo y reintentar manualmente. Círculo y toque en Cerrar no disparan descargas. Mantener botones pulsados no debe activar acciones subyacentes.
4. Cola con trabajos activos, pendientes y pausados: rechazar nuevo trabajo, mostrar toast definitivo, mantener reservas y trabajos existentes; no ofrecer acceso irrestricto al administrador. Esperar/cancelar de manera explícita y reintentar; mantener bloqueo si aún no cabe.
5. Reintento explícito sin capacidad y recuperación automática: no repetir toast en cada probe; no alterar pausa, red, staging o ZIP recovery.
6. Probar los ocho idiomas, tamaños y estilos configurables, temas y Vita/PSTV. Comprobar que el toast no se trunca al límite de cuatro líneas y que textos/botones del modal no se superponen. Los tamaños y saltos de línea de las simulaciones en chat no son capturas reales.

No se publica ni cambia una release mediante esta actualización documental.

## Extensión: descarga manual desde el aviso (2026-12-07)

Se reutiliza `openWebQrModal(CatalogType, const CatalogItem&)`, `webPageUrl`, la generación QR local, las instrucciones por tipo de enlace y la vida útil existente de la textura. El destino de admisión se captura antes de mover el trabajo y se resuelve por appId/titleId y catálogo, sin depender de la selección. El wizard y el instalador legado conservan el contexto de su aplicación. Solo se retienen identificadores y metadatos de enlaces para la guía. El QR se genera al solicitarlo y se libera por la ruta diferida existente. El modal hijo tiene prioridad de render e input y consume la liberación de pulsaciones/toques al abrir y cerrar. Se conserva el toast de cola protegida y las políticas de espacio, extracción y catálogos. `SPACE_WARN_WEB` está en los ocho idiomas.

Validación pendiente: las tres rutas con QR válido, retorno mediante X/Círculo/toque, scroll de guía/URL, idiomas y escala de fuente, destino inválido, pulsaciones sostenidas, cola protegida y reintento manual. Compilación CI y prueba física deben confirmarse después del commit.
