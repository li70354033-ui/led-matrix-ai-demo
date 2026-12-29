'use strict'

const { lab } = require('./lab')
const { IDS, PAIR_MS } = require('./devices')

const [first, second] = IDS
function check(value, name) {
  if (!value) throw Error(name)
}
function pass(response) {
  check(response.status === 200 && response.data.ok === true, 'request')
  return response.data
}
function blocked(response) {
  check(response.status === 403 && response.data.error === 'forbidden' &&
    response.data.ok === false && Object.keys(response.data).length === 2, 'denial')
}

async function runScenario(auth, store) {
  // For the last claim, force both requests to observe the SAME revision before
  // committing either. A serial execution would not exercise the DB condition.
  let barrier
  const sim = lab(auth, {
    swap: (...args) => store.swap(...args),
    async read(id) {
      const row = await store.read(id)
      if (barrier && id === first) {
        const gate = barrier
        gate.versions.push(row.version)
        if (gate.versions.length === 2) gate.open()
        await gate.wait
      }
      return row
    }
  })
  let A = await sim.signIn('A')
  let B = await sim.signIn('B')
  const frames = []
  const bind = (id, code) => ({ action: 'bind', id, code })
  const action = (device, type, text) => {
    const data = { action: type, id: device.id, binding: device.binding }
    if (type === 'display') data.text = text
    return data
  }
  const list = { action: 'list' }

  // Read both accounts' actual lists, not a manually reconstructed ownership map.
  async function record(step, expected) {
    const lists = await Promise.all([A(list), B(list)])
    const screens = [['', ''], ['', '']]
    lists.forEach((result, i) => {
      const mine = pass(result).devices
      check(Array.isArray(mine) && Object.keys(result.data).length === 2, 'list_shape')
      for (const device of mine) {
        const index = IDS.indexOf(device.id)
        check(index !== -1 && !screens[index][0], 'duplicate_owner')
        check(Object.keys(device).sort().join(',') === 'binding,id,screen' &&
          Number.isSafeInteger(device.binding) && device.binding > 0, 'fields')
        screens[index] = [i === 0 ? 'A' : 'B', device.screen]
      }
    })
    check(JSON.stringify(screens) === JSON.stringify(expected), step)
    frames.push({ step, screens })
  }

  const free = ['', '']
  const original = [['A', 'HELLO'], ['B', 'WORLD']]
  check((await sim.request(list)).status === 401, 'anonymous')
  check((await A({ ...list, owner: 'B' })).status === 400, 'owner_override')
  check((await B({ action: 'pair', id: first })).status === 400, 'remote_pair')
  check((await A(bind('OTHER', '000000'))).status === 400, 'outside')
  await record('start', [free, free])

  const oldCode = await sim.pair(first)
  sim.advance(PAIR_MS)
  blocked(await A(bind(first, oldCode)))
  const one = await sim.pair(first)
  const two = await sim.pair(second)
  blocked(await B(bind(second, one)))
  await record('codes', [free, free])

  const a = pass(await A(bind(first, one))).device
  const b = pass(await B(bind(second, two))).device
  blocked(await B(bind(first, one)))
  blocked(await A(bind(second, two)))
  await record('bind', [['A', ''], ['B', '']])

  pass(await A(action(a, 'display', 'HELLO')))
  pass(await B(action(b, 'display', 'WORLD')))
  check(pass(await A(action(a, 'read'))).device.screen === 'HELLO', 'read_first')
  check(pass(await B(action(b, 'read'))).device.screen === 'WORLD', 'read_second')
  await record('display', original)

  // Give each side even the correct foreign binding number and demand an explicit denial.
  for (const [visitor, device] of [[A, b], [B, a]]) {
    for (const type of ['read', 'display', 'unbind']) {
      blocked(await visitor(action(device, type, 'OTHER')))
    }
  }
  await record('isolation', original)

  sim.advance(15 * 60 * 1000)
  check((await A(action(a, 'unbind'))).status === 401 && (await B(list)).status === 401, 'expired')
  A = await sim.signIn('A')
  B = await sim.signIn('B')
  await record('relogin', original)

  pass(await A(action(a, 'unbind')))
  blocked(await A(bind(first, one)))
  await record('release', [free, original[1]])
  const moved = pass(await B(bind(first, await sim.pair(first)))).device
  check(moved.binding !== a.binding && moved.screen === '', 'residue')
  for (const type of ['read', 'display', 'unbind']) {
    blocked(await A(action(moved, type, 'OLD')))
  }
  pass(await B(action(moved, 'display', 'NEW')))
  await record('transfer', [['B', 'NEW'], original[1]])

  pass(await B(action(moved, 'unbind')))
  const again = pass(await A(bind(first, await sim.pair(first)))).device
  for (const type of ['read', 'display', 'unbind']) {
    blocked(await A(action(a, type, 'LATE')))
  }
  await record('stale', [['A', ''], original[1]])

  pass(await A(action(again, 'unbind')))
  pass(await B(action(b, 'unbind')))
  const race = bind(first, await sim.pair(first))
  barrier = { versions: [] }
  barrier.wait = new Promise(resolve => { barrier.open = resolve })
  const timeout = setTimeout(barrier.open, 3500)
  let result
  try {
    result = await Promise.all([A(race), B(race)])
    check(barrier.versions.length === 2 && barrier.versions[0] === barrier.versions[1], 'race_setup')
  } finally {
    clearTimeout(timeout)
    barrier = null
  }
  check(result.filter(r => r.status === 200).length === 1, 'race')
  const i = result.findIndex(r => r.status === 200)
  blocked(result[1 - i])
  await record('race', [[i === 0 ? 'A' : 'B', ''], free])
  pass(await [A, B][i](action(pass(result[i]).device, 'unbind')))
  await record('finish', [free, free])
  for (const id of IDS) {
    const row = await store.read(id)
    check(!row.owner && !row.binding && !row.screen && !row.proof && !row.expires && !row.tries, 'residue')
  }
  return frames
}

module.exports = { runScenario }
