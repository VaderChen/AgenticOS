#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
bool app_document_archive_drop(unsigned slot,const char *const *paths,size_t count,bool commit);
bool app_document_busy(void);
void app_document_request(unsigned id,const char *request);
void app_document_spreadsheet_request(unsigned id,const char *request);
void app_document_spreadsheet_open_path(unsigned id,const char *path);
void app_document_office_request(unsigned id,const char *request);
void app_document_office_open_path(unsigned id,const char *path);
void app_document_image_request(unsigned id,const char *request);
void app_document_rea_request(unsigned id,const char *request);
void app_document_frame_request(unsigned id);
void app_document_local_request(unsigned id,const char *request,bool analysis);
void app_document_storage_request(unsigned id);
void app_document_log_request(unsigned id,const char *request);
void app_document_regex_request(unsigned id,const char *request);
enum DailyPage { DAILY_CALENDAR, DAILY_WEATHER, DAILY_CONTACTS, DAILY_TASKS, DAILY_INVENTORY, DAILY_LENDING, DAILY_HABITS, DAILY_DAYBOOK, DAILY_MATTER, DAILY_OCCASIONS, DAILY_PACKING, DAILY_SHOPPING, DAILY_NONE };
void app_document_daily_request(unsigned id,const char *request,enum DailyPage page);
void app_document_spatial_request(unsigned id,const char *request);
void app_document_mail_request(unsigned id,const char *request);
enum DocumentKind { DOCUMENT_TEXT, DOCUMENT_IMAGE, DOCUMENT_TABLE };
void app_document_open_path(unsigned id,const char *path,enum DocumentKind kind);
void app_document_archive_request(unsigned id,const char *request,const char *path);
void app_document_uart_request(unsigned id,const char *request);
void app_document_poll(void);
void app_document_reset(void);
void app_document_mirror_clipboard(void);
int app_document_fd(void);
short app_document_events(void);

void app_document_bind(unsigned slot);

const char *app_document_basename(unsigned slot);
