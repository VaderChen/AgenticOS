"use strict";
(() => {
  const labels = {
    zh:["JSON 工具","驗證","縮排","壓縮","原文","結果","複製結果","貼上 JSON，按 Ctrl 或 ⌘ + Enter 縮排","JSON 格式正確","已複製","已選取，請按 Ctrl 或 ⌘ + C","輸入超過 1 MiB","輸出超過 4 MiB","巢狀超過 128 層","格式錯誤"],
    en:["JSON Tools","Validate","Format","Minify","Source","Result","Copy result","Paste JSON, then press Ctrl or ⌘ + Enter to format","Valid JSON","Copied","Selected, press Ctrl or ⌘ + C","Input exceeds 1 MiB","Output exceeds 4 MiB","More than 128 levels","Invalid JSON"],
    ja:["JSON ツール","検証","整形","圧縮","入力","結果","結果をコピー","JSON を貼り付け、Ctrl または ⌘ + Enter で整形","有効な JSON","コピーしました","選択済み。Ctrl または ⌘ + C でコピー","入力は 1 MiB まで","出力は 4 MiB まで","128 階層まで","無効な JSON"],
    ko:["JSON 도구","검증","정렬","압축","원문","결과","결과 복사","JSON을 붙여넣고 Ctrl 또는 ⌘ + Enter로 정렬","올바른 JSON","복사됨","선택됨. Ctrl 또는 ⌘ + C로 복사","입력 한도 1 MiB 초과","출력 한도 4 MiB 초과","128단계 초과","잘못된 JSON"]
  };
  const lang = navigator.language || "en";
  const t = labels[lang.split("-")[0]] || labels.en;
  const pointerLabels = {
    zh:["取值","路徑須留空或以 / 開頭，僅支援 ~0 和 ~1，最多 256 位元組、32 層","找不到指定值","指定欄位重複","陣列索引須從 0 起算且不可有前導零","已取出 JSON 值"],
    en:["Extract","Use an empty path or start with /, escape with ~0 or ~1 only. Max 256 bytes and 32 levels.","Value not found","Duplicate key on path","Use a zero-based index without leading zeros","JSON value extracted"],
    ja:["抽出","空欄または / で始め、~0 と ~1 のみ使用できます。最大 256 バイト、32 階層です。","値が見つかりません","指定したキーが重複しています","配列の添字は 0 始まりで先頭の 0 は不要です","JSON 値を抽出しました"],
    ko:["추출","빈 경로 또는 /로 시작하고 ~0과 ~1만 사용하세요. 최대 256바이트, 32단계입니다.","값을 찾을 수 없습니다","경로에 중복 키가 있습니다","배열 인덱스는 0부터 시작하며 앞에 0을 붙이지 마세요","JSON 값 추출 완료"]
  };
  const keysLabel = ({
    zh:["列出鍵名","請選擇物件或陣列"],
    ja:["キー一覧","オブジェクトまたは配列を選択してください"],
    ko:["키 목록","객체 또는 배열을 선택하세요"]
  })[lang.split("-")[0]] || ["List keys","Select an object or array"];
  const pt = pointerLabels[lang.split("-")[0]] || pointerLabels.en;
  const $ = id => document.getElementById(id);
  document.documentElement.lang = lang;
  document.title = t[0];
  ["title","validate","pretty","compact","input","output","copy"].forEach((id,i) => $(id).textContent = t[i]);
  $("sort").textContent = ({zh:"依鍵名排序",ja:"キー順に整列",ko:"키 정렬"})[lang.split("-")[0]] || "Sort keys";
  const source = $("source"), result = $("result"), status = $("status");
  const encoder = new TextEncoder();
  const bytes = text => encoder.encode(text).length;
  const limit = 1024 * 1024;
  function reset() {
    status.className = "";
    status.textContent = !$("lines").hidden ? lineLabels[3] : panel.hidden ? t[7] : b[15];
    result.value = "";
    $("copy").disabled = true;
    $("size").textContent = "";
    $("count").textContent = bytes(source.value) + " B";
  }
  const tokens = /"(?:[^"\\]|\\.)*"|[\[\]{},:]|[^\s"\[\]{},:]+/g;
  const batchLabels = {
    zh:["批次取欄","輸入格式","JSON 陣列","新增欄位","輸出欄名","移除欄位","產生步驟","擷取","欄名不可空白或重複","請輸入 JSON 陣列","批次輸入與輸出各限 256 KiB","步驟超過 4096 位元組","列","欄","已產生轉換步驟","空白路徑代表整筆資料"],
    en:["Batch extract","Source format","JSON array","Add field","Field name","Remove field","Generate steps","Extract","Field names must be unique and nonblank","Expected a JSON array","Batch input and output are limited to 256 KiB each","Steps exceed 4096 bytes","Row","Field","Steps generated","Leave the path blank for the entire row"],
    ja:["一括抽出","入力形式","JSON 配列","列を追加","出力列名","列を削除","手順を生成","抽出","列名は空白や重複にできません","JSON 配列を入力してください","一括入出力は各 256 KiB まで","手順は 4096 バイトまで","行","列","手順を生成しました","空のパスは行全体を示します"],
    ko:["일괄 추출","입력 형식","JSON 배열","필드 추가","필드 이름","필드 삭제","단계 생성","추출","이름은 비어 있거나 중복될 수 없습니다","JSON 배열을 입력하세요","일괄 입출력은 각각 256 KiB까지입니다","단계는 4096바이트까지입니다","행","필드","단계를 생성했습니다","경로가 비어 있으면 행 전체를 선택합니다"]
  };
  const b = batchLabels[lang.split("-")[0]] || batchLabels.en;
  const fields = $("fields"), panel = $("projection");
  $("rows-label").textContent=({
    zh:"陣列路徑（選填）",ja:"配列のパス（任意）",ko:"배열 경로(선택)"
  })[lang.split("-")[0]] || "Array path (optional)";
  $("batch").textContent=b[0];
  $("format").setAttribute("aria-label",b[1]);
  $("format").options[0].textContent=b[2];
  $("add").textContent="+ "+b[3];
  $("field-name").textContent=b[4];
  $("steps").textContent=b[6];
  $("project").textContent=b[7];
  function updateFields() {
    const n=fields.childElementCount;
    $("add").disabled=n===16;
    $("field-count").textContent=n+" / 16";
    for (const [i,row] of Array.from(fields.children).entries()) {
      const [name,path,remove]=row.children;
      remove.disabled=n===1;
      for (const [control,label] of [[name,b[4]],[path,"JSON Pointer"],[remove,b[5]]])
        control.setAttribute("aria-label",label+" "+(i+1));
    }
    reset();
  }
  function addField() {
    if (fields.childElementCount>=16) return;
    const row=document.createElement("div"), name=document.createElement("input");
    row.className="field";
    name.spellcheck=false;
    name.autocapitalize="off";
    const path=name.cloneNode(), remove=document.createElement("button");
    name.placeholder=b[4];
    path.placeholder="/user/name";
    path.title=b[15];
    remove.type="button";
    remove.textContent="×";
    remove.title=b[5];
    remove.onclick=()=>{
      const next=row.nextElementSibling || row.previousElementSibling;
      if (!next) return;
      row.remove();
      updateFields();
      next.firstElementChild.focus();
    };
    row.append(name,path,remove);
    fields.append(row);
    updateFields();
    name.focus();
  }
  $("add").onclick=addField;
  const lineLabels=({
    zh:["驗證 JSONL","轉為陣列","陣列轉 JSONL","每行一筆 JSON，略過空白行","筆"],
    ja:["JSONL 検証","配列に変換","配列から JSONL","空行を除き、1 行に 1 件の JSON","件"],
    ko:["JSONL 검증","배열로 변환","배열을 JSONL로","한 줄에 JSON 하나씩, 빈 줄 제외","개"]
  })[lang.split("-")[0]] || ["Validate JSONL","To array","Array to JSONL","One JSON value per line, skipping blank lines","records"];
  for (const [i,mode] of ["validate-jsonl","from-jsonl","to-jsonl"].entries()) {
    $(mode).textContent=lineLabels[i];
    $(mode).onclick=()=>run(mode);
  }
  for (const id of ["batch","jsonl"]) $(id).onclick=()=>{
    const show=$(id).getAttribute("aria-expanded")!=="true";
    panel.hidden=!(id==="batch" && show);
    $("lines").hidden=!(id==="jsonl" && show);
    $("extract").hidden=show;
    $("batch").setAttribute("aria-expanded",String(!panel.hidden));
    $("jsonl").setAttribute("aria-expanded",String(!$("lines").hidden));
    reset();
    if (!show) $("pointer").focus();
    else if (id==="batch" && !fields.childElementCount) addField();
    else if (id==="jsonl") $("validate-jsonl").focus();
    else fields.firstElementChild.firstElementChild.focus();
  };
  panel.oninput=reset;
  panel.onsubmit=event=>{ event.preventDefault(); run("project"); };
  $("steps").onclick=()=>run("steps");

  // 用一次詞元掃描取得每個直接子項的位置。保留原始數字、字串與物件順序。
  function* children(value) {
    const array=value[0]==="[", iter=value.matchAll(tokens);
    iter.next();
    let index=0;
    for (let match of iter) {
      if (match[0]==="]" || match[0]==="}") break;
      if (match[0]===",") continue;
      const name=array ? String(index++) : JSON.parse(match[0]);
      if (!array) {
        iter.next();
        match=iter.next().value;
      }
      const start=match.index;
      let depth=0;
      for (;;) {
        if (match[0]==="[" || match[0]==="{") depth++;
        if (match[0]==="]" || match[0]==="}") depth--;
        if (!depth) break;
        match=iter.next().value;
      }
      yield [name,value.slice(start,match.index+match[0].length)];
    }
  }
  function parsePath(pointer) {
    if (bytes(pointer)>256 || (pointer && !pointer.startsWith("/")) ||
        /~(?![01])/.test(pointer) || pointer.split("/").length>33) throw Error(pt[1]);
    return pointer.split("/").slice(1).map(part=>part.replaceAll("~1","/").replaceAll("~0","~"));
  }
  function selectValue(value, path) {
    for (const key of path) {
      const array = value[0]==="[";
      if (!array && value[0]!=="{") throw Error(pt[2]);
      if (array && !/^(0|[1-9][0-9]*)$/.test(key)) throw Error(pt[4]);
      let found;
      for (const [name,raw] of children(value)) {
        if (name!==key) continue;
        if (found!==undefined) throw Error(pt[3]);
        found=raw;
        if (array) break;
      }
      if (found===undefined) throw Error(pt[2]);
      value=found;
    }
    return value;
  }
  function project(text,stepsOnly) {
    const from=$("format").value, names=new Set(), plan=[], columns=[];
    for (const row of fields.children) {
      const [label,path]=row.children;
      const name=label.value, pointer=path.value;
      if (name.length>4096) { label.focus(); throw Error(b[11]); }
      if (!name.trim() || names.has(name)) { label.focus(); throw Error(b[8]); }
      names.add(name);
      columns.push({name,pointer});
      try { plan.push([JSON.stringify(name)+":",parsePath(pointer)]); }
      catch (error) { path.focus(); throw error; }
    }
    const rows_pointer=$("rows-pointer").value;
    let path;
    try { path=parsePath(rows_pointer); }
    catch (error) { $("rows-pointer").focus(); throw error; }
    const steps=JSON.stringify([{op:"project",from,rows_pointer:rows_pointer||undefined,fields:columns}]);
    if (bytes(steps)>4096) throw Error(b[11]);
    if (stepsOnly) return steps;
    const max=256*1024;
    if (bytes(text)>max) throw Error(b[10]);
    let output="[", count=0;
    function append(raw,line) {
      output+=count++ ? ",{" : "{";
      for (const [i,[prefix,path]] of plan.entries()) {
        try { output+=(i?",":"")+prefix+selectValue(raw,path); }
        catch (error) { throw Error(b[12]+" "+line+" · "+b[13]+" "+(i+1)+" · "+error.message); }
        if (output.length>max) throw Error(b[10]);
      }
      output+="}";
    }
    function expand(documentText) {
      const array=selectValue(documentText,path);
      if (array[0]!=="[") throw Error(b[9]);
      for (const [index,raw] of children(array)) append(raw,Number(index)+1);
    }
    if (from==="array") {
      JSON.parse(text);
      expand(text.trim());
    } else {
      for (const [index,line] of text.split("\n").entries()) {
        if (/^[ \t\r]*$/.test(line)) continue;
        try { JSON.parse(line); }
        catch { throw Error(b[12]+" "+(index+1)+" · "+t[14]); }
        if (!path.length) append(line.trim(),index+1);
        else {
          try { expand(line.trim()); }
          catch (error) { throw Error("JSONL "+(index+1)+" · "+error.message); }
        }
      }
    }
    output+="]";
    if (bytes(output)>max) throw Error(b[10]);
    return output;
  }
  // 只以解析器驗證語法。直接保留每個詞元，避免轉換 JavaScript 數值。
  // 已檢查深度及語法。只解碼鍵名用於比較，保留原始詞元和重複欄位。
  function sortedDocument(text) {
    const iter=text.matchAll(tokens);
    const next=()=>iter.next().value[0];
    function value(token) {
      if (token!=="{" && token!=="[") return token;
      const object=token==="{", end=object?"}":"]";
      const items=[];
      for (let part=next();part!==end;part=next()) {
        if (part===",") continue;
        if (!object) {
          items.push(value(part));
          continue;
        }
        const name=JSON.parse(part);
        if (/[\uD800-\uDFFF]/u.test(name)) throw new SyntaxError("Unicode");
        next();
        items.push({name,raw:part+":"+value(next())});
      }
      if (!object) return "["+items.join(",")+"]";
      items.sort((a,b)=>a.name<b.name?-1:a.name>b.name?1:0);
      return "{"+items.map(item=>item.raw).join(",")+"}";
    }
    return value(next());
  }
  function format(text,mode,base=0) {
    JSON.parse(text);
    let depth = base, last = "", output = "";
    const lines=mode==="to-jsonl";
    if (lines && !text.trimStart().startsWith("[")) throw Error(b[9]);
    const pretty = mode === "pretty";
    for (const [token] of text.matchAll(tokens)) {
      const closing = token === "]" || token === "}";
      const opening = last === "[" || last === "{";
      if (closing) depth--;
      if (pretty) {
        if (last === ":") output += " ";
        else if (last === "," || opening !== closing) output += "\n" + "  ".repeat(depth);
      }
      if ((token === "[" || token === "{") && ++depth > 128) throw Error(t[13]);
      if (lines) {
        if (depth && !(depth===1 && token==="[")) output += depth===1 && token==="," ? "\n" : token;
      } else if (mode === "compact" || pretty) output += token;
      if (output.length > 4 * limit) throw Error(t[12]);
      last = token;
    }
    if (mode === "sort") return format(sortedDocument(text),"pretty");
    if (mode === "select" || mode === "keys") {
      const value=selectValue(text.trim(),parsePath($("pointer").value));
      if (mode==="select") return value;
      const array=value[0]==="[";
      if (!array && value[0]!=="{") throw Error(keysLabel[1]);
      // 保留重複鍵及數字型欄位的原始順序，不從解析後的物件列舉。
      return JSON.stringify(Array.from(children(value),([key])=>array?Number(key):key));
    }
    return output;
  }
  function readLines(text,merge) {
    let output="", count=0, index=0;
    for (const [line] of text.matchAll(/[^\n]*\n|[^\n]+$/g)) {
      index++;
      if (/^[ \t\r\n]*$/.test(line)) continue;
      try {
        const item=format(line,merge?"compact":"validate",merge?1:0);
        if (merge) output+=(count?",":"")+item;
        count++;
      } catch (error) {
        throw Error("JSONL "+index+" · "+(error instanceof SyntaxError?t[14]:error.message));
      }
    }
    status.textContent="JSONL ✓ · "+count+" "+lineLabels[4];
    return merge?"["+output+"]":"";
  }
  function run(mode) {
    reset();
    try {
      if (bytes(source.value)>limit) throw Error(t[11]);
      const reading=mode==="from-jsonl" || mode==="validate-jsonl";
      const output = reading ? readLines(source.value,mode==="from-jsonl") : mode==="project" || mode==="steps" ? project(source.value,mode==="steps") : format(source.value,mode);
      const length = bytes(output);
      if (length > 4 * limit) throw Error(t[12]);
      if (!reading) status.textContent = mode === "steps" ? b[14] : mode === "project" || mode === "select" || mode === "keys" ? pt[5] : t[8];
      if (mode !== "validate" && mode !== "validate-jsonl") {
        result.wrap = mode==="project" || mode==="steps" || mode==="keys" ? "soft" : "off";
        result.value = output;
        $("size").textContent = length + " B";
        $("copy").disabled = false;
      }
    } catch (error) {
      status.className = "invalid";
      status.textContent = error instanceof SyntaxError ? t[14] + " · " + error.message : error.message;
    }
  }
  for (const mode of ["validate","compact","pretty","sort"]) $(mode).onclick = () => run(mode);
  $("keys").textContent=keysLabel[0];
  $("keys").onclick=()=>run("keys");
  $("select").textContent = pt[0];
  $("extract").onsubmit = event => { event.preventDefault(); run("select"); };
  $("pointer").oninput = reset;
  source.oninput = reset;
  source.onkeydown = event => {
    if (!event.isComposing && event.key === "Enter" && (event.metaKey || event.ctrlKey)) {
      event.preventDefault();
      run(!$("lines").hidden ? "validate-jsonl" : panel.hidden ? "pretty" : "project");
    }
  };
  $("copy").onclick = async () => {
    const text = result.value;
    if (!text) return;
    try {
      await navigator.clipboard.writeText(text);
      if (result.value === text) status.textContent = t[9];
    } catch {
      if (result.value !== text) return;
      result.focus();
      result.select();
      status.textContent = document.execCommand("copy") ? t[9] : t[10];
    }
  };
  reset();
})();
