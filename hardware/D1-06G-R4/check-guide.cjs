// Local viewer regression test, executed against the generated offline file.
const path=require('node:path'), fs=require('node:fs'), url=require('node:url'), assert=require('node:assert/strict');
const {chromium}=require(require.resolve('playwright',{paths:[__dirname,path.join(require('node:os').homedir(),'.cache/codex-runtimes/codex-primary-runtime/dependencies/node')]}));
(async()=>{
 const dir=path.resolve(process.argv[2]);
 fs.mkdirSync(dir,{recursive:true});
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROME_PATH||'C:/Program Files/Google/Chrome/Application/chrome.exe',args:['--use-angle=swiftshader','--enable-unsafe-swiftshader']});
 try{
  const page=await browser.newPage({viewport:{width:1140,height:905}});
  const errors=[];
  page.on('pageerror',e=>errors.push(e.message));
  await page.route(/^https?:/,r=>r.abort());
  await page.goto(url.pathToFileURL(path.join(__dirname,'START.html')).href);
  await page.waitForTimeout(250);
  assert.deepEqual(errors,[]);
  assert(await page.locator('#viewer').isVisible());
  assert(await page.locator('img').evaluateAll(t=>t.length===2 && t.every(i=>i.naturalWidth>0)));
  await page.screenshot({path:path.join(dir,'overview.png'),fullPage:true});
  await page.locator('#end').screenshot({path:path.join(dir,'end.png')});
  for(const key of ['normal','open','rear','side']){
   await page.locator('[data-view='+key+']').click();
   if(key==='open')assert.equal(await page.locator('#apart').inputValue(),'19');
   await page.waitForTimeout(100);
   await page.locator('#viewer').screenshot({path:path.join(dir,key+'.png')});
  }
  for(const width of [1140,768,390,360]){
   await page.setViewportSize({width,height:860});
   await page.waitForTimeout(110);
   assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
  }
  assert.deepEqual(errors,[]);
  console.log('Local guide verified. Four views, two thumbnails, four viewport sizes.');
 }finally{await browser.close()}
})().catch(e=>{console.error(e);process.exit(1)});
