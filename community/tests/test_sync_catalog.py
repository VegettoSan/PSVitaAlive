import importlib.util
from pathlib import Path
import sqlite3
import unittest

root = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("sync_catalog", root / "scripts" / "sync_catalog.py")
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)

class SyncTests(unittest.TestCase):
    def setUp(self):
        self.db = sqlite3.connect(":memory:")
        self.db.row_factory = sqlite3.Row
        self.db.execute("PRAGMA foreign_keys=ON")
        for p in sorted((root / "migrations").glob("*.sql")):
            self.db.executescript(p.read_text())
    def rows(self):
        return self.db.execute("SELECT id,title_id,active FROM apps").fetchall()
    def apply(self, refs):
        new, reactivate, absent = mod.plan(refs, self.rows())
        for sql, params in mod.statements(refs, new + reactivate, mod.revision_for(refs)):
            self.db.execute(sql, params)
        return new, reactivate, absent
    def test_initial_and_repeat_preserve_stats(self):
        refs = mod.identities([{"id":"one","tid":"TEST00001"},{"id":"two","title_id":"TEST00002"}])
        self.assertEqual(self.apply(refs), (["one","two"], [], []))
        self.db.execute("UPDATE app_stats SET downloads_completed=8 WHERE app_id='one'")
        self.assertEqual(self.apply(refs), ([], [], []))
        self.assertEqual(self.db.execute("SELECT downloads_completed FROM app_stats WHERE app_id='one'").fetchone()[0], 8)
        self.assertEqual(self.db.execute("SELECT count(*) FROM app_stats").fetchone()[0], 2)
        self.assertEqual(self.apply({"one":"TEST00001"}), ([], [], ["two"]))
        self.assertEqual(self.db.execute("SELECT active FROM apps WHERE id='two'").fetchone()[0], 1)
        self.db.execute("UPDATE apps SET active=0 WHERE id='one'")
        self.assertEqual(self.apply(refs), ([], ["one"], []))
        self.assertEqual(self.db.execute("SELECT downloads_completed FROM app_stats WHERE app_id='one'").fetchone()[0], 8)
        self.assertFalse(list(self.db.execute("PRAGMA foreign_key_check")))
    def test_conflicts(self):
        self.apply({"one":"TEST00001"})
        for refs in ({"one":"TEST00002"}, {"different":"TEST00001"}):
            with self.assertRaises(ValueError):
                mod.plan(refs, self.rows())
        for raw in ([], [{"id":"a","tid":"X"},{"id":"b","tid":"x"}],
                    [{"id":"a","tid":"X","title_id":"Y"}], [{"id":"a"}]):
            with self.assertRaises(ValueError):
                mod.identities(raw)
    def test_legacy_title_ids_preserved(self):
        refs = mod.identities([{"id":"crow-country","tid":"Crow Country"},{"id":"red-space-vita","tid":"REDVITASS "}])
        self.apply(refs)
        self.assertEqual({row["id"]: row["title_id"] for row in self.rows()}, refs)
        self.assertEqual(self.apply(refs), ([], [], []))
        with self.assertRaises(ValueError):
            mod.identities([{"id":"blank","tid":"  "}])
    def test_batch_limits(self):
        refs = {f"app-{i}": f"T{i:08}" for i in range(77)}
        for sql, params in mod.statements(refs, list(refs), mod.revision_for(refs)):
            self.assertLessEqual(len(params), 100)
            self.db.execute(sql, params)
        self.assertEqual(self.db.execute("SELECT count(*) FROM app_stats").fetchone()[0], 77)

if __name__ == "__main__":
    unittest.main()
