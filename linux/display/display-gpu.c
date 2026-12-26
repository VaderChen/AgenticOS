#define _GNU_SOURCE
#include "display-gpu.h"
#include "display-timing.h"
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#ifndef DISPLAY_GPU_SYSFS
#define DISPLAY_GPU_SYSFS "/sys"
#endif
#ifndef DISPLAY_GPU_CONFIG
#define DISPLAY_GPU_CONFIG "/etc/agenticos"
#endif
#define GPU_PREFERENCE "display-gpu.conf"
#define GPU_SITE_DEFAULT "display-gpu-default.conf"
#define DRM_CLASS DISPLAY_GPU_SYSFS "/class/drm"

bool display_gpu_valid_pci(const char *pci) {
  if (!pci || strlen(pci) != 12 || pci[4] != ':' || pci[7] != ':' || pci[10] != '.' ||
      pci[11] < '0' || pci[11] > '7') return false;
  return strspn(pci, "0123456789abcdef:.") == 12 &&
         strspn(pci, "0123456789abcdef") == 4 &&
         strspn(pci+5, "0123456789abcdef") == 2 &&
         strspn(pci+8, "0123456789abcdef") == 2;
}

static bool read_pci(const char *path, char pci[DISPLAY_GPU_PCI_SIZE]) {
  char resolved[PATH_MAX];
  if (!realpath(path, resolved)) return false;
  const char *name = strrchr(resolved, '/');
  if (!name || !display_gpu_valid_pci(name+1)) return false;
  strcpy(pci, name+1);
  return true;
}

static bool drm_card_name(const char *name) {
  return !strncmp(name, "card", 4) && name[4] &&
         name[4 + strspn(name+4,"0123456789")] == 0;
}

static bool drm_card_pci(const char *name, char pci[DISPLAY_GPU_PCI_SIZE]) {
  char path[sizeof DRM_CLASS + NAME_MAX + 10];
  snprintf(path, sizeof path, "%s/%s/device", DRM_CLASS, name);
  return read_pci(path, pci);
}

static int compare_cards(const void *left, const void *right) {
  const struct DisplayGpu *a = left, *b = right;
  return strcmp(a->pci,b->pci);
}

unsigned display_gpu_list(struct DisplayGpu *cards, unsigned capacity) {
  DIR *dir = opendir(DRM_CLASS);
  if (!dir) return 0;
  unsigned count = 0;
  struct dirent *entry;
  while (count < capacity && (entry = readdir(dir))) {
    if (!drm_card_name(entry->d_name)) continue;
    struct DisplayGpu gpu = {0};
    if (!drm_card_pci(entry->d_name,gpu.pci)) continue;
    unsigned i = 0;
    while (i < count && strcmp(gpu.pci,cards[i].pci)) ++i;
    if (i < count) continue;
    char path[sizeof DRM_CLASS + NAME_MAX + 20];
    snprintf(path,sizeof path,"%s/%s/device/vendor",DRM_CLASS,entry->d_name);
    FILE *vendor = fopen(path,"r");
    if (vendor) {
      if (fscanf(vendor,"%x",&gpu.vendor) != 1) gpu.vendor = 0;
      fclose(vendor);
    }
    cards[count++] = gpu;
  }
  closedir(dir);
  qsort(cards,count,sizeof *cards,compare_cards);
  return count;
}

static bool connector_enabled(const char *name) {
  char path[sizeof DRM_CLASS + NAME_MAX + 10], state[24];
  snprintf(path,sizeof path,"%s/%s/enabled",DRM_CLASS,name);
  FILE *status = fopen(path,"r");
  if (!status) return false;
  bool enabled = fgets(state,sizeof state,status) && !strcmp(state,"enabled\n");
  fclose(status);
  if (!enabled) return false;
  snprintf(path,sizeof path,"%s/%s/status",DRM_CLASS,name);
  status = fopen(path,"r");
  if (!status) return false;
  bool connected = fgets(state,sizeof state,status) && !strcmp(state,"connected\n");
  fclose(status);
  return connected;
}

