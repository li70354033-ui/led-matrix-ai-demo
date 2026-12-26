"""Run the real d1_power.c task with virtual GPIO, I2C, scan and clock.

python -B -m unittest -v firmware19d.host_sim.test_d1_power
Uses a native C11 compiler and a temporary directory. No IDF or device.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
SOURCE = HERE.parent / 'main'


def build(directory, stub='power_hal.c'):
    for name in ('esp_err.h', 'sdkconfig.h', 'driver/gpio.h', 'driver/i2c_master.h',
                 'esp_attr.h', 'esp_intr_alloc.h', 'esp_timer.h', 'freertos/FreeRTOS.h',
                 'freertos/task.h', 'freertos/semphr.h', 'soc/gpio_reg.h', 'soc/soc.h'):
        path = directory / name
        path.parent.mkdir(exist_ok=True)
        path.touch()
    shutil.copyfile(HERE / stub, directory / 'fixture.c')
    if os.name == 'nt' and (shutil.which('cl') or not os.environ.get('CC')):
        env = dict(os.environ, D1_SOURCE=str(SOURCE))
        setup = ''
        if not shutil.which('cl'):
            finder = Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio/Installer/vswhere.exe'
            root = subprocess.check_output([
                str(finder), '-latest', '-products', '*', '-requires',
                'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
                '-property', 'installationPath', '-utf8']).decode('utf-8-sig').strip()
            env['D1_VC'] = str(Path(root) / 'VC/Auxiliary/Build/vcvars64.bat')
            setup = 'call "%D1_VC%" >nul || exit /b 1\n'
        (directory / 'compile.cmd').write_text(
            '@echo off\n' + setup +
            'cl /nologo /std:c11 /utf-8 /Od /W3 /WX /I. /I"%D1_SOURCE%" '
            'fixture.c /Fe:closed.exe || exit /b 1\n'
            'cl /nologo /std:c11 /utf-8 /Od /W3 /WX /I. /I"%D1_SOURCE%" '
            '/DCONFIG_D1_ALLOW_LED_POWER=1 fixture.c /Fe:manual.exe\n', encoding='ascii')
        subprocess.run(['cmd.exe', '/d', '/c', 'compile.cmd'], check=True, cwd=directory, env=env)
    else:
        for exe, flags in [('closed', []), ('manual', ['-DCONFIG_D1_ALLOW_LED_POWER=1'])]:
            subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-O2', '-Wall',
                            '-Wextra', '-Werror', '-I.', '-I', str(SOURCE), *flags,
                            'fixture.c', '-o', exe + '.exe'], cwd=directory, check=True)


class PowerTaskTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory(prefix='d1-power-')
        cls.addClassCleanup(temp.cleanup)
        cls.directory = Path(temp.name)
        build(cls.directory)

    def check_mode(self, case):
        exe = 'manual.exe' if case else 'closed.exe'
        subprocess.run([self.directory / exe, case], cwd=self.directory, check=True, timeout=10)

    def test_default_denies_valid_source(self):
        self.check_mode('')

    def test_explicit_request_and_ordered_shutdown(self):
        self.check_mode('gate')

    def test_source_changes_interrupt_suspend_pg_and_expiry(self):
        self.check_mode('source')

    def test_feedback_timeout_falling_edge_history_and_reset(self):
        self.check_mode('arm')

    def test_adc_thresholds_freshness_and_scan(self):
        self.check_mode('sensor')

    def test_autoplay(self):
        self.check_mode('autoplay')

    def test_bench_timeout(self):
        self.check_mode('bench_timeout')


def bind_case(case):
    def test(self):
        self.check_mode(case)
    test.__name__ = 'test_' + case
    setattr(PowerTaskTest, test.__name__, test)


for case in (
    '15 15_flip 30 30_flip host_sleep short_sof warm gap default default_flip '
    'default_highbits default_host_sleep default_host_sleep_flip default_cc_change '
    'default_cc_irq default_current default_pg default_ina reserved detached accessory '
    'cc_change cc_irq pg arm current volt ina stale latehost'
).split():
    bind_case('d15_' + case)

for source in ('host', 'power_only'):
    for scenario in ('save', 'fault', 'changed', 'residual', 'requalify'):
        bind_case(f'resume_{source}_{scenario}')


bind_case("sof_index")
bind_case("sof_cadence")
bind_case("sof_late")
for case in "normal fast veto pulse steady max pg cc flip changed rev residual ina bad manual".split():
    bind_case("wake_"+case)
for case in "bench manual live veto expire reject cancel pg cc orientation ina off abort".split():
    bind_case("storage_"+case)

if __name__ == '__main__':
    unittest.main()


