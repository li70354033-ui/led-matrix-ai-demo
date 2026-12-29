'use strict'
const { makeWake } = require('./wake')
const { mailbox, fresh } = require('./service')
const { authenticate } = require('./authenticate')
const records = require('./registry.json')
const glyphs = new Set(require('./glyphs.json'))
const TABLE='d1-mailbox'
const key='fleet-v1'

function store(db) {
  const collection=db.collection(TABLE)
  const get=async()=> (await collection.doc(key).get()).data[0]
  return {
    async read() {
      let row=await get()
      if (!row) {
        const seed={_id:key, version:0, snapshot:JSON.stringify(fresh())}
        try { await collection.add(seed); row=seed }
        catch { row=await get() }
      }
      if (!row || !Number.isSafeInteger(row.version)) throw Error('storage')
      return {version:row.version,state:JSON.parse(row.snapshot)}
    },
    async save(version,state) {
      const snapshot=JSON.stringify(state)
      if (Buffer.byteLength(snapshot)>900000) throw Error('capacity')
      const result=await collection.where({_id:key,version}).update({version:version+1,snapshot})
      if (![0,1].includes(result.updated)) throw Error('storage')
      return result.updated===1
    }
  }
}

const wake = makeWake()

function response(status,data,text) {
  return {mpserverlessComposedResponse:true,isBase64Encoded:false,statusCode:status,
    headers:{'Cache-Control':'no-store','Content-Type':(text?'text/plain':'application/json')+'; charset=utf-8'},
    body:text || JSON.stringify(data)}
}

exports.main=async (event,context)=>{
  if (context?.SOURCE!=='http') return {ok:false,error:'http_only'}
  const invalid=()=>response(400,{ok:false,error:'bad_request'})
  if (event?.httpMethod!=='POST') return response(405,{ok:false,error:'bad_request'})
  const header = k => Object.entries(event.headers||{}).find(([name])=>name.toLowerCase()===k)?.[1]
  if (!/^application\/json(?:\s*;|$)/i.test(header('content-type')||'') ||
      typeof event.body!=='string' || Buffer.byteLength(event.body)>12288) return invalid()
  let input
  try {
    input=JSON.parse(event.isBase64Encoded===true||event.isBase64Encoded==='true' ?
      Buffer.from(event.body,'base64').toString('utf8') : event.body)
  } catch {return invalid()}
  try {
    const db=uniCloud.database()
    const sessions=db.collection('d1-20b1-test')
    const route=mailbox({store:store(db),records,wake,validText:s=>Array.from(s).every(ch=>glyphs.has(ch.codePointAt(0))),
      authenticate:auth=>authenticate(auth,{get:async id=>{
        const entry=(await sessions.doc(id).get()).data[0]
        if (entry?.until instanceof Date) entry.until=entry.until.getTime()
        return entry
      }},Date.now)})
    const {status,data,text}=await route(input,header('authorization'))
    return response(status,data,text)
  } catch {return response(503,{ok:false,error:'unavailable'})}
}
