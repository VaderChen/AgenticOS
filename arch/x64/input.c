/* i8042 與 PS/2 分層參考 Linux serio/i8042 與 input/mouse/psmouse-base。 */
#include "../../kernel/kernel.h"
#include "io.h"
enum { DATA = 0x60, STATUS = 0x64, FULL = 1, BUSY = 2, AUX = 32 };
static bool ready(void) {
    for (unsigned n = 0; n < 100000; n++)
        if (!(in8(STATUS) & BUSY))
            return true;
    return false;
}
static void command(uint8_t cmd) {
    if (ready())
        out8(STATUS, cmd);
}
static void write_data(uint8_t value) {
    if (ready())
        out8(DATA, value);
}
static int read_data(void) {
    for (unsigned n = 0; n < 100000; n++)
        if (in8(STATUS) & FULL)
            return in8(DATA);
    return -1;
}
static void device(bool mouse, uint8_t value) {
    for (int tries = 0; tries < 3; tries++) {
        if (mouse)
            command(0xd4);
        write_data(value);
        if (read_data() != 0xfe)
            return;
    }
}
void ps2_init(void) {
    command(0xad);
    command(0xa7);
    for (int i = 0; i < 64 && (in8(STATUS) & FULL); i++)
        (void)in8(DATA);
    command(0x20);
    int config = read_data();
    command(0x60);
    write_data(((config < 0 ? 0 : config) | 0x40) & ~0x33);
    command(0xae);
    command(0xa8);
    device(false, 0xf4);
    device(true, 0xf6);
    device(true, 0xf4);
}
static void mouse_byte(unsigned byte) {
    static unsigned packet[3], used;
    if (!used && !(byte & 8))
        return;
    packet[used++] = byte;
    if (used < 3)
        return;
    used = 0;
    if (packet[0] & 0xc0)
        return;
    int dx = packet[1] ? (int)packet[1] - ((packet[0] & 16) ? 256 : 0) : 0;
    int dy = packet[2] ? (int)packet[2] - ((packet[0] & 32) ? 256 : 0) : 0;
    on_mouse(dx, -dy, (packet[0] & 1) != 0);
}
void ps2_poll(void) {
    static bool extended;
    for (int i = 0; i < 64; i++) {
        uint8_t status = in8(STATUS);
        if (!(status & FULL))
            break;
        uint8_t byte = in8(DATA);
        if (status & 0xc0)
            continue;
        if (status & AUX)
            mouse_byte(byte);
        else if (byte == 0xe0)
            extended = true;
        else {
            static const uint8_t ext[128] = {
                [28] = KEY_KP_ENTER, [29] = KEY_RIGHT_CTRL, [53] = KEY_KP_DIVIDE,
                [56] = KEY_RIGHT_ALT, [71] = KEY_HOME, [79] = KEY_END, [82] = KEY_INSERT,
                [91] = KEY_LEFT_SUPER, [92] = KEY_RIGHT_SUPER, [72] = KEY_UP,       [73] = KEY_PAGEUP,
                [75] = KEY_LEFT,     [77] = KEY_RIGHT,    [80] = KEY_DOWN,
                [81] = KEY_PAGEDOWN, [83] = KEY_DELETE};
            unsigned key = extended ? ext[byte & 127] : (byte & 127);
            if (key)
                on_key(key, !(byte & 128));
            extended = false;
        }
    }
}
