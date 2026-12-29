'use strict'

const { test } = require('node:test')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')
const os = require('node:os')
const auth = require('../uniCloud-alipay/cloudfunctions/d1-check/service')
const { lab } = require('../simulation/lab')
const { memoryStore, TABLE } = require('../simulation/store')
const { runScenario } = require('../simulation/scenario')
const { prepare } = require('../simulation/prepare.cjs')
const { IDS, PAIR_MS, MAX_TRIES } = require('../simulation/devices')
const [x, y] = IDS
const list = { action: 'list' }
const bind = (code, id = x) => ({ action: 'bind', id, code })
const write = (binding, text = 'HELLO') => ({ action: 'display', id: x, binding, text })
const unbind = binding => ({ action: 'unbind', id: x, binding })
const denied = result => assert.deepEqual(result, { status: 403, data: { ok: false, error: 'forbidden' } })

async function setup(store = memoryStore()) {
  const sim = lab(auth, store)
  const A = await sim.signIn('A')
  const B = await sim.signIn('B')
  return { ...sim, A, B, store }
}

test('B2: two screens, two identities, transfer, old commands and independent lists', async () => {
  const frames = await runScenario(auth, memoryStore())
  assert.deepEqual(frames.find(f => f.step === 'transfer').screens, [['B', 'NEW'], ['B', 'WORLD']])
  assert.equal(frames.length, 11)
  assert.doesNotMatch(JSON.stringify(frames), /owner|uid|token|proof|\d{6}/)
})

test('B2: issue only at the simulator, rotate code, enforce device, TTL and single use', async () => {
  const { A, B, pair, advance, store } = await setup()
  const code1 = await pair(x)
  const code2 = await pair(x)
  assert.match(code1, /^\d{6}$/)
  assert.notEqual(code1, code2)
  assert.equal(Object.hasOwn(await store.read(x), 'code'), false)
  denied(await A(bind(code1)))
  denied(await B(bind(code2, y)))
  advance(PAIR_MS)
  denied(await A(bind(code2)))
  const valid = await pair(x)
  const other = await pair(y)
  denied(await A(bind(other)))
  const device = (await A(bind(valid))).data.device
  await assert.rejects(pair(x), /already_owned/)
  denied(await B(bind(valid)))
  assert.equal((await A(unbind(device.binding))).status, 200)
  denied(await B(bind(valid)))
  assert.equal((await B(bind(other, y))).status, 200)
})

test('B2: wrong-code budget is shared between users, isolated by screen and refreshed on site', async () => {
  const { A, B, pair, store } = await setup()
  const real = await pair(x)
  const wrong = real === '000000' ? '000001' : '000000'
  const other = await pair(y)
  const guesses = Array.from({ length: MAX_TRIES }, (_, i) => [A, B][i % 2](bind(wrong)))
  for (const response of await Promise.all(guesses)) denied(response)
  assert.equal((await store.read(x)).tries, 0)
  denied(await A(bind(real)))
  assert.equal((await B(bind(other, y))).status, 200)
  assert.equal((await A(bind(await pair(x)))).status, 200)
})

test('B2: no client-supplied identity, pairing, command routing or non-simulator identifiers', async () => {
  const { request, A, pair } = await setup()
  const code = await pair(x)
  for (const data of [list, bind(code), write(1), unbind(1), { action: 'read', id: x, binding: 1 }]) {
    assert.equal((await request(data, 'Bearer ' + 'f'.repeat(64))).status, 401)
    for (const key of ['uid', 'owner', 'who', 'token', 'topic', 'url']) {
      assert.equal((await A({ ...data, [key]: 'B' })).status, 400)
    }
  }
  for (const data of [null, [], {}, { action: 'pair', id: x }, bind(123456), bind('12345'), bind(code, 'OTHER'),
    { action: 'display', id: x, text: 'HELLO' }, write(0), write(1, ' '), write(1, 'TOOLONG'),
    write('1'), { action: 'publish', id: x }, { action: 'list', id: x }]) {
    assert.equal((await A(data)).status, 400)
  }
  assert.equal((await A(bind(code))).status, 200)
})

test('B2: even identities with an identical display alias stay independent', async () => {
  const { devices } = require('../simulation/devices')
  const sim = devices({ store: memoryStore(), authenticate: async id => ({
    uid: 'abcdef123456' + id.repeat(19), until: Date.now() + 60000
  }) })
  const a = (await sim.request(bind(await sim.pair(x)), 'a')).data.device
  assert.deepEqual((await sim.request(list, 'b')).data.devices, [])
  denied(await sim.request(write(a.binding), 'b'))
})

