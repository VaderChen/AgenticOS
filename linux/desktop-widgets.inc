/* 卡片讀取現有服務的快照，更新完成後由桌面事件迴圈重畫。 */
enum { WIDGET_AGENDA_ROWS=5, WIDGET_FOCUS_LENGTH=25*60, WIDGET_SAMPLES=16 };
static struct {
  char date[11], active_date[11], recent[224], next_event[196], city[160], rate_date[11], events[WIDGET_AGENDA_ROWS][196];
  unsigned count;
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
static struct {
  uint64_t deadline;
  unsigned remaining;
} focus_timer={.remaining=WIDGET_FOCUS_LENGTH};
static struct {
  uint64_t at, cpu, idle, rx, tx;
  int cpu_level, memory;
  double down, up, samples[WIDGET_SAMPLES];
  unsigned used;
  bool ready, rates;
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
      widget_data.next_event[0]=0;
      has_day=true;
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
  bool daily=widget_visible(THEME_WIDGET_CALENDAR) || widget_visible(THEME_WIDGET_CLOCK) ||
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
                rate_job ? NULL : date,weather ? (char *)languages[desktop_locale()%4] : "",NULL};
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
static void widget_sample_metrics(uint64_t now) {
  bool devices=widget_visible(THEME_WIDGET_DEVICE);
  if ((!devices && !widget_visible(THEME_WIDGET_RESOURCES) && !widget_visible(THEME_WIDGET_NETWORK)) ||
      (widget_metrics.at && now-widget_metrics.at<2000)) return;
  if (devices) widget_sample_batteries();
  unsigned long long value[8]={0};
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
      widget_metrics.cpu=total;
      widget_metrics.idle=idle;
    }
    fclose(file);
  }
  unsigned long long memory=0,available=0;
  char line[256];
  file=fopen("/proc/meminfo","r");
  if (file) {
    while (fgets(line,sizeof line,file)) {
      if (sscanf(line,"MemTotal: %llu",&memory)==1) continue;
      if (sscanf(line,"MemAvailable: %llu",&available)==1) break;
    }
    fclose(file);
  }
  widget_metrics.memory=memory && available<=memory ? (int)((memory-available)*100/memory) : -1;
  file=fopen("/proc/net/dev","r");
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
    if (interface && widget_metrics.at && rx>=widget_metrics.rx && tx>=widget_metrics.tx) {
      double scale=0.008/(now-widget_metrics.at);
      widget_metrics.down=(rx-widget_metrics.rx)*scale;
      widget_metrics.up=(tx-widget_metrics.tx)*scale;
      if (widget_metrics.used==WIDGET_SAMPLES) {
        memmove(widget_metrics.samples,widget_metrics.samples+1,(WIDGET_SAMPLES-1)*sizeof(double));
        --widget_metrics.used;
      }
      widget_metrics.samples[widget_metrics.used++]=widget_metrics.down+widget_metrics.up;
      widget_metrics.rates=true;
    }
    widget_metrics.rx=rx;
    widget_metrics.tx=tx;
  }
  widget_metrics.at=now;
  desktop_invalidate();
}
static unsigned focus_remaining(uint64_t now) {
  if (!focus_timer.deadline) return focus_timer.remaining;
  return now>=focus_timer.deadline ? 0 : (unsigned)((focus_timer.deadline-now+999)/1000);
}
void desktop_design_tick(uint64_t now) {
  widget_data_poll(now);
  widget_sample_metrics(now);
  if (focus_timer.deadline && !focus_remaining(now)) {
    focus_timer.deadline=0;
    focus_timer.remaining=0;
    notification_timer_banner(tr(T_widget_pomodoro));
  }
  static unsigned last=WIDGET_FOCUS_LENGTH;
  unsigned value=focus_remaining(now);
  if (value!=last) {
    last=value;
    if (widget_visible(THEME_WIDGET_POMODORO)) desktop_invalidate();
  }
}

