/* 與桌面共用卡片規格、繪圖和格位配置。 */
enum GalleryFocus { GALLERY_CATEGORIES, GALLERY_LIST, GALLERY_ADD, GALLERY_FOCUS_COUNT };
enum { GALLERY_HEADER=62, GALLERY_FOOTER=51, GALLERY_INSET=4 };
static const struct {
  unsigned title;
  enum ThemeWidget widgets[8];
  int count;
} gallery_groups[] = {
  {T_widget_gallery_controls,{THEME_WIDGET_MUTE,THEME_WIDGET_FOCUS,THEME_WIDGET_VOLUME,
    THEME_WIDGET_BRIGHTNESS,THEME_WIDGET_CAPTURE},5},
  {T_widget_gallery_productivity,{THEME_WIDGET_AGENT,THEME_WIDGET_PLANS,THEME_WIDGET_RECENT,
    THEME_WIDGET_CLIPBOARD,THEME_WIDGET_NOTES,THEME_WIDGET_TODO,THEME_WIDGET_CLOCK,
    THEME_WIDGET_CALENDAR},8},
  {T_widget_gallery_communication,{THEME_WIDGET_MEDIA,THEME_WIDGET_TEAM,THEME_WIDGET_POMODORO},3},
  {T_widget_gallery_information,{THEME_WIDGET_WEATHER,THEME_WIDGET_NETWORK,THEME_WIDGET_DEVICE,
    THEME_WIDGET_RESOURCES,THEME_WIDGET_EXCHANGE,THEME_WIDGET_WORLD},6},
};
static struct {
  int group,selected,top,x,y;
  enum GalleryFocus focus;
  enum ThemeWidget adding;
  bool no_room;
} gallery={.adding=THEME_WIDGET_COUNT};

static int gallery_count(void) { return gallery_groups[gallery.group].count; }
static enum ThemeWidget gallery_selected(void) {
  return gallery_groups[gallery.group].widgets[gallery.selected];
}
static struct ControlRect gallery_category(int i,int w) {
  int width=(w-28)/DS_LEN(gallery_groups);
  return (struct ControlRect){14+i*width,13,width-4,36};
}
static struct ListView gallery_list(int w,int h) {
  return list_view((struct ControlRect){14,GALLERY_HEADER,w/3-22,h-GALLERY_HEADER-GALLERY_FOOTER},
                   linux_font_pixels(13)+linux_font_pixels(11)+16+2*GALLERY_INSET);
}
/* 焦點框會向外延伸兩像素，繪製和點擊都保留相同的列間空隙。 */
static struct ControlRect gallery_item(struct ListView list,int row) {
  struct ControlRect box=list_view_row(list,row);
  box.y+=GALLERY_INSET;
  box.h-=2*GALLERY_INSET;
  return box;
}
static struct ControlRect gallery_add_button(int w,int h) {
  return (struct ControlRect){w-150,h-42,136,34};
}
static void gallery_select(int selected,int rows) {
  gallery.selected=selected;
  if (selected<gallery.top) gallery.top=selected;
  if (selected>=gallery.top+rows && rows>0) gallery.top=selected-rows+1;
  gallery.no_room=false;
  desktop_invalidate();
}
static void gallery_group(int group) {
  gallery.group=group;
  gallery.top=0;
  gallery_select(0,1);
}
void desktop_widget_gallery_open(int x,int y) {
  gallery.x=x;
  gallery.y=y;
  gallery.no_room=false;
  gallery.focus=GALLERY_LIST;
  linux_open_panel(WIN_WIDGET_GALLERY);
}

static bool gallery_saving(void) {
  return gallery.adding<THEME_WIDGET_COUNT && theme_widget_pending(gallery.adding);
}
static void gallery_add(void) {
  enum ThemeWidget id=gallery_selected();
  if (theme_widget(id) || gallery_saving()) return;
  struct Scene scene=desktop_scene(windows_width(),windows_height());
  const struct WidgetSpec *spec=&widget_specs[id];
  struct ControlRect wanted={gallery.x,gallery.y,spec->cols*WIDGET_CELL,spec->rows*WIDGET_CELL};
  struct ControlRect slot=available_slot(&scene,wanted,id);
  if (slot.w!=wanted.w || slot.h!=wanted.h) {
    gallery.no_room=true;
    desktop_invalidate();
    return;
  }
  remember_position(&scene,id,slot);
  save_positions();
  gallery.adding=id;
  theme_show_widget(id);
}

