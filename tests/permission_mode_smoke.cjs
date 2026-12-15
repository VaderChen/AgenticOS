"use strict";
const {spawnSync}=require("node:child_process");
const assert=require("node:assert/strict");
const {webkit,chromium}=require("playwright");
const binary=process.argv[2]||"target/debug/agenticos";
function call(args,input){
  const r=spawnSync(binary,args,{encoding:"utf8",input,maxBuffer:16*1024*1024});
  assert.equal(r.status,0,r.stderr);
  return r.stdout;
}
const id="development.permissions",names=["permission_mode","permission_umask"];
const app=JSON.parse(JSON.parse(call(["--bundled-apps-json"])).find(a=>a.id===id).package);
assert.equal(app.category,"development");
assert.deepEqual(JSON.parse(call(["--find-tools","app:"+id,"--limit","2","--json"])).matches.map(m=>m.tool.name).sort(),names);
const vectors=[["0000","---------"],["0644","rw-r--r--"],["0755","rwxr-xr-x"],["5750","rwsr-x--T"],["7000","--S--S--T"],["7777","rwsrwsrwt"]];
const cli=(...args)=>JSON.parse(call(["--permissions",...args]));
for(const [octal,symbolic] of vectors){
  assert.equal(cli(octal).symbolic,symbolic);
  assert.equal(cli(symbolic).octal,octal);
}
for(const [field,octal] of [["drwxr-xr-x+","0755"],["-rw-r--r--@","0644"],["lrwxrwxrwx.","0777"],["srwsr-x--T","5750"],["----------","0000"]]){
  assert.deepEqual(cli(field),cli(octal));
}
for(const args of [["qrwxr-xr-x"],["drwxr-xr-x!"],["drwxr-xr-x 2 usr"],["0888"],["rwt------"],["--umask","1000"]])
  assert.notEqual(spawnSync(binary,["--permissions",...args]).status,0);
const defaults=cli("--umask","027");
assert.equal(defaults.file.octal,"0640");
assert.equal(defaults.directory.octal,"0750");
for(const deferred of [false,true]){
  const requests=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"}];
  for(const [i,args] of [{mode:"-rwsr-x--T@"},{mask:"027"},{mode:"0999"},{mask:"-22"}].entries()){
    const params={name:names[i%2],arguments:args};
    requests.push({id:i+2,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:params}:params});
  }
  const replies=call(["--mcp","--allow",names.join(","),...(deferred?["--defer-tools"]:[])],
    requests.map(r=>JSON.stringify({jsonrpc:"2.0",...r})).join("\n")+"\n").trim().split("\n").map(JSON.parse);
  assert.deepEqual(replies[1].result.structuredContent,cli("5750"));
  assert.deepEqual(replies[2].result.structuredContent,defaults);
  assert.ok(replies[3].result.isError&&replies[4].result.isError);
}
(async()=>{
  for(const engine of [chromium,webkit]){
    const browser=await engine.launch(engine===webkit?{executablePath:process.env.PERMISSION_WEBKIT_BIN}:{});
    try{
      for(const [locale,width] of [["zh-TW",720],["en",360],["ja",375],["ko",540]]){
        const page=await browser.newPage({locale,viewport:{width,height:580}});
        const errors=[];
        page.on("pageerror",e=>errors.push(e.message));
        await page.route("**/*",route=>{
          const js=route.request().url().endsWith("/app.js");
          return route.fulfill({body:js?app.view.script:app.view.html,contentType:js?"text/javascript; charset=utf-8":"text/html; charset=utf-8"});
        });
        await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{
          postMessage(s){window.copied=s;return "OK";}
        }}}}));
        await page.goto("https://permissions.test/");
        assert.equal(await page.title(),app.name[locale]);
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        page.setDefaultTimeout(2500);
        if(width===720)assert.ok(await page.evaluate(()=>document.documentElement.scrollHeight<=innerHeight));
        for(const [octal,symbolic] of vectors){
          await page.fill("#octal",octal);
          assert.equal(await page.inputValue("#symbolic"),symbolic);
          await page.fill("#symbolic",symbolic);
          assert.equal(await page.inputValue("#octal"),octal);
        }
        await page.fill("#symbolic","drwxr-xr-x+");
        assert.equal(await page.inputValue("#octal"),"0755");
        await page.locator(".copy").last().click();
        assert.equal(await page.evaluate(()=>window.copied),"clip\nrwxr-xr-x");
        await page.click(".preset");
        await page.locator("input[type=checkbox]").nth(2).check();
        assert.equal(await page.inputValue("#octal"),"0700");
        await page.locator(".copy").first().click();
        assert.equal(await page.evaluate(()=>window.copied),"clip\n0700");
        await page.fill("#mask","027");
        assert.equal(await page.textContent("#file"),"0640  rw-r-----");
        assert.equal(await page.textContent("#directory"),"0750  rwxr-x---");
        assert.equal(await page.inputValue("#octal"),"0700");
        await page.fill("#mask","088");
        assert.equal(await page.textContent("#file"),"—");
        await page.fill("#symbolic","rwt------");
        assert.equal(await page.inputValue("#octal"),"");
        assert.ok(await page.locator(".copy").first().isDisabled());
        await page.click("#reset");
        assert.equal(await page.inputValue("#octal"),"0644");
        assert.equal(await page.inputValue("#mask"),"022");
        assert.deepEqual(errors,[]);
        await page.close();
      }
    }finally{await browser.close()}
  }
  console.log("權限換算、遮罩、MCP 和雙引擎四語介面通過");
})().catch(e=>{console.error(e);process.exitCode=1});
