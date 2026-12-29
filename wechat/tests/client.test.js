'use strict'

const assert = require('node:assert/strict')
const { readFileSync } = require('node:fs')
const test = require('node:test')
const vm = require('node:vm')

const endpoint = 'https://example.invalid/d1/check'
const source = readFileSync(require.resolve('../mini/pages/check/index.js'), 'utf8')
const who = '0123456789AB'
const other = 'CD0123456789'
const session = { ok: true, who, token: 'test-token', ttl: 900, mode: 'wechat' }

function mount(url = endpoint, appId = 'wx' + 'a'.repeat(16)) {
  let page
  const logins = [], calls = [], clipboard = []
  const wx = {
    getAccountInfoSync: () => ({ miniProgram: { appId } }),
    login(args) { logins.push(args) },
    request(args) {
      calls.push(args)
      return { abort() { args.fail() } }
    },
    setClipboardData(args) { clipboard.push(args.data) }
  }
  vm.runInNewContext(source, {
    require(path) {
      assert.equal(path, '../../config')
      return { endpoint: url }
    },
    Page(o) { page = o },
    wx
  })
  page.setData = updates => Object.assign(page.data, updates)
  page.onShow()
  assert.equal(calls.length + logins.length, 0)
  const start = () => {
    page.login()
    logins.at(-1).success({ code: 'test-only-code' })
  }
  const reply = (statusCode, data) => calls.at(-1).success({ statusCode, data })
  const enter = () => { start(); reply(200, session) }
  const own = action => page.own({ currentTarget: { dataset: { action } } })
  const isolate = (value = other) => { page.edit({ detail: { value } }); page.isolate() }
  return { page, data: page.data, calls, logins, clipboard, start, reply, enter, own, isolate }
}

function noLeaks(o) {
  assert.doesNotMatch(JSON.stringify(o), /test-token|test-only-code|FAKE_OPENID|DEADBEEF|example\.invalid/)
}

test('a tourist project cannot report a successful credential check', () => {
  const { page, logins, calls, data } = mount('', 'touristappid')
  page.login()
  assert.equal(logins.length + calls.length, 0)
  assert.match(data.notice, /AppID/)
  assert.equal(data.busy, '')
})

test('no endpoint: only checks the temporary credential, then discards it', () => {
  const { page, start, data, calls, own } = mount('')
  start()
  assert.equal(data.who, '')
  assert.equal(data.busy, '')
  assert.equal(data.credential, '已取得')
  assert.match(data.notice, /尚未核验/)
  assert.equal(page.session, null)
  own('read')
  assert.equal(calls.length, 0)
  noLeaks(data)
})

test('rejects unsafe endpoints before even requesting a credential', () => {
  for (const addr of ['http://example.invalid', 'http://localhost.evil', 'http://127.0.0.1@evil', 'https://user@evil', '//example.invalid']) {
    const { page, data, logins, calls } = mount(addr)
    page.login()
    assert.equal(data.problem, true)
    assert.equal(calls.length + logins.length, 0)
  }
  for (const addr of ['http://localhost:8765', 'http://127.0.0.1:8765/test']) {
    const { start, calls } = mount(addr)
    start()
    assert.equal(calls.length, 1)
  }
})

test('no extra login while in flight; credential failure never reaches the backend', () => {
  const { page, logins, calls, data } = mount()
  page.login()
  page.login()
  assert.equal(logins.length, 1)
  logins[0].success({})
  assert.equal(data.problem, true)
  assert.equal(data.busy, '')
  page.login()
  logins[1].fail({ errMsg: 'FAKE_OPENID' })
  assert.equal(calls.length, 0)
  noLeaks(data)
})

test('rejects fake identities, malformed credentials and untrusted error strings', () => {
  for (const bad of [{ mode: 'mock' }, { token: '' }, { token: 'bad\r\nheader' }, { who: 'FAKE_OPENID' }, { ttl: -1 }, { ttl: 0 }, { ok: false, error: 'FAKE_OPENID' }]) {
    const { start, reply, data, page } = mount()
    start()
    reply(200, { ...session, ...bad })
    assert.equal(page.session, null)
    assert.equal(data.problem, true)
    assert.equal(data.who, '')
    noLeaks(data)
  }
})

