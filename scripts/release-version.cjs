// 同一份版本檔供兩種架構使用。只有啟動新發行時才讀取時鐘。
const fs = require('node:fs');
const path = require('node:path');
const versionFile = path.join(__dirname, '..', 'VERSION');

function fromTime(time) {
    const parts = new Intl.DateTimeFormat('en-GB', {
        timeZone: 'Asia/Taipei', year: '2-digit', month: '2-digit', day: '2-digit',
        hour: '2-digit', minute: '2-digit', hourCycle: 'h23',
    }).formatToParts(time);
    const p = Object.fromEntries(parts.map(({type, value}) => [type, value]));
    return `0.${p.year}.${p.month}${p.day} build ${p.hour}${p.minute}`;
}
function parse(display) {
    const m = /^0\.(\d{2})\.(\d{2})(\d{2}) build (\d{2})(\d{2})$/.exec(display);
    if (!m) throw Error('版本格式必須為 0.YY.MMDD build HHmm');
    const [, yy, month, day, hour, minute] = m;
    const time = new Date(`20${yy}-${month}-${day}T${hour}:${minute}:00+08:00`);
    if (!Number.isFinite(time.getTime()) || fromTime(time) !== display) throw Error('無效的建置日期或時間');
    const prefix = `0.${yy}.${month}${day}`, clock = hour + minute;
    return {display, id: prefix + '-build.' + clock, apk: prefix + '.' + clock + '-r0',
        sequence: Number('20' + yy + month + day + clock)};
}
const current = () => parse(fs.readFileSync(versionFile, 'utf8').trim());
module.exports = {current, parse, fromTime};
if (require.main === module) {
    try {
        const arg = process.argv[2];
        if (arg === '--stamp') {
            const stamp = parse(fromTime(new Date()));
            if (fs.existsSync(versionFile) && current().sequence > stamp.sequence) throw Error('建置時間早於現有版本');
            fs.writeFileSync(versionFile + '.next', stamp.display + '\n');
            fs.renameSync(versionFile + '.next', versionFile);
            console.log(stamp.display);
        } else if (['display','id','apk','sequence'].includes(arg)) console.log(current()[arg]);
        else throw Error('請指定 --stamp、display、id、apk 或 sequence');
    } catch (err) { console.error(err.message); process.exitCode = 1; }
}
