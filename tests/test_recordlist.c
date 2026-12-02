#include <stdio.h>
#include <string.h>

#include "recordlist.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

int main(void)
{
    RecordList list;
    recordlist_init(&list);
    CHECK(list.count == 0);
    CHECK(list.items == NULL);
    CHECK(recordlist_find(&list, "nope") == -1);

    CHECK(recordlist_add(&list, "b.wav", NULL));
    CHECK(recordlist_add(&list, "a.wav", NULL));
    CHECK(recordlist_add(&list, "c.wav", NULL));
    CHECK(list.count == 3);
    CHECK(recordlist_find(&list, "a.wav") == 1);

    recordlist_sort(&list);
    CHECK(strcmp(recordlist_name(&list, 0), "a.wav") == 0);
    CHECK(strcmp(recordlist_name(&list, 1), "b.wav") == 0);
    CHECK(strcmp(recordlist_name(&list, 2), "c.wav") == 0);

    recordlist_remove(&list, 1);
    CHECK(list.count == 2);
    CHECK(recordlist_find(&list, "b.wav") == -1);
    CHECK(recordlist_find(&list, "c.wav") == 1);

    recordlist_remove(&list, -1); /* ignored */
    recordlist_remove(&list, 99); /* ignored */
    CHECK(list.count == 2);

    recordlist_clear(&list);
    CHECK(list.count == 0);
    CHECK(recordlist_add(&list, "again.wav", NULL));
    CHECK(list.count == 1);
    recordlist_free(&list);
    CHECK(list.count == 0);

    /* A5: two entries with the same display name but distinct stable keys
     * remain distinct for find/remove (SAF duplicate display names). */
    recordlist_init(&list);
    CHECK(recordlist_add(&list, "ASREC_same.wav", "doc-id-2"));
    CHECK(recordlist_add(&list, "ASREC_same.wav", "doc-id-1"));
    recordlist_sort(&list);
    CHECK(list.count == 2);
    CHECK(strcmp(recordlist_key(&list, 0), "doc-id-1") == 0);
    CHECK(strcmp(recordlist_key(&list, 1), "doc-id-2") == 0);
    int idx = recordlist_find(&list, "doc-id-2");
    CHECK(idx == 1);
    CHECK(strcmp(recordlist_name(&list, idx), "ASREC_same.wav") == 0);
    recordlist_remove(&list, idx);
    CHECK(list.count == 1);
    CHECK(strcmp(recordlist_key(&list, 0), "doc-id-1") == 0);
    CHECK(recordlist_find(&list, "doc-id-2") == -1);
    recordlist_free(&list);

    /* A5: deleting a middle entry by key keeps the other keys aligned (no
     * index drift between name and key). */
    recordlist_init(&list);
    CHECK(recordlist_add(&list, "ASREC_a.wav", "key-a"));
    CHECK(recordlist_add(&list, "ASREC_b.wav", "key-b"));
    CHECK(recordlist_add(&list, "ASREC_c.wav", "key-c"));
    recordlist_sort(&list);
    int mid = recordlist_find(&list, "key-b");
    CHECK(mid == 1);
    recordlist_remove(&list, mid);
    CHECK(list.count == 2);
    CHECK(strcmp(recordlist_key(&list, 0), "key-a") == 0);
    CHECK(strcmp(recordlist_name(&list, 0), "ASREC_a.wav") == 0);
    CHECK(strcmp(recordlist_key(&list, 1), "key-c") == 0);
    CHECK(strcmp(recordlist_name(&list, 1), "ASREC_c.wav") == 0);
    CHECK(recordlist_find(&list, "key-a") == 0);
    CHECK(recordlist_find(&list, "key-c") == 1);
    CHECK(recordlist_find(&list, "key-b") == -1);
    recordlist_free(&list);

    if (failures == 0) {
        printf("test_recordlist: PASS\n");
        return 0;
    }
    fprintf(stderr, "test_recordlist: %d failure(s)\n", failures);
    return 1;
}
