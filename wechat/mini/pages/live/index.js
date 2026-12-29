const { endpoint, devicesEndpoint } = require('../../config')

const isScreen = id => typeof id === 'string' && /^SIM-(?:0[1-9]|[1-9][0-9])$/.test(id)
const secure = /^https:\/\/[a-z0-9.-]+\/[a-zA-Z0-9._~/-]+$/
const configured = secure.test(endpoint) && secure.test(devicesEndpoint) &&
  endpoint.split('/')[2] === devicesEndpoint.split('/')[2] && endpoint !== devicesEndpoint
const content = /^[\u4e00-\u9fffA-Za-z0-9 -]{1,6}$/
const expired = '登录已过期，请重新验证微信身份。'
const invalid = '未取得有效结果，请刷新后再试。'

function cleared() {
  return {
    who: '', mine: [], active: null, joining: false, testing: false, target: '',
    code: '', draft: '', busy: '', loaded: false,
    notice: '', problem: false, section: ''
  }
}

function deviceView(d) {
  if (!d || !isScreen(d.id) || !Number.isSafeInteger(d.binding) || d.binding < 1 ||
      !Number.isSafeInteger(d.members) || d.members < 1 ||
      typeof d.screen !== 'string' || (d.screen && !content.test(d.screen))) return null
  return { id: d.id, binding: d.binding, screen: d.screen, members: d.members }
}

function roster(mine, preferred) {
  return {
    mine, loaded: true, code: '', draft: '', target: '', joining: false, testing: false,
    active: mine.find(d => d.id === preferred) || mine[0] || null
  }
}

