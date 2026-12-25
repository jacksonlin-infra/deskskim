#!/usr/bin/env python3
"""Add the phone transfer service and its tests to the staged DeskSkim fork."""
from pathlib import Path
import shutil
import sys


staging = Path(sys.argv[1]).resolve()
here = Path(__file__).resolve().parent
target = staging / "src/apps/deskskim-phone"
target.mkdir(exist_ok=True)
for path in here.iterdir():
    if path.name == "phone_protocol.h":
        # Shared with the windows that start the service.
        shutil.copyfile(path, staging / "src/lib" / path.name)
    elif path.name == "CMakeLists.txt" or path.suffix in (".cpp", ".h", ".hpp", ".qrc"):
        shutil.copyfile(path, target / path.name)
(target / "web").mkdir(exist_ok=True)
for path in (here / "web").iterdir():
    shutil.copyfile(path, target / "web" / path.name)

with (staging / "src/apps/CMakeLists.txt").open("a") as cmake:
    cmake.write("\nadd_subdirectory(deskskim-phone)\n")
with (staging / "src/unittests/CMakeLists.txt").open("a") as cmake:
    cmake.write("""
create_test(
  NAME PhoneServiceTests
  DEPENDS deskskim-phone-service
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../apps/deskskim-phone/phone_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
add_dependencies(PhoneServiceTests deskskim-phone)
target_compile_definitions(PhoneServiceTests PRIVATE DESKSKIM_PHONE_PROGRAM="$<TARGET_FILE:deskskim-phone>")
if(WIN32)
  target_link_libraries(PhoneServiceTests advapi32)
elseif(APPLE)
  # Qt loads OpenSSL when it is needed. A package has it in Frameworks, a build directory does not.
  cmake_path(GET OPENSSL_CRYPTO_LIBRARY PARENT_PATH phone_openssl)
  set_tests_properties(PhoneServiceTests PROPERTIES ENVIRONMENT "DYLD_LIBRARY_PATH=${phone_openssl}")
endif()
""")
