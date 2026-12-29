'use strict'

const assert = require('node:assert/strict')
const { test } = require('node:test')
const vm = require('node:vm')
const fs = require('node:fs')
const src = fs.readFileSync(require.resolve('../mini/pages/mailbox/index.js'), 'utf8')
const config = { endpoint: 'https://example.invalid/login', devicesEndpoint: 'https://example.invalid/mail' }
const token = 'c'.repeat(64)
const who = '123456ABCDEF'
const other = '123456ABCDE0'
const a = { id: 'LED001', binding: 1, members: 2, seq: 0, screen: '', updated: 0,
  online: false, received: false, shown: false, saved: false }
const b = { ...a, id: 'LAB_002-X', online: true, members: 1, binding: 8 }
const sent = { ...a, seq: 1, updated: 1710000000000, screen: '你好' }
const input = value => ({ detail: { value } })

function setup(settings = config) {
  let page, modal, time = 10000, counter = 0, aborted = false
  const requests = []
  const timers = new Map()
  const storage = new Map()
  const offsets = []
  const safe = obj => {
    const value = JSON.stringify(obj)
    for (const secret of [who, other, token, 'fake-login', 'other-user', 'raw-error']) {
      assert.ok(!value.includes(secret))
    }
  }
  const wx = {
    login(opts) { opts.success({ code: 'fake-login' }) },
    request(opts) { requests.push(opts); return { abort() { aborted = true } } },
    showModal(opts) { modal = opts },
    getStorageSync(k) { return storage.get(k) },
    setStorageSync(k, v) { safe([k, v]); storage.set(k, v) },
    removeStorageSync(k) { storage.delete(k) }
  }
  const matrix = {
    layout(str) {
      const letters = Array.from(str)
      const replacements = letters.filter(c => c === '🐱').length
      return { text: str.replace(/🐱/gu, '?'), replacements, width: letters.length * 16 }
    },
    frame(_, offset) {
      offsets.push(offset)
      return Array(16).fill('01'.repeat(24))
    }
  }
  class Clock extends Date { static now() { return time } }
  vm.runInNewContext(src, {
    wx, Date: Clock,
    setTimeout(fn, delay) { timers.set(++counter, { fn, delay }); return counter },
    clearTimeout(id) { timers.delete(id) },
    require(name) {
      if (name === '../../matrix') return matrix
      assert.equal(name, '../../config')
      return settings
    },
    Page(spec) {
      page = spec
      page.setData = (patch, cb) => {
        safe(patch)
        Object.assign(page.data, patch)
        if (cb) cb()
      }
    }
  })
  function take(action) {
    assert.equal(requests.length, 1)
    const req = requests.shift()
    assert.equal(req.data.action, action)
    const login = action === 'login'
    assert.equal(req.url, login ? config.endpoint : config.devicesEndpoint)
    assert.equal(req.method, 'POST')
    assert.equal(req.header.Authorization, login ? undefined : 'Bearer ' + token)
    return req
  }
  function reply(action, data, statusCode = 200) {
    const req = take(action)
    req.success({ statusCode, data: { ok: statusCode === 200, ...data } })
    return JSON.parse(JSON.stringify(req.data))
  }
  function open(devices = [], alias = who) {
    page.login()
    reply('login', { mode: 'wechat', token, ttl: 900, who: alias })
    reply('list', { devices })
  }
  function fire(ms) {
    const matches = [...timers.entries()].filter(([, timer]) => timer.delay === ms)
    assert.equal(matches.length, 1)
    const [id, { fn, delay }] = matches[0]
    timers.delete(id)
    time += delay
    fn()
  }
  function onlyExpiry() {
    assert.equal(timers.size, 1)
    assert.equal(timers.get(page.expiryTimer).delay, 900000)
  }
  return {
    page, open, reply, take, requests, storage, timers, wx, fire, offsets, onlyExpiry,
    modal: () => modal, aborted: () => aborted, expire() { time += 900000 }
  }
}

