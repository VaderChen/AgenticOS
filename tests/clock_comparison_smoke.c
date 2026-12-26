#include "../linux/clock/clock-comparison.h"
#undef NDEBUG
#include <assert.h>

int main(void) {
  struct ClockComparison c;
  assert(clock_compare("21:49","-05:00",480,&c) && c.days==-1 && c.difference==-780);
  assert(clock_compare("00:00","+05:45",330,&c) && c.days==1 && c.difference==15);
  assert(clock_compare("00:15","+05:45",330,&c) && !c.days && c.difference==15);
  assert(clock_compare("23:15","-03:30",-165,&c) && c.days==-1 && c.difference==-45);
  assert(clock_compare("00:00","+14:00",-720,&c) && c.days==2 && c.difference==1560);
  assert(clock_compare("22:00","-12:00",840,&c) && c.days==-2 && c.difference==-1560);
  assert(clock_compare("12:00","+00:00",0,&c) && !c.days && !c.difference);
  assert(!clock_compare("24:00","+00:00",0,&c));
  assert(!clock_compare("12:00","-00:60",0,&c));
  assert(!clock_compare("12:00","",0,&c));
  assert(!clock_compare("","-04:00",0,&c));
}
