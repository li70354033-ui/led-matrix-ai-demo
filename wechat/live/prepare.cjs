'use strict'

const fs = require('node:fs')
const path = require('node:path')
const crypto = require('node:crypto')
const read = name => fs.readFileSync(path.resolve(__dirname, name), 'utf8')
const login = '../uniCloud-alipay/cloudfunctions/d1-check/'
function section(file, begin, end) {
  const source = read(login + file)
  const i = source.indexOf(begin)
  const j = source.indexOf(end)
  if (i < 0 || j <= i) throw Error('Review shared authentication and HTTP adapters')
  return source.slice(i, j)
}

function build(out, token, verify) {
  if (!path.isAbsolute(out) || path.resolve(out).toLowerCase().startsWith(path.resolve(__dirname, '../..').toLowerCase())) {
    throw Error('Choose a dedicated directory outside the repository')
  }
  if (!/^[a-f0-9]{64}$/.test(token)) throw Error('Missing operator credential')
  const root = path.resolve(out, 'uniCloud-alipay')
  const fn = path.join(root, 'cloudfunctions/d1-live')
  const schema = 'd1-20b3-shared.schema.json'
  const files = new Map()
  for (const name of ['index.js', 'handler.js', 'package.json']) files.set(name, read(name))
  files.set('shared.js', read('shared.js'))
  files.set('http.js', "'use strict'\n\n" + section('index.js', 'function reply(', 'exports.main =') + 'module.exports = { handle }\n')
  files.set('service.js', "'use strict'\n\nconst { createHash } = require('node:crypto')\n" +
    section('service.js', 'const fingerprint =', 'const ok =') +
    section('service.js', 'async function authenticate(', '// Only code2Session') + 'module.exports = { authenticate }\n')
  const panelHash = crypto.createHash('sha256').update(token).digest('hex')
  const config = verify ? JSON.parse(fs.readFileSync(path.join(fn, 'window.json'), 'utf8')) :
    { run: crypto.randomBytes(6).toString('hex'), until: Date.now() + 7200000, panelHash }
  if (config.panelHash !== panelHash || !/^[0-9a-f]{12}$/.test(config.run) || !Number.isSafeInteger(config.until) ||
      config.until <= Date.now() || config.until > Date.now() + 7200000) throw Error('Test window invalid')
  files.set('window.json', JSON.stringify({run: config.run, until: config.until, panelHash}) + '\n')
  if (!verify) {
    if (fs.existsSync(root)) throw Error('Use an empty output')
    fs.mkdirSync(fn, { recursive: true })
    fs.mkdirSync(path.join(root, 'database'))
  }
  function stage(dest, data) {
    if (data.includes(token) || /D1_WX_SECRET|jscode2session/.test(data)) throw Error('Unexpected credential or exchange')
    if (!verify) fs.writeFileSync(dest, data, { flag: 'wx' })
    if (fs.readFileSync(dest, 'utf8') !== data) throw Error('Contents differ for ' + path.basename(dest))
  }
  for (const [name, data] of files) stage(path.join(fn, name), data)
  stage(path.join(root, 'database', schema), read(schema))
  if (fs.readdirSync(fn).length !== files.size) throw Error('Unexpected files')
  const { main } = require(path.join(fn, 'index.js'))
  if (typeof main !== 'function') throw Error('Missing main')
  return config.until
}

if (require.main === module) {
  const until = build(process.argv[2], fs.readFileSync(0, 'utf8').trim(), process.argv[3] === '--verify')
  console.log('Verified live bundle. Closing time:', new Date(until).toLocaleTimeString())
}
module.exports = { build }
