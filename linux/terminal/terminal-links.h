/* 官方 Agent 的連結只取自可見的終端格，避免開啟與顯示文字不同的隱藏網址。 */
static bool link_prefix(const uint32_t *line,int left) {
  return left>=7 && line[0]=='h' && line[1]=='t' && line[2]=='t' && line[3]=='p' &&
    ((line[4]==':' && line[5]=='/' && line[6]=='/') ||
     (left>=8 && line[4]=='s' && line[5]==':' && line[6]=='/' && line[7]=='/'));
}

static bool visible_link(const struct Terminal *tty,int x,int y,char url[BROWSER_URL_LIMIT+1]) {
  if (!tty || !tty->agent || tty->ended || !tty->screen.cells) return false;
  const struct TerminalScreen *s=&tty->screen;
  const struct TerminalFont *font=terminal_font(tty);
  bool unique=x==-1 && y==-1,found=false;
  if (!unique && (x<12 || y<7 || x>=12+tty->cols*font->width || y>=7+tty->rows*font->height)) return false;
  int first=s->anchor-s->scrollback,end=first+tty->rows;
  int hit_row=first+(y-7)/font->height,hit_col=(x-12)/font->width;
  for (int r=first;r<end && (unique || r<=hit_row);++r) {
    const uint32_t *line=s->cells[r%ROWS];
    for (int i=0;i+7<=tty->cols;++i) {
      if (line[i]!='h' || !link_prefix(line+i,tty->cols-i)) continue;
      if (unique && found) return false;
      struct TerminalStyle start=s->styles ? s->styles[r%ROWS][i] : (struct TerminalStyle){0};
      bool hit=false;
      size_t len=0;
      for (int row=r,col=i;row<end;++row) {
        const uint32_t *cells=s->cells[row%ROWS];
        const struct TerminalStyle *styles=s->styles ? s->styles[row%ROWS] : NULL;
        for (;col<tty->cols;++col) {
          unsigned c=cells[col];
          if (c<=32 || c>=127 || strchr("<>\"\\",c)) break;
          if (styles && (styles[col].flags&INVISIBLE)) return false;
          if (len==BROWSER_URL_LIMIT) return false;
          if (hit_row==row && hit_col==col) hit=true;
          url[len++]=(char)c;
        }
        if (row+1==end) {
          if (col==tty->cols) return false; /* 視窗底部可能截斷登入網址。 */
          break;
        }
        if (col<tty->cols) {
          if (!(start.flags&UNDERLINE) || col+2<tty->cols) break;
          for (int j=col;j<tty->cols;++j) if (cells[j]>32) return false;
        }
        col=0;
        if (!s->wrapped[row%ROWS]) {
          /* 全螢幕 TUI 會逐列定位重繪，沒有終端自動折行標記。 */
          if (!(start.flags&UNDERLINE)) break;
          int next=(row+1)%ROWS;
          while (col<tty->cols && s->cells[next][col]<=32) ++col;
          if (col>=tty->cols || !(s->styles[next][col].flags&UNDERLINE) ||
              s->styles[next][col].fg!=start.fg || link_prefix(s->cells[next]+col,tty->cols-col)) break;
        }
      }
      url[len]=0;
      const char *host=url+(url[4]=='s'?8:7);
      size_t n=strcspn(host,"/?#");
      if (!n || memchr(host,'@',n)) return false;
      if (!unique && hit) return true;
      found=true;
    }
  }
  return unique && found;
}

#include <ctype.h>
static size_t encode_cell(uint32_t cp,char out[5]);

static bool cells_match(const uint32_t *cells,int left,const char *prefix) {
  while (*prefix) if (left--<=0 || *cells++!=(unsigned char)*prefix++) return false;
  return true;
}

/* 僅解析畫面上可見的本地路徑。OSC 8 的隱藏目標和登入網址的複製流程不參與。 */
static bool image_path(char *path,bool escaped) {
  char *out=path;
  for (const char *p=path;*p;++p) {
    unsigned char c=*p;
    if (escaped && c=='%') {
      if (!p[1] || !p[2] || !isxdigit((unsigned char)p[1]) || !isxdigit((unsigned char)p[2])) return false;
      c=(unsigned char)strtoul((char[]){p[1],p[2],0},NULL,16);
      p+=2;
    }
    if (c<32 || c==127 || c=='\\') return false;
    *out++=(char)c;
  }
  *out=0;
  return (*path=='/' || (path[0]=='~' && path[1]=='/')) && !strstr(path,"//") &&
         !strstr(path,"/../") && files_reader_supported(path);
}

