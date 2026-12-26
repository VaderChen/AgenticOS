#define _POSIX_C_SOURCE 200809L
#include "provider-view.h"
#include "../terminal/terminal.h"
#include "setup-style.h"
#include "local-ai-progress.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "../ui/input-text.h"
#include "../monitor/monitor-view.h"
#include "../shell/shell-menu.h"
#include "../ui/surface.h"
#include "strings.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

enum Page { CHOOSE, CREDENTIALS, MODEL, LOCAL_AI, LOCAL_IMAGES, INFERENCE_INFO, GENERATION, LOCAL_API, ACCOUNT_AGENT, WEB_SETTINGS, SWITCH_PROVIDER };
enum ProviderKind { OPENAI, CLAUDE, CUSTOM, LOCAL_LLM, CODEX, CLAUDE_CODE, ANTIGRAVITY, KIND_COUNT };
enum Field { NO_FIELD, BASE, SECRET, MANUAL };
enum ApiControl { API_TOGGLE, API_COPY_URL, API_REVEAL_KEY };
enum Operation { IDLE, STATUS, ACCOUNT_STATUS, ACCOUNT_INSTALL, ACCOUNT_REMOVE, LIST, SAVE, ACTIVATE, INSTALL_LOCAL, CACHE_ROUTING, HARNESS,
                 RUNTIME_STATUS, INFERENCE_BUDGET, STRATA_ON, STRATA_OFF, GENERATE_MODEL, WEB_STATUS, WEB_CHANGE, REMOVE_MODEL, API_STATUS, API_ON, API_OFF, API_KEY };
enum { ROWS = 4, TOP = 68, PITCH = 38, GROUP_TITLE_HEIGHT = 21,
       LOCAL_TOP = 116, LOCAL_LIMIT = 16 };
struct LocalChoice {
  char id[48], alias[64];
  uint64_t bytes;
  unsigned ram_mib;
  bool installed;
};
static enum Page page;
static enum Field field;
static enum Operation op;
static const char *const kinds[KIND_COUNT] = {"openai", "claude", "custom",
                                              "local","codex","claudecode","antigravity"};
