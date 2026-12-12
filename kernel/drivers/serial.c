#include "../kernel.h"
enum { LIMIT = 16384 };
#ifdef AGENTICOS_LINUX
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
    hal.write_byte(0xa5);
    hal.write_byte(0x5a);
    hal.write_byte(type);
    hal.write_byte(n & 255);
    hal.write_byte(n >> 8);
    for (size_t i = 0; i < n; i++)
        hal.write_byte(text[i]);
}
void serial_poll(void) {
    static uint8_t stage, type;
    static unsigned size, used;
    static char payload[RECEIVE_LIMIT + 1];
    for (unsigned i = 0; i < 2048; i++) {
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
            used = 0;
            if (size > (type == 'h' ? RECEIVE_LIMIT : LIMIT))
                stage = 0;
            else if (!size) {
                on_frame(type, "");
                stage = 0;
            } else
                stage = 5;
            break;
        case 5:
            payload[used++] = b;
            if (used == size) {
                payload[size] = 0;
                on_frame(type, payload);
                stage = 0;
            }
            break;
        }
    }
}
