import sqlite3
from pathlib import Path
import unittest

from community.production.seed_game_catalogs import batches, refs_for

ROOT = Path(__file__).resolve().parents[2]
C = ROOT / "community"


class SeedGamesTest(unittest.TestCase):
    def test_all_current_catalogs_seed_idempotently_without_touching_homebrew(self):
        refs = refs_for(ROOT)
        for platform in ("psvita", "psp", "ps1"):
            self.assertTrue(any(key.startswith(platform + ".") for key in refs))
        self.assertEqual(refs["psvita.game"], "catalog:psvita.game")
        self.assertEqual(refs["ps1.game"], "catalog:ps1.game")
        db = sqlite3.connect(":memory:")
        db.execute("PRAGMA foreign_keys=ON")
        for filename in (C/"migrations/0001_initial.sql", C/"migrations/0002_comment_replies.sql", C/"production/accounts-schema.sql"):
            db.executescript(filename.read_text())
        db.executescript("""
           INSERT INTO apps(id,title_id,catalog_revision) VALUES ('game','TEST00001','home-v1');
           INSERT INTO app_stats(app_id,comments_count,downloads_completed) VALUES ('game',23,41);
        """)
        first = next(iter(refs))
        db.execute("DELETE FROM accounts_scope")
        db.executescript(next(batches(refs)))
        self.assertIsNone(db.execute("SELECT id FROM apps WHERE id=?", (first,)).fetchone())
        db.execute("INSERT INTO accounts_scope VALUES (1,'production-accounts-v1')")
        for sql in batches(refs):
            self.assertLess(len(sql.encode()), 90_000)
            db.executescript(sql)
        db.execute("UPDATE app_stats SET comments_count=6 WHERE app_id=?", (first,))
        for sql in batches(refs):
            db.executescript(sql)
        self.assertEqual(db.execute("SELECT count(*) FROM apps WHERE title_id LIKE 'catalog:%'").fetchone(), (len(refs),))
        self.assertEqual(db.execute("SELECT count(*) FROM app_stats").fetchone(), (len(refs)+1,))
        self.assertEqual(db.execute("SELECT catalog_revision,comments_count,downloads_completed FROM apps JOIN app_stats ON id=app_id WHERE id='game'").fetchone(), ("home-v1",23,41))
        self.assertEqual(db.execute("SELECT comments_count FROM app_stats WHERE app_id=?", (first,)).fetchone(), (6,))
        self.assertEqual(db.execute("PRAGMA foreign_key_check").fetchall(), [])


if __name__ == "__main__":
    unittest.main()
