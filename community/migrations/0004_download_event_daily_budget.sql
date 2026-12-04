CREATE TABLE IF NOT EXISTS download_event_daily_budget (
    day_utc TEXT PRIMARY KEY NOT NULL,
    accepted_events INTEGER NOT NULL DEFAULT 0
        CHECK (typeof(accepted_events)='integer' AND accepted_events BETWEEN 0 AND 2000)
);

CREATE TRIGGER IF NOT EXISTS download_events_daily_budget_insert
AFTER INSERT ON download_events
BEGIN
    SELECT RAISE(ABORT, 'Community daily event budget exhausted')
    WHERE EXISTS (
        SELECT 1 FROM download_event_daily_budget
        WHERE day_utc=date('now') AND accepted_events>=2000
    );

    INSERT INTO download_event_daily_budget(day_utc,accepted_events)
    VALUES (date('now'),1)
    ON CONFLICT(day_utc) DO UPDATE SET accepted_events=accepted_events+1;
END;
