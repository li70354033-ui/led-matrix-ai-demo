'use strict';
// Exercise the embedded page with a fake device. No real phone, socket,
// credentials or station access is needed. Every request is intercepted.
const fs=require('node:fs'),os=require('node:os'),path=require('node:path');
const assert=require('node:assert/strict');
const {chromium}=require(require.resolve('playwright',{paths:[__dirname,
 path.join(os.homedir(),'.cache/codex-runtimes/codex-primary-runtime/dependencies/node')]}));
const executablePath=[process.env.D1_BROWSER,chromium.executablePath(),
 'C:/Program Files/Google/Chrome/Application/chrome.exe',
 'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe',
 '/usr/bin/chromium','/usr/bin/google-chrome'].find(s=>s&&fs.existsSync(s));
const html=fs.readFileSync(path.resolve(__dirname,'../main/web/setup.html'));
const source=fs.readFileSync(path.resolve(__dirname,'../main/d1_web.c'),'utf8');
const csp=source.match(/"Content-Security-Policy",\s*"([^"]+)"/)[1];
const base='http://127.0.0.1:19374';
const token='e'.repeat(32),uid='0123456789abcdef'.repeat(2);
const pass='Demo% +&=only',name='中文Wi-Fi+%&=1',unsafe='<img src=x onerror=alert(1)>';
const matrix=fs.readFileSync(path.resolve(__dirname,'../font/matrix16.bin'));
assert.ok(html.length<65536);
async function run(){
 const browser=await chromium.launch({executablePath,headless:true});
 try{
  const page=await browser.newPage({viewport:{width:320,height:650},isMobile:true,
   hasTouch:true,serviceWorkers:'block'});
  page.setDefaultTimeout(5000);
  let grant=2,clockWrites=0,hasWifi=true,stampError='',claims=0,cancels=0,polls=0,scans=0,lists=0,busy=0,submitError='',bound=true;
  let topic='LED002',host='test.bemfa.com',cloud_state='online',cloud_error='none';
  const errors=[],sent=[],display=[];
  let fontHold;
  let reason='wifi_auth',preview=false,writeError='',fontReads=0,restoreCount=0,exitCount=0,malformed=false;
  page.on('pageerror',e=>errors.push(e.message));
  page.on('console',e=>{if(e.text().includes(token)||e.text().includes(pass)||e.text().includes(uid))errors.push('console exposure')});
  await page.route('**/*',async route=>{
   const req=route.request(),url=new URL(req.url()),headers=req.headers();
   const json=(value,status=200)=>route.fulfill({status,json:value});
   try{
    assert.equal(url.origin,base);
    assert.equal(url.search,'');
    if(url.pathname==='/')return route.fulfill({contentType:'text/html; charset=UTF-8',
      headers:{'Content-Security-Policy':csp,'Cache-Control':'no-store'},body:html});
    if(url.pathname==='/favicon.ico')return route.fulfill({status:204});
    assert.ok(url.pathname.startsWith('/setup/'));
    const op=url.pathname.slice(7),get=['auth','list','play','font'].includes(op);
    assert.equal(req.method(),get?'GET':'POST');
    assert.equal(headers.authorization,op==='claim'?undefined:'Bearer '+token);
    if(!['time','submit','preview','save'].includes(op)){
     assert.ok(!req.postData());
     if(!get)assert.equal(headers['content-type'],'application/json');
    }
    switch(op){
     case 'claim':claims++;return grant===2?json({ok:true,token,auth:2}):json({ok:false,err:'unauthorized'},401);
     case 'time':
      assert.equal(headers['content-type'],'application/json');
      assert.match(req.postData(),/^[0-9]{10}$/);
      assert.ok(Math.abs(JSON.parse(req.postData())-Date.now()/1000)<5);
      clockWrites++;return stampError?json({ok:false,err:stampError},400):json({ok:true});
     case 'cancel':cancels++;return json({ok:true});
     case 'auth':
      polls++;
      return grant===0?json({ok:false,err:'unauthorized'},401):json({ok:true,auth:grant});
     case 'scan':scans++;busy=1;return json({ok:true});
     case 'list':
      assert.equal(grant,2); lists++;
      return json({bound,has_wifi:hasWifi,topic,host,cloud_state,cloud_error,busy:busy-->0,reason,nets:[
       {ssid:name,rssi:-49},{ssid:unsafe,rssi:-66},{ssid:name,rssi:-76},{ssid:'w'.repeat(32),rssi:-78}]});
     case 'play':
      assert.equal(grant,2);
      return json({ok:true,bright:6,speed:45,right:false,force:false,preview,source:'cloud'});
     case 'font':
      assert.equal(grant,2);fontReads++;
      if(fontHold)await fontHold;
      return route.fulfill({contentType:'application/octet-stream',body:malformed?matrix.subarray(0,100):matrix});
     case 'restore':preview=false;restoreCount++;return json({ok:true});
     case 'exit':exitCount++;return json({ok:true});
     case 'save':
     case 'preview':{
      assert.equal(grant,2);
      assert.equal(headers['content-type'],'application/octet-stream');
      const buf=req.postDataBuffer();
      assert.ok(buf.length>=4&&buf.length<=1028);
      const text=buf.subarray(4).toString('utf8');
      display.push({op,text,settings:[...buf.subarray(0,4)]});
      if(writeError==='dropped')return route.abort();
      if(writeError)return json({ok:false,err:writeError},400);
      preview=op==='preview';
      return json({ok:true,replaced:text.includes('🤖')?1:0});
     }
     case 'submit':
      assert.equal(headers['content-type'],'application/x-www-form-urlencoded');
      sent.push(Object.fromEntries(new URLSearchParams(req.postData())));
      if(submitError==='dropped')return route.abort();
      if(submitError)return json({ok:false,err:submitError},400);
      return json({ok:true,trial:true});
     default:throw new Error('Unexpected API');
    }
   }catch(error){
    errors.push(error.message);
    await route.abort();
   }
  });
  const noOverflow=async()=>assert.ok(await page.evaluate(()=>
   document.documentElement.scrollWidth<=document.documentElement.clientWidth));
  const home=async()=>{
   await page.waitForSelector('#home');
   await page.waitForSelector('#cloudTab:enabled');
   assert.equal(polls,0);
   assert.ok(!await page.locator('#code').count());
   await noOverflow();
  };
  const wifi=async()=>{
   await page.click('#wifiTab');
   await page.waitForSelector('#nets button');
   await page.waitForSelector('#scan:enabled');
  };
  const localTab=async()=>{await page.click('#nearTab');await page.waitForSelector('#compose')};
  await page.goto(base+'/');
  await home();
  assert.equal(claims,1);
  assert.equal(lists,1);assert.equal(scans,0);assert.equal(sent.length,0);
  assert.match(await page.textContent('#home'),/未加密/);
  assert.match(await page.textContent('#cloudState'),/已绑定 LED002/);
  assert.match(await page.textContent('#wifiState'),/已保存/);
  assert.match(await page.textContent('#reason'),/密码/);
  stampError='invalid_time';
  await page.click('#sync');await page.waitForSelector('#error:not(:empty)');
  assert.match(await page.textContent('#error'),/日期/);
  stampError='';
  await page.click('#sync');await page.waitForFunction(()=>document.getElementById('syncNote').textContent.includes('北京时间'));
  assert.equal(clockWrites,2);
  await page.click('#cloudTab');
  assert.equal(await page.isVisible('#network'),false);
  assert.equal(await page.isVisible('#cloud'),true);
  assert.equal(await page.inputValue('#topic'),topic);
  assert.equal(await page.inputValue('#host'),host);
  assert.ok(await page.isVisible('#host'));
  assert.equal(await page.inputValue('#uid'),'');
  assert.equal(await page.getAttribute('#uid','type'),'password');
  assert.match(await page.textContent('#cloudProfile'),/开启热点前.*已连接并订阅/);
  assert.match(await page.textContent('#cloudProfile'),/暂停接收/);
  assert.ok(!await page.isVisible('#cloudProblem'));
  await page.fill('#topic','OtherScreen');await page.fill('#host','bemfa.com');
  assert.ok((await page.textContent('#savedTopic')).includes(topic));
  assert.equal(await page.textContent('#savedHost'),host);
  await page.fill('#uid',uid);
  await page.click('#back');await home();await page.click('#cloudTab');
  assert.equal(await page.inputValue('#uid'),'');
  assert.equal(await page.inputValue('#topic'),topic);
  assert.equal(await page.inputValue('#host'),host);
  await noOverflow();
  await page.fill('#uid',uid);
  await page.click('#save');await page.waitForSelector('#done');
  assert.deepEqual(sent.pop(),{uid,topic,host});
  assert.equal(await page.inputValue('#uid'),'');
  assert.equal(await page.inputValue('#topic'),'');
  assert.equal(await page.inputValue('#host'),'');
  assert.ok(!(await page.textContent('#settings')).includes(topic));
  assert.ok(!(await page.textContent('#settings')).includes(host));
  assert.equal(scans,0);
  grant=0;await page.click('#again');await page.waitForSelector('#claim');
  assert.match(await page.textContent('#error'),/失效/);
  cloud_error='subscribe_failed';
  grant=2;await page.click('#claim');await home();
  await page.click('#cloudTab');
  assert.match(await page.textContent('#cloudProblem'),/订阅失败.*主题/);
  assert.match(await page.textContent('#savedTopic'),/LED002/);
  await page.click('#back');await home();
  await wifi();
  assert.equal(await page.locator('#nets button').count(),3);
  assert.equal(await page.locator('#nets img').count(),0);
  assert.match(await page.textContent('#bound'),/保留/);
  await noOverflow();
  await page.click('#nets button');
  assert.equal(await page.inputValue('#ssid'),name);
  await page.fill('#password','short');
  await page.click('#save');
  assert.match(await page.textContent('#passwordErr'),/8/);
  assert.equal(sent.length,0);
  await page.fill('#password',pass);
  await page.click('#reveal');
  assert.equal(await page.getAttribute('#password','type'),'text');
  await page.check('#bind');
  await page.fill('#topic','Draft2');await page.fill('#host','draft.bemfa.com');
  await page.click('#scan');
  await page.waitForSelector('#scan:enabled');
  assert.equal(scans,2);
  assert.equal(await page.inputValue('#topic'),'Draft2');
  assert.equal(await page.inputValue('#host'),'draft.bemfa.com');
  await page.uncheck('#bind');
  assert.equal(await page.inputValue('#ssid'),name);
  assert.equal(await page.inputValue('#password'),pass);
  submitError='busy';
  await page.click('#save');
  await page.waitForSelector('#error:not(:empty)');
  assert.equal(await page.inputValue('#password'),pass);
  submitError='';
  await page.click('#save');
  await page.waitForSelector('#done');
  assert.deepEqual(sent.at(-1),{ssid:name,password:pass});
  assert.equal(await page.inputValue('#password'),'');
  await noOverflow();
  bound=false;hasWifi=false;topic=host='';cloud_state='off';cloud_error='time_timeout';
  await page.click('#again');
  await page.setViewportSize({width:390,height:810});
  await home();
  await page.click('#cloudTab');
  assert.ok(await page.isVisible('#network'));
  assert.match(await page.textContent('#cloudProblem'),/校时超时/);
  assert.equal(await page.inputValue('#topic'),'');
  assert.equal(await page.inputValue('#host'),'mqtt.bemfa.com');
  assert.ok(await page.isVisible('#host'));
  await page.waitForSelector('#scan:enabled');
  await page.click('#back');await home();
  await wifi();
  await page.fill('#ssid','网'.repeat(11));
  await page.fill('#password',pass);
  await page.click('#save');
  assert.match(await page.textContent('#ssidErr'),/32/);
  const hidden='网'.repeat(10)+'11';
  await page.fill('#ssid',hidden);
  await page.check('#bind');
  await page.fill('#uid','abc');
  await page.click('#save');
  assert.match(await page.textContent('#uidErr'),/32/);
  await page.fill('#uid',uid);
  await page.click('#save');
  assert.match(await page.textContent('#topicErr'),/主题/);
  await page.fill('#topic','LED001');
  await page.fill('#host','outside.example');
  await page.click('#save');
  assert.match(await page.textContent('#hostErr'),/bemfa/);
  await page.fill('#host','test.bemfa.com');
  await noOverflow();
  submitError='dropped';
  await page.click('#save');
  await page.waitForSelector('#done');
  assert.match(await page.textContent('#outcome'),/未收到回执/);
  assert.deepEqual(sent.at(-1),{ssid:hidden,password:pass,uid,host:'test.bemfa.com',topic:'LED001'});
  assert.equal(await page.inputValue('#uid'),'');
  assert.equal(await page.inputValue('#password'),'');
  assert.equal(await page.evaluate(()=>localStorage.length+sessionStorage.length),0);
  assert.equal(page.url(),base+'/');
  assert.deepEqual(errors,[]);
  console.log('D1 portal PASS: session, clock, expiry, saved binding, server visibility, pre-AP state, failure reasons, Wi-Fi-only, combined, scan while editing, validation, retry, lost acknowledgement, no browser persistence.');
  // Load the font only in the editor.
  assert.equal(fontReads,0);
  const local=async()=>{
   await page.click('#begin');await home();await localTab();
   await page.waitForSelector('#publish:enabled');
  };
  const setRange=async(id,value)=>page.locator('#'+id).evaluate((el,v)=>{
   el.value=String(v);el.dispatchEvent(new Event('input'));
  },value);
  const pixels=async()=>page.evaluate(()=>{
   const canvas=document.getElementById('screen'),data=canvas.getContext('2d').getImageData(0,0,576,192).data;
   const cols=[];
   for(let x=0;x<48;x++){
    let column=0;
    for(let y=0;y<16;y++)if(data[((12*y+6)*576+12*x+6)*4]>128)column|=1<<y;
    cols.push(column);
   }
   return cols;
  });
  const resetMessage=async value=>{await page.fill('#message',value)};
  await page.click('#again');
  await page.setViewportSize({width:320,height:690});
  reason='';bound=true;malformed=true;
  await home();await localTab();
  await page.waitForSelector('#retryPlay');
  assert.ok(await page.isDisabled('#publish'));
  malformed=false;
  await page.click('#retryPlay');
  await page.waitForSelector('#publish:enabled');
  await noOverflow();
  assert.equal(await page.inputValue('#message'),'');
  assert.equal(await page.inputValue('#bright'),'6');
  assert.equal(await page.inputValue('#speed'),'45');
  assert.match(await page.textContent('#publish'),/设置/);
  assert.ok(await page.isVisible('#compose'));
  await page.click('#sample');
  assert.equal(await page.inputValue('#message'),'欢迎');
  assert.match(await page.textContent('#previewLabel'),/居中/);
  const sample=await pixels();
  assert.equal(sample.reduce((n,col)=>n+col.toString(2).replaceAll('0','').length,0),117);
  assert.ok(sample.slice(0,8).concat(sample.slice(-8)).every(v=>!v));
  await page.check('#force');
  await page.click('#freeze');
  // Exercise actual canvas drawing, including the completely empty interval.
  for(const direction of ['left','right']){
   if(direction==='right'){await page.click('#right');await page.click('#freeze')}
   for(const step of [0,17,40,79,80,81,82,83,84,85,86]){
    await page.evaluate(v=>draw(v),step);
    const expected=new Array(48).fill(0);
    for(let i=0;i<32;i++){
     const x=direction==='left'?47+i-step%85:i-31+step%85;
     if(x>=0&&x<48)expected[x]=sample[i+8];
    }
    assert.deepEqual(await pixels(),expected);
   }
  }
  await page.uncheck('#force');
  await resetMessage('欢迎您');
  assert.match(await page.textContent('#previewLabel'),/居中/);
  await page.click('#longSample');
  assert.match(await page.textContent('#previewLabel'),/右滚/);
  await noOverflow();
  for(const invalid of [' ','\u3000','a\nb','a\tb','🤖','中'.repeat(342),'X'.repeat(1025)]){
   await resetMessage(invalid);
   assert.ok(await page.isDisabled('#preview'));
   assert.ok(await page.isDisabled('#publish'));
   assert.ok(await page.textContent('#warning'));
  }
  const full='字'.repeat(341)+'A';
  await resetMessage(full);
  assert.match(await page.textContent('#counter'),/^1024 \/ 1024/);
  await setRange('bright',1);await setRange('speed',120);
  await page.check('#force');
  assert.equal(display.length,0);
  await page.click('#preview');
  await page.waitForSelector('#restore');
  assert.deepEqual(display.at(-1),{op:'preview',text:full,settings:[1,120,1,1]});
  await setRange('bright',3);
  assert.match(await page.textContent('#receipt'),/上一次/);
  assert.equal(display.length,1);
  await page.click('#back');await home();await wifi();
  assert.equal(restoreCount,1);
  await page.click('#back');await home();await localTab();
  assert.equal(await page.inputValue('#message'),full);
  assert.equal(await page.inputValue('#bright'),'6');
  assert.equal(await page.inputValue('#speed'),'45');
  assert.equal(fontReads,2);
  await page.setViewportSize({width:390,height:810});
  await resetMessage('欢迎🤖');
  assert.match(await page.textContent('#warning'),/1 个/);
  writeError='power_denied';
  await page.click('#preview');
  await page.waitForSelector('#receipt.bad');
  assert.match(await page.textContent('#receipt'),/供电/);
  writeError='';
  await page.click('#preview');
  await page.waitForSelector('#restore');
  assert.match(await page.textContent('#receipt'),/替换/);
  await page.click('#restore');
  await page.waitForSelector('#restore',{state:'hidden'});
  assert.equal(restoreCount,2);
  await noOverflow();
  await page.click('#clearText');
  await setRange('bright',8);await setRange('speed',30);
  await page.click('#preview');
  await page.waitForSelector('#restore');
  assert.deepEqual(display.at(-1),{op:'preview',text:'',settings:[8,30,0,0]});
  writeError='save_failed';
  await page.click('#publish');await page.waitForSelector('#receipt.bad');
  assert.match(await page.textContent('#receipt'),/未能保存/);
  writeError='';
  await page.click('#publish');await page.waitForSelector('#closed');
  assert.deepEqual(display.at(-1),{op:'save',text:'',settings:[8,30,0,0]});
  assert.match(await page.textContent('#result'),/保留原文/);
  await local();
  await resetMessage(unsafe);await page.click('#right');
  assert.equal(await page.locator('#compose img').count(),0);
  const before=display.length;
  await page.evaluate(()=>{const save=document.getElementById('publish');save.click();save.click()});
  await page.waitForSelector('#closed');
  assert.deepEqual(display.at(-1),{op:'save',text:unsafe,settings:[6,45,1,0]});
  assert.equal(display.length,before+1);
  assert.equal(await page.inputValue('#message'),'');
  await local();
  await page.click('#back');await home();await page.click('#exit');await page.waitForSelector('#closed');
  assert.equal(exitCount,1);
  await local();
  writeError='dropped';await page.click('#sample');await page.click('#publish');
  await page.waitForSelector('#closed');
  assert.match(await page.textContent('#result'),/未收到/);
  await local();
  writeError='unauthorized';await page.click('#longSample');await page.click('#preview');
  await page.waitForSelector('#start');
  assert.match(await page.textContent('#error'),/失效/);
  assert.equal(await page.inputValue('#message'),'');
  assert.equal(await page.evaluate(()=>localStorage.length+sessionStorage.length),0);
  // An in-flight font fetch must not block the Wi-Fi form or prevent a retry.
  let releaseFont;
  fontHold=new Promise(resolve=>{releaseFont=resolve});
  const priorReads=fontReads;
  await page.click('#claim');await home();await localTab();
  const started=Date.now();
  while(fontReads===priorReads&&Date.now()-started<2000)await page.waitForTimeout(10);
  assert.equal(fontReads,priorReads+1);
  await page.click('#back');await home();await wifi();await page.click('#nets button');
  await page.fill('#password',pass);
  submitError='busy';
  await page.click('#save');await page.waitForSelector('#error:not(:empty)');
  releaseFont();fontHold=null;
  await page.click('#back');await home();await localTab();await page.waitForSelector('#publish:enabled');
  assert.equal(fontReads,priorReads+2);
  assert.equal(await page.inputValue('#message'),'');
  await page.click('#back');await home();
  assert.equal(await page.inputValue('#password'),'');
  await page.evaluate(()=>dispatchEvent(new PageTransitionEvent('pagehide')));
  await page.waitForSelector('#start');
  await page.waitForTimeout(200);
  assert.equal(cancels,1);
  assert.deepEqual(errors,[]);
  console.log('D1 nearby PASS: auth, retry, 320/390px, real font, center/scroll/gap, UTF-8 boundaries, replacement, binary payloads, preview/restore, settings-only, save failure and retry, duplicate tap, exit and expiry.');
 }finally{await browser.close()}
}
run().catch(error=>{console.error(error);process.exitCode=1});

