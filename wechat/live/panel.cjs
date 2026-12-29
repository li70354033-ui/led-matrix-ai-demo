'use strict'

const http = require('node:http')
const fs = require('node:fs')
const path = require('node:path')
const html = fs.readFileSync(path.join(__dirname, 'panel.html'))
const fail = { ok: false }

function serve(remote, until, ready) {
  let host
  const server = http.createServer({ requestTimeout: 12000, headersTimeout: 9000 }, async (req, res) => {
    const send = (status, data = fail) => {
      res.writeHead(status, {
        'Content-Type': data === html ? 'text/html; charset=utf-8' : 'application/json; charset=utf-8',
        'Cache-Control': 'no-store', 'Referrer-Policy': 'no-referrer', 'X-Content-Type-Options': 'nosniff',
        'Cross-Origin-Resource-Policy': 'same-origin', 'X-Frame-Options': 'DENY',
        'Content-Security-Policy': "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'"
      })
      res.end(data === html ? data : JSON.stringify(data))
    }
    if (req.headers.host !== host) return send(403)
    if (req.method === 'GET' && req.url === '/') return send(200, html)
    if (req.method !== 'POST' || req.url !== '/api' || req.headers.origin !== 'http://' + host ||
        req.headers['x-d1-panel'] !== '1' || req.headers['content-type'] !== 'application/json') return send(403)
    if (Date.now() >= until) return send(410)
    let body
    try {
      let input = ''
      for await (const chunk of req) {
        input += chunk
        if (input.length > 128) return send(413)
      }
      body = JSON.parse(input)
      if (!(body.action === 'status' && Object.keys(body).length === 1 ||
          body.action === 'pair' && ['SIM-01', 'SIM-02'].includes(body.id) &&
          Object.keys(body).length === 2)) return send(400)
    } catch { return send(400) }
    try {
      const { status, data } = await remote(body)
      send(status, status === 200 ? data : fail)
    } catch { send(503) }
  })
  server.listen(0, '127.0.0.1', () => {
    host = '127.0.0.1:' + server.address().port
    ready('http://' + host)
  })
  const timer = setTimeout(() => server.close(), Math.max(1, until - Date.now()))
  server.on('close', () => clearTimeout(timer))
  return server
}

if (require.main === module) {
  const dir = process.argv[2]
  const { devicesEndpoint } = require(path.join(dir, 'client/mini/config.js'))
  const { until, panelHash } = require(path.join(dir, 'R1/uniCloud-alipay/cloudfunctions/d1-live/window.json'))
  const token = fs.readFileSync(0, 'utf8').trim()
  if (!/^https:\/\/[a-z0-9-]+\.dev-hz\.cloudbasefunction\.cn\/d1\/live$/.test(devicesEndpoint) ||
      Date.now() >= until || !/^[0-9a-f]{64}$/.test(token) ||
      require('node:crypto').createHash('sha256').update(token).digest('hex') !== panelHash) throw Error('Check panel configuration')
  const remote = async body => {
    const response = await fetch(devicesEndpoint, {
      method: 'POST', headers: { 'content-type': 'application/json', authorization: 'Bearer ' + token },
      body: JSON.stringify(body), redirect: 'error', signal: AbortSignal.timeout(12000)
    })
    return { status: response.status, data: await response.json() }
  }
  const listener = serve(remote, until, async origin => {
    if (process.argv[3] === '--self-test') {
      try {
        const page = await fetch(origin)
        if (!page.ok || !html.equals(Buffer.from(await page.arrayBuffer()))) throw Error('Local panel unavailable')
        console.log('Panel self-test passed')
      } finally { listener.close() }
      return
    }
    fs.writeFileSync(path.join(dir, 'panel.json'), JSON.stringify({ origin, pid: process.pid, until }))
    console.log('Local panel', origin)
    if (process.argv[3] === '--open') {
      require('node:child_process').execFile('explorer.exe', [origin + '/'], { windowsHide: true })
    }
  })
}
module.exports = { serve }
