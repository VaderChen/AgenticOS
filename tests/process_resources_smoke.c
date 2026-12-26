/* 在 Linux 測試容器以同一帳號查詢自己的檔案與本機通訊端。 */
#undef NDEBUG
#include "../linux/monitor/process-view.c"
#include "../linux/input/clipboard.h"
#include "../linux/ui/font.h"
#include "../linux/shell/shell-menu.h"
#include <assert.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>

enum { WIDTH = 960, HEIGHT = 600, DESKTOP_HEIGHT = HEIGHT-LINUX_STATUS_HEIGHT };
static uint32_t frame[WIDTH*HEIGHT], pixels[WIDTH*HEIGHT];
void occlusion_begin(uint32_t *,int,int);
void occlusion_finish(uint32_t *);
void occlusion_draw_scene(void);
struct ControlRect occlusion_hint_box(enum WinId,unsigned);

static void draw(const char *path) {
  occlusion_begin(frame,WIDTH,HEIGHT);
  linux_surface_draw(WIDTH,DESKTOP_HEIGHT);
  occlusion_finish(pixels);
  if (!path) return;
  FILE *file = fopen(path,"wb");
  assert(file);
  fprintf(file,"P6\n%d %d\n255\n",WIDTH,HEIGHT);
  for (size_t i = 0; i < WIDTH*HEIGHT; ++i) {
    fputc(pixels[i]>>16&255,file);
    fputc(pixels[i]>>8&255,file);
    fputc(pixels[i]&255,file);
  }
  assert(!fclose(file));
}

static void tap(int x,int y) {
  const struct Window *w = window_get(WIN_MONITOR);
  assert(linux_surface_tap(w->x+2+x,w->y+36+y,WIDTH,DESKTOP_HEIGHT));
}

static void key(unsigned scan) {
  assert(linux_surface_key(scan,true));
  linux_surface_key(scan,false);
}

static void tap_resource(int left,int right,enum ResourcePage page) {
  assert(has_resource_tab(page));
  if (overview_page()) {
    for (int i=0;i<RESOURCE_END && resources.choice!=page;++i) key(KEY_TAB);
    assert(resources.choice==page);
    key(KEY_ENTER);
  } else {
    struct ControlRect tab=resource_button(left,resource_tabs(right-left),page);
    tap(tab.x+tab.w/2,tab.y+tab.h/2);
  }
}

static void press(unsigned scan) {
  on_key(scan,true);
  on_key(scan,false);
}

static void shortcut(unsigned modifier,unsigned scan) {
  on_key(modifier,true);
  press(scan);
  on_key(modifier,false);
}

static void verify_process_search(int left,int right) {
  enum { SCAN_A = 30 };
  shortcut(KEY_LEFT_CTRL,KEY_F);
  assert(monitor_search_editor() && desktop_clipboard_editor() == monitor_search_editor());
  press(KEY_D);
  assert(!strcmp(monitor_search_editor(),"d") && visible_processes() >= 1);
  press(KEY_BACKSPACE);
  assert(!*monitor_search_editor());

  desktop_select_input(1);
  press(SCAN_A);
  press(KEY_ENTER);
  assert(monitor_search_editor() && !strcmp(monitor_search_editor(),"日"));
  assert(visible_processes() == 1 && visible_process(0)->pid == (unsigned)getpid());
  draw(getenv("AOS_PROC_SEARCH_SCREENSHOT"));

  struct ControlRect clear = clear_search_button(search_field(left,right));
  tap(clear.x+12,clear.y+14);
  assert(monitor_search_editor() && !*monitor_search_editor() && visible_processes() == snapshot()->count);
  desktop_select_input(0);
  clipboard_copy("DESKTOP");
  shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  assert(visible_processes() == 1 && visible_process(0)->pid == (unsigned)getpid());
  press(KEY_ESCAPE);
  assert(!monitor_search_editor() && !*filter.text && !filter.indices);

  struct ControlRect field = search_field(left,right);
  tap(field.x+40,field.y+12);
  assert(monitor_search_editor());
  char pid[24];
  snprintf(pid,sizeof pid,"%u",(unsigned)getpid());
  clipboard_copy(pid);
  shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  press(KEY_ENTER);
  assert(!monitor_search_editor() && !detail_pid && visible_processes() == 1);
  press(KEY_ENTER);
  assert(detail_pid == (unsigned)getpid());
}

static int tree_row_for(unsigned pid) {
  int count = visible_processes();
  assert(tree_ready());
  for (int i = 0; i < count; i++)
    if (visible_process(i)->pid == pid) return i;
  return -1;
}

static void fixture_process(unsigned pid,unsigned parent,unsigned start,int cpu,const char *name) {
  char line[180];
  snprintf(line,sizeof line,"P\t%u\t%u\t%u\tS\t1\t0\t%d\t512\t1024\t1\t%s",pid,start,parent,cpu,name);
  assert(process_view_append(line));
}

static void verify_process_columns(void) {
  const int left=16,right=940,h=410;
  struct ScrollBarInput input={0};
  process_view_reset();
  order=BY_PID;
  descending=false;
  process_view_begin();
  assert(process_view_append("P\t2\t51\t3\tS\t1\t0\t0\t8\t32\t10\ttwo"));
  assert(process_view_append("P\tfaults\t2\t51\t3\t4294967297"));
  assert(process_view_append("P\t3\t50\t0\tS\t1\t0\t0\t12\t48\t10\tthree"));
  assert(process_view_append("P\tfaults\t3\t50\t4294967296\t0"));
  assert(process_view_append("P\t4\t52\t0\tS\t1\t0\t0\t4\t16\t86403\tfour"));
  assert(process_view_append("P\tfaults\t4\t51\t1\t1")); // 啟動刻度不符
  assert(process_view_append("U\t5"));
  process_view_end();
  char text[48];
  assert(!strcmp(metric_text(text,sizeof text,BY_AGE,&current.rows[0],150,100),"0:00:00"));
  assert(!strcmp(metric_text(text,sizeof text,BY_AGE,&current.rows[0],151,100),"0:00:01"));
  assert(!strcmp(metric_text(text,sizeof text,BY_AGE,&current.rows[0],1,100),"—"));
  assert(!strcmp(metric_text(text,sizeof text,BY_AGE,&current.rows[0],151,0),"—"));
  assert(!strcmp(metric_text(text,sizeof text,BY_MAJOR,&current.rows[1],0,0),"0"));
  assert(!strcmp(metric_text(text,sizeof text,BY_MAJOR,&current.rows[2],0,0),"—"));
  assert(!strcmp(metric_text(text,sizeof text,BY_CPU_TIME,&current.rows[2],0,0),"24:00:03"));
  assert(!strcmp(metric_text(text,sizeof text,BY_CPU_TIME,&current.rows[3],0,0),"—"));
  select_process_row(0,h);
  struct ControlRect bar=process_column_bar(left,right,h);
  struct ControlRect button=control_segment(bar,TIME_COLUMNS,COLUMN_SETS);
  process_view_tap(button.x+8,button.y+6,left,right,h);
  assert(column_set==TIME_COLUMNS && order==BY_AGE && descending && current.rows[0].pid==3);
  struct Columns c=columns(left,right-24);
  process_view_tap(c.rss+4,HEAD_Y+5,left,right,h);
  assert(!descending && current.rows[0].pid==4 && current.rows[3].pid==5);
  process_view_tap(c.cpu+4,HEAD_Y+5,left,right,h);
  assert(order==BY_CPU_TIME && descending && current.rows[0].pid==4 && current.rows[1].pid==2);
  assert(selected_list_process()->pid==2);
  assert(process_view_key(KEY_F6,true,right-left,h) && column_set==FAULT_COLUMNS);
  assert(order==BY_MAJOR && current.rows[0].pid==2);
  process_view_tap(c.rss+4,HEAD_Y+5,left,right,h);
  assert(current.rows[0].pid==3 && current.rows[2].pid==4 && current.rows[3].pid==5);
  process_view_tap(c.cpu+4,HEAD_Y+5,left,right,h);
  assert(order==BY_MINOR && descending && current.rows[0].pid==3);
  strcpy(filter.text,"pid:2,3");
  assert(visible_processes()==2);
  assert(process_view_key(KEY_F6,false,right-left,h) && tree.enabled);
  for (int lang=0;lang<4;++lang) {
    desktop_set_language(lang);
    for (int width=300;width<=920;width+=155) {
      for (int i=0;i<COLUMN_SETS;++i) {
        struct ControlRect group=process_column_bar(left,left+width,h);
        struct ControlRect segment=control_segment(group,i,COLUMN_SETS);
        assert(segment.x>=left && segment.x+segment.w<=left+width);
        process_view_tap(segment.x+8,segment.y+8,left,left+width,h);
        assert((int)column_set==i && visible_processes()==2 && tree_ready());
        assert(visible_process(0)->pid==3 && visible_process(1)->pid==2);
        assert(order==(i==TIME_COLUMNS ? BY_CPU_TIME : i==FAULT_COLUMNS ? BY_MINOR : BY_PID));
        process_view_draw(left,left+width,h,false,"",&input);
      }
    }
  }
  change_columns(USAGE_COLUMNS,h);
  toggle_tree_view();
  process_view_reset();
}

