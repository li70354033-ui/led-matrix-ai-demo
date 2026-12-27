"""Offline protocol tests. Never import pyserial or create a Tk window."""
import base64
import contextlib
import importlib.util
import json
from pathlib import Path
from types import SimpleNamespace
import unittest

spec = importlib.util.spec_from_file_location("d1_setup", Path(__file__).with_name("setup.py"))
setup = importlib.util.module_from_spec(spec)
spec.loader.exec_module(setup)
DUMMY = ("测试 网络", "test-only", "bemfa.com", "LED001", "app-test", "secret-fake")


def status(**updates):
    s = dict(build="D1-19D-B01", nvs=True, boot_checks=True, fault_latched=False, ledpwr=True,
             display=dict(mode="scroll", bright=15, running=True, pending=False, content_id=5, committed_id=5),
             source="cloud", wifi=dict(mode="sta", connected=True, allowed=True, ip="192.168.1.4",
                                      trial=False, last_trial="saved"),
             cloud=dict(bound=True, connected=True, accepted=4, rejected=1, reconnects=2))
    s.update(updates)
    return s


def reply(cmd, data, **extra):
    msg = dict(ok=True, cmd=cmd, data=data)
    msg.update(extra)
    return b"@" + json.dumps(msg).encode() + b"\r\n"


class Port:
    def __init__(self, frames):
        self.frames = list(frames)
        self.sent = []
        self.closed = False

    def write(self, raw):
        self.sent.append(bytes(raw))
        return len(raw)

    def read_until(self, delimiter, size):
        return self.frames.pop(0)

    @contextlib.contextmanager
    def open(self):
        try:
            yield self
        finally:
            self.closed = True


class Stop:
    def __init__(self, loops):
        self.loops = loops

    def is_set(self):
        return self.loops < 0

    def wait(self, _):
        self.loops -= 1
        return self.is_set()


def session(port, loops=0, send=True, uid=None):
    reports = []
    packet = setup.form_packet("uid" if uid is not None else "key", (*DUMMY, uid)) if send else None
    setup.run_session(packet, False, lambda *args: reports.append(args), Stop(loops), port.open)
    assert port.closed and reports[-1] == ("done", None)
    assert not packet or not any(packet)
    return reports


