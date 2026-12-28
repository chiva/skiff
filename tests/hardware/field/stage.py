"""Build the field test's private Memory Stick and compile-time execution list."""
import hashlib
import ipaddress
import json
import zipfile
import zlib
from pathlib import Path

work = Path("build/field")
server = Path("build/integration")
lab = Path("build/lab/card")
seed = json.loads((work / "seed.json").read_text())
address = (server / "certs/server.san").read_text().split("IP:")[-1].strip()
if ipaddress.ip_address(address).is_loopback:
    raise SystemExit("A LAN test certificate is required")
card = work / "card"
app = card / "PSP/GAME/SkiffField"
data = card / "SkiffField"
app.mkdir(parents=True, exist_ok=True)
(app / "cacert.pem").write_bytes((server / "certs/ca.crt").read_bytes())
(app / "config.ini").write_text(f"[server]\nurl = https://{address}:8443\n\n"
                                "[log]\nlevel = debug\n\n[ui]\nlibrary_view = cards\n")
records = []
targets = []


def write(path, blob):
    dest = data / path
    dest.parent.mkdir(parents=True, exist_ok=True)
    dest.write_bytes(blob)


def installed(name, blob, missing=False):
    retro = name.endswith(".nes")
    if not missing:
        write(("ROMS/nes/" if retro else "ISO/") + name, blob)
    records.append(dict(rom_id=seed["ids"].get(name, 990001), title=name.rsplit(".", 1)[0],
                        file_name=name, path=("roms:/nes/" if retro else "games:/") + name,
                        system="nes" if retro else "psp", size=len(blob),
                        crc32=f"{zlib.crc32(blob):08x}", installed_ms=100 - len(records),
                        cover=seed["covers"].get(name, "")))


def allow(relative, blob):
    digest = f"0x{zlib.crc32(blob):08x}U"
    targets.append(f'{{"ms0:/SkiffField/{relative}", {len(blob)}, {digest}}},\n')


iso = (lab / "ISO/SkiffLabISO.iso").read_bytes()
old = iso + bytes(2048)  # A valid extra padding sector makes the server version an update.
installed("Field Recovery.iso", iso)
installed("Field Update.iso", old)
installed("Field Invalid.iso", bytes(65536))
installed("Field Retro.nes", b"Skiff installation information test")
installed("Field Missing.zso", (lab / "ISO/SkiffLabZSO.zso").read_bytes(), missing=True)
allow("ISO/Field Recovery.iso", iso)
allow("ISO/Field Update.iso", old)
allow("ISO/Field Update.iso", iso)
allow("ISO/Field Download.cso", (lab / "ISO/SkiffLabCSO.cso").read_bytes())
allow("ISO/Field Missing.zso", (lab / "ISO/SkiffLabZSO.zso").read_bytes())
allow("PSP/GAME/Field POPS/EBOOT.PBP", (lab / "PSP/GAME/SkiffLabPS1/EBOOT.PBP").read_bytes())
(work / "field_targets.h").write_text("".join(targets))
(app / "installed.json").write_text(json.dumps(dict(version=1, installed=records)) + "\n")
# A repeatable, isolated save for the standard integration server's synthetic save disc.
save = hashlib.shake_256(b"Skiff field").digest(512 * 1024)
write("PSP/SAVEDATA/SKIF00002DATA00/DATA.BIN", save)
# Headless only. Include a macOS sidecar like the one created on FAT over USB.
with zipfile.ZipFile(work / "restore.zip", "w") as archive:
    header = bytes.fromhex("0005160700020000") + b"Mac OS X        "
    archive.writestr("SKIF00002DATA00/._DATA.BIN", header.ljust(4096, b"\0"))
    archive.writestr("SKIF00002DATA00/DATA.BIN", save)
