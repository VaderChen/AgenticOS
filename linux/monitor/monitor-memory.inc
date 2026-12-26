/* 活動監視器的記憶體摘要與配置卡片。 */
enum { MEMORY_METRIC_HEIGHT = 24 };
struct MemoryDetail { const char *key; unsigned label; };
static const struct MemoryDetail memory_left[] = {
  {"memory_active",T_monitor_ram_active},
  {"memory_active_anon",T_monitor_ram_active_anon},
  {"memory_active_file",T_monitor_ram_active_file},
  {"memory_anonymous",T_monitor_ram_anonymous},
  {"memory_cache",T_monitor_ram_cache},
  {"memory_buffers",T_monitor_ram_buffers},
  {"memory_shared",T_monitor_ram_shared},
  {"memory_slab_reclaimable",T_monitor_ram_reclaimable},
  {"memory_slab_unreclaimable",T_monitor_ram_unreclaimable},
  {"memory_kernel_stack",T_monitor_ram_kernel_stack},
  {"memory_page_tables",T_monitor_ram_page_tables},
  {"memory_locked",T_monitor_ram_locked},
  {"memory_anon_huge",T_monitor_ram_anon_huge},
  {"memory_file_huge",T_monitor_ram_file_huge},
  {"ram_cache_used",T_ram_cache_used},
};
static const struct MemoryDetail memory_host_left[] = {
  {"memory_active",T_monitor_ram_active},
  {"memory_anonymous",T_monitor_ram_anonymous},
  {"memory_file_backed",T_monitor_ram_file_backed},
  {"memory_wired",T_monitor_ram_wired},
  {"memory_purgeable",T_monitor_ram_purgeable},
};
static const struct MemoryDetail memory_host_right[] = {
  {"memory_inactive",T_monitor_ram_inactive},
  {"memory_swap_used",T_monitor_swap},
  {"memory_compressed",T_monitor_ram_compressed},
  {"memory_swap_in",T_monitor_ram_swapped},
};
static const struct MemoryDetail memory_right[] = {
  {"memory_inactive",T_monitor_ram_inactive},
  {"memory_inactive_anon",T_monitor_ram_inactive_anon},
  {"memory_inactive_file",T_monitor_ram_inactive_file},
  {"memory_commit_limit",T_monitor_ram_commit_limit},
  {"memory_committed",T_monitor_ram_committed},
  {"memory_swap_used",T_monitor_swap},
  {"memory_compressed",T_monitor_ram_compressed},
  {"memory_swap_in",T_monitor_ram_swapped},
  {"memory_full",T_monitor_ram_full},
  {"memory_dirty",T_monitor_ram_dirty},
  {"memory_writeback",T_monitor_ram_writeback},
  {"memory_swap_cached",T_monitor_ram_swap_cached},
  {"memory_shared_huge",T_monitor_ram_shared_huge},
  {"memory_hugetlb",T_monitor_ram_hugetlb},
  {"ram_cache_total",T_ram_cache_total},
};
_Static_assert(sizeof memory_left == sizeof memory_right, "記憶體明細兩欄列數須相同");
static int memory_summary_height(int h) { return h < 420 ? 79 : 98; }
static int memory_configuration_top(int h) { return 67+memory_summary_height(h)+12; }
static struct ListView memory_details_list(int right,int h) {
  int top = memory_configuration_top(h)+4*MEMORY_METRIC_HEIGHT+68;
  return list_view((struct ControlRect){CONTENT_X,top,right-SCROLL_ZONE-CONTENT_X,h-top-33},
                   MEMORY_METRIC_HEIGHT);
}

