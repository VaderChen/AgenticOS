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
const id="development.permissions",names=["permission_mode","permission_umask","permission_apply_umask","permission_compare"];
const app=JSON.parse(JSON.parse(call(["--bundled-apps-json"])).find(a=>a.id===id).package);
assert.equal(app.category,"development");
assert.deepEqual(JSON.parse(call(["--find-tools","app:"+id,"--limit","4","--json"])).matches.map(m=>m.tool.name).sort(),[...names].sort());
const digest=require("node:crypto").createHash("sha256").update(JSON.stringify(app.view)).digest("hex");
const upgrades=require("node:fs").readFileSync("apps/bundled-view-updates.tsv","utf8").split("\n").filter(r=>r.startsWith(id+"\t"));
assert.ok(upgrades.length>=2 && upgrades.every(r=>r.split("\t")[2]===digest));
for(const query of ["自訂建立權限","apply umask","マスク適用","마스크 적용"]){
  const first=JSON.parse(call(["--find-tools",query,"--limit","1","--json"])).matches[0].tool;
  assert.equal(first.name,"permission_apply_umask",query);
}
for(const query of ["chmod 預覽","chmod preview","chmod プレビュー","chmod 미리보기","權限差異","compare permissions","権限の比較","권한 비교"]){
  assert.equal(JSON.parse(call(["--find-tools",query,"--limit","1","--json"])).matches[0].tool.name,"permission_compare",query);
}
const vectors=[["0000","---------"],["0644","rw-r--r--"],["0755","rwxr-xr-x"],["5750","rwsr-x--T"],["7000","--S--S--T"],["7777","rwsrwsrwt"]];
const cli=(...args)=>JSON.parse(call(["--permissions",...args]));
for(const [octal,symbolic] of vectors){
  assert.equal(cli(octal).symbolic,symbolic);
  assert.equal(cli(symbolic).octal,octal);
}
for(const [field,octal] of [["drwxr-xr-x+","0755"],["-rw-r--r--@","0644"],["lrwxrwxrwx.","0777"],["srwsr-x--T","5750"],["----------","0000"]]){
  assert.deepEqual(cli(field),cli(octal));
}
for(const args of [["qrwxr-xr-x"],["drwxr-xr-x!"],["drwxr-xr-x 2 usr"],["0888"],["rwt------"],["--umask","1000"],["--umask","027","888"],["--umask","800","0755"]])
  assert.notEqual(spawnSync(binary,["--permissions",...args]).status,0);
