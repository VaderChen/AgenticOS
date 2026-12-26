/* 卡片讀取現有服務的快照，更新完成後由桌面事件迴圈重畫。 */
#include "../clock/focus-timer.h"
enum { WIDGET_AGENDA_ROWS=5, WIDGET_SAMPLES=16 };
static struct {
  char date[11], active_date[11], recent[224], task_summary[180], next_event[196], city[160], rate_date[11], events[WIDGET_AGENDA_ROWS][196];
  unsigned count;
  uint64_t clipboard_preview;
  int temperature, aqi, weather_code;
  bool have_weather, flip_rate;
  long long weather_at;
  double rate;
  int year, month, day;
} widget_data;
static struct {
  pid_t pid;
  int fd;
  uint64_t deadline, fast_at, weather_at, fx_at;
  size_t bytes;
  char output[4096];
} widget_job={.fd=-1};
static struct FocusTimer focus_timer=FOCUS_INITIAL;
static struct {
  uint64_t resources_at, network_at, device_at, cpu, idle, rx, tx;
  int cpu_level, memory, swap;
  double down, up, samples[WIDGET_SAMPLES];
  unsigned used;
  bool ready, rates, network_baseline;
} widget_metrics;

static bool widget_visible(enum ThemeWidget id) {
  return theme_widget(id) && desktop_mode()==HOME_DESKTOP && window_focus()==WIN_NONE;
}
static struct tm widget_local_date(void) {
  time_t now=time(NULL);
  struct tm local={0};
  localtime_r(&now,&local);
  return local;
}
static void widget_day(char date[11]) {
  struct tm local=widget_local_date();
  if (widget_data.year) {
    local.tm_year=widget_data.year-1900;
    local.tm_mon=widget_data.month-1;
    local.tm_mday=widget_data.day;
  }
  if (strftime(date,11,"%Y-%m-%d",&local)!=10) date[0]=0;
}
static void widget_job_result(void) {
  widget_job.output[widget_job.bytes]=0;
  bool has_day=false;
  for (char *line=strtok(widget_job.output,"\n");line;line=strtok(NULL,"\n")) {
    if (!strncmp(line,"recent\t",7)) {
      snprintf(widget_data.recent,sizeof widget_data.recent,"%s",line+7);
      widget_data.count=0;
      widget_data.task_summary[0]=0;
      widget_data.next_event[0]=0;
      has_day=true;
    } else if (!strncmp(line,"tasks\t",6) && has_day) {
      snprintf(widget_data.task_summary,sizeof widget_data.task_summary,"%s",line+6);
    } else if (!strncmp(line,"next\t",5) && has_day) {
      snprintf(widget_data.next_event,sizeof widget_data.next_event,"%s",line+5);
    } else if (!strncmp(line,"event\t",6) && has_day && widget_data.count<WIDGET_AGENDA_ROWS) {
      char *time=line+6, *title=strchr(time,'\t');
      if (!title) continue;
      *title++=0;
      snprintf(widget_data.events[widget_data.count++],sizeof widget_data.events[0],"%s%s%s",
               time,*time ? "  " : "",title);
    } else if (!strncmp(line,"weather\t",8)) {
      char city[160];
      int temperature,aqi,code;
      long long updated;
      if (sscanf(line+8,"%d\t%d\t%d\t%lld\t%159[^\n]",&temperature,&aqi,&code,&updated,city)==5) {
        widget_data.have_weather=true;
        widget_data.temperature=temperature;
        widget_data.aqi=aqi;
        widget_data.weather_code=code;
        widget_data.weather_at=updated;
        memcpy(widget_data.city,city,strlen(city)+1);
      }
    } else if (!strncmp(line,"rate\t",5)) {
      double rate;
      char date[11];
      if (sscanf(line+5,"%lf\t%10s",&rate,date)==2 && isfinite(rate) && rate>0.0) {
        widget_data.rate=rate;
        memcpy(widget_data.rate_date,date,strlen(date)+1);
      }
    }
  }
  if (has_day) memcpy(widget_data.date,widget_data.active_date,sizeof widget_data.date);
  desktop_invalidate();
}
static void widget_data_poll(uint64_t now) {
  if (widget_job.pid>0) {
    if (widget_job.fd>=0) {
      size_t room=sizeof widget_job.output-1-widget_job.bytes;
      ssize_t n=room ? read(widget_job.fd,widget_job.output+widget_job.bytes,room) : 0;
      if (n>0) widget_job.bytes+=(size_t)n;
      else if (!n || (errno!=EAGAIN && errno!=EINTR)) {
        close(widget_job.fd);
        widget_job.fd=-1;
      }
    }
    if (now>=widget_job.deadline) {
      kill(widget_job.pid,SIGKILL);
      if (widget_job.fd>=0) { close(widget_job.fd); widget_job.fd=-1; }
    }
    int status;
    if (widget_job.fd<0 && waitpid(widget_job.pid,&status,WNOHANG)!=0) {
      widget_job_result();
      widget_job.pid=0;
    }
    if (widget_job.pid>0) return;
  }
  bool weather=widget_visible(THEME_WIDGET_WEATHER) && now>=widget_job.weather_at;
  bool tasks=widget_visible(THEME_WIDGET_TODO);
  bool daily=tasks || widget_visible(THEME_WIDGET_CALENDAR) || widget_visible(THEME_WIDGET_CLOCK) ||
             widget_visible(THEME_WIDGET_RECENT);
  bool exchange=widget_visible(THEME_WIDGET_EXCHANGE) && now>=widget_job.fx_at;
  char date[11];
  widget_day(date);
  const char *languages[]={"en","zh-TW","ja","ko"};
  bool fast=daily && (now>=widget_job.fast_at || strcmp(date,widget_data.active_date));
  if (!exchange && !weather && !fast) return;
  bool rate_job=exchange && !weather;
  memcpy(widget_data.active_date,date,sizeof date);
  char *args[]={"agenticos",rate_job ? "--widget-fx" : "--widget-daily",
                rate_job ? NULL : date,weather ? (char *)languages[desktop_locale()%4] : "",tasks ? "tasks" : NULL,NULL};
  widget_job.bytes=0;
  widget_job.deadline=now+19000;
  widget_job.pid=desktop_start_helper("/opt/agenticos/agenticos",args,&widget_job.fd,false);
  if (widget_job.pid>0) {
    int flags=fcntl(widget_job.fd,F_GETFL);
    if (flags<0 || fcntl(widget_job.fd,F_SETFL,flags|O_NONBLOCK)<0) {
      close(widget_job.fd);
      widget_job.fd=-1;
      kill(widget_job.pid,SIGKILL);
    }
    else shutdown(widget_job.fd,SHUT_WR);
  }
  if (rate_job) widget_job.fx_at=now+900000;
  else widget_job.fast_at=now+15000;
  if (weather) widget_job.weather_at=now+1200000;
}
static struct DeviceReading { char name[64]; int percent; } device_readings[6];
static unsigned device_count;
static void widget_sample_batteries(void) {
  DIR *devices=opendir("/sys/class/power_supply");
  device_count=0;
  if (!devices) return;
  struct dirent *entry;
  while (device_count<DS_LEN(device_readings) && (entry=readdir(devices))) {
    if (entry->d_name[0]=='.' || !strncmp(entry->d_name,"BAT",3)) continue;
    char path[PATH_MAX];
    snprintf(path,sizeof path,"/sys/class/power_supply/%s/capacity",entry->d_name);
    FILE *file=fopen(path,"r");
    if (!file) continue;
    int capacity=-1;
    bool have=fscanf(file,"%d",&capacity)==1 && capacity>=0 && capacity<=100;
    fclose(file);
    if (!have) continue;
    struct DeviceReading *row=&device_readings[device_count++];
    row->percent=capacity;
    snprintf(row->name,sizeof row->name,"%.63s",entry->d_name);
    snprintf(path,sizeof path,"/sys/class/power_supply/%s/model_name",entry->d_name);
    file=fopen(path,"r");
    if (file) {
      char name[64];
      if (fgets(name,sizeof name,file) && name[0]!='\n') {
        name[strcspn(name,"\r\n")]=0;
        snprintf(row->name,sizeof row->name,"%s",name);
      }
      fclose(file);
    }
  }
  closedir(devices);
}
static int widget_usage(unsigned long long total,unsigned long long available) {
  return total && available<=total ? (int)((total-available)*100.0/total) : -1;
}
static void widget_memory_readings(FILE *file) {
  char line[256];
  unsigned long long total=0,available=~0ULL,swap=0,free_swap=~0ULL;
  bool have_swap=false;
  while (file && fgets(line,sizeof line,file)) {
    if (sscanf(line,"MemTotal: %llu",&total)==1) continue;
    if (sscanf(line,"MemAvailable: %llu",&available)==1) continue;
    if (sscanf(line,"SwapTotal: %llu",&swap)==1) have_swap=true;
    else if (sscanf(line,"SwapFree: %llu",&free_swap)!=1) continue;
    if (total && available!=~0ULL && have_swap && free_swap!=~0ULL) break;
  }
  widget_metrics.memory=widget_usage(total,available);
  widget_metrics.swap=widget_usage(swap,free_swap);
}
static void widget_sample_resources(uint64_t now) {
  widget_metrics.ready=false;
  if (now-widget_metrics.resources_at>6000) widget_metrics.cpu=0;
  unsigned long long value[8]={0};
  bool sampled=false;
  FILE *file=fopen("/proc/stat","r");
  if (file) {
    if (fscanf(file,"cpu %llu %llu %llu %llu %llu %llu %llu %llu",
               &value[0],&value[1],&value[2],&value[3],&value[4],&value[5],&value[6],&value[7])>=4) {
      uint64_t total=0,idle=value[3]+value[4];
      for (unsigned i=0;i<8;++i) total+=value[i];
      if (widget_metrics.cpu && total>widget_metrics.cpu && idle>=widget_metrics.idle) {
        uint64_t ticks=total-widget_metrics.cpu, idle_ticks=idle-widget_metrics.idle;
        widget_metrics.cpu_level=idle_ticks<ticks ? (int)((ticks-idle_ticks)*100/ticks) : 0;
        widget_metrics.ready=true;
      }
      sampled=true;
      widget_metrics.cpu=total;
      widget_metrics.idle=idle;
    }
    fclose(file);
  }
  if (!sampled) widget_metrics.cpu=0;
  file=fopen("/proc/meminfo","r");
  widget_memory_readings(file);
  if (file) fclose(file);
  widget_metrics.resources_at=now;
}
static void widget_sample_network(uint64_t now) {
  char line[256];
  FILE *file=fopen("/proc/net/dev","r");
  bool baseline=widget_metrics.network_baseline && now-widget_metrics.network_at<=6000;
  widget_metrics.network_baseline=widget_metrics.rates=false;
  if (file) {
    uint64_t rx=0,tx=0;
    bool interface=false;
    while (fgets(line,sizeof line,file)) {
      char name[32];
      unsigned long long input,output;
      if (sscanf(line," %31[^:]: %llu %*s %*s %*s %*s %*s %*s %*s %llu",name,&input,&output)!=3 ||
          !strcmp(name,"lo")) continue;
      rx+=input;
      tx+=output;
      interface=true;
    }
    fclose(file);
    if (interface && baseline && rx>=widget_metrics.rx && tx>=widget_metrics.tx) {
      double scale=0.008/(now-widget_metrics.network_at);
      widget_metrics.down=(rx-widget_metrics.rx)*scale;
      widget_metrics.up=(tx-widget_metrics.tx)*scale;
      if (widget_metrics.used==WIDGET_SAMPLES) {
        memmove(widget_metrics.samples,widget_metrics.samples+1,(WIDGET_SAMPLES-1)*sizeof(double));
        --widget_metrics.used;
      }
      widget_metrics.samples[widget_metrics.used++]=widget_metrics.down+widget_metrics.up;
      widget_metrics.rates=true;
    }
    widget_metrics.network_baseline=interface;
    widget_metrics.rx=rx;
    widget_metrics.tx=tx;
  }
  if (!widget_metrics.rates) widget_metrics.used=0;
  widget_metrics.network_at=now;
}
static enum ThemeWidget gallery_selected(void);
static bool widget_metric_due(enum ThemeWidget id,uint64_t last,uint64_t now) {
  /* 閒置時合併桌面讀值與重繪。保持低於流量及 CPU 差分樣本的六秒有效期。
     操作桌面或預覽元件時恢復原本的更新頻率。 */
  bool gallery = window_focus()==WIN_WIDGET_GALLERY;
  unsigned interval = !gallery && screen_idle_quiet(now) ? 4800 : 2000;
  if (last && now-last<interval) return false;
  return gallery ? gallery_selected()==id : widget_visible(id);
}
static void widget_sample_metrics(uint64_t now) {
  bool devices=widget_metric_due(THEME_WIDGET_DEVICE,widget_metrics.device_at,now);
  bool resources=widget_metric_due(THEME_WIDGET_RESOURCES,widget_metrics.resources_at,now);
  bool network=widget_metric_due(THEME_WIDGET_NETWORK,widget_metrics.network_at,now);
  if (devices) {
    widget_sample_batteries();
    widget_metrics.device_at=now;
  }
  if (resources) widget_sample_resources(now);
  if (network) widget_sample_network(now);
  if (devices || resources || network) desktop_invalidate();
}
static unsigned focus_remaining(uint64_t now) {
  return (focus_left(&focus_timer,now)+999)/1000;
}
static void focus_expire(uint64_t now) {
  if (!focus_update(&focus_timer,now)) return;
  /* 跨過多個階段只提示一次，沿用勿擾與鎖定畫面的通知規則。 */
  unsigned title=T_widget_pomodoro;
  if (focus_timer.cycle)
    title=!focus_timer.remaining_ms ? T_widget_focus_complete :
          focus_timer.resting ? T_widget_focus_work : T_widget_focus_break;
  notification_timer_banner(tr(title));
  if (widget_visible(THEME_WIDGET_POMODORO)) desktop_invalidate();
}
static bool focus_action(const char *action,uint64_t now) {
  focus_expire(now);
  if (!focus_apply(&focus_timer,action,now)) return false;
  if (strcmp(action,"status")) desktop_invalidate();
  return true;
}
static struct ControlRect focus_mode_box(struct ControlRect box) {
  int width=box.w>=210 ? 60 : box.w>=150 ? 48 : 35;
  return (struct ControlRect){box.x+box.w-42-width,box.y+4,width,22};
}
static struct ControlRect focus_duration_box(struct ControlRect box) {
  return (struct ControlRect){box.x+71,box.y+box.h-28,box.w-84,23};
}
static void focus_next_duration(uint64_t now) {
  for (unsigned i=0;i<FOCUS_PRESETS;++i) {
    if (focus_timer.focus_ms==focus_presets[i].minutes*FOCUS_MINUTE) {
      focus_action(focus_presets[(i+1)%FOCUS_PRESETS].action,now);
      break;
    }
  }
}
static size_t focus_request(const char *action,char *out,size_t size) {
  uint64_t now=hal.millis();
  if (size<64 || !focus_action(action,now)) return 0;
  const char *state=focus_timer.deadline ? "running" : focus_timer.paused ? "paused" :
                    focus_timer.remaining_ms ? "idle" : "finished";
  unsigned left=focus_left(&focus_timer,now),duration=focus_duration(&focus_timer);
  int n=focus_timer.cycle ?
    snprintf(out,size,"v2\t%s\t%u\t%u\t%s\t%u\t%u\n",state,left,duration,
             focus_phase(&focus_timer),focus_timer.round,focus_timer.focus_ms) :
    snprintf(out,size,"v1\t%s\t%u\t%u\n",state,left,duration);
  return n>0 && (size_t)n<size ? (size_t)n : 0;
}
void desktop_design_tick(uint64_t now) {
  widget_data_poll(now);
  widget_sample_metrics(now);
  focus_expire(now);
  static unsigned last=FOCUS_DEFAULT/1000;
  unsigned value=focus_remaining(now);
  if (value!=last) {
    last=value;
    if (widget_visible(THEME_WIDGET_POMODORO)) desktop_invalidate();
  }
}

