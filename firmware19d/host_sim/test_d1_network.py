"""Offline D1 network and MQTT tests with deterministic transport stubs."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
SOURCE = HERE.parent / "main"


def build(directory):
    for header in ("esp_err.h", "sdkconfig.h", "driver/gpio.h", "esp_event.h",
                   "esp_crt_bundle.h", "esp_mac.h", "esp_random.h", "esp_timer.h", "esp_tls.h",
                   "freertos/FreeRTOS.h", "freertos/task.h", "esp_netif.h", "esp_netif_sntp.h",
                   "esp_wifi.h", "esp_wifi_default.h", "esp_log.h"):
        path = directory / header
        path.parent.mkdir(exist_ok=True)
        path.touch()
    shutil.copyfile(HERE / "network_hal.c", directory / "network_hal.c")
    shutil.copyfile(HERE.parent / "font/matrix16.bin",
                    directory / "matrix16.bin")
    if os.name == "nt" and (shutil.which("cl") or not os.environ.get("CC")):
        env = dict(os.environ, D1_SOURCE=str(SOURCE))
        setup = ""
        if not shutil.which("cl"):
            vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
            root = subprocess.check_output(
                [str(vswhere), "-latest", "-products", "*", "-requires",
                 "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                 "-property", "installationPath", "-utf8"]).decode("utf-8-sig").strip()
            env["D1_VC"] = str(Path(root) / "VC/Auxiliary/Build/vcvars64.bat")
            setup = 'call "%D1_VC%" >nul || exit /b 1\n'
        (directory / "compile.cmd").write_text(
            "@echo off\n" + setup +
            'cl /nologo /std:c11 /utf-8 /Od /W3 /WX /I. /I"%D1_SOURCE%" network_hal.c /Fe:network.exe\n',
            encoding="ascii")
        subprocess.run(["cmd.exe", "/d", "/c", "compile.cmd"], check=True, cwd=directory, env=env)
    else:
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O2", "-Wall", "-Wextra",
                        "-Werror", "-I.", "-I", str(SOURCE), "network_hal.c", "-o", "network.exe"],
                       check=True, cwd=directory)
    return directory / "network.exe"


class NetworkTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory(prefix="d1-network-")
        cls.addClassCleanup(temp.cleanup)
        cls.app = build(Path(temp.name))

    def check(self, suite):
        subprocess.run([self.app, suite], cwd=self.app.parent, check=True, timeout=10)

    def test_credentials_host_topic_and_key(self):
        self.check("policy")

    def test_no_implicit_ap_and_usb_pair(self):
        self.check("pair")

    def test_http_gate_trial_sntp_reconnect_and_power(self):
        self.check("provision")

    def test_sta_power_policy_dynamic_rssi_and_ap_fallback(self):
        self.check("radio")

    def test_async_tls_call_metrics_mqtt_timestamps_and_epoch_reset(self):
        self.check("metrics")

    def test_rollback_http_timeout_wrong_wifi_nvs_and_power(self):
        self.check("rollback")

    def test_codec_limits_and_commands(self):
        self.check("codec")

    def test_verified_tls_fragmented_mqtt_retain_ack_ping_and_malformed_packets(self):
        self.check("mqtt")

    def test_tcp_socket_retry_slow_tls_handshake_mqtt_deadline_and_cancel(self):
        self.check("tls_deadlines")

    def test_bemfa_led001_wifi_to_centered_and_scrolling_matrix(self):
        self.check("bemfa")

    def test_bemfa_uid_only_clean_session_and_exact_subscription(self):
        self.check("uid")

    def test_temporary_hotspot_keys_scan_power_and_timeout(self):
        self.check("phone_keys")

    def test_phone_trial_same_hotspot_retry_cancel_and_keep_old_account(self):
        self.check("phone_rollback")

    def test_phone_uid_requires_suback_and_commit_before_delivery(self):
        self.check("phone_account")

    def test_usb_sta_requires_gesture_for_hotspot_and_radio_off_allows_pairing(self):
        self.check("usb")

    def test_usb_first_and_reconfiguration_timeout_commit_and_power_rollback(self):
        self.check("usb_rollback")

    def test_offline_calibration_window_and_trial_reason(self):
        self.check("calibration")


if __name__ == "__main__":
    unittest.main()
