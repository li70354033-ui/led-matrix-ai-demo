'use strict'

const fs = require('node:fs')
const assert = require('node:assert/strict')
const path = require('node:path')
const labels = [
  ['start', '初始权限', '两个账号的设备列表均为空。未登录的请求被拒绝，客户端不能指定主人或替模拟屏生成认领码。'],
  ['codes', '认领码校验', '过期的认领码和另一台屏幕的认领码均被拒绝。两台屏仍然空闲。'],
  ['bind', '各自绑定', 'A 认领第一台，B 认领第二台。双方重用已核销的认领码，均未能抢占对方的屏幕。'],
  ['display', '本人读写', 'A 向第一台写入 HELLO，B 向第二台写入 WORLD。两个账号各自读回了刚写入的内容。'],
  ['isolation', '双向拒绝', '双方拿到对方正确的屏号和绑定编号后，各自尝试读取、改字和解绑。六次请求均明确拒绝，归属和内容保持不变。'],
  ['relogin', '会话到期', '模拟 15 分钟后，旧会话失效。重新登录后，两个账号仍只能看到各自的屏，原有内容没有丢失。'],
  ['release', '单独解绑', 'A 解绑第一台，原认领码无法再次使用。B 仍可以看到第二台和原来的 WORLD。'],
  ['transfer', '换主重绑', 'B 用新码接手第一台，读到的是空屏。A 失去了读取、改字和解绑权限。B 随后写入 NEW，并同时持有两台屏。'],
  ['stale', '旧指令失效', '第一台从 B 再交还 A。即使 A 再次成为主人，首次绑定时的旧编号也不能读取、改字或解绑。'],
  ['race', '同时认领', '两台先解绑。A 和 B 用同一认领码，在读到同一个设备版本后同时提交。只有一个账号成功，另一个收到明确拒绝。'],
  ['finish', '清理复查', '最后一个主人解绑，两边列表都已清空。两条模拟记录移除后，再次查询专用表，记录数为 0。']
]
const data = JSON.parse(fs.readFileSync(process.argv[2], 'utf8'))
assert.deepEqual([data.initial, data.initialized, data.clean, data.remaining], [0, 2, true, 0])
assert.deepEqual(data.frames.map(f => f.step), labels.map(x => x[0]))
const frames = data.frames.map(({ screens }, i) => {
  assert.equal(screens.length, 2)
  for (const [owner, text] of screens) {
    assert.ok(['A', 'B', ''].includes(owner) && ['', 'HELLO', 'WORLD', 'NEW'].includes(text))
  }
  return [...labels[i], screens.map(([owner, text]) => [owner, text])]
})
// Never label a malformed or mixed-run snapshot as passing.
const off = ['', ''], a = ['A', 'HELLO'], b = ['B', 'WORLD'], blankA = ['A', '']
const winner = frames[9][3][0][0]
assert.ok(['A', 'B'].includes(winner))
assert.deepEqual(frames.map(f => f[3]), [
  [off, off], [off, off], [blankA, ['B', '']], [a, b], [a, b], [a, b],
  [off, b], [['B', 'NEW'], b], [blankA, b], [[winner, ''], off], [off, off]
])
const page = fs.readFileSync(path.join(__dirname, 'report.html'), 'utf8')
fs.writeFileSync(process.argv[3], page.replace('/*DATA*/[]', JSON.stringify(frames)))
