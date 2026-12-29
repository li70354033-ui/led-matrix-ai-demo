'use strict'

const vm = require('node:vm')
const fs = require('node:fs')
const assert = require('node:assert/strict')
const view = { window: {}, console }
vm.runInNewContext(fs.readFileSync(process.argv[2], 'utf8'), view)
const render = view.$gwx('./pages/live/index.wxml')
let client
vm.runInNewContext(fs.readFileSync(require.resolve('../mini/pages/live/index.js'), 'utf8'), {
  require() { return { endpoint: 'https://test.invalid/d1/check', devicesEndpoint: 'https://test.invalid/d1/live' } },
  Page(o) { client = o }
})
function lines(node) {
  return typeof node === 'string' ? node : (node.children || []).map(lines).join(' ')
}
const content = data => lines(render({ ...client.data, ...data }))
const initial = content({})
assert.match(initial, /验证微信身份/)
assert.doesNotMatch(initial, /测试服务尚未配置|解绑/)
const connected = { who: 'ABCD12345678', loaded: true }
assert.match(content(connected), /加入共享屏/)
assert.doesNotMatch(content(connected), /SIM-|检查访问权限/)
const active = { id: 'SIM-01', screen: '你好甲', binding: 2, members: 2 }
const bound = { ...connected, active, mine: [active] }
for (const label of ['你好甲','SIM-01','人共享','发字并回读','退出共享','加入另一台']) {
  assert.ok(content(bound).includes(label), label)
}
assert.doesNotMatch(content(bound), /SIM-02|检查访问权限/)
assert.match(content({ ...bound, testing: true }), /检查访问权限/)
const both = content({ ...bound, mine: [active, { id: 'SIM-20', screen: '', binding: 5, members: 1 }] })
assert.match(both, /SIM-20/)
assert.doesNotMatch(both, /SIM-02|检查访问权限/)
console.log('Rendered login, empty, shared and multiple joined screens')
