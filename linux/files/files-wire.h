#pragma once
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static inline bool file_wire_numbers(char *text, uint64_t *out, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    char *value = strsep(&text,"\t"), *end;
    if (!value || *value < '0' || *value > '9') return false;
    errno = 0;
    unsigned long long number = strtoull(value,&end,10);
    if (*end || errno == ERANGE) return false;
    out[i] = number;
  }
  return !text;
}
