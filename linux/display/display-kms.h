#pragma once
#include "display-cursor.h"
#include "../graphics/protocol.h"
#include <stdbool.h>
#include <stdint.h>

struct DisplayKms;
struct BootPanel;
struct KmsVblank { uint64_t timestamp_ns; uint32_t sequence; };
enum KmsFlipStatus { KMS_FLIP_WAITING, KMS_FLIP_DONE, KMS_FLIP_ERROR };
struct DisplayKms *display_kms_open(const char *card,unsigned width,unsigned height);
bool display_kms_buffer(struct DisplayKms *,unsigned slot,int dma,const struct GraphicsScanout *);
bool display_kms_queue(struct DisplayKms *,unsigned slot);
int display_kms_pending_fd(const struct DisplayKms *);
unsigned display_kms_wait_ms(const struct DisplayKms *,uint64_t now,unsigned wait_ms);
enum KmsFlipStatus display_kms_process(struct DisplayKms *,short events,uint64_t now,struct KmsVblank *);
bool display_kms_finish(struct DisplayKms *,struct KmsVblank *);
enum CursorOutput display_kms_cursor(struct DisplayKms *,const struct DesktopCursor *,bool defer);
bool display_kms_cursor_visible(const struct DisplayKms *);
bool display_kms_read(struct DisplayKms *,unsigned rotation,
                      void (*read_panel)(const struct BootPanel *,void *),void *context);
void display_kms_close(struct DisplayKms *);
