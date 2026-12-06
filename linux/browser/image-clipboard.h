#pragma once
#include <stdbool.h>
#include <stdint.h>

enum BrowserImageResult {
  BROWSER_IMAGE_UNCHANGED, BROWSER_IMAGE_READY, BROWSER_IMAGE_IMPORTED,
  BROWSER_IMAGE_PASTE_READY, BROWSER_IMAGE_IMPORT_FAILED, BROWSER_IMAGE_PASTE_FAILED
};
void browser_image_attach(int fd);
void browser_image_close(void);
void browser_image_revoke(uint64_t now);
void browser_image_invalidate(uint64_t now);
int browser_image_fd(void);
short browser_image_events(void);
bool browser_image_available(void);
bool browser_image_importing(void);
bool browser_image_pasting(void);
bool browser_image_import(uint64_t now);
bool browser_image_paste(uint64_t now);
enum BrowserImageResult browser_image_poll(uint64_t now,bool foreground);
