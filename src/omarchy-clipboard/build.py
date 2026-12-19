#!/usr/bin/env python3
"""Build just the experimental Waynergy client and its clipboard helper, outside the source tree."""
import argparse
import hashlib
from pathlib import Path
import shlex
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--source", required=True, type=Path, help="Waynergy 0.0.17 source, left untouched")
parser.add_argument("--output", required=True, type=Path, help="Dedicated output directory")
parser.add_argument("--authenticated-fork", type=Path, help="Staged DeskSkim tree for the authenticated Omarchy build")
args = parser.parse_args()
base, output = args.source.resolve(), args.output.resolve()
if output == base or output.is_relative_to(base) or base.is_relative_to(output):
    parser.error("Keep the output separate from the input tree")
output.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=output) as work:
    work = Path(work)
    for row in (HERE / "source.sha256").read_text().splitlines():
        name, expected = row.split()
        origin = base / name
        if name == "src/main.c" and (base / "src/main.c.orig").is_file():
            origin = base / "src/main.c.orig"
        content = origin.read_bytes().replace(b"\r\n", b"\n")
        if hashlib.sha256(content).hexdigest() != expected:
            raise SystemExit(f"Incompatible Waynergy 0.0.17 input: {name}")
        path = work / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)
    patch = "waynergy-extension.patch" if args.authenticated_fork else "waynergy-clipboard.patch"
    subprocess.run(["patch", "--batch", "--fuzz=0", "-p1", "-i", HERE/patch], cwd=work, check=True)
    if args.authenticated_fork:
        subprocess.run(["patch", "--batch", "--fuzz=0", "-p1", "-i", HERE/"waynergy-input-release.patch"],
                       cwd=work, check=True)
    for xml in sorted((work / "protocol").glob("*.xml")):
        for action, suffix in (("client-header","-client-protocol.h"), ("private-code","-protocol.c")):
            subprocess.run(["wayland-scanner", action, xml, work/(xml.stem + suffix)], check=True)
    version = "DeskSkim-extension/0.0.17" if args.authenticated_fork else "DeskSkim-clipboard/0.0.17"
    (work/"ver.h").write_text(f'#define WAYNERGY_VERSION_STR "{version}"\n')
    tls = ["openssl"] if args.authenticated_fork else ["libtls", "libpng"]
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "wayland-client", "xkbcommon", *tls], text=True))
    cmd = ["cc", "-std=gnu17", "-O2", f"-ffile-prefix-map={work}=waynergy-0.0.17", f"-ffile-prefix-map={HERE}=deskskim-clipboard",
           "-D_GNU_SOURCE", "-DUSYNERGY_LITTLE_ENDIAN", "-I", work, "-I", work/"include", "-I", HERE]
    sources = sorted(p for p in (work/"src").glob("*.c") if p.name not in ("mapper.c", "clip-update.c"))
    support = "pinned_tls.c" if args.authenticated_fork else "bitmap.c"
    subprocess.run([*cmd, *sources, *sorted(work.glob("*-protocol.c")), HERE/support, *flags, "-o", work/"deskskim-waynergy"], check=True)
    if not args.authenticated_fork:
        subprocess.run([*cmd, work/"src/clip-update.c", "-o", work/"deskskim-waynergy-update"], check=True)
        (work/"deskskim-waynergy-update").replace(output/"deskskim-waynergy-update")
    if args.authenticated_fork:
        fork = args.authenticated_fork.resolve()
        clipboard = fork / "src/apps/deskskim-clipboard"
        audio = fork / "src/apps/deskskim-audio"
        actions = fork / "src/apps/deskskim-actions"
        data = Path(subprocess.check_output(["pkg-config", "--variable=pkgdatadir", "wayland-protocols"], text=True).strip())
        xml = data / "staging/ext-data-control/ext-data-control-v1.xml"
        subprocess.run(["wayland-scanner", "client-header", xml, work/"ext-data-control-v1-client-protocol.h"], check=True)
        subprocess.run(["wayland-scanner", "private-code", xml, work/"ext-data-control-v1.c"], check=True)
        subprocess.run(["cc", "-O2", "-c", work/"ext-data-control-v1.c", "-o", work/"ext-data-control-v1.o"], check=True)
        qt_packages = ["Qt6Widgets", "Qt6Network", "Qt6DBus", "wayland-client"]
        qt = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", *qt_packages], text=True))
        qt_includes = shlex.split(subprocess.check_output(["pkg-config", "--cflags-only-I", *qt_packages], text=True))
        qt_libexec = Path(subprocess.check_output(["qmake6", "-query", "QT_HOST_LIBEXECS"], text=True).strip())
        area_capture_moc = work / "moc_areacapture.cpp"
        subprocess.run([qt_libexec / "moc", "-DQ_OS_LINUX", *qt_includes, clipboard / "areacapture.h",
                        "-o", area_capture_moc], check=True)
        exe = "deskskim-omarchy-extension"
        subprocess.run(["c++", "-std=c++20", "-O2", "-fPIC", "-I", work, "-I", clipboard, "-I", audio, "-I", actions, "-I", fork/"src/lib",
                        HERE/"extension.cpp", clipboard/"image.cpp", clipboard/"clipboardsession.cpp",
                        clipboard/"codecworker.cpp", clipboard/"waylandselection.cpp", clipboard/"areacapture.cpp", area_capture_moc,
                        audio/"helper.cpp", *(actions/file for file in ("lock.cpp", "lock_client.cpp", "lock_platform.cpp", "key_actions.cpp", "key_platform.cpp")),
                        work/"ext-data-control-v1.o", *qt, "-o", work/exe], check=True)
        receiver = "deskskim-audio-receiver"
        audio_qt = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "Qt6Network", "Qt6DBus"], text=True))
        subprocess.run(["c++", "-std=c++20", "-O2", "-fPIC", "-I", fork/"src/lib",
                        *(audio/file for file in ("receive.cpp", "desktop_state.cpp", "route.cpp", "pcm.cpp",
                                                   "wire.cpp", "output_pipewire.cpp")),
                        *audio_qt, "-o", work/receiver], check=True)
        worker = "deskskim-clipboard"
        subprocess.run(["c++", "-std=c++20", "-O2", "-fPIC", "-I", clipboard, "-I", actions, "-I", fork/"src/lib", "-DDESKSKIM_DESKTOP_PEER",
                        *(actions/file for file in ("peer_worker.cpp", "peer_files.cpp", "lock_platform.cpp")),
                        *(clipboard/file for file in ("main.cpp", "image.cpp", "clipboardsession.cpp", "pngtransfer.cpp",
                                                      "codecworker.cpp", "clipboard.cpp", "areacapture.cpp")),
                        area_capture_moc, *qt, "-o", work/worker], check=True)
        (work/exe).replace(output/exe)
        (work/receiver).replace(output/receiver)
        (work/worker).replace(output/worker)
    (work/"deskskim-waynergy").replace(output/"deskskim-waynergy")
