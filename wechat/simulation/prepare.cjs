'use strict'

// Stage only the admin runner, shared login code and private schema. No local settings.
const fs = require('node:fs')
const path = require('node:path')
const { TABLE } = require('./store')

function prepare(root) {
  if (!path.isAbsolute(root)) throw Error('Use an absolute output folder')
  const source = path.resolve(__dirname, '..')
  const relative = path.relative(source, root)
  if (!relative || !relative.startsWith('..' + path.sep) && !path.isAbsolute(relative)) {
    throw Error('Keep generated files out of the wechat sources')
  }
  const folder = path.join(root, 'cloudfunctions', 'd1-sim-check')
  const target = path.join(root, 'database', TABLE + '.schema.json')
  if (fs.existsSync(folder) || fs.existsSync(target)) throw Error('Use a fresh output folder')
  fs.mkdirSync(folder, { recursive: true })
  fs.mkdirSync(path.dirname(target), { recursive: true })
  const copy = (file, dest) => fs.copyFileSync(path.join(__dirname, file), dest, fs.constants.COPYFILE_EXCL)
  for (const file of ['devices.js', 'index.js', 'lab.js', 'package.json', 'scenario.js', 'store.js']) {
    copy(file, path.join(folder, file))
  }
  copy('../uniCloud-alipay/cloudfunctions/d1-check/service.js', path.join(folder, 'service.js'))
  copy(TABLE + '.schema.json', target)
  return folder
}

if (require.main === module) console.log(prepare(process.argv[2]))
module.exports = { prepare }