static const struct Row *memory_reading(const char *key) {
  for (int i = 0; i < count; ++i)
    if (!strcmp(rows[i].key,key)) return &rows[i];
  return NULL;
}
static unsigned memory_detail_count(void) {
  if (memory_reading("memory_wired")) return sizeof memory_host_left/sizeof *memory_host_left;
  unsigned size = sizeof memory_left/sizeof *memory_left;
  // 舊核心未提供大頁面資訊時，省略兩欄皆空的尾列。
  while (size && !memory_reading(memory_left[size-1].key) && !memory_reading(memory_right[size-1].key)
         && memory_left[size-1].label != T_monitor_ram_locked) --size;
  return size;
}
static void memory_amount(const char *key,char *text,size_t length) {
  const struct Row *row = memory_reading(key);
  uint64_t bytes;
  if (row && row_u64(row->value,&bytes)) monitor_format_bytes(text,length,bytes);
  else snprintf(text,length,"—");
}
static const char *memory_rate(const char *key) {
  const struct Row *row = memory_reading(key);
  return row && !strcmp(row->unit,"%") ? row->value : NULL;
}
static void memory_graph(int x,int y,int w,int h) {
  if (w < 2 || h < 6 || samples < 2) return;
  int previous = -1;
  for (int column = 0; column < w; ++column) {
    double index = HISTORY-samples+(double)column*(samples-1)/(w-1);
    int i = (int)index;
    float a = charts[0][i], b = charts[0][i+1 < HISTORY ? i+1 : i];
    if (a < 0 || b < 0) { previous = -1; continue; }
    int point = y+h-2-(int)((a+(b-a)*(index-i))*(h-3)/100);
    int start = previous >= 0 && previous < point ? previous : point;
    int end = previous > point ? previous : point;
    rect(x+column,point+2,1,y+h-point-2,TINT);
    rect(x+column,start,1,end-start+2,ACCENT);
    previous = point;
  }
}
static void memory_overview_row(int x,int y,int w,unsigned label,unsigned hint,const char *value) {
  int label_width = w >= 456 ? w*2/5 : w-118;
  int value_width = w >= 456 ? w/3 : 112;
  row_label_pixels(x,y,label_width-6,MEMORY_METRIC_HEIGHT,tr(label),INK,13,false);
  if (w >= 456)
    row_label_pixels(x+label_width,y,w-label_width-value_width-8,MEMORY_METRIC_HEIGHT,tr(hint),DIM,12,false);
  int value_x = x+w-text_width_pixels(value,13);
  if (value_x < x+w-value_width) value_x = x+w-value_width;
  row_label_pixels(value_x,y,x+w-value_x,MEMORY_METRIC_HEIGHT,value,INK,13,false);
}
static void draw_memory_monitor(int x,int right,int h) {
  struct ListView list = memory_details_list(right,h);
  int edge = x+list.area.w, width = edge-x;
  struct ControlRect refresh = monitor_refresh_button(right);
  row_label_pixels(x,6,refresh.x-x-10,36,tr(T_monitor_memory),INK,23,false);
  row_label_pixels(x,42,right-x,20,tr(T_monitor_ram_subtitle),DIM,13,false);
  if (!limited_local_sources) control_icon_action(memory_swap_button(right),IC_DISK,T_monitor_swap,false);
  if (querying) linux_activity(refresh.x+8,refresh.y+8,ACCENT);
  else control_icon_action(refresh,IC_RELOAD,T_monitor_refresh,false);

  int card_y = 67, height = memory_summary_height(h);
  control_card(x,card_y,width,height);
  char usage[24] = "—", pressure[100];
  float pct = samples ? charts[0][HISTORY-1] : -1;
  if (pct >= 0) snprintf(usage,sizeof usage,"%.1f %%",(double)pct);
  row_label_pixels(x+13,card_y+11,117,39,usage,INK,26,false);
  row_label_pixels(x+13,card_y+51,117,23,tr(T_monitor_ram_used),DIM,12,false);
  int track_x = x+139, track_w = edge-track_x-13;
  const char *some = memory_rate("memory_some"), *full = memory_rate("memory_full");
  bool normal = some && full && strtof(some,NULL) == 0 && strtof(full,NULL) == 0;
  if (normal) snprintf(pressure,sizeof pressure,"%s",tr(T_monitor_ram_normal));
  else snprintf(pressure,sizeof pressure,"%s · %s%s",tr(T_monitor_ram_pressure),some ? some : "—",some ? "%" : "");
  int badge_width = text_width_pixels(pressure,12)+26;
  if (badge_width > track_w) badge_width = track_w;
  if (badge_width > 32) {
    int badge_x = edge-13-badge_width;
    rounded(badge_x,card_y+10,badge_width,22,10,normal ? SUCCESS_SURFACE : ROW_SURFACE);
    if (normal) rounded(badge_x+7,card_y+18,6,6,3,SUCCESS_INK);
    row_label_pixels(badge_x+(normal ? 17 : 7),card_y+10,badge_width-(normal ? 22 : 14),22,
                     pressure,normal ? SUCCESS_INK : DIM,12,false);
  }
  if (track_w > 0) {
    rounded(track_x,card_y+39,track_w,8,4,LINE);
    int filled = pct > 0 ? (int)(track_w*pct/100) : 0;
    if (filled) rounded(track_x,card_y+39,filled,8,4,ACCENT);
    memory_graph(track_x,card_y+52,track_w,height-62);
  }

  int configuration = memory_configuration_top(h);
  control_card(x,configuration,width,4*MEMORY_METRIC_HEIGHT+32);
  row_label_pixels(x+12,configuration+4,width-24,25,tr(T_monitor_ram_overview),INK,16,false);
  const char *available = memory_reading("memory_available") ? "memory_available" : "memory_available_estimated";
  const char *keys[] = {"memory_total","memory_used",available,"memory_free"};
  const unsigned labels[] = {T_monitor_ram_total,T_monitor_ram_used,
    memory_reading("memory_available_estimated") ? T_monitor_ram_estimated : T_monitor_ram_available,T_monitor_ram_free};
  const unsigned hints[] = {T_monitor_ram_installed,T_monitor_ram_used_hint,T_monitor_ram_available_hint,T_monitor_ram_free_hint};
  char total[36], used[36], free[36];
  memory_amount(keys[0],total,sizeof total);
  memory_amount(keys[1],used,sizeof used);
  memory_amount(keys[2],free,sizeof free);
  for (int i = 0; i < 4; ++i) {
    char value[62], bytes[36];
    memory_amount(keys[i],bytes,sizeof bytes);
    if (pct >= 0 && (i == 1 || i == 2))
      snprintf(value,sizeof value,"%s (%.1f%%)",bytes,(double)(i == 1 ? pct : 100-pct));
    else snprintf(value,sizeof value,"%s",bytes);
    int y = configuration+29+i*MEMORY_METRIC_HEIGHT;
    memory_overview_row(x+12,y,width-24,labels[i],hints[i],value);
    if (i < 3) rect(x+12,y+MEMORY_METRIC_HEIGHT,width-24,1,LINE);
  }

  int left_w = (width-12)/2, second = x+left_w+12;
  int panel_top = list.area.y-29, panel_h = h-33-panel_top;
  if (panel_h > 29) {
    control_card(x,panel_top,left_w,panel_h);
    control_card(second,panel_top,edge-second,panel_h);
    row_label_pixels(x+12,panel_top+3,left_w-24,24,tr(T_monitor_ram_breakdown),INK,15,false);
    row_label_pixels(second+12,panel_top+3,edge-second-24,24,tr(T_monitor_ram_virtual),INK,15,false);
    int detailed_rows = (int)memory_detail_count();
    offset = (int)scroll_step((size_t)offset,scroll_last((size_t)detailed_rows,(size_t)list.rows),0);
    bool host = memory_reading("memory_wired") != NULL;
    for (int i = offset; i < detailed_rows && i < offset+list.rows; ++i) {
      char left[36], value[78], first[36], next[36];
      int y = list.area.y+(i-offset)*MEMORY_METRIC_HEIGHT;
      const struct MemoryDetail *item = host ? &memory_host_left[i] : &memory_left[i];
      memory_amount(item->key,left,sizeof left);
      disk_metric(x+12,y,left_w-24,MEMORY_METRIC_HEIGHT,item->label,left);
      if (host && (size_t)i >= sizeof memory_host_right/sizeof *memory_host_right) continue;
      item = host ? &memory_host_right[i] : &memory_right[i];
      if (item->label == T_monitor_swap || item->label == T_monitor_ram_swapped) {
        memory_amount(item->key,first,sizeof first);
        memory_amount(item->label == T_monitor_swap ? "memory_swap_total" : "memory_swap_out",next,sizeof next);
        snprintf(value,sizeof value,"%s / %s",first,next);
      } else if (item->label == T_monitor_ram_full)
        snprintf(value,sizeof value,"%s%s",full ? full : "—",full ? "%" : "");
      else memory_amount(item->key,value,sizeof value);
      disk_metric(second+12,y,edge-second-24,MEMORY_METRIC_HEIGHT,item->label,value);
    }
  }
  rect(x,h-31,right-x,1,LINE);
  char summary[128];
  snprintf(summary,sizeof summary,"%s %s · %s %s · %s %s",tr(T_monitor_ram_total),total,
           tr(T_monitor_ram_used),used,tr(T_monitor_ram_available),free);
  row_label_pixels(x,h-30,right-x-143,28,*error ? tr(T_monitor_stale) : summary,*error ? DANGER_INK : DIM,12,false);
  updated_at(right-139,h-26,right,last_sample);
  scroll_bar_draw(monitor_bar(MONITOR_DATA_PANE,right+15,h),&monitor_scroll_input[MONITOR_DATA_PANE]);
}