/* 依卡片正文尺寸分配列高。控制項與標題保留自己的範圍，不跟著字級放大。 */
static int widget_limit(int n,int low,int high) {
  return n<low ? low : n>high ? high : n;
}
static struct ControlRect widget_body(struct ControlRect box,int footer) {
  return (struct ControlRect){box.x+9,box.y+28,box.w-18,box.h-28-footer};
}
static struct ControlRect widget_row(struct ControlRect area,int i,int count) {
  if (count<=0 || i<0 || i>=count || area.h<=0) return (struct ControlRect){0};
  int top=area.h*i/count;
  area.y+=top;
  area.h=area.h*(i+1)/count-top;
  return area;
}
static void widget_label(struct ControlRect area,const char *text,unsigned ink,int size,bool center,bool bold) {
  if (area.h<10 || area.w<8 || !*text) return;
  int px=widget_limit(size,9,area.h-2);
  int available=area.w-2-bold;
  int w=text_width_pixels(text,px);
  if (w>available && px>11) {
    px=widget_limit((int)((long long)px*available/w),11,px);
    while (px>11 && text_width_pixels(text,px)>available) --px;
  }
  row_label_pixels_weight(area.x+1,area.y,area.w-2,area.h,text,ink,px,center,bold);
}
static void widget_message(struct ControlRect box,int footer,const char *text,unsigned ink) {
  struct ControlRect body=widget_body(box,footer);
  widget_label(body,text,ink,linux_font_pixels(15),true,false);
}
static struct ControlRect widget_line(struct ControlRect box,int row) {
  return (struct ControlRect){box.x+9,box.y+30+row*22,box.w-18,21};
}
static void widget_text(struct ControlRect box,int row,const char *text,unsigned ink) {
  struct ControlRect r=widget_line(box,row);
  if (r.y+r.h<=box.y+box.h-3) widget_label(r,text,ink,linux_font_pixels(15),false,false);
}
static void widget_meter(int x,int y,int width,int percent) {
  if (width<2) return;
  rounded(x,y,width,5,2,LINE);
  int filled=width*(percent<0 ? 0 : percent>100 ? 100 : percent)/100;
  if (filled) rounded(x,y,filled,5,filled<4 ? 0 : 2,ACCENT);
}
static struct ControlRect widget_button(struct ControlRect box,int index) {
  return (struct ControlRect){box.x+8+index*31,box.y+box.h-28,27,23};
}
static bool widget_preview;
static void widget_control_hint(struct ControlRect box,unsigned title) {
  if (!widget_preview) control_hint(box,title);
}
static void widget_icon_button(struct ControlRect box,int index,enum Icon icon,unsigned hint) {
  struct ControlRect r=widget_button(box,index);
  control_draw_icon(r,icon,false,false);
  widget_control_hint(r,hint);
}
static struct ControlRect widget_slider_track(struct ControlRect box) {
  return (struct ControlRect){box.x+14,box.y+28+(box.h-46)/2,box.w-36,18};
}
static void widget_arc(float cx,float cy,float radius,int percent,int sweep) {
  int steps=sweep==180 ? 24 : 40;
  for (int i=0;i<steps;++i) {
    float a=(float)(-90-(sweep==180 ? 90 : 0)+sweep*i/steps)*0.01745329252f;
    float b=(float)(-90-(sweep==180 ? 90 : 0)+sweep*(i+1)/steps)*0.01745329252f;
    ds_aa_line(cx+cosf(a)*radius,cy+sinf(a)*radius,cx+cosf(b)*radius,cy+sinf(b)*radius,
               2.8f,i*100/steps<percent ? ACCENT : LINE,255);
  }
}
static void widget_draw_slider(struct ControlRect box,int percent) {
  struct ControlRect r=widget_slider_track(box);
  if (percent<0) {
    widget_message(box,7,"—",DIM);
    return;
  }
  widget_meter(r.x,r.y+7,r.w,percent);
  int thumb=r.x+r.w*percent/100;
  rounded(thumb-5,r.y+4,10,11,5,ACCENT);
}
static bool widget_local_path(enum ThemeWidget id,char path[PATH_MAX]) {
  const struct passwd *user=geteuid() ? getpwuid(geteuid()) : getpwnam("agenticos");
  const char *home=user ? user->pw_dir : getenv("HOME");
  const char *name=id==THEME_WIDGET_TODO ? "checklist" : id==THEME_WIDGET_TEAM ? "team" : "notes";
  return home && *home && snprintf(path,PATH_MAX,"%s/.agenticos-widget-%s.txt",home,name)<PATH_MAX;
}
static size_t widget_read_rows(enum ThemeWidget id,char lines[][160],size_t maximum) {
  char path[PATH_MAX];
  if (!widget_local_path(id,path)) return 0;
  int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd<0) return 0;
  struct stat info;
  if (fstat(fd,&info) || !S_ISREG(info.st_mode) || info.st_size>64*1024) { close(fd); return 0; }
  FILE *file=fdopen(fd,"r");
  if (!file) { close(fd); return 0; }
  size_t count=0;
  char line[1024];
  while (count<maximum && fgets(line,sizeof line,file)) {
    size_t n=strcspn(line,"\r\n");
    if (n>=160) n=159;
    while (n && ((unsigned char)line[n]&0xc0)==0x80) --n;
    memcpy(lines[count],line,n);
    lines[count++][n]=0;
  }
  fclose(file);
  return count;
}
static void widget_edit_file(enum ThemeWidget id) {
  char path[PATH_MAX];
  if (!widget_local_path(id,path)) return;
  int fd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
  if (fd<0) {
    struct stat info;
    if (errno==EEXIST && !lstat(path,&info) && S_ISREG(info.st_mode)) text_editor_open(path);
    return;
  }
  const struct passwd *user=geteuid() ? NULL : getpwnam("agenticos");
  bool ok=!user || fchown(fd,user->pw_uid,user->pw_gid)==0;
  ok=!close(fd) && ok;
  if (ok) text_editor_open(path);
  else unlink(path);
}
static bool widget_todo_mark(char row[160],bool flip) {
  bool checked=!strncmp(row,"[x] ",4) || !strncmp(row,"[X] ",4);
  if (flip && (checked || !strncmp(row,"[ ] ",4))) row[1]=checked ? ' ' : 'x';
  return checked;
}
static bool widget_todo_toggle(size_t target) {
  char path[PATH_MAX],temporary[PATH_MAX];
  if (!widget_local_path(THEME_WIDGET_TODO,path) ||
      snprintf(temporary,sizeof temporary,"%s.XXXXXX",path)>=(int)sizeof temporary) return false;
  int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd<0) return false;
  struct stat info;
  bool ok=!fstat(fd,&info) && S_ISREG(info.st_mode) && info.st_size<=64*1024;
  FILE *source=ok ? fdopen(fd,"r") : NULL;
  if (!source) { close(fd); return false; }
  int output=mkstemp(temporary);
  if (output<0) { fclose(source); return false; }
  if (!geteuid() && fchown(output,info.st_uid,info.st_gid)) {
    close(output); fclose(source); unlink(temporary); return false;
  }
  FILE *dest=fdopen(output,"w");
  if (!dest) { close(output); fclose(source); unlink(temporary); return false; }
  char *line=NULL;
  size_t capacity=0,index=0;
  bool changed=false;
  while (getline(&line,&capacity,source)>=0) {
    if (index++==target) {
      if (!strncmp(line,"[ ] ",4) || !strncmp(line,"[x] ",4) || !strncmp(line,"[X] ",4))
        widget_todo_mark(line,true);
      else fputs("[x] ",dest);
      changed=true;
    }
    if (fputs(line,dest)==EOF) { ok=false; break; }
  }
  free(line);
  ok=ok && !ferror(source) && changed && !fflush(dest) && !fsync(output);
  fclose(source);
  ok=!fclose(dest) && ok && !rename(temporary,path);
  if (!ok) unlink(temporary);
  return ok;
}
static void widget_draw_agenda(struct ControlRect box,int first) {
  char date[11];
  widget_day(date);
  bool loaded=!strcmp(date,widget_data.date);
  if (!loaded || !widget_data.count) widget_text(box,first,tr(loaded ? T_widget_no_events : T_monitor_loading),DIM);
  else for (unsigned i=0;i<widget_data.count;++i) widget_text(box,first+(int)i,widget_data.events[i],INK);
}
static struct ControlRect widget_calendar_day(struct ControlRect box,int day) {
  struct PickerValue date={widget_data.year,widget_data.month,1,0,0};
  if (!date.year) {
    struct tm local=widget_local_date();
    date.year=local.tm_year+1900; date.month=local.tm_mon+1;
  }
  if (day>picker_days(date.year,date.month)) return (struct ControlRect){0};
  int cell=(box.w-18)/7;
  int n=picker_first_weekday(date)+day-1;
  return (struct ControlRect){box.x+9+n%7*cell,box.y+68+n/7*15,cell,15};
}
static void widget_calendar_select(int month_delta,int day) {
  struct tm local=widget_local_date();
  if (!widget_data.year) {
    widget_data.year=local.tm_year+1900;
    widget_data.month=local.tm_mon+1;
    widget_data.day=local.tm_mday;
  }
  int index=(widget_data.year-1)*12+widget_data.month-1+month_delta;
  if (index<0 || index>=9999*12) return;
  widget_data.year=index/12+1;
  widget_data.month=index%12+1;
  int limit=picker_days(widget_data.year,widget_data.month);
  widget_data.day=day ? day : widget_data.day>limit ? limit : widget_data.day;
  widget_job.fast_at=0;
}
static struct ControlRect calendar_grid(struct ControlRect box) {
  if (box.w>=285) box.w=box.w/2;
  return box;
}
static void widget_draw_calendar(struct ControlRect box) {
  if (box.h<162) { widget_draw_agenda(box,0); return; }
  struct ControlRect grid=calendar_grid(box);
  char date[11], month[8];
  widget_day(date);
  snprintf(month,sizeof month,"%.7s",date);
  widget_label((struct ControlRect){grid.x+29,grid.y+30,grid.w-58,21},month,INK,linux_font_pixels(15),true,false);
  linux_icon(IC_BACK,grid.x+10,grid.y+33,14,DIM,0);
  linux_icon(IC_FORWARD,grid.x+grid.w-23,grid.y+33,14,DIM,0);
  static const unsigned days[]={T_alarm_sun,T_alarm_mon,T_alarm_tue,T_alarm_wed,T_alarm_thu,T_alarm_fri,T_alarm_sat};
  int span=(grid.w-18)/7;
  for (int d=0;d<7;++d)
    row_label_pixels(grid.x+9+d*span,grid.y+51,span,15,tr(days[d]),DIM,10,true);
  for (int d=1;d<=31;++d) {
    struct ControlRect r=widget_calendar_day(grid,d);
    if (!r.w) break;
    char number[4];
    snprintf(number,sizeof number,"%d",d);
    bool selected=d==atoi(date+8);
    if (selected) rounded(r.x,r.y,r.w,r.h,4,ACCENT);
    row_label_pixels(r.x,r.y,r.w,r.h,number,selected ? ON_ACCENT : INK,11,true);
  }
  if (grid.w!=box.w) {
    rect(grid.x+grid.w,grid.y+36,1,grid.h-47,LINE);
    box.x+=grid.w+3;
    box.w-=grid.w+3;
    widget_text(box,0,date,DIM);
    widget_draw_agenda(box,1);
  }
}

