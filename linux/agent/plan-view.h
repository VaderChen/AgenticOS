#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { PLAN_COMPARE_FRAME = 0x12, PLAN_ORIGIN_FRAME = 0x13, PLAN_REPORT_FRAME = 0x14, PLAN_BATCH_PROGRESS_FRAME = 0x15,
       PLAN_RETRY_FRAME = 0x16, PLAN_EVIDENCE_FRAME = 0x17, PLAN_BUDGET_FRAME = 0x1a,
       PLAN_QUESTION_FRAME = 0x27 };
void plan_view_frame(char type,const char *s);
void plan_view_open(void), plan_view_close(void), plan_view_draw(int w,int h);
bool plan_view_tap(int x,int y,int w,int h);
bool plan_question_open(void);
bool plan_question_input_hit(int x,int y,int w,int h);
char *plan_editor(void);
bool plan_find(void);
bool plan_input_hit(int x,int y,int w,int h);
void plan_submit(void);
bool plan_active(void);
void plan_evidence_frame(const char *text);
void plan_evidence_scroll(int lines,int w,int h);
void plan_evidence_hover(int x,int y,int w,int h);
bool plan_evidence_motion(int y,bool down,int w,int h);
bool plan_evidence_key(unsigned key,bool down,int w,int h);
void plan_evidence_tick(uint64_t now);

const char *plan_widget_progress(int *done,int *total);
