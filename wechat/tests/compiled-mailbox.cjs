'use strict'

const vm = require('node:vm')
const fs = require('node:fs')
const assert = require('node:assert/strict')
const view = { window: {}, console }
vm.runInNewContext(fs.readFileSync(process.argv[2], 'utf8'), view)
const render = view.$gwx('./pages/mailbox/index.wxml')
let client
vm.runInNewContext(fs.readFileSync(require.resolve('../mini/pages/mailbox/index.js'), 'utf8'), {
  require() { return { endpoint: 'https://test.invalid/d1/check', devicesEndpoint: 'https://test.invalid/d1/device' } },
  Page(o) { client = o }
})
function lines(node) {
  return typeof node === 'string' ? node : (node.children || []).map(lines).join(' ')
}
const content = data => lines(render({ ...client.data, ...data }))
const initial = content({})
assert.match(initial, /微信登录/)
assert.doesNotMatch(initial, /服务尚未配置|退出当前设备/)
const connected = { signedIn: true, loaded: true }
assert.match(content(connected), /加入设备/)
assert.doesNotMatch(content(connected), /SIM-|编辑备注|发送文字/)
const active = { id:'PANEL01', members:2, screen:'欢迎AI', hasText:true, online:true, received:true, shown:true, saved:false }
const bound = { ...connected, active, mine:[active] }
for (const label of ['欢迎AI','PANEL01','人共享','发送文字','退出当前设备','加入另一台','云端已收','设备已接收','已上屏','保存待确认']) {
  assert.ok(content(bound).includes(label), label)
}
assert.doesNotMatch(content(bound), /6 位码|切换|SIM-|检查访问权限/)
assert.match(content({ ...bound, joining:true }), /6 位码/)
assert.match(content({ ...bound, mine:[active, {id:'PANEL02'}] }), /切换/)
console.log('Rendered mailbox login, code-only join, device, receipts and switcher')
