"""Generate the Service schema and update its Studio and release consumers."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
subprocess.run([sys.executable, str(ROOT / "service/scripts/export_openapi.py")], check=True)
data = (ROOT / "service/contracts/openapi.json").read_bytes()
(ROOT / "studio/contracts/openapi.json").write_bytes(data)
digest = hashlib.sha256(data).hexdigest()
for relative in ("studio/contracts/openapi.lock.json", "distribution/openocean-distribution.lock.json"):
    path = ROOT / relative
    lock = json.loads(path.read_text())
    if relative.startswith("studio/"):
        lock["openapi_sha256"] = digest
    else:
        lock["components"]["service"]["openapi_sha256"] = digest
    path.write_text(json.dumps(lock, indent=2) + "\n")
subprocess.run(["npm.cmd" if sys.platform == "win32" else "npm", "run", "generate:api"],
               cwd=ROOT / "studio", check=True)
