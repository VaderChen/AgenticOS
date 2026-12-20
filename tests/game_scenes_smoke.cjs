"use strict";
// 使用正式內建套件和桌面控制項樣式，核對離線底圖、棋盤大小、鍵盤焦點與縮放。
const { chromium, webkit } = require("playwright-core");
const { execFileSync } = require("node:child_process");
const assert = require("node:assert/strict");
const apps = JSON.parse(execFileSync(process.argv[2], ["--bundled-apps-json"], { maxBuffer:32*1024*1024 }));
const sizes = {go:[640,700],gomoku:[640,686],minesweeper:[520,576],starlight:[580,672],tide:[560,690]};
const games = apps.filter(a=>a.id.startsWith("games."));
assert.deepEqual(games.map(a=>a.id.slice(6)).sort(),Object.keys(sizes).sort());
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit?{executablePath:process.env.GAMES_WEBKIT_BIN}:{});
    try {
      for(const locale of ["zh-TW","en","ja","ko"]){
        for(const app of games){
          const game=app.id.slice(6), [w,h]=sizes[game];
          const page=await browser.newPage({locale,viewport:{width:w,height:h},reducedMotion:"reduce"});
          const {view}=JSON.parse(app.package),errors=[];
          page.setDefaultTimeout(4000);
          page.on("pageerror",e=>errors.push(e.message));
          await page.route("**/*",r=>{
            const url=new URL(r.request().url());
            if(url.host!=="game.test"||!["/","/app.js"].includes(url.pathname)){
              errors.push("額外網路請求 "+url.host);return r.abort();
            }
            return r.fulfill(url.pathname==="/app.js"?
              {body:view.script,contentType:"text/javascript; charset=utf-8"}:
              {body:view.html,contentType:"text/html; charset=utf-8"});
          });
          await page.goto("https://game.test/");
          await page.addStyleTag({path:__dirname+"/../linux/webview/controls.css"});
          assert.equal(await page.evaluate(async()=>{
            const url=getComputedStyle(document.body).backgroundImage.match(/data:image\/webp;base64,[\w+/=]+/g);
            if(url?.length!==1)return false;
            const img=new Image();img.src=url[0];await img.decode();
            return img.naturalWidth>=500&&img.naturalHeight>=500;
          }),true,app.id);
          for(const [width,height] of [[345,610],[900,760],[w,h]]){
            await page.setViewportSize({width,height});
            const result=await page.evaluate(()=>{
              const r=document.querySelector("#board,#sea").getBoundingClientRect();
              return [document.documentElement.scrollWidth-innerWidth,
                document.documentElement.scrollHeight-innerHeight,r.width,r.height];
            });
            const [dx,dy,bw,bh]=result;
            assert(dx===0&&dy<=1&&bw>150&&bh>200&&Math.abs(bw/bh-(game==="tide"?.6:1))<.01,
              [engine.name(),locale,game,width,result].join(" "));
          }
          if(game!=="tide"){
            const first=page.locator("#board .point").first();
            await first.focus();await page.keyboard.press("ArrowRight");
            assert.equal(await page.locator("#board .point:focus").getAttribute("data-position"),"1");
          }
          if(locale==="zh-TW"){
            if(game==="go"||game==="gomoku"){
              await page.selectOption("#level","local");
              const n=Number(await page.inputValue("#board-size"));
              const moves=game==="go"?[[2,2],[6,6],[6,2],[2,6],[4,4],[3,5],[4,5],[5,6],[4,6],[5,5],[5,4],[6,4]]:
                  [[7,7],[8,7],[8,8],[6,6],[7,8],[6,8],[7,6],[7,5],[6,7],[9,7],[5,7],[8,6],[9,9],[10,10]];
              for(const [x,y] of moves)await page.locator("#board .point").nth(y*n+x).click();
              assert.equal(await page.locator('#board [data-last=true]').count(),1);
              assert.equal(await page.locator('#board [data-side="1"]').count(),moves.length/2);
            }else if(game==="minesweeper"){
              await page.locator(".point").nth(40).click();
              await page.locator('[data-open="false"]').first().click({button:"right"});
              assert.equal(await page.locator('[data-flag="true"]').count(),1);
            }else if(game==="tide"){
              await page.click("#go");
              for(let i=0;i<5;i++){
                for(let j=0;j<3;j++)await page.click(i%2?"#right":"#left");
                await page.click("#drop");
              }
              assert(Number(await page.textContent("#score"))>0);
            }
            await page.mouse.move(5,5);
            if(process.argv[3])await page.screenshot({path:process.argv[3]+"/"+engine.name()+"-"+game+".png"});
          }
          assert.deepEqual(errors,[]);await page.close();
        }
        console.log(engine.name(),locale,"五款遊戲離線場景、三種尺寸及鍵盤焦點通過");
      }
    }finally{await browser.close()}
  }
})().catch(e=>{console.error(e);process.exitCode=1});
