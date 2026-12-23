"use strict";
(() => {
  const $=id=>document.getElementById(id), locale=navigator.language.split("-")[0];
  const {stringify,parse:parseJSON}=JSON,fieldNames=Object.keys,isArray=Array.isArray;
  const element=tag=>document.createElement(tag);
  const ui=parseJSON($("labels").textContent), lang=Object.hasOwn(ui.main,locale)?locale:"en";
  const t=ui.main[lang];
  const localized=(zh,en,ja,ko)=>({zh,en,ja,ko})[lang].split("|");
  function fail(message){throw Error(message);}
  const caption=(id,value)=>$(id).textContent=value;
  const aria=(el,text)=>el.setAttribute("aria-label",text);
  const field=(row,key)=>row.querySelector("."+key);
  document.documentElement.lang=lang==="zh"?"zh-TW":lang;
  document.title=t[0];
  ["title","clear","swap","convert","input","output","copy","preview"].forEach((id,i)=>caption(id,t[i]));
  const source=$("source"), result=$("result"), action=$("action"), from=$("from"), to=$("to");
  source.placeholder=t[11];
  caption("hint",t[12]);
  aria(action,t[20]);
  aria($("grid"),t[7]);
  const options=(select,values,labels,start=0)=>values.forEach((value,i)=>select.add(new Option(labels[i+start],value)));
  options(action,["convert","transpose","unique"],t,8);
  const fillLabels=localized("向下填滿|向上填滿|向右填滿|向左填滿|填滿新增文字超過 256 KiB。|（保留首列）",
    "Fill down|Fill up|Fill right|Fill left|Filled text exceeds 256 KiB.| (keep header)",
    "下方向にコピー|上方向にコピー|右方向にコピー|左方向にコピー|追加テキストが 256 KiB を超えます。|（見出しを除く）",
    "아래로 채우기|위로 채우기|오른쪽 채우기|왼쪽 채우기|추가 텍스트가 256 KiB를 초과합니다.| (머리글 제외)");
  const fills=["fill_down","fill_up","fill_right","fill_left"];
  fills.forEach((op,i)=>action.add(new Option(fillLabels[i]+fillLabels[5],op)));
  const cleanupLabels=localized("修剪首尾空白|移除全空列|移除全空欄|一鍵整理空白|整理後沒有可保留的資料。",
    "Trim cells|Remove blank rows|Remove blank columns|Clean whitespace and blanks|No data remains after cleanup.",
    "前後の空白を削除|空白行を削除|空白列を削除|空白と空行・空列を整理|整理後にデータが残りません。",
    "앞뒤 공백 제거|빈 행 제거|빈 열 제거|공백과 빈 행 및 열 정리|정리 후 남는 데이터가 없습니다.");
  options(action,["trim","drop_blank_rows","drop_blank_columns","clean"],cleanupLabels);
  const widthLabels=localized("英數轉半形|英數轉全形",
    "Halfwidth A-Z, a-z, 0-9|Fullwidth A-Z, a-z, 0-9",
    "英数字を半角に|英数字を全角に",
    "영숫자 반각|영숫자 전각");
  options(action,["halfwidth","fullwidth"],widthLabels);
  options(action,["uppercase","lowercase","compact"],localized("轉大寫|轉小寫|合併多餘空白",
    "Uppercase|Lowercase|Collapse spaces",
    "大文字に変換|小文字に変換|空白をまとめる",
    "대문자|소문자|공백 정리"));
  const recordLabels=localized("JSON 物件列|首列為欄名。缺欄與 null 留空，匯出值皆為字串。|物件陣列輸出上限為 4 MiB。",
    "JSON records|Header keys. Missing/null → blank. String values.|JSON records output exceeds 4 MiB.",
    "JSON オブジェクト配列|先頭行は列名。欠損・null は空欄。文字列で出力。|出力が 4 MiB を超えました。",
    "JSON 객체 배열|첫 행은 열 이름. 누락값과 null은 빈칸, 출력은 문자열.|출력이 4 MiB를 초과했습니다.");
  const lineLabels=localized(
    "每行一個 JSON 物件，略過空白行。首列為欄名，輸出值皆為字串。|第 # 行應為單一 JSON 物件，欄名不可重複。|定位錯誤",
    "One JSON object per line. Blank lines skipped. Header keys, string values.|Line # needs one JSON object with unique keys.|Go to line",
    "空行を除き 1 行に 1 オブジェクト。先頭は列名、値は文字列。|# 行目にはキーが重複しない JSON オブジェクトを 1 件入力してください。|該当行へ",
    "한 줄에 JSON 객체 하나. 빈 줄은 건너뜁니다. 첫 행은 열 이름이며 값은 문자열입니다.|#번째 줄에는 키가 중복되지 않는 JSON 객체 하나만 입력하세요.|오류 줄로");
  const objectFormat=fmt=>fmt==="records"||fmt==="jsonl";
  const recordHeader=()=>objectFormat(from.value)||objectFormat(to.value);
  for (const select of [from,to,$("lookupFormat")]) for(const f of ["csv","tsv","json","records","jsonl"])select.add(new Option(f==="records"?recordLabels[0]:f.toUpperCase(),f));
  to.value="json";
  const q=localized("篩選與排序|首列為標題|篩選欄|全部|包含|等於|搜尋文字|排序欄|原順序|文字遞增|文字遞減|輸出欄|欄號從 1 開始，不可重複。輸出欄留空會保留全部欄位。|請檢查欄號，範圍為 1–|沒有符合的資料",
    "Filter & sort|Header row|Filter column|All|Contains|Equals|Search text|Sort column|Original order|Text A–Z|Text Z–A|Output columns|Unique columns from 1. Blank output keeps all.|Use distinct columns in range 1–|No matching rows",
    "抽出と並べ替え|先頭行は見出し|抽出列|すべて|含む|等しい|検索文字|並べ替え列|元の順序|文字昇順|文字降順|出力列|列番号は1から。重複不可。空欄は全列。|重複のない列番号を指定してください。1–|一致する行がありません",
    "필터 및 정렬|첫 행은 제목|필터 열|전체|포함|일치|검색어|정렬 열|기존 순서|문자 오름차순|문자 내림차순|출력 열|열 번호는 1부터. 중복 불가. 빈칸은 전체.|중복 없이 열 번호를 입력하세요. 1–|일치하는 행 없음");
  action.add(new Option(q[0],"query"));
  for(const [key,i] of [["heading",1],["filter",2],["sort",7],["columns",11]])caption(key+"Label",q[i]);
  const textTests={
    contains:(s,v)=>s.includes(v),equals:(s,v)=>s===v,
    not_contains:(s,v)=>!s.includes(v),not_equals:(s,v)=>s!==v,
    starts_with:(s,v)=>s.startsWith(v),ends_with:(s,v)=>s.endsWith(v)
  };
  const listOps=["one_of","none_of"];
  const listLabels=localized("在清單中|不在清單中|請輸入逗號分隔的值或 JSON 字串陣列",
    "In list|Not in list|Enter comma-separated values or a JSON array of strings",
    "リストに含む|リストに含まない|カンマ区切りの値または JSON 文字列配列を入力してください",
    "목록에 있음|목록에 없음|쉼표로 구분한 값 또는 JSON 문자열 배열을 입력하세요");
  const validList=v=>isArray(v)&&v.length>0&&v.every(item=>typeof item==="string");
  function readList(text){
    const raw=text.trim();
    if(raw.startsWith("[")){
      try{
        const items=parseJSON(raw);
        if(validList(items))return items;
      }catch{}
    }else{
      const items=raw.split(",").map(item=>item.trim());
      if(items.every(Boolean))return items;
    }
    fail(listLabels[2]);
  }
  const textOps=fieldNames(textTests);
  const textLabels=localized("不包含|不等於|開頭為|結尾為",
    "Does not contain|Does not equal|Starts with|Ends with",
    "を含まない|と等しくない|で始まる|で終わる",
    "포함하지 않음|같지 않음|시작 문자|끝 문자");
  const matchLabels=[...q.slice(3,6),...textLabels,...listLabels.slice(0,2)];
  options($("match"),["all",...textOps,...listOps],matchLabels);
  options($("direction"),["none","asc","desc"],q,8);
  const comparisons={
    zh:["數值等於","大於","大於或等於","小於","小於或等於","介於（含）","數值","下限","上限","請輸入十進位數值","下限不能大於上限"],
    en:["Number equals","Greater than","At least","Less than","At most","Between (inclusive)","Number","Minimum","Maximum","Enter a decimal number","Minimum exceeds maximum"],
    ja:["数値が等しい","より大きい","以上","より小さい","以下","範囲内（両端含む）","数値","下限","上限","十進数を入力してください","下限が上限を超えています"],
    ko:["숫자 같음","초과","이상","미만","이하","범위 내 (양 끝 포함)","숫자","최솟값","최댓값","십진수를 입력하세요","최솟값이 최댓값보다 큽니다"]
  };
  const cmp=comparisons[lang];
  const testNumber={
    eq:order=>order===0,gt:order=>order>0,gte:order=>order>=0,
    lt:order=>order<0,lte:order=>order<=0,between:(order,upper)=>order>=0&&upper<=0
  };
  options($("match"),fieldNames(testNumber),cmp);
  const blanks=ui.blanks[lang];
  options($("match"),["blank","filled"],blanks);
  $("upper").placeholder=cmp[8];
  aria($("upper"),cmp[8]);
  const numericLabels=ui.numericLabels[lang];
  options($("direction"),["numeric-asc","numeric-desc"],numericLabels);
  aria($("match"),q[2]);
  aria($("direction"),q[7]);
  const grouping=ui.group[lang];
  caption("groupLabel",grouping[0]);
  const unfold=localized("欄轉列|勾選首列欄名，輸入要轉成 variable、value 的欄號。請清空分組、樞紐和統計欄。|欄名須唯一且非空，保留欄不可名為 variable 或 value。|欄轉列新增文字超過 256 KiB。",
    "Unpivot columns|Use a header and list columns to turn into variable and value. Clear groups, pivot and statistics.|Use unique nonblank headers. Retained columns cannot be named variable or value.|Unpivot adds more than 256 KiB.",
    "ピボット解除|見出しを有効にし、variable と value に変換する列番号を入力します。グループ、ピボット、集計は空にしてください。|見出しの空白と重複、保持する列名 variable と value は使用できません。|追加テキストが 256 KiB を超えます。",
    "피벗 해제|머리글을 켜고 variable 및 value로 바꿀 열 번호를 입력하세요. 그룹, 피벗, 통계는 비워 두세요.|머리글은 비어 있거나 중복될 수 없고 남는 열 이름은 variable 또는 value일 수 없습니다.|추가 텍스트가 256 KiB를 초과합니다.");
  caption("unpivotLabel",unfold[0]);
  $("unpivot").title=unfold[1];
  const pivotLabels=ui.pivot[lang];
  caption("pivotLabel",pivotLabels[0]);
  const totalLabels=localized(
    "每列總計|從篩選後的明細重算各列的跨類別統計。",
    "Row totals|Recalculate each row across categories from filtered records.",
    "行の総計|絞り込んだ明細から分類をまたいで行ごとに再集計します。",
    "행 총계|필터링된 원본에서 범주 전체의 행 통계를 다시 계산합니다."
  );
  caption("pivotTotalsLabel",totalLabels[0]);
  $("pivotOption").title=totalLabels[1];
  const footerLabels=localized(
    "每欄總計|每頁表尾依篩選後的全部明細計算。勾選兩種總計可同時查看全表統計。|分組鍵與總計標籤 total 重複，請先調整分組值。",
    "Column totals|Each page ends with totals for all filtered records. Select both totals to include the grand total.|A group already uses the total label. Rename it first.",
    "列の総計|各ページの末尾に絞り込み後の全明細から計算した列の総計を表示します。行の総計と併用すると全体も集計します。|グループ名 total を変更してください。",
    "열 총계|필터를 통과한 모든 행의 통계를 각 페이지 끝에 표시합니다. 행 총계도 선택하면 전체 통계도 표시됩니다.|그룹 이름 total을 먼저 변경하세요."
  );
  caption("pivotColumnTotalsLabel",footerLabels[0]);
  $("columnOption").title=footerLabels[1];
  const sumLabels={
    zh:["加總欄","請檢查十進位數字，欄號 "],
    en:["Sum columns","Check decimal values in column "],
    ja:["合計する列","十進数を確認してください。列番号 "],
    ko:["합계 열","십진수를 확인하세요. 열 번호 "]
  };
  const totals=sumLabels[lang];
  caption("sumLabel",totals[0]);
  const metrics=["sum","avg","min","max","median","q1","q3","iqr","range","nonblank","distinct","blank","duplicates","mode","first_nonblank","last_nonblank"];
  const labels=localized(
    "平均欄|最小值欄|最大值欄|中位數欄|第一四分位數|第三四分位數|四分位距|全距欄|非空白筆數|不重複值數|空白筆數|重複筆數|眾數欄|首筆非空白值|末筆非空白值|分組欄留空可統計全表。略過空白，平均四捨五入至小數第六位。排序與選欄使用統計後的欄號。",
    "Average|Minimum|Maximum|Median|First quartile|Third quartile|Interquartile range|Range|Nonblank count|Distinct count|Blank count|Duplicate count|Mode|First nonblank|Last nonblank|Leave groups blank for all rows. Empty cells are skipped. Averages round to 6 decimal places. Use result column numbers to sort and select.",
    "平均|最小値|最大値|中央値|第1四分位数|第3四分位数|四分位範囲|範囲差|空欄以外の件数|重複なしの件数|空欄の件数|重複件数|最頻値|最初の空欄以外の値|最後の空欄以外の値|グループを空欄にすると全体を集計します。空欄を除外し、平均は小数第6位まで表示します。並べ替えと出力には集計後の列番号を使います。",
    "평균|최솟값|최댓값|중앙값|제1사분위수|제3사분위수|사분위 범위|범위 차이|빈칸 제외 개수|고유값 개수|빈칸 개수|중복 개수|최빈값|첫 번째 빈칸 제외 값|마지막 빈칸 제외 값|그룹을 비우면 전체를 집계합니다. 빈 셀은 제외하며 평균은 소수점 6자리로 반올림합니다. 정렬과 출력에는 집계 후 열 번호를 쓰세요.");
  for(const id of metrics.slice(1)){
    const label=$("sum").parentElement.cloneNode(true);
    label.querySelector("span").id=id+"Label";
    label.querySelector("input").id=id;
    $("metrics").appendChild(label);
  }
  metrics.slice(1).forEach((id,i)=>caption(id+"Label",labels[i]));
  const j=ui.join[lang];
  action.add(new Option(j[0],"join"));
  aria($("joinMode"),j[0]);
  options($("joinMode"),["left","inner","anti"],j,5);
  const reconcile=localized("保留兩表全部列|保留對照表全部列|雙方未配對列|標示來源",
    "Full outer join|Right join|Unmatched on either side|Show source",
    "両方の全行|参照表の全行|両方の未一致行|出典を表示",
    "두 표의 모든 행|참조 표의 모든 행|양쪽 불일치 행|출처 표시");
  options($("joinMode"),["full","right","unmatched"],reconcile);
  caption("joinSourceLabel",reconcile[3]);
  ["lookupLabel","leftLabel","rightLabel"].forEach((id,i)=>caption(id,j[2+i]));
  let reference="",lookupDirty=false;
  $("lookup").placeholder=t[11];
  $("lookup").oninput=()=>{reference=$("lookup").value;lookupDirty=!!reference;caption("lookupName","");reset();};
  $("lookupFormat").onchange=$("joinPanel").onchange=$("joinPanel").oninput=reset;
  let savedHeading=null;
  const ruleLabels=localized("全部符合|任一符合|新增篩選條件|新增次要排序|移除此條件|篩選方式",
    "Match all|Match any|Add filter|Add sort level|Remove rule|Filter mode",
    "すべて一致|いずれか一致|条件を追加|並べ替え条件を追加|条件を削除|絞り込み方法",
    "모두 일치|하나 이상 일치|조건 추가|정렬 기준 추가|조건 삭제|필터 방식");
  options($("filterMode"),["all","any"],ruleLabels);
  aria($("filterMode"),ruleLabels[5]);
  const rules=id=>Array.from($(id).children);
  function ruleButton(button,label){
    button.title=label;
    aria(button,label);
  }
  const factories={};
  const appendRule=id=>factories[id]();
  for(const [id,add,label] of [["filters","addFilter",2],["sorts","addSort",3]]){
    const template=$(id).firstElementChild.cloneNode(true);
    for(const el of template.querySelectorAll("[id]"))el.removeAttribute("id");
    ruleButton($(add),ruleLabels[label]);
    factories[id]=()=>{
      const row=template.cloneNode(true), remove=row.querySelector("button");
      remove.textContent="−";
      ruleButton(remove,ruleLabels[4]);
      remove.onclick=()=>{row.remove();reset();$(add).focus();};
      $(id).append(row);
      return row;
    };
    $(add).onclick=()=>{
      if($(id).childElementCount>=8)return;
      const row=appendRule(id);
      reset();
      row.querySelector("select").focus();
    };
  }
  function queryMode(){
    const active=action.value==="query";
    $("columnOption").hidden=$("pivotOption").hidden=!$("pivot").value.trim();
    const records=recordHeader();
    const heading=$("heading");
    heading.disabled=records;
    if(records){
      if(savedHeading===null)savedHeading=heading.checked;
      heading.checked=true;
    }else if(savedHeading!==null){
      heading.checked=savedHeading;savedHeading=null;
    }
    $("editQuery").hidden=$("options").hidden=!active;
    $("hint").textContent=!active?([from.value,to.value,action.value==="join"&&$("lookupFormat").value].includes("jsonl")?lineLabels[0]:records?recordLabels[1]:t[12]):$("unpivot").value.trim()?unfold[1]:$("pivot").value.trim()?pivotLabels[1]:$("blank").value.trim()||$("duplicates").value.trim()?({
      zh:"空白筆數包含只有半形空格、Tab 或換行的格子。重複筆數只計每個非空白值第二次起的出現次數。",
      en:"Blanks include cells with only spaces, tabs or line breaks. Duplicates count every occurrence after the first for each nonblank value.",
      ja:"半角スペース、タブ、改行のみのセルも空欄です。重複件数は空欄を除き、同じ値の2回目以降を数えます。",
      ko:"공백, 탭, 줄바꿈만 있는 셀도 빈칸입니다. 중복 개수는 빈칸을 제외하고 같은 값의 두 번째 등장부터 셉니다."
    })[lang]:metrics.some(id=>$(id).value.trim())?labels.at(-1):$("group").value.trim()?grouping[1]:q[12];
    const joining=action.value==="join";
    $("lookupPanel").hidden=$("joinPanel").hidden=!joining;
    document.querySelector("main").classList.toggle("joining",joining);
    caption("input",joining?j[1]:t[4]);
    if(joining)caption("hint",j[8]);
    $("filterMode").hidden=$("filters").childElementCount===1;
    $("addFilter").disabled=$("filters").childElementCount>=8;
    $("addSort").disabled=$("sorts").childElementCount>=8;
    for(const row of rules("filters")){
      const op=field(row,"match").value, range=op==="between";
      const term=field(row,"term"), upper=field(row,"upper");
      field(row,"field").disabled=term.disabled=op==="all";
      term.hidden=op==="blank"||op==="filled";
      if(term.hidden)term.disabled=true;
      upper.hidden=upper.disabled=!range;
      term.placeholder=listOps.includes(op)?"001, 002, 003":range?cmp[7]:testNumber[op]?cmp[6]:q[6];
      aria(term,term.placeholder);
    }
    for(const row of rules("sorts"))
      field(row,"order").disabled=field(row,"direction").value==="none";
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
  const isBlank=value=>!/[^ \t\r\n]/.test(value);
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
  const newStats=()=>({whole:[],fraction:[],count:0});
  function setMetric(spec,op){
      if(op==="duplicates")spec.distinct=true;
      else if(op==="range")spec.min=spec.max=true;
      else if(["median","q1","q3","iqr"].includes(op))spec.quantiles=true;
      else spec[op==="sum"||op==="avg"?"total":op]=true;
  }
  function accumulate(sum,value,{col,total,min,max,quantiles,distinct,mode,first_nonblank,last_nonblank}){
    if(isBlank(value))return;
    sum.count++;
    if(first_nonblank&&sum.count===1)sum.first_nonblank=value;
    if(last_nonblank)sum.last_nonblank=value;
    if(mode){
      const counts=sum.seen??=new Map();
      counts.set(value,(counts.get(value)||0)+1);
    }else if(distinct)(sum.seen??=new Set()).add(value);
    if(!total&&!min&&!max&&!quantiles)return;
    const number=decimal(value);
    if(!number)fail(totals[1]+(col+1));
    if(min&&(!sum.min||compareDecimal(number,sum.min,1)<0))sum.min=number;
    if(max&&(!sum.max||compareDecimal(number,sum.max,1)>0))sum.max=number;
    if(quantiles)(sum.samples??=[]).push(number);
    if(total)addDecimal(sum,number);
  }
  function addDecimal(sum,number,factor=1){
    const {whole,fraction}=number,sign=number.sign*factor;
    if(!sum.whole.length)sum.whole.push(0);
    for(let i=0;i<whole.length;i++)
      sum.whole[i]=(sum.whole[i]||0)+sign*Number(whole[whole.length-1-i]);
    for(let i=0;i<fraction.length;i++)
      sum.fraction[i]=(sum.fraction[i]||0)+sign*Number(fraction[i]);
  }
  function metricText(stats,op,rows){
    if(op==="blank")return String(rows-stats.count);
    if(op==="duplicates")return String(stats.count-(stats.seen?.size||0));
    if(op==="nonblank")return String(stats.count);
    if(op==="distinct")return String(stats.seen?.size||0);
    if(!stats.count)return "";
    if(op==="first_nonblank"||op==="last_nonblank")return stats[op];
    if(op==="mode"){
      // Map 按首次加入的順序走訪，票數相同時保留先出現的文字。
      let best="", highest=0;
      for(const [value,n] of stats.seen)if(n>highest){best=value;highest=n;}
      return best;
    }
    if(op==="range"){
      const difference=newStats();
      addDecimal(difference,stats.max);
      addDecimal(difference,stats.min,-1);
      return totalText(difference,null);
    }
    if(["median","q1","q3","iqr"].includes(op)){
      const values=stats.sorted??=stats.samples.sort((a,b)=>compareDecimal(a,b,1));
      const weighted={whole:[],fraction:[],count:4};
      function add(quarter,sign){
        const rank=(values.length-1)*quarter,i=Math.floor(rank/4),weight=rank%4;
        addDecimal(weighted,values[i],sign*(4-weight));
        if(weight)addDecimal(weighted,values[i+1],sign*weight);
      }
      if(op==="iqr"){add(3,1);add(1,-1);}
      else add(op==="q1"?1:op==="median"?2:3,1);
      return totalText(weighted,weighted.fraction.length+2);
    }
    if(op==="min"||op==="max")return decimalText(stats[op]);
    return totalText(stats,op==="avg"?6:null);
  }
  function decimalText({whole,fraction,sign}){
    return (sign<0?"-":"")+(whole||"0")+(fraction?"."+fraction:"");
  }
  function totalText({whole,fraction,count},precision){
    const digits=fraction.slice().reverse().concat(whole);
    const negative=digits.reduce((carry,d)=>Math.floor((carry+d)/10),0)<0;
    let carry=0;
    for(let i=0;i<digits.length;i++){
      const n=carry+(negative?-digits[i]:digits[i]);
      carry=Math.floor(n/10);
      digits[i]=n-10*carry;
    }
    while(carry){digits.push(carry%10);carry=Math.floor(carry/10);}
    digits.reverse();
    let split=digits.length-fraction.length;
    if(precision!==null){
      digits.length=split+precision+1;
      let remainder=0;
      for(let i=0;i<digits.length;i++){
        const value=remainder*10+(digits[i]||0);
        digits[i]=Math.floor(value/count);
        remainder=value%count;
      }
      if(digits.pop()>=5){
        let i=digits.length-1;
        while(i>=0&&digits[i]===9)digits[i--]=0;
        if(i<0){digits.unshift(1);split++;}else digits[i]++;
      }
    }
    const text=digits.join("");
    const integer=text.slice(0,split).replace(/^0+/,"")||"0";
    let end=text.length;
    while(end>split&&text[end-1]==="0")end--;
    return (negative&&(integer!=="0"||end>split)?"-":"")+integer+(end>split?"."+text.slice(split,end):"");
  }
  const queryLabels=localized("查詢設定|可貼上 table_query 的 query 物件。只含設定和篩選值，不含原始表格。|取消|套用|複製設定|設定無效，請檢查欄號、條件與格式。|設定上限為 32 KiB。",
    "Query settings|Paste a table_query query object. Includes filter values, not source rows.|Cancel|Apply|Copy settings|Check the columns, rules and JSON format.|Settings exceed 32 KiB.",
    "クエリ設定|table_query の query を貼り付けます。条件値を含み、元の表は含みません。|キャンセル|適用|設定をコピー|列番号、条件、JSON 形式を確認してください。|設定は 32 KiB までです。",
    "쿼리 설정|table_query의 query 객체를 붙여넣으세요. 필터 값만 포함하며 원본 데이터는 제외됩니다.|취소|적용|설정 복사|열 번호, 조건과 JSON 형식을 확인하세요.|설정은 32 KiB까지 가능합니다.");
  const duplicateLabels=localized("重複比對欄號|相同欄值的處理方式|保留首筆|保留末筆|只看不重複列|只看重複列（含首筆）",
    "Match columns|Duplicate handling|Keep first|Keep last|Only unique rows|All duplicate rows",
    "重複判定の列番号|重複の処理|先頭を残す|末尾を残す|重複のない行のみ|重複行すべて",
    "중복 비교 열 번호|중복 처리|첫 행 유지|마지막 행 유지|고유한 행만|중복된 모든 행");
  const keepModes=["first","last","single","repeated"];
  caption("dedupLabel",duplicateLabels[0]);
  aria($("keep"),duplicateLabels[1]);
  options($("keep"),keepModes,duplicateLabels,2);
  const updateKeep=()=>{$("keep").disabled=!$("dedupKeys").value.trim();};
  $("dedupKeys").oninput=updateKeep;
  const paging=["offset","limit"];
  const pageLabels=ui.paging[lang];
  paging.forEach((id,i)=>{caption(id+"Label",pageLabels[i]);$(id).title=pageLabels[3];});
  $("limit").placeholder=pageLabels[2];
  const detailMetrics=metrics.filter(op=>!["sum","avg","min","max","range"].includes(op));
  const running=["running_sum","delta","partition_by","moving_avg","moving_sum","moving_min","moving_max","moving_range","moving_nonblank","moving_blank","moving_distinct","moving_duplicates","rank","dense_rank","rank_asc","dense_rank_asc","frequency","occurrence","partition_sum","partition_avg","partition_min","partition_max","partition_range",...detailMetrics.map(op=>"partition_"+op),"lag","lead"];
  const runningLabels=localized("累計加總欄|與前筆差額欄|分區欄（選填）|移動平均欄|最近列數|分區需搭配逐筆計算|逐筆計算欄名重複|請指定移動統計欄及列數 1–32768|排名欄（高至低）|密集排名欄|移動加總欄|移動最小值欄|移動最大值欄|前列取值欄|後列取值欄|跨列距離|請指定前後列欄位及距離 1–32768|出現次數欄|第幾次出現|分區合計欄|分區平均欄|分區最小值欄|分區最大值欄|分區全距欄|移動非空白數欄|移動空白數欄|移動全距欄|排名欄（升冪）|密集排名欄（升冪）|移動相異值數欄|移動重複筆數欄",
    "Running sum|Change from previous|Partition by (optional)|Moving average|Window rows|Choose a running calculation|Duplicate result header|Select rolling columns and 1–32768 rows|Rank (highest first)|Dense rank|Moving sum|Moving minimum|Moving maximum|Lag columns|Lead columns|Row distance|Choose lag or lead and 1–32768 rows|Frequency|Occurrence|Partition sum|Partition average|Partition minimum|Partition maximum|Partition range|Rolling nonblank count|Rolling blank count|Moving range|Rank (ascending)|Dense rank (ascending)|Rolling distinct count|Rolling duplicate count",
    "累計する列|前回差の列|区分列（任意）|移動平均の列|直近の行数|区分には計算列が必要です|列名が重複しています|移動統計の列と行数（1～32768）を指定してください|順位（降順）|密順位|移動合計の列|移動最小値の列|移動最大値の列|前の行の列|次の行の列|行間隔|対象列と行間隔 1–32768 を指定|出現回数|出現順|区分合計|区分平均|区分最小値|区分最大値|区分範囲差|直近の非空白数|直近の空白数|移動範囲|順位（昇順）|密順位（昇順）|直近の異なる値の数|直近の重複数",
    "누적 합계 열|이전 값과의 차이|그룹 열 (선택)|이동 평균 열|최근 행 수|계산 열을 선택하세요|열 이름 중복|이동 통계 열과 행 수(1~32768)를 지정하세요|순위 (내림차순)|밀집 순위|이동 합계 열|이동 최솟값 열|이동 최댓값 열|이전 행 열|다음 행 열|행 간격|열과 간격 1–32768을 지정하세요|빈도|출현 순서|그룹 합계|그룹 평균|그룹 최솟값|그룹 최댓값|그룹 범위|최근 입력된 셀 수|최근 빈칸 수|이동 범위|순위 (오름차순)|밀집 순위 (오름차순)|최근 고유 값 수|최근 중복 수");
  const runningControlLabels={
    running_sum:0,delta:1,partition_by:2,moving_avg:3,windowRows:4,rank:8,dense_rank:9,
    moving_sum:10,moving_min:11,moving_max:12,lag:13,lead:14,shift:15,frequency:17,occurrence:18,
    partition_sum:19,partition_avg:20,partition_min:21,partition_max:22,partition_range:23,
    moving_nonblank:24,moving_blank:25,moving_range:26,rank_asc:27,dense_rank_asc:28,
    moving_distinct:29,moving_duplicates:30
  };
  const runningBox=element("div");
  const detailBox=element("details"), detailTitle=element("summary"), detailGrid=element("div");
  detailBox.id="detailStats";
  detailTitle.textContent=localized("分區統計 · 保留明細","Partition statistics · Keep rows","区分集計 · 明細を保持","그룹 통계 · 행 유지")[0];
  detailBox.append(detailTitle,detailGrid);
  $("dedup").after(runningBox,detailBox);
  [...running,"windowRows","shift"].forEach((id,i)=>{
    const label=element("label"), input=element("input");
    input.id=id;input.autocomplete="off";input.placeholder=id==="partition_by"?"1":"3, 4";
    if(i>=running.length)Object.assign(input,{type:"number",min:1,max:32768,placeholder:id==="shift"?1:3});
    const partition=id.startsWith("partition_")&&id!=="partition_by";
    const op=id.slice(10), extra=detailMetrics.includes(op)&&partition;
    const index=runningControlLabels[id];
    const text=extra?labels[metrics.indexOf(op)-1]:runningLabels[index];
    label.append(text,input);
    (partition?detailGrid:runningBox).append(label);
  });
  const windowRows=$("windowRows");
  paging.push("shift");
  const lists=[...running,"group_by","pivot","unpivot",...metrics,"columns"];
  const listInput=id=>$(id==="group_by"?"group":id);
  function readForm(){
    const spec={header:$("heading").checked};
    if($("pivot").value.trim()&&$("pivotTotals").checked)spec.pivot_totals=true;
    if($("pivot").value.trim()&&$("pivotColumnTotals").checked)spec.pivot_column_totals=true;
    if(!windowRows.validity.valid)fail(runningLabels[7]);
    if(windowRows.value!=="")spec.window=windowRows.valueAsNumber;
    for(const id of paging){
      const field=$(id);
      if(!field.validity.valid)fail(pageLabels[3]);
      if(field.value!=="")spec[id]=field.valueAsNumber;
    }
    const index=text=>/^\d+$/.test(text)?Number(text):0;
    const keys=$("dedupKeys").value.trim();
    if(keys)spec.dedup={columns:keys.split(",").map(n=>index(n.trim())),keep:$("keep").value};
    for(const id of lists){
      const text=listInput(id).value.trim();
      if(text)spec[id]=text.split(",").map(n=>index(n.trim()));
    }
    for(const row of rules("filters")){
      const op=field(row,"match").value;
      if(op==="all")continue;
      const f={column:index(field(row,"field").value)}, text=field(row,"term").value;
      if(testNumber[op])f.number={[op]:op==="between"?[text,field(row,"upper").value]:text};
      else if(op==="blank"||op==="filled")f.blank=op==="blank";
      else f[op]=listOps.includes(op)?readList(text):text;
      (spec.filter??=[]).push(f);
    }
    if(spec.filter?.length>1)spec.filter_mode=$("filterMode").value;
    for(const row of rules("sorts")){
      const d=field(row,"direction").value;
      if(d==="none")continue;
      const s={column:index(field(row,"order").value)};
      if(d.startsWith("numeric-"))s.numeric=true;
      if(d.endsWith("desc"))s.descending=true;
      (spec.sort??=[]).push(s);
    }
    return spec;
  }
  const listOf=v=>v===undefined?[]:isArray(v)?v:[v];
  function filterValues(f){
    if("blank" in f)return [f.blank?"blank":"filled","",""];
    if(f.number){
      const [op]=fieldNames(f.number), v=f.number[op];
      return op==="between"?[op,...v]:[op,v,""];
    }
    const list=listOps.find(key=>Object.hasOwn(f,key));
    if(list)return [list,stringify(f[list]),""];
    const op=textOps.find(key=>Object.hasOwn(f,key));
    return [op,f[op],""];
  }
  function setDedup(dedup){
    $("dedupKeys").value=dedup?.columns.join(", ")??"";
    $("keep").value=dedup?.keep??"first";
    updateKeep();
  }
  function setForm(spec){
    setDedup(spec.dedup);
    $("pivotTotals").checked=!!spec.pivot_totals;
    $("pivotColumnTotals").checked=!!spec.pivot_column_totals;
    windowRows.value=spec.window??"";
    for(const id of paging)$(id).value=spec[id]??"";
    for(const id of lists)listInput(id).value=(spec[id]||[]).join(", ");
    detailBox.open=metrics.some(op=>spec["partition_"+op]?.length);
    for(const id of ["filters","sorts"])for(const row of rules(id).slice(1))row.remove();
    $("filterMode").value=spec.filter_mode||"all";
    $("heading").checked=!!spec.header||$("heading").disabled;
    if($("heading").disabled)savedHeading=!!spec.header;
    const filters=listOf(spec.filter),sorts=listOf(spec.sort);
    for(const [i,f] of (filters.length?filters:[null]).entries()){
      const row=i?appendRule("filters"):$("filters").firstElementChild;
      const [op,text,upper]=f?filterValues(f):["all","",""];
      field(row,"match").value=op;
      field(row,"field").value=f?.column||1;
      field(row,"term").value=text;
      field(row,"upper").value=upper;
    }
    for(const [i,s] of (sorts.length?sorts:[null]).entries()){
      const row=i?appendRule("sorts"):$("sorts").firstElementChild;
      field(row,"direction").value=s?(s.numeric?"numeric-":"")+(s.descending?"desc":"asc"):"none";
      field(row,"order").value=s?.column||1;
    }
    reset();
  }
  // 先驗證完整設定，成功後再一次替換畫面上的條件。
  function parseSpec(raw){
    if(encoder.encode(raw).length>32768)fail(queryLabels[6]);
    const spec=parseJSON(raw), stack=[];
    let previous;
    const check=ok=>{if(!ok)fail(queryLabels[5]);};
    for(const [token] of jsonTokens(raw)){
      if(token==="{")stack.push(new Set());
      else if(token==="}")stack.pop();
      else if(token===":"){
        const key=parseJSON(previous), names=stack.at(-1);
        check(!names.has(key));names.add(key);
      }else if(token.startsWith('"'))previous=token;
      else if(!["[","]",",","true","false"].includes(token))check(/^\d+$/.test(token));
    }
    function object(v,keys){
      check(v&&typeof v==="object"&&!isArray(v)&&fieldNames(v).every(k=>keys.includes(k)));
    }
    const string=v=>typeof v==="string"&&!/[\r\n\uD800-\uDFFF]/u.test(v);
    object(spec,["header","pivot_totals","pivot_column_totals","filter","filter_mode","sort","dedup","window",...paging,...lists]);
    if("dedup" in spec){
      object(spec.dedup,["columns","keep"]);
      check(isArray(spec.dedup.columns)&&spec.dedup.columns.length>0);
      check(!("keep" in spec.dedup)||keepModes.includes(spec.dedup.keep));
    }
    check(spec.pivot_column_totals===undefined||typeof spec.pivot_column_totals==="boolean");
    check(spec.pivot_totals===undefined||typeof spec.pivot_totals==="boolean");
    check(spec.header===undefined||typeof spec.header==="boolean");
    check(spec.filter_mode===undefined||["all","any"].includes(spec.filter_mode));
    for(const id of lists)if(id in spec)check(isArray(spec[id])&&spec[id].length>0);
    for(const id of ["filter","sort"])if(id in spec)check(listOf(spec[id]).length>=1&&listOf(spec[id]).length<=8);
    for(const f of listOf(spec.filter)){
      object(f,["column",...textOps,...listOps,"number","blank"]);
      check("column" in f&&fieldNames(f).length===2);
      if("blank" in f)check(typeof f.blank==="boolean");
      else if(listOps.some(key=>key in f))check(listOps.some(key=>validList(f[key])));
      else if("number" in f){
        object(f.number,fieldNames(testNumber));
        check(fieldNames(f.number).length===1);
        if("between" in f.number)check(isArray(f.number.between)&&f.number.between.length===2&&f.number.between.every(string));
        else check(string(Object.values(f.number)[0]));
      }else check(textOps.some(key=>string(f[key])));
    }
    for(const s of listOf(spec.sort)){
      object(s,["column","numeric","descending"]);
      for(const k of ["numeric","descending"])check(!(k in s)||typeof s[k]==="boolean");
    }

    return spec;
  }
  const queryError=message=>runningLabels.includes(message)||unfold.includes(message)||pivotLabels.includes(message)||message===footerLabels[2]||message.startsWith(totals[1])||message.startsWith(q[13]);
  function query(data,width,spec=readForm()){
    for(const id of paging)if(id in spec&&(!Number.isInteger(spec[id])||spec[id]<0||spec[id]>32768))fail(pageLabels[3]);
    const invalid=()=>{fail(q[13]+width);};
    function column(n){
      if(!Number.isInteger(n)||n<1||n>width)invalid();
      return n-1;
    }
    function indices(id,options=spec){
      if(!options[id])return null;
      const fields=options[id].map(column);
      if(new Set(fields).size!==fields.length)invalid();
      return fields;
    }
    let header=spec.header||recordHeader()?data.shift():null;
    const tests=[];
    for(const f of listOf(spec.filter)){
      const [match,value,high]=filterValues(f), col=column(f.column);
      if(listOps.includes(match)){
        const values=new Set(f[match]), include=match==="one_of";
        tests.push(row=>values.has(row[col])===include);
      }else if(testNumber[match]){
        const lower=decimal(value), upper=match==="between"?decimal(high):null;
        if(!lower||(match==="between"&&!upper))fail(cmp[9]);
        if(upper&&compareDecimal(lower,upper,1)>0)fail(cmp[10]);
        tests.push(row=>{
          const n=decimal(row[col]);
          return n&&testNumber[match](compareDecimal(n,lower,1),upper&&compareDecimal(n,upper,1));
        });
      }else if("blank" in f)tests.push(row=>isBlank(row[col])===f.blank);
      else {
        const compare=textTests[match];
        tests.push(row=>compare(row[col],value));
      }
    }
    if(tests.length){
      const any=spec.filter_mode==="any";
      data=data.filter(row=>any?tests.some(test=>test(row)):tests.every(test=>test(row)));
    }
    const keys=indices("group_by")||[], plan=[], specs=new Map();
    for(const op of metrics)for(const col of indices(op)||[]){
      if(!specs.has(col))specs.set(col,{col,index:specs.size});
      const spec=specs.get(col);
      setMetric(spec,op);
      plan.push({op,col,index:spec.index});
    }
    const fields=indices("unpivot");
    if(fields){
      if(!(spec.header||recordHeader())||spec.pivot||keys.length||plan.length||!fields.length)
        fail(unfold[1]);
      if(header){
        const chosen=new Set(fields);
        const keep=header.map((_,i)=>i).filter(i=>!chosen.has(i));
        if((1+data.length*fields.length)*(keep.length+2)>32768)fail(t[14]);
        if(header.some(name=>!name.trim())||new Set(header).size!==width||
           keep.some(i=>["variable","value"].includes(header[i])))fail(unfold[2]);
        const labels=fields.reduce((n,i)=>n+encoder.encode(header[i]).length,0);
        let remaining=limit;
        const out=[];
        for(const row of data){
          const base=keep.map(i=>row[i]);
          remaining-=labels+(fields.length-1)*base.reduce((n,s)=>n+encoder.encode(s).length,0);
          if(remaining<0)fail(unfold[3]);
          for(const i of fields)out.push([...base,header[i],row[i]]);
        }
        data=out;
        header=[...keep.map(i=>header[i]),"variable","value"];
        width=header.length;
      }else width=32768;
    }
    const pivot=indices("pivot");
    if((spec.pivot_totals||spec.pivot_column_totals)&&!pivot)fail(pivotLabels[1]);
    if(pivot){
      if(!(spec.header||recordHeader())||!keys.length||
         pivot.length!==1||keys.includes(pivot[0]))fail(pivotLabels[1]);
      keys.push(pivot[0]);
    }
    function aggregate(keys){
      const groups=new Map(), fieldsToRead=Array.from(specs.values());
      const next=fieldsToRead.length&&keys.length?new Uint32Array(data.length):null;
      const groupWidth=keys.length+1+plan.length;
      // 只保留每組起訖列與筆數。索引加一，零表示此組沒有下一筆。
      if(!keys.length)groups.set("",{fields:[],first:0,count:data.length});
      else for(let i=0;i<data.length;i++){
        const fields=keys.map(k=>data[i][k]);
        const key=keys.length===1?fields[0]:stringify(fields);
        let group=groups.get(key);
        if(!group){
          group={fields,first:i,last:i,count:0};
          groups.set(key,group);
        }else if(next)next[group.last]=i+1;
        group.last=i;
        group.count++;
      }
      if((groups.size+Number(!!header))*groupWidth>32768)fail(t[14]);
      return Array.from(groups.values(),({fields,first,count})=>{
        const values=fieldsToRead.map(newStats);
        if(values.length){
          let row=first;
          for(let n=0;n<count;n++){
            for(let i=0;i<values.length;i++){
              const spec=fieldsToRead[i];
              accumulate(values[i],data[row][spec.col],spec);
            }
            row=next?next[row]-1:row+1;
          }
        }
        return [...fields,String(count),...plan.map(({op,index})=>metricText(values[index],op,count))];
      });
    }
    // 先依原始明細計算跨類別統計，避免把各分類的平均或相異值數直接相加。
    const footer=spec.pivot_column_totals&&data.length?["total",...Array(keys.length-2).fill("")]:null;
    if(footer){
      const span=Math.max(1,plan.length);
      for(const row of aggregate(pivot))footer.push(...row.slice(-span));
      if(spec.pivot_totals)footer.push(...aggregate([])[0].slice(-span));
    }
    const totalsByKey=spec.pivot_totals?aggregate(keys.slice(0,-1)):null;
    if(keys.length||plan.length){
      data=aggregate(keys);
      width=keys.length+1+plan.length;
      if(header)header=[...keys.map(i=>header[i]),"count",...plan.map(({op,col})=>op+"_"+(col+1))];
    }
    if(pivot&&header){
      const n=keys.length-1, names=header.slice(0,n), positions=new Map(), columns=new Map();
      const span=Math.max(1,plan.length), suffixes=header.slice(-span);
      let remaining=limit;
      for(const row of data){
        if(!columns.has(row[n])){
          if(!row[n].trim())fail(pivotLabels[2]);
          columns.set(row[n],names.length);
          if(span===1)names.push(row[n]);
          else{
            const bytes=encoder.encode(row[n]).length+1;
            for(const metric of suffixes){
              remaining-=bytes+metric.length;
              if(remaining<0)fail(t[14]);
              names.push(row[n]+"_"+metric);
            }
          }
        }
        const key=stringify(row.slice(0,n));
        if(!positions.has(key))positions.set(key,positions.size);
      }
      if(totalsByKey)names.push(...suffixes.map(name=>"total_"+name));
      if(names.some(name=>!name.trim())||new Set(names).size!==names.length)fail(pivotLabels[2]);
      width=names.length;
      if(footer&&positions.has(stringify(footer.slice(0,n))))fail(footerLabels[2]);
      if((positions.size+1+Number(!!footer))*width>32768)fail(t[14]);
      const matrix=[];
      for(const row of data){
        const fields=row.slice(0,n), index=positions.get(stringify(fields));
        if(index===matrix.length)matrix.push(fields.concat(Array(width-n).fill("")));
        const start=columns.get(row[n]);
        for(let j=0;j<span;j++)matrix[index][start+j]=row[row.length-span+j];
      }
      if(totalsByKey)totalsByKey.forEach((row,i)=>{
        for(let j=0;j<span;j++)matrix[i][width-span+j]=row[row.length-span+j];
      });
      header=names;
      data=matrix;
    }else if(pivot)width=32768; // 尚未載入資料時，欄數須等到實際套用才能確定。
    const sorted=new Set();
    for(const rule of listOf(spec.sort).slice().reverse()){
      const col=column(rule.column), sign=rule.descending?-1:1;
      if(sorted.has(col))invalid();
      sorted.add(col);
      if(rule.numeric){
        data=data.map(row=>({row,key:decimal(row[col])}))
          .sort((a,b)=>compareDecimal(a.key,b.key,sign)).map(item=>item.row);
      }else data.sort((a,b)=>sign*compare(a[col],b[col]));
    }
    if(spec.dedup){
      const cols=indices("columns",spec.dedup), mode=spec.dedup.keep??"first";
      const groups=new Map();
      const spans=data.map((row,i)=>{
        const key=stringify(cols.map(c=>row[c]));
        if(!groups.has(key))groups.set(key,{first:i});
        const span=groups.get(key);
        span.last=i;
        return span;
      });
      data=data.filter((_,i)=>{
        const {first,last}=spans[i];
        if(mode==="single")return first===last;
        if(mode==="repeated")return first!==last;
        return i===(mode==="last"?last:first);
      });
    }
    const series=running.map(id=>[id,indices(id)||[]]);
    const [[,sums],[,deltas],[,parts]]=series, partitionOps=series.slice(running.indexOf("rank")), distance=spec.shift??1;
    if("shift" in spec&&(!distance||!spec.lag&&!spec.lead))fail(runningLabels[16]);
    const calculations=series.filter(([id])=>id!=="partition_by");
    const moving=series.filter(([id])=>id.startsWith("moving_")).flatMap(([id,cols])=>cols.map(col=>[id,col])), span=spec.window??3;
    if("window" in spec&&(!moving.length||!Number.isInteger(spec.window)||span<1||span>32768))fail(runningLabels[7]);
    const extra=calculations.reduce((n,[,fields])=>n+fields.length,0);
    if(!extra&&parts.length)fail(runningLabels[5]);
    if(extra){
      width+=extra;
      if((data.length+Number(!!header)+Number(!!footer))*width>32768)fail(t[14]);
      if(header){
        const names=new Set(header);
        for(const [prefix,fields] of calculations){
          for(const col of fields){
            const name=prefix+"_"+(col+1);
            if(names.has(name))fail(runningLabels[6]);
            header.push(name);
          }
        }
      }
      const balances=new Map(), grouped=partitionOps.some(([,cols])=>cols.length);
      let budget=4*limit;
      for(const row of data){
        const key=stringify(parts.map(i=>row[i]));
        if(!balances.has(key))balances.set(key,{totals:sums.map(newStats),previous:[],
          extremes:new Map(),position:0,moving:moving.map(()=>({...newStats(),values:[],next:0}))});
        const state=balances.get(key);
        if(grouped)(state.rows??=[]).push(row);
        sums.forEach((col,i)=>{
          const total=state.totals[i];
          accumulate(total,row[col],{col,total:true});
          budget-=total.whole.length+total.fraction.length;
          if(budget<0)fail(t[14]);
          row.push(metricText(total,"sum"));
        });
        deltas.forEach((col,i)=>{
          if(isBlank(row[col]))return row.push("");
          const value=decimal(row[col]);
          if(!value)fail(totals[1]+(col+1));
          const before=state.previous[i];
          state.previous[i]=value;
          if(!before)return row.push("");
          const diff=newStats();
          addDecimal(diff,value);
          addDecimal(diff,before,-1);
          row.push(totalText(diff,null));
        });
        const pos=state.position++;
        // 同欄的極值與全距共用單調佇列，空白也推進視窗。
        function extreme(col,value,maximum){
          const id=col*2+Number(maximum);
          if(!state.extremes.has(id))state.extremes.set(id,{values:[],next:0});
          const cursor=state.extremes.get(id), queue=cursor.values;
          if(cursor.pos!==pos){
            cursor.pos=pos;
            if(queue[cursor.next]?.pos<=pos-span)cursor.next++;
            if(cursor.next*2>queue.length){queue.splice(0,cursor.next);cursor.next=0;}
            if(value){
              while(queue.length>cursor.next&&compareDecimal(value,queue.at(-1).value,maximum?-1:1)<=0)queue.pop();
              queue.push({pos,value});
            }
          }
          return queue[cursor.next]?.value;
        }
        moving.forEach(([op,col],i)=>{
          const avg=state.moving[i], queue=avg.values;
          if(op==="moving_distinct"||op==="moving_duplicates"){
            const rolling=state.rolling??=new Map();
            if(!rolling.has(col))rolling.set(col,{values:[],counts:new Map(),filled:0});
            const stats=rolling.get(col), counts=stats.counts;
            // 同一欄在一列只移動一次，空白占位置但不進入計數表。
            if(stats.pos!==pos){
              stats.pos=pos;
              const slot=pos%span, old=stats.values[slot];
              if(old!=null){
                const n=counts.get(old)-1;
                if(n)counts.set(old,n);else counts.delete(old);
                stats.filled--;
              }
              const value=isBlank(row[col])?null:row[col];
              stats.values[slot]=value;
              if(value!==null){
                counts.set(value,(counts.get(value)||0)+1);
                stats.filled++;
              }
            }
            return row.push(String(op==="moving_distinct"?counts.size:stats.filled-counts.size));
          }
          if(op==="moving_blank"||op==="moving_nonblank"){
            const hit=isBlank(row[col])===(op==="moving_blank");
            if(queue[avg.next])avg.count--;
            queue[avg.next]=hit;
            avg.next=(avg.next+1)%span;
            if(hit)avg.count++;
            return row.push(String(avg.count));
          }
          const value=isBlank(row[col])?null:decimal(row[col])||fail(totals[1]+(col+1));
          if(op==="moving_min"||op==="moving_max"||op==="moving_range"){
            const n=extreme(col,value,op!=="moving_min");
            let text;
            if(op==="moving_range"){
              const min=extreme(col,value,false);
              text=n?metricText({min,max:n,count:1},"range"):"";
            }else text=n?decimalText(n):"";
            if((budget-=text.length)<0)fail(t[14]);
            return row.push(text);
          }
          const old=queue[avg.next];
          if(old){
            addDecimal(avg,old,-1);
            avg.count--;
            while(avg.whole.length>1&&avg.whole.at(-1)===0)avg.whole.pop();
            while(avg.fraction.at(-1)===0)avg.fraction.pop();
          }
          if(value){
            addDecimal(avg,value);
            avg.count++;
          }
          avg.values[avg.next]=value;
          avg.next=(avg.next+1)%span;
          if(avg.count)budget-=avg.whole.length+avg.fraction.length;
          if(budget<0)fail(t[14]);
          row.push(metricText(avg,op==="moving_avg"?"avg":"sum"));
        });
      }
      const detailFields=new Map();
      for(const [id,cols] of partitionOps)if(id.startsWith("partition_"))for(const col of cols){
        if(!detailFields.has(col))detailFields.set(col,{col});
        setMetric(detailFields.get(col),id.slice(10));
      }
      let summaryBudget=4*limit;
      for(const {rows} of balances.values()){
        const rankOrders=new Map();
        for(const field of detailFields.values()){
          field.stats=newStats();
          for(const row of rows)accumulate(field.stats,row[field.col],field);
        }
        for(const [id,cols] of partitionOps)for(const col of cols){
          if(id.startsWith("partition_")){
            const value=metricText(detailFields.get(col).stats,id.slice(10),rows.length);
            if((summaryBudget-=encoder.encode(value).length*rows.length)<0)fail(t[14]);
            for(const row of rows)row.push(value);
            continue;
          }
          if(id==="frequency"||id==="occurrence"){
            const counts=new Map();
            for(const row of rows){
              const key=row[col], n=(counts.get(key)||0)+1;
              counts.set(key,n);
              if(id==="occurrence")row.push(String(n));
            }
            if(id==="frequency")for(const row of rows)row.push(String(counts.get(row[col])));
            continue;
          }
          if(id==="lag"||id==="lead"){
            rows.forEach((row,i)=>row.push(rows[i+(id==="lag"?-distance:distance)]?.[col]??""));
            continue;
          }
          let scores=rankOrders.get(col);
          if(!scores){
            scores=[];
            for(const row of rows){
              if(isBlank(row[col]))continue;
              const value=decimal(row[col]);
              if(!value)fail(totals[1]+(col+1));
              scores.push({row,value});
            }
            scores.sort((a,b)=>compareDecimal(a.value,b.value,1));
            rankOrders.set(col,scores);
          }
          for(const row of rows)row.push("");
          const asc=id.endsWith("_asc"), dense=id.startsWith("dense_");
          let n=0,previous;
          for(let i=0;i<scores.length;i++){
            const {row,value}=scores[asc?i:scores.length-1-i];
            if(!i||compareDecimal(previous,value,1))n=dense?n+1:i+1;
            row[row.length-1]=String(n);
            previous=value;
          }
        }
      }
    }
    const selected=indices("columns");
    const start=spec.offset??0;
    if(start||spec.limit!==undefined)data=data.slice(start,start+(spec.limit??data.length));
    if(footer&&data.length)data.push(footer.concat(Array(extra).fill("")));
    if(header)data.unshift(header);
    return selected?data.map(row=>selected.map(i=>row[i])):data;
  }
  const encoder=new TextEncoder(), limit=256*1024;
  let original="", output=null, rows=null;
  const locate=$("locate");
  locate.textContent=lineLabels[2];
  class LineError extends Error {
    constructor(number,field){
      super(lineLabels[1].replace("#",number));
      this.number=number;
      this.field=field;
    }
  }
  let problem=null;
  locate.onclick=()=>{
    if(!problem)return;
    const {field,number}=problem, text=field.value;
    let start=0;
    for(let i=1;i<number;i++)start=text.indexOf("\n",start)+1;
    const end=text.indexOf("\n",start);
    field.focus();
    field.setSelectionRange(start,end<0?text.length:end);
  };
  function status(text,invalid=false){
    if(problem){
      problem.field.removeAttribute("aria-invalid");
      problem.field.removeAttribute("aria-describedby");
      problem=null;
      locate.hidden=true;
    }
    if(text instanceof LineError){
      if(text.field){
        problem=text;
        text.field.setAttribute("aria-invalid","true");
        text.field.setAttribute("aria-describedby","status");
        locate.hidden=false;
      }
      text=text.message;
    }
    caption("status",text);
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
    caption("size","");
    caption("count",encoder.encode(original).length+" B");
    status("");
  }
  // JSON.parse 只驗證語法，按原文讀取欄位可保留大整數、數字欄名順序與重複鍵。
  const jsonTokens=text=>text.matchAll(/"(?:[^"\\]|\\.)*"|[\[\]{},:]|[^\s"\[\]{},:]+/g);
  function readRecords(text,lines,field){
    const names=[],columns=new Map(),data=[names];
    function readObject(text,next){
      const max=Math.floor(32768/(data.length+1));
      if(!max||names.length>max)fail(t[14]);
      const row=[];
      for(let key=next();key[0]!=="}";key=next()){
        if(key[0]===",")continue;
        const name=parseJSON(key[0]);
        if(!columns.has(name)){
          columns.set(name,names.length);
          names.push(name);
        }
        if(names.length>max)fail(t[14]);
        const col=columns.get(name);
        if(row[col]!==undefined)fail(t[13]);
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
        row[col]=raw==="null"?"":raw.startsWith('"')?parseJSON(raw):raw;
      }
      data.push(row);
    }
    if(lines){
      let start=0;
      for(let number=1;start<text.length;number++){
        const end=text.indexOf("\n",start);
        const line=text.slice(start,end<0?text.length:end);
        if(!/^[ \t\r]*$/.test(line)){
          try{
            const item=parseJSON(line);
            if(item===null||typeof item!=="object"||isArray(item))fail(t[13]);
            const tokens=jsonTokens(line);
            tokens.next();
            readObject(line,()=>tokens.next().value);
          }catch(e){
            if(e.message===t[14])throw e;
            throw new LineError(number,field);
          }
        }
        if(end<0)break;
        start=end+1;
      }
    }else{
      if(!isArray(parseJSON(text)))fail(t[13]);
      const tokens=jsonTokens(text);
      const next=()=>tokens.next().value;
      next();
      for(let token=next();token[0]!=="]";token=next()){
        if(token[0]===",")continue;
        if(token[0]!=="{")fail(t[13]);
        readObject(text,next);
      }
    }
    for(const row of data)for(let i=0;i<names.length;i++)row[i]??="";
    return data;
  }
  function writeRecords([names,...data],lines){
    if(new Set(names).size!==names.length||names.some(n=>!n.trim()))fail(t[13]);
    const keys=names.map(n=>stringify(n)+":");
    let bytes=lines?0:2;
    const objects=data.map((row,i)=>{
      const text="{"+row.map((v,j)=>keys[j]+stringify(v)).join(",")+"}";
      bytes+=encoder.encode(text).length+Number(i>0);
      if(bytes>4*1024*1024)fail(recordLabels[2]);
      return text;
    });
    return lines?objects.join("\n"):"["+objects.join(",")+"]";
  }
  function parse(text,fmt,field){
    text=text.replace(/^\uFEFF/,"");
    if(objectFormat(fmt))return readRecords(text,fmt==="jsonl",field);
    if(fmt==="json")return parseJSON(text);
    const sep=fmt==="csv"?",":"\t", data=[];
    let i=0, cells=0;
    while(i<text.length){
      const row=[];
      for(;;){
        if(++cells>32768)fail(t[14]);
        let value="";
        if(text[i]==='"'){
          i++;
          for(;;){
            const end=text.indexOf('"',i);
            if(end<0)fail(t[13]);
            value+=text.slice(i,end);
            i=end+1;
            if(text[i]!=='"')break;
            value+='"'; i++;
          }
        }else{
          const start=i;
          while(i<text.length && text[i]!==sep && text[i]!=="\r" && text[i]!=="\n"){
            if(text[i]==='"')fail(t[13]);
            i++;
          }
          value=text.slice(start,i);
        }
        row.push(value);
        if(text[i]===sep){i++;continue;}
        if(text[i]==="\r"){i++;if(text[i]==="\n")i++;}
        else if(text[i]==="\n")i++;
        else if(i!==text.length)fail(t[13]);
        break;
      }
      data.push(row);
    }
    return data;
  }
  function serialize(data,fmt){
    if(objectFormat(fmt))return writeRecords(data,fmt==="jsonl");
    if(fmt==="json")return stringify(data);
    const sep=fmt==="csv"?",":"\t";
    return data.map(row=>row.map(v=>
      ((!v&&row.length===1)||v.startsWith("\uFEFF")||v.includes(sep)||/["\r\n]/.test(v))
        ? '"'+v.replace(/"/g,'""')+'"' : v).join(sep)).join("\n");
  }
  function summary(){
    const clipped=!$("grid").hidden&&(rows.length>100||rows[0].length>20);
    status(rows.length+" "+t[15]+" × "+rows[0].length+" "+t[16]+(clipped?" · "+t[19]:"")+($("swap").disabled?" · "+(output==="[]"||output===""?q[14]:t[21]):""));
  }
  function checked(text,format,field){
      if(encoder.encode(text).length>limit)fail(t[14]);
      const data=parse(text,format,field);
      if(!isArray(data)||!data.length||!isArray(data[0])||!data[0].length)fail(t[13]);
      const width=data[0].length;
      if(data.length*width>32768)fail(t[14]);
      for(const [i,row] of data.entries()){
        if(!isArray(row)||row.length!==width||row.some(v=>typeof v!=="string"||/[\uD800-\uDFFF]/u.test(v)))
          fail(t[13]+" ("+(i+1)+")");
      }
      return data;
  }
  function joinTables(main){
    const other=checked(reference,$("lookupFormat").value,$("lookup"));
    const mode=$("joinMode").value;
    function columns(id,width){
      const raw=$(id).value.split(",").map(s=>s.trim());
      const indexes=raw.map(s=>Number(s)-1);
      if(raw.some(s=>!/^[1-9][0-9]*$/.test(s))||indexes.some(i=>i>=width)||new Set(indexes).size!==indexes.length)fail(j[9]);
      return indexes;
    }
    const left=columns("leftKeys",main[0].length), right=columns("rightKeys",other[0].length);
    if(left.length!==right.length)fail(j[9]);
    const exclude=new Set(right);
    const fields=mode==="anti"?[]:other[0].map((_,i)=>i).filter(i=>!exclude.has(i));
    const header=main[0].concat(fields.map(i=>other[0][i]));
    const source=$("joinSource").checked;
    if(source)header.push("_source");
    for(const names of [header,other[0]])if(names.some(k=>!k.trim())||new Set(names).size!==names.length)fail(j[11]);
    if(header.length>32768)fail(t[14]);
    function key(row,cols){
      const values=cols.map(i=>row[i]);
      return values.includes("")?null:stringify(values);
    }
    const index=new Map();
    for(let i=1;i<other.length;i++){
      const k=key(other[i],right);
      if(k===null)continue;
      if(index.has(k))fail(j[10]+" "+(i+1));
      index.set(k,other[i]);
    }
    const out=[header];
    const used=["full","right","unmatched"].includes(mode)?new Set():null;
    let remaining=1024*1024;
    function charge(value){
      if(value && (remaining-=encoder.encode(value).length)<0)fail(j[12]);
      return value;
    }
    function append(row,match,side){
      if((out.length+1)*header.length>32768)fail(t[14]);
      if(!row){
        row=Array(main[0].length).fill("");
        left.forEach((column,i)=>row[column]=charge(match[right[i]]));
      }
      const added=fields.map(n=>match?charge(match[n]):"");
      if(source)added.push(charge(side));
      out.push(row.concat(added));
    }
    for(let i=1;i<main.length;i++){
      const match=index.get(key(main[i],left));
      if(match)used?.add(match);
      if(match?(mode==="anti"||mode==="unmatched"):(mode==="inner"||mode==="right"))continue;
      append(main[i],match,match?"both":"left");
    }
    if(used)for(let i=1;i<other.length;i++){
      if(!used.has(other[i]))append(null,other[i],"right");
    }
    return out;
  }
  function convert(validated){
    reset();
    try{
      let data=validated||checked(original,from.value,source);
      const width=data[0].length;
      if(action.value==="join")data=joinTables(data);
      if(action.value==="query"){
        data=query(data,width);
      }
      if(fills.includes(action.value)){
        const horizontal=action.value==="fill_right"||action.value==="fill_left";
        const reverse=action.value==="fill_up"||action.value==="fill_left";
        const lines=horizontal?data.length-1:width,length=horizontal?width:data.length-1;
        let remaining=limit;
        for(let line=0;line<lines;line++){
          let value,bytes;
          for(let step=0;step<length;step++){
            const pos=reverse?length-1-step:step;
            const row=data[1+(horizontal?line:pos)],c=horizontal?pos:line;
            if(!isBlank(row[c])){
              value=row[c];
              bytes=undefined;
            }else if(value!==undefined){
              remaining-=bytes??=encoder.encode(value).length;
              if(remaining<0)fail(fillLabels[4]);
              row[c]=value;
            }
          }
        }
      }
      const op=action.value,clean=op==="clean";
      const narrow=op==="halfwidth";
      const change={
        uppercase:s=>s.toUpperCase(),
        lowercase:s=>s.toLowerCase(),
        compact:s=>s.replace(/\p{White_Space}+/gu," ").replace(/^ | $/g,"")
      }[op];
      if(change||narrow||op==="fullwidth"||clean||op==="trim"){
        const letters=narrow?/[０-９Ａ-Ｚａ-ｚ]/g:/[0-9A-Za-z]/g;
        for(const row of data)for(let c=0;c<width;c++){
          const s=row[c];
          if(change)row[c]=change(s);
          else if(clean||op==="trim"){
            let a=0,b=s.length;
            while(a<b&&" \t\r\n".includes(s[a]))a++;
            while(b>a&&" \t\r\n".includes(s[b-1]))b--;
            row[c]=s.slice(a,b);
          }else row[c]=s.replace(letters,ch=>String.fromCharCode(ch.charCodeAt(0)+(narrow?-0xfee0:0xfee0)));
        }
      }
      if(clean||action.value==="drop_blank_rows"){
        const header=recordHeader();
        data=data.filter((row,i)=>(header&&i===0)||row.some(v=>!isBlank(v)));
        if(!data.length)fail(cleanupLabels[4]);
      }
      if(clean||action.value==="drop_blank_columns"){
        const keep=data[0].map((_,c)=>data.some(row=>!isBlank(row[c])));
        if(!keep.some(Boolean))fail(cleanupLabels[4]);
        data=data.map(row=>row.filter((_,c)=>keep[c]));
      }
      if(action.value==="transpose")data=data[0].map((_,i)=>data.map(row=>row[i]));
      if(action.value==="unique"){
        const seen=new Set();
        data=data.filter(row=>{const key=stringify(row);if(seen.has(key))return false;seen.add(key);return true;});
      }
      showOutput(data,serialize(data,to.value));
    }catch(e){status(e instanceof LineError?e:e.message===cleanupLabels[4]||e.message===fillLabels[4]||e.message===pageLabels[3]||j.slice(9).some(m=>e.message.startsWith(m))||queryError(e.message)||e.message.startsWith(t[13])||e.message===recordLabels[2]||e.message===t[14]?e.message:t[13],true);}
  }
  function showOutput(data,text){
      output=result.value=text;
      if(!data.length){
        refreshExport();
        $("swap").disabled=true;
        status(q[14]);return;
      }
      rows=data;
      const bytes=encoder.encode(output).length;
      caption("size",bytes+" B");
      $("swap").disabled=bytes>limit||(objectFormat(to.value)&&data.length===1);
      refreshExport();
      $("copy").disabled=!bytes;
      $("preview").disabled=false;
      summary();
  }
  $("preview").onclick=()=>{
    const grid=$("grid"), table=grid.querySelector("table");
    if(!table.rows.length){
      const head=table.createTHead().insertRow(), body=table.createTBody();
      function header(row,label,scope){
        const cell=element("th");cell.scope=scope;cell.textContent=label;row.append(cell);
      }
      header(head,"#","col");
      rows[0].slice(0,20).forEach((_,i)=>header(head,i+1,"col"));
      rows.slice(0,100).forEach((values,i)=>{
        const row=body.insertRow();
        if(i===0&&(action.value.startsWith("fill_")||action.value==="join"||action.value==="query"&&$("heading").checked))row.className="heading";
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
    $("export").disabled=loading||!output||encoder.encode(output).length>512*1024||
      /[\x00-\x08\x0B\x0C\x0E-\x1F\x7F-\x9F]/.test(output);
  }
  function filename(name){
    $("filename").hidden=!name;
    caption("filename",$("filename").title=name);
  }
  const settings=$("settings"), draft=$("queryText"), notice=$("queryNotice");
  ["editQuery","queryHint","cancelQuery","applyQuery","copyQuery"].forEach((id,i)=>caption(id,queryLabels[i]));
  caption("queryTitle",queryLabels[0]);
  $("editQuery").onclick=()=>{
    let spec;
    try{spec=readForm();}catch(e){status(e.message,true);return;}
    draft.value=stringify(spec,null,2);
    if(encoder.encode(draft.value).length>32768)draft.value=stringify(spec);
    notice.textContent="";
    settings.showModal();
    draft.focus();draft.select();
  };
  draft.oninput=()=>{notice.textContent="";};
  $("cancelQuery").onclick=()=>settings.close();
  function validatedSpec(apply=false,raw=draft.value){
    try{
      const spec=parseSpec(raw);
      const data=original?checked(original,from.value):[];
      const computed=query(apply||spec.pivot||spec.unpivot?data:[],data[0]?.length||32768,spec);
      if(apply&&original)return {spec,data:computed,text:serialize(computed,to.value)};
      return {spec};
    }catch(e){
      notice.textContent=e instanceof LineError?e.message:[pageLabels[3],queryLabels[6],cmp[9],cmp[10],t[14],t[13]].includes(e.message)||queryError(e.message)?e.message:queryLabels[5];
      return null;
    }
  }
  $("applyQuery").onclick=()=>{
    const applied=validatedSpec(true);
    if(!applied)return;
    setForm(applied.spec);
    settings.close();
    if(original)showOutput(applied.data,applied.text);
  };
  $("copyQuery").onclick=async()=>{
    const spec=validatedSpec()?.spec;
    if(!spec)return;
    const text=stringify(spec);
    try{
      await copyText(text);
      if(settings.open)notice.textContent=t[17];
    }catch{
      draft.focus();draft.select();
      notice.textContent=document.execCommand("copy")?t[17]:t[18];
    }
  };
  if(host){
    const labels=localized("開啟|捨棄目前輸入的資料？|取消|捨棄|無法讀取檔案。",
    "Open|Discard current input?|Cancel|Discard|Could not read file.",
    "開く|入力内容を破棄しますか？|キャンセル|破棄|ファイルを読み込めません。",
    "열기|입력한 내용을 버릴까요?|취소|버리기|파일을 읽을 수 없습니다.");
    const dialog=$("confirm");
    ["open","question","cancel","discard"].forEach((id,i)=>caption(id,labels[i]));
    function allowDiscard(edited=dirty||lookupDirty){
      if(!edited)return true;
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
    async function load(command,refOnly=false){
      if(loading||dialog.open||settings.open){
        if(command==="selected")await host.postMessage("skip-selected").catch(()=>{});
        return;
      }
      loading=$("open").disabled=true;refreshExport();
      try{
        const reply=await host.postMessage(command);
        if(reply==="C")return;
        const end=reply.indexOf("\n");
        if(!reply.startsWith("D\t")||end<3)fail(labels[4]);
        const name=reply.slice(2,end), text=reply.slice(end+1);
        let format=name.split(".").pop().toLowerCase();
        if(format==="ndjson")format="jsonl";
        if(!["csv","tsv","json","jsonl"].includes(format))fail(t[13]);
        if(format==="json"&&/^\s*\[\s*\{/.test(text))format="records";
        const data=checked(text,format);
        const mainOnly=action.value==="join"&&command==="open";
        if(!await allowDiscard(refOnly?lookupDirty:mainOnly?dirty:dirty||lookupDirty))return;
        if(refOnly){
          reference=text;$("lookup").value=text;$("lookupFormat").value=format;
          caption("lookupName",name);lookupDirty=false;reset();return;
        }
        if(mainOnly){
          filename(name);original=text;source.value=text;from.value=format;
          dirty=false;reset();return;
        }
        $("clear").click();
        filename(name);
        original=text;source.value=text;
        from.value=format;to.value=(format==="json"||objectFormat(format))?"csv":"json";
        action.value="convert";
        convert(data);
        $("preview").click();
      }catch(error){
        status(error instanceof LineError?error:[labels[4],t[14]].includes(error.message)?error.message:t[13],true);
      }finally{loading=$("open").disabled=false;refreshExport();}
    }
    const saveLabels=({
      zh:["匯出…","已匯出","檔案已建立，無法確認磁碟同步。","匯出失敗，請確認副檔名符合輸出格式，並使用新檔名。"],
      en:["Export…","Exported","File created. Disk sync unconfirmed.","Export failed. Choose a new name with the selected extension."],
      ja:["書き出す…","書き出しました","ファイル作成済み。同期を確認できません。","出力形式に合う拡張子と新しい名前を指定してください。"],
      ko:["내보내기…","내보냄","파일을 만들었으나 동기화를 확인하지 못했습니다.","출력 형식에 맞는 확장자와 새 파일 이름을 사용하세요."]
    });
    const messages=saveLabels[lang];
    function queryBusy(active){
      loading=active;
      for(const id of ["loadQuery","saveQuery","editQuery","applyQuery","copyQuery","open"])$(id).disabled=active;
      draft.readOnly=active;
      refreshExport();
    }
    $("loadQuery").hidden=false;
    caption("loadQuery",labels[0]);
    $("loadQuery").onclick=async()=>{
      if(loading)return;
      queryBusy(true);
      try{
        const reply=await host.postMessage("query-open");
        if(!settings.open||reply==="C")return;
        const end=reply.indexOf("\n");
        if(!reply.startsWith("D\t")||end<3||!reply.slice(2,end).toLowerCase().endsWith(".json"))fail();
        const raw=reply.slice(end+1).replace(/^\uFEFF/,"");
        if(!validatedSpec(false,raw))return;
        draft.value=raw;
        notice.textContent=reply.slice(2,end);
      }catch{notice.textContent=labels[4];}
      finally{queryBusy(false);}
    };
    caption("saveQuery",messages[0]);
    $("saveQuery").hidden=false;
    $("saveQuery").onclick=async()=>{
      if(loading)return;
      const spec=validatedSpec()?.spec;
      if(!spec)return;
      queryBusy(true);
      const raw=draft.value;
      try{
        const reply=await host.postMessage("table-copy\njson\n"+stringify(spec));
        if(reply==="C"||raw!==draft.value)return;
        if(reply.startsWith("S\t"))notice.textContent=messages[1]+" · "+reply.slice(2);
        else notice.textContent=reply.startsWith("U\t")?messages[2]:messages[3];
      }catch{notice.textContent=messages[3];}
      finally{queryBusy(false);}
    };
    caption("export",messages[0]);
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
        else fail();
      }catch{
        if(output===text&&format===to.value)status(messages[3],true);
      }finally{loading=$("open").disabled=false;refreshExport();}
    };
    $("open").hidden=false;
    $("open").onclick=()=>load("open");
    $("lookupOpen").hidden=false;
    caption("lookupOpen",labels[0]);
    $("lookupOpen").onclick=()=>load("open",true);
    window.addEventListener("agenticos-editor-open",()=>load("selected"));
    window.addEventListener("agenticos-editor-close",async()=>{
      const close=!loading&&!settings.open&&!dialog.open&&await allowDiscard();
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
    lookupDirty=false;reference=$("lookup").value=caption("lookupName","");
    $("lookupFormat").value="csv";$("joinMode").value="left";$("joinSource").checked=false;
    $("leftKeys").value=$("rightKeys").value="1";
    for(const list of ["filters","sorts"])for(const row of rules(list).slice(1))row.remove();
    setDedup();
    $("filterMode").value="all";
    windowRows.value="";
    for(const id of [...metrics,...paging,...running])$(id).value="";
    original=source.value=$("unpivot").value=$("pivot").value=$("group").value=$("columns").value=$("term").value=$("upper").value="";
    savedHeading=null;
    $("pivotColumnTotals").checked=$("pivotTotals").checked=$("heading").checked=false;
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
  async function copyText(text){
      if(host){
        if(await host.postMessage("clip\n"+text)!=="OK")fail();
      }else await navigator.clipboard.writeText(text);
  }
  $("copy").onclick=async()=>{
    const text=output;
    try{
      await copyText(text);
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
      event.preventDefault();
      if(settings.open)$("applyQuery").click();
      else if(!$("confirm").open)convert();
    }
  });
  reset();
})();