// 圖片引擎與文字供應商可同時啟用，不加入憑證索引。
enum { IMAGE_CHOICE = KIND_COUNT };
static const int visual_order[]={CODEX,CLAUDE_CODE,ANTIGRAVITY,OPENAI,CLAUDE,CUSTOM,LOCAL_LLM,IMAGE_CHOICE};
static bool account_kind(int i) { return i>=CODEX && i<=ANTIGRAVITY; }
static unsigned agent_state[KIND_COUNT];
static bool agent_managed[KIND_COUNT], agent_confirm, agent_cancelled;
static bool agent_busy(void) { return op==ACCOUNT_INSTALL || op==ACCOUNT_REMOVE; }
static const struct { const char *id, *label; } image_choices[] = {
    {"image", "Qwen-Image 2.1 Turbo"}, {"z-image", "Z-Image Turbo"},
    {"qwen-edit", "Qwen-Image-Edit 2511 · Uncensored"},
    {"chroma", "UnCanny Chroma 1.3 Flash"},
    {"ernie", "ERNIE-Image-Turbo · Unfiltered Q8"}
};
enum { IMAGE_COUNT = sizeof image_choices / sizeof image_choices[0] };
static int image_index;
static bool model_confirm,confirm_delete;
static unsigned generation_state(int index);
static unsigned image_state(int index) { return generation_state(2 * (index + 1)); }
static bool image_supported(void) {
  return !access("/usr/local/sbin/agenticos-install-image", X_OK) &&
         (!access("/dev/nvidiactl", F_OK) || !access("/dev/kfd", F_OK));
}
static int choice_focus = -1;
static char base[2048], key[4097], model[256], current[512], line[768];
static size_t used, count, capacity, offset;
static char **models;
static struct LocalChoice local_models[LOCAL_LIMIT];
static char saved_local[48];
static char runtime_device[16];
static unsigned runtime_state;
static unsigned runtime_pid;
static unsigned budget_cache, budget_threads;
static const struct { const char *state; unsigned caption; } image_limits[] = {
  {"available",0}, {"pressure",T_local_ai_image_pressure},
  {"reserve",T_local_ai_image_reserve}, {"unknown",T_local_ai_image_unknown}
};
static int offload_state = -1;
static enum Page budget_parent = LOCAL_AI;
static uint64_t image_limit;
static char pool_free[11], pool_total[11], pool_models[196];
static bool pool_busy;
static struct PoolInfo {
  char controller[10], device[12];
  unsigned seconds;
  bool estimated;
} pool_info;
static char launch_values[3][11];
static uint64_t runtime_start;
static int local_count, local_index, local_offset;
static pid_t worker;
static int channel = -1, kind = -1, active_kind = -1;
static unsigned retained;
static char cache_endpoint[65];
static bool cache_routing, free_hand;
static bool strata_focus;
static int gen_index;
static const char *gen_action;
static const char *generation_key(int row);
static bool local_api_focus, api_ready, api_enabled, api_listening;
static enum ApiControl api_control;
static char api_url[64], api_key[65];
struct ApiLoad {
  bool valid, busy;
  char counts[4][21], duration[21], http[4];
};
static struct ApiLoad api_load;
static bool live, manual, invalid_line, remove_current;
static bool first_boot;
#define CHAT_CONTROL "/usr/local/sbin/agenticos-chat-web"
static bool web_available, web_enabled[2], web_running[2], web_failed;
static unsigned web_seen;
static int web_target, web_setting;
static char web_url[2][160];
static const char *web_action;
static const char *const web_protocol[] = {"http", "https"};
static unsigned error;
static unsigned phase;
static int percent;
static void wipe(void *ptr, size_t n) {
  volatile unsigned char *p = ptr;
  while (n--)
    *p++ = 0;
}
static void clear_models(void) {
  for (size_t i = 0; i < count; i++)
    free(models[i]);
  free(models);
  models = NULL;
  count = capacity = offset = 0;
  model[0] = 0;
  manual = false;
}
static void stop_worker(void) {
  if (channel >= 0) {
    close(channel);
    channel = -1;
  }
  if (worker > 0) {
    kill(worker, SIGKILL);
    while (waitpid(worker, NULL, 0) < 0 && errno == EINTR) {
    }
    worker = 0;
  }
  op = IDLE;
  used = 0;
  invalid_line = false;
}
static void reset(void) {
  stop_worker();
  wipe(key, sizeof key);
  wipe(api_key, sizeof api_key);
  wipe(line, sizeof line);
  clear_models();
  base[0] = current[0] = 0;
  saved_local[0] = 0;
  runtime_device[0] = 0;
  runtime_state = T_local_ai_inference_unknown;
  runtime_pid = 0;
  local_count = local_index = local_offset = 0;
  kind = choice_focus = active_kind = -1;
  retained = 0;
  cache_endpoint[0] = 0;
  cache_routing = free_hand = false;
  strata_focus = false;
  local_api_focus = api_ready = api_enabled = api_listening = false;
  api_control = API_TOGGLE;
  api_url[0] = 0;
  remove_current = false;
  field = NO_FIELD;
  page = CHOOSE;
  error = 0;
  first_boot = false;
  agent_confirm=model_confirm=confirm_delete=false;
  web_available = web_failed = false;
  web_seen = 0;
  phase = 0;
  percent = -1;
}
bool provider_close(void) {
  if (agent_busy() || op==REMOVE_MODEL || op == INSTALL_LOCAL || op == SAVE || op == ACTIVATE || op == HARNESS || op == CACHE_ROUTING ||
      op == STRATA_ON || op == STRATA_OFF || op == GENERATE_MODEL || op == WEB_CHANGE || op == API_ON || op == API_OFF)
    return false;
  if (first_boot)
    unlink(LOCAL_AI_OFFER);
  reset();
  return true;
}
static bool transmit(int fd, const char *s) {
  size_t n = strlen(s);
  while (n) {
    ssize_t wrote = send(fd, s, n, MSG_NOSIGNAL);
    if (wrote < 0 && errno == EINTR)
      continue;
    if (wrote <= 0)
      return false;
    s += wrote;
    n -= (size_t)wrote;
  }
  return send(fd, "\n", 1, MSG_NOSIGNAL) == 1;
}
static void start(enum Operation task) {
  stop_worker();
  field = NO_FIELD;
  error = 0;
  if (task == RUNTIME_STATUS) runtime_pid = 0;
  if (task == INFERENCE_BUDGET) {
    budget_cache = budget_threads = 0;
    offload_state = -1;
    pool_free[0]=pool_total[0]=pool_models[0]=0;
    pool_busy=false;
    pool_info=(struct PoolInfo){0};
    memset(launch_values,0,sizeof launch_values);
  }
  if (task==ACCOUNT_INSTALL) agent_cancelled=false;
  if (task==ACCOUNT_STATUS) {
    memset(agent_state,0,sizeof agent_state);
    memset(agent_managed,0,sizeof agent_managed);
  }
  if (task == WEB_STATUS) web_seen = 0;
  if (task != WEB_STATUS && task != WEB_CHANGE && task != STATUS && task != HARNESS && task != CACHE_ROUTING && (kind < 0 || kind >= KIND_COUNT))
    return;
  const char *source = active_kind >= 0 ? kinds[active_kind] : "";
  const char *disposition = remove_current ? "remove" : "keep";
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) < 0) {
    error = T_provider_failed;
    return;
  }
  pid_t pid = fork();
  if (pid == 0) {
    close(pair[0]);
    if (dup2(pair[1], STDIN_FILENO) < 0 || dup2(pair[1], STDOUT_FILENO) < 0)
      _exit(127);
    close(pair[1]);
    if (task == STRATA_ON || task == STRATA_OFF || task == GENERATE_MODEL) {
      int sink = open("/dev/null", O_WRONLY);
      if (sink >= 0) { dup2(sink, STDOUT_FILENO); close(sink); }
      if (task == GENERATE_MODEL) {
        execl("/usr/local/sbin/agenticos-strata-community","agenticos-strata-community",
              generation_key(gen_index/2),gen_action,(char *)NULL);
        _exit(127);
      }
      execl("/usr/local/sbin/agenticos-strata", "agenticos-strata",
            task == STRATA_ON ? "on" : "off", (char *)NULL);
      _exit(127);
    }
    if (task == INFERENCE_BUDGET) {
      setenv("AGENTICOS_BUDGET_CAPACITY","1",1);
      setenv("AGENTICOS_BUDGET_RESOURCES","1",1);
      execl("/opt/agenticos/agenticos","agenticos","--local-ai-status","--budget-ui","--image",(char *)NULL);
      _exit(127);
    }
    if (task == WEB_STATUS || task == WEB_CHANGE) {
      if (task == WEB_STATUS)
        execl(CHAT_CONTROL, "agenticos-chat-web", "status", (char *)NULL);
      else
        execl(CHAT_CONTROL, "agenticos-chat-web", web_protocol[web_target],
              web_action, (char *)NULL);
      _exit(127);
    }
    if (task==REMOVE_MODEL) {
      bool image=page==LOCAL_IMAGES;
      execl("/opt/agenticos/agenticos","agenticos","--provider-setup","remove-model","installed",
            image ? "image" : "chat",image ? image_choices[image_index].id : local_models[local_index].id,
            (char *)NULL);
      _exit(127);
    }
    if (task >= API_STATUS) {
      const char *action = task == API_ON ? "on" : task == API_OFF ? "off" :
                           task == API_KEY ? "key" : "status";
      execl("/opt/agenticos/agenticos", "agenticos", "--local-ai-api", action,
            "--ui", (char *)NULL);
      _exit(127);
    }
    if (task == HARNESS) {
      execl("/opt/agenticos/agenticos", "agenticos", "--provider-setup", "harness",
            "installed", free_hand ? "standard" : "free-hand", (char *)NULL);
      _exit(127);
    }
    if (task == CACHE_ROUTING) {
      execl("/opt/agenticos/agenticos", "agenticos", "--provider-setup",
            "cache-routing", live ? "live" : "installed",
            cache_routing ? "off" : "on", cache_endpoint, (char *)NULL);
      _exit(127);
    }
    if (task == INSTALL_LOCAL && page == LOCAL_IMAGES) {
      execl("/usr/local/sbin/agenticos-install-image", "agenticos-install-image",
            "--activate", image_choices[image_index].id, (char *)NULL);
      _exit(127);
    }
    if (task == INSTALL_LOCAL) {
      const struct LocalChoice *choice=&local_models[local_index];
      const char *helper="/usr/local/libexec/agenticos-local-ai";
      if (choice->installed)
        execl(helper,"agenticos-local-ai","installed","--existing",choice->id,source,disposition,(char *)NULL);
      else
        execl(helper,"agenticos-local-ai","installed",choice->id,source,disposition,(char *)NULL);
      _exit(127);
    }
    const char *action = task == ACCOUNT_STATUS ? "account-list" :
                         task == ACCOUNT_INSTALL ? "account-install" :
                         task == ACCOUNT_REMOVE ? "account-remove" : task == LIST ? "models" : task == SAVE ? "save-switch" :
                         task == ACTIVATE ? "activate" :
                         task == RUNTIME_STATUS ? "local-runtime-status" : "inventory";
    execl("/opt/agenticos/agenticos", "agenticos", "--provider-setup", action,
          live ? "live" : "installed", (char *)NULL);
    _exit(127);
  }
  close(pair[1]);
  if (pid < 0) {
    close(pair[0]);
    error = T_provider_failed;
    return;
  }
  worker = pid;
  channel = pair[0];
  op = task;
  bool ok = true;
  if (task == LIST || task == SAVE)
    ok = transmit(channel, kinds[kind]) && transmit(channel, base) &&
         transmit(channel, key) && transmit(channel, model);
  if (task == ACTIVATE || task == ACCOUNT_INSTALL || task==ACCOUNT_REMOVE) ok = transmit(channel, kinds[kind]);
  if (ok && (task == SAVE || task == ACTIVATE))
    ok = transmit(channel, source) && transmit(channel, disposition);
  if (!ok) {
    stop_worker();
    error = T_provider_failed;
    return;
  }
  shutdown(channel, SHUT_WR);
  fcntl(channel, F_SETFL, O_NONBLOCK);
}
void provider_open(bool installer) {
  if (agent_busy() || op==REMOVE_MODEL || op == ACTIVATE || op == INSTALL_LOCAL || op == GENERATE_MODEL)
    return;
  reset();
  live = installer;
  web_available = !live && access(CHAT_CONTROL, X_OK) == 0;
  start(STATUS);
}
static void provider_inventory(char *record) {
  char *part = strchr(record, '\t');
  if (!part) return;
  *part++ = 0;
  if (!strcmp(record, "local-runtime")) {
    runtime_pid = 0;
    char state[8], backend[8], device[16], alias[64], extra;
    if (sscanf(part, "%7[a-z]\t%7[a-z-]\t%15[A-Za-z0-9-]\t%63[A-Za-z0-9.-]%c",
               state, backend, device, alias, &extra) != 4)
      return;
    runtime_state = !strcmp(state, "ready") ? T_local_ai_inference_ready :
                    !strcmp(state, "unready") ? T_local_ai_inference_unready :
                    T_local_ai_inference_unknown;
    runtime_device[0] = 0;
    if (runtime_state != T_local_ai_inference_unknown)
      snprintf(runtime_device, sizeof runtime_device, "%s",
               !strcmp(backend,"cpu") ? "CPU" : device);
    return;
  }
  if (!strcmp(record, "local-process")) {
    runtime_pid = 0;
    if (runtime_state == T_local_ai_inference_unknown || *part < '0' || *part > '9') return;
    char *end;
    errno = 0;
    unsigned long pid = strtoul(part,&end,10);
    if (*end != '\t' || !pid || pid > INT_MAX || errno == ERANGE) return;
    part = end+1;
    if (*part < '0' || *part > '9') return;
    errno = 0;
    uintmax_t ticks = strtoumax(part,&end,10);
    if (*end || ticks > UINT64_MAX || errno == ERANGE) return;
    runtime_pid = (unsigned)pid;
    runtime_start = (uint64_t)ticks;
    return;
  }
  if (op == RUNTIME_STATUS) return;
  if (!strcmp(record, "harness")) {
    free_hand = !strcmp(part,"free-hand");
    return;
  }
  if (!strcmp(record, "cache-routing")) {
    if (strlen(part) == 66 && (part[0] == '0' || part[0] == '1') &&
        part[1] == '\t' && strspn(part+2, "0123456789abcdef") == 64) {
      memcpy(cache_endpoint, part+2, sizeof cache_endpoint);
      cache_routing = part[0] == '1';
    }
    return;
  }
  if (!strcmp(record, "local-selected")) {
    snprintf(saved_local, sizeof saved_local, "%s", part);
    return;
  }
  if (!strcmp(record, "local-installed")) {
    for (int i=0;i<local_count;i++)
      if (!strcmp(local_models[i].id,part)) local_models[i].installed=true;
    return;
  }
  if (!strcmp(record, "local-model")) {
    if (local_count >= LOCAL_LIMIT) return;
    struct LocalChoice choice = {0};
    char extra;
    if (sscanf(part, "%47[a-z0-9.-]\t%63[A-Za-z0-9.-]\t%" SCNu64 "\t%u%c",
               choice.id, choice.alias, &choice.bytes, &choice.ram_mib, &extra) != 4 ||
        !choice.bytes || !choice.ram_mib)
      return;
    if (!strcmp(saved_local, choice.id)) {
      local_index = local_count;
      local_offset = local_index / ROWS * ROWS;
    }
    local_models[local_count++] = choice;
    return;
  }
  char *caption = strchr(part, '\t');
  if (caption) *caption++ = 0;
  for (int i = 0; i < KIND_COUNT; ++i) {
    if (strcmp(part, kinds[i])) continue;
    if (!strcmp(record, "active") && caption) {
      active_kind = i;
      const char *separator = i==LOCAL_LLM ? strstr(caption," · ") : NULL;
      if (separator)
        snprintf(current,sizeof current,"%s%s",tr(T_provider_local_llm),separator);
      else
        snprintf(current,sizeof current,"%s",caption);
    } else if (!strcmp(record, "retained") && !caption) {
      retained |= 1u << i;
    }
    break;
  }
}
// 每次只接受一份完整快照，短橫線表示尚未取得耗時或上游狀態。
static struct ApiLoad read_api_load(char *record) {
  struct ApiLoad sample={0};
  if ((record[0]!='0' && record[0]!='1') || record[1]!='\t') return sample;
  sample.busy=record[0]=='1';
  char *field=record+2;
  for (int i=0;i<6;i++) {
    char *sep=strchr(field,'\t');
    if ((sep!=NULL)!=(i<5)) return sample;
    if (sep) *sep=0;
    if (i<4 || strcmp(field,"-")) {
      size_t n=strlen(field);
      if (!n || n>20 || strspn(field,"0123456789")!=n) return sample;
      errno=0;
      uintmax_t value=strtoumax(field,NULL,10);
      if (errno || (i==5 && (n!=3 || value<100))) return sample;
      strcpy(i<4 ? sample.counts[i] : i==4 ? sample.duration : sample.http,field);
    }
    if (sep) field=sep+1;
  }
  sample.valid=true;
  return sample;
}
static void result_line(void) {
  line[used] = 0;
  if (op==REMOVE_MODEL) {
    if (!strcmp(line,"in-use")) error=T_local_model_in_use;
    else if (!strcmp(line,"busy")) error=T_local_model_busy;
    return;
  }
  if (op == WEB_CHANGE) return;
  if (op == WEB_STATUS) {
    char protocol[6], enabled[6], running[6], extra;
    if (strlen(line) != used ||
        sscanf(line,"%5[a-z]://%*s enabled=%5[a-z] running=%5[a-z]%c",
               protocol, enabled, running, &extra) != 3 ||
        (strcmp(protocol,"http") && strcmp(protocol,"https")) ||
        (strcmp(enabled,"true") && strcmp(enabled,"false")) ||
        (strcmp(running,"true") && strcmp(running,"false"))) {
      error = T_web_switch_error;
      return;
    }
    int i = !strcmp(protocol,"https");
    if (web_seen & (1u << i)) error = T_web_switch_error;
    size_t length=strcspn(line," ");
    if (length>=sizeof web_url[i]) { error=T_web_switch_error; return; }
    memcpy(web_url[i],line,length);
    web_url[i][length]=0;
    web_seen |= 1u << i;
    web_enabled[i] = !strcmp(enabled,"true");
    web_running[i] = !strcmp(running,"true");
    return;
  }
  if (op == INFERENCE_BUDGET) {
    if (budget_cache && offload_state<0 && !strncmp(line,"I ",2) && strlen(line)==used) {
      const char *name=line+2, *space=strchr(name,' ');
      if (space && space[1] && strspn(space+1,"0123456789")==strlen(space+1)) {
        errno=0;
        uintmax_t amount=strtoumax(space+1,NULL,10);
        for (size_t i=0;i<sizeof image_limits/sizeof *image_limits;i++) {
          const char *key=image_limits[i].state;
          if (errno!=ERANGE && amount<=UINT64_MAX && strlen(key)==(size_t)(space-name) &&
              !strncmp(name,key,space-name) && (amount>0)==(image_limits[i].caption==0)) {
            offload_state=(int)i;
            image_limit=(uint64_t)amount;
            return;
          }
        }
      }
      error=T_monitor_unavailable;
      return;
    }
    // 新版查詢會在容量之後補一行。不可將狀態未知當成閒置。
    if (pool_models[0] && !pool_info.controller[0] && !strncmp(line,"R ",2) && strlen(line)==used) {
      struct PoolInfo info={0};
      char seconds[11], state[5], estimate, extra;
      if (sscanf(line,"R %9[a-z-] %11[A-Za-z0-9-] %10[0-9-] %4[a-z-] %c%c",
                 info.controller,info.device,seconds,state,&estimate,&extra)!=5 ||
          (strcmp(info.controller,"strata") && strcmp(info.controller,"modelpool") && strcmp(info.controller,"-")) ||
          (strcmp(state,"busy") && strcmp(state,"idle") && strcmp(state,"-")) ||
          (!strcmp(info.controller,"-") != !strcmp(state,"-")) ||
          (estimate!='0' && (estimate!='1' || pool_free[0]=='-'))) {
        error=T_monitor_unavailable;
        return;
      }
      if (strcmp(info.device,"-")) {
        size_t prefix=!strncmp(info.device,"CUDA",4) ? 4 : !strncmp(info.device,"HIP",3) ? 3 :
                      !strncmp(info.device,"Vulkan",6) ? 6 : 0;
        const char *number=info.device+prefix;
        if (!prefix || !*number || strlen(number)>5 || strspn(number,"0123456789")!=strlen(number)) {
          error=T_monitor_unavailable;
          return;
        }
      }
      if (strcmp(seconds,"-")) {
        uintmax_t timeout=strtoumax(seconds,NULL,10);
        if (strspn(seconds,"0123456789")!=strlen(seconds) || !timeout || timeout>UINT32_MAX) {
          error=T_monitor_unavailable;
          return;
        }
        info.seconds=(unsigned)timeout;
      }
      pool_busy=!strcmp(state,"busy");
      info.estimated=estimate=='1';
      pool_info=info;
      return;
    }
    if (budget_cache && !strncmp(line,"P ",2) && strlen(line)==used &&
        !pool_busy && !pool_models[0]) {
      if (!strcmp(line,"P busy")) { pool_busy=true; return; }
      char *space=strchr(line+2,' ');
      if (!space || space==line+2 ||
          !space[1] || strlen(space+1)>=sizeof pool_models ||
          strspn(space+1,"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._ +")!=strlen(space+1)) {
        error=T_monitor_unavailable;
        return;
      }
      *space=0;
      char *total=strchr(line+2,'/');
      if (total) *total++=0;
      const char *free_mib=line+2;
      if ((total || strcmp(free_mib,"-")) &&
          (!*free_mib || strlen(free_mib)>=sizeof pool_free ||
           strspn(free_mib,"0123456789")!=strlen(free_mib) ||
           strtoumax(free_mib,NULL,10)>UINT32_MAX)) { error=T_monitor_unavailable; return; }
      pool_total[0]=0;
      if (total) {
        uintmax_t capacity=strtoumax(total,NULL,10);
        if (!capacity || capacity>UINT32_MAX || capacity<strtoumax(free_mib,NULL,10) ||
            strlen(total)>=sizeof pool_total || strspn(total,"0123456789")!=strlen(total)) {
          error=T_monitor_unavailable;
          return;
        }
        strcpy(pool_total,total);
      }
      strcpy(pool_free,line+2);
      strcpy(pool_models,space+1);
      return;
    }
    // 啟動參數缺漏用短橫線，保留快取容量設定為零的情況。
    char *fields[5], *next=line;
    if (budget_cache || strlen(line)!=used) { error=T_monitor_unavailable; return; }
    for (int i=0; i<5; i++) {
      fields[i]=next;
      char *sep=strchr(next,' ');
      if ((sep!=NULL)!=(i<4)) { error=T_monitor_unavailable; return; }
      if (sep) { *sep=0; next=sep+1; }
      if (i>=2 && !strcmp(fields[i],"-")) continue;
      if (!fields[i][0] || strlen(fields[i])>10 ||
          strspn(fields[i],"0123456789")!=strlen(fields[i]) ||
          strtoumax(fields[i],NULL,10)>UINT32_MAX) {
        error=T_monitor_unavailable;
        return;
      }
    }
    if (strcmp(fields[0],"128") && strcmp(fields[0],"1536")) {
      error=T_monitor_unavailable;
      return;
    }
    budget_cache=(unsigned)strtoul(fields[0],NULL,10);
    budget_threads=(unsigned)strtoul(fields[1],NULL,10);
    for (int i=0;i<3;i++)
      strcpy(launch_values[i],fields[i+2]);
    return;
  }
  if (op >= API_STATUS) {
    if (op == API_KEY && used == 66 && line[0] == 'K' && line[1] == '\t' &&
        strspn(line + 2, "0123456789abcdef") == 64) {
      memcpy(api_key, line + 2, sizeof api_key);
    } else if (op != API_KEY && used >= 8 && used - 8 < sizeof api_url &&
               line[0] == 'S' && line[1] == '\t' &&
               (line[2] == '0' || line[2] == '1') &&
               (line[4] == '0' || line[4] == '1') &&
               (line[6] == '0' || line[6] == '1') &&
               line[3] == '\t' && line[5] == '\t' && line[7] == '\t') {
      api_load=(struct ApiLoad){0};
      api_ready = line[2] == '1';
      api_enabled = line[4] == '1';
      api_listening = line[6] == '1';
      memcpy(api_url, line + 8, used - 7);
    } else if (op!=API_KEY && api_listening && used==strlen(line) && !strncmp(line,"L\t",2)) {
      api_load=read_api_load(line+2);
    } else {
      error = T_local_ai_api_failed;
    }
    wipe(line, sizeof line);
    return;
  }
  if (op == INSTALL_LOCAL) {
    local_ai_progress_parse(line, &phase, &percent);
    return;
  }
  if (op==ACCOUNT_INSTALL) {
    int n;
    if (sscanf(line,"download\t%d",&n)==1 && n>=0 && n<=100) percent=n;
    return;
  }
  if (op==ACCOUNT_STATUS) {
    char id[24],state[24],extra;
    int managed;
    if (sscanf(line,"client\t%23s\t%23s\t%d%c",id,state,&managed,&extra)!=3) {error=T_provider_failed;return;}
    for(int i=CODEX;i<=ANTIGRAVITY;i++) if(!strcmp(id,kinds[i])) {
      agent_state[i]=!strcmp(state,"signed-in") ? T_agent_signed_in :
        !strcmp(state,"signed-out") ? T_agent_signed_out :
        !strcmp(state,"missing") ? T_dev_missing :
        !strcmp(state,"key") ? T_agent_key_active : T_agent_login_unknown;
      agent_managed[i]=managed==1;
      desktop_invalidate();
      return;
    }
    error=T_provider_failed;
    return;
  }
  if (op == STATUS || op == RUNTIME_STATUS) provider_inventory(line);
  if (op != LIST)
    return;
  if (!strcmp(line, "!auth")) {
    error = T_provider_auth;
    return;
  }
  if (!strcmp(line, "!manual")) {
    manual = true;
    return;
  }
  if (line[0] != '+' || used < 2 || used > 256) {
    error = T_provider_failed;
    return;
  }
  if (count == capacity) {
    size_t n = capacity ? capacity * 2 : 32;
    if (n > 8192) {
      error = T_provider_failed;
      return;
    }
    char **p = realloc(models, n * sizeof *models);
    if (!p) {
      error = T_provider_failed;
      return;
    }
    models = p;
    capacity = n;
  }
  char *id = strdup(line + 1);
  if (!id) {
    error = T_provider_failed;
    return;
  }
  models[count++] = id;
}
void provider_poll(void) {
  if (worker <= 0)
    return;
  char data[4096];
  ssize_t n;
  unsigned before = phase;
  int previous = percent;
  while ((n = read(channel, data, sizeof data)) > 0) {
    for (ssize_t i = 0; i < n; i++) {
      if (data[i] == '\n') {
        if (!invalid_line)
          result_line();
        else
          error = T_provider_failed;
        used = 0;
        invalid_line = false;
      } else if (used + 1 < sizeof line)
        line[used++] = data[i];
      else
        invalid_line = true;
    }
  }
  if (op == API_KEY) wipe(data, sizeof data);
  if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
    if (phase != before || percent != previous)
      desktop_invalidate();
    return;
  }
  int status = 0;
  pid_t child = waitpid(worker, &status, WNOHANG);
  if (!child || (child < 0 && errno == EINTR))
    return;
  enum Operation task = op;
  worker = 0;
  stop_worker();
  if (child < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    if (task==REMOVE_MODEL) { if (!error) error=T_local_model_failed; }
    else error = task >= API_STATUS ? T_local_ai_api_failed : T_provider_failed;
    if (task == API_KEY) wipe(api_key, sizeof api_key);
    if (task == RUNTIME_STATUS) {
      runtime_state = T_local_ai_inference_unknown;
      runtime_device[0] = 0;
      runtime_pid = 0;
    }
  }
  if (task==REMOVE_MODEL && !error) {
    if (page==LOCAL_AI) local_models[local_index].installed=false;
    phase=T_local_model_removed;
    send_frame('H',"provider-reload");
  }
  if (task==ACCOUNT_INSTALL || task==ACCOUNT_REMOVE) {
    bool cancelled=task==ACCOUNT_INSTALL && agent_cancelled;
    unsigned issue=cancelled ? 0 : task==ACCOUNT_INSTALL && error ? T_agent_install_fail : error;
    start(ACCOUNT_STATUS);
    if (issue) error=issue;
  }
  if (task==ACCOUNT_STATUS)
    for(int i=CODEX;i<=ANTIGRAVITY;i++) if(!agent_state[i]) agent_state[i]=T_agent_login_unknown;
  if (task == WEB_STATUS && (error || web_seen != 3)) {
    web_seen = 0;
    error = T_web_switch_error;
  }
  if (task == WEB_CHANGE || (task == STATUS && web_available && !error)) {
    web_failed = error != 0;
    start(WEB_STATUS);
  }
  if (task == INFERENCE_BUDGET && (error || !budget_cache)) {
    budget_cache = budget_threads = 0;
    offload_state = -1;
    pool_free[0]=pool_total[0]=pool_models[0]=0;
    pool_busy=false;
    pool_info=(struct PoolInfo){0};
    error = T_monitor_unavailable;
  }
  if (task == LIST && !error && (count || manual))
    page = MODEL;
  if (task == INSTALL_LOCAL) {
    if (!error) {
      phase = T_local_ai_ready;
      if (page==LOCAL_AI && local_count) {
        local_models[local_index].installed=true;
        snprintf(saved_local,sizeof saved_local,"%s",local_models[local_index].id);
        active_kind=LOCAL_LLM;
        remove_current=false;
      }
    }
    else if (phase != T_local_ai_disk && phase != T_image_install_device) phase = T_local_ai_failed;
    percent = error ? -1 : 100;
    if (!error)
      send_frame('H', "provider-reload");
    error = 0;
  } else if (task == HARNESS && !error) {
    free_hand = !free_hand;
    send_frame('H',"harness-reload");
  } else if (task == CACHE_ROUTING && !error) {
    cache_routing = !cache_routing;
    if (!live) send_frame('H', "provider-reload");
  } else if ((task == SAVE || task == ACTIVATE) && !error) {
    if (!live)
      send_frame('H', "provider-reload");
    if (!live && task == ACTIVATE && page == CHOOSE) {
      // 切換成功才重讀設定，保留選擇器，讓桌面與勾選狀態一起更新。
      bool first = first_boot;
      provider_open(false);
      first_boot = first;
    } else {
      bool reveal=!live && task==ACTIVATE && account_kind(kind);
      window_close(WIN_PROVIDER);
      if (reveal) {
        desktop_set_mode(HOME_AGENT);
        windows_reveal_conversation();
      }
    }
  }
  desktop_invalidate();
}
bool provider_editing(void) { return field != NO_FIELD; }
static bool api_url_available(void) {
  return api_listening && api_url[0];
}
// 只用於 result_line 已限制字元的名稱，欄位缺值保留為 JSON null。
static const char *pool_name_json(char *buf,size_t size,const char *name) {
  if (!strcmp(name,"-")) return "null";
  snprintf(buf,size,"\"%s\"",name);
  return buf;
}
const char *provider_copy_text(void) {
  if (page == INFERENCE_INFO) {
    if (op != IDLE || error || !budget_cache) return NULL;
    static char json[768];
    char threads[24];
    snprintf(threads,sizeof threads,"%u",budget_threads);
    if (offload_state>=0)
      snprintf(json,sizeof json,"{\"cache_ram_mib\":%u,\"threads\":%s,\"image_offload_state\":\"%s\",\"image_offload_limit_mib\":%" PRIu64 "}",
               budget_cache,budget_threads ? threads : "null",image_limits[offload_state].state,image_limit);
    else
      snprintf(json,sizeof json,"{\"cache_ram_mib\":%u,\"threads\":%s}",
               budget_cache,budget_threads ? threads : "null");
    if (pool_info.controller[0]) {
      char free_mib[12]="null", total_mib[12]="null", seconds[12]="null";
      if (pool_free[0]!='-') snprintf(free_mib,sizeof free_mib,"%u",(unsigned)strtoumax(pool_free,NULL,10));
      if (pool_total[0]) snprintf(total_mib,sizeof total_mib,"%u",(unsigned)strtoumax(pool_total,NULL,10));
      if (pool_info.seconds) snprintf(seconds,sizeof seconds,"%u",pool_info.seconds);
      size_t n=strlen(json)-1;
      bool available=strcmp(pool_info.controller,"-")!=0;
      char controller[sizeof pool_info.controller+2], device[sizeof pool_info.device+2], models[sizeof pool_models+2];
      int wrote=snprintf(json+n,sizeof json-n,
        ",\"free_mib\":%s,\"total_mib\":%s,\"estimated\":%s,\"idle_unload_seconds\":%s,"
        "\"available\":%s,\"busy\":%s,\"controller\":%s,\"device\":%s,\"resident_models\":%s}",
        free_mib,total_mib,pool_info.estimated?"true":"false",seconds,
        available?"true":"false",!available?"null":pool_busy?"true":"false",
        pool_name_json(controller,sizeof controller,pool_info.controller),
        pool_name_json(device,sizeof device,pool_info.device),
        pool_name_json(models,sizeof models,pool_models));
      if (wrote<0 || (size_t)wrote>=sizeof json-n) return NULL;
    }
    return json;
  }
  if (page == LOCAL_API && api_control == API_COPY_URL && api_url_available())
    return api_url;
  return field == BASE ? base : field == MANUAL ? model : NULL;
}
void provider_end_edit(void) {
  field = NO_FIELD;
  desktop_invalidate();
}
const char *provider_caption(void) {
  return tr(field == SECRET   ? T_provider_key
            : field == MANUAL ? T_provider_model
                              : T_provider_base);
}
void provider_character(char c) {
  if (field == NO_FIELD || op != IDLE)
    return;
  char *s = field == SECRET ? key : field == BASE ? base : model;
  size_t cap = field == SECRET ? sizeof key
               : field == BASE ? sizeof base
                               : sizeof model;
  size_t n = strlen(s);
  if (c == '\b' && n)
    s[n - 1] = 0;
  else if (c > 32 && c < 127 && n + 1 < cap) {
    s[n] = c;
    s[n + 1] = 0;
  }
  if (field != MANUAL)
    clear_models();
  error = 0;
  desktop_invalidate();
}
static const char *kind_label(int i) {
  switch (i) {
  case CODEX: return "OpenAI Codex";
  case CLAUDE_CODE: return "Claude Code";
  case ANTIGRAVITY: return "Google Antigravity";
  case OPENAI:
    return "OpenAI";
  case CLAUDE:
    return "Claude";
  case CUSTOM:
    return tr(T_provider_custom);
  case LOCAL_LLM:
    return tr(T_provider_local_llm);
  case IMAGE_CHOICE:
    return tr(T_provider_local_images);
  default:
    return "";
  }
}
static int body_y(int y) { return y+(live?SETUP_HEADER_END:0); }
static int local_header(int h) { return h>=560 ? 44 : h>=460 ? 32 : 24; }
static int local_row(int h) { return h>=560 ? 60 : h>=460 ? 46 : 32; }
static int group_gap(int h) { return h>=560 ? 52 : h>=460 ? 36 : h<340 ? 22 : 30; }
static int header_height(int h) { return h>=560 ? 92 : h>=460 ? 68 : 50; }
static int choice_height(int h) {
  if (!live) {
    int extra=local_header(h)+2*local_row(h);
    int height=(h-46-header_height(h)-3*group_gap(h)-extra-(h>=560 ? 20 : 8))/2;
    return height>64 ? 64 : height<24 ? 24 : height;
  }
  int height=(h-46-40-body_y(46)-14)/3;
  return height<45 ? 45 : height>66 ? 66 : height;
}
static int choice_y(int i,int h) {
  if (live) return body_y(46+i*(choice_height(h)+7));
  int group=account_kind(i) ? 0 : i<LOCAL_LLM ? 1 : 2;
  int y=header_height(h)+group_gap(h)+group*(choice_height(h)+group_gap(h));
  return group==2 ? y+local_header(h)+(i==IMAGE_CHOICE ? local_row(h) : 0) : y;
}
static struct ControlRect choice_box(int i,int w,int h) {
  if (live) return (struct ControlRect){20,choice_y(i,h),w-40,choice_height(h)};
  int count=i==IMAGE_CHOICE || i==LOCAL_LLM ? 2 : 3;
  int index=account_kind(i) ? i-CODEX : count==2 ? 0 : i;
  int gap=w>=700 ? 14 : 6;
  int width=(w-40-gap*(count-1))/count;
  if (count==2 && !web_available) width=w-40;
  return (struct ControlRect){20+index*(width+gap),choice_y(i,h),width,count==2 ? local_row(h) : choice_height(h)};
}
static struct ControlRect account_refresh(int w) {
  return (struct ControlRect){w-68,64,40,36};
}
static struct ControlRect web_box(int i,int w,int h) {
  struct ControlRect b=choice_box(i ? IMAGE_CHOICE : LOCAL_LLM,w,h);
  b.x=w-20-b.w;
  return b;
}
static const char *const feature_paths[]={"/etc/agenticos-local-chat.disabled","/etc/agenticos-local-images.disabled"};
static bool feature_installed(int i) {
  return i ? !access("/opt/agenticos/local-ai/image/current/ready",F_OK) ||
             !access("/opt/agenticos/local-ai/image/edit/ready",F_OK) :
             !access("/var/lib/agenticos-local-ai/model-id",F_OK);
}
static bool feature_enabled(int i) {
  return feature_installed(i) && access(feature_paths[i],F_OK)!=0 && errno==ENOENT;
}
static unsigned web_state(int i);
#include "provider-cards.h"
static unsigned web_state(int i) {
  if (web_enabled[i] != web_running[i])
    return web_enabled[i] ? T_web_start_only : T_web_running_only;
  return web_running[i] ? T_proc_running : T_alarm_off;
}
static void web_toggle(int i) {
  if (!web_available || live || page != CHOOSE || op != IDLE || web_seen != 3) return;
  choice_focus = KIND_COUNT + 1 + i;
  web_target = i;
  web_action=web_enabled[i] || web_running[i] ? "off" : "on";
  start(WEB_CHANGE);
}
static struct ControlRect protocol_control(int w,int i) {
  return (struct ControlRect){24,112+52*i,w-48,40};
}
static void protocol_change(int i) {
  if (op!=IDLE || web_seen!=3 || page!=WEB_SETTINGS) return;
  web_setting=i;
  web_action=i ? (web_enabled[web_target] ? "disable" : "enable") :
                 (web_running[web_target] ? "stop" : "start");
  start(WEB_CHANGE);
}
static void protocol_open(int i) {
  web_target=i;
  web_setting=0;
  choice_focus=KIND_COUNT+1+i;
  page=WEB_SETTINGS;
  error=0;
}
static void enter_provider(void) {
  if (account_kind(kind)) {
    page=ACCOUNT_AGENT;
    error=0;
    agent_confirm=false;
    start(ACCOUNT_STATUS);
    return;
  }
  page = kind == LOCAL_LLM ? LOCAL_AI : CREDENTIALS;
  strata_focus = local_api_focus = false;
  error = 0;
  phase = 0;
  percent = -1;
}
static bool can_edit_active(void) {
  return !live && page==CHOOSE && active_kind>=0 && active_kind!=LOCAL_LLM;
}
static struct ControlRect active_settings(int h) {
  return (struct ControlRect){16,h-43,30,30};
}
static void edit_active(void) {
  kind = choice_focus = active_kind;
  remove_current = false;
  enter_provider();
}
static void choose(int i) {
  if (i == IMAGE_CHOICE && !live) {
    choice_focus = i;
    kind = LOCAL_LLM;
    page = LOCAL_IMAGES;
    error = phase = 0;
    percent = -1;
    image_index = 0;
    for (int n=0;n<IMAGE_COUNT;n++)
      if (image_state(n)==T_gen_active) image_index=n;
    return;
  }
  remove_current = false;
  if (!live && i != LOCAL_LLM && i == active_kind) {
    choice_focus = -1;
    if (!feature_enabled(0)) {
      error = T_provider_need_local;
      return;
    }
    kind = LOCAL_LLM;
    start(ACTIVATE);
    return;
  }
  kind = choice_focus = i;
  if (!account_kind(i) && active_kind >= 0 && i != active_kind) {
    page = SWITCH_PROVIDER;
    error = 0;
  } else enter_provider();
}
static void choose_retention(bool remove) {
  remove_current = remove;
  if (!account_kind(kind) && kind != LOCAL_LLM && (retained & (1u << kind))) start(ACTIVATE);
  else enter_provider();
}
void provider_first_use(void) {
  provider_open(false);
  first_boot = true;
}
static void feature_toggle(int i) {
  if (live || page!=CHOOSE || op!=IDLE) return;
  choice_focus=i ? IMAGE_CHOICE : LOCAL_LLM;
  error=0;
  if (!feature_installed(i)) { choose(choice_focus); return; }
  if (feature_enabled(i)) {
    int fd=open(feature_paths[i],O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0644);
    if (fd<0) error=T_provider_failed;
    else close(fd);
  } else if (unlink(feature_paths[i])) error=T_provider_failed;
}
static int choice_count(void) { return live ? LOCAL_LLM : KIND_COUNT + 1; }
static bool cache_switch_visible(void) {
  return page == CHOOSE && active_kind == CUSTOM && cache_endpoint[0];
}
static int harness_index(void) {
  return choice_count() + (web_available ? 2 : 0) + (cache_switch_visible() ? 1 : 0);
}
static struct ControlRect harness_box(int w,int h,int mode) {
  int width = w >= 580 ? 116 : 94;
  struct ControlRect last=choice_box(ANTIGRAVITY,w,h);
  int right=last.x+last.w;
  return (struct ControlRect){right-width-(1-mode)*(width+4),header_height(h)/2-16,width,32};
}
static void harness_draw(int w,int h) {
  for (int i=0;i<2;i++) {
    struct ControlRect b=harness_box(w,h,i);
    bool selected=i==free_hand;
    control_face(b.x,b.y,b.w,b.h,selected);
    control_fit_caption(b,provider_harness_label(desktop_locale(),i!=0),selected ? ON_ACCENT : INK,15,true);
    if (choice_focus==harness_index()+i) rect(b.x+6,b.y+b.h+2,b.w-12,2,ACCENT);
  }
}
static struct ControlRect cache_switch_box(int w, int h) {
  int width = w - 212;
  if (width > 260) width = 260;
  return (struct ControlRect){w-196-width,h-46,width,36};
}
static void group_title(int first_choice, int w, int h, unsigned title) {
  int y = choice_y(first_choice,h) - GROUP_TITLE_HEIGHT;
  const char *text = tr(title);
  label(22, y, text, DIM, 1, w - 22);
  int x = 32 + text_width(text);
  if (x < w - 22)
    rect(x, y + 8, w - 22 - x, 1, LINE);
}
static void entry(int x, int y, int w, const char *title, const char *value,
                  enum Field f) {
  label(x, y, title, DIM, 1, x + w);
  bool focused = field == f && op == IDLE && window_focus() == WIN_PROVIDER;
  control_field(x, y + 22, w, 35, focused);
  input_draw_line(x + 10, y + 31, x + w - 8, value, NULL, focused);
}
static struct ControlRect navigation_button(int h);
#include "provider-agents.h"
static void primary_action(void);
static bool model_page(void);
static int model_index(void);
static unsigned model_state(int i);
static void model_answer(bool remove);
static bool primary(void) {
  return op == IDLE && !model_confirm &&
         ((page == ACCOUNT_AGENT && agent_ready(kind) && kind!=active_kind && !agent_confirm) ||
          (page == LOCAL_IMAGES && (phase == T_local_ai_ready || image_supported())) ||
          (page == LOCAL_AI && (local_count || phase == T_local_ai_ready)) ||
          (page == CREDENTIALS && key[0] && (kind != CUSTOM || base[0])) ||
          (page == MODEL && model[0]));
}
static void primary_action(void) {
  if (page==ACCOUNT_AGENT) { agent_action(kind,AGENT_SWITCH); return; }
  if (page == LOCAL_AI || page == LOCAL_IMAGES) {
    if (phase == T_local_ai_ready || model_state(model_index())==T_gen_active) {
      window_close(WIN_PROVIDER);
      return;
    }
    phase = model_state(model_index())==T_gen_select ? T_local_ai_reuse : T_local_ai_prepare;
    percent = -1;
    start(INSTALL_LOCAL);
    if (op != INSTALL_LOCAL) {
      phase = T_local_ai_failed;
      error = 0;
    }
  } else {
    if (page == CREDENTIALS)
      clear_models();
    start(page == MODEL ? SAVE : LIST);
  }
}
static unsigned navigation_label(void) {
  if (page != CHOOSE)
    return T_provider_back;
  return live || first_boot ? T_provider_later : T_cancel_action;
}
static struct ControlRect navigation_button(int h) {
  return (struct ControlRect){12,h-46,page == CHOOSE ? 140 : 40,36};
}
static struct ControlRect provider_navigation(int w,int h) {
  if (!live && page==CHOOSE) return (struct ControlRect){w-180,h-46,76,36};
  if (!live) return navigation_button(h);
  return page==CHOOSE ? (struct ControlRect){w-184,h-46,164,36} :
                       (struct ControlRect){w-283,h-46,115,36};
}
static bool navigation_visible(void) {
  return op != REMOVE_MODEL && op != SAVE && op != ACTIVATE && op != INSTALL_LOCAL && op != HARNESS && op != CACHE_ROUTING &&
         op != STRATA_ON && op != STRATA_OFF && op != GENERATE_MODEL && op != WEB_CHANGE && op != API_ON && op != API_OFF &&
         !((page == LOCAL_AI || page == LOCAL_IMAGES) && phase == T_local_ai_ready);
}
static void navigate_back(void) {
  if (agent_busy() || op==GENERATE_MODEL || op==REMOVE_MODEL) return;
  if (model_confirm) { model_answer(false); return; }
  if (page==ACCOUNT_AGENT && agent_confirm) { agent_confirm=false; desktop_invalidate(); return; }
  if (op == SAVE || op == ACTIVATE || op == INSTALL_LOCAL || op == HARNESS || op == CACHE_ROUTING ||
      op == WEB_CHANGE || op == API_ON || op == API_OFF)
    return;
  if (page == CHOOSE || ((page == LOCAL_AI || page == LOCAL_IMAGES) && phase == T_local_ai_ready)) {
    window_close(WIN_PROVIDER);
    return;
  }
  if (page == LOCAL_API || page == GENERATION || page == INFERENCE_INFO) {
    stop_worker();
    wipe(line, sizeof line);
    wipe(api_key, sizeof api_key);
    error = 0;
    page = page == INFERENCE_INFO ? budget_parent : LOCAL_AI;
    desktop_invalidate();
    return;
  }
  stop_worker();
  clear_models();
  field = NO_FIELD;
  error = 0;
  if (page == MODEL) {
    page = CREDENTIALS;
  } else {
    wipe(key, sizeof key);
    base[0] = 0;
    page = CHOOSE;
  }
  desktop_invalidate();
}
static struct ControlRect model_page_button(int w,bool next) {
  return (struct ControlRect){next ? w-60 : 20,body_y(TOP+ROWS*PITCH),40,36};
}
static bool strata_visible(void) {
  if (page != LOCAL_AI || live || !local_count || op == INSTALL_LOCAL ||
      access("/usr/local/sbin/agenticos-strata", X_OK) != 0) return false;
  const char *id = local_models[local_index].id;
  if (strcmp(id, "inkling-2-mini") && strcmp(id, "qwen4-35b-a3b")) return false;
  char active[48] = "";
  FILE *file = fopen("/var/lib/agenticos-local-ai/model-id", "r");
  if (!file) return false;
  bool match = fscanf(file, "%47s", active) == 1 && !strcmp(id, active);
  fclose(file);
  return match && (!access("/dev/nvidia-uvm", F_OK) || !access("/dev/kfd", F_OK));
}
static bool strata_enabled(void) {
  char path[128];
  snprintf(path, sizeof path, "/etc/agenticos-local-ai/engines/%s", local_models[local_index].id);
  return access(path, F_OK) == 0;
}
static struct ControlRect strata_switch(int w, int h) {
  int width = w - 222;
  if (width > 174) width = 174;
  return (struct ControlRect){60,h-46,width > 0 ? width : 0,36};
}
static bool api_entry_visible(void) {
  return page == LOCAL_AI && !live && op != INSTALL_LOCAL;
}
static struct ControlRect api_entry(int w) {
  int width = text_width(tr(T_local_ai_api_title)) + 44;
  return (struct ControlRect){w-width-20,13,width,36};
}
static bool budget_visible(void) {
  return api_entry_visible() || (page==LOCAL_IMAGES && !live && op!=INSTALL_LOCAL && phase!=T_local_ai_ready);
}
static struct ControlRect budget_entry(int w) {
  if (page==LOCAL_IMAGES) return (struct ControlRect){w-56,10,36,36};
  return (struct ControlRect){api_entry(w).x-44,13,36,36};
}
static struct ControlRect budget_refresh(int w) {
  return (struct ControlRect){w-56,14,36,36};
}
static struct ControlRect budget_copy(int w) {
  return (struct ControlRect){w-100,14,36,36};
}
static void budget_open(void) {
  budget_parent = page;
  page = INFERENCE_INFO;
  start(INFERENCE_BUDGET);
}
static int resource_draw(int w,int y,int footer) {
  int right=w-32, width=right-32;
  char amount[48], status[96], unload[96]="";
  const char *device=strcmp(pool_info.device,"-") ? pool_info.device : "";
  const char *state=pool_info.controller[0]=='-' ? "" : tr(pool_busy ? T_local_api_busy : T_proc_idle);
  const char *manual=pool_info.controller[0]=='-' ? tr(T_local_ai_no_manual) :
                     tr(!strcmp(pool_info.controller,"strata") ? T_local_ai_all_release : T_local_ai_model_release);
  const char *approx=pool_info.estimated ? "≈ " : "";
  if (pool_free[0]=='-') strcpy(amount,"—");
  else if (pool_total[0]) snprintf(amount,sizeof amount,"%s%s / %s MiB",approx,pool_free,pool_total);
  else snprintf(amount,sizeof amount,"%s%s MiB",approx,pool_free);
  snprintf(status,sizeof status,"%s%s%s",device,*device && *state ? " · " : "",state);
  if (pool_info.seconds) snprintf(unload,sizeof unload,tr(T_local_ai_idle_unload),pool_info.seconds);
  int height=footer-y<88 ? footer-y : 88;
  control_row(20,y,w-40,height,false);
  row_label(32,y,width/2-4,30,tr(pool_total[0] ? T_gpu_vram_capacity : T_gpu_vram_free),DIM,1,false);
  row_label(w/2,y,width/2,30,amount,INK,1,true);
  if (pool_total[0]) {
    unsigned long long free_mib=strtoumax(pool_free,NULL,10), total=strtoumax(pool_total,NULL,10);
    int fill=(int)(width*free_mib/total);
    rounded(32,y+30,width,4,2,TINT);
    if (fill) rounded(32,y+30,fill,4,fill<4 ? 0 : 2,ACCENT);
  }
  if (height>=62) {
    int split=right-text_width(manual);
    row_label(32,y+36,split-40,25,status,INK,1,false);
    row_label(split,y+36,right-split,25,manual,DIM,1,true);
  }
  if (height>=86) {
    int split=right-text_width(unload);
    if (strcmp(pool_models,"-"))
      setup_fit_line((struct ControlRect){32,y+60,split-40,25},pool_models,INK);
    if (*unload) row_label(split,y+60,right-split,25,unload,DIM,1,true);
  }
  return y+height+3;
}
static void budget_draw(int w, int footer) {
  label(22,23,tr(T_local_ai_budget),INK,1,budget_copy(w).x-6);
  if (op == INFERENCE_BUDGET) {
    linux_activity(w-48,22,ACCENT);
    return;
  }
  control_icon_action(budget_refresh(w),IC_RELOAD,T_hardware_refresh,false);
  if (!budget_cache || error) return;
  control_icon_action(budget_copy(w),IC_COPY,T_tool_log_field_copy,false);
  char cache[24], threads[24], actual_cache[24];
  snprintf(cache,sizeof cache,"%u MiB",budget_cache);
  snprintf(threads,sizeof threads,"%u",budget_threads);
  snprintf(actual_cache,sizeof actual_cache,"%s MiB",launch_values[0]);
  const char *cpu=budget_threads ? threads : tr(T_display_text_auto);
  const char *values[]={cache,cpu,cpu};
  const unsigned names[]={T_local_ai_budget_cache,T_proc_threads,T_local_ai_batch_threads};
  // 小視窗保留兩行資源狀態與外框內距。
  int pitch=pool_info.controller[0] && footer<340 ? 35 : 39;
  int row=pitch-3;
  int col=(w-64)/4;
  int right=w-32, mid=right-col-8;
  row_label(mid-col,51,col,26,tr(T_local_ai_recommended),DIM,1,true);
  row_label(right-col,51,col,26,tr(T_local_ai_launched),DIM,1,true);
  for (int i=0;i<3;i++) {
    const char *actual=launch_values[i][0]=='-' ? "—" : i ? launch_values[i] : actual_cache;
    int y=79+i*pitch;
    control_row(20,y,w-40,row,false);
    row_label(32,y,mid-col-40,row,tr(names[i]),DIM,1,false);
    row_label(mid-col,y,col,row,values[i],INK,1,true);
    row_label(right-col,y,col,row,actual,INK,1,true);
  }
  int y=79+3*pitch;
  if (offload_state>=0) {
    char amount[32];
    snprintf(amount,sizeof amount,"%" PRIu64 " MiB",image_limit);
    unsigned caption=image_limits[offload_state].caption;
    int split=w/2+8;
    control_row(20,y,w-40,row,false);
    row_label(32,y,split-40,row,tr(T_local_ai_image_limit),DIM,1,false);
    row_label(split,y,right-split,row,caption ? tr(caption) : amount,INK,1,true);
    y+=pitch;
  }
  if (pool_info.controller[0] && y+36<=footer-14) {
    y=resource_draw(w,y,footer-14);
  } else if ((pool_busy || pool_models[0]) && y+36<=footer) {
    char amount[32];
    int split=w/2;
    if (pool_total[0]) snprintf(amount,sizeof amount,"%s / %s MiB",pool_free,pool_total);
    else snprintf(amount,sizeof amount,"%s MiB",pool_free);
    control_row(20,y,w-40,36,false);
    row_label(32,y,split-40,36,tr(pool_total[0] ? T_gpu_vram_capacity : T_gpu_vram_free),DIM,1,false);
    row_label(split,y,right-split,36,pool_busy ? tr(T_busy) : pool_free[0]=='-' ? "—" : amount,INK,1,true);
    y+=39;
    if (pool_models[0] && strcmp(pool_models,"-") && y+30<=footer) {
      row_label(24,y,w-48,30,pool_models,INK,1,false);
      y+=30;
    }
  }
  int hint=y+5;
  if (hint<footer-12) wrap(22,hint,w-22,tr(T_local_ai_budget_hint),hint,footer-12,DIM);
}
static bool runtime_visible(void) {
  return page == LOCAL_AI && !phase && !error && op != INSTALL_LOCAL &&
         (saved_local[0] || runtime_device[0]);
}
static struct ControlRect runtime_refresh(void) {
  return (struct ControlRect){20,51,29,29};
}
static struct ControlRect runtime_gpu(void) {
  return (struct ControlRect){56,51,29,29};
}
static void open_runtime_gpu(void) {
  error = monitor_open_process_gpu(runtime_pid,runtime_start) ? 0 : T_monitor_unavailable;
}
static void runtime_draw(int w) {
  if (op == RUNTIME_STATUS) {
    linux_activity(24,55,ACCENT);
    label(58,58,tr(T_monitor_loading),DIM,1,w-22);
    return;
  }
  control_icon_action(runtime_refresh(),IC_RELOAD,T_hardware_refresh,false);
  if (runtime_pid)
    control_icon_action(runtime_gpu(),IC_DISPLAY,T_local_ai_inspect_gpu,false);
  char caption[120];
  snprintf(caption,sizeof caption,"%s%s%s",tr(runtime_state),
           runtime_device[0] ? "  ·  " : "",runtime_device);
  label(runtime_pid ? 94 : 58,58,caption,DIM,1,w-22);
}
static struct ControlRect api_switch(int w) {
  return (struct ControlRect){20,52,w-40,40};
}
static struct ControlRect api_copy_button(int w) {
  return control_quick_button(w-60,141);
}
static struct ControlRect api_key_button(int w) {
  return control_quick_button(w-60,182);
}
static void api_open(void) {
  strata_focus = false;
  page = LOCAL_API;
  local_api_focus = true;
  api_ready = api_enabled = api_listening = false;
  api_control = API_TOGGLE;
  api_url[0] = 0;
  start(API_STATUS);
}
static void api_toggle(void) {
  if (api_enabled || api_ready) {
    wipe(api_key, sizeof api_key);
    start(api_enabled ? API_OFF : API_ON);
  }
}
static void api_reveal(void) {
  if (api_key[0]) wipe(api_key, sizeof api_key);
  else if (api_listening) start(API_KEY);
}
static void api_activate_control(void) {
  switch (api_control) {
  case API_TOGGLE: api_toggle(); break;
  case API_COPY_URL: clipboard_copy(provider_copy_text()); break;
  case API_REVEAL_KEY: api_reveal(); break;
  }
}
static struct ControlRect api_refresh_button(int w) {
  return control_quick_button(w-60,11);
}
static void api_refresh(void) {
  wipe(api_key,sizeof api_key);
  api_control=API_TOGGLE;
  start(API_STATUS);
}
static void api_load_draw(int w,int footer) {
  if (footer<258 || error) return;
  if (!api_load.valid) {
    row_label(22,224,w-44,26,tr(T_monitor_unavailable),DIM,1,false);
    return;
  }
  char state[128],last[128]="";
  snprintf(state,sizeof state,"%s · %s",tr(T_local_api_sample),
           tr(api_load.busy ? T_local_api_busy : T_proc_idle));
  if (*api_load.duration)
    snprintf(last,sizeof last,"%s  %s ms%s%s",tr(T_local_api_last),api_load.duration,
             *api_load.http ? " · HTTP " : "",api_load.http);
  int split=w*43/100;
  rect(22,220,w-44,1,LINE);
  row_label(22,223,split-26,26,state,api_load.busy ? ACCENT : INK,1,false);
  row_label(split,223,w-split-22,26,last,DIM,1,false);
  if (footer<305) return;
  const unsigned titles[]={T_plan_done,T_tool_log_failed,T_local_api_cancelled,T_local_api_rejected};
  int cell=(w-44)/4;
  for (int i=0;i<4;i++) {
    int x=22+cell*i;
    row_label(x,252,cell-4,22,tr(titles[i]),DIM,1,false);
    row_label(x,274,cell-4,22,api_load.counts[i],INK,1,false);
  }
}
static void api_draw(int w,int footer) {
  label(22, 20, tr(T_local_ai_api_title), INK, 1, w - 60);
  bool focused = op == IDLE && window_focus() == WIN_PROVIDER;
  control_icon_action(api_refresh_button(w),IC_RELOAD,T_hardware_refresh,false);
  if (api_ready || api_enabled) {
    control_switch_row(api_switch(w), tr(T_local_ai_api_switch), api_enabled,
                       focused && api_control == API_TOGGLE);
  } else {
    struct ControlRect box = api_switch(w);
    int switch_x = box.w - 10 - CONTROL_SWITCH_WIDTH;
    control_card(box.x, box.y, box.w, box.h);
    row_label(box.x+10, box.y, switch_x-18, box.h, tr(T_local_ai_api_switch), DIM, 1, false);
    control_switch((struct ControlRect){box.x+switch_x,box.y,CONTROL_SWITCH_WIDTH,box.h},false,false);
  }
  if (op != IDLE) {
    linux_activity(w - 55, 20, ACCENT);
    return;
  }
  unsigned state = !api_ready && !api_enabled ? T_local_ai_api_install :
                   !api_enabled ? T_local_ai_api_off :
                   api_listening ? T_local_ai_api_on : T_local_ai_api_stopped;
  label(22, 105, tr(state), DIM, 1, w - 22);
  if (api_listening) {
    label(22, 137, tr(T_local_ai_api_base), DIM, 1, w - 68);
    label(22, 160, api_url[0] ? api_url : tr(T_local_ai_api_no_address), INK, 1, w - 68);
    if (api_url_available())
      control_icon_action(api_copy_button(w), IC_COPY, T_local_ai_api_copy_url,
                          focused && api_control == API_COPY_URL);
    row_label(22, 182, w - 88, 36, tr(T_provider_key), DIM, 1, false);
    control_icon_action(api_key_button(w), IC_VISIBILITY,
                        api_key[0] ? T_local_ai_api_hide_key : T_local_ai_api_show_key,
                        focused && api_control == API_REVEAL_KEY);
    if (api_key[0]) {
      char first[33];
      memcpy(first, api_key, 32);
      first[32] = 0;
      label(22, 223, first, INK, 1, w - 22);
      label(22, 245, api_key + 32, INK, 1, w - 22);
      wipe(first, sizeof first);
    } else api_load_draw(w,footer);
  }
}
// 原版文字模型沿用本地 AI 安裝清單，生圖與越獄版分開下載及啟用。
static const char *generation_key(int row) {
  if (row) return image_choices[row-1].id;
  return !strcmp(local_models[local_index].id,"inkling-2-mini") ? "inkling" : "qwen4";
}
static bool generation_visible(void) {
  return strata_visible() && !access("/usr/local/sbin/agenticos-strata-community",X_OK);
}
static struct ControlRect generation_entry(int w) {
  int right=budget_entry(w).x-8, width=text_width(tr(T_gen_models))+48;
  if (width>right-132) width=right-132;
  return (struct ControlRect){right-width,13,width,36};
}
static struct ControlRect generation_button(int w,int index) {
  int width = (w-44)/3;
  return (struct ControlRect){w-20-(2-index%2)*width,78+index/2*53,width-4,36};
}
static unsigned generation_state(int index) {
  int row = index/2;
  const char *key = generation_key(row);
  char path[256], name[32], digest[65];
  bool ready = !row, active = !row;
  if (row) {
    struct stat slot,current;
    snprintf(path,sizeof path,"/opt/agenticos/local-ai/image/%s/ready",key);
    ready = !stat(path,&slot);
    if (!stat(!strcmp(key,"qwen-edit") ? "/opt/agenticos/local-ai/image/edit/ready" : "/opt/agenticos/local-ai/image/current/ready",&current)) {
      active = ready && slot.st_dev==current.st_dev && slot.st_ino==current.st_ino;
      // 舊版安裝只有 current，尚未建立具名的 Qwen 連結。
      if (!ready && row==1 && access("/opt/agenticos/local-ai/image/z-image/ready",F_OK) &&
          access("/opt/agenticos/local-ai/image/chroma/ready",F_OK) &&
          access("/opt/agenticos/local-ai/image/ernie/ready",F_OK))
        ready=active=true;
    }
  }
  snprintf(path,sizeof path,"/etc/agenticos-local-ai/strata-community/%s",key);
  bool alt = !access(path,F_OK);
  if (index%2) {
    bool found = false;
    FILE *f=fopen("/usr/local/libexec/local-ai-strata-models.txt","r");
    if (f) {
      char record[768];
      while (fgets(record,sizeof record,f)) {
        if (sscanf(record,"%31s %*s %*s %*s %*s %64[0-9a-f]",name,digest)==2 &&
            !strcmp(name,key) && strlen(digest)==64) {
          snprintf(path,sizeof path,"/opt/agenticos/local-ai/community/%s/%s/ready",key,digest);
          found = !access(path,F_OK);
          break;
        }
      }
      fclose(f);
    }
    ready = ready && found;
  }
  if (!ready) return T_gen_download;
  return active && alt==(index%2!=0) ? T_gen_active : T_gen_select;
}
static void generation_activate(void) {
  if (op!=IDLE || !strata_enabled()) return;
  unsigned state=generation_state(gen_index);
  if (state==T_gen_active) return;
  gen_action = state==T_gen_download ?
      (gen_index<2 ? "install" : gen_index%2 ? "prepare-alt" : "prepare") :
      (gen_index%2 ? "on" : "off");
  start(GENERATE_MODEL);
}
static void generation_draw(int w) {
  label(22,20,tr(T_gen_models),INK,1,w-24);
  if (!strata_enabled()) { label(22,69,tr(T_gen_off),DIM,1,w-24); return; }
  for (int i=0;i<6;i++) {
    struct ControlRect r=generation_button(w,i);
    if (i<2) label(r.x,51,tr(i ? T_gen_alt : T_gen_stock),DIM,1,r.x+r.w);
    if (!(i%2)) {
      const char *name=i==4 ? "Z-Image Turbo" : i==2 ? "Qwen-Image 2.1" :
          !strcmp(generation_key(0),"inkling") ? "Inkling 2 Mini" : "Qwen4 35B";
      label(22,r.y+9,name,INK,1,r.x-4);
    }
    unsigned state=generation_state(i);
    control_action(r.x,r.y,r.w,state==T_gen_active?IC_CHECK:IC_OPEN,tr(state),i==gen_index);
  }
  label(22,239,tr(op==GENERATE_MODEL?T_gen_busy:T_gen_hint),DIM,1,w-22);
  if (op==GENERATE_MODEL) linux_activity(w-56,20,ACCENT);
}

