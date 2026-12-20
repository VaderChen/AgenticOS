// 逐步推進單檔的實際計時器，每次出牌後以牌山和操作紀錄重播，核對畫面。
'use strict'
const fs=require('node:fs')
const assert=require('node:assert/strict')
const {pathToFileURL}=require('node:url')
const pw=require('playwright-core')
const replay=Function(fs.readFileSync('apps/games/mahjong/rules.js','utf8')+';return replayTable')()
const key='agenticos.mahjong.table.v9'
const file=process.argv[2]||'build/mahjong/全民打麻將.html'
async function check(engine){
 const browser=await pw[engine].launch(engine==='webkit'?{executablePath:process.env.GAMES_WEBKIT_BIN}:{})
 const errors=[]
 try{
  const page=await browser.newPage({isMobile:true,hasTouch:true,viewport:{width:393,height:852},deviceScaleFactor:2,colorScheme:'light'})
  page.on('pageerror',e=>errors.push(e.message))
  await page.route(/^https?:/,route=>route.abort())
  await page.addInitScript(()=>{
   let seed=115,number=0
   Math.random=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/4294967296)
   const jobs=new Map()
   window.setTimeout=fn=>{jobs.set(++number,fn);return number}
   window.clearTimeout=id=>jobs.delete(id)
   window.advance=()=>{
    if(jobs.size!==1)throw Error('預期只有下一個對手動作，實際 '+jobs.size)
    const [id,fn]=jobs.entries().next().value
    jobs.delete(id);fn()
   }
  })
  await page.goto(pathToFileURL(file).href)
  let rounds=0,added=0,steps=0,detached=0,replaced=0
  await page.evaluate(async()=>{
   const click=id=>document.querySelector('[data-do="'+id+'"]').click()
   // 刻意讓顯示通知與旋轉、開桌落在同一幀。等版面穩定才檢查第一個摸牌計時器。
   window.dispatchEvent(new Event('pageshow'))
   click('rotate');click('start');click('audio');click('tip')
   await new Promise(requestAnimationFrame)
   await new Promise(requestAnimationFrame)
   const board=document.querySelector('.board')
   let added=0
   function countNew(records){
    for(const change of records)for(const el of change.addedNodes)
     if(el.nodeType===1)added+=1+el.querySelectorAll('*').length
   }
   const observer=new MutationObserver(countNew)
   observer.observe(board,{subtree:true,childList:true})
   const all=selector=>[...board.querySelectorAll(selector)]
   window.step=async key=>{
    added=0
    const portraits=all('.person .portrait')
    const regions=all('.center,.hand,.actions,.hints,.actionNote,.keys')
    if(regions.length!==6)throw Error('牌桌區塊不完整')
    const choice=board.querySelector('.recommended,.coached')
    if(document.querySelector('[data-do=next]'))click('next')
    else if(choice){choice.click();if(choice.classList.contains('tile'))choice.click()}
    else {
     window.advance()
     await new Promise(requestAnimationFrame)
    }
    const state=JSON.parse(sessionStorage.getItem(key))
    const tiles=all('.hand > .tile')
    const river=all('.river').map(el=>[...el.children].map(t=>+t.dataset.t))
    const hand=tiles.map(t=>+t.dataset.t)
    const enabled=tiles.map(t=>t.dataset.do||'')
    countNew(observer.takeRecords())
    if(!board.isConnected||document.querySelector('.lobby'))throw Error('牌桌消失')
    return {state,river,hand,enabled,added,detached:portraits.filter(el=>!el.isConnected).length,
     replaced:regions.filter(el=>!el.isConnected).length,wall:board.querySelector('.center strong').textContent,
     recent:all('.recent').map(t=>+t.dataset.t),end:!!document.querySelector('[data-do=next]')}
   }
  })
  while(rounds<3){
   assert(++steps<=800)
   const info=await page.evaluate(k=>window.step(k),key)
   const s=info.state
   added+=info.added;detached+=info.detached;replaced+=info.replaced
   assert.equal(s.resumes,0)
   const g=replay([.5,.79,.62,.12],s.level,s.dealer,s.round,s.streak,s.wall,s.moves)
   const play=g.phase==='play'&&g.turn===0
   assert.equal(info.wall,'餘 '+(g.wall.length-16)+' 張')
   assert.deepEqual(info.hand.slice().sort(),g.h[0].slice().sort())
   assert.deepEqual(info.enabled,info.hand.map((_,i)=>play?'hand'+i:''))
   assert.deepEqual(info.river,g.r)
   assert.deepEqual(info.recent,g.recent==null?[]:g.r[g.recent].slice(-1))
   if(info.end)rounds++
   if(process.env.MAHJONG_FRAMES&&(process.env.MAHJONG_EVERY_STEP||steps%6===1||info.end)){
    await page.screenshot({path:process.env.MAHJONG_FRAMES+'/'+engine+'-'+steps+'.png',scale:'css'})
   }
  }
  assert.deepEqual(errors,[])
  console.log(JSON.stringify({engine,rounds,steps,added,detached,replaced}))
  if(!process.argv.includes('--baseline')){
   assert.equal(detached,0)
   assert.equal(replaced,0)
  }
 }finally{await browser.close()}
}
;(async()=>{for(const engine of ['webkit','chromium'])await check(engine)})().catch(e=>{console.error(e);process.exitCode=1})
