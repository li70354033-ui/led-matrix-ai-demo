"""Mock local pairing using only recorded protocol shapes, no serial device."""
from .. import pair_device as pair
from unittest.mock import Mock, patch
from pathlib import Path
import hashlib
import json
import re
import tempfile
import unittest
from types import SimpleNamespace

def sample(paired=False,mode="off"):
    return dict(build="D1-09",fw="0.2.0",boot_checks=True,nvs=True,
                ledpwr=False,power_state="off",fault_latched=False,ota_allowed=True,
                wifi=dict(paired=paired,mode=mode,trial=False))

def fake_port(data):
    port=Mock()
    def write(raw):
        port.cmd=raw.decode().split()[0]
        return len(raw)
    def read(*args):
        d=data if port.cmd=="status" else dict(paired=True,restart_required=True,armed=True)
        return b"@"+json.dumps(dict(cmd=port.cmd,data=d,ok=True)).encode()+b"\r\n"
    port.write.side_effect=write
    port.read_until.side_effect=read
    return port


def b01(paired=False,mode="off",running=False):
    v=sample(paired,mode)
    v.update(build=pair.BUILD,fw="0.2.7",ledpwr=running,power_state="on" if running else "off",
             feedback={"pwr_pg":True},request={"display_arm":running},autoplay=running,greeting_pending=False)
    v["wifi"]["ap_ssid"]="LED-Demo-FADE"
    return v

