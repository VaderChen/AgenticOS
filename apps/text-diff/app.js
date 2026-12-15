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
  ["exact","trailing","edges","collapse","all"].forEach((mode,i)=>$("whitespace").add(new Option(spaceLabels[i+1],mode)));
  const left=$("left"), right=$("right"), article=document.querySelector("article"), pre=document.querySelector("pre");
  function lines(s){
    if(s.length>262144 || new TextEncoder().encode(s).length>262144 || s.includes("\0")) throw Error(words[14]);
    const result=s.match(/[^\n]*\n|[^\n]+$/g)||[];
    if(result.length>16384) throw Error(words[14]);
    return result;
  }
  // 與 CLI 相同的 Myers 對角線順序，限制追蹤矩陣的大小。
  const insert=(v,i)=>i===0 || (i<v.length && v[i-1]<v[i]);
  function edits(a,b){
    let start=0,end=0;
    while(start<a.length && a[start]===b[start]) start++;
    while(end<Math.min(a.length,b.length)-start && a[a.length-end-1]===b[b.length-end-1]) end++;
    const n=a.length-start-end,m=b.length-start-end;
    const pack=(ops,coarse=false)=>({ops:" ".repeat(start)+ops+" ".repeat(end),coarse});
    if(n && m && Math.abs(n-m)<=1024){
      const trace=[[0]];
      for(let d=1;d<=Math.min(1024,n+m);d++){
        const v=trace[d-1], next=new Uint32Array(d+1);
        for(let i=0;i<=d;i++){
          let x=insert(v,i)?v[i]:v[i-1]+1,y=x+d-2*i;
          while(x<n && y<m && a[start+x]===b[start+y]){x++;y++;}
          if(x===n && y===m){
            const ops=[];
            for(let j=d-1;j>=0;j--){
              const add=insert(trace[j],i);
              if(!add)i--;
              const prev=trace[j][i];
              ops.push(" ".repeat(x-prev-Number(!add)),add?"+":"-");
              x=prev;
            }
            return pack(ops.reverse().join(""));
          }
          next[i]=x;
        }
        trace.push(next);
      }
    }
    return pack("-".repeat(n)+"+".repeat(m),n>0 && m>0);
  }
  const range=(pos,len)=>len===0?pos+",0":len===1?String(pos+1):(pos+1)+","+len;
  function compare(a,b,context){
    const mode=$("whitespace").value;
    const ignoreCase=$("ignoreCase").checked;
    function normalized(line){
      if(mode==="exact")return line;
      const ending=line.endsWith("\n")?"\n":"";
      let start=0,end=line.length-ending.length;
      if(ending&&line[end-1]==="\r")end--;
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
      chunk.rows=rows;
      chunk.header="@@ -"+range(old,x-old)+" +"+range(now,y-now)+" @@";
      chunk.old=old;
      chunk.before=x-old;
      chunk.after=y-now;
      chunk.include=true;
      pos=chunk.end;
    }
    return {chunks,added,removed,coarse,count:chunks.length};
  }
  const output=$("output"),formats=[
    ["Copy format","Patch","Added lines","Removed lines","Merged text","Copy"],
    ["複製格式","差異檔","新增行","刪除行","合併結果","複製"],
    ["コピー形式","差分","追加行","削除行","マージ結果","コピー"],
    ["복사 형식","패치","추가된 줄","삭제된 줄","병합 결과","복사"]
  ][lang];
  output.setAttribute("aria-label",formats[0]);
  ["patch","added","removed","merged"].forEach((key,i)=>output.add(new Option(formats[i+1],key)));
  $("copy").textContent=formats[5];
  output.onchange=()=>{if(result?.chunks.length)updateSelection();};
  function selectedPatch(chunks){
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
    const patch=["--- a/text\n+++ b/text\n"];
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
  function updateSelection(){
    const {chunks,count}=result;
    $("include").checked=chunks[index].include;
    $("selected").textContent=selectionLabels[3]+" "+count+" / "+chunks.length;
    $("selection").hidden=chunks.length<2;
    $("toggle").textContent=selectionLabels[count===chunks.length?2:1];
    $("copy").disabled=count===0 || (output.value!=="patch" && output.value!=="merged" &&
      !chunks.some(c=>c.include && c[output.value]));
    $("patch").hidden=true;
    $("patch").value="";
    $("message").textContent=result.coarse?words[15]:"";
  }
  $("toggle").onclick=()=>{
    const include=result.count!==result.chunks.length;
    for(const c of result.chunks)c.include=include;
    result.count=include?result.chunks.length:0;
    updateSelection();
  };
  $("include").onchange=()=>{
    const c=result.chunks[index];
    c.include=$("include").checked;
    result.count+=c.include?1:-1;
    updateSelection();
  };
  let result=null,index=0,offset=0;
  function reset(){
    result=null;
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
        cell.textContent=value;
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
    $("prev").disabled=i===0;
    $("next").disabled=i+1===result.chunks.length;
    updateSelection();
    $("status").textContent="+"+result.added+"   −"+result.removed+"   ·   "+(i+1)+" / "+result.chunks.length;
    more();
  }
  function run(){
    reset();
    try{result=compare(lines(left.value),lines(right.value),Number($("context").value));}
    catch(error){$("message").textContent=error.message;return;}
    if(result.chunks.length)show(0);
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
  $("clear").onclick=()=>{left.value=right.value=input.value="";invalidate();reset();left.focus();};
  $("prev").onclick=()=>show(index-1);
  $("next").onclick=()=>show(index+1);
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
