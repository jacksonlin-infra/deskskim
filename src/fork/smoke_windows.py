"""Probe the unpacked Windows GUI and workbench on a private OpenSSH window station."""
import argparse
from ctypes import WinDLL, WINFUNCTYPE, Structure, byref, c_int64, create_unicode_buffer, get_last_error, sizeof, WinError
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from windows_isolated_ctest import check_service_station

user = WinDLL("user32", use_last_error=True)
kernel = WinDLL("kernel32", use_last_error=True)
callback = WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)
user.EnumThreadWindows.argtypes = [w.DWORD, callback, w.LPARAM]
user.GetWindowThreadProcessId.argtypes = [w.HWND, w.LPDWORD]
user.GetWindowLongW.argtypes = [w.HWND, w.INT]
user.GetWindowRect.argtypes = [w.HWND, w.LPRECT]
user.GetWindowTextW.argtypes = [w.HWND, w.LPWSTR, w.INT]
kernel.CreateJobObjectW.restype = w.HANDLE
kernel.AssignProcessToJobObject.argtypes = [w.HANDLE, w.HANDLE]
kernel.QueryInformationJobObject.argtypes = [w.HANDLE, w.INT, w.LPVOID, w.DWORD, w.LPDWORD]
kernel.CloseHandle.argtypes = [w.HANDLE]


class JobAccounting(Structure):
    _fields_ = [(name, c_int64) for name in ("user", "kernel", "period_user", "period_kernel")] + [
        (name, w.DWORD) for name in ("page_faults", "total", "active", "terminated")]


def check_window(app, title, env):
    startup = subprocess.STARTUPINFO()
    startup.dwFlags = subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = 1
    with subprocess.Popen([app], cwd=app.parent, env=env, startupinfo=startup) as proc:
        job = kernel.CreateJobObjectW(None, None)
        try:
            if not kernel.AssignProcessToJobObject(job, int(proc._handle)):
                raise WinError(get_last_error())
            command = f"(Get-Process -Id {proc.pid}).Threads.Id"
            ps = Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0/powershell.exe"
            dimensions = []

            @callback
            def inspect(hwnd, _):
                pid = w.DWORD()
                user.GetWindowThreadProcessId(hwnd, byref(pid))
                text = create_unicode_buffer(512)
                if pid.value == proc.pid:
                    user.GetWindowTextW(hwnd, text, len(text))
                if text.value == title and user.GetWindowLongW(hwnd, -16) & 0x10000000:  # WS_VISIBLE
                    rect = w.RECT()
                    if user.GetWindowRect(hwnd, byref(rect)) and rect.right > rect.left and rect.bottom > rect.top:
                        dimensions.append([rect.right - rect.left, rect.bottom - rect.top])
                return True

            deadline = time.monotonic() + 20
            while proc.poll() is None and time.monotonic() < deadline and not dimensions:
                threads = subprocess.check_output([ps, "-NoProfile", "-Command", command], text=True).split()
                for thread in threads:
                    user.EnumThreadWindows(int(thread), inspect, 0)
                time.sleep(0.15)
            if not dimensions:
                raise RuntimeError(f"Missing native window with WS_VISIBLE and positive size: {title}")
            time.sleep(1.5)
            stats = JobAccounting()
            if not kernel.QueryInformationJobObject(job, 1, byref(stats), sizeof(stats), None):
                raise WinError(get_last_error())
            if stats.total != 1 or proc.poll() is not None:
                raise RuntimeError(f"Unexpected processes in {app.name} job: {stats.total}")
            print(json.dumps(dict(executable=app.name, title=title, size=dimensions[0], processes=stats.total)))
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=10)
            kernel.CloseHandle(job)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("zip", type=Path)
    args = parser.parse_args()
    check_service_station()
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        with ZipFile(args.zip) as archive:
            archive.extractall(root)
        package = root / "DeskSkim"
        env = {k: v for k, v in os.environ.items() if not k.startswith(("QT_", "QML"))}
        for key in ("USERPROFILE", "HOME", "APPDATA", "LOCALAPPDATA", "XDG_STATE_HOME"):
            directory = root / "profile" / key
            directory.mkdir(parents=True)
            env[key] = str(directory)
        env.update(PATH=str(Path(os.environ["SystemRoot"]) / "System32"), QT_QPA_PLATFORM="windows")
        settings = package / "settings"
        settings.mkdir(exist_ok=True)
        config = settings / "DeskSkim.conf"
        config.touch()  # Explicit portable profile, with all product defaults.
        check_window(package / "deskskim.exe", "DeskSkim", env)
        if not (settings / "tls/deskskim.pem").is_file():
            raise RuntimeError("DeskSkim did not create its own TLS certificate")
        config.write_text("[gui]\nstartCoreWithGui=true\nautoHide=true\n[core]\ncoreMode=Server\n")
        check_window(package / "deskskim.exe", "DeskSkim", env)
        check_window(package / "deskskim-clipboard.exe", "DeskSkim · 图片剪贴板", env)
        for name in ("deskskim.exe", "deskskim-core.exe", "deskskim-clipboard.exe"):
            result = subprocess.run([package / name, "--version"], cwd=package, env=env,
                                    capture_output=True, timeout=10, check=True)
            if b"0.1.0-dev" not in result.stdout:
                raise RuntimeError(f"Unexpected version from {name}")


if __name__ == "__main__":
    main()