static void verify_state_filters(void) {
  const int left=16,right=740,h=300;
  process_view_reset();
  order=BY_PID;
  descending=false;
  process_view_begin();
  const char states[]="RStTIDZ";
  for (unsigned i=0;states[i];++i) {
    char line[100];
    snprintf(line,sizeof line,"P\t%u\t10\t0\t%c\t1\t0\t25\t512\t1024\t1\tjob%u\t%u",i+1,states[i],i,i%2 ? 1000u : 0u);
    assert(process_view_append(line));
    if (i==1) {
      assert(process_view_append("P\tjob\t2\t10\t41\t31"));
      assert(process_view_append("P\tjob\t2\t9\t99\t99"));
      assert(process_view_append("P\tjob\t1\t10\t99\t99"));
      assert(process_view_append("P\tjob\t2\t10\t99\tbad"));
      assert(process_view_append("P\tfaults\t2\t10\t4294967296\t0"));
      assert(process_view_append("P\tfaults\t2\t9\t1\t7"));
      assert(process_view_append("P\tfaults\t1\t10\t1\t7"));
      assert(process_view_append("P\tfaults\t2\t10\t1\tinvalid"));
    }
  }
  char hidden[]="U\t8";
  assert(process_view_append(hidden));
  process_view_end();
  const int width=right-left;
  assert(process_view_key(KEY_DOWN,false,width,h) && selected_list_process()->pid==1);
  assert(process_view_key(KEY_END,false,width,h) && selected_list_process()->pid==8 && first>0);
  assert(process_view_key(KEY_PAGEUP,false,width,h) && selected_list_process()->pid==4);
  assert(process_view_key(KEY_HOME,false,width,h) && !first);
  assert(process_view_key(KEY_DOWN,false,width,h) && selected_list_process()->pid==2);
  actions_available=true;
  assert(process_view_key(KEY_TAB,false,width,h) && process_view_menu_open());
  assert(process_view_key(KEY_TAB,true,width,h) && filter.menu_focus==PROCESS_FILTERS);
  assert(process_view_key(KEY_DOWN,false,width,h) && !filter.menu_focus);
  assert(process_view_key(KEY_DELETE,false,width,h) && !process_view_confirming() && !detail_pid);
  assert(process_view_key(KEY_F7,false,width,h) && !process_view_confirming() && !detail_pid);
  assert(process_view_key(KEY_ESCAPE,false,width,h) && !process_view_menu_open());
  assert(selected_list_process()->pid==2);
  assert(process_view_key(KEY_TAB,false,width,h));
  assert(process_view_key(KEY_DOWN,false,width,h));
  assert(process_view_key(KEY_ENTER,false,width,h) && !detail_pid && !filter.menu);
  assert(filter.state==PROCESS_RUNNING && visible_processes()==1 && !selected_list_process());
  assert(process_view_back());
  assert(process_view_key(KEY_TAB,false,width,h));
  assert(process_view_key(KEY_END,false,width,h));
  assert(process_view_key(KEY_SPACE,false,width,h) && tree.enabled);
  assert(process_view_key(KEY_DOWN,false,width,h));
  assert(process_view_key(KEY_DOWN,false,width,h));
  assert(selected_list_process()->pid==2);
  assert(process_view_key(KEY_F7,false,width,h) && process_view_confirming() && detail_pid==2);
  assert(process_view_key(KEY_ESCAPE,false,width,h) && !process_view_confirming());
  assert(process_view_back() && !detail_pid);
  assert(process_view_key(KEY_F6,false,width,h) && !tree.enabled && !selected_list_process());
  actions_available=false;
  struct Columns c=columns(left,right-24);
  for (int i=0;i<2;++i) {
    process_view_tap(c.state+6,HEAD_Y+10,left,right,h);
    assert(order==BY_STATE && descending==(i!=0));
    assert(visible_processes()==8 && visible_process(7)->pid==8);
    assert(visible_process(0)->state==(i ? 'I' : 'R'));
  }
  assert(c.wide);
  for (int i=0;i<2;++i) {
    process_view_tap(c.user+6,HEAD_Y+10,left,right,h);
    assert(order==BY_UID && descending==(i!=0));
    assert(visible_processes()==8 && !visible_process(7)->has_uid);
    assert(visible_process(0)->pid==(i ? 2u : 1u));
  }
  process_view_tap(c.user+6,LIST_Y+10,left,right,h);
  assert(!strcmp(filter.text,"uid:1000") && visible_processes()==3);
  strcpy(filter.text,"uid:1000 JOB1");
  assert(visible_processes()==1 && visible_process(0)->pid==2);
  strcpy(filter.text,"uid:1000 4");
  assert(visible_processes()==1 && visible_process(0)->pid==4);
  strcpy(filter.text,"uid:1000 pid:1");
  assert(!visible_processes());
  strcpy(filter.text,"name:job");
  assert(visible_processes()==7);
  process_view_tap(c.user+6,LIST_Y+10,left,right,h);
  assert(!strcmp(filter.text,"uid:1000 name:job") && visible_processes()==3);
  strcpy(filter.text,"uid:1000 rss>=512KiB PGID:41");
  assert(visible_processes()==1);
  strcpy(filter.text,"SID:31");
  assert(visible_processes()==1);
  strcpy(filter.text,"uid:1000 PID:2,4,2,1");
  assert(visible_processes()==2);
  strcpy(filter.text,"pgid:99,41,41");
  assert(visible_processes()==1);
  strcpy(filter.text,"sid:31,99");
  assert(visible_processes()==1);
  strcpy(filter.text,"ppid:0,0");
  assert(visible_processes()==7);
  strcpy(filter.text,"pid:1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16");
  assert(visible_processes()==8);
  const char *invalid_jobs[]={"pid:1,","pid:,1","pid:1,,2","pid:1, 2","pid:1,4294967296",
    "pid:1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17","sid:0","pgid:0","pgid:99","sid:99","sid:-1","pgid:","sid:4294967296"};
  for (unsigned i=0;i<sizeof invalid_jobs/sizeof *invalid_jobs;i++) {
    strcpy(filter.text,invalid_jobs[i]);
    assert(!visible_processes());
  }
  strcpy(filter.text,"ppid:0");
  assert(visible_processes()==7);
  strcpy(filter.text,"UID:0");
  assert(visible_processes()==4);
  strcpy(filter.text,"uid:4294967296");
  assert(!visible_processes());
  assert(process_view_back());
  struct ControlRect trigger=process_filter_button(left,right),popup=process_filter_popup(left,right,h);
  assert(popup.y+popup.h<=h && popup.x+popup.w<=right);
  for (int i=1;i<PROCESS_FILTERS;++i) {
    process_view_tap(trigger.x+6,trigger.y+6,left,right,h);
    assert(filter.menu);
    struct ControlRect row=process_filter_row(popup,i);
    process_view_tap(row.x+6,row.y+6,left,right,h);
    assert(!filter.menu && visible_processes()==(i==PROCESS_STOPPED ? 2 : 1));
    assert((int)process_state_group(visible_process(0)->state)==i);
    strcpy(filter.text,"job");
    assert(visible_processes()==(i==PROCESS_UNKNOWN ? 0 : i==PROCESS_STOPPED ? 2 : 1));
    assert(process_view_back() && !*filter.text);
    assert(process_view_back() && visible_processes()==8);
  }
  order=BY_PID;
  descending=false;
  strcpy(filter.text,"uid:1000 MINFLT>=4294967296 majflt<=0 job");
  assert(visible_processes()==1 && visible_process(0)->pid==2);
  strcpy(filter.text,"majflt>=0");
  assert(visible_processes()==1);
  strcpy(filter.text,"minflt<=4294967295");
  assert(!visible_processes());
  struct Process sample={.state='S',.cpu=-1,.rss=UINT64_MAX};
  strcpy(filter.text,"Nice>=-20 NICE<=-1");
  assert(!process_matches(&sample,process_filter()));
  sample.nice=-20;
  assert(process_matches(&sample,process_filter()));
  sample.nice=-1;
  assert(process_matches(&sample,process_filter()));
  sample.nice=19;
  strcpy(filter.text,"nice>=+19 nice<=19 threads<=1");
  assert(process_matches(&sample,process_filter()));
  sample.nice=0;
  const char *invalid[]={"majflt>=1s","minflt>=18446744073709551616","majflt>=2 majflt<=1","nice<=-21","nice>=20","nice>=1s","nice>=0 nice<=-1",
    "nice>=-","nice<=+","nice>=--1","nice>=0 NICE>=0","age>=5 age<=4","age<=-1","AGE>=1 age>=2","cpu>=0","rss>=0","cpu<=50","rss<=200","threads<=2 threads<=1","time<=1 time>=2","threads>=-1","cpu>=2 cpu>=3","rss>=4294967296","time>=-1","virt>=3 virt>=2","time>=1 TIME>=2"};
  for (size_t i=0;i<sizeof invalid/sizeof *invalid;i++) {
    strcpy(filter.text,invalid[i]);
    assert(!process_matches(&sample,process_filter()));
  }
  const char *bad_units[]={"age>=1h age<=59m","rss>=1GiB rss<=1023MiB","time>=1ms","age>=m","threads<=4s",
    "cpu>=2%%","virt>=1GB","rss>=4294967296KiB","age>=1h30m","time>=1.5h","cpu>=1GiB"};
  for (size_t i=0;i<sizeof bad_units/sizeof *bad_units;i++) {
    strcpy(filter.text,bad_units[i]);
    assert(process_filter().invalid);
  }
  strcpy(filter.text,"AGE>=1M age<=60s");
  struct ProcessFilter clock_query=process_filter();
  assert(clock_query.hz && !clock_query.invalid);
  clock_query.hz=100;
  clock_query.boot_ticks=10001;
  struct Process timed={.state='S',.start=4001};
  assert(process_matches(&timed,clock_query));
  timed.start++;
  assert(!process_matches(&timed,clock_query));
  timed.start=3902;
  assert(process_matches(&timed,clock_query));
  timed.start=3901;
  assert(!process_matches(&timed,clock_query));
  timed.start=10002;
  assert(!process_matches(&timed,clock_query));
  struct Process edge={.state='S',.cpu=200,.rss=524288,.virt=1048576,.threads=8,.seconds=60};
  strcpy(filter.text,"cpu>=20% rss>=524288KiB rss<=512 virt<=1gIb time>=1m time<=60s");
  assert(process_matches(&edge,process_filter()));
  edge.rss--;
  assert(!process_matches(&edge,process_filter()));
  edge.rss++;
  strcpy(filter.text,"virt>=4294967295TiB age<=1D");
  struct ProcessFilter large=process_filter();
  assert(!large.invalid && large.virt.lower==((uint64_t)UINT32_MAX<<30) && large.age.upper==86400);
  strcpy(filter.text,"cpu<=20 cpu>=20 rss>=512 RSS<=512 threads<=8 virt<=1024 time<=60");
  assert(process_matches(&edge,process_filter()));
  edge.cpu++;
  assert(!process_matches(&edge,process_filter()));
  edge.cpu--;
  edge.rss++;
  assert(!process_matches(&edge,process_filter()));
  edge.rss--;
  edge.virt++;
  assert(!process_matches(&edge,process_filter()));
  strcpy(filter.text,"uid:1000 CPU>=20 rss>=512 threads>=8 VIRT>=1024 time>=60 child");
  for (int mode=0;mode<2;++mode) {
    if (mode) toggle_tree_view();
    for (int i=0;i<9;++i) {
      process_view_begin();
      char root[]="P\t1\t10\t0\tS\t1\t0\t25\t512\t1024\t1\tparent\t0";
      char child[120];
      snprintf(child,sizeof child,"P\t2\t11\t1\tS\t%d\t0\t%d\t%d\t%d\t%d\tchild\t1000",
               i==4 ? 7 : 8,i==0 ? 199 : 200,i==2 ? 524287 : 524288,i==6 ? 1048575 : 1048576,i==8 ? 59 : 60);
      assert(process_view_append(root) && process_view_append(child));
      process_view_end();
      assert(visible_processes()==(i%2 ? mode+1 : 0));
    }
  }
  toggle_tree_view();
  // PID、名稱與排序固定時，單獨的時間與虛擬記憶體條件也必須刷新。
  for (int mode=0;mode<2;++mode) {
    if (mode) toggle_tree_view();
    const char *ranges[]={"virt>=1024","virt<=1023","time>=60","time<=59","threads<=7"};
    for (size_t k=0;k<sizeof ranges/sizeof *ranges;++k) {
      strcpy(filter.text,ranges[k]);
      for (int i=0;i<3;++i) {
        process_view_begin();
        char root[]="P\t1\t10\t0\tS\t10\t0\t25\t512\t1024\t1\tparent\t0";
        char child[128];
        snprintf(child,sizeof child,"P\t2\t11\t1\tS\t%d\t0\t200\t524288\t%d\t%d\tchild\t1000",
                 i==1?7:8,i==1?1048576:1047552,i==1?60:59);
        assert(process_view_append(root) && process_view_append(child));
        process_view_end();
        bool upper=k==1 || k==3;
        int count=visible_processes();
        assert(count==(upper ? (i==1?1:2) : (i==1?mode+1:0)));
      }
    }
  }
  toggle_tree_view();
  filter.text[0]=0;
  filter.state=PROCESS_RUNNING;
  for (int mode=0;mode<2;++mode) {
    if (mode) toggle_tree_view();
    for (int i=0;i<3;++i) {
      process_view_begin();
      char parent[]="P\t1\t10\t0\tS\t1\t0\t25\t512\t1024\t1\tparent";
      char child[]="P\t2\t11\t1\tS\t1\t0\t25\t512\t1024\t1\tchild";
      if (i==1) *strchr(child,'S')='R';
      assert(process_view_append(parent) && process_view_append(child));
      process_view_end();
      assert(visible_processes()==(i==1 ? mode+1 : 0));
      if (i==1) {
        assert(process_view_key(KEY_END,false,width,h) && selected_list_process()->pid==2);
      } else assert(!selected_list_process());
    }
  }
  toggle_tree_view();
  filter.state=PROCESS_SLEEPING;
  strcpy(filter.text,"uid:1000 ppid:1");
  for (int mode=0;mode<2;++mode) {
    if (mode) toggle_tree_view();
    for (int i=0;i<3;++i) {
      process_view_begin();
      char root[]="P\t1\t10\t0\tS\t1\t0\t25\t512\t1024\t1\tparent\t0";
      char child[100];
      snprintf(child,sizeof child,"P\t2\t11\t1\tS\t1\t0\t25\t512\t1024\t1\tchild%s",i==1 ? "\t1000" : i ? "" : "\t0");
      assert(process_view_append(root) && process_view_append(child));
      process_view_end();
      assert(visible_processes()==(i==1 ? mode+1 : 0));
    }
  }
  toggle_tree_view();
  process_view_reset();
}

