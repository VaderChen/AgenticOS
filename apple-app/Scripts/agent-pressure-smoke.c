/* 所有工作須在第一筆回覆送達前送出請求，確認等待 I/O 不會卡住其他工作。 */
#include <assert.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

enum { WORKERS = 4 };
static int requests[2], replies[WORKERS][2];

static void *sample(void *arg) {
    unsigned char id = *(unsigned char *)arg, reply;
    assert(write(requests[1], &id, 1) == 1);
    assert(read(replies[id][0], &reply, 1) == 1 && reply == id);
    return NULL;
}

int main(void) {
    pthread_t threads[WORKERS];
    unsigned char ids[WORKERS];
    assert(!pipe(requests));
    for (int i = 0; i < WORKERS; ++i) {
        ids[i] = (unsigned char)i;
        assert(!pipe(replies[i]));
        assert(!pthread_create(&threads[i], NULL, sample, &ids[i]));
    }
    unsigned mask = 0;
    for (int i = 0; i < WORKERS; ++i) {
        struct pollfd ready = {requests[0], POLLIN, 0};
        assert(poll(&ready, 1, 3000) == 1);
        unsigned char id;
        assert(read(requests[0], &id, 1) == 1 && id < WORKERS);
        mask |= 1u << id;
    }
    assert(mask == (1u << WORKERS) - 1);
    for (int i = WORKERS - 1; i >= 0; --i) {
        assert(write(replies[i][1], &ids[i], 1) == 1);
        assert(!pthread_join(threads[i], NULL));
    }
    puts("AOS_GUEST_IO_PASS");
    return 0;
}
