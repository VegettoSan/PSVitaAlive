"""One-time conservative taxonomy expansion; never edits generated catalogs.
Run under the existing publisher lock. Unmatched entries remain unchanged.
"""
import argparse
from collections import Counter
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
REPORT = Path("reports/taxonomy_expansion_v1.json")
GAME_GROUPS = {
    "fighting": "marvel-vs-capcom-2-dc-port marvel-vs-capcom-2 blades-of-fury-vita soulcalibur-vita street-fighter-iv-ce street-fighter-iii-3rd-strike ultimate-mortal-kombat-3 shadow-fight-2 kof-a-2012 hyperfight-vita vita-fighters smash-melee-vita touhou12-3vita-hisoutensoku",
    "sports": "nba-jam-hd nba-jam-vita nba-2k16 pes-2011-ios-vita pes6-vita real-soccer-2009-vita real-soccer-2010-vita desert-golfing-vita neverputt-vita skate-3-vita skater-nation-vita ssx-2012 super-mario-strikers-vita mario-strikers-charged tux-football-vita pickleball-vita vitaairhockey",
    "horror": "biohazard-vita biohazard4-vita resident-evil-4-gc resident-evil-code-veronica-x resident-evil-code-vita-mark00001 resident-evil-code-vita resident-evil-degeneration resident-evil-mercenaries-vs amnesia-the-dark-descent dead-space-vita silent-hill-2 silent-hill-3-2003 silent-hill-3-enhanced-edition silent-hill-3 silent-hill-4-the-room crow-country five-nights-at-freddy-s fnaf2-ps-vita slender---the-eight-pages slenderman-returns slendrina-free slendrina-the-cellar alisa-vita imscared",
    "rhythm": "stepmania-psvita arcaea mania-vita tap-sonic osu-octave djmax-ray miku-vu vita-mania vitamania beat2x-vita",
    "visual-novel": "doki-doki-literature-club-vita ddlc-love katawa-shoujo katawa-shoujo-r7 everlasting-summer-vita higurashi-vita fate-stay-night-realta-nua---ultimate-edition phoenix-wright-ace-attorney-trilogy coffee-talk-vita juniper-s-knot-vita romance-detective",
    "card": "balatro-vita inscryption-vita cardwars-vita solatro wagic-the-homebrew-vita stspsvita",
    "board": "connect-four pixel-chess quantimmum-chess chess-vita battleship-vita battleship-arena tic-tac-toe",
    "tower-defense": "bloons-td-5-vita plants-vs-zombies-2 vanillatd",
    "casual": "cookie-clicker cut-the-rope-classic cut-the-rope-magic cut-the-rope-vita angry-birds-vita crossy-road-clone",
    "survival": "crosscraft-survivaltest vita-surviving 60-seconds",
    "roguelike": "roguelight wasteland-kings",
    "roguelite": "the-binding-of-isaac-repentance vampire-survivors poke-survivors-vita dead-cells-vita",
    "sandbox": "minecraft-pe minecraft-pe-demo minecraft-modern-legacy crosscraft-classic tinycraft",
    "open-world": "gta-3-vita gta-sa-vita gta-vc-vita gta-ctw-vita gangstar-rio gangstar-miami-vindication bully-vita neato-veta",
    "metroidvania": "another-metroid-2-remake hollow-knight-vita blasphemous-vita gato-roboto castlevania-attack-vita",
    "fps": "doom-vita doom64ex chocolate-doom prboom-plus vita-doom vitaquake vitaquakeii vitaquakeiii quake-spasm quakespasmsolitude quakespasm-spiked eduke32-vita jfduke3d-vita jfblood-vita jfsw-vita vitahexenii vitartcw vitawolfen vitawolfen-vitawolfe vitaxash3d xash3d-fwgs half-life-2 perfect-dark-vita halo-ce the-conduit-hd-vita ge007vita n-o-v-a-3-vita modern-combat-3-fallen-nation modern-combat-2-black-pegasus"
}
SPECIFIC = {
    "utilities": {
        "ebook-reader": "novelreader vitabooks bookr-mod-vita noboru",
        "document-reader": "vitapdf",
        "qr-scanner": "better-qr-scanner qr-scanner qrdecoder",
        "activity-tracker": "vitaactivitylog",
        "homebrew-store": "easyvpk better-homebrew-browser vita-homebrew-browser neovitadb-downloader vitadb-downloader psvitahub"
    },
    "media": {
        "audiobooks": "absvita",
        "radio": "vitawebradios",
        "iptv": "vitaiptv",
        "camera": "pro-camera-vita cybershot"
    },
    "networking": {
        "social-networks": "bsky-vita",
        "email": "vitamail",
        "ai-assistants": "hermes-vita woozyllm",
        "wireless-display": "air-vita"
    },
    "emulators": {
        "java-me": "j2vita vita-j2me-emulator",
        "dreamcast": "flycast-vita",
        "dos": "unipcemu",
        "psp": "adrenaline"
    },
    "plugins": {
        "quick-menu": "caffeine-for-vita ftp-for-vita",
        "battery": "vitabatteryalarm battery-indicator"
    },
    "system": {
        "hardware-monitoring": "vita-hardware-test vitaident vitaident-gui vitacockpit"
    },
    "modding": {
        "randomizers": "mkrandom"
    }
}

