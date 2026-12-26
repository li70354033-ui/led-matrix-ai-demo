"""Build the same portable core used by both the B01 image and keyboard demo."""
from pathlib import Path
import os, shutil, subprocess, tempfile, unittest

HERE=Path(__file__).resolve().parent
SRC=HERE.parent/'main'


def build(folder):
    for source in (HERE/'snake_hal.c', SRC/'d1_snake.c', SRC/'d1_snake.h'):
        shutil.copyfile(source,folder/source.name)
    if os.name=='nt':
        env=dict(os.environ)
        setup=''
        if not shutil.which('cl'):
            finder=Path(os.environ['ProgramFiles(x86)'])/'Microsoft Visual Studio/Installer/vswhere.exe'
            root=subprocess.check_output([str(finder),'-latest','-products','*','-requires',
                'Microsoft.VisualStudio.Component.VC.Tools.x86.x64','-property','installationPath','-utf8']).decode('utf-8-sig').strip()
            env['D1_VC']=str(Path(root)/'VC/Auxiliary/Build/vcvars64.bat')
            setup='call "%D1_VC%" >nul || exit /b 1\n'
        (folder/'build.cmd').write_text('@echo off\n'+setup+
            'cl /nologo /utf-8 /std:c11 /O2 /W3 /WX snake_hal.c d1_snake.c /Fe:snake.exe\n',encoding='ascii')
        subprocess.run(['cmd.exe','/d','/c','build.cmd'],env=env,cwd=folder,check=True)
    else:
        subprocess.run(['cc','-std=c11','-O2','-Wall','-Wextra','-Werror',
                        'snake_hal.c','d1_snake.c','-o','snake.exe'],cwd=folder,check=True)
    return folder/'snake.exe'


class SnakeTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        td=tempfile.TemporaryDirectory(prefix='d1-snake-')
        cls.addClassCleanup(td.cleanup)
        cls.binary=build(Path(td.name))

    def check(self, case):
        subprocess.run([str(self.binary),case],cwd=HERE/'fixtures',check=True,timeout=30)

    def test_packed_layout_a_matches_approved_bytes(self): self.check('artwork')
    def test_00_to_128_and_each_corner(self): self.check('numbers')
    def test_reversal_two_turns_hold_and_wraparound(self): self.check('controls')
    def test_unplug_and_resume_needs_release_then_a(self): self.check('recovery')
    def test_tail_release_wall_self_collision_and_record(self): self.check('collisions')
    def test_100_filled_boards_and_restart(self): self.check('full')
    def test_100000_commands_against_independent_model(self): self.check('stress')

    def test_demo_uses_production_frames(self):
        data='0 0 0\n20 1 0\n40 1 16\n60 1 0\n80 1 32\n100 0 0\n120 1 0\n140 1 16\n'
        result=subprocess.run([str(self.binary),'keyboard'],input=data,text=True,
                              stdout=subprocess.PIPE,check=True,timeout=10)
        rows=[r.split() for r in result.stdout.splitlines()]
        self.assertEqual([r[0] for r in rows],['find','ready','play','play','pause','lost','pause','play'])
        self.assertTrue(all(len(bytes.fromhex(r[3]))==96 for r in rows))


if __name__=='__main__':
    unittest.main()
