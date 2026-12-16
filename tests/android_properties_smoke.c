// 核對穩定的屬性指標、列舉終點、讀取及回呼資料。
#include <assert.h>
#include <stdio.h>
#include <string.h>
struct prop_info { const char *name; };
#define PROP_NAME_MAX 32
#define PROP_VALUE_MAX 92
#include "../scripts/android/bionic-properties.c"

int __system_property_get(const char *key, char *value) {
    assert(!strcmp(key, "ro.build.version.sdk"));
    return snprintf(value, PROP_VALUE_MAX, "%d", 21);
}
static void check(void *arg, const char *name, const char *value, uint32_t serial) {
    assert(!strcmp(name, "ro.build.version.sdk") && !strcmp(value, "21") && !serial);
    ++*(int *)arg;
}
static void visit(const struct prop_info *p, void *arg) {
    char name[PROP_NAME_MAX], value[PROP_VALUE_MAX];
    assert(p == bionic___system_property_find_nth(0));
    assert(bionic___system_property_read(p, name, value) == 2);
    assert(p == bionic___system_property_find(name) && !strcmp(value, "21"));
    bionic___system_property_read_callback(p, check, arg);
}
int main(void) {
    int calls = 0;
    assert(!bionic___system_property_find("unknown"));
    assert(!bionic___system_property_find_nth(1));
    assert(!bionic___system_property_foreach(visit, &calls) && calls == 1);
}