# Explicit self-description evidence, not feature lists or repository names.
GENRE_PATTERNS = {
    "fighting": r"\b(?:fighting game|versus fighting game|juego de lucha)\b",
    "sports": r"\b(?:sports game|football game|soccer game|basketball game|juego de futbol)\b",
    "horror": r"\b(?:survival horror|horror game|juego de terror)\b",
    "rhythm": r"\b(?:rhythm game|rhythm action game|juego de ritmo)\b",
    "visual-novel": r"\b(?:visual novel|novela visual)\b",
    "card": r"\b(?:card game|deckbuilding game|deck building game)\b",
    "board": r"\b(?:board game|chess game|juego de mesa)\b",
    "tower-defense": r"\b(?:tower defense game|tower defence game)\b",
    "survival": r"\b(?:survival game|survival horror|juego de supervivencia)\b",
    "roguelike": r"\b(?:roguelike|rogue like)\b",
    "roguelite": r"\b(?:roguelite|rogue lite)\b",
    "sandbox": r"\b(?:sandbox game|juego sandbox)\b",
    "open-world": r"\b(?:open world game|open world (?:action|adventure|rpg|simulator)|juego de mundo abierto)\b",
    "metroidvania": r"\bmetroidvania\b",
    "fps": r"\b(?:first person shooter|first person shooting game)\b",
}


def proposed(app, allowed):
    cid, aid = app.get("cid"), app.get("id")
    old = app.get("sids", [])
    if not isinstance(old, list) or not old or cid not in allowed:
        return old, []
    tags, reasons = [], []
    if cid in {"games", "ports"}:
        for tag, ids in GAME_GROUPS.items():
            if aid in ids.split():
                tags.append(tag)
                reasons.append("reviewed title: " + tag)
        # A bounded affirmative product description only. Do not infer a
        # genre from examples, dependencies or comparison with other games.
        lead = re.split(r"[.!?;\n]|\b(?:inspired by|based on|similar to|with support for|features)\b",
                        str(app.get("d", "")).lower().replace("-", " "), maxsplit=1)[0]
        if not re.search(r"\b(?:not|requires?|editor|tool|launcher|emulator|plugin|framework|library|patch)\b", lead):
            for tag, pattern in GENRE_PATTERNS.items():
                if re.search(pattern, lead):
                    tags.append(tag)
                    reasons.append("explicit description: " + tag)
    for tag, ids in SPECIFIC.get(cid, {}).items():
        if aid in ids.split():
            tags.append(tag)
            reasons.append("reviewed application: " + tag)
    tags = list(dict.fromkeys(t for t in tags if t in allowed[cid]))
    if not tags:
        return old, []
    # Vita currently reads the first subcategory. Put the reviewed specific
    # genre/function first; retain valid previous secondary metadata.
    new = list(dict.fromkeys(tags + [t for t in old if t != "other"]))
    return new, reasons


def migrate(root, apply=False):
    allowed = {}
    for p in sorted((root / "categories").glob("*.json")):
        c = json.loads(p.read_text(encoding="utf-8"))
        allowed[c["id"]] = {s["id"] for s in c["subs"]}
    changes, other, scanned = [], [], 0
    planned = []
    for p in sorted((root / "apps").glob("*.json")):
        app = json.loads(p.read_text(encoding="utf-8"))
        scanned += 1
        old = app.get("sids", [])
        new, reasons = proposed(app, allowed)
        if new != old:
            if not new or not set(new) <= allowed[app["cid"]]:
                raise ValueError(f"Invalid migration for {p}")
            changes.append({"id": app["id"], "category": app["cid"], "before": old,
                            "after": new, "evidence": reasons})
            app["sids"] = new
            planned.append((p, app))
        if new == ["other"]:
            other.append({"id": app["id"], "category": app.get("cid"), "description": str(app.get("d", ""))[:220]})
    if apply:
        for p, app in planned:
            p.write_text(json.dumps(app, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return {"schema_version": 1, "scanned": scanned, "changed": len(changes),
            "changed_by_category": dict(Counter(c["category"] for c in changes)),
            "remaining_other": len(other), "changes": changes, "manual_review": other}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--apply-once", action="store_true")
    args = parser.parse_args()
    path = ROOT / REPORT
    if args.apply_once and path.exists():
        print("Taxonomy expansion already applied; no automatic reclassification.")
        return
    report = migrate(ROOT, apply=args.apply_once)
    if args.apply_once:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print("TAXONOMY_EXPANSION", json.dumps({k:v for k,v in report.items() if k not in {"changes","manual_review"}}, sort_keys=True))


if __name__ == "__main__":
    main()
