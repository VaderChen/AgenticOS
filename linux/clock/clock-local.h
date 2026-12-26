#pragma once
#include <string.h>
#include <time.h>

/* 以轉換日前後的本機偏移回推 UTC，再逐項核對。避免 mktime 自動
   修正無效日期或跳時，也能辨識偏移變更幅度不是一小時的地區。 */
static inline int clock_local_candidates(const char *text,time_t minutes[2]) {
  if (strlen(text)!=16 || (text[10]!=' ' && text[10]!='T')) return 0;
  char stamp[17];
  memcpy(stamp,text,sizeof stamp);
  stamp[10]=' ';
  struct tm civil={0};
  const char *end=strptime(stamp,"%Y-%m-%d %H:%M",&civil);
  if (!end || *end || civil.tm_year<71 || civil.tm_year>8099) return 0;
  time_t naive=timegm(&civil);
  int count=0;
  for (int day=-1;day<=1;++day) {
    time_t probe=naive+day*86400;
    struct tm local;
    if (!localtime_r(&probe,&local)) continue;
    time_t utc=naive-local.tm_gmtoff;
    char check[32];
    if (utc%60 || !localtime_r(&utc,&local) ||
        !strftime(check,sizeof check,"%Y-%m-%d %H:%M",&local) || strcmp(check,stamp)) continue;
    if (!count) minutes[count++]=utc/60;
    else if (minutes[0]!=utc/60) {
      minutes[1]=utc/60;
      if (minutes[0]>minutes[1]) {
        time_t tmp=minutes[0]; minutes[0]=minutes[1]; minutes[1]=tmp;
      }
      return 2;
    }
  }
  return count;
}
