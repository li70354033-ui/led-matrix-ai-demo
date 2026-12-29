'use strict'

const { createHash, createHmac, randomBytes, randomInt } = require('node:crypto')
const ID = /^[A-Z0-9][A-Z0-9_-]{2,23}$/
const JOIN_MS = 120000
// Older panels omit the interval. Allow one minute of scheduling/network jitter.
const recentWindow = d => (d.idleMinutes === 60 ? 61 : 16) * 60 * 1000
const sha = s => createHash('sha256').update(s).digest('hex')
const ok = data => ({status:200, data:{ok:true,...data}})
const plain = text => ({status:200, text})
const fail = (status,error) => ({status, data:{ok:false,error}})
const bad = () => fail(400,'bad_request')
const denied = () => fail(403,'forbidden')
const expired = () => fail(401,'expired')
const only = (body, ...keys) => Object.keys(body).length === keys.length+1 &&
  keys.every(k=>Object.hasOwn(body,k))
const count = d => Object.keys(d.members).length
const modified = (result,wake) => ({result,write:true,wake})
const unchanged = result => ({result})
const proof = (state,code) => createHmac('sha256',state.salt).update(code).digest('hex')
const shape = d => ({id:d.id, screen:d.screen, seq:d.seq, updated:d.updated,
  members:count(d), received:!!(d.flags & 1), shown:!!(d.flags & 2), saved:!!(d.flags & 4)})
const view = (d,uid,now) => ({...shape(d), binding:d.members[uid], online:d.last>0 && now-d.last<recentWindow(d)})

function registry(records) {
  const byToken = new Map(), byId = new Map()
  if (!Array.isArray(records) || !records.length || records.length>64) throw Error('registry_size')
  for (const entry of records) {
    if (!entry || !ID.test(entry.id) || !/^[0-9a-f]{64}$/.test(entry.hash) ||
        byToken.has(entry.hash) || byId.has(entry.id) ||
        (entry.topic && !/^[a-zA-Z0-9]{1,64}$/.test(entry.topic))) throw Error('invalid_registry')
    byToken.set(entry.hash,entry)
    byId.set(entry.id,entry)
  }
  return { byToken,byId }
}

function fresh() {
  return {salt:randomBytes(32).toString('hex'), next:0, devices:{}, attempts:{}, reserved:{}}
}
const empty = () => ({screen:'',seq:0,updated:0,flags:0,recent:[],lastSend:{},invite:null})
function panelUpdate(state, record, body, now) {
  const {action,ticket,seq,flags} = body
  const hourly=body.idleMinutes===60
  if (!(hourly ? only(body,'ticket','seq','flags','idleMinutes') : only(body,'ticket','seq','flags')) ||
      typeof ticket !== 'string' ||
      !/^(?:[0-9a-f]{16})?$/.test(ticket) || (action==='pair' && !ticket) ||
      !Number.isInteger(seq) || seq<0 || seq>0xffffffff || ![0,1,3,5,7].includes(flags) ||
      (flags && !seq)) return unchanged(bad())

  const d = state.devices[record.id] ||= {id:record.id, ...empty(), counter:0,members:{},last:0}
  if (seq>d.counter) return unchanged(fail(409,'sequence_mismatch'))
  d.last=now
  if (hourly) d.idleMinutes=60
  else delete d.idleMinutes
  // Late receipts must never apply to a replacement message.
  if (d.seq && seq===d.seq) d.flags |= flags
  if (d.invite && d.invite.expires<=now) d.invite=null
  if (action==='pair') {
    for (const [digest,end] of Object.entries(state.reserved)) if (end<=now) delete state.reserved[digest]
    if (Object.keys(state.reserved).length>=512) return unchanged(fail(429,'rate_limited'))
    let code,digest
    do {
      code=String(randomInt(1000000)).padStart(6,'0')
      digest=proof(state,code)
    } while (state.reserved[digest])
    state.reserved[digest]=now+JOIN_MS*2
    d.invite={ticket,digest,expires:now+JOIN_MS}
    return modified(plain('P '+code+' '+(JOIN_MS/1000)))
  }
  if (action==='cancel' && ticket && d.invite?.ticket===ticket) d.invite=null
  const inviting = d.invite && d.invite.ticket===ticket ? 1 : 0
  // A rebooted unit already restores its saved scene. Never overwrite a newer
  // local scene with the same acknowledged and persisted cloud message.
  const send=d.seq && seq<d.seq && !(seq===0 && (d.flags & 4))
  return modified(plain(send ? 'M '+inviting+' '+d.seq+'\n'+d.screen : 'N '+inviting))
}

