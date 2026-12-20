'use strict'
// 使用同一副手牌測試鍵盤連續選牌。每一步讀取佈局，計入同步排版，不含實際螢幕呈現時間。
const {pathToFileURL}=require('node:url')
const assert=require('node:assert/strict')
const pw=require('playwright-core')
const files=process.argv.slice(2)
if(!files.length)files.push('build/mahjong/全民打麻將.html')

async function measure(browser,file){
 const page=await browser.newPage({viewport:{width:1280,height:720}})
 try{
  // WebKit 的離線模擬也會擋掉 file: 導覽。只攔截網路請求。
  await page.route(/^https?:/,route=>route.abort())
  await page.addInitScript(()=>{
   let seed=115
   Math.random=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/4294967296)
  })
  await page.goto(pathToFileURL(file).href)
  await page.locator('[data-do=start]').click()
  await page.waitForSelector('[data-do=hand0]')
  return await page.evaluate(async()=>{
   const hand=()=>[...document.querySelectorAll('.hand [data-do]')].map(e=>e.title)
   const cards=hand()
   const step=()=>{
    document.dispatchEvent(new KeyboardEvent('keydown',{key:'ArrowRight',cancelable:true}))
    return document.querySelector('.pick').getBoundingClientRect().left
   }
   const steps=cards.length*6
   for(let i=0;i<cards.length;i++)step()
   const times=[]
   for(let trial=0;trial<7;trial++){
    await new Promise(requestAnimationFrame)
    const start=performance.now()
    for(let i=0;i<steps;i++)step()
    times.push((performance.now()-start)/steps)
   }
   const observer=new MutationObserver(()=>{})
   observer.observe(document.querySelector('#mj'),{childList:true,subtree:true})
   let created=0
   for(let i=0;i<cards.length;i++){
    step()
    if(document.querySelector('.pick').title!==cards[i])throw Error('選牌結果錯誤')
    for(const row of observer.takeRecords())for(const added of row.addedNodes){
     if(added.nodeType===1)created+=1+added.querySelectorAll('*').length
    }
   }
   observer.disconnect()
   return {cards,steps,trials:times.length,median_ms:times.sort((a,b)=>a-b)[3],added_elements:created/cards.length}
  })
 }finally{await page.close()}
}
;(async()=>{
 let expected
 for(const engine of ['chromium','webkit']){
  const browser=await pw[engine].launch(engine==='webkit'?{executablePath:process.env.GAMES_WEBKIT_BIN}:{})
  try{
   for(const file of files){
    const {cards,...result}=await measure(browser,file)
    assert.equal(cards.length,17)
    expected??=cards
    assert.deepEqual(cards,expected)
    console.log(JSON.stringify({engine,file,...result}))
   }
  }finally{await browser.close()}
 }
})()
