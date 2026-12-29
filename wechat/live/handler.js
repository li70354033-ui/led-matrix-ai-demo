'use strict'

const { createHash, timingSafeEqual } = require('node:crypto')
const TABLE = 'd1-20b3-shared'

function isPanel(authorization, digest) {
  const match = typeof authorization === 'string' && /^Bearer ([0-9a-f]{64})$/.exec(authorization)
  return !!match && /^[a-f0-9]{64}$/.test(digest) &&
    timingSafeEqual(createHash('sha256').update(match[1]).digest(), Buffer.from(digest, 'hex'))
}

function makeLive({ db, config, core, authenticate, now = Date.now }) {
  const { run, until, panelHash } = config
  if (!/^[a-f0-9]{12}$/.test(run) || !Number.isSafeInteger(until)) throw Error('invalid_configuration')
  const { ok, fail, bad } = core
  const table = db.collection(TABLE)
  const sessions = db.collection('d1-20b1-test')
  const key = 'shared-' + run
  async function identify(auth) {
    return authenticate(auth, { get: async k => {
      const item = (await sessions.doc(k).get()).data[0]
      if (item?.until instanceof Date) item.until = item.until.getTime()
      return item
    } }, now)
  }
  const closed = () => fail(410, 'closed')
  const down = () => fail(503, 'unavailable')

  // One document per small test batch keeps the code index and membership update atomic.
  // Concurrent writers must re-read and recheck the latest membership before retrying.
  return async function route(body, auth) {
    try {
      if (!body || typeof body !== 'object' || Array.isArray(body) || !Object.hasOwn(body, 'action')) return bad()
      const expiredCleanup = body.action === 'close' && Object.keys(body).length === 1 && isPanel(auth, panelHash)
      if (now() >= until && !expiredCleanup) return closed()
      const panel = ['init', 'status', 'pair', 'close'].includes(body.action)
      if (panel && !isPanel(auth, panelHash)) return fail(401, 'unauthorized')
      const session = panel ? null : await identify(auth)
      if (session?.status) return session
      for (let attempt = 0; attempt < 8; attempt++) {
        const row = (await table.doc(key).get()).data[0]
        if (row && (row.run !== run || !Number.isSafeInteger(row.version))) return down()
        if (row?.state === 'closed') return closed()
        if (body.action === 'init') {
          if (Object.keys(body).length !== 1) return bad()
          if (!row) {
            try { await table.add({ _id: key, run, version: 0, state: JSON.stringify(core.fresh()) }) }
            catch {
              const concurrent = (await table.doc(key).get()).data[0]
              if (concurrent?.run !== run || concurrent.state === 'closed') return down()
            }
          }
          return ok({ ready: true })
        }
        if (!row) return down()
        const state = JSON.parse(row.state)
        const time = now()
        if (time >= until && !expiredCleanup) return closed()
        if (session && session.until <= time) return fail(401, 'expired')
        const result = expiredCleanup && time >= until ? { ...ok({ closed: true }), write: true } :
          panel ? core.panel(state, body, time, until) : core.phone(state, body, session.uid, time)
        const { status, data, write } = result
        if (!write) return { status, data }
        const version = row.version
        const next = body.action === 'close' ? 'closed' : JSON.stringify(state)
        if (now() >= until && !expiredCleanup) return closed()
        if (session && session.until <= now()) return fail(401, 'expired')
        const saved = await table.where({ _id:key, run, version }).update({ version:version + 1, state:next })
        if (saved.updated === 1) return { status, data }
        if (saved.updated !== 0) return down()
      }
      return fail(409, 'conflict')
    } catch { return down() }
  }
}
module.exports = { TABLE, makeLive }
