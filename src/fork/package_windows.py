"""Assemble the DeskSkim x64 installer (and optionally a portable ZIP) from a completed Windows release build."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
from zipfile import ZipFile, ZIP_DEFLATED

QT_CONF = "[Paths]\nPrefix=.\nPlugins=plugins\nTranslations=translations\n"


def package(args):
    build = args.build
    files = {}

    def tree(directory, prefix=""):
        if not directory.is_dir():
            raise FileNotFoundError(directory)
        for path in directory.rglob("*"):
            if path.is_file():
                files[prefix + path.relative_to(directory).as_posix()] = path

    tree(build / "qt-depends")
    # Deployment normally selects Schannel on Windows. The audio receiver uses
    # the OpenSSL backend for ALPN and its PEM client identity.
    files["plugins/tls/qopensslbackend.dll"] = args.qt_sbom.parent / "plugins/tls/qopensslbackend.dll"
    for name in ("deskskim.exe", "deskskim-core.exe", "deskskim-daemon.exe",
                 "deskskim-clipboard.exe", "deskskim-audio-receiver.exe", "deskskim-phone.exe"):
        files[name] = build / "bin" / name
    for path in (build / "translations").glob("deskskim_*.qm"):
        files["translations/" + path.name] = path
    for name in ("libcrypto-3-x64.dll", "libssl-3-x64.dll"):
        files[name] = args.openssl_bin / name
    if not (args.msvc_redist / "vcruntime140.dll").is_file():
        raise SystemExit("MSVC x64 CRT redistributables are missing")
    for path in args.msvc_redist.glob("*.dll"):
        files[path.name] = path
    for name in ("Readme.md", "HelpMain.md", "Configuration.md", "Issues.md", "Security.md"):
        files["docs/" + name] = args.source / "docs" / name
    tree(args.source / "LICENSES", "licenses/Deskflow/")
    files["licenses/Deskflow/LICENSE"] = args.source / "LICENSE"
    tree(args.notices, "licenses/")
    for module in ("qtbase", "qtsvg", "qttranslations"):
        files["licenses/Qt/" + module + ".spdx"] = args.qt_sbom / f"{module}-6.9.3.spdx"
    for required in ("plugins/platforms/qwindows.dll", "plugins/tls/qopensslbackend.dll",
                     "plugins/imageformats/qsvg.dll", "Qt6Svg.dll",  # icons, switches and menu arrows
                     "translations/deskskim_en.qm", "translations/deskskim_zh_CN.qm", "Qt6Widgets.dll",
                     "licenses/Qt-LGPL-3.0-only.txt", "licenses/Qt-GPL-3.0-only.txt", "licenses/OpenSSL.txt"):
        if required not in files:
            raise SystemExit(f"Missing package input: {required}")
    if args.installer:
        installer(args, files)
    if args.output:
        portable(args, files)


def find_iscc(given):
    candidates = [given] if given else []
    candidates += [shutil.which("ISCC"), Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) /
                   "Inno Setup 6" / "ISCC.exe", Path(os.environ.get("ProgramFiles", r"C:\Program Files")) /
                   "Inno Setup 6" / "ISCC.exe"]
    if local_app_data := os.environ.get("LOCALAPPDATA"):
        candidates.append(Path(local_app_data) / "Programs" / "Inno Setup 6" / "ISCC.exe")
    for candidate in candidates:
        if candidate and Path(candidate).is_file():
            return Path(candidate)
    raise SystemExit("Inno Setup 6 (ISCC.exe) is required for --installer; pass --iscc")


def installer(args, files):
    """Stage the program folder and compile windows-installer.iss into <installer>.exe."""
    script = Path(__file__).with_name("windows-installer.iss")
    stopped = re.search(r'#define StopPrograms "(.*)"', script.read_text(encoding="utf-8-sig"))[1].split()
    for name in files:
        if re.fullmatch(r"deskskim[\w-]*\.exe", name) and name not in stopped:
            raise SystemExit(f"Add {name} to StopPrograms in {script.name}")
    iscc = find_iscc(args.iscc)
    output = args.installer.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent, prefix="deskskim-stage-") as scratch:
        stage = Path(scratch) / "DeskSkim"
        for name, path in files.items():
            target = stage / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, target)
        (stage / "qt.conf").write_text(QT_CONF, encoding="ascii")
        shutil.copy2(Path(__file__).with_name("WINDOWS.txt"), stage / "README.txt")
        subprocess.run([str(iscc), "/Q", f"/DAppVersion={args.version}", f"/DSourceDir={stage}",
                        f"/DOutputDir={output.parent}", f"/DOutputBase={output.stem}",
                        str(script)], check=True)
    if not output.is_file():
        raise SystemExit(f"Inno Setup did not write {output}")


def portable(args, files):
    args.output.parent.mkdir(parents=True, exist_ok=True)
    # Windows retains the file's ACL when renamed. Stage the file directly in
    # the release directory so the published ZIP inherits its read permissions.
    with tempfile.NamedTemporaryFile(dir=args.output.parent, suffix=".tmp", delete=False) as staged:
        working = Path(staged.name)
    try:
        with ZipFile(working, "w", ZIP_DEFLATED) as archive:
            for name, path in sorted(files.items()):
                archive.write(path, "DeskSkim/" + name)
            archive.writestr("DeskSkim/qt.conf", QT_CONF)
            archive.write(Path(__file__).with_name("WINDOWS.txt"), "DeskSkim/README.txt")
            if args.portable_settings:
                archive.write(args.portable_settings, "DeskSkim/settings/DeskSkim.conf")
        working.replace(args.output)
    finally:
        working.unlink(missing_ok=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("build", "source", "openssl-bin", "msvc-redist", "qt-sbom", "notices"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--installer", type=Path, help="Write the installer, e.g. dist/windows/DeskSkim-0.3.0-windows-x64-setup.exe")
    parser.add_argument("--version", help="Version shown by the installer, e.g. 0.3.0")
    parser.add_argument("--iscc", type=Path, help="Path to ISCC.exe when Inno Setup 6 is not in the usual place")
    parser.add_argument("--output", type=Path, help="Also write a portable ZIP")
    parser.add_argument("--portable-settings", type=Path, help="Seed an independent portable settings profile")
    arguments = parser.parse_args()
    if not arguments.installer and not arguments.output:
        parser.error("pass --installer, --output or both")
    if arguments.installer and not arguments.version:
        parser.error("--installer needs --version")
    package(arguments)
