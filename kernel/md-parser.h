#pragma once
#include "third_party/md4c/md4c.h"

/* text_bytes 保護已保存的排版；record_bytes 非零時也能比對整份文件的區塊描述。 */
typedef struct {
    unsigned record_bytes, text_bytes, paragraph_start;
    unsigned char records[16384];
    char text[16384];
    void (*layout)(void *state, int restore);
} RichParsePrefix;

static inline void rich_prefix_reset(RichParsePrefix *prefix) {
    prefix->record_bytes = 0;
    prefix->text_bytes = 0;
}

unsigned rich_plain_paragraph_end(const char *s, unsigned start, unsigned n);
int rich_parse(const char *s, unsigned n, const MD_PARSER *parser, void *state);
int rich_parse_cached(const char *s, unsigned n, const MD_PARSER *parser, void *state,
                      RichParsePrefix *prefix);
