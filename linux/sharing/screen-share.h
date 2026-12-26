#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <poll.h>
#include "../input/clipboard.h"
#include "../shell/desktop-scans.h"
#include "../graphics/damage.h"

enum { SCREEN_SHARE_PACKET_BYTES = 8 };
struct ScreenShare {
  int channel;
  char pairing_id[28];
  unsigned pairing_bytes;
  bool keys[DESKTOP_SCAN_COUNT], requested, patches, force, connected, replying;
  unsigned buttons, width, height, encoder;
  struct DamageRegions damage;
  uint8_t *pixels, *spare;
  unsigned idle_requests;
  uint64_t clip_revision;
  uint64_t clip_deadline;
  size_t clip_read,clip_need,clip_total,clip_sent,clip_size;
  unsigned clip_kind;
  char *clip_data;
  char clip[CLIPBOARD_CAPACITY];
  unsigned char input[SCREEN_SHARE_PACKET_BYTES], output[SCREEN_SHARE_PACKET_BYTES];
  size_t received, header_sent, pixels_sent, pixel_bytes;
};

bool screen_share_receiving_attachment(void);
unsigned screen_share_attachment_percent(void);
bool screen_share_key_held(unsigned key);
bool screen_share_remote_input(void);
bool linux_physical_key_held(unsigned key);
void screen_share_close(struct ScreenShare *share);
void screen_share_presented(struct ScreenShare *share,const struct DamageRegions *updates);
struct pollfd screen_share_waiter(const struct ScreenShare *share);
void screen_share_poll(struct ScreenShare *share,short events,bool reset_peer);
