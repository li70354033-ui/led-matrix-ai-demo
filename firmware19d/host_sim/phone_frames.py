"""Check phone canvas frames against the C controller without any physical hardware."""
from pathlib import Path
import subprocess, json
from tempfile import TemporaryDirectory
from .test_d1_console import build, PANEL_GRANT, PANEL_RESUME

if __name__ == "__main__":
    with TemporaryDirectory(prefix="d1-frames-") as work:
        build(Path(work))
        subprocess.run(["node", str(Path(__file__).with_suffix(".cjs")), work, json.dumps(PANEL_GRANT), json.dumps(PANEL_RESUME)], check=True, timeout=180)