static void verify_tree_projection(int left,int right) {
  assert(!detail_pid && !*filter.text);
  order = BY_PID;
  descending = false;
  process_view_begin();
  fixture_process(1,0,1,1,"init");
  fixture_process(5,1,12,5,"agenticos");
  fixture_process(7,5,13,10,"agenticos-desktop");
  fixture_process(8,5,14,100,"Chrome Helper");
  fixture_process(9,8,15,15,"renderer");
  fixture_process(11,42,18,22,"private parent");
  char hidden[] = "U\t42";
  assert(process_view_append(hidden));
  fixture_process(12,5,10,8,"older than parent");
  fixture_process(45,46,20,10,"cycle a");
  fixture_process(46,45,20,10,"cycle b");
  process_view_end();
  struct ControlRect toggle=process_filter_button(left,right);
  tap(toggle.x+8,toggle.y+12);
  struct ControlRect item=process_filter_row(process_filter_popup(left,right,window_get(WIN_MONITOR)->h-38),PROCESS_FILTERS);
  tap(item.x+8,item.y+12);
  assert(tree.enabled && visible_processes() == current.count);
  assert(tree.rows[tree_row_for(7)].depth == 2 && tree.rows[tree_row_for(9)].depth == 3);
  assert(tree.rows[tree_row_for(11)].depth == 0 && tree.rows[tree_row_for(12)].depth == 0);
  assert(tree_row_for(45) >= 0 && tree_row_for(46) >= 0);
  assert(tree.rows[tree_row_for(45)].depth + tree.rows[tree_row_for(46)].depth == 1);

  int row = tree_row_for(5);
  struct Columns c = columns(left,right-24);
  occlusion_draw_scene();
  assert(occlusion_hint_box(WIN_MONITOR,T_proc_collapse).w==28);
  tap(c.name+18,LIST_Y+STEP*row+10);
  assert(tree_row_for(5) == row && tree_row_for(8)<0 && tree_row_for(9)<0);
  occlusion_draw_scene();
  const struct Window *window = window_get(WIN_MONITOR);
  struct ControlRect expand = occlusion_hint_box(WIN_MONITOR,T_proc_expand);
  assert(expand.y == window->y+36+LIST_Y+row*STEP && expand.w == 28 && expand.h == STEP);
  key(KEY_RIGHT);
  assert(tree_row_for(8)>=0 && tree.selection.pid==5);
  key(KEY_RIGHT);
  assert(tree.selection.pid==7);
  key(KEY_LEFT);
  assert(tree.selection.pid==5);
  key(KEY_LEFT);
  assert(tree_row_for(9)<0);

  shortcut(KEY_LEFT_CTRL,KEY_F);
  clipboard_copy("ChRoMe");
  shortcut(KEY_LEFT_CTRL,KEY_PASTE);
  assert(visible_processes() == 3 && tree.matches == 1);
  assert(visible_process(0)->pid == 1 && visible_process(1)->pid == 5 && visible_process(2)->pid == 8);
  assert(tree_row_for(7) < 0 && tree_row_for(9) < 0);
  key(KEY_ENTER);
  key(KEY_ENTER);
  assert(detail_pid == 8 && detail_start == 14);
  key(KEY_ESCAPE);
  key(KEY_ESCAPE);
  assert(!detail_pid && !*filter.text && tree_row_for(8) < 0);
  draw(getenv("AOS_PROC_TREE_COLLAPSED_SCREENSHOT"));

  /* 同 PID 的新程序使用自己的啟動時間，舊程序的收合不套用到新程序。 */
  process_view_begin();
  fixture_process(1,0,1,1,"init");
  fixture_process(5,1,24,5,"agenticos");
  fixture_process(7,5,25,30,"agenticos-desktop");
  fixture_process(8,5,25,100,"Chrome Helper");
  fixture_process(9,8,25,60,"renderer");
  process_view_end();
  assert(visible_processes()==5 && tree.collapsed_count==0);
  tap(c.cpu+12,HEAD_Y+12);
  assert(visible_processes()==5 && visible_process(0)->pid==1 && visible_process(1)->pid==5);
  assert(visible_process(2)->pid==8 && visible_process(3)->pid==9 && visible_process(4)->pid==7);
  draw(getenv("AOS_PROC_TREE_SCREENSHOT"));
  key(KEY_F6);
  assert(!tree.enabled && !tree.rows && visible_process(0)->pid==8);

  /* 大量父子層級不依賴 C 的遞迴堆疊。 */
  key(KEY_F6);
  process_view_begin();
  for (unsigned i = 1; i <= 5000; i++) fixture_process(i,i-1,i,5,"child");
  process_view_end();
  assert(visible_processes()==5000 && tree.rows[4999].depth==4999);
  assert(visible_process(4999)->pid==5000);
  puts("程序樹的排序、鍵盤操作、搜尋路徑、PID 重用、異常父程序與深層快照均通過。");
}

static void finish(void) {
  uint64_t deadline = hal.millis()+9500;
  while (process_view_resources_pending() && hal.millis()<deadline) {
    struct pollfd input = {process_view_resources_fd(),POLLIN,0};
    poll(&input,1,20);
    process_view_poll_resources();
  }
  assert(!process_view_resources_pending() && resources.ended);
}

static void verify_locations(void) {
  assert(resources.locations);
  key(KEY_TAB);
  assert(resources.page == RESOURCE_LOCATIONS && process_view_resources_pending());
  finish();
  char exe[PATH_MAX], cwd[PATH_MAX];
  ssize_t length = readlink("/proc/self/exe",exe,sizeof exe-1);
  assert(length>0 && getcwd(cwd,sizeof cwd));
  exe[length] = 0;
  assert(resources.places[LOC_EXE].state == LOC_OK && !strcmp(resources.places[LOC_EXE].path,exe));
  assert(resources.places[LOC_CWD].state == LOC_OK && !strcmp(resources.places[LOC_CWD].path,cwd));
  key(KEY_DOWN);
  assert(resources.location_focus == LOC_EXE*LOC_ACTIONS+LOC_COPY);
  shortcut(KEY_LEFT_CTRL,KEY_COPY);
  char text[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(text) && !strcmp(text,exe));
  draw(getenv("AOS_PROC_LOCATIONS_SCREENSHOT"));
  key(KEY_UP);
  assert(resources.location_focus == LOC_CWD*LOC_ACTIONS+LOC_OPEN);
  key(KEY_ENTER);
  assert(window_focus() == WIN_FILES);
  uint64_t deadline = hal.millis()+5000;
  while (!files_can_transfer(FILE_SELECT_ALL) && hal.millis()<deadline) {
    struct pollfd listing = {files_fd(),POLLIN,0};
    poll(&listing,1,20);
    files_poll();
  }
  assert(files_can_transfer(FILE_SELECT_ALL));
  draw(getenv("AOS_PROC_LOCATIONS_FILES_SCREENSHOT"));
  window_close(WIN_FILES);
  assert(window_focus() == WIN_MONITOR);
  key(KEY_LEFT);
  assert(resources.page == RESOURCE_SOCKETS);
  finish();
}

enum { THREAD_COUNT = 36 };
static pthread_barrier_t workers;
static unsigned tids[THREAD_COUNT];
static int worker_cpu, worker_nice;

static void rendezvous(void) {
  int result = pthread_barrier_wait(&workers);
  assert(!result || result == PTHREAD_BARRIER_SERIAL_THREAD);
}

