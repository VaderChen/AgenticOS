"use strict";
function around(index, columns, rows) {
    const x = index % columns, y = Math.floor(index / columns);
    const cells = [];
    for (let row = Math.max(0,y-1); row <= Math.min(rows-1,y+1); row++)
        for (let col = Math.max(0,x-1); col <= Math.min(columns-1,x+1); col++)
            if (row !== y || col !== x) cells.push(row * columns + col);
    return cells;
}
function layMines(columns, rows, count, first, random = Math.random) {
    const board = new Uint8Array(columns * rows);
    const safe = new Set([first,...around(first,columns,rows)]);
    const candidates = Array.from(board.keys()).filter((index) => !safe.has(index));
    for (let placed = 0; placed < count; placed++) {
        const next = placed + Math.floor(random() * (candidates.length - placed));
        [candidates[placed],candidates[next]] = [candidates[next],candidates[placed]];
        board[candidates[placed]] = 9;
    }
    for (let index = 0; index < board.length; index++)
        if (board[index] !== 9) board[index] = around(index,columns,rows).filter((other) => board[other] === 9).length;
    return board;
}
function openArea(start, board, flags, opened, columns, rows) {
    const queue = [start];
    let count = 0;
    for (const index of queue) {
        if (opened[index] || flags[index] || board[index] === 9) continue;
        opened[index] = 1;
        count++;
        if (!board[index]) queue.push(...around(index,columns,rows).filter((other) => !opened[other] && !flags[other]));
    }
    return count;
}

// 推導只讀取已揭露的數字。旗子視為玩家的假設，不檢查旗子底下的答案。
function mineRegion(index, board, flags, opened, columns, rows) {
    if (!opened[index]) return null;
    const covered = [];
    let missing = board[index];
    for (const other of around(index,columns,rows)) {
        if (flags[other]) missing--;
        else if (!opened[other]) covered.push(other);
    }
    return {index,missing,covered};
}
function directClue(region) {
    if (!region) return null;
    const {index,missing,covered} = region;
    if (missing < 0 || missing > covered.length) return {index,action:"conflict",covered:[]};
    if (!covered.length) return null;
    if (missing === 0) return {index,action:"open",covered};
    if (missing === covered.length) return {index,action:"flag",covered};
    return null;
}
function mineClue(...args) {
    return directClue(mineRegion(...args));
}
function findMineClue(board, flags, opened, columns, rows) {
    const regions = [];
    let candidate = null;
    function consider(clue) {
        if (clue && (!candidate || (candidate.action === "flag" && clue.action === "open"))) candidate = clue;
    }
    for (let i = 0; i < opened.length; i++) {
        const region = mineRegion(i,board,flags,opened,columns,rows);
        const clue = directClue(region);
        if (clue?.action === "conflict") return clue;
        consider(clue);
        if (region?.covered.length) regions.push(region);
    }
    const direct = candidate !== null;
    // 兩區相減會消去交集。差值若達上限，多雷側的獨有格全是雷，另一側全安全。
    for (const [i,a] of regions.entries()) for (let j=i+1; j<regions.length; j++) {
        const b = regions[j];
        if (b.index-a.index > 2*columns+2) break;
        if (!a.covered.some(cell=>b.covered.includes(cell))) continue;
        // 同數時以較小區為基準，才能找出較大區獨有的安全格。
        const first = a.missing > b.missing || (a.missing === b.missing && a.covered.length <= b.covered.length);
        const [high,low] = first ? [a,b] : [b,a];
        const extra = high.covered.filter(cell=>!low.covered.includes(cell));
        const delta = high.missing-low.missing;
        const pair = {index:a.index,second:b.index};
        if (delta > extra.length) return {...pair,action:"conflict",covered:[]};
        if (direct || delta !== extra.length) continue;
        const safe = low.covered.filter(cell=>!high.covered.includes(cell));
        if (safe.length) consider({...pair,action:"open",covered:safe});
        if (extra.length) consider({...pair,action:"flag",covered:extra});
    }
    return candidate || (regions.length >= 3 ? linkedMineClue(regions) : null);
}

// 只用數字與相鄰未翻格建立連通區，無需存取棋盤答案。
function linkedMineClue(regions, budget=32768) {
    const owners = new Map();
    for (const r of regions) for (const cell of r.covered) {
        if (!owners.has(cell)) owners.set(cell,[]);
        owners.get(cell).push(r);
    }
    const seen = new Set();
    let best = null;
    function bits(mask) {
        let n=0;
        for (;mask;mask &= mask-1) n++;
        return n;
    }
    for (const first of regions) {
        if (seen.has(first)) continue;
        const pending=[first], component=[], cells=new Set();
        seen.add(first);
        while (pending.length) {
            const r=pending.pop();
            component.push(r);
            for (const cell of r.covered) {
                if (cells.has(cell)) continue;
                cells.add(cell);
                for (const neighbor of owners.get(cell)) {
                    if (seen.has(neighbor)) continue;
                    pending.push(neighbor);
                    seen.add(neighbor);
                }
            }
        }
        if (component.length<3 || cells.size>24) continue;
        const ordered=[...cells].sort((a,b)=>a-b), checks=ordered.map(()=>[]);
        for (const r of component) {
            const mask=r.covered.reduce((m,c)=>m|(1<<ordered.indexOf(c)),0);
            for (let i=0;i<ordered.length;i++) if (mask&(1<<i)) checks[i].push({mask,need:r.missing});
        }
        const full=(1<<ordered.length)-1;
        let canOpen=0, canFlag=0;
        function visit(bit,mines) {
            if (bit===ordered.length) {
                canOpen |= full^mines;
                canFlag |= mines;
                return true;
            }
            const assigned=(2<<bit)-1;
            for (let value=0;value<=1;value++) {
                if (!budget) return false;
                budget--;
                const next=mines|(value<<bit);
                let valid=true;
                for (const {mask,need} of checks[bit]) {
                    const found=bits(mask&next);
                    if (found>need || found+bits(mask&~assigned)<need) { valid=false; break; }
                }
                if (valid && !visit(bit+1,next)) return false;
                if (canOpen===full && canFlag===full) break;
            }
            return true;
        }
        // 搜尋未完成的區域不能用來推薦操作。
        if (!visit(0,0)) break;
        const sources=component.map(r=>r.index).sort((a,b)=>a-b);
        if (!(canOpen|canFlag)) return {sources,action:"conflict",covered:[]};
        for (const [action,excluded] of [["open",canFlag],["flag",canOpen]]) {
            const covered=ordered.filter((_,i)=>!(excluded&(1<<i)));
            if (covered.length && (!best || (best.action==="flag" && action==="open")))
                best={sources,action,covered};
        }
    }
    return best;
}
