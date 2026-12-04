INSERT INTO comments(id,app_id,user_id,status,body)
SELECT 'psva-preview-root','dragon-ball-tap-battle','psva-preview-operator','visible',
 'Comentario sintético de PSVitaAlive. Esta muestra está aquí para probar la lectura, el tamaño de las tarjetas y el desplazamiento. Pulsa X para ver la respuesta de este comentario.'
WHERE NOT EXISTS (SELECT 1 FROM comments WHERE id='psva-preview-root')
 AND EXISTS (SELECT 1 FROM psva_comment_preview_window WHERE singleton=1 AND (closed=1 OR (expires_at<=unixepoch() AND marker<>'dbtb-vita-rehearsal')))
 AND EXISTS (SELECT 1 FROM apps WHERE id='dragon-ball-tap-battle' AND title_id='DBTB01178' AND active=1);
INSERT INTO comments(id,app_id,user_id,status,body,parent_comment_id)
SELECT 'psva-preview-reply','dragon-ball-tap-battle','psva-preview-replier','visible',
 'Respuesta sintética. Esta tarjeta pertenece al comentario de prueba de PSVitaAlive. Pulsa círculo para volver a la lista de comentarios.','psva-preview-root'
WHERE NOT EXISTS (SELECT 1 FROM comments WHERE id='psva-preview-reply')
 AND EXISTS (SELECT 1 FROM psva_comment_preview_window WHERE singleton=1 AND (closed=1 OR (expires_at<=unixepoch() AND marker<>'dbtb-vita-rehearsal')))
 AND EXISTS (SELECT 1 FROM comments WHERE id='psva-preview-root' AND app_id='dragon-ball-tap-battle' AND user_id='psva-preview-operator' AND parent_comment_id IS NULL);
INSERT INTO ratings(app_id,user_id,score) SELECT 'dragon-ball-tap-battle','psva-preview-operator',4
 WHERE EXISTS (SELECT 1 FROM psva_comment_preview_window WHERE singleton=1 AND (closed=1 OR (expires_at<=unixepoch() AND marker<>'dbtb-vita-rehearsal')))
 ON CONFLICT DO NOTHING;
INSERT INTO ratings(app_id,user_id,score) SELECT 'dragon-ball-tap-battle','psva-preview-replier',5
 WHERE EXISTS (SELECT 1 FROM psva_comment_preview_window WHERE singleton=1 AND (closed=1 OR (expires_at<=unixepoch() AND marker<>'dbtb-vita-rehearsal')))
 ON CONFLICT DO NOTHING;
UPDATE app_stats SET
 stars_4=(SELECT count(*) FROM ratings WHERE app_id='dragon-ball-tap-battle' AND score=4),
 stars_5=(SELECT count(*) FROM ratings WHERE app_id='dragon-ball-tap-battle' AND score=5),
 updated_at=unixepoch()
WHERE app_id='dragon-ball-tap-battle' AND EXISTS (SELECT 1 FROM psva_comment_preview_window WHERE singleton=1 AND (closed=1 OR (expires_at<=unixepoch() AND marker<>'dbtb-vita-rehearsal')));