static void *worker(void *index) {
  size_t i = *(size_t *)index;
  char name[16];
  snprintf(name,sizeof name,"worker-%02u",(unsigned)i);
  assert(!prctl(PR_SET_NAME,i ? name : "a\tb",0,0,0));
  tids[i] = (unsigned)syscall(SYS_gettid);
  if (!i) {
    cpu_set_t cpus;
    assert(!sched_getaffinity(0,sizeof cpus,&cpus));
    for (worker_cpu = 0; worker_cpu < CPU_SETSIZE && !CPU_ISSET(worker_cpu,&cpus); ++worker_cpu) {}
    assert(worker_cpu < CPU_SETSIZE);
    CPU_ZERO(&cpus);
    CPU_SET(worker_cpu,&cpus);
    assert(!sched_setaffinity(0,sizeof cpus,&cpus));
    errno = 0;
    worker_nice = getpriority(PRIO_PROCESS,0);
    assert(!errno);
    worker_nice = worker_nice < 15 ? worker_nice+4 : 19;
    assert(!setpriority(PRIO_PROCESS,0,worker_nice));
  }
  rendezvous();
  rendezvous();
  return NULL;
}

static void verify_narrow_threads(int left) {
  const struct Window *window = window_get(WIN_MONITOR);
  int original = window->w, y = window->y+128;
  assert(windows_press(window->x+original-1,y,NULL));
  assert(windows_move(window->x+window->min_w-1,y,false));
  assert(window->w == window->min_w);
  int right = window->w-4-15;
  const char *capture = getenv("AOS_PROC_NARROW_SCREENSHOT");
  for (unsigned language = 0; language < UI_LANGUAGE_COUNT; ++language) {
    desktop_set_language(language);
    char name[PATH_MAX];
    if (capture) snprintf(name,sizeof name,"%s-%u.ppm",capture,language);
    draw(capture ? name : NULL);
    struct ControlRect live = thread_live_button(right);
    assert(live.x >= left+80 && live.x+live.w < thread_rank_button(right).x);
    struct ResourceTabs tabs = resource_tabs(right-left);
    for (enum ResourcePage page = RESOURCE_FILES; page < RESOURCE_END; ++page) {
      if (!has_resource_tab(page)) continue;
      unsigned name = resource_labels[page].short_name;
      if (!name) name = resource_labels[page].name;
      struct ControlRect button = resource_button(left,tabs,page);
      assert(button.x+button.w <= right && button.y+button.h <= tabs.body);
      if (text_width(tr(name))+10 > button.w)
        fprintf(stderr,"語言 %u 的分頁「%s」需要 %d px，目前 %d px\n",language,tr(name),text_width(tr(name))+10,button.w);
      assert(text_width(tr(name))+10 <= button.w);
    }
    tap_resource(left,right,RESOURCE_THREADS);
    assert(resources.page == RESOURCE_THREADS);
  }
  desktop_set_language(1);
  assert(windows_press(window->x+window->w-1,y,NULL));
  assert(windows_move(window->x+original-1,y,false) && window->w == original);
}

static void verify_threads(int left,int right) {
  assert(resources.threads);
  pthread_t pool[THREAD_COUNT];
  size_t index[THREAD_COUNT];
  assert(!pthread_barrier_init(&workers,NULL,THREAD_COUNT+1));
  for (size_t i = 0; i < THREAD_COUNT; ++i) {
    index[i] = i;
    assert(!pthread_create(&pool[i],NULL,worker,&index[i]));
  }
  rendezvous();
  tap_resource(left,right,RESOURCE_THREADS);
  assert(resources.page == RESOURCE_THREADS && process_view_resources_pending());
  finish();
  assert(resources.count == THREAD_COUNT+1 && !resources.notice);
  struct ControlRect rank = thread_rank_button(right);
  process_view_tap(rank.x+5,rank.y+5,left,right,480);
  finish();
  assert(resources.thread_order == THREAD_TOTAL && resources.count == 32 && !resources.notice);
  for (size_t j=0;j<resources.count;++j) {
    assert(resources.rows[j].stamped);
    if (j) assert(atof(resources.rows[j-1].cpu_value)>=atof(resources.rows[j].cpu_value));
  }
  process_view_tap(rank.x+5,rank.y+5,left,right,480);
  finish();
  assert(resources.thread_order == THREAD_DEFAULT && resources.count == THREAD_COUNT+1 && !resources.notice);
  struct ControlRect live = thread_live_button(right);
  process_view_tap(live.x+5,live.y+5,left,right,480);
  finish();
  assert(resources.thread_order == THREAD_LIVE && resources.count == 32 && !resources.notice);
  for (size_t j=0;j<resources.count;++j) {
    assert(resources.rows[j].stamped);
    double percent = atof(resources.rows[j].cpu_value);
    assert(percent >= 0 && percent <= 100);
    if (j) assert(atof(resources.rows[j-1].cpu_value)>=percent);
  }
  draw(NULL);
  process_view_tap(live.x+5,live.y+5,left,right,480);
  finish();
  assert(resources.thread_order == THREAD_DEFAULT && resources.count == THREAD_COUNT+1 && !resources.notice);
  for (size_t i = 0; i < THREAD_COUNT; ++i) {
    char name[16];
    snprintf(name,sizeof name,"worker-%02u",(unsigned)i);
    bool present = false;
    for (size_t j = 0; j < resources.count; ++j) {
      const struct ResourceRow *row = &resources.rows[j];
      if (row->id == tids[i] && !strcmp(row->title,i ? name : "a b")) {
        assert(row->thread_state && *row->cpu_value && *row->last_cpu);
        present = true;
      }
    }
    assert(present);
  }
  assert(resources.runtime);
  size_t selected = 0;
  while (selected < resources.count && resources.rows[selected].id != tids[0]) ++selected;
  assert(selected < resources.count && resources.rows[selected].stamped);
  draw(NULL);
  const struct Window *window = window_get(WIN_MONITOR);
  int height = window->h-40;
  process_view_scroll_to(selected,right-left,height);
  struct ListView rows = resource_rows(left,right,height);
  struct ControlRect entry = list_view_row(rows,(int)(selected-resources.first));
  tap(entry.x+16,entry.y+16);
  assert(resources.page == RESOURCE_RUNTIME && resources.thread == tids[0]);
  finish();
  char expected_cpu[16], expected_nice[16];
  snprintf(expected_cpu,sizeof expected_cpu,"%d",worker_cpu);
  snprintf(expected_nice,sizeof expected_nice,"%d",worker_nice);
  bool cpu = false, nice = false;
  unsigned counters = 0;
  for (size_t i = 0; i < resources.count; ++i) {
    struct ResourceRow *row = &resources.rows[i];
    assert(row->kind != 'Q');
    if (!strcmp(row->title,"runtime") || !strcmp(row->title,"runqueue_wait") ||
        !strcmp(row->title,"timeslices") || !strcmp(row->title,"voluntary") ||
        !strcmp(row->title,"involuntary")) {
      assert(strcmp(runtime_caption(row->title),row->title));
      assert(*runtime_value(row->title,row->address));
      ++counters;
    }
    if (!strcmp(row->title,"cpuset")) cpu = !strcmp(row->address,expected_cpu);
    if (!strcmp(row->title,"nice")) nice = !strcmp(row->address,expected_nice);
  }
  assert(cpu && nice && !resources.notice && counters==5);
  key(KEY_F5);
  finish();
  assert(resources.thread == tids[0] && !resources.notice);
  key(KEY_ESCAPE);
  finish();
  assert(resources.page == RESOURCE_THREADS && resources.selected < resources.count &&
         resources.rows[resources.selected].id == tids[0]);

  tap_resource(left,right,RESOURCE_RUNTIME);
  finish();
  assert(resources.page == RESOURCE_RUNTIME && !resources.thread && !resources.notice);
  bool files_limit = false;
  for (size_t i = 0; i < resources.count; ++i) {
    struct ResourceRow *row = &resources.rows[i];
    if (row->kind == 'Q' && !strcmp(row->title,"Max open files"))
      files_limit = !strncmp(row->address,"512\t",4);
  }
  assert(files_limit);
  draw(getenv("AOS_PROC_RUNTIME_SCREENSHOT"));
  if (getenv("AOS_PROC_LIMITS_SCREENSHOT")) {
    size_t row = 0;
    while (row < resources.count && strcmp(resources.rows[row].title,"limits")) ++row;
    assert(row < resources.count);
    process_view_scroll_to(row,right-left,height);
    draw(getenv("AOS_PROC_LIMITS_SCREENSHOT"));
  }
  key(KEY_LEFT);
  finish();
  assert(resources.page == RESOURCE_THREADS);
  draw(getenv("AOS_PROC_THREADS_SCREENSHOT"));
  verify_narrow_threads(left);
  key(KEY_END);
  assert(resources.first > 0);
  selected = 0;
  while (selected < resources.count && resources.rows[selected].id != tids[0]) ++selected;
  assert(selected < resources.count);
  open_thread_resource(selected);
  finish();
  assert(resources.thread == tids[0] && !resources.notice);
  rendezvous();
  for (size_t i = 0; i < THREAD_COUNT; ++i) assert(!pthread_join(pool[i],NULL));
  assert(!pthread_barrier_destroy(&workers));
  // pthread_join 可能早於核心移除 procfs 的執行緒目錄。
  char thread_path[64];
  snprintf(thread_path,sizeof thread_path,"/proc/self/task/%u",tids[0]);
  uint64_t exited = hal.millis()+2000;
  while (access(thread_path,F_OK) == 0 && hal.millis() < exited) poll(NULL,0,10);
  assert(access(thread_path,F_OK) < 0 && errno == ENOENT);
  key(KEY_F5);
  finish();
  assert(resources.thread == tids[0] && resources.notice == T_proc_thread_gone && !resources.count);
  key(KEY_ESCAPE);
  assert(resources.page == RESOURCE_THREADS && process_view_resources_pending());
  finish();
  assert(resources.count == 1 && resources.rows[0].id == (unsigned)getpid());
  key(KEY_LEFT);
  assert(resources.page == RESOURCE_LOCATIONS);
  finish();
  key(KEY_LEFT);
  assert(resources.page == RESOURCE_SOCKETS);
  finish();
}

static unsigned memory_field(const char *name) {
  for (unsigned i = 0; i < MEMORY_FIELDS; ++i)
    if (!strcmp(memory_fields[i].key,name)) return i;
  assert(!"unknown memory metric");
  return 0;
}

