"""One-time reviewed migration of older Other entries; canonical sources only."""
import argparse
from collections import Counter
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PLAN = Path("sources/taxonomy_expansion_v2_plan.json")
REPORT = Path("reports/taxonomy_expansion_v2.json")


def propose(app, decision, allowed):
    if not decision:
        return None
    expected, description, cid, tags, _ = decision
    if app.get("cid") != expected or app.get("sids") != ["other"]:
        return None
    if str(app.get("d", ""))[:220] != description:
        return None
    if not tags or len(tags) != len(set(tags)) or not set(tags) <= allowed.get(cid, set()):
        raise ValueError("Invalid reviewed decision for " + app["id"])
    return cid, tags


def run(root, apply=False):
    plan = json.loads((root / PLAN).read_text(encoding="utf-8"))["entries"]
    allowed = {}
    for p in sorted((root / "categories").glob("*.json")):
        c = json.loads(p.read_text(encoding="utf-8"))
        allowed[c["id"]] = {s["id"] for s in c["subs"]}
    scanned, planned, remaining, skipped = 0, [], [], []
    seen = set()
    for p in sorted((root / "apps").glob("*.json")):
        app = json.loads(p.read_text(encoding="utf-8"))
        scanned += 1
        aid = app["id"]
        decision = plan.get(aid)
        if decision:
            seen.add(aid)
        change = propose(app, decision, allowed)
        if change:
            cid, tags = change
            entry = {"id": aid, "before_category": app["cid"], "before": app["sids"],
                     "category": cid, "after": tags, "evidence": decision[4]}
            app["cid"], app["sids"] = cid, tags
            planned.append((p, app, entry))
        elif decision:
            skipped.append(aid)
        if app.get("sids") == ["other"]:
            remaining.append({"id":aid, "category":app.get("cid"), "description":str(app.get("d",""))[:220]})
    if apply:
        for p, app, _ in planned:
            p.write_text(json.dumps(app, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    changes = [entry for _, _, entry in planned]
    return {"schema_version": 1, "scanned": scanned, "changed": len(changes),
            "category_moves": sum(c["category"] != c["before_category"] for c in changes),
            "changed_by_category": dict(Counter(c["category"] for c in changes)),
            "remaining_other": len(remaining), "skipped_changed_or_missing": sorted(skipped + list(set(plan)-seen)),
            "changes": changes, "manual_review": remaining}


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--apply-once", action="store_true")
    args = p.parse_args()
    report = ROOT / REPORT
    if args.apply_once and report.exists():
        print("Legacy taxonomy migration already applied.")
        return
    result = run(ROOT, args.apply_once)
    if args.apply_once:
        report.parent.mkdir(parents=True, exist_ok=True)
        report.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print("TAXONOMY_EXPANSION_V2", json.dumps({k:v for k,v in result.items() if k not in {"changes","manual_review"}},sort_keys=True))


if __name__ == "__main__":
    main()
