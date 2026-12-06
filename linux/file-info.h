#pragma once
#include "collection.h"
#include "files-wire.h"
#include "strings.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum InfoField {
  INFO_LOCATION, INFO_TARGET, INFO_SIZE, INFO_ALLOCATED, INFO_MODIFIED, INFO_CREATED, INFO_ACCESSED,
  INFO_MODE, INFO_OWNER, INFO_GROUP, INFO_LINKS, INFO_INODE, INFO_DEVICE, INFO_TRASHED, INFO_FIELDS
};
static const struct { const char *key; unsigned title; } info_fields[INFO_FIELDS] = {
  [INFO_LOCATION]={"location",T_files_info_location}, [INFO_TARGET]={"target",T_files_info_target},
  [INFO_SIZE]={"size",T_files_info_size}, [INFO_ALLOCATED]={"allocated",T_files_info_allocated},
  [INFO_MODIFIED]={"modified",T_files_info_modified}, [INFO_CREATED]={"created",T_files_info_created},
  [INFO_ACCESSED]={"accessed",T_files_info_accessed}, [INFO_MODE]={"mode",T_files_info_mode},
  [INFO_OWNER]={"owner",T_files_info_owner}, [INFO_GROUP]={"group",T_files_info_group},
  [INFO_LINKS]={"links",T_files_info_links}, [INFO_INODE]={"inode",T_files_info_inode},
  [INFO_DEVICE]={"device",T_io_device}, [INFO_TRASHED]={"trashed",T_files_trash_date},
};
enum InfoUsage { USAGE_BYTES, USAGE_ITEMS, USAGE_ERRORS, USAGE_MOUNTS, USAGE_CYCLES, USAGE_FIELDS };
static const unsigned usage_fields[USAGE_FIELDS] = {
  T_files_info_total,T_files_info_children,T_files_info_scan_errors,
  T_files_info_skipped_mounts,T_files_info_skipped_cycles,
};
enum { USAGE_RANK_LIMIT = 16 };
struct UsageRankItem {
  uint64_t bytes;
  char *name, *label;
  char kind;
};
struct UsageRank {
  char *data;
  int count, top, selected;
  struct UsageRankItem items[USAGE_RANK_LIMIT];
};
enum { DIRECTORY_COMPARE_ROWS = 256 };
struct DirectoryComparison {
  struct { char *path; char kind; } rows[DIRECTORY_COMPARE_ROWS];
  uint64_t differences, unchecked;
  int count, top, visible;
  bool limited;
};
struct TextComparison {
  char *patch;
  uint16_t *offsets;
  size_t count, top, visible;
  bool open, truncated;
};
struct FileComparison {
  char *path, *label;
  struct DirectoryComparison *tree;
  struct TextComparison text;
  uint64_t scanned, total, byte, line, left_size, right_size;
  char outcome;
  bool open, choose_focus;
};
struct FileInfo {
  char *path, *name, *data, *values[INFO_FIELDS];
  const char *permission_stamp;
  struct UsageRank *rank;
  struct FileComparison comparison;
  uint64_t device, inode, usage[USAGE_FIELDS];
  unsigned mode, draft_mode;
  int top, visible, permission_focus;
  char kind;
  char checksum[65];
  unsigned checksum_progress;
  bool checksum_supported, checksum_open, checksum_focus, compare_supported;
  bool trashed, measured, show_rank, editing_mode;
};

static inline void directory_comparison_clear(struct DirectoryComparison *tree) {
  if (!tree) return;
  for (int i = 0; i < tree->count; ++i) free(tree->rows[i].path);
  *tree = (struct DirectoryComparison){0};
}

static inline void text_comparison_clear(struct TextComparison *text) {
  free(text->patch);
  free(text->offsets);
  *text = (struct TextComparison){0};
}

static inline void file_comparison_clear(struct FileComparison *comparison) {
  directory_comparison_clear(comparison->tree);
  free(comparison->tree);
  text_comparison_clear(&comparison->text);
  free(comparison->path);
  free(comparison->label);
  *comparison = (struct FileComparison){0};
}

static inline void usage_rank_free(struct UsageRank *rank) {
  if (!rank) return;
  free(rank->data);
  free(rank);
}

static inline void file_info_free(struct FileInfo *info) {
  if (!info) return;
  free(info->path);
  free(info->name);
  free(info->data);
  file_comparison_clear(&info->comparison);
  usage_rank_free(info->rank);
  free(info);
}

static inline bool file_info_read(struct FileInfo *info, char *header, const char *body) {
  if (!body || !*header || header[1] != '\t' || !strchr("dflbcpso",*header))
    return false;
  uint64_t identity[2];
  if (!file_wire_numbers(header+2,identity,2)) return false;
  char *data = strdup(body);
  if (!data) return false;
  char *values[INFO_FIELDS] = {0}, *cursor = data;
  const char *permission_stamp = NULL;
  bool checksum_supported = false, compare_supported = false;
  uint64_t mode = 0;
  while (cursor && *cursor) {
    char *entry = strsep(&cursor,"\n");
    char *key = strsep(&entry,"\t");
    if (!entry) { free(data); return false; }
    if (!strcmp(key,"checksum")) { checksum_supported = !strcmp(entry,"1"); continue; }
    if (!strcmp(key,"compare")) { compare_supported = !strcmp(entry,"1"); continue; }
    if (!strcmp(key,"edit-mode")) {
      char *value = strsep(&entry,"\t");
      uint64_t bits;
      if (entry && *entry && strlen(entry) <= 112 && !strchr(entry,'\t') &&
          file_wire_numbers(value,&bits,1) && bits <= 0777) {
        permission_stamp = entry;
        mode = bits;
      }
      continue;
    }
    for (int i = 0; i < INFO_FIELDS; ++i) {
      if (!strcmp(key,info_fields[i].key)) { values[i] = entry; break; }
    }
  }
  if (!values[INFO_MODE] || !values[INFO_SIZE] || !values[INFO_ALLOCATED]) {
    free(data);
    return false;
  }
  memcpy(info->values,values,sizeof values);
  free(info->data);
  info->data = data;
  info->kind = *header;
  info->device = identity[0];
  info->inode = identity[1];
  info->checksum_supported = checksum_supported;
  info->compare_supported = compare_supported;
  info->permission_stamp = permission_stamp;
  info->mode = (unsigned)mode;
  return true;
}

static inline unsigned file_info_kind(char kind) {
  switch (kind) {
  case 'd': return T_files_info_folder;
  case 'f': return T_files_info_file;
  case 'l': return T_files_info_symlink;
  case 'b': return T_files_info_block;
  case 'c': return T_files_info_character;
  case 'p': return T_files_info_fifo;
  case 's': return T_files_info_socket;
  default: return T_files_info_special;
  }
}

static inline bool file_info_has_field(const struct FileInfo *info, enum InfoField field) {
  if (field == INFO_SIZE && info->kind == 'd') return false;
  if (field == INFO_TARGET) return info->kind == 'l';
  if (field == INFO_TRASHED) return info->trashed;
  return true;
}

static inline int file_info_count(const struct FileInfo *info) {
  if (info->show_rank) return info->rank->count;
  if (!info->data) return 0;
  int rows = 1;
  for (int field = 0; field < INFO_FIELDS; ++field)
    rows += file_info_has_field(info,(enum InfoField)field);
  return rows + (info->measured ? USAGE_FIELDS : 0);
}

static inline int *file_info_top(struct FileInfo *info) {
  return info->show_rank ? &info->rank->top : &info->top;
}
