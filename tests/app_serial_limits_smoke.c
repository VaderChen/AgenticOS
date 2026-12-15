/* 以 Linux 桌面實際使用的序列收發器驗證大型腳本、文件與套件，不保留整份封包副本。 */
#undef NDEBUG
#include "../kernel/kernel.h"
#include "../linux/webview/protocol.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static uint8_t header[] = {0xa5, 0x5a, 'h', 255, 255, 0, 0, 0, 4};
static size_t read_at, written, delivered;
static int receive_byte(void) {
    if (read_at < sizeof header) return header[read_at++];
    size_t pos = read_at - sizeof header;
    if (pos >= WEB_MAX_SCRIPT) return -1;
    read_at++;
    return pos == WEB_MAX_SCRIPT - 1 ? '!' : 's';
}
static void emit_byte(uint8_t byte) {
    assert(written < sizeof header + APP_MANIFEST_LIMIT);
    assert(byte == (written < sizeof header ? header[written] : 'm'));
    written++;
}
const Hardware hal = {.read_byte = receive_byte, .write_byte = emit_byte};
size_t length(const char *text) { return strlen(text); }
void on_frame(char type, const char *text) {
    assert(type == header[2] && strlen(text) == WEB_MAX_SCRIPT);
    assert(text[0] == 's' && text[WEB_MAX_SCRIPT - 1] == '!');
    delivered++;
}
int main(void) {
    assert(APP_MANIFEST_LIMIT == 67108864 && WEB_MAX_DOCUMENT == 67108864 && WEB_MAX_SCRIPT == 67108864);
    for (unsigned i = 0; i < 2; i++) {
        header[2] = i ? 'b' : 'h';
        read_at = 0;
        while (read_at < sizeof header + WEB_MAX_SCRIPT) serial_poll();
        assert(delivered == i + 1);
    }
    header[2] = APP_IMPORT_FRAME;
    char *manifest = malloc(APP_MANIFEST_LIMIT + 2);
    assert(manifest);
    memset(manifest, 'm', APP_MANIFEST_LIMIT + 1);
    manifest[APP_MANIFEST_LIMIT + 1] = 0;
    send_frame(APP_IMPORT_FRAME, manifest);
    assert(!written);
    manifest[APP_MANIFEST_LIMIT] = 0;
    send_frame(APP_IMPORT_FRAME, manifest);
    assert(written == sizeof header + APP_MANIFEST_LIMIT);
    free(manifest);
    return 0;
}
