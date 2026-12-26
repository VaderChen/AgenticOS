#pragma once
#include "../ui/collection.h"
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
enum InfoUsage { USAGE_BYTES, USAGE_ITEMS, USAGE_ERRORS, USAGE_MOUNTS, USAGE_CYCLES,
                 USAGE_LOGICAL, USAGE_REGULAR_ALLOCATED, USAGE_DUPLICATE_LINKS, USAGE_FIELDS };
static const unsigned usage_fields[USAGE_FIELDS] = {
  T_files_info_total,T_files_info_children,T_files_info_scan_errors,
  T_files_info_skipped_mounts,T_files_info_skipped_cycles,
  T_files_info_regular_logical,T_files_info_regular_allocated,T_files_info_duplicate_links,
};
enum { USAGE_RANK_LIMIT = 16 };
struct UsageRankItem {
  uint64_t bytes;
  char *name, *label, *parent;
  char kind;
  unsigned group;
  uint64_t copies;
};
struct UsageRank {
  char *data;
  uint64_t total;
  int count, top, selected;
  struct UsageRankItem items[USAGE_RANK_LIMIT];
};
enum UsageProtocol { USAGE_SUMMARY, USAGE_PROGRESS, USAGE_RANKINGS, USAGE_CATEGORIES, USAGE_AGE_REPORT, USAGE_GROUP_REPORT, USAGE_EMPTY_REPORT, USAGE_SIZE_REPORT, USAGE_ZERO_REPORT, USAGE_STORAGE_REPORT };
enum UsageTab { USAGE_DIRECT, USAGE_FILES, USAGE_TYPES, USAGE_AGES, USAGE_SIZES, USAGE_ZERO_FILES, USAGE_EMPTY, USAGE_DUPLICATES };
enum DuplicateSummary { DUP_GROUPS, DUP_BYTES, DUP_ERRORS, DUP_MOUNTS, DUP_LIMITED, DUP_SHOWN, DUP_FIELDS };
struct UsageLabel { const char *key; unsigned title; };
static const struct UsageLabel usage_types[] = {
  {"images",T_files_usage_images}, {"audio",T_files_usage_audio}, {"video",T_files_usage_video},
  {"documents",T_files_usage_documents}, {"archives",T_files_usage_archives},
  {"packages",T_files_usage_packages}, {"disk-images",T_files_usage_disk_images},
  {"models",T_files_usage_models}, {"code",T_files_usage_code}, {"hard-links",T_files_usage_hard_links},
  {"other",T_files_usage_other}, {"metadata",T_files_usage_metadata},
};
enum { USAGE_TYPE_LIMIT = sizeof usage_types / sizeof usage_types[0],
       USAGE_TYPE_OUTPUT_BYTES = 72*USAGE_TYPE_LIMIT+4 };
