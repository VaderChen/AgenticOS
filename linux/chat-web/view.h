#pragma once
#include <stdint.h>
#include <stdbool.h>

/* 對話獨立使用一個 WebView，不佔用應用程式視窗。 */
struct LayerPatch;
struct ChatWebDriver {
    void (*bind)(bool enter);
    bool (*open)(const char *locale,unsigned w,unsigned h);
    void (*close)(void);
    bool (*poll)(unsigned *first,unsigned *length);
    bool (*failed)(void);
    void (*resize)(unsigned w,unsigned h);
    const uint32_t *(*pixels)(unsigned *w,unsigned *h);
    char *(*request)(unsigned *id);
    void (*reply)(unsigned id,const char *text);
    bool (*notify)(void);
    void (*pointer)(unsigned kind,unsigned x,unsigned y);
    void (*hover)(int x,int y);
    void (*visible)(bool visible);
    unsigned (*patches)(struct LayerPatch *,unsigned);
};
extern const struct ChatWebDriver chat_web_driver;
void desktop_chat_install(const struct ChatWebDriver *driver);
