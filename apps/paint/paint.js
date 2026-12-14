"use strict";

const locale = (navigator.language || "en").split("-")[0];
const labels = {
  en:["New","Open","Save PNG","Brush","Eraser","Line","Rectangle","Ellipse","Fill","Color","Width","Undo","Redo","Untitled","Discard the unsaved drawing?","Cancel","Discard","Saved","Working…","Unable to open or save the image.","Choose a new filename.","An updated WebView is required.","Drawing canvas","Saved. Disk sync is pending."],
  zh:["新增","開啟","儲存 PNG","畫筆","橡皮擦","直線","矩形","橢圓","填色","顏色","粗細","復原","重做","未命名","要捨棄未儲存的圖畫嗎？","取消","捨棄","已儲存","處理中…","無法開啟或儲存圖片。","請使用新的檔名。","此功能需要新版 WebView。","繪圖畫布","已儲存，磁碟同步待確認。"],
  ja:["新規","開く","PNG を保存","ブラシ","消しゴム","直線","長方形","楕円","塗りつぶし","色","太さ","元に戻す","やり直す","名称未設定","保存していない絵を破棄しますか？","キャンセル","破棄","保存済み","処理中…","画像を開くか保存できません。","別の名前を選択してください。","新しい WebView が必要です。","描画キャンバス","保存しました。同期は未確認です。"],
  ko:["새 그림","열기","PNG 저장","붓","지우개","직선","사각형","타원","채우기","색상","굵기","실행 취소","다시 실행","제목 없음","저장하지 않은 그림을 버릴까요?","취소","버리기","저장됨","처리 중…","이미지를 열거나 저장할 수 없습니다.","새 파일 이름을 선택하세요.","새 WebView가 필요합니다.","그림 캔버스","저장했습니다. 디스크 동기화는 미확인 상태입니다."],
};
const t = labels[locale] || labels.en;
const imageLabels = {
  en:["Copy image","Paste image","Image copied.","No image on the clipboard."],
  zh:["複製圖片","貼上圖片","已複製圖片。","剪貼簿沒有圖片。"],
  ja:["画像をコピー","画像を貼り付け","画像をコピーしました。","クリップボードに画像がありません。"],
  ko:["이미지 복사","이미지 붙여넣기","이미지를 복사했습니다.","클립보드에 이미지가 없습니다."],
};
const imageActions = imageLabels[locale] || imageLabels.en;
const $ = id => document.getElementById(id);
const canvas = $("canvas"), overlay = $("overlay"), dialog = $("discard");
const ctx = canvas.getContext("2d");
const preview = overlay.getContext("2d");
const host = window.webkit?.messageHandlers?.documentEditor;
const toolNames = ["brush","eraser","line","rectangle","ellipse","fill"];
const undo = [], redo = [];
let tool = "brush", busy = false, mark = 0, saved = 0, serial = 0, name = "", gesture = null;
document.documentElement.lang = locale === "zh" ? "zh-TW" : (labels[locale] ? locale : "en");
canvas.setAttribute("aria-label",t[22]);
[["new",0],["open",1],["save",2],["color-label",9],["width-label",10],["undo",11],["redo",12],["discard-title",14],["keep",15],["forget",16]]
  .forEach(([id,index]) => { $(id).textContent = t[index]; });
