// 選檔以隔離容器中的固定測試路徑代替，清單、壓縮、解壓、驗證均呼叫正式 CLI。
const assert=require("node:assert/strict"),{chromium,webkit}=require("playwright");
const {execFileSync}=require("node:child_process");
const docker=["exec","-i",process.env.ARCHIVE_CONTAINER],exe="/opt/agenticos/agenticos";
function run(...args){return execFileSync("docker",[...docker,...args],{encoding:"utf8",maxBuffer:32*1024*1024}).trimEnd()}
const view=JSON.parse(JSON.parse(run(exe,"--bundled-apps-json")).find(a=>a.id==="utilities.archive").package).view;
const root="/tmp/資料",dest="/tmp/解壓";
run("python3","-c",`from pathlib import Path
from zipfile import ZipFile,ZIP_DEFLATED
d=Path('/tmp/資料')
d.mkdir()
Path("/tmp/新增.txt").write_text("ok")
Path('/tmp/解壓').mkdir()
Path('/tmp/照片 1.png').write_bytes(b'png')
with ZipFile('/tmp/專案備份.zip','w',ZIP_DEFLATED) as z:
 for i in range(31):
  name=f'工作紀錄-{i+1:02d}.txt'
  text=f'測試第 {i} 項\\n'*100
  (d/name).write_text(text)
  z.writestr(name,text)`);
