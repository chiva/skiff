#!/usr/bin/env python3
"""Approve one displayed PSP code only on the current temporary local RomM."""
import base64
import getpass
import hashlib
import http.client
import json
import re
import ssl
from pathlib import Path

root = Path(__file__).resolve().parents[1]
server = root / "build/integration"
ca = server / "certs/ca.crt"
session = root / "build/field/session.sha256"
checks = dict(line.split("  ", 1)[::-1] for line in session.read_text().splitlines())
for source in (ca, server / "romm.env"):
    if checks.get(str(source.relative_to(root))) != hashlib.sha256(source.read_bytes()).hexdigest():
        raise SystemExit("This server belongs to a different test run.")
env = dict(line.split("=", 1) for line in (server / "romm.env").read_text().splitlines())
code = getpass.getpass("Code from Skiff Field Test on your PSP: ").strip().upper()
if not re.fullmatch(r"[A-Z0-9]{8}", code):
    raise SystemExit("Expected the eight characters on the PSP.")
auth = (env["SKIFF_ADMIN_USER"] + ":" + env["SKIFF_ADMIN_PASSWORD"]).encode()
client = http.client.HTTPSConnection("127.0.0.1", 8443, timeout=10,
                                     context=ssl.create_default_context(cafile=str(ca)))
body = {"user_code": code, "approved_scopes": [
    "platforms.read", "roms.read", "assets.read", "assets.write",
    "devices.read", "devices.write", "collections.read",
]}
client.request("POST", "/api/auth/device/approve", json.dumps(body),
               {"Authorization": "Basic " + base64.b64encode(auth).decode(),
                "Content-Type": "application/json"})
status = client.getresponse().status
client.close()
if status != 200:
    raise SystemExit(f"Test server refused the code (HTTP {status}). Check the PSP and retry.")
print("Approved on the disposable local RomM. Wait for Skiff to open Home.")
