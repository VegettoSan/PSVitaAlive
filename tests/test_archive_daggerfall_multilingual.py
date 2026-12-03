import unittest
from scripts import archive_daggerfall_multilingual as d
from scripts.archive_backup_batch import Deferred


class DaggerfallMultilingualTests(unittest.TestCase):
    def fixture(self):
        return {"id": d.APP, "v": d.VERSION, "ic": d.ICON, "ss": list(d.SHOTS),
                "l": [{"t": "Game Files", "u": "https://archive.org/download/example/data.zip",
                       "xp": "ux0:data/", "ips": ["example"], "rec": True},
                      *[{"t": "Download", "n": name, "u": url, "sz": 123}
                        for url, name in d.VPKS.items()],
                      {"t": "Repository", "u": "https://github.com/" + d.REPO}]}

    def test_exact_seven_variants_and_six_images(self):
        self.assertEqual(len(d.VPKS), 7)
        self.assertEqual(len(d.ART), 6)
        raw = self.fixture()
        destinations = {url: "archive:" + str(i) for i, url in enumerate([*d.VPKS, *d.ART])}
        updated = d.rewrite(raw, destinations)
        self.assertEqual(updated["l"][0], raw["l"][0])
        self.assertEqual(updated["l"][-1], raw["l"][-1])
        self.assertEqual(updated["l"][1:8], [{**link, "u": destinations[link["u"]]}
                                            for link in raw["l"][1:8]])
        self.assertEqual(updated["ic"], destinations[d.ICON])
        self.assertEqual(updated["ss"], [destinations[u] for u in d.SHOTS])
        self.assertEqual(raw["ic"], d.ICON)

    def test_missing_or_duplicate_variant_refused(self):
        raw = self.fixture()
        destinations = {url: "archived" for url in [*d.VPKS, *d.ART]}
        raw["l"].pop(1)
        with self.assertRaises(Deferred):
            d.rewrite(raw, destinations)
        raw = self.fixture()
        raw["l"].append(dict(raw["l"][1]))
        with self.assertRaises(Deferred):
            d.rewrite(raw, destinations)


if __name__ == "__main__":
    unittest.main()
