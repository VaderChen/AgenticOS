"use strict";
// 逐手以正式落子規則核對快取版的合法性、提子、氣數與排名。
const assert=require("node:assert/strict");
const source=require("node:fs").readFileSync(__dirname+"/../apps/games/chess-rules.js","utf8");
const {goMove,adjacent,choices}=Function(source+";return {goMove,adjacent,choices}")();
let seed=1701, checked=0;
for (const n of [9,13,19]) {
    let board=new Uint8Array(n*n);
    const history=new Set([board.join("")]);
    for (let step=0;step<n*n;step++) {
        const side=1+step%2, ranked=[], mid=(n-1)/2;
        for (let at=0;at<board.length;at++) {
            const move=goMove(board,history,at,side,n);
            if (!move) continue;
            const eye=adjacent(at,n).every(i=>board[i]===side);
            const score=(n-Math.abs(at%n-mid)-Math.abs(Math.floor(at/n)-mid))/n+
                (move.captured*24+Math.min(move.own.liberties,6)-(eye?45:0)-
                 (move.own.liberties===1?move.own.stones.length*9:0));
            ranked.push({at,score});
        }
        if (!ranked.length) break;
        const before=board.join("");
        ranked.sort((a,b)=>b.score-a.score||a.at-b.at);
        const actual=()=>choices(board,history,"go",side,n,0).filter(m=>m.at!==-1);
        assert.deepEqual(actual(),ranked);
        checked+=ranked.length;
        seed=(Math.imul(seed,1664525)+1013904223)>>>0;
        const move=goMove(board,history,ranked[seed%ranked.length].at,side,n);
        history.add(move.key);
        if (!(step%13)) assert(!actual().some(m=>m.at===ranked[seed%ranked.length].at));
        assert.equal(board.join(""),before);
        board=move.next;
    }
}
assert(checked>70000);
console.log("三種棋盤候選落子與正式規則一致",checked);
