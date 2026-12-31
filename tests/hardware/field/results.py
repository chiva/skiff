"""Read only test-owned files. No credentials or paths derived from a manifest."""
import hashlib
import json
import struct
import sys
import zlib
from pathlib import Path

root = Path(sys.argv[1])
app = root / "PSP/GAME/SkiffField"
data = root / "SkiffField"
lab = Path("build/lab/card")
initial = Path("build/field/card/SkiffField")
failed = []


def private(path):
    if not path.resolve().is_relative_to(root.resolve()):
        raise SystemExit("Path outside test volume")
    for item in (path, *path.parents):
        if item == root:
            break
        if item.is_symlink():
            raise SystemExit("Symlink in test tree")
    return path


def checksum(path):
    crc = 0
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(65536), b""):
            digest.update(chunk)
            crc = zlib.crc32(chunk, crc)
    return digest.hexdigest(), f"{crc:08x}"


def slow_conversion_matches(path, iso):
    """Check only the small v1 CSO produced by the slow conversion fixture."""
    if iso["size"] != 65536 or not 156 <= path.stat().st_size <= 131072:
        return False
    data = path.read_bytes()
    if struct.unpack_from("<4sIQIBB", data) != (b"CISO", 24, 65536, 2048, 1, 0):
        return False
    offsets = struct.unpack_from("<33I", data, 24)
    digest = hashlib.sha1()
    for entry, following in zip(offsets, offsets[1:]):
        start, end = entry & 0x7fffffff, following & 0x7fffffff
        if not 156 <= start < end <= len(data):
            return False
        block = data[start:end]
        if not entry & 0x80000000:
            decoder = zlib.decompressobj(-15)
            try:
                block = decoder.decompress(block, 2049)
            except zlib.error:
                return False
            if not decoder.eof:
                return False
        if len(block) != 2048:
            return False
        digest.update(block)
    return digest.hexdigest() == iso["sha1"]


warning = private(app / "warning.rgba")
if warning.is_file():
    stride = 480 * 24 * 4
    if warning.stat().st_size != stride * 3:
        failed.append("incomplete warning capture")
    else:
        pixels = warning.read_bytes()
        changes = [sum(pixels[i:i+3] != pixels[i+stride:i+stride+3]
                       for i in range(start, start + stride, 4))
                   for start in (0, stride)]
        print("Warning RGB pixels changed on redraw and flush:", *changes)
        if any(changes) or max(pixels[::4]) < 128:
            failed.append("warning rendering")


manifest = json.loads(private(app / "installed.json").read_text())["installed"]
print(f"{len(manifest)} private installation records")
queue = private(app / "queue.json")
if queue.is_file():
    for job in json.loads(queue.read_text())["jobs"]:
        print("Job", int(job["id"]), "ROM", int(job["rom_id"]), "state", job["state"],
              "attempts", job.get("attempts", 0), "error", job.get("error", 0))

save = "PSP/SAVEDATA/SKIF00002DATA00/DATA.BIN"
known = {
    "ISO/Field Recovery.iso": [lab / "ISO/SkiffLabISO.iso"],
    "ISO/Field Update.iso": [initial / "ISO/Field Update.iso", lab / "ISO/SkiffLabISO.iso"],
    "ISO/Field Download.cso": [lab / "ISO/SkiffLabCSO.cso"],
    "ISO/Field Missing.zso": [lab / "ISO/SkiffLabZSO.zso"],
    "PSP/GAME/Field POPS/EBOOT.PBP": [lab / "PSP/GAME/SkiffLabPS1/EBOOT.PBP"],
    "ROMS/nes/Field Retro.nes": [initial / "ROMS/nes/Field Retro.nes"],
    save: [initial / save],
}
payload = "ISO/Skiff Test Payload.iso"
converted = "ISO/Skiff Convert Slow.cso"
for name in [*known, payload, converted]:
    file = private(data / name)
    logical = name.replace("ISO/", "games:/").replace("PSP/GAME/", "ps1games:/").replace(
        "ROMS/", "roms:/")
    record = next((r for r in manifest if r["path"] == logical), None)
    if not file.is_file():
        print(name, "absent")
        if record or name == save:
            failed.append(name)
        continue
    if name == converted:
        seed = json.loads(Path("build/integration/romm.json").read_text())
        ok = slow_conversion_matches(file, seed["convert"]["slow"]["iso"])
    elif name == payload:
        seed = json.loads(Path("build/integration/romm.json").read_text())
        ok = file.stat().st_size == seed["size"] and checksum(file)[1] == seed["crc32"]
    else:
        actual = checksum(file)
        ok = any(actual == checksum(original) for original in known[name])
    if name != save:
        ok = ok and record and record["size"] == file.stat().st_size
    if not ok:
        failed.append(name)
    print(name, file.stat().st_size, "bytes", "OK" if ok else "CHECK")
if failed:
    raise SystemExit("Review: " + ", ".join(failed))
