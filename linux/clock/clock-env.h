#pragma once
#include <string.h>
#include <unistd.h>

// 在子程序組裝 execve 的精簡環境時，只借用目前的 TZ 項目。
// 未指定時沿用系統預設。空值以及含夏令時間的完整規則都原樣保留。
static inline char *desktop_time_zone_env(void) {
  for (char **var=environ; var && *var; ++var)
    if (!strncmp(*var,"TZ=",3)) return *var;
  return NULL;
}
