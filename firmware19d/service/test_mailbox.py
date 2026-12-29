"""Offline checks. Neither import pyserial nor enumerate attached devices."""
from contextlib import redirect_stderr, redirect_stdout
from hashlib import sha256
import importlib.util
from io import StringIO
import json
from pathlib import Path
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

# Resolve the local script explicitly to avoid Python's stdlib mailbox.
spec = importlib.util.spec_from_file_location("d1_usb_mailbox", Path(__file__).with_name("mailbox.py"))
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)

SERIAL = "a1:b2-c3:d4-e5:f6"
USB_HASH = sha256(b"A1B2C3D4E5F6").hexdigest()
CONFIG = dict(id="LAB902", host="test-1.dev-hz.cloudbasefunction.cn", token="b7" * 32,
              usbSha256=USB_HASH)
BOARD = SimpleNamespace(vid=0x303A, pid=0x1001, device="COM12", serial_number=SERIAL)
WIFI = dict(mode="off", trial=False, allowed=True, ap_ssid="LED-Demo-E5F6")
OFF = dict(fw="0.9.1", build="D1-19D-B01", boot_checks=True, nvs=True, fault_latched=False,
           fault_count=0, ota_armed=False, supply_mode="host", wifi=WIFI, power_state="off",
           ledpwr=False, greeting_pending=False, autoplay=False, request=dict(display_arm=False),
           feedback=dict(pwr_pg=True))
RUNNING = dict(OFF, wifi=dict(WIFI, mode="sta"), ledpwr=True, power_state="on", autoplay=True)


class FakePort:
    def __init__(self):
        self.opened = self.closed = False
        self.writes = []
        self.states = [RUNNING, OFF]
        self.reply = {"restart_required": True}
        self.ok = True
        self.error = False

    def open(self):
        assert self.port == "COM12" and self.dtr is False and self.rts is False
        self.opened = True

    def close(self):
        self.closed = True

    def reset_input_buffer(self):
        self.lines = []

    def write(self, packet):
        assert self.opened and not self.closed and packet.endswith(b"\n")
        self.writes.append(packet.decode("ascii").rstrip("\n"))
        cmd = self.writes[-1].split()[0]
        result = dict(cmd=cmd, ok=True, data={})
        if cmd == "status":
            result["data"] = self.states.pop(0) if len(self.states) > 1 else self.states[0]
        elif cmd == "mailbox":
            if self.error:
                raise OSError(self.writes[-1] + SERIAL)
            result.update(ok=self.ok, data=self.reply)
        self.lines.extend([b"booting\n", b"@invalid\n", b'@{"cmd":"other"}\n',
                           b"@" + json.dumps(result).encode("ascii") + b"\r\n"])
        return len(packet)

    def read_until(self, end, size):
        return self.lines.pop(0)


