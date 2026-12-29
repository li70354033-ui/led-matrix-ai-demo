const { endpoint, devicesEndpoint } = require('../../config')
const { layout, frame } = require('../../matrix')

const secure = /^https:\/\/[a-z0-9.-]+\/[a-zA-Z0-9._~/-]+$/
const configured = secure.test(endpoint) && secure.test(devicesEndpoint) &&
  endpoint.split('/')[2] === devicesEndpoint.split('/')[2] && endpoint !== devicesEndpoint
const expired = '登录已过期，请重新登录。'
const invalid = '暂时无法确认结果，请刷新后再试。'
const delays = [3000, 8000]
let serial = 0

// An idempotency key has no authority. A retry of the same uncertain send keeps this key.
function requestId() {
  const part = () => Math.floor(Math.random() * 0x100000000).toString(36).padStart(7, '0')
  return Date.now().toString(36) + part() + part() + (++serial).toString(36)
}

// A local namespace for display names. Never persist the login alias or session.
function scopeFor(who) {
  let a = 2166136261
  let b = 5381
  for (const ch of who) {
    a = Math.imul(a ^ ch.charCodeAt(0), 16777619)
    b = Math.imul(b, 33) ^ ch.charCodeAt(0)
  }
  return 'mailbox-v1-' + (a >>> 0).toString(36) + '-' + (b >>> 0).toString(36) + '-'
}

function bytes(text) {
  let total = 0
  for (const ch of text) {
    const c = ch.codePointAt(0)
    if (c < 32 || (c >= 127 && c <= 159) || c === 0x2028 || c === 0x2029 ||
        (c >= 0xd800 && c <= 0xdfff)) return -1
    total += c < 128 ? 1 : c < 2048 ? 2 : c < 65536 ? 3 : 4
  }
  return total
}

function dateLabel(ms) {
  if (!ms) return ''
  const d = new Date(ms)
  const pad = n => String(n).padStart(2, '0')
  return pad(d.getMonth() + 1) + '/' + pad(d.getDate()) + ' ' +
    pad(d.getHours()) + ':' + pad(d.getMinutes()) + ':' + pad(d.getSeconds())
}

function deviceView(d) {
  if (!d || typeof d.id !== 'string' || !/^[A-Z0-9][A-Z0-9_-]{2,23}$/.test(d.id) ||
      !Number.isSafeInteger(d.binding) || d.binding < 1 ||
      !Number.isSafeInteger(d.members) || d.members < 1 ||
      !Number.isSafeInteger(d.seq) || d.seq < 0 ||
      !Number.isSafeInteger(d.updated) || d.updated < 0 || d.updated > 8640000000000000 ||
      !['online', 'received', 'shown', 'saved'].every(k => typeof d[k] === 'boolean') ||
      typeof d.screen !== 'string' || d.screen.length > 1024) return null
  const length = bytes(d.screen)
  if (length < 0 || length > 1024) return null
  const { id, binding, members, seq, screen, updated, online, received, shown, saved } = d
  if (seq === 0 ? (screen || received || shown || saved) : !screen.trim()) return null
  if ((shown || saved) && !received) return null
  return { id, binding, members, seq, screen, updated, online, received, shown, saved,
    time: dateLabel(updated), hasText: seq > 0 && !!screen }
}

// The sequence increases per screen. Receipts can only advance for a given message.
function stale(next, previous) {
  if (!previous || next.binding !== previous.binding) return false
  if (next.seq !== previous.seq) return next.seq < previous.seq
  return next.screen !== previous.screen || (previous.received && !next.received) ||
    (previous.shown && !next.shown) || (previous.saved && !next.saved)
}

function emptyDraft() {
  return { draft: '', size: 0, preview: '', replacements: 0, unsupported: false, canvasReady: false }
}

function initial() {
  return {
    signedIn: false, loaded: false, busy: '', notice: '', problem: false, section: '',
    mine: [], active: null, position: 0, joining: false, editing: false,
    code: '', note: '', tracking: false, ...emptyDraft()
  }
}