static bool visible_image(const struct Terminal *tty,int x,int y,char path[PATH_MAX]) {
  if (!tty || !tty->agent || tty->ended || !tty->screen.cells || x<12 || y<7) return false;
  const struct TerminalScreen *s=&tty->screen;
  const struct TerminalFont *font=terminal_font(tty);
  int first=s->anchor-s->scrollback,end=first+tty->rows;
  int hit_row=first+(y-7)/font->height,hit_col=(x-12)/font->width;
  if (hit_row>=end || hit_col>=tty->cols) return false;
  for (int r=first;r<=hit_row;++r) {
    const uint32_t *line=s->cells[r%ROWS];
    for (int i=0;i<tty->cols;++i) {
      if (line[i]!='s' && line[i]!='f' && line[i]!='/' && line[i]!='~') continue;
      if (i && line[i-1]>32 && line[i-1]!=WIDE_TRAIL && !strchr("(\"'`[<",line[i-1])) continue;
      int skip=cells_match(line+i,tty->cols-i,"sandbox:/") ? 8 :
               cells_match(line+i,tty->cols-i,"file:///") ? 7 : 0;
      if (!skip && line[i]!='/' && !cells_match(line+i,tty->cols-i,"~/")) continue;
      struct TerminalStyle start=s->styles ? s->styles[r%ROWS][i] : (struct TerminalStyle){0};
      bool hit=false;
      size_t len=0;
      for (int row=r,col=i;row<end;++row) {
        const uint32_t *cells=s->cells[row%ROWS];
        const struct TerminalStyle *styles=s->styles ? s->styles[row%ROWS] : NULL;
        for (;col<tty->cols;++col) {
          uint32_t c=cells[col];
          if (c<=32 || (c<128 && strchr("<>\"'`?#",c))) break;
          if (styles && (styles[col].flags&INVISIBLE)) goto next_candidate;
          if (row==hit_row && col==hit_col) hit=true;
          if (c==WIDE_TRAIL || (row==r && col<i+skip)) continue;
          char bytes[5];
          size_t count=encode_cell(c,bytes);
          if (len+count>=PATH_MAX) goto next_candidate;
          memcpy(path+len,bytes,count);
          len+=count;
          if (c<128 && strchr(")]},;",c)) {
            path[len-1]=0;
            if (files_reader_supported(path)) { --len; break; }
            path[len-1]=(char)c;
          }
        }
        if (row+1==end || col+2<tty->cols) break;
        if (s->wrapped[row%ROWS] && col==tty->cols) { col=0; continue; }
        if (!(start.flags&UNDERLINE)) break;
        /* Codex 的側欄會佔用下一列左側，從同色底線繼續讀取。 */
        const struct TerminalStyle *next=s->styles[(row+1)%ROWS];
        for (col=0;col<tty->cols;++col)
          if ((next[col].flags&UNDERLINE) && next[col].fg==start.fg && s->cells[(row+1)%ROWS][col]>32) break;
        if (col==tty->cols) break;
      }
      path[len]=0;
      if (hit && image_path(path,skip!=0)) return true;
      next_candidate: ;
    }
  }
  return false;
}

static bool preview_image_link(const struct Terminal *tty,const char *path) {
  struct passwd *user=tty->owner ? getpwuid(tty->owner) : NULL;
  char home[PATH_MAX],full[PATH_MAX],resolved[PATH_MAX];
  if (!user || !realpath(user->pw_dir,home)) return false;
  if (*path=='~') {
    if (snprintf(full,sizeof full,"%s%s",home,path+1)>=(int)sizeof full) return false;
    path=full;
  }
  struct stat st;
  size_t n=strlen(home);
  return realpath(path,resolved) && !strncmp(resolved,home,n) && resolved[n]=='/' &&
         files_reader_supported(resolved) && !stat(resolved,&st) && S_ISREG(st.st_mode) &&
         files_open_preview(resolved);
}

static bool agent_link_at(struct Terminal *tty,int x,int y,bool open) {
  if (x<0 || y<0) return false;
  char url[BROWSER_URL_LIMIT+1];
  bool hit=visible_link(tty,x,y,url);
  if (hit && open) {
    input_notice(tty,browser_open_url(url) ? T_browser_unavailable : 0);
    desktop_invalidate();
  }
  explicit_bzero(url,sizeof url);
  if (!hit) {
    char path[PATH_MAX];
    hit=visible_image(tty,x,y,path);
    if (hit && open) {
      input_notice(tty,preview_image_link(tty,path) ? 0 : T_files_unsupported);
      desktop_invalidate();
    }
  }
  return hit;
}

