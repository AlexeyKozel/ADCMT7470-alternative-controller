"""Offline owner isolation and qualification regression tests, no SDK needed."""
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import s9_bitstream
import s9_owner as owner


class OwnerChecks(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.kit = Path(tmp.name)
        for name in owner.PARTS:
            (self.kit/name).write_bytes(name.encode())
        self.inputs = dict(scope="owner",qualified=False,board="Ctrl41",
                           pl=dict(guard_ps=100,pinout="J7+J6"),tools={"Vivado":"2026.1"})
        self.file = self.kit/owner.MANIFEST
        self.file.write_bytes(owner.encode(dict(self.inputs,
            artifacts={name:owner.digest(self.kit/name) for name in owner.PARTS})))
        owner.check_kit(self.kit,self.inputs)

    def test_manifest(self):
        original = self.file.read_bytes()
        for field, change in (("scope","qualified"),("qualified",True),("board","other"),
                              ("pl",dict(guard_ps=0,pinout="J7+J6")),
                              ("pl",dict(guard_ps=100,pinout="J7")),("tools",{})):
            data=json.loads(original)
            data[field]=change
            self.file.write_bytes(owner.encode(data))
            with self.assertRaises(ValueError):
                owner.check_kit(self.kit,self.inputs)

    def test_tamper(self):
        for name in owner.PARTS:
            p=self.kit/name
            old=p.read_bytes()
            p.write_bytes(old+b"!")
            with self.assertRaises(ValueError):
                owner.check_kit(self.kit,self.inputs)
            p.write_bytes(old)

    def test_private_files(self):
        for name in ("references.s9p","web.verifier","signing.key","tls.key","operator.pub","host"):
            p=self.kit/name
            p.write_text("test")
            with self.assertRaises(ValueError):
                owner.check_kit(self.kit,self.inputs)
            p.unlink()
        self.assertNotIn("firmware/s9_acal_seed.h",owner.sources())

    def test_owner_arm_excludes_schema_and_bench(self):
        import subprocess
        import sys
        data = subprocess.check_output([sys.executable, "-B", "tools/embed_panel.py", "--owner"],
                                       cwd=owner.ROOT)
        page = bytes(int(x) for x in data.split(b",") if x.strip())
        self.assertIn(b"Initial Setup", page)
        self.assertNotIn(b"/lxi/schemas/", page)
        self.assertIn(b"/lxi/schemas/", (owner.ROOT/"firmware/panel.html").read_bytes())

    def test_profile_required_before_image(self):
        # The input directory is empty. No fallback to the repository or HOME.
        with self.assertRaises(FileNotFoundError):
            owner.image(self.kit, self.inputs, self.kit, self.kit,
                        self.kit, 59, self.kit/"out")
        self.assertFalse((self.kit/"out").exists())

    def test_qualified_path(self):
        self.assertEqual(s9_bitstream.HASHES["s9edge"],
                         "a1b9b6e986f03f1d36c22f39ce8f8423db81a935652bb77638f9aa5e1f2f641e")
        with patch.object(Path,"read_bytes",return_value=b"not a qualified bitstream"):
            with self.assertRaisesRegex(ValueError,"unqualified bitstream"):
                s9_bitstream.pcap("s9edge")
        for release in ("PL=owner","PL=s9edge\nPL=s9edge","PL=../s9edge"):
            with self.assertRaises(ValueError):
                s9_bitstream.profile(release)


if __name__=="__main__":
    unittest.main()
