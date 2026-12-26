'use strict';
// Offline D1 UI test. Runs the real HTML in an isolated browser, intercepts every
// request, and never contacts a device. No test endpoint is present in firmware.
const fs=require('node:fs'),os=require('node:os'),path=require('node:path');
const assert=require('node:assert/strict'),crypto=require('node:crypto');
const root=path.resolve(__dirname,'..'), web=path.resolve(__dirname,'../main/web/index.html');
const html=fs.readFileSync(web), font=fs.readFileSync(path.join(root,'font/matrix16.bin'));
const sha=b=>crypto.createHash('sha256').update(b).digest('hex');
const ref='e8156dab5cc69024a077c3364933ccdc0a69892e81950d79fea30fd16d38b78a';
assert.ok(html.length<40960);
assert.equal(sha(font),'286f12d1bb247bbd044771a9ea1234ec0f3a26ebc267d4b8c869edc4a8c006aa');
const {chromium}=require(require.resolve('playwright',{paths:[__dirname,
 path.join(os.homedir(),'.cache/codex-runtimes/codex-primary-runtime/dependencies/node')]}));
const executablePath=[process.env.D1_BROWSER,chromium.executablePath(),
 'C:/Program Files/Google/Chrome/Application/chrome.exe',
 'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe',
 '/usr/bin/chromium','/usr/bin/google-chrome'].find(s=>s&&fs.existsSync(s));
