"""Real display, patterns, renderer and current-test C. Fake scan and ADC only."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

from .render import FONT_PATH
from .test_d1_power import build


class DisplayDiagnosticsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory(prefix='d1-selftest-')
        cls.addClassCleanup(temp.cleanup)
        cls.root = Path(temp.name)
        shutil.copyfile(FONT_PATH, cls.root / 'font.bin')
        build(cls.root, 'selftest_hal.c')

    def check_case(self, key):
        exe = 'closed.exe' if key == 'gate' else 'manual.exe'
        subprocess.run([self.root / exe, str(key)], cwd=self.root, check=True, timeout=10)

    def test_default_gate_stays_dark(self):
        self.check_case('gate')

    def test_bitmap_snapshot_cloud_and_test_restore(self):
        self.check_case('images')

    def test_16_rows_48_columns_and_independent_samples(self):
        self.check_case(0)

    def test_row_column_outliers_and_uniform_failure(self):
        for test in (1, 2):
            with self.subTest(case=test):
                self.check_case(test)

    def test_loss_cancel_stale_frame_timeout_session_missed_row_and_drift(self):
        for test in range(3, 10):
            with self.subTest(case=test):
                self.check_case(test)


if __name__ == '__main__':
    unittest.main()
