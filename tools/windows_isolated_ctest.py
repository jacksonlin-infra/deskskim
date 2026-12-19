"""Run Deskflow's native tests from an isolated Windows OpenSSH session."""

import argparse
import ctypes
from ctypes import wintypes
import os
from pathlib import Path
import subprocess
import sys


def check_service_station():
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    user32.GetProcessWindowStation.restype = wintypes.HANDLE
    user32.GetUserObjectInformationW.argtypes = [
        wintypes.HANDLE, wintypes.INT, wintypes.LPVOID, wintypes.DWORD,
        ctypes.POINTER(wintypes.DWORD),
    ]
    station = user32.GetProcessWindowStation()
    name = ctypes.create_unicode_buffer(256)
    size = wintypes.DWORD()
    # UOI_NAME retrieves the window station's assigned name.
    if not user32.GetUserObjectInformationW(station, 2, name, ctypes.sizeof(name), ctypes.byref(size)):
        raise ctypes.WinError(ctypes.get_last_error())

    own_session = wintypes.DWORD()
    if not kernel32.ProcessIdToSessionId(os.getpid(), ctypes.byref(own_session)):
        raise ctypes.WinError(ctypes.get_last_error())
    kernel32.WTSGetActiveConsoleSessionId.restype = wintypes.DWORD
    if (own_session.value != 0 or own_session.value == kernel32.WTSGetActiveConsoleSessionId()
            or not name.value.casefold().startswith("service-")):
        sys.exit("Native clipboard tests require an isolated SSH service window station.")
    print("Verified noninteractive Service-* window station in session 0, distinct from the active console.", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--job", type=Path, default=Path.cwd(), help="Directory containing the CMake build/ folder")
    parser.add_argument("--check-only", action="store_true")
    args = parser.parse_args()
    if sys.platform != "win32":
        sys.exit("This check requires Windows.")
    check_service_station()
    if args.check_only:
        return 0

    job = args.job.resolve()
    env = os.environ.copy()
    for key, folder in (("USERPROFILE", "test-home"), ("HOME", "test-home"),
                        ("APPDATA", "test-config"), ("LOCALAPPDATA", "test-data")):
        (job / folder).mkdir(exist_ok=True)
        env[key] = str(job / folder)
    env["QT_QPA_PLATFORM"] = "offscreen"
    return subprocess.run(
        ["ctest", "--test-dir", "build/src/unittests", "--output-on-failure", "--no-tests=error"],
        cwd=job, env=env,
    ).returncode


if __name__ == "__main__":
    sys.exit(main())
