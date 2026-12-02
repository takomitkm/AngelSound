#include <stdio.h>
#include <string.h>

#include "ui_layout.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static bool rect_overlaps(UiRect a, UiRect b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

static const UiButton *find_button(const UiButton *buttons, int count, UiAction action)
{
    for (int i = 0; i < count; i++) {
        if (buttons[i].action == action) {
            return &buttons[i];
        }
    }
    return NULL;
}

int main(void)
{
    const char *files[] = { "a.wav", "b.wav", "c.wav" };
    UiModel m;
    memset(&m, 0, sizeof(m));
    m.files = (const char *const *)files;
    m.file_count = 3;
    m.selected = 0;
    m.input_label = "Input: System default";
    m.folder_label = "Folder: /tmp";
    m.audio_state = AUDIO_STATE_IDLE;

    UiButton buttons[UI_LAYOUT_CAP];
    int count = ui_layout_buttons(&m, buttons, UI_LAYOUT_CAP);
    CHECK(count == 10);

    for (int i = 0; i < count; i++) {
        CHECK(buttons[i].rect.x >= 0);
        CHECK(buttons[i].rect.y >= 0);
        CHECK(buttons[i].rect.x + buttons[i].rect.w <= UI_LOGICAL_W);
        CHECK(buttons[i].rect.y + buttons[i].rect.h <= UI_LOGICAL_H);
    }
    for (int i = 0; i < count; i++) {
        for (int j = i + 1; j < count; j++) {
            CHECK(!rect_overlaps(buttons[i].rect, buttons[j].rect));
        }
    }

    const UiButton *record = find_button(buttons, count, UI_ACTION_RECORD);
    const UiButton *stop = find_button(buttons, count, UI_ACTION_STOP);
    const UiButton *play = find_button(buttons, count, UI_ACTION_PLAY);
    const UiButton *pause = find_button(buttons, count, UI_ACTION_PAUSE);
    const UiButton *resume = find_button(buttons, count, UI_ACTION_RESUME);
    const UiButton *del = find_button(buttons, count, UI_ACTION_DELETE);
    CHECK(record && record->enabled);
    CHECK(stop && !stop->enabled);
    CHECK(play && play->enabled);
    CHECK(pause && !pause->enabled);
    CHECK(resume && !resume->enabled);
    CHECK(del && del->enabled);

    m.audio_state = AUDIO_STATE_RECORDING;
    count = ui_layout_buttons(&m, buttons, UI_LAYOUT_CAP);
    CHECK(!find_button(buttons, count, UI_ACTION_RECORD)->enabled);
    CHECK(find_button(buttons, count, UI_ACTION_STOP)->enabled);
    /* A live take owns the engine: playback, input switching and folder
     * changes are all disabled while recording (A1). */
    CHECK(!find_button(buttons, count, UI_ACTION_PLAY)->enabled);
    CHECK(!find_button(buttons, count, UI_ACTION_PAUSE)->enabled);
    CHECK(!find_button(buttons, count, UI_ACTION_RESUME)->enabled);
    CHECK(!find_button(buttons, count, UI_ACTION_DELETE)->enabled);
    CHECK(!find_button(buttons, count, UI_ACTION_CYCLE_INPUT)->enabled);
    CHECK(!find_button(buttons, count, UI_ACTION_CHOOSE_FOLDER)->enabled);
    /* Browse/About stay usable while recording. */
    CHECK(find_button(buttons, count, UI_ACTION_BROWSE)->enabled);
    CHECK(find_button(buttons, count, UI_ACTION_ABOUT)->enabled);

    m.audio_state = AUDIO_STATE_PLAYING;
    count = ui_layout_buttons(&m, buttons, UI_LAYOUT_CAP);
    CHECK(find_button(buttons, count, UI_ACTION_PAUSE)->enabled);
    CHECK(!find_button(buttons, count, UI_ACTION_RESUME)->enabled);

    m.audio_state = AUDIO_STATE_PAUSED;
    count = ui_layout_buttons(&m, buttons, UI_LAYOUT_CAP);
    CHECK(!find_button(buttons, count, UI_ACTION_PAUSE)->enabled);
    CHECK(find_button(buttons, count, UI_ACTION_RESUME)->enabled);

    m.audio_state = AUDIO_STATE_IDLE;
    m.selected = -1;
    count = ui_layout_buttons(&m, buttons, UI_LAYOUT_CAP);
    CHECK(!find_button(buttons, count, UI_ACTION_PLAY)->enabled);
    CHECK(!find_button(buttons, count, UI_ACTION_DELETE)->enabled);

    m.selected = 0;
    count = ui_layout_buttons(&m, buttons, UI_LAYOUT_CAP);
    record = find_button(buttons, count, UI_ACTION_RECORD);
    CHECK(ui_hit_action(&m, record->rect.x + 5, record->rect.y + 5, NULL) ==
          UI_ACTION_RECORD);
    stop = find_button(buttons, count, UI_ACTION_STOP);
    CHECK(ui_hit_action(&m, stop->rect.x + 5, stop->rect.y + 5, NULL) ==
          UI_ACTION_NONE); /* disabled while idle */

    int selected = -1;
    UiRect list = ui_list_rect();
    CHECK(ui_hit_action(&m, list.x + 10, list.y + ui_row_height() * 1 + 5, &selected) ==
          UI_ACTION_NONE);
    CHECK(selected == 1);

    m.file_count = 0;
    selected = 7;
    CHECK(ui_hit_action(&m, list.x + 10, list.y + 5, &selected) == UI_ACTION_NONE);
    CHECK(selected == 7); /* untouched when there is no row */

    /* clamping */
    char names[30][10];
    const char *many[30];
    for (int i = 0; i < 30; i++) {
        snprintf(names[i], sizeof(names[i]), "f%02d.wav", i);
        many[i] = names[i];
    }
    m.files = (const char *const *)many;
    m.file_count = 30;
    m.selected = 29;
    m.scroll = 0;
    ui_clamp_selection(&m);
    CHECK(m.scroll == 30 - ui_visible_rows());
    m.selected = 0;
    m.scroll = 10;
    ui_clamp_selection(&m);
    CHECK(m.scroll == 0);
    /* D: passive scroll must not be pulled back to the selected row. */
    m.selected = 0;
    m.scroll = 10;
    ui_clamp_scroll(&m);
    CHECK(m.scroll == 10);
    /* Active reveal still brings the selected row into view. */
    m.selected = 29;
    ui_reveal_selection(&m);
    CHECK(m.scroll == 30 - ui_visible_rows());
    m.scroll = 0;
    m.selected = 0;
    ui_clamp_selection(&m);
    CHECK(m.scroll == 0);

    /* D: scroll range boundaries on a 30-row list. */
    {
        int rows = ui_visible_rows();
        m.file_count = 30;
        /* scroll far past the end clamps to the last page */
        m.scroll = 999;
        ui_clamp_scroll(&m);
        CHECK(m.scroll == 30 - rows);
        /* negative scroll clamps to the top */
        m.scroll = -5;
        ui_clamp_scroll(&m);
        CHECK(m.scroll == 0);
        /* selection below the viewport reveals downward to the bottom */
        m.scroll = 0;
        m.selected = 29;
        ui_reveal_selection(&m);
        CHECK(m.scroll == 30 - rows);
        /* selection above the viewport reveals upward to the top */
        m.scroll = 30 - rows;
        m.selected = 0;
        ui_reveal_selection(&m);
        CHECK(m.scroll == 0);
        /* selection already visible: reveal must not move scroll */
        m.scroll = 5;
        m.selected = 5;
        ui_reveal_selection(&m);
        CHECK(m.scroll == 5);
    }
    m.selected = 99;
    ui_clamp_selection(&m);
    CHECK(m.selected == 29);
    m.file_count = 0;
    m.selected = 4;
    ui_clamp_selection(&m);
    CHECK(m.selected == -1 && m.scroll == 0);

    /* clipping */
    char buf[32];
    CHECK(ui_clip_text("short", buf, sizeof(buf), 10) == 5);
    CHECK(strcmp(buf, "short") == 0);
    CHECK(ui_clip_text("abcdefghij", buf, sizeof(buf), 6) == 6);
    CHECK(strcmp(buf, "abc...") == 0);
    CHECK(ui_clip_text("abcdef", buf, 4, 6) == 3);
    CHECK(strcmp(buf, "...") == 0);
    CHECK(ui_clip_text(NULL, buf, sizeof(buf), 5) == 0);

    /* Regression: empty folder, then the first take is recorded.  The list
     * grows to count=1 while the name view is still NULL; the renderer must
     * render an empty range instead of indexing files[0] (real crash:
     * ui_render, SIGSEGV fault addr 0x0, Android 13). */
    {
        UiModel g;
        memset(&g, 0, sizeof(g));
        g.files = NULL;
        g.file_count = 1; /* stale count, no backing array */
        g.selected = 0;
        int first = -1, last = -1;
        CHECK(ui_list_row_range(&g, &first, &last) == 0);
        CHECK(first == 0);
        CHECK(last == 0);

        /* Normal case: the range is the visible slice of the real count. */
        m.file_count = 3;
        m.scroll = 0;
        int f2 = -1, l2 = -1;
        int n2 = ui_list_row_range(&m, &f2, &l2);
        CHECK(n2 == 3);
        CHECK(f2 == 0);
        CHECK(l2 == 3);

        /* Scrolled past the end: the range collapses instead of going out
         * of bounds. */
        m.scroll = 99;
        int f3 = -1, l3 = -1;
        CHECK(ui_list_row_range(&m, &f3, &l3) == 3);
        CHECK(f3 == 3);
        CHECK(l3 == 3);
        m.scroll = 0;

        /* NULL model / NULL out-pointers must be tolerated. */
        CHECK(ui_list_row_range(NULL, NULL, NULL) == 0);
    }

    /* Portrait: taller canvas, list on top, buttons in a grid underneath. */
    int landscape_rows = ui_visible_rows();
    UiRect landscape_list = ui_list_rect();
    ui_set_portrait(true);
    CHECK(ui_canvas_h() == (float)UI_PORTRAIT_H);
    CHECK(ui_visible_rows() > landscape_rows);
    UiRect portrait_list = ui_list_rect();
    CHECK(portrait_list.w > landscape_list.w);
    CHECK(portrait_list.y + portrait_list.h <= UI_PORTRAIT_H);

    count = ui_layout_buttons(&m, buttons, UI_LAYOUT_CAP);
    CHECK(count == 10);
    for (int i = 0; i < count; i++) {
        CHECK(buttons[i].rect.x >= 0);
        CHECK(buttons[i].rect.y >= 0);
        CHECK(buttons[i].rect.x + buttons[i].rect.w <= UI_LOGICAL_W);
        CHECK(buttons[i].rect.y + buttons[i].rect.h <= UI_PORTRAIT_H);
        CHECK(buttons[i].rect.y >= portrait_list.y + portrait_list.h);
    }
    for (int i = 0; i < count; i++) {
        for (int j = i + 1; j < count; j++) {
            CHECK(!rect_overlaps(buttons[i].rect, buttons[j].rect));
        }
    }
    CHECK(ui_hit_action(&m, buttons[0].rect.x + 5, buttons[0].rect.y + 5, NULL) ==
          buttons[0].action);
    ui_set_portrait(false);
    CHECK(ui_canvas_h() == (float)UI_LOGICAL_H);

    /* a too-small caller buffer must be honored, not overflowed */
    UiButton small[3];
    count = ui_layout_buttons(&m, small, 3);
    CHECK(count == 3);
    count = ui_layout_buttons(&m, small, 0);
    CHECK(count == 0);

    if (failures == 0) {
        printf("test_ui_layout: PASS\n");
        return 0;
    }
    fprintf(stderr, "test_ui_layout: %d failure(s)\n", failures);
    return 1;
}