class TestSetup(unittest.TestCase):
    def test_packet_order_and_terminators(self):
        packet = setup.encode_request(*DUMMY)
        self.assertEqual(packet[:10], b"provision ")
        self.assertEqual(packet[-1:], b"\n")
        self.assertEqual(base64.b64decode(packet[10:-1], validate=True),
                         ("\0".join(DUMMY) + "\0").encode())

    def test_payload_limits(self):
        fields = ("测"*10+"12", "a"*64, "v."*43+"bemfa.com", "a"*64, "a"*64, "s"*96)
        self.assertLess(len(setup.encode_request(*fields)), 600)
        for i, bad in enumerate(("测"*11, "z"*64, "a"*64+".bemfa.com", "hi_2", "x"*65, "y"*97)):
            with self.subTest(i=i), self.assertRaises(setup.Problem):
                setup.encode_request(*fields[:i], bad, *fields[i+1:])

    def test_invalid_input(self):
        for i, bad in [(0, "a\0b"), (1, "12345"), (2, "evilbemfa.com"), (2, "h.bemfa.com:8883"),
                       (2, "https://bemfa.com/"), (3, "LED001/#"), (4, "a b"), (5, "")]:
            with self.subTest(i=i), self.assertRaises(setup.Problem):
                setup.encode_request(*DUMMY[:i], bad, *DUMMY[i+1:])

    def test_host_and_spaces(self):
        wire = setup.encode_request(" 带空格 ", " w pass ", " R1.BEMFA.COM ", *DUMMY[3:])
        self.assertEqual(base64.b64decode(wire[10:]).decode().split("\0")[:3],
                         [" 带空格 ", " w pass ", "r1.bemfa.com"])

    def test_explicit_wifi_only(self):
        packet = setup.encode_request(*DUMMY, wifi_only=True)
        self.assertEqual(base64.b64decode(packet[10:]).decode().split("\0"),
                         [*DUMMY[:2], "", "", "", "", ""])

    def test_uid_packet_and_field_isolation(self):
        uid = "ab3D" * 8
        fields = (*DUMMY, uid)
        packet = setup.form_packet("uid", fields)
        self.assertTrue(packet.startswith(b"provision_uid "))
        content = base64.b64decode(packet[len(b"provision_uid "):-1], validate=True)
        self.assertEqual(content.decode().split("\0"), [*DUMMY[:4], "", uid, ""])
        self.assertEqual(setup.form_packet("key", fields), setup.encode_request(*DUMMY))
        self.assertEqual(setup.form_packet("wifi", fields), setup.encode_request(*DUMMY, wifi_only=True))

    def test_uid_validation(self):
        for uid in ("", "A"*31, "0"*33, "A"*31+"g", "F"*31+" ", "A"*32+"\n", "Ｄ"*32, "1"*31+"\0"):
            with self.subTest(length=len(uid)), self.assertRaises(setup.Problem):
                setup.form_packet("uid", (*DUMMY, uid))
        with self.assertRaises(setup.Problem):
            setup.encode_request(*DUMMY, uid="f"*32)
        with self.assertRaises(setup.Problem):
            setup.encode_request(*DUMMY[:4], "", "", uid="f"*32, wifi_only=True)
        with self.assertRaises(setup.Problem):
            setup.form_packet("unknown", (*DUMMY, "f"*32))

    def test_correct_uid_response_required(self):
        uid = "ab3D" * 8
        p = Port([reply("status", status()), reply("provision", {}, ok=False),
                  reply("provision_uid", {"trial": True}), reply("status", status())])
        reports = session(p, 1, uid=uid)
        self.assertEqual(p.sent, [b"status\n", setup.form_packet("uid", (*DUMMY, uid)), b"status\n"])
        self.assertEqual(reports[0][0], "submitted")
        self.assertIn("欢迎", reports[1][1][1])
        self.assertNotIn(uid, str(reports))

    def test_uid_mismatched_reply_or_rejection(self):
        uid = "Ff1D"*8
        for cmd in ("provision_uid", "provision"):
            with self.subTest(cmd=cmd):
                p = Port([reply("status", status()), reply(cmd, {}, ok=False, err=uid)])
                reports = session(p, 1, uid=uid)
                self.assertEqual(len(p.sent), 2)
                self.assertEqual(reports[0][0], "error")
                self.assertNotIn(uid, str(reports))

    def test_describe_still_accepts_wrapper_call(self):
        original = setup.describe
        def wrapped(s, *a, **k):
            return original(s, *a, **k)
        self.assertEqual(wrapped(status(), True, False), wrapped(status(), submitted=True, wifi_only=False))

    def test_auth_failures_and_unbound_explain_both_methods(self):
        for bound, state, label in [(False, "off", "未绑定"), (True, "auth_failed", "认证失败")]:
            with self.subTest(bound=bound):
                fields, hint = setup.describe(status(cloud=dict(bound=bound, state=state)))
                self.assertIn(label, fields[2])
                for message in (fields[2], hint):
                    self.assertIn("账号私钥 UID", message)
                    self.assertIn("appID + secretKey", message)

    def test_restored_scene_distinct_from_live_message_and_power(self):
        for src, store in (("saved", "restored"), ("saved", None), ("boot", "restored")):
            fields, _ = setup.describe(status(source=src, store=store, ledpwr=False))
            self.assertIn("已从板上恢复", fields[4])
            self.assertIn("未点亮", fields[4])
        for src in ("cloud", "local", "test", "autoplay"):
            fields, _ = setup.describe(status(source=src, store="restored"))
            self.assertNotIn("已从板上恢复", fields[4])

    def test_cloud_scene_write_state_is_independent_of_wifi_save(self):
        for store, feedback in (("pending", "尚未保存"), ("saved", "已保存到板上"),
                                ("write_failed", "未保存")):
            with self.subTest(store=store):
                s = status(store=store)
                fields, hint = setup.describe(s)
                self.assertIn("已保存到板上", fields[0])
                self.assertIn(feedback, fields[4])
                if store != "saved":
                    self.assertIn(feedback, hint)
                s["ledpwr"] = False
                dark, _ = setup.describe(s)
                self.assertIn(feedback, dark[4])
                self.assertIn("未点亮", dark[4])

    def test_receive_diagnostics(self):
        s=status(store="saved")
        s["cloud"].update(last_failed=True, last_reject="too_long", rejected_bytes=1025,
                          last_bytes=1024, limit_bytes=1024, last_replaced=0)
        fields,note=setup.describe(s)
        self.assertIn("超过 1024 字节（1025 字节）",fields[3])
        self.assertIn("未显示",note)
        s["cloud"].update(last_failed=False,last_replaced=2)
        fields,note=setup.describe(s)
        self.assertIn("上次拒收",fields[3])
        self.assertIn("2 个缺字",note)
        s["cloud"].update(last_reject="unknown_payload", last_failed=True)
        fields,note=setup.describe(s)
        self.assertNotIn("unknown_payload"," ".join(fields)+note)
        self.assertIn("原因未知",note)
        s["store"]="no_memory"
        self.assertIn("未保存",setup.describe(s)[1])

    def test_trial_reason_whitelist_and_rollback(self):
        reasons = {"power", "save_failed", "trial_failed", "radio_start", "link_lost",
                   "no_ap", "wifi_auth", "dhcp_timeout", "http_busy", "cancelled"}
        self.assertEqual(reasons, set(setup.TRIAL_REASON))
        for code in reasons:
            with self.subTest(code=code):
                s = status()
                s["wifi"].update(last_trial="failed", trial_reason=code)
                for submitted in (False, True):
                    fields, note = setup.describe(s, submitted)
                    self.assertIn(setup.TRIAL_REASON[code], fields[0])
                    self.assertIn(setup.TRIAL_REASON[code], note)
                    self.assertNotIn("欢迎", note)

    def test_unknown_trial_reasons_are_never_echoed(self):
        for unknown in (None, DUMMY[-1], [DUMMY[-1]], {"value": DUMMY[-1]}):
            s = status(store=unknown)
            s["wifi"].update(last_trial="failed", trial_reason=unknown)
            result = setup.describe(s)
            self.assertEqual("失败", result[0][0])
            self.assertNotIn(DUMMY[-1], str(result))
        s["wifi"].update(last_trial="saved", trial_reason="no_ap")
        self.assertNotIn(setup.TRIAL_REASON["no_ap"], str(setup.describe(s)))

    def test_port_identity(self):
        good = SimpleNamespace(vid=0x303A, pid=0x1001, device="COM15")
        other = SimpleNamespace(vid=None, pid=None, device="COM20")
        remote = SimpleNamespace(vid=0x303A, pid=0x1001, device="socket://example")
        self.assertEqual(setup.choose_port([good, other]), "COM15")
        for ports in [[], [good, good], [other], [remote]]:
            with self.assertRaises(setup.Problem):
                setup.choose_port(ports)

    def test_identity_and_boot_before_write(self):
        for s in [status(build="D1-15-B01"), status(boot_checks=False), status(nvs=False),
                  status(fault_latched=True), status(wifi=dict(allowed=False, trial=False)),
                  status(wifi=dict(allowed=True, trial=True))]:
            p = Port([reply("status", s)])
            self.assertEqual(session(p)[0][0], "error")
            self.assertEqual(p.sent, [b"status\n"])

    def test_d17_avoid_clearing_a_binding(self):
        p=Port([reply("status",status())])
        packet=setup.encode_request(*DUMMY,wifi_only=True)
        reports=[]
        setup.run_session(packet,True,lambda *args:reports.append(args),Stop(0),p.open)
        self.assertEqual(p.sent,[b"status\n"])
        self.assertEqual(reports[0][0],"error")
        self.assertIn("保留原账号",reports[0][1])
        self.assertFalse(any(packet))

    def test_d17_phone_owns_setup(self):
        for wifi in (dict(mode="ap",ui="confirm"),dict(mode="sta",cloud_result="pending")):
            s=status()
            s["wifi"].update(wifi)
            p=Port([reply("status",s)])
            self.assertEqual(session(p)[0][0],"error")
            self.assertEqual(p.sent,[b"status\n"])
    def test_trial_then_subscribed(self):
        wait = status(wifi=dict(allowed=True, trial=True, last_trial="pending"))
        p = Port([b"boot log\r\n", b"@!bad\r\n", reply("boot", {}), reply("status", status()),
                  reply("provision", {"trial": True}), reply("status", wait), reply("status", status())])
        reports = session(p, 2)
        self.assertEqual(p.sent, [b"status\n", setup.encode_request(*DUMMY), b"status\n", b"status\n"])
        self.assertIn("试连", reports[1][1][0][0])
        fields, note = reports[2][1]
        self.assertIn("欢迎", note)
        self.assertIn("已订阅", fields)
        self.assertIn("拒绝 1", fields[3])
        self.assertIn("云端画面", fields[4])

    def test_monitor_sends_no_config(self):
        p = Port([reply("status", status())])
        reports = session(p, send=False)
        self.assertEqual(p.sent, [b"status\n"])
        self.assertEqual(reports[0][0], "state")

    def test_saved_topic_is_read_only_and_case_sensitive(self):
        s = status()
        s["cloud"].update(topic="Led002", host="mqtt.bemfa.com", last_error="none",
                          uid="ab3D"*8, appid="private", secret="ignored")
        p = Port([reply("status", s)])
        reports = session(p, send=False)
        self.assertEqual(p.sent, [b"status\n"])
        fields, _ = reports[0][1]
        self.assertEqual(fields[2], "已订阅")
        self.assertIn("Led002", fields[5])
        self.assertIn("mqtt.bemfa.com", fields[5])
        for value in ("LED001", "ab3D"*8, "private", "ignored"):
            self.assertNotIn(value, str(reports))

    def test_no_pending_or_unverified_binding_in_status(self):
        s = status()
        s["wifi"]["cloud_result"] = "pending"
        s["cloud"].update(topic="LED002", host="mqtt.bemfa.com", state="subscribing")
        fields, note = setup.describe(s)
        self.assertNotIn("已订阅", fields[2])
        self.assertIn("验证", note)
        self.assertIn("LED002", fields[5])  # Previous saved binding only.
        s["cloud"]["bound"] = False
        self.assertNotIn("LED002", str(setup.describe(s)))
        old = setup.describe(status())
        self.assertIn("已绑定", old[0][5])
        self.assertNotIn("LED001", str(old))
        for topic, host in [("a"*32, "bemfa.com"), ("LED002", "f"*32+".bemfa.com"),
                            ("secret-fake", "bemfa.com"), ("LED002", "evilbemfa.com"),
                            ("LED002", "h.bemfa.com:9503"), ("LED002", "z"*63+".x"*14+".bemfa.com"),
                            ("LED002", None), (["LED002"], "bemfa.com")]:
            with self.subTest(topic=topic, host=host):
                fields, _ = setup.describe(status(cloud=dict(bound=True, topic=topic, host=host)))
                self.assertIn("未提供", fields[5])
                self.assertNotIn(str(topic), fields[5])
                self.assertNotIn(str(host), fields[5])

    def test_binding_failure_survives_rollback_without_claiming_new_subscription(self):
        s = status()
        s["wifi"]["cloud_result"] = "failed"
        s["cloud"].update(topic="LED002", host="bemfa.com", last_error="subscribe_failed")
        fields, note = setup.describe(s)
        self.assertIn("已订阅", fields[2])
        self.assertIn("上次绑定失败", fields[2])
        self.assertIn("订阅失败", fields[2])
        self.assertIn("原绑定已保留", note)
        self.assertIn("LED002", fields[5])
        self.assertNotIn("欢迎", note)
        s["cloud"].update(bound=False, connected=False, state="off")
        for code in ("time_timeout", "bind_timeout", "save_failed", "power", "link_lost",
                     "interrupted", "tcp_timeout", "tls_failed", "not_authorized", "ack_timeout"):
            with self.subTest(code=code):
                s["cloud"]["last_error"] = code
                fields, note = setup.describe(s)
                self.assertIn(setup.CLOUD[code], fields[2])
                self.assertIn("未保存", note)
                self.assertNotIn("LED002", str(fields))
        s["wifi"]["mode"] = "ap"
        for unknown in (None, "none", DUMMY[-1], [DUMMY[-1]], {"err": DUMMY[-1]}):
            s["cloud"].update(last_error=unknown, state=unknown)
            fields, _ = setup.describe(s)
            self.assertIn("暂停", fields[2])
            self.assertIn("未提供具体原因", fields[2])
            self.assertNotIn(DUMMY[-1], str(fields))

    def test_old_subscription_after_rollback(self):
        s = status()
        for result in ("none", "failed", "pending"):
            s["wifi"]["last_trial"] = result
            self.assertNotIn("欢迎", setup.describe(s, submitted=True)[1])

    def test_no_secret_or_unknown_code_echo(self):
        p = Port([reply("status", status()), reply("provision", {}, ok=False, err=DUMMY[-1])])
        reports = session(p)
        self.assertEqual(len(p.sent), 2)
        self.assertNotIn(DUMMY[-1], str(reports))
        s = status(wifi=dict(ip=DUMMY[0], mode="sta", connected=True), cloud={"state": DUMMY[-1]})
        for secret in DUMMY:
            self.assertNotIn(secret, str(setup.describe(s)))

    def test_lost_reply_never_retries_config(self):
        p = Port([reply("status", status())])
        reports = session(p)
        self.assertEqual(len(p.sent), 2)
        self.assertEqual(reports[0][0], "error")
        self.assertNotIn(DUMMY[-1], str(reports))


if __name__ == "__main__":
    unittest.main()
