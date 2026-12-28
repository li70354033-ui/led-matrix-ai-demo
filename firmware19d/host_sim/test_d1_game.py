"""Build and run the firmware game cores outside ESP-IDF."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
SRC = HERE.parent / "main"
CORES = ("ball", "race", "game", "snake")


def build(folder, name, cores):
    # Compile copies in a temporary directory, with no dependence on an
    # absolute source path (the Windows worktree can contain non-ASCII text).
    for header in (*CORES, "game_ink", "stadia"):
        shutil.copyfile(SRC / f"d1_{header}.h", folder / f"d1_{header}.h")
    case = name + "_checks.c"
    shutil.copyfile(HERE / case, folder / case)
    sources = [f"d1_{core}.c" for core in cores]
    for source in sources:
        shutil.copyfile(SRC / source, folder / source)
    exe = folder / (name + ".exe")
    if os.name == "nt":
        env = dict(os.environ)
        setup = ""
        if not shutil.which("cl"):
            finder = (Path(os.environ["ProgramFiles(x86)"]) /
                      "Microsoft Visual Studio/Installer/vswhere.exe")
            root = subprocess.check_output([
                str(finder), "-latest", "-products", "*", "-requires",
                "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                "-property", "installationPath", "-utf8",
            ]).decode("utf-8-sig").strip()
            env["D1_VC"] = str(Path(root) / "VC/Auxiliary/Build/vcvars64.bat")
            setup = 'call "%D1_VC%" >nul || exit /b 1\n'
        (folder / "build.cmd").write_text(
            "@echo off\n" + setup + "cl /nologo /utf-8 /std:c11 /O2 /W3 /WX /UNDEBUG "
            + " ".join([case, *sources]) + f" /Fe:{exe.name}\n", encoding="ascii")
        subprocess.run(["cmd.exe", "/d", "/c", "build.cmd"], cwd=folder,
                       env=env, check=True)
    else:
        subprocess.run(["cc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-UNDEBUG", case, *sources, "-o", exe.name],
                       cwd=folder, check=True)
    return exe


class GameTest(unittest.TestCase):
    def run_core(self, name, cores):
        with tempfile.TemporaryDirectory(prefix="d1-games-") as folder:
            exe = build(Path(folder), name, cores)
            subprocess.run([str(exe)], cwd=folder, check=True, timeout=30)

    def test_ball_physics_and_scoring(self):
        self.run_core("ball", ("ball",))

    def test_race_controls_and_solvable_courses(self):
        self.run_core("race", ("race",))

    def test_game_center_with_all_cores(self):
        self.run_core("game", CORES)


if __name__ == "__main__":
    unittest.main()
