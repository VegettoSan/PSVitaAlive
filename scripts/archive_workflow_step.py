"""Run one preservation lane; defer the batch only on confirmed main movement."""

import json
import os
from pathlib import Path
import subprocess
import sys

from .archive_backup_batch import MAIN_MOVED_EXIT


def main(args):
    if not args:
        return 2
    lane, *lane_args = args
    github_env = os.environ.get("GITHUB_ENV")
    child_env = dict(os.environ)
    child_env.pop("PSVA_ARCHIVE_DEFER_MAIN_MOVED", None)
    if github_env:
        child_env["PSVA_ARCHIVE_DEFER_MAIN_MOVED"] = "1"
    result = subprocess.run([sys.executable, "-m", f"scripts.{lane}", *lane_args],
                            env=child_env)
    if result.returncode != MAIN_MOVED_EXIT or not github_env:
        return result.returncode
    report = Path("archive-batch-report/main-moved.json")
    report.parent.mkdir(parents=True, exist_ok=True)
    report.write_text(json.dumps({"status": "DEFERRED_MAIN_MOVED", "lane": lane},
                                 indent=2) + "\n", encoding="utf-8")
    with open(github_env, "a", encoding="utf-8") as out:
        out.write("PSVA_ARCHIVE_BATCH_DEFERRED=1\n")
    print("::notice::Archive batch deferred: main changed in relevant paths. "
          "Remaining upload lanes skipped; the next run starts from current main.",
          flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
