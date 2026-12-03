// 確認 X server 已將本次指定的 DRM render node 交給用戶端。
#include <stdbool.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xcb/dri3.h>

int main(int argc, char **argv) {
    struct stat node;
    if (argc != 2 || stat(argv[1], &node) != 0 || !S_ISCHR(node.st_mode))
        return 1;

    alarm(4);
    int screen_number = 0;
    xcb_connection_t *connection = xcb_connect(NULL, &screen_number);
    bool available = false;
    if (!xcb_connection_has_error(connection)) {
        xcb_screen_iterator_t screen = xcb_setup_roots_iterator(xcb_get_setup(connection));
        for (; screen.rem && screen_number > 0; --screen_number)
            xcb_screen_next(&screen);
        const xcb_query_extension_reply_t *extension = xcb_get_extension_data(connection, &xcb_dri3_id);
        if (screen.rem && extension && extension->present) {
            xcb_dri3_open_cookie_t request = xcb_dri3_open(connection, screen.data->root, 0);
            xcb_dri3_open_reply_t *reply = xcb_dri3_open_reply(connection, request, NULL);
            if (reply) {
                int *fds = xcb_dri3_open_reply_fds(connection, reply);
                for (unsigned i = 0; i < reply->nfd; ++i) {
                    struct stat received;
                    available = reply->nfd == 1 && fstat(fds[i], &received) == 0 &&
                                S_ISCHR(received.st_mode) && received.st_rdev == node.st_rdev;
                    close(fds[i]);
                }
                free(reply);
            }
        }
    }
    xcb_disconnect(connection);
    return available ? 0 : 1;
}