class MailboxTests(unittest.TestCase):
    def invoke(self, port, *, args=("--apply",), raw=None, scans=None):
        if scans is None:
            scans = [[BOARD]] * 3
        scan = Mock(side_effect=scans)
        create = Mock(return_value=port)
        stdin = StringIO(raw if raw is not None else json.dumps(CONFIG) + "\n")
        output = StringIO()
        with patch.object(tool.sys, "argv", ["mailbox.py", *args]), \
                patch.object(tool.sys, "stdin", stdin), \
                patch.object(tool, "drivers", return_value=(scan, create)), \
                patch.object(tool.time, "sleep"), \
                patch.object(tool.time, "monotonic", side_effect=range(100)), \
                redirect_stdout(output), redirect_stderr(output):
            rc = tool.main()
        for value in (SERIAL, "A1B2C3D4E5F6", USB_HASH, CONFIG["token"]):
            self.assertNotIn(value, output.getvalue())
        self.assertEqual(port.opened, port.closed)
        return rc

    def test_other_enrolled_panel_keeps_exact_usb_check(self):
        alt = dict(CONFIG, id='PANEL20')
        self.assertEqual(self.invoke(FakePort(), raw=json.dumps(alt)), 0)
        alt['usbSha256'] = '0' * 64
        self.assertEqual(self.invoke(FakePort(), raw=json.dumps(alt)), 1)

    def test_stop_and_apply_once(self):
        port = FakePort()
        port.states.insert(1, dict(OFF, power_state="draining"))
        self.assertEqual(self.invoke(port), 0)
        self.assertEqual(port.writes, ["status", "ledpwr off", "wifi off", "status", "status",
                                       "mailbox {host} {token}".format(**CONFIG)])

    def test_off_still_cancels_autoplay(self):
        port = FakePort()
        port.states = [OFF]
        self.assertEqual(self.invoke(port), 0)
        self.assertEqual(port.writes[:-1], ["status", "ledpwr off", "status"])

    def test_explicit_flag_and_valid_pipe_required(self):
        for args in [(), ("--apply", CONFIG["token"]), ("--preview",)]:
            port = FakePort()
            self.assertEqual(self.invoke(port, args=args), 1)
            self.assertFalse(port.opened)
        for change in (dict(token="X" * 64), dict(token="a" * 63), dict(id="../LED001"),
                       dict(usbSha256="A" * 64), dict(host="x.y.dev-hz.cloudbasefunction.cn"),
                       dict(host="evil.test"), dict(host="-x.dev-hz.cloudbasefunction.cn"),
                       dict(host=CONFIG["host"] + "\n"), dict(extra="value")):
            port = FakePort()
            self.assertEqual(self.invoke(port, raw=json.dumps(dict(CONFIG, **change))), 1)
            self.assertFalse(port.opened)
        for raw in ("", "{", '[]', '{"id":"LAB902",' + json.dumps(CONFIG)[1:]):
            port = FakePort()
            self.assertEqual(self.invoke(port, raw=raw), 1)
            self.assertFalse(port.opened)

    def test_missing_ambiguous_or_wrong_usb_never_opened(self):
        other = SimpleNamespace(**dict(vars(BOARD), serial_number="000000000001"))
        for devices in ([], [BOARD, other], [BOARD, BOARD], [other],
                        [SimpleNamespace(**dict(vars(BOARD), vid=0))],
                        [SimpleNamespace(**dict(vars(BOARD), pid=0))],
                        [SimpleNamespace(**dict(vars(BOARD), serial_number=None))],
                        [SimpleNamespace(**dict(vars(BOARD), device="COM0"))]):
            port = FakePort()
            self.assertEqual(self.invoke(port, scans=[devices]), 1)
            self.assertFalse(port.opened)
            self.assertEqual(port.writes, [])

    def test_usb_removed_or_changed(self):
        port = FakePort()
        self.assertEqual(self.invoke(port, scans=[[BOARD], []]), 1)
        self.assertEqual(port.writes, [])
        port = FakePort()
        other = SimpleNamespace(**dict(vars(BOARD), device="COM24"))
        self.assertEqual(self.invoke(port, scans=[[BOARD], [BOARD], [other]]), 1)
        self.assertEqual(port.writes, ["status", "ledpwr off", "wifi off", "status"])

    def test_reject_before_stopping(self):
        for change in (dict(fw="0.8.0"), dict(build="D1-09"), dict(boot_checks=False),
                       dict(nvs=False), dict(ota_armed=True), dict(fault_latched=True),
                       dict(fault_count=1), dict(supply_mode="power_only"),
                       dict(wifi=dict(WIFI, trial=True))):
            port = FakePort()
            port.states = [dict(RUNNING, **change)]
            self.assertEqual(self.invoke(port), 1)
            self.assertEqual(port.writes, ["status"])

    def test_explicit_wifi_off_requires_independent_power_gate(self):
        for allowed, reason, expected in ((True, "pairing_reboot", 0),
                                          (False, "pairing_reboot", 1), (True, "power", 1)):
            port = FakePort()
            port.states = [RUNNING, dict(OFF, ota_allowed=allowed,
                           wifi=dict(WIFI, allowed=False, reason=reason))]
            self.assertEqual(self.invoke(port), expected)
            self.assertEqual(any(line.startswith("mailbox ") for line in port.writes), expected == 0)

    def test_wait_for_safe_shutdown_and_same_board(self):
        for change in (dict(wifi=dict(WIFI, mode="ap")), dict(wifi=dict(WIFI, allowed=False)),
                       dict(wifi=dict(WIFI, ap_ssid="LED-Demo-1234")), dict(fw="0.8.0"),
                       dict(power_state="on"), dict(ledpwr=True), dict(autoplay=True),
                       dict(greeting_pending=True), dict(request=dict(display_arm=True)),
                       dict(feedback=dict(pwr_pg=False)), dict(feedback={})):
            port = FakePort()
            port.states = [RUNNING, dict(OFF, **change)]
            self.assertEqual(self.invoke(port), 1)
            self.assertNotIn("mailbox", [line.split()[0] for line in port.writes])

    def test_failures_are_redacted_and_never_retried(self):
        for change in (dict(error=True), dict(ok=False), dict(reply={"restart_required": 1}),
                       dict(reply={"debug": CONFIG["token"] + SERIAL})):
            port = FakePort()
            vars(port).update(change)
            self.assertEqual(self.invoke(port), 1)
            self.assertEqual([line.split()[0] for line in port.writes].count("mailbox"), 1)


if __name__ == "__main__":
    unittest.main()
