'use strict'

const fs = require('node:fs')
const path = require('node:path')
const crypto = require('node:crypto')
function generate(dir) {
  if (!path.isAbsolute(dir)) throw Error('absolute output required')
  const font = path.resolve(__dirname, '../../firmware19d/font')
  const b = fs.readFileSync(path.join(font, 'matrix16.bin'))
  if (crypto.createHash('sha256').update(b).digest('hex') !== '286f12d1bb247bbd044771a9ea1234ec0f3a26ebc267d4b8c869edc4a8c006aa') throw Error('font mismatch')
  const license = ['README.md','OFL-1.1.txt'].map(f=>fs.readFileSync(path.join(font,f),'utf8')).join('\n\n')
  fs.writeFileSync(path.join(dir, 'matrix-data.js'), '/*\n' + license.replaceAll('*/','* /') + "\n*/\nmodule.exports = '" + b.toString('base64') + "'\n")
  fs.writeFileSync(path.join(dir, 'font-license.txt'),license)
  return b
}
if (require.main === module) generate(process.argv[2])
module.exports={generate}