test('B2: pause an in-flight display, transfer the screen, reject stale write at commit', async () => {
  const { store, A, B, pair } = await setup()
  const device = (await A(bind(await pair(x)))).data.device
  const swap = store.swap
  const held = Promise.withResolvers()
  const resume = Promise.withResolvers()
  store.swap = async (...args) => {
    if (args[2].screen === 'OLD') { held.resolve(); await resume.promise }
    return swap(...args)
  }
  const pending = A(write(device.binding, 'OLD'))
  await held.promise
  assert.equal((await A(unbind(device.binding))).status, 200)
  const moved = (await B(bind(await pair(x)))).data.device
  assert.equal((await B(write(moved.binding, 'NEW'))).status, 200)
  resume.resolve()
  assert.equal((await pending).status, 409)
  assert.equal((await B(list)).data.devices[0].screen, 'NEW')
  assert.deepEqual((await A(list)).data.devices, [])
})

test('B2: 100 simultaneous two-party claims, exactly one owner with access each time', async () => {
  const { A, B, pair } = await setup()
  for (let i = 0; i < 100; i++) {
    const code = await pair(x)
    const contenders = i % 2 ? [A, B] : [B, A]
    const results = await Promise.all(contenders.map(user => user(bind(code))))
    assert.deepEqual(results.map(r => r.status).sort(), [200, 403])
    const winner = results.findIndex(r => r.status === 200)
    const binding = results[winner].data.device.binding
    denied(await contenders[1 - winner](unbind(binding)))
    assert.equal((await contenders[winner](unbind(binding))).status, 200)
  }
})

test('B2: storage errors are never counted as access denials or successes', async () => {
  const { store, A, pair } = await setup()
  const code = await pair(x)
  store.swap = () => { throw Error('private detail') }
  assert.deepEqual(await A(bind(code)), { status: 503, data: { ok: false, error: 'unavailable' } })
  assert.deepEqual((await A(list)).data.devices, [])
})

function fakeDB(rows, options = {}) {
  let inserts = 0
  return { collection(name) {
    assert.equal(name, TABLE)
    return {
      async add(row) {
        if (++inserts === options.failAt) throw Error('test_insert_error')
        assert.ok(!rows.has(row._id))
        rows.set(row._id, row)
        if (inserts === options.lostReply) throw Error('lost_reply')
      },
      doc(id) { return {
        async get() { return { data: rows.has(id) ? [{ ...rows.get(id) }] : [] } },
        async remove() { if (!options.keep) rows.delete(id) }
      } },
      where({ _id, version, tag }) { return {
        async remove() {
          if (!options.keep && rows.get(_id)?.tag === tag) rows.delete(_id)
        },
        async update(patch) {
          const row = rows.get(_id)
          if (row.tag !== tag || row.version !== version) return { updated: 0 }
          rows.set(_id, { ...row, ...patch })
          return { updated: 1 }
        }
      } }
    }
  } }
}

test('B2: packaged cloud runner denies caller inputs, has private schema and cleans only its own rows', async t => {
  const temp = fs.mkdtempSync(path.join(os.tmpdir(), 'd1-20b2-check-'))
  t.after(() => {
    delete global.uniCloud
    assert.equal(path.dirname(fs.realpathSync(temp)), fs.realpathSync(os.tmpdir()))
    assert.match(path.basename(temp), /^d1-20b2-check-[a-zA-Z0-9]{6}$/)
    fs.rmSync(temp, { recursive: true })
  })
  const folder = prepare(temp)
  assert.throws(() => prepare(temp), /fresh/)
  const runner = require(folder)
  const schema = JSON.parse(fs.readFileSync(path.join(temp, 'database', TABLE + '.schema.json'), 'utf8'))
  assert.deepEqual(schema.permission, { read: false, create: false, update: false, delete: false })
  const event = { SOURCE: 'server', action: 'bind', device: 'OTHER' }
  for (const SOURCE of ['client', 'http', 'timing', 'function', 'websocket', undefined]) {
    assert.deepEqual(await runner.main(event, { SOURCE }), { ok: false, error: 'admin_only' })
  }
  const rows = new Map([['unrelated', {}]])
  const call = options => {
    global.uniCloud = { database: () => fakeDB(rows, options) }
    return runner.main(event, { SOURCE: 'server' })
  }
  const result = await call({})
  assert.equal(result.ok, true)
  assert.equal(result.clean, true)
  assert.deepEqual([...rows.keys()], ['unrelated'])
  const partial = await call({ failAt: 2 })
  assert.equal(partial.ok, false)
  assert.equal(partial.clean, true)
  assert.deepEqual([...rows.keys()], ['unrelated'])
  const lost = await call({ lostReply: 2 })
  assert.equal(lost.ok, false)
  assert.equal(lost.clean, true)
  assert.deepEqual([...rows.keys()], ['unrelated'])
  const failed = await call({ keep: true })
  assert.equal(failed.clean, false)
  assert.equal(failed.ok, false)
})