function join(state,uid,body,now,accounts) {
  if (!only(body,'code') || typeof body.code!=='string' || !/^\d{6}$/.test(body.code)) return unchanged(bad())
  for (const [key,item] of Object.entries(state.attempts)) if (item.until<=now) delete state.attempts[key]
  const prior=state.attempts[uid]
  const limited=fail(429,'rate_limited')
  if (prior?.count>=5 || (!prior && Object.keys(state.attempts).length>=512)) return unchanged(limited)
  const hash=proof(state,body.code)
  const d=Object.values(state.devices).find(v=>accounts.has(v.id) && v.invite?.digest===hash && v.invite.expires>now)
  if (!d) {
    const count=(prior?.count||0)+1
    state.attempts[uid]={count,until:count===5 ? now+JOIN_MS : prior?.until || now+JOIN_MS}
    return modified(count===5 ? limited : denied())
  }
  if (d.members[uid]) return unchanged(fail(409,'already_joined'))
  if (count(d)>=64) return unchanged(fail(409,'members_full'))
  delete state.attempts[uid]
  d.members[uid]=++state.next
  d.invite=null
  return modified(ok({device:view(d,uid,now)}),d.id)
}

function phone(state,session,body,now,accounts,validText) {
  const {uid} = session
  const {action,id,binding,text,requestId} = body
  if (action==='list' && only(body)) {
    return unchanged(ok({devices:Object.values(state.devices).filter(d=>accounts.has(d.id) && d.members[uid])
      .map(d=>view(d,uid,now))}))
  }
  if (action==='bind') return join(state,uid,body,now,accounts)
  if (!['read','display','unbind'].includes(action) || typeof id!=='string' || !ID.test(id) ||
      !Number.isSafeInteger(binding) || binding<=0) return unchanged(bad())
  const d=state.devices[id]
  if (!accounts.has(id) || !d || d.members[uid]!==binding) return unchanged(denied())
  if (action==='display') {
    if (!only(body,'id','binding','text','requestId') || typeof text!=='string' || !text.trim() ||
        Buffer.byteLength(text)>1024 || /[\u0000-\u001f\u007f-\u009f\u2028\u2029]/u.test(text) ||
        typeof requestId!=='string' || !/^[a-z0-9]{16,40}$/.test(requestId) ||
        !validText(text)) return unchanged(bad())
    const key=sha(binding+'|'+requestId)
    // Keep each member's last uncertain send even across a busy shared screen.
    const own=d.lastSend[binding]
    const prior=own?.key===key ? own : d.recent.find(item=>item.key===key)
    if (prior) {
      if (prior.hash!==sha(text)) return unchanged(fail(409,'id_conflict'))
      if (prior.seq!==d.seq) return unchanged(fail(409,'superseded'))
      return unchanged(ok({device:view(d,uid,now)}))
    }
    if (d.counter>=0xffffffff) return unchanged(fail(409,'sequence_limit'))
    d.seq=++d.counter
    d.screen=text
    d.flags=0
    d.updated=now
    d.lastSend[binding]={key,hash:sha(text),seq:d.seq,binding}
    d.recent.push(d.lastSend[binding])
    d.recent=d.recent.slice(-32)
    return modified(ok({device:view(d,uid,now)}),id)
  }
  if (!only(body,'id','binding')) return unchanged(bad())
  if (action==='read') return unchanged(ok({device:view(d,uid,now)}))
  delete d.members[uid]
  delete d.lastSend[binding]
  d.recent=d.recent.filter(item=>item.binding!==binding)
  if (!count(d)) Object.assign(d,empty())
  return modified(ok({released:id}),id)
}

// The single, versioned small-fleet document gives issuance, redemption and
// message replacement one commit order, including concurrent cloud instances.
function mailbox({store,records,authenticate,validText,wake=async()=>'disabled',now=Date.now}) {
  const {byToken,byId}=registry(records)
  return async function route(body,authorization) {
    try {
      if (!body || typeof body!=='object' || Array.isArray(body) || typeof body.action!=='string') return bad()
      const isDevice=['pair','sync','cancel'].includes(body.action)
      let screen,session
      if (isDevice) {
        const m=typeof authorization==='string' && /^Bearer ([a-f0-9]{64})$/.exec(authorization)
        screen=m && byToken.get(sha(m[1]))
        if (!screen) return fail(401,'unauthorized')
      } else {
        session=await authenticate(authorization)
        if (session.status) return session
        if (!/^[a-f0-9]{31}$/.test(session.uid) || !Number.isFinite(session.until)) return expired()
      }
      for (let i=0;i<10;i++) {
        const row=await store.read()
        const t=now()
        if (session && session.until<=t) return expired()
        const change=screen ? panelUpdate(row.state,screen,body,t) :
          phone(row.state,session,body,t,byId,validText)
        if (!change.write) return change.result
        if (session && session.until<=now()) return expired()
        if (!await store.save(row.version,row.state)) continue
        if (change.wake) {
          // The durable message is authoritative. Waking a disconnected
          // board may fail, in which case its next poll fetches the latest.
          let result
          try { result=await wake(byId.get(change.wake)) } catch {}
          if (body.action==='display') {
            change.result.data.wake = result==='accepted' || result==='disabled' ? result : 'failed'
          }
        }
        return change.result
      }
      return fail(409,'conflict')
    } catch { return fail(503,'unavailable') }
  }
}
module.exports={mailbox,fresh,registry,JOIN_MS}
