#define _DEFAULT_SOURCE
#include "clipboard-wire.h"
#include <string.h>
#include <zlib.h>

enum { CLIPBOARD_RAW_LIMIT = 2*CLIPBOARD_CAPACITY+4 };

static void write_word(uint8_t *out,uint32_t word) {
  out[0] = word >> 24;
  out[1] = word >> 16;
  out[2] = word >> 8;
  out[3] = word;
}

void rfb_clipboard_header(uint8_t *message,uint8_t type,unsigned flags,size_t bytes) {
  message[0] = type;
  memset(message+1,0,3);
  write_word(message+4,0u-(uint32_t)(bytes+4));
  write_word(message+8,flags);
}

size_t rfb_clipboard_encode(uint8_t message[RFB_CLIPBOARD_WIRE_MAX],const char *text) {
  char raw[CLIPBOARD_RAW_LIMIT];
  size_t length = 4;
  for (size_t i=0; i<CLIPBOARD_CAPACITY-1 && text[i]; ++i) {
    if (text[i] == '\n' && (!i || text[i-1] != '\r')) raw[length++] = '\r';
    raw[length++] = text[i];
  }
  raw[length++] = 0;
  write_word((uint8_t *)raw,(uint32_t)length-4);
  z_stream stream = {.next_in=(uint8_t *)raw,.avail_in=(unsigned)length,
                     .next_out=message+RFB_CLIPBOARD_HEADER,.avail_out=RFB_CLIPBOARD_WIRE_MAX-RFB_CLIPBOARD_HEADER};
  size_t bytes = 0;
  if (deflateInit(&stream,Z_BEST_SPEED) == Z_OK) {
    /* TigerVNC 每則文字都建立獨立串流，並以 Z_SYNC_FLUSH 送出。 */
    if (deflate(&stream,Z_SYNC_FLUSH) == Z_OK && !stream.avail_in && stream.avail_out)
      bytes = (size_t)stream.total_out;
    deflateEnd(&stream);
  }
  explicit_bzero(raw,length);
  if (bytes) rfb_clipboard_header(message,6,RFB_CLIPBOARD_PROVIDE|RFB_CLIPBOARD_UTF8,bytes);
  return bytes ? bytes+RFB_CLIPBOARD_HEADER : 0;
}

bool rfb_clipboard_decode(const uint8_t *encoded,size_t bytes,char text[CLIPBOARD_CAPACITY]) {
  uint8_t raw[CLIPBOARD_RAW_LIMIT+1];
  text[0] = 0;
  if (bytes < 4 || bytes > RFB_CLIPBOARD_WIRE_MAX) return false;
  z_stream stream = {.next_in=(uint8_t *)encoded,.avail_in=(unsigned)bytes,
                     .next_out=raw,.avail_out=sizeof raw};
  if (inflateInit(&stream) != Z_OK) return false;
  int result = inflate(&stream,Z_SYNC_FLUSH);
  bool flushed = !memcmp(encoded+bytes-4,"\0\0\xff\xff",4);
  size_t size = (size_t)stream.total_out;
  bool complete = !stream.avail_in && (result == Z_STREAM_END || (result == Z_OK && flushed));
  inflateEnd(&stream);
  if (complete && size >= 5 && size <= CLIPBOARD_RAW_LIMIT) {
    uint32_t length = (uint32_t)raw[0]<<24 | (uint32_t)raw[1]<<16 | (uint32_t)raw[2]<<8 | raw[3];
    if (length == size-4 && !raw[size-1] && !memchr(raw+4,0,length-1))
      clipboard_append(text,CLIPBOARD_CAPACITY,(char *)raw+4);
  }
  explicit_bzero(raw,sizeof raw);
  return *text != 0;
}
