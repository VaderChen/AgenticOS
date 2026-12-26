/* 以非阻塞管線提供 DRM 完成事件，驗證翻轉與還原順序。 */
#define _GNU_SOURCE
#undef NDEBUG
#include <assert.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>

static int mock_ioctl(int fd,unsigned long request,...);
static int mock_clock(clockid_t clock,struct timespec *time);
static void *mock_map(void *address,size_t length,int protection,int flags,int fd,off_t offset);
#define ioctl mock_ioctl
#define clock_gettime mock_clock
#define mmap mock_map
#include "../linux/display/display-kms.c"
#undef mmap
#undef clock_gettime
#undef ioctl
#include <stdarg.h>

static uint64_t clock_ms = 1500;
static int events[2];
static unsigned flips, restored, removed;
static bool complete_restore;
static unsigned map_count;
static unsigned read_starts,read_ends,retry_reads;
static bool reading,fail_read;
enum { READ_WIDTH=5, READ_HEIGHT=3, READ_PITCH=32, READ_OFFSET=8 };
static int cursor_store = -1;
static unsigned cursor_allocations,cursor_releases,cursor_moves,cursor_installs,cursor_hides;
static bool cursor_enabled,cursor_move_error,cursor_hide_error,cursor_wrong_pitch;

static void *mock_map(void *address,size_t length,int protection,int flags,int fd,off_t offset) {
  if (fd == events[0]) {
    assert(cursor_store >= 0 && protection == (PROT_READ|PROT_WRITE) && flags == MAP_SHARED);
    fd = cursor_store;
  }
  if (protection==PROT_READ) ++map_count;
  return mmap(address,length,protection,flags,fd,offset);
}

static int mock_clock(clockid_t clock,struct timespec *time) {
  assert(clock == CLOCK_MONOTONIC);
  *time = (struct timespec){clock_ms/1000,(long)(clock_ms%1000)*1000000};
  return 0;
}

static void notify(uint64_t token,uint32_t crtc) {
  struct Vblank event = {
    .header={DRM_EVENT_FLIP,sizeof event},.token=token,.sec=12,.usec=345,.sequence=flips,.crtc=crtc,
  };
  assert(write(events[1],&event,sizeof event) == sizeof event);
}

static int mock_ioctl(int fd,unsigned long request,...) {
  va_list args;
  va_start(args,request);
  if (request == DMA_BUF_IOCTL_SYNC) {
    const struct dma_buf_sync *sync = va_arg(args,struct dma_buf_sync *);
    assert(fd != events[0] && (sync->flags & DMA_BUF_SYNC_RW) == DMA_BUF_SYNC_READ);
    va_end(args);
    if (retry_reads) { --retry_reads; errno=EINTR; return -1; }
    if (fail_read) { errno=ENOTTY; return -1; }
    bool end = (sync->flags & DMA_BUF_SYNC_END) != 0;
    assert(reading == end);
    reading = !end;
    if (end) ++read_ends; else ++read_starts;
    return 0;
  }
  assert(fd == events[0]);
  if (request == DRM_GET_CAP) {
    struct Cap *cap = va_arg(args,struct Cap *);
    assert(cap->id == DRM_CAP_DUMB_BUFFER || cap->id == DRM_CAP_CURSOR_WIDTH || cap->id == DRM_CAP_CURSOR_HEIGHT);
    cap->value = cap->id == DRM_CAP_DUMB_BUFFER ? 1 : 0; /* 驗證未回報尺寸時使用 64 × 64。 */
  } else if (request == DRM_CREATE_DUMB) {
    struct CreateDumb *buffer = va_arg(args,struct CreateDumb *);
    assert(buffer->width == 64 && buffer->height == 64 && buffer->bpp == 32);
    buffer->handle = ++cursor_allocations;
    buffer->size = buffer->height*buffer->width*4;
    buffer->pitch = buffer->width*4+(cursor_wrong_pitch ? 16 : 0);
    assert(!ftruncate(cursor_store,(off_t)(buffer->size*cursor_allocations)));
  } else if (request == DRM_MAP_DUMB) {
    struct MapDumb *mapping = va_arg(args,struct MapDumb *);
    assert(mapping->handle == cursor_allocations);
    mapping->offset = (uint64_t)(mapping->handle-1)*64*64*4;
  } else if (request == DRM_DESTROY_DUMB) {
    const uint32_t *handle = va_arg(args,uint32_t *);
    assert(*handle > 0 && *handle <= cursor_allocations);
    ++cursor_releases;
  } else if (request == DRM_CURSOR) {
    const struct CursorRequest *cursor = va_arg(args,struct CursorRequest *);
    assert(cursor->crtc == 7);
    if (cursor->flags == DRM_CURSOR_MOVE) {
      assert(!cursor->handle && cursor->x >= 0 && cursor->y >= 0);
      ++cursor_moves;
      if (cursor_move_error) { va_end(args); errno = EINVAL; return -1; }
    } else if (cursor->handle) {
      assert(cursor->flags == DRM_CURSOR_BO && cursor->width == 64 && cursor->height == 64 &&
             cursor->handle <= cursor_allocations);
      ++cursor_installs;
      cursor_enabled = true;
    } else {
      assert(cursor->flags == DRM_CURSOR_BO && cursor_enabled);
      ++cursor_hides;
      if (cursor_hide_error) { va_end(args); errno = EIO; return -1; }
      cursor_enabled = false;
    }
  } else if (request == DRM_PAGE_FLIP) {
    const struct Flip *flip = va_arg(args,struct Flip *);
    assert(flip->crtc == 7 && flip->flags == DRM_FLIP_EVENT && flip->token);
    assert(flip->framebuffer == 10 || flip->framebuffer == 11 || flip->framebuffer == 12);
    ++flips;
    if (flip->framebuffer == 10 && complete_restore) notify(flip->token,7);
  } else if (request == DRM_SET_CRTC) {
    const struct Crtc *crtc = va_arg(args,struct Crtc *);
    assert(crtc->framebuffer == 10 && crtc->id == 7 && crtc->connector_count == 1);
    ++restored;
  } else {
    assert(request == DRM_REMOVE_FB);
    const uint32_t *frame = va_arg(args,uint32_t *);
    assert(*frame == 11 || *frame == 12);
    ++removed;
  }
  va_end(args);
  return 0;
}

