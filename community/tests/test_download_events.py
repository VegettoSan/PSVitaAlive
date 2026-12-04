"""Regression tests of the atomic event-to-stats database contract."""
from pathlib import Path
import sqlite3
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor

MIGRATIONS = Path(__file__).resolve().parents[1] / "migrations"
INSERT = ("INSERT INTO download_events(event_id,app_id,event_type,source) "
          "VALUES (?,?,?,?) ON CONFLICT(event_id) DO NOTHING")
FIELDS = ("downloads_completed,update_downloads,game_data_downloads,"
          "installations_completed,download_requests,web_download_clicks")

def initialize(db):
    db.execute("PRAGMA foreign_keys=ON")
    for path in sorted(MIGRATIONS.glob("*.sql")):
        db.executescript(path.read_text())
    db.execute("INSERT INTO apps(id,title_id,catalog_revision) VALUES ('a','TEST00001','test')")
    db.execute("INSERT INTO apps(id,title_id,catalog_revision,active) VALUES ('inactive','TEST00002','test',0)")
    db.execute("INSERT INTO apps(id,title_id,catalog_revision) VALUES ('missing','TEST00003','test')")
    db.execute("INSERT INTO app_stats(app_id) VALUES ('a'),('inactive')")
    db.commit()

class DownloadTests(unittest.TestCase):
    def setUp(self):
        self.db=sqlite3.connect(":memory:")
        initialize(self.db)
        self.addCleanup(self.db.close)
    def event(self, num, kind, source="vita", app="a"):
        return self.db.execute(INSERT, (f"test-event-{num:08}",app,kind,source)).rowcount
    def totals(self, app="a"):
        return self.db.execute(f"SELECT {FIELDS} FROM app_stats WHERE app_id=?", (app,)).fetchone()
    def test_all_event_types_and_duplicate_retries(self):
        for num, kind in enumerate(("app_completed","update_completed","game_data_completed",
                                    "installation_completed","download_requested","web_click","bgdl_handoff")):
            source = "web" if kind=="web_click" else "vita"
            self.assertEqual(self.event(num,kind,source),1)
            self.assertEqual(self.event(num,kind,source),0)
        self.assertEqual(self.totals(),(2,1,1,1,1,1))
        self.assertEqual(self.db.execute("SELECT count(*) FROM download_events").fetchone()[0],7)
        self.assertEqual(self.db.execute("SELECT comments_count,stars_1,stars_5 FROM app_stats WHERE app_id='a'").fetchone(),(0,0,0))
        self.assertFalse(list(self.db.execute("PRAGMA foreign_key_check")))
    def test_invalid_events_do_not_mutate(self):
        for num,(app,kind,source) in enumerate([
            ("unknown","app_completed","vita"),("inactive","app_completed","vita"),
            ("missing","app_completed","vita"),("a","app_completed","web"),
            ("a","web_click","vita"),("a","bogus","vita")]):
            with self.assertRaises(sqlite3.IntegrityError):
                self.event(num,kind,source,app)
        self.assertEqual(self.totals(),(0,0,0,0,0,0))
        self.assertEqual(self.totals("inactive"),(0,0,0,0,0,0))
        self.assertEqual(self.db.execute("SELECT count(*) FROM download_events").fetchone()[0],0)
    def test_conflicting_duplicate_never_increments_other_metric(self):
        self.event(1,"app_completed")
        self.assertEqual(self.event(1,"game_data_completed"),0)
        self.assertEqual(self.totals(),(1,0,0,0,0,0))
        # Future API must compare original payload and return 409 on mismatch.
        self.assertEqual(self.db.execute("SELECT event_type FROM download_events").fetchone()[0],"app_completed")
    def test_rollback_preserves_atomicity(self):
        self.event(1,"app_completed")
        self.db.rollback()
        self.assertEqual(self.totals(),(0,0,0,0,0,0))
        self.assertEqual(self.db.execute("SELECT count(*) FROM download_events").fetchone()[0],0)
    def budget(self):
        row=self.db.execute("SELECT accepted_events FROM download_event_daily_budget WHERE day_utc=date('now')").fetchone()
        return row[0] if row else 0
    def test_budget_counts_only_accepted_events_and_rollback(self):
        self.assertEqual(self.event(1,"app_completed"),1)
        self.assertEqual(self.event(1,"app_completed"),0)
        self.assertEqual(self.budget(),1)
        with self.assertRaises(sqlite3.IntegrityError):
            self.event(2,"app_completed",app="inactive")
        self.assertEqual(self.budget(),1)
        self.db.rollback()
        self.assertEqual(self.budget(),0)
        self.assertEqual(self.totals(),(0,0,0,0,0,0))
    def test_daily_cap_and_duplicate_at_cap(self):
        self.event(1,"app_completed")
        self.db.execute("UPDATE download_event_daily_budget SET accepted_events=1999 WHERE day_utc=date('now')")
        self.assertEqual(self.event(2,"update_completed"),1)
        self.assertEqual(self.budget(),2000)
        self.assertEqual(self.event(2,"update_completed"),0)
        with self.assertRaisesRegex(sqlite3.IntegrityError,"daily event budget exhausted"):
            self.event(3,"app_completed")
        self.assertEqual(self.totals(),(2,1,0,0,0,0))
        self.assertEqual(self.budget(),2000)
        self.assertEqual(self.db.execute("SELECT count(*) FROM download_events").fetchone()[0],2)
    def test_old_day_does_not_consume_today(self):
        self.db.execute("INSERT INTO download_event_daily_budget VALUES (date('now','-1 day'),2000)")
        self.assertEqual(self.event(1,"app_completed"),1)
        self.assertEqual(self.budget(),1)
    def test_concurrent_budget_limit(self):
        with tempfile.TemporaryDirectory() as directory:
            path=Path(directory)/"budget.sqlite"
            with sqlite3.connect(path) as db:
                initialize(db)
                db.execute("INSERT INTO download_event_daily_budget VALUES(date('now'),1998)")
            def submit(n):
                with sqlite3.connect(path,timeout=10) as db:
                    db.execute("PRAGMA foreign_keys=ON")
                    try:
                        return db.execute(INSERT,(f"budget-event-{n:08}","a","app_completed","vita")).rowcount
                    except sqlite3.IntegrityError as e:
                        if "daily event budget exhausted" not in str(e):
                            raise
                        return 0
            with ThreadPoolExecutor(max_workers=4) as pool:
                outcomes=list(pool.map(submit,range(8)))
            self.assertEqual(sum(outcomes),2)
            with sqlite3.connect(path) as db:
                self.assertEqual(db.execute("SELECT accepted_events FROM download_event_daily_budget WHERE day_utc=date('now')").fetchone()[0],2000)
                self.assertEqual(db.execute("SELECT downloads_completed FROM app_stats WHERE app_id='a'").fetchone()[0],2)
                self.assertEqual(db.execute("SELECT count(*) FROM download_events").fetchone()[0],2)
    def test_concurrent_retries(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/"test.sqlite"
            with sqlite3.connect(path) as db:
                initialize(db)
            def submit(n):
                with sqlite3.connect(path,timeout=10) as db:
                    db.execute("PRAGMA foreign_keys=ON")
                    return db.execute(INSERT,(f"parallel-event-{n:08}","a","app_completed","vita")).rowcount
            with ThreadPoolExecutor(max_workers=4) as pool:
                outcomes=list(pool.map(submit,[1,1,2,2,3,3,4,4]))
            self.assertEqual(sum(outcomes),4)
            with sqlite3.connect(path) as db:
                self.assertEqual(db.execute("SELECT downloads_completed FROM app_stats WHERE app_id='a'").fetchone()[0],4)

if __name__=="__main__":
    unittest.main()
