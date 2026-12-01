#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "practice.h"

struct Ui {
    SDL_Window *window;
    SDL_Renderer *renderer;
    float mx;
    float my;
    char status[192];
    Uint64 status_until;
    bool status_is_error;
    /* Single-finger list dragging (D). A finger press inside the list that
     * moves past the threshold becomes a scroll instead of a row tap. */
    SDL_FingerID drag_finger;
    float drag_start_y;
    int drag_start_scroll;
    bool drag_active;
    UiAction drag_button;
    int drag_button_id;
};

static SDL_FRect to_frect(UiRect r)
{
    SDL_FRect out = { r.x, r.y, r.w, r.h };
    return out;
}

static void fill_rect(SDL_Renderer *r, SDL_FRect rect, Uint8 cr, Uint8 cg, Uint8 cb,
                      Uint8 ca)
{
    SDL_SetRenderDrawColor(r, cr, cg, cb, ca);
    SDL_RenderFillRect(r, &rect);
}

static void stroke_rect(SDL_Renderer *r, SDL_FRect rect, Uint8 cr, Uint8 cg, Uint8 cb)
{
    SDL_SetRenderDrawColor(r, cr, cg, cb, 255);
    SDL_RenderRect(r, &rect);
}

static void draw_text(SDL_Renderer *r, float x, float y, const char *s, Uint8 cr,
                      Uint8 cg, Uint8 cb)
{
    SDL_SetRenderDrawColor(r, cr, cg, cb, 255);
    SDL_RenderDebugText(r, x, y, s);
}

static void draw_text_clipped(SDL_Renderer *r, float x, float y, const char *s,
                              float max_w, Uint8 cr, Uint8 cg, Uint8 cb)
{
    char buf[192];
    int max_chars = (int)(max_w / (float)SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE);
    ui_clip_text(s, buf, sizeof(buf), max_chars);
    draw_text(r, x, y, buf, cr, cg, cb);
}

static bool point_in_rect(const SDL_FRect *rect, float x, float y)
{
    return x >= rect->x && x < rect->x + rect->w && y >= rect->y &&
           y < rect->y + rect->h;
}

static UiAction key_action(const UiModel *m, SDL_Keycode key)
{
    bool has_sel = m->selected >= 0 && m->selected < m->file_count;
    switch (key) {
    case SDLK_R:
        return m->audio_state == AUDIO_STATE_IDLE ? UI_ACTION_RECORD : UI_ACTION_NONE;
    case SDLK_S:
        return m->audio_state == AUDIO_STATE_RECORDING ? UI_ACTION_STOP : UI_ACTION_NONE;
    case SDLK_SPACE:
        if (m->audio_state == AUDIO_STATE_PLAYING) {
            return UI_ACTION_PAUSE;
        }
        if (m->audio_state == AUDIO_STATE_PAUSED) {
            return UI_ACTION_RESUME;
        }
        /* A live take owns the engine: Space must not start playback
         * while recording (A1). */
        if (m->audio_state == AUDIO_STATE_RECORDING) {
            return UI_ACTION_NONE;
        }
        return has_sel ? UI_ACTION_PLAY : UI_ACTION_NONE;
    case SDLK_DELETE:
        return has_sel && m->audio_state != AUDIO_STATE_RECORDING ? UI_ACTION_DELETE
                                                                  : UI_ACTION_NONE;
    case SDLK_B:
        return UI_ACTION_BROWSE;
    case SDLK_ESCAPE:
        return UI_ACTION_QUIT;
    default:
        return UI_ACTION_NONE;
    }
}

bool ui_create(SDL_Window *window, SDL_Renderer *renderer, Ui **out, char *err,
               size_t errcap)
{
    Ui *ui = calloc(1, sizeof(*ui));
    if (ui == NULL) {
        snprintf(err, errcap, "out of memory");
        return false;
    }
    ui->window = window;
    ui->renderer = renderer;
    *out = ui;
    return true;
}

void ui_destroy(Ui *ui)
{
    free(ui);
}

void ui_set_status(Ui *ui, const char *text)
{
    if (ui == NULL) {
        return;
    }
    snprintf(ui->status, sizeof(ui->status), "%s", text);
    ui->status_until = SDL_GetTicks() + 4000;
    ui->status_is_error = false;
}

