'use strict'
// 先在原始套件跑一般操作，另開測試頁載入固定牌局，確認吃牌、結算及擁擠版面。
const pw=require('playwright-core')
const assert=require('node:assert/strict')
const fs=require('node:fs')
const packed=JSON.parse(fs.readFileSync('apps/mahjong.aosapp')).view
function scenarios(){
 window.calls=()=>{
  start(false)
  const prev=picks[1],rows=[]
  for(const [i,phrases] of tileCalls.entries()){
   picks[1]=i
   for(const [key,line] of Object.entries(phrases)){
    b.last=tileNames.indexOf(key)
    finishStep(2,face(b.last))
    const bubble=document.querySelector('.north .bubble')
    if(b.last<0||bubble.hidden||bubble.textContent!==line||log.at(-1)!==cast[i][0]+' 打出 '+key)
     throw Error(cast[i][0]+' 喊牌與紀錄不符 '+key)
    const rect=bubble.getBoundingClientRect(),bounds=root.getBoundingClientRect()
    if(rect.top<bounds.top||rect.right>bounds.right)throw Error(line+' 喊牌越界 '+rect.top+' / '+bounds.top)
    rows.push(line)
   }
  }
  picks[1]=prev
  stopMove()
  return rows.length
 }
 window.scenario=mode=>{
  start(false)
  talk=null;log=[];b.f=[[],[],[],[]]
  b.turn=0
  b.moves=18
  b.result=null
  b.recent=3
  b.phase='play'
  b.m=[[],[],[],[]];b.h[0]=[0,1,2,3,4,5,11,12,13,19,20,21,30,30,30,31,31]
  b.drawn=31
  b.options=[['胡']]
  if(mode==='discardWin'){
   b.turn=3;b.last=b.h[0].pop();b.r[3]=[b.last];b.responses()
  }
  if(mode==='chi'){
   b.h[0]=[1,2,3,3,4,5,10,12,14,15,17,22,23,28,31,32]
   b.h[1]=b.h[2]=[0,1,4,5,6,7,8,9,11,15,19,21,22,27,28,33]
   b.turn=3;b.last=3;b.r[3]=[3];b.responses()
  }
  if(mode==='full'){
   b.h[0]=[0,1,2,2,2,3,4,9,10,11,12,13,14,27,27,27]
   b.turn=3;b.last=2;b.r[3]=[2];b.responses()
  }
  if(mode==='crowd'){
   b.r=range(4).map(()=>range(23));b.f=[[34,35],[36,37],[38,39],[40,41]]
   b.m[0]=range(5).map(t=>({g:[t,t,t,t],hidden:false,from:2,claimed:t}))
   b.h[0]=[26,26]
   talk=[1,'碰！我就等這張。']
  }
  if(mode==='rank')b.dealer=3
  if(mode==='win'){
   b.m[1]=[{g:[9,10,11],hidden:false,from:0,claimed:9},{g:[21,21,21],hidden:false,from:3,claimed:21}]
   b.h[1]=b.h[1].slice(6)
  }
  if(mode==='ready'){
   b.h[0].pop();b.h[0].push(28);b.drawn=28;b.options=[]
   b.r[3]=[28,19,28]
  }
  if(mode==='opponent'){
   b.turn=2;b.phase='draw';b.options=[]
  }
  updateTips();render()
 }
}
;(async()=>{for(const engine of ['chromium','webkit']){
 const browser=await pw[engine].launch(engine==='webkit'?{executablePath:process.env.GAMES_WEBKIT_BIN}:{})
 try{
 const p=await browser.newPage({viewport:{width:1920,height:1080}})
 p.setDefaultTimeout(5000)
 p.on('pageerror',e=>{console.error(e);process.exitCode=1})
 const script=packed.script.replace(/\}\)\(\)$/,()=>';('+scenarios.toString()+')()\n})()')
 await p.route('**/*',r=>r.fulfill(r.request().url().endsWith('app.js')?{body:r.request().url().includes('fixtures.test')?script:packed.script,contentType:'application/javascript'}:{body:packed.html,contentType:'text/html; charset=utf-8',headers:{'Content-Security-Policy':"default-src 'none';script-src 'self';style-src 'unsafe-inline';img-src data:"}}))
 const click=id=>p.locator('[data-do="'+id+'"]').click()
 const tiles=selector=>p.locator(selector).evaluateAll(groups=>groups.map(group=>
  [...group.querySelectorAll('.tile')].map(t=>(t.classList.contains('taken')?'*':'')+t.title)))
 const noSelection=async()=>{
  assert.equal(await p.evaluate(()=>window.getSelection().toString()),'')
 }
 const shot=async name=>{
  if(process.env.MAHJONG_SCREENSHOTS)await p.screenshot({path:process.env.MAHJONG_SCREENSHOTS+'/'+engine+name+'.png'})
 }
 await p.addInitScript(()=>{
  let seed=115
  Math.random=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/4294967296)
 })
 await p.goto('https://mahjong.test/')
 await p.waitForSelector('[data-do=start]')
 await p.locator('h1').dblclick()
 await noSelection()
 const box=await p.locator('h1').boundingBox()
 await p.mouse.move(box.x+30,box.y+40);await p.mouse.down()
 await p.mouse.move(box.x+box.width-30,box.y+40,{steps:8});await p.mouse.up()
 await noSelection()
 for(const key of ['Control+a','Meta+a']){await p.keyboard.press(key);await noSelection()}
 await click('pick3');assert(await p.isDisabled('[data-do=start]'));await click('pick5');await click('level2')
 assert.deepEqual(await p.locator('.choose button').allTextContents(),['入門','標準','高手','大師','巔峰'])
 await click('level3')
 assert.equal(await p.innerText('.choose .chosen'),'大師')
 for(const [width,height] of [[1024,600],[1280,720],[1920,1080]]){
  await p.setViewportSize({width,height})
  await p.waitForFunction(w=>Math.abs(document.querySelector(".card .art").getBoundingClientRect().width-276*w/1920)<.1,width)
  const sizes=await p.locator('.card .art').evaluateAll(els=>els.map(e=>{const r=e.getBoundingClientRect();return [r.width,r.height]}))
  assert.equal(sizes.length,8)
  assert(sizes.every(([w,h])=>Math.abs(w*4/3-h)<.05))
  assert(await p.locator('.choose button').evaluateAll(items=>items.every(e=>e.scrollWidth<=e.clientWidth&&e.offsetTop===items[0].offsetTop)))
  console.log(engine,width,sizes[0])
 }
 await shot('lobby')
 const atlas=p.getByRole('dialog',{name:'全牌圖鑑'})
 const sheet=atlas.locator('.atlasSheet')
 const zoom=atlas.locator('.atlasDetail')
 await p.locator('[data-do=atlas]').focus()
 await p.keyboard.press('Enter')
 await atlas.waitFor()
 assert(await atlas.locator('button').evaluate(el=>el===document.activeElement))
 assert.equal(await atlas.getByRole('radio').count(),42)
 await sheet.getByRole('radio',{name:'二索'}).click()
 assert.equal(await zoom.locator('strong').textContent(),'二索')
 await sheet.getByRole('radio',{name:'二索'}).focus()
 await p.keyboard.press('ArrowRight')
 assert.equal(await zoom.locator('strong').textContent(),'三索')
 for(const [width,height] of [[1024,600],[390,844],[844,390],[1024,820],[1280,720]]){
  await p.setViewportSize({width,height})
  await sheet.getByRole('radio',{name:'八索'}).click()
  assert.equal(await zoom.locator('.tile').getAttribute('title'),'八索')
  assert(await atlas.evaluate(el=>el.scrollWidth<=el.clientWidth&&el.scrollHeight<=el.clientHeight),'圖鑑溢出 '+width)
  await shot('atlas'+width+'x'+height)
 }
 await sheet.getByRole('radio',{name:'竹'}).click()
 assert.match(await zoom.innerText(),/北家正花/)
 await noSelection()
 await p.keyboard.press('Escape')
 await atlas.waitFor({state:'detached'})
 assert(await p.locator('[data-do=atlas]').evaluate(el=>el===document.activeElement))
 await p.setViewportSize({width:1920,height:1080})
 const rotate=p.getByRole('button',{name:'順時針旋轉 90°'})
 const checkAngle=async (turns,page=p)=>{
  await page.waitForFunction(n=>{
   const root=document.querySelector('#mj'),r=root.getBoundingClientRect()
   const m=new DOMMatrix(getComputedStyle(root).transform)
   const s=Math.min(innerWidth/(n%2?1080:1920),innerHeight/(n%2?1920:1080))
   return Math.abs(m.a-s*Math.cos(n*Math.PI/2))<.001&&Math.abs(m.b-s*Math.sin(n*Math.PI/2))<.001&&
    Math.abs(r.left*2+r.width-innerWidth)<1&&Math.abs(r.top*2+r.height-innerHeight)<1&&r.left>=-.5&&r.top>=-.5
  },turns)
 }
 // 手機單檔使用觸控操作。比較實際顯示的外框，避免擴大點擊範圍時連帶遮住標題。
 const phone=await browser.newPage({viewport:{width:402,height:235},isMobile:true,hasTouch:true,deviceScaleFactor:3})
 phone.setDefaultTimeout(5000)
 await phone.route(/^https?:/,route=>route.abort())
 await phone.goto(require('node:url').pathToFileURL('build/mahjong/全民打麻將.html').href)
 const turnButton=phone.getByRole('button',{name:'順時針旋轉 90°'})
 for(const [width,height] of [[402,235],[320,188],[390,844],[844,390]]){
  await phone.setViewportSize({width,height})
  for(let n=0;n<4;n++){
   await checkAngle(n,phone)
   assert.deepEqual(await phone.evaluate(()=>[innerWidth,innerHeight]),[width,height])
   const b=await turnButton.boundingBox(),t=await phone.locator('.eyebrow').boundingBox()
   const gap=[t.y-b.y-b.height,b.x-t.x-t.width,b.y-t.y-t.height,t.x-b.x-b.width][n]
   assert(gap>1,`旋轉鍵與標題間距不足 ${width}×${height} ${n*90}° ${gap}`)
   if(width===402&&n===0){
    if(process.env.MAHJONG_SCREENSHOTS)await phone.screenshot({path:process.env.MAHJONG_SCREENSHOTS+'/'+engine+'-phone.png'})
    assert(b.y+b.height<36)
    await phone.touchscreen.tap(8,36)
   }else await turnButton.tap()
  }
  await checkAngle(0,phone)
 }
 await phone.close()
 await rotate.focus();await p.keyboard.press('Enter');await checkAngle(1)
 await p.setViewportSize({width:390,height:844});await checkAngle(1)
 await shot('portrait')
 await click('pick5');assert(await p.isDisabled('[data-do=start]'));await click('pick5')
 await click('atlas');await atlas.waitFor()
 for(const [width,height] of [[390,844],[844,390],[768,1024]]){
  await p.setViewportSize({width,height});await checkAngle(1)
  await shot('rotatedAtlas'+width)
  const rect=await atlas.boundingBox()
  assert(rect.x>=-1&&rect.y>=-1&&rect.x+rect.width<=width+1&&rect.y+rect.height<=height+1,JSON.stringify(rect))
  await sheet.getByRole('radio',{name:'八索'}).click()
  assert.equal(await zoom.locator('strong').textContent(),'八索')
 }
 await atlas.locator('button').click()
 await click('rules');await click('close');await click('start')
 await p.waitForSelector('[data-do=hand0]');await checkAngle(1);await shot('rotatedGame')
 await click('hand0');await p.waitForSelector('.pick')
 await click('leave');await click('exit');await checkAngle(1)
 for(const n of [2,3,0]){await rotate.click();await checkAngle(n)}
 assert.equal(await p.innerText('.choose .chosen'),'大師')
 await p.setViewportSize({width:1920,height:1080});await checkAngle(0)
 await click('rules');await shot('rules');await click('close');await click('start')
 await p.waitForSelector('[data-do=hand0]');await shot('game')
 assert.match(await p.innerText('.keys'),/大師/)
 await p.keyboard.press('ArrowRight');await p.waitForSelector('.pick');await p.keyboard.press('Enter')
 await click('speed');await p.waitForSelector('[data-do=hand0], [data-do=pass]');await shot('play')
 await click('records');await click('close');await click('leave');await click('exit')
 await p.setViewportSize({width:2200,height:1480})
 await click('atlas')
 for(const size of [140,76,29]){
  await atlas.evaluate((el,s)=>el.style.setProperty('--unit',s+'px'),size)
  assert(await sheet.evaluate(el=>{
   const box=el.getBoundingClientRect(),table=el.parentElement.getBoundingClientRect()
   return box.top>=0&&box.left>=0&&box.right<=Math.min(innerWidth,table.right)&&box.bottom<=Math.min(innerHeight,table.bottom)
  }),'全牌預覽應完整顯示五排牌面')
  const faces=await sheet.locator('.tile').evaluateAll(tiles=>Promise.all(tiles.map(async tile=>{
   const printed=tile.querySelector('.print,.motif')
   if(!printed)return {name:tile.title}
   const url=getComputedStyle(printed).backgroundImage.slice(5,-2)
   const img=new Image()
   img.src=url
   await img.decode()
   if(!url.startsWith('data:image/svg+xml'))return {name:tile.title,art:getComputedStyle(printed).backgroundPosition}
   const doc=new DOMParser().parseFromString(atob(url.split(',')[1]),'image/svg+xml')
   if(doc.querySelector('parsererror'))throw Error(tile.title)
   const marks=Array.from(doc.querySelectorAll('.stick,.pip'),e=>{
    const [x,y,angle]=e.getAttribute('transform').match(/-?[0-9.]+/g).map(Number)
    return [x,y,angle,e.getAttribute('fill')]
   })
   return {name:tile.title,marks}
  })))
  assert.deepEqual(faces.map(f=>f.name),[...[...'筒索萬'].flatMap(s=>[...'一二三四五六七八九'].map(n=>n+s)),...'東南西北','紅中','青發','白板',...'春夏秋冬梅蘭菊竹'])
  assert.deepEqual(await sheet.locator('.tile em').allTextContents(),[...'東南西北中發'])
  assert.equal(new Set(faces.map(f=>f.art).filter(Boolean)).size,9)
  const marks=name=>faces.find(f=>f.name===name).marks
  for(const [index,n] of [...'一二三四五六七八九'].entries()){
   assert.equal(marks(n+'筒').length,index+1)
   if(index)assert.equal(marks(n+'索').length,index+1)
  }
  const grid=name=>marks(name).map(([x,y])=>[x,y])
  for(const name of ['二筒','二索']){
   const [a,b]=grid(name)
   assert(a[0]===50&&b[0]===50&&a[1]<b[1])
  }
  const [top,left,right]=grid('三索')
  assert(top[0]===50&&top[1]<left[1]&&left[1]===right[1]&&left[0]<50&&left[0]+right[0]===100)
  for(const f of faces)for(const [x,y] of f.marks||[])assert(x>=14&&x<=86&&y>=16&&y<=120)
  assert(Math.abs(grid('五索')[0][1]-38.5)<1)
  assert.equal(new Set(grid('六索').map(m=>m[1])).size,2)
  assert.deepEqual(marks('八索').map(m=>m[2]),[0,0,45,-45,0,0,-45,45])
  for(const [name,indices] of Object.entries({'五索':[2],'七索':[0],'九索':[1,4,7],'六筒':[2,3,4,5],'七筒':[3,4,5,6],'九筒':[3,4,5]}))
   assert.deepEqual(marks(name).flatMap((m,i)=>m[3]==='#b41e2b'?[i]:[]),indices)
  if(process.env.MAHJONG_SCREENSHOTS)await sheet.screenshot({path:process.env.MAHJONG_SCREENSHOTS+'/'+engine+'-sheet-'+size+'.png'})
 }
 await atlas.locator('button').click()
 await p.goto('https://fixtures.test/')
 await p.setViewportSize({width:1920,height:1080})
 assert.equal(await p.evaluate(()=>window.calls()),64)
 await p.evaluate(()=>window.scenario('opponent'))
 assert.equal(await p.locator('[data-do=atlas]').count(),0)
 await click('records')
 const before=await p.locator('.center').innerText()
 await p.waitForTimeout(800)
 assert.equal(await p.locator('.center').innerText(),before,'查閱牌局紀錄時應暫停對手')
 await click('close')
 await p.waitForFunction(prev=>document.querySelector('.center').innerText!==prev,before)
 await p.evaluate(()=>window.scenario('full'))
 await click('tip')
 assert.equal(await p.locator('.actions button').count(),7)
 assert.equal(await p.innerText('.recommended'),'胡')
 assert(await p.evaluate(()=>{
  const rect=s=>document.querySelector(s).getBoundingClientRect()
  return rect('.actions small').left>rect('.handTools').right&&
   rect('[data-do=pass]').right<=1920&&rect('.lesson').bottom<rect('.actions').top
 }),'右側回應區應容納胡、槓、碰、三組吃與過')
 await shot('full')
 await click('tip');await click('tip');await click('tip')
 for(const mode of ['ready','chi','crowd','rank','discardWin','win']){
  await p.evaluate(m=>window.scenario(m),mode)
  if(mode==='discardWin'){
   await click('act0')
   assert.match(await p.innerText('.verdict h2'),/你 胡牌.*放槍/)
   await shot('discardWin')
   await click('next')
   continue
  }
  if(mode==='ready'){
   const same=await p.locator('.hand').elementHandle()
   await click('hand16');assert.match(await p.innerText('.hints'),/紅中/)
   assert.equal(await p.locator('.river .match').count(),1)
   assert.equal(await p.locator('.recent.match').count(),0)
   await click('rules')
   await p.waitForSelector('.overlay')
   await p.keyboard.press('Escape')
   assert.equal(await p.locator('.pick').getAttribute('title'),'南')
   await p.keyboard.press('ArrowRight')
   assert.equal(await p.locator('.pick').getAttribute('data-do'),'hand0')
   assert.equal(await p.locator('.river .match').count(),0)
   await p.keyboard.press('ArrowLeft')
   await click('deselect')
   assert.equal(await p.locator('.pick,.match').count(),0)
   assert(await same.evaluate(el=>el.isConnected),'移動游標或關閉圖鑑不得重建牌桌')
   await click('hand16')
   await click('tip')
   assert.equal(await p.locator('.pick').getAttribute('title'),'南')
   assert.equal(await p.locator('.coached').getAttribute('title'),'南')
   assert.match(await p.innerText('.lesson'),/聽 紅中/)
   const explain=p.locator('[data-do=explain]')
   await explain.focus()
   await p.keyboard.press('Enter')
   const analysis=p.getByRole('dialog',{name:'大師詳解'})
   await analysis.waitFor()
   assert.equal(await analysis.locator('li').count(),1)
   assert.match(await analysis.locator('li').innerText(),/紅中 × 3/)
   await p.keyboard.press('Escape')
   await analysis.waitFor({state:'detached'})
   assert(await explain.evaluate(el=>el===document.activeElement))
   assert.equal(await p.locator('.pick').getAttribute('title'),'南')
   await click('tip')
   assert.equal(await p.innerText('[data-do=tip]'),'代打')
   await click('tip')
   assert.equal(await p.innerText('.hints'),'')
   await click('tip')
  }
  await shot(mode)
  if(mode==='rank'){await click('act0');await click('rank');await shot('rank');await click('next')}
  if(mode==='crowd'){
   assert(await p.evaluate(()=>{
    const rect=s=>[...document.querySelectorAll(s)].map(e=>e.getBoundingClientRect())
    const zones=rect('.center,.actions,.hints,.person,.hand')
    return rect('.river .tile').every(t=>zones.every(z=>z.x>=t.right||z.right<=t.x||z.y>=t.bottom||z.bottom<=t.y))
   }),'牌河超出範圍')
  }
  if(mode==='chi'){
   await click('tip')
   assert.equal(await p.locator('.actions .recommended').count(),1)
   assert.match(await p.innerText('.lesson'),/建議(吃|碰|過)/)
   await click('tip');await click('tip');await click('tip')
   const options=[['二萬','*四萬','三萬'],['三萬','*四萬','五萬'],['五萬','*四萬','六萬']]
   assert.deepEqual(await tiles('.combo'),options)
   for(const [index,expected] of options.entries()){
    if(index)await p.evaluate(()=>window.scenario('chi'))
    await p.locator('.combo').nth(index).click()
    await click('sort')
    assert.deepEqual(await tiles('.myMelds .meld'),[expected])
    await noSelection()
    await shot('meld'+index)
   }
  }
 }
 const exposed=[['二筒','*一筒','三筒'],['四索','四索','四索']]
 assert.deepEqual(await tiles('.meld'),exposed)
 await click('act0');await p.waitForSelector('.showHand.won');await shot('result');assert.deepEqual(await tiles('.showHand .meld'),exposed);await click('next')
 await click('records');await shot('history');await click('close');await click('leave');await click('exit')
 await p.setViewportSize({width:1024,height:600})
 await click('level0');await click('start');await p.waitForSelector('[data-do=hand0]')
 console.log(engine,'通過')
 }finally{await browser.close()}
}})()
