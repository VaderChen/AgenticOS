/* 模擬分頁配置，核對串流擴充、跨區塊 UTF-8 與失敗後原資料。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static size_t pages_live;
static bool deny;
void *allocate_pages(size_t pages) {
    if (deny) return NULL;
    size_t *p = malloc(pages*4096+sizeof(size_t));
    assert(p);
    *p = pages;
    pages_live += pages;
    memset(p+1,0x77,pages*4096);
    return p+1;
}
bool release_pages(void *ptr) {
    size_t *p = (size_t *)ptr - 1;
    pages_live -= *p;
    free(p);
    return true;
}
bool linux_host_fullscreen_supported(void) { return true; }
int main(void) {
    /* 圖片第一段才配置，無效資料或切頁時應回收。 */
    count=2;
    history[1].role='a';
    chat_branch.index[1]=5;
    chat_branch.revision=7;
    strcpy(active,"sample");
    char part[13000]="sample\t7\t5\t0\t/tmp/test.png\t";
    char *payload=part+strlen(part);
    memset(payload,'A',12800);
    deny=true;
    chat_image_frame(part);
    assert(!pages_live && !chat_branch.images[1].parts && !chat_branch.images[1].pixels);
    deny=false;
    payload[12799]='!';
    chat_image_frame(part);
    assert(!pages_live && !chat_branch.images[1].pixels);
    payload[12799]='A';
    chat_image_frame(part);
    assert(pages_live==16 && chat_branch.images[1].parts==1);
    chat_image_frame(part);
    assert(pages_live==16);
    chat_images_clear();
    chat_images_clear();
    assert(!pages_live && !chat_branch.images[1].pixels && !chat_branch.images[1].parts);
    RichMessage msg = {0};
    rich_append(&msg,"一");
    assert(pages_live == 1 && msg.first == msg.last && !strcmp(msg.first->text,"一"));
    uint64_t id = msg.last->layout_id;
    char *text = malloc(2*RICH_BLOCK_BYTES+1);
    assert(text);
    memset(text,'x',2*RICH_BLOCK_BYTES);
    text[5000] = 0;
    deny = true;
    rich_append(&msg,text);
    assert(msg.incomplete && pages_live == 1 && !strcmp(msg.last->text,"一"));
    deny = false;
    rich_append(&msg,text);
    assert(pages_live == 2 && msg.first == msg.last && msg.last->layout_id == id && msg.last->used == 5003);
    rich_clear(&msg);
    assert(!pages_live && !msg.incomplete && !msg.first && !msg.last);
    text[5000] = 'x';
    text[RICH_BLOCK_BYTES-1] = 0;
    rich_append(&msg,text);
    rich_append(&msg,"棋局");
    assert(msg.first != msg.last && msg.first->used == RICH_BLOCK_BYTES-1 && pages_live == 6);
    assert(!strcmp(msg.last->text,"棋局") && msg.last->layout_id != msg.first->layout_id);
    text[5000] = 0;
    rich_append(&msg,text);
    assert(msg.first->next == msg.last && msg.last->previous == msg.first && msg.last->used == 5006);
    rich_clear(&msg);
    assert(!pages_live);
    memset(text,'x',2*RICH_BLOCK_BYTES);
    text[2*RICH_BLOCK_BYTES] = 0;
    text[12000] = '\n';
    rich_append(&msg,text);
    assert(msg.first->used == 12001 && msg.last->next == NULL);
    size_t bytes=0;
    for (RichBlock *b = msg.first; b; b=b->next) {
        assert(!memcmp(b->text,text+bytes,b->used) && !b->text[b->used]);
        bytes += b->used;
    }
    assert(bytes==2*RICH_BLOCK_BYTES);
    free(text);
    rich_clear(&msg);
    assert(!pages_live);
    puts("短回覆 1 頁、跨頁擴充、記憶體不足保留原文與 UTF-8 邊界通過");
}
