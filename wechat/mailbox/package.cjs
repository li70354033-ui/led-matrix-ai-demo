'use strict'

const fs = require('node:fs')
const path = require('node:path')
const { registry } = require('./service')
const { generate }=require('./font.cjs')

function build(out,records,template=false) {
  if (!path.isAbsolute(out) || path.resolve(out).toLowerCase().startsWith(path.resolve(__dirname,'../..').toLowerCase())) {
    throw Error('Use an absolute path outside the repository')
  }
  if (template) {
    if (!Array.isArray(records) || records.length) throw Error('Template must have no keys')
  } else registry(records)
  if (records.some(r=>Object.keys(r).some(k=>!['id','hash','topic'].includes(k)))) throw Error('Unexpected registry field')
  const dir=path.join(out,'uniCloud-alipay')
  const fn=path.join(dir,'cloudfunctions','d1-mailbox')
  if (fs.existsSync(dir)) throw Error('Use fresh output')
  const mini=path.join(out,'client','mini')
  fs.mkdirSync(mini,{recursive:true})
  const font=generate(mini)
  const glyphs=[]
  for (let i=0;i<font.length;i+=35) glyphs.push(font.readUInt16BE(i))
  fs.mkdirSync(fn,{recursive:true})
  const db=path.join(dir,'database')
  fs.mkdirSync(db)
  for (const name of ['index.js','service.js','wake.js','package.json']) fs.copyFileSync(path.join(__dirname,name),path.join(fn,name))
  fs.writeFileSync(path.join(fn,'registry.json'),JSON.stringify(records)+'\n')
  fs.writeFileSync(path.join(fn,'glyphs.json'),JSON.stringify(glyphs)+'\n')
  const src=fs.readFileSync(path.resolve(__dirname,'../uniCloud-alipay/cloudfunctions/d1-check/service.js'),'utf8')
  const cut=(a,b)=>{
    const i=src.indexOf(a), j=src.indexOf(b)
    if (i<0 || j<=i) throw Error('Review login adapter')
    return src.slice(i,j)
  }
  fs.writeFileSync(path.join(fn,'authenticate.js'),"'use strict'\nconst {createHash}=require('node:crypto')\n"+
    cut('const fingerprint =','const ok =')+cut('async function authenticate(','// Only code2Session')+
    'module.exports = {authenticate}\n')
  const schema='d1-mailbox.schema.json'
  fs.copyFileSync(path.join(__dirname,schema),path.join(db,schema))
  if (typeof require(path.join(fn,'index.js')).main!=='function') throw Error('Missing entry point')
  return fn
}
module.exports={build}
if (require.main===module) {
  const records=JSON.parse(fs.readFileSync(0,'utf8').trim().replace(/^\uFEFF/,''))
  build(process.argv[2],records,process.argv[3]==='--template')
  console.log('D1 mailbox package ready. Provisioned slots:',records.length)
}
