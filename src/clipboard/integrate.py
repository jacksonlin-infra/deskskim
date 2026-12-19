"""Attach the DeskSkim clipboard workbench to the staged upstream application."""
from pathlib import Path
import shutil
import sys


def main(staging):
    source = Path(__file__).resolve().parent
    staging = Path(staging).resolve()
    if staging == source.parents[1] / "upstream/deskflow":
        raise SystemExit("Use the staged DeskSkim fork, not the pinned input tree")
    target = staging / "src/apps/deskskim-clipboard"
    target.mkdir(exist_ok=True)
    for name in (
        "CMakeLists.txt", "main.cpp", "image.cpp", "image.h", "clipboard.cpp",
        "macclipboard.mm", "macclipboard_test.mm", "clipboard.h", "pngtransfer.cpp", "pngtransfer.h", "pngtransfer_test.cpp",
        "clipboardsession.h", "clipboardsession.cpp", "waylandselection.h", "waylandselection.cpp",
        "clipboardrelay.h", "clipboardrelay.cpp",
        "desktopclipboard.h", "desktopclipboard.cpp", "desktopclipboard_test.cpp",
        "clipboardsocket.h",
        "areacapture.h", "areacapture.cpp", "desktopcapture.h", "desktopcapture.cpp",
        "codecworker.h", "codecworker.cpp",
    ):
        shutil.copyfile(source / name, target / name)
    gui = staging / "src/lib/gui/MainWindow.cpp"
    text = gui.read_text(encoding="utf-8")
    anchor = "  m_menuEdit->addAction(m_actionSettings);"
    entry = """
  m_menuEdit->addAction(tr("图片剪贴板…"), this, [this] {
    const QString program = QCoreApplication::applicationDirPath() + QStringLiteral("/deskskim-clipboard")
#ifdef Q_OS_WIN
                            + QStringLiteral(".exe")
#endif
        ;
    if (!QProcess::startDetached(program, {}))
      QMessageBox::warning(this, tr("图片剪贴板"), tr("无法打开图片剪贴板，请检查安装是否完整。"));
  });
"""
    if entry not in text:
        if text.count(anchor) != 1:
            raise SystemExit("Missing the expected DeskSkim Edit menu integration point")
        gui.write_text('#include <QProcess>\n#include <QMessageBox>\n' + text.replace(anchor, anchor + entry), encoding="utf-8")
    tests = staging / "src/unittests/CMakeLists.txt"
    text = tests.read_text()
    anchor = "add_subdirectory(server)"
    if text.count(anchor) != 1:
        raise SystemExit("Missing the DeskSkim unit test integration point")
    entry = """
create_test(
  NAME PngTransferTests
  DEPENDS deskskim-png-transfer
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-clipboard/pngtransfer_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
create_test(
  NAME DesktopClipboardTests
  DEPENDS deskskim-native-clipboard
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-clipboard/desktopclipboard_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
if(APPLE)
  create_test(
    NAME MacClipboardTests
    DEPENDS deskskim-native-clipboard
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-clipboard/macclipboard_test.mm"
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
  )
endif()
"""
    if entry not in text:
        tests.write_text(text.replace(anchor, anchor + "\n" + entry))
    cmake = staging / "src/apps/CMakeLists.txt"
    text = cmake.read_text()
    line = "add_subdirectory(deskskim-clipboard)"
    if line not in text.splitlines():
        cmake.write_text(text.rstrip() + "\n" + line + "\n")


if __name__ == "__main__":
    main(sys.argv[1])
