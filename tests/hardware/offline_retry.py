"""Reproduce the 16 interrupted transfers from the PSP run on a disposable emulator stick."""

import json
import sys
from pathlib import Path

GAME = Path("/stick/PSP/GAME/SkiffOffline")
QUEUE = GAME / "queue.json"
IDS = range(1, 114, 7)  # PSP entries in the mixed synthetic library
PAYLOAD = b"Skiff offline test data. Not a game.".ljust(4096, b"\0") * 64


def interrupt(queue):
    # Only seed a fresh automated run, preserving its one successful installation.
    assert (GAME / "automated.txt").is_file()
    first, = queue["jobs"]
    assert first["id"] == first["rom_id"] == 1 and first["state"] == "done"
    for job_id, rom_id in enumerate(IDS[1:], 2):
        name = f"Offline {rom_id:05d}.iso"
        queue["jobs"].append(dict(
            first, id=job_id, rom_id=rom_id, title=f"Retry {job_id}",
            cover=f"/assets/romm/resources/offline/{rom_id}.png?v=1",
            file_name=name, target=f"ms0:/PSP/GAME/SkiffOffline/stick/ISO/{name}",
            state="failed", error=300, attempts=3,  # SKIFF_ERR_STORAGE_NO_MEDIA
        ))
    queue["next_id"] = len(IDS) + 1
    QUEUE.write_text(json.dumps(queue, separators=(",", ":")))


def verify(queue):
    installed = json.loads((GAME / "installed.json").read_bytes())["installed"]
    assert sorted(record["rom_id"] for record in installed) == list(IDS)
    assert [job["rom_id"] for job in queue["jobs"]] == list(IDS)
    assert all(job["state"] == "done" for job in queue["jobs"])
    for rom_id in IDS:
        assert (GAME / f"stick/ISO/Offline {rom_id:05d}.iso").read_bytes() == PAYLOAD
    for pattern in ("*.part", "*.resume"):
        assert not list((GAME / "stick").rglob(pattern))


if __name__ == "__main__":
    {"interrupt": interrupt, "verify": verify}[sys.argv[1]](json.loads(QUEUE.read_bytes()))
