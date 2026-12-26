"""Offline tests for the actual D1 scanner with deterministic host-side mocks.

Run from project root: python -B -m unittest -v firmware.host_sim.test_d1_scan
Uses an installed C11 compiler. No IDF process or board connection.
"""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
SOURCE = HERE.parent / "main"


def build(directory):
    # Keep all header substitutes outside the firmware build. scan_hal.c
    # supplies only the subset of the hardware APIs the scanner calls.
    for header in ("esp_err.h", "sdkconfig.h", "driver/gpio.h", "driver/gptimer.h",
                   "driver/spi_master.h", "esp_attr.h", "esp_rom_sys.h", "esp_timer.h",
                   "freertos/FreeRTOS.h", "freertos/semphr.h", "freertos/task.h",
                   "soc/gpio_reg.h", "soc/soc.h"):
        path = directory / header
        path.parent.mkdir(exist_ok=True)
        path.touch()
    shutil.copyfile(HERE / "scan_hal.c", directory / "scan_hal.c")
    if os.name == "nt" and (shutil.which("cl") or not os.environ.get("CC")):
        env = dict(os.environ, D1_SOURCE=str(SOURCE))
        setup = ""
        if not shutil.which("cl"):
            vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
            root = subprocess.check_output(
                [str(vswhere), "-latest", "-products", "*", "-requires",
                 "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                 "-property", "installationPath", "-utf8"]).decode("utf-8-sig").strip()
            env["D1_VC"] = str(Path(root) / "VC/Auxiliary/Build/vcvars64.bat")
            setup = 'call "%D1_VC%" >nul || exit /b 1\n'
        (directory / "compile.cmd").write_text(
            "@echo off\n" + setup +
            'cl /nologo /std:c11 /utf-8 /Od /W3 /WX /I. /I"%D1_SOURCE%" scan_hal.c /Fe:scan.exe\n',
            encoding="ascii")
        subprocess.run(["cmd.exe", "/d", "/c", "compile.cmd"], check=True, cwd=directory, env=env)
    else:
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                        "-Werror", "-I.", "-I", str(SOURCE), "scan_hal.c", "-o", "scan.exe"],
                       check=True, cwd=directory)
    return directory / "scan.exe"


class ScanTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory(prefix="d1-scan-")
        cls.addClassCleanup(temp.cleanup)
        cls.app = build(Path(temp.name))

    def test_order_pwm_buffer_and_faults(self):
        subprocess.run([self.app], check=True, timeout=10)

    def test_initialization_spi_failure(self):
        subprocess.run([self.app, "bad_spi"], check=True, timeout=10)

    def test_initialization_stuck_feedback(self):
        subprocess.run([self.app, "stuck_fb"], check=True, timeout=10)

    def test_allocation_failure_and_late_boot_never_enable_scan(self):
        for cause in ("oom", "no_task", "timeout"):
            with self.subTest(cause=cause):
                subprocess.run([self.app, cause], check=True, timeout=10)


if __name__ == "__main__":
    unittest.main()
