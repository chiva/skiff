"""Read back the Field collection over the PSP's TLS endpoint before installation."""
import http.client
import json
import ssl
import urllib.parse
from pathlib import Path

server = Path("build/integration")
lab = Path("build/lab/card")
field = Path("build/field")
seed = json.loads((field / "seed.json").read_text())
romm = json.loads((server / "romm.json").read_text())
host = (server / "certs/server.san").read_text().split("IP:")[-1].strip()
context = ssl.create_default_context(cafile=str(server / "certs/ca.crt"))
session = http.client.HTTPSConnection(host, 8443, timeout=15, context=context)
headers = {"Authorization": "Bearer " + romm["collections_token"]}
for name, rom_id in seed["ids"].items():
    ext = name.rsplit(".", 1)[1]
    if ext == "nes":
        expected = b"Skiff installation information test"
    elif ext == "pbp":
        expected = (lab / "PSP/GAME/SkiffLabPS1/EBOOT.PBP").read_bytes()
    else:
        expected = (lab / f"ISO/SkiffLab{ext.upper()}.{ext}").read_bytes()
    session.request("GET", f"/api/roms/{rom_id}/content/{urllib.parse.quote(name)}", headers=headers)
    response = session.getresponse()
    if response.status != 200 or response.read(len(expected) + 1) != expected:
        raise SystemExit(f"Unexpected download for {name} (HTTP {response.status})")
    print(f"{name} verified over HTTPS ({len(expected)} bytes)")
session.close()
