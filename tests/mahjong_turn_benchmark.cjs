// 用真實觸控和遊戲計時器，比較相同牌山的兩次出牌，包含有吃牌和無人吃碰的回合。
'use strict'
const {pathToFileURL}=require('node:url')
const assert=require('node:assert/strict')
const pw=require('playwright-core')
const key='agenticos.mahjong.table.v9'
const inputs=process.argv.slice(2)
if(!inputs.length)inputs.push('build/mahjong/全民打麻將.html')
async function run(browser,file){
 const page=await browser.newPage({isMobile:true,hasTouch:true,viewport:{width:852,height:393},deviceScaleFactor:3})
 try{
  await page.route(/^https?:/,r=>r.abort())
  await page.addInitScript(()=>{
   let seed=115
   Math.random=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/4294967296)
  })
  await page.goto(pathToFileURL(file).href)
  await page.locator('[data-do=start]').tap()
  const first=page.locator('[data-do=hand0]')
  await first.waitFor({timeout:4000})
  const targets=await page.evaluate(()=>{
   const tiles=[...document.querySelectorAll('.hand>.tile')]
   const foot=tiles.filter(el=>{
    const r=el.getBoundingClientRect()
    return document.elementFromPoint(r.x+r.width/2,r.bottom+2)?.closest('[data-do]')===el
   }).length
   return {foot,total:tiles.length}
  })
  const turns=[]
  for(let i=0;i<2;i++){
   const {x,y,width,height}=await first.boundingBox()
   const tap=()=>page.touchscreen.tap(x+width/2,y+height/2)
   await tap()
   assert.equal(await page.locator('.pick').count(),1)
   await page.evaluate(()=>{
    window.ready=new Promise(resolve=>{
     document.addEventListener('pointerdown',()=>{
      const start=performance.now()
      const count=()=>document.querySelectorAll('.river .tile').length
      const before=count()
      let placed=null
      requestAnimationFrame(function poll(){
       if(placed===null&&count()>before)placed=Math.round(performance.now()-start)
       if(placed!==null&&document.querySelector('.hand [data-do], [data-do=pass]'))resolve({placed,elapsed:Math.round(performance.now()-start)})
       else if(performance.now()-start>8000)resolve(null)
       else requestAnimationFrame(poll)
      })
     },{once:true,capture:true})
    })
   })
   await tap()
   const {placed,elapsed}=await page.evaluate(()=>window.ready)
   assert.ok(elapsed>0)
   const {moves,speed}=await page.evaluate(k=>JSON.parse(sessionStorage.getItem(k)),key)
   assert.equal(speed,700)
   assert.equal(await page.evaluate(()=>visualViewport.scale),1)
   turns.push({placed,elapsed,moves})
  }
  return {targets,turns}
 }finally{await page.close()}
}
;(async()=>{
 let expected
 for(const engine of ['webkit','chromium']){
  const browser=await pw[engine].launch(engine==='webkit'?{executablePath:process.env.GAMES_WEBKIT_BIN}:{})
  try{
   for(const file of inputs){
    const result=await run(browser,file)
    const moves=result.turns.map(t=>t.moves)
    expected??=moves
    assert.deepEqual(moves,expected)
    console.log(JSON.stringify({engine,file,...result}))
   }
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1})
