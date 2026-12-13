"use strict";
(() => {
  const $=id=>document.getElementById(id), lang=navigator.language.split("-")[0];
  const translations={
    zh:["表格工具","清除","交換","執行","輸入","輸出","複製","預覽","轉換格式","行列轉置","移除重複列","貼上表格資料","首列也會處理。JSON 請使用二維字串陣列。Ctrl 或 ⌘ 加 Enter 執行。","格式錯誤，請檢查引號和欄數。","最多 256 KiB、32,768 格。","列","欄","已複製","已選取，請按 Ctrl 或 ⌘ 加 C。","僅預覽前 100 列、20 欄","操作","輸出超過 256 KiB，可複製結果。"],
    en:["Table Tools","Clear","Swap","Run","Input","Output","Copy","Preview","Convert","Transpose","Unique rows","Paste table data","Includes the first row. Use arrays of strings for JSON. Run with Ctrl or ⌘ + Enter.","Check quotes, field counts and input format.","Limit of 256 KiB and 32,768 cells.","rows","columns","Copied","Selected. Press Ctrl or ⌘ + C.","Preview limited to 100 rows and 20 columns","Action","Output exceeds 256 KiB. Copy it to continue."],
    ja:["表ツール","クリア","入れ替え","実行","入力","出力","コピー","プレビュー","変換","行列を転置","重複行を削除","表を貼り付け","先頭行も処理します。JSON は文字列の二次元配列です。Ctrl または ⌘ + Enter で実行。","引用符、列数と形式を確認してください。","上限は 256 KiB、32,768 セルです。","行","列","コピーしました","Ctrl または ⌘ + C でコピー。","先頭 100 行、20 列まで表示","操作","出力が 256 KiB を超えました。コピーできます。"],
    ko:["표 도구","지우기","바꾸기","실행","입력","출력","복사","미리보기","변환","행과 열 전환","중복 행 제거","표 붙여넣기","첫 행도 처리합니다. JSON은 문자열의 2차원 배열입니다. Ctrl 또는 ⌘ + Enter로 실행하세요.","따옴표와 열 수 및 형식을 확인하세요.","최대 256 KiB, 32,768셀입니다.","행","열","복사됨","Ctrl 또는 ⌘ + C로 복사하세요.","처음 100행과 20열만 표시","작업","출력이 256 KiB를 초과했습니다. 복사할 수 있습니다."]
  };
  const t=translations[lang]||translations.en;
  document.documentElement.lang=lang==="zh"?"zh-TW":translations[lang]?lang:"en";
  document.title=t[0];
  ["title","clear","swap","convert","input","output","copy","preview"].forEach((id,i)=>$(id).textContent=t[i]);
  const source=$("source"), result=$("result"), action=$("action"), from=$("from"), to=$("to");
  source.placeholder=t[11];
  $("hint").textContent=t[12];
  action.setAttribute("aria-label",t[20]);
  $("grid").setAttribute("aria-label",t[7]);
  ["convert","transpose","unique"].forEach((op,i)=>action.add(new Option(t[8+i],op)));
  const recordLabels=({
    zh:["JSON 物件列","首列為欄名。缺欄與 null 留空，匯出值皆為字串。","物件陣列輸出上限為 4 MiB。"],
    en:["JSON records","First row as keys. Missing and null become blank. Values export as strings.","JSON records output exceeds 4 MiB."],
    ja:["JSON オブジェクト配列","先頭行は列名。欠損値と null は空欄、出力値は文字列です。","出力が 4 MiB を超えました。"],
    ko:["JSON 객체 배열","첫 행은 열 이름입니다. 누락값과 null은 빈칸으로, 값은 문자열로 내보냅니다.","출력이 4 MiB를 초과했습니다."]
  })[lang]||["JSON records","First row as keys. Missing and null become blank. Values export as strings.","JSON records output exceeds 4 MiB."];
  for (const select of [from,to]) for(const f of ["csv","tsv","json","records"])select.add(new Option(f==="records"?recordLabels[0]:f.toUpperCase(),f));
  to.value="json";
  const q=({
    zh:["篩選與排序","首列為標題","篩選欄","全部","包含","等於","搜尋文字","排序欄","原順序","文字遞增","文字遞減","輸出欄","欄號從 1 開始，不可重複。輸出欄留空會保留全部欄位。","請檢查欄號，範圍為 1–","沒有符合的資料"],
    en:["Filter & sort","Header row","Filter column","All","Contains","Equals","Search text","Sort column","Original order","Text A–Z","Text Z–A","Output columns","Use distinct column numbers starting at 1. Leave output columns empty to keep all.","Use distinct columns in range 1–","No matching rows"],
    ja:["抽出と並べ替え","先頭行は見出し","抽出列","すべて","含む","等しい","検索文字","並べ替え列","元の順序","文字昇順","文字降順","出力列","列番号は 1 からです。重複は不可。空欄は全列を出力します。","重複のない列番号を指定してください。1–","一致する行がありません"],
    ko:["필터 및 정렬","첫 행은 제목","필터 열","전체","포함","일치","검색어","정렬 열","기존 순서","문자 오름차순","문자 내림차순","출력 열","열 번호는 1부터 시작합니다. 중복 없이 입력하고 전체 열은 비워 두세요.","중복 없이 열 번호를 입력하세요. 1–","일치하는 행 없음"]
  })[translations[lang]?lang:"en"];
  action.add(new Option(q[0],"query"));
  for(const [key,i] of [["heading",1],["filter",2],["sort",7],["columns",11]])$(key+"Label").textContent=q[i];
  ["all","contains","equals"].forEach((v,i)=>$("match").add(new Option(q[i+3],v)));
  ["none","asc","desc"].forEach((v,i)=>$("direction").add(new Option(q[i+8],v)));
  const comparisons={
    zh:["數值等於","大於","大於或等於","小於","小於或等於","介於（含）","數值","下限","上限","請輸入十進位數值","下限不能大於上限"],
    en:["Number equals","Greater than","At least","Less than","At most","Between (inclusive)","Number","Minimum","Maximum","Enter a decimal number","Minimum exceeds maximum"],
    ja:["数値が等しい","より大きい","以上","より小さい","以下","範囲内（両端含む）","数値","下限","上限","十進数を入力してください","下限が上限を超えています"],
    ko:["숫자 같음","초과","이상","미만","이하","범위 내 (양 끝 포함)","숫자","최솟값","최댓값","십진수를 입력하세요","최솟값이 최댓값보다 큽니다"]
  };
  const cmp=comparisons[lang]||comparisons.en;
  const testNumber={
    eq:order=>order===0,gt:order=>order>0,gte:order=>order>=0,
    lt:order=>order<0,lte:order=>order<=0,between:(order,upper)=>order>=0&&upper<=0
  };
  Object.keys(testNumber).forEach((v,i)=>$("match").add(new Option(cmp[i],v)));
  $("upper").placeholder=cmp[8];
  $("upper").setAttribute("aria-label",cmp[8]);
  const numericLabels=({zh:["數值遞增","數值遞減"],en:["Number ↑","Number ↓"],ja:["数値昇順","数値降順"],ko:["숫자 오름차순","숫자 내림차순"]})[lang]||["Number ↑","Number ↓"];
  ["numeric-asc","numeric-desc"].forEach((v,i)=>$("direction").add(new Option(numericLabels[i],v)));
  $("match").setAttribute("aria-label",q[2]);
  $("direction").setAttribute("aria-label",q[7]);
  const groupLabels={
    zh:["分組計數欄","依指定欄分組，最後一欄為筆數 count。排序與輸出使用分組後的欄號。"],
    en:["Group by & count","Groups use the listed columns followed by count. Sort and select by the new column numbers."],
    ja:["集計する列","指定列の後に件数 count が付きます。並べ替えと出力には集計後の列番号を使います。"],
    ko:["그룹별 개수","지정한 열 뒤에 개수 count가 추가됩니다. 정렬 및 출력에는 그룹화 후 열 번호를 사용하세요."]
  };
  const grouping=groupLabels[lang]||groupLabels.en;
  $("groupLabel").textContent=grouping[0];
  const sumLabels={
    zh:["加總欄","分組欄留空可統計全表。筆數 count 後依序列出各欄加總。略過空白，排序與輸出使用新欄號。","請檢查十進位數字，欄號 "],
    en:["Sum columns","Leave groups empty for overall totals. Sums follow count. Blanks are skipped. Sort and select using the new column numbers.","Check decimal values in column "],
    ja:["合計する列","集計する列を空欄にすると全体を集計します。空欄を除き、件数の後に合計を表示します。集計後の列番号を使います。","十進数を確認してください。列番号 "],
    ko:["합계 열","그룹 열이 비어 있으면 전체 합계를 구합니다. 빈칸은 건너뛰고 개수 뒤에 합계를 표시합니다. 새 열 번호를 사용하세요.","십진수를 확인하세요. 열 번호 "]
  };
  const totals=sumLabels[lang]||sumLabels.en;
  $("sumLabel").textContent=totals[0];
  let savedHeading=null;
  function queryMode(){
    const active=action.value==="query";
    const records=from.value==="records"||to.value==="records";
    const heading=$("heading");
    heading.disabled=records;
    if(records){
      if(savedHeading===null)savedHeading=heading.checked;
      heading.checked=true;
    }else if(savedHeading!==null){
      heading.checked=savedHeading;savedHeading=null;
    }
    $("options").hidden=!active;
    $("hint").textContent=!active?(records?recordLabels[1]:t[12]):$("sum").value.trim()?totals[1]:$("group").value.trim()?grouping[1]:q[12];
    const op=$("match").value, range=op==="between";
    $("field").disabled=$("term").disabled=op==="all";
    $("upper").hidden=$("upper").disabled=!range;
    $("term").placeholder=range?cmp[7]:testNumber[op]?cmp[6]:q[6];
    $("term").setAttribute("aria-label",$("term").placeholder);
    $("order").disabled=$("direction").value==="none";
  }
  // 以 Unicode 碼點比較，和命令列的 UTF-8 字串順序一致。
  function compare(a,b){
    let i=0;
    while(i<a.length&&i<b.length){
      const x=a.codePointAt(i),y=b.codePointAt(i);
      if(x!==y)return x-y;
      i+=x>65535?2:1;
    }
    return a.length-b.length;
  }
  // 保留任意長度的小數與整數，原始儲存格不轉成浮點數。
  function decimal(value){
    let start=0,end=value.length;
    while(start<end&&" \t\r\n".includes(value[start]))start++;
    while(end>start&&" \t\r\n".includes(value[end-1]))end--;
    const match=/^([+-]?)([0-9]*)(?:\.([0-9]*))?$/.exec(value.slice(start,end));
    if(!match||(!match[2]&&!match[3]))return null;
    const whole=match[2].replace(/^0+/,""), digits=match[3]||"";
    let last=digits.length;
    while(last&&digits[last-1]==="0")last--;
    const fraction=digits.slice(0,last);
    return {whole,fraction,sign:match[1]==="-"&&(whole||fraction)?-1:1};
  }
  function compareDecimal(a,b,direction){
    if(!a||!b)return Number(!a)-Number(!b);
    const magnitude=a.whole.length-b.whole.length||compare(a.whole,b.whole)||compare(a.fraction,b.fraction);
    return direction*(a.sign-b.sign||a.sign*magnitude);
  }
  // 整數與小數分開逐位累加，最後一次處理進位與借位。
  function accumulate(sum,value,col){
    if(!/[^ \t\r\n]/.test(value))return;
    const number=decimal(value);
    if(!number)throw Error(totals[2]+(col+1));
    const {whole,fraction,sign}=number;
    if(!sum.whole.length)sum.whole.push(0);
    for(let i=0;i<whole.length;i++)
      sum.whole[i]=(sum.whole[i]||0)+sign*Number(whole[whole.length-1-i]);
    for(let i=0;i<fraction.length;i++)
      sum.fraction[i]=(sum.fraction[i]||0)+sign*Number(fraction[i]);
  }
  function totalText({whole,fraction}){
    if(!whole.length)return "";
    const digits=fraction.reverse().concat(whole);
    const negative=digits.reduce((carry,d)=>Math.floor((carry+d)/10),0)<0;
    let carry=0;
    for(let i=0;i<digits.length;i++){
      const n=carry+(negative?-digits[i]:digits[i]);
      carry=Math.floor(n/10);
      digits[i]=n-10*carry;
    }
    const text=(carry?String(carry):"")+digits.reverse().join("");
    const split=text.length-fraction.length;
    const integer=text.slice(0,split).replace(/^0+/,"")||"0";
    let end=text.length;
    while(end>split&&text[end-1]==="0")end--;
    return (negative?"-":"")+integer+(end>split?"."+text.slice(split,end):"");
  }
  function query(data,width){
    const invalid=()=>{throw Error(q[13]+width);};
    function column(text){
      if(!/^\d+$/.test(text)||+text<1||+text>width)invalid();
      return +text-1;
    }
    function indices(id){
      const text=$(id).value.trim();
      if(!text)return null;
      const fields=text.split(",").map(n=>column(n.trim()));
      if(new Set(fields).size!==fields.length)invalid();
      return fields;
    }
    let header=$("heading").checked?data.shift():null;
    const match=$("match").value, direction=$("direction").value;
    if(match!=="all"){
      const col=column($("field").value), value=$("term").value;
      if(testNumber[match]){
        const lower=decimal(value), upper=match==="between"?decimal($("upper").value):null;
        if(!lower||(match==="between"&&!upper))throw Error(cmp[9]);
        if(upper&&compareDecimal(lower,upper,1)>0)throw Error(cmp[10]);
        data=data.filter(row=>{
          const n=decimal(row[col]);
          return n&&testNumber[match](compareDecimal(n,lower,1),upper&&compareDecimal(n,upper,1));
        });
      }else data=data.filter(row=>match==="equals"?row[col]===value:row[col].includes(value));
    }
    const keys=indices("group")||[], sums=indices("sum")||[];
    if(keys.length||sums.length){
      const groups=new Map(), project=row=>keys.map(i=>row[i]);
      function group(fields){
        const key=JSON.stringify(fields);
        if(!groups.has(key))groups.set(key,{fields,count:0,values:sums.map(()=>({whole:[],fraction:[]}))});
        return groups.get(key);
      }
      if(!keys.length)group([]);
      for(const row of data){
        const item=group(project(row));
        item.count++;
        sums.forEach((col,i)=>accumulate(item.values[i],row[col],col));
      }
      width=keys.length+1+sums.length;
      if((groups.size+Number(!!header))*width>32768)throw Error(t[14]);
      data=Array.from(groups.values(),({fields,count,values})=>[...fields,String(count),...values.map(totalText)]);
      if(header)header=[...project(header),"count",...sums.map(i=>"sum_"+(i+1))];
    }
    const selected=indices("columns");
    if(direction!=="none"){
      const col=column($("order").value), sign=direction.endsWith("desc")?-1:1;
      if(direction.startsWith("numeric-")){
        data=data.map(row=>({row,key:decimal(row[col])}))
          .sort((a,b)=>compareDecimal(a.key,b.key,sign)).map(item=>item.row);
      }else data.sort((a,b)=>sign*compare(a[col],b[col]));
    }
    if(header)data.unshift(header);
    return selected?data.map(row=>selected.map(i=>row[i])):data;
  }
  const encoder=new TextEncoder(), limit=256*1024;
  let original="", output=null, rows=null;
  function status(text,invalid=false){
    $("status").textContent=text;
    $("status").classList.toggle("invalid",invalid);
  }
  function reset(){
    queryMode();
    output=rows=null;
    result.value="";
    $("grid").hidden=true;
    document.querySelector("table").replaceChildren();
    result.hidden=false;
    $("preview").setAttribute("aria-pressed","false");
    $("export").disabled=$("copy").disabled=$("preview").disabled=true;
    $("swap").disabled=false;
    $("size").textContent="";
    $("count").textContent=encoder.encode(original).length+" B";
    status("");
  }
  // JSON.parse 只驗證語法，按原文讀取欄位可保留大整數、數字欄名順序與重複鍵。
  function readRecords(text){
    if(!Array.isArray(JSON.parse(text)))throw Error(t[13]);
    const tokens=text.matchAll(/"(?:[^"\\]|\\.)*"|[\[\]{},:]|[^\s"\[\]{},:]+/g);
    const next=()=>tokens.next().value;
    next();
    const names=[],columns=new Map(),data=[names];
    for(let token=next();token[0]!=="]";token=next()){
      if(token[0]===",")continue;
      if(token[0]!=="{")throw Error(t[13]);
      const row=[];
      for(let key=next();key[0]!=="}";key=next()){
        if(key[0]===",")continue;
        const name=JSON.parse(key[0]);
        if(!columns.has(name)){
          columns.set(name,names.length);
          names.push(name);
        }
        if(names.length*(data.length+1)>32768)throw Error(t[14]);
        const col=columns.get(name);
        if(row[col]!==undefined)throw Error(t[13]);
        next(); // 冒號
        let value=next(),depth=0;
        const start=value.index;
        for(;;){
          if(value[0]==="["||value[0]==="{")depth++;
          if(value[0]==="]"||value[0]==="}")depth--;
          if(!depth)break;
          value=next();
        }
        const raw=text.slice(start,value.index+value[0].length);
        row[col]=raw==="null"?"":raw.startsWith('"')?JSON.parse(raw):raw;
      }
      data.push(row);
    }
    if(names.length*data.length>32768)throw Error(t[14]);
    for(const row of data)for(let i=0;i<names.length;i++)row[i]??="";
    return data;
  }
  function writeRecords([names,...data]){
    if(new Set(names).size!==names.length||names.some(n=>!n.trim()))throw Error(t[13]);
    const keys=names.map(n=>JSON.stringify(n)+":");
    let bytes=2;
    const objects=data.map((row,i)=>{
      const text="{"+row.map((v,j)=>keys[j]+JSON.stringify(v)).join(",")+"}";
      bytes+=encoder.encode(text).length+Number(i>0);
      if(bytes>4*1024*1024)throw Error(recordLabels[2]);
      return text;
    });
    return "["+objects.join(",")+"]";
  }
  function parse(text,fmt){
    text=text.replace(/^\uFEFF/,"");
    if(fmt==="records")return readRecords(text);
    if(fmt==="json")return JSON.parse(text);
    const sep=fmt==="csv"?",":"\t", data=[];
    let i=0, cells=0;
    while(i<text.length){
      const row=[];
      for(;;){
        if(++cells>32768)throw Error(t[14]);
        let value="";
        if(text[i]==='"'){
          i++;
          for(;;){
            const end=text.indexOf('"',i);
            if(end<0)throw Error(t[13]);
            value+=text.slice(i,end);
            i=end+1;
            if(text[i]!=='"')break;
            value+='"'; i++;
          }
        }else{
          const start=i;
          while(i<text.length && text[i]!==sep && text[i]!=="\r" && text[i]!=="\n"){
            if(text[i]==='"')throw Error(t[13]);
            i++;
          }
          value=text.slice(start,i);
        }
        row.push(value);
        if(text[i]===sep){i++;continue;}
        if(text[i]==="\r"){i++;if(text[i]==="\n")i++;}
        else if(text[i]==="\n")i++;
        else if(i!==text.length)throw Error(t[13]);
        break;
      }
      data.push(row);
    }
    return data;
  }
  function serialize(data,fmt){
    if(fmt==="records")return writeRecords(data);
    if(fmt==="json")return JSON.stringify(data);
    const sep=fmt==="csv"?",":"\t";
    return data.map(row=>row.map(v=>
      ((!v&&row.length===1)||v.startsWith("\uFEFF")||v.includes(sep)||/["\r\n]/.test(v))
        ? '"'+v.replace(/"/g,'""')+'"' : v).join(sep)).join("\n");
  }
  function summary(){
    const clipped=!$("grid").hidden&&(rows.length>100||rows[0].length>20);
    status(rows.length+" "+t[15]+" × "+rows[0].length+" "+t[16]+(clipped?" · "+t[19]:"")+($("swap").disabled?" · "+(output==="[]"?q[14]:t[21]):""));
  }
  function checked(text,format){
      if(encoder.encode(text).length>limit)throw Error(t[14]);
      const data=parse(text,format);
      if(!Array.isArray(data)||!data.length||!Array.isArray(data[0])||!data[0].length)throw Error(t[13]);
      const width=data[0].length;
      if(data.length*width>32768)throw Error(t[14]);
      for(const [i,row] of data.entries()){
        if(!Array.isArray(row)||row.length!==width||row.some(v=>typeof v!=="string"||/[\uD800-\uDFFF]/u.test(v)))
          throw Error(t[13]+" ("+(i+1)+")");
      }
      return data;
  }
  function convert(validated){
    reset();
    try{
      let data=validated||checked(original,from.value);
      const width=data[0].length;
      if(action.value==="query"){
        data=query(data,width);
        if(!data.length){
          output=result.value=serialize(data,to.value);
          $("export").disabled=loading;
          $("swap").disabled=true;
          status(q[14]);return;
        }
      }
      if(action.value==="transpose")data=data[0].map((_,i)=>data.map(row=>row[i]));
      if(action.value==="unique"){
        const seen=new Set();
        data=data.filter(row=>{const key=JSON.stringify(row);if(seen.has(key))return false;seen.add(key);return true;});
      }
      output=serialize(data,to.value);
      rows=data;
      result.value=output;
      const bytes=encoder.encode(output).length;
      $("size").textContent=bytes+" B";
      $("swap").disabled=bytes>limit||(to.value==="records"&&data.length===1);
      refreshExport();
      $("copy").disabled=$("preview").disabled=false;
      summary();
    }catch(e){status(e.message.startsWith(totals[2])||e.message.startsWith(q[13])||e.message.startsWith(t[13])||e.message===recordLabels[2]||e.message===t[14]?e.message:t[13],true);}
  }
  $("preview").onclick=()=>{
    const grid=$("grid"), table=grid.querySelector("table");
    if(!table.rows.length){
      const head=table.createTHead().insertRow(), body=table.createTBody();
      function header(row,label,scope){
        const cell=document.createElement("th");cell.scope=scope;cell.textContent=label;row.append(cell);
      }
      header(head,"#","col");
      rows[0].slice(0,20).forEach((_,i)=>header(head,i+1,"col"));
      rows.slice(0,100).forEach((values,i)=>{
        const row=body.insertRow();
        if(i===0&&action.value==="query"&&$("heading").checked)row.className="heading";
        header(row,i+1,"row");
        for(const text of values.slice(0,20))row.insertCell().textContent=text;
      });
    }
    result.hidden=grid.hidden;
    grid.hidden=!grid.hidden;
    $("preview").setAttribute("aria-pressed",String(!grid.hidden));
    summary();
  };
  const host=window.webkit?.messageHandlers?.documentEditor;
  let dirty=false, loading=false;
  function refreshExport(){
    $("export").disabled=loading||output===null||encoder.encode(output).length>512*1024||
      /[\x00-\x08\x0B\x0C\x0E-\x1F\x7F-\x9F]/.test(output);
  }
  function filename(name){
    $("filename").hidden=!name;
    $("filename").textContent=$("filename").title=name;
  }
  if(host){
    const labels=({
      zh:["開啟","捨棄目前輸入的資料？","取消","捨棄","無法讀取檔案。"],
      en:["Open","Discard current input?","Cancel","Discard","Could not read file."],
      ja:["開く","入力内容を破棄しますか？","キャンセル","破棄","ファイルを読み込めません。"],
      ko:["열기","입력한 내용을 버릴까요?","취소","버리기","파일을 읽을 수 없습니다."]
    })[lang]||["Open","Discard current input?","Cancel","Discard","Could not read file."];
    const dialog=$("confirm");
    ["open","question","cancel","discard"].forEach((id,i)=>$(id).textContent=labels[i]);
    function allowDiscard(){
      if(!dirty)return true;
      return new Promise(resolve=>{
        dialog.onsubmit=event=>{
          event.preventDefault();
          dialog.close();
          resolve(event.submitter===$("discard"));
        };
        dialog.oncancel=()=>resolve(false);
        dialog.showModal();
      });
    }
    async function load(command){
      if(loading||dialog.open){
        if(command==="selected")await host.postMessage("skip-selected").catch(()=>{});
        return;
      }
      loading=$("open").disabled=true;refreshExport();
      try{
        const reply=await host.postMessage(command);
        if(reply==="C")return;
        const end=reply.indexOf("\n");
        if(!reply.startsWith("D\t")||end<3)throw Error(labels[4]);
        const name=reply.slice(2,end), text=reply.slice(end+1);
        let format=name.split(".").pop().toLowerCase();
        if(!["csv","tsv","json"].includes(format))throw Error(t[13]);
        if(format==="json"&&/^\s*\[\s*\{/.test(text))format="records";
        const data=checked(text,format);
        if(!await allowDiscard())return;
        $("clear").click();
        filename(name);
        original=text;source.value=text;
        from.value=format;to.value=(format==="json"||format==="records")?"csv":"json";
        action.value="convert";
        convert(data);
        $("preview").click();
      }catch(error){
        status([labels[4],t[14]].includes(error.message)?error.message:t[13],true);
      }finally{loading=$("open").disabled=false;refreshExport();}
    }
    const saveLabels=({
      zh:["匯出…","已匯出","檔案已建立，無法確認磁碟同步。","匯出失敗，請確認副檔名符合輸出格式，並使用新檔名。"],
      en:["Export…","Exported","File created. Disk sync unconfirmed.","Export failed. Choose a new name with the selected extension."],
      ja:["書き出す…","書き出しました","ファイル作成済み。同期を確認できません。","出力形式に合う拡張子と新しい名前を指定してください。"],
      ko:["내보내기…","내보냄","파일을 만들었으나 동기화를 확인하지 못했습니다.","출력 형식에 맞는 확장자와 새 파일 이름을 사용하세요."]
    });
    const messages=saveLabels[lang]||saveLabels.en;
    $("export").textContent=messages[0];
    $("export").hidden=false;
    $("export").onclick=async()=>{
      if(loading||dialog.open||output===null)return;
      const text=output, format=to.value;
      loading=$("open").disabled=true;refreshExport();
      try{
        const reply=await host.postMessage("table-copy\n"+(format==="records"?"json":format)+"\n"+text);
        if(reply==="C"||output!==text||format!==to.value)return;
        if(reply.startsWith("S\t"))status(messages[1]+" · "+reply.slice(2));
        else if(reply.startsWith("U\t"))status(messages[2],true);
        else throw Error();
      }catch{
        if(output===text&&format===to.value)status(messages[3],true);
      }finally{loading=$("open").disabled=false;refreshExport();}
    };
    $("open").hidden=false;
    $("open").onclick=()=>load("open");
    window.addEventListener("agenticos-editor-open",()=>load("selected"));
    window.addEventListener("agenticos-editor-close",async()=>{
      const close=!loading&&!dialog.open&&await allowDiscard();
      await host.postMessage(close?"close":"stay").catch(()=>{});
    });
  }
  source.oninput=()=>{original=source.value;dirty=!!original;reset();};
  from.onchange=to.onchange=action.onchange=reset;
  $("options").oninput=reset;
  $("options").onchange=reset;
  $("convert").onclick=()=>convert();
  $("clear").onclick=()=>{
    dirty=false;filename("");
    original=source.value=$("sum").value=$("group").value=$("columns").value=$("term").value=$("upper").value="";
    savedHeading=null;
    $("heading").checked=false;
    $("match").selectedIndex=$("direction").selectedIndex=0;
    $("field").value=$("order").value="1";
    reset();source.focus();
  };
  $("swap").onclick=()=>{
    [from.value,to.value]=[to.value,from.value];
    if(output===null){reset();return;}
    dirty=true;filename("");
    original=output;source.value=original;
    action.value="convert";convert();
  };
  $("copy").onclick=async()=>{
    const text=output;
    try{
      if(host){
        if(await host.postMessage("clip\n"+text)!=="OK")throw Error();
      }else await navigator.clipboard.writeText(text);
      if(output===text)status(t[17]);
    }
    catch{
      if(output!==text)return;
      if(result.hidden)$("preview").click();
      result.focus();result.select();
      status(document.execCommand("copy")?t[17]:t[18]);
    }
  };
  document.addEventListener("keydown",event=>{
    if(!event.isComposing&&(event.ctrlKey||event.metaKey)&&event.key==="Enter"){
      event.preventDefault();convert();
    }
  });
  reset();
})();
