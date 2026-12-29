"""Exercise real firmware parsing/rendering with simulated USB, clock and sensors."""
from pathlib import Path
import base64, json, os, tempfile, subprocess, shutil, unittest
from tools import patterns

HERE=Path(__file__).resolve().parent
SRC=HERE.parent/'main'
PANEL_START=(':panel bound',':tick 1300',':tick 3305',':tick 35',':panel ap')
PANEL_GRANT=(*PANEL_START,':panel grant',':tick 35')
PANEL_RESUME=(':tick 300',':tick 1300',':tick 2200',':tick 50')

def phone(action,text='',*,bright=3,speed=66,right=False,force=False):
    cmd=':panel phone '+action
    if action not in ('preview','save'):
        return cmd
    raw=text.encode() if isinstance(text,str) else text
    return cmd+' '+(bytes((bright,speed,right,force))+raw).hex()

def build(d):
    for n in 'esp_err sdkconfig esp_heap_caps esp_log esp_system esp_ota_ops esp_timer mbedtls/base64 driver/usb_serial_jtag driver/usb_serial_jtag_vfs freertos/FreeRTOS freertos/task freertos/semphr'.split():
        p=d/(n+'.h')
        p.parent.mkdir(exist_ok=True)
        p.touch()
    shutil.copyfile(HERE/'console_hal.c',d/'host.c')
    for game in ('snake','game','ball','race'):
        shutil.copyfile(SRC/f'd1_{game}.c',d/f'{game}.c')
    validator=(SRC/'d1_network.c').read_text(encoding='utf8').split('typedef struct {',1)[0]
    assert 'bool d1_network_config_valid(' in validator
    (d/'network_validator.inc').write_text(validator,encoding='utf8')
    shutil.copyfile(HERE.parent/'font/matrix16.bin',d/'matrix16.bin')
    if os.name=='nt':
        env=dict(os.environ,D1_SRC=str(SRC))
        setup=''
        if not shutil.which('cl'):
            vswhere=Path(os.environ['ProgramFiles(x86)'])/'Microsoft Visual Studio/Installer/vswhere.exe'
            root=subprocess.check_output([str(vswhere),'-latest','-products','*','-requires',
                'Microsoft.VisualStudio.Component.VC.Tools.x86.x64','-property','installationPath','-utf8']).decode('utf-8-sig').strip()
            env['D1_VC']=str(Path(root)/'VC/Auxiliary/Build/vcvars64.bat')
            setup='call "%D1_VC%" >nul || exit /b 1\n'
        (d/'build.cmd').write_text('@echo off\n'+setup+
            'cl /nologo /utf-8 /std:c11 /O2 /W3 /WX /I. /I"%D1_SRC%" host.c snake.c game.c ball.c race.c /Fe:host.exe\n',encoding='ascii')
        subprocess.run(['cmd.exe','/d','/c','build.cmd'],env=env,cwd=d,check=True)
    else:
        subprocess.run(['cc','-std=gnu11','-O2','-I.', '-I',str(SRC),'host.c','snake.c','game.c','ball.c','race.c','-o','host.exe'],cwd=d,check=True)

class ConsoleTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        td=tempfile.TemporaryDirectory()
        cls.addClassCleanup(td.cleanup)
        cls.d=Path(td.name)
        build(cls.d)

    def exchange(self,*commands):
        buf=b''.join((x if isinstance(x,bytes) else x.encode())+b'\n' for x in commands)
        raw=subprocess.check_output([str(self.d/'host.exe')],input=buf,cwd=self.d,timeout=10)
        lines=[x for x in raw.splitlines() if x]
        self.assertEqual(len(lines),2+len(commands))
        self.assertEqual([x[:1] for x in lines],[b'@',b'!']+[b'@']*len(commands))
        boot,evt,*replies=[json.loads(line[1:]) for line in lines]
        self.assertEqual(boot['cmd'],'boot')
        self.assertEqual((boot['data']['build'],boot['data']['fw']),('D1-19D-B01','0.9.1'))
        self.assertNotIn('topic',boot['data']['cloud'])
        self.assertFalse(boot['data']['first_light_locked'])
        self.assertFalse(boot['data']['ledpwr'])
        for key in ('internal_free','internal_min','internal_largest'):
            self.assertIn(key,boot['data'])
        self.assertEqual(evt['data']['reason'],'arm_fell')
        return replies

    def test_diagnostic_and_gate(self):
        r=self.exchange('help','status','power','fps','ota','ledpwr on','bright 1','bright 9 force','ledpwr off','bright 0','log warn','la on','refresh 100')
        self.assertEqual([x['ok'] for x in r],[True]*5+[False]*3+[True]*5)
        self.assertEqual(r[5]['err'],'usb_default')
        self.assertIsNone(r[2]['data']['i_led_ma'])
        self.assertIsNone(r[3]['data']['refresh_hz_meas'])
        self.assertEqual(r[11]['data']['spi_hz'],2000000)

    def test_text_and_reject(self):
        replies=self.exchange('fb','text 欢迎','fb','text 欢迎欢迎','scroll 120 right force','pause','resume',
            'text 欢迎','scroll 60 left','text \ud800'.encode('utf-8','surrogatepass'),b'text bad\x00part',
            b'text '+b'x'*1025,b'x'*255+b'ledpwr on',b'"bad',b'test col 48','fb','status\r')
        self.assertEqual(replies[0]['data']['on_count'],117)
        self.assertEqual(replies[0]['data']['hex'],replies[2]['data']['hex'])
        self.assertEqual(replies[3]['data']['mode'],'scroll')
        self.assertTrue(replies[4]['data']['force'])
        self.assertTrue(replies[5]['data']['paused'])
        self.assertFalse(replies[6]['data']['paused'])
        self.assertFalse(any(x['ok'] for x in replies[9:15]))
        self.assertEqual(replies[0]['data']['hex'],replies[-2]['data']['hex'])
        self.assertTrue(replies[-1]['ok'])

    def test_live_patterns_against_station(self):
        names=patterns.STATIC_PATTERNS[:-3]+[f'row {y}' for y in range(16)]+[f'col {x}' for x in range(48)]
        names+=[f'pixel {x} {y}' for y in range(16) for x in range(48)]
        r=self.exchange(*(cmd for p in names for cmd in ('test '+p,'fb')))
        for i,p in enumerate(names):
            self.assertTrue(r[2*i]['ok'],p)
            self.assertEqual(r[2*i+1]['data']['ascii'],patterns.pattern(p),p)

    def flow(self,*commands,restore=None):
        prefix=[restore] if restore is not None else []
        buf=b''.join((x if isinstance(x,bytes) else x.encode())+b'\n' for x in [*prefix,*commands])
        raw=subprocess.check_output([str(self.d/'host.exe'),'--restore' if prefix else '--flow'],
                                    cwd=self.d,input=buf,timeout=20)
        lines=[x for x in raw.splitlines() if x]
        self.assertEqual(len(lines),len(commands)+1)
        self.assertTrue(all(x.startswith(b'@') for x in lines))
        boot,*replies=[json.loads(line[1:]) for line in lines]
        self.assertEqual(boot['cmd'],'boot')
        self.assertEqual((boot['data']['build'],boot['data']['fw']),('D1-19D-B01','0.9.1'))
        self.assertEqual(boot['data']['source'],'saved' if prefix else 'autoplay')
        self.assertTrue(boot['data']['greeting_pending'])
        self.assertFalse(boot['data']['ledpwr'])
        return replies

    def test_mailbox_key_is_private_and_text_only(self):
        hold=(':panel hold 40',':panel release')
        p=self.flow(*PANEL_START[:4],*hold,':panel enable_mailbox',*hold,'fb',
                    ':panel key',':tick 50',':panel key',*hold,':panel key',*hold,
                    ':panel key',*hold,':panel expire',':tick 50',':stats')[4:]
        self.assertEqual([r['data']['wifi']['ui'] for r in p[:5]],['hold','idle','idle','hold','mailbox'])
        self.assertEqual(p[5]['data']['hex'],'00'*96)
        self.assertEqual(p[6]['data']['display']['business'],'text')
        self.assertEqual(p[7]['data']['display']['bright'],15)
        self.assertEqual(p[10]['data']['wifi']['ui'],'clock')
        self.assertEqual(p[13]['data']['display']['business'],p[11]['data']['display']['business'])
        self.assertEqual(p[16]['data']['wifi']['ui'],'mailbox')
        self.assertEqual(p[17]['data']['wifi']['ui'],'idle')
        self.assertEqual(p[-1]['data']['writes'],0)

    def test_mailbox_receipt_tracks_saved_text_and_scan_commit(self):
        p=self.flow(*PANEL_START[:4],':panel enable_mailbox',':mail A🙂',':receipt',
                    ':tick 25',':receipt',':tick 350',':receipt',':stats',
                    ':panel hold 40',':panel release',':receipt',':panel key',':tick 50',':receipt',
                    ':panel key',':receipt',':msg NEW',':receipt')
        results=[(r['data']['shown'],r['data']['saved']) for r in p if r['cmd']=='receipt']
        self.assertEqual(results,[(False,False),(False,True),(True,True),(False,True),
                                  (True,True),(False,True),(False,False)])
        self.assertEqual(p[11]['data']['stored_bytes'],2) # rendered and saved as A?
        q=self.flow(*PANEL_START[:4],':panel fail_save',':mail B',':tick 25',':tick 350',':receipt')
        self.assertEqual(q[-1]['data'],dict(shown=True,saved=False))

    def test_mailbox_storage_retries_twice_with_delay_then_stops(self):
        start=(*PANEL_START[:4],':panel fail_save',':mail AB',':tick 25',':tick 350')
        # A 350 ms resume tick includes a further 70 ms to prime the scanner.
        before_retry=f':tick {3000-350-70-1}'
        for recover in (True,False):
            with self.subTest(recover=recover):
                p=self.flow(*start,':receipt',before_retry,':tick 1',':tick 350',':receipt',
                            ':panel recover' if recover else 'status',before_retry,':tick 1',':tick 350',
                            ':receipt',':panel recover',':tick 30000',':stats',':receipt',
                            restore='X')[len(start):]
                for index in (0,4):
                    self.assertEqual(p[index]['data'],dict(shown=True,saved=False))
                for index in (1,6):
                    self.assertEqual(p[index]['data']['store'],'pending')
                    self.assertTrue(p[index]['data']['ledpwr'])
                    self.assertFalse(p[index+1]['data']['ledpwr'])
                self.assertEqual(p[11]['data']['store'],'saved' if recover else 'write_failed')
                for index in (9,13):
                    self.assertEqual(p[index]['data'],dict(shown=True,saved=recover))
                self.assertEqual((p[12]['data']['writes'],p[12]['data']['stored_bytes']),
                                 (1,2) if recover else (0,1))

    def test_mailbox_retry_latest_wins_and_legacy_writes_stay_single_attempt(self):
        start=(*PANEL_START[:4],':panel fail_save',':mail OLD',':tick 25',':tick 350')
        for replacement in (':mail AB',':msg AB'):
            with self.subTest(replacement=replacement):
                p=self.flow(*start,replacement,':tick 25',':tick 350',':tick 3000',':tick 350',':panel recover',
                            ':tick 3000',':tick 350',':tick 6000',':stats',':receipt')[len(start):]
                self.assertTrue(p[0]['ok'])
                mailbox=replacement.startswith(':mail')
                self.assertEqual((p[-2]['data']['writes'],p[-2]['data']['stored_bytes']),
                                 (1,2) if mailbox else (0,0))
                self.assertEqual(p[-1]['data'],dict(shown=mailbox,saved=mailbox))
        p=self.flow(*start,':panel ap',':panel grant',':panel recover',':tick 3000',
                    phone('save','A'),*PANEL_RESUME,':tick 6000',':stats',':receipt')[len(start):]
        self.assertTrue(p[4]['ok'])
        self.assertEqual((p[-2]['data']['writes'],p[-2]['data']['stored_bytes']),(1,1))
        self.assertTrue(p[-2]['data']['phone'])
        self.assertEqual(p[-1]['data'],dict(shown=False,saved=False))

    def test_mailbox_retry_respects_stop_game_and_power_gates(self):
        start=(*PANEL_START[:4],':panel fail_save',':mail AB',':tick 25',':tick 350',':panel recover')
        for stop in ('ledpwr off',':ota 1',':fault',':panel suspend'):
            with self.subTest(stop=stop):
                p=self.flow(*start,stop,':tick 3100',':tick 3000',':stats',':receipt')
                self.assertEqual(p[-2]['data']['writes'],0)
                self.assertFalse(p[-1]['data']['saved'])
        p=self.flow(*start,':panel key',':panel key',':tick 3100',':stats',
                    ':panel key',':tick 250',':tick 350',':stats',':receipt')
        self.assertEqual(p[-6]['data']['writes'],0)
        self.assertEqual(p[-2]['data']['writes'],1)
        self.assertTrue(p[-1]['data']['saved'])

    def test_radio_and_saved_binding_only_on_explicit_wired_status(self):
        rows=self.flow('status',':panel bound','status',':http status',':panel ap','status',':http status')
        self.assertTrue(all(r['ok'] for r in rows))
        self.assertEqual(rows[0]['data']['cloud']['topic'],'')
        for i in (2,5):
            cloud=rows[i]['data']['cloud']
            self.assertEqual((cloud['topic'],cloud['host'],cloud['last_error']),
                             ('LED002','mqtt.bemfa.com','not_authorized'))
        for i in (1,3,4,6):
            for key in ('topic','host','last_error'):
                self.assertNotIn(key,rows[i]['data']['cloud'])
        expected=dict(dbm=-83,awake=True,ip=2301,start=3164,first=177,calls=5,
                      total=531,longest=290,auth=3779,ack=3812,sub=3848)
        self.assertEqual(rows[2]['data']['radio'],expected)
        self.assertIs(rows[2]['data']['radio']['awake'],True)
        for i in (0,5):
            radio=rows[i]['data']['radio']
            self.assertEqual(set(radio),set(expected))
            self.assertFalse(any(radio.values()))
        for i in (3,6):
            self.assertIn('wifi',rows[i]['data'])
            self.assertNotIn('radio',rows[i]['data'])
        for r in rows:
            self.assertIsNone(r['data']['wifi']['ssid'])

    def test_ui_intro_clock_and_safe_restore(self):
        p=self.flow(':panel blank',':tick 1300',':tick 1101',':tick 1100',':tick 1100',':tick 35',
                    ':panel key',':panel time 1735689600','fb',':panel key',':panel key',':tick 50')
        self.assertEqual([x['data']['wifi']['ui'] for x in p[:8]],['idle','boot','boot','boot','idle','idle','clock','clock'])
        self.assertEqual([x['data']['display']['boot_step'] for x in p[:7]],[0,1,2,3,0,0,0])
        self.assertEqual([x['data']['display']['bright'] for x in p[:8]],[0,4,4,4,4,15,8,8])
        self.assertFalse(p[6]['data']['display']['clock_valid'])
        self.assertTrue(p[7]['data']['display']['clock_valid'])
        self.assertGreater(p[8]['data']['on_count'],100)
        self.assertEqual(p[-1]['data']['display']['bright'],15)

    def test_hold_cancel_and_clock_survives_ap_and_cloud(self):
        p=self.flow(*PANEL_START[:4],':panel key',':panel hold 11',':panel hold 12',':panel hold 99',':panel hold 0',
                    ':panel ap',':panel grant',':panel exit',':msg 欢迎',':tick 25',':tick 350',':tick 2200',
                    ':panel key',':panel key',':tick 50','fb',restore='A')[4:]
        self.assertEqual([x['data']['wifi']['ui'] for x in p[:8]],['clock','clock','hold','hold','clock','ap','ap','clock'])
        self.assertTrue(p[8]['ok'])
        self.assertEqual(p[11]['data']['wifi']['ui'],'clock')
        self.assertEqual(p[11]['data']['display']['business'],'clock')
        self.assertEqual(p[-2]['data']['display']['business'],'text')
        self.assertEqual(p[-1]['data']['on_count'],117)

    def test_stadia_game_center_and_return_to_latest_cloud_text(self):
        start=(*PANEL_START[:4],':panel key',':panel key',':panel pad 0')
        def tap(key):
            return (f':panel pad {key}',':panel pad 0')
        cmds=[*start,':msg ABC',':msg 你好']
        for _ in range(3):
            cmds.extend((*tap(2),*tap(16),':tick 50',':panel lost',':panel pad 16',
                         ':panel pad 0',*tap(16),*tap(32),*tap(32),':stats'))
        cmds.extend((':panel key',':tick 250',':tick 1000',':stats','status','fb'))
        r=[x['data'] for x in self.flow(*cmds,restore='欢迎')]
        self.assertEqual(r[6]['game']['name'],'snake')
        for i,name in enumerate(('pong','brick','race')):
            j=len(start)+2+i*15
            part=r[j:j+15]
            self.assertEqual(part[0]['game']['name'],name)
            self.assertTrue(part[0]['game']['hub'])
            self.assertEqual(part[4]['display']['business'],name)
            self.assertEqual([part[k]['game']['state'] for k in (4,5,6,8,10,12)],
                             ['play','lost','pause','play','pause','ready'])
            self.assertTrue(part[13]['game']['deferred'])
            self.assertEqual(part[14]['writes'],0)
        self.assertEqual(r[-3]['writes'],1)
        self.assertEqual(r[-3]['stored_bytes'],6)
        self.assertFalse(r[-2]['pad']['enabled'])
        self.assertEqual(r[-2]['display']['business'],'text')
        self.assertEqual(r[-2]['cloud']['topic'],'LED002')
        self.assertEqual(r[-1]['on_count'],114)

    def test_race_finish_saves_only_race_record(self):
        start=(*PANEL_START[:4],':panel key',':panel key',':panel pad 0',':panel pad 8',
               ':panel pad 0',':panel pad 16',':panel pad 0')
        # Staying in the middle lane hits the first car after 28 metres.
        r=self.flow(*start,*([':tick 50']*72),':tick 1000','pad',':panel pad 0',
                    ':panel pad 32',':panel pad 0',':panel pad 2','pad',restore='欢迎')
        race=r[-6]['data']['game']
        self.assertEqual((race['state'],race['name'],race['score']),('over','race',28))
        self.assertEqual(race['saved_best'],28)
        self.assertFalse(race['save_failed'])
        snake=r[-1]['data']['game']
        self.assertEqual((snake['name'],snake['hub'],snake['saved_best']),('snake',True,0))

    def test_snake_connect_neutral_pause_ap_and_exit(self):
        cmds=(*PANEL_START[:4],':panel key',':panel key',':panel pad 0',':panel pad 16',':panel pad 0',
              'pad',':tick 310',':panel lost',':panel pad 16',':panel pad 0',':panel pad 16',
              ':panel pad 0',':panel pad 32',':panel ap',':panel exit',':tick 2500',':panel key',
              ':tick 100','fb')
        r=[x['data'] for x in self.flow(*cmds,restore='欢迎')]
        self.assertEqual([x['display']['business'] for x in r[3:6]],['text','clock','games'])
        self.assertEqual([x['game']['state'] for x in r[5:17]],[
            'find','ready','play','play','play','play','lost','pause','pause','play','play','pause'])
        self.assertTrue(r[9]['pad']['connected'])
        self.assertEqual(r[9]['pad']['seq'],3)
        self.assertFalse(r[17]['pad']['enabled'])
        self.assertEqual(r[17]['wifi']['ui'],'ap')
        self.assertTrue(r[19]['pad']['enabled'])
        self.assertFalse(r[20]['pad']['enabled'])
        self.assertEqual(r[-1]['on_count'],117)

    def test_snake_dark_lease_and_usb_suspend_never_auto_play(self):
        r=[x['data'] for x in self.flow(*PANEL_START[:4],':panel key',':panel key',':panel pad_dark',
            ':tick 1500',':panel pad_release',':tick 150',':tick 500',':panel pad 0',':panel pad 16',
            ':panel pad 0',':panel suspend',':tick 350',':panel awake',':tick 3000',':tick 2000',
            'pad',restore='欢迎')]
        self.assertTrue(r[7]['pad']['dark'])
        self.assertFalse(any(x['ledpwr'] for x in r[6:9]))
        self.assertEqual(r[9]['wifi']['ui'],'games')
        self.assertTrue(r[9]['ledpwr'])
        self.assertFalse(r[14]['pad']['enabled'])
        self.assertFalse(r[15]['ledpwr'])
        self.assertTrue(r[18]['ledpwr'])
        self.assertEqual(r[19]['game']['state'],'lost')
        self.assertTrue(r[19]['pad']['enabled'])

    def test_snake_score_and_latest_cloud_wait_for_safe_stop(self):
        start=(*PANEL_START[:4],':panel key',':panel key',':panel pad 0',':panel pad 16',':panel pad 0')
        r=self.flow(*start,':msg ABC',':msg 你好',':tick 100',':stats',*([':tick 310']*12),
                    ':stats',':tick 800',':panel key',':tick 500','fb',restore='欢迎')[9:]
        self.assertTrue(r[0]['ok'] and r[1]['ok'])
        d=[x['data'] for x in r]
        self.assertTrue(d[2]['game']['deferred'])
        self.assertEqual(d[2]['game']['state'],'play')
        self.assertEqual(d[3]['writes'],0)
        self.assertEqual(d[-5]['writes'],1)
        self.assertEqual(d[-5]['stored_bytes'],6)
        self.assertEqual(d[-4]['game']['state'],'over')
        self.assertFalse(d[-4]['game']['deferred'])
        self.assertGreaterEqual(d[-4]['game']['saved_best'],3)
        self.assertEqual(d[-4]['game']['saved_best'],d[-4]['game']['length'])
        self.assertEqual(d[-1]['on_count'],114)

    def test_snake_score_retry_only_on_exit_after_write_failure(self):
        r=self.flow(*PANEL_START[:4],':panel key',':panel key',':panel pad 0',':panel pad 16',
            ':panel pad 0',':panel fail_save',*([':tick 310']*12),':tick 3000',':panel recover',
            ':tick 1000',':panel key',':tick 500',':tick 800',restore='欢迎')
        self.assertTrue(r[-4]['data']['game']['save_failed'])
        self.assertEqual(r[-4]['data']['game']['saved_best'],0)
        self.assertGreaterEqual(r[-1]['data']['game']['saved_best'],3)
        self.assertFalse(r[-1]['data']['game']['save_failed'])

    def test_snake_cloud_burst_does_not_starve_power_supervision(self):
        burst=[cmd for i in range(120) for cmd in (f':msg D{i}',':tick 25')]
        r=self.flow(*PANEL_START[:4],':panel key',':panel key',':panel pad 0',':panel pad 16',
                    ':panel pad 0',':panel pad 32',':stats',*burst,':stats','status',restore='欢迎')
        self.assertTrue(all(v['ok'] for v in r))
        self.assertGreaterEqual(r[-2]['data']['heartbeats']-r[10]['data']['heartbeats'],9)
        self.assertEqual(r[-2]['data']['writes'],0)
        self.assertTrue(r[-1]['data']['ledpwr'])
        self.assertEqual(r[-1]['data']['game']['state'],'pause')

    def test_snake_unpair_usb_only_during_active_game(self):
        r=self.flow(*PANEL_START[:4],'pad forget',':panel key',':panel key',
                    ':http pad forget',':http pad','pad forget',':panel ap','pad forget')
        self.assertFalse(r[4]['ok'])
        self.assertFalse(r[7]['ok'] or r[8]['ok'])
        self.assertTrue(r[9]['ok'] and r[9]['data']['queued'])
        self.assertFalse(r[11]['ok'])

    def test_ui_saved_ap_exit_and_privacy(self):
        p=self.flow(*PANEL_START,'fb',':panel grant','fb',':panel exit',':tick 2020',':tick 50',restore='欢迎欢迎')
        self.assertEqual([p[i]['data']['display']['bright'] for i in (1,3,4,6,8,10)],[4,8,4,4,4,8])
        for i in (5,7): self.assertEqual(p[i]['data']['on_count'],0)
        self.assertEqual(p[-1]['data']['source'],'saved')

    def test_usb_pause_only_recovers_same_session(self):
        init=(*PANEL_START[:4],':panel key',':panel suspend',':tick 350',':tick 50000')
        p=self.flow(*init,':panel awake',':tick 350',':tick 500',restore='欢迎')
        for i in (5,6,7):
            self.assertFalse(p[i]['data']['ledpwr'])
            self.assertTrue(p[i]['data']['usb']['paused'] and p[i]['data']['greeting_pending'])
        end=p[-1]['data']
        self.assertTrue(end['autoplay'] and end['ledpwr'])
        self.assertFalse(end['usb']['paused'])
        self.assertEqual((end['usb']['pauses'],end['wifi']['ui'],end['display']['business']),(1,'clock','clock'))
        for abort in (':cc',':fault','ledpwr off'):
            p=self.flow(*init,abort,':panel awake',':tick 350',':tick 500',restore='欢迎')
            self.assertFalse(p[-1]['data']['ledpwr'] or p[-1]['data']['greeting_pending'])

    def test_usb_pause_retains_pending_cloud_save_and_denies_new_publish(self):
        r=self.flow(*PANEL_START[:4],':msg 欢迎',':panel suspend',':tick 350',':msg A',':panel awake',
                    ':msg B',':stats',':tick 350',':tick 700',':tick 350',':tick 400',':stats',restore='X')[4:]
        self.assertTrue(r[0]['ok'])
        self.assertEqual(r[2]['data']['store'],'pending')
        self.assertEqual([r[i]['err']for i in (3,5)],['power_denied']*2)
        self.assertEqual(r[6]['data']['writes'],0)
        self.assertEqual((r[-1]['data']['writes'],r[-1]['data']['stored_bytes']),(1,6))
        self.assertTrue(r[-2]['data']['autoplay'])

    def test_suspend_fixture_gates_and_auto_resume(self):
        cmd='usb suspend-test'
        p=self.flow(*PANEL_START[:4],cmd,':tick 7200',':http '+cmd,cmd,':tick 100',
                    ':panel awake',':tick 350',':tick 500',cmd,restore='欢迎')[4:]
        self.assertEqual([p[i]['ok']for i in (0,2,3,8)],[False,False,True,False])
        self.assertTrue(p[4]['data']['usb']['paused'])
        self.assertTrue(p[7]['data']['autoplay'])
        self.assertEqual(p[7]['data']['usb']['pauses'],1)
        z=self.flow(*PANEL_GRANT,':tick 10000',cmd,restore='欢迎')
        self.assertEqual(z[-1]['err'],'test_denied')

    def test_wired_storage_interruption(self):
        cmd='usb storage-test'
        p=self.flow(*PANEL_START[:4],cmd,':tick 7200',':http '+cmd,cmd,':tick 51000',
                    ':panel awake',':tick 350',':tick 500',cmd,':stats',restore='欢迎')[4:]
        self.assertEqual([p[i]['ok']for i in (0,2,3,8)],[False,False,True,False])
        self.assertTrue(p[4]['data']['usb']['paused'])
        self.assertTrue(p[7]['data']['autoplay'])
        self.assertEqual(p[7]['data']['usb']['pauses'],1)
        self.assertEqual(p[-1]['data']['writes'],0)
        self.assertEqual(self.flow(*PANEL_GRANT,':tick 10000',cmd,restore='欢迎')[-1]['err'],'test_denied')

    def test_suspend_in_phone_save_does_not_overwrite_original(self):
        init=(*PANEL_GRANT,':panel interrupt_save',phone('save',bright=5,speed=45,force=True),
              ':panel exit',':tick 51000')
        for abort in ('',':fault',':cc','ledpwr off'):
            p=self.flow(*init,*([abort] if abort else []),':panel awake',':tick 350',':tick 500',
                        ':tick 2000',':tick 50',':stats',restore='欢迎')
            self.assertEqual(p[len(PANEL_GRANT)+1]['err'],'power_denied')
            self.assertEqual(p[-1]['data']['writes'],0)
            self.assertEqual(p[-2]['data']['ledpwr'],not bool(abort))
            if not abort:
                self.assertEqual(p[-2]['data']['display']['bright'],8)
                self.assertEqual(p[-2]['data']['source'],'saved')

    def test_clock_phone_save_switches_to_text(self):
        p=self.flow(*PANEL_START[:4],':panel key',':panel ap',':panel grant',phone('save','欢迎'),
                    *PANEL_RESUME,'fb',restore='A')
        self.assertEqual(p[4]['data']['display']['business'],'clock')
        self.assertTrue(p[7]['ok'])
        self.assertEqual(p[-2]['data']['display']['business'],'text')
        self.assertEqual(p[-1]['data']['on_count'],117)

    def test_ui_first_radio_quiesce_and_resume(self):
        p=self.flow(':panel blank',':tick 1300',':tick 7700',':tick 35',':panel radio',':panel ap',':tick 200')
        self.assertTrue(p[3]['data']['ledpwr'])
        self.assertFalse(p[4]['data']['ledpwr'])
        self.assertEqual(p[-1]['data']['wifi']['ui'],'ap')
        self.assertEqual(p[-1]['data']['display']['bright'],4)

    def test_phone_without_session_rejected(self):
        r=self.flow(*PANEL_START,phone('preview','欢迎'),phone('save','欢迎'),phone('exit'),':stats','fb')
        self.assertEqual(r[-6]['data']['wifi']['ui'],'ap')
        self.assertEqual([x['err'] for x in r[-5:-2]],['unauthorized']*3)
        self.assertEqual((r[-2]['data']['writes'],r[-2]['data']['exits'],r[-1]['data']['on_count']),(0,0,0))

    def test_wired_preview_limited_to_unoccupied_hotspot(self):
        start=PANEL_START
        r=self.flow(*start,'nearby short','fb','nearby dim','nearby long','nearby right',
                    ':tick 7999',':tick 1','nearby short',':panel client','nearby short',':stats')[len(start):]
        self.assertEqual([r[i]['data']['bright'] for i in (0,2,3,4)],[8,2,5,4])
        self.assertEqual(r[1]['data']['on_count'],117)
        self.assertEqual([r[i]['data']['wifi']['ui'] for i in (5,6,8)],['preview','ap','ap'])
        self.assertEqual(r[9]['err'],'unauthorized')
        self.assertEqual(r[10]['data']['writes'],0)

    def test_phone_revoke_mid_preview_and_replace_session_before_delayed_exit(self):
        events=(*PANEL_GRANT,phone('preview','A'),':panel claim_lost','fb',phone('save','B'),
                ':panel grant',phone('exit'),':panel claim_lost',':panel grant',':tick 1700',':stats')
        r=self.flow(*events)[len(PANEL_GRANT):]
        self.assertEqual(r[1]['data']['wifi']['ui'],'ap')
        self.assertEqual(r[2]['data']['on_count'],0)
        self.assertEqual(r[3]['err'],'unauthorized')
        self.assertTrue(r[5]['ok'])
        self.assertEqual(r[-2]['data']['wifi']['mode'],'ap')
        self.assertEqual((r[-1]['data']['writes'],r[-1]['data']['exits']),(0,0))

    def test_phone_settings_only_without_stored_text_and_max_message(self):
        for text in ('','欢'*341+'A'):
            with self.subTest(byte_count=len(text.encode())):
                r=self.flow(*PANEL_GRANT,phone('preview',text,bright=1,speed=120,right=True),':tick 500',
                            phone('save',text,bright=1,speed=120,right=True),*PANEL_RESUME,':stats')[len(PANEL_GRANT):]
                self.assertTrue(r[0]['ok'] and r[2]['ok'] and r[-2]['data']['autoplay'])
                self.assertEqual(r[1]['data']['display']['bright'],1)
                self.assertEqual(r[-2]['data']['source'],'nearby' if text else 'autoplay')
                self.assertEqual([r[-2]['data']['display'][k] for k in ('bright','speed','dir')],[1,120,'right'])
                self.assertEqual([r[-1]['data'][k] for k in ('prefs','phone','stored_bytes')],
                                 [True,bool(text),len(text.encode())])

    def test_phone_preview_restore_unchanged_base(self):
        before,base,preview,during,frame,settings,restore,_,after,original,stats=self.flow(
            *PANEL_GRANT,phone('play'),'fb',phone('preview','欢迎'),':tick 850','fb',phone('play'),
            phone('restore'),':tick 200',':tick 350','fb',':stats',restore='A')[len(PANEL_GRANT):]
        self.assertEqual((before['bright'],before['speed'],before['preview']),(8,30,False))
        self.assertTrue(preview['ok'] and settings['preview'] and restore['ok'])
        self.assertEqual(during['data']['display']['bright'],3)
        self.assertEqual(frame['data']['on_count'],117)
        self.assertEqual(after['data']['display']['bright'],4)
        self.assertEqual(original['data']['hex'],base['data']['hex'])
        self.assertEqual((stats['data']['writes'],stats['data']['exits']),(0,0))

    def test_phone_settings_only_leave_original_message_and_origin(self):
        saved,resuming,exited,_,resumed,stats,frame=self.flow(*PANEL_GRANT,phone('save',bright=5,speed=53),
            *PANEL_RESUME,':stats','fb',restore='欢迎')[len(PANEL_GRANT):]
        self.assertTrue(saved['ok'])
        self.assertEqual((resuming['data']['wifi']['mode'],exited['data']['wifi']['mode']),('ap','sta'))
        self.assertTrue(resumed['data']['autoplay'])
        display=resumed['data']['display']
        self.assertEqual((display['bright'],display['speed'],display['mode']),(5,53,'static'))
        self.assertEqual(frame['data']['on_count'],117)
        self.assertEqual([stats['data'][k] for k in ('writes','prefs','phone','stored_bytes','exits')],
                         [1,True,False,6,1])

    def test_phone_commit_then_cloud_inherits_playback(self):
        r=self.flow(*PANEL_GRANT,phone('save','欢😀迎',bright=6,speed=96,right=True,force=True),
                    *PANEL_RESUME,':stats',':msg 欢迎',':tick 30',':tick 300',':tick 400',':stats')[len(PANEL_GRANT):]
        self.assertTrue(r[0]['ok'] and r[6]['ok'])
        self.assertEqual(r[0]['data']['replaced'],1)
        self.assertEqual((r[4]['data']['source'],r[9]['data']['source']),('nearby','cloud'))
        for i in (4,9):
            d=r[i]['data']['display']
            self.assertTrue(r[i]['data']['autoplay'])
            self.assertEqual((d['bright'],d['speed'],d['dir'],d['force']),(6,96,'right',True))
        for i,writes,phone_text,size in ((5,1,True,7),(10,2,False,6)):
            self.assertEqual([r[i]['data'][k] for k in ('writes','phone','stored_bytes','exits')],
                             [writes,phone_text,size,1])

    def test_phone_exit_discards_preview_and_keeps_settings(self):
        r=self.flow(*PANEL_GRANT,phone('preview','A',bright=2),':tick 350',phone('exit'),
                    ':tick 1499',':tick 1',':tick 2200',':tick 50',':stats','fb',restore='欢迎')[len(PANEL_GRANT):]
        self.assertTrue(r[0]['ok'] and r[2]['ok'])
        self.assertEqual(r[1]['data']['display']['bright'],2)
        self.assertEqual([r[i]['data']['wifi']['mode'] for i in (3,4)],['ap','sta'])
        self.assertEqual((r[6]['data']['display']['bright'],r[8]['data']['on_count']),(8,117))
        self.assertEqual((r[7]['data']['writes'],r[7]['data']['exits']),(0,1))

    def test_phone_bad_data_cannot_replace_scene(self):
        cases=[phone('save','ABC',bright=0),phone('preview','ABC',bright=9),phone('save',speed=29),
               phone('save',speed=121),phone('save',right=2),phone('save',force=2),
               phone('save',b'bad\0text'),phone('preview',b'\xff'),phone('save','😀'),phone('save','A'*1025)]
        r=self.flow(*PANEL_GRANT,*cases,':tick 2100',':stats','fb',restore='欢迎')[len(PANEL_GRANT):]
        self.assertFalse(any(x['ok'] for x in r[:-3]))
        self.assertEqual((r[-3]['data']['wifi']['mode'],r[-3]['data']['display']['bright']),('ap',4))
        self.assertEqual((r[-2]['data']['writes'],r[-1]['data']['on_count']),(0,0))

    def test_phone_write_failure_preserves_previous_content_and_allows_retry(self):
        r=self.flow(*PANEL_GRANT,':panel fail_save',phone('save','A'),':tick 350',':tick 2300',':tick 50',
                    ':stats','fb',':panel recover',phone('save','A'),*PANEL_RESUME,':stats',restore='欢迎')[len(PANEL_GRANT):]
        self.assertEqual(r[1]['err'],'save_failed')
        self.assertEqual((r[4]['data']['wifi']['mode'],r[4]['data']['display']['bright']),('ap',4))
        self.assertEqual((r[5]['data']['writes'],r[6]['data']['on_count']),(0,0))
        self.assertTrue(r[8]['ok'] and r[-2]['data']['autoplay'])
        self.assertEqual((r[-1]['data']['writes'],r[-1]['data']['stored_bytes']),(1,1))

    def test_autoplay_to_static_then_stalled_scan(self):
        a,msg,b,save,c,fb,s0,d,s1,e=self.flow(':tick 1300',':msg 欢迎','status',':tick 20',
                      ':tick 200','fb',':stats',':tick 1200',':stats',':stall 350')
        self.assertEqual(a['data']['marquee'],'欢迎您进入AI时代')
        self.assertEqual(a['data']['display']['bright'],15)
        self.assertTrue(msg['ok'])
        self.assertEqual(b['data']['store'],'pending')
        self.assertEqual(b['data']['display']['bright'],8)
        self.assertFalse(save['data']['ledpwr'])
        for v in (c,d):
            self.assertEqual(v['data']['source'],'cloud')
            self.assertTrue(v['data']['autoplay'])
            self.assertTrue(v['data']['ledpwr'])
            self.assertEqual(v['data']['display']['mode'],'static')
            self.assertEqual(v['data']['display']['bright'],8)
        self.assertEqual(fb['data']['on_count'],117)
        self.assertEqual(s0['data']['swaps'],s1['data']['swaps'])
        self.assertGreater(s1['data']['frames'],s0['data']['frames'])
        self.assertEqual(s1['data']['writes'],1)
        self.assertFalse(e['data']['ledpwr'])
        self.assertFalse(e['data']['autoplay'])

    def test_restore_and_scroll_full_exit(self):
        text='欢迎欢迎'
        a,b,first,show,full,tail,blank,next_loop,repeat,final=self.flow(
            ':tick 1300',':stats','fb',':tick 1100','fb',':tick 2600','fb',
            ':tick 700',':msg '+text,':stats',restore=text)
        self.assertEqual(a['data']['source'],'saved')
        self.assertEqual(a['data']['display']['mode'],'scroll')
        self.assertEqual(a['data']['display']['speed'],30)
        self.assertEqual(a['data']['display']['dir'],'left')
        self.assertEqual(a['data']['display']['bright'],8)
        self.assertEqual((b['data']['width'],b['data']['gap']),(64,53))
        self.assertTrue(all(v['data']['autoplay'] for v in (show,tail,next_loop)))
        self.assertGreater(full['data']['on_count'],first['data']['on_count'])
        self.assertEqual(blank['data']['on_count'],0)
        self.assertTrue(repeat['ok'])
        self.assertEqual(final['data']['writes'],0)
        resumed,fb,tick=self.flow(':tick 1400','fb',':tick 2000',restore='欢迎')
        self.assertTrue(resumed['data']['autoplay'])
        self.assertEqual(fb['data']['on_count'],117)
        self.assertTrue(tick['data']['ledpwr'])

    def test_cloud_bounds_and_cooldown(self):
        r=self.flow(':tick 1500',b':msg \xff',':msg '+'Z'*1025,'status',':msg 欢迎',':tick 20',':tick 300',
                    ':msg 欢迎欢迎',':tick 100',':msg 你好',':tick 100',':stats',':tick 3100',':tick 200',':stats')
        self.assertFalse(r[1]['ok'] or r[2]['ok'])
        self.assertEqual(r[3]['data']['display']['bright'],15)
        self.assertTrue(all(r[i]['ok'] for i in (4,7,9)))
        self.assertEqual(r[11]['data']['writes'],1)
        self.assertEqual(r[14]['data']['writes'],2)
        self.assertEqual(r[14]['data']['stored_bytes'],6)
        self.assertTrue(r[13]['data']['autoplay'])

    def test_wide_text_and_inbox(self):
        a,b,c,d,e,f,g=self.exchange('text '+'A'*1024,'text '+'欢'*341+'A','text 欢😀迎',
                                     'text 😀','text '+'A'*1025,'text '+'A'*1026,'status')
        self.assertEqual(a['data']['width'],8192)
        self.assertEqual(b['data']['width'],5464)
        self.assertEqual((c['data']['replaced'],c['data']['width']),(1,40))
        self.assertEqual((d['err'],e['err']),('missing_glyph','too_long'))
        self.assertFalse(f['ok'])
        self.assertEqual(g['data']['display']['width'],40)
        self.assertEqual(g['data']['cloud']['limit_bytes'],1024)
        for body,width in [('Z'*1024,8192),('欢'*341+'A',5464)]:
            first,send,save,show,stats,over,after=self.flow(':tick 1500',':msg '+body,
                ':tick 20',':tick 350',':stats',':msg '+body+'B',':stats')
            self.assertTrue(send['ok'] and show['data']['autoplay'])
            self.assertEqual(stats['data']['width'],width)
            self.assertEqual(stats['data']['stored_bytes'],1024)
            self.assertEqual(over['err'],'too_long')
            self.assertEqual(after['data']['writes'],1)
            self.assertEqual(after['data']['width'],width)
            self.assertEqual(self.flow(':tick 1500',':stats',restore=body)[1]['data']['width'],width)

    def test_transport_priorities(self):
        r=self.flow(':tick 1300',':bitmap',':msg ledpwr off','status','ledpwr off',':msg 欢迎',
                    ':bitmap',':http status',':http fb',':http mode cloud',':tick 4000')
        self.assertEqual(r[1]['err'],'blank_first')
        self.assertTrue(r[2]['ok'])  # Text resembling USB commands cannot control rails.
        self.assertTrue(r[3]['data']['ledpwr'])
        self.assertFalse(r[4]['data']['ledpwr'])
        self.assertFalse(r[5]['ok'])
        self.assertTrue(r[6]['ok'])
        self.assertEqual(r[7]['data']['source'],'local')
        self.assertEqual(r[7]['data']['display']['speed'],80)
        self.assertEqual(bytes.fromhex(r[8]['data']['hex']),bytes((i*37+128)%256 for i in range(96)))
        self.assertEqual(r[9]['err'],'reboot_required')
        self.assertFalse(r[10]['data']['ledpwr'])

    def test_busy_and_power_interlocks(self):
        for reason in (':ota 1',':fault'):
            r=self.flow(':tick 1300',reason,':tick 350',':msg 欢迎',':ota 0',':tick 2000')
            self.assertFalse(r[2]['data']['ledpwr'])
            self.assertFalse(r[3]['ok'])
            self.assertFalse(r[5]['data']['autoplay'])
        r=self.flow(':denied',':msg 欢迎',':tick 1600','provision AAAA')
        self.assertFalse(r[1]['ok'])
        self.assertFalse(r[2]['data']['ledpwr'])
        self.assertFalse(r[3]['ok'])
        r=self.flow(':tick 1300',':msg 欢迎',':tick 20',':cc',':tick 200',':tick 1000')
        self.assertFalse(r[-1]['data']['ledpwr'])

    def test_provision_usb_only(self):
        fields=['模拟网络','pass_test','demo.bemfa.com','LED001','demoid','DemoSecret123']
        def pack(items,extra=b''):
            return 'provision '+base64.b64encode(('\0'.join(items)+'\0').encode()+extra).decode()
        cmd=pack(fields)
        bad=[pack(fields[:-1]),pack(fields,b'\0'),pack(['a'*33,*fields[1:]]),
             pack([*fields[:3],'bad/+',*fields[4:]]),'provision invalid?','provision '+'x'*650]
        r=self.flow(':tick 1300',':http '+cmd,*bad,cmd,':tick 1000',':cfg',':tick 400',':stats')
        self.assertEqual(r[1]['err'],'not_available')
        self.assertFalse(any(x['ok'] for x in r[2:-5]))
        self.assertTrue(r[-5]['data']['trial'])
        self.assertFalse(r[-4]['data']['ledpwr'])
        self.assertTrue(r[-3]['ok'])
        self.assertTrue(r[-2]['data']['autoplay'])
        self.assertTrue(r[-1]['data']['bound'])
        dump=json.dumps(r,ensure_ascii=False)
        for s in [*fields,cmd.split()[1]]:
            self.assertNotIn(s,dump)
        longest=pack(['A'*32,'a'*64,'b'*54+'.bemfa.com','T'*64,'I'*64,'S'*96])
        self.assertGreater(len(longest),240)
        self.assertTrue(self.flow(longest)[0]['ok'])

    def test_uid_is_wired_only_and_separate(self):
        def pack(uid,app=''):
            fields=['TestNet','pass_test','bemfa.com','LED001',app,uid]
            return 'provision_uid '+base64.b64encode(('\0'.join(fields)+'\0').encode()).decode()
        key='1234ABCD'*4
        good=pack(key)
        rows=self.flow(':tick 1300',':http '+good,pack(''),pack('x'*32),pack(key,'mixed'),pack(key[:-1]),good)
        self.assertFalse(any(r['ok'] for r in rows[1:-1]))
        self.assertTrue(rows[-1]['ok'])
        self.assertEqual(rows[-1]['cmd'],'provision_uid')
        self.assertNotIn(key, str(rows))

    def test_new_usb_commands_and_rejections(self):
        r=self.exchange('wifi','wifi ap','pair bad','ota arm bad','ota cancel',
            'selftest','dbgpin off','mode local','text 欢迎','status','test corners',
            'status','mode local','status','fb')
        self.assertEqual([x['ok'] for x in r[:7]],[True,False,False,False,True,False,True])
        self.assertEqual([r[i]['data']['source'] for i in (9,11,13)],['local','test','local'])
        self.assertEqual(r[-1]['data']['on_count'],117)
        self.assertNotIn('bad',json.dumps(r))
