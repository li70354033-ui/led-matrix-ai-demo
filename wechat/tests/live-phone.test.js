'use strict'

const assert = require('node:assert/strict')
const fs = require('node:fs')
const vm = require('node:vm')
const { test } = require('node:test')
const src = fs.readFileSync(require.resolve('../mini/pages/live/index.js'), 'utf8')
const endpoint = 'https://example.invalid/d1/check'
const devicesEndpoint = 'https://example.invalid/d1/live'
const token = 'b'.repeat(64)
const who = '123456ABCDEF'
const a = { id: 'SIM-01', binding: 2, screen: '', members: 1 }
const b = { id: 'SIM-02', binding: 8, screen: 'WORLD', members: 2 }
const event = id => ({ currentTarget: { dataset: { id } } })
const input = value => ({ detail: { value } })
const ok = data => ({ ok: true, ...data })

function fake(config = { endpoint, devicesEndpoint }) {
  let page, modal, now = 1000, logins = 0, aborted = 0
  const queue = []
  const wx = {
    login(opts) {
      logins++
      opts.success({ code: 'fake-once' })
    },
    request(opts) {
      queue.push(opts)
      return { abort() { aborted++ } }
    },
    showModal(opts) { modal = opts }
  }
  vm.runInNewContext(src, {
    Date: { now: () => now }, wx,
    require(name) {
      assert.equal(name, '../../config')
      return config
    },
    Page(spec) {
      page = spec
      page.setData = values => {
        const serialized = JSON.stringify(values)
        assert.ok(!serialized.includes(token))
        assert.doesNotMatch(serialized, /fake-once|fake-private-owner|unexpected-detail/)
        Object.assign(page.data, values)
      }
    }
  })
  function pending(action) {
    assert.equal(queue.length, 1)
    const req = queue.shift()
    assert.equal(req.data.action, action)
    assert.equal(req.url, action === 'login' ? endpoint : devicesEndpoint)
    assert.equal(req.method, 'POST')
    assert.equal(req.header['content-type'], 'application/json')
    assert.equal(req.header.Authorization, action === 'login' ? undefined : 'Bearer ' + token)
    return req
  }
  function reply(action, data, statusCode = 200) {
    const req = pending(action)
    req.success({ statusCode, data })
    return JSON.parse(JSON.stringify(req.data))
  }
  function open(devices = []) {
    page.login()
    reply('login', ok({ mode: 'wechat', token, who, ttl: 900 }))
    reply('list', ok({ devices }))
  }
  return {
    page, queue, pending, reply, open, advance(ms) { now += ms },
    confirm(value) { modal.success({ confirm: value }) }, dialog() { return modal },
    logins() { return logins }, aborted() { return aborted }
  }
}

test('phone: only use fixed HTTPS endpoints and a validated WeChat login', () => {
  for (const addr of ['', 'http://example.invalid/d1/live', endpoint, 'https://outside.invalid/d1/live']) {
    const t = fake({ endpoint, devicesEndpoint: addr })
    t.page.login()
    assert.equal(t.logins(), 0)
  }
  const t = fake()
  t.page.login()
  t.page.login()
  assert.equal(t.logins(), 1)
  assert.deepEqual(t.reply('login', ok({ mode: 'other', token, who, ttl: 900 })), { action: 'login', code: 'fake-once' })
  assert.equal(t.page.data.who, '')
  assert.equal(t.queue.length, 0)
})

test('phone: join by code only, preserve leading zeroes, send Chinese and verify by independent read', () => {
  const t = fake()
  const p = t.page
  t.open()
  assert.equal(p.data.target, '')
  assert.equal(p.data.active, null)
  assert.equal(p.data.testing, false)
  assert.doesNotMatch(JSON.stringify(p.data), /SIM-/)
  p.editCode(input('00442'))
  p.bindScreen()
  assert.equal(t.queue.length, 0)
  p.editCode(input('004421'))
  p.bindScreen()
  assert.equal(p.data.code, '')
  assert.deepEqual(t.reply('bind', ok({ device: b })), { action: 'bind', code: '004421' })
  assert.equal(p.data.target, '')
  assert.equal(p.data.active.id, b.id)
  assert.equal(p.data.active.members, 2)
  assert.ok(!JSON.stringify(p.data).includes(a.id))
  p.editDraft(input(' 你好 '))
  p.display()
  p.read()
  const sent = { ...b, screen: '你好', owner: 'fake-private-owner' }
  assert.deepEqual(t.reply('display', ok({ device: sent })), {
    action: 'display', id: b.id, binding: b.binding, text: '你好'
  })
  assert.doesNotMatch(p.data.notice, /一致/)
  assert.deepEqual(t.reply('read', ok({ device: sent })), { action: 'read', id: b.id, binding: b.binding })
  assert.equal(p.data.active.screen, '你好')
  assert.match(p.data.notice, /回读一致/)
  assert.equal(p.data.problem, false)
  p.leave()
  assert.equal(p.session, null)
  assert.equal(p.data.mine.length, 0)
})

