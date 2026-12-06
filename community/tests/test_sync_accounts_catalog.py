from pathlib import Path
import sqlite3
import unittest

from community.production.sync_accounts_catalog import ROOT, catalog, changes, synchronize


class SQLiteAccounts:
    def __init__(self, marker=True):
        self.calls = []
        self.connection = sqlite3.connect(":memory:")
        self.connection.row_factory = sqlite3.Row
        self.connection.executescript(
            (ROOT / "community/migrations/0001_initial.sql").read_text()
            + "CREATE TABLE accounts_scope(singleton INTEGER PRIMARY KEY,purpose TEXT);"
        )
        if marker:
            self.connection.execute("INSERT INTO accounts_scope VALUES(1,'production-accounts-v1')")

    def query(self, sql, args=()):
        self.calls.append((sql, tuple(args)))
        return [dict(row) for row in self.connection.execute(sql, args).fetchall()]

    def preflight(self):
        if not self.query("SELECT 1 FROM accounts_scope WHERE purpose='production-accounts-v1'"):
            raise ValueError("incorrect target")


class SyncTest(unittest.TestCase):
    def test_current_catalogs_are_valid_and_include_all_scopes(self):
        refs = catalog(ROOT)
        self.assertIn("dragon-ball-tap-battle", refs)
        self.assertTrue(all(any(x.startswith(platform + ".") for x in refs) for platform in ("psvita", "psp", "ps1")))

    def test_idempotence_and_preserves_counts_and_conflicts(self):
        db = SQLiteAccounts()
        db.query("INSERT INTO apps(id,title_id,active,catalog_revision) VALUES "
                 "('existing','OLD',1,'keep'),('disabled','STOP',0,'keep'),"
                 "('orphan','NOCOUNT',1,'keep'),('absent','NOTINLIST',1,'keep')")
        db.query("INSERT INTO app_stats(app_id,downloads_completed,comments_count) VALUES ('existing',88,42)")
        refs = {"existing": "old", "other-claim": "OLD", "disabled": "STOP", "orphan": "NOCOUNT",
                "new-homebrew": "NEWAPP001", "psp.new-game": "catalog:psp.new-game"}
        self.assertEqual(synchronize(db, refs), 3)
        self.assertEqual(len(db.query("SELECT id FROM apps")), 4)
        self.assertEqual(synchronize(db, refs, True), 3)
        self.assertEqual(synchronize(db, refs, True), 0)
        self.assertEqual(db.query("SELECT downloads_completed,comments_count FROM app_stats WHERE app_id='existing'"),
                         [{"downloads_completed": 88, "comments_count": 42}])
        self.assertEqual(db.query("SELECT id,active,catalog_revision FROM apps WHERE id IN ('disabled','absent') ORDER BY id"),
                         [{"id": "absent", "active": 1, "catalog_revision": "keep"},
                          {"id": "disabled", "active": 0, "catalog_revision": "keep"}])
        self.assertFalse(db.query("SELECT id FROM apps WHERE id='other-claim'"))
        self.assertEqual(db.query("SELECT app_id FROM app_stats WHERE comments_count=0 ORDER BY app_id"),
                         [{"app_id": "new-homebrew"}, {"app_id": "orphan"}, {"app_id": "psp.new-game"}])

    def test_verification_reads_only_changed_ids(self):
        db = SQLiteAccounts()
        for i in range(550):
            db.query("INSERT INTO apps(id,title_id,active,catalog_revision) VALUES (?,?,1,'keep')",
                     (f"old{i:03}", f"OLD{i:06}"))
        db.calls.clear()
        refs = {f"new{i:03}": f"NEW{i:06}" for i in range(27)}
        self.assertEqual(synchronize(db, refs, True), len(refs))
        scans = [args for sql, args in db.calls if "a.id>? ORDER BY" in sql]
        self.assertEqual(len(scans), 2)
        verified = [args for sql, args in db.calls if "WHERE a.id IN" in sql]
        self.assertEqual([len(group) for group in verified], [25, 2])
        self.assertEqual({ident for group in verified for ident in group}, refs.keys())

    def test_targeted_verification_still_rejects_missing_counters(self):
        class NoCounters(SQLiteAccounts):
            def query(self, sql, args=()):
                if "INSERT INTO app_stats" in sql:
                    return []
                return super().query(sql, args)

        with self.assertRaisesRegex(RuntimeError, "could not verify: new"):
            synchronize(NoCounters(), {"new": "NEWAPP001"}, True)

    def test_wrong_binding_and_unexpected_bulk_changes_fail_closed(self):
        db = SQLiteAccounts(False)
        with self.assertRaises(ValueError):
            synchronize(db, {"x": "XXX"}, True)
        db = SQLiteAccounts()
        with self.assertRaises(ValueError):
            synchronize(db, {f"app{i}": f"TID{i}" for i in range(301)}, True)
        self.assertEqual(db.query("SELECT id FROM apps"), [])

    def test_existing_identity_is_never_remapped(self):
        existing = {"a": {"id": "a", "active": 1, "has_stats": 1, "title_id": "OLD"}}
        self.assertEqual(changes({"a": "DIFFERENT"}, existing), ([], [], ["a"]))


if __name__ == "__main__":
    unittest.main()
