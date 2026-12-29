'use strict'

const test = require('node:test')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')
const os = require('node:os')
const crypto = require('node:crypto')
const {build} = require('../mailbox/package.cjs')
const {mailbox,fresh,JOIN_MS} = require('../mailbox/service')
const {service} = require('../uniCloud-alipay/cloudfunctions/d1-check/service')
const tokens = Array.from({length:20},()=>crypto.randomBytes(32).toString('hex'))
const records = tokens.map((s,i)=>({id:'PANEL'+String(i+1).padStart(2,'0'),
  hash:crypto.createHash('sha256').update(s).digest('hex')}))
const hw = (action='sync',ticket='0123456789abcdef',seq=0,flags=0)=>({action,ticket,seq,flags})
const send = (member,text,k)=>({action:'display',...member,text,requestId:String(k).padStart(16,'0')})
const memberOf = ({id,binding})=>({id,binding})
const create = () => {
  let t=10000000, row={version:0,state:fresh()}
  const store = {
    async read() {return structuredClone(row)},
    async save(v,state) {
      if (row.version!==v) return false
      row={version:v+1,state:structuredClone(state)}
      return true
    }
  }
  const run=mailbox({records,store,now:()=>t,validText:()=>true,
    authenticate:async auth=>({uid:auth.repeat(31),until:t+1000}),
    wake:async()=>{throw Error('offline wake')}})
  const device=(n=0,body=hw())=>run(body,'Bearer '+tokens[n])
  const pair=async(n=0,ticket)=>{
    const res=await device(n,hw('pair',ticket))
    assert.match(res.text,/^P [0-9]{6} 120$/)
    return res.text.split(' ')[1]
  }
  const bind=(uid,code)=>run({action:'bind',code},uid)
  return {run,device,pair,bind,advance:ms=>{t+=ms},snapshot:()=>row.state}
}

test('hourly and legacy boards have independent presence windows; phone reads never extend them',async()=>{
  const {device,pair,bind,advance,run}=create()
  for (const n of [0,1]) await bind('a',await pair(n))
  const recent=async()=> (await run({action:'list'},'a')).data.devices.map(d=>d.online)
  const notice={...hw(),idleMinutes:60}
  assert.equal((await device(0,notice)).status,200)
  assert.deepEqual(await recent(),[true,true])
  advance(16*60000)
  assert.deepEqual(await recent(),[true,false])
  for (const invalid of [0,'60',null,15,120]) {
    assert.equal((await device(0,{...hw(),idleMinutes:invalid})).status,400)
  }
  advance(44*60000)
  assert.deepEqual(await recent(),[true,false])
  advance(60000)
  assert.deepEqual(await recent(),[false,false])
  await device(0,notice)
  assert.deepEqual(await recent(),[true,false])
  await device(0,hw())
  advance(16*60000)
  assert.deepEqual(await recent(),[false,false])
})

test('20 devices are invisible until invited, one code can be redeemed once even in parallel',async()=>{
  const {pair,bind,run,snapshot}=create()
  const codes=[]
  for(let i=0;i<20;i++) codes.push(await pair(i))
  assert.equal(new Set(codes).size,20)
  assert.deepEqual((await run({action:'list'},'a')).data.devices,[])
  assert.equal((await run({action:'bind',id:'PANEL01',code:codes[0]},'a')).status,400)
  assert.equal((await run(hw('pair'),'a')).status,401)
  assert.equal(Object.keys(snapshot().reserved).length,20)
  assert.ok(!JSON.stringify(snapshot()).includes('"code":'))
  const both=await Promise.all([bind('a',codes[0]),bind('b',codes[0])])
  assert.deepEqual(both.map(r=>r.status).sort(),[200,403])
  const winner=both[0].status===200?'a':'b'
  const a=(await run({action:'list'},winner)).data.devices
  assert.deepEqual(a.map(d=>d.id),['PANEL01'])
  assert.equal((await bind(winner,codes[19])).status,200)
  assert.equal((await run({action:'list'},winner)).data.devices.length,2)
})

test('replacement, delayed cancel, expiration, attempt cooldown and fresh code',async()=>{
  const {device,pair,bind,advance}=create()
  const first=await pair()
  const next=await pair(0,'1123456789abcdef')
  assert.notEqual(first,next)
  await device(0,hw('cancel'))
  assert.equal((await bind('a',first)).status,403)
  assert.equal((await bind('a',next)).status,200)
  const code=await pair()
  await device(0,hw('cancel'))
  assert.equal((await bind('b',code)).status,403)
  const timeout=await pair()
  advance(JOIN_MS)
  for(let n=0;n<5;n++) assert.equal((await bind('b',timeout)).status,n===4?429:403)
  assert.equal((await bind('b',await pair())).status,429)
  advance(JOIN_MS)
  assert.equal((await bind('b',await pair())).status,200)
})

