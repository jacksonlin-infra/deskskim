"""Run the DeskSkim Windows package against a private OpenSSH window station."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from windows_isolated_ctest import check_service_station


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("package", type=Path)
    parser.add_argument("fixtures", type=Path, nargs="+")
    args = parser.parse_args()
    check_service_station()
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        with ZipFile(args.package) as archive:
            archive.extractall(root)
        app = root / "DeskSkim/deskskim-clipboard.exe"
        output = root / "saved.png"
        for fixture in args.fixtures:
            reference = fixture.resolve()
            subprocess.run([app, "--copy-image", reference], check=True, timeout=20)
            subprocess.run([app, "--save-image", output], check=True, timeout=20)
            result = subprocess.check_output([
                "powershell.exe", "-NoProfile", "-NonInteractive", "-STA", "-ExecutionPolicy", "RemoteSigned",
                "-File", Path(__file__).with_name("windows-pixels.ps1"), reference, output
            ], timeout=30)
            print(json.dumps({"sample": fixture.name, **json.loads(result)}))
        original = output.read_bytes()
        subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-STA", "-Command",
                        "Add-Type -AssemblyName PresentationCore; [Windows.Clipboard]::SetText('C:\\fixture.png')"],
                       check=True, timeout=10)
        result = subprocess.run([app, "--save-image", output], timeout=10)
        assert result.returncode == 1 and output.read_bytes() == original, "Text-path control"
        print("Text path rejected and previous output preserved")


if __name__ == "__main__":
    main()
