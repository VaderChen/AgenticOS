"use strict";

// 一般操作保留一個段落或儲存格，批次操作另限制累計文字量。
class OfficeEditHistory {
  constructor() {
    this.entries = [];
    this.cursor = 0;
  }

  get canUndo() { return this.cursor > 0; }
  get canRedo() { return this.cursor < this.entries.length; }
  get peekUndo() { return this.entries[this.cursor - 1]; }
  get peekRedo() { return this.entries[this.cursor]; }

  [Symbol.iterator]() { return this.entries.values(); }

  clear() {
    this.entries.length = 0;
    this.cursor = 0;
  }

  record(entry) {
    this.entries.length = this.cursor;
    this.entries.push(entry);
    let size = 0;
    for (let i=this.entries.length-1;i>=0;i--) {
      size += this.entries[i].batchSize || 0;
      if (i<this.entries.length-100 || size>4*1024*1024) {
        this.entries.splice(0,i+1);
        break;
      }
    }
    this.cursor = this.entries.length;
  }

  undo(applyEntry) {
    if (!this.canUndo || !applyEntry(this.peekUndo, true)) return false;
    this.cursor--;
    return true;
  }

  redo(applyEntry) {
    if (!this.canRedo || !applyEntry(this.peekRedo, false)) return false;
    this.cursor++;
    return true;
  }
}
