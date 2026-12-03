#pragma once
#include <crypt.h>
#include <string.h>
#include <sys/random.h>
/* musl 的 crypt 回傳內部緩衝區，呼叫端應在下一次呼叫前用完。 */
static inline const char *password_hash(const char *secret) {
    static const char alphabet[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    unsigned char random[16];
    if (getrandom(random, sizeof random, 0) != sizeof random) return NULL;
    char salt[] = "$6$rounds=50000$................";
    for (size_t i = 0; i < sizeof random; ++i)
        salt[sizeof salt - 1 - sizeof random + i] = alphabet[random[i] & 63];
    const char *hash = crypt(secret, salt);
    return hash && !strncmp(hash, salt, sizeof salt - 1) ? hash : NULL;
}
