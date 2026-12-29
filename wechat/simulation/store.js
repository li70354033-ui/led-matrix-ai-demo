'use strict'

const { randomBytes } = require('node:crypto')
const { empty, IDS } = require('./devices')
const TABLE = 'd1-20b2-sim'

function memoryStore() {
  const rows = new Map(IDS.map(id => [id, empty()]))
  return {
    async read(id) { return { ...rows.get(id) } },
    async swap(id, version, patch) {
      const row = rows.get(id)
      if (!row || row.version !== version) return false
      rows.set(id, { ...row, ...patch })
      return true
    }
  }
}

// A separate namespace per invocation. A run can only clean up its two own rows.
function cloudStore(db, run) {
  if (!/^[a-f0-9]{16}$/.test(run)) throw Error('invalid_run')
  const table = db.collection(TABLE)
  const key = id => {
    if (!IDS.includes(id)) throw Error('invalid_device')
    return 'b2-' + run + '-' + id
  }
  const tag = randomBytes(16).toString('hex')
  const attempted = []
  return {
    async init() {
      for (const id of IDS) {
        // A failed response can still mean that the insert reached the database.
        attempted.push(id)
        await table.add({ _id: key(id), tag, ...empty() })
      }
    },
    async read(id) {
      const row = (await table.doc(key(id)).get()).data[0]
      if (!row || row.tag !== tag || !Number.isSafeInteger(row.version)) throw Error('missing_row')
      return row
    },
    async swap(id, version, patch) {
      const res = await table.where({ _id: key(id), tag, version }).update(patch)
      if (![0, 1].includes(res.updated)) throw Error('invalid_update_result')
      return res.updated === 1
    },
    async clean() {
      const results = await Promise.allSettled(attempted.map(async id => {
        await table.where({ _id: key(id), tag }).remove()
        const res = await table.doc(key(id)).get()
        if (res.data.some(row => row.tag === tag)) throw Error('row_not_removed')
      }))
      return results.every(r => r.status === 'fulfilled')
    }
  }
}

module.exports = { cloudStore, memoryStore, TABLE }
