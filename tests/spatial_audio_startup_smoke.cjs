// 使用實際版面資料，確認第一幀不依賴 WebGL 或頭部掃描。
const assert = require("node:assert/strict");
const fs = require("node:fs");
const vm = require("node:vm");
const root = __dirname + "/../apps/spatial-audio/";
const layout = fs.readFileSync(root+"index.html","utf8").match(/<script id="layout"[^>]*>([^<]+)</)[1];
const frames=[], calls=[], nodes=new Map();
const context=new Proxy({}, {get:(obj,key)=>obj[key]??(()=>{})});
function element(){
  return {
    dataset:{},style:{setProperty(){}},parentElement:{},clientWidth:400,clientHeight:300,
    append(){},setAttribute(){},toggleAttribute(){},addEventListener(){},
    cloneNode:element,replaceWith(next){nodes.set("scene",next);},
    getContext(kind){if(kind==="webgl"){calls.push(kind);return null;}return context;}
  };
}
function get(id){
  if(!nodes.has(id))nodes.set(id,element());
  return nodes.get(id);
}
get("layout").textContent=layout;
get("elevation").selectedOptions=[{textContent:"標準"}];
const host={async postMessage(message){
  const {op}=JSON.parse(message);
  calls.push(op);
  return JSON.stringify(op==="head"?{mesh:"A".repeat(48)}:{system_profile:"off"});
}};
const test = vm.runInNewContext(fs.readFileSync(root+(process.argv[2]||"app.js"),"utf8")+";({setView,hits,directions,setElevation,parts,markers,positions})",{
  document:{getElementById:get,createElement:element,querySelectorAll:()=>[]},
  window:{webkit:{messageHandlers:{documentEditor:host}},addEventListener(){}},
  requestAnimationFrame:fn=>frames.push(fn),devicePixelRatio:1,atob,
  ResizeObserver:class {observe(){}}
});
async function tick(){
  await new Promise(resolve=>setImmediate(resolve));
  for(const frame of frames.splice(0))frame();
}
(async()=>{
  await tick();
  assert.deepEqual(calls,["measure"]);
  assert.ok(get("selected").textContent);
  await tick();
  await tick();
  assert.deepEqual(calls,["measure","webgl","head"]);
  assert.equal(get("scene").dataset.renderer,"canvas");
  assert.equal(get("scene").dataset.head,"scan");
  test.setView("top");
  await tick();
  const pos = key=>test.hits[test.directions.findIndex(item=>item[0]===key)];
  assert.ok(pos("fl")[1]<150 && pos("fr")[1]<150 && pos("bl")[1]>150 && pos("br")[1]>150);
  const buffers=test.parts.map(part=>part.vertices);
  const bass=pos("lfe");
  for(const level of [0,-10,-20,10,20,0]){
    test.setElevation(level);
    await tick();
    for(const [left,right] of [["fl","fr"],["sl","sr"],["bl","br"]]){
      assert.ok(pos(left)[0]<200 && pos(right)[0]>200);
      assert.ok(Math.abs(pos(left)[1]-pos(right)[1])<1e-6);
    }
    assert.ok(pos("fc")[1]<pos("sl")[1] && pos("bl")[1]>pos("sl")[1]);
    assert.deepEqual(pos("lfe"),bass);
    test.parts.forEach((part,i)=>assert.equal(part.vertices,buffers[i]));
  }
  test.setView("listener");
  await tick();
  assert.ok(pos("sl")[0]<200 && pos("sr")[0]>200);
  test.setView("front");
  await tick();
  assert.ok(pos("sl")[0]>200 && pos("sr")[0]<200);
  console.log("首幀、音訊查詢、3D 場景與 Canvas 回退測試通過");
})().catch(error=>{console.error(error);process.exitCode=1;});
