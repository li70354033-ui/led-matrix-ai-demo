'use strict'

const { handle } = require('./http')
const { authenticate } = require('./service')
const { makeLive } = require('./handler')
const core = require('./shared')
const config = require('./window.json')

exports.main = async (event, context) => {
  if (context?.SOURCE !== 'http') return { ok: false, error: 'http_only' }
  return handle(event, (body, auth) => {
    const route = makeLive({ db: uniCloud.database(), config, core, authenticate })
    return route(body, auth)
  })
}
