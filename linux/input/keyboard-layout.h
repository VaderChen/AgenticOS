#pragma once
#include "../ui/controls.h"
#include "keyboard.h"

enum KeyAction { KEY_CHAR, KEY_SHIFT_MODE, KEY_CTRL_MODE, KEY_ERASE, KEY_SYMBOLS, KEY_LANGUAGE, KEY_ACCEPT };
struct TouchKey {
  struct ControlRect box;
  enum KeyAction action;
  char value;
};

static inline int keyboard_inset(int width) {
  return width>1088 ? (width-1080)/2 : 4;
}

/* 權重決定鍵帽的邊界，繪製與觸控共用相同的整數分割。 */
static inline int keyboard_row(struct TouchKey keys[16],const char *text,int row,
                              int width,int top,bool locked) {
  int count=0, weights[16], total=0;
  if (row==4) {
    const enum KeyAction actions[]={KEY_SYMBOLS,KEY_CTRL_MODE,KEY_LANGUAGE,KEY_CHAR,KEY_CHAR,KEY_CHAR,KEY_ACCEPT};
    const char values[]={0,0,0,' ',',','.',0};
    const int sizes[]={3,3,4,7,2,2,3};
    for (int i=0;i<(int)(sizeof actions/sizeof *actions);i++) {
      if (locked && (actions[i]==KEY_LANGUAGE || actions[i]==KEY_CTRL_MODE)) continue;
      keys[count]=(struct TouchKey){.action=actions[i],.value=values[i]};
      weights[count++]=sizes[i];
    }
  } else {
    if (row==3) {
      keys[count]=(struct TouchKey){.action=KEY_SHIFT_MODE};
      weights[count++]=3;
    }
    for (const char *p=text;*p && count<15;p++) {
      keys[count]=(struct TouchKey){.action=KEY_CHAR,.value=*p};
      weights[count++]=2;
    }
    /* 數字列末端保留雙倍寬度的退格鍵，字母末列兩側共用 Shift。 */
    if (row==0 || row==3) {
      keys[count]=(struct TouchKey){.action=row==0 ? KEY_ERASE : KEY_SHIFT_MODE};
      weights[count++]=row==0 ? 4 : 3;
    }
  }
  int margin=keyboard_inset(width)+(width>=540 ? 8 : 2), gap=width>=540 ? 5 : 3;
  int span=width-margin*2+gap;
  int start=top+29, height=KEYBOARD_HEIGHT-35;
  for (int i=0;i<count;i++) total+=weights[i];
  int prefix=0;
  for (int i=0;i<count;i++) {
    int x=margin+span*prefix/total;
    prefix+=weights[i];
    int y=start+height*row/5;
    keys[i].box=(struct ControlRect){x,y,margin+span*prefix/total-x-gap,
                                     start+height*(row+1)/5-y-4};
  }
  return count;
}
