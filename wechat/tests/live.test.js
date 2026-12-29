'use strict'

const { test } = require('node:test')
const assert = require('node:assert/strict')
const { randomBytes, createHash } = require('node:crypto')
const { makeLive, TABLE } = require('../live/handler')
const core = require('../live/shared')
const { service, authenticate } = require('../uniCloud-alipay/cloudfunctions/d1-check/service')
const [x, y] = core.IDS
const list = { action: 'list' }
const check = id => ({ action: 'check', id })
const bind = code => ({ action: 'bind', code })
const op = (action, { id, binding }) => ({ action, id, binding })
const write = (device, text) => ({ ...op('display', device), text })

function error(response, status = 403, reason = 'forbidden') {
  assert.deepEqual(response, { status, data: { ok: false, error: reason } })
}

function ok(response) {
  assert.equal(response.status, 200)
  assert.equal(response.data.ok, true)
  return response.data
}

// Read detached documents; a conditional write must still match the latest committed version.
function memory() {
  const tables = { 'd1-20b3-shared': new Map(), 'd1-20b1-test': new Map() }
  const fault = {}
  const db = {
    collection(name) {
      const rows = tables[name]
      assert.ok(rows)
      return {
        async add(row) {
          if (rows.has(row._id)) throw Error('duplicate')
          rows.set(row._id, structuredClone(row))
          return { id: row._id }
        },
        doc(id) {
          return { async get() {
            if (fault.read) throw Error('private db detail')
            return { data: rows.has(id) ? [structuredClone(rows.get(id))] : [] }
          } }
        },
        where(query) {
          return { async update(patch) {
            assert.deepEqual(Object.keys(query).sort(), ['_id', 'run', 'version'])
            if (fault.write) return { updated: fault.write }
            const row = rows.get(query._id)
            if (!row || !Object.keys(query).every(k => row[k] === query[k])) return { updated: 0 }
            assert.equal(patch.version, row.version + 1)
            Object.assign(row, structuredClone(patch))
            return { updated: 1 }
          } }
        }
      }
    }
  }
  return { db, fault, rows: tables[TABLE] }
}

async function setup({ init = true, engine = core } = {}) {
  assert.equal(TABLE, 'd1-20b3-shared')
  const { db, fault, rows } = memory()
  let time = 1700000000000
  const now = () => time
  const key = randomBytes(32).toString('hex')
  const config = {
    run: '123abc456def', until: now() + 3600000,
    panelHash: createHash('sha256').update(key).digest('hex')
  }
  // A new route instance per call, including pair and its subsequent claim.
  const request = (token, body) => makeLive({ db, core: engine, config, authenticate, now })(body, token)
  const panel = body => request('Bearer ' + key, body)
  const login = service({
    appId: 'local-app', now,
    exchange: async code => ({ A: 'local-user-a', B: 'local-user-b' })[code],
    store: {
      cleanup() {},
      put: (id, row) => db.collection('d1-20b1-test').add({ _id: id, ...row, until: new Date(row.until) })
    }
  })
  async function phone(code) {
    const { token, ttl } = ok(await login({ action: 'login', code }))
    return Object.assign(body => request('Bearer ' + token, body), { ttl })
  }
  const pair = async id => ok(await panel({ action: 'pair', id }))
  const row = id => JSON.parse(rows.get('shared-' + config.run).state).screens.find(d => d.id === id)
  if (init) assert.equal(ok(await panel({ action: 'init' })).ready, true)
  return {
    panel, pair, phone, A: await phone('A'), B: await phone('B'), fault, row, now, config,
    advance(ms) { time += ms }, anonymous: body => request(undefined, body)
  }
}

const status = { action: 'status' }
const close = { action: 'close' }
const add = async (user, pair, id) => ok(await user(bind((await pair(id)).code))).device
const read = async (user, d) => ok(await user(op('read', d))).device
const drop = async (user, d) => ok(await user(op('unbind', d)))

test('B3: panel privileges and phone sessions are separate', async () => {
  const { anonymous, A, panel } = await setup({ init:false })
  for (const body of [{ action:'init' },status,{action:'pair',id:x},close]) {
    error(await anonymous(body), 401, 'unauthorized')
    error(await A(body), 401, 'unauthorized')
  }
  error(await panel(list), 401, 'unauthorized')
  error(await panel(status), 503, 'unavailable')
  ok(await panel({action:'init'}))
  ok(await panel({action:'init'}))
  error(await panel({action:'pair',id:'OTHER'}),400,'bad_request')
  assert.deepEqual(ok(await A(list)).devices, [])
})

test('B3: 20 screens, join by six digits only, no catalog or membership identities disclosed', async () => {
  const ids = Array.from({length:20}, (_,i) => 'SIM-' + String(i+1).padStart(2,'0'))
  const { A,B,pair,panel } = await setup({ engine:{ ...core, fresh:()=>core.fresh(ids) } })
  const codes = []
  for (const id of ids) codes.push((await pair(id)).code)
  assert.equal(new Set(codes).size, 20)
  assert.deepEqual(ok(await A(list)), { ok:true, devices:[] })
  const d = ok(await A(bind(codes[19]))).device
  assert.deepEqual(d, { id:'SIM-20', binding:1, screen:'', members:1 })
  assert.deepEqual(ok(await A(list)).devices,[d])
  assert.deepEqual(ok(await B(list)).devices,[])
  assert.equal(ok(await panel(status)).devices.length,20)
})

