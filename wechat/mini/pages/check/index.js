const { endpoint } = require('../../config')
const configured = Boolean(endpoint)
const idPattern = /^[A-F0-9]{12}$/
const markPattern = /^[A-F0-9]{8}$/
const messages = {
  wx_failed: '微信暂时无法验证身份，请重试。',
  unavailable: '测试服务暂时不可用，请稍后重试。',
  not_ready: '测试服务尚未配置完成。',
  denied: '当前账号没有内测权限，请联系管理员。',
  unauthorized: '请重新验证微信身份。',
  expired: '本次登录已过期，请重新验证。',
  bad_request: '请求未通过检查，请核对配置后重试。'
}

function validEndpoint(url) {
  // An endpoint is a fixed build setting, never supplied by a QR code or page option.
  return typeof url === 'string' &&
    /^(?:https:\/\/[a-z0-9.-]+|http:\/\/(?:localhost|127\.0\.0\.1))(?::[0-9]{1,5})?(?:\/[a-z0-9._~/-]*)?$/i.test(url)
}

function cleared() {
  return {
    who: '', marker: '', markerResult: '', markerWarning: false,
    other: '', isolation: '', isolationWarning: false,
    credential: '未检测', service: configured ? '待连接' : '未配置',
    checked: '', notice: configured ? '' : '当前仅检测微信能否返回临时凭证，身份尚无法核验。',
    problem: false
  }
}

function checked() {
  const now = new Date()
  return [now.getHours(), now.getMinutes(), now.getSeconds()].map(n => ('0' + n).slice(-2)).join(':')
}