test('mailbox: configured HTTPS only, no other devices or identifiers, code alone joins a screen', () => {
  for (const devicesEndpoint of ['', 'http://example.invalid/app', 'https://other.invalid/app', config.endpoint]) {
    const t = setup({ ...config, devicesEndpoint })
    t.page.login()
    assert.equal(t.requests.length, 0)
  }
  const t = setup()
  const p = t.page
  t.open()
  assert.equal(p.data.active, null)
  assert.doesNotMatch(JSON.stringify(p.data), /LED001|LAB_002|SIM-|123456ABCDEF/)
  p.editCode(input('00043'))
  p.join()
  assert.equal(t.requests.length, 0)
  p.editCode(input('000431'))
  p.join()
  assert.equal(p.data.code, '')
  assert.deepEqual(t.reply('bind', { device: { ...a, owner: 'other-user' } }), { action: 'bind', code: '000431' })
  assert.equal(p.data.active.id, a.id)
  assert.equal(p.data.active.members, 2)
  assert.equal(p.data.active.hasText, false)
  p.toggleJoin()
  p.editCode(input('000023'))
  p.join()
  t.reply('bind', { device: b })
  assert.equal(p.data.active.id, b.id)
  assert.equal(p.data.mine.length, 2)
  p.select(input('0'))
  assert.deepEqual(t.reply('read', { device: sent }), { action: 'read', id: a.id, binding: a.binding })
  assert.equal(p.data.active.screen, sent.screen)
})

test('mailbox: byte limit uses original UTF-8, no controls, preview and send replace only unsupported glyphs', () => {
  const t = setup()
  const p = t.page
  t.open([a])
  for (const text of ['', '  ', 'A\nB', 'a\tb', '\x00', 'A\u0085', 'A\u2028B', 'A\u2029B', '\ud800', '你'.repeat(342), '🐱'.repeat(257), '🐱🐱 ']) {
    p.editDraft(input(text))
    p.display()
    assert.equal(t.requests.length, 0)
  }
  const draft = '你'.repeat(340) + '🐱'
  p.editDraft(input(draft))
  assert.equal(p.data.size, 1024)
  assert.equal(p.data.replacements, 1)
  assert.equal(p.data.preview, '你'.repeat(340) + '?')
  p.display()
  const body = t.reply('display', { device: { ...sent, screen: p.data.preview } })
  assert.match(body.requestId, /^[a-z0-9]{16,40}$/)
  assert.equal(body.text, '你'.repeat(340) + '?')
  assert.equal(p.data.draft, '')
  assert.equal(p.data.preview, '')
})

test('mailbox: uncertain sends keep one request id, acknowledgements are independent and reads are bounded', () => {
  const t = setup()
  const p = t.page
  t.open([a])
  p.editDraft(input('你好'))
  p.display()
  p.display()
  const first = t.take('display')
  first.fail()
  assert.equal(p.data.draft, '你好')
  p.display()
  const retry = t.reply('display', { device: sent })
  assert.deepEqual(retry, { action: 'display', binding: a.binding, id: a.id, text: '你好', requestId: first.data.requestId })
  assert.match(p.data.notice, /云端已收/)
  assert.equal(p.data.active.received, false)
  assert.equal(p.data.active.shown, false)
  assert.equal(p.data.active.saved, false)
  t.fire(3000)
  t.reply('read', { device: { ...sent, received: true } })
  assert.equal(p.data.active.received, true)
  assert.equal(p.data.active.shown, false)
  t.fire(8000)
  t.reply('read', { device: { ...sent, received: true, shown: true } })
  assert.equal(p.data.active.shown, true)
  assert.equal(p.data.active.saved, false)
  t.onlyExpiry()
  p.read()
  t.reply('read', { device: { ...sent, received: true, shown: true, saved: true } })
  assert.equal(p.data.active.saved, true)
  p.editDraft(input('你好'))
  p.display()
  const next = t.reply('display', { device: { ...sent, seq: 2 } })
  assert.notEqual(next.requestId, retry.requestId)
  p.onHide()
  t.onlyExpiry()
})

test('mailbox: wake is an advisory, only actual device receipts confirm display', () => {
  for (const [wake, message] of [['accepted', /等待屏幕/], ['failed', /未确认唤醒/], ['disabled', /定时/], ['raw-error', /^$/]]) {
    const t=setup()
    t.open([a])
    t.page.editDraft(input('你好'))
    t.page.display()
    t.reply('display', {device:sent,wake})
    assert.match(t.page.data.active.wakeHint, message)
    t.fire(3000)
    t.reply('read',{device:sent})
    assert.match(t.page.data.active.wakeHint, message)
    assert.equal(t.page.data.active.received,false)
    assert.equal(t.page.data.active.shown,false)
    t.fire(8000)
    t.reply('read',{device:{...sent,received:true,shown:true,saved:true}})
    assert.equal(t.page.data.active.wakeHint, '')
    t.onlyExpiry()
  }
})