static void verify_resource_navigation(void) {
  process_view_reset();
  resources.page = RESOURCE_MAPS;
  int rows = resource_rows(0,WIDTH,HEIGHT).rows;
  assert(rows > 1);
  size_t page = (size_t)rows;
  resources.count = 2*page+1;
  resources.selected = SIZE_MAX;
  assert(process_view_key(KEY_PAGEDOWN,false,WIDTH,HEIGHT));
  assert(resources.selected == page && resources.first == 1);
  assert(process_view_key(KEY_END,false,WIDTH,HEIGHT));
  assert(resources.selected == 2*page && resources.first == page+1);
  assert(process_view_key(KEY_PAGEDOWN,false,WIDTH,HEIGHT) && resources.selected == 2*page);
  assert(process_view_key(KEY_PAGEUP,false,WIDTH,HEIGHT) && resources.selected == page);
  assert(process_view_key(KEY_HOME,false,WIDTH,HEIGHT) && !resources.selected && !resources.first);
  assert(process_view_key(KEY_PAGEUP,false,WIDTH,HEIGHT) && !resources.selected);
  resources.count = 0;
  assert(!process_view_key(KEY_END,false,WIDTH,HEIGHT));
  process_view_reset();
}

static void verify_process_history(void) {
  struct Process entry={.pid=912,.start=300,.state='R'};
  for (int i=0;i<PROCESS_HISTORY+5;++i) {
    entry.rss=100u+(unsigned)i;
    entry.cpu=i-5;
    remember_process_sample(&entry);
  }
  assert(process_history.count==PROCESS_HISTORY);
  assert(process_point(0,true)==105 && process_point(0,false)==0);
  assert(process_point(PROCESS_HISTORY-1,true)==104+PROCESS_HISTORY);
  entry.state=0;
  remember_process_sample(&entry);
  assert(process_point(0,true)==105);
  process_view_reset();
  assert(!process_history.count);
}

static void verify_memory_wire(void) {
  resources.page = RESOURCE_MEMORY;
  static const char legacy[] = "S\tsmaps\nM\tmem\t123\nM\tswap\t0\n";
  assert(resource_bytes(legacy,sizeof legacy-1));
  assert(resources.breakdown.source == MEMORY_SMAPS && !resources.count);
  char value[32];
  memory_value(memory_field("pss_anon"),value,sizeof value);
  assert(!strcmp(value,"—"));
  memory_value(memory_field("swap"),value,sizeof value);
  assert(!strcmp(value,"0 KiB"));
  memory_value(memory_field("peak_rss"),value,sizeof value);
  assert(!strcmp(value,"—"));
  memory_value(memory_field("private_rss"),value,sizeof value);
  assert(!strcmp(value,"—"));
  static const char details[]="M\tprivate_rss\t100\nM\tvirtual_size\t1000\nM\tlocked\t0\nM\tpage_tables\t12\n";
  assert(resource_bytes(details,sizeof details-1));
  memory_value(memory_field("locked"),value,sizeof value);
  assert(!strcmp(value,"0 KiB"));
  assert(resources.breakdown.kib[memory_field("page_tables")]==12);
  memory_value(memory_field("pinned"),value,sizeof value);
  assert(!strcmp(value,"—"));
  static const char segments[]="M\tshared_rss\t23\nM\tpinned\t0\nM\tvirtual_data\t75\n"
      "M\tvirtual_stack\t16\nM\tvirtual_code\t32\nM\tvirtual_library\t64\n";
  assert(resource_bytes(segments,sizeof segments-1));
  assert(resources.breakdown.kib[MEMORY_SHARED]==23 && resources.breakdown.kib[MEMORY_STACK]==16);
  assert(resources.breakdown.kib[MEMORY_DATA]==75 && resources.breakdown.kib[MEMORY_CODE]==32);
  assert(resources.breakdown.kib[MEMORY_LIBRARY]==64);
  memory_value(MEMORY_PINNED,value,sizeof value);
  assert(!strcmp(value,"0 KiB"));
  static const char peaks[]="M\tpeak_rss\t222\nM\tpeak_virtual\t4096\n";
  assert(resource_bytes(peaks,sizeof peaks-1));
  assert(resources.breakdown.kib[memory_field("peak_rss")]==222);
  assert(resources.breakdown.kib[memory_field("peak_virtual")]==4096);
  assert(!resource_bytes("M\tswap\t5\n",9));
  assert(!resource_bytes("M\tpss\t-1\n",9));
  assert(resource_bytes("END\tok\n",7));
  assert(!resource_bytes("M\tpss\t1\n",8));
  stop_resources();
  resources.page = RESOURCE_MEMORY;
  assert(resource_bytes("S\tsmaps_rollup\n",15));
  assert(!resource_bytes("END\tok\n",7));
  stop_resources();
}

static void verify_activity_wire(void) {
  resources.page = RESOURCE_ACTIVITY;
  assert(!resource_bytes("END\tok\n",7));
  static const char data[] = "O\tpermission_denied\nC\tminflt\t0\nC\tcmajflt\t18446744073709551615\n";
  for (size_t i = 0; i < sizeof data-1; ++i) assert(resource_bytes(data+i,1));
  assert(resources.counters.notice == T_proc_activity_denied && !resources.count);
  assert(!resource_bytes("C\tminflt\t1\n",11));
  assert(resource_bytes("END\tok\n",7) && !resources.count);
  assert(!resource_bytes("C\twchar\t5\n",10));
  for (unsigned i = 0; i < ACTIVITY_FIELDS; ++i) {
    if (!activity_fields[i].key) continue;
    char text[32];
    activity_counter_text(i,text,sizeof text);
    const char *key = activity_fields[i].key;
    if (!strcmp(key,"minflt")) assert(!strcmp(text,"0"));
    else if (!strcmp(key,"cmajflt")) assert(!strcmp(text,"18446744073709551615"));
    else assert(!strcmp(text,"—"));
  }
  stop_resources();
}

static void verify_tree_memory_wire(void) {
  resources.page=RESOURCE_TREE_MEMORY;
  static const char partial[]="B\t1\t3\t1\t1\t86\t184\t-\t0\t0\n"
      "J\t12\t3\t1\t5\t86\t184\t-\t0\tRenderer\nEND\tok\n";
  for (size_t i=0;i<sizeof partial-1;i++) {
    assert(!tree_memory_visible());
    assert(resource_bytes(partial+i,1));
  }
  assert(tree_memory_visible() && resources.family->count==1);
  assert(resources.family->total.private_rss==UINT64_MAX && !resources.family->total.swap);
  stop_resources();
  resources.page=RESOURCE_TREE_MEMORY;
  static const char empty[]="B\t0\t1\t0\t0\t-\t-\t-\t-\t-\nEND\tok\n";
  assert(resource_bytes(empty,sizeof empty-1) && tree_memory_visible() && !resources.family->count);
  stop_resources();
  const char *invalid[]={
    "END\tok\n", "B\t2\t1\t0\t0\t1\t1\t1\t1\t0\n",
    "B\t1\t1\t0\t0\t86\t184\t-\t0\t0\nEND\tok\n",
    "B\t1\t1\t0\t0\t86\t184\t-\t0\t0\nJ\t12\t3\t1\t5\t52\t184\t-\t0\tWorker\nEND\tok\n",
    "B\t2\t2\t0\t0\t86\t184\t-\t0\t0\nJ\t5\t3\t1\t5\t52\t94\t-\t0\tA\nJ\t5\t3\t1\t5\t34\t90\t-\t0\tB\n"
  };
  for (unsigned i=0;i<sizeof invalid/sizeof *invalid;++i) {
    resources.page=RESOURCE_TREE_MEMORY;
    assert(!resource_bytes(invalid[i],strlen(invalid[i])) && !tree_memory_visible());
    stop_resources();
  }
}

static void verify_tree_memory(int left,int right) {
  assert(resources.tree_memory);
  int ready[2];
  assert(!pipe2(ready,O_CLOEXEC));
  pid_t child=fork();
  assert(child>=0);
  if (!child) {
    close(ready[0]);
    assert(!prctl(PR_SET_NAME,"Render worker",0,0,0));
    volatile unsigned char *memory=calloc(1,4*1024*1024);
    assert(memory);
    for (int i=0;i<4*1024*1024;i+=4096) memory[i]=1;
    assert(write(ready[1],"x",1)==1);
    pause();
    _exit(0);
  }
  close(ready[1]);
  char token;
  assert(read(ready[0],&token,1)==1);
  close(ready[0]);
  tap_resource(left,right,RESOURCE_TREE_MEMORY);
  assert(resources.page==RESOURCE_TREE_MEMORY && !tree_memory_visible());
  finish();
  assert(tree_memory_visible() && resources.count>=2 && !resources.rows);
  const struct TreeMemory *m = resources.family;
  assert(m->total.pss>=4096 && m->total.rss>=m->total.pss);
  bool found=false;
  for (unsigned i=0;i<m->count;++i)
    if (m->top[i].pid==(unsigned)child) {
      found=true;
      assert(m->top[i].depth==1 && m->top[i].parent==(unsigned)getpid());
      assert(m->top[i].usage.pss>=4096);
    }
  assert(found);
  draw(getenv("AOS_PROC_TREE_MEMORY_SCREENSHOT"));
  shortcut(KEY_LEFT_CTRL,KEY_COPY);
  char copied[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(copied) && strstr(copied,"Render worker") && strstr(copied,"SwapPss") && strstr(copied,"START_TICKS"));
  assert(!kill(child,SIGTERM) && waitpid(child,NULL,0)==child);
  key(KEY_F5);
  assert(!tree_memory_visible() && !process_view_copy_text());
  finish();
  assert(tree_memory_visible() && !strstr(process_view_copy_text(),"Render worker"));
  puts("程序樹記憶體、子程序取樣、複製、重新整理及結束後移除通過。");
}

static void verify_maps(void) {
  char path[] = "/tmp/映射 檔案.XXXXXX";
  int file = mkstemp(path);
  long page = sysconf(_SC_PAGESIZE);
  assert(file >= 0 && page > 0 && !ftruncate(file,page*2));
  void *mapping = mmap(NULL,(size_t)page,PROT_READ,MAP_SHARED,file,page);
  assert(mapping != MAP_FAILED && !close(file));
  assert(resources.maps);
  key(KEY_TAB);
  assert(resources.page == RESOURCE_MAPS && process_view_resources_pending());
  finish();
  assert(!resources.notice && resources.count);
  size_t selected = 0;
  while (selected < resources.count && strcmp(resources.rows[selected].title,path)) ++selected;
  assert(selected < resources.count);
  const struct MemoryMapping *row = &resources.rows[selected].map;
  assert(row->size == (uint64_t)page && row->offset == (uint64_t)page);
  assert(row->inode && !strcmp(row->rights,"r--s"));
  for (size_t i = 0; i <= selected; ++i) key(KEY_DOWN);
  assert(resources.selected == selected);
  draw(getenv("AOS_PROC_MAPS_SCREENSHOT"));
  shortcut(KEY_LEFT_CTRL,KEY_COPY);
  char copied[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(copied) && strstr(copied,path) && strstr(copied,"r--s"));

  assert(!munmap(mapping,(size_t)page) && !unlink(path));
  key(KEY_F5);
  finish();
  assert(!resources.notice);
  for (size_t i = 0; i < resources.count; ++i) assert(strcmp(resources.rows[i].title,path));
}

