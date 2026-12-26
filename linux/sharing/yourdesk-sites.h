#pragma once
#include <arpa/inet.h>

/* 站台以裝置 ID 或直連端點識別，與 YourDesk 的 DirectAddress 使用相同預設埠。
   只保存名稱及位址，不保存密碼、連線狀態或控制權限。 */
#define SITE_FILE YOURDESK_SETTINGS_DIR "/yourdesk-sites.tsv"
enum { SITE_LIMIT=24, SITE_BYTES=64, SITE_GROUP_BYTES=49 };
struct SavedSite { char address[SITE_BYTES], label[SITE_BYTES], group[SITE_GROUP_BYTES]; };
struct SiteBook { struct SavedSite items[SITE_LIMIT]; unsigned count; };
static struct SiteBook sites;
static unsigned site_page, site_confirm;
static bool sites_loaded, sites_failed;

static bool site_address(const char *input,char out[SITE_BYTES]) {
  char host[SITE_BYTES], ip[INET6_ADDRSTRLEN];
  if (!*input || strlen(input)>=sizeof host) return false;
  if (strlen(input)==27 && !strncasecmp(input,"YD-",3)) {
    for (unsigned i=3;i<27;i++) {
      char c=input[i];
      if (c>='a' && c<='z') c-='a'-'A';
      if (i%5==2 ? c!='-' : !((c>='A' && c<='Z') || (c>='2' && c<='7'))) return false;
      host[i]=c;
    }
    memcpy(host,"YD-",3);
    host[27]=0;
    strcpy(out,host);
    return true;
  }
  strcpy(host,input);
  char *name=host,*port=NULL;
  unsigned char raw[16];
  if (*name=='[') {
    char *end=strchr(++name,']');
    if (!end || (end[1] && end[1]!=':')) return false;
    if (end[1]) port=end+2;
    *end=0;
  } else if (inet_pton(AF_INET6,name,raw)!=1) {
    port=strchr(name,':');
    if (port) *port++=0;
  }
  int family=strchr(name,':') ? AF_INET6 : AF_INET;
  if (inet_pton(family,name,raw)!=1 || !inet_ntop(family,raw,ip,sizeof ip)) return false;
  unsigned long number=47823;
  if (port) {
    if (!*port || port[strspn(port,"0123456789")]) return false;
    number=strtoul(port,NULL,10);
    if (!number || number>65535) return false;
  }
  if (number==47823) strcpy(out,ip);
  else snprintf(out,SITE_BYTES,family==AF_INET6 ? "[%s]:%lu":"%s:%lu",ip,number);
  return true;
}

static bool site_label_valid(const char *text) {
  if (!*text || strlen(text)>=SITE_BYTES || !text[strspn(text," ")]) return false;
  while (*text) {
    const char *start=text;
    unsigned c=next_unicode(&text);
    unsigned char lead=(unsigned char)*start;
    unsigned bytes=c<128 ? 1 : c<2048 ? 2 : c<65536 ? 3 : 4;
    if (c<32 || (c>=127 && c<160) || (c>=0xd800 && c<=0xdfff) || c>0x10ffff ||
        (lead>=128 && lead<194) || lead>244 || text-start!=bytes) return false;
  }
  return true;
}

static unsigned site_find(const char *address) {
  for (unsigned i=0;i<sites.count;++i)
    if (!strcmp(sites.items[i].address,address)) return i;
  return sites.count;
}

