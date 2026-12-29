'use strict'
const https = require('node:https')

// This is a best-effort nudge after the durable write. Only a device sync
// can acknowledge the display. Never expose the topic, uid or provider reply.
function makeWake({request = https.request, timeout = 2000} = {}) {
  return function wake(record) {
    const uid = process.env.D1_BEMFA_UID
    const topic = record?.topic
    if (!uid || !topic) return 'disabled'
    if (!/^[0-9a-f]{32}$/i.test(uid) || !/^[a-zA-Z0-9]{1,64}$/.test(topic)) return 'failed'
    const body = JSON.stringify({uid,topic,type:1,msg:'D1.MAIL.SYNC'})
    return new Promise(resolve => {
      let req, done = false
      const finish = status => {
        if (done) return
        done = true
        clearTimeout(timer)
        resolve(status)
      }
      const fail = () => finish('failed')
      const cancel = () => {
        fail()
        if (req) req.destroy()
      }
      const timer = setTimeout(cancel, timeout)
      try {
        req = request('https://apis.bemfa.com/va/postJsonMsg', {
          method:'POST', headers:{'Content-Type':'application/json; charset=utf-8',
            'Content-Length':Buffer.byteLength(body)}
        }, res => {
          let raw = '', size = 0
          res.on('error', fail)
          res.on('aborted', fail)
          res.on('data', chunk => {
            if (done) return
            size += chunk.length
            if (size > 4096) return cancel()
            raw += chunk.toString('utf8')
          })
          res.on('end', () => {
            if (done) return
            try {
              if (res.statusCode === 200 && JSON.parse(raw)?.code === 0) return finish('accepted')
            } catch {}
            fail()
          })
        })
        req.on('error', fail)
        req.end(body)
      } catch { cancel() }
    })
  }
}

module.exports = {makeWake}
