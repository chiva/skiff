"""A private installation manifest for the verified Launch Lab games."""
import json
import zlib
from pathlib import Path

card = Path("build/lab/card")
dest = Path("build/psp-release/pbp/skiff_launcher_test")
records = []
for i, kind in enumerate(("ISO", "CSO", "ZSO", "PS1"), start=1):
    pops = kind == "PS1"
    name = "EBOOT.PBP" if pops else f"SkiffLab{kind}.{kind.lower()}"
    relative = "SkiffLabPS1/" + name if pops else name
    data = (card / ("PSP/GAME" if pops else "ISO") / relative).read_bytes()
    records.append(dict(rom_id=i, title="Skiff Lab " + kind, file_name=name,
                        path=("ps1games:/" if pops else "games:/") + relative,
                        system="psx" if pops else "psp", size=len(data),
                        crc32=f"{zlib.crc32(data):08x}", installed_ms=5 - i))
(dest / "installed.json").write_text(json.dumps(dict(version=1, installed=records)) + "\n")
(dest / "config.ini").write_text("[ui]\nstart_offline = on\nlibrary_view = cards\n")
