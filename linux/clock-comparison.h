#pragma once
#include <stdbool.h>

/* 輸入是同一次取樣的城市時間與 UTC 偏移。以分鐘換算，保留半小時與 45 分時區。 */
static inline bool clock_minutes(const char *s,int *value) {
  for (int i=0;i<5;++i) {
    if (i==2 ? s[i]!=':' : s[i]<'0' || s[i]>'9') return false;
  }
  int hour=(s[0]-'0')*10+s[1]-'0', minute=(s[3]-'0')*10+s[4]-'0';
  if (s[5] || hour>=24 || minute>=60) return false;
  *value=hour*60+minute;
  return true;
}

struct ClockComparison { int difference, days; };

static inline bool clock_compare(const char *time,const char *offset,int local_offset,
                                 struct ClockComparison *result) {
  int city,utc;
  if ((*offset!='+' && *offset!='-') || !clock_minutes(offset+1,&utc) ||
      !clock_minutes(time,&city)) return false;
  int difference=(*offset=='-' ? -utc : utc)-local_offset;
  /* 以城市當日零點為基準，求本機所在日期，負數除法須向下取整。 */
  int local=city-difference;
  result->days=local<0 ? (1439-local)/1440 : -(local/1440);
  result->difference=difference;
  return true;
}
