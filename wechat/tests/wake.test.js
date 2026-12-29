'use strict'
const test = require('node:test')
const assert = require('node:assert/strict')
const {EventEmitter} = require('node:events')
const {makeWake} = require('../mailbox/wake')

function simulate(t, run, uid='0'.repeat(32)) {
  const old=process.env.D1_BEMFA_UID
  t.after(()=>{
    if (old===undefined) delete process.env.D1_BEMFA_UID
    else process.env.D1_BEMFA_UID=old
  })
  process.env.D1_BEMFA_UID=uid
  const sent=[]
  let closed=false
  const wake=makeWake({timeout:40,request:(url, options, receive)=>{
    const req=new EventEmitter()
    req.destroy=()=>{closed=true;req.emit('error',Error('closed'))}
    req.end=body=>{
      sent.push({url,options,body})
      const reply=(statusCode,text)=>{
        const res=Object.assign(new EventEmitter(),{statusCode})
        receive(res)
        res.emit('data',Buffer.from(text.slice(0,3)))
        res.emit('data',Buffer.from(text.slice(3)))
        res.emit('end')
      }
      run({req,receive,reply})
    }
    return req
  }})
  return {wake,sent,closed:()=>closed}
}

test('no credentials or no registered topic never initiates a wake request',async t=>{
  const {wake,sent}=simulate(t,()=>{},'')
  assert.equal(await wake({topic:'PANEL01'}),'disabled')
  process.env.D1_BEMFA_UID='bad'
  assert.equal(await wake({topic:'PANEL01'}),'failed')
  assert.equal(await wake({}),'disabled')
  process.env.D1_BEMFA_UID='0'.repeat(32)
  assert.equal(await wake({topic:'not/a/topic'}),'failed')
  assert.deepEqual(sent,[])
})
test('only the fixed wake signal goes to the registered topic, never display content or joined users',async t=>{
  const {wake,sent}=simulate(t,({reply})=>reply(200,'{"code":0,"message":"OK"}'))
  assert.equal(await wake({topic:'PANEL01',others:'ignore',screen:'ignore'}),'accepted')
  assert.equal(sent.length,1)
  const [{url,options,body}]=sent
  assert.equal(url,'https://apis.bemfa.com/va/postJsonMsg')
  assert.equal(options.method,'POST')
  assert.equal(options.headers['Content-Length'],Buffer.byteLength(body))
  assert.deepEqual(JSON.parse(body),{uid:'0'.repeat(32),topic:'PANEL01',type:1,msg:'D1.MAIL.SYNC'})
})
test('provider failure, HTTP error, invalid JSON, early close and timeout stay distinct from delivery',async t=>{
  const cases=[
    ({reply})=>reply(200,'{"code":40004}'),
    ({reply})=>reply(503,'{"code":0}'),
    ({reply})=>reply(200,'bad'),
    ({reply})=>reply(200,'{"code":0}'+' '.repeat(5000)),
    ({req})=>req.emit('error',Error('network')),
    ({receive})=>{const res=new EventEmitter();receive(res);res.emit('aborted')},
    ()=>{}
  ]
  for(const run of cases) {
    const mock=simulate(t,run)
    assert.equal(await mock.wake({topic:'PANEL01'}),'failed')
    if(run===cases.at(-1)) assert.equal(mock.closed(),true)
  }
})
