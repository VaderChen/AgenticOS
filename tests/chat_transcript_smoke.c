/* 確認本機 WebView 分段同步、JSON 跳脫和滾動不重送全文。 */
#undef NDEBUG
#include "../kernel/desktop.c"
#include <assert.h>

int main(void) {
    home_mode=HOME_AGENT;
    strcpy(active,"smoke");
    history[0].role='u';
    strcpy(history[0].text,"繁體中文\n\"\\\t");
    count=1;
    transcript.serial=5;
    char *data=transcript_data(true);
    assert(data && strstr(data,"繁體中文\\u000a\\\"\\\\\\u0009") && strstr(data,"\"first\":0"));
    free(data);
    transcript_scroll(-96);
    data=transcript_data(false);
    assert(data && strstr(data,"\"first\":1,\"dy\":-96,\"messages\":[]"));
    free(data);
    transcript.serial++;
    data=transcript_data(false);
    assert(data && strstr(data,"\"first\":0,\"dy\":0"));
    free(data);

    /* 模擬跨區塊的長回答，重設與新一輪對話都不能沿用過期的偏移量。 */
    const size_t prefix=128*1024;
    RichBlock *a=calloc(1,sizeof *a+prefix+1),*b=calloc(1,sizeof *b+256);
    assert(a && b);
    memset(a->text,'x',prefix);
    a->used=prefix;
    count=2;
    history[1].role='a';
    history[1].reply.first=history[1].reply.last=a;
    stream=true;
    transcript.serial++;
    data=transcript_data(false);
    assert(data && strlen(data)>prefix);
    free(data);
    history[1].reply.last=a->next=b;
    b->previous=a;
    strcpy(b->text,"中文");
    b->used=strlen(b->text);
    transcript.serial++;
    data=transcript_data(false);
    assert(data && strlen(data)<256 && strstr(data,"\"append\":1,\"stream\":1,\"content\":\"中文\""));
    printf("原文 %zu 位元組，追加後的 JSON 封包 %zu 位元組\n",prefix+b->used,strlen(data));
    free(data);
    transcript.reset_tail=true;
    history[1].reply.first=b;
    b->previous=NULL;
    strcpy(b->text,"修訂");
    b->used=strlen(b->text);
    transcript.serial++;
    data=transcript_data(false);
    assert(data && strstr(data,"\"append\":0,\"stream\":1,\"content\":\"修訂\""));
    free(data);
    stream=false;
    transcript.serial++;
    data=transcript_data(false);
    assert(data && strstr(data,"\"copy\":1,\"append\":1,\"stream\":0,\"content\":\"\""));
    free(data);
    chat_branch.revision=9;
    chat_branch.outputs[1].total=2;
    strcpy(chat_branch.outputs[1].name,"報告.md");
    static uint32_t pixels[CHAT_IMAGE_SIDE*CHAT_IMAGE_SIDE];
    chat_branch.images[1].pixels=pixels;
    chat_branch.images[1].parts=CHAT_IMAGE_PARTS;
    strcpy(chat_branch.images[1].path,"/private/photo.png");
    chat_branch.images[1].pixels[0]=0xff0000;
    data=transcript_data(false);
    assert(data && strstr(data,"\"messages\":[]") && strstr(data,"報告.md") &&
           strstr(data,"\"more\":1") && strstr(data,"\"image\":") && !strstr(data,"/private"));
    free(data);
    data=transcript_thumbnail("9 1");
    assert(data && !strncmp(data,"/wAA",4));
    free(data);
    transcript_scroll(96);
    data=transcript_data(false);
    assert(data && !strstr(data,"assets"));
    free(data);
    chat_branch.revision=0;
    incomplete_reply.text.first=b;
    incomplete_reply.truncated=true;
    data=transcript_data(false);
    assert(data && strstr(data,"\"preview\":\"修訂\"") && strstr(data,"\"limit\":") && !strstr(data,"報告.md"));
    free(data);
    free(a);
    free(b);
}
