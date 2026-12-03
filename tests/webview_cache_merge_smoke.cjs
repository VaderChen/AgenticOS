// 以兩套含重複鍵的快取檢查資料、偏移、CRC 及輸出檔保護。參數為已編譯的檢查工具。
const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { spawnSync } = require('node:child_process');
const { crc32 } = require('node:zlib');
const check = path.resolve(process.argv[2]);
const work = fs.mkdtempSync(path.join(os.tmpdir(), 'webview-cache-'));
const magic = Buffer.from('81464f5353494c495a45444200000006', 'hex');
function makeDatabase(name, entries) {
  const data = [magic], index = [magic];
  let position = magic.length;
  for (const [key, value] of entries) {
    const body = Buffer.from(value);
    for (const [target, payload] of [[data, body], [index, Buffer.alloc(8)]]) {
      if (target === index) payload.writeUInt32LE(position + 40);
      const header = Buffer.alloc(56);
      header.write(key.repeat(40), 0, 40, 'ascii');
      header.writeUInt32LE(payload.length, 40);
      header.writeUInt32LE(1, 44);
      header.writeUInt32LE(crc32(payload), 48);
      header.writeUInt32LE(payload.length, 52);
      target.push(header, payload);
    }
    position += 56 + body.length;
  }
  fs.writeFileSync(path.join(work, name + '.foz'), Buffer.concat(data));
  fs.writeFileSync(path.join(work, name + '.idx'), Buffer.concat(index));
}
function run(...args) {
  const result = spawnSync(check, args, {cwd: work, stdio: ['ignore', 'pipe', 'pipe']});
  if (result.error) throw result.error;
  return result.status;
}
try {
  makeDatabase('automatic', [['e', '四'], ['1', '一'], ['7', '原資料']]);
  makeDatabase('tiled', [['a', '三'], ['7', '另一筆同鍵資料']]);
  makeDatabase('expected', [['1', '一'], ['7', '原資料'], ['a', '三'], ['e', '四']]);
  const primary = ['automatic.foz', 'automatic.idx'], secondary = ['tiled.foz', 'tiled.idx'];
  assert.equal(run('--merge', ...primary, ...secondary, 'result.foz', 'result.idx'), 0);
  assert.equal(run('result.foz', 'result.idx'), 0);
  for (const ext of ['foz', 'idx']) {
    assert.deepEqual(fs.readFileSync(path.join(work, 'result.' + ext)), fs.readFileSync(path.join(work, 'expected.' + ext)));
  }
  assert.notEqual(run('--merge', ...primary, ...secondary, 'temporary', 'result.idx'), 0);
  assert.equal(fs.existsSync(path.join(work, 'temporary')), false);
  assert.equal(run('result.foz', 'result.idx'), 0);
  const damagedIndex = fs.readFileSync(path.join(work, 'result.idx'));
  damagedIndex[16 + 48] ^= 1;
  fs.writeFileSync(path.join(work, 'bad-checksum.idx'), damagedIndex);
  assert.notEqual(run('result.foz', 'bad-checksum.idx'), 0);
  fs.truncateSync(path.join(work, 'tiled.foz'), 22);
  assert.notEqual(run('--merge', ...primary, ...secondary, 'bad.foz', 'bad.idx'), 0);
  assert.equal(fs.existsSync(path.join(work, 'bad.foz')), false);
  console.log('兩種快取的去重、逐位元組資料、索引 CRC、截斷資料及覆寫保護通過。');
} finally {
  fs.rmSync(work, {recursive: true});
}