static void verify_memory(int left,int right) {
  enum { ALLOCATION = 8*1024*1024 };
  long page_size = sysconf(_SC_PAGESIZE);
  assert(page_size > 0);
  volatile unsigned char *pages = mmap(NULL,ALLOCATION,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
  assert(pages != MAP_FAILED);
  for (size_t offset = 0; offset < ALLOCATION; offset += (size_t)page_size) pages[offset] = 1;

  assert(resources.memory);
  tap_resource(left,right,RESOURCE_MEMORY);
  assert(resources.page == RESOURCE_MEMORY && process_view_resources_pending() && !resources.count);
  finish();
  assert(!resources.notice && resources.count == MEMORY_FIELDS-MEMORY_DETAILS && !resources.rows);
  assert(resources.breakdown.source == MEMORY_ROLLUP || resources.breakdown.source == MEMORY_SMAPS);
  uint64_t mem = resources.breakdown.kib[MEMORY_RESIDENT], pss = resources.breakdown.kib[MEMORY_PSS];
  unsigned dirty = memory_field("private_dirty");
  uint64_t private_dirty = resources.breakdown.kib[dirty];
  assert(mem >= pss && pss >= ALLOCATION/1024 && private_dirty >= ALLOCATION/1024);
  assert(resources.breakdown.kib[memory_field("private_rss")] ==
         resources.breakdown.kib[memory_field("private_clean")] + private_dirty);
  assert(resources.breakdown.kib[memory_field("virtual_size")] >= ALLOCATION/1024);
  assert(resources.breakdown.kib[MEMORY_SHARED] ==
         resources.breakdown.kib[memory_field("shared_clean")] + resources.breakdown.kib[memory_field("shared_dirty")]);
  assert(resources.breakdown.kib[MEMORY_STACK] > 0);
  draw(getenv("AOS_PROC_MEMORY_SCREENSHOT"));

  key(KEY_END);
  assert(resources.first > 0);
  key(KEY_HOME);
  assert(!resources.first);
  assert(!munmap((void *)pages,ALLOCATION));
  key(KEY_F5);
  assert(process_view_resources_pending() && !resources.count);
  finish();
  assert(!resources.notice && resources.breakdown.kib[dirty]+ALLOCATION/2048 < private_dirty);
  verify_tree_memory(left,right);
  verify_maps();
  key(KEY_TAB);
  assert(resources.page == RESOURCE_DELETED_FILES);
  key(KEY_TAB);
  assert(resources.page == RESOURCE_GPU);
  key(KEY_TAB);
  assert(resources.page == RESOURCE_ACTIVITY);
  key(KEY_TAB);
  assert(resources.page == RESOURCE_IDENTITY);
  key(KEY_TAB);
  if (resources.cgroups) {
    assert(resources.page == RESOURCE_CGROUPS);
    key(KEY_TAB);
  }
  assert(resources.page == RESOURCE_FILES);
  finish();
  key(KEY_LEFT);
  if (resources.cgroups) {
    assert(resources.page == RESOURCE_CGROUPS);
    key(KEY_LEFT);
  }
  assert(resources.page == RESOURCE_IDENTITY);
  key(KEY_LEFT);
  assert(resources.page == RESOURCE_ACTIVITY);
  key(KEY_LEFT);
  assert(resources.page == RESOURCE_GPU);
  key(KEY_LEFT);
  assert(resources.page == RESOURCE_DELETED_FILES);
  key(KEY_LEFT);
  assert(resources.page == RESOURCE_MAPS);
  key(KEY_LEFT);
  assert(resources.page == RESOURCE_TREE_MEMORY);
  key(KEY_LEFT);
  assert(resources.page == RESOURCE_MEMORY);
  finish();
  key(KEY_ESCAPE);
  assert(overview_page() && detail_pid == (unsigned)getpid() && !resources.breakdown.present);
}

static void verify_deleted_files(const char *fixture,int left,int right) {
  assert(resources.deleted_files);
  char allocated_path[PATH_MAX], sparse_path[PATH_MAX];
  assert(snprintf(allocated_path,sizeof allocated_path,"%s-deleted-XXXXXX",fixture) < (int)sizeof allocated_path);
  assert(snprintf(sparse_path,sizeof sparse_path,"%s-sparse-XXXXXX",fixture) < (int)sizeof sparse_path);
  int handles[19];
  handles[0] = mkstemp(allocated_path);
  assert(handles[0] >= 0 && write(handles[0],"filled",6) == 6 && !fsync(handles[0]));
  for (size_t i=1; i<sizeof handles/sizeof *handles; ++i) {
    handles[i] = fcntl(handles[0],F_DUPFD_CLOEXEC,0);
    assert(handles[i] >= 0);
  }
  int sparse = mkstemp(sparse_path);
  assert(sparse >= 0 && !ftruncate(sparse,1024*1024));
  assert(!unlink(allocated_path) && !unlink(sparse_path));
  struct stat allocated_info,sparse_info;
  assert(!fstat(handles[0],&allocated_info) && !fstat(sparse,&sparse_info));
  assert(allocated_info.st_blocks > 0 && sparse_info.st_blocks == 0);

  tap_resource(left,right,RESOURCE_DELETED_FILES);
  assert(resources.page == RESOURCE_DELETED_FILES && process_view_resources_pending());
  finish();
  assert(resources.count == 20 && !resources.notice && resources.deleted.files == 2);
  assert(!resources.deleted.incomplete && resources.deleted.allocated == (uint64_t)allocated_info.st_blocks*512);
  size_t allocated_rows = 0;
  for (size_t i=0; i<resources.count; ++i) {
    const struct ResourceRow *row = &resources.rows[i];
    const struct DeletedFile *file = &row->deleted;
    if (row->id == (unsigned)sparse) {
      assert(strstr(row->title,sparse_path) && file->inode == sparse_info.st_ino &&
             file->size == (uint64_t)sparse_info.st_size && file->has_allocation && file->allocated == 0);
    } else {
      assert(strstr(row->title,allocated_path) && file->inode == allocated_info.st_ino && file->size == 6 &&
             file->has_allocation && file->allocated == (uint64_t)allocated_info.st_blocks*512);
      ++allocated_rows;
    }
  }
  assert(allocated_rows == sizeof handles/sizeof *handles);
  const int h = window_get(WIN_MONITOR)->h-40;
  struct ListView list = resource_rows(left,right,h);
  tap(list.area.x+20,list.area.y+14);
  assert(resources.selected == 0);
  key(KEY_DOWN);
  assert(resources.selected == 1);
  on_key(KEY_LEFT_CTRL,true);
  key(KEY_COPY);
  on_key(KEY_LEFT_CTRL,false);
  char report[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(report) && strstr(report,tr(T_files_info_allocated)) && strstr(report,allocated_path));
  key(KEY_END);
  assert(resources.first > 0);
  draw(getenv("AOS_PROC_DELETED_SCREENSHOT"));

  for (size_t i=0; i<sizeof handles/sizeof *handles; ++i) assert(!close(handles[i]));
  key(KEY_F5);
  finish();
  assert(resources.count == 1 && resources.rows[0].id == (unsigned)sparse && resources.deleted.files == 1 &&
         resources.deleted.allocated == 0 && !resources.notice && !process_view_copy_text());
  assert(!close(sparse));
  key(KEY_F5);
  finish();
  assert(!resources.count && !resources.deleted.files && !resources.notice);
  key(KEY_ESCAPE);
  assert(resources.page == (resources.overview ? RESOURCE_OVERVIEW : RESOURCE_NONE) && detail_pid == (unsigned)getpid());
  puts("已刪除檔案逐批載入、重複 FD 去重、稀疏檔案、複製與重新整理均通過。");
}

static void verify_gpu(int left,int right) {
  assert(resources.gpu);
  tap_resource(left,right,RESOURCE_GPU);
  assert(resources.page == RESOURCE_GPU && process_view_resources_pending());
  finish();
  assert(!resources.count && !resources.notice && resources.ended);
  draw(NULL);

  /* 正式查詢核對無裝置狀態，以下只注入有 GPU 時的桌面封包。 */
  resources.ended = false;
  const char report[] =
    "G\tDRM\tamdgpu\t0000:74:00.0\t10\t2\t1\n"
    "M\tvram\t12288\t\t0\t\t\n"
    "N\tgfx\t250\t250000000\n"
    "N\tdecode\t\t\n"
    "G\tKGSL\t\t240:0\t20\t1\t0\n"
    "G\tNVIDIA\tnvidia\t0000:01:00.0\t14\t2\t1\n"
    "V\t0\n"
    "END\tpartial\n";
  for (size_t i=0; i<sizeof report-1; ++i) assert(resource_bytes(report+i,1));
  assert(resources.count == 7 && resources.ended && resources.notice == T_proc_deleted_partial);
  assert(strstr(resources.rows[0].address,"0000:74:00.0") && resources.rows[1].gpu.bytes[0] == 12288);
  assert(resources.rows[1].gpu.present == 5 && resources.rows[1].gpu.bytes[2] == 0);
  assert(resources.rows[2].gpu.has_rate && resources.rows[2].gpu.rate == 250);
  assert(!resources.rows[3].gpu.has_rate && !resources.rows[3].gpu.present);
  assert(resources.rows[4].gpu.device_only);
  assert(!resources.rows[5].gpu.device_only && strstr(resources.rows[5].address,"0000:01:00.0"));
  assert(resources.rows[6].kind == 'V' && resources.rows[6].gpu.bytes[0] == 0);
  assert(!strcmp(gpu_text(&resources.rows[6]).detail,"nvidia-smi"));
  int h=window_get(WIN_MONITOR)->h-40;
  struct ControlRect row=list_view_row(resource_rows(left,right,h),1);
  tap(row.x+15,row.y+12);
  assert(resources.selected == 1);
  shortcut(KEY_LEFT_CTRL,KEY_COPY);
  char value[CLIPBOARD_CAPACITY];
  assert(clipboard_paste(value) && strstr(value,"12288 B") && strstr(value,"vram"));
  for (unsigned lang=0; lang<UI_LANGUAGE_COUNT; ++lang) {
    desktop_set_language(lang);
    struct ControlRect gpu = resource_button(left,resource_tabs(right-left),RESOURCE_GPU);
    assert(text_width(tr(T_proc_gpu))+10 <= gpu.w);
    struct ListView narrow=resource_rows(left,left+385,h);
    assert(narrow.row_height == GPU_NARROW_STEP && gpu_columns(narrow.area.w) == 3);
    int column=(narrow.area.w-20)/3;
    for (unsigned i=0; i<GPU_MEMORY_FIELDS; ++i)
      assert(text_width(tr(gpu_memory_labels[i])) <= column-6);
    draw(NULL);
  }
  desktop_set_language(1);
  draw(getenv("AOS_PROCESS_GPU_SCREENSHOT"));
  assert(!resource_bytes("END\tok\n",7));
  key(KEY_F5);
  assert(process_view_resources_pending() && !resources.count);
  finish();
  assert(resources.ended && !resources.notice && !resources.count);
  key(KEY_ESCAPE);
  assert(overview_page() && detail_pid == (unsigned)getpid());
  puts("程序 GPU 的背景查詢、裝置與引擎資料、未知值、複製及重新整理通過。");
}

static void verify_activity_counters(int left,int right) {
  assert(resources.activity && detail_pid == (unsigned)getpid());
  tap_resource(left,right,RESOURCE_ACTIVITY);
  assert(resources.page == RESOURCE_ACTIVITY && process_view_resources_pending());
  finish();
  assert(resources.ended && resources.count == ACTIVITY_FIELDS && resources.counters.received_status);
  draw(getenv("AOS_PROCESS_ACTIVITY_SCREENSHOT"));
  key(KEY_END);
  assert(resources.first > 0);
  char copied[CLIPBOARD_CAPACITY];
  shortcut(KEY_LEFT_CTRL,KEY_COPY);
  assert(clipboard_paste(copied) && strstr(copied,tr(T_proc_activity_storage)) &&
         strstr(copied,tr(T_proc_activity_children_major)));
  char heading[32];
  snprintf(heading,sizeof heading,"PID %u",detail_pid);
  assert(strstr(copied,heading));
  clipboard_clear();
  struct ControlRect action = resource_copy_button(right);
  tap(action.x+action.w/2,action.y+action.h/2);
  assert(clipboard_paste(copied) && strstr(copied,tr(T_proc_activity_minor)));
  key(KEY_F5);
  assert(process_view_resources_pending() && !resources.count && !process_view_copy_text());
  finish();
  assert(resources.ended && resources.count == ACTIVITY_FIELDS);
  key(KEY_ESCAPE);
  assert(resources.page == (resources.overview ? RESOURCE_OVERVIEW : RESOURCE_NONE) && detail_pid == (unsigned)getpid() && !resources.counters.received_status);
  puts("程序 I/O 與缺頁的實際取樣、捲動、複製、重新整理與返回通過。");
}

static void verify_control_groups(int left,int right) {
  if (!resources.cgroups) {
    assert(access("/proc/self/cgroup",R_OK) != 0);
    return;
  }
  tap_resource(left,right,RESOURCE_CGROUPS);
  assert(resources.page == RESOURCE_CGROUPS && process_view_resources_pending());
  finish();
  assert(resources.ended && resources.count >= 4);
  char copied[CLIPBOARD_CAPACITY];
  shortcut(KEY_LEFT_CTRL,KEY_COPY);
  assert(clipboard_paste(copied) && strstr(copied,tr(T_proc_cgroup_cpu_quota)) &&
         strstr(copied,tr(T_proc_cgroup_memory_limit)));
  const char *group = getenv("AOS_CGROUP_TEST_PATH");
  if (group)
    assert(strstr(copied,group) && strstr(copied,"25.0%") && strstr(copied,"67108864 B"));
  draw(getenv("AOS_CGROUP_SCREENSHOT"));
  key(KEY_END);
  struct ControlRect action = resource_copy_button(right);
  clipboard_clear();
  tap(action.x+action.w/2,action.y+action.h/2);
  assert(clipboard_paste(copied) && strstr(copied,tr(T_proc_cgroup_memory)));
  key(KEY_F5);
  assert(process_view_resources_pending() && !process_view_copy_text());
  finish();
  assert(resources.ended && resources.count >= 4);
  key(KEY_ESCAPE);
  assert(resources.page == (resources.overview ? RESOURCE_OVERVIEW : RESOURCE_NONE) && detail_pid == (unsigned)getpid());
  puts("控制群組分頁、活動資料、複製、重新整理與返回通過。");
}

static void verify_identity(int left,int right) {
  assert(resources.identity);
  tap_resource(left,right,RESOURCE_IDENTITY);
  assert(resources.page == RESOURCE_IDENTITY && process_view_resources_pending() && !process_view_copy_text());
  finish();
  assert(identity_visible() && !resources.notice);
  char ids[128];
  snprintf(ids,sizeof ids,"%s\t%u / %u",tr(T_proc_identity_effective),(unsigned)geteuid(),(unsigned)getegid());
  char copied[CLIPBOARD_CAPACITY];
  shortcut(KEY_LEFT_CTRL,KEY_COPY);
  assert(clipboard_paste(copied) && strstr(copied,ids) && strstr(copied,tr(T_proc_identity_sandbox)));
  char ns[64];
  ssize_t length = readlink("/proc/self/ns/net",ns,sizeof ns-1);
  if (length > 0) {
    ns[length] = 0;
    assert(!strncmp(ns,"net:[",5) && ns[length-1] == ']');
    ns[length-1] = 0;
    char row[64];
    snprintf(row,sizeof row,"\nnet\t%s\n",ns+5);
    assert(strstr(copied,row));
  }
  assert(strstr(copied,tr(T_proc_identity_cap_eff)));
  draw(getenv("AOS_PROC_IDENTITY_SCREENSHOT"));
  key(KEY_END);
  assert(resources.first > 0);
  clipboard_clear();
  struct ControlRect copy = resource_copy_button(right);
  tap(copy.x+copy.w/2,copy.y+copy.h/2);
  assert(clipboard_paste(copied) && strstr(copied,ids));
  key(KEY_F5);
  assert(process_view_resources_pending() && !process_view_copy_text());
  finish();
  assert(identity_visible());
  key(KEY_ESCAPE);
  assert(resources.page == (resources.overview ? RESOURCE_OVERVIEW : RESOURCE_NONE) && detail_pid == (unsigned)getpid());
  puts("程序身分與隔離分頁、UID／GID、命名空間、捲動、複製和重新整理通過。");
}

static size_t socket_index(unsigned fd) {
  for (size_t index=0; index<resources.count; ++index)
    if (resources.rows[index].id == fd) return index;
  return SIZE_MAX;
}

static void verify_socket_details(int listener,const struct sockaddr_in *local,int left,int right) {
  assert(resources.socket_details);
  int client = socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
  assert(client >= 0 && !connect(client,(const struct sockaddr *)local,sizeof *local));
  int accepted = accept(listener,NULL,NULL);
  assert(accepted >= 0);
  struct sockaddr_in remote;
  socklen_t length = sizeof remote;
  assert(!getpeername(accepted,(struct sockaddr *)&remote,&length));
  char remote_address[32];
  snprintf(remote_address,sizeof remote_address,"127.0.0.1:%u",ntohs(remote.sin_port));
  key(KEY_F5);
  finish();
  size_t index = socket_index((unsigned)accepted);
  assert(index < resources.count);
  const struct Window *window = window_get(WIN_MONITOR);
  int h = window->h-40;
  process_view_scroll_to(index,right-left,h);
  struct ListView list = resource_rows(left,right,h);
  struct ControlRect row = list_view_row(list,(int)(index-resources.first));
  tap(row.x+20,row.y+10);
  const struct ResourceRow *selected = socket_selection();
  assert(selected && selected->id == (unsigned)accepted && selected->socket.has_rx && selected->socket.has_tx);
  assert(!strcmp(selected->title,"TCP  ESTABLISHED") && !strcmp(selected->address+selected->socket.remote,remote_address));
  uint64_t inode = selected->socket.inode;
  assert(inode && selected->socket.namespace_id && visible_resource_count() == 8);
  draw(getenv("AOS_PROC_SOCKET_DETAIL_SCREENSHOT"));
  char copied[CLIPBOARD_CAPACITY];
  shortcut(KEY_LEFT_CTRL,KEY_COPY);
  assert(clipboard_paste(copied) && strstr(copied,remote_address) && strstr(copied,tr(T_connection_rx)));
  clipboard_clear();
  struct ControlRect copy = resource_copy_button(right);
  tap(copy.x+copy.w/2,copy.y+copy.h/2);
  assert(clipboard_paste(copied) && strstr(copied,tr(T_proc_socket_namespace)));
  key(KEY_F5);
  finish();
  assert(socket_selection() && socket_selection()->socket.inode == inode);
  key(KEY_ESCAPE);
  assert(resources.page == RESOURCE_SOCKETS && !socket_selection());
  key(KEY_ENTER);
  assert(socket_selection() && socket_selection()->id == (unsigned)accepted);

  int replacement = socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0);
  assert(replacement >= 0 && replacement != accepted && dup2(replacement,accepted) == accepted);
  close(replacement);
  key(KEY_F5);
  finish();
  assert(!socket_selection() && resources.notice == T_proc_socket_updated_missing);
  size_t reused = socket_index((unsigned)accepted);
  assert(reused < resources.count && resources.rows[reused].socket.inode != inode);
  close(accepted);
  close(client);
  puts("程序通訊端的端點與佇列、詳細內容複製、重新整理及 FD 重用驗證通過。");
}

