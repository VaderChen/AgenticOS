#ifndef AGENTICOS_CONVERSATION_DRAFT_H
#define AGENTICOS_CONVERSATION_DRAFT_H

#include <stdbool.h>
#include <stddef.h>

bool conversation_draft_enabled(void);
void conversation_draft_load(const char *id, char *text, size_t capacity);
bool conversation_draft_save(const char *id, const char *text);

#endif
