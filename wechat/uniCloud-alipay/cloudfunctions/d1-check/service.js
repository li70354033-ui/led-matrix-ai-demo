'use strict'

const { createHash, randomBytes } = require('node:crypto')

const SESSION_SECONDS = 15 * 60
const MARKER_MS = 60 * 60 * 1000
const fingerprint = input => createHash('sha256').update(input).digest('hex').slice(0, 31)
const fail = (status, error) => ({ status, data: { ok: false, error } })
const ok = payload => ({ status: 200, data: { ok: true, ...payload } })
const bad = () => fail(400, 'bad_request')

// Shared by the marker and device services. Never use the short display alias as a key.
async function authenticate(authorization, store, now = Date.now) {
  const match = typeof authorization === 'string' && /^Bearer ([a-f0-9]{64})$/.exec(authorization)
  if (!match) return fail(401, 'unauthorized')
  const session = await store.get('s' + fingerprint(match[1]))
  if (!session || typeof session.uid !== 'string' || !/^[a-f0-9]{31}$/.test(session.uid)) return fail(401, 'unauthorized')
  if (!Number.isFinite(session.until) || session.until <= now()) return fail(401, 'expired')
  return { uid: session.uid, until: session.until }
}

// Only code2Session can supply the identity. No client-supplied storage key is ever read.
function service({ appId, exchange, store, now = Date.now }) {
  return async (body, authorization) => {
    try {
      if (!body || Array.isArray(body) || typeof body !== 'object') return bad()
      const { action } = body
      if (action === 'login') {
        if (Object.keys(body).length !== 2 || typeof body.code !== 'string' ||
            !/^[!-~]{1,512}$/.test(body.code)) return bad()
        const openid = await exchange(body.code)
        if (typeof openid !== 'string' || !/^[A-Za-z0-9_-]{8,128}$/.test(openid)) {
          return fail(502, 'wx_failed')
        }
        const uid = fingerprint('d1-20b1:' + appId + ':' + openid)
        const token = randomBytes(32).toString('hex')
        const time = now()
        await store.cleanup(time)
        await store.put('s' + fingerprint(token), { uid, until: time + SESSION_SECONDS * 1000 })
        return ok({ mode: 'wechat', who: uid.slice(0, 12).toUpperCase(), token, ttl: SESSION_SECONDS })
      }

      if (!['read', 'write', 'clear'].includes(action) ||
          !Object.keys(body).every(k => k === 'action' || (action === 'read' && k === 'owner'))) return bad()
      const session = await authenticate(authorization, store, now)
      if (session.status) return session

      if (Object.hasOwn(body, 'owner')) {
        if (typeof body.owner !== 'string' || !/^[A-F0-9]{12}$/.test(body.owner)) return bad()
        if (body.owner !== session.uid.slice(0, 12).toUpperCase()) return fail(403, 'forbidden')
      }
      const key = 'm' + session.uid
      if (action === 'clear') {
        await store.remove(key)
        return ok({ marker: null })
      }
      if (action === 'write') {
        const marker = randomBytes(4).toString('hex').toUpperCase()
        await store.put(key, { marker, until: now() + MARKER_MS })
        return ok({ marker })
      }
      const item = await store.get(key)
      return ok({ marker: item && item.until > now() ? item.marker : null })
    } catch {
      // Never expose upstream URLs, WeChat payloads or database diagnostics.
      return fail(503, 'unavailable')
    }
  }
}

module.exports = { service, authenticate }