const capture=process.env.D1_WEB_CAPTURE;
const base='http://127.0.0.1:19273';
const token=crypto.randomBytes(16).toString('hex');
const sleep=ms=>new Promise(resolve=>setTimeout(resolve,ms));
const timeout=async fn=>{
 for(let i=0;i<80;i++){if(await fn())return;await sleep(30)}
 throw Error('No expected event: '+fn.toString().slice(0,160))
};
async function run(){
 const browser=await chromium.launch({headless:true,executablePath,args:['--disable-background-networking','--no-proxy-server']});
 try{
  const c=await browser.newContext({viewport:{width:390,height:844},serviceWorkers:'block',locale:'zh-CN',hasTouch:true});
  const page=await c.newPage();
  const errors=[],writes=[],requests=[];
  let accept=false,polls=0,expire=false;
  const status={fw:'0.2.0',source:'boot',ledpwr:false,first_light_locked:true,i_led_ma:0.2,
   display:{bright:0,paused:false,speed:60,dir:'left',refresh_hz_meas:null},
   wifi:{mode:'ap',connected:false,ap_ssid:'LED-Demo-FADE'},cloud:{state:'offline'},ota_armed:false,ota_allowed:false};
  page.setDefaultTimeout(4000);
  page.on('pageerror',e=>errors.push(String(e)));
  page.on('dialog',d=>accept?d.accept():d.dismiss());
  await c.route('**/*',async route=>{
   const req=route.request(),u=new URL(req.url()),p=u.pathname,headers=req.headers();
   const reply=(body,code=200)=>route.fulfill({status:code,contentType:'application/json',body:JSON.stringify(body)});
   if(u.origin!==base){errors.push('unexpected external request');return route.abort()}
   requests.push(p);
   if(!p.startsWith('/api/')&&headers.authorization)errors.push('public request with credentials');
   if(p==='/')return route.fulfill({contentType:'text/html; charset=utf-8',body:html,
    headers:{'Content-Security-Policy':"default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'; img-src blob: data:; frame-ancestors 'none'; base-uri 'none'; form-action 'none'"}});
   if(p==='/matrix16.bin')return route.fulfill({contentType:'application/octet-stream',body:font});
   if(p==='/favicon.ico')return route.fulfill({status:204});
   if(!p.startsWith('/api/')){errors.push('unexpected resource');return route.abort()}
   if(headers.authorization!=='Bearer '+token||expire)return reply({ok:false,err:'unauthorized'},401);
   if(p==='/api/status'&&req.method()==='GET'){polls++;return reply({ok:true,data:status})}
   if(req.method()!=='POST'||!['/api/cmd','/api/frame','/api/scroll','/api/config','/api/ota'].includes(p)){
    errors.push('unexpected endpoint/method');return route.abort()
   }
   const bytes=req.postDataBuffer(),body=p==='/api/cmd'?bytes.toString():'';
   writes.push({p,q:u.searchParams,bytes,body,t:Date.now(),type:headers['content-type']});
   if(body==='pause'||body==='resume')status.display.paused=body==='pause';
   if(body.startsWith('bright '))status.display.bright=+body.slice(7);
   if(p==='/api/config')return reply({ok:true,data:{trial:true}});
   return reply({ok:true});
  });
  const click=id=>page.locator('#'+id).click();
  const fill=(id,v)=>page.locator('#'+id).fill(v);
  const tab=k=>page.locator('nav button').nth(k).click();
  const text=id=>page.locator('#'+id).textContent();
  const snap=async label=>{if(capture){
   fs.mkdirSync(capture,{recursive:true});
   await page.screenshot({path:path.join(capture,label+'.png'),fullPage:true})
  }};
  const actual=async()=>Buffer.from(await page.evaluate(()=>{
   const el=document.getElementById('screen'),c=el.getContext('2d'),b=[];
   for(let y=0;y<16;y++)for(let i=0;i<6;i++){
    let v=0;
    for(let x=0;x<8;x++)v=2*v+(c.getImageData((8*i+x)*16+8,y*16+8,1,1).data[0]>140?1:0);
    b.push(v)
   }
   return b
  }));
  await page.goto(base);
  await page.waitForFunction(()=>document.getElementById('meta').textContent.includes('117'));
  await snap('mobile');
  assert.equal(sha(await actual()),ref);
  assert.equal(writes.length,0);
  assert.equal(requests.filter(x=>x.startsWith('/api')).length,0);
  for(const width of [320,375,768,1024,1440,390]){
   await page.setViewportSize({width,height:844});
   assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),'overflow '+width);
   if(width===1440)await snap('desktop')
  }

  async function send(p){
   const n=writes.length;await click('send');
   await timeout(()=>writes.length>n);
   const record=writes[n];assert.equal(record.p,'/api/'+p);
   assert.equal(record.type,'application/octet-stream');return record
  }
  const same=async()=>{const expected=await actual();assert.deepEqual((await send('frame')).bytes,expected)};
  const connected=()=>page.waitForFunction(()=>document.getElementById('pairButton').classList.contains('online'));
  async function rejoin(){
   await page.waitForFunction(()=>!key);
   await page.locator('#device .close').click();
   await click('pairButton');await fill('key',token);await click('connect');await connected();
   await click('settings')
  }
  await click('send');
  await fill('key','0'.repeat(32));await click('connect');
  await timeout(async()=>!!(await text('pairErr'))&&!((await text('pairErr')).includes('正在')));
  assert.equal(writes.length,0);assert.equal(polls,0);
  await fill('key',token);await click('connect');await connected();
  assert.equal(await text('hz'),'—');assert.equal(await text('ma'),'0.2 mA');
  assert.equal(await page.inputValue('#key'),'');
  await snap('paired');
  assert.equal(sha((await send('frame')).bytes),ref);
  await fill('msg','欢迎您');
  await same();
  await fill('msg','欢迎光临');
  const long=await send('scroll');
  assert.equal(long.q.get('w'),'64');assert.equal(long.q.get('dir'),'left');
  assert.equal(long.q.get('speed'),'60');assert.equal(long.bytes.length,128);
  function expectedText(s){
   const glyphs=[...s].map(ch=>{
    for(let p=0;p<font.length;p+=35)if(font.readUInt16BE(p)===ch.codePointAt(0))
     return Array.from({length:16},(_,y)=>font.subarray(p+3+2*y,p+3+2*y+font[p+2]/8));
    throw Error('No reference glyph')
   });
   return Buffer.concat(Array.from({length:16},(_,i)=>Buffer.concat(glyphs.map(g=>g[i]))))
  }
  assert.deepEqual(long.bytes,expectedText('欢迎光临'));
  await click('togglePreview');const freeze=await actual();await sleep(90);assert.deepEqual(await actual(),freeze);
  await click('togglePreview');await fill('msg','欢迎');
  await click('force');await click('right');await fill('speed','120');
  const forced=await send('scroll');
  assert.equal(forced.q.get('force'),'1');assert.equal(forced.q.get('dir'),'right');
  assert.equal(forced.q.get('speed'),'120');
  assert.deepEqual(forced.bytes,expectedText('欢迎'));
  for(const [left,sample] of [[true,'欢迎'],[false,'欢迎光临']]){
   await fill('msg',sample);
   for(const dir of ['left','right']){
    await click(dir);
    const raw=expectedText(sample),w=raw.length/2,stride=w/8;
    const period=w+16+(left?47:0);
    for(const step of [0,1,7,8,16,32,42,47,48,64,period-1,period]){
     const bits=await page.evaluate(n=>[...packed(viewport(scene,n))],step);
     const expected=Buffer.alloc(96);
     for(let y=0;y<16;y++){
      let line=raw.subarray(y*stride,(y+1)*stride).toString('hex');
      line=[...line].map(z=>parseInt(z,16).toString(2).padStart(4,'0')).join('').padEnd(period,'0');
      const i=((dir==='left'?step:-step)-(left?8:0)+2*period)%period;
      expected.writeUIntBE(parseInt((line+line).slice(i,i+48),2),6*y,6)
     }
     assert.deepEqual(Buffer.from(bits),expected)
    }
   }
  }
  for(const s of ['A'.repeat(145),'A'.repeat(512)]){
   await fill('msg',s);assert.ok(await page.isEnabled('#send'));
  }
  for(const s of [' ','A'.repeat(513),'A'.repeat(1025),'🙂']){
   await fill('msg',s);assert.ok(await page.isDisabled('#send'));
  }
  await fill('msg','AI');
  await click('force');
  for(const face of ['sans-serif','serif','monospace']){
   await page.selectOption('#face',face);await same()
  }
  await click('bold');await same();
  await click('pause');await timeout(async()=>await text('pause')==='继续设备');
  await click('pause');await timeout(async()=>await text('pause')==='暂停设备');
  await fill('bright','4');await timeout(()=>writes.some(x=>x.body==='bright 4'));
  await tab(1);
  const png=async w=>Buffer.from(await page.evaluate(async width=>{
   const el=document.createElement('canvas');el.width=width;el.height=16;
   const c=el.getContext('2d');const px=c.createImageData(width,16);
   for(let i=0;i<width*16;i++){const v=[0,128,129,255][i%4];px.data.set([v,v,v,255],4*i)}
   c.putImageData(px,0,0);return [...new Uint8Array(await(await new Promise(r=>el.toBlob(r))).arrayBuffer())]
  },w));
  async function photo(w){
   await page.setInputFiles('#picture',{name:'test.png',mimeType:'image/png',buffer:await png(w)});
   await timeout(async()=>(await text('meta')).startsWith(w+' 列'))
  }
  await photo(48);await snap('image');
  assert.deepEqual((await send('frame')).bytes,Buffer.alloc(96,0x33));
  await click('invert');assert.deepEqual((await send('frame')).bytes,Buffer.alloc(96,0xcc));
  await click('invert');await click('dither');await same();
  await click('dither');await photo(49);
  const odd=await send('scroll');assert.equal(odd.bytes.length,112);
  for(let i=6;i<112;i+=7)assert.equal(odd.bytes[i]&127,0);
  await page.selectOption('#fit','screen');await same();
  await tab(2);await snap('draw');
  await page.locator('#screen').scrollIntoViewIfNeeded();
  const bounds=await page.locator('#screen').boundingBox();
  const pt=(x,y)=>[bounds.x+bounds.width*(x+.5)/48,bounds.y+bounds.height*(y+.5)/16];
  await page.mouse.move(...pt(0,0));await page.mouse.down();
  await page.mouse.move(...pt(47,0),{steps:5});await page.mouse.up();
  const row=Buffer.alloc(96);row.fill(255,0,6);assert.deepEqual(await actual(),row);await same();
  await click('reverse');await same();await click('undo');assert.deepEqual(await actual(),row);
  await click('clear');assert.deepEqual(await actual(),Buffer.alloc(96));
  await click('live');const start=writes.length;
  await page.locator('#screen').scrollIntoViewIfNeeded();
  await page.evaluate(async()=>{
   for(let i=0;i<55;i++){document.getElementById('reverse').click();await new Promise(r=>setTimeout(r,4))}
  });
  await sleep(160);await click('live');
  const live=writes.slice(start);
  assert.ok(live.length>=2&&live.length<=Math.floor((live.at(-1).t-live[0].t+12)/50)+1);
  assert.ok(live.every(v=>v.p==='/api/frame'));assert.deepEqual(live.at(-1).bytes,Buffer.alloc(96,255));
  await click('settings');await page.locator('#net summary').click();await snap('network');
  const fakePass='plain+pass&%=',fakeSecret=crypto.randomBytes(12).toString('hex');
  await fill('ssid','点阵 +Lab');await fill('pass',fakePass);await click('useCloud');
  await fill('appid','demo1');await fill('secret',fakeSecret);await fill('topic','LED001');
  for(const id of ['pass','appid','secret'])assert.equal(await page.getAttribute('#'+id,'type'),'password');
  await click('reveal');
  for(const id of ['pass','appid','secret'])assert.equal(await page.getAttribute('#'+id,'type'),'text');
  await click('reveal');
  let count=writes.length;
  for(const host of ['bemfa.com.example.org','https://demo.bemfa.com','x.bemfa.com:9503','notbemfa.com']){
   await fill('host',host);await click('save');assert.equal(writes.length,count)
  }
  await fill('host','demo.bemfa.com');await click('save');await timeout(()=>writes.length>count);
  const cfg=writes[count];assert.equal(cfg.p,'/api/config');
  assert.equal(cfg.type,'application/x-www-form-urlencoded');
  const parsed=new URLSearchParams(cfg.bytes.toString());
  assert.ok(parsed.get('secret')===fakeSecret&&parsed.get('password')===fakePass);
  assert.equal(parsed.get('topic'),'LED001');
  assert.equal(parsed.get('ssid'),'点阵 +Lab');assert.equal(parsed.get('host'),'demo.bemfa.com');
  await timeout(async()=>await page.inputValue('#secret')==='');assert.equal(await page.inputValue('#pass'),'');
  await rejoin();
  await click('useCloud');await fill('ssid','点阵 +Lab');await fill('pass',fakePass);
  status.cloud.bound=true;
  await page.evaluate(()=>poll());
  await click('save');assert.equal(writes.length,count+1);accept=true;
  await click('save');await timeout(()=>writes.length>count+1);
  accept=false;
  const wifi=new URLSearchParams(writes[count+1].bytes.toString());
  for(const k of ['host','secret','topic','appid'])assert.equal(wifi.get(k),'');
  await rejoin();
  await click('cloud');await timeout(()=>writes.some(r=>r.body==='mode cloud'));
  accept=true;await click('sta');await timeout(()=>writes.some(r=>r.body==='wifi sta'));
  await rejoin();
  await page.locator('#net summary').click();await page.locator('#ot summary').click();
  const fake=Buffer.alloc(1024);
  async function upload(version,good){
   fake.fill(0);fake[0]=233;fake[1]=4;fake[12]=9;
   if(good)fake.writeUInt32LE(0xabcd5432,32);
   fake.write(version,48);fake.write('led_matrix_demo',80);
   await page.setInputFiles('#app',{name:'sample.bin',mimeType:'application/octet-stream',buffer:fake});
   await timeout(async()=>!!(await text('version'))||!!(await text('otaErr')))
  }
  await upload('0.2.1',false);assert.ok(await page.isDisabled('#upgrade'));
  await upload('0.2.0',true);assert.ok(await page.isDisabled('#upgrade'));assert.ok(await text('otaErr'));
  await upload('0.2.1',true);assert.ok(await page.isDisabled('#upgrade'));await snap('ota');
  status.ota_armed=status.ota_allowed=status.ledpwr=true;
  await page.evaluate(()=>poll());assert.ok(await page.isDisabled('#upgrade'));
  status.ledpwr=false;await page.evaluate(()=>poll());await timeout(async()=>!(await page.isDisabled('#upgrade')));
  accept=false;await click('upgrade');assert.ok(!writes.some(r=>r.p==='/api/ota'));
  accept=true;await click('upgrade');await timeout(()=>writes.some(r=>r.p==='/api/ota'));
  assert.deepEqual(writes.find(r=>r.p==='/api/ota').bytes,fake);
  await rejoin();
  await page.locator('#device .close').click();
  assert.deepEqual(await page.evaluate(()=>[localStorage.length,sessionStorage.length,document.cookie]),[0,0,'']);
  expire=true;await page.evaluate(()=>poll());await timeout(async()=>await text('pairButton')==='本地配对');
  expire=false;
  await click('setup');await fill('key',token);await click('connect');await connected();
  assert.ok(await page.locator('#device').isVisible());
  assert.ok(await page.locator('#cloudFields').isVisible());
  assert.ok((await page.getAttribute('#topic','placeholder')).includes('LED001'));
  assert.equal(await page.inputValue('#topic'),'');
  for(const width of [320,375,390]){
   await page.setViewportSize({width,height:780});
   assert.ok(await page.evaluate(()=>document.getElementById('device').scrollWidth<=document.getElementById('device').clientWidth),'dialog overflow '+width);
  }
  await snap('setup');
  const before=writes.length;
  await fill('ssid',status.wifi.ap_ssid);await click('save');
  assert.ok((await text('netErr')).includes('勿填本屏热点'));
  await fill('ssid','点阵无线网络名称超过三十二字节');await click('save');
  assert.ok((await text('netErr')).includes('字节'));
  await fill('ssid','点阵 2.4GHz');await fill('pass',fakePass);await click('save');
  assert.ok((await text('netErr')).includes('四项'));
  assert.equal(writes.length,before);
  await fill('host','demo.bemfa.com');await fill('appid','demo2');await fill('secret',fakeSecret);await fill('topic','LED001');
  await click('save');await page.waitForFunction(()=>!key);
  assert.ok((await text('netErr')).includes('常亮'));
  for(const id of ['pass','ssid','appid','secret','topic','host','key'])assert.equal(await page.inputValue('#'+id),'');
  assert.equal(await page.evaluate(()=>key.length),0);
  await page.reload();await page.waitForLoadState('load');assert.equal(await page.evaluate(()=>key.length),0);
  assert.deepEqual(errors,[]);
  console.log(JSON.stringify({browser:browser.version(),html_bytes:html.length,html_sha256:sha(html),
   welcome_117_sha256:ref,widths:[320,375,390,768,1024,1440],motion_vectors:48,
   status_gets:polls,posts:writes.length,live_frames:live.length,external:0,real_device:false},null,2))
 }finally{await browser.close()}
}
run().catch(e=>{console.error(e);process.exitCode=1});
