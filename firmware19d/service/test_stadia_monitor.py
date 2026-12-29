"""Read-only monitor checks. No access to physical serial or Bluetooth."""
import importlib.util
import json
from pathlib import Path
import threading
import unittest

spec = importlib.util.spec_from_file_location("monitor", Path(__file__).with_name("stadia_monitor.py"))
watch = importlib.util.module_from_spec(spec)
spec.loader.exec_module(watch)

class FakePort:
    def __init__(self, data):
        self.data=data
        self.writes=[]
    def write(self,p):
        self.writes.append(p)
        return len(p)
    def read_until(self,*args):
        return b'@'+json.dumps(dict(ok=True,cmd=self.writes[-1].decode().strip(),data=self.data)).encode()+b'\n'

class TestMonitor(unittest.TestCase):
    def test_status_and_pad_only(self):
        stop=threading.Event()
        port=FakePort(dict(fw='0.6.1',build='D1-19D-B01',wifi={},cloud={},display=dict(business='snake'),
                      boot_checks=True,internal_free=80000,internal_min=71111,internal_largest=70000,
                      ledpwr=True,private='NOT_FOR_OUTPUT'))
        s=watch.health(port,stop)
        self.assertIn('snake',s)
        self.assertNotIn('NOT_FOR_OUTPUT',s)
        watch.read(port,stop,'pad')
        for cmd in ('pad forget','reboot','pad\nstop','ledpwr off'):
            with self.assertRaises(ValueError):watch.read(port,stop,cmd)
        self.assertEqual(port.writes,[b'status\n',b'pad\n'])
    def test_supported_firmware(self):
        for fw in ('0.6.1','0.6.2','0.7.0','0.8.0','0.9.0','0.9.1','0.9.2'):
            with self.subTest(fw=fw):
                port=FakePort(dict(fw=fw,build='D1-19D-B01',wifi={},cloud={},display=dict(business='text'),
                              boot_checks=True,internal_free=80000,internal_min=71111,internal_largest=70000,
                              ledpwr=True))
                self.assertIn('业务 text',watch.health(port,threading.Event()))
                self.assertEqual(port.writes,[b'status\n'])
    def test_old_board_fault_and_stale_data(self):
        for update in [dict(build='D1-18-B01'),dict(fw='0.5.2'),dict(fault_count=1),dict(boot_checks=False)]:
            d=dict(fw='0.6.1',build='D1-19D-B01',wifi={},cloud={},boot_checks=True)
            d.update(update)
            with self.assertRaises(watch.usb.Problem):watch.health(FakePort(d),threading.Event())
    def test_key_and_save_status(self):
        p=dict(state='connected',buttons=17,enabled=True,connected=True,bonded=True,
               dark=False,disconnects=1,rejected=0,error=0)
        g=dict(state='play',length=14,best=15,saved_best=14,save_failed=True,deferred=True)
        s=watch.line(dict(pad=p,game=g))
        for text in ['↑+A','长度 14','最佳 15','存储失败','消息待写']:
            self.assertIn(text,s)
        self.assertNotIn('得分',s)
        p.update(buttons=32)
        self.assertIn('Menu',watch.line(dict(pad=p,game=g)))
        p.update(pnp_len=7, vid=0x045e, pid=0x0b13, report_id=1, report_len=16)
        s=watch.line(dict(pad=p,game=g))
        self.assertIn('045E:0B13',s)
        self.assertIn('1/16 B',s)
    def test_game_center_status(self):
        p=dict(state='connected',buttons=0,enabled=True,connected=True,bonded=True,
               dark=False,disconnects=0,rejected=0,error=0)
        for name,state,length,score in [('race','play',0,1000),('snake','pause',17,17),
                                        ('brick','won',0,60),('pong','ready',0,0)]:
            with self.subTest(game=name):
                g=dict(name=name,state=state,length=length,score=score,best=score,saved_best=score,
                       save_failed=False,deferred=False)
                s=watch.line(dict(pad=p,game=g))
                for text in [f'游戏 {name}',state,f'长度 {length}',f'得分 {score}',f'已存 {score}']:
                    self.assertIn(text,s)
                if state=='ready':
                    self.assertIn('左右选游戏，上下调难度',s)
