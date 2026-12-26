"""Native decoder and NimBLE event-sequence tests. No hardware required."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

if __package__:
    from .test_d1_power import build
else:
    from test_d1_power import build


class PadTest(unittest.TestCase):
    def test_decoder_and_encrypted_session(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)
            shutil.copyfile(Path(__file__).with_name("pad_hal.h"), path / "pad_hal.h")
            if os.name == 'nt':
                # MSVC C11 does not implement stdatomic. Never used on-device.
                (path / "stdatomic.h").write_text(
                    "#ifndef _MSC_VER\n#include_next <stdatomic.h>\n#endif\n", encoding='ascii')
            build(path, "pad_hal.c")
            subprocess.run([str(path / "manual.exe")], cwd=path, check=True)


if __name__ == "__main__":
    unittest.main()
