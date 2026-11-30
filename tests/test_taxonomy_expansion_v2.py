import unittest
from scripts.taxonomy_expansion_v2 import propose

class ReviewedMigrationTest(unittest.TestCase):
    def test_moves_only_matching_source_and_other(self):
        allowed = {"media":{"music-player"}}
        decision = ["utilities","Music Player for PSVITA.","media",["music-player"],"explicit purpose"]
        app = {"id":"test","cid":"utilities","sids":["other"],"d":"Music Player for PSVITA."}
        self.assertEqual(propose(app,decision,allowed),("media",["music-player"]))
        self.assertIsNone(propose({**app,"d":"Changed"},decision,allowed))
        self.assertIsNone(propose({**app,"sids":["launcher"]},decision,allowed))
        with self.assertRaises(ValueError):
            propose(app,[*decision[:3],["wrong"],decision[4]],allowed)
