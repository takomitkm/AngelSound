#ifndef ANGELSOUND_RECORDLIST_H
#define ANGELSOUND_RECORDLIST_H

#include <stdbool.h>

typedef struct {
    char *name; /* display name (may be truncated for UI) */
    char *key;  /* stable identity: full filename (desktop) or document URI */
} RecordEntry;

typedef struct {
    RecordEntry *items;
    int count;
} RecordList;

void recordlist_init(RecordList *list);
void recordlist_free(RecordList *list);
/* name is the display name; key is the stable identity. Passing NULL for
 * key makes it identical to name (legacy callers). */
bool recordlist_add(RecordList *list, const char *name, const char *key);
void recordlist_remove(RecordList *list, int index);
void recordlist_clear(RecordList *list);
void recordlist_sort(RecordList *list);
int recordlist_find(const RecordList *list, const char *key);
const char *recordlist_name(const RecordList *list, int index);
const char *recordlist_key(const RecordList *list, int index);

#endif /* ANGELSOUND_RECORDLIST_H */