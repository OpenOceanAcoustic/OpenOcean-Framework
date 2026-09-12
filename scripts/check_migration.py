"""Verify that all imported source histories remain reachable from main."""
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
manifest = json.loads((ROOT / "docs/migration/sources.json").read_text())
for source in manifest["sources"]:
    subprocess.run(["git", "merge-base", "--is-ancestor", source["commit"], "HEAD"],
                   cwd=ROOT, check=True)
    tree = subprocess.check_output(["git", "rev-parse", source["commit"] + "^{tree}"],
                                   cwd=ROOT, text=True).strip()
    if tree != source["source_tree"]:
        raise SystemExit(f"source tree changed: {source['component']}")
    if not (ROOT / source["destination"]).is_dir():
        raise SystemExit(f"component missing: {source['component']}")
print("All five source histories and component roots are preserved.")