const compared=cli("--compare","-rw-r--r--@","2750");
assert.deepEqual(compared,{before:cli("644"),after:cli("2750"),added:cli("2110"),removed:cli("004"),changed:true});
assert.equal(cli("--compare","drwxr-xr-x+","755").changed,false);
assert.notEqual(spawnSync(binary,["--permissions","--compare","755","999"]).status,0);
const changes=[
  ["0644","u+x,g=u,o=","0770"],["drw-r-----+","a+X","0751"],
  ["0640","a+X","0640"],["0750","a+X","0751"],["0644","u+x,a+X","0755"],
  ["0755","ug+s,o+t","7755"],["7777","u=rw,g=r,o=","0640"],
  ["0440","go+w,u=g","0662"],["1777","a-t,go-w","0755"]
];
for(const [before,after,expected] of changes){
  const preview=cli("--compare",before,after);
  assert.deepEqual(preview,cli("--compare",before,expected));
  assert.deepEqual(JSON.parse(call(["--local-tool","permission_compare",JSON.stringify({before,after})])),preview);
}
const defaults=cli("--umask","027");
assert.equal(defaults.file.octal,"0640");
assert.equal(defaults.directory.octal,"0750");
const custom=cli("--umask","027","drwxrwsr-x+");
assert.deepEqual(custom,{umask:"027",requested:cli("2775"),removed:cli("0025"),result:cli("2750")});
assert.equal(cli("--umask","777","7777").result.octal,"7000");
assert.equal(cli("--umask","000","0000").result.octal,"0000");
for(const deferred of [false,true]){
  const requests=[{method:"initialize",id:1,params:{protocolVersion:"2025-11-25"}},{method:"notifications/initialized"}];
  for(const [i,args] of [{mode:"-rwsr-x--T@"},{mask:"027"},{mode:"0999"},{mask:"-22"},{mask:"027",mode:"2775"},{mask:"027",mode:"bad"},{before:"0644",after:"rwxr-s---"},{before:"0644",after:"999"},{before:"0644",after:"u+x,g=u,o="},{before:"0644",after:"a+x,ls"}].entries()){
    const params={name:names[i>=6?3:i>=4?2:i%2],arguments:args};
    requests.push({id:i+2,method:"tools/call",params:deferred?{name:"agenticos.call",arguments:params}:params});
  }
  const replies=call(["--mcp","--allow",names.join(","),...(deferred?["--defer-tools"]:[])],
    requests.map(r=>JSON.stringify({jsonrpc:"2.0",...r})).join("\n")+"\n").trim().split("\n").map(JSON.parse);
  assert.deepEqual(replies[1].result.structuredContent,cli("5750"));
  assert.deepEqual(replies[2].result.structuredContent,defaults);
  assert.deepEqual(replies[5].result.structuredContent,custom);
  assert.deepEqual(replies[7].result.structuredContent,compared);
  assert.ok(replies[8].result.isError);
  assert.deepEqual(replies[9].result.structuredContent,cli("--compare","0644","0770"));
  assert.ok(replies[10].result.isError);
  assert.ok(replies[6].result.isError);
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
        await page.click("#relative summary");
        await page.fill("#expression","u+x,g=u,o=");
        await page.press("#expression","Enter");
        assert.equal(await page.inputValue("#baseline"),"0644");
        assert.equal(await page.inputValue("#octal"),"0770");
        assert.match(await page.textContent("#diff"),/0130.*0004/);
        if(process.env.PERMISSION_SCREEN && locale==="zh-TW" && engine===chromium)
          await page.screenshot({path:process.env.PERMISSION_SCREEN,fullPage:true});
        for(const [before,change,expected] of changes){
          await page.fill("#baseline",before);
          await page.fill("#expression",change);
          await page.click("#preview-mode");
          assert.equal(await page.inputValue("#octal"),expected);
          assert.equal(await page.textContent("#relative-error"),"");
        }
        for(const change of ["+x","a+w,g-","u+rw,","o+s","u=rg","g+x;ls","a+x,".repeat(65)]){
          await page.fill("#expression",change);
          await page.click("#preview-mode");
          assert.equal(await page.inputValue("#octal"),"0755");
          assert.ok(await page.textContent("#relative-error"));
        }
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.click("#reset");
        assert.equal(await page.inputValue("#expression"),"");
        assert.ok(await page.isHidden("#expression"));
        await page.click("#remember");
        assert.equal(await page.inputValue("#baseline"),"0644");
        await page.fill("#symbolic","rwxr-s---");
        assert.match(await page.textContent("#diff"),/2110.*setgid.*0004/);
        await page.fill("#baseline","drwxr-s---+");
        assert.equal(await page.locator("#diff div").count(),0);
        assert.ok(await page.textContent("#diff"));
        await page.fill("#baseline","898");
        assert.equal(await page.getAttribute("#baseline","aria-invalid"),"true");
        await page.click("#clear-base");
        assert.equal(await page.textContent("#diff"),"");
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        await page.click("#reset");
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
        assert.equal(await page.textContent("#result"),"0700  rwx------");
        await page.fill("#symbolic","drwxrwsr-x+");
        assert.equal(await page.textContent("#result"),"2750  rwxr-s---");
        assert.ok((await page.textContent("#removed")).endsWith("0025"));
        await page.fill("#octal","888");
        assert.equal(await page.textContent("#result"),"—");
        assert.equal(await page.textContent("#file"),"0640  rw-r-----");
        await page.fill("#octal","0755");
        await page.fill("#mask","088");
        assert.equal(await page.textContent("#result"),"—");
        assert.equal(await page.textContent("#removed"),"");
        assert.equal(await page.textContent("#file"),"—");
        await page.fill("#symbolic","rwt------");
        assert.equal(await page.inputValue("#octal"),"");
        assert.ok(await page.locator(".copy").first().isDisabled());
        await page.click("#reset");
        assert.equal(await page.inputValue("#octal"),"0644");
        assert.equal(await page.inputValue("#mask"),"022");
        assert.equal(await page.textContent("#result"),"0644  rw-r--r--");
        assert.ok(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
        assert.deepEqual(errors,[]);
        await page.close();
      }
    }finally{await browser.close()}
  }
  console.log("權限換算、遮罩、MCP 和雙引擎四語介面通過");
})().catch(e=>{console.error(e);process.exitCode=1});