function refresh() {
  $("file").textContent = (name || t[13]) + (mark === saved ? "" : " •");
  $("dimensions").textContent = canvas.width + " × " + canvas.height;
  $("undo").disabled = busy || !undo.length;
  $("redo").disabled = busy || !redo.length;
}
function setStatus(text = "") { $("status").textContent = text; }
function setTool(next) {
  tool = next;
  toolNames.forEach(id => $(id).setAttribute("aria-pressed",String(id === tool)));
}
for (const [index,id] of toolNames.entries()) {
  const button = document.createElement("button");
  button.id = button.dataset.aosIcon = id;
  button.textContent = t[index+3];
  button.onclick = () => setTool(id); $("tools").append(button);
}
for (const color of ["#202735","#ffffff","#dd403d","#f5b544","#168661","#0781cc","#7746ca"]) {
  const button = document.createElement("button");
  button.className = "swatch"; button.style.setProperty("--color",color); button.setAttribute("aria-label",t[9]+" "+color);
  button.onclick = () => { $("color").value = color; };
  $("palette").append(button);
}
function fit() {
  const area = $("workspace");
  const scale = Math.max(0.02,Math.min(1,(area.clientWidth-24)/canvas.width,(area.clientHeight-24)/canvas.height));
  $("board").style.width = Math.max(1,Math.floor(canvas.width*scale))+"px";
  $("board").style.height = Math.max(1,Math.floor(canvas.height*scale))+"px";
}
function size(w,h) { canvas.width = overlay.width = w; canvas.height = overlay.height = h; fit(); }
new ResizeObserver(fit).observe($("workspace"));
function white() { ctx.fillStyle = "white"; ctx.fillRect(0,0,canvas.width,canvas.height); }
function snapshot() { return {mark,data:ctx.getImageData(0,0,canvas.width,canvas.height)}; }
function push(list,item) { if (list.length === 5) list.shift(); list.push(item); }
function changed(before) { push(undo,before); redo.length = 0; mark = ++serial; refresh(); }
function restore(item) {
  if (item.data.width !== canvas.width || item.data.height !== canvas.height) size(item.data.width,item.data.height);
  mark = item.mark; ctx.putImageData(item.data,0,0); refresh();
}
const adjust = $("adjust"), form = $("transform-form");
const actions = {
  en:["Transform","Left","Top","Crop width","Crop height","Clockwise","Flip","Scale (%)","None","Horizontal","Vertical","Apply","Outside canvas"],
  zh:["調整圖片","左起點","上起點","裁切寬度","裁切高度","順時針旋轉","鏡射","縮放 (%)","無","水平","垂直","套用","超出畫布範圍"],
  ja:["画像調整","左","上","切り抜き幅","切り抜き高さ","時計回り","反転","倍率 (%)","なし","左右","上下","適用","範囲外です"],
  ko:["이미지 조정","왼쪽","위쪽","자르기 너비","자르기 높이","시계 방향","뒤집기","배율 (%)","없음","좌우","상하","적용","범위를 벗어났습니다"]
};
const a = actions[locale] || actions.en;
$("transform").textContent = $("adjust-title").textContent = a[0];
form.querySelectorAll("label span").forEach((node,i)=>node.textContent=a[i+1]);
Array.from($("flip").options).forEach((node,i)=>node.textContent=a[i+8]);
$("dismiss").textContent=t[15]; $("apply").textContent=a[11];
$("dismiss").onclick=()=>adjust.close();
function geometry() {
  const [x,y,w,h,scale]=["left","top","crop-w","crop-h","scale"].map(id=>$(id).valueAsNumber);
  const turn=$("rotation").selectedIndex, flip=$("flip").selectedIndex;
  const valid=form.checkValidity() && x+w<=canvas.width && y+h<=canvas.height;
  const dw=Math.max(1,Math.round(w*scale/100)), dh=Math.max(1,Math.round(h*scale/100));
  const [width,height]=turn%2?[dh,dw]:[dw,dh];
  $("result-size").textContent=valid?width+" × "+height+" px":a[12];
  $("apply").disabled=!valid;
  return valid && {x,y,w,h,dw,dh,width,height,turn,flip};
}
form.oninput=geometry;
form.onchange=geometry;
$("transform").onclick=()=>{
  if (busy || gesture || dialog.open) return;
  $("left").value=$("top").value=0;
  $("crop-w").value=canvas.width; $("crop-h").value=canvas.height;
  $("rotation").selectedIndex=$("flip").selectedIndex=0; $("scale").value=100;
  geometry(); adjust.showModal();
};
form.onsubmit=event=>{
  event.preventDefault();
  const g=geometry();
  if (!g || busy || gesture) return;
  adjust.close();
  const {x,y,w,h,dw,dh,width,height,turn,flip}=g;
  if (!turn && !flip && dw===canvas.width && dh===canvas.height) return;
  const before=snapshot();
  // 以現有預覽畫布作為暫存，避免旋轉時另建第三份畫布。
  overlay.width=width; overlay.height=height;
  preview.translate(width/2,height/2);
  preview.scale(flip===1?-1:1,flip===2?-1:1);
  preview.rotate(turn*Math.PI/2);
  preview.drawImage(canvas,x,y,w,h,-dw/2,-dh/2,dw,dh);
  canvas.width=width; canvas.height=height;
  ctx.drawImage(overlay,0,0);
  preview.resetTransform(); preview.clearRect(0,0,width,height);
  fit(); changed(before); setStatus();
};
function history(from,to) { if (busy || gesture || !from.length) return; push(to,snapshot()); restore(from.pop()); }
$("undo").onclick = () => history(undo,redo);
$("redo").onclick = () => history(redo,undo);
function coordinates(event) {
  const bounds = canvas.getBoundingClientRect();
  return {x:(event.clientX-bounds.left)*canvas.width/bounds.width,
          y:(event.clientY-bounds.top)*canvas.height/bounds.height};
}
function stroke(context, g, a, b) {
  context.strokeStyle = context.fillStyle = g.color;
  context.lineWidth = g.width; context.lineCap = context.lineJoin = "round"; context.beginPath();
  if (g.tool === "rectangle") context.rect(a.x,a.y,b.x-a.x,b.y-a.y);
  else if (g.tool === "ellipse") {
    context.ellipse((a.x+b.x)/2,(a.y+b.y)/2,Math.abs(b.x-a.x)/2,Math.abs(b.y-a.y)/2,0,0,Math.PI*2);
  } else if (a.x === b.x && a.y === b.y) {
    context.arc(a.x,a.y,g.width/2,0,Math.PI*2); context.fill(); return;
  } else { context.moveTo(a.x,a.y); context.lineTo(b.x,b.y); }
  context.stroke();
}
function flood(point,color) {
  const x = Math.floor(point.x), y = Math.floor(point.y), w = canvas.width, h = canvas.height;
  if (x < 0 || y < 0 || x >= w || y >= h) return false;
  const bitmap = ctx.getImageData(0,0,w,h), pixels = new Uint32Array(bitmap.data.buffer);
  const rgb = Number.parseInt(color.slice(1),16);
  const replacement = (0xff000000 | ((rgb&255)<<16) | (rgb&0xff00) | (rgb>>16)) >>> 0;
  const target = pixels[y*w+x];
  if (target === replacement) return false;
  const pending = new Uint32Array(w*h);
  let count = 0;
  function visit(i) { if (pixels[i] === target) { pixels[i] = replacement; pending[count++] = i; } }
  visit(y*w+x);
  while (count) {
    const i = pending[--count], column = i%w;
    if (column) visit(i-1);
    if (column+1 < w) visit(i+1);
    if (i >= w) visit(i-w);
    if (i+w < pixels.length) visit(i+w);
  }
  ctx.putImageData(bitmap,0,0); return true;
}
canvas.onpointerdown = event => {
  if (busy || gesture || event.button !== 0) return;
  const p = coordinates(event), value = $("color").value;
  const color = /^#[0-9a-f]{6}$/i.test(value) ? value : "#202735";
  const before = snapshot();
  if (tool === "fill") { if (flood(p,color)) changed(before); return; }
  gesture = {id:event.pointerId,tool,before,origin:p,last:p,color:tool === "eraser" ? "#ffffff" : color,
             width:Number($("width").value),free:tool === "brush" || tool === "eraser"};
  // Apple 宿主轉送的合成事件沒有瀏覽器原生指標，宿主會持續傳給起始元素。
  if (event.isTrusted) {
    try { canvas.setPointerCapture(event.pointerId); }
    catch { gesture = null; return; }
  }
  if (gesture.free) stroke(ctx,gesture,p,p);
};
canvas.onpointermove = event => {
  const g = gesture;
  if (!g || event.pointerId !== g.id) return;
  const p = coordinates(event);
  if (g.free) stroke(ctx,g,g.last,p);
  else { preview.clearRect(0,0,overlay.width,overlay.height); stroke(preview,g,g.origin,p); }
  g.last = p;
};
function end(event,commit,point) {
  const g = gesture;
  if (!g || event.pointerId !== g.id) return;
  gesture = null; preview.clearRect(0,0,overlay.width,overlay.height);
  if (commit) {
    stroke(ctx,g,g.free ? g.last : g.origin,point || coordinates(event)); changed(g.before);
  } else restore(g.before);
}
canvas.onpointerup = event => end(event,true);
canvas.onpointercancel = canvas.onlostpointercapture = end;
function finishGesture() {
  const g = gesture;
  if (!g) return;
  end({pointerId:g.id},true,g.last);
  if (canvas.hasPointerCapture(g.id)) canvas.releasePointerCapture(g.id);
}
window.addEventListener("blur",finishGesture);

