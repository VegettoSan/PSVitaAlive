"""Local SQLite smoke test. Run: python3 community/tests/test_schema.py"""
import sqlite3
from pathlib import Path

sql = (Path(__file__).resolve().parents[1] / "migrations" / "0001_initial.sql").read_text()
db = sqlite3.connect(":memory:")
db.execute("PRAGMA foreign_keys = ON")
db.executescript(sql)
db.executescript(sql)
replies = (Path(__file__).resolve().parents[1] / "migrations" / "0002_comment_replies.sql").read_text()
# Preserve a pre-existing root through the additive migration.
db.execute("INSERT INTO apps(id,title_id,catalog_revision) VALUES ('old','TEST00009','test')")
db.execute("INSERT INTO users(id,provider,provider_subject,display_name) VALUES ('olduser','test','9','Old user')")
db.execute("INSERT INTO comments(id,app_id,user_id,body) VALUES ('oldroot','old','olduser','Existing comment')")
db.executescript(replies)
assert db.execute("SELECT parent_comment_id FROM comments WHERE id='oldroot'").fetchone() == (None,)
expected = {"apps", "app_stats", "users", "sessions", "comments", "ratings",
            "download_events", "reports", "moderation_logs"}
assert {row[0] for row in db.execute("SELECT name FROM sqlite_master WHERE type='table'")} == expected

def rejects(query, args=()):
    try:
        db.execute(query, args)
    except sqlite3.IntegrityError:
        return
    raise AssertionError(f"unexpected success: {query}")

db.execute("INSERT INTO apps(id,title_id,catalog_revision) VALUES ('sample','TEST00001','test')")
db.execute("INSERT INTO app_stats(app_id) VALUES ('sample')")
db.execute("INSERT INTO users(id,provider,provider_subject,display_name) VALUES ('u','test','1','Example')")
db.execute("INSERT INTO ratings(app_id,user_id,score) VALUES ('sample','u',5)")
rejects("INSERT INTO ratings(app_id,user_id,score) VALUES ('sample','u',4)")
rejects("UPDATE ratings SET score=6")
rejects("UPDATE ratings SET score=2.5")
rejects("INSERT INTO comments(id,app_id,user_id,body) VALUES ('c','unknown','u','x')")
rejects("INSERT INTO comments(id,app_id,user_id,body) VALUES ('c','sample','u',?)", ("x"*501,))
db.execute("INSERT INTO download_events(event_id,app_id,event_type,source) VALUES ('example-event-0001','sample','app_completed','vita')")
rejects("INSERT INTO download_events(event_id,app_id,event_type,source) VALUES ('example-event-0001','sample','app_completed','vita')")
rejects("INSERT INTO download_events(event_id,app_id,event_type,source) VALUES ('example-event-0002','sample','app_completed','web')")
rejects("UPDATE app_stats SET downloads_completed=-1")
rejects("UPDATE app_stats SET update_downloads=1")
db.execute("INSERT INTO comments(id,app_id,user_id,body) VALUES ('root','sample','u','Root')")
db.execute("INSERT INTO comments(id,app_id,user_id,body,parent_comment_id) VALUES ('reply','sample','u','Reply','root')")
db.execute("INSERT INTO comments(id,app_id,user_id,body,parent_comment_id) VALUES ('reply2','sample','u','Another reply','root')")
rejects("INSERT INTO comments(id,app_id,user_id,body,parent_comment_id) VALUES ('nested','sample','u','Nested','reply')")
rejects("INSERT INTO comments(id,app_id,user_id,body,parent_comment_id) VALUES ('cross','sample','u','Cross app','oldroot')")
rejects("INSERT INTO comments(id,app_id,user_id,body,parent_comment_id) VALUES ('missing','sample','u','Missing','absent')")
rejects("INSERT INTO comments(id,app_id,user_id,body,parent_comment_id) VALUES ('self','sample','u','Self','self')")
rejects("UPDATE comments SET parent_comment_id='reply' WHERE id='root'")
rejects("UPDATE comments SET parent_comment_id=NULL WHERE id='reply'")
rejects("UPDATE comments SET app_id='old' WHERE id='root'")
rejects("UPDATE comments SET id='changed' WHERE id='reply'")
db.execute("UPDATE comments SET body='Edited' WHERE id='reply'")
db.execute("UPDATE comments SET status='hidden' WHERE id='root'")
rejects("INSERT INTO comments(id,app_id,user_id,body,parent_comment_id) VALUES ('late','sample','u','Late','root')")
assert db.execute("SELECT count(*) FROM comments WHERE parent_comment_id='root'").fetchone() == (2,)
assert not list(db.execute("PRAGMA foreign_key_check"))
print("Schema smoke test passed (9 tables, 0001 idempotency, FK, checks, uniqueness, direct replies).")