void ui_set_error(Ui *ui, const char *text)
{
    if (ui == NULL) {
        return;
    }
    snprintf(ui->status, sizeof(ui->status), "%s", text);
    ui->status_until = SDL_GetTicks() + 6000;
    ui->status_is_error = true;
}

UiAction ui_handle_event(Ui *ui, SDL_Event *e, UiModel *m)
{
    ui_clamp_selection(m);
    switch (e->type) {
    case SDL_EVENT_MOUSE_MOTION:
        /* Ignore the synthetic mouse events generated from touch: the real
         * touch handlers below already produced the action (D). */
        if (e->motion.which == SDL_TOUCH_MOUSEID) {
            break;
        }
        SDL_ConvertEventToRenderCoordinates(ui->renderer, e);
        ui->mx = e->motion.x;
        ui->my = e->motion.y;
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        fprintf(stderr, "angelsound: MOUSE_DOWN which=%u (TOUCH=%u) x=%.1f y=%.1f\n",
                (unsigned)e->button.which, (unsigned)SDL_TOUCH_MOUSEID,
                e->button.x, e->button.y);
        fflush(stderr);
        if (e->button.which == SDL_TOUCH_MOUSEID) {
            break;
        }
        SDL_ConvertEventToRenderCoordinates(ui->renderer, e);
        if (e->button.button != SDL_BUTTON_LEFT) {
            break;
        }
        int selected = m->selected;
        UiAction action = ui_hit_action(m, e->button.x, e->button.y, &selected);
        fprintf(stderr, "angelsound: hit x=%.1f y=%.1f -> action=%d\n",
                e->button.x, e->button.y, (int)action);
        fflush(stderr);
        m->selected = selected;
        return action;
    }
    case SDL_EVENT_MOUSE_WHEEL:
        SDL_ConvertEventToRenderCoordinates(ui->renderer, e);
        ui->mx = e->wheel.mouse_x;
        ui->my = e->wheel.mouse_y;
        {
            SDL_FRect list = to_frect(ui_list_rect());
            if (point_in_rect(&list, ui->mx, ui->my)) {
                /* SDL wheel y > 0 means scrolling up.  Invert so wheel-down
                 * advances the list; honor the flipped-bit convention (D). */
                float delta = e->wheel.y;
                if (e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED) {
                    delta = -delta;
                }
                m->scroll -= (int)delta;
                ui_clamp_scroll(m); /* passive: no forced reveal */
            }
        }
        break;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP:
    case SDL_EVENT_FINGER_CANCELED: {
        SDL_ConvertEventToRenderCoordinates(ui->renderer, e);
        SDL_FingerID finger = e->tfinger.fingerID;
        if (e->type == SDL_EVENT_FINGER_DOWN) {
            fprintf(stderr, "angelsound: FINGER_DOWN finger=%llu x=%.1f y=%.1f\n",
                    (unsigned long long)finger, e->tfinger.x, e->tfinger.y);
            fflush(stderr);
            if (ui->drag_finger != 0) {
                break; /* second finger: ignore */
            }
            float x = e->tfinger.x, y = e->tfinger.y;
            UiRect list = ui_list_rect();
            bool in_list = x >= list.x && x < list.x + list.w && y >= list.y &&
                           y < list.y + list.h;
            if (in_list) {
                ui->drag_finger = finger;
                ui->drag_start_y = y;
                ui->drag_start_scroll = m->scroll;
                ui->drag_active = false;
                ui->drag_button = UI_ACTION_NONE;
            } else {
                /* Button tap: resolve on press, fire on release over the
                 * same button; a drag past the threshold cancels it. */
                int selected = m->selected;
                ui->drag_button = ui_hit_action(m, x, y, &selected);
                ui->drag_finger = finger;
                ui->drag_start_y = y;
                ui->drag_start_scroll = m->scroll;
                ui->drag_active = false;
            }
        } else if (finger == ui->drag_finger) {
            float dy = e->tfinger.y - ui->drag_start_y;
            if (!ui->drag_active &&
                (dy > 12.0f || dy < -12.0f)) {
                ui->drag_active = true;
                ui->drag_button = UI_ACTION_NONE;
            }
            if (ui->drag_active) {
                float row_h = ui_row_height();
                m->scroll = ui->drag_start_scroll - (int)(dy / row_h);
                ui_clamp_scroll(m); /* passive: no reveal */
            }
            if (e->type == SDL_EVENT_FINGER_UP || e->type == SDL_EVENT_FINGER_CANCELED) {
                UiAction action = ui->drag_button;
                if (e->type == SDL_EVENT_FINGER_UP && !ui->drag_active &&
                    action != UI_ACTION_NONE) {
                    /* Verify release is still over the same button. */
                    int selected = m->selected;
                    if (ui_hit_action(m, e->tfinger.x, e->tfinger.y, &selected) != action) {
                        action = UI_ACTION_NONE;
                    }
                    m->selected = selected;
                }
                ui->drag_finger = 0;
                ui->drag_active = false;
                ui->drag_button = UI_ACTION_NONE;
                return action;
            }
        }
        break;
    }
    case SDL_EVENT_KEY_DOWN:
        if (e->key.key == SDLK_UP) {
            if (m->selected > 0) {
                m->selected--;
            }
            ui_reveal_selection(m);
        } else if (e->key.key == SDLK_DOWN) {
            if (m->selected < m->file_count - 1) {
                m->selected++;
            }
            ui_reveal_selection(m);
        } else {
            return key_action(m, e->key.key);
        }
        break;
    default:
        break;
    }
    return UI_ACTION_NONE;
}