static struct ControlRect widget_line(struct ControlRect box,int row) {
  return (struct ControlRect){box.x+9,box.y+30+row*22,box.w-18,21};
}
static void widget_text(struct ControlRect box,int row,const char *text,unsigned ink) {
  struct ControlRect r=widget_line(box,row);
  if (r.y+r.h<=box.y+box.h-3) row_label(r.x,r.y,r.w,r.h,text,ink,1,false);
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
  return (struct ControlRect){box.x+14,box.y+32,box.w-28,18};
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
    widget_text(box,0,"—",DIM);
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
  row_label(grid.x+29,grid.y+30,grid.w-58,21,month,INK,1,true);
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
static double exchange_amount=1;
static void widget_draw_rate(struct ControlRect box) {
  char value[80];
  const char *from=widget_data.flip_rate ? "TWD" : "USD", *to=widget_data.flip_rate ? "USD" : "TWD";
  if (!widget_data.rate) {
    widget_text(box,0,tr(T_monitor_no_reading),DIM);
    return;
  }
  double rate=widget_data.flip_rate ? 1/widget_data.rate : widget_data.rate;
  snprintf(value,sizeof value,"%.0f %s = %.6g %s",exchange_amount,from,exchange_amount*rate,to);
  row_label_pixels(box.x+9,box.y+31,box.w-18,23,value,INK,18,false);
  if (box.h>=105) {
    snprintf(value,sizeof value,"%s · Frankfurter",widget_data.rate_date);
    widget_text(box,1,value,DIM);
    widget_icon_button(box,0,IC_RELOAD,T_widget_rate_swap);
    widget_icon_button(box,1,IC_MINIMIZE,T_widget_exchange_amount);
    widget_icon_button(box,2,IC_ADD,T_widget_exchange_amount);
  }
}
static void widget_draw_network(struct ControlRect box,struct DesktopIndicators status) {
  char value[90];
  if (widget_metrics.rates && status.connected) {
    snprintf(value,sizeof value,"↓ %.1f / ↑ %.1f Mbps",widget_metrics.down,widget_metrics.up);
    widget_text(box,0,value,INK);
    if (widget_metrics.used>1 && box.h>90) {
      double max=0.01;
      unsigned count=widget_metrics.used;
      for (unsigned i=0;i<count;++i) if (widget_metrics.samples[i]>max) max=widget_metrics.samples[i];
      static struct LineCache segments[WIDGET_SAMPLES-1];
      bool hosted=linux_host_fullscreen_supported();
      for (unsigned i=1;i<count;++i) {
        float x=box.x+10+(box.w-22)*(i-1)/(count-1);
        float next=box.x+10+(box.w-22)*i/(count-1);
        float y=box.y+box.h-23;
        float y0=y-(float)(widget_metrics.samples[i-1]*30/max);
        float y1=y-(float)(widget_metrics.samples[i]*30/max);
        if (hosted) cached_line(&segments[i-1],x,y0,next,y1,1.7f,ACCENT,255);
        else ds_aa_line(x,y0,next,y1,1.7f,ACCENT,255);
      }
    }
  } else widget_text(box,0,tr(status.connected ? T_monitor_loading : T_disconnected),DIM);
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
    widget_text(box,0,progress,DIM);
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
    row_label(r.x,r.y,r.w,r.h,rows[i]+(marked ? 4 : 0),checked ? DIM : INK,1,false);
  }
  if (!count) widget_text(box,0,tr(id==THEME_WIDGET_TEAM ? T_widget_team_empty : T_widget_show_notes),DIM);
  if (box.h>=105 && (id!=THEME_WIDGET_TEAM || count))
    widget_icon_button(box,0,IC_FILE_PLUS,id==THEME_WIDGET_TODO ? T_widget_edit_todo :
                       id==THEME_WIDGET_TEAM ? T_widget_team_edit : T_widget_edit_notes);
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
  if (id!=THEME_WIDGET_CLOCK && id!=THEME_WIDGET_MUTE) {
    enum Icon icon=id==THEME_WIDGET_NETWORK && !status.wireless ? IC_CABLE : spec->icon;
    linux_icon(icon,box.x+8,box.y+7,16,ACCENT,id==THEME_WIDGET_NETWORK ? status.network : 0);
    int text_w=close.x-box.x-39;
    row_label_pixels(box.x+29,box.y+3,text_w,24,tr(spec->title),INK,box.w<146 ? 11 : 14,false);
  }
  char value[224];
  switch (id) {
  case THEME_WIDGET_CLOCK: {
    const char *clock,*date;
    linux_desktop_clock_text(&clock,&date);
    row_label_pixels(box.x+9,box.y+4,box.w-50,box.h>=100 ? 43 : 25,clock,INK,
                     box.h>=100 && box.w>=168 ? 31 : 17,false);
    if (box.h>=100) {
      row_label(box.x+9,box.y+47,box.w-18,21,date,DIM,1,false);
      if (*widget_data.next_event) widget_text(box,2,widget_data.next_event,ACCENT);
    } else widget_text(box,0,date,DIM);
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
      row_label(box.x+box.w-94,box.y+3,48,24,value,DIM,1,true);
    }
    break;
  }
  case THEME_WIDGET_FOCUS:
    widget_text(box,0,tr(notification_quiet() ? T_settings_switch_on : T_settings_switch_off),notification_quiet() ? ACCENT : DIM);
    break;
  case THEME_WIDGET_NETWORK:
    widget_draw_network(box,status);
    break;
  case THEME_WIDGET_RESOURCES: {
    int readings[]={widget_metrics.ready ? widget_metrics.cpu_level : -1,
                    widget_metrics.at ? widget_metrics.memory : -1,-1};
    static const char *const names[]={"CPU","RAM","NPU"};
    int start=box.h>=173 ? 2 : 0;
    if (start) widget_arc(box.x+box.w/2,box.y+67,23,readings[0],180);
    for (int i=0;i<3;++i) {
      struct ControlRect r=widget_line(box,i+start);
      if (readings[i]>=0) snprintf(value,sizeof value,"%s   %d%%",names[i],readings[i]);
      else snprintf(value,sizeof value,"%s   —",names[i]);
      widget_text(box,i+start,value,INK);
      if (readings[i]>=0 && box.w>=180 && r.y+r.h<=box.y+box.h-3)
        widget_meter(r.x+r.w/2,r.y+8,r.w/2,readings[i]);
    }
    break;
  }
  case THEME_WIDGET_DEVICE: {
    int row=0;
    if (status.charge>=0) {
      snprintf(value,sizeof value,"%s  %d%%",tr(T_widget_source_local),status.charge);
      widget_text(box,row++,value,INK);
    }
    for (unsigned i=0;i<device_count;++i) {
      snprintf(value,sizeof value,"%s  %d%%",device_readings[i].name,device_readings[i].percent);
      widget_text(box,row++,value,INK);
    }
    if (!row) widget_text(box,0,tr(T_monitor_no_reading),DIM);
    break;
  }
  case THEME_WIDGET_AGENT: {
    const char *reply=desktop_widget_latest_reply();
    if (box.h>=101 && *reply) widget_text(box,0,reply,DIM);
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
    widget_text(box,0,*goal ? goal : tr(plan_active() ? T_plan_running : T_widget_no_plan),INK);
    if (total>0 && box.h>=98) {
      snprintf(value,sizeof value,"%d / %d",done,total);
      widget_text(box,1,value,DIM);
      widget_meter(box.x+9,box.y+79,box.w-22,(int)((long long)done*100/total));
    }
    break;
  }
  case THEME_WIDGET_RECENT:
    widget_text(box,0,*widget_data.recent ? widget_data.recent : tr(T_workbench_recent),DIM);
    break;
  case THEME_WIDGET_CLIPBOARD:
    if (!clipboard_history_enabled()) widget_text(box,0,tr(T_clipboard_history_disabled),DIM);
    else if (!clipboard_history_count()) widget_text(box,0,tr(T_clipboard_history_empty),DIM);
    else for (size_t i=0;i<clipboard_history_count() && i<6;++i)
      widget_text(box,(int)i,clipboard_history_text(i),INK);
    break;
  case THEME_WIDGET_WEATHER:
    if (widget_data.have_weather) {
      snprintf(value,sizeof value,"%d°C  %s",widget_data.temperature,tr(widget_weather_caption(widget_data.weather_code)));
      widget_text(box,0,value,INK);
      if ((long long)time(NULL)-widget_data.weather_at>1200) {
        snprintf(value,sizeof value,"%s · %s",widget_data.city,tr(T_widget_stale));
        widget_text(box,1,value,DIM);
      } else widget_text(box,1,widget_data.city,DIM);
      if (widget_data.aqi>=0) {
        snprintf(value,sizeof value,"AQI %d",widget_data.aqi);
        widget_text(box,2,value,DIM);
      }
    } else if (widget_preview) {
      snprintf(value,sizeof value,"22°C  %s",tr(T_widget_weather_cloudy));
      widget_text(box,0,value,INK);
      widget_text(box,1,tr(T_widget_gallery_sample_place),DIM);
      widget_text(box,2,"AQI 32",DIM);
    } else widget_text(box,0,tr(T_monitor_no_reading),DIM);
    break;
  case THEME_WIDGET_MEDIA: {
    struct MediaWidget media=media_widget_state();
    if (box.h>=100) {
      widget_text(box,0,*media.name ? media.name : tr(T_media_open_file),INK);
      if (media.duration) {
        snprintf(value,sizeof value,"%u:%02u / %u:%02u",media.position/60000,media.position/1000%60,
                 media.duration/60000,media.duration/1000%60);
        widget_text(box,1,value,DIM);
      }
    } else row_label_pixels(box.x+69,box.y+30,box.w-78,20,*media.name ? media.name : tr(T_widget_no_media),DIM,11,false);
    widget_icon_button(box,0,media.paused ? IC_PLAY : IC_PAUSE,media.paused ? T_media_play : T_plan_pause);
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
      row_label_pixels(box.x+9,box.y+27,box.w-18,34,value,INK,26,false);
      if (box.w>=167) widget_arc(box.x+box.w-32,box.y+52,16,(int)remaining*100/WIDGET_FOCUS_LENGTH,360);
      else widget_meter(box.x+9,box.y+65,box.w-22,(int)remaining*100/WIDGET_FOCUS_LENGTH);
    } else row_label(box.x+67,box.y+30,box.w-78,20,value,INK,1,false);
    widget_icon_button(box,0,focus_timer.deadline ? IC_PAUSE : IC_PLAY,
                       focus_timer.deadline ? T_stopwatch_pause : T_stopwatch_start);
    widget_icon_button(box,1,IC_RELOAD,T_stopwatch_reset);
    if (box.w>=180 && box.h>=95) row_label_pixels(box.x+75,box.y+box.h-27,box.w-87,23,
                           tr(remaining ? T_widget_focus_minutes : T_widget_focus_done),DIM,11,false);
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
    unsigned shown=box.w>=240 ? 4 : 2;
    unsigned columns=box.h>=100 ? shown : 2;
    int cell=(box.w-14)/(int)columns;
    for (unsigned i=0;i<columns;++i) {
      const char *time,*city=clock_world_widget_row(i,&time);
      if (!city) {
        if (!i) widget_text(box,0,tr(T_world_clock_empty),DIM);
        break;
      }
      int x=box.x+7+(int)i*cell;
      if (box.h>=100) {
        control_card(x,box.y+33,cell-3,box.h-46);
        row_label_pixels(x+2,box.y+37,cell-7,19,city,DIM,10,true);
        row_label_pixels(x+2,box.y+56,cell-7,26,time,INK,17,true);
      } else row_label(x+2,box.y+30,cell-4,22,time,INK,1,true);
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
    if (y>=box.y+30 && i<6 && clipboard_history_enabled() && (size_t)i<clipboard_history_count() &&
        control_contains(widget_line(box,i),x,y)) clipboard_history_restore((size_t)i);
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
    char rows[24][160];
    size_t count=widget_read_rows(id,rows,DS_LEN(rows));
    int start=box.h>=111 ? 1 : 0;
    int index=(y-box.y-30)/22-start;
    if (action<0 && index>=0 && (size_t)index<count &&
        control_contains(widget_line(box,index+start),x,y))
      widget_todo_toggle((size_t)index);
    else widget_edit_file(id);
    break;
  }
  case THEME_WIDGET_POMODORO:
    if (action==1) { focus_timer.deadline=0; focus_timer.remaining=WIDGET_FOCUS_LENGTH; }
    else if (focus_timer.deadline) {
      focus_timer.remaining=focus_remaining(hal.millis());
      focus_timer.deadline=0;
    } else {
      if (!focus_timer.remaining) focus_timer.remaining=WIDGET_FOCUS_LENGTH;
      focus_timer.deadline=hal.millis()+(uint64_t)focus_timer.remaining*1000;
    }
    break;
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
