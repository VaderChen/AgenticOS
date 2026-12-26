#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <strings.h>

// 事件借用絕對路徑陣列或一段 UTF-8 文字。接收者需要保留資料時自行複製，拖曳不會移動來源。
enum ShareKind { SHARE_FILE, SHARE_IMAGE, SHARE_PDF, SHARE_MEDIA, SHARE_ARCHIVE,
                 SHARE_TABLE, SHARE_SHEET, SHARE_SLIDES, SHARE_DOCUMENT, SHARE_TEXT };
enum SharePhase { SHARE_OFFER, SHARE_DROP };
struct ShareEvent {
  enum SharePhase phase;
  unsigned source;
  const char *const *paths;
  size_t count;
  const char *text; // 非空時 paths 為 NULL 且 count 為 0。
};
static inline enum ShareKind share_kind(const char *path) {
  const char *dot=strrchr(path,'.');
  if (!dot || strchr(dot,'/')) return SHARE_FILE;
  const struct { enum ShareKind kind; const char *extensions; } types[]={
    {SHARE_IMAGE,"png jpg jpeg bmp gif webp svg"},
    {SHARE_MEDIA,"mp3 aac m4a wav flac ogg opus wma aiff mp4 m4v mkv mov avi webm mpg mpeg ts m2ts flv ogv"},
    {SHARE_PDF,"pdf"},{SHARE_ARCHIVE,"zip 7z tar tgz txz tbz tbz2 tzst"},
    {SHARE_TABLE,"csv tsv json"},{SHARE_SHEET,"xlsx"},{SHARE_DOCUMENT,"docx"},{SHARE_SLIDES,"pptx"},
    {SHARE_TEXT,"txt md log xml html css js tsx py sh rs c cpp h yaml yml toml ini conf sql lua go java"}
  };
  for (size_t i=0;i<sizeof types/sizeof *types;i++) {
    for (const char *p=types[i].extensions; *p;) {
      size_t n=strcspn(p," ");
      if (!strncasecmp(dot+1,p,n) && !dot[n+1]) return types[i].kind;
      p+=n;
      if (*p) p++;
    }
  }
  if (dot-path>=4 && !strncasecmp(dot-4,".tar",4) &&
      (!strcasecmp(dot,".gz") || !strcasecmp(dot,".xz") || !strcasecmp(dot,".bz2") || !strcasecmp(dot,".zst")))
    return SHARE_ARCHIVE;
  return SHARE_FILE;
}
// 僅貼上引用後的路徑，不附換行，不經剪貼簿。
static inline bool share_quote(const struct ShareEvent *ev,char *out,size_t capacity) {
  size_t n=0;
  for (size_t i=0;i<ev->count;i++) {
    const unsigned char *p=(const unsigned char *)ev->paths[i];
    if (!p || *p!='/' || capacity-n<4) return false;
    if (i) out[n++]=' ';
    out[n++]='\'';
    for (;*p;p++) {
      if (*p<32 || *p==127) return false;
      size_t bytes=*p=='\''?4:1;
      if (capacity-n<bytes+2) return false;
      if (bytes==4) memcpy(out+n,"'\\''",4);
      else out[n]=(char)*p;
      n+=bytes;
    }
    out[n++]='\'';
  }
  if (!n) return false;
  out[n]=0;
  return true;
}
