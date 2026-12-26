"""Compile the production overlay with a deterministic double-buffer scanner."""
from pathlib import Path
import hashlib, os, shutil, subprocess, tempfile, unittest

HERE=Path(__file__).resolve().parent
SRC=HERE.parent/'main'

def build(d):
    for n in 'esp_err esp_timer freertos/FreeRTOS freertos/task freertos/semphr'.split():
        p=d/(n+'.h')
        p.parent.mkdir(exist_ok=True)
        p.touch()
    shutil.copyfile(HERE/'overlay_hal.c',d/'host.c')
    shutil.copyfile(HERE.parent/'font/matrix16.bin',d/'matrix16.bin')
    if os.name=='nt':
        env=dict(os.environ,D1_SRC=str(SRC))
        setup=''
        if not shutil.which('cl'):
            vswhere=Path(os.environ['ProgramFiles(x86)'])/'Microsoft Visual Studio/Installer/vswhere.exe'
            root=subprocess.check_output([str(vswhere),'-latest','-products','*','-requires',
                'Microsoft.VisualStudio.Component.VC.Tools.x86.x64','-property','installationPath','-utf8']).decode('utf-8-sig').strip()
            env['D1_VC']=str(Path(root)/'VC/Auxiliary/Build/vcvars64.bat')
            setup='call "%D1_VC%" >nul || exit /b 1\n'
        (d/'build.cmd').write_text('@echo off\n'+setup+
            'cl /nologo /utf-8 /std:c11 /O2 /W3 /WX /I. /I"%D1_SRC%" host.c /Fe:host.exe\n',encoding='ascii')
        subprocess.run(['cmd.exe','/d','/c','build.cmd'],env=env,cwd=d,check=True)
    else:
        subprocess.run(['cc','-std=gnu11','-O2','-I.', '-I',str(SRC),'host.c','-o','host.exe'],cwd=d,check=True)

class OverlayTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        td=tempfile.TemporaryDirectory()
        cls.addClassCleanup(td.cleanup)
        cls.d=Path(td.name)
        build(cls.d)

    def check_scene(self, scene):
        subprocess.run([str(self.d/'host.exe'), scene], cwd=self.d, check=True, timeout=10)

    def test_accepted_prototype_pixels(self):
        # D1-18 UX index.html, row-major MSB first, 96 bytes per frame.
        # progress(1,3,..) through progress(3,3,..), then offline step 3.
        # Hold at 1..100%. Clock --:-- followed by colon off/on for each
        # minute starting at local midnight. AP shows D1-1234 / 192.168.4.1.
        expected = (
            ('startup',4,'be8f6a7c884d2822a394619aced92bd41c96c5b11c9cdef9ca58c9fab32812b8'),
            ('hold',100,'0ef3a33dbaf76414e7f94b5a76c9ee061740f83329cec97448cfce1930a05725'),
            ('clock',2881,'aa5797a5896ab6eb3df53a34cbb37359da814114fd761f3503307c093faca058'),
            ('ap',1,'1f84d24547b484deda5588351246d07c3b1bdb613b69a93bdd3cb93d0d1bff03'),
        )
        raw=subprocess.check_output([str(self.d/'host.exe'),'prototype'],cwd=self.d,timeout=12)
        frames=bytes.fromhex(raw.decode('ascii'))
        for name,n,checksum in expected:
            with self.subTest(name=name):
                self.assertEqual(hashlib.sha256(frames[:n*96]).hexdigest(),checksum)
            frames=frames[n*96:]
        self.assertFalse(frames)

    def test_boot_hold_and_all_1440_clock_minutes(self):
        self.check_scene('animation')

    def test_ap_address_without_password_and_scrub(self):
        self.check_scene('private')

    def test_commit_retry_and_ticket_rollover(self):
        self.check_scene('commit')

    def test_power_and_ownership(self):
        self.check_scene('guards')

    def test_hidden_content_and_playhead(self):
        self.check_scene('motion')


if __name__ == '__main__':
    unittest.main()