void desktop_widget_gallery_draw(int w,int h) {
  bool focused=window_focus()==WIN_WIDGET_GALLERY;
  for (int i=0;i<DS_LEN(gallery_groups);++i) {
    struct ControlRect r=gallery_category(i,w);
    if (focused && gallery.focus==GALLERY_CATEGORIES && i==gallery.group) control_focus_outline(r);
    control_face(r.x,r.y,r.w,r.h,i==gallery.group);
    row_label_pixels(r.x+4,r.y,r.w-8,r.h,tr(gallery_groups[i].title),i==gallery.group ? ON_ACCENT : INK,
                     w<580 ? 12 : 14,true);
  }
  struct ListView list=gallery_list(w,h);
  int last=(int)scroll_last((size_t)gallery_count(),(size_t)list.rows);
  if (gallery.top>last) gallery.top=last;
  for (int i=0;i<list.rows && gallery.top+i<gallery_count();++i) {
    int index=gallery.top+i;
    enum ThemeWidget widget=gallery_groups[gallery.group].widgets[index];
    const struct WidgetSpec *spec=&widget_specs[widget];
    struct ControlRect r=gallery_item(list,i);
    bool selected=index==gallery.selected;
    if (focused && selected && gallery.focus==GALLERY_LIST) control_focus_outline(r);
    control_row(r.x,r.y,r.w,r.h,selected);
    char size[28];
    snprintf(size,sizeof size,"%dU × %dU",spec->cols,spec->rows);
    int title=linux_font_pixels(13), detail=linux_font_pixels(11);
    linux_icon(spec->icon,r.x+8,r.y+(r.h-16)/2,16,ACCENT,0);
    row_label_pixels(r.x+31,r.y+2,r.w-55,title+6,tr(spec->title),INK,title,false);
    row_label_pixels(r.x+31,r.y+title+8,r.w-55,detail+6,size,DIM,detail,false);
    if (theme_widget(widget))
      linux_icon(IC_CHECK,r.x+r.w-20,r.y+(r.h-13)/2,13,ACCENT,0);
  }
  if (last) {
    int column=list.area.x+list.area.w+4;
    int track=list.area.h;
    int thumb=track*list.rows/gallery_count();
    if (track>0 && thumb>0) {
      rounded(column,list.area.y,4,track,2,LINE);
      rounded(column,list.area.y+(track-thumb)*gallery.top/last,4,thumb,2,DIM);
    }
  }

  enum ThemeWidget widget=gallery_selected();
  const struct WidgetSpec *spec=&widget_specs[widget];
  int left=w/3+5, wide=w-left-14;
  int stage_y=GALLERY_HEADER+51, stage_h=h-GALLERY_FOOTER-stage_y;
  int width=spec->cols*WIDGET_CELL, height=spec->rows*WIDGET_CELL;
  rect(left-10,GALLERY_HEADER,1,h-GALLERY_HEADER-GALLERY_FOOTER,LINE);
  row_label_pixels(left+2,GALLERY_HEADER,wide-4,27,tr(spec->title),INK,19,false);
  char dimensions[64];
  snprintf(dimensions,sizeof dimensions,"%dU × %dU  ·  %d × %d px",
           spec->cols,spec->rows,width,height);
  row_label_pixels(left+2,GALLERY_HEADER+28,wide-4,19,dimensions,DIM,13,false);

  if (stage_h>64) {
    control_card(left,stage_y,wide,stage_h);
    if (width>wide-16) width=wide-16;
    if (height>stage_h-12) height=stage_h-12;
    struct ControlRect box=widget_face((struct ControlRect){
      left+(wide-width)/2,stage_y+(stage_h-height)/2,width,height});
    struct Scene preview={0};
    widget_prompt_boxes(&preview,box);
    widget_preview=true;
    draw_widget_card(widget,box,&preview,linux_desktop_indicators());
    widget_preview=false;
    if (widget==THEME_WIDGET_WEATHER && !widget_data.have_weather)
      row_label_pixels(left+8,stage_y+stage_h-23,wide-16,19,tr(T_widget_gallery_sample),DIM,11,true);
  }

  rect(14,h-GALLERY_FOOTER,w-28,1,LINE);
  struct ControlRect add=gallery_add_button(w,h);
  bool enabled=!theme_widget(widget) && !gallery_saving();
  if (focused && gallery.focus==GALLERY_ADD && enabled) control_focus_outline(add);
  control_face(add.x,add.y,add.w,add.h,enabled);
  unsigned title=theme_widget(widget) ? T_widget_gallery_added :
                 gallery_saving() ? T_monitor_loading : T_widget_gallery_add;
  row_label(add.x+5,add.y,add.w-10,add.h,tr(title),enabled ? ON_ACCENT : DIM,1,true);
  unsigned notice=gallery.no_room ? T_widget_gallery_full :
                  gallery.adding==widget && enabled ? T_theme_save_error : 0;
  if (notice) row_label_pixels(14,add.y,add.x-24,add.h,tr(notice),DIM,12,false);
}

