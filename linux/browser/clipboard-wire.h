#pragma once
#include "../input/clipboard.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
  RFB_CLIPBOARD_UTF8 = 1,
  RFB_CLIPBOARD_CAPS = 1u << 24,
  RFB_CLIPBOARD_REQUEST = 1u << 25,
  RFB_CLIPBOARD_NOTIFY = 1u << 27,
  RFB_CLIPBOARD_PROVIDE = 1u << 28,
  RFB_CLIPBOARD_ACTIONS = RFB_CLIPBOARD_REQUEST | RFB_CLIPBOARD_NOTIFY | RFB_CLIPBOARD_PROVIDE,
  RFB_CLIPBOARD_HEADER = 12,
  RFB_CLIPBOARD_WIRE_MAX = 2*CLIPBOARD_CAPACITY+96,
};
void rfb_clipboard_header(uint8_t *message,uint8_t type,unsigned flags,size_t bytes);
size_t rfb_clipboard_encode(uint8_t message[RFB_CLIPBOARD_WIRE_MAX],const char *text);
bool rfb_clipboard_decode(const uint8_t *encoded,size_t bytes,char text[CLIPBOARD_CAPACITY]);