static void sites_load(void) {
  if (sites_loaded) return;
  sites_loaded=true;
  sites=(struct SiteBook){0};
  int fd=open(SITE_FILE,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
  if (fd<0) { sites_failed=errno!=ENOENT; return; }
  FILE *file=fdopen(fd,"r");
  if (!file) { close(fd); sites_failed=true; return; }
  char line[2*SITE_BYTES+SITE_GROUP_BYTES+1];
  sites_failed=true;
  while (fgets(line,sizeof line,file)) {
    char *end=strchr(line,'\n');
    if (sites.count>=SITE_LIMIT || !end) goto done;
    *end=0;
    char *label=line;
    const char *address=strsep(&label,"\t");
    char *group=label;
    label=strsep(&group,"\t");
    if (group && (strlen(group)>=SITE_GROUP_BYTES || !site_label_valid(group))) goto done;
    struct SavedSite *site=&sites.items[sites.count];
    if (!label || !site_label_valid(label) || !site_address(address,site->address) ||
        site_find(site->address)!=sites.count) goto done;
    strcpy(site->label,label);
    if (group) strcpy(site->group,group);
    ++sites.count;
  }
  sites_failed=!feof(file) || ferror(file);
done:
  fclose(file);
  if (sites_failed) sites.count=0;
}

static unsigned site_commit(const struct SiteBook *next) {
  char path[]=YOURDESK_SETTINGS_DIR "/.yourdesk-sites.XXXXXX";
  int fd=mkstemp(path);
  if (fd<0) return T_yd_site_io;
  bool ok=true;
  for (unsigned n=0;n<next->count && ok;++n)
    ok=dprintf(fd,"%s\t%s%s%s\n",next->items[n].address,next->items[n].label,
               *next->items[n].group ? "\t":"",next->items[n].group)>0;
  if (close(fd) || !ok || rename(path,SITE_FILE)) {
    unlink(path);
    return T_yd_site_io;
  }
  sites=*next;
  site_confirm=0;
  site_page=0;
  desktop_invalidate();
  return 0;
}

static unsigned site_first(const char *input) {
  sites_load();
  char address[SITE_BYTES];
  if (sites_failed) return T_yd_site_io;
  if (!site_address(input,address)) return T_yd_site_invalid;
  unsigned i=site_find(address);
  if (i==sites.count) return T_yd_site_invalid;
  if (!i) return 0;
  struct SiteBook next=sites;
  memmove(next.items+1,next.items,i*sizeof next.items[0]);
  next.items[0]=sites.items[i];
  return site_commit(&next);
}

static unsigned site_change(const char *input,const char *label) {
  sites_load();
  char address[SITE_BYTES];
  if (sites_failed) return T_yd_site_io;
  if (!site_address(input,address) || (label && !site_label_valid(label))) return T_yd_site_invalid;
  struct SiteBook next=sites;
  unsigned i=site_find(address);
  if (!label) {
    if (i==next.count) return T_yd_site_invalid;
    --next.count;
    memmove(next.items+i,next.items+i+1,(next.count-i)*sizeof next.items[0]);
  } else {
    if (i==SITE_LIMIT) return T_yd_site_full;
    if (i==next.count) next.items[next.count++]=(struct SavedSite){0};
    strcpy(next.items[i].address,address);
    strcpy(next.items[i].label,label);
  }
  return site_commit(&next);
}

static unsigned site_set_group(const char *input,const char *group) {
  sites_load();
  if (sites_failed) return T_yd_site_io;
  char address[SITE_BYTES];
  if (!site_address(input,address) || (group && (!site_label_valid(group) || strlen(group)>=SITE_GROUP_BYTES)))
    return T_yd_site_invalid;
  unsigned i=site_find(address);
  if (i==sites.count) return T_yd_site_invalid;
  struct SiteBook next=sites;
  strcpy(next.items[i].group,group ? group:"");
  return site_commit(&next);
}

struct SiteResults { unsigned index[SITE_LIMIT], count; };
static struct SiteResults site_search(const char *query) {
  struct SiteResults results={0};
  for (unsigned i=0;i<sites.count;++i) {
    const struct SavedSite *site=&sites.items[i];
    if (!*query || strcasestr(site->label,query) || strcasestr(site->address,query) || strcasestr(site->group,query))
      results.index[results.count++]=i;
  }
  return results;
}

static void site_escape(const char *s,char *w) {
  for (;*s;++s) {
    if (*s=='"' || *s=='\\') *w++='\\';
    *w++=*s;
  }
  *w=0;
}

static size_t site_request(const char *action,char *out,size_t capacity) {
  sites_load();
  if (sites_failed) return 0;
  const char *query="";
  if (!strncmp(action,"sites\t",6)) {
    query=action+6;
    if (!site_label_valid(query)) return 0;
  } else if (strcmp(action,"sites")) {
    char args[2*SITE_BYTES+10];
    if (strlen(action)>=sizeof args || capacity<32) return 0;
    strcpy(args,action);
    char *rest=args;
    const char *op=strsep(&rest,"\t");
    const char *address=strsep(&rest,"\t");
    if (!address) return 0;
    unsigned result;
    if (!strcmp(op,"group") && rest) result=site_set_group(address,rest);
    else if (!strcmp(op,"ungroup") && !rest) result=site_set_group(address,NULL);
    else if (!strcmp(op,"first") && !rest) result=site_first(address);
    else if ((!strcmp(op,"save") && rest) || (!strcmp(op,"remove") && !rest)) result=site_change(address,rest);
    else return 0;
    if (result) return 0;
    return snprintf(out,capacity,"{\"state\":\"saved\",\"count\":%u}",sites.count);
  }
  if (capacity<16) return 0;
  size_t used=snprintf(out,capacity,"{\"sites\":[");
  struct SiteResults results=site_search(query);
  for (unsigned i=0;i<results.count;++i) {
    const struct SavedSite *site=&sites.items[results.index[i]];
    char escaped[2*SITE_BYTES],group[2*SITE_GROUP_BYTES];
    site_escape(site->label,escaped);
    site_escape(site->group,group);
    int n=snprintf(out+used,capacity-used,"%s{\"address\":\"%s\",\"label\":\"%s\"%s%s%s}",i?",":"",
                   site->address,escaped,*group ? ",\"group\":\"":"",group,*group ? "\"":"");
    if (n<0 || (size_t)n>=capacity-used) return 0;
    used+=n;
  }
  if (capacity-used<3) return 0;
  memcpy(out+used,"]}",3);
  return used+2;
}