static unsigned widget_weather_caption(int code) {
  if (code==0) return T_widget_weather_clear;
  if (code<4) return T_widget_weather_cloudy;
  if (code<50) return T_widget_weather_fog;
  if ((code>=71 && code<=77) || code==85 || code==86) return T_widget_weather_snow;
  return code>=95 ? T_widget_weather_storm : T_widget_weather_rain;
}
static void widget_weather_icon(int x,int y,int size,unsigned kind) {
  float s=size/40.f, cx=x+20*s, cy=y+20*s;
  if (kind==T_widget_weather_clear) {
    ds_aa_circle(cx,cy,10*s,0xe69920,255);
    for (int i=0;i<8;++i) {
      float a=i*.78539816f,dx=cosf(a)*s,dy=sinf(a)*s;
      ds_aa_line(cx+14*dx,cy+14*dy,cx+18*dx,cy+18*dy,2.7f*s,0xe69920,255);
    }
    return;
  }
  if (kind==T_widget_weather_cloudy) ds_aa_circle(cx+8*s,cy-8*s,8*s,0xe69920,255);
  float base=cy+(kind==T_widget_weather_cloudy ? 7 : 0)*s;
  unsigned cloud=kind==T_widget_weather_storm ? DIM : ACCENT;
  ds_aa_circle(cx-s,base-5*s,10*s,cloud,255);
  ds_aa_line(cx-11*s,base,cx+11*s,base,13*s,cloud,255);
  if (kind==T_widget_weather_cloudy) return;
  if (kind==T_widget_weather_storm) {
    ds_aa_line(cx+s,cy+5*s,cx-4*s,cy+12*s,3*s,0xe69920,255);
    ds_aa_line(cx-4*s,cy+12*s,cx+4*s,cy+12*s,3*s,0xe69920,255);
    ds_aa_line(cx+4*s,cy+12*s,cx-s,cy+19*s,3*s,0xe69920,255);
  } else if (kind==T_widget_weather_fog) {
    for (int i=0;i<2;++i) ds_aa_line(cx-13*s,cy+(11+5*i)*s,cx+13*s,cy+(11+5*i)*s,2*s,DIM,255);
  } else for (int i=-1;i<=1;++i) {
    float xx=cx+i*10*s;
    if (kind==T_widget_weather_snow) ds_aa_circle(xx,cy+(i ? 12 : 16)*s,2.5f*s,ACCENT,255);
    else ds_aa_line(xx+s,cy+10*s,xx-2*s,cy+16*s,2.4f*s,ACCENT,255);
  }
}
static void widget_draw_weather(struct ControlRect box) {
  bool sample=!widget_data.have_weather && widget_preview;
  if (!sample && !widget_data.have_weather) {
    widget_message(box,8,tr(T_monitor_no_reading),DIM);
    return;
  }
  unsigned kind=widget_weather_caption(sample ? 2 : widget_data.weather_code);
  int aqi=sample ? 32 : widget_data.aqi;
  const char *city=sample ? tr(T_widget_gallery_sample_place) : widget_data.city;
  bool stale=!sample && (long long)time(NULL)-widget_data.weather_at>1200;
  char temp[32],detail[224];
  snprintf(temp,sizeof temp,"%d°C",sample ? 22 : widget_data.temperature);
  struct ControlRect body=widget_body(box,9);
  if (body.h<48) {
    snprintf(detail,sizeof detail,"%s  %s",temp,tr(kind));
    widget_label(body,detail,INK,linux_font_pixels(15),true,true);
    return;
  }
  int line=widget_limit(body.h/4,17,linux_font_pixels(23));
  int block=widget_limit(body.h,0,2*line+70);
  body.y+=(body.h-block)/2;
  struct ControlRect top={body.x,body.y,body.w,block-line*2};
  int icon=widget_limit(top.h-2,0,58);
  if (icon>body.w/3) icon=body.w/3;
  if (icon>=22) {
    widget_weather_icon(body.x+body.w-icon-3,top.y+(top.h-icon)/2,icon,kind);
    top.w-=icon+6;
  }
  widget_label(top,temp,INK,widget_limit(top.h-2,12,56),true,true);
  struct ControlRect caption={body.x,body.y+top.h,body.w,line};
  if (aqi>=0) snprintf(detail,sizeof detail,"%s · AQI %d",tr(kind),aqi);
  else snprintf(detail,sizeof detail,"%s",tr(kind));
  widget_label(caption,detail,INK,linux_font_pixels(15),true,false);
  caption.y+=line;
  if (stale) snprintf(detail,sizeof detail,"%s · %s",tr(T_widget_stale),city);
  else snprintf(detail,sizeof detail,"%s",city);
  widget_label(caption,detail,DIM,linux_font_pixels(14),true,false);
}
static void widget_draw_clock(struct ControlRect box,const char *clock,const char *date,const char *event) {
  if (box.h<95) {
    widget_label((struct ControlRect){box.x+8,box.y+3,box.w-50,24},clock,INK,21,true,true);
    widget_message(box,6,date,DIM);
    return;
  }
  int detail=widget_limit(box.h/5,18,linux_font_pixels(24));
  int lines=*event ? 2 : 1;
  int room=box.h-27;
  int height=widget_limit(room-lines*detail,20,76);
  int top=box.y+18+(room-height-lines*detail)/2;
  struct ControlRect row={box.x+10,top,box.w-20,height};
  widget_label(row,clock,INK,height-3,true,true);
  row.y+=height; row.h=detail;
  widget_label(row,date,DIM,linux_font_pixels(16),true,false);
  if (*event) {row.y+=detail;widget_label(row,event,ACCENT,linux_font_pixels(14),true,false);}
}
static void widget_draw_resources(struct ControlRect box) {
  int readings[]={widget_metrics.ready ? widget_metrics.cpu_level : -1,
                  widget_metrics.resources_at ? widget_metrics.memory : -1,
                  widget_metrics.resources_at ? widget_metrics.swap : -1};
  const char *names[]={"CPU","RAM",tr(T_monitor_swap)};
  struct ControlRect body=widget_body(box,9);
  int rows=widget_limit(body.h/18,1,readings[2]>=0 ? 3 : 2);
  bool gauge=body.h>=127 && body.w>=62;
  if (gauge) {
    int radius=widget_limit(body.h/4,26,50);
    if (radius>body.w/2-3) radius=body.w/2-3;
    widget_arc(box.x+box.w/2,body.y+radius+5,radius,readings[0],180);
    body.y+=radius+12; body.h-=radius+12;
  }
  for (int i=0;i<rows;++i) {
    struct ControlRect row=widget_row(body,i,rows);
    char value[24];
    if (readings[i]>=0) snprintf(value,sizeof value,"%d%%",readings[i]);
    else snprintf(value,sizeof value,"—");
    // 窄卡片把用量條放在文字下方，保留完整的百分比欄。
    bool stacked=row.w<163 && row.h>=32 && readings[i]>=0 && (i || !gauge);
    if (stacked) {
      widget_meter(row.x+1,row.y+row.h-10,row.w-2,readings[i]);
      row.h-=10;
    }
    int px=widget_limit(row.h-4,11,widget_limit(linux_font_pixels(16),11,row.w<163 ? 19 : 24));
    int gap=row.w<163 ? 5 : 0;
    int left=widget_limit((row.w-gap)/2,0,62),right=widget_limit(row.w-left-gap,0,65);
    widget_label((struct ControlRect){row.x,row.y,left,row.h},names[i],INK,px,false,false);
    widget_label((struct ControlRect){row.x+row.w-right,row.y,right,row.h},value,readings[i]<0 ? DIM : INK,px,true,true);
    if (row.w-left-right>=36 && readings[i]>=0)
      widget_meter(row.x+left+2,row.y+(row.h-5)/2,row.w-left-right-6,readings[i]);
  }
}
static double exchange_amount=1;
static void widget_draw_rate(struct ControlRect box) {
  char value[80];
  const char *from=widget_data.flip_rate ? "TWD" : "USD", *to=widget_data.flip_rate ? "USD" : "TWD";
  if (!widget_data.rate) {
    widget_message(box,7,tr(T_monitor_no_reading),DIM);
    return;
  }
  double rate=widget_data.flip_rate ? 1/widget_data.rate : widget_data.rate;
  snprintf(value,sizeof value,"%.0f %s = %.6g %s",exchange_amount,from,exchange_amount*rate,to);
  struct ControlRect body=widget_body(box,box.h>=105 ? 31 : 6);
  widget_label(widget_row(body,0,box.h>=105 ? 2 : 1),value,INK,linux_font_pixels(18),true,true);
  if (box.h>=105) {
    snprintf(value,sizeof value,"%s · Frankfurter",widget_data.rate_date);
    widget_label(widget_row(body,1,2),value,DIM,linux_font_pixels(14),true,false);
    widget_icon_button(box,0,IC_RELOAD,T_widget_rate_swap);
    widget_icon_button(box,1,IC_MINIMIZE,T_widget_exchange_amount);
    widget_icon_button(box,2,IC_ADD,T_widget_exchange_amount);
  }
}
static void widget_draw_network(struct ControlRect box,struct DesktopIndicators status) {
  char value[90];
  if (widget_metrics.rates && status.connected) {
    snprintf(value,sizeof value,"↓ %.1f / ↑ %.1f Mbps",widget_metrics.down,widget_metrics.up);
    if (widget_metrics.used>1 && box.h>90) {
      widget_text(box,0,value,INK);
      double max=0.01;
      unsigned count=widget_metrics.used;
      for (unsigned i=0;i<count;++i) if (widget_metrics.samples[i]>max) max=widget_metrics.samples[i];
      static struct LineCache segments[WIDGET_SAMPLES-1];
      bool hosted=linux_host_fullscreen_supported();
      for (unsigned i=1;i<count;++i) {
        float x=box.x+10+(box.w-22)*(i-1)/(count-1);
        float next=box.x+10+(box.w-22)*i/(count-1);
        float y=box.y+box.h-15;
        float y0=y-(float)(widget_metrics.samples[i-1]*(box.h-74)/max);
        float y1=y-(float)(widget_metrics.samples[i]*(box.h-74)/max);
        if (hosted) cached_line(&segments[i-1],x,y0,next,y1,1.7f,ACCENT,255);
        else ds_aa_line(x,y0,next,y1,1.7f,ACCENT,255);
      }
    } else widget_message(box,7,value,INK);
  } else widget_message(box,7,tr(status.connected ? T_monitor_loading : T_disconnected),DIM);
}
/* 保留文字清單的編輯與勾選，底部獨立顯示待辦程式的到期摘要。 */
static struct ControlRect widget_tasks_link(struct ControlRect box) {
  struct ControlRect link=widget_button(box,1);
  link.w=box.w-50;
  return link;
}
static void widget_draw_file(enum ThemeWidget id,struct ControlRect box) {
  char rows[24][160];
  size_t count=widget_read_rows(id,rows,DS_LEN(rows));
  int start=0;
  if (id==THEME_WIDGET_TODO && count && box.h>=111) {
    int complete=0;
    for (size_t i=0;i<count;++i) complete+=widget_todo_mark(rows[i],false);
    char progress[25];
    snprintf(progress,sizeof progress,"%d / %zu",complete,count);
    widget_label((struct ControlRect){box.x+8,box.y+30,47,21},progress,DIM,14,true,false);
    widget_meter(box.x+57,box.y+40,box.w-72,complete*100/(int)count);
    start=1;
  }
  for (size_t i=0;i<count;++i) {
    struct ControlRect r=widget_line(box,(int)i+start);
    if (r.y+r.h>box.y+box.h-(box.h>=105 ? 30 : 4)) break;
    bool todo=id==THEME_WIDGET_TODO;
    bool checked=todo && widget_todo_mark(rows[i],false);
    bool marked=todo && (checked || !strncmp(rows[i],"[ ] ",4));
    if (todo) {
      control_field(r.x+1,r.y+3,14,14,checked);
      if (checked) linux_icon(IC_CHECK,r.x+2,r.y+4,12,ACCENT,0);
      r.x+=21; r.w-=21;
    } else if (id==THEME_WIDGET_TEAM) {
      char *presence=strchr(rows[i],'\t');
      unsigned color=DIM;
      if (presence) {
        *presence++=0;
        if (!strcmp(presence,"online")) color=0x319566;
        else if (!strcmp(presence,"busy")) color=0xce8943;
        else if (!strcmp(presence,"focus")) color=0x8a69c7;
      }
      rounded(r.x+2,r.y+7,8,8,4,color);
      r.x+=17; r.w-=17;
    }
    widget_label(r,rows[i]+(marked ? 4 : 0),checked ? DIM : INK,linux_font_pixels(15),false,false);
  }
  if (id==THEME_WIDGET_TODO && box.h>=105) {
    struct ControlRect link=widget_tasks_link(box);
    widget_icon_button(box,1,IC_CHECK,T_widget_todo);
    link.x+=29; link.w-=29;
    if (link.w>12) widget_label(link,widget_data.task_summary[0] ? widget_data.task_summary : tr(T_widget_todo),
                                ACCENT,linux_font_pixels(13),false,false);
  }
  if (!count) widget_message(box,box.h>=105 ? 30 : 5,tr(id==THEME_WIDGET_TEAM ? T_widget_team_empty :
                              id==THEME_WIDGET_TODO ? T_widget_edit_todo : T_widget_show_notes),DIM);
  if (box.h>=105 && (id!=THEME_WIDGET_TEAM || count))
    widget_icon_button(box,0,IC_FILE_PLUS,id==THEME_WIDGET_TODO ? T_widget_edit_todo :
                       id==THEME_WIDGET_TEAM ? T_widget_team_edit : T_widget_edit_notes);
}
/* 模式與輪次共用標題列。縮成一格高時，將倒數留在右下角，休息時從標題跳過。 */
static void focus_header(struct ControlRect box) {
  struct ControlRect button=focus_mode_box(box);
  bool narrow=box.w<150,select=focus_selectable(&focus_timer);
  unsigned label=narrow ? T_widget_focus_work : T_widget_pomodoro;
  if (!select && focus_timer.cycle) {
    label=!focus_timer.resting ? T_widget_focus_work :
          focus_timer.round==FOCUS_ROUNDS && !narrow ? T_widget_focus_long : T_widget_focus_break;
  }
  if (!narrow) linux_icon(IC_COUNTDOWN,box.x+8,box.y+7,16,ACCENT,0);
  int x=box.x+(narrow ? 7 : 29);
  int available=button.x-x-2;
  if (label==T_widget_pomodoro && text_width_pixels(tr(label),11)>available-2)
    label=T_widget_focus_work;
  widget_label((struct ControlRect){x,box.y+3,available,24},tr(label),INK,narrow ? 11 : 14,false,false);
  if (select) {
    control_face(button.x,button.y,button.w,button.h,focus_timer.cycle);
    const char *caption=tr(focus_timer.cycle ? T_widget_focus_cycle : T_widget_focus_single);
    if (focus_timer.cycle && text_width_pixels(caption,11)>button.w-7) caption=tr(T_widget_focus_four);
    widget_label(button,caption,focus_timer.cycle ? ON_ACCENT : INK,12,true,true);
    widget_control_hint(button,focus_timer.cycle ? T_widget_focus_single_hint : T_widget_focus_cycle_hint);
  } else if (focus_timer.cycle) {
    char round[16];
    snprintf(round,sizeof round,"%u/%u",focus_timer.round,FOCUS_ROUNDS);
    if (focus_timer.resting && box.h<95) {
      control_face(button.x,button.y,button.w,button.h,false);
      widget_control_hint(button,T_widget_focus_skip);
      linux_icon(IC_FORWARD,button.x+button.w-10,button.y+6,9,DIM,0);
      button.w-=9;
    }
    widget_label(button,round,ACCENT,12,true,true);
  }
}
static void draw_widget(enum ThemeWidget id,struct ControlRect box,const struct Scene *s,
                        struct DesktopIndicators status) {
  const struct WidgetSpec *spec=&widget_specs[id];
  struct ControlRect close=widget_remove_box(box);
  linux_icon(IC_CLOSE,close.x+5,close.y+5,12,DIM,0);
  widget_control_hint(close,T_hint_remove_item);
  if (box.w>=100) {
    for (int row=0;row<3;++row)
      for (int col=0;col<2;++col) rect(close.x-10+col*4,close.y+6+row*4,2,2,DIM);
  }
  if (id==THEME_WIDGET_POMODORO) focus_header(box);
  else if (id!=THEME_WIDGET_CLOCK && id!=THEME_WIDGET_MUTE) {
    enum Icon icon=id==THEME_WIDGET_NETWORK && !status.wireless ? IC_CABLE : spec->icon;
    linux_icon(icon,box.x+8,box.y+7,16,ACCENT,id==THEME_WIDGET_NETWORK ? status.network : 0);
    int text_w=close.x-box.x-39;
    if ((id==THEME_WIDGET_VOLUME || id==THEME_WIDGET_BRIGHTNESS) && box.w>=150)
      text_w=box.w-125;
    row_label_pixels(box.x+29,box.y+3,text_w,24,tr(spec->title),INK,box.w<146 ? 11 : 14,false);
  }
  char value[224];
  switch (id) {
  case THEME_WIDGET_CLOCK: {
    const char *clock,*date;
    linux_desktop_clock_text(&clock,&date);
    widget_draw_clock(box,clock,date,widget_data.next_event);
    break;
  }
  case THEME_WIDGET_MUTE:
    linux_icon(IC_VOLUME,box.x+13,box.y+18,20,status.volume==0 ? DIM : ACCENT,status.volume);
    if (status.volume==0) ds_aa_line(box.x+11,box.y+36,box.x+35,box.y+16,1.5f,INK,255);
    else if (status.volume>0) {
      snprintf(value,sizeof value,"%d%%",status.volume);
      row_label_pixels(box.x+4,box.y+37,box.w-8,14,value,DIM,10,true);
    }
    widget_control_hint((struct ControlRect){box.x+5,box.y+17,box.w-15,31},status.volume==0 ? T_volume_unmute : T_volume_mute);
    break;
  case THEME_WIDGET_VOLUME: case THEME_WIDGET_BRIGHTNESS: {
    int level=id==THEME_WIDGET_VOLUME ? status.volume : linux_brightness();
    if ((int)id==widget_press.source && widget_press.slider) level=widget_press.slider_value;
    widget_draw_slider(box,level);
    if (level>=0 && box.w>=150) {
      snprintf(value,sizeof value,"%d%%",level);
      widget_label((struct ControlRect){box.x+box.w-94,box.y+3,48,24},value,DIM,14,true,false);
    }
    break;
  }
  case THEME_WIDGET_FOCUS:
    widget_message(box,7,tr(notification_quiet() ? T_settings_switch_on : T_settings_switch_off),notification_quiet() ? ACCENT : DIM);
    break;
  case THEME_WIDGET_NETWORK:
    widget_draw_network(box,status);
    break;
  case THEME_WIDGET_RESOURCES:
    widget_draw_resources(box);
    break;
  case THEME_WIDGET_DEVICE: {
    struct ControlRect body=widget_body(box,7);
    int local=status.charge>=0;
    int count=widget_limit(local+(int)device_count,0,body.h/18);
    if (!count) widget_message(box,7,tr(T_monitor_no_reading),DIM);
    for (int i=0;i<count;++i) {
      struct ControlRect row=widget_row(body,i,count);
      const char *name=i<local ? tr(T_widget_source_local) : device_readings[i-local].name;
      int percent=i<local ? status.charge : device_readings[i-local].percent;
      snprintf(value,sizeof value,"%d%%",percent);
      row.w-=51;
      widget_label(row,name,INK,linux_font_pixels(15),false,false);
      row.x+=row.w+2; row.w=49;
      widget_label(row,value,INK,linux_font_pixels(16),true,true);
    }
    break;
  }
  case THEME_WIDGET_AGENT: {
    const char *reply=desktop_widget_latest_reply();
    if (box.h>=101 && *reply) widget_message(box,39,reply,DIM);
    bool editing=!widget_preview && prompt_editing && window_focus()==WIN_NONE;
    if (!widget_preview && selection==s->count && !editing) control_focus_outline(s->prompt);
    control_field(s->prompt.x,s->prompt.y,s->prompt.w,s->prompt.h,editing);
    if (widget_preview)
      row_label(s->prompt.x+6,s->prompt.y,s->prompt.w-12,s->prompt.h,tr(T_quick_ask),DIM,1,false);
    else desktop_workbench_draw_input(s->prompt.x+6,s->prompt.y+4,s->prompt.x+s->prompt.w-4,editing);
    bool ready=!widget_preview && *desktop_conversation_draft()!=0;
    control_draw_icon(s->send,IC_SEND,ready,ready);
    widget_control_hint(s->send,T_send);
    break;
  }
  case THEME_WIDGET_PLANS: {
    int done,total;
    const char *goal=plan_widget_progress(&done,&total);
    bool progress=total>0 && box.h>=98;
    struct ControlRect body=widget_body(box,progress ? 26 : 7);
    widget_label(widget_row(body,0,progress ? 2 : 1),*goal ? goal : tr(plan_active() ? T_plan_running : T_widget_no_plan),
                 INK,linux_font_pixels(15),true,false);
    if (progress) {
      snprintf(value,sizeof value,"%d / %d",done,total);
      widget_label(widget_row(body,1,2),value,DIM,linux_font_pixels(15),true,false);
      widget_meter(body.x,body.y+body.h+4,body.w,(int)((long long)done*100/total));
    }
    break;
  }
  case THEME_WIDGET_RECENT:
    widget_message(box,7,*widget_data.recent ? widget_data.recent : tr(T_workbench_recent),DIM);
    break;
  case THEME_WIDGET_CLIPBOARD:
    widget_data.clipboard_preview=0;
    if (!clipboard_history_enabled()) widget_message(box,7,tr(T_clipboard_history_disabled),DIM);
    else if (clipboard_history_pause_state().mode!=CLIP_RUNNING) widget_message(box,7,tr(T_clipboard_pause_label),ACCENT);
    else if (!clipboard_history_count()) widget_message(box,7,tr(T_clipboard_history_empty),DIM);
    else {
      widget_data.clipboard_preview=clipboard_history_revision();
      for (size_t i=0;i<clipboard_history_count() && i<6;++i)
        widget_text(box,(int)i,clipboard_history_text(i),INK);
    }
    break;
  case THEME_WIDGET_WEATHER:
    widget_draw_weather(box);
    break;
  case THEME_WIDGET_MEDIA: {
    struct MediaWidget media=media_widget_state();
    if (box.h>=100) {
      struct ControlRect body=widget_body(box,31);
      widget_label(widget_row(body,0,media.duration ? 2 : 1),*media.name ? media.name : tr(T_media_open_file),INK,linux_font_pixels(16),true,false);
      if (media.duration) {
        snprintf(value,sizeof value,"%u:%02u / %u:%02u",media.position/60000,media.position/1000%60,
                 media.duration/60000,media.duration/1000%60);
        widget_label(widget_row(body,1,2),value,DIM,linux_font_pixels(14),true,false);
      }
    } else row_label_pixels(box.x+69,box.y+30,box.w-78,20,*media.name ? media.name : tr(T_widget_no_media),DIM,11,false);
    if (media.retry) widget_icon_button(box,0,IC_RELOAD,T_notification_retry);
    else widget_icon_button(box,0,media.paused ? IC_PLAY : IC_PAUSE,media.paused ? T_media_play : T_plan_pause);
    if (media.next) widget_icon_button(box,1,IC_FORWARD,T_media_next);
    break;
  }
  case THEME_WIDGET_TEAM: case THEME_WIDGET_NOTES: case THEME_WIDGET_TODO:
    widget_draw_file(id,box);
    break;
  case THEME_WIDGET_POMODORO: {
    unsigned remaining=focus_remaining(hal.millis());
    snprintf(value,sizeof value,"%02u:%02u",remaining/60,remaining%60);
    if (box.h>=95) {
      struct ControlRect body=widget_body(box,31);
      int progress=(int)(remaining*100000u/focus_duration(&focus_timer));
      if (body.w>=145) {
        int radius=widget_limit(body.h/2-5,14,23);
        widget_arc(body.x+body.w-radius-4,body.y+body.h/2,radius,progress,360);
        body.w-=radius*2+12;
      } else {
        body.h-=10;
        widget_meter(body.x,body.y+body.h+3,body.w,progress);
      }
      if (remaining) widget_label(body,value,INK,widget_limit(body.h-5,12,48),true,true);
      else widget_label(body,tr(T_widget_focus_done),ACCENT,16,true,true);
    }
    widget_icon_button(box,0,focus_timer.deadline ? IC_PAUSE : IC_PLAY,
                       focus_timer.deadline ? T_stopwatch_pause : T_stopwatch_start);
    widget_icon_button(box,1,IC_RELOAD,T_stopwatch_reset);
    struct ControlRect duration=focus_duration_box(box);
    if (duration.w>0) {
      char caption[80];
      bool select=focus_selectable(&focus_timer);
      bool skip=!select && focus_timer.resting && box.h>=95;
      if (skip) snprintf(caption,sizeof caption,"%s",tr(T_widget_focus_skip));
      else if (duration.w<60) snprintf(caption,sizeof caption,"%u",focus_timer.focus_ms/FOCUS_MINUTE);
      else snprintf(caption,sizeof caption,"%u %s",focus_timer.focus_ms/FOCUS_MINUTE,tr(T_widget_focus_minutes));
      if (select || skip) {
        control_face(duration.x,duration.y,duration.w,duration.h,false);
        widget_control_hint(duration,skip ? T_widget_focus_skip : T_widget_focus_change);
        if (skip && duration.w<60) {
          linux_icon(IC_FORWARD,duration.x+(duration.w-13)/2,duration.y+5,13,INK,0);
          break;
        }
        if (duration.w>=76 && (!skip || text_width_pixels(caption,11)+21<=duration.w)) {
          linux_icon(IC_FORWARD,duration.x+duration.w-15,duration.y+6,11,DIM,0);
          duration.w-=14;
        }
        widget_label(duration,box.h<95 ? value : caption,INK,12,true,true);
      } else widget_label(duration,box.h<95 ? value : caption,DIM,12,true,true);
    }
    break;
  }
  case THEME_WIDGET_CAPTURE:
    widget_icon_button(box,0,IC_IMAGE,T_screenshot_full);
    widget_icon_button(box,1,screenshot_recording_active() ? IC_STOP : IC_FILM,
                       screenshot_recording_active() ? T_screen_record_stop : T_screen_record_full);
    widget_icon_button(box,2,IC_SETTINGS,T_screenshot_title);
    break;
  case THEME_WIDGET_EXCHANGE:
    widget_draw_rate(box);
    break;
  case THEME_WIDGET_WORLD: {
    const char *cities[4],*times[4];
    struct ControlRect body=widget_body(box,10);
    int count=0,limit=box.h>=100 ? 4 : 2;
    while (count<limit && (cities[count]=clock_world_widget_row(count,&times[count]))) ++count;
    if (!count) widget_message(box,7,tr(T_world_clock_empty),DIM);
    int rows=count>2 && body.w/count<54 ? 2 : 1;
    int columns=(count+rows-1)/rows;
    for (int i=0;i<count;++i) {
      struct ControlRect cell=widget_row(body,i/columns,rows);
      cell.w=body.w/columns;
      cell.x+=(i%columns)*cell.w;
      if (box.h>=100) {
        control_card(cell.x,cell.y,cell.w-3,cell.h-3);
        cell.x+=2; cell.w-=7; cell.y+=2; cell.h-=7;
        int h=cell.h/2;
        widget_label((struct ControlRect){cell.x,cell.y,cell.w,h},cities[i],DIM,widget_limit(h-4,10,linux_font_pixels(14)),true,false);
        cell.y+=h; cell.h-=h;
      }
      widget_label(cell,times[i],INK,widget_limit(cell.h-3,11,32),true,true);
    }
    break;
  }
  case THEME_WIDGET_CALENDAR:
    widget_draw_calendar(box);
    break;
  default:
    break;
  }
}

