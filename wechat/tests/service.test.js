'use strict'

const { test } = require('node:test')
const assert = require('node:assert/strict')
const fs = require('node:fs')
const vm = require('node:vm')
const { EventEmitter } = require('node:events')
const { service } = require('../uniCloud-alipay/cloudfunctions/d1-check/service')
const { handle } = require('../uniCloud-alipay/cloudfunctions/d1-check')

const appId = 'wx' + 'b'.repeat(16)
const post = (obj, auth = '') => ({
  httpMethod: 'POST', headers: { 'Content-Type': 'application/json', Authorization: auth },
  body: JSON.stringify(obj)
})

function sandbox() {
  let time = 1000
  const rows = new Map()
  const codes = new Map([['a1', 'fake_user_A'], ['b1', 'fake_user_B'], ['a2', 'fake_user_A']])
  const run = service({
    appId, now: () => time,
    exchange: code => {
      const id = codes.get(code)
      codes.delete(code)
      return id
    },
    store: {
      get: key => rows.get(key), put: (k, v) => rows.set(k, v), remove: key => rows.delete(key),
      cleanup: now => { for (const [k, row] of rows) if (row.until <= now) rows.delete(k) }
    }
  })
  const login = async code => (await run({ action: 'login', code })).data
  return { run, login, rows, advance: ms => { time += ms } }
}

test('service: unused code, stable alias, distinct sessions and expired token', async () => {
  const { run, login, rows, advance } = sandbox()
  const a = await login('a1')
  assert.match(a.who, /^[A-F0-9]{12}$/)
  assert.equal((await login('a1')).error, 'wx_failed')
  const fresh = await login('a2')
  assert.equal(fresh.who, a.who)
  assert.notEqual(a.token, fresh.token)
  assert.doesNotMatch(JSON.stringify([...rows]), /fake_user/)
  assert.ok(!JSON.stringify([...rows]).includes(a.token))
  advance(a.ttl * 1000)
  assert.equal((await run({ action: 'read' }, 'Bearer ' + a.token)).status, 401)
  await login('b1')
  assert.equal(rows.size, 1)
})

test('service: only the authenticated owner can write, read or clear their marker', async () => {
  const { run, login } = sandbox()
  const a = await login('a1')
  const b = await login('b1')
  const authA = 'Bearer ' + a.token
  const authB = 'Bearer ' + b.token
  const { data } = await run({ action: 'write' }, authA)
  assert.match(data.marker, /^[A-F0-9]{8}$/)
  assert.equal((await run({ action: 'read' }, authB)).data.marker, null)
  for (const action of ['clear', 'write']) {
    assert.equal((await run({ action, owner: a.who }, authB)).status, 400)
  }
  const blocked = await run({ action: 'read', owner: a.who }, authB)
  assert.deepEqual(blocked, { status: 403, data: { ok: false, error: 'forbidden' } })
  assert.equal((await run({ action: 'read' }, authA)).data.marker, data.marker)
  await run({ action: 'clear' }, authA)
  assert.equal((await run({ action: 'read' }, authA)).data.marker, null)
})

test('service: auth mandatory, no client identities or arbitrary payloads', async () => {
  const { run } = sandbox()
  for (const action of ['clear', 'read', 'write']) {
    for (const auth of [null, 'Bearer fake_user_A', 'Bearer ' + '8'.repeat(64)]) {
      assert.equal((await run({ action }, auth)).status, 401)
    }
  }
  for (const body of [{ action: 'login', code: 'a1', who: '123' }, { action: 'login', code: '' },
    { action: 'write', marker: 'x' }, [], 'payload', null, { action: 'publish' }]) {
    assert.equal((await run(body)).status, 400)
  }
})

test('HTTP adapter: JSON, base64, invalid methods, bounded body, masked errors', async () => {
  const event = post({ action: 'login', code: 'a1' })
  const b64 = { ...event, isBase64Encoded: true, body: Buffer.from(event.body).toString('base64') }
  for (const e of [event, b64]) {
    const res = await handle(e, sandbox().run)
    assert.equal(res.statusCode, 200)
    assert.equal(res.mpserverlessComposedResponse, true)
    assert.equal(JSON.parse(res.body).mode, 'wechat')
    assert.equal(res.headers['Cache-Control'], 'no-store')
  }
  assert.equal((await handle({ ...event, httpMethod: 'GET' })).statusCode, 405)
  for (const body of ['{', ' '.repeat(2050), 25]) assert.equal((await handle({ ...event, body })).statusCode, 400)
  const error = await handle(event, () => { throw Error('simulated private details') })
  assert.equal(error.statusCode, 503)
  assert.doesNotMatch(error.body, /private details/)
})

test('R2: local HTTP probe checks both status and header forwarding without a login', async t => {
  const { main } = require('../uniCloud-alipay/cloudfunctions/d1-check')
  const probe = require('./probe.cjs')
  const seen = []
  const server = require('node:http').createServer(async (req, res) => {
    let body = ''
    for await (const chunk of req) body += chunk
    const result = await main({ httpMethod: req.method, headers: req.headers, body })
    seen.push([JSON.parse(body), result.statusCode])
    res.writeHead(result.statusCode, result.headers)
    res.end(result.body)
  })
  await new Promise((resolve, reject) => server.once('error', reject).listen(0, '127.0.0.1', resolve))
  t.after(() => { server.close(); server.closeAllConnections() })
  const endpoint = 'https://example.invalid/d1/check'
  const local = (url, opts) => fetch('http://127.0.0.1:' + server.address().port + url.pathname, opts)
  await probe(endpoint, local)
  assert.deepEqual(seen, [[{ action: 'probe' }, 401], [{ action: 'probe' }, 200]])
  await assert.rejects(probe(endpoint, (url, opts) => {
    delete opts.headers.Authorization
    return local(url, opts)
  }), /带测试头的请求返回异常/)
  for (const invalid of ['http://example.invalid', endpoint + '?token=mock', 'https://user@example.invalid']) {
    await assert.rejects(probe(invalid, local), /HTTPS/)
  }
  assert.equal(seen.length, 4)
  assert.equal((await sandbox().run({ action: 'read' }, 'Bearer d1-20b1-probe')).status, 401)
})