Page({
  data: Object.assign(initial(), {
    configured,
    dots: ['1111111', '1100011', '1010101', '1001001', '1111111']
      .map((line, idx) => ({ idx, bits: line.split('').map((bit, col) => ({ on: bit === '1', col })) }))
  }),

  onShow() {
    const returning = this.hidden
    this.hidden = false
    if (!this.data.signedIn || !this.valid()) return
    if (this.data.preview && !this.data.unsupported) {
      this.startPreview(layout(this.data.draft))
    }
    // One list request covers membership, latest text and receipts. Never replay
    // a write or issue a second request alongside an unfinished operation.
    if (returning && this.data.busy !== 'list') {
      this.resumePending = true
      this.refreshOnReturn()
    }
  },

  refreshOnReturn() {
    if (!this.resumePending || this.hidden || this.closed || this.data.busy) return
    this.resumePending = false
    this.list(true)
  },

  onHide() {
    this.hidden = true
    this.stopPreview()
    this.stop()
    if (this.data.code) this.setData({ code: '' })
  },

  onUnload() {
    this.closed = true
    this.endSession()
  },

  endSession() {
    this.stopPreview()
    this.stop()
    if (this.expiryTimer != null) clearTimeout(this.expiryTimer)
    this.expiryTimer = null
    this.resumePending = false
    this.session = null
    this.inFlight = null
    const task = this.task
    this.task = null
    if (task) task.abort()
  },

  stop() {
    if (this.timer != null) clearTimeout(this.timer)
    this.timer = null
    if (!this.closed && this.data.tracking) this.setData({ tracking: false })
  },

  reset(notice = '') {
    this.endSession()
    this.setData(Object.assign(initial(), { notice, problem: !!notice }))
  },

  logout() {
    if (!this.data.busy) this.reset()
  },

  valid() {
    if (this.session && this.session.until > Date.now()) return true
    this.reset(expired)
    return false
  },

  finish(notice, problem = false, patch = {}) {
    this.setData(Object.assign({ busy: '', notice, problem }, patch))
    this.refreshOnReturn()
  },

  login() {
    if (this.closed || this.data.busy || this.session) return
    if (!configured) return this.reset('服务尚未配置。')
    this.setData({ busy: 'login', notice: '' })
    const fail = () => {
      if (!this.closed) this.reset('微信登录失败，请检查网络后重试。')
    }
    wx.login({
      timeout: 10000, fail,
      success: result => {
        if (this.closed) return
        if (!result || typeof result.code !== 'string' || !result.code.trim()) return fail()
        const start = Date.now()
        this.post({ action: 'login', code: result.code }, data => {
          if (data.mode !== 'wechat' || typeof data.who !== 'string' || !/^[A-F0-9]{12}$/.test(data.who) ||
              typeof data.token !== 'string' || !/^[a-f0-9]{64}$/.test(data.token) ||
              !Number.isInteger(data.ttl) || data.ttl < 1 || data.ttl > 900) return fail()
          const session = { token: data.token, until: start + data.ttl * 1000,
            scope: scopeFor(data.who), pending: new Map() }
          const remaining = session.until - Date.now()
          if (remaining <= 0) return this.reset(expired)
          this.session = session
          this.expiryTimer = setTimeout(() => {
            if (!this.closed && this.session === session) this.reset(expired)
          }, remaining)
          if (this.expiryTimer && typeof this.expiryTimer.unref === 'function') this.expiryTimer.unref()
          this.setData({ signedIn: true })
          this.list()
        })
      }
    })
  },

  labels(device) {
    let note = ''
    try {
      const value = wx.getStorageSync(this.session.scope + device.id)
      if (typeof value === 'string' && value.length <= 16 && bytes(value) >= 0) note = value.trim()
    } catch {}
    const last = this.data.mine.find(d => d.id === device.id && d.binding === device.binding && d.seq === device.seq)
    const hint = device.received ? '' : device.wakeHint || (last && last.wakeHint) || ''
    return { ...device, wakeHint: hint, note, label: note ? note + ' · ' + device.id : device.id }
  },

  showDevices(devices, preferred, notice = '', resume = null) {
    const mine = devices.map(d => this.labels(d))
    const active = mine.find(d => d.id === preferred) || mine[0] || null
    const prev = this.data.active
    const same = active && prev && active.id === prev.id && active.binding === prev.binding
    const changed = same && active.seq > prev.seq
    if (!same) this.stopPreview()
    for (const [id, item] of this.session.pending) {
      if (!mine.some(d => d.id === id && d.binding === item.binding)) this.session.pending.delete(id)
    }
    const stay = same && resume
    const warning = stay && resume.warning
    this.finish(warning || notice || (changed ? '已同步最新文字。' : ''), !!warning, {
      mine, active, position: Math.max(0, mine.indexOf(active)), loaded: true, joining: false,
      editing: false, code: '', note: '', section: '',
      ...(stay ? { joining: this.data.joining, editing: this.data.editing, note: this.data.note } : {}),
      ...(same ? {} : emptyDraft())
    })
  },

  refresh() {
    if (!this.data.busy) this.list()
  },

  list(returning = false) {
    const { active, problem, notice } = this.data
    const uncertain = active && problem && this.session && this.session.pending.has(active.id)
    const resume = returning ? { warning: uncertain ? notice : '' } : null
    this.setData({ section: '' })
    this.post({ action: 'list' }, data => {
      if (!Array.isArray(data.devices)) return this.finish(invalid, true)
      const mine = data.devices.map(deviceView)
      const previous = new Map(this.data.mine.map(d => [d.id, d]))
      if (mine.some(d => !d || stale(d, previous.get(d.id))) ||
          new Set(mine.map(d => d.id)).size !== mine.length) {
        return this.finish(invalid, true)
      }
      this.showDevices(mine, this.data.active && this.data.active.id, '', resume)
    })
  },

  select(e) {
    if (this.data.busy || !this.valid()) return
    const next = this.data.mine[Number(e.detail.value)]
    if (!next || (this.data.active && next.id === this.data.active.id)) return
    this.stop()
    this.showDevices(this.data.mine, next.id)
    this.read()
  },

  toggleJoin() {
    if (this.data.busy || !this.data.active || !this.valid()) return
    this.stop()
    this.setData({ joining: !this.data.joining, editing: false, note: '', code: '', notice: '' })
  },

  editCode(e) {
    if (!this.data.busy && this.session && this.valid()) this.setData({ code: e.detail.value, notice: '' })
  },

  join() {
    const { busy, code, loaded, active, joining } = this.data
    if (busy || !loaded || (active && !joining)) return
    this.setData({ section: 'join' })
    if (!/^\d{6}$/.test(code)) return this.finish('请填写屏幕显示的 6 位加入码。', true)
    this.setData({ code: '' })
    this.post({ action: 'bind', code }, data => {
      const device = deviceView(data.device)
      if (!device) return this.finish(invalid, true)
      const mine = this.data.mine.filter(d => d.id !== device.id).concat(device)
      this.showDevices(mine, device.id, '已加入 ' + device.id + '。')
    })
  },

  toggleNote() {
    if (this.data.busy || !this.data.active || !this.valid()) return
    this.stop()
    this.setData({ editing: !this.data.editing, note: this.data.active.note,
      joining: false, code: '', notice: '' })
  },

  editNote(e) {
    if (!this.data.busy && this.session && this.valid()) this.setData({ note: e.detail.value, notice: '' })
  },

  saveNote() {
    const { busy, editing, active } = this.data
    if (busy || !editing || !active || !this.valid()) return
    const note = this.data.note.trim()
    this.setData({ section: 'device' })
    if (bytes(note) < 0 || note.length > 16) return this.finish('备注限 16 个字符，不能换行。', true)
    const key = this.session.scope + active.id
    try {
      if (note) wx.setStorageSync(key, note)
      else wx.removeStorageSync(key)
    } catch {
      return this.finish('本机未能保存备注，请稍后再试。', true)
    }
    this.showDevices(this.data.mine, active.id, note ? '已在本机保存备注。' : '已清除本机备注。')
  },

  stopPreview() {
    this.previewTicket = null
    if (this.previewTimer != null) clearTimeout(this.previewTimer)
    this.previewTimer = null
  },

  startPreview(matrix) {
    this.stopPreview()
    if (this.closed || this.hidden || typeof wx.createSelectorQuery !== 'function') return
    const ticket = {}
    this.previewTicket = ticket
    wx.createSelectorQuery().in(this).select('#matrix').fields({ node: true }).exec(result => {
      if (this.previewTicket !== ticket) return
      const canvas = result && result[0] && result[0].node
      if (!canvas) return
      canvas.width = 48 * 10
      canvas.height = 16 * 10
      const ctx = canvas.getContext('2d')
      if (!ctx) return
      this.setData({ canvasReady: true })
      let offset = 0
      const paint = () => {
        if (this.previewTicket !== ticket) return
        const rows = frame(matrix, offset)
        ctx.fillStyle = '#181c19'
        ctx.fillRect(0, 0, canvas.width, canvas.height)
        for (const bit of ['0', '1']) {
          ctx.fillStyle = bit === '1' ? '#ff5c36' : '#303a34'
          ctx.beginPath()
          rows.forEach((line, y) => {
            for (let x = 0; x < 48; x++) {
              if (line[x] !== bit) continue
              ctx.moveTo(10 * x + 9, 10 * y + 5)
              ctx.arc(10 * x + 5, 10 * y + 5, 4, 0, 2 * Math.PI)
            }
          })
          ctx.fill()
        }
        if (matrix.width > 48) {
          offset = (offset + 1) % (matrix.width + 16)
          this.previewTimer = setTimeout(paint, 100)
        }
      }
      paint()
    })
  },

  editDraft(e) {
    if (!this.session || !this.valid() || (this.data.busy && this.data.busy !== 'poll')) return
    this.stopPreview()
    const draft = e.detail.value
    const size = bytes(draft)
    const matrix = size > 0 && size <= 1024 && draft.trim() ? layout(draft) : null
    const preview = matrix ? matrix.text : ''
    const replacements = matrix ? matrix.replacements : 0
    const unsupported = replacements > 0 && !draft.includes('?') && !/[^\s?]/.test(preview)
    this.setData({ draft, size, preview, replacements, unsupported, notice: '', canvasReady: false }, () => {
      if (matrix && !unsupported && this.data.draft === draft) this.startPreview(matrix)
    })
  },

  display() {
    const { busy, active, draft } = this.data
    if (busy || !active || !this.valid()) return
    this.stop()
    this.setData({ section: 'device' })
    const size = bytes(draft)
    if (size < 0) return this.finish('请去掉换行、制表符或其他控制字符。', true)
    if (!draft.trim()) return this.finish('请填写要发送的文字。', true)
    if (size > 1024) return this.finish('文字超过 1024 字节，请缩短后再发送。', true)
    const text = this.data.preview
    if (this.data.unsupported || !text.trim()) return this.finish('这些字符暂时无法显示，请换些文字。', true)
    const { id, binding } = active
    const pending = this.session.pending
    const old = pending.get(id)
    const body = old && old.binding === binding && old.text === text ? old :
      { action: 'display', id, binding, text, requestId: requestId() }
    pending.set(id, body)
    this.post(body, data => {
      const next = deviceView(data.device)
      if (!next || next.id !== id || next.binding !== binding || !next.hasText || stale(next, active)) {
        return this.finish(invalid, true)
      }
      pending.delete(id)
      const changed = next.screen !== text
      if (!changed && !next.received) {
        if (data.wake === 'failed') next.wakeHint = '未确认唤醒，屏幕会在下次联网同步时取字。'
        if (data.wake === 'disabled') next.wakeHint = '屏幕会定时取字。未收到唤醒时，空闲补取间隔取决于设备固件，最长约 1 小时。'
        if (data.wake === 'accepted') next.wakeHint = '已发出唤醒通知，等待屏幕确认。'
      }
      this.updateDevice(next, changed ? '云端已有更新的文字，当前显示最新内容。' : '云端已收。', true)
      if (!changed) this.track(next, 0)
    })
  },

  updateDevice(device, notice, sent = false) {
    const active = this.labels(device)
    const mine = this.data.mine.map(d => d.id === active.id ? active : d)
    if (sent) this.stopPreview()
    this.finish(notice, false, { active, mine, tracking: false, ...(sent ? emptyDraft() : {}) })
  },

  track(device, step) {
    if (this.hidden || this.closed || this.data.busy || step >= delays.length ||
        (device.received && device.shown && device.saved)) return
    this.setData({ tracking: true })
    this.timer = setTimeout(() => {
      this.timer = null
      const active = this.data.active
      if (this.closed || this.hidden || this.data.busy || !active ||
          active.id !== device.id || active.binding !== device.binding || active.seq !== device.seq) return
      this.readBack(device, step)
    }, delays[step])
  },

  read() {
    if (this.data.busy || !this.data.active) return
    this.readBack(this.data.active, -1)
  },

  readBack(device, step) {
    const { id, binding, seq } = device
    this.setData({ section: 'device' })
    this.post({ action: 'read', id, binding }, data => {
      const next = deviceView(data.device)
      if (!next || next.id !== id || next.binding !== binding || stale(next, device)) return this.finish(invalid, true)
      const changed = next.seq > seq
      this.updateDevice(next, changed ? '有更新的文字，已切换到最新内容。' : '')
      if (step >= 0 && !changed) this.track(next, step + 1)
    }, step >= 0)
  },

  leave() {
    if (this.data.busy || !this.data.active || !this.valid()) return
    this.stop()
    const { id, binding } = this.data.active
    const session = this.session
    this.setData({ busy: 'confirm', section: 'device', notice: '' })
    wx.showModal({
      title: '退出这台设备？',
      content: '退出 ' + id + ' 后，其他成员仍可使用。最后一人退出会清除云端文字，屏上已保存的文字会保留。再次加入需重新取码。',
      confirmText: '确认退出', confirmColor: '#be381c',
      fail: () => { if (!this.closed && this.session === session && this.valid()) this.finish('未完成确认。', true) },
      success: result => {
        if (this.closed || this.session !== session || !this.valid()) return
        if (!result.confirm) return this.finish('')
        this.post({ action: 'unbind', id, binding }, data => {
          if (data.released !== id) return this.finish(invalid, true)
          this.showDevices(this.data.mine.filter(d => d.id !== id), '', '已退出 ' + id + '。')
        })
      }
    })
  },

  post(body, accept, auto = false) {
    const login = body.action === 'login'
    if (this.closed || (!login && !this.valid())) return
    this.stop()
    const header = { 'content-type': 'application/json' }
    if (!login) header.Authorization = 'Bearer ' + this.session.token
    this.setData({ busy: auto ? 'poll' : body.action, notice: '', problem: false })
    const ticket = {}
    this.inFlight = ticket
    const task = wx.request({
      url: login ? endpoint : devicesEndpoint, method: 'POST', timeout: 12000,
      header, data: body,
      fail: () => {
        if (this.closed || this.inFlight !== ticket) return
        this.inFlight = null
        this.task = null
        if (!login && !this.valid()) return
        this.finish(body.action === 'display' ? '发送结果未确认。可刷新查看，或原文重试。' :
          '连接失败，请检查网络后重试。', true)
      },
      success: res => {
        if (this.closed || this.inFlight !== ticket) return
        this.inFlight = null
        this.task = null
        if (!login && !this.valid()) return
        const status = res.statusCode
        const data = res.data
        const error = data && data.ok === false && data.error
        if (status === 401) return this.reset(expired)
        if (status === 410) return this.reset('服务暂不可用，请稍后再试。')
        if (status === 429) {
          return this.finish(body.action === 'bind' && error === 'rate_limited' ?
            '加入码尝试过多，请等 2 分钟后重新取码。' : '操作过于频繁，请稍后再试。', true)
        }
        if (status === 403 && error === 'forbidden') {
          if (body.action === 'bind') return this.finish('加入码无效或已过期，请在设备上重新获取。', true)
          this.stopPreview()
          return this.finish('无法访问该设备，请刷新列表。', true,
            { mine: [], active: null, loaded: false, ...emptyDraft(), note: '', code: '', section: '' })
        }
        if (status === 409) {
          if (body.action === 'display' && (error === 'superseded' || error === 'id_conflict')) {
            // The old key is terminal. Preserve the draft and wait for a deliberate new send.
            this.session.pending.delete(body.id)
            return this.finish(error === 'superseded' ?
              '已有更新的文字。请先刷新查看，确定要替换时再点发送。' :
              '这次发送未完成，请刷新后重新发送。', true)
          }
          if (error === 'members_full') return this.finish('这台设备的共享人数已满。', true)
          if (error === 'already_joined') return this.finish('已加入这台设备，请刷新查看。', true)
          return this.finish('设备状态已变化，请刷新后重试。', true)
        }
        if (status !== 200 || !data || data.ok !== true) return this.finish(invalid, true)
        accept(data)
      }
    })
    if (this.inFlight === ticket) this.task = task
  }
})
