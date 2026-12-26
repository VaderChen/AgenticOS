/* 活動監視器的網路卡片與每介面流量記錄。 */
enum { NET_HISTORY_INTERFACES=64, NET_HISTORY_SAMPLES=40 };
struct NetMonitorHistory {
  char id[sizeof ((struct Row *)0)->unit], label[sizeof ((struct Row *)0)->label];
  char mac[sizeof ((struct Row *)0)->value];
  double rates[2][NET_HISTORY_SAMPLES];
  struct WifiRadio radio;
  size_t next,count;
  uint64_t sample;
};
static struct NetMonitorHistory net_history[NET_HISTORY_INTERFACES];
static uint64_t net_generation;

struct NetMonitorReading {
  const struct Row *meta,*counters,*packets,*ipv4,*ipv6,*mac,*link,*dns;
  const struct Row *rate[2],*total[2],*errors[2];
};
static const char *net_text(const struct Row *row) { return row && *row->value ? row->value : "—"; }
static struct NetMonitorReading net_reading(const struct Row *data,int begin,int end) {
  struct NetMonitorReading view={0};
  for (int i=begin;i<end && strcmp(data[i].key,"item");++i) {
    const struct Row *r=&data[i];
    if (!strcmp(r->key,"link_info")) view.meta=r;
    else if (!strcmp(r->key,"net_sample")) view.counters=r;
    else if (!strcmp(r->key,"net_packets")) view.packets=r;
    else if (!strcmp(r->key,"link")) view.link=r;
    else if (!strcmp(r->key,"mac")) view.mac=r;
    else if (!strcmp(r->key,"net_dns")) view.dns=r;
    else if (!strcmp(r->key,"ipv4") && !view.ipv4) view.ipv4=r;
    else if (!strcmp(r->key,"ipv6") && !view.ipv6) view.ipv6=r;
    else if (!strcmp(r->key,"rxrate")) view.rate[0]=r;
    else if (!strcmp(r->key,"txrate")) view.rate[1]=r;
    else if (!strcmp(r->key,"rx")) view.total[0]=r;
    else if (!strcmp(r->key,"tx")) view.total[1]=r;
    else if (!strcmp(r->key,"rxerr")) view.errors[0]=r;
    else if (!strcmp(r->key,"txerr")) view.errors[1]=r;
  }
  return view;
}
static bool net_kind(const struct NetMonitorReading *view,const char *kind) {
  return view->meta && !strcmp(view->meta->value,kind);
}
static bool net_connected(const struct NetMonitorReading *view) {
  if (view->meta && *view->meta->limits[0]) return !strcmp(view->meta->limits[0],"1");
  return view->link && !strcmp(view->link->value,"up");
}
static unsigned net_state(const struct NetMonitorReading *view) {
  if (net_kind(view,"loopback") && (net_connected(view) ||
      (view->link && !strcmp(view->link->value,"unknown") && (!view->meta || !*view->meta->limits[0]))))
    return T_monitor_net_enabled;
  if (net_connected(view)) return T_connected;
  if (view->meta && *view->meta->limits[0]) return T_disconnected;
  if (view->link && (!strcmp(view->link->value,"down") || !strcmp(view->link->value,"lowerlayerdown")))
    return T_disconnected;
  return T_monitor_no_reading;
}
static struct NetMonitorHistory *net_history_for(const struct Row *row,const struct NetMonitorReading *view,bool create) {
  struct NetMonitorHistory *oldest=&net_history[0];
  const char *mac=view->mac ? view->mac->value : "";
  for (int i=0;i<NET_HISTORY_INTERFACES;++i) {
    struct NetMonitorHistory *item=&net_history[i];
    if (item->sample && !strcmp(item->id,row->unit) && !strcmp(item->label,row->label) && !strcmp(item->mac,mac))
      return item;
    if (item->sample<oldest->sample) oldest=item;
  }
  if (!create || oldest->sample==net_generation) return NULL;
  memset(oldest,0,sizeof *oldest);
  snprintf(oldest->id,sizeof oldest->id,"%s",row->unit);
  snprintf(oldest->label,sizeof oldest->label,"%s",row->label);
  snprintf(oldest->mac,sizeof oldest->mac,"%s",mac);
  return oldest;
}
static void monitor_network_reset(void) {
  net_generation=0;
  memset(net_history,0,sizeof net_history);
}
static void monitor_network_sample(void) {
  ++net_generation;
  struct timespec boot;
  bool has_time=!clock_gettime(CLOCK_BOOTTIME,&boot);
  for (int i=0;i<count;) {
    const struct Row *group=&rows[i++];
    if (strcmp(group->key,"item")) continue;
    int begin=i;
    while (i<count && strcmp(rows[i].key,"item")) ++i;
    struct NetMonitorReading view=net_reading(rows,begin,i);
    struct NetMonitorHistory *item=net_history_for(group,&view,true);
    if (!item) continue;
    if (item->sample+1!=net_generation) item->count=item->next=0;
    item->sample=net_generation;
    for (int channel=0;channel<2;++channel) {
      uint64_t value;
      item->rates[channel][item->next]=view.counters && row_u64(view.counters->limits[channel],&value) ? (double)value : -1;
    }
    item->next=(item->next+1)%NET_HISTORY_SAMPLES;
    if (item->count<NET_HISTORY_SAMPLES) ++item->count;
    item->radio=(struct WifiRadio){0};
    if (has_time && net_kind(&view,"wireless") && net_connected(&view))
      network_wifi_radio(group->label,(uint64_t)boot.tv_sec,&item->radio);
  }
}
static double net_rate_at(const struct NetMonitorHistory *item,int channel,size_t index) {
  return item->rates[channel][(item->next+NET_HISTORY_SAMPLES-item->count+index)%NET_HISTORY_SAMPLES];
}
static void net_graph(struct ControlRect plot,const struct NetMonitorHistory *item,bool fill) {
  if (!item || !item->count || plot.w<24 || plot.h<10) return;
  double maximum=1;
  for (int channel=0;channel<2;++channel) for (size_t i=0;i<item->count;++i) {
    double value=net_rate_at(item,channel,i);
    if (value>maximum) maximum=value;
  }
  const unsigned ink[]={ACCENT,SUCCESS_INK}, tint[]={TINT,SUCCESS_SURFACE};
  for (int pass=fill ? 0 : 1;pass<2;++pass) for (int channel=0;channel<2;++channel) {
    int prev=-1;
    for (int col=0;col<plot.w;++col) {
      double index=(double)col*(item->count-1)/(plot.w-1);
      size_t lower=(size_t)index;
      double value=net_rate_at(item,channel,lower);
      if (value<0) { prev=-1; continue; }
      if (lower+1<item->count && index>lower) {
        double next=net_rate_at(item,channel,lower+1);
        if (next<0) { prev=-1; continue; }
        value+=(index-lower)*(next-value);
      }
      int y=plot.y+plot.h-2-(int)((plot.h-5)*value/maximum);
      if (pass==0) rect(plot.x+col,y+2,1,plot.y+plot.h-y-2,tint[channel]);
      else {
        if (prev<0) prev=y;
        int top=y<prev ? y : prev, bottom=y>prev ? y : prev;
        rect(plot.x+col,top,1,bottom-top+2,ink[channel]);
      }
      prev=y;
    }
  }
}
static void net_medium(const struct Row *group,const struct NetMonitorReading *view,char *text,size_t size) {
  if (net_kind(view,"loopback")) snprintf(text,size,"%s",tr(T_monitor_net_loopback));
  else if (net_kind(view,"wireless")) {
    const char *ssid=linux_connected_wifi_name(group->label);
    snprintf(text,size,"Wi-Fi%s%s",*ssid ? " · " : "",ssid);
  } else snprintf(text,size,"%s",tr(net_kind(view,"ethernet") ? T_net_cable : T_net_interface));
}
static void net_speed(const struct NetMonitorReading *view,char *text,size_t size) {
  const char *speed=view->meta ? view->meta->limits[1] : "";
  const char *duplex=view->meta ? view->meta->limits[2] : "";
  const char *mode=!strcmp(duplex,"full") ? tr(T_monitor_net_full_duplex) :
                   !strcmp(duplex,"half") ? tr(T_monitor_net_half_duplex) : "";
  if (*speed) snprintf(text,size,"%s Mbps%s%s",speed,*mode ? " · " : "",mode);
  else snprintf(text,size,"%s",mode);
}
static int net_badge_width(unsigned id) { return text_width_pixels(tr(id),12)+27; }
static void net_badge(int x,int y,unsigned state) {
  bool connected=state==T_connected;
  unsigned color=connected ? SUCCESS_INK : DIM;
  int w=net_badge_width(state);
  rounded(x,y,w,24,12,connected ? SUCCESS_SURFACE : ROW_SURFACE);
  rounded(x+8,y+9,7,7,3,color);
  row_label_pixels(x+20,y,w-23,24,tr(state),color,12,false);
}
static struct ControlRect monitor_net_toolbar(int right,bool diagnostic) {
  int width=right-CONTENT_X<525 ? 36 : 132;
  return (struct ControlRect){right-width-(diagnostic ? width+8 : 0),6,width,32};
}
static void net_card(struct ControlRect r,const struct Row *group,struct NetMonitorReading view,bool selected) {
  const struct NetMonitorHistory *history=net_history_for(group,&view,false);
  bool wireless=net_kind(&view,"wireless"), loopback=net_kind(&view,"loopback");
  enum Icon icon=wireless ? IC_WIFI : loopback ? IC_LINK : IC_CABLE;
  control_card(r.x,r.y,r.w,r.h);
  linux_icon(icon,r.x+14,r.y+18,25,ACCENT,0);
  int start=r.x+50, end=r.x+r.w-14;
  char medium[128],sub[230],extra[72];
  net_medium(group,&view,medium,sizeof medium);
  struct ControlRect open={end-96,r.y+7,96,28};
  io_caption(start,r.y+7,open.x-start-6,26,group->label,INK,19);
  unsigned state=net_state(&view);
  int badge=net_badge_width(state), meta_width=text_width_pixels(medium,12)+10;
  if (meta_width>end-start-badge-8) meta_width=end-start-badge-8;
  io_caption(start,r.y+32,meta_width-3,24,medium,DIM,12);
  net_badge(start+meta_width,r.y+32,state);
  net_speed(&view,extra,sizeof extra);
  if (wireless && history && history->radio.signal<0)
    snprintf(extra,sizeof extra,"%s %d dBm",tr(T_net_signal),history->radio.signal);
  const char *address=view.ipv4 ? view.ipv4->value : view.ipv6 ? view.ipv6->value : "";
  const char *alternate=loopback && view.ipv4 && view.ipv6 ? view.ipv6->value :
                        !loopback && view.mac ? view.mac->value : "";
  const char *caption=loopback ? "IPv6" : "MAC";
  snprintf(sub,sizeof sub,"%s%s",view.ipv4 ? "IPv4 " : view.ipv6 ? "IPv6 " : "",address);
  if (*alternate) {
    if (*sub) append(sub,sizeof sub," · ");
    append(sub,sizeof sub,caption);
    append(sub,sizeof sub," ");
    append(sub,sizeof sub,alternate);
  }
  if (*extra) {
    if (*sub) append(sub,sizeof sub," · ");
    append(sub,sizeof sub,extra);
  }
  io_caption(start,r.y+56,end-start,21,sub,DIM,12);
  io_details_action(open,selected);
  int rate_x=r.w<410 ? r.x+13 : start;
  int rate_width=end-rate_x;
  if (history && rate_width>440) rate_width=360;
  io_rate_pair(rate_x,r.y+81,rate_width,net_text(view.rate[0]),net_text(view.rate[1]),true);
  int graph_x=rate_x+rate_width+4;
  net_graph((struct ControlRect){graph_x,r.y+78,end-graph_x,22},history,false);
}

