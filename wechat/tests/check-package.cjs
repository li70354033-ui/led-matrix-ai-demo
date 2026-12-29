'use strict'

const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')
const root = path.resolve(process.argv[2])
const read = name => fs.readFileSync(path.join(root, name), 'utf8')
const project = JSON.parse(read('project.config.json'))
assert.equal(project.miniprogramRoot, 'mini/')
const app = JSON.parse(read('mini/app.json'))
const sim = fs.existsSync(path.join(root,'.d1-20b3'))
assert.deepEqual(app.pages, [sim ? 'pages/live/index' : 'pages/mailbox/index'])
if (!sim) {
  assert.equal(project.setting.urlCheck, true)
  assert.equal(fs.readdirSync(path.join(root,'mini/pages')).join(','),'mailbox')
  assert.ok(read('mini/font-license.txt').includes('Open Font License'))
  assert.equal(read('mini/matrix.js'),fs.readFileSync(path.join(__dirname,'../mini/matrix.js'),'utf8'))
  assert.equal(require(path.join(root,'mini/matrix.js')).layout('欢迎AI').width,48)
}
assert.equal(new Set(app.pages).size, app.pages.length)
assert.ok(read('mini/config.js').trim())
const files = ['app.js', 'app.wxss', 'app.json', app.sitemapLocation]
for (const page of app.pages) {
  for (const suffix of ['json', 'wxml', 'js', 'wxss']) files.push(page + '.' + suffix)
  const config = JSON.parse(read('mini/' + page + '.json'))
  assert.ok(config && typeof config === 'object' && !Array.isArray(config) && !config.component, page)
}
for (const file of files) {
  if (sim && file === 'app.json') continue
  const expected = fs.readFileSync(path.resolve(__dirname, '../mini', file), 'utf8')
  assert.equal(read('mini/' + file), expected, 'Client differs from source: ' + file)
}
console.log('Package matches sources, including all declared page configs:', app.pages.join(', '))
