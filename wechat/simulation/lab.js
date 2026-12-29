'use strict'

const { randomBytes } = require('node:crypto')
const { devices } = require('./devices')

// Only the fixed test runner can impersonate these two simulated accounts.
// Production WeChat codes, accounts, keys and the B1 database are never consulted.
function lab({ service, authenticate }, store) {
  let offset = 0
  const now = () => Date.now() + offset
  const sessions = new Map()
  const codes = new Map()
  const authStore = {
    get: key => sessions.get(key),
    put: (key, data) => sessions.set(key, data),
    cleanup(time) {
      for (const [key, row] of sessions) if (row.until <= time) sessions.delete(key)
    }
  }
  const login = service({
    appId: 'simulation-only', store: authStore, now,
    exchange(code) {
      const fakeId = codes.get(code)
      codes.delete(code)
      return fakeId
    }
  })
  async function signIn(account) {
    if (!['A', 'B'].includes(account)) throw Error('invalid_account')
    const code = randomBytes(16).toString('hex')
    codes.set(code, 'simulated_wechat_' + account)
    const result = await login({ action: 'login', code })
    if (result.status !== 200) throw Error('login_failed')
    const token = 'Bearer ' + result.data.token
    return body => sim.request(body, token)
  }
  const sim = devices({ store, now, authenticate: auth => authenticate(auth, authStore, now) })
  return { ...sim, signIn, advance(ms) { offset += ms } }
}

module.exports = { lab }