test('phone: a newer shared message supersedes a send, stale membership and lost replies cannot pass', () => {
  const t = fake()
  t.open([a])
  const p = t.page
  for (const text of ['  ', '超过六个中文字', 'TEST!', '🐈']) {
    p.editDraft(input(text))
    p.display()
    assert.equal(t.queue.length, 0)
  }
  p.editDraft(input('NEW'))
  p.display()
  t.reply('display', ok({ device: { ...a, screen: 'NEW' } }))
  t.reply('read', ok({ device: { ...a, screen: 'LATER', members: 3 } }))
  assert.equal(p.data.problem, false)
  assert.equal(p.data.active.members, 3)
  assert.equal(p.data.draft, '')
  assert.match(p.data.notice, /回读时屏幕内容已更新/)
  assert.doesNotMatch(p.data.notice, /一致/)
  assert.equal(p.data.active.screen, 'LATER')
  p.read()
  t.reply('read', ok({ device: { ...a, binding: 9, screen: 'BAD' } }))
  assert.equal(p.data.problem, true)
  assert.equal(p.data.active.screen, 'LATER')
  p.editDraft(input('NEXT'))
  p.display()
  t.pending('display').fail()
  assert.equal(p.data.problem, true)
  assert.doesNotMatch(p.data.notice, /一致/)
})

test('phone: only explicit forbidden means the permission check passed', () => {
  const t = fake()
  t.open([a])
  const p = t.page
  p.check()
  p.toggleTest()
  assert.equal(p.data.target, '')
  for (const target of ['', a.id, 'SIM-00', 'SIM-100', 'BAD']) {
    p.editTarget(input(target))
    p.check()
    assert.equal(t.queue.length, 0)
  }
  p.editTarget(input('sim-02'))
  for (const [status, data] of [[200, ok({ device: b })], [403, { ok: false, error: 'unexpected-detail' }],
    [409, { ok: false, error: 'unavailable_target' }], [503, { ok: false, error: 'unavailable' }]]) {
    p.check()
    t.reply('check', data, status)
    assert.equal(p.data.problem, true)
    assert.doesNotMatch(p.data.notice, /已被拒绝/)
    assert.ok(!JSON.stringify(p.data).includes('WORLD'))
  }
  p.check()
  assert.deepEqual(t.reply('check', { ok: false, error: 'forbidden' }, 403), { action: 'check', id: b.id })
  assert.equal(p.data.problem, false)
  assert.match(p.data.notice, /SIM-02 访问已被拒绝/)
  p.toggleTest()
  assert.equal(p.data.target, '')
  assert.equal(p.data.notice, '')
  assert.equal(p.data.testing, false)
})

test('phone: leaving a shared screen is confirmed separately and keeps other memberships', () => {
  const t = fake()
  t.open([a, b])
  const p = t.page
  p.selectMine(event(b.id))
  p.unbind()
  assert.match(t.dialog().content, /其他成员仍可使用/)
  assert.match(t.dialog().content, /最后一人退出时清空屏幕/)
  t.confirm(false)
  assert.equal(t.queue.length, 0)
  p.unbind()
  p.selectMine(event(a.id))
  t.confirm(true)
  assert.deepEqual(t.reply('unbind', ok({ released: b.id })), { action: 'unbind', id: b.id, binding: b.binding })
  assert.equal(p.data.active.id, a.id)
  assert.equal(p.data.target, '')
  p.unbind()
  t.confirm(true)
  t.reply('unbind', ok({ released: a.id }))
  assert.equal(p.data.target, '')
  assert.equal(p.data.active, null)
  assert.equal(p.data.mine.length, 0)
})