static void verify_top_io(int file,int right) {
  tap(36,134);
  struct ControlRect ranking = {right-88,40,40,36};
  tap(ranking.x+ranking.w/2,ranking.y+ranking.h/2);
  assert(monitor_fd() >= 0);
  key(KEY_ESCAPE);
  key(KEY_F7);
  uint64_t ready = hal.millis()+2000;
  while (monitor_fd() < 0 && hal.millis() < ready) {
    monitor_poll_health_reap();
    monitor_poll();
    if (monitor_fd() < 0) poll(NULL,0,10);
  }
  assert(monitor_fd() >= 0);

  static char block[64*1024];
  uint64_t deadline = hal.millis()+7000;
  while (monitor_fd() >= 0 && hal.millis() < deadline) {
    block[0] ^= 1;
    assert(pwrite(file,block,sizeof block,0) == (ssize_t)sizeof block && !fdatasync(file));
    struct pollfd reading = {monitor_fd(),POLLIN,0};
    poll(&reading,1,45);
    monitor_poll();
  }
  assert(monitor_fd() < 0);
  draw(getenv("AOS_TOP_IO_SCREENSHOT"));
  const struct Window *window = window_get(WIN_MONITOR);
  int original = window->w, y = window->y+128;
  assert(windows_press(window->x+original-1,y,NULL));
  assert(windows_move(window->x+window->min_w-1,y,false) && window->w == window->min_w);
  for (unsigned locale = 0; locale < UI_LANGUAGE_COUNT; ++locale) {
    desktop_set_language(locale);
    int title_width = window->w-4-15-38-186-36;
    assert(text_width(tr(T_top_io_title)) <= title_width);
    occlusion_draw_scene();
    assert(occlusion_hint_box(WIN_MONITOR,T_top_io_open_process).w == 26);
  }
  desktop_set_language(1);
  assert(windows_press(window->x+window->w-1,y,NULL));
  assert(windows_move(window->x+original-1,y,false) && window->w == original);
  key(KEY_HOME);
  key(KEY_ENTER);
  assert(monitor_fd() >= 0);
  deadline = hal.millis()+5000;
  while (!detail_pid && hal.millis() < deadline) {
    struct pollfd reading = {monitor_fd(),POLLIN,0};
    poll(&reading,1,20);
    monitor_poll();
  }
  assert(detail_pid == (unsigned)getpid() && resources.page == RESOURCE_ACTIVITY);
  finish();
  assert(resources.ended && resources.count == ACTIVITY_FIELDS && resources.counters.received_status);
  puts("從磁碟狀態以圖示開啟排行、辨識實際寫入程序，再以鍵盤進入同一 PID 的 I/O 詳情通過。");
}