static struct DisplayKms *make_display(void) {
  assert(!pipe2(events,O_CLOEXEC|O_NONBLOCK));
  struct DisplayKms *display = calloc(1,sizeof *display);
  assert(display);
  *display = (struct DisplayKms){
    .fd=events[0],.monotonic=true,.original={.id=7,.framebuffer=10},.active=10,
    .connector_count=1,.connectors={8},.framebuffers={11,12},
  };
  return display;
}

static void check_pixels(const struct BootPanel *panel,void *context) {
  assert(reading && panel->width == READ_WIDTH && panel->height == READ_HEIGHT &&
         panel->bytes == 4 && panel->stride == READ_PITCH && panel->rotation == 270);
  assert(panel->red.offset == 16 && panel->green.offset == 8 && panel->blue.offset == 0);
  uint32_t color;
  memcpy(&color,panel->pixels+2*panel->stride+3*panel->bytes,sizeof color);
  assert(color == *(const uint32_t *)context);
}

static void verify_capture(void) {
  struct DisplayKms *display = make_display();
  display->original.mode.hdisplay=READ_WIDTH;
  display->original.mode.vdisplay=READ_HEIGHT;
  assert(!display_kms_read(display,270,check_pixels,NULL));
  uint32_t colors[] = {0x123456,0x89abcd};
  struct GraphicsScanout layout = {.offset=READ_OFFSET,.pitch=READ_PITCH,.format=GFX_SCANOUT_XRGB};
  size_t bytes = READ_OFFSET+READ_HEIGHT*READ_PITCH;
  for (unsigned i=0; i<GFX_SCANOUT_SLOTS; ++i) {
    int dma = memfd_create("scanout-fixture",MFD_CLOEXEC);
    assert(dma >= 0 && !ftruncate(dma,(off_t)bytes-READ_PITCH));
    assert(!retain_readable(dma,&layout,READ_WIDTH,READ_HEIGHT).length);
    assert(!ftruncate(dma,(off_t)bytes));
    assert(pwrite(dma,&colors[i],sizeof colors[i],READ_OFFSET+2*READ_PITCH+3*4) == sizeof colors[i]);
    display->readable[i] = retain_readable(dma,&layout,READ_WIDTH,READ_HEIGHT);
    assert(display->readable[i].length && !close(dma));
  }
  for (unsigned slot=0; slot<GFX_SCANOUT_SLOTS; ++slot) {
    assert(display_kms_queue(display,slot));
    assert(!display_kms_read(display,270,check_pixels,NULL));
    notify(display->pending,7);
    assert(display_kms_finish(display,NULL));
    retry_reads=1;
    assert(display_kms_read(display,270,check_pixels,&colors[slot]));
    assert(!reading && !retry_reads && read_starts == slot*2+1 && read_ends == slot*2+1);
    colors[slot]^=0x1234;
    assert(pwrite(display->readable[slot].fd,&colors[slot],4,READ_OFFSET+2*READ_PITCH+3*4)==4);
    assert(display_kms_read(display,270,check_pixels,&colors[slot]));
    assert(map_count==slot+1 && read_starts==2*(slot+1) && read_ends==read_starts);
  }
  fail_read=true;
  assert(!display_kms_read(display,270,check_pixels,NULL));
  assert(!display->readable[GFX_SCANOUT_SLOTS-1].mapping);
  int read_fd = display->readable[0].fd;
  display_kms_close(display);
  assert(fcntl(read_fd,F_GETFD) == -1 && errno == EBADF);
  assert(!close(events[1]));
  puts("DRM/KMS 取樣核對活動緩衝區、列間距、偏移、同步及描述元釋放。");
}

