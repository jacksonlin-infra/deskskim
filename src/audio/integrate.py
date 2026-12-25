#!/usr/bin/env python3
"""Attach the P4 audio route to the staged fork and its test build."""
from pathlib import Path
import shutil
import sys


def main(staging):
    staging = Path(staging).resolve()
    here = Path(__file__).resolve().parent
    if staging == here.parents[1] / "upstream/deskflow":
        raise SystemExit("Use the staged DeskSkim fork")
    target = staging / "src/apps/deskskim-audio"
    target.mkdir(exist_ok=True)
    shutil.copyfile(here / "association.h", staging / "src/lib/net/AudioAssociation.h")
    shutil.copyfile(here / "availability.h", staging / "src/lib/net/AudioReceiverAvailability.h")
    for path in here.iterdir():
        if path.name not in ("association.h", "availability.h") and (path.name == "CMakeLists.txt" or path.suffix in (".cpp", ".h", ".mm")):
            shutil.copyfile(path, target / path.name)

    apps = staging / "src/apps/CMakeLists.txt"
    cmake = apps.read_text().rstrip()
    subdirectory = "add_subdirectory(deskskim-audio)"
    if subdirectory not in cmake.splitlines():
        apps.write_text(cmake + "\n" + subdirectory + "\n")

    tests = staging / "src/unittests/CMakeLists.txt"
    cmake = tests.read_text().rstrip()
    if "NAME AudioRouteTests" not in cmake:
        tests.write_text(cmake + """

create_test(
  NAME AudioRouteTests
  DEPENDS deskskim-audio-route
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-audio/route_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
create_test(
  NAME AudioReturnTests
  DEPENDS deskskim-audio-return
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-audio/return_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
create_test(
  NAME AudioPlaybackTests
  DEPENDS deskskim-audio-return
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-audio/return_player_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
create_test(
  NAME AudioCaptureTests
  DEPENDS deskskim-audio-return
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-audio/return_recorder_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
if(NOT WIN32)
  create_test(
    NAME AudioSenderTests
    DEPENDS deskskim-audio-return
    LIBS net Qt6::Network
    SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-audio/return_send_test.cpp"
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
  )
  add_dependencies(AudioSenderTests deskskim-audio-sender)
  target_compile_definitions(AudioSenderTests PRIVATE DESKSKIM_SENDER_PROGRAM="$<TARGET_FILE:deskskim-audio-sender>")
  if(APPLE)
    # Qt loads OpenSSL when it is needed. A package has it in Frameworks, a build directory does not.
    cmake_path(GET OPENSSL_CRYPTO_LIBRARY PARENT_PATH sender_openssl)
    set_tests_properties(AudioSenderTests PROPERTIES ENVIRONMENT "DYLD_LIBRARY_PATH=${sender_openssl}")
  endif()
endif()
""")


if __name__ == "__main__":
    main(sys.argv[1])