void desktop_widget_gallery_tap(int x,int y,int w,int h) {
  for (int i=0;i<DS_LEN(gallery_groups);++i) {
    if (!control_contains(gallery_category(i,w),x,y)) continue;
    gallery.focus=GALLERY_CATEGORIES;
    gallery_group(i);
    return;
  }
  struct ListView list=gallery_list(w,h);
  int row=list_view_hit(list,x,y);
  int index=gallery.top+row;
  if (row>=0 && index<gallery_count() && control_contains(gallery_item(list,row),x,y)) {
    gallery.focus=GALLERY_LIST;
    gallery_select(index,list.rows);
  } else if (control_contains(gallery_add_button(w,h),x,y)) {
    gallery.focus=GALLERY_ADD;
    gallery_add();
  }
}

void desktop_widget_gallery_scroll(int lines,int h) {
  int rows=gallery_list(400,h).rows;
  size_t last=scroll_last((size_t)gallery_count(),(size_t)rows);
  gallery.top=(int)scroll_step((size_t)gallery.top,last,lines);
  desktop_invalidate();
}

bool desktop_widget_gallery_key(unsigned key,bool down,bool reverse,int h) {
  int groups=DS_LEN(gallery_groups);
  int rows=gallery_list(400,h).rows;
  switch (key) {
  case KEY_ESCAPE:
    if (down) window_close(WIN_WIDGET_GALLERY);
    return true;
  case KEY_TAB:
    if (down) {
      gallery.focus=(gallery.focus+GALLERY_FOCUS_COUNT+(reverse ? -1 : 1))%GALLERY_FOCUS_COUNT;
      if (gallery.focus==GALLERY_LIST) gallery_select(gallery.selected,rows);
      desktop_invalidate();
    }
    return true;
  case KEY_LEFT: case KEY_RIGHT:
    if (down) gallery_group((gallery.group+groups+(key==KEY_LEFT ? -1 : 1))%groups);
    return true;
  case KEY_UP: case KEY_DOWN: case KEY_PAGEUP: case KEY_PAGEDOWN: case KEY_HOME: case KEY_END:
    if (down) {
      int step=key==KEY_UP ? -1 : key==KEY_DOWN ? 1 : key==KEY_PAGEUP ? -rows : rows;
      int item=key==KEY_HOME ? 0 : key==KEY_END ? gallery_count()-1 : gallery.selected+step;
      gallery.focus=GALLERY_LIST;
      if (item<0) item=0;
      if (item>=gallery_count()) item=gallery_count()-1;
      gallery_select(item,rows);
    }
    return true;
  case KEY_ENTER: case KEY_KP_ENTER: case KEY_SPACE:
    if (down) {
      if (gallery.focus==GALLERY_CATEGORIES) {
        gallery.focus=GALLERY_LIST;
        desktop_invalidate();
      } else gallery_add();
    }
    return true;
  default: return false;
  }
}
