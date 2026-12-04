CREATE TRIGGER IF NOT EXISTS download_events_aggregate_insert
AFTER INSERT ON download_events
BEGIN
    SELECT RAISE(ABORT, 'Download event requires an active app with stats')
    WHERE NOT EXISTS (
        SELECT 1 FROM apps a JOIN app_stats s ON s.app_id=a.id
        WHERE a.id=NEW.app_id AND a.active=1
    );

    UPDATE app_stats SET
        downloads_completed = downloads_completed + CASE WHEN NEW.event_type IN ('app_completed','update_completed') THEN 1 ELSE 0 END,
        update_downloads = update_downloads + CASE WHEN NEW.event_type='update_completed' THEN 1 ELSE 0 END,
        game_data_downloads = game_data_downloads + CASE WHEN NEW.event_type='game_data_completed' THEN 1 ELSE 0 END,
        installations_completed = installations_completed + CASE WHEN NEW.event_type='installation_completed' THEN 1 ELSE 0 END,
        download_requests = download_requests + CASE WHEN NEW.event_type='download_requested' THEN 1 ELSE 0 END,
        web_download_clicks = web_download_clicks + CASE WHEN NEW.event_type='web_click' THEN 1 ELSE 0 END,
        updated_at = unixepoch()
    WHERE app_id=NEW.app_id AND NEW.event_type <> 'bgdl_handoff';
END;
