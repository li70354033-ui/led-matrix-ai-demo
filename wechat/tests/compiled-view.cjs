'use strict'

// Run on the local output of the WeChat wcc compiler. No network or IDE credentials.
const vm = require('node:vm')
const fs = require('node:fs')
const assert = require('node:assert/strict')
const view = { window: {}, console }
vm.runInNewContext(fs.readFileSync(process.argv[2], 'utf8'), view)
const render = view.$gwx('./pages/check/index.wxml')
let client
vm.runInNewContext(fs.readFileSync(require.resolve('../mini/pages/check/index.js'), 'utf8'), {
  require() { return { endpoint: '' } },
  Page(o) { client = o }
})
function lines(node) {
  return typeof node === 'string' ? node : (node.children || []).map(lines).join(' ')
}
const content = data => lines(render({ ...client.data, ...data }))
const initial = content({})
assert.match(initial, /检测微信临时凭证/)
assert.match(initial, /未核验/)
assert.doesNotMatch(initial, /我的测试数据/)
const ready = content({ configured: true, service: '待连接', notice: '' })
assert.match(ready, /验证微信身份/)
const connected = content({ configured: true, who: 'ABCD12345678', marker: 'FF003355', notice: '' })
for (const label of ['ABCD12345678', '已核验', '我的测试数据', 'FF003355', '账号隔离检查', '退出本次验证']) {
  assert.ok(connected.includes(label), label)
}
console.log('WXML rendered locally: credential only, endpoint configured, authenticated test fixture')
