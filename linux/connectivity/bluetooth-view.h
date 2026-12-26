#pragma once
#include <stdbool.h>

enum BluetoothIndicator { BT_UNKNOWN, BT_OFF, BT_ON, BT_SEARCHING, BT_CONNECTED };
enum BluetoothIndicator bluetooth_indicator(void);
void bluetooth_open(void);
void bluetooth_close(void);
void bluetooth_poll(void);
void bluetooth_draw(int width, int height);
bool bluetooth_tap(int x,int y,int width,int height);
bool bluetooth_key(unsigned key,bool down,bool shift);
void bluetooth_scroll(int x,int y,int width,int height,int lines);
void bluetooth_hover(int x,int y,int width,int height);
bool bluetooth_motion(int y,bool down,int width,int height);
bool bluetooth_editing(void);
bool bluetooth_focus_input(int x,int y);
void bluetooth_character(char c);
bool bluetooth_submit(void);
const char *bluetooth_caption(void);
