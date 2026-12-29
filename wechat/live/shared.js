'use strict'

const { randomBytes, randomInt, createHmac } = require('node:crypto')

const IDS = Object.freeze(['SIM-01', 'SIM-02'])
const TTL = 120000
const MAX_ERRORS = 5
const TEXT = /^[\u4e00-\u9fffA-Za-z0-9 -]{1,6}$/
const hex = n => randomBytes(n).toString('hex')
const ok = payload => ({ status: 200, data: { ok: true, ...payload } })
const fail = (status, error) => ({ status, data: { ok: false, error } })
const denied = () => fail(403, 'forbidden')
const bad = () => fail(400, 'bad_request')
const only = (body, ...keys) => Object.keys(body).length === keys.length + 1 &&
  keys.every(k => Object.hasOwn(body, k))

function fresh(ids = IDS) {
  return {
    secret: hex(32), next: 0, issued: [], attempts: {},
    screens: ids.map(id => ({ id, members: {}, screen: '', updated: 0, checks: 0, invite: null }))
  }
}
const size = d => Object.keys(d.members).length
const view = (d, uid) => ({ id: d.id, binding: d.members[uid], members: size(d), screen: d.screen })
const proof = (state, code) => createHmac('sha256', state.secret).update(code).digest('hex')
const changed = response => ({ ...response, write: true })

function panel(state, body, now, until) {
  if (body.action === 'status' && only(body)) {
    return ok({ now, until, devices: state.screens.map(d => {
      const invite = d.invite?.expires > now ? d.invite : null
      return { id: d.id, members: size(d), bound: size(d) > 0, screen: d.screen, updated: d.updated,
        checks: d.checks, tag: invite?.tag || '', expires: invite?.expires || 0 }
    }) })
  }
  if (body.action === 'close' && only(body)) {
    if (state.screens.some(size)) return fail(409, 'members_present')
    return changed(ok({ closed: true }))
  }
  if (body.action !== 'pair' || !only(body, 'id')) return bad()
  const d = state.screens.find(item => item.id === body.id)
  if (!d) return bad()
  if (state.issued.length >= 500) return fail(429, 'rate_limited')
  let code, digest
  do {
    code = String(randomInt(1000000)).padStart(6, '0')
    digest = proof(state, code)
  } while (state.issued.includes(digest))
  // Never reissue a code in this run, even after another screen replaces its invite.
  state.issued.push(digest)
  const expires = Math.min(now + TTL, until)
  const tag = hex(8)
  d.invite = { digest, expires, tag }
  return changed(ok({ now, tag, expires, code }))
}

function join(state, body, uid, now) {
  if (!only(body, 'code') || typeof body.code !== 'string' || !/^\d{6}$/.test(body.code)) return bad()
  for (const [key, item] of Object.entries(state.attempts)) {
    if (item.until <= now) delete state.attempts[key]
  }
  const prior = state.attempts[uid]
  if (prior?.count >= MAX_ERRORS) return fail(429, 'rate_limited')
  const digest = proof(state, body.code)
  const d = state.screens.find(item => item.invite?.digest === digest && item.invite.expires > now)
  if (!d) {
    const count = (prior?.count || 0) + 1
    state.attempts[uid] = { count, until: count === MAX_ERRORS ? now + TTL : prior?.until || now + TTL }
    return changed(count === MAX_ERRORS ? fail(429, 'rate_limited') : denied())
  }
  if (Object.hasOwn(d.members, uid)) return fail(409, 'already_joined')
  delete state.attempts[uid]
  d.members[uid] = ++state.next
  d.invite = null
  return changed(ok({ device: view(d, uid) }))
}

function access(d, body, uid, now) {
  const { action, binding, text } = body
  if (!['read', 'display', 'unbind'].includes(action) || !Number.isSafeInteger(binding) || binding < 1) return bad()
  if (action === 'display') {
    if (!only(body, 'id', 'binding', 'text') || typeof text !== 'string' || !TEXT.test(text) || !text.trim()) return bad()
  } else if (!only(body, 'id', 'binding')) return bad()
  if (!Object.hasOwn(d.members, uid) || d.members[uid] !== binding) return denied()
  if (action === 'unbind') {
    delete d.members[uid]
    if (!size(d)) Object.assign(d, { screen: '', updated: 0, checks: 0, invite: null })
    return changed(ok({ released: d.id }))
  }
  if (action === 'read') return ok({ device: view(d, uid) })
  d.screen = text
  d.updated = now
  return changed(ok({ device: view(d, uid) }))
}

function phone(state, body, uid, now) {
  if (body.action === 'list' && only(body)) {
    return ok({ devices: state.screens.filter(d => Object.hasOwn(d.members, uid)).map(d => view(d, uid)) })
  }
  if (body.action === 'bind') return join(state, body, uid, now)
  const d = state.screens.find(item => item.id === body.id)
  if (!d) return bad()
  if (body.action !== 'check') return access(d, body, uid, now)
  if (!only(body, 'id')) return bad()
  const binding = Object.values(d.members)[0]
  if (!binding || Object.hasOwn(d.members, uid)) return fail(409, 'unavailable_target')
  // Exercise the actual permission checks on a disposable copy with a valid membership number.
  for (const action of ['read', 'display', 'unbind']) {
    const probe = { action, binding, id: d.id }
    if (action === 'display') probe.text = 'TEST'
    const result = access({ ...d, members: { ...d.members } }, probe, uid, now)
    if (result.status !== 403 || result.data.error !== 'forbidden' || result.write) return fail(500, 'check_failed')
  }
  d.checks++
  return changed(denied())
}

module.exports = { IDS, TTL, fresh, panel, phone, ok, fail, bad }
