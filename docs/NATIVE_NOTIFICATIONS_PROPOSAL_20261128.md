# PSVitaAlive — Propuesta de notificaciones nativas del sistema

**Fecha:** 2026-11-28  
**Estado:** PROPUESTA PENDIENTE DE EVALUACIÓN / NO IMPLEMENTADA / SIN FECHA.  
**Decisión del mantenedor:** conservar la idea y las alternativas técnicas para una posible integración futura. No se ha decidido implementar la función. No iniciar desarrollo, instalar plugins, modificar el cliente, taiHEN, catálogos, workflows, APP_VER ni publicar releases por este documento. Cualquier reactivación requiere autorización explícita y validación por fases.

## 1. Objetivo y alcance

Utilizar las notificaciones nativas de PS Vita (LiveArea / indicador del sistema) para avisar del resultado real de las instalaciones realizadas por PSVitaAlive, especialmente cuando se procesa una cola larga. No se trata de reemplazar el historial, los avisos internos ni el sistema de recuperación existente.

Esta propuesta es independiente de las descargas con la tienda cerrada. No presupone un daemon residente, no promete transferencias en suspensión ni requiere servidores. Véase [investigación de descargas residentes](BACKGROUND_DOWNLOAD_DAEMON_RESEARCH_20261128.md), también aplazada.

## 2. Experiencia deseada (no validada en consola)

| Evento | Icono y nombre deseados | Mensaje ilustrativo | Destino al pulsar |
| --- | --- | --- | --- |
| Instalación completa y verificada | Aplicación instalada | Aplicación instalada correctamente. | Aplicación instalada, si el sistema permite lanzarla |
| Actualización completa y verificada | Aplicación actualizada | Aplicación actualizada correctamente. | Aplicación actualizada |
| Error definitivo de descarga | Aplicación afectada | No se pudo descargar. Consulta los detalles en PSVitaAlive. | PSVitaAlive, idealmente el detalle del trabajo |
| Error definitivo de instalación | Aplicación afectada | No se pudo completar la instalación. Consulta los detalles en PSVitaAlive. | PSVitaAlive, idealmente el historial o detalle del trabajo |
| Fin de una cola (opcional) | PSVitaAlive | Cola finalizada: 20 correctas y 1 fallida. | Gestor de descargas / historial |

Los textos son ejemplos, no cadenas finales. La personalización de icono, nombre, destino y argumentos es un objetivo sujeto a las capacidades reales de cada API y firmware. Si no puede abrirse directamente el destino, se aceptaría una notificación informativa con el icono de la tienda, previa decisión del mantenedor. No lanzar automáticamente aplicaciones ni sacar al usuario de su pantalla sin pulsación.

Eventos secundarios a evaluar: Game Files, plugins, interrupción definitiva y falta de espacio cuando requiera intervención. No notificar por defecto cada evento intermedio.

## 3. Alternativas técnicas

### A. API de VitaSDK: primera hipótesis a comprobar

Investigar `SceNotificationUtil` (cabecera `psp2/notificationutil.h`, inicialización y stub según VitaSDK utilizado). Las referencias incluyen `sceNotificationUtilSendNotification` y las funciones de progreso Begin/Update/Finish y limpieza de historial. No asumir que los permisos o comportamiento de un homebrew ordinario son idénticos a los de una aplicación oficial o un proceso de fondo.

La API de texto simple no expone directamente icono personalizado ni Title ID de destino. Comprobar en un VPK mínimo independiente la carga del módulo, códigos de retorno, mensaje, persistencia, icono y acción por defecto, incluso tras cerrar el cliente. No usar limpieza global del historial para gestionar duplicados.

### B. SceShell: personalización avanzada, mayor riesgo

El daemon de VitaDB Downloader es una referencia de ingeniería inversa para notificaciones con Title ID asociado, icono, mensaje y destino/argumentos de apertura diferenciados. Las funciones internas citadas en la investigación preliminar incluyen `sceShellNoticeInit`, `sceShellSetUtf8`, `sceLsdbSendNotification` y `sceShellNoticeClean`. Nombres, firmas, offsets, permisos, ciclo de vida y compatibilidad requieren auditoría antes de utilizarlos. No son un contrato público estable de Sony.

