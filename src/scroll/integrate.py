#!/usr/bin/env python3
"""Add scroll and pointer movement helpers and tests to the staged fork."""
from pathlib import Path
import shutil
import sys


staging = Path(sys.argv[1]).resolve()
here = Path(__file__).resolve().parent
target = staging / "src/lib/scroll"
target.mkdir(exist_ok=True)
for header in ("remainder.h", "pointer_speed.h", "smooth_tuning.h", "smooth_engine.h", "smooth_scroll.h"):
    shutil.copyfile(here / header, target / header)
for code in ("OSXSmoothScroll.h", "OSXSmoothScroll.cpp"):
    shutil.copyfile(here / code, staging / "src/lib/platform" / code)

tests = staging / "src/unittests"
for test in ("scroll_test.cpp", "smooth_scroll_test.cpp", "osx_smooth_scroll_test.cpp"):
    shutil.copyfile(here / test, tests / test)
with (tests / "CMakeLists.txt").open("a") as cmake:
    cmake.write("""
create_test(
  NAME ScrollTests
  DEPENDS common
  SOURCE scroll_test.cpp
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
create_test(
  NAME SmoothScrollTests
  DEPENDS common
  SOURCE smooth_scroll_test.cpp
  WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
if(APPLE)
  create_test(
    NAME OSXSmoothScrollTests
    DEPENDS platform
    LIBS base arch
    SOURCE osx_smooth_scroll_test.cpp
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
  )
endif()
""")
