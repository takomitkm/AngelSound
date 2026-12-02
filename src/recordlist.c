#include "recordlist.h"

#include <stdlib.h>
#include <string.h>

static int cmp_key(const void *a, const void *b)
{
    const RecordEntry *ea = (const RecordEntry *)a;
    const RecordEntry *eb = (const RecordEntry *)b;
    const char *ka = ea->key != NULL ? ea->key : ea->name;
    const char *kb = eb->key != NULL ? eb->key : eb->name;
    return strcmp(ka != NULL ? ka : "", kb != NULL ? kb : "");
}

static char *dup_string(const char *s)
{
    if (s == NULL) {
        s = "";
    }
    size_t len = strlen(s) + 1;
    char *copy = malloc(len);
    if (copy != NULL) {
        memcpy(copy, s, len);
    }
    return copy;
}

void recordlist_init(RecordList *list)
{
    list->items = NULL;
    list->count = 0;
}

void recordlist_free(RecordList *list)
{
    for (int i = 0; i < list->count; i++) {
        free(list->items[i].name);
        free(list->items[i].key);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
}

bool recordlist_add(RecordList *list, const char *name, const char *key)
{
    RecordEntry *grown =
        realloc(list->items, sizeof(RecordEntry) * (size_t)(list->count + 1));
    if (grown == NULL) {
        return false;
    }
    list->items = grown;
    char *name_copy = dup_string(name);
    char *key_copy = key != NULL ? dup_string(key) : dup_string(name);
    if (name_copy == NULL || key_copy == NULL) {
        free(name_copy);
        free(key_copy);
        return false;
    }
    list->items[list->count].name = name_copy;
    list->items[list->count].key = key_copy;
    list->count++;
    return true;
}

void recordlist_remove(RecordList *list, int index)
{
    if (index < 0 || index >= list->count) {
        return;
    }
    free(list->items[index].name);
    free(list->items[index].key);
    memmove(&list->items[index], &list->items[index + 1],
            sizeof(RecordEntry) * (size_t)(list->count - index - 1));
    list->count--;
}

void recordlist_clear(RecordList *list)
{
    recordlist_free(list);
}

void recordlist_sort(RecordList *list)
{
    if (list->count > 1) {
        qsort(list->items, (size_t)list->count, sizeof(RecordEntry), cmp_key);
    }
}

int recordlist_find(const RecordList *list, const char *key)
{
    if (key == NULL) {
        return -1;
    }
    for (int i = 0; i < list->count; i++) {
        const char *k = list->items[i].key != NULL ? list->items[i].key : list->items[i].name;
        if (k != NULL && strcmp(k, key) == 0) {
            return i;
        }
    }
    return -1;
}

const char *recordlist_name(const RecordList *list, int index)
{
    if (index < 0 || index >= list->count) {
        return NULL;
    }
    return list->items[index].name;
}

const char *recordlist_key(const RecordList *list, int index)
{
    if (index < 0 || index >= list->count) {
        return NULL;
    }
    const RecordEntry *e = &list->items[index];
    return e->key != NULL ? e->key : e->name;
}
