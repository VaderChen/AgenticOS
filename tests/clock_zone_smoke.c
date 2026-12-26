// 在隔離的空白工作目錄中執行，使用實際的 musl 與桌面設定讀寫。
#define CLOCK_TIMER_DIR "."
#define CLOCK_NETWORK_FILE "./network-zone"
#include "../linux/clock/clock-zone.c"
#undef NDEBUG
#include <assert.h>

static int alarms,notifications;
void desktop_invalidate(void) {}
void clock_alarm_zone_changed(void) { ++alarms; }
void notification_clock_zone_changed(void) { ++notifications; }

int main(void) {
  assert(!setenv("AGENTICOS_DEVICE_ZONE","Asia/Taipei",1));
  assert(!setenv("AGENTICOS_ZONE_SOURCE","default",1));
  assert(!setenv("TZ","UTC0",1));
  FILE *f=fopen(ZONE_FILE,"w");
  assert(f && fputs("v1 0 Asia/Tokyo\n",f)>=0 && !fclose(f));
  clock_zone_init();
  assert(!strcmp(clock_zone_local_id(),"Asia/Tokyo"));
  assert(!strcmp(clock_zone_source(),"manual"));
  time_t t=16*3600+60;
  draft.automatic=true;
  struct Reading r=reading(draft,t);
  assert(display_city(draft)==city_id("Asia/Taipei") && !strcmp(r.time,"00:01"));
  assert(!strcmp(r.date,"1970-01-02") && !strcmp(r.offset,"UTC+08:00"));
  assert(!strcmp(getenv("TZ"),"JST-9"));
  f=fopen(CLOCK_NETWORK_FILE,"w");
  assert(f && fputs("Asia/Kathmandu <+0545>-5:45\n",f)>=0 && !fclose(f));
  clock_zone_poll(1);
  assert(!strcmp(clock_zone_local_id(),"Asia/Tokyo") && alarms==0);
  assert(store() && !strcmp(clock_zone_local_id(),"Asia/Taipei") && alarms==1);
  clock_zone_poll(10000);
  assert(!strcmp(clock_zone_local_id(),"Asia/Kathmandu"));
  assert(!strcmp(clock_zone_source(),"network"));
  r=reading(saved,t);
  assert(!strcmp(r.offset,"UTC+05:45") && !strcmp(r.time,"21:46"));
  clock_zone_poll(20000);
  assert(alarms==2 && notifications==2);
  assert(device_city_id(":/usr/share/zoneinfo/Asia/Taipei")==city_id("Asia/Taipei"));
  assert(!unlink(CLOCK_NETWORK_FILE) && !unlink(ZONE_FILE));
  puts("手動轉自動、跨日、網路時區延後更新、分鐘快取、鬧鐘與通知重算通過");
}
