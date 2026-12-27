"""Compile the setup and policy code with a simulated clock, radio and trial store."""
from pathlib import Path
import json, os, shutil, subprocess, tempfile, unittest

HERE=Path(__file__).resolve().parent
SRC=HERE.parent/'main'

def build(d):
    for n in 'esp_err esp_random esp_mac esp_wifi esp_event esp_timer bootloader_random freertos/FreeRTOS freertos/task freertos/semphr'.split():
        p=d/(n+'.h')
        p.parent.mkdir(exist_ok=True)
        p.touch()
    shutil.copyfile(HERE/'setup_hal.c',d/'host.c')
    validator=(SRC/'d1_network.c').read_text(encoding='utf8').split('typedef struct {',1)[0]
    assert 'bool d1_network_config_valid(' in validator
    (d/'network_validator.inc').write_text(validator,encoding='utf8')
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

class SetupTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        td=tempfile.TemporaryDirectory()
        cls.addClassCleanup(td.cleanup)
        cls.d=Path(td.name)
        build(cls.d)

    def run_case(self, name):
        return subprocess.check_output([str(self.d/'host.exe'), name], cwd=self.d, timeout=10)

    def test_automatic_grant_rotates_on_reload_and_revokes_on_disconnect(self):
        self.run_case('challenge')

    def test_idle_and_hard_deadlines(self):
        self.run_case('timers')

    def test_only_granted_display_actions_refresh_idle_and_never_hard_deadline(self):
        self.run_case('display')

    def test_radio_retry_and_credential_rotation(self):
        self.run_case('radio')

    def test_authorized_scan_filter_deduplicate_and_escape(self):
        report=json.loads(self.run_case('list'))
        self.assertEqual(report, {
            'busy': False, 'bound': True, 'has_wifi': False, 'reason': 'none',
            'topic': 'LED002', 'host': 'mqtt.bemfa.com',
            'cloud_state': 'online', 'cloud_error': 'subscribe_failed',
            'nets': [
                {'ssid': 'Workroom', 'rssi': -30},
                {'ssid': 'A"B\\C', 'rssi': -42},
                {'ssid': '灯牌', 'rssi': -44},
                {'ssid': '0123456789abcdef0123456789abcdef', 'rssi': -70},
            ]})

    def test_scan_error_timeout_and_recovery(self):
        self.run_case('recover')

    def test_invalid_forms_then_wifi_retry(self):
        self.run_case('forms')

    def test_cloud_submission_once(self):
        self.run_case('cloud')


if __name__=='__main__':
    unittest.main()
