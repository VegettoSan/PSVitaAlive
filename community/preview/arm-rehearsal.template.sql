UPDATE psva_comment_preview_window
SET marker='dbtb-vita-rehearsal', closed=0, expires_at=0,
 vita_code_hash='__DIGEST__', vita_code_until=0
WHERE singleton=1 AND (closed=1 OR (expires_at<=unixepoch() AND marker<>'dbtb-vita-rehearsal'))
 AND (SELECT count(*) FROM apps)=1
 AND EXISTS (SELECT 1 FROM apps WHERE id='dragon-ball-tap-battle' AND title_id='DBTB01178' AND active=1)
 AND (SELECT count(*) FROM comments)=2
 AND EXISTS (SELECT 1 FROM comments WHERE id='psva-preview-root' AND app_id='dragon-ball-tap-battle' AND user_id='psva-preview-operator' AND status='visible' AND parent_comment_id IS NULL)
 AND EXISTS (SELECT 1 FROM comments WHERE id='psva-preview-reply' AND app_id='dragon-ball-tap-battle' AND user_id='psva-preview-replier' AND status='visible' AND parent_comment_id='psva-preview-root')
 AND (SELECT count(*) FROM ratings)=2
 AND EXISTS (SELECT 1 FROM ratings WHERE app_id='dragon-ball-tap-battle' AND user_id='psva-preview-operator' AND score=4)
 AND EXISTS (SELECT 1 FROM ratings WHERE app_id='dragon-ball-tap-battle' AND user_id='psva-preview-replier' AND score=5)
 AND EXISTS (SELECT 1 FROM app_stats WHERE app_id='dragon-ball-tap-battle' AND comments_count=2 AND stars_4=1 AND stars_5=1)
RETURNING singleton,closed,length(vita_code_hash) AS configured_digest_length;
