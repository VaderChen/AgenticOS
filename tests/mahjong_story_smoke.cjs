// 只置換存局中合法的牌山和起始點數，透過單檔原有的重播、摸牌、胡牌與結算流程闖關。
'use strict'
const assert=require('node:assert/strict')
const pw=require('playwright-core')
const {pathToFileURL}=require('node:url')
const file=pathToFileURL(process.argv[2]||'build/mahjong/全民打麻將.html').href
const key='agenticos.mahjong.table.v9',lights='agenticos.mahjong.lights.v1'
const rivals=['小晴','阿凱','星星','海龍叔','紅玉姐','俊傑','林教授','阿滿嬤']
function fixedWall(){
 const win=[0,1,2,3,4,5,11,12,13,19,20,21,30,30,30,31,31]
 const stock=Array.from({length:144},(_,i)=>i<136?i%34:i-102)
 for(const t of win)stock.splice(stock.indexOf(t),1)
 return Array.from({length:65},(_,i)=>i%4?stock.shift():win.shift()).concat(stock)
}
async function run(engine){
 const browser=await pw[engine].launch(engine==='webkit'?{executablePath:process.env.GAMES_WEBKIT_BIN}:{})
 try{
  const page=await browser.newPage({isMobile:true,hasTouch:true,viewport:{width:852,height:393},deviceScaleFactor:2})
  const errors=[]
  page.on('pageerror',e=>errors.push(e.message))
  page.setDefaultTimeout(6000)
  await page.route(/^https?:/,r=>r.abort())
  const button=id=>page.locator('[data-do="'+id+'"]')
  const tap=id=>button(id).tap()
  const saved=()=>page.evaluate(k=>JSON.parse(sessionStorage.getItem(k)),key)
  const progress=()=>page.evaluate(k=>Number(localStorage.getItem(k)),lights)
  async function deal(dealer,points,teaching=false){
   await page.evaluate(([key,wall,dealer,points,teaching])=>{
    const x=JSON.parse(sessionStorage.getItem(key))
    Object.assign(x,{dealer,wall,moves:[-2],talk:null,sound:false,speed:340,teaching})
    if(points)x.points=points
    window.addEventListener('pagehide',()=>{for(const s of [sessionStorage,localStorage])s.setItem(key,JSON.stringify(x))},{once:true})
   },[key,fixedWall(),dealer,points,teaching])
   await page.reload()
  }
  async function check(label){
   const visible=await page.evaluate(()=>{
    const r=document.querySelector('#mj').getBoundingClientRect()
    return [...document.querySelectorAll('.setup,.chapter,.cinema footer,.story nav,.story header,.storyEnd,.duelScore,.overlay button')].every(el=>{
     const a=el.getBoundingClientRect()
     return a.left>=r.left-1&&a.top>=r.top-1&&a.right<=r.right+1&&a.bottom<=r.bottom+1
    })
   })
   assert(visible,label+' 超出牌桌')
   if(process.env.MAHJONG_SCREENSHOTS)await page.screenshot({path:process.env.MAHJONG_SCREENSHOTS+'/'+engine+'-'+label+'.png',scale:'css'})
  }
  await page.goto(file)
  await page.evaluate(async()=>{const img=new Image();img.src=getComputedStyle(document.querySelector('.art'),':before').backgroundImage.slice(5,-2);await img.decode()})
  await check('standard')
  await tap('faces')
  const seen=new Set(),calls=new Set()
  let birds=0
  for(let i=0;i<8;i++){
   const labels=await page.locator('.expressions .reaction').evaluateAll(els=>els.map(el=>el.getAttribute('aria-label')))
   assert.equal(labels.length,15)
   labels.forEach(s=>seen.add(s))
   const sample=page.locator('.callPreview')
   assert.equal(await sample.locator('strong').innerText(),'一索')
   if((await sample.innerText()).includes('小鳥'))birds++
   const previews=await page.evaluate(()=>{
    const out=[]
    for(let j=0;j<8;j++){
     const box=document.querySelector('.callPreview')
     out.push([box.querySelector('.tile').title,box.querySelector('strong').textContent,box.lastChild.textContent])
     document.querySelector('[data-do=nextCall]').click()
    }
    return out
   })
   assert.deepEqual(previews.slice(0,4).map(x=>x[0]),['一索','紅中','青發','白板'])
   for(const [tile,name,line] of previews){assert.equal(tile,name);calls.add(line)}
   if(i===0){
    const sheets=await page.evaluate(async()=>{
     const sources=new Set([...document.querySelectorAll('.expressions .reaction')].map(el=>getComputedStyle(el,':before').backgroundImage))
     for(const src of sources){const im=new Image();im.src=src.slice(5,-2);await im.decode()}
     return sources.size
    })
    assert.equal(sheets,5)
   }
   await check('faces'+i)
   await tap('nextFace')
  }
  assert.equal(seen.size,120)
  assert.equal(calls.size,64)
  assert(birds>0&&birds<8)
  await tap('prevFace');await tap('close')
  await tap('pick0');await tap('level3')
  await tap('mode1');await tap('mode1')
  assert.equal(await button('mode1').getAttribute('aria-pressed'),'true')
  assert.equal(await page.locator('.cinema,.hand').count(),0)
  assert.equal(await button('recap').count(),0)
  assert.equal(await saved(),null)
  await check('home')
  await tap('rules');assert.match(await page.innerText('.overlay'),/放槍一家付.*人胡限莊家首張放槍/s);await tap('close')
  await tap('mode0');assert(await button('start').isDisabled())
  await tap('mode1');await tap('start');await check('opening')
  assert.match(await page.innerText('.cinema'),/序章.*箱底的約定/s)
  assert.equal(await saved(),null)
  await tap('returnStory')
  assert.equal(await saved(),null)
  assert.equal(await page.locator('.story nav button:disabled').count(),7)
  await button('stage7').evaluate(el=>{el.disabled=false;el.click()})
  assert((await page.innerText('.chapter')).includes(rivals[0]))
  await tap('start');await tap('beginDuel')
  await button('hand0').waitFor()
  await check('board')
  assert.ok(await page.evaluate(()=>{
   const box=s=>document.querySelector(s).getBoundingClientRect()
   const offset=box('[data-do=leave]').left-box('#mj').left
   const text=document.createRange()
   const leave=document.querySelector('[data-do=leave]')
   text.selectNodeContents(leave)
   text.setStart(leave.firstChild,'‹ '.length)
   return offset>box('#mj').width*.04&&offset<box('#mj').width*.06&&
    Math.abs(box('.actionNote').left-text.getBoundingClientRect().left)<1&&
    box('[data-do=records]').right<box('.rival').left
  }),'左上按鈕應內縮，出牌訊息應與「關卡」的首字對齊')
  assert.equal(await button('atlas').count(),0)
  await tap('records');assert.match(await page.innerText('.overlay'),/阿貓.*小晴.*阿狗/s);await tap('close')
  const original=await saved()
  await page.evaluate(k=>{
   const x=JSON.parse(sessionStorage.getItem(k))
   x.picks=[2,3,4]
   x.log=['阿凱 打出 一萬','阿滿嬤 碰','小晴 打出 中','你 碰 發','你 打出 白']
   x.talk=[1,'副歌來啦！','claim']
   addEventListener('pagehide',()=>sessionStorage.setItem(k,JSON.stringify(x)),{once:true})
  },key)
  await page.reload()
  const resumed=await saved()
  assert.equal(resumed.chapter,0)
  assert.deepEqual(resumed.picks,[-1,3,-1])
  assert.deepEqual(resumed.log,['阿貓 打出 一萬','阿狗 碰','小晴 打出 紅中','你 碰 青發','你 打出 白板'])
  assert.equal(resumed.talk,null)
  assert.deepEqual(resumed.wall,original.wall)
  assert.deepEqual(resumed.moves,original.moves)
  await deal(0,[100,10,1000,10]);await tap('act0')
  await tap('next')
  assert((await saved()).points[1]<0)
  assert.equal(await progress(),0)
  for(const [scores,reason] of [[[100,100,1000,100],'挑戰未過關'],[[100,100,100,100],'平手']]){
   await deal(1,scores)
   await button('retry').waitFor()
   assert.equal(await page.locator('.verdict .silhouette').count(),1)
   assert.match(await page.innerText('.verdict'),/阿貓 自摸/)
   assert(!(await page.innerText('.verdict')).includes('「'))
   await check(reason==='平手'?'tie':'lost')
   assert((await page.innerText('.storyEnd')).includes(reason))
   await tap('retry')
   assert.deepEqual((await saved()).points,[100,100,100,100])
   assert.equal(await progress(),0)
  }
  await tap('leave');await tap('exit')
  await tap('recap');await tap('returnStory')
  assert.equal(await saved(),null)
  await tap('mode0')
  assert(await button('start').isDisabled())
  assert(await button('level3').evaluate(el=>el.classList.contains('chosen')))
  await tap('mode1')
  for(let i=0;i<8;i++){
   await check('stage'+i)
   assert((await page.innerText('.chapter')).includes(rivals[i]))
   await tap('start')
   const state=await saved()
   assert.equal(state.chapter,i)
   assert.equal(state.level,Math.floor(i/2))
   assert.equal(state.points[2],100+50*Math.floor(i/2))
   assert.deepEqual(state.picks,[-1,[3,2,6,5,0,7,1,4][i],-1])
   assert.equal(await page.locator('.person .silhouette').count(),2)
   assert.equal(await page.locator('.person .reaction').count(),1)
   assert.deepEqual(await page.locator('.person:not(.rival) strong').allTextContents(),['阿貓','阿狗'])
   assert((await page.innerText('.rival')).includes(rivals[i]))
   await deal(0)
   await tap('act0')
   assert.equal(await progress(),i+1)
   if(i===0)await page.reload()
   await check('scene'+(i+1))
   assert.equal(await page.locator('.scene').count(),1)
   await tap('settle')
   await check('result'+(i+1))
   await tap(i===7?'exit':'advance')
  }
  await page.reload();await tap('mode1')
  assert.equal(await page.locator('.story nav button:enabled').count(),8)
  await tap('recap')
  for(let i=0;i<8;i++)await tap('nextScene')
  assert((await page.innerText('.cinema')).includes('就等你了'))
  await tap('previousScene');await tap('returnStory');await tap('stage0')
  await tap('start');await deal(0);await tap('act0');await tap('settle');await tap('exit')
  assert.equal(await progress(),8)
  await tap('mode0');await tap('start')
  assert.deepEqual((await saved()).points,[1000,1000,1000,1000])
  assert.equal((await saved()).chapter,null)
  assert.equal(await page.locator('.person .reaction').count(),3)
  assert.equal(await page.locator('.silhouette').count(),0)
  // 從代打離桌、存局帶入教學、結算換局及進出故事，都不得讓巔峰啟用教學或代打。
  await tap('tip');await tap('tip')
  assert.equal(await button('tip').textContent(),'代打')
  await tap('leave');await tap('exit')
  await tap('level4');await check('peak')
  assert.equal(await button('atlas').count(),1)
  await tap('mode1');assert.equal(await button('level4').count(),0)
  await tap('mode0');await tap('start')
  async function onlyHints(){
   assert.equal(await button('atlas').count(),0)
   assert.equal((await saved()).level,4)
   assert.equal((await saved()).teaching,false)
   assert.match(await page.innerText('.keys'),/巔峰/)
   for(let i=0;i<4;i++){
    assert.equal(await button('tip').textContent(),i%2?'提示關':'提示開')
    assert.doesNotMatch(await button('tip').getAttribute('aria-label'),/教學|代打/)
    assert.equal(await page.locator('.lesson,.coached,.recommended,[data-do=takeOver],[data-do=explain]').count(),0)
    await tap('tip')
   }
  }
  await onlyHints()
  await deal(0,null,true);await onlyHints()
  await tap('act0');await button('next').waitFor()
  assert.equal(await page.locator('.countdown').count(),0)
  await tap('next');await onlyHints()
  await tap('hand0');await tap('hand0')
  await page.waitForFunction(()=>document.querySelector('.river .tile'))
  await page.waitForFunction(()=>document.querySelector('[data-do=pass],[data-do=hand0],.verdict'))
  assert.equal((await saved()).level,4)
  await tap('leave');await tap('exit');await tap('mode1');await tap('start')
  await tap('tip');await page.reload()
  assert.equal((await saved()).standard.level,4)
  assert.equal(await button('tip').textContent(),'教學')
  await tap('leave');await tap('exit');await tap('mode0')
  assert.equal(await page.innerText('.choose .chosen'),'巔峰')
  assert.deepEqual(errors,[])
  console.log(engine,'選模式留首頁、按開始看序章、取消與直接開桌、放槍規則、標準模式、120 張表情、八關固定牌山胡牌、剪影陪局者、舊存局轉換、陪局負分、雙方歸零、重試、存局、回顧、重玩、巔峰限制與跨模式續玩通過')
 }finally{await browser.close()}
}
;(async()=>{for(const engine of ['webkit','chromium'])await run(engine)})().catch(e=>{console.error(e);process.exitCode=1})
