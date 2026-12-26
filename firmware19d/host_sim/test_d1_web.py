"""Run real D1 HTTP routing and policy against a deterministic host HAL.

python -B -X utf8 -m unittest -v firmware.host_sim.test_d1_web

No socket, board, cloud account or flash access. SHA-256 is computed in Python
over the actual byte sequence delivered to the mock PSA update function.
"""
import ctypes as c
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time
import unittest
from urllib.parse import urlencode

HERE = Path(__file__).resolve().parent
SRC = HERE.parent / "main"
FONT = (HERE.parent/"font/matrix16.bin").read_bytes()
HTML = (SRC/"web/index.html").read_bytes()
SETUP = (SRC/"web/setup.html").read_bytes()
CURRENT, = re.findall(rb'#define FW_VERSION "([.\d]+)"', (SRC/"version.h").read_bytes())
AUTH = b"Bearer " + b"0"*32  # Recognized only by the local mock.
BINARY = b"application/octet-stream"
FORM = b"application/x-www-form-urlencoded"
JSON = b"application/json"
TEXT = b"text/plain;charset=UTF-8"
HOST = b"192.168.4.1"
SHA = c.CFUNCTYPE(None,c.c_void_p,c.c_size_t,c.c_void_p)


@SHA
def sha256(source, size, dst):
    c.memmove(dst, hashlib.sha256(c.string_at(source, size)).digest(), 32)


def compile_mock(d):
    for path in ("esp_err esp_http_server esp_timer esp_ota_ops esp_attr esp_heap_caps "
                 "unistd sys/time lwip/sockets freertos/FreeRTOS freertos/task psa/crypto").split():
        target = d/(path+".h")
        target.parent.mkdir(exist_ok=True)
        target.touch()
    # MSVC does not understand the six GCC asm aliases for IDF embedded
    # resources. Only replace these six declarations with HAL-owned pointers.
    src = (SRC/"d1_web.c").read_bytes()
    modified, count = re.subn(
        rb'(?m)^extern const uint8_t (html|font|setup)_(start|end)\[\] asm\("[^"]+"\);[ \t]*\r?$',
        b'', src)
    if count != 6:
        raise ValueError("Review IDF linker declarations before adapting this test")
    (d/"d1_web_host.c").write_bytes(modified)
    shutil.copyfile(HERE/"web_hal.c", d/"host.c")
    if os.name=="nt":
        env = dict(os.environ, D1_SRC=str(SRC))
        setup = ""
        if not shutil.which("cl"):
            finder = Path(os.environ["ProgramFiles(x86)"])/"Microsoft Visual Studio/Installer/vswhere.exe"
            root = subprocess.check_output([str(finder),"-latest","-products","*","-requires",
                "Microsoft.VisualStudio.Component.VC.Tools.x86.x64","-property","installationPath",
                "-utf8"]).decode("utf-8-sig").strip()
            env["D1_VC"] = str(Path(root)/"VC/Auxiliary/Build/vcvars64.bat")
            setup = 'call "%D1_VC%" >nul || exit /b 1\n'
        (d/"build.cmd").write_text('@echo off\n'+setup+
            'cl /nologo /utf-8 /std:c11 /O2 /W3 /WX /LD /I. /I"%D1_SRC%" host.c /link /OUT:web.dll\n',
            encoding="ascii")
        subprocess.run(["cmd.exe","/d","/c","build.cmd"],env=env,cwd=d,check=True)
        return d/"web.dll"
    subprocess.run(["cc","-std=c11","-O2","-shared","-fPIC","-I.","-I",str(SRC),
                    "host.c","-o","web.so"],cwd=d,check=True)
    return d/"web.so"