struct UsageTypes {
  int count, top;
  struct { uint64_t bytes, items; unsigned title; } rows[USAGE_TYPE_LIMIT];
};
static const struct UsageLabel usage_ages[] = {
  {"week",T_files_usage_age_week}, {"month",T_files_usage_age_month}, {"year",T_files_usage_age_year},
  {"older",T_files_usage_age_older}, {"future",T_files_usage_age_future}, {"unknown",T_files_usage_age_unknown},
};
static const struct UsageLabel usage_sizes[] = {
  {"zero",T_files_usage_size_zero},
  {"under_1m",T_files_usage_size_under_1m},
  {"1m_10m",T_files_usage_size_1m_10m},
  {"10m_100m",T_files_usage_size_10m_100m},
  {"100m_1g",T_files_usage_size_100m_1g},
  {"at_least_1g",T_files_usage_size_at_least_1g},
};
enum { USAGE_SIZE_LIMIT = sizeof usage_sizes / sizeof usage_sizes[0] };
enum { USAGE_AGE_LIMIT = sizeof usage_ages / sizeof usage_ages[0], USAGE_AGE_RANK_LIMIT = 8 };
struct UsageGroups {
  struct UsageTypes buckets;
  uint64_t total;
  struct UsageRank *files[USAGE_TYPE_LIMIT];
  int selected;
  bool open;
};
enum { FILE_USERS_LIMIT = 64, FILE_USER_CWD = 1, FILE_USER_EXE = 2, FILE_USER_MAP = 4 };
struct FileUser {
  uint64_t pid, start, descriptors, roles;
  char name[193];
};
struct FileUsers {
  int count, top, selected;
  uint64_t inaccessible;
  bool limited;
  struct FileUser rows[FILE_USERS_LIMIT];
};
enum { DIRECTORY_COMPARE_ROWS = 256 };
struct DirectoryComparison {
  struct { char *path; char kind; } rows[DIRECTORY_COMPARE_ROWS];
  uint64_t differences, unchecked;
  int count, top, visible;
  bool limited;
};
struct TextDiffRange { unsigned row, line[2]; };
struct TextComparison {
  char *patch;
  uint16_t *offsets;
  struct TextDiffRange *ranges;
  char version[2][160];
  size_t count, top, visible;
  size_t range_count, selected_range;
  bool open, truncated;
};
struct FileComparison {
  char *path, *label;
  struct DirectoryComparison *tree;
  struct TextComparison text;
  uint64_t scanned, total, byte, line, left_size, right_size;
  unsigned entry_progress;
  char outcome;
  bool open, choose_focus, manifest;
};
enum { FILE_XATTR_LIMIT = 32 };
enum SelectionInfoField {
  SELECTED_TOTAL, SELECTED_FILES, SELECTED_FOLDERS, SELECTED_SYMLINKS, SELECTED_OTHER,
  SELECTED_UNAVAILABLE, SELECTED_SIZE, SELECTED_ALLOCATED, SELECTED_FIELDS
};
struct FileXattrs {
  char *data;
  uint64_t total;
  int count;
};
enum { FILE_GROUP_LIMIT = 128 };
struct FileGroups {
  char *data;
  uint64_t current, total;
  int count, top, selected;
  struct { uint64_t id; char *name; } rows[FILE_GROUP_LIMIT];
};
struct FileInfo {
  char *path, *name, *data, *values[INFO_FIELDS];
  char *acl;
  int acl_rows;
  const char *permission_stamp;
  struct UsageRank *rank, *files_rank, *zero_rank, *empty_rank;
  struct UsageRank *duplicates;
  struct UsageGroups *types;
  struct UsageGroups *ages, *sizes;
  enum UsageTab usage_tab;
  struct FileUsers *users;
  uint64_t users_mount;
  struct FileComparison comparison;
  struct FileXattrs xattrs;
  struct FileGroups *groups;
  int usage_count;
  uint64_t device, inode, usage[USAGE_FIELDS];
  uint64_t duplicate_summary[DUP_FIELDS];
  struct {
    uint64_t checked, allocated;
    char *output;
    enum UsageProtocol protocol;
    bool streaming, received;
  } scan;
  unsigned mode, draft_mode;
  unsigned selected_total;
  uint64_t selected[SELECTED_FIELDS];
  bool selected_ready;
  int top, visible, permission_focus;
  char kind;
  char checksum[65];
  unsigned checksum_progress;
  bool checksum_supported, checksum_open, checksum_focus, compare_supported, acl_supported, xattrs_supported;
  bool diff_index;
  bool trashed, measured, show_rank, duplicates_ready, editing_mode;
  bool group_editable, choosing_group;
  bool users_open, users_done, users_after_eject;
};

static inline void directory_comparison_clear(struct DirectoryComparison *tree) {
  if (!tree) return;
  for (int i = 0; i < tree->count; ++i) free(tree->rows[i].path);
  *tree = (struct DirectoryComparison){0};
}

