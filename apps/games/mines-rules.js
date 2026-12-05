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
