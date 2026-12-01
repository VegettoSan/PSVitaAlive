# PSVitaAlive — Rediseño de la ficha de aplicación (25/75)

**Fecha:** 2026-11-30  
**Estado:** referencia técnica vigente; implementación integrada en `main` y aceptada por el mantenedor tras prueba en PS Vita física del [build #1043](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46587571343) (2026-12-01).  
**Última actualización:** 2026-12-01. Consultar §15 para la especificación vigente y evidencia; §2–13 conservan el diseño y las validaciones históricas, no sustituyen la política actual.  
**Destino:** `main` directamente, sin crear ramas ni PR para esta mejora, según indicación del mantenedor. La línea base de este documento se guardó antes de modificar el cliente.

## 1. Objetivo y alcance

Mejorar la legibilidad de la ficha en la pantalla de 960 × 544 de PS Vita, manteniendo el catálogo visible, la identidad visual y las funcionalidades existentes. La ficha permanece **a la derecha** y se amplía hacia la izquierda; no se intercambian los paneles. El catálogo se reduce a una lista compacta a la izquierda. Sustituir las capturas verticales por un carrusel manual y un visor modal ampliado, no una pantalla completa.

Se conserva la lógica de descarga, instalación, actualización, cola, recuperación, ZIP guardados, plugins, solicitudes de datos, administrador de almacenamiento, QR, favoritos, búsqueda y filtros. No se cambia la arquitectura de catálogos, las fuentes de datos ni los JSON generados. No se añade una dependencia ni se publica una versión por este documento.

## 2. Línea base: interfaz anterior comprobada en main

Fuente principal: [full_catalog_screen.cpp](../Client%20PSVitaAlive/source/ui/full_catalog_screen.cpp), blob Git `50f4a6f832a93bb042f783584b57d46704d3572b` leído el 2026-11-30 (identificador de contenido, no SHA de commit). Dimensiones globales: [ui_types.hpp](../Client%20PSVitaAlive/include/ui/ui_types.hpp). Las referencias de línea siguientes corresponden a ese blob y pueden desplazarse posteriormente.

### 2.1 Distribución y navegación

- Pantalla 960 × 544; header global 52 px; tabs 36 px; footer 54 px. El área central nominal es 402 px de alto (544 − 52 − 36 − 54).
- Catálogo completo: cuadrícula de tres columnas, tarjetas de 136 px de alto. No se rediseña esta pantalla.
- Detalle dividido: catálogo izquierdo 480 px, ficha derecha 480 px. `drawSplitDetail()` usa `SCREEN_W/2`; `drawOpeningDetail()` y `drawClosingDetail()` interpolan hasta ese ancho con duración de 340 ms. Véase línea 12803.
- Lista dividida: una columna de tarjetas de 118 px, con icono de 64 px; comparte `drawCatalogCard()` con el catálogo completo (9499 ss.). Muestra nombre, autor, estado, versión/fecha, tamaño e indicadores contextuales según datos disponibles.
- Encabezado fijo de 108 px, icono de 72 px, nombre, autor, versión/fecha o estado, badge de instalación y versión local, botones Select links/Exit link mode y Desinstalar o Solicitar datos cuando proceda. Aviso contextual de Game Files faltantes. Algunas posiciones de badge y botón coinciden en el sector superior derecho (10264–10372); esto constituye un riesgo geométrico, no una incidencia de hardware medida.
- Cuerpo con scroll independiente: acciones primarias, ZIP guardados, QR web y grupos de enlaces; descripción breve, descripción larga, capturas, requisitos, información adicional (Title ID, versión, instalación, fecha, categoría, subcategoría, tamaño, estado), changelog. Las secciones vacías de texto no se dibujan. Véanse 9949–10261.
- X sobre el detalle sin modo de enlaces llama a `enterLinkNavigation()`; X en dicho modo confirma el enlace enfocado. Círculo sale del modo y restaura el scroll anterior; fuera de ese modo cierra la ficha. Izquierda retorna al catálogo; derecha/X desde la lista activa el detalle; arriba/abajo navegan o desplazan según contexto. Triángulo ya abre el administrador de desinstalación para Homebrew elegible instalado, y NO es necesario para seleccionar enlaces en el código actual (7943–7959). En el catálogo completo Triángulo sigue siendo búsqueda.
- Toque: el botón Select links entra/sale del modo; tocar una fila de enlace selecciona/activa conforme al modo actual. El gesto vertical se asigna por `touchStartX_ >= SCREEN_W/2`. El área de toque del icono superior puede cerrar el detalle. Los botones de desinstalación y solicitud reutilizan los flujos existentes. Véanse 6310–6346 y 6488–6640.

Boceto estructural anterior (no captura real):

```text
┌──────────────────────────────────────────────────────────────┐
│ Header, búsqueda, filtros, pestañas                          │
├──────────────────────────────┬───────────────────────────────┤
│ CATÁLOGO (480 px)            │ DETALLE (480 px)              │
│ [Icono] Nombre / autor       │ Icono / nombre / versión      │
│         Estado / metadatos   │ Select links / acción         │
│ [Icono] Otra aplicación      ├───────────────────────────────┤
│ [Icono] Otra aplicación      │ Acciones / enlaces / QR       │
│                              │ Descripciones                 │
│ Scroll independiente         │ Captura 1                     │
│                              │ Captura 2 ... (scroll)        │
├──────────────────────────────┴───────────────────────────────┤
│ Footer / controles / UX0                                     │
└──────────────────────────────────────────────────────────────┘
```

### 2.2 Capturas y rendimiento actuales

- Hasta cinco capturas, una debajo de otra. Cada fila reserva 250 px (`SCREENSHOT_ROW_H`); el rectángulo de imagen tiene 232 px de alto y ancho interior `panelWidth - 36`. La altura de la sección crece linealmente con el número de capturas.
- `detailScreenshotContentOffset()` (8188–8208) comparte con el dibujo la posición de la primera captura, derivada del layout de acciones, enlaces, ZIP guardados, QR y descripciones ajustadas al ancho. Se corrigió anteriormente una discrepancia que expulsaba capturas todavía visibles; no reintroducir estimaciones duplicadas.
- `prepareVisibleTextures()` (8303 ss., especialmente 8495–8548) calcula qué capturas intersectan el área visible, incluidas las parcialmente visibles, sincroniza solicitudes y residencia y prepara las texturas con la misma lista. `releaseScreenshotTextures()` y `releaseTexturesNotIn()` liberan capturas mediante el mecanismo diferido de texturas; los iconos conservan su LRU.
- Límites actuales: 18 texturas de iconos y 6 de capturas; modo protegido de cola: 9 y 2 respectivamente (1229–1230, 3652). `kLoadsPerFrame = 1`; `navigationBusy` impide preparar texturas durante navegación/desplazamiento o transiciones. Mantener estos presupuestos y la caché en almacenamiento, diferenciándola de la residencia en RAM/GPU.
- No se identificó un visor ampliado de capturas en el flujo actual revisado.

### 2.3 Tipografía actual y referencia real

Escalas relativas del renderizador, no tamaños absolutos en píxeles. `drawDetailPanel()`, `drawDetailLinks()`, `drawDetailContent()`, `wrapDetailLines()` (4661–4692) y `drawQueueScreen()` (13612 ss.).

| Elemento | Ficha actual | Ficha propuesta |
| --- | ---: | ---: |
| Nombre de aplicación | 1.00 | 1.25 |
| Autor | 0.80 | 0.95 |
| Versión / fecha | 0.70 | 0.90 |
| Títulos de sección | 0.72 (enlaces 0.76) | 1.00 |
| Descripción / requisitos / changelog | 0.68 | 0.92 |
| Título de enlace | 0.80 | 1.00 |
| Etiqueta de metadato | 0.64 | 0.85–0.90 |
| Valor de metadato | 0.68 | 0.90 |
| Versión local en header | 0.48 | 0.85 |
| Desinstalar | 0.65 | 0.95 |

El gestor de descargas es la referencia aprobada de legibilidad: nombres 1.22 en filas y 1.30 en detalle, información secundaria habitual 0.92–1.00; no copiar literalmente sus tamaños de títulos, métricas ni su distribución de pantalla completa. El incremento de descripción de 0.68 a 0.92 equivale a ~35 % de escala, no una medición física de legibilidad.

## 3. Diseño nuevo acordado

### 3.1 Layout 25/75

| Elemento | Anterior | Objetivo inicial |
| --- | ---: | ---: |
| Catálogo izquierdo | 480 px | 240 px |
| Detalle derecho | 480 px | 720 px |
| Tarjeta del catálogo completo | 136 px | 136 px (sin cambios) |
| Tarjeta del catálogo dividido | 118 px | 58–64 px |
| Encabezado fijo de ficha | 108 px | 124 px |
| Separación vertical de líneas | 24 px | 29 px |
| Encabezado de sección | 30 px | 36 px |
| Fila de enlace | 46 px | 56 px |
| Fila de metadatos | 28 px | 34 px |
| Separación de secciones | 16 px | 20 px |

El panel derecho gana 240 px (+50 % de ancho nominal). Mantener cabecera global, pestañas, footer y estilos aprobados. El catálogo de la izquierda debe tener un renderer compacto propio (nombre sugerido: `drawCompactCatalogCard`), con icono de alrededor de 40–48 px, nombre legible y estados prioritarios: instalado/actualización, cola, Game/Data Files según correspondan. Evitar recargarlo con autor, tamaño, fecha y descripción: permanecen disponibles en la ficha. Diferenciar aplicación seleccionada de panel con foco; no mostrar un foco falso en el catálogo cuando el detalle recibe las acciones. Evitar que badges largos tapen el nombre; usar iconos existentes y truncado por ancho real.

```text
┌──────────────────────────────────────────────────────────────┐
│ Header, búsqueda, filtros, pestañas (sin cambios funcionales)│
├──────────────┬───────────────────────────────────────────────┤
│ CATÁLOGO 25% │ DETALLE 75%                                    │
│ 240 px       │ 720 px                                        │
│ [i] App A    │ [Icono] Nombre grande         [INSTALADO]      │
│ [i] App B ✓  │ Autor / versión / fecha       [△ Desinstalar]  │
│ [i] App C    ├───────────────────────────────────────────────┤
│ [i] App D    │ ACCIONES / DESCARGAS                           │
│ [i] App E    │ Enlaces legibles, estados, tamaños y acciones  │
│ [i] App F    │ DESCRIPCIÓN / CAPTURAS / REQUISITOS / INFO ... │
│ Scroll       │ Scroll independiente                          │
├──────────────┴───────────────────────────────────────────────┤
│ Footer / ayuda contextual / UX0                              │
└──────────────────────────────────────────────────────────────┘
```

### 3.2 Encabezado y contenido

- Icono inicial 80–88 px (ajustable). Nombre destacado, autor(es), versión y fecha de publicación legibles, estado de instalación diferenciado del estado del catálogo. Versión local cuando se conoce; no inventarla. Reservar columna de acción separada de los badges. Mantener el aviso contextual de Game Files faltantes.
- **Eliminar el botón Select links / Exit link mode** del encabezado, su hitbox y las indicaciones obsoletas de selección mediante Triángulo. No eliminar `linkNavigation`, `linkFocus`, ni los handlers de selección/confirmación mediante X y toque.
- Acción contextual Desinstalar donde corresponde, usando `openInstalledDataMenu(false, titleId)`; mantener protecciones del administrador, opciones reales de APP/datos, confirmaciones, estados de instalación desconocida y actualización. No ofrecer autodesinstalación de PSVitaAlive (`PSVAS1178`), ni extender sin revisión a otros catálogos. Conservar las reglas de seguridad y cola.
- Solicitar datos cuando `itemEligibleForDataRequest()` lo permita; mantener el flujo y su atajo existentes. Respetar prioridad actual de acciones (desinstalación elegible antes de solicitud en header); si no hay una acción aplicable, dejar espacio limpio. No introducir un botón decorativo ni un nuevo instalador.
- Orden propuesto: instalación/descargas y acciones existentes (Install All, ZIP guardados, QR, enlaces por grupos, incluidos Game/Data Files), descripción breve y larga, capturas, requisitos, metadatos y changelog. Se mantiene inicialmente el orden del código para reducir regresiones; la posibilidad de colocar changelog antes de metadatos es un ajuste visual no decidido. Mantener TODOS los datos y acciones que ya se muestran. Dos columnas de metadatos solo si caben con fuentes/idiomas largos; volver a una columna cuando sea necesario.
- Mayor contraste usando tokens del tema actual, sin fijar el verde para todos los temas. Reutilizar sprites, nine-slice, botones, paneles, focus, iconos y fuentes existentes. No añadir desenfoques, atlas duplicados ni efectos costosos.

### 3.3 Tipografía y accesibilidad

Usar la columna propuesta de §2.3 y alturas de §3.1 como base de implementación, no como medidas finales. Priorizar textos informativos con escalas ~0.85–1.00 y título 1.25; no aplicar una subida global a otras pantallas. Respetar la escala de fuente configurable, fuente personalizada, idiomas empaquetados y fallback actual. Medir con `uiTextWidth` y las funciones de texto vigentes; no cortar por cantidad fija de caracteres en párrafos. Ajustar saltos de línea reales, interlineado y baseline; permitir varias líneas antes que reducir la fuente del cuerpo. Marquee solo en campos de una línea cuando sea necesario. Verificar contraste, nombres largos, varios autores, caracteres acentuados y traducciones largas. Nunca confundir el tamaño del texto con el del icono.

## 4. Carrusel horizontal (sustituye la galería vertical)

**Requisito aprobado:** una sola captura visible a la vez, sin rotación automática. Flechas, puntos indicadores y contador actual/total; cambio manual en ambos sentidos mediante mando y toque. Conservar el orden original y máximo de cinco capturas.

```text
  CAPTURAS                                         2 / 5
  ┌────────────────────────────────────────────────────┐
  │        ┌─────────────────────────────────┐         │
  │   ‹    │          Captura actual         │    ›    │
  │        └─────────────────────────────────┘         │
  │                  ○ ● ○ ○ ○                         │
  │                 X Ampliar                          │
  └────────────────────────────────────────────────────┘
```

- Sin imágenes: omitir sección. Una imagen: mostrar imagen y acción de ampliación, sin flechas ni navegación innecesaria. Dos a cinco: mostrar indicadores; en extremos, detenerse (sin wrap-around inicialmente). No cambiar orden ni índice por un temporizador.
- Área estable inicial 384 × 216 px para la imagen, centrada en panel, con altura calculada del bloque incluyendo título, puntos y márgenes. Ajustar al viewport real, no exigir que todas las indicaciones quepan en una sola posición de scroll. Conservar relación de aspecto mediante contain; si imagen vertical/cuadrada, bandas neutras. Placeholder de idénticas dimensiones; una carga o error no cambia altura de ficha.
- Al avanzar, imagen actual sale a izquierda y siguiente entra desde derecha; al retroceder, inverso. 200–250 ms iniciales, clipping dentro del carrusel. Dos texturas como máximo durante la transición, sin copias. Si imagen destino no está preparada, conservar imagen actual o placeholder y resolver sin bloquear; no animar contra una textura liberada.
- Al cambiar de aplicación, cerrar/resetear estado de visor, índice a cero, animación y gestos cancelados; liberar capturas anteriores siguiendo la política actual. Al salir del carrusel conservando la misma app, mantener índice. No cargar capturas fuera del área visible salvo las estrictamente necesarias para una transición/visor activo.

## 5. Visor ampliado modal (no pantalla completa)

- X sobre el carrusel enfocado o toque de la imagen abre el visor. Ventana flotante centrada, marco redondeado, fondo de la ficha y catálogo visible pero oscurecido, sin desenfoque.
- Referencia aprobada: modal 820 × 520 px, área máxima de imagen 780 × 438 px, radio visual 12–15 px, fondo oscurecido ~70–75 %. Los 12 px de margen vertical de esa referencia son estrechos: validar en hardware y reducir altura si hace falta para preservar separación visible y controles. No ocupar los 960 × 544 completos.
- Encabezado con nombre de aplicación y contador, imagen sin deformar/recortar, pie con Círculo cerrar, izquierda/derecha cambiar e indicadores. Reutilizar sprites y colores actuales. El marco debe ser redondeado; clipping seguro de imagen dentro del área, sin máscaras costosas si el renderer actual no las soporta.
- Animación: la misma textura aumenta desde el rectángulo visible de la captura hacia su rectángulo final; marco y oscurecimiento aparecen progresivamente. Apertura ~280 ms; cierre inverso ~250 ms. Si la captura está parcialmente visible, primero asegurar un origen de animación coherente (rectángulo visible o scroll ajustado); no dibujar fuera del panel. Conservar índice y scroll al cerrar, incluso si se cambió de imagen dentro del visor.
- Visor posee el foco y la entrada de forma exclusiva: no activar enlaces, selección de catálogo, desinstalación o scroll inferior mientras está abierto/animándose. Izquierda/derecha y swipe cambian captura sin cerrar; Círculo cierra solo el visor. Los toques sobre controles no se propagan a la ficha. Toque fuera no ejecuta ninguna acción destructiva. No forzar una carga síncrona de resolución original: verificar primero la calidad y dimensiones que ya entrega ImageCache; usar la misma textura y conservar los límites de recursos.

```text
        Fondo: ficha y catálogo oscurecidos
       ╭──────────────────────────────────────╮
       │ Nombre · Capturas               2/5  │
       │  ┌────────────────────────────────┐  │
       │  │        Imagen ampliada         │  │
       │  │        sin deformación         │  │
       │  └────────────────────────────────┘  │
       │ ○ Cerrar      ○ ● ○ ○ ○     ← →      │
       ╰──────────────────────────────────────╯
```

## 6. Navegación y propiedad de foco

Mantener el sistema global de entrada por flancos y la política documentada en [CONTROLLER_INPUT_POLICY_20261126.md](CONTROLLER_INPUT_POLICY_20261126.md). No crear historial independiente de botones para el visor ni repetir X/Círculo/Triángulo al mantenerlos o al cambiar de pantalla.

| Contexto | X | Círculo | Izq./der. | Arriba/abajo |
| --- | --- | --- | --- | --- |
| Catálogo completo | Abrir ficha | Comportamiento actual | Cuadrícula | Cuadrícula |
| Catálogo compacto | Activar detalle | Cerrar ficha | Derecha activa ficha | Selección de app |
| Detalle normal | Entrar en enlaces (actual) | Cerrar ficha | Izquierda vuelve al catálogo | Scroll |
| Modo enlaces | Confirmar acción | Salir y restaurar scroll | Mantener reglas existentes | Elegir enlace |
| Carrusel enfocado | Ampliar | Salir del foco del carrusel | Cambiar imagen | Continuar scroll |
| Visor ampliado | Sin acción adicional | Cerrar visor | Cambiar imagen | Sin acción |
 
Triángulo en detalle normal: desinstalación elegible (actual); en catálogo completo: búsqueda (actual). Cuadrado: conservar filtros y solicitud contextual de datos. Mantener demás atajos y focus de header/footer. Durante el visor no procesar acciones de fondo. Cuando se alcance la sección de capturas mediante scroll vertical, permitir foco contextual con borde visible; al continuar arriba/abajo liberar ese foco. No activar foco solo porque una pequeña parte del carrusel aparece en el borde: definir umbral consistente y testear. Círculo o desplazamiento vertical permiten salir del carrusel para volver al catálogo con izquierda. Esta política de foco es una propuesta técnica que requiere prueba física; no secuestrar el control horizontal fuera del carrusel. Para touch, fijar eje dominante tras umbral de gesto: horizontal dentro de la galería cambia imagen, vertical conserva scroll de ficha; tap abre imagen o activa flecha/punto, nunca tap después de swipe.

## 7. Carga y residencia de imágenes

Reutilizar `ImageCache`, `prepareImageTexture`, sincronización de red, LRU, placeholders y liberación diferida. No decodificar PNG/JPEG ni efectuar I/O de red/disco pesado en el camino de dibujo. No invalidar el cache de iconos ni alterar la protección de la cola. Distinguir textura preparada de archivo cacheado en disco.

| Situación | Objetivo de residencia de capturas |
| --- | --- |
| Sección fuera del viewport, sin visor/transición | 0 |
| Visible y estable | Actual y hasta dos vecinas (1–3) |
| Slide | Actual y destino; vecinos solo dentro del presupuesto |
| Visor | Actual y hasta dos vecinas, mismo conjunto compartido |
| Cola protegida | Máximo 2, actual y destino/vecina prioritaria |
| Cambio de app o cierre de ficha | Liberar las anteriores de forma segura |

Los límites actuales globales no se elevan. Si hay presión de memoria, priorizar visible y destino, degradar precarga; no expulsar textura que todavía se dibuja o utiliza una transición. Priorizar imagen seleccionada ante iconos laterales cuando el visor está abierto; sin superar el presupuesto de preparación vigente de una por frame ni saltar `navigationBusy` para cargas pesadas. Preparar destino antes del slide o al asentarse la navegación, evitando que una pausa durante animaciones produzca bloqueo circular. Mientras una captura no exista, mostrar placeholder/error recuperable; no reintentar red cada frame. El estado de red/cola actual sigue siendo autoridad. No afirmar RAM/FPS mejorados sin mediciones.

## 8. Plan técnico de implementación, directamente en main

1. Guardar esta línea base documental antes del código. Revisar nuevamente HEAD y cambios concurrentes antes de cada commit; preservar cambios ajenos y nunca hacer force push.
2. Centralizar geometría: helper compartido para paneles (240/720 estable; ancho interpolado al abrir/cerrar), márgenes, viewport, header, footer, tarjetas y hitboxes. Sustituir usos de `SCREEN_W/2` que representen split, no los de modales centrados no relacionados. Revisar `drawSplitDetail`, `drawOpeningDetail`, `drawClosingDetail`, `visibleRowsSplit`, `clampCatalogScroll`, `clampDetailScroll`, `detailLinkScrollLimit`, `moveLinkFocus`, `handleTouch`, `prepareVisibleTextures`.
3. Renderer de tarjeta compacta separado de `drawCatalogCard`; mantener geometría de filas, scroll visual y detección táctil coherentes, incluido borde/gap y filas parciales. Preservar índice seleccionado al abrir/cerrar y selección con filtros.
4. Centralizar tokens tipográficos y alturas. `wrapDetailLines` debe usar exactamente la escala del cuerpo dibujado (0.92 inicialmente), ancho interior y font scale efectivo; preservar caché acotada y invalidación cuando cambian fuente, escala, idioma o ancho. Evitar reconstruir layouts completos por frame; calcular durante transición de manera acotada y mantener medidas coherentes con el ancho real. Revisar baseline, clipping y alturas de links/QR/ZIP/metadata. Usar una única geometría de secciones para altura total, scroll, foco, dibujo, hit-testing y offset de capturas. No dejar cálculos de capturas como `count * SCREENSHOT_ROW_H`.
5. Reorganizar header con geometría compartida por dibujo/toque; retirar Select links y sus etiquetas obsoletas exclusivamente en este flujo. No eliminar cadenas compartidas que otros contextos necesiten. Añadir/actualizar traducciones de ayuda, carrusel y visor para idiomas actuales usando infraestructura i18n.
6. Crear estado pequeño de carrusel/visor: índice, índice anterior/destino, progreso/dirección de transición, foco, estado modal (cerrado/abriendo/abierto/cerrando), rectángulo origen y scroll a restaurar. Nombres exactos y módulo quedan a criterio de implementación; separar helpers de geometría/estado testeables del renderer.
7. Implementar dibujo, entrada modal prioritaria, swipe, preparación y liberación de capturas con los mismos rectángulos. Mantener scissor al terminar marquee/carrusel y restituir el viewport correcto; no liberar antes del consumo GPU. Reutilizar skin y no añadir framebuffer.
8. Compilar y ejecutar regresiones por fase en `.github/workflows/client-build.yml`. Integrar solo cambios coherentes y comprobados; si una fase falla, corregir antes de avanzar. Generar VPK de prueba tras la compilación válida; no subir release ni incrementar versión sin decisión separada del mantenedor.

Archivos previsibles: `Client PSVitaAlive/source/ui/full_catalog_screen.cpp`, `include/ui/full_catalog_screen.hpp`, `include/ui/ui_types.hpp`, helpers de layout/focus/cache bajo `include/ui/`, recursos de localización en `assets/lang/`, tests de UI/control y README de UI cuando exista implementación. No presupone que todos deban cambiar. Mantener `skin_renderer.hpp` y `image_cache.cpp` salvo ajustes estrictamente necesarios.

## 9. Validación y criterios de aceptación

### Automatizada / estática

- [ ] Geometría 240/720, anchos no negativos durante transiciones, catálogo completo intacto; hitboxes y clipping coinciden con dibujo.
- [ ] Scroll llega al último elemento en ficha y lista, incluidos filtros, textos largos, ZIP guardados, enlaces agrupados y cero capturas.
- [ ] Ajuste por ancho real y escala configurada; altura de texto, links, metadatos y carrusel calculada con mismos tokens que el renderer.
- [ ] Estados de galería con 0/1/2/5 imágenes, extremos, cambios rápidos, descarga/error de imagen, cambio de aplicación, visor y cierre.
- [ ] Propiedad exclusiva del input modal, una acción por pulsación física y no propagación de X/Círculo, preservando navegación continua de cruceta/stick y touch.
- [ ] Presupuesto de texturas normal/protegido, residencia de origen/destino, expulsión diferida y ausencia de requests de capturas invisibles.
- [ ] Regresiones de UI skin, detail wrap cache, navigation focus, controller button edges, storage layout y build VitaSDK; añadir pruebas de layout/carrusel donde proceda.

### Pruebas físicas antes de dar por aprobada la implementación

- [ ] Verificar legibilidad de nombre, descripción, requisitos, changelog, fecha, estados y enlaces a distancia de uso normal; comparar con gestor de descargas.
- [ ] Probar fuentes y escalas configurables, idiomas largos, temas claros/oscuros y acentos personalizados, textos extensos.
- [ ] Abrir/cerrar ficha, recorrer lista compacta y cambiar foco; mantener X y Círculo no debe abrir/cerrar varias pantallas. Probar botones físicos, stick, toque y scroll independientes.
- [ ] Probar Install All, descarga individual, Mirror/otros enlaces aplicables, QR, ZIP guardado, plugins, estados de cola, actualización, desinstalación con/sin datos, solicitud de datos y protección de la propia app. No ejecutar borrados involuntarios.
- [ ] Carrusel sin imágenes, una y varias; swipe ambos sentidos; apertura/cierre repetido del modal; cambiar imagen en modal y regresar al mismo índice/scroll; imágenes anchas, verticales, cuadradas, lentas o fallidas.
- [ ] Probar con cola descargando, instalando y modo protegido/espera, recuperación de cola, salida de protector OLED; observar fluidez, logs, RAM/GPU y latencia frente al cliente de referencia. No afirmar ausencia de tirones ni beneficios cuantitativos sin resultado.
- [ ] Confirmar no regresiones de otras pantallas ni del catálogo completo y validar build/VPK. Actualizar este documento con SHA, run, resultado de pruebas y ajustes reales cuando se implementen.

## 10. Decisiones y límites

Aprobado: 25/75 con detalle derecho, tarjetas compactas, tipografía basada en gestor de descargas, eliminar Select links, Desinstalar contextual, carrusel manual, ampliación modal redondeada con animaciones y reutilización de la caché. No se aprueba un visor que cubra literalmente toda la pantalla. Los valores numéricos de tipografía, márgenes, tamaño modal, tiempos, umbrales de foco y precarga son puntos iniciales propuestos; quedan sujetos a pruebas físicas. Bocetos de este documento son diagramas estructurales, no capturas ni evidencia de implementación.

Referencias complementarias: [UI redesign integration](UI_REDESIGN_INTEGRATION_20261124.md), [Controller input policy](CONTROLLER_INPUT_POLICY_20261126.md), [Image cache](IMAGE_CACHE.md), [Multilanguage](MULTILANGUAGE.md), [Download queue](DOWNLOAD_QUEUE_INTEGRATION_20261126.md), [Installed data manager](INSTALLED_DATA_MANAGER_IMPLEMENTATION_20261105.md). El código de la línea base prevalece sobre documentos históricos si hay discrepancias.

## 11. Implementación inicial — 2026-11-30 (Colombia)

- Commit [e662818](https://github.com/VegettoSan/PSVitaAlive/commit/e662818f2e9c8e378b1af71579461af918033f63): geometría 25/75, renderer compacto, encabezado y tipografía, carrusel y visor, input contextual, residencia de capturas y ocho idiomas; helper puro `include/ui/detail_expanded_layout.hpp` y prueba C++17 incorporada a CI.
- Commit [746cac7](https://github.com/VegettoSan/PSVitaAlive/commit/746cac78442bbb25aa62ddb2d61703740cdd7902): actualiza la regresión de gestos que exigía literalmente 480/480 y añade comprobaciones de geometría compartida, selección visible al abrir, truncado UTF-8 seguro, clipping de texto y transición del visor.
- Se han cambiado únicamente archivos de UI, localización, pruebas y workflow. No se cambian motores de descarga/instalación, datos del catálogo, versiones ni releases. Sin ramas nuevas.
- Geometría inicial del visor: 820 × 496, imagen máxima 744 × 418, margen superior/inferior 24 px. La captura se amplía con la misma textura y el marco se anima junto con el oscurecimiento. No se crea un framebuffer ni una copia de la textura.
- La caché existente normaliza capturas hasta 384 px de dimensión máxima (`SCREENSHOT_IMAGE_MAX_DIM`); se conserva de forma deliberada para no invalidar la caché ni incrementar memoria o trabajo del decodificador. El visor puede verse suave por la ampliación. Evaluar calidad en hardware antes de considerar un recurso de mayor resolución bajo demanda.
- El cuerpo usa escalas propuestas, alturas de línea/metadatos que crecen con el ajuste de fuente y cache de wrapping existente. Durante el slide del panel se evita rewrap de todo el cuerpo a cada ancho intermedio. La ficha se muestra completa al concluir la transición.
- [Build #1035](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46571543021): falló una aserción de cobertura UI que comparaba con `SCREEN_W / 2`; la nueva prueba de geometría/carrusel y las comprobaciones previas pasaron. El VPK no se generó en ese run.
- [Build #1036](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46571837850): completado correctamente (51 pasos); artefacto VPK generado. El mantenedor probó esta compilación en consola y reportó buena fluidez y aprobación del diseño principal, con observaciones visuales registradas en §12.

Pendiente de hardware: probar fuentes de 50–150 %, contraste de temas, nombres largos, scroll/foco del carrusel, toque/gestos, modal y navegación con cola activa; comparar fluidez y RAM/GPU con el VPK anterior. Si se detecta una regresión, corregir antes de publicar una release. El checklist de §9 sigue siendo el criterio de aceptación.

## 12. Pulido visual posterior a la prueba física del build #1036

El mantenedor confirmó que la interfaz 25/75 funciona con fluidez en la consola. Las fotos de prueba mostraron que los modales Pedir datos e Instalar todo y el teclado conservaban una escala/estética anterior; también faltaba claridad en los indicadores de botones. Esto valida la experiencia inicial observada, no una medición cuantitativa de RAM/FPS ni todos los casos del checklist.

- [eb59ec1](https://github.com/VegettoSan/PSVitaAlive/commit/eb59ec133693748d00ba5b7d56c2fd9b0074873a): confirmación Pedir datos de 820 × 412 px, confirmación Instalar todo de 880 × 496 px, acciones de ficha de 210 × 42 px, uso de sprites de controles y pulido visual del teclado con la misma geometría de teclas y mapeo. Las zonas táctiles de confirmación se comparten mediante DetailConfirmationLayout; otras fases del asistente conservan su layout. Triángulo desinstala y Cuadrado solicita datos; X confirma y Círculo cancela. Ajuste de ayudas del teclado en ocho idiomas (borrado físico por flanco; repetición únicamente con toque en Borrar).
- [3df6b7f](https://github.com/VegettoSan/PSVitaAlive/commit/3df6b7fec702d1ec3b4aa7745d1bce3fc9d83ea2): dibujo literal de texto de usuario y teclas X/O, ajuste de espacio de texto en modales y cobertura de regresión. No se agregan texturas ni dependencias; se reutilizan atlas, skin y caché de ajuste de textos.
- [Build #1037](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46577061475): cancelado; no es la compilación que debe usarse para validar el pulido final.
- [Build #1038](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46577158457): éxito, 51 pasos correctos, VPK generado en el commit `3df6b7fec702d1ec3b4aa7745d1bce3fc9d83ea2`. El mantenedor recibió el VPK y reportó que está instalándolo; aún no hay resultados de prueba física de esta compilación.
- Validación física pendiente: comprobar letras y contraste en ambos modales, indicadores reales, foco de teclas, símbolos/mayúsculas, entrada literal, toque, escalas de fuente, y fluidez de la cola. No se publica una release en esta fase.

### 12.1. Alcance y geometría implementada (referencia exacta del build #1038)

Fuente de verdad de esta revisión: commit `3df6b7fec702d1ec3b4aa7745d1bce3fc9d83ea2`, posterior al build #1036. Todas las coordenadas son píxeles lógicos en pantalla de 960 × 544; las escalas de fuente son factores del renderer, no tamaños absolutos.

| Componente | Build #1036 | Build #1038 |
| --- | --- | --- |
| Pedir datos | 560 × 280 | 820 × 412; origen (70, 66) |
| Cancelar / Enviar (Pedir datos) | 180 × 40 | 288 × 54 cada uno |
| Confirmación Instalar todo | 820 × 460 | 880 × 496; origen (40, 24) |
| Continuar / Cancelar (Instalar todo) | 240 × 50 | 280 × 56 cada uno |
| Acción contextual de ficha | 186 × 38 | 210 × 42 |
| Modal de teclado | 868 × 482 | 868 × 482 (geometría conservada) |
| Alto de tecla | 57 | 57 (sin cambio de hitbox) |

En `include/ui/detail_expanded_layout.hpp`, `DetailConfirmationLayout` declara rectángulos absolutos `{x,y,w,h}`:
- `requestCancel={174,400,288,54}`; `requestSend={498,400,288,54}`.
- `installContinue={68,444,280,56}`; `installCancel={612,444,280,56}`.
- `DetailExpandedLayout::action()`: ancho 210, alto 42, desplazamiento vertical 59 y margen derecho 14. El área termina antes de la franja de aviso Game Files.
- `DetailGalleryRect::contains()` comparte los límites semiabiertos de los rectángulos para los toques. Dibujar y detectar toque a partir de estas constantes, sin repetir coordenadas independientes.

### 12.2. Confirmaciones y controles

En `source/ui/full_catalog_screen.cpp`:
- `drawDataRequestConfirmOverlay()` usa `ui_dialog` con el fondo del tema, borde de foco y oscurecimiento alpha 180. Título escala inicial 1.20, cuerpo 0.92 y acciones 1.00 con sprites de 28 px. Línea divisoria bajo el título. Se preservan los textos localizados y el flujo de envío existente.
- `drawInstallAllOverlay()` cambia exclusivamente la geometría de la fase `InstallAllPhase::Confirm`. Título 1.30, nombre de app 1.15 con marquee y clipping, cuerpo 0.92, botones 1.04, ayuda 0.92 con sprites de 26 px. Se conservan variantes de confirmación para actualización de datos, actualización conjunta y aviso de primera instalación. Fases de selección de mirror, plugins, espacio insuficiente y resumen no se rediseñan en esta revisión.
- Ambas confirmaciones reutilizan `wrapDetailLines()` y su caché, con ancho de cuerpo igual al ancho de modal menos 64 px. El interlineado se limita mediante el número de líneas y el espacio disponible antes de acciones/ayudas. A escalas altas y traducciones largas esta compresión puede requerir ajustes físicos; no hay validación de solapamiento de glifos en consola aún.
- `drawDetailPanel()` utiliza `skin::hint()` con sprite de 27 px y escala inicial .95 para la acción contextual. Respeta los predicados existentes de disponibilidad, no añade otra vía de instalación/desinstalación. El texto de Solicitar datos contiene el token Cuadrado en su traducción; Desinstalar añade Triángulo.
- Pedir datos: X envía, Círculo cancela; toque solo en rectángulos correspondientes. Instalar todo: cruceta cambia foco, X activa la opción enfocada (incluido Cancelar), Círculo cancela. No cambiar la máquina de estados del asistente ni los handlers de confirmación física.
- Se reutilizan `skin::hint()`, `skin::action()`, `skin::controls_atlas`, `skin::surface()` y `skin::focus()`; no depender de que una PGF/TTF tenga los símbolos de PlayStation.

### 12.3. Teclado integrado: diseño y funcionamiento conservado

En `source/ui/search_keyboard.cpp`, solo se modifica la presentación de `SearchKeyboard::drawOverlay()` y se elimina el helper de centrado ya innecesario. No cambian `open()`, `rebuild()`, `addRow()`, `navigate()`, `activate()`, `update()`, `hitTest()` ni `takeResult()`.

- Panel: origen (46,34), 868 × 482; margen interior 22, separación horizontal 7, columna especial 91. Primera fila y=178, altura 57, separación vertical 9. Las mismas posiciones sirven para navegación y toque. Animación existente de 230 ms con desplazamiento vertical y compensación del hit-test, sin segundo swap.
- Fondo oscurecido con alpha máximo 190 (antes 145), ventana con `ui_dialog` y borde de acento del tema. Campo de texto de 59 px de alto, título 1.20, entrada 1.10, contador .85. Cursor dibujado como rectángulo de 2 × 31 px con parpadeo cada 500 ms; placeholder diferenciado mediante color dim.
- Teclas: sprite `ui_card` del catálogo, rellenos surface/surface2, línea inferior para normales, foco destacado con anillo y marca superior. Letras 1.12 (antes .89), especiales .90 (antes .75); ajuste por ancho. Shift activo y acción de confirmación usan el acento. Los glifos existentes de shift/borrar/cancelar/confirmar se dibujan a 25 px con etiqueta localizada debajo (.65 inicial). Espacio y Más conservan sus acciones y muestran texto.
- **Separación entre texto literal y ayudas de controles:** la entrada y las letras (incluidas X/O) se dibujan con `uiDrawText()`, nunca con el analizador de tokens de `skin::hint()`. El campo usa clipping y la vista previa se limita a los últimos 120 bytes respetando límites UTF-8; no cambia el límite de caracteres de la entrada completa.
- Ayudas superior e inferior con sprites de 23 px y escalas .82/.85; `KEYBOARD_TOUCH_HINT` se actualiza en los ocho archivos `assets/lang/*.lang` para reflejar el mapeo existente. No se añaden idiomas ni se cambia la distribución QWERTY, la página de símbolos o el texto introducido.
- Mando: cruceta/stick navega; X activa tecla; Cuadrado borra una vez por pulsación; Start confirma; Círculo cancela; Triángulo alterna números/símbolos; L alterna mayúsculas. Borrar mantenido repite únicamente en la tecla táctil. No reintroducir repetición física de X/Círculo/Cuadrado.
- Teclado compartido por búsqueda y otras entradas: comprobar también formularios y rutas ZIP. No alterar la lógica de almacenamiento, validación ni envío de los textos.

### 12.4. Rendimiento y límites del cambio

La revisión no modifica el carrusel, visor, residencia de imágenes, ImageCache, cola de descargas ni instalador. Mantiene el límite de texturas del build #1036 y reutiliza los atlas existentes; no incorpora recursos de imagen, dependencias, framebuffers, desenfoque o decodificación adicional. Sí añade operaciones de dibujo y medición de texto para mejorar el teclado y los modales; su coste real en hardware debe medirse/observarse, no se garantiza un FPS concreto. El buen rendimiento reportado corresponde al build #1036.

Archivos modificados en el pulido: dos fuentes UI (`full_catalog_screen.cpp`, `search_keyboard.cpp`), helper de geometría, ocho paquetes de idioma y dos pruebas. Sin cambios a JSON del catálogo, versión del cliente o Release.

### 12.5. Evidencia de CI y trazabilidad del VPK

| Build | Commit de código | Resultado |
| --- | --- | --- |
| [#1036](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46571837850) | `746cac7` | Éxito; prueba física inicial favorable |
| [#1037](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46577061475) | `eb59ec1` | Cancelado; sustituido por la revisión final |
| [#1038](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46577158457) | `3df6b7f` | Éxito; 51/51 pasos |

Artefacto final: [PSVitaAlive-ui-redesign-3df6b7fec702d1ec3b4aa7745d1bce3fc9d83ea2](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46577158457/artifacts/15453845355), ID 15453845355; ZIP de 10373766 bytes. Contiene el VPK de prueba, entregado como `PSVitaAlive-build-1038.vpk`. No confundir el artefacto CI (temporal) con una Release pública. La compilación usa el workflow existente con VitaSDK, no un APK.

Cobertura añadida: `tests/test_detail_expanded_layout.cpp` comprueba dimensiones de acción, posición antes del aviso, contención de botones en modales y separación horizontal; mantiene pruebas de 25/75 y estado del carrusel. `tests/test_ui_skin_coverage.py` verifica el uso de rectángulos compartidos, renderer de teclas y que el campo literal no utilice el parser de controles. Son pruebas geométricas y comprobaciones de fuente, no pruebas visuales ni medición de FPS.

### 12.6. Checklist físico del VPK #1038

- [ ] Pedir datos: texto legible, ventana y botones proporcionados, sprites X/Círculo visibles, cancelar sin enviar, toque dentro de cada botón y sin propagación al catálogo.
- [ ] Instalar todo: título, nombre largo, instrucciones, revisión de datos y ayuda legibles; foco, X/Círculo y toque correctos. Confirmar que las fases siguientes y la advertencia de espacio siguen intactas.
- [ ] Ficha: Triángulo Desinstalar y Cuadrado Pedir datos visibles y coherentes con estado/eligibilidad; comprobar acciones sin ejecutar borrados o solicitudes involuntarias.
- [ ] Teclado: contraste de teclas, foco, cursor, contador, letras X/O en ambos casos, Shift, números, Más, espacio, borrar, cancelar, confirmar; mando, stick, toque y repetición de borrado táctil.
- [ ] Probar el teclado fuera de búsqueda (formularios, rutas ZIP), texto largo, idiomas, fuentes personalizadas y escalas 50/100/150 %; comprobar que las ayudas no resulten ilegibles ni se recorten.
- [ ] Repetir scroll, carrusel y visor del build #1036 con cola activa; comparar fluidez y, si aparecen tirones, revisar logs de UI, RAM/GPU y descargas. No publicar Release hasta aprobación física.

**Estado actual:** el mantenedor está instalando el build #1038. No se han recibido todavía observaciones de esta prueba. Esta actualización es exclusivamente documental; no modifica código ni vuelve a compilar.

## 13. Estado compacto de Game Files (ajuste posterior al build #1038)

El mantenedor aprobó el pulido de la interfaz y observó que la franja ámbar de 20 px era demasiado pequeña. Se acordó retirar esa franja y reutilizar el indicador de estado de instalación del encabezado, con la misma geometría, escala .85, marquee y estilo ya usados para los estados normales. No aumentar el alto de la ficha, cambiar la condición de aparición ni añadir un aviso adicional. Texto español: **Instala Game Files** (instrucción breve; evita sugerir que no existen archivos descargables). Se actualiza la misma clave `GAME_FILES_MISSING_NOTICE` en los ocho idiomas existentes.

Orden de prioridad en `drawDetailPanel()`: trabajo activo de cola (comportamiento vigente) → actualización de app o datos → aviso existente de Game Files → estado instalado normal/desconocido → no instalado. La actualización tiene prioridad sobre el aviso. Se mantiene `detailNeedsGameFilesNotice()` y su política de caché y lectura protegida; `missingInstalledGameFiles()` continúa exigiendo app instalada y metadatos de rutas válidas de Game Files, y no infiere ausencia cuando no hay rutas conocidas o existe una ruta alternativa válida. No cambia el botón Pedir datos ni su elegibilidad. No se añade comprobación de disco ni se cambia el listado compacto. Se omite la comprobación del aviso cuando un estado de mayor prioridad ya ocupa el indicador.

El aviso deja de consumir una franja visible debajo del encabezado; la altura fija de 124 px se conserva deliberadamente para evitar alterar scroll, hitboxes o la geometría de la galería. El nombre, autor, versión local y Desinstalar permanecen en su sitio. Se añade una regresión de fuente para verificar prioridad, clave única, escala existente, ausencia de la franja y traducciones. La política de detección mantiene sus pruebas existentes. Pendiente de CI y prueba física: verificar estado ámbar legible, actualizaciones de app/datos, cola, instalado normal, no instalado y archivos con rutas desconocidas; comprobar las traducciones largas con marquee. No se cambia versión ni se publica Release.

### 13.1. Aclaración del mensaje de estado

A petición del mantenedor, sustituir «Instala Game Files» por **«Game Files disponibles - instala abajo»**. La redacción confirma disponibilidad en el catálogo y orienta hacia los enlaces inferiores, diferenciándola de la instalación local pendiente. La primera parte del mensaje comunica disponibilidad incluso mientras el marquee presenta el resto. Se actualizan las ocho traducciones de la misma clave; no se cambia el renderer, la altura, la escala, el predicado de detección, las rutas, las acciones ni la prioridad de cola/actualizaciones. No se afirma que los servidores de descarga estén operativos en tiempo real: la disponibilidad se refiere a los enlaces registrados. Pendiente de verificar lectura del marquee en consola y compilación de esta revisión.

## 14. Carrusel apilado de capturas — 2026-12-01

El mantenedor confirma que el diseño 25/75 y los cambios anteriores probados le funcionan bien. Se acuerda aprovechar los márgenes de la galería mediante cartas parcialmente superpuestas, no miniaturas independientes. Esta sección sustituye únicamente el comportamiento visual de §4 y la transición entre imágenes del visor de §5. La ficha conserva 240/720 px, su scroll, cabecera, pie y funciones existentes.

- Cero capturas: sección omitida; una: captura única centrada, sin cartas ficticias ni flechas. Se conserva 384 × 216 px porque la altura limita una captura 16:9. Dos: una carta real detrás a la izquierda o derecha según índice; tres a cinco: anterior/siguiente cuando existen, sin duplicarlas ni envolver los extremos.
- Principal al 100 %, laterales al 84 %, centros desplazados ±132 px, oscurecimiento máximo 100/255, borde neutro y foco del tema en la carta delantera. Render de atrás hacia delante, clipping del panel y área táctil ampliada ±152 px; contador, puntos, ampliación y navegación existentes. El viewport, altura del bloque y cálculo de residencia no cambian.
- Transición manual adyacente de 230 ms con easing existente: la carta saliente se desplaza y reduce; la entrante avanza y crece; se cambia orden de dibujo a mitad del movimiento. El nuevo vecino aparece desde detrás. Saltos no adyacentes por puntos e imágenes dentro del visor ampliado cambian directamente; apertura/cierre modal conservan sus animaciones y el índice. No hay rotación automática.
- Se reutiliza `DetailGalleryState::resident()`: máximo tres capturas y dos con cola protegida; se omite la carta no residente en ese modo, sin elevar el presupuesto. Sin copias, descargas síncronas, texturas extra, shaders, dependencias, modificaciones de catálogos ni publicación de Release. Las capturas aún no cargadas usan el placeholder existente. Se conservan límites globales y preparación de texturas por frame.
- Pruebas de geometría, solapamiento, límites, toque, una/dos capturas, saltos y modal ampliado en `tests/test_detail_expanded_layout.cpp`. Validación funcional general aceptada por el mantenedor en el build #1043; los casos individuales (0/1/2/3/5 imágenes, extremos, cambio rápido, gesto horizontal y scroll vertical, toque lateral, cambio de aplicación, ampliar/cerrar, tema/fuente, cola activa y texturas lentas) permanecen como matriz de regresión, sin atribuir resultados individuales no comunicados. Véase §15.

### 14.1. Carga durante descargas

Tras la prueba del carrusel, el mantenedor reportó que las capturas no aparecían con la cola activa. La causa era la política previa de solo iconos, no la geometría del carrusel. Se amplía la admisión de capturas visibles exclusivamente durante la transferencia ordinaria de la cola, reutilizando ImageCache, sin ampliar el límite protegido de dos capturas ni el de nueve iconos. La carga queda diferida durante navegación rápida y no se inicia durante instalación, extracción, verificación, recuperación, pausa o teclado abierto. Las texturas residentes se conservan según las reglas existentes. Nuevo upload de captura espaciado 350 ms durante cola activa. Ver [IMAGE_CACHE.md](IMAGE_CACHE.md) para detalles y §15 para la aceptación funcional y límites de evidencia. No se cambia la versión ni se solicita una nueva Release.

## 15. Referencia técnica vigente y cierre de validación (2026-12-01)

**Estado:** implementación estable aceptada para el flujo probado por el mantenedor; no es una nueva Release ni certificación exhaustiva. Tras recibir `PSVitaAlive-build-1043.vpk`, el mantenedor confirmó «Super, quedó genial» y solicitó consolidar la documentación técnica. Es una aceptación cualitativa en consola física, sin logs, FPS, RAM, tasas HTTP ni matriz de casos individuales aportados en esta prueba.

### 15.1. Contrato de comportamiento

| Elemento | Implementación vigente |
| --- | --- |
| Ficha | Catálogo compacto 240 px, detalle 720 px; pantalla 960 × 544, scroll independiente, cabecera 124 px |
| Galería | 0 omite sección; 1 imagen centrada; 2 una vecina real; 3–5 anterior/actual/siguiente disponibles; extremos sin wrap ni duplicados |
| Geometría | Frente hasta 384 × 216 px, vecinos 84 %, desplazamiento ±132 px, área táctil ±152 px, oscuridad máxima 100/255 |
| Animación | 230 ms, easing y orden de capas; salto no adyacente directo; modal sin cartas, cambio directo y apertura/cierre 280/250 ms |
| Entrada | Cruceta y toque/swipe, puntos, foco contextual, X amplía, Círculo cierra modal; conservar índice/scroll; cambio de app resetea galería |
| Residencia | Hasta 3 capturas de galería normalmente / 2 en cola protegida; LRU app 18/9; techo global de capturas 6/2; liberar fuera del keep set |
| Imágenes | 128 px iconos, 384 px capturas (lado máximo); aspect ratio, cache v3, worker compartido y handoff RGBA; GPU solo en UI |
| Cola | Solo nueva captura visible durante transferencia ordinaria Downloading, sin recuperación/pausa/teclado; fases pesadas conservan residentes y política anterior de iconos locales |
| Presupuesto | Una subida GPU por frame; cooldown independiente de capturas 350 ms durante cola protegida; navegación/scroll/transición difieren carga; sin worker, buffer o dependencia extra |

### 15.2. Fuentes y trazabilidad

- `include/ui/detail_expanded_layout.hpp`: geometría, estado, selección, residencia, tiempos; `source/ui/full_catalog_screen.cpp`: dibujo, foco, gesto, preparación y subida GPU; `include/ui/queue_image_policy.hpp`: predicado compartido; `source/ui/image_cache.cpp` y `source/main.cpp`: worker y política por fase. Rutas relativas a `Client PSVitaAlive/`.
- [2d56088](https://github.com/VegettoSan/PSVitaAlive/commit/2d5608871c1f296b14621e054e8254e1f11fcf2d): carrusel apilado; [build #1041](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46584194524), 51 pasos exitosos. La prueba posterior detectó la restricción de capturas durante cola.
- [bdcc275](https://github.com/VegettoSan/PSVitaAlive/commit/bdcc275aa82270be8f9cdf210bd589cf53e05f18): capturas durante transferencia. [Build #1042](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46587470457) falló por una aserción textual antigua de `test_ui_skin_coverage.py`; las pruebas nuevas de galería y worker pasaron. Sin VPK de ese build.
- [87c4332](https://github.com/VegettoSan/PSVitaAlive/commit/87c4332f08028bc2ff2ea08dcbabcbac517bb8ac): actualización de la aserción para ambos temporizadores, sin alterar implementación. [build #1043](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46587571343): 51/51 pasos exitosos, VitaSDK y VPK; [artefacto CI 15458311459](https://github.com/VegettoSan/PSVitaAlive/actions/runs/46587571343/artifacts/15458311459) (ZIP 10 374 003 bytes, temporal). VPK de prueba entregado como `PSVitaAlive-build-1043.vpk` y aprobado por el mantenedor.
- Pruebas: `tests/test_detail_expanded_layout.cpp` (geometría, estado, 32 combinaciones de política); `tests/test_detail_screenshot_visibility.cpp` (viewport); `tests/test_update_image_performance.py` (admisión, poda, handoff y FIFO); `tests/test_ui_skin_coverage.py` (presupuesto GPU y pacing). No equivalen a pruebas físicas exhaustivas.

### 15.3. Mantenimiento y regresión

Conservar las protecciones de fases pesadas, el presupuesto de texturas, cancelación de trabajo obsoleto y prioridad de navegación. No habilitar indiscriminadamente capturas en extracción/verificación ni subir a tres en cola protegida sin una prueba específica de rendimiento. Comprobar en futuras revisiones los casos enumerados en §14, la caché fría/caliente, teclado, pausa/reanudación, recuperación, cambio a instalación y temas/idiomas; ante tirones recoger logs `[QueueUiPerf]` (icon_upload/screenshot_upload), tiempos de frame y datos de descarga. No marcar cada caso como ensayado sin evidencia. No cambiar versión, fuentes ni catálogos por este cierre documental.