test('mailbox: newer messages replace old receipts, late replies cannot rewind display', () => {
  const t = setup()
  const p = t.page
  t.open([a, b])
  p.editDraft(input('你好'))
  p.display()
  t.reply('display', { device: { ...sent, received: true, shown: true } })
  t.fire(3000)
  p.editDraft(input('下一条'))
  t.reply('read', { device: { ...sent, screen: '新的', seq: 2 } })
  assert.match(p.data.notice, /最新内容/)
  assert.equal(p.data.active.screen, '新的')
  assert.equal(p.data.active.shown, false)
  assert.equal(p.data.draft, '下一条')
  t.onlyExpiry()
  p.read()
  t.reply('read', { device: sent })
  assert.equal(p.data.active.seq, 2)
  assert.equal(p.data.problem, true)
  p.select(input('1'))
  t.reply('read', { device: b })
  assert.equal(p.data.draft, '')
})

test('mailbox: names stay local, scoped to account and device, logout hides credentials and text', () => {
  const t = setup()
  const p = t.page
  t.open([a, b])
  p.toggleNote()
  p.editNote(input('客厅'))
  p.saveNote()
  assert.equal(t.storage.size, 1)
  assert.equal(p.data.active.note, '客厅')
  assert.equal(p.data.mine[1].note, '')
  assert.equal(t.requests.length, 0)
  p.logout()
  assert.equal(p.session, null)
  assert.equal(p.data.mine.length, 0)
  assert.ok(!JSON.stringify(p.data).includes('客厅'))
  t.open([a], other)
  assert.equal(p.data.active.note, '')
  p.logout()
  t.open([a])
  assert.equal(p.data.active.note, '客厅')
  p.toggleNote()
  p.editNote(input(''))
  p.saveNote()
  assert.equal(t.storage.size, 0)
})

test('mailbox: leaving confirms exactly one membership, refresh preserves remaining device', () => {
  const t = setup()
  const p = t.page
  t.open([a, b])
  p.leave()
  assert.match(t.modal().content, /LED001/)
  t.modal().success({ confirm: false })
  assert.equal(t.requests.length, 0)
  p.leave()
  t.modal().success({ confirm: true })
  assert.deepEqual(t.reply('unbind', { released: a.id }), { action: 'unbind', id: a.id, binding: a.binding })
  assert.equal(p.data.active.id, b.id)
  p.refresh()
  t.reply('list', { devices: [b] })
  assert.equal(p.data.mine.length, 1)
})

test('mailbox: closed or expired sessions and forgotten memberships cannot retain a visible device', () => {
  for (const status of [401, 403, 410]) {
    const t = setup()
    t.open([sent])
    t.page.read()
    t.reply('read', { error: 'forbidden' }, status)
    assert.equal(t.page.data.active, null)
    assert.equal(t.page.data.mine.length, 0)
  }
  const t = setup()
  t.open([a])
  t.expire()
  t.page.onShow()
  assert.equal(t.page.session, null)
  t.open([b])
  t.page.read()
  t.page.onUnload()
  assert.ok(t.aborted())
  t.reply('read', { device: sent })
  assert.equal(t.page.session, null)
})

test('mailbox: scroll via canvas, short messages stay still and hidden pages cancel animation', () => {
  const t = setup()
  const p = t.page
  const context = { fillRect() {}, beginPath() {}, moveTo() {}, arc() {}, fill() {} }
  const query = {
    in() { return this }, select() { return this }, fields() { return this },
    exec(callback) { callback([{ node: { getContext() { return context } } }]) }
  }
  t.wx.createSelectorQuery = () => query
  t.open([a])
  p.editDraft(input('你好'))
  t.onlyExpiry()
  p.editDraft(input('欢迎回家'))
  t.fire(100)
  assert.deepEqual(t.offsets, [0, 0, 1])
  p.onHide()
  t.onlyExpiry()
  p.onShow()
  t.reply('list', { devices: [a] })
  assert.equal(t.timers.size, 2)
  p.logout()
  assert.equal(t.timers.size, 0)
})

