#!/usr/bin/env python3
"""Prepare the pinned DeskSkim source and build it in a dedicated work directory."""
import argparse
import filecmp
import json
import os
import re
import xml.etree.ElementTree as ET
from pathlib import Path
import shutil
import subprocess
import sys
import tarfile
import tempfile


REPO = Path(__file__).resolve().parents[1]
# Tree of Deskflow v1.27.0, commit 081f6478e654a112168879e67a41ce7d7e4ae3af.
TREE = "4df83459fd5e3085741b8fba6a636c7ac19d340d"


def run(args, **kwargs):
    return subprocess.run(args, check=True, **kwargs)


def add_product_translations(source):
    catalog = json.loads((REPO / "tools/omarchy/product-languages.json").read_text(encoding="utf-8"))
    target = source / "translations/deskskim_en.ts"
    tree = ET.parse(target)
    gui = source / "src/lib/gui"
    for path in (gui / "product/ProductView.cpp", gui / "product/PeerPanel.h", gui / "product/PhoneDialog.cpp",
                 gui / "product/PhoneSession.cpp", gui / "MainWindow.cpp", gui / "dialogs/FingerprintDialog.cpp", gui / "dialogs/AboutDialog.cpp"):
        context = next((item for item in tree.getroot().findall("context")
                        if item.findtext("name") == path.stem), None)
        if context is None:
            context = ET.SubElement(tree.getroot(), "context")
            ET.SubElement(context, "name").text = path.stem
        for phrase in sorted(set(re.findall(r'\btr\("([^"\\]*)"\)', path.read_text(encoding="utf-8")))):
            if phrase not in catalog and path.parent.name == "product" and not phrase.isascii():
                raise SystemExit(f"product-languages.json has no English for: {phrase}")
            if phrase in catalog:
                message = ET.SubElement(context, "message")
                ET.SubElement(message, "source").text = phrase
                ET.SubElement(message, "translation").text = catalog[phrase]
    tree.write(target, encoding="utf-8", xml_declaration=True)


def apply_patch(source, env, patch):
    # Git for Windows can check out patch files with CRLF, including empty
    # context lines. Feed git the canonical LF representation on every host.
    data = (REPO / "src/fork" / patch).read_bytes().replace(b"\r\n", b"\n")
    run(["git", "apply", "--ignore-space-change", "--whitespace=nowarn", "-"], input=data, cwd=source, env=env)


def export_source(scratch):
    result = run(["git", "-C", REPO, "rev-parse", "HEAD:upstream/deskflow"], capture_output=True, text=True)
    if result.stdout.strip() != TREE:
        raise SystemExit("upstream/deskflow differs from the pinned Deskflow source")
    archive = scratch / "upstream.tar"
    run(["git", "-C", REPO, "-c", "core.autocrlf=false", "archive", "--format=tar", "-o", archive, TREE])
    source = scratch / "source"
    source.mkdir()
    # Materialize the pinned icon aliases as regular files on every OS. Windows
    # builders can consequently use a normal user account without symlink rights.
    links = []
    with tarfile.open(archive) as tar:
        for member in tar:
            target = source / member.name
            if member.isdir():
                target.mkdir(parents=True, exist_ok=True)
            elif member.isfile():
                with tar.extractfile(member) as reader, target.open("wb") as writer:
                    shutil.copyfileobj(reader, writer)
                target.chmod(member.mode)
            elif member.issym():
                links.append((target, (target.parent / member.linkname).resolve()))
    while links:
        pending = []
        for target, original in links:
            if not original.is_relative_to(source):
                raise SystemExit(f"External link in upstream input: {target}")
            if original.is_file():
                shutil.copy2(original, target)
            else:
                # Directory aliases can contain individual file aliases too.
                pending.append((target, original))
        if len(pending) == len(links):
            if not all(original.is_dir() for _, original in pending):
                raise SystemExit("Unresolved link in upstream input")
            for target, original in pending:
                shutil.copytree(original, target)
            break
        links = pending
    env = dict(os.environ, GIT_CEILING_DIRECTORIES=str(scratch))
    patches = (
        "deskskim.patch", "windows-clipboard.patch", "macos-clipboard.patch",
        "clipboard-limit.patch", "windows-handoff.patch",
    )
    for patch in patches:
        apply_patch(source, env, patch)
    for component in ("clipboard", "audio", "actions", "scroll", "phone", "discovery"):
        integration = REPO / "src" / component / "integrate.py"
        if integration.exists():
            run([sys.executable, integration, source])
    for patch in ("p2-trust.patch", "p2-sessions.patch", "p2-extension.patch", "p2-setup.patch", "p2-profile.patch",
                  "p3-clipboard.patch", "p3-capture.patch", "p3-ui.patch", "p3-windows-print.patch", "p3-concurrency.patch",
                  "p4-audio.patch", "p4-microphone-controls.patch", "p4-audio-desktop.patch", "p4-lock.patch", "p4-lock-ui.patch",
                  "p4-key-actions.patch", "p4-windows-caps.patch", "p4-audio-cadence.patch", "p4-workbench.patch",
                  "p5-product-ui.patch", "p5-audio-source.patch", "p5-dialog-style.patch", "p5-macos-instance.patch",
                  "p5-keyboard-layout-warning.patch", "p5-live-layout.patch", "p5-desktop-interaction.patch", "p5-connection-recovery.patch", "p5-pairing-device-name.patch",
                  "p5-caps-focus.patch", "p5-macos-key-gestures.patch", "p5-audio-resume.patch", "p5-cursor-shake.patch",
                  "p5-inline-settings.patch", "p5-settings-panels.patch", "p5-startup-settings.patch",
                  "p5-settings-controls.patch", "p5-settings-switch-layout.patch", "p5-server-settings-alignment.patch",
                  "p5-mixed-clipboard.patch", "p5-ubuntu-clipboard.patch", "p5-native-audio-receive.patch",
                  "p5-uu-manual-start.patch", "p6-desktop-peer.patch", "p6-file-sharing-entry.patch",
                  "p6-file-sharing-activation.patch", "p6-device-layout-address.patch", "input-release.patch", "macos-dock.patch",
                  "ui2-trust.patch", "ui2-test-access.patch", "ui2-login-start.patch", "ui2-menus.patch",
                  "ui2-design.patch", "macos-tis-main-thread.patch", "macos-clean-quit.patch", "microphone-stays-on.patch", "macos-file-picker.patch", "macos-system-quit.patch", "macos-core-background.patch", "about-branding.patch", "about-product-info.patch",
                  "channels-per-device.patch", "p9-pointer-scroll.patch", "p9-smooth-scroll.patch", "p11-phone-ui.patch",
                  "p12-discovery.patch", "p12-light.patch", "p12-accept.patch", "p12-keys.patch", "p10-return.patch", "p10-mac-capture.patch", "p10-sound-status.patch",
                  "p13-sound-stick.patch"):
        apply_patch(source, env, patch)
    gui_product = source / "src/lib/gui/product"
    gui_product.mkdir()
    for directory in ("product-ui", "product-session"):
        for code in (REPO / "src/fork" / directory).iterdir():
            if code.suffix in (".cpp", ".h") and not code.stem.endswith("_test"):
                shutil.copyfile(code, gui_product / code.name)
    shutil.copyfile(REPO / "src/fork/product-ui/app-icon.png", gui_product / "app-icon.png")
    for icon in (REPO / "src/fork/product-ui").glob("*.svg"):
        shutil.copyfile(icon, gui_product / icon.name)
    add_product_translations(source)
    gui_tests = source / "src/unittests/gui"
    shutil.copyfile(REPO / "src/fork/product-ui/ProductView_test.cpp", gui_tests / "ProductView_test.cpp")
    with (gui_tests / "CMakeLists.txt").open("a") as cmake:
        cmake.write('''
create_test(
  NAME ProductViewTests
  DEPENDS gui
  SOURCE ProductView_test.cpp
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
target_include_directories(ProductViewTests PRIVATE "${CMAKE_SOURCE_DIR}/src/apps/deskskim-actions")
target_link_libraries(ProductViewTests Qt6::Network)
add_dependencies(ProductViewTests deskskim-phone)
target_compile_definitions(ProductViewTests PRIVATE DESKSKIM_PHONE_PROGRAM="$<TARGET_FILE:deskskim-phone>")
set_tests_properties(ProductViewTests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
''')
    app_resources = source / "src/apps/res"
    for original, branded in (("deskflow.ico", "DeskSkim.ico"), ("DeskSkim.icns", "DeskSkim.icns")):
        shutil.copyfile(REPO / "src/fork/product-ui" / branded, app_resources / original)
    return source