def image(version=b"1.2.3", name=b"led_matrix_demo", chip=9, length=9137):
    """Synthetic descriptor and payload. OTA/HAL mocks do not validate an ESP image."""
    raw = bytearray(length)
    raw[0:2] = b"\xe9\x03"
    raw[12] = chip
    raw[32:36] = b"\x32\x54\xcd\xab"
    raw[48:48+len(version)] = version
    raw[80:80+len(name)] = name
    raw[288:] = bytes((i*73+3)%256 for i in range(length-288))
    return bytes(raw)


class WebTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix="d1-web-")
        def cleanup():
            # Occasionally the VC environment still holds a handle to its
            # working directory for a moment after cl.exe exits on Windows.
            for attempt in range(6):
                try:
                    tmp.cleanup()
                    return
                except PermissionError as err:
                    if getattr(err,"winerror",None)!=32 or attempt==5:
                        raise
                    time.sleep(0.15*(attempt+1))
        cls.addClassCleanup(cleanup)
        lib = cls.lib = c.CDLL(str(compile_mock(Path(tmp.name))))
        if os.name == "nt":
            from _ctypes import FreeLibrary
            cls.addClassCleanup(FreeLibrary,lib._handle)
        p,n,b,i = c.c_void_p,c.c_size_t,c.c_char_p,c.c_int
        for name, args, result in (
            ("setup",[i],None),("dns",[p,n,n],n),
            ("init",[SHA,p,n,p,n,p,n],i),("open",[c.c_uint32]*2,i),("fault",[b],None),
            ("stat",[b],i),("bytes",[b],p),("time",[c.c_int64],None),
            ("arm",[b],i),("cancel",[],None),("http",[i,b,p,n,n,b,b,b,b],i)):
            f = getattr(lib,"probe_"+name)
            f.argtypes,f.restype=args,result

    def setUp(self):
        self.assertEqual(self.lib.probe_init(sha256,HTML,len(HTML),FONT,len(FONT),SETUP,len(SETUP)),1)
        self.assertEqual(self.stat("alloc"),6)  # INTERNAL | 8BIT, no PSRAM.
        self.payload=image()

    def stat(self,k):
        return self.lib.probe_stat(k.encode())

    def buf(self,k,n=-1):
        return c.string_at(self.lib.probe_bytes(k.encode()),n)

    def fault(self,name):
        self.lib.probe_fault(name.encode())

    def call(self,uri,body=None,*,auth=AUTH,ctype=BINARY,host=HOST,origin=b"http://192.168.4.1",
             declared=None,get=None,error=None,binary=False):
        if get is None:
            get=body is None
        body=body or b""
        rc=self.lib.probe_http(1 if get else 2,uri.encode(),body,len(body),
                               len(body) if declared is None else declared,auth,ctype,host,origin)
        # -8 and -9 flag buffer guard, incomplete response, GPIO marker or wipe failures.
        self.assertIn(rc,(0,-1),uri)
        self.assertTrue(self.stat("no_store"))
        status=self.stat("status")
        raw=self.buf("response",self.stat("responded"))
        if binary:
            self.assertEqual((rc,status),(0,200))
            return raw
        reply=json.loads(raw)
        if error is None:
            self.assertEqual((rc,status,reply["ok"]),(0,200,True),reply)
        else:
            self.assertEqual((rc,status,reply["ok"],self.stat("closed")),
                             (-1,401 if error=="unauthorized" else 400,False,1),reply)
            self.assertEqual(reply.get("err"),error)
        return reply

    def arm(self,data=None):
        return self.lib.probe_arm(hashlib.sha256(self.payload if data is None else data).hexdigest().encode())

    def ota(self,error=None,data=None,**kw):
        return self.call("/api/ota",self.payload if data is None else data,error=error,**kw)

    def test_local_portal_dns(self):
        def query(packet, cap=512):
            data=c.create_string_buffer(packet,512)
            size=self.lib.probe_dns(data,len(packet),cap)
            self.assertLessEqual(size,cap)
            return data.raw[:size]
        head=bytes.fromhex("ab 03 01 00 00 01 00 00 00 00 00 00")
        name=b"\x06portal\x07example\x00"
        ipv4=name+b"\0\1\0\1"
        reply=query(head+ipv4)
        self.assertEqual(reply[:12],bytes.fromhex("ab 03 81 00 00 01 00 01 00 00 00 00"))
        self.assertEqual(reply[12:12+len(ipv4)],ipv4)
        self.assertEqual(reply[-16:],bytes.fromhex("c0 0c 00 01 00 01 00 00 00 00 00 04 c0 a8 04 01"))
        self.assertEqual(query(head[:-1]+b"\1"+ipv4+b"\0\0\x29\x02\0"+bytes(6)),reply)
        ipv6=name+b"\0\x1c\0\1"
        self.assertEqual(query(head+ipv6),reply[:7]+bytes(5)+ipv6)
        for i in range(len(head+ipv4)):
            self.assertFalse(query((head+ipv4)[:i]))
        for bad in (reply,head[:5]+b"\2"+head[6:]+ipv4,head+b"\xc0\x0c\0\1\0\1",
                    head+ipv4[:-1]+b"\3",head+b"\x40"+ipv4):
            self.assertFalse(query(bad))
        self.assertFalse(query(head+ipv4,len(head+ipv4)+1))

    def test_portal_redirect_and_separation(self):
        self.call("/setup/auth",error="unknown_route")
        self.lib.probe_setup(1)
        self.assertFalse(self.arm())
        self.assertEqual(self.call("/",binary=True,auth=None,origin=None),SETUP)
        self.assertEqual(self.stat("claims"),0)
        self.assertTrue(self.stat("csp"))
        for path in (b"/generate_204",b"/hotspot-detect.html",b"/connecttest.txt",b"/"):
            rc=self.lib.probe_http(1,path,b"",0,0,None,None,b"probe.example",None)
            self.assertEqual((rc,self.stat("status"),self.stat("location")),(0,302,1))
        for path,body in (("/api/fb",None),("/api/ota",self.payload),("/api/cmd",b"pause"),
                          ("/api/config",b"x"),("/api/status",None),("/matrix16.bin",None)):
            self.call(path,body,error="unknown_route")
        self.assertEqual(sum(self.stat(k) for k in ("commands","recv","begin","bitmap","config")),0)
        self.fault("not_paired")
        self.assertEqual(self.call("/",auth=None,binary=True),SETUP)
        self.lib.probe_setup(-1)  # stale D1 SSID while the radio is stopping
        self.fault("")
        self.call("/",error="local_only")

    def test_portal_claim_authorize_cancel(self):
        self.lib.probe_setup(1)
        claim="/setup/claim"
        cmd=b"application/json"
        args=dict(auth=None,ctype=cmd)
        self.call(claim,b"",host=b"outside.example",error="local_only",**args)
        self.call(claim,b"",origin=b"http://outside.example",error="local_only",**args)
        self.call(claim,b"",ctype=TEXT,error="invalid_request")
        self.call(claim,b"{}",error="invalid_request",**args)
        self.call(claim,error="invalid_request",**args)
        self.fault("not_ready")
        self.call(claim,b"",error="not_ready",**args)
        self.fault("")
        issued=self.call(claim,b"",**args)
        self.assertNotIn("code",issued)
        self.assertEqual(issued["auth"],2)
        self.assertEqual(self.stat("claims"),1)
        self.fault("claim_busy")
        self.call(claim,b"",error="busy",**args)
        self.fault("")
        auth=b"Bearer "+issued["token"].encode()
        self.assertEqual(self.call("/setup/auth",auth=auth)["auth"],2)
        for invalid in (None,AUTH,auth+b"x",auth[:-1],b"Bearer "+b"z"*32):
            self.call("/setup/auth",auth=invalid,error="unauthorized")
        for path,body in (("list",None),("scan",b""),("submit",b"test")):
            self.call("/setup/"+path,body,auth=AUTH,error="unauthorized")
        self.call("/setup/cancel",b"",auth=auth,ctype=cmd)
        self.call("/setup/auth",auth=auth,error="unauthorized")
        self.assertEqual(self.stat("recv"),0)

    def test_portal_granted(self):
        self.lib.probe_setup(1)
        cmd=b"application/json"
        issued=self.call("/setup/claim",b"",auth=None,ctype=cmd)
        auth=b"Bearer "+issued["token"].encode()
        self.lib.probe_setup(2)
        self.assertEqual(self.call("/setup/auth",auth=auth)["auth"],2)
        self.assertTrue(json.loads(self.call("/setup/list",auth=auth,binary=True))["bound"])
        self.call("/setup/scan",b"",ctype=cmd,auth=auth)
        self.assertEqual(self.stat("scans"),1)
        submit="/setup/submit"
        data=urlencode(dict(ssid="实验室 + &",password="example+only")).encode()
        args=dict(auth=auth,ctype=FORM+b";charset=UTF-8")
        self.call(submit,data,auth=auth,ctype=BINARY,error="invalid_request")
        self.call(submit,data,auth=AUTH,ctype=FORM,error="unauthorized")
        self.call(submit,data,declared=1537,error="invalid_request",**args)
        self.assertEqual(self.stat("recv"),0)
        self.call(submit,data+b"\x00",error="invalid_request",**args)
        self.call(submit,data,declared=len(data)+1,error="invalid_request",**args)
        for case in ("timeout","lost_on_recv","sta_on_recv"):
            self.fault(case)
            self.call(submit,data,error="invalid_request",**args)
        self.assertEqual(self.stat("submits"),0)
        self.fault("invalid_wifi")
        self.call(submit,data,error="invalid_wifi",**args)
        self.fault("")
        self.assertTrue(self.call(submit,data,**args)["trial"])
        self.assertEqual(self.stat("submits"),2)
        self.assertNotIn(b"example",self.buf("response"))

    def grant_display(self,level=2):
        self.lib.probe_setup(1)
        issued=self.call("/setup/claim",b"",ctype=JSON,auth=None)
        self.lib.probe_setup(level)
        return b"Bearer "+issued["token"].encode()

    def test_display_requires_current_browser_grant_and_live_setup_ap(self):
        paths=(("font",None),("play",None),("preview",bytes(4)),("save",bytes(4)),
               ("restore",b""),("exit",b""))
        for path,body in paths:
            # Maintenance credentials do not grant phone controls.
            self.call("/setup/"+path,body,error="unknown_route")
        auth=self.grant_display(1)
        for path,body in paths:
            for token in (None,AUTH,auth):
                self.call("/setup/"+path,body,auth=token,error="unauthorized")
        self.lib.probe_setup(2)
        for path,body in paths:
            for kw in (dict(host=b"unrelated.local"),dict(origin=b"http://outside.example")):
                self.call("/setup/"+path,body,auth=auth,error="local_only",**kw)
            self.call("/setup/"+path+"?test",body,auth=auth,error="unknown_route")
            self.call("/setup/"+path,None if body is not None else b"",auth=auth,error="unknown_route")
        self.call("/setup/cancel",b"",ctype=JSON,auth=auth)
        for path,body in paths:
            self.call("/setup/"+path,body,auth=auth,error="unauthorized")
        self.assertEqual(sum(self.stat(k) for k in ("recv","plays","touches","nearby")),0)

    def test_phone_clock_requires_live_ap_and_valid_seconds(self):
        auth=self.grant_display()
        uri="/setup/time"
        args=dict(ctype=JSON,auth=auth)
        body=b"1798032000"
        self.call(uri,body,auth=AUTH,ctype=JSON,error="unauthorized")
        self.call(uri,body,auth=auth,ctype=BINARY,error="invalid_request")
        self.call(uri,body,error="local_only",origin=b"http://outside.example",**args)
        self.call(uri,body,error="local_only",host=b"outside.example",**args)
        self.call(uri,body+b"0",error="invalid_request",**args)
        self.call(uri,body[:-1],error="invalid_request",**args)
        for bad in (b"12345.6789",b"1735689599",b"4102444800",b"9999999999"):
            self.call(uri,bad,error="invalid_time",**args)
        self.assertEqual(self.stat("clock_sets"),0)
        self.assertTrue(self.call(uri,body,**args)["ok"])
        self.assertTrue(self.call(uri,b"4102444799",**args)["ok"])
        self.fault("clock_fail")
        self.call(uri,body,error="time_failed",**args)
        self.fault("lost_on_recv")
        self.call(uri,body,error="invalid_request",**args)
        self.assertEqual(self.stat("clock_sets"),2)

    def test_display_get_assets_and_settings_do_not_extend_session(self):
        auth=self.grant_display()
        self.assertEqual(self.call("/setup/font",auth=auth,binary=True),FONT)
        self.assertEqual(self.stat("binary"),1)
        self.assertEqual(self.call("/setup/play",auth=auth),dict(ok=True,bright=8,speed=30,
                         right=False,force=False,preview=False,source="saved"))
        self.assertEqual(self.stat("binary"),0)
        for fault,reason in (("play_busy","busy"),("play_overflow","busy"),("revoke_on_play","unauthorized")):
            self.fault(fault)
            self.call("/setup/play",auth=auth,error=reason)
        self.assertEqual((self.stat("plays"),self.stat("touches")),(4,0))

    def test_display_exact_packets_and_controls(self):
        auth=self.grant_display()
        cases=(bytes((8,30,0,0)),bytes((1,120,1,1))+b"A",bytes((5,75,0,1))+"欢迎".encode(),
               bytes((2,45,1,0))+("欢"*341+"a").encode())
        for path in ("preview","save"):
            for packet in cases:
                result=self.call("/setup/"+path,packet,auth=auth)
                self.assertEqual(result,{"ok":True,"replaced":0})
                self.assertEqual(self.buf("cmd"),path.encode())
                self.assertEqual(self.stat("near_len"),len(packet))
                self.assertEqual(self.buf("bitmap",len(packet)),packet)
        self.assertGreater(self.stat("recv"),8)
        self.fault("replacements")
        self.assertEqual(self.call("/setup/preview",cases[2],auth=auth)["replaced"],2)
        self.fault("")
        for path in ("restore","exit"):
            self.call("/setup/"+path,b"",auth=auth,ctype=JSON)
            self.assertEqual((self.buf("cmd"),self.stat("near_len")),(path.encode(),0))
        self.assertEqual((self.stat("touches"),self.stat("nearby")),(11,11))
        self.assertEqual(sum(self.stat(k) for k in ("commands","bitmap","config","submits")),0)

    def test_display_rejects_bad_envelope_and_interrupted_reads(self):
        auth=self.grant_display()
        packet=bytes((8,30,0,0))+b"hello"
        for path in ("/setup/restore","/setup/exit"):
            self.call(path,b"{}",auth=auth,ctype=JSON,error="invalid_request")
            self.call(path,b"",auth=auth,error="invalid_request")
        for path in ("/setup/preview","/setup/save"):
            for size in (0,1,3,1029,8192):
                self.call(path,packet,auth=auth,declared=size,error="invalid_request")
            for kind in (None,TEXT,FORM,JSON,BINARY+b"-x"):
                self.call(path,packet,auth=auth,ctype=kind,error="invalid_request")
        self.assertEqual(self.stat("recv"),0)
        self.call("/setup/save",packet,declared=len(packet)+1,auth=auth,error="invalid_request")
        for fault in ("timeout","lost_on_recv","sta_on_recv","read_fail"):
            self.fault(fault)
            self.call("/setup/save",packet,auth=auth,error="invalid_request")
        self.fault("revoke_on_recv")
        self.call("/setup/save",packet,auth=auth,error="unauthorized")
        self.assertEqual((self.stat("touches"),self.stat("nearby")),(0,0))

    def test_display_propagates_control_failures_without_payload(self):
        auth=self.grant_display()
        for reason in ("busy","save_failed","invalid_text","invalid_settings","power_denied","unauthorized"):
            self.fault(reason)
            result=self.call("/setup/save",bytes((8,30,0,1))+b"sample",auth=auth,error=reason)
            self.assertEqual(result,dict(ok=False,err=reason))
        self.assertEqual(self.stat("nearby"),6)

    def test_ap_only_public_assets_and_host_checks(self):
        home=0xc0a80401
        for ip in (home+1,home+253):  # .2 and .254
            self.assertEqual(self.lib.probe_open(home,ip),0)
        for a,b in ((home-1,home+2),(home,home-1),(home,home),(home,home+254),(home,home+255)):
            self.assertEqual(self.lib.probe_open(a,b),-1)
        for f in ("sta","not_paired","no_power"):
            self.fault(f)
            self.assertEqual(self.lib.probe_open(home,home+2),-1)
            self.call("/",auth=None,error="local_only")
        self.fault("")
        self.assertEqual(self.call("/",auth=None,origin=None,binary=True),HTML)
        self.assertTrue(self.stat("csp"))
        self.assertEqual(self.call("/matrix16.bin",host=HOST+b":80",auth=None,binary=True),FONT)
        for kwargs in (dict(host=None),dict(host=b"elsewhere"),dict(origin=b"http://example.invalid"),
                       dict(origin=b"null"),dict(host=HOST+b".example.invalid")):
            self.call("/api/status",error="local_only",**kwargs)
        self.call("/api/status",b"x",get=True,error="unexpected_body")
        self.call("/api/unknown",error="unknown_route")
        self.assertEqual(self.stat("commands"),0)

    def test_auth_and_command_whitelist(self):
        for auth in (None,b"x",b"Bearer "+b"F"*32,b"x"*39,AUTH+b"0"):
            for uri,body in (("/api/fb",None),("/api/cmd",b"pause"),("/api/config",b"x"),
                             ("/api/frame",bytes(96)),("/api/scroll?w=1",bytes(16)),("/api/ota",self.payload)):
                self.call(uri,body,auth=auth,error="unauthorized")
        self.assertFalse(any(self.stat(k) for k in ("commands","config","begin","bitmap","recv")))
        for cmd in ("status","power","fb"):
            self.call("/api/"+cmd)
            self.assertEqual(self.buf("cmd"),cmd.encode())
        for line in (b"pause",b"resume",b"wifi sta",b"mode cloud",b"bright 4",b"scroll 120 right force",
                     "text 欢迎".encode()):
            self.call("/api/cmd",line,ctype=TEXT)
            self.assertEqual(self.buf("cmd"),line)
        before=self.stat("commands")
        for line in (b"ledpwr on",b"ledpwr off",b"reboot",b"ota arm "+b"0"*64,b"pair",
                     b"text a\x00b",b"pause\n",b"text "+b"x"*235,b"test all",b"wifi ap"):
            self.call("/api/cmd",line,ctype=TEXT,error="command_denied")
        self.call("/api/cmd",b"pause",error="command_denied")
        self.assertEqual(self.stat("commands"),before)
        self.fault("cmd_busy")
        self.call("/api/cmd",b"pause",ctype=TEXT,error="busy")

    def test_form_whole_binding_and_revocation(self):
        valid=dict(ssid="点阵 +3",password="mock !&%+",host="demo.bemfa.com",
                   topic="screenA",appid="testApp",secret="fake+&=/")
        body=urlencode(valid).encode()
        self.assertTrue(self.arm())
        for form in (b"ssid=a&password=",b"ssid=a&password=12345678&uid=foo",
                     b"ssid=abc%00&password=A",b"ssid=%zz&password=b",b"ssid=%0A&password=p",
                     body+b"&ssid=second",body+b"&ap_password=foo",body+b"&",body+b"\0",
                     b"ssid="+b"x"*33+b"&password=mock",b"ssid=mock&password=mock&topic=only",
                     b"ssid=mock&password=mock&host=demo.bemfa.com"):
            self.call("/api/config",form,ctype=FORM,error="invalid_config_or_busy")
        self.call("/api/config",body,error="invalid_config_or_busy")
        self.assertEqual(self.stat("config"),0)
        self.assertTrue(self.stat("armed"))
        self.fault("reject_config")
        self.call("/api/config",body,ctype=FORM,error="invalid_config_or_busy")
        self.fault("")
        self.assertTrue(self.call("/api/config",body,ctype=FORM)["data"]["trial"])
        for k,v in valid.items():
            self.assertEqual(self.buf("pass" if k=="password" else k),v.encode())
        self.assertFalse(self.stat("armed"))
        self.call("/api/config",b"ssid=abc&password=testonly&host=&topic=&appid=&secret=",ctype=FORM)
        self.assertEqual(self.buf("secret"),b"")
        self.assertEqual(self.buf("topic"),b"")

    def test_frame_and_scroll_boundaries(self):
        payload=bytes(range(96))
        self.call("/api/frame",payload)
        self.assertEqual(self.buf("bitmap",96),payload)
        self.assertEqual((self.stat("width"),self.stat("speed")),(48,60))
        for w,s in ((1,30),(9,120),(49,59),(4096,60)):
            raw=bytes((k+53)%256 for k in range(16*((w+7)//8)))
            result=self.call(f"/api/scroll?w={w}&speed={s}&dir=right&force=1",raw)
            self.assertEqual(result["data"]["w"],w)
            self.assertEqual((self.stat("speed"),self.stat("right"),self.stat("force")),(s,1,1))
            self.assertEqual(self.buf("bitmap",len(raw)),raw)
        before=self.stat("bitmap")
        for q in ("w=0&speed=60&dir=left","w=4097&speed=60&dir=right","w=48&speed=29&dir=left",
                  "w=48&speed=121&dir=left","w=48&speed=60&dir=up","w=48&speed=60&dir=right&w=48",
                  "w=48&speed=60&dir=left&force=2","w=49&speed=60&dir=left","w=48&dir=left"):
            self.call("/api/scroll?"+q,payload,error="invalid_scroll")
        self.call("/api/frame",payload,ctype=TEXT,error="invalid_type")
        self.call("/api/frame",payload[:-1],error="invalid_frame")
        self.call("/api/frame",payload,declared=8193,error="invalid_length_or_timeout")
        self.call("/api/frame",payload[:-1],declared=96,error="invalid_length_or_timeout")
        self.assertEqual(self.stat("bitmap"),before)
        self.fault("bitmap_busy")
        self.call("/api/frame",payload,error="busy")

    def test_usb_grant_expiration_and_unavailable_power(self):
        self.ota("usb_grant_required")
        for value in (b"",b"9"*63,b"x"*64,b"0"*65):
            self.assertFalse(self.lib.probe_arm(value))
        for fault in ("rail_active","selftest","not_paired","no_power","sta"):
            self.fault(fault)
            self.assertFalse(self.arm())
        self.fault("")
        self.assertTrue(self.arm())
        self.lib.probe_cancel()
        self.ota("usb_grant_required")
        self.assertTrue(self.arm())
        self.lib.probe_time(179999999)
        self.assertTrue(self.stat("armed"))
        self.lib.probe_time(1)
        self.ota("usb_grant_required")
        self.assertFalse(self.stat("armed"))
        self.assertTrue(self.arm())
        self.ota("ota_unavailable",ctype=TEXT)
        self.ota("ota_unavailable",data=bytes(287))
        self.ota("ota_unavailable",declared=3145729)
        for fault in ("rail_active","selftest","no_slot"):
            self.fault(fault)
            self.ota("ota_unavailable")
        self.assertEqual((self.stat("begin"),self.stat("recv"),self.stat("selected")),(0,0,0))

    def test_wrong_app_chip_old_or_equal_version(self):
        for raw in (image(CURRENT),image(b"0.0.0"),image(b"v1.2.3"),image(b"9.1"),
                    image(b"65536.0.0"),image(name=b"other"),image(chip=1),bytes(512),
                    self.payload[:32]+bytes(4)+self.payload[36:]):
            self.assertTrue(self.arm(raw))
            self.ota("wrong_project_chip_or_version",raw)
            self.assertFalse(self.stat("armed"))
        self.assertEqual((self.stat("begin"),self.stat("selected")),(0,0))

    def test_wrong_sha_is_one_shot(self):
        self.assertTrue(self.arm())
        tampered=self.payload[:-1]+bytes([self.payload[-1]^1])
        self.ota("digest_mismatch",tampered)
        self.assertEqual((self.stat("writes"),self.stat("hash_calls"),self.stat("abort")),(3,1,1))
        self.assertEqual(self.buf("written",len(tampered)),tampered)
        self.assertEqual((self.stat("finish"),self.stat("commit"),self.stat("selected")),(0,0,0))
        self.ota("usb_grant_required")
        self.assertFalse(self.stat("due"))

    def test_interruptions_do_not_select_inactive_slot(self):
        for fault,why,aborted in (
            ("timeout","ota_interrupted",0),("sta_on_recv","ota_interrupted",0),
            ("read_fail","ota_interrupted",0),("lost_on_recv","ota_interrupted",0),
            ("begin_fail","ota_begin",0),("write_fail","ota_write",1),
            ("hash_fail","ota_digest",0),("hash_write_fail","ota_write",1),
            ("hash_end_fail","digest_mismatch",1),("drop_on_hash","ota_write",1),
            ("drop_on_write","ota_interrupted",1),("cancel_on_write","ota_interrupted",1),
            ("drop_on_end","ota_commit",0),("cancel_on_end","ota_commit",0),
            ("bad_image","invalid_image",0),("commit_fail","ota_commit",0)):
            with self.subTest(fault=fault):
                self.setUp()
                self.assertTrue(self.arm())
                self.fault(fault)
                self.ota(why)
                self.assertEqual(self.stat("abort"),aborted)
                self.assertEqual(self.stat("commit"),int(fault=="commit_fail"))
                self.assertEqual((self.stat("selected"),self.stat("busy"),self.stat("armed")),(0,0,0))
                self.lib.probe_time(3000000)
                self.assertFalse(self.stat("due"))
        self.setUp()
        self.assertTrue(self.arm())
        self.ota("ota_interrupted",self.payload[:-1],declared=len(self.payload))
        self.assertEqual((self.stat("writes"),self.stat("abort"),self.stat("selected")),(2,1,0))

    def test_success_selects_once_and_defers_reboot(self):
        self.assertTrue(self.arm())
        self.fault("rearm")
        result=self.ota()
        self.assertTrue(result["data"]["reboot"])
        self.assertFalse(self.stat("rearm"))
        self.assertEqual((self.stat("begin"),self.stat("writes"),self.stat("finish")),(1,3,1))
        self.assertEqual(self.buf("written",len(self.payload)),self.payload)
        self.assertEqual(self.stat("bytes"),len(self.payload))
        self.assertTrue(self.stat("busy"))
        self.assertFalse(self.arm())
        self.ota("usb_grant_required")
        self.call("/api/cmd",b"pause",ctype=TEXT,error="updating")
        self.lib.probe_time(1199999)
        self.assertFalse(self.stat("due"))
        self.lib.probe_time(1)
        self.assertTrue(self.stat("due"))
        self.assertEqual((self.stat("commit"),self.stat("selected"),self.stat("abort")),(1,1,0))


if __name__=="__main__":
    unittest.main()
