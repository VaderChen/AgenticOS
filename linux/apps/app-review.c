#define _GNU_SOURCE
#include "app-review.h"
#include "../input/clipboard.h"
#include "../ui/collection.h"
#include "strings.h"
#include "../ui/surface.h"
#include <string.h>
#include <stdlib.h>

enum ReviewAction { COPY_HASH, CANCEL, IMPORT, REVIEW_ACTIONS };
static struct {
  char id[49], revision[11], sha[65], filename[768];
  char names[UI_LANGUAGE_COUNT][161];
  char *manifest;
  unsigned category;
  enum ReviewAction focus;
} review;

static const unsigned categories[] = {
  T_app_category_productivity,T_app_category_utilities,T_app_category_development,
  T_app_category_media,T_app_category_games,T_app_category_other,
};

static bool field(char *out,size_t capacity,const char *text) {
  if (!text || !*text || strlen(text) >= capacity) return false;
  strcpy(out,text);
  return true;
}
bool app_review_offer(char *summary,char *body) {
  char *id = strsep(&summary,"\t"), *revision = strsep(&summary,"\t");
  char *category = strsep(&summary,"\t"), *sha = summary;
  char *filename = strsep(&body,"\n");
  if (!sha || strlen(sha) != 64 || strspn(sha,"0123456789abcdef") != 64 ||
      !category || strlen(category) != 1 || *category < '0' ||
      (unsigned)(*category-'0') >= sizeof categories/sizeof categories[0] ||
      !revision || strspn(revision,"0123456789") != strlen(revision)) return false;
  char names[UI_LANGUAGE_COUNT][sizeof review.names[0]] = {{0}};
  for (unsigned i = 0; i < UI_LANGUAGE_COUNT; ++i) {
    if (!field(names[i],sizeof names[i],strsep(&body,"\n"))) return false;
  }
  if (!body || !*body || strlen(body) > APP_MANIFEST_LIMIT ||
      !id || !*id || strlen(id) >= sizeof review.id ||
      !*revision || strlen(revision) >= sizeof review.revision ||
      !filename || !*filename || strlen(filename) >= sizeof review.filename) return false;

  char *copy = strdup(body);
  if (!copy) return false;
  free(review.manifest);
  review.manifest = copy;
  strcpy(review.id,id);
  strcpy(review.revision,revision);
  strcpy(review.sha,sha);
  strcpy(review.filename,filename);
  memcpy(review.names,names,sizeof names);
  review.category = categories[*category-'0'];
  review.focus = CANCEL;
  window_open(WIN_APP_REVIEW);
  return true;
}
void app_review_close(void) { free(review.manifest); review.manifest = NULL; }

static struct ControlRect action_box(enum ReviewAction action,int w,int h) {
  int x = action == COPY_HASH ? 14 : action == CANCEL ? w-250 : w-128;
  return (struct ControlRect){x,h-47,action == COPY_HASH ? 40 : 114,36};
}
static void act(enum ReviewAction action) {
  if (action == COPY_HASH) clipboard_copy(review.sha);
  else if (action == CANCEL) window_close(WIN_APP_REVIEW);
  else if (review.manifest) {
    if (app_opened() || !window_get(WIN_APPS)->open) app_catalog();
    send_frame(APP_IMPORT_FRAME,review.manifest);
    window_close(WIN_APP_REVIEW);
    window_open(WIN_APPS);
  }
}
void app_review_tap(int x,int y,int w,int h) {
  for (enum ReviewAction action = COPY_HASH; action < REVIEW_ACTIONS; ++action) {
    if (control_contains(action_box(action,w,h),x,y)) { act(action); return; }
  }
}
bool app_review_key(unsigned key,bool down) {
  if (!down) return true;
  if (key == KEY_ESCAPE) act(CANCEL);
  else if (key == KEY_ENTER || key == KEY_KP_ENTER) act(review.focus);
  else if (key == KEY_TAB || key == KEY_RIGHT || key == KEY_LEFT) {
    unsigned step = key == KEY_LEFT ? REVIEW_ACTIONS-1 : 1;
    review.focus = (review.focus+step)%REVIEW_ACTIONS;
    desktop_invalidate();
  }
  return true;
}

static void detail(int y,int right,unsigned title,const char *value) {
  label(25,y,tr(title),DIM,1,180);
  label(184,y,value,INK,1,right);
}
void app_review_draw(int w,int h) {
  control_card(14,12,w-28,h-67);
  label(25,24,review.names[desktop_locale()],INK,2,w-26);
  label(25,62,review.filename,DIM,1,w-26);
  rect(25,87,w-50,1,LINE);
  detail(102,w-26,T_app_review_id,review.id);
  detail(134,w-26,T_app_review_revision,review.revision);
  detail(166,w-26,T_app_review_category,tr(review.category));
  label(25,198,"SHA-256",DIM,1,w-26);
  label(25,220,review.sha,INK,1,w-26);

  static const enum Icon icons[] = {IC_COPY,IC_CLOSE,IC_CHECK};
  static const unsigned captions[] = {T_files_checksum_copy,T_cancel_action,T_import_app};
  for (enum ReviewAction action = COPY_HASH; action < REVIEW_ACTIONS; ++action) {
    struct ControlRect box = action_box(action,w,h);
    if (review.focus == action) rounded(box.x-2,box.y-2,box.w+4,box.h+4,CONTROL_RADIUS,ACCENT);
    if (action == COPY_HASH) control_icon_action(box,icons[action],captions[action],false);
    else control_action(box.x,box.y,box.w,icons[action],tr(captions[action]),action == IMPORT);
  }
}
