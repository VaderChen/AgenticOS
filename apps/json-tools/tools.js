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
  $("summary").textContent = ({zh:"結構摘要",ja:"構造の概要",ko:"구조 요약"})[lang.split("-")[0]] || "Summary";
  $("flatten").textContent = ({zh:"展開路徑",ja:"パス展開",ko:"경로 펼치기"})[lang.split("-")[0]] || "Flatten paths";
  $("duplicates").textContent = ({zh:"找重複鍵",ja:"重複キー",ko:"중복 키"})[lang.split("-")[0]] || "Duplicate keys";
  $("sort").textContent = ({zh:"依鍵名排序",ja:"キー順に整列",ko:"키 정렬"})[lang.split("-")[0]] || "Sort keys";
  const source = $("source"), result = $("result"), status = $("status");
  const encoder = new TextEncoder();
  const bytes = text => encoder.encode(text).length;
  const limit = 1024 * 1024;
  const d = ({
    zh:["比對","目標","產生差異","貼上兩份 JSON，按 Ctrl 或 ⌘ + Enter 比對","操作數","兩份 JSON 相同","物件有重複鍵","差異超過 4096 筆"],
    ja:["比較","変更後","差分を生成","JSON を 2 件入力し Ctrl または ⌘ + Enter で比較","操作数","差分なし","キーが重複しています","差分は 4096 件までです"],
    ko:["비교","대상","차이 생성","JSON 두 개를 입력하고 Ctrl 또는 ⌘ + Enter로 비교","작업 수","차이 없음","중복 키가 있습니다","차이가 4096개를 초과했습니다"]
  })[lang.split("-")[0]] || ["Compare","Target","Generate patch","Paste two documents and press Ctrl or ⌘ + Enter","Operations","No changes","Duplicate object key","More than 4096 changes"];
  const target=$("target");
  const a=({
    zh:["套用","預覽結果","預覽差異","貼上原文與 JSON Patch，按 Ctrl 或 ⌘ + Enter 預覽","操作或路徑錯誤","差異限 4 MiB","複製資料量過大","指定值與目前值不符"],
    ja:["適用","結果を表示","差分を確認","入力と JSON Patch を貼り付けて Ctrl または ⌘ + Enter","操作またはパスが無効です","パッチは 4 MiB までです","コピーするデータが多すぎます","指定値が現在の値と異なります"],
    ko:["적용","결과 보기","변경 미리보기","원문과 JSON Patch를 붙여 넣고 Ctrl 또는 ⌘ + Enter","작업 또는 경로 오류","패치 제한은 4 MiB입니다","복사할 데이터가 너무 많습니다","지정 값이 현재 값과 다릅니다"]
  })[lang.split("-")[0]] || ["Apply","Show result","Preview patch","Paste source and JSON Patch, then press Ctrl or ⌘ + Enter","Invalid operation or path","Patch exceeds 4 MiB","Too much data to copy","Test value does not match"];
  const direction=$("direction");
  direction.options[0].textContent=d[0];
  direction.options[1].textContent=a[0];
  const mergeLabels=({
    zh:["合併","合併內容","欄位值 null 會刪除該欄，陣列會整組替換"],
    ja:["マージ","変更内容","null の項目は削除し、配列は全体を置き換えます"],
    ko:["병합","변경 내용","null 필드는 삭제하고 배열은 전체를 교체합니다"]
  })[lang.split("-")[0]] || ["Merge","Merge patch","Null fields are removed. Arrays are replaced in full."];
  $("compare").textContent=d[0]+" / "+mergeLabels[0];
  direction.options[2].textContent=mergeLabels[0];
  direction.setAttribute("aria-label",[d[0],a[0],mergeLabels[0]].join(" / "));
  const drafts={diff:"",apply:"",merge:""};
  let current="diff",customPatch=false;
  function updateMode() {
    $("target-label").textContent=current==="merge" ? mergeLabels[1] : current==="apply" ? "JSON Patch" : d[1];
    $("output").textContent=!$("target-panel").hidden && current==="diff" ? "JSON Patch" : t[5];
    $("generate").textContent=current==="diff" ? d[2] : a[1];
    reset();
  }
  direction.onchange=()=>{
    drafts[current]=target.value;
    current=direction.value;
    target.value=drafts[current];
    updateMode();
  };
  $("preview").textContent=a[2];
  $("preview").onclick=()=>{
    drafts.apply=result.value;
    direction.value="apply";
    direction.onchange();
    run("patch");
  };
  $("target-label").textContent=d[1];
  target.oninput=()=>{ if (current==="apply") customPatch=target.value!==""; reset(); };
  $("generate").onclick=()=>run("patch");
  function reset() {
    profileData=null;
    $("profile-toggle").hidden=$("profile-view").hidden=$("profile-nav").hidden=true;
    $("profile-view").querySelector("tbody").replaceChildren();
    result.hidden=false;
    $("preview").hidden=true;
    status.className = "";
    $("target-count").textContent=bytes(target.value)+" B";
    status.textContent = !$("target-panel").hidden ? (current==="merge" ? mergeLabels[2] : current==="apply" ? a[3] : d[3]) : !$("lines").hidden ? lineLabels[3] : panel.hidden ? t[7] : b[15];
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
  const group=$("group-count"), groupLabels=({
    zh:["分組計數","欄名 count 已保留","分組欄位請使用純量"],
    ja:["グループ集計","count は予約名です","グループ列にはスカラー値が必要です"],
    ko:["그룹별 집계","count는 예약된 이름입니다","그룹 열에는 스칼라 값이 필요합니다"]
  })[lang.split("-")[0]]||["Group and count","The name count is reserved","Group fields must be scalar"];
  $("group-label").textContent=groupLabels[0];
  $("project").textContent=b[7];
  group.onchange=()=>{ $("project").textContent=group.checked?groupLabels[0]:b[7]; };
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
  $("summary-jsonl").textContent=({zh:"JSONL 摘要",ja:"JSONL 概要",ko:"JSONL 요약"})[lang.split("-")[0]] || "JSONL summary";
  const profileLabels=({
    zh:["欄位分析","每筆資料必須是物件","欄位總數超過 4096"],
    ja:["フィールド分析","各レコードはオブジェクトにしてください","フィールド数が 4096 を超えています"],
    ko:["필드 분석","각 레코드는 객체여야 합니다","필드 수가 4096개를 초과했습니다"]
  })[lang.split("-")[0]] || ["Field profile","Each record must be an object","More than 4096 fields"];
  $("profile").textContent=profileLabels[0];
  $("reverse").textContent=({zh:"反轉順序",ja:"逆順にする",ko:"역순 정렬"})[lang.split("-")[0]]||"Reverse order";
  $("unique").textContent=({zh:"資料去重",ja:"重複削除",ko:"중복 제거"})[lang.split("-")[0]]||"Remove duplicates";
  $("summary-jsonl").onclick=()=>run("summary-jsonl");
  for (const mode of ["duplicates","flatten","profile","unique","reverse"]) {
    const button=$(mode+"-jsonl");
    button.textContent="JSONL · "+$(mode).textContent;
    button.onclick=()=>run(mode+"-jsonl");
  }
  const lineLabels=({
    zh:["驗證 JSONL","轉為陣列","陣列轉 JSONL","每行一筆 JSON，略過空白行","筆"],
    ja:["JSONL 検証","配列に変換","配列から JSONL","空行を除き、1 行に 1 件の JSON","件"],
    ko:["JSONL 검증","배열로 변환","배열을 JSONL로","한 줄에 JSON 하나씩, 빈 줄 제외","개"]
  })[lang.split("-")[0]] || ["Validate JSONL","To array","Array to JSONL","One JSON value per line, skipping blank lines","records"];
  for (const [i,mode] of ["validate-jsonl","from-jsonl","to-jsonl"].entries()) {
    $(mode).textContent=lineLabels[i];
    $(mode).onclick=()=>run(mode);
  }
  for (const id of ["batch","jsonl","compare"]) $(id).onclick=()=>{
    const show=$(id).getAttribute("aria-expanded")!=="true";
    const comparing=id==="compare" && show;
    $("target-panel").hidden=$("generate").hidden=!comparing;
    $("compare").setAttribute("aria-expanded",String(comparing));
    document.querySelector("main").classList.toggle("comparing",comparing);
    panel.hidden=!(id==="batch" && show);
    $("lines").hidden=!(id==="jsonl" && show);
    $("extract").hidden=show;
    $("batch").setAttribute("aria-expanded",String(!panel.hidden));
    $("jsonl").setAttribute("aria-expanded",String(!$("lines").hidden));
    updateMode();
    if (!show) $($("lookup").value==="key"?"key":"pointer").focus();
    else if (comparing) (source.value ? target : source).focus();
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
    const counts=group.checked?new Map():null;
    const from=$("format").value, names=new Set(), plan=[], columns=[];
    for (const row of fields.children) {
      const [label,path]=row.children;
      const name=label.value, pointer=path.value;
      if (name.length>4096) { label.focus(); throw Error(b[11]); }
      if (counts && name==="count") { label.focus(); throw Error(groupLabels[1]); }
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
    const steps=JSON.stringify([{op:counts?"group_count":"project",from,rows_pointer:rows_pointer||undefined,fields:columns}]);
    if (bytes(steps)>4096) throw Error(b[11]);
    if (stepsOnly) return steps;
    const max=256*1024;
    if (bytes(text)>max) throw Error(b[10]);
    let output="[", used=2;
    function append(raw,line) {
      let key="{";
      for (const [i,[prefix,path]] of plan.entries()) {
        try {
          let value=selectValue(raw,path);
          if (counts) {
            if (value[0]==="{" || value[0]==="[") throw Error(groupLabels[2]);
            if (value[0]==='"') value=JSON.stringify(JSON.parse(value));
          }
          key+=(i?",":"")+prefix+value;
        } catch (error) { throw Error(b[12]+" "+line+" · "+b[13]+" "+(i+1)+" · "+error.message); }
        if (key.length>max) throw Error(b[10]);
      }
      if (counts) {
        if (!counts.has(key)) used+=key.length+10;
        counts.set(key,(counts.get(key)||0)+1);
      } else output+=(output.length>1?",":"")+key+"}";
      if (used>max || output.length>max) throw Error(b[10]);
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
    if (counts) for (const [key,n] of counts)
      output+=(output.length>1?",":"")+key+',"count":'+n+'}';
    output+="]";
    if (bytes(output)>max) throw Error(b[10]);
    return output;
  }
  // 只以解析器驗證語法。直接保留每個詞元，避免轉換 JavaScript 數值。
  // 已檢查深度及語法。只解碼鍵名用於比較，保留原始詞元和重複欄位。
  function sortedDocument(text,strict=false,tree=false) {
    const iter=text.matchAll(tokens);
    const next=()=>iter.next().value[0];
    function value(token) {
      if (strict && token[0]==='"' && /[\uD800-\uDFFF]/u.test(JSON.parse(token))) throw new SyntaxError("Unicode");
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
        const child=value(next());
        items.push({name,raw:tree ? child : part+":"+child});
      }
      if (!object) return tree ? items : "["+items.join(",")+"]";
      items.sort((a,b)=>a.name<b.name?-1:a.name>b.name?1:0);
      if (strict && items.some((item,i)=>i && items[i-1].name===item.name)) throw Error(d[6]);
      if (tree) return new Map(items.map(item=>[item.name,item.raw]));
      return "{"+items.map(item=>item.raw).join(",")+"}";
    }
    return value(next());
  }
  // 先完成語法及深度檢查，逐個物件追蹤解碼後的鍵名。座標按 Unicode 碼位計算。
  function pathRows() {
    const rows=[];
    let size=2;
    return {
      append(row) {
        size+=bytes(row)+2;
        if(size>4*limit)throw Error(t[12]);
        rows.push(row);
      },
      finish:()=>rows.length?"[\n"+rows.join(",\n")+"\n]":"[]"
    };
  }
  function appendPaths(text,flatten,report,sourceLine=0,search=null) {
    // 命中容器時從起點掃到對應括號，保留空白、重複鍵及原始數字。
    const cursor=search===null?null:new RegExp(tokens);
    function rawValue(item) {
      if(item[0]!=="[" && item[0]!=="{")return item[0];
      cursor.lastIndex=item.index+1;
      let depth=1;
      while(depth){
        const token=cursor.exec(text)[0];
        if(token==="[" || token==="{")depth++;
        else if(token==="]" || token==="}")depth--;
      }
      return text.slice(item.index,cursor.lastIndex);
    }
    const iter=text.matchAll(tokens), next=()=>iter.next().value;
    const path=[];
    let line=sourceLine||1,column=1,offset=0;
    const prefix=sourceLine?'"line":'+sourceLine+',':"";
    function leaf(raw) {
      const pointer=path.length?"/"+path.join("/"):"";
      report.append(`{${prefix}"pointer":${JSON.stringify(pointer)},"value":${raw}}`);
    }
    function value(token) {
      if(token!=="{" && token!=="["){
        if(flatten)leaf(token);
        return;
      }
      const object=token==="{", end=object?"}":"]", seen=flatten||cursor?null:new Map();
      let index=0;
      for(let item=next();item[0]!==end;item=next()){
        if(item[0]===",")continue;
        index++;
        if(object){
          if(seen)for(const c of text.slice(offset,item.index)){
            if(c==="\n"){line++;column=1;} else column++;
          }
          offset=item.index;
          const key=JSON.parse(item[0]);
          if(/[\uD800-\uDFFF]/u.test(key))throw new SyntaxError("Unicode");
          path.push(key.replaceAll("~","~0").replaceAll("/","~1"));
          if(seen){
            if(seen.has(key)){
              const [first_line,first_column]=seen.get(key);
              report.append(JSON.stringify({pointer:"/"+path.join("/"),first_line,first_column,line,column}));
            }else seen.set(key,[line,column]);
          }
          next();
          item=next();
          if(key===search)leaf(rawValue(item));
        }else path.push(String(index-1));
        value(item[0]);
        path.pop();
      }
      if(flatten && !index)leaf(token+end);
    }
    value(next()[0]);
  }
  function emptySummary() {
    return {arrays:0,booleans:0,keys:0,max_depth:0,nulls:0,numbers:0,objects:0,records:undefined,strings:0,values:0};
  }
  let profileData=null, pageIndex=0;
  const pageSize=100, profileView=$("profile-view");
  const captions=({
    zh:["欄名","缺欄","型別與筆數","上一頁","下一頁"],ja:["フィールド","欠落","型と件数","前へ","次へ"],
    ko:["필드","누락","유형과 개수","이전","다음"]
  })[lang.split("-")[0]] || ["Field","Missing","Types and counts","Previous","Next"];
  const heading=profileView.querySelector("thead").insertRow();
  for(const title of [captions[0],captions[1],"null",captions[2]]){
    const th=document.createElement("th");
    th.scope="col";
    th.textContent=title;
    heading.append(th);
  }
  function showProfile(table,index=0){
    result.hidden=table;
    profileView.hidden=!table;
    $("profile-toggle").hidden=false;
    $("profile-toggle").textContent=table?"JSON":profileLabels[0];
    $("profile-nav").hidden=!table || profileData.fields.length<=pageSize;
    if(!table)return;
    pageIndex=index;
    const body=profileView.querySelector("tbody"), start=index*pageSize;
    body.replaceChildren();
    for(const field of profileData.fields.slice(start,start+pageSize)){
      const row=body.insertRow();
      row.insertCell().textContent=JSON.stringify(field.name);
      row.insertCell().textContent=field.missing;
      row.insertCell().textContent=field.nulls;
      const types=["number","string","boolean","array","object"].filter(type=>field[type+"s"]);
      const cell=row.insertCell();
      cell.textContent=types.map(type=>type+" × "+field[type+"s"]).join(", ")||"—";
      if(types.length>1)cell.className="mixed";
    }
    profileView.scrollTop=0;
    $("prev").disabled=index===0;
    $("next").disabled=start+pageSize>=profileData.fields.length;
    $("page").textContent=(index+1)+" / "+Math.ceil(profileData.fields.length/pageSize);
  }
  $("prev").setAttribute("aria-label",captions[3]);
  $("next").setAttribute("aria-label",captions[4]);
  $("prev").onclick=()=>showProfile(true,pageIndex-1);
  $("next").onclick=()=>showProfile(true,pageIndex+1);
  $("profile-toggle").onclick=()=>showProfile(profileView.hidden,pageIndex);
  function fieldProfile() {
    const fields=new Map();
    let records=0;
    return {
      add(record) {
        if(record[0]!=="{")throw Error(profileLabels[1]);
        records++;
        for(const [name,raw] of children(record)){
          if(/[\uD800-\uDFFF]/u.test(name))throw Error(t[14]);
          let field=fields.get(name);
          if(!field){
            if(fields.size>=4096)throw Error(profileLabels[2]);
            field={name,missing:0,nulls:0,booleans:0,numbers:0,strings:0,arrays:0,objects:0};
            fields.set(name,field);
          }
          if(field.last===records)throw Error(d[6]);
          field.last=records;
          switch(raw[0]){
            case "n": field.nulls++; break;
            case "t": case "f": field.booleans++; break;
            case '"': field.strings++; break;
            case "[": field.arrays++; break;
            case "{": field.objects++; break;
            default: field.numbers++;
          }
        }
      },
      finish(){
        const rows=[];
        for(const field of fields.values()){
          field.missing=records-field.nulls-field.booleans-field.numbers-field.strings-field.arrays-field.objects;
          field.last=undefined;
          rows.push(JSON.stringify(field));
        }
        return '{"records":'+records+',"fields":['+(rows.length?"\n":"")+rows.join(",\n")+"\n]}";
      }
    };
  }
  const jsoncLabels=({
    zh:["移除註解和尾端逗號","區塊註解未結束"],
    ja:["コメントと末尾のカンマを削除","ブロックコメントが閉じていません"],
    ko:["주석과 후행 쉼표 제거","블록 주석이 닫히지 않았습니다"]
  })[lang.split("-")[0]]||["Remove comments and trailing commas","Unclosed block comment"];
  $("from-jsonc").title=jsoncLabels[0];
  function stripComments(text){
    const data=text.replace(/^\uFEFF/,"").split("");
    let quoted=false, comma=-1, previous="";
    for(let i=0;i<data.length;i++){
      const c=data[i];
      if(quoted){
        if(c==="\\")i++;
        else if(c==='"')quoted=false;
        continue;
      }
      if(c==="/"&&(data[i+1]==="/"||data[i+1]==="*")){
        const start=i, block=data[i+1]==="*";
        i+=2;
        if(block){
          while(i+1<data.length && !(data[i]==="*"&&data[i+1]==="/"))i++;
          if(i+1>=data.length)throw new SyntaxError(jsoncLabels[1]);
          i+=2;
        }else while(i<data.length&&!["\r","\n"].includes(data[i]))i++;
        for(let j=start;j<i;j++)if(data[j]!=="\r"&&data[j]!=="\n")data[j]=" ";
        i--;
        continue;
      }
      if(" \t\r\n".includes(c))continue;
      if(comma>=0&&(c==="]"||c==="}"))data[comma]=" ";
      comma=c===","&&!"[{,:".includes(previous)?i:-1;
      previous=c;
      quoted=c==='"';
    }
    return data.join("");
  }
  function format(text,mode,base=0,maxDepth=128,totals=null) {
    if(mode==="from-jsonc")return format(stripComments(text),"pretty");
    JSON.parse(text);
    let depth = base, last = "", output = "";
    const stats=mode==="summary" ? emptySummary() : totals;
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
      if ((token === "[" || token === "{") && ++depth > maxDepth) throw Error(t[13]);
      if (stats) {
        if (token === ":") {
          stats.keys++;
          stats.strings--;
          stats.values--;
        } else if (!closing && token !== ",") {
          stats.max_depth=Math.max(stats.max_depth,depth);
          stats.values++;
          switch(token[0]) {
            case "[": stats.arrays++; break;
            case "{": stats.objects++; break;
            case '"': stats.strings++; break;
            case "t": case "f": stats.booleans++; break;
            case "n": stats.nulls++; break;
            default: stats.numbers++;
          }
        }
      } else if (lines) {
        if (depth && !(depth===1 && token==="[")) output += depth===1 && token==="," ? "\n" : token;
      } else if (mode === "compact" || pretty) output += token;
      if (output.length > 4 * limit) throw Error(t[12]);
      last = token;
    }
    if (stats) return totals ? "" : JSON.stringify(stats);
    if(mode==="profile"){
      const value=text.trim();
      if(value[0]!=="[")throw Error(b[9]);
      const profile=fieldProfile();
      for(const [index,record] of children(value)){
        try { profile.add(record); }
        catch(error){throw Error("#"+(Number(index)+1)+" · "+error.message);}
      }
      return profile.finish();
    }
    if (mode === "duplicates" || mode === "flatten" || mode === "find-key") {
      const report=pathRows();
      appendPaths(text,mode==="flatten",report,0,mode==="find-key"?$("key").value:null);
      return report.finish();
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
  function reorder(text,lines,reverse) {
    const seen=new Set(), kept=[];
    let count=0, index=0;
    for(const line of (lines?text:format(text,"to-jsonl")).split("\n")){
      index++;
      if(/^[ \t\r]*$/.test(line))continue;
      try {
        const item=lines?format(line,"compact"):line;
        if(reverse) kept.push(item);
        else {
          const key=sortedDocument(item);
          if(!seen.has(key)){seen.add(key);kept.push(item);}
        }
        count++;
      } catch(error){
        throw Error("JSONL "+index+" · "+(error instanceof SyntaxError?t[14]:error.message));
      }
    }
    if(reverse) kept.reverse();
    status.textContent=reverse ? $("reverse").textContent+" · "+count : $("unique").textContent+" · "+count+" → "+kept.length;
    return lines?kept.join("\n"):"["+kept.join(",")+"]";
  }
  function readLines(text,mode) {
    const profile=mode==="profile-jsonl"?fieldProfile():null;
    const merge=mode==="from-jsonl", totals=mode==="summary-jsonl"?emptySummary():null;
    const report=mode==="duplicates-jsonl"||mode==="flatten-jsonl"?pathRows():null;
    let output="", count=0, index=0;
    for (const [line] of text.matchAll(/[^\n]*\n|[^\n]+$/g)) {
      index++;
      if (/^[ \t\r\n]*$/.test(line)) continue;
      try {
        const item=format(line,merge?"compact":"validate",merge?1:0,128,totals);
        if (merge) output+=(count?",":"")+item;
        if (profile) profile.add(line.trim());
        if (report) appendPaths(line,mode==="flatten-jsonl",report,index);
        count++;
      } catch (error) {
        throw Error("JSONL "+index+" · "+(error instanceof SyntaxError?t[14]:error.message));
      }
    }
    status.textContent="JSONL ✓ · "+count+" "+lineLabels[4];
    if(totals){
      totals.records=count;
      return JSON.stringify(totals);
    }
    if (profile) return profile.finish();
    if (report) return report.finish();
    return merge?"["+output+"]":"";
  }
  function patch() {
    const ops=[];
    let used=2;
    function emit(op,path,value) {
      if (ops.length>=4096) throw Error(d[7]);
      const line='{"op":"'+op+'","path":'+JSON.stringify(path)+(value===undefined ? "" : ',"value":'+value)+'}';
      used+=bytes(line)+(ops.length ? 2 : 0);
      if (used>4*limit) throw Error(t[12]);
      ops.push(line);
    }
    function walk(a,b,path) {
      if (a===b) return;
      if (a[0]==="{" && b[0]==="{") {
        const left=new Map(children(a)), right=new Map(children(b));
        for (const key of Array.from(new Set([...left.keys(),...right.keys()])).sort()) {
          const sub=path+"/"+key.replaceAll("~","~0").replaceAll("/","~1");
          if (!left.has(key)) emit("add",sub,right.get(key));
          else if (!right.has(key)) emit("remove",sub);
          else walk(left.get(key),right.get(key),sub);
        }
      } else if (a[0]==="[" && b[0]==="[") {
        const left=Array.from(children(a),entry=>entry[1]);
        let i=0;
        for (const [,item] of children(b)) {
          if (i<left.length) walk(left[i],item,path+"/"+i);
          else emit("add",path+"/"+i,item);
          i++;
        }
        for (let j=left.length-1;j>=i;j--) emit("remove",path+"/"+j);
      } else if (!(a[0]==='"' && b[0]==='"' && JSON.parse(a)===JSON.parse(b))) emit("replace",path,b);
    }
    function prepare(field,label) {
      try {
        if (bytes(field.value)>limit) throw Error(t[11]);
        format(field.value,"validate");
        return sortedDocument(field.value,true);
      } catch (e) {
        field.focus();
        throw Error(label+" · "+e.message);
      }
    }
    walk(prepare(source,t[4]),prepare(target,d[1]),"");
    status.textContent=ops.length ? d[4]+" · "+ops.length : d[5];
    return "["+ops.join(",\n")+"]";
  }
  function writeTree(node) {
    if (typeof node==="string") return node;
    if (Array.isArray(node)) return "["+node.map(writeTree).join(",")+"]";
    return "{"+Array.from(node.keys()).sort().map(key=>JSON.stringify(key)+":"+writeTree(node.get(key))).join(",")+"}";
  }
  function mergePatch() {
    if (bytes(target.value)>limit) throw Error(t[11]);
    function read(text) {
      format(text,"validate");
      return sortedDocument(text,true,true);
    }
    function merge(base,changes) {
      if (!(changes instanceof Map)) return changes;
      const fields=base instanceof Map ? base : new Map();
      for (const [key,value] of changes) {
        if (value==="null") fields.delete(key);
        else fields.set(key,merge(fields.get(key),value));
      }
      return fields;
    }
    const output=writeTree(merge(read(source.value),read(target.value)));
    status.textContent=t[8];
    return output;
  }
  const compareActions={diff:patch,apply:applyPatch,merge:mergePatch};
  function applyPatch() {
    if (bytes(target.value)>4*limit) throw Error(a[5]);
    format(source.value,"validate");
    format(target.value,"validate",0,130);
    let root=sortedDocument(source.value,true,true);
    const changes=target.value.trim();
    if (changes[0]!=="[") throw Error(a[4]);
    function check(ok) { if (!ok) throw Error(a[4]); }
    function string(raw) {
      check(typeof raw==="string" && raw[0]==='"');
      return JSON.parse(raw);
    }
    function depth(node,n) {
      if (typeof node==="string") return;
      if (n>=128) throw Error(t[13]);
      for (const v of node.values()) depth(v,n+1);
    }
    let budget=16*limit;
    function charge(cost) {
      budget-=cost;
      if (budget<0) throw Error(a[6]);
    }
    function duplicate(node) {
      charge(64);
      if (typeof node==="string") {
        charge(bytes(node));
        return node;
      }
      if (Array.isArray(node)) return node.map(duplicate);
      const copy=new Map();
      for (const [key,value] of node) {
        charge(bytes(key));
        copy.set(key,duplicate(value));
      }
      return copy;
    }
    function pathOf(raw) {
      const path=string(raw);
      if (path==="") return [];
      check(path.startsWith("/") && !/~(?![01])/.test(path));
      const parts=path.slice(1).split("/",129);
      check(parts.length<=128);
      return parts.map(key=>key.replaceAll("~1","/").replaceAll("~0","~"));
    }
    function index(node,key,add=false) {
      check(Array.isArray(node));
      if (add && key==="-") return node.length;
      check(/^(0|[1-9][0-9]*)$/.test(key));
      const i=Number(key);
      check(i<node.length || (add && i===node.length));
      return i;
    }
    function at(parts) {
      let node=root;
      for (const key of parts) {
        if (node instanceof Map) {
          check(node.has(key));
          node=node.get(key);
        } else node=node[index(node,key)];
      }
      return node;
    }
    function remove(parts) {
      check(parts.length>0);
      const key=parts.at(-1), node=at(parts.slice(0,-1));
      if (!(node instanceof Map)) return node.splice(index(node,key),1)[0];
      check(node.has(key));
      const value=node.get(key);
      node.delete(key);
      return value;
    }
    // 比較有效數字與十進位位移，指數逐位相減以保留完整精度。
    function equalNumbers(x,y) {
      function split(raw) {
        const [base,exp=""]=raw.split(/[eE]/);
        const fraction=(base.split(".")[1]||"").length;
        const digits=base.replace("-","").replace(".","");
        let end=digits.length;
        while (end && digits[end-1]==="0") end--;
        return [digits.slice(0,end).replace(/^0+/,""),digits.length-end-fraction,exp];
      }
      function digit(exp,i) {
        const n=exp.charCodeAt(exp.length-1-i)-48;
        return n>=0 && n<=9 ? (exp[0]==="-" ? -n : n) : 0;
      }
      const [left,u,e]=split(x), [right,v,f]=split(y);
      if (left!==right) return false;
      if (!left) return true;
      if ((x[0]==="-")!==(y[0]==="-")) return false;
      let carry=u-v;
      for (let i=0;i<Math.max(e.length,f.length);i++) {
        carry+=digit(e,i)-digit(f,i);
        if (carry%10) return false;
        carry/=10;
      }
      return carry===0;
    }
    function equal(x,y) {
      if (x===y) return true;
      if (x instanceof Map) return y instanceof Map && x.size===y.size &&
        Array.from(x.keys()).every(k=>y.has(k) && equal(x.get(k),y.get(k)));
      if (Array.isArray(x)) return Array.isArray(y) && x.length===y.length &&
        x.every((item,i)=>equal(item,y[i]));
      if (typeof y!=="string") return false;
      if (x[0]==='"' && y[0]==='"') return string(x)===string(y);
      return /^[-0-9]/.test(x) && /^[-0-9]/.test(y) && equalNumbers(x,y);
    }
    function edit(step) {
      check(step instanceof Map);
      const op=string(step.get("op")), path=pathOf(step.get("path"));
      if (op==="test") {
        check(step.has("value"));
        if (!equal(at(path),step.get("value"))) throw Error(a[7]);
        return;
      }
      if (op==="remove") return remove(path);
      let value;
      if (op==="copy" || op==="move") {
        const from=pathOf(step.get("from"));
        if (op==="copy") value=duplicate(at(from));
        else {
          if (from.every((part,i)=>part===path[i])) {
            check(from.length===path.length);
            return at(from);
          }
          value=remove(from);
        }
      } else {
        check((op==="add" || op==="replace") && step.has("value"));
        value=step.get("value");
      }
      depth(value,path.length);
      if (!path.length) {
        root=value;
        return;
      }
      const key=path.at(-1), node=at(path.slice(0,-1)), add=op!=="replace";
      if (node instanceof Map) {
        check(add || node.has(key));
        node.set(key,value);
      } else {
        const i=index(node,key,add);
        if (add) node.splice(i,0,value);
        else node[i]=value;
      }
    }
    let count=0;
    for (const [,raw] of children(changes)) {
      if (++count>4096) throw Error(d[7]);
      try { edit(sortedDocument(raw,true,true)); }
      catch (err) { throw Error(d[4]+" "+count+" · "+err.message); }
    }
    status.textContent=d[4]+" · "+count;
    return writeTree(root);
  }
  function run(mode) {
    if (mode!=="patch" && !$("target-panel").hidden) $("compare").click();
    reset();
    try {
      if (bytes(source.value)>limit) throw Error(t[11]);
      const reading=mode.endsWith("-jsonl") && mode!=="to-jsonl";
      const reverse=mode==="reverse"||mode==="reverse-jsonl";
      const ordering=reverse||mode==="unique"||mode==="unique-jsonl";
      const output = ordering ? reorder(source.value,reading,reverse) : mode==="patch" ? compareActions[current]() : reading ? readLines(source.value,mode) : mode==="project" || mode==="steps" ? project(source.value,mode==="steps") : format(source.value,mode);
      const length = bytes(output);
      if (length > 4 * limit) throw Error(t[12]);
      if (!ordering && !reading && mode!=="patch") status.textContent = mode === "steps" ? b[14] : mode === "project" || mode === "select" || mode === "keys" || mode === "find-key" ? pt[5] : t[8];
      if (mode !== "validate" && mode !== "validate-jsonl") {
        result.wrap = mode==="project" || mode==="steps" || mode==="keys" || mode==="find-key" ? "soft" : "off";
        result.value = output;
        if(mode==="profile"||mode==="profile-jsonl"){
          profileData=JSON.parse(output);
          status.textContent=profileLabels[0]+" ✓ · "+profileData.records+" "+lineLabels[4];
          if(profileData.fields.length)showProfile(true);
        }
        $("preview").hidden=mode!=="patch" || current!=="diff" || customPatch;
        $("size").textContent = length + " B";
        $("copy").disabled = false;
      }
    } catch (error) {
      status.className = "invalid";
      status.textContent = error instanceof SyntaxError ? t[14] + " · " + error.message : error.message;
    }
  }
  for (const mode of ["validate","compact","pretty","sort","from-jsonc","duplicates","flatten","summary","profile","unique","reverse"]) $(mode).onclick = () => run(mode);
  $("keys").textContent=keysLabel[0];
  $("keys").onclick=()=>run("keys");
  const searchLabels=({
    zh:["搜尋鍵名","搜尋","查詢方式"],ja:["キー検索","検索","検索方法"],ko:["키 검색","검색","검색 방법"]
  })[lang.split("-")[0]] || ["Find key","Search","Lookup mode"];
  $("lookup").setAttribute("aria-label",searchLabels[2]);
  $("lookup").options[1].textContent=searchLabels[0];
  $("pointer").setAttribute("aria-label","JSON Pointer");
  $("key").setAttribute("aria-label",searchLabels[0]);
  $("select").textContent = pt[0];
  $("lookup").onchange=()=>{
    const search=$("lookup").value==="key";
    $("keys").hidden=$("pointer").hidden=search;
    $("key").hidden=!search;
    $("select").textContent=search?searchLabels[1]:pt[0];
    reset();
    $(search?"key":"pointer").focus();
  };
  $("key").oninput=reset;
  $("extract").onsubmit = event => { event.preventDefault(); run($("lookup").value==="key"?"find-key":"select"); };
  $("pointer").oninput = reset;
  source.oninput = reset;
  target.onkeydown = source.onkeydown = event => {
    if (!event.isComposing && event.key === "Enter" && (event.metaKey || event.ctrlKey)) {
      event.preventDefault();
      run(!$("target-panel").hidden ? "patch" : !$("lines").hidden ? "validate-jsonl" : panel.hidden ? "pretty" : "project");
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
      if(result.hidden)showProfile(false);
      result.focus();
      result.select();
      status.textContent = document.execCommand("copy") ? t[9] : t[10];
    }
  };
  reset();
})();
