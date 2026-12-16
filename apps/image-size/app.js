"use strict";
(()=>{
  const labels={
    zh:"圖片尺寸計算器|交換|重設|原圖|目標|寬度 (px)|高度 (px)|預設尺寸|自訂|對齊|左上|上|右上|左|置中|右|左下|下|右下|完整顯示|填滿裁切|留白|裁去|左|上|右|下|請輸入 1 至 100000 的整數|旋轉尺寸|目標內的圖片尺寸|原圖保留範圍",
    en:"Image Size Calculator|Swap|Reset|Source|Target|Width (px)|Height (px)|Preset|Custom|Anchor|Top left|Top|Top right|Left|Center|Right|Bottom left|Bottom|Bottom right|Fit|Fill and crop|Padding|Crop|Left|Top|Right|Bottom|Enter integers from 1 to 100000|Rotate dimensions|Image within target|Area kept in source",
    ja:"画像サイズ計算機|入れ替え|リセット|原画像|出力|幅 (px)|高さ (px)|プリセット|カスタム|配置|左上|上|右上|左|中央|右|左下|下|右下|全体を表示|切り抜いて埋める|余白|切り取る量|左|上|右|下|1 から 100000 までの整数を入力してください|縦横を交換|出力内の画像サイズ|原画像で残す範囲",
    ko:"이미지 크기 계산기|교환|초기화|원본|대상|너비 (px)|높이 (px)|사전 설정|사용자 지정|정렬|왼쪽 위|위|오른쪽 위|왼쪽|가운데|오른쪽|왼쪽 아래|아래|오른쪽 아래|전체 맞춤|채우기 및 자르기|여백|잘라낼 부분|왼쪽|위|오른쪽|아래|1에서 100000 사이의 정수를 입력하세요|가로 세로 교환|대상 내 이미지 크기|원본에서 유지할 영역"
  };
  const lang=navigator.language.split("-")[0],t=(labels[lang]||labels.en).split("|");
  const $=id=>document.getElementById(id);
  function add(parent,tag,text=""){
    const node=document.createElement(tag);
    node.textContent=text;
    parent.append(node);
    return node;
  }
  document.documentElement.lang=lang==="zh"?"zh-TW":Object.hasOwn(labels,lang)?lang:"en";
  document.title=document.querySelector("h1").textContent=t[0];
  $("swap").textContent=t[1]; $("reset").textContent=t[2];
  document.querySelector("label[for=preset]").textContent=t[7];
  document.querySelector("label[for=anchor]").textContent=t[9];
  const sizes=["","1280x720","1920x1080","3840x2160","1080x1080","1080x1350","1080x1920","1024x768"];
  sizes.forEach(s=>add($("preset"),"option",s?s.replace("x"," × "):t[8]).value=s);
  const anchors=["top-left","top","top-right","left","center","right","bottom-left","bottom","bottom-right"];
  anchors.forEach((a,i)=>add($("anchor"),"option",t[10+i]).value=a);
  const inputs=[],panels=[];
  for(const [i,id] of ["source","target"].entries()){
    const group=add($("inputs"),"article"),head=add(group,"div"),row=add(group,"div");
    head.className=row.className="row";
    add(head,"h2",t[3+i]);
    const ratio=add(head,"output"),rotate=add(head,"button","↻");
    rotate.title=t[28];rotate.setAttribute("aria-label",t[3+i]+" "+t[28]);
    const fields=["Width","Height"].map((key,j)=>{
      const label=add(row,"label");
      add(label,"span",t[5+j]);
      const input=add(label,"input");
      input.id=id+key;input.inputMode="numeric";input.oninput=render;
      return input;
    });
    rotate.onclick=()=>{[fields[0].value,fields[1].value]=[fields[1].value,fields[0].value];render()};
    inputs.push({fields,ratio});
    const card=add($("results"),"article");
    card.id=i?"crop":"fit";
    add(card,"h2",t[19+i]);
    const stage=add(card,"div");
    stage.className="stage";
    const frame=add(stage,"div"),box=add(frame,"div");
    frame.className="frame";box.className="box";
    panels.push({stage,frame,box,size:add(card,"b"),caption:add(card,"small",t[29+i]),detail:add(card,"small")});
  }
  const gcd=(a,b)=>b?gcd(b,a%b):a;
  function layout(p,W,H,w,h,i){
    const x=Math.floor((W-w)*(i%3)/2),y=Math.floor((H-h)*Math.floor(i/3)/2);
    const {stage,frame,box,size,detail}=panels[p];
    const scale=Math.min((stage.clientWidth-24)/W,(stage.clientHeight-24)/H);
    frame.style.width=Math.max(1,W*scale)+"px";frame.style.height=Math.max(1,H*scale)+"px";
    Object.assign(box.style,{left:x/W*100+"%",top:y/H*100+"%",width:w/W*100+"%",height:h/H*100+"%"});
    size.textContent=w+" × "+h+" px";
    detail.textContent=t[21+p]+" (px) · "+[x,y,W-w-x,H-h-y].map((n,j)=>t[23+j]+" "+n).join(" · ");
  }
  function render(){
    const [[w,h],[a,b]]=inputs.map(({fields,ratio})=>{
      const pair=fields.map(input=>{
        const v=input.value.trim(),n=Number(v),ok=/^[0-9]+$/.test(v)&&n>=1&&n<=100000;
        input.setAttribute("aria-invalid",String(!ok));
        return ok?n:0;
      });
      const d=gcd(...pair);
      ratio.textContent=pair.every(Boolean)?pair.map(n=>n/d).join(":"):"";
      return pair;
    });
    const preset=a+"x"+b;
    $("preset").value=sizes.includes(preset)?preset:"";
    $("results").hidden=!(w&&h&&a&&b);
    $("error").textContent=$("results").hidden?t[27]:"";
    if($("results").hidden)return;
    const round=n=>Math.max(1,Math.round(n)),i=$("anchor").selectedIndex;
    const wide=w*b>=a*h;
    layout(0,a,b,wide?a:round(w*b/h),wide?round(h*a/w):b,i);
    layout(1,w,h,wide?round(a*h/b):w,wide?h:round(b*w/a),i);
  }
  function set(i,pair){inputs[i].fields.forEach((f,j)=>f.value=pair[j])}
  $("swap").onclick=()=>{
    const [s,t]=inputs.map(({fields})=>fields.map(f=>f.value));
    set(0,t);set(1,s);render();
  };
  $("reset").onclick=()=>{set(0,[4032,3024]);set(1,[1920,1080]);$("anchor").value="center";render()};
  $("preset").onchange=()=>{
    if(!$("preset").value){$("targetWidth").select();return}
    set(1,$("preset").value.split("x"));render();
  };
  $("anchor").onchange=render;
  window.addEventListener("resize",render);
  $("reset").click();
})();