test('phone: session expiry, revoked membership and closed run remove stale data', () => {
  const t = fake()
  const p = t.page
  t.open([b])
  p.read()
  t.reply('read', { ok: false, error: 'forbidden' }, 403)
  assert.equal(p.data.mine.length, 0)
  p.refresh()
  t.reply('list', ok({ devices: [a] }))
  p.read()
  t.advance(900000)
  t.reply('read', ok({ device: a }))
  assert.equal(p.data.who, '')
  for (const status of [401, 410]) {
    t.open([b])
    p.read()
    t.reply('read', { ok: false, error: 'unexpected-detail' }, status)
    assert.equal(p.data.who, '')
    assert.equal(p.data.mine.length, 0)
    assert.equal(p.session, null)
  }
})

test('phone: unmounted page ignores late login and actions', () => {
  const t = fake()
  t.page.login()
  t.page.onUnload()
  assert.equal(t.aborted(), 1)
  t.reply('login', ok({ mode: 'wechat', token, who, ttl: 900 }))
  assert.equal(t.page.session, null)
  assert.equal(t.queue.length, 0)
})
test('phone: joining another screen never requires a screen id; handle duplicate, bad and limited codes', () => {
  const t = fake()
  const p = t.page
  t.open([a])
  assert.equal(p.data.joining, false)
  assert.ok(!JSON.stringify(p.data).includes(b.id))
  p.toggleJoin()
  assert.equal(p.data.joining, true)
  for (const [status, error, message] of [
    [409, 'already_joined', /已加入/],
    [403, 'forbidden', /无效或已过期/],
    [429, 'rate_limited', /2 分钟/]
  ]) {
    p.editCode(input('000042'))
    p.bindScreen()
    assert.deepEqual(t.reply('bind', { ok: false, error }, status), { action: 'bind', code: '000042' })
    assert.equal(p.data.code, '')
    assert.equal(p.data.problem, true)
    assert.match(p.data.notice, message)
    assert.equal(p.data.mine.length, 1)
  }
  p.editCode(input('007120'))
  p.bindScreen()
  t.reply('bind', ok({ device: b }))
  assert.equal(p.data.mine.length, 2)
  assert.equal(p.data.active.id, b.id)
  assert.equal(p.data.joining, false)
  p.selectMine(event(a.id))
  assert.equal(p.data.active.id, a.id)
})

test('phone: roster can represent SIM-01 through SIM-99 but never suggests an unjoined screen', () => {
  const t = fake()
  const p = t.page
  const devices = Array.from({ length: 20 }, (_, i) => ({ ...a, id: 'SIM-' + (i + 11) }))
  devices.push({ ...a, id: 'SIM-99' })
  t.open(devices)
  assert.equal(p.data.mine.length, 21)
  p.selectMine(event('SIM-99'))
  p.refresh()
  t.reply('list', ok({ devices: [devices[1], devices[20]] }))
  assert.equal(p.data.active.id, 'SIM-99')
  assert.equal(p.data.mine.length, 2)
  assert.doesNotMatch(JSON.stringify(p.data), /SIM-01|SIM-02|SIM-11/)
  const template = fs.readFileSync(require.resolve('../mini/pages/live/index.wxml'), 'utf8')
  assert.doesNotMatch(template, /SIM-\d+|available|selectTarget/)
  assert.match(template, /wx:for="\{\{mine\}\}"/)
  assert.match(template, /wx:if="\{\{testing\}\}"/)
  assert.match(template, /wx:if="\{\{!active \|\| joining\}\}"/)
})

test('phone: reject duplicate ids, invalid membership counts and non-simulated screens', () => {
  for (const roster of [[a, b, b], [{ ...b, members: 0 }], [{ ...a, members: 1.5 }],
    [{ ...a, id: 'SIM-00' }], [{ ...b, id: 'PHYSICAL' }]]) {
    const t = fake()
    t.open(roster)
    assert.equal(t.page.data.problem, true)
    assert.equal(t.page.data.active, null)
    assert.equal(t.page.data.loaded, false)
  }
})
