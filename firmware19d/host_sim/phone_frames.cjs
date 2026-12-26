'use strict';
const fs=require('fs'),path=require('path'),os=require('os'),assert=require('assert/strict'),cp=require('child_process');
const {chromium}=require(require.resolve('playwright',{paths:[__dirname,path.join(os.homedir(),'.cache/codex-runtimes/codex-primary-runtime/dependencies/node')]}));
// Use the embedded page and real glyphs. Only radio, clock, persistence,
 // GPIO and the HTTP transport/authorization are simulated. Run via phone_frames.py.
const fw=path.resolve(__dirname,'../main'),matrix=fs.readFileSync(path.resolve(__dirname,'../font/matrix16.bin'));
const html=fs.readFileSync(path.join(fw,'web/setup.html'));
const csp=fs.readFileSync(path.join(fw,'d1_web.c'),'utf8').match(/"Content-Security-Policy",\s*"([^"]+)"/)[1];
const origin='http://127.0.0.1:19374',token='d'.repeat(32),cwd=path.resolve(process.argv[2]);
const grant=JSON.parse(process.argv[3]),resume=JSON.parse(process.argv[4]);
function run(...list){
 let input=['原文',...grant,...list,''].join('\n');
 const r=cp.spawnSync(path.join(cwd,'host.exe'),['--restore'],{encoding:'utf8',input,cwd,maxBuffer:32*1024*1024});
 assert.equal(r.status,0,r.stderr);
 const dat=r.stdout.trim().split(/\r?\n/).filter(Boolean).slice(grant.length+1).map(x=>JSON.parse(x.slice(1)));
 assert.equal(dat.length,list.length);
 return dat;
}
async function test(){
 const executablePath=[process.env.D1_BROWSER,chromium.executablePath(),
   'C:/Program Files/Google/Chrome/Application/chrome.exe',
   'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe',
   '/usr/bin/chromium','/usr/bin/google-chrome'].find(s=>s&&fs.existsSync(s));
 const browser=await chromium.launch({headless:true,executablePath});
 const rows=[];let failures=[];
 try{
  for (const [msg,bright,speed,right,force] of [['欢迎',8,30,0,0],['AB汉',1,31,1,1],['AI时代',8,30,0,0],['ai时代',4,45,0,0],['0123456789',6,75,1,0],['AbGjqy',7,60,0,1],['123456',3,45,0,1],['欢迎您',7,60,0,0],['欢迎您进入AI时代',5,60,0,0],['云😀端AI',6,119,1,0],['欢迎',4,120,1,1],['A'.repeat(1024),2,120,0,0],['',4,45,1,1]]){
   const page=await browser.newPage({viewport:{width:390,height:800},isMobile:true,hasTouch:true,serviceWorkers:'block'});
   page.setDefaultTimeout(6000);
   let packet,commit;
   page.on('pageerror',e=>failures.push(e.message));
   await page.route('**/*',async route=>{
    try{
     const req=route.request(),u=new URL(req.url());assert.equal(u.origin,origin);
     const json=(v)=>route.fulfill({json:v});
     if(u.pathname==='/')return route.fulfill({contentType:'text/html; charset=UTF-8',headers:{'Content-Security-Policy':csp},body:html});
     if(u.pathname==='/favicon.ico')return route.fulfill({status:204});
     const op=u.pathname.slice(7);
     if(op==='claim')return json({ok:true,token,auth:2});
     assert.equal(req.headers().authorization,'Bearer '+token);
     
     if(op==='list')return json({ok:true,bound:true,has_wifi:true,busy:false,reason:'',nets:[]});
     if(op==='play')return json(run(':panel phone play')[0]);
     if(op==='font')return route.fulfill({contentType:'application/octet-stream',body:matrix});
     assert.ok(['save','preview'].includes(op));
     const buf=req.postDataBuffer();
     assert.deepEqual([...buf.subarray(0,4)],[bright,speed,right,force]);
     assert.equal(buf.subarray(4).toString('utf8'),msg);
     const cmd=':panel phone '+op+' '+buf.toString('hex');
     if(op==='preview')packet=cmd;
     else commit=cmd;
     const [result]=run(cmd);
     assert.equal(result.ok,true,result.err);
     return json({ok:true,replaced:result.data.replaced});
    } catch(e){failures.push(e.message);await route.abort()}
   });
   await page.goto(origin+'/');await page.click('#nearTab');await page.waitForSelector('#publish:enabled');
   await page.fill('#message',msg);
   for(const [id,value] of [['bright',bright],['speed',speed]])await page.locator('#'+id).evaluate((el,v)=>{el.value=v;el.dispatchEvent(new Event('input'))},value);
   await page.click(right?'#right':'#left');
   if(force)await page.check('#force');
   await page.click('#preview');await page.waitForSelector('#restore:visible');
   let frames=0;
   if(msg){
    const times=Array.from({length:119},(_,i)=>i*27);
    const expected=await page.evaluate(times=>{
      cancelAnimationFrame(frame);
      const el=document.getElementById('screen'),ctx2=el.getContext('2d');
      return times.map(ms=>{
        draw(Math.floor(ms*Number(document.getElementById('speed').value)/1000));
        const pix=ctx2.getImageData(0,0,576,192).data;
        const ar=new Uint8Array(96);
        for(let y=0;y<16;y++)for(let x=0;x<48;x++) if(pix[((y*12+6)*576+x*12+6)*4]>60)ar[y*6+(x>>3)]|=128>>(x%8);
        return Array.from(ar).map(v=>v.toString(16).padStart(2,'0')).join('');
      })
    },times);
    const out=run(packet,...times.flatMap((ms,i)=>[':tick '+(i?27:0),'fb']));
    for(let i=0;i<times.length;i++){
      assert.equal(out[i*2+1].data.display.bright,bright);
      assert.equal(out[i*2+2].data.hex,expected[i],'frame mismatch case '+(rows.length+1)+' step '+i);
      frames++;
    }
   }
   await page.click('#publish');await page.waitForSelector('#closed:visible');
   const result=run(packet,commit,...resume,':stats');
   const stats=result.at(-1).data,disp=result.at(-2).data.display;
   assert.ok(stats.exits===1&&stats.writes===1);
   assert.deepEqual([disp.bright,disp.speed,disp.dir,disp.force],[bright,speed,right?'right':'left',!!force]);
   assert.equal(stats.phone,!!msg);
   if(!msg)assert.equal(stats.stored_bytes,6);
   rows.push({bytes:Buffer.byteLength(msg),bright,speed,right,force,frames,writes:stats.writes});
   console.log('PASS',rows.length,frames,stats.stored_bytes);
   await page.close();
  }
  assert.deepEqual(failures,[]);
  console.log('PASS',rows.length,'scenes,',rows.reduce((sum,r)=>sum+r.frames,0),'matching frames')
 }finally{if(failures.length)console.error(failures);await browser.close()}
}
test().catch(e=>{console.error(e);process.exitCode=1})
