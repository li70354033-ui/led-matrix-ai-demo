'use strict'

const { createHmac, randomBytes, randomInt } = require('node:crypto')

const IDS = Object.freeze(['SIM-01', 'SIM-02'])
const PAIR_MS = 120000
const MAX_TRIES = 5
const empty = () => ({
  version: 0, owner: '', binding: 0, screen: '',
  proof: '', expires: 0, tries: 0
})

const ok = data => ({ status: 200, data: { ok: true, ...data } })
const fail = (status, error) => ({ status, data: { ok: false, error } })
const denied = () => fail(403, 'forbidden')
const bad = () => fail(400, 'bad_request')
const shape = (body, ...keys) => Object.keys(body).length === keys.length + 1 &&
  keys.every(k => Object.hasOwn(body, k))
const view = (id, row) => ({ id, binding: row.binding, screen: row.screen })

// One isolated test run owns both simulated screens. Nothing here sends a message.
// Pairing is a physical-side capability. It is intentionally absent from "request".
function devices({ authenticate, store, now = Date.now, signCode, textPattern = /^[A-Z0-9 -]{1,6}$/ }) {
  const secret = randomBytes(32)
  const issued = new Set()
  const sign = signCode || ((id, code) => createHmac('sha256', secret)
    .update([id, code].join('/')).digest('hex'))
  const save = (id, row, changes) => store.swap(id, row.version,
    { ...changes, version: row.version + 1 })

  async function pair(id) {
    if (!IDS.includes(id)) throw Error('unknown_simulator')
    const row = await store.read(id)
    if (row.owner !== '') throw Error('already_owned')
    let code
    do { code = String(randomInt(1000000)).padStart(6, '0') } while (issued.has(code))
    issued.add(code)
    const expires = now() + PAIR_MS
    const proof = sign(id, code, row)
    if (!await save(id, row, { proof, expires, tries: MAX_TRIES })) throw Error('pair_conflict')
    return code
  }

  async function claim(id, code, row, session) {
    if (row.owner !== '' || !row.proof || !Number.isSafeInteger(row.tries) || row.tries <= 0 ||
        !Number.isFinite(row.expires) || row.expires <= now()) return denied()
    if (sign(id, code, row) !== row.proof) {
      // Concurrent wrong guesses count separately, never against a replacement code.
      const proof = row.proof
      for (let attempt = 0; attempt < MAX_TRIES; attempt++) {
        if (row.proof !== proof || row.tries <= 0 || row.expires <= now()) return denied()
        if (session.until <= now()) return fail(401, 'expired')
        const tries = row.tries - 1
        if (await save(id, row, { tries, proof: tries ? proof : '' })) return denied()
        row = await store.read(id)
      }
      return denied()
    }
    const next = { ...empty(), binding: row.version + 1, owner: session.uid }
    // Exactly one conditional update both consumes the code and sets the owner.
    if (!await save(id, row, next)) return denied()
    return ok({ device: view(id, next) })
  }

  async function request(body, authorization) {
    try {
      const session = await authenticate(authorization)
      if (session.status) return session
      if (!body || typeof body !== 'object' || Array.isArray(body) ||
          !Object.hasOwn(body, 'action')) return bad()
      const { id, action, binding, text } = body
      if (action === 'list' && shape(body)) {
        const rows = await Promise.all(IDS.map(key => store.read(key)))
        if (session.until <= now()) return fail(401, 'expired')
        return ok({ devices: IDS.flatMap((key, i) =>
          rows[i].owner === session.uid ? [view(key, rows[i])] : []) })
      }
      if (!IDS.includes(id)) return bad()
      if (action === 'bind') {
        if (!shape(body, 'id', 'code') || typeof body.code !== 'string' || !/^\d{6}$/.test(body.code)) return bad()
      } else {
        if (!['read', 'display', 'unbind'].includes(action) ||
            !Number.isSafeInteger(binding) || binding <= 0) return bad()
        if (action === 'display') {
          if (!shape(body, 'id', 'binding', 'text') || typeof text !== 'string' ||
              !textPattern.test(text) || !text.trim()) return bad()
        } else if (!shape(body, 'id', 'binding')) return bad()
      }
      const row = await store.read(id)
      if (session.until <= now()) return fail(401, 'expired')
      if (action === 'bind') return await claim(id, body.code, row, session)
      if (row.owner !== session.uid || row.binding !== binding) return denied()
      if (action === 'read') return ok({ device: view(id, row) })
      const next = action === 'unbind' ? empty() : { screen: text }
      // No stale retry against a later binding, even if the same user reclaims it.
      if (!await save(id, row, next)) return fail(409, 'conflict')
      return action === 'unbind' ? ok({ released: id }) : ok({ device: view(id, { ...row, screen: text }) })
    } catch {
      return fail(503, 'unavailable')
    }
  }

  return { pair, request }
}

module.exports = { devices, IDS, empty, PAIR_MS, MAX_TRIES }
