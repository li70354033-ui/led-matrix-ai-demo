'use strict'
// Matrix 19 records share the firmware's 35-byte stride. The build produces
// base64 data, so no filesystem permissions or download domain are necessary.
const font = require('./matrix-data')
let bytes
// Fallback for clients without wx.base64ToArrayBuffer. Data is build-generated.
function decode(s) {
  const alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/'
  const table = new Uint8Array(128)
  for (let i=0;i<64;i++) table[alphabet.charCodeAt(i)] = i
  const raw = new Uint8Array(Math.floor(s.replace(/=+$/, '').length * 3 / 4))
  let acc=0, bits=0
  for (let i=0,n=0;n<raw.length && i<s.length;i++) {
    acc=(acc<<6) | table[s.charCodeAt(i)]
    bits+=6
    if (bits>=8) { bits-=8; raw[n++]=acc>>>bits }
  }
  return raw
}
function getBytes() {
  if (!bytes) {
    bytes = typeof wx !== 'undefined' && wx.base64ToArrayBuffer
      ? new Uint8Array(wx.base64ToArrayBuffer(font))
      : decode(font)
  }
  return bytes
}
function find(b, cp) {
  let l = 0, h = b.length / 35
  while (l < h) {
    const m = (l+h) >>> 1
    const p = m*35, id = (b[p]<<8) | b[p+1]
    if (id === cp) return p
    if (id < cp) l = m+1
    else h = m
  }
  return -1
}

function layout(s) {
  const b = getBytes()
  const glyphs = []
  let width = 0, replacements = 0, text = ''
  for (const ch of s) {
    let p = find(b, ch.codePointAt(0))
    if (p < 0) {
      p = find(b, 63)
      replacements++
      text += '?'
    } else text += ch
    glyphs.push({p, x:width})
    width += b[p+2]
  }
  return { text, width, glyphs, replacements }
}

function frame(scene, offset = 0) {
  const b = getBytes(), rows = Array.from({length:16}, () => Array(48).fill('0'))
  const start = scene.width <= 48 ? -Math.floor((48-scene.width)/2) : Math.max(0, Math.floor(offset)) % (scene.width+16)
  for (const { p, x } of scene.glyphs) {
    const w = b[p+2]
    let left = x-start
    if (scene.width > 48 && left+w <= 0) left += scene.width+16
    if (left>=48 || left+w<=0) continue
    for (let y=0; y<16; y++) {
      const mask = (b[p+3+2*y]<<8) | b[p+4+2*y]
      for (let j = Math.max(0,-left); j<w && left+j<48; j++) {
        if (mask & (0x8000>>>j)) rows[y][left+j]='1'
      }
    }
  }
  return rows.map(r=>r.join(''))
}

module.exports = {layout,frame}
