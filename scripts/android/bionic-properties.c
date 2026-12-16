// 與 bionic_translation 的 libc-misc.c 一起編譯，沿用 libc.c 已提供的唯讀屬性。
// prop_info 位址在行程內固定，不保留呼叫端的字串指標。
#include <stdint.h>
extern int __system_property_get(const char *, char *);
static const struct prop_info properties[] = { { "ro.build.version.sdk" } };

const struct prop_info *bionic___system_property_find_nth(unsigned index)
{
    return index < sizeof properties / sizeof properties[0] ? &properties[index] : NULL;
}

const struct prop_info *bionic___system_property_find(const char *name)
{
    if (!name) return NULL;
    const struct prop_info *p;
    for (unsigned i = 0; (p = bionic___system_property_find_nth(i)); ++i)
        if (!strcmp(p->name, name)) return p;
    return NULL;
}

int bionic___system_property_foreach(void (*visit)(const struct prop_info *, void *), void *cookie)
{
    if (!visit) return -1;
    const struct prop_info *p;
    for (unsigned i = 0; (p = bionic___system_property_find_nth(i)); ++i)
        visit(p, cookie);
    return 0;
}

int bionic___system_property_read(const struct prop_info *p, char *name, char *value)
{
    if (!p) return -1;
    if (name) snprintf(name, PROP_NAME_MAX, "%s", p->name);
    return value ? __system_property_get(p->name, value) : 0;
}

void bionic___system_property_read_callback(const struct prop_info *p,
        void (*read_value)(void *, const char *, const char *, uint32_t), void *cookie)
{
    char value[PROP_VALUE_MAX] = {0};
    if (read_value && bionic___system_property_read(p, NULL, value) >= 0)
        read_value(cookie, p->name, value, 0);
}