test('mailbox: terminal send conflicts preserve the draft but release the retry key', () => {
  for (const error of ['superseded', 'id_conflict']) {
    const t = setup()
    const p = t.page
    t.open([a])
    p.editDraft(input('你好'))
    p.display()
    const original = t.take('display')
    original.fail()
    p.display()
    const failed = t.reply('display', { error }, 409)
    assert.equal(failed.requestId, original.data.requestId)
    assert.equal(p.data.problem, true)
    assert.match(p.data.notice, /刷新/)
    assert.equal(t.requests.length, 0)
    assert.equal(p.data.draft, '你好')
    p.refresh()
    t.reply('list', { devices: [{ ...sent, seq: 2, screen: '更新' }] })
    assert.equal(p.data.draft, '你好')
    assert.equal(p.data.active.screen, '更新')
    p.display()
    const next = t.reply('display', { device: { ...sent, seq: 3 } })
    assert.notEqual(next.requestId, original.data.requestId)
    assert.equal(p.data.draft, '')
  }
})

test('mailbox: join limits and duplicate memberships never reveal extra devices', () => {
  const t = setup()
  const p = t.page
  t.open()
  for (const [status, error, message] of [
    [403, 'forbidden', /无效或已过期/], [429, 'rate_limited', /2 分钟/],
    [409, 'members_full', /人数已满/], [409, 'already_joined', /已加入/]
  ]) {
    p.editCode(input('000021'))
    p.join()
    t.reply('bind', { error, device: sent }, status)
    assert.equal(p.data.problem, true)
    assert.match(p.data.notice, message)
    assert.equal(p.data.code, '')
    assert.equal(p.data.active, null)
    assert.equal(p.data.mine.length, 0)
  }
})

test('mailbox: ignore regressing receipts and changed text for a previous sequence; reset on new binding', () => {
  const t = setup()
  const p = t.page
  const shown = { ...sent, received: true, shown: true }
  t.open([shown])
  for (const device of [a, sent, { ...shown, screen: '错误' }, { ...shown, received: false }]) {
    p.refresh()
    t.reply('list', { devices: [device] })
    assert.equal(p.data.problem, true)
    assert.equal(p.data.active.shown, true)
    assert.equal(p.data.active.screen, '你好')
  }
  p.refresh()
  t.reply('list', { devices: [{ ...a, binding: 2 }] })
  assert.equal(p.data.problem, false)
  assert.equal(p.data.active.hasText, false)
})

test('mailbox: expiry during a failed in-flight send also clears the previous message and draft', () => {
  const t = setup()
  t.open([sent])
  t.page.editDraft(input('再见'))
  t.page.display()
  t.expire()
  t.take('display').fail()
  assert.equal(t.page.session, null)
  assert.equal(t.page.data.draft, '')
  assert.equal(t.page.data.active, null)
  assert.match(t.page.data.notice, /过期/)
})

test('mailbox: one foreground refresh reconciles receipts and members, keeping same-device edits', () => {
  const t = setup()
  const p = t.page
  p.onShow()
  t.open([a, b])
  p.onShow()
  assert.equal(t.requests.length, 0)
  p.editDraft(input('你好'))
  p.display()
  t.reply('display', { device: sent })
  p.editDraft(input('下一条'))
  p.onHide()
  t.onlyExpiry()
  p.onShow()
  p.onShow()
  p.onHide()
  p.onShow()
  const saved = { ...sent, members: 3, received: true, shown: true, saved: true }
  t.reply('list', { devices: [b, saved] })
  assert.equal(p.data.active.id, a.id)
  assert.equal(p.data.active.members, 3)
  assert.equal(p.data.active.saved, true)
  assert.equal(p.data.draft, '下一条')
  assert.equal(p.data.tracking, false)
  assert.equal(t.requests.length, 0)
  t.onlyExpiry()
  p.toggleNote()
  p.editNote(input('窗边'))
  p.onHide()
  p.onShow()
  t.reply('list', { devices: [{ ...saved, seq: 2, screen: '新内容' }] })
  assert.equal(p.data.active.screen, '新内容')
  assert.equal(p.data.editing, true)
  assert.equal(p.data.note, '窗边')
  p.toggleJoin()
  p.editCode(input('001234'))
  p.onHide()
  p.onShow()
  t.reply('list', { devices: [{ ...saved, seq: 2, screen: '新内容' }] })
  assert.equal(p.data.joining, true)
  assert.equal(p.data.code, '')
  p.onHide()
  p.onShow()
  t.reply('list', { devices: [{ ...a, binding: 7 }] })
  assert.equal(p.data.joining, false)
  assert.equal(p.data.draft, '')
  assert.equal(p.data.active.screen, '')
})

