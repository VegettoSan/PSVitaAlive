# Community: HTTPS verificado en PS Vita — puerta de validación

Fecha: 2026-12-04. Revisión de cliente: 2cc4ec5b04518c1c9f64df42090877b165259754.

## Estado validado

- API 0.0.6: el mantenedor confirmó POST cerrado con HTTP 503 y mensaje Download event collection disabled. CI 47291324009: 13 pruebas API, 9 eventos y 4 sincronización, correctas.
- Prueba WAF del mantenedor: 20 POST recibieron 503 y el 21 recibió 429; no se habilitó la ingestión ni se registraron eventos. Esto demuestra la regla para esa ruta/IP en esa prueba, no protección universal contra fraude ni ataques distribuidos.
- Mantener COMMUNITY_DOWNLOAD_EVENTS_ENABLED sin configurar o false. Retirar COMMUNITY_PILOT_TOKEN. Sin nuevas migraciones.

## Revisión del cliente

- Client PSVitaAlive/source/network/http_client.cpp: applyVitaSslDefaults fuerza VERIFYHOST=0, VERIFYPEER=0, CAINFO/CAPATH=null. fetchToString y postJson reutilizan esa política; postJson está destinado a reportes existentes. No reutilizar esos métodos sin una ruta estrictamente separada para comunidad.
- source/network/curl_lifecycle.cpp: inicialización global compartida, proxy de perform aplica NOSIGNAL; no llamar curl_global_cleanup al cerrar un servicio. Coordinar con el ciclo de vida existente y no duplicar inicialización.
- CMakeLists.txt: empaquetado explícito de assets mediante vita-pack-vpk; añadir un recurso de CA versionado y su dependencia de build al preparar el VPK de diagnóstico. OpenSSL por defecto; mbedTLS opcional, no cambiar backend global. docs/NETWORK_TLS.md y VITASDK_OPENSSL_LINKER_FIX_20261027.md explican las limitaciones.
- El cliente actual no contiene una ruta comunitaria autenticada probada en dispositivo.

## Propuesta de implementación (sin cambios de código todavía)

1. Preparar módulo CommunityHttpClient o equivalente, con easy handle propio y API de alto nivel que solo construya rutas HTTPS del host api-psvitaalive.vegettosandev.com; no acepta URLs arbitrarias del catálogo. Inicializar mediante el ciclo global existente. Nunca aplicar applyVitaSslDefaults a este handle.
2. Opciones obligatorias, comprobar retorno de cada setopt de seguridad y abortar ante fallo: CURLOPT_SSL_VERIFYPEER=1L, CURLOPT_SSL_VERIFYHOST=2L, CURLOPT_CAINFO apuntando a bundle de CA local de solo lectura (app0:community/ca-bundle.pem, ruta propuesta), HTTPS exclusivo (PROTOCOLS_STR o CURLPROTO_HTTPS según headers), FOLLOWLOCATION=0L, NOSIGNAL=1L, mínimo TLS 1.2, conexión IPv4/HTTP 1.1 inicialmente por compatibilidad. No downgrade ni retry inseguro, no redirects aunque sean HTTPS. No enviar datos de sesión en la sonda inicial. No cambiar parámetros del descargador.
3. CA: seleccionar bundle Mozilla/curl versionado, de origen oficial con verificación SHA-256 y revisión de licencia, distribuir dentro del VPK. Evaluar tamaño y RAM en Vita; no confiar solo en certificado hoja o pin fijo porque Cloudflare controla renovación y CA, incluso certificados de respaldo. No descargar raíces sin autenticación ni leer CA de una ruta modificable por terceros. Actualizar mediante futuras versiones verificadas. No asumir que la CA observada desde PC sea la única posible.
4. Primera sonda GET /v1/health bajo acción explícita en build de prueba, no al arrancar ni durante descarga. Limitar respuesta a 4096 bytes, connect timeout 5 s, total 10 s (valores iniciales), cancelación y ejecución fuera del render, sin retries automáticos. Registrar versión curl/backend, código curl, HTTP, SSL verify result y duración; nunca headers de autorización, cuerpos con secretos o datos del usuario. Verificar JSON esperado, no considerar 200 por sí solo prueba de aplicación correcta.
5. Pruebas negativas: CA incorrecta/ausente, certificado no confiable, nombre de host no válido y expiración/reloj incorrecto; simular offline y red lenta. Probar con infraestructura TLS de ensayo controlada (no aceptar URL arbitraria en cliente de producción); no cambiar hora de la consola como requisito permanente. Debe fallar sin enviar credenciales ni intentar HTTP. Revisar que configuraciones fallidas no se ignoren y que no haya regresión de descargas.
6. Compilar VPK de diagnóstico en rama de trabajo, sin publicar release ni sustituir el cliente estable, probar en Vita física (Vita3K complementario) y revisar logs. Solo después integrar lector de estadísticas y cola persistente de eventos, definir baja de referencias, política de retención y privacidad; no abrir escrituras hasta completar esas puertas.

## Referencias oficiales

- https://curl.se/libcurl/c/CURLOPT_SSL_VERIFYPEER.html
- https://curl.se/libcurl/c/CURLOPT_SSL_VERIFYHOST.html
- https://curl.se/libcurl/c/CURLOPT_CAINFO.html
- https://curl.se/docs/caextract.html
- https://developers.cloudflare.com/ssl/reference/certificate-authorities/
- https://developers.cloudflare.com/ssl/edge-certificates/backup-certificates/

No hay implementación ni VPK nuevo en esta revisión; propuesta de ruta, bundle y tiempos pendiente de validación.
