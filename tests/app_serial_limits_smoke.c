/* 以 Linux 桌面實際使用的序列收發器測試跨多次輪詢的大型 WebView 腳本與套件。 */
#undef NDEBUG
#include "../kernel/kernel.h"
#include "../linux/webview/protocol.h"
#include <assert.h>
#include <string.h>

static uint8_t packet[5 + APP_MANIFEST_LIMIT];
static size_t read_at, written, delivered;
static char program[WEB_MAX_SCRIPT + 1];

static int receive_byte(void) {
    return read_at < written ? packet[read_at++] : -1;
}
static void emit_byte(uint8_t byte) {
    assert(written < sizeof packet);
    packet[written++] = byte;
}
const Hardware hal = {.read_byte = receive_byte, .write_byte = emit_byte};
size_t length(const char *text) { return strlen(text); }
void on_frame(char type, const char *text) {
    assert(type == 'h' && strcmp(program, text) == 0);
    delivered++;
}
int main(void) {
    memset(program, 's', sizeof program - 1);
    program[sizeof program - 2] = '!';
    const uint8_t header[] = {0xa5, 0x5a, 'h', WEB_MAX_SCRIPT & 255, WEB_MAX_SCRIPT >> 8};
    memcpy(packet, header, sizeof header);
    memcpy(packet + sizeof header, program, WEB_MAX_SCRIPT);
    written = sizeof header + WEB_MAX_SCRIPT;
    while (read_at < written) serial_poll();
    assert(delivered == 1);

    static char manifest[APP_MANIFEST_LIMIT + 1];
    memset(manifest, 'm', sizeof manifest - 1);
    written = 0;
    send_frame(APP_IMPORT_FRAME, manifest);
    assert(written == sizeof packet && packet[2] == APP_IMPORT_FRAME);
    assert((packet[3] | (packet[4] << 8)) == APP_MANIFEST_LIMIT);
    assert(memcmp(packet + 5, manifest, APP_MANIFEST_LIMIT) == 0);
    return 0;
}