bool terminal_agent_link_at(int x,int y,bool open) {
  return agent_link_at(agent_pane,x,y,open);
}

static bool copy_link(struct Terminal *tty,const char *url) {
  tty->link_copied=clipboard_copy_private(url);
  input_notice(tty,tty->link_copied ? 0 : T_clipboard_join_failed);
  desktop_invalidate();
  return tty->link_copied;
}

bool terminal_agent_copy_link(bool copy) {
  char url[BROWSER_URL_LIMIT+1];
  bool ok=visible_link(agent_pane,-1,-1,url);
  if (ok && copy) ok=copy_link(agent_pane,url);
  explicit_bzero(url,sizeof url);
  return ok;
}

/* 有些終端程式只顯示複製提示，未提供系統剪貼簿後端。
   僅在網址前出現明確快捷鍵提示時處理，其他輸入（含中文組字）照常送出。 */
bool terminal_agent_copy_shortcut(void) {
  const struct Terminal *tty=agent_pane;
  if (!tty || tty->screen.scrollback || !terminal_agent_copy_link(false)) return false;
  const struct TerminalScreen *s=&tty->screen;
  char previous[COLS*3+1];
  memset(previous,' ',sizeof previous-1);
  previous[sizeof previous-1]=0;
  for (int row=s->anchor;row<s->anchor+tty->rows;++row) {
    const uint32_t *cells=s->cells[row%ROWS];
    memmove(previous,previous+COLS,COLS*2);
    memset(previous+COLS*2,' ',COLS);
    for (int col=0;col<tty->cols;++col) {
      if (link_prefix(cells+col,tty->cols-col))
        return strstr(previous,"press c to copy") && terminal_agent_copy_link(true);
      if (cells[col]<127 && cells[col]>32 &&
          !(s->styles && (s->styles[row%ROWS][col].flags&INVISIBLE)))
        previous[2*COLS+col]=(char)cells[col];
    }
  }
  return false;
}

unsigned terminal_agent_notice(void) { return agent_pane ? agent_pane->input_notice : 0; }
bool terminal_agent_copied(void) { return agent_pane && agent_pane->link_copied; }

/* 僅在使用者按下複製鍵後接受一次 OSC 52 寫入，且必須逐位元符合畫面網址。
   不回應讀取、不接受背景寫入，也不把授權網址存進剪貼簿歷史。 */
static bool encoded_link_matches(const char *encoded,const char *url) {
  static const char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  size_t n=strlen(url);
  if (strlen(encoded)!=4*((n+2)/3)) return false;
  for (size_t i=0;i<n;i+=3,encoded+=4) {
    unsigned v=(unsigned)url[i]<<16;
    if (i+1<n) v|=(unsigned)url[i+1]<<8;
    if (i+2<n) v|=(unsigned)url[i+2];
    if (encoded[0]!=alphabet[v>>18] || encoded[1]!=alphabet[(v>>12)&63] ||
        encoded[2]!=(i+1<n ? alphabet[(v>>6)&63] : '=') ||
        encoded[3]!=(i+2<n ? alphabet[v&63] : '=')) return false;
  }
  return true;
}

static void agent_osc(struct Terminal *tty,unsigned c,bool embedded) {
  if (!tty->copy_deadline || !tty->osc_active) return;
  if (c==27 && !embedded) return;
  if (c==7 || (embedded && c=='\\')) {
    tty->osc[tty->osc_used]=0;
    const char *data=!strncmp(tty->osc,"52;c;",5) ? tty->osc+5 :
                     !strncmp(tty->osc,"52;;",4) ? tty->osc+4 : NULL;
    if (data) {
      bool focused=tty==agent_pane ? desktop_official_agent() && window_focus()==WIN_NONE && !windows_desktop_showing() :
                   window_focus()==WIN_TERMINAL && tty==terminal_current(false);
      char url[BROWSER_URL_LIMIT+1];
      if (focused && hal.millis()<=tty->copy_deadline && visible_link(tty,-1,-1,url) &&
          encoded_link_matches(data,url)) copy_link(tty,url);
      explicit_bzero(url,sizeof url);
      tty->copy_deadline=0;
    }
  } else if (!embedded && c>=32 && c<127 && tty->osc_used<sizeof tty->osc-1) {
    tty->osc[tty->osc_used++]=(char)c;
    return;
  }
  explicit_bzero(tty->osc,tty->osc_used);
  tty->osc_used=0;
  tty->osc_active=false;
}
