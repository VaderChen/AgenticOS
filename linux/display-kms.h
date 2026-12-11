#pragma once
#include "graphics/protocol.h"
#include <stdbool.h>
#include <stdint.h>

struct DisplayKms;
struct KmsVblank { uint64_t timestamp_ns; uint32_t sequence; };
struct DisplayKms *display_kms_open(const char *card,unsigned width,unsigned height);
bool display_kms_buffer(struct DisplayKms *,unsigned slot,int dma,const struct GraphicsScanout *);
bool display_kms_flip(struct DisplayKms *,unsigned slot,struct KmsVblank *);
void display_kms_close(struct DisplayKms *);
