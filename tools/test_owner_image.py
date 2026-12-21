"""Exercise private assembly twice with a disposable profile. No board access."""
from pathlib import Path
import sys
import tempfile

from initial_setup import create
from s9_web_identity import provision
from s9_owner import context, check_kit, image, digest


def test(sdk, pl, kit):
    inputs = context(pl,sdk)
    check_kit(kit,inputs)
    with tempfile.TemporaryDirectory() as name:
        base=Path(name)
        user=base/"personal"
        create(user,123456789,60,None,None,"192.0.2.10")
        provision(user/"web","123456789","192.0.2.10")
        for filename in ("host","operator.pub","signing.pub"):
            (user/filename).write_bytes(b"TEST ONLY "+filename.encode())
        for version in ("first","second"):
            with tempfile.TemporaryDirectory() as work:
                image(Path(work),inputs,sdk,kit,user,59,base/version)
            print(version, digest(base/version/"slot.bin"), flush=True)
        for file in ("slot.bin","release-id","rootfs.json","base-id"):
            if digest(base/"first"/file)!=digest(base/"second"/file):
                raise ValueError("Non-reproducible private output: "+file)


if __name__=="__main__":
    test(*(Path(s).resolve() for s in sys.argv[1:]))
