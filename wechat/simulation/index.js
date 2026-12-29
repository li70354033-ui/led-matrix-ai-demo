'use strict'

const { randomBytes } = require('node:crypto')
const { cloudStore } = require('./store')
const { runScenario } = require('./scenario')

// Admin-run suite only. Never interpret caller-supplied identity, device, or operation.
exports.main = async (_event, context) => {
  if (context?.SOURCE !== 'server') return { ok: false, error: 'admin_only' }
  const run = randomBytes(8).toString('hex')
  const store = cloudStore(uniCloud.database(), run)
  let frames
  let clean = false
  let failure = 'setup'
  try {
    await store.init()
    failure = 'scenario'
    frames = await runScenario(require('./service'), store)
    failure = ''
  } catch (e) {
    if (/^[a-z_]{1,24}$/.test(e?.message || '')) failure = e.message
  } finally {
    clean = await store.clean()
  }
  if (!clean || failure) return { ok: false, run, failure, clean }
  return { ok: true, suite: 'd1-20b2', frames, clean }
}
