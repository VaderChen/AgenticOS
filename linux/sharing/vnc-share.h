#pragma once
#include <stdbool.h>
#include <poll.h>

enum { VNC_SHARE_FRAME = 0x04, VNC_SHARE_WAITERS = 2 };
#define VNC_SHARE_APP_ID "utilities.vnc-share"

void vnc_share_open(void);
void vnc_share_close(void);
void vnc_share_draw(int width);
void vnc_share_tap(int x,int y,int width);
bool vnc_share_key(unsigned key,bool down);
void vnc_share_waiters(struct pollfd *waiters);
void vnc_share_poll(const struct pollfd *waiters,bool available);
struct DamageRegions;
void vnc_share_presented(const struct DamageRegions *);
bool vnc_share_capturing(void);
bool vnc_share_sharing(void);