test('R2: private schema and one-hour marker cleanup on next login', async () => {
  const schema = require('../uniCloud-alipay/database/d1-20b1-test.schema.json')
  assert.equal(schema.properties.until.bsonType, 'timestamp')
  assert.deepEqual(schema.permission, { read: false, create: false, update: false, delete: false })
  const { run, login, rows, advance } = sandbox()
  const a = await login('a1')
  await run({ action: 'write' }, 'Bearer ' + a.token)
  assert.equal(rows.size, 2)
  advance(3600000)
  const fresh = await login('a2')
  assert.equal(rows.size, 1)
  assert.equal((await run({ action: 'read' }, 'Bearer ' + fresh.token)).data.marker, null)
})

// Exercise the real Node adapter with in-process substitutes only. Never read real
// environment variables, contact WeChat, or touch a developer's project config.
test('native page + HTTP cloud function + two simulated WeChat identities', async () => {
  const rows = new Map()
  let gatewayCalls = 0
  const request = (url, receive) => {
    assert.equal(url.origin, 'https://api.weixin.qq.com')
    assert.equal(url.pathname, '/sns/jscode2session')
    assert.equal(url.searchParams.get('appid'), appId)
    const code = url.searchParams.get('js_code')
    gatewayCalls++
    const req = new EventEmitter()
    req.end = () => {
      const res = Object.assign(new EventEmitter(), { statusCode: 200, setEncoding() {} })
      receive(res)
      const payload = code === 'invalid' ? { errcode: 40029 } :
        { openid: 'test_openid_' + code[0], session_key: 'not-a-real-key' }
      res.emit('data', JSON.stringify(payload))
      res.emit('end')
      req.emit('close')
    }
    return req
  }
  const db = {
    command: { lte: t => t },
    collection(name) {
      assert.equal(name, 'd1-20b1-test')
      return {
        where: ({ until }) => ({ remove() { for (const [key, r] of rows) if (r.until <= until) rows.delete(key) } }),
        doc: key => ({
          get: () => ({ data: rows.has(key) ? [rows.get(key)] : [] }),
          set: value => rows.set(key, value), remove: () => rows.delete(key)
        })
      }
    }
  }
  const scope = { process: { env: {} }, exports: {}, URL, URLSearchParams, Buffer, setTimeout, clearTimeout,
    require: path => {
      if (path === 'node:https') return { request }
      assert.equal(path, './service')
      return { service }
    }, uniCloud: { database: () => db } }
  vm.runInNewContext(fs.readFileSync(require.resolve('../uniCloud-alipay/cloudfunctions/d1-check'), 'utf8'), scope)
  const { main } = scope.exports
  assert.equal((await main(post({ action: 'login', code: 'a1' }))).statusCode, 503)
  assert.equal(gatewayCalls, 0)
  Object.assign(scope.process.env, { D1_WX_APPID: appId, D1_WX_SECRET: 'mock-value' })
  assert.equal((await main(post({ action: 'login', code: 'invalid' }))).statusCode, 502)

  const mount = user => {
    let page, complete, serial = 0, offline = false
    const wx = {
      login({ success }) { success({ code: user + (++serial) }) },
      request({ data, header, success, fail }) {
        if (offline) { fail(); return }
        complete = main(post(data, header.Authorization)).then(response => {
          assert.doesNotMatch(response.body, /test_openid|session_key|not-a-real-key/)
          success({ statusCode: response.statusCode, data: JSON.parse(response.body) })
        })
      }
    }
    vm.runInNewContext(fs.readFileSync(require.resolve('../mini/pages/check/index.js'), 'utf8'), {
      wx, require: () => ({ endpoint: 'https://example.invalid/check' }), Page(model) { page = model }
    })
    page.setData = data => Object.assign(page.data, data)
    return {
      data: page.data, offline: flag => { offline = flag },
      login: () => { page.login(); return complete },
      check: who => { page.edit({ detail: { value: who } }); page.isolate(); return complete },
      own: action => { page.own({ currentTarget: { dataset: { action } } }); return complete }
    }
  }

  const [a, b] = [mount('A'), mount('B')]
  await Promise.all([a.login(), b.login()])
  const idA = a.data.who
  assert.ok(idA && b.data.who && idA !== b.data.who)
  await a.own('write')
  const mark = a.data.marker
  assert.ok(mark)
  await b.own('write')
  await b.check(idA)
  assert.match(b.data.isolation, /已被拒绝/)
  await a.check(b.data.who)
  assert.match(a.data.isolation, /已被拒绝/)
  a.offline(true)
  await a.login()
  assert.equal(a.data.who, '')
  assert.equal(a.data.problem, true)
  a.offline(false)
  await a.login()
  assert.equal(a.data.who, idA)
  await a.own('read')
  assert.equal(a.data.marker, mark)
  await a.own('clear')
  assert.equal(a.data.marker, '')
  assert.ok(!JSON.stringify([...rows]).includes('test_openid'))
})