Page({
  data: Object.assign(cleared(), {
    configured, busy: '',
    dots: ['1111111', '1100011', '1010101', '1001001', '1111111']
      .map((line, idx) => ({ idx, bits: line.split('').map((bit, col) => ({ on: bit === '1', col })) }))
  }),

  onShow() {
    if (this.data.who && !this.data.busy) this.sessionValid()
  },

  onUnload() {
    this.closed = true
    this.session = null
    if (this.request) this.request.abort()
    this.request = null
  },

  leave() {
    if (this.data.busy) return
    this.session = null
    this.setData(cleared())
  },

  sessionValid() {
    if (this.session && this.session.until > Date.now()) return true
    this.session = null
    this.setData(Object.assign(cleared(), { notice: messages.expired, problem: true, busy: '' }))
    return false
  },

  login() {
    if (this.data.busy) return
    this.session = null
    this.setData(Object.assign(cleared(), { busy: 'login', credential: '检测中', notice: '' }))
    const failed = () => {
      if (!this.closed) this.finish({
        credential: '未取得', notice: '请检查网络和小程序账号，重试微信登录。', problem: true
      })
    }
    if (configured && !validEndpoint(endpoint)) {
      this.finish({ credential: '未检测', notice: '服务地址不符合要求，请检查项目配置。', problem: true })
      return
    }
    if (typeof wx.getAccountInfoSync === 'function') {
      let app
      try { app = wx.getAccountInfoSync().miniProgram } catch { return failed() }
      if (!app || !/^wx[0-9a-f]{16}$/i.test(app.appId || '')) {
        this.finish({ credential: '未检测', notice: '请在开发者工具中选用已注册的小程序 AppID，再重新编译。', problem: true })
        return
      }
    }
    wx.login({
      timeout: 10000,
      fail: failed,
      success: result => {
        if (this.closed) return
        if (!result || typeof result.code !== 'string' || !result.code.trim()) return failed()
        if (!configured) {
          this.finish({ credential: '已取得', notice: '临时凭证已丢弃。未连接测试服务，身份尚未核验。' })
          return
        }
        this.setData({ credential: '已取得', service: '核验中' })
        this.send({ action: 'login', code: result.code })
      }
    })
  },

  copy() {
    if (!this.data.busy && this.sessionValid()) wx.setClipboardData({ data: this.data.who })
  },

  edit(event) {
    this.setData({ other: event.detail.value.trim().toUpperCase(), isolation: '' })
  },

  own(event) {
    const action = event.currentTarget.dataset.action
    if (!['write', 'read', 'clear'].includes(action) || this.data.busy || !this.sessionValid()) return
    this.setData({ busy: action, markerResult: '', markerWarning: false, notice: '' })
    this.send({ action })
  },

  isolate() {
    if (this.data.busy || !this.sessionValid()) return
    const owner = this.data.other
    if (!idPattern.test(owner) || owner === this.data.who) {
      this.setData({ isolation: '请输入另一位体验者的 12 位代号。', isolationWarning: true })
      return
    }
    this.setData({ busy: 'other', isolation: '', notice: '' })
    this.send({ action: 'read', owner })
  },

  send(data) {
    const header = { 'content-type': 'application/json' }
    if (data.action !== 'login') header.Authorization = 'Bearer ' + this.session.token
    const started = Date.now()
    this.request = wx.request({
      url: endpoint, method: 'POST', header, data, timeout: 12000,
      success: response => {
        if (this.closed || (data.action !== 'login' && !this.sessionValid())) return
        this.handle(response.statusCode, response.data, started)
      },
      fail: () => {
        if (!this.closed) this.failed('连接失败，请检查手机网络及合法域名，稍后重试。')
      }
    })
  },

  handle(status, body, started) {
    const action = this.data.busy
    const error = body && body.ok === false ? body.error : null
    if (status === 401 || error === 'expired' || error === 'unauthorized') {
      this.session = null
      this.finish(Object.assign(cleared(), { notice: messages.unauthorized, problem: true }))
      return
    }
    const service = '已响应 · ' + (Date.now() - started) + ' ms'
    if (action === 'other') {
      if (status === 403 && error === 'forbidden') {
        this.finish({ service, isolation: '访问已被拒绝。请确认对方的代号填写正确。', isolationWarning: false })
      } else if (status >= 200 && status < 300 && body && body.ok === true) {
        this.finish({ service, isolation: '隔离异常，服务允许访问。请停止内测并联系管理员。', isolationWarning: true })
      } else {
        this.failed('未得到明确的权限拒绝，无法确认隔离。')
      }
      return
    }
    if (status !== 200 || !body || body.ok !== true) {
      const known = typeof error === 'string' && Object.prototype.hasOwnProperty.call(messages, error)
      this.failed(known ? messages[error] : '未收到有效结果，请重试。')
      return
    }
    if (action === 'login') {
      if (body.mode !== 'wechat' || typeof body.who !== 'string' || !idPattern.test(body.who) ||
          typeof body.token !== 'string' || !/^[!-~]+$/.test(body.token) ||
          !Number.isInteger(body.ttl) || body.ttl <= 0 || started + body.ttl * 1000 <= Date.now()) {
        this.failed('未通过微信身份核验，请检查测试服务。')
        return
      }
      // Do not bind credentials to view data or persist them across page loads.
      this.session = { token: body.token, until: started + body.ttl * 1000 }
      this.finish({ service, who: body.who, notice: '身份已核验。请在下方写入或读取标记。' })
      return
    }
    const marker = body.marker
    const valid = typeof marker === 'string' && markPattern.test(marker)
    if ((!valid && marker !== null) || (action === 'write' && !valid) || (action === 'clear' && marker !== null)) {
      this.failed('测试标记格式异常，结果未确认。')
      return
    }
    const mismatch = action === 'read' && Boolean(this.data.marker) && this.data.marker !== marker
    const result = action === 'write' ? '已写入。请点「读取」核对。' :
      action === 'clear' ? '本人标记已清除。' : mismatch ? '读取结果有变化，请核对是否有人更新了标记。' :
      !marker ? '当前没有标记。' : this.data.marker ? '标记一致。' : '已读取本人标记。'
    this.finish({ service, marker: marker || '', markerResult: result, markerWarning: mismatch })
  },

  failed(message) {
    const result = { service: '检查失败' }
    if (this.data.busy === 'other') {
      Object.assign(result, { isolation: message, isolationWarning: true })
    } else if (this.data.busy === 'login') {
      Object.assign(result, { notice: message, problem: true })
    } else {
      Object.assign(result, { markerResult: message, markerWarning: true })
    }
    this.finish(result)
  },

  finish(values) {
    this.request = null
    this.setData(Object.assign({ busy: '', checked: checked() }, values))
  }
})
