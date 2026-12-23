"use strict";
(()=>{
  const $=id=>document.getElementById(id);
  const lang=Math.max(0,["en","zh","ja","ko"].indexOf(navigator.language.split("-")[0]));
  document.documentElement.lang=["en","zh-TW","ja","ko"][lang];
  const words=[
    "Text Diff|Swap|Clear|Original|Modified|Context lines|Compare|Copy patch|Previous|Next|More lines|Identical|Copied|Copy failed|Each side accepts up to 256 KiB, 16,384 lines and no NUL.|Large change, middle replaced as a block",
    "文字比對|對調|清除|原文|新版|前後行數|比對|複製差異檔|上一處|下一處|顯示更多行|內容相同|已複製|複製失敗|每側限 256 KiB、16,384 行，不可包含 NUL。|變更多，已將中段整段列為替換",
    "テキスト比較|交換|クリア|元の文|変更後|前後の行数|比較|差分をコピー|前へ|次へ|続きを表示|同じ内容です|コピーしました|コピーできません|各入力は 256 KiB、16,384 行まで、NUL は不可。|変更が多いため中間部分をまとめて置換",
    "텍스트 비교|바꾸기|지우기|원본|수정본|문맥 줄 수|비교|패치 복사|이전|다음|더 보기|동일한 내용|복사됨|복사 실패|각 입력은 최대 256 KiB, 16,384줄이며 NUL은 허용되지 않습니다.|변경이 많아 중간 부분을 한 번에 교체"
  ][lang].split("|");
  document.title=document.querySelector("h1").textContent=words[0];
  ["swap","clear","original","modified","around","compare","copy","prev","next","more"]
    .forEach((id,i)=>$(id).textContent=words[i+1]);
  for(let i=0;i<=20;i++) $("context").add(new Option(String(i),String(i),i===3,i===3));
  $("caseLabel").textContent=["Ignore case","忽略大小寫","大文字と小文字を区別しない","대소문자 무시"][lang];
  const spaceLabels=[
    ["Whitespace","Exact","Ignore trailing spaces","Ignore outer spaces","Collapse spaces","Ignore all spaces","No differences in this mode"],
    ["空白比對","精確比對","忽略行尾空白","忽略首尾空白","合併連續空白","忽略所有空白","此模式下沒有差異"],
    ["空白の比較","完全一致","行末の空白を無視","行頭と行末の空白を無視","連続する空白をまとめる","すべての空白を無視","このモードでは差分なし"],
    ["공백 비교","정확히 비교","줄 끝 공백 무시","줄 양끝 공백 무시","연속 공백 합치기","모든 공백 무시","이 모드에서는 차이 없음"]
  ][lang];
  $("whitespace").setAttribute("aria-label",spaceLabels[0]);
  const [leading,indentLabel]=[
    ["Ignore leading spaces","Indent width"],["忽略行首空白","縮排寬度"],
    ["行頭の空白を無視","インデント幅"],["줄 시작 공백 무시","들여쓰기 너비"]
  ][lang];
  const modes={exact:spaceLabels[1],leading,trailing:spaceLabels[2],edges:spaceLabels[3],
    collapse:spaceLabels[4],all:spaceLabels[5]};
  for(const [mode,label] of Object.entries(modes))$("whitespace").add(new Option(label,mode));
  const stops=document.createElement("optgroup");
  stops.label=indentLabel;
  for(const width of [2,4,8])stops.append(new Option(indentLabel+" · Tab "+width,"tabs"+width));
  $("whitespace").append(stops);
  const left=$("left"), right=$("right"), article=document.querySelector("article"), pre=document.querySelector("pre");
  function lines(s){
    if(s.length>262144 || new TextEncoder().encode(s).length>262144 || s.includes("\0")) throw Error(words[14]);
    const result=s.match(/[^\n]*\n|[^\n]+$/g)||[];
    if(result.length>16384) throw Error(words[14]);
    return result;
  }
  // 與 CLI 共用同一種平手順序。索引以每層第一個可能的刪除數為起點。
  const insert=(v,i)=>i===0 || (i<v.length && v[i-1]<v[i]);
  function edits(a,b,limit=1024){
    let start=0,end=0;
    while(start<a.length && a[start]===b[start]) start++;
    while(end<Math.min(a.length,b.length)-start && a[a.length-end-1]===b[b.length-end-1]) end++;
    const n=a.length-start-end,m=b.length-start-end;
    const pack=(ops,coarse=false)=>({ops:" ".repeat(start)+ops+" ".repeat(end),coarse});
    if(n && m && Math.abs(n-m)<=limit){
      limit=Math.min(limit,n+m);
      const maxRemove=Math.floor((limit+n-m)/2),maxAdd=Math.floor((limit+m-n)/2);
      const trace=[[0]];
      for(let d=1;d<=maxRemove+maxAdd;d++){
        // 兩端的刪除與新增數各有上限。座標最大為 16384 行加 1024 次編輯。
        const first=Math.max(0,d-maxAdd),last=Math.min(d,maxRemove);
        const v=trace[d-1],base=Math.max(0,d-1-maxAdd),next=new Uint16Array(last-first+1);
        for(let i=first;i<=last;i++){
          const k=i-base;
          let x=insert(v,k)?v[k]:v[k-1]+1,y=x+d-2*i;
          while(x<n && y<m && a[start+x]===b[start+y]){x++;y++;}
          if(x===n && y===m){
            const ops=[];
            for(let j=d-1;j>=0;j--){
              const base=Math.max(0,j-maxAdd),add=insert(trace[j],i-base);
              if(!add)i--;
              const prev=trace[j][i-base];
              ops.push(" ".repeat(x-prev-Number(!add)),add?"+":"-");
              x=prev;
            }
            return pack(ops.reverse().join(""));
          }
          next[i-first]=x;
        }
        trace.push(next);
      }
    }
    return pack("-".repeat(n)+"+".repeat(m),n>0 && m>0);
  }
  const range=(pos,len)=>len===0?pos+",0":len===1?String(pos+1):(pos+1)+","+len;
  // 只保留 UTF-16 切點和輸出用的碼點數，避免為長行建立完整字元陣列。
  function annotate(rows,a,b){
    const removed=[],added=[];
    function finish(){
      if(removed.length===added.length)for(let i=0;i<removed.length;i++){
        const old=removed[i],now=added[i],x=old[2],y=now[2];
        let start=1,column=1,end=x.length,last=y.length;
        while(start<end&&start<last&&x.codePointAt(start)===y.codePointAt(start)){
          start+=x.codePointAt(start)>65535?2:1;column++;
        }
        // 反向跨過完整代理對，同一字元不可同時屬於前綴和後綴。
        const prev=(s,k)=>k-(/^[\uDC00-\uDFFF]$/.test(s[k-1])?2:1);
        while(end>start&&last>start){
          const j=prev(x,end),k=prev(y,last);
          if(x.codePointAt(j)!==y.codePointAt(k))break;
          end=j;last=k;
        }
        const old_lf=a[old[0]-1].endsWith("\n"),new_lf=b[now[1]-1].endsWith("\n");
        old.span={start,end,column,now,old_lf,new_lf};
        now.span={start,end:last,old};
      }
      removed.length=added.length=0;
    }
    for(const row of rows){
      switch(row[2][0]){
        case " ":finish();break;
        case "-":removed.push(row);break;
        case "+":added.push(row);break;
      }
    }
    finish();
  }
  function scalarCount(row){
    const {start,end}=row.span;
    let count=0;
    for(let i=start;i<end;count++)i+=row[2].codePointAt(i)>65535?2:1;
    return count;
  }
  function segmentLine(row){
    const {column,now,start,end}=row.span;
    const old_chars=scalarCount(row),new_chars=scalarCount(now);
    const single=coarse=>({segments:[{old_column:column,new_column:column,old_chars,new_chars}],coarse});
    if(!old_chars||!new_chars)return single(false);
    if(old_chars+new_chars>4096)return single(true);
    const {ops,coarse}=edits(Array.from(row[2].slice(start,end)),Array.from(now[2].slice(start,now.span.end)),64);
    if(coarse)return single(true);
    const segments=[];
    let old_column=column,new_column=column,run;
    for(const op of ops){
      if(op===" "){run=null;old_column++;new_column++;continue;}
      if(!run){
        run={old_column,new_column,old_chars:0,new_chars:0};
        segments.push(run);
      }
      if(op==="-"){run.old_chars++;old_column++;}
      else{run.new_chars++;new_column++;}
    }
    return {segments,coarse};
  }
  // 只為目前顯示的行轉換 UTF-16 切點，沿文字單向前進。
  function highlight(cell,row){
    const value=row[2],old=row.span.old||row;
    const {segments}=segmentLine(old);
    let offset=row.span.start,column=old.span.column,previous=0;
    function advance(target){
      while(column<target){offset+=value.codePointAt(offset)>65535?2:1;column++;}
    }
    for(const part of segments){
      advance(row===old?part.old_column:part.new_column);
      cell.append(value.slice(previous,offset));
      const start=offset,mark=document.createElement("mark");
      advance(column+(row===old?part.old_chars:part.new_chars));
      mark.textContent=value.slice(start,offset);
      cell.append(mark);
      previous=offset;
    }
    cell.append(value.slice(previous));
  }
  function compare(a,b,context){
    const mode=$("whitespace").value;
    const ignoreCase=$("ignoreCase").checked;
    const width=mode.startsWith("tabs")?Number(mode.slice(4)):0;
    function normalized(line){
      if(mode==="exact")return line;
      const ending=line.endsWith("\n")?"\n":"";
      let start=0,end=line.length-ending.length;
      if(ending&&line[end-1]==="\r")end--;
      if(width||mode==="leading"){
        let column=0;
        while(start<end&&(line[start]===" "||line[start]==="\t")){
          if(width)column+=line[start]==="\t"?width-column%width:1;
          start++;
        }
        return (width?column+":":"")+line.slice(start,end)+ending;
      }
      if(mode==="all")return line.slice(0,end).replace(/[ \t]/g,"")+ending;
      while(end>0&&(line[end-1]===" "||line[end-1]==="\t"))end--;
      if(mode==="collapse")return line.slice(0,end).replace(/[ \t]+/g," ")+ending;
      if(mode==="edges")while(start<end&&(line[start]===" "||line[start]==="\t"))start++;
      return line.slice(start,end)+ending;
    }
    function key(line){
      const text=normalized(line);
      return ignoreCase?text.toLowerCase():text;
    }
    const {ops,coarse}=mode==="exact"&&!ignoreCase?edits(a,b):edits(a.map(key),b.map(key)), chunks=[];
    let added=0,removed=0;
    for(let i=0;i<ops.length;i++){
      if(ops[i]===" ")continue;
      if(ops[i]==="+")added++;else removed++;
      const start=Math.max(0,i-context),end=Math.min(ops.length,i+context+1);
      const last=chunks[chunks.length-1];
      if(last && start<=last.end)last.end=end;
      else chunks.push({start,end});
    }
    let x=0,y=0,pos=0;
    for(const chunk of chunks){
      x+=chunk.start-pos;y+=chunk.start-pos;
      const old=x,now=y,rows=[];
      chunk.added=chunk.removed=0;
      for(let i=chunk.start;i<chunk.end;i++){
        const op=ops[i],s=op==="+"?b[y]:a[x];
        if(op==="+")chunk.added++;
        if(op==="-")chunk.removed++;
        rows.push([op==="+"?"":++x,op==="-"?"":++y,op+(s.endsWith("\n")?s.slice(0,-1):s)]);
        if(!s.endsWith("\n"))rows.push(["","","\\ No newline at end of file"]);
      }
      if(!coarse)annotate(rows,a,b);
      chunk.rows=rows;
      chunk.header="@@ -"+range(old,x-old)+" +"+range(now,y-now)+" @@";
      chunk.old=old;
      chunk.now=now;
      chunk.before=x-old;
      chunk.after=y-now;
      chunk.include=true;
      pos=chunk.end;
    }
    return {chunks,added,removed,coarse,count:chunks.length,old:a.length,new:b.length};
  }
  const output=$("output"),formats=[
    ["Copy format","Patch","Added lines","Removed lines","Merged text","Copy"],
    ["複製格式","差異檔","新增行","刪除行","合併結果","複製"],
    ["コピー形式","差分","追加行","削除行","マージ結果","コピー"],
    ["복사 형식","패치","추가된 줄","삭제된 줄","병합 결과","복사"]
  ][lang];
  output.setAttribute("aria-label",formats[0]);
  ["patch","added","removed","merged"].forEach((key,i)=>output.add(new Option(formats[i+1],key)));
  output.add(new Option(["Changed lines (JSONL)","變更行號 (JSONL)","変更行番号 (JSONL)","변경된 줄 번호 (JSONL)"][lang],"ranges"));
  output.add(new Option(["Inline changes (JSONL)","行內變更 (JSONL)","行内の変更 (JSONL)","줄 내 변경 (JSONL)"][lang],"spans"));
  $("copy").textContent=formats[5];
  const patchPath=$("patchPath");
  $("pathTitle").textContent=["Git path (optional)","Git 相對路徑（選填）","Git 相対パス（任意）","Git 상대 경로 (선택)"][lang];
  $("pathError").textContent=["Enter a valid project-relative path.","請輸入有效的專案相對路徑。","プロジェクトの相対パスを入力してください。","올바른 프로젝트 상대 경로를 입력하세요."][lang];
  output.onchange=patchPath.oninput=()=>{
    const path=patchPath.value;
    $("pathRow").hidden=output.value!=="patch";
    const invalid=output.value==="patch" && path!=="" &&
      (new TextEncoder().encode(path).length>1024 || /[\x00-\x1f\x7f-\x9f\u2028\u2029\\":]/.test(path) ||
       path.split("/").some(p=>!p || p.trim()!==p || p.endsWith(".") || p.toLowerCase()===".git"));
    patchPath.setAttribute("aria-invalid",String(invalid));
    $("pathError").hidden=!invalid;
    if(result?.chunks.length)updateSelection();
  };
  output.add(new Option(["Change segments (JSONL)","分段變更 (JSONL)","変更箇所 (JSONL)","변경 구간 (JSONL)"][lang],"segments"));
  function selectedPatch(chunks){
    if(["ranges","spans","segments"].includes(output.value)){
      const records=[];
      for(const [i,c] of chunks.entries()){
        if(!c.include)continue;
        let x=c.old+1,y=c.now+1,run=null;
        for(const row of c.rows){
          const op=row[2][0];
          if(output.value!=="ranges"&&row.span){
            if(op==="-"){
              const {column,now,old_lf,new_lf}=row.span;
              records.push({hunk:i+1,old_start:row[0],old_count:1,new_start:now[1],new_count:1,
                column,old_chars:scalarCount(row),new_chars:scalarCount(now),old_lf,new_lf,
                ...(output.value==="segments"?segmentLine(row):{})});
              x++;
            }else y++;
            continue;
          }
          if(op===" "){run=null;x++;y++;continue;}
          if(op!=="+" && op!=="-")continue;
          if(!run){
            run={hunk:i+1,old_start:x,old_count:0,new_start:y,new_count:0};
            records.push(run);
          }
          if(op==="-"){run.old_count++;x++;}
          else{run.new_count++;y++;}
        }
      }
      return records.map(r=>JSON.stringify(r)+"\n").join("");
    }
    if(output.value!=="patch"){
      const merged=output.value==="merged",source=merged?lines(left.value):null;
      const prefix=output.value==="added"?"+":"-",parts=[];
      let copied=0;
      for(const c of chunks){
        if(!c.include)continue;
        if(merged){
          parts.push(source.slice(copied,c.old).join(""));
          copied=c.old+c.before;
        }
        for(let i=0;i<c.rows.length;i++){
          const line=c.rows[i][2];
          if(merged ? ![" ","+"].includes(line[0]) : line[0]!==prefix)continue;
          parts.push(line.slice(1));
          if(c.rows[i+1]?.[2][0]!=="\\")parts.push("\n");
        }
      }
      if(merged)parts.push(source.slice(copied).join(""));
      return parts.join("");
    }
    const path=patchPath.value || "text";
    const patch=["--- a/"+path+"\n+++ b/"+path+"\n"];
    let shift=0;
    for(const c of chunks){
      if(!c.include)continue;
      patch.push("@@ -",range(c.old,c.before)," +",range(c.old+shift,c.after)," @@\n");
      for(const row of c.rows)patch.push(row[2],"\n");
      shift+=c.after-c.before;
    }
    return patch.join("");
  }
  const selectionLabels=[
    ["Include this change","Select all","Clear selection","Selected"],
    ["包含此區塊","全選","全部取消","已選"],
    ["この差分を含める","すべて選択","選択解除","選択済み"],
    ["이 변경 포함","모두 선택","선택 해제","선택됨"]
  ][lang];
  $("includeLabel").textContent=selectionLabels[0];
  const [rangeLabel,invertLabel,hint,invalid]=[
    ["Hunks","Invert","!2-4 excludes 2–4","Use valid, non-overlapping ranges. Esc restores the selection."],
    ["區塊","反選","!2-4 排除第 2 至 4 處","請檢查編號與範圍是否重複或超出界限。按 Esc 還原選取。"],
    ["範囲","選択を反転","!2-4 で 2～4 を除外","番号の範囲と重複を確認してください。Esc で選択を復元します。"],
    ["범위","선택 반전","!2-4 입력 시 2~4 제외","범위와 중복을 확인하세요. Esc 키로 선택을 복원합니다."]
  ][lang];
  const ranges=$("hunks");
  const scope=$("scope");
  const [filterLabel,changed,added,removed,keyword,searchHint,noHits]=[
    ["Select hunks by","Changed lines","Added lines","Removed lines","Find text","Case-sensitive · Esc shows hunk numbers","No matching changes"],
    ["選取區塊方式","全部變更","只搜新增","只搜刪除","搜尋文字","區分大小寫 · Esc 顯示區塊編號","沒有符合的變更"],
    ["差分の選択方法","変更行","追加行のみ","削除行のみ","検索文字列","大文字小文字を区別 · Esc で番号表示","該当する変更なし"],
    ["변경 선택 방식","변경된 줄","추가된 줄만","삭제된 줄만","검색어","대소문자 구분 · Esc로 번호 표시","일치하는 변경 없음"]
  ][lang];
  scope.setAttribute("aria-label",filterLabel);
  const [oldLabel,newLabel,lineHint]=[
    ["Original lines","Revised lines","Changed lines only · !2-4 excludes matching hunks"],
    ["原文行號","新版行號","只比對變更行 · !2-4 排除命中區塊"],
    ["変更前の行番号","変更後の行番号","変更行のみ · !2-4 で該当する差分を除外"],
    ["원본 줄 번호","수정본 줄 번호","변경된 줄만 · !2-4로 해당 변경 제외"]
  ][lang];
  for(const [i,key] of ["ranges","changed","added","removed","old","new"].entries())
    scope.add(new Option([rangeLabel,changed,added,removed,oldLabel,newLabel][i],key));
  const kinds=["insert","delete","replace"];
  const kindLabels=[
    ["Insertions","Deletions","Replacements","Select whole hunks containing this change · Esc shows numbers"],
    ["插入","刪除","替換","選取含此類變更的完整區塊 · Esc 顯示編號"],
    ["挿入","削除","置換","該当する変更を含む差分を選択 · Esc で番号表示"],
    ["삽입","삭제","교체","해당 변경이 포함된 전체 구간 선택 · Esc로 번호 표시"]
  ][lang];
  for(const [i,key] of kinds.entries())scope.add(new Option(kindLabels[i],key));
  function byKind(){return kinds.includes(scope.value);}
  function matchesKind(chunk,kind){
    // 只用未變更行分段。檔尾缺換行的標記不會中斷替換。
    let run=0;
    for(const [,,text] of chunk.rows){
      if(text[0]==="+")run|=1;
      else if(text[0]==="-")run|=2;
      else if(text[0]===" "){
        if(run===kind)return true;
        run=0;
      }
    }
    return run===kind;
  }
  function byLine(){return scope.value==="old"||scope.value==="new";}
  function searching(){return scope.value!=="ranges";}
  function setMode(){
    ranges.parentElement.hidden=byKind();
    ranges.placeholder=searching()&&!byLine()?keyword:"1-3,6";
    ranges.setAttribute("aria-label",byLine()?scope.selectedOptions[0].text:searching()?keyword:rangeLabel);
    $("rangeHint").textContent=byKind()?kindLabels[3]:byLine()?lineHint:searching()?searchHint:hint;
  }
  scope.onchange=()=>{
    if(byKind()){
      setMode();
      $("rangeError").hidden=true;
      ranges.setAttribute("aria-invalid","false");
      const kind=kinds.indexOf(scope.value)+1;
      selectWhere(chunk=>matchesKind(chunk,kind));
      showFirstMatch();
      return;
    }
    if(!searching())syncRanges();
    else{
      setMode();
      ranges.value=ranges.dataset[byLine()?scope.value:"query"]||"";
      ranges.oninput();
    }
    ranges.focus();
  };
  $("invert").textContent=invertLabel;
  $("rangeHint").textContent=hint;
  $("rangeError").textContent=invalid;
  function rangeText(){
    const parts=[],chunks=result.chunks;
    for(let i=0;i<chunks.length;i++){
      if(!chunks[i].include)continue;
      const start=i+1;
      while(chunks[i+1]?.include)i++;
      parts.push(start===i+1?String(start):start+"-"+(i+1));
    }
    return parts.join(",");
  }
  function readRanges(text,count){
    const exclude=text.startsWith("!"),flags=new Uint8Array(count);
    if(!text)return flags;
    for(const field of (exclude?text.slice(1):text).split(",")){
      const match=/^\s*\+?(\d+)(?:\s*-\s*\+?(\d+))?\s*$/.exec(field);
      if(!match)return null;
      const first=Number(match[1]),last=Number(match[2]??match[1]);
      if(first<1 || last>count || last<first)return null;
      for(let n=first;n<=last;n++){
        if(flags[n-1])return null;
        flags[n-1]=1;
      }
    }
    return exclude?flags.map(flag=>1-flag):flags;
  }
  function selectWhere(predicate){
    result.count=0;
    result.chunks.forEach((chunk,i)=>{
      chunk.include=predicate(chunk,i);
      if(chunk.include)result.count++;
    });
  }
  scope.onkeydown=e=>{
    if(byKind()&&e.key==="Escape"){e.preventDefault();syncRanges();ranges.focus();}
  };
  function showFirstMatch(){
    const first=result.chunks.findIndex(c=>c.include);
    if(first>=0)show(first);
    else updateSelection();
  }
  ranges.oninput=()=>{
    if(searching()){
      const query=ranges.value,kind=scope.value;
      ranges.dataset[byLine()?kind:"query"]=query;
      const text=query.trim(),exclude=text.startsWith("!");
      const flags=byLine()&&text?readRanges(exclude?text.slice(1):text,result[kind]):null;
      const error=byLine()&&!!text&&(!flags||text==="!"||text.startsWith("!!"));
      $("rangeError").hidden=!error;
      ranges.setAttribute("aria-invalid",String(error));
      if(error){updateSelection();return;}
      if(byLine()){
        const old=kind==="old";
        selectWhere(chunk=>!flags||chunk.rows.some(([x,y,line])=>
          line[0]===(old?"-":"+")&&flags[(old?x:y)-1])!==exclude);
      }else{
        selectWhere(chunk=>!query || chunk.rows.some(([,,line])=>
          ((line[0]==="+" && kind!=="removed") || (line[0]==="-" && kind!=="added")) &&
          line.slice(1).includes(query)));
      }
      showFirstMatch();
      return;
    }
    const flags=readRanges(ranges.value.trim(),result.chunks.length);
    if(flags)selectWhere((_,i)=>!!flags[i]);
    $("rangeError").hidden=!!flags;
    ranges.setAttribute("aria-invalid",String(!flags));
    updateSelection();
  };
  ranges.onkeydown=e=>{
    if(e.key==="Escape"){e.preventDefault();syncRanges();}
  };
  function syncRanges(){
    scope.value="ranges";
    setMode();
    ranges.value=rangeText();
    ranges.setAttribute("aria-invalid","false");
    $("rangeError").hidden=true;
    updateSelection();
  }
  function adjacent(step){
    for(let i=index+step;i>=0 && i<result.chunks.length;i+=step)
      if(!searching() || result.chunks[i].include)return i;
    return -1;
  }
  function updateSelection(){
    const {chunks,count}=result;
    $("include").checked=chunks[index].include;
    $("selected").textContent=selectionLabels[3]+" "+count+" / "+chunks.length;
    $("selection").hidden=chunks.length<2;
    $("toggle").textContent=selectionLabels[count===chunks.length?2:1];
    $("copy").disabled=!$("pathError").hidden || !$("rangeError").hidden || count===0 || (["added","removed"].includes(output.value) &&
      !chunks.some(c=>c.include && c[output.value]));
    $("patch").hidden=true;
    $("patch").value="";
    $("prev").disabled=adjacent(-1)<0;
    $("next").disabled=adjacent(1)<0;
    const empty=searching() && !count;
    article.hidden=empty;
    $("more").hidden=empty || offset>=chunks[index].rows.length;
    $("message").textContent=empty?noHits:result.coarse?words[15]:"";
  }
  $("toggle").onclick=()=>{
    const include=result.count!==result.chunks.length;
    selectWhere(()=>include);
    syncRanges();
  };
  $("invert").onclick=()=>{
    selectWhere(chunk=>!chunk.include);
    syncRanges();
  };
  $("include").onchange=()=>{
    const c=result.chunks[index];
    c.include=$("include").checked;
    result.count+=c.include?1:-1;
    syncRanges();
  };
  let result=null,index=0,offset=0;
  function reset(){
    result=null;
    delete ranges.dataset.query;delete ranges.dataset.old;delete ranges.dataset.new;
    scope.value="ranges";
    $("patch").hidden=true;
    $("patch").value="";
    pre.replaceChildren();
    article.hidden=$("more").hidden=$("selection").hidden=true;
    $("prev").disabled=$("next").disabled=$("copy").disabled=true;
    $("message").textContent=$("status").textContent="";
  }
  function more(){
    const rows=result.chunks[index].rows,fragment=document.createDocumentFragment();
    const end=Math.min(rows.length,offset+200);
    for(;offset<end;offset++){
      const data=rows[offset],row=document.createElement("div");
      row.className="line "+({"+":"add","-":"remove"}[data[2][0]]||"");
      for(const value of data){
        const cell=document.createElement("span");
        if(data.span&&value===data[2]){
          highlight(cell,data);
        }else cell.textContent=value;
        row.append(cell);
      }
      fragment.append(row);
    }
    pre.append(fragment);
    $("more").hidden=offset>=rows.length;
  }
  function show(i){
    index=i;offset=0;
    pre.replaceChildren();
    article.hidden=false;
    article.scrollTop=article.scrollLeft=0;
    $("range").textContent=result.chunks[i].header;

    updateSelection();
    $("status").textContent="+"+result.added+"   −"+result.removed+"   ·   "+(i+1)+" / "+result.chunks.length;
    more();
  }
  function run(){
    const mode=$("whitespace").value;
    document.documentElement.style.setProperty("--diff-tab-size",mode.startsWith("tabs")?mode.slice(4):"4");
    reset();
    try{result=compare(lines(left.value),lines(right.value),Number($("context").value));}
    catch(error){$("message").textContent=error.message;return;}
    if(result.chunks.length){show(0);syncRanges();}
    else $("status").textContent=left.value===right.value?words[11]:spaceLabels[6];
  }
  const labels=[
    ["Apply patch","Unified diff","Preview","Replace modified text","Cancel","Check the patch and original text.","Empty result"],
    ["套用差異檔","統一格式差異","預覽","取代新版內容","取消","請檢查差異檔格式與原文是否相符。","結果為空白"],
    ["差分を適用","統一形式の差分","プレビュー","変更後の文を置換","キャンセル","差分の形式と元の文を確認してください。","空の結果"],
    ["패치 적용","통합 차이 형식","미리 보기","수정본 바꾸기","취소","패치 형식과 원문을 확인하세요.","빈 결과"]
  ][lang];
  ["apply","patchLabel","preview","accept","cancel"].forEach((id,i)=>$(id).textContent=labels[i]);
  // 只用檔頭識別格式，不存取其中的路徑。
  function patched(text,patch,reverse){
    const source=lines(text),out=[];
    const check=value=>{if(!value)throw Error(reverse?reverseLabels[2]:labels[5]);};
    if(!patch)return text;
    check(patch.length<=2097152 && new TextEncoder().encode(patch).length<=2097152 && !patch.includes("\0"));
    let cursor=0,x=0;
    function read(){
      const end=patch.indexOf("\n",cursor);
      check(end>=0);
      const row=patch.slice(cursor,end+1);
      cursor=end+1;
      return row;
    }
    check(/^--- .+\n$/.test(read()) && /^\+\+\+ .+\n$/.test(read()) && cursor<patch.length);
    const marker="\\ No newline at end of file\n";
    while(cursor<patch.length){
      const h=/^@@ -([0-9]+)(?:,([0-9]+))? \+([0-9]+)(?:,([0-9]+))? @@(?: [^\n]*)?\n$/.exec(read());
      check(h);
      if(reverse)[h[1],h[2],h[3],h[4]]=[h[3],h[4],h[1],h[2]];
      const before=Number(h[2]??1),after=Number(h[4]??1);
      const a=Number(h[1])-Number(before!==0),b=Number(h[3])-Number(after!==0);
      check(a>=x && a+before<=source.length && out.length+a-x===b && b+after<=16384);
      while(x<a)out.push(source[x++]);
      let changed=false;
      while(x<a+before || out.length<b+after){
        const row=read();
        let op=row[0];
        if(reverse && op!==" ")op=op==="+"?"-":op==="-"?"+":op;
        check(" +-".includes(op));
        let value=row.slice(1);
        if(patch.startsWith(marker,cursor)){
          cursor+=marker.length;
          value=value.slice(0,-1);
          check(value.length);
        }
        if(op!=="+")check(x<a+before && source[x++]===value);
        if(op!=="-"){check(out.length<b+after);out.push(value);}
        if(op!==" ")changed=true;
      }
      check(changed);
    }
    while(x<source.length)out.push(source[x++]);
    check(out.every((s,i)=>i===out.length-1 || s.endsWith("\n")));
    const value=out.join("");
    lines(value);
    return value;
  }
  const direction=$("direction"), reverseLabels=[
    ["Direction","Replace original text","Check the patch and modified text."],
    ["套用方向","取代原文內容","請檢查差異檔格式與新版是否相符。"],
    ["適用方向","元の文を置換","差分の形式と変更後の文を確認してください。"],
    ["적용 방향","원본 바꾸기","패치 형식과 수정본을 확인하세요."]
  ][lang];
  $("directionLabel").textContent=reverseLabels[0];
  direction.add(new Option(words[3]+" → "+words[4],"forward"));
  direction.add(new Option(words[4]+" → "+words[3],"reverse"));
  const backward=()=>direction.value==="reverse";
  const dialog=$("applyDialog"),input=$("inputPatch"),preview=$("outputPatch");
  function invalidate(){
    preview.value=$("notice").textContent="";
    $("previewLabel").hidden=$("accept").disabled=true;
  }
  direction.onchange=()=>{
    invalidate();
    $("previewTitle").textContent=words[backward()?3:4];
    $("accept").textContent=backward()?reverseLabels[1]:labels[3];
  };
  $("apply").onclick=()=>{direction.value="forward";direction.onchange();dialog.showModal();input.focus();};
  input.oninput=invalidate;
  $("cancel").onclick=()=>dialog.close();
  $("preview").onclick=()=>{
    invalidate();
    try{
      preview.value=patched(backward()?right.value:left.value,input.value,backward());
      $("previewLabel").hidden=$("accept").disabled=false;
      if(!preview.value)$("notice").textContent=labels[6];
    }catch(error){$("notice").textContent=error.message;}
  };
  $("accept").onclick=()=>{(backward()?left:right).value=preview.value;dialog.close();run();};
  left.oninput=right.oninput=reset;
  $("ignoreCase").onchange=$("whitespace").onchange=$("context").onchange=$("compare").onclick=run;
  $("swap").onclick=()=>{[left.value,right.value]=[right.value,left.value];run();};
  $("clear").onclick=()=>{left.value=right.value=input.value=patchPath.value="";invalidate();reset();output.onchange();left.focus();};
  $("prev").onclick=()=>show(adjacent(-1));
  $("next").onclick=()=>show(adjacent(1));
  $("more").onclick=more;
  $("copy").onclick=async()=>{
    const current=result, patch=selectedPatch(current.chunks);
    let ok=false;
    try{
      const host=window.webkit?.messageHandlers?.documentEditor;
      if(host && new TextEncoder().encode(patch).length>16384){
        $("message").textContent=["Over 16 KiB. Select a smaller section to copy.","超過剪貼簿的 16 KiB 上限，請分段選取複製。","16 KiB を超えています。分割してコピーしてください。","16 KiB를 초과했습니다. 나누어 복사하세요."][lang];
        $("patch").hidden=false;
        $("patch").value=patch;
        $("patch").focus();
        return;
      }
      if(host)ok=await host.postMessage("clip\n"+patch)==="OK";
      else{await navigator.clipboard.writeText(patch);ok=true;}
    }catch{}
    if(result===current)$("message").textContent=words[ok?12:13];
  };
  document.addEventListener("keydown",e=>{
    if(!dialog.open && !e.isComposing && (e.ctrlKey||e.metaKey) && e.key==="Enter"){e.preventDefault();run();}
  });
})();
