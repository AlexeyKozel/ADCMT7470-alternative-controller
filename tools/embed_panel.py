"""Embed the self-contained instrument page in both native and ARM binaries."""
from pathlib import Path
import sys

page = Path("firmware/panel.html").read_bytes()
if sys.argv[1:] == ["--owner"]:
    link = b'<p><a href="/lxi/schemas/InstrumentIdentification/2.0">Identification schema (XSD)</a></p>'
    if page.count(link) != 1:
        raise ValueError("Update owner panel schema link selection")
    page = page.replace(link, b"")
elif sys.argv[1:]:
    raise ValueError("Unknown web panel profile")
for i in range(0,len(page),24):
    print(",".join(map(str,page[i:i+24]))+",")
