#include "system.h"
/* 開機 CPU 上的核心工作採合作式輪詢，每輪各執行一次，之後由 HAL 等待硬體事件。 */
enum { MAX_TASKS = 8 };
typedef struct {
    const char *name;
    void (*run)(void);
    uint64_t turns, milliseconds;
} Task;
static Task tasks[MAX_TASKS];
static unsigned count, current = MAX_TASKS;
bool task_register(const char *name, void (*run)(void)) {
    if (count >= MAX_TASKS || !name || !run)
        return false;
    tasks[count++] = (Task){.name = name, .run = run};
    return true;
}
void task_list(char *out, size_t capacity) {
    append(out, capacity, "TASK  STATE  TURNS  RUN_MS");
    for (unsigned i = 0; i < count; i++) {
        append(out, capacity, "\n");
        append(out, capacity, tasks[i].name);
        append(out, capacity, current == i ? "  running  " : "  ready  ");
        append_u64(out, capacity, tasks[i].turns);
        append(out, capacity, "  ");
        append_u64(out, capacity, tasks[i].milliseconds);
    }
}
void scheduler_run(void) {
    for (;;) {
        for (unsigned i = 0; i < count; i++) {
            current = i;
            uint64_t start = hal.millis();
            tasks[i].turns++;
            tasks[i].run();
            tasks[i].milliseconds += hal.millis() - start;
        }
        current = MAX_TASKS;
        hal.idle();
    }
}