Las referencias avanzadas contemplan firmwares concretos (3.60/3.65); no extrapolar a 3.73/3.74 ni otros sin pruebas. Verificar si existe una ruta menos invasiva. Si es imprescindible un componente en SceShell, tendría que ser opcional, mínimo, con fallo seguro y rollback probado. No incorporar un daemon de descargas, hooks globales de lanzamiento, extracción o instalación dentro del shell para obtener avisos. Si la personalización exige comprometer estabilidad, mantener la alternativa A o descartar la función.

No copiar código de terceros sin comprobar licencia y permisos. Referencias de partida, no resultados de una prueba física de PSVitaAlive:
- [VitaSDK — SceNotificationUtil](https://docs.vitasdk.org/group__SceNotificationUtilUser.html).
- [VitaSDK — headers](https://github.com/vitasdk/vita-headers).
- [VitaDB Downloader — daemon, revisión fijada en la investigación anterior](https://github.com/Rinnegatamante/VitaDB-Downloader/blob/5027e5dab3d737e26b69f9c4865f5ce2499d9de0/daemon/main.c).
- [Princess of Sleeping — SceShell Notice PoC](https://github.com/Princess-of-Sleeping/SceShell-Notice-PoC) (referencia preliminar; volver a verificar disponibilidad y código).
- [Background Application Sample](https://github.com/GrapheneCt/BG-App-PSV) (referencia complementaria, no requisito).
- [Investigación de descargas residentes y compatibilidad](BACKGROUND_DOWNLOAD_DAEMON_RESEARCH_20261128.md).

## 4. Integración propuesta con la arquitectura actual

Partir de [Download Queue Integration](DOWNLOAD_QUEUE_INTEGRATION_20261126.md) y [Smart Download Queue](SMART_DOWNLOAD_QUEUE_PENDING_20261128.md). La fuente de verdad sigue siendo el coordinador de cola, InstallController y sus estados/resultados reales; reutilizar HistoryStore y RecoveryStore según corresponda. No crear una segunda cola de instalaciones ni modificar los estados para simular un éxito.

```text
QueueCoordinator / InstallController
  -> transición definitiva confirmada y registrada
  -> evento liviano de notificación (identidad + resultado)
  -> NotificationManager (propuesto; entrega desacoplada)
  -> backend VitaSDK o backend opcional validado
  -> LiveArea
```

El módulo podría vivir en `include/notifications/` y `source/notifications/` dentro de Client PSVitaAlive, con un contrato de eventos, gestor y backend intercambiable. Nombres provisionales; decidir tras revisar el código vigente.

Reglas:
- Emitir una sola notificación lógica por resultado terminal confirmado. Reintentos deliberados deben tener identidad/generación diferenciada; restaurar el historial no debe reenviar avisos antiguos. Persistencia/deduplicación acotadas, sin modificar el formato de recuperación sin revisión. No prometer entrega exactamente una vez ante un corte entre envío y acuse; preferir evitar duplicados y no afectar la instalación.
- **Install All:** esperar el resultado de todo el grupo (VPK + Game/Data Files obligatorios). No anunciar instalación completa al terminar solo el VPK. Conservar resultados parciales y dependencias.
- **BGDL/PKG:** entregar al gestor nativo o terminar una descarga no demuestra instalación. Solo emitir éxito con confirmación real de instalación; no duplicar avisos propios del sistema.
- PSP/PS1, DLC, Game Files y plugins: no asumir que tengan una burbuja lanzable independiente. Usar el destino real cuando exista y esté verificado; si no, regresar a la tienda. No anunciar instalación de una app por completar solo datos.
- Pausa manual, espera de red/espacio, rotación, cancelación y fallos recuperables no son errores definitivos. No generar avisos durante reintentos; distinguir pendiente de intervención de fallo final.
- El éxito/fallo del envío de una notificación nunca cambia el resultado de la instalación, ni bloquea recuperación o avance de la cola. Historial local sigue disponible aunque no haya notificaciones.
- Para acciones de apertura, verificar Title ID real (incluidas variantes regionales), destino y existencia. Los argumentos deben ser IDs internos/identidades opacas validadas, no rutas arbitrarias, comandos, URLs sensibles ni credenciales. Comprobar arranque en frío y reentrada con PSVitaAlive ya activo; fallback a historial/inicio si no se puede navegar al trabajo.

## 5. Rendimiento, iconos y preferencias

- Enviar fuera del render y de las secciones críticas del instalador. Verificar primero requisitos de hilo de cada API; si necesita un hilo concreto, usar entrega diferida compatible y medir latencia. No mantener mutex de cola durante llamadas al sistema.
- Cola de avisos acotada, sin polling intensivo, sin descarga adicional de iconos, límites de frecuencia y logs; coalescer avisos secundarios en colas largas sin perder resultados del historial.
- Éxito: intentar reutilizar el icono instalado (por ejemplo `ux0:app/<TITLE_ID>/sce_sys/icon0.png`, comprobar montaje real). Error: icono local en caché o copia persistente acotada; fallback al icono de PSVitaAlive. Comprobar formato, dimensiones y tiempo de vida requerido por el sistema; no depender de una textura GPU o temporal que se elimine antes de mostrar el aviso.
- Respetar configuración e idioma actuales (véase [MULTILANGUAGE](MULTILANGUAGE.md)), fallback inglés, UTF-8 y límites de longitud del sistema.
- Ajustes posibles: habilitación general, instalaciones/actualizaciones correctas, errores definitivos, resumen de cola e interrupciones. Defaults y diseño pendientes de aprobación. Si se llega a usar un plugin, su instalación y activación deben ser voluntarias; nunca alterar plugins ajenos ni el funcionamiento normal sin él.

No se necesitan nuevos campos públicos, cambios de esquema, SQLite ni servicios remotos. La arquitectura de catálogos queda intacta.

## 6. Fases si el mantenedor decide retomar (todas pendientes)

0. Cerrar regresiones y validar físicamente la cola actual (incluidos los microparones reportados). Confirmar prioridad y autorización.
1. Revalidar referencias y licencias; preparar VPK de laboratorio aislado con API nativa VitaSDK, sin tocar el cliente ni instalar plugins. Registrar comportamiento y retornos en hardware.
2. Investigar personalización, destino y argumentos solamente si se justifica. Evaluar mecanismo sin plugin primero; si exige SceShell, nueva decisión explícita, matriz por firmware y recuperación probada.
3. Tras aprobación, crear una rama experimental (nombre sugerido `feature/native-notifications`, no creada), módulo aislado y pruebas de eventos/duplicados con backend simulado.
4. Validar en consola real, comparando línea base de RAM, frametimes, latencia de UI, transferencia/instalación y estabilidad de LiveArea. Sin regresiones ni instalación automática de plugins.
5. Decidir si integrar, limitar a avisos simples o descartar. Main y Release requieren aprobación posterior; no asumir que una compilación exitosa valida el comportamiento.

## 7. Pruebas mínimas de aceptación (sin ejecutar)

| Caso | Evidencia esperada |
| --- | --- |
| VPK correcto y actualización | Un aviso tras éxito real; icono/texto/destino comprobados |
| Install All exitoso y con fallo parcial | Aviso correcto al final, nunca falso éxito anticipado |
| Error recuperable, red caída, espacio insuficiente, cancelación | Sin aviso falso de fallo terminal; respetar estados y reintentos |
| BGDL, DLC, PSP/PS1 y Game Files | No duplicar avisos nativos ni lanzar un Title ID incorrecto |
| Cola de 21 trabajos, reinicio y restauración | Sin saturación ni duplicados históricos; avance independiente de avisos |
| Fallo del backend, icono ausente, caché eliminada | Instalador y cola continúan; fallback seguro |
| Apertura desde LiveArea, app activa/cerrada, destino eliminado | Destino correcto o fallback; no ejecución arbitraria |
| Idiomas, Unicode, texto largo, preferencias desactivadas | Mensaje legible, opciones respetadas |
| OLED/Slim/PSTV, firmwares admitidos y convivencia con plugins | Compatibilidad demostrada por combinación, no supuesta |
| RAM, FPS/frametimes, latencia, cierre/reap de worker | Sin regresión material frente a la línea base; umbrales por acordar |

**Punto de continuidad:** propuesta conservada sin compromiso de implementación. No hay prueba física ni decisión sobre plugin, API definitiva o versión de publicación. Prioridad actual: estabilidad de PSVitaAlive y su gestor de descargas.