Page({
  data: Object.assign(cleared(), {
    configured,
    dots: ['1111111', '1100011', '1010101', '1001001', '1111111']
      .map((line, idx) => ({ idx, bits: line.split('').map((bit, col) => ({ on: bit === '1', col })) }))
  }),

  onShow() {
    if (this.data.who && !this.data.busy) this.valid()
  },

  onUnload() {
    this.closed = true
    this.session = null
    if (this.task) this.task.abort()
    this.task = null
  },

  reset(notice) {
    this.session = null
    this.setData(Object.assign(cleared(), { notice, problem: !!notice }))
  },

  leave() {
    if (!this.data.busy) this.reset('')
  },

  valid() {
    if (this.session && this.session.until > Date.now()) return true
    this.reset(expired)
    return false
  },

  finish(notice, problem = false, fields = {}) {
    this.setData(Object.assign({ busy: '', notice, problem }, fields))
  },

  login() {
    if (this.closed || this.data.busy || this.session) return
    if (!configured) return this.reset('测试服务尚未配置。')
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
          // A view never receives the session token, a login code, or a full response.
          this.session = { token: data.token, until: start + data.ttl * 1000 }
          this.setData({ who: data.who })
          this.list()
        })
      }
    })
  },

  refresh() {
    if (!this.data.busy) this.list()
  },

  list() {
    this.setData({ section: '' })
    this.post({ action: 'list' }, data => {
      if (!Array.isArray(data.devices) || data.devices.length > 99) return this.finish(invalid, true)
      const mine = data.devices.map(deviceView)
      if (mine.includes(null) || new Set(mine.map(d => d.id)).size !== mine.length) {
        return this.finish(invalid, true)
      }
      this.finish('', false, roster(mine, this.data.active && this.data.active.id))
    })
  },

  selectMine(e) {
    if (this.data.busy) return
    const active = this.data.mine.find(d => d.id === e.currentTarget.dataset.id)
    if (active) this.setData({ active, draft: '', notice: '' })
  },

  toggleJoin() {
    if (!this.data.busy && this.data.active) {
      this.setData({ joining: !this.data.joining, code: '', notice: '' })
    }
  },

  toggleTest() {
    if (!this.data.busy) this.setData({ testing: !this.data.testing, target: '', notice: '' })
  },

  editTarget(e) {
    if (!this.data.busy) this.setData({ target: e.detail.value, notice: '' })
  },

  editCode(e) {
    if (!this.data.busy) this.setData({ code: e.detail.value, notice: '' })
  },

  editDraft(e) {
    if (!this.data.busy) this.setData({ draft: e.detail.value, notice: '' })
  },

  bindScreen() {
    const { busy, code, loaded, active, joining } = this.data
    if (busy || !loaded || (active && !joining)) return
    this.setData({ section: 'bind' })
    if (!/^\d{6}$/.test(code)) return this.finish('请输入模拟屏上的 6 位加入码。', true)
    this.setData({ code: '' })
    this.post({ action: 'bind', code }, data => {
      const device = deviceView(data.device)
      if (!device) return this.finish(invalid, true)
      const mine = this.data.mine.filter(d => d.id !== device.id).concat(device)
      this.finish('已加入 ' + device.id + '。', false,
        Object.assign(roster(mine, device.id), { section: 'mine' }))
    })
  },

  check() {
    const { busy, target, testing, loaded, mine } = this.data
    if (busy || !testing || !loaded) return
    this.setData({ section: 'check' })
    const id = target.trim().toUpperCase()
    if (!isScreen(id)) return this.finish('请输入要检查的模拟屏编号。', true)
    if (mine.some(d => d.id === id)) return this.finish('你已加入这台屏，请检查未加入的屏。', true)
    this.post({ action: 'check', id }, () => {
      this.finish('未确认访问被拒绝，请停止测试并反馈。', true)
    })
  },

  read() {
    if (this.data.busy || !this.data.active) return
    this.setData({ section: 'mine' })
    this.readBack(this.data.active)
  },

  display() {
    const { busy, active, draft } = this.data
    if (busy || !active) return
    this.setData({ section: 'mine' })
    const text = draft.trim()
    if (!content.test(text)) return this.finish('请输入 1 至 6 个汉字、英文字母、数字、空格或短横线。', true)
    const { id, binding } = active
    this.post({ action: 'display', id, binding, text }, data => {
      const device = deviceView(data.device)
      if (!device || device.id !== id || device.binding !== binding || device.screen !== text) {
        return this.finish(invalid, true)
      }
      this.readBack(active, text)
    })
  },

  readBack({ id, binding }, expected) {
    this.post({ action: 'read', id, binding }, data => {
      const active = deviceView(data.device)
      if (!active || active.id !== id || active.binding !== binding) return this.finish(invalid, true)
      const mine = this.data.mine.map(d => d.id === id ? active : d)
      if (expected && active.screen !== expected) {
        return this.finish('已发送，回读时屏幕内容已更新。上方为最新文字。', false, { active, mine, draft: '' })
      }
      this.finish(expected ? '已发送，回读一致。' : '已读取模拟屏内容。', false,
        { active, mine, draft: expected ? '' : this.data.draft })
    })
  },

  unbind() {
    if (this.data.busy || !this.data.active || !this.valid()) return
    const { id, binding } = this.data.active
    this.setData({ busy: 'confirm', section: 'mine', notice: '' })
    wx.showModal({
      title: '退出 ' + id + ' 共享？',
      content: '只退出你在这台屏的共享，其他成员仍可使用。最后一人退出时清空屏幕。',
      confirmText: '确认退出', confirmColor: '#be381c',
      fail: () => { if (!this.closed) this.finish('未完成确认。', true) },
      success: result => {
        if (this.closed) return
        if (!result.confirm) return this.finish('')
        this.post({ action: 'unbind', id, binding }, data => {
          if (data.released !== id) return this.finish(invalid, true)
          const next = roster(this.data.mine.filter(d => d.id !== id))
          this.finish('已退出 ' + id + ' 共享。', false, Object.assign(next, { section: '' }))
        })
      }
    })
  },

  post(body, accept) {
    const login = body.action === 'login'
    if (this.closed || (!login && !this.valid())) return
    const header = { 'content-type': 'application/json' }
    if (!login) header.Authorization = 'Bearer ' + this.session.token
    this.setData({ busy: body.action, notice: '', problem: false })
    this.task = wx.request({
      url: login ? endpoint : devicesEndpoint, method: 'POST', timeout: 12000,
      header, data: body,
      fail: () => {
        if (this.closed) return
        this.task = null
        this.finish('未收到网络确认，请检查连接后刷新。', true)
      },
      success: res => {
        if (this.closed) return
        this.task = null
        if (!login && !this.valid()) return
        const status = res.statusCode
        const data = res.data
        const error = data && data.ok === false && data.error
        if (status === 401) return this.reset(expired)
        if (status === 410) return this.reset('本次模拟测试已结束。')
        if (status === 403 && error === 'forbidden') {
          if (body.action === 'check') return this.finish(body.id + ' 访问已被拒绝。')
          if (body.action === 'bind') return this.finish('加入码无效或已过期，请重新取码。', true)
          return this.finish('无权操作该屏，请刷新设备列表。', true, Object.assign(roster([]), { section: '', loaded: false }))
        }
        if (status === 429 && error === 'rate_limited') {
          return this.finish('加入码连续输错 5 次，请等 2 分钟后重新取码。', true)
        }
        if (status === 409) {
          if (error === 'already_joined') return this.finish('你已加入这台屏，请刷新查看。', true)
          if (error === 'unavailable_target') return this.finish('该屏无人加入或你已加入，请刷新后核对。', true)
          return this.finish('设备状态已变更，请刷新后重试。', true)
        }
        if (status !== 200 || !data || data.ok !== true) return this.finish(invalid, true)
        accept(data)
      }
    })
  }
})
