#!/usr/bin/env python3
"""Add the action protocol and its tests to the staged DeskSkim fork."""
from pathlib import Path
import shutil
import sys


staging = Path(sys.argv[1]).resolve()
here = Path(__file__).resolve().parent
target = staging / "src/apps/deskskim-actions"
target.mkdir(exist_ok=True)
shutil.copyfile(here / "lock.h", staging / "src/lib/net/LockAction.h")
shutil.copyfile(here / "key_actions.h", staging / "src/lib/net/KeyAction.h")
shutil.copyfile(here / "cursor_shake.h", staging / "src/lib/server/CursorShake.h")
for path in here.iterdir():
    if path.name in ("peer_process.h", "peer_protocol.h", "peer_store.h"):
        shutil.copyfile(path, staging / "src/lib" / path.name)
        continue
    if path.name.startswith("WorkbenchDialog."):
        shutil.copyfile(path, staging / "src/lib/gui/dialogs" / path.name)
        continue
    if path.name not in ("lock.h", "key_actions.h", "cursor_shake.h") and (
        path.name == "CMakeLists.txt" or path.suffix in (".cpp", ".h")
    ):
        shutil.copyfile(path, target / path.name)

with (staging / "src/apps/CMakeLists.txt").open("a") as cmake:
    cmake.write("\nadd_subdirectory(deskskim-actions)\n")

with (staging / "src/unittests/CMakeLists.txt").open("a") as cmake:
    cmake.write("""
create_test(
  NAME LockActionTests
  DEPENDS deskskim-actions
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-actions/lock_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
create_test(
  NAME PeerFileTests
  DEPENDS deskskim-actions
  LIBS Qt6::Widgets
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-actions/peer_files_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
target_sources(PeerFileTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-actions/peer_files.cpp")
create_test(
  NAME PeerWorkerTests
  DEPENDS deskskim-actions
  LIBS net
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-actions/peer_worker_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
add_dependencies(PeerWorkerTests deskskim-clipboard)
target_compile_definitions(PeerWorkerTests PRIVATE DESKSKIM_PEER_PROGRAM="$<TARGET_FILE:deskskim-clipboard>")
if(APPLE)
  get_filename_component(DESKSKIM_OPENSSL_LIBRARIES "${OPENSSL_CRYPTO_LIBRARY}" DIRECTORY)
  target_compile_definitions(PeerWorkerTests PRIVATE DESKSKIM_OPENSSL_LIBRARIES="${DESKSKIM_OPENSSL_LIBRARIES}")
endif()
create_test(
  NAME KeyActionTests
  DEPENDS deskskim-actions
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-actions/key_actions_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
create_test(
  NAME WorkbenchTests
  DEPENDS deskskim-actions
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-actions/workbench_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
create_test(
  NAME CursorShakeTests
  DEPENDS deskskim-actions
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-actions/cursor_shake_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
""")