static void verify_cursor(void) {
  struct DisplayKms *display = make_display();
  display->original.mode.hdisplay = 1920;
  display->original.mode.vdisplay = 1080;
  cursor_store = memfd_create("cursor-fixture",MFD_CLOEXEC);
  assert(cursor_store >= 0);
  struct DesktopCursor cursor = {300,240,0xe9ab73,0x151b25,POINTER_ARROW};
  unsigned prior_flips = flips;
  assert(display_kms_cursor(display,&cursor,true) == CURSOR_PREPARED);
  assert(cursor_allocations == 1 && !cursor_enabled && !cursor_moves && !cursor_installs);
  uint32_t image[64*64];
  assert(pread(cursor_store,image,sizeof image,0) == sizeof image);
  assert(image[0] == 0xffe9ab73 && image[1] == 0);
  assert(image[15*64] == 0xffe9ab73 && image[15*64+1] == 0xff151b25 &&
         image[15*64+7] == 0xffe9ab73 && image[15*64+8] == 0 && image[16*64] == 0);

  assert(display_kms_cursor(display,&cursor,false) == CURSOR_HARDWARE);
  assert(cursor_enabled && cursor_moves == 1 && cursor_installs == 1 && flips == prior_flips);
  assert(display_kms_cursor(display,&cursor,false) == CURSOR_HARDWARE);
  assert(cursor_moves == 1 && cursor_installs == 1);
  ++cursor.x;
  assert(display_kms_cursor(display,&cursor,false) == CURSOR_HARDWARE);
  assert(cursor_moves == 2 && cursor_allocations == 1 && cursor_installs == 1 && flips == prior_flips);
  cursor.fill ^= 0xffffff;
  assert(display_kms_cursor(display,&cursor,false) == CURSOR_HARDWARE);
  assert(cursor_moves == 2 && cursor_allocations == 2 && cursor_installs == 2 && cursor_releases == 1);

  assert(display_kms_cursor(display,NULL,false) == CURSOR_SOFTWARE);
  assert(!cursor_enabled && !display_kms_cursor_visible(display) && cursor_hides == 1);
  assert(display_kms_cursor(display,&cursor,false) == CURSOR_HARDWARE);
  assert(cursor_allocations == 2 && cursor_moves == 3 && cursor_installs == 3);
  cursor_hide_error = cursor_move_error = true;
  ++cursor.y;
  assert(display_kms_cursor(display,&cursor,false) == CURSOR_FAILED && cursor_enabled);
  cursor_hide_error = cursor_move_error = false;
  assert(display_kms_cursor(display,&cursor,false) == CURSOR_SOFTWARE && !cursor_enabled);
  unsigned prior_moves = cursor_moves;
  assert(display_kms_cursor(display,&cursor,false) == CURSOR_SOFTWARE && cursor_moves == prior_moves);
  display_kms_close(display);
  assert(cursor_allocations == cursor_releases && !close(events[1]));

  display = make_display();
  display->original.mode.hdisplay = 1920;
  display->original.mode.vdisplay = 1080;
  cursor_wrong_pitch = true;
  assert(display_kms_cursor(display,&cursor,false) == CURSOR_SOFTWARE);
  assert(cursor_allocations == 3 && cursor_allocations == cursor_releases && flips == prior_flips);
  display_kms_close(display);
  assert(!close(events[1]));

  display = make_display();
  display->original.mode.hdisplay = 1920;
  display->original.mode.vdisplay = 1080;
  cursor_wrong_pitch = false;
  assert(display_kms_cursor(display,&cursor,false) == CURSOR_HARDWARE);
  for (int shape=POINTER_TEXT;shape<POINTER_SHAPES;shape++) {
    cursor.shape=(enum CursorShape)shape;
    unsigned allocations=cursor_allocations;
    assert(display_kms_cursor(display,&cursor,false)==CURSOR_HARDWARE);
    assert(cursor_allocations==allocations+1);
    assert(pread(cursor_store,image,sizeof image,allocations*sizeof image)==sizeof image);
    for (int y=0;y<16;y++) for (int x=0;x<16;x++) {
      unsigned pixel=cursor_pixel(cursor.shape,x,y);
      assert(image[y*64+x]==(pixel ? 0xff000000u|(pixel==1 ? cursor.outline : cursor.fill) : 0));
    }
    ++cursor.x;
    assert(display_kms_cursor(display,&cursor,false)==CURSOR_HARDWARE);
    assert(cursor_allocations==allocations+1);
  }
  assert(display_kms_queue(display,0));
  unsigned prior_restores = restored, prior_hides = cursor_hides;
  clock_ms += KMS_FLIP_TIMEOUT_MS;
  display_kms_close(display);
  assert(restored == prior_restores+1 && cursor_hides == prior_hides+1 && !cursor_enabled);
  assert(cursor_allocations == cursor_releases && !close(events[1]) && !close(cursor_store));
  puts("DRM/KMS 游標保留 ARGB 與透明邊緣，移動只提交游標，停用及錯誤可回到軟體。");
}

