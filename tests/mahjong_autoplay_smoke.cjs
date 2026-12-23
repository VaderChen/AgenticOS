// 從離線 HTML 操作。詳解走真實時間，整局另縮短出牌間隔，逐手核對存局。
'use strict'
const assert=require('node:assert/strict')
const {readFileSync}=require('node:fs')
const {pathToFileURL}=require('node:url')
const pw=require('playwright-core')
const replay=Function(readFileSync('apps/games/mahjong/rules.js','utf8')+';return replayTable')()
const file=pathToFileURL(process.argv[2]||'build/mahjong/全民打麻將.html').href
const key='agenticos.mahjong.table.v9'
async function run(engine){
 const browser=await pw[engine].launch(engine==='webkit'?{executablePath:process.env.GAMES_WEBKIT_BIN}:{})
 const errors=[]
 try{
  const makePage=async(initial=115)=>{
   const p=await browser.newPage({isMobile:true,hasTouch:true,viewport:{width:393,height:852},deviceScaleFactor:2})
   p.setDefaultTimeout(6000)
   p.on('pageerror',e=>errors.push(e.message))
   await p.route(/^https?:/,r=>r.abort())
   await p.addInitScript(([k,initial])=>{
    let seed=initial
    Math.random=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/4294967296)
    window.moves=()=>JSON.parse(sessionStorage.getItem(k)).moves
    const later=window.setTimeout.bind(window)
    window.decisions=[]
    let count
    new MutationObserver(()=>{
     const next=document.querySelector('.overlay .countdown')
     if(next&&count!==next){
      window.fast=false
      window.started=performance.now()
     }
     if(count&&!next&&!document.querySelector('.overlay'))window.duration=performance.now()-started
     count=next
    }).observe(document,{subtree:true,childList:true})
    window.setTimeout=(fn,ms,...args)=>{
     if(!window.fast||document.querySelector('.overlay,.cinema'))return later(fn,ms,...args)
     const lesson=document.querySelector('.lesson')
     if(lesson&&ms===1200)decisions.push({
      index:moves().length,heading:lesson.querySelector('strong').textContent,
      why:lesson.querySelector('.why')?.textContent||lesson.lastChild.textContent,
      tile:document.querySelector('.coached')?.dataset.t
     })
     return later(fn,0,...args)
    }
   },[key,initial])
   await p.goto(file)
   return p
  }
  const p=await makePage()
  const get=id=>p.locator('[data-do="'+id+'"]')
  const tap=id=>get(id).tap()
  const shot=async name=>{
   if(process.env.MAHJONG_SCREENSHOTS)await p.screenshot({path:process.env.MAHJONG_SCREENSHOTS+'/'+engine+'-'+name+'.png',scale:'css'})
  }
  await tap('rotate');await tap('start');await tap('audio');await tap('tip')
  const lesson=await p.innerText('.lesson')
  const tile=Number(await p.locator('.coached').getAttribute('data-t'))
  assert.match(lesson,/建議打/)
  await tap('explain')
  await p.waitForTimeout(2150)
  assert.equal(await p.locator('.analysis[open]').count(),1,'教學詳解應等玩家關閉')
  await p.locator('.analysis button').tap()
  await tap('tip')
  assert.equal(await get('tip').innerText(),'代打')
  assert.equal(await p.innerText('.lesson'),lesson)
  assert.equal(await p.locator('.hand [data-do]').count(),0)
  await shot('auto')
  await tap('takeOver')
  assert.equal(await get('tip').innerText(),'教學')
  await p.waitForTimeout(3100)
  assert.deepEqual(await p.evaluate(()=>moves()),[-2])
  await tap('tip');await p.reload()
  assert.equal(await get('tip').innerText(),'教學')
  assert.deepEqual(await p.evaluate(()=>moves()),[-2])
  await tap('tip');await tap('explain')
  await p.evaluate(()=>window.dispatchEvent(new Event('blur')))
  await p.waitForTimeout(2110)
  assert.equal(await p.locator('.analysis[open]').count(),1)
  assert.deepEqual(await p.evaluate(()=>moves()),[-2])
  await p.evaluate(()=>{
   window.begin=performance.now()
   document.querySelector('.analysis').addEventListener('close',()=>{window.elapsed=performance.now()-begin})
   window.dispatchEvent(new Event('focus'))
  })
  await shot('analysis')
  await p.waitForTimeout(5500)
  assert.match(await p.innerText('.analysis[open] header'),/代打已暫停/)
  assert.deepEqual(await p.evaluate(()=>moves()),[-2])
  await p.locator('.analysis button').tap()
  await p.waitForFunction(()=>moves().length>1)
  assert.equal(await p.locator('.analysis').count(),0)
  const [ms,step]=await p.evaluate(()=>[elapsed,performance.now()-begin-elapsed])
  assert(step>=1150&&step<1750,'一般代打每步約 1.2 秒，實際 '+step)
  console.log(engine,'關閉詳解後執行建議',Math.round(step),'毫秒')
  assert(ms>=5400,'詳解必須等到使用者手動關閉')
  assert.equal(await p.evaluate(()=>moves()[1]),tile)
  await tap('takeOver')
  await p.close()
  for(const [clicks,expected] of [[1,600],[2,3000]]){
   const timing=await makePage()
   const actual=await timing.evaluate(async count=>{
    const click=id=>document.querySelector('[data-do="'+id+'"]').click()
    click('rotate');click('start');click('audio');click('tip')
    for(let i=0;i<count;i++)click('speed')
    await new Promise(requestAnimationFrame)
    const start=performance.now()
    click('tip')
    return new Promise(resolve=>{
     const monitor=new MutationObserver(()=>{
      if(moves().length===1)return
      monitor.disconnect()
      resolve(performance.now()-start)
     })
     monitor.observe(document.querySelector('#mj'),{subtree:true,childList:true})
     window.setTimeout(()=>{monitor.disconnect();resolve(-1)},4500)
    })
   },clicks)
   assert(actual>=expected-30&&actual<=expected+500,'代打時間 '+actual+'，預期 '+expected)
   console.log(engine,clicks===1?'快速':'慢速','代打首張',Math.round(actual),'毫秒')
   await timing.close()
  }
  const counts={}
  for(const story of [false,true]){
   // 標準牌山涵蓋吃碰，故事牌山另包含玩家主動過牌。
   const page=await makePage(story?21:115)
   await page.evaluate(story=>{
    const click=id=>document.querySelector('[data-do="'+id+'"]').click()
    click('rotate')
    if(story)click('mode1')
    click('start')
    if(story)click('beginDuel')
    click('audio');click('tip')
    window.fast=true
    click('tip')
   },story)
   await page.waitForSelector('.overlay,.cinema',{timeout:20000})
   const [s,decisions]=await page.evaluate(k=>[JSON.parse(sessionStorage.getItem(k)),window.decisions],key)
   assert.equal(s.chapter,story?0:null)
   assert(decisions.length>2)
   const restore=n=>replay([.5,.5,.5,.5],s.level,s.dealer,s.round,s.streak,s.wall,s.moves.slice(0,n))
   assert(restore().result)
   if(story){
    const guests=new Set()
    for(let i=0;i<s.moves.length;i++){
     const g=restore(i),p=g.phase==='claim'?g.actor:g.turn
     if(p%2===0||g.phase==='draw')continue
     guests.add(p)
     g.ai(true)
     assert.equal(g.movesLog.at(-1),s.moves[i],'陪局者應採防守策略')
    }
    assert.equal(guests.size,2)
   }
   const indices=new Set()
   for(const {heading,index,tile,why} of decisions){
    assert(!indices.has(index),'每手只排一次動作')
    indices.add(index)
    const g=restore(index),code=s.moves[index]
    assert.equal(g.phase==='claim'?g.actor:g.turn,0)
    const best=g.expert(0)
    const option=best.option
    const kind=option?.[0]||'打'
    assert(why&&heading.startsWith('建議'+(kind==='胡'&&g.phase==='play'?'自摸':kind)),heading)
    assert.equal(code,!option?best.discard:kind==='過'?-1:34+g.options.indexOf(option),heading)
    if(!option)assert.equal(Number(tile),code)
    counts[kind]=(counts[kind]||0)+1
   }
   if(!story||await page.locator('.countdown').count()){
    const status=page.locator('.overlay .countdown')
    assert.equal(await status.innerText(),'3')
    if(process.env.MAHJONG_SCREENSHOTS)await page.screenshot({path:process.env.MAHJONG_SCREENSHOTS+'/'+engine+'-next.png',scale:'css'})
    await page.waitForFunction(()=>document.querySelector('.countdown')?.textContent==='2')
    assert.deepEqual(await page.evaluate(()=>moves()),s.moves,'倒數未滿應保留本局')
    await page.waitForFunction(()=>window.duration>0)
    const [duration,next]=await page.evaluate(k=>[window.duration,JSON.parse(sessionStorage.getItem(k))],key)
    assert(duration>=2900&&duration<3900,'續局耗時 '+duration)
    assert.equal(next.history.length,1)
    assert.deepEqual(next.points,s.points.map((v,i)=>v+restore().result.delta[i]))
    assert.equal(await page.innerText('[data-do=tip]'),'代打')
    console.log(engine,story?'故事':'標準','自動續局',Math.round(duration),'毫秒')
   }else{
    assert.equal(await page.locator('.storyEnd,.cinema').count(),1)
    await page.waitForTimeout(5200)
    assert.deepEqual(await page.evaluate(()=>moves()),s.moves,'不跳過故事決勝畫面')
   }
   await page.close()
  }
  assert(counts['打']&&counts['吃']&&counts['碰']&&counts['過'])
  // 固定起手先暗槓、由牌尾補紅中自摸，核對兩個連續決定和結算停點。
  const fixed=await makePage()
  await fixed.locator('[data-do=start]').tap()
  await fixed.evaluate(k=>{
   const hand=[0,0,0,0,1,2,3,11,12,13,19,20,21,30,30,30,31]
   const stock=Array.from({length:144},(_,i)=>i<136?i%34:i-102)
   for(const t of [...hand,31])stock.splice(stock.indexOf(t),1)
   const wall=Array.from({length:65},(_,i)=>i%4?stock.shift():hand.shift()).concat(stock,31)
   const s=JSON.parse(sessionStorage.getItem(k))
   Object.assign(s,{wall,moves:[-2],sound:false,teaching:true,talk:null})
   window.addEventListener('pagehide',()=>{
    for(const store of [sessionStorage,localStorage])store.setItem(k,JSON.stringify(s))
   },{once:true})
  },key)
  await fixed.reload()
  assert.match(await fixed.innerText('.lesson'),/建議暗槓/)
  await fixed.evaluate(()=>{window.fast=true;document.querySelector('[data-do=tip]').click()})
  await fixed.waitForSelector('.verdict')
  assert.match(await fixed.innerText('.verdict h2'),/你 自摸/)
  assert.deepEqual(await fixed.evaluate(()=>moves()),[-2,34,34])
  assert.deepEqual(await fixed.evaluate(()=>decisions.map(d=>d.heading)),['建議暗槓一萬','建議自摸'])
  const pause=fixed.locator('[data-do=pauseNext]')
  await fixed.waitForFunction(()=>document.querySelector('.countdown')?.textContent==='2')
  await fixed.evaluate(()=>window.dispatchEvent(new Event('blur')))
  await fixed.waitForTimeout(4200)
  assert.equal(await fixed.innerText('.countdown'),'2')
  await fixed.evaluate(()=>window.dispatchEvent(new Event('focus')))
  await fixed.waitForFunction(()=>document.querySelector('.countdown')?.textContent==='3')
  await pause.tap()
  assert.equal(await pause.innerText(),'恢復倒數')
  assert.equal(await fixed.locator('.countdown').count(),0)
  await fixed.waitForTimeout(5100)
  assert.deepEqual(await fixed.evaluate(()=>moves()),[-2,34,34])
  await pause.tap()
  assert.equal(await fixed.innerText('.countdown'),'3')
  await fixed.locator('[data-do=next]').tap()
  await fixed.locator('[data-do=takeOver]').waitFor()
  assert.equal(await fixed.evaluate(k=>JSON.parse(sessionStorage.getItem(k)).history.length,key),1)
  assert.equal(await fixed.innerText('[data-do=tip]'),'代打')
  await fixed.close()
  assert.deepEqual(errors,[])
  console.log(engine,'一般教學、接手、重載與背景暫停通過。詳解',Math.round(ms),'毫秒。標準與故事兩局代打核對',counts)
 }finally{await browser.close()}
}
;(async()=>{for(const engine of ['webkit','chromium'])await run(engine)})().catch(e=>{console.error(e);process.exitCode=1})
