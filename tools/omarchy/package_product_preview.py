#!/usr/bin/env python3
"""Package the DeskSkim Omarchy client."""

import argparse
import gzip
import hashlib
import io
from pathlib import Path
import tarfile
import tempfile


ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
BINARIES = (
    "deskskim-waynergy", "deskskim-omarchy-extension", "deskskim-clipboard", "deskskim-audio-receiver",
    "deskskim-audio-sender", "deskskim-phone",
)


def package(binaries, destination):
    license_dir = ROOT / "src/omarchy-clipboard"
    entries = {
        "README.md": (HERE / "PRODUCT-PREVIEW.md", 0o644),
        "desk_client.py": (HERE / "desk_client.py", 0o644),
        "check_session.py": (HERE / "check_session.py", 0o644),
        "product_discovery.py": (HERE / "product_discovery.py", 0o644),
        "product-languages.json": (HERE / "product-languages.json", 0o644),
        "product_view.py": (HERE / "product_view.py", 0o644),
        "product_theme.py": (HERE / "product_theme.py", 0o644),
        "product_phone.py": (HERE / "product_phone.py", 0o644),
        "product_desktop.py": (HERE / "product_desktop.py", 0o644),
        "app-icon.png": (ROOT / "src/fork/product-ui/app-icon.png", 0o644),
        "licenses/DeskSkim.txt": (license_dir / "LICENSE", 0o644),
        "licenses/Waynergy-MIT.txt": (license_dir / "WAYNERGY-LICENSE", 0o644),
        "licenses/Waynergy-NOTICES.txt": (license_dir / "THIRD-PARTY-NOTICES.txt", 0o644),
        "licenses/QR-Code-generator-MIT.txt": (ROOT / "src/fork/licenses/QR-Code-generator-MIT.txt", 0o644),
    }
    for license_path in (ROOT / "upstream/deskflow/LICENSES").glob("*.txt"):
        entries[f"licenses/Deskflow/{license_path.name}"] = (license_path, 0o644)
    for name in BINARIES:
        path = binaries / name
        # ELF64, little-endian and e_machine == EM_X86_64.
        with path.open("rb") as file:
            header = file.read(20)
        if not header.startswith(b"\x7fELF\x02\x01") or header[18:20] != b"\x3e\x00":
            raise ValueError(f"{name} is not an x86_64 Linux build")
        entries[f"bin/{name}"] = (path, 0o755)
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=destination.parent, delete=False) as scratch:
        temp = Path(scratch.name)
        try:
            with gzip.GzipFile(filename="", fileobj=scratch, mode="wb", mtime=0) as stream:
                with tarfile.open(fileobj=stream, mode="w") as archive:
                    for name, (path, mode) in sorted(entries.items()):
                        data = path.read_bytes()
                        entry = tarfile.TarInfo(f"DeskSkim/{name}")
                        entry.size = len(data)
                        entry.mode = mode
                        archive.addfile(entry, io.BytesIO(data))
            scratch.close()
            temp.chmod(0o644)
            temp.replace(destination)
        finally:
            temp.unlink(missing_ok=True)
    return hashlib.sha256(destination.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    checksum = package(args.bin, args.output)
    print(f"{checksum}  {args.output.name}")


if __name__ == "__main__":
    main()