class PairTest(unittest.TestCase):
    def test_auto_pair_requires_local_allowlist(self):
        with patch.object(pair, "B01_SERIAL_SHA256", None):
            with self.assertRaisesRegex(ValueError, "b01.sha256"):
                pair.b01_port([])

    def test_b01_usb_only(self):
        hid="12:34:56:AB:CD:EF"
        dev=SimpleNamespace(device="COM51",vid=0x303A,pid=0x1001,serial_number=hid)
        other=SimpleNamespace(device="COM52",vid=0x303A,pid=0x1001,serial_number=None)
        with patch.object(pair,"B01_SERIAL_SHA256",hashlib.sha256(hid.replace(":","").encode()).hexdigest()):
            self.assertEqual(pair.b01_port([other,dev]),"COM51")
            for ports in ([other],[dev,dev],[]):
                with self.assertRaises(ValueError):
                    pair.b01_port(ports)
            dev.pid=1
            with self.assertRaises(ValueError):
                pair.b01_port([dev])
        for build in ("D1-09","D1-15-B01","D1-16-B02"):
            port=fake_port(b01()|dict(build=build))
            with self.assertRaises(ValueError):
                pair.provision(port,"pair",automatic=True)
            self.assertEqual(port.write.call_count,1)

    def test_autoplay_confirmed_stop_before_pair(self):
        for action in ("pair","rotate"):
            rotate=action=="rotate"
            initial=b01(rotate,"sta" if rotate else "off",True)
            port=Mock()
            with patch.object(pair,"exchange",return_value=initial) as ex,patch("builtins.input",return_value=""):
                pair.provision(port,action)
                self.assertEqual(ex.call_count,1)
            responses=[initial,{}]+([{}] if rotate else [])+[initial,b01(rotate),dict(paired=True,restart_required=True),dict(reboot=True)]
            with patch.object(pair,"exchange",side_effect=responses) as ex,patch("builtins.input",side_effect=["PAIR","REBOOT"]),patch("builtins.print"):
                pair.provision(port,action)
                calls=[r.args[1].split()[:2] if not r.args[1].startswith("pair ") else ['pair'] for r in ex.call_args_list]
                self.assertEqual(calls,[['status'],['ledpwr','off']]+([['wifi','off']] if rotate else [])+
                                      [['status'],['status'],['pair'],['reboot']])
        for change in [dict(fault_latched=True),dict(nvs=False),dict(build="D1-15-B01")]:
            with patch.object(pair,"exchange",side_effect=[b01(),{},b01()|change]) as ex,patch("builtins.input",return_value="PAIR"):
                with self.assertRaises(ValueError):
                    pair.provision(Mock(),"pair")
                self.assertEqual(ex.call_count,3)

    def test_window_does_not_print_or_write_before_qr_ready(self):
        try:
            import tkinter.messagebox
        except ImportError:
            self.skipTest("tkinter not installed")
        port=Mock(port="COM12")
        with patch("tkinter.messagebox.askokcancel",return_value=True),patch("builtins.print") as echo,\
             patch.object(pair,"qr_panel",side_effect=RuntimeError("QR unavailable")),\
             patch.object(pair,"exchange",return_value=b01()) as ex:
            with self.assertRaises(RuntimeError):
                pair.provision(port,"pair",window=Mock())
            self.assertEqual(ex.call_count,1)
            echo.assert_not_called()
        with patch("tkinter.messagebox.askokcancel",return_value=True),patch("builtins.print") as echo,\
             patch.object(pair,"qr_panel") as make,patch.object(pair,"show_panel") as show,\
             patch.object(pair,"exchange",side_effect=[b01(),{},b01(),dict(paired=True,restart_required=True)]) as ex:
            pair.provision(port,"pair",window=Mock())
            self.assertEqual(ex.call_args.args[1],"pair "+" ".join(make.call_args.args[-2:]))
            show.assert_called_once()
            echo.assert_not_called()

    def test_qr_roundtrip(self):
        try:
            import cv2
        except ImportError:
            self.skipTest("optional QR display not installed")
        # Both values synthetic and generated only in memory.
        for s in ("WIFI:T:WPA;S:LED-Demo-FADE;P:abcdefghijklmn123456;;","fedcba9876543210"*2):
            self.assertEqual(cv2.QRCodeDetector().detectAndDecode(pair.qr_image(s))[0],s)

    def test_permissions(self):
        for change in [dict(fault_latched=True),dict(nvs=False),dict(boot_checks=False),
                       dict(ledpwr=True),dict(build="D1-07"),dict(wifi={"mode":"off","paired":False,"trial":True})]:
            port=fake_port(sample()|change)
            with self.assertRaises(ValueError):
                pair.provision(port,"pair")
            self.assertEqual(port.write.call_count,1)
        with self.assertRaises(ValueError):pair.check_board(sample(True),"pair")
        with self.assertRaises(ValueError):pair.check_board(sample(False),"rotate")
        with self.assertRaises(ValueError):pair.check_board(sample(True,"sta"),"rotate")

    @patch("builtins.print")
    def test_pair_requires_local_consent(self,echo):
        for action in ("pair","rotate"):
            port=fake_port(sample(action=="rotate"))
            with patch("builtins.input",return_value=""):
                pair.provision(port,action)
            self.assertEqual(port.write.call_count,1)
            with patch("builtins.input",return_value="PAIR"):
                pair.provision(port,action)
            self.assertEqual(port.write.call_count,3)
            raw=port.write.call_args.args[0]
            self.assertTrue(re.fullmatch(rb"pair [a-zA-Z0-9]{20} [a-f0-9]{32}\n",raw))

    @patch("builtins.print")
    def test_upgrade_guard(self,echo):
        with tempfile.TemporaryDirectory() as folder:
            path=Path(folder)/"app.bin"
            body=bytearray(512)
            body[0]=0xe9
            body[1]=3
            body[12]=9
            body[23]=1
            body[32:36]=b"\x32\x54\xcd\xab"
            body[48:53]=b"0.2.1"
            body[80:96]=b"led_matrix_demo\0"
            path.write_bytes(body+hashlib.sha256(body).digest())
            port=fake_port(sample(True,"ap"))
            with patch("builtins.input",return_value="ARM"):
                pair.provision(port,"ota",path)
            self.assertEqual(port.write.call_args.args[0],
                ("ota arm "+hashlib.sha256(path.read_bytes()).hexdigest()+"\n").encode())
            for current in ("0.2.1","0.3.0","bogus"):
                with self.assertRaises(ValueError):pair.image_digest(path,current)
            path.write_bytes(body+bytes(32))
            with self.assertRaises(ValueError):pair.image_digest(path,"0.2.0")
