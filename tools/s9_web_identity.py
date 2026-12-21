"""Provision a per-instrument TLS identity and initial password outside Git, once."""
from pathlib import Path
import hashlib
import os
import secrets
import subprocess
import sys


def provision(folder, serial, address):
    os.umask(0o077)
    folder.mkdir(mode=0o700,parents=True,exist_ok=True)
    name=f"adcmt7470m-{serial}"
    key,cert,secret,verifier=[folder/n for n in ("tls.key","tls.crt","web-password.txt","web.verifier")]
    if not any(f.exists() for f in (key,cert,secret,verifier)):
        subprocess.run(["openssl","req","-x509","-newkey","ec","-pkeyopt","ec_paramgen_curve:prime256v1",
                        "-nodes","-sha256","-days","825","-subj",f"/CN={name}.local",
                        "-addext",f"subjectAltName=IP:{address},DNS:{name}.local,DNS:{name}",
                        "-addext","basicConstraints=critical,CA:FALSE",
                        "-addext","keyUsage=critical,digitalSignature",
                        "-addext","extendedKeyUsage=serverAuth",
                        "-keyout",key,"-out",cert],check=True)
        password=secrets.token_urlsafe(18)
        salt=secrets.token_bytes(16)
        secret.write_text(password+"\n",encoding="ascii")
        verifier.write_bytes(salt+hashlib.pbkdf2_hmac("sha256",password.encode(),salt,600000))
    if not all(p.is_file() for p in (key,cert,verifier)) or verifier.stat().st_size!=48:
        raise ValueError("incomplete web identity")
    subprocess.run(["openssl","x509","-in",cert,"-noout","-fingerprint","-sha256","-checkend","86400"],check=True)