int main(void) {
  struct DisplayKms *display = make_display();
  assert(display_kms_pending_fd(display) == -1);
  assert(display_kms_queue(display,0));
  assert(display_kms_pending_fd(display) == events[0] && flips == 1 && display->active == 10);
  assert(!display_kms_queue(display,1) && flips == 1);
  assert(display_kms_wait_ms(display,clock_ms,600) == KMS_FLIP_TIMEOUT_MS);
  struct KmsVblank result = {0};
  assert(display_kms_process(display,POLLIN,clock_ms,&result) == KMS_FLIP_WAITING);
  notify(display->pending-1,7);
  notify(display->pending,8);
  assert(display_kms_process(display,POLLIN,clock_ms,&result) == KMS_FLIP_WAITING && !result.sequence);
  notify(display->pending,7);
  assert(display_kms_process(display,POLLIN,clock_ms,&result) == KMS_FLIP_DONE);
  assert(display->active == 11 && result.sequence == 1 && result.timestamp_ns == 12000345000ull);
  assert(!display_kms_queue(display,0));
  assert(display_kms_queue(display,1));
  notify(display->pending,0);
  assert(display_kms_finish(display,&result) && display->active == 12 && result.sequence == 2);
  complete_restore = true;
  display_kms_close(display);
  assert(!close(events[1]));
  assert(flips == 3 && restored == 0 && removed == 2);

  display = make_display();
  assert(display_kms_queue(display,0));
  clock_ms += KMS_FLIP_TIMEOUT_MS;
  assert(display_kms_wait_ms(display,clock_ms,80) == 0);
  assert(display_kms_process(display,0,clock_ms,&result) == KMS_FLIP_ERROR);
  assert(!display_kms_queue(display,1));
  display_kms_close(display);
  assert(!close(events[1]));
  assert(flips == 4 && restored == 1 && removed == 4);

  display = make_display();
  assert(display_kms_queue(display,0));
  struct Event broken = {DRM_EVENT_FLIP,1};
  assert(write(events[1],&broken,sizeof broken) == sizeof broken);
  assert(display_kms_process(display,POLLIN,clock_ms,&result) == KMS_FLIP_ERROR);
  assert(display_kms_process(display,POLLHUP,clock_ms,&result) == KMS_FLIP_ERROR);
  clock_ms += KMS_FLIP_TIMEOUT_MS;
  display_kms_close(display);
  assert(!close(events[1]));
  assert(restored == 2 && removed == 6);
  puts("DRM 翻轉順序、完成事件辨識、逾時與原 framebuffer 還原測試通過。");
  verify_capture();
  verify_cursor();
}