static inline void text_comparison_clear(struct TextComparison *text) {
  free(text->patch);
  free(text->offsets);
  free(text->ranges);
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

static inline void usage_groups_free(struct UsageGroups *ages) {
  if (!ages) return;
  for (int i = 0; i < ages->buckets.count; ++i) usage_rank_free(ages->files[i]);
  free(ages);
}

static inline void file_info_clear_acl(struct FileInfo *info) {
  free(info->acl);
  info->acl = NULL;
  info->acl_rows = 0;
}

static inline bool file_info_read_acl(struct FileInfo *info, const char *body) {
  if (!body || !*body || strlen(body) > 48*1024) return false;
  char *data = strdup(body);
  if (!data) return false;
  int count = 0;
  char *next = data;
  while (next && *next) {
    char *row = strsep(&next,"\n");
    const char *entry = !strncmp(row,"default:",8) ? row+8 : row;
    if ((!strncmp(entry,"user:",5) || !strncmp(entry,"group:",6) ||
         !strncmp(entry,"mask:",5) || !strncmp(entry,"other:",6)) &&
        strcspn(entry,"\t\r") == strlen(entry)) {
      count++;
      continue;
    }
    free(data);
    return false;
  }
  if (!count) { free(data); return false; }
  file_info_clear_acl(info);
  info->acl = data;
  info->acl_rows = count;
  return true;
}

static inline void file_info_clear_xattrs(struct FileInfo *info) {
  free(info->xattrs.data);
  info->xattrs = (struct FileXattrs){0};
}

static inline void file_info_clear_groups(struct FileInfo *info) {
  if (info->groups) {
    free(info->groups->data);
    free(info->groups);
    info->groups = NULL;
  }
  info->choosing_group = false;
}

static inline bool file_info_read_groups(struct FileInfo *info,char *header,const char *body) {
  uint64_t numbers[2];
  if (!body || !file_wire_numbers(header,numbers,2) || numbers[0] > UINT32_MAX ||
      !numbers[1] || numbers[1] > 65537 || strlen(body) > FILE_GROUP_LIMIT*384) return false;
  struct FileGroups *groups = calloc(1,sizeof *groups);
  if (!groups) return false;
  groups->data = strdup(body);
  if (!groups->data) { free(groups); return false; }
  groups->current = numbers[0];
  groups->total = numbers[1];
  groups->selected = -1;
  char *next = groups->data;
  uint64_t expected = groups->total < FILE_GROUP_LIMIT ? groups->total : FILE_GROUP_LIMIT;
  for (int index = 0; (uint64_t)index < expected; ++index) {
    if (!next || !*next) goto invalid;
    char *name = strsep(&next,"\n");
    char *value = strsep(&name,"\t");
    uint64_t id;
    if (!name || !*name || strpbrk(name,"\t\r") ||
        !file_wire_numbers(value,&id,1) || id >= UINT32_MAX ||
        (index && groups->rows[index-1].id >= id)) goto invalid;
    groups->rows[index].id = id;
    groups->rows[index].name = name;
    groups->count++;
    if (id == groups->current) groups->selected = index;
  }
  if (next && *next) goto invalid;
  file_info_clear_groups(info);
  info->groups = groups;
  info->choosing_group = true;
  return true;
invalid:
  free(groups->data);
  free(groups);
  return false;
}

static inline bool file_info_read_xattrs(struct FileInfo *info,char *header,const char *body) {
  uint64_t total;
  if (!body || !file_wire_numbers(header,&total,1) || strlen(body) > FILE_XATTR_LIMIT*780) return false;
  char *data = strdup(body);
  if (!data) return false;
  char *next = data;
  int count = 0;
  while (next && *next) {
    char *name = strsep(&next,"\n");
    char *size = strsep(&name,"\t");
    uint64_t bytes;
    if (++count > FILE_XATTR_LIMIT || !name || !*name || strlen(name) > 765 || strpbrk(name,"\t\r") ||
        (strcmp(size,"-") && (!file_wire_numbers(size,&bytes,1) || bytes > 65536))) {
      free(data);
      return false;
    }
  }
  if ((uint64_t)count != (total < FILE_XATTR_LIMIT ? total : FILE_XATTR_LIMIT)) { free(data); return false; }
  file_info_clear_xattrs(info);
  info->xattrs = (struct FileXattrs){.data=data,.total=total,.count=count};
  return true;
}

static inline void file_info_free(struct FileInfo *info) {
  if (!info) return;
  free(info->path);
  free(info->name);
  free(info->data);
  file_info_clear_acl(info);
  file_info_clear_xattrs(info);
  file_info_clear_groups(info);
  file_comparison_clear(&info->comparison);
  usage_rank_free(info->rank);
  usage_rank_free(info->files_rank);
  usage_rank_free(info->zero_rank);
  usage_rank_free(info->empty_rank);
  usage_rank_free(info->duplicates);
  usage_groups_free(info->types);
  usage_groups_free(info->ages);
  usage_groups_free(info->sizes);
  free(info->users);
  free(info->scan.output);
  free(info);
}

static inline bool file_info_read(struct FileInfo *info, char *header, const char *body) {
  if (!body || !*header || header[1] != '\t' || !strchr("dflbcpso",*header))
    return false;
  uint64_t identity[2];
  if (!file_wire_numbers(header+2,identity,2)) return false;
  char *data = strdup(body);
  if (!data) return false;
  char *values[INFO_FIELDS] = {0}, *cursor = data, *owner_name = NULL, *group_name = NULL;
  const char *permission_stamp = NULL;
  bool checksum_supported = false, compare_supported = false, acl_supported = false, xattrs_supported = false;
  bool diff_index = false, group_editable = false;
  uint64_t mode = 0;
  while (cursor && *cursor) {
    char *entry = strsep(&cursor,"\n");
    char *key = strsep(&entry,"\t");
    if (!entry) { free(data); return false; }
    if (!strcmp(key,"checksum")) { checksum_supported = !strcmp(entry,"1"); continue; }
    if (!strcmp(key,"compare")) { compare_supported = !strcmp(entry,"1"); continue; }
    if (!strcmp(key,"diff_index")) { diff_index = !strcmp(entry,"1"); continue; }
    if (!strcmp(key,"acl")) { acl_supported = !strcmp(entry,"1"); continue; }
    if (!strcmp(key,"xattrs")) { xattrs_supported = !strcmp(entry,"1"); continue; }
    if (!strcmp(key,"edit-group")) { group_editable = !strcmp(entry,"1"); continue; }
    if (!strcmp(key,"owner-name")) { owner_name = entry; continue; }
    if (!strcmp(key,"group-name")) { group_name = entry; continue; }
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
  if (owner_name && *owner_name) values[INFO_OWNER] = owner_name;
  if (group_name && *group_name) values[INFO_GROUP] = group_name;
  memcpy(info->values,values,sizeof values);
  free(info->data);
  file_info_clear_acl(info);
  file_info_clear_xattrs(info);
  info->data = data;
  info->kind = *header;
  info->device = identity[0];
  info->inode = identity[1];
  info->checksum_supported = checksum_supported;
  info->compare_supported = compare_supported;
  info->diff_index = diff_index;
  info->acl_supported = acl_supported;
  info->xattrs_supported = xattrs_supported;
  info->permission_stamp = permission_stamp;
  info->group_editable = group_editable && permission_stamp;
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

static inline struct UsageGroups *file_info_groups(const struct FileInfo *info) {
  if (info->usage_tab == USAGE_TYPES) return info->types;
  if (info->usage_tab == USAGE_SIZES) return info->sizes;
  return info->usage_tab == USAGE_AGES ? info->ages : NULL;
}

static inline struct UsageRank *file_info_rank(const struct FileInfo *info) {
  if (info->usage_tab == USAGE_ZERO_FILES) return info->zero_rank;
  if (info->usage_tab == USAGE_EMPTY) return info->empty_rank;
  if (info->usage_tab == USAGE_DUPLICATES) return info->duplicates;
  struct UsageGroups *groups = file_info_groups(info);
  if (groups) return groups->open ? groups->files[groups->selected] : NULL;
  return info->usage_tab == USAGE_FILES ? info->files_rank : info->rank;
}

static inline struct UsageTypes *file_info_breakdown(const struct FileInfo *info) {
  struct UsageGroups *groups = file_info_groups(info);
  return groups && !groups->open ? &groups->buckets : NULL;
}

static inline int file_info_count(const struct FileInfo *info) {
  if (info->choosing_group) return info->groups ? info->groups->count : 0;
  if (info->selected_total) return info->selected_ready ? SELECTED_FIELDS : 0;
  if (info->users_open) return info->users ? info->users->count : 0;
  if (info->show_rank) {
    const struct UsageTypes *breakdown = file_info_breakdown(info);
    return breakdown ? breakdown->count : file_info_rank(info)->count;
  }
  if (!info->data) return 0;
  int rows = 1;
  for (int field = 0; field < INFO_FIELDS; ++field)
    rows += file_info_has_field(info,(enum InfoField)field);
  return rows + info->acl_rows + (info->measured ? info->usage_count : 0) +
         (info->xattrs.data ? 1 + info->xattrs.count : 0);
}

static inline bool file_info_read_selection(struct FileInfo *info,char *header) {
  uint64_t selected[SELECTED_FIELDS];
  if (!info->selected_total || !file_wire_numbers(header,selected,SELECTED_FIELDS) ||
      selected[SELECTED_TOTAL] != info->selected_total) return false;
  uint64_t remaining = selected[SELECTED_TOTAL];
  for (int field = SELECTED_FILES; field <= SELECTED_UNAVAILABLE; ++field) {
    if (selected[field] > remaining) return false;
    remaining -= selected[field];
  }
  if (remaining || (!selected[SELECTED_FILES] && (selected[SELECTED_SIZE] || selected[SELECTED_ALLOCATED])))
    return false;
  memcpy(info->selected,selected,sizeof selected);
  info->selected_ready = true;
  return true;
}

static inline int *file_info_top(struct FileInfo *info) {
  if (info->choosing_group && info->groups) return &info->groups->top;
  if (info->users_open && info->users) return &info->users->top;
  if (info->show_rank) {
    struct UsageTypes *breakdown = file_info_breakdown(info);
    return breakdown ? &breakdown->top : &file_info_rank(info)->top;
  }
  return &info->top;
}
