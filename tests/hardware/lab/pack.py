"""Pack only the four Launch Lab targets and generate the probe's allowlist."""
import ctypes
import zlib
from pathlib import Path

import ps1
import make_launch_disc as disc


class Lz4:
    """Raw LZ4 blocks, as used in ZSO. liblz4 is present in skiff-host."""
    lib = ctypes.CDLL("liblz4.so.1")

    def compress(self, block):
        buf = ctypes.create_string_buffer(self.lib.LZ4_compressBound(len(block)))
        n = self.lib.LZ4_compress_default(block, buf, len(block), len(buf))
        assert n > 0
        return buf.raw[:n]

    def decompress(self, block, size):
        buf = ctypes.create_string_buffer(size)
        assert self.lib.LZ4_decompress_safe(block, buf, len(block), size) == size
        return buf.raw


def main():
    work = Path("build/lab")
    files = []
    for kind in ("ISO", "CSO", "ZSO"):
        tree = work / kind / "disc"
        pattern = tree / disc.PATTERN_PATH
        pattern.parent.mkdir(exist_ok=True)
        pattern.write_bytes(disc.pattern(disc.PATTERN_BYTES))
        image = work / kind / "disc.iso"
        disc.write_iso(tree, image)
        data = image.read_bytes()
        if kind != "ISO":
            codec = Lz4() if kind == "ZSO" else None
            packed = disc.compress_cso(data, codec)
            unpacked = disc.decompress_cso(packed, codec)
            assert unpacked == data
            if codec:
                (work / "unpacked.iso").write_bytes(unpacked)
            data = packed
        files.append((kind, f"/ISO/SkiffLab{kind}.{kind.lower()}", data))

    files.append(("PBP", "/PSP/GAME/SkiffLabPS1/EBOOT.PBP", ps1.build(work)))
    header = ""
    for kind, path, data in files:
        dest = work / "card" / path.lstrip("/")
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
        crc = zlib.crc32(data)
        header += f'{{"{path}", SKIFF_ROMM_FORMAT_{kind}, {len(data)}, 0x{crc:08x}U}},\n'
        print(path, len(data), f"{crc:08x}")
    (work / "targets.h").write_text(header)


if __name__ == "__main__":
    main()