static void draw_button(Ui *ui, const UiButton *b)
{
    SDL_Renderer *r = ui->renderer;
    SDL_FRect rect = to_frect(b->rect);
    bool hover = b->enabled && point_in_rect(&rect, ui->mx, ui->my);
    Uint8 fr = 44, fg = 48, fb = 60;
    if (b->style == 1) {
        fr = 40;
        fg = 130;
        fb = 78;
    } else if (b->style == 2) {
        fr = 160;
        fg = 62;
        fb = 62;
    } else if (b->style == 3) {
        fr = 52;
        fg = 94;
        fb = 170;
    }
    if (hover) {
        fr = (Uint8)(fr + 28);
        fg = (Uint8)(fg + 28);
        fb = (Uint8)(fb + 28);
    }
    fill_rect(r, rect, fr, fg, fb, 255);
    stroke_rect(r, rect, 90, 96, 116);
    Uint8 tr = b->enabled ? 236 : 120;
    float text_w = (float)strlen(b->label) * SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE;
    float tx = rect.x + (rect.w - text_w) / 2.0f;
    if (tx < rect.x + 2.0f) {
        tx = rect.x + 2.0f;
    }
    float ty = rect.y + (rect.h - SDL_DEBUG_TEXT_FONT_CHARACTER_SIZE) / 2.0f;
    draw_text_clipped(r, tx, ty, b->label, rect.w - 4.0f, tr, tr, tr);
}

static void draw_list(Ui *ui, UiModel *m)
{
    SDL_Renderer *r = ui->renderer;
    UiRect lr = ui_list_rect();
    SDL_FRect list = to_frect(lr);
    fill_rect(r, list, 30, 32, 40, 255);
    stroke_rect(r, list, 70, 76, 92);

    ui_clamp_selection(m);
    int rows = ui_visible_rows();
    float row_h = ui_row_height();
    int first = m->scroll;
    int last = first + rows < m->file_count ? first + rows : m->file_count;
    for (int i = first; i < last; i++) {
        SDL_FRect row = { lr.x + 1, lr.y + 1 + (float)(i - first) * row_h, lr.w - 2,
                          row_h };
        if (i == m->selected) {
            fill_rect(r, row, 46, 84, 150, 255);
        } else if ((i - first) % 2 == 1) {
            fill_rect(r, row, 34, 36, 45, 255);
        }
        char label[256];
        snprintf(label, sizeof(label), "%3d. %s", i + 1, m->files[i]);
        draw_text_clipped(r, row.x + 8, row.y + 6, label, lr.w - 24, 226, 230, 240);
    }
    if (m->file_count == 0) {
        draw_text(r, lr.x + 8, lr.y + 8, "(no recordings yet - press R to record)",
                  120, 128, 144);
    }

    if (m->file_count > rows) {
        float track_h = lr.h - 2;
        float thumb_h = track_h * rows / m->file_count;
        float thumb_y = lr.y + 1 + track_h * m->scroll / m->file_count;
        SDL_FRect track = { lr.x + lr.w - 10, lr.y + 1, 8, track_h };
        SDL_FRect thumb = { track.x, thumb_y, 8, thumb_h };
        fill_rect(r, track, 24, 26, 32, 255);
        fill_rect(r, thumb, 90, 96, 116, 255);
    }
}

