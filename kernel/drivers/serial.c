#include "../kernel.h"
enum { LIMIT = 16384 };
#ifdef AGENTICOS_LINUX
#include <stdlib.h>
#include "../../linux/webview/protocol.h"
enum { RECEIVE_LIMIT = WEB_MAX_SCRIPT };
#else
enum { RECEIVE_LIMIT = LIMIT };
#endif
void send_frame(char type, const char *text) {
    size_t n = length(text);
    size_t max = LIMIT;
#ifdef AGENTICOS_LINUX
    if (type == APP_IMPORT_FRAME)
        max = APP_MANIFEST_LIMIT;
#endif
    if (n > max)
        return;
    uint8_t header[9] = {0xa5, 0x5a, (uint8_t)type, 255, 255};
    unsigned h = 5;
    if (n >= 0xffff) {
        for (unsigned shift = 0; shift < 32; shift += 8)
            header[h++] = (uint8_t)(n >> shift);
    } else {
        header[3] = n & 255;
        header[4] = n >> 8;
    }
#ifdef AGENTICOS_LINUX
    if (hal.write_frame) {
        hal.write_frame(header,h,text,(unsigned)n);
        return;
    }
#endif
    for (unsigned i = 0; i < h; i++)
        hal.write_byte(header[i]);
    for (size_t i = 0; i < n; i++)
        hal.write_byte(text[i]);
}
void serial_poll(void) {
    static uint8_t stage, type;
    static unsigned size, used;
    static char small[LIMIT + 1];
    static char *payload = small;
    for (unsigned i = 0; i < (stage == 5 && size > LIMIT ? 262144u : 2048u); i++) {
        int value = hal.read_byte();
        if (value < 0)
            break;
        uint8_t b = value;
        switch (stage) {
        case 0:
            if (b == 0xa5)
                stage = 1;
            break;
        case 1:
            stage = b == 0x5a ? 2 : (b == 0xa5);
            break;
        case 2:
            type = b;
            stage = 3;
            break;
        case 3:
            size = b;
            stage = 4;
            break;
        case 4:
            size |= (unsigned)b << 8;
#ifdef AGENTICOS_LINUX
            if (size == 0xffff && (type == 'h' || type == 'b')) {
                size = 0;
                stage = 6;
                break;
            }
            goto ready;
        case 6: case 7: case 8: case 9:
            size |= (unsigned)b << (8 * (stage - 6));
            if (++stage < 10) break;
        ready:
#endif
            used = 0;
            if (size > ((type == 'h' || type == 'b') ? RECEIVE_LIMIT : LIMIT))
                stage = 0;
#ifdef AGENTICOS_LINUX
            else if (size > LIMIT) {
                payload = malloc(size + 1);
                stage = payload ? 5 : 10;
            }
#endif
            else if (!size) {
                on_frame(type, "");
                stage = 0;
            } else
                stage = 5;
            break;
        case 10:
            if (++used == size) { payload = small; stage = 0; }
            break;
        case 5:
            payload[used++] = b;
            if (used == size) {
                payload[size] = 0;
                on_frame(type, payload);
#ifdef AGENTICOS_LINUX
                if (payload != small) free(payload);
                payload = small;
#endif
                stage = 0;
            }
            break;
        }
    }
}