void display_gpu_output(int fd, char pci[DISPLAY_GPU_PCI_SIZE]) {
  pci[0] = 0;
  struct stat fb;
  if (fstat(fd,&fb) || !S_ISCHR(fb.st_mode)) return;
  char path[sizeof DISPLAY_GPU_SYSFS + 64];
  snprintf(path,sizeof path,"%s/dev/char/%u:%u/device",DISPLAY_GPU_SYSFS,
           major(fb.st_rdev),minor(fb.st_rdev));
  if (read_pci(path,pci)) return;
  /* 韌體 framebuffer 不一定有 PCI 父裝置。只在所有使用中的接頭都屬於同一張卡時採用它。 */
  DIR *dir = opendir(DRM_CLASS);
  if (!dir) return;
  struct dirent *entry;
  while ((entry = readdir(dir))) {
    const char *suffix = strchr(entry->d_name,'-');
    if (!suffix || !connector_enabled(entry->d_name)) continue;
    char card[NAME_MAX+1], found[DISPLAY_GPU_PCI_SIZE];
    size_t length = (size_t)(suffix-entry->d_name);
    memcpy(card,entry->d_name,length);
    card[length] = 0;
    if (!drm_card_name(card) || !drm_card_pci(card,found) || (*pci && strcmp(pci,found))) {
      pci[0] = 0;
      break;
    }
    strcpy(pci,found);
  }
  closedir(dir);
}

static bool drm_render_name(const char *name) {
  return !strncmp(name,"renderD",7) && name[7] && !name[7+strspn(name+7,"0123456789")];
}

static void display_gpu_node(const char *pci,char path[DISPLAY_GPU_RENDER_PATH],
                             bool (*matches)(const char *)) {
  path[0] = 0;
  if (!display_gpu_valid_pci(pci)) return;
  char sysfs[sizeof DISPLAY_GPU_SYSFS+48];
  snprintf(sysfs,sizeof sysfs,"%s/bus/pci/devices/%s/drm",DISPLAY_GPU_SYSFS,pci);
  DIR *dir = opendir(sysfs);
  if (!dir) return;
  struct dirent *entry;
  while ((entry = readdir(dir))) {
    const char *name = entry->d_name;
    if (!matches(name) || strlen(name) >= DISPLAY_GPU_RENDER_PATH-sizeof "/dev/dri/") continue;
    snprintf(path,DISPLAY_GPU_RENDER_PATH,"/dev/dri/%s",name);
    break;
  }
  closedir(dir);
}

void display_gpu_primary_node(const char *pci,char path[DISPLAY_GPU_RENDER_PATH]) {
  display_gpu_node(pci,path,drm_card_name);
}

void display_gpu_render_node(const char *pci,char path[DISPLAY_GPU_RENDER_PATH]) {
  display_gpu_node(pci,path,drm_render_name);
}

/* Linux DRM UAPI 的唯讀子集。桌面為靜態執行檔，直接使用核心的固定寬度介面。 */
struct DrmMode {
  uint32_t clock;
  uint16_t hdisplay, hsync_start, hsync_end, htotal, hskew;
  uint16_t vdisplay, vsync_start, vsync_end, vtotal, vscan;
  uint32_t vrefresh, flags, type;
  char name[32];
};
struct DrmResources {
  uint64_t framebuffers, crtcs, connectors, encoders;
  uint32_t framebuffer_count, crtc_count, connector_count, encoder_count;
  uint32_t min_width, max_width, min_height, max_height;
};
struct DrmCrtc {
  uint64_t connectors;
  uint32_t connector_count, id, framebuffer, x, y, gamma_size, mode_valid;
  struct DrmMode mode;
};
struct DrmSequence {
  uint32_t id, active;
  uint64_t sequence;
  int64_t timestamp_ns;
};
_Static_assert(sizeof(struct DrmResources) == 64 && sizeof(struct DrmCrtc) == 104 &&
               sizeof(struct DrmSequence) == 24, "Linux DRM ioctl ABI");
#define DRM_GET_RESOURCES _IOWR('d', 0xa0, struct DrmResources)
#define DRM_GET_CRTC _IOWR('d', 0xa1, struct DrmCrtc)
#define DRM_GET_SEQUENCE _IOWR('d', 0x3b, struct DrmSequence)

static unsigned drm_refresh(const struct DrmMode *mode) {
  enum { INTERLACE = 1 << 4, DOUBLESCAN = 1 << 5 };
  if (!mode->clock || !mode->htotal || !mode->vtotal) return 0;
  uint64_t lines = (uint64_t)mode->htotal * mode->vtotal;
  uint64_t clock = (uint64_t)mode->clock * 1000000;
  if (mode->flags & INTERLACE) clock *= 2;
  if (mode->flags & DOUBLESCAN) lines *= 2;
  if (mode->vscan > 1) lines *= mode->vscan;
  uint64_t refresh = (clock + lines/2)/lines;
  return refresh >= DISPLAY_MIN_MILLIHERTZ && refresh <= DISPLAY_MAX_MILLIHERTZ ? (unsigned)refresh : 0;
}

