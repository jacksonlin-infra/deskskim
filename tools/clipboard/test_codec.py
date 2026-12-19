"""Check the packaged worker without accessing a desktop clipboard."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def rgba_card(width, height):
    rows = bytearray()
    for y in range(height):
        rows.append(0)
        for x in range(width):
            rows.extend((x % 256, y % 256, (x ^ y) % 256, 128 if x < width // 2 else 255))
    return png_header(width, height) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")


def png_header(width, height):
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    args = parser.parse_args()
    binary = args.binary.resolve()
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder)
        source, target = work / "截图.png", work / "output.png"
        source.write_bytes(rgba_card(64, 48))
        command = [binary, "--convert", source, target]
        subprocess.run(command, check=True, timeout=10)
        original = target.read_bytes()
        assert original.startswith(b"\x89PNG"), "Missing PNG signature"
        for label, payload in [
            ("path", str(target).encode()), ("truncated", original[:34]),
            ("pixel-limit", png_header(100000, 100000) + chunk(b"IEND", b"")),
            ("unsupported", b"GIF89a" + b"\0" * 512), ("encoding-limit", bytes(32 * 1024 * 1024 + 1))
        ]:
            source.write_bytes(payload)
            result = subprocess.run(command, capture_output=True, timeout=10)
            if result.returncode != 1 or original != target.read_bytes():
                raise AssertionError(f"{label}: expected rejection and original output")
            print(f"PASS {label}, existing PNG retained")


if __name__ == "__main__":
    main()
