// Apple 的 C 函式庫負責一般記憶體操作。保留核心的字串與字元處理。
#define memset aos_core_memset
#define memcpy aos_core_memcpy
#include "../../kernel/runtime.c"