static void draw_widget_card(enum ThemeWidget widget,struct ControlRect box,const struct Scene *scene,
                             struct DesktopIndicators status) {
  int radius=theme_drawing_spec(theme_drawing()).window_radius;
  theme_panel_surface(box.x,box.y,box.w,box.h,radius,DOCK_BORDER,MENU_SURFACE);
  if (widget==THEME_WIDGET_NOTES && !theme_is_dark(theme_drawing()))
    rounded(box.x+1,box.y+1,box.w-2,box.h-2,radius,0xfff4d6);
  control_panel_rim(box.x,box.y,box.w,radius);
  draw_widget(widget,box,scene,status);
  int right=box.x+box.w-5,bottom=box.y+box.h-5;
  draw_resize_grip(right,bottom,DIM);
}

static int widget_slider_value(struct ControlRect box,int x) {
  struct ControlRect track=widget_slider_track(box);
  int position=x-track.x;
  if (position<0) position=0;
  if (position>track.w) position=track.w;
  return (position*100+track.w/2)/track.w;
}
static bool widget_slider_active(enum ThemeWidget id,struct ControlRect box,int x,int y) {
  bool adjustable=id==THEME_WIDGET_VOLUME ? linux_volume_status()>=0 :
                  id==THEME_WIDGET_BRIGHTNESS && linux_brightness()>=0;
  return adjustable && control_contains(widget_slider_track(box),x,y);
}
static void widget_slider_set(enum ThemeWidget id,int percent) {
  if (id==THEME_WIDGET_VOLUME) {
    if (linux_volume_set(percent)) linux_volume_feedback();
  } else linux_set_brightness(percent>0 ? percent : 1,true);
}
static int widget_button_at(struct ControlRect box,int x,int y,int count) {
  for (int i=0;i<count;++i) if (control_contains(widget_button(box,i),x,y)) return i;
  return -1;
}
static void widget_action(enum ThemeWidget id,struct ControlRect box,int x,int y) {
  int action=widget_button_at(box,x,y,3);
  switch (id) {
  case THEME_WIDGET_AGENT: desktop_set_mode(HOME_AGENT); break;
  case THEME_WIDGET_PLANS: linux_open_panel(WIN_PLANS); break;
  case THEME_WIDGET_RECENT: linux_open_recent_files(); break;
  case THEME_WIDGET_CLIPBOARD: {
    int i=(y-box.y-30)/22;
    if (y>=box.y+30 && i<6 && 30+i*22+21<=box.h-3 && clipboard_history_enabled() && (size_t)i<clipboard_history_count() &&
        widget_press.clipboard_revision && widget_press.clipboard_revision==clipboard_history_revision() &&
        clipboard_history_pause_state().mode==CLIP_RUNNING && control_contains(widget_line(box,i),x,y)) clipboard_history_restore((size_t)i);
    else linux_open_panel(WIN_CLIPBOARD_HISTORY);
    break;
  }
  case THEME_WIDGET_CLOCK: linux_open_panel(WIN_TIME); break;
  case THEME_WIDGET_NETWORK: linux_open_panel(WIN_WIFI); break;
  case THEME_WIDGET_DEVICE: linux_open_panel(WIN_POWER); break;
  case THEME_WIDGET_RESOURCES: linux_open_panel(WIN_MONITOR); break;
  case THEME_WIDGET_MUTE: if (linux_volume_mute()) linux_volume_feedback(); break;
  case THEME_WIDGET_VOLUME: linux_open_panel(WIN_VOLUME); break;
  case THEME_WIDGET_BRIGHTNESS: linux_open_panel(WIN_DISPLAY); break;
  case THEME_WIDGET_FOCUS: notification_toggle_quiet(); break;
  case THEME_WIDGET_MEDIA:
    if (action==0 || action==1) media_widget_action(action==1);
    else linux_open_panel(WIN_MEDIA);
    break;
  case THEME_WIDGET_CAPTURE:
    if (action==0) screenshot_request("f\n",-1);
    else if (action==1) {
      if (screenshot_recording_active()) screenshot_stop_recording();
      else screenshot_request("vf\n",-1);
    } else linux_open_panel(WIN_SCREENSHOT);
    break;
  case THEME_WIDGET_WEATHER: shell_launch_app("utilities.weather"); break;
  case THEME_WIDGET_WORLD: clock_timer_select_world(); linux_open_panel(WIN_TIME); break;
  case THEME_WIDGET_EXCHANGE:
    if (action==1 && exchange_amount>1) exchange_amount-=1;
    else if (action==2 && exchange_amount<1000000) exchange_amount+=1;
    else if (action==0) widget_data.flip_rate=!widget_data.flip_rate;
    else widget_job.fx_at=0;
    break;
  case THEME_WIDGET_NOTES: case THEME_WIDGET_TEAM:
    widget_edit_file(id);
    break;
  case THEME_WIDGET_TODO: {
    if (box.h>=105 && control_contains(widget_tasks_link(box),x,y)) {
      shell_launch_app("office.tasks");
      break;
    }
    char rows[24][160];
    size_t count=widget_read_rows(id,rows,DS_LEN(rows));
    int start=box.h>=111 ? 1 : 0;
    int index=(y-box.y-30)/22-start;
    if (action<0 && index>=0 && (size_t)index<count &&
        30+(index+start)*22+21<=box.h-(box.h>=105 ? 30 : 4) &&
        control_contains(widget_line(box,index+start),x,y))
      widget_todo_toggle((size_t)index);
    else widget_edit_file(id);
    break;
  }
  case THEME_WIDGET_POMODORO: {
    uint64_t now=hal.millis();
    bool select=focus_selectable(&focus_timer);
    if (control_contains(focus_mode_box(box),x,y)) {
      if (select) focus_action(focus_timer.cycle ? "single" : "cycle",now);
      else if (box.h<95 && focus_timer.resting) focus_action("skip-break",now);
    } else if (control_contains(focus_duration_box(box),x,y)) {
      if (select) focus_next_duration(now);
      else if (box.h>=95 && focus_timer.resting) focus_action("skip-break",now);
    } else focus_action(action==1 ? "reset" : focus_timer.deadline ? "pause" :
                        focus_timer.paused ? "resume" : "start",now);
    break;
  }
  case THEME_WIDGET_CALENDAR: {
    struct ControlRect grid=calendar_grid(box);
    if (box.h>=162 && x<grid.x+grid.w && y>=grid.y+29) {
      if (y<grid.y+51) {
        if (x<grid.x+29 || x>=grid.x+grid.w-29)
          widget_calendar_select(x<grid.x+29 ? -1 : 1,0);
        else { widget_data.year=0; widget_job.fast_at=0; }
        break;
      }
      for (int day=1;day<=31;++day)
        if (control_contains(widget_calendar_day(grid,day),x,y)) {
          widget_calendar_select(0,day);
          return;
        }
    }
    shell_launch_app("office.calendar");
    break;
  }
  default: break;
  }
}