test('mailbox: foreground during send waits, reconciles once and never resends', () => {
  for (const failed of [false, true]) {
    const t = setup()
    const p = t.page
    t.open([a])
    p.editDraft(input('你好'))
    p.display()
    const write = t.take('display')
    p.onHide()
    p.onShow()
    assert.equal(t.requests.length, 0)
    if (failed) write.fail()
    else write.success({ statusCode: 200, data: { ok: true, device: sent } })
    const refresh = t.take('list')
    assert.equal(p.data.busy, 'list')
    write.fail()
    assert.equal(p.data.busy, 'list')
    refresh.success({ statusCode: 200, data: { ok: true, devices: [sent] } })
    assert.equal(p.data.draft, failed ? '你好' : '')
    if (failed) {
      assert.match(p.data.notice, /未确认/)
      p.display()
      assert.equal(t.take('display').data.requestId, write.data.requestId)
    }
    assert.equal(t.requests.length, 0)
    t.onlyExpiry()
  }
})

test('mailbox: offline return stops after one request, then handles lost membership', () => {
  const t = setup()
  const p = t.page
  t.open([a])
  p.editDraft(input('还没发'))
  p.onHide()
  p.onShow()
  t.take('list').fail()
  assert.equal(p.data.draft, '还没发')
  assert.equal(p.data.problem, true)
  assert.equal(t.requests.length, 0)
  t.onlyExpiry()
  p.onHide()
  p.onShow()
  t.reply('list', { devices: [sent] })
  assert.equal(p.data.problem, false)
  assert.equal(p.data.draft, '还没发')
  p.onHide()
  p.onShow()
  t.reply('list', { devices: [] })
  assert.equal(p.data.active, null)
  assert.equal(p.data.draft, '')
  assert.equal(p.data.problem, false)
})

test('mailbox: returning during a leave prompt waits for the answer and refreshes once', () => {
  const t = setup()
  const p = t.page
  t.open([a, b])
  p.editDraft(input('旧设备草稿'))
  p.leave()
  p.onHide()
  p.onShow()
  assert.equal(t.requests.length, 0)
  t.modal().success({ confirm: true })
  t.reply('unbind', { released: a.id })
  t.reply('list', { devices: [{ ...b, members: 3 }] })
  assert.equal(p.data.active.id, b.id)
  assert.equal(p.data.active.members, 3)
  assert.equal(p.data.draft, '')
  assert.equal(t.requests.length, 0)
  t.onlyExpiry()
})

test('mailbox: idle expiry clears data, aborts work and ignores old callbacks across accounts', () => {
  const t = setup()
  const p = t.page
  t.open([sent])
  p.editDraft(input('私人草稿'))
  p.read()
  const old = t.take('read')
  t.fire(900000)
  assert.equal(p.session, null)
  assert.equal(t.aborted(), true)
  assert.equal(p.data.active, null)
  assert.equal(p.data.draft, '')
  assert.equal(t.timers.size, 0)
  p.editDraft(input('过时输入'))
  p.editCode(input('012345'))
  assert.equal(p.data.draft, '')
  assert.equal(p.data.code, '')
  t.open([b], other)
  old.success({ statusCode: 200, data: { ok: true, device: sent } })
  old.fail()
  assert.equal(p.data.active.id, b.id)
  p.leave()
  const oldConfirm = t.modal()
  t.fire(900000)
  t.open([a])
  oldConfirm.success({ confirm: true })
  assert.equal(t.requests.length, 0)
  assert.equal(p.data.active.id, a.id)
  p.onUnload()
  assert.equal(t.timers.size, 0)
})
