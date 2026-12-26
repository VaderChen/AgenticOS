#define _GNU_SOURCE
#include "../linux/clock/clock-local.h"
#undef NDEBUG
#include <assert.h>
#include <stdlib.h>

int main(void) {
  time_t times[2];
  assert(!setenv("TZ","EST5EDT,M3.2.0/2,M11.1.0/2",1));
  tzset();
  assert(!clock_local_candidates("2026-02-29 12:00",times));
  assert(!clock_local_candidates("2026-01-01 24:00",times));
  assert(!clock_local_candidates("2026-11-01 01:30Z",times));
  assert(!clock_local_candidates("2026-03-08 02:30",times));
  assert(clock_local_candidates("2026-11-01T01:30",times)==2);
  assert(times[1]-times[0]==60);
  time_t early=times[0]*60;
  struct tm utc;
  assert(gmtime_r(&early,&utc) && utc.tm_hour==5 && utc.tm_min==30);
  assert(clock_local_candidates("2028-02-29 09:17",times)==1);
  assert(!setenv("TZ","AEST-10:30AEDT-11,M10.1.0/2,M4.1.0/2",1));
  tzset();
  assert(clock_local_candidates("2026-04-05 01:45",times)==2);
  assert(times[1]-times[0]==30);
  assert(!clock_local_candidates("2026-10-04 02:15",times));
}
