import unittest
from scripts.taxonomy_expansion_v1 import proposed

class TaxonomyExpansionTest(unittest.TestCase):
    def setUp(self):
        self.allowed = {"ports": {"fighting", "arcade", "source-port", "other", "horror"},
                        "games": {"horror", "other"},
                        "networking": {"social-networks", "messaging", "other"},
                        "utilities": {"other"}}

    def test_reviewed_genre_first_and_preserve_secondary(self):
        app = {"id": "marvel-vs-capcom-2-dc-port", "cid": "ports", "sids": ["arcade", "source-port"]}
        self.assertEqual(proposed(app, self.allowed)[0], ["fighting", "arcade", "source-port"])
        self.assertEqual(app["sids"], ["arcade", "source-port"])

    def test_other_replaced_and_idempotent(self):
        app = {"id": "biohazard-vita", "cid": "ports", "sids": ["other"]}
        self.assertEqual(proposed(app, self.allowed)[0], ["horror"])
        app["sids"] = ["horror"]
        self.assertEqual(proposed(app, self.allowed)[0], ["horror"])

    def test_never_move_categories_or_guess_from_name(self):
        self.assertEqual(proposed({"id":"biohazard-vita","cid":"utilities","sids":["other"]}, self.allowed)[0], ["other"])
        self.assertEqual(proposed({"id":"unknown","cid":"games","sids":["other"],"d":"Tool inspired by a horror game"}, self.allowed)[0], ["other"])

    def test_explicit_description(self):
        app = {"id":"unknown", "cid":"games", "sids":["other"], "d":"A survival horror game for PS Vita"}
        self.assertEqual(proposed(app, self.allowed)[0], ["horror"])

if __name__ == "__main__":
    unittest.main()