static void local_progress_card(int w,int h) {
  bool image=page==LOCAL_IMAGES;
  const char *name=image ? image_choices[image_index].label : local_models[local_index].alias;
  int width=w>536 ? 504 : w-32, height=percent<0 ? 178 : 212;
  int x=(w-width)/2,y=(h-height)/2;
  control_card(x,y,width,height);
  rounded(x+22,y+22,48,48,12,TINT);
  linux_icon(image ? IC_DISPLAY : IC_CHAT,x+33,y+33,26,ACCENT,0);
  control_fit_caption((struct ControlRect){x+84,y+18,width-108,22},
                      kind_label(image ? IMAGE_CHOICE : LOCAL_LLM),DIM,14,false);
  provider_caption_fit((struct ControlRect){x+84,y+40,width-108,34},name,INK,21);
  rect(x+22,y+90,width-44,1,LINE);
  local_ai_progress_draw(x+24,y+112,width-48,phase,percent);
}
#include "provider-models.h"

void provider_draw(int w, int h) {
  if (page==ACCOUNT_AGENT) { agent_draw(w,h); return; }
  if (model_confirm) { model_confirmation(w,h); return; }
  if (op==REMOVE_MODEL) {
    linux_activity(w/2-12,h/2-48,ACCENT);
    control_fit_caption((struct ControlRect){18,h/2-10,w-36,30},tr(T_local_model_removing),INK,17,true);
    control_fit_caption((struct ControlRect){18,h/2+22,w-36,26},model_caption(model_index()),DIM,15,true);
    return;
  }
  if (op==INSTALL_LOCAL) {
    local_progress_card(w,h);
    return;
  }
  int footer = h - 46;
  if (live) {
    setup_header(w,IC_ASSISTANT,T_setup_ai_heading,T_setup_ai_intro);
    bool configured = current[0] != 0;
    rounded(83,86,18,18,9,configured ? ACCENT : TINT);
    linux_icon(configured ? IC_CHECK : IC_LINK,86,89,12,configured ? ON_ACCENT : DIM,0);
    setup_fit_line((struct ControlRect){108,84,w-139,22},
                   configured ? current : tr(T_provider_unset),configured ? INK : DIM);
    setup_footer(w,h+8);
    control_card(14,128,w-28,footer-140);
  } else if (page!=CHOOSE) control_card(8,8,w-16,footer-16);
  if (page == CHOOSE) {
    if (!live) {
      int head=header_height(h),mid=head/2,size=head>=68 ? 44 : 32;
      if (op==IDLE) provider_symbol(22,mid-size/2,size,true);
      else linux_activity(22+(size-ACTIVITY_SIZE)/2,mid-ACTIVITY_SIZE/2,ACCENT);
      harness_draw(w,h);
      int title_width=harness_box(w,h,0).x-88;
      provider_caption_fit((struct ControlRect){80,mid-24,title_width,26},tr(T_provider_choose),INK,21);
      control_fit_caption((struct ControlRect){80,mid+2,title_width,21},tr(T_provider_summary),DIM,15,false);
      rect(0,head,w,1,LINE);
      static const unsigned titles[]={T_provider_accounts,T_provider_online,T_provider_local};
      static const enum Icon icons[]={IC_GLOBE,IC_LOCK,IC_DISK};
      for (int g=0;g<3;g++) {
        int cy=choice_y(visual_order[g*3],h)-group_gap(h)/2-(g==2 ? local_header(h) : 0);
        if (g==1) provider_symbol(22,cy-8,16,false);
        else linux_icon(icons[g],21,cy-9,18,INK,0);
        const char *name=tr(titles[g]);
        int end=58+text_width_pixels(name,16);
        provider_caption_fit((struct ControlRect){46,cy-12,w-68,24},name,INK,16);
        if (end<w-20) rect(end,cy,w-20-end,1,LINE);
      }
    } else group_title(OPENAI,w,h,T_provider_online);
    for (int i = 0; i < choice_count(); i++) {
      int y = choice_y(i,h);
      if (live) {
        static const unsigned hints[]={T_setup_openai_hint,T_setup_claude_hint,T_setup_custom_hint};
        int height=choice_height(h), mid=y+height/2;
        control_field(25,y,w-50,height,i==choice_focus);
        linux_icon(i==CUSTOM?IC_LINK:IC_ASSISTANT,36,mid-12,24,ACCENT,0);
        int reserved=(retained & (1u << i)) ? text_width(tr(T_provider_retained))+8 : 0;
        control_fit_caption((struct ControlRect){70,mid-19,w-132-reserved,20},kind_label(i),INK,16,false);
        control_fit_caption((struct ControlRect){70,mid+1,w-132,19},tr(hints[i]),DIM,14,false);
      } else {
        if (i!=LOCAL_LLM && i!=IMAGE_CHOICE) provider_card(i,w,h);
        continue;
      }
      if (retained & (1u << i)) {
        const char *saved = tr(T_provider_retained);
        label(w - 62 - text_width(saved), live ? y+choice_height(h)/2-17 : y+9, saved, DIM, 1, w - 56);
      }
      linux_icon(i == active_kind ? IC_CHECK : IC_OPEN, w - 50, live ? y+choice_height(h)/2-9 : y+9, 18, ACCENT, 0);
    }
    if (!live) {
      local_panel(false,w,h);
      if (web_available) local_panel(true,w,h);
      rect(0,footer-9,w,1,LINE);
      char status[640];
      if (*current)
        snprintf(status,sizeof status,"%s %s%s%s",tr(T_provider_enabled),current,
                 error ? "  ·  " : "",error ? tr(error) : "");
      else
        snprintf(status,sizeof status,"%s",tr(error ? error : op==STATUS ? T_provider_loading : T_provider_unset));
      int right=cache_switch_visible() ? cache_switch_box(w,h).x : w-188;
      int left=20;
      if (can_edit_active()) {
        provider_gear(active_settings(h));
        left=50;
      }
      control_fit_caption((struct ControlRect){left,footer,right-left-4,36},status,error ? INK : DIM,15,false);
      if (navigation_visible()) {
        struct ControlRect back=provider_navigation(w,h);
        control_face(back.x,footer,back.w,36,false);
        control_fit_caption(back,tr(navigation_label()),INK,16,true);
        control_face(w-96,footer,76,36,true);
        control_fit_caption((struct ControlRect){w-96,footer,76,36},tr(T_provider_confirm),ON_ACCENT,16,true);
      }
      if (cache_switch_visible())
        control_switch_row(cache_switch_box(w,h),tr(T_provider_cache_routing),cache_routing,
                           choice_focus==choice_count()+(web_available ? 2 : 0));
      return;
    }
  } else if (page==WEB_SETTINGS) {
    char name[160];
    snprintf(name,sizeof name,"%s %s",web_target ? "HTTPS" : "HTTP",tr(T_web_chat));
    provider_caption_fit((struct ControlRect){24,18,w-100,32},name,INK,20);
    control_icon_action(account_refresh(w),IC_TOOL_RELOAD,T_hardware_refresh,false);
    if (web_seen==3) {
      control_fit_caption((struct ControlRect){24,63,w-110,30},web_url[web_target],DIM,16,false);
      for (int i=0;i<2;i++)
        control_switch_row(protocol_control(w,i),tr(i ? T_services_startup : T_services_running),
                           i ? web_enabled[web_target] : web_running[web_target],web_setting==i);
    }
    control_fit_caption((struct ControlRect){24,212,w-48,30},tr(web_failed ? T_web_switch_error :
                        web_target ? T_provider_tls : T_web_switch_warning),DIM,15,false);
  } else if (page == SWITCH_PROVIDER) {
    label(22,body_y(20),tr(T_provider_switch),INK,1,w-22);
    char destination[240];
    snprintf(destination, sizeof destination, "%s  →  %s", kind_label(active_kind), kind_label(kind));
    label(22,body_y(48),destination,DIM,1,w-22);
    wrap(22,body_y(78),w-22,tr(T_provider_switch_hint),body_y(78),body_y(133),DIM);
    control_action(20,body_y(145),190,IC_CHECK,tr(T_provider_keep),!remove_current);
    control_action(20,body_y(197),190,IC_DELETE,tr(T_provider_remove),remove_current);
  } else if (page == INFERENCE_INFO) {
    budget_draw(w,footer);
  } else if (page == GENERATION) {
    generation_draw(w);
  } else if (model_page()) {
    local_model_list(w,h);
  } else if (page == LOCAL_API) {
    api_draw(w,footer);
  } else if (page == CREDENTIALS) {
    label(22,body_y(20),kind_label(kind),INK,1,w-25);
    if (kind == CUSTOM)
      entry(22,body_y(55),w-44,tr(T_provider_base),base,BASE);
    char mask[32] = {0};
    size_t len = strlen(key);
    memset(mask, '*', len < sizeof mask ? len : sizeof mask - 1);
    entry(22,body_y(kind==CUSTOM?125:65),w-44,tr(T_provider_key),mask,
          SECRET);
    if (op == LIST) {
      linux_activity(22,body_y(198),ACCENT);
      label(52,body_y(200),tr(T_provider_loading),DIM,1,w-24);
    }
  } else {
    label(22,body_y(20),tr(T_provider_model),INK,1,w-25);
    if (manual)
      entry(22,body_y(60),w-44,tr(T_provider_model_id),model,MANUAL);
    else {
      label(22,body_y(42),kind_label(kind),DIM,1,w-20);
      for (size_t i = 0; i < ROWS && offset + i < count; i++) {
        int y=body_y(TOP+(int)i*PITCH);
        bool sel = !strcmp(model, models[offset + i]);
        control_row(20, y, w - 40, PITCH - 3, sel);
        label(31, y + 9, models[offset + i], INK, 1, w - 51);
        if (sel)
          linux_icon(IC_CHECK, w - 50, y + 8, 20, ACCENT, 0);
      }
      if (offset)
        control_icon_action(model_page_button(w,false),IC_BACK,T_previous,false);
      if (offset + ROWS < count)
        control_icon_action(model_page_button(w,true),IC_FORWARD,T_next,false);
    }
  }
  if (error && !model_page())
    label(22, footer - 34, tr(error), INK, 1, w - 24);
  if (op == SAVE || op == ACTIVATE || op == STATUS || op == HARNESS || op == CACHE_ROUTING || op == STRATA_ON || op == STRATA_OFF)
    linux_activity(w-55,body_y(20),ACCENT);
  if (strata_visible())
    control_switch_row(strata_switch(w,h), "Strata", strata_enabled(),
                       strata_focus && op == IDLE);
  if (cache_switch_visible())
    control_switch_row(cache_switch_box(w,h),tr(T_provider_cache_routing),cache_routing,
                       choice_focus == choice_count() + (web_available ? 2 : 0));
  bool installed = model_page() && (phase==T_local_ai_ready ||
                  ((page==LOCAL_IMAGES || local_count) && model_state(model_index())==T_gen_active));
  if (navigation_visible()) {
    struct ControlRect back=provider_navigation(w,h);
    if (page == CHOOSE)
      control_action(back.x,back.y,back.w,IC_CLOSE,tr(navigation_label()),false);
    else if (live)
      control_action(back.x,back.y,back.w,IC_BACK,tr(navigation_label()),false);
    else
      control_icon_action(back,IC_BACK,navigation_label(),false);
  }
  if (primary())
    control_action(w - 156, footer, 144, page == MODEL || installed ? IC_CHECK : IC_OPEN,
                   tr(installed ? T_done : page == MODEL ? T_monitor_save
                                     : page == LOCAL_IMAGES ? (image_state(image_index)==T_gen_select ? T_gen_select : T_install)
                                     : page == LOCAL_AI ? (local_models[local_index].installed ? T_gen_select : T_install) : T_next_step), true);
}
bool provider_focus_input(int x, int y, int w) {
  if (op != IDLE || x < 22 || x >= w - 22) return false;
  if (live) y-=SETUP_HEADER_END;
  enum Field next = NO_FIELD;
  if (page == CREDENTIALS) {
    if (kind == CUSTOM && y >= 77 && y < 112) next = BASE;
    int top = kind == CUSTOM ? 147 : 87;
    if (y >= top && y < top + 35) next = SECRET;
  } else if (page == MODEL && manual && y >= 82 && y < 117) {
    next = MANUAL;
  }
  if (next == NO_FIELD) return false;
  field = next;
  desktop_invalidate();
  return true;
}
bool provider_tap(int x, int y, int w, int h) {
  if (model_confirm) {
    for (int i=0;i<2;i++) if (control_contains(model_answer_box(w,h,i),x,y)) { model_answer(i); break; }
    return false;
  }
  if (live && control_contains(setup_language_button(w),x,y)) {
    linux_open_panel(WIN_LANGUAGE);
    return false;
  }
  if (page==ACCOUNT_AGENT && (op!=IDLE || !control_contains(navigation_button(h),x,y))) {
    agent_tap(x,y,w,h); return false;
  }
  if (!live && page==CHOOSE && op==IDLE) {
    for (int i=0;i<2;i++) if (control_contains(harness_box(w,h,i),x,y)) {
      choice_focus=harness_index()+i;
      if (i!=free_hand) start(HARNESS);
      desktop_invalidate();
      return false;
    }
  }
  if (provider_focus_input(x, y, w)) return true;
  field = NO_FIELD;
  if (y >= h - 46 && y < h - 10) {
    if (op==IDLE && can_edit_active() && control_contains(active_settings(h),x,y))
      edit_active();
    else if (navigation_visible() && control_contains(provider_navigation(w,h),x,y))
      navigate_back();
    else if (!live && page==CHOOSE && navigation_visible() && x>=w-96 && x<w-20) {
      if (op==IDLE && choice_focus>=0 && choice_focus<choice_count() && choice_focus!=active_kind) choose(choice_focus);
      else if (op==IDLE) navigate_back();
    }
    else if (op == IDLE && strata_visible() && control_contains(strata_switch(w,h),x,y)) {
      strata_focus = true;
      local_api_focus = false;
      start(strata_enabled() ? STRATA_OFF : STRATA_ON);
    } else if (op == IDLE && cache_switch_visible() && control_contains(cache_switch_box(w,h),x,y)) {
      choice_focus = choice_count() + (web_available ? 2 : 0);
      start(CACHE_ROUTING);
    }
    else if (primary() && x >= w - 156 && x < w - 12)
      primary_action();
  } else if (op == IDLE && x >= 20 && x < w - 20) {
    if (page == CHOOSE) {
      if (web_available)
        for (int i=0;i<2;i++)
          if (control_contains(web_box(i,w,h),x,y)) {
            struct ControlRect b=web_box(i,w,h);
            if (x>=b.x+b.w-50) web_toggle(i);
            else protocol_open(i);
            return false;
          }
      for (int i = 0; i < choice_count(); i++) {
        if (control_contains(choice_box(i,w,h),x,y)) {
          if (!live && (i==LOCAL_LLM || i==IMAGE_CHOICE) && x>=choice_box(i,w,h).x+choice_box(i,w,h).w-50)
            feature_toggle(i==IMAGE_CHOICE);
          else choose(i);
          break;
        }
      }
    } else if (page==WEB_SETTINGS) {
      if (control_contains(account_refresh(w),x,y)) start(WEB_STATUS);
      for (int i=0;i<2;i++)
        if (control_contains(protocol_control(w,i),x,y)) protocol_change(i);
    } else if (page == SWITCH_PROVIDER && x < 210) {
      if (y>=body_y(145) && y<body_y(181)) choose_retention(false);
      else if (y>=body_y(197) && y<body_y(233)) choose_retention(true);
    } else if (generation_visible() && control_contains(generation_entry(w),x,y)) {
      gen_index=0; error=0; page=GENERATION;
    } else if (page==GENERATION) {
      for (int i=0;i<6;i++) if (control_contains(generation_button(w,i),x,y)) {
        gen_index=i; generation_activate(); break;
      }
    } else if (budget_visible() && control_contains(budget_entry(w),x,y)) {
      budget_open();
    } else if (page == INFERENCE_INFO && control_contains(budget_copy(w),x,y)) {
      const char *json = provider_copy_text();
      if (json) clipboard_copy(json);
    } else if (page == INFERENCE_INFO && control_contains(budget_refresh(w),x,y)) {
      start(INFERENCE_BUDGET);
    } else if (api_entry_visible() && control_contains(api_entry(w), x, y)) {
      api_open();
    } else if (page==LOCAL_AI && local_count>ROWS && model_page_tap(x,y,w)) {
      desktop_invalidate();
      return false;
    } else if (runtime_visible() && control_contains(runtime_refresh(),x,y)) {
      start(RUNTIME_STATUS);
    } else if (runtime_visible() && runtime_pid && control_contains(runtime_gpu(),x,y)) {
      open_runtime_gpu();
    } else if (page == LOCAL_API) {
      if (control_contains(api_refresh_button(w),x,y)) { api_refresh(); return false; }
      if (control_contains(api_switch(w), x, y))
        api_control = API_TOGGLE;
      else if (api_url_available() && control_contains(api_copy_button(w), x, y))
        api_control = API_COPY_URL;
      else if (api_listening && control_contains(api_key_button(w), x, y))
        api_control = API_REVEAL_KEY;
      else
        return false;
      api_activate_control();
    } else if (model_page()) {
      model_table_tap(x,y,w,h);
    } else if (page == MODEL && !manual) {
      if (y>=body_y(TOP) && y<body_y(TOP+ROWS*PITCH)) {
        size_t i=offset+(y-body_y(TOP))/PITCH;
        if (i < count)
          snprintf(model, sizeof model, "%s", models[i]);
      } else if (offset && control_contains(model_page_button(w,false),x,y))
        offset -= ROWS;
      else if (offset + ROWS < count && control_contains(model_page_button(w,true),x,y))
        offset += ROWS;
    }
  }
  desktop_invalidate();
  return provider_editing();
}
bool provider_key(unsigned keycode, bool down) {
  if (keycode == KEY_ESCAPE) {
    if (down) {
      if (provider_editing())
        provider_end_edit();
      else
        navigate_back();
    }
    return true;
  }
  if (page == CREDENTIALS && kind == CUSTOM && op == IDLE && keycode == KEY_TAB) {
    if (down) {
      field = field == BASE ? SECRET : BASE;
      desktop_invalidate();
    }
    return true;
  }
  if (provider_editing())
    return false;
  if (!down || op != IDLE)
    return true;
  if (model_confirm) {
    if (keycode==KEY_TAB || keycode==KEY_LEFT || keycode==KEY_RIGHT) confirm_delete=!confirm_delete;
    else if (keycode==KEY_ENTER || keycode==KEY_KP_ENTER || keycode==KEY_SPACE) model_answer(confirm_delete);
    desktop_invalidate();
    return true;
  }
  if (model_page() && keycode==KEY_DELETE && !strata_focus && !local_api_focus &&
      (page==LOCAL_IMAGES || local_count)) {
    model_request_remove(model_index());
    desktop_invalidate();
    return true;
  }
  if (page == CHOOSE) {
    int cache_index = choice_count() + (web_available ? 2 : 0);
    int items = harness_index() + (live ? 0 : 2);
    if (keycode==KEY_F2 && can_edit_active()) edit_active();
    else if (keycode >= 2 && keycode < 2 + (unsigned)choice_count())
      choose(live ? (int)keycode-2 : visual_order[keycode-2]);
    else if (keycode==KEY_DOWN || keycode==KEY_TAB || keycode==KEY_UP || keycode==KEY_LEFT || keycode==KEY_RIGHT) {
      int pos=choice_focus;
      if (!live && pos>=0 && pos<choice_count())
        for (int n=0;n<choice_count();++n) if (visual_order[n]==choice_focus) { pos=n; break; }
      pos=keycode==KEY_UP || keycode==KEY_LEFT ? (pos<=0 ? items-1 : pos-1) : (pos+1)%items;
      choice_focus=live || pos>=choice_count() ? pos : visual_order[pos];
    }
    else if (!live && keycode==KEY_SPACE && choice_focus>=0 && choice_focus<KIND_COUNT && choice_focus!=LOCAL_LLM)
      choose(choice_focus);
    else if (!live && keycode==KEY_SPACE && (choice_focus==LOCAL_LLM || choice_focus==IMAGE_CHOICE))
      feature_toggle(choice_focus==IMAGE_CHOICE);
    else if (web_available && keycode == KEY_F5) {
      web_failed = false;
      start(WEB_STATUS);
    } else if (web_available && choice_focus >= choice_count() && choice_focus < cache_index &&
               (keycode == KEY_ENTER || keycode == KEY_KP_ENTER || keycode == KEY_SPACE))
      { if (keycode==KEY_SPACE) web_toggle(choice_focus-choice_count());
        else protocol_open(choice_focus-choice_count()); }
    else if (!live && choice_focus>=harness_index() && choice_focus<items &&
             (keycode==KEY_ENTER || keycode==KEY_KP_ENTER || keycode==KEY_SPACE)) {
      if (choice_focus-harness_index()!=free_hand) start(HARNESS);
    }
    else if (cache_switch_visible() && choice_focus == cache_index &&
             (keycode == KEY_ENTER || keycode == KEY_KP_ENTER || keycode == KEY_SPACE))
      start(CACHE_ROUTING);
    else if ((keycode == KEY_ENTER || keycode == KEY_KP_ENTER) &&
             choice_focus >= 0)
      choose(choice_focus);
  } else if (page==WEB_SETTINGS) {
    if (keycode==KEY_F5) start(WEB_STATUS);
    else if (keycode==KEY_TAB || keycode==KEY_UP || keycode==KEY_DOWN) web_setting=1-web_setting;
    else if (keycode==KEY_SPACE || keycode==KEY_ENTER || keycode==KEY_KP_ENTER) protocol_change(web_setting);
  } else if (page==ACCOUNT_AGENT) {
    if (keycode==KEY_F5) { agent_confirm=false; start(ACCOUNT_STATUS); }
    else if (keycode==KEY_DOWN || keycode==KEY_UP || keycode==KEY_TAB) {
      kind=choice_focus=CODEX+(kind-CODEX+(keycode==KEY_UP ? 2 : 1))%3;
      agent_confirm=false;
      error=0;
    } else if (keycode==KEY_DELETE && agent_managed[kind] && !agent_confirm)
      agent_action(kind,AGENT_PACKAGE);
    else if (keycode==KEY_SPACE) agent_action(kind,AGENT_STATUS);
    else if (keycode==KEY_ENTER || keycode==KEY_KP_ENTER) {
      if(agent_confirm || agent_state[kind]==T_dev_missing) agent_action(kind,AGENT_PACKAGE);
      else if(primary()) primary_action();
    }
  } else if (page == SWITCH_PROVIDER) {
    if (keycode == KEY_TAB || keycode == KEY_UP || keycode == KEY_DOWN)
      remove_current = !remove_current;
    else if (keycode == KEY_ENTER || keycode == KEY_KP_ENTER)
      choose_retention(remove_current);
  } else if (page == LOCAL_API) {
    if (keycode == KEY_F5) api_refresh();
    else if (keycode == KEY_TAB || keycode == KEY_UP || keycode == KEY_DOWN) {
      if (api_listening) {
        api_control = (api_control + (keycode == KEY_UP ? 2 : 1)) % 3;
        if (api_control == API_COPY_URL && !api_url_available())
          api_control = keycode == KEY_UP ? API_TOGGLE : API_REVEAL_KEY;
      } else {
        api_control = API_TOGGLE;
      }
    } else if (keycode == KEY_ENTER || keycode == KEY_KP_ENTER || keycode == KEY_SPACE) {
      api_activate_control();
    }
  } else if (budget_visible() && keycode == KEY_F7) {
    budget_open();
  } else if (page == INFERENCE_INFO) {
    if (keycode == KEY_F5) start(INFERENCE_BUDGET);
    else if (keycode == KEY_F7) navigate_back();
  } else if (generation_visible() && keycode==KEY_F4) {
    gen_index=0; error=0; page=GENERATION;
  } else if (page==GENERATION) {
    if (keycode==KEY_TAB) gen_index=(gen_index+1)%6;
    else if (keycode==KEY_DOWN) gen_index=(gen_index+2)%6;
    else if (keycode==KEY_UP) gen_index=(gen_index+4)%6;
    else if (keycode==KEY_LEFT || keycode==KEY_RIGHT) gen_index^=1;
    else if (keycode==KEY_ENTER || keycode==KEY_SPACE || keycode==KEY_KP_ENTER) generation_activate();
  } else if (page==LOCAL_AI && local_count>ROWS && (keycode==KEY_PAGEUP || keycode==KEY_PAGEDOWN)) {
    model_turn_page(keycode==KEY_PAGEDOWN);
  } else if (runtime_visible() && keycode == KEY_F5) {
    start(RUNTIME_STATUS);
  } else if (runtime_visible() && runtime_pid && keycode == KEY_F6) {
    open_runtime_gpu();
  } else if (strata_visible() && strata_focus &&
             (keycode == KEY_ENTER || keycode == KEY_KP_ENTER || keycode == KEY_SPACE)) {
    start(strata_enabled() ? STRATA_OFF : STRATA_ON);
  } else if (strata_visible() && keycode == KEY_TAB && local_api_focus) {
    local_api_focus = false;
    strata_focus = true;
  } else if (strata_focus && keycode == KEY_TAB) {
    strata_focus = false;
    local_index = local_offset = 0;
  } else if (api_entry_visible() && keycode == KEY_TAB &&
             (phase == T_local_ai_ready || local_api_focus || local_index + 1 >= local_count)) {
    local_api_focus = !local_api_focus;
    if (!local_api_focus && phase != T_local_ai_ready) local_index = local_offset = 0;
  } else if (api_entry_visible() && local_api_focus &&
             (keycode == KEY_ENTER || keycode == KEY_KP_ENTER || keycode == KEY_SPACE)) {
    api_open();
  } else if (page == CREDENTIALS && keycode == KEY_TAB) {
    field = kind == CUSTOM && !base[0] ? BASE : SECRET;
  } else if (page == MODEL && manual && keycode == KEY_TAB)
    field = MANUAL;
  else if (page == MODEL && !manual && count &&
           (keycode == KEY_DOWN || keycode == KEY_UP)) {
    size_t i = 0;
    while (i < count && strcmp(model, models[i]))
      ++i;
    if (i == count)
      i = 0;
    else if (keycode == KEY_DOWN && i + 1 < count)
      ++i;
    else if (keycode == KEY_UP && i)
      --i;
    snprintf(model, sizeof model, "%s", models[i]);
    offset = i / ROWS * ROWS;
  } else if (page == LOCAL_IMAGES &&
             (keycode==KEY_TAB || keycode==KEY_UP || keycode==KEY_DOWN)) {
    model_select((image_index+(keycode==KEY_UP ? IMAGE_COUNT-1 : 1))%IMAGE_COUNT);
  } else if (page == LOCAL_AI && local_count &&
             (keycode == KEY_TAB || keycode == KEY_UP || keycode == KEY_DOWN)) {
    model_select((local_index+(keycode==KEY_UP ? local_count-1 : 1))%local_count);
  } else if ((keycode == KEY_ENTER || keycode == KEY_KP_ENTER) && primary())
    primary_action();
  desktop_invalidate();
  return true;
}

bool provider_agent_badge(const char *id,int x,int y,int size) {
  for (int i=CODEX;i<=ANTIGRAVITY;i++) if (!strcmp(id,kinds[i])) {
    provider_badge(i,x,y,size);
    return true;
  }
  return false;
}
bool provider_agent_login_needed(const char *id) {
  for (int i=CODEX;i<=ANTIGRAVITY;i++) if (!strcmp(id,kinds[i]))
    return agent_state[i]==T_agent_signed_out;
  return false;
}
