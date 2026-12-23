'use strict'
// 直接開啟單檔，避免 HTTP 網站的儲存權限掩蓋外部檢視器的限制。
const assert=require('node:assert/strict')
const {pathToFileURL}=require('node:url')
const pw=require('playwright-core')
const url=pathToFileURL(process.argv[2]||'build/mahjong/全民打麻將.html').href
const key='agenticos.mahjong.table.v9'
// 外部檢視器能在頁面可見前擷取預覽。只提供尺寸，不送出前景通知。
async function checkPreview(browser,game){
 const page=await browser.newPage({isMobile:true,hasTouch:true,viewport:{width:796,height:510}})
 await page.addInitScript(([key,game])=>{
  Object.defineProperty(document,'hidden',{configurable:true,value:true})
  if(game)sessionStorage.setItem(key,JSON.stringify(game))
 },[key,game])
 try{
  await page.goto(url)
  const check=async()=>assert(await page.evaluate(()=>{
   const r=document.querySelector('#mj').getBoundingClientRect()
   return document.hidden&&Math.abs(r.left*2+r.width-innerWidth)<1&&Math.abs(r.top*2+r.height-innerHeight)<1&&
    r.left>=-.5&&r.top>=-.5&&(Math.abs(r.width-innerWidth)<1||Math.abs(r.height-innerHeight)<1)
  }),'背景預覽應完整顯示，且至少一邊貼齊可用範圍')
  await check()
  if(game){
   assert.equal(await page.locator('.hand > .tile').count(),17)
   assert(await page.evaluate(()=>{
    const text=document.createRange()
    const leave=document.querySelector('[data-do=leave]')
    text.selectNodeContents(leave)
    text.setStart(leave.firstChild,'‹ '.length)
    const note=document.querySelector('.actionNote').getBoundingClientRect()
    return Math.abs(note.top-text.getBoundingClientRect().top)<1
   }),'旋轉 90° 復原後，訊息開頭應與「選角」的首字對齊')
   const before=await page.locator('#mj').getAttribute('style')
   await page.setViewportSize({width:393,height:852})
   await page.evaluate(()=>window.dispatchEvent(new Event('resize')))
   assert.equal(await page.locator('#mj').getAttribute('style'),before,'隱藏時保留原牌桌')
  }else{
   await page.locator('[data-do=start]').evaluate(el=>el.click())
   assert.equal(await page.locator('.hand').count(),0,'隱藏時不可開桌')
  }
  await page.evaluate(()=>{
   delete document.hidden
   document.dispatchEvent(new Event('visibilitychange'))
  })
  await page.waitForFunction(()=>{
   const r=document.querySelector('#mj').getBoundingClientRect()
   return Math.abs(r.width-innerWidth)<1
  },null,{timeout:5000})
 }finally{await page.close()}
}
async function run(engine){
 const browser=await pw[engine].launch(engine==='webkit'?{executablePath:process.env.GAMES_WEBKIT_BIN}:{})
 try{
  const p=await browser.newPage({isMobile:true,hasTouch:true,viewport:{width:393,height:852},deviceScaleFactor:2,offline:engine==='chromium'})
  const errors=[]
  p.on('pageerror',err=>errors.push(err.message))
  p.setDefaultTimeout(5000)
  const control=id=>p.locator('[data-do="'+id+'"]')
  const tap=id=>control(id).tap()
  const saved=()=>p.evaluate(k=>JSON.parse(sessionStorage.getItem(k)),key)
  const hand=()=>p.locator('.hand > .tile').evaluateAll(a=>a.map(t=>t.title))
  const shot=async name=>{
   if(process.env.MAHJONG_SCREENSHOTS)await p.screenshot({path:process.env.MAHJONG_SCREENSHOTS+'/'+engine+'-'+name+'.png',scale:'css'})
  }
  await p.addInitScript(()=>{
   let seed=115
   Math.random=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/4294967296)
   window.AudioContext=class{
    state='running'
    createOscillator(){throw new DOMException('測試音源中斷','InvalidStateError')}
   }
  })
  await p.route(/^https?:/,route=>route.abort())
  await p.goto(url)
  assert.deepEqual(await p.evaluate(()=>[document.documentElement,document.body].map(el=>getComputedStyle(el).backgroundColor)),
   ['rgb(3, 31, 27)','rgb(3, 31, 27)'])
  await checkPreview(browser,null)
  await tap('rotate');await tap('start')
  // 畫面一進牌桌就應該能點手牌，不等待電腦出牌的計時器。
  assert.equal(await control('hand16').count(),1)
  await checkPreview(browser,await saved())
  assert.equal(await control('tip').textContent(),'提示開')
  await tap('tip')
  assert.equal(await control('tip').textContent(),'教學')
  const advice=p.locator('.coached')
  const face=await advice.getAttribute('title')
  // 順時針旋轉後牌腳在左側，底部說明不可攔截點擊。
  assert.equal(await p.locator('.hand > .tile').evaluateAll(tiles=>tiles.filter(el=>{
   const r=el.getBoundingClientRect()
   return document.elementFromPoint(r.x-6,r.y+r.height/2)?.closest('[data-do]')===el
  }).length),17)
  for(const id of ['sort','tip','audio','speed']){
   assert(await control(id).evaluate(el=>{
    const r=el.getBoundingClientRect()
    const extra=['tip','sort'].includes(el.dataset.do)?10:3
    return document.elementFromPoint(r.right+extra,r.y+r.height/2)?.closest('[data-do]')===el
   }),id+' 按鈕邊緣')
  }
  assert.deepEqual(await control('hand16').evaluate(el=>{
   const r=el.getBoundingClientRect(),prev=el.previousElementSibling.getBoundingClientRect()
   const mid=(prev.bottom+r.top)/2
   return [-2,2].map(d=>document.elementFromPoint(r.x+r.width/2,mid+d)?.closest('[data-do]')?.dataset.do)
  }),['hand15','hand16'],'摸牌空隙的兩側分別對應相鄰手牌')
  const lesson=await p.innerText('.lesson')
  assert(lesson.includes('建議打 '+face)&&lesson.includes('最多還有'),lesson)
  const details=p.getByRole('dialog',{name:'大師詳解'})
  const checkDetails=async()=>{
   await tap('explain')
   await details.waitFor()
   assert.equal(await details.locator('h2').innerText(),'建議打 '+face)
   assert(await details.evaluate(el=>{
    const r=el.getBoundingClientRect()
    return el.scrollWidth<=el.clientWidth&&r.top>=-1&&r.left>=-1&&r.bottom<=innerHeight+1&&r.right<=innerWidth+1
   }))
   const outs=await details.locator('li').allTextContents()
   assert.equal(outs.length,Number(lesson.match(/(\d+) 種/)[1]))
   assert.equal(outs.reduce((n,s)=>n+Number(s.split('× ')[1]),0),Number(lesson.match(/最多還有 (\d+)/)[1]))
   assert(await details.locator('button').evaluate(el=>el===document.activeElement))
  }
  await checkDetails()
  await shot('details-rotated')
  await details.locator('button').tap()
  await details.waitFor({state:'detached'})
  assert.equal(await p.locator('.pick').count(),0)
  const wrong=await p.locator('.hand > .tile').evaluateAll((a,f)=>a.find(t=>t.title!==f).dataset.do,face)
  const wrongFace=await control(wrong).getAttribute('title')
  const explain=await control('explain').elementHandle()
  await tap(wrong)
  assert(await explain.evaluate(el=>el.isConnected),'比較選牌時不可重建詳解鍵')
  assert((await p.innerText('.lesson')).includes(wrongFace))
  await checkDetails()
  assert((await details.innerText()).includes('你選的・打'+wrongFace))
  await p.keyboard.press('Escape')
  await details.waitFor({state:'detached'})
  assert.equal(await p.locator('.pick').getAttribute('title'),wrongFace)
  assert.deepEqual((await saved()).moves,[-2])
  await tap('tip')
  assert.equal(await control('tip').textContent(),'代打')
  await tap('tip')
  assert.equal(await control('tip').textContent(),'提示關')
  assert.equal(await p.locator('.coached,.lesson,.ready').count(),0)
  await tap('tip');await tap('tip');await tap('sort')
  assert.equal(await advice.getAttribute('title'),face)
  assert.equal((await saved()).resumes,0)
  assert.equal(await p.locator('.resumeNote').count(),0)
  assert.deepEqual(await p.evaluate(()=>{
   const el=document.scrollingElement
   return [el.scrollWidth-innerWidth,el.scrollHeight-innerHeight]
  }),[0,0])
  const before=await hand()
  // 用真正的畫面座標模擬慢按。即使指標被捕捉，放開事件的 target 也一直是原本的元素。
  const slowPress=async(id,dx,dy,hold=0,stream='both')=>p.evaluate(async({id,dx,dy,hold,stream})=>{
   const el=document.querySelector('[data-do="'+id+'"]')
   const r=el.getBoundingClientRect()
   const start={clientX:r.x+(r.width-dx)/2,clientY:r.y+(r.height-dy)/2}
   const end={clientX:start.clientX+dx,clientY:start.clientY+dy}
   const hit=pt=>document.elementFromPoint(pt.clientX,pt.clientY)?.closest('[data-do]')?.dataset.do
   if(hit(start)!==id||hit(end)!==id)throw Error('起點與終點都應命中 '+id)
   const state=()=>[document.querySelector('.pick')?.dataset.do||'',document.querySelector('[data-do=tip]').textContent,document.querySelector('[data-do=sort]').textContent]
   const pointer=(type,pt)=>el.dispatchEvent(new PointerEvent(type,{bubbles:true,pointerId:4,isPrimary:true,pointerType:'touch',...pt}))
   const touch=(type,pt)=>{
    const list=[{...pt,identifier:7}]
    el.dispatchEvent(Object.assign(new Event(type,{bubbles:true,cancelable:true}),{
     touches:type==='touchstart'?list:[],changedTouches:list}))
   }
   if(stream!=='touch')pointer('pointerdown',start)
   if(stream!=='pointer')touch('touchstart',start)
   if(hold){
    await new Promise(resolve=>setTimeout(resolve,hold))
    if(el.dispatchEvent(new MouseEvent('contextmenu',{bubbles:true,cancelable:true})))throw Error('慢按時未攔截選單')
   }
   const pending=state()
   if(stream==='cancelPointer')pointer('pointercancel',end)
   else if(stream!=='touch')pointer('pointerup',end)
   if(stream!=='pointer')touch('touchend',end)
   return [pending,state()]
  },{id,dx,dy,hold,stream})
  const initial=['','教學','理牌・筒']
  const picked=['hand0',...initial.slice(1)]
  // 慢按從牌頭與操作列之間開始，放開時已在牌內。驗證真正命中的節點，不直接指定目標。
  const pressInward=async(id,ratio)=>p.evaluate(async({id,ratio})=>{
   const el=document.querySelector('[data-do="'+id+'"]'),r=el.getBoundingClientRect()
   const x=r.right+ratio*r.width,y=r.top+r.height/2
   const target=document.elementFromPoint(x,y)
   const send=(type,clientX)=>target.dispatchEvent(new PointerEvent(type,{
    bubbles:true,cancelable:true,isPrimary:true,pointerId:8,pointerType:'touch',clientX,clientY:y}))
   send('pointerdown',x)
   const pressed=el.hasAttribute('data-pressed')
   await new Promise(done=>setTimeout(done,700))
   const held=document.querySelector('.pick')?.dataset.do||''
   send('pointerup',r.right-3)
   return [target.closest('[data-do]')?.dataset.do||'',pressed,held,document.querySelector('.pick')?.dataset.do||'',
    document.querySelectorAll('.river .tile').length]
  },{id,ratio})
  assert.deepEqual(await pressInward('hand0',.125),['hand0',true,'','hand0',0])
  assert.deepEqual(await pressInward('deselect',.22),['deselect',true,'hand0','',0])
  // 靠近牌縫按住，放開時只漂移 4 個 CSS 像素，仍應選起點，不能改選或出牌。
  const edge=await p.evaluate(async()=>{
   const el=document.querySelector('[data-do=hand0]')
   const r=el.getBoundingClientRect()
   const x=r.x+r.width/2,y=r.bottom-1
   const hit=dy=>document.elementFromPoint(x,y+dy)?.closest('[data-do]')?.dataset.do
   const point=(type,dy)=>el.dispatchEvent(new PointerEvent(type,{bubbles:true,isPrimary:true,
    pointerId:6,pointerType:'touch',clientX:x,clientY:y+dy}))
   const hits=[hit(0),hit(4)]
   point('pointerdown',0)
   await new Promise(done=>setTimeout(done,700))
   const pending=!!document.querySelector('.pick')
   if(!el.hasAttribute('data-pressed'))throw Error('按住手牌未顯示回饋')
   point('pointerup',4)
   if(el.hasAttribute('data-pressed'))throw Error('放開後仍有按壓標示')
   return [...hits,pending,document.querySelector('.pick')?.dataset.do,document.querySelectorAll('.river .tile').length]
  })
  assert.deepEqual(edge,['hand0','hand1',false,'hand0',0])
  await tap('deselect')
  // 沿著邊界移動 16 點，實際只越過邊界 2 點，不能因為按得慢而漏選。
  const alongEdge=async(id,neighbor,inside=2)=>p.evaluate(async([id,neighbor,inside])=>{
   const control=k=>document.querySelector('[data-do="'+k+'"]')
   const el=control(id),r=el.getBoundingClientRect(),next=control(neighbor).getBoundingClientRect()
   const x=r.x+r.width/2,y=(r.bottom+next.top)/2
   const point=(type,sign)=>{
    const clientX=x+sign*8,clientY=y+(sign<0?-inside:2)
    const hit=document.elementFromPoint(clientX,clientY)?.closest('[data-do]')?.dataset.do
    el.dispatchEvent(new PointerEvent(type,{bubbles:true,isPrimary:true,pointerType:'touch',pointerId:5,clientX,clientY}))
    return hit
   }
   const start=point('pointerdown',-1)
   await new Promise(done=>setTimeout(done,620))
   const held=el.hasAttribute('data-pressed')&&!document.querySelector('.pick')
   const end=point('pointerup',1)
   return [start,end,held,document.querySelector('.pick')?.dataset.do||'',control('tip').textContent,
    control('sort').textContent,document.querySelectorAll('.river .tile').length]
  },[id,neighbor,inside])
  assert.deepEqual(await alongEdge('hand0','hand1'),['hand0','hand1',true,...picked,0])
  await tap('deselect')
  // 接觸點從內側 6 點滑到外側 2 點。總共移動 8 點，但放開時僅略過邊界。
  assert.deepEqual(await alongEdge('hand0','hand1',6),['hand0','hand1',true,...picked,0])
  await tap('deselect')
  assert.deepEqual(await alongEdge('tip','sort',6),['tip','sort',true,'','代打','理牌・筒',0])
  await tap('tip')
  assert.deepEqual(await alongEdge('hand0','hand1',6),['hand0','hand1',true,'hand0','提示關','理牌・筒',0])
  await tap('deselect');await tap('tip');await tap('tip')
  assert.deepEqual(await slowPress('hand0',22,0,900),[initial,picked])
  assert.deepEqual(await slowPress('sort',0,20,0,'touch'),[picked,['','教學','理牌・索']])
  await tap('sort');await tap('sort')
  assert.deepEqual(await slowPress('tip',0,20,0,'pointer'),[initial,['','代打','理牌・筒']])
  await tap('tip')
  await tap('tip');await tap('tip')
  assert.deepEqual(await slowPress('hand0',18,0,0,'cancelPointer'),[initial,picked])
  await tap('deselect')
  // 明顯跨到另一張牌、系統確實取消觸控時均不可選牌。
  assert.deepEqual(await p.evaluate(()=>{
   const tile=document.querySelector('[data-do=hand0]')
   const r=tile.getBoundingClientRect()
   const start={clientX:r.x+r.width/2,clientY:r.bottom-3}
   const end={clientX:start.clientX+11,clientY:r.bottom+6}
   const pointer=(type,point)=>tile.dispatchEvent(new PointerEvent(type,{
    bubbles:true,isPrimary:true,pointerType:'touch',pointerId:3,...point}))
   const list=[{...start,identifier:0}]
   const send=type=>tile.dispatchEvent(Object.assign(new Event(type,{bubbles:true}),{
    touches:type==='touchstart'?list:[],changedTouches:list}))
   pointer('pointerdown',start);pointer('pointerup',{...end,clientX:start.clientX})
   const crossed=!!document.querySelector('.pick')
   pointer('pointerdown',start);pointer('pointerup',end)
   const diagonal=!!document.querySelector('.pick')
   pointer('pointerdown',start);send('touchstart');pointer('pointercancel',start)
   send('touchcancel');send('touchend');pointer('pointerup',start)
   return [document.elementFromPoint(end.clientX,end.clientY)?.closest('[data-do]')?.dataset.do,
    crossed,diagonal,!!document.querySelector('.pick'),document.querySelectorAll('.river .tile').length]
  }),['hand1',false,false,false,0])
  assert.deepEqual(await hand(),before)
  await p.reload()
  assert.deepEqual(await hand(),before)
  assert.equal(await p.innerText('.lesson'),lesson)
  assert.equal((await saved()).turns,1)
  assert.equal((await saved()).resumes,1)
  const note=await p.innerText('.resumeNote')
  assert.match(note,/已重載續玩 1 次・\d\d:\d\d:\d\d/)
  await tap('records')
  assert.match(await p.innerText('.overlay'),/此桌重載續玩 1 次・最近 \d\d:\d\d:\d\d/)
  await shot('records')
  await tap('close')
  await shot('rotated')
  assert(await advice.evaluate(el=>!el.dispatchEvent(new MouseEvent('dblclick',{bubbles:true,cancelable:true}))))
  const {x,y,width,height}=await advice.boundingBox()
  // 順時針轉向後，牌腳在左邊。點在原本牌面下緣外兩個像素，抬牌後仍須能同點出牌。
  const sameSpot=()=>p.touchscreen.tap(x-2,y+height/2)
  const portraits=await p.locator('.person .portrait').elementHandles()
  const tiles=await p.locator('.hand > .tile').elementHandles()
  // 單指滑走、觸控中斷和雙指都不得留下選牌，更不能誤打。
  assert.deepEqual(await p.evaluate(()=>{
   const el=document.querySelector('[data-do=hand0]')
   const finger={identifier:1,clientX:20,clientY:30}
   function send(type,touches=[],changedTouches=[finger]){
    el.dispatchEvent(Object.assign(new Event(type,{bubbles:true,cancelable:true}),{touches,changedTouches}))
   }
   const state=()=>[document.querySelectorAll('.pick').length,document.querySelectorAll('.river .tile').length]
   const result=[]
   send('touchstart',[finger]);result.push(state())
   send('touchend',[],[{...finger,clientY:60}]);result.push(state())
   send('touchstart',[finger]);send('touchcancel');result.push(state())
   send('touchstart',[finger]);send('touchstart',[finger,{...finger,identifier:2}])
   send('touchend');result.push(state())
   // 事件冒泡到文件時手指仍然按住。第一下尚未選牌，第二下已經出牌。
   window.presses=[]
   document.addEventListener('pointerdown',()=>window.presses.push(state()),{passive:true})
   return result
  }),[[0,0],[0,0],[0,0],[0,0]])
  await sameSpot()
  assert.equal(await p.locator('.pick').count(),1)
  await sameSpot()
  assert.deepEqual(await p.evaluate(()=>window.presses),[[0,0],[0,1]])
  assert((await Promise.all(portraits.map(p=>p.evaluate(el=>el.isConnected)))).every(Boolean),'出牌應保留所有人物頭像')
  assert.equal((await Promise.all(tiles.map(t=>t.evaluate(el=>el.isConnected)))).filter(Boolean).length,16)
  assert.equal((await saved()).moves.filter(i=>i>=0&&i<34).length,1)
  assert.equal(await p.evaluate(()=>visualViewport.scale),1)
  // 部分外部檢視器轉向時會短暫回報零高度，接著同一幀連發多次尺寸通知。
  const board=await p.locator('.board').elementHandle()
  // 在同一個事件迴圈取樣並暫停，避免兩次跨程序呼叫之間混入對手的合法摸牌。
  const moves=await p.evaluate(key=>{
   const before=JSON.parse(sessionStorage.getItem(key)).moves
   window.originalHeight=Object.getOwnPropertyDescriptor(window,'innerHeight')
   Object.defineProperty(window,'innerHeight',{value:0,configurable:true})
   dispatchEvent(new Event('resize'))
   return before
  },key)
  await p.waitForTimeout(820)
  assert.deepEqual((await saved()).moves,moves)
  assert.equal(await p.evaluate(async()=>{
   const root=document.getElementById('mj'),style=root.style.transform
   for(let i=1;i<=40;i++){
    Object.defineProperty(window,'innerHeight',{value:600+i,configurable:true})
    dispatchEvent(new Event('resize'))
   }
   const stable=root.style.transform===style
   if(window.originalHeight)Object.defineProperty(window,'innerHeight',window.originalHeight)
   else delete window.innerHeight
   dispatchEvent(new Event('resize'))
   await new Promise(requestAnimationFrame)
   return stable&&root.style.transform===style
  }),true)
  assert(await board.evaluate(el=>el.isConnected))
  await tap('records')
  assert.match(await p.innerText('.overlay'),/本頁暫停 1 次・最近 .*視窗尺寸歸零/)
  await tap('close')
  // 版面尺寸正常，但檢視器的可視區域暫時消失。
  await p.evaluate(()=>{
   Object.defineProperty(visualViewport,'height',{value:0,configurable:true})
   visualViewport.dispatchEvent(new Event('resize'))
  })
  await p.waitForTimeout(820)
  assert.deepEqual((await saved()).moves,moves)
  await p.evaluate(()=>{
   delete visualViewport.height
   visualViewport.dispatchEvent(new Event('resize'))
  })
  await tap('records')
  assert.match(await p.innerText('.overlay'),/本頁暫停 2 次・最近 .*可視區域歸零/)
  // 暫停繪圖通知，保留真實計時器，確認看不到牌桌時不會連續出牌。
  await p.evaluate(()=>{
   document.querySelector('[data-do=close]').click()
   const request=window.requestAnimationFrame
   const frames=[]
   window.requestAnimationFrame=fn=>frames.push(fn)
   window.thaw=()=>{
    window.requestAnimationFrame=request
    for(const fn of frames)request(fn)
    return frames.length
   }
  })
  await p.waitForTimeout(1350)
  assert.deepEqual((await saved()).moves,moves)
  assert.equal(await p.evaluate(async()=>{
   const count=window.thaw()
   await new Promise(requestAnimationFrame)
   return count
  }),1)
  assert.deepEqual((await saved()).moves,moves)
  await tap('records')
  assert.match(await p.innerText('.overlay'),/本頁暫停 3 次・最近 .*繪圖延遲/)
  await shot('delay')
  await tap('close')
  await p.evaluate(()=>{
   dispatchEvent(new Event('pagehide'))
   document.dispatchEvent(new Event('visibilitychange'))
   dispatchEvent(new Event('resize'))
  })
  await p.waitForTimeout(820)
  assert.deepEqual((await saved()).moves,moves)
  await p.evaluate(()=>window.dispatchEvent(new Event('pageshow')))
  // 此時仍是對手回合。短暫回報非零佔位尺寸時，不可把牌桌縮小或讓對手出牌。
  await p.evaluate(()=>new Promise(requestAnimationFrame))
  await tap('records')
  assert.match(await p.innerText('.overlay'),/本頁暫停 4 次・最近 .*頁面隱藏/)
  await tap('close')
  const stable=await p.locator('#mj').evaluate(e=>e.style.transform)
  for(const region of ['window','visualViewport']){
   await p.evaluate(region=>{
    const target=window[region]
    const prop=region==='window'?'innerWidth':'width'
    const original=Object.getOwnPropertyDescriptor(target,prop)
    Object.defineProperty(target,prop,{value:1,configurable:true})
    target.dispatchEvent(new Event('resize'))
    window.restoreWidth=()=>{
     if(original)Object.defineProperty(target,prop,original)
     else delete target[prop]
     target.dispatchEvent(new Event('resize'))
    }
   },region)
   await p.waitForTimeout(1000)
   assert.deepEqual((await saved()).moves,moves)
   assert.equal(await p.locator('#mj').evaluate(e=>e.style.transform),stable)
   await p.evaluate(async()=>{restoreWidth();await new Promise(requestAnimationFrame)})
   await tap('records')
   assert.match(await p.innerText('.overlay'),region==='window'?/視窗過小/:/可視區域過小/)
   await tap('close')
  }
  const sizes=await p.evaluate(async()=>{
   const root=document.querySelector('#mj'),old=Object.getOwnPropertyDescriptor(window,'innerHeight')
   const sample=async()=>{await new Promise(requestAnimationFrame);return root.style.transform}
   const resize=h=>{
    Object.defineProperty(window,'innerHeight',{value:h,configurable:true})
    dispatchEvent(new Event('resize'))
   }
   resize(320)
   const first=await sample()
   resize(480)
   const second=await sample(),settled=await sample()
   if(old)Object.defineProperty(window,'innerHeight',old)
   else delete window.innerHeight
   dispatchEvent(new Event('resize'))
   await sample()
   return [first,second,settled,await sample()]
  })
  assert.deepEqual(sizes,[stable,stable,stable.replace(/scale\([^)]+\)/,'scale(0.25)'),stable])
  // 外部檢視器遮住網頁卻未隱藏文件時，也要保留原牌桌。
  await p.evaluate(()=>{
   dispatchEvent(new Event('blur'))
   dispatchEvent(new Event('resize'))
   document.dispatchEvent(new Event('visibilitychange'))
  })
  await p.waitForTimeout(1200)
  assert.deepEqual((await saved()).moves,moves)
  assert.equal(await board.evaluate(el=>el.isConnected),true)
  await p.evaluate(()=>dispatchEvent(new Event('focus')))
  await p.waitForFunction(({k,n})=>JSON.parse(sessionStorage.getItem(k)).moves.length>n,{k:key,n:moves.length})
  await tap('records')
  assert.match(await p.innerText('.overlay'),/本頁暫停 7 次・最近 .*檢視器失焦/)
  await shot('pause')
  const progress=await saved()
  assert.equal(progress.resumes,1)
  assert.equal(await p.innerText('.resumeNote'),note)
  await p.evaluate(k=>sessionStorage.removeItem(k),key)
  await p.reload()
  assert.deepEqual((await saved()).moves,progress.moves)
  assert.equal((await saved()).resumes,2)
  assert.match(await p.innerText('.resumeNote'),/已重載續玩 2 次/)
  await tap('leave');await tap('exit')
  await p.reload()
  await control('start').waitFor()
  assert.equal(await saved(),null)
  await p.addInitScript(()=>{
   for(const name of ['localStorage','sessionStorage'])Object.defineProperty(window,name,{get(){throw new Error('停用儲存')}})
  })
  await p.setViewportSize({width:1052,height:592})
  await p.reload()
  await tap('start');await control('hand16').waitFor();await tap('tip')
  await shot('lesson')
  assert(await p.locator('.lesson').evaluate(el=>el.scrollHeight<=el.clientHeight&&el.scrollWidth<=el.clientWidth))
  await tap('explain')
  await details.waitFor()
  await shot('details')
  await details.locator('button').tap()
  await details.waitFor({state:'detached'})
  await tap('records')
  assert((await p.innerText('.overlay')).includes('無法續玩'))
  await tap('close')
  // 部分檢視器只派送一種輸入事件，或不允許取消原生事件。也可能隨後補送 click。
  assert.deepEqual(await p.evaluate(()=>{
   const find=id=>document.querySelector('[data-do="'+id+'"]')
   const finger={identifier:7,clientX:60,clientY:80}
   const send=(el,type)=>{
    const event=type.startsWith('touch')?
     Object.assign(new Event(type,{bubbles:true,cancelable:false}),{
      touches:type==='touchstart'?[finger]:[],changedTouches:[finger]}):
     type==='click'?new MouseEvent(type,{bubbles:true,detail:1}):
     new PointerEvent(type,{bubbles:true,pointerId:12,pointerType:'touch',isPrimary:true,...finger})
    el.dispatchEvent(event)
   }
   const result=[]
   for(const pair of [['touchstart','touchend'],['pointerdown','pointerup'],['pointerdown','touchstart','pointerup','touchend'],['touchstart','touchend']]){
    const el=find('tip')
    for(const type of pair)send(el,type)
    send(find('tip'),'click')
    result.push(find('tip').textContent)
   }
   const tile=find('hand2')
   send(tile,'pointerdown');send(tile,'pointercancel');send(tile,'pointerup')
   result.push(!!document.querySelector('.pick'))
   send(tile,'touchstart');send(tile,'touchend');send(tile,'click')
   result.push(document.querySelector('.pick')?.dataset.do,document.querySelectorAll('.river .tile').length)
   find('deselect').click()
   return result
  }),['代打','提示關','提示開','教學',false,'hand2',0])
  await p.evaluate(()=>{
   window.held=[]
   document.addEventListener('pointerdown',()=>window.held.push([document.querySelector('.pick')?.dataset.do||'',document.querySelectorAll('.river .tile').length]),{passive:true})
  })
  await tap('hand0');await tap('hand1')
  assert.equal(await p.locator('.pick').getAttribute('data-do'),'hand1')
  await p.waitForTimeout(650)
  await tap('hand1')
  assert.deepEqual(await p.evaluate(()=>window.held),[['',0],['hand0',0],['',1]])
  assert.deepEqual(errors,[])
  console.log(engine,'單檔旋轉、教學、慢按、跨牌取消、改選比較、同點連打、音效中斷、背景暫停、重載、清除與禁用存局通過',lesson.split('\n').join(' / '))
 }finally{await browser.close()}
}
;(async()=>{for(const engine of ['webkit','chromium'])await run(engine)})().catch(e=>{console.error(e);process.exitCode=1})
