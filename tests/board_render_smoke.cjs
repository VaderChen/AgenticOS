'use strict';
// 用實際打包的棋盤核對落子、移動游標、取消計算與局部 DOM 更新。
const {chromium,webkit}=require('playwright-core');
const assert=require('node:assert/strict');
const {execFileSync}=require('node:child_process');
const apps=JSON.parse(execFileSync(process.argv[2]||'target/debug/agenticos',['--bundled-apps-json'],{maxBuffer:32*1024*1024}));
(async()=>{
 for(const engine of [chromium,webkit]){
  const browser=await engine.launch(engine===webkit?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
  try{
   for(const kind of ['go','gomoku']){
    const view=JSON.parse(apps.find(a=>a.id==='games.'+kind).package).view;
    const page=await browser.newPage({locale:'zh-TW',viewport:{width:900,height:780}});
    const errors=[];page.on('pageerror',e=>errors.push(e.message));
    await page.route('**/*',route=>route.fulfill(route.request().url().endsWith('/app.js')?
     {body:view.script,contentType:'text/javascript; charset=utf-8'}:{body:view.html,contentType:'text/html; charset=utf-8'}));
    await page.goto('https://board.test/');
    await page.addStyleTag({path:__dirname+'/../linux/webview/controls.css'});
    await page.selectOption('#level','local');
    const size=kind==='go'?19:15;
    await page.selectOption('#board-size',String(size));
    const stones=page.locator('#board .point');
    assert.equal(await stones.count(),size*size);
    if(kind==='go') {
     for(const [n,count] of [[9,5],[13,5],[19,9]]) {
      await page.selectOption('#board-size',String(n));
      assert.equal(await page.locator('#board .star').count(),count);
     }
    }
    // 空盤僅保留可操作的按鈕。星位及棋子在需要時才繪製。
    assert.equal(await page.locator('#board .point > *').count(),0);
    const turn=()=>page.getAttribute('#status','data-turn');
    const summary=()=>page.textContent('#move-summary');
    const geometry=()=>page.locator('#board').boundingBox();
    const before=await geometry();
    assert.equal(await turn(),'1');
    assert.equal(await summary(),'開局');
    if(kind==='go') {
     for(const index of [1,0,size])await stones.nth(index).click();
     assert.equal(await summary(),'#3 · A18');
     assert.equal(await page.textContent('#capture-summary'),'提子 · 黑棋 1 / 白棋 0');
     await page.click('#undo');
     assert.equal(await page.textContent('#capture-summary'),'提子 · 黑棋 0 / 白棋 0');
     await page.click('#pass');
     assert.equal(await summary(),'#3 · 停一手');
     await page.click('#reset');
    }
    const center=(size*size-1)/2;
    await page.evaluate(()=>{
     window.changed=new Set();
     new MutationObserver(records=>records.forEach(r=>window.changed.add(r.target.dataset.position)))
       .observe(document.querySelector('#board'),{attributes:true,subtree:true,attributeFilter:['data-side','data-last','aria-label','aria-disabled']});
    });
    await stones.nth(center).click();
    assert.equal(await page.evaluate(()=>window.changed.size),1);
    assert.equal(await turn(),'2');
    assert.deepEqual(await geometry(),before);
    await stones.nth(center+1).click();
    assert.equal(await turn(),'1');
    assert.deepEqual(await geometry(),before);
    assert.equal(await page.evaluate(()=>window.changed.size),2);
    await stones.nth(center).hover();
    const hovered=await stones.nth(center).screenshot();
    await page.mouse.move(5,5);
    assert(hovered.equals(await stones.nth(center).screenshot()),'已落子格不能出現游標方形底色');
    if(process.argv[3] && kind==='go')await page.screenshot({path:process.argv[3]+'/'+engine.name()+'-go.png'});
    await page.click('#reset');
    await page.selectOption('#level','normal');
    await page.evaluate(()=>{
     window.changed.clear();
     // 模擬低速 CPU，確定可在下一批評分前悔棋。
     window.waitingFrames=[];
     const next=rankMoves;
     const sample=()=>{
       const board=document.querySelector('#board');
       if(board.getAttribute('aria-busy')==='true')
        window.waitingFrames.push([board.getBoundingClientRect().y,document.querySelector('#status').dataset.turn,
         document.querySelector('.game-status').getAnimations({subtree:true}).length]);
     };
     rankMoves=function*(...args){
      sample();
      for(const moves=next(...args);;){
       const state=moves.next();
       if(state.done)return state.value;
       const start=performance.now();
       while(performance.now()-start<5){}
       if(!window.interrupted)setTimeout(()=>{window.interrupted=true;document.querySelector('#undo').click()},0);
       yield;
      }
     };
    });
    await stones.nth(center).click();
    await page.waitForFunction(()=>window.interrupted);
    await page.waitForFunction(()=>document.querySelector('#board').getAttribute('aria-busy')==='false');
    assert.equal(await page.locator('#board [data-side="0"]').count(),size*size);
    assert.equal(await page.evaluate(()=>document.querySelector('#board').getAttribute('aria-disabled')),'false');
    assert.deepEqual(await page.evaluate(()=>[...window.changed].filter(Boolean)),[String(center)]);
    assert.deepEqual(await page.evaluate(()=>window.waitingFrames),[[before.y,"2",0]]);
    assert.equal(await summary(),'開局');
    assert.deepEqual(errors,[]);
    console.log(engine.name(),kind,'單步更新、游標背景與中斷思考通過');
    await page.close();
   }
  }finally{await browser.close()}
 }
})().catch(e=>{console.error(e);process.exitCode=1});
