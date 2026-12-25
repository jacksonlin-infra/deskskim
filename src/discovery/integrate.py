#!/usr/bin/env python3
"""Add the discovery of controllers on the local network to the staged DeskSkim fork."""
from pathlib import Path
import shutil
import sys


staging = Path(sys.argv[1]).resolve()
here = Path(__file__).resolve().parent
target = staging / "src/lib/discovery"
target.mkdir(exist_ok=True)
for path in here.iterdir():
    if path.name in ("CMakeLists.txt", "samples.json") or path.suffix in (".cpp", ".h"):
        shutil.copyfile(path, target / path.name)

with (staging / "src/lib/CMakeLists.txt").open("a") as cmake:
    cmake.write("\nadd_subdirectory(discovery)\n")
with (staging / "src/unittests/CMakeLists.txt").open("a") as cmake:
    cmake.write("""
create_test(
  NAME DiscoveryTests
  DEPENDS deskskim-discovery
  SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../lib/discovery/discovery_test.cpp"
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
target_compile_definitions(DiscoveryTests PRIVATE DESKSKIM_DISCOVERY_SAMPLES="${PROJECT_SOURCE_DIR}/src/lib/discovery/samples.json")
""")