def prepare(work):
    marker = work / ".deskskim-build.json"
    if not marker.exists() and work.exists() and any(work.iterdir()):
        raise SystemExit("Choose an empty DeskSkim work directory")
    work.mkdir(parents=True, exist_ok=True)
    source = work / "src"
    previous = json.loads(marker.read_text()) if marker.exists() else []
    with tempfile.TemporaryDirectory(dir=work) as scratch:
        exported = export_source(Path(scratch))
        if not marker.exists():
            marker.write_text("[]\n")
        source.mkdir(exist_ok=True)
        names = []
        for original in sorted(exported.rglob("*")):
            name = original.relative_to(exported)
            target = source / name
            if original.is_dir():
                target.mkdir(parents=True, exist_ok=True)
                continue
            names.append(name.as_posix())
            if target.exists() and filecmp.cmp(original, target, shallow=False):
                continue
            shutil.copyfile(original, target)
            shutil.copymode(original, target)
        for removed in set(previous) - set(names):
            path = (source / removed).resolve()
            if not path.is_relative_to(source):
                raise SystemExit("Invalid cache manifest")
            path.unlink(missing_ok=True)
        updated = Path(scratch) / "manifest.json"
        updated.write_text(json.dumps(names, indent=2) + "\n")
        updated.replace(marker)
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--work-dir", type=Path, required=True, help="Empty or previously prepared build directory")
    parser.add_argument("--prepare-only", action="store_true")
    parser.add_argument("--cmake", default="cmake")
    parser.add_argument("--parallel", type=int)
    parser.add_argument("configure_args", nargs=argparse.REMAINDER, help="Additional CMake options following --")
    args = parser.parse_args()
    work = args.work_dir.resolve()
    source = prepare(work)
    print(f"DeskSkim source: {source}", flush=True)
    if args.prepare_only:
        return
    build = work / "build"
    extra = args.configure_args
    if extra[:1] == ["--"]:
        extra = extra[1:]
    # Without it the programs are built for the macOS version of this computer, and checks for older versions are left out.
    target = ["-DCMAKE_OSX_DEPLOYMENT_TARGET=12.0"] if sys.platform == "darwin" else []
    run([args.cmake, "-S", source, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
         "-DBUILD_INSTALLER=OFF", "-DBUILD_TESTS=ON", "-DSKIP_BUILD_TESTS=ON", *target, *extra])
    command = [args.cmake, "--build", build, "--parallel"]
    if args.parallel:
        command.append(str(args.parallel))
    run(command)


if __name__ == "__main__":
    main()
