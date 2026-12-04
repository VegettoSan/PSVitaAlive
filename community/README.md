# PSVitaAlive Community — fase inicial de desarrollo

Referencia aprobada: [diseño V3 y plan técnico](../docs/COMMUNITY_SYSTEM_DESIGN_20261204.md).

## Infraestructura confirmada (2026-12-04)

- Dominio: vegettosandev.com, configurado por el mantenedor en Cloudflare.
- Worker: psvitaalive-community-api.
- Custom Domain en Production (entorno de despliegue del Worker, no producción de datos): https://api-psvitaalive.vegettosandev.com
- D1 de desarrollo: psvitaalive-community-dev; binding DB.
- /v1/health 0.0.1 devuelve online/connected, confirmado por captura del navegador del mantenedor.
- La consulta inicial a sqlite_master mostró únicamente _cf_KV (interna; no tocar).
- HTTPS validado en navegador según la prueba del mantenedor; TLS seguro en Vita sigue pendiente.
- src/worker.js conserva una copia de referencia del código entregado al mantenedor; no se ha descargado el código efectivamente desplegado ni se ha desplegado nada desde GitHub.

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

- Solo Homebrew en fase inicial; apps contiene referencias oficiales id, Title ID y revisión de catálogo, nunca metadatos editables duplicados. Marcar retiro con active=0; no borrar historial ni reutilizar IDs. Sincronización y normalización aún no implementadas.
- Timestamps Unix UTC en segundos. IDs internos opacos, generados/validados en servidor. El servidor debe establecer timestamps, roles y estado, nunca aceptar esos campos del cliente.
- Ratings: clave compuesta usuario/app y puntuación entera 1–5. Promedio y total se derivan del histograma, sin promedio si no hay votos.
- app_stats es caché de agregados: no se actualiza automáticamente por el esquema. El backend debe crear filas al registrar apps y mantener agregados transaccionalmente con D1 batch, o reconciliar desde la fuente; probar concurrencia y evitar contar duplicados. app_completed/update_completed incrementan el contador de descargas de app, update_completed también su subconjunto. Web clicks, solicitudes, game/data, instalación y handoff separados. BGDL no cuenta como descarga completa sin evidencia.
- download_events.event_id único para idempotencia; mantener el mismo ID al reintentar. No almacenar identificadores físicos, IP ni URL privadas. Retención y mecanismo de deduplicación tras expirar eventos pendientes de diseño.
- users: identidad de proveedor + subject únicos. sessions: solo hash SHA-256 de token aleatorio (hex de 64 caracteres validado por servidor), no token en claro. No se almacenan contraseñas, emails ni tokens OAuth. Autorización, revocación, vinculación de dispositivo, política de eliminación/anonimización y permisos aún no implementados. No crear administradores con SQL de demostración.
- Respuestas directas: `comments.parent_comment_id` NULL para comentario principal, ID de raíz visible de la misma app para respuesta. No anidar, no mover relaciones. Los triggers protegen las inserciones y cambios de identidad; el backend también valida app, estado y permisos, usa INSERT explícito (no REPLACE) y consultas preparadas. Lectura paginada de raíces y respuestas bajo demanda. Ver reglas de visibilidad, contadores y UI en el diseño V3, §6.2.
- comments: 500 caracteres como límite inicial; texto plano. Reporte único por usuario/comentario. Moderación mantiene auditoría; backend valida privilegios, estado y transición. Sin borrados en cascada; eliminación/retención debe diseñarse explícitamente antes de abrir cuentas reales.
- Las tablas no son una API. No habilitar escrituras públicas hasta tener validación de IDs, autorización, rate limits, protección antispam, TLS seguro, política de privacidad y pruebas. El Worker 0.0.1 permanece health-only.
- No se ha aplicado SQL en Cloudflare desde el repositorio. No hay despliegue automático, configuración Wrangler con identificadores inventados, ni secretos. El esquema es una base propuesta, no un contrato final de autenticación.
- Prueba local reproducible (SQLite con foreign_keys=ON): python3 community/tests/test_schema.py. No sustituye prueba de D1 ni de hardware.

Siguiente puerta: confirmar las nueve tablas, columna de respuestas, los dos triggers, índice y consulta de integridad en D1. Solo después preparar sincronización de referencias del catálogo y endpoints de lectura. No tocar cliente, web, catálogos ni releases.