static void net_detail_traffic(struct ControlRect card,const struct NetMonitorReading *view,
                               const struct NetMonitorHistory *history) {
  control_card(card.x,card.y,card.w,card.h);
  int x=card.x+13,y=card.y+8;
  row_label_pixels(x,y,card.w-26,24,tr(T_monitor_net_traffic),INK,16,false);
  bool wide=card.w>=535;
  int meters=wide ? 264 : card.w-26;
  const unsigned title[]={T_io_rxrate,T_io_txrate}, colors[]={ACCENT,SUCCESS_INK};
  for (int i=0;i<2;++i) {
    int left=x+i*meters/2;
    io_caption(left,y+30,meters/2-8,20,tr(title[i]),DIM,12);
    io_caption(left,y+48,meters/2-8,25,net_text(view->rate[i]),colors[i],19);
  }
  char totals[130];
  snprintf(totals,sizeof totals,"%s %s · %s %s",tr(T_io_rx),net_text(view->total[0]),tr(T_io_tx),net_text(view->total[1]));
  int graph_x=wide ? x+meters+7 : x;
  int graph_y=y+(wide ? 30 : 75);
  net_graph((struct ControlRect){graph_x,graph_y,card.x+card.w-13-graph_x,card.y+card.h-14-graph_y},history,true);
  if (wide && card.h>=105) {
    int width=text_width_pixels(totals,12)+16;
    if (width>meters-8) width=meters-8;
    rounded(x,card.y+card.h-32,width,21,6,ROW_SURFACE);
    io_caption(x+7,card.y+card.h-32,width-12,21,totals,DIM,12);
  }
}
struct NetDetailRows {
  struct ControlRect left,right;
  int index,first,last,height;
};
static void net_address_row(struct NetDetailRows *layout,unsigned title,const char *value) {
  int index=layout->index++;
  if (index<layout->first || index>=layout->last) return;
  int y=layout->left.y+layout->height*(index-layout->first);
  disk_metric(layout->left.x,y,layout->left.w,layout->height,title,value);
}
static void net_drop_rate(const struct NetMonitorReading *view,char *text,size_t size) {
  uint64_t received,transmitted,rx_drop,tx_drop;
  snprintf(text,size,"—");
  if (!view->packets || !view->counters ||
      !row_u64(view->packets->value,&received) || !row_u64(view->packets->unit,&transmitted) ||
      !row_u64(view->counters->limits[2],&rx_drop) || !row_u64(view->counters->limits[3],&tx_drop)) return;
  double dropped=(double)rx_drop+(double)tx_drop;
  double total=(double)received+(double)transmitted+dropped;
  if (total>0) snprintf(text,size,"%.2f%%",100*dropped/total);
}
static void net_packet_rate(const struct Row *packets,int channel,char *text,size_t size) {
  uint64_t value;
  if (packets && row_u64(packets->limits[channel],&value))
    snprintf(text,size,"%llu pps",(unsigned long long)value);
  else snprintf(text,size,"—");
}
static void net_detail_tables(int x,int right,int h,struct ListView list,const struct IoPageLayout *v,
                              struct NetMonitorReading view,const struct NetMonitorHistory *history) {
  int width=v->stacked ? right-x : (right-x-12)/2, split=v->stacked ? x : x+width+12;
  int top=list.area.y-32;
  control_card(x,top,width,h-12-top);
  if (!v->stacked) control_card(split,top,right-split,h-12-top);
  if (!v->stacked || io_top<v->count-NET_STATISTICS) {
    bool mixed=v->stacked && io_top+list.rows>v->count-NET_STATISTICS;
    io_caption(x+12,top+5,width-24,25,tr(mixed ? T_monitor_net_detail : T_monitor_net_addresses),INK,16);
  }
  if (!v->stacked || io_top>=v->count-NET_STATISTICS)
    io_caption(split+12,top+5,right-split-24,25,tr(T_monitor_net_statistics),INK,16);
  struct NetDetailRows layout={{x+12,list.area.y,width-24,list.area.h},
                                {split+12,list.area.y,right-split-24,list.area.h},0,io_top,io_top+list.rows,v->height};
  layout.first=io_table_first(v->stacked,io_top,v->address_rows,list.rows);
  layout.last=layout.first+list.rows;
  char speed[72], link[112];
  net_speed(&view,speed,sizeof speed);
  snprintf(link,sizeof link,"%s%s%s",tr(net_state(&view)),*speed ? " · " : "",speed);
  net_address_row(&layout,T_io_link,link);
  const char *const keys[]={"ipv4","ipv6"};
  const unsigned captions[]={T_monitor_net_ipv4,T_monitor_net_ipv6};
  for (int family=0;family<2;++family) {
    int before=layout.index;
    for (int i=v->begin;i<v->end;++i) {
      const struct Row *r=&v->records[i];
      if (strcmp(r->key,keys[family])) continue;
      char address[153];
      snprintf(address,sizeof address,"%s%s%s",r->value,*r->unit ? " / " : "",r->unit);
      net_address_row(&layout,captions[family],address);
    }
    if (layout.index==before) net_address_row(&layout,captions[family],"—");
  }
  net_address_row(&layout,T_monitor_net_mac,net_text(view.mac));
  net_address_row(&layout,T_monitor_net_mtu,view.meta ? disk_value(view.meta->limits[3]) : "—");
  net_address_row(&layout,T_monitor_net_dns,net_text(view.dns));
  if (net_kind(&view,"wireless")) {
    char signal[24]="—", frequency[45]="—";
    if (history && history->radio.signal<0) snprintf(signal,sizeof signal,"%d dBm",history->radio.signal);
    if (history && history->radio.frequency) snprintf(frequency,sizeof frequency,"%u MHz · %u",history->radio.frequency,history->radio.channel);
    net_address_row(&layout,T_net_signal,signal);
    net_address_row(&layout,T_net_wifi_channel,frequency);
  }
  char dropped[24];
  net_drop_rate(&view,dropped,sizeof dropped);
  char rx_pps[32],tx_pps[32];
  net_packet_rate(view.packets,0,rx_pps,sizeof rx_pps);
  net_packet_rate(view.packets,1,tx_pps,sizeof tx_pps);
  const unsigned titles[]={T_io_rxrate,T_io_txrate,T_monitor_net_rxpps,T_monitor_net_txpps,
    T_io_rx,T_io_tx,T_monitor_net_rxpackets,T_monitor_net_txpackets,T_io_rxerr,T_io_txerr,
    T_monitor_net_rxdrop,T_monitor_net_txdrop,T_monitor_net_drop_rate};
  const char *values[]={net_text(view.rate[0]),net_text(view.rate[1]),rx_pps,tx_pps,
    net_text(view.total[0]),net_text(view.total[1]),net_text(view.packets),
    view.packets ? disk_value(view.packets->unit) : "—",net_text(view.errors[0]),net_text(view.errors[1]),
    view.counters ? disk_value(view.counters->limits[2]) : "—",
    view.counters ? disk_value(view.counters->limits[3]) : "—",dropped};
  _Static_assert(sizeof titles/sizeof *titles==NET_STATISTICS,"流量欄位數");
  _Static_assert(sizeof values/sizeof *values==NET_STATISTICS,"流量數值數");
  layout.left=layout.right;
  if (!v->stacked) {
    layout.index=0;
    layout.first=io_table_first(false,io_top,NET_STATISTICS,list.rows);
    layout.last=layout.first+list.rows;
  }
  for (int i=0;i<NET_STATISTICS;++i) net_address_row(&layout,titles[i],values[i]);
}

