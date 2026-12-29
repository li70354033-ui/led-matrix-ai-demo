"""Run the production mailbox loop with a virtual clock and scripted transport."""
from pathlib import Path
from typing import NamedTuple
import os
import shutil
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
SRC = HERE.parent / 'main'


def build(directory):
    for header in ('esp_err', 'esp_timer', 'esp_random', 'nvs', 'freertos/FreeRTOS', 'freertos/task'):
        path = directory / (header + '.h')
        path.parent.mkdir(exist_ok=True)
        path.touch()
    shutil.copyfile(HERE / 'mailbox_worker_hal.c', directory / 'worker.c')
    if os.name == 'nt' and (shutil.which('cl') or not os.environ.get('CC')):
        env = dict(os.environ, D1_SRC=str(SRC))
        setup = ''
        if not shutil.which('cl'):
            vswhere = Path(os.environ['ProgramFiles(x86)']) / 'Microsoft Visual Studio/Installer/vswhere.exe'
            root = subprocess.check_output([str(vswhere), '-latest', '-products', '*', '-requires',
                'Microsoft.VisualStudio.Component.VC.Tools.x86.x64', '-property', 'installationPath',
                '-utf8']).decode('utf-8-sig').strip()
            env['D1_VC'] = str(Path(root) / 'VC/Auxiliary/Build/vcvars64.bat')
            setup = 'call "%D1_VC%" >nul || exit /b 1\n'
        (directory / 'build.cmd').write_text('@echo off\n' + setup +
            'cl /nologo /utf-8 /std:c11 /O2 /W3 /WX /I. /I"%D1_SRC%" worker.c /Fe:worker.exe\n',
            encoding='ascii')
        subprocess.run(['cmd.exe', '/d', '/c', 'build.cmd'], env=env, cwd=directory, check=True)
    else:
        subprocess.run([os.environ.get('CC', 'cc'), '-std=c11', '-O2', '-I.', '-I', str(SRC),
                        'worker.c', '-o', 'worker.exe'], cwd=directory, check=True)


class Result(NamedTuple):
    action: str
    seq: int
    flags: int
    prompt: str
    attempts: int
    legacy: int


class MailboxWorkerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        td = tempfile.TemporaryDirectory()
        cls.addClassCleanup(td.cleanup)
        cls.directory = Path(td.name)
        build(cls.directory)

    def flow(self, *steps):
        # Each line advances the clock by N ms before injecting optional events.
        raw = subprocess.check_output([str(self.directory / 'worker.exe')], cwd=self.directory,
                                      input=('\n'.join(steps) + '\n').encode('ascii'), timeout=10)
        rows = [Result(op, int(seq), int(flags), prompt, int(attempts), int(legacy))
                for op, seq, flags, prompt, attempts, legacy in
                (line.split() for line in raw.decode('ascii').splitlines())]
        self.assertEqual(len(rows), len(steps))
        return rows

    def test_code_consumed_or_expired(self):
        rows = self.flow('0', '250 press', '250', '3000 consume', '250 press', '120000')
        self.assertEqual([(r.action, r.prompt) for r in rows], [
            ('sync', '-'), ('pair', 'CODE'), ('-', 'CODE'), ('sync', '-'),
            ('pair', 'CODE'), ('cancel', '-')])

    def test_cancel_while_posting_or_displaying(self):
        for steps in [('0 press dismiss', '250'), ('0 press', '250 cancel')]:
            with self.subTest(steps=steps):
                rows = self.flow(*steps, '5000')
                self.assertEqual([r.action for r in rows], ['pair', 'cancel', '-'])
                self.assertEqual([r.prompt for r in rows[1:]], ['-', '-'])

    def test_late_response_never_restores_digits(self):
        # Check the deadline both with and without a concurrent display poll.
        for event in ('timeout', 'late', 'loss'):
            with self.subTest(event=event):
                rows = self.flow('0 press ' + event, '250', '5000')
                self.assertEqual([r.action for r in rows], ['pair', 'cancel', '-'])
                self.assertNotIn('CODE', [r.prompt for r in rows])
                self.assertEqual(rows[-1].prompt, '-')

    def test_replacement_during_pair_retires_previous_ticket_first(self):
        rows = self.flow('0 press replace', '250', '250')
        self.assertEqual([(r.action, r.prompt) for r in rows],
                         [('pair', 'WAIT'), ('cancel', 'WAIT'), ('pair', 'CODE')])

    def test_offline_replacement_does_not_lose_old_ticket_or_auto_issue(self):
        rows = self.flow('0 press', '250 offline press', '3000', '250 online', '250', '250 press')
        self.assertEqual([r.action for r in rows], ['pair', '-', '-', 'cancel', '-', 'pair'])
        self.assertEqual([r.prompt for r in rows], ['CODE', 'OFF', '-', '-', '-', 'CODE'])

    def test_failed_cancel_is_retried_before_reissue(self):
        rows = self.flow('0 press', '250 press loss', '250', '5000', '250')
        self.assertEqual([r.action for r in rows], ['pair', 'cancel', '-', 'cancel', 'pair'])
        self.assertEqual([r.prompt for r in rows], ['CODE', 'WAIT', 'WAIT', 'WAIT', 'CODE'])

    def test_receipts_and_duplicate_delivery(self):
        rows = self.flow('0 message', '250 duplicate', '250 save', '250 show', '250 legacy',
                         '250 message wake', '250', '250 show save')
        self.assertEqual([(r.seq, r.flags) for r in rows],
                         [(0, 0), (1, 1), (1, 5), (1, 7), (0, 0), (1, 7), (2, 1), (2, 7)])
        self.assertEqual([r.attempts for r in rows], [1, 1, 1, 1, 1, 2, 2, 2])
        self.assertEqual(rows[4].action, '-')
        self.assertEqual(rows[-1].legacy, 0)

    def test_only_confirmed_absence_of_identity_allows_legacy_text(self):
        for profile in ('no_namespace', 'no_key', 'open_error', 'read_error', 'short_record',
                        'bad_record', 'no_task', 'provision', 'failed_commit'):
            with self.subTest(profile=profile):
                subprocess.run([str(self.directory / 'worker.exe'), profile], cwd=self.directory,
                               check=True, timeout=10)

    def test_idle_wake_requires_exact_bytes_and_never_supplies_text(self):
        rows = self.flow('0', '300000 message invalid legacy', '250 wake', '250 show save',
                         '250 legacy invalid', '250 wake', '749 wake', '1')
        self.assertEqual([r.action for r in rows], ['sync', '-', 'sync', 'sync', '-', '-', '-', 'sync'])
        self.assertEqual([r.attempts for r in rows], [0, 0, 1, 1, 1, 1, 1, 1])
        self.assertEqual(rows[3], Result('sync', 1, 7, '-', 1, 0))
        self.assertEqual(rows[-1], rows[3])

    def test_lost_wake_polls_latest_at_idle_deadline(self):
        rows = self.flow('0', '1 message', '899999', '2699999 message', '1', '250 show save')
        self.assertEqual([r.action for r in rows], ['sync', '-', '-', '-', 'sync', 'sync'])
        self.assertEqual(rows[-1], Result('sync', 2, 7, '-', 1, 0))

    def test_hourly_fallback_reschedules_and_wake_bypasses_the_wait(self):
        rows = self.flow('0', '3600000', '2700000 message', '250 wake', '250 show save')
        self.assertEqual([r.action for r in rows], ['sync', 'sync', '-', 'sync', 'sync'])
        self.assertEqual(rows[-1], Result('sync', 1, 7, '-', 1, 0))

    def test_reconnect_fetches_latest_after_missed_wake_and_broken_post(self):
        for outage in ('offline wake', 'offline', 'wake drop_link'):
            with self.subTest(outage=outage):
                rows = self.flow('0', '60000 message ' + outage, '250 online message', '250 show save')
                self.assertEqual(rows[1].attempts, 0)
                self.assertEqual(rows[2].action, 'sync')
                self.assertEqual(rows[-1], Result('sync', 2, 7, '-', 1, 0))

    def test_rejected_message_returns_to_idle_then_wakes(self):
        rows = self.flow('0 reject message', *(['8000'] * 13), '60000', '250 allow wake', '250')
        self.assertTrue(all(r.seq == r.flags == 0 for r in rows[:-1]))
        self.assertEqual([r.action for r in rows[-4:]], ['-', '-', 'sync', 'sync'])
        self.assertEqual(rows[-1], Result('sync', 1, 1, '-', 14, 0))

    def test_transport_backoff(self):
        rows = self.flow('0 loss', '4999', '1 loss', '9999', '1', '5000')
        self.assertEqual([r.action for r in rows], ['sync', '-', 'sync', '-', 'sync', '-'])


if __name__ == '__main__':
    unittest.main()