test('B3: independent screens deny all three actions until the other account joins',async () => {
  const {A,B,pair,row,panel} = await setup()
  const a = await add(A,pair,x)
  const b = await add(B,pair,y)
  ok(await A(write(a,'你好甲')))
  ok(await B(write(b,'你好乙')))
  for (const [u,d] of [[B,a],[A,b]]) {
    const before = row(d.id)
    for (const body of [op('read',d),write(d,'TEST'),op('unbind',d)]) error(await u(body))
    error(await u(check(d.id)))
    assert.deepEqual(row(d.id),{ ...before, checks:1 })
  }
  assert.deepEqual(ok(await panel(status)).devices.map(d=>d.screen),['你好甲','你好乙'])
  error(await A(check(x)),409,'unavailable_target')
})

test('B3: multiple writers, latest commit wins, second screen stays unchanged, exit only removes self',async () => {
  const {A,B,pair,panel,phone} = await setup()
  const a = await add(A,pair,x)
  const b2 = await add(B,pair,y)
  ok(await B(write(b2,'你好乙')))
  ok(await A(write(a,'你好甲')))
  const invite = await pair(x)
  error(await A(bind(invite.code)),409,'already_joined')
  const b = ok(await B(bind(invite.code))).device
  assert.equal(b.members,2)
  assert.equal(b.screen,'你好甲')
  assert.equal((await read(A,a)).members,2)
  ok(await B(write(b,'乙更新')))
  assert.equal((await read(A,a)).screen,'乙更新')
  ok(await A(write(a,'甲更新')))
  assert.equal((await read(B,b)).screen,'甲更新')
  assert.equal((await read(await phone('A'),a)).screen,'甲更新')
  assert.equal((await read(B,b2)).screen,'你好乙')
  error(await panel(close),409,'members_present')
  await drop(A,a)
  assert.deepEqual(ok(await A(list)).devices,[])
  error(await A(write(a,'退出后')))
  error(await A(check(x)))
  assert.deepEqual(await read(B,b),{...b,screen:'甲更新',members:1})
  ok(await B(write(b,'独立')))
  await drop(B,b)
  const next = await add(A,pair,x)
  assert.equal(next.screen,'')
  error(await A(write(a,'旧版本')))
  await drop(A,next)
  await drop(B,b2)
  ok(await panel(close))
  error(await panel({action:'init'}),410,'closed')
  error(await A(list),410,'closed')
})

test('B3: replacement, expiry, reuse, account-specific throttling',async () => {
  const {A,B,pair,advance} = await setup()
  const first = (await pair(x)).code
  const current = (await pair(x)).code
  error(await A(bind(first)))
  advance(core.TTL)
  error(await A(bind(current)))
  for (let i=0;i<3;i++) error(await A(bind(first)))
  error(await A(bind(first)),429,'rate_limited')
  const valid = (await pair(x)).code
  error(await A(bind(valid)),429,'rate_limited')
  ok(await B(bind(valid)))
  advance(core.TTL)
  error(await A(bind(valid)))
  await add(A,pair,x)
})

test('B3: concurrent code use grants exactly one membership, concurrent sends agree on the last commit',async () => {
  const {A,B,pair,row} = await setup()
  const code = (await pair(y)).code
  const results = await Promise.all([A(bind(code)),B(bind(code))])
  assert.deepEqual(results.map(r=>r.status).sort(),[200,403])
  const [first,second] = results[0].status===200 ? [A,B] : [B,A]
  const d = results.find(r=>r.status===200).data.device
  const e = await add(second,pair,y)
  const commits = []
  await Promise.all([[first,d,'甲'],[second,e,'乙']].map(async ([user,device,text])=>{
    ok(await user(write(device,text)))
    commits.push(text)
  }))
  assert.equal(row(y).screen,commits.at(-1))
  assert.equal((await read(first,d)).screen,(await read(second,e)).screen)
  assert.equal((await read(first,d)).members,2)
})

test('B3: stale session and deadline block new writes and malformed operations fail',async () => {
  const {A,pair,panel,advance,config,now,phone} = await setup()
  const d = await add(A,pair,x)
  for(const body of [write(d,'很多很多很多字'),write(d,' '),write(d,'🙂'),{...bind('123456'),id:x},
    {...op('unbind',d),owner:'fake'}]) error(await A(body),400,'bad_request')
  advance(A.ttl*1000)
  error(await A(write(d,'过期')),401,'expired')
  const next = await phone('A')
  assert.equal((await read(next,d)).members,1)
  advance(config.until-now())
  error(await next(list),410,'closed')
  error(await panel(status),410,'closed')
  error(await next(close),410,'closed')
  ok(await panel(close))
  error(await panel(close),410,'closed')
})

test('B3: storage failure cannot pass for a successful denial or a saved update',async()=>{
  const {A,B,pair,fault} = await setup()
  const d = await add(A,pair,x)
  fault.write = 2
  error(await B(check(x)),503,'unavailable')
  error(await A(write(d,'错误')),503,'unavailable')
  fault.read = true
  error(await A(list),503,'unavailable')
})
