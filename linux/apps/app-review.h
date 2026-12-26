#pragma once
#include <stdbool.h>

/* 成功時保存已驗證的套件內容，直到使用者確認或關閉視窗。 */
bool app_review_offer(char *summary,char *body);
void app_review_close(void);
void app_review_draw(int w,int h);
void app_review_tap(int x,int y,int w,int h);
bool app_review_key(unsigned key,bool down);
