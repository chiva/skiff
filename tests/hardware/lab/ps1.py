"""One fixed, original homebrew disc. Layout documented in docs/development/pops.md."""
import struct
import subprocess
import tempfile
import zlib
from pathlib import Path

TITLE = b"Skiff Lab PS1"
DISC = b"SLUS98764"
ENTRY = 0x80010000
BLOCK = 16 * 2352


def msf(frame):
    def bcd(n):
        return n // 10 * 16 + n % 10

    return bytes(map(bcd, (frame // 4500, frame // 75 % 60, frame % 75)))


def xa_sectors(iso):
    """Expand ISO sectors to raw Mode 2 Form 1, with CD-ROM EDC and P/Q parity."""
    edc_table, double, third = [], [], [0] * 256
    for i in range(256):
        r = i
        for _ in range(8):
            r = (r >> 1) ^ (0xD8018001 if r & 1 else 0)
        edc_table.append(r)
        double.append((i << 1) ^ (0x11D if i & 128 else 0))
        third[i ^ double[i]] = i

    def parity(data, rows, cols, stride, step):
        out = bytearray(rows * 2)
        for row in range(rows):
            pos = (row // 2) * stride + row % 2
            a = b = 0
            for _ in range(cols):
                value = data[pos]
                a = double[a ^ value]
                b ^= value
                pos = (pos + step) % (rows * cols)
            out[row] = third[double[a] ^ b]
            out[row + rows] = out[row] ^ b
        return out

    sync = b"\0" + b"\xff" * 10 + b"\0"
    for start in range(0, len(iso), 2048):
        data = bytearray(4) + b"\0\0\x08\0" * 2 + iso[start:start + 2048]
        edc = 0
        for byte in data[4:]:
            edc = (edc >> 8) ^ edc_table[(edc ^ byte) & 255]
        data.extend(struct.pack("<I", edc))
        data.extend(parity(data, 86, 24, 2, 86))
        data.extend(parity(data, 52, 43, 86, 88))
        data[:4] = msf(150 + start // 2048) + b"\x02"
        yield sync + data


def make_disc(code):
    assert 0 < len(code) <= 2048
    exe = bytearray(2048)
    exe[:8] = b"PS-X EXE"
    struct.pack_into("<4I", exe, 16, ENTRY, 0, ENTRY, 2048)
    struct.pack_into("<I", exe, 0x30, 0x801fff00)
    with tempfile.TemporaryDirectory() as work:
        root = Path(work)
        (root / "SLUS_987.64").write_bytes(exe + code.ljust(2048, b"\0"))
        (root / "SYSTEM.CNF").write_bytes(
            b"BOOT = cdrom:\\SLUS_987.64;1\r\nTCB = 4\r\nEVENT = 10\r\nSTACK = 801FFF00\r\n"
        )
        (root / "PAD.BIN").write_bytes(bytes(1024 * 2048))
        iso = subprocess.check_output(["genisoimage", "-quiet", "-iso-level", "1",
                                       "-sysid", "PLAYSTATION", "-V", "SKIFFLAB", work])
    assert b"SLUS_987.64;1" in iso[:20 * 2048 * 2] and code in iso
    return b"".join(xa_sectors(iso))


def sfo():
    fields = [
        ("BOOTABLE", 1, 4), ("CATEGORY", b"ME", 4), ("DISC_ID", DISC, 16),
        ("DISC_VERSION", b"1.00", 8), ("LICENSE", b"Skiff", 512),
        ("PARENTAL_LEVEL", 3, 4), ("PSP_SYSTEM_VER", b"3.01", 8),
        ("REGION", 0x8000, 4), ("TITLE", TITLE, 128),
    ]
    table = struct.pack("<4s4I", b"\0PSF", 0x101, 0xa4, 0x100, len(fields))
    keys = values = b""
    for key, value, capacity in fields:
        numeric = isinstance(value, int)
        data = struct.pack("<I", value) if numeric else value + b"\0"
        table += struct.pack("<HHIII", len(keys), 0x404 if numeric else 0x204,
                             len(data), capacity, len(values))
        keys += key.encode() + b"\0"
        values += data.ljust(capacity, b"\0")
    result = (table + keys).ljust(256, b"\0") + values
    assert len(result) == 944
    return result


def splash():
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", 480, 272, 8, 0, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress((b"\0" + bytes([32]) * 480) * 272))
    png += chunk(b"IEND", b"")
    return struct.pack("<8s4I", b"STARTDAT", 1, 1, 80, len(png)).ljust(80, b"\0") + png


def build(work):
    raw = make_disc((work / "disc.bin").read_bytes())
    header = bytearray(0x100000)
    header[:12] = b"PSISOIMG0000"
    header[0x400:0x40b] = b"_SLUS_98764"
    header[0x122c:0x122c + len(TITLE)] = TITLE
    struct.pack_into("<I", header, 0xbfc, len(header))
    struct.pack_into("<H", header, 0x1228, 0x7ff)
    for i, position in enumerate((b"\1\x20\0", b"\1\0\0", msf(len(raw) // 2352 + 150), msf(150))):
        struct.pack_into("<BBB4x3s", header, 0x800 + i * 10, 0x41, 0, (0xa0, 0xa1, 0xa2, 1)[i], position)
    blocks = bytearray()
    for start in range(0, len(raw), BLOCK):
        data = raw[start:start + BLOCK].ljust(BLOCK, b"\0")
        compressed = zlib.compress(data, level=1, wbits=-15)
        assert len(compressed) < BLOCK and zlib.decompress(compressed, -15) == data
        struct.pack_into("<IH", header, 0x4000 + 32 * (start // BLOCK), len(blocks), len(compressed))
        blocks.extend(compressed)
    blocks.extend(bytes(-len(blocks) % 16))
    end = len(header) + len(blocks)
    tail = splash()
    struct.pack_into("<I", header, 12, end)
    struct.pack_into("<I", header, 0x1220, end + len(tail))
    loader = (work / "loader.prx").read_bytes()
    assert loader.startswith(b"\x7fELF") and b"scePopsMan" in loader
    pbp = struct.pack("<4s9I", b"\0PBP", 0x10000, 40, *([984] * 6), 0x10000) + sfo() + loader
    assert len(pbp) < 0x10000
    return pbp.ljust(0x10000, b"\0") + header + blocks + tail