static struct DisplayTiming drm_timing(int fd,unsigned width,unsigned height) {
  uint32_t ids[64] = {0};
  struct DrmResources resources = {.crtcs=(uintptr_t)ids, .crtc_count=sizeof ids/sizeof *ids};
  if (ioctl(fd,DRM_GET_RESOURCES,&resources) < 0 || resources.crtc_count > sizeof ids/sizeof *ids)
    return (struct DisplayTiming){0};
  uint32_t selected = 0;
  unsigned refresh = 0;
  for (unsigned i = 0; i < resources.crtc_count; ++i) {
    struct DrmCrtc crtc = {.id=ids[i]};
    if (ioctl(fd,DRM_GET_CRTC,&crtc) < 0 || !crtc.mode_valid || !crtc.framebuffer ||
        crtc.mode.hdisplay != width || crtc.mode.vdisplay != height) continue;
    unsigned next = drm_refresh(&crtc.mode);
    if (!next) continue;
    if (refresh && next != refresh) return (struct DisplayTiming){0};
    selected = refresh ? 0 : crtc.id;
    refresh = next;
  }
  struct DrmSequence seq = {.id=selected};
  if (!selected || ioctl(fd,DRM_GET_SEQUENCE,&seq) < 0 || !seq.active || seq.timestamp_ns <= 0)
    return (struct DisplayTiming){.refresh_millihertz=refresh};
  return (struct DisplayTiming){refresh,(uint64_t)seq.timestamp_ns};
}

struct DisplayTiming display_gpu_timing(int framebuffer,unsigned width,unsigned height) {
  struct stat info;
  if (fstat(framebuffer,&info) || !S_ISCHR(info.st_mode)) return (struct DisplayTiming){0};
  char path[sizeof DISPLAY_GPU_SYSFS+64];
  snprintf(path,sizeof path,"%s/dev/char/%u:%u/device/drm",DISPLAY_GPU_SYSFS,
           major(info.st_rdev),minor(info.st_rdev));
  DIR *dir = opendir(path);
  if (!dir) return (struct DisplayTiming){0};
  struct DisplayTiming timing = {0};
  struct dirent *entry;
  while ((entry = readdir(dir))) {
    if (!drm_card_name(entry->d_name)) continue;
    char node[sizeof "/dev/dri/" + NAME_MAX];
    snprintf(node,sizeof node,"/dev/dri/%s",entry->d_name);
    int fd = open(node,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if (fd < 0) continue;
    if (!fstat(fd,&info) && S_ISCHR(info.st_mode)) timing = drm_timing(fd,width,height);
    close(fd);
    if (timing.refresh_millihertz) break;
  }
  closedir(dir);
  return timing;
}

static void load_preference(const char *path,char value[DISPLAY_GPU_PCI_SIZE]) {
  value[0] = 0;
  int fd = open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
  if (fd < 0) return;
  struct stat info;
  char data[DISPLAY_GPU_PCI_SIZE+4];
  if (!fstat(fd,&info) && S_ISREG(info.st_mode) && info.st_size == 16 &&
      read(fd,data,sizeof data) == 16 && !memcmp(data,"v1\t",3) && data[15] == '\n' &&
      !memchr(data+3,0,12)) {
    data[15] = 0;
    if (display_gpu_valid_pci(data+3)) strcpy(value,data+3);
  }
  close(fd);
}

const char *display_gpu_load(void) {
  static char value[DISPLAY_GPU_PCI_SIZE];
  load_preference(DISPLAY_GPU_CONFIG "/" GPU_PREFERENCE,value);
  return value;
}

const char *display_gpu_site_default(void) {
  static char value[DISPLAY_GPU_PCI_SIZE];
  load_preference(DISPLAY_GPU_CONFIG "/" GPU_SITE_DEFAULT,value);
  return value;
}

bool display_gpu_save(const char *pci) {
  if (!pci || (*pci && !display_gpu_valid_pci(pci))) return false;
  int dir = open(DISPLAY_GPU_CONFIG,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
  if (dir < 0) return false;
  char staging[] = DISPLAY_GPU_CONFIG "/.display-gpu.XXXXXX";
  int fd = mkstemp(staging);
  bool renamed = false;
  if (fd >= 0) {
    char data[DISPLAY_GPU_PCI_SIZE+4];
    int length = snprintf(data,sizeof data,"v1\t%s\n",pci);
    bool written = write(fd,data,(size_t)length) == length && !fsync(fd);
    if (!close(fd) && written)
      renamed = !renameat(AT_FDCWD,staging,dir,GPU_PREFERENCE);
    if (!renamed) unlink(staging);
  }
  if (renamed && fsync(dir)) fprintf(stderr,"無法同步 GPU 偏好設定目錄\n");
  close(dir);
  return renamed;
}