void ui_render(Ui *ui, UiModel *m)
{
    SDL_Renderer *r = ui->renderer;
    ui_clamp_selection(m);

    /* Clear the whole target first: the letterbox bands around the logical
     * canvas would otherwise keep stale pixels from the previous frame,
     * which shows up as tearing / ghosting on Android. */
    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
    SDL_RenderClear(r);

    SDL_FRect bg = { 0, 0, (float)UI_LOGICAL_W, ui_canvas_h() };
    fill_rect(r, bg, 24, 26, 32, 255);

    draw_text(r, 16, 14, "AngelSound", 96, 165, 250);
    draw_text(r, 16 + 11 * 8 + 8, 14, "- pseudo-voice practice recorder", 150, 156,
              170);
    if (m->folder_label != NULL) {
        draw_text_clipped(r, 16, 30, m->folder_label, UI_LOGICAL_W - 32, 150, 156,
                          170);
    }
    if (m->input_label != NULL) {
        draw_text(r, 16, 42, m->input_label, 150, 156, 170);
    }
    if (m->audio_state == AUDIO_STATE_RECORDING) {
        char rec[32], rec_line[48];
        practice_format_time(m->recording_ms, rec, sizeof(rec));
        snprintf(rec_line, sizeof(rec_line), "REC %s", rec);
        draw_text(r, UI_LOGICAL_W - 88, 14, rec_line, 240, 96, 96);
    } else if (m->audio_state == AUDIO_STATE_PAUSED) {
        draw_text(r, UI_LOGICAL_W - 72, 14, "PAUSED", 230, 198, 110);
    }

    draw_list(ui, m);

    UiButton buttons[UI_LAYOUT_CAP];
    int n = ui_layout_buttons(m, buttons, UI_LAYOUT_CAP);
    for (int i = 0; i < n; i++) {
        draw_button(ui, &buttons[i]);
    }

    char session[32], last[32], line[96];
    practice_format_time(m->session_ms, session, sizeof(session));
    practice_format_time(m->last_take_ms, last, sizeof(last));
    snprintf(line, sizeof(line), "Take %d · Session %s · Last %s", m->takes, session,
             last);
    float rx = ui_right_x();
    float sy = ui_stats_y();
    draw_text(r, rx, sy, line, 190, 196, 210);
    draw_text(r, rx, sy + 16, "Keys: R record · S stop · Space play", 120, 128, 144);
    draw_text(r, rx, sy + 30, "Up/Down select · Del delete · B browse", 120, 128, 144);

    if (m->practice_warn) {
        SDL_FRect warn = { rx, sy + 54, ui_right_w(), 44 };
        fill_rect(r, warn, 150, 96, 24, 255);
        stroke_rect(r, warn, 200, 140, 40);
        draw_text(r, rx + 8, sy + 62, "Practiced 5+ min.", 250, 226, 180);
        draw_text(r, rx + 8, sy + 76, "Take a break - your voice needs rest.", 250,
                  226, 180);
    }

    Uint64 now = SDL_GetTicks();
    if (ui->status[0] != '\0' && now < ui->status_until) {
        draw_text(r, 16, ui_canvas_h() - 22, ui->status,
                  ui->status_is_error ? 240 : 190, ui->status_is_error ? 120 : 196,
                  ui->status_is_error ? 120 : 250);
    }
    draw_text(r, UI_LOGICAL_W - 120, ui_canvas_h() - 22, "C + SDL3", 110, 116, 132);

    SDL_RenderPresent(r);
}