static void draw_network_monitor(int x,int right,int h,struct IoPageLayout v,struct ListView list) {
  bool detailed=*io_detail;
  struct ControlRect diagnostics=monitor_net_toolbar(right,true);
  disk_button(diagnostics,IC_MONITOR,T_net_diagnostics,true);
  disk_button(monitor_net_toolbar(right,false),IC_RELOAD,T_monitor_refresh,true);
  int start=x+(detailed ? 46 : 0), body_right=x+list.area.w;
  if (detailed) control_icon_action(control_detail_back(x),IC_BACK,T_back,false);
  if (detailed && v.group) {
    struct NetMonitorReading view=net_reading(v.records,v.begin,v.end);
    const struct NetMonitorHistory *history=net_history_for(v.group,&view,false);
    char title[216], medium[128];
    unsigned state=net_state(&view);
    snprintf(title,sizeof title,"%s — %s",tr(T_monitor_net_detail),v.group->label);
    if (text_width_pixels(title,14)>diagnostics.x-start-9)
      snprintf(title,sizeof title,"%s",v.group->label);
    net_medium(v.group,&view,medium,sizeof medium);
    if (*error) snprintf(medium,sizeof medium,"%s",tr(T_monitor_stale));
    int available=diagnostics.x-start-9, width=text_width_pixels(title,21)+9;
    if (width+net_badge_width(state)>available) {
      io_caption(start,7,available,31,title,INK,19);
      available=right-start;
      width=text_width_pixels(medium,12)+10;
      if (width+net_badge_width(state)>available) width=available-net_badge_width(state);
      io_caption(start,39,width-4,26,medium,DIM,12);
      if (width>0) net_badge(start+width,40,state);
    } else {
      row_label_pixels(start,7,width-4,31,title,INK,21,false);
      net_badge(start+width,11,state);
      row_label_pixels(start,39,available,23,medium,DIM,12,false);
    }
    net_detail_traffic((struct ControlRect){x,81,body_right-x,list.area.y-125},&view,history);
    net_detail_tables(x,body_right,h,list,&v,view,history);
  } else {
    io_caption(start,5,diagnostics.x-start-9,34,tr(detailed ? T_monitor_net_detail : T_net_status),INK,23);
    io_caption(start,43,right-start-(!detailed && !limited_local_sources ? 85 : 0),22,tr(T_monitor_net_subtitle),DIM,13);
    if (!detailed && !limited_local_sources) {
      control_icon_action(neighbors_button(right),IC_CABLE,T_neighbors_title,false);
      control_icon_action(connections_button(right),IC_LINK,T_connections_title,false);
    }
    if (!v.count || detailed) {
      label(x,91,tr(*error ? T_monitor_unavailable : querying ? T_monitor_loading : detailed ? T_io_gone : T_monitor_no_reading),DIM,1,right);
      return;
    }
    uint64_t total[2]={0};
    bool totals=false;
    int item=0,visible=0,active=0;
    for (int i=0;i<v.end;) {
      const struct Row *group=&v.records[i++];
      if (strcmp(group->key,"item")) continue;
      int begin=i;
      while (i<v.end && strcmp(v.records[i].key,"item")) ++i;
      struct NetMonitorReading view=net_reading(v.records,begin,i);
      active+=net_state(&view)==T_connected;
      uint64_t rx,tx;
      if (view.counters && row_u64(view.counters->value,&rx) && row_u64(view.counters->unit,&tx)) {
        if (UINT64_MAX-total[0]>=rx) total[0]+=rx;
        if (UINT64_MAX-total[1]>=tx) total[1]+=tx;
        totals=true;
      }
      if (item++<io_top || visible>=v.visible) continue;
      struct ControlRect r=list_view_row(list,visible++);
      r.h-=8;
      net_card(r,group,view,item-1==health_query.cursor);
    }
    char rx[36]="—",tx[36]="—",summary[170];
    if (totals) {
      monitor_format_bytes(rx,sizeof rx,total[0]);
      monitor_format_bytes(tx,sizeof tx,total[1]);
    }
    snprintf(summary,sizeof summary,tr(T_monitor_net_footer),v.count,active,rx,tx);
    io_footer(x,right,h,*error ? tr(T_monitor_stale) : summary);
  }
  scroll_bar_draw(monitor_bar(MONITOR_DATA_PANE,right+15,h),&monitor_scroll_input[MONITOR_DATA_PANE]);
}
