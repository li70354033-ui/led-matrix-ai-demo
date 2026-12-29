'use strict'

const { service } = require('./service')
const { request } = require('node:https')

// No redirects or client-selected destination. The returned session_key is never persisted.
function exchange(appId, secret, code) {
  const url = new URL('https://api.weixin.qq.com/sns/jscode2session')
  url.search = new URLSearchParams({ appid: appId, secret, js_code: code, grant_type: 'authorization_code' })
  return new Promise(resolve => {
    const req = request(url, response => {
      let body = ''
      response.setEncoding('utf8')
      response.on('data', part => {
        body += part
        if (body.length > 8192) req.destroy()
      })
      response.on('error', () => resolve(null))
      response.on('end', () => {
        try {
          const data = JSON.parse(body)
          resolve(response.statusCode === 200 && (!data.errcode || data.errcode === 0) &&
            typeof data.session_key === 'string' && data.session_key ? data.openid : null)
        } catch { resolve(null) }
      })
    })
    const timer = setTimeout(() => { req.destroy(); resolve(null) }, 5500)
    req.on('error', () => resolve(null))
    req.on('close', () => { clearTimeout(timer); resolve(null) })
    req.end()
  })
}

function records(db) {
  const collection = db.collection('d1-20b1-test')
  return {
    get: async key => (await collection.doc(key).get()).data[0],
    put: (key, value) => collection.doc(key).set(value),
    remove: key => collection.doc(key).remove(),
    cleanup: time => collection.where({ until: db.command.lte(time) }).remove()
  }
}

function reply(status, data) {
  return {
    mpserverlessComposedResponse: true, isBase64Encoded: false, statusCode: status,
    headers: { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-store' },
    body: JSON.stringify(data)
  }
}

async function handle(event, execute) {
  if (!event || event.httpMethod !== 'POST') return reply(405, { ok: false, error: 'bad_request' })
  const header = name => Object.entries(event.headers || {}).find(([k]) => k.toLowerCase() === name)?.[1]
  let body
  try {
    if (!/^application\/json(?:\s*;|$)/i.test(header('content-type') || '') ||
        typeof event.body !== 'string' || Buffer.byteLength(event.body) > 2048) throw Error()
    const encoded = event.isBase64Encoded === true || event.isBase64Encoded === 'true'
    body = JSON.parse(encoded ? Buffer.from(event.body, 'base64').toString('utf8') : event.body)
  } catch { return reply(400, { ok: false, error: 'bad_request' }) }

  try {
    const { status, data } = await execute(body, header('authorization'))
    return reply(status, data)
  } catch { return reply(503, { ok: false, error: 'unavailable' }) }
}

exports.main = async event => {
  return handle(event, (body, auth) => {
    // Public fixed probe: no account data, DB, outbound requests or login state.
    // This constant is not a credential and cannot authorize other actions.
    if (body?.action === 'probe' && Object.keys(body).length === 1) {
      if (auth !== 'Bearer d1-20b1-probe') {
        return { status: 401, data: { ok: false, error: 'probe_header' } }
      }
      return { status: 200, data: { ok: true, probe: 'd1-20b1-r2' } }
    }
    const appId = process.env.D1_WX_APPID
    const secret = process.env.D1_WX_SECRET
    if (!/^wx[0-9a-f]{16}$/.test(appId || '') || !secret) {
      return { status: 503, data: { ok: false, error: 'not_ready' } }
    }
    return service({
      appId, exchange: code => exchange(appId, secret, code), store: records(uniCloud.database())
    })(body, auth)
  })
}

exports.handle = handle