async function discard() {
  if (mark === saved) return true;
  if (dialog.open) return false;
  return new Promise(resolve => {
    dialog.returnValue = "";
    dialog.addEventListener("close",() => resolve(dialog.returnValue === "discard"),{once:true});
    dialog.showModal();
  });
}
$("keep").onclick = () => dialog.close();
$("forget").onclick = () => dialog.close("discard");
async function call(request) {
  const reply = await host.postMessage(request);
  if (reply.startsWith("E\t")) throw Error(reply.trim().slice(2));
  return reply;
}
async function run(command) {
  if (!host) { setStatus(t[21]); return; }
  const selected = command === "selected";
  const open = selected || command === "open";
  if (busy || gesture || dialog.open || adjust.open) {
    if (selected) await call("skip-selected").catch(() => {});
    return;
  }
  busy = true;
  try {
    if ((open || command === "new") && !(await discard()))
      return selected ? await call("skip-selected") : undefined;
    refresh(); setStatus(t[18]);
    const copy = command === "copy-image";
    if (copy || command === "save") {
      const encoded = canvas.toDataURL("image/png").split(",")[1];
      await call("image-begin\n"+encoded.length);
      for (let i = 0; i < encoded.length; i += 200000) await call("image-part\n"+encoded.slice(i,i+200000));
      if (copy) {
        await call("image-copy");
        setStatus(imageActions[2]);
        return;
      }
      const reply = await call("image-save");
      if (reply === "C") { setStatus(); return; }
      name = reply.slice(2).trimEnd(); saved = mark; setStatus(t[reply[0] === "U" ? 23 : 17]);
      return;
    }
    if (open || command === "paste-image") {
      const paste = command === "paste-image";
      const reply = await call(selected ? "selected" : paste ? "image-paste" : "image-open");
      const split = reply.indexOf("\n");
      if (reply === "C") { setStatus(paste ? imageActions[3] : ""); return; }
      if (split < 0 || !reply.startsWith("D\t")) throw Error("invalid_image");
      const image = new Image();
      image.src = "data:image/png;base64,"+reply.slice(split+1).trim();
      await image.decode();
      if (paste) {
        const before = snapshot();
        const scale = Math.min(1,canvas.width/image.width,canvas.height/image.height);
        ctx.drawImage(image,0,0,image.width*scale,image.height*scale);
        changed(before);
        setStatus();
        return;
      }
      size(image.width,image.height); ctx.drawImage(image,0,0); name = reply.slice(2,split);
    } else { size(960,640); white(); name = ""; }
    undo.length = redo.length = 0; mark = saved = ++serial; setStatus();
  } catch (error) { setStatus(t[error.message === "exists" ? 20 : 19]); }
  finally { busy = false; refresh(); }
}
["new","open","save"].forEach(id => { $(id).onclick = () => run(id); });
["copy-image","paste-image"].forEach((id,index) => {
  $(id).textContent = imageActions[index];
  $(id).onclick = () => run(id);
});
window.addEventListener("agenticos-editor-close",async () => {
  finishGesture();
  if (adjust.open) adjust.close();
  if (host) await call(!busy && (await discard()) ? "close" : "stay").catch(() => {});
});
window.addEventListener("agenticos-editor-open",() => run("selected"));
const shortcuts = {s:"save",o:"open",c:"copy-image",v:"paste-image"};
window.addEventListener("keydown", event => {
  if (adjust.open || dialog.open) return;
  if (!(event.ctrlKey || event.metaKey) || event.isComposing || event.target === $("color")) return;
  const key = event.key.toLowerCase();
  if (key !== "z" && !Object.hasOwn(shortcuts,key)) return;
  event.preventDefault();
  if (key === "z") event.shiftKey ? history(redo,undo) : history(undo,redo);
  else run(shortcuts[key]);
});
setTool(tool); white(); refresh();