static void verify_file_descriptor(const char *path,int left,int right) {
  assert(resources.file_details && resources.page == RESOURCE_FILES);
  char sample[PATH_MAX];
  assert(snprintf(sample,sizeof sample,"%s-descriptor-XXXXXX",path) < (int)sizeof sample);
  int fd = mkstemp(sample);
  assert(fd >= 0 && lseek(fd,32768,SEEK_SET) == 32768);
  struct stat st;
  assert(!fstat(fd,&st));
  key(KEY_F5);
  finish();
  size_t index = 0;
  while (index < resources.count && resources.rows[index].id != (unsigned)fd) ++index;
  assert(index < resources.count);
  const struct Window *window = window_get(WIN_MONITOR);
  int h = window->h-40;
  process_view_scroll_to(index,right-left,h);
  struct ControlRect row = list_view_row(resource_rows(left,right,h),(int)(index-resources.first));
  tap(row.x+20,row.y+10);
  assert(resources.page == RESOURCE_FILE_DETAIL && process_view_resources_pending());
  finish();
  const struct DescriptorSelection *details = &resources.descriptor;
  assert(!resources.notice && descriptor_visible() && details->fd == (unsigned)fd);
  assert(details->mode == T_io_rw && !strcmp(details->position,"32768") && *details->mount &&
         strtoull(details->inode,NULL,10) == st.st_ino && visible_resource_count() == FD_FIELDS);
  draw(NULL);
  char copied[CLIPBOARD_CAPACITY];
  shortcut(KEY_LEFT_CTRL,KEY_COPY);
  assert(clipboard_paste(copied) && strstr(copied,sample) && strstr(copied,"32768"));
  key(KEY_ESCAPE);
  finish();
  assert(resources.page == RESOURCE_FILES && resources.selected < resources.count &&
         resources.rows[resources.selected].id == (unsigned)fd);
  key(KEY_ENTER);
  finish();
  assert(descriptor_visible());

  assert(lseek(fd,65536,SEEK_SET) == 65536);
  key(KEY_F5);
  finish();
  assert(descriptor_visible() && !strcmp(details->position,"65536"));
  assert(!unlink(sample));
  int replacement = open(sample,O_CREAT|O_WRONLY|O_EXCL|O_CLOEXEC,0600);
  assert(replacement >= 0 && replacement != fd && dup2(replacement,fd) == fd && !close(replacement));
  key(KEY_F5);
  finish();
  assert(!descriptor_visible() && resources.notice == T_proc_fd_changed);
  key(KEY_ESCAPE);
  finish();
  assert(resources.page == RESOURCE_FILES);
  assert(!close(fd) && !unlink(sample));
  puts("檔案描述元詳情、存取模式、位移、複製、返回、重新整理與 FD 重用已驗證。");
}

int main(int argc,char **argv) {
  assert(argc == 2 && getuid() != 0 && linux_font_load("/fonts") >= 2);
  if (!strcmp(argv[1],"thresholds")) {
    occlusion_begin(frame,WIDTH,HEIGHT);
    verify_state_filters();
    verify_process_columns();
    puts("程序資源複合篩選、門檻邊界、四語欄位切換、時間與缺頁排序、選取和樹狀檢視通過");
    return 0;
  }
  verify_resource_navigation();
  verify_process_history();
  verify_memory_wire();
  verify_tree_memory_wire();
  verify_activity_wire();
  struct rlimit limit;
  assert(!getrlimit(RLIMIT_NOFILE,&limit) && limit.rlim_max >= 512);
  limit.rlim_cur = 512;
  assert(!setrlimit(RLIMIT_NOFILE,&limit));
  assert(!prctl(PR_SET_NAME,"日 desktop",0,0,0));
  int handle[40];
  for (size_t i = 0; i < sizeof handle/sizeof *handle; ++i) {
    handle[i] = open(argv[1],O_RDWR | O_CREAT | O_CLOEXEC,0600);
    assert(handle[i]>=0);
  }
  int listener = socket(AF_INET,SOCK_STREAM | SOCK_CLOEXEC,0);
  assert(listener >= 0);
  struct sockaddr_in loopback = {.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
  assert(!bind(listener,(struct sockaddr *)&loopback,sizeof loopback) && !listen(listener,1));
  socklen_t length = sizeof loopback;
  assert(!getsockname(listener,(struct sockaddr *)&loopback,&length));
  char address[32];
  snprintf(address,sizeof address,"127.0.0.1:%u",ntohs(loopback.sin_port));

  desktop_set_language(1);
  draw(NULL);
  window_close(WIN_WIFI);
  linux_open_panel(WIN_MONITOR);
  tap(38,98);
  window_close(WIN_MONITOR);
  on_key(KEY_LEFT_SHIFT,true);
  shortcut(KEY_LEFT_CTRL,KEY_ESCAPE);
  on_key(KEY_LEFT_SHIFT,false);
  assert(window_focus()==WIN_MONITOR && monitor_fd()>=0);
  uint64_t deadline = hal.millis()+5000;
  int own = -1;
  while (own < 0 && hal.millis()<deadline) {
    struct pollfd sample = {monitor_fd(),POLLIN,0};
    poll(&sample,1,20);
    monitor_poll();
    if (!committed || incomplete) continue;
    const struct Snapshot *s = snapshot();
    for (int i = 0; i < s->count; ++i)
      if (s->rows[i].pid == (unsigned)getpid()) own = i;
  }
  assert(own >= 0 && resources.available);
  const struct Window *window = window_get(WIN_MONITOR);
  int right = window->w-4-15;
  const int left = 186;
  key(KEY_F6);
  int self_row = tree_row_for((unsigned)getpid());
  assert(self_row >= 0);
  int parent_row = tree_row_for((unsigned)getppid());
  if (parent_row >= 0) {
    assert(parent_row < self_row && tree.rows[parent_row].depth + 1 == tree.rows[self_row].depth);
    assert(tree.nodes[tree.rows[self_row].index].parent == tree.rows[parent_row].index);
  }
  key(KEY_F6);
  verify_process_search(left,right);
  assert(detail_pid == (unsigned)getpid() && detail_process());
  verify_memory(left,right);
  verify_activity_counters(left,right);
  verify_identity(left,right);
  verify_control_groups(left,right);
  verify_deleted_files(argv[1],left,right);
  verify_gpu(left,right);
  tap_resource(left,right,RESOURCE_FILES);
  assert(resources.page == RESOURCE_FILES && process_view_resources_pending());
  finish();
  assert(resources.count >= 40 && !resources.notice);
  for (size_t i = 0; i < sizeof handle/sizeof *handle; ++i) {
    bool present = false;
    for (size_t j = 0; j < resources.count; ++j)
      if (resources.rows[j].id == (unsigned)handle[i] && !strcmp(resources.rows[j].title,argv[1]))
        present = true;
    assert(present);
  }
  key(KEY_END);
  assert(resources.first > 0);
  draw(getenv("AOS_PROC_FILES_SCREENSHOT"));
  verify_file_descriptor(argv[1],left,right);
  key(KEY_TAB);
  assert(resources.page == RESOURCE_SOCKETS);
  finish();
  bool present = false;
  for (size_t j = 0; j < resources.count; ++j)
    if (resources.rows[j].id == (unsigned)listener && !strcmp(resources.rows[j].title,"TCP  LISTEN") &&
        !strcmp(resources.rows[j].address,address)) present = true;
  assert(present);
  draw(getenv("AOS_PROC_SOCKETS_SCREENSHOT"));
  verify_socket_details(listener,&loopback,left,right);
  verify_locations();
  verify_threads(left,right);

  key(KEY_F5);
  assert(resources.page == RESOURCE_SOCKETS && process_view_resources_pending());
  key(KEY_LEFT);
  assert(resources.page == RESOURCE_FILES && resources.queued);
  finish();
  assert(resources.count >= 40 && !resources.notice);
  key(KEY_ESCAPE);
  assert(overview_page() && detail_pid == (unsigned)getpid());
  key(KEY_ESCAPE);
  assert(!detail_pid && visible_processes() == 1 && *filter.text);
  key(KEY_ESCAPE);
  assert(!*filter.text && !filter.indices && window_get(WIN_MONITOR)->open);
  verify_state_filters();
  verify_tree_projection(left,right);
  verify_top_io(handle[0],right);
  window_close(WIN_MONITOR);
  assert(!tree.nodes && !tree.collapsed && !tree.enabled);
  assert(!process_view_resources_pending());
  puts("程序記憶體、搜尋、系統輸入法、剪貼簿、執行位置、檔案、通訊端、執行緒、更新與捲動均通過。");
}
