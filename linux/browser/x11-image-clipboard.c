#define _GNU_SOURCE
#include "image-wire.h"
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

enum { CHUNK_BYTES = 32*1024, MAX_SENDERS = 4, IMPORT_MS = 2500, OFFER_MS = 5000 };
static Display *display;
static Window owner;
static Atom clipboard, png, targets, incr, property;
static int input = STDIN_FILENO, output = STDOUT_FILENO;
static struct {
  uint8_t *data;
  size_t length;
  uint64_t until;
} offer;
static struct Transfer {
  Window window;
  Atom property;
  size_t offset;
} senders[MAX_SENDERS];
static struct {
  Window window;
  bool incremental;
  uint8_t *data;
  size_t length, capacity;
  uint64_t until;
} fetch;

static uint64_t millis(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC,&ts);
  return (uint64_t)ts.tv_sec*1000+(uint64_t)ts.tv_nsec/1000000;
}
static bool read_exact(uint8_t *data,size_t length) {
  while (length) {
    ssize_t n = read(input,data,length);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return false;
    data += n;
    length -= (size_t)n;
  }
  return true;
}
static void write_exact(const uint8_t *data,size_t length) {
  while (length) {
    ssize_t n = write(output,data,length);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) exit(0);
    data += n;
    length -= (size_t)n;
  }
}
static void reply(uint8_t opcode,const uint8_t *data,size_t length) {
  uint8_t header[IMAGE_HEADER_BYTES];
  image_wire_header(header,opcode,(uint32_t)length);
  write_exact(header,sizeof header);
  write_exact(data,length);
}
static void erase(uint8_t *data,size_t length) {
  if (data) {
    explicit_bzero(data,length);
    free(data);
  }
}
static void end_sender(struct Transfer *sender) {
  Window window = sender->window;
  *sender = (struct Transfer){0};
  for (unsigned i = 0; i < MAX_SENDERS; ++i)
    if (senders[i].window == window) return;
  XSelectInput(display,window,NoEventMask);
}
static void clear_offer(void) {
  if (!offer.data) return;
  if (XGetSelectionOwner(display,clipboard) == owner)
    XSetSelectionOwner(display,clipboard,None,CurrentTime);
  for (unsigned i = 0; i < MAX_SENDERS; ++i) {
    if (!senders[i].window) continue;
    XDeleteProperty(display,senders[i].window,senders[i].property);
    end_sender(&senders[i]);
  }
  XFlush(display);
  erase(offer.data,offer.length);
  offer.data = NULL;
  offer.length = 0;
}
static void finish_fetch(const uint8_t *data,size_t length) {
  XDestroyWindow(display,fetch.window);
  XFlush(display);
  if (data && image_wire_png(data,length)) reply(IMAGE_DATA,data,length);
  else reply(IMAGE_EMPTY,NULL,0);
  erase(fetch.data,fetch.capacity);
  memset(&fetch,0,sizeof fetch);
}
static void start_fetch(void) {
  Window source = XGetSelectionOwner(display,clipboard);
  if (!source || source == owner || fetch.window) {
    reply(IMAGE_EMPTY,NULL,0);
    return;
  }
  /* 每次轉換使用新視窗，逾時後的事件無法混入下一次匯入。 */
  fetch.window = XCreateSimpleWindow(display,DefaultRootWindow(display),0,0,1,1,0,0,0);
  fetch.until = millis()+IMPORT_MS;
  XSelectInput(display,fetch.window,PropertyChangeMask);
  XConvertSelection(display,clipboard,png,property,fetch.window,CurrentTime);
  XFlush(display);
}
static bool append_chunk(const uint8_t *data,size_t length) {
  if (length > IMAGE_MAX_BYTES-fetch.length) return false;
  if (fetch.length+length > fetch.capacity) {
    size_t capacity = fetch.capacity ? fetch.capacity*2 : CHUNK_BYTES;
    if (capacity < fetch.length+length) capacity = fetch.length+length;
    if (capacity > IMAGE_MAX_BYTES) capacity = IMAGE_MAX_BYTES;
    uint8_t *next = malloc(capacity);
    if (!next) return false;
    if (fetch.length) memcpy(next,fetch.data,fetch.length);
    erase(fetch.data,fetch.capacity);
    fetch.data = next;
    fetch.capacity = capacity;
  }
  memcpy(fetch.data+fetch.length,data,length);
  fetch.length += length;
  return true;
}
static void read_selection(void) {
  Atom type = None;
  int format = 0;
  unsigned long items = 0, remaining = 0;
  uint8_t *data = NULL;
  int status = XGetWindowProperty(display,fetch.window,property,0,(IMAGE_MAX_BYTES+3)/4,
                                  True,AnyPropertyType,&type,&format,&items,&remaining,&data);
  if (status != Success || remaining) finish_fetch(NULL,0);
  else if (fetch.incremental) {
    if (type != png || format != 8) finish_fetch(NULL,0);
    else if (!items) finish_fetch(fetch.data,fetch.length);
    else if (!append_chunk(data,items)) finish_fetch(NULL,0);
  } else if (type == incr && format == 32 && items == 1 &&
             *(const unsigned long *)data <= IMAGE_MAX_BYTES) {
    fetch.incremental = true;
  } else if (type == png && format == 8) finish_fetch(data,items);
  else finish_fetch(NULL,0);
  if (data) XFree(data);
}
static bool start_sender(Window window,Atom destination) {
  struct Transfer *free_slot = NULL;
  for (unsigned i = 0; i < MAX_SENDERS; ++i) {
    struct Transfer *sender = &senders[i];
    if (sender->window == window && sender->property == destination) return false;
    if (!sender->window) free_slot = sender;
  }
  if (!free_slot) return false;
  *free_slot = (struct Transfer){window,destination,0};
  XSelectInput(display,window,PropertyChangeMask | StructureNotifyMask);
  unsigned long size = offer.length;
  XChangeProperty(display,window,destination,incr,32,PropModeReplace,(const uint8_t *)&size,1);
  return true;
}
static void handle_selection_request(const XSelectionRequestEvent *request) {
  XEvent event = {0};
  event.xselection = (XSelectionEvent){.type=SelectionNotify,.display=display,.requestor=request->requestor,
    .selection=request->selection,.target=request->target,.time=request->time};
  Atom destination = request->property ? request->property : request->target;
  if (offer.data && request->selection == clipboard) {
    if (request->target == targets) {
      const Atom supported[] = {targets,png};
      XChangeProperty(display,request->requestor,destination,XA_ATOM,32,PropModeReplace,
                      (const uint8_t *)supported,sizeof supported/sizeof *supported);
      event.xselection.property = destination;
    } else if (request->target == png) {
      if (offer.length <= CHUNK_BYTES) {
        XChangeProperty(display,request->requestor,destination,png,8,PropModeReplace,
                        offer.data,(int)offer.length);
        event.xselection.property = destination;
      } else if (start_sender(request->requestor,destination)) event.xselection.property = destination;
    }
  }
  XSendEvent(display,request->requestor,False,NoEventMask,&event);
  XFlush(display);
}
static void handle_property(const XPropertyEvent *event) {
  if (event->state == PropertyNewValue) {
    if (fetch.incremental && event->window == fetch.window && event->atom == property) read_selection();
    return;
  }
  for (unsigned i = 0; i < MAX_SENDERS; ++i) {
    struct Transfer *sender = &senders[i];
    if (sender->window != event->window || sender->property != event->atom) continue;
    size_t bytes = offer.length-sender->offset;
    if (bytes > CHUNK_BYTES) bytes = CHUNK_BYTES;
    XChangeProperty(display,sender->window,sender->property,png,8,PropModeReplace,
                    offer.data+sender->offset,(int)bytes);
    sender->offset += bytes;
    if (!bytes) end_sender(sender);
    XFlush(display);
    break;
  }
}
static void xevent(void) {
  XEvent event;
  XNextEvent(display,&event);
  switch (event.type) {
    case SelectionRequest: handle_selection_request(&event.xselectionrequest); break;
    case SelectionClear:
      if (event.xselectionclear.selection == clipboard && XGetSelectionOwner(display,clipboard) != owner)
        clear_offer();
      break;
    case SelectionNotify:
      if (event.xselection.requestor == fetch.window && event.xselection.selection == clipboard &&
          event.xselection.target == png) {
        if (event.xselection.property == property) read_selection();
        else finish_fetch(NULL,0);
      }
      break;
    case PropertyNotify: handle_property(&event.xproperty); break;
    case DestroyNotify:
      for (unsigned i = 0; i < MAX_SENDERS; ++i)
        if (senders[i].window == event.xdestroywindow.window) senders[i] = (struct Transfer){0};
      break;
  }
}
static bool command(void) {
  uint8_t header[IMAGE_HEADER_BYTES];
  if (!read_exact(header,sizeof header)) return false;
  size_t length = image_wire_u32(header+1);
  if (header[0] == IMAGE_GET && !length) start_fetch();
  else if (header[0] == IMAGE_CLEAR && !length) clear_offer();
  else if (header[0] == IMAGE_PUT && length && length <= IMAGE_MAX_BYTES) {
    clear_offer();
    uint8_t *data = malloc(length);
    if (!data) return false;
    if (!read_exact(data,length)) {
      erase(data,length);
      return false;
    }
    if (image_wire_png(data,length)) {
      XSetSelectionOwner(display,clipboard,owner,CurrentTime);
      if (XGetSelectionOwner(display,clipboard) == owner) {
        offer.data = data;
        offer.length = length;
        offer.until = millis()+OFFER_MS;
        reply(IMAGE_ACK,NULL,0);
        return true;
      }
    }
    erase(data,length);
    reply(IMAGE_EMPTY,NULL,0);
  } else return false;
  return true;
}
static bool connect_channel(const char *path) {
  struct sockaddr_un address = {.sun_family=AF_UNIX};
  if (strlen(path) >= sizeof address.sun_path) return false;
  strcpy(address.sun_path,path);
  int fd = socket(AF_UNIX,SOCK_STREAM | SOCK_CLOEXEC,0);
  if (fd < 0) return false;
  if (connect(fd,(struct sockaddr *)&address,sizeof address) < 0) {
    close(fd);
    return false;
  }
  input = output = fd;
  return true;
}
/* Chromium 可能在分段傳輸期間關閉提出請求的視窗。 */
static int xerror(Display *connection,XErrorEvent *event) {
  (void)connection;
  (void)event;
  return 0;
}
int main(int argc,char **argv) {
  if (argc > 2 || (argc == 2 && !connect_channel(argv[1]))) return 1;
  display = XOpenDisplay(NULL);
  if (!display) return 1;
  XSetErrorHandler(xerror);
  signal(SIGPIPE,SIG_IGN);
  owner = XCreateSimpleWindow(display,DefaultRootWindow(display),0,0,1,1,0,0,0);
  clipboard = XInternAtom(display,"CLIPBOARD",False);
  png = XInternAtom(display,"image/png",False);
  targets = XInternAtom(display,"TARGETS",False);
  incr = XInternAtom(display,"INCR",False);
  property = XInternAtom(display,"AGENTICOS_CHROME_IMAGE",False);
  reply(IMAGE_READY,NULL,0);
  struct pollfd ready[] = {{input,POLLIN,0},{ConnectionNumber(display),POLLIN,0}};
  for (;;) {
    uint64_t now = millis();
    if (offer.data && now >= offer.until) clear_offer();
    if (fetch.window && now >= fetch.until) finish_fetch(NULL,0);
    for (unsigned n = 0; n < 32 && XPending(display); ++n) xevent();
    uint64_t until = offer.data ? offer.until : 0;
    if (fetch.window && (!until || fetch.until < until)) until = fetch.until;
    now = millis();
    int wait = XPending(display) ? 0 : !until ? -1 : now < until ? (int)(until-now) : 0;
    int events = poll(ready,2,wait);
    if (events < 0 && errno == EINTR) continue;
    if (events < 0 || (ready[1].revents & (POLLERR|POLLHUP|POLLNVAL)) ||
        (ready[0].revents && !command())) break;
  }
  erase(offer.data,offer.length);
  erase(fetch.data,fetch.capacity);
  XCloseDisplay(display);
  return 0;
}
