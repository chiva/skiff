"""Run inside the disposable RomM container after the standard seed."""
import asyncio
import json
import os
import shutil
import sys
from pathlib import Path

sys.path.insert(0, "/")
import seed  # noqa: E402

auth = seed.basic_auth(os.environ["SKIFF_ADMIN_USER"], os.environ["SKIFF_ADMIN_PASSWORD"])
names = {
    "psp": ["Field Recovery.iso", "Field Update.iso", "Field Download.cso", "Field Missing.zso"],
    "psx": ["Field POPS.pbp"],
    "nes": ["Field Retro.nes"],
}
for slug, files in names.items():
    for name in files:
        dest = seed.ROMS_DIR / slug / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        if name.endswith(".nes"):
            dest.write_bytes(b"Skiff installation information test")
        else:
            shutil.copyfile(Path("/tmp/skiff-field") / name.split(".")[-1], dest)

asyncio.run(seed.scan(seed.session_cookie(auth), *names))
ids = {}
for slug, files in names.items():
    _, group = seed.find_roms(auth, files, slug)
    ids.update(zip(files, group))
covers = {}
for i, (name, rom_id) in enumerate(ids.items()):
    covers[name] = seed.set_cover(auth, rom_id, name, seed.COVER_SEED + 100 + i)
_, others = seed.find_roms(auth, [seed.PAYLOAD_NAME, seed.SAVE_DISC_NAME, seed.CONVERT_DISCS[1][0] + ".chd"])
seed.create_collection(auth, "Field Tests", [*ids.values(), *others])
seed.create_favourites(auth, "Field Favourites", list(ids.values()))
print(json.dumps({"ids": ids, "covers": covers}))