test('concurrent messages follow storage commit order, stale receipts and retries cannot replace a newer send',async()=>{
  const {run,bind,pair,device}=create()
  const a=memberOf((await bind('a',await pair())).data.device)
  const b=memberOf((await bind('b',await pair())).data.device)
  const both=await Promise.all([run(send(a,'AAA',1),'a'),run(send(b,'BBB',2),'b')])
  assert.deepEqual(both.map(x=>x.data.device.seq).sort(),[1,2])
  assert.ok(both.every(r=>r.data.wake==='failed' && !r.data.device.received))
  const win=both.find(x=>x.data.device.seq===2).data.device
  assert.equal((await device(0,hw('sync','',1,7))).text,'M 0 2\n'+win.screen)
  const read=async()=> (await run({action:'read',...a},'a')).data.device
  assert.equal((await read()).received,false)
  await device(0,hw('sync','',2,5))
  assert.equal((await read()).shown,false)
  await device(0,hw('sync','',2,3))
  assert.equal((await read()).shown,true)
  assert.equal((await read()).saved,true)
  assert.equal((await device()).text,'N 0')
  const uncertain=send(a,'ABC',3)
  assert.equal((await run(uncertain,'a')).data.device.seq,3)
  assert.equal((await run(uncertain,'a')).data.device.seq,3)
  assert.equal((await run({...uncertain,text:'DEF'},'a')).data.error,'id_conflict')
  for(let i=4;i<=40;i++) assert.equal((await run(send(b,'B'+i,i),'b')).status,200)
  assert.equal((await run(uncertain,'a')).data.error,'superseded')
  assert.equal((await read()).screen,'B40')
  assert.equal((await device(0,hw('sync','',2,7))).text,'M 0 40\nB40')
  assert.equal((await device(0,hw('sync','',41,7))).status,409)
})

test('leaving is local to the member, rejoin gets a fresh binding, final exit removes shared text',async()=>{
  const {run,bind,pair,device}=create()
  const a=memberOf((await bind('a',await pair())).data.device)
  const b=memberOf((await bind('b',await pair())).data.device)
  assert.equal((await run(send(a,'first',1),'a')).status,200)
  for(const action of ['read','unbind','display']) assert.equal((await run({action,...a},'c')).status,403)
  assert.equal((await run({action:'unbind',...a},'a')).status,200)
  assert.equal((await run(send(a,'stale',2),'a')).status,403)
  const left=(await run({action:'read',...b},'b')).data.device
  assert.equal(left.members,1)
  assert.equal(left.screen,'first')
  await run({action:'unbind',...b},'b')
  assert.equal((await device()).text,'N 0')
  const again=(await bind('a',await pair())).data.device
  assert.notEqual(again.binding,a.binding)
  assert.equal(again.screen,'')
  assert.equal((await run(send(a,'stale',2),'a')).status,403)
  assert.equal((await run(send(memberOf(again),'new',3),'a')).data.device.seq,2)
})

