"use strict";
(()=>{
  const lang=navigator.language.split("-")[0];
  const labels={
    zh:"畫格記憶體估算器|重設|複製 JSON|常用尺寸|寬度 (px)|高度 (px)|像素格式|列對齊 (B)|緩衝數|每秒幀數|緩衝總量|單一畫格|每秒寫入|補齊|平面|每列資料 (B)|列跨度 (B)|列數|大小 (B)|線性配置估算，每幀寫入一次含補齊的完整畫格。未計入 GPU 分塊、壓縮或額外複本。|請輸入整數，寬高 1–100000、緩衝數 1–16、每秒幀數 1–1000。|已複製|複製失敗",
    en:"Frame Memory|Reset|Copy JSON|Presets|Width (px)|Height (px)|Pixel format|Row alignment (B)|Buffers|Frames per second|All buffers|One frame|Write rate|Padding|Plane|Row data (B)|Stride (B)|Rows|Size (B)|Linear layout, one full write per frame including padding. Excludes GPU tiling, compression and extra copies.|Enter integers for dimensions (1–100000), buffers (1–16) and fps (1–1000).|Copied|Copy failed",
    ja:"フレームメモリ計算|リセット|JSON をコピー|画面サイズ|幅 (px)|高さ (px)|画素形式|行境界 (B)|バッファ数|毎秒フレーム数|バッファ合計|1 フレーム|書き込み速度|パディング|面|行データ (B)|ストライド (B)|行数|容量 (B)|線形配置で余白を含め毎フレーム全体を一度書き込みます。GPU タイル、圧縮、追加コピーを除きます。|整数で寸法 1–100000、バッファ数 1–16、毎秒 1–1000 を入力してください。|コピー済み|コピー失敗",
    ko:"프레임 메모리 계산기|초기화|JSON 복사|해상도|너비 (px)|높이 (px)|픽셀 형식|행 정렬 (B)|버퍼 수|초당 프레임|버퍼 합계|한 프레임|쓰기 속도|패딩|평면|행 데이터 (B)|행 간격 (B)|행 수|크기 (B)|패딩을 포함해 한 프레임 전체를 한 번 쓰는 선형 배치 기준입니다. GPU 타일링, 압축, 추가 복사 제외.|크기 1–100000, 버퍼 수 1–16, 초당 프레임 1–1000의 정수를 입력하세요.|복사됨|복사 실패"
  };
  const t=(labels[lang]||labels.en).split("|");
  document.title=t[0];
  const el=id=>document.getElementById(id);
  document.querySelectorAll("[data-t]").forEach(node=>node.textContent=t[node.dataset.t]);
  const presets=[[1280,720],[1920,1080],[2560,1440],[3840,2160]];
  const formats={rgb565:2,rgb8:3,rgba8:4,rgba16f:8,nv12:1,p010:2};
  for(const key of Object.keys(formats)) el("format").add(new Option(key.toUpperCase(),key));
  for(let a=1;a<=4096;a*=2) el("alignment").add(new Option(String(a),String(a)));
  const buttons=presets.map(([w,h])=>{
    const btn=document.createElement("button");
    btn.textContent=w+"×"+h;
    btn.onclick=()=>{el("width").value=w;el("height").value=h;update()};
    document.querySelector("nav").append(btn);
    return btn;
  });
  const amount=n=>n<1024?n+" B":n<1048576?(n/1024).toFixed(2)+" KiB":(n/1048576).toFixed(2)+" MiB";
  function integer(id,max){
    const v=el(id).value.trim();
    return /^[0-9]+$/.test(v)&&Number(v)<=max?Number(v):0;
  }
  let data;
  function update(){
    const width=integer("width",100000),height=integer("height",100000);
    const buffers=integer("buffers",16),fps=integer("fps",1000);
    const format=el("format").value,alignment=Number(el("alignment").value);
    buttons.forEach((b,i)=>b.setAttribute("aria-pressed",String(presets[i][0]===width&&presets[i][1]===height)));
    const valid=Boolean(width&&height&&buffers&&fps);
    el("error").hidden=valid;
    el("error").textContent=valid?"":t[20];
    el("result").hidden=el("copy").disabled=!valid;
    el("copy").textContent=t[2];
    data=null;
    if(!valid)return;
    const planes=[];
    let frame_bytes=0,padding_bytes=0;
    function plane(name,row_bytes,rows){
      const stride=Math.ceil(row_bytes/alignment)*alignment,bytes=stride*rows;
      planes.push({name,row_bytes,stride,rows,bytes});
      frame_bytes+=bytes;
      padding_bytes+=(stride-row_bytes)*rows;
    }
    const step=formats[format];
    if(format==="nv12"||format==="p010"){
      plane("Y",width*step,height);
      plane("UV",Math.ceil(width/2)*2*step,Math.ceil(height/2));
    }else plane(format.startsWith("rgba")?"RGBA":"RGB",width*step,height);
    const total_bytes=frame_bytes*buffers,write_bytes_per_second=frame_bytes*fps;
    data={width,height,format,alignment,buffers,fps,planes,frame_bytes,padding_bytes,total_bytes,write_bytes_per_second};
    el("total").textContent=amount(total_bytes);
    el("frame").textContent=amount(frame_bytes);
    el("rate").textContent=amount(write_bytes_per_second)+"/s";
    const body=document.querySelector("tbody");
    body.replaceChildren();
    el("legend").children[1].hidden=planes.length===1;
    el("meter").children[1].hidden=planes.length===1;
    planes.forEach((p,i)=>{
      const row=body.insertRow();
      for(const value of [p.name,p.row_bytes,p.stride,p.rows,p.bytes])row.insertCell().textContent=value;
      const payload=p.row_bytes*p.rows;
      el("meter").children[i].style.width=100*payload/frame_bytes+"%";
      el("legend").children[i].textContent=p.name+" "+amount(payload);
    });
    el("legend").children[2].textContent=t[13]+" "+amount(padding_bytes);
  }
  el("copy").onclick=async()=>{
    if(!data)return;
    const value=data;
    let status=21;
    try{
      const host=window.webkit?.messageHandlers?.documentEditor;
      const text=JSON.stringify(value);
      if(host){
        if(await host.postMessage("clip\n"+text)!=="OK")status=22;
      }else await navigator.clipboard.writeText(text);
    }catch{status=22}
    if(value===data)el("copy").textContent=t[status];
  };
  el("reset").onclick=()=>{
    el("format").value="rgba8";el("alignment").value="256";
    el("buffers").value=3;el("fps").value=60;buttons[1].click();
  };
  document.querySelector("main").addEventListener("input",update);
  el("reset").click();
})();