const path="/tmp/專案備份.zip";
function files(...args){return run(exe,"--files",...args)}
(async()=>{
 for(const engine of [chromium,webkit]){
 const b=await engine.launch({executablePath:engine===webkit?process.env.WEBKIT_BIN:process.env.CHROMIUM_BIN});
 try{for(const locale of ["zh-TW","en","ja","ko"]){
 const page=await b.newPage({locale,viewport:{width:880,height:580}});
 const errors=[];page.on("pageerror",e=>errors.push(e.message));page.setDefaultTimeout(5000);
 let saved,offer=0,backup;
 await page.exposeFunction("archiveRequest",request=>{
   if(request==="selected"&&offer)return "D\t"+offer+"\n新增.txt\n照片 1.png";
   if(request==="discard-drop"){offer=0;return "C"}
   if(request==="open"||request==="selected")return files("archive-list-json",path);
   if(request==="verify")return files("archive-test",path);
   if(request==="folder")return files("zip",root);
   if(request==="volumes 1"){
     backup=files("zip-volumes","1",root+"/工作紀錄-01.txt",root+"/工作紀錄-02.txt");
     return backup;
   }
   if(request==="pack")return files("zip",root+"/工作紀錄-01.txt",root+"/工作紀錄-02.txt");
   const [op,n,revision]=request.split(/[ \n]/);
   if(op==="drop"){
     assert.equal(Number(n),offer);offer=0;
     return files("archive-add",path,revision,"/tmp/新增.txt","/tmp/照片 1.png");
   }
   if(op==="add")return files("archive-add",path,n,"/tmp/新增.txt");
   if(op==="remove")return files("archive-remove",path,revision,n);
   if(op==="search")return files("archive-search-json",path,request.split("\n")[2],n,revision);
   if(op==="preview")return files("archive-preview",path,n,revision);
   if(op==="page")return files("archive-list-json",path,n,revision);
   assert.equal(op,"extract");
   saved=files("archive-extract-to",path,revision,n,dest);
   return saved;
 });
 await page.addInitScript(()=>Object.defineProperty(window,"webkit",{value:{messageHandlers:{documentEditor:{postMessage:v=>window.archiveRequest(v)}}},configurable:true}));
 await page.route("**/*",r=>r.fulfill(r.request().url().endsWith("/app.js")?{body:view.script,contentType:"text/javascript; charset=utf-8"}:{body:view.html,contentType:"text/html; charset=utf-8"}));
 await page.goto("https://archive.test/");
 await page.evaluate(()=>window.dispatchEvent(new Event("agenticos-editor-open")));
 await page.waitForSelector("tbody tr");
 assert.equal(await page.locator("tbody tr").count(),24);
 await page.click("#next");await page.waitForSelector("#prev:enabled");
 assert.equal(await page.locator("tbody tr").count(),7);
 await page.click("#prev");await page.waitForSelector("#next:enabled");
 await page.click("#verify");await page.waitForSelector("#open:enabled");
 assert.match(await page.innerText("#status"),/CRC32/);
 await page.click("tbody tr:nth-child(2)");
 await page.click("#preview");
 await page.waitForSelector("#reader[open]");
 assert.match(await page.innerText("#plain"),/測試第 1 項/);
 await page.click("#dismiss");
 assert.equal(await page.locator("tbody input:checked").count(),1);
 if(process.env.SHOT&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:process.env.SHOT});
 await page.click("#one");await page.waitForSelector("#open:enabled");
 assert.match(run("cat",saved),/測試第 1 項/);
 await page.click("tbody tr:nth-child(4) input");
 assert.equal(await page.locator("tbody input:checked").count(),2);
 await page.click("#one");await page.waitForSelector("#open:enabled");
 assert.deepEqual(run("ls",saved).split("\n"),["工作紀錄-02.txt","工作紀錄-04.txt"]);
 await page.click("#next");await page.waitForSelector("#prev:enabled");
 await page.click("tbody tr:last-child");
 await page.click("#one");await page.waitForSelector("#open:enabled");
 assert.deepEqual(run("ls",saved).split("\n"),["工作紀錄-02.txt","工作紀錄-04.txt","工作紀錄-31.txt"]);
 await page.click("#prev");await page.waitForSelector("#next:enabled");
 assert.equal(await page.locator("tbody input:checked").count(),2);
 await page.click("#clear");
 await page.click("#extract");await page.waitForSelector("#open:enabled");
 assert.equal(run("ls",saved).split("\n").length,31);
 for(const action of ["pack","folder"]){
   await page.click("#"+action);await page.waitForSelector("#open:enabled");
   assert.match(await page.innerText("#status"),/\.zip$/);
 }
 await page.fill("#filter","紀錄-31.TXT");
 await page.waitForSelector("tbody tr:only-child");
 assert.match(await page.innerText("tbody"),/31.txt/);
 await page.click("tbody tr");
 await page.click("#one");await page.waitForSelector("#open:enabled");
 assert.match(run("cat",saved),/測試第 30 項/);
 await page.fill("#filter","工作紀錄");
 await page.waitForSelector("#next:enabled");
 await page.click("#next");await page.waitForSelector("#prev:enabled");
 assert.equal(await page.inputValue("#filter"),"工作紀錄");
 assert.equal(await page.locator("tbody tr").count(),7);
 await page.fill("#filter","NO-SUCH-FILE");
 await page.waitForSelector("#empty:visible");
 await page.fill("#filter","");
 await page.waitForSelector("#next:enabled");
 assert.equal(await page.locator("tbody tr").count(),24);
 assert(await page.isDisabled("#one"));
 await page.click("#add");await page.waitForSelector("#open:enabled");
 await page.fill("#filter","新增.txt");await page.waitForSelector("tbody tr:only-child");
 await page.click("tbody tr");await page.click("#remove");await page.click("#cancel");
 assert.equal(JSON.parse(files("archive-list-json",path)).total,32);
 await page.click("#remove");await page.click("#apply");await page.waitForSelector("#open:enabled");
 assert.equal(JSON.parse(files("archive-list-json",path)).total,31);
 for(const action of ["reject","accept"]){
   offer=action==="reject"?1:2;
   await page.evaluate(()=>window.dispatchEvent(new Event("agenticos-editor-open")));
   await page.waitForSelector("#dropPanel:visible");
   assert.deepEqual(await page.locator("#dropNames li").allTextContents(),["新增.txt","照片 1.png"]);
   assert(await page.isDisabled("#open"));
   if(process.env.SHOT&&locale==="zh-TW"&&engine===chromium)await page.screenshot({path:process.env.SHOT+".drop.png"});
   await page.click("#"+action);await page.waitForSelector("#open:enabled");
   assert.equal(JSON.parse(files("archive-list-json",path)).total,action==="reject"?31:33);
 }
 await page.click("#next");await page.waitForSelector("#prev:enabled");
 await page.click("tbody tr:nth-last-child(2)");await page.click("tbody tr:last-child");
 await page.click("#remove");await page.click("#apply");await page.waitForSelector("#open:enabled");
 assert.equal(JSON.parse(files("archive-list-json",path)).total,31);
 await page.setViewportSize({width:340,height:640});
 assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
 await page.click("#volumes");
 await page.fill("#mib","0");await page.click("#volumePick");
 assert(await page.isVisible("#volumeDialog"));
 await page.click("#volumeCancel");assert.equal(backup,undefined);
 await page.click("#volumes");await page.fill("#mib","1");
 assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
 await page.click("#volumePick");await page.waitForSelector("#open:enabled");
 assert.ok(backup && (await page.innerText("#status")).includes(backup));
 assert.equal(JSON.parse(files("verify-sha256-json",backup+"/SHA256SUMS")).matched,1);
 assert.equal(JSON.parse(files("archive-test",backup+"/Volume-001.zip")).checked_entries,2);
 assert.deepEqual(errors,[]);await page.close();
 }}finally{await b.close()}
 console.log(engine.name(),"四語系、分頁、篩選、驗證、拖放確認、壓縮與解壓縮通過");
 }
})().catch(e=>{console.error(e);process.exitCode=1});
