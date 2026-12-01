#ifndef AGENTICOS_APP_SDK_H
#define AGENTICOS_APP_SDK_H
#include <stdio.h>
/* 傳回給系統的視圖須符合 .aosapp 的 view 欄位格式。 */
static inline int agenticos_present(const char *view_json) {
    return puts("AGENTICOS/VIEW/1") < 0 || puts(view_json) < 0;
}
#endif
