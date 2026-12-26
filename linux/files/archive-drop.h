#pragma once
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <limits.h>

// 路徑只由原生拖放事件提供，網頁只收到檔名和本視窗這一批的識別碼。
struct ArchiveDrop {
  unsigned serial, count;
  char *paths[FILE_PICKER_CHOICE_LIMIT];
};
static void archive_drop_clear(struct ArchiveDrop *batch) {
  while (batch->count) free(batch->paths[--batch->count]);
}
static bool archive_drop_prepare(struct ArchiveDrop *batch,const char *target,
                                 const char *const *paths,size_t count,bool commit) {
  const char *ext=strrchr(target,'.');
  if (!ext || (strcasecmp(ext,".zip") && strcasecmp(ext,".7z")) ||
      !count || count>FILE_PICKER_CHOICE_LIMIT) return false;
  for (size_t i=0;i<count;i++) {
    const char *path=paths[i];
    if (!path || path[0]!='/' || !strcmp(path,target) || strpbrk(path,"\r\n\t") ||
        strlen(path)>=PATH_MAX) return false;
    const char *name=strrchr(path,'/')+1;
    if (!*name || !strcmp(name,".") || !strcmp(name,"..") || strlen(name)>NAME_MAX) return false;
  }
  if (!commit) return true;
  archive_drop_clear(batch);
  if (!++batch->serial) batch->serial=1;
  for (size_t i=0;i<count;i++) {
    char *path=strdup(paths[i]);
    if (!path) { archive_drop_clear(batch); return false; }
    batch->paths[batch->count++]=path;
  }
  return true;
}
static bool archive_drop_matches(const struct ArchiveDrop *batch,const char *request,const char *end) {
  char prefix[32];
  int n=snprintf(prefix,sizeof prefix,"drop %u",batch->serial);
  return batch->count && end && end-request==n && !memcmp(request,prefix,n);
}
static void archive_drop_describe(const struct ArchiveDrop *batch,char *out,size_t capacity) {
  size_t used=(size_t)snprintf(out,capacity,"D\t%u",batch->serial);
  for (unsigned i=0;i<batch->count && used<capacity;i++)
    used+=(size_t)snprintf(out+used,capacity-used,"\n%s",strrchr(batch->paths[i],'/')+1);
}
