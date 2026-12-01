// 產生收音提示音及舊版檔案系統的合成測試資料。執行位置為專案根目錄。
const fs = require('node:fs');
const {gzipSync} = require('node:zlib');
fs.mkdirSync('assets/voice', {recursive:true});
for (const [name, from, to] of [['listen',620,930], ['done',850,530]]) {
    const rate=48000, samples=10080, data=Buffer.alloc(44+samples*4);
    data.write('RIFF'); data.writeUInt32LE(data.length-8,4);
    data.write('WAVEfmt ',8); data.writeUInt32LE(16,16);
    data.writeUInt16LE(1,20); data.writeUInt16LE(2,22);
    data.writeUInt32LE(rate,24); data.writeUInt32LE(rate*4,28);
    data.writeUInt16LE(4,32); data.writeUInt16LE(16,34);
    data.write('data',36); data.writeUInt32LE(samples*4,40);
    const duration=.135;
    for(let i=0;i<samples;i++){
        const t=i/rate-.035;
        if(t<0 || t>duration) continue;
        const env=Math.min(1,t/.012,(duration-t)/.028);
        const v=Math.round(7200*env*Math.sin(2*Math.PI*(from*t+.5*(to-from)*t*t/duration)));
        data.writeInt16LE(v,44+i*4); data.writeInt16LE(v,46+i*4);
    }
    fs.writeFileSync('assets/voice/'+name+'.wav',data);
}
// 固定 AgenticFS v1 格式，避免使用新版磁碟寫入器來產生相容性測試樣本。
function crc(bytes) {
    let value=-1;
    for(const b of bytes) {
        value ^= b;
        for(let i=0;i<8;i++) value=(value>>>1)^((value&1)?0xedb88320:0);
    }
    return (~value)>>>0;
}
const disk=Buffer.alloc(2*1024*1024);
disk.write('AgenticFS-v1');
for(const [sector,kind,path,content] of [[10,2,'/prior',''],[28,1,'/prior/note','移轉前的磁碟內容']]) {
    const r=disk.subarray(sector*512,(sector+1)*512), payload=Buffer.from(content);
    r.write('AFS1'); r.writeUInt32LE(1,8); r.writeUInt32LE(kind,16);
    r.writeUInt32LE(payload.length,20); r.writeUInt32LE(crc(payload),24);
    r.write(path,28); r.writeUInt32LE(crc(r),4); payload.copy(disk,(sector+1)*512);
}
fs.mkdirSync('tests/fixtures/legacy',{recursive:true});
fs.writeFileSync('tests/fixtures/legacy/system-volume.img.gz',gzipSync(disk));