test('real-mode contract, same-account operations and session disposal', () => {
  const { enter, data, page, calls, clipboard, own, reply } = mount()
  enter()
  assert.equal(data.who, who)
  assert.equal(calls[0].url, endpoint)
  assert.equal(calls[0].data.code, 'test-only-code')
  assert.equal(calls[0].header.Authorization, undefined)
  page.copy()
  assert.deepEqual(clipboard, [who])
  for (const action of ['write', 'read', 'clear']) {
    own(action)
    const sent = calls.at(-1)
    assert.equal(sent.method, 'POST')
    assert.equal(sent.url, endpoint)
    assert.equal(sent.header.Authorization, 'Bearer test-token')
    assert.deepEqual({ ...sent.data }, { action })
    assert.ok(sent.timeout > 0)
    reply(200, { ok: true, marker: action === 'clear' ? null : 'FCEDAB12', internal: 'FAKE_OPENID' })
    assert.equal(data.marker, action === 'clear' ? '' : 'FCEDAB12')
    if (action === 'read') assert.match(data.markerResult, /一致/)
    noLeaks(data)
  }
  page.leave()
  assert.equal(page.session, null)
  assert.equal(data.who, '')
  own('write')
  assert.equal(calls.length, 4)
})

test('different response or missing marker never reports a matching read', () => {
  const { enter, own, reply, data } = mount()
  enter()
  own('write')
  reply(200, { ok: true, marker: 'FAKE_OPENID' })
  noLeaks(data)
  assert.equal(data.markerWarning, true)
  own('write')
  reply(200, { ok: true, marker: 'AAAAAAAA' })
  own('read')
  reply(200, { ok: true, marker: 'BBBBBBBB' })
  assert.equal(data.markerWarning, true)
  assert.doesNotMatch(data.markerResult, /一致/)
})

test('only an explicit 403 forbidden passes; no foreign marker may enter view data', () => {
  const { enter, isolate, calls, reply, data, own } = mount()
  enter()
  for (const invalid of ['', who, 'ABC', '00000000000G']) isolate(invalid)
  assert.equal(calls.length, 1)
  for (const [status, body, pass] of [
    [403, { ok: false, error: 'forbidden' }, true],
    [403, { ok: false, error: 'denied' }, false],
    [403, { error: 'forbidden' }, false],
    [200, { ok: false, error: 'forbidden' }, false],
    [200, { ok: true, marker: 'DEADBEEF' }, false],
    [503, 'FAKE_OPENID', false]
  ]) {
    isolate(other.toLowerCase())
    own('write')
    assert.deepEqual({ ...calls.at(-1).data }, { action: 'read', owner: other })
    reply(status, body)
    assert.equal(data.isolationWarning, !pass)
    assert.equal(data.marker, '')
    noLeaks(data)
  }
})

test('network retry, 401 and local timeout discard stale state', () => {
  const { page, enter, isolate, calls, reply, data, own } = mount()
  enter()
  isolate()
  calls.at(-1).fail({ errMsg: endpoint })
  assert.equal(data.isolationWarning, true)
  assert.equal(data.busy, '')
  noLeaks(data)
  isolate()
  reply(401, { ok: false, error: 'expired' })
  assert.equal(data.who, '')
  assert.equal(data.other, '')
  assert.equal(page.session, null)
  enter()
  page.session.until = 0
  const count = calls.length
  own('write')
  assert.equal(calls.length, count)
  assert.equal(data.who, '')
  assert.equal(page.session, null)
})

test('unload while a request is in progress cannot restore a session', () => {
  const { start, page, reply, data } = mount()
  start()
  page.onUnload()
  reply(200, session)
  assert.equal(page.session, null)
  assert.equal(data.who, '')
})