test('packaged HTTP entry, login adapter, font and device protocol communicate with no external network',async t=>{
  const tmp=fs.mkdtempSync(path.join(os.tmpdir(),'d1-mail-'))
  t.after(()=>{delete global.uniCloud;fs.rmSync(tmp,{recursive:true,force:true})})
  const fn=build(tmp,records)
  const {main}=require(path.join(fn,'index.js'))
  const mini=path.join(tmp,'client/mini')
  fs.copyFileSync(require.resolve('../mini/matrix'),path.join(mini,'matrix.js'))
  const {layout,frame}=require(path.join(mini,'matrix.js'))
  assert.equal(layout('欢迎AI').width,48)
  assert.deepEqual(frame(layout('欢迎')).map(r=>r.length),Array(16).fill(48))
  assert.ok(frame(layout('欢迎')).some(r=>r.includes('1')))
  assert.equal(layout('A😀').text,'A?')
  assert.notDeepEqual(frame(layout('欢迎AI!')),frame(layout('欢迎AI!'),10))
  const sessions=new Map()
  const login=service({appId:'local',exchange:async s=>'local-test-'+s,
    store:{cleanup:async()=>{},put:async(k,v)=>sessions.set(k,v)}})
  const auth=async code=>(await login({action:'login',code})).data.token
  const a=await auth('A'),b=await auth('B')
  let row
  const collection=name=>{
    if(name==='d1-20b1-test') return {doc:k=>({get:async()=>({data:[sessions.get(k)]})})}
    assert.equal(name,'d1-mailbox')
    return {doc:k=>({get:async()=>({data:row && row._id===k?[structuredClone(row)]:[]})}),
      add:async x=>{row=structuredClone(x)},
      where:q=>({update:async change=>{
        if(q._id!==row._id || q.version!==row.version) return {updated:0}
        Object.assign(row,change)
        return {updated:1}
      }})}
  }
  global.uniCloud={database:()=>({collection})}
  const call=async(key,body,status=200)=>{
    const res=await main({httpMethod:'POST',headers:{Authorization:'Bearer '+key,
      'Content-Type':'application/json; charset=UTF-8'},body:JSON.stringify(body)},{SOURCE:'http'})
    assert.equal(res.statusCode,status)
    assert.equal(res.headers['Cache-Control'],'no-store')
    return res.headers['Content-Type'].startsWith('text/plain')?res.body:JSON.parse(res.body)
  }
  await call(a,hw('pair'),401)
  await call(tokens[0],{action:'list'},401)
  const join=async key=>{
    const code=(await call(tokens[0],{...hw('pair'),idleMinutes:60})).split(' ')[1]
    return memberOf((await call(key,{action:'bind',code})).device)
  }
  const one=await join(a),two=await join(b)
  await call(a,send(one,'not printable\n',1),400)
  await call(a,send(one,'😀',1),400)
  await call(a,send(one,'A'.repeat(1025),1),400)
  const queued=await call(a,send(one,'A'.repeat(1024),1))
  assert.equal(queued.wake,'disabled')
  assert.equal(queued.device.received,false)
  assert.equal((await call(tokens[0],hw())).length,1030)
  await call(b,send(two,'欢迎AI',2))
  assert.equal(await call(tokens[0],hw()),'M 0 2\n欢迎AI')
  assert.equal(await call(tokens[0],hw('sync','',2,7)),'N 0')
  const final=await call(a,{action:'read',...one})
  assert.equal(final.device.saved,true)
  assert.equal(final.device.screen,'欢迎AI')
  // Drive two independent copies of the actual page through its own wx.request
  // adapter, including config, login, bind, preview, display, receipt and exit.
  const vm=require('node:vm')
  function handset(identity) {
    const waiting=[]
    let page
    const wx={
      login:opts=>opts.success({code:identity}),
      getStorageSync:()=>'', showModal:opts=>opts.success({confirm:true}),
      request:opts=>{waiting.push(opts);return {abort(){}}}
    }
    const endpoint='https://local.invalid/d1/check'
    const devicesEndpoint='https://local.invalid/d1/device'
    vm.runInNewContext(fs.readFileSync(require.resolve('../mini/pages/mailbox/index'),'utf8'),{
      wx,Page:p=>{page=p},setTimeout:()=>1,clearTimeout:()=>{},
      require:name=>name==='../../config'?{endpoint,devicesEndpoint}:require(path.join(mini,'matrix.js'))
    })
    page.setData=(patch,then)=>{Object.assign(page.data,patch);if(then)then()}
    async function flush() {
      while(waiting.length) {
        const {url,header,data,success}=waiting.shift()
        if(url===endpoint) {
          const r=await login(data)
          success({statusCode:r.status,data:r.data})
        } else {
          assert.equal(url,devicesEndpoint)
          const r=await main({httpMethod:'POST',headers:header,body:JSON.stringify(data)},{SOURCE:'http'})
          success({statusCode:r.statusCode,data:JSON.parse(r.body)})
        }
      }
      assert.equal(page.data.problem,false,page.data.notice)
    }
    return {page,flush}
  }
  const alpha=handset('first-page'),beta=handset('second-page')
  for(const {page,flush} of [alpha,beta]) {
    page.login()
    await flush()
    assert.equal(page.data.mine.length,0)
    const code=(await call(tokens[19],hw('pair'))).split(' ')[1]
    page.editCode({detail:{value:code}})
    page.join()
    await flush()
    assert.equal(page.data.active.id,'PANEL20')
  }
  for(const [phone,text] of [[alpha,'你好甲'],[beta,'你好乙']]) {
    phone.page.editDraft({detail:{value:text}})
    assert.equal(phone.page.data.preview,text)
    phone.page.display()
    await phone.flush()
  }
  assert.equal(await call(tokens[19],hw()),'M 0 2\n你好乙')
  await call(tokens[19],hw('sync','',2,7))
  alpha.page.read()
  await alpha.flush()
  assert.equal(alpha.page.data.active.screen,'你好乙')
  assert.equal(alpha.page.data.active.shown,true)
  alpha.page.leave()
  await alpha.flush()
  assert.equal(alpha.page.data.mine.length,0)
  beta.page.refresh()
  await beta.flush()
  assert.equal(beta.page.data.active.members,1)
  assert.equal(beta.page.data.active.screen,'你好乙')

  for(const s of sessions.values()) s.until=1
  await call(a,{action:'list'},401)
  assert.equal((await main({},{})).error,'http_only')
})
