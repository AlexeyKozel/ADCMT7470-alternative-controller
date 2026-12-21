"""Rebuild from the declared file list and an empty HOME. No personal data."""
from pathlib import Path
import subprocess
import sys
import tempfile

from s9_owner import MANIFEST, PARTS, sources, stage


def test(sdk, pl, kit):
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp)
        root = base/"source"
        stage(root, {"sources": sources()})
        home = base/"home"
        home.mkdir()
        for path in ("build", "local", ".git", "firmware/s9_acal_seed.h", "scpi/ru.json"):
            if (root/path).exists():
                raise ValueError("Unexpected staged data: "+path)
        env = dict(PATH="/usr/bin:/bin", HOME=str(home), LC_ALL="C", PYTHONUTF8="1")
        new = base/"kit"
        command = [sys.executable, "-B", "tools/s9_owner.py", "build",
                   "--sdk", sdk, "--pl", pl, "--kit", new]
        subprocess.run(command, cwd=root, env=env, check=True)
        for name in (*PARTS, MANIFEST):
            if (new/name).read_bytes() != (kit/name).read_bytes():
                raise ValueError("Clean build differs: "+name)
        print("Clean owner build identical, including manifest")
        # A changed profile must fail without replacing the recorded baseline.
        original = (new/MANIFEST).read_bytes()
        (root/"hardware/antminer_s9/guard.xdc").write_bytes(b"# changed input\n")
        command[3] = "check"
        run = subprocess.run(command, cwd=root, env=env, capture_output=True)
        if not run.returncode or b"Owner manifest mismatch" not in run.stderr:
            raise ValueError("Unexpected verification result", run.stderr[-512:])
        if (new/MANIFEST).read_bytes() != original:
            raise ValueError("Verification changed the manifest")
        print("Changed XDC rejected, original manifest preserved")


if __name__=="__main__":
    test(*(Path(s).resolve() for s in sys.argv[1:]))
