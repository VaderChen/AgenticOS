"use strict";

const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");

function check(file, assertions) {
    const source = fs.readFileSync(path.join(__dirname, "../apps/games", file), "utf8");
    vm.runInNewContext(source + "\n" + assertions, { assert });
}

check("chess-rules.js", `
const go = new Uint8Array([0,1,0,1,2,1,0,0,0]);
const taken = goMove(go,new Set(),7,1,3);
assert.equal(taken.captured,1);
assert.equal(taken.next[4],0);
assert.equal(go[4],2);
assert.equal(goMove(go,new Set([taken.key]),7,1,3),null);
const suicide = new Uint8Array([0,2,0,2,0,2,0,2,0]);
assert.equal(goMove(suicide,new Set(),4,1,3),null);
assert.deepEqual(Array.from(goScore(new Uint8Array([0,0,0,0,1,0,0,0,0]),3)),[9,6.5]);
const board = new Uint8Array(225);
board.fill(1,2,6);
assert.equal(alignment(board,6,1,15).best,5);
const block = choices(board,new Set(),"gomoku",2,15,0)[0];
assert.ok([1,6].includes(block.at) && block.score >= 20000);
board.fill(2,17,21);
const win = choices(board,new Set(),"gomoku",2,15,0)[0];
assert.ok([16,21].includes(win.at) && win.score >= 40000);
for (const size of [11,13,15]) {
    const large = new Uint8Array(size * size);
    large.fill(2,large.length - 5,large.length - 1);
    assert.equal(alignment(large,large.length - 1,2,size).best,5);
}
for (const size of [9,13,19]) {
    const large = new Uint8Array(size * size), corner = large.length - 1;
    large[corner] = 2;
    large[corner - 1] = 1;
    const capture = choices(large,new Set(),"go",1,size,0)[0];
    assert.equal(capture.at,corner - size);
    assert.equal(goMove(large,new Set(),capture.at,1,size).next[corner],0);
}
`);

check("mines-rules.js", `
// 未翻開的格子一律禁止讀取，避免提示偷看答案。
const exposed = [1,0,0,0], markers = [0,0,0,0];
const visible = new Proxy([1], {get(target,key) {
    assert.equal(key,"0");
    return target[key];
}});
const infer = () => findMineClue(visible,markers,exposed,2,2);
assert.equal(infer(),null);
markers[1]=1;
assert.equal(infer().action,"open");
assert.equal(infer().covered.join(","),"2,3");
markers[2]=1;
assert.equal(infer().action,"conflict");
assert.equal(mineClue(0,[3],[0,0,0,0],exposed,2,2).action,"flag");
const first = 40;
const field = layMines(9,9,10,first,() => .42);
assert.equal(field.filter((value) => value === 9).length,10);
assert.equal(field[first],0);
assert.ok(around(first,9,9).every((i) => field[i] !== 9));
const open = new Uint8Array(81), flags = new Uint8Array(81);
const protectedPoint = around(first,9,9)[0];
flags[protectedPoint] = 1;
assert.ok(openArea(first,field,flags,open,9,9) > 1);
assert.equal(open[protectedPoint],0);
assert.equal(openArea(first,field,flags,open,9,9),0);
assert.ok(open.every((opened,i) => !opened || field[i] !== 9));
for (const size of [9,12,16]) {
    const count = Math.round(size * size * .22), corner = size * size - 1;
    const advanced = layMines(size,size,count,corner,() => .42);
    assert.equal(advanced.filter((value) => value === 9).length,count);
    assert.equal(advanced[corner],0);
}
`);

console.log("五子棋連線與進階走法、圍棋提子及禁入、踩地雷起手保護與範圍揭露均通過。");
