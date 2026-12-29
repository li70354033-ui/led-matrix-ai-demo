'use strict'

const { test } = require('node:test')
const assert = require('node:assert/strict')
const { randomBytes } = require('node:crypto')
const fs = require('node:fs')
const path = require('node:path')
const { build } = require('../live/prepare.cjs')
const { serve } = require('../live/panel.cjs')

test('loopback panel restricts host, origin, header, route and actions before forwarding', async t => {
  let server
  const calls = []
  const origin = await new Promise(resolve => {
    server = serve(async body => {
      calls.push(body)
      return { status: 200, data: { ok: true } }
    }, Date.now() + 30000, resolve)
  })
  t.after(() => server.close())
  const page = await fetch(origin)
  assert.equal(page.status, 200)
  assert.match(page.headers.get('content-security-policy'), /frame-ancestors 'none'/)
  assert.match(await page.text(), /按键出码/)
  const call = (body, headers, suffix = '/api') => fetch(origin + suffix, {
    method: 'POST', body: JSON.stringify(body),
    headers: { Origin: origin, 'X-D1-Panel': '1', 'content-type':'application/json', ...headers }
  }).then(r => r.status)
  const pair = { action: 'pair', id:'SIM-01' }
  for (const h of [{ Origin: 'null' }, { Origin:'https://test.invalid' }, { 'X-D1-Panel':'' }, { 'content-type':'text/plain' }]) {
    assert.equal(await call(pair, h), 403)
  }
  const hostStatus = await new Promise((resolve, reject) => {
    const r = require('node:http').get(origin, { headers: { host: 'other.invalid' } }, res => {
      res.resume()
      resolve(res.statusCode)
    })
    r.on('error', reject)
  })
  assert.equal(hostStatus, 403)
  assert.equal(await call(pair, {}, '/api?a=1'), 403)
  for (const b of [{ action:'init' }, {action:'display'}, {...pair, id:'OTHER'}, { ...pair, owner:'fake' }]) {
    assert.equal(await call(b), 400)
  }
  assert.deepEqual(calls, [])
  assert.equal(await call(pair), 200)
  assert.equal(await call({action:'status'}), 200)
  assert.deepEqual(calls, [pair, { action:'status' }])
})

test('assembled function enforces HTTP source, real session shape and operator separation', async t => {
  const temp = fs.mkdtempSync(path.join(require('node:os').tmpdir(), 'd1-live-test-'))
  t.after(() => fs.rmSync(temp, { recursive: true, force: true }))
  const key = randomBytes(32).toString('hex')
  const end = build(temp, key)
  assert.equal(build(temp, key, true), end)
  const dir = path.join(temp, 'uniCloud-alipay/cloudfunctions/d1-live')
  const { main } = require(path.join(dir, 'index.js'))
  const { panelHash } = require(path.join(dir, 'window.json'))
  assert.deepEqual(await main({}, {SOURCE:'client'}), {ok:false, error:'http_only'})
  const rows = new Map()
  let sessionId
  global.uniCloud = { database: () => ({ collection: name => ({
    doc: id => ({ get: () => ({ data: [rows.get(name + '/' + id)] }) }),
    add: row => rows.set(name + '/' + row._id, row)
  }) }) }
  t.after(() => { delete global.uniCloud })
  const send = async (action, token) => {
    const res = await main({
      httpMethod:'POST', headers: { 'content-type':'application/json', Authorization: 'Bearer ' + token },
      body: JSON.stringify({ action })
    }, { SOURCE: 'http' })
    assert.equal(res.headers['Cache-Control'], 'no-store')
    return [res.statusCode, JSON.parse(res.body)]
  }
  assert.equal((await send('init', panelHash))[0], 401)
  assert.equal((await send('init', key))[0], 200)
  assert.equal((await send('list', key))[0], 401)
  const { service } = require('../uniCloud-alipay/cloudfunctions/d1-check/service')
  const login = service({ exchange: () => 'fixture-identity', appId: 'test', store: {
    cleanup() {}, put(id, row) { sessionId = 'd1-20b1-test/' + id; rows.set(sessionId, row) }
  } })
  const { data } = await login({ action: 'login', code: 'fixture' })
  assert.deepEqual(await send('list', data.token), [200, {ok:true, devices:[]}])
  assert.equal((await send('status', data.token))[0], 401)
  rows.get(sessionId).until = 0
  assert.equal((await send('list', data.token))[0], 401)
